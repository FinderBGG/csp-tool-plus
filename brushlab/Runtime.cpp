#include "CostConnection.h"
#include "Runtime.h"
#include "BrushHostProfileV2.h"
#include "CoreModuleResolve.h"
#include "FirstMouseStart.h"
#ifdef BRUSHLAB_DOCUMENT_REGISTRY_EXPERIMENT
#include "DocumentProbe.h"
#endif
#include "TabWindowExperiment.h"
#include "DocumentWindow.h"
#include "Panel.h"
#include "TipCursor.h"
#include "LiveCanvasGuide.h"
#include "ActiveToolProbe.h"
#include "MouseBridge.h"
#include "StylusBridge.h"
#include "NativeStrokeObserve.h"
#include "R67EventProfile.h"
#include "InputTraceDispatch.h"
#include "NativeBoundaryForward.h"
#include "WindowScope.h"
#include "Profile.h"
#include "Summary.h"
#include "Coalescer.h"
#include "DragPolicy.h"
#include "Pacing.h"
#include "CpuCapture.h"
#include "OriginReader.h"
#include "RegionBuilder.h"
#include "ContentObserver.h"
#include "GeneratorProfile.h"
#include "GeneratorObserver.h"
#include "QueueObserver.h"
#include "QueueProfile.h"
#include "CostProfile.h"
#include "PreviewRoute.h"
#include "ActiveDrawingRow.h"
#include "DrawingProfile.h"
#include "OwnedBridge.h"
#include "RegionTail.h"
#include "PassiveTelemetry.h"
#include "PassivePenObserver.h"
#include "VramHostEngine.h"
#include "LiquifyAccelerator.h"
#include "SemanticAutoResolver.h"
#include "GpuBrushOutlineBus.h"
#include "LiveCanvasGuide.h"
#include "CspModBrushBridge.h"
#include "InkSampleStatus.h"
#include "OwnedBridgeProfile.h"
#include "AutoDrawControl.h"
#include "GpuCapacityPreparation.h"
#include "GpuPreparationService.h"
#include "GpuPreparationProfile.h"
#include "StageCost.h"
#include "StageProfile.h"
#include "QueueCoalescer.h"
#include "PreviewPacer.h"
#include <MinHook.h>
#include "IatPatch.h"
#include <windows.h>
#include <bcrypt.h>
#include <intrin.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>
#include <vector>
#include <algorithm>
#ifndef BRUSHLAB_BUILD_ID
#define BRUSHLAB_BUILD_ID private_unstamped
#endif
#define BRUSHLAB_STRING_INNER(x) #x
#define BRUSHLAB_STRING(x) BRUSHLAB_STRING_INNER(x)

namespace BrushLabRuntime { namespace {
using Root=uintptr_t(*)(void*,const void*);
using Content=uintptr_t(*)(void*,const void*);
using Present=uintptr_t(*)(void*,const void*,void*,const void*,const void*,double);
Root rootOriginal=nullptr;Content contentOriginal=nullptr;Present presentOriginal=nullptr;
BrushLabGeneratorProfile::NativeFunction generatorOriginal=nullptr;
decltype(&DispatchMessageW) dispatchOriginal=nullptr;
decltype(&BeginPaint) beginOriginal=nullptr;
decltype(&EndPaint) endOriginal=nullptr;
decltype(&GetPropW) propOriginal=nullptr;
decltype(&InvalidateRect) invalidateOriginal=nullptr;
decltype(&UpdateWindow) updateOriginal=nullptr;
decltype(&SetCursor) cursorOriginal=nullptr;
decltype(&GetUpdateRect) boundaryOriginal0=nullptr;
decltype(&GetUpdateRgn) boundaryOriginal1=nullptr;
decltype(&DefWindowProcW) boundaryOriginal2=nullptr;
decltype(&SendMessageTimeoutW) boundaryOriginal3=nullptr;
decltype(&GetMessageW) boundaryOriginal4=nullptr;
decltype(&SendNotifyMessageW) boundaryOriginal5=nullptr;
decltype(&SendMessageW) boundaryOriginal6=nullptr;
decltype(&PeekMessageW) boundaryOriginal7=nullptr;
decltype(&CallWindowProcW) boundaryOriginal8=nullptr;
decltype(&DestroyWindow) boundaryOriginal9=nullptr;
decltype(&ShowWindow) boundaryOriginal10=nullptr;
decltype(&MoveWindow) boundaryOriginal11=nullptr;
decltype(&SetWindowPos) boundaryOriginal12=nullptr;
decltype(&SetParent) boundaryOriginal13=nullptr;
decltype(&WaitForSingleObject) queueWaitOriginal=nullptr;
decltype(&WaitForSingleObjectEx) queueWaitExOriginal=nullptr;
decltype(&Sleep) queueSleepOriginal=nullptr;
decltype(&MsgWaitForMultipleObjects) queueMsgWaitOriginal=nullptr;
decltype(&MessageBoxW) queueMessageBoxOriginal=nullptr;
using QueueDragDrop=HRESULT(WINAPI*)(void*,void*,DWORD,DWORD*);QueueDragDrop queueDragDropOriginal=nullptr;
BrushLabIat::Transaction iatTransaction;
uintptr_t hostBase=0,mainBase=0;
bool coreBridgeActive=false;
CspModBrushBridgeV1 coreBridge{};
char pluginDllSha[65]{};
std::atomic<bool> enabled{false};
std::atomic<uint64_t> pacingEpoch{0};uint64_t pacingCounter=0;
std::atomic<DWORD> pacingOwner{0};std::atomic<uintptr_t> pacingHost{0};int64_t pacingFrequency=0;HRGN pacingRegion=nullptr,pacingScratch=nullptr;
decltype(&InvalidateRgn) pacingInvalidateRegion=&InvalidateRgn;
std::atomic<uint64_t> deferredInvalidations{0},flushedInvalidationCalls{0},pendingInvalidations{0},maxPendingAgeTicks{0},discardedDeadRequests{0},flushFailures{0},regionPrepareFailures{0};
thread_local unsigned pacingBarriers=0,pacingFlushDepth=0,hoverDepth=0;
thread_local bool hoverEligible=false;thread_local uint64_t hoverWindow=0;
struct Pending {BrushLabPacing::Queue queue;HWND target=nullptr;uintptr_t token=0;UINT_PTR timer=0;uint64_t epoch=0;int64_t due=0;BOOL success=0;};
thread_local Pending pending;thread_local uintptr_t propertyCounter=0;thread_local UINT_PTR timerCounter=0;
constexpr wchar_t PacingProperty[]=L"CSPBrushLab.R75.Pending.0D7C723B-1703-4F7B-A332-A5907C431D52";
constexpr UINT PacingWake=WM_APP+0x172;
constexpr UINT PreviewPaceWake=WM_APP+0x173;
constexpr UINT_PTR PreviewPaceTimerId=0x50525631u;
enum class PaceReason:unsigned {Timer,Due,Consumer,PumpNonhover,Lifetime,Mode,Capacity,Foreign,Manual,Count};
constexpr unsigned PaceReasonCount=static_cast<unsigned>(PaceReason::Count);
constexpr const char* PaceReasonNames[]={"timer","due","consumer","pump_nonhover","lifetime","mode","capacity","foreign","manual"};
void PaceFlush(bool force,PaceReason reason=PaceReason::Manual)noexcept;void PaceMode(bool on,unsigned reason=1)noexcept;bool EnsurePacingHost()noexcept;
bool PaceTry(HWND,const BrushLabCoalescer::Rect&,BOOL&)noexcept;void PaceSeed(HWND,BOOL)noexcept;void PaceAfterPump(const MSG*,bool)noexcept;
std::atomic<uint64_t> optimizationEpoch{0};uint64_t optimizationCounter=0,controlRevision=0;
thread_local BrushLabCoalescer::State coalescer;
std::atomic<uint64_t> dragEpoch{0};uint64_t dragCounter=0;
thread_local BrushLabDrag::State dragCoalescer;
decltype(&GetKeyState) dragKeyState=&GetKeyState;
std::atomic<uint64_t> dragEligibleInvalidations{0},dragEqualInvalidations{0},dragForwardedInvalidations{0},dragSuppressedInvalidations{0};
std::atomic<uint64_t> attemptedInvalidations{0},forwardedInvalidations{0},suppressedInvalidations{0};
struct OptimizationBin {std::atomic<uint64_t> attempted{0},forwarded{0},suppressed{0},deferred{0},flushCalls{0},maxAge{0},pendingPeak{0},dead{0},failures{0},prepareFailures{0};std::atomic<unsigned> modes{0},paceModes{0};std::atomic<uint64_t> reasons[PaceReasonCount]{};std::atomic<uint64_t> origins[4]{};
    std::atomic<uint64_t> dragEligible{0},dragEqual{0},dragForwarded{0},dragSuppressed{0};std::atomic<unsigned> dragModes{0};
    void Reset()noexcept{attempted=0;forwarded=0;suppressed=0;deferred=0;flushCalls=0;maxAge=0;pendingPeak=0;dead=0;failures=0;prepareFailures=0;modes=0;paceModes=0;for(auto& r:reasons)r=0;for(auto& o:origins)o=0;dragEligible=0;dragEqual=0;dragForwarded=0;dragSuppressed=0;dragModes=0;}};
OptimizationBin optimizationBins[45];
bool compareRequested=false,comparisonCancelled=false,captureInitialOptimization=false,captureInitialPacing=false;
bool compareDrag=false,captureInitialDrag=false,comparePreview=false,captureInitialPreview=false;
std::atomic<uint64_t> previewEpoch{0};uint64_t previewCounter=0;std::atomic<DWORD> previewOwner{0};
std::atomic<uint64_t> previewEnqueues{0},previewNativeStarts{0},previewCancels{0},previewDeferredStarts{0},previewQueueFlushes{0};
BrushLabPassivePen::Observer passivePen;
void PreviewMode(bool on,unsigned reason=1)noexcept;
bool PreviewPaceHasPending()noexcept;
void PreviewPaceFlush(BrushLabPreviewPace::Reason reason)noexcept;
uint64_t captureControlRevision=0;unsigned comparisonPhase=0;int64_t phaseQpc[3]{};
// Explicit target choices take ownership; unrelated controls still invalidate
// the comparison but must not leave behind an automatically enabled mode.
uint64_t pacingUserRevision=0,dragUserRevision=0,previewUserRevision=0,captureTargetRevision=0;
struct ModeEvent {int64_t qpc=0;unsigned on=0,reason=0;};
ModeEvent modeEvents[32]{};unsigned modeEventCount=0,modeEventOverflow=0;
struct Frozen {uint64_t attempted=0,forwarded=0,suppressed=0,deferred=0,flushCalls=0,maxAge=0,pending=0,dead=0,failures=0,prepareFailures=0;uint64_t dragEligible=0,dragEqual=0,dragForwarded=0,dragSuppressed=0;bool previewInitial=false,previewFinal=false,previewComparison=false;bool dragInitial=false,dragFinal=false,dragComparison=false;bool faulted=false,initial=false,final=false,pacingInitial=false,pacingFinal=false,comparison=false,cancelled=false;int64_t phases[3]{};ModeEvent events[32]{};uint64_t reasons[PaceReasonCount]{};unsigned eventCount=0,eventOverflow=0,cpuPresent=0,cpuValid=0;} frozen;
void CacheBoundary()noexcept{coalescer.Boundary();dragCoalescer.Boundary();}
bool QueueBoundaryBegin(BrushLabQueue::Reason reason);void QueueBoundaryEnd(bool entered)noexcept;
struct BoundaryState {bool queueEntered=false;};
BoundaryState BoundaryBegin(PaceReason reason=PaceReason::Consumer,bool holdQueueBarrier=true){
    BoundaryState state{};
    if(holdQueueBarrier)state.queueEntered=QueueBoundaryBegin(BrushLabQueue::Reason::Consumer);
    PaceFlush(true,reason);++pacingBarriers;CacheBoundary();++coalescer.barriers;++dragCoalescer.barriers;
    return state;
}
void BoundaryEnd(BoundaryState& state)noexcept{
    QueueBoundaryEnd(state.queueEntered);state.queueEntered=false;
    --dragCoalescer.barriers;--coalescer.barriers;CacheBoundary();--pacingBarriers;
}
void NativeDepthBegin()noexcept{++coalescer.barriers;++dragCoalescer.barriers;++pacingBarriers;}
void NativeDepthEnd()noexcept{--dragCoalescer.barriers;--coalescer.barriers;--pacingBarriers;}
void OptimizationMode(bool on,unsigned reason=1)noexcept;
void DragMode(bool on,unsigned reason=1)noexcept;

std::atomic<uint64_t> activeEpoch{0},writers{0};
uint64_t epochCounter=0;
int64_t captureStart=0,captureDeadline=0,captureFrequency=0;
std::atomic<int64_t> stopRequestedQpc{0};
BrushLabSummary::Totals totals;
BrushLabCpu::Recorder cpu;
BrushLabContent::Totals contentReceivers;
BrushLabGeneratorObserver::Totals generators;
BrushLabQueueObserver::Totals previewQueue;
struct Record {uint64_t id=0,parent=0,window=0,objectWindow=0,arg0=0,arg1=0,result=0;int64_t begin=0,end=0;uint32_t thread=0,kind=0,parentKind=0,callerRva=0,message=0,messageKnown=0,windowSource=0,flags=0,resultKnown=0,suppressed=0,deferred=0,originKnown=0,originRva=0,dragEligible=0,dragEqual=0,dragSuppressed=0;};
constexpr unsigned Capacity=BrushLabSummary::Seconds*BrushLabSummary::SamplesPerSecond;
Record records[Capacity];std::atomic<unsigned> nextRecord{0};
thread_local unsigned rootDepth=0,currentKind=0;
thread_local uint64_t currentWindow=0,parentId=0;
thread_local uint32_t currentMessage=0,currentMessageKnown=0;
struct PaintFrame {HWND window=nullptr;const PAINTSTRUCT* structure=nullptr;};
constexpr unsigned PaintDepthLimit=32;
thread_local PaintFrame paintFrames[PaintDepthLimit];
thread_local unsigned paintCount=0;
thread_local uint64_t paintEpoch=0;
thread_local bool paintPoisoned=false;
std::atomic<uint64_t> paintPairOverflow{0},paintPairMismatch{0};
SRWLOCK control=SRWLOCK_INIT,logLock=SRWLOCK_INIT;
HANDLE stopEvent=nullptr,workerHandle=nullptr;
bool attempted=false,installed=false,running=false,stopRequested=false;
uint64_t completed=0;
wchar_t message[384]=L"默认关闭；尚未安装观察钩子。";
wchar_t outputDirectory[1024]{};
struct Exclusive {SRWLOCK* p;explicit Exclusive(SRWLOCK& l) noexcept:p(&l){AcquireSRWLockExclusive(p);}~Exclusive(){ReleaseSRWLockExclusive(p);}};
int64_t Qpc() noexcept {LARGE_INTEGER q{};QueryPerformanceCounter(&q);return q.QuadPart;}
void OptimizationMode(bool on,unsigned)noexcept{optimizationEpoch.store(on?++optimizationCounter:0,std::memory_order_seq_cst);}

void Message(const wchar_t* text) noexcept {wcsncpy_s(message,text,_TRUNCATE);}
void Log(const wchar_t* text) noexcept {
    if(!outputDirectory[0])return;
    Exclusive lock(logLock);wchar_t path[1200]{};swprintf_s(path,L"%s\\runtime.log",outputDirectory);
    FILE* f=nullptr;if(_wfopen_s(&f,path,L"a, ccs=UTF-8")||!f)return;
    SYSTEMTIME now{};GetSystemTime(&now);
    fwprintf(f,L"%04u-%02u-%02uT%02u:%02u:%02u.%03uZ pid=%lu %s\n",now.wYear,now.wMonth,now.wDay,now.wHour,now.wMinute,now.wSecond,now.wMilliseconds,GetCurrentProcessId(),text);
    fclose(f);
}
bool EnsureDirectory() noexcept {
    wchar_t local[800]{};const auto n=GetEnvironmentVariableW(L"LOCALAPPDATA",local,800);
    if(!n||n>=800)return false;
    wchar_t base[1024]{};swprintf_s(base,L"%s\\CSPBrushLab",local);
    if(!CreateDirectoryW(base,nullptr)&&GetLastError()!=ERROR_ALREADY_EXISTS)return false;
    swprintf_s(outputDirectory,L"%s\\logs",base);
    return CreateDirectoryW(outputDirectory,nullptr)||GetLastError()==ERROR_ALREADY_EXISTS;
}
bool HashFile(const wchar_t* path,char (&result)[65]) noexcept {
    std::vector<uint8_t> buffer;
    try{buffer.resize(65536);}catch(...){return false;}
    BCRYPT_ALG_HANDLE algorithm=nullptr;BCRYPT_HASH_HANDLE hash=nullptr;HANDLE file=INVALID_HANDLE_VALUE;
    bool ok=false;uint8_t digest[32]{};DWORD got=0;
    if(BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0)return false;
    if(BCryptCreateHash(algorithm,&hash,nullptr,0,nullptr,0,0)>=0){
        file=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(file!=INVALID_HANDLE_VALUE){ok=true;for(;;){
            if(!ReadFile(file,buffer.data(),static_cast<DWORD>(buffer.size()),&got,nullptr)){ok=false;break;}
            if(!got)break;if(BCryptHashData(hash,buffer.data(),got,0)<0){ok=false;break;}}
            if(ok)ok=BCryptFinishHash(hash,digest,sizeof digest,0)>=0;
        }
    }
    if(file!=INVALID_HANDLE_VALUE)CloseHandle(file);if(hash)BCryptDestroyHash(hash);BCryptCloseAlgorithmProvider(algorithm,0);
    if(ok){constexpr char hex[]="0123456789abcdef";for(unsigned i=0;i<32;++i){result[i*2]=hex[digest[i]>>4];result[i*2+1]=hex[digest[i]&15];}result[64]=0;}
    return ok;
}
#if defined(BRUSHLAB_DOCUMENT_REGISTRY_EXPERIMENT) || defined(BRUSHLAB_DOCUMENT_ROUTE_EXPERIMENT)
bool DocumentImageSize(HMODULE module,size_t& size) noexcept {
    __try {
        const auto base=reinterpret_cast<uintptr_t>(module);
        const auto dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        if(!base||dos->e_magic!=IMAGE_DOS_SIGNATURE||dos->e_lfanew<=0||dos->e_lfanew>0x100000)return false;
        const auto nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(base+dos->e_lfanew);
        if(nt->Signature!=IMAGE_NT_SIGNATURE||nt->OptionalHeader.Magic!=IMAGE_NT_OPTIONAL_HDR64_MAGIC)return false;
        size=nt->OptionalHeader.SizeOfImage;return size!=0;
    }__except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
#endif
bool BytesMatch(uintptr_t base,const BrushLabProfile::Guard& guard) noexcept {
    // Exact entire native bodies also reject an existing unknown entry detour.
    __try {return memcmp(reinterpret_cast<const void*>(base+guard.rva),guard.bytes,guard.size)==0;}
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool NativeGuards(uintptr_t base) noexcept {
    if(!BrushLabProfileV2::EnsureInitialized(base))return false;
    if(BrushLabProfileV2::Active().source!=CspProfileV2::ProfileSource::Builtin){
        return BrushLabProfileV2::VerifyRuntimeGuards(base)&&BrushLabGeneratorProfile::Verify(base)&&BrushLabQueueProfile::Verify(base);
    }
    for(const auto& guard:BrushLabProfile::Guards)if(!BytesMatch(base,guard))return false;
    return BrushLabGeneratorProfile::Verify(base)&&BrushLabQueueProfile::Verify(base)&&BrushLabCostProfile::Verify(base);
}
bool QueryVerifiedCoreBridge(HMODULE coreModule,CspModBrushBridgeV1& out) noexcept {
    if(!coreModule)return false;
    auto fn=reinterpret_cast<CspModGetBrushBridgeV1Fn>(GetProcAddress(coreModule,"CSPPlus_GetBrushBridgeV1"));
    if(!fn)fn=reinterpret_cast<CspModGetBrushBridgeV1Fn>(GetProcAddress(coreModule,"CSPMOD_GetBrushBridgeV1"));
    if(!fn)return false;
    CspModBrushBridgeV1 tmp{};tmp.structSize=sizeof(tmp);
    if(!fn(&tmp))return false;
    if((tmp.flags&CSPMOD_BRUSH_FLAG_CORE_INITIALIZED)==0)return false;
    if(!BrushLabRegionTail::VerifyBridgeLayout(tmp))return false;
    out=tmp;return true;
}
bool HostIdentity() noexcept {
    try{
        constexpr DWORD MaxPathChars=32768;
        std::wstring host(MaxPathChars,L'\0'),core(MaxPathChars,L'\0'),ownPath(MaxPathChars,L'\0');char sha[65]{};
        const auto module=GetModuleHandleW(nullptr);const auto hostLen=module?GetModuleFileNameW(module,host.data(),MaxPathChars):0;
        if(!hostLen||hostLen>=MaxPathChars)return false;host.resize(hostLen);
        const auto moduleBase=reinterpret_cast<uintptr_t>(module);
        if(!BrushLabProfileV2::EnsureInitialized(moduleBase))return false;
        // Read-only coexistence check. Never load or initialize the main plugin.
        const wchar_t* coreFileName=nullptr;
        const auto mainModule=BrushLabCoreResolve::ResolveCoreModule(&coreFileName);
        CspModBrushBridgeV1 bridge{};
        bool hasBridge=false;
        if(mainModule&&coreFileName){
            const auto coreLen=GetModuleFileNameW(mainModule,core.data(),MaxPathChars);
            if(!coreLen||coreLen>=MaxPathChars)return false;core.resize(coreLen);
            const auto slash=host.rfind(L'\\');if(slash==std::wstring::npos)return false;
            std::wstring expectedCore=host.substr(0,slash+1)+coreFileName;
            if(_wcsicmp(core.c_str(),expectedCore.c_str()))return false;
            hasBridge=QueryVerifiedCoreBridge(mainModule,bridge);
            if(!hasBridge){
                if(!HashFile(core.c_str(),sha)||strcmp(sha,BrushLabProfile::CoreSha256))return false;
            }
        }
        HMODULE own=nullptr;
        if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&HostIdentity),&own))return false;
        const auto ownLen=GetModuleFileNameW(own,ownPath.data(),MaxPathChars);
        if(!ownLen||ownLen>=MaxPathChars)return false;ownPath.resize(ownLen);
        if(!HashFile(ownPath.c_str(),pluginDllSha))return false;
        if(!NativeGuards(moduleBase))return false;
        hostBase=moduleBase;mainBase=reinterpret_cast<uintptr_t>(mainModule);
        coreBridgeActive=hasBridge;coreBridge=hasBridge?bridge:CspModBrushBridgeV1{};
        return true;
    }catch(...){return false;}
}
#include "DrawingRuntime.inc"
#include "OwnedBridgeRuntime.inc"
#include "GpuPreparationRuntime.inc"
#include "StageRuntime.inc"
uint32_t Caller(uintptr_t returnAddress) noexcept {
    if(returnAddress<hostBase)return 0;const auto r=returnAddress-hostBase;
    const auto& prof=BrushLabProfileV2::Active();
    return r>=prof.textBegin&&r<prof.textEnd?uint32_t(r):0;
}
uint64_t Window(void* nativeWindow) noexcept {
    // Metadata only. No writes or callback invocation. A failure remains unknown.
    __try {return *reinterpret_cast<const uintptr_t*>(reinterpret_cast<uintptr_t>(nativeWindow)+0xd0);}
    __except(EXCEPTION_EXECUTE_HANDLER){return 0;}
}
bool RegisterEpoch(uint64_t epoch) noexcept {
    // Sequential consistency across both atomics is deliberate: a stop cannot
    // observe zero writers while this admission also observes the old epoch.
    // A delayed registration after a later restart fails the epoch comparison.
    writers.fetch_add(1,std::memory_order_seq_cst);
    if(activeEpoch.load(std::memory_order_seq_cst)==epoch)return true;
    writers.fetch_sub(1,std::memory_order_seq_cst);return false;
}
void PaintEpoch(uint64_t epoch) noexcept {
    if(paintEpoch!=epoch){paintEpoch=epoch;paintCount=0;paintPoisoned=false;}
}
uint64_t PaintWindow(uint64_t epoch) noexcept {
    PaintEpoch(epoch);return !paintPoisoned&&paintCount?reinterpret_cast<uintptr_t>(paintFrames[paintCount-1].window):0;
}
void PaintBegin(uint64_t epoch,HWND window,const PAINTSTRUCT* structure) noexcept {
    if(!epoch||activeEpoch.load(std::memory_order_seq_cst)!=epoch)return;
    PaintEpoch(epoch);
    // A newly observed successful BeginPaint establishes a new known pair even
    // if capture began after an older BeginPaint. Discarded outer pairs remain
    // unknown; they are never reconstructed or attributed from object HWNDs.
    if(paintPoisoned){paintPoisoned=false;paintCount=0;}
    if(paintCount==PaintDepthLimit){paintPoisoned=true;paintCount=0;++paintPairOverflow;return;}
    paintFrames[paintCount++]={window,structure};
}
void PaintEnd(uint64_t epoch,HWND window,const PAINTSTRUCT* structure) noexcept {
    if(!epoch)return;PaintEpoch(epoch);if(paintPoisoned)return;
    if(!paintCount||paintFrames[paintCount-1].window!=window||paintFrames[paintCount-1].structure!=structure){
        paintPoisoned=true;paintCount=0;++paintPairMismatch;return;}
    --paintCount;
}
struct Observation {uint64_t window=0,arg0=0,arg1=0;uint32_t message=0,messageKnown=0,windowSource=0,flags=0;};
bool ReadMessage(const MSG* message,Observation& out) noexcept {
    // Message identity and a button/modifier bitmask only. No coordinates,
    // pressure, raw key codes, or text are retained or changed.
    __try {out.window=reinterpret_cast<uintptr_t>(message->hwnd);out.message=message->message;out.messageKnown=1;out.windowSource=3;if(activeEpoch.load()&&message->message>=WM_MOUSEFIRST&&message->message<=WM_MOUSELAST)out.flags=static_cast<uint32_t>(message->wParam)&(MK_LBUTTON|MK_RBUTTON|MK_MBUTTON|MK_XBUTTON1|MK_XBUTTON2|MK_CONTROL|MK_SHIFT);return true;}
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
struct ScopeState {
    bool admitted=false,isRoot=false,observeReceiver=false;BrushLabContent::Metadata receiverMetadata{};unsigned slot=Capacity,oldKind=0,oldDepth=0;
    uint64_t oldParent=0,oldWindow=0,epoch=0;uint32_t oldMessage=0,oldMessageKnown=0;int64_t begin=0;BrushLabSummary::Key key{};
    void Receiver(const void* self,const void* event)noexcept{if(admitted){receiverMetadata=BrushLabContent::Read(self,event,hostBase);observeReceiver=true;}}
    void Deferred()noexcept{key.deferred=1;if(admitted&&slot<Capacity)records[slot].deferred=1;}
    void Suppressed()noexcept{key.suppressed=1;if(admitted&&slot<Capacity)records[slot].suppressed=1;}
    void Result(uint64_t value) noexcept {if(admitted&&slot<Capacity){records[slot].result=value;records[slot].resultKnown=1;}}
};
void ScopeBegin(ScopeState& s,unsigned kind,uint32_t caller,void* nativeWindow=nullptr,const Observation* observation=nullptr) noexcept {
    s={};
    const DWORD error=GetLastError();
    s.epoch=activeEpoch.load(std::memory_order_seq_cst);if(!s.epoch){SetLastError(error);return;}
    if(!RegisterEpoch(s.epoch)){SetLastError(error);return;}
    s.begin=Qpc();
    if(s.begin<captureStart||s.begin>=captureDeadline){writers.fetch_sub(1,std::memory_order_seq_cst);SetLastError(error);return;}
    s.admitted=true;s.oldKind=currentKind;s.oldParent=parentId;s.oldWindow=currentWindow;s.oldDepth=rootDepth;s.oldMessage=currentMessage;s.oldMessageKnown=currentMessageKnown;
    s.isRoot=kind==1;if(s.isRoot){++rootDepth;currentWindow=Window(nativeWindow);}
    if(kind==4){currentMessage=observation?observation->message:0;currentMessageKnown=observation?observation->messageKnown:0;}
    s.key.window=observation?observation->window:PaintWindow(s.epoch);s.key.objectWindow=currentWindow;
    s.key.thread=GetCurrentThreadId();s.key.kind=kind;s.key.parentKind=currentKind;s.key.callerRva=caller;
    s.key.message=currentMessage;s.key.messageKnown=currentMessageKnown;
    s.key.windowSource=observation?observation->windowSource:(s.key.window?2:0);s.key.flags=observation?observation->flags:0;
    currentKind=kind;parentId=0;
    const auto second=totals.Second(s.begin);
    if(totals.Sample(second)){
        s.slot=nextRecord.fetch_add(1,std::memory_order_relaxed);
        if(s.slot<Capacity){auto& r=records[s.slot];r={};r.id=uint64_t(s.slot)+1;r.parent=s.oldParent;r.window=s.key.window;r.objectWindow=currentWindow;r.begin=s.begin;
            r.thread=s.key.thread;r.kind=kind;r.parentKind=s.oldKind;r.callerRva=caller;r.message=s.key.message;r.messageKnown=s.key.messageKnown;r.windowSource=s.key.windowSource;r.flags=s.key.flags;
            if(observation){r.arg0=observation->arg0;r.arg1=observation->arg1;}parentId=s.slot+1;}
    }
    SetLastError(error);
}
void ScopeEnd(ScopeState& s) noexcept {
    if(!s.admitted)return;const DWORD error=GetLastError();const auto end=Qpc();
    totals.Add(s.key,s.begin,end);if(s.observeReceiver)contentReceivers.Add(s.receiverMetadata,s.key.window,s.key.thread,s.key.callerRva,s.key.windowSource,s.begin,end);if(s.slot<Capacity)records[s.slot].end=end;
    currentKind=s.oldKind;parentId=s.oldParent;currentWindow=s.oldWindow;rootDepth=s.oldDepth;currentMessage=s.oldMessage;currentMessageKnown=s.oldMessageKnown;
    s.admitted=false;writers.fetch_sub(1,std::memory_order_seq_cst);SetLastError(error);
}
#include "CostRuntime.inc"
#include "QueueRuntime.h"

struct GeneratorFrame {
    GeneratorFrame* previous=nullptr;void* self=nullptr;uint64_t epoch=0;int64_t begin=0;
    bool admitted=false,ownsTls=false;BrushLabGeneratorObserver::Observation observation{};
};
thread_local GeneratorFrame* generatorTls=nullptr;
void BeginGenerator(GeneratorFrame& frame,unsigned kind,uint32_t caller,void* self,const void* event,uintptr_t returnSlot=0)noexcept{
    const DWORD error=GetLastError();frame.previous=generatorTls;frame.self=self;frame.ownsTls=kind==1;
    // A non-admitted reentrant entry must not expose the older TLS receiver.
    if(frame.ownsTls)generatorTls=nullptr;
    frame.epoch=activeEpoch.load(std::memory_order_seq_cst);
    if(!frame.epoch||(kind!=1&&(!frame.previous||!frame.previous->admitted||frame.previous->self!=self||frame.previous->epoch!=frame.epoch))||!RegisterEpoch(frame.epoch)){SetLastError(error);return;}
    frame.begin=Qpc();
    if(frame.begin<captureStart||frame.begin>=captureDeadline){writers.fetch_sub(1,std::memory_order_seq_cst);SetLastError(error);return;}
    frame.admitted=true;
    const auto snapshot=BrushLabGenerator::ReadEntry(hostBase,self,event);
    auto& observation=frame.observation;auto* f=observation.fields;using namespace BrushLabGeneratorObserver;
    observation.receiver=reinterpret_cast<uintptr_t>(self);f[Kind]=kind;f[BrushLabGeneratorObserver::Window]=PaintWindow(frame.epoch);f[WindowSource]=f[BrushLabGeneratorObserver::Window]?2:0;
    f[Thread]=GetCurrentThreadId();f[BrushLabGeneratorObserver::Caller]=caller;f[Depth]=frame.previous?frame.previous->observation.fields[Depth]+(kind==1?1:0):1;
    f[EventKey]=snapshot.eventKey;f[EventKnown]=snapshot.eventKnown;f[Vtable]=snapshot.vtableRva;f[VtableKnown]=snapshot.vtableKnown;
    f[LayoutWidth]=uint64_t(snapshot.layoutWidth);f[LayoutHeight]=uint64_t(snapshot.layoutHeight);f[LayoutKnown]=snapshot.layoutKnown;
    if(kind==2){const auto bitmap=BrushLabGenerator::ReadBitmapCurrent(returnSlot,caller,hostBase,self,frame.previous->self);
        observation.bitmap=bitmap.bitmap;f[BitmapKnown]=bitmap.known;f[BitmapWidth]=uint64_t(int64_t(bitmap.width));f[BitmapHeight]=uint64_t(int64_t(bitmap.height));}
    if(frame.ownsTls)generatorTls=&frame;
    SetLastError(error);
}
void EndGenerator(GeneratorFrame& frame,bool exceptional)noexcept{
    const DWORD error=GetLastError();if(frame.ownsTls)generatorTls=frame.previous;
    if(frame.admitted){generators.Add(frame.observation,frame.begin,Qpc(),exceptional);writers.fetch_sub(1,std::memory_order_seq_cst);}
    SetLastError(error);
}
__declspec(noinline) uintptr_t HookGenerator(void* self,void* event) {
    if(!activeEpoch.load(std::memory_order_acquire)&&!previewEpoch.load())return generatorOriginal(self,event);
    QueueGeneratorFrame optimizer;QueueGeneratorBegin(optimizer,self,event);
    GeneratorFrame frame;BeginGenerator(frame,1,Caller(reinterpret_cast<uintptr_t>(_ReturnAddress())),self,event);
    uintptr_t result=0;
    __try {result=generatorOriginal(self,event);}
    __finally {EndGenerator(frame,AbnormalTermination()!=FALSE);QueueGeneratorEnd(optimizer);}
    return result;
}
__declspec(noinline) uintptr_t GeneratorContent(void* self,const void* event,uint32_t caller,uintptr_t returnSlot) {
    GeneratorFrame frame;BeginGenerator(frame,caller==BrushLabProfileV2::Active().generator.GenerateReturn?2:3,caller,self,event,returnSlot);
    uintptr_t result=0;
    __try {result=contentOriginal(self,event);}
    __finally {EndGenerator(frame,AbnormalTermination()!=FALSE);}
    return result;
}
__declspec(noinline) uintptr_t RootObserved(void* self,const void* context,uint32_t caller) {
    BoundaryState boundary=BoundaryBegin(PaceReason::Consumer,false);
    uintptr_t result=0;ScopeState scope{};
    __try{
        if(activeEpoch.load(std::memory_order_acquire)){
            const DWORD error=GetLastError();ScopeBegin(scope,1,caller,self);SetLastError(error);
        }
        result=rootOriginal(self,context);
    }__finally{
        ScopeEnd(scope);BoundaryEnd(boundary);
    }
    return result;
}
__declspec(noinline) uintptr_t HookRoot(void* self,const void* context) {
    // This complete guarded paint root consumes older pending work at entry.
    // Its exact generator children may collect fresh starts, drained before
    // the root returns; unknown/nested consumers still hold their barriers.
    QueueRootFlush();uintptr_t result=0;
    __try{result=RootObserved(self,context,Caller(reinterpret_cast<uintptr_t>(_ReturnAddress())));}
    __finally{QueueRootFlush();}
    return result;
}
__declspec(noinline) uintptr_t HookContent(void* self,const void* event) {
    if(!activeEpoch.load(std::memory_order_acquire))return contentOriginal(self,event);
    const auto caller=Caller(reinterpret_cast<uintptr_t>(_ReturnAddress()));
    const auto& prof=BrushLabProfileV2::Active();
    if(generatorTls&&generatorTls->admitted&&generatorTls->self==self&&
       (caller==prof.generator.GenerateReturn||caller==prof.generator.ScaleReturn))
        return GeneratorContent(self,event,caller,reinterpret_cast<uintptr_t>(_AddressOfReturnAddress()));
    if(!rootDepth)return contentOriginal(self,event);
    if(caller!=prof.paint.ContentCallerA&&caller!=prof.paint.ContentCallerB)return contentOriginal(self,event);
    const DWORD error=GetLastError();ScopeState scope{};ScopeBegin(scope,2,caller);scope.Receiver(self,event);SetLastError(error);
    uintptr_t result=0;
    __try{result=contentOriginal(self,event);}
    __finally{ScopeEnd(scope);}
    return result;
}
__declspec(noinline) uintptr_t HookPresent(void* context,const void* destination,void* image,const void* source,const void* size,double scale) {
    const auto caller=Caller(reinterpret_cast<uintptr_t>(_ReturnAddress()));
    const bool queueEntered=QueueBoundaryBegin();
    uintptr_t result=0;ScopeState scope{};
    __try{
        if(activeEpoch.load(std::memory_order_acquire)&&rootDepth&&caller==BrushLabProfileV2::Active().paint.PresentCaller){
            const DWORD error=GetLastError();ScopeBegin(scope,3,caller);SetLastError(error);
        }
        result=presentOriginal(context,destination,image,source,size,scale);
    }__finally{
        ScopeEnd(scope);QueueBoundaryEnd(queueEntered);
    }
    return result;
}
decltype(&GetKeyState) pacingKeyState=&GetKeyState;
bool ReadHover(const MSG* input,uint64_t& window)noexcept{
    const auto error=GetLastError();bool hover=false;
    __try {window=reinterpret_cast<uintptr_t>(input->hwnd);hover=input->message==WM_MOUSEMOVE&&!(input->wParam&(MK_LBUTTON|MK_RBUTTON|MK_MBUTTON|MK_XBUTTON1|MK_XBUTTON2|MK_CONTROL|MK_SHIFT));
        if(hover&&(pacingEpoch.load()||optimizationEpoch.load()||pending.target))hover=(pacingKeyState(VK_MENU)&0x8000)==0;}
    __except(EXCEPTION_EXECUTE_HANDLER){window=0;hover=false;}
    SetLastError(error);return hover;
}
std::atomic<bool> pacingFault{false};
void AtomicMax(std::atomic<uint64_t>& value,uint64_t candidate)noexcept{auto old=value.load();while(old<candidate&&!value.compare_exchange_weak(old,candidate)){} }
struct PaceStatState {
    uint64_t epoch=0;unsigned second=45;bool admitted=false;
    void FlushCall(bool success,uint64_t age)noexcept{if(!admitted)return;auto& b=optimizationBins[second];++b.flushCalls;if(!success)++b.failures;AtomicMax(b.maxAge,age);b.paceModes.fetch_or(pacingEpoch.load()?2:1);}
    void Reason(PaceReason reason)noexcept{if(admitted)++optimizationBins[second].reasons[static_cast<unsigned>(reason)];}
    void PrepareFailure()noexcept{if(admitted)++optimizationBins[second].prepareFailures;}
    void Dead(uint64_t requests)noexcept{if(admitted)optimizationBins[second].dead.fetch_add(requests);}
};
void PaceStatBegin(PaceStatState& s)noexcept{
    s={};const auto error=GetLastError();s.epoch=activeEpoch.load(std::memory_order_seq_cst);
    if(s.epoch&&RegisterEpoch(s.epoch)){s.second=totals.Second(Qpc());if(s.second<45)s.admitted=true;else writers.fetch_sub(1,std::memory_order_seq_cst);}
    SetLastError(error);
}
void PaceStatEnd(PaceStatState& s)noexcept{if(s.admitted){s.admitted=false;writers.fetch_sub(1,std::memory_order_seq_cst);}}
bool PaceOwner()noexcept{return pacingOwner.load()&&pacingOwner.load()==GetCurrentThreadId();}
bool PaceTarget()noexcept{
    if(!pending.target||!pending.token)return false;DWORD pid=0;const auto thread=GetWindowThreadProcessId(pending.target,&pid);
    return thread==pacingOwner.load()&&pid==GetCurrentProcessId()&&reinterpret_cast<uintptr_t>(GetPropW(pending.target,PacingProperty))==pending.token;
}
void PaceClear()noexcept{
    if(pending.timer&&pacingHost.load())KillTimer(reinterpret_cast<HWND>(pacingHost.load()),pending.timer);
    if(pending.target&&reinterpret_cast<uintptr_t>(GetPropW(pending.target,PacingProperty))==pending.token)RemovePropW(pending.target,PacingProperty);
    pending={};pendingInvalidations=0;
}
void PaceFlush(bool force,PaceReason reason)noexcept{
    if(!pending.target||!PaceOwner())return;const DWORD error=GetLastError();
    if(!pending.queue.count){
        if(!pacingEpoch.load()||pacingEpoch.load()!=pending.epoch||!PaceTarget())PaceClear();
        SetLastError(error);return;}
    const auto now=Qpc();if(!force&&pacingEpoch.load()==pending.epoch&&now<pending.due){SetLastError(error);return;}
    PaceStatState stats{};PaceStatBegin(stats);
    __try{
        stats.Reason(reason);
        if(!PaceTarget()){const auto lost=pending.queue.requests;discardedDeadRequests.fetch_add(lost);stats.Dead(lost);PaceClear();return;}
        if(pending.queue.count){
            // Build the exact union before submitting it as one USER32 update-region
            // request. No consumer can observe a partially published rectangle list.
            const bool built=BrushLabRegionBuilder::Build(pacingRegion,pacingScratch,pending.queue);
            if(!built){++regionPrepareFailures;stats.PrepareFailure();pacingFault=true;pacingEpoch=0;if(pending.timer)KillTimer(reinterpret_cast<HWND>(pacingHost.load()),pending.timer);pending.timer=0;return;}
            if(!PaceTarget()){const auto lost=pending.queue.requests;discardedDeadRequests.fetch_add(lost);stats.Dead(lost);PaceClear();return;}
            const auto target=pending.target;const auto token=pending.token;const auto batch=pending.queue;
            const auto age=uint64_t(std::max<int64_t>(0,Qpc()-batch.Oldest()));AtomicMax(maxPendingAgeTicks,age);
            pending.queue={};pendingInvalidations=0;
            ++pacingFlushDepth;++pacingBarriers;++coalescer.barriers;++dragCoalescer.barriers;CacheBoundary();
            BOOL success=FALSE;
            __try{
                for(unsigned retry=0;retry<2&&!success;++retry){++flushedInvalidationCalls;success=pacingInvalidateRegion(target,pacingRegion,FALSE);stats.FlushCall(success!=FALSE,age);if(!success)++flushFailures;}
            }__finally{
                --dragCoalescer.barriers;--coalescer.barriers;CacheBoundary();--pacingBarriers;--pacingFlushDepth;
            }
            if(!success){
                // Bounded two attempts. No background retry loop: retain pending and
                // fault, stop the timer, and let an explicit/consumer boundary retry.
                pacingEpoch=0;pacingFault=true;if(pending.timer)KillTimer(reinterpret_cast<HWND>(pacingHost.load()),pending.timer);pending.timer=0;
                if(pending.target==target&&pending.token==token&&PaceTarget()){pending.queue=batch;pendingInvalidations=batch.requests;}
                else {discardedDeadRequests.fetch_add(batch.requests);stats.Dead(batch.requests);}
            }
        }
        if(!pacingFlushDepth&&!pending.queue.count){
            if(pacingEpoch.load()&&pacingEpoch.load()==pending.epoch&&PaceTarget()){
                if(pending.timer)KillTimer(reinterpret_cast<HWND>(pacingHost.load()),pending.timer);pending.timer=0;pending.due=0;pendingInvalidations=0;
            }else PaceClear();}
    }__finally{
        PaceStatEnd(stats);SetLastError(error);
    }
}
void CALLBACK PaceTimer(HWND host,UINT message,UINT_PTR id,DWORD)noexcept{
    const DWORD error=GetLastError();
    if(message==WM_TIMER&&host==reinterpret_cast<HWND>(pacingHost.load())&&PaceOwner()&&id&&id==pending.timer)PaceFlush(true,PaceReason::Timer);
    SetLastError(error);
}
LRESULT CALLBACK PaceWindow(HWND window,UINT message,WPARAM wparam,LPARAM lparam){
    if(message==PacingWake&&window==reinterpret_cast<HWND>(pacingHost.load())&&wparam==reinterpret_cast<WPARAM>(&pacingHost)&&PaceOwner()){PaceFlush(true,PaceReason::Mode);return 0;}
    if(message==PreviewPaceWake&&window==reinterpret_cast<HWND>(pacingHost.load())&&wparam==reinterpret_cast<WPARAM>(&pacingHost)){PreviewPaceFlush(BrushLabPreviewPace::Reason::Mode);return 0;}
    return DefWindowProcW(window,message,wparam,lparam);
}
bool EnsurePacingHost()noexcept{
    if(pacingHost.load())return pacingOwner.load()==GetCurrentThreadId();
    LARGE_INTEGER hz{};if(!QueryPerformanceFrequency(&hz)||hz.QuadPart<=0)return false;
    if(!pacingRegion)pacingRegion=CreateRectRgn(0,0,0,0);if(!pacingScratch)pacingScratch=CreateRectRgn(0,0,0,0);if(!pacingRegion||!pacingScratch)return false;
    HMODULE self=nullptr;if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,reinterpret_cast<LPCWSTR>(PaceWindow),&self))return false;
    WNDCLASSW type{};type.lpfnWndProc=PaceWindow;type.hInstance=self;type.lpszClassName=L"CSPBrushLab.R75.PacingWindow.6723441D";
    if(!RegisterClassW(&type)&&GetLastError()!=ERROR_CLASS_ALREADY_EXISTS)return false;
    const auto window=CreateWindowExW(0,type.lpszClassName,L"",0,0,0,0,0,HWND_MESSAGE,nullptr,self,nullptr);if(!window)return false;
    pacingFrequency=hz.QuadPart;pacingOwner=GetCurrentThreadId();pacingHost=reinterpret_cast<uintptr_t>(window);return true;
}
void PaceMode(bool on,unsigned reason)noexcept{
    pacingEpoch.store(on&&!pacingFault.load()?++pacingCounter:0,std::memory_order_seq_cst);
    if(compareRequested&&!compareDrag&&!comparePreview&&activeEpoch.load(std::memory_order_seq_cst)){if(modeEventCount<32)modeEvents[modeEventCount++]={Qpc(),pacingEpoch.load()?1u:0u,reason};else ++modeEventOverflow;}
    const auto host=reinterpret_cast<HWND>(pacingHost.load());if(host)PostMessageW(host,PacingWake,reinterpret_cast<WPARAM>(&pacingHost),0);
}
void DragMode(bool on,unsigned reason)noexcept{
    dragEpoch.store(on?++dragCounter:0,std::memory_order_seq_cst);
    if(compareRequested&&compareDrag&&!comparePreview&&activeEpoch.load(std::memory_order_seq_cst)){if(modeEventCount<32)modeEvents[modeEventCount++]={Qpc(),dragEpoch.load()?1u:0u,reason};else ++modeEventOverflow;}
}
void PreviewMode(bool on,unsigned reason)noexcept{
    previewEpoch.store(on?++previewCounter:0,std::memory_order_seq_cst);
    if(compareRequested&&comparePreview&&activeEpoch.load(std::memory_order_seq_cst)){if(modeEventCount<32)modeEvents[modeEventCount++]={Qpc(),previewEpoch.load()?1u:0u,reason};else ++modeEventOverflow;}
    if(!on){const auto host=reinterpret_cast<HWND>(pacingHost.load());if(host)PostMessageW(host,PreviewPaceWake,reinterpret_cast<WPARAM>(&pacingHost),0);}
}
bool ReadTransition(const MSG* input,bool hover)noexcept{
    __try {const auto m=input->message;
        if(m==WM_MOUSEMOVE)return !hover;
        return (m>=WM_LBUTTONDOWN&&m<=WM_MBUTTONDBLCLK)||(m>=WM_XBUTTONDOWN&&m<=WM_XBUTTONDBLCLK)||
            (m>=WM_KEYDOWN&&m<=WM_SYSDEADCHAR)||m==WM_COMMAND||m==WM_SYSCOMMAND||m==WM_CONTEXTMENU||
            m==WM_CAPTURECHANGED||m==WM_CANCELMODE||m==WM_KILLFOCUS||m==WM_DESTROY||m==WM_NCDESTROY||
            m==WM_SIZE||m==WM_MOVE||m==WM_WINDOWPOSCHANGING||m==WM_WINDOWPOSCHANGED||
            m==WM_POINTERDOWN||m==WM_POINTERUP||m==WM_POINTERUPDATE;
    }__except(EXCEPTION_EXECUTE_HANDLER){return true;}
}
void PaceAfterPump(const MSG* input,bool valid)noexcept{
    if(!pending.target)return;const DWORD error=GetLastError();uint64_t window=0;const bool hover=valid&&ReadHover(input,window);
    const bool sameHover=hover&&window==reinterpret_cast<uintptr_t>(pending.target);
    // An arbitrary non-hover message still sees every pending region before its
    // application callback. Keeping identity is not keeping old dirty state.
    const bool clear=!valid||(hover&&!sameHover)||ReadTransition(input,hover);
    auto reason=sameHover?PaceReason::Due:PaceReason::PumpNonhover;
    if(valid){__try{if(input->hwnd==reinterpret_cast<HWND>(pacingHost.load())){
        if(input->message==WM_TIMER&&input->wParam==pending.timer&&input->lParam==reinterpret_cast<LPARAM>(PaceTimer))reason=PaceReason::Timer;
        else if(input->message==PacingWake&&input->wParam==reinterpret_cast<WPARAM>(&pacingHost))reason=PaceReason::Mode;}}
        __except(EXCEPTION_EXECUTE_HANDLER){}}
    PaceFlush(!sameHover,reason);
    if(clear&&!pending.queue.count)PaceClear();SetLastError(error);
}
BoundaryState LifetimeBoundaryBegin(){
    BoundaryState state=BoundaryBegin(PaceReason::Lifetime,true);
    if(!pending.queue.count&&pending.target){const auto error=GetLastError();PaceClear();SetLastError(error);}
    return state;
}
void LifetimeBoundaryEnd(BoundaryState& state)noexcept{BoundaryEnd(state);}
void PaceSeed(HWND window,BOOL success)noexcept{
    if(!success||!pacingEpoch.load()||!PaceOwner()||pacingBarriers||pacingFault.load())return;
    const DWORD error=GetLastError();const auto now=Qpc();
    if(pending.target){if(pending.target==window&&pending.epoch==pacingEpoch.load()&&PaceTarget()){SetLastError(error);return;}PaceFlush(true,PaceReason::Foreign);if(pending.queue.count){SetLastError(error);return;}PaceClear();}
    DWORD pid=0;if(GetWindowThreadProcessId(window,&pid)!=GetCurrentThreadId()||pid!=GetCurrentProcessId()||GetPropW(window,PacingProperty)){SetLastError(error);return;}
    const auto token=++propertyCounter;if(!token||!SetPropW(window,PacingProperty,reinterpret_cast<HANDLE>(token))){SetLastError(error);return;}
    pending.target=window;pending.token=token;pending.epoch=pacingEpoch.load();pending.success=success;pending.due=0;SetLastError(error);
}
bool PaceTry(HWND window,const BrushLabCoalescer::Rect& r,BOOL& result)noexcept{
    if(!pacingEpoch.load()||!PaceOwner()||pacingBarriers||pacingFlushDepth||pacingFault.load())return false;
    const DWORD error=GetLastError();const auto now=Qpc();
    if(r.left<-(1<<26)||r.top<-(1<<26)||r.right>=(1<<26)||r.bottom>=(1<<26)||int64_t(r.right)-r.left>2048||int64_t(r.bottom)-r.top>2048){PaceFlush(true,PaceReason::Capacity);SetLastError(error);return false;}
    if(pending.target&&(pending.target!=window||pending.epoch!=pacingEpoch.load())){PaceFlush(true,PaceReason::Foreign);if(!pending.queue.count)PaceClear();}
    if(!pending.target||pending.target!=window||!pending.success||!PaceTarget()){if(pending.target)PaceFlush(true,PaceReason::Foreign);SetLastError(error);return false;}
    if(pending.queue.count&&now>=pending.due)PaceFlush(true,PaceReason::Due);
    if(pending.queue.count==BrushLabPacing::Queue::Capacity){PaceFlush(true,PaceReason::Capacity);SetLastError(error);return false;}
    if(!pending.target||!pacingEpoch.load()||pacingFault.load()){SetLastError(error);return false;}
    if(!pending.timer){const auto id=++timerCounter;if(!id){SetLastError(error);return false;}
        if(!SetTimer(reinterpret_cast<HWND>(pacingHost.load()),id,10,PaceTimer)){PaceFlush(true,PaceReason::Capacity);SetLastError(error);return false;}pending.timer=id;}
    if(!pending.queue.count)pending.due=now+std::max<int64_t>(1,pacingFrequency*8/1000);
    if(!pending.queue.Add(r,now)){PaceFlush(true,PaceReason::Capacity);SetLastError(error);return false;}
    pendingInvalidations=pending.queue.requests;result=pending.success;SetLastError(error);return true;
}

