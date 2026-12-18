#pragma once
#include <windows.h>
#include <cstdint>
struct CspModBrushBridgeV1;
namespace BrushLabMouseBridge {
struct StopSummary {
    unsigned reason=0,sourcePhase=0;
    DWORD sourceError=0;
    bool sourceKnown=false;
    uint64_t sourceSession=0,confirmedThrough=0,returnedInputs=0,confirmedUps=0;
    uint64_t sourceReleased=0,retainedRecords=0,sourceOverflow=0;
};
// One owner-observed stroke. A source DOWN can precede its owner callback;
// consumers must match the expected session, canvas and both source sequences.
struct ConfirmedRelease {
    uint64_t session=0;
    HWND canvas=nullptr;
    uint64_t downSequence=0,upSequence=0;
};
struct Status {
    bool enabled=false,bound=false,failed=false,pendingStop=false,drainCompleted=false,recordsTruncated=false,saveFailed=false,savePending=false;
    unsigned reason=0;
    bool boundaryStopped=false;
    unsigned boundaryOrigin=0,boundaryCause=0,boundaryMessage=0;
    uint64_t expectedCaptureReleases=0;
    uint64_t nativeOnlyAttempted=0,nativeOnlyCompleted=0,nativeOnlyTimeAdjusted=0,nativeOnlyDrops=0;
    bool earlyEscapeObserved=false,earlyEscapeWaiting=false,earlyEscapeTimedOut=false;
    unsigned earlyEscapeExitReason=0;
    uint64_t earlyEscapeQpc=0,earlyEscapeFloor=0,earlyEscapeNext=0,earlyEscapePublished=0,earlyEscapeSession=0;
    uint64_t passedAfterEscape=0,returnedAfterEscape=0,firstPassedQpc=0,lastPassedQpc=0,ownerBoundaryQpc=0;
    uint64_t uiClickSequence=0,uiClickQpc=0,uiClickWindow=0,contextStopFloor=0;
    uint64_t uiStrokeSession=0,uiStrokeCanvas=0,uiStrokeDown=0,uiStrokeUp=0;
    uint64_t recordDrops=0,readFloor=0;
    uint64_t originalMouse=0,matched=0,added=0,completed=0,strokes=0,upCompleted=0,afterPhysicalUp=0;
    uint64_t softAborts=0,nonBrushPassthroughs=0,proactiveNonBrushBypasses=0,coalescedMicroMoves=0;
    unsigned lastSoftAbortReason=0,lastSoftAbortMessage=0,lastSoftAbortCause=0,lastSoftAbortOrigin=0;
    StopSummary lastStop{};
    ConfirmedRelease confirmedRelease{};
};
bool Install(uintptr_t host,uintptr_t core)noexcept;
bool InstallWithBridge(uintptr_t host,uintptr_t core,const CspModBrushBridgeV1& bridge)noexcept;
using StrokeFlushFn = void(*)() noexcept;
void SetStrokeFlushCallback(StrokeFlushFn fn) noexcept;
// Tier 2.4: Scoped catchup-burst viewport composite pacing callback (action: 0=begin, 1=tick, 2=end).
using CatchupBurstPaceFn = void(*)(HWND canvas, unsigned action) noexcept;
void SetCatchupBurstPaceCallback(CatchupBurstPaceFn fn) noexcept;
// Tool-aware auto-passthrough probe: returns a monotonic brush-stroke activity counter
// (PWBrushToolStroke::Consume entries). Strokes that never invoke the brush pipeline
// (e.g. Liquify, Selection, Move, Transform, Hand) automatically demote to native speed.
using BrushActivityQueryFn = uint64_t(*)() noexcept;
void SetBrushActivityQueryCallback(BrushActivityQueryFn fn) noexcept;
// Proactive owner-thread active-tool query: returns true iff CSP's currently selected
// effective tool derives from PWBrushTool. Returning false bypasses catchup at WM_LBUTTONDOWN
// (zero bind, zero probe moves, 100% native coalesced passthrough for Liquify/Selection/Move/Hand).
using ActiveToolBrushQueryFn = bool(*)() noexcept;
void SetActiveToolBrushQueryCallback(ActiveToolBrushQueryFn fn) noexcept;
// false is explicit force-stop; ordinary UI OFF uses RequestDisable.
bool SetEnabled(bool,HWND panel,const wchar_t* output,bool persistent=false)noexcept;
bool RequestDisable()noexcept;
// Owner control/timer only. Finalizes asynchronous source failure and pending IO.
bool PollControl()noexcept;
Status GetStatus()noexcept;
struct TelemetrySnapshot {
    bool enabled=false,bound=false;
    uint64_t matched=0,added=0,completed=0,upCompleted=0,softAborts=0,nonBrushPassthroughs=0,coalescedMicroMoves=0;
};
TelemetrySnapshot Telemetry()noexcept;
// Actual owner callback scopes, for document reference admission/retirement.
// This query never treats enabled=false as proof that native work has returned.
struct ExecutionState {
    DWORD owner=0;HWND root=nullptr;
    bool admissionEnabled=false,pendingStop=false,bound=false;
    unsigned consumeDepth=0,callbackDepth=0,nativeUpDepth=0;
};
bool ReadExecutionState(ExecutionState&)noexcept;
bool InNativeCallback()noexcept;
bool Enabled()noexcept;
bool Save()noexcept;
}
