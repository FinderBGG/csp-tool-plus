#pragma once
#include <array>
#include <cstdint>
#include <cstdio>

namespace BrushLabTelemetry {

inline constexpr size_t FlushReasonCount = 15;
inline constexpr size_t GpuStageCount = 9;

struct CounterSnapshot {
    uint64_t qpc = 0;
    uint64_t tickMs = 0;

    // OwnedBridge / SharedGpu
    uint64_t workerCalls = 0;
    uint64_t gpuPublished = 0;
    uint64_t gpuPublishedPixels = 0;
    uint64_t gpuTimeouts = 0;
    uint64_t gpuBusyBypass = 0;
    uint64_t gpuCooldownBypass = 0;
    uint64_t gpuMismatches = 0;
    uint64_t gpuDeviceErrors = 0;
    uint64_t cpuFallbackSuccess = 0;
    uint64_t cpuFallbackPixels = 0;
    uint64_t cpuFromShared = 0;
    uint64_t cpuFromSharedPixels = 0;

    // OwnerField & miss reasons
    uint64_t fieldCaptured = 0;
    uint64_t fieldPublished = 0;
    uint64_t fieldPublishedPixels = 0;
    uint64_t fieldPayloadBytes = 0;
    uint64_t fieldMissZeroBefore = 0;
    uint64_t fieldMissNotFixedPaper = 0;
    uint64_t fieldMissPaperless = 0;
    uint64_t fieldMissNotFullNormal = 0;
    uint64_t fieldMissWidthGt128 = 0;
    uint64_t fieldMissInvalidAlpha = 0;

    // Bandwidth / reuse
    uint64_t tipCopiedBytes = 0;
    uint64_t paperCopiedBytes = 0;
    uint64_t tipReuses = 0;
    uint64_t paperReuses = 0;
    uint64_t rowPixelCopiedBytes = 0;

    // 9-stage GPU timings (sampled)
    uint64_t stageMeasured = 0;
    uint64_t stageSelected = 0;
    std::array<uint64_t, GpuStageCount> stageNs{};

    // RegionTail + SmallOwnedCpu + Flush reasons
    uint64_t regionTailCalls = 0;
    uint64_t regionTailAdmitted = 0;
    uint64_t regionTailRefused = 0;
    uint64_t smallCpuSucceeded = 0;
    uint64_t smallCpuPixels = 0;
    uint64_t smallCpuDeclined = 0;
    std::array<uint64_t, FlushReasonCount> flushReasons{};

    // Input / MouseBridge / Pen
    uint64_t mouseBridgeMatched = 0;
    uint64_t mouseBridgeAdded = 0;
    uint64_t mouseBridgeCompleted = 0;
    uint64_t mouseBridgeUps = 0;
    uint64_t mouseBridgeSoftAborts = 0;
    uint64_t mouseBridgeNonBrushPassthroughs = 0;
    uint64_t mouseBridgeCoalescedMicroMoves = 0;
    uint64_t burstCoalescedInvalidates = 0;
    uint64_t burstSuppressedUpdates = 0;
    uint64_t burstFlushes = 0;
    uint64_t inputPenEvents = 0;
    uint64_t inputOverflow = 0;
    uint64_t releaseTailUs = 0; // if confirmedRelease window available

    // Phase 3.2 Passive Tablet PC Pen Telemetry
    uint64_t penContactPackets = 0;
    uint64_t penHoverUpdates = 0;
    uint64_t penDowns = 0;
    uint64_t penContactUpdates = 0;
    uint64_t penUps = 0;
    uint64_t penHistorySamples = 0;
    uint64_t penEraserPackets = 0;
    uint64_t penErrors = 0;
    uint64_t penNonPenIgnored = 0;
    uint64_t penPressureSamples = 0;
    uint64_t penPressureNonZero = 0;
    uint64_t penPressureSum = 0;
    std::array<uint64_t, 4> penPressureBuckets{};
    uint64_t penTiltSamples = 0;
    uint64_t penRotationSamples = 0;
    uint32_t penLastStrokePressureMin = 0;
    uint32_t penLastStrokePressureMax = 0;
    uint32_t penLastStrokeMaxAbsTilt = 0;

