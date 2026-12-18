#include "CostConnection.h"
#include "BrushHostProfileV2.h"
#include "NativeStrokeObserve.h"
#include "NativeStrokeProfile.h"
#include <MinHook.h>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <intrin.h>
#include <fcntl.h>
#include <io.h>

namespace BrushLabNativeStroke {
namespace {
namespace P=BrushLabStrokeObserveProfile;
constexpr uint32_t Capacity=65536,ScopeCapacity=16;
enum Kind:uint32_t {InputBegin=1,InputEnd=2,Consume=3,Release=4};
enum Flag:uint32_t {SampleRead=1,PreStateRead=2,PostStateRead=4,OriginalCompleted=8,ExpectedType=16,PreRectRead=32,PostRectRead=64,ClearedResources=128};
struct Record {
    uint64_t id=0,generation=0,sequence=0,strokeIdentity=0,caller=0,strokeVtable=0;
    uint64_t beforeContext=0,beforeAlternate=0,afterContext=0,afterAlternate=0;
    int64_t beginQpc=0,endQpc=0;
    uint32_t kind=0,inputKind=0,thread=0,depth=0,flags=0;
    double scale=0;
    P::Sample sample{};
    P::Rect beforeRect{},afterRect{};
};
struct Frame {uint64_t generation=0,sequence=0;uint32_t kind=0;};
thread_local std::array<Frame,ScopeCapacity> frames{};
thread_local uint32_t frameCount=0,suppressedFrames=0;
std::array<Record,Capacity> records;
SRWLOCK control=SRWLOCK_INIT;
std::atomic<bool> installed{false},enabled{false};
std::atomic<DWORD> owner{0};
std::atomic<StrokeTickFn> strokeTickCb{nullptr};
std::atomic<uint64_t> generation{0},recordCount{0},overflow{0},writers{0},inputWriters{0};
std::atomic<uint64_t> inputsBegan{0},inputsReturned{0},inputsAbnormal{0};
std::atomic<uint64_t> consumeEntered{0},consumeReturned{0},consumeAbnormal{0},releaseEntered{0},releaseReturned{0},releaseAbnormal{0};
std::atomic<uint64_t> resourcesCleared{0},readFailures{0},unexpectedType{0},wrongThread{0},noInputScope{0},scopeOverflow{0},disabledWithWork{0};
uintptr_t base=0;bool installFault=false,attempted=false,saved=false;
wchar_t evidence[1300]{};
P::ConsumeFunction consumeOriginal=nullptr;
P::ReleaseFunction releaseOriginal=nullptr;
struct Error {DWORD value=GetLastError();~Error(){SetLastError(value);}};
struct Lock {Lock(){AcquireSRWLockExclusive(&control);}~Lock(){ReleaseSRWLockExclusive(&control);}};
int64_t Now() noexcept {LARGE_INTEGER v{};QueryPerformanceCounter(&v);return v.QuadPart;}
bool Copy(void* out,const void* p,size_t n) noexcept {
    if(!p)return false;
    __try {std::memcpy(out,p,n);return true;}
    __except(GetExceptionCode()==EXCEPTION_ACCESS_VIOLATION||GetExceptionCode()==EXCEPTION_IN_PAGE_ERROR?EXCEPTION_EXECUTE_HANDLER:EXCEPTION_CONTINUE_SEARCH){return false;}
}
bool State(void* stroke,uint64_t& vtable,uint64_t& context,uint64_t& alternate) noexcept {
    uint64_t fields[5]{};
    if(!Copy(fields,stroke,sizeof fields))return false;
    vtable=fields[0];context=fields[3];alternate=fields[4];return true;
}
Record* Allocate(Kind kind,const Frame& f) noexcept {
    // Only the admitted owner writes. The atomic index is for status only;
    // readers must wait for OFF + all input/native writers to drain.
    const auto index=recordCount.load(std::memory_order_relaxed);
    if(index>=Capacity){overflow.fetch_add(1,std::memory_order_relaxed);return nullptr;}
    auto& r=records[size_t(index)];r={};r.id=index+1;r.kind=kind;r.generation=f.generation;r.sequence=f.sequence;
    r.inputKind=f.kind;r.thread=owner.load(std::memory_order_relaxed);r.depth=frameCount;r.beginQpc=Now();
    recordCount.store(index+1,std::memory_order_release);return &r;
}
struct NativeToken {Record* record=nullptr;bool admitted=false;Kind kind=Consume;};
NativeToken Enter(Kind kind,uintptr_t caller,void* stroke,const void* sample,double scale,void* rect) noexcept {
    const DWORD error=GetLastError();NativeToken t{};t.kind=kind;
    if(!enabled.load(std::memory_order_acquire)){SetLastError(error);return t;}
    writers.fetch_add(1,std::memory_order_seq_cst);
    if(!enabled.load(std::memory_order_seq_cst)){writers.fetch_sub(1,std::memory_order_release);SetLastError(error);return t;}
    if(GetCurrentThreadId()!=owner.load(std::memory_order_relaxed)){++wrongThread;writers.fetch_sub(1,std::memory_order_release);SetLastError(error);return t;}
    if(suppressedFrames||!frameCount||frames[frameCount-1].generation!=generation.load(std::memory_order_relaxed)){
        ++noInputScope;writers.fetch_sub(1,std::memory_order_release);SetLastError(error);return t;
    }
    t.admitted=true;if(kind==Consume)++consumeEntered;else ++releaseEntered;
    t.record=Allocate(kind,frames[frameCount-1]);
    if(auto* r=t.record){
        r->caller=caller;r->strokeIdentity=reinterpret_cast<uintptr_t>(stroke);r->scale=scale;
        if(State(stroke,r->strokeVtable,r->beforeContext,r->beforeAlternate)){
            r->flags|=PreStateRead;
            if(r->strokeVtable==base+BrushLabProfileV2::Active().stroke.Vtable)r->flags|=ExpectedType;else ++unexpectedType;
        }else ++readFailures;
        if((r->flags&ExpectedType)&&kind==Consume){if(Copy(&r->sample,sample,sizeof r->sample))r->flags|=SampleRead;else ++readFailures;}
        if(r->flags&ExpectedType){if(Copy(&r->beforeRect,rect,sizeof r->beforeRect))r->flags|=PreRectRead;else ++readFailures;}
    }
    SetLastError(error);return t;
}
void Leave(NativeToken t,void* stroke,void* rect,bool completed) noexcept {
    if(!t.admitted)return;const DWORD error=GetLastError();
    if(t.kind==Consume){if(completed)++consumeReturned;else ++consumeAbnormal;}
    else {if(completed)++releaseReturned;else ++releaseAbnormal;}
    if(auto* r=t.record){
        if(completed){
            r->flags|=OriginalCompleted;
            // The native call is still on the stack; no borrowed address is
            // retained for a later dereference. Saved identities are numbers.
            uint64_t vt=0;
            if((r->flags&ExpectedType)&&State(stroke,vt,r->afterContext,r->afterAlternate)&&vt==r->strokeVtable){
                r->flags|=PostStateRead;
                if(t.kind==Release&&(r->beforeContext||r->beforeAlternate)&&!r->afterContext&&!r->afterAlternate){r->flags|=ClearedResources;++resourcesCleared;}
            }else if(r->flags&ExpectedType)++readFailures;
            if(r->flags&ExpectedType){if(Copy(&r->afterRect,rect,sizeof r->afterRect))r->flags|=PostRectRead;else ++readFailures;}
        }
        r->endQpc=Now();
    }
    writers.fetch_sub(1,std::memory_order_release);SetLastError(error);
}
__declspec(noinline) void ConsumeCore(uintptr_t caller,void* stroke,const void* sample,double scale,void* rect) {
    if(const auto tick=strokeTickCb.load(std::memory_order_relaxed))tick();
    if(!enabled.load(std::memory_order_relaxed)&&!BrushCostNext::withinMove){consumeOriginal(stroke,sample,scale,rect);return;}
    const auto token=Enter(Consume,caller,stroke,sample,scale,rect);bool completed=false;
    BrushCostNext::MoveToken work{};
    const auto* r=token.record;
    const bool verified=r && token.admitted && r->kind==Consume && r->inputKind==WM_MOUSEMOVE &&
        (r->flags&(ExpectedType|SampleRead))==(ExpectedType|SampleRead);
    BrushCostNext::Open(work,verified?r->generation:0,verified?r->sequence:0);
    __try {consumeOriginal(stroke,sample,scale,rect);completed=true;}
    __finally {BrushCostNext::Close(work,completed);Leave(token,stroke,rect,completed);if(const auto tick=strokeTickCb.load(std::memory_order_relaxed))tick();}
}
__declspec(noinline) void HookConsume(void* stroke,const void* sample,double scale,void* rect) {
    ConsumeCore(reinterpret_cast<uintptr_t>(_ReturnAddress()),stroke,sample,scale,rect);
}
__declspec(noinline) void* ReleaseCore(uintptr_t caller,void* stroke,void* rect) {
    if(!enabled.load(std::memory_order_relaxed)&&!BrushCostNext::withinMove)return releaseOriginal(stroke,rect);
    const auto token=Enter(Release,caller,stroke,nullptr,0,rect);bool completed=false;void* result=nullptr;
    BrushCostNext::MoveToken work{};
    BrushCostNext::Open(work,0,0);
    __try {result=releaseOriginal(stroke,rect);completed=true;}
    __finally {BrushCostNext::Close(work,completed);Leave(token,stroke,rect,completed);}
    return result;
}
__declspec(noinline) void* HookRelease(void* stroke,void* rect) {
    return ReleaseCore(reinterpret_cast<uintptr_t>(_ReturnAddress()),stroke,rect);
}
bool Owned() noexcept {
    if(!installed.load()||!base)return false;
    const auto& prof=BrushLabProfileV2::Active();
    const uintptr_t consumeRva=prof.stroke.Consume;
    const uintptr_t releaseRva=prof.stroke.ReleaseResources;
    const uintptr_t vtableRva=prof.stroke.Vtable;
    const uintptr_t dtorRva=prof.stroke.Destructor;
    const auto* gConsume=prof.FindGuard("Stroke.Consume");
    const auto* gRelease=prof.FindGuard("Stroke.ReleaseResources");
    const auto* gInit=prof.FindGuard("Stroke.Initialize");
    const auto* gDtor=prof.FindGuard("Stroke.Destructor");
    __try {
        if(prof.source==CspProfileV2::ProfileSource::Builtin){
            for(const auto& g:P::Guards){const size_t skip=(g.rva==P::Consume||g.rva==P::ReleaseResources)?5:0;
                if(std::memcmp(reinterpret_cast<const void*>(base+g.rva+skip),g.bytes+skip,g.size-skip))return false;
            }
        }else{
            auto checkMasked=[&](const BrushLabProfileV2::BrushGuardEntry* g,size_t skip)->bool{
                if(!g||g->spec.len<=skip)return false;
                const auto* p=reinterpret_cast<const uint8_t*>(base+g->spec.rva);
                for(size_t i=skip;i<g->spec.len;++i)if((p[i]&g->spec.mask[i])!=(g->spec.bytes[i]&g->spec.mask[i]))return false;
                return true;
            };
            if(!checkMasked(gConsume,5)||!checkMasked(gRelease,5)||!checkMasked(gInit,0)||!checkMasked(gDtor,0))return false;
        }
        const uintptr_t targets[]={consumeRva,releaseRva};
        const uintptr_t hooks[]={reinterpret_cast<uintptr_t>(&HookConsume),reinterpret_cast<uintptr_t>(&HookRelease)};
        for(unsigned i=0;i<2;++i){const auto* p=reinterpret_cast<const uint8_t*>(base+targets[i]);
            if(p[0]!=0xe9)return false;int32_t delta=0;std::memcpy(&delta,p+1,4);const auto* relay=p+5+delta;
            constexpr uint8_t jump[]={0xff,0x25,0,0,0,0};uintptr_t target=0;std::memcpy(&target,relay+6,8);
            if(std::memcmp(relay,jump,sizeof jump)||target!=hooks[i])return false;
        }
        return *reinterpret_cast<const uintptr_t*>(base+vtableRva)==base+dtorRva;
    }__except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
void ResetCounters() noexcept {
    recordCount=0;overflow=0;inputsBegan=0;inputsReturned=0;inputsAbnormal=0;
    consumeEntered=0;consumeReturned=0;consumeAbnormal=0;releaseEntered=0;releaseReturned=0;releaseAbnormal=0;
    resourcesCleared=0;readFailures=0;unexpectedType=0;wrongThread=0;noInputScope=0;scopeOverflow=0;disabledWithWork=0;
    saved=false;evidence[0]=0;
}
}
bool Install(uintptr_t hostBase) noexcept {
    Error error;Lock lock;if(installed.load())return base==hostBase&&Owned();if(attempted||installFault)return false;attempted=true;
    if(!BrushLabProfileV2::EnsureInitialized(hostBase))return false;
    const auto& prof=BrushLabProfileV2::Active();
    if(!hostBase||!prof.imageSize||hostBase>UINTPTR_MAX-prof.imageSize||!P::Verify(hostBase))return false;
    HMODULE pinned=nullptr;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,reinterpret_cast<LPCWSTR>(&HookConsume),&pinned))return false;
    void* targets[]={reinterpret_cast<void*>(hostBase+prof.stroke.Consume),reinterpret_cast<void*>(hostBase+prof.stroke.ReleaseResources)};
    void* hooks[]={reinterpret_cast<void*>(&HookConsume),reinterpret_cast<void*>(&HookRelease)};
    void* originals[2]{};unsigned made=0;bool queued=true;
    for(;made<2;++made)if(MH_CreateHook(targets[made],hooks[made],&originals[made])!=MH_OK)break;
    if(made==2)for(unsigned i=0;i<2;++i)if(MH_QueueEnableHook(targets[i])!=MH_OK){queued=false;break;}
    if(made!=2||!queued){
        for(unsigned i=0;i<made;++i)if(MH_RemoveHook(targets[i])!=MH_OK)installFault=true;
        return false;
    }
    base=hostBase;consumeOriginal=reinterpret_cast<P::ConsumeFunction>(originals[0]);releaseOriginal=reinterpret_cast<P::ReleaseFunction>(originals[1]);
    if(MH_ApplyQueued()!=MH_OK){
        // Apply may have enabled a prefix; disable only and NEVER free a live trampoline.
        installFault=true;
        for(unsigned i=0;i<2;++i)MH_DisableHook(targets[i]);
        return false;
    }
    installed.store(true,std::memory_order_release);return Owned();
}
bool SetEnabled(bool on,DWORD requestedOwner) noexcept {
    Error error;Lock lock;
    if(!on){BrushCostNext::Stop(generation.load());const bool wasEnabled=enabled.exchange(false,std::memory_order_seq_cst);if(wasEnabled&&(writers.load(std::memory_order_seq_cst)||inputWriters.load(std::memory_order_seq_cst)))++disabledWithWork;return true;}
    if(!installed.load()||!requestedOwner||requestedOwner!=GetCurrentThreadId())return false;
    if(enabled.load())return owner.load()==requestedOwner;
    if(writers.load(std::memory_order_seq_cst)||inputWriters.load(std::memory_order_seq_cst))return false;
    // Do not silently replace an unsaved session. A full record buffer remains
    // explicit evidence of incompleteness rather than being wrapped/reused.
    if(recordCount.load()&&!saved)return false;
    ResetCounters();owner=requestedOwner;generation.fetch_add(1,std::memory_order_relaxed);enabled.store(true,std::memory_order_seq_cst);return true;
}
bool BeginInput(uint64_t sequence,uint32_t kind) noexcept {
    if(!enabled.load(std::memory_order_acquire))return false;const DWORD error=GetLastError();
    inputWriters.fetch_add(1,std::memory_order_seq_cst);
    if(!enabled.load(std::memory_order_seq_cst)){inputWriters.fetch_sub(1,std::memory_order_release);SetLastError(error);return false;}
    if(GetCurrentThreadId()!=owner.load(std::memory_order_relaxed)){++wrongThread;inputWriters.fetch_sub(1,std::memory_order_release);SetLastError(error);return false;}
    if(!sequence||frameCount==ScopeCapacity||suppressedFrames){++scopeOverflow;++suppressedFrames;++inputsBegan;SetLastError(error);return true;}
    const Frame f{generation.load(std::memory_order_relaxed),sequence,kind};frames[frameCount++]=f;++inputsBegan;
    if(auto* r=Allocate(InputBegin,f))r->endQpc=r->beginQpc;
    SetLastError(error);return true;
}
void EndInput(bool completed) noexcept {
    const DWORD error=GetLastError();
    if(GetCurrentThreadId()!=owner.load(std::memory_order_relaxed)){SetLastError(error);return;}
    if(suppressedFrames){--suppressedFrames;if(completed)++inputsReturned;else ++inputsAbnormal;inputWriters.fetch_sub(1,std::memory_order_release);SetLastError(error);return;}
    if(!frameCount){SetLastError(error);return;}
    const auto f=frames[frameCount-1];
    if(completed)++inputsReturned;else ++inputsAbnormal;
    if(auto* r=Allocate(InputEnd,f)){if(completed)r->flags|=OriginalCompleted;r->endQpc=r->beginQpc;}
    frames[--frameCount]={};inputWriters.fetch_sub(1,std::memory_order_release);SetLastError(error);
}
uint64_t ConsumeCount() noexcept {
    return consumeEntered.load(std::memory_order_relaxed);
}
void SetStrokeTickCallback(StrokeTickFn fn) noexcept {
    strokeTickCb.store(fn,std::memory_order_release);
}
Snapshot Status() noexcept {
    Error error;Snapshot s{};
    s.installed=installed.load();s.enabled=enabled.load();s.owner=owner.load();s.generation=generation.load();
    s.records=recordCount.load();s.overflow=overflow.load();s.inputsBegan=inputsBegan.load();s.inputsReturned=inputsReturned.load();s.inputsAbnormal=inputsAbnormal.load();
    s.consumeEntered=consumeEntered.load();s.consumeReturned=consumeReturned.load();s.consumeAbnormal=consumeAbnormal.load();
    s.releaseEntered=releaseEntered.load();s.releaseReturned=releaseReturned.load();s.releaseAbnormal=releaseAbnormal.load();
    s.resourcesCleared=resourcesCleared.load();s.readFailures=readFailures.load();s.unexpectedType=unexpectedType.load();s.wrongThread=wrongThread.load();s.noInputScope=noInputScope.load();s.scopeOverflow=scopeOverflow.load();s.disabledWithWork=disabledWithWork.load();
    s.observersInFlight=writers.load();s.inputsInFlight=inputWriters.load();s.drained=!s.enabled&&!s.observersInFlight&&!s.inputsInFlight;
    AcquireSRWLockShared(&control);s.saved=saved;std::memcpy(s.evidence,evidence,sizeof evidence);ReleaseSRWLockShared(&control);return s;
}
bool WriteEvidence(const wchar_t* folder) noexcept {
    Error error;Lock lock;
    if(!folder||!folder[0]||enabled.load(std::memory_order_seq_cst)||writers.load(std::memory_order_seq_cst)||inputWriters.load(std::memory_order_seq_cst)||frameCount||suppressedFrames)return false;
    if(saved)return true;
    if(!generation.load())return false;
    const DWORD attrs=GetFileAttributesW(folder);if(attrs==INVALID_FILE_ATTRIBUTES||!(attrs&FILE_ATTRIBUTE_DIRECTORY))return false;
    wchar_t path[1300]{};if(swprintf_s(path,L"%s\\native-stroke-observe-%lu-%llu.json",folder,GetCurrentProcessId(),generation.load())<0)return false;
    HANDLE handle=CreateFileW(path,GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);if(handle==INVALID_HANDLE_VALUE)return false;
    const int fd=_open_osfhandle(reinterpret_cast<intptr_t>(handle),_O_BINARY|_O_WRONLY);if(fd==-1){CloseHandle(handle);return false;}
    FILE* f=_fdopen(fd,"wb");if(!f){_close(fd);return false;}
    LARGE_INTEGER frequency{};QueryPerformanceFrequency(&frequency);
    fprintf(f,"{\"schema\":\"csp-native-stroke-observe-r96\",\"generation\":%llu,\"owner\":%lu,\"enabled\":false,\"drained\":true,\"qpc_frequency\":%lld,\"native_entry_and_return_only\":true,\"final_pixel_acceptance_proven\":false,\"one_input_one_dab_required\":false,\"record_capacity\":%u,\"record_count\":%llu,\"overflow\":%llu,",generation.load(),owner.load(),frequency.QuadPart,Capacity,recordCount.load(),overflow.load());
    fprintf(f,"\"counters\":{\"inputs_began\":%llu,\"inputs_returned\":%llu,\"inputs_abnormal\":%llu,\"consume_entered\":%llu,\"consume_returned\":%llu,\"consume_abnormal\":%llu,\"release_entered\":%llu,\"release_returned\":%llu,\"release_abnormal\":%llu,\"resources_cleared\":%llu,\"read_failures\":%llu,\"unexpected_type\":%llu,\"wrong_thread\":%llu,\"no_input_scope\":%llu,\"scope_overflow\":%llu,\"disabled_with_work\":%llu},\"record_kind_names\":[\"unused\",\"input_begin\",\"input_end\",\"consume\",\"release_resources\"],\"record_flag_bits\":{\"sample_read\":1,\"pre_state_read\":2,\"post_state_read\":4,\"original_completed\":8,\"expected_type\":16,\"pre_rect_read\":32,\"post_rect_read\":64,\"nonzero_resources_cleared\":128},\"records\":[",inputsBegan.load(),inputsReturned.load(),inputsAbnormal.load(),consumeEntered.load(),consumeReturned.load(),consumeAbnormal.load(),releaseEntered.load(),releaseReturned.load(),releaseAbnormal.load(),resourcesCleared.load(),readFailures.load(),unexpectedType.load(),wrongThread.load(),noInputScope.load(),scopeOverflow.load(),disabledWithWork.load());
    for(uint64_t i=0;i<recordCount.load();++i){const auto& r=records[size_t(i)];
        fprintf(f,"%s{\"id\":%llu,\"generation\":%llu,\"sequence\":%llu,\"kind\":%u,\"input_kind\":%u,\"thread\":%u,\"depth\":%u,\"flags\":%u,\"caller\":\"0x%llx\",\"stroke_identity\":\"0x%llx\",\"vtable\":\"0x%llx\",\"begin_qpc\":%lld,\"end_qpc\":%lld,\"before_context\":\"0x%llx\",\"before_alternate\":\"0x%llx\",\"after_context\":\"0x%llx\",\"after_alternate\":\"0x%llx\",\"scale_bits\":\"",i?",":"",r.id,r.generation,r.sequence,r.kind,r.inputKind,r.thread,r.depth,r.flags,r.caller,r.strokeIdentity,r.strokeVtable,r.beginQpc,r.endQpc,r.beforeContext,r.beforeAlternate,r.afterContext,r.afterAlternate);
        const auto* scalar=reinterpret_cast<const uint8_t*>(&r.scale);for(size_t n=0;n<sizeof r.scale;++n)fprintf(f,"%02x",unsigned(scalar[n]));fprintf(f,"\",\"sample_hex\":\"");
        const auto* bytes=reinterpret_cast<const uint8_t*>(&r.sample);for(size_t n=0;n<sizeof r.sample;++n)fprintf(f,"%02x",unsigned(bytes[n]));
        fprintf(f,"\",\"before_rect\":[%d,%d,%d,%d],\"after_rect\":[%d,%d,%d,%d]}",r.beforeRect.left,r.beforeRect.top,r.beforeRect.right,r.beforeRect.bottom,r.afterRect.left,r.afterRect.top,r.afterRect.right,r.afterRect.bottom);
    }
    fputc(']',f);BrushCostNext::Append(f,generation.load(),owner.load());fprintf(f,"}\n");bool okay=!ferror(f);if(fflush(f)!=0)okay=false;if(fclose(f)!=0)okay=false;
    if(okay){saved=true;std::memcpy(evidence,path,sizeof evidence);}return okay;
}
}


