#include "InputTrace.h"
#include "LiveCanvasGuide.h"
#include "CanvasInteraction.h"
#include "WindowScope.h"
#include "EarlyMouseCapture.h"
#include "PenHistoryCapture.h"
#include "CursorResource.h"
#include "TabWindowExperiment.h"
#include "DocumentWindow.h"
#include <windowsx.h>
#include <atomic>
#include <memory>
#include <cstdio>
#include <cwchar>
#include <algorithm>

namespace BrushLabInputTrace {namespace {
using namespace BrushLabInput;
constexpr unsigned MaxSessions=16,HostCapacity=65536,ResourceCapacity=8,PollCapacity=2048;
int64_t Now()noexcept{LARGE_INTEGER value{};QueryPerformanceCounter(&value);return value.QuadPart;}
struct ErrorScope {DWORD saved=GetLastError();~ErrorScope(){SetLastError(saved);}};
struct HostEvent {
    uint64_t sequence=0,id=0,window=0,wparam=0,lparam=0,extra=0;
    int64_t qpc=0,result=0;DWORD thread=0,message=0,time=0;LONG x=0,y=0;
    unsigned kind=0,completed=0;
};
struct CursorEntry {uintptr_t original=0;HICON owned=nullptr;int64_t qpc=0;uint32_t caller=0;unsigned source=0;};
struct CursorPoll {int64_t qpc=0;uint64_t handle=0,earlySequence=0,earlyQpc=0;LONG x=0,y=0,earlyX=0,earlyY=0;DWORD flags=0;unsigned scoped=0;};
// A fact observed by the owner after WAIT_OBJECT_0, not a worker's promise
// before returning. Both publication and queries are under startLock.
struct WorkerExitReceipt {
    uint64_t session=0,creation=0,observedQpc=0;
    HWND root=nullptr,panel=nullptr;DWORD owner=0;
};
struct Session {
    Configuration config{};uint64_t serial=0;HANDLE worker=nullptr;
    WorkerExitReceipt workerExit{};DWORD workerHandleError=0;bool workerNeverStarted=false;
    std::atomic<Phase> phase{Phase::Preparing};std::atomic<bool> stop{false};
    std::atomic<DWORD> error{0};std::atomic<int64_t> begin{0},deadline{0};int64_t frequency=0,detached=0;
    std::atomic<uint64_t> earlyCount{0},removedCount{0},dispatchCount{0},penCount{0},hostOverflow{0},penFailures{0},resourceFailures{0},cursorCalls{0};
    std::atomic<uint64_t> hostPublished{0},resourcePublished{0},resourceBusy{0},ownCursorMaxTicks{0};
    std::atomic<uint64_t> tipDisplayReplaced{0},tipModeChanges{0};
    std::atomic<int64_t> tipFirstReplace{0},tipLastReplace{0},tipLastModeChange{0};
    std::atomic<bool> tipModeInitial{false},tipModeLastObserved{false};
    std::atomic<uint64_t> released{0},buffered{0};std::atomic<bool> evidenceTruncated{false};
    std::atomic<uint64_t> sourceJournalOverflow{0};
    uint64_t mouseLeases=0,acknowledged=0,pollSkipped=0;
    // Owner thread only. The release remains pending across nested UI dispatches.
    uint64_t releaseScope=0,releaseSequence=0,releaseEpoch=0,releaseReturned=0;
    std::atomic<uint64_t> contextEpoch{1}; // Observed boundary counter, not document generation.
    std::atomic<unsigned> fenceState{0};BoundaryInfo boundary{};
    std::atomic<bool> diagnosticTruncated{false};
    uint64_t suffixBegin=0,suffixEnd=0;bool suffixSaved=false,preserveBuffers=false;
    OutsideStroke stoppedStroke{}; // owner under a read lease, worker after detach/drain
    std::unique_ptr<EarlyMouseCapture> mouse;std::unique_ptr<Journal> pen;
    std::unique_ptr<PenHistoryCapture> penReader;std::unique_ptr<HostEvent[]> events;
    std::unique_ptr<CursorPoll[]> polls;unsigned pollCount=0;
    // Written only by the trace worker. The final input archive has its own completion check.
    int64_t prepareStarted=0,prepareFinished=0,observerWriteStarted=0,observerWriteFinished=0;
    bool observerWriteOk=false,observerFilesDuringHold=false;
    uint64_t eventAttempted=0,messageToken=0,dispatchToken=0;
    SRWLOCK resourceLock=SRWLOCK_INIT;CursorEntry resources[ResourceCapacity]{};
    wchar_t path[1300]{};
    CanvasMouseArchive archive;
    BrushLabGuide::Observation guideScope{};
    BrushLabGuide::ConsumeProgress guideProgress{};
    std::unique_ptr<BrushLabGuide::GuideFeed> guideFeed;
    std::unique_ptr<BrushLabGuide::GuideFeed> penGuideFeed;
    // Owner-thread only: live PT_PEN stroke tracking for persistentSession high-speed guide + ACK
    uint32_t activePenPointerId=0;
    HWND activePenCanvas=nullptr;
    uint64_t activePenDownQpc=0,activePenLastQpc=0;
    std::atomic<bool> penStrokeActive{false};
    ArchivePoint savedHeldUp{}; // terminal packet copied after successful serialization; never submitted
    CaptureEnd captureEnd{};std::atomic<bool> captureEndPublished{false};
    CollectorTermination collectorEnd{};std::atomic<bool> collectorEndPublished{false};
};
std::atomic<Session*> current{nullptr},latest{nullptr};
std::atomic<uint64_t> borrowers{0};Session* retained[MaxSessions]{};unsigned sessionCount=0;uint64_t nextSerial=0;
std::atomic<BoundaryPolicy> boundaryPolicy{nullptr};
std::atomic<VramSyncQueryFn> vramSyncQuery{nullptr};
std::atomic<PenStrokeEndFn> penStrokeEndCallback{nullptr};
std::atomic<GuideToolAllowedFn> guideToolAllowedCallback{nullptr};
std::atomic<GuideSuppressMouseFn> guideSuppressMouseCallback{nullptr};
std::atomic<ExternalPenActiveFn> externalPenActiveCallback{nullptr};
std::atomic<bool> guideVisible{true};
SRWLOCK startLock=SRWLOCK_INIT;
Session* FindRetained(uint64_t serial)noexcept{
    if(!serial)return nullptr;
    for(unsigned i=0;i<MaxSessions;++i)if(retained[i]&&retained[i]->serial==serial)return retained[i];
    return nullptr;
}
bool WorkerExitMatches(const Session& s)noexcept{
    const auto& r=s.workerExit;
    return r.observedQpc&&r.session&&r.creation&&r.root&&r.panel&&r.owner&&
        r.session==s.serial&&r.creation==s.config.creation&&r.root==s.config.root&&
        r.panel==s.config.panel&&r.owner==s.config.owner;
}
bool WorkerReturned(const Session& s)noexcept{
    // An extant handle must still pass its actual wait; a receipt never masks
    // a failed wait or a different live handle. Null alone proves nothing.
    return s.worker?WaitForSingleObject(s.worker,0)==WAIT_OBJECT_0:WorkerExitMatches(s);
}
bool RememberWorkerExit(Session& s)noexcept{
    // Called only after the existing successful wait, before closing the handle.
    if(s.config.owner!=GetCurrentThreadId())return false;
    if(s.workerExit.observedQpc)return WorkerExitMatches(s);
    if(!s.serial||!s.config.creation||!s.config.root||!s.config.panel||
       !s.config.owner)return false;
    const auto observed=Now();if(observed<=0)return false;
    s.workerExit={s.serial,s.config.creation,static_cast<uint64_t>(observed),
                  s.config.root,s.config.panel,s.config.owner};return true;
}
// Mode transitions are rare and use this small lock only to make publication's
// initial mode sample atomic with transitions. Per-frame display never locks it.
SRWLOCK tipModeLock=SRWLOCK_INIT;bool tipMode=false;
constexpr unsigned DispatchDepthLimit=32;
struct DispatchFrame {MSG message{};Session* session=nullptr;uint64_t scope=0,extra=0;int64_t began=0;};
thread_local DispatchFrame dispatchFrames[DispatchDepthLimit]{};
thread_local unsigned dispatchDepth=0;thread_local uint64_t dispatchSerial=0;
struct Borrow {
    Session* s=nullptr;
    Borrow()noexcept{
        if(!current.load(std::memory_order_seq_cst))return;
        borrowers.fetch_add(1,std::memory_order_seq_cst);s=current.load(std::memory_order_seq_cst);
        if(!s||s->stop.load(std::memory_order_seq_cst)){s=nullptr;borrowers.fetch_sub(1,std::memory_order_seq_cst);}
    }
    ~Borrow(){if(s)borrowers.fetch_sub(1,std::memory_order_seq_cst);}
    Session* Detach()noexcept{auto p=s;s=nullptr;return p;}
};
void Publish(Session& s)noexcept{
    AcquireSRWLockExclusive(&tipModeLock);
    s.tipModeInitial=tipMode;s.tipModeLastObserved=tipMode;
    current.store(&s,std::memory_order_seq_cst);
    ReleaseSRWLockExclusive(&tipModeLock);
}
bool SourceOpen(const Session& s,int64_t now)noexcept{return !s.stop.load()&&(s.config.continuous||now<s.deadline.load());}
void UpdateMouseSummary(Session& s,const MouseStatus& status)noexcept{
    s.earlyCount=status.admitted;s.released=status.journal.released;s.sourceJournalOverflow=status.journal.overflow;
    s.buffered=status.journal.published-status.journal.begin;s.evidenceTruncated=status.evidenceTruncated;
}
bool CopyMessage(const MSG* source,MSG& output)noexcept{
    if(!source)return false;__try{output=*source;return true;}__except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool Relevant(UINT m)noexcept{return (m>=WM_MOUSEMOVE&&m<=WM_MOUSEHWHEEL)||m==WM_INPUT||
    m==WM_POINTERDOWN||m==WM_POINTERUP||m==WM_POINTERUPDATE||m==WM_POINTERCAPTURECHANGED||m==WM_CAPTURECHANGED||m==WM_CANCELMODE;}
bool Admit(const Session& s,const MSG& m)noexcept{
    if(GetCurrentThreadId()!=s.config.owner||!m.hwnd||!Relevant(m.message)||m.hwnd==s.config.panel||IsChild(s.config.panel,m.hwnd))return false;
    DWORD process=0;
    return GetWindowThreadProcessId(m.hwnd,&process)==s.config.owner&&process==GetCurrentProcessId()&&RootOwner(m.hwnd)==s.config.root;
}
bool ContextBoundary(const Session& s,const MSG& m)noexcept{
    switch(m.message){
    case WM_KEYDOWN:case WM_KEYUP:case WM_SYSKEYDOWN:case WM_SYSKEYUP:
    case WM_COMMAND:case WM_NOTIFY:case WM_CANCELMODE:case WM_CAPTURECHANGED:
    case WM_ACTIVATE:case WM_ACTIVATEAPP:case WM_SIZE:case WM_MOVE:case WM_DPICHANGED:break;
    default:return false;
    }
    if(GetCurrentThreadId()!=s.config.owner||!m.hwnd)return false;DWORD process=0;
    return GetWindowThreadProcessId(m.hwnd,&process)==s.config.owner&&process==GetCurrentProcessId()&&RootOwner(m.hwnd)==s.config.root;
}
BoundaryCause OwnerCause(const Session& s,HWND window,UINT message)noexcept{
    switch(message){
    case WM_KEYDOWN:case WM_KEYUP:case WM_SYSKEYDOWN:case WM_SYSKEYUP:return BoundaryCause::Keyboard;
    case WM_COMMAND:case WM_SYSCOMMAND:case WM_UNDO:return BoundaryCause::Command;
    case WM_CANCELMODE:return BoundaryCause::Cancel;
    case WM_CAPTURECHANGED:return BoundaryCause::Capture;
    case WM_POINTERCAPTURECHANGED:return BoundaryCause::Pointer;
    case WM_ACTIVATE:case WM_ACTIVATEAPP:case WM_KILLFOCUS:return BoundaryCause::Focus;
    case WM_SIZE:case WM_MOVE:case WM_DPICHANGED:case WM_WINDOWPOSCHANGING:case WM_WINDOWPOSCHANGED:
        return window==s.config.root?BoundaryCause::Geometry:BoundaryCause::None;
    case WM_CLOSE:case WM_DESTROY:case WM_NCDESTROY:
        return window==s.config.root?BoundaryCause::Lifetime:BoundaryCause::None;
    default:return BoundaryCause::None; // WM_NOTIFY is not semantically uniform.
    }
}
bool ApplyFence(Session& s,BoundaryInfo info)noexcept{
    if(!s.config.continuous)return false;
    unsigned expected=0;if(!s.fenceState.compare_exchange_strong(expected,1,std::memory_order_acq_rel))return true;
    if(info.window==s.config.root&&info.origin!=BoundaryOrigin::Source&&GetCurrentThreadId()==s.config.owner&&
       (info.message==WM_WINDOWPOSCHANGING||info.message==WM_WINDOWPOSCHANGED))
        info.windowPosition=BrushLabWindowPositionEvidence::Capture(s.config.root,info.message,info.lParam,s.config.rootScreen);
    BrushLabTabWindow::Cancel(BrushLabTabDelivery::Reason::Scope);
    BrushLabDocumentWindow::Cancel(BrushLabTabDelivery::Reason::Scope);
    info.epoch=s.contextEpoch.fetch_add(1,std::memory_order_acq_rel)+1;
    s.boundary=info;s.fenceState.store(2,std::memory_order_release);
    s.stop.store(true,std::memory_order_seq_cst);Session* active=&s;
    current.compare_exchange_strong(active,nullptr,std::memory_order_seq_cst);
    if(s.mouse)s.mouse->RequestPrimaryStop();return true;
}
void SourceFence(Session& s,const MouseStatus& status)noexcept{
    if(!s.config.continuous||status.boundaryReason==Boundary::None||status.boundaryReason==Boundary::Stopped)return;
    BoundaryInfo info{};info.origin=BoundaryOrigin::Source;info.window=s.config.root;info.message=static_cast<UINT>(status.boundaryReason);
    info.qpc=status.boundaryQpc;info.published=status.boundaryPublished;info.released=status.boundaryReleased;
    switch(status.boundaryReason){
    case Boundary::ForegroundLost:info.cause=BoundaryCause::SourceForegroundLost;break;
    case Boundary::ScopeLeft:info.cause=BoundaryCause::SourceScopeLeft;break;
    case Boundary::CaptureFailure:info.cause=BoundaryCause::SourceCaptureFailure;break;
    case Boundary::Deadline:info.cause=BoundaryCause::SourceDeadline;break;
    default:return;
    }
    ApplyFence(s,info);
}
void Append(Session& s,const MSG& m,unsigned kind,uint64_t id,int64_t time,bool completed=false,LRESULT result=0)noexcept{
    const auto serial=++s.eventAttempted,at=s.hostPublished.load(std::memory_order_relaxed);
    if(at==HostCapacity){++s.hostOverflow;s.diagnosticTruncated=true;return;}
    HostEvent e{};e.sequence=serial;e.id=id;e.window=reinterpret_cast<uintptr_t>(m.hwnd);e.wparam=m.wParam;e.lparam=static_cast<uint64_t>(m.lParam);
    e.extra=static_cast<uint64_t>(GetMessageExtraInfo());e.qpc=time;e.result=result;e.thread=GetCurrentThreadId();
    e.message=m.message;e.time=m.time;e.x=m.pt.x;e.y=m.pt.y;e.kind=kind;e.completed=completed?1u:0u;
    s.events[static_cast<size_t>(at)]=e;s.hostPublished.store(at+1,std::memory_order_release);
}
bool CursorScope(const Session& s,POINT point)noexcept{
    DWORD process=0;const auto foreground=GetForegroundWindow();GetWindowThreadProcessId(foreground,&process);
    const bool panelVisible=!s.config.persistentSession||!s.config.panel||IsWindowVisible(s.config.panel);
    return process==GetCurrentProcessId()&&RootOwner(foreground)==s.config.root&&PtInRect(&s.config.rootScreen,point)&&(!panelVisible||!PtInRect(&s.config.panelScreen,point));
}
void TakeCursor(Session& s,HCURSOR handle,unsigned source,uint32_t caller)noexcept{
    if(!handle)return;
    if(!TryAcquireSRWLockExclusive(&s.resourceLock)){++s.resourceBusy;return;}
    const auto n=s.resourcePublished.load();
    for(unsigned i=0;i<n;++i)if(s.resources[i].original==reinterpret_cast<uintptr_t>(handle)){ReleaseSRWLockExclusive(&s.resourceLock);return;}
    if(n==ResourceCapacity){++s.resourceFailures;ReleaseSRWLockExclusive(&s.resourceLock);return;}
    const auto start=Now();const auto copy=CopyIcon(handle);const auto elapsed=static_cast<uint64_t>(Now()-start);
    auto old=s.ownCursorMaxTicks.load();while(old<elapsed&&!s.ownCursorMaxTicks.compare_exchange_weak(old,elapsed)){}
    if(copy){s.resources[n]={reinterpret_cast<uintptr_t>(handle),copy,start,caller,source};s.resourcePublished.store(n+1,std::memory_order_release);}
    else ++s.resourceFailures;
    ReleaseSRWLockExclusive(&s.resourceLock);
}
bool EndFile(FILE* f)noexcept{const bool ok=!ferror(f);return fclose(f)==0&&ok;}
FILE* File(Session& s,const wchar_t* name)noexcept{wchar_t path[1600]{};swprintf_s(path,L"%s\\%s",s.path,name);FILE* f=nullptr;if(_wfopen_s(&f,path,L"wx"))return nullptr;return f;}
bool WriteJournalRows(FILE* f,const Journal& log,uint64_t first,uint64_t end)noexcept{
    fprintf(f,"sequence,session,context,source,qpc,time,message,x,y,fields,pressure,tilt_x,tilt_y,rotation,native_flags,mouse_data,extra,device,target,pointer,frame,native_qpc,raw_x,raw_y,himetric_x,himetric_y,raw_himetric_x,raw_himetric_y,input_data,pen_flags,pen_mask,key_states,button_change,history_count,mouse_hit_scope\n");
    for(uint64_t i=first;i<end;++i){Packet p{};if(!log.Read(i,p)){fclose(f);return false;}
        fprintf(f,"%llu,%llu,%llu,%u,%llu,%u,%u,%d,%d,%u,%u,%d,%d,%u,%u,%u,%llu,%llu,%llu,%u,%u,%llu,%d,%d,%d,%d,%d,%d,%d,%u,%u,%u,%u,%u,%u\n",
            p.sequence,p.session,p.context,static_cast<unsigned>(p.source),p.observedQpc,p.sourceTime,p.message,p.x,p.y,p.fields,p.pressure,p.tiltX,p.tiltY,p.rotation,p.nativeFlags,p.mouseData,p.extraInfo,p.device,p.targetWindow,p.pointerId,p.frameId,p.nativePerformanceCount,p.rawX,p.rawY,p.himetricX,p.himetricY,p.rawHimetricX,p.rawHimetricY,p.inputData,p.penFlags,p.penMask,p.keyStates,p.buttonChange,p.historyCount,p.mouseHitScope);
    }return EndFile(f);
}
bool WriteJournalRange(Session& s,const Journal& log,const wchar_t* name,uint64_t first,uint64_t end)noexcept{
    auto f=File(s,name);
    return f && WriteJournalRows(f,log,first,end);
}
bool WriteJournal(Session& s,const Journal& log,const wchar_t* name)noexcept{
    const auto range=log.Status();return WriteJournalRange(s,log,name,range.begin,range.published);
}
bool WriteRetainedSuffix(Session& s,const wchar_t* name)noexcept{
    // Producer shutdown and all owner leases precede this control-only read.
    // Saving the immutable retained range never acknowledges its points.
    if(borrowers.load(std::memory_order_seq_cst)||!s.mouse)return false;
    const auto range=s.mouse->Records().Status();if(!range.sealed)return false;
    s.suffixBegin=range.begin;s.suffixEnd=range.published;
    s.suffixSaved=WriteJournalRange(s,s.mouse->Records(),name,s.suffixBegin,s.suffixEnd);return s.suffixSaved;
}
bool SaveCanvasArchive(Session& s)noexcept{
    auto& a=s.archive;if(!s.config.canvasArchive)return true;
    // A UI owner may have claimed the first-cause slot while being preempted
    // immediately before publishing its QPC. Only this detached worker waits.
    for(unsigned n=0;n<200&&!a.stopQpc.load(std::memory_order_acquire);++n)Sleep(1);
    if(!a.stopQpc.load(std::memory_order_acquire))return false;
    auto csv=File(s,L"mouse-canvas-archive.csv");if(!csv)return false;
    fprintf(csv,"sequence,qpc,source_time,message,screen_x,screen_y,low_level_flags,extra_info\n");
    const auto cutoff=a.stopQpc.load(),tail=a.activatedQpc.load();
    const auto held=a.HeldMode()?a.heldStart.load():0;
    const auto reason=a.reason.load();
    const auto upEnd=(reason==ArchiveStop::HeldGestureUp||reason==ArchiveStop::InitialPressUp)?a.heldEndCount.load():0;
    const auto total=a.count.load();size_t kept=0,complete=0,after=0,afterMiss=0;bool open=false;
    for(;kept<total;++kept){
        const auto& p=a.points[kept];
        if(upEnd){if(kept>=upEnd||p.qpc>cutoff)break;}
        else if(cutoff&&p.qpc>=cutoff)break;
        fprintf(csv,"%llu,%llu,%lu,%lu,%ld,%ld,%lu,%llu\n",static_cast<uint64_t>(kept+1),p.qpc,p.sourceTime,p.message,p.x,p.y,p.flags,p.extra);
        if(p.message==WM_LBUTTONDOWN)open=true;
        if(p.message==WM_LBUTTONUP){open=false;++complete;}
        if(tail&&p.qpc>tail)++after;
        if(held&&p.qpc>held)++afterMiss;
    }
    if(!EndFile(csv))return false;
    a.progress.store(CanvasMouseArchive::Progress(kept,complete,open),std::memory_order_release);
    const auto meta=File(s,L"mouse-canvas-archive.json");if(!meta)return false;
    fprintf(meta,"{\"schema\":\"csp-scoped-mouse-archive-r104\",\"pid\":%lu,\"creation_filetime\":\"%llu\",\"session\":%llu,\"dll_sha256\":\"%s\",\"canvas_hwnd\":\"%llu\",\"root_hwnd\":\"%llu\",\"canvas_rect\":[%ld,%ld,%ld,%ld],",
        GetCurrentProcessId(),s.config.creation,s.serial,s.config.dllSha,UINT_PTR(a.canvas),UINT_PTR(a.root),a.canvasRect.left,a.canvasRect.top,a.canvasRect.right,a.canvasRect.bottom);
    fprintf(meta,"\"source\":\"existing_windows_low_level_mouse_callback\",\"configured_qpc\":%llu,\"source_tap_ready_qpc\":%lld,\"frequency\":%lld,\"native_admission_stop_qpc\":%lld,\"reason23_qpc\":%llu,\"reason23_source_up_sequence\":%llu,\"stop_qpc\":%llu,\"stop_reason\":%u,\"points\":%llu,\"points_after_reason23\":%llu,\"completed_strokes\":%llu,\"open_stroke\":%s,\"cutoff_excluded\":%llu,\"capacity\":%llu,\"tail_limit_ms\":15000,",
        a.configuredQpc,s.begin.load(),s.frequency,s.detached,tail,a.releaseSequence.load(),cutoff,unsigned(a.reason.load()),
        uint64_t(kept),uint64_t(after),uint64_t(complete),open?"true":"false",uint64_t(total-kept),uint64_t(a.capacity));
    fprintf(meta,"\"primary_detach_qpc\":%lld,\"native_admission_stop_qpc_semantics\":\"primary_worker_detach\",\"reason23_qpc_semantics\":\"archive_transition_in_outer_source_up_after_first_nested_observation\",",s.detached);
    const bool includedHeldUp=upEnd&&kept==upEnd&&kept&&a.points[kept-1].message==WM_LBUTTONUP&&a.points[kept-1].qpc==cutoff;
    fprintf(meta,"\"reason4_at_initial_press\":%s,",held&&a.heldAtInitialPress.load()?"true":"false");
    fprintf(meta,"\"reason4_qpc\":%llu,\"reason4_source_down_sequence\":%llu,\"points_after_reason4\":%llu,\"reason4_tail_limit_ms\":%u,\"reason4_terminal_up_included\":%s,",
        held,held?a.heldDownSequence.load():0,uint64_t(afterMiss),1000u*CanvasMouseArchive::HeldLimitSeconds,
        includedHeldUp?"true":"false");
    fprintf(meta,"\"same_subscription\":true,\"native_replay\":false,\"native_ack\":false,\"drawing_completion_proven\":false,\"document_tool_layer_identity_proven\":false,\"hardware_mouse_proven\":false}\n");
    const bool ok=EndFile(meta);
    if(ok){
        if(includedHeldUp&&reason==ArchiveStop::HeldGestureUp)s.savedHeldUp=a.points[kept-1];
        a.points.reset(); // capture thread joined and all primary leases returned before Save
    }
    a.saved.store(ok,std::memory_order_release);return ok;
}
void WriteObserverFiles(Session& s)noexcept{
    s.observerWriteStarted=Now();
    bool ok=true;
    if(auto f=File(s,L"host-messages.csv")){
        fprintf(f,"sequence,kind,id,qpc,thread,window,message,wparam,lparam,time,x,y,extra,result,completed\n");
        for(uint64_t i=0;i<s.hostPublished.load();++i){const auto& e=s.events[static_cast<size_t>(i)];
            fprintf(f,"%llu,%u,%llu,%lld,%lu,%llu,%lu,%llu,%llu,%lu,%ld,%ld,%llu,%lld,%u\n",e.sequence,e.kind,e.id,e.qpc,e.thread,e.window,e.message,e.wparam,e.lparam,e.time,e.x,e.y,e.extra,e.result,e.completed);}
        ok=EndFile(f)&&ok;
    }else ok=false;
    if(auto f=File(s,L"cursor-polls.csv")){
        fprintf(f,"qpc,scoped,flags,handle,x,y,early_sequence,early_qpc,early_x,early_y\n");
        for(unsigned i=0;i<s.pollCount;++i){const auto& p=s.polls[i];fprintf(f,"%lld,%u,%lu,%llu,%ld,%ld,%llu,%llu,%ld,%ld\n",p.qpc,p.scoped,p.flags,p.handle,p.x,p.y,p.earlySequence,p.earlyQpc,p.earlyX,p.earlyY);}
        ok=EndFile(f)&&ok;
    }else ok=false;
    auto resources=File(s,L"cursor-resources.json");if(!resources)ok=false;
    if(resources)fprintf(resources,"{\"sample_once_per_handle\":true,\"handle_reuse_not_tracked\":true,\"animation_frame\":0,\"resources\":[");
    for(unsigned i=0;i<s.resourcePublished.load();++i){auto& entry=s.resources[i];
        BrushLabCursorResource::Sample image;
        try{image=BrushLabCursorResource::Inspect(entry.owned);}
        catch(const std::bad_alloc&){image.error=ERROR_NOT_ENOUGH_MEMORY;ok=false;}
        catch(...){image.error=ERROR_GEN_FAILURE;ok=false;}
        bool saved=false;
        if(image.valid){wchar_t first[1600]{},second[1600]{};swprintf_s(first,L"%s\\cursor-%u-black.bmp",s.path,i);swprintf_s(second,L"%s\\cursor-%u-white.bmp",s.path,i);
            saved=BrushLabCursorResource::SaveBmp(first,image.black)&&BrushLabCursorResource::SaveBmp(second,image.white);ok=saved&&ok;}
        if(resources)fprintf(resources,"%s{\"slot\":%u,\"original_handle\":\"%llu\",\"qpc\":%lld,\"source\":%u,\"caller_rva\":%u,\"valid\":%s,\"error\":%lu,\"width\":%u,\"height\":%u,\"hotspot_x\":%u,\"hotspot_y\":%u,\"monochrome\":%s,\"icon\":%s,\"changed_black\":%llu,\"changed_white\":%llu,\"transparent_both\":%s,\"saved\":%s}",
            i?",":"",i,static_cast<unsigned long long>(entry.original),entry.qpc,entry.source,entry.caller,image.valid?"true":"false",image.error,image.width,image.height,image.hotspotX,image.hotspotY,image.monochrome?"true":"false",image.icon?"true":"false",image.changedOnBlack,image.changedOnWhite,image.transparentOnBoth?"true":"false",saved?"true":"false");
    }
    if(resources){fprintf(resources,"]}\n");ok=EndFile(resources)&&ok;}
    s.observerWriteOk=ok;
    s.observerWriteFinished=Now();
}
// The caller has either an owner lease or a stopped writer. The diagnostic
// prefix can still contain the original DOWN after the live journal reclaims it.
OutsideStroke SourceOfOutsideClick(Session& s, const Packet& click) noexcept {
    auto& live=s.mouse->Records();
    auto& prefix=s.mouse->EvidenceRecords();
    if (live.Status().overflow) return {};
    const auto tracked=s.mouse->StrokeAtOutsideDown(click);
    if(tracked.downSequence)return tracked;
    return StrokeBeforeOutsideDown(click,[&](uint64_t index,Packet& p) {
        return live.Read(index,p) || prefix.Read(index,p);
    });
}
struct SavedStrokeSuffix {
    uint64_t first=0, last=0, points=0;
    bool saved=false;
    const char* state="no_identified_stop";
};

// Runs on the saving worker after writer shutdown and owner lease release.
// "Released" is the journal acknowledgement, not a host pixel-commit count.
bool SaveOutsideStrokeSuffix(Session& s,const OutsideStroke& stroke,SavedStrokeSuffix& out) noexcept {
    if(!stroke.downSequence)return true;
    const auto& journal=s.mouse->Records();
    const auto range=journal.Status();
    if(!range.sealed || borrowers.load(std::memory_order_seq_cst) || range.overflow ||
       range.wrongWriter || range.afterSeal || stroke.session!=s.serial ||
       stroke.downSequence>=stroke.upSequence || stroke.upSequence>=stroke.clickSequence ||
       stroke.clickSequence>range.published){
        out.state="incomplete_source";
        return true;
    }
    if(range.released>=stroke.upSequence){
        out.state="acknowledged_through_up";
        return true;
    }
    const uint64_t first=(std::max)(stroke.downSequence,range.released+1);
    uint64_t prior=stroke.downQpc;
    for(uint64_t sequence=first;sequence<=stroke.upSequence;++sequence){
        Packet p{};
        const UINT message=sequence==stroke.downSequence ? WM_LBUTTONDOWN :
                           sequence==stroke.upSequence ? WM_LBUTTONUP : WM_MOUSEMOVE;
        if(!journal.Read(sequence-1,p) || p.sequence!=sequence || p.session!=stroke.session ||
           p.context!=stroke.context || p.source!=Source::MouseLowLevel || p.message!=message ||
           !p.observedQpc || p.observedQpc<prior || p.observedQpc>stroke.upQpc ||
           !(p.fields&KeyboardModifiers) || p.keyStates || (p.extraInfo&0xffffff00u)==0xff515700u ||
           (message==WM_LBUTTONDOWN && (p.observedQpc!=stroke.downQpc || p.targetWindow!=stroke.downHit ||
              !(p.fields&MouseHitScope) || p.mouseHitScope!=unsigned(MouseScope::Canvas))) ||
           (message==WM_LBUTTONUP && p.observedQpc!=stroke.upQpc)){
            out.state="incomplete_source";
            return true;
        }
        prior=p.observedQpc;
    }
    // Validate first, then publish a fully closed CSV under its final name.
    constexpr auto temp=L"unacknowledged-stroke.partial";
    wchar_t from[1600]{},to[1600]{};
    swprintf_s(from,L"%s\\%s",s.path,temp);
    swprintf_s(to,L"%s\\unacknowledged-stroke.csv",s.path);
    out.state="write_failed";
    auto file=File(s,temp); // exclusive creation; collisions belong to another attempt
    if(!file)return false;
    if(!WriteJournalRows(file,journal,first-1,stroke.upSequence) || !MoveFileW(from,to)){
        DeleteFileW(from);
        return false;
    }
    out.first=first;
    out.last=stroke.upSequence;
    out.points=out.last-first+1;
    out.saved=true;
    out.state="saved";
    return true;
}
bool Save(Session& s) {
    bool ok=WriteJournal(s,s.mouse->EvidenceRecords(),L"early-mouse.csv")&&WriteJournal(s,*s.pen,L"pen-history.csv");
    if(s.config.continuous)ok=WriteRetainedSuffix(s,L"unacknowledged-mouse.csv")&&ok;
    if(!s.observerWriteStarted)WriteObserverFiles(s);
    ok=s.observerWriteOk&&ok;
    const bool archiveOk=SaveCanvasArchive(s);if(!archiveOk)s.archive.reason=ArchiveStop::WriteFailed;
    auto f=File(s,L"session.json");if(!f)return false;const auto mouse=s.mouse->Status();const auto pen=s.pen->Status();
    fprintf(f,"{\"trace_error\":%lu,",s.error.load());
    OutsideStroke stroke{};
    const auto clickEnd=s.mouse->LatestOutsideDownEnd();
    Packet click{};
    if (clickEnd && (s.mouse->Records().Read(clickEnd-1,click) || s.mouse->EvidenceRecords().Read(clickEnd-1,click)) &&
        click.sequence==clickEnd && click.session==s.serial) stroke=SourceOfOutsideClick(s,click);
    SavedStrokeSuffix suffix{};
    if(!SaveOutsideStrokeSuffix(s,s.stoppedStroke,suffix))ok=false;
    fprintf(f,"\"unacknowledged_outside_stroke\":{\"state\":\"%s\",\"saved\":%s,"
              "\"session\":%llu,\"canvas\":%llu,\"down_sequence\":%llu,\"up_sequence\":%llu,\"click_sequence\":%llu,"
              "\"first_sequence\":%llu,\"last_sequence\":%llu,\"points\":%llu},",
            suffix.state,suffix.saved?"true":"false",s.stoppedStroke.session,s.stoppedStroke.downHit,
            s.stoppedStroke.downSequence,s.stoppedStroke.upSequence,s.stoppedStroke.clickSequence,suffix.first,suffix.last,suffix.points);
    fprintf(f,"\"last_outside_click_source\":{\"matched\":%s,\"session\":%llu,\"context\":%llu,"
              "\"down_hit_hwnd\":%llu,\"down_sequence\":%llu,\"up_sequence\":%llu,\"click_sequence\":%llu,"
              "\"down_qpc\":%llu,\"up_qpc\":%llu,\"click_qpc\":%llu},",
            stroke.downSequence?"true":"false",stroke.session,stroke.context,stroke.downHit,
            stroke.downSequence,stroke.upSequence,stroke.clickSequence,stroke.downQpc,stroke.upQpc,stroke.clickQpc);
    fprintf(f,"\"canvas_archive_requested\":%s,\"canvas_archive_saved\":%s,",s.config.canvasArchive?"true":"false",s.archive.saved.load()?"true":"false");
    fprintf(f,"\"prepare_started_qpc\":%lld,\"prepare_finished_qpc\":%lld,\"observer_write_started_qpc\":%lld,\"observer_write_finished_qpc\":%lld,\"observer_files_during_hold\":%s,\"observer_files_saved\":%s,",
        s.prepareStarted,s.prepareFinished,s.observerWriteStarted,s.observerWriteFinished,s.observerFilesDuringHold?"true":"false",s.observerWriteOk?"true":"false");
    const auto fence=s.fenceState.load(std::memory_order_acquire);const auto& b=s.boundary;
    fprintf(f,"\"boundary_window_position\":");BrushLabWindowPositionEvidence::Write(f,b.windowPosition);fprintf(f,",");
    const bool hostDiagnostic=s.diagnosticTruncated.load()||s.hostOverflow.load()||pen.overflow||s.pollSkipped||s.resourceFailures.load()||s.penFailures.load();
    fprintf(f,"\"fenced\":%s,\"boundary\":{\"origin\":%u,\"cause\":%u,\"message\":%u,\"window\":\"%llu\",\"wparam\":%llu,\"lparam\":%llu,\"qpc\":%llu,\"epoch\":%llu,\"published\":%llu,\"released\":%llu},\"owner_boundary_is_not_document_generation\":true,\"host_diagnostic_truncated\":%s,\"unacknowledged_suffix_begin\":%llu,\"unacknowledged_suffix_end\":%llu,\"unacknowledged_suffix_saved\":%s,\"suffix_includes_control_boundaries\":true,",
        fence?"true":"false",unsigned(b.origin),unsigned(b.cause),b.message,reinterpret_cast<uint64_t>(b.window),uint64_t(b.wParam),uint64_t(b.lParam),b.qpc,b.epoch,b.published,b.released,
        hostDiagnostic?"true":"false",s.suffixBegin,s.suffixEnd,s.suffixSaved?"true":"false");
    fprintf(f,"\"early_hook_max_own_ticks\":%llu,\"early_hook_callbacks\":%llu,\"early_hook_forwarded\":%llu,\"early_hook_bad_pointer\":%llu,\"early_hook_scope_rejected\":%llu,",
        mouse.maximumOwnTicks,mouse.callbacks,mouse.forwarded,mouse.badPointer,mouse.scopeRejected);
    fprintf(f,"\"continuous_source\":%s,\"early_evidence_scope\":\"%s\",\"early_evidence_first_index\":%llu,\"early_evidence_published_end\":%llu,\"early_evidence_truncated\":%s,\"early_evidence_stored_without_loss\":%s,\"source_released\":%llu,\"source_buffered\":%llu,\"source_accounted_without_loss\":%s,\"source_acknowledged_end\":%llu,\"diagnostic_poll_skipped\":%llu,\"diagnostic_truncated\":%s,",
        s.config.continuous?"true":"false",s.config.continuous?"first_prefix_not_full_session_retention":"bounded_full_capture",mouse.evidence.begin,mouse.evidence.published,mouse.evidenceTruncated?"true":"false",mouse.evidence.storedWithoutLoss?"true":"false",mouse.journal.released,mouse.journal.published-mouse.journal.begin,mouse.journal.accountedWithoutLoss?"true":"false",s.acknowledged,s.pollSkipped,
        (mouse.evidenceTruncated||hostDiagnostic)?"true":"false");
    fprintf(f,"\"native_cursor_display_replaced\":%s,\"native_cursor_display_replacement_events\":%llu,\"tip_mode_initial_observed\":%s,\"tip_mode_last_observed\":%s,\"tip_mode_changes\":%llu,\"tip_last_mode_change_qpc\":%lld,\"tip_first_replace_qpc\":%lld,\"tip_last_replace_qpc\":%lld,\"tip_replacement_scope\":\"owner_callback_notifications_while_trace_admitted\",\"tip_mode_is_not_display_proof\":true,",
        s.tipDisplayReplaced.load()?"true":"false",s.tipDisplayReplaced.load(),s.tipModeInitial.load()?"true":"false",s.tipModeLastObserved.load()?"true":"false",s.tipModeChanges.load(),s.tipLastModeChange.load(),s.tipFirstReplace.load(),s.tipLastReplace.load());
    fprintf(f,"\"schema\":\"csp-input-trace-r98\",\"pid\":%lu,\"creation_filetime\":\"%llu\",\"session\":%llu,\"dll_sha256\":\"%s\",\"owner_thread\":%lu,\"collector_thread\":%lu,\"qpc_frequency\":%lld,\"tap_start_qpc\":%lld,\"tap_stop_qpc\":%lld,\"duration_ms_requested\":%lu,\"stop_requested\":%s,\"early_events\":%llu,\"early_stored\":%llu,\"early_overflow\":%llu,\"early_stored_without_loss\":%s,\"early_error\":%lu,\"hook_removed\":%s,\"removed_messages\":%llu,\"dispatch_entries\":%llu,\"host_events_stored\":%llu,\"host_overflow\":%llu,\"pen_samples\":%llu,\"pen_overflow\":%llu,\"pen_failures\":%llu,\"cursor_calls\":%llu,\"cursor_resources\":%llu,\"cursor_resource_failures\":%llu,\"cursor_resource_busy\":%llu,\"max_cursor_copy_ticks\":%llu,\"cursor_polls\":%u,\"writers_drained\":true,\"files_saved\":%s,\"native_drawing_input_consumption_proven\":false,\"host_message_dispatch_is_not_brush_consumption\":true,\"system_input_replayed\":false,\"document_state_captured\":false,\"scope_is_canvas_proven\":false}\n",
        GetCurrentProcessId(),s.config.creation,s.serial,s.config.dllSha,s.config.owner,mouse.thread,s.frequency,s.begin.load(),s.detached,s.config.durationMs,s.stop.load()?"true":"false",mouse.admitted,mouse.journal.published,mouse.journal.overflow,mouse.journal.storedWithoutLoss?"true":"false",mouse.error,mouse.unhookSucceeded?"true":"false",s.removedCount.load(),s.dispatchCount.load(),s.hostPublished.load(),s.hostOverflow.load(),s.penCount.load(),pen.overflow,s.penFailures.load(),s.cursorCalls.load(),s.resourcePublished.load(),s.resourceFailures.load(),s.resourceBusy.load(),s.ownCursorMaxTicks.load(),s.pollCount,ok?"true":"false");
    return EndFile(f)&&ok;
}
void Prepare(Session& s,size_t mouseCapacity=0,size_t evidenceCapacity=0){
    LARGE_INTEGER hz{};QueryPerformanceFrequency(&hz);s.frequency=hz.QuadPart;
    s.events=std::make_unique<HostEvent[]>(HostCapacity);s.polls=std::make_unique<CursorPoll[]>(PollCapacity);
    s.pen=std::make_unique<Journal>(32768);s.pen->BindWriter(s.config.owner);
    s.penReader=std::make_unique<PenHistoryCapture>(s.config.root,s.config.owner,s.serial,1,1024);
    MouseConfig config{};config.process=GetCurrentProcessId();config.root=s.config.root;config.screenScope=s.config.rootScreen;
    config.excludedScreen=s.config.panelScreen;config.hasExclusion=true;config.session=s.serial;config.context=1;config.durationMs=s.config.durationMs;
    config.continuous=s.config.continuous;config.panel=s.config.panel;config.persistentSession=s.config.persistentSession;
    if(s.archive.Open())config.archive=&s.archive;
    if(s.config.persistentSession){
        s.guideFeed=std::make_unique<BrushLabGuide::GuideFeed>();
        s.penGuideFeed=std::make_unique<BrushLabGuide::GuideFeed>();
        config.guideFeed=s.guideFeed.get();
        config.guideToolAllowed=[]()noexcept->bool{
            if(!guideVisible.load(std::memory_order_acquire))return false;
            const auto fn=guideToolAllowedCallback.load(std::memory_order_acquire);
            return !fn||fn();
        };
        config.guideSuppressMouse=&IsStylusMouseSuppressed;
    }
    if(mouseCapacity)config.capacity=mouseCapacity;
    if(evidenceCapacity)config.evidenceCapacity=evidenceCapacity;
    BrushLabDocumentWindow::ConfigureCapture(config);
    BrushLabTabWindow::ConfigureCapture(config);
    s.mouse=std::make_unique<EarlyMouseCapture>(config);
    if(s.config.continuous&&!s.mouse->BindConsumer(s.config.owner))throw DWORD(ERROR_INVALID_THREAD_ID);
}
void FreeBuffers(Session& s)noexcept{
    for(auto& resource:s.resources)if(resource.owned){DestroyIcon(resource.owned);resource.owned=nullptr;}
    s.mouse.reset();s.guideFeed.reset();s.penGuideFeed.reset();s.penReader.reset();s.pen.reset();s.events.reset();s.polls.reset();
}
struct CanvasSelection {CanvasMouseArchive* archive;unsigned found=0;};
BOOL CALLBACK FindCanvas(HWND w,LPARAM value)noexcept{
    if(!IsWindowVisible(w))return TRUE;
    auto& result=*reinterpret_cast<CanvasSelection*>(value);auto& a=*result.archive;
    wchar_t name[128]{};DWORD pid=0;
    if(GetWindowThreadProcessId(w,&pid)==a.owner&&pid==a.process&&GetAncestor(w,GA_ROOT)==a.root&&
       GetClassNameW(w,name,128)&&std::wcscmp(name,L"742DEA58-ED6B-4402-BC11-20DFC6D08040-7BB2F0E3-9D9B-44A7-A305-4E6692276155")==0){
        a.canvas=w;++result.found;if(result.found>1)return FALSE;
    }
    return TRUE;
}
constexpr wchar_t kPenCanvasClassName[]=L"742DEA58-ED6B-4402-BC11-20DFC6D08040-7BB2F0E3-9D9B-44A7-A305-4E6692276155";
bool IsPenCanvasWindow(HWND w,HWND root=nullptr)noexcept{
    if(!w)return false;
    wchar_t cls[128]{};
    return GetClassNameW(w,cls,128)&&IsCanvasWindowMatch(w,root,cls);
}
HWND ResolvePenCanvas(const Session& s,HWND msgHwnd,POINT screenPt)noexcept{
    if(IsPenCanvasWindow(msgHwnd,nullptr))return msgHwnd;
    if(msgHwnd==s.config.root){
        HWND child=CanvasDescendant(s.config.root,screenPt,s.config.owner);
        if(IsPenCanvasWindow(child,nullptr))return child;
        if(child==s.config.root&&IsUdmRootCanvasHost()&&IsPenCanvasWindow(child,s.config.root)&&IsUdmRootCanvasActiveCursor())return child;
    }
    return nullptr;
}
void ObservePersistentPenRemoved(Session& s,const MSG& message,
    decltype(&GetPointerType) typeReader=&GetPointerType,
    decltype(&GetPointerPenInfoHistory) historyReader=&GetPointerPenInfoHistory,
    decltype(&GetPointerPenInfo) penReader=&GetPointerPenInfo)noexcept{
    if(!s.penGuideFeed)return;
    auto clearPenState=[&]()noexcept{
        s.activePenPointerId=0;s.activePenCanvas=nullptr;s.activePenDownQpc=0;s.activePenLastQpc=0;
        s.penStrokeActive.store(false,std::memory_order_release);
    };
    if(!guideVisible.load(std::memory_order_acquire)){
        if(s.activePenPointerId!=0||s.activePenDownQpc!=0){
            clearPenState();
            s.penGuideFeed->Abort();
            s.guideProgress.PublishAbort();
        }
        return;
    }
    if(message.message==WM_POINTERCAPTURECHANGED){
        if(s.activePenPointerId!=0||s.activePenDownQpc!=0){
            clearPenState();
            s.penGuideFeed->Abort();
            s.guideProgress.PublishAbort();
        }
        return;
    }
    const UINT32 pointerId=GET_POINTERID_WPARAM(message.wParam);
    POINTER_INPUT_TYPE pointerType=PT_POINTER;
    if(!typeReader||!typeReader(pointerId,&pointerType)||pointerType!=PT_PEN)return;

    constexpr UINT32 kMaxStackHistory=256;
    constexpr UINT32 kMaxHeapHistory=1024;
    POINTER_PEN_INFO stackBuf[kMaxStackHistory]{};
    std::vector<POINTER_PEN_INFO> heapBuf;
    const POINTER_PEN_INFO* histPtr=nullptr;
    UINT32 count=kMaxStackHistory;
    if(historyReader){
        if(historyReader(pointerId,&count,stackBuf)&&count>0){
            if(count>kMaxStackHistory)count=kMaxStackHistory;
            histPtr=stackBuf;
        }else if(GetLastError()==ERROR_INSUFFICIENT_BUFFER&&count>kMaxStackHistory){
            const UINT32 want=count>kMaxHeapHistory?kMaxHeapHistory:count;
            try{
                heapBuf.resize(want);
                UINT32 got=want;
                if(historyReader(pointerId,&got,heapBuf.data())&&got>0){
                    count=got>want?want:got;
                    histPtr=heapBuf.data();
                }
            }catch(...){
                histPtr=nullptr;
                count=0;
            }
        }
    }
    if(!histPtr&&penReader&&penReader(pointerId,&stackBuf[0])){
        count=1;
        histPtr=stackBuf;
    }
    if(!histPtr||count==0)return;
    if(histPtr[0].pointerInfo.pointerType!=PT_PEN||histPtr[0].pointerInfo.pointerId!=pointerId)return;

    auto extractMeta=[](const POINTER_PEN_INFO& entry,uint16_t& pressure,uint8_t& flags)noexcept{
        uint32_t p=(entry.penMask&PEN_MASK_PRESSURE)?entry.pressure:512u;
        if(p>1024u)p=1024u;
        if(p==0u&&(entry.pointerInfo.pointerFlags&POINTER_FLAG_INCONTACT))p=1u;
        pressure=static_cast<uint16_t>(p);
        flags=BrushLabGuide::kGuideFlagPen;
        if((entry.penFlags&(PEN_FLAG_ERASER|PEN_FLAG_INVERTED))!=0){
            flags|=BrushLabGuide::kGuideFlagEraser;
        }
    };

    const uint64_t nowQpc=static_cast<uint64_t>(Now());
    const uint64_t maxBack=(s.frequency>0)?static_cast<uint64_t>(s.frequency):10000000ULL;
    auto sampleQpcFor=[&](const POINTER_PEN_INFO& entry)noexcept->uint64_t{
        uint64_t q=entry.pointerInfo.PerformanceCount;
        if(q==0||q>nowQpc||(nowQpc-q)>maxBack)q=nowQpc;
        if(q<=s.activePenLastQpc)q=s.activePenLastQpc+1;
        return q;
    };

    if(message.message==WM_POINTERDOWN){
        const auto toolAllowedFn=guideToolAllowedCallback.load(std::memory_order_acquire);
        if(toolAllowedFn&&!toolAllowedFn()){
            if(s.activePenPointerId!=0){
                clearPenState();
                s.penGuideFeed->Abort();
            }
            return;
        }
        const POINT firstPt=histPtr[count-1].pointerInfo.ptPixelLocation;
        HWND canvas=ResolvePenCanvas(s,message.hwnd,firstPt);
        if(!canvas){
            if(s.activePenPointerId!=0){
                clearPenState();
                s.penGuideFeed->Abort();
            }
            return;
        }
        s.activePenPointerId=pointerId;
        s.activePenCanvas=canvas;
        s.activePenDownQpc=0;
        uint64_t pushed=0;
        for(UINT32 idx=0;idx<count;++idx){
            const auto& entry=histPtr[count-1-idx];
            if(entry.pointerInfo.pointerType!=PT_PEN||entry.pointerInfo.pointerId!=pointerId)continue;
            uint16_t pressure=0;uint8_t flags=0;
            extractMeta(entry,pressure,flags);
            const uint64_t sampleQpc=sampleQpcFor(entry);
            const UINT mapped=(pushed==0)?WM_LBUTTONDOWN:WM_MOUSEMOVE;
            if(pushed==0)s.activePenDownQpc=sampleQpc;
            ++pushed;
            s.activePenLastQpc=sampleQpc;
            s.penGuideFeed->Push({sampleQpc,canvas,entry.pointerInfo.ptPixelLocation.x,entry.pointerInfo.ptPixelLocation.y,mapped,pressure,flags});
            s.penCount.fetch_add(1,std::memory_order_relaxed);
        }
        if(pushed==0){
            clearPenState();
        }else{
            s.penStrokeActive.store(true,std::memory_order_release);
        }
        return;
    }

    if(s.activePenPointerId!=pointerId||!s.activePenDownQpc||!s.activePenCanvas)return;

    if(message.message==WM_POINTERUPDATE){
        if((histPtr[0].pointerInfo.pointerFlags&POINTER_FLAG_INCONTACT)==0)return;
        for(UINT32 idx=0;idx<count;++idx){
            const auto& entry=histPtr[count-1-idx];
            if(entry.pointerInfo.pointerType!=PT_PEN||entry.pointerInfo.pointerId!=pointerId)continue;
            if((entry.pointerInfo.pointerFlags&POINTER_FLAG_INCONTACT)==0)continue;
            uint16_t pressure=0;uint8_t flags=0;
            extractMeta(entry,pressure,flags);
            const uint64_t sampleQpc=sampleQpcFor(entry);
            s.activePenLastQpc=sampleQpc;
            s.penGuideFeed->Push({sampleQpc,s.activePenCanvas,entry.pointerInfo.ptPixelLocation.x,entry.pointerInfo.ptPixelLocation.y,WM_MOUSEMOVE,pressure,flags});
            s.penCount.fetch_add(1,std::memory_order_relaxed);
        }
        return;
    }

    if(message.message==WM_POINTERUP){
        for(UINT32 idx=0;idx<count;++idx){
            const auto& entry=histPtr[count-1-idx];
            if(entry.pointerInfo.pointerType!=PT_PEN||entry.pointerInfo.pointerId!=pointerId)continue;
            uint16_t pressure=0;uint8_t flags=0;
            extractMeta(entry,pressure,flags);
            const uint64_t sampleQpc=sampleQpcFor(entry);
            s.activePenLastQpc=sampleQpc;
            const UINT mapped=(idx+1==count)?WM_LBUTTONUP:WM_MOUSEMOVE;
            s.penGuideFeed->Push({sampleQpc,s.activePenCanvas,entry.pointerInfo.ptPixelLocation.x,entry.pointerInfo.ptPixelLocation.y,mapped,pressure,flags});
            s.penCount.fetch_add(1,std::memory_order_relaxed);
        }
    }
}
void ConfigureArchive(Session& s)noexcept{
    if(!s.config.canvasArchive||!s.config.continuous)return;
    auto& a=s.archive;a.root=s.config.root;a.panel=s.config.panel;a.owner=s.config.owner;
    a.process=GetCurrentProcessId();a.rootRect=s.config.rootScreen;a.configuredQpc=Now();
    LARGE_INTEGER hz{};CanvasSelection selection{&a};
    const auto oldDpi=SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const bool eligible=EnumChildWindows(a.root,FindCanvas,reinterpret_cast<LPARAM>(&selection))&&selection.found==1&&
       GetWindowRect(a.canvas,&a.canvasRect)&&!IsRectEmpty(&a.canvasRect)&&
       QueryPerformanceFrequency(&hz)&&hz.QuadPart>0;
    if(oldDpi)SetThreadDpiAwarenessContext(oldDpi);
    if(eligible){
        a.frequency=static_cast<uint64_t>(hz.QuadPart);
        a.points.reset(new(std::nothrow) ArchivePoint[a.capacity]);
        if(a.points){a.phase.store(1,std::memory_order_release);return;}
    }
    a.Close(ArchiveStop::CanvasUnavailable,Now());
}
bool ArchiveOwner(Session* s)noexcept{
    return s&&s->config.canvasArchive&&s->config.owner==GetCurrentThreadId()&&s->archive.Open();
}
void ArchiveWindowEvent(Session& s,HWND window,UINT message,WPARAM wp,LPARAM lp,bool expectedCapture=false)noexcept{
    auto& a=s.archive;
    if(!ArchiveOwner(&s)||!window)return;
    switch(message){
    case WM_CAPTURECHANGED:case WM_POINTERCAPTURECHANGED:case WM_KILLFOCUS:case WM_ACTIVATE:case WM_ACTIVATEAPP:
    case WM_WINDOWPOSCHANGED:case WM_CLOSE:case WM_DESTROY:case WM_NCDESTROY:case WM_DPICHANGED:case WM_SIZE:
    case WM_MOVE:case WM_SHOWWINDOW:case WM_KEYDOWN:case WM_SYSKEYDOWN:case WM_COMMAND:case WM_SYSCOMMAND:
    case WM_UNDO:case WM_CANCELMODE:case WM_MDIACTIVATE:case WM_MDIDESTROY:break;
    default:return;
    }
    if(window==a.panel||IsChild(a.panel,window)){
        if(window==a.panel&&(message==WM_CLOSE||message==WM_DESTROY))a.Close(ArchiveStop::Explicit,Now());
        return;
    }
    if(window!=a.root&&window!=a.canvas&&RootOwner(window)!=a.root)return;
    switch(message){
    case WM_CAPTURECHANGED:
        a.CaptureChanged(window,reinterpret_cast<HWND>(lp),GetCapture(),expectedCapture,static_cast<DWORD>(GetMessageTime()),Now());return;
    case WM_POINTERCAPTURECHANGED:a.Close(ArchiveStop::CaptureTransfer,Now());return;
    case WM_KILLFOCUS:
        if(reinterpret_cast<HWND>(wp)==a.canvas||reinterpret_cast<HWND>(wp)==a.root)return;
        a.Close(ArchiveStop::Focus,Now());return;
    case WM_ACTIVATE:if(LOWORD(wp)==WA_INACTIVE)a.Close(ArchiveStop::Focus,Now());return;
    case WM_ACTIVATEAPP:if(!wp)a.Close(ArchiveStop::Focus,Now());return;
    case WM_WINDOWPOSCHANGED:{
        RECT checked{};
        if((window==a.canvas||window==a.root)&&(!GetWindowRect(window,&checked)||
           !EqualRect(&checked,window==a.canvas?&a.canvasRect:&a.rootRect)))a.Close(ArchiveStop::Geometry,Now());
        return;
    }
    case WM_CLOSE:case WM_DESTROY:case WM_NCDESTROY:case WM_DPICHANGED:case WM_SIZE:case WM_MOVE:
    case WM_SHOWWINDOW:
        if(window==a.root||window==a.canvas)a.Close(ArchiveStop::Geometry,Now());return;
    case WM_KEYDOWN:case WM_SYSKEYDOWN:case WM_COMMAND:case WM_SYSCOMMAND:case WM_UNDO:case WM_CANCELMODE:
    case WM_MDIACTIVATE:case WM_MDIDESTROY:
        a.Close(ArchiveStop::Command,Now());return;
    default:return;
    }
}
// Worker before FreeBuffers, or owner only AFTER the worker handle is signaled.
// No owner reads the mutable mouse pointer while Worker may reset it.
bool BuildCaptureEnd(Session& s,CaptureEnd& out)noexcept{
    if(current.load(std::memory_order_seq_cst)==&s||borrowers.load(std::memory_order_seq_cst)||
       !s.config.continuous||!s.mouse||!s.mouse->WaitStopped(0))return false;
    const auto m=s.mouse->Status();
    if(!m.thread||!m.ready||!m.stopped||m.hookInstalled||!m.unhookSucceeded)return false;
    out={s.serial,s.config.creation,reinterpret_cast<uint64_t>(s.config.root),static_cast<uint64_t>(Now()),
         s.config.owner,m.thread,true,true,true};
    return true;
}
bool BuildCollectorTermination(const Session& s,CollectorTermination& out)noexcept{
    if(current.load(std::memory_order_seq_cst)==&s||borrowers.load(std::memory_order_seq_cst)||
       !s.mouse||!s.mouse->WaitStopped(0))return false;
    const auto m=s.mouse->Status();
    if(!m.thread||!m.ready||!m.stopped||m.hookInstalled||!m.unhookSucceeded)return false;
    out={s.serial,s.config.creation,reinterpret_cast<uint64_t>(s.config.root),static_cast<uint64_t>(Now()),
         s.config.owner,m.thread,s.config.continuous,true,true,true};
    return out.observedQpc!=0;
}
void PublishCaptureEnd(Session& s)noexcept{
    if(!s.collectorEndPublished.load(std::memory_order_acquire)){
        CollectorTermination ended{};
        if(BuildCollectorTermination(s,ended)){
            s.collectorEnd=ended;s.collectorEndPublished.store(true,std::memory_order_release);
        }
    }
    if(s.captureEndPublished.load(std::memory_order_acquire))return;
    CaptureEnd ended{};if(!BuildCaptureEnd(s,ended))return;
    s.captureEnd=ended;s.captureEndPublished.store(true,std::memory_order_release);
}
DWORD WINAPI Worker(void* parameter)noexcept{
    auto& s=*static_cast<Session*>(parameter);const auto dpi=SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    BrushLabGuide::LiveCanvasGuide guide;bool guideTried=false;
    try{
        s.prepareStarted=Now();Prepare(s);s.prepareFinished=Now();
        swprintf_s(s.path,L"%s\\input-trace-%lu-%llu-%llu",s.config.output,GetCurrentProcessId(),s.config.creation,s.serial);
        if(!CreateDirectoryW(s.path,nullptr))throw GetLastError();
        if(!s.mouse->Start()||!s.mouse->WaitReady(1500))throw s.mouse->Status().error?s.mouse->Status().error:ERROR_TIMEOUT;
        if(s.stop.load()){s.mouse->RequestStop();}
        else {s.begin=Now();s.deadline=s.config.continuous?0:s.begin.load()+s.frequency*s.config.durationMs/1000;Publish(s);
            if(s.config.persistentSession&&s.guideFeed){
                guide.ArmPersistent(*s.guideFeed,s.config.root,s.config.panel,s.config.owner,s.serial,static_cast<uint64_t>(s.frequency),s.penGuideFeed.get());
                guideTried=true;
            }else if(s.tipModeInitial.load()){
                guide.Arm(s.archive,s.guideScope,s.serial);guideTried=true;
            }
            s.phase=Phase::Recording;}
        while(SourceOpen(s,Now())){
            const auto status=s.mouse->Status();UpdateMouseSummary(s,status);SourceFence(s,status);
            if(status.journal.overflow){s.error=ERROR_BUFFER_OVERFLOW;s.stop=true;break;}
            if(status.stopped){if(status.error)s.error=status.error;break;}
            RECT root{},panel{};
            if(!GetWindowRect(s.config.root,&root)||!GetWindowRect(s.config.panel,&panel)){
                s.stop=true;break;
            }
            if(!EqualRect(&root,&s.config.rootScreen)||!EqualRect(&panel,&s.config.panelScreen)){
                if(s.config.persistentSession){
                    s.config.rootScreen=root;s.config.panelScreen=panel;
                }else{
                    s.stop=true;break;
                }
            }
            if(!guideTried&&!s.config.persistentSession&&s.tipModeLastObserved.load()){guide.Arm(s.archive,s.guideScope,s.serial);guideTried=true;}
            const auto queryFn=vramSyncQuery.load(std::memory_order_acquire);
            const VramSyncState vram=queryFn?queryFn():VramSyncState{};
            guide.Tick(s.guideProgress,s.config.persistentSession?!s.stop.load():s.tipModeLastObserved.load(),
                       s.fenceState.load()!=0,vram.hasDirtyTiles,vram.lastFlushQpc,false,vram.screenBrushDiameterPx);
            if(s.pollCount<PollCapacity){auto& p=s.polls[s.pollCount++];p.qpc=Now();CURSORINFO info{sizeof(info)};
                if(GetCursorInfo(&info)&&CursorScope(s,info.ptScreenPos)){
                    p.scoped=1;p.flags=info.flags;p.handle=reinterpret_cast<uintptr_t>(info.hCursor);p.x=info.ptScreenPos.x;p.y=info.ptScreenPos.y;
                    CursorPosition latestPosition{};if(s.mouse->Position().Read(latestPosition)&&latestPosition.visible){p.earlySequence=latestPosition.sequence;p.earlyQpc=latestPosition.observedQpc;p.earlyX=latestPosition.x;p.earlyY=latestPosition.y;}
                    TakeCursor(s,info.hCursor,2,0);
                }
            }else {++s.pollSkipped;s.diagnosticTruncated=true;}
            Sleep(guide.IsStrokeActive()?4:10);
        }
        guide.Finish(s.path);
        current.store(nullptr,std::memory_order_seq_cst);s.detached=Now();s.phase=Phase::Draining;s.mouse->RequestPrimaryStop();
        const auto drainDeadline=GetTickCount64()+10000;
        while(borrowers.load(std::memory_order_seq_cst)&&GetTickCount64()<drainDeadline)Sleep(5);
        // The primary trace has detached and all leases have returned. The tail
        // still owns the real mouse UP. It never writes these observer files.
        if(!borrowers.load()&&s.archive.HeldMode()&&s.archive.Tail()){
            s.observerFilesDuringHold=true;
            WriteObserverFiles(s);
        }
        if(borrowers.load()||!s.mouse->WaitStopped(s.archive.Tail()?16500:1500)){
            // Keep the complete Session alive (and reject another start). Never
            // free buffers still borrowed by a native call returning late.
            s.error=ERROR_TIMEOUT;s.phase=Phase::Failed;
            guide.Finish(s.path);if(dpi)SetThreadDpiAwarenessContext(dpi);return 0;
        }
        const auto finalMouse=s.mouse->Status();UpdateMouseSummary(s,finalMouse);SourceFence(s,finalMouse);
        PublishCaptureEnd(s);
        // Stop can race the last producer callback; account for a late source
        // failure after the loop's final status poll, not just diagnostic caps.
        if(!s.error.load()&&finalMouse.error)s.error=finalMouse.error;
        if(!s.error.load()&&finalMouse.journal.overflow)s.error=ERROR_BUFFER_OVERFLOW;
        const bool saved=Save(s);if(!saved){s.error=ERROR_WRITE_FAULT;s.preserveBuffers=true;}
        if(saved)FreeBuffers(s);s.phase=saved&&!s.error.load()?Phase::Saved:Phase::Failed;
    }catch(DWORD error){s.error=error;current.store(nullptr);s.phase=Phase::Failed;}
    catch(...){s.error=ERROR_NOT_ENOUGH_MEMORY;current.store(nullptr);s.phase=Phase::Failed;}
    if(s.phase.load()==Phase::Failed&&s.mouse){s.mouse->RequestStop();if(!s.preserveBuffers&&!borrowers.load()&&s.mouse->WaitStopped(1500)){PublishCaptureEnd(s);FreeBuffers(s);}}
    if(dpi)SetThreadDpiAwarenessContext(dpi);
    guide.Finish(s.path);
    if(s.config.savedReleaseMessage&&s.phase.load()==Phase::Saved&&s.archive.saved.load()&&
       s.archive.reason.load()==ArchiveStop::HeldGestureUp){
        DWORD process=0;
        if(GetWindowThreadProcessId(s.config.panel,&process)==s.config.owner&&process==GetCurrentProcessId())
            PostMessageW(s.config.panel,s.config.savedReleaseMessage,static_cast<WPARAM>(s.serial),0);
    }
    return 0;
}
}
bool SavedWorkerReturned(uint64_t serial,HWND panel)noexcept{
    ErrorScope saved;
    if(!serial||!panel||!TryAcquireSRWLockShared(&startLock))return false;
    const auto* s=latest.load();
    const bool ready=s&&s->serial==serial&&s->config.owner==GetCurrentThreadId()&&s->config.panel==panel&&
        s->phase.load()==Phase::Saved&&WorkerReturned(*s);
    ReleaseSRWLockShared(&startLock);return ready;
}
bool RetainedSavedWorkerReturned(uint64_t serial,HWND panel)noexcept{
    ErrorScope saved;
    if(!serial||!panel||!TryAcquireSRWLockShared(&startLock))return false;
    const auto* s=FindRetained(serial);
    const bool ready=s&&s->serial==serial&&s->config.owner==GetCurrentThreadId()&&s->config.panel==panel&&
        s->phase.load()==Phase::Saved&&WorkerReturned(*s);
    ReleaseSRWLockShared(&startLock);return ready;
}
bool ReadSavedPanelAdmission(uint64_t expected,HWND panel,SavedPanelAdmission& out)noexcept{
    ErrorScope saved;out={};BrushLabPanelLifetime::Token entry{};
    if(!expected||!panel||!BrushLabPanelLifetime::Current(panel,entry)||
       !TryAcquireSRWLockShared(&startLock))return false;
    const auto* s=latest.load();SavedPanelAdmission value{};bool okay=false;
    if(s&&s->serial==expected&&s->config.owner==GetCurrentThreadId()&&
       s->phase.load()==Phase::Saved&&!s->error.load()&&!s->sourceJournalOverflow.load()&&
       current.load(std::memory_order_seq_cst)!=s&&!borrowers.load(std::memory_order_seq_cst)&&WorkerReturned(*s)){
        const auto& source=s->config.panelLifetime;
        const bool identity=source.panel&&source.panelEpoch&&source.panel==s->config.panel&&
            source.root==s->config.root&&source.owner==s->config.owner&&source.creation==s->config.creation&&
            BrushLabPanelLifetime::RootLive(source);
        const bool same=identity&&BrushLabPanelLifetime::Same(source,entry);
        const bool successor=identity&&!same&&BrushLabPanelLifetime::ClosedBefore(source,entry);
        CollectorTermination ended{};bool collected=false;
        if(same||successor){
            if(s->collectorEndPublished.load(std::memory_order_acquire)){ended=s->collectorEnd;collected=true;}
            else collected=BuildCollectorTermination(*s,ended);
        }
        okay=collected&&ended.session==expected&&ended.creation==s->config.creation&&
            ended.root==reinterpret_cast<uint64_t>(s->config.root)&&ended.owner==s->config.owner&&
            ended.collector&&ended.observedQpc&&ended.continuous==s->config.continuous&&
            ended.threadJoined&&ended.unhookSucceeded&&ended.borrowersDrained;
        if(okay)value={expected,source,entry,ended,successor};
    }
    ReleaseSRWLockShared(&startLock);if(okay)out=value;return okay;
}
bool SameReleasedCanvas(uint64_t serial,HWND panel,const wchar_t** reason)noexcept{
    ErrorScope saved;
    const auto reject=[&](const wchar_t* why){if(reason)*reason=why;return false;};
    if(!serial||!panel||!TryAcquireSRWLockShared(&startLock))return reject(L"source-lock");
    struct Unlock {~Unlock(){ReleaseSRWLockShared(&startLock);}} unlock;
    auto* s=latest.load();
    if(!s||s->serial!=serial||s->config.owner!=GetCurrentThreadId()||s->config.panel!=panel)return reject(L"source-owner");
    if(s->phase.load()!=Phase::Saved||!s->worker||WaitForSingleObject(s->worker,0)!=WAIT_OBJECT_0)return reject(L"source-worker");
    if(current.load()||borrowers.load()||s->mouse)return reject(L"source-busy");
    if(s->error.load()||s->sourceJournalOverflow.load()||s->fenceState.load())return reject(L"source-error-or-fence");
    const auto& a=s->archive;
    const auto count=a.count.load();
    if(a.reason.load()!=ArchiveStop::HeldGestureUp||a.Open()||!a.saved.load()||a.down.load()||a.strokes.load()!=1||
       a.points||count<2||count>a.capacity||count!=a.heldEndCount.load()||!a.frequency)return reject(L"archive");
    const auto& up=s->savedHeldUp;
    const auto now=static_cast<uint64_t>(Now());
    if(up.message!=WM_LBUTTONUP||up.qpc!=a.stopQpc.load()||!a.heldStart.load()||
       s->detached<=0||static_cast<uint64_t>(s->detached)>=up.qpc)return reject(L"saved-up");
    if(now<up.qpc||now-up.qpc>a.frequency)return reject(L"saved-up-age");
    // Match the coordinate space used when InputConfiguration and ConfigureArchive read the rectangles.
    struct PhysicalPixels {
        DPI_AWARENESS_CONTEXT previous=SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        ~PhysicalPixels(){if(previous)SetThreadDpiAwarenessContext(previous);}
    } pixels;
    if(!pixels.previous)return reject(L"coordinate-context");
    LASTINPUTINFO lastInput{sizeof(lastInput)};
    POINT point{};RECT canvas{},root{},panelRect{};
    GUITHREADINFO gui{sizeof(gui)};
    if(GetForegroundWindow()!=a.root||!IsWindowVisible(panel)||!IsWindowVisible(a.canvas)||!IsWindowEnabled(a.canvas))return reject(L"foreground-or-visibility");
    if(!GetGUIThreadInfo(a.owner,&gui)||gui.hwndActive!=a.root||gui.hwndCapture||gui.hwndMenuOwner||gui.hwndMoveSize||
       (gui.flags&(GUI_INMOVESIZE|GUI_INMENUMODE|GUI_POPUPMENUMODE|GUI_SYSTEMMENUMODE))||
       (gui.hwndFocus!=a.root&&gui.hwndFocus!=a.canvas&&!IsChild(a.canvas,gui.hwndFocus)))return reject(L"focus-or-capture");
    if(!GetLastInputInfo(&lastInput)||lastInput.dwTime!=up.sourceTime)return reject(L"last-input-clock");
    if(!GetCursorPos(&point)||point.x!=up.x||point.y!=up.y)return reject(L"pointer-coordinate");
    auto hit=WindowFromPoint(point);
    if(hit==a.root){
        hit=CanvasDescendant(a.root,point,a.owner);
        if(hit!=a.canvas)return reject(L"root-hit-different-child");
    }
    if(hit!=a.canvas)return reject(L"direct-hit-different-window");
    if(!GetWindowRect(a.canvas,&canvas)||!EqualRect(&canvas,&a.canvasRect))return reject(L"canvas-rectangle");
    if(!GetWindowRect(a.root,&root)||!EqualRect(&root,&a.rootRect))return reject(L"root-rectangle");
    if(!GetWindowRect(panel,&panelRect)||!EqualRect(&panelRect,&s->config.panelScreen))return reject(L"panel-rectangle");
    for(HWND window:{a.root,a.canvas,panel}){
        DWORD pid=0;
        if(GetWindowThreadProcessId(window,&pid)!=a.owner||pid!=GetCurrentProcessId()||RootOwner(window)!=a.root)return reject(L"window-owner");
    }
    for(int key:{VK_LBUTTON,VK_RBUTTON,VK_MBUTTON,VK_XBUTTON1,VK_XBUTTON2,VK_MENU,VK_CONTROL,VK_SHIFT,VK_LWIN,VK_RWIN,VK_ESCAPE})
        if(GetAsyncKeyState(key)&0x8000)return reject(L"button-or-modifier");
    return true;
}
bool Active()noexcept{const auto s=current.load(std::memory_order_seq_cst);return s&&!s->stop.load(std::memory_order_seq_cst);}
DWORD CollectorThreadId()noexcept{
    ErrorScope saved;Borrow borrow;const auto s=borrow.s;
    if(!s||s->config.owner!=GetCurrentThreadId()||!s->config.continuous||!s->mouse||
       s->phase.load()!=Phase::Recording||s->fenceState.load())return 0;
    const auto actual=s->mouse->Status();
    return actual.ready&&actual.hookInstalled&&!actual.stopped&&!actual.error?actual.thread:0;
}
bool ReadCaptureEnd(uint64_t session,uint64_t creation,HWND root,CaptureEnd& out)noexcept{
    ErrorScope saved;
    if(!session||!creation||!root||!TryAcquireSRWLockShared(&startLock))return false;
    const auto found=FindRetained(session);
    bool ok=false;CaptureEnd ended{};
    // Even a published receipt does not substitute for the actual trace-worker
    // exit. In particular the worker may still be saving/freeing its buffers.
    if(found&&found->serial==session&&found->config.owner==GetCurrentThreadId()&&
       found->config.creation==creation&&found->config.root==root&&
       current.load(std::memory_order_seq_cst)!=found&&WorkerReturned(*found)){
        if(found->captureEndPublished.load(std::memory_order_acquire)){ended=found->captureEnd;ok=true;}
        // A timed-out drain retains its collector. Only after the real worker
        // exited may owner inspect it, and collector HANDLE + borrowers still
        // have to prove completion. This fallback never mutates the receipt.
        else ok=BuildCaptureEnd(*found,ended);
        if(ok)ok=ended.session==session&&ended.creation==creation&&ended.root==reinterpret_cast<uint64_t>(root)&&
            ended.owner==found->config.owner&&ended.collector&&ended.observedQpc&&
            ended.threadJoined&&ended.unhookSucceeded&&ended.borrowersDrained;
    }
    ReleaseSRWLockShared(&startLock);
    if(ok)out=ended;return ok;
}
bool RecordedMouseMatches(uint64_t session,uint64_t sequence,const MSG& input)noexcept{
    ErrorScope saved;MSG m{};
    if(!session||!sequence||!CopyMessage(&input,m)||
       (m.message!=WM_LBUTTONDOWN&&m.message!=WM_LBUTTONUP))return false;
    Borrow borrow;const auto s=borrow.s;
    if(!s||s->serial!=session||s->config.owner!=GetCurrentThreadId()||!s->config.continuous||
       !s->config.creation||!s->mouse||s->error.load()||s->fenceState.load(std::memory_order_acquire)||
       s->mouse->HasInterruptingBoundary()||!SourceOpen(*s,Now())||!Admit(*s,m))return false;
    DWORD process=0;
    if(GetWindowThreadProcessId(s->config.root,&process)!=s->config.owner||process!=GetCurrentProcessId())return false;
    Packet p{};
    // EvidenceRecords is the immutable original mirror, not the reclaimable
    // native-consumer prefix. Reading it never changes readThrough or ACK.
    if(!s->mouse->EvidenceRecords().Read(sequence-1,p)||p.sequence!=sequence||p.session!=session||
       p.source!=Source::MouseLowLevel||p.message!=m.message||p.sourceTime!=m.time||
       p.x!=m.pt.x||p.y!=m.pt.y||p.extraInfo!=static_cast<uint64_t>(GetMessageExtraInfo())||
       IsPromotedMouse(p.extraInfo))return false;
    constexpr uint32_t required=ScreenPosition|SourceMilliseconds|KeyboardModifiers;
    constexpr uint32_t represented=MouseShift|MouseControl;
    if((p.fields&required)!=required||(p.keyStates&~represented))return false;
    const WPARAM expected=static_cast<WPARAM>(p.keyStates)|(m.message==WM_LBUTTONDOWN?MK_LBUTTON:0u);
    if(m.wParam!=expected)return false;
    POINT screen{GET_X_LPARAM(m.lParam),GET_Y_LPARAM(m.lParam)};
    return ClientToScreen(m.hwnd,&screen)&&screen.x==p.x&&screen.y==p.y&&
        current.load(std::memory_order_seq_cst)==s&&!s->stop.load(std::memory_order_seq_cst)&&
        !s->fenceState.load(std::memory_order_acquire);
}
bool Start(const Configuration& config)noexcept{
    ErrorScope saved;
    if(!TryAcquireSRWLockExclusive(&startLock))return false;
    auto finish=[](){ReleaseSRWLockExclusive(&startLock);};
    const auto old=latest.load();
    if(borrowers.load()){finish();return false;}
    if(old){
        const auto oldPhase=old->phase.load();
        if((oldPhase!=Phase::Saved&&oldPhase!=Phase::Failed)||old->mouse){finish();return false;}
        if(old->worker){
            if(WaitForSingleObject(old->worker,0)!=WAIT_OBJECT_0){finish();return false;}
            if(!RememberWorkerExit(*old)&&oldPhase==Phase::Saved){finish();return false;}
            if(!CloseHandle(old->worker)){
                old->workerHandleError=GetLastError();
                finish();return false;
            }
            old->worker=nullptr;old->workerHandleError=0;
            old->archive.points.reset(); // retired archive write failure retained until explicit next session
        }else if(oldPhase==Phase::Saved){
            if(!WorkerExitMatches(*old)){finish();return false;}
        }else{
            if(!WorkerExitMatches(*old)&&!old->workerNeverStarted){finish();return false;}
        }
    }
    DWORD process=0;
    if(config.owner!=GetCurrentThreadId()||GetWindowThreadProcessId(config.root,&process)!=config.owner||process!=GetCurrentProcessId()||
        GetWindowThreadProcessId(config.panel,&process)!=config.owner||process!=GetCurrentProcessId()||RootOwner(config.panel)!=config.root||(!config.continuous&&(config.durationMs<100||config.durationMs>15000))||!config.creation||!config.output[0]){finish();return false;}
    if(!BrushLabPanelLifetime::Same(config.panelLifetime,{})){
        BrushLabPanelLifetime::Token actual{};
        if(!BrushLabPanelLifetime::Current(config.panel,actual)||!BrushLabPanelLifetime::Same(actual,config.panelLifetime)||
           actual.root!=config.root||actual.owner!=config.owner||actual.creation!=config.creation){finish();return false;}
    }
    unsigned slot=MaxSessions;bool recycled=false;
    if(sessionCount<MaxSessions){
        slot=sessionCount;
    }else{
        const auto active=current.load(std::memory_order_seq_cst);
        uint64_t oldestSerial=UINT64_MAX;
        for(unsigned i=0;i<MaxSessions;++i){
            auto* candidate=retained[i];
            if(!candidate){slot=i;recycled=true;break;}
            if(candidate==old||candidate==active||candidate->mouse)continue;
            const auto phase=candidate->phase.load();
            if(phase!=Phase::Saved&&phase!=Phase::Failed)continue;
            if(candidate->worker){
                if(WaitForSingleObject(candidate->worker,0)!=WAIT_OBJECT_0)continue;
                if(!CloseHandle(candidate->worker)){candidate->workerHandleError=GetLastError();continue;}
                candidate->worker=nullptr;candidate->workerHandleError=0;
            }else if(!WorkerExitMatches(*candidate)&&!(phase==Phase::Failed&&candidate->workerNeverStarted)){
                continue;
            }
            if(candidate->serial<oldestSerial){oldestSerial=candidate->serial;slot=i;recycled=true;}
        }
        if(slot==MaxSessions){finish();return false;}
    }
    try{
        auto s=new Session();s->config=config;
        const uint64_t serial=(nextSerial<sessionCount?uint64_t(sessionCount):nextSerial)+1;
        s->serial=serial;ConfigureArchive(*s);
        if(s->archive.Open())s->guideScope=BrushLabGuide::TakeBlank(config.root,GetTickCount64());
        if(recycled){delete retained[slot];retained[slot]=nullptr;}
        else ++sessionCount;
        nextSerial=serial;retained[slot]=s;latest=s;
        s->worker=CreateThread(nullptr,0,Worker,s,0,nullptr);
        if(!s->worker){s->workerNeverStarted=true;s->error=GetLastError();s->phase=Phase::Failed;finish();return false;}
        finish();return true;
    }catch(...){finish();return false;}
}
void Stop()noexcept{ErrorScope saved;if(auto s=latest.load())s->stop=true;current.store(nullptr,std::memory_order_seq_cst);}
void ObserveGuideProgress(uint64_t serial,HWND canvas,uint64_t down,uint64_t committed,bool released)noexcept{
    auto* s=current.load(std::memory_order_acquire);
    if(!s||s->serial!=serial||s->config.owner!=GetCurrentThreadId()||!down||committed<down)return;
    if(!s->config.persistentSession&&s->archive.canvas&&s->archive.canvas!=canvas)return;
    s->guideProgress.PublishProgress(canvas,down,committed,released);
}
void ObserveGuideRelease(uint64_t serial,HWND canvas,uint64_t down,uint64_t up)noexcept{
    ObserveGuideProgress(serial,canvas,down,up,true);
}
void ObserveGuideAbort(uint64_t serial,uint64_t upToQpc)noexcept{
    auto* s=current.load(std::memory_order_acquire);
    if(!s)s=latest.load(std::memory_order_acquire);
    if(!s||s->config.owner!=GetCurrentThreadId())return;
    if(serial&&s->serial!=serial)return;
    s->activePenPointerId=0;
    s->activePenCanvas=nullptr;
    s->activePenDownQpc=0;
    s->activePenLastQpc=0;
    s->penStrokeActive.store(false,std::memory_order_release);
    if(s->penGuideFeed)s->penGuideFeed->Abort();
    s->guideProgress.PublishAbort(upToQpc);
}
void PushExternalPenGuideEvent(HWND canvas,LONG screenX,LONG screenY,UINT mappedMessage,
                               uint16_t pressure,uint8_t flags,uint64_t qpc)noexcept{
    if(!guideVisible.load(std::memory_order_acquire))return;
    auto* s=current.load(std::memory_order_acquire);
    if(!s||!s->config.persistentSession||!s->penGuideFeed||!canvas||!qpc)return;
    if(s->config.owner!=GetCurrentThreadId())return;
    s->penGuideFeed->Push({qpc,canvas,screenX,screenY,mappedMessage,pressure,flags});
    s->penCount.fetch_add(1,std::memory_order_relaxed);
}
void ObserveExternalPenGuideProgress(HWND canvas,uint64_t downQpc,uint64_t committedQpc,bool released)noexcept{
    auto* s=current.load(std::memory_order_acquire);
    if(!s||!s->config.persistentSession||!canvas||!downQpc||committedQpc<downQpc)return;
    if(s->config.owner!=GetCurrentThreadId())return;
    s->guideProgress.PublishProgress(canvas,downQpc,committedQpc,released);
}
void SetVramSyncQuery(VramSyncQueryFn fn)noexcept{
    vramSyncQuery.store(fn,std::memory_order_release);
}
void SetPenStrokeEndCallback(PenStrokeEndFn fn)noexcept{
    penStrokeEndCallback.store(fn,std::memory_order_release);
}
void SetGuideToolAllowedCallback(GuideToolAllowedFn fn)noexcept{
    guideToolAllowedCallback.store(fn,std::memory_order_release);
}
void SetGuideSuppressMouseCallback(GuideSuppressMouseFn fn)noexcept{
    guideSuppressMouseCallback.store(fn,std::memory_order_release);
}
void SetExternalPenActiveCallback(ExternalPenActiveFn fn)noexcept{
    externalPenActiveCallback.store(fn,std::memory_order_release);
}
bool HasActivePenStroke()noexcept{
    {
        Borrow borrow;
        if(borrow.s&&borrow.s->penStrokeActive.load(std::memory_order_acquire))return true;
    }
    const auto extFn=externalPenActiveCallback.load(std::memory_order_acquire);
    return extFn&&extFn();
}
bool IsStylusMouseSuppressed(uint64_t nowQpc)noexcept{
    if(HasActivePenStroke())return true;
    const auto fn=guideSuppressMouseCallback.load(std::memory_order_acquire);
    if(!fn)return false;
    const uint64_t q=nowQpc?nowQpc:static_cast<uint64_t>(Now());
    return fn(q);
}
void SetGuideVisible(bool visible)noexcept{
    const bool prev=guideVisible.exchange(visible,std::memory_order_acq_rel);
    if(!visible&&prev){
        Borrow borrow;
        if(auto* s=borrow.s){
            if(s->guideFeed)s->guideFeed->Abort();
            if(s->penGuideFeed)s->penGuideFeed->Abort();
            s->guideProgress.PublishAbort();
            if(s->config.owner==GetCurrentThreadId()){
                s->activePenPointerId=0;
                s->activePenCanvas=nullptr;
                s->activePenDownQpc=0;
                s->activePenLastQpc=0;
                s->penStrokeActive.store(false,std::memory_order_release);
            }
        }
    }
}
bool GuideVisible()noexcept{
    return guideVisible.load(std::memory_order_acquire);
}
void StopCanvasArchive()noexcept{
    ErrorScope saved;auto s=latest.load();if(ArchiveOwner(s))s->archive.Close(ArchiveStop::Explicit,Now());
}
void KeepCanvasArchiveAfterRefusal(uint64_t sequence,HWND capture)noexcept{
    ErrorScope saved;Borrow b;if(!ArchiveOwner(b.s)||!sequence||!b.s->mouse)return;
    Packet p{};const auto& evidence=b.s->mouse->EvidenceRecords();
    if(!evidence.Read(sequence-1,p)||p.sequence!=sequence||p.session!=b.s->serial||
       p.source!=Source::MouseLowLevel||p.message!=WM_LBUTTONUP||GetForegroundWindow()!=b.s->config.root)return;
    b.s->archive.StartTail(sequence,p.observedQpc,p.x,p.y,capture,Now());
}
void EndCanvasArchiveReleaseScope(uint64_t sequence)noexcept{
    ErrorScope saved;auto s=latest.load();if(s&&s->config.canvasArchive&&s->config.owner==GetCurrentThreadId())s->archive.EndNativeUp(sequence);
}
void FinishCanvasArchiveHeldGesture(uint64_t session,uint64_t sequence,HWND canvas,HWND capture,const POINT* initialHeld)noexcept{
    ErrorScope saved;Borrow b;
    if(!ArchiveOwner(b.s)||!b.s->mouse||!sequence||b.s->serial!=session||b.s->archive.canvas!=canvas||
       GetForegroundWindow()!=b.s->config.root||!capture||GetCapture()!=capture)return;
    Packet p{};
    if(!b.s->mouse->EvidenceRecords().Read(sequence-1,p)||p.sequence!=sequence||p.session!=session||
       p.source!=Source::MouseLowLevel||p.message!=WM_LBUTTONDOWN||
       !(p.fields&MouseHitScope)||p.mouseHitScope!=uint32_t(MouseScope::Canvas)||p.targetWindow!=UINT_PTR(canvas))return;
    b.s->archive.FinishHeldAfterMiss(sequence,p.observedQpc,p.sourceTime,p.x,p.y,capture,Now(),initialHeld);
}
void ObserveDetachedDispatch(const MSG* input)noexcept{
    ErrorScope saved;auto s=latest.load();if(!ArchiveOwner(s))return;
    MSG m{};if(CopyMessage(input,m))ArchiveWindowEvent(*s,m.hwnd,m.message,m.wParam,m.lParam);
}
void SetBoundaryPolicy(BoundaryPolicy policy)noexcept{ErrorScope saved;boundaryPolicy.store(policy,std::memory_order_release);}
bool ObserveBoundary(HWND window,UINT message,WPARAM wp,LPARAM lp,BoundaryOrigin origin)noexcept{
    ErrorScope saved;Borrow borrow;
    if(!borrow.s){auto prior=latest.load();if(ArchiveOwner(prior))ArchiveWindowEvent(*prior,window,message,wp,lp);return false;}
    auto& s=*borrow.s;
    if(message!=WM_CAPTURECHANGED&&ArchiveOwner(&s))ArchiveWindowEvent(s,window,message,wp,lp);
    if(!s.config.continuous||GetCurrentThreadId()!=s.config.owner||!window||origin==BoundaryOrigin::None||origin==BoundaryOrigin::Source||
        window==s.config.panel||IsChild(s.config.panel,window))return false;
    DWORD process=0;if(GetWindowThreadProcessId(window,&process)!=s.config.owner||process!=GetCurrentProcessId()||RootOwner(window)!=s.config.root)return false;
    // Clicking our own OFF panel must still drain an already-recorded native
    // UP. These messages target the OLD canvas/root rather than the panel.
    HWND nextFocus=nullptr;
    if(message==WM_KILLFOCUS)nextFocus=reinterpret_cast<HWND>(wp);
    else if(message==WM_ACTIVATE&&LOWORD(wp)==WA_INACTIVE&&HIWORD(wp)==0)nextFocus=reinterpret_cast<HWND>(lp);
    if(nextFocus&&(nextFocus==s.config.panel||IsChild(s.config.panel,nextFocus))){
        DWORD nextProcess=0;
        if(GetWindowThreadProcessId(nextFocus,&nextProcess)==s.config.owner&&nextProcess==GetCurrentProcessId())return false;
    }
    BoundaryInfo info{};info.origin=origin;info.cause=OwnerCause(s,window,message);if(info.cause==BoundaryCause::None)return false;
    info.window=window;info.message=message;info.wParam=wp;info.lParam=lp;info.qpc=static_cast<uint64_t>(Now());info.epoch=s.contextEpoch.load();
    const auto at=s.mouse->Records().Status();info.published=at.published;info.released=at.released;
    const auto policy=boundaryPolicy.load(std::memory_order_acquire);const bool expected=policy&&!policy(info);
    if(message==WM_CAPTURECHANGED&&ArchiveOwner(&s))ArchiveWindowEvent(s,window,message,wp,lp,expected);
    if(expected)return false;
    return ApplyFence(s,info);
}
Snapshot Status()noexcept{
    ErrorScope saved;Snapshot out{};const auto s=latest.load();if(!s)return out;
    const auto& a=s->archive;out.canvasArchiveRequested=s->config.canvasArchive;
    out.canvasArchiveArmed=a.Open();out.canvasArchiveActive=a.Tail();out.canvasArchiveSaved=a.saved.load();
    const auto progress=a.progress.load(std::memory_order_acquire);
    out.canvasArchiveStrokes=(progress>>32)&0x7fffffffu;out.canvasArchivePoints=progress&0xffffffffu;out.canvasArchiveOpenStroke=(progress>>63)!=0;
    out.sourceJournalOverflow=s->sourceJournalOverflow.load();
    out.canvasArchiveStopReason=static_cast<unsigned>(a.reason.load());
    out.phase=s->phase.load();out.session=s->serial;out.error=s->error.load();out.early=s->earlyCount.load();out.removed=s->removedCount.load();
    out.dispatched=s->dispatchCount.load();out.penSamples=s->penCount.load();out.overflow=s->hostOverflow.load();out.cursorResources=s->resourcePublished.load();
    out.tipDisplayReplaced=s->tipDisplayReplaced.load();out.tipModeChanges=s->tipModeChanges.load();out.tipModeInitial=s->tipModeInitial.load();out.tipModeLastObserved=s->tipModeLastObserved.load();
    out.continuous=s->config.continuous;out.released=s->released.load();out.buffered=s->buffered.load();out.evidenceTruncated=s->evidenceTruncated.load();
    out.diagnosticTruncated=s->diagnosticTruncated.load()||s->hostOverflow.load()||s->resourceFailures.load()||s->penFailures.load();
    const auto fence=s->fenceState.load(std::memory_order_acquire);out.fenced=fence!=0;if(fence==2)out.boundary=s->boundary;
    if(out.phase==Phase::Recording&&!out.continuous){const auto now=Now(),deadline=s->deadline.load();out.remaining=now<deadline?static_cast<unsigned>((deadline-now+s->frequency-1)/s->frequency):0;}
    if(out.phase!=Phase::Preparing)wcscpy_s(out.output,s->path);
    return out;
}
void Removed(const MSG* input)noexcept{
    if(!Active()){ObserveDetachedDispatch(input);return;}ErrorScope saved;Borrow borrow;MSG message{};
    if(!borrow.s||!CopyMessage(input,message))return;
    if(borrow.s->config.continuous&&ObserveBoundary(message.hwnd,message.message,message.wParam,message.lParam,BoundaryOrigin::Removed))return;
    if(!Admit(*borrow.s,message))return;
    auto& s=*borrow.s;const auto token=++s.messageToken;++s.removedCount;Append(s,message,1,token,Now());
    if(message.message==WM_POINTERDOWN||message.message==WM_POINTERUP||message.message==WM_POINTERUPDATE||message.message==WM_POINTERCAPTURECHANGED){
        // Phase 3.2 + Tier 2.6:
        // - Diagnostic sessions capture PT_PEN into bounded 32K penReader journal.
        // - Persistent sessions stream coalesced PT_PEN history (pressure + eraser)
        //   read-only into wait-free penGuideFeed for immediate DComp stroke preview
        //   without mutating any native WM_POINTER* message.
        if(s.config.persistentSession){
            ObservePersistentPenRemoved(s,message);
        }else if(message.message!=WM_POINTERCAPTURECHANGED){
            const UINT32 pointerId=GET_POINTERID_WPARAM(message.wParam);
            POINTER_INPUT_TYPE pointerType=PT_POINTER;
            if(GetPointerType(pointerId,&pointerType)&&pointerType==PT_PEN){
                const auto result=s.penReader->Capture(pointerId,token,message.message,static_cast<uint64_t>(Now()),*s.pen,message.hwnd);
                s.penCount.fetch_add(result.stored);if(result.outcome!=HistoryOutcome::Recorded)++s.penFailures;
            }
        }
    }
}
DispatchToken Begin(const MSG* input)noexcept{
    if(!Active())return {};ErrorScope saved;Borrow borrow;MSG message{};
    const bool copied=CopyMessage(input,message),admitted=borrow.s&&copied&&Admit(*borrow.s,message);
    if(borrow.s&&copied){
        if(borrow.s->config.continuous)ObserveBoundary(message.hwnd,message.message,message.wParam,message.lParam,BoundaryOrigin::Dispatch);
        else if(ContextBoundary(*borrow.s,message))++borrow.s->contextEpoch;
    }
    DispatchToken token{};token.message=message;token.began=Now();token.scope=++dispatchSerial;token.depth=++dispatchDepth;token.thread=GetCurrentThreadId();
    // Even a timer/panel/invalid nested message hides the outer mouse frame.
    const bool allowed=admitted&&borrow.s->fenceState.load(std::memory_order_acquire)==0;
    if(token.depth<=DispatchDepthLimit)dispatchFrames[token.depth-1]={message,allowed?borrow.s:nullptr,token.scope,static_cast<uint64_t>(GetMessageExtraInfo()),token.began};
    if(!allowed)return token;
    auto& s=*borrow.s;token.id=++s.dispatchToken;++s.dispatchCount;Append(s,message,2,token.id,token.began);
    token.session=borrow.Detach();return token;
}
void End(DispatchToken& token,bool completed,LRESULT result)noexcept{
    if(!token.scope&&!token.session)return;ErrorScope saved;
    if(token.thread!=GetCurrentThreadId())return;
    if(token.session){
        auto& s=*static_cast<Session*>(token.session);
        const auto returned=Now();
        Append(s,token.message,3,token.id,returned,completed,result);
        if(s.config.persistentSession&&s.activePenPointerId!=0&&s.activePenDownQpc!=0&&
           (token.message.message==WM_POINTERDOWN||token.message.message==WM_POINTERUPDATE||token.message.message==WM_POINTERUP)){
            const UINT32 pointerId=GET_POINTERID_WPARAM(token.message.wParam);
            if(pointerId==s.activePenPointerId){
                const bool isUp=(token.message.message==WM_POINTERUP);
                if(completed&&s.activePenLastQpc>=s.activePenDownQpc){
                    if(isUp){
                        if(const auto endCb=penStrokeEndCallback.load(std::memory_order_acquire))endCb();
                    }
                    s.guideProgress.PublishProgress(s.activePenCanvas,s.activePenDownQpc,s.activePenLastQpc,isUp);
                }else if(!completed){
                    s.guideProgress.PublishAbort();
                }
                if(isUp||!completed){
                    s.activePenPointerId=0;s.activePenCanvas=nullptr;s.activePenDownQpc=0;s.activePenLastQpc=0;
                    s.penStrokeActive.store(false,std::memory_order_release);
                }
            }
        }
        if(s.releaseScope && token.scope==s.releaseScope){
            if(completed && token.depth==1 && dispatchDepth==1 && dispatchFrames[0].scope==token.scope &&
               dispatchFrames[0].session==&s && token.message.message==WM_LBUTTONUP &&
               s.contextEpoch==s.releaseEpoch && !s.fenceState.load() && !s.stop.load() &&
                current.load()==&s && returned>=token.began){
                s.releaseReturned=static_cast<uint64_t>(returned);
                BrushLabTabWindow::OuterReturn(s.serial,s.releaseSequence,s.releaseReturned);
                BrushLabDocumentWindow::OuterReturn(s.serial,s.releaseSequence,s.releaseReturned);
            }
            s.releaseScope=0;
        }
        token.session=nullptr;
        borrowers.fetch_sub(1,std::memory_order_seq_cst);
    }
    if(token.scope){
        if(dispatchDepth==token.depth&&(token.depth>DispatchDepthLimit||dispatchFrames[token.depth-1].scope==token.scope)){
            if(token.depth<=DispatchDepthLimit)dispatchFrames[token.depth-1]={};--dispatchDepth;
        }else dispatchDepth=0; // A malformed/unbalanced scope must never reveal an outer mouse.
        token.scope=0;
    }
}
void Cursor(HCURSOR cursor,uint32_t caller)noexcept{
    if(!Active())return;ErrorScope saved;Borrow borrow;if(!borrow.s||GetCurrentThreadId()!=borrow.s->config.owner)return;
    ++borrow.s->cursorCalls;TakeCursor(*borrow.s,cursor,1,caller);
}
void TipState(bool enabled)noexcept{
    ErrorScope saved;AcquireSRWLockExclusive(&tipModeLock);tipMode=enabled;
    {Borrow borrow;if(borrow.s&&GetCurrentThreadId()==borrow.s->config.owner){
        auto& s=*borrow.s;
        if(s.tipModeLastObserved.exchange(enabled)!=enabled){++s.tipModeChanges;s.tipLastModeChange=Now();}
    }}
    ReleaseSRWLockExclusive(&tipModeLock);
}
void TipDisplayReplaced()noexcept{
    if(!Active())return;ErrorScope saved;Borrow borrow;
    if(!borrow.s||GetCurrentThreadId()!=borrow.s->config.owner)return;
    auto& s=*borrow.s;const auto now=Now();
    if(s.tipDisplayReplaced.fetch_add(1)==0)s.tipFirstReplace=now;
    s.tipLastReplace=now;
}
bool IsPromotedMouse(uint64_t extraInfo)noexcept{return (extraInfo&0xffffff00ull)==0xff515700ull;}
bool CurrentDispatch(MSG& message,uint64_t& extraInfo,unsigned& depth)noexcept{
    ErrorScope saved;if(!Active())return false;Borrow borrow;
    if(!borrow.s||GetCurrentThreadId()!=borrow.s->config.owner||!dispatchDepth||dispatchDepth>DispatchDepthLimit)return false;
    const auto& frame=dispatchFrames[dispatchDepth-1];if(frame.session!=borrow.s)return false;
    message=frame.message;extraInfo=frame.extra;depth=dispatchDepth;return true;
}
bool BeginMouseRead(HWND exactCanvas,MouseRead& out)noexcept{
    ErrorScope saved;if(out.opaque||!exactCanvas||!Active())return false;
    Borrow borrow;if(!borrow.s||GetCurrentThreadId()!=borrow.s->config.owner||!dispatchDepth||dispatchDepth>DispatchDepthLimit)return false;
    if(borrow.s->config.continuous&&borrow.s->mouse->HasInterruptingBoundary())SourceFence(*borrow.s,borrow.s->mouse->Status());
    if(borrow.s->fenceState.load(std::memory_order_acquire))return false;
    const auto& frame=dispatchFrames[dispatchDepth-1];const auto& m=frame.message;
    if(frame.session!=borrow.s||m.hwnd!=exactCanvas||IsPromotedMouse(frame.extra)||
        (m.message!=WM_MOUSEMOVE&&m.message!=WM_LBUTTONDOWN&&m.message!=WM_LBUTTONUP))return false;
    const auto status=borrow.s->mouse->Records().Status();
    out.session=borrow.s->serial;out.begin=status.begin;out.published=status.published;out.overflow=status.overflow;out.sealed=status.sealed;
    out.contextEpoch=borrow.s->contextEpoch;
    out.dispatch=m;out.dispatchExtra=frame.extra;out.depth=dispatchDepth;out.owner=borrow.s->config.owner;out.dispatchQpc=frame.began;
    out.dispatchScope=frame.scope;
    ++borrow.s->mouseLeases;out.opaque=borrow.Detach();return true;
}
bool ReadMouse(const MouseRead& read,uint64_t index,BrushLabInput::Packet& out)noexcept{
    ErrorScope saved;if(!read.opaque||GetCurrentThreadId()!=read.owner||index<read.begin||index>=read.published)return false;
    auto& s=*static_cast<Session*>(read.opaque);
    if(s.config.continuous&&s.mouse&&s.mouse->HasInterruptingBoundary())SourceFence(s,s.mouse->Status());
    if(s.fenceState.load(std::memory_order_acquire))return false;
    if(s.serial!=read.session||s.contextEpoch!=read.contextEpoch||!s.mouse)return false;
    return s.config.continuous?s.mouse->ReadForConsumer(index,out,read.owner):s.mouse->Records().Read(index,out);
}
bool RecentOutsideDown(const MouseRead& read,uint64_t downSequence,uint64_t context,
                       uint64_t downQpc,BrushLabInput::Packet& out)noexcept{
    ErrorScope saved;
    if(!read.opaque||GetCurrentThreadId()!=read.owner)return false;
    auto& s=*static_cast<Session*>(read.opaque);
    if(!s.config.continuous||!s.mouse||!s.mouseLeases||s.serial!=read.session||
       s.contextEpoch!=read.contextEpoch||s.fenceState.load(std::memory_order_acquire))return false;
    const auto end=s.mouse->LatestOutsideDownEnd();
    if(end<=downSequence||end<=read.begin)return false;
    BrushLabInput::Packet packet{};
    if(!s.mouse->Records().Read(end-1,packet)||packet.sequence!=end||packet.session!=read.session||
       packet.context!=context||packet.observedQpc<downQpc||packet.message!=WM_LBUTTONDOWN||
       packet.source!=BrushLabInput::Source::MouseLowLevel||!(packet.fields&BrushLabInput::MouseHitScope)||
       packet.mouseHitScope!=unsigned(BrushLabInput::MouseScope::NonCanvas)||!packet.targetWindow)return false;
    out=packet;
    return true;
}
OutsideStroke ReadOutsideStroke(const MouseRead& read,const Packet& click)noexcept{
    ErrorScope saved;
    if(!read.opaque || GetCurrentThreadId()!=read.owner || click.session!=read.session || !click.sequence)return {};
    auto& s=*static_cast<Session*>(read.opaque);
    if(!s.config.continuous || !s.mouse || !s.mouseLeases || s.serial!=read.session ||
       s.contextEpoch!=read.contextEpoch || s.fenceState.load(std::memory_order_acquire))return {};
    Packet original{};
    if(!s.mouse->Records().Read(click.sequence-1,original) || original.sequence!=click.sequence ||
       original.session!=click.session || original.context!=click.context || original.observedQpc!=click.observedQpc ||
       original.targetWindow!=click.targetWindow)return {};
    return SourceOfOutsideClick(s,original);
}
OutsideStroke PinStoppedOutsideStroke(const MouseRead& read,const Packet& click,const BoundStrokeStart& start)noexcept{
    if(!start.sequence || !start.canvas || !start.qpc)return {};
    const auto checked=ReadOutsideStroke(read,click);
    if(checked.session!=start.session || checked.context!=start.context ||
       checked.downSequence!=start.sequence || checked.downHit!=start.canvas ||
       checked.downQpc!=start.qpc || checked.clickSequence!=click.sequence)return {};
    auto& s=*static_cast<Session*>(read.opaque);
    if(s.stoppedStroke.downSequence)return {};
    s.stoppedStroke=checked;
    return checked;
}
bool AckMouse(const MouseRead& read,uint64_t before)noexcept{
    ErrorScope saved;if(!read.opaque||GetCurrentThreadId()!=read.owner||before<read.begin||before>read.published)return false;
    auto& s=*static_cast<Session*>(read.opaque);
    if(s.config.continuous&&s.mouse&&s.mouse->HasInterruptingBoundary())SourceFence(s,s.mouse->Status());
    if(s.fenceState.load(std::memory_order_acquire))return false;
    if(s.serial!=read.session||s.contextEpoch!=read.contextEpoch||!s.mouse||!s.mouseLeases)return false;
    if(s.config.continuous&&before>s.mouse->Records().Status().readThrough)return false;
    s.acknowledged=(std::max)(s.acknowledged,before);return true;
}
void TrackReleaseReturn(const MouseRead& read,uint64_t upSequence)noexcept{
    ErrorScope saved;
    if(!read.opaque || GetCurrentThreadId()!=read.owner || read.depth!=1 || dispatchDepth!=1 ||
       upSequence<=read.begin || upSequence>read.published)return;
    auto& s=*static_cast<Session*>(read.opaque);
    const auto& frame=dispatchFrames[0];
    if(frame.session!=&s || frame.scope!=read.dispatchScope || frame.message.message!=WM_LBUTTONUP ||
       !s.config.continuous || !s.mouse || !s.mouseLeases || s.serial!=read.session || s.stop.load() ||
       s.contextEpoch!=read.contextEpoch || s.fenceState.load() || s.acknowledged!=upSequence)return;
    Packet up{};
    if(!s.mouse->Records().Read(upSequence-1,up) || up.source!=Source::MouseLowLevel ||
       up.session!=read.session || up.sequence!=upSequence || up.message!=WM_LBUTTONUP ||
       up.sourceTime!=frame.message.time || up.extraInfo!=frame.extra ||
       up.x!=frame.message.pt.x || up.y!=frame.message.pt.y || !up.observedQpc ||
       up.observedQpc>static_cast<uint64_t>(frame.began))return;
    s.releaseScope=frame.scope;
    s.releaseSequence=upSequence;
    s.releaseEpoch=read.contextEpoch;
    s.releaseReturned=0;
}
uint64_t ReleaseReturnQpc(uint64_t session,uint64_t upSequence)noexcept{
    if(!session || !upSequence)return 0;
    ErrorScope saved;
    Borrow borrow;
    auto* s=borrow.s;
    if(!s || GetCurrentThreadId()!=s->config.owner || s->serial!=session || s->releaseSequence!=upSequence ||
       s->contextEpoch!=s->releaseEpoch || s->fenceState.load() || s->error.load() || s->stop.load())return 0;
    return s->releaseReturned;
}
void EndMouseRead(MouseRead& read)noexcept{
    ErrorScope saved;if(!read.opaque||GetCurrentThreadId()!=read.owner)return;
    auto& s=*static_cast<Session*>(read.opaque);read.opaque=nullptr;
    if(--s.mouseLeases==0&&s.config.continuous&&s.mouse){
        if(!s.mouse->Reclaim(s.acknowledged,read.owner)){s.error=ERROR_INVALID_DATA;s.stop=true;}
        UpdateMouseSummary(s,s.mouse->Status());
    }
    borrowers.fetch_sub(1,std::memory_order_seq_cst);
}
#ifdef BRUSHLAB_TRACE_TESTS
bool TestAccess::BeginSession(const Configuration& config,size_t mouseCapacity,size_t evidenceCapacity){
    if(current.load()||borrowers.load())return false;auto s=new Session();s->config=config;s->serial=1;retained[0]=s;latest=s;Prepare(*s,mouseCapacity,evidenceCapacity);s->begin=Now();s->deadline=s->begin.load()+s->frequency*config.durationMs/1000;Publish(*s);return true;
}
void TestAccess::Detach(){current=nullptr;}
bool TestAccess::Drained(){return borrowers.load()==0;}
unsigned TestAccess::InspectHost(unsigned kind){unsigned count=0;auto s=latest.load();for(uint64_t i=0;i<s->hostPublished.load();++i)if(s->events[static_cast<size_t>(i)].kind==kind)++count;return count;}
bool TestAccess::AppendMouse(BrushLabInput::Packet packet){
    auto s=latest.load();if(!s||!s->mouse)return false;auto& journal=const_cast<Journal&>(s->mouse->Records());const auto owner=GetCurrentThreadId();
    if(!journal.BindWriter(owner))return false;
    if(s->mouse->evidence_)s->mouse->evidence_->BindWriter(owner);
    const bool result=s->mouse->Append(packet,owner);
    UpdateMouseSummary(*s,s->mouse->Status());return result;
}
uint64_t TestAccess::MouseBegin(){auto s=latest.load();return s&&s->mouse?s->mouse->Records().Status().begin:0;}
bool TestAccess::ContinuesAt(uint64_t elapsedMs){auto s=latest.load();return s&&SourceOpen(*s,s->begin.load()+static_cast<int64_t>(elapsedMs)*s->frequency/1000);}
bool TestAccess::WriteMouseEvidence(){
    auto s=latest.load();if(!s||!s->mouse||GetCurrentThreadId()!=s->config.owner)return false;
    wcscpy_s(s->path,s->config.output);wchar_t name[100]{};swprintf_s(name,L"mouse-scope-fixture-%lu.csv",GetCurrentProcessId());
    return WriteJournal(*s,s->mouse->EvidenceRecords(),name);
}
bool TestAccess::WriteMouseSuffix(){
    auto s=latest.load();if(!s||!s->mouse||GetCurrentThreadId()!=s->config.owner||borrowers.load())return false;
    auto& journal=const_cast<Journal&>(s->mouse->Records());if(!journal.Seal(GetCurrentThreadId()))return false;
    wcscpy_s(s->path,s->config.output);wchar_t name[100]{};swprintf_s(name,L"mouse-suffix-fixture-%lu.csv",GetCurrentProcessId());return WriteRetainedSuffix(*s,name);
}
void TestAccess::SourceBoundary(BrushLabInput::Packet packet){
    auto s=latest.load();if(!s||!s->mouse)return;AppendMouse(packet);auto status=s->mouse->Status();status.boundaryReason=static_cast<Boundary>(packet.message);
    status.boundaryQpc=packet.observedQpc;status.boundaryPublished=status.journal.published;status.boundaryReleased=status.journal.released;SourceFence(*s,status);
}
bool TestAccess::SaveSession(){
    auto s=latest.load();
    const auto owner=GetCurrentThreadId();
    if(!s || !s->mouse || current.load() || borrowers.load() || s->config.owner!=owner ||
       !s->mouse->journal_.Seal(owner) || (s->mouse->evidence_ && !s->mouse->evidence_->Seal(owner)) ||
       !s->pen->Seal(owner))return false;
    wcscpy_s(s->path,s->config.output);
    return Save(*s);
}
void TestAccess::Finish(){auto s=latest.load();if(borrowers.load())throw 1;FreeBuffers(*s);delete s;latest=nullptr;retained[0]=nullptr;}
#endif
}