    // Phase 3.1 TipCursor + Phase 3.3 PreviewPacer Telemetry
    bool tipEnabled = false;
    bool tipReady = false;
    uint32_t tipWidth = 0;
    uint32_t tipHeight = 0;
    uint64_t tipReplaced = 0;
    uint64_t tipBuilds = 0;
    uint64_t tipCacheHits = 0;
    uint64_t tipFallbacks = 0;
    uint64_t tipBoundaryDeferrals = 0;
    uint64_t tipHoverInvalidationsSkipped = 0;
    uint64_t tipVectorCutoffBypasses = 0;
    bool previewQueueEnabled = false;
    uint64_t previewEnqueues = 0;
    uint64_t previewNativeStarts = 0;
    uint64_t previewCancels = 0;
    uint64_t previewDeferredStarts = 0;
    uint64_t previewQueueFlushes = 0;

    // Phase 2 VRAM-Resident Dab Engine
    uint64_t vramDabs = 0;
    uint64_t vramRowsAccepted = 0;
    uint64_t vramRowsRefused = 0;
    uint64_t vramPixels = 0;
    uint64_t vramGpuSyncFlushes = 0;
    uint64_t vramTilesReadBack = 0;
    uint64_t vramTileHits = 0;
    uint64_t vramTileMisses = 0;
    uint64_t vramBlankFastInits = 0;
    uint64_t vramTipReuses = 0;
    uint64_t vramPaperReuses = 0;
    uint64_t vramDisplayPaceFlushes = 0;
    uint64_t vramStrokeEndFlushes = 0;
    uint64_t vramB1ReadFlushes = 0;
    uint64_t vramB2UndoFlushes = 0;
    uint64_t vramB3EvictFlushes = 0;
    uint64_t vramB4WriteInvalidates = 0;
    uint64_t vramB4CowFlushes = 0;
    uint64_t vramB4ForeignWriteInvalidates = 0;
    uint64_t vramTipCacheHits = 0;
    uint64_t vramAsyncDabsQueued = 0;
    uint64_t vramRenderDabSerialized = 0;
    uint64_t vramDabs2D = 0;
    uint64_t vramDabs2DQuad = 0;
    uint64_t vramAlphaOnlyDabs = 0;
    uint64_t vramRgbaTipDabs = 0;
    uint64_t vramNonHqDabs = 0;
    uint64_t vramMaskedDabs = 0;
    uint64_t vramMidDabFallbacks = 0;
    uint32_t vramFaultCode = 0;
    uint32_t vramMemoryTier = 0;
    uint32_t vramPoolMaxSlots = 0;
    uint64_t vramTipWatchOverflow = 0;
    uint64_t vramTipOversize = 0;
    uint64_t vramTipLruEvictions = 0;
    uint64_t vramPaperFastReuses = 0;
    uint64_t vramPaperFullCompares = 0;
    uint64_t vramDab2DRefusedTiles = 0;
    uint64_t vramDab2DRefusedWetMix = 0;
    uint64_t vramPressureFlushes = 0;
    uint64_t vramDab2DMergedDispatches = 0;
    uint64_t vramDab2DPerTileDispatches = 0;
    uint64_t vramLruBatchEvictions = 0;
    bool vramMipmapEnabled = false;
    uint8_t vramTipSamplingMode = 0;
    uint64_t vramStrokeDirHits = 0;
    uint64_t vramStrokeDirMisses = 0;
    uint64_t vramStrokeDirRetries = 0;
    uint64_t vramStrokeDirB1Repins = 0;
    uint64_t vramFlatTipDabs = 0;
    uint64_t vramPaperMipBuilds = 0;
    uint64_t vramDab2DMipDispatches = 0;
    uint64_t vramTipMipBuilds = 0;
    uint64_t vramPingPongOverlaps = 0;
    uint64_t vramWetM3Dabs = 0;
    uint64_t vramWetM3PerceptualDabs = 0;
    uint64_t vramWetM3Init16Tiles = 0;
    uint64_t vramWetM3SamplerBytesRead = 0;
    uint64_t vramWetM2Dabs = 0;
    uint64_t vramWetM2PerceptualDabs = 0;
    uint64_t vramWetM2UnderlayUploads = 0;
    uint64_t vramWetM2UnderlayHits = 0;
    uint64_t vramWetM2SamplerBytesRead = 0;
    uint64_t vramWetM1Dabs = 0;
    uint64_t vramWetM1PerceptualDabs = 0;
    uint32_t vramCalReadbackMBps = 0;
    uint32_t vramCalFillMPixPerSec = 0;
    uint32_t vramCompositePaceMs = 14;
    uint64_t vramSparseTilesCulled = 0;
    uint64_t vramSparseDabsShrunk = 0;
    uint64_t vramMultiDabBatches = 0;
    uint64_t vramMultiDabDabsCoalesced = 0;
    uint64_t vramMultiDabCrossTipBatches = 0;
    bool vramCompositePacerHooked = false;
    uint64_t vramCompositesDeferred = 0;
    uint64_t vramCompositesFlushed = 0;
    uint32_t vramCompositeLastRejectMask = 0;
    bool vramParallelSplitHooked = false;
    uint64_t vramParallelSplitsSuppressed = 0;
    bool vramGpuCompositeHooked = false;
    bool vramGpuCompositeReady = false;
    uint64_t vramGpuComposites = 0;
    uint64_t vramGpuCompositeTiles = 0;
    uint64_t vramGpuCompositeFallbacks = 0;
    uint64_t vramGpuCompositeBaseHits = 0;
    uint64_t vramGpuCompositeBaseUploads = 0;
    uint64_t vramGpuCompositeDestDeferred = 0;
    uint64_t vramGpuCompositeDestFlushes = 0;
    uint64_t vramGpuCompositeColorStrokes = 0;
    uint64_t vramGpuDualBrushComposites = 0;
    uint32_t vramGpuCompositeLastRejectMask = 0;
    uint32_t vramCompositeDiagFlags = 0;
    bool vramGpuBlurGenHooked = false;
    bool vramGpuBlurGenReady = false;
    uint64_t vramGpuBlurGenCarries = 0;
    uint64_t vramGpuBlurGenSpatial = 0;
    uint64_t vramGpuBlurGenFallbacks = 0;
    uint64_t vramGpuBlurGenHostSyncs = 0;
    uint32_t vramGpuBlurGenLastRejectMask = 0;
    uint32_t vramGpuBlurGenLastDim = 0;
    uint32_t vramGpuBlurGenLastW = 0;
    uint32_t vramGpuBlurGenLastH = 0;
    uint32_t vramGpuBlurGenLastRadius = 0;
    uint32_t vramGpuBlurGenLastMode = 0;
    uint32_t vramGpuBlurGenLastStretch = 0;
    bool vramRibbonBrushHooked = false;
    uint64_t vramRibbonDabsSerialized = 0;
    uint32_t vramNaturalMediaMode = 0;
    uint32_t vramColorMixPaintMode = 0;
    uint64_t vramColorMixWetDabs = 0;
    uint32_t vramColorMixingPct = 0;
    uint32_t vramColorMixPersistPct = 0;
    bool     vramColorMixLinkSliders = false;
    uint32_t vramColorMixLastFgRgb = 0;
    uint32_t vramColorMixLastPaintRgb = 0;
    struct B1CallerSlot {
        uint32_t rva = 0;
        uint64_t flushes = 0;
        uint64_t tiles = 0;
    };
    static constexpr size_t kMaxB1Callers = 8;
    uint32_t vramB1CallerCount = 0;
    B1CallerSlot vramB1Callers[kMaxB1Callers]{};