bool ReadDrag(const MSG* input,uint64_t& window)noexcept{
    // Caller checks the drag epoch first: dormant mode performs no extra key or
    // ownership query. The message and all native dirty work remain untouched.
    const DWORD error=GetLastError();BrushLabDrag::Input candidate{};bool match=false;
    __try {
        if(input&&input->hwnd&&input->message==WM_MOUSEMOVE&&input->wParam==(MK_LBUTTON|MK_CONTROL)){
            candidate.window=reinterpret_cast<uintptr_t>(input->hwnd);candidate.message=input->message;candidate.wParam=input->wParam;
            candidate.altDown=(dragKeyState(VK_MENU)&0x8000)!=0;
            if(candidate.altDown){DWORD pid=0;candidate.ownerThread=GetWindowThreadProcessId(input->hwnd,&pid);candidate.ownerPid=pid;
                candidate.currentPid=GetCurrentProcessId();candidate.currentThread=GetCurrentThreadId();match=BrushLabDrag::Matches(candidate);}
        }
    }__except(EXCEPTION_EXECUTE_HANDLER){match=false;}
    window=match?candidate.window:0;SetLastError(error);return match;
}
void DispatchBoundaryBegin(uint64_t epoch,const MSG* input)noexcept{
    uint64_t window=0;const bool hover=ReadHover(input,window);PaceAfterPump(input,true);
    ++hoverDepth;hoverEligible=hoverDepth==1&&hover;hoverWindow=window;coalescer.Enter(epoch,window,hover);
    const auto drag=dragEpoch.load(std::memory_order_seq_cst);uint64_t dragWindow=0;
    const bool allow=drag&&hoverDepth==1&&ReadDrag(input,dragWindow);dragCoalescer.Enter(drag,dragWindow,allow);
}
void DispatchBoundaryEnd()noexcept{
    PaceFlush(false,PaceReason::Due);dragCoalescer.Leave();coalescer.Leave();if(hoverDepth)--hoverDepth;hoverEligible=false;
}
__declspec(noinline) LRESULT WINAPI DispatchObserved(const MSG* input,uint32_t caller) {
    const auto optimization=optimizationEpoch.load(std::memory_order_seq_cst);
    if(!activeEpoch.load(std::memory_order_seq_cst)&&!optimization&&!pacingEpoch.load()&&!dragEpoch.load()&&!previewEpoch.load()&&!pending.target&&!coalescer.depth&&!dragCoalescer.depth)return dispatchOriginal(input);
    const DWORD error=GetLastError();DispatchBoundaryBegin(optimization,input);
    LRESULT value=0;ScopeState scope{};
    __try{
        Observation observation{};observation.arg0=reinterpret_cast<uintptr_t>(input);ReadMessage(input,observation);
        ScopeBegin(scope,4,caller,nullptr,&observation);SetLastError(error);
        value=dispatchOriginal(input);scope.Result(static_cast<uint64_t>(value));
    }__finally{
        ScopeEnd(scope);DispatchBoundaryEnd();
    }
    return value;
}
bool ReadPreviewRelease(const MSG* input)noexcept{
    __try{
        if(!input)return false;
        const auto m=input->message;
        return m==WM_LBUTTONUP||m==WM_RBUTTONUP||m==WM_MBUTTONUP||m==WM_XBUTTONUP||
            m==WM_KEYUP||m==WM_SYSKEYUP||m==WM_POINTERUP||
            m==WM_CAPTURECHANGED||m==WM_CANCELMODE||m==WM_KILLFOCUS||
            m==WM_DESTROY||m==WM_NCDESTROY||m==WM_CLOSE||m==WM_COMMAND||m==WM_SYSCOMMAND;
    }__except(EXCEPTION_EXECUTE_HANDLER){return true;}
}
__declspec(noinline) LRESULT WINAPI DispatchCore(const MSG* input,uint32_t caller) {
    if(PreviewPaceHasPending()&&ReadPreviewRelease(input))PreviewPaceFlush(BrushLabPreviewPace::Reason::Release);
    if(!previewEpoch.load()&&!activeEpoch.load()&&!queueState.depth&&!queueState.HasPending()&&!PreviewPaceHasPending())return DispatchObserved(input,caller);
    QueueDispatchFrame frame;LRESULT result=0;
    __try{QueueDispatchBegin(frame,input);result=DispatchObserved(input,caller);}
    __finally{QueueDispatchEnd(frame);}
    return result;
}
std::atomic<DWORD> activeToolOwnerThread{0};
bool ReadDispatchedMessageId(const MSG* input,UINT& out)noexcept{
    if(!input)return false;
    __try{out=input->message;return true;}
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
void RefreshActiveToolAfterDispatch(const MSG* input)noexcept{
    const DWORD ownerTid=activeToolOwnerThread.load(std::memory_order_relaxed);
    if(!hostBase||!ownerTid||GetCurrentThreadId()!=ownerTid||!BrushLabMouseBridge::Enabled())return;
    UINT msg=0;
    if(!ReadDispatchedMessageId(input,msg))return;
    bool shouldRefresh=false;
    switch(msg){
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
    case WM_MBUTTONUP:
    case WM_XBUTTONUP:
    case WM_KEYDOWN:
    case WM_KEYUP:
    case WM_SYSKEYDOWN:
    case WM_SYSKEYUP:
    case WM_CHAR:
    case WM_COMMAND:
    case WM_SYSCOMMAND:
    case WM_ACTIVATE:
    case WM_SETFOCUS:
    case WM_POINTERDOWN:
    case WM_POINTERUP:
    case WM_POINTERENTER:
    case WM_POINTERACTIVATE:
        shouldRefresh=true;
        break;
    case WM_MOUSEMOVE:
    case WM_TIMER:
    case WM_POINTERUPDATE:{
        thread_local ULONGLONG lastPollTick=0;
        const ULONGLONG now=GetTickCount64();
        if(!lastPollTick||(now-lastPollTick)>=32u){
            lastPollTick=now;
            shouldRefresh=true;
        }
        break;
    }
    default:
        break;
    }
    if(!shouldRefresh)return;
    const DWORD saved=GetLastError();
    bool toNonBrush=false;
    BrushLabActiveTool::RefreshOnOwnerThread(hostBase,&toNonBrush);
    if(toNonBrush){
        BrushLabInputTrace::ObserveGuideAbort(0,0);
    }
    SetLastError(saved);
}
__declspec(noinline) LRESULT WINAPI HookDispatch(const MSG* input) {
    BrushLabVramHost::FlushPendingStrokeCompositeIfDue();
    const auto caller=Caller(reinterpret_cast<uintptr_t>(_ReturnAddress()));
    if(BrushLabDocumentWindow::FilterDispatch(input))return 0;
    if(BrushLabTabWindow::FilterDispatch(input))return 0;
    const LRESULT result=BrushLabInputTrace::Dispatch(input,caller,DispatchCore);
    RefreshActiveToolAfterDispatch(input);
    return result;
}
// Tier 2.4: MouseBridge catchup-burst viewport composite pacing (UI owner thread only).
// Coalesces redundant intermediate InvalidateRect / UpdateWindow calls during synchronous
// multi-point catchup bursts, flushing at ~60 Hz (16ms) and unconditionally at burst exit / BeginPaint.
struct BurstPaceState {
    bool active = false;
    HWND target = nullptr;
    bool hasRect = false;
    bool fullClient = false;
    RECT dirty{};
    int64_t lastFlushQpc = 0;
    int64_t flushIntervalTicks = 0;
};
thread_local BurstPaceState burstPace{};
std::atomic<uint64_t> burstCoalescedInvalidates{0};
std::atomic<uint64_t> burstSuppressedUpdates{0};
std::atomic<uint64_t> burstFlushes{0};

void FlushBurstPaceDirtyLocked(int64_t nowQpc = 0) noexcept {
    if (!burstPace.target || (!burstPace.hasRect && !burstPace.fullClient)) return;
    const DWORD saved = GetLastError();
    const HWND target = burstPace.target;
    const bool full = burstPace.fullClient;
    const RECT rect = burstPace.dirty;
    burstPace.hasRect = false;
    burstPace.fullClient = false;
    burstPace.dirty = {};
    burstPace.lastFlushQpc = nowQpc > 0 ? nowQpc : Qpc();
    if (invalidateOriginal && IsWindow(target)) {
        invalidateOriginal(target, full ? nullptr : &rect, FALSE);
        burstFlushes.fetch_add(1, std::memory_order_relaxed);
    }
    SetLastError(saved);
}

void HandleMouseCatchupBurstPace(HWND canvas, unsigned action) noexcept {
    const DWORD saved = GetLastError();
    if (action == 0u) {
        BrushLabVramHost::NotifyCompositeBurstAction(0u);
        if (burstPace.active) FlushBurstPaceDirtyLocked();
        burstPace.active = (canvas != nullptr && invalidateOriginal != nullptr);
        burstPace.target = burstPace.active ? canvas : nullptr;
        burstPace.hasRect = false;
        burstPace.fullClient = false;
        burstPace.dirty = {};
        burstPace.lastFlushQpc = Qpc();
        LARGE_INTEGER freq{};
        const int64_t hz = (QueryPerformanceFrequency(&freq) && freq.QuadPart > 0) ? freq.QuadPart : 10000000LL;
        burstPace.flushIntervalTicks = (std::max<int64_t>)(1, hz * 16 / 1000);
    } else if (action == 1u) {
        BrushLabVramHost::NotifyCompositeBurstAction(1u);
        if (burstPace.active && (burstPace.hasRect || burstPace.fullClient)) {
            const int64_t now = Qpc();
            if (burstPace.flushIntervalTicks > 0 && (now - burstPace.lastFlushQpc) >= burstPace.flushIntervalTicks) {
                FlushBurstPaceDirtyLocked(now);
            }
        }
    } else {
        BrushLabVramHost::NotifyCompositeBurstAction(2u);
        burstPace.active = false;
        FlushBurstPaceDirtyLocked();
        burstPace.target = nullptr;
    }
    SetLastError(saved);
}

__declspec(noinline) HDC WINAPI HookBegin(HWND window,LPPAINTSTRUCT paint) {
    BrushLabVramHost::FlushPendingStrokeComposite();
    if (burstPace.active && window == burstPace.target && (burstPace.hasRect || burstPace.fullClient)) {
        FlushBurstPaceDirtyLocked();
    }
    const auto caller=Caller(reinterpret_cast<uintptr_t>(_ReturnAddress()));
    BoundaryState boundary=BoundaryBegin();HDC value=nullptr;ScopeState scope{};
    __try{
        if(activeEpoch.load(std::memory_order_seq_cst)){
            const DWORD error=GetLastError();Observation observation{};observation.window=reinterpret_cast<uintptr_t>(window);observation.arg0=reinterpret_cast<uintptr_t>(paint);observation.windowSource=1;
            ScopeBegin(scope,5,caller,nullptr,&observation);SetLastError(error);
        }
        value=beginOriginal(window,paint);if(scope.admitted&&value)PaintBegin(scope.epoch,window,paint);scope.Result(reinterpret_cast<uintptr_t>(value));
    }__finally{
        ScopeEnd(scope);BoundaryEnd(boundary);
    }
    return value;
}
__declspec(noinline) BOOL WINAPI HookEnd(HWND window,const PAINTSTRUCT* paint) {
    const auto caller=Caller(reinterpret_cast<uintptr_t>(_ReturnAddress()));
    BoundaryState boundary=BoundaryBegin();BOOL value=FALSE;ScopeState scope{};
    __try{
        if(activeEpoch.load(std::memory_order_seq_cst)){
            const DWORD error=GetLastError();Observation observation{};observation.window=reinterpret_cast<uintptr_t>(window);observation.arg0=reinterpret_cast<uintptr_t>(paint);observation.windowSource=1;
            ScopeBegin(scope,6,caller,nullptr,&observation);SetLastError(error);
        }
        value=endOriginal(window,paint);if(scope.admitted)PaintEnd(scope.epoch,window,paint);scope.Result(static_cast<uint32_t>(value));
    }__finally{
        ScopeEnd(scope);BoundaryEnd(boundary);
    }
    return value;
}
__declspec(noinline) HANDLE WINAPI HookProp(HWND window,LPCWSTR name) {
    if(!activeEpoch.load(std::memory_order_seq_cst))return propOriginal(window,name);
    const auto caller=Caller(reinterpret_cast<uintptr_t>(_ReturnAddress()));
    const DWORD error=GetLastError();Observation observation{};observation.window=reinterpret_cast<uintptr_t>(window);observation.arg0=reinterpret_cast<uintptr_t>(name);observation.windowSource=1;
    ScopeState scope{};ScopeBegin(scope,7,caller,nullptr,&observation);SetLastError(error);
    HANDLE value=nullptr;
    __try{value=propOriginal(window,name);scope.Result(reinterpret_cast<uintptr_t>(value));}
    __finally{ScopeEnd(scope);}
    return value;
}
bool ReadRect(const RECT* input,BrushLabCoalescer::Rect& rectangle)noexcept{
    __try {if(!input)return false;rectangle={input->left,input->top,input->right,input->bottom};return rectangle.Valid();}
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
void CountInvalidation(ScopeState& scope,bool suppressed,bool mode,bool deferred=false)noexcept{
    if(!scope.admitted)return;const auto second=totals.Second(scope.begin);if(second>=45)return;
    auto& bin=optimizationBins[second];++bin.attempted;if(suppressed)++bin.suppressed;else if(deferred)++bin.deferred;else ++bin.forwarded;bin.modes.fetch_or(mode?2:1,std::memory_order_relaxed);bin.paceModes.fetch_or(deferred?2:(pacingEpoch.load()?2:1),std::memory_order_relaxed);AtomicMax(bin.pendingPeak,pendingInvalidations.load());
}
void CountDrag(ScopeState& scope,bool equal,bool suppressed)noexcept{
    ++dragEligibleInvalidations;if(equal)++dragEqualInvalidations;
    if(suppressed)++dragSuppressedInvalidations;else ++dragForwardedInvalidations;
    if(!scope.admitted)return;const auto second=totals.Second(scope.begin);if(second>=45)return;
    auto& bin=optimizationBins[second];++bin.dragEligible;if(equal)++bin.dragEqual;
    if(suppressed)++bin.dragSuppressed;else ++bin.dragForwarded;
    bin.dragModes.fetch_or(2,std::memory_order_relaxed);
    if(scope.slot<Capacity){auto& r=records[scope.slot];r.dragEligible=1;r.dragEqual=equal?1:0;r.dragSuppressed=suppressed?1:0;}
}
BOOL CallInvalidateWithDepth(HWND window,const RECT* rectangle,BOOL erase,DWORD entryError){
    NativeDepthBegin();BOOL value=FALSE;SetLastError(entryError);
    __try{value=invalidateOriginal(window,rectangle,erase);}
    __finally{NativeDepthEnd();}
    return value;
}
BOOL CallInvalidateWithBoundary(HWND window,const RECT* rectangle,BOOL erase,DWORD entryError){
    BoundaryState boundary=BoundaryBegin();BOOL value=FALSE;SetLastError(entryError);
    __try{value=invalidateOriginal(window,rectangle,erase);}
    __finally{BoundaryEnd(boundary);}
    return value;
}
__declspec(noinline) BOOL WINAPI HookInvalidate(HWND window,const RECT* rectangle,BOOL erase) {
    if (burstPace.active && window == burstPace.target && erase == FALSE) {
        const DWORD saved = GetLastError();
        if (!rectangle) {
            burstPace.fullClient = true;
            burstPace.hasRect = false;
        } else if (!burstPace.fullClient) {
            RECT r{};
            bool ok = false;
            __try { r = *rectangle; ok = (r.right > r.left && r.bottom > r.top); }
            __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
            if (ok) {
                if (!burstPace.hasRect) {
                    burstPace.dirty = r;
                    burstPace.hasRect = true;
                } else {
                    if (r.left < burstPace.dirty.left) burstPace.dirty.left = r.left;
                    if (r.top < burstPace.dirty.top) burstPace.dirty.top = r.top;
                    if (r.right > burstPace.dirty.right) burstPace.dirty.right = r.right;
                    if (r.bottom > burstPace.dirty.bottom) burstPace.dirty.bottom = r.bottom;
                }
            }
        }
        burstCoalescedInvalidates.fetch_add(1, std::memory_order_relaxed);
        SetLastError(saved);
        return TRUE;
    }
    if(!activeEpoch.load(std::memory_order_seq_cst)&&!optimizationEpoch.load(std::memory_order_seq_cst)&&
       !pacingEpoch.load()&&!dragEpoch.load()&&!previewEpoch.load()&&!pending.target&&
       !coalescer.depth&&!coalescer.barriers&&!dragCoalescer.depth&&!dragCoalescer.barriers&&
       !hoverDepth&&!pacingBarriers&&!pacingFlushDepth&&!queueState.depth&&!queueState.barriers&&
       !queueState.busy&&!queueState.HasPending()&&!queueDispatch&&!queueGenerator&&!queueEnqueue)
        return invalidateOriginal(window,rectangle,erase);
    const DWORD error=GetLastError();++attemptedInvalidations;
    const auto epoch=optimizationEpoch.load(std::memory_order_seq_cst);
    const auto caller=Caller(reinterpret_cast<uintptr_t>(_ReturnAddress()));
    const auto returnSlot=reinterpret_cast<uintptr_t>(_AddressOfReturnAddress());
    Observation observation{};observation.window=reinterpret_cast<uintptr_t>(window);observation.arg0=reinterpret_cast<uintptr_t>(rectangle);observation.windowSource=1;observation.flags=static_cast<uint32_t>(erase);
    ScopeState scope{};ScopeBegin(scope,8,caller,nullptr,&observation);
    BOOL value=FALSE;
    __try{
        BrushLabCoalescer::Rect copied{};
        const auto invWrapRet=BrushLabOrigin::WrapperReturn();
        if(scope.admitted&&caller==invWrapRet){
            const auto origin=BrushLabOrigin::ReadCurrent(returnSlot,caller,hostBase);
            const auto second=totals.Second(scope.begin);if(second<45)++optimizationBins[second].origins[BrushLabOrigin::Bucket(origin)];
            if(scope.slot<Capacity){records[scope.slot].originKnown=origin.known?1:0;records[scope.slot].originRva=origin.rva;}
        }
        const bool target=caller==invWrapRet&&erase==FALSE&&ReadRect(rectangle,copied);
        const bool paceEligible=target&&hoverEligible&&hoverDepth==1&&hoverWindow==reinterpret_cast<uintptr_t>(window)&&pacingEpoch.load()&&!pacingBarriers;
        const bool eligible=target&&coalescer.Allows(epoch,reinterpret_cast<uintptr_t>(window));
        const auto drag=dragEpoch.load(std::memory_order_seq_cst);
        const bool dragEligible=target&&dragCoalescer.Allows(drag,reinterpret_cast<uintptr_t>(window));
        const auto dragPrevious=dragEligible?dragCoalescer.Find(copied):0;
        bool handled=false;
        if(dragPrevious&&dragEpoch.load(std::memory_order_seq_cst)==drag){
            ++suppressedInvalidations;scope.Suppressed();scope.Result(static_cast<uint32_t>(dragPrevious));
            CountDrag(scope,true,true);CountInvalidation(scope,true,epoch!=0);SetLastError(error);value=dragPrevious;handled=true;
        }
        if(!handled&&eligible){const auto previous=coalescer.Find(copied);
            if(previous&&optimizationEpoch.load(std::memory_order_seq_cst)==epoch){++suppressedInvalidations;scope.Suppressed();scope.Result(static_cast<uint32_t>(previous));CountInvalidation(scope,true,true);SetLastError(error);value=previous;handled=true;}}
        BOOL deferredResult=0;
        if(!handled&&paceEligible&&PaceTry(window,copied,deferredResult)){++deferredInvalidations;scope.Deferred();scope.Result(static_cast<uint32_t>(deferredResult));CountInvalidation(scope,false,epoch!=0,true);SetLastError(error);value=deferredResult;handled=true;}
        if(!handled){
            if(!paceEligible)PaceFlush(true,PaceReason::Foreign);
            ++forwardedInvalidations;const auto revision=coalescer.revision;const auto dragRevision=dragCoalescer.revision;const auto paceEpochBefore=pacingEpoch.load();
            if(eligible||paceEligible||dragEligible)value=CallInvalidateWithDepth(window,rectangle,erase,error);
            else value=CallInvalidateWithBoundary(window,rectangle,erase,error);
            const DWORD nativeError=GetLastError();
            if(eligible&&optimizationEpoch.load(std::memory_order_seq_cst)==epoch)coalescer.Remember(copied,value,epoch,revision);
            if(dragEligible){
                if(dragEpoch.load(std::memory_order_seq_cst)==drag)dragCoalescer.Remember(copied,value,drag,dragRevision);
                CountDrag(scope,dragPrevious!=0,false);
            }
            if(paceEligible&&value&&coalescer.revision==revision&&pacingEpoch.load()==paceEpochBefore&&hoverEligible&&hoverDepth==1&&hoverWindow==reinterpret_cast<uintptr_t>(window))PaceSeed(window,value);
            scope.Result(static_cast<uint32_t>(value));CountInvalidation(scope,false,epoch!=0);SetLastError(nativeError);
        }
    }__finally{
        ScopeEnd(scope);
    }
    return value;
}
__declspec(noinline) BOOL WINAPI HookUpdate(HWND window) {
    BrushLabVramHost::FlushPendingStrokeComposite();
    if (burstPace.active && window == burstPace.target) {
        const DWORD saved = GetLastError();
        const int64_t now = Qpc();
        if (burstPace.flushIntervalTicks > 0 && (now - burstPace.lastFlushQpc) < burstPace.flushIntervalTicks) {
            burstSuppressedUpdates.fetch_add(1, std::memory_order_relaxed);
            SetLastError(saved);
            return TRUE;
        }
        FlushBurstPaceDirtyLocked(now);
        SetLastError(saved);
    }
    const auto caller=Caller(reinterpret_cast<uintptr_t>(_ReturnAddress()));
    BoundaryState boundary=BoundaryBegin();BOOL value=FALSE;ScopeState scope{};
    __try{
        if(activeEpoch.load(std::memory_order_seq_cst)){
            const DWORD error=GetLastError();Observation observation{};observation.window=reinterpret_cast<uintptr_t>(window);observation.windowSource=1;
            ScopeBegin(scope,9,caller,nullptr,&observation);SetLastError(error);
        }
        value=updateOriginal(window);scope.Result(static_cast<uint32_t>(value));
    }__finally{
        ScopeEnd(scope);BoundaryEnd(boundary);
    }
    return value;
}
HCURSOR WINAPI TipCursorCall(HCURSOR cursor){return BrushLabTip::SetForHost(cursor,cursorOriginal);}
__declspec(noinline) HCURSOR WINAPI HookCursor(HCURSOR cursor) {
    const auto caller=Caller(reinterpret_cast<uintptr_t>(_ReturnAddress()));
    if(!activeEpoch.load(std::memory_order_seq_cst))return BrushLabInputTrace::SetNativeCursor(cursor,caller,TipCursorCall);
    const DWORD error=GetLastError();Observation observation{};observation.arg0=reinterpret_cast<uintptr_t>(cursor);
    ScopeState scope{};ScopeBegin(scope,10,caller,nullptr,&observation);SetLastError(error);
    HCURSOR value=nullptr;
    __try{value=BrushLabInputTrace::SetNativeCursor(cursor,caller,TipCursorCall);scope.Result(reinterpret_cast<uintptr_t>(value));}
    __finally{ScopeEnd(scope);}
    return value;
}
template<class Function,class... Args>
auto WithSehBoundary(HWND window,UINT message,WPARAM wp,LPARAM lp,
    BrushLabInputTrace::BoundaryOrigin origin,Function original,Args... args)
    -> decltype(original(args...)) {
    const auto entry=GetLastError();
    BrushLabInputTrace::ObserveBoundary(window,message,wp,lp,origin);
    SetLastError(entry);
    DWORD nativeError=entry;
    BoundaryState boundary=BoundaryBegin();
    decltype(original(args...)) result{};
    __try{
        SetLastError(entry);
        result=BrushLabNativeBoundary::Detail::InvokeCaptureError(nativeError,original,args...);
    }__finally{
        BoundaryEnd(boundary);
        SetLastError(nativeError);
    }
    return result;
}
__declspec(noinline) BOOL WINAPI HookBoundary0(HWND w,LPRECT r,BOOL erase){
    BoundaryState boundary=BoundaryBegin();BOOL result=FALSE;
    __try{result=boundaryOriginal0(w,r,erase);}__finally{BoundaryEnd(boundary);}return result;
}
__declspec(noinline) int WINAPI HookBoundary1(HWND w,HRGN r,BOOL erase){
    BoundaryState boundary=BoundaryBegin();int result=0;
    __try{result=boundaryOriginal1(w,r,erase);}__finally{BoundaryEnd(boundary);}return result;
}
LRESULT WINAPI DefaultCursorProcedure(HWND w,UINT m,WPARAM wp,LPARAM lp){
    if(BrushLabTip::HandleDefaultCursorMessage(w,m,wp,lp))return TRUE;
    return boundaryOriginal2(w,m,wp,lp);
}
__declspec(noinline) LRESULT WINAPI HookBoundary2(HWND w,UINT m,WPARAM wp,LPARAM lp){
    const auto result=WithSehBoundary(w,m,wp,lp,BrushLabInputTrace::BoundaryOrigin::DefWindowProc,DefaultCursorProcedure,w,m,wp,lp);
    BrushLabTip::AfterNativeCursorMessage(w,m,wp,lp);return result;
}
__declspec(noinline) LRESULT WINAPI HookBoundary3(HWND w,UINT m,WPARAM wp,LPARAM lp,UINT flags,UINT timeout,PDWORD_PTR result){return WithSehBoundary(w,m,wp,lp,BrushLabInputTrace::BoundaryOrigin::SendMessageTimeout,boundaryOriginal3,w,m,wp,lp,flags,timeout,result);}
__declspec(noinline) BOOL WINAPI HookBoundary4(LPMSG m,HWND w,UINT low,UINT high){
    const bool queueEntered=QueueBoundaryBegin(BrushLabQueue::Reason::Consumer);
    BOOL result=FALSE;bool depthEntered=false;
    __try{
        PaceFlush(false,PaceReason::Due);NativeDepthBegin();depthEntered=true;CacheBoundary();
        result=boundaryOriginal4(m,w,low,high);
        const auto error=GetLastError();
        if(result>0&&BrushLabTelemetry::Enabled()&&passivePen.ObserveMsgPtr(m))BrushLabTelemetry::NotifyActivity();
        BrushLabInputTrace::AfterGet(m,result);BrushLabStylusBridge::PollWintabDrainOnOwnerThread();PaceAfterPump(m,result>0);CacheBoundary();SetLastError(error);
    }__finally{
        if(depthEntered)NativeDepthEnd();
        QueueBoundaryEnd(queueEntered);
    }
    return result;
}
__declspec(noinline) BOOL WINAPI HookBoundary5(HWND w,UINT m,WPARAM wp,LPARAM lp){return WithSehBoundary(w,m,wp,lp,BrushLabInputTrace::BoundaryOrigin::SendNotifyMessage,boundaryOriginal5,w,m,wp,lp);}
__declspec(noinline) LRESULT WINAPI HookBoundary6(HWND w,UINT m,WPARAM wp,LPARAM lp){return WithSehBoundary(w,m,wp,lp,BrushLabInputTrace::BoundaryOrigin::SendMessage,boundaryOriginal6,w,m,wp,lp);}
__declspec(noinline) BOOL WINAPI HookBoundary7(LPMSG m,HWND w,UINT low,UINT high,UINT remove){
    const bool queueEntered=QueueBoundaryBegin(BrushLabQueue::Reason::Consumer);
    BOOL result=FALSE;bool depthEntered=false;
    __try{
        PaceFlush(false,PaceReason::Due);NativeDepthBegin();depthEntered=true;CacheBoundary();
        result=boundaryOriginal7(m,w,low,high,remove);
        const auto error=GetLastError();
        if(result&&(remove&PM_REMOVE)&&BrushLabTelemetry::Enabled()&&passivePen.ObserveMsgPtr(m))BrushLabTelemetry::NotifyActivity();
        BrushLabInputTrace::AfterPeek(m,result,remove);BrushLabStylusBridge::PollWintabDrainOnOwnerThread();if(result)PaceAfterPump(m,true);else PaceFlush(false,PaceReason::Due);CacheBoundary();SetLastError(error);
    }__finally{
        if(depthEntered)NativeDepthEnd();
        QueueBoundaryEnd(queueEntered);
    }
    return result;
}
__declspec(noinline) LRESULT WINAPI HookBoundary8(WNDPROC proc,HWND w,UINT m,WPARAM wp,LPARAM lp){
    const auto result=WithSehBoundary(w,m,wp,lp,BrushLabInputTrace::BoundaryOrigin::CallWindowProc,boundaryOriginal8,proc,w,m,wp,lp);
    BrushLabTip::AfterNativeCursorMessage(w,m,wp,lp);return result;
}
__declspec(noinline) BOOL WINAPI HookBoundary9(HWND w){PreviewPaceFlush(BrushLabPreviewPace::Reason::Lifetime);BoundaryState boundary=LifetimeBoundaryBegin();BOOL result=FALSE;__try{result=boundaryOriginal9(w);}__finally{LifetimeBoundaryEnd(boundary);}return result;}
__declspec(noinline) BOOL WINAPI HookBoundary10(HWND w,int show){PreviewPaceFlush(BrushLabPreviewPace::Reason::Lifetime);BoundaryState boundary=LifetimeBoundaryBegin();BOOL result=FALSE;__try{result=boundaryOriginal10(w,show);}__finally{LifetimeBoundaryEnd(boundary);}return result;}
__declspec(noinline) BOOL WINAPI HookBoundary11(HWND w,int x,int y,int width,int height,BOOL paint){BoundaryState boundary=LifetimeBoundaryBegin();BOOL result=FALSE;__try{result=boundaryOriginal11(w,x,y,width,height,paint);}__finally{LifetimeBoundaryEnd(boundary);}return result;}
__declspec(noinline) BOOL WINAPI HookBoundary12(HWND w,HWND after,int x,int y,int width,int height,UINT flags){BoundaryState boundary=LifetimeBoundaryBegin();BOOL result=FALSE;__try{result=boundaryOriginal12(w,after,x,y,width,height,flags);}__finally{LifetimeBoundaryEnd(boundary);}return result;}
__declspec(noinline) HWND WINAPI HookBoundary13(HWND w,HWND parent){PreviewPaceFlush(BrushLabPreviewPace::Reason::Lifetime);BoundaryState boundary=LifetimeBoundaryBegin();HWND result=nullptr;__try{result=boundaryOriginal13(w,parent);}__finally{LifetimeBoundaryEnd(boundary);}return result;}
__declspec(noinline) DWORD WINAPI HookQueueWait(HANDLE h,DWORD ms){const bool entered=QueueBoundaryBegin();DWORD result=0;__try{result=queueWaitOriginal(h,ms);}__finally{QueueBoundaryEnd(entered);}return result;}
__declspec(noinline) DWORD WINAPI HookQueueWaitEx(HANDLE h,DWORD ms,BOOL alert){const bool entered=QueueBoundaryBegin();DWORD result=0;__try{result=queueWaitExOriginal(h,ms,alert);}__finally{QueueBoundaryEnd(entered);}return result;}
__declspec(noinline) void WINAPI HookQueueSleep(DWORD ms){const bool entered=QueueBoundaryBegin();__try{queueSleepOriginal(ms);}__finally{QueueBoundaryEnd(entered);}}
__declspec(noinline) DWORD WINAPI HookQueueMsgWait(DWORD count,const HANDLE* handles,BOOL all,DWORD ms,DWORD mask){const bool entered=QueueBoundaryBegin();DWORD result=0;__try{result=queueMsgWaitOriginal(count,handles,all,ms,mask);}__finally{QueueBoundaryEnd(entered);}return result;}
__declspec(noinline) int WINAPI HookQueueMessageBox(HWND w,LPCWSTR text,LPCWSTR caption,UINT type){PreviewPaceFlush(BrushLabPreviewPace::Reason::Sync);const bool entered=QueueBoundaryBegin();int result=0;__try{result=queueMessageBoxOriginal(w,text,caption,type);}__finally{QueueBoundaryEnd(entered);}return result;}
__declspec(noinline) HRESULT WINAPI HookQueueDragDrop(void* data,void* source,DWORD effects,DWORD* out){PreviewPaceFlush(BrushLabPreviewPace::Reason::Sync);const bool entered=QueueBoundaryBegin();HRESULT result=E_FAIL;__try{result=queueDragDropOriginal(data,source,effects,out);}__finally{QueueBoundaryEnd(entered);}return result;}
bool PrepareIat() noexcept {
    void* replacements[]={reinterpret_cast<void*>(HookDispatch),reinterpret_cast<void*>(HookBegin),reinterpret_cast<void*>(HookEnd),reinterpret_cast<void*>(HookProp),reinterpret_cast<void*>(HookInvalidate),reinterpret_cast<void*>(HookUpdate),reinterpret_cast<void*>(HookCursor),reinterpret_cast<void*>(HookBoundary0),reinterpret_cast<void*>(HookBoundary1),reinterpret_cast<void*>(HookBoundary2),reinterpret_cast<void*>(HookBoundary3),reinterpret_cast<void*>(HookBoundary4),reinterpret_cast<void*>(HookBoundary5),reinterpret_cast<void*>(HookBoundary6),reinterpret_cast<void*>(HookBoundary7),reinterpret_cast<void*>(HookBoundary8),reinterpret_cast<void*>(HookBoundary9),reinterpret_cast<void*>(HookBoundary10),reinterpret_cast<void*>(HookBoundary11),reinterpret_cast<void*>(HookBoundary12),reinterpret_cast<void*>(HookBoundary13)};
    const auto& prof=BrushLabProfileV2::Active();
    const auto user32Slots=prof.User32IatSlots();
    BrushLabIat::Spec specs[27]{};
    for(unsigned n=0;n<21;++n)specs[n]={user32Slots[n].rva,"USER32.dll",user32Slots[n].name,replacements[n]};
    specs[21]={prof.iat.WaitForSingleObject,"KERNEL32.dll","WaitForSingleObject",reinterpret_cast<void*>(HookQueueWait)};
    specs[22]={prof.iat.WaitForSingleObjectEx,"KERNEL32.dll","WaitForSingleObjectEx",reinterpret_cast<void*>(HookQueueWaitEx)};
    specs[23]={prof.iat.Sleep,"KERNEL32.dll","Sleep",reinterpret_cast<void*>(HookQueueSleep)};
    specs[24]={prof.iat.MsgWaitForMultipleObjects,"USER32.dll","MsgWaitForMultipleObjects",reinterpret_cast<void*>(HookQueueMsgWait)};
    specs[25]={prof.iat.MessageBoxW,"USER32.dll","MessageBoxW",reinterpret_cast<void*>(HookQueueMessageBox)};
    specs[26]={prof.iat.DoDragDrop,"ole32.dll","DoDragDrop",reinterpret_cast<void*>(HookQueueDragDrop)};
    BrushLabIat::PrepareOptions iatOpts{};
    iatOpts.allowPackedRuntimeFallback=prof.isPackedHost;
    iatOpts.rdataBegin=prof.rdataBegin;
    iatOpts.rdataEnd=prof.rdataEnd;
    if(!iatTransaction.Prepare(hostBase,specs,27,iatOpts))return false;
    dispatchOriginal=reinterpret_cast<decltype(dispatchOriginal)>(iatTransaction.entries[0].original);
    beginOriginal=reinterpret_cast<decltype(beginOriginal)>(iatTransaction.entries[1].original);
    endOriginal=reinterpret_cast<decltype(endOriginal)>(iatTransaction.entries[2].original);
    propOriginal=reinterpret_cast<decltype(propOriginal)>(iatTransaction.entries[3].original);
    invalidateOriginal=reinterpret_cast<decltype(invalidateOriginal)>(iatTransaction.entries[4].original);
    updateOriginal=reinterpret_cast<decltype(updateOriginal)>(iatTransaction.entries[5].original);
    cursorOriginal=reinterpret_cast<decltype(cursorOriginal)>(iatTransaction.entries[6].original);
    boundaryOriginal0=reinterpret_cast<decltype(boundaryOriginal0)>(iatTransaction.entries[7].original);
    boundaryOriginal1=reinterpret_cast<decltype(boundaryOriginal1)>(iatTransaction.entries[8].original);
    boundaryOriginal2=reinterpret_cast<decltype(boundaryOriginal2)>(iatTransaction.entries[9].original);
    boundaryOriginal3=reinterpret_cast<decltype(boundaryOriginal3)>(iatTransaction.entries[10].original);
    boundaryOriginal4=reinterpret_cast<decltype(boundaryOriginal4)>(iatTransaction.entries[11].original);
    boundaryOriginal5=reinterpret_cast<decltype(boundaryOriginal5)>(iatTransaction.entries[12].original);
    boundaryOriginal6=reinterpret_cast<decltype(boundaryOriginal6)>(iatTransaction.entries[13].original);
    boundaryOriginal7=reinterpret_cast<decltype(boundaryOriginal7)>(iatTransaction.entries[14].original);
    boundaryOriginal8=reinterpret_cast<decltype(boundaryOriginal8)>(iatTransaction.entries[15].original);
    boundaryOriginal9=reinterpret_cast<decltype(boundaryOriginal9)>(iatTransaction.entries[16].original);
    boundaryOriginal10=reinterpret_cast<decltype(boundaryOriginal10)>(iatTransaction.entries[17].original);
    boundaryOriginal11=reinterpret_cast<decltype(boundaryOriginal11)>(iatTransaction.entries[18].original);
    boundaryOriginal12=reinterpret_cast<decltype(boundaryOriginal12)>(iatTransaction.entries[19].original);
    boundaryOriginal13=reinterpret_cast<decltype(boundaryOriginal13)>(iatTransaction.entries[20].original);
    queueWaitOriginal=reinterpret_cast<decltype(queueWaitOriginal)>(iatTransaction.entries[21].original);
    queueWaitExOriginal=reinterpret_cast<decltype(queueWaitExOriginal)>(iatTransaction.entries[22].original);
    queueSleepOriginal=reinterpret_cast<decltype(queueSleepOriginal)>(iatTransaction.entries[23].original);
    queueMsgWaitOriginal=reinterpret_cast<decltype(queueMsgWaitOriginal)>(iatTransaction.entries[24].original);
    queueMessageBoxOriginal=reinterpret_cast<decltype(queueMessageBoxOriginal)>(iatTransaction.entries[25].original);
    queueDragDropOriginal=reinterpret_cast<decltype(queueDragDropOriginal)>(iatTransaction.entries[26].original);
    return true;
}
const char* lastHookFailStage="none";
unsigned lastHookFailIdx=~0u;
int lastHookFailStatus=0;
bool InstallHooks() noexcept {
    // This MinHook is linked privately into this filter DLL, not imported from
    // CSPMOD. No MH_ALL_HOOKS operation is ever used.
    lastHookFailStage="none";lastHookFailIdx=~0u;lastHookFailStatus=0;
    if(!NativeGuards(hostBase)){lastHookFailStage="native_guards";return false;}
    const MH_STATUS initSt=MH_Initialize();
    if(initSt!=MH_OK){lastHookFailStage="mh_init";lastHookFailStatus=static_cast<int>(initSt);return false;}
    const auto& prof=BrushLabProfileV2::Active();
    void* targets[]={reinterpret_cast<void*>(hostBase+prof.paint.Root),reinterpret_cast<void*>(hostBase+prof.paint.Content),reinterpret_cast<void*>(hostBase+prof.paint.Present),reinterpret_cast<void*>(hostBase+prof.generator.Entry),reinterpret_cast<void*>(hostBase+prof.queue.Enqueue),reinterpret_cast<void*>(hostBase+prof.queue.Start),reinterpret_cast<void*>(hostBase+prof.queue.Cancel),reinterpret_cast<void*>(hostBase+prof.queue.Sync),reinterpret_cast<void*>(hostBase+prof.cost.Controller),reinterpret_cast<void*>(hostBase+prof.cost.Configure),reinterpret_cast<void*>(hostBase+prof.cost.Prepare),reinterpret_cast<void*>(hostBase+prof.cost.Job),reinterpret_cast<void*>(hostBase+prof.cost.Worker),reinterpret_cast<void*>(hostBase+prof.cost.Complete),reinterpret_cast<void*>(hostBase+prof.cost.Alternate),reinterpret_cast<void*>(hostBase+prof.cost.Notify),reinterpret_cast<void*>(hostBase+prof.cost.Copy),reinterpret_cast<void*>(hostBase+prof.cost.Subtool)};
    void* hooks[]={reinterpret_cast<void*>(HookRoot),reinterpret_cast<void*>(HookContent),reinterpret_cast<void*>(HookPresent),reinterpret_cast<void*>(HookGenerator),reinterpret_cast<void*>(HookQueueEnqueue),reinterpret_cast<void*>(HookQueueStart),reinterpret_cast<void*>(HookQueueCancel),reinterpret_cast<void*>(HookQueueSync),reinterpret_cast<void*>(Cost::HookController),reinterpret_cast<void*>(Cost::HookConfigure),reinterpret_cast<void*>(Cost::HookPrepare),reinterpret_cast<void*>(Cost::HookJob),reinterpret_cast<void*>(Cost::HookWorker),reinterpret_cast<void*>(Cost::HookComplete),reinterpret_cast<void*>(Cost::HookAlternate),reinterpret_cast<void*>(Cost::HookNotify),reinterpret_cast<void*>(Cost::HookCopy),reinterpret_cast<void*>(Cost::HookSubtool)};
    void** originals[]={reinterpret_cast<void**>(&rootOriginal),reinterpret_cast<void**>(&contentOriginal),reinterpret_cast<void**>(&presentOriginal),reinterpret_cast<void**>(&generatorOriginal),reinterpret_cast<void**>(&queueEnqueueOriginal),reinterpret_cast<void**>(&queueStartOriginal),reinterpret_cast<void**>(&queueCancelOriginal),reinterpret_cast<void**>(&queueSyncOriginal),reinterpret_cast<void**>(&Cost::controllerOriginal),reinterpret_cast<void**>(&Cost::configureOriginal),reinterpret_cast<void**>(&Cost::prepareOriginal),reinterpret_cast<void**>(&Cost::jobOriginal),reinterpret_cast<void**>(&Cost::workerOriginal),reinterpret_cast<void**>(&Cost::completeOriginal),reinterpret_cast<void**>(&Cost::alternateOriginal),reinterpret_cast<void**>(&Cost::notifyOriginal),reinterpret_cast<void**>(&Cost::copyOriginal),reinterpret_cast<void**>(&Cost::subtoolOriginal)};
    constexpr unsigned count=_countof(targets);static_assert(count==_countof(hooks)&&count==_countof(originals));
    unsigned created=0;bool queued=true;
    for(;created<count;++created){
        const MH_STATUS st=MH_CreateHook(targets[created],hooks[created],originals[created]);
        if(st!=MH_OK){lastHookFailStage="mh_create";lastHookFailIdx=created;lastHookFailStatus=static_cast<int>(st);break;}
    }
    if(created==count)for(unsigned n=0;n<count;++n){
        const MH_STATUS st=MH_QueueEnableHook(targets[n]);
        if(st!=MH_OK){lastHookFailStage="mh_queue";lastHookFailIdx=n;lastHookFailStatus=static_cast<int>(st);queued=false;break;}
    }
    if(created!=count||!queued){for(unsigned n=0;n<created;++n)MH_RemoveHook(targets[n]);MH_Uninitialize();return false;}
    const MH_STATUS applySt=MH_ApplyQueued();
    if(applySt==MH_OK)return true;
    lastHookFailStage="mh_apply";lastHookFailStatus=static_cast<int>(applySt);
    // Apply may have enabled a prefix. Roll back only our targets, but retain
    // all trampolines forever: another thread may already be inside one. Since
    // activeEpoch stays zero, any retained hook is exact original passthrough.
    for(auto* target:targets)MH_DisableHook(target);
    return false;
}
uint64_t CreationTime() noexcept {
    FILETIME creation{},exit{},kernel{},user{};
    return GetProcessTimes(GetCurrentProcess(),&creation,&exit,&kernel,&user)?(uint64_t(creation.dwHighDateTime)<<32)|creation.dwLowDateTime:0;
}
void FreezeCapture()noexcept{
    frozen={};frozen.faulted=pacingFault.load();frozen.initial=captureInitialOptimization;frozen.final=optimizationEpoch.load()!=0;frozen.pacingInitial=captureInitialPacing;frozen.pacingFinal=pacingEpoch.load()!=0;frozen.pending=pendingInvalidations.load();frozen.comparison=compareRequested;frozen.cancelled=comparisonCancelled;
    frozen.dragInitial=captureInitialDrag;frozen.dragFinal=dragEpoch.load()!=0;frozen.dragComparison=compareDrag;frozen.previewInitial=captureInitialPreview;frozen.previewFinal=previewEpoch.load()!=0;frozen.previewComparison=comparePreview;
    for(const auto& endpoint:cpu.endpoints){frozen.cpuPresent+=endpoint.present?1:0;frozen.cpuValid+=endpoint.Valid()?1:0;}
    for(unsigned n=0;n<3;++n)frozen.phases[n]=phaseQpc[n];
    frozen.eventCount=modeEventCount;frozen.eventOverflow=modeEventOverflow;for(unsigned n=0;n<modeEventCount;++n)frozen.events[n]=modeEvents[n];
    for(const auto& b:optimizationBins){frozen.attempted+=b.attempted.load();frozen.forwarded+=b.forwarded.load();frozen.suppressed+=b.suppressed.load();frozen.deferred+=b.deferred.load();frozen.flushCalls+=b.flushCalls.load();frozen.maxAge=std::max(frozen.maxAge,b.maxAge.load());frozen.dead+=b.dead.load();frozen.failures+=b.failures.load();frozen.prepareFailures+=b.prepareFailures.load();frozen.dragEligible+=b.dragEligible.load();frozen.dragEqual+=b.dragEqual.load();frozen.dragForwarded+=b.dragForwarded.load();frozen.dragSuppressed+=b.dragSuppressed.load();for(unsigned n=0;n<PaceReasonCount;++n)frozen.reasons[n]+=b.reasons[n].load();}
}
const char* ComparisonTarget()noexcept{return frozen.comparison?(frozen.previewComparison?"preview_queue":frozen.dragComparison?"drag":"pacing"):"none";}
void ComparisonMode(bool on,unsigned reason=1)noexcept{if(comparePreview)PreviewMode(on,reason);else if(compareDrag)DragMode(on,reason);else PaceMode(on,reason);}
bool ComparisonInitial()noexcept{return comparePreview?captureInitialPreview:compareDrag?captureInitialDrag:captureInitialPacing;}
uint64_t ComparisonUserRevision()noexcept{return comparePreview?previewUserRevision:compareDrag?dragUserRevision:pacingUserRevision;}
void CancelAutomaticMode()noexcept{
    if(running&&compareRequested&&captureTargetRevision==ComparisonUserRevision()&&!ComparisonInitial())ComparisonMode(false,2);
}
void CancelChangedComparison()noexcept{
    if(compareRequested&&!comparisonCancelled&&captureControlRevision!=controlRevision){
        CancelAutomaticMode();comparisonCancelled=true;
        Message(L"控制项已变更；自动对比已取消，保留明确选择并撤销自动开启的功能。");
    }
}
void Header(FILE* f,int64_t stopped,const char* reason,uint64_t epoch,unsigned extension=0) noexcept {
    fprintf(f,"# plugin_version=0.149.0\n# plugin_candidate=R219\n# plugin_dll_sha256=%s\n# plugin_build_id=%s\n",pluginDllSha[0]?pluginDllSha:"private_unavailable",BRUSHLAB_STRING(BRUSHLAB_BUILD_ID));
    fprintf(f,"# schema=%s\n# host_sha256=%s\n# core_sha256=%s\n# ancestry=native_paint_callback_plus_CSP_IAT_API_scopes\n",extension==3?"csp-brush-lab-preview-queue-r82":extension==2?"csp-brush-lab-generators-r79":extension==1?"csp-brush-lab-receivers-r78":"csp-brush-lab-r75",BrushLabProfileV2::Active().hostSha256.c_str(),BrushLabProfile::CoreSha256);
    fprintf(f,"# observer_extension=csp-brush-lab-receivers-r78\n# capture_csv_files=10\n# receiver_file_suffix=receivers\n# generator_extension=csp-brush-lab-generators-r79\n# generator_file_suffix=generators\n# preview_queue_extension=csp-brush-lab-preview-queue-r82\n# preview_queue_file_suffix=preview-queue\n");
    fprintf(f,"# preview_queue_initial=%u\n# preview_queue_final=%u\n# preview_queue_pending_lifetime=same_outer_dispatch_only\n",frozen.previewInitial?1:0,frozen.previewFinal?1:0);
    fprintf(f,"# comparison_target=%s\n# drag_initial=%u\n# drag_final=%u\n# drag_eligible=%llu\n# drag_equal=%llu\n# drag_forwarded=%llu\n# drag_suppressed=%llu\n",ComparisonTarget(),frozen.dragInitial?1:0,frozen.dragFinal?1:0,frozen.dragEligible,frozen.dragEqual,frozen.dragForwarded,frozen.dragSuppressed);
    fprintf(f,"# pid=%lu\n# creation_filetime=%llu\n# session_id=%llu\n",GetCurrentProcessId(),CreationTime(),epoch);
    fprintf(f,"# optimization_initial=%u\n# optimization_final=%u\n# comparison_requested=%u\n# comparison_cancelled=%u\n# phase0_qpc=%lld\n# phase1_qpc=%lld\n# phase2_qpc=%lld\n# invalidate_attempted=%llu\n# invalidate_forwarded=%llu\n# invalidate_suppressed=%llu\n# kind8_counts_requests_including_suppressed=1\n# optimization_counts_are_admitted_capture_entries=1\n",frozen.initial?1:0,frozen.final?1:0,frozen.comparison?1:0,frozen.cancelled?1:0,frozen.phases[0],frozen.phases[1],frozen.phases[2],frozen.attempted,frozen.forwarded,frozen.suppressed);
    fprintf(f,"# pacing_initial=%u\n# pacing_final=%u\n# invalidate_deferred=%llu\n# pacing_flush_calls=%llu\n# pacing_max_pending_age_ticks=%llu\n# pacing_pending_at_stop=%llu\n# pacing_discarded_dead_target=%llu\n# pacing_flush_failures=%llu\n# pacing_dead_target_unit=deferred_input_requests\n# pacing_pending_unit=deferred_input_requests\n# pacing_pending_snapshot=after_capture_writer_drain\n# pacing_target_ms=8\n# pacing_timer_minimum_ms=10\n# pacing_flush_api=InvalidateRgn_exact_OR_of_accepted_RECT_values\n# pacing_flush_failures_counts_API_attempts=1\n# mode_events_target=%s\n# forwarded_means_immediate_API_calls=1\n",frozen.pacingInitial?1:0,frozen.pacingFinal?1:0,frozen.deferred,frozen.flushCalls,frozen.maxAge,frozen.pending,frozen.dead,frozen.failures,ComparisonTarget());
    fprintf(f,"# pacing_faulted=%u\n# pacing_region_prepare_failures=%llu\n",frozen.faulted?1:0,frozen.prepareFailures);
    fprintf(f,"# pacing_flush_reason_unit=nonempty_pending_flush_attempts\n# pacing_success_identity_persists_between_frames=1\n# dispatch_mouse_flags_mask=MK_buttons_MK_CONTROL_MK_SHIFT\n# paced_hover_excludes_modifiers=Ctrl_Shift_Alt\n");for(unsigned n=0;n<PaceReasonCount;++n)fprintf(f,"# pacing_reason_%s=%llu\n",PaceReasonNames[n],frozen.reasons[n]);
    fprintf(f,"# mode_event_overflow=%u\n# mode_events_qpc_on_reason=",frozen.eventOverflow);for(unsigned n=0;n<frozen.eventCount;++n)fprintf(f,"%s%lld:%u:%u",n?";":"",frozen.events[n].qpc,frozen.events[n].on,frozen.events[n].reason);fprintf(f,"\n# mode_event_reason=1:automatic;2:user\n");
    fprintf(f,"# cpu_scope=process_all_threads\n# cpu_source=GetProcessTimes\n# cpu_unit=100ns\n# cpu_timing=qpc_bracket\n# cpu_present_endpoints=%u\n# cpu_valid_endpoints=%u\n",frozen.cpuPresent,frozen.cpuValid);
    fprintf(f,"# invalidation_origin_policy=exact_guarded_wrapper_parent_return\n# invalidation_origin_return_slot_offset=80\n# invalidation_origin_known_requires_exact_caller_and_stack_bounds=1\n# invalidation_origin_bins=dirty:0x1a10707;full:0x1a163ad;other:valid_host_text;unknown:unreadable_or_nontext\n# invalidation_origin_bins_unit=all_admitted_caller_0x1b4ec0d_requests\n");
    fprintf(f,"# group_slots=%u\n# group_probe_limit=%u\n# group_overflow_preserves_kind_totals=1\n# message_is_nearest_DispatchMessageW_ancestor=1\n# object_hwnd_is_nativeWindow_plus_d0=1\n# native_actual_hwnd_requires_observed_BeginPaint_pair=1\n",BrushLabSummary::Slots,BrushLabSummary::ProbeLimit);
    fprintf(f,"# qpc_frequency=%lld\n# start_qpc=%lld\n# deadline_qpc=%lld\n# stop_qpc=%lld\n# stop_requested_qpc=%lld\n# stop_reason=%s\n",captureFrequency,captureStart,captureDeadline,stopped,stopRequestedQpc.load(),reason);
    fprintf(f,"# inclusive_wall_not_CPU=1\n# entry_bucket_includes_post_stop_tail=1\n# detail_sampled=1\n# detail_policy=first_1024_entries_per_second\n# kinds=1:native_paint_callback;2:content_dispatch;3:image_presentation;4:DispatchMessageW;5:BeginPaint;6:EndPaint;7:GetPropW;8:InvalidateRect;9:UpdateWindow;10:SetCursor\n# window_source=0:unknown;1:API_argument;2:paired_BeginPaint;3:MSG_hwnd\n# message_identity_only_no_input_coordinates=1\n# paint_pair_overflow=%llu\n# paint_pair_mismatch=%llu\n# ungrouped=%llu\n# outside=%llu\n",paintPairOverflow.load(),paintPairMismatch.load(),totals.ungrouped.load(),totals.outside.load());
}
bool Save(int64_t stopped,const char* reason,uint64_t epoch) noexcept {
    wchar_t path[1280]{};FILE* files[10]{};const wchar_t* suffix[]={L"details",L"seconds",L"groups",L"optimization",L"pacing",L"cpu",L"receivers",L"generators",L"preview-queue",L"cost"};bool ok=true;
    for(unsigned n=0;n<10;++n){swprintf_s(path,L"%s\\paint-%lu-%llu-%lld-%s.csv",outputDirectory,GetCurrentProcessId(),epoch,captureStart,suffix[n]);
        if(_wfopen_s(&files[n],path,L"wb")||!files[n]){ok=false;break;}Header(files[n],stopped,reason,epoch,n==8?3:n==7?2:n==6?1:0);}
    if(ok){
        fprintf(files[0],"id,parent_id,actual_hwnd,object_hwnd,thread,kind,parent_kind,caller_rva,message,message_known,window_source,flags,arg0,arg1,result,result_known,begin_qpc,end_qpc,suppressed,deferred,origin_known,origin_rva,drag_eligible,drag_equal,drag_suppressed\n");
        for(unsigned n=0;n<std::min(nextRecord.load(),Capacity);++n){const auto& r=records[n];fprintf(files[0],"%llu,%llu,%llu,%llu,%u,%u,%u,%u,%u,%u,%u,%u,%llu,%llu,%llu,%u,%lld,%lld,%u,%u,%u,%u,%u,%u,%u\n",r.id,r.parent,r.window,r.objectWindow,r.thread,r.kind,r.parentKind,r.callerRva,r.message,r.messageKnown,r.windowSource,r.flags,r.arg0,r.arg1,r.result,r.resultKnown,r.begin,r.end,r.suppressed,r.deferred,r.originKnown,r.originRva,r.dragEligible,r.dragEqual,r.dragSuppressed);}
        fprintf(files[1],"second,kind,count,inclusive_ticks,max_ticks,detail_requests\n");
        for(unsigned s=0;s<BrushLabSummary::Seconds;++s)for(unsigned k=1;k<BrushLabSummary::Kinds;++k){auto& b=totals.all[s][k];fprintf(files[1],"%u,%u,%llu,%llu,%llu,%u\n",s,k,b.count.load(),b.ticks.load(),b.maxTicks.load(),totals.sampleRequests[s].load());}
        fprintf(files[2],"second,actual_hwnd,object_hwnd,thread,kind,parent_kind,caller_rva,message,message_known,window_source,flags,count,inclusive_ticks,max_ticks,suppressed,deferred\n");
        for(const auto& g:totals.groups)if(g.state.load()==2)for(unsigned s=0;s<BrushLabSummary::Seconds;++s){const auto& b=g.bins[s];if(b.count)fprintf(files[2],"%u,%llu,%llu,%u,%u,%u,%u,%u,%u,%u,%u,%llu,%llu,%llu,%u,%u\n",s,g.key.window,g.key.objectWindow,g.key.thread,g.key.kind,g.key.parentKind,g.key.callerRva,g.key.message,g.key.messageKnown,g.key.windowSource,g.key.flags,b.count,b.ticks,b.maxTicks,g.key.suppressed,g.key.deferred);}
    }
    if(ok){fprintf(files[3],"second,mode_bits,attempted,forwarded,suppressed,deferred,origin_dirty,origin_full,origin_other,origin_unknown,drag_eligible,drag_equal,drag_forwarded,drag_suppressed,drag_mode_bits\n");for(unsigned n=0;n<45;++n){auto& b=optimizationBins[n];fprintf(files[3],"%u,%u,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%u\n",n,b.modes.load(),b.attempted.load(),b.forwarded.load(),b.suppressed.load(),b.deferred.load(),b.origins[0].load(),b.origins[1].load(),b.origins[2].load(),b.origins[3].load(),b.dragEligible.load(),b.dragEqual.load(),b.dragForwarded.load(),b.dragSuppressed.load(),b.dragModes.load());}}
    if(ok){fprintf(files[4],"second,mode_bits,attempted,immediate,exact_duplicate,deferred,flush_calls,max_age_ticks,pending_peak");for(const auto* name:PaceReasonNames)fprintf(files[4],",reason_%s",name);fprintf(files[4],"\n");
        for(unsigned n=0;n<45;++n){auto& b=optimizationBins[n];fprintf(files[4],"%u,%u,%llu,%llu,%llu,%llu,%llu,%llu,%llu",n,b.paceModes.load(),b.attempted.load(),b.forwarded.load(),b.suppressed.load(),b.deferred.load(),b.flushCalls.load(),b.maxAge.load(),b.pendingPeak.load());for(auto& reason:b.reasons)fprintf(files[4],",%llu",reason.load());fprintf(files[4],"\n");}}
    if(ok)ok=cpu.WriteCsv(files[5]);
    if(ok)ok=contentReceivers.WriteCsv(files[6]);
    if(ok)ok=generators.WriteCsv(files[7]);
    if(ok)ok=previewQueue.WriteCsv(files[8]);
    if(ok)ok=Cost::Write(files[9]);
    for(auto* f:files)if(f){if(ferror(f))ok=false;if(fclose(f))ok=false;}return ok;
}
void CaptureState(const char* event,uint64_t epoch,int64_t stopped,bool drained,bool saved) noexcept {
    // Independent, atomic publication for the external bounded CPU watcher.
    // A late watcher must calculate overlap from actual QPC values.
    const auto created=CreationTime();
    wchar_t path[1280]{},temporary[1280]{};
    swprintf_s(path,L"%s\\capture-state-%lu.json",outputDirectory,GetCurrentProcessId());
    swprintf_s(temporary,L"%s.tmp",path);FILE* f=nullptr;
    if(_wfopen_s(&f,temporary,L"wb")||!f)return;
    fprintf(f,"{\"plugin_version\":\"0.149.0\",\"plugin_candidate\":\"R219\",\"plugin_dll_sha256\":\"%s\",\"plugin_build_id\":\"%s\",",pluginDllSha[0]?pluginDllSha:"private_unavailable",BRUSHLAB_STRING(BRUSHLAB_BUILD_ID));
    Drawing::Write(f);OwnedBridge::Write(f);GpuPreparation::Write(f);BrushLabRegionTail::Write(f);
    fprintf(f,"\"schema\":\"csp-brush-lab-r75\",\"observer_extension\":\"csp-brush-lab-receivers-r78\",\"capture_csv_files\":10,\"receiver_file_suffix\":\"receivers\",\"generator_extension\":\"csp-brush-lab-generators-r79\",\"generator_file_suffix\":\"generators\",\"preview_queue_extension\":\"csp-brush-lab-preview-queue-r82\",\"preview_queue_file_suffix\":\"preview-queue\",\"event\":\"%s\",\"pid\":%lu,\"creation_filetime\":%llu,\"session_id\":%llu,\"arm_qpc\":%lld,\"deadline_qpc\":%lld,\"stop_qpc\":%lld,\"stop_requested_qpc\":%lld,\"qpc_frequency\":%lld,\"requested_seconds\":45,\"writers_drained\":%s,\"csv_saved\":%s,\"host_sha256\":\"%s\",\"core_sha256\":\"%s\",\"optimization_initial\":%s,\"optimization_final\":%s,\"comparison_requested\":%s,\"comparison_cancelled\":%s,\"phase0_qpc\":%lld,\"phase1_qpc\":%lld,\"phase2_qpc\":%lld,\"invalidate_attempted\":%llu,\"invalidate_forwarded\":%llu,\"invalidate_suppressed\":%llu,\"mode_event_overflow\":%u,\"mode_events\":[",
        event,GetCurrentProcessId(),created,epoch,captureStart,captureDeadline,stopped,stopRequestedQpc.load(),captureFrequency,drained?"true":"false",saved?"true":"false",BrushLabProfileV2::Active().hostSha256.c_str(),BrushLabProfile::CoreSha256,frozen.initial?"true":"false",frozen.final?"true":"false",frozen.comparison?"true":"false",frozen.cancelled?"true":"false",frozen.phases[0],frozen.phases[1],frozen.phases[2],frozen.attempted,frozen.forwarded,frozen.suppressed,frozen.eventOverflow);
    for(unsigned n=0;n<frozen.eventCount;++n)fprintf(f,"%s{\"qpc\":%lld,\"on\":%u,\"reason\":%u}",n?",":"",frozen.events[n].qpc,frozen.events[n].on,frozen.events[n].reason);fprintf(f,"],\"pacing_initial\":%s,\"pacing_final\":%s,\"invalidate_deferred\":%llu,\"pacing_flush_calls\":%llu,\"pacing_max_pending_age_ticks\":%llu,\"pacing_pending_at_stop\":%llu,\"pacing_discarded_dead_target\":%llu,\"pacing_flush_failures\":%llu,\"pacing_faulted\":%s,\"pacing_region_prepare_failures\":%llu,\"cpu_present_endpoints\":%u,\"cpu_valid_endpoints\":%u,\"comparison_target\":\"%s\",\"drag_initial\":%s,\"drag_final\":%s,\"drag_eligible\":%llu,\"drag_equal\":%llu,\"drag_forwarded\":%llu,\"drag_suppressed\":%llu,\"preview_queue_initial\":%s,\"preview_queue_final\":%s}\n",frozen.pacingInitial?"true":"false",frozen.pacingFinal?"true":"false",frozen.deferred,frozen.flushCalls,frozen.maxAge,frozen.pending,frozen.dead,frozen.failures,frozen.faulted?"true":"false",frozen.prepareFailures,frozen.cpuPresent,frozen.cpuValid,ComparisonTarget(),frozen.dragInitial?"true":"false",frozen.dragFinal?"true":"false",frozen.dragEligible,frozen.dragEqual,frozen.dragForwarded,frozen.dragSuppressed,frozen.previewInitial?"true":"false",frozen.previewFinal?"true":"false");
    const bool written=ferror(f)==0;const bool closed=fclose(f)==0;
    bool published=false;
    if(written&&closed)for(unsigned retry=0;retry<3;++retry){
        if(MoveFileExW(temporary,path,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)){published=true;break;}
        if(retry<2)Sleep(10);
    }
    if(!published)Log(L"capture_state_publish_failed CSV_validity_is_independent");
}
DWORD WINAPI CaptureWorker(void*) noexcept {
    uint64_t epoch=0;
    {Exclusive lock(control);if((!enabled.load()&&!optimizationEpoch.load()&&!pacingEpoch.load()&&!dragEpoch.load()&&!previewEpoch.load()&&!Drawing::mode.load())||stopRequested){running=false;Message(L"测试已取消。可再次开始。");return 0;}
        LARGE_INTEGER frequency{};if(!QueryPerformanceFrequency(&frequency)||frequency.QuadPart<=0){running=false;Message(L"无法读取计时器。");return 0;}
        Cost::Reset();cpu.Reset();captureFrequency=frequency.QuadPart;totals.Reset(0,captureFrequency);contentReceivers.Reset(0,captureFrequency);generators.Reset(0,captureFrequency);previewQueue.Reset(0,captureFrequency);nextRecord=0;stopRequestedQpc=0;paintPairOverflow=0;paintPairMismatch=0;
        for(auto& b:optimizationBins)b.Reset();modeEventCount=modeEventOverflow=0;phaseQpc[0]=phaseQpc[1]=phaseQpc[2]=0;comparisonPhase=0;comparisonCancelled=false;
        if(compareRequested&&captureControlRevision==controlRevision){ComparisonMode(false);phaseQpc[0]=Qpc();}else if(compareRequested)comparisonCancelled=true;
        frozen={};frozen.faulted=pacingFault.load();frozen.initial=captureInitialOptimization;frozen.final=optimizationEpoch.load()!=0;frozen.pacingInitial=captureInitialPacing;frozen.pacingFinal=pacingEpoch.load()!=0;frozen.pending=pendingInvalidations.load();frozen.comparison=compareRequested;frozen.cancelled=comparisonCancelled;frozen.phases[0]=phaseQpc[0];
        frozen.dragInitial=captureInitialDrag;frozen.dragFinal=dragEpoch.load()!=0;frozen.dragComparison=compareDrag;frozen.previewInitial=captureInitialPreview;frozen.previewFinal=previewEpoch.load()!=0;frozen.previewComparison=comparePreview;
        cpu.Sample(BrushLabCpu::Point::Start);captureStart=Qpc();totals.start=captureStart;contentReceivers.start=captureStart;generators.start=captureStart;previewQueue.start=captureStart;captureDeadline=captureStart+captureFrequency*BrushLabSummary::Seconds;epoch=++epochCounter;
        activeEpoch.store(epoch,std::memory_order_seq_cst);Message(compareRequested?(comparePreview?L"对比阶段：预览队列合并关闭（0–20秒），持续同样活动。":compareDrag?L"对比阶段：组合拖动精确去重关闭（0–20秒），持续同样活动。":L"对比阶段：展示节拍关闭（0–20秒），持续同样移动。"):L"正在记录45秒；保持正常操作即可。");}
    CaptureState("capture_started",epoch,0,false,false);
    Log(L"capture_started native_paint_ancestry 45_seconds");
    const char* reason="deadline";
    for(;;){const auto now=Qpc();if(now>=captureDeadline)break;
        {Exclusive lock(control);
            CancelChangedComparison();
            if(compareRequested&&!comparisonCancelled){const auto elapsed=now-captureStart;
                if(comparisonPhase==0&&elapsed>=captureFrequency*20){cpu.Sample(BrushLabCpu::Point::BeforeOn);ComparisonMode(true);phaseQpc[1]=Qpc();cpu.Sample(BrushLabCpu::Point::AfterOn);comparisonPhase=1;Message(comparePreview?L"对比阶段：预览队列合并开启（20–40秒），继续同样活动。":compareDrag?L"对比阶段：组合拖动精确去重开启（20–40秒），继续同样活动。":L"对比阶段：展示节拍开启（20–40秒），继续同样移动。");}
                if(comparisonPhase==1&&elapsed>=captureFrequency*40){cpu.Sample(BrushLabCpu::Point::BeforeRestore);ComparisonMode(ComparisonInitial());phaseQpc[2]=Qpc();cpu.Sample(BrushLabCpu::Point::AfterRestore);comparisonPhase=2;Message(comparePreview?L"对比阶段：已恢复测试前预览队列状态（最后5秒）。":compareDrag?L"对比阶段：已恢复测试前组合拖动去重状态（最后5秒）。":L"对比阶段：已恢复测试前节拍状态（最后5秒）。");}}
            const auto second=totals.Second(now);if(second<45){optimizationBins[second].modes.fetch_or(optimizationEpoch.load()?2:1,std::memory_order_relaxed);optimizationBins[second].paceModes.fetch_or(pacingEpoch.load()?2:1,std::memory_order_relaxed);optimizationBins[second].dragModes.fetch_or(dragEpoch.load()?2:1,std::memory_order_relaxed);}}

        const auto left=static_cast<DWORD>(std::min<int64_t>(250,(captureDeadline-now)*1000/captureFrequency+1));
        if(WaitForSingleObject(stopEvent,left)==WAIT_OBJECT_0){reason="manual_stop";break;}}
    activeEpoch.store(0,std::memory_order_seq_cst);const auto stopped=Qpc();cpu.Sample(BrushLabCpu::Point::End);
    {Exclusive lock(control);Message(L"采样已停止，正在等待原调用返回并保存记录。");}
    const auto drainDeadline=GetTickCount64()+60000;
    while(writers.load(std::memory_order_seq_cst)&&GetTickCount64()<drainDeadline)Sleep(1);
    if(writers.load(std::memory_order_seq_cst)){
        // Never reuse buffers while a native call still owns them. This worker
        // ends at a bounded deadline; further captures remain disabled for this
        // process instead of freeing live storage or inventing complete output.
        Exclusive lock(control);enabled=false;OptimizationMode(false);PaceMode(false);DragMode(false);PreviewMode(false);++controlRevision;installed=false;running=false;FreezeCapture();
        Message(L"原调用未在 60 秒内返回；保留缓冲，本进程停止后续测试。");CaptureState("capture_failed_drain",epoch,stopped,false,false);Log(L"capture_failed writers_drain_timeout no_complete_CSV");return 0;
    }
    {Exclusive lock(control);
        CancelChangedComparison();
        if(compareRequested&&!comparisonCancelled&&comparisonPhase<2){ComparisonMode(ComparisonInitial());phaseQpc[2]=Qpc();comparisonPhase=2;}
        FreezeCapture();}
    const bool saved=Save(stopped,reason,epoch);
    CaptureState(saved?"capture_saved":"capture_failed_save",epoch,stopped,true,saved);
    {Exclusive lock(control);running=false;if(saved){++completed;
        const auto processCpu=BrushLabCpu::ComputeInterval(cpu.Get(BrushLabCpu::Point::Start),cpu.Get(BrushLabCpu::Point::End),captureFrequency);
        Message(processCpu.valid?L"原生记录和进程CPU记录已保存。原生调用耗时仍为包含嵌套的墙钟时间。":L"原生记录已保存；CPU端点无效，不能据此判断CPU改善。");}
        else Message(L"记录保存失败；请检查独立日志目录。");}
    Log(saved?L"capture_saved writers_drained ten_CSV_files":L"capture_failed save_error");return 0;
}
} // namespace

bool InstallOnce() noexcept {
    // This control lock also covers StartGpuPreparation. Never install/enable
    // another experimental hook while its detached original Try is in flight.
    // Native input and the original Worker's CAS/fallback remain untouched.
    if(GpuPreparation::Read().phase==BrushLabGpuPreparation::Phase::Running){
        Message(L"GPU 容量准备中；结束后可开启实验。停止和关闭仍可用。");return false;
    }
    if(installed)return true;
    if(attempted){Message(L"本进程的启用检查已失败；保持关闭，请查看独立日志。");return false;}
    attempted=true;
    HMODULE self=nullptr;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,reinterpret_cast<LPCWSTR>(&Enable),&self)){
        Message(L"无法固定独立插件生命周期；未安装钩子。");return false;}
    if(!EnsureDirectory()){Message(L"无法创建独立日志目录；未安装钩子。");return false;}
    if(!HostIdentity()){Message(L"宿主、R67 共存身份或完整原生字节不匹配；未安装钩子。");Log(L"enable_rejected exact_host_core_or_guard_mismatch");return false;}
    stopEvent=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    if(!stopEvent||!PrepareIat()||!InstallHooks()||!iatTransaction.Publish()){
        // Any published native/IAT callback remains pinned with a valid original.
        // Epoch is still zero. No failed transaction may start collection.
        Message(L"独立观察事务失败；本进程保持原调用透传。");
        wchar_t diagnostic[512]{};swprintf_s(diagnostic,L"enable_rejected native_or_CSP_IAT_transaction_failed iat_error=%hs failed_slot=%u failed_rva=0x%x packed=%u hook_stage=%hs hook_idx=%u mh_status=%d protection_restored=%u rollback_complete=%u",iatTransaction.error,iatTransaction.failedIndex,iatTransaction.failedSlotRva,BrushLabProfileV2::Active().isPackedHost?1u:0u,lastHookFailStage,lastHookFailIdx,lastHookFailStatus,iatTransaction.protectionRestored?1:0,iatTransaction.rollbackComplete?1:0);Log(diagnostic);return false;}
    installed=true;Log(L"enabled exact_host_R67 base_guards_8562 generator_guards_4495 queue_guards_7933 cost_guards_14424 eighteen_private_hooks twenty_seven_CSP_IAT_slots");
    {
        uint32_t conflictMask=0u;
        if(GetModuleHandleW(L"CSPButterCore.dll")!=nullptr)conflictMask|=1u;
        if(GetModuleHandleW(L"CSPButter.dll")!=nullptr)conflictMask|=2u;
        if(conflictMask!=0u){
            wchar_t cbuf[160]{};
            swprintf_s(cbuf,L"third_party_conflict_detected mask=0x%x (read_only_warning_no_mutation)",conflictMask);
            Log(cbuf);
        }
    }
    return true;
}
bool Enable() noexcept {Exclusive lock(control);if(!InstallOnce())return false;enabled=true;++controlRevision;Message(L"观察已启用；点击开始 45 秒测试。");return true;}
bool StartGpuPreparation(void* panelWindow) noexcept {
    const DWORD error=GetLastError();
    struct Restore {DWORD value;~Restore(){SetLastError(value);}} restore{error};
    const HWND panel=static_cast<HWND>(panelWindow);
    // This owner-thread admission does not claim exclusion of native Region work.
    // The original Worker CAS and native fallback handle actual contention.
    if(!BrushLabAutoDrawControl::CanPrepareGpu(panel))return false;
    BrushLabPanelLifetime::Token binding{};
    if(!BrushLabPanelLifetime::Current(panel,binding)||binding.owner!=GetCurrentThreadId()||
       binding.process!=GetCurrentProcessId()||!binding.panelEpoch||!BrushLabPanelLifetime::RootLive(binding))return false;
    Exclusive lock(control);
    if(GpuPreparation::service&&GpuPreparation::Read().phase!=BrushLabGpuPreparation::Phase::Idle)return false;
    HMODULE self=nullptr,pinnedMain=nullptr;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
            reinterpret_cast<LPCWSTR>(&StartGpuPreparation),&self)||!EnsureDirectory()||
       (!installed&&!HostIdentity())||!mainBase||
       !BrushLabCoreResolve::MatchesResolvedCore(mainBase)||
       !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
            reinterpret_cast<LPCWSTR>(coreBridgeActive?mainBase:(mainBase+BrushLabOwnedProfile::WorkerTry)),&pinnedMain)||
       reinterpret_cast<uintptr_t>(pinnedMain)!=mainBase||
       (!coreBridgeActive&&!BrushLabGpuPreparationProfile::Verify(mainBase))){
        Message(L"GPU 准备入口身份检查未通过；没有提交请求。");return false;
    }
    BrushLabBridge::WorkerFunction call=nullptr;
    BrushLabBridge::ScalarFunction scalar=nullptr;
    void* worker=nullptr;
    if(coreBridgeActive){
        if(OwnedBridge::installed.load(std::memory_order_acquire)&&!OwnedBridge::Owned()){
            Message(L"GPU 准备未通过已有接入所有权检查。");return false;
        }
        OwnedBridge::bridgeDefaultWorkerTry=coreBridge.defaultWorkerTry;
        OwnedBridge::bridgeScalarFn=coreBridge.scalarComputePixel;
        call=&OwnedBridge::CallBridgeWorkerTry;
        scalar=&OwnedBridge::CallBridgeScalar;
        worker=coreBridge.getPublishedWorker?coreBridge.getPublishedWorker():nullptr;
    }else{
        if(OwnedBridge::installed.load(std::memory_order_acquire)){
            if(!OwnedBridge::Owned()||!OwnedBridge::workerOriginal){Message(L"GPU 准备未通过已有接入所有权检查。");return false;}
            call=OwnedBridge::workerOriginal;
        }else{
            if(!BrushLabOwnedProfile::Verify(mainBase)){Message(L"GPU 准备入口字节不匹配。");return false;}
            call=reinterpret_cast<BrushLabBridge::WorkerFunction>(mainBase+BrushLabOwnedProfile::WorkerTry);
        }
        scalar=reinterpret_cast<BrushLabBridge::ScalarFunction>(mainBase+BrushLabOwnedProfile::Scalar);
        if(!BrushLabGpuPreparationProfile::ReadPublishedWorker(mainBase,worker))worker=nullptr;
    }
    BrushLabPanelLifetime::Token current{};
    if(!worker||
       !BrushLabPanelLifetime::Current(panel,current)||!BrushLabPanelLifetime::Same(binding,current)||
       !BrushLabPanelLifetime::RootLive(current)){
        Message(L"GPU 服务尚未发布或面板已变化；没有提交请求。");return false;
    }
    static_assert(sizeof(BrushLabBridge::Job)==120&&sizeof(BrushLabBridge::Pixel)==8&&
        sizeof(BrushGpuCompute::Row)==144&&sizeof(std::vector<BrushLabBridge::Pixel>)==24,"R67 owned ABI required");
    static_assert(_ITERATOR_DEBUG_LEVEL==0,"R67 release vector ABI required");
    try{
        auto job=BrushGpuCapacityPreparation::Build<BrushLabBridge::Job>();
        if(!GpuPreparation::service)GpuPreparation::service=new GpuPreparation::Service;
        GpuPreparation::binding=current;GpuPreparation::nativeWorker=worker;GpuPreparation::saved=false;
        const auto started=GpuPreparation::service->Start(call,worker,std::move(job),scalar,current.panelEpoch);
        if(started!=BrushLabGpuPreparation::StartResult::Started){Message(L"GPU 准备未启动；没有重复提交。");return false;}
        Message(L"正在异步准备 GPU 容量；不会自动绘画。");return true;
    }catch(...){Message(L"GPU 准备内存分配失败；保持原计算路径。");return false;}
}
void CancelGpuPreparation(void* panelWindow) noexcept {
    const DWORD error=GetLastError();
    {Exclusive lock(control);
        if(GpuPreparation::service&&GpuPreparation::binding.panel==static_cast<HWND>(panelWindow)&&
           GpuPreparation::binding.owner==GetCurrentThreadId())
            GpuPreparation::service->Cancel(GpuPreparation::binding.panelEpoch);
    }
    SetLastError(error);
}
bool CanInspectDocuments(void* panelWindow) noexcept {
#ifdef BRUSHLAB_DOCUMENT_REGISTRY_EXPERIMENT
    const auto saved=GetLastError();
    const auto panel=static_cast<HWND>(panelWindow),root=BrushLabInput::RootOwner(panel);
    DWORD panelPid=0,rootPid=0;const auto owner=GetCurrentThreadId();
    bool okay=panel&&root&&root!=panel&&
        GetWindowThreadProcessId(panel,&panelPid)==owner&&panelPid==GetCurrentProcessId()&&
        GetWindowThreadProcessId(root,&rootPid)==owner&&rootPid==GetCurrentProcessId()&&!GetCapture();
    if(okay){
        // Pure queries only: Status() performs PollControl, so do not use it to
        // establish admission. A failed or saved source is not a fresh source.
        Exclusive lock(control);
        const auto input=BrushLabInputTrace::Status();
        const auto bridge=BrushLabMouseBridge::GetStatus();
        const auto native=BrushLabNativeStroke::Status();
        const auto tip=BrushLabTip::GetStatus();
        const auto owned=OwnedBridge::state.load();
        okay=!attempted&&!installed&&!input.session&&input.phase==BrushLabInputTrace::Phase::Idle&&!input.error&&
            !input.canvasArchiveActive&&!input.canvasArchiveOpenStroke&&
            !bridge.enabled&&!bridge.bound&&!bridge.pendingStop&&!bridge.savePending&&!bridge.saveFailed&&
            !native.enabled&&!native.observersInFlight&&!native.inputsInFlight&&
            !tip.enabled&&!running&&!activeEpoch.load()&&!writers.load()&&
            !enabled.load()&&!optimizationEpoch.load()&&!pacingEpoch.load()&&!pendingInvalidations.load()&&
            !dragEpoch.load()&&!previewEpoch.load()&&!Cost::mode.load()&&!Drawing::mode.load()&&
            !BrushLabStageCost::Active()&&(!owned||!owned->active.load());
    }
    if(okay)for(const int key:{VK_LBUTTON,VK_RBUTTON,VK_MBUTTON,VK_XBUTTON1,VK_XBUTTON2,
            VK_SHIFT,VK_CONTROL,VK_MENU,VK_LWIN,VK_RWIN,VK_ESCAPE})
        if(GetAsyncKeyState(key)&0x8000){okay=false;break;}
    SetLastError(saved);return okay;
#else
    (void)panelWindow;return false;
#endif
}
bool InspectDocuments(void* panelWindow) noexcept {
#ifdef BRUSHLAB_DOCUMENT_REGISTRY_EXPERIMENT
    const auto saved=GetLastError();
    auto reject=[&](const wchar_t* text){Exclusive lock(control);Message(text);SetLastError(saved);return false;};
    if(!CanInspectDocuments(panelWindow))
        return reject(L"文档诊断未开始：请在本次启动开启其他实验之前、按键松开时读取。");
    // This performs identity reads only. InstallOnce/HostIdentity also cover
    // unrelated brush hooks and must not be used to initialize this probe.
    std::wstring host,corePath,ownPath;
    constexpr DWORD MaxPathChars=32768;
    try{host.assign(MaxPathChars,L'\0');corePath.assign(MaxPathChars,L'\0');ownPath.assign(MaxPathChars,L'\0');}
    catch(...){return reject(L"文档诊断未开始：内存不足。");}
    char actualHost[65]{},actualCore[65]{},actualDll[65]{};HMODULE own=nullptr;
    const wchar_t* coreFileName=nullptr;
    const auto module=GetModuleHandleW(nullptr),core=BrushLabCoreResolve::ResolveCoreModule(&coreFileName);
    const auto hostLen=module?GetModuleFileNameW(module,host.data(),MaxPathChars):0;
    const auto coreLen=core?GetModuleFileNameW(core,corePath.data(),MaxPathChars):0;
    const bool gotOwn=GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(&InspectDocuments),&own)!=FALSE;
    const auto ownLen=gotOwn?GetModuleFileNameW(own,ownPath.data(),MaxPathChars):0;
    if(!hostLen||hostLen>=MaxPathChars||!ownLen||ownLen>=MaxPathChars)
        return reject(L"文档诊断未开始：实际宿主、共存主插件或独立 DLL 身份核对失败。");
    host.resize(hostLen);ownPath.resize(ownLen);
    if(!BrushLabProfileV2::EnsureInitialized(reinterpret_cast<uintptr_t>(module))||
       !HashFile(host.c_str(),actualHost)||
       BrushLabProfileV2::Active().hostSha256!=actualHost||
       !HashFile(ownPath.c_str(),actualDll))
        return reject(L"文档诊断未开始：实际宿主、共存主插件或独立 DLL 身份核对失败。");
    bool coreOk=true;
    if(core){
        if(!coreLen||coreLen>=MaxPathChars)coreOk=false;
        else{
            corePath.resize(coreLen);
            const auto slash=host.rfind(L'\\');
            std::wstring expectedCore;
            try{if(slash!=std::wstring::npos&&coreFileName)expectedCore=host.substr(0,slash+1)+coreFileName;}
            catch(...){return reject(L"文档诊断未开始：内存不足。");}
            CspModBrushBridgeV1 probeBridge{};
            const bool coreHasBridge=QueryVerifiedCoreBridge(core,probeBridge);
            if(expectedCore.empty()||_wcsicmp(expectedCore.c_str(),corePath.c_str())!=0||
               (!coreHasBridge&&(!HashFile(corePath.c_str(),actualCore)||std::strcmp(actualCore,BrushLabProfile::CoreSha256))))
                coreOk=false;
        }
    }
    if(!coreOk)return reject(L"文档诊断未开始：实际宿主、共存主插件或独立 DLL 身份核对失败。");
    wchar_t directoryCopy[1024]{};bool dirOk=false;
    {
        Exclusive lock(control);
        dirOk=EnsureDirectory();
        if(dirOk)wcscpy_s(directoryCopy,outputDirectory);
    }
    if(!dirOk)return reject(L"文档诊断未开始：共存路径或记录目录不可用。");
    BrushLabNativeDocuments::HostImage image{};
    image.base=reinterpret_cast<uintptr_t>(module);
    if(!DocumentImageSize(module,image.mappedSize))return reject(L"文档诊断未开始：无法读取实际宿主映像范围。");
    auto nibble=[](char c)->uint8_t{return static_cast<uint8_t>(c<='9'?c-'0':c-'a'+10);};
    for(size_t n=0;n<image.actualFileSha256.size();++n)
        image.actualFileSha256[n]=static_cast<uint8_t>((nibble(actualHost[n*2])<<4)|nibble(actualHost[n*2+1]));
    // Hashing may take time. Recheck actual owner/window/key and idle state;
    // release the control lock before any native acquire/release callbacks.
    if(!CanInspectDocuments(panelWindow))return reject(L"文档诊断未开始：身份核对期间状态发生变化。");
    const auto root=BrushLabInput::RootOwner(static_cast<HWND>(panelWindow));
    const bool okay=BrushLabDocumentProbe::Run(image,root,directoryCopy,actualDll);
    wchar_t status[384]{};BrushLabDocumentProbe::StatusText(status,_countof(status));
    {Exclusive lock(control);Message(status);}
    SetLastError(saved);return okay;
