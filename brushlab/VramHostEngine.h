#pragma once
// Phase 2.3 Live CSP 5.1.5 Host Integration for VRAM-Resident Dab Accumulator.
// Architectural guarantees:
// - Dedicated single D3D11 worker thread owns VramDabDevice and calls ZERO CSP native APIs.
// - Strict unidirectional lock order: HostMutex -> D3D11 Worker, HostMutex -> PagedBlock+0x40.
//   All 14 host barrier hooks run BEFORE CSP acquires PagedBlock+0x40.
// - Pin-while-dirty protocol: main thread acquires 1 extra RawBuf read-pin on first dirty
//   touch of a tile (preserving shared_ptr use_count == 1 for CoW); host thread unpins
//   while holding HostMutex right after GPU readback completes.
// - Circuit breaker: any D3D11 error, warmup mismatch, first-dab bit-exact mismatch, or SEH
//   exception permanently disables Phase 2 and falls back cleanly to Phase 1.

#include <cstdint>
#include <cstdio>
#include "CspModBrushBridge.h"

namespace BrushLabVramHost {

struct Status {
    bool installed = false;
    bool enabled = false;
    bool ready = false;
    bool faulted = false;
    bool firstDabVerified = false;
    uint32_t activeSlots = 0;
    uint32_t dirtySlots = 0;
    uint32_t pinnedBlocks = 0;
    uint32_t faultCode = 0;

    uint64_t dabsSubmitted = 0;
    uint64_t rowsAccepted = 0;
    uint64_t rowsRefused = 0;
    uint64_t pixelsAccepted = 0;
    uint64_t gpuSyncFlushes = 0;
    uint64_t gpuTilesReadBack = 0;
    uint64_t tileHits = 0;
    uint64_t tileMisses = 0;
    uint64_t blankFastInits = 0;
    uint64_t tipUploads = 0;
    uint64_t tipReuses = 0;
    uint64_t paperUploads = 0;
    uint64_t paperReuses = 0;
    uint64_t displayPaceFlushes = 0;
    uint64_t strokeEndFlushes = 0;
    uint64_t b1ReadFlushes = 0;
    uint64_t b2UndoFlushes = 0;
    uint64_t b3EvictFlushes = 0;
    uint64_t b3BgCompressFlushes = 0;
    uint64_t b3LifecycleEvicts = 0;
    uint64_t b4CowFlushes = 0;
    uint64_t b4ForeignWriteInvalidates = 0;
    uint64_t b4SerializeFlushes = 0;
    uint64_t midDabFallbackFlushes = 0;
    uint64_t lruDirtyEvictions = 0;
    uint64_t tipCacheHits = 0;
    uint64_t asyncDabsQueued = 0;
    uint64_t renderDabSerialized = 0;
    uint64_t dabs2DSubmitted = 0;
    uint64_t dabs2DQuadSubmitted = 0;
    uint64_t alphaOnlyDabs = 0;
    uint64_t rgbaTipDabs = 0;
    uint64_t nonHqDabs = 0;
    uint64_t maskedDabs = 0;
    bool dab2DHooksInstalled = false;

    // Phase 0/1 Large-Material-Brush telemetry & adaptive budget status
    uint32_t memoryTier = 0;          // 0=Low(<3GB), 1=Medium(3-6GB), 2=High(>=6GB)
    uint32_t poolMaxSlots = 256;
    uint32_t dirtyPressureSlots = 48;
    uint32_t maxDabTiles = 256;
    uint64_t dedicatedVramBytes = 0;
    uint64_t tipCacheMaxBytes = 0;
    uint64_t tipCacheMissWatchOverflow = 0;
    uint64_t tipCacheMissOversize = 0;
    uint64_t tipCacheLruEvictions = 0;
    uint64_t tipCacheBudgetEvictions = 0;
    uint64_t paperFastReuses = 0;
    uint64_t paperFullCompares = 0;
    uint64_t dab2DRefusedTileLimit = 0;
    uint64_t dab2DRefusedWetMix = 0;
    uint64_t pressureFlushes = 0;
    uint64_t dab2DMergedDispatches = 0;
    uint64_t dab2DPerTileDispatches = 0;
    uint64_t lruBatchEvictions = 0;