    // Phase 23: Multi-Layer Liquify AVX2 + GPU Accelerator Telemetry
    bool liquifyInstalled = false;
    bool liquifyEnabled = false;
    bool liquifyAvx2 = false;
    bool liquifyGpuReady = false;
    uint32_t liquifyResolvedMask = 0;
    uint64_t liquifyWarpBilinear = 0;
    uint64_t liquifyWarpNearest = 0;
    uint64_t liquifyApplyNearest = 0;
    uint64_t liquifyGpuWarps = 0;
    uint64_t liquifyPixels = 0;
    uint64_t liquifyT0Hits = 0;
    uint64_t liquifyT0Misses = 0;
    uint64_t liquifyFallbacks = 0;

    // Phase 25 & 26: L2 Semantic Auto-Resolver + Third-Party Conflict Guard
    bool l2SemanticAttempted = false;
    bool l2SemanticRecognized = false;
    bool l2SemanticFromCache = false;
    uint32_t l2SemanticModuleMask = 0;
    uint32_t l2SemanticTotalRvas = 0;
    uint32_t thirdPartyConflictMask = 0; // bit0=CSPButterCore.dll, bit1=CSPButter.dll
};

using SnapshotProvider = bool (*)(CounterSnapshot& out) noexcept;

// Start or stop passive telemetry watcher. Safe to call repeatedly; no UI, no hot-path I/O.
void Configure(SnapshotProvider provider, const char* buildTag) noexcept;
void SetEnabled(bool enabled) noexcept;
bool Enabled() noexcept;
// Hot-path lock-free pulse called when a brush batch executes (~2 ns atomic store).
void NotifyActivity() noexcept;
// Optional hint when MouseBridge observes a confirmed stroke release with tail latency.
void NotifyReleaseTailUs(uint64_t tailUs) noexcept;
uint64_t WrittenStrokes() noexcept;

} // namespace BrushLabTelemetry
