#pragma once
#include "PanelLifetime.h"
#include <windows.h>
#include <cstdint>
#include "WindowPositionEvidence.h"
namespace BrushLabInput {struct Packet;}

namespace BrushLabInputTrace {
enum class Phase:unsigned {Idle,Preparing,Recording,Draining,Saved,Failed};
// Observed owner/source boundaries, never document/tool generation identities.
enum class BoundaryOrigin:unsigned {None=0,Removed=1,Dispatch=2,SendMessage=3,SendMessageTimeout=4,SendNotifyMessage=5,CallWindowProc=6,DefWindowProc=7,LifecycleApi=8,Source=9};
enum class BoundaryCause:unsigned {None=0,Keyboard=1,Command=2,Cancel=3,Capture=4,Focus=5,Geometry=6,Lifetime=7,Pointer=8,SourceForegroundLost=9,SourceScopeLeft=10,SourceCaptureFailure=11,SourceDeadline=12};
struct BoundaryInfo {
    BoundaryOrigin origin=BoundaryOrigin::None;BoundaryCause cause=BoundaryCause::None;
    UINT message=0;HWND window=nullptr;WPARAM wParam=0;LPARAM lParam=0;
    uint64_t qpc=0,epoch=0,published=0,released=0;
    BrushLabWindowPositionEvidence::Value windowPosition{};
};
using BoundaryPolicy=bool(*)(const BoundaryInfo&)noexcept;
struct Configuration {
    HWND root=nullptr,panel=nullptr;DWORD owner=0,durationMs=15000;
    bool continuous=false;
    bool persistentSession=false;
    RECT rootScreen{},panelScreen{};
    uint64_t creation=0;
    wchar_t output[1024]{};char dllSha[65]{};
    bool canvasArchive=false;
    UINT savedReleaseMessage=0;
    BrushLabPanelLifetime::Token panelLifetime{};
};
struct Snapshot {
    Phase phase=Phase::Idle;unsigned remaining=0;
    uint64_t session=0,early=0,removed=0,dispatched=0,penSamples=0,overflow=0,cursorResources=0;
    uint64_t tipDisplayReplaced=0,tipModeChanges=0;
    bool tipModeInitial=false,tipModeLastObserved=false;
    // diagnosticTruncated excludes the separately reported source prefix mirror.
    bool continuous=false,evidenceTruncated=false,diagnosticTruncated=false,fenced=false;
    uint64_t released=0,buffered=0;
    uint64_t sourceJournalOverflow=0;
    BoundaryInfo boundary{};
    DWORD error=0;wchar_t output[1300]{};
    bool canvasArchiveRequested=false,canvasArchiveArmed=false,canvasArchiveActive=false,canvasArchiveSaved=false;
    bool canvasArchiveOpenStroke=false;
    uint64_t canvasArchiveStrokes=0,canvasArchivePoints=0;
    unsigned canvasArchiveStopReason=0;
};
struct DispatchToken {void* session=nullptr;uint64_t id=0;MSG message{};int64_t began=0;uint64_t scope=0;unsigned depth=0;DWORD thread=0;};
struct MouseRead {
    MouseRead()=default;MouseRead(const MouseRead&)=delete;MouseRead& operator=(const MouseRead&)=delete;
    void* opaque=nullptr;uint64_t session=0,begin=0,published=0,overflow=0,dispatchExtra=0,contextEpoch=0;
    bool sealed=false;MSG dispatch{};unsigned depth=0;DWORD owner=0;int64_t dispatchQpc=0;
    uint64_t dispatchScope=0;
};
bool Start(const Configuration&)noexcept;
void Stop()noexcept;
void KeepCanvasArchiveAfterRefusal(uint64_t sourceUpSequence,HWND releasedCaptureWindow)noexcept;
void FinishCanvasArchiveHeldGesture(uint64_t session,uint64_t downSequence,HWND canvas,HWND capture,
                                    const POINT* initialHeld=nullptr)noexcept;
void EndCanvasArchiveReleaseScope(uint64_t sourceUpSequence)noexcept;
void StopCanvasArchive()noexcept;
void ObserveGuideRelease(uint64_t session,HWND canvas,uint64_t downQpc,uint64_t upQpc)noexcept;
void ObserveGuideProgress(uint64_t session,HWND canvas,uint64_t downQpc,uint64_t committedQpc,bool released)noexcept;
void ObserveGuideAbort(uint64_t session,uint64_t upToQpc=0)noexcept;
// Owner-thread external stylus guide feed (used by Wintab anti-overflow drainer to drive
// LiveCanvasGuide's pressure-aware / eraser DComp preview identically to TabletPC).
void PushExternalPenGuideEvent(HWND canvas,LONG screenX,LONG screenY,UINT mappedMessage,
                               uint16_t pressure,uint8_t flags,uint64_t qpc)noexcept;
void ObserveExternalPenGuideProgress(HWND canvas,uint64_t downQpc,uint64_t committedQpc,bool released)noexcept;
struct VramSyncState {
    bool hasDirtyTiles=false;
    uint64_t lastFlushQpc=0;
    unsigned screenBrushDiameterPx=0;
};
using VramSyncQueryFn=VramSyncState(*)()noexcept;
void SetVramSyncQuery(VramSyncQueryFn fn)noexcept;
using PenStrokeEndFn=void(*)()noexcept;
void SetPenStrokeEndCallback(PenStrokeEndFn fn)noexcept;
using GuideToolAllowedFn=bool(*)()noexcept;
void SetGuideToolAllowedCallback(GuideToolAllowedFn fn)noexcept;
using GuideSuppressMouseFn=bool(*)(uint64_t nowQpc)noexcept;
void SetGuideSuppressMouseCallback(GuideSuppressMouseFn fn)noexcept;
using ExternalPenActiveFn=bool(*)()noexcept;
void SetExternalPenActiveCallback(ExternalPenActiveFn fn)noexcept;
bool HasActivePenStroke()noexcept;
bool IsStylusMouseSuppressed(uint64_t nowQpc=0)noexcept;
void SetGuideVisible(bool visible)noexcept;
bool GuideVisible()noexcept;
bool Active()noexcept;
Snapshot Status()noexcept;
// Owner-only live collector identity under a borrower lease. Zero means the
// current continuous source is not ready; never substitute a cached thread ID.
DWORD CollectorThreadId()noexcept;
// Owner-only immutable source lookup for exact left DOWN/UP. Requires the live
// same session and existing root/owner guards. UP raw has no target HWND; caller
// must also retain its known canvas binding. No consume/ACK/native completion.
// MOVE button state and Alt are not representable in the raw/MSG pair: reject.
bool RecordedMouseMatches(uint64_t session,uint64_t sequence,const MSG&)noexcept;
// Owner-only query of a completed, saved stroke. No input is consumed or forwarded.
bool SavedWorkerReturned(uint64_t session,HWND panel)noexcept;
// Owner-only query of an exact retained session, even after latest advances.
// Saved alone is insufficient: its original worker handle must be signalled.
// No input consumption, acknowledgement, or native completion is inferred.
bool RetainedSavedWorkerReturned(uint64_t session,HWND panel)noexcept;
// Retained proof of source detach, returned borrowers and actual collector exit
// with successful unhook. Read requires the exact trace worker to have exited.
// observedQpc is verification time, not the collector's exact exit timestamp.
struct CaptureEnd {
    uint64_t session=0,creation=0,root=0,observedQpc=0;
    DWORD owner=0,collector=0;
    bool threadJoined=false,unhookSucceeded=false,borrowersDrained=false;
};
bool ReadCaptureEnd(uint64_t session,uint64_t creation,HWND root,CaptureEnd&)noexcept;
// Independent generic collector end, for both passive and continuous sources.
// It does not relax or replace the continuous-only CaptureEnd contract.
struct CollectorTermination {
    uint64_t session{},creation{},root{},observedQpc{};
    DWORD owner{},collector{};
    bool continuous{},threadJoined{},unhookSucceeded{},borrowersDrained{};
};
struct SavedPanelAdmission {
    uint64_t session{};
    BrushLabPanelLifetime::Token sourcePanel{},entryPanel{};
    CollectorTermination collector{};
    bool successor{};
};
// Owner-only latest Saved query. Old config/receipt remain unchanged. A new
// panel needs its own live generation, the old panel's verified terminal and
// complete generic collector end in addition to the real trace-worker exit.
bool ReadSavedPanelAdmission(uint64_t expectedSession,HWND entryPanel,SavedPanelAdmission&)noexcept;
bool SameReleasedCanvas(uint64_t session,HWND panel,const wchar_t** reason=nullptr)noexcept;
// Registered before continuous capture; policy only grants narrow expected
// owner-message exceptions. It must not stop capture, allocate, or perform IO.
void SetBoundaryPolicy(BoundaryPolicy)noexcept;
bool ObserveBoundary(HWND,UINT,WPARAM,LPARAM,BoundaryOrigin)noexcept;
void ObserveDetachedDispatch(const MSG*)noexcept;
void Removed(const MSG*)noexcept;
DispatchToken Begin(const MSG*)noexcept;
void End(DispatchToken&,bool completed,LRESULT result)noexcept;
void Cursor(HCURSOR,uint32_t caller)noexcept;
// Owner-thread notifications: mode intent is distinct from an actual admitted
// native bitmap replacement. They never consume or manufacture input samples.
void TipState(bool enabled)noexcept;
void TipDisplayReplaced()noexcept;
// Owner-only bounded immutable mouse prefix. A lease holds the same borrower
// barrier as Dispatch until explicitly released, including after Stop(). This
// is input storage lifetime, NOT permission to call native drawing after scope.
bool BeginMouseRead(HWND exactCanvas,MouseRead&)noexcept;
bool CurrentDispatch(MSG&,uint64_t& extraInfo,unsigned& depth)noexcept;
bool ReadMouse(const MouseRead&,uint64_t index,BrushLabInput::Packet&)noexcept;
// Owner acknowledgement of a completely handled exclusive prefix. It never
// infers completion from reads. Physical reclaim waits for EVERY mouse lease.
bool AckMouse(const MouseRead&,uint64_t before)noexcept;
// Called after the real UP returned and its source was acknowledged. Only the
// matching outermost window dispatch can subsequently publish a return time.
void TrackReleaseReturn(const MouseRead&,uint64_t upSequence)noexcept;
uint64_t ReleaseReturnQpc(uint64_t session,uint64_t upSequence)noexcept;
void EndMouseRead(MouseRead&)noexcept;
bool IsPromotedMouse(uint64_t extraInfo)noexcept;

#ifdef BRUSHLAB_TRACE_TESTS
struct TestAccess {
    static bool BeginSession(const Configuration&,size_t mouseCapacity=0,size_t evidenceCapacity=0);
    static void Detach();
    static bool Drained();
    static unsigned InspectHost(unsigned kind);
    static bool AppendMouse(BrushLabInput::Packet);
    static uint64_t MouseBegin();
    static bool ContinuesAt(uint64_t elapsedMs);
    static bool WriteMouseEvidence();
    static bool WriteMouseSuffix();
    static bool SaveSession();
    static void SourceBoundary(BrushLabInput::Packet);
    static void Finish();
};
#endif
}
