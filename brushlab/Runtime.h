#pragma once
#include "MouseBridge.h"
#include "PanelLifetime.h"

// Independent bounded observer and exact duplicate invalidation optimization.
// No brush input replay or native dirty-state suppression.
namespace BrushLabRuntime {
struct Snapshot {
    unsigned gpuPreparationPhase=0;
    bool gpuPreparationQualified=false;
    wchar_t gpuPreparationStatus[160]{};
    bool mouseBridgeEnabled=false,mouseBridgeBound=false,mouseBridgeFailed=false,mouseBridgePendingStop=false;
    bool mouseBridgeSavePending=false,mouseBridgeSaveFailed=false;
    bool guideVisible=true;
    unsigned mouseBridgeReason=0;
    wchar_t mouseBridgeStopReason[96]{};
    unsigned long long mouseBridgeMatched=0,mouseBridgeAdded=0,mouseBridgeCompleted=0,mouseBridgeUps=0;
    BrushLabMouseBridge::ConfirmedRelease confirmedMouseRelease{};
    uint64_t releaseWindowReturnQpc=0;
    bool tipEnabled=false,tipReady=false;
    unsigned tipWidth=0,tipHeight=0;
    unsigned long long tipReplaced=0,tipBuilds=0,tipFailures=0;
    bool inputContinuous=false,inputEvidenceTruncated=false,inputDiagnosticTruncated=false;
    bool canvasArchiveRequested=false,canvasArchiveArmed=false,canvasArchiveActive=false,canvasArchiveSaved=false,canvasArchiveOpenStroke=false;
    unsigned canvasArchiveStopReason=0;
    unsigned long long inputSession=0;
    unsigned long long canvasArchivePoints=0,canvasArchiveStrokes=0;
    bool currentStopKnown=false;
    unsigned long long stopReturnedInputs=0,stopConfirmedUps=0;
    unsigned long long inputReleased=0,inputBuffered=0;
    unsigned inputPhase=0,inputSeconds=0,inputError=0;
    unsigned long long inputEarly=0,inputRemoved=0,inputDispatched=0,inputPen=0,inputOverflow=0,inputResources=0;
    bool drawingCostActive=false;
    unsigned drawingCostSeconds=0;
    bool ownedCpuEnabled=false,vramHostEnabled=false,inkSampleCanArm=false;
    bool regionTailEnabled=false;
    unsigned long long regionTailAttempts=0,regionTailAccepted=0,regionTailRefused=0;
    bool vramMipmapEnabled=false;
    uint8_t vramMipmapMode=0;
    uint32_t naturalMediaMode=0;
    bool predictiveStrokeEnabled=false;
    bool overflowHudEnabled=true;
    bool autoSpacingEnabled=false;
    bool liquifyEnabled=false;
    wchar_t inkSampleStatus[240]{};
    unsigned long long ownedCpuCalls=0,ownedCpuAccepted=0,ownedCpuPixels=0,ownedCpuSnapshots=0;
    unsigned long long retryAttempts=0,retryHits=0,retryRecoveredPixels=0;
    bool drawingOptimizationEnabled=false;
    unsigned long long drawingCalls=0,drawingCandidates=0,drawingAccepted=0,drawingResidentPixels=0,drawingNativeSamples=0;
    unsigned long long drawingLookupRows=0,drawingLookupSpanPixels=0;
    unsigned long long paperStepRows=0,paperStepPixels=0,deferredZeroPixels=0;
    bool enabled=false;
    bool costObservationEnabled=false;
    bool optimizationEnabled=false;
    bool pacingEnabled=false;
    bool dragOptimizationEnabled=false;
    bool previewQueueOptimizationEnabled=false;
    bool capturing=false;
    unsigned secondsRemaining=0;
    unsigned long long completedCaptures=0;
    unsigned long long attemptedInvalidations=0;
    unsigned long long forwardedInvalidations=0;
    unsigned long long suppressedInvalidations=0;
    unsigned long long deferredInvalidations=0;
    unsigned long long flushedInvalidationCalls=0;
    unsigned long long pendingInvalidations=0;
    unsigned long long maxPendingAgeMicroseconds=0;
    unsigned long long dragEligibleInvalidations=0;
    unsigned long long dragEqualInvalidations=0;
    unsigned long long dragForwardedInvalidations=0;
    unsigned long long dragSuppressedInvalidations=0;
    unsigned long long previewEnqueues=0;
    unsigned long long previewNativeStarts=0;
    unsigned long long previewCancels=0;
    unsigned long long previewDeferredStarts=0;
    unsigned long long previewQueueFlushes=0;
    wchar_t message[384]{};
    wchar_t outputDirectory[1024]{};
};
bool Enable() noexcept;
bool StartGpuPreparation(void* panelWindow) noexcept;
void CancelGpuPreparation(void* panelWindow) noexcept;
bool SetOwnedCpu(bool enable) noexcept;
bool SetVramHost(bool enable) noexcept;
bool SetRegionTail(bool enable) noexcept;
bool SetVramMipmap(bool enable) noexcept;
bool SetVramMipmapMode(uint8_t mode) noexcept;
bool SetNaturalMediaMode(uint32_t mode) noexcept;
bool SetPredictiveStrokeEnabled(bool enable) noexcept;
bool SetOverflowHudEnabled(bool enable) noexcept;
bool SetAutoSpacingEnabled(bool enable) noexcept;
bool SetLiquifyEnabled(bool enable) noexcept;
bool RequestInkSample() noexcept;
bool CanInspectDocuments(void* panelWindow) noexcept;
bool InspectDocuments(void* panelWindow) noexcept;
bool CanPrepareDocumentRoute(void* panelWindow) noexcept;
bool SetDocumentRoute(bool enable,void* panelWindow) noexcept;
bool SaveOwnedCpu() noexcept;
bool StartDrawingCost() noexcept;
bool StartInputTrace(void* panelWindow) noexcept;
bool SetTipCursor(bool enable,void* panelWindow) noexcept;
bool SetMouseBridge(bool enable,void* panelWindow) noexcept;
bool PrepareMouseBridgeForDeferredEnable(void* panelWindow) noexcept;
bool IsMouseBridgeInsideCallback() noexcept;
void ReportDeferredMouseBridge(const wchar_t* action,unsigned detail=0) noexcept;
bool SetGuideVisible(bool visible) noexcept;
bool GuideVisible() noexcept;
// Query only: first process capture, no existing input/worker or native/UI debt.
// The caller may activate the owner outside Runtime's control lock, then recheck.
bool CanActivateFirstMouseSession(void* panelWindow) noexcept;
struct SavedMouseStart {
    uint64_t session{},routeSerial{},routeGeneration{},routeCaptureSession{};
    HWND panel{},root{};DWORD owner{};bool routeRequested{};
    HWND routePanel{};
    BrushLabPanelLifetime::Token sourcePanel{},entryPanel{};
    bool successor{};
};
// Owner admission queries. Neither starts input nor refreshes registration.
bool ReadSavedMouseStart(uint64_t expectedSession,void* panelWindow,SavedMouseStart&) noexcept;
bool SavedMouseStartCurrent(const SavedMouseStart&,void* panelWindow) noexcept;
void ReportSavedMouseStart(const SavedMouseStart& before,const SavedMouseStart& ready,
                          bool refreshed,bool committed) noexcept;
bool SavedWorkerReturned(unsigned long long session,void* panelWindow) noexcept;
bool StartNextMouseSession(unsigned long long previous,void* panelWindow) noexcept;
void ReportNextMouseSession(unsigned long long session,const wchar_t* action,unsigned detail=0) noexcept;
void StopInputTrace() noexcept;
bool SetDrawingOptimization(bool enable) noexcept;
bool SetCostObservation(bool enable) noexcept;
void Disable() noexcept;
bool SetOptimization(bool enable) noexcept;
bool SetPacing(bool enable) noexcept;
bool SetDragOptimization(bool enable) noexcept;
bool SetPreviewQueueOptimization(bool enable) noexcept;
void DisableAll() noexcept;
void SetSharedGpuModuleAvailable(bool present) noexcept;
bool StartCapture(bool compare=false,bool dragCompare=false,bool previewCompare=false) noexcept;
void StopCapture() noexcept;
Snapshot Status() noexcept;
}
