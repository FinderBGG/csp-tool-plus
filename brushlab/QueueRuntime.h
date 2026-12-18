#pragma once
// Included inside Runtime's private namespace after capture primitives.
// Every native target remains private to the independently pinned filter.
BrushLabQueueProfile::EnqueueFunction queueEnqueueOriginal=nullptr;
BrushLabQueueProfile::StartFunction queueStartOriginal=nullptr;
BrushLabQueueProfile::CancelFunction queueCancelOriginal=nullptr;
BrushLabQueueProfile::SyncFunction queueSyncOriginal=nullptr;
thread_local BrushLabQueue::State queueState;
thread_local BrushLabQueue::Counters queueReported;
thread_local BrushLabPreviewPace::State previewPacer;
thread_local BrushLabPreviewPace::Counters previewPacerReported;
thread_local bool previewPaceTimerArmed=false;
std::atomic<uint64_t> queueDispatchCounter{0};
struct QueueDispatchFrame {
    QueueDispatchFrame* previous=nullptr;uint64_t id=0,epoch=0;unsigned depth=0;
    bool entered=false;BrushLabQueue::SharedPair manager{},requests[8]{};unsigned requestCount=0;
};
thread_local QueueDispatchFrame* queueDispatch=nullptr;
struct QueueGeneratorFrame {QueueGeneratorFrame* previous=nullptr;void* self=nullptr;bool known=false,entryBlocked=true;};
thread_local QueueGeneratorFrame* queueGenerator=nullptr;
struct QueueEnqueueFrame {QueueEnqueueFrame* previous=nullptr;void* manager=nullptr;BrushLabQueue::SharedPair borrowed{};BrushLabQueue::SharedPair routeManager{};uint64_t epoch=0,scope=0,revision=0;bool admitted=false,routeClosed=false;BrushLabQueueObserver::Metric refusal=BrushLabQueueObserver::Metrics;};
thread_local QueueEnqueueFrame* queueEnqueue=nullptr;