#else
    (void)panelWindow;return false;
#endif
}
bool CanPrepareDocumentRoute(void* panelWindow) noexcept {
#ifdef BRUSHLAB_DOCUMENT_ROUTE_EXPERIMENT
    const auto saved=GetLastError();const auto panel=static_cast<HWND>(panelWindow),root=BrushLabInput::RootOwner(panel);
    DWORD panelProcess=0,rootProcess=0;const auto thread=GetCurrentThreadId();
    bool okay=panel&&root&&root!=panel&&GetWindowThreadProcessId(panel,&panelProcess)==thread&&
        panelProcess==GetCurrentProcessId()&&GetWindowThreadProcessId(root,&rootProcess)==thread&&
        rootProcess==GetCurrentProcessId()&&!GetCapture()&&BrushLabDocumentWindow::CanEnableBrush(root)&&
        BrushLabTabWindow::CanStartDocumentRoute(root);
    BrushLabPanelLifetime::Token lifetime{};
    if(okay)okay=BrushLabPanelLifetime::Current(panel,lifetime)&&lifetime.root==root&&
        lifetime.owner==thread&&BrushLabPanelLifetime::RootLive(lifetime);
    if(okay){
        const auto trace=BrushLabInputTrace::Status();const auto bridge=BrushLabMouseBridge::GetStatus();
        BrushLabInputTrace::SavedPanelAdmission admission{};
        const auto native=BrushLabNativeStroke::Status();BrushLabMouseBridge::ExecutionState execution{};
        okay=(trace.phase==BrushLabInputTrace::Phase::Idle||trace.phase==BrushLabInputTrace::Phase::Saved)&&
            !trace.canvasArchiveActive&&!trace.canvasArchiveOpenStroke&&!trace.error&&
            (!trace.session||BrushLabInputTrace::ReadSavedPanelAdmission(trace.session,panel,admission))&&
            !bridge.enabled&&!bridge.bound&&!bridge.pendingStop&&!bridge.savePending&&!bridge.saveFailed&&
            BrushLabMouseBridge::ReadExecutionState(execution)&&!execution.consumeDepth&&!execution.callbackDepth&&!execution.nativeUpDepth&&
            !native.observersInFlight&&!native.inputsInFlight;
    }
    if(okay)for(const int key:{VK_LBUTTON,VK_RBUTTON,VK_MBUTTON,VK_XBUTTON1,VK_XBUTTON2,VK_SHIFT,VK_CONTROL,VK_MENU,VK_LWIN,VK_RWIN,VK_ESCAPE})
        if(GetAsyncKeyState(key)&0x8000){okay=false;break;}
    SetLastError(saved);return okay;
#else
    (void)panelWindow;return false;
#endif
}
bool SetDocumentRoute(bool on,void* panelWindow) noexcept {
    if(!on){BrushLabDocumentWindow::Cancel();return true;}
#ifdef BRUSHLAB_DOCUMENT_ROUTE_EXPERIMENT
    const auto saved=GetLastError();
    auto reject=[&](const wchar_t* text){Exclusive lock(control);Message(text);SetLastError(saved);return false;};
    if(!CanPrepareDocumentRoute(panelWindow))return reject(L"请先关闭持续鼠标路径，等待保存并松键，再启用文档切换保护。");
    {Exclusive lock(control);if(!InstallOnce()){SetLastError(saved);return false;}}
    // InstallOnce validates/pins the actual host callbacks. Capture outside the
    // Runtime control lock so native reference callbacks cannot deadlock it.
    std::wstring path;constexpr DWORD MaxPathChars=32768;
    try{path.assign(MaxPathChars,L'\0');}catch(...){return reject(L"文档切换保护未启用：内存不足。");}
    char digest[65]{};const auto host=GetModuleHandleW(nullptr);
    BrushLabNativeDocuments::HostImage image{};image.base=reinterpret_cast<uintptr_t>(host);
    const auto pathLen=host?GetModuleFileNameW(host,path.data(),MaxPathChars):0;
    if(!pathLen||pathLen>=MaxPathChars)return reject(L"文档切换保护未启用：实际宿主身份不匹配。");
    path.resize(pathLen);
    if(!BrushLabProfileV2::EnsureInitialized(image.base)||
       !HashFile(path.c_str(),digest)||BrushLabProfileV2::Active().hostSha256!=digest||
       !DocumentImageSize(host,image.mappedSize))return reject(L"文档切换保护未启用：实际宿主身份不匹配。");
    auto nibble=[](char c)->uint8_t{return static_cast<uint8_t>(c<='9'?c-'0':c-'a'+10);};
    for(size_t n=0;n<image.actualFileSha256.size();++n)image.actualFileSha256[n]=static_cast<uint8_t>((nibble(digest[n*2])<<4)|nibble(digest[n*2+1]));
    if(!CanPrepareDocumentRoute(panelWindow)||!BrushLabDocumentWindow::Prepare(image,static_cast<HWND>(panelWindow)))
        return reject(L"文档切换保护未启用：登记或旧点击责任尚未满足条件。");
    {Exclusive lock(control);Message(L"当前文档已登记；开启持续鼠标路径后，可测试一次松笔后的标签切换。");}
    SetLastError(saved);return true;
#else
    (void)panelWindow;return false;
#endif
}
bool SetOptimization(bool on)noexcept{Exclusive lock(control);++controlRevision;if(on&&!InstallOnce())return false;OptimizationMode(on,2);Message(on?L"精确重复展示请求优化已启用；输入与原生状态仍完整执行。":L"展示请求优化已关闭。");return true;}
bool SetPacing(bool on)noexcept{
    {Exclusive lock(control);++controlRevision;if(on&&pacingFault.load()){Message(L"展示节拍因提交区域失败已停用；保留待提交数据，不能重新启用。请重启CSP后再试。");return false;}if(on&&(!InstallOnce()||!EnsurePacingHost()))return false;++pacingUserRevision;PaceMode(on,2);Message(on?L"展示节拍已启用：目标8ms，定时器至少10ms；全部输入仍执行。":L"展示节拍关闭；正在由原UI线程提交待显示区域。");}
    if(PaceOwner())PaceFlush(true,PaceReason::Mode);return true;
}
bool SetDragOptimization(bool on)noexcept{Exclusive lock(control);++controlRevision;if(on&&!InstallOnce())return false;++dragUserRevision;DragMode(on,2);Message(on?L"组合拖动精确去重已启用；只省略同一消息内完全相同的展示请求，保留全部输入。":L"组合拖动精确去重已关闭。");return true;}
void SyncPassiveTelemetryState() noexcept;
bool SetPreviewQueueOptimization(bool on)noexcept{
    {Exclusive lock(control);++controlRevision;if(on&&(!InstallOnce()||!EnsurePacingHost()))return false;const auto thread=GetCurrentThreadId();if(on&&previewOwner.load()&&previewOwner.load()!=thread)return false;if(on)previewOwner=thread;++previewUserRevision;PreviewMode(on,2);SyncPassiveTelemetryState();Message(on?L"预览队列合并已启用：50ms 实时节拍合并调尺寸期间的重复预览，松手立即刷新最终状态。":L"预览队列合并已关闭；已提交待刷新预览。");}
    if(!on&&PreviewPaceOwner())PreviewPaceFlush(BrushLabPreviewPace::Reason::Mode);
    return true;
}
bool SetCostObservation(bool on)noexcept{Exclusive lock(control);if(running)return false;if(on&&!InstallOnce())return false;Cost::mode=on;++controlRevision;Message(on?L"预览成本观测已开启；仅记录，不改变预览生成。":L"预览成本观测已关闭。");return true;}
bool SetDrawingOptimization(bool on)noexcept{
    Exclusive lock(control);HMODULE pinnedMain=nullptr;
    if(on&&(!InstallOnce()||!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,reinterpret_cast<LPCWSTR>(coreBridgeActive?mainBase:(mainBase+BrushLabDrawingProfile::Try)),&pinnedMain)||reinterpret_cast<uintptr_t>(pinnedMain)!=mainBase||!(coreBridgeActive?Drawing::InstallWithBridge(mainBase,coreBridge):Drawing::Install(mainBase)))){Drawing::mode=false;Message(L"绘制查表内核身份或入口检查未通过；保持关闭。");Log(L"drawing_enable_rejected internal_kernel_guard_or_hook_failed");return false;}
    Drawing::mode.store(on,std::memory_order_release);Drawing::Flush();++controlRevision;
    wchar_t note[720]{};swprintf_s(note,L"drawing_mode on=%u installed=%u calls_lower_bound=%llu candidates_lower_bound=%llu accepted_lower_bound=%llu resident_pixels_lower_bound=%llu native_samples_lower_bound=%llu lookup_rows_lower_bound=%llu lookup_span_pixels_lower_bound=%llu paper_step_rows_lower_bound=%llu paper_step_pixels_lower_bound=%llu zero_coverage_color_skips_lower_bound=%llu unflushed_rows_per_worker_max=255",
        on?1:0,Drawing::installed.load()?1:0,Drawing::calls.load(),Drawing::candidates.load(),Drawing::accepted.load(),Drawing::resident.load(),Drawing::native.load(),
        Drawing::lookupRows.load(),Drawing::lookupSpanPixels.load(),Drawing::paperStepRows.load(),Drawing::paperStepPixels.load(),Drawing::deferredZeroPixels.load());Log(note);
    Message(on?L"绘制查表加速已开启；保留灰度、覆盖率、纹理和原生回退。":L"绘制查表加速已关闭。");return true;
}
namespace {
bool sharedGpuModuleAvailable=false; // guarded by the existing control lock
void RetireSharedGpu() noexcept {
    if(auto state=OwnedBridge::state.load(std::memory_order_acquire)) state->SetSharedRegion(false);
}
}
bool ProvideTelemetrySnapshot(BrushLabTelemetry::CounterSnapshot& out) noexcept {
    out = {};
    out.qpc = static_cast<uint64_t>(Qpc());
    out.tickMs = GetTickCount64();
    if (auto* s = OwnedBridge::state.load(std::memory_order_acquire)) {
        const auto& c = s->counts;
        out.workerCalls = c.calls.load(std::memory_order_relaxed);
        out.cpuFallbackSuccess = c.cpuSucceeded.load(std::memory_order_relaxed);
        out.cpuFallbackPixels = c.cpuPixels.load(std::memory_order_relaxed);
        const auto& g = s->SharedGpuStats();
        out.gpuPublished = g.published.load(std::memory_order_relaxed);
        out.gpuPublishedPixels = g.publishedPixels.load(std::memory_order_relaxed);
        out.gpuTimeouts = g.timeouts.load(std::memory_order_relaxed);
        out.gpuBusyBypass = g.busyBypass.load(std::memory_order_relaxed);
        out.gpuCooldownBypass = g.cooldownBypass.load(std::memory_order_relaxed);
        out.gpuMismatches = g.mismatches.load(std::memory_order_relaxed);
        out.gpuDeviceErrors = g.deviceErrors.load(std::memory_order_relaxed);
        out.cpuFromShared = g.cpuFromShared.load(std::memory_order_relaxed);
        out.cpuFromSharedPixels = g.cpuFromSharedPixels.load(std::memory_order_relaxed);
        out.fieldCaptured = g.fieldCaptured.load(std::memory_order_relaxed);
        out.fieldPublished = g.fieldPublished.load(std::memory_order_relaxed);
        out.fieldPublishedPixels = g.fieldPublishedPixels.load(std::memory_order_relaxed);
        out.fieldPayloadBytes = g.fieldPayloadBytes.load(std::memory_order_relaxed);
        out.fieldMissZeroBefore = g.fieldMissZeroBefore.load(std::memory_order_relaxed);
        out.fieldMissNotFixedPaper = g.fieldMissNotFixedPaper.load(std::memory_order_relaxed);
        out.fieldMissPaperless = g.fieldMissPaperless.load(std::memory_order_relaxed);
        out.fieldMissNotFullNormal = g.fieldMissNotFullNormal.load(std::memory_order_relaxed);
        out.fieldMissWidthGt128 = g.fieldMissWidthGt128.load(std::memory_order_relaxed);
        out.fieldMissInvalidAlpha = g.fieldMissInvalidAlpha.load(std::memory_order_relaxed);
        out.tipCopiedBytes = g.tipCopiedBytes.load(std::memory_order_relaxed);
        out.paperCopiedBytes = g.paperCopiedBytes.load(std::memory_order_relaxed);
        out.tipReuses = g.tipReuses.load(std::memory_order_relaxed);
        out.paperReuses = g.paperReuses.load(std::memory_order_relaxed);
        out.rowPixelCopiedBytes = g.rowPixelCopiedBytes.load(std::memory_order_relaxed);
        const auto tw = s->ResidentTextureWork();
        out.stageMeasured = tw.phases.measured;
        out.stageSelected = tw.phases.selected;
        for (size_t i = 0; i < BrushLabTelemetry::GpuStageCount && i < tw.phases.nanoseconds.size(); ++i)
            out.stageNs[i] = tw.phases.nanoseconds[i];
    }
    const auto rt = BrushLabRegionTail::GetStatus();
    out.regionTailCalls = rt.calls;
    out.regionTailAdmitted = rt.tailAdmitted;
    out.regionTailRefused = rt.tailRefused;
    out.smallCpuSucceeded = rt.smallCpuSucceeded;
    out.smallCpuPixels = rt.smallCpuPixels;
    out.smallCpuDeclined = rt.smallCpuDeclined;
    out.flushReasons = rt.flushReasons;
    const auto mb = BrushLabMouseBridge::Telemetry();
    out.mouseBridgeMatched = mb.matched;
    out.mouseBridgeAdded = mb.added;
    out.mouseBridgeCompleted = mb.completed;
    out.mouseBridgeUps = mb.upCompleted;
    out.mouseBridgeSoftAborts = mb.softAborts;
    out.mouseBridgeNonBrushPassthroughs = mb.nonBrushPassthroughs;
    out.mouseBridgeCoalescedMicroMoves = mb.coalescedMicroMoves;
    out.burstCoalescedInvalidates = burstCoalescedInvalidates.load(std::memory_order_relaxed);
    out.burstSuppressedUpdates = burstSuppressedUpdates.load(std::memory_order_relaxed);
    out.burstFlushes = burstFlushes.load(std::memory_order_relaxed);
    const auto in = BrushLabInputTrace::Status();
    out.inputPenEvents = in.penSamples;
    out.inputOverflow = in.sourceJournalOverflow;
    const auto pen = passivePen.ReadSnapshot();
    out.penContactPackets = pen.contactPackets;
    out.penHoverUpdates = pen.hoverUpdates;
    out.penDowns = pen.downs;
    out.penContactUpdates = pen.contactUpdates;
    out.penUps = pen.ups;
    out.penHistorySamples = pen.historySamples;
    out.penEraserPackets = pen.eraserPackets;
    out.penErrors = pen.errors;
    out.penNonPenIgnored = pen.nonPenIgnored;
    out.penPressureSamples = pen.pressureSamples;
    out.penPressureNonZero = pen.pressureNonZero;
    out.penPressureSum = pen.pressureSum;
    out.penPressureBuckets = pen.pressureBuckets;
    out.penTiltSamples = pen.tiltSamples;
    out.penRotationSamples = pen.rotationSamples;
    out.penLastStrokePressureMin = pen.lastStrokePressureMin;
    out.penLastStrokePressureMax = pen.lastStrokePressureMax;
    out.penLastStrokeMaxAbsTilt = pen.lastStrokeMaxAbsTilt;
    const auto tip = BrushLabTip::Telemetry();
    out.tipEnabled = tip.enabled;
    out.tipReady = tip.ready;
    out.tipWidth = tip.width;
    out.tipHeight = tip.height;
    out.tipReplaced = tip.replaced;
    out.tipBuilds = tip.builds;
    out.tipCacheHits = tip.cacheHits;
    out.tipFallbacks = tip.fallbacks;
    out.tipBoundaryDeferrals = tip.boundaryDeferrals;
    out.tipHoverInvalidationsSkipped = tip.hoverInvalidationsSkipped;
    out.tipVectorCutoffBypasses = tip.vectorCutoffBypasses;
    out.previewQueueEnabled = previewEpoch.load(std::memory_order_relaxed) != 0;
    out.previewEnqueues = previewEnqueues.load(std::memory_order_relaxed);
    out.previewNativeStarts = previewNativeStarts.load(std::memory_order_relaxed);
    out.previewCancels = previewCancels.load(std::memory_order_relaxed);
    out.previewDeferredStarts = previewDeferredStarts.load(std::memory_order_relaxed);
    out.previewQueueFlushes = previewQueueFlushes.load(std::memory_order_relaxed);
    const auto vh = BrushLabVramHost::GetStatus();
    out.vramDabs = vh.dabsSubmitted;
    out.vramRowsAccepted = vh.rowsAccepted;
    out.vramRowsRefused = vh.rowsRefused;
    out.vramPixels = vh.pixelsAccepted;
    out.vramGpuSyncFlushes = vh.gpuSyncFlushes;
    out.vramTilesReadBack = vh.gpuTilesReadBack;
    out.vramTileHits = vh.tileHits;
    out.vramTileMisses = vh.tileMisses;
    out.vramBlankFastInits = vh.blankFastInits;
    out.vramTipReuses = vh.tipReuses;
    out.vramPaperReuses = vh.paperReuses;
    out.vramDisplayPaceFlushes = vh.displayPaceFlushes;
    out.vramStrokeEndFlushes = vh.strokeEndFlushes;
    out.vramB1ReadFlushes = vh.b1ReadFlushes;
    out.vramB2UndoFlushes = vh.b2UndoFlushes;
    out.vramB3EvictFlushes = vh.b3EvictFlushes + vh.b3BgCompressFlushes + vh.b3LifecycleEvicts;
    out.vramB4WriteInvalidates = vh.b4CowFlushes + vh.b4ForeignWriteInvalidates + vh.b4SerializeFlushes;
    out.vramB4CowFlushes = vh.b4CowFlushes;
    out.vramB4ForeignWriteInvalidates = vh.b4ForeignWriteInvalidates;
    out.vramTipCacheHits = vh.tipCacheHits;
    out.vramAsyncDabsQueued = vh.asyncDabsQueued;
    out.vramRenderDabSerialized = vh.renderDabSerialized;
    out.vramDabs2D = vh.dabs2DSubmitted;
    out.vramDabs2DQuad = vh.dabs2DQuadSubmitted;
    out.vramAlphaOnlyDabs = vh.alphaOnlyDabs;
    out.vramRgbaTipDabs = vh.rgbaTipDabs;
    out.vramNonHqDabs = vh.nonHqDabs;
    out.vramMaskedDabs = vh.maskedDabs;
    out.vramMidDabFallbacks = vh.midDabFallbackFlushes;
    out.vramFaultCode = vh.faultCode;
    out.vramMemoryTier = vh.memoryTier;
    out.vramPoolMaxSlots = vh.poolMaxSlots;
    out.vramTipWatchOverflow = vh.tipCacheMissWatchOverflow;
    out.vramTipOversize = vh.tipCacheMissOversize;
    out.vramTipLruEvictions = vh.tipCacheLruEvictions;
    out.vramPaperFastReuses = vh.paperFastReuses;
    out.vramPaperFullCompares = vh.paperFullCompares;
    out.vramDab2DRefusedTiles = vh.dab2DRefusedTileLimit;
    out.vramDab2DRefusedWetMix = vh.dab2DRefusedWetMix;
    out.vramPressureFlushes = vh.pressureFlushes;
    out.vramDab2DMergedDispatches = vh.dab2DMergedDispatches;
    out.vramDab2DPerTileDispatches = vh.dab2DPerTileDispatches;
    out.vramLruBatchEvictions = vh.lruBatchEvictions;
    out.vramMipmapEnabled = vh.mipmapEnabled;
    out.vramTipSamplingMode = vh.tipSamplingMode;
    out.vramStrokeDirHits = vh.strokeDirHits;
    out.vramStrokeDirMisses = vh.strokeDirMisses;
    out.vramStrokeDirRetries = vh.strokeDirRetries;
    out.vramStrokeDirB1Repins = vh.strokeDirB1Repins;
    out.vramFlatTipDabs = vh.flatTipDabs;
    out.vramPaperMipBuilds = vh.paperMipBuilds;
    out.vramDab2DMipDispatches = vh.dab2DMipDispatches;
    out.vramTipMipBuilds = vh.tipMipBuilds;
    out.vramPingPongOverlaps = vh.pingPongOverlaps;
    out.vramWetM3Dabs = vh.wetM3Dabs;
    out.vramWetM3PerceptualDabs = vh.wetM3PerceptualDabs;
    out.vramWetM3Init16Tiles = vh.wetM3Init16Tiles;
    out.vramWetM3SamplerBytesRead = vh.wetM3SamplerBytesRead;
    out.vramWetM2Dabs = vh.wetM2Dabs;
    out.vramWetM2PerceptualDabs = vh.wetM2PerceptualDabs;
    out.vramWetM2UnderlayUploads = vh.wetM2UnderlayUploads;
    out.vramWetM2UnderlayHits = vh.wetM2UnderlayHits;
    out.vramWetM2SamplerBytesRead = vh.wetM2SamplerBytesRead;
    out.vramWetM1Dabs = vh.wetM1Dabs;
    out.vramWetM1PerceptualDabs = vh.wetM1PerceptualDabs;
    out.vramCalReadbackMBps = vh.calibratedReadbackMBps;
    out.vramCalFillMPixPerSec = vh.calibratedFillMPixPerSec;
    out.vramCompositePaceMs = vh.compositePaceMs;
    out.vramSparseTilesCulled = vh.sparseTilesCulled;
    out.vramSparseDabsShrunk = vh.sparseDabsShrunk;
    out.vramMultiDabBatches = vh.multiDabBatches;
    out.vramMultiDabDabsCoalesced = vh.multiDabDabsCoalesced;
    out.vramMultiDabCrossTipBatches = vh.multiDabCrossTipBatches;
    out.vramCompositePacerHooked = vh.compositePacerHooked;
    out.vramCompositesDeferred = vh.strokeCompositesDeferred;
    out.vramCompositesFlushed = vh.strokeCompositesFlushed;
    out.vramCompositeLastRejectMask = vh.compositeLastRejectMask;
    out.vramParallelSplitHooked = vh.parallelSplitHooked;
    out.vramParallelSplitsSuppressed = vh.parallelSplitsSuppressed;
    out.vramGpuCompositeHooked = vh.gpuCompositeHooked;
    out.vramGpuCompositeReady = vh.gpuCompositeReady;
    out.vramGpuComposites = vh.gpuStrokeComposites;
    out.vramGpuCompositeTiles = vh.gpuStrokeCompositeTiles;
    out.vramGpuCompositeFallbacks = vh.gpuStrokeCompositeFallbacks;
    out.vramGpuCompositeBaseHits = vh.gpuStrokeCompositeBaseHits;
    out.vramGpuCompositeBaseUploads = vh.gpuStrokeCompositeBaseUploads;
    out.vramGpuCompositeDestDeferred = vh.gpuStrokeCompositeDestDeferred;
    out.vramGpuCompositeDestFlushes = vh.gpuStrokeCompositeDestFlushes;
    out.vramGpuCompositeColorStrokes = vh.gpuStrokeCompositeColorStrokes;
    out.vramGpuDualBrushComposites = vh.gpuDualBrushComposites;
    out.vramGpuCompositeLastRejectMask = vh.gpuCompositeLastRejectMask;
    out.vramCompositeDiagFlags = vh.compositeDiagFlags;
    out.vramGpuBlurGenHooked = vh.gpuBlurGenHooked;
    out.vramGpuBlurGenReady = vh.gpuBlurGenReady;
    out.vramGpuBlurGenCarries = vh.gpuBlurGenCarries;
    out.vramGpuBlurGenSpatial = vh.gpuBlurGenSpatial;
    out.vramGpuBlurGenFallbacks = vh.gpuBlurGenFallbacks;
    out.vramGpuBlurGenHostSyncs = vh.gpuBlurGenHostSyncs;
    out.vramGpuBlurGenLastRejectMask = vh.gpuBlurGenLastRejectMask;
    out.vramGpuBlurGenLastDim = vh.gpuBlurGenLastDim;
    out.vramGpuBlurGenLastW = vh.gpuBlurGenLastW;
    out.vramGpuBlurGenLastH = vh.gpuBlurGenLastH;
    out.vramGpuBlurGenLastRadius = vh.gpuBlurGenLastRadius;
    out.vramGpuBlurGenLastMode = vh.gpuBlurGenLastMode;
    out.vramGpuBlurGenLastStretch = vh.gpuBlurGenLastStretch;
    out.vramRibbonBrushHooked = vh.ribbonBrushHooked;
    out.vramRibbonDabsSerialized = vh.ribbonDabsSerialized;
    out.vramNaturalMediaMode = vh.naturalMediaMode;
    out.vramColorMixPaintMode = vh.colorMixPaintMode;
    out.vramColorMixWetDabs = vh.colorMixWetDabs;
    out.vramColorMixingPct = vh.colorMixingPct;
    out.vramColorMixPersistPct = vh.colorMixPersistPct;
    out.vramColorMixLinkSliders = vh.colorMixLinkSliders;
    out.vramColorMixLastFgRgb = vh.colorMixLastFgRgb;
    out.vramColorMixLastPaintRgb = vh.colorMixLastPaintRgb;
    out.vramB1CallerCount = (vh.b1CallerCount < BrushLabTelemetry::CounterSnapshot::kMaxB1Callers)
        ? vh.b1CallerCount : static_cast<uint32_t>(BrushLabTelemetry::CounterSnapshot::kMaxB1Callers);
    for (uint32_t i = 0; i < out.vramB1CallerCount; ++i) {
        out.vramB1Callers[i] = {vh.b1Callers[i].rva, vh.b1Callers[i].flushes, vh.b1Callers[i].tiles};
    }
    const auto liq = BrushLabLiquify::GetStatus();
    out.liquifyInstalled = liq.installed;
    out.liquifyEnabled = liq.enabled;
    out.liquifyAvx2 = liq.avx2Supported;
    out.liquifyGpuReady = liq.gpuReady;
    out.liquifyResolvedMask = liq.resolvedMask;
    out.liquifyWarpBilinear = liq.warpBilinearCalls;
    out.liquifyWarpNearest = liq.warpNearestCalls;
    out.liquifyApplyNearest = liq.applyNearestCalls;
    out.liquifyGpuWarps = liq.gpuWarpCalls;
    out.liquifyPixels = liq.pixelsWarped;
    out.liquifyT0Hits = liq.t0TileHits;
    out.liquifyT0Misses = liq.t0TileMisses;
    out.liquifyFallbacks = liq.fallbacks;
    const auto l2 = BrushLabSemanticL2::GetStatus();
    out.l2SemanticAttempted = l2.attempted;
    out.l2SemanticRecognized = l2.recognizedHost;
    out.l2SemanticFromCache = l2.loadedFromCache;
    out.l2SemanticModuleMask = l2.moduleMask;
    out.l2SemanticTotalRvas = l2.totalRvas;
    uint32_t conflictMask = 0u;
    if (GetModuleHandleW(L"CSPButterCore.dll") != nullptr) conflictMask |= 1u;
    if (GetModuleHandleW(L"CSPButter.dll") != nullptr) conflictMask |= 2u;
    out.thirdPartyConflictMask = conflictMask;
    return true;
}

