// Included after capture admission helpers, before the existing queue hooks.
// Native objects are read only within a live native call; no reference is retained.
namespace Cost {
enum Stage:unsigned {Controller,Configure,Prepare,Job,Worker,Complete,Alternate,Notify,Copy,Enqueue,Cancel,Stages};
constexpr const char* Names[]={"controller","configure","prepare","job","worker","complete","alternate","notify","copy","enqueue","cancel"};
constexpr unsigned Limit=65536;
std::atomic<bool> mode{false};bool captureMode=false;
struct Event {
    uint64_t id=0,parent=0,controller=0,manager=0,request=0,control=0,source=0,sourceControl=0,task=0,result=0,configuration=0;
    int64_t begin=0,end=0;uint64_t cyclesBegin=0,cyclesEnd=0;
    uint32_t thread=0,stage=0,caller=0,channel=0,flags=0,route=0;
    int32_t width=0,height=0,format=0,option6=0,option7=0,option8=0,status=-1;
};
struct Bin {std::atomic<uint64_t> calls{0},returned{0},exceptions{0},ticks{0},cycles{0},cyclesKnown{0};void Reset()noexcept{calls=0;returned=0;exceptions=0;ticks=0;cycles=0;cyclesKnown=0;}} bins[Stages];
Event events[Limit];std::atomic<uint64_t> next{0};
struct Frame {Event event{};Frame* previous=nullptr;uint64_t epoch=0,index=0;bool admitted=false;};
thread_local Frame* current=nullptr;
using ControllerFn=uintptr_t(*)(void*,void*,void*,double,int32_t,int32_t);
using SubtoolFn=uintptr_t(*)(void*,int32_t,int32_t,void*,double);
using ConfigureFn=uintptr_t(*)(void*,int32_t,int32_t,int32_t,void*,int32_t,int32_t,int32_t);
using ThreeFn=uintptr_t(*)(void*,void*,void*);
using TwoFn=uintptr_t(*)(void*,void*);
ControllerFn controllerOriginal=nullptr;ConfigureFn configureOriginal=nullptr;
SubtoolFn subtoolOriginal=nullptr;
ThreeFn prepareOriginal=nullptr,copyOriginal=nullptr;
TwoFn jobOriginal=nullptr,workerOriginal=nullptr,completeOriginal=nullptr,alternateOriginal=nullptr,notifyOriginal=nullptr;
bool Begin(Frame& f,Stage stage,uintptr_t caller)noexcept {
    if(!mode.load(std::memory_order_relaxed))return false;
    const auto error=GetLastError();const auto epoch=activeEpoch.load(std::memory_order_seq_cst);
    if(!epoch||!RegisterEpoch(epoch)){SetLastError(error);return false;}
    const auto now=Qpc();
    if(now<captureStart||now>=captureDeadline){writers.fetch_sub(1,std::memory_order_seq_cst);SetLastError(error);return false;}
    f.admitted=true;f.epoch=epoch;f.index=next.fetch_add(1,std::memory_order_relaxed);f.previous=current;
    auto& e=f.event;e.id=f.index+1;e.stage=stage;e.begin=now;e.thread=GetCurrentThreadId();e.caller=Caller(caller);
    if(current&&current->epoch==epoch){e.parent=current->event.id;e.controller=current->event.controller;e.manager=current->event.manager;e.task=current->event.task;}
    current=&f;SetLastError(error);return true;
}
void Tick(Frame& f)noexcept {
    if(!f.admitted)return;const auto error=GetLastError();
    if(QueryThreadCycleTime(GetCurrentThread(),&f.event.cyclesBegin))f.event.flags|=8;
    f.event.begin=Qpc();SetLastError(error);
}
void End(Frame& f,bool returned,uintptr_t result)noexcept {
    if(!f.admitted)return;const auto error=GetLastError();auto& e=f.event;e.end=Qpc();
    if(QueryThreadCycleTime(GetCurrentThread(),&e.cyclesEnd))e.flags|=16;
    e.result=result;e.flags|=returned?32u:64u;
    auto& b=bins[e.stage];++b.calls;if(returned)++b.returned;else ++b.exceptions;
    if(e.end>=e.begin)b.ticks+=uint64_t(e.end-e.begin);
    if((e.flags&24)==24&&e.cyclesEnd>=e.cyclesBegin){++b.cyclesKnown;b.cycles+=e.cyclesEnd-e.cyclesBegin;}
    if(f.index<Limit)events[f.index]=e;
    current=f.previous;f.admitted=false;writers.fetch_sub(1,std::memory_order_seq_cst);SetLastError(error);
}
bool Pair(void* input,uint64_t& object,uint64_t& control)noexcept {
    __try {if(!input)return false;const auto* p=static_cast<const uintptr_t*>(input);object=p[0];control=p[1];return object&&control;}
    __except(EXCEPTION_EXECUTE_HANDLER){object=control=0;return false;}
}
void Request(Frame& f,void* pair)noexcept {if(Pair(pair,f.event.request,f.event.control))f.event.flags|=1;}
void Manager(Frame& f,void* manager)noexcept {
    auto& e=f.event;e.manager=reinterpret_cast<uintptr_t>(manager);
    __try {if(!manager)return;auto* p=static_cast<const uint8_t*>(manager);e.request=*reinterpret_cast<const uintptr_t*>(p+0x28);e.control=*reinterpret_cast<const uintptr_t*>(p+0x30);e.task=*reinterpret_cast<const uintptr_t*>(p+0x38);e.flags|=2;}
    __except(EXCEPTION_EXECUTE_HANDLER){e.request=e.control=e.task=0;}
}
void Channel(Frame& f)noexcept {
    auto& e=f.event;if(!e.controller||e.caller!=BrushLabProfileV2::Active().preview.PropConfigureReturn)return;
    unsigned matches=0;
    // Controller owns these pairs during its actual native frame. A pointer
    // match is a channel observation, never a semantic content/cache key.
    for(unsigned n=0;n<3;++n){uint64_t object=0,control=0;if(Pair(reinterpret_cast<void*>(e.controller+0x148+16*n),object,control)&&object==e.request){++matches;e.channel=n+1;e.control=control;}}
    if(matches==1)e.flags|=4;else {e.channel=0;e.control=0;}
}
void Route(Frame& f,const BrushLabPreviewRoute::Frame& route,const BrushLabPreviewRoute::Proof& proof)noexcept {
    if(!f.admitted||!proof.known)return;
    auto& e=f.event;e.route=route.kind;e.channel=proof.channel;e.controller=reinterpret_cast<uintptr_t>(route.controller);
    e.manager=reinterpret_cast<uintptr_t>(proof.manager.object);e.request=reinterpret_cast<uintptr_t>(proof.request.object);e.control=reinterpret_cast<uintptr_t>(proof.request.control);
    e.source=reinterpret_cast<uintptr_t>(proof.source.object);e.sourceControl=reinterpret_cast<uintptr_t>(proof.source.control);
    e.configuration=route.configuration;e.flags|=256;
}
void Reset()noexcept {next=0;for(auto& b:bins)b.Reset();captureMode=mode.load();}
bool Write(FILE* file)noexcept {
    const auto count=next.load();fprintf(file,"# cost_schema=csp-brush-cost-r86\n# cost_mode=%u\n# cost_capacity=%u\n# cost_entries=%llu\n# cost_overflow=%llu\n# cost_cycles_are_thread_cycles_not_seconds=1\n# cost_timing_includes_nested_observer_overhead=1\n# cost_resource_semantic_versions=unknown\n# cost_notification_is_not_screen_publication=1\n# cost_pair_addresses_are_observations_not_permanent_ids=1\n# cost_flags=1:pair_read;2:manager_read;4:unique_controller_channel;8:cycles_begin;16:cycles_end;32:returned;64:exception;128:source_pair_read;256:strong_native_frame;512:completed_configuration_same_frame\n# cost_real_route_enqueue_return_fence=1\n# cost_route_1=property_118eac0\n# cost_route_2=subtool_106bb20\n",captureMode?1:0,Limit,count,count>Limit?count-Limit:0);
    for(unsigned i=0;i<Stages;++i){const auto& b=bins[i];fprintf(file,"# cost_%s=%llu:%llu:%llu:%llu:%llu:%llu\n",Names[i],b.calls.load(),b.returned.load(),b.exceptions.load(),b.ticks.load(),b.cycles.load(),b.cyclesKnown.load());}
    fprintf(file,"id,parent,stage,thread,caller,controller,channel,manager,request,control,source,source_control,task,width,height,format,option6,option7,option8,status,flags,result,begin_qpc,end_qpc,cycles_begin,cycles_end,route,configuration\n");
    for(uint64_t i=0;i<std::min<uint64_t>(count,Limit);++i){const auto& e=events[i];fprintf(file,"%llu,%llu,%s,%u,%u,%llu,%u,%llu,%llu,%llu,%llu,%llu,%llu,%d,%d,%d,%d,%d,%d,%d,%u,%llu,%lld,%lld,%llu,%llu,%u,%llu\n",e.id,e.parent,Names[e.stage],e.thread,e.caller,e.controller,e.channel,e.manager,e.request,e.control,e.source,e.sourceControl,e.task,e.width,e.height,e.format,e.option6,e.option7,e.option8,e.status,e.flags,e.result,e.begin,e.end,e.cyclesBegin,e.cyclesEnd,e.route,e.configuration);}
    return !ferror(file);
}
__declspec(noinline) uintptr_t HookController(void* a,void* b,void* c,double d,int32_t e,int32_t g) {
    if(!previewEpoch.load(std::memory_order_relaxed)&&(!mode.load(std::memory_order_relaxed)||!activeEpoch.load(std::memory_order_relaxed)))return controllerOriginal(a,b,c,d,e,g);
    BrushLabPreviewRoute::Frame route;BrushLabPreviewRoute::Enter(route,BrushLabPreviewRoute::Property,a,e==0?1:g==0?2:3);
    Frame f;Begin(f,Controller,reinterpret_cast<uintptr_t>(_ReturnAddress()));
    f.event.controller=reinterpret_cast<uintptr_t>(a);uintptr_t result=0;bool returned=false;Tick(f);
    __try{result=controllerOriginal(a,b,c,d,e,g);returned=true;}__finally{End(f,returned,result);BrushLabPreviewRoute::Leave(route);}return result;
}
__declspec(noinline) uintptr_t HookSubtool(void* a,int32_t b,int32_t c,void* d,double e) {
    if(!previewEpoch.load(std::memory_order_relaxed)&&(!mode.load(std::memory_order_relaxed)||!activeEpoch.load(std::memory_order_relaxed)))return subtoolOriginal(a,b,c,d,e);
    BrushLabPreviewRoute::Frame route;BrushLabPreviewRoute::Enter(route,BrushLabPreviewRoute::Subtool,a,1);
    Frame f;Begin(f,Controller,reinterpret_cast<uintptr_t>(_ReturnAddress()));
    f.event.controller=reinterpret_cast<uintptr_t>(a);f.event.route=BrushLabPreviewRoute::Subtool;uintptr_t result=0;bool returned=false;Tick(f);
    __try{result=subtoolOriginal(a,b,c,d,e);returned=true;}__finally{End(f,returned,result);BrushLabPreviewRoute::Leave(route);}return result;
}
__declspec(noinline) uintptr_t HookConfigure(void* a,int32_t b,int32_t c,int32_t d,void* e,int32_t g,int32_t h,int32_t i) {
    if(!previewEpoch.load(std::memory_order_relaxed)&&(!mode.load(std::memory_order_relaxed)||!activeEpoch.load(std::memory_order_relaxed)))return configureOriginal(a,b,c,d,e,g,h,i);
    Frame f;Begin(f,Configure,reinterpret_cast<uintptr_t>(_ReturnAddress()));
    auto* route=BrushLabPreviewRoute::current;
    if(route){route->returned=false;route->consumed=false;route->configuration=f.admitted?f.event.id:0;
        route->configured=BrushLabPreviewRoute::ReadCurrent(*route,reinterpret_cast<uintptr_t>(_AddressOfReturnAddress()),Caller(reinterpret_cast<uintptr_t>(_ReturnAddress())),hostBase,a,e,false);}
    f.event.request=reinterpret_cast<uintptr_t>(a);f.event.width=b;f.event.height=c;f.event.format=d;f.event.option6=g;f.event.option7=h;f.event.option8=i;
    if(f.admitted){if(Pair(e,f.event.source,f.event.sourceControl))f.event.flags|=128;Channel(f);if(route)Route(f,*route,route->configured);}
    uintptr_t result=0;bool returned=false;Tick(f);
    __try{result=configureOriginal(a,b,c,d,e,g,h,i);returned=true;}__finally{if(route)route->returned=returned;End(f,returned,result);}return result;
}
__declspec(noinline) uintptr_t HookPrepare(void* a,void* b,void* c) {
    if(!mode.load(std::memory_order_relaxed)||!activeEpoch.load(std::memory_order_relaxed))return prepareOriginal(a,b,c);
    Frame f;if(!Begin(f,Prepare,reinterpret_cast<uintptr_t>(_ReturnAddress())))return prepareOriginal(a,b,c);
    Request(f,b);if(Pair(c,f.event.source,f.event.sourceControl))f.event.flags|=128;
    uintptr_t result=0;bool returned=false;Tick(f);
    __try{result=prepareOriginal(a,b,c);returned=true;}__finally{End(f,returned,result);}return result;
}
__declspec(noinline) uintptr_t HookJob(void* a,void* b) {
    if(!mode.load(std::memory_order_relaxed)||!activeEpoch.load(std::memory_order_relaxed))return jobOriginal(a,b);
    Frame f;if(!Begin(f,Job,reinterpret_cast<uintptr_t>(_ReturnAddress())))return jobOriginal(a,b);
    Manager(f,a);f.event.task=reinterpret_cast<uintptr_t>(b);
    uintptr_t result=0;bool returned=false;Tick(f);
    __try{result=jobOriginal(a,b);returned=true;}__finally{End(f,returned,result);}return result;
}
__declspec(noinline) uintptr_t HookWorker(void* a,void* b) {
    if(!mode.load(std::memory_order_relaxed)||!activeEpoch.load(std::memory_order_relaxed))return workerOriginal(a,b);
    Frame f;if(!Begin(f,Worker,reinterpret_cast<uintptr_t>(_ReturnAddress())))return workerOriginal(a,b);
    Request(f,b);uintptr_t result=0;bool returned=false;Tick(f);
    __try{result=workerOriginal(a,b);returned=true;}__finally{End(f,returned,result);}return result;
}
// These callbacks validate the event task against the manager themselves. The
// entry snapshot becomes an accepted completion only when the native result is 1.
#define BRUSHLAB_COST_MANAGER_HOOK(Name,StageName,Original) \
__declspec(noinline) uintptr_t Name(void* a,void* b){ \
    if(!mode.load(std::memory_order_relaxed)||!activeEpoch.load(std::memory_order_relaxed))return Original(a,b); \
    Frame f;if(!Begin(f,StageName,reinterpret_cast<uintptr_t>(_ReturnAddress())))return Original(a,b); \
    Manager(f,a);uintptr_t result=0;bool returned=false;Tick(f); \
    __try{result=Original(a,b);returned=true;}__finally{End(f,returned,result);}return result;}
BRUSHLAB_COST_MANAGER_HOOK(HookComplete,Complete,completeOriginal)
BRUSHLAB_COST_MANAGER_HOOK(HookAlternate,Alternate,alternateOriginal)
BRUSHLAB_COST_MANAGER_HOOK(HookNotify,Notify,notifyOriginal)
#undef BRUSHLAB_COST_MANAGER_HOOK
__declspec(noinline) uintptr_t HookCopy(void* a,void* b,void* c) {
    if(!mode.load(std::memory_order_relaxed)||!activeEpoch.load(std::memory_order_relaxed))return copyOriginal(a,b,c);
    Frame f;if(!Begin(f,Copy,reinterpret_cast<uintptr_t>(_ReturnAddress())))return copyOriginal(a,b,c);
    f.event.request=reinterpret_cast<uintptr_t>(a);uintptr_t result=0;bool returned=false;Tick(f);
    __try{result=copyOriginal(a,b,c);returned=true;}__finally{End(f,returned,result);}return result;
}
}