void QueueRecord(BrushLabQueueObserver::Metric metric,uint64_t count=1,BrushLabQueueObserver::Metric extra=BrushLabQueueObserver::Metrics,BrushLabQueueObserver::Metric third=BrushLabQueueObserver::Metrics,unsigned mode=UINT32_MAX,uint32_t enqueueCaller=0)noexcept{
    if(!count)return;const auto error=GetLastError();const auto epoch=activeEpoch.load(std::memory_order_seq_cst);
    if(epoch&&RegisterEpoch(epoch)){
        const auto now=Qpc();BrushLabQueueObserver::Key key{};
        if(queueDispatch){key.dispatch=queueDispatch->id;key.parent=queueDispatch->previous?queueDispatch->previous->id:0;key.depth=queueDispatch->depth;}
        key.thread=GetCurrentThreadId();key.mode=mode==UINT32_MAX?(previewEpoch.load()?1:0):mode;
        // No classification or native object access before capture admission.
        const auto joint=metric==BrushLabQueueObserver::Enqueue?BrushLabQueueObserver::EnqueueJoint(enqueueCaller,key.mode,extra==BrushLabQueueObserver::EligibleEnqueue,third):BrushLabQueueObserver::Metrics;
        previewQueue.Add(key,now,metric,count,extra,third,joint);writers.fetch_sub(1,std::memory_order_seq_cst);
    }SetLastError(error);
}
void QueueReportPolicy()noexcept{
    using namespace BrushLabQueueObserver;const auto current=queueState.counters;
    const auto deferred=current.deferred-queueReported.deferred,flush=current.flushes-queueReported.flushes;
    previewDeferredStarts.fetch_add(deferred,std::memory_order_relaxed);previewQueueFlushes.fetch_add(flush,std::memory_order_relaxed);
    QueueRecord(DeferredStart,deferred);QueueRecord(Flush,flush);
    const Metric mapped[]={FlushDispatch,FlushConsumer,FlushConsumer,FlushUnknown,FlushManager,FlushMode,FlushMode,RetainRefused,StartException};
    static_assert(_countof(mapped)==BrushLabQueue::ReasonCount,"Every policy reason needs a CSV mapping");
    for(unsigned n=0;n<BrushLabQueue::ReasonCount;++n)QueueRecord(mapped[n],current.reasons[n]-queueReported.reasons[n]);
    queueReported=current;
}
int QueueOriginalStart(void* manager){
    QueueReportPolicy();++previewNativeStarts;QueueRecord(BrushLabQueueObserver::NativeStart);
    return static_cast<int>(queueStartOriginal(manager));
}
bool QueueRetain(BrushLabQueue::SharedPair* destination,const BrushLabQueue::SharedPair* source){return BrushLabQueueProfile::Retain(hostBase,destination,source);}
void QueueRelease(BrushLabQueue::SharedPair* owned){BrushLabQueueProfile::Release(hostBase,owned);}
const BrushLabQueue::Ops QueueOps{QueueRetain,QueueRelease,QueueOriginalStart};
bool PreviewPaceOwner()noexcept{return previewOwner.load()&&previewOwner.load()==GetCurrentThreadId();}
bool PreviewPaceHasPending()noexcept{return PreviewPaceOwner()&&previewPacer.HasPending();}
void PreviewPaceCancelTimer()noexcept{
    if(previewPaceTimerArmed&&pacingHost.load()){KillTimer(reinterpret_cast<HWND>(pacingHost.load()),PreviewPaceTimerId);previewPaceTimerArmed=false;}
}
void PreviewPaceReport()noexcept{
    const auto cur=previewPacer.counters;
    const auto def=cur.deferredStarts-previewPacerReported.deferredStarts;
    const auto fl=cur.flushes-previewPacerReported.flushes;
    previewDeferredStarts.fetch_add(def,std::memory_order_relaxed);
    previewQueueFlushes.fetch_add(fl,std::memory_order_relaxed);
    QueueRecord(BrushLabQueueObserver::DeferredStart,def);
    QueueRecord(BrushLabQueueObserver::Flush,fl);
    previewPacerReported=cur;
}
void PreviewPaceFlush(BrushLabPreviewPace::Reason reason)noexcept{
    if(!PreviewPaceHasPending())return;
    const auto error=GetLastError();
    bool cancelTimer=false;
    __try{
        previewPacer.Flush(reason,Qpc(),cancelTimer);
    }__finally{
        if(cancelTimer)PreviewPaceCancelTimer();
        PreviewPaceReport();
        SetLastError(error);
    }
}
void CALLBACK PreviewPaceTimerProc(HWND host,UINT message,UINT_PTR id,DWORD)noexcept{
    const auto error=GetLastError();
    if(message==WM_TIMER&&host==reinterpret_cast<HWND>(pacingHost.load())&&id==PreviewPaceTimerId&&PreviewPaceOwner()){
        PreviewPaceCancelTimer();
        PreviewPaceFlush(BrushLabPreviewPace::Reason::Timer);
    }
    SetLastError(error);
}
void PreviewPaceArmTimer(unsigned delayMs)noexcept{
    const auto host=reinterpret_cast<HWND>(pacingHost.load());
    if(!host)return;
    if(SetTimer(host,PreviewPaceTimerId,delayMs,PreviewPaceTimerProc))previewPaceTimerArmed=true;
}
bool QueueMessageOwner(const MSG* input)noexcept{
    const auto error=GetLastError();bool valid=false;
    __try{DWORD pid=0;const auto tid=GetWindowThreadProcessId(input->hwnd,&pid);valid=tid==GetCurrentThreadId()&&pid==GetCurrentProcessId();}
    __except(EXCEPTION_EXECUTE_HANDLER){valid=false;}SetLastError(error);return valid;
}
void QueueDispatchBegin(QueueDispatchFrame& frame,const MSG* input){
    const auto error=GetLastError();frame.previous=queueDispatch;frame.id=++queueDispatchCounter;frame.depth=frame.previous?frame.previous->depth+1:1;frame.epoch=previewEpoch.load();
    const bool allow=frame.epoch&&previewOwner.load()==GetCurrentThreadId()&&frame.depth==1&&QueueMessageOwner(input);
    queueDispatch=&frame;frame.entered=true;queueState.Enter(frame.epoch,frame.id,allow);QueueReportPolicy();SetLastError(error);
}
void QueueDispatchEnd(QueueDispatchFrame& frame){
    if(!frame.entered)return;const auto error=GetLastError();
    __try{queueState.Leave();}
    __finally{QueueReportPolicy();queueDispatch=frame.previous;frame.entered=false;SetLastError(error);}
}
bool QueueBoundaryBegin(BrushLabQueue::Reason reason=BrushLabQueue::Reason::Consumer){
    if(!queueState.depth&&!queueState.HasPending())return false;
    const auto error=GetLastError();bool boundaryDone=false;
    __try{queueState.BeginBoundary(reason);boundaryDone=true;}
    __finally{if(!boundaryDone)queueState.EndBoundary();QueueReportPolicy();}
    SetLastError(error);return true;
}
void QueueBoundaryEnd(bool entered)noexcept{if(entered)queueState.EndBoundary();}
void QueueRootFlush(){if(!queueState.HasPending())return;const auto error=GetLastError();queueState.Flush(BrushLabQueue::Reason::Consumer);QueueReportPolicy();SetLastError(error);}
void QueueGeneratorBegin(QueueGeneratorFrame& frame,void* self,const void* event)noexcept{
    const auto error=GetLastError();frame.previous=queueGenerator;frame.self=self;
    if(previewEpoch.load()&&queueDispatch&&queueState.Allows(previewEpoch.load(),queueDispatch->id)){frame.entryBlocked=false;frame.known=BrushLabGenerator::ReadEntry(hostBase,self,event).vtableKnown;}
    queueGenerator=&frame;SetLastError(error);
}
void QueueGeneratorEnd(QueueGeneratorFrame& frame)noexcept{queueGenerator=frame.previous;}
bool QueueRequest(const BrushLabQueue::SharedPair* request,BrushLabQueue::SharedPair& pair)noexcept{
    const auto read=BrushLabQueueProfile::ReadRequestPair(request);pair=read.pair;return read.known;
}
bool QueueStateMatches(void* manager,const QueueDispatchFrame& dispatch,BrushLabQueueObserver::Metric* refusal=nullptr)noexcept{
    using namespace BrushLabQueueObserver;auto reject=[&](Metric reason){if(refusal)*refusal=reason;return false;};
    const auto state=BrushLabQueueProfile::ReadState(manager,hostBase);
    if(!state.known)return reject(RefuseStateUnknown);
    if(state.activeTask)return reject(RefuseActiveTask);
    if(state.activeRequest)return reject(RefuseActiveRequest);
    if(state.listCount>8)return reject(RefuseListCapacity);
    if(dispatch.manager.object&&dispatch.manager.object!=manager)return reject(RefuseManagerObject);
    for(unsigned n=0;n<state.listCount;++n){bool found=false;for(unsigned j=0;j<dispatch.requestCount;++j)if(dispatch.requests[j].object==state.items[n].object&&dispatch.requests[j].control==state.items[n].control)found=true;if(!found)return reject(RefuseForeignQueuedPair);}
    return true;
}
bool QueueAdmit(QueueEnqueueFrame& frame,void* manager,BrushLabQueue::SharedPair* request,uint32_t caller,uintptr_t slot,const BrushLabPreviewRoute::Proof* route=nullptr)noexcept{
    using namespace BrushLabQueueObserver;auto reject=[&](Metric reason){frame.refusal=reason;return false;};
    const auto epoch=previewEpoch.load();auto* dispatch=queueDispatch;
    if(!epoch)return reject(RefuseModeChanged);
    if(!dispatch)return reject(RefuseNoDispatch);
    if(!queueState.eligible)return reject(RefuseAllowsIneligible);
    if(queueState.depth!=1)return reject(RefuseAllowsDepth);
    if(queueState.barriers)return reject(RefuseAllowsBarrier);
    if(queueState.busy)return reject(RefuseAllowsBusy);
    if(!epoch||queueState.epoch!=epoch)return reject(RefuseAllowsEpoch);
    if(!dispatch->id||queueState.scope!=dispatch->id)return reject(RefuseAllowsScope);
    if(!route){
        if(!queueGenerator)return reject(RefuseGeneratorAbsent);
        if(!queueGenerator->known)return reject(queueGenerator->entryBlocked?RefuseGeneratorEntryBlocked:RefuseGeneratorUnknown);
        if(caller!=BrushLabProfileV2::Active().queue.EnqueueReturn)return reject(RefuseCaller);
    }
    if(previewOwner.load()!=GetCurrentThreadId())return reject(RefuseOwner);
    const auto holder=route?BrushLabQueueProfile::PairSnapshot{route->known,route->manager}:BrushLabQueueProfile::ReadManagerPairCurrent(slot,caller,manager,hostBase);if(!holder.known)return reject(RefuseHolder);
    if(dispatch->manager.object&&dispatch->manager.control!=holder.pair.control)return reject(RefuseManagerControl);
    if(!QueueStateMatches(manager,*dispatch,&frame.refusal))return false;
    BrushLabQueue::SharedPair requested{};if(!QueueRequest(request,requested))return reject(RefuseRequestUnknown);bool found=false;
    for(unsigned n=0;n<dispatch->requestCount;++n)if(dispatch->requests[n].object==requested.object){if(dispatch->requests[n].control!=requested.control)return reject(RefuseRequestControl);found=true;}
    if(!found){if(dispatch->requestCount==8)return reject(RefuseRequestCapacity);dispatch->requests[dispatch->requestCount++]=requested;}
    dispatch->manager=holder.pair;frame.manager=manager;frame.borrowed=holder.pair;frame.epoch=epoch;frame.scope=dispatch->id;frame.revision=queueState.revision;return true;
}
__declspec(noinline) uint64_t HookQueueEnqueue(void* manager,BrushLabQueue::SharedPair* request){
    if(!previewEpoch.load()&&!activeEpoch.load()&&!queueState.HasPending()&&!PreviewPaceHasPending())return queueEnqueueOriginal(manager,request);
    const auto error=GetLastError();Cost::Frame cost;Cost::Begin(cost,Cost::Enqueue,reinterpret_cast<uintptr_t>(_ReturnAddress()));if(cost.admitted){cost.event.manager=reinterpret_cast<uintptr_t>(manager);Cost::Request(cost,request);}++previewEnqueues;
    const auto caller=Caller(reinterpret_cast<uintptr_t>(_ReturnAddress()));
    const auto slot=reinterpret_cast<uintptr_t>(_AddressOfReturnAddress());auto* route=BrushLabPreviewRoute::current;
    BrushLabPreviewRoute::Proof proof{};bool closed=false;
    if(route){proof=BrushLabPreviewRoute::ReadCurrent(*route,slot,caller,hostBase,manager,request,true);closed=BrushLabPreviewRoute::Matches(*route,proof);if(closed){Cost::Route(cost,*route,proof);if(cost.admitted)cost.event.flags|=512;}route->consumed=true;}
    QueueEnqueueFrame frame;frame.previous=queueEnqueue;frame.routeClosed=closed;
    if(closed){frame.routeManager=proof.manager;frame.manager=manager;frame.epoch=previewEpoch.load();}
    const bool usePacer=closed&&previewEpoch.load()&&PreviewPaceOwner()&&pacingHost.load()&&pacingFrequency>0;
    frame.admitted=usePacer?true:QueueAdmit(frame,manager,request,caller,slot,closed?&proof:nullptr);
    const unsigned mode=previewEpoch.load()?1u:0u;
    QueueRecord(BrushLabQueueObserver::Enqueue,1,mode?(frame.admitted?BrushLabQueueObserver::EligibleEnqueue:BrushLabQueueObserver::RefusedEnqueue):BrushLabQueueObserver::Metrics,mode&&!frame.admitted?frame.refusal:BrushLabQueueObserver::Metrics,mode,caller);
    uint64_t result=0;bool boundaryEntered=false,costReturned=false;
    __try{
        if(!frame.admitted)boundaryEntered=QueueBoundaryBegin();
        queueEnqueue=&frame;Cost::Tick(cost);SetLastError(error);result=queueEnqueueOriginal(manager,request);costReturned=true;
    }__finally{
        __try{if(!usePacer&&closed&&frame.admitted)QueueRootFlush();}
        __finally{Cost::End(cost,costReturned,result);queueEnqueue=frame.previous;QueueBoundaryEnd(boundaryEntered);QueueReportPolicy();PreviewPaceReport();}
    }
    return result;
}
__declspec(noinline) uint64_t HookQueueStart(void* manager){
    if(!previewEpoch.load()&&!activeEpoch.load()&&!queueState.HasPending()&&!PreviewPaceHasPending())return queueStartOriginal(manager);
    const auto error=GetLastError();const auto caller=Caller(reinterpret_cast<uintptr_t>(_ReturnAddress()));
    if(activeEpoch.load()){using namespace BrushLabQueueObserver;
        const auto& q=BrushLabProfileV2::Active().queue;
        const auto source=caller==q.StartReturn?StartCallerEnqueue:caller==q.StartContReturn?StartCallerContinuation:caller==q.StartAltReturn?StartCallerAlternate:caller?StartCallerOtherHost:StartCallerUnknown;
        const auto scope=queueDispatch?(queueDispatch->depth==1?StartScopeOuter:StartScopeNested):StartScopeOutside;
        QueueRecord(StartCall,1,source,scope);
    }
    auto* frame=queueEnqueue;const auto epoch=previewEpoch.load();
    const auto startRet=BrushLabProfileV2::Active().queue.StartReturn;
    if(PreviewPaceOwner()&&((frame&&frame->routeClosed&&frame->routeManager.object==manager)||previewPacer.HasPending())){
        const bool verifiedRoute=frame&&frame->routeClosed&&frame->routeManager.object==manager&&
            epoch&&caller==startRet&&pacingHost.load()&&pacingFrequency>0;
        bool canPace=false;
        if(verifiedRoute){
            const auto state=BrushLabQueueProfile::ReadState(manager,hostBase);
            canPace=state.known&&!state.activeTask&&!state.activeRequest&&state.listCount<=8;
        }
        bool armTimer=false,cancelTimer=false;unsigned timerDelayMs=0;
        uint64_t result=0;SetLastError(error);
        __try{
            result=static_cast<uint32_t>(previewPacer.OnStart(
                manager,verifiedRoute?&frame->routeManager:nullptr,epoch,
                Qpc(),pacingFrequency,canPace,QueueOps,armTimer,timerDelayMs,cancelTimer));
        }__finally{
            if(cancelTimer)PreviewPaceCancelTimer();
            if(armTimer)PreviewPaceArmTimer(timerDelayMs);
            PreviewPaceReport();
        }
        return result;
    }
    const auto scope=queueDispatch?queueDispatch->id:0;
    const bool allow=frame&&frame->admitted&&frame->manager==manager&&frame->epoch==epoch&&frame->scope==scope&&frame->revision==queueState.revision&&caller==startRet&&queueDispatch&&QueueStateMatches(manager,*queueDispatch);
    uint64_t result=0;SetLastError(error);
    __try{result=static_cast<uint32_t>(queueState.Start(manager,allow?&frame->borrowed:nullptr,epoch,scope,allow,QueueOps));}
    __finally{QueueReportPolicy();}return result;
}
__declspec(noinline) uint64_t HookQueueCancel(void* manager,BrushLabQueue::SharedPair* request){
    if(!previewEpoch.load()&&!activeEpoch.load()&&!queueState.HasPending()&&!PreviewPaceHasPending())return queueCancelOriginal(manager,request);
    const auto error=GetLastError();++previewCancels;QueueRecord(BrushLabQueueObserver::Cancel);
    const bool known=queueGenerator&&queueGenerator->known&&queueDispatch&&queueDispatch->manager.object==manager&&Caller(reinterpret_cast<uintptr_t>(_ReturnAddress()))==BrushLabProfileV2::Active().queue.CancelReturn;
    if(!known&&queueState.HasPending()){queueState.Disable(BrushLabQueue::Reason::Consumer);QueueReportPolicy();}
    Cost::Frame cost;Cost::Begin(cost,Cost::Cancel,reinterpret_cast<uintptr_t>(_ReturnAddress()));if(cost.admitted){cost.event.manager=reinterpret_cast<uintptr_t>(manager);Cost::Request(cost,request);}
    uintptr_t result=0;bool returned=false;Cost::Tick(cost);SetLastError(error);
    __try{result=queueCancelOriginal(manager,request);returned=true;}__finally{Cost::End(cost,returned,result);}return result;
}
__declspec(noinline) uint64_t HookQueueSync(void* manager,BrushLabQueue::SharedPair* request){
    PreviewPaceFlush(BrushLabPreviewPace::Reason::Sync);
    const auto error=GetLastError();QueueRecord(BrushLabQueueObserver::Sync);
    const bool entered=QueueBoundaryBegin();SetLastError(error);
    uint64_t result=0;
    __try{result=queueSyncOriginal(manager,request);}
    __finally{QueueBoundaryEnd(entered);}
    return result;
}