void SyncPassiveTelemetryState() noexcept {
    const auto* s = OwnedBridge::state.load(std::memory_order_acquire);
    const bool anyActive = (s && s->active.load(std::memory_order_acquire)) ||
                           BrushLabRegionTail::GetStatus().enabled ||
                           BrushLabVramHost::GetStatus().enabled ||
                           BrushLabLiquify::Enabled() ||
                           BrushLabTip::Enabled() ||
                           previewEpoch.load(std::memory_order_acquire) != 0 ||
                           BrushLabMouseBridge::Enabled();
    BrushLabTelemetry::Configure(&ProvideTelemetrySnapshot, "R223-Gen4");
    BrushLabTelemetry::SetEnabled(anyActive);
}

void SetSharedGpuModuleAvailable(bool present) noexcept {
    {
        Exclusive lock(control);
        sharedGpuModuleAvailable=present;
        if(!present)RetireSharedGpu();
    }
    if(present)BrushLabVramHost::PrewarmDeviceAsync();
}
bool SetRegionTail(bool on)noexcept{
    Exclusive lock(control);HMODULE pinnedMain=nullptr;
    if(!on)RetireSharedGpu();
    if(on&&(!InstallOnce()||!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,reinterpret_cast<LPCWSTR>(mainBase),&pinnedMain)||reinterpret_cast<uintptr_t>(pinnedMain)!=mainBase||!(coreBridgeActive?BrushLabRegionTail::InstallWithBridge(mainBase,coreBridge):BrushLabRegionTail::Install(mainBase)))){
        RetireSharedGpu();BrushLabRegionTail::SetEnabled(false);Message(L"行尾批次入口检查未通过；保持关闭。");Log(L"region_tail_enable_rejected");return false;
    }
    if(!BrushLabRegionTail::SetEnabled(on)){RetireSharedGpu();Message(L"行尾批次入口所有权检查未通过；保持关闭。");Log(L"region_tail_ownership_rejected");return false;}
    if(on && sharedGpuModuleAvailable) {
        if(auto state=OwnedBridge::state.load(std::memory_order_acquire))state->SetSharedRegion(true);
    }
    ++controlRevision;SyncPassiveTelemetryState();Log(on?L"region_tail_enabled bounded_tail32 full_row original_finish":L"region_tail_disabled");
    Message(on?L"行尾批次优化已开启；保留完整行及原生采样状态。":L"行尾批次优化已关闭；已接受的批次仍由原流程完成。");return true;
}
namespace {
std::atomic<bool> gGen3SettingsLoaded{false};
std::atomic<bool> gLiquifyDesired{true};

bool Gen3SettingsIniPath(wchar_t (&outPath)[MAX_PATH + 64]) noexcept {
    wchar_t dir[MAX_PATH]{};
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", dir, MAX_PATH);
    if (!n || n >= MAX_PATH - 48) return false;
    wchar_t folder[MAX_PATH + 32]{};
    if (swprintf_s(folder, L"%s\\CSPPlus", dir) > 0) {
        CreateDirectoryW(folder, nullptr);
    }
    return swprintf_s(outPath, L"%s\\CSPPlus\\brushlab_settings.ini", dir) > 0;
}

void SavePersistentGen3Settings() noexcept {
    wchar_t path[MAX_PATH + 64]{};
    if (!Gen3SettingsIniPath(path)) return;
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"wb") != 0 || !f) return;
    std::fprintf(f,
        "[Gen3]\n"
        "tip_sampling_mode=%u\n"
        "natural_media_mode=%u\n"
        "predictive_stroke=%u\n"
        "overflow_hud=%u\n"
        "auto_spacing=%u\n"
        "liquify_enabled=%u\n",
        static_cast<unsigned>(BrushLabVramHost::GetTipSamplingMode()),
        static_cast<unsigned>(BrushLabVramHost::GetNaturalMediaMode()),
        BrushLabGuide::GlobalPredictiveCapEnabled() ? 1u : 0u,
        BrushLabOutlineBus::OverflowHudEnabled() ? 1u : 0u,
        BrushLabStylusBridge::AutoSpacingEnabled() ? 1u : 0u,
        gLiquifyDesired.load(std::memory_order_acquire) ? 1u : 0u);
    std::fclose(f);
}