    // Phase 2 / Phase 5 (Texture2D / Stroke Tile Directory / Ping-Pong Readback / Optional Mipmap & CrispPS)
    bool mipmapEnabled = false;
    uint8_t tipSamplingMode = 0; // 0=Exact(0-LSB), 1=MipmapFast(Lanczos-3), 2=CrispPS(Lanczos-3 + 5-Tap Catmull-Rom)
    uint64_t strokeDirHits = 0;
    uint64_t strokeDirMisses = 0;
    uint64_t strokeDirRetries = 0;
    uint64_t dab2DMipDispatches = 0;
    uint64_t tipMipBuilds = 0;
    uint64_t pingPongOverlaps = 0;

    // Phase 3A (Mode M3 Direct Wet-Mix 16-bit Linear + Perceptual)
    bool firstWetDabVerified = false;
    uint64_t wetM3Dabs = 0;
    uint64_t wetM3PerceptualDabs = 0;
    uint64_t wetM3Init16Tiles = 0;
    uint64_t wetM3SamplerBytesRead = 0;

    // Phase 3B (Mode M2 Running Color / Watercolor / Multi-Color Material Mixing)
    bool firstWetM2DabVerified = false;
    uint64_t wetM2Dabs = 0;
    uint64_t wetM2PerceptualDabs = 0;
    uint64_t wetM2UnderlayUploads = 0;
    uint64_t wetM2UnderlayHits = 0;
    uint64_t wetM2AsyncUnderlayMisses = 0;
    uint64_t wetM2SamplerBytesRead = 0;

    // Phase 10 (Batch 6B-2: Mode M1 Blur / Color-Stretch / Smudge, ctx+0x274 != 0)
    bool firstWetM1DabVerified = false;
    uint64_t wetM1Dabs = 0;
    uint64_t wetM1PerceptualDabs = 0;

    // Phase 11 (Async Hardware Auto-Calibrator)
    bool calibrationCompleted = false;
    uint32_t calibratedReadbackMBps = 0;
    uint32_t calibratedFillMPixPerSec = 0;
    uint32_t calibratedPingPongThreshold = 12;
    uint32_t calibratedMicroCoalesceUs = 180;
    uint32_t displayRefreshHz = 60;
    uint32_t compositePaceMs = 14;

    // Phase 4 / 7A / 8 / 9A (Targeted Cache, Zero-Seek B1 Retention, Sparse Tip Culling, Multi-Dab, PaperMip, FlatTip, VSync StrokeToLayer)
    uint64_t sparseTilesCulled = 0;
    uint64_t sparseDabsShrunk = 0;
    uint64_t multiDabBatches = 0;
    uint64_t multiDabDabsCoalesced = 0;
    uint64_t multiDabCrossTipBatches = 0;
    uint64_t strokeDirB1Repins = 0;
    uint64_t flatTipDabs = 0;
    uint64_t paperMipBuilds = 0;
    bool compositePacerHooked = false;
    uint64_t strokeCompositesDeferred = 0;
    uint64_t strokeCompositesFlushed = 0;
    uint32_t compositeLastRejectMask = 0;

    // Phase 12 (>600px 2-Thread Split Suppression for GPU-Accelerated Brushes)
    bool parallelSplitHooked = false;
    uint64_t parallelSplitsSuppressed = 0;

