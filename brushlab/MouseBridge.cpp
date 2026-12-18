#include "MouseBridge.h"
#include "BrushHostProfileV2.h"
#include "PassiveTelemetry.h"
#include "PendingReleaseMove.h"
#include "InputTrace.h"
#include "CanvasInteraction.h"
#include "InputJournal.h"
#include "MouseRaw515Profile.h"
#include "R67EventProfile.h"
#include "CspModBrushBridge.h"
#include "NativeStrokeObserve.h"
#include "WindowScope.h"
#include "TabWindowExperiment.h"
#include "DocumentWindow.h"
#include <MinHook.h>
#include <atomic>
#include <memory>
#include <intrin.h>
#include <cstdio>
#include <cwchar>
#include <windowsx.h>

namespace BrushLabMouseBridge {namespace {
using Raw=Csp515MouseRaw::Packet;using Input=BrushLabInput::Packet;
using Function=BrushLabR67EventProfile::Function;
Function original=nullptr;uintptr_t hostBase=0,coreBase=0;bool installed=false,installFault=false;
std::atomic<bool> enabled{false};DWORD owner=0;HWND root=nullptr,panel=nullptr;
std::atomic<StrokeFlushFn> strokeFlushCb{nullptr};
wchar_t output[1300]{};Status status{};
struct AtomicTelemetry {
    std::atomic<bool> bound{false};
    std::atomic<uint64_t> matched{0},added{0},completed{0},upCompleted{0},softAborts{0},nonBrushPassthroughs{0},coalescedMicroMoves{0};
} atomicTelemetry;
void SyncTelemetry()noexcept{
    atomicTelemetry.bound.store(status.bound,std::memory_order_relaxed);
    atomicTelemetry.matched.store(status.matched,std::memory_order_relaxed);
    atomicTelemetry.added.store(status.added,std::memory_order_relaxed);
    atomicTelemetry.completed.store(status.completed,std::memory_order_relaxed);
    atomicTelemetry.upCompleted.store(status.upCompleted,std::memory_order_relaxed);
    atomicTelemetry.softAborts.store(status.softAborts,std::memory_order_relaxed);
    atomicTelemetry.nonBrushPassthroughs.store(status.nonBrushPassthroughs,std::memory_order_relaxed);
    atomicTelemetry.coalescedMicroMoves.store(status.coalescedMicroMoves,std::memory_order_relaxed);
}
constexpr size_t Capacity=65536;
struct Record {uint64_t sequence=0,session=0,qpc=0,returnValue=0;uint32_t message=0,sourceTime=0,nativeTime=0,added=0,completed=0;int32_t x=0,y=0,clientX=0,clientY=0;};
std::unique_ptr<Record[]> records;size_t count=0;
constexpr size_t NativeOnlyCapacity=1024;
struct NativeOnlyRecord {uint64_t ordinal=0,session=0,begin=0,end=0,next=0,nextAfter=0,floorBefore=0,floorAfter=0,published=0,result=0;uint32_t messageTime=0,originalTime=0,usedTime=0,completed=0;int32_t x=0,y=0;Raw originalRaw{},forwardedRaw{};};
std::array<NativeOnlyRecord,NativeOnlyCapacity> nativeOnlyRecords{};size_t nativeOnlyCount=0;
bool evidenceSaved=true;
uint64_t ticksPerSecond=0;
struct Diagnostic {Raw raw{};MSG message{};uint64_t session=0,published=0,extra=0,overflow=0;unsigned dispatchDepth=0,profileReject=0;bool sealed=false;};
Diagnostic diagnostic{};
struct StationaryMessage {
    uint64_t session=0,sequence=0,begin=0,end=0,floorBefore=0,floorAfter=0;
    unsigned ordinal=0;
    DWORD sourceTime=0,lastInput=0,messageTime=0,nativeTime=0,priorNativeTime=0;
    INPUT_MESSAGE_SOURCE origin{};bool sourceRead=false,inputRead=false,sameFields=false,forwarded=false,completed=false;
    bool cursorRead=false,cursorAtEndpoint=false,canvasAtEndpoint=false,leftHeld=false;
};
// Keep the latest candidate and totals separate from real source records.
StationaryMessage stationary{},previousStationary{};uint64_t stationaryCandidates=0,stationaryPasses=0;
// The measured presentation burst ran for 125 ms. Keep a short, fixed-size
// history for the currently held real point; evidence is written after capture.
constexpr unsigned DisplayBurstMs=250;
std::array<StationaryMessage,16> displayReturns{};
unsigned displayReturnCount=0;
struct PendingReleaseObservation {
    uint64_t candidates=0, forwarded=0, returned=0, session=0, sequence=0, floorBefore=0, floorAfter=0;
    bool sameFields=false, lastInputMatches=false, systemMouse=false, liveReleased=false;
    BrushLabPendingRelease::ExpectedUp expected{};
    BrushLabPendingRelease::Timing timing=BrushLabPendingRelease::Timing::Unrelated;
    DWORD messageTick{},sourceUpTick{},ownerTick{},lastInputTick{},originalMoveTick{},originalUpTick{};
    uint64_t originalUpClocks{};
    bool inputRead{},originRead{},systemOrigin{},mouseDevice{},cursorOnEndpoint{},buttonReleased{};
    bool awaitingUp{},confirmedAfterLaterMove{},abandonedAfterLaterMove{};
};
PendingReleaseObservation pendingRelease{};
enum class ForwardPhase : unsigned {None,Source,Added,NativeOnly};
struct ForwardContext {ForwardPhase phase=ForwardPhase::None;uint64_t sequence=0;UINT message=0;};
thread_local ForwardContext forwarding{};
struct WindowSnapshot {
    uint64_t qpc=0;
    DWORD thread=0,captureThread=0,capturePid=0;
    HWND capture=nullptr,foreground=nullptr;
};
struct FirstNested {
    bool observed=false,windowDispatchAvailable=false,nestedReturned=false,outerReturned=false,archiveRequest=false,sameBoundSelf=false;
    uint64_t qpc=0;
    ForwardContext outer{};
    UINT windowMessage=0;
    DWORD windowTime=0;
    unsigned windowDispatchDepth=0;
    HWND window=nullptr,boundWindow=nullptr,boundCanvas=nullptr,boundCapture=nullptr;
    WPARAM windowButtons=0;
    DWORD windowThread=0,windowPid=0;
    uint64_t session=0,downSequence=0,next=0,floor=0;
    WindowSnapshot outerEntry{},entry{},nestedExit{},outerExit{};
};
FirstNested firstNested{};
WindowSnapshot genuineUpEntry{};
struct Binding {
    void* self=nullptr;HWND window=nullptr,canvas=nullptr,canvasParent=nullptr,capture=nullptr;
    POINT origin{};RECT rootRect{},canvasRect{};
    uint64_t session=0,next=0,epoch=0,downSequence=0,downContext=0,downQpc=0;
    uint32_t sourceDown=0,nativeDown=0,lastElapsed=0;
    bool sourceMoveConsumed=false,nativeOnlyUsed=false,escapeArmed=false;
    bool brushProbeActive=false,brushConfirmed=false;
    uint64_t brushActivityAtDown=0;
    uint32_t unconfirmedMoves=0;
    LONG downScreenX=0,downScreenY=0;
    LONG lastDispatchedX=0,lastDispatchedY=0;
    uint32_t lastDispatchedTime=0;
    Raw move{};
};
Binding binding{};thread_local unsigned depth=0,coreCallbackDepth=0,nativeUpDepth=0;thread_local DWORD entryError=0;uint64_t lastSession=0,readFloor=0;bool persistentMode=false;
struct Error {DWORD value=GetLastError();~Error(){SetLastError(value);}};
uint64_t Now()noexcept{LARGE_INTEGER q{};QueryPerformanceCounter(&q);return uint64_t(q.QuadPart);}
bool Read(void* out,const void* in,size_t n)noexcept{if(!in)return false;__try{memcpy(out,in,n);return true;}__except(EXCEPTION_EXECUTE_HANDLER){return false;}}
template<class T>bool Field(const void* p,size_t off,T& value)noexcept{return p&&Read(&value,static_cast<const uint8_t*>(p)+off,sizeof value);}
bool Owner()noexcept{return owner&&owner==GetCurrentThreadId();}
void FlushVramOnBoundary()noexcept{
    if(const auto fn=strokeFlushCb.load(std::memory_order_acquire))fn();
}
std::atomic<CatchupBurstPaceFn> catchupBurstPaceCb{nullptr};
std::atomic<BrushActivityQueryFn> brushActivityQueryCb{nullptr};
std::atomic<ActiveToolBrushQueryFn> activeToolBrushQueryCb{nullptr};
bool ShouldCoalesceMicroMove(LONG lastX,LONG lastY,uint32_t lastTime,
                             const Input& p,LONG nextX,LONG nextY,
                             uint64_t burstTotal)noexcept{
    const int64_t dx=int64_t(p.x)-int64_t(lastX);
    const int64_t dy=int64_t(p.y)-int64_t(lastY);
    if(dx==0&&dy==0)return true;
    const int64_t distSq=dx*dx+dy*dy;
    const int64_t cx=int64_t(nextX)-int64_t(lastX);
    const int64_t cy=int64_t(nextY)-int64_t(lastY);
    const int64_t chordSq=cx*cx+cy*cy;
    if(chordSq==0)return false;
    const int64_t dot=dx*cx+dy*cy;
    if(dot<0||dot>chordSq)return false;
    const int64_t cross=dx*cy-dy*cx;
    const int64_t absCross=cross<0?-cross:cross;
    if(absCross>100000000LL||chordSq>1000000000000LL)return false;
    const int64_t crossSq=absCross*absCross;
    const int32_t dt=static_cast<int32_t>(p.sourceTime-lastTime);
    if(distSq<=4&&dt>=0&&dt<=8&&crossSq*16<=9*chordSq)return true;
    if(burstTotal>=16&&distSq<=64&&crossSq*4<=chordSq)return true;
    return false;
}
bool ShouldDemoteNonBrush(uint64_t invokeElapsedTicks,LONG ptX,LONG ptY)noexcept{
    if(!persistentMode||!binding.brushProbeActive||binding.brushConfirmed)return false;
    const auto activityFn=brushActivityQueryCb.load(std::memory_order_acquire);
    if(!activityFn){binding.brushConfirmed=true;return false;}
    if(activityFn()!=binding.brushActivityAtDown){binding.brushConfirmed=true;return false;}
    ++binding.unconfirmedMoves;
    const bool heavyNonBrush=(ticksPerSecond>0)&&(invokeElapsedTicks*1000ULL>=ticksPerSecond*6ULL);
    const int64_t dx=int64_t(ptX)-int64_t(binding.downScreenX);
    const int64_t dy=int64_t(ptY)-int64_t(binding.downScreenY);
    const int64_t absDx=dx<0?-dx:dx,absDy=dy<0?-dy:dy;
    const int64_t maxAxis=absDx>absDy?absDx:absDy;
    const bool lightNonBrush=(binding.unconfirmedMoves>=3u&&maxAxis>=12);
    return heavyNonBrush||lightNonBrush;
}
struct CatchupBurstPaceScope {
    HWND target=nullptr;
    CatchupBurstPaceFn fn=nullptr;
    void Enter(HWND canvas)noexcept{
        if(!canvas)return;
        fn=catchupBurstPaceCb.load(std::memory_order_acquire);
        if(!fn)return;
        target=canvas;
        fn(target,0u);
    }
    void Tick()noexcept{
        if(fn&&target)fn(target,1u);
    }
    void Leave()noexcept{
        if(fn&&target){
            const auto cb=fn;const auto w=target;
            fn=nullptr;target=nullptr;
            cb(w,2u);
        }
    }
    ~CatchupBurstPaceScope(){Leave();}
};
// Refresh win32k's pti->timeLastRead during long synchronous MouseBridge catchup loops
// without removing any message and without dispatching inter-thread SendMessages.
// Empirically verified on Windows 10/11: wMsgFilterMin=0, wMsgFilterMax=0 with
// PM_QS_INPUT updates pti->timeLastRead (preventing 5s HungAppTimeout / DWM Ghost),
// whereas (0xFFFF,0xFFFF) or PM_QS_POSTMESSAGE does NOT; and PM_QS_INPUT excludes
// QS_SENDMESSAGE so inter-thread SendMessage cannot re-enter WndProc.
void KeepAliveWindowQueue()noexcept{
    Error saved;
    MSG dummy{};
    PeekMessageW(&dummy,nullptr,0,0,PM_NOREMOVE|PM_NOYIELD|PM_QS_INPUT);
}
uintptr_t ForwardOriginal(void* self,const void* raw){SetLastError(entryError);return original(self,raw);}
const char* PhaseName(ForwardPhase phase)noexcept{
    switch(phase){
        case ForwardPhase::Source:return "source";
        case ForwardPhase::Added:return "added";
        case ForwardPhase::NativeOnly:return "native_only";
        default:return "none";
    }
}
WindowSnapshot WindowNow()noexcept{
    Error saved;
    WindowSnapshot s{};
    s.qpc=Now();s.thread=GetCurrentThreadId();s.capture=GetCapture();s.foreground=GetForegroundWindow();
    if(s.capture)s.captureThread=GetWindowThreadProcessId(s.capture,&s.capturePid);
    return s;
}
// Read only the existing owner-thread window dispatch. A window message does
// not establish the nested raw event kind or a source sequence for that event.
bool ObserveFirstNested(void* self)noexcept{
    if(firstNested.observed||status.reason)return false;
    firstNested.observed=true;firstNested.entry=WindowNow();firstNested.qpc=firstNested.entry.qpc;firstNested.outer=forwarding;
    firstNested.session=binding.session;firstNested.downSequence=binding.downSequence;
    firstNested.sameBoundSelf=binding.self&&binding.self==self;
    firstNested.boundWindow=binding.window;firstNested.boundCanvas=binding.canvas;firstNested.boundCapture=binding.capture;
    firstNested.next=binding.next;firstNested.floor=readFloor;
    if(forwarding.phase==ForwardPhase::Source&&forwarding.message==WM_LBUTTONUP&&nativeUpDepth==1)
        firstNested.outerEntry=genuineUpEntry;
    MSG message{};uint64_t extra=0;unsigned dispatchDepth=0;
    if(BrushLabInputTrace::CurrentDispatch(message,extra,dispatchDepth)){
        firstNested.windowDispatchAvailable=true;firstNested.windowMessage=message.message;
        firstNested.windowTime=message.time;firstNested.windowDispatchDepth=dispatchDepth;
        firstNested.window=message.hwnd;firstNested.windowButtons=message.wParam;
        if(message.hwnd)firstNested.windowThread=GetWindowThreadProcessId(message.hwnd,&firstNested.windowPid);
    }
    return true;
}
bool ArchiveEligible()noexcept{
    const auto& n=firstNested;
    return enabled.load(std::memory_order_relaxed)&&status.bound&&!status.failed&&!status.pendingStop&&
        n.sameBoundSelf&&n.outer.phase==ForwardPhase::Source&&n.outer.sequence&&n.outer.message==WM_LBUTTONUP&&
        depth==1&&nativeUpDepth==1&&n.windowDispatchAvailable&&n.windowDispatchDepth==2&&
        n.windowMessage==WM_MOUSEMOVE&&!n.windowButtons&&n.window&&n.window==binding.window&&
        n.windowThread==owner&&n.windowPid==GetCurrentProcessId()&&binding.capture==binding.window&&
        (!n.entry.capture||n.entry.capture==binding.window)&&BrushLabInput::RootOwner(n.entry.foreground)==root&&
        binding.canvas&&IsWindowVisible(binding.canvas)&&IsWindowEnabled(binding.canvas)&&
        ((binding.canvas==root&&BrushLabInput::IsUdmRootCanvasHost())
            ? (GetParent(binding.canvas)==nullptr)
            : (binding.canvasParent&&GetParent(binding.canvas)==binding.canvasParent));
}
uintptr_t ForwardFirstNested(void* self,const void* raw,DWORD error){
    uintptr_t result=0;bool completed=false;
    SetLastError(error);
    __try{result=original(self,raw);completed=true;}
    __finally{
        const DWORD after=GetLastError();firstNested.nestedExit=WindowNow();firstNested.nestedReturned=completed;SetLastError(after);
    }
    return result;
}
void Fail(unsigned reason)noexcept{
    const uint64_t abortedSession=binding.session?binding.session:lastSession;
    if(pendingRelease.awaitingUp){
        pendingRelease.awaitingUp=false;
        pendingRelease.abandonedAfterLaterMove=true;
    }
    BrushLabTabWindow::Cancel(BrushLabTabDelivery::Reason::OwnerMismatch);
    BrushLabDocumentWindow::Cancel(BrushLabTabDelivery::Reason::OwnerMismatch);
    status.confirmedRelease={};
    if(status.earlyEscapeWaiting){status.earlyEscapeExitReason=reason;status.earlyEscapeWaiting=false;}
    status.failed=true;
    if(!status.reason){
        status.reason=reason;status.lastStop={};status.lastStop.reason=reason;
        status.lastStop.sourceSession=abortedSession;
        status.lastStop.confirmedThrough=readFloor;
        status.lastStop.returnedInputs=status.completed;status.lastStop.confirmedUps=status.upCompleted;
    }
    status.bound=false;binding={};status.drainCompleted=false;status.pendingStop=true;
    FlushVramOnBoundary();
    BrushLabInputTrace::ObserveGuideAbort(abortedSession);
    SyncTelemetry();
}
void RefreshLastSource(const BrushLabInputTrace::Snapshot& source)noexcept{
    auto& s=status.lastStop;
    if(!s.reason||!s.sourceSession||source.session!=s.sourceSession||!source.continuous)return;
    s.sourceKnown=true;s.sourcePhase=unsigned(source.phase);s.sourceError=source.error;
    s.sourceReleased=source.released;s.retainedRecords=source.buffered;s.sourceOverflow=source.sourceJournalOverflow;
}
void RecordFence(const BrushLabInputTrace::Snapshot& source)noexcept{
    if(!source.fenced)return;
    status.boundaryStopped=true;
    // A producer may already fence admission while its first-cause metadata
    // is still publishing. Never block native work to wait for that metadata.
    if(source.boundary.origin==BrushLabInputTrace::BoundaryOrigin::None)return;
    status.boundaryOrigin=unsigned(source.boundary.origin);
    status.boundaryCause=unsigned(source.boundary.cause);status.boundaryMessage=source.boundary.message;
    if(status.earlyEscapeObserved&&source.boundary.origin!=BrushLabInputTrace::BoundaryOrigin::Source)
        status.ownerBoundaryQpc=source.boundary.qpc;
}
bool FenceObserved(const BrushLabInputTrace::Snapshot& source)noexcept{
    if(!source.fenced)return false;
    RecordFence(source);
    Fail(32);return true;
}
bool FenceObserved()noexcept{return FenceObserved(BrushLabInputTrace::Status());}
void SoftAbortStroke(unsigned reason)noexcept{
    const uint64_t abortedSession=binding.session?binding.session:lastSession;
    if(pendingRelease.awaitingUp){
        pendingRelease.awaitingUp=false;
        pendingRelease.abandonedAfterLaterMove=true;
    }
    BrushLabTabWindow::Cancel(BrushLabTabDelivery::Reason::OwnerMismatch);
    BrushLabDocumentWindow::Cancel(BrushLabTabDelivery::Reason::OwnerMismatch);
    status.confirmedRelease={};
    if(status.earlyEscapeWaiting){status.earlyEscapeExitReason=reason;status.earlyEscapeWaiting=false;}
    status.bound=false;binding={};
    ++status.softAborts;status.lastSoftAbortReason=reason;
    FlushVramOnBoundary();
    BrushLabInputTrace::ObserveGuideAbort(abortedSession);
    SyncTelemetry();
}
void AbortOrFail(unsigned reason)noexcept{
    if(persistentMode){SoftAbortStroke(reason);return;}
    Fail(reason);
}
bool IsNoOpWindowPos(LPARAM lp)noexcept{
    if(!lp)return false;
    __try{
        const auto* wp=reinterpret_cast<const WINDOWPOS*>(lp);
        constexpr UINT kNoMoveSize=SWP_NOMOVE|SWP_NOSIZE;
        return (wp->flags&kNoMoveSize)==kNoMoveSize;
    }__except(EXCEPTION_EXECUTE_HANDLER){
        return false;
    }
}
bool BoundaryPolicy(const BrushLabInputTrace::BoundaryInfo& info)noexcept{
    Error saved;
    // Only an expected release by the currently executing genuine native UP.
    // No exception for a nested MOVE/cancel, new capture owner, or stale window.
    if(Owner()&&enabled.load(std::memory_order_relaxed)&&status.bound&&!status.failed&&
       depth==1&&coreCallbackDepth&&nativeUpDepth==1&&
       info.message==WM_CAPTURECHANGED&&info.window==binding.window&&
       binding.capture==info.window&&!info.lParam&&!GetCapture()){
        ++status.expectedCaptureReleases;return false;
    }
    if(persistentMode&&Owner()&&enabled.load(std::memory_order_relaxed)&&!status.failed&&(!status.pendingStop||!status.bound)){
        using Cause=BrushLabInputTrace::BoundaryCause;
        if(info.cause==Cause::Lifetime||info.cause==Cause::SourceCaptureFailure||info.cause==Cause::SourceDeadline)
            return true;
        const bool penActive=!status.bound&&BrushLabInputTrace::HasActivePenStroke();
        if(status.bound&&(info.message==WM_WINDOWPOSCHANGING||info.message==WM_WINDOWPOSCHANGED)){
            RECT r{},c{};
            if(GetWindowRect(root,&r)&&GetWindowRect(binding.canvas,&c)&&
               EqualRect(&r,&binding.rootRect)&&EqualRect(&c,&binding.canvasRect))
                return false;
        }
        if(penActive&&(info.message==WM_WINDOWPOSCHANGING||info.message==WM_WINDOWPOSCHANGED)&&IsNoOpWindowPos(info.lParam))
            return false;
        // Tolerate activation/focus recovery, internal CSP focus transitions, and
        // DWM Ghost overlay focus notifications while CSP is momentarily busy,
        // without tolerating genuine user Alt+Tab / focus switch to another app.
        if((status.bound||penActive)&&(info.message==WM_ACTIVATE||info.message==WM_ACTIVATEAPP||info.message==WM_KILLFOCUS)){
            if(info.message==WM_ACTIVATE&&LOWORD(info.wParam)!=WA_INACTIVE)return false;
            if(info.message==WM_ACTIVATEAPP&&info.wParam!=0)return false;
            const HWND fg=GetForegroundWindow();
            const HWND peer=info.message==WM_KILLFOCUS?reinterpret_cast<HWND>(info.wParam)
                :(info.message==WM_ACTIVATE?reinterpret_cast<HWND>(info.lParam):nullptr);
            if(peer&&BrushLabInput::RootOwner(peer)==root)return false;
            if(BrushLabInput::IsGhostForRoot(fg,root)||(peer&&BrushLabInput::IsGhostForRoot(peer,root)))
                return false;
        }
        // Releasing a key (e.g. Ctrl/Shift/Space released right after stroke start)
        // never cancels an active brush stroke (mouse or stylus).
        if((status.bound||penActive)&&(info.message==WM_KEYUP||info.message==WM_SYSKEYUP))
            return false;
        // During an active TabletPC/Wintab pen stroke, CSP acquiring/releasing mouse capture
        // emits benign WM_CAPTURECHANGED (real pointer loss sends WM_POINTERCAPTURECHANGED,
        // which still aborts immediately below).
        if(penActive&&info.message==WM_CAPTURECHANGED)
            return false;
        // Internal CSP SendMessage(WM_COMMAND) or redundant WM_CAPTURECHANGED while
        // our bound stroke is still captured inside Invoke() must not kill the stroke.
        if(status.bound&&depth>0&&info.message==WM_COMMAND&&binding.capture==binding.window&&GetCapture()==binding.window)
            return false;
        if(status.bound&&depth>0&&info.message==WM_CAPTURECHANGED&&binding.capture==binding.window&&
           (reinterpret_cast<HWND>(info.lParam)==binding.window||GetCapture()==binding.window))
            return false;
        status.confirmedRelease={};
        if(status.bound){
            status.lastSoftAbortMessage=info.message;
            status.lastSoftAbortCause=unsigned(info.cause);
            status.lastSoftAbortOrigin=unsigned(info.origin);
            SoftAbortStroke(32);
        }else BrushLabInputTrace::ObserveGuideAbort(lastSession);
        return false;
    }
    return true;
}
// Stop capture only on this owner, after all native scopes and prefix leases end.
bool FinishStop()noexcept{
    if(depth||status.bound||!status.pendingStop)return false;
    status.confirmedRelease={};
    if(status.failed){
        status.lastStop.confirmedThrough=readFloor;status.lastStop.returnedInputs=status.completed;
        status.lastStop.confirmedUps=status.upCompleted;
    }
    enabled=false;status.enabled=false;status.pendingStop=false;
    BrushLabInputTrace::Stop();BrushLabNativeStroke::SetEnabled(false,owner);
    status.savePending=!evidenceSaved;return true;
}
uintptr_t PassAndFinish(void* self,const void* raw,DWORD error){
    uintptr_t result=0;SetLastError(error);
    __try{result=original(self,raw);}
    __finally{const auto after=GetLastError();FinishStop();SetLastError(after);}
    return result;
}
bool MouseKind(uint32_t type,UINT message)noexcept{return (type==1&&message==WM_MOUSEMOVE)||(type==4&&message==WM_LBUTTONDOWN)||(type==6&&message==WM_LBUTTONUP);}
bool IsSideButtonMessage(UINT message)noexcept{return message==WM_XBUTTONDOWN||message==WM_XBUTTONUP||message==WM_XBUTTONDBLCLK;}
// Verified in CSP 5.1.5 (0x1b4d149..0x1b4d195): raw+0xc encodes mouse button bits
// 0x01=LBUTTON, 0x02=RBUTTON, 0x04=MBUTTON, 0x08=XBUTTON1, 0x10=XBUTTON2.
// In persistentMode, mask only side-button bits (0x18) during ordinary-stroke
// validation so holding/clicking XBUTTON1/2 mid-stroke never triggers Reject::Buttons.
Csp515MouseRaw::Reject ValidateStrokeRaw(const Raw& raw)noexcept{
    if(persistentMode){
        const auto buttons=Csp515MouseRaw::Read<uint32_t>(raw,0xc);
        if((buttons&0x18u)!=0u){
            Raw normalized=raw;
            Csp515MouseRaw::Write(normalized,0xc,buttons&~0x18u);
            return Csp515MouseRaw::ValidateOrdinaryUnmodified(normalized);
        }
    }
    return Csp515MouseRaw::ValidateOrdinaryUnmodified(raw);
}
bool IsPersistentHeldMove(const Raw& raw)noexcept{
    if(ValidateStrokeRaw(raw)!=Csp515MouseRaw::Reject::None)return false;
    const auto buttons=Csp515MouseRaw::Read<uint32_t>(raw,0xc);
    return Csp515MouseRaw::Read<uint32_t>(raw,0)==1&&(buttons&~0x18u)==1u;
}
bool PacketOkay(const Input& p)noexcept{
    return p.source==BrushLabInput::Source::MouseLowLevel&&
      (p.fields&(BrushLabInput::ScreenPosition|BrushLabInput::SourceMilliseconds|BrushLabInput::KeyboardModifiers))==
      (BrushLabInput::ScreenPosition|BrushLabInput::SourceMilliseconds|BrushLabInput::KeyboardModifiers)&&
      !p.keyStates&&!BrushLabInputTrace::IsPromotedMouse(p.extraInfo);
}
HWND CanvasAt(POINT p)noexcept{
    auto hit=WindowFromPoint(p);
    if(hit==root){
        for(unsigned i=0;i<16;++i){POINT local=p;if(!ScreenToClient(hit,&local))return nullptr;
            const auto child=ChildWindowFromPointEx(hit,local,CWP_SKIPINVISIBLE|CWP_SKIPDISABLED);
            if(!child||child==hit)break;hit=child;
        }
    }
    if(!hit||hit==panel||IsChild(panel,hit))return nullptr;
    DWORD pid=0;wchar_t name[128]{};
    if(GetWindowThreadProcessId(hit,&pid)!=owner||pid!=GetCurrentProcessId()||BrushLabInput::RootOwner(hit)!=root||!GetClassNameW(hit,name,128))return nullptr;
    if(!BrushLabInput::IsCanvasWindowMatch(hit,root,name))return nullptr;
    if(hit==root&&BrushLabInput::IsUdmRootCanvasHost()&&!(status.bound&&binding.canvas==root)&&!BrushLabInput::IsUdmRootCanvasActiveCursor())return nullptr;
    return hit;
}
bool ConfirmedNonCanvas(POINT point)noexcept{
    auto hit=WindowFromPoint(point);DWORD pid=0;
    if(!hit||GetWindowThreadProcessId(hit,&pid)!=owner||pid!=GetCurrentProcessId()||BrushLabInput::RootOwner(hit)!=root)return false;
    // A child/overlay of the known canvas is not a confirmed ordinary UI hit.
    for(unsigned i=0;hit&&i<32;++i){
        wchar_t name[128]{};if(!GetClassNameW(hit,name,128))return false;
        if(!wcscmp(name,L"742DEA58-ED6B-4402-BC11-20DFC6D08040-7BB2F0E3-9D9B-44A7-A305-4E6692276155"))return false;
        if(hit==root)return true;hit=GetParent(hit);
    }
    return false;
}
bool WindowPoint(void* self,const MSG& m,POINT& origin,POINT& point)noexcept{
    uintptr_t type=0;void* nativeWindow=nullptr;HWND window=nullptr;DWORD pid=0;
    if(!Field(self,0,type)||type!=hostBase+BrushLabProfileV2::Active().paint.WindowVtable||!Field(self,0x20,nativeWindow)||!Field(nativeWindow,0xd0,window)||window!=m.hwnd)return false;
    if(GetWindowThreadProcessId(window,&pid)!=owner||pid!=GetCurrentProcessId()||BrushLabInput::RootOwner(window)!=root)return false;
    if(!BrushLabInput::ForegroundBelongsToRoot(GetForegroundWindow(),root,persistentMode))return false;
    origin={};if(!ClientToScreen(window,&origin))return false;
    point={GET_X_LPARAM(m.lParam)+origin.x,GET_Y_LPARAM(m.lParam)+origin.y};
    return true;
}
bool WindowBinding(void* self,const MSG& m,POINT& origin,POINT& point,HWND& canvas)noexcept{
    if(!WindowPoint(self,m,origin,point))return false;
    canvas=CanvasAt(point);
    if(canvas)return true;
    // During an active captured stroke, dragging past the canvas edge still routes
    // WM_MOUSEMOVE / WM_LBUTTONUP to binding.window. Never allow panel occlusion.
    if(status.bound&&m.hwnd==binding.window&&binding.capture==binding.window&&
       GetCapture()==binding.window&&binding.canvas&&IsWindow(binding.canvas)&&
       IsWindowVisible(binding.canvas)&&IsWindowEnabled(binding.canvas)){
        const auto hit=WindowFromPoint(point);
        if(hit&&(hit==panel||IsChild(panel,hit)))return false;
        canvas=binding.canvas;return true;
    }
    return false;
}
bool PointInStrokeBounds(const Binding& b,POINT pt)noexcept{
    if(PtInRect(&b.canvasRect,pt))return true;
    return b.capture==b.window&&GetCapture()==b.window;
}
bool StopForCanvasInteraction(const BrushLabInputTrace::MouseRead& read)noexcept{
    if(!status.bound)return false;
    Input click{};
    if(BrushLabInputTrace::RecentOutsideDown(read,binding.downSequence,binding.downContext,binding.downQpc,click)){
        const auto stroke=BrushLabInputTrace::PinStoppedOutsideStroke(read,click,
            {binding.session,binding.downContext,UINT_PTR(binding.canvas),binding.downSequence,binding.downQpc});
        if(stroke.downSequence){
            status.uiStrokeSession=stroke.session;status.uiStrokeCanvas=stroke.downHit;
            status.uiStrokeDown=stroke.downSequence;status.uiStrokeUp=stroke.upSequence;
        }
        status.uiClickSequence=click.sequence;status.uiClickQpc=click.observedQpc;status.uiClickWindow=click.targetWindow;
        status.contextStopFloor=readFloor;AbortOrFail(38);return true;
    }
    const bool canvasParentOk=(binding.canvas==root&&BrushLabInput::IsUdmRootCanvasHost())
        ? (GetParent(binding.canvas)==nullptr)
        : (binding.canvasParent!=nullptr&&GetParent(binding.canvas)==binding.canvasParent);
    if(!IsWindowVisible(binding.canvas)||!IsWindowEnabled(binding.canvas)||!canvasParentOk){
        status.contextStopFloor=readFloor;AbortOrFail(39);return true;
    }
    return false;
}
bool SameGeometry(const Binding& b,HWND window,HWND canvas,POINT origin)noexcept{
    RECT r{},c{};return BrushLabInput::ForegroundBelongsToRoot(GetForegroundWindow(),root,persistentMode)&&GetCapture()==b.capture&&b.window==window&&b.canvas==canvas&&b.origin.x==origin.x&&b.origin.y==origin.y&&
      GetWindowRect(root,&r)&&GetWindowRect(canvas,&c)&&EqualRect(&r,&b.rootRect)&&EqualRect(&c,&b.canvasRect);
}
bool Continue(const BrushLabInputTrace::MouseRead& read)noexcept{
    const auto source=BrushLabInputTrace::Status();if(FenceObserved(source))return false;
    return enabled.load(std::memory_order_relaxed)&&status.bound&&!status.failed&&binding.session==read.session&&
      BrushLabInputTrace::Active()&&source.session==read.session;
}
// Called only after binding identity, epoch, canvas geometry and the next
// source record have been verified on the native owner thread. No queue access.
bool ObserveHeldEscape(const BrushLabInputTrace::MouseRead& read)noexcept{
    const HWND fg=GetForegroundWindow();
    if(fg!=root&&!(persistentMode&&BrushLabInput::IsGhostForRoot(fg,root)))return false;
    const bool held=(GetAsyncKeyState(VK_ESCAPE)&0x8000)!=0;
    if(!held){binding.escapeArmed=true;return false;}
    if(!binding.escapeArmed)return false;
    if(persistentMode){
        SoftAbortStroke(35);
        return true;
    }
    status.earlyEscapeObserved=true;status.earlyEscapeWaiting=true;
    status.earlyEscapeQpc=Now();status.earlyEscapeFloor=readFloor;status.earlyEscapeNext=binding.next;
    status.earlyEscapePublished=read.published;status.earlyEscapeSession=read.session;
    if(status.pendingStop)Fail(36);
    return true;
}
void CheckEscapeWait(const BrushLabInputTrace::Snapshot& source)noexcept{
    if(!status.earlyEscapeWaiting)return;
    if(FenceObserved(source))return;
    if(!BrushLabInputTrace::Active()||source.error||source.session!=binding.session){Fail(31);return;}
    if(GetForegroundWindow()!=root||!IsWindow(binding.window)||!IsWindow(binding.canvas)||GetCapture()!=binding.capture){
        Fail(37);return;
    }
    RECT client{},window{};
    if(!GetWindowRect(binding.canvas,&client)||!GetWindowRect(root,&window)||!EqualRect(&client,&binding.canvasRect)||!EqualRect(&window,&binding.rootRect)){
        Fail(37);return;
    }
    if(Now()-status.earlyEscapeQpc>=ticksPerSecond){status.earlyEscapeTimedOut=true;Fail(35);}
}
uintptr_t PassAfterEscape(void* self,const void* raw,DWORD error){
    const auto now=Now();if(!status.passedAfterEscape)status.firstPassedQpc=now;
    status.lastPassedQpc=now;++status.passedAfterEscape;
    SetLastError(error);uintptr_t result=0;bool returned=false;
    __try{result=original(self,raw);returned=true;}
    __finally{
        const auto after=GetLastError();
        if(returned)++status.returnedAfterEscape;else Fail(19);
        if(status.earlyEscapeWaiting)CheckEscapeWait(BrushLabInputTrace::Status());
        FinishStop();SetLastError(after);
    }
    return result;
}
bool CompleteNonCanvasSpan(const BrushLabInputTrace::MouseRead& read,uint64_t first,const Input& down,uint64_t& after)noexcept{
    if(!(down.fields&BrushLabInput::MouseHitScope)||down.mouseHitScope!=uint32_t(BrushLabInput::MouseScope::NonCanvas)||
       !PacketOkay(down)||down.session!=read.session||down.message!=WM_LBUTTONDOWN)return false;
    uint32_t elapsed=0;uint64_t observed=down.observedQpc;
    for(uint64_t i=first+1;i<read.published;++i){
        Input p{};
        if(!BrushLabInputTrace::ReadMouse(read,i,p)||!PacketOkay(p)||p.session!=down.session||p.context!=down.context||
           p.sequence<down.sequence||p.sequence-down.sequence!=i-first||p.observedQpc<observed||
           p.observedQpc>uint64_t(read.dispatchQpc))return false;
        const uint32_t nextElapsed=p.sourceTime-down.sourceTime;
        if(nextElapsed>45000||nextElapsed<elapsed)return false;
        elapsed=nextElapsed;observed=p.observedQpc;
        if(p.message==WM_LBUTTONUP){after=i+1;return true;}
        if(p.message!=WM_MOUSEMOVE)return false;
    }
    return false;
}
bool CompleteAnyClickSpan(const BrushLabInputTrace::MouseRead& read,uint64_t first,const Input& down,uint64_t& after)noexcept{
    if(down.source!=BrushLabInput::Source::MouseLowLevel||down.session!=read.session||down.message!=WM_LBUTTONDOWN)return false;
    for(uint64_t i=first+1;i<read.published;++i){
        Input p{};
        if(!BrushLabInputTrace::ReadMouse(read,i,p))return false;
        if(p.observedQpc>uint64_t(read.dispatchQpc))return false;
        if(p.source==BrushLabInput::Source::MouseLowLevel&&p.message==WM_LBUTTONUP){after=i+1;return true;}
        // If focus/scope left CSP (Source::Boundary) before UP, the orphaned click ended at the boundary.
        if(p.source==BrushLabInput::Source::Boundary){after=i+1;return true;}
        // If a newer physical DOWN arrived without an observed UP for the older orphan click,
        // terminate right BEFORE the newer DOWN so Find() can immediately test it for a match!
        if(p.source==BrushLabInput::Source::MouseLowLevel&&p.message==WM_LBUTTONDOWN){after=i;return true;}
    }
    return false;
}
bool FindBoundFallback(const BrushLabInputTrace::MouseRead& read,const MSG& m,POINT screen,uint64_t first,uint64_t& found,Input& current)noexcept{
    if(!persistentMode||!status.bound||(m.message!=WM_MOUSEMOVE&&m.message!=WM_LBUTTONUP))return false;
    bool yes=false;Input p{};
    const int32_t maxTimeDelta=m.message==WM_LBUTTONUP?64:32;
    const int32_t maxPosDelta=m.message==WM_LBUTTONUP?2:0;
    for(uint64_t i=first;i<read.published;++i){
        if(!BrushLabInputTrace::ReadMouse(read,i,p))return false;
        if(p.observedQpc>uint64_t(read.dispatchQpc))break;
        if(p.source==BrushLabInput::Source::Boundary)break;
        if(p.source!=BrushLabInput::Source::MouseLowLevel)break;
        if(p.message==WM_LBUTTONDOWN)break;
        if(IsSideButtonMessage(p.message))continue;
        if(p.message!=WM_MOUSEMOVE&&p.message!=WM_LBUTTONUP)break;
        const int32_t dt=static_cast<int32_t>(m.time-p.sourceTime);
        const int32_t absDt=dt<0?-dt:dt;
        const int32_t dx=p.x-screen.x,dy=p.y-screen.y;
        const int32_t absDx=dx<0?-dx:dx,absDy=dy<0?-dy:dy;
        const bool match=PacketOkay(p)&&p.session==read.session&&p.message==m.message&&
            absDt<=maxTimeDelta&&absDx<=maxPosDelta&&absDy<=maxPosDelta&&
            uint32_t(p.extraInfo)==uint32_t(read.dispatchExtra);
        if(match){found=i;current=p;yes=true;}
        if(p.message==WM_LBUTTONUP)break;
    }
    return yes;
}
bool Find(const BrushLabInputTrace::MouseRead& read,const MSG& m,POINT screen,uint64_t first,uint64_t& found,Input& current,bool targetCanvas=false)noexcept{
    bool yes=false;Input p{};
    for(uint64_t i=first;i<read.published;++i){
        if(!BrushLabInputTrace::ReadMouse(read,i,p))return false;
        if(p.observedQpc>uint64_t(read.dispatchQpc))break;
        if(p.source==BrushLabInput::Source::Boundary||
           (p.source==BrushLabInput::Source::MouseLowLevel&&p.message!=WM_MOUSEMOVE&&p.message!=WM_LBUTTONDOWN&&p.message!=WM_LBUTTONUP)){
            if(persistentMode){
                if(!status.bound){
                    if(yes)break;
                    continue;
                }
                if(p.source==BrushLabInput::Source::MouseLowLevel&&IsSideButtonMessage(p.message)){
                    continue;
                }
                if(yes)break;
                SoftAbortStroke(33);return false;
            }
            Fail(33);return false;
        }
        if(persistentMode&&!status.bound&&p.source==BrushLabInput::Source::MouseLowLevel&&p.keyStates){
            if(yes)break;
            continue;
        }
        // Never associate an event with a later stroke merely because its
        // millisecond timestamp and position happen to match.
        const bool down=p.source==BrushLabInput::Source::MouseLowLevel&&p.message==WM_LBUTTONDOWN;
        const bool up=p.source==BrushLabInput::Source::MouseLowLevel&&p.message==WM_LBUTTONUP;
        if(status.bound&&(down||p.source==BrushLabInput::Source::Boundary))break;
        const bool match=PacketOkay(p)&&p.session==read.session&&p.message==m.message&&p.sourceTime==m.time&&
            p.x==screen.x&&p.y==screen.y&&uint32_t(p.extraInfo)==uint32_t(read.dispatchExtra);
        if(!status.bound&&down){
            if(yes)break; // Never move a matched hover across even a proven UI boundary.
            const bool knownNonCanvas=(p.fields&BrushLabInput::MouseHitScope)&&p.mouseHitScope==uint32_t(BrushLabInput::MouseScope::NonCanvas);
            if((!match||targetCanvas)&&knownNonCanvas){
                uint64_t after=0;
                if(CompleteNonCanvasSpan(read,i,p,after)){i=after-1;continue;}
                if(persistentMode&&CompleteAnyClickSpan(read,i,p,after)){i=after-1;continue;}
                break;
            }
            if(persistentMode&&!match){
                uint64_t after=0;
                if(CompleteAnyClickSpan(read,i,p,after)){i=after-1;continue;}
            }
            if(m.message!=WM_LBUTTONDOWN||!match)break;
        }
        if(match){found=i;current=p;yes=true;}
        // DOWN and UP are exact one-time boundaries. MOVE may select the final
        // matching observation only before the first boundary in this stroke.
        if(down||up){
            if(persistentMode&&!status.bound&&up&&!match){
                if(yes)break;
                continue;
            }
            if(status.bound||down||match)break;
        }
    }
    return yes;
}
bool Acknowledge(const BrushLabInputTrace::MouseRead& read,uint64_t before)noexcept{
    if(before<readFloor||!BrushLabInputTrace::AckMouse(read,before)){Fail(26);return false;}
    lastSession=read.session;readFloor=before;status.readFloor=before;return true;
}
void DemoteNonBrushStroke(const BrushLabInputTrace::MouseRead& read,uint64_t ackThrough)noexcept{
    const uint64_t demotedSession=binding.session;
    const uint64_t demotedDownQpc=binding.downQpc;
    if(ackThrough>readFloor&&enabled.load()&&!status.failed&&
       BrushLabInputTrace::Active()&&BrushLabInputTrace::Status().session==read.session){
        Acknowledge(read,ackThrough);
    }
    status.confirmedRelease={};
    status.bound=false;binding={};
    ++status.nonBrushPassthroughs;
    BrushLabInputTrace::ObserveGuideAbort(demotedSession,demotedDownQpc);
    SyncTelemetry();
}
// Native calls stay inside the original owner dispatch. No native object,
// reader, transaction or callback is retained by a worker or posted message.
uintptr_t Invoke(void* self,const Raw& raw,const Input& input,bool added) {
    Record dropped{};const bool keep=count<Capacity;
    auto& row=keep?records[count++]:dropped;
    if(!keep){status.recordsTruncated=true;++status.recordDrops;}row.sequence=input.sequence;row.session=input.session;row.qpc=Now();row.message=input.message;
    row.sourceTime=input.sourceTime;row.nativeTime=Csp515MouseRaw::Read<uint32_t>(raw,0x48);row.added=added?1u:0u;
    row.x=input.x;row.y=input.y;row.clientX=Csp515MouseRaw::Read<int32_t>(raw,4);row.clientY=Csp515MouseRaw::Read<int32_t>(raw,8);
    const auto scoped=BrushLabNativeStroke::BeginInput(input.sequence,input.message);bool completed=false;uintptr_t result=0;
    const bool realUp=!added&&input.message==WM_LBUTTONUP;
    if(realUp){++nativeUpDepth;genuineUpEntry=WindowNow();}
    const auto previousForward=forwarding;
    forwarding={added?ForwardPhase::Added:ForwardPhase::Source,input.sequence,input.message};
    __try{result=ForwardOriginal(self,raw.data());completed=true;}
    __finally{
        const auto error=GetLastError();
        if(realUp&&firstNested.outerEntry.qpc&&!firstNested.outerExit.qpc&&firstNested.outer.sequence==input.sequence){
            if(firstNested.archiveRequest)BrushLabInputTrace::EndCanvasArchiveReleaseScope(input.sequence);
            firstNested.outerExit=WindowNow();firstNested.outerReturned=completed;
        }
        forwarding=previousForward;if(realUp){--nativeUpDepth;genuineUpEntry={};}row.completed=completed?1u:0u;row.returnValue=result;
        if(completed){++status.completed;if(added)++status.added;SyncTelemetry();}else Fail(19);
        if(scoped)BrushLabNativeStroke::EndInput(completed);SetLastError(error);
    }
    return result;
}
bool MakeMove(const Raw& observed,const Input& point,const Binding& b,Raw& out,uint32_t& elapsed)noexcept{
    const uint32_t maxElapsed=persistentMode?300000u:45000u;
    elapsed=point.sourceTime-b.sourceDown;
    if(persistentMode&&static_cast<int32_t>(elapsed)<0&&static_cast<int32_t>(elapsed)>=-32)elapsed=0;
    if(elapsed>maxElapsed)return false;
    if(elapsed<b.lastElapsed){
        if(!persistentMode||(b.lastElapsed-elapsed)>32u)return false;
        elapsed=b.lastElapsed;
    }
    const int64_t x=int64_t(point.x)-b.origin.x,y=int64_t(point.y)-b.origin.y;
    if(x<-32768||x>32767||y<-32768||y>32767)return false;
    out=observed;Csp515MouseRaw::Write(out,0,uint32_t(1));Csp515MouseRaw::Write(out,0xc,uint32_t(1));
    Csp515MouseRaw::Write(out,4,int32_t(x));Csp515MouseRaw::Write(out,8,int32_t(y));
    Csp515MouseRaw::Write(out,0x68,double(x));Csp515MouseRaw::Write(out,0x70,double(y));
    Csp515MouseRaw::Write(out,0x48,uint64_t(static_cast<uint32_t>(b.nativeDown+elapsed)));
    return Csp515MouseRaw::IsHeldMove(out);
}
bool FirstNativeOnlyMove(const Raw& raw,const BrushLabInputTrace::MouseRead& read,void* self,POINT origin,HWND canvas)noexcept{
    if(!status.bound||status.failed||binding.sourceMoveConsumed||binding.nativeOnlyUsed||binding.lastElapsed||
       binding.self!=self||binding.session!=read.session||binding.epoch!=read.contextEpoch||
       binding.next!=readFloor||binding.next>=read.published||read.depth!=1||read.overflow||read.sealed||
       read.dispatch.message!=WM_MOUSEMOVE||read.dispatch.wParam!=MK_LBUTTON||read.dispatchExtra||
       !Csp515MouseRaw::IsHeldMove(raw)||!SameGeometry(binding,read.dispatch.hwnd,canvas,origin)||!Continue(read))return false;
    const auto stamp=Csp515MouseRaw::Read<uint32_t>(raw,0x48);
    if(static_cast<int32_t>(stamp-binding.nativeDown)<0||uint32_t(stamp-binding.nativeDown)>45000)return false;
    // Every defined field must equal the accepted DOWN, except event kind and
    // native dispatch timestamp. Native +64..67 is uninitialized padding.
    auto comparable=raw;Csp515MouseRaw::Write(comparable,0,uint32_t(4));Csp515MouseRaw::Write(comparable,0x48,uint64_t(binding.nativeDown));
    if(memcmp(comparable.data(),binding.move.data(),0x64)||memcmp(comparable.data()+0x68,binding.move.data()+0x68,0x20))return false;
    Input first{};if(!BrushLabInputTrace::ReadMouse(read,binding.next,first)||!PacketOkay(first)||
       first.message!=WM_MOUSEMOVE||first.session!=binding.session||first.context!=binding.downContext||
       first.sequence!=binding.downSequence+1||first.sourceTime!=read.dispatch.time||uint32_t(first.extraInfo)!=uint32_t(read.dispatchExtra)||
       first.observedQpc<binding.downQpc||first.observedQpc>uint64_t(read.dispatchQpc)||
       (int64_t(first.x)-origin.x==Csp515MouseRaw::Read<int32_t>(raw,4)&&int64_t(first.y)-origin.y==Csp515MouseRaw::Read<int32_t>(raw,8)))return false;
    // Do not recover from Find's unreadable/malformed suffix by selecting a
    // later convenient point. The complete available current-stroke prefix
    // remains validated; no point is acknowledged by this read-only scan.
    uint32_t elapsed=0;uint64_t observed=binding.downQpc;
    for(uint64_t i=binding.next;i<read.published;++i){
        Input p{};if(!BrushLabInputTrace::ReadMouse(read,i,p))return false;
        if(p.observedQpc>uint64_t(read.dispatchQpc))break;
        if(!PacketOkay(p)||p.session!=binding.session||p.context!=binding.downContext||uint32_t(p.extraInfo)!=uint32_t(read.dispatchExtra)||
           p.sequence!=binding.downSequence+1+(i-binding.next)||p.observedQpc<observed||
           (p.message!=WM_MOUSEMOVE&&p.message!=WM_LBUTTONUP))return false;
        const uint32_t nextElapsed=p.sourceTime-binding.sourceDown;
        const uint32_t maxElapsed=persistentMode?300000u:45000u;
        if(nextElapsed>maxElapsed||nextElapsed<elapsed||!PointInStrokeBounds(binding,POINT{p.x,p.y}))return false;
        observed=p.observedQpc;elapsed=nextElapsed;if(p.message==WM_LBUTTONUP)break;
    }
    return Continue(read)&&SameGeometry(binding,read.dispatch.hwnd,canvas,origin);
}
uintptr_t InvokeNativeOnly(void* self,const Raw& raw,const BrushLabInputTrace::MouseRead& read,POINT origin,HWND canvas){
    NativeOnlyRecord dropped{};auto& row=nativeOnlyCount<NativeOnlyCapacity?nativeOnlyRecords[nativeOnlyCount++]:dropped;
    if(&row==&dropped)++status.nativeOnlyDrops;
    row.ordinal=++status.nativeOnlyAttempted;row.session=read.session;row.begin=Now();row.next=binding.next;row.floorBefore=readFloor;row.published=read.published;
    row.messageTime=read.dispatch.time;row.originalTime=Csp515MouseRaw::Read<uint32_t>(raw,0x48);row.usedTime=binding.nativeDown;
    row.x=Csp515MouseRaw::Read<int32_t>(raw,4);row.y=Csp515MouseRaw::Read<int32_t>(raw,8);
    auto forwarded=raw;Csp515MouseRaw::Write(forwarded,0x48,uint64_t(row.usedTime));
    row.originalRaw=raw;row.forwardedRaw=forwarded;
    if(row.originalTime!=row.usedTime)++status.nativeOnlyTimeAdjusted;
    binding.nativeOnlyUsed=true;bool completed=false;uintptr_t result=0;
    // This is the actual extra native callback, not a journal sample. Do not
    // create a source TLS sequence, ACK, move source clocks or advance next.
    const auto previousForward=forwarding;
    forwarding={ForwardPhase::NativeOnly,0,read.dispatch.message};
    __try{result=ForwardOriginal(self,forwarded.data());completed=true;}
    __finally{
        const auto error=GetLastError();forwarding=previousForward;row.end=Now();row.completed=completed?1u:0u;row.result=result;row.nextAfter=binding.next;row.floorAfter=readFloor;
        if(completed)++status.nativeOnlyCompleted;else Fail(19);SetLastError(error);
    }
    const auto error=GetLastError();
    Input stillPending{};
    if(!Continue(read)||binding.epoch!=read.contextEpoch||!BrushLabInputTrace::ReadMouse(read,binding.next,stillPending)||
       !SameGeometry(binding,read.dispatch.hwnd,canvas,origin))AbortOrFail(34);
    SetLastError(error);return result;
}
bool SameMoveFields(const Raw& a,const Raw& b) noexcept {
    // Ignore the native timestamp and the ordinary packet's unused padding.
    return !memcmp(a.data(),b.data(),0x48) && !memcmp(a.data()+0x50,b.data()+0x50,0x14) &&
           !memcmp(a.data()+0x68,b.data()+0x68,0x20);
}
bool StationarySystemMove(const Raw& raw,const BrushLabInputTrace::MouseRead& read)noexcept{
    if(!count||!records||status.recordsTruncated||!Continue(read))return false;
    const auto& last=records[count-1];
    if(!last.completed||last.added||last.message!=WM_MOUSEMOVE||last.sequence!=readFloor||
       last.session!=read.session||last.x!=read.dispatch.pt.x||last.y!=read.dispatch.pt.y)return false;
    const bool sameEndpoint=stationary.begin&&stationary.session==last.session&&stationary.sequence==last.sequence;
    const unsigned ordinal=sameEndpoint?stationary.ordinal+1:1;
    const DWORD previousNative=stationary.nativeTime;
    if(sameEndpoint){
        if(!stationary.completed||stationary.floorAfter!=readFloor||displayReturnCount!=stationary.ordinal||
           displayReturnCount>=displayReturns.size()||static_cast<int32_t>(read.dispatch.time-stationary.messageTime)<=0)return false;
        if(ordinal>2&&DWORD(read.dispatch.time-displayReturns[0].messageTime)>DisplayBurstMs)return false;
        if(ordinal==2)previousStationary=stationary;
    }else displayReturnCount=0;
    ++stationaryCandidates;stationary={};stationary.begin=Now();stationary.session=last.session;stationary.sequence=last.sequence;
    stationary.ordinal=ordinal;
    stationary.floorBefore=readFloor;stationary.sourceTime=last.sourceTime;stationary.messageTime=read.dispatch.time;
    stationary.nativeTime=Csp515MouseRaw::Read<DWORD>(raw,0x48);stationary.priorNativeTime=last.nativeTime;
    stationary.sourceRead=GetCurrentInputMessageSource(&stationary.origin)!=FALSE;
    LASTINPUTINFO lastInput{sizeof(lastInput)};
    stationary.inputRead=GetLastInputInfo(&lastInput)!=FALSE;stationary.lastInput=lastInput.dwTime;
    // The previous completed MOVE is immutable. Compare defined fields only,
    // excluding its timestamp and the ordinary packet's unused padding.
    stationary.sameFields=SameMoveFields(raw,binding.move);
    const auto native=stationary.nativeTime;
    if(!stationary.sourceRead||stationary.origin.originId!=IMO_SYSTEM||
       (stationary.origin.deviceType!=IMDT_MOUSE&&stationary.origin.deviceType!=IMDT_UNAVAILABLE)||
       !stationary.inputRead||stationary.lastInput!=last.sourceTime||!stationary.sameFields||
       read.dispatch.time==last.sourceTime||static_cast<int32_t>(native-last.nativeTime)<0||
       static_cast<int32_t>(native-binding.nativeDown)<0||DWORD(native-binding.nativeDown)>45000||
       (sameEndpoint&&static_cast<int32_t>(native-previousNative)<=0))return false;
    // The system can originate stationary WM_MOUSEMOVE without a named device.
    // Confirm the live held endpoint separately before forwarding the host's own message.
    POINT point{};
    stationary.cursorRead=GetCursorPos(&point)!=FALSE;
    stationary.cursorAtEndpoint=stationary.cursorRead&&point.x==last.x&&point.y==last.y;
    const bool capturedDrag=binding.capture==binding.window&&GetCapture()==binding.window;
    stationary.canvasAtEndpoint=stationary.cursorAtEndpoint&&(CanvasAt(point)==binding.canvas||capturedDrag);
    stationary.leftHeld=(GetAsyncKeyState(VK_LBUTTON)&0x8000)!=0;
    return stationary.canvasAtEndpoint&&stationary.leftHeld;
}
uintptr_t PassStationary(void* self,const void* untouched,const BrushLabInputTrace::MouseRead& read,POINT origin,HWND canvas){
    // Forward the actual host callback once. It owns no source sequence and cannot ACK a point.
    ++stationaryPasses;stationary.forwarded=true;uintptr_t result=0;
    __try{result=ForwardOriginal(self,untouched);stationary.completed=true;}
    __finally{
        const DWORD error=GetLastError();stationary.end=Now();stationary.floorAfter=readFloor;
        if(!stationary.completed)Fail(19);
        else if(status.pendingStop||!Continue(read)||!SameGeometry(binding,read.dispatch.hwnd,canvas,origin)||
                binding.epoch!=read.contextEpoch||binding.next!=readFloor||readFloor!=stationary.floorBefore||
                displayReturnCount>=displayReturns.size()||displayReturnCount+1!=stationary.ordinal)AbortOrFail(34);
        else{
            binding.lastElapsed=stationary.nativeTime-binding.nativeDown;
            displayReturns[displayReturnCount++]=stationary;
        }
        SetLastError(error);
    }
    return result;
}
bool MoveBeforeQueuedRelease(const Raw& raw,const BrushLabInputTrace::MouseRead& read,
                             void* self,POINT origin,HWND canvas) noexcept {
    if (!count || !records || status.recordsTruncated || !status.bound || status.pendingStop ||
        !binding.sourceMoveConsumed || binding.next!=readFloor || binding.next>=read.published ||
        read.published-binding.next!=1 || !Continue(read) || binding.self!=self ||
        binding.epoch!=read.contextEpoch || read.depth!=1 || read.overflow || read.sealed ||
        read.dispatch.message!=WM_MOUSEMOVE || read.dispatch.wParam!=MK_LBUTTON || read.dispatchExtra ||
        !Csp515MouseRaw::IsHeldMove(raw) || binding.capture!=binding.window ||
        !SameGeometry(binding,read.dispatch.hwnd,canvas,origin) || GetParent(canvas)!=binding.canvasParent ||
        GetForegroundWindow()!=root) return false;
    Input up{};
    if (!BrushLabInputTrace::ReadMouse(read,binding.next,up) || !PacketOkay(up) || up.extraInfo ||
        read.dispatchQpc<=0 || !BrushLabPendingRelease::SameQueuedEndpoint(records[count-1],up,
            {read.dispatch.pt,read.dispatch.time,uint64_t(read.dispatchQpc)},
            readFloor,read.published,read.session,binding.downContext)) return false;
    if (pendingRelease.session==read.session && pendingRelease.sequence==up.sequence) return false;
    const auto tick=read.dispatch.time;
    const auto now=GetTickCount();
    const auto timing=BrushLabPendingRelease::ClassifyTime(tick,up.sourceTime,now,DisplayBurstMs);
    if(timing==BrushLabPendingRelease::Timing::Unrelated)return false;
    pendingRelease.timing=timing;
    pendingRelease.messageTick=tick;
    pendingRelease.sourceUpTick=up.sourceTime;
    pendingRelease.ownerTick=now;
    pendingRelease.expected={};
    pendingRelease.originalUpTick=0;
    pendingRelease.confirmedAfterLaterMove=false;
    pendingRelease.abandonedAfterLaterMove=false;
    ++pendingRelease.candidates;
    pendingRelease.session=read.session;
    pendingRelease.sequence=up.sequence;
    pendingRelease.floorBefore=readFloor;
    pendingRelease.floorAfter=readFloor;
    const auto stamp=Csp515MouseRaw::Read<DWORD>(raw,0x48);
    pendingRelease.originalMoveTick=stamp;
    pendingRelease.sameFields=static_cast<int32_t>(stamp-records[count-1].nativeTime)>=0 && DWORD(stamp-binding.nativeDown)<=45000 &&
        SameMoveFields(raw,binding.move);
    LASTINPUTINFO lastInput{sizeof(lastInput)};
    pendingRelease.inputRead=GetLastInputInfo(&lastInput)!=FALSE;
    pendingRelease.lastInputTick=lastInput.dwTime;
    pendingRelease.lastInputMatches=pendingRelease.inputRead && lastInput.dwTime==up.sourceTime;
    INPUT_MESSAGE_SOURCE source{};
    pendingRelease.originRead=GetCurrentInputMessageSource(&source)!=FALSE;
    pendingRelease.systemOrigin=pendingRelease.originRead && source.originId==IMO_SYSTEM;
    pendingRelease.mouseDevice=pendingRelease.originRead && (source.deviceType==IMDT_MOUSE || source.deviceType==IMDT_UNAVAILABLE);
    pendingRelease.systemMouse=pendingRelease.systemOrigin && pendingRelease.mouseDevice;
    POINT cursor{};
    const bool capturedDrag=binding.capture==binding.window&&GetCapture()==binding.window;
    pendingRelease.cursorOnEndpoint=GetCursorPos(&cursor) && cursor.x==up.x && cursor.y==up.y && (CanvasAt(cursor)==canvas || capturedDrag);
    pendingRelease.buttonReleased=!(GetAsyncKeyState(VK_LBUTTON)&0x8000);
    pendingRelease.liveReleased=pendingRelease.cursorOnEndpoint && pendingRelease.buttonReleased;
    if(!pendingRelease.sameFields || !pendingRelease.lastInputMatches ||
       !pendingRelease.systemMouse || !pendingRelease.liveReleased)return false;
    if(pendingRelease.timing==BrushLabPendingRelease::Timing::LaterTick)
        pendingRelease.expected.Remember(up,uint64_t(read.dispatchQpc));
    return true;
}

uintptr_t ForwardMoveBeforeRelease(void* self,const void* raw,const BrushLabInputTrace::MouseRead& read,
                                   POINT origin,HWND canvas) {
    const auto floor=readFloor;
    const auto elapsed=binding.lastElapsed;
    bool returned=false;
    ++pendingRelease.forwarded;
    uintptr_t result=0;
    __try { result=ForwardOriginal(self,raw); returned=true; }
    __finally {
        const DWORD error=GetLastError();
        pendingRelease.floorAfter=readFloor;
        if (!returned) Fail(19);
        else if (status.pendingStop || !Continue(read) || binding.epoch!=read.contextEpoch ||
                 !SameGeometry(binding,read.dispatch.hwnd,canvas,origin) || binding.next!=floor ||
                 readFloor!=floor || binding.lastElapsed!=elapsed) AbortOrFail(34);
        else {
            ++pendingRelease.returned;
            pendingRelease.awaitingUp=pendingRelease.timing==BrushLabPendingRelease::Timing::LaterTick;
        }
        SetLastError(error);
    }
    return result;
}

uintptr_t Connected(void* self,const void* rawPointer,BrushLabInputTrace::MouseRead& read) {
    Raw raw{};if(!Read(raw.data(),rawPointer,raw.size())){if(status.bound)AbortOrFail(1);return ForwardOriginal(self,rawPointer);}
    const auto kind=Csp515MouseRaw::Read<uint32_t>(raw,0);const auto& m=read.dispatch;
    if(!MouseKind(kind,m.message))return ForwardOriginal(self,rawPointer);
    // Root-lifetime uncertainty blocks only a NEW compensated stroke. Original
    // MOVE/UP remain on their existing path; this DOWN is forwarded unchanged.
    if(kind==4&&!BrushLabDocumentWindow::CanEnableBrush(root)){
        SetEnabled(false,nullptr,nullptr);return ForwardOriginal(self,rawPointer);
    }
    ++status.originalMouse;
    if(status.failed)return ForwardOriginal(self,rawPointer);
    if(lastSession!=read.session){
        status.confirmedRelease={};
        if(status.bound){AbortOrFail(7);return ForwardOriginal(self,rawPointer);}
        lastSession=read.session;readFloor=read.begin;status.readFloor=readFloor;
    }
    if(StopForCanvasInteraction(read))return ForwardOriginal(self,rawPointer);
    if(readFloor<read.begin){Fail(27);return ForwardOriginal(self,rawPointer);}
    // Phase 4 Case 4: In persistent mode, if a new stroke DOWN arrives while an older stroke
    // is still bound (e.g. missed/interrupted prior UP), cleanly soft-abort the stale stroke
    // BEFORE Find() so the new stroke binds and catches up instead of dropping to native!
    if(kind==4&&status.bound&&persistentMode)SoftAbortStroke(5);
    // Hover defaults need not pass the stroke profile. A matched native hover
    // may retire only the non-stroke prefix before any future DOWN.
    if(!status.bound&&kind!=4){
        POINT origin{},screen{};uint64_t found=0;Input current{};
        const bool matched=(kind==1||(persistentMode&&kind==6))&&WindowPoint(self,m,origin,screen)&&Find(read,m,screen,readFloor,found,current);
        const auto result=ForwardOriginal(self,rawPointer);const auto error=GetLastError();
        if(matched&&enabled.load()&&!status.failed&&BrushLabInputTrace::Active()&&BrushLabInputTrace::Status().session==read.session)Acknowledge(read,found+1);
        SetLastError(error);return result;
    }
    // Between strokes an identity-verified ordinary UI click is not a failed
    // drawing attempt. Do not interpret a generic guard failure as a UI hit.
    if(!status.bound&&kind==4){
        POINT origin{},screen{};uint64_t found=0;Input current{};
        const bool hasPoint=WindowPoint(self,m,origin,screen);
        if(hasPoint&&!CanvasAt(screen)&&(persistentMode||ConfirmedNonCanvas(screen))){
            const bool matched=Find(read,m,screen,readFloor,found,current);
            const auto result=ForwardOriginal(self,rawPointer);const auto error=GetLastError();
            if(matched&&enabled.load()&&!status.failed&&BrushLabInputTrace::Active()&&BrushLabInputTrace::Status().session==read.session)Acknowledge(read,found+1);
            SetLastError(error);return result;
        }
        // Proactive non-brush tool / active-stylus bypass:
        // 1) When a Wintab/TabletPC stylus is active, never bind MouseBridge to driver-synthesized
        //    mouse WM_LBUTTONDOWN (dwExtraInfo==0) and never abort the active pen guide.
        // 2) When CSP's currently selected effective tool does not derive from PWBrushTool
        //    (e.g. Liquify, Selection, Move, Transform, Hand), never bind catchup on WM_LBUTTONDOWN.
        if(persistentMode){
            if(BrushLabInputTrace::IsStylusMouseSuppressed()){
                const bool matched=hasPoint&&Find(read,m,screen,readFloor,found,current,true);
                const auto result=ForwardOriginal(self,rawPointer);const auto error=GetLastError();
                if(matched&&enabled.load()&&!status.failed&&BrushLabInputTrace::Active()&&BrushLabInputTrace::Status().session==read.session)Acknowledge(read,found+1);
                SetLastError(error);return result;
            }
            const auto toolBrushCb=activeToolBrushQueryCb.load(std::memory_order_acquire);
            if(toolBrushCb&&!toolBrushCb()){
                const bool matched=hasPoint&&Find(read,m,screen,readFloor,found,current,true);
                ++status.nonBrushPassthroughs;
                ++status.proactiveNonBrushBypasses;
                SyncTelemetry();
                BrushLabInputTrace::ObserveGuideAbort(read.session,matched?current.observedQpc:0);
                const auto result=ForwardOriginal(self,rawPointer);const auto error=GetLastError();
                if(matched&&enabled.load()&&!status.failed&&BrushLabInputTrace::Active()&&BrushLabInputTrace::Status().session==read.session)Acknowledge(read,found+1);
                SetLastError(error);return result;
            }
        }
    }
    diagnostic={};diagnostic.raw=raw;diagnostic.message=m;diagnostic.session=read.session;diagnostic.published=read.published;
    diagnostic.extra=read.dispatchExtra;diagnostic.overflow=read.overflow;diagnostic.sealed=read.sealed;diagnostic.dispatchDepth=read.depth;
    const auto profileReject=ValidateStrokeRaw(raw);
    diagnostic.profileReject=unsigned(profileReject);
    if(read.overflow||read.sealed){Fail(2);return ForwardOriginal(self,rawPointer);}
    if(read.depth!=1||profileReject!=Csp515MouseRaw::Reject::None){
        // In persistent mode, modified clicks (Alt+Click eyedropper, Shift+Click,
        // Ctrl+Click, pen extraInfo) while unbound pass through cleanly without disabling.
        if(persistentMode&&!status.bound)return ForwardOriginal(self,rawPointer);
        AbortOrFail(2);return ForwardOriginal(self,rawPointer);
    }
    POINT origin{},screen{};HWND canvas=nullptr;
    if(!WindowBinding(self,m,origin,screen,canvas)||Csp515MouseRaw::Read<int32_t>(raw,4)!=GET_X_LPARAM(m.lParam)||Csp515MouseRaw::Read<int32_t>(raw,8)!=GET_Y_LPARAM(m.lParam)){
        if(persistentMode&&!status.bound)return ForwardOriginal(self,rawPointer);
        if(status.bound||kind==4)AbortOrFail(3);return ForwardOriginal(self,rawPointer);
    }
    uint64_t found=0;Input current{};
    const auto first=status.bound?binding.next:readFloor;
    const bool awaitingUp=pendingRelease.awaitingUp;
    bool matched=Find(read,m,screen,first,found,current,kind==4) && current.session==read.session;
    if(!matched&&persistentMode&&status.bound&&!awaitingUp){
        matched=FindBoundFallback(read,m,screen,first,found,current) && current.session==read.session;
    }
    if(awaitingUp && (!matched || kind!=6 || status.pendingStop || read.dispatchExtra || read.dispatchQpc<=0 ||
       binding.next!=readFloor || !pendingRelease.expected.IsNext(current,m,uint64_t(read.dispatchQpc),
            readFloor,found,read.session,binding.downContext))){
        if(!status.failed)AbortOrFail(4);
        return ForwardOriginal(self,rawPointer);
    }
    if(!matched){
        if(kind==1&&FirstNativeOnlyMove(raw,read,self,origin,canvas)){
            if(ObserveHeldEscape(read))return persistentMode?ForwardOriginal(self,rawPointer):PassAfterEscape(self,rawPointer,entryError);
            if(StopForCanvasInteraction(read))return ForwardOriginal(self,rawPointer);
            return InvokeNativeOnly(self,raw,read,origin,canvas);
        }
        if(kind==1 && MoveBeforeQueuedRelease(raw,read,self,origin,canvas)){
            if(ObserveHeldEscape(read))return persistentMode?ForwardOriginal(self,rawPointer):PassAfterEscape(self,rawPointer,entryError);
            if(StopForCanvasInteraction(read))return ForwardOriginal(self,rawPointer);
            // The host processes its own MOVE. Only the subsequent original UP
            // may acknowledge the queued release or advance the source clock.
            return ForwardMoveBeforeRelease(self,rawPointer,read,origin,canvas);
        }
        // Only observe the end of the already bound stroke after an unmatched
        // held MOVE with no pending source. Native refusal and ACK stay unchanged.
        if(!status.failed&&!status.pendingStop&&status.bound&&kind==1&&m.wParam==MK_LBUTTON&&
           !read.dispatchExtra&&Csp515MouseRaw::IsHeldMove(raw)&&
           binding.self==self&&binding.session==read.session&&binding.epoch==read.contextEpoch&&
           binding.next==readFloor&&readFloor==read.published&&binding.capture==binding.window&&
           SameGeometry(binding,m.hwnd,canvas,origin)&&GetParent(canvas)==binding.canvasParent&&
           GetForegroundWindow()==root&&BrushLabInputTrace::Active()&&!BrushLabInputTrace::Status().fenced){
            if(binding.sourceMoveConsumed&&StationarySystemMove(raw,read)){
                if(ObserveHeldEscape(read))return persistentMode?ForwardOriginal(self,rawPointer):PassAfterEscape(self,rawPointer,entryError);
                if(StopForCanvasInteraction(read))return ForwardOriginal(self,rawPointer);
                return PassStationary(self,rawPointer,read,origin,canvas);
            }
            if(!persistentMode){
                if(binding.sourceMoveConsumed)
                    BrushLabInputTrace::FinishCanvasArchiveHeldGesture(read.session,binding.downSequence,canvas,binding.capture);
                else if(binding.downSequence==readFloor&&!binding.nativeOnlyUsed&&!binding.lastElapsed)
                    BrushLabInputTrace::FinishCanvasArchiveHeldGesture(read.session,binding.downSequence,canvas,binding.capture,&screen);
            }
        }
        // In persistent mode, Windows/CSP can emit either:
        // (a) a stationary duplicate WM_MOUSEMOVE at the exact DOWN/last-committed coordinate
        //     before any new physical move enters the journal (binding.next == readFloor), or
        // (b) a 1-tick pre-DOWN coalesced WM_MOUSEMOVE right after DOWN (within 4px & 16ms)
        //     whose wParam gained MK_LBUTTON when dequeued after WM_LBUTTONDOWN.
        // Pass it through untouched without advancing binding.next or aborting the stroke!
        if(persistentMode&&status.bound&&!status.failed&&!status.pendingStop&&kind==1&&
           (m.wParam&~WPARAM(MK_XBUTTON1|MK_XBUTTON2))==MK_LBUTTON&&!read.dispatchExtra&&
           IsPersistentHeldMove(raw)&&
           binding.self==self&&binding.session==read.session&&binding.epoch==read.contextEpoch&&
           binding.next==readFloor&&SameGeometry(binding,m.hwnd,canvas,origin)){
            const int32_t dx=Csp515MouseRaw::Read<int32_t>(raw,4)-Csp515MouseRaw::Read<int32_t>(binding.move,4);
            const int32_t dy=Csp515MouseRaw::Read<int32_t>(raw,8)-Csp515MouseRaw::Read<int32_t>(binding.move,8);
            const int32_t dt=static_cast<int32_t>(m.time-binding.sourceDown);
            const bool exactSame=(dx==0&&dy==0);
            const bool preDownAdjacent=!binding.sourceMoveConsumed&&
                (dx>=-4&&dx<=4)&&(dy>=-4&&dy<=4)&&(dt>=-16&&dt<=16);
            if(exactSame||preDownAdjacent){
                if(ObserveHeldEscape(read))return ForwardOriginal(self,rawPointer);
                if(StopForCanvasInteraction(read))return ForwardOriginal(self,rawPointer);
                return ForwardOriginal(self,rawPointer);
            }
        }
        if(persistentMode&&!status.bound)return ForwardOriginal(self,rawPointer);
        AbortOrFail(4);return ForwardOriginal(self,rawPointer);
    }
    if(kind==4){
        if(status.bound){AbortOrFail(5);return ForwardOriginal(self,rawPointer);}
        binding={};binding.self=self;binding.window=m.hwnd;binding.canvas=canvas;binding.origin=origin;binding.session=read.session;
        binding.next=found+1;binding.epoch=read.contextEpoch;binding.sourceDown=current.sourceTime;
        binding.canvasParent=GetParent(canvas);
        binding.downSequence=current.sequence;binding.downContext=current.context;binding.downQpc=current.observedQpc;
        binding.nativeDown=Csp515MouseRaw::Read<uint32_t>(raw,0x48);binding.move=raw;
        if(persistentMode){
            const auto btns=Csp515MouseRaw::Read<uint32_t>(binding.move,0xc);
            if((btns&0x18u)!=0u)Csp515MouseRaw::Write(binding.move,0xc,btns&~0x18u);
        }
        if(!GetWindowRect(root,&binding.rootRect)||!GetWindowRect(canvas,&binding.canvasRect)){AbortOrFail(6);return ForwardOriginal(self,rawPointer);}
        const auto activityFn=persistentMode?brushActivityQueryCb.load(std::memory_order_acquire):nullptr;
        binding.brushProbeActive=(activityFn!=nullptr);
        binding.brushConfirmed=!binding.brushProbeActive;
        binding.brushActivityAtDown=activityFn?activityFn():0ULL;
        binding.unconfirmedMoves=0;
        binding.downScreenX=current.x;binding.downScreenY=current.y;
        binding.lastDispatchedX=current.x;binding.lastDispatchedY=current.y;
        binding.lastDispatchedTime=current.sourceTime;
        status.bound=true;
        // Physical input can already have completed and reached a palette
        // before the owner's first DOWN callback. Keep this original unclaimed.
        if(StopForCanvasInteraction(read))return ForwardOriginal(self,rawPointer);
        ++status.strokes;++status.matched;lastSession=read.session;SyncTelemetry();
        binding.escapeArmed=GetForegroundWindow()==root&&(GetAsyncKeyState(VK_ESCAPE)&0x8000)==0;
        const auto result=Invoke(self,raw,current,false);const auto after=GetLastError();
        if(!Continue(read)){
            if(!persistentMode||status.bound||status.failed)AbortOrFail(28);
            SetLastError(after);return result;
        }
        if(binding.brushProbeActive&&!binding.brushConfirmed&&activityFn&&activityFn()!=binding.brushActivityAtDown){
            binding.brushConfirmed=true;
        }
        binding.capture=GetCapture();
        if(Acknowledge(read,found+1)){
            const BrushLabTabDelivery::StrokeKey key{binding.session,binding.downContext,UINT_PTR(binding.canvas),binding.downSequence,binding.downQpc};
            BrushLabTabWindow::BindSource(key);
            BrushLabDocumentWindow::BindSource(key);
            BrushLabInputTrace::ObserveGuideProgress(binding.session,binding.canvas,binding.downQpc,current.observedQpc,false);
        }
        SetLastError(after);return result;
    }
    if(binding.self!=self||binding.session!=read.session||binding.epoch!=read.contextEpoch||!SameGeometry(binding,m.hwnd,canvas,origin)){AbortOrFail(7);return ForwardOriginal(self,rawPointer);}
    // Validate the entire fixed prefix before modifying the native stroke. An
    // unsupported point or explicit capture boundary cannot be silently skipped.
    auto check=binding;Input p{};Raw extra{};uint32_t elapsed=0;uint64_t upQpc=0;
    for(uint64_t i=first;i<found;++i){
        if(!BrushLabInputTrace::ReadMouse(read,i,p)){
            AbortOrFail(8);return ForwardOriginal(self,rawPointer);
        }
        if(persistentMode&&p.source==BrushLabInput::Source::MouseLowLevel&&IsSideButtonMessage(p.message))continue;
        if(!PacketOkay(p)||p.message!=WM_MOUSEMOVE||p.session!=binding.session||
           !PointInStrokeBounds(binding,POINT{p.x,p.y})||!MakeMove(binding.move,p,check,extra,elapsed)){
            AbortOrFail(8);return ForwardOriginal(self,rawPointer);
        }
        check.lastElapsed=elapsed;
    }
    uint32_t currentElapsed=current.sourceTime-binding.sourceDown;
    if(persistentMode&&static_cast<int32_t>(currentElapsed)<0&&static_cast<int32_t>(currentElapsed)>=-32)currentElapsed=0;
    const uint32_t maxStrokeElapsed=persistentMode?300000u:45000u;
    if(currentElapsed>maxStrokeElapsed){AbortOrFail(9);return ForwardOriginal(self,rawPointer);}
    if(currentElapsed<check.lastElapsed){
        if(!persistentMode||(check.lastElapsed-currentElapsed)>32u){AbortOrFail(9);return ForwardOriginal(self,rawPointer);}
        currentElapsed=check.lastElapsed;
    }
    // The complete physical UP may already be in the journal while this native
    // MOVE is late. This is recorded separately, never used to move native UP.
    for(uint64_t i=found;i<read.published;++i){if(!BrushLabInputTrace::ReadMouse(read,i,p))break;if(p.message==WM_LBUTTONUP&&p.source==BrushLabInput::Source::MouseLowLevel){upQpc=p.observedQpc;break;}if(p.message==WM_LBUTTONDOWN&&i>found)break;}
    // Prevent Windows 5-second HungAppTimeout / DWM Ghost window overlay during long
    // synchronous catchup bursts without removing messages or triggering WndProc reentrancy.
    uint64_t lastKeepAlive=Now();
    const uint64_t keepAliveInterval=ticksPerSecond?(ticksPerSecond/20):0; // ~50 ms
    if(persistentMode&&found>first)KeepAliveWindowQueue();
    CatchupBurstPaceScope burstPace{};
    const uint64_t burstTotal=(found>first)?(found-first):0ULL;
    if(persistentMode&&found>first+1)burstPace.Enter(binding.canvas);
    for(uint64_t i=first;i<found;++i){
        const uint64_t iterNow=Now();
        if(persistentMode&&keepAliveInterval&&iterNow>=lastKeepAlive&&(iterNow-lastKeepAlive)>=keepAliveInterval){
            KeepAliveWindowQueue();
            lastKeepAlive=iterNow;
        }
        if(!Continue(read)||!BrushLabInputTrace::ReadMouse(read,i,p)||!SameGeometry(binding,m.hwnd,canvas,origin)){
            burstPace.Leave();
            if(!persistentMode||status.bound||status.failed)AbortOrFail(21);
            return ForwardOriginal(self,rawPointer);
        }
        if(persistentMode&&p.source==BrushLabInput::Source::MouseLowLevel&&IsSideButtonMessage(p.message)){
            binding.next=i+1;
            if(!Acknowledge(read,i+1)){burstPace.Leave();return ForwardOriginal(self,rawPointer);}
            continue;
        }
        if(!MakeMove(binding.move,p,binding,extra,elapsed)){
            burstPace.Leave();
            if(!persistentMode||status.bound||status.failed)AbortOrFail(21);
            return ForwardOriginal(self,rawPointer);
        }
        if(ObserveHeldEscape(read)){burstPace.Leave();return persistentMode?ForwardOriginal(self,rawPointer):PassAfterEscape(self,rawPointer,entryError);}
        if(StopForCanvasInteraction(read)){burstPace.Leave();return ForwardOriginal(self,rawPointer);}
        // High-frequency mouse micro-point / collinear coalescing (persistent confirmed brush strokes only).
        if(persistentMode&&binding.brushConfirmed){
            LONG nextX=current.x,nextY=current.y;
            for(uint64_t j=i+1;j<found;++j){
                Input np{};
                if(!BrushLabInputTrace::ReadMouse(read,j,np))break;
                if(np.source==BrushLabInput::Source::MouseLowLevel&&IsSideButtonMessage(np.message))continue;
                nextX=np.x;nextY=np.y;
                break;
            }
            if(ShouldCoalesceMicroMove(binding.lastDispatchedX,binding.lastDispatchedY,binding.lastDispatchedTime,p,nextX,nextY,burstTotal)){
                ++status.coalescedMicroMoves;
                binding.lastElapsed=elapsed;binding.next=i+1;
                if(!Acknowledge(read,i+1)){burstPace.Leave();return ForwardOriginal(self,rawPointer);}
                BrushLabInputTrace::ObserveGuideProgress(binding.session,binding.canvas,binding.downQpc,p.observedQpc,false);
                continue;
            }
        }
        if(upQpc&&iterNow>upQpc)++status.afterPhysicalUp;
        const uint64_t invokeStart=Now();
        Invoke(self,extra,p,true);
        const uint64_t invokeEnd=Now();
        burstPace.Tick();
        if(!Continue(read)){
            burstPace.Leave();
            if(!persistentMode||status.bound||status.failed)AbortOrFail(24);
            return ForwardOriginal(self,rawPointer);
        }
        binding.sourceMoveConsumed=true;
        binding.lastElapsed=elapsed;binding.next=i+1;
        binding.lastDispatchedX=p.x;binding.lastDispatchedY=p.y;binding.lastDispatchedTime=p.sourceTime;
        if(!Acknowledge(read,i+1)){burstPace.Leave();return ForwardOriginal(self,rawPointer);}
        BrushLabInputTrace::ObserveGuideProgress(binding.session,binding.canvas,binding.downQpc,p.observedQpc,false);
        if(ShouldDemoteNonBrush(invokeEnd>=invokeStart?(invokeEnd-invokeStart):0ULL,p.x,p.y)){
            burstPace.Leave();
            const auto passthroughResult=ForwardOriginal(self,rawPointer);
            const auto passthroughError=GetLastError();
            DemoteNonBrushStroke(read,found+1);
            SetLastError(passthroughError);
            return passthroughResult;
        }
    }
    burstPace.Leave();
    if(persistentMode&&found>first)KeepAliveWindowQueue();
    if(!Continue(read)||!BrushLabInputTrace::ReadMouse(read,found,p)||!SameGeometry(binding,m.hwnd,canvas,origin)){
        if(!persistentMode||status.bound||status.failed)AbortOrFail(22);
        return ForwardOriginal(self,rawPointer);
    }
    if(StopForCanvasInteraction(read))return ForwardOriginal(self,rawPointer);
    if(found>first&&ObserveHeldEscape(read))return persistentMode?ForwardOriginal(self,rawPointer):PassAfterEscape(self,rawPointer,entryError);
    if(awaitingUp){
        // The original system MOVE already ran on the native dispatch clock.
        // Keep the genuine matching UP on that same clock and require order.
        const auto nativeUp=Csp515MouseRaw::Read<DWORD>(raw,0x48);
        pendingRelease.originalUpTick=nativeUp;
        if(!BrushLabPendingRelease::NativeOrder(pendingRelease.originalMoveTick,nativeUp,binding.nativeDown)){
            AbortOrFail(4);return ForwardOriginal(self,rawPointer);
        }
    }else Csp515MouseRaw::Write(raw,0x48,uint64_t(static_cast<uint32_t>(binding.nativeDown+currentElapsed)));
    if(upQpc&&Now()>upQpc)++status.afterPhysicalUp;
    const uint64_t nativeStart=Now();
    const auto result=Invoke(self,raw,current,false);const auto nativeError=GetLastError();
    const uint64_t nativeEnd=Now();
    const auto nativeReturned=kind==6?nativeEnd:0;
    if(!Continue(read)){
        if(!persistentMode||status.bound||status.failed)AbortOrFail(25);
        SetLastError(nativeError);return result;
    }
    if(!Acknowledge(read,found+1)){SetLastError(nativeError);return result;}
    ++status.matched;SyncTelemetry();
    binding.lastElapsed=currentElapsed;binding.next=found+1;
    if(kind==1){
        binding.move=raw;
        if(persistentMode){
            const auto btns=Csp515MouseRaw::Read<uint32_t>(binding.move,0xc);
            if((btns&0x18u)!=0u)Csp515MouseRaw::Write(binding.move,0xc,btns&~0x18u);
        }
        binding.sourceMoveConsumed=true;
        binding.lastDispatchedX=current.x;binding.lastDispatchedY=current.y;binding.lastDispatchedTime=current.sourceTime;
        if(ShouldDemoteNonBrush(nativeEnd>=nativeStart?(nativeEnd-nativeStart):0ULL,current.x,current.y)){
            DemoteNonBrushStroke(read,0);
            SetLastError(nativeError);return result;
        }
        BrushLabInputTrace::ObserveGuideProgress(binding.session,binding.canvas,binding.downQpc,current.observedQpc,false);
    }
    if(kind==6){
        // Guarantee zero dirty VRAM tiles survive past stroke completion (before Undo/Save/Close
        // and before publishing the final internal-ACK release to LiveCanvasGuide).
        FlushVramOnBoundary();
        // The genuine source UP returned and its existing acknowledgement succeeded.
        if(!status.pendingStop){
            status.confirmedRelease={binding.session,binding.canvas,binding.downSequence,current.sequence};
#ifdef BRUSHLAB_TAB_DELIVERY_EXPERIMENT
            BrushLabTabWindow::OwnerRelease({binding.session,binding.downContext,UINT_PTR(binding.canvas),binding.downSequence,binding.downQpc},
                                           current.sequence,nativeReturned,readFloor);
#endif
#ifdef BRUSHLAB_DOCUMENT_ROUTE_EXPERIMENT
            BrushLabDocumentWindow::OwnerRelease({binding.session,binding.downContext,UINT_PTR(binding.canvas),binding.downSequence,binding.downQpc},
                                                current.sequence,nativeReturned,readFloor);
#endif
            BrushLabInputTrace::ObserveGuideRelease(binding.session,binding.canvas,binding.downQpc,current.observedQpc);
            BrushLabInputTrace::TrackReleaseReturn(read,current.sequence);
            if(nativeReturned>current.observedQpc){
                LARGE_INTEGER fq{};
                if(QueryPerformanceFrequency(&fq)&&fq.QuadPart>0){
                    const uint64_t tailUs=static_cast<uint64_t>((double(nativeReturned-current.observedQpc)*1000000.0)/double(fq.QuadPart));
                    BrushLabTelemetry::NotifyReleaseTailUs(tailUs);
                }
            }
            BrushLabTelemetry::NotifyActivity();
            if(pendingRelease.awaitingUp){
                pendingRelease.awaitingUp=false;
                pendingRelease.confirmedAfterLaterMove=true;
                ++pendingRelease.originalUpClocks;
            }
        }
        if(pendingRelease.awaitingUp){
            pendingRelease.awaitingUp=false;
            pendingRelease.abandonedAfterLaterMove=true;
        }
        ++status.upCompleted;status.bound=false;binding={};if(status.pendingStop)status.drainCompleted=true;SyncTelemetry();
    }
    SetLastError(nativeError);return result;
}
uintptr_t CoreBody(void* self,const void* raw) {
    const DWORD error=GetLastError();
    if(!enabled.load(std::memory_order_relaxed)||!Owner())return original(self,raw);
    if(status.earlyEscapeWaiting){
        CheckEscapeWait(BrushLabInputTrace::Status());
        if(status.earlyEscapeWaiting&&self!=binding.self)Fail(37);
        return PassAfterEscape(self,raw,error);
    }
    if(depth){
        if(persistentMode){
            if(status.bound)SoftAbortStroke(23);
            SetLastError(error);return original(self,raw);
        }
        const bool first=ObserveFirstNested(self);
        if(first&&ArchiveEligible()){
            firstNested.archiveRequest=true;
            BrushLabInputTrace::KeepCanvasArchiveAfterRefusal(forwarding.sequence,binding.window);
        }
        Fail(23);
        if(first)return ForwardFirstNested(self,raw,error);
        SetLastError(error);return original(self,raw);
    }
    if(FenceObserved())return PassAndFinish(self,raw,error);
    MSG message{};uint64_t extra=0;unsigned dispatchDepth=0;
    if(!BrushLabInputTrace::CurrentDispatch(message,extra,dispatchDepth)){if(status.bound)AbortOrFail(29);return PassAndFinish(self,raw,error);}
    if(persistentMode&&IsSideButtonMessage(message.message))return PassAndFinish(self,raw,error);
    if(message.message==WM_LBUTTONDOWN)status.confirmedRelease={};
    BrushLabInputTrace::MouseRead read;
    if(!BrushLabInputTrace::BeginMouseRead(message.hwnd,read)){if(status.bound)AbortOrFail(30);return PassAndFinish(self,raw,error);}
    const auto previousError=entryError;entryError=error;++depth;uintptr_t result=0;SetLastError(error);
    __try{result=Connected(self,raw,read);}
    __finally{const auto after=GetLastError();--depth;entryError=previousError;BrushLabInputTrace::EndMouseRead(read);FinishStop();SetLastError(after);}
    return result;
}
uintptr_t Core(void* self,const void* raw){
    uintptr_t result=0;++coreCallbackDepth;
    __try{result=CoreBody(self,raw);}
    __finally{const auto error=GetLastError();--coreCallbackDepth;SetLastError(error);}
    return result;
}
__declspec(noinline) uintptr_t Hook(void* self,const void* raw){
    // Keep the independent callback guard active for every original wrapper,
    // including unsupported callers and the tail of Core's lease finalization.
    const auto caller=reinterpret_cast<uintptr_t>(_ReturnAddress());
    uintptr_t result=0;++coreCallbackDepth;
    __try{result=caller==hostBase+BrushLabProfileV2::Active().paint.MouseDefaultEventCaller?Core(self,raw):original(self,raw);}
    __finally{const auto error=GetLastError();--coreCallbackDepth;SetLastError(error);}
    return result;
}
__declspec(noinline) uintptr_t BridgeHook(CspModDefaultEventFn next,void* self,const void* raw,uintptr_t caller){
    original=next;
    uintptr_t result=0;++coreCallbackDepth;
    __try{result=caller==hostBase+BrushLabProfileV2::Active().paint.MouseDefaultEventCaller?Core(self,raw):next(self,raw);}
    __finally{const auto error=GetLastError();--coreCallbackDepth;SetLastError(error);}
    return result;
}
}
bool InstallWithBridge(uintptr_t host,uintptr_t core,const CspModBrushBridgeV1& bridge)noexcept{
    Error saved;if(installed)return host==hostBase&&core==coreBase;if(installFault)return false;
    if(!host||!core||!bridge.registerEventHook||!bridge.isHookOwned)return false;
    HMODULE pinnedCore=nullptr,pinnedSelf=nullptr;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,reinterpret_cast<LPCWSTR>(core),&pinnedCore)||
       reinterpret_cast<uintptr_t>(pinnedCore)!=core||
       !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,reinterpret_cast<LPCWSTR>(&BridgeHook),&pinnedSelf))return false;
    hostBase=host;coreBase=core;
    if(!bridge.registerEventHook(&BridgeHook)){installFault=true;return false;}
    installed=true;return true;
}
bool Install(uintptr_t host,uintptr_t core)noexcept{
    Error saved;if(installed)return host==hostBase&&core==coreBase;if(installFault)return false;
    if(!host||!BrushLabR67EventProfile::Verify(core))return false;
    void* target=reinterpret_cast<void*>(core+BrushLabR67EventProfile::HookEvent);void* trampoline=nullptr;
    if(MH_CreateHook(target,reinterpret_cast<void*>(&Hook),&trampoline)!=MH_OK)return false;
    if(MH_QueueEnableHook(target)!=MH_OK){if(MH_RemoveHook(target)!=MH_OK)installFault=true;return false;}
    original=reinterpret_cast<Function>(trampoline);hostBase=host;coreBase=core;
    if(MH_ApplyQueued()!=MH_OK){installFault=true;MH_DisableHook(target);return false;}
    installed=true;return true;
}
void SetStrokeFlushCallback(StrokeFlushFn fn)noexcept{
    strokeFlushCb.store(fn,std::memory_order_release);
}
void SetCatchupBurstPaceCallback(CatchupBurstPaceFn fn)noexcept{
    catchupBurstPaceCb.store(fn,std::memory_order_release);
}
void SetBrushActivityQueryCallback(BrushActivityQueryFn fn)noexcept{
    brushActivityQueryCb.store(fn,std::memory_order_release);
}
void SetActiveToolBrushQueryCallback(ActiveToolBrushQueryFn fn)noexcept{
    activeToolBrushQueryCb.store(fn,std::memory_order_release);
}
bool SetEnabled(bool on,HWND panelWindow,const wchar_t* folder,bool persistent)noexcept{
    Error saved;if(owner&&!Owner())return false;
    if(!on){
        status.confirmedRelease={};
        BrushLabInputTrace::StopCanvasArchive();
        if(!owner){enabled=false;status.enabled=false;persistentMode=false;return true;}
        if(!enabled.load()&&!status.pendingStop&&!status.bound){persistentMode=false;return coreCallbackDepth?true:Save();}
        if(status.earlyEscapeWaiting)Fail(36);else if(status.bound)Fail(20);status.pendingStop=true;status.drainCompleted=false;
        // Explicit force-stop is also nonblocking when invoked inside native.
        enabled=false;status.enabled=false;persistentMode=false;if(depth)return true;FinishStop();return coreCallbackDepth?true:Save();
    }
    if(!BrushLabDocumentWindow::CanEnableBrush(panelWindow?BrushLabInput::RootOwner(panelWindow):root))return false;
    if(enabled.load())return Owner();
    if(!installed||!panelWindow||!IsWindow(panelWindow)||depth||coreCallbackDepth)return false;
    if(!evidenceSaved&&!Save())return false;
    DWORD pid=0;const auto thread=GetCurrentThreadId();if(GetWindowThreadProcessId(panelWindow,&pid)!=thread||pid!=GetCurrentProcessId())return false;
    try{if(!records)records=std::make_unique<Record[]>(Capacity);}catch(...){return false;}
    owner=thread;panel=panelWindow;root=BrushLabInput::RootOwner(panel);if(!root)return false;
    LARGE_INTEGER frequency{};
    if(!QueryPerformanceFrequency(&frequency)||frequency.QuadPart<=0)return false;
    ticksPerSecond=static_cast<uint64_t>(frequency.QuadPart);
    if(!BrushLabNativeStroke::SetEnabled(true,owner))return false;
    BrushLabInputTrace::SetBoundaryPolicy(BoundaryPolicy);
    const auto previousStop=status.lastStop;stationary={};previousStationary={};stationaryCandidates=stationaryPasses=0;displayReturnCount=0;
    pendingRelease={};
    if(folder)wcsncpy_s(output,folder,_TRUNCATE);status={};status.lastStop=previousStop;binding={};diagnostic={};firstNested={};genuineUpEntry={};count=0;nativeOnlyCount=0;lastSession=0;readFloor=0;
    persistentMode=persistent;
    evidenceSaved=false;status.enabled=true;enabled=true;SyncTelemetry();return true;
}
bool RequestDisable()noexcept{
    Error saved;if(owner&&!Owner())return false;
    status.confirmedRelease={};
    BrushLabInputTrace::StopCanvasArchive();
    if(!owner){enabled=false;status.enabled=false;return true;}
    if(!enabled.load()&&!status.pendingStop)return coreCallbackDepth?true:Save();
    status.pendingStop=true;status.drainCompleted=false;
    if(status.earlyEscapeWaiting){
        if(!FenceObserved())Fail(36);
        FinishStop();return coreCallbackDepth?true:Save();
    }
    if(status.bound||depth)return true;
    status.drainCompleted=!status.failed;FinishStop();return coreCallbackDepth?true:Save();
}
bool PollControl()noexcept{
    Error saved;if(!Owner()||coreCallbackDepth||depth)return false;
    const auto source=BrushLabInputTrace::Status();RecordFence(source);RefreshLastSource(source);
    if(enabled.load()){
        if(status.earlyEscapeWaiting)CheckEscapeWait(source);
        // Preparing is a valid asynchronous startup. A dead continuous source
        // cannot supply the real UP, so an awaiting close must fail explicitly.
        if(FenceObserved(source))FinishStop();
        else if(source.continuous&&(source.error||(source.phase!=BrushLabInputTrace::Phase::Preparing&&source.phase!=BrushLabInputTrace::Phase::Recording))){Fail(31);FinishStop();}
    }
    if(status.pendingStop&&!status.bound)FinishStop();
    return status.savePending?Save():true;
}
bool ReadExecutionState(ExecutionState& out)noexcept{
    Error saved;
    // Before installation there cannot be an installed callback owned by a
    // different thread. Once installed, only the recorded owner may inspect.
    if(!owner){if(installed)return false;out={};return true;}
    if(!Owner())return false;
    out={owner,root,enabled.load(std::memory_order_acquire),status.pendingStop,status.bound,
         depth,coreCallbackDepth,nativeUpDepth};return true;
}
bool InNativeCallback()noexcept{return coreCallbackDepth!=0||depth!=0;}
Status GetStatus()noexcept{
    if(owner&&!Owner())return {};
    auto s=status;s.enabled=enabled.load();
    if(s.confirmedRelease.session){
        // The source can change or end between owner callbacks. Reading this
        // status never claims unread input or alters the recorded native return.
        Error saved;
        const auto source=BrushLabInputTrace::Status();
        if(!s.enabled||s.pendingStop||s.failed||!BrushLabInputTrace::Active()||
           source.session!=s.confirmedRelease.session||source.phase!=BrushLabInputTrace::Phase::Recording||
           source.fenced||source.error)
            s.confirmedRelease={};
    }
    return s;
}
TelemetrySnapshot Telemetry()noexcept{
    TelemetrySnapshot out{};
    out.enabled=enabled.load(std::memory_order_relaxed);
    out.bound=atomicTelemetry.bound.load(std::memory_order_relaxed);
    out.matched=atomicTelemetry.matched.load(std::memory_order_relaxed);
    out.added=atomicTelemetry.added.load(std::memory_order_relaxed);
    out.completed=atomicTelemetry.completed.load(std::memory_order_relaxed);
    out.upCompleted=atomicTelemetry.upCompleted.load(std::memory_order_relaxed);
    out.softAborts=atomicTelemetry.softAborts.load(std::memory_order_relaxed);
    out.nonBrushPassthroughs=atomicTelemetry.nonBrushPassthroughs.load(std::memory_order_relaxed);
    out.coalescedMicroMoves=atomicTelemetry.coalescedMicroMoves.load(std::memory_order_relaxed);
    return out;
}
bool Enabled()noexcept{return enabled.load(std::memory_order_relaxed);}
void WriteWindow(FILE* f,const char* name,const WindowSnapshot& s)noexcept{
    fprintf(f,",\"%s\":{\"observed\":%s,\"qpc\":%llu,\"thread\":%lu,\"capture\":%llu,\"capture_thread\":%lu,\"capture_pid\":%lu,\"foreground\":%llu}",
        name,s.qpc?"true":"false",s.qpc,s.thread,UINT_PTR(s.capture),s.captureThread,s.capturePid,UINT_PTR(s.foreground));
}
bool Save()noexcept{
    Error saved;if(coreCallbackDepth||depth||!Owner()||enabled.load())return false;
    if(evidenceSaved){status.savePending=false;status.saveFailed=false;return true;}
    status.savePending=true;
    const auto source=BrushLabInputTrace::Status();RecordFence(source);RefreshLastSource(source);
    if(source.fenced&&source.boundary.origin==BrushLabInputTrace::BoundaryOrigin::None)return false;
    if(!output[0]){status.saveFailed=true;return false;}
    const auto observer=BrushLabNativeStroke::Status();
    if(observer.enabled||!observer.drained)return false;
    // The observer owns its idempotent evidence path. Complete it before
    // creating a bridge file so a temporarily undrained observer cannot cause
    // duplicate full bridge JSON on repeated control ticks.
    if(!BrushLabNativeStroke::WriteEvidence(output)){status.saveFailed=true;return false;}
    wchar_t path[1500]{};swprintf_s(path,L"%s\\mouse-bridge-%lu-%llu.json",output,GetCurrentProcessId(),Now());
    FILE* f=nullptr;if(_wfopen_s(&f,path,L"wx")||!f){status.saveFailed=true;return false;}
    fprintf(f,"{\"schema\":\"mouse-native-bridge-r101\",\"pid\":%lu,\"failed\":%s,\"reason\":%u,\"soft_aborts\":%llu,\"last_soft_abort_reason\":%u,\"last_soft_abort_message\":%u,\"last_soft_abort_cause\":%u,\"last_soft_abort_origin\":%u,\"bound\":%s,\"original_mouse\":%llu,\"matched\":%llu,\"added\":%llu,\"completed\":%llu,\"strokes\":%llu,\"up_completed\":%llu,\"after_physical_up\":%llu,\"boundary_stopped\":%s,\"boundary_origin\":%u,\"boundary_cause\":%u,\"boundary_message\":%u,\"expected_capture_releases\":%llu,\"boundary_is_document_generation\":false,\"system_input_replayed\":false,\"native_readers_deferred\":false,\"mouse_only\":true,\"pen_supported\":false,\"final_pixels_verified\":false,\"clock_policy\":\"%s\",\"records\":[",GetCurrentProcessId(),status.failed?"true":"false",status.reason,status.softAborts,status.lastSoftAbortReason,status.lastSoftAbortMessage,status.lastSoftAbortCause,status.lastSoftAbortOrigin,status.bound?"true":"false",status.originalMouse,status.matched,status.added,status.completed,status.strokes,status.upCompleted,status.afterPhysicalUp,status.boundaryStopped?"true":"false",status.boundaryOrigin,status.boundaryCause,status.boundaryMessage,status.expectedCaptureReleases,
        pendingRelease.originalUpClocks?"source_relative_except_verified_original_release":"source_relative_to_native_down");
    for(size_t i=0;i<count;++i){const auto& r=records[i];fprintf(f,"%s{\"sequence\":%llu,\"session\":%llu,\"qpc\":%llu,\"message\":%u,\"source_time\":%u,\"native_time\":%u,\"added\":%u,\"completed\":%u,\"screen\":[%d,%d],\"client\":[%d,%d],\"return\":%llu}",i?",":"",r.sequence,r.session,r.qpc,r.message,r.sourceTime,r.nativeTime,r.added,r.completed,r.x,r.y,r.clientX,r.clientY,r.returnValue);}
    fprintf(f,"],\"canvas_interaction\":{\"click_sequence\":%llu,\"click_qpc\":%llu,\"target_hwnd\":%llu,\"acknowledged_end_at_stop\":%llu,\"document_tool_layer_identity_verified\":false},",status.uiClickSequence,status.uiClickQpc,status.uiClickWindow,status.contextStopFloor);
    fprintf(f,"\"bound_stroke_at_outside_click\":{\"matched\":%s,\"session\":%llu,\"canvas_hwnd\":%llu,"
              "\"down_sequence\":%llu,\"source_up_sequence\":%llu},",status.uiStrokeUp?"true":"false",
            status.uiStrokeSession,status.uiStrokeCanvas,status.uiStrokeDown,status.uiStrokeUp);
    fprintf(f,"\"stationary_burst_ms\":%u,\"stationary_returns\":[",DisplayBurstMs);
    for(unsigned i=0;i<displayReturnCount;++i){
        const auto& r=displayReturns[i];
        fprintf(f,"%s{\"ordinal\":%u,\"session\":%llu,\"sequence\":%llu,\"begin\":%llu,\"end\":%llu,\"floor_before\":%llu,\"floor_after\":%llu,\"source_time\":%lu,\"message_time\":%lu,\"native_time\":%lu,\"origin\":%u,\"device\":%u,\"same_fields\":%u,\"live_endpoint\":%u,\"last_input_match\":%u,\"returned\":%u}",
                i?",":"",r.ordinal,r.session,r.sequence,r.begin,r.end,r.floorBefore,r.floorAfter,r.sourceTime,r.messageTime,r.nativeTime,
                unsigned(r.origin.originId),unsigned(r.origin.deviceType),unsigned(r.sameFields),unsigned(r.canvasAtEndpoint&&r.leftHeld),
                unsigned(r.inputRead&&r.lastInput==r.sourceTime),unsigned(r.completed));
    }
    fputs("],",f);
    fprintf(f,"\"stationary_ordinal\":%u,\"stationary_first\":{\"session\":%llu,\"sequence\":%llu,\"begin\":%llu,\"end\":%llu,\"floor_before\":%llu,\"floor_after\":%llu,\"source_time\":%lu,\"message_time\":%lu,\"native_time\":%lu,\"origin\":%u,\"device\":%u,\"same_fields\":%u,\"live_endpoint\":%u,\"last_input_match\":%u,\"returned\":%u},",
            stationary.ordinal,previousStationary.session,previousStationary.sequence,previousStationary.begin,previousStationary.end,
            previousStationary.floorBefore,previousStationary.floorAfter,previousStationary.sourceTime,previousStationary.messageTime,
            previousStationary.nativeTime,unsigned(previousStationary.origin.originId),unsigned(previousStationary.origin.deviceType),
            unsigned(previousStationary.sameFields),unsigned(previousStationary.canvasAtEndpoint&&previousStationary.leftHeld),
            unsigned(previousStationary.inputRead&&previousStationary.lastInput==previousStationary.sourceTime),unsigned(previousStationary.completed));
    fprintf(f,"\"stationary_candidates\":%llu,\"stationary_originals_forwarded\":%llu,\"stationary_endpoint\":{\"cursor_read\":%u,\"same_point\":%u,\"same_canvas\":%u,\"left_held\":%u},",
            stationaryCandidates,stationaryPasses,unsigned(stationary.cursorRead),unsigned(stationary.cursorAtEndpoint),
            unsigned(stationary.canvasAtEndpoint),unsigned(stationary.leftHeld));
    fprintf(f,"\"stationary_message\":{\"session\":%llu,\"last_move_sequence\":%llu,\"begin_qpc\":%llu,\"end_qpc\":%llu,\"source_time\":%lu,\"last_input\":%lu,\"message_time\":%lu,\"native_time\":%lu,\"prior_native_time\":%lu,\"source_read\":%u,\"device\":%u,\"origin\":%u,\"last_input_read\":%u,\"same_fields\":%u,\"forwarded\":%u,\"returned\":%u,\"floor_before\":%llu,\"floor_after\":%llu},",
            stationary.session,stationary.sequence,stationary.begin,stationary.end,stationary.sourceTime,stationary.lastInput,
            stationary.messageTime,stationary.nativeTime,stationary.priorNativeTime,unsigned(stationary.sourceRead),unsigned(stationary.origin.deviceType),
            unsigned(stationary.origin.originId),unsigned(stationary.inputRead),unsigned(stationary.sameFields),unsigned(stationary.forwarded),
            unsigned(stationary.completed),stationary.floorBefore,stationary.floorAfter);
    fprintf(f,"\"first_nested\":{\"observed\":%s,\"qpc\":%llu,\"outer_phase\":\"%s\",\"outer_sequence\":%llu,\"outer_message\":%u,\"window_dispatch_available\":%s,\"window_message\":%u,\"window_time\":%lu,\"window_dispatch_depth\":%u",
        firstNested.observed?"true":"false",firstNested.qpc,PhaseName(firstNested.outer.phase),firstNested.outer.sequence,firstNested.outer.message,
        firstNested.windowDispatchAvailable?"true":"false",firstNested.windowMessage,firstNested.windowTime,firstNested.windowDispatchDepth);
    const auto& n=firstNested;
    fprintf(f,",\"window_hwnd\":%llu,\"window_wparam\":%llu,\"window_thread\":%lu,\"window_pid\":%lu,\"bound_window\":%llu,\"bound_canvas\":%llu,\"bound_capture\":%llu,\"session\":%llu,\"down_sequence\":%llu,\"next\":%llu,\"floor\":%llu,\"nested_returned\":%s,\"outer_returned\":%s,\"archive_requested\":%s,\"nested_native_kind_known\":false",
        UINT_PTR(n.window),uint64_t(n.windowButtons),n.windowThread,n.windowPid,UINT_PTR(n.boundWindow),UINT_PTR(n.boundCanvas),UINT_PTR(n.boundCapture),
        n.session,n.downSequence,n.next,n.floor,n.nestedReturned?"true":"false",n.outerReturned?"true":"false",n.archiveRequest?"true":"false");
    fprintf(f,",\"same_bound_self\":%s",n.sameBoundSelf?"true":"false");
    WriteWindow(f,"outer_entry",n.outerEntry);WriteWindow(f,"entry",n.entry);WriteWindow(f,"nested_exit",n.nestedExit);WriteWindow(f,"outer_exit",n.outerExit);
    const auto& s=status.lastStop;
    fprintf(f,"},\"pending_release_move\":{\"candidates\":%llu,\"forwarded\":%llu,\"returned\":%llu,\"session\":%llu,\"up_sequence\":%llu,\"floor_before\":%llu,\"floor_after\":%llu,\"same_fields\":%s,\"last_input_matches\":%s,\"system_mouse\":%s,\"live_released\":%s",
        pendingRelease.candidates,pendingRelease.forwarded,pendingRelease.returned,pendingRelease.session,pendingRelease.sequence,
        pendingRelease.floorBefore,pendingRelease.floorAfter,pendingRelease.sameFields?"true":"false",
        pendingRelease.lastInputMatches?"true":"false",pendingRelease.systemMouse?"true":"false",pendingRelease.liveReleased?"true":"false");
    const auto& p=pendingRelease;
    const char* timing=p.timing==BrushLabPendingRelease::Timing::SameTick?"same_tick":
        p.timing==BrushLabPendingRelease::Timing::LaterTick?"later_tick":"unrelated";
    fprintf(f,",\"timing\":\"%s\",\"message_tick\":%lu,\"source_up_tick\":%lu,\"owner_tick\":%lu,\"last_input_tick\":%lu,"
        "\"input_read\":%u,\"origin_read\":%u,\"system_origin\":%u,\"mouse_device\":%u,\"cursor_on_endpoint\":%u,\"button_released\":%u,"
        "\"awaiting_real_up\":%u,\"confirmed_after_later_move\":%u,\"abandoned_after_later_move\":%u",timing,
        p.messageTick,p.sourceUpTick,p.ownerTick,p.lastInputTick,unsigned(p.inputRead),unsigned(p.originRead),unsigned(p.systemOrigin),
        unsigned(p.mouseDevice),unsigned(p.cursorOnEndpoint),unsigned(p.buttonReleased),unsigned(p.awaitingUp),
        unsigned(p.confirmedAfterLaterMove),unsigned(p.abandonedAfterLaterMove));
    fprintf(f,",\"system_move_native_tick\":%lu,\"original_up_native_tick\":%lu,\"preserved_original_up_clocks\":%llu",p.originalMoveTick,p.originalUpTick,p.originalUpClocks);
    fprintf(f,"},\"last_stop\":{\"reason\":%u,\"source_session\":%llu,\"confirmed_through\":%llu,\"returned_inputs\":%llu,\"confirmed_ups\":%llu,\"source_known\":%s,\"source_phase\":%u,\"source_released\":%llu,\"retained_records\":%llu,\"source_overflow\":%llu,\"source_error\":%lu},",
        s.reason,s.sourceSession,s.confirmedThrough,s.returnedInputs,s.confirmedUps,s.sourceKnown?"true":"false",s.sourcePhase,s.sourceReleased,s.retainedRecords,s.sourceOverflow,s.sourceError);
    fprintf(f,"\"early_escape\":{\"observed\":%s,\"observation_qpc\":%llu,\"read_floor_at_observation\":%llu,\"source_next_index\":%llu,\"published_end\":%llu,\"session\":%llu,\"passed_originals\":%llu,\"returned_originals\":%llu,\"first_original_qpc\":%llu,\"last_original_qpc\":%llu,\"owner_boundary_qpc\":%llu,\"timeout\":%s,\"timeout_ms\":1000,\"exit_reason\":%u,\"synthetic_up\":false},",status.earlyEscapeObserved?"true":"false",status.earlyEscapeQpc,status.earlyEscapeFloor,status.earlyEscapeNext,status.earlyEscapePublished,status.earlyEscapeSession,status.passedAfterEscape,status.returnedAfterEscape,status.firstPassedQpc,status.lastPassedQpc,status.ownerBoundaryQpc,status.earlyEscapeTimedOut?"true":"false",status.earlyEscapeExitReason);
    fprintf(f,"\"native_only_attempted\":%llu,\"native_only_completed\":%llu,\"native_only_time_adjusted\":%llu,\"native_only_drops\":%llu,\"native_only_clock_policy\":\"last_accepted_native_down_time_without_source_clock_advance\",\"native_only_consume_sequence_associated\":false,\"native_only_records\":[",status.nativeOnlyAttempted,status.nativeOnlyCompleted,status.nativeOnlyTimeAdjusted,status.nativeOnlyDrops);
    for(size_t i=0;i<nativeOnlyCount;++i){const auto& r=nativeOnlyRecords[i];fprintf(f,"%s{\"ordinal\":%llu,\"session\":%llu,\"begin_qpc\":%llu,\"end_qpc\":%llu,\"source_next_index\":%llu,\"source_next_index_after\":%llu,\"read_floor_before\":%llu,\"read_floor_after\":%llu,\"published_end\":%llu,\"message_time\":%u,\"original_native_time\":%u,\"used_native_time\":%u,\"client\":[%d,%d],\"return\":%llu,\"completed\":%u,\"source_associated\":false,\"raw_time_only_changed\":true,\"original_raw_hex\":\"",i?",":"",r.ordinal,r.session,r.begin,r.end,r.next,r.nextAfter,r.floorBefore,r.floorAfter,r.published,r.messageTime,r.originalTime,r.usedTime,r.x,r.y,r.result,r.completed);for(auto b:r.originalRaw)fprintf(f,"%02x",unsigned(b));fprintf(f,"\",\"forwarded_raw_hex\":\"");for(auto b:r.forwardedRaw)fprintf(f,"%02x",unsigned(b));fprintf(f,"\"}");}
    fprintf(f,"],\"pending_stop\":%s,\"drain_completed\":%s,\"records_truncated\":%s,\"record_drops\":%llu,\"read_floor\":%llu,\"last_admission\":{\"session\":%llu,\"published\":%llu,\"overflow\":%llu,\"sealed\":%s,\"depth\":%u,\"profile_reject\":%u,\"msg_hwnd\":\"%llu\",\"msg\":%u,\"time\":%lu,\"wp\":%llu,\"lp\":%llu,\"extra\":%llu,\"raw_hex\":\"",status.pendingStop?"true":"false",status.drainCompleted?"true":"false",status.recordsTruncated?"true":"false",status.recordDrops,status.readFloor,diagnostic.session,diagnostic.published,diagnostic.overflow,diagnostic.sealed?"true":"false",diagnostic.dispatchDepth,diagnostic.profileReject,reinterpret_cast<uint64_t>(diagnostic.message.hwnd),diagnostic.message.message,diagnostic.message.time,uint64_t(diagnostic.message.wParam),uint64_t(diagnostic.message.lParam),diagnostic.extra);
    for(auto b:diagnostic.raw)fprintf(f,"%02x",unsigned(b));fprintf(f,"\"}}\n");const bool ok=!ferror(f);const bool closed=fclose(f)==0;
    evidenceSaved=ok&&closed;status.savePending=!evidenceSaved;status.saveFailed=!evidenceSaved;return evidenceSaved;
}
}