void LoadPersistentGen3SettingsOnce() noexcept {
    if (gGen3SettingsLoaded.exchange(true, std::memory_order_acq_rel)) return;
    wchar_t path[MAX_PATH + 64]{};
    if (!Gen3SettingsIniPath(path)) return;
    WIN32_FILE_ATTRIBUTE_DATA iniAttr{};
    const bool hasIniAttr = GetFileAttributesExW(path, GetFileExInfoStandard, &iniAttr) != FALSE;
    auto sentinelNewerThanIni = [&](const wchar_t* name) noexcept -> bool {
        wchar_t dir[MAX_PATH]{};
        const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", dir, MAX_PATH);
        if (!n || n >= MAX_PATH - 48) return false;
        wchar_t sp[MAX_PATH + 64]{};
        if (swprintf_s(sp, L"%s\\CSPPlus\\%s", dir, name) <= 0) return false;
        WIN32_FILE_ATTRIBUTE_DATA sa{};
        if (!GetFileAttributesExW(sp, GetFileExInfoStandard, &sa) || (sa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            return false;
        }
        return !hasIniAttr || CompareFileTime(&sa.ftLastWriteTime, &iniAttr.ftLastWriteTime) > 0;
    };
    const bool nmSentinelNewer = sentinelNewerThanIni(L"ENABLE_NATURAL_MEDIA");
    const bool predSentinelNewer = sentinelNewerThanIni(L"ENABLE_PREDICTIVE_STROKE");
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"rb") != 0 || !f) return;
    char line[256]{};
    while (std::fgets(line, sizeof(line), f)) {
        int val = 0;
        if (sscanf_s(line, "tip_sampling_mode=%d", &val) == 1 && val >= 0 && val <= 2) {
            BrushLabVramHost::SetTipSamplingMode(static_cast<uint8_t>(val));
        } else if (sscanf_s(line, "natural_media_mode=%d", &val) == 1 && val >= 0 && val <= 3) {
            if (!nmSentinelNewer) {
                BrushLabVramHost::SetNaturalMediaMode(static_cast<uint32_t>(val));
            }
        } else if (sscanf_s(line, "predictive_stroke=%d", &val) == 1) {
            if (!predSentinelNewer) {
                const bool on = (val != 0);
                BrushLabGuide::SetGlobalPredictiveCapEnabled(on);
                BrushLabStylusBridge::SetPredictiveSpikeGuardEnabled(on);
            }
        } else if (sscanf_s(line, "overflow_hud=%d", &val) == 1) {
            BrushLabOutlineBus::SetOverflowHudEnabled(val != 0);
        } else if (sscanf_s(line, "auto_spacing=%d", &val) == 1) {
            BrushLabStylusBridge::SetAutoSpacingEnabled(val != 0);
        } else if (sscanf_s(line, "liquify_enabled=%d", &val) == 1) {
            gLiquifyDesired.store(val != 0, std::memory_order_release);
        }
    }
    std::fclose(f);
}
} // namespace