    // Phase 14 / 20A (Full GPU StrokeToLayer VRAM Compositor + DestLayer VRAM Residency, 0-LSB)
    bool gpuCompositeHooked = false;
    bool gpuCompositeReady = false;
    bool gpuDestResident = true;
    uint64_t gpuStrokeComposites = 0;
    uint64_t gpuStrokeCompositeTiles = 0;
    uint64_t gpuStrokeCompositeFallbacks = 0;
    uint64_t gpuStrokeCompositeBaseHits = 0;
    uint64_t gpuStrokeCompositeBaseUploads = 0;
    uint64_t gpuStrokeCompositeDestDeferred = 0;
    uint64_t gpuStrokeCompositeDestFlushes = 0;
    uint64_t gpuStrokeCompositeColorStrokes = 0;
    uint64_t gpuDualBrushComposites = 0;
    uint32_t gpuCompositeLastRejectMask = 0;
    uint32_t compositeDiagFlags = 0;

    // Phase 15A/15B/20B (Mode M1 GPU BlurGenCarry + 2-Pass Spatial Blur + Dual/Ribbon Serialization)
    bool gpuBlurGenHooked = false;
    bool gpuBlurGenReady = false;
    uint64_t gpuBlurGenCarries = 0;
    uint64_t gpuBlurGenSpatial = 0;
    uint64_t gpuBlurGenFallbacks = 0;
    uint64_t gpuBlurGenHostSyncs = 0;
    uint32_t gpuBlurGenLastRejectMask = 0;
    uint32_t gpuBlurGenLastDim = 0;
    uint32_t gpuBlurGenLastW = 0;
    uint32_t gpuBlurGenLastH = 0;
    uint32_t gpuBlurGenLastRadius = 0;
    uint32_t gpuBlurGenLastMode = 0;
    uint32_t gpuBlurGenLastStretch = 0;
    bool ribbonBrushHooked = false;
    uint64_t ribbonDabsSerialized = 0;

    // Phase 16B (Opt-In Default-OFF Natural Media: bit0=OKLab optical mix, bit1=wet-edge+granulation)
    uint32_t naturalMediaMode = 0;

    // ColorMix Vivid / Deep WetMix telemetry
    uint32_t colorMixPaintMode = 0;
    uint64_t colorMixWetDabs = 0;
    uint32_t colorMixingPct = 0;
    uint32_t colorMixPersistPct = 0;
    bool     colorMixLinkSliders = false;
    uint32_t colorMixLastFgRgb = 0;
    uint32_t colorMixLastPaintRgb = 0;
    uint64_t precompiledShaderHits = 0;
    uint64_t runtimeShaderCompiles = 0;
    uint64_t wetSamplerCadenceSkips = 0;
    bool wet16CompositeHooked = false;
    bool circleHooksInstalled = false;
    uint64_t circleWetM2Dabs = 0;

