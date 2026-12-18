#include "RegionTail.h"
#include "CoreModuleResolve.h"
#include "PassiveTelemetry.h"
#include "TailTotals.h"
#include "RegionTailProfile.h"
#include "RegionTailTelemetry.h"
#include <MinHook.h>
#pragma warning(push)
#pragma warning(disable:4458) // Exact R67 local context shadows its existing field.
#include "region_tail_legacy/BrushGpuBatchAdapter.h"
#pragma warning(pop)
#include <atomic>
#include <intrin.h>
#include <type_traits>

static_assert(sizeof(void*)==8);
static_assert(_ITERATOR_DEBUG_LEVEL==0);
static_assert(sizeof(BrushNativeBatch::Region)==1032);
static_assert(sizeof(BrushGpuCompute::Row)==144);
static_assert(sizeof(BrushGpuCompute::Job)==120);
#if !defined(_MT) || !defined(_DLL)
#error RegionTail requires the shared release CRT (/MD).
#endif

namespace BrushLabRegionTail {
namespace {
using Function=bool(*)(BrushNativeBatch::Region*,void*,int,int,int,BrushLabR67Row::Sample);
std::atomic<Function> original{nullptr};
std::atomic<bool> installed{false},enabled{false};
bool bridgeMode=false;
CspModRegionFinishFn bridgeFinishFn=nullptr;
bool (*bridgeIsOwnedFn)(uint32_t,const void*) noexcept = nullptr;
uintptr_t base=0;bool attempted=false;
SRWLOCK installLock=SRWLOCK_INIT;
struct Counts {
    std::atomic<uint64_t> calls{0},forwarded{0},candidateCalls{0},activeCalls{0};
    BrushLabRegionTail::TailTotals tail;
    std::atomic<uint64_t> smallCpuAttempts{0},smallCpuSucceeded{0},smallCpuPixels{0},smallCpuDeclined{0},smallCpuErrors{0};
    std::array<std::atomic<uint64_t>,15> flushReasons{};
} counts;
void CallBridgeFinish(BrushNativeBatch::Region* r,BrushNativeBatch::FlushReason reason) noexcept {
    const auto idx=static_cast<size_t>(reason);
    if(idx<counts.flushReasons.size())counts.flushReasons[idx].fetch_add(1,std::memory_order_relaxed);
    BrushLabTelemetry::NotifyActivity();
    if(bridgeFinishFn)bridgeFinishFn(r,static_cast<int>(reason));
}
struct Lock {Lock(){AcquireSRWLockExclusive(&installLock);}~Lock(){ReleaseSRWLockExclusive(&installLock);}};
struct Error {DWORD value=GetLastError();~Error(){SetLastError(value);}};
struct Active {Active(){counts.activeCalls.fetch_add(1,std::memory_order_relaxed);}
    ~Active(){counts.activeCalls.fetch_sub(1,std::memory_order_relaxed);}};
void Commit(const BrushLabRegionTailDetail::Trace& trace,bool exception)noexcept{
    if(trace.attempted)
        counts.tail.Record(trace.admitted,trace.pixels,trace.tailPixels,trace.nativeTailSamples,exception);
}
// The original outer R67 wrapper remains in control of TLS, lifetime, LastError
// and noexcept. Do not catch a native error and return false after row ownership.
__declspec(noinline) bool Hook(BrushNativeBatch::Region* region,void* context,int first,int last,int y,BrushLabR67Row::Sample sample){
    const auto next=original.load(std::memory_order_acquire);
    if(!enabled.load(std::memory_order_acquire)){
        if(BrushCostNext::AdmissionNeeded())return BrushCostNext::BarrierAdmission(next,region,context,first,last,y,sample);
        return next(region,context,first,last,y,sample);
    }
    counts.calls.fetch_add(1,std::memory_order_relaxed);
    const uintptr_t caller=reinterpret_cast<uintptr_t>(_ReturnAddress());
    if(caller!=base+BrushLabRegionTailProfile::CallerReturn1&&caller!=base+BrushLabRegionTailProfile::CallerReturn2){
        counts.forwarded.fetch_add(1,std::memory_order_relaxed);
        if(BrushCostNext::AdmissionNeeded())return BrushCostNext::BarrierAdmission(next,region,context,first,last,y,sample);
        return next(region,context,first,last,y,sample);
    }
    Active active;counts.candidateCalls.fetch_add(1,std::memory_order_relaxed);
    BrushLabRegionTailDetail::Trace trace;
    BrushLabRegionTailDetail::Scope scope(trace);
    try{
        const bool result=BrushCostNext::AdmissionNeeded()
            ? BrushCostNext::CountAdmission(region,context,first,last,y,sample,
                uint32_t(caller-base))
            : region->TryRow(context,first,last,y,sample);
        Commit(trace,false);return result;
    }catch(...){Commit(trace,true);throw;}
}
__declspec(noinline) bool BridgeHook(CspModDefaultRegionTryRowFn next,void* rawRegion,void* context,int32_t first,int32_t last,int32_t y,CspModRowSampleFn sample){
    auto* region=static_cast<BrushNativeBatch::Region*>(rawRegion);
    if(!enabled.load(std::memory_order_acquire)){
        if(BrushCostNext::AdmissionNeeded()){
            auto callNext=[next](BrushNativeBatch::Region* r,void* c,int f,int l,int rowY,BrushLabR67Row::Sample s){
                return next(r,c,f,l,rowY,s);
            };
            return BrushCostNext::BarrierAdmission(callNext,region,context,first,last,y,sample);
        }
        return next(rawRegion,context,first,last,y,sample);
    }
    counts.calls.fetch_add(1,std::memory_order_relaxed);
    Active active;counts.candidateCalls.fetch_add(1,std::memory_order_relaxed);
    BrushLabRegionTailDetail::Trace trace;
    BrushLabRegionTailDetail::Scope scope(trace);
    try{
        const bool result=BrushCostNext::AdmissionNeeded()
            ? BrushCostNext::CountAdmission(region,context,first,last,y,sample,0u)
            : region->TryRow(context,first,last,y,sample);
        Commit(trace,false);return result;
    }catch(...){Commit(trace,true);throw;}
}
bool RelayOwned()noexcept{
    __try{
        const auto* target=reinterpret_cast<const uint8_t*>(base+BrushLabRegionTailProfile::TryRow);
        if(target[0]!=0xe9)return false;
        int32_t delta=0;std::memcpy(&delta,target+1,4);
        const auto* relay=target+5+delta;
        constexpr uint8_t indirect[]={0xff,0x25,0,0,0,0};
        uintptr_t destination=0;std::memcpy(&destination,relay+6,8);
        return !std::memcmp(relay,indirect,sizeof indirect)&&destination==reinterpret_cast<uintptr_t>(&Hook);
    }__except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
}
bool VerifyBridgeLayout(const CspModBrushBridgeV1& bridge) noexcept {
    alignas(BrushNativeBatch::Region) unsigned char dummy[sizeof(BrushNativeBatch::Region)]{};
    const auto* r=reinterpret_cast<const BrushNativeBatch::Region*>(dummy);
    const auto offAccepted=static_cast<uint32_t>(reinterpret_cast<const unsigned char*>(&r->acceptedRows)-dummy);
    const auto offRefusal=static_cast<uint32_t>(reinterpret_cast<const unsigned char*>(&r->refusalReasons)-dummy);
    return CspModBrushBridgeValidateHeader(
        bridge,
        static_cast<uint32_t>(sizeof(BrushNativeBatch::Region)),
        static_cast<uint32_t>(sizeof(BrushGpuCompute::Job)),
        static_cast<uint32_t>(sizeof(BrushGpuCompute::Row)),
        static_cast<uint32_t>(sizeof(BrushGpuCompute::Pixel)),
        static_cast<uint32_t>(sizeof(BrushLabR67Row::Stats)),
        offAccepted,
        offRefusal);
}
bool Owned()noexcept{
    if(bridgeMode){
        return installed.load(std::memory_order_acquire)&&base&&bridgeFinishFn&&bridgeIsOwnedFn&&
            bridgeIsOwnedFn(CSPMOD_BRUSH_SLOT_REGION_TRY_ROW,reinterpret_cast<const void*>(&BridgeHook))&&
            BrushLabRegionTailDetail::finish.load(std::memory_order_acquire)==&CallBridgeFinish;
    }
    return installed.load(std::memory_order_acquire)&&base&&original.load(std::memory_order_acquire)&&
        BrushLabRegionTailProfile::Remainder(base)&&RelayOwned()&&
        BrushLabRegionTailDetail::finish.load(std::memory_order_acquire)==
            reinterpret_cast<BrushLabRegionTailDetail::FinishFunction>(base+BrushLabRegionTailProfile::Finish);
}
bool InstallWithBridge(uintptr_t verifiedMain,const CspModBrushBridgeV1& bridge)noexcept{
    Error error;Lock lock;
    if(installed.load(std::memory_order_acquire))return bridgeMode&&verifiedMain==base&&Owned();
    if(attempted)return false;attempted=true;
    if(!verifiedMain||!BrushLabCoreResolve::MatchesResolvedCore(verifiedMain)||
       !VerifyBridgeLayout(bridge))return false;
    HMODULE pinned=nullptr,self=nullptr;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
            reinterpret_cast<LPCWSTR>(verifiedMain),&pinned)||
       reinterpret_cast<uintptr_t>(pinned)!=verifiedMain||
       !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
            reinterpret_cast<LPCWSTR>(&BridgeHook),&self))return false;
    base=verifiedMain;bridgeFinishFn=bridge.regionFinish;bridgeIsOwnedFn=bridge.isHookOwned;bridgeMode=true;
    BrushLabRegionTailDetail::PublishFinish(&CallBridgeFinish);
    if(!bridge.registerRegionTryRowHook(&BridgeHook))return false;
    installed.store(true,std::memory_order_release);
    if(!Owned()){enabled.store(false,std::memory_order_release);return false;}
    return true;
}
bool Install(uintptr_t verifiedMain)noexcept{
    Error error;Lock lock;
    if(installed.load(std::memory_order_acquire))return verifiedMain==base&&Owned();
    if(attempted)return false;attempted=true;
    if(!verifiedMain||!BrushLabCoreResolve::MatchesResolvedCore(verifiedMain)||
       !BrushLabRegionTailProfile::Original(verifiedMain))return false;
    HMODULE pinned=nullptr,self=nullptr;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
            reinterpret_cast<LPCWSTR>(verifiedMain+BrushLabRegionTailProfile::TryRow),&pinned)||
       reinterpret_cast<uintptr_t>(pinned)!=verifiedMain||
       !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
            reinterpret_cast<LPCWSTR>(&Hook),&self))return false;
    base=verifiedMain;
    BrushLabRegionTailDetail::PublishFinish(reinterpret_cast<BrushLabRegionTailDetail::FinishFunction>(base+BrushLabRegionTailProfile::Finish));
    void* trampoline=nullptr;
    auto* target=reinterpret_cast<void*>(base+BrushLabRegionTailProfile::TryRow);
    // First five bytes are three whole non-relative instructions: mov r11,rsp;
    // push rbx; push rsi. Private MinHook initializes elsewhere and owns this one
    // untouched R67 method only; no MH_ALL_HOOKS or main hook reinstall is used.
    if(MH_CreateHook(target,reinterpret_cast<void*>(&Hook),&trampoline)!=MH_OK)return false;
    original.store(reinterpret_cast<Function>(trampoline),std::memory_order_release);
    if(MH_EnableHook(target)!=MH_OK){
        enabled.store(false,std::memory_order_release);
        // Even a failed enable can leave uncertain native patch state. Disable
        // is best-effort; retain the pinned module and valid trampoline for any
        // in-flight/off-path delegation. This one-shot installation is never
        // retried and never frees a possibly reachable trampoline.
        (void)MH_DisableHook(target);return false;
    }
    installed.store(true,std::memory_order_release);
    if(!Owned()){enabled.store(false,std::memory_order_release);return false;}
    return true;
}
bool SetEnabled(bool on)noexcept{
    Error error;
    if(!on){enabled.store(false,std::memory_order_release);return true;}
    if(!Owned()){enabled.store(false,std::memory_order_release);return false;}
    enabled.store(true,std::memory_order_release);return true;
}
Status GetStatus()noexcept{
    Error error;Status status;status.installed=installed.load(std::memory_order_acquire);
    status.enabled=enabled.load(std::memory_order_acquire);status.owned=Owned();
#define READ(name) status.name=counts.name.load(std::memory_order_relaxed)
    READ(calls);READ(forwarded);READ(candidateCalls);READ(activeCalls);
    counts.tail.ReadInto(status);
    READ(smallCpuAttempts);READ(smallCpuSucceeded);READ(smallCpuPixels);READ(smallCpuDeclined);READ(smallCpuErrors);
#undef READ
    for(size_t i=0;i<status.flushReasons.size();++i)
        status.flushReasons[i]=counts.flushReasons[i].load(std::memory_order_relaxed);
    return status;
}
void Write(FILE* file)noexcept{
    Error error;if(!file)return;const auto s=GetStatus();
    BrushPaperRaster::sampled.Write(file);
    fprintf(file,"\"region_tail\":{\"installed\":%s,\"enabled\":%s,\"owned\":%s,\"calls\":%llu,\"forwarded\":%llu,\"candidate_calls\":%llu,\"active_calls\":%llu,\"tail_attempts\":%llu,\"tail_admitted\":%llu,\"tail_refused\":%llu,\"tail_pixels\":%llu,\"admitted_row_pixels\":%llu,\"native_tail_samples\":%llu,\"native_exceptions\":%llu,\"counter_period\":\"process_lifetime\",\"scope\":\"owner complete rows; process counters here; bounded per-Move timing saved with native evidence; worker-success is not hardware GPU\"},",
        s.installed?"true":"false",s.enabled?"true":"false",s.owned?"true":"false",
        s.calls,s.forwarded,s.candidateCalls,s.activeCalls,s.tailAttempts,s.tailAdmitted,s.tailRefused,
        s.tailPixels,s.admittedRowPixels,s.nativeTailSamples,s.nativeExceptions);
    fprintf(file,"\"region_small_owned_cpu\":{\"attempts\":%llu,\"succeeded\":%llu,\"pixels\":%llu,\"declined\":%llu,\"errors\":%llu,\"counter_period\":\"process_lifetime\",\"hardware_gpu\":false,\"scope\":\"synchronous owned Job smaller than 4096; original calculator first; original Finish publication and existing reference policy retained\"},",
        s.smallCpuAttempts,s.smallCpuSucceeded,s.smallCpuPixels,s.smallCpuDeclined,s.smallCpuErrors);
    fprintf(file,"\"small_batch_paper\":{\"rows_with_samples\":%llu},",
        static_cast<unsigned long long>(BrushLabSmallOwned::sampledAxisPaperRows.load(std::memory_order_relaxed)));
    const auto& colors=BrushLabSmallOwned::sourceColors;
    fprintf(file,"\"small_tip_interior\":{\"schema\":1,\"stride\":64,\"eligible_rows\":%llu,\"eligible_pixels\":%llu,\"interior_rows\":%llu,\"interior_pixels\":%llu},",
        static_cast<unsigned long long>(colors.eligibleRows.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(colors.eligiblePixels.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(colors.interiorRows.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(colors.interiorPixels.load(std::memory_order_relaxed)));
    fprintf(file,"\"small_axis_paper_layout\":{\"stride\":64,\"sampled_rows\":%llu,\"size_200_rows\":%llu,\"fixed_step_2_5_rows\":%llu},",
        static_cast<unsigned long long>(colors.sampledRows.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(colors.commonPaperRows.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(colors.fixedCoordinateRows.load(std::memory_order_relaxed)));
    fprintf(file,"\"small_batch_source_color\":{\"stride\":64,\"finished_batches\":%llu,\"covered_axis_pixels\":%llu,\"direct_first_color\":%llu},",
        static_cast<unsigned long long>(colors.finishedBatches.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(colors.covered.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(colors.direct.load(std::memory_order_relaxed)));
    fputs("\"region_flush_reasons\":{",file);
    for(size_t i=0;i<s.flushReasons.size();++i)
        fprintf(file,"%s\"%s\":%llu",i?",":"",BrushNativeBatch::FlushReasonNames[i],static_cast<unsigned long long>(s.flushReasons[i]));
    fputs("},",file);
}
}

namespace BrushLabRegionTailDetail {
bool Enabled() noexcept {return BrushLabRegionTail::enabled.load(std::memory_order_acquire);}
void SmallCpuResult(unsigned kind,size_t pixels) noexcept {
    auto& c=BrushLabRegionTail::counts;
    if(kind==0)c.smallCpuAttempts.fetch_add(1,std::memory_order_relaxed);
    else if(kind==1){c.smallCpuSucceeded.fetch_add(1,std::memory_order_relaxed);c.smallCpuPixels.fetch_add(pixels,std::memory_order_relaxed);BrushLabTelemetry::NotifyActivity();}
    else if(kind==2)c.smallCpuDeclined.fetch_add(1,std::memory_order_relaxed);
    else if(kind==3)c.smallCpuErrors.fetch_add(1,std::memory_order_relaxed);
}
}