bool SetOwnedCpu(bool on)noexcept{
    Exclusive lock(control);HMODULE pinnedMain=nullptr;
    if(on&&(!InstallOnce()||!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,reinterpret_cast<LPCWSTR>(coreBridgeActive?mainBase:(mainBase+BrushLabOwnedProfile::WorkerTry)),&pinnedMain)||reinterpret_cast<uintptr_t>(pinnedMain)!=mainBase||!(coreBridgeActive?OwnedBridge::InstallWithBridge(mainBase,coreBridge):OwnedBridge::Install(mainBase)))){Message(L"CPU接入身份检查未通过；保持原计算路径。");Log(L"owned_cpu_enable_rejected");return false;}
    try{if(auto s=OwnedBridge::state.load()){
        if(on)s->SetSharedRegion(sharedGpuModuleAvailable && BrushLabRegionTail::GetStatus().enabled);
        s->Enable(on);if(on)s->RequestSnapshots();
    }}
    catch(...){Message(L"CPU任务准备失败；保持关闭。");return false;}
    ++controlRevision;SyncPassiveTelemetryState();
    Log(on?L"owned_cpu_enabled region_scoped_shared_gpu synchronous_publication":L"owned_cpu_disabled");
    Message(on?L"已启用 CPU 并行加速。同时开启行尾批次优化可复用 GPU 笔尖和纸纹。":L"CPU 并行加速已关闭。");return true;
}

