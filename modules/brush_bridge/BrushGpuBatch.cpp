#include "BrushGpuBatch.h"
#include "BrushHostAddressProfile.h"
#include "BrushGpuBatchAdapter.h"
#include "BrushGpuBatchCompute.h"
#include "BrushGpuBatchWorker.h"
#include "BrushGpuBoundedCopy.h"
#include "BrushGpuReaderProfile.h"
#include "BrushGpuBatchProfile.h"
#include "BrushNativeProfile.h"
#include "BrushRouteProfile.h"
#include "BrushPerformance.h"
#include "CspModBrushBridgeInternal.h"
#include "ChannelAProfileRuntime.h"
#include <cmath>
#include <cstdio>
#include <new>
#include <string>

static_assert(sizeof(void*) == 8);
static_assert(sizeof(BrushNativeBatch::Region) == 1032);
static_assert(sizeof(BrushGpuCompute::Job) == 120);
static_assert(sizeof(BrushGpuCompute::Row) == 144);
static_assert(sizeof(BrushGpuCompute::Pixel) == 8);
static_assert(sizeof(BrushRow::Stats) == 12);

namespace BrushGpuBatch {
thread_local bool participating=false;
namespace {
using BrushSampling::Load;
using BrushSampling::CtxLoad;
using BrushGpuCompute::Job;using BrushGpuCompute::Pixel;
BrushOwnedSource::Api api;
uintptr_t quadCallerReturnRva=BrushHostProfile::Brush::QuadCallerReturn;
uintptr_t axisCallerReturnRva=BrushHostProfile::Brush::AxisCallerReturn;
std::mutex lifecycleMutex;
std::atomic<bool> available{false},started{false},stopped{false},ready{false},failed{false},lease{false},bridgeDelegated{false};
std::atomic<BrushOwnedWorker::Worker*> worker{nullptr};
std::atomic<uint64_t> regions{0},rows{0},pixels{0},refusals{0},flushes{0},gpuBatches{0},gpuPixels{0},cpuBatches{0},smallBatches{0},timeouts{0},
    verifiedBatches{0},verifiedPixels{0},mismatches{0},snapshotMicros{0},waitMicros{0},commitMicros{0},slowRegions{0};
std::atomic<unsigned> consecutiveTimeouts{0},backoffLevel{0};
std::atomic<ULONGLONG> cooldown{0};
enum class RegionRefusal { NotPermitted, Inactive, Disabled, Cooldown, Caller, Format, Geometry, WorkSize, Paper, WorkerBusy, LeaseBusy, Exception, Count };
constexpr const char* regionRefusalNames[]={"not_permitted","inactive","disabled","cooldown","caller","format","geometry","work_size","paper","worker_busy","lease_busy","exception"};
std::atomic<uint64_t> regionRefusals[static_cast<unsigned>(RegionRefusal::Count)]{};
std::atomic<uint64_t> batchSizes[7]{},cpuPixels{0},busyBatches{0},unavailableBatches{0},dispatchFailures{0};
std::atomic<uint64_t> overBudgetBatches{0},copyBudgetExceededBatches{0},backoffBatches{0},workerCopiedBytes{0};
std::atomic<uint64_t> rebasedBatches{0},scalarFallbackBatches{0},referenceFailures{0};
std::atomic<uint64_t> flushReasons[static_cast<unsigned>(BrushNativeBatch::FlushReason::Count)]{};
std::atomic<uint64_t> rowRefusalReasons[static_cast<unsigned>(BrushNativeBatch::RefusalReason::Count)]{};
void Refuse(RegionRefusal reason){regionRefusals[static_cast<unsigned>(reason)].fetch_add(1,std::memory_order_relaxed);}
unsigned SizeBucket(size_t n){return n<128?0:n<512?1:n<1024?2:n<4096?3:n<8192?4:n<16384?5:6;}
struct LastError {DWORD value=GetLastError();~LastError(){SetLastError(value);}};
uint64_t Ticks(){LARGE_INTEGER value{};QueryPerformanceCounter(&value);return value.QuadPart;}
uint64_t frequency=1;
uint64_t Micros(uint64_t ticks){return ticks*1000000/frequency;}
struct Frame {
    std::unique_ptr<BrushNativeBatch::Region> region;
    uint64_t start=Ticks(),copyTicks=0,computeTicks=0;
    uint64_t gpu=0,gpuPixels=0,cpu=0,cpuPixels=0,smallCount=0,timeouts=0,busy=0,unavailable=0,failures=0,overBudget=0,copyExceeded=0,backoff=0,copiedBytes=0,sizes[7]{};
    bool validate=false;
};
thread_local Frame* local=nullptr;

template<class Guards> bool Guarded(uintptr_t base,const Guards& guards){
    for(const auto& g:guards){std::vector<uint8_t> bytes(g.size);
        if(!ChannelAClean::SafeRead(base+g.rva,bytes.data(),bytes.size())||std::memcmp(bytes.data(),g.bytes,g.size))return false;
    }return true;
}
Job WarmJob(){
    Job j;j.tip.resize(128*128);j.paper.resize(17*19);j.before.resize(128*128);
    for(size_t i=0;i<j.tip.size();++i){j.tip[i]=uint32_t((i*13+1)&255)|(uint32_t((i*17+9)&255)<<8);j.before[i]={uint32_t((i*137)%65536),uint32_t(i*1234567)};}
    for(size_t i=0;i<j.paper.size();++i)j.paper[i]=uint32_t(i*7)&255;
    for(unsigned y=0;y<128;++y){BrushGpuCompute::Row r{};r.geometry[0]=y*128;r.geometry[1]=128;r.geometry[2]=r.geometry[3]=128;
        r.origin[0]=-32768;r.origin[1]=int(y*32768);r.origin[2]=0;r.origin[3]=int(y*32768);r.step[0]=r.step[2]=16384;
        r.flags[0]=r.flags[1]=1;r.ink[0]=27001;r.ink[1]=30013;r.ink[3]=1;r.colors[0]=0x12efab;r.colors[1]=0xfa4103;r.colors[2]=713;r.colors[3]=y&1;
        r.paper[0]=17;r.paper[1]=19;r.paper[2]=-7;r.paper[3]=11;r.location[0]=-129;r.location[1]=int(y)-33;
        r.affine[0]=0xc0000000;r.affine[1]=1;r.affine[2]=0x20000000;r.affine[3]=0xffffffffu;j.rows.push_back(r);
    }return j;
}
DWORD WINAPI Bootstrap(void*){
    // Independent D3D context and all device calls stay on this worker. The
    // process-lifetime service is never joined or destroyed under loader lock.
    try {
        auto device=std::make_shared<std::unique_ptr<BrushGpuReuse::Device>>();
        auto service=std::make_unique<BrushOwnedWorker::Worker>([device](const Job& job){
            if(!*device)*device=std::make_unique<BrushGpuReuse::Device>();
            return (*device)->Run(job);
        });
        auto job=WarmJob();std::vector<Pixel> actual;
        bool okay=service->Try(job,actual,5000000)&&actual.size()==job.before.size();
        if(okay)for(const auto& row:job.rows)for(size_t i=0;i<row.geometry[1];++i){auto index=row.geometry[0]+i;
            auto expected=BrushOwnedBatch::ComputePixel(job,row,i,job.before[index]);
            if(expected.alpha!=actual[index].alpha||expected.rgb!=actual[index].rgb)okay=false;
        }
        bool publish=false;
        {
            std::lock_guard<std::mutex> lock(lifecycleMutex);
            if(bridgeDelegated.load(std::memory_order_acquire)){
                // BrushLab already took single-engine GPU ownership via Bridge V1; release duplicate D3D11 device.
                if(!stopped.load(std::memory_order_acquire))ready.store(true,std::memory_order_release);
            }else if(okay&&!stopped.load(std::memory_order_acquire)){
                worker.store(service.release(),std::memory_order_release);
                ready.store(true,std::memory_order_release);
                publish=true;
            }else if(!okay){
                failed.store(true,std::memory_order_release);
            }
        }
        if(!publish){
            service.reset();
            if(bridgeDelegated.load(std::memory_order_acquire))
                CspPlus::CspPlusHost::Logf("BrushGpuBatch","Brush GPU batch delegated to single BrushLab GPU engine; duplicate legacy D3D11 device retired");
            else
                CspPlus::CspPlusHost::Logf("BrushGpuBatch","Brush GPU batch warmup refused; native CPU retained");
            return 0;
        }
        CspPlus::CspPlusHost::Logf("BrushGpuBatch","Brush GPU batch ready: isolated D3D11 worker; 16384 warmup pixels exact; native reference before initial real commits");
    }catch(...){failed.store(true);CspPlus::CspPlusHost::Logf("BrushGpuBatch","Brush GPU batch worker unavailable; native CPU retained");}
    return 0;
}
bool Eligible(void* c,const void* p,int mode,uintptr_t caller){
    // Only these two exact Dab::RenderDab callers (HookQuad & HookAxis)
    // own the validated stack readers and image owners.
    const auto hostBase=CspPlus::CspPlusHooks::GetBaseAddr();
    if(!c||!p||mode||!quadCallerReturnRva||!axisCallerReturnRva||(caller!=hostBase+quadCallerReturnRva&&caller!=hostBase+axisCallerReturnRva)){Refuse(RegionRefusal::Caller);return false;}
    if(!BrushNativeBatch::Format(c)){Refuse(RegionRefusal::Format);return false;}
    double l=0,t=0,r=0,b=0;
    for(unsigned i=0;i<4;++i){double x=Load<double>(p,i*32),y=Load<double>(p,i*32+8);
        if(!std::isfinite(x)||!std::isfinite(y)||std::abs(x)>2147480000.0||std::abs(y)>2147480000.0){Refuse(RegionRefusal::Geometry);return false;}
        if(!i){l=r=x;t=b=y;}else{l=(std::min)(l,x);r=(std::max)(r,x);t=(std::min)(t,y);b=(std::max)(b,y);}
    }
    // Clip work estimate without changing native geometry or sampling quality.
    l=(std::max)(l,double(CtxLoad<int>(c,0x190)));t=(std::max)(t,double(CtxLoad<int>(c,0x194)));
    r=(std::min)(r,double(CtxLoad<int>(c,0x198)));b=(std::min)(b,double(CtxLoad<int>(c,0x19c)));
    const double area=(std::max)(0.0,r-l)*(std::max)(0.0,b-t);
    const int w=CtxLoad<int>(c,0x1fc),h=CtxLoad<int>(c,0x200);
    if(area<16384||w<=0||h<=0||w>2048||h>2048||uint64_t(w)*h>1024*1024||uint64_t(w)*h>area*8){Refuse(RegionRefusal::WorkSize);return false;}
    if(CtxLoad<int>(c,0x1e8)){
        auto tex=Load<void*>(c,0x38);if(!tex||Load<int>(tex,0x48)!=4){Refuse(RegionRefusal::Paper);return false;}
        int pw=Load<int>(tex,0x70),ph=Load<int>(tex,0x74);if(pw<=0||ph<=0||uint64_t(pw)*ph>1024*1024){Refuse(RegionRefusal::Paper);return false;}
    }
    return true;
}
bool DefaultRegionTryRowAdapter(void* region,void* c,int32_t first,int32_t last,int32_t y,CspModRowSampleFn sample){
    return static_cast<BrushNativeBatch::Region*>(region)->TryRow(c,first,last,y,sample);
}
bool DefaultWorkerTryAdapter(void* w,const void* j,void* out,unsigned budgetUs){
    if(!w||bridgeDelegated.load(std::memory_order_acquire))return false;
    return static_cast<BrushOwnedWorker::Worker*>(w)->Try(
        *static_cast<const Job*>(j),*static_cast<std::vector<Pixel>*>(out),budgetUs);
}
void FinishRegionDestruction(void* regionHandle) noexcept {
    auto* self=static_cast<BrushGpuBatch::Region*>(regionHandle);
    LastError error;
    if(self->current){auto* f=static_cast<Frame*>(self->current);const auto begin=Ticks();f->region->Finish();commitMicros+=Micros(Ticks()-begin);
        rows+=f->region->acceptedRows;pixels+=f->region->acceptedPixels;refusals+=f->region->refusedRows;flushes+=f->region->flushes;
        if(f->validate&&!failed.load())verifiedPixels+=f->region->verifiedPixels;
        snapshotMicros+=Micros(f->copyTicks);if(Micros(Ticks()-f->start)>5000)++slowRegions;
        gpuBatches+=f->gpu;gpuPixels+=f->gpuPixels;cpuBatches+=f->cpu;cpuPixels+=f->cpuPixels;smallBatches+=f->smallCount;
        timeouts+=f->timeouts;busyBatches+=f->busy;unavailableBatches+=f->unavailable;dispatchFailures+=f->failures;
        overBudgetBatches+=f->overBudget;copyBudgetExceededBatches+=f->copyExceeded;backoffBatches+=f->backoff;workerCopiedBytes+=f->copiedBytes;
        waitMicros+=Micros(f->computeTicks);for(unsigned i=0;i<7;++i)batchSizes[i]+=f->sizes[i];
        for(unsigned i=0;i<static_cast<unsigned>(BrushNativeBatch::FlushReason::Count);++i)flushReasons[i]+=f->region->flushReasons[i];
        for(unsigned i=0;i<static_cast<unsigned>(BrushNativeBatch::RefusalReason::Count);++i)rowRefusalReasons[i]+=f->region->refusalReasons[i];
        rebasedBatches+=f->region->rebasedBatches;scalarFallbackBatches+=f->region->scalarFallbackBatches;referenceFailures+=f->region->referenceFailures;
        delete f;self->current=nullptr;lease.store(false,std::memory_order_release);
    }
    local=static_cast<Frame*>(self->previous);participating=local!=nullptr&&local->region&&!local->region->Disabled();
}
void BeforeRowBody(void* c,int32_t first,int32_t last,int32_t y) noexcept {
    if(!local)return;LastError error;
    if(!BrushPerformance::IsEnabled()||failed.load()||stopped.load()){local->region->Suspend();participating=false;}
    else local->region->BeforeRow(c,first,last,y);
}
bool TryRowBody(void* c,int32_t first,int32_t last,int32_t y,void(*sample)(void*,uint32_t*,uint32_t*)) noexcept {
    if(!local)return false;LastError error;
    if(!BrushPerformance::IsEnabled()||failed.load()||stopped.load()){local->region->Suspend();participating=false;return false;}
    const auto regionHook=CspModBrushBridgeImpl::GetRegionTryRowHook();
    // After source preparation, the hot row path has no diagnostic QPC calls.
    if(local->region->acceptedRows){
        const bool result=regionHook
            ? regionHook(&DefaultRegionTryRowAdapter,local->region.get(),c,first,last,y,sample)
            : local->region->TryRow(c,first,last,y,sample);
        if(local->region->Disabled())participating=false;
        return result;
    }
    const auto begin=Ticks();
    const bool result=regionHook
        ? regionHook(&DefaultRegionTryRowAdapter,local->region.get(),c,first,last,y,sample)
        : local->region->TryRow(c,first,last,y,sample);
    local->copyTicks+=Ticks()-begin;
    if(local->region->Disabled())participating=false;
    return result;
}
}
bool Available() noexcept {return available.load(std::memory_order_acquire);}
void* PublishedWorker() noexcept {return worker.load(std::memory_order_acquire);}
void Init(){
    available.store(false);
    const bool useProfileV2=!ChannelAClean::IsCsp515()&&ChannelAClean::ProfileCache::Instance().HasVerifiedBrushLab();
    if((!ChannelAClean::IsCsp515()&&!useProfileV2)||!BrushPerformance::Available())return;LastError error;
    BrushSampling::SetUdm405ContextLayout(ChannelAClean::IsUdm());
    try{const auto b=CspPlus::CspPlusHooks::GetBaseAddr();
        uintptr_t rConstruct=BrushHostProfile::Vram::ReaderConstruct;
        uintptr_t rBegin=BrushHostProfile::Vram::ReaderBegin;
        uintptr_t rSeek=BrushHostProfile::Vram::ReaderSeek;
        uintptr_t rDestroy=BrushHostProfile::Vram::ReaderDestroy;
        uintptr_t rQuadCaller=BrushHostProfile::Brush::QuadCallerReturn;
        uintptr_t rAxisCaller=BrushHostProfile::Brush::AxisCallerReturn;
        if(useProfileV2){
            auto& session=ChannelAClean::ProfileCache::Instance();
            if(!session.HasVerifiedBrushLab())return;
            rConstruct=session.LookupBrushLabRva("Vram.ReaderConstruct");
            rBegin=session.LookupBrushLabRva("Vram.ReaderBegin");
            rSeek=session.LookupBrushLabRva("Vram.ReaderSeek");
            rDestroy=session.LookupBrushLabRva("Vram.ReaderDestroy");
            rQuadCaller=session.LookupBrushLabRva("Brush.QuadCallerReturn");
            rAxisCaller=session.LookupBrushLabRva("Brush.AxisCallerReturn");
            if(!rConstruct||!rBegin||!rSeek||!rDestroy||!rQuadCaller||!rAxisCaller)return;
        }else{
            if(!Guarded(b,BrushGpuReaderProfile::guards)||!Guarded(b,BrushGpuBatchProfile::guards)||
               !Guarded(b,BrushNativeProfile::guards)||!Guarded(b,BrushRouteProfile::guards))return;
        }
        quadCallerReturnRva=rQuadCaller;axisCallerReturnRva=rAxisCaller;
        api.construct=reinterpret_cast<decltype(api.construct)>(b+rConstruct);api.begin=reinterpret_cast<decltype(api.begin)>(b+rBegin);
        api.seek=reinterpret_cast<decltype(api.seek)>(b+rSeek);api.destroy=reinterpret_cast<decltype(api.destroy)>(b+rDestroy);
        LARGE_INTEGER f{};if(!QueryPerformanceFrequency(&f)||f.QuadPart<=0)return;frequency=uint64_t(f.QuadPart);available.store(true);
        CspPlus::CspPlusHost::Logf("BrushGpuBatch","Brush GPU batch native guards accepted: %s caller; before-seek tile publication; no input replay",ChannelAClean::HostDisplayName().c_str());
    }catch(...){available.store(false);}
}
void Start(){if(!available.load()||started.exchange(true))return;HANDLE thread=CreateThread(nullptr,0,Bootstrap,nullptr,0,nullptr);if(thread)CloseHandle(thread);else failed.store(true);}
void RetireLegacyWorkerForBridge() noexcept {
    BrushOwnedWorker::Worker* p=nullptr;
    try{
        std::lock_guard<std::mutex> lock(lifecycleMutex);
        bridgeDelegated.store(true,std::memory_order_release);
        if(available.load(std::memory_order_acquire)&&!stopped.load(std::memory_order_acquire)&&!failed.load(std::memory_order_acquire))
            ready.store(true,std::memory_order_release);
        p=worker.exchange(nullptr,std::memory_order_acq_rel);
    }catch(...){
        bridgeDelegated.store(true,std::memory_order_release);
        p=worker.exchange(nullptr,std::memory_order_acq_rel);
    }
    if(p){
        p->Stop();
        CspPlus::CspPlusHost::Logf("BrushGpuBatch","Brush GPU batch: retired duplicate legacy D3D11 worker; single GPU engine owned by BrushLab via Bridge V1");
    }
}
void Stop() noexcept {
    BrushOwnedWorker::Worker* p=nullptr;
    try{
        std::lock_guard<std::mutex> lock(lifecycleMutex);
        stopped.store(true,std::memory_order_release);
        ready.store(false,std::memory_order_release);
        p=worker.exchange(nullptr,std::memory_order_acq_rel);
    }catch(...){
        stopped.store(true,std::memory_order_release);
        ready.store(false,std::memory_order_release);
        p=worker.exchange(nullptr,std::memory_order_acq_rel);
    }
    if(p)p->Stop();
}
Region::Region(void* c,const void* points,int mode,uintptr_t caller,bool permitted) noexcept {
    LastError error;previous=local;local=nullptr;participating=false;
    if(previous){static_cast<Frame*>(previous)->region->Suspend();return;}
    if(!permitted){Refuse(RegionRefusal::NotPermitted);return;}
    if(!available.load()||!ready.load(std::memory_order_acquire)||stopped.load()||failed.load()){Refuse(RegionRefusal::Inactive);return;}
    if(!BrushPerformance::IsEnabled()){Refuse(RegionRefusal::Disabled);return;}
    if(GetTickCount64()<cooldown.load()){Refuse(RegionRefusal::Cooldown);return;}
    try {
        if(!Eligible(c,points,mode,caller))return;
        const bool delegated=bridgeDelegated.load(std::memory_order_acquire)&&CspModBrushBridgeImpl::GetWorkerTryHook()!=nullptr;
        auto service=worker.load(std::memory_order_acquire);
        if(!delegated&&service&&service->InBackoff()){Refuse(RegionRefusal::Cooldown);return;}
        if(!delegated&&(!service||!service->Idle())){Refuse(RegionRefusal::WorkerBusy);return;}
        bool free=false;if(!lease.compare_exchange_strong(free,true)){Refuse(RegionRefusal::LeaseBusy);return;}
        std::unique_ptr<Frame> frame;
        try{
            frame=std::make_unique<Frame>();auto* f=frame.get();f->validate=verifiedPixels.load()<65536;
            f->region=std::make_unique<BrushNativeBatch::Region>(c,api,BrushBoundedCopy::Copy,
                [f,service](const Job& job,std::vector<Pixel>& result){
                    const auto size=job.before.size();++f->sizes[SizeBucket(size)];bool ok=false;
                    const auto workerHook=CspModBrushBridgeImpl::GetWorkerTryHook();
                    // Small CPU fallbacks do not submit, wait or read clocks.
                    // Publish their counters once at the region boundary.
                    if(size<4096){++f->smallCount;}
                    else if(!failed.load()&&!stopped.load()&&(workerHook!=nullptr||(service&&service->Idle()))){
                        constexpr unsigned kLiveGpuBudgetUs=2000;
                        const bool useDirectWorker=(workerHook==nullptr&&service!=nullptr);
                        const auto beforeTimeouts=service?service->timeouts.load(std::memory_order_relaxed):0ULL;
                        const auto beforeOverBudget=service?service->overBudgetRefusals.load(std::memory_order_relaxed):0ULL;
                        const auto beforeCopyExceeded=service?service->copyBudgetExceeded.load(std::memory_order_relaxed):0ULL;
                        const auto beforeBackoff=service?service->backoffRefusals.load(std::memory_order_relaxed):0ULL;
                        const auto beforeCopied=service?service->copiedBytes.load(std::memory_order_relaxed):0ULL;
                        const auto begin=Ticks();
                        // P06: Worker::Try starts total-budget timing at entry before
                        // job copy, pre-rejects over-budget large jobs to CPU fallback,
                        // and applies adaptive timeout-rate backoff without changing
                        // pixel output or undo semantics.
                        ok=workerHook
                            ? workerHook(&DefaultWorkerTryAdapter,service,&job,&result,kLiveGpuBudgetUs)
                            : service->Try(job,result,kLiveGpuBudgetUs);
                        f->computeTicks+=Ticks()-begin;
                        if(service){
                            const auto afterCopied=service->copiedBytes.load(std::memory_order_relaxed);
                            if(afterCopied>=beforeCopied)f->copiedBytes+=(afterCopied-beforeCopied);
                        }
                        if(ok){
                            ++f->gpu;f->gpuPixels+=size;
                            consecutiveTimeouts.store(0,std::memory_order_relaxed);
                            backoffLevel.store(0,std::memory_order_relaxed);
                        }else{
                            const bool wasOverBudget=service&&service->overBudgetRefusals.load(std::memory_order_relaxed)>beforeOverBudget;
                            const bool wasCopyExceeded=service&&service->copyBudgetExceeded.load(std::memory_order_relaxed)>beforeCopyExceeded;
                            const bool wasBackoff=service&&service->backoffRefusals.load(std::memory_order_relaxed)>beforeBackoff;
                            const bool wasTimeout=service&&service->timeouts.load(std::memory_order_relaxed)>beforeTimeouts;
                            if(wasOverBudget)++f->overBudget;
                            else if(wasBackoff)++f->backoff;
                            else if(wasCopyExceeded){++f->copyExceeded;++f->timeouts;}
                            else if(wasTimeout)++f->timeouts;
                            else ++f->failures;
                            // Coordinate outer cooldown for delegated hook paths; direct
                            // Worker paths already enforce adaptive backoff internally.
                            if(!useDirectWorker&&!wasOverBudget&&!wasBackoff){
                                if(consecutiveTimeouts.fetch_add(1,std::memory_order_relaxed)+1>=4u){
                                    consecutiveTimeouts.store(0,std::memory_order_relaxed);
                                    const unsigned lvl=(std::min)(backoffLevel.fetch_add(1,std::memory_order_relaxed),3u);
                                    const ULONGLONG delayMs=(std::min<ULONGLONG>)(200ULL,25ULL<<lvl);
                                    cooldown.store(GetTickCount64()+delayMs,std::memory_order_relaxed);
                                }
                            }
                        }
                    }
                    else if(failed.load()||stopped.load())++f->unavailable;
                    else ++f->busy;
                    if(!ok){++f->cpu;f->cpuPixels+=size;}return ok;
                },BrushBoundedCopy::Readable,f->validate,[f](bool calculated,bool equal){
                    if(calculated&&equal){++verifiedBatches;}else{++mismatches;failed.store(true);ready.store(false);}
                    // A timeout is a native fallback, not an arithmetic failure.
                });
        }catch(...){lease.store(false);throw;}
        current=frame.release();local=static_cast<Frame*>(current);participating=true;++regions;
    }catch(...){++refusals;Refuse(RegionRefusal::Exception);}
}
Region::~Region(){
    if(const auto hook=CspModBrushBridgeImpl::GetStageExitHook()){
        hook(&FinishRegionDestruction,this);
        return;
    }
    FinishRegionDestruction(this);
}
void BeforeRow(void* c,int32_t first,int32_t last,int32_t y) noexcept {
    if(const auto hook=CspModBrushBridgeImpl::GetStageBeforeHook()){
        hook(&BeforeRowBody,c,first,last,y);
        return;
    }
    BeforeRowBody(c,first,last,y);
}
bool TryRow(void* c,int32_t first,int32_t last,int32_t y,void(*sample)(void*,uint32_t*,uint32_t*)) noexcept {
    if(const auto hook=CspModBrushBridgeImpl::GetStageRowHook()){
        return hook(&TryRowBody,c,first,last,y,sample);
    }
    return TryRowBody(c,first,last,y,sample);
}
void Report(){LastError error;static std::mutex lock;std::lock_guard<std::mutex> guard(lock);static uint64_t previous=~uint64_t(0);
    auto count=regions.load(),stamp=count+flushes.load();for(auto& value:regionRefusals)stamp+=value.load();if(previous==stamp)return;previous=stamp;
    CspPlus::CspPlusHost::Logf("BrushGpuBatch","Brush GPU batch totals: ready=%d failed=%d regions=%llu rows=%llu pixels=%llu gpu_batches=%llu gpu_pixels=%llu cpu_batches=%llu small=%llu timeouts=%llu refused=%llu flushes=%llu verified_batches=%llu verified_pixels=%llu mismatch=%llu copy_us=%llu wait_us=%llu finish_us=%llu regions_over_5ms=%llu; no input replay",
        int(ready.load()),int(failed.load()),count,rows.load(),pixels.load(),gpuBatches.load(),gpuPixels.load(),cpuBatches.load(),smallBatches.load(),timeouts.load(),refusals.load(),flushes.load(),verifiedBatches.load(),verifiedPixels.load(),mismatches.load(),snapshotMicros.load(),waitMicros.load(),commitMicros.load(),slowRegions.load());
    CspPlus::CspPlusHost::Logf("BrushGpuBatch","Brush GPU batch distribution/fallback: batches_0_127=%llu batches_128_511=%llu batches_512_1023=%llu batches_1024_4095=%llu batches_4096_8191=%llu batches_8192_16383=%llu batches_ge16384=%llu cpu_pixels=%llu worker_busy=%llu unavailable=%llu dispatch_failure=%llu over_budget=%llu copy_budget_exceeded=%llu backoff=%llu copied_bytes=%llu rebased_batches=%llu scalar_fallback_batches=%llu reference_failures=%llu",
        batchSizes[0].load(),batchSizes[1].load(),batchSizes[2].load(),batchSizes[3].load(),batchSizes[4].load(),batchSizes[5].load(),batchSizes[6].load(),cpuPixels.load(),busyBatches.load(),unavailableBatches.load(),dispatchFailures.load(),overBudgetBatches.load(),copyBudgetExceededBatches.load(),backoffBatches.load(),workerCopiedBytes.load(),rebasedBatches.load(),scalarFallbackBatches.load(),referenceFailures.load());
    std::string reasons;
    auto appendReason=[&](const char* prefix,const char* name,uint64_t value){
        if(!value)return;
        char entry[128];
        int n=std::snprintf(entry,sizeof(entry),"%s%s:%s=%llu",reasons.empty()?"":" ",prefix,name,static_cast<unsigned long long>(value));
        if(n>0&&reasons.size()+static_cast<size_t>(n)<3400)reasons.append(entry,static_cast<size_t>(n));
    };
    for(unsigned i=0;i<static_cast<unsigned>(RegionRefusal::Count);++i)appendReason("region",regionRefusalNames[i],regionRefusals[i].load());
    for(unsigned i=0;i<static_cast<unsigned>(BrushNativeBatch::FlushReason::Count);++i)appendReason("flush",BrushNativeBatch::FlushReasonNames[i],flushReasons[i].load());
    for(unsigned i=0;i<static_cast<unsigned>(BrushNativeBatch::RefusalReason::Count);++i)appendReason("row",BrushNativeBatch::RefusalReasonNames[i],rowRefusalReasons[i].load());
    CspPlus::CspPlusHost::Logf("BrushGpuBatch","Brush GPU batch reasons: %s",reasons.empty()?"none":reasons.c_str());
}
}
namespace CspModBrushBridgeImpl {
bool DefaultWorkerTry(void* w,const void* job,void* outputPixelVector,unsigned budgetUs){
    if(!w||!job||!outputPixelVector||BrushGpuBatch::PublishedWorker()==nullptr)return false;
    return static_cast<BrushOwnedWorker::Worker*>(w)->Try(
        *static_cast<const BrushGpuCompute::Job*>(job),
        *static_cast<std::vector<BrushGpuCompute::Pixel>*>(outputPixelVector),
        budgetUs);
}
CspModBrushPixelV1 ScalarComputePixel(const void* job,const void* row,size_t x,CspModBrushPixelV1 before) noexcept {
    if(!job||!row)return before;
    const auto p=BrushOwnedBatch::ComputePixel(
        *static_cast<const BrushGpuCompute::Job*>(job),
        *static_cast<const BrushGpuCompute::Row*>(row),
        x,
        BrushGpuCompute::Pixel{before.alpha,before.rgb});
    return CspModBrushPixelV1{p.alpha,p.rgb};
}
void* GetPublishedWorker() noexcept {
    return BrushGpuBatch::PublishedWorker();
}
void RegionFinish(void* region,int flushReason) noexcept {
    if(!region)return;
    const auto reason=(flushReason>=0&&flushReason<static_cast<int>(BrushNativeBatch::FlushReason::Count))
        ? static_cast<BrushNativeBatch::FlushReason>(flushReason)
        : BrushNativeBatch::FlushReason::RegionEnd;
    static_cast<BrushNativeBatch::Region*>(region)->Finish(reason);
}
void FillLayoutMetrics(CspModBrushBridgeV1& out) noexcept {
    out.sizeofRegion=static_cast<uint32_t>(sizeof(BrushNativeBatch::Region));
    out.sizeofJob=static_cast<uint32_t>(sizeof(BrushGpuCompute::Job));
    out.sizeofRow=static_cast<uint32_t>(sizeof(BrushGpuCompute::Row));
    out.sizeofPixel=static_cast<uint32_t>(sizeof(BrushGpuCompute::Pixel));
    out.sizeofRowStats=static_cast<uint32_t>(sizeof(BrushRow::Stats));
    alignas(BrushNativeBatch::Region) unsigned char dummy[sizeof(BrushNativeBatch::Region)]{};
    const auto* r=reinterpret_cast<const BrushNativeBatch::Region*>(dummy);
    out.offsetRegionAcceptedRows=static_cast<uint32_t>(reinterpret_cast<const unsigned char*>(&r->acceptedRows)-dummy);
    out.offsetRegionRefusalReasons=static_cast<uint32_t>(reinterpret_cast<const unsigned char*>(&r->refusalReasons)-dummy);
}
}
