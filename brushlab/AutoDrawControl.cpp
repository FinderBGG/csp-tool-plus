#include "AutoDrawControl.h"
#include "AutoDrawGate.h"
#include "AutoDrawProtocol.h"
#include "AutoDrawRequestGate.h"
#include "PanelLifetime.h"
#include "Runtime.h"
#include "DocumentWindow.h"
#include "TabWindowExperiment.h"
#include "WindowScope.h"
#include <cwchar>
#include <cstring>

namespace BrushLabAutoDrawControl {
namespace {
using BrushAutoDraw::Phase;
using BrushAutoDraw::Command;
using BrushAutoDraw::Packet;
constexpr wchar_t PanelClass[]=L"CSP.BrushLab.95cdfbff.Control";
constexpr wchar_t MainClass[]=L"742DEA58-ED6B-4402-BC11-20DFC6D08040";
constexpr wchar_t CanvasClass[]=L"742DEA58-ED6B-4402-BC11-20DFC6D08040-7BB2F0E3-9D9B-44A7-A305-4E6692276155";
struct ErrorScope {DWORD value{GetLastError()};~ErrorScope(){SetLastError(value);}};
BrushAutoDraw::Gate gate;
BrushLabPanelLifetime::Token token{};
HWND helper{},canvas{};
HANDLE helperProcess{};
DWORD helperPid{},helperThread{};
uint64_t helperCreation{},idleSession{};
RECT rootRect{},canvasRect{};
UINT changedMessage{};
BrushAutoDrawRequest::Gate startGate;
struct StartListener {
    HWND window{},canvas{};HANDLE process{};DWORD pid{},thread{};
    uint64_t creation{};RECT rootRect{},canvasRect{};
} startListener;
UINT startMessage{};

bool Creation(HANDLE process,uint64_t& result) noexcept {
    FILETIME created{},exit{},kernel{},user{};
    if(!GetProcessTimes(process,&created,&exit,&kernel,&user))return false;
    result=(uint64_t(created.dwHighDateTime)<<32)|created.dwLowDateTime;return result!=0;
}
bool ClassIs(HWND window,const wchar_t* expected) noexcept {
    wchar_t name[128]{};return GetClassNameW(window,name,128)>0&&!std::wcscmp(name,expected);
}
bool RectEqual(const RECT& a,const RECT& b) noexcept {
    return a.left==b.left&&a.top==b.top&&a.right==b.right&&a.bottom==b.bottom;
}
bool Positive(const RECT& r) noexcept {return r.right>r.left&&r.bottom>r.top;}
bool Owner(HWND panel) noexcept {return token.panel==panel&&token.owner==GetCurrentThreadId()&&token.process==GetCurrentProcessId();}
bool PanelLive(HWND panel) noexcept {
    BrushLabPanelLifetime::Token current{};DWORD pp=0,rp=0;uint64_t creation=0;
    return Owner(panel)&&BrushLabPanelLifetime::Current(panel,current)&&BrushLabPanelLifetime::Same(token,current)&&
        BrushLabPanelLifetime::RootLive(token)&&ClassIs(panel,PanelClass)&&ClassIs(token.root,MainClass)&&
        IsWindowVisible(panel)&&IsWindowEnabled(panel)&&IsWindowVisible(token.root)&&IsWindowEnabled(token.root)&&
        GetWindow(panel,GW_OWNER)==token.root&&BrushLabInput::RootOwner(token.root)==token.root&&
        GetWindowThreadProcessId(panel,&pp)==token.owner&&pp==token.process&&
        GetWindowThreadProcessId(token.root,&rp)==token.owner&&rp==token.process&&
        Creation(GetCurrentProcess(),creation)&&creation==token.creation;
}
struct CanvasSearch {HWND wanted{},root{};DWORD process{},owner{};unsigned visited{},visible{};bool failed{};RECT rect{};};
BOOL CALLBACK FindCanvas(HWND child,LPARAM arg) noexcept {
    auto& s=*reinterpret_cast<CanvasSearch*>(arg);
    if(++s.visited>4096){s.failed=true;return FALSE;}
    if(!ClassIs(child,CanvasClass)||!IsWindowVisible(child))return TRUE;
    ++s.visible;DWORD pid=0;RECT rect{};
    if(s.visible!=1||child!=s.wanted||GetWindowThreadProcessId(child,&pid)!=s.owner||pid!=s.process||
       GetAncestor(child,GA_ROOT)!=s.root||!IsWindowEnabled(child)||!GetWindowRect(child,&rect)||!Positive(rect)){
        s.failed=true;return FALSE;
    }
    s.rect=rect;return TRUE;
}
bool UniqueCanvas(HWND wanted,RECT& rect) noexcept {
    CanvasSearch s{};s.wanted=wanted;s.root=token.root;s.process=token.process;s.owner=token.owner;
    if(!EnumChildWindows(token.root,FindCanvas,reinterpret_cast<LPARAM>(&s))||s.failed||s.visible!=1)return false;
    rect=s.rect;return true;
}
bool HelperLive() noexcept {
    if(!helper||!helperProcess||WaitForSingleObject(helperProcess,0)!=WAIT_TIMEOUT)return false;
    DWORD pid=0;uint64_t creation=0;
    return ClassIs(helper,BrushAutoDraw::HelperClass)&&GetWindowThreadProcessId(helper,&pid)==helperThread&&pid==helperPid&&
        pid!=token.process&&Creation(helperProcess,creation)&&creation==helperCreation;
}
bool BindingLive() noexcept {
    if(!PanelLive(token.panel)||!HelperLive())return false;
    const HWND fg=GetForegroundWindow();RECT rootNow{},canvasNow{};
    return (fg==token.panel||fg==token.root)&&GetWindowRect(token.root,&rootNow)&&RectEqual(rootRect,rootNow)&&
        UniqueCanvas(canvas,canvasNow)&&RectEqual(canvasRect,canvasNow);
}
void ReleaseHelper() noexcept {
    if(helperProcess)CloseHandle(helperProcess);
    helperProcess=nullptr;helper=nullptr;helperPid=helperThread=0;helperCreation=0;canvas=nullptr;
}
void RemoveRunning() noexcept {
    // Window properties die with the HWND. Never erase a later nonce.
    if(token.panel&&GetPropW(token.panel,RunningProperty)==reinterpret_cast<HANDLE>(static_cast<uintptr_t>(gate.Nonce())))
        RemovePropW(token.panel,RunningProperty);
}
void Notify(Phase before) noexcept {
    if(gate.State()!=Phase::Running)RemoveRunning();
    if(before==gate.State()||!helper||!changedMessage)return;
    if(!PostMessageW(helper,changedMessage,static_cast<WPARAM>(gate.State()),static_cast<LPARAM>(gate.Nonce()))){
        gate.Cancel();RemoveRunning(); // Also observable without pumping/sending to the owner.
    }
}
bool Quiet(bool originalSession) noexcept {
    const auto s=BrushLabRuntime::Status();
    // Requested is retained capture configuration after a successful save.
    // This exception only reaches IdleAdmission's full saved-worker proof; it
    // does not make an armed, active, open, failed or foreign session idle.
    const bool historicalSavedArchive=s.inputSession&&s.inputPhase==4&&s.canvasArchiveSaved;
    if(s.gpuPreparationPhase==1||s.enabled||s.costObservationEnabled||s.optimizationEnabled||s.pacingEnabled||s.dragOptimizationEnabled||
       s.previewQueueOptimizationEnabled||s.capturing||s.drawingCostActive||s.ownedCpuEnabled||s.vramHostEnabled||s.drawingOptimizationEnabled||s.regionTailEnabled||
       s.tipEnabled||s.mouseBridgeEnabled||s.mouseBridgeBound||s.mouseBridgePendingStop||s.mouseBridgeSavePending||
       s.mouseBridgeSaveFailed||(s.canvasArchiveRequested&&!historicalSavedArchive)||s.canvasArchiveArmed||s.canvasArchiveActive||s.canvasArchiveOpenStroke||
       s.inputError||!(s.inputPhase==0||s.inputPhase==4)||
       BrushLabDocumentWindow::Requested()||BrushLabTabWindow::Status().requested)return false;
    return !originalSession||s.inputSession==idleSession;
}
bool IdleAdmission(HWND panel) noexcept {
    if(!Quiet(false))return false;
    const auto s=BrushLabRuntime::Status();
    if(!s.inputSession){if(!BrushLabRuntime::CanActivateFirstMouseSession(panel))return false;}
    else {BrushLabRuntime::SavedMouseStart saved{};if(!BrushLabRuntime::ReadSavedMouseStart(s.inputSession,panel,saved))return false;}
    idleSession=s.inputSession;return true;
}
// Separate pre-preparation listener. It owns no drawing permission and its
// native binding never survives panel/root/canvas lifetime or geometry changes.
void ReleaseStartListener() noexcept {
    if(startListener.process)CloseHandle(startListener.process);
    startListener={};startGate.Reset();
}
bool StartListenerLive(bool foreground) noexcept {
    const auto& s=startListener;DWORD pid=0;uint64_t creation=0;RECT rr{},cr{};
    if(!s.window||!s.process||!PanelLive(token.panel)||WaitForSingleObject(s.process,0)!=WAIT_TIMEOUT||
       !ClassIs(s.window,BrushAutoDraw::HelperClass)||GetWindowThreadProcessId(s.window,&pid)!=s.thread||
       pid!=s.pid||pid==token.process||!Creation(s.process,creation)||creation!=s.creation||
       !GetWindowRect(token.root,&rr)||!RectEqual(rr,s.rootRect)||!UniqueCanvas(s.canvas,cr)||!RectEqual(cr,s.canvasRect))return false;
    const HWND fg=GetForegroundWindow();return !foreground||fg==token.panel||fg==token.root;
}
void NotifyStart(BrushAutoDrawRequest::State before) noexcept {
    const auto state=startGate.Current();
    if(before==state||!startListener.window||!startMessage)return;
    if(!PostMessageW(startListener.window,startMessage,static_cast<WPARAM>(state),static_cast<LPARAM>(startGate.Nonce())))
        startGate.Cancel(); // Query still exposes cancellation; never grants a permit.
}
void CancelStart() noexcept {
    const auto before=startGate.Current();startGate.Cancel();NotifyStart(before);
}
void PollStart() noexcept {
    if(!startListener.window)return;
    if(!StartListenerLive(false)){ReleaseStartListener();return;}
    const auto before=startGate.Current();startGate.Poll(GetTickCount64());NotifyStart(before);
    if(gate.State()==Phase::Ready||gate.Checked())CancelStart();
}
bool StartMatches(HWND sender,const Packet& p) noexcept {
    return sender==startListener.window&&p.nonce==startGate.Nonce()&&p.hostCreation==token.creation&&
        p.helperCreation==startListener.creation&&p.root==reinterpret_cast<uint64_t>(token.root)&&
        p.canvas==reinterpret_cast<uint64_t>(startListener.canvas)&&p.rootEpoch==token.rootEpoch&&
        p.panelEpoch==token.panelEpoch&&StartListenerLive(false);
}
bool RegisterStart(HWND panel,HWND sender,const Packet& p) noexcept {
    if(!sender||!IsWindow(sender)||!PanelLive(panel)||gate.State()==Phase::Ready||gate.Checked()||p.hostCreation!=token.creation||
       p.root!=reinterpret_cast<uint64_t>(token.root)||p.rootEpoch!=token.rootEpoch||p.panelEpoch!=token.panelEpoch||
       !ClassIs(sender,BrushAutoDraw::HelperClass)||!IdleAdmission(panel))return false;
    if(startListener.window){
        if(StartMatches(sender,p))return true; // No rearming or nonce reset.
        if(startGate.Current()!=BrushAutoDrawRequest::State::Cancelled&&
           startGate.Current()!=BrushAutoDrawRequest::State::Expired)return false;
        ReleaseStartListener();
    }
    DWORD pid=0;const DWORD thread=GetWindowThreadProcessId(sender,&pid);
    if(!thread||!pid||pid==token.process)return false;
    HANDLE held=OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
    uint64_t created=0;RECT rr{},cr{};const HWND fg=GetForegroundWindow();
    const HWND requestedCanvas=reinterpret_cast<HWND>(static_cast<uintptr_t>(p.canvas));
    if(!held||WaitForSingleObject(held,0)!=WAIT_TIMEOUT||!Creation(held,created)||created!=p.helperCreation||
       (fg!=panel&&fg!=token.root)||!UniqueCanvas(requestedCanvas,cr)||!GetWindowRect(token.root,&rr)||!Positive(rr)){
        if(held)CloseHandle(held);return false;
    }
    if(!startMessage)startMessage=RegisterWindowMessageW(BrushAutoDrawRequest::ChangedMessage);
    if(!startMessage||!startGate.Register(p.nonce)){CloseHandle(held);return false;}
    startListener={sender,requestedCanvas,held,pid,thread,created,rr,cr};
    if(!StartListenerLive(true)){ReleaseStartListener();return false;}return true;
}
bool QueueStart(HWND panel,BrushAutoDrawRequest::Actor actor) noexcept {
    PollStart();
    if(!StartListenerLive(true)||gate.State()==Phase::Ready||gate.Checked()||!IdleAdmission(panel))return false;
    const auto before=startGate.Current();const bool okay=startGate.Request(actor,GetTickCount64());NotifyStart(before);
    return okay&&startGate.Current()!=BrushAutoDrawRequest::State::Cancelled;
}
LRESULT StartCommand(HWND panel,HWND sender,const Packet& p) noexcept {
    using C=BrushAutoDrawRequest::Command;PollStart();const auto command=static_cast<C>(p.command);
    if(command==C::Register)return RegisterStart(panel,sender,p)?BrushAutoDraw::Accepted:BrushAutoDraw::Rejected;
    if(!StartMatches(sender,p))return (command==C::Query||command==C::StartTick||command==C::Deadline)?0:BrushAutoDraw::Rejected;
    switch(command){
    case C::Query:return static_cast<LRESULT>(startGate.Current());
    case C::StartTick:return static_cast<LRESULT>(startGate.Started());
    case C::Deadline:return static_cast<LRESULT>(startGate.Deadline());
    case C::Ack:return startGate.Ack(p.nonce,GetTickCount64())?BrushAutoDraw::Accepted:BrushAutoDraw::Rejected;
    case C::Cancel:CancelStart();return BrushAutoDraw::Accepted;
    case C::RequestAssistant:return QueueStart(panel,BrushAutoDrawRequest::Actor::AssistantApi)?BrushAutoDraw::Accepted:BrushAutoDraw::Rejected;
    default:return BrushAutoDraw::Rejected;
    }
}
bool ReadHeader(LPARAM address,COPYDATASTRUCT& data) noexcept {
    __try {if(!address)return false;data=*reinterpret_cast<const COPYDATASTRUCT*>(address);return true;}
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool ReadPacket(const COPYDATASTRUCT& data,Packet& packet) noexcept {
    if(data.cbData!=sizeof(Packet)||!data.lpData)return false;
    __try {std::memcpy(&packet,data.lpData,sizeof(packet));}
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
    return packet.bytes==sizeof(Packet)&&packet.version==BrushAutoDraw::ProtocolVersion&&!packet.reserved&&packet.nonce&&
        packet.hostCreation&&packet.helperCreation&&packet.root&&packet.canvas;
}
bool Matches(HWND sender,const Packet& p) noexcept {
    return sender==helper&&p.nonce==gate.Nonce()&&p.hostCreation==token.creation&&p.helperCreation==helperCreation&&
        p.root==reinterpret_cast<uint64_t>(token.root)&&p.canvas==reinterpret_cast<uint64_t>(canvas)&&
        p.rootEpoch==token.rootEpoch&&p.panelEpoch==token.panelEpoch&&HelperLive();
}
bool Handshake(HWND panel,HWND sender,const Packet& p) noexcept {
    if(!sender||!IsWindow(sender)||!PanelLive(panel)||p.hostCreation!=token.creation||p.root!=reinterpret_cast<uint64_t>(token.root)||
       !ClassIs(sender,BrushAutoDraw::HelperClass))return false;
    DWORD pid=0;const DWORD thread=GetWindowThreadProcessId(sender,&pid);
    if(!thread||!pid||pid==token.process)return false;
    HANDLE held=OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
    uint64_t created=0;RECT rect{};const auto fg=GetForegroundWindow();
    const bool okay=held&&WaitForSingleObject(held,0)==WAIT_TIMEOUT&&Creation(held,created)&&created==p.helperCreation&&
        (fg==panel||fg==token.root)&&UniqueCanvas(reinterpret_cast<HWND>(static_cast<uintptr_t>(p.canvas)),rect);
    if(held)CloseHandle(held);return okay;
}
bool Ready(HWND panel,HWND sender,const Packet& p) noexcept {
    if(!sender||!IsWindow(sender)||!PanelLive(panel)||gate.State()==Phase::Ready||gate.Checked()||p.hostCreation!=token.creation||
       p.root!=reinterpret_cast<uint64_t>(token.root)||p.rootEpoch!=token.rootEpoch||p.panelEpoch!=token.panelEpoch||
       !ClassIs(sender,BrushAutoDraw::HelperClass)||!IdleAdmission(panel))return false;
    DWORD pid=0;const DWORD thread=GetWindowThreadProcessId(sender,&pid);
    if(!thread||!pid||pid==token.process)return false;
    HANDLE held=OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
    uint64_t created=0;RECT cr{},rr{};
    const HWND requestedCanvas=reinterpret_cast<HWND>(static_cast<uintptr_t>(p.canvas));
    const HWND fg=GetForegroundWindow();
    if(!held||WaitForSingleObject(held,0)!=WAIT_TIMEOUT||!Creation(held,created)||created!=p.helperCreation||
       (fg!=panel&&fg!=token.root)||!UniqueCanvas(requestedCanvas,cr)||!GetWindowRect(token.root,&rr)||!Positive(rr)){
        if(held)CloseHandle(held);return false;
    }
    // Publish only after all factual gates; prior terminal nonce is never reset.
    const Phase before=gate.State();
    if(!gate.Ready(p.nonce,GetTickCount64())){CloseHandle(held);return false;}
    ReleaseHelper();helper=sender;helperProcess=held;helperPid=pid;helperThread=thread;helperCreation=created;
    canvas=requestedCanvas;rootRect=rr;canvasRect=cr;
    if(!BindingLive())gate.Cancel();Notify(before);return gate.State()==Phase::Ready;
}
}

bool Bind(HWND panel) noexcept {
    ErrorScope error;BrushLabPanelLifetime::Token current{};
    if(!BrushLabPanelLifetime::Current(panel,current)||current.owner!=GetCurrentThreadId()||current.process!=GetCurrentProcessId())return false;
    if(token.panel==panel&&BrushLabPanelLifetime::Same(token,current))return true;
    const auto before=gate.State();gate.Cancel();Notify(before);ReleaseHelper();CancelStart();ReleaseStartListener();token=current;
    gate.ResetForPanel(current.panelEpoch);startGate.ResetForPanel(current.panelEpoch);
    changedMessage=RegisterWindowMessageW(L"CSP.BrushLab.AutoDraw.StateChanged.1");return changedMessage!=0;
}
bool HandleCopyData(HWND panel,WPARAM sender,LPARAM address,LRESULT& result) noexcept {
    ErrorScope error;COPYDATASTRUCT data{};
    if(!ReadHeader(address,data)||data.dwData!=BrushAutoDraw::CopyTag)return false;
    result=BrushAutoDraw::Rejected;Packet p{};
    const bool valid=ReadPacket(data,p);
    if(!valid)return true;
    const bool handshake=p.command==Command::PanelEpoch||p.command==Command::RootEpoch;
    if(handshake||p.command==Command::Deadline||
       static_cast<uint32_t>(p.command)==static_cast<uint32_t>(BrushAutoDrawRequest::Command::Query)||
       static_cast<uint32_t>(p.command)==static_cast<uint32_t>(BrushAutoDrawRequest::Command::StartTick)||
       static_cast<uint32_t>(p.command)==static_cast<uint32_t>(BrushAutoDrawRequest::Command::Deadline))result=0;
    const HWND window=reinterpret_cast<HWND>(sender);
    if(!Owner(panel)||!window||!IsWindow(window))return true;
    if(handshake){
        if(Handshake(panel,window,p))result=static_cast<LRESULT>(p.command==Command::PanelEpoch?token.panelEpoch:token.rootEpoch);
        return true;
    }
    if(BrushAutoDrawRequest::IsCommand(p.command)){result=StartCommand(panel,window,p);return true;}
    Poll(panel);
    if(p.command==Command::Ready){if(Ready(panel,window,p))result=BrushAutoDraw::Accepted;return true;}
    if(!Matches(window,p))return true;
    const auto before=gate.State();const bool alive=BindingLive();
    switch(p.command){
    case Command::Query:result=static_cast<LRESULT>(gate.State());break;
    case Command::Claim:
        if(!Quiet(true)){gate.Cancel();break;}
        if(gate.Claim(p.nonce,GetTickCount64(),alive)){
            const auto witness=reinterpret_cast<HANDLE>(static_cast<uintptr_t>(p.nonce));
            if(SetPropW(panel,RunningProperty,witness)&&GetPropW(panel,RunningProperty)==witness)result=BrushAutoDraw::Accepted;
            else gate.Cancel();
        }break;
    case Command::Complete:
        if(gate.Complete(p.nonce,GetTickCount64(),alive))result=BrushAutoDraw::Accepted;break;
    case Command::Cancel:gate.Cancel();result=BrushAutoDraw::Accepted;break;
    case Command::Deadline:result=alive?static_cast<LRESULT>(gate.Deadline()):0;break;
    default:break;
    }
    Notify(before);
    if((p.command==Command::Claim&&gate.State()!=Phase::Running)||(p.command==Command::Complete&&gate.State()!=Phase::Finished))result=BrushAutoDraw::Rejected;
    return true;
}
bool ManualToggle(HWND panel,bool on) noexcept {
    ErrorScope error;if(!Owner(panel))return false;
    const auto before=gate.State();bool okay=true;
    if(on){okay=Quiet(true)&&gate.On(GetTickCount64(),BindingLive());if(!okay)gate.Cancel();}
    else gate.Cancel();
    Notify(before);return okay&&(!on||gate.Checked());
}
bool ButtonToggle(HWND panel,bool on) noexcept {
    ErrorScope error;if(!Owner(panel))return false;
    if(!on){CancelStart();return ManualToggle(panel,false);}
    if(gate.State()==Phase::Ready||gate.Checked()){
        CancelStart();return ManualToggle(panel,true); // Original prepared path.
    }
    return QueueStart(panel,BrushAutoDrawRequest::Actor::UiButton);
}
void Poll(HWND panel) noexcept {
    ErrorScope error;if(!Owner(panel))return;
    PollStart();
    if(!PanelLive(panel))BrushLabRuntime::CancelGpuPreparation(panel);
    const auto before=gate.State();
    if(before==Phase::Ready||gate.Checked())gate.Poll(GetTickCount64(),BindingLive());
    Notify(before);
}
void Close(HWND panel) noexcept {
    ErrorScope error;if(!Owner(panel))return;
    CancelStart();ReleaseStartListener();
    BrushLabRuntime::CancelGpuPreparation(panel);
    const auto before=gate.State();gate.Cancel();Notify(before);ReleaseHelper();
}
bool CanPrepareGpu(HWND panel) noexcept {
    ErrorScope error;
    if(!PanelLive(panel)||gate.State()==Phase::Ready||gate.Checked())return false;
    const HWND foreground=GetForegroundWindow();
    return (foreground==panel||foreground==token.root)&&IdleAdmission(panel);
}
bool Checked() noexcept {return token.owner==GetCurrentThreadId()&&gate.Checked();}
void StatusText(wchar_t* text,size_t count) noexcept {
    if(text&&count&&startGate.Current()==BrushAutoDrawRequest::State::Listening){
        wcsncpy_s(text,count,L"测试服务已连接，点击自动绘制开始准备",_TRUNCATE);return;
    }
    if(text&&count&&(startGate.Current()==BrushAutoDrawRequest::State::PendingUi||
       startGate.Current()==BrushAutoDrawRequest::State::PendingAssistant||
       startGate.Current()==BrushAutoDrawRequest::State::AckedUi||
       startGate.Current()==BrushAutoDrawRequest::State::AckedAssistant)){
        wcsncpy_s(text,count,L"已请求：等待测试服务准备；尚未获准绘制",_TRUNCATE);return;
    }
    if(!text||!count)return;const wchar_t* message=L"自动绘制：测试助手未就绪。";
    switch(gate.State()){
    case Phase::Ready:message=L"自动绘制：已就绪，勾选后仅画一笔。";break;
    case Phase::Requested:message=L"自动绘制：等待松开鼠标并开始；可取消。";break;
    case Phase::Running:message=L"自动绘制：正在执行一笔测试；可取消。";break;
    case Phase::Finished:message=L"自动绘制：单笔请求已结束，结果见测试记录。";break;
    case Phase::Cancelled:message=L"自动绘制：已取消。再次测试需重新准备。";break;
    case Phase::Expired:message=L"自动绘制：已超时。再次测试需重新准备。";break;
    default:break;
    }
    wcsncpy_s(text,count,message,_TRUNCATE);
}
}