bool SetVramHost(bool on)noexcept{
    Exclusive lock(control);
    if(!on){
        BrushLabVramHost::SetEnabled(false);
        BrushLabLiquify::SetEnabled(false);
        ++controlRevision;SyncPassiveTelemetryState();
        Log(L"vram_host_disabled");
        Message(L"GPU 显存加速已关闭。");
        return true;
    }
    if(!InstallOnce()||!hostBase){
        Message(L"GPU 显存加速身份检查未通过；保持原生绘制路径。");
        Log(L"vram_host_enable_rejected");
        return false;
    }
    LoadPersistentGen3SettingsOnce();
    if(coreBridgeActive&&mainBase){
        HMODULE pinnedMain=nullptr;
        if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
                               reinterpret_cast<LPCWSTR>(mainBase),&pinnedMain)||
           reinterpret_cast<uintptr_t>(pinnedMain)!=mainBase||
           !StageCost::InstallWithBridge(mainBase,coreBridge)){
            Message(L"GPU 显存加速桥接入口检查未通过；保持原生绘制路径。");
            Log(L"vram_host_bridge_rejected");
            return false;
        }
    }
    if(!BrushLabVramHost::Install(hostBase)||!BrushLabVramHost::SetEnabled(true)){
        BrushLabVramHost::SetEnabled(false);
        BrushLabLiquify::SetEnabled(false);
        Message(L"GPU 显存加速初始化未通过；保持原生绘制路径。");
        Log(L"vram_host_enable_rejected");
        return false;
    }
    if(gLiquifyDesired.load(std::memory_order_acquire)&&BrushLabLiquify::Install(hostBase)){
        BrushLabLiquify::SetEnabled(true);
    }
    ++controlRevision;SyncPassiveTelemetryState();
    Log(L"vram_host_phase2_enabled");
    Message(L"已启用 GPU 显存加速（显存常驻累加引擎）。");
    return true;
}

