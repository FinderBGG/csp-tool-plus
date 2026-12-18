#include "EarlyMouseCapture.h"
#include "LiveCanvasGuide.h"
#include "WindowScope.h"
#include "TabClickDelivery.h"
#include <algorithm>
#include <cwchar>

namespace BrushLabInput {namespace {
thread_local EarlyMouseCapture* current=nullptr;
uint64_t Qpc()noexcept{LARGE_INTEGER value{};QueryPerformanceCounter(&value);return static_cast<uint64_t>(value.QuadPart);}
bool CopyMouse(LPARAM source,MSLLHOOKSTRUCT& value)noexcept{
    if(!source)return false;
    __try{value=*reinterpret_cast<const MSLLHOOKSTRUCT*>(source);return true;}
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool Supported(UINT message)noexcept{
    switch(message){
    case WM_MOUSEMOVE:case WM_LBUTTONDOWN:case WM_LBUTTONUP:case WM_RBUTTONDOWN:case WM_RBUTTONUP:
    case WM_MBUTTONDOWN:case WM_MBUTTONUP:case WM_XBUTTONDOWN:case WM_XBUTTONUP:case WM_MOUSEWHEEL:case WM_MOUSEHWHEEL:return true;
    default:return false;}
}
constexpr wchar_t MainClass[]=L"742DEA58-ED6B-4402-BC11-20DFC6D08040";
constexpr wchar_t CanvasClass[]=L"742DEA58-ED6B-4402-BC11-20DFC6D08040-7BB2F0E3-9D9B-44A7-A305-4E6692276155";
HWND ResolveCanvasHwnd(const MouseConfig& cfg,POINT pt)noexcept{
    auto hit=WindowFromPoint(pt);
    DWORD rootPid=0;
    const DWORD ownerTid=GetWindowThreadProcessId(cfg.root,&rootPid);
    if(!ownerTid||rootPid!=cfg.process)return nullptr;
    if(hit==cfg.root)hit=CanvasDescendant(cfg.root,pt,ownerTid);
    if(!hit||hit==cfg.panel||(cfg.panel&&IsChild(cfg.panel,hit)))return nullptr;
    DWORD pid=0;wchar_t name[128]{};
    if(GetWindowThreadProcessId(hit,&pid)!=ownerTid||pid!=cfg.process||RootOwner(hit)!=cfg.root||!GetClassNameW(hit,name,128))
        return nullptr;
    if(!IsCanvasWindowMatch(hit,cfg.root,name))return nullptr;
    if(hit==cfg.root&&IsUdmRootCanvasHost()&&!IsUdmRootCanvasActiveCursor())return nullptr;
    return hit;
}
struct HitClassifier {
    const MouseConfig& config;const MouseHitQuery& api;POINT point;DWORD owner=0;
    struct CanvasSnapshot {HWND window=nullptr;RECT rect{};};
    CanvasSnapshot canvases[32]{};unsigned canvasCount=0,visited=0;
    bool containsCanvas=false;
    bool Identity(HWND w)const noexcept{
        DWORD process=0;return w&&api.visible(w)&&api.threadProcess(w,&process)==owner&&process==config.process&&RootOwner(w)==config.root;
    }
    bool Class(HWND w,bool& canvas,bool* main=nullptr)const noexcept{
        wchar_t name[128]{};if(!api.className(w,name,128))return false;
        canvas=std::wcscmp(name,CanvasClass)==0;if(main)*main=std::wcscmp(name,MainClass)==0;return true;
    }
    bool SaveCanvas(HWND w)noexcept{
        for(unsigned i=0;i<canvasCount;++i)if(canvases[i].window==w)return true;
        if(canvasCount==32)return false;auto& s=canvases[canvasCount];s.window=w;
        if(!api.rect(w,&s.rect)||s.rect.left>=s.rect.right||s.rect.top>=s.rect.bottom)return false;
        ++canvasCount;if(PtInRect(&s.rect,point))containsCanvas=true;return true;
    }
    bool Ancestors(HWND w,bool& canvas)noexcept{
        canvas=false;
        for(unsigned i=0;w&&i<32;++i){
            if(!Identity(w))return false;bool isCanvas=false;if(!Class(w,isCanvas))return false;
            if(isCanvas){if(!SaveCanvas(w))return false;canvas=true;return true;}
            if(w==config.root)return true;w=GetParent(w);
        }return false;
    }
    bool Enumerate(HWND parent,unsigned depth)noexcept{
        if(depth>=32)return false;
        SetLastError(ERROR_SUCCESS);auto child=api.window(parent,GW_CHILD);if(!child&&GetLastError()!=ERROR_SUCCESS)return false;
        for(;child;){
            if(++visited>512||child==parent||GetParent(child)!=parent)return false;
            if(api.visible(child)){
                if(!Identity(child))return false;bool canvas=false;if(!Class(child,canvas))return false;
                if(canvas&&!SaveCanvas(child))return false;
                if(!Enumerate(child,depth+1))return false;
            }
            SetLastError(ERROR_SUCCESS);child=api.window(child,GW_HWNDNEXT);if(!child&&GetLastError()!=ERROR_SUCCESS)return false;
        }return true;
    }
    bool StableCanvases()const noexcept{
        for(unsigned i=0;i<canvasCount;++i){RECT now{};bool canvas=false;
            if(!Identity(canvases[i].window)||!Class(canvases[i].window,canvas)||!canvas||
                !api.rect(canvases[i].window,&now)||!EqualRect(&now,&canvases[i].rect))return false;
        }return true;
    }
};
HWND CheckArchiveWindowImpl(CanvasMouseArchive& a,uint64_t now)noexcept{
    if(!a.Open())return nullptr;
    a.CheckDeadline(now);if(!a.Open())return nullptr;
    const auto fg=GetForegroundWindow();
    if(fg!=a.root){
        if(!a.count.load(std::memory_order_acquire)&&fg==a.panel)return fg;
        a.Close(ArchiveStop::Focus,now);return nullptr;
    }
    RECT canvas{},root{};DWORD pid=0;wchar_t name[128]{};
    if(!IsWindowVisible(a.canvas)||GetWindowThreadProcessId(a.canvas,&pid)!=a.owner||pid!=a.process||
       GetAncestor(a.canvas,GA_ROOT)!=a.root||!GetClassNameW(a.canvas,name,128)||!IsCanvasWindowMatch(a.canvas,a.root,name)||
       !GetWindowRect(a.canvas,&canvas)||!EqualRect(&canvas,&a.canvasRect)||
       !GetWindowRect(a.root,&root)||!EqualRect(&root,&a.rootRect)){
        a.Close(ArchiveStop::Geometry,now);return nullptr;
    }
    GUITHREADINFO gui{sizeof(gui)};
    if(!GetGUIThreadInfo(a.owner,&gui)||(gui.hwndCapture&&gui.hwndCapture!=a.root&&gui.hwndCapture!=a.canvas)||
       (a.HeldMode()&&gui.hwndCapture!=a.heldCapture.load(std::memory_order_acquire))){
        a.Close(ArchiveStop::CaptureTransfer,now);return nullptr;
    }
    return fg;
}
}
void ClassifyMouseDown(const MouseConfig& config,POINT point,Packet& packet,const MouseHitQuery& api)noexcept{
    const DWORD saved=GetLastError();packet.fields&=~uint32_t(MouseHitScope);packet.mouseHitScope=uint32_t(MouseScope::Unknown);
    const auto hit=api.hit(point);packet.targetWindow=reinterpret_cast<uintptr_t>(hit);
    // The original hit identity is retained even when classification is unknown.
    auto classify=[&]()noexcept{
        DWORD process=0;const auto owner=api.threadProcess(config.root,&process);
        if(!owner||process!=config.process||!hit)return MouseScope::Unknown;
        HitClassifier view{config,api,point,owner};
        if(!view.Identity(config.root)||!view.Identity(hit))return MouseScope::Unknown;
        RECT rootBefore{},hitBefore{},client{};
        if(!api.rect(config.root,&rootBefore)||!api.rect(hit,&hitBefore)||!PtInRect(&rootBefore,point)||!PtInRect(&hitBefore,point)||!GetClientRect(config.root,&client))return MouseScope::Unknown;
        POINT origin{};if(!ClientToScreen(config.root,&origin))return MouseScope::Unknown;
        OffsetRect(&client,origin.x,origin.y);
        MouseScope result=MouseScope::Unknown;bool canvas=false;HWND resolvedLeaf=nullptr,leafParent=nullptr;RECT leafBefore{};wchar_t leafClass[128]{};
        if(!view.Ancestors(hit,canvas))return MouseScope::Unknown;
        if(canvas)result=MouseScope::Canvas;
        else if(hit==config.root&&!PtInRect(&client,point))result=MouseScope::NonCanvas;
        else{
            auto leaf=hit;bool resolved=false;
            for(unsigned depth=0;depth<16;++depth){
                POINT local=point;if(!ScreenToClient(leaf,&local))return MouseScope::Unknown;
                const auto child=api.child(leaf,local,CWP_SKIPINVISIBLE|CWP_SKIPDISABLED);
                if(!child)return MouseScope::Unknown;
                if(child==leaf){resolved=true;break;}
                RECT childRect{};
                if(GetParent(child)!=leaf||!view.Identity(child)||!api.rect(child,&childRect)||!PtInRect(&childRect,point))return MouseScope::Unknown;
                leaf=child;if(!view.Class(leaf,canvas))return MouseScope::Unknown;
                if(canvas){if(!view.SaveCanvas(leaf))return MouseScope::Unknown;resolved=true;result=MouseScope::Canvas;break;}
            }
            if(!resolved)return MouseScope::Unknown;
            if(result==MouseScope::Unknown&&leaf!=config.root){
                resolvedLeaf=leaf;leafParent=GetParent(leaf);
                if(!leafParent||!api.rect(leaf,&leafBefore)||!api.className(leaf,leafClass,128))return MouseScope::Unknown;
                // Cross-thread hit queries cannot establish HTTRANSPARENT
                // routing. A UI sibling may cover the real canvas underneath;
                // only complete known-canvas exclusion proves NonCanvas here.
                bool main=false;if(!view.Class(config.root,canvas,&main)||!main||!view.Enumerate(config.root,0)||!view.canvasCount||view.containsCanvas)return MouseScope::Unknown;
                result=MouseScope::NonCanvas;
            }
            else if(result==MouseScope::Unknown){
                // CSP draws its title strip inside the root's client rectangle.
                // A root hit is not enough: require the exact main class and a
                // complete bounded scan excluding every visible known canvas.
                bool main=false;if(!view.Class(config.root,canvas,&main)||!main||!view.Enumerate(config.root,0))return MouseScope::Unknown;
                if(view.canvasCount){
                    result=view.containsCanvas?MouseScope::Canvas:MouseScope::NonCanvas;
                }else if(IsUdmRootCanvasHost()){
                    result=IsUdmRootCanvasActiveCursor()?MouseScope::Canvas:MouseScope::NonCanvas;
                }else{
                    return MouseScope::Unknown;
                }
            }
        }
        RECT rootAfter{},hitAfter{},clientAfter{};POINT originAfter{};
        if(!view.Identity(config.root)||!view.Identity(hit)||api.hit(point)!=hit||
            !api.rect(config.root,&rootAfter)||!EqualRect(&rootBefore,&rootAfter)||
            !api.rect(hit,&hitAfter)||!EqualRect(&hitBefore,&hitAfter)||!GetClientRect(config.root,&clientAfter)||!ClientToScreen(config.root,&originAfter))return MouseScope::Unknown;
        OffsetRect(&clientAfter,originAfter.x,originAfter.y);
        if(!EqualRect(&client,&clientAfter)||!view.StableCanvases())return MouseScope::Unknown;
        if(resolvedLeaf){RECT leafAfter{};wchar_t leafClassAfter[128]{};
            if(!view.Identity(resolvedLeaf)||GetParent(resolvedLeaf)!=leafParent||!api.rect(resolvedLeaf,&leafAfter)||!EqualRect(&leafBefore,&leafAfter)||
                !api.className(resolvedLeaf,leafClassAfter,128)||std::wcscmp(leafClass,leafClassAfter)!=0)return MouseScope::Unknown;
        }
        return result;
    };
    const auto result=classify();if(result!=MouseScope::Unknown){packet.mouseHitScope=uint32_t(result);packet.fields|=MouseHitScope;}
    SetLastError(saved);
}
EarlyMouseCapture::EarlyMouseCapture(const MouseConfig& config):config_(config),journal_(config.capacity,config.continuous){
    DWORD owner=0;GetWindowThreadProcessId(config.root,&owner);
    if(!config.process||owner!=config.process||!IsWindow(config.root)||
        GetAncestor(config.root,GA_ROOT)!=config.root||!config.session||!config.context||
        config.screenScope.left>=config.screenScope.right||config.screenScope.top>=config.screenScope.bottom||
        (!config.continuous&&(!config.durationMs||config.durationMs>45000)))throw std::invalid_argument("invalid mouse capture scope");
    if(config.continuous){
        if(!config.evidenceCapacity||config.evidenceCapacity>Journal::MaxBytes/sizeof(Packet)-config.capacity)
            throw std::invalid_argument("continuous input plus evidence exceeds bounded budget");
        evidence_=std::make_unique<Journal>(config.evidenceCapacity);
    }
}
EarlyMouseCapture::~EarlyMouseCapture(){
    // Destruction is a controller operation, never done in an input callback or
    // a CSP native callback. RequestStop is the nonblocking UI-facing operation.
    RequestStop();if(threadHandle_)WaitForSingleObject(threadHandle_,INFINITE);
    if(threadHandle_)CloseHandle(threadHandle_);if(stopEvent_)CloseHandle(stopEvent_);if(readyEvent_)CloseHandle(readyEvent_);
    if(primaryStopEvent_)CloseHandle(primaryStopEvent_);
}
bool EarlyMouseCapture::Start()noexcept{
    if(threadHandle_||stopEvent_||readyEvent_)return false;
    if(config_.tabDelivery&&config_.documentRoutePacket){error_=ERROR_INVALID_PARAMETER;return false;}
    stopEvent_=CreateEventW(nullptr,TRUE,FALSE,nullptr);readyEvent_=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    if(config_.archive){
        primaryStopEvent_=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        if(!primaryStopEvent_){config_.archive->Close(ArchiveStop::CanvasUnavailable,Qpc());config_.archive=nullptr;}
    }
    if(!stopEvent_||!readyEvent_){error_=GetLastError();return false;}
    threadHandle_=CreateThread(nullptr,0,Run,this,0,nullptr);
    if(!threadHandle_){error_=GetLastError();return false;}return true;
}
void EarlyMouseCapture::RequestStop()noexcept{if(stopEvent_)SetEvent(stopEvent_);}
void EarlyMouseCapture::RequestPrimaryStop()noexcept{
    if(primaryStopEvent_&&config_.archive->Tail())SetEvent(primaryStopEvent_);else RequestStop();
}
bool EarlyMouseCapture::WaitReady(DWORD ms)noexcept{return readyEvent_&&WaitForSingleObject(readyEvent_,ms)==WAIT_OBJECT_0&&ready_.load();}
bool EarlyMouseCapture::WaitStopped(DWORD ms)noexcept{return threadHandle_&&WaitForSingleObject(threadHandle_,ms)==WAIT_OBJECT_0;}
DWORD WINAPI EarlyMouseCapture::Run(void* self)noexcept{static_cast<EarlyMouseCapture*>(self)->Loop();return 0;}
LRESULT CALLBACK EarlyMouseCapture::Hook(int code,WPARAM message,LPARAM data)noexcept{return Forward(code,message,data,current,&CallNextHookEx);}
LRESULT EarlyMouseCapture::Forward(int code,WPARAM message,LPARAM data,EarlyMouseCapture* self,decltype(&CallNextHookEx) next)noexcept{
    if(code<0||code!=HC_ACTION||!self)return next(nullptr,code,message,data);
    const DWORD priorError=GetLastError();const auto begin=Qpc();
    const bool primary=!self->primarySealed_&&(!self->primaryStopEvent_||WaitForSingleObject(self->primaryStopEvent_,0)!=WAIT_OBJECT_0);
    if(primary)++self->callbacks_;
    if(GetCurrentThreadId()==self->thread_.load()&&self->hookInstalled_.load()&&Supported(static_cast<UINT>(message))){
        if(!self->config_.continuous&&GetTickCount64()>=self->deadlineTick_){self->deadlineReached_=true;SetEvent(self->stopEvent_);}
        else if(WaitForSingleObject(self->stopEvent_,0)!=WAIT_OBJECT_0){
            MSLLHOOKSTRUCT copied{};
            if(CopyMouse(data,copied)){
                if(self->config_.archive)self->ObserveArchive(static_cast<UINT>(message),copied,begin);
                if(primary)self->Observe(static_cast<UINT>(message),copied,begin);
            }else{if(primary)++self->badPointer_;if(self->config_.archive)self->config_.archive->Close(ArchiveStop::CaptureError,begin);}
        }
    }
    if(primary){
        const auto elapsed=Qpc()-begin;auto maximum=self->maximumOwnTicks_.load();
        while(elapsed>maximum&&!self->maximumOwnTicks_.compare_exchange_weak(maximum,elapsed)){}
        ++self->forwarded_;
    }
    SetLastError(priorError);
    return next(nullptr,code,message,data);
}
void EarlyMouseCapture::ScopeBoundary(Boundary reason,uint64_t now,bool interrupting)noexcept{
    Packet p{};p.source=Source::Boundary;p.session=config_.session;p.context=config_.context;
    p.observedQpc=now;p.message=static_cast<uint32_t>(reason);
    Append(p,thread_.load());
    if(config_.continuous&&interrupting&&reason!=Boundary::None&&reason!=Boundary::Stopped){
        if(boundaryReason_.load(std::memory_order_relaxed)==Boundary::None){
            const auto at=journal_.Status();boundaryQpc_=now;boundaryPublished_=at.published;boundaryReleased_=at.released;
            boundaryReason_.store(reason,std::memory_order_release);
        }
        // No subsequent native mouse callback is needed to close admission.
        // The original event still reaches CallNextHookEx without a fake UP.
        RequestStop();
    }
    cursor_.Publish({config_.session,config_.context,++cursorSequence_,now,0,0,false},thread_.load());
    inScope_=false;leftDown_=false;cachedFg_=nullptr;cachedFgAllowed_=false;
}
void EarlyMouseCapture::Observe(UINT message,const MSLLHOOKSTRUCT& data,uint64_t now)noexcept{
    // Phase 3.2: In persistent mouse-bridge sessions, skip Windows Ink/Touch promoted
    // mouse packets (MI_WP_SIGNATURE 0xFF5157xx) before ClassifyMouseDown or journal
    // append. MouseBridge always rejects promoted packets, so recording them would only
    // waste WH_MOUSE_LL time on pen taps and overflow the ring buffer during pen drawing.
    if(config_.persistentSession&&(data.dwExtraInfo&0xffffff00u)==0xff515700u){
        if(config_.guideFeed&&guideActive_){guideActive_=false;guideCanvas_=nullptr;config_.guideFeed->Abort(now);}
        return;
    }
    const auto foreground=GetForegroundWindow();
    const bool refreshCache=(message==WM_LBUTTONDOWN||message==WM_LBUTTONUP);
    bool fgAllowed=false;
    if(!refreshCache&&foreground&&foreground==cachedFg_&&cachedFgAllowed_){
        fgAllowed=true;
    }else{
        DWORD fgPid=0;GetWindowThreadProcessId(foreground,&fgPid);
        fgAllowed=(fgPid==config_.process&&RootOwner(foreground)==config_.root);
        cachedFg_=foreground;
        cachedFgAllowed_=fgAllowed;
    }
    if(!fgAllowed&&!(config_.persistentSession&&leftDown_&&IsGhostForRoot(foreground,config_.root))){
        if(config_.guideFeed&&guideActive_){guideActive_=false;guideCanvas_=nullptr;config_.guideFeed->Abort(now);}
        ++scopeRejected_;if(inScope_)ScopeBoundary(Boundary::ForegroundLost,now,!config_.persistentSession);return;
    }
    // While a modal dialog (e.g. Tool Settings / Preferences / Save As) disables CSP's
    // main window, do not accumulate unreclaimed UI moves into the persistent journal.
    if(config_.persistentSession&&!leftDown_&&foreground!=config_.root&&!IsWindowEnabled(config_.root)){
        if(config_.guideFeed&&guideActive_){guideActive_=false;guideCanvas_=nullptr;config_.guideFeed->Abort(now);}
        ++scopeRejected_;if(inScope_)ScopeBoundary(Boundary::ForegroundLost,now,false);return;
    }
    const bool needRects=!leftDown_;
    RECT scope=config_.screenScope;
    if(needRects){
        if(config_.persistentSession){
            const ULONGLONG tick=GetTickCount64();
            if(refreshCache||!cachedRectTick_||(tick-cachedRectTick_)>=50){
                RECT liveRoot{};
                if(GetWindowRect(config_.root,&liveRoot)&&liveRoot.left<liveRoot.right&&liveRoot.top<liveRoot.bottom)
                    cachedRootRect_=liveRoot;
                if(config_.hasExclusion&&config_.panel&&IsWindow(config_.panel)){
                    if(IsWindowVisible(config_.panel)){
                        RECT livePanel{};
                        if(GetWindowRect(config_.panel,&livePanel)&&livePanel.left<livePanel.right&&livePanel.top<livePanel.bottom)
                            cachedPanelRect_=livePanel;
                    }else{
                        cachedPanelRect_={};
                    }
                }
                cachedRectTick_=tick;
            }
            if(cachedRootRect_.left<cachedRootRect_.right&&cachedRootRect_.top<cachedRootRect_.bottom)
                scope=cachedRootRect_;
        }
        const bool inside=PtInRect(&scope,data.pt)!=FALSE;
        if(config_.hasExclusion){
            const bool panelVisible=!config_.persistentSession||!config_.panel||IsWindowVisible(config_.panel);
            if(panelVisible){
                RECT excl=config_.excludedScreen;
                if(config_.persistentSession&&cachedPanelRect_.left<cachedPanelRect_.right&&cachedPanelRect_.top<cachedPanelRect_.bottom)
                    excl=cachedPanelRect_;
                if(PtInRect(&excl,data.pt)){
                    // Entering our own control panel is not a drawing-context mutation.
                    // Retain the source boundary while allowing its normal OFF command to
                    // wait for an already-recorded UP to finish on the native owner.
                    ++scopeRejected_;if(inScope_)ScopeBoundary(Boundary::ScopeLeft,now,false);return;
                }
            }
        }
        if(!inside){++scopeRejected_;if(inScope_)ScopeBoundary(Boundary::ScopeLeft,now,!config_.persistentSession);return;}
    }
    RecordAdmitted(message,data,now);
    if(config_.guideFeed){
        if(config_.guideSuppressMouse&&config_.guideSuppressMouse(now)){
            if(guideActive_){
                guideActive_=false;guideCanvas_=nullptr;
                config_.guideFeed->Abort(now);
            }
        }else if(message==WM_LBUTTONDOWN){
            const bool modHeld=((GetAsyncKeyState(VK_CONTROL)|GetAsyncKeyState(VK_SHIFT)|GetAsyncKeyState(VK_MENU))&0x8000)!=0;
            const bool toolAllowed=!config_.guideToolAllowed||config_.guideToolAllowed();
            HWND canvas=(modHeld||!toolAllowed)?nullptr:ResolveCanvasHwnd(config_,data.pt);
            if(canvas){
                guideCanvas_=canvas;guideActive_=true;
                config_.guideFeed->Push({now,canvas,data.pt.x,data.pt.y,WM_LBUTTONDOWN});
            }else{
                guideActive_=false;guideCanvas_=nullptr;
                config_.guideFeed->Abort(now);
            }
        }else if(message==WM_MOUSEMOVE){
            if(guideActive_){
                if(config_.guideToolAllowed&&!config_.guideToolAllowed()){
                    guideActive_=false;guideCanvas_=nullptr;
                    config_.guideFeed->Abort(now);
                }else{
                    config_.guideFeed->Push({now,guideCanvas_,data.pt.x,data.pt.y,WM_MOUSEMOVE});
                }
            }
        }else if(message==WM_LBUTTONUP){
            if(guideActive_){
                config_.guideFeed->Push({now,guideCanvas_,data.pt.x,data.pt.y,WM_LBUTTONUP});
                guideActive_=false;guideCanvas_=nullptr;
            }
        }else if(message==WM_RBUTTONDOWN||message==WM_MBUTTONDOWN){
            if(guideActive_){guideActive_=false;guideCanvas_=nullptr;config_.guideFeed->Abort(now);}
        }
    }
}
void EarlyMouseCapture::CheckArchiveWindow(uint64_t now)noexcept{
    CheckArchiveWindowImpl(*config_.archive,now);
}
void EarlyMouseCapture::ObserveArchive(UINT message,const MSLLHOOKSTRUCT& data,uint64_t now)noexcept{
    auto& a=*config_.archive;if(!a.Open())return;
    // Position is not copied unless this is a verified exact canvas event in a stroke.
    if(message==WM_MOUSEMOVE&&!a.down)return;
    const HWND fg=CheckArchiveWindowImpl(a,now);if(!a.Open())return;
    if(fg!=a.root){
        if(message==WM_LBUTTONDOWN)a.Close(ArchiveStop::Focus,now);
        return;
    }
    const bool exact=PtInRect(&a.canvasRect,data.pt)&&WindowFromPoint(data.pt)==a.canvas;
    const bool ordinary=(data.dwExtraInfo&0xffffff00u)!=0xff515700u&&
        !((GetAsyncKeyState(VK_CONTROL)|GetAsyncKeyState(VK_SHIFT)|GetAsyncKeyState(VK_MENU))&0x8000);
    a.ScopedPacket(message,data,now,exact,ordinary);
}
void EarlyMouseCapture::SealPrimary(Boundary ending)noexcept{
    if(primarySealed_)return;primarySealed_=true;
    const auto writer=thread_.load();ScopeBoundary(ending,Qpc());journal_.Seal(writer);if(evidence_)evidence_->Seal(writer);
}
void EarlyMouseCapture::RecordAdmitted(UINT message,const MSLLHOOKSTRUCT& data,uint64_t now,decltype(&GetAsyncKeyState) keys,const MouseHitQuery* hitQuery)noexcept{
    inScope_=true;
    if(message==WM_LBUTTONDOWN)leftDown_=true;
    Packet packet{};packet.source=Source::MouseLowLevel;packet.session=config_.session;packet.context=config_.context;
    packet.observedQpc=now;packet.x=data.pt.x;packet.y=data.pt.y;packet.sourceTime=data.time;
    packet.message=message;packet.nativeFlags=data.flags;packet.mouseData=data.mouseData;packet.extraInfo=data.dwExtraInfo;
    packet.fields=ScreenPosition|SourceMilliseconds|KeyboardModifiers;
    packet.keyStates=((keys(VK_SHIFT)&0x8000)?MouseShift:0u)|((keys(VK_CONTROL)&0x8000)?MouseControl:0u)|((keys(VK_MENU)&0x8000)?MouseAlt:0u);
    if(message==WM_LBUTTONDOWN)ClassifyMouseDown(config_,data.pt,packet,hitQuery?*hitQuery:MouseHitQuery{});
    // No pressure, device identity, host coordinate transform or native state is
    // invented. The raw promotion signature and injected bits remain intact.
    Append(packet,thread_.load());++admitted_;
    cursor_.Publish({config_.session,config_.context,++cursorSequence_,now,data.pt.x,data.pt.y,true},thread_.load());
    if(message==WM_LBUTTONUP)leftDown_=false;
}
OutsideStroke EarlyMouseCapture::StrokeAtOutsideDown(const Packet& click)const noexcept{
    const auto& last=lastOutsideStroke_;
    if(!click.sequence || click.session!=config_.session || click.context!=config_.context ||
       last.clickSequence.load()!=click.sequence)return {};
    OutsideStroke value{click.session,click.context,last.downHit.load(),last.downSequence.load(),
                        last.upSequence.load(),click.sequence,last.downQpc.load(),last.upQpc.load(),last.clickQpc.load()};
    if(last.clickSequence.load()!=click.sequence || value.clickQpc!=click.observedQpc)return {};
    return value;
}

// One writer, after successful append. MOVEs carry no extra per-point storage.
// An interrupted gesture can re-arm only after another ordinary release.
void EarlyMouseCapture::TrackStroke(const Packet& p) noexcept{
    const bool ordered=p.sequence==previousSequence_+1 && p.observedQpc>=previousQpc_;
    previousSequence_=p.sequence;
    previousQpc_=p.observedQpc;
    if(!ordered || !p.observedQpc || !p.session || p.session!=config_.session ||
       !p.context || p.context!=config_.context || p.source!=Source::MouseLowLevel ||
       !(p.fields&KeyboardModifiers) || p.keyStates || (p.extraInfo&0xffffff00u)==0xff515700u){
        sourceStroke_={};
        releasedBeforeDown_=false;
        return;
    }
    if(p.message==WM_MOUSEMOVE)return;
    if(p.message==WM_LBUTTONUP){
        if(sourceStroke_.downSequence && !sourceStroke_.upSequence){
            sourceStroke_.upSequence=p.sequence;
            sourceStroke_.upQpc=p.observedQpc;
        }else sourceStroke_={};
        releasedBeforeDown_=true;
        return;
    }
    const bool down=p.message==WM_LBUTTONDOWN && (p.fields&MouseHitScope) && p.targetWindow;
    if(down && releasedBeforeDown_ && p.mouseHitScope==unsigned(MouseScope::NonCanvas) &&
       sourceStroke_.upSequence){
        auto& last=lastOutsideStroke_;
        last.clickSequence.store(0);
        last.downHit.store(sourceStroke_.downHit);
        last.downSequence.store(sourceStroke_.downSequence);
        last.upSequence.store(sourceStroke_.upSequence);
        last.downQpc.store(sourceStroke_.downQpc);
        last.upQpc.store(sourceStroke_.upQpc);
        last.clickQpc.store(p.observedQpc);
        last.clickSequence.store(p.sequence);
    }
    sourceStroke_={};
    if(down && releasedBeforeDown_ && p.mouseHitScope==unsigned(MouseScope::Canvas)){
        sourceStroke_.session=p.session;
        sourceStroke_.context=p.context;
        sourceStroke_.downHit=p.targetWindow;
        sourceStroke_.downSequence=p.sequence;
        sourceStroke_.downQpc=p.observedQpc;
    }
    releasedBeforeDown_=false;
}

bool EarlyMouseCapture::ObserveDelivery(const Packet& packet,bool stored)noexcept{
    if(config_.documentRoutePacket){
        // Also fail closed if a private direct-call fixture bypasses Start.
        // Neither route may temporarily remove the other's outside stop guard.
        if(config_.tabDelivery)return false;
        const bool defer=config_.documentRoutePacket(config_.documentRouteContext,packet,StrokeAtOutsideDown(packet),stored);
        return stored&&defer;
    }
    if(!config_.tabDelivery)return false;
    BrushLabTabDelivery::LiveInput live{};BrushLabTabDelivery::DownReceipt prior{};
    const bool needsLive=(packet.message==WM_LBUTTONDOWN&&(packet.fields&MouseHitScope)&&
                          packet.mouseHitScope==unsigned(MouseScope::NonCanvas))||
                         (packet.message==WM_LBUTTONUP&&config_.tabDelivery->ReadDown(prior));
    // Source MOVEs incur no additional Windows queries. All original packets
    // still reach the observer so invalid/stored-failure cases can cancel it.
    const bool known=needsLive&&config_.tabDeliveryLive&&config_.tabDeliveryLive(config_.tabDeliveryContext,packet,live);
    const auto decision=config_.tabDelivery->OnPacket(packet,known?&live:nullptr,StrokeAtOutsideDown(packet),stored);
    // This is solely an outside-hint decision, never permission to consume a
    // low-level callback. The owner must restore its stop guard before passing
    // an unknown/incomplete candidate DOWN to the native UI.
    return stored&&decision.deferOutsideHint;
}
bool EarlyMouseCapture::Append(Packet packet,uint64_t thread)noexcept{
    const bool stored=journal_.Append(packet,thread,&packet.sequence);
    const bool evidenceStored=!evidence_||evidence_->Append(packet,thread);
    if(config_.continuous&&stored)TrackStroke(packet);
    const bool defer=packet.source==Source::MouseLowLevel&&ObserveDelivery(packet,stored&&evidenceStored);
    if(!config_.continuous||!stored)return stored;
    if(packet.message==WM_MOUSEMOVE)return stored;
    if(packet.source==Source::MouseLowLevel&&(packet.fields&KeyboardModifiers)&&!packet.keyStates&&
       (packet.extraInfo&0xffffff00u)!=0xff515700u){
        if(packet.message==WM_LBUTTONUP&&gesture_==Gesture::CanvasDown){
            gesture_=Gesture::CanvasReleased;
            return stored;
        }
        if(packet.message==WM_LBUTTONDOWN&&(packet.fields&MouseHitScope)&&packet.targetWindow){
            const auto scope=static_cast<MouseScope>(packet.mouseHitScope);
            if(scope==MouseScope::Canvas){
                gesture_=Gesture::CanvasDown;
                return stored;
            }
            if(scope==MouseScope::NonCanvas&&gesture_==Gesture::CanvasReleased){
                const auto live=journal_.Status();
                if(!live.overflow){
                    if(defer)++deferredOutsideHints_;
                    else outsideDownEnd_.store(live.published,std::memory_order_release);
                }
            }
        }
    }
    gesture_=Gesture::Idle;
    return stored;
}
void EarlyMouseCapture::Loop()noexcept{
    const DWORD owner=GetCurrentThreadId();thread_=owner;
    // Elevate WH_MOUSE_LL collector thread priority so heavy multi-core CSP brush
    // rendering cannot preempt it for 20-36ms and cause Windows RIT mouse coalescing jumps.
    if(!SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_TIME_CRITICAL))
        SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_HIGHEST);
    journal_.BindWriter(owner);if(evidence_)evidence_->BindWriter(owner);cursor_.BindWriter(owner);current=this;
    const auto oldDpi=SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    cachedRootRect_=config_.screenScope;cachedPanelRect_=config_.excludedScreen;cachedRectTick_=0;cachedFg_=nullptr;cachedFgAllowed_=false;
    MSG message{};PeekMessageW(&message,nullptr,0,0,PM_NOREMOVE);
    deadlineTick_=config_.continuous?0:GetTickCount64()+config_.durationMs;
    HMODULE module=nullptr;
    // A failed unhook must never leave a callback into an unloaded module.
    // The independent plugin already follows process-lifetime module ownership.
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,reinterpret_cast<LPCWSTR>(&Hook),&module))error_=GetLastError();
    else{
        hook_=SetWindowsHookExW(WH_MOUSE_LL,Hook,module,0);
        if(!hook_)error_=GetLastError();
    }
    hookInstalled_=hook_!=nullptr;ready_=hook_!=nullptr;SetEvent(readyEvent_);
    Boundary ending=hook_?Boundary::Stopped:Boundary::CaptureFailure;
    while(hook_){
        heartbeat_=Qpc();
        const auto tick=GetTickCount64();
        if(!cachedRectTick_||(tick-cachedRectTick_)>=50){cachedFg_=nullptr;cachedFgAllowed_=false;}
        if(config_.archive)CheckArchiveWindow(heartbeat_.load());
        if(primaryStopEvent_&&WaitForSingleObject(primaryStopEvent_,0)==WAIT_OBJECT_0){
            SealPrimary(Boundary::Stopped);
            if(!config_.archive->Tail())break;
        }
        if(!config_.continuous&&tick>=deadlineTick_){ending=Boundary::Deadline;break;}
        const DWORD timeout=config_.continuous?50:static_cast<DWORD>((std::min)(deadlineTick_-tick,ULONGLONG(50)));
        HANDLE waits[]={stopEvent_,primaryStopEvent_};const DWORD n=primaryStopEvent_&&!primarySealed_?2u:1u;
        const DWORD wait=MsgWaitForMultipleObjectsEx(n,waits,timeout,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        if(wait==WAIT_OBJECT_0)break;
        if(n==2&&wait==WAIT_OBJECT_0+1)continue;
        if(wait==WAIT_FAILED){error_=GetLastError();ending=Boundary::CaptureFailure;break;}
        while(PeekMessageW(&message,nullptr,0,0,PM_REMOVE)){
            if(message.message==WM_QUIT){SetEvent(stopEvent_);break;}
            TranslateMessage(&message);DispatchMessageW(&message);
            if(WaitForSingleObject(stopEvent_,0)==WAIT_OBJECT_0||(!config_.continuous&&GetTickCount64()>=deadlineTick_))break;
            if(primaryStopEvent_&&WaitForSingleObject(primaryStopEvent_,0)==WAIT_OBJECT_0){
                if(!primarySealed_)break;
                config_.archive->CheckDeadline(Qpc());if(!config_.archive->Tail())break;
            }
        }
    }
    if(hook_){unhookSucceeded_=UnhookWindowsHookEx(hook_)!=FALSE;if(!unhookSucceeded_.load()&&!error_.load())error_=GetLastError();hook_=nullptr;}
    if(deadlineReached_)ending=Boundary::Deadline;
    hookInstalled_=false;SealPrimary(ending);
    if(config_.archive)config_.archive->Close(error_.load()?ArchiveStop::CaptureError:ArchiveStop::PrimaryEnded,Qpc());
    current=nullptr;
    if(oldDpi)SetThreadDpiAwarenessContext(oldDpi);if(module)FreeLibrary(module);stopped_=true;
}
MouseStatus EarlyMouseCapture::Status()const noexcept{
    MouseStatus status{thread_.load(),error_.load(),ready_.load(),stopped_.load(),hookInstalled_.load(),unhookSucceeded_.load(),
        callbacks_.load(),forwarded_.load(),admitted_.load(),scopeRejected_.load(),badPointer_.load(),
        maximumOwnTicks_.load(),heartbeat_.load(),journal_.Status()};
    status.evidence=EvidenceRecords().Status();status.evidenceTruncated=status.evidence.overflow!=0;
    status.deferredOutsideHints=deferredOutsideHints_.load();
    status.boundaryReason=boundaryReason_.load(std::memory_order_acquire);
    if(status.boundaryReason!=Boundary::None){status.boundaryQpc=boundaryQpc_;status.boundaryPublished=boundaryPublished_;status.boundaryReleased=boundaryReleased_;}
    return status;
}
}
