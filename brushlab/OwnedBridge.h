#pragma once
#include "OwnedBridgeAbi.h"
#include "SmallWorkerDeclines.h"
#include "BrushCpuPool.h"
#include "SmallInkCapture.h"
#include "SharedGpuService.h"
#include "SharedGpuDevice.h"
#include "SharedGpuScope.h"
#include "PassiveTelemetry.h"
#include <windows.h>
#include <array>
#include <type_traits>

namespace BrushLabBridge {
using Job=BrushGpuCompute::Job;using Pixel=BrushGpuCompute::Pixel;
using WorkerFunction=bool(*)(void*,const Job&,std::vector<Pixel>&,unsigned);
using ScalarFunction=Pixel(*)(const Job&,const BrushGpuCompute::Row&,size_t,Pixel);
struct ReferenceCostSnapshot {
    uint64_t calls{},pixels{},ticks{},errors{};
    std::array<uint64_t,6> bucketCalls{},bucketTicks{};
};
struct Counters {
    std::atomic<uint64_t> calls{0},gpuSucceeded{0},gpuRefused{0},eligible{0},cpuSucceeded{0},cpuPixels{0},
        declined{0},timeouts{0},mismatches{0},errors{0},resourceCopies{0},resourceHits{0},referenceCalls{0},
        captureRefused{0},cpuTicks{0},originalTicks{0},gpuCooldownSkipped{0},
        tipCopiedBytes{0},paperCopiedBytes{0},tipPlaneReuses{0},paperPlaneReuses{0},commandCopiedBytes{0},outputSwaps{0},inPlaceDonations{0},inPlacePixels{0},
        cpuAttempts{0},allCpuTicks{0},maxCpuTicks{0},resourceTicks{0},commandTicks{0},submitTicks{0},waitTicks{0},checkTicks{0},publishTicks{0},
        nativeReferencePixels{0},nativeReferenceErrors{0},nativeReferenceErrorTicks{0};
    std::array<std::atomic<uint64_t>,6> nativeSizeCalls{},nativeSizeTicks{};
    ReferenceCostSnapshot ReferenceCost() const noexcept {
        ReferenceCostSnapshot total;
        total.errors = nativeReferenceErrors.load();
        total.calls = total.errors;
        total.ticks = nativeReferenceErrorTicks.load();
        total.pixels = nativeReferencePixels.load();
        for (size_t i = 0; i < nativeSizeCalls.size(); ++i) {
            total.bucketCalls[i] = nativeSizeCalls[i].load();
            total.bucketTicks[i] = nativeSizeTicks[i].load();
            total.calls += total.bucketCalls[i];
            total.ticks += total.bucketTicks[i];
        }
        return total;
    }
};
class State {
    std::mutex publication_,resourcesMutex_,captureMutex_;
    BrushLabOwned::CpuPool pool_;
    BrushLabSharedGpu::Service<BrushLabSharedGpu::Hardware> sharedGpu_{BrushLabSharedGpu::Hardware::ReadTextures,BrushLabSharedGpu::Hardware::Measure,BrushLabSharedGpu::Hardware::ReadField};
    bool sharedRegionEnabled_ = false; // publication_ serializes both mode switches.
    std::shared_ptr<const BrushLabOwned::Resources> resources_;
    uint64_t revision_=0;
    std::atomic<uint64_t> epoch_{0},sequence_{0};
    std::atomic<unsigned> gpuFailures_{0};std::atomic<uint64_t> gpuRetryAfter_{0};
    std::atomic<bool> snapshotRequested_{false};
    BrushLabSmallInk::Storage smallInk_;
    struct Capture {std::shared_ptr<const BrushLabOwned::Command> command;std::vector<Pixel> reference;};
    std::array<Capture,2> captures_;
    size_t captureCount_=0;
    static int64_t Ticks()noexcept{LARGE_INTEGER q{};QueryPerformanceCounter(&q);return q.QuadPart;}
    struct Attempt {
        Counters& c;const uint64_t begin;
        explicit Attempt(Counters& counts):c(counts),begin(Ticks()){++c.cpuAttempts;}
        ~Attempt(){const auto elapsed=uint64_t(Ticks())-begin;c.allCpuTicks+=elapsed;auto maximum=c.maxCpuTicks.load();
            while(maximum<elapsed&&!c.maxCpuTicks.compare_exchange_weak(maximum,elapsed)){} }
    };
    struct Stage {
        std::atomic<uint64_t>* counter;const uint64_t begin;
        explicit Stage(std::atomic<uint64_t>* c):counter(c),begin(c?Ticks():0){}
        ~Stage(){if(counter)*counter+=uint64_t(Ticks())-begin;}
    };
    bool Bounds(const Job& j)const noexcept{
        return !j.rows.empty()&&j.rows.size()<=256&&!j.before.empty()&&j.before.size()<=65536&&
            !j.tip.empty()&&!j.paper.empty()&&j.tip.size()<=1024*1024&&j.paper.size()<=1024*1024&&
            j.tip.size()+j.paper.size()<=1024*1024;
    }
    // Only the two synchronous owner callers use this after complete Bounds; Job is unchanged in between.
    template<bool ForWorker=false>
    auto CopyCheckedBounds(const Job& j,uint64_t epoch,bool measure=false,std::vector<Pixel>* emptyStorage=nullptr){
        std::shared_ptr<const BrushLabOwned::Resources> resource;
        {Stage timing(measure?&counts.resourceTicks:nullptr);std::unique_lock<std::mutex> lock(resourcesMutex_,std::try_to_lock);
            if(!lock.owns_lock())throw std::runtime_error("resource cache busy");
            if(revision_==UINT64_MAX)throw std::overflow_error("resource revision");
            BrushLabOwned::Resources::CopyStats copied;
            resource=BrushLabOwned::Resources::Refresh(1,revision_+1,j.tip,j.paper,resources_,&copied);
            if(resource!=resources_){++revision_;++counts.resourceCopies;resources_=resource;}
            else ++counts.resourceHits;
            counts.tipCopiedBytes+=copied.tipBytes;counts.paperCopiedBytes+=copied.paperBytes;
            counts.tipPlaneReuses+=copied.tipReused;counts.paperPlaneReuses+=copied.paperReused;
        }
        Stage timing(measure?&counts.commandTicks:nullptr);
        const auto sequence=sequence_.fetch_add(1);
        // A private invocation token, NOT an asserted CSP document identity.
        const BrushLabOwned::Version stamp{1,1,sequence+1,epoch};
        auto command=[&] {
            if constexpr(ForWorker)
                return BrushLabOwned::Command::CopyForWorker(std::move(resource),j.rows,j.before,stamp,sequence,emptyStorage);
            else
                return BrushLabOwned::Command::Copy(std::move(resource),j.rows,j.before,stamp,sequence);
        }();
        counts.commandCopiedBytes+=j.rows.size()*sizeof(j.rows[0])+j.before.size()*sizeof(j.before[0]);return command;
    }
public:
    explicit State(bool paddedRows=true):pool_({2,2,4096,2048,paddedRows}){}
    BrushLabOwned::PaddedCounts PaddedStats()const noexcept{return pool_.PaddedStats();}
    const BrushLabSharedGpu::Counters& SharedGpuStats()const noexcept{return sharedGpu_.GetStats();}
    BrushLabSharedGpu::CompletedTextureWork ResidentTextureWork()const noexcept{return sharedGpu_.TextureWork();}
    BrushLabSharedGpu::RegionPaperTotals RegionPapers()const noexcept{return sharedGpu_.RegionPapers();}
    bool SharedGpuReady()const noexcept{return sharedGpu_.Ready();}
    Counters counts;
    SmallWorkerDeclines smallWorkerDeclines;
    std::atomic<bool> active{false};
    void RecordReference(const Job& j,uint64_t elapsed,bool success)noexcept{
        if(!success){
            ++counts.nativeReferenceErrors;
            counts.nativeReferenceErrorTicks+=elapsed;
            return;
        }
        const auto pixels=j.before.size();counts.nativeReferencePixels+=pixels;
        const unsigned bucket=pixels<256?0:pixels<1024?1:pixels<4096?2:pixels<8192?3:pixels<16384?4:5;
        ++counts.nativeSizeCalls[bucket];counts.nativeSizeTicks[bucket]+=elapsed;
    }
    void SetSharedRegion(bool on) {
        std::lock_guard<std::mutex> lock(publication_);
        if(sharedRegionEnabled_==on)return;
        sharedRegionEnabled_=on;
        sharedGpu_.SetEnabled(on && active.load(std::memory_order_acquire));
    }
    void Enable(bool on){
        std::lock_guard<std::mutex> lock(publication_);
        smallInk_.Stop();epoch_.fetch_add(1);
        if(on){
            gpuFailures_.store(0,std::memory_order_release);
            gpuRetryAfter_.store(0,std::memory_order_release);
            pool_.WarmupAsync();
        }
        sharedGpu_.SetEnabled(on && sharedRegionEnabled_);
        active.store(on,std::memory_order_release);
    }
    bool CpuAfterRefusal(const Job& job,std::vector<Pixel>& output,ScalarFunction scalar,
                         const BrushLabSharedGpu::Attempt* shared=nullptr)noexcept{
        Attempt attempt(counts);
        const auto epoch=epoch_.load(std::memory_order_acquire);
        if(!active.load()||!epoch||!Bounds(job)||job.before.size()<4096 ||
           (shared && (!sharedGpu_.Current(shared->generation) ||
                       !shared->Matches(BrushLabSharedGpu::RegionScope::Current())))){
            ++counts.declined;return false;
        }
        const auto begin=Ticks();++counts.eligible;
        try{
            bool donated=false;
            BrushLabOwned::Version stamp{};
            uint64_t sequence=0;
            BrushLabOwned::Submission submit;
            if(shared){
                auto command=shared->ForCpu(job);
                if (!command) { ++counts.declined; return false; }
                if (shared->field) sharedGpu_.RecordFieldCpuCopy(command->Pixels());
                stamp=command->Stamp();sequence=command->Sequence();
                Stage timing(&counts.submitTicks);submit=pool_.Submit(command);
            }else{
                auto command=CopyCheckedBounds<true>(job,epoch,true,&output);
                donated=command.UsedDonor();stamp=command.Stamp();sequence=command.Sequence();
                Stage timing(&counts.submitTicks);submit=pool_.Submit(std::move(command));
            }
            if(submit.admission!=BrushLabOwned::Admission::Accepted){++counts.declined;return false;}
            BrushLabOwned::PublicationCursor cursor(stamp,sequence);
            bool ready;{Stage timing(&counts.waitTicks);ready=submit.ticket->Wait(std::chrono::milliseconds(2));}
            if(!ready){submit.ticket->Cancel();++counts.timeouts;return false;}
            std::vector<BrushLabOwned::Pixel> result;
            {Stage timing(&counts.checkTicks);
            if(!cursor.Take(*submit.ticket,result)){++counts.declined;return false;}
            // Check the first accepted output against the exact installed R67
            // owned scalar kernel. Native Batch's own reference check remains.
            if(counts.cpuSucceeded.load()==0){
                if(!scalar){++counts.errors;return false;}
                for(const auto& r:job.rows)for(size_t x=0;x<r.geometry[1];++x){const size_t at=r.geometry[0]+x;
                    const auto expected=scalar(job,r,x,job.before[at]);
                    if(expected.alpha!=result[at].alpha||expected.rgb!=result[at].rgb){++counts.mismatches;Enable(false);return false;}
                }
            }
            }
            Stage timing(&counts.publishTicks);
            std::lock_guard<std::mutex> lock(publication_);
            if(!active.load()||epoch_.load()!=epoch || (shared && (!sharedGpu_.Current(shared->generation) ||
               !shared->Matches(BrushLabSharedGpu::RegionScope::Current())))){
                ++counts.declined;return false;
            }
            // /MD release vector ABI is proven separately. Only the synchronous
            // owner touches the caller's result vector; workers never see it.
            static_assert(std::is_same<BrushLabOwned::Pixel,Pixel>::value,"owner vector swap requires identical type");
            output.swap(result);
            if(shared)sharedGpu_.RecordCpu(output.size());
            else{
                ++counts.outputSwaps;counts.inPlacePixels+=output.size();
                if(donated)counts.inPlaceDonations.fetch_add(1,std::memory_order_relaxed);
            }
            ++counts.cpuSucceeded;counts.cpuPixels+=output.size();counts.cpuTicks+=uint64_t(Ticks()-begin);return true;
        }catch(...){++counts.errors;return false;}
    }
    bool Dispatch(WorkerFunction original,ScalarFunction scalar,bool caller,void* worker,const Job& job,std::vector<Pixel>& output,unsigned budget){
        if(!active.load(std::memory_order_acquire)||!caller)return original(worker,job,output,budget);
        BrushLabTelemetry::NotifyActivity();
        DWORD error=GetLastError();bool result=false;
        const auto now=GetTickCount64();
        // R67's caller treats any successful service result as GPU success.
        // Keep a separate three-failure/2-second GPU cooldown so a successful
        // CPU replacement cannot repeatedly clear GPU failure backoff.
        const bool cooling = worker != nullptr && now < gpuRetryAfter_.load(std::memory_order_acquire);
        if(cooling){++counts.gpuCooldownSkipped;}
        else {
            const auto region=BrushLabSharedGpu::RegionScope::Current();
            if(region){
                const auto shared=sharedGpu_.Try(job,output,region,budget,scalar);
                if(shared.route!=BrushLabSharedGpu::Route::Bypass){
                    if(shared.route==BrushLabSharedGpu::Route::Published){
                        gpuFailures_.store(0,std::memory_order_release);
                        gpuRetryAfter_.store(0,std::memory_order_release);
                    }
                    ++counts.calls;
                    const bool accepted=shared.route==BrushLabSharedGpu::Route::Published ||
                                        CpuAfterRefusal(job,output,scalar,&shared);
                    if(!accepted && job.before.size()>=4096 && job.before.size()<8192)
                        smallWorkerDeclines.Record(false,Bounds(job));
                    SetLastError(error);return accepted;
                }
            }
            // In Bridge V1 delegated mode (worker == nullptr), CSPMOD's legacy GPU
            // worker is retired and SharedGpuService is the sole GPU owner. Do not
            // invoke the retired original stub or trip a second staggered 2s cooldown.
            if(worker == nullptr){
                ++counts.calls;
                const bool accepted=CpuAfterRefusal(job,output,scalar);
                if(!accepted && job.before.size()>=4096 && job.before.size()<8192)
                    smallWorkerDeclines.Record(false,Bounds(job));
                SetLastError(error);return accepted;
            }
            SetLastError(error);const auto begin=Ticks();
            result=original(worker,job,output,budget);
            error=GetLastError();counts.originalTicks+=uint64_t(Ticks()-begin);
            if(result){gpuFailures_.store(0,std::memory_order_release);gpuRetryAfter_.store(0,std::memory_order_release);}
            else {
                ++counts.gpuRefused;
                if(gpuFailures_.fetch_add(1,std::memory_order_acq_rel)+1>=3){
                    gpuFailures_.store(0,std::memory_order_release);
                    gpuRetryAfter_.store(now+2000,std::memory_order_release);
                }
            }
        }
        ++counts.calls;
        if(result){++counts.gpuSucceeded;SetLastError(error);return true;}
        const bool accepted=CpuAfterRefusal(job,output,scalar);
        if (!accepted && job.before.size() >= 4096 && job.before.size() < 8192)
            smallWorkerDeclines.Record(cooling, Bounds(job));
        SetLastError(error);return accepted;
    }
    void RequestSnapshots(){std::lock_guard<std::mutex> lock(captureMutex_);captures_={};captureCount_=0;snapshotRequested_=true;}
    size_t Captured(){std::lock_guard<std::mutex> lock(captureMutex_);return captureCount_;}
    bool ArmSmallInk(){
        std::lock_guard<std::mutex> lock(publication_);
        return active.load(std::memory_order_acquire) && smallInk_.Arm(epoch_.load());
    }
    void StopSmallInk(){smallInk_.Stop();}
    BrushLabSmallInk::Report SmallInkStatus(){return smallInk_.Status();}
    bool SaveSmallInk(const wchar_t* directory){return smallInk_.Save(directory);}
    void CaptureReference(const Job& job,const std::vector<Pixel>& reference)noexcept{
        const auto generation=smallInk_.PendingGeneration();
        CaptureLegacyReference(job,reference);
        if(generation && active.load(std::memory_order_acquire))smallInk_.Observe(generation,job,reference);
    }
private:
    void CaptureLegacyReference(const Job& job,const std::vector<Pixel>& reference)noexcept{
        if(!active.load()||!snapshotRequested_.load())return;
        ++counts.referenceCalls;
        try{
            std::unique_lock<std::mutex> lock(captureMutex_,std::try_to_lock);
            if(!lock.owns_lock()||captureCount_==captures_.size())return;
            if(!Bounds(job)||reference.size()!=job.before.size()){++counts.captureRefused;return;}
            // Keep one representative small batch; reserve the second slot
            // for a batch large enough to exercise the parallel candidate.
            if(captureCount_==1&&job.before.size()<8192)return;
            auto command=CopyCheckedBounds(job,epoch_.load());
            captures_[captureCount_++]={std::move(command),reference};
            if(captureCount_==captures_.size())snapshotRequested_=false;
        }catch(...){++counts.captureRefused;}
    }
public:
    bool Save(const wchar_t* directory){
        if(!directory || !directory[0])return false;
        std::lock_guard<std::mutex> lock(captureMutex_);bool ok=true;
        const auto stamp=GetTickCount64();
        const auto pid=GetCurrentProcessId();
        for(size_t i=0;i<captureCount_;++i){const auto& c=captures_[i];auto input=c.command->Source()->Input();
            wchar_t path[1300]{},partPath[1320]{};
            if(swprintf_s(path,L"%s\\owned-job-%lu-%llu-%zu.bin",directory,pid,stamp,i)<0 ||
               swprintf_s(partPath,L"%s.part",path)<0){ok=false;continue;}
            HANDLE file=CreateFileW(partPath,GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
            if(file==INVALID_HANDLE_VALUE){ok=false;continue;}
            bool fileOk=true;
            // 8 uint64 fields followed by exact arrays. Reference is from the
            // unchanged original NativeReference AFTER it returned.
            const uint64_t header[]={0x003938424f4a4c42ull,1,input.tip.size(),input.paper.size(),c.command->Rows().size(),c.command->Pixels(),sizeof(BrushLabOwned::Row),sizeof(Pixel)};
            auto write=[&](const void* data,size_t size){
                if(!fileOk)return;
                DWORD written=0;
                if(size>MAXDWORD||!WriteFile(file,data,DWORD(size),&written,nullptr)||written!=size)fileOk=false;
            };
            write(header,sizeof header);write(input.tip.data(),input.tip.size()*4);write(input.paper.data(),input.paper.size()*4);
            write(c.command->Rows().data(),c.command->Rows().size()*sizeof(BrushLabOwned::Row));
            write(c.command->Before().data(),c.command->Pixels()*sizeof(Pixel));write(c.reference.data(),c.reference.size()*sizeof(Pixel));
            if(fileOk && !FlushFileBuffers(file))fileOk=false;
            if(!CloseHandle(file))fileOk=false;
            if(fileOk && !MoveFileExW(partPath,path,MOVEFILE_WRITE_THROUGH))fileOk=false;
            if(!fileOk){DeleteFileW(partPath);ok=false;}
        }
        return ok;
    }
};
}
