#include "BrushRouteDiagnostics.h"
#include "BrushHostAddressProfile.h"
#include "BrushRouteProfile.h"
#include "BrushRegionObservation.h"
#include "BrushRouteAggregate.h"
#include "BrushGpuShadow.h"
#include "BrushGpuBatch.h"
#include "CspModBrushBridgeInternal.h"
#include <intrin.h>
#include "ChannelAProfileRuntime.h"
#include <windowsx.h>
#include <mmsystem.h>
#include <sddl.h>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <new>
#include <string>
#include <vector>

namespace BrushRouteDiagnostics {
namespace {
constexpr uint32_t capacity=65536;
constexpr DWORD captureMs=45000;
// Only timings, message kinds and Boolean comparisons are retained. No cursor,
// canvas coordinates, pressure values, key text, document or window titles.
struct Record {
    int64_t begin,end;
    uint64_t window;
    uint32_t id,parent,thread,kind,event,flags,age,detail;
    int32_t result,after;
};
Record* records=nullptr;
std::atomic<bool> active{false},started{false};
std::atomic<uint32_t> writers{0},next{0};
thread_local uint32_t parentId=0;
thread_local uint32_t parentKind=0,parentEvent=0;
thread_local uint64_t parentWindow=0;
BrushRouteAggregate::Totals routeTotals;
int64_t stoppedQpc=0;
uintptr_t hostBase=0;
uintptr_t textBeginRva=BrushHostProfile::TextBegin;
uintptr_t textEndRva=BrushHostProfile::TextEnd;
constexpr wchar_t paintProperty[]=L"C9FB4C62-118E-4CAE-A5C4-576E35364137";
constexpr unsigned paintCapacity=512;
struct PaintIdentity {
    std::atomic<unsigned> state{0};
    uint64_t window=0;
    uint32_t second=0,thread=0,callbackRva=0,flags=0;
};
PaintIdentity paintIdentities[paintCapacity];
std::atomic<uint64_t> paintOverflow{0};
uint32_t HostRva(uintptr_t pointer){
    // Exact host .text range, paired with the existing full-body profile.
    return hostBase&&pointer>=hostBase+textBeginRva&&pointer<hostBase+textEndRva?
        static_cast<uint32_t>(pointer-hostBase):0;
}
__declspec(noinline) bool ReadPaintIdentity(const void* property,uintptr_t& callback,HWND& owner,uint32_t& flags){
    __try {
        const auto* p=static_cast<const uint8_t*>(property);
        std::memcpy(&callback,p+0x30,sizeof callback);
        std::memcpy(&flags,p+0xac,sizeof flags);
        std::memcpy(&owner,p+0xd0,sizeof owner);
        return true;
    }__except(GetExceptionCode()==EXCEPTION_ACCESS_VIOLATION||GetExceptionCode()==EXCEPTION_IN_PAGE_ERROR?
              EXCEPTION_EXECUTE_HANDLER:EXCEPTION_CONTINUE_SEARCH){return false;}
}
void ObservePaint(HWND window,unsigned second,uint32_t thread){
    if(second>=BrushRouteAggregate::Seconds)return;
    BrushRouteAggregate::Key key{};key.window=reinterpret_cast<uintptr_t>(window);key.thread=thread;key.event=second;
    const auto at=BrushRouteAggregate::Totals::Hash(key)%paintCapacity;
    for(unsigned offset=0;offset<paintCapacity;++offset){
        auto& item=paintIdentities[(at+offset)%paintCapacity];auto state=item.state.load(std::memory_order_acquire);
        if(state==2&&item.window==key.window&&item.second==second&&item.thread==thread)return;
        if(state!=0||!item.state.compare_exchange_strong(state,1,std::memory_order_acq_rel))continue;
        item.window=key.window;item.thread=thread;item.second=second;
        const auto property=GetPropW(window,paintProperty);
        if(property){
            item.flags|=1;uintptr_t callback=0;HWND owner=nullptr;uint32_t flags=0;
            if(ReadPaintIdentity(property,callback,owner,flags)){
                item.flags|=2;
                if(owner==window){
                    item.flags|=4;item.callbackRva=HostRva(callback);
                    if(item.callbackRva)item.flags|=8;
                    if(flags&0x80)item.flags|=16;
                    if(callback)item.flags|=32;
                }
            }
        }
        item.state.store(2,std::memory_order_release);return;
    }
    paintOverflow.fetch_add(1,std::memory_order_relaxed);
}
void ResetAccounting(int64_t begin,int64_t frequency){
    routeTotals.Reset(begin,frequency);stoppedQpc=0;paintOverflow=0;
    for(auto& item:paintIdentities){item.state=0;item.window=0;item.second=0;item.thread=0;item.callbackRva=0;item.flags=0;}
}
bool available=false;
HANDLE armEvent=nullptr;
using Window=LRESULT(CALLBACK*)(HWND,UINT,WPARAM,LPARAM);
using Event=uintptr_t(*)(void*,const void*);
using Dab=uintptr_t(*)(void*,int);
using Filter=int(*)(void*,int*,const double*,double,uint64_t,int,int,int64_t,int,void*);
Window windowOriginal=nullptr;
Event eventOriginal=nullptr;
Dab dabOriginal=nullptr;
Filter filterOriginal=nullptr;
using Quad=uintptr_t(*)(void*,const void*,int);
using Axis=uintptr_t(*)(void*,double,double,int,int);
using Row=void(*)(void*,int32_t,int32_t,int32_t);
using Cursor=uintptr_t(*)(void*,const void*);
Quad quadOriginal=nullptr;Axis axisOriginal=nullptr;
Row rowOriginal=nullptr;Cursor cursorOriginal=nullptr;
BrushRegionObservation::Totals regionTotals;
thread_local BrushRegionObservation::Local* regionLocal=nullptr;

struct RegionScope {
    BrushRegionObservation::Local local;
    BrushRegionObservation::Local* previous=nullptr;
    bool counted=false;
    explicit RegionScope(bool axis){
        if(!active.load(std::memory_order_acquire))return;
        writers.fetch_add(1,std::memory_order_acq_rel);
        if(!active.load(std::memory_order_acquire)){writers.fetch_sub(1,std::memory_order_release);return;}
        counted=true;previous=regionLocal;regionLocal=&local;
        ++local.n[axis?BrushRegionObservation::AxisRegions:BrushRegionObservation::QuadRegions];
    }
    ~RegionScope(){if(counted){regionTotals.Merge(local);regionLocal=previous;writers.fetch_sub(1,std::memory_order_release);}}
};

struct Scope {
    Record* record=nullptr;
    uint32_t previous=0,previousKind=0,previousEvent=0;
    uint64_t previousWindow=0;
    BrushRouteAggregate::Key key{};
    int64_t begin=0;
    unsigned second=BrushRouteAggregate::Seconds;
    bool counted=false;
    Scope(uint32_t kind,uint32_t event,uintptr_t caller=0,HWND window=nullptr) {
        if(!active.load(std::memory_order_acquire))return;
        writers.fetch_add(1,std::memory_order_acq_rel);
        if(!active.load(std::memory_order_acquire)){
            writers.fetch_sub(1,std::memory_order_release);return;
        }
        counted=true;
        previous=parentId;previousKind=parentKind;previousEvent=parentEvent;previousWindow=parentWindow;
        key.window=window?reinterpret_cast<uintptr_t>(window):parentWindow;
        key.thread=GetCurrentThreadId();key.kind=kind;key.event=event;
        key.parentKind=parentKind;key.parentEvent=parentEvent;key.callerRva=HostRva(caller);
        LARGE_INTEGER q{};QueryPerformanceCounter(&q);begin=q.QuadPart;second=routeTotals.Second(begin);
        // Detailed records have a separate quota each second. Aggregate timing
        // continues for every scope even after a second's sample budget is full.
        if(routeTotals.Sample(second)){
            const auto index=next.fetch_add(1,std::memory_order_relaxed);
            if(index<capacity){
                record=&records[index];*record={};record->id=index+1;record->kind=kind;record->event=event;
                record->thread=key.thread;record->parent=previous;record->begin=begin;record->window=key.window;
            }
        }
        // An unsampled direct parent is explicitly zero, never a stale ancestor.
        parentId=record?record->id:0;parentKind=kind;parentEvent=event;parentWindow=key.window;
    }
    ~Scope(){
        if(!counted)return;
        const auto error=GetLastError();
        LARGE_INTEGER q{};QueryPerformanceCounter(&q);
        if(record)record->end=q.QuadPart;
        routeTotals.Add(key,begin,q.QuadPart);
        parentId=previous;parentKind=previousKind;parentEvent=previousEvent;parentWindow=previousWindow;
        writers.fetch_sub(1,std::memory_order_release);
        SetLastError(error);
    }
};
bool Relevant(UINT message){
    return message==WM_MOUSEMOVE||message==WM_LBUTTONDOWN||message==WM_LBUTTONUP||
        message==WM_POINTERDOWN||message==WM_POINTERUPDATE||message==WM_POINTERUP||
        message==WM_PAINT||message==WM_TIMER||message==WM_CAPTURECHANGED||
        message==WM_CANCELMODE||message==WM_SETCURSOR||message==0x800c||message==0x7ff0;
}
LRESULT CALLBACK HookWindow(HWND window,UINT message,WPARAM wp,LPARAM lp){
    if(!active.load(std::memory_order_relaxed)||!Relevant(message))return windowOriginal(window,message,wp,lp);
    const DWORD error=GetLastError();
    Scope scope(1,message,reinterpret_cast<uintptr_t>(_ReturnAddress()),window);
    if(scope.counted&&message==WM_PAINT)ObservePaint(window,scope.second,scope.key.thread);
    if(auto r=scope.record){
        r->window=reinterpret_cast<uintptr_t>(window);
        r->age=timeGetTime()-static_cast<DWORD>(GetMessageTime());
        const auto extra=static_cast<uintptr_t>(GetMessageExtraInfo());
        if((extra&0xffffff00u)==0xff515700u)r->flags|=1;
        if(GetCapture()==window)r->flags|=16;
        if((message==WM_MOUSEMOVE||message==WM_LBUTTONDOWN||message==WM_LBUTTONUP)){
            if(wp&MK_LBUTTON)r->flags|=32;
            POINT point{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
            if(ClientToScreen(window,&point)){
                const DWORD packed=GetMessagePos();
                r->flags|=(point.x==GET_X_LPARAM(packed)&&point.y==GET_Y_LPARAM(packed))?2:4;
            }else r->flags|=8;
        }
    }
    SetLastError(error);
    const auto result=windowOriginal(window,message,wp,lp);
    if(auto r=scope.record){r->result=static_cast<int32_t>(result);}
    return result;
}
thread_local uintptr_t currentEventCaller=0;
uintptr_t HookEventBody(void* self,const void* raw,uintptr_t caller){
    if(!active.load(std::memory_order_relaxed))return eventOriginal(self,raw);
    const DWORD error=GetLastError();
    Scope scope(2,raw?*static_cast<const uint32_t*>(raw):0xffffffffu,caller);
    SetLastError(error);
    const auto result=eventOriginal(self,raw);
    if(scope.record)scope.record->result=static_cast<int32_t>(result);
    return result;
}
uintptr_t CallEventNext(void* self,const void* raw){
    return HookEventBody(self,raw,currentEventCaller);
}
uintptr_t HookEvent(void* self,const void* raw){
    const uintptr_t caller=reinterpret_cast<uintptr_t>(_ReturnAddress());
    if(const auto fn=CspModBrushBridgeImpl::GetEventHook()){
        const uintptr_t previousCaller=currentEventCaller;
        currentEventCaller=caller;
        uintptr_t result=0;
        __try{result=fn(&CallEventNext,self,raw,caller);}
        __finally{currentEventCaller=previousCaller;}
        return result;
    }
    return HookEventBody(self,raw,caller);
}
uintptr_t HookDab(void* self,int mode){
    if(!active.load(std::memory_order_relaxed))return dabOriginal(self,mode);
    const DWORD error=GetLastError();
    Scope scope(3,static_cast<uint32_t>(mode),reinterpret_cast<uintptr_t>(_ReturnAddress()));
    SetLastError(error);
    const auto result=dabOriginal(self,mode);
    if(scope.record)scope.record->result=static_cast<int32_t>(result);
    return result;
}
int HookFilter(void* self,int* event,const double* xy,double pressure,uint64_t time,int flags,int gate,int64_t interval,int bypass,void* out){
    if(!active.load(std::memory_order_relaxed))return filterOriginal(self,event,xy,pressure,time,flags,gate,interval,bypass,out);
    const DWORD error=GetLastError();
    Scope scope(4,event?static_cast<uint32_t>(*event):0xffffffffu,reinterpret_cast<uintptr_t>(_ReturnAddress()));
    if(auto r=scope.record){
        r->flags=(gate?1u:0u)|(bypass?2u:0u)|(pressure>0?4u:0u);
        r->age=static_cast<DWORD>(timeGetTime()-static_cast<DWORD>(time));
        r->detail=interval>=0&&interval<=0xffffffffll?static_cast<uint32_t>(interval):0xffffffffu;
    }
    SetLastError(error);
    const int result=filterOriginal(self,event,xy,pressure,time,flags,gate,interval,bypass,out);
    if(auto r=scope.record){r->result=result;r->after=event?*event:-1;}
    return result;
}
uintptr_t HookQuad(void* self,const void* points,int mode){
    const auto caller=reinterpret_cast<uintptr_t>(_ReturnAddress());
    RegionScope region(false);BrushGpuShadow::Region shadow(self);
    BrushGpuBatch::Region batch(self,points,mode,caller,!BrushGpuShadow::observing);
    return quadOriginal(self,points,mode);
}
uintptr_t HookAxis(void* self,double scaleX,double scaleY,int width,int height){
    const auto caller=reinterpret_cast<uintptr_t>(_ReturnAddress());
    double quad[16]{};
    bool hasQuad=false;
    if(self&&width>0&&height>0&&std::isfinite(scaleX)&&std::isfinite(scaleY)&&scaleX>0.0&&scaleY>0.0){
        double cx=0.0,cy=0.0;
        std::memcpy(&cx,static_cast<const uint8_t*>(self)+BrushSampling::CtxOff(0x1b0),sizeof(cx));
        std::memcpy(&cy,static_cast<const uint8_t*>(self)+BrushSampling::CtxOff(0x1b8),sizeof(cy));
        const double hw=0.5*double(width)*scaleX;
        const double hh=0.5*double(height)*scaleY;
        if(std::isfinite(cx)&&std::isfinite(cy)&&std::isfinite(hw)&&std::isfinite(hh)){
            quad[0]=cx-hw;quad[1]=cy-hh;
            quad[4]=cx+hw;quad[5]=cy-hh;
            quad[8]=cx+hw;quad[9]=cy+hh;
            quad[12]=cx-hw;quad[13]=cy+hh;
            hasQuad=true;
        }
    }
    if(!active.load(std::memory_order_relaxed)){
        BrushGpuBatch::Region batch(self,hasQuad?quad:nullptr,0,caller,hasQuad&&!BrushGpuShadow::observing);
        return axisOriginal(self,scaleX,scaleY,width,height);
    }
    RegionScope region(true);BrushGpuShadow::Region shadow(self);
    BrushGpuBatch::Region batch(self,hasQuad?quad:nullptr,0,caller,hasQuad&&!BrushGpuShadow::observing);
    return axisOriginal(self,scaleX,scaleY,width,height);
}
void HookRow(void* self,int32_t first,int32_t last,int32_t y){
    if(BrushGpuBatch::participating)BrushGpuBatch::BeforeRow(self,first,last,y);
    auto* observation=regionLocal;
    if(observation&&self){
        const BrushRegionObservation::Row before(self,first,last);
        rowOriginal(self,first,last,y);
        observation->After(self,y,before);
    }else {
        if(active.load(std::memory_order_acquire)){
            writers.fetch_add(1,std::memory_order_acq_rel);
            if(active.load(std::memory_order_acquire))regionTotals.n[BrushRegionObservation::OutsideRows].fetch_add(1,std::memory_order_relaxed);
            writers.fetch_sub(1,std::memory_order_release);
        }
        rowOriginal(self,first,last,y);
    }
}
uintptr_t HookCursor(void* self,const void* cursor){
    if(!active.load(std::memory_order_relaxed))return cursorOriginal(self,cursor);
    const DWORD error=GetLastError();Scope scope(7,0,reinterpret_cast<uintptr_t>(_ReturnAddress()));
    if(!scope.record){SetLastError(error);return cursorOriginal(self,cursor);}
    CURSORINFO before{sizeof(CURSORINFO)},after{sizeof(CURSORINFO)};
    const bool gotBefore=GetCursorInfo(&before)!=FALSE;
    SetLastError(error);const auto result=cursorOriginal(self,cursor);const DWORD nativeError=GetLastError();
    const bool gotAfter=GetCursorInfo(&after)!=FALSE;
    if(scope.record)scope.record->flags=(gotBefore?1u:0u)|(gotAfter?2u:0u)|
        ((gotBefore&&(before.flags&CURSOR_SHOWING))?4u:0u)|((gotAfter&&(after.flags&CURSOR_SHOWING))?8u:0u)|
        ((gotBefore&&gotAfter&&before.hCursor!=after.hCursor)?16u:0u);
    SetLastError(nativeError);return result;
}
bool SaveAccounting(const wchar_t* root,uint32_t session){
    std::wstring path=std::wstring(root)+L"\\brush-route-summary-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(session)+L".csv";
    auto file=CreateFileW(path.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(file==INVALID_HANDLE_VALUE)return false;
    char line[768];DWORD written=0;
    auto emit=[&](int n){return n>0&&n<static_cast<int>(sizeof line)&&WriteFile(file,line,n,&written,nullptr)&&written==static_cast<DWORD>(n);};
    bool ok=emit(sprintf_s(line,"# version=26w42q,frequency=%lld,start_qpc=%lld,stop_qpc=%lld,seconds=%u,group_capacity=%u,ungrouped=%llu,outside=%llu,inclusive_wall_time=1,assigned_to_entry_second=1,tails_beyond_stop_included=1,entered_in_window=1\n",
        routeTotals.frequency,routeTotals.start,stoppedQpc,BrushRouteAggregate::Seconds,BrushRouteAggregate::Slots,
        static_cast<unsigned long long>(routeTotals.ungrouped.load()),static_cast<unsigned long long>(routeTotals.outside.load())));
    if(ok)ok=emit(sprintf_s(line,"second,scope,thread,window,kind,event,parent_kind,parent_event,caller_rva,count,total_qpc,max_qpc\n"));
    // Emit zero bins too: no-activity seconds are visible, rather than inferred
    // from the last surviving detailed record.
    for(unsigned second=0;second<BrushRouteAggregate::Seconds&&ok;++second)for(unsigned kind=0;kind<BrushRouteAggregate::Kinds&&ok;++kind){
        const auto& b=routeTotals.all[second][kind];
        ok=emit(sprintf_s(line,"%u,all,0,0,%u,0,0,0,0,%llu,%llu,%llu\n",second,kind,
            static_cast<unsigned long long>(b.count.load()),static_cast<unsigned long long>(b.ticks.load()),static_cast<unsigned long long>(b.maxTicks.load())));
    }
    for(const auto& group:routeTotals.groups){
        if(!ok||group.state.load()!=2)continue;const auto& k=group.key;
        for(unsigned second=0;second<BrushRouteAggregate::Seconds&&ok;++second){const auto& b=group.bins[second];if(!b.count)continue;
            ok=emit(sprintf_s(line,"%u,group,%u,%llu,%u,%u,%u,%u,%u,%llu,%llu,%llu\n",second,k.thread,
                static_cast<unsigned long long>(k.window),k.kind,k.event,k.parentKind,k.parentEvent,k.callerRva,
                static_cast<unsigned long long>(b.count),static_cast<unsigned long long>(b.ticks),static_cast<unsigned long long>(b.maxTicks)));
        }
    }
    FlushFileBuffers(file);CloseHandle(file);if(!ok)return false;
    path=std::wstring(root)+L"\\brush-paint-identity-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(session)+L".csv";
    file=CreateFileW(path.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(file==INVALID_HANDLE_VALUE)return false;
    ok=emit(sprintf_s(line,"# version=26w42q,capacity=%u,overflow=%llu,candidate_callback_only=1,not_cpu_attribution=1,flags_property=1,flags_readable=2,flags_owner_matches=4,flags_callback_in_host=8,flags_alternate_1b44a10=16,flags_callback_present=32\n",
        paintCapacity,static_cast<unsigned long long>(paintOverflow.load())));
    if(ok)ok=emit(sprintf_s(line,"second,thread,window,callback_rva,flags\n"));
    for(const auto& item:paintIdentities)if(item.state.load()==2&&ok)
        ok=emit(sprintf_s(line,"%u,%u,%llu,%u,%u\n",item.second,item.thread,static_cast<unsigned long long>(item.window),item.callbackRva,item.flags));
    FlushFileBuffers(file);CloseHandle(file);return ok;
}
bool SaveRegions(const wchar_t* root,uint32_t session){
    std::wstring path=std::wstring(root)+L"\\brush-region-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(session)+L".csv";
    const auto file=CreateFileW(path.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(file==INVALID_HANDLE_VALUE)return false;
    const char header[]="# version=26w42q,metadata_only=1,eligibility_is_not_lifetime_proof=1\ncounter,value\n";
    DWORD written=0;bool ok=WriteFile(file,header,sizeof(header)-1,&written,nullptr)&&written==sizeof(header)-1;
    for(unsigned i=0;i<BrushRegionObservation::Count&&ok;++i){
        char line[192];const int length=sprintf_s(line,"%s,%llu\n",BrushRegionObservation::names[i],static_cast<unsigned long long>(regionTotals.n[i].load()));
        ok=length>0&&WriteFile(file,line,length,&written,nullptr)&&written==static_cast<DWORD>(length);
    }
    FlushFileBuffers(file);CloseHandle(file);return ok;
}
bool Save(uint32_t session,int64_t frequency){
    std::vector<wchar_t> rootBuf(32768,L'\0');
    const DWORD length=GetEnvironmentVariableW(L"LOCALAPPDATA",rootBuf.data(),static_cast<DWORD>(rootBuf.size()));
    if(!length||length>=rootBuf.size()-160)return false;
    std::wstring root(rootBuf.data(),length);
    root+=L"\\CSPPlus";CreateDirectoryW(root.c_str(),nullptr);
    root+=L"\\logs";CreateDirectoryW(root.c_str(),nullptr);
    std::wstring path=root+L"\\brush-route-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(session)+L".csv";
    // CREATE_NEW preserves earlier diagnostics, including after PID reuse.
    const auto file=CreateFileW(path.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(file==INVALID_HANDLE_VALUE)return false;
    char line[512];DWORD written=0;bool ok=true;
    auto emit=[&](int size){
        if(size<=0||size>=static_cast<int>(sizeof(line)))return false;
        return WriteFile(file,line,static_cast<DWORD>(size),&written,nullptr)&&written==static_cast<DWORD>(size);
    };
    const uint32_t requested=next.load(std::memory_order_acquire),count=(requested<capacity?requested:capacity);
    uint64_t total=0;for(const auto& second:routeTotals.all)for(const auto& bin:second)total+=bin.count.load();
    ok=emit(sprintf_s(line,"# version=26w42q,frequency=%lld,capacity=%u,records=%u,overflow=%u,pass_through=1,region_observer=1,detail_sampled=1,first_quota_each_second=1,samples_per_second=%u,omitted=%llu,start_qpc=%lld,stop_qpc=%lld\n",frequency,capacity,count,requested-count,
        BrushRouteAggregate::SamplesPerSecond,static_cast<unsigned long long>(total>=count?total-count:0),routeTotals.start,stoppedQpc));
    if(ok)ok=emit(sprintf_s(line,"id,parent,thread,kind,event,flags,age_ms,detail,result,after,begin_qpc,end_qpc,window\n"));
    for(uint32_t i=0;i<count&&ok;++i){
        const auto& r=records[i];
        ok=emit(sprintf_s(line,"%u,%u,%u,%u,%u,%u,%u,%u,%d,%d,%lld,%lld,%llu\n",r.id,r.parent,r.thread,r.kind,r.event,r.flags,r.age,r.detail,r.result,r.after,r.begin,r.end,r.window));
    }
    FlushFileBuffers(file);CloseHandle(file);
    return ok&&SaveRegions(root.c_str(),session)&&SaveAccounting(root.c_str(),session);
}
DWORD WINAPI Worker(void*){
    LARGE_INTEGER frequency{};
    if(!QueryPerformanceFrequency(&frequency)||frequency.QuadPart<=0)return 1;
    // At most four manual captures per process. No recording before a signal.
    for(uint32_t run=0;run<4;++run){
        if(WaitForSingleObject(armEvent,INFINITE)!=WAIT_OBJECT_0)break;
        if(!records)records=new(std::nothrow) Record[capacity];
        if(!records)break;
        next.store(0,std::memory_order_relaxed);
        regionTotals.Reset();
        BrushGpuShadow::Arm();
        LARGE_INTEGER begin{};QueryPerformanceCounter(&begin);ResetAccounting(begin.QuadPart,frequency.QuadPart);
        active.store(true,std::memory_order_release);
        CspPlus::CspPlusHost::Logf("BrushRoute","Brush route diagnostic armed: 45 seconds; pass-through, bounded, no coordinates");
        Sleep(captureMs);
        active.store(false,std::memory_order_release);
        LARGE_INTEGER stop{};QueryPerformanceCounter(&stop);stoppedQpc=stop.QuadPart;
        BrushGpuShadow::Stop();
        // Hooks can be inside an expensive native call. Never dump partial
        // records or touch native state to make that call finish earlier.
        for(unsigned i=0;i<240&&writers.load(std::memory_order_acquire);++i)Sleep(250);
        if(writers.load(std::memory_order_acquire)){
            CspPlus::CspPlusHost::Logf("BrushRoute","Brush route diagnostic incomplete: native call still running; no partial file written");break;
        }
        const bool saved=Save(timeGetTime(),frequency.QuadPart);
        CspPlus::CspPlusHost::Logf("BrushRoute","Brush route diagnostic stopped: records=%u saved=%d",next.load(),saved);
        ResetEvent(armEvent);
    }
    // Storage has process lifetime: an exiting thread can still be between its
    // initial active check and its writer acquisition. No hook memory is freed.
    return 0;
}
HANDLE CreateRestrictedArmEvent(const wchar_t* name){
    std::wstring sddl=L"D:P(A;;GA;;;OW)";
    HANDLE token=nullptr;
    if(OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token)){
        DWORD needed=0;
        GetTokenInformation(token,TokenUser,nullptr,0,&needed);
        if(needed>0){
            std::vector<uint8_t> info(needed);
            if(GetTokenInformation(token,TokenUser,info.data(),needed,&needed)){
                auto* user=reinterpret_cast<const TOKEN_USER*>(info.data());
                LPWSTR sidText=nullptr;
                if(user->User.Sid&&ConvertSidToStringSidW(user->User.Sid,&sidText)&&sidText){
                    sddl=L"D:P(A;;GA;;;";sddl+=sidText;sddl+=L")";
                    LocalFree(sidText);
                }
            }
        }
        CloseHandle(token);
    }
    PSECURITY_DESCRIPTOR sd=nullptr;
    if(!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(),SDDL_REVISION_1,&sd,nullptr)||!sd){
        return nullptr;
    }
    SECURITY_ATTRIBUTES sa{};sa.nLength=sizeof(sa);sa.lpSecurityDescriptor=sd;sa.bInheritHandle=FALSE;
    HANDLE ev=CreateEventW(&sa,FALSE,FALSE,name);
    LocalFree(sd);
    return ev;
}
}
bool Available() noexcept {return available;}
void Init(){
    const bool useProfileV2=!ChannelAClean::IsCsp515()&&ChannelAClean::ProfileCache::Instance().HasVerifiedBrushLab();
    if(!ChannelAClean::IsCsp515()&&!useProfileV2)return;
    BrushSampling::SetUdm405ContextLayout(ChannelAClean::IsUdm());
    const auto base=CspPlus::CspPlusHooks::GetBaseAddr();
    uintptr_t rPaintProp=BrushHostProfile::Route::PaintPropertyString;
    uintptr_t rWindow=BrushHostProfile::Route::HookWindow;
    uintptr_t rEvent=BrushHostProfile::Route::HookEvent;
    uintptr_t rDab=BrushHostProfile::Route::HookDab;
    uintptr_t rFilter=BrushHostProfile::Route::HookFilter;
    uintptr_t rQuad=BrushHostProfile::Route::HookQuad;
    uintptr_t rAxis=BrushHostProfile::Route::HookAxis;
    uintptr_t rRow=BrushHostProfile::Route::HookRow;
    uintptr_t rCursor=BrushHostProfile::Route::HookCursor;
    uintptr_t rTextBegin=BrushHostProfile::TextBegin;
    uintptr_t rTextEnd=BrushHostProfile::TextEnd;
    if(useProfileV2){
        auto& session=ChannelAClean::ProfileCache::Instance();
        if(!session.HasVerifiedBrushLab())return;
        rPaintProp=session.LookupBrushLabRva("Route.PaintPropertyString");
        rWindow=session.LookupBrushLabRva("Route.HookWindow");
        rEvent=session.LookupBrushLabRva("Route.HookEvent");
        rDab=session.LookupBrushLabRva("Route.HookDab");
        rFilter=session.LookupBrushLabRva("Route.HookFilter");
        rQuad=session.LookupBrushLabRva("Route.HookQuad");
        rAxis=session.LookupBrushLabRva("Route.HookAxis");
        rRow=session.LookupBrushLabRva("Route.HookRow");
        rCursor=session.LookupBrushLabRva("Route.HookCursor");
        rTextBegin=session.BrushTextBegin();
        rTextEnd=session.BrushTextEnd();
        if(!rPaintProp||!rWindow||!rEvent||!rDab||!rFilter||!rQuad||!rAxis||!rRow||!rCursor||rTextEnd<=rTextBegin){
            CspPlus::CspPlusHost::Logf("BrushRoute","Brush route diagnostic refused: Profile v2 missing Route.* RVAs");return;
        }
    }else{
        std::vector<uint8_t> bytes;
        for(const auto& guard:BrushRouteProfile::guards){
            if(guard.size>32768){
                CspPlus::CspPlusHost::Logf("BrushRoute","Brush route diagnostic refused: guard size out of range");return;
            }
            bytes.resize(guard.size);
            if(!ChannelAClean::SafeRead(base+guard.rva,bytes.data(),guard.size)||std::memcmp(bytes.data(),guard.bytes,guard.size)){
                CspPlus::CspPlusHost::Logf("BrushRoute","Brush route diagnostic refused: exact native body differs");return;
            }
        }
    }
    wchar_t property[sizeof(paintProperty)/sizeof(wchar_t)]{};
    if(!ChannelAClean::SafeRead(base+rPaintProp,property,sizeof property)||std::memcmp(property,paintProperty,sizeof property)){
        CspPlus::CspPlusHost::Logf("BrushRoute","Brush route diagnostic refused: native window property differs");return;
    }
    hostBase=base;
    textBeginRva=rTextBegin;
    textEndRva=rTextEnd;
    if(!CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(base+rWindow),reinterpret_cast<void*>(HookWindow),reinterpret_cast<void**>(&windowOriginal))||
       !CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(base+rEvent),reinterpret_cast<void*>(HookEvent),reinterpret_cast<void**>(&eventOriginal))||
       !CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(base+rDab),reinterpret_cast<void*>(HookDab),reinterpret_cast<void**>(&dabOriginal))||
       !CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(base+rFilter),reinterpret_cast<void*>(HookFilter),reinterpret_cast<void**>(&filterOriginal))||
       !CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(base+rQuad),reinterpret_cast<void*>(HookQuad),reinterpret_cast<void**>(&quadOriginal))||
       !CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(base+rAxis),reinterpret_cast<void*>(HookAxis),reinterpret_cast<void**>(&axisOriginal))||
       !CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(base+rRow),reinterpret_cast<void*>(HookRow),reinterpret_cast<void**>(&rowOriginal))||
       !CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(base+rCursor),reinterpret_cast<void*>(HookCursor),reinterpret_cast<void**>(&cursorOriginal)))return;
    available=true;
    BrushGpuShadow::Init();
    BrushGpuBatch::Init();
    CspPlus::CspPlusHost::Logf("BrushRoute","Brush route diagnostics initialized (%s): dormant; complete 45-second aggregate wall timings, bounded detailed samples and read-only paint callback identities; native input pass-through",ChannelAClean::HostDisplayName().c_str());
}
void Start(){
    if(!available||started.exchange(true))return;
    wchar_t name[96]{};swprintf_s(name,L"Local\\CSPPlusBrushRoute-%lu-Arm",GetCurrentProcessId());
    armEvent=CreateRestrictedArmEvent(name);
    if(!armEvent)return;
    const auto thread=CreateThread(nullptr,0,Worker,nullptr,0,nullptr);
    if(thread)CloseHandle(thread);
    else {CloseHandle(armEvent);armEvent=nullptr;}
}
}
