#include "TabWindowExperiment.h"
#ifdef BRUSHLAB_TAB_DELIVERY_EXPERIMENT
#include "EarlyMouseCapture.h"
#include "InputTrace.h"
#include "MouseBridge.h"
#include "DocumentWindow.h"
#include <windowsx.h>
#include <atomic>
#include <cwchar>
#include <climits>
#include <new>

namespace BrushLabTabWindow { namespace {
using namespace BrushLabTabDelivery;
constexpr wchar_t RootClass[]=L"742DEA58-ED6B-4402-BC11-20DFC6D08040";
constexpr wchar_t CanvasClass[]=L"742DEA58-ED6B-4402-BC11-20DFC6D08040-7BB2F0E3-9D9B-44A7-A305-4E6692276155";
struct ErrorScope{DWORD saved=GetLastError();~ErrorScope(){SetLastError(saved);}};
uint64_t Now() noexcept{LARGE_INTEGER q{};QueryPerformanceCounter(&q);return q.QuadPart;}
uint64_t Frequency() noexcept{LARGE_INTEGER q{};QueryPerformanceFrequency(&q);return q.QuadPart;}
HWND Window(uint64_t h) noexcept{return reinterpret_cast<HWND>(static_cast<uintptr_t>(h));}
uint64_t Id(HWND h) noexcept{return reinterpret_cast<uintptr_t>(h);}
Rect Box(const RECT& r) noexcept{return {r.left,r.top,r.right,r.bottom};}
bool Same(const RECT& a,const RECT& b) noexcept{return EqualRect(&a,&b)!=FALSE;}
bool Inside(const RECT& a,const RECT& b) noexcept{return a.left<=b.left&&a.top<=b.top&&a.right>=b.right&&a.bottom>=b.bottom&&b.left<b.right&&b.top<b.bottom;}
struct Slot {
    Gate gate;
    Enrollment enrollment{}; // immutable before publication
    std::atomic<uint64_t> captureSession{0};
    StrokeKey source{}; // owner only
    Snapshot state{};   // owner only
    uint64_t deadline{},postQpc{};
    LPARAM postedPosition{};
    Ticket ticket{};
    MSG unknownDown{},unknownUp{};
};
// Retired finished/cancelled slots with no pending UI obligation are recycled.
Slot slots[64];unsigned used=0;uint64_t nextSerial=0;
std::atomic<Slot*> current{nullptr};
UINT selectionMessage=0;
constexpr wchar_t RootMarker[]=L"CSP.BrushLab.TabDelivery.Lifetime.95cdfbff";
int rootMarkerTag=0;
HANDLE RootMarkerValue() noexcept {return reinterpret_cast<HANDLE>(&rootMarkerTag);}
bool inSelection=false;
bool Owner(const Slot& s) noexcept{return s.enrollment.ownerThread==GetCurrentThreadId();}
bool Class(HWND w,const wchar_t* cls,DWORD pid,DWORD thread) noexcept{
    DWORD actual{};wchar_t text[128]{};
    return GetWindowThreadProcessId(w,&actual)==thread&&actual==pid&&
           GetClassNameW(w,text,_countof(text))&&std::wcscmp(text,cls)==0;
}
uint64_t Creation() noexcept{
    FILETIME created{},exit{},kernel{},user{};
    if(!GetProcessTimes(GetCurrentProcess(),&created,&exit,&kernel,&user))return 0;
    return (uint64_t(created.dwHighDateTime)<<32)|created.dwLowDateTime;
}
struct Inventory{const Enrollment* e;unsigned visited{},canvases{};bool source{},target{},unexpected{};};
BOOL CALLBACK Count(HWND h,LPARAM value){
    auto& i=*reinterpret_cast<Inventory*>(value);
    if(++i.visited>512){i.unexpected=true;return FALSE;}
    wchar_t cls[128]{};
    if(GetClassNameW(h,cls,_countof(cls))&&std::wcscmp(cls,CanvasClass)==0){
        ++i.canvases;
        if(!Class(h,CanvasClass,static_cast<DWORD>(i.e->pid),static_cast<DWORD>(i.e->ownerThread)))i.unexpected=true;
        if(Id(h)==i.e->sourceCanvas)i.source=true;
        else if(Id(h)==i.e->targetCanvas)i.target=true;
        else i.unexpected=true;
    }
    return !i.unexpected;
}
bool Geometry(const Enrollment& e,uint64_t& active) noexcept{
    const auto root=Window(e.root),source=Window(e.sourceCanvas),target=Window(e.targetCanvas);
    if(e.pid!=GetCurrentProcessId()||e.creation!=Creation()||
       !Class(root,RootClass,static_cast<DWORD>(e.pid),static_cast<DWORD>(e.ownerThread))||
       !Class(source,CanvasClass,static_cast<DWORD>(e.pid),static_cast<DWORD>(e.ownerThread))||
       !Class(target,CanvasClass,static_cast<DWORD>(e.pid),static_cast<DWORD>(e.ownerThread))||
       GetAncestor(source,GA_ROOT)!=root||GetAncestor(target,GA_ROOT)!=root)return false;
    RECT r{},c{};
    if(!GetWindowRect(root,&r)||!Same(r,e.rootScreen)||!GetWindowRect(source,&c)||!Same(c,e.sourceScreen))return false;
    Inventory inventory{&e};EnumChildWindows(root,Count,reinterpret_cast<LPARAM>(&inventory));
    if(inventory.unexpected||inventory.canvases!=2||!inventory.source||!inventory.target)return false;
    const bool a=IsWindowVisible(source)!=FALSE,b=IsWindowVisible(target)!=FALSE;
    if(a==b)return false;
    active=a?e.sourceCanvas:e.targetCanvas;return true;
}
uint32_t Modifiers() noexcept{
    uint32_t bits=0;const int keys[]={VK_SHIFT,VK_CONTROL,VK_MENU,VK_LWIN,VK_RWIN,VK_ESCAPE};
    for(unsigned n=0;n<_countof(keys);++n)if(GetAsyncKeyState(keys[n])&0x8000)bits|=1u<<n;
    return bits;
}
#ifdef BRUSHLAB_TAB_WINDOW_TESTS
using QueryFn=bool(*)(const Enrollment&,const BrushLabInput::Packet&,LiveInput&) noexcept;
QueryFn testQuery=nullptr;
BOOL (*testPost)(HWND,UINT,WPARAM,LPARAM)=nullptr;
LRESULT (*testSend)(HWND,UINT,WPARAM,LPARAM)=nullptr;
bool testLeftHeld=false;
#endif
bool LeftHeld() noexcept{
#ifdef BRUSHLAB_TAB_WINDOW_TESTS
    return testLeftHeld;
#else
    return (GetAsyncKeyState(VK_LBUTTON)&0x8000)!=0;
#endif
}
bool Query(void* value,const BrushLabInput::Packet& p,LiveInput& out) noexcept{
    ErrorScope error;auto& s=*static_cast<Slot*>(value);const auto& e=s.enrollment;
#ifdef BRUSHLAB_TAB_WINDOW_TESTS
    if(testQuery)return testQuery(e,p,out);
#endif
    uint64_t active=0;if(!Geometry(e,active))return false;
    out={};out.host={e.pid,e.creation,e.root};out.sourceCanvas=e.sourceCanvas;out.targetCanvas=e.targetCanvas;
    out.sourceDocument=e.sourceDocument;out.targetDocument=e.targetDocument;
    out.activeCanvas=active;out.foreground=Id(GetForegroundWindow());out.hit=Id(WindowFromPoint({p.x,p.y}));
    // Tab geometry and count are the controller's immutable two-document
    // enrollment, not an invented UIA element or an SDK document generation.
    out.body=Box(e.targetBody);out.canvasCount=2;out.registeredTabCount=2;
    out.otherButtons=0;const int buttons[]={VK_RBUTTON,VK_MBUTTON,VK_XBUTTON1,VK_XBUTTON2};
    for(unsigned n=0;n<_countof(buttons);++n)if(GetAsyncKeyState(buttons[n])&0x8000)out.otherButtons|=1u<<n;
    out.modifiers=Modifiers();out.observedQpc=Now();return true;
}
bool Copy(const COPYDATASTRUCT* input,Enrollment& e) noexcept{
    __try{
        if(!input||input->dwData!=EnrollmentTag||input->cbData!=sizeof(e)||!input->lpData)return false;
        e=*static_cast<const Enrollment*>(input->lpData);return e.bytes==sizeof(e)&&e.version==1;
    }__except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool CopyMsg(const MSG* input,MSG& m) noexcept{
    __try{if(!input)return false;m=*input;return true;}__except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool Match(const MSG& m,const BrushLabInput::Packet& p,const Enrollment& e) noexcept{
    POINT at{GET_X_LPARAM(m.lParam),GET_Y_LPARAM(m.lParam)};
    return Id(m.hwnd)==e.root&&m.message==p.message&&m.time==p.sourceTime&&
        m.pt.x==p.x&&m.pt.y==p.y&&uint64_t(GetMessageExtraInfo())==p.extraInfo&&
        m.wParam==(p.message==WM_LBUTTONDOWN?MK_LBUTTON:0)&&
        ClientToScreen(m.hwnd,&at)&&at.x==p.x&&at.y==p.y;
}
BOOL Post(HWND w,UINT m,WPARAM wp,LPARAM lp) noexcept{
#ifdef BRUSHLAB_TAB_WINDOW_TESTS
    if(testPost)return testPost(w,m,wp,lp);
#endif
    return PostMessageW(w,m,wp,lp);
}
LRESULT Send(HWND w,UINT m,WPARAM wp,LPARAM lp){
#ifdef BRUSHLAB_TAB_WINDOW_TESTS
    if(testSend)return testSend(w,m,wp,lp);
#endif
    return SendMessageW(w,m,wp,lp);
}
bool SameRootLifetime(const Slot& s) noexcept{
    const auto& e=s.enrollment;const auto root=Window(e.root);DWORD pid=0;
    return e.creation==Creation()&&e.pid==GetCurrentProcessId()&&Owner(s)&&IsWindow(root)&&
        GetPropW(root,RootMarker)==RootMarkerValue()&&
        GetWindowThreadProcessId(root,&pid)==e.ownerThread&&pid==e.pid;
}
// One owner task, one attempt. Native DOWN may re-enter and cancel selection;
// after DOWN starts the already recorded UP remains its completion obligation.
// A destroyed/reused root is never called, and exceptions are not success.
void ExecuteSelection(Slot& s) noexcept{
    if(!Owner(s)||!s.state.jobQueued||s.state.jobStarted||s.state.finished||inSelection)return;
    s.state.jobStarted=true;s.state.jobBeginQpc=Now();
    DownReceipt d{};UpReceipt u{};LiveInput live{};
    if(!SameRootLifetime(s)||!s.gate.ReadDown(d)||!s.gate.ReadUp(u)||
       !Query(&s,d.packet,live)||!s.gate.ClaimStillLive(s.ticket,live)||
       LeftHeld()){
        s.gate.Cancel(Reason::LiveMismatch);s.state.finished=true;return;
    }
    if(live.activeCanvas==s.enrollment.targetCanvas){
        s.state.alreadyActive=true;s.state.targetObserved=true;s.state.finished=true;return;
    }
    POINT at{s.ticket.x,s.ticket.y};
    if(!ScreenToClient(Window(s.enrollment.root),&at)||at.x<SHRT_MIN||at.x>SHRT_MAX||at.y<SHRT_MIN||at.y>SHRT_MAX){
        s.gate.Cancel(Reason::LiveMismatch);s.state.finished=true;return;
    }
    s.postedPosition=MAKELPARAM(at.x,at.y);inSelection=true;
    s.state.downEntered=true;s.state.downBeginQpc=Now();
    __try{Send(Window(s.enrollment.root),WM_LBUTTONDOWN,MK_LBUTTON,s.postedPosition);s.state.downReturned=true;s.state.downReturnQpc=Now();}
    __except(EXCEPTION_EXECUTE_HANDLER){s.state.downException=GetExceptionCode();}
    if(SameRootLifetime(s)){
        POINT released{u.packet.x,u.packet.y};
        if(ScreenToClient(Window(s.enrollment.root),&released)&&released.x>=SHRT_MIN&&released.x<=SHRT_MAX&&released.y>=SHRT_MIN&&released.y<=SHRT_MAX){
            s.state.upEntered=true;s.state.upBeginQpc=Now();
            __try{Send(Window(s.enrollment.root),WM_LBUTTONUP,0,MAKELPARAM(released.x,released.y));s.state.upReturned=true;s.state.upReturnQpc=Now();}
            __except(EXCEPTION_EXECUTE_HANDLER){s.state.upException=GetExceptionCode();}
        }
    }
    inSelection=false;
    if(!s.state.downReturned||!s.state.upReturned){s.gate.Cancel(Reason::HostDelivered);s.state.finished=true;}
}
bool Arm(Slot& s,DWORD collector) noexcept{
    const auto now=Now(),frequency=Frequency();const auto& e=s.enrollment;
    ArmSpec spec{};spec.serial=s.state.serial;spec.ownerThread=static_cast<DWORD>(e.ownerThread);spec.collectorThread=collector;
    spec.host={e.pid,e.creation,e.root};spec.sourceCanvas=e.sourceCanvas;spec.targetCanvas=e.targetCanvas;
    spec.sourceDocument=e.sourceDocument;spec.targetDocument=e.targetDocument;
    spec.body=Box(e.targetBody);spec.screenScope=Box(e.rootScreen);spec.armedQpc=now;
    spec.deadlineQpc=now+frequency*60;spec.maxObservationAgeTicks=frequency/20;
    s.deadline=spec.deadlineQpc;s.state.armed=s.gate.Arm(spec);return s.state.armed;
}
void RefreshReceipt(Slot& s) noexcept{
    DownReceipt down{};UpReceipt up{};
    if(s.gate.ReadDown(down)){s.state.clickDown=down.packet.sequence;s.state.sourceUp=down.sourceUpSequence;}
    if(s.gate.ReadUp(up))s.state.clickUp=up.packet.sequence;
    s.state.reason=unsigned(s.gate.Cancelled());
    // Cancel can originate on the collector thread; only the owner normalizes
    // this UI field. The gate's atomic reason remains the admission authority.
    if(s.state.reason)s.state.requested=false;
}
}
bool Register(HWND panel,WPARAM senderParam,const COPYDATASTRUCT* input) noexcept{
    ErrorScope error;
    const HWND sender=reinterpret_cast<HWND>(senderParam);
    DWORD senderPid=0;
    if(!sender||!IsWindow(sender)||!GetWindowThreadProcessId(sender,&senderPid)||!senderPid||senderPid==GetCurrentProcessId())return false;
    HANDLE senderProcess=OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,senderPid);
    const bool senderAlive=senderProcess&&WaitForSingleObject(senderProcess,0)==WAIT_TIMEOUT;
    if(senderProcess)CloseHandle(senderProcess);
    if(!senderAlive)return false;
    Enrollment e{};if(!Copy(input,e))return false;
    if(BrushLabDocumentWindow::Requested()||!BrushLabDocumentWindow::CanEnableBrush(Window(e.root)))return false;
    auto* old=current.load(std::memory_order_acquire);
    const auto phase=BrushLabInputTrace::Status().phase;
    if(inSelection||BrushLabMouseBridge::Enabled()||
       (phase!=BrushLabInputTrace::Phase::Idle&&phase!=BrushLabInputTrace::Phase::Saved)||
       (old&&(!Owner(*old)||(old->state.jobQueued&&!old->state.finished))))return false;
    for(unsigned n=0;n<used;++n)if(slots[n].gate.OwnerAwaitingUp())return false;
    unsigned slotIndex=static_cast<unsigned>(_countof(slots));bool recycled=false;
    if(used<_countof(slots)){
        slotIndex=used;
    }else{
        uint64_t oldestSerial=UINT64_MAX;
        for(unsigned n=0;n<used;++n){
            auto& c=slots[n];
            if(&c==old)continue;
            if(!c.state.finished&&c.gate.Cancelled()==Reason::None)continue;
            if(c.gate.OwnerAwaitingUp()||c.gate.NeedsSourceUp()||(c.state.jobQueued&&!c.state.finished)||
               (c.state.downEntered&&!c.state.upReturned))continue;
            if(c.state.serial<oldestSerial){oldestSerial=c.state.serial;slotIndex=n;recycled=true;}
        }
        if(slotIndex==_countof(slots))return false;
    }
    uint64_t active=0;const auto now=Now(),frequency=Frequency();
    if(e.ownerThread!=GetCurrentThreadId()||GetWindow(panel,GW_OWNER)!=Window(e.root)||
       !e.sourceDocument||!e.targetDocument||e.sourceDocument==e.targetDocument||
       e.sourceCanvas==e.targetCanvas||!e.observedQpc||e.observedQpc>now||now-e.observedQpc>frequency*2||
       !Inside(e.rootScreen,e.targetTab)||!Inside(e.targetTab,e.targetBody)||
       int64_t(e.targetTab.right)-e.targetBody.right<27||!Geometry(e,active)||active!=e.sourceCanvas)return false;
    if(old)old->gate.Cancel();
    if(!selectionMessage)selectionMessage=RegisterWindowMessageW(L"CSP.BrushLab.TabDelivery.OwnerTask.95cdfbff");
    if(!selectionMessage)return false;
    // Process-level root lifetime marker: preserves older retained slots in
    // FilterDispatch while still distinguishing destroyed/reused HWNDs.
    if(!SetPropW(Window(e.root),RootMarker,RootMarkerValue()))return false;
    const uint64_t serial=(nextSerial<used?uint64_t(used):nextSerial)+1;
    if(recycled){slots[slotIndex].~Slot();new (&slots[slotIndex]) Slot();}
    else ++used;
    nextSerial=serial;
    auto& s=slots[slotIndex];s.enrollment=e;
    s.state.registered=true;s.state.serial=serial;
    current.store(&s,std::memory_order_release);return true;
}
bool SetEnabled(bool on) noexcept{
    ErrorScope error;auto* s=current.load(std::memory_order_acquire);if(!s||!Owner(*s))return false;
    if(!on){s->state.requested=false;s->gate.Cancel();return true;}
    if(BrushLabDocumentWindow::Requested()||!BrushLabDocumentWindow::CanEnableBrush(Window(s->enrollment.root)))return false;
    if(s->gate.Cancelled()!=Reason::None||s->state.finished||s->state.claimed)return false;
    s->state.requested=true;return true;
}
bool CanStartDocumentRoute(HWND root) noexcept{
    ErrorScope error;
    for(unsigned n=0;n<used;++n){const auto& s=slots[n];
        if(Id(root)!=s.enrollment.root)continue;
        if(!Owner(s)||(s.state.requested&&s.gate.Cancelled()==Reason::None)||s.gate.OwnerAwaitingUp()||s.gate.NeedsSourceUp()||
           (s.state.jobQueued&&!s.state.finished))return false;
        // Complete raw storage does not prove the original UI pair has left
        // the queue. This legacy adapter lacks exact pass/return receipts, so
        // only a fully owner-held pair can hand off to the general route.
        DownReceipt down{};
        if(s.gate.ReadDown(down)&&(!s.state.fallbackDown||!s.state.fallbackUp))return false;
        if(s.state.downEntered&&!s.state.upReturned)return false;
    }
    return true;
}
void ConfigureCapture(BrushLabInput::MouseConfig& config) noexcept{
    ErrorScope error;auto* s=current.load(std::memory_order_acquire);
    if(!s||BrushLabDocumentWindow::Requested()||config.documentRoutePacket||!config.continuous||Id(config.root)!=s->enrollment.root||config.process!=s->enrollment.pid||
       s->gate.Cancelled()!=Reason::None)return;
    uint64_t empty=0;if(!s->captureSession.compare_exchange_strong(empty,config.session))return;
    config.tabDelivery=&s->gate;config.tabDeliveryLive=Query;config.tabDeliveryContext=s;
}
void BindSource(const StrokeKey& key) noexcept{
    ErrorScope error;auto* s=current.load(std::memory_order_acquire);
    if(s&&Owner(*s)&&s->captureSession.load()==key.session&&s->gate.BindSource(key)){
        s->source=key;s->state.bound=true;s->state.session=key.session;s->state.sourceDown=key.downSequence;
    }
}
void OwnerRelease(const StrokeKey& key,uint64_t up,uint64_t returned,uint64_t ack) noexcept{
    ErrorScope error;auto* s=current.load(std::memory_order_acquire);
    if(s&&Owner(*s)&&s->gate.OwnerRelease(key,up,returned,ack)){s->state.sourceUp=up;s->state.nativeReturn=returned;}
}
void OuterReturn(uint64_t session,uint64_t up,uint64_t returned) noexcept{
    ErrorScope error;auto* s=current.load(std::memory_order_acquire);
    if(s&&Owner(*s)&&session==s->source.session&&s->gate.ObserveOuterReturn(s->source,up,returned))s->state.outerReturn=returned;
}
void Cancel(Reason why) noexcept{ErrorScope error;auto* s=current.load(std::memory_order_acquire);if(s)s->gate.Cancel(why);}
bool FilterDispatch(const MSG* input) noexcept{
    ErrorScope error;auto* active=current.load(std::memory_order_acquire);MSG m{};
    if(!active||!Owner(*active)||!CopyMsg(input,m))return false;
    if(selectionMessage&&m.message==selectionMessage){
        if(m.wParam&&!m.lParam){
            for(unsigned n=0;n<used;++n)if(slots[n].state.serial==m.wParam){
                auto& s=slots[n];
                if(Owner(s)&&Id(m.hwnd)==s.enrollment.root){ExecuteSelection(s);return true;}
                break;
            }
        }
        return false;
    }
    if(m.message!=WM_LBUTTONDOWN&&m.message!=WM_LBUTTONUP)return false;
    // Inspect retained owner receipts, including a cancelled older slot. An UP
    // is held only after this owner actually held its matching DOWN, once.
    for(unsigned n=0;n<used;++n){auto& s=slots[n];
        if(!Owner(s)||!s.state.armed||Id(m.hwnd)!=s.enrollment.root||!SameRootLifetime(s))continue;
        DownReceipt d{};UpReceipt u{};
        if(m.message==WM_LBUTTONDOWN&&s.gate.ReadDown(d)&&Match(m,d.packet,s.enrollment)&&s.gate.OwnerHoldDown(d.packet.sequence,d.packet.observedQpc)){
            ++s.state.fallbackDown;s.state.ownerHeldDownQpc=Now();return true;
        }
        if(m.message==WM_LBUTTONUP&&s.gate.ReadUp(u)&&Match(m,u.packet,s.enrollment)&&s.gate.OwnerHoldUp(u.packet.sequence,u.packet.observedQpc)){
            ++s.state.fallbackUp;s.state.ownerHeldUpQpc=Now();return true;
        }
    }
    {
        bool refused=false,needStop=false;
        for(unsigned n=0;n<used;++n){auto& s=slots[n];DownReceipt d{};
            if(!Owner(s)||!s.state.armed||Id(m.hwnd)!=s.enrollment.root||!SameRootLifetime(s))continue;
            const bool known=s.gate.ReadDown(d),awaiting=s.gate.OwnerAwaitingUp();
            const bool sameSession=&s==active&&s.captureSession.load()==BrushLabInputTrace::Status().session;
            // Without a raw candidate we never deferred its outside hint or
            // held a UI DOWN. Keep the pre-experiment UP path in that case:
            // a genuine brush release can itself occur over the tab strip.
            const bool relevant=known||(m.message==WM_LBUTTONDOWN&&PtInRect(&s.enrollment.targetBody,m.pt));
            if((sameSession&&!s.state.finished&&relevant)||awaiting){
                // The source stroke's real UP also reaches this root while a
                // tab pair is pending. Exclude only its immutable exact record
                // and the independently bound source canvas/session, never an
                // inferred release from current button state or coordinates.
                const bool sourceUp=m.message==WM_LBUTTONUP&&known&&s.state.bound&&
                    s.source.canvas==s.enrollment.sourceCanvas&&detail::Same(s.source,d.source)&&
                    BrushLabInputTrace::RecordedMouseMatches(s.source.session,d.sourceUpSequence,m);
                if(sourceUp)continue;
                if(m.message==WM_LBUTTONDOWN){s.unknownDown=m;++s.state.unknownDown;}
                else{s.unknownUp=m;++s.state.unknownUp;}
                s.gate.OwnerPassPair();refused=true;
                needStop|=!s.state.outerReturn;s.state.finished=true;
            }
        }
        // LL deliberately withheld only a provisional outside-DOWN hint. When
        // owner delivery is not safely held, disable further bridge admissions
        // before native UI sees this actual MSG. CSP can select on UP alone.
        // This does NOT unwind an in-flight native call or prove source release;
        // no invented source sequence or completion is supplied.
        if(refused&&needStop)BrushLabMouseBridge::SetEnabled(false,nullptr,nullptr);
    }
    return false;
}
void Poll() noexcept{
    ErrorScope error;auto* s=current.load(std::memory_order_acquire);if(!s||!Owner(*s))return;
    RefreshReceipt(*s);
    if(!s->state.requested||s->state.finished)return;
    if(!s->state.armed){
        if(s->gate.Cancelled()!=Reason::None)return;
        const auto trace=BrushLabInputTrace::Status();
        if(trace.phase!=BrushLabInputTrace::Phase::Recording||trace.session!=s->captureSession.load()||!trace.continuous)return;
        const auto collector=BrushLabInputTrace::CollectorThreadId();if(!collector)return;
        if(!Arm(*s,collector))s->gate.Cancel(Reason::OwnerMismatch);
        return;
    }
    if(s->state.claimed){
        DownReceipt d{};LiveInput live{};
        if(s->gate.ReadDown(d)&&SameRootLifetime(*s)&&Query(s,d.packet,live)&&live.activeCanvas==s->enrollment.targetCanvas&&s->state.downReturned&&s->state.upReturned){
            s->state.targetObserved=true;s->state.finished=true;
        }else if(Now()>s->postQpc+Frequency()*3)s->state.finished=true;
        return;
    }
    if(Now()>s->deadline)s->gate.Cancel(Reason::Timeout);
    if(s->gate.Cancelled()!=Reason::None)return;
    DownReceipt d{};UpReceipt u{};if(!s->gate.ReadDown(d)||!s->gate.ReadUp(u))return;
    if(LeftHeld())return;
    LiveInput live{};if(!Query(s,d.packet,live)){s->gate.Cancel(Reason::LiveMismatch);return;}
    Ticket ticket{};const auto claim=s->gate.Claim(live,ticket);if(claim==ClaimResult::None)return;
    s->state.claimed=true;s->postQpc=Now();
    if(claim==ClaimResult::AlreadyActive){s->state.alreadyActive=true;s->state.targetObserved=true;s->state.finished=true;return;}
    s->ticket=ticket;
    if(!selectionMessage||!s->gate.ClaimStillLive(ticket,live)||!SameRootLifetime(*s)){s->gate.Cancel(Reason::LiveMismatch);s->state.finished=true;return;}
    s->state.jobQueued=Post(Window(s->enrollment.root),selectionMessage,static_cast<WPARAM>(s->state.serial),0)!=FALSE;
    if(!s->state.jobQueued){s->state.postError=GetLastError();s->state.finished=true;}
}
Snapshot Status() noexcept{
    ErrorScope error;auto* s=current.load(std::memory_order_acquire);if(!s||!Owner(*s))return {};
    RefreshReceipt(*s);return s->state;
}
void StatusText(wchar_t* text,size_t size) noexcept{
    if(!text||!size)return;const auto s=Status();
    const wchar_t* label=!s.registered?L"未登记临时画布":!s.requested?L"关闭":s.targetObserved?L"已观察到目标画布":s.reason?L"已取消":
        s.finished?L"已停止，选择未确认":s.claimed?L"已提交一次，等待目标":
        s.bound?L"已绑定原笔":s.armed?L"已启用，等待原笔":L"等待持续鼠标准备";
    _snwprintf_s(text,size,_TRUNCATE,L"标签切换实验：%s；序号 %llu；状态 %u\r\n会话 %llu；源笔 %llu → %llu；点击 %llu → %llu\r\n原生返回 %llu；窗口返回 %llu；任务 %u/%u；UI返回 %u/%u\r\n派发拦截 %u/%u；未知按下/松开 %u/%u；错误 %u；异常 %u/%u\r\n时钟 %llu/%llu/%llu/%llu/%llu/%llu/%llu",
        label,s.serial,s.reason,s.session,s.sourceDown,s.sourceUp,s.clickDown,s.clickUp,s.nativeReturn,s.outerReturn,
        unsigned(s.jobQueued),unsigned(s.jobStarted),unsigned(s.downReturned),unsigned(s.upReturned),s.fallbackDown,s.fallbackUp,s.unknownDown,s.unknownUp,s.postError,s.downException,s.upException,
        s.ownerHeldDownQpc,s.ownerHeldUpQpc,s.jobBeginQpc,s.downBeginQpc,s.downReturnQpc,s.upBeginQpc,s.upReturnQpc);
}
}
#endif