bool SetVramMipmapMode(uint8_t mode)noexcept{
    LoadPersistentGen3SettingsOnce();
    Exclusive lock(control);
    const uint8_t clamped=(mode>=2u)?2u:((mode==1u)?1u:0u);
    const bool ok=BrushLabVramHost::SetTipSamplingMode(clamped);
    if(ok){
        SavePersistentGen3Settings();
        ++controlRevision;
        if(clamped==2u){
            Log(L"vram_tip_sampling crisp_ps_lanczos3_catmullrom");
            Message(L"大素材清晰采样（类 PS）已开启（Lanczos-3 金字塔 + Catmull-Rom 放大/旋转清晰采样）。");
        }else if(clamped==1u){
            Log(L"vram_mipmap_enabled lanczos3_downscale_ge256");
            Message(L"大素材标准 Mipmap 加速已开启（>=256px 缩小走 Lanczos-3 预滤波金字塔）。");
        }else{
            Log(L"vram_mipmap_disabled exact_0lsb");
            Message(L"大素材滤波采样已关闭，恢复 0-LSB 原生精确采样。");
        }
    }
    return ok;
}
bool SetVramMipmap(bool on)noexcept{
    return SetVramMipmapMode(on?1u:0u);
}
bool SetNaturalMediaMode(uint32_t mode)noexcept{
    LoadPersistentGen3SettingsOnce();
    Exclusive lock(control);
    const uint32_t clamped = mode & 3u;
    BrushLabVramHost::SetNaturalMediaMode(clamped);
    SavePersistentGen3Settings();
    ++controlRevision;
    if(clamped==3u){
        Log(L"natural_media_mode oklab_and_wetedge_granulation");
        Message(L"自然介质增强已全部开启（OKLab 光学混色 + 水彩湿边与纸纹颗粒堆积）。");
    }else if(clamped==2u){
        Log(L"natural_media_mode wetedge_granulation");
        Message(L"自然介质：水彩湿边与纸纹颗粒堆积已开启（色域保持原生）。");
    }else if(clamped==1u){
        Log(L"natural_media_mode oklab_optical_mix");
        Message(L"自然介质：OKLab 光学颜料混色已开启（防脏色 / 蓝+黄→自然绿）。");
    }else{
        Log(L"natural_media_mode off_exact_0lsb");
        Message(L"自然介质增强已关闭，恢复 0-LSB 原生混色。");
    }
    return true;
}
bool SetPredictiveStrokeEnabled(bool on)noexcept{
    LoadPersistentGen3SettingsOnce();
    Exclusive lock(control);
    BrushLabGuide::SetGlobalPredictiveCapEnabled(on);
    BrushLabStylusBridge::SetPredictiveSpikeGuardEnabled(on);
    SavePersistentGen3Settings();
    ++controlRevision;
    Log(on?L"predictive_stroke_enabled cap1frame_spikeguard3":L"predictive_stroke_disabled");
    Message(on?L"1帧低延迟预测帽与起笔3包防爆点保护已开启。":L"1帧预测帽与起笔防爆点已关闭。");
    return true;
}
bool SetOverflowHudEnabled(bool on)noexcept{
    LoadPersistentGen3SettingsOnce();
    Exclusive lock(control);
    BrushLabOutlineBus::SetOverflowHudEnabled(on);
    SavePersistentGen3Settings();
    ++controlRevision;
    Log(on?L"outline_overflow_hud_enabled":L"outline_overflow_hud_disabled");
    Message(on?L"超大缩放笔尖防迷失 HUD（中心十字 + Øpx 尺寸标 + 视口边刻度）已开启。":L"超大缩放笔尖 HUD 已关闭（仍保留无上限矢量轮廓）。");
    return true;
}
bool SetAutoSpacingEnabled(bool on)noexcept{
    LoadPersistentGen3SettingsOnce();
    Exclusive lock(control);
    BrushLabStylusBridge::SetAutoSpacingEnabled(on);
    SavePersistentGen3Settings();
    ++controlRevision;
    Log(on?L"auto_spacing_enabled":L"auto_spacing_disabled");
    Message(on?L"高速大笔刷自适应间距已开启（慢速细节与尖角自动还原 100% 原始点）。":L"高速自适应间距已关闭，恢复原始点流。");
    return true;
}
bool SetLiquifyEnabled(bool on)noexcept{
    LoadPersistentGen3SettingsOnce();
    Exclusive lock(control);
    gLiquifyDesired.store(on, std::memory_order_release);
    bool ok = true;
    if(on){
        if(hostBase && BrushLabLiquify::Install(hostBase)){
            ok = BrushLabLiquify::SetEnabled(true);
        }else{
            ok = false;
        }
    }else{
        ok = BrushLabLiquify::SetEnabled(false);
    }
    SavePersistentGen3Settings();
    ++controlRevision;
    SyncPassiveTelemetryState();
    Log(on?(ok?L"liquify_enabled avx2_t0first_gpu":L"liquify_enable_failed"):L"liquify_disabled");
    Message(on?(ok?L"多层液化加速已开启（AVX2 64x64 缓存分块 + T0First + GPU 双线性，严格 0-LSB）。":L"液化加速入口校验未通过，保持原生液化。"):L"多层液化加速已热关闭，即时恢复原生路径。");
    return ok;
}
bool RequestInkSample()noexcept{
    Exclusive lock(control);
    const auto service=OwnedBridge::state.load();
    if(!service||!service->active.load())return false;
    try{return service->ArmSmallInk();}
    catch(...){Message(L"有墨小批取样未能启动。");return false;}
}
bool SaveOwnedCpu()noexcept{
    Exclusive lock(control);auto s=OwnedBridge::state.load();
    if(!s||!EnsureDirectory()){Message(L"无法打开短测记录目录。");return false;}
    try{
        bool saved=false,inkOK=false;
        try{saved=s->Save(outputDirectory);}catch(...){}
        try{inkOK=s->SaveSmallInk(outputDirectory);}catch(...){}
        const auto ink=s->SmallInkStatus();
        wchar_t path[1300]{};
        swprintf_s(path,L"%s\\owned-status-%lu-%llu.json",outputDirectory,GetCurrentProcessId(),GetTickCount64());
        FILE* f=nullptr;if(_wfopen_s(&f,path,L"wx")||!f){Message(L"短测状态文件创建失败，可再次保存。");return false;}
        fprintf(f,"{\"plugin_candidate\":\"R223\",\"core_bridge\":\"%s\",\"pid\":%lu,\"creation_filetime\":\"%llu\",\"qpc\":%lld,",coreBridgeActive?"v1":"legacy_r67",GetCurrentProcessId(),CreationTime(),Qpc());
        Drawing::Flush();Drawing::Write(f);OwnedBridge::Write(f);GpuPreparation::Write(f);BrushLabRegionTail::Write(f);BrushLabVramHost::Write(f);
        fprintf(f,"\"liquify\":");BrushLabLiquify::Write(f);fprintf(f,",\"l2_semantic\":");BrushLabSemanticL2::Write(f);
        {
            uint32_t conflictMask = 0u;
            if (GetModuleHandleW(L"CSPButterCore.dll") != nullptr) conflictMask |= 1u;
            if (GetModuleHandleW(L"CSPButter.dll") != nullptr) conflictMask |= 2u;
            fprintf(f,",\"third_party_conflict_mask\":%u,", conflictMask);
        }
        const auto tipSnap=BrushLabTip::Telemetry();
        const auto penSnap=passivePen.ReadSnapshot();
        const auto stySnap=BrushLabStylusBridge::GetStatus();
        fprintf(f,"\"tip_cursor\":{\"enabled\":%s,\"ready\":%s,\"width\":%u,\"height\":%u,\"replaced\":%llu,\"builds\":%llu,\"cache_hits\":%llu,\"fallbacks\":%llu,\"boundary_deferrals\":%llu,\"hover_invalidations_skipped\":%llu,\"vector_cutoff_bypasses\":%llu},"
                  "\"preview_queue\":{\"enabled\":%s,\"enqueues\":%llu,\"native_starts\":%llu,\"cancels\":%llu,\"deferred_starts\":%llu,\"flushes\":%llu},"
                  "\"stylus_bridge\":{\"installed\":%s,\"enabled\":%s,\"tabletpc_bursts\":%llu,\"tabletpc_replayed\":%llu,\"tabletpc_highres_pressure\":%llu,\"tabletpc_coalesced\":%llu,\"tabletpc_nonbrush_skips\":%llu,\"wintab_drained\":%llu,\"wintab_midstroke_drains\":%llu,\"wintab_replayed\":%llu,\"wintab_coalesced\":%llu,\"wintab_nonbrush_skips\":%llu,\"wintab_overflows\":%llu,\"stroke_end_flushes\":%llu},"
                  "\"passive_pen\":{\"contact_packets\":%llu,\"hover_updates\":%llu,\"downs\":%llu,\"contact_updates\":%llu,\"ups\":%llu,\"history_samples\":%llu,\"errors\":%llu,\"non_pen_ignored\":%llu,\"pressure_min\":%u,\"pressure_max\":%u,\"tilt_samples\":%llu,\"max_abs_tilt\":%u,\"rotation_samples\":%llu},",
            tipSnap.enabled?"true":"false",tipSnap.ready?"true":"false",tipSnap.width,tipSnap.height,
            tipSnap.replaced,tipSnap.builds,tipSnap.cacheHits,tipSnap.fallbacks,tipSnap.boundaryDeferrals,tipSnap.hoverInvalidationsSkipped,tipSnap.vectorCutoffBypasses,
            previewEpoch.load(std::memory_order_relaxed)?"true":"false",
            previewEnqueues.load(std::memory_order_relaxed),previewNativeStarts.load(std::memory_order_relaxed),
            previewCancels.load(std::memory_order_relaxed),previewDeferredStarts.load(std::memory_order_relaxed),
            previewQueueFlushes.load(std::memory_order_relaxed),
            stySnap.installed?"true":"false",stySnap.enabled?"true":"false",
            stySnap.tabletPcHistoryBursts,stySnap.tabletPcReplayedPoints,stySnap.tabletPcHighResPressures,
            stySnap.tabletPcCoalescedPoints,stySnap.tabletPcNonBrushSkips,
            stySnap.wintabDrainedPackets,stySnap.wintabMidStrokeDrains,stySnap.wintabReplayedPackets,
            stySnap.wintabCoalescedPoints,stySnap.wintabNonBrushSkips,stySnap.wintabRingOverflows,
            stySnap.strokeEndFlushes,
            penSnap.contactPackets,penSnap.hoverUpdates,penSnap.downs,penSnap.contactUpdates,penSnap.ups,
            penSnap.historySamples,penSnap.errors,penSnap.nonPenIgnored,
            penSnap.lastStrokePressureMin,penSnap.lastStrokePressureMax,penSnap.tiltSamples,
            penSnap.lastStrokeMaxAbsTilt,penSnap.rotationSamples);
        const bool reportOK=BrushLabInkStatus::Write(f,ink,inkOK) &&
                fprintf(f,"\"snapshots_saved\":%s}\n",saved?"true":"false")>=0 && !ferror(f);
        const bool closed=fclose(f)==0;
        const bool ok=saved && inkOK && reportOK && closed;
        if(!reportOK||!closed)Message(L"短测状态文件写入失败，可再次保存。");
        else if(!saved)Message(L"部分任务快照保存失败。有墨小批状态见面板。");
        else if(!inkOK)Message(L"原任务快照已保存。有墨小批保存失败，可再次保存。");
        else Message(L"短测状态与已取得的任务快照已保存。");
        Log(ok?L"owned_cpu_saved bounded_snapshots_and_status":L"owned_cpu_save_failed");
        return ok;
    }catch(...){Message(L"任务快照保存失败。");return false;}
}
void PollDrawingCost()noexcept{
    auto s=BrushLabStageCost::Ready();if(!s)return;s->saveAttempted=true;
    if(!EnsureDirectory()){Message(L"绘制成本记录保存失败；观测已停止。");return;}
    wchar_t path[1300]{};swprintf_s(path,L"%s\\drawing-cost-%lu-%llu-%llu.json",outputDirectory,GetCurrentProcessId(),GetTickCount64(),s->serial);
    FILE* f=nullptr;if(_wfopen_s(&f,path,L"wx")||!f){Message(L"绘制成本记录保存失败；观测已停止。");return;}
    fprintf(f,"{\"plugin_candidate\":\"R219\",\"pid\":%lu,\"creation_filetime\":\"%llu\",",GetCurrentProcessId(),CreationTime());
    const bool written=BrushLabStageCost::Write(f,*s);Drawing::Flush();Drawing::Write(f);OwnedBridge::Write(f);GpuPreparation::Write(f);BrushLabRegionTail::Write(f);BrushLabVramHost::Write(f);
    fprintf(f,"\"owned_counters_scope\":\"lifetime_totals\",\"region_exit_is_full_destructor_not_all_flushes\":true,\"completed\":true}\n");
    const bool ok=written&&!ferror(f);const int close=fclose(f);s->saved=ok&&close==0;
    Message(s->saved?L"15秒绘制成本记录已保存；观测已停止。":L"绘制成本记录保存失败；观测已停止。");
    Log(s->saved?L"drawing_cost_saved bounded_15s sampled_rows original_calls_retained":L"drawing_cost_save_failed");
}
bool StartDrawingCost()noexcept{
    Exclusive lock(control);PollDrawingCost();const auto input=BrushLabInputTrace::Status();if(running||input.canvasArchiveActive||(input.phase>=BrushLabInputTrace::Phase::Preparing&&input.phase<=BrushLabInputTrace::Phase::Draining))return false;HMODULE pinnedMain=nullptr;
    if(!InstallOnce()||!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,reinterpret_cast<LPCWSTR>(coreBridgeActive?mainBase:(mainBase+BrushLabDrawingProfile::Try)),&pinnedMain)||reinterpret_cast<uintptr_t>(pinnedMain)!=mainBase||!(coreBridgeActive?Drawing::InstallWithBridge(mainBase,coreBridge):Drawing::Install(mainBase))||!(coreBridgeActive?StageCost::InstallWithBridge(mainBase,coreBridge):StageCost::Install(mainBase))){
        Message(L"绘制成本入口身份检查未通过；未开始观测。");Log(L"drawing_cost_enable_rejected");return false;}
    try{if(!BrushLabStageCost::Start()){Message(L"上次记录尚未完成，或本进程已达32次上限。");return false;}}
    catch(...){Message(L"绘制成本观测准备失败。");return false;}
    Message(L"正在记录15秒绘制成本；保持正常绘画，结束后自动保存。");Log(L"drawing_cost_started 15s shared_row_hook four_extra_internal_hooks guards2891 sampled_rows_1_in_64");return true;
}
bool InputConfiguration(void* panelWindow,BrushLabInputTrace::Configuration& config)noexcept{
    config.panel=static_cast<HWND>(panelWindow);
    config.root=BrushLabInput::RootOwner(config.panel);config.owner=GetCurrentThreadId();config.creation=CreationTime();
    if(!BrushLabPanelLifetime::Current(config.panel,config.panelLifetime)||
       config.panelLifetime.root!=config.root||config.panelLifetime.owner!=config.owner||
       config.panelLifetime.creation!=config.creation)return false;
    const auto dpi=SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const bool geometry=GetWindowRect(config.root,&config.rootScreen)&&GetWindowRect(config.panel,&config.panelScreen);
    if(dpi)SetThreadDpiAwarenessContext(dpi);
    if(!geometry)return false;wcscpy_s(config.output,outputDirectory);strcpy_s(config.dllSha,pluginDllSha);return true;
}
bool StartInputTrace(void* panelWindow)noexcept{
    Exclusive lock(control);if(running||BrushLabMouseBridge::Enabled()||BrushLabInputTrace::Status().canvasArchiveActive||BrushLabStageCost::Active()||!InstallOnce())return false;
    BrushLabInputTrace::Configuration config{};if(!InputConfiguration(panelWindow,config))return false;
    const bool started=BrushLabInputTrace::Start(config);
    Message(started?L"正在准备15秒输入与笔尖记录。":L"输入记录未启动：上次记录尚未排空或身份不匹配。");
    Log(started?L"input_trace_requested bounded_15s passive_no_replay":L"input_trace_start_rejected");return started;
}
bool SetTipCursor(bool on,void* panelWindow)noexcept{
    Exclusive lock(control);
    if(on&&(running||BrushLabStageCost::Active()))return false;
    if(on&&(!InstallOnce()||!BrushLabTip::Install(hostBase))){Message(L"笔尖展示入口检查未通过；保持原生显示。");Log(L"tip_enable_rejected");return false;}
    const bool ok=BrushLabTip::SetEnabled(on,static_cast<HWND>(panelWindow),outputDirectory);
    if(ok){
        if(on)BrushLabGuide::StartStandaloneOutlineConsumer();
        else BrushLabGuide::StopStandaloneOutlineConsumer();
        ++controlRevision;SyncPassiveTelemetryState();Message(on?L"独立笔尖已开启；移入画布后准备轮廓，不支持的轮廓保持原生显示。":L"独立笔尖已关闭。");Log(on?L"tip_enabled exact_native_mask system_cursor no_input_changes":L"tip_disabled");
    }
    return ok;
}
bool CanActivateFirstMouseSession(void* panelWindow)noexcept{
    const auto saved=GetLastError();const auto panel=static_cast<HWND>(panelWindow);
    const auto root=BrushLabInput::RootOwner(panel);const auto thread=GetCurrentThreadId();
    DWORD panelProcess=0,rootProcess=0;
    bool okay=panel&&root&&panel!=root&&IsWindow(panel)&&IsWindow(root)&&
        GetWindowThreadProcessId(panel,&panelProcess)==thread&&panelProcess==GetCurrentProcessId()&&
        GetWindowThreadProcessId(root,&rootProcess)==thread&&rootProcess==GetCurrentProcessId()&&
        !GetCapture()&&BrushLabDocumentWindow::CanEnableBrush(root);
    if(okay)for(const int key:{VK_LBUTTON,VK_RBUTTON,VK_MBUTTON,VK_XBUTTON1,VK_XBUTTON2,VK_SHIFT,VK_CONTROL,VK_MENU,VK_LWIN,VK_RWIN,VK_ESCAPE})
        if(GetAsyncKeyState(key)&0x8000){okay=false;break;}
    if(okay){
        Exclusive lock(control);BrushLabMouseBridge::ExecutionState execution{};
        okay=!running&&!BrushLabStageCost::Active()&&BrushLabMouseBridge::ReadExecutionState(execution)&&
            (!execution.owner||execution.owner==thread)&&(!execution.root||execution.root==root)&&
            BrushLabFirstMouseStart::Quiet(BrushLabInputTrace::Status(),BrushLabMouseBridge::GetStatus(),
                                           BrushLabNativeStroke::Status(),execution);
    }
    SetLastError(saved);return okay;
}
bool ReadSavedMouseStart(uint64_t expected,void* panelWindow,SavedMouseStart& out)noexcept{
    const auto saved=GetLastError();out={};const auto panel=static_cast<HWND>(panelWindow);
    const auto root=BrushLabInput::RootOwner(panel);const auto thread=GetCurrentThreadId();
    DWORD panelProcess=0,rootProcess=0;
    bool okay=expected&&panel&&root&&panel!=root&&IsWindow(panel)&&IsWindow(root)&&
        GetWindowThreadProcessId(panel,&panelProcess)==thread&&panelProcess==GetCurrentProcessId()&&
        GetWindowThreadProcessId(root,&rootProcess)==thread&&rootProcess==GetCurrentProcessId()&&
        !GetCapture()&&BrushLabDocumentWindow::CanEnableBrush(root)&&BrushLabTabWindow::CanStartDocumentRoute(root);
    if(okay)for(const int key:{VK_LBUTTON,VK_RBUTTON,VK_MBUTTON,VK_XBUTTON1,VK_XBUTTON2,VK_SHIFT,VK_CONTROL,VK_MENU,VK_LWIN,VK_RWIN,VK_ESCAPE})
        if(GetAsyncKeyState(key)&0x8000){okay=false;break;}
    BrushLabDocumentWindow::CaptureBinding binding{};BrushLabInputTrace::SavedPanelAdmission admission{};
    if(okay){
        Exclusive lock(control);BrushLabMouseBridge::ExecutionState execution{};
        okay=!running&&!BrushLabStageCost::Active()&&BrushLabMouseBridge::ReadExecutionState(execution)&&
            (!execution.owner||execution.owner==thread)&&(!execution.root||execution.root==root)&&
            BrushLabFirstMouseStart::SavedQuiet(expected,BrushLabInputTrace::Status(),BrushLabMouseBridge::GetStatus(),
                                               BrushLabNativeStroke::Status(),execution)&&
            BrushLabInputTrace::ReadSavedPanelAdmission(expected,panel,admission);
    }
#ifdef BRUSHLAB_DOCUMENT_ROUTE_EXPERIMENT
    if(okay)okay=BrushLabDocumentWindow::ReadOwnerCaptureBinding(root,binding)&&
        binding.root==root&&binding.owner==thread&&(!binding.requested||binding.panel==panel);
#else
    binding.panel=panel;binding.root=root;binding.owner=thread;
#endif
    if(okay){
        out={expected,binding.serial,binding.generation,binding.captureSession,
             panel,root,thread,binding.requested};
        out.routePanel=binding.panel;out.sourcePanel=admission.sourcePanel;
        out.entryPanel=admission.entryPanel;out.successor=admission.successor;
    }
    SetLastError(saved);return okay;
}
bool SavedMouseStartCurrent(const SavedMouseStart& expected,void* panelWindow)noexcept{
    const auto saved=GetLastError();SavedMouseStart actual{};
    const bool okay=ReadSavedMouseStart(expected.session,panelWindow,actual)&&
        actual.session==expected.session&&actual.routeSerial==expected.routeSerial&&
        actual.routeGeneration==expected.routeGeneration&&actual.routeCaptureSession==expected.routeCaptureSession&&
        actual.panel==expected.panel&&actual.root==expected.root&&actual.owner==expected.owner&&
        actual.routeRequested==expected.routeRequested&&actual.routePanel==expected.routePanel&&
        actual.successor==expected.successor&&BrushLabPanelLifetime::Same(actual.sourcePanel,expected.sourcePanel)&&
        BrushLabPanelLifetime::Same(actual.entryPanel,expected.entryPanel);
    SetLastError(saved);return okay;
}
bool SetMouseBridge(bool on,void* panelWindow)noexcept{
    Exclusive lock(control);HMODULE pinnedMain=nullptr;
    if(on&&(running||BrushLabStageCost::Active())){Log(L"mouse_bridge_rejected_busy");return false;}
    const auto input=BrushLabInputTrace::Status();if(on&&!BrushLabMouseBridge::Enabled()&&(input.canvasArchiveActive||(input.phase>=BrushLabInputTrace::Phase::Preparing&&input.phase<=BrushLabInputTrace::Phase::Draining))){
        wchar_t line[160]{};swprintf_s(line,L"mouse_bridge_rejected_input_busy phase=%u archive=%u",unsigned(input.phase),unsigned(input.canvasArchiveActive));Log(line);
        return false;
    }
    if(on&&(!InstallOnce()||!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,reinterpret_cast<LPCWSTR>(coreBridgeActive?mainBase:(mainBase+BrushLabR67EventProfile::HookEvent)),&pinnedMain)||reinterpret_cast<uintptr_t>(pinnedMain)!=mainBase||!BrushLabNativeStroke::Install(hostBase)||!(coreBridgeActive?BrushLabMouseBridge::InstallWithBridge(hostBase,mainBase,coreBridge):BrushLabMouseBridge::Install(hostBase,mainBase)))){
        Message(L"真实输入入口检查未通过，保持原生路径。");Log(L"mouse_bridge_install_rejected");return false;
    }
    if(on&&BrushLabMouseBridge::Enabled())return true;
    bool ok=false;
    if(on){
        BrushLabMouseBridge::SetStrokeFlushCallback([]()noexcept{
            BrushLabVramHost::FlushPendingStrokeComposite();
            if(BrushLabVramHost::HasDirtyTiles())BrushLabVramHost::FlushAllKeepResident();
        });
        BrushLabMouseBridge::SetCatchupBurstPaceCallback(&HandleMouseCatchupBurstPace);
        BrushLabMouseBridge::SetBrushActivityQueryCallback([]()noexcept->uint64_t{
            return BrushLabNativeStroke::ConsumeCount();
        });
        activeToolOwnerThread.store(GetCurrentThreadId(),std::memory_order_release);
        BrushLabActiveTool::RefreshOnOwnerThread(hostBase);
        BrushLabMouseBridge::SetActiveToolBrushQueryCallback([]()noexcept->bool{
            return BrushLabActiveTool::RefreshOnOwnerThread(hostBase);
        });
        BrushLabInputTrace::SetGuideToolAllowedCallback([]()noexcept->bool{
            return BrushLabActiveTool::CachedIsBrush();
        });
        BrushLabInputTrace::SetVramSyncQuery([]()noexcept->BrushLabInputTrace::VramSyncState{
            return {BrushLabVramHost::HasDirtyTiles(),BrushLabVramHost::LastFlushQpc(),
                    BrushLabTip::CurrentScreenDiameterPx()};
        });
        BrushLabInputTrace::SetPenStrokeEndCallback([]()noexcept{
            BrushLabVramHost::FlushPendingStrokeComposite();
            if(BrushLabVramHost::HasDirtyTiles())BrushLabVramHost::FlushAllKeepResident();
        });
        BrushLabInputTrace::Configuration config{};
        if(!InputConfiguration(panelWindow,config)){Log(L"mouse_bridge_rejected_config");return false;}
        // Persistent sessions use LiveCanvasGuide's GuideFeed rather than legacy CanvasMouseArchive.
        // Keeping canvasArchive off avoids mid-stroke OutsideCanvas archive closes latching
        // open_stroke=true and permanently locking SavedQuiet re-enable after stop.
        config.continuous=true;config.durationMs=0;config.canvasArchive=false;config.persistentSession=true;
        config.savedReleaseMessage=BrushLabPanel::SavedReleaseMessage();
        ok=BrushLabMouseBridge::SetEnabled(true,static_cast<HWND>(panelWindow),outputDirectory,true);
        if(!ok){
            BrushLabMouseBridge::ExecutionState exec{};
            const bool hasExec=BrushLabMouseBridge::ReadExecutionState(exec);
            const auto br=BrushLabMouseBridge::GetStatus();
            wchar_t line[240]{};
            swprintf_s(line,L"mouse_bridge_rejected_bridge_enable in_cb=%u depth=%u cb=%u save_pending=%u failed=%u reason=%u",
                unsigned(BrushLabMouseBridge::InNativeCallback()),hasExec?exec.consumeDepth:0u,hasExec?exec.callbackDepth:0u,
                unsigned(br.savePending),unsigned(br.failed),br.reason);
            Log(line);
        }
        if(ok&&!BrushLabInputTrace::Start(config)){
            const auto tr=BrushLabInputTrace::Status();
            wchar_t line[180]{};
            swprintf_s(line,L"mouse_bridge_rejected_trace_start phase=%u session=%llu error=%lu",
                unsigned(tr.phase),static_cast<unsigned long long>(tr.session),tr.error);
            Log(line);
            BrushLabMouseBridge::SetEnabled(false,nullptr,outputDirectory);ok=false;
        }
        if(ok&&BrushLabStylusBridge::Install(hostBase)){
            BrushLabStylusBridge::SetActiveToolBrushQueryCallback([]()noexcept->bool{
                return BrushLabActiveTool::RefreshOnOwnerThread(hostBase);
            });
            BrushLabStylusBridge::SetStrokeFlushCallback([]()noexcept{
                BrushLabVramHost::FlushPendingStrokeComposite();
                if(BrushLabVramHost::HasDirtyTiles())BrushLabVramHost::FlushAllKeepResident();
            });
            BrushLabStylusBridge::SetCatchupBurstPaceCallback(&HandleMouseCatchupBurstPace);
            BrushLabStylusBridge::SetGuideCallbacks(
                &BrushLabInputTrace::PushExternalPenGuideEvent,
                &BrushLabInputTrace::ObserveExternalPenGuideProgress,
                [](uint64_t upToQpc)noexcept{BrushLabInputTrace::ObserveGuideAbort(0,upToQpc);});
            BrushLabInputTrace::SetGuideSuppressMouseCallback(&BrushLabStylusBridge::IsStylusMouseSuppressed);
            BrushLabInputTrace::SetExternalPenActiveCallback(&BrushLabStylusBridge::IsStylusInContact);
            BrushLabNativeStroke::SetStrokeTickCallback(&BrushLabStylusBridge::PollWintabDrainOnOwnerThread);
            BrushLabVramHost::SetDabPollCallback(&BrushLabStylusBridge::PollWintabDrainOnOwnerThread);
            BrushLabStylusBridge::SetEnabled(true,config.owner,config.root,config.panel);
        }
#if defined(BRUSHLAB_OPT_IN_MOVE_COST)
        if(ok&&Drawing::mode.load(std::memory_order_acquire)){
            const auto active=BrushLabNativeStroke::Status();
            if(active.enabled)BrushCostNext::Start(active.generation,active.owner);
        }
#endif
    }else{
        BrushLabInputTrace::SetGuideSuppressMouseCallback(nullptr);
        BrushLabInputTrace::SetExternalPenActiveCallback(nullptr);
        BrushLabStylusBridge::SetEnabled(false,0,nullptr,nullptr);
        BrushLabNativeStroke::SetStrokeTickCallback(nullptr);
        BrushLabVramHost::SetDabPollCallback(nullptr);
        ok=BrushLabMouseBridge::RequestDisable();
    }
    if(ok){++controlRevision;SyncPassiveTelemetryState();Message(on?L"持续鼠标路径正在准备，无需启动15秒记录；可绘制多笔，松键后按序完成。":(BrushLabMouseBridge::Enabled()?L"正在完成当前笔划，完成后自动停用；请正常松键。":L"鼠标路径已停用，正在保存有界诊断。"));Log(on?L"mouse_bridge_enabled continuous_mouse_only reclaim_acknowledged no_system_replay":L"mouse_bridge_disable_requested");}
    return ok;
}
bool PrepareMouseBridgeForDeferredEnable(void* panelWindow)noexcept{
    Exclusive lock(control);HMODULE pinnedMain=nullptr;
    if(running||BrushLabStageCost::Active()){Log(L"mouse_bridge_deferred_prep_rejected busy");return false;}
    const auto input=BrushLabInputTrace::Status();
    if(input.canvasArchiveActive||(!input.continuous&&input.phase>=BrushLabInputTrace::Phase::Preparing&&input.phase<=BrushLabInputTrace::Phase::Draining)){
        wchar_t line[160]{};swprintf_s(line,L"mouse_bridge_deferred_prep_rejected input_busy phase=%u archive=%u",unsigned(input.phase),unsigned(input.canvasArchiveActive));Log(line);
        return false;
    }
    if(!InstallOnce()||!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,reinterpret_cast<LPCWSTR>(coreBridgeActive?mainBase:(mainBase+BrushLabR67EventProfile::HookEvent)),&pinnedMain)||reinterpret_cast<uintptr_t>(pinnedMain)!=mainBase||!BrushLabNativeStroke::Install(hostBase)||!(coreBridgeActive?BrushLabMouseBridge::InstallWithBridge(hostBase,mainBase,coreBridge):BrushLabMouseBridge::Install(hostBase,mainBase))){
        Log(L"mouse_bridge_deferred_prep_rejected install");return false;
    }
    const auto panel=static_cast<HWND>(panelWindow);
    if(!panel||!IsWindow(panel)||!BrushLabDocumentWindow::CanEnableBrush(BrushLabInput::RootOwner(panel))){
        Log(L"mouse_bridge_deferred_prep_rejected window_or_doc");return false;
    }
    BrushLabInputTrace::Configuration config{};
    if(!InputConfiguration(panelWindow,config)){Log(L"mouse_bridge_deferred_prep_rejected config");return false;}
    return true;
}
bool IsMouseBridgeInsideCallback()noexcept{
    return BrushLabMouseBridge::InNativeCallback();
}
void ReportDeferredMouseBridge(const wchar_t* action,unsigned detail)noexcept{
    wchar_t line[200]{};swprintf_s(line,L"deferred_mouse_bridge %s detail=%u",action?action:L"unknown",detail);Log(line);
}
bool SetGuideVisible(bool visible)noexcept{
    BrushLabInputTrace::SetGuideVisible(visible);
    return true;
}
bool GuideVisible()noexcept{
    return BrushLabInputTrace::GuideVisible();
}
void ReportNextMouseSession(unsigned long long session,const wchar_t* action,unsigned detail)noexcept{
    wchar_t line[200]{};swprintf_s(line,L"next_mouse_session %llu %s %u",session,action,detail);Log(line);
}
void ReportSavedMouseStart(const SavedMouseStart& before,const SavedMouseStart& ready,
                          bool refreshed,bool committed) noexcept {
    const auto saved=GetLastError();BrushLabDocumentWindow::CaptureBinding current{};
    const bool observed=BrushLabDocumentWindow::ReadOwnerCaptureBinding(ready.root,current);
    wchar_t line[1024]{};
    swprintf_s(line,L"saved_mouse_start expected=%llu branch=%s start_returned=%u old=%llu,%llu,%llu,%u ready=%llu,%llu,%llu,%u observed=%u current=%llu,%llu,%llu,%u panel=%llu root=%llu owner=%lu route_panel=%llu current_route_panel=%llu source_panel=%llu source_generation=%llu entry_generation=%llu root_generation=%llu successor=%u",
        before.session,refreshed?L"refresh":L"reuse",unsigned(committed),
        before.routeSerial,before.routeGeneration,before.routeCaptureSession,unsigned(before.routeRequested),
        ready.routeSerial,ready.routeGeneration,ready.routeCaptureSession,unsigned(ready.routeRequested),unsigned(observed),
        current.serial,current.generation,current.captureSession,unsigned(current.requested),
        static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(ready.panel)),
        static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(ready.root)),ready.owner,
        static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(ready.routePanel)),
        static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(current.panel)),
        static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(ready.sourcePanel.panel)),
        ready.sourcePanel.panelEpoch,ready.entryPanel.panelEpoch,ready.entryPanel.rootEpoch,unsigned(ready.successor));
    Log(line);SetLastError(saved);
}
bool SavedWorkerReturned(unsigned long long session,void* panelWindow)noexcept{
    return BrushLabInputTrace::SavedWorkerReturned(session,static_cast<HWND>(panelWindow));
}
bool StartNextMouseSession(unsigned long long previous,void* panelWindow)noexcept{
    // A new explicit panel session has fresh bindings. Never submit the prior
    // stroke's unconfirmed UP or recover points from the gap between sessions.
    const auto br=BrushLabMouseBridge::GetStatus();
    if(!previous||!br.failed||br.reason!=4||br.lastStop.reason!=4||!br.lastStop.sourceKnown||
       br.lastStop.sourceSession!=previous||br.boundaryStopped||br.enabled||br.bound||br.pendingStop||
       br.saveFailed||br.savePending||br.recordsTruncated||br.lastStop.sourceOverflow||br.lastStop.sourceError){
        ReportNextMouseSession(previous,L"bridge-state");return false;
    }
    const auto input=BrushLabInputTrace::Status();
    if(input.session!=previous||!input.canvasArchivePoints||br.lastStop.confirmedUps||
       br.lastStop.returnedInputs!=input.canvasArchivePoints-1){ReportNextMouseSession(previous,L"returned-prefix");return false;}
    const wchar_t* why=L"source";
    if(!BrushLabInputTrace::SameReleasedCanvas(previous,static_cast<HWND>(panelWindow),&why)){
        ReportNextMouseSession(previous,why);return false;
    }
    const bool started=SetMouseBridge(true,panelWindow);
    ReportNextMouseSession(previous,started?L"started":L"public-start-refused");
    if(started)Log(L"mouse_new_session_after_saved_up no_previous_input_forwarded");
    return started;
}
void StopInputTrace()noexcept{if(!BrushLabMouseBridge::Enabled()){BrushLabInputTrace::StopCanvasArchive();BrushLabInputTrace::Stop();}}
void DisableAll()noexcept{BrushLabLiquify::SetEnabled(false);BrushLabStylusBridge::SetEnabled(false,0,nullptr,nullptr);BrushLabNativeStroke::SetStrokeTickCallback(nullptr);BrushLabVramHost::SetDabPollCallback(nullptr);BrushLabDocumentWindow::Cancel();BrushLabTabWindow::Cancel();BrushLabMouseBridge::SetEnabled(false,nullptr,outputDirectory);BrushLabInputTrace::Stop();SetTipCursor(false,nullptr);{Exclusive lock(control);BrushLabStageCost::Stop();PollDrawingCost();}SetRegionTail(false);SetVramHost(false);SetOwnedCpu(false);Cost::mode=false;SetDrawingOptimization(false);SetPreviewQueueOptimization(false);SetDragOptimization(false);SetPacing(false);SetOptimization(false);Disable();}
void CancelAutomaticOptimization()noexcept{
    // A cancelled comparison must not leave an optimization it enabled from OFF
    // behind, nor re-enable a mode the user stopped. Explicit user changes win.
    CancelAutomaticMode();
}
void Disable() noexcept {
    Exclusive lock(control);CancelAutomaticOptimization();enabled=false;++controlRevision;stopRequested=true;
    if(activeEpoch.exchange(0,std::memory_order_seq_cst))stopRequestedQpc=Qpc();
    if(stopEvent)SetEvent(stopEvent);Message(running?L"观察已停用；正在排空并保存本次测试。":L"观察已停用；优化由独立开关控制。");
}
bool StartCapture(bool compare,bool dragCompare,bool previewCompare) noexcept {
    const auto input=BrushLabInputTrace::Status();if(input.canvasArchiveActive||(input.phase>=BrushLabInputTrace::Phase::Preparing&&input.phase<=BrushLabInputTrace::Phase::Draining))return false;
    Exclusive lock(control);if(BrushLabStageCost::Active()||(!enabled.load()&&!optimizationEpoch.load()&&!pacingEpoch.load()&&!dragEpoch.load()&&!previewEpoch.load()&&!Drawing::mode.load())||!installed||running)return false;
    if(compare&&!dragCompare&&!previewCompare&&!EnsurePacingHost())return false;
    if(compare&&previewCompare){const auto thread=GetCurrentThreadId();if(previewOwner.load()&&previewOwner.load()!=thread)return false;previewOwner=thread;}
    if(workerHandle){CloseHandle(workerHandle);workerHandle=nullptr;}
    if(writers.load(std::memory_order_seq_cst)){Message(L"仍有原调用正在返回；暂不能开始。");return false;}
    ResetEvent(stopEvent);stopRequested=false;running=true;compareRequested=compare;compareDrag=compare&&dragCompare&&!previewCompare;comparePreview=compare&&previewCompare;captureControlRevision=controlRevision;captureTargetRevision=ComparisonUserRevision();captureInitialOptimization=optimizationEpoch.load()!=0;captureInitialPacing=pacingEpoch.load()!=0;captureInitialDrag=dragEpoch.load()!=0;captureInitialPreview=previewEpoch.load()!=0;Message(L"正在准备 45 秒测试。");
    workerHandle=CreateThread(nullptr,0,CaptureWorker,nullptr,0,nullptr);
    if(!workerHandle){running=false;Message(L"无法创建有界测试线程。");return false;}return true;
}
void StopCapture() noexcept {
    Exclusive lock(control);CancelAutomaticOptimization();++controlRevision;stopRequested=true;if(activeEpoch.exchange(0,std::memory_order_seq_cst))stopRequestedQpc=Qpc();
    if(stopEvent)SetEvent(stopEvent);if(running)Message(L"测试已停止；正在排空并保存。");
}
Snapshot Status() noexcept {
    LoadPersistentGen3SettingsOnce();
    Exclusive lock(control);PollDrawingCost();BrushLabMouseBridge::PollControl();Snapshot s{};
    GpuPreparation::CopyStatus(s);
    const auto bridge=BrushLabMouseBridge::GetStatus();s.mouseBridgeEnabled=bridge.enabled;s.mouseBridgeBound=bridge.bound;s.mouseBridgeFailed=bridge.failed;s.mouseBridgeReason=bridge.reason;s.mouseBridgePendingStop=bridge.pendingStop;
    s.mouseBridgeSavePending=bridge.savePending;s.mouseBridgeSaveFailed=bridge.saveFailed;
    s.guideVisible=BrushLabInputTrace::GuideVisible();
    s.mouseBridgeMatched=bridge.matched;s.mouseBridgeAdded=bridge.added;s.mouseBridgeCompleted=bridge.completed;s.mouseBridgeUps=bridge.upCompleted;
    s.confirmedMouseRelease=bridge.confirmedRelease;
    s.releaseWindowReturnQpc=BrushLabInputTrace::ReleaseReturnQpc(bridge.confirmedRelease.session,
                                                                 bridge.confirmedRelease.upSequence);
    const auto tip=BrushLabTip::GetStatus();s.tipEnabled=tip.enabled;s.tipReady=tip.ready;s.tipReplaced=tip.replaced;s.tipBuilds=tip.builds;s.tipFailures=tip.failures;s.tipWidth=tip.width;s.tipHeight=tip.height;
    const auto input=BrushLabInputTrace::Status();s.inputPhase=static_cast<unsigned>(input.phase);s.inputSeconds=input.remaining;s.inputError=input.error;s.inputContinuous=input.continuous;s.inputEvidenceTruncated=input.evidenceTruncated;s.inputDiagnosticTruncated=input.diagnosticTruncated;s.inputReleased=input.released;s.inputBuffered=input.buffered;
    s.inputSession=input.session;s.canvasArchiveRequested=input.canvasArchiveRequested;s.canvasArchiveArmed=input.canvasArchiveArmed;
    s.canvasArchiveActive=input.canvasArchiveActive;s.canvasArchiveSaved=input.canvasArchiveSaved;
    s.canvasArchiveOpenStroke=input.canvasArchiveOpenStroke;
    s.canvasArchivePoints=input.canvasArchivePoints;s.canvasArchiveStrokes=input.canvasArchiveStrokes;
    s.canvasArchiveStopReason=input.canvasArchiveStopReason;
    if(bridge.failed&&bridge.lastStop.reason==bridge.reason&&input.session&&bridge.lastStop.sourceSession==input.session){
        s.currentStopKnown=true;s.stopReturnedInputs=bridge.lastStop.returnedInputs;s.stopConfirmedUps=bridge.lastStop.confirmedUps;
    }
    if(bridge.boundaryStopped){
        using Cause=BrushLabInputTrace::BoundaryCause;
        const wchar_t* reason=L"观察到上下文边界，未处理输入已保留待保存";
        switch(static_cast<Cause>(bridge.boundaryCause)){
        case Cause::Keyboard:reason=L"检测到键盘操作边界";break;
        case Cause::Command:reason=L"检测到命令操作边界";break;
        case Cause::Cancel:reason=L"检测到取消操作边界";break;
        case Cause::Capture:case Cause::Pointer:reason=L"检测到输入捕获变更";break;
        case Cause::Focus:case Cause::SourceForegroundLost:reason=L"检测到焦点或前台操作边界";break;
        case Cause::Geometry:reason=L"检测到主窗口布局操作边界";break;
        case Cause::Lifetime:reason=L"检测到主窗口关闭边界";break;
        case Cause::SourceScopeLeft:reason=L"鼠标离开记录范围";break;
        case Cause::SourceCaptureFailure:reason=L"输入采集失败";break;
        case Cause::SourceDeadline:reason=L"输入采集时限结束";break;
        default:break;
        }
        wcscpy_s(s.mouseBridgeStopReason,reason);
    }else if(bridge.failed&&bridge.reason==33)wcscpy_s(s.mouseBridgeStopReason,L"待处理记录含不支持的输入或控制边界");
    s.inputEarly=input.early;s.inputRemoved=input.removed;s.inputDispatched=input.dispatched;s.inputPen=input.penSamples;s.inputOverflow=input.overflow;s.inputResources=input.cursorResources;
    s.drawingCostActive=BrushLabStageCost::Active();if(s.drawingCostActive){auto cost=BrushLabStageCost::current.load();const auto now=BrushLabStageCost::Now();s.drawingCostSeconds=now<cost->deadline?unsigned((cost->deadline-now+cost->frequency-1)/cost->frequency):0;}
    s.enabled=enabled.load();s.capturing=running;s.completedCaptures=completed;s.optimizationEnabled=optimizationEpoch.load()!=0;s.attemptedInvalidations=attemptedInvalidations.load();s.forwardedInvalidations=forwardedInvalidations.load();s.suppressedInvalidations=suppressedInvalidations.load();s.pacingEnabled=pacingEpoch.load()!=0;s.deferredInvalidations=deferredInvalidations.load();s.flushedInvalidationCalls=flushedInvalidationCalls.load();s.pendingInvalidations=pendingInvalidations.load();s.maxPendingAgeMicroseconds=pacingFrequency>0?maxPendingAgeTicks.load()*1000000/uint64_t(pacingFrequency):0;
    Drawing::Flush();s.drawingOptimizationEnabled=Drawing::mode.load();s.drawingCalls=Drawing::calls.load();s.drawingCandidates=Drawing::candidates.load();s.drawingAccepted=Drawing::accepted.load();s.drawingResidentPixels=Drawing::resident.load();s.drawingNativeSamples=Drawing::native.load();
    s.drawingLookupRows=Drawing::lookupRows.load();s.drawingLookupSpanPixels=Drawing::lookupSpanPixels.load();
    s.paperStepRows=Drawing::paperStepRows.load();s.paperStepPixels=Drawing::paperStepPixels.load();s.deferredZeroPixels=Drawing::deferredZeroPixels.load();
    const auto tail=BrushLabRegionTail::GetStatus();s.regionTailEnabled=tail.enabled;s.regionTailAttempts=tail.tailAttempts;s.regionTailAccepted=tail.tailAdmitted;s.regionTailRefused=tail.tailRefused;
    s.vramMipmapMode=BrushLabVramHost::GetTipSamplingMode();
    s.vramMipmapEnabled=(s.vramMipmapMode!=0u);
    s.naturalMediaMode=BrushLabVramHost::GetNaturalMediaMode();
    s.predictiveStrokeEnabled=BrushLabGuide::GlobalPredictiveCapEnabled();
    s.overflowHudEnabled=BrushLabOutlineBus::OverflowHudEnabled();
    s.autoSpacingEnabled=BrushLabStylusBridge::AutoSpacingEnabled();
    s.vramHostEnabled=BrushLabVramHost::Enabled();
    s.liquifyEnabled=BrushLabLiquify::Enabled();
    if(auto owned=OwnedBridge::state.load()){s.ownedCpuEnabled=owned->active.load();s.ownedCpuCalls=owned->counts.calls.load();s.ownedCpuAccepted=owned->counts.cpuSucceeded.load();s.ownedCpuPixels=owned->counts.cpuPixels.load();s.ownedCpuSnapshots=owned->Captured();
        const auto padded=owned->PaddedStats();s.retryAttempts=padded.retries;s.retryHits=padded.retryHits;s.retryRecoveredPixels=padded.recoveredPixels;
        const auto ink=owned->SmallInkStatus();
        s.inkSampleCanArm=BrushLabInkStatus::CanArm(ink);
        BrushLabInkStatus::Describe(ink,s.inkSampleStatus);}
    s.dragOptimizationEnabled=dragEpoch.load()!=0;s.dragEligibleInvalidations=dragEligibleInvalidations.load();s.dragEqualInvalidations=dragEqualInvalidations.load();s.dragForwardedInvalidations=dragForwardedInvalidations.load();s.dragSuppressedInvalidations=dragSuppressedInvalidations.load();
    s.costObservationEnabled=Cost::mode.load();s.previewQueueOptimizationEnabled=previewEpoch.load()!=0;s.previewEnqueues=previewEnqueues.load();s.previewNativeStarts=previewNativeStarts.load();s.previewCancels=previewCancels.load();s.previewDeferredStarts=previewDeferredStarts.load();s.previewQueueFlushes=previewQueueFlushes.load();
    if(activeEpoch.load()){const auto left=captureDeadline-Qpc();s.secondsRemaining=left>0?unsigned((left+captureFrequency-1)/captureFrequency):0;}
    wcscpy_s(s.message,message);if(pacingFault.load())wcscpy_s(s.message,L"展示节拍已因区域提交失败自动关闭；待提交区域保留，不能作性能验收。");wcscpy_s(s.outputDirectory,outputDirectory);return s;
}
}