    struct B1CallerEntry {
        uint32_t rva = 0;
        uint64_t flushes = 0;
        uint64_t tiles = 0;
    };
    static constexpr size_t kMaxB1Callers = 8;
    uint32_t b1CallerCount = 0;
    B1CallerEntry b1Callers[kMaxB1Callers]{};
};

// Optional zero-hook background GPU prewarm invoked on ModuleInitialize when saved
// user settings have BrushOptimize.OwnedCpu enabled. Never installs hooks or blocks UI.
void PrewarmDeviceAsync() noexcept;

// Install all 14 verified CSP 5.1.5 host barrier hooks and start isolated GPU worker warmup.
// One-shot; pinned process lifetime.
bool Install(uintptr_t verifiedHostBase) noexcept;

// Enable or disable VRAM dab interception. Disabling synchronously flushes & evicts all dirty tiles.
bool SetEnabled(bool on) noexcept;

// Optional Phase 2.4 / Phase 5 Tip Sampling Mode:
//   0 = Exact (0-LSB bit-exact CSP native, default)
//   1 = MipmapFast (Lanczos-3 prefiltered pyramid for >=256px downscaled tips, rho >= 1.75)
//   2 = CrispPS (Lanczos-3 -0.30 LOD sharp downscale + 5-Tap Catmull-Rom Bicubic upscale/1:1 for >=16px HQ tips)
bool SetTipSamplingMode(uint8_t mode) noexcept;
uint8_t GetTipSamplingMode() noexcept;
bool SetMipmapEnabled(bool on) noexcept;
bool MipmapEnabled() noexcept;

// Fast lock-free check for hot stage hooks.
bool Enabled() noexcept;

// Stage hook entry points (called on drawing thread inside BridgeHookBefore / Row / Exit).
void OnBeforeRow(void* context, int32_t first, int32_t last, int32_t y) noexcept;
bool TryRow(void* context, int32_t first, int32_t last, int32_t y, CspModRowSampleFn sample) noexcept;
void OnRegionExit() noexcept;

// Manual synchronous flush & evict (e.g., on panel close / disable all / stroke boundary).
void FlushAllAndEvict() noexcept;
// Flush dirty VRAM tiles to RAM WITHOUT evicting resident stroke tiles or resetting ColorMix tip state
// (used on input-bridge soft-abort/boundary callbacks where CSP's stroke may still be open).
void FlushAllKeepResident() noexcept;

// Lock-free VRAM flush state queries for Phase 4 internal-ACK guide coordination.
bool HasDirtyTiles() noexcept;
uint64_t LastFlushQpc() noexcept;

// Optional lightweight owner-thread poll invoked inside RenderDab (used to drain Wintab
// hardware queues during long multi-dab bursts without touching CSP state).
using DabPollFn = void(*)() noexcept;
void SetDabPollCallback(DabPollFn fn) noexcept;

// Phase 9A: VSync-paced StrokeToLayer composite coordination (0-LSB exact union-rect batching).
// action: 0 = begin catchup burst, 1 = mid-burst tick, 2 = end catchup burst (immediate flush).
void NotifyCompositeBurstAction(unsigned action) noexcept;
void FlushPendingStrokeComposite() noexcept;
void FlushPendingStrokeCompositeIfDue() noexcept;
void SetCompositePaceMs(uint32_t ms) noexcept;

// Phase 12: Suppress CSP's counterproductive >600px (and >200/300/400px wet) 2-thread CPU
// dab split when VRAM GPU acceleration is active (eliminates CELSYS's 4ms WaitForWorker
// timed_wait stall, 2x RenderDab overhead, and renderDabMutex_ contention).
void SetParallelSplitSuppressEnabled(bool on) noexcept;
bool ParallelSplitSuppressEnabled() noexcept;

// Phase 14 / 20A: Full GPU StrokeToLayer VRAM compositor & DestLayer VRAM residency toggles
// (strictly 0-LSB; also controlled by DISABLE_GPU_COMPOSITE / DISABLE_GPU_DEST_RESIDENT).
void SetGpuCompositeEnabled(bool on) noexcept;
bool GpuCompositeEnabled() noexcept;
void SetGpuDestResidentEnabled(bool on) noexcept;
bool GpuDestResidentEnabled() noexcept;

// Phase 15A: Mode M1 Full-VRAM BlurGen Carry toggle (strictly 0-LSB; also controlled
// by %LOCALAPPDATA%\CSPPlus\DISABLE_GPU_BLURGEN).
void SetGpuBlurGenEnabled(bool on) noexcept;
bool GpuBlurGenEnabled() noexcept;

// Phase 16B: Opt-In Natural Media mode (default 0 = strictly 0-LSB native; also controlled
// by %LOCALAPPDATA%\CSPPlus\ENABLE_NATURAL_MEDIA: 0=off, 1=OKLab optical pigment mix,
// 2=watercolor wet-edge + paper granulation, 3=both).
void SetNaturalMediaMode(uint32_t mode) noexcept;
uint32_t GetNaturalMediaMode() noexcept;

// Phase 23 Stage-2: GPU Liquify Bilinear Warp helper (runs on dedicated D3D11 worker thread, 0-LSB exact).
bool IsGpuReady() noexcept;
bool TrySubmitLiquifyWarpBilinear(
    const uint32_t* srcPixels, uint32_t srcW, uint32_t srcH,
    int32_t srcOriginX, int32_t srcOriginY,
    const int32_t* dispXY, uint32_t dstW, uint32_t dstH,
    int32_t dstOriginX, int32_t dstOriginY,
    uint8_t fillAlpha, uint32_t numCh,
    uint32_t* outPixels) noexcept;

// Snapshot telemetry counters for PassiveTelemetry and status JSON.
Status GetStatus() noexcept;
void Write(FILE* f) noexcept;

// Optional direct barrier test API (also used internally by MinHook detours).
namespace TestApi {
struct MockHostOps {
    void* (*pinForRead)(void* blockHandle, int32_t mode) = nullptr;
    void (*unpin)(void* blockHandle) = nullptr;
    void* (*readerConstruct)(void* reader, void* image) = nullptr;
    int (*readerBegin)(void* reader, int mode) = nullptr;
    int (*readerSeek)(void* reader, int x, int y) = nullptr;
    void (*readerDestroy)(void* reader) = nullptr;
    uint32_t maxSlots = 256;
    uint32_t displayPaceMs = 12;
    void (*strokeCompositeDirtyRect)(void* self, int32_t* rect) = nullptr;
    uint32_t compositePaceMs = 14;
    int32_t (*shouldUse2ThreadSplit)(void* brushSettings, double brushSize, int32_t flag) = nullptr;
};

bool InstallMockForTests(const MockHostOps& ops) noexcept;
void WaitForReadyForTests(uint32_t timeoutMs) noexcept;
void ResetForTests() noexcept;
void InjectFaultForTests() noexcept;

void BarrierPinForRead(void* blockHandle) noexcept;
void BarrierPinForWrite(void* blockHandle) noexcept;
void BarrierTileRecordCopyFrom(void* dstTr, void* srcTr) noexcept;
void BarrierTileRecordMoveFrom(void* dstTr, void* srcTr) noexcept;
void BarrierBlockCompress(void* blockHandle) noexcept;
void BarrierBlockEvictRaw(void* blockHandle) noexcept;
void BarrierBlockBgCompress() noexcept;
void BarrierTileRecordLifecycle(void* tr, bool preserveData) noexcept;
void BarrierBlockSerialize(void* blockHandle) noexcept;
void BarrierStrokeEnd() noexcept;
bool ShouldSerializeRenderDabForTests(void* ctx, uint32_t dabType, uint32_t flag2a0) noexcept;
void RunSerializedRenderDabForTests(void* ctx, uint32_t dabType, uint32_t flag2a0, void (*fn)(void*), void* arg) noexcept;
bool TryAxis2DForTests(void* ctx, double scaleX, double scaleY, int32_t tipW, int32_t tipH) noexcept;
bool TryQuad2DForTests(void* ctx, const void* points, int32_t mode) noexcept;
void CallStrokeCompositeForTests(void* self, int32_t rect[4], bool isStrokeEndCaller = false) noexcept;
void CallStrokeFlushFinishForTests(void* self, int32_t rect[4], int32_t flag = 1) noexcept;
int32_t CallShouldUse2ThreadSplitForTests(void* brushSettings, double brushSize, int32_t flag = 0) noexcept;
uintptr_t ResolveShouldUse2ThreadSplitRvaForTests(uintptr_t base, uintptr_t sffRva, uintptr_t textBegin, uintptr_t textEnd) noexcept;

struct StrokeToLayerResolvedInfo {
    uintptr_t compositeDirtyRectRva = 0;
    uintptr_t compositeSyncRva = 0;
    uintptr_t compositeRectRva = 0;
    uintptr_t strokeToLayerRva = 0;
    uintptr_t wet16StrokeToLayerRva = 0;
    uintptr_t accessorMoveToRva = 0;
    uint32_t flagOff = 0;
    uint32_t colorROff = 0;
};
StrokeToLayerResolvedInfo ResolveStrokeToLayerInfoForTests(uintptr_t base, uintptr_t sffRva, uintptr_t textBegin, uintptr_t textEnd) noexcept;
bool CallGpuStrokeToLayerForTests(
    void* strokeAlphaImage, int32_t tileL, int32_t tileT, uint32_t tileW, uint32_t tileH,
    int32_t subX0, int32_t subY0, uint32_t subW, uint32_t subH,
    uint32_t blendMode, uint32_t opacity, uint32_t alphaWriteEnabled,
    uint32_t constR, uint32_t constG, uint32_t constB,
    bool hasBase, void* baseImage, uint8_t* baseAlpha, int32_t baseAlphaPitch,
    uint8_t* baseColor, int32_t baseColorPitch, uintptr_t basePagedBlock,
    uint8_t* destAlpha, int32_t destAlphaPitch, uint8_t* destColor, int32_t destColorPitch,
    uintptr_t destPagedBlock, const uint8_t* maskSubBytes = nullptr,
    bool deferDestReadback = false, void* destBlockHandle = nullptr,
    bool usePerPixelStrokeColor = false,
    bool dualActive = false, uint32_t dualBlendMode = 0u, void* dualAlphaImage = nullptr) noexcept;
bool TestIsExtraCompositeEffectActiveForTests(const void* ep, bool isUdm, uint32_t* outDiag = nullptr) noexcept;
bool CallHandleStrokeToLayerFullForTests(
    void* comp, const int32_t rect[4],
    void (*accessorMoveTo)(void* reader, int32_t x, int32_t y),
    uint32_t flagOff = 0x18u, uint32_t colorROff = 0x1ac) noexcept;
bool CallHandleWet16StrokeToLayerFullForTests(
    void* comp, const int32_t rect[4],
    void (*accessorMoveTo)(void* reader, int32_t x, int32_t y),
    uint32_t flagOff = 0x1e0u) noexcept;
void SetNativeWetCadenceForTests(bool enable) noexcept;

struct Phase15ResolvedInfo {
    uintptr_t blurGenRva = 0;
    uintptr_t renderRibbonDabRva = 0;
};
Phase15ResolvedInfo ResolvePhase15InfoForTests(
    uintptr_t base, uintptr_t renderDabRva, uintptr_t hookQuadRva,
    uint32_t m1CtxOff, uintptr_t textBegin, uintptr_t textEnd) noexcept;
bool CallGpuBlurGenForTests(void* ctx, const int32_t dabRect[4], int32_t blurRadius) noexcept;
bool SyncGpuCarryToHostForTests(void* blurObj) noexcept;

struct CircleRasterizerResolvedInfo {
    uintptr_t renderDabCircleRva = 0;
    uintptr_t circleAaRva = 0;
    uintptr_t circleHardRva = 0;
    uintptr_t thinEllipseAaRva = 0;
    uintptr_t ellipseAaRva = 0;
    uintptr_t ellipseHardRva = 0;
};
CircleRasterizerResolvedInfo ResolveCircleRasterizerInfoForTests(
    uintptr_t base, uintptr_t renderDabRva, uintptr_t textBegin, uintptr_t textEnd) noexcept;
void SetColorMixTestOverrideForTests(
    bool enable, const void* stV2 = nullptr, const void* extV3 = nullptr,
    float mixSoftness = -1.0f, bool applyMicroGlaze = false, double initSpacingD = 0.0) noexcept;
bool TryCircleWetM2ForTests(
    void* ctx, const int32_t dabRect[4],
    double rx, double ry, double sinA, double cosA, double aaWidth) noexcept;
bool IsCompanionGpuActiveNotifiedForTests() noexcept;
void SetCompanionGpuActiveNotifiedForTests(bool active) noexcept;
bool ShouldPostApplyCpuNormTransForTests(bool needCpuNormTrans) noexcept;
} // namespace TestApi

} // namespace BrushLabVramHost
