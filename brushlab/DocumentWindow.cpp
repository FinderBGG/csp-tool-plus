#include "DocumentWindow.h"
#ifdef BRUSHLAB_DOCUMENT_ROUTE_EXPERIMENT
#include "DocumentPublication.h"
#include "EarlyMouseCapture.h"
#include "InputTrace.h"
#include "MouseBridge.h"
#include "NativeStrokeObserve.h"
#include "WindowScope.h"
#include "TabWindowExperiment.h"
#include <windowsx.h>
#include <commctrl.h>
#include <atomic>
#include <climits>
#include <cwchar>
#include <new>
#pragma comment(lib,"comctl32.lib")

namespace BrushLabDocumentWindow { namespace {
namespace P=BrushLabDocumentPublication;
namespace R=BrushLabDocumentRoute;
namespace G=BrushLabDocumentRouteGate;
struct Error {DWORD saved=GetLastError();~Error(){SetLastError(saved);}};
uint64_t Now() noexcept {LARGE_INTEGER q{};return QueryPerformanceCounter(&q)&&q.QuadPart>0?uint64_t(q.QuadPart):0;}
uint64_t Frequency() noexcept {LARGE_INTEGER q{};return QueryPerformanceFrequency(&q)&&q.QuadPart>0?uint64_t(q.QuadPart):0;}
uint64_t Id(HWND h) noexcept {return reinterpret_cast<uintptr_t>(h);}
HWND Window(uint64_t h) noexcept {return reinterpret_cast<HWND>(static_cast<uintptr_t>(h));}
G::StrokeKey Key(const BrushLabTabDelivery::StrokeKey& k) noexcept {return {k.session,k.context,k.canvas,k.downSequence,k.downQpc};}
struct Slot {
    R::Router route;
    R::Publication publication{}; // immutable from Prepare through process exit
    std::atomic<uint64_t> captureSession{0};
    std::atomic<uint64_t> captureBeginQpc{0};
    std::atomic<bool> requested{false};
    HWND panel{};
    Snapshot state{};G::StrokeKey source{};G::Ticket ticket{};
    uint64_t deadline{},jobAt{};
};
// Retired slots are recycled after Retire() proves all owner/LL obligations ended.
Slot slots[64];unsigned used=0;uint64_t nextSerial=0;
std::atomic<Slot*> current{nullptr};
P::Manager manager;
DWORD owner=0;HWND root=nullptr;uint64_t creation=0;
std::atomic<bool> rootEnded{false};bool initialized=false,inSelection=false,lifetimeBound=false;
struct RootDebt {bool unsettled{},ended{};uint64_t firstRiskQpc{};} rootDebt;
UINT selectionMessage=0;
constexpr wchar_t Marker[]=L"CSP.BrushLab.GeneralDocument.RootLifetime.95cdfbff";
constexpr wchar_t DebtMarker[]=L"CSP.BrushLab.GeneralDocument.UiDebt.95cdfbff";
constexpr UINT_PTR LifetimeSubclassId=0x42524431;
bool Owner() noexcept {return owner&&owner==GetCurrentThreadId();}
uint64_t Creation() noexcept {FILETIME c{},e{},k{},u{};return GetProcessTimes(GetCurrentProcess(),&c,&e,&k,&u)?
    (uint64_t(c.dwHighDateTime)<<32)|c.dwLowDateTime:0;}
void LatchRootEnded(HWND window,UINT message) noexcept {
    rootDebt.ended=true;
    rootEnded.store(true,std::memory_order_release);manager.StopOwner(P::Cause::RootEnded);
    const auto observed=Now();
    for(unsigned n=0;n<used;++n){auto& s=slots[n];s.route.OwnerWindowDestroyed(s.publication.host,Id(window),message,observed);
        s.route.Cancel(G::Reason::Scope);s.requested=false;s.state.rootEnded=true;s.state.finished=true;}
}
bool RootLive() noexcept {
    DWORD pid=0;
    if(!Owner()||!lifetimeBound||rootEnded.load(std::memory_order_acquire)||creation!=Creation())return false;
    if(!IsWindow(root)){LatchRootEnded(root,WM_NCDESTROY);return false;}
    return GetWindowThreadProcessId(root,&pid)==owner&&pid==GetCurrentProcessId()&&
        GetAncestor(root,GA_ROOT)==root&&GetPropW(root,Marker)==reinterpret_cast<HANDLE>(&manager)&&
        GetPropW(root,DebtMarker)==reinterpret_cast<HANDLE>(&rootDebt);
}
LRESULT CALLBACK LifetimeProc(HWND window,UINT message,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR context){
    const LRESULT result=DefSubclassProc(window,message,wp,lp);
    if(id==LifetimeSubclassId&&context==reinterpret_cast<DWORD_PTR>(&rootDebt)&&message==WM_NCDESTROY)
        RootBoundary(window,message);
    return result;
}
bool Boundary(P::Checkpoint checkpoint,P::OwnerBoundary& out) noexcept {
    if(!Owner())return false;
    BrushLabMouseBridge::ExecutionState bridge{};
    if(!BrushLabMouseBridge::ReadExecutionState(bridge)||
       (bridge.owner&&(bridge.owner!=owner||bridge.root!=root)))return false;
    const auto native=BrushLabNativeStroke::Status();
    if(native.owner&&native.owner!=owner)return false;
    out={checkpoint,bridge.consumeDepth,bridge.callbackDepth,bridge.nativeUpDepth,
         native.observersInFlight,native.inputsInFlight};return true;
}
bool Quiet(const P::OwnerBoundary& b) noexcept {return !b.mouseBridgeDepth&&!b.coreCallbackDepth&&!b.nativeUpDepth&&
    !b.nativeObserversInFlight&&!b.nativeInputsInFlight;}
uint32_t Modifiers() noexcept {uint32_t bits=0;const int keys[]={VK_SHIFT,VK_CONTROL,VK_MENU,VK_LWIN,VK_RWIN,VK_ESCAPE};
    for(unsigned n=0;n<_countof(keys);++n)if(GetAsyncKeyState(keys[n])&0x8000)bits|=1u<<n;return bits;}
uint32_t OtherButtons() noexcept {uint32_t bits=0;const int keys[]={VK_RBUTTON,VK_MBUTTON,VK_XBUTTON1,VK_XBUTTON2};
    for(unsigned n=0;n<_countof(keys);++n)if(GetAsyncKeyState(keys[n])&0x8000)bits|=1u<<n;return bits;}
bool AnyButton() noexcept {return OtherButtons()||(GetAsyncKeyState(VK_LBUTTON)&0x8000);}
// Collector query: O(1) Win32 facts and immutable values only. In particular no
// EnumChildWindows, native Reader, owner status, allocation, lock or message.
bool CollectorFacts(const R::Publication& publication,const G::Packet& packet,R::Observation& out) noexcept {
    if(rootEnded.load(std::memory_order_acquire)||!publication.inventoryCount||publication.activeIndex>=publication.inventoryCount)return false;
    DWORD pid=0;const auto hwnd=Window(publication.host.root);
    if(GetWindowThreadProcessId(hwnd,&pid)!=owner||pid!=publication.host.pid||
       GetPropW(hwnd,Marker)!=reinterpret_cast<HANDLE>(&manager))return false;
    const auto source=publication.documents[publication.activeIndex].canvasWindow;
    if(!IsWindowVisible(Window(source)))return false;
    out={&publication,Now(),source,Id(GetForegroundWindow()),Id(WindowFromPoint({packet.x,packet.y})),Modifiers(),OtherButtons()};
    return out.windowObservedQpc!=0;
}
bool Packet(void* context,const G::Packet& packet,const G::OutsideStroke& stroke,bool stored) noexcept {
    Error error;auto& s=*static_cast<Slot*>(context);
    auto lease=manager.BorrowPublished();const auto* publication=lease.Get();
    R::Observation observed{};const R::Observation* facts=nullptr;
    // No inventory/geometry lookup on MOVE, including after cancel or full pair.
    if(publication&&publication->generation==s.publication.generation&&
       (packet.message==WM_LBUTTONDOWN||(packet.message==WM_LBUTTONUP&&s.route.NeedsSourceUp()))&&
       CollectorFacts(*publication,packet,observed))facts=&observed;
    const auto decision=s.route.OnPacket(packet,facts,stroke,stored);
    return stored&&decision.deferOutsideHint&&lease.Current();
}
bool CopyMessage(const MSG* input,MSG& out) noexcept {
    __try{if(!input)return false;out=*input;return true;}__except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool Match(const MSG& m,const G::Packet& p) noexcept {
    POINT at{GET_X_LPARAM(m.lParam),GET_Y_LPARAM(m.lParam)};
    return m.hwnd==root&&m.message==p.message&&m.time==p.sourceTime&&m.pt.x==p.x&&m.pt.y==p.y&&
        uint64_t(GetMessageExtraInfo())==p.extraInfo&&m.wParam==(p.message==WM_LBUTTONDOWN?MK_LBUTTON:0)&&
        ClientToScreen(m.hwnd,&at)&&at.x==p.x&&at.y==p.y;
}
bool PotentialTargetDown(const Slot& s,const MSG& m) noexcept {
    // Only a conservative admission stop, not permission to hold or deliver.
    // An owner DOWN can precede LL candidate publication. Include close areas:
    // those can change the source's lifetime too, but are never a route target.
    if(m.message!=WM_LBUTTONDOWN||s.state.finished||s.publication.inventoryCount>R::MaxDocuments)return false;
    for(uint32_t n=0;n<s.publication.inventoryCount;++n){
        if(n==s.publication.activeIndex)continue;
        const auto& d=s.publication.documents[n];
        if(d.tabState==R::Geometry::Available&&G::detail::Contains(d.tab,m.pt.x,m.pt.y))return true;
    }
    return false;
}
void Refresh(Slot& s) noexcept {
    R::Selection selection{};G::UpReceipt up{};
    if(s.route.ReadSelection(selection)){s.state.targetIndex=selection.targetIndex;s.state.clickDown=selection.down.packet.sequence;
        s.state.sourceUp=selection.down.sourceUpSequence;s.state.reason=uint32_t(s.route.TargetReason(selection.targetIndex));}
    if(s.route.ReadUp(up))s.state.clickUp=up.packet.sequence;
    if(s.route.Cancelled()!=G::Reason::None)s.state.reason=uint32_t(s.route.Cancelled());
    s.state.requested=s.requested.load(std::memory_order_acquire);
    G::OwnerDebtStatus debt{};if(s.route.SelectedOwnerDebt(debt)){
        s.state.ownerDebt=uint32_t(debt.debt);s.state.ownerEnd=uint32_t(debt.ended);
        if(!rootDebt.ended&&debt.downChosen&&!debt.upChosen&&!debt.rawUpExact&&debt.debt==G::OwnerDebt::Abandoned){
            if(!rootDebt.unsettled){rootDebt.unsettled=true;rootDebt.firstRiskQpc=Now();}}
    }
    s.state.rootUiUnsettled=rootDebt.unsettled&&!rootDebt.ended;s.state.rootRiskQpc=rootDebt.firstRiskQpc;
}
void Revoke(Slot& s,G::Reason why) noexcept {
    s.requested.store(false,std::memory_order_release);s.route.Cancel(why);
    if(Owner())s.state.publicationCode=uint32_t(manager.RevokeOwner(s.state.generation,P::Cause::Explicit));
}
bool ArmForSession(Slot& s) noexcept {
    if(!RootLive()||!s.requested.load(std::memory_order_acquire)||s.route.Cancelled()!=G::Reason::None)return false;
    if(s.state.armed)return true;
    const auto trace=BrushLabInputTrace::Status();const auto collector=BrushLabInputTrace::CollectorThreadId();
    const auto began=s.captureBeginQpc.load(std::memory_order_acquire);
    if(trace.phase!=BrushLabInputTrace::Phase::Recording||trace.session!=s.captureSession.load(std::memory_order_acquire)||
       !trace.continuous||!collector||!began)return false;
    // Eligibility begins when this exact capture was configured, before its
    // hook starts. Owner-side materialization may follow the first native DOWN;
    // using that later time would incorrectly reject the already recorded DOWN.
    // This only publishes immutable values: no native acquire/validate/retire.
    R::Plan plan{};plan.publication=s.publication;plan.ownerThread=owner;plan.collectorThread=collector;
    plan.allowIncompleteRawPair=true;plan.firstSerial=s.state.serial*R::MaxDocuments;plan.armedQpc=began;
    const auto frequency=Frequency();const auto now=Now();
    if(!frequency||frequency>UINT64_MAX/60||began>UINT64_MAX-frequency*60||!now||now<began)return false;
    plan.deadlineQpc=began+frequency*60;plan.maxObservationAgeTicks=frequency/20;
    if(now>plan.deadlineQpc){Revoke(s,G::Reason::Timeout);return false;}
    s.deadline=plan.deadlineQpc;s.state.armed=s.route.Arm(plan);
    return s.state.armed;
}
bool OwnerFacts(Slot& s,const G::Packet& packet,P::Checkpoint checkpoint,R::Observation& out) noexcept {
    P::OwnerBoundary boundary{};if(!RootLive()||!Boundary(checkpoint,boundary))return false;
    uint32_t target=R::NoTarget;
    const auto hit=manager.ValidateAndHitOwner(s.state.generation,packet.x,packet.y,target,boundary);
    s.state.publicationCode=uint32_t(hit);
    R::Selection selection{};
    if(hit!=P::Code::Ok||!s.route.ReadSelection(selection)||target!=selection.targetIndex){Revoke(s,G::Reason::LiveMismatch);return false;}
    const auto* publication=manager.ReadOwnerPublication(s.state.generation);
    if(!publication||!CollectorFacts(*publication,packet,out)){Revoke(s,G::Reason::LiveMismatch);return false;}
    return true;
}
bool SourceEnded(const Slot& s) noexcept {
    const auto session=s.captureSession.load(std::memory_order_acquire);
    return !session||s.state.collectorEndObserved||BrushLabInputTrace::RetainedSavedWorkerReturned(session,s.panel);
}
void RetireMissingUp(Slot& s) noexcept {
    if(!Owner()||inSelection||s.state.retired||s.state.abandonedPair||s.route.Cancelled()==G::Reason::None)return;
    R::Selection selected{};G::UpReceipt up{};
    const bool hasUp=s.route.ReadUp(up);
    if(!s.route.ReadSelection(selected)||(hasUp&&up.journalStored&&up.pairedWithCandidateDown)||!s.state.bound)return;
    BrushLabInputTrace::CaptureEnd ended{};P::OwnerBoundary boundary{};
    BrushLabMouseBridge::ExecutionState execution{};
    if(!BrushLabInputTrace::ReadCaptureEnd(s.source.session,creation,root,ended)||
       ended.session!=s.source.session||ended.creation!=creation||ended.root!=Id(root)||ended.owner!=owner||
       !ended.threadJoined||!ended.unhookSucceeded||!ended.borrowersDrained||
       !Boundary(P::Checkpoint::OwnerIdle,boundary)||!Quiet(boundary)||
       !BrushLabMouseBridge::ReadExecutionState(execution)||execution.owner!=owner||execution.root!=root)return;
    s.state.collectorEndObserved=true;
    G::RetirementEvidence evidence{};evidence.armSerial=selected.down.armSerial;
    evidence.host=s.publication.host;evidence.source=s.source;evidence.collectorThread=ended.collector;
    evidence.collectorStoppedQpc=ended.observedQpc;evidence.observedQpc=Now();
    evidence.collectorStopped=true;evidence.borrowersDrained=true;
    evidence.admissionDisabled=!execution.admissionEnabled;evidence.inFlightNativeCalls=0;
    evidence.rootEpoch=s.publication.rootEpoch;evidence.inventoryGeneration=s.publication.generation;
    evidence.inventoryCount=s.publication.inventoryCount;
    bool abandoned=false;
    if(s.route.OwnerAwaitingUp())abandoned=!hasUp&&s.route.RetireCancelledMissingRawUp(evidence);
    else if(s.state.passedDown||s.state.ownerHeldDown){
        // The exact original DOWN already passed or was abandoned. This is
        // retirement of retained plugin state, never proof of a native UP.
        // Only stop+drain, zero actual native scopes and disabled admission may
        // use this branch; the root risk remains until its actual destruction.
        abandoned=evidence.admissionDisabled&&G::detail::Same(s.source,selected.down.source)&&
            ended.observedQpc>=selected.down.packet.observedQpc;
    }
    if(!abandoned)return;
    s.state.abandonedPair=true;s.state.finished=true;s.requested=false;
    if(!rootDebt.ended&&!rootDebt.unsettled){rootDebt.unsettled=true;rootDebt.firstRiskQpc=evidence.observedQpc;}
    if(BrushLabMouseBridge::Enabled())BrushLabMouseBridge::SetEnabled(false,nullptr,nullptr);
    Refresh(s);
}
bool Retire(Slot& s) noexcept {
    P::OwnerBoundary boundary{};
    if(s.state.retired)return true;
    RetireMissingUp(s);
    if(!Owner()||inSelection||!Boundary(P::Checkpoint::OwnerIdle,boundary)||!Quiet(boundary)||
       ((!s.state.abandonedPair&&!s.state.rootEnded)&&(s.route.NeedsSourceUp()||s.route.OwnerAwaitingUp()))||
       (s.state.jobQueued&&!s.state.finished)||!SourceEnded(s))return false;
    // A raw complete click is not proof its original native messages returned.
    // Retain the domain until both originals were observed, whether held or passed.
    R::Selection selection{};
    if(!s.state.abandonedPair&&!s.state.rootEnded&&s.route.ReadSelection(selection)&&
       (!(s.state.ownerHeldDown||s.state.passedDown)||!(s.state.ownerHeldUp||s.state.passedUp)))return false;
    Revoke(s,G::Reason::Explicit);
    const auto code=manager.RetireOwner(s.state.generation,boundary);s.state.publicationCode=uint32_t(code);
    if(code==P::Code::Ok||code==P::Code::Retired){s.state.retired=true;return true;}return false;
}
void ConfirmTarget(Slot& s) noexcept {
    P::OwnerBoundary boundary{};
    if(inSelection||s.state.targetObserved||!s.state.outerReturn||!RootLive()||
       !Boundary(P::Checkpoint::AfterOuterReturn,boundary)||!Quiet(boundary))return;
    R::Selection selection{};if(!s.route.ReadSelection(selection))return;
    // One fresh complete inventory, while the old snapshot still owns target.
    // It is observation only: never put an old ticket into this new generation.
    if(!s.state.confirmationGeneration){
        s.route.Cancel(G::Reason::HostDelivered);s.requested=false;
        P::Generation newer=0;const auto code=manager.CaptureAndPublish(boundary,newer);
        s.state.publicationCode=uint32_t(code);s.state.confirmationGeneration=newer;
        if(code!=P::Code::Ok){s.state.finished=true;return;}
    }
    P::TargetObservation observation{};
    const auto code=manager.CompareTargetOwner(s.state.generation,selection.targetIndex,
        s.state.confirmationGeneration,observation,boundary);
    s.state.publicationCode=uint32_t(code);s.state.targetObserved=code==P::Code::Ok&&observation.identityMatched&&observation.active;
    s.state.finished=true;
    manager.RevokeOwner(s.state.confirmationGeneration,P::Cause::Explicit);
    manager.RetireOwner(s.state.confirmationGeneration,boundary);
}
// Once DOWN starts, cancellation cannot erase the already recorded UP duty.
// No RAII object in this SEH routine; all original packet receipts are POD.
void Execute(Slot& s) noexcept {
    if(!Owner()||inSelection||!s.state.jobQueued||s.state.jobStarted||s.state.finished)return;
    s.state.jobStarted=true;
    R::Selection selection{};G::UpReceipt up{};R::Observation observation{};
    P::OwnerBoundary boundary{};
    if(!RootLive()||!Boundary(P::Checkpoint::AfterOuterReturn,boundary)||!Quiet(boundary)||
       !s.route.ReadSelection(selection)||!s.route.ReadUp(up)){
        Revoke(s,G::Reason::LiveMismatch);s.state.finished=true;return;
    }
    uint32_t downTarget=R::NoTarget,upTarget=R::NoTarget;
    const auto hit=manager.ValidateAndHitPairOwner(s.state.generation,
        selection.down.packet.x,selection.down.packet.y,up.packet.x,up.packet.y,downTarget,upTarget,boundary);
    s.state.publicationCode=uint32_t(hit);
    const auto* publication=hit==P::Code::Ok?manager.ReadOwnerPublication(s.state.generation):nullptr;
    if(hit!=P::Code::Ok||downTarget!=selection.targetIndex||upTarget!=selection.targetIndex||
       !publication||!CollectorFacts(*publication,selection.down.packet,observation)||
       !s.route.ClaimStillLive(s.ticket,observation)||AnyButton()){
        Revoke(s,G::Reason::LiveMismatch);s.state.finished=true;return;
    }
    POINT down{selection.down.packet.x,selection.down.packet.y},released{up.packet.x,up.packet.y};
    if(!ScreenToClient(root,&down)||!ScreenToClient(root,&released)||down.x<SHRT_MIN||down.x>SHRT_MAX||
       down.y<SHRT_MIN||down.y>SHRT_MAX||released.x<SHRT_MIN||released.x>SHRT_MAX||released.y<SHRT_MIN||released.y>SHRT_MAX){
        Revoke(s,G::Reason::LiveMismatch);s.state.finished=true;return;
    }
    inSelection=true;s.state.downEntered=true;
    __try{SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(down.x,down.y));s.state.downReturned=true;}
    __except(EXCEPTION_EXECUTE_HANDLER){s.state.downException=GetExceptionCode();}
    if(RootLive()){
        s.state.upEntered=true;
        __try{SendMessageW(root,WM_LBUTTONUP,0,MAKELPARAM(released.x,released.y));s.state.upReturned=true;}
        __except(EXCEPTION_EXECUTE_HANDLER){s.state.upException=GetExceptionCode();}
    }
    inSelection=false;
    if(!s.state.downReturned||!s.state.upReturned){Revoke(s,G::Reason::HostDelivered);s.state.finished=true;return;}
    ConfirmTarget(s);
}
}

bool Prepare(const BrushLabNativeDocuments::HostImage& image,HWND panel) noexcept {
    Error error;const HWND actualRoot=BrushLabInput::RootOwner(panel);DWORD process=0;
    const auto thread=GetCurrentThreadId();
    if(!panel||!actualRoot||actualRoot==panel||GetWindowThreadProcessId(actualRoot,&process)!=thread||
       process!=GetCurrentProcessId()||GetWindowThreadProcessId(panel,&process)!=thread||process!=GetCurrentProcessId()||
       AnyButton()||Modifiers()||GetCapture()||inSelection||
       !BrushLabTabWindow::CanStartDocumentRoute(actualRoot))return false;
    if(initialized&&(root!=actualRoot||rootEnded.load()||rootDebt.unsettled||
       (lifetimeBound&&!CanEnableBrush(actualRoot))))return false;
    const auto input=BrushLabInputTrace::Status();const auto bridge=BrushLabMouseBridge::GetStatus();
    BrushLabInputTrace::SavedPanelAdmission admission{};
    if(bridge.enabled||bridge.bound||bridge.pendingStop||bridge.savePending||
       (input.phase!=BrushLabInputTrace::Phase::Idle&&input.phase!=BrushLabInputTrace::Phase::Saved)||
       (input.session&&!BrushLabInputTrace::ReadSavedPanelAdmission(input.session,panel,admission)))return false;
    if(!initialized){
        if(owner||GetPropW(actualRoot,Marker)||GetPropW(actualRoot,DebtMarker))return false;
        selectionMessage=RegisterWindowMessageW(L"CSP.BrushLab.GeneralDocument.OwnerTask.95cdfbff");
        if(!selectionMessage)return false;
        owner=thread;root=actualRoot;creation=Creation();
        if(!creation||!SetPropW(root,Marker,reinterpret_cast<HANDLE>(&manager))||
           !SetPropW(root,DebtMarker,reinterpret_cast<HANDLE>(&rootDebt))||manager.Initialize(image,root,1)!=P::Code::Ok){
            if(GetPropW(root,Marker)==reinterpret_cast<HANDLE>(&manager))RemovePropW(root,Marker);
            if(GetPropW(root,DebtMarker)==reinterpret_cast<HANDLE>(&rootDebt))RemovePropW(root,DebtMarker);
            owner=0;root=nullptr;creation=0;return false;
        }
        initialized=true;
    }
    if(!lifetimeBound){
        if(root!=actualRoot||rootEnded.load())return false;
        lifetimeBound=SetWindowSubclass(root,LifetimeProc,LifetimeSubclassId,reinterpret_cast<DWORD_PTR>(&rootDebt))!=FALSE;
        if(!lifetimeBound)return false;
    }
    if(!RootLive()||root!=actualRoot)return false;
    for(unsigned n=0;n<used;++n)if(!Retire(slots[n]))return false;
    unsigned slotIndex=static_cast<unsigned>(_countof(slots));bool recycled=false;
    if(used<_countof(slots)){
        slotIndex=used;
    }else{
        const auto* activeSlot=current.load(std::memory_order_acquire);
        uint64_t oldestSerial=UINT64_MAX;
        for(unsigned n=0;n<used;++n){
            if(&slots[n]!=activeSlot&&slots[n].state.retired&&slots[n].state.serial<oldestSerial){
                oldestSerial=slots[n].state.serial;slotIndex=n;recycled=true;
            }
        }
        if(slotIndex==_countof(slots))return false;
    }
    P::OwnerBoundary boundary{};if(!Boundary(P::Checkpoint::OwnerIdle,boundary)||!Quiet(boundary))return false;
    P::Generation generation=0;if(manager.CaptureAndPublish(boundary,generation)!=P::Code::Ok)return false;
    const auto* publication=manager.ReadOwnerPublication(generation);
    if(!publication){manager.RevokeOwner(generation);manager.RetireOwner(generation,boundary);return false;}
    const uint64_t serial=(nextSerial<used?uint64_t(used):nextSerial)+1;
    if(recycled){slots[slotIndex].~Slot();new (&slots[slotIndex]) Slot();}
    else ++used;
    nextSerial=serial;
    auto& s=slots[slotIndex];s.publication=*publication;s.panel=panel;s.state.serial=serial;
    s.state.generation=generation;s.state.inventoryCount=publication->inventoryCount;s.state.sourceIndex=publication->activeIndex;
    s.state.registered=true;s.requested.store(true,std::memory_order_release);
    current.store(&s,std::memory_order_release);return true;
}
bool Requested() noexcept {auto* s=current.load(std::memory_order_acquire);return s&&s->requested.load(std::memory_order_acquire);}
bool ReadCaptureBinding(HWND panel,CaptureBinding& out) noexcept {
    Error error;out={};const auto thread=GetCurrentThreadId();DWORD process=0;
    if(!panel)return false;
    if(initialized){
        if(!Owner()||!RootLive()||inSelection)return false;
        if(auto* s=current.load(std::memory_order_acquire)){
            // This is the retained slot's panel identity, not permission to
            // use that HWND. A synchronous Close during Prepare may destroy
            // the panel before its newly published, unused slot is cancelled.
            if(s->panel!=panel||!s->state.serial||!s->state.generation)return false;
            out={s->state.serial,s->state.generation,s->captureSession.load(std::memory_order_acquire),
                 panel,root,owner,s->requested.load(std::memory_order_acquire)};
            return true;
        }
        if(used)return false;
    }
    const auto actualRoot=BrushLabInput::RootOwner(panel);
    if(!actualRoot||actualRoot==panel||!IsWindow(panel)||!IsWindow(actualRoot)||
       GetWindowThreadProcessId(panel,&process)!=thread||process!=GetCurrentProcessId()||
       GetWindowThreadProcessId(actualRoot,&process)!=thread||process!=GetCurrentProcessId())return false;
    if(!initialized){
        if(owner||current.load(std::memory_order_acquire))return false;
        out.panel=panel;out.root=actualRoot;out.owner=thread;return true;
    }
    if(actualRoot!=root)return false;
    out.panel=panel;out.root=root;out.owner=owner;return true;
}
bool ReadOwnerCaptureBinding(HWND actualRoot,CaptureBinding& out) noexcept {
    Error error;out={};DWORD process=0;const auto thread=GetCurrentThreadId();
    if(!actualRoot||!IsWindow(actualRoot)||BrushLabInput::RootOwner(actualRoot)!=actualRoot||
       GetWindowThreadProcessId(actualRoot,&process)!=thread||process!=GetCurrentProcessId())return false;
    if(initialized){
        if(!Owner()||actualRoot!=root||!RootLive()||inSelection)return false;
        if(auto* s=current.load(std::memory_order_acquire)){
            if(!s->panel||!s->state.serial||!s->state.generation)return false;
            out={s->state.serial,s->state.generation,s->captureSession.load(std::memory_order_acquire),
                 s->panel,root,owner,s->requested.load(std::memory_order_acquire)};
            return true;
        }
        if(used)return false;
    }else if(owner||current.load(std::memory_order_acquire))return false;
    out.root=actualRoot;out.owner=thread;return true;
}
bool CanEnableBrush(HWND window) noexcept {
    Error error;if(!window)return false;
    if(!initialized)return !owner;
    if(!Owner()||window!=root||creation!=Creation())return false;
    // Keep the risk independent of mutable registration properties. Replacing
    // a marker or current slot cannot allow a missing old UP into a new stroke.
    if(rootDebt.unsettled&&!rootDebt.ended)return false;
    if(!lifetimeBound){
        // A failed subclass install has not published any document/route. Permit
        // a later Prepare retry without weakening a previously active lifetime.
        DWORD process=0;
        return !used&&!rootEnded.load()&&GetWindowThreadProcessId(root,&process)==owner&&process==GetCurrentProcessId()&&
            GetAncestor(root,GA_ROOT)==root&&GetPropW(root,Marker)==reinterpret_cast<HANDLE>(&manager)&&
            GetPropW(root,DebtMarker)==reinterpret_cast<HANDLE>(&rootDebt);
    }
    if(!RootLive())return false;
    for(unsigned n=0;n<used;++n){auto& s=slots[n];Refresh(s);
        if(rootDebt.unsettled&&!rootDebt.ended)return false;
        if(s.state.retired)continue;
        if(s.route.OwnerAwaitingUp()||(s.state.jobQueued&&!s.state.finished))return false;
        R::Selection selected{};
        if(s.route.ReadSelection(selected)&&
           ((!s.state.ownerHeldDown&&!s.state.passedDown)||(!s.state.ownerHeldUp&&!s.state.passedUp)))return false;
        if(s.route.NeedsSourceUp()&&(s.state.ownerHeldDown||s.state.passedDown))return false;
    }
    return true;
}
void ConfigureCapture(BrushLabInput::MouseConfig& config) noexcept {
    auto* s=current.load(std::memory_order_acquire);
    if(!s||!s->requested.load(std::memory_order_acquire)||!config.continuous||
       Id(config.root)!=s->publication.host.root||config.process!=s->publication.host.pid||
       config.tabDelivery||config.documentRoutePacket)return;
    const auto began=Now();if(!began||began<s->publication.capturedQpc)return;
    uint64_t zero=0;if(!s->captureSession.compare_exchange_strong(zero,config.session))return;
    s->captureBeginQpc.store(began,std::memory_order_release);
    config.documentRoutePacket=Packet;config.documentRouteContext=s;
}
void BindSource(const BrushLabTabDelivery::StrokeKey& key) noexcept {
    auto* s=current.load(std::memory_order_acquire);if(!s||!Owner()||s->captureSession.load()!=key.session)return;
    if(!ArmForSession(*s)){Revoke(*s,G::Reason::OwnerMismatch);return;}
    if(s->route.BindSource(Key(key))){s->source=Key(key);s->state.bound=true;s->state.session=key.session;s->state.sourceDown=key.downSequence;}
    else Revoke(*s,G::Reason::SourceMismatch);
}
void OwnerRelease(const BrushLabTabDelivery::StrokeKey& key,uint64_t up,uint64_t returned,uint64_t ack) noexcept {
    if(!Owner())return;for(unsigned n=0;n<used;++n){auto& s=slots[n];
        if(s.captureSession.load()==key.session&&s.route.OwnerRelease(Key(key),up,returned,ack)){s.state.sourceUp=up;s.state.nativeReturn=returned;}}
}
void OuterReturn(uint64_t session,uint64_t up,uint64_t returned) noexcept {
    if(!Owner())return;for(unsigned n=0;n<used;++n){auto& s=slots[n];
        if(s.state.bound&&s.source.session==session&&s.route.OuterReturn(s.source,up,returned))s.state.outerReturn=returned;}
}
void Cancel(BrushLabTabDelivery::Reason why) noexcept {
    auto* s=current.load(std::memory_order_acquire);if(s)Revoke(*s,static_cast<G::Reason>(why));
}
void RootBoundary(HWND window,UINT message) noexcept {
    // Called by the installed root subclass, independent of an input session.
    // Verify the root window is actually gone before latching terminal state.
    if(!Owner()||window!=root||message!=WM_NCDESTROY||creation!=Creation()||IsWindow(window))return;
    LatchRootEnded(window,message);
}
bool FilterDispatch(const MSG* input) noexcept {
    Error error;MSG m{};auto* active=current.load(std::memory_order_acquire);
    if(!active||!Owner()||!CopyMessage(input,m))return false;
    if(selectionMessage&&m.message==selectionMessage){
        if(m.hwnd==root&&m.wParam&&!m.lParam){
            for(unsigned n=0;n<used;++n)if(slots[n].state.serial==m.wParam){Execute(slots[n]);return true;}
        }
        return false;
    }
    if(!RootLive()||inSelection||m.hwnd!=root||(m.message!=WM_LBUTTONDOWN&&m.message!=WM_LBUTTONUP))return false;
    bool stop=false;
    for(unsigned n=0;n<used;++n){auto& s=slots[n];if(s.state.retired||!s.state.armed)continue;
        R::Selection selection{};G::UpReceipt up{};const bool known=s.route.ReadSelection(selection);
        const bool knownUp=s.route.ReadUp(up);
        if(m.message==WM_LBUTTONDOWN&&known&&Match(m,selection.down.packet)){
            R::Observation observation{};
            if(OwnerFacts(s,selection.down.packet,P::Checkpoint::BeforeOwnerDispatch,observation)&&
               s.route.OwnerHoldDown(selection.down.packet.sequence,selection.down.packet.observedQpc,observation)){
                ++s.state.ownerHeldDown;return true;
            }
            ++s.state.passedDown;s.route.OwnerPassPair();stop|=!s.state.outerReturn;
        }else if(m.message==WM_LBUTTONUP&&knownUp&&Match(m,up.packet)){
            if(s.route.OwnerHoldUp(up.packet.sequence,up.packet.observedQpc)){++s.state.ownerHeldUp;return true;}
            ++s.state.passedUp;s.route.OwnerPassPair();stop|=!s.state.outerReturn;
        }else if(known||s.route.OwnerAwaitingUp()||PotentialTargetDown(s,m)){
            const bool sourceUp=m.message==WM_LBUTTONUP&&known&&s.state.bound&&
                G::detail::Same(s.source,selection.down.source)&&
                BrushLabInputTrace::RecordedMouseMatches(s.source.session,selection.down.sourceUpSequence,m);
            if(sourceUp)continue;
            if(m.message==WM_LBUTTONDOWN)++s.state.unknownDown;else ++s.state.unknownUp;
            s.route.OwnerPassPair();Revoke(s,G::Reason::HostDelivered);stop|=!s.state.outerReturn;s.state.finished=true;
        }
        Refresh(s);
    }
    if(stop)BrushLabMouseBridge::SetEnabled(false,nullptr,nullptr);
    return false;
}
void Poll() noexcept {
    Error error;auto* s=current.load(std::memory_order_acquire);if(!s||!Owner()||inSelection)return;Refresh(*s);
    for(unsigned n=0;n<used;++n)RetireMissingUp(slots[n]);
    P::OwnerBoundary boundary{};
    if(Boundary(P::Checkpoint::OwnerIdle,boundary)&&Quiet(boundary))manager.PollRetirementOwner(boundary);
    if(!RootLive()){Revoke(*s,G::Reason::Scope);return;}
    if(!s->state.armed&&s->requested.load(std::memory_order_acquire)){
        ArmForSession(*s);return;
    }
    if(s->state.finished){Retire(*s);return;}
    if(!s->state.armed){
        if(s->route.Cancelled()!=G::Reason::None){s->state.finished=true;Retire(*s);}
        return;
    }
    R::Selection selection{};G::UpReceipt up{};
    if(!s->route.ReadSelection(selection)){
        // A cancelled registration without a click pair has no UI delivery
        // obligation. Retire it once its exact retained worker really returned,
        // including after a newer trace has replaced InputTrace::latest.
        if(s->route.Cancelled()!=G::Reason::None){s->state.finished=true;Retire(*s);}
        return;
    }
    if(!s->route.ReadUp(up))return;
    // Original UI can naturally execute after source return. Observe it through
    // a new held generation; never interpret failed old active watches as live.
    if(s->state.passedDown&&s->state.passedUp&&s->state.outerReturn){ConfirmTarget(*s);return;}
    if(s->state.claimed){if(s->state.downReturned&&s->state.upReturned)ConfirmTarget(*s);
        else if(!s->state.jobStarted&&Now()>s->jobAt+Frequency()*3){Revoke(*s,G::Reason::Timeout);s->state.finished=true;}return;}
    if(!s->requested.load(std::memory_order_acquire)||s->route.Cancelled()!=G::Reason::None)return;
    if(Now()>s->deadline){Revoke(*s,G::Reason::Timeout);return;}
    if(!s->state.outerReturn||AnyButton()||!Boundary(P::Checkpoint::AfterOuterReturn,boundary)||!Quiet(boundary))return;
    R::Observation observation{};if(!OwnerFacts(*s,selection.down.packet,P::Checkpoint::AfterOuterReturn,observation))return;
    G::Ticket ticket{};const auto claim=s->route.Claim(observation,ticket);if(claim==G::ClaimResult::None)return;
    s->state.claimed=true;s->ticket=ticket;s->jobAt=Now();
    if(claim==G::ClaimResult::AlreadyActive){ConfirmTarget(*s);return;}
    s->state.jobQueued=PostMessageW(root,selectionMessage,WPARAM(s->state.serial),0)!=FALSE;
    if(!s->state.jobQueued){s->state.postError=GetLastError();Revoke(*s,G::Reason::HostDelivered);s->state.finished=true;}
}
Snapshot Status() noexcept {auto* s=current.load(std::memory_order_acquire);if(!s||!Owner())return {};Refresh(*s);return s->state;}
void StatusText(wchar_t* out,size_t size) noexcept {
    if(!out||!size)return;const auto s=Status();
    const wchar_t* label=s.rootUiUnsettled?L"旧点击缺少可确认松开；本次启动内禁止新补交":
        !s.registered?L"未启用":s.targetObserved?L"已确认目标画布":s.retired?L"登记已结束":
        s.finished?L"已停止，选择未确认":!s.requested?L"已取消":s.claimed?L"等待一次选择完成":
        s.bound?L"已绑定原笔":s.armed?L"等待绘画":L"等待持续鼠标准备";
    _snwprintf_s(out,size,_TRUNCATE,L"文档切换保护：%s\r\n登记 %u 个文档；原笔 %llu → %llu；点击 %llu → %llu\r\n原生/窗口已返回 %u/%u；任务 %u/%u；状态 %u",label,s.inventoryCount,
        s.sourceDown,s.sourceUp,s.clickDown,s.clickUp,unsigned(s.nativeReturn!=0),unsigned(s.outerReturn!=0),
        unsigned(s.jobQueued),unsigned(s.targetObserved),s.reason);
}
}
#endif
