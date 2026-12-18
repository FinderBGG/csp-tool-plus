#include "BrushGpuShadow.h"
#include "BrushHostAddressProfile.h"
#include "BrushOwnedSource.h"
#include "BrushRowKernel.h"
#include "BrushGpuCompute.h"
#include "BrushGpuReaderProfile.h"
#include "ChannelAProfileRuntime.h"
#include <atomic>
#include <mutex>
#include <memory>

namespace BrushGpuShadow {
thread_local bool observing=false;
namespace {
using BrushSampling::Load;
using BrushSampling::CtxLoad;
using BrushGpuCompute::Pixel;
using Job=BrushGpuCompute::Job;
BrushOwnedSource::Api api;
bool available=false;
std::atomic<bool> armed{false},workerRunning{false},ready{false},busy{false};
std::atomic<unsigned> budget{0},scanBudget{0};
std::atomic<uint64_t> attempted{0},captured{0},refused{0},rowsTotal{0},pixelsTotal{0},
                      mismatches{0},errors{0},sourceChanged{0},gpuMicros{0},copyMicros{0};
std::atomic<uint64_t> screened{0},skippedPaper{0},skippedFormat{0},skippedSource{0},skippedOther{0};
std::mutex queueMutex;
std::unique_ptr<Job> pending;
HANDLE wake=nullptr;
struct LastError {DWORD value=GetLastError();~LastError(){SetLastError(value);}};
bool Copy(void* to,const void* from,size_t bytes){
    SIZE_T read=0;return bytes&&ReadProcessMemory(GetCurrentProcess(),from,to,bytes,&read)&&read==bytes;
}
uint64_t Ticks(){LARGE_INTEGER q{};QueryPerformanceCounter(&q);return static_cast<uint64_t>(q.QuadPart);}
uint64_t Micros(uint64_t ticks){LARGE_INTEGER f{};QueryPerformanceFrequency(&f);return f.QuadPart>0?ticks*1000000/static_cast<uint64_t>(f.QuadPart):0;}
struct Frame {
    void* context=nullptr;void* image=nullptr;const void* paper=nullptr;
    int width=0,height=0,pw=0,ph=0,pitch=0;
    bool failed=false,initialized=false,ticket=false;
    const char* stage="no_rows";
    uint64_t copyTicks=0;
    Job job;
};
thread_local Frame* local=nullptr;
bool Take(std::atomic<unsigned>& remaining){
    auto n=remaining.load(std::memory_order_relaxed);
    while(n&&!remaining.compare_exchange_weak(n,n-1,std::memory_order_relaxed)){}
    return n!=0;
}
bool InitFrame(Frame& f,void* context,const uint8_t* c,const uint8_t* texture){
    f.stage="source_reader";
    auto* reader=Load<uint8_t*>(c,0xb8);uint8_t readerHeader[0x18]{};
    if(!reader||!Copy(readerHeader,reader,sizeof(readerHeader))||!Load<int>(readerHeader,0x14)||Load<int>(readerHeader,0x10)!=0)return false;
    f.image=Load<void*>(readerHeader,8);f.width=CtxLoad<int>(c,0x1fc);f.height=CtxLoad<int>(c,0x200);
    if(!f.image)return false;
    f.stage="source_output_alias";
    // Refuse obvious source/output aliasing. Shadow comparison does not prove
    // that different image objects cannot share pixels; it authorizes no commit.
    for(size_t offset:{size_t(0x148),size_t(0x150)}){
        uint8_t out[0x10]{};auto p=Load<void*>(c,offset);
        if(!p||!Copy(out,p,sizeof(out))||Load<void*>(out,8)==f.image)return false;
    }
    f.stage="source_dimensions";
    if(f.width<=0||f.height<=0||f.width>8192||f.height>8192||uint64_t(f.width)*f.height>BrushOwnedSource::maxPixels)return false;
    f.pw=texture?Load<int>(texture,0x70):1;f.ph=texture?Load<int>(texture,0x74):1;
    f.pitch=texture?Load<int>(texture,0x78):1;f.paper=texture?Load<void*>(texture,0x40):nullptr;
    f.stage="paper_dimensions";
    if(f.pw<=0||f.ph<=0||uint64_t(f.pw)*f.ph>BrushOwnedSource::maxPixels||f.pitch<f.pw||f.pitch>65536)return false;
    // Initial brush/palette previews can use a different texture path. Spend
    // one of the eight expensive attempts only after read-only eligibility.
    // Scan count is independently bounded; rejected prefixes never log per row.
    if(!Take(budget)){f.stage="attempt_budget";return false;}
    f.ticket=true;++attempted;
    f.stage="source_snapshot";
    if(!BrushOwnedSource::Snapshot(api,f.image,f.width,f.height,f.job.tip,Copy,&f.stage))return false;
    f.stage="paper_snapshot";
    f.job.paper.resize(size_t(f.pw)*f.ph);
    if(texture){
        std::vector<uint8_t> bytes(f.pw);
        for(int y=0;y<f.ph;++y){
            if(!Copy(bytes.data(),static_cast<const uint8_t*>(f.paper)+size_t(y)*f.pitch,bytes.size()))return false;
            for(int x=0;x<f.pw;++x)f.job.paper[size_t(y)*f.pw+x]=bytes[x];
        }
    }
    f.context=context;f.initialized=true;return true;
}
bool Describe(Frame& f,void* context,int32_t first,int32_t last,int32_t y,
              BrushGpuCompute::Row& row,const void*& alpha,const void*& rgb){
    const int64_t length=int64_t(last)-first+1;
    f.stage="row_context";
    uint8_t c[0x2a8]{};
    if(length<=0||length>4096||!Copy(c,context,sizeof(c)))return false;
    const uint32_t flags=CtxLoad<uint32_t>(c,0x22c);
    f.stage="format_or_dependency";
    if(!CtxLoad<int>(c,0x1d0)||!(flags&0x10)||(flags&0x20)||Load<int>(c,0x90)||
       CtxLoad<uint32_t>(c,0x1e4)>32768||CtxLoad<uint32_t>(c,0x1e0)>32768||CtxLoad<int>(c,0x2a0)||Load<void*>(c,0x158)||
       (!CtxLoad<int>(c,0x26c)&&CtxLoad<int>(c,0x268)&&CtxLoad<int>(c,0x1f4)))return false;
    for(size_t o:{size_t(0x24c),size_t(0x250),size_t(0x254),size_t(0x25c),size_t(0x260),size_t(0x264)})if(CtxLoad<uint32_t>(c,o)>255)return false;
    const bool textured=CtxLoad<int>(c,0x1e8)!=0;uint8_t t[0x90]{};BrushRow::Texture texture;
    f.stage="paper_header";
    if(textured&&!Copy(t,Load<void*>(c,0x38),sizeof(t)))return false;
    f.stage="paper_format";
    if(textured&&!texture.Init(t,first,last,y))return false;
    if(!f.initialized){if(!InitFrame(f,context,c,textured?t:nullptr))return false;}
    else {
        f.stage="source_or_paper_changed";
        uint8_t r[0x10]{};
        if(f.context!=context||!Copy(r,Load<void*>(c,0xb8),sizeof(r))||Load<void*>(r,8)!=f.image||
           f.width!=CtxLoad<int>(c,0x1fc)||f.height!=CtxLoad<int>(c,0x200)||
           (textured&&(f.paper!=Load<void*>(t,0x40)||f.pw!=Load<int>(t,0x70)||f.ph!=Load<int>(t,0x74)||f.pitch!=Load<int>(t,0x78)))||
           (!textured&&f.paper))return false;
    }
    uint8_t ar[0x68]{},cr[0x68]{};
    f.stage="row_output";
    if(!Copy(ar,Load<void*>(c,0x148),sizeof(ar))||!Copy(cr,Load<void*>(c,0x150),sizeof(cr)))return false;
    alpha=Load<void*>(ar,0x58);rgb=Load<void*>(cr,0x60);if(!alpha||!rgb)return false;
    row={};row.geometry[0]=uint32_t(f.job.before.size());row.geometry[1]=uint32_t(length);
    row.geometry[2]=f.width;row.geometry[3]=f.height;
    row.flags[0]=CtxLoad<int>(c,0x230)!=0;row.flags[1]=CtxLoad<int>(c,0x234)!=0;
    for(unsigned i=0;i<4;++i){const size_t base=i<2?0x20c:0x21c,xy=(i&1)*4;
        row.origin[i]=CtxLoad<int>(c,base+xy);row.step[i]=CtxLoad<int>(c,base+8+xy);}
    row.ink[0]=CtxLoad<uint32_t>(c,0x1e4);row.ink[1]=CtxLoad<uint32_t>(c,0x1e0);
    row.ink[2]=CtxLoad<int>(c,0x1dc)!=0;row.ink[3]=textured;
    for(unsigned i=0;i<2;++i)row.colors[i]=BrushRow::PackColor(CtxLoad<uint32_t>(c,0x24c+16*i),CtxLoad<uint32_t>(c,0x250+16*i),CtxLoad<uint32_t>(c,0x254+16*i));
    row.colors[2]=textured?Load<uint32_t>(t,0x4c):0;row.colors[3]=textured&&Load<int>(t,0x54)==0;
    row.paper[0]=f.pw;row.paper[1]=f.ph;
    if(textured){row.paper[2]=Load<int>(t,0x68);row.paper[3]=Load<int>(t,0x6c);
        const uint64_t du=Load<uint64_t>(t,0x60),dv=Load<uint64_t>(t,0x58);
        row.affine[0]=uint32_t(du);row.affine[1]=uint32_t(du>>32);row.affine[2]=uint32_t(dv);row.affine[3]=uint32_t(dv>>32);}
    row.location[0]=first;row.location[1]=y;return true;
}
bool ReadOutput(std::vector<Pixel>& output,size_t index,size_t count,const void* alpha,const void* rgb){
    std::vector<uint16_t> a(count);std::vector<uint32_t> c(count);
    if(!Copy(a.data(),alpha,a.size()*2)||!Copy(c.data(),rgb,c.size()*4))return false;
    for(size_t i=0;i<count;++i)output[index+i]={a[i],c[i]};return true;
}
DWORD WINAPI Worker(void*){
    try {
        BrushGpuCompute::Device gpu;ready=true;
        CspPlus::CspPlusHost::Logf("BrushGpuShadow","Brush GPU shadow ready: owned data, row-list affine compute, comparison only; no canvas writes");
        for(;;){
            std::unique_ptr<Job> job;
            {std::lock_guard<std::mutex> lock(queueMutex);job=std::move(pending);}
            if(job){
                const auto start=Ticks();const auto result=gpu.Run(*job);gpuMicros+=Micros(Ticks()-start);
                uint64_t diff=0;for(size_t i=0;i<result.size();++i)if(result[i].alpha!=job->after[i].alpha||result[i].rgb!=job->after[i].rgb)++diff;
                mismatches+=diff;pixelsTotal+=result.size();rowsTotal+=job->rows.size();++captured;busy=false;
                CspPlus::CspPlusHost::Logf("BrushGpuShadow","Brush GPU shadow comparison: rows=%llu pixels=%llu mismatches=%llu; no pixels or coordinates logged",
                    static_cast<unsigned long long>(job->rows.size()),static_cast<unsigned long long>(result.size()),static_cast<unsigned long long>(diff));
            }
            if(!armed.load()&&!busy.load())break;
            WaitForSingleObject(wake,100);
        }
    }catch(HRESULT hr){
        CspPlus::CspPlusHost::Logf("BrushGpuShadow","Brush GPU shadow worker stopped: HRESULT=0x%08lx; native drawing retained",hr);
        ++errors;armed=false;ready=false;std::lock_guard<std::mutex> lock(queueMutex);pending.reset();busy=false;
    }catch(...){
        CspPlus::CspPlusHost::Logf("BrushGpuShadow","Brush GPU shadow worker stopped: allocation or unexpected exception; native drawing retained");
        ++errors;armed=false;ready=false;std::lock_guard<std::mutex> lock(queueMutex);pending.reset();busy=false;
    }
    ready=false;workerRunning=false;Report();return 0;
}
}
void Init(){
    available=false;
    const bool useProfileV2=!ChannelAClean::IsCsp515()&&ChannelAClean::ProfileCache::Instance().HasVerifiedBrushLab();
    if(!ChannelAClean::IsCsp515()&&!useProfileV2)return;
    BrushSampling::SetUdm405ContextLayout(ChannelAClean::IsUdm());
    const auto base=CspPlus::CspPlusHooks::GetBaseAddr();
    uintptr_t rConstruct=BrushHostProfile::Vram::ReaderConstruct;
    uintptr_t rBegin=BrushHostProfile::Vram::ReaderBegin;
    uintptr_t rSeek=BrushHostProfile::Vram::ReaderSeek;
    uintptr_t rDestroy=BrushHostProfile::Vram::ReaderDestroy;
    if(useProfileV2){
        auto& session=ChannelAClean::ProfileCache::Instance();
        if(!session.HasVerifiedBrushLab())return;
        rConstruct=session.LookupBrushLabRva("Vram.ReaderConstruct");
        rBegin=session.LookupBrushLabRva("Vram.ReaderBegin");
        rSeek=session.LookupBrushLabRva("Vram.ReaderSeek");
        rDestroy=session.LookupBrushLabRva("Vram.ReaderDestroy");
        if(!rConstruct||!rBegin||!rSeek||!rDestroy){
            CspPlus::CspPlusHost::Logf("BrushGpuShadow","Brush GPU shadow unavailable: Profile v2 missing Vram.Reader* RVAs; original drawing retained");return;
        }
    }else{
        for(const auto& g:BrushGpuReaderProfile::guards){
            uint8_t bytes[4096];if(g.size>sizeof(bytes)||!ChannelAClean::SafeRead(base+g.rva,bytes,g.size)||std::memcmp(bytes,g.bytes,g.size)){
                CspPlus::CspPlusHost::Logf("BrushGpuShadow","Brush GPU shadow unavailable: native read-only reader differs; original drawing retained");return;
            }
        }
    }
    api.construct=reinterpret_cast<decltype(api.construct)>(base+rConstruct);
    api.begin=reinterpret_cast<decltype(api.begin)>(base+rBegin);
    api.seek=reinterpret_cast<decltype(api.seek)>(base+rSeek);
    api.destroy=reinterpret_cast<decltype(api.destroy)>(base+rDestroy);
    available=true;
    CspPlus::CspPlusHost::Logf("BrushGpuShadow","Brush GPU shadow initialized: dormant, %s read-only reader guards passed; native pixel path retained",ChannelAClean::HostDisplayName().c_str());
}
void Arm(){
    if(!available||workerRunning.exchange(true))return;
    if(!wake)wake=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    if(!wake){workerRunning=false;return;}
    budget=8;scanBudget=16384;armed=true;
    auto thread=CreateThread(nullptr,0,Worker,nullptr,0,nullptr);
    if(thread)CloseHandle(thread);else {armed=false;workerRunning=false;}
}
void Stop(){armed=false;if(wake)SetEvent(wake);}
void Report(){
    CspPlus::CspPlusHost::Logf("BrushGpuShadow","Brush GPU shadow selection: screened=%llu skipped_paper=%llu skipped_format=%llu skipped_source=%llu skipped_other=%llu; max_scans_per_capture=16384 max_attempts_per_capture=8",
        static_cast<unsigned long long>(screened.load()),static_cast<unsigned long long>(skippedPaper.load()),
        static_cast<unsigned long long>(skippedFormat.load()),static_cast<unsigned long long>(skippedSource.load()),static_cast<unsigned long long>(skippedOther.load()));
    CspPlus::CspPlusHost::Logf("BrushGpuShadow","Brush GPU shadow totals: attempted=%llu compared=%llu refused=%llu rows=%llu pixels=%llu mismatches=%llu source_changed=%llu errors=%llu owner_copy_us=%llu gpu_worker_us=%llu; shadow_only=1",
        static_cast<unsigned long long>(attempted.load()),static_cast<unsigned long long>(captured.load()),static_cast<unsigned long long>(refused.load()),
        static_cast<unsigned long long>(rowsTotal.load()),static_cast<unsigned long long>(pixelsTotal.load()),static_cast<unsigned long long>(mismatches.load()),
        static_cast<unsigned long long>(sourceChanged.load()),static_cast<unsigned long long>(errors.load()),static_cast<unsigned long long>(copyMicros.load()),static_cast<unsigned long long>(gpuMicros.load()));
}
Region::Region(void* context) noexcept {
    LastError error;previous=local;local=nullptr;observing=false;
    if(!context||!ready.load(std::memory_order_relaxed)||!armed.load(std::memory_order_relaxed)||!budget.load()||!scanBudget.load()||busy.exchange(true))return;
    if(!Take(scanBudget)){busy=false;return;}
    ++screened;
    try {auto frame=new Frame;frame->context=context;local=frame;current=frame;observing=true;}
    catch(...){++refused;busy=false;}
}
Region::~Region(){
    LastError error;local=static_cast<Frame*>(previous);observing=local&&!local->failed;if(!current)return;
    std::unique_ptr<Frame> f(static_cast<Frame*>(current));
    try {
        if(!f->ticket){
            if(!strncmp(f->stage,"paper_",6))++skippedPaper;
            else if(!strcmp(f->stage,"format_or_dependency"))++skippedFormat;
            else if(!strncmp(f->stage,"source_",7))++skippedSource;
            else ++skippedOther;
            busy=false;return;
        }
        if(!ready.load()||f->failed||!f->initialized||f->job.rows.empty()){
            CspPlus::CspPlusHost::Logf("BrushGpuShadow","Brush GPU shadow refused: stage=%s rows=%llu; native drawing retained",f->stage,static_cast<unsigned long long>(f->job.rows.size()));
            ++refused;busy=false;return;
        }
        const auto begin=Ticks();std::vector<uint32_t> after;
        const bool stable=BrushOwnedSource::Snapshot(api,f->image,f->width,f->height,after,Copy,&f->stage)&&after==f->job.tip;
        f->copyTicks+=Ticks()-begin;copyMicros+=Micros(f->copyTicks);
        if(!stable){CspPlus::CspPlusHost::Logf("BrushGpuShadow","Brush GPU shadow refused: source changed or final read failed, stage=%s; native drawing retained",f->stage);++sourceChanged;++refused;busy=false;return;}
        // Drop all native addresses before handing owned arrays to the worker.
        auto job=std::make_unique<Job>(std::move(f->job));
        {std::lock_guard<std::mutex> lock(queueMutex);pending=std::move(job);}
        SetEvent(wake);
    }catch(...){++refused;busy=false;}
}
Row::Row(void* context,int32_t first,int32_t last,int32_t y) noexcept {
    if(!local||local->failed)return;LastError error;auto& f=*local;const auto begin=Ticks();
    try {
        BrushGpuCompute::Row row{};
        if(!Describe(f,context,first,last,y,row,alpha,rgb)||f.job.rows.size()>=4096||
           f.job.before.size()+row.geometry[1]>1024*1024){f.failed=true;return;}
        index=row.geometry[0];count=row.geometry[1];
        f.stage="row_pixel_copy";
        f.job.before.resize(size_t(index)+count);f.job.after.resize(size_t(index)+count);
        if(!ReadOutput(f.job.before,index,count,alpha,rgb)){f.failed=true;return;}
        f.job.rows.push_back(row);owner=&f;
    }catch(...){f.stage="row_allocation_or_exception";f.failed=true;}
    f.copyTicks+=Ticks()-begin;
}
Row::~Row(){
    if(!owner)return;LastError error;auto& f=*static_cast<Frame*>(owner);const auto begin=Ticks();
    try {if(!ReadOutput(f.job.after,index,count,alpha,rgb))f.failed=true;}catch(...){f.failed=true;}
    f.copyTicks+=Ticks()-begin;
}
}
