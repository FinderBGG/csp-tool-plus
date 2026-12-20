#pragma once
// Phase 2.2 Hardware D3D11 VRAM-Resident Dab Accumulation Engine.
// Eliminates per-dab and per-tile synchronous Map(READ) stalls by accumulating
// consecutive dabs strictly in-order on VRAM-resident tiles (VramTilePool),
// flushing dirty tiles back to RAM only at display-pace ticks, stroke end, or
// explicit host consistency barriers (B1/B2/B3/B4).

#include <d3d11.h>
#include <dxgi.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#pragma comment(lib, "user32.lib")

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <emmintrin.h>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include "VramTilePool.h"
#include "VramDabShader.h"
#include <VramDabShaderBytecode.gen.h>
#include "VramPerceptualLut.h"

namespace BrushLabVram {

using Microsoft::WRL::ComPtr;
using Row = BrushGpuCompute::Row;

inline constexpr size_t kTipCacheSlots = 32;
inline constexpr size_t kPaperCacheSlots = 4;

// Phase 2.4 / Phase 5 Tip Sampling Quality Mode:
//   Exact      (0): Strict 0-LSB bit-exact CSP native 2x2 HQ / 1x1 Non-HQ sampling (default).
//   MipmapFast (1): Lanczos-3 prefiltered pyramid + fast trilinear for >=256px downscaled tips (rho >= 1.75).
//   CrispPS    (2): PS-grade crisp sampling for all HQ tips >=16px: 5-Tap Catmull-Rom Bicubic (rho <= 1.25)
//                   + Lanczos-3 trilinear with -0.30 sharp LOD bias (rho > 1.25).
enum class TipSamplingMode : uint8_t {
    Exact = 0,
    MipmapFast = 1,
    CrispPS = 2,
};

struct VramMemoryBudget {
    uint32_t tier = 0;               // 0=Low(<3GB), 1=Medium(3-6GB), 2=High(>=6GB)
    uint64_t dedicatedVramBytes = 0;
    uint32_t maxSlots = 256;
    size_t maxVramBytes = 128ULL * 1024ULL * 1024ULL;
    uint32_t dirtyPressureSlots = 192;
    uint32_t maxDabTiles = 256;
    uint32_t readbackBatchTiles = 64;
    size_t tipCacheMaxBytes = 64ULL * 1024ULL * 1024ULL;
    size_t maxTipPixels = 4ULL * 1024ULL * 1024ULL;
};

inline VramMemoryBudget MakeBudgetForTier(uint32_t tier, uint64_t dedicatedVramBytes) noexcept {
    VramMemoryBudget b{};
    b.tier = tier > 2u ? 2u : tier;
    b.dedicatedVramBytes = dedicatedVramBytes;
    if (b.tier >= 2u) {
        b.maxSlots = 1024;
        b.maxVramBytes = 512ULL * 1024ULL * 1024ULL;
        b.dirtyPressureSlots = 768;
        b.maxDabTiles = 1024;
        b.readbackBatchTiles = 256;
        b.tipCacheMaxBytes = 256ULL * 1024ULL * 1024ULL;
        b.maxTipPixels = 16ULL * 1024ULL * 1024ULL;
    } else if (b.tier == 1u) {
        b.maxSlots = 512;
        b.maxVramBytes = 256ULL * 1024ULL * 1024ULL;
        b.dirtyPressureSlots = 384;
        b.maxDabTiles = 512;
        b.readbackBatchTiles = 128;
        b.tipCacheMaxBytes = 128ULL * 1024ULL * 1024ULL;
        b.maxTipPixels = 16ULL * 1024ULL * 1024ULL;
    } else {
        b.maxSlots = 256;
        b.maxVramBytes = 128ULL * 1024ULL * 1024ULL;
        b.dirtyPressureSlots = 192;
        b.maxDabTiles = 256;
        b.readbackBatchTiles = 64;
        b.tipCacheMaxBytes = 64ULL * 1024ULL * 1024ULL;
        b.maxTipPixels = 4ULL * 1024ULL * 1024ULL;
    }
    return b;
}

inline VramMemoryBudget DetectVramMemoryBudget(ID3D11Device* dev) noexcept {
    uint64_t dedicated = 0;
    if (dev) {
        ComPtr<IDXGIDevice> dxgiDev;
        if (SUCCEEDED(dev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(dxgiDev.GetAddressOf()))) && dxgiDev) {
            ComPtr<IDXGIAdapter> adapter;
            if (SUCCEEDED(dxgiDev->GetAdapter(adapter.GetAddressOf())) && adapter) {
                DXGI_ADAPTER_DESC desc{};
                if (SUCCEEDED(adapter->GetDesc(&desc))) {
                    dedicated = static_cast<uint64_t>(desc.DedicatedVideoMemory);
                }
            }
        }
    }
    constexpr uint64_t k3GB = 3ULL * 1024ULL * 1024ULL * 1024ULL;
    constexpr uint64_t k6GB = 6ULL * 1024ULL * 1024ULL * 1024ULL;
    const uint32_t tier = (dedicated >= k6GB) ? 2u : (dedicated >= k3GB ? 1u : 0u);
    return MakeBudgetForTier(tier, dedicated);
}

// Deterministic 32-slot tip cache LRU + byte-budget policy shared identically by
// VramHostEngine::gpuTipMirror_ and VramDabDevice::tipCache_ so async hot-binds never drift!
struct TipCacheSlotMeta {
    uint64_t id = 0;
    size_t count = 0;
    size_t allocBytes = 0;
    uint64_t lastUse = 0;
};

inline size_t ComputeTipAllocBytes(size_t pixelCount) noexcept {
    // Texture2D<uint> allocates exact w*h*4 bytes (frees bloat immediately when replaced by smaller tip).
    return pixelCount * sizeof(uint32_t);
}

inline bool PlanTipCacheBind(std::array<TipCacheSlotMeta, kTipCacheSlots>& slots,
                             uint64_t& clock, size_t maxBytes,
                             uint64_t tipId, size_t pixelCount,
                             size_t& outSlot, bool& outWasLruEvict,
                             std::vector<size_t>& outBudgetEvicts) noexcept {
    outBudgetEvicts.clear();
    outWasLruEvict = false;
    if (!tipId || !pixelCount) return false;
    for (size_t i = 0; i < slots.size(); ++i) {
        if (slots[i].id == tipId && slots[i].count == pixelCount) {
            slots[i].lastUse = ++clock;
            outSlot = i;
            return true;
        }
    }
    size_t victim = 0;
    uint64_t oldest = UINT64_MAX;
    for (size_t i = 0; i < slots.size(); ++i) {
        if (slots[i].id == 0) { victim = i; break; }
        if (slots[i].lastUse < oldest) { oldest = slots[i].lastUse; victim = i; }
    }
    outWasLruEvict = (slots[victim].id != 0);
    slots[victim].allocBytes = ComputeTipAllocBytes(pixelCount);
    slots[victim].id = tipId;
    slots[victim].count = pixelCount;
    slots[victim].lastUse = ++clock;
    outSlot = victim;

    if (maxBytes > 0) {
        size_t totalBytes = 0;
        for (const auto& s : slots) totalBytes += s.allocBytes;
        while (totalBytes > maxBytes) {
            size_t drop = slots.size();
            uint64_t dropOldest = UINT64_MAX;
            for (size_t i = 0; i < slots.size(); ++i) {
                if (i == victim || slots[i].allocBytes == 0) continue;
                const uint64_t rank = (slots[i].id == 0) ? 0ULL : slots[i].lastUse;
                if (drop == slots.size() || rank < dropOldest) {
                    drop = i;
                    dropOldest = rank;
                }
            }
            if (drop == slots.size()) break;
            totalBytes -= slots[drop].allocBytes;
            slots[drop] = {};
            try { outBudgetEvicts.push_back(drop); } catch (...) {}
        }
    }
    return false;
}

struct DabDeviceStats {
    uint64_t dabRowDispatches = 0;
    uint64_t dab2DDispatches = 0;
    uint64_t dab2DMergedDispatches = 0;
    uint64_t dab2DPerTileDispatches = 0;
    uint64_t dab2DMipDispatches = 0;
    uint64_t tipMipBuilds = 0;
    uint64_t paperMipBuilds = 0;
    uint64_t pingPongOverlaps = 0;
    uint64_t multiDabBatches = 0;
    uint64_t multiDabDabsCoalesced = 0;
    uint64_t multiDabCrossTipBatches = 0;
    uint64_t rowsDispatched = 0;
    uint64_t pixelsDispatched = 0;
    uint64_t tipUploads = 0;
    uint64_t tipReuses = 0;
    uint64_t tipLruEvictions = 0;
    uint64_t tipBudgetEvictions = 0;
    uint64_t paperUploads = 0;
    uint64_t paperReuses = 0;
    uint64_t gpuSyncFlushes = 0;     // Number of actual Map(READ) GPU->CPU syncs!
    uint64_t gpuTilesReadBack = 0;
    uint64_t gpuClearDispatches = 0;
    uint64_t ringDiscards = 0;
    uint64_t wetM3Dispatches = 0;
    uint64_t wetM3PerceptualDispatches = 0;
    uint64_t wetM3SamplerBytesRead = 0;
    uint64_t wetM2Dispatches = 0;
    uint64_t wetM2PerceptualDispatches = 0;
    uint64_t wetM2SamplerBytesRead = 0;
    uint64_t wetM2UnderlayUploads = 0;
    uint64_t wetM2UnderlayHits = 0;
    uint64_t wetM2AsyncUnderlayMisses = 0;
    uint64_t colorMixReservoirDispatches = 0;
    uint64_t colorMixReservoirCoalescedSkips = 0;
    uint64_t wetM1Dispatches = 0;
    uint64_t wetM1PerceptualDispatches = 0;
    uint64_t blurGenCarryDispatches = 0;
    uint64_t blurGenCarryHostSyncs = 0;
    uint64_t blurGenSpatialDispatches = 0;
    uint64_t strokeCompositeDispatches = 0;
    uint64_t strokeCompositeTiles = 0;
    uint64_t strokeCompositeBaseHits = 0;
    uint64_t strokeCompositeBaseUploads = 0;
    uint64_t strokeCompositeDestDeferred = 0;
    uint64_t strokeCompositeDestFlushes = 0;
    uint64_t precompiledShaderHits = 0;
    uint64_t runtimeShaderCompiles = 0;
    double totalDispatchSubmitUs = 0.0;
    double totalReadbackSyncUs = 0.0;
    double totalUploadUs = 0.0;
};

// Phase 11: Async Hardware Auto-Calibrator metrics & auto-tuned runtime thresholds.
struct HardwareCalibration {
    bool completed = false;
    uint32_t readbackMBps = 0;              // Measured PCIe VRAM->RAM staging readback MB/s
    uint32_t fillMPixPerSec = 0;            // Measured GPU compute fillrate MPix/s
    uint32_t pingPongThresholdTiles = 12;   // Auto-tuned Ping-Pong split threshold (8 / 12 / 16)
    uint32_t microCoalesceUs = 180;         // Auto-tuned heavy-dab micro-coalesce window (us)
    uint32_t megaCoalesceUs = 350;          // Auto-tuned mega-dab (>=9 tiles) coalesce window (us)
    uint32_t displayRefreshHz = 60;         // Primary monitor refresh rate
    uint32_t recommendedCompositePaceMs = 14; // Clamped [8, 16] ms
};

// One tile-backed row slice for Mode A (SubmitDabRows).
struct TileRowSubmission {
    TileKey key{};
    HostTileView host{};
    Row row{};           // geometry[0] ignored/overwritten with VRAM tilePool pixel index!
    int32_t localX = 0;  // x inside tile [0..tileW)
    int32_t localY = 0;  // y inside tile [0..tileH)
};

// Tile provider callback for Mode B (SubmitDab2D): given tile grid cell (tileL, tileT, tileW, tileH),
// fills HostTileView and returns true if that tile exists inside the canvas.
#pragma warning(push)
#pragma warning(disable:4324)
struct Dab2DSubmission {
    Dab2DDesc desc{};
    uintptr_t alphaImage = 0;
    uintptr_t colorImage = 0;
};

// Direct per-tile Mode B job (used by VramHostEngine::TryAxis2D / TryQuad2D).
struct SingleTileDab2D {
    Dab2DDesc desc{};
    TileKey key{};
    HostTileView host{};
};

// Direct per-tile Mode M3 Wet-Mix job (16-bit RGBA+Alpha + optional 16-bit stroke mask).
struct SingleTileWetM3 {
    DabWetM3Desc desc{};
    TileKey key{};
    WetHostTileView host{};
};

// Direct per-tile Mode M2 Running Color / Watercolor job (16-bit stroke alpha+color + read-only 8-bit underlay).
struct SingleTileWetM2 {
    DabWetM2Desc desc{};
    TileKey key{};
    WetHostTileView host{};
    bool hasUnderlay = false;
    UnderlayTileKey underlayKey{};
    UnderlayHostTileView underlayHost{};
};

// Direct per-tile Mode M1 Blur / Color-Stretch / Smudge job (16-bit RGBA+Alpha + optional 16-bit stroke mask).
struct SingleTileWetM1 {
    DabWetM1Desc desc{};
    TileKey key{};
    WetHostTileView host{};
};

// Phase 15A: Input tile reference for GPU Mode M1 BlurGenCarry (0 B1 readbacks).
struct BlurGenCarryTileInput {
    TileKey key{};
    WetHostTileView host{};
};

// Phase 14: GPU StrokeToLayer Composite parameters & per-tile descriptor.
struct StrokeCompositeParams {
    uint32_t blendMode = 0;         // CSP comp+0x19c (0,1,2,7,8,11,14,27)
    uint32_t opacity = 32768;       // CSP comp+0x1a4 (0..32768)
    uint32_t alphaWriteEnabled = 1; // CSP comp+0x1a0 (1=normal, 0=AlphaLock)
    uint32_t constR = 0;
    uint32_t constG = 0;
    uint32_t constB = 0;
    uint32_t usePerPixelStrokeColor = 0; // Phase 22B: 1 = read BGRX from gStrokePool[idx].y (comp+0x168 != 0)
    uint32_t dualActive = 0;             // Phase 24A: 1 = combine primary & secondary dual brush alpha masks
    uint32_t dualBlendMode = 0;          // Phase 24A: CSP comp+0x188 dual combine mode (0..12)
    uint32_t colorMixPaintMode = 0;          // ColorMix brush paint mode for Normal blend (0=Normal 0-LSB, 1=Vivid, 2=Deep, 3=Multiply)
    uint32_t useColorMixSelfMixedColor = 0;  // 1 = read per-pixel bristle-carry bristle-mixed color from gStrokePool[idx].y
    uint32_t normalizeTransparent = 0;   // 1 = "通常化透明像素" (Normal landing on baseA==0, Porter-Duff on 0<baseA<255)
    uint32_t colorMixingQ15 = 14746u;   // ColorMix bristle-carry Blending in Q15 (for Dab-0 fallback)
    uint32_t normTransNonTs = 0;         // 1 = ColorMix non-[TS] mode for the 8 special blend modes
    uint32_t colorMixSoftOpaqueCap = 0;      // 1 = Watercolor/Blur stroke-end/opacity control softening in Dab-0 fallback
    uint32_t useWetPoolM2Stroke = 0;     // 1 = read WetM2/ColorMix 16-bit stroke alpha+color from gWetPool (t4)
    uint32_t useWet16Direct = 0;         // 1 = Wet16 Direct compositor (CSP 0x27d5d20 / UDM 0x2039380: M3/M1)
    uint32_t enableWetM2Dither = 0;      // 1 = IGN 16->8 dither for Vivid/Deep WetM2 (0 = 0-LSB native CSP)
};

// GPU per-dab ColorMix bristle-carry brush-tip state update descriptor (zero GPU->CPU readback).
struct ColorMixTipUpdateJob {
    int32_t  clipX = 0;
    int32_t  clipY = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t mode = 0;
    uint32_t fgColorBgr = 0;
    uint32_t resetState = 0;
    uint32_t strokeOpacity15 = 32768u;
    float    blending = 0.45f;
    float    dilution = 0.0f;
    float    persistence = 0.55f;
    float    steps = 1.0f;
    uint32_t epochTag = 0;
    uint32_t tipFlags = 0;               // bit0=softOpaqueCap, bit1=preserveOpacity, bit2=keepOpacity, bit3=wcD0Fill, bit4=strokeEndFlush, bit5=pressureBlend, bit6=pressureDilute, bit7=transparentFg, bit8=hasTipMask
    float    pressure = 1.0f;
    float    minPressure = 0.0f;
    float    maxAlpha = 1.0f;
    uint32_t tipW = 0;
    uint32_t tipH = 0;
    uint32_t tipClampBits = 0;
    int32_t  tipRefX = 0;
    int32_t  tipRefY = 0;
    int32_t  tipOrigin0X = 0;
    int32_t  tipOrigin0Y = 0;
    int32_t  tipStepX0 = 0;
    int32_t  tipStepY0 = 0;
    int32_t  tipRowStepX0 = 0;
    int32_t  tipRowStepY0 = 0;
};

struct ColorMixPrefetchBaseTile {
    UnderlayTileKey key{};
    UnderlayHostTileView host{};
};

struct StrokeCompositeTileInput {
    TileKey strokeKey{};            // Resident key inside VramTilePool (StrokeAlphaImage); alphaImage==0 allowed if hasDualStroke
    TileKey wetStrokeKey{};         // Resident key inside VramWetTilePool when useWetPoolM2Stroke or useWet16Direct
    int32_t subX0 = 0;              // Clipped sub-rect start X in stroke tile [0..strokeKey.width)
    int32_t subY0 = 0;              // Clipped sub-rect start Y in stroke tile [0..strokeKey.height)
    uint32_t subW = 0;
    uint32_t subH = 0;

    // Phase 24A: Optional Secondary Dual Brush resident tile inside VramTilePool
    bool hasDualStroke = false;
    TileKey dualStrokeKey{};
    int32_t dualSubX0 = 0;
    int32_t dualSubY0 = 0;

    // Optional read-only BaseLayer tile (hasBase == false means Blank Base tile)
    bool hasBase = false;
    UnderlayTileKey baseKey{};
    UnderlayHostTileView baseHost{};
    int32_t baseSubX0 = 0;
    int32_t baseSubY0 = 0;

    // Destination Layer tile (pinned on HostThread before worker runs!)
    uint8_t* destAlphaData = nullptr; // byte-per-pixel alpha plane at (destSubX0, destSubY0)
    int32_t destAlphaPitch = 0;
    uint8_t* destColorData = nullptr; // 4-byte BGRX color plane at (destSubX0, destSubY0)
    int32_t destColorPitch = 0;
    uintptr_t destPagedBlock = 0;

    // Phase 20A (Phase 14B): Optional full-tile origin pointers & geometry for VRAM DestLayer residency.
    uint8_t* destTileAlphaBase = nullptr; // byte-per-pixel alpha plane at tile (0, 0)
    uint8_t* destTileColorBase = nullptr; // 4-byte BGRX color plane at tile (0, 0)
    uint32_t destTileW = 0;
    uint32_t destTileH = 0;
    int32_t destSubX0 = 0;
    int32_t destSubY0 = 0;

    // Optional 8-bit selection mask sub-rect packed tightly (subW * subH bytes) inside maskBytes
    bool hasMask = false;
    uint32_t maskOffsetBytes = 0;
};
#pragma warning(pop)

class VramDabDevice {
public:
    static constexpr uint32_t kDestPoolMaxSlots = 64;

    // Pre-create WetM3/WetM2/WetM1 compute shaders & small CB/ring buffers from precompiled DXBC
    // ahead of the first Base Color Mixing mode switch (<1 MB incremental VRAM; reuses wetPool/underlayPool).
    void PrewarmWetResources() {
        EnsureWetPoolInitialized();
        EnsureWetM2Initialized();
        EnsureColorMixReservoirInitialized();
        EnsureWetM1Initialized();
    }

    void ResetColorMixReservoir() noexcept {
        colorMixResValid_ = false;
    }

    explicit VramDabDevice(PoolConfig poolCfg = {}, ID3D11Device* externalDevice = nullptr,
                           ID3D11DeviceContext* externalContext = nullptr) {
        if (externalDevice && externalContext) {
            device_ = externalDevice;
            context_ = externalContext;
        } else {
            D3D_FEATURE_LEVEL level{};
            CheckHr(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                                      D3D11_SDK_VERSION, &device_, &level, &context_));
            if (level < D3D_FEATURE_LEVEL_11_0) throw E_NOINTERFACE;
        }
        CompileShaders();
        InitBudgetAndBuffers(poolCfg);
    }

    VramDabDevice(const VramDabDevice&) = delete;
    VramDabDevice& operator=(const VramDabDevice&) = delete;

    const VramTilePool& Pool() const noexcept { return *pool_; }
    VramTilePool& MutablePool() noexcept { return *pool_; }
    const VramWetTilePool* WetPool() const noexcept { return wetPool_.get(); }
    VramWetTilePool* MutableWetPool() noexcept { return wetPool_.get(); }
    PoolStats CombinedPoolStats() const noexcept {
        PoolStats s = pool_->Stats();
        if (wetPool_) {
            const PoolStats& w = wetPool_->Stats();
            s.tileHits += w.tileHits;
            s.tileMisses += w.tileMisses;
            s.blankFastInits += w.blankFastInits;
            s.nonBlankUploads += w.nonBlankUploads;
            s.uploadBytes += w.uploadBytes;
            s.lruEvictions += w.lruEvictions;
            s.lruBatchEvictions += w.lruBatchEvictions;
            s.dirtyEvictionFlushes += w.dirtyEvictionFlushes;
            s.batchedFlushes += w.batchedFlushes;
            s.flushedTiles += w.flushedTiles;
            s.readbackBytes += w.readbackBytes;
            s.barrierReadFlushes += w.barrierReadFlushes;
            s.barrierUndoFlushes += w.barrierUndoFlushes;
            s.barrierWriteInvalidates += w.barrierWriteInvalidates;
            s.abortedDiscards += w.abortedDiscards;
        }
        return s;
    }
    uint32_t TotalDirtyCount() const noexcept {
        return pool_->DirtyCount() +
               (wetPool_ ? wetPool_->DirtyCount() : 0u) +
               DestDirtyCount();
    }
    uint32_t TotalOccupiedCount() const noexcept {
        return pool_->OccupiedCount() +
               (wetPool_ ? wetPool_->OccupiedCount() : 0u) +
               (underlayPool_ ? underlayPool_->OccupiedCount() : 0u) +
               DestOccupiedCount();
    }
    const VramMemoryBudget& Budget() const noexcept { return budget_; }
    uint32_t UnderlayPoolMaxSlots() const noexcept { return underlayPool_ ? underlayPool_->MaxSlots() : 0u; }
    void SetTipSamplingMode(uint8_t mode) noexcept {
        tipSamplingMode_ = (mode >= 2u) ? TipSamplingMode::CrispPS
                         : (mode == 1u) ? TipSamplingMode::MipmapFast
                                        : TipSamplingMode::Exact;
    }
    uint8_t GetTipSamplingMode() const noexcept { return static_cast<uint8_t>(tipSamplingMode_); }
    void SetMipmapEnabled(bool on) noexcept {
        tipSamplingMode_ = on ? TipSamplingMode::MipmapFast : TipSamplingMode::Exact;
    }
    bool MipmapEnabled() const noexcept { return tipSamplingMode_ != TipSamplingMode::Exact; }
    const DabDeviceStats& Stats() const noexcept { return stats_; }
    void ResetStats() noexcept {
        const uint64_t preHits = stats_.precompiledShaderHits;
        const uint64_t rtComps = stats_.runtimeShaderCompiles;
        stats_ = {};
        stats_.precompiledShaderHits = preHits;
        stats_.runtimeShaderCompiles = rtComps;
        pool_->MutableStats() = {};
        if (wetPool_) wetPool_->MutableStats() = {};
    }

    void ResetTextureCacheIds() noexcept {
        for (size_t i = 0; i < tipCache_.size(); ++i) {
            ReleaseTipSlotBuffer(i);
            tipMeta_[i] = {};
        }
        tipClock_ = 0;
        for (auto& e : paperCache_) {
            e.id = 0;
            e.count = 0;
            e.texW = 0;
            e.texH = 0;
            e.lastUse = 0;
            e.tex.Reset();
            e.srv.Reset();
            e.mipTex.Reset();
            e.mipSrv.Reset();
            e.mipTipMode = UINT32_MAX;
            e.mipReady = false;
        }
        maskCache_.id = 0;
        maskCache_.lastUse = 0;
        maskActive_ = false;
        boundPipeline_ = BoundPipeline::None;
        boundTipSrv_ = nullptr;
        boundExtraTipSrvs_.fill(nullptr);
        boundPaperSrv_ = nullptr;
        boundPaperMipSrv_ = nullptr;
        boundMaskSrv_ = nullptr;
        boundWetM2ResSrv_ = nullptr;
    }

    // Bind or upload 1-bit MSB-first selection/clipping mask words (for t3).
    void BindMask(uint64_t maskId, const std::vector<uint32_t>& maskWords) {
        if (!maskId || maskWords.empty()) {
            ClearMask();
            return;
        }
        if (maskCache_.id == maskId && maskCache_.count == maskWords.size() && maskCache_.srv) {
            maskCache_.lastUse = ++texClock_;
            maskActive_ = true;
            return;
        }
        UploadStructuredU32(maskCache_, maskId, maskWords);
        maskActive_ = true;
    }

    void ClearMask() noexcept {
        maskActive_ = false;
    }

    // Fast bind of an already-resident tip Texture2D by ID (zero pixel copy on hot async dabs).
    int32_t FindCachedTipSlot(uint64_t tipId) noexcept {
        if (!tipId) return -1;
        for (size_t i = 0; i < tipCache_.size(); ++i) {
            auto& entry = tipCache_[i];
            if (entry.id == tipId && tipMeta_[i].id == tipId && entry.srv) {
                const uint64_t tick = ++tipClock_;
                entry.lastUse = tick;
                tipMeta_[i].lastUse = tick;
                return static_cast<int32_t>(i);
            }
        }
        return -1;
    }

    bool BindCachedTip(uint64_t tipId) noexcept {
        const int32_t slot = FindCachedTipSlot(tipId);
        if (slot < 0) return false;
        activeTipSlot_ = static_cast<size_t>(slot);
        ++stats_.tipReuses;
        return true;
    }

    // Bind or upload 2D Swizzled Texture2D<uint> tip (32-slot LRU + deterministic byte-budget mirror).
    void BindTip(uint64_t tipId, uint32_t w, uint32_t h, const std::vector<uint32_t>& tipPixels) {
        if (!tipId || !w || !h || w > 16384u || h > 16384u || tipPixels.size() != size_t(w) * size_t(h)) {
            throw E_INVALIDARG;
        }
        size_t slotIdx = 0;
        bool wasLruEvict = false;
        tipBudgetEvictScratch_.clear();
        const bool hit = PlanTipCacheBind(tipMeta_, tipClock_, budget_.tipCacheMaxBytes,
                                          tipId, tipPixels.size(), slotIdx, wasLruEvict, tipBudgetEvictScratch_);
        if (hit && tipCache_[slotIdx].srv && tipCache_[slotIdx].texW == w && tipCache_[slotIdx].texH == h) {
            tipCache_[slotIdx].lastUse = tipMeta_[slotIdx].lastUse;
            activeTipSlot_ = slotIdx;
            ++stats_.tipReuses;
            return;
        }
        for (size_t dropIdx : tipBudgetEvictScratch_) {
            ReleaseTipSlotBuffer(dropIdx);
            ++stats_.tipBudgetEvictions;
        }
        if (wasLruEvict) {
            ++stats_.tipLruEvictions;
        }
        UploadTip2DWithOomRetry(slotIdx, tipId, w, h, tipPixels);
        tipCache_[slotIdx].lastUse = tipMeta_[slotIdx].lastUse;
        activeTipSlot_ = slotIdx;
        ++stats_.tipUploads;
    }

    // Fast bind of an already-resident paper Texture2D by ID (zero pixel copy on hot async dabs).
    bool BindCachedPaper(uint64_t paperId) noexcept {
        if (!paperId) return false;
        for (size_t i = 0; i < paperCache_.size(); ++i) {
            auto& entry = paperCache_[i];
            if (entry.id == paperId && entry.srv) {
                entry.lastUse = ++texClock_;
                activePaperSlot_ = i;
                ++stats_.paperReuses;
                return true;
            }
        }
        return false;
    }

    // Bind or upload 2D Swizzled Texture2D<uint> paper (cached by stable content ID + dimensions).
    void BindPaper(uint64_t paperId, uint32_t w, uint32_t h, const std::vector<uint32_t>& paperPixels) {
        if (!paperId || !w || !h || w > 16384u || h > 16384u || paperPixels.size() != size_t(w) * size_t(h)) {
            throw E_INVALIDARG;
        }
        for (size_t i = 0; i < paperCache_.size(); ++i) {
            auto& entry = paperCache_[i];
            if (entry.id == paperId && entry.texW == w && entry.texH == h && entry.srv) {
                entry.lastUse = ++texClock_;
                activePaperSlot_ = i;
                ++stats_.paperReuses;
                return;
            }
        }
        size_t victim = 0;
        uint64_t oldest = UINT64_MAX;
        for (size_t i = 0; i < paperCache_.size(); ++i) {
            if (!paperCache_[i].srv || paperCache_[i].id == 0) { victim = i; break; }
            if (paperCache_[i].lastUse < oldest) { oldest = paperCache_[i].lastUse; victim = i; }
        }
        UploadTexture2DU32(paperCache_[victim], paperId, w, h, paperPixels);
        activePaperSlot_ = victim;
        ++stats_.paperUploads;
    }

    // -------------------------------------------------------------------------
    // ColorMix bristle-carry VRAM Brush-Tip Bristle State (zero GPU->CPU readback stalls!)
    // -------------------------------------------------------------------------
    void ResetColorMixTipState(bool clearBaseImg = true) noexcept {
        if (colorMixTipStateBuf_ && context_) {
            const uint32_t zeroState[12] = {};
            context_->UpdateSubresource(colorMixTipStateBuf_.Get(), 0, nullptr, zeroState, 0, 0);
        }
        colorMixTipHadBase_ = false;
        if (clearBaseImg) {
            activeStrokeBaseImg_ = 0u;
        }
    }

    void SetActiveStrokeBaseImg(uintptr_t baseImg) noexcept {
        if (baseImg != 0u && activeStrokeBaseImg_ == 0u) {
            activeStrokeBaseImg_ = baseImg;
            if (!colorMixTipHadBase_) {
                // Dab 0 ran before BaseLayer was uploaded; reset so Dab 1 seeds cleanly from BaseLayer!
                ResetColorMixTipState(/*clearBaseImg=*/false);
            }
        } else if (baseImg != 0u) {
            activeStrokeBaseImg_ = baseImg;
        }
    }

    void PrefetchColorMixBaseTiles(const std::vector<ColorMixPrefetchBaseTile>& tiles) {
        if (tiles.empty()) return;
        EnsureUnderlayPoolOnly();
        if (!underlayPool_ || !underlayPoolBuf_) return;
        for (const auto& pt : tiles) {
            if (!pt.host.alphaData || !pt.host.colorData || !pt.key.width || !pt.key.height) continue;
            bool wasMiss = false;
            const int32_t slotIdx = underlayPool_->Acquire(pt.key, pt.host.pagedBlock, pt.host.gen, wasMiss);
            if (slotIdx < 0 || !wasMiss) continue;
            const uint32_t uSlot = static_cast<uint32_t>(slotIdx);
            const bool isBlank = PackHostUnderlayTileToU32(pt.host, pt.key.width, pt.key.height, underlayUploadScratch_);
            if (isBlank) {
                underlayPool_->MarkBlank(uSlot);
                continue;
            }
            const uint32_t slotBasePixel = static_cast<uint32_t>(uint64_t(uSlot) * underlayPool_->SlotStridePixels());
            const UINT byteOffset = static_cast<UINT>(uint64_t(slotBasePixel) * sizeof(uint32_t));
            const UINT byteSize = static_cast<UINT>(uint64_t(pt.key.width) * uint64_t(pt.key.height) * sizeof(uint32_t));
            D3D11_BOX dstBox{byteOffset, 0, 0, byteOffset + byteSize, 1, 1};
            context_->UpdateSubresource(underlayPoolBuf_.Get(), 0, &dstBox, underlayUploadScratch_.data(), 0, 0);
            ++stats_.strokeCompositeBaseUploads;
        }
    }

    void DispatchColorMixTipUpdate(const ColorMixTipUpdateJob& job, const std::vector<SingleTileDab2D>& dabTiles) {
        if (!updateColorMixTipShader_ || !colorMixTipStateUav_ || !colorMixSampleCellsBuf_ || !tilePoolSrv_) return;
        if (job.mode == 0u || job.width == 0u || job.height == 0u) return;

        colorMixSampleCellsScratch_.clear();
        for (const auto& t : dabTiles) {
            if (colorMixSampleCellsScratch_.size() >= kMaxColorMixSampleCells) break;
            bool dup = false;
            for (const auto& existing : colorMixSampleCellsScratch_) {
                if (existing.strokeL == t.key.tileL && existing.strokeT == t.key.tileT &&
                    existing.strokeW == t.key.width && existing.strokeH == t.key.height) {
                    dup = true;
                    break;
                }
            }
            if (dup) continue;
            ColorMixSampleCell c{};
            c.strokeSlot = pool_->Find(t.key);
            c.strokeL = t.key.tileL;
            c.strokeT = t.key.tileT;
            c.strokeW = t.key.width;
            c.strokeH = t.key.height;
            c.underlaySlot = -1;
            if (activeStrokeBaseImg_ != 0u && underlayPool_) {
                UnderlayTileKey uk{activeStrokeBaseImg_, t.key.tileL, t.key.tileT, t.key.width, t.key.height};
                int32_t uSlot = underlayPool_->FindByKey(uk);
                if (uSlot < 0) {
                    const int32_t midX = t.desc.clipX + int32_t(t.desc.width / 2u);
                    const int32_t midY = t.desc.clipY + int32_t(t.desc.height / 2u);
                    uSlot = underlayPool_->FindCovering(activeStrokeBaseImg_, midX, midY, uk);
                }
                if (uSlot >= 0) {
                    if (underlayPool_->Slot(static_cast<uint32_t>(uSlot)).allBlank) {
                        c.underlaySlot = -2;
                    } else {
                        c.underlaySlot = uSlot;
                        c.underlayL = uk.tileL;
                        c.underlayT = uk.tileT;
                        c.underlayW = uk.width;
                        c.underlayH = uk.height;
                    }
                }
            }
            colorMixSampleCellsScratch_.push_back(c);
        }
        ColorMixTipUpdateJob effJob = job;
        if (!dabTiles.empty() && tipCache_[activeTipSlot_].srv &&
            dabTiles[0].desc.tipW > 0u && dabTiles[0].desc.tipH > 0u) {
            const auto& d0 = dabTiles[0].desc;
            effJob.tipFlags    |= 256u; // hasTipMask: exact bristle-carry model 1-bit tip pattern mask
            effJob.tipW         = d0.tipW;
            effJob.tipH         = d0.tipH;
            effJob.tipClampBits = (d0.clampX ? 1u : 0u) | (d0.clampY ? 2u : 0u) | (d0.nonHq ? 4u : 0u);
            effJob.tipRefX      = d0.clipX;
            effJob.tipRefY      = d0.clipY;
            effJob.tipOrigin0X  = d0.origin0X;
            effJob.tipOrigin0Y  = d0.origin0Y;
            effJob.tipStepX0    = d0.nonHq ? d0.stepX0 : (d0.stepX0 * 2);
            effJob.tipStepY0    = d0.nonHq ? d0.stepY0 : (d0.stepY0 * 2);
            effJob.tipRowStepX0 = d0.rowStepX0;
            effJob.tipRowStepY0 = d0.rowStepY0;
        }
        DispatchColorMixTipUpdateCells(effJob);
    }

    void DispatchColorMixTipUpdateRows(const ColorMixTipUpdateJob& job, const std::vector<TileRowSubmission>& dabRows) {
        if (!updateColorMixTipShader_ || !colorMixTipStateUav_ || !colorMixSampleCellsBuf_ || !tilePoolSrv_) return;
        if (job.mode == 0u || job.width == 0u || job.height == 0u) return;

        colorMixSampleCellsScratch_.clear();
        for (const auto& r : dabRows) {
            if (colorMixSampleCellsScratch_.size() >= kMaxColorMixSampleCells) break;
            bool dup = false;
            for (const auto& existing : colorMixSampleCellsScratch_) {
                if (existing.strokeL == r.key.tileL && existing.strokeT == r.key.tileT &&
                    existing.strokeW == r.key.width && existing.strokeH == r.key.height) {
                    dup = true;
                    break;
                }
            }
            if (dup) continue;
            ColorMixSampleCell c{};
            c.strokeSlot = pool_->Find(r.key);
            c.strokeL = r.key.tileL;
            c.strokeT = r.key.tileT;
            c.strokeW = r.key.width;
            c.strokeH = r.key.height;
            c.underlaySlot = -1;
            if (activeStrokeBaseImg_ != 0u && underlayPool_) {
                UnderlayTileKey uk{activeStrokeBaseImg_, r.key.tileL, r.key.tileT, r.key.width, r.key.height};
                int32_t uSlot = underlayPool_->FindByKey(uk);
                if (uSlot < 0) {
                    const int32_t midX = job.clipX + int32_t(job.width / 2u);
                    const int32_t midY = job.clipY + int32_t(job.height / 2u);
                    uSlot = underlayPool_->FindCovering(activeStrokeBaseImg_, midX, midY, uk);
                }
                if (uSlot >= 0) {
                    if (underlayPool_->Slot(static_cast<uint32_t>(uSlot)).allBlank) {
                        c.underlaySlot = -2;
                    } else {
                        c.underlaySlot = uSlot;
                        c.underlayL = uk.tileL;
                        c.underlayT = uk.tileT;
                        c.underlayW = uk.width;
                        c.underlayH = uk.height;
                    }
                }
            }
            colorMixSampleCellsScratch_.push_back(c);
        }
        DispatchColorMixTipUpdateCells(job);
    }

    // -------------------------------------------------------------------------
    // Mode A: Submit all rows of ONE dab (spanning arbitrary tiles) into VRAM!
    // NO sync readback! Executes in 1 Dispatch() per dab (unless tiny LRU pool forces split).
    // -------------------------------------------------------------------------
    void SubmitDabRows(const std::vector<TileRowSubmission>& dabRows,
                       const MaskDispatchParams* maskParams = nullptr,
                       uint32_t colorMixFlags = 0u,
                       uint32_t colorMixFgColorBgr = 0u,
                       uint32_t colorMixSelfMixGainQ15 = 32768u,
                       uint32_t colorMixPad = 0u) {
        if (dabRows.empty()) return;
        const uint64_t seq = ++submitSeq_;
        const uint64_t stridePx = pool_->SlotStridePixels();
        const MaskDispatchParams activeMask = maskParams ? *maskParams : MaskDispatchParams{};

        pendingRows_.clear();
        pendingRows_.reserve(dabRows.size());
        inBatchMask_.assign(pool_->MaxSlots(), uint8_t(0));
        uint32_t maxRowWidth = 0;
        uint64_t batchPixels = 0;

        auto flushPendingBatch = [&]() {
            if (pendingRows_.empty()) return;
            DispatchPendingRows(maxRowWidth, batchPixels, activeMask, colorMixFlags, colorMixFgColorBgr, colorMixSelfMixGainQ15, colorMixPad);
            pendingRows_.clear();
            std::fill(inBatchMask_.begin(), inBatchMask_.end(), uint8_t(0));
            maxRowWidth = 0;
            batchPixels = 0;
        };

        for (const auto& item : dabRows) {
            if (!item.row.geometry[1]) continue;
            // If acquiring would evict a slot already referenced in pendingRows_, dispatch pendingRows_ first!
            bool wasMiss = false;
            const int32_t slot = AcquireOrUploadTile(item.key, item.host, wasMiss,
                [&](uint32_t victimIdx) {
                    if (victimIdx < inBatchMask_.size() && inBatchMask_[victimIdx]) {
                        flushPendingBatch();
                    }
                    FlushSingleSlot(victimIdx);
                });
            if (slot < 0) throw E_INVALIDARG;
            const uint32_t uSlot = static_cast<uint32_t>(slot);
            inBatchMask_[uSlot] = 1u;

            Row gpuRow = item.row;
            const uint64_t dstPixel = uint64_t(uSlot) * stridePx +
                                      uint64_t(item.localY) * uint64_t(item.key.width) +
                                      uint64_t(item.localX);
            gpuRow.geometry[0] = static_cast<uint32_t>(dstPixel);
            pendingRows_.push_back(gpuRow);
            if (gpuRow.geometry[1] > maxRowWidth) maxRowWidth = gpuRow.geometry[1];
            batchPixels += gpuRow.geometry[1];

            pool_->MarkDirty(uSlot, item.localX, item.localY,
                             item.localX + int32_t(gpuRow.geometry[1]),
                             item.localY + 1, seq);

            if (pendingRows_.size() >= kRowRingCapacity) {
                flushPendingBatch();
            }
        }
        flushPendingBatch();
    }

    // -------------------------------------------------------------------------
    // Mode B: Submit ONE complete 2D dab directly (ZERO per-row CPU loop!).
    // Automatically subdivides if a giant dab touches more tiles than MaxSlots().
    // -------------------------------------------------------------------------
    template <class TileLookupFn>
    void SubmitDab2D(const Dab2DSubmission& sub, TileLookupFn&& lookupTile, bool allowMip = true) {
        const Dab2DDesc& full = sub.desc;
        if (!full.width || !full.height || !full.tileW || !full.tileH) return;
        const uint64_t seq = ++submitSeq_;

        const int32_t tileW = int32_t(full.tileW);
        const int32_t tileH = int32_t(full.tileH);
        auto floorDiv = [](int32_t a, int32_t b) noexcept -> int32_t {
            int32_t q = a / b;
            int32_t r = a % b;
            if (r < 0) --q;
            return q;
        };

        const int32_t gx0 = floorDiv(full.clipX, tileW);
        const int32_t gy0 = floorDiv(full.clipY, tileH);
        const int32_t gx1 = floorDiv(full.clipX + int32_t(full.width) - 1, tileW);
        const int32_t gy1 = floorDiv(full.clipY + int32_t(full.height) - 1, tileH);
        const uint32_t totalCols = uint32_t(gx1 - gx0 + 1);
        const uint32_t totalRows = uint32_t(gy1 - gy0 + 1);

        // Choose sub-block tile dimensions so every dispatch fits inside pool_->MaxSlots().
        const uint32_t maxSlots = pool_->MaxSlots();
        uint32_t chunkCols = (std::min)(totalCols, maxSlots);
        uint32_t chunkRows = (std::min)(totalRows, (std::max)(1u, maxSlots / chunkCols));

        for (uint32_t ry = 0; ry < totalRows; ry += chunkRows) {
            const uint32_t subRows = (std::min)(chunkRows, totalRows - ry);
            for (uint32_t rx = 0; rx < totalCols; rx += chunkCols) {
                const uint32_t subCols = (std::min)(chunkCols, totalCols - rx);
                const int32_t subOriginX = (gx0 + int32_t(rx)) * tileW;
                const int32_t subOriginY = (gy0 + int32_t(ry)) * tileH;
                const int32_t subEndX = subOriginX + int32_t(subCols) * tileW;
                const int32_t subEndY = subOriginY + int32_t(subRows) * tileH;

                const int32_t cL = (std::max)(full.clipX, subOriginX);
                const int32_t cT = (std::max)(full.clipY, subOriginY);
                const int32_t cR = (std::min)(full.clipX + int32_t(full.width), subEndX);
                const int32_t cB = (std::min)(full.clipY + int32_t(full.height), subEndY);
                if (cR <= cL || cB <= cT) continue;

                // Pre-check chunk misses and do 1 batched LRU eviction instead of N per-slot stalls.
                protectedSlotMask_.assign(pool_->MaxSlots(), uint8_t(0));
                uint32_t chunkMisses = 0;
                for (uint32_t ty = 0; ty < subRows; ++ty) {
                    for (uint32_t tx = 0; tx < subCols; ++tx) {
                        const int32_t tL = subOriginX + int32_t(tx) * tileW;
                        const int32_t tT = subOriginY + int32_t(ty) * tileH;
                        TileKey key{sub.alphaImage, sub.colorImage, tL, tT, full.tileW, full.tileH};
                        const int32_t existing = pool_->Find(key);
                        if (existing >= 0) protectedSlotMask_[static_cast<size_t>(existing)] = 1u;
                        else ++chunkMisses;
                    }
                }
                if (pool_->OccupiedCount() + chunkMisses > pool_->MaxSlots()) {
                    const uint32_t needFree = pool_->OccupiedCount() + chunkMisses - pool_->MaxSlots();
                    const uint32_t wantEvict = (std::max)(needFree, (std::min)(pool_->MaxSlots() / 4u, 32u));
                    EvictLruBatch(wantEvict, protectedSlotMask_);
                }

                tileGridScratch_.assign(size_t(subCols) * size_t(subRows), TileGridCell{});
                bool anyTile = false;
                for (uint32_t ty = 0; ty < subRows; ++ty) {
                    for (uint32_t tx = 0; tx < subCols; ++tx) {
                        const int32_t tL = subOriginX + int32_t(tx) * tileW;
                        const int32_t tT = subOriginY + int32_t(ty) * tileH;
                        HostTileView host{};
                        if (!lookupTile(tL, tT, full.tileW, full.tileH, host)) continue;

                        TileKey key{sub.alphaImage, sub.colorImage, tL, tT, full.tileW, full.tileH};
                        bool wasMiss = false;
                        const int32_t slot = AcquireOrUploadTile(key, host, wasMiss,
                            [&](uint32_t victimIdx) { FlushSingleSlot(victimIdx); });
                        if (slot < 0) throw E_INVALIDARG;
                        TileGridCell cell{};
                        cell.slot = slot;
                        cell.useCellOrigin = 0;
                        tileGridScratch_[size_t(ty) * size_t(subCols) + size_t(tx)] = cell;
                        anyTile = true;

                        const int32_t locX0 = (std::max)(0, cL - tL);
                        const int32_t locY0 = (std::max)(0, cT - tT);
                        const int32_t locX1 = (std::min)(tileW, cR - tL);
                        const int32_t locY1 = (std::min)(tileH, cB - tT);
                        pool_->MarkDirty(static_cast<uint32_t>(slot), locX0, locY0, locX1, locY1, seq);
                    }
                }
                if (!anyTile) continue;

                Dab2DDesc desc = full;
                const uint32_t dx = uint32_t(cL - full.clipX);
                const uint32_t dy = uint32_t(cT - full.clipY);
                desc.clipX = cL;
                desc.clipY = cT;
                desc.width = uint32_t(cR - cL);
                desc.height = uint32_t(cB - cT);
                // Advance 17.15 origins using unsigned wrapping math to match shader/scalar bit-for-bit!
                const uint32_t xMul = full.nonHq ? 1u : 2u;
                auto mulHiU32 = [](uint32_t a, uint32_t b) noexcept -> uint32_t {
                    return static_cast<uint32_t>((uint64_t(a) * uint64_t(b)) >> 32);
                };
                desc.origin0X = static_cast<int32_t>(uint32_t(full.origin0X) + uint32_t(full.stepX0) * (xMul * dx) + uint32_t(full.rowStepX0) * dy + mulHiU32(full.rowStepFracX0, dy));
                desc.origin0Y = static_cast<int32_t>(uint32_t(full.origin0Y) + uint32_t(full.stepY0) * (xMul * dx) + uint32_t(full.rowStepY0) * dy + mulHiU32(full.rowStepFracY0, dy));
                desc.origin2X = static_cast<int32_t>(uint32_t(full.origin2X) + uint32_t(full.stepX2) * (xMul * dx) + uint32_t(full.rowStepX2) * dy + mulHiU32(full.rowStepFracX2, dy));
                desc.origin2Y = static_cast<int32_t>(uint32_t(full.origin2Y) + uint32_t(full.stepY2) * (xMul * dx) + uint32_t(full.rowStepY2) * dy + mulHiU32(full.rowStepFracY2, dy));
                desc.gridOriginX = subOriginX;
                desc.gridOriginY = subOriginY;
                desc.gridCols = subCols;
                desc.gridRows = subRows;
                desc.slotStridePixels = static_cast<uint32_t>(pool_->SlotStridePixels());

                DispatchDab2D(desc, tileGridScratch_, allowMip);
                if (subCols * subRows > 1u) ++stats_.dab2DMergedDispatches;
                else ++stats_.dab2DPerTileDispatches;
            }
        }
    }

    // Direct Mode B dab batch: merges all uniform-tile-size interior tiles into ONE single
    // multi-tile Dispatch() using exact per-tile TileGridCell origins (0-LSB bit-exact with
    // CSP HookAxis/HookQuad), while safely dispatching any non-uniform edge tiles or tiny-LRU
    // overflow per-tile!
    void SubmitDab2DTiles(const std::vector<SingleTileDab2D>& tiles, bool allowMip = true) {
        if (tiles.empty()) return;
        const uint64_t seq = ++submitSeq_;

        auto dispatchSingleTile = [&](const SingleTileDab2D& t) {
            if (!t.desc.width || !t.desc.height || !t.key.width || !t.key.height) return;
            bool wasMiss = false;
            const int32_t slot = AcquireOrUploadTile(t.key, t.host, wasMiss,
                [&](uint32_t victimIdx) { FlushSingleSlot(victimIdx); });
            if (slot < 0) throw E_INVALIDARG;

            TileGridCell cell{};
            cell.slot = slot;
            cell.subL = t.desc.clipX;
            cell.subT = t.desc.clipY;
            cell.useCellOrigin = 1;
            cell.origin0X = t.desc.origin0X;
            cell.origin0Y = t.desc.origin0Y;
            cell.origin2X = t.desc.origin2X;
            cell.origin2Y = t.desc.origin2Y;
            cell.subR = t.desc.clipX + int32_t(t.desc.width);
            cell.subB = t.desc.clipY + int32_t(t.desc.height);
            cell.cellW = t.key.width;
            cell.cellH = t.key.height;
            tileGridScratch_.assign(1, cell);

            const int32_t locX0 = (std::max)(0, t.desc.clipX - t.key.tileL);
            const int32_t locY0 = (std::max)(0, t.desc.clipY - t.key.tileT);
            const int32_t locX1 = (std::min)(int32_t(t.key.width), t.desc.clipX + int32_t(t.desc.width) - t.key.tileL);
            const int32_t locY1 = (std::min)(int32_t(t.key.height), t.desc.clipY + int32_t(t.desc.height) - t.key.tileT);
            pool_->MarkDirty(static_cast<uint32_t>(slot), locX0, locY0, locX1, locY1, seq);

            Dab2DDesc desc = t.desc;
            desc.gridOriginX = t.key.tileL;
            desc.gridOriginY = t.key.tileT;
            desc.tileW = t.key.width;
            desc.tileH = t.key.height;
            desc.gridCols = 1;
            desc.gridRows = 1;
            desc.slotStridePixels = static_cast<uint32_t>(pool_->SlotStridePixels());
            DispatchDab2D(desc, tileGridScratch_, allowMip);
            ++stats_.dab2DPerTileDispatches;
        };

        // Pre-pass batch LRU eviction when the whole dab fits inside pool_->MaxSlots().
        if (tiles.size() <= pool_->MaxSlots()) {
            protectedSlotMask_.assign(pool_->MaxSlots(), uint8_t(0));
            uint32_t missCount = 0;
            for (const auto& t : tiles) {
                if (!t.desc.width || !t.desc.height || !t.key.width || !t.key.height) continue;
                const int32_t existing = pool_->Find(t.key);
                if (existing >= 0) protectedSlotMask_[static_cast<size_t>(existing)] = 1u;
                else ++missCount;
            }
            if (pool_->OccupiedCount() + missCount > pool_->MaxSlots()) {
                const uint32_t needFree = pool_->OccupiedCount() + missCount - pool_->MaxSlots();
                const uint32_t wantEvict = (std::max)(needFree, (std::min)(pool_->MaxSlots() / 4u, 32u));
                EvictLruBatch(wantEvict, protectedSlotMask_);
            }
        }

        // Phase 4A: Merge interior tiles, narrow right/bottom edge tiles (cellW<=baseW, cellH<=baseH),
        // AND sparse-culled non-rectangular tile sets into ONE single multi-tile Dispatch()!
        if (tiles.size() >= 2 && tiles.size() <= pool_->MaxSlots()) {
            uint32_t baseW = 0, baseH = 0;
            size_t refIdx = tiles.size();
            for (size_t i = 0; i < tiles.size(); ++i) {
                const auto& t = tiles[i];
                if (!t.desc.width || !t.desc.height || !t.key.width || !t.key.height) continue;
                if (refIdx == tiles.size()) refIdx = i;
                baseW = (std::max)(baseW, t.key.width);
                baseH = (std::max)(baseH, t.key.height);
            }
            if (refIdx < tiles.size() && baseW > 0 && baseH > 0) {
            const Dab2DDesc& refD = tiles[refIdx].desc;

            auto commonParamsMatch = [&](const Dab2DDesc& d) noexcept -> bool {
                return d.tipW == refD.tipW && d.tipH == refD.tipH &&
                       d.clampX == refD.clampX && d.clampY == refD.clampY &&
                       d.stepX0 == refD.stepX0 && d.stepY0 == refD.stepY0 &&
                       d.stepX2 == refD.stepX2 && d.stepY2 == refD.stepY2 &&
                       d.rowStepX0 == refD.rowStepX0 && d.rowStepY0 == refD.rowStepY0 &&
                       d.rowStepX2 == refD.rowStepX2 && d.rowStepY2 == refD.rowStepY2 &&
                       d.rowStepFracX0 == refD.rowStepFracX0 && d.rowStepFracY0 == refD.rowStepFracY0 &&
                       d.rowStepFracX2 == refD.rowStepFracX2 && d.rowStepFracY2 == refD.rowStepFracY2 &&
                       d.inkDensity == refD.inkDensity && d.targetAlpha == refD.targetAlpha &&
                       d.maxMode == refD.maxMode && d.textured == refD.textured &&
                       d.color0 == refD.color0 && d.color1 == refD.color1 &&
                       d.paperStrength == refD.paperStrength && d.paperInvert == refD.paperInvert &&
                       d.paperFlags == refD.paperFlags && d.paperParam50 == refD.paperParam50 &&
                       d.paperEmphMid == refD.paperEmphMid && d.paperBcLo == refD.paperBcLo &&
                       d.paperBcHi == refD.paperBcHi && d.paperBcOutLo == refD.paperBcOutLo &&
                       d.paperBcOutHi == refD.paperBcOutHi && d.paperBcSlope == refD.paperBcSlope &&
                       d.paperW == refD.paperW && d.paperH == refD.paperH &&
                       d.paperOffX == refD.paperOffX && d.paperOffY == refD.paperOffY &&
                       d.affineDuLo == refD.affineDuLo && d.affineDuHi == refD.affineDuHi &&
                       d.affineDvLo == refD.affineDvLo && d.affineDvHi == refD.affineDvHi &&
                       d.tipMode == refD.tipMode && d.nonHq == refD.nonHq &&
                       d.maskEnabled == refD.maskEnabled && d.maskStrideWords == refD.maskStrideWords &&
                       d.maskBaseX == refD.maskBaseX && d.maskBaseY == refD.maskBaseY &&
                       d.maskWidthPx == refD.maskWidthPx && d.maskHeightPx == refD.maskHeightPx &&
                       d.colorMixFlags == refD.colorMixFlags && d.colorMixFgColorBgr == refD.colorMixFgColorBgr &&
                       d.colorMixSelfMixGainQ15 == refD.colorMixSelfMixGainQ15 && d.colorMixPad == refD.colorMixPad;
            };

            mergedIdxScratch_.clear();
            fallbackIdxScratch_.clear();
            int32_t minTileL = INT32_MAX, minTileT = INT32_MAX;
            int32_t maxTileL = INT32_MIN, maxTileT = INT32_MIN;
            int32_t unionCL = INT32_MAX, unionCT = INT32_MAX;
            int32_t unionCR = INT32_MIN, unionCB = INT32_MIN;

            for (size_t i = 0; i < tiles.size(); ++i) {
                const auto& t = tiles[i];
                if (!t.desc.width || !t.desc.height || !t.key.width || !t.key.height) continue;
                if (t.key.width <= baseW && t.key.height <= baseH &&
                    t.desc.clipX >= t.key.tileL && t.desc.clipY >= t.key.tileT &&
                    t.desc.clipX + int32_t(t.desc.width) <= t.key.tileL + int32_t(t.key.width) &&
                    t.desc.clipY + int32_t(t.desc.height) <= t.key.tileT + int32_t(t.key.height) &&
                    commonParamsMatch(t.desc)) {
                    mergedIdxScratch_.push_back(i);
                    minTileL = (std::min)(minTileL, t.key.tileL);
                    minTileT = (std::min)(minTileT, t.key.tileT);
                    maxTileL = (std::max)(maxTileL, t.key.tileL);
                    maxTileT = (std::max)(maxTileT, t.key.tileT);
                    unionCL = (std::min)(unionCL, t.desc.clipX);
                    unionCT = (std::min)(unionCT, t.desc.clipY);
                    unionCR = (std::max)(unionCR, t.desc.clipX + int32_t(t.desc.width));
                    unionCB = (std::max)(unionCB, t.desc.clipY + int32_t(t.desc.height));
                } else {
                    fallbackIdxScratch_.push_back(i);
                }
            }

            bool canMerge = mergedIdxScratch_.size() >= 2 &&
                            unionCR > unionCL && unionCB > unionCT &&
                            unionCL >= minTileL && unionCT >= minTileT;
            uint32_t gridCols = 0, gridRows = 0;
            if (canMerge) {
                const int64_t spanX = int64_t(maxTileL) - int64_t(minTileL);
                const int64_t spanY = int64_t(maxTileT) - int64_t(minTileT);
                if (spanX < 0 || spanY < 0 || (spanX % int64_t(baseW)) != 0 || (spanY % int64_t(baseH)) != 0) {
                    canMerge = false;
                } else {
                    const uint64_t cols64 = static_cast<uint64_t>(spanX / int64_t(baseW)) + 1ULL;
                    const uint64_t rows64 = static_cast<uint64_t>(spanY / int64_t(baseH)) + 1ULL;
                    if (cols64 == 0 || rows64 == 0 || cols64 * rows64 > kTileMapRingCapacity) {
                        canMerge = false;
                    } else {
                        gridCols = static_cast<uint32_t>(cols64);
                        gridRows = static_cast<uint32_t>(rows64);
                    }
                }
            }
            if (canMerge) {
                // Verify grid alignment, zero cell collision & slot budget so merged dispatch is
                // mathematically 0-LSB identical to per-tile dispatch for every pixel!
                tileGridScratch_.assign(size_t(gridCols) * size_t(gridRows), TileGridCell{});
                uint32_t mergedMisses = 0;
                for (size_t idx : mergedIdxScratch_) {
                    const auto& t = tiles[idx];
                    const int64_t ox = int64_t(t.key.tileL) - int64_t(minTileL);
                    const int64_t oy = int64_t(t.key.tileT) - int64_t(minTileT);
                    if (ox < 0 || oy < 0 || (ox % int64_t(baseW)) != 0 || (oy % int64_t(baseH)) != 0) {
                        canMerge = false;
                        break;
                    }
                    const size_t gx = static_cast<size_t>(ox / int64_t(baseW));
                    const size_t gy = static_cast<size_t>(oy / int64_t(baseH));
                    const size_t cellIdx = gy * size_t(gridCols) + gx;
                    if (tileGridScratch_[cellIdx].useCellOrigin != 0) {
                        canMerge = false;
                        break;
                    }
                    tileGridScratch_[cellIdx].useCellOrigin = 1;
                    if (pool_->Find(t.key) < 0) ++mergedMisses;
                }
                if (canMerge && (pool_->OccupiedCount() + mergedMisses > pool_->MaxSlots())) {
                    // Self-eviction guard: never merge if acquiring all merged tiles would evict an earlier one.
                    canMerge = false;
                }
            }

            if (canMerge) {
                tileGridScratch_.assign(size_t(gridCols) * size_t(gridRows), TileGridCell{});
                for (size_t idx : mergedIdxScratch_) {
                    const auto& t = tiles[idx];
                    bool wasMiss = false;
                    const int32_t slot = AcquireOrUploadTile(t.key, t.host, wasMiss,
                        [&](uint32_t victimIdx) { FlushSingleSlot(victimIdx); });
                    if (slot < 0) throw E_INVALIDARG;

                    const uint32_t gx = static_cast<uint32_t>((int64_t(t.key.tileL) - int64_t(minTileL)) / int64_t(baseW));
                    const uint32_t gy = static_cast<uint32_t>((int64_t(t.key.tileT) - int64_t(minTileT)) / int64_t(baseH));
                    TileGridCell cell{};
                    cell.slot = slot;
                    cell.subL = t.desc.clipX;
                    cell.subT = t.desc.clipY;
                    cell.useCellOrigin = 1;
                    cell.origin0X = t.desc.origin0X;
                    cell.origin0Y = t.desc.origin0Y;
                    cell.origin2X = t.desc.origin2X;
                    cell.origin2Y = t.desc.origin2Y;
                    cell.subR = t.desc.clipX + int32_t(t.desc.width);
                    cell.subB = t.desc.clipY + int32_t(t.desc.height);
                    cell.cellW = t.key.width;
                    cell.cellH = t.key.height;
                    tileGridScratch_[size_t(gy) * size_t(gridCols) + size_t(gx)] = cell;

                    const int32_t locX0 = (std::max)(0, t.desc.clipX - t.key.tileL);
                    const int32_t locY0 = (std::max)(0, t.desc.clipY - t.key.tileT);
                    const int32_t locX1 = (std::min)(int32_t(t.key.width), t.desc.clipX + int32_t(t.desc.width) - t.key.tileL);
                    const int32_t locY1 = (std::min)(int32_t(t.key.height), t.desc.clipY + int32_t(t.desc.height) - t.key.tileT);
                    pool_->MarkDirty(static_cast<uint32_t>(slot), locX0, locY0, locX1, locY1, seq);
                }

                Dab2DDesc desc = refD;
                desc.clipX = unionCL;
                desc.clipY = unionCT;
                desc.width = static_cast<uint32_t>(unionCR - unionCL);
                desc.height = static_cast<uint32_t>(unionCB - unionCT);
                desc.gridOriginX = minTileL;
                desc.gridOriginY = minTileT;
                desc.tileW = baseW;
                desc.tileH = baseH;
                desc.gridCols = gridCols;
                desc.gridRows = gridRows;
                desc.slotStridePixels = static_cast<uint32_t>(pool_->SlotStridePixels());
                DispatchDab2D(desc, tileGridScratch_, allowMip);
                ++stats_.dab2DMergedDispatches;

                for (size_t idx : fallbackIdxScratch_) {
                    dispatchSingleTile(tiles[idx]);
                }
                return;
            }
            }
        }

        for (const auto& t : tiles) {
            dispatchSingleTile(t);
        }
    }

    // -------------------------------------------------------------------------
    // Phase 4C + 13A + 19: Multi-Dab Register Batching (K=2..64 consecutive Dab2D dabs,
    // supporting up to 8 distinct resident brush tips in ONE single Dispatch via t0 + t7..t13;
    // 1 VRAM read + K in-register accumulations + 1 VRAM write = 100% 0-LSB bit-exact!).
    // -------------------------------------------------------------------------
    static constexpr size_t kMaxMultiDabTipSlots = 8u;

    void SubmitMultiDab2D(const std::vector<const std::vector<SingleTileDab2D>*>& dabLists,
                          bool allowMip = true,
                          const std::vector<uint64_t>* dabTipIds = nullptr) {
        const bool hasPerDabTips = (dabTipIds != nullptr && dabTipIds->size() == dabLists.size());
        auto fallbackSequential = [&]() {
            for (size_t i = 0; i < dabLists.size(); ++i) {
                const auto* list = dabLists[i];
                if (!list || list->empty()) continue;
                if (hasPerDabTips && (*dabTipIds)[i] != 0u) {
                    BindCachedTip((*dabTipIds)[i]);
                }
                SubmitDab2DTiles(*list, allowMip);
            }
        };

        if (dabLists.size() < 2) {
            fallbackSequential();
            return;
        }

        // Phase 19: Resolve up to 8 distinct resident tip slots across all dabs in this batch!
        std::array<uint64_t, kMaxMultiDabTipSlots> uniqueTipIds{};
        std::array<size_t, kMaxMultiDabTipSlots> tipCacheSlots{};
        std::array<uint32_t, kMaxMultiDabTipSlots> tipSlotModes{};
        tipSlotModes.fill(UINT32_MAX);
        size_t uniqueTipCount = 0u;
        if (!hasPerDabTips) {
            uniqueTipIds[0] = tipCache_[activeTipSlot_].id;
            tipCacheSlots[0] = activeTipSlot_;
            uniqueTipCount = 1u;
        }

        const bool maskReady = maskActive_ && maskCache_.srv != nullptr;
        auto makeBatchDabItem = [&](const Dab2DDesc& d) noexcept -> BatchDabItem {
            BatchDabItem b{};
            b.tipW = d.tipW; b.tipH = d.tipH; b.clampX = d.clampX; b.clampY = d.clampY;
            b.stepX0 = d.stepX0; b.stepY0 = d.stepY0; b.stepX2 = d.stepX2; b.stepY2 = d.stepY2;
            b.rowStepX0 = d.rowStepX0; b.rowStepY0 = d.rowStepY0; b.rowStepX2 = d.rowStepX2; b.rowStepY2 = d.rowStepY2;
            b.rowStepFracX0 = d.rowStepFracX0; b.rowStepFracY0 = d.rowStepFracY0;
            b.rowStepFracX2 = d.rowStepFracX2; b.rowStepFracY2 = d.rowStepFracY2;
            b.inkDensity = d.inkDensity; b.targetAlpha = d.targetAlpha; b.maxMode = d.maxMode; b.textured = d.textured;
            b.color0 = d.color0; b.color1 = d.color1; b.paperStrength = d.paperStrength; b.paperInvert = d.paperInvert;
            b.paperW = d.paperW; b.paperH = d.paperH; b.paperOffX = d.paperOffX; b.paperOffY = d.paperOffY;
            b.affineDuLo = d.affineDuLo; b.affineDuHi = d.affineDuHi; b.affineDvLo = d.affineDvLo; b.affineDvHi = d.affineDvHi;
            b.tipMode = d.tipMode & 3u; b.nonHq = d.nonHq;
            b.maskEnabled = (d.maskEnabled && maskReady) ? 1u : 0u;
            b.maskStrideWords = d.maskStrideWords;
            b.maskBaseX = d.maskBaseX; b.maskBaseY = d.maskBaseY;
            b.maskWidthPx = d.maskWidthPx; b.maskHeightPx = d.maskHeightPx;
            b.colorMixFlags = d.colorMixFlags; b.colorMixFgColorBgr = d.colorMixFgColorBgr;
            b.colorMixSelfMixGainQ15 = d.colorMixSelfMixGainQ15; b.colorMixPad = d.colorMixPad;
            b.paperFlags = d.paperFlags; b.paperParam50 = d.paperParam50;
            b.paperEmphMid = d.paperEmphMid; b.paperBcLo = d.paperBcLo;
            b.paperBcHi = d.paperBcHi; b.paperBcOutLo = d.paperBcOutLo;
            b.paperBcOutHi = d.paperBcOutHi; b.paperBcSlope = d.paperBcSlope;
            return b;
        };

        multiTileIdxMap_.clear();
        multiUniqueTilesScratch_.clear();
        multiDabsScratch_.clear();
        multiRawPairsScratch_.clear();

        bool batchUseMipSet = false;
        bool batchUseMip = false;

        for (size_t listIdx = 0; listIdx < dabLists.size(); ++listIdx) {
            const auto* list = dabLists[listIdx];
            if (!list || list->empty()) continue;

            uint32_t localTipSlot = 0u;
            if (hasPerDabTips) {
                const uint64_t tid = (*dabTipIds)[listIdx];
                if (tid == 0u) {
                    fallbackSequential();
                    return;
                }
                size_t found = uniqueTipCount;
                for (size_t s = 0; s < uniqueTipCount; ++s) {
                    if (uniqueTipIds[s] == tid) { found = s; break; }
                }
                if (found == uniqueTipCount) {
                    if (uniqueTipCount >= kMaxMultiDabTipSlots) {
                        fallbackSequential();
                        return;
                    }
                    const int32_t cSlot = FindCachedTipSlot(tid);
                    if (cSlot < 0) {
                        fallbackSequential();
                        return;
                    }
                    uniqueTipIds[uniqueTipCount] = tid;
                    tipCacheSlots[uniqueTipCount] = static_cast<size_t>(cSlot);
                    ++stats_.tipReuses;
                    found = uniqueTipCount++;
                }
                localTipSlot = static_cast<uint32_t>(found);
            }

            bool haveDabRef = false;
            BatchDabItem dabItem{};
            const uint32_t dabIdx = static_cast<uint32_t>(multiDabsScratch_.size());
            bool addedAnyPair = false;

            for (const auto& t : *list) {
                if (!t.desc.width || !t.desc.height || !t.key.width || !t.key.height) continue;
                if (t.key.width > 65535u || t.key.height > 65535u) {
                    fallbackSequential();
                    return;
                }
                const bool tileWantMip = allowMip && ShouldUseMipmapForDab2D(t.desc);
                const uint32_t tileBaseMode = t.desc.tipMode & 3u;
                if (!batchUseMipSet) {
                    batchUseMip = tileWantMip;
                    batchUseMipSet = true;
                } else if (tileWantMip != batchUseMip) {
                    fallbackSequential();
                    return;
                }
                if (batchUseMip) {
                    if (tipSlotModes[localTipSlot] == UINT32_MAX) {
                        tipSlotModes[localTipSlot] = tileBaseMode;
                    } else if (tipSlotModes[localTipSlot] != tileBaseMode) {
                        fallbackSequential();
                        return;
                    }
                }
                BatchDabItem curItem = makeBatchDabItem(t.desc);
                if (batchUseMip && tipSamplingMode_ == TipSamplingMode::CrispPS) {
                    curItem.tipMode |= 0x100u;
                }
                curItem.tipMode |= (localTipSlot & 7u) << 12;
                if (!haveDabRef) {
                    dabItem = curItem;
                    haveDabRef = true;
                } else if (std::memcmp(&dabItem, &curItem, sizeof(BatchDabItem)) != 0) {
                    fallbackSequential();
                    return;
                }

                const int32_t locX0 = (std::max)(0, t.desc.clipX - t.key.tileL);
                const int32_t locY0 = (std::max)(0, t.desc.clipY - t.key.tileT);
                const int32_t locX1 = (std::min)(int32_t(t.key.width), t.desc.clipX + int32_t(t.desc.width) - t.key.tileL);
                const int32_t locY1 = (std::min)(int32_t(t.key.height), t.desc.clipY + int32_t(t.desc.height) - t.key.tileT);
                if (locX1 <= locX0 || locY1 <= locY0) continue;

                uint32_t tileIdx = 0;
                auto it = multiTileIdxMap_.find(t.key);
                if (it == multiTileIdxMap_.end()) {
                    tileIdx = static_cast<uint32_t>(multiUniqueTilesScratch_.size());
                    multiTileIdxMap_.emplace(t.key, tileIdx);
                    MultiUniqueTile ut{};
                    ut.key = t.key;
                    ut.host = t.host;
                    ut.dirtyX0 = locX0;
                    ut.dirtyY0 = locY0;
                    ut.dirtyX1 = locX1;
                    ut.dirtyY1 = locY1;
                    ut.pairCount = 0;
                    ut.writeCursor = 0;
                    multiUniqueTilesScratch_.push_back(ut);
                } else {
                    tileIdx = it->second;
                    auto& ut = multiUniqueTilesScratch_[tileIdx];
                    if (locX0 < ut.dirtyX0) ut.dirtyX0 = locX0;
                    if (locY0 < ut.dirtyY0) ut.dirtyY0 = locY0;
                    if (locX1 > ut.dirtyX1) ut.dirtyX1 = locX1;
                    if (locY1 > ut.dirtyY1) ut.dirtyY1 = locY1;
                }
                ++multiUniqueTilesScratch_[tileIdx].pairCount;

                MultiDabTilePair pair{};
                pair.dabIdx = dabIdx;
                pair.subL = t.desc.clipX;
                pair.subT = t.desc.clipY;
                pair.subR = t.desc.clipX + int32_t(t.desc.width);
                pair.subB = t.desc.clipY + int32_t(t.desc.height);
                pair.origin0X = t.desc.origin0X;
                pair.origin0Y = t.desc.origin0Y;
                pair.origin2X = t.desc.origin2X;
                pair.origin2Y = t.desc.origin2Y;
                multiRawPairsScratch_.push_back({tileIdx, pair});
                addedAnyPair = true;
            }
            if (addedAnyPair) {
                multiDabsScratch_.push_back(dabItem);
            }
        }

        const size_t uniqueCount = multiUniqueTilesScratch_.size();
        const size_t totalPairs = multiRawPairsScratch_.size();
        const size_t dabCount = multiDabsScratch_.size();
        if (dabCount < 2 || uniqueCount == 0 || totalPairs == 0 || uniqueTipCount == 0 ||
            uniqueCount > pool_->MaxSlots() ||
            uniqueCount > kMultiTileRingCapacity ||
            uniqueCount > 65535u ||
            totalPairs > kMultiPairRingCapacity ||
            dabCount > kMultiDabRingCapacity) {
            fallbackSequential();
            return;
        }

        // Pre-pass batch LRU eviction protecting all M unique tiles in this multi-dab batch.
        protectedSlotMask_.assign(pool_->MaxSlots(), uint8_t(0));
        uint32_t missCount = 0;
        for (const auto& ut : multiUniqueTilesScratch_) {
            const int32_t existing = pool_->Find(ut.key);
            if (existing >= 0) protectedSlotMask_[static_cast<size_t>(existing)] = 1u;
            else ++missCount;
        }
        if (pool_->OccupiedCount() + missCount > pool_->MaxSlots()) {
            const uint32_t needFree = pool_->OccupiedCount() + missCount - pool_->MaxSlots();
            const uint32_t wantEvict = (std::max)(needFree, (std::min)(pool_->MaxSlots() / 4u, 32u));
            EvictLruBatch(wantEvict, protectedSlotMask_);
        }
        // Self-eviction safety check: verify all M unique tiles fit simultaneously without evicting one another.
        uint32_t postMissCount = 0;
        for (const auto& ut : multiUniqueTilesScratch_) {
            if (pool_->Find(ut.key) < 0) ++postMissCount;
        }
        if (pool_->OccupiedCount() + postMissCount > pool_->MaxSlots()) {
            fallbackSequential();
            return;
        }

        if (!EnsureMultiDabInitialized()) {
            fallbackSequential();
            return;
        }
        if (batchUseMip) {
            if (!multiDabMipShader_) {
                fallbackSequential();
                return;
            }
            for (size_t s = 0; s < uniqueTipCount; ++s) {
                const uint32_t mode = (tipSlotModes[s] != UINT32_MAX) ? tipSlotModes[s] : 0u;
                if (!EnsureTipSlotMipmap(tipCacheSlots[s], mode)) {
                    fallbackSequential();
                    return;
                }
            }
        }
        bool batchUsePaperMip = false;
        if (batchUseMip && tipSamplingMode_ == TipSamplingMode::CrispPS) {
            bool anyTextured = false;
            for (const auto& d : multiDabsScratch_) {
                if (d.textured != 0u) { anyTextured = true; break; }
            }
            if (anyTextured && EnsureActivePaperMipmap()) {
                batchUsePaperMip = true;
                for (auto& d : multiDabsScratch_) {
                    if (d.textured != 0u) d.tipMode |= 0x200u;
                }
            }
        }

        const uint64_t seq = ++submitSeq_;
        const auto t0 = std::chrono::steady_clock::now();

        multiHeadersScratch_.resize(uniqueCount);
        uint32_t pairCursor = 0;
        uint32_t maxDirtyW = 0;
        uint32_t maxDirtyH = 0;
        uint64_t totalBatchPixels = 0;

        for (size_t i = 0; i < uniqueCount; ++i) {
            auto& ut = multiUniqueTilesScratch_[i];
            bool wasMiss = false;
            const int32_t slot = AcquireOrUploadTile(ut.key, ut.host, wasMiss,
                [&](uint32_t victimIdx) { FlushSingleSlot(victimIdx); });
            if (slot < 0) throw E_INVALIDARG;

            pool_->MarkDirty(static_cast<uint32_t>(slot), ut.dirtyX0, ut.dirtyY0, ut.dirtyX1, ut.dirtyY1, seq);

            const uint32_t dw = static_cast<uint32_t>(ut.dirtyX1 - ut.dirtyX0);
            const uint32_t dh = static_cast<uint32_t>(ut.dirtyY1 - ut.dirtyY0);
            if (dw > maxDirtyW) maxDirtyW = dw;
            if (dh > maxDirtyH) maxDirtyH = dh;
            totalBatchPixels += uint64_t(dw) * uint64_t(dh);

            MultiDabTileHeader hdr{};
            hdr.slot = slot;
            hdr.tileL = ut.key.tileL;
            hdr.tileT = ut.key.tileT;
            hdr.packedDim = (ut.key.width & 0xFFFFu) | ((ut.key.height & 0xFFFFu) << 16);
            hdr.pairStart = pairCursor;
            hdr.pairCount = ut.pairCount;
            hdr.dirtyMinXY = (uint32_t(ut.dirtyX0) & 0xFFFFu) | ((uint32_t(ut.dirtyY0) & 0xFFFFu) << 16);
            hdr.dirtyMaxXY = (uint32_t(ut.dirtyX1) & 0xFFFFu) | ((uint32_t(ut.dirtyY1) & 0xFFFFu) << 16);
            multiHeadersScratch_[i] = hdr;

            ut.writeCursor = pairCursor;
            pairCursor += ut.pairCount;
        }

        // Counting-scatter pairs into per-tile contiguous slices while preserving strict dab order 0..K-1!
        multiPairsScratch_.resize(totalPairs);
        for (const auto& rp : multiRawPairsScratch_) {
            const uint32_t dst = multiUniqueTilesScratch_[rp.tileIdx].writeCursor++;
            multiPairsScratch_[dst] = rp.pair;
        }

        // Upload 3 dynamic ring SRVs (tileHeaders, tilePairs, batchDabs)
        auto uploadRing = [&](ID3D11Buffer* buf, uint32_t& cursor, uint32_t cap,
                              const void* srcData, uint32_t count, size_t elemBytes) -> uint32_t {
            bool discard = false;
            if (cursor + count > cap) {
                cursor = 0;
                discard = true;
                ++stats_.ringDiscards;
            }
            const uint32_t offset = cursor;
            D3D11_MAPPED_SUBRESOURCE m{};
            CheckHr(context_->Map(buf, 0,
                                  discard ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE, 0, &m));
            std::memcpy(static_cast<uint8_t*>(m.pData) + size_t(offset) * elemBytes,
                        srcData, size_t(count) * elemBytes);
            context_->Unmap(buf, 0);
            cursor += count;
            return offset;
        };

        const uint32_t tileOff = uploadRing(multiTileRingBuf_.Get(), multiTileRingCursor_, kMultiTileRingCapacity,
                                            multiHeadersScratch_.data(), static_cast<uint32_t>(uniqueCount),
                                            sizeof(MultiDabTileHeader));
        const uint32_t pairOff = uploadRing(multiPairRingBuf_.Get(), multiPairRingCursor_, kMultiPairRingCapacity,
                                            multiPairsScratch_.data(), static_cast<uint32_t>(totalPairs),
                                            sizeof(MultiDabTilePair));
        const uint32_t dabOff = uploadRing(multiDabRingBuf_.Get(), multiDabRingCursor_, kMultiDabRingCapacity,
                                           multiDabsScratch_.data(), static_cast<uint32_t>(dabCount),
                                           sizeof(BatchDabItem));

        // Phase 13A: Detect uniform paper & selection mask across all dabs in this batch so the
        // shader computes 64-bit paper coordinates and 1-bit mask check ONCE per pixel instead of K times!
        uint32_t batchFlags = 0u;
        if (dabCount >= 2) {
            const auto& d0 = multiDabsScratch_[0];
            bool samePaper = (d0.textured != 0u);
            bool sameMask = (d0.maskEnabled != 0u);
            for (size_t i = 1; i < dabCount && (samePaper || sameMask); ++i) {
                const auto& di = multiDabsScratch_[i];
                if (samePaper &&
                    (di.textured != d0.textured ||
                     di.paperStrength != d0.paperStrength ||
                     di.paperInvert != d0.paperInvert ||
                     di.paperFlags != d0.paperFlags ||
                     di.paperParam50 != d0.paperParam50 ||
                     di.paperEmphMid != d0.paperEmphMid ||
                     di.paperBcLo != d0.paperBcLo ||
                     di.paperBcHi != d0.paperBcHi ||
                     di.paperBcOutLo != d0.paperBcOutLo ||
                     di.paperBcOutHi != d0.paperBcOutHi ||
                     di.paperBcSlope != d0.paperBcSlope ||
                     di.paperW != d0.paperW || di.paperH != d0.paperH ||
                     di.paperOffX != d0.paperOffX || di.paperOffY != d0.paperOffY ||
                     di.affineDuLo != d0.affineDuLo || di.affineDuHi != d0.affineDuHi ||
                     di.affineDvLo != d0.affineDvLo || di.affineDvHi != d0.affineDvHi ||
                     ((di.tipMode & 0x200u) != (d0.tipMode & 0x200u)))) {
                    samePaper = false;
                }
                if (sameMask &&
                    (di.maskEnabled != d0.maskEnabled ||
                     di.maskStrideWords != d0.maskStrideWords ||
                     di.maskBaseX != d0.maskBaseX || di.maskBaseY != d0.maskBaseY ||
                     di.maskWidthPx != d0.maskWidthPx || di.maskHeightPx != d0.maskHeightPx)) {
                    sameMask = false;
                }
            }
            if (samePaper) batchFlags |= 1u;
            if (sameMask) batchFlags |= 2u;
        }

        {
            D3D11_MAPPED_SUBRESOURCE m{};
            CheckHr(context_->Map(multiDabCb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
            MultiDabCB cb{};
            cb.tileCount = static_cast<uint32_t>(uniqueCount);
            cb.slotStridePixels = static_cast<uint32_t>(pool_->SlotStridePixels());
            cb.tileOffset = tileOff;
            cb.pairOffset = pairOff;
            cb.dabOffset = dabOff;
            cb.maxTileW = maxDirtyW;
            cb.maxTileH = maxDirtyH;
            cb.pad0 = batchFlags;
            std::memcpy(m.pData, &cb, sizeof(cb));
            context_->Unmap(multiDabCb_.Get(), 0);
        }

        std::array<ID3D11ShaderResourceView*, kMaxMultiDabTipSlots> tipSrvs{};
        for (size_t s = 0; s < uniqueTipCount; ++s) {
            const auto& entry = tipCache_[tipCacheSlots[s]];
            tipSrvs[s] = batchUseMip ? entry.mipSrv.Get() : entry.srv.Get();
        }
        for (size_t s = uniqueTipCount; s < kMaxMultiDabTipSlots; ++s) {
            tipSrvs[s] = tipSrvs[0];
        }
        ID3D11ShaderResourceView* tipSrv = tipSrvs[0];
        ID3D11ShaderResourceView* paperSrv = paperCache_[activePaperSlot_].srv.Get();
        ID3D11ShaderResourceView* paperMipSrv = (batchUsePaperMip && paperCache_[activePaperSlot_].mipSrv)
            ? paperCache_[activePaperSlot_].mipSrv.Get()
            : tipSrv;
        ID3D11ShaderResourceView* maskSrv = maskReady ? maskCache_.srv.Get() : dummyMaskSrv_.Get();
        const BoundPipeline wantPipe = batchUseMip ? BoundPipeline::MultiDab2DMip : BoundPipeline::MultiDab2D;
        bool extraTipsChanged = false;
        for (size_t s = 1; s < kMaxMultiDabTipSlots; ++s) {
            if (boundExtraTipSrvs_[s - 1u] != tipSrvs[s]) {
                extraTipsChanged = true;
                break;
            }
        }
        if (boundPipeline_ != wantPipe ||
            boundTipSrv_ != tipSrv || extraTipsChanged || boundPaperSrv_ != paperSrv ||
            (batchUseMip && boundPaperMipSrv_ != paperMipSrv) || boundMaskSrv_ != maskSrv) {
            ID3D11Buffer* cbs[] = {multiDabCb_.Get()};
            ID3D11ShaderResourceView* srvs[15] = {
                tipSrvs[0], paperSrv, multiTileRingSrv_.Get(), maskSrv,
                multiPairRingSrv_.Get(), multiDabRingSrv_.Get(), paperMipSrv,
                tipSrvs[1], tipSrvs[2], tipSrvs[3], tipSrvs[4], tipSrvs[5], tipSrvs[6], tipSrvs[7],
                colorMixTipStateSrv_.Get()
            };
            context_->CSSetShader(batchUseMip ? multiDabMipShader_.Get() : multiDabShader_.Get(), nullptr, 0);
            context_->CSSetConstantBuffers(0, 1, cbs);
            context_->CSSetShaderResources(0, 15u, srvs);
            if (batchUseMip) {
                ID3D11SamplerState* samps[] = {linearClampSampler_.Get(), linearWrapSampler_.Get()};
                context_->CSSetSamplers(0, 2, samps);
            }
            boundPipeline_ = wantPipe;
            boundTipSrv_ = tipSrv;
            for (size_t s = 1; s < kMaxMultiDabTipSlots; ++s) {
                boundExtraTipSrvs_[s - 1u] = tipSrvs[s];
            }
            boundPaperSrv_ = paperSrv;
            boundPaperMipSrv_ = batchUseMip ? paperMipSrv : nullptr;
            boundMaskSrv_ = maskSrv;
        }
        BindUav(BoundUavMode::Tile8);
        context_->Dispatch((maxDirtyW + 7u) / 8u, (maxDirtyH + 7u) / 8u, static_cast<UINT>(uniqueCount));

        ++stats_.dab2DDispatches;
        if (batchUseMip) ++stats_.dab2DMipDispatches;
        ++stats_.multiDabBatches;
        if (uniqueTipCount >= 2u) ++stats_.multiDabCrossTipBatches;
        stats_.multiDabDabsCoalesced += dabCount;
        stats_.pixelsDispatched += totalBatchPixels;
        stats_.totalDispatchSubmitUs += ElapsedUs(t0);
    }

    // -------------------------------------------------------------------------
    // Phase 3A: Mode M3 Direct Wet-Mix (16-bit RGBA+Alpha + optional 16-bit mask,
    // Linear + Perceptual LUT, single-pass merged dispatch + 36-byte sampler feedback).
    // All 16-bit canvas tiles stay resident in VRAM between consecutive dabs!
    // -------------------------------------------------------------------------
    void SubmitWetM3Tiles(const std::vector<SingleTileWetM3>& tiles, SamplerAccumDelta* outSampler = nullptr) {
        if (outSampler) *outSampler = {};
        if (tiles.empty()) return;
        EnsureWetPoolInitialized();
        const uint64_t seq = ++submitSeq_;

        bool anySampler = false;
        for (const auto& t : tiles) {
            if (t.desc.samplerEnabled && t.desc.width && t.desc.height) {
                anySampler = true;
                break;
            }
        }
        if (anySampler && outSampler) {
            UnbindUavs();
            static constexpr uint32_t kZero10[10] = {};
            context_->UpdateSubresource(samplerAccumBuf_.Get(), 0, nullptr, kZero10, 0, 0);
        }

        auto dispatchSingleWetTile = [&](const SingleTileWetM3& t) {
            if (!t.desc.width || !t.desc.height || !t.key.width || !t.key.height) return;
            bool wasMiss = false;
            const int32_t slot = AcquireOrUploadWetTile(t.key, t.host, wasMiss,
                [&](uint32_t victimIdx) { FlushWetSingleSlot(victimIdx); });
            if (slot < 0) throw E_INVALIDARG;

            TileGridCell cell{};
            cell.slot = slot;
            cell.subL = t.desc.clipX;
            cell.subT = t.desc.clipY;
            cell.useCellOrigin = 1;
            cell.origin0X = t.desc.origin0X;
            cell.origin0Y = t.desc.origin0Y;
            cell.origin2X = t.desc.origin2X;
            cell.origin2Y = t.desc.origin2Y;
            cell.subR = t.desc.clipX + int32_t(t.desc.width);
            cell.subB = t.desc.clipY + int32_t(t.desc.height);
            cell.cellW = t.key.width;
            cell.cellH = t.key.height;
            tileGridScratch_.assign(1, cell);

            const int32_t locX0 = (std::max)(0, t.desc.clipX - t.key.tileL);
            const int32_t locY0 = (std::max)(0, t.desc.clipY - t.key.tileT);
            const int32_t locX1 = (std::min)(int32_t(t.key.width), t.desc.clipX + int32_t(t.desc.width) - t.key.tileL);
            const int32_t locY1 = (std::min)(int32_t(t.key.height), t.desc.clipY + int32_t(t.desc.height) - t.key.tileT);
            if (t.desc.pickupOnly == 0u) {
                wetPool_->MarkDirty(static_cast<uint32_t>(slot), locX0, locY0, locX1, locY1, seq);
            }

            DabWetM3Desc desc = t.desc;
            desc.gridOriginX = t.key.tileL;
            desc.gridOriginY = t.key.tileT;
            desc.tileW = t.key.width;
            desc.tileH = t.key.height;
            desc.gridCols = 1;
            desc.gridRows = 1;
            desc.slotStridePixels = static_cast<uint32_t>(wetPool_->SlotStridePixels());
            DispatchWetM3(desc, tileGridScratch_);
            ++stats_.dab2DPerTileDispatches;
        };

        // Pre-pass batch LRU eviction when the whole dab fits inside wetPool_->MaxSlots().
        if (tiles.size() <= wetPool_->MaxSlots()) {
            protectedSlotMask_.assign(wetPool_->MaxSlots(), uint8_t(0));
            uint32_t missCount = 0;
            for (const auto& t : tiles) {
                if (!t.desc.width || !t.desc.height || !t.key.width || !t.key.height) continue;
                const int32_t existing = wetPool_->Find(t.key);
                if (existing >= 0) protectedSlotMask_[static_cast<size_t>(existing)] = 1u;
                else ++missCount;
            }
            if (wetPool_->OccupiedCount() + missCount > wetPool_->MaxSlots()) {
                const uint32_t needFree = wetPool_->OccupiedCount() + missCount - wetPool_->MaxSlots();
                const uint32_t wantEvict = (std::max)(needFree, (std::min)(wetPool_->MaxSlots() / 4u, 32u));
                EvictWetLruBatch(wantEvict, protectedSlotMask_);
            }
        }

        bool dispatchedMerged = false;
        if (tiles.size() >= 2 && tiles.size() <= wetPool_->MaxSlots()) {
            uint32_t baseW = 0, baseH = 0;
            size_t refIdx = tiles.size();
            for (size_t i = 0; i < tiles.size(); ++i) {
                const auto& t = tiles[i];
                if (!t.desc.width || !t.desc.height || !t.key.width || !t.key.height) continue;
                if (refIdx == tiles.size()) refIdx = i;
                baseW = (std::max)(baseW, t.key.width);
                baseH = (std::max)(baseH, t.key.height);
            }
            if (refIdx < tiles.size() && baseW > 0 && baseH > 0) {
            const DabWetM3Desc& refD = tiles[refIdx].desc;

            auto commonParamsMatch = [&](const DabWetM3Desc& d) noexcept -> bool {
                return d.tipW == refD.tipW && d.tipH == refD.tipH &&
                       d.clampX == refD.clampX && d.clampY == refD.clampY &&
                       d.stepX0 == refD.stepX0 && d.stepY0 == refD.stepY0 &&
                       d.stepX2 == refD.stepX2 && d.stepY2 == refD.stepY2 &&
                       d.rowStepX0 == refD.rowStepX0 && d.rowStepY0 == refD.rowStepY0 &&
                       d.rowStepX2 == refD.rowStepX2 && d.rowStepY2 == refD.rowStepY2 &&
                       d.rowStepFracX0 == refD.rowStepFracX0 && d.rowStepFracY0 == refD.rowStepFracY0 &&
                       d.rowStepFracX2 == refD.rowStepFracX2 && d.rowStepFracY2 == refD.rowStepFracY2 &&
                       d.inkDensity == refD.inkDensity && d.paintAlpha == refD.paintAlpha &&
                       d.textured == refD.textured && d.paperStrength == refD.paperStrength &&
                       d.brushR == refD.brushR && d.brushG == refD.brushG && d.brushB == refD.brushB &&
                       d.paperInvert == refD.paperInvert &&
                       d.paperFlags == refD.paperFlags && d.paperParam50 == refD.paperParam50 &&
                       d.paperEmphMid == refD.paperEmphMid && d.paperBcLo == refD.paperBcLo &&
                       d.paperBcHi == refD.paperBcHi && d.paperBcOutLo == refD.paperBcOutLo &&
                       d.paperBcOutHi == refD.paperBcOutHi && d.paperBcSlope == refD.paperBcSlope &&
                       d.paperW == refD.paperW && d.paperH == refD.paperH &&
                       d.paperOffX == refD.paperOffX && d.paperOffY == refD.paperOffY &&
                       d.affineDuLo == refD.affineDuLo && d.affineDuHi == refD.affineDuHi &&
                       d.affineDvLo == refD.affineDvLo && d.affineDvHi == refD.affineDvHi &&
                       d.nonHq == refD.nonHq &&
                       d.maskEnabled == refD.maskEnabled && d.maskStrideWords == refD.maskStrideWords &&
                       d.maskBaseX == refD.maskBaseX && d.maskBaseY == refD.maskBaseY &&
                       d.maskWidthPx == refD.maskWidthPx && d.maskHeightPx == refD.maskHeightPx &&
                       d.perceptualMode == refD.perceptualMode &&
                       d.perceptualBrightness == refD.perceptualBrightness &&
                       d.samplerEnabled == refD.samplerEnabled &&
                       d.samplerPerceptual == refD.samplerPerceptual &&
                       d.samplerBrightness == refD.samplerBrightness &&
                       d.hasStrokeMask == refD.hasStrokeMask &&
                       d.strokeMaskAccum == refD.strokeMaskAccum &&
                       d.brushPercep0 == refD.brushPercep0 &&
                       d.brushPercep1 == refD.brushPercep1 &&
                       d.brushPercep2 == refD.brushPercep2 &&
                       d.pickupOnly == refD.pickupOnly &&
                       d.naturalMediaMode == refD.naturalMediaMode &&
                       d.colorMixPaintMode == refD.colorMixPaintMode &&
                       d.colorMixFgColorBgr == refD.colorMixFgColorBgr &&
                       d.colorMixCarryRG == refD.colorMixCarryRG &&
                       d.colorMixCarryBW == refD.colorMixCarryBW &&
                       d.colorMixExtraFlags == refD.colorMixExtraFlags;
            };

            mergedIdxScratch_.clear();
            fallbackIdxScratch_.clear();
            int32_t minTileL = INT32_MAX, minTileT = INT32_MAX;
            int32_t maxTileL = INT32_MIN, maxTileT = INT32_MIN;
            int32_t unionCL = INT32_MAX, unionCT = INT32_MAX;
            int32_t unionCR = INT32_MIN, unionCB = INT32_MIN;

            for (size_t i = 0; i < tiles.size(); ++i) {
                const auto& t = tiles[i];
                if (!t.desc.width || !t.desc.height || !t.key.width || !t.key.height) continue;
                if (t.key.width <= baseW && t.key.height <= baseH &&
                    t.desc.clipX >= t.key.tileL && t.desc.clipY >= t.key.tileT &&
                    t.desc.clipX + int32_t(t.desc.width) <= t.key.tileL + int32_t(t.key.width) &&
                    t.desc.clipY + int32_t(t.desc.height) <= t.key.tileT + int32_t(t.key.height) &&
                    commonParamsMatch(t.desc)) {
                    mergedIdxScratch_.push_back(i);
                    minTileL = (std::min)(minTileL, t.key.tileL);
                    minTileT = (std::min)(minTileT, t.key.tileT);
                    maxTileL = (std::max)(maxTileL, t.key.tileL);
                    maxTileT = (std::max)(maxTileT, t.key.tileT);
                    unionCL = (std::min)(unionCL, t.desc.clipX);
                    unionCT = (std::min)(unionCT, t.desc.clipY);
                    unionCR = (std::max)(unionCR, t.desc.clipX + int32_t(t.desc.width));
                    unionCB = (std::max)(unionCB, t.desc.clipY + int32_t(t.desc.height));
                } else {
                    fallbackIdxScratch_.push_back(i);
                }
            }

            bool canMerge = mergedIdxScratch_.size() >= 2 &&
                            unionCR > unionCL && unionCB > unionCT &&
                            unionCL >= minTileL && unionCT >= minTileT;
            uint32_t gridCols = 0, gridRows = 0;
            if (canMerge) {
                const int64_t spanX = int64_t(maxTileL) - int64_t(minTileL);
                const int64_t spanY = int64_t(maxTileT) - int64_t(minTileT);
                if (spanX < 0 || spanY < 0 || (spanX % int64_t(baseW)) != 0 || (spanY % int64_t(baseH)) != 0) {
                    canMerge = false;
                } else {
                    const uint64_t cols64 = static_cast<uint64_t>(spanX / int64_t(baseW)) + 1ULL;
                    const uint64_t rows64 = static_cast<uint64_t>(spanY / int64_t(baseH)) + 1ULL;
                    if (cols64 == 0 || rows64 == 0 || cols64 * rows64 > kTileMapRingCapacity) {
                        canMerge = false;
                    } else {
                        gridCols = static_cast<uint32_t>(cols64);
                        gridRows = static_cast<uint32_t>(rows64);
                    }
                }
            }
            if (canMerge) {
                tileGridScratch_.assign(size_t(gridCols) * size_t(gridRows), TileGridCell{});
                uint32_t mergedMisses = 0;
                for (size_t idx : mergedIdxScratch_) {
                    const auto& t = tiles[idx];
                    const int64_t ox = int64_t(t.key.tileL) - int64_t(minTileL);
                    const int64_t oy = int64_t(t.key.tileT) - int64_t(minTileT);
                    if (ox < 0 || oy < 0 || (ox % int64_t(baseW)) != 0 || (oy % int64_t(baseH)) != 0) {
                        canMerge = false;
                        break;
                    }
                    const size_t gx = static_cast<size_t>(ox / int64_t(baseW));
                    const size_t gy = static_cast<size_t>(oy / int64_t(baseH));
                    const size_t cellIdx = gy * size_t(gridCols) + gx;
                    if (tileGridScratch_[cellIdx].useCellOrigin != 0) {
                        canMerge = false;
                        break;
                    }
                    tileGridScratch_[cellIdx].useCellOrigin = 1;
                    if (wetPool_->Find(t.key) < 0) ++mergedMisses;
                }
                if (canMerge && (wetPool_->OccupiedCount() + mergedMisses > wetPool_->MaxSlots())) {
                    canMerge = false;
                }
            }

            if (canMerge) {
                tileGridScratch_.assign(size_t(gridCols) * size_t(gridRows), TileGridCell{});
                for (size_t idx : mergedIdxScratch_) {
                    const auto& t = tiles[idx];
                    bool wasMiss = false;
                    const int32_t slot = AcquireOrUploadWetTile(t.key, t.host, wasMiss,
                        [&](uint32_t victimIdx) { FlushWetSingleSlot(victimIdx); });
                    if (slot < 0) throw E_INVALIDARG;

                    const uint32_t gx = static_cast<uint32_t>((int64_t(t.key.tileL) - int64_t(minTileL)) / int64_t(baseW));
                    const uint32_t gy = static_cast<uint32_t>((int64_t(t.key.tileT) - int64_t(minTileT)) / int64_t(baseH));
                    TileGridCell cell{};
                    cell.slot = slot;
                    cell.subL = t.desc.clipX;
                    cell.subT = t.desc.clipY;
                    cell.useCellOrigin = 1;
                    cell.origin0X = t.desc.origin0X;
                    cell.origin0Y = t.desc.origin0Y;
                    cell.origin2X = t.desc.origin2X;
                    cell.origin2Y = t.desc.origin2Y;
                    cell.subR = t.desc.clipX + int32_t(t.desc.width);
                    cell.subB = t.desc.clipY + int32_t(t.desc.height);
                    cell.cellW = t.key.width;
                    cell.cellH = t.key.height;
                    tileGridScratch_[size_t(gy) * size_t(gridCols) + size_t(gx)] = cell;

                    const int32_t locX0 = (std::max)(0, t.desc.clipX - t.key.tileL);
                    const int32_t locY0 = (std::max)(0, t.desc.clipY - t.key.tileT);
                    const int32_t locX1 = (std::min)(int32_t(t.key.width), t.desc.clipX + int32_t(t.desc.width) - t.key.tileL);
                    const int32_t locY1 = (std::min)(int32_t(t.key.height), t.desc.clipY + int32_t(t.desc.height) - t.key.tileT);
                    if (t.desc.pickupOnly == 0u) {
                        wetPool_->MarkDirty(static_cast<uint32_t>(slot), locX0, locY0, locX1, locY1, seq);
                    }
                }

                DabWetM3Desc desc = refD;
                desc.clipX = unionCL;
                desc.clipY = unionCT;
                desc.width = static_cast<uint32_t>(unionCR - unionCL);
                desc.height = static_cast<uint32_t>(unionCB - unionCT);
                desc.gridOriginX = minTileL;
                desc.gridOriginY = minTileT;
                desc.tileW = baseW;
                desc.tileH = baseH;
                desc.gridCols = gridCols;
                desc.gridRows = gridRows;
                desc.slotStridePixels = static_cast<uint32_t>(wetPool_->SlotStridePixels());
                DispatchWetM3(desc, tileGridScratch_);
                ++stats_.dab2DMergedDispatches;

                for (size_t idx : fallbackIdxScratch_) {
                    dispatchSingleWetTile(tiles[idx]);
                }
                dispatchedMerged = true;
            }
            }
        }

        if (!dispatchedMerged) {
            for (const auto& t : tiles) {
                dispatchSingleWetTile(t);
            }
        }

        // Read back ONLY the 36-byte sampler reduction buffer (0 tile bytes read back!).
        if (anySampler && outSampler) {
            const auto tRead = std::chrono::steady_clock::now();
            UnbindUavs();
            context_->CopyResource(samplerReadbackBuf_.Get(), samplerAccumBuf_.Get());
            D3D11_MAPPED_SUBRESOURCE mapped{};
            CheckHr(context_->Map(samplerReadbackBuf_.Get(), 0, D3D11_MAP_READ, 0, &mapped));
            const auto* w = static_cast<const uint32_t*>(mapped.pData);
            outSampler->sumA = uint64_t(w[0]) | (uint64_t(w[1]) << 32);
            outSampler->sumR = uint64_t(w[2]) | (uint64_t(w[3]) << 32);
            outSampler->sumG = uint64_t(w[4]) | (uint64_t(w[5]) << 32);
            outSampler->sumB = uint64_t(w[6]) | (uint64_t(w[7]) << 32);
            outSampler->count = w[8];
            context_->Unmap(samplerReadbackBuf_.Get(), 0);
            stats_.wetM3SamplerBytesRead += 36u;
            stats_.totalReadbackSyncUs += ElapsedUs(tRead);
        }
    }

    // -------------------------------------------------------------------------
    // Phase 3B: Mode M2 Running Color / Watercolor / Multi-Color Material Mixing
    // (16-bit stroke alpha ctx+0x148 + 16-bit BGRX color ctx+0x150 + read-only 8-bit
    //  underlay ctx+0x140; Pure-Alpha / Gray+Alpha / Full RGBA tips; Linear & Perceptual).
    // All 16-bit stroke tiles and 8-bit underlay tiles stay resident in VRAM between dabs!
    // -------------------------------------------------------------------------
    void SubmitWetM2Tiles(const std::vector<SingleTileWetM2>& tiles, SamplerAccumDelta* outSampler = nullptr,
                          bool forceUnmergedForTest = false) {
        if (outSampler) *outSampler = {};
        if (tiles.empty()) return;
        EnsureWetM2Initialized();
        const uint64_t seq = ++submitSeq_;

        bool anySampler = false;
        for (const auto& t : tiles) {
            if (t.desc.samplerEnabled && t.desc.width && t.desc.height) {
                anySampler = true;
                break;
            }
        }
        if (anySampler && outSampler) {
            UnbindUavs();
            static constexpr uint32_t kZero10[10] = {};
            context_->UpdateSubresource(samplerAccumBuf_.Get(), 0, nullptr, kZero10, 0, 0);
        }

        auto packUnderlayWH = [](uint32_t w, uint32_t h) noexcept -> uint32_t {
            return (w & 0xFFFFu) | ((h & 0xFFFFu) << 16);
        };

        auto dispatchSingleWetM2Tile = [&](const SingleTileWetM2& t, bool partialTile = false, bool partialFirst = true) {
            if (!t.desc.width || !t.desc.height || !t.key.width || !t.key.height) return;
            bool wasMiss = false;
            const int32_t slot = AcquireOrUploadWetTile(t.key, t.host, wasMiss,
                [&](uint32_t victimIdx) { FlushWetSingleSlot(victimIdx); });
            if (slot < 0) throw E_INVALIDARG;

            const int32_t uSlot = AcquireOrUploadUnderlayTile(t);

            WetM2TileGridCell cell{};
            cell.slot = slot;
            cell.subL = t.desc.clipX;
            cell.subT = t.desc.clipY;
            cell.useCellOrigin = 1;
            cell.origin0X = t.desc.origin0X;
            cell.origin0Y = t.desc.origin0Y;
            cell.origin2X = t.desc.origin2X;
            cell.origin2Y = t.desc.origin2Y;
            cell.underlaySlot = uSlot;
            if (uSlot >= 0) {
                cell.underlayL = t.underlayKey.tileL;
                cell.underlayT = t.underlayKey.tileT;
                cell.underlayW = packUnderlayWH(t.underlayKey.width, t.underlayKey.height);
            }
            cell.subR = t.desc.clipX + int32_t(t.desc.width);
            cell.subB = t.desc.clipY + int32_t(t.desc.height);
            cell.cellW = t.key.width;
            cell.cellH = t.key.height;
            wetM2TileGridScratch_.assign(1, cell);

            if (t.desc.colorPickupOnly == 0u) {
                const int32_t locX0 = (std::max)(0, t.desc.clipX - t.key.tileL);
                const int32_t locY0 = (std::max)(0, t.desc.clipY - t.key.tileT);
                const int32_t locX1 = (std::min)(int32_t(t.key.width), t.desc.clipX + int32_t(t.desc.width) - t.key.tileL);
                const int32_t locY1 = (std::min)(int32_t(t.key.height), t.desc.clipY + int32_t(t.desc.height) - t.key.tileT);
                wetPool_->MarkDirty(static_cast<uint32_t>(slot), locX0, locY0, locX1, locY1, seq);
            }

            DabWetM2Desc desc = t.desc;
            desc.gridOriginX = t.key.tileL;
            desc.gridOriginY = t.key.tileT;
            desc.tileW = t.key.width;
            desc.tileH = t.key.height;
            desc.gridCols = 1;
            desc.gridRows = 1;
            desc.slotStridePixels = static_cast<uint32_t>(wetPool_->SlotStridePixels());
            desc.underlayStridePixels = static_cast<uint32_t>(underlayPool_->SlotStridePixels());
            DispatchWetM2(desc, wetM2TileGridScratch_, partialTile, partialFirst);
            ++stats_.dab2DPerTileDispatches;
        };

        // P1-2: 2-pass separated unmerged multi-tile dispatch (Pass 1 completes 2D reservoir across ALL
        // tiles in the chunk before Pass 2 renders any tile -> zero tile-boundary bilinear seam & zero thrash!).
        auto dispatchUnmergedTwoPass = [&](const std::vector<size_t>& tileIndices, bool mergedAlreadyUpdated) {
            if (tileIndices.empty()) return;
            if (tileIndices.size() == 1u) {
                dispatchSingleWetM2Tile(tiles[tileIndices[0]], mergedAlreadyUpdated, !mergedAlreadyUpdated);
                return;
            }
            const size_t maxChunk = (std::max)(size_t(1),
                (std::min)({size_t(wetPool_->MaxSlots()), size_t(underlayPool_->MaxSlots()), size_t(kTileMapRingCapacity / 2u)}));
            struct PreparedTile {
                DabWetM2Desc desc;
                uint32_t mapOffset = 0;
                bool useRes2D = false;
            };
            std::vector<PreparedTile> prepared;
            prepared.reserve((std::min)(tileIndices.size(), maxChunk));
            size_t cursor = 0;
            bool anyResUpdated = mergedAlreadyUpdated;
            while (cursor < tileIndices.size()) {
                const size_t chunkEnd = (std::min)(tileIndices.size(), cursor + maxChunk);
                const size_t chunkCnt = chunkEnd - cursor;
                // Ensure the entire chunk fits contiguously in wetM2TileMapRingBuf_ without mid-chunk DISCARD!
                if (wetM2TileMapRingCursor_ + chunkCnt > kTileMapRingCapacity) {
                    wetM2TileMapRingCursor_ = 0;
                    ++stats_.ringDiscards;
                }
                prepared.clear();
                for (size_t k = cursor; k < chunkEnd; ++k) {
                    const auto& t = tiles[tileIndices[k]];
                    if (!t.desc.width || !t.desc.height || !t.key.width || !t.key.height) continue;
                    bool wasMiss = false;
                    const int32_t slot = AcquireOrUploadWetTile(t.key, t.host, wasMiss,
                        [&](uint32_t victimIdx) { FlushWetSingleSlot(victimIdx); });
                    if (slot < 0) throw E_INVALIDARG;
                    const int32_t uSlot = AcquireOrUploadUnderlayTile(t);

                    WetM2TileGridCell cell{};
                    cell.slot = slot;
                    cell.subL = t.desc.clipX;
                    cell.subT = t.desc.clipY;
                    cell.useCellOrigin = 1;
                    cell.origin0X = t.desc.origin0X;
                    cell.origin0Y = t.desc.origin0Y;
                    cell.origin2X = t.desc.origin2X;
                    cell.origin2Y = t.desc.origin2Y;
                    cell.underlaySlot = uSlot;
                    if (uSlot >= 0) {
                        cell.underlayL = t.underlayKey.tileL;
                        cell.underlayT = t.underlayKey.tileT;
                        cell.underlayW = packUnderlayWH(t.underlayKey.width, t.underlayKey.height);
                    }
                    cell.subR = t.desc.clipX + int32_t(t.desc.width);
                    cell.subB = t.desc.clipY + int32_t(t.desc.height);
                    cell.cellW = t.key.width;
                    cell.cellH = t.key.height;
                    wetM2TileGridScratch_.assign(1, cell);

                    if (t.desc.colorPickupOnly == 0u) {
                        const int32_t locX0 = (std::max)(0, t.desc.clipX - t.key.tileL);
                        const int32_t locY0 = (std::max)(0, t.desc.clipY - t.key.tileT);
                        const int32_t locX1 = (std::min)(int32_t(t.key.width), t.desc.clipX + int32_t(t.desc.width) - t.key.tileL);
                        const int32_t locY1 = (std::min)(int32_t(t.key.height), t.desc.clipY + int32_t(t.desc.height) - t.key.tileT);
                        wetPool_->MarkDirty(static_cast<uint32_t>(slot), locX0, locY0, locX1, locY1, seq);
                    }

                    DabWetM2Desc desc = t.desc;
                    desc.gridOriginX = t.key.tileL;
                    desc.gridOriginY = t.key.tileT;
                    desc.tileW = t.key.width;
                    desc.tileH = t.key.height;
                    desc.gridCols = 1;
                    desc.gridRows = 1;
                    desc.slotStridePixels = static_cast<uint32_t>(wetPool_->SlotStridePixels());
                    desc.underlayStridePixels = static_cast<uint32_t>(underlayPool_->SlotStridePixels());
                    const uint32_t mapOffset = UploadWetM2TileGrid(wetM2TileGridScratch_);
                    desc.tileMapOffset = mapOffset;
                    const bool useRes2D = (desc.colorMixPaintMode != 0u) && ((desc.colorMixHybridFlags & 1u) != 0u) && (desc.colorPickupOnly == 0u);
                    prepared.push_back({desc, mapOffset, useRes2D});
                }

                // Pass 1: Complete all 2D reservoir partial updates BEFORE any VramAccWetM2 reads t6!
                bool countedSkipThisDab = false;
                for (size_t i = 0; i < prepared.size(); ++i) {
                    const auto& p = prepared[i];
                    if (!p.useRes2D) continue;
                    const bool wholeFootprint = (p.desc.colorMixResFlags & 4u) != 0u;
                    const bool skipUpdate = (((p.desc.colorMixResFlags & 1u) != 0u) || (wholeFootprint && anyResUpdated)) && colorMixResValid_;
                    if (skipUpdate) {
                        if (!countedSkipThisDab && (p.desc.colorMixResFlags & 1u) != 0u) {
                            ++stats_.colorMixReservoirCoalescedSkips;
                            countedSkipThisDab = true;
                        }
                        continue;
                    }
                    const bool isPartialFirst = !anyResUpdated;
                    DispatchColorMixReservoirUpdate(p.desc, p.mapOffset, /*partialTile=*/true, isPartialFirst);
                    anyResUpdated = true;
                }

                // Pass 2: Render all tiles cleanly with the completed 2D reservoir (stays locked on BoundPipeline::WetM2!).
                for (const auto& p : prepared) {
                    DispatchWetM2Shader(p.desc, p.useRes2D);
                    ++stats_.dab2DPerTileDispatches;
                }
                cursor = chunkEnd;
            }
        };

        // Pre-pass batch LRU eviction when the whole dab fits inside wetPool_->MaxSlots().
        if (tiles.size() <= wetPool_->MaxSlots()) {
            protectedSlotMask_.assign(wetPool_->MaxSlots(), uint8_t(0));
            uint32_t missCount = 0;
            for (const auto& t : tiles) {
                if (!t.desc.width || !t.desc.height || !t.key.width || !t.key.height) continue;
                const int32_t existing = wetPool_->Find(t.key);
                if (existing >= 0) protectedSlotMask_[static_cast<size_t>(existing)] = 1u;
                else ++missCount;
            }
            if (wetPool_->OccupiedCount() + missCount > wetPool_->MaxSlots()) {
                const uint32_t needFree = wetPool_->OccupiedCount() + missCount - wetPool_->MaxSlots();
                const uint32_t wantEvict = (std::max)(needFree, (std::min)(wetPool_->MaxSlots() / 4u, 32u));
                EvictWetLruBatch(wantEvict, protectedSlotMask_);
            }
        }

        bool dispatchedMerged = false;
        if (!forceUnmergedForTest && tiles.size() >= 2 && tiles.size() <= wetPool_->MaxSlots() && tiles.size() <= underlayPool_->MaxSlots()) {
            uint32_t baseW = 0, baseH = 0;
            size_t refIdx = tiles.size();
            for (size_t i = 0; i < tiles.size(); ++i) {
                const auto& t = tiles[i];
                if (!t.desc.width || !t.desc.height || !t.key.width || !t.key.height) continue;
                if (refIdx == tiles.size()) refIdx = i;
                baseW = (std::max)(baseW, t.key.width);
                baseH = (std::max)(baseH, t.key.height);
            }
            if (refIdx < tiles.size() && baseW > 0 && baseH > 0) {
            const DabWetM2Desc& refD = tiles[refIdx].desc;

            auto commonParamsMatch = [&](const DabWetM2Desc& d) noexcept -> bool {
                return d.tipW == refD.tipW && d.tipH == refD.tipH &&
                       d.clampX == refD.clampX && d.clampY == refD.clampY &&
                       d.stepX0 == refD.stepX0 && d.stepY0 == refD.stepY0 &&
                       d.stepX2 == refD.stepX2 && d.stepY2 == refD.stepY2 &&
                       d.rowStepX0 == refD.rowStepX0 && d.rowStepY0 == refD.rowStepY0 &&
                       d.rowStepX2 == refD.rowStepX2 && d.rowStepY2 == refD.rowStepY2 &&
                       d.rowStepFracX0 == refD.rowStepFracX0 && d.rowStepFracY0 == refD.rowStepFracY0 &&
                       d.rowStepFracX2 == refD.rowStepFracX2 && d.rowStepFracY2 == refD.rowStepFracY2 &&
                       d.inkDensity == refD.inkDensity && d.targetAlpha == refD.targetAlpha &&
                       d.maxMode == refD.maxMode && d.textured == refD.textured &&
                       d.paperStrength == refD.paperStrength && d.paperInvert == refD.paperInvert &&
                       d.paperFlags == refD.paperFlags && d.paperParam50 == refD.paperParam50 &&
                       d.paperEmphMid == refD.paperEmphMid && d.paperBcLo == refD.paperBcLo &&
                       d.paperBcHi == refD.paperBcHi && d.paperBcOutLo == refD.paperBcOutLo &&
                       d.paperBcOutHi == refD.paperBcOutHi && d.paperBcSlope == refD.paperBcSlope &&
                       d.tipMode == refD.tipMode && d.nonHq == refD.nonHq &&
                       d.paperW == refD.paperW && d.paperH == refD.paperH &&
                       d.paperOffX == refD.paperOffX && d.paperOffY == refD.paperOffY &&
                       d.affineDuLo == refD.affineDuLo && d.affineDuHi == refD.affineDuHi &&
                       d.affineDvLo == refD.affineDvLo && d.affineDvHi == refD.affineDvHi &&
                       d.maskEnabled == refD.maskEnabled && d.maskStrideWords == refD.maskStrideWords &&
                       d.colorPickupOnly == refD.colorPickupOnly &&
                       d.maskBaseX == refD.maskBaseX && d.maskBaseY == refD.maskBaseY &&
                       d.maskWidthPx == refD.maskWidthPx && d.maskHeightPx == refD.maskHeightPx &&
                       d.mainR8 == refD.mainR8 && d.mainG8 == refD.mainG8 && d.mainB8 == refD.mainB8 &&
                       d.usePrecomputedPureColor == refD.usePrecomputedPureColor &&
                       d.subR8 == refD.subR8 && d.subG8 == refD.subG8 && d.subB8 == refD.subB8 &&
                       d.tipPerceptual == refD.tipPerceptual &&
                       d.prePureR16 == refD.prePureR16 && d.prePureG16 == refD.prePureG16 && d.prePureB16 == refD.prePureB16 &&
                       d.perceptualMode == refD.perceptualMode &&
                       d.paintAmt == refD.paintAmt && d.sampA == refD.sampA &&
                       d.perceptualBrightness == refD.perceptualBrightness &&
                       d.sampR16 == refD.sampR16 && d.sampG16 == refD.sampG16 && d.sampB16 == refD.sampB16 &&
                       d.samplerEnabled == refD.samplerEnabled &&
                       d.samplerPerceptual == refD.samplerPerceptual &&
                       d.samplerBrightness == refD.samplerBrightness &&
                       d.naturalMediaMode == refD.naturalMediaMode &&
                       d.colorMixPaintMode == refD.colorMixPaintMode &&
                       d.colorMixCarryRG == refD.colorMixCarryRG &&
                       d.colorMixCarryBW == refD.colorMixCarryBW &&
                       d.colorMixExtraFlags == refD.colorMixExtraFlags &&
                       d.colorMixPad == refD.colorMixPad &&
                       d.colorMixTailRG == refD.colorMixTailRG &&
                       d.colorMixTailBK == refD.colorMixTailBK &&
                       d.colorMixGradOriginX == refD.colorMixGradOriginX &&
                       d.colorMixGradOriginY == refD.colorMixGradOriginY &&
                       d.colorMixGradDirX == refD.colorMixGradDirX &&
                       d.colorMixGradDirY == refD.colorMixGradDirY &&
                       d.colorMixHybridLocalW15 == refD.colorMixHybridLocalW15 &&
                       d.colorMixHybridFlags == refD.colorMixHybridFlags &&
                       d.colorMixResHalfSpan == refD.colorMixResHalfSpan &&
                       d.colorMixResKpRgb == refD.colorMixResKpRgb &&
                       d.colorMixResKpA == refD.colorMixResKpA &&
                       d.colorMixResDiffW == refD.colorMixResDiffW &&
                       d.colorMixResKLoad == refD.colorMixResKLoad &&
                       d.colorMixResKDilute == refD.colorMixResKDilute &&
                       d.colorMixResBlending == refD.colorMixResBlending &&
                       d.colorMixResMaxAlpha == refD.colorMixResMaxAlpha &&
                       d.colorMixResHalfH == refD.colorMixResHalfH &&
                       d.colorMixResBasisUx == refD.colorMixResBasisUx &&
                       d.colorMixResBasisUy == refD.colorMixResBasisUy &&
                       d.colorMixResFlags == refD.colorMixResFlags &&
                       d.circleCx == refD.circleCx &&
                       d.circleCy == refD.circleCy &&
                       d.circleRx == refD.circleRx &&
                       d.circleRy == refD.circleRy &&
                       d.circleCosA == refD.circleCosA &&
                       d.circleSinA == refD.circleSinA &&
                       d.circleAaWidth == refD.circleAaWidth &&
                       d.circleFlags == refD.circleFlags;
            };

            mergedIdxScratch_.clear();
            fallbackIdxScratch_.clear();
            int32_t minTileL = INT32_MAX, minTileT = INT32_MAX;
            int32_t maxTileL = INT32_MIN, maxTileT = INT32_MIN;
            int32_t unionCL = INT32_MAX, unionCT = INT32_MAX;
            int32_t unionCR = INT32_MIN, unionCB = INT32_MIN;

            for (size_t i = 0; i < tiles.size(); ++i) {
                const auto& t = tiles[i];
                if (!t.desc.width || !t.desc.height || !t.key.width || !t.key.height) continue;
                if (t.key.width <= baseW && t.key.height <= baseH &&
                    t.desc.clipX >= t.key.tileL && t.desc.clipY >= t.key.tileT &&
                    t.desc.clipX + int32_t(t.desc.width) <= t.key.tileL + int32_t(t.key.width) &&
                    t.desc.clipY + int32_t(t.desc.height) <= t.key.tileT + int32_t(t.key.height) &&
                    commonParamsMatch(t.desc)) {
                    mergedIdxScratch_.push_back(i);
                    minTileL = (std::min)(minTileL, t.key.tileL);
                    minTileT = (std::min)(minTileT, t.key.tileT);
                    maxTileL = (std::max)(maxTileL, t.key.tileL);
                    maxTileT = (std::max)(maxTileT, t.key.tileT);
                    unionCL = (std::min)(unionCL, t.desc.clipX);
                    unionCT = (std::min)(unionCT, t.desc.clipY);
                    unionCR = (std::max)(unionCR, t.desc.clipX + int32_t(t.desc.width));
                    unionCB = (std::max)(unionCB, t.desc.clipY + int32_t(t.desc.height));
                } else {
                    fallbackIdxScratch_.push_back(i);
                }
            }

            bool canMerge = mergedIdxScratch_.size() >= 2 &&
                            mergedIdxScratch_.size() <= underlayPool_->MaxSlots() &&
                            unionCR > unionCL && unionCB > unionCT &&
                            unionCL >= minTileL && unionCT >= minTileT;
            uint32_t gridCols = 0, gridRows = 0;
            if (canMerge) {
                const int64_t spanX = int64_t(maxTileL) - int64_t(minTileL);
                const int64_t spanY = int64_t(maxTileT) - int64_t(minTileT);
                if (spanX < 0 || spanY < 0 || (spanX % int64_t(baseW)) != 0 || (spanY % int64_t(baseH)) != 0) {
                    canMerge = false;
                } else {
                    const uint64_t cols64 = static_cast<uint64_t>(spanX / int64_t(baseW)) + 1ULL;
                    const uint64_t rows64 = static_cast<uint64_t>(spanY / int64_t(baseH)) + 1ULL;
                    if (cols64 == 0 || rows64 == 0 || cols64 * rows64 > kTileMapRingCapacity) {
                        canMerge = false;
                    } else {
                        gridCols = static_cast<uint32_t>(cols64);
                        gridRows = static_cast<uint32_t>(rows64);
                    }
                }
            }
            if (canMerge) {
                wetM2TileGridScratch_.assign(size_t(gridCols) * size_t(gridRows), WetM2TileGridCell{});
                uint32_t mergedMisses = 0;
                for (size_t idx : mergedIdxScratch_) {
                    const auto& t = tiles[idx];
                    const int64_t ox = int64_t(t.key.tileL) - int64_t(minTileL);
                    const int64_t oy = int64_t(t.key.tileT) - int64_t(minTileT);
                    if (ox < 0 || oy < 0 || (ox % int64_t(baseW)) != 0 || (oy % int64_t(baseH)) != 0) {
                        canMerge = false;
                        break;
                    }
                    const size_t gx = static_cast<size_t>(ox / int64_t(baseW));
                    const size_t gy = static_cast<size_t>(oy / int64_t(baseH));
                    const size_t cellIdx = gy * size_t(gridCols) + gx;
                    if (wetM2TileGridScratch_[cellIdx].useCellOrigin != 0) {
                        canMerge = false;
                        break;
                    }
                    wetM2TileGridScratch_[cellIdx].useCellOrigin = 1;
                    if (wetPool_->Find(t.key) < 0) ++mergedMisses;
                }
                if (canMerge && (wetPool_->OccupiedCount() + mergedMisses > wetPool_->MaxSlots())) {
                    canMerge = false;
                }
            }

            if (canMerge) {
                wetM2TileGridScratch_.assign(size_t(gridCols) * size_t(gridRows), WetM2TileGridCell{});
                for (size_t idx : mergedIdxScratch_) {
                    const auto& t = tiles[idx];
                    bool wasMiss = false;
                    const int32_t slot = AcquireOrUploadWetTile(t.key, t.host, wasMiss,
                        [&](uint32_t victimIdx) { FlushWetSingleSlot(victimIdx); });
                    if (slot < 0) throw E_INVALIDARG;

                    const int32_t uSlot = AcquireOrUploadUnderlayTile(t);

                    const uint32_t gx = static_cast<uint32_t>((int64_t(t.key.tileL) - int64_t(minTileL)) / int64_t(baseW));
                    const uint32_t gy = static_cast<uint32_t>((int64_t(t.key.tileT) - int64_t(minTileT)) / int64_t(baseH));
                    WetM2TileGridCell cell{};
                    cell.slot = slot;
                    cell.subL = t.desc.clipX;
                    cell.subT = t.desc.clipY;
                    cell.useCellOrigin = 1;
                    cell.origin0X = t.desc.origin0X;
                    cell.origin0Y = t.desc.origin0Y;
                    cell.origin2X = t.desc.origin2X;
                    cell.origin2Y = t.desc.origin2Y;
                    cell.underlaySlot = uSlot;
                    if (uSlot >= 0) {
                        cell.underlayL = t.underlayKey.tileL;
                        cell.underlayT = t.underlayKey.tileT;
                        cell.underlayW = packUnderlayWH(t.underlayKey.width, t.underlayKey.height);
                    }
                    cell.subR = t.desc.clipX + int32_t(t.desc.width);
                    cell.subB = t.desc.clipY + int32_t(t.desc.height);
                    cell.cellW = t.key.width;
                    cell.cellH = t.key.height;
                    wetM2TileGridScratch_[size_t(gy) * size_t(gridCols) + size_t(gx)] = cell;

                    if (t.desc.colorPickupOnly == 0u) {
                        const int32_t locX0 = (std::max)(0, t.desc.clipX - t.key.tileL);
                        const int32_t locY0 = (std::max)(0, t.desc.clipY - t.key.tileT);
                        const int32_t locX1 = (std::min)(int32_t(t.key.width), t.desc.clipX + int32_t(t.desc.width) - t.key.tileL);
                        const int32_t locY1 = (std::min)(int32_t(t.key.height), t.desc.clipY + int32_t(t.desc.height) - t.key.tileT);
                        wetPool_->MarkDirty(static_cast<uint32_t>(slot), locX0, locY0, locX1, locY1, seq);
                    }
                }

                DabWetM2Desc desc = refD;
                desc.clipX = unionCL;
                desc.clipY = unionCT;
                desc.width = static_cast<uint32_t>(unionCR - unionCL);
                desc.height = static_cast<uint32_t>(unionCB - unionCT);
                desc.gridOriginX = minTileL;
                desc.gridOriginY = minTileT;
                desc.tileW = baseW;
                desc.tileH = baseH;
                desc.gridCols = gridCols;
                desc.gridRows = gridRows;
                desc.slotStridePixels = static_cast<uint32_t>(wetPool_->SlotStridePixels());
                desc.underlayStridePixels = static_cast<uint32_t>(underlayPool_->SlotStridePixels());
                const bool mergedUseRes = (desc.colorMixPaintMode != 0u) && ((desc.colorMixHybridFlags & 1u) != 0u) && (desc.colorPickupOnly == 0u);
                if (fallbackIdxScratch_.empty() || !mergedUseRes) {
                    DispatchWetM2(desc, wetM2TileGridScratch_, /*partialTile=*/false, /*partialFirst=*/true);
                    ++stats_.dab2DMergedDispatches;
                    if (!fallbackIdxScratch_.empty()) {
                        dispatchUnmergedTwoPass(fallbackIdxScratch_, /*mergedAlreadyUpdated=*/mergedUseRes);
                    }
                } else {
                    // Hybrid merged + fallback with 2D reservoir: pre-ensure contiguous ring space so
                    // fallback uploads never DISCARD mergedMapOffset before merged DispatchWetM2Shader!
                    const size_t needRing = wetM2TileGridScratch_.size() + fallbackIdxScratch_.size();
                    if (needRing <= kTileMapRingCapacity && wetM2TileMapRingCursor_ + needRing > kTileMapRingCapacity) {
                        wetM2TileMapRingCursor_ = 0;
                        ++stats_.ringDiscards;
                    }
                    const uint32_t mergedMapOffset = UploadWetM2TileGrid(wetM2TileGridScratch_);
                    desc.tileMapOffset = mergedMapOffset;
                    const bool skipRes = ((desc.colorMixResFlags & 1u) != 0u) && colorMixResValid_;
                    if (skipRes) {
                        ++stats_.colorMixReservoirCoalescedSkips;
                    } else {
                        DispatchColorMixReservoirUpdate(desc, mergedMapOffset, /*partialTile=*/true, /*partialFirst=*/true);
                    }
                    dispatchUnmergedTwoPass(fallbackIdxScratch_, /*mergedAlreadyUpdated=*/true);
                    DispatchWetM2Shader(desc, /*useRes2D=*/true);
                    ++stats_.dab2DMergedDispatches;
                }
                dispatchedMerged = true;
            }
            }
        }

        if (!dispatchedMerged) {
            if (tiles.size() == 1u) {
                dispatchSingleWetM2Tile(tiles[0], /*partialTile=*/false, /*partialFirst=*/true);
            } else {
                fallbackIdxScratch_.resize(tiles.size());
                for (size_t i = 0; i < tiles.size(); ++i) fallbackIdxScratch_[i] = i;
                dispatchUnmergedTwoPass(fallbackIdxScratch_, /*mergedAlreadyUpdated=*/false);
            }
        }

        // Read back ONLY the 36-byte sampler reduction buffer (0 tile bytes read back!).
        if (anySampler && outSampler) {
            const auto tRead = std::chrono::steady_clock::now();
            UnbindUavs();
            context_->CopyResource(samplerReadbackBuf_.Get(), samplerAccumBuf_.Get());
            D3D11_MAPPED_SUBRESOURCE mapped{};
            CheckHr(context_->Map(samplerReadbackBuf_.Get(), 0, D3D11_MAP_READ, 0, &mapped));
            const auto* w = static_cast<const uint32_t*>(mapped.pData);
            outSampler->sumA = uint64_t(w[0]) | (uint64_t(w[1]) << 32);
            outSampler->sumR = uint64_t(w[2]) | (uint64_t(w[3]) << 32);
            outSampler->sumG = uint64_t(w[4]) | (uint64_t(w[5]) << 32);
            outSampler->sumB = uint64_t(w[6]) | (uint64_t(w[7]) << 32);
            outSampler->count = w[8];
            context_->Unmap(samplerReadbackBuf_.Get(), 0);
            stats_.wetM2SamplerBytesRead += 36u;
            stats_.totalReadbackSyncUs += ElapsedUs(tRead);
        }
    }

    // -------------------------------------------------------------------------
    // Phase 14: Full GPU StrokeToLayer VRAM Compositor (Strictly 0-LSB!)
    // Reads StrokeAlpha directly from VRAM tilePoolBuf_ (ZERO B1 stroke readbacks!)
    // and BaseLayer from read-only VRAM underlayPoolBuf_ (1 upload per stroke tile),
    // computes Dest = Blend(Base, Stroke) in 1 Compute Dispatch per chunk, and
    // unpacks BGRA8 -> CSP DestLayer (destAlpha 1B, destColor 4B BGRX) via SSE2.
    // Atomic pre-check: returns false before writing DestLayer if any stroke tile
    // is not resident in VramTilePool, letting host fall back cleanly to CPU.
    // -------------------------------------------------------------------------
    bool SubmitStrokeToLayerComposite(const StrokeCompositeParams& params,
                                      const std::vector<StrokeCompositeTileInput>& tiles,
                                      const std::vector<uint8_t>& maskBytes,
                                      bool deferDestReadback = false,
                                      bool* outDestDeferred = nullptr) {
        if (outDestDeferred) *outDestDeferred = false;
        const bool isWet16Direct = (params.useWet16Direct != 0u);
        const bool isWetM2Stroke = (!isWet16Direct && params.useWetPoolM2Stroke != 0u);
        const bool usesWetPool = isWet16Direct || isWetM2Stroke;
        if (!isWet16Direct && !IsSupportedGpuStrokeBlendModeForNormTrans(
                static_cast<int32_t>(params.blendMode),
                params.normalizeTransparent != 0u,
                params.alphaWriteEnabled != 0u)) {
            return false;
        }
        if (tiles.empty()) return true;
        if (usesWetPool) {
            if (!wetPool_ || !wetPoolSrv_) return false;
            if (isWet16Direct && (!deferDestReadback || tiles.size() > kDestPoolMaxSlots)) return false;
        } else if (!tilePoolSrv_) {
            return false;
        }

        // Atomic pre-check: EVERY non-empty tile must be resident in VramTilePool/VramWetTilePool with valid sub-rect!
        compositeTileSlotsScratch_.clear();
        compositeTileSlotsScratch_.reserve(tiles.size());
        compositeDualTileSlotsScratch_.clear();
        compositeDualTileSlotsScratch_.reserve(tiles.size());
        bool canDeferDest = deferDestReadback && (tiles.size() <= kDestPoolMaxSlots);
        for (size_t i = 0; i < tiles.size(); ++i) {
            const auto& t = tiles[i];
            if (!t.subW || !t.subH) {
                compositeTileSlotsScratch_.push_back(-1);
                compositeDualTileSlotsScratch_.push_back(-1);
                continue;
            }
            int32_t sSlot = -1;
            if (usesWetPool) {
                if (t.wetStrokeKey.alphaImage == 0u ||
                    t.subX0 < 0 || t.subY0 < 0 ||
                    uint32_t(t.subX0) + t.subW > t.wetStrokeKey.width ||
                    uint32_t(t.subY0) + t.subH > t.wetStrokeKey.height) {
                    return false;
                }
                sSlot = wetPool_->Find(t.wetStrokeKey);
                if (sSlot < 0) return false;
            } else if (t.strokeKey.alphaImage != 0u) {
                if (t.subX0 < 0 || t.subY0 < 0 ||
                    uint32_t(t.subX0) + t.subW > t.strokeKey.width ||
                    uint32_t(t.subY0) + t.subH > t.strokeKey.height) {
                    return false;
                }
                sSlot = pool_->Find(t.strokeKey);
                if (sSlot < 0) return false;
            } else if (!params.dualActive || !t.hasDualStroke) {
                return false;
            }
            int32_t dDualSlot = -1;
            if (!usesWetPool && params.dualActive && t.hasDualStroke) {
                if (t.dualSubX0 < 0 || t.dualSubY0 < 0 ||
                    uint32_t(t.dualSubX0) + t.subW > t.dualStrokeKey.width ||
                    uint32_t(t.dualSubY0) + t.subH > t.dualStrokeKey.height) {
                    return false;
                }
                dDualSlot = pool_->Find(t.dualStrokeKey);
                if (dDualSlot < 0) return false;
            }
            if (t.hasBase) {
                if (t.baseSubX0 < 0 || t.baseSubY0 < 0 ||
                    uint32_t(t.baseSubX0) + t.subW > t.baseKey.width ||
                    uint32_t(t.baseSubY0) + t.subH > t.baseKey.height) {
                    return false;
                }
            }
            compositeTileSlotsScratch_.push_back(sSlot);
            compositeDualTileSlotsScratch_.push_back(dDualSlot);
            if (canDeferDest) {
                if (!t.destPagedBlock || !t.destTileAlphaBase || !t.destTileColorBase ||
                    !t.destTileW || !t.destTileH || t.destTileW > 256u || t.destTileH > 256u ||
                    t.destSubX0 < 0 || t.destSubY0 < 0 ||
                    uint32_t(t.destSubX0) + t.subW > t.destTileW ||
                    uint32_t(t.destSubY0) + t.subH > t.destTileH) {
                    canDeferDest = false;
                } else {
                    for (size_t j = 0; j < i; ++j) {
                        if (tiles[j].subW && tiles[j].subH && tiles[j].destPagedBlock == t.destPagedBlock) {
                            canDeferDest = false;
                            break;
                        }
                    }
                }
            }
        }
        if (isWet16Direct && !canDeferDest) return false;

        EnsureStrokeCompositeInitialized();

        const bool writeColor = isWet16Direct ? true : (params.blendMode != 27u);
        const bool writeAlpha = isWet16Direct
            ? (params.alphaWriteEnabled != 0u)
            : ((params.blendMode == 27u) ||
               ((params.alphaWriteEnabled != 0u) &&
                (params.blendMode == 0u || params.blendMode == 1u || params.blendMode == 2u ||
                 params.normalizeTransparent != 0u)));
        const uint32_t strokeStridePx = usesWetPool
            ? static_cast<uint32_t>(wetPool_->SlotStridePixels())
            : static_cast<uint32_t>(pool_->SlotStridePixels());
        const uint32_t wetModeFlags = isWet16Direct
            ? 0x04000000u
            : (isWetM2Stroke ? (0x02000000u | (params.enableWetM2Dither ? 0x08000000u : 0u)) : 0u);

        // Upload optional 8-bit selection mask bytes (packed into uint32 words) once for all chunks.
        bool anyMask = false;
        for (const auto& t : tiles) {
            if (t.subW && t.subH && t.hasMask) { anyMask = true; break; }
        }
        if (anyMask && !maskBytes.empty()) {
            const size_t wordCount = (maskBytes.size() + 3u) / 4u;
            compositeMaskWordsScratch_.assign(wordCount, 0u);
            std::memcpy(compositeMaskWordsScratch_.data(), maskBytes.data(), maskBytes.size());
            UploadStructuredU32(compositeMaskTex_, ++texClock_, compositeMaskWordsScratch_);
        }

        // Phase 20A (Phase 14B): VRAM-Resident DestLayer path — writes Blend(Base, Stroke)
        // directly into destPoolBuf_ with ZERO synchronous Map(READ) GPU->CPU stall!
        // Flushes cleanly on B1/B2/B3/B4 barriers or StrokeEnd via SSE2 unpack (100% 0-LSB!).
        if (canDeferDest) {
            EnsureDestPoolInitialized();
            const auto tDisp = std::chrono::steady_clock::now();
            auto& jobList = compositeJobsScratch_[0];
            jobList.clear();
            uint32_t maxW = 0, maxH = 0;

            // Pre-protect incoming destPagedBlocks before acquiring slots so LRU never evicts a sibling!
            std::array<bool, kDestPoolMaxSlots> protectedDest{};
            for (const auto& t : tiles) {
                if (!t.subW || !t.subH) continue;
                const int32_t ex = FindDestSlotByBlock(t.destPagedBlock);
                if (ex >= 0) protectedDest[static_cast<size_t>(ex)] = true;
            }

            for (size_t ti = 0; ti < tiles.size(); ++ti) {
                const auto& t = tiles[ti];
                if (!t.subW || !t.subH) continue;
                const int32_t sSlot = compositeTileSlotsScratch_[ti];
                int32_t bSlot = -1;
                if (t.hasBase && t.baseHost.alphaData && t.baseHost.colorData &&
                    t.baseKey.width && t.baseKey.height) {
                    bSlot = AcquireOrUploadBaseTile(t.baseKey, t.baseHost);
                }

                const int32_t dSlot = AcquireOrPrepareDestSlot(t, writeColor, writeAlpha, protectedDest, /*forceUploadDest=*/isWet16Direct);
                if (dSlot < 0) {
                    canDeferDest = false;
                    break;
                }
                protectedDest[static_cast<size_t>(dSlot)] = true;
                auto& ds = destSlots_[static_cast<size_t>(dSlot)];
                const int32_t rx0 = t.destSubX0;
                const int32_t ry0 = t.destSubY0;
                const int32_t rx1 = t.destSubX0 + int32_t(t.subW);
                const int32_t ry1 = t.destSubY0 + int32_t(t.subH);
                if (!ds.dirty) {
                    ds.dirty = true;
                    ds.dirtyX0 = rx0; ds.dirtyY0 = ry0; ds.dirtyX1 = rx1; ds.dirtyY1 = ry1;
                } else {
                    ds.dirtyX0 = (std::min)(ds.dirtyX0, rx0);
                    ds.dirtyY0 = (std::min)(ds.dirtyY0, ry0);
                    ds.dirtyX1 = (std::max)(ds.dirtyX1, rx1);
                    ds.dirtyY1 = (std::max)(ds.dirtyY1, ry1);
                }
                ds.dirtyColor = ds.dirtyColor || writeColor;
                ds.dirtyAlpha = ds.dirtyAlpha || writeAlpha;

                StrokeCompositeTileJob job{};
                job.strokeSlot = sSlot;
                job.baseSlot = bSlot;
                job.strokeTileW = usesWetPool ? t.wetStrokeKey.width : ((sSlot >= 0) ? t.strokeKey.width : t.dualStrokeKey.width);
                job.baseTileW = t.hasBase ? t.baseKey.width : job.strokeTileW;
                job.subX0 = (sSlot >= 0) ? static_cast<uint32_t>(t.subX0) : 0u;
                job.subY0 = (sSlot >= 0) ? static_cast<uint32_t>(t.subY0) : 0u;
                job.subW = t.subW;
                job.subH = t.subH;
                job.baseSubX0 = t.hasBase ? static_cast<uint32_t>(t.baseSubX0) : 0u;
                job.baseSubY0 = t.hasBase ? static_cast<uint32_t>(t.baseSubY0) : 0u;
                job.outOffsetPixels = static_cast<uint32_t>(dSlot) * kDestSlotStridePixels +
                                      static_cast<uint32_t>(t.destSubY0) * t.destTileW +
                                      static_cast<uint32_t>(t.destSubX0);
                job.maskOffsetBytes = t.hasMask ? t.maskOffsetBytes : 0u;
                job.hasMask = (t.hasMask && anyMask && compositeMaskTex_.srv) ? 1u : 0u;
                job.maskPitch = t.subW;
                job.outStridePixels = t.destTileW;
                {
                    const int32_t oTileL = usesWetPool ? t.wetStrokeKey.tileL : ((sSlot >= 0) ? t.strokeKey.tileL : t.dualStrokeKey.tileL);
                    const int32_t oTileT = usesWetPool ? t.wetStrokeKey.tileT : ((sSlot >= 0) ? t.strokeKey.tileT : t.dualStrokeKey.tileT);
                    const uint32_t gx0 = static_cast<uint32_t>(oTileL + t.subX0 + 32768) & 0xFFFFu;
                    const uint32_t gy0 = static_cast<uint32_t>(oTileT + t.subY0 + 32768) & 0xFFFFu;
                    job.canvasOriginXY = gx0 | (gy0 << 16);
                }
                job.dualStrokeSlot = compositeDualTileSlotsScratch_[ti];
                job.dualTileW = (job.dualStrokeSlot >= 0) ? t.dualStrokeKey.width : job.strokeTileW;
                job.dualSubX0 = (job.dualStrokeSlot >= 0) ? static_cast<uint32_t>(t.dualSubX0) : 0u;
                job.dualSubY0 = (job.dualStrokeSlot >= 0) ? static_cast<uint32_t>(t.dualSubY0) : 0u;
                jobList.push_back(job);
                if (t.subW > maxW) maxW = t.subW;
                if (t.subH > maxH) maxH = t.subH;
                if (t.destPagedBlock) {
                    underlayPool_->InvalidateBlock(t.destPagedBlock);
                }
            }
            if (canDeferDest && !jobList.empty()) {
                {
                    D3D11_MAPPED_SUBRESOURCE m{};
                    CheckHr(context_->Map(strokeCompositeJobBuf_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
                    std::memcpy(m.pData, jobList.data(), jobList.size() * sizeof(StrokeCompositeTileJob));
                    context_->Unmap(strokeCompositeJobBuf_.Get(), 0);
                }
                {
                    D3D11_MAPPED_SUBRESOURCE m{};
                    CheckHr(context_->Map(strokeCompositeCb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
                    StrokeCompositeCB cb{};
                    cb.tileCount = static_cast<uint32_t>(jobList.size());
                    cb.blendMode = params.blendMode;
                    cb.opacity = params.opacity;
                    cb.alphaWriteEnabled = params.alphaWriteEnabled;
                    cb.constR = params.constR & 0xFFu;
                    cb.constG = params.constG & 0xFFu;
                    cb.constB = params.constB & 0xFFu;
                    cb.strokeSlotStridePixels = strokeStridePx;
                    cb.baseSlotStridePixels = static_cast<uint32_t>(underlayPool_->SlotStridePixels());
                    cb.maxSubW = maxW;
                    cb.maxSubH = maxH;
                    const uint32_t blByte = (params.colorMixingQ15 == 0x80000000u)
                        ? 0u
                        : static_cast<uint32_t>((std::min<uint32_t>)(255u, (params.colorMixingQ15 * 255u + 16384u) >> 15));
                    cb.flags = (anyMask ? 1u : 0u) | 2u | (params.usePerPixelStrokeColor ? 4u : 0u) |
                               ((!usesWetPool && params.dualActive) ? (8u | ((params.dualBlendMode & 0xFu) << 4)) : 0u) |
                               ((params.colorMixPaintMode & 3u) << 8) |
                               (params.useColorMixSelfMixedColor ? 1024u : 0u) |
                               (params.normalizeTransparent ? 2048u : 0u) |
                               (params.normTransNonTs ? 4096u : 0u) |
                               (params.colorMixSoftOpaqueCap ? 8192u : 0u) |
                               (blByte << 16) | 0x01000000u | wetModeFlags;
                    std::memcpy(m.pData, &cb, sizeof(cb));
                    context_->Unmap(strokeCompositeCb_.Get(), 0);
                }
                UnbindUavs();
                ID3D11Buffer* cbs[] = {strokeCompositeCb_.Get()};
                ID3D11ShaderResourceView* srvs[5] = {
                    tilePoolSrv_.Get(),
                    underlayPoolSrv_.Get(),
                    strokeCompositeJobSrv_.Get(),
                    (anyMask && compositeMaskTex_.srv) ? compositeMaskTex_.srv.Get() : dummyMaskSrv_.Get(),
                    usesWetPool ? wetPoolSrv_.Get() : nullptr
                };
                ID3D11UnorderedAccessView* uavs[2] = {destPoolUav_.Get(), nullptr};
                context_->CSSetShader(strokeCompositeShader_.Get(), nullptr, 0);
                context_->CSSetConstantBuffers(0, 1, cbs);
                context_->CSSetShaderResources(0, 5, srvs);
                context_->CSSetUnorderedAccessViews(0, 2, uavs, nullptr);
                boundPipeline_ = BoundPipeline::None;
                boundUav_ = BoundUavMode::None;

                context_->Dispatch((maxW + 15u) / 16u, (maxH + 15u) / 16u, static_cast<UINT>(jobList.size()));

                ID3D11UnorderedAccessView* nullUavs[2] = {nullptr, nullptr};
                ID3D11ShaderResourceView* nullSrvs[5] = {nullptr, nullptr, nullptr, nullptr, nullptr};
                context_->CSSetUnorderedAccessViews(0, 2, nullUavs, nullptr);
                context_->CSSetShaderResources(0, 5, nullSrvs);

                ++stats_.strokeCompositeDispatches;
                ++stats_.strokeCompositeDestDeferred;
                stats_.strokeCompositeTiles += jobList.size();
                stats_.totalDispatchSubmitUs += ElapsedUs(tDisp);
                if (outDestDeferred) *outDestDeferred = true;
                return true;
            }
            if (isWet16Direct) return false;
        }

        // Immediate mode: ensure no stale resident DestLayer slot conflicts with immediate RAM writes.
        for (const auto& t : tiles) {
            if (t.destPagedBlock) {
                const int32_t ex = FindDestSlotByBlock(t.destPagedBlock);
                if (ex >= 0) {
                    if (destSlots_[static_cast<size_t>(ex)].dirty) FlushDestSlot(static_cast<uint32_t>(ex));
                    EvictDestSlot(static_cast<uint32_t>(ex));
                }
            }
        }

        // Partition tiles into chunks fitting both compositeOutCapPixels_ and underlayPool_->MaxSlots().
        struct ChunkRange {
            size_t beginIdx = 0;
            size_t endIdx = 0;
            uint32_t totalPixels = 0;
        };
        std::vector<ChunkRange> chunks;
        {
            const uint32_t maxTilesPerChunk = (std::max)(1u, (std::min)(underlayPool_->MaxSlots(), kMaxCompositeJobsPerChunk));
            size_t i = 0;
            while (i < tiles.size()) {
                size_t start = i;
                uint32_t accPixels = 0;
                uint32_t accTiles = 0;
                while (i < tiles.size() && accTiles < maxTilesPerChunk) {
                    const uint32_t px = tiles[i].subW * tiles[i].subH;
                    if (px > compositeOutCapPixels_) return false;
                    if (accTiles > 0 && accPixels + px > compositeOutCapPixels_) break;
                    accPixels += px;
                    ++accTiles;
                    ++i;
                }
                if (accPixels > 0) chunks.push_back({start, i, accPixels});
            }
        }
        if (chunks.empty()) return true;

        auto unpackTileSse2 = [&](const StrokeCompositeTileInput& t, const uint32_t* srcBgra) noexcept {
            const uint32_t w = t.subW;
            const uint32_t h = t.subH;
            const __m128i rgbMask = _mm_set1_epi32(0x00FFFFFF);
            const __m128i xMask = _mm_set1_epi32(static_cast<int>(0xFF000000u));
            const bool doC = writeColor && (t.destColorData != nullptr);
            const bool doA = writeAlpha && (t.destAlphaData != nullptr);
            for (uint32_t dy = 0; dy < h; ++dy) {
                const uint32_t* sRow = srcBgra + size_t(dy) * size_t(w);
                uint32_t* cRow = doC ? reinterpret_cast<uint32_t*>(t.destColorData + size_t(dy) * size_t(t.destColorPitch)) : nullptr;
                uint8_t* aRow = doA ? (t.destAlphaData + size_t(dy) * size_t(t.destAlphaPitch)) : nullptr;
                uint32_t x = 0;
                if (doC && doA) {
                    for (; x + 4u <= w; x += 4u) {
                        const __m128i gpuV = _mm_loadu_si128(reinterpret_cast<const __m128i*>(sRow + x));
                        const __m128i curC = _mm_loadu_si128(reinterpret_cast<const __m128i*>(cRow + x));
                        const __m128i outC = _mm_or_si128(_mm_and_si128(gpuV, rgbMask), _mm_and_si128(curC, xMask));
                        _mm_storeu_si128(reinterpret_cast<__m128i*>(cRow + x), outC);
                        const __m128i a32 = _mm_srli_epi32(gpuV, 24);
                        const __m128i a16 = _mm_packs_epi32(a32, a32);
                        const __m128i a8 = _mm_packus_epi16(a16, a16);
                        const uint32_t packed4 = static_cast<uint32_t>(_mm_cvtsi128_si32(a8));
                        std::memcpy(aRow + x, &packed4, 4);
                    }
                    for (; x < w; ++x) {
                        const uint32_t px = sRow[x];
                        cRow[x] = (px & 0x00FFFFFFu) | (cRow[x] & 0xFF000000u);
                        aRow[x] = static_cast<uint8_t>(px >> 24);
                    }
                } else if (doC) {
                    for (; x + 4u <= w; x += 4u) {
                        const __m128i gpuV = _mm_loadu_si128(reinterpret_cast<const __m128i*>(sRow + x));
                        const __m128i curC = _mm_loadu_si128(reinterpret_cast<const __m128i*>(cRow + x));
                        const __m128i outC = _mm_or_si128(_mm_and_si128(gpuV, rgbMask), _mm_and_si128(curC, xMask));
                        _mm_storeu_si128(reinterpret_cast<__m128i*>(cRow + x), outC);
                    }
                    for (; x < w; ++x) {
                        cRow[x] = (sRow[x] & 0x00FFFFFFu) | (cRow[x] & 0xFF000000u);
                    }
                } else if (doA) {
                    for (; x + 4u <= w; x += 4u) {
                        const __m128i gpuV = _mm_loadu_si128(reinterpret_cast<const __m128i*>(sRow + x));
                        const __m128i a32 = _mm_srli_epi32(gpuV, 24);
                        const __m128i a16 = _mm_packs_epi32(a32, a32);
                        const __m128i a8 = _mm_packus_epi16(a16, a16);
                        const uint32_t packed4 = static_cast<uint32_t>(_mm_cvtsi128_si32(a8));
                        std::memcpy(aRow + x, &packed4, 4);
                    }
                    for (; x < w; ++x) {
                        aRow[x] = static_cast<uint8_t>(sRow[x] >> 24);
                    }
                }
            }
        };

        auto enqueueChunk = [&](size_t chunkIdx, int bufIdx) {
            const auto tDisp = std::chrono::steady_clock::now();
            const ChunkRange cr = chunks[chunkIdx];
            auto& jobList = compositeJobsScratch_[bufIdx];
            auto& idxList = compositeTileIdxScratch_[bufIdx];
            jobList.clear();
            idxList.clear();
            uint32_t outCursor = 0;
            uint32_t maxW = 0, maxH = 0;

            for (size_t ti = cr.beginIdx; ti < cr.endIdx; ++ti) {
                const auto& t = tiles[ti];
                if (!t.subW || !t.subH) continue;
                const int32_t sSlot = compositeTileSlotsScratch_[ti];
                int32_t bSlot = -1;
                if (t.hasBase && t.baseHost.alphaData && t.baseHost.colorData &&
                    t.baseKey.width && t.baseKey.height) {
                    bSlot = AcquireOrUploadBaseTile(t.baseKey, t.baseHost);
                }

                StrokeCompositeTileJob job{};
                job.strokeSlot = sSlot;
                job.baseSlot = bSlot;
                job.strokeTileW = usesWetPool ? t.wetStrokeKey.width : ((sSlot >= 0) ? t.strokeKey.width : t.dualStrokeKey.width);
                job.baseTileW = t.hasBase ? t.baseKey.width : job.strokeTileW;
                job.subX0 = (sSlot >= 0) ? static_cast<uint32_t>(t.subX0) : 0u;
                job.subY0 = (sSlot >= 0) ? static_cast<uint32_t>(t.subY0) : 0u;
                job.subW = t.subW;
                job.subH = t.subH;
                job.baseSubX0 = t.hasBase ? static_cast<uint32_t>(t.baseSubX0) : 0u;
                job.baseSubY0 = t.hasBase ? static_cast<uint32_t>(t.baseSubY0) : 0u;
                job.outOffsetPixels = outCursor;
                job.maskOffsetBytes = t.hasMask ? t.maskOffsetBytes : 0u;
                job.hasMask = (t.hasMask && anyMask && compositeMaskTex_.srv) ? 1u : 0u;
                job.maskPitch = t.subW;
                {
                    const int32_t oTileL = usesWetPool ? t.wetStrokeKey.tileL : ((sSlot >= 0) ? t.strokeKey.tileL : t.dualStrokeKey.tileL);
                    const int32_t oTileT = usesWetPool ? t.wetStrokeKey.tileT : ((sSlot >= 0) ? t.strokeKey.tileT : t.dualStrokeKey.tileT);
                    const uint32_t gx0 = static_cast<uint32_t>(oTileL + t.subX0 + 32768) & 0xFFFFu;
                    const uint32_t gy0 = static_cast<uint32_t>(oTileT + t.subY0 + 32768) & 0xFFFFu;
                    job.canvasOriginXY = gx0 | (gy0 << 16);
                }
                job.dualStrokeSlot = compositeDualTileSlotsScratch_[ti];
                job.dualTileW = (job.dualStrokeSlot >= 0) ? t.dualStrokeKey.width : job.strokeTileW;
                job.dualSubX0 = (job.dualStrokeSlot >= 0) ? static_cast<uint32_t>(t.dualSubX0) : 0u;
                job.dualSubY0 = (job.dualStrokeSlot >= 0) ? static_cast<uint32_t>(t.dualSubY0) : 0u;
                jobList.push_back(job);
                idxList.push_back(ti);
                outCursor += t.subW * t.subH;
                if (t.subW > maxW) maxW = t.subW;
                if (t.subH > maxH) maxH = t.subH;
            }
            if (jobList.empty()) return;

            {
                D3D11_MAPPED_SUBRESOURCE m{};
                CheckHr(context_->Map(strokeCompositeJobBuf_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
                std::memcpy(m.pData, jobList.data(), jobList.size() * sizeof(StrokeCompositeTileJob));
                context_->Unmap(strokeCompositeJobBuf_.Get(), 0);
            }
            {
                D3D11_MAPPED_SUBRESOURCE m{};
                CheckHr(context_->Map(strokeCompositeCb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
                StrokeCompositeCB cb{};
                cb.tileCount = static_cast<uint32_t>(jobList.size());
                cb.blendMode = params.blendMode;
                cb.opacity = params.opacity;
                cb.alphaWriteEnabled = params.alphaWriteEnabled;
                cb.constR = params.constR & 0xFFu;
                cb.constG = params.constG & 0xFFu;
                cb.constB = params.constB & 0xFFu;
                cb.strokeSlotStridePixels = strokeStridePx;
                cb.baseSlotStridePixels = static_cast<uint32_t>(underlayPool_->SlotStridePixels());
                cb.maxSubW = maxW;
                cb.maxSubH = maxH;
                const uint32_t blByte = (params.colorMixingQ15 == 0x80000000u)
                    ? 0u
                    : static_cast<uint32_t>((std::min<uint32_t>)(255u, (params.colorMixingQ15 * 255u + 16384u) >> 15));
                cb.flags = (anyMask ? 1u : 0u) | (params.usePerPixelStrokeColor ? 4u : 0u) |
                           ((!usesWetPool && params.dualActive) ? (8u | ((params.dualBlendMode & 0xFu) << 4)) : 0u) |
                           ((params.colorMixPaintMode & 3u) << 8) |
                           (params.useColorMixSelfMixedColor ? 1024u : 0u) |
                           (params.normalizeTransparent ? 2048u : 0u) |
                           (params.normTransNonTs ? 4096u : 0u) |
                           (params.colorMixSoftOpaqueCap ? 8192u : 0u) |
                           (blByte << 16) | 0x01000000u | wetModeFlags;
                std::memcpy(m.pData, &cb, sizeof(cb));
                context_->Unmap(strokeCompositeCb_.Get(), 0);
            }

            // Strictly unbind tilePoolUav_/wetPoolUav_ before reading as SRV!
            UnbindUavs();
            ID3D11Buffer* cbs[] = {strokeCompositeCb_.Get()};
            ID3D11ShaderResourceView* srvs[5] = {
                tilePoolSrv_.Get(),
                underlayPoolSrv_.Get(),
                strokeCompositeJobSrv_.Get(),
                (anyMask && compositeMaskTex_.srv) ? compositeMaskTex_.srv.Get() : dummyMaskSrv_.Get(),
                usesWetPool ? wetPoolSrv_.Get() : nullptr
            };
            ID3D11UnorderedAccessView* uavs[2] = {strokeCompositeOutUav_.Get(), nullptr};
            context_->CSSetShader(strokeCompositeShader_.Get(), nullptr, 0);
            context_->CSSetConstantBuffers(0, 1, cbs);
            context_->CSSetShaderResources(0, 5, srvs);
            context_->CSSetUnorderedAccessViews(0, 2, uavs, nullptr);
            boundPipeline_ = BoundPipeline::None;
            boundUav_ = BoundUavMode::None;

            context_->Dispatch((maxW + 15u) / 16u, (maxH + 15u) / 16u, static_cast<UINT>(jobList.size()));

            // Unbind SRVs & UAVs immediately so subsequent dab dispatches can rebind tilePoolUav_/wetPoolUav_ cleanly!
            ID3D11UnorderedAccessView* nullUavs[2] = {nullptr, nullptr};
            ID3D11ShaderResourceView* nullSrvs[5] = {nullptr, nullptr, nullptr, nullptr, nullptr};
            context_->CSSetUnorderedAccessViews(0, 2, nullUavs, nullptr);
            context_->CSSetShaderResources(0, 5, nullSrvs);

            const UINT copyBytes = static_cast<UINT>(uint64_t(outCursor) * sizeof(uint32_t));
            D3D11_BOX srcBox{0, 0, 0, copyBytes, 1, 1};
            context_->CopySubresourceRegion(strokeCompositeReadbackBuf_[bufIdx].Get(), 0, 0, 0, 0,
                                            strokeCompositeOutBuf_.Get(), 0, &srcBox);
            context_->Flush();

            ++stats_.strokeCompositeDispatches;
            stats_.strokeCompositeTiles += jobList.size();
            stats_.totalDispatchSubmitUs += ElapsedUs(tDisp);
        };

        auto consumeChunk = [&](int bufIdx) {
            const auto& jobList = compositeJobsScratch_[bufIdx];
            const auto& idxList = compositeTileIdxScratch_[bufIdx];
            if (jobList.empty()) return;
            const auto tRead = std::chrono::steady_clock::now();
            D3D11_MAPPED_SUBRESOURCE mapped{};
            CheckHr(context_->Map(strokeCompositeReadbackBuf_[bufIdx].Get(), 0, D3D11_MAP_READ, 0, &mapped));
            const auto* outBase = static_cast<const uint32_t*>(mapped.pData);
            for (size_t j = 0; j < jobList.size(); ++j) {
                const auto& t = tiles[idxList[j]];
                unpackTileSse2(t, outBase + jobList[j].outOffsetPixels);
                if (t.destPagedBlock) {
                    underlayPool_->InvalidateBlock(t.destPagedBlock);
                }
            }
            context_->Unmap(strokeCompositeReadbackBuf_[bufIdx].Get(), 0);
            stats_.totalReadbackSyncUs += ElapsedUs(tRead);
        };

        // Ping-Pong chunked execution: overlap chunk N+1 GPU compute+DMA with chunk N SSE2 unpack!
        int curBuf = 0;
        enqueueChunk(0, curBuf);
        for (size_t c = 1; c < chunks.size(); ++c) {
            const int nextBuf = curBuf ^ 1;
            enqueueChunk(c, nextBuf);
            ++stats_.pingPongOverlaps;
            consumeChunk(curBuf);
            curBuf = nextBuf;
        }
        consumeChunk(curBuf);
        return true;
    }

    // Phase 14 startup 0-LSB self-test across ALL 8 GPU StrokeToLayer blend modes
    // (Normal, Darken, Multiply, Lighten, Screen, Add, Overlay, Erase) x Blank/NonBlank/AlphaLock/SubOp/SelMask.
    bool WarmupStrokeCompositeSelfTest() noexcept {
        try {
            constexpr uint32_t kW = 32, kH = 32;
            constexpr uint32_t kN = kW * kH;
            std::vector<uint16_t> strokeAlpha(kN, 0u);
            std::vector<uint32_t> strokeColor(kN, 0u);
            std::vector<uint8_t> baseAlpha(kN, 0u);
            std::vector<uint32_t> baseColor(kN, 0u);
            std::vector<uint8_t> maskBytes(kN, 0u);

            uint32_t rng = 0x13579BDFu;
            auto nextRng = [&]() noexcept -> uint32_t {
                rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
                return rng;
            };
            for (uint32_t i = 0; i < kN; ++i) {
                const uint32_t r = nextRng();
                if ((i & 7u) == 0u) strokeAlpha[i] = 0u;
                else if ((i & 7u) == 1u) strokeAlpha[i] = 32768u;
                else if ((i & 7u) == 2u) strokeAlpha[i] = 1u;
                else strokeAlpha[i] = static_cast<uint16_t>((r & 0x7FFFu) + 1u);

                const uint32_t b = nextRng();
                if ((i & 5u) == 0u) baseAlpha[i] = 0u;
                else if ((i & 5u) == 1u) baseAlpha[i] = 255u;
                else baseAlpha[i] = static_cast<uint8_t>((b & 0xFFu) | 1u);
                baseColor[i] = (b & 0x00FFFFFFu) | 0xA5000000u; // non-zero pad byte to verify preservation!
                maskBytes[i] = ((i & 3u) == 0u) ? 0u : (((i & 3u) == 1u) ? 255u : static_cast<uint8_t>(nextRng() & 0xFFu));
            }

            // Upload stroke tile directly into VramTilePool (non-blank)
            const TileKey sKey{0xC0010001ULL, 0ULL, 0, 0, kW, kH};
            HostTileView sHost{};
            sHost.alphaData = reinterpret_cast<uint8_t*>(strokeAlpha.data());
            sHost.alphaPitch = int32_t(kW * sizeof(uint16_t));
            sHost.colorData = reinterpret_cast<uint8_t*>(strokeColor.data());
            sHost.colorPitch = int32_t(kW * sizeof(uint32_t));
            sHost.alphaBlock = 0xC0011001ULL;
            sHost.colorBlock = 0xC0011001ULL;
            bool wasMiss = false;
            const int32_t sSlot = AcquireOrUploadTile(sKey, sHost, wasMiss, [&](uint32_t idx) { FlushSingleSlot(idx); });
            if (sSlot < 0) return false;

            const uint32_t modes[] = {0u, 1u, 2u, 7u, 8u, 11u, 14u, 27u};
            std::vector<uint8_t> destAlpha(kN);
            std::vector<uint32_t> destColor(kN);

            for (uint32_t mode : modes) {
                for (int variant = 0; variant < 4; ++variant) {
                    const bool hasBase = (variant != 0);
                    const bool alphaLock = (variant == 2);
                    const bool useMask = (variant == 3);
                    const uint32_t opacity = (variant == 1) ? 32768u : 19733u;

                    if (hasBase) {
                        destAlpha = baseAlpha;
                        destColor = baseColor;
                    } else {
                        std::fill(destAlpha.begin(), destAlpha.end(), uint8_t(0));
                        std::fill(destColor.begin(), destColor.end(), uint32_t(0x5A000000u));
                    }

                    StrokeCompositeParams p{};
                    p.blendMode = mode;
                    p.opacity = opacity;
                    p.alphaWriteEnabled = alphaLock ? 0u : 1u;
                    p.constR = 213u;
                    p.constG = 97u;
                    p.constB = 148u;

                    StrokeCompositeTileInput in{};
                    in.strokeKey = sKey;
                    in.subX0 = 0; in.subY0 = 0; in.subW = kW; in.subH = kH;
                    in.hasBase = hasBase;
                    if (hasBase) {
                        in.baseKey = {0xC0020001ULL, 0, 0, kW, kH};
                        in.baseHost.alphaData = baseAlpha.data();
                        in.baseHost.alphaPitch = int32_t(kW);
                        in.baseHost.colorData = reinterpret_cast<uint8_t*>(baseColor.data());
                        in.baseHost.colorPitch = int32_t(kW * sizeof(uint32_t));
                        in.baseHost.colorStep = 4;
                        in.baseHost.pagedBlock = 0xC0021001ULL;
                        in.baseHost.gen = 1u;
                    }
                    in.destAlphaData = destAlpha.data();
                    in.destAlphaPitch = int32_t(kW);
                    in.destColorData = reinterpret_cast<uint8_t*>(destColor.data());
                    in.destColorPitch = int32_t(kW * sizeof(uint32_t));
                    in.destPagedBlock = 0xC0031001ULL;
                    in.hasMask = useMask;
                    in.maskOffsetBytes = 0u;

                    if (!SubmitStrokeToLayerComposite(p, {in}, maskBytes)) {
                        FlushAllDirtyAndEvict();
                        return false;
                    }

                    const bool expectColorWrite = (mode != 27u);
                    const bool expectAlphaWrite = (mode == 27u) ||
                        (!alphaLock && (mode == 0u || mode == 1u || mode == 2u));

                    for (uint32_t i = 0; i < kN; ++i) {
                        const uint32_t bPx = hasBase
                            ? ((baseColor[i] & 0x00FFFFFFu) | (uint32_t(baseAlpha[i]) << 24))
                            : 0u;
                        const uint32_t exp = ComputeStrokeToLayerPixelScalar(
                            strokeAlpha[i], bPx, p.constR, p.constG, p.constB,
                            p.blendMode, p.opacity, p.alphaWriteEnabled,
                            useMask, maskBytes[i]);
                        const uint8_t expA = expectAlphaWrite ? static_cast<uint8_t>(exp >> 24)
                                                              : (hasBase ? baseAlpha[i] : uint8_t(0));
                        const uint32_t expPad = hasBase ? (baseColor[i] & 0xFF000000u) : 0x5A000000u;
                        const uint32_t expC = expectColorWrite
                            ? ((exp & 0x00FFFFFFu) | expPad)
                            : (hasBase ? baseColor[i] : 0x5A000000u);
                        if (destAlpha[i] != expA || destColor[i] != expC) {
                            FlushAllDirtyAndEvict();
                            return false;
                        }
                    }
                }
            }

            FlushAllDirtyAndEvict();
            std::vector<uintptr_t> ignored;
            TakeDrainedBlocks(ignored);
            ResetStats();
            return true;
        } catch (...) {
            return false;
        }
    }

    // -------------------------------------------------------------------------
    // Phase 23 Stage-2: GPU Multi-Layer Liquify Bilinear Warp (0-LSB exact).
    // Inputs:
    //   - srcPixels: packed (B | G<<8 | R<<16 | A<<24) of size srcW * srcH
    //   - dispXY:    interleaved int32_t (dx, dy) Q24.8 of size dstW * dstH * 2
    // Output:
    //   - outPixels: packed (B | G<<8 | R<<16 | A<<24) of size dstW * dstH
    // -------------------------------------------------------------------------
    bool SubmitLiquifyWarpBilinear(
        const uint32_t* srcPixels, uint32_t srcW, uint32_t srcH,
        int32_t srcOriginX, int32_t srcOriginY,
        const int32_t* dispXY, uint32_t dstW, uint32_t dstH,
        int32_t dstOriginX, int32_t dstOriginY,
        uint8_t fillAlpha, uint32_t numCh,
        uint32_t* outPixels) noexcept {
        if (!device_ || !context_ || !srcPixels || !dispXY || !outPixels) return false;
        if (!srcW || !srcH || !dstW || !dstH) return false;
        const uint64_t srcPixels64 = uint64_t(srcW) * uint64_t(srcH);
        const uint64_t dstPixels64 = uint64_t(dstW) * uint64_t(dstH);
        // Guard against absurd allocations (> 32M pixels = 128 MB)
        if (srcPixels64 > (32ULL << 20) || dstPixels64 > (32ULL << 20)) return false;
        const uint32_t srcCount = static_cast<uint32_t>(srcPixels64);
        const uint32_t dstCount = static_cast<uint32_t>(dstPixels64);

        try {
            EnsureLiquifyResources(srcCount, dstCount);

            {
                D3D11_MAPPED_SUBRESOURCE m{};
                CheckHr(context_->Map(liquifyWarpCb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
                LiquifyWarpBilinearCB cb{};
                cb.dstW = dstW;
                cb.dstH = dstH;
                cb.srcW = srcW;
                cb.srcH = srcH;
                cb.srcOriginX = srcOriginX;
                cb.srcOriginY = srcOriginY;
                cb.dstOriginX = dstOriginX;
                cb.dstOriginY = dstOriginY;
                cb.fillAlpha = fillAlpha;
                cb.numCh = numCh;
                std::memcpy(m.pData, &cb, sizeof(cb));
                context_->Unmap(liquifyWarpCb_.Get(), 0);
            }
            {
                D3D11_MAPPED_SUBRESOURCE m{};
                CheckHr(context_->Map(liquifySrcBuf_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
                std::memcpy(m.pData, srcPixels, size_t(srcCount) * sizeof(uint32_t));
                context_->Unmap(liquifySrcBuf_.Get(), 0);
            }
            {
                D3D11_MAPPED_SUBRESOURCE m{};
                CheckHr(context_->Map(liquifyDispBuf_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
                std::memcpy(m.pData, dispXY, size_t(dstCount) * 2u * sizeof(int32_t));
                context_->Unmap(liquifyDispBuf_.Get(), 0);
            }

            UnbindUavs();
            ID3D11Buffer* cbs[1] = {liquifyWarpCb_.Get()};
            ID3D11ShaderResourceView* srvs[2] = {liquifySrcSrv_.Get(), liquifyDispSrv_.Get()};
            ID3D11UnorderedAccessView* uavs[1] = {liquifyOutUav_.Get()};
            context_->CSSetShader(liquifyWarpShader_.Get(), nullptr, 0);
            context_->CSSetConstantBuffers(0, 1, cbs);
            context_->CSSetShaderResources(0, 2, srvs);
            context_->CSSetUnorderedAccessViews(0, 1, uavs, nullptr);
            boundPipeline_ = BoundPipeline::None;
            boundUav_ = BoundUavMode::None;

            context_->Dispatch((dstW + 7u) / 8u, (dstH + 7u) / 8u, 1u);

            ID3D11UnorderedAccessView* nullUav[1] = {nullptr};
            ID3D11ShaderResourceView* nullSrvs[2] = {nullptr, nullptr};
            context_->CSSetUnorderedAccessViews(0, 1, nullUav, nullptr);
            context_->CSSetShaderResources(0, 2, nullSrvs);

            const UINT copyBytes = static_cast<UINT>(uint64_t(dstCount) * sizeof(uint32_t));
            D3D11_BOX srcBox{0, 0, 0, copyBytes, 1, 1};
            context_->CopySubresourceRegion(liquifyReadbackBuf_.Get(), 0, 0, 0, 0,
                                            liquifyOutBuf_.Get(), 0, &srcBox);
            context_->Flush();

            D3D11_MAPPED_SUBRESOURCE mapped{};
            CheckHr(context_->Map(liquifyReadbackBuf_.Get(), 0, D3D11_MAP_READ, 0, &mapped));
            std::memcpy(outPixels, mapped.pData, copyBytes);
            context_->Unmap(liquifyReadbackBuf_.Get(), 0);
            return true;
        } catch (...) {
            return false;
        }
    }

    // -------------------------------------------------------------------------
    // Batched Multi-Tile Flush (1 GPU sync for ALL dirty tiles!).
    // Used at display-pace ticks (8-16 ms), stroke end UP, and Save barrier.
    // Covers BOTH 8-bit tile pool AND lazy 16-bit WetMix tile pool.
    // -------------------------------------------------------------------------
    uint32_t FlushAllDirty() {
        uint32_t total = 0;
        pool_->CollectDirtySlots(dirtyScratch_);
        if (!dirtyScratch_.empty()) {
            FlushSlotList(dirtyScratch_);
            total += static_cast<uint32_t>(dirtyScratch_.size());
        }
        if (wetPool_ && wetPool_->DirtyCount() > 0) {
            wetPool_->CollectDirtySlots(dirtyScratch_);
            if (!dirtyScratch_.empty()) {
                FlushWetSlotList(dirtyScratch_);
                total += static_cast<uint32_t>(dirtyScratch_.size());
            }
        }
        total += FlushAllDirtyDestTiles(/*evict=*/false);
        return total;
    }

    // Rect-scoped batched flush: reads back ONLY dirty tiles intersecting [rx0,rx1) x [ry0,ry1)
    // so CPU StrokeToLayer composites (e.g. WetM2 0x0438=2) never flush unrelated dirty tiles
    // or stall the GPU when the rect is already clean!
    uint32_t FlushDirtyInRect(int32_t rx0, int32_t ry0, int32_t rx1, int32_t ry1) {
        if (rx1 <= rx0 || ry1 <= ry0) return FlushAllDirty();
        uint32_t total = 0;
        if (pool_->DirtyCount() > 0) {
            dirtyScratch_.clear();
            for (uint32_t i = 0; i < pool_->MaxSlots(); ++i) {
                const auto& s = pool_->Slot(i);
                if (!s.occupied || !s.dirty) continue;
                const int32_t tR = s.key.tileL + static_cast<int32_t>(s.key.width);
                const int32_t tB = s.key.tileT + static_cast<int32_t>(s.key.height);
                if (s.key.tileL < rx1 && tR > rx0 && s.key.tileT < ry1 && tB > ry0) {
                    dirtyScratch_.push_back(i);
                }
            }
            if (!dirtyScratch_.empty()) {
                FlushSlotList(dirtyScratch_);
                total += static_cast<uint32_t>(dirtyScratch_.size());
            }
        }
        if (wetPool_ && wetPool_->DirtyCount() > 0) {
            dirtyScratch_.clear();
            for (uint32_t i = 0; i < wetPool_->MaxSlots(); ++i) {
                const auto& s = wetPool_->Slot(i);
                if (!s.occupied || !s.dirty) continue;
                const int32_t tR = s.key.tileL + static_cast<int32_t>(s.key.width);
                const int32_t tB = s.key.tileT + static_cast<int32_t>(s.key.height);
                if (s.key.tileL < rx1 && tR > rx0 && s.key.tileT < ry1 && tB > ry0) {
                    dirtyScratch_.push_back(i);
                }
            }
            if (!dirtyScratch_.empty()) {
                FlushWetSlotList(dirtyScratch_);
                total += static_cast<uint32_t>(dirtyScratch_.size());
            }
        }
        total += FlushAllDirtyDestTiles(/*evict=*/false);
        return total;
    }

    // Flush all dirty tiles AND evict every slot (used at StrokeEnd / Disable so
    // between strokes occupiedCount == 0 and all 14 host barriers take the 1-ns fast path).
    uint32_t FlushAllDirtyAndEvict() {
        const uint32_t flushed = FlushAllDirty();
        for (uint32_t i = 0; i < pool_->MaxSlots(); ++i) {
            const auto& s = pool_->Slot(i);
            if (s.occupied) RecordDrainedSlot(s);
        }
        pool_->ResetAll();
        if (wetPool_) {
            for (uint32_t i = 0; i < wetPool_->MaxSlots(); ++i) {
                const auto& s = wetPool_->Slot(i);
                if (s.occupied) RecordDrainedWetSlot(s);
            }
            wetPool_->ResetAll();
        }
        if (underlayPool_) {
            underlayPool_->ResetAll();
        }
        colorMixResValid_ = false;
        for (uint32_t i = 0; i < kDestPoolMaxSlots; ++i) {
            if (destSlots_[i].occupied) EvictDestSlot(i);
        }
        return flushed;
    }

    bool IsBlockDirty(uintptr_t pagedBlock) const noexcept {
        if (pool_->DirtyCount() > 0) {
            const int32_t slot = pool_->FindByBlock(pagedBlock);
            if (slot >= 0 && pool_->Slot(uint32_t(slot)).dirty) return true;
        }
        if (wetPool_ && wetPool_->DirtyCount() > 0) {
            const int32_t slot = wetPool_->FindByBlock(pagedBlock);
            if (slot >= 0 && wetPool_->Slot(uint32_t(slot)).dirty) return true;
        }
        const int32_t dSlot = FindDestSlotByBlock(pagedBlock);
        if (dSlot >= 0 && destSlots_[static_cast<size_t>(dSlot)].dirty) return true;
        return false;
    }

    bool IsBlockResident(uintptr_t pagedBlock) const noexcept {
        if (pool_->FindByBlock(pagedBlock) >= 0) return true;
        if (wetPool_ && wetPool_->FindByBlock(pagedBlock) >= 0) return true;
        if (underlayPool_ && underlayPool_->ContainsBlock(pagedBlock)) return true;
        if (FindDestSlotByBlock(pagedBlock) >= 0) return true;
        return false;
    }

    // Retrieve all PagedBlock* pointers whose VRAM slot was cleaned or evicted
    // since the last call, so the HOST thread (never the GPU worker!) can unpin them.
    void TakeDrainedBlocks(std::vector<uintptr_t>& out) {
        out.swap(drainedBlocks_);
        drainedBlocks_.clear();
    }

    // -------------------------------------------------------------------------
    // 4-Barrier Entry Points (matching Phase 2.1 exact CSP 5.1.5 closure):
    // Fast-path: 1 atomic load (~1 ns) when no dirty VRAM tiles exist!
    // -------------------------------------------------------------------------
    bool BarrierBeforeRead(uintptr_t pagedBlock) {
        bool flushed = false;
        if (pool_->DirtyCount() > 0) {
            const int32_t slot = pool_->FindByBlock(pagedBlock);
            if (slot >= 0 && pool_->Slot(uint32_t(slot)).dirty) {
                FlushSingleSlot(uint32_t(slot));
                ++pool_->MutableStats().barrierReadFlushes;
                flushed = true;
            }
        }
        if (wetPool_ && wetPool_->DirtyCount() > 0) {
            const int32_t slot = wetPool_->FindByBlock(pagedBlock);
            if (slot >= 0 && wetPool_->Slot(uint32_t(slot)).dirty) {
                FlushWetSingleSlot(uint32_t(slot));
                ++wetPool_->MutableStats().barrierReadFlushes;
                flushed = true;
            }
        }
        const int32_t dSlot = FindDestSlotByBlock(pagedBlock);
        if (dSlot >= 0) {
            if (destSlots_[static_cast<size_t>(dSlot)].dirty) {
                FlushDestSlot(static_cast<uint32_t>(dSlot));
                flushed = true;
            }
            EvictDestSlot(static_cast<uint32_t>(dSlot));
        }
        return flushed;
    }

    // Batched B1 read barrier: if pagedBlock is dirty, flush ALL dirty tiles in
    // one Map(READ) GPU sync so the viewport compositor pays 1 sync instead of N!
    uint32_t BarrierBeforeReadBatched(uintptr_t pagedBlock) {
        const int32_t dSlot = FindDestSlotByBlock(pagedBlock);
        if (dSlot >= 0) {
            // DestLayer read (e.g. LayerToDisplay viewport): flush ALL dirty DestLayer tiles cleanly
            // WITHOUT flushing StrokeAlpha tiles (zero StrokeAlpha B1 readback!).
            const uint32_t n = FlushAllDirtyDestTiles(/*evict=*/true);
            return n;
        }
        if (!IsBlockDirty(pagedBlock)) return 0;
        const uint32_t n = FlushAllDirty();
        pool_->MutableStats().barrierReadFlushes += n;
        return n;
    }

    bool BarrierBeforeUndoCopy(uintptr_t pagedBlock) {
        bool flushed = false;
        if (pool_->DirtyCount() > 0) {
            const int32_t slot = pool_->FindByBlock(pagedBlock);
            if (slot >= 0 && pool_->Slot(uint32_t(slot)).dirty) {
                FlushSingleSlot(uint32_t(slot));
                ++pool_->MutableStats().barrierUndoFlushes;
                flushed = true;
            }
        }
        if (wetPool_ && wetPool_->DirtyCount() > 0) {
            const int32_t slot = wetPool_->FindByBlock(pagedBlock);
            if (slot >= 0 && wetPool_->Slot(uint32_t(slot)).dirty) {
                FlushWetSingleSlot(uint32_t(slot));
                ++wetPool_->MutableStats().barrierUndoFlushes;
                flushed = true;
            }
        }
        const int32_t dSlot = FindDestSlotByBlock(pagedBlock);
        if (dSlot >= 0) {
            if (destSlots_[static_cast<size_t>(dSlot)].dirty) {
                FlushDestSlot(static_cast<uint32_t>(dSlot));
                flushed = true;
            }
            EvictDestSlot(static_cast<uint32_t>(dSlot));
        }
        return flushed;
    }

    // Foreign writer (eraser/filter/liquify/fill): flush if dirty, then evict so
    // stale VRAM copy is never reused after host RAM is mutated externally!
    bool BarrierBeforeForeignWrite(uintptr_t pagedBlock) {
        bool hit = false;
        const int32_t slot = pool_->FindByBlock(pagedBlock);
        if (slot >= 0) {
            const uint32_t uSlot = uint32_t(slot);
            if (pool_->Slot(uSlot).dirty) FlushSingleSlot(uSlot);
            RecordDrainedSlot(pool_->Slot(uSlot));
            pool_->EvictSlot(uSlot);
            ++pool_->MutableStats().barrierWriteInvalidates;
            hit = true;
        }
        if (wetPool_) {
            const int32_t wSlot = wetPool_->FindByBlock(pagedBlock);
            if (wSlot >= 0) {
                const uint32_t uSlot = uint32_t(wSlot);
                if (wetPool_->Slot(uSlot).dirty) FlushWetSingleSlot(uSlot);
                RecordDrainedWetSlot(wetPool_->Slot(uSlot));
                wetPool_->EvictSlot(uSlot);
                ++wetPool_->MutableStats().barrierWriteInvalidates;
                hit = true;
            }
        }
        if (underlayPool_ && underlayPool_->InvalidateBlock(pagedBlock)) {
            hit = true;
        }
        const int32_t dSlot = FindDestSlotByBlock(pagedBlock);
        if (dSlot >= 0) {
            if (destSlots_[static_cast<size_t>(dSlot)].dirty) FlushDestSlot(static_cast<uint32_t>(dSlot));
            EvictDestSlot(static_cast<uint32_t>(dSlot));
            hit = true;
        }
        return hit;
    }

    // Tile compress / evict / clear / dtor.
    bool BarrierBeforeTileLifecycle(uintptr_t pagedBlock, bool preserveData) {
        bool hit = false;
        const int32_t slot = pool_->FindByBlock(pagedBlock);
        if (slot >= 0) {
            const uint32_t uSlot = uint32_t(slot);
            if (preserveData && pool_->Slot(uSlot).dirty) FlushSingleSlot(uSlot);
            RecordDrainedSlot(pool_->Slot(uSlot));
            pool_->EvictSlot(uSlot);
            hit = true;
        }
        if (wetPool_) {
            const int32_t wSlot = wetPool_->FindByBlock(pagedBlock);
            if (wSlot >= 0) {
                const uint32_t uSlot = uint32_t(wSlot);
                if (preserveData && wetPool_->Slot(uSlot).dirty) FlushWetSingleSlot(uSlot);
                RecordDrainedWetSlot(wetPool_->Slot(uSlot));
                wetPool_->EvictSlot(uSlot);
                hit = true;
            }
        }
        if (underlayPool_ && underlayPool_->InvalidateBlock(pagedBlock)) {
            hit = true;
        }
        const int32_t dSlot = FindDestSlotByBlock(pagedBlock);
        if (dSlot >= 0) {
            if (preserveData && destSlots_[static_cast<size_t>(dSlot)].dirty) FlushDestSlot(static_cast<uint32_t>(dSlot));
            EvictDestSlot(static_cast<uint32_t>(dSlot));
            hit = true;
        }
        return hit;
    }

    // Stroke cancel / Esc abort: discard dirty VRAM tiles without mutating RAM.
    void DiscardAllDirty() noexcept {
        for (uint32_t i = 0; i < pool_->MaxSlots(); ++i) {
            const auto& s = pool_->Slot(i);
            if (s.occupied && s.dirty) RecordDrainedSlot(s);
        }
        pool_->DiscardAllDirty();
        if (wetPool_) {
            for (uint32_t i = 0; i < wetPool_->MaxSlots(); ++i) {
                const auto& s = wetPool_->Slot(i);
                if (s.occupied && s.dirty) RecordDrainedWetSlot(s);
            }
            wetPool_->DiscardAllDirty();
        }
        for (uint32_t i = 0; i < kDestPoolMaxSlots; ++i) {
            if (destSlots_[i].occupied) EvictDestSlot(i);
        }
    }

    // -------------------------------------------------------------------------
    // Phase 10 (Batch 6B-2): Mode M1 Blur / Color-Stretch / Smudge (ctx+0x274 != 0)
    // Shares wetPool_ (16-bit RGBA+Alpha + optional 16-bit strokeMask) and uploads
    // the compact clipped blurImg sub-rect (uint2 = {B|(G<<16), R|(A<<16)}) once per dab!
    // -------------------------------------------------------------------------
    void SubmitWetM1Tiles(const std::vector<SingleTileWetM1>& tiles, const std::vector<uint64_t>& blurPixels,
                          bool useGpuCarry = false) {
        if (tiles.empty()) return;
        if (!useGpuCarry && blurPixels.empty()) return;
        EnsureWetM1Initialized();
        if (useGpuCarry) {
            if (!m1CarrySrv_) throw E_UNEXPECTED;
        } else {
            UploadBlurBuffer(blurPixels);
        }
        const uint64_t seq = ++submitSeq_;

        auto dispatchSingleWetM1Tile = [&](const SingleTileWetM1& t) {
            if (!t.desc.width || !t.desc.height || !t.key.width || !t.key.height) return;
            bool wasMiss = false;
            const int32_t slot = AcquireOrUploadWetTile(t.key, t.host, wasMiss,
                [&](uint32_t victimIdx) { FlushWetSingleSlot(victimIdx); });
            if (slot < 0) throw E_INVALIDARG;

            TileGridCell cell{};
            cell.slot = slot;
            cell.subL = t.desc.clipX;
            cell.subT = t.desc.clipY;
            cell.useCellOrigin = 1;
            cell.origin0X = t.desc.origin0X;
            cell.origin0Y = t.desc.origin0Y;
            cell.origin2X = t.desc.origin2X;
            cell.origin2Y = t.desc.origin2Y;
            cell.subR = t.desc.clipX + int32_t(t.desc.width);
            cell.subB = t.desc.clipY + int32_t(t.desc.height);
            cell.cellW = t.key.width;
            cell.cellH = t.key.height;
            tileGridScratch_.assign(1, cell);

            const int32_t locX0 = (std::max)(0, t.desc.clipX - t.key.tileL);
            const int32_t locY0 = (std::max)(0, t.desc.clipY - t.key.tileT);
            const int32_t locX1 = (std::min)(int32_t(t.key.width), t.desc.clipX + int32_t(t.desc.width) - t.key.tileL);
            const int32_t locY1 = (std::min)(int32_t(t.key.height), t.desc.clipY + int32_t(t.desc.height) - t.key.tileT);
            wetPool_->MarkDirty(static_cast<uint32_t>(slot), locX0, locY0, locX1, locY1, seq);

            DabWetM1Desc desc = t.desc;
            desc.gridOriginX = t.key.tileL;
            desc.gridOriginY = t.key.tileT;
            desc.tileW = t.key.width;
            desc.tileH = t.key.height;
            desc.gridCols = 1;
            desc.gridRows = 1;
            desc.slotStridePixels = static_cast<uint32_t>(wetPool_->SlotStridePixels());
            DispatchWetM1(desc, tileGridScratch_, useGpuCarry);
            ++stats_.dab2DPerTileDispatches;
        };

        if (tiles.size() <= wetPool_->MaxSlots()) {
            protectedSlotMask_.assign(wetPool_->MaxSlots(), uint8_t(0));
            uint32_t missCount = 0;
            for (const auto& t : tiles) {
                if (!t.desc.width || !t.desc.height || !t.key.width || !t.key.height) continue;
                const int32_t existing = wetPool_->Find(t.key);
                if (existing >= 0) protectedSlotMask_[static_cast<size_t>(existing)] = 1u;
                else ++missCount;
            }
            if (wetPool_->OccupiedCount() + missCount > wetPool_->MaxSlots()) {
                const uint32_t needFree = wetPool_->OccupiedCount() + missCount - wetPool_->MaxSlots();
                const uint32_t wantEvict = (std::max)(needFree, (std::min)(wetPool_->MaxSlots() / 4u, 32u));
                EvictWetLruBatch(wantEvict, protectedSlotMask_);
            }
        }

        bool dispatchedMerged = false;
        if (tiles.size() >= 2 && tiles.size() <= wetPool_->MaxSlots()) {
            uint32_t baseW = 0, baseH = 0;
            size_t refIdx = tiles.size();
            for (size_t i = 0; i < tiles.size(); ++i) {
                const auto& t = tiles[i];
                if (!t.desc.width || !t.desc.height || !t.key.width || !t.key.height) continue;
                if (refIdx == tiles.size()) refIdx = i;
                baseW = (std::max)(baseW, t.key.width);
                baseH = (std::max)(baseH, t.key.height);
            }
            if (refIdx < tiles.size() && baseW > 0 && baseH > 0) {
                const DabWetM1Desc& refD = tiles[refIdx].desc;
                auto commonParamsMatch = [&](const DabWetM1Desc& d) noexcept -> bool {
                    return d.tipW == refD.tipW && d.tipH == refD.tipH &&
                           d.clampX == refD.clampX && d.clampY == refD.clampY &&
                           d.stepX0 == refD.stepX0 && d.stepY0 == refD.stepY0 &&
                           d.stepX2 == refD.stepX2 && d.stepY2 == refD.stepY2 &&
                           d.rowStepX0 == refD.rowStepX0 && d.rowStepY0 == refD.rowStepY0 &&
                           d.rowStepX2 == refD.rowStepX2 && d.rowStepY2 == refD.rowStepY2 &&
                           d.rowStepFracX0 == refD.rowStepFracX0 && d.rowStepFracY0 == refD.rowStepFracY0 &&
                           d.rowStepFracX2 == refD.rowStepFracX2 && d.rowStepFracY2 == refD.rowStepFracY2 &&
                           d.inkDensity == refD.inkDensity && d.paintAlpha == refD.paintAlpha &&
                           d.textured == refD.textured && d.paperStrength == refD.paperStrength &&
                           d.brushR == refD.brushR && d.brushG == refD.brushG && d.brushB == refD.brushB &&
                           d.paperInvert == refD.paperInvert &&
                           d.paperFlags == refD.paperFlags && d.paperParam50 == refD.paperParam50 &&
                           d.paperEmphMid == refD.paperEmphMid && d.paperBcLo == refD.paperBcLo &&
                           d.paperBcHi == refD.paperBcHi && d.paperBcOutLo == refD.paperBcOutLo &&
                           d.paperBcOutHi == refD.paperBcOutHi && d.paperBcSlope == refD.paperBcSlope &&
                           d.paperW == refD.paperW && d.paperH == refD.paperH &&
                           d.paperOffX == refD.paperOffX && d.paperOffY == refD.paperOffY &&
                           d.affineDuLo == refD.affineDuLo && d.affineDuHi == refD.affineDuHi &&
                           d.affineDvLo == refD.affineDvLo && d.affineDvHi == refD.affineDvHi &&
                           d.nonHq == refD.nonHq && d.maskEnabled == refD.maskEnabled &&
                           d.maskStrideWords == refD.maskStrideWords && d.perceptualMode == refD.perceptualMode &&
                           d.maskBaseX == refD.maskBaseX && d.maskBaseY == refD.maskBaseY &&
                           d.maskWidthPx == refD.maskWidthPx && d.maskHeightPx == refD.maskHeightPx &&
                           d.perceptualBrightness == refD.perceptualBrightness &&
                           d.hasStrokeMask == refD.hasStrokeMask && d.strokeMaskAccum == refD.strokeMaskAccum &&
                           d.paintAmt == refD.paintAmt && d.alphaAmt == refD.alphaAmt &&
                           d.blurOriginX == refD.blurOriginX && d.blurOriginY == refD.blurOriginY &&
                           d.blurDim == refD.blurDim && d.blurSubX == refD.blurSubX &&
                           d.blurSubY == refD.blurSubY && d.blurSubW == refD.blurSubW && d.blurSubH == refD.blurSubH &&
                           d.colorMixPaintMode == refD.colorMixPaintMode && d.colorMixFgColorBgr == refD.colorMixFgColorBgr &&
                           d.colorMixExtraFlags == refD.colorMixExtraFlags;
                };

                mergedIdxScratch_.clear();
                fallbackIdxScratch_.clear();
                int32_t minTileL = INT32_MAX, minTileT = INT32_MAX;
                int32_t maxTileL = INT32_MIN, maxTileT = INT32_MIN;
                int32_t unionCL = INT32_MAX, unionCT = INT32_MAX;
                int32_t unionCR = INT32_MIN, unionCB = INT32_MIN;
                for (size_t i = 0; i < tiles.size(); ++i) {
                    const auto& t = tiles[i];
                    if (!t.desc.width || !t.desc.height || !t.key.width || !t.key.height) continue;
                    if (t.key.width <= baseW && t.key.height <= baseH &&
                        t.desc.clipX >= t.key.tileL && t.desc.clipY >= t.key.tileT &&
                        t.desc.clipX + int32_t(t.desc.width) <= t.key.tileL + int32_t(t.key.width) &&
                        t.desc.clipY + int32_t(t.desc.height) <= t.key.tileT + int32_t(t.key.height) &&
                        commonParamsMatch(t.desc)) {
                        mergedIdxScratch_.push_back(i);
                        minTileL = (std::min)(minTileL, t.key.tileL);
                        minTileT = (std::min)(minTileT, t.key.tileT);
                        maxTileL = (std::max)(maxTileL, t.key.tileL);
                        maxTileT = (std::max)(maxTileT, t.key.tileT);
                        unionCL = (std::min)(unionCL, t.desc.clipX);
                        unionCT = (std::min)(unionCT, t.desc.clipY);
                        unionCR = (std::max)(unionCR, t.desc.clipX + int32_t(t.desc.width));
                        unionCB = (std::max)(unionCB, t.desc.clipY + int32_t(t.desc.height));
                    } else {
                        fallbackIdxScratch_.push_back(i);
                    }
                }

                bool canMerge = mergedIdxScratch_.size() >= 2 &&
                                unionCR > unionCL && unionCB > unionCT &&
                                unionCL >= minTileL && unionCT >= minTileT;
                uint32_t gridCols = 0, gridRows = 0;
                if (canMerge) {
                    const int64_t spanX = int64_t(maxTileL) - int64_t(minTileL);
                    const int64_t spanY = int64_t(maxTileT) - int64_t(minTileT);
                    if (spanX < 0 || spanY < 0 || (spanX % int64_t(baseW)) != 0 || (spanY % int64_t(baseH)) != 0) {
                        canMerge = false;
                    } else {
                        const uint64_t cols64 = static_cast<uint64_t>(spanX / int64_t(baseW)) + 1ULL;
                        const uint64_t rows64 = static_cast<uint64_t>(spanY / int64_t(baseH)) + 1ULL;
                        if (cols64 == 0 || rows64 == 0 || cols64 * rows64 > kTileMapRingCapacity) {
                            canMerge = false;
                        } else {
                            gridCols = static_cast<uint32_t>(cols64);
                            gridRows = static_cast<uint32_t>(rows64);
                        }
                    }
                }
                if (canMerge) {
                    tileGridScratch_.assign(size_t(gridCols) * size_t(gridRows), TileGridCell{});
                    uint32_t mergedMisses = 0;
                    for (size_t idx : mergedIdxScratch_) {
                        const auto& t = tiles[idx];
                        const int64_t ox = int64_t(t.key.tileL) - int64_t(minTileL);
                        const int64_t oy = int64_t(t.key.tileT) - int64_t(minTileT);
                        if (ox < 0 || oy < 0 || (ox % int64_t(baseW)) != 0 || (oy % int64_t(baseH)) != 0) {
                            canMerge = false;
                            break;
                        }
                        const size_t cellIdx = static_cast<size_t>(oy / int64_t(baseH)) * size_t(gridCols) +
                                               static_cast<size_t>(ox / int64_t(baseW));
                        if (tileGridScratch_[cellIdx].useCellOrigin != 0) {
                            canMerge = false;
                            break;
                        }
                        tileGridScratch_[cellIdx].useCellOrigin = 1;
                        if (wetPool_->Find(t.key) < 0) ++mergedMisses;
                    }
                    if (canMerge && (wetPool_->OccupiedCount() + mergedMisses > wetPool_->MaxSlots())) {
                        canMerge = false;
                    }
                }
                if (canMerge) {
                    tileGridScratch_.assign(size_t(gridCols) * size_t(gridRows), TileGridCell{});
                    for (size_t idx : mergedIdxScratch_) {
                        const auto& t = tiles[idx];
                        bool wasMiss = false;
                        const int32_t slot = AcquireOrUploadWetTile(t.key, t.host, wasMiss,
                            [&](uint32_t victimIdx) { FlushWetSingleSlot(victimIdx); });
                        if (slot < 0) throw E_INVALIDARG;

                        const uint32_t gx = static_cast<uint32_t>((int64_t(t.key.tileL) - int64_t(minTileL)) / int64_t(baseW));
                        const uint32_t gy = static_cast<uint32_t>((int64_t(t.key.tileT) - int64_t(minTileT)) / int64_t(baseH));
                        TileGridCell cell{};
                        cell.slot = slot;
                        cell.subL = t.desc.clipX;
                        cell.subT = t.desc.clipY;
                        cell.useCellOrigin = 1;
                        cell.origin0X = t.desc.origin0X;
                        cell.origin0Y = t.desc.origin0Y;
                        cell.origin2X = t.desc.origin2X;
                        cell.origin2Y = t.desc.origin2Y;
                        cell.subR = t.desc.clipX + int32_t(t.desc.width);
                        cell.subB = t.desc.clipY + int32_t(t.desc.height);
                        cell.cellW = t.key.width;
                        cell.cellH = t.key.height;
                        tileGridScratch_[size_t(gy) * size_t(gridCols) + size_t(gx)] = cell;

                        const int32_t locX0 = (std::max)(0, t.desc.clipX - t.key.tileL);
                        const int32_t locY0 = (std::max)(0, t.desc.clipY - t.key.tileT);
                        const int32_t locX1 = (std::min)(int32_t(t.key.width), t.desc.clipX + int32_t(t.desc.width) - t.key.tileL);
                        const int32_t locY1 = (std::min)(int32_t(t.key.height), t.desc.clipY + int32_t(t.desc.height) - t.key.tileT);
                        wetPool_->MarkDirty(static_cast<uint32_t>(slot), locX0, locY0, locX1, locY1, seq);
                    }

                    DabWetM1Desc desc = refD;
                    desc.clipX = unionCL;
                    desc.clipY = unionCT;
                    desc.width = static_cast<uint32_t>(unionCR - unionCL);
                    desc.height = static_cast<uint32_t>(unionCB - unionCT);
                    desc.gridOriginX = minTileL;
                    desc.gridOriginY = minTileT;
                    desc.tileW = baseW;
                    desc.tileH = baseH;
                    desc.gridCols = gridCols;
                    desc.gridRows = gridRows;
                    desc.slotStridePixels = static_cast<uint32_t>(wetPool_->SlotStridePixels());
                    DispatchWetM1(desc, tileGridScratch_, useGpuCarry);
                    ++stats_.dab2DMergedDispatches;

                    for (size_t idx : fallbackIdxScratch_) {
                        dispatchSingleWetM1Tile(tiles[idx]);
                    }
                    dispatchedMerged = true;
                }
            }
        }

        if (!dispatchedMerged) {
            for (const auto& t : tiles) {
                dispatchSingleWetM1Tile(t);
            }
        }
    }

    // -------------------------------------------------------------------------
    // Phase 15A: Mode M1 Full-VRAM BlurGen Carry (Smudge/Blend/Color-Stretch).
    // Reads directly from wetPoolSrv_ -> updates persistent m1CarryBuf_ on GPU.
    // 0 B1 readbacks, 0 CPU flat copies, 0 CPU->GPU blurBuf re-uploads, 0-LSB!
    // -------------------------------------------------------------------------
    void UploadM1CarryFromHost(const uint8_t* imgData, int32_t imgPitch, int32_t blurDim) {
        if (!imgData || blurDim <= 0 || blurDim > 2048 || imgPitch < blurDim * 8) throw E_INVALIDARG;
        EnsureBlurGenCarryInitialized();
        EnsureM1CarryCapacity(static_cast<uint32_t>(blurDim));
        const size_t totalPx = size_t(blurDim) * size_t(blurDim);
        m1CarryHostScratch_.resize(totalPx);
        const size_t rowBytes = size_t(blurDim) * sizeof(uint64_t);
        for (int32_t y = 0; y < blurDim; ++y) {
            std::memcpy(m1CarryHostScratch_.data() + size_t(y) * size_t(blurDim),
                        imgData + size_t(y) * size_t(imgPitch), rowBytes);
        }
        D3D11_BOX box{0, 0, 0, static_cast<UINT>(totalPx * sizeof(uint64_t)), 1, 1};
        context_->UpdateSubresource(m1CarryBuf_.Get(), 0, &box, m1CarryHostScratch_.data(), 0, 0);
        ++stats_.blurGenCarryHostSyncs;
    }

    bool ReadbackM1CarryToHost(uint8_t* imgData, int32_t imgPitch, int32_t blurDim) noexcept {
        if (!imgData || blurDim <= 0 || blurDim > 2048 || imgPitch < blurDim * 8 || !m1CarryBuf_) return false;
        try {
            const uint32_t totalPx = static_cast<uint32_t>(blurDim) * static_cast<uint32_t>(blurDim);
            if (totalPx > m1CarryCapPixels_) return false;
            EnsureM1CarryReadbackCapacity(totalPx);
            UnbindUavs();
            D3D11_BOX srcBox{0, 0, 0, static_cast<UINT>(totalPx * sizeof(uint64_t)), 1, 1};
            context_->CopySubresourceRegion(m1CarryReadbackBuf_.Get(), 0, 0, 0, 0, m1CarryBuf_.Get(), 0, &srcBox);
            D3D11_MAPPED_SUBRESOURCE m{};
            CheckHr(context_->Map(m1CarryReadbackBuf_.Get(), 0, D3D11_MAP_READ, 0, &m));
            const auto* src = static_cast<const uint8_t*>(m.pData);
            const size_t rowBytes = size_t(blurDim) * sizeof(uint64_t);
            for (int32_t y = 0; y < blurDim; ++y) {
                std::memcpy(imgData + size_t(y) * size_t(imgPitch), src + size_t(y) * rowBytes, rowBytes);
            }
            context_->Unmap(m1CarryReadbackBuf_.Get(), 0);
            ++stats_.blurGenCarryHostSyncs;
            return true;
        } catch (...) {
            return false;
        }
    }

    bool SubmitBlurGenCarry(BlurGenCarryCB cb, const std::vector<BlurGenCarryTileInput>& tiles) {
        if (cb.blurDim <= 0 || cb.blurDim > 2048 || cb.localX1 <= cb.localX0 || cb.localY1 <= cb.localY0) return false;
        EnsureBlurGenCarryInitialized();
        EnsureM1CarryCapacity(static_cast<uint32_t>(cb.blurDim));

        uint32_t baseW = 0, baseH = 0;
        int32_t minTileL = INT32_MAX, minTileT = INT32_MAX;
        int32_t maxTileL = INT32_MIN, maxTileT = INT32_MIN;
        for (const auto& t : tiles) {
            if (!t.key.width || !t.key.height) continue;
            baseW = (std::max)(baseW, t.key.width);
            baseH = (std::max)(baseH, t.key.height);
            minTileL = (std::min)(minTileL, t.key.tileL);
            minTileT = (std::min)(minTileT, t.key.tileT);
            maxTileL = (std::max)(maxTileL, t.key.tileL);
            maxTileT = (std::max)(maxTileT, t.key.tileT);
        }

        if (tiles.size() <= wetPool_->MaxSlots() && !tiles.empty()) {
            protectedSlotMask_.assign(wetPool_->MaxSlots(), uint8_t(0));
            uint32_t missCount = 0;
            for (const auto& t : tiles) {
                if (!t.key.width || !t.key.height) continue;
                const int32_t existing = wetPool_->Find(t.key);
                if (existing >= 0) protectedSlotMask_[static_cast<size_t>(existing)] = 1u;
                else ++missCount;
            }
            if (wetPool_->OccupiedCount() + missCount > wetPool_->MaxSlots()) {
                const uint32_t needFree = wetPool_->OccupiedCount() + missCount - wetPool_->MaxSlots();
                const uint32_t wantEvict = (std::max)(needFree, (std::min)(wetPool_->MaxSlots() / 4u, 32u));
                EvictWetLruBatch(wantEvict, protectedSlotMask_);
            }
        }

        if (baseW > 0 && baseH > 0 && minTileL <= maxTileL && minTileT <= maxTileT) {
            const uint32_t gridCols = static_cast<uint32_t>((maxTileL - minTileL) / int32_t(baseW)) + 1u;
            const uint32_t gridRows = static_cast<uint32_t>((maxTileT - minTileT) / int32_t(baseH)) + 1u;
            const size_t cellCount = size_t(gridCols) * size_t(gridRows);
            if (cellCount == 0 || cellCount > kTileMapRingCapacity) return false;
            tileGridScratch_.assign(cellCount, TileGridCell{});
            for (const auto& t : tiles) {
                if (!t.key.width || !t.key.height) continue;
                if (((t.key.tileL - minTileL) % int32_t(baseW)) != 0 ||
                    ((t.key.tileT - minTileT) % int32_t(baseH)) != 0) {
                    return false;
                }
                bool wasMiss = false;
                const int32_t slot = AcquireOrUploadWetTile(t.key, t.host, wasMiss,
                    [&](uint32_t victimIdx) { FlushWetSingleSlot(victimIdx); });
                if (slot < 0) return false;
                const uint32_t gx = static_cast<uint32_t>((t.key.tileL - minTileL) / int32_t(baseW));
                const uint32_t gy = static_cast<uint32_t>((t.key.tileT - minTileT) / int32_t(baseH));
                TileGridCell cell{};
                cell.slot = slot;
                cell.cellW = t.key.width;
                cell.cellH = t.key.height;
                tileGridScratch_[size_t(gy) * size_t(gridCols) + size_t(gx)] = cell;
            }
            cb.gridOriginX = minTileL;
            cb.gridOriginY = minTileT;
            cb.tileW = baseW;
            cb.tileH = baseH;
            cb.gridCols = gridCols;
            cb.gridRows = gridRows;
        } else {
            tileGridScratch_.assign(1, TileGridCell{});
            cb.gridOriginX = 0;
            cb.gridOriginY = 0;
            cb.tileW = 256;
            cb.tileH = 256;
            cb.gridCols = 0;
            cb.gridRows = 0;
        }

        const uint32_t mapCount = static_cast<uint32_t>(tileGridScratch_.size());
        bool discard = false;
        if (tileMapRingCursor_ + mapCount > kTileMapRingCapacity) {
            tileMapRingCursor_ = 0;
            discard = true;
            ++stats_.ringDiscards;
        }
        const uint32_t mapOffset = tileMapRingCursor_;
        {
            D3D11_MAPPED_SUBRESOURCE m{};
            CheckHr(context_->Map(tileMapRingBuf_.Get(), 0,
                                  discard ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE, 0, &m));
            std::memcpy(static_cast<TileGridCell*>(m.pData) + mapOffset,
                        tileGridScratch_.data(), size_t(mapCount) * sizeof(TileGridCell));
            context_->Unmap(tileMapRingBuf_.Get(), 0);
        }
        tileMapRingCursor_ += mapCount;
        cb.tileMapOffset = mapOffset;
        cb.slotStridePixels = static_cast<uint32_t>(wetPool_->SlotStridePixels());
        cb.wSrc = 32768u - cb.stretch;

        {
            D3D11_MAPPED_SUBRESOURCE m{};
            CheckHr(context_->Map(blurGenCarryCb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
            std::memcpy(m.pData, &cb, sizeof(cb));
            context_->Unmap(blurGenCarryCb_.Get(), 0);
        }

        // Prevent D3D11 SRV/UAV hazard between wetPoolBuf_ and m1CarryBuf_.
        UnbindUavs();
        ID3D11ShaderResourceView* nullSrvs[6] = {};
        context_->CSSetShaderResources(0, 6, nullSrvs);

        ID3D11Buffer* cbs[] = {blurGenCarryCb_.Get()};
        ID3D11ShaderResourceView* srvs[] = {wetPoolSrv_.Get(), tileMapRingSrv_.Get(), perceptualLutSrv_.Get()};
        ID3D11UnorderedAccessView* uavs[] = {m1CarryUav_.Get()};
        context_->CSSetShader(blurGenCarryShader_.Get(), nullptr, 0);
        context_->CSSetConstantBuffers(0, 1, cbs);
        context_->CSSetShaderResources(0, 3, srvs);
        context_->CSSetUnorderedAccessViews(0, 1, uavs, nullptr);
        const uint32_t w = static_cast<uint32_t>(cb.localX1 - cb.localX0);
        const uint32_t h = static_cast<uint32_t>(cb.localY1 - cb.localY0);
        context_->Dispatch((w + 7u) / 8u, (h + 7u) / 8u, 1u);

        // Immediately unbind m1CarryUav_ & wetPoolSrv_ so VramAccWetM1 can bind them reversed!
        ID3D11UnorderedAccessView* nullUavs[1] = {nullptr};
        context_->CSSetUnorderedAccessViews(0, 1, nullUavs, nullptr);
        context_->CSSetShaderResources(0, 3, nullSrvs);
        boundPipeline_ = BoundPipeline::None;
        boundUav_ = BoundUavMode::None;
        boundBlurSrv_ = nullptr;
        ++stats_.blurGenCarryDispatches;
        return true;
    }

    // Phase 20B / Gen-4 Hotfix: Mode M1 Separable O(1) Sliding-Window GPU Spatial Blur
    // Supports blurMode==0 (1-pass box blur, R=1..512) and blurMode==1 (3-pass Gaussian box blur, R=6..512), 0-LSB!
    bool SubmitBlurGenSpatial(BlurGenSpatialCB cb, const std::vector<BlurGenCarryTileInput>& tiles) {
        if (cb.blurDim <= 0 || cb.blurDim > 2048 || cb.blurRadius == 0u || cb.blurRadius > 512u ||
            cb.localX1 <= cb.localX0 || cb.localY1 <= cb.localY0) {
            return false;
        }
        if (cb.blurMode != 0u && !(cb.blurMode == 1u && cb.blurRadius >= 6u)) {
            return false;
        }
        EnsureBlurGenCarryInitialized();
        EnsureBlurGenSpatialInitialized();
        EnsureM1CarryCapacity(static_cast<uint32_t>(cb.blurDim));
        EnsureM1BlurTmpCapacity(static_cast<uint32_t>(cb.blurDim));

        uint32_t baseW = 0, baseH = 0;
        int32_t minTileL = INT32_MAX, minTileT = INT32_MAX;
        int32_t maxTileL = INT32_MIN, maxTileT = INT32_MIN;
        for (const auto& t : tiles) {
            if (!t.key.width || !t.key.height) continue;
            baseW = (std::max)(baseW, t.key.width);
            baseH = (std::max)(baseH, t.key.height);
            minTileL = (std::min)(minTileL, t.key.tileL);
            minTileT = (std::min)(minTileT, t.key.tileT);
            maxTileL = (std::max)(maxTileL, t.key.tileL);
            maxTileT = (std::max)(maxTileT, t.key.tileT);
        }

        if (tiles.size() <= wetPool_->MaxSlots() && !tiles.empty()) {
            protectedSlotMask_.assign(wetPool_->MaxSlots(), uint8_t(0));
            uint32_t missCount = 0;
            for (const auto& t : tiles) {
                if (!t.key.width || !t.key.height) continue;
                const int32_t existing = wetPool_->Find(t.key);
                if (existing >= 0) protectedSlotMask_[static_cast<size_t>(existing)] = 1u;
                else ++missCount;
            }
            if (wetPool_->OccupiedCount() + missCount > wetPool_->MaxSlots()) {
                const uint32_t needFree = wetPool_->OccupiedCount() + missCount - wetPool_->MaxSlots();
                const uint32_t wantEvict = (std::max)(needFree, (std::min)(wetPool_->MaxSlots() / 4u, 32u));
                EvictWetLruBatch(wantEvict, protectedSlotMask_);
            }
        }

        if (baseW > 0 && baseH > 0 && minTileL <= maxTileL && minTileT <= maxTileT) {
            const uint32_t gridCols = static_cast<uint32_t>((maxTileL - minTileL) / int32_t(baseW)) + 1u;
            const uint32_t gridRows = static_cast<uint32_t>((maxTileT - minTileT) / int32_t(baseH)) + 1u;
            const size_t cellCount = size_t(gridCols) * size_t(gridRows);
            if (cellCount == 0 || cellCount > kTileMapRingCapacity) return false;
            tileGridScratch_.assign(cellCount, TileGridCell{});
            for (const auto& t : tiles) {
                if (!t.key.width || !t.key.height) continue;
                if (((t.key.tileL - minTileL) % int32_t(baseW)) != 0 ||
                    ((t.key.tileT - minTileT) % int32_t(baseH)) != 0) {
                    return false;
                }
                bool wasMiss = false;
                const int32_t slot = AcquireOrUploadWetTile(t.key, t.host, wasMiss,
                    [&](uint32_t victimIdx) { FlushWetSingleSlot(victimIdx); });
                if (slot < 0) return false;
                const uint32_t gx = static_cast<uint32_t>((t.key.tileL - minTileL) / int32_t(baseW));
                const uint32_t gy = static_cast<uint32_t>((t.key.tileT - minTileT) / int32_t(baseH));
                TileGridCell cell{};
                cell.slot = slot;
                cell.cellW = t.key.width;
                cell.cellH = t.key.height;
                tileGridScratch_[size_t(gy) * size_t(gridCols) + size_t(gx)] = cell;
            }
            cb.gridOriginX = minTileL;
            cb.gridOriginY = minTileT;
            cb.tileW = baseW;
            cb.tileH = baseH;
            cb.gridCols = gridCols;
            cb.gridRows = gridRows;
        } else {
            tileGridScratch_.assign(1, TileGridCell{});
            cb.gridOriginX = 0; cb.gridOriginY = 0;
            cb.tileW = 256; cb.tileH = 256;
            cb.gridCols = 0; cb.gridRows = 0;
        }

        const uint32_t mapCount = static_cast<uint32_t>(tileGridScratch_.size());
        bool discard = false;
        if (tileMapRingCursor_ + mapCount > kTileMapRingCapacity) {
            tileMapRingCursor_ = 0;
            discard = true;
            ++stats_.ringDiscards;
        }
        const uint32_t mapOffset = tileMapRingCursor_;
        {
            D3D11_MAPPED_SUBRESOURCE m{};
            CheckHr(context_->Map(tileMapRingBuf_.Get(), 0,
                                  discard ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE, 0, &m));
            std::memcpy(static_cast<TileGridCell*>(m.pData) + mapOffset,
                        tileGridScratch_.data(), size_t(mapCount) * sizeof(TileGridCell));
            context_->Unmap(tileMapRingBuf_.Get(), 0);
        }
        tileMapRingCursor_ += mapCount;
        cb.tileMapOffset = mapOffset;
        cb.slotStridePixels = static_cast<uint32_t>(wetPool_->SlotStridePixels());
        cb.wSrc = 32768u - cb.stretch;

        const uint32_t w = static_cast<uint32_t>(cb.localX1 - cb.localX0);
        const uint32_t h = static_cast<uint32_t>(cb.localY1 - cb.localY0);
        const uint32_t hTier = (w <= 512u) ? 0u : ((w <= 1024u) ? 1u : 2u);
        EnsureBlurGenSpatialVariant(hTier);
        ID3D11ComputeShader* shaderH = (hTier == 0u) ? blurGenSpatialH512Shader_.Get()
                                     : ((hTier == 1u) ? blurGenSpatialH1024Shader_.Get() : blurGenSpatialHShader_.Get());
        const uint32_t packedStride = (w + 15u) & ~15u;
        const uint32_t cSize = (w + 127u) >> 7; // TG_N == 128 across all 3 tiers (cSize = 1..16)
        uint32_t cSizeMagic = 0u, cSizeShift = 0u;
        if ((cSize & (cSize - 1u)) == 0u) {
            while ((1u << cSizeShift) < cSize) ++cSizeShift;
        } else {
            ComputeBlurExactDivMagic(cSize, cSizeMagic, cSizeShift);
        }
        ID3D11ShaderResourceView* nullSrvs[6] = {};
        ID3D11UnorderedAccessView* nullUavs[2] = {};

        uint32_t radii[3]{cb.blurRadius, 0u, 0u};
        uint32_t numPasses = 1u;
        if (cb.blurMode == 1u) {
            ComputeBoxBlurRadii3(static_cast<int32_t>(cb.blurRadius), radii);
            numPasses = 3u;
        }

        UnbindUavs();
        context_->CSSetShaderResources(0, 6, nullSrvs);
        ID3D11Buffer* cbs[] = {blurGenSpatialCb_.Get()};

        constexpr uint32_t kVStripH = 32u;
        const UINT gxV = (w + 31u) / 32u;
        const UINT gyV = (h + kVStripH - 1u) / kVStripH;
        const UINT gyChunk = (h + 15u) / 16u;

        for (uint32_t pass = 0u; pass < numPasses; ++pass) {
            const uint32_t rPass = radii[pass];
            const bool useChunks = (rPass >= 28u);
            BlurGenSpatialCB passCb = cb;
            passCb.blurRadius = rPass;
            passCb.passFlags = ((pass > 0u) ? 1u : 0u) |
                               ((pass == 0u) ? 2u : 0u) |
                               ((pass + 1u == numPasses) ? 4u : 0u) |
                               (useChunks ? 8u : 0u) |
                               (kVStripH << 16);
            passCb.packedStride = packedStride;
            ComputeBlurExactDivMagic(rPass * 2u + 1u, passCb.winMagic, passCb.winShift);
            passCb.cSize = cSize;
            passCb.cSizeMagic = cSizeMagic;
            passCb.cSizeShift = cSizeShift;
            {
                D3D11_MAPPED_SUBRESOURCE m{};
                CheckHr(context_->Map(blurGenSpatialCb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
                std::memcpy(m.pData, &passCb, sizeof(passCb));
                context_->Unmap(blurGenSpatialCb_.Get(), 0);
            }

            // Pass H: wetPoolSrv_ (pass 0) or m1BlurPingSrv_ (pass 1..2) -> m1BlurTmpRgba_ (packedStride)
            ID3D11ShaderResourceView* hSrvs[] = {
                wetPoolSrv_.Get(), tileMapRingSrv_.Get(), perceptualLut16Srv_.Get(), m1BlurPingSrv_.Get()
            };
            ID3D11UnorderedAccessView* hUavs[] = {m1BlurTmpRgbaUav_.Get()};
            context_->CSSetShader(shaderH, nullptr, 0);
            context_->CSSetConstantBuffers(0, 1, cbs);
            context_->CSSetShaderResources(0, 4, hSrvs);
            context_->CSSetUnorderedAccessViews(0, 1, hUavs, nullptr);
            context_->Dispatch(h, 1u, 1u);

            context_->CSSetUnorderedAccessViews(0, 1, nullUavs, nullptr);
            context_->CSSetShaderResources(0, 4, nullSrvs);

            // Optional V ChunkSum16 pass for large pass radii (rPass >= 28) -> flat O(1) cost up to R=512!
            if (useChunks) {
                ID3D11ShaderResourceView* cSrvs[] = {m1BlurTmpRgbaSrv_.Get()};
                ID3D11UnorderedAccessView* cUavs[] = {m1BlurChunkUav_.Get()};
                context_->CSSetShader(blurGenSpatialVChunkSumShader_.Get(), nullptr, 0);
                context_->CSSetConstantBuffers(0, 1, cbs);
                context_->CSSetShaderResources(0, 1, cSrvs);
                context_->CSSetUnorderedAccessViews(0, 1, cUavs, nullptr);
                context_->Dispatch(gxV, gyChunk, 1u);
                context_->CSSetUnorderedAccessViews(0, 1, nullUavs, nullptr);
                context_->CSSetShaderResources(0, 1, nullSrvs);
            }

            // Pass V: 100% coalesced 32-col vertical strips -> m1BlurPingUav_ (intermediate) or m1CarryUav_ (final)
            ID3D11ShaderResourceView* vSrvs[] = {
                m1BlurTmpRgbaSrv_.Get(), perceptualLut16Srv_.Get(), m1BlurChunkSrv_.Get()
            };
            ID3D11UnorderedAccessView* vUavs[] = {
                (pass + 1u == numPasses) ? m1CarryUav_.Get() : m1BlurPingUav_.Get()
            };
            context_->CSSetShader(blurGenSpatialVShader_.Get(), nullptr, 0);
            context_->CSSetConstantBuffers(0, 1, cbs);
            context_->CSSetShaderResources(0, 3, vSrvs);
            context_->CSSetUnorderedAccessViews(0, 1, vUavs, nullptr);
            context_->Dispatch(gxV, gyV, 1u);

            context_->CSSetUnorderedAccessViews(0, 1, nullUavs, nullptr);
            context_->CSSetShaderResources(0, 3, nullSrvs);
        }

        boundPipeline_ = BoundPipeline::None;
        boundUav_ = BoundUavMode::None;
        boundBlurSrv_ = nullptr;
        ++stats_.blurGenSpatialDispatches;
        return true;
    }

    // Startup 0-LSB self-test for Phase 15A GPU BlurGenCarry across Linear & Perceptual modes.
    bool WarmupBlurGenSelfTest() noexcept {
        try {
            EnsureBlurGenCarryInitialized();
            constexpr int32_t kDim = 16;
            std::vector<uint16_t> wetA(size_t(kDim) * kDim, 0);
            std::vector<uint16_t> wetC(size_t(kDim) * kDim * 4u, 0);
            std::vector<uint64_t> prevHost(size_t(kDim) * kDim, 0);
            std::vector<uint64_t> gpuOut(size_t(kDim) * kDim, 0);
            auto pack64 = [](uint16_t b, uint16_t g, uint16_t r, uint16_t a) noexcept -> uint64_t {
                return uint64_t(b) | (uint64_t(g) << 16) | (uint64_t(r) << 32) | (uint64_t(a) << 48);
            };
            for (int32_t y = 0; y < kDim; ++y) {
                for (int32_t x = 0; x < kDim; ++x) {
                    const size_t i = size_t(y) * kDim + size_t(x);
                    const uint16_t sA = (x == 0) ? 0u : static_cast<uint16_t>(((x * 4093 + y * 2017) & 0xFFFFu));
                    const uint16_t sR = static_cast<uint16_t>((x * 3811 + y * 1337) & 0xFFFFu);
                    const uint16_t sG = static_cast<uint16_t>((x * 1999 + y * 4111) & 0xFFFFu);
                    const uint16_t sB = static_cast<uint16_t>((x * 2777 + y * 3191) & 0xFFFFu);
                    wetA[i] = sA;
                    wetC[i * 4u + 0u] = sB;
                    wetC[i * 4u + 1u] = sG;
                    wetC[i * 4u + 2u] = sR;
                    wetC[i * 4u + 3u] = 0u;
                    const uint16_t dA = (y == 0) ? 0u : static_cast<uint16_t>(((x * 1553 + y * 3779 + 777) & 0xFFFFu));
                    const uint16_t dR = static_cast<uint16_t>((x * 2903 + y * 5101) & 0xFFFFu);
                    const uint16_t dG = static_cast<uint16_t>((x * 4211 + y * 1709) & 0xFFFFu);
                    const uint16_t dB = static_cast<uint16_t>((x * 1117 + y * 2909) & 0xFFFFu);
                    prevHost[i] = pack64(dB, dG, dR, dA);
                }
            }
            BlurGenCarryTileInput ti{};
            ti.key = {0x9F01u, 0x9F02u, 0, 0, static_cast<uint32_t>(kDim), static_cast<uint32_t>(kDim)};
            ti.host.wetBlock = 0x9F03u;
            ti.host.alphaData = reinterpret_cast<uint8_t*>(wetA.data());
            ti.host.alphaPitch = kDim * 2;
            ti.host.colorData = reinterpret_cast<uint8_t*>(wetC.data());
            ti.host.colorPitch = kDim * 8;
            std::vector<BlurGenCarryTileInput> tiles{ti};

            struct Case { uint32_t stretch, ow, mode, bright; };
            const Case cases[] = {
                {0u, 1u, 0u, 0u},
                {16384u, 1u, 0u, 0u},
                {29491u, 0u, 0u, 0u},
                {20000u, 1u, 1u, 0u},
                {24576u, 1u, 1u, 2u},
                {12000u, 0u, 1u, 4u},
            };
            bool ok = true;
            for (const auto& c : cases) {
                UploadM1CarryFromHost(reinterpret_cast<const uint8_t*>(prevHost.data()), kDim * 8, kDim);
                BlurGenCarryCB cb{};
                cb.originX = 0; cb.originY = 0;
                cb.localX0 = 0; cb.localY0 = 0; cb.localX1 = kDim; cb.localY1 = kDim;
                cb.prevX0 = 2; cb.prevY0 = 2; cb.prevX1 = kDim - 2; cb.prevY1 = kDim - 2;
                cb.blurDim = kDim;
                cb.stretch = c.stretch;
                cb.overwriteFlag = c.ow;
                cb.colorMode = c.mode;
                cb.brightness = c.bright;
                cb.hasPrevRect = 1u;
                if (!SubmitBlurGenCarry(cb, tiles)) { ok = false; break; }
                if (!ReadbackM1CarryToHost(reinterpret_cast<uint8_t*>(gpuOut.data()), kDim * 8, kDim)) { ok = false; break; }
                for (int32_t y = 0; y < kDim && ok; ++y) {
                    for (int32_t x = 0; x < kDim; ++x) {
                        const size_t i = size_t(y) * kDim + size_t(x);
                        const uint64_t src64 = pack64(wetC[i * 4u + 0u], wetC[i * 4u + 1u], wetC[i * 4u + 2u], wetA[i]);
                        const bool inPrev = (x >= cb.prevX0 && x < cb.prevX1 && y >= cb.prevY0 && y < cb.prevY1);
                        const uint64_t exp = ComputeBlurGenCarryPixelScalar(
                            src64, prevHost[i], inPrev, true, c.stretch, c.ow, c.mode, c.bright);
                        if (gpuOut[i] != exp) {
                            ok = false;
                            break;
                        }
                    }
                }
                if (!ok) break;
            }

            // Phase 20B: Verify 2-Pass Separable GPU Spatial Box Blur (blurRadius=1, 3, Linear & Perceptual + stretch)
            if (ok) {
                std::vector<uint64_t> src64Buf(size_t(kDim) * kDim, 0ULL);
                for (int32_t i = 0; i < kDim * kDim; ++i) {
                    src64Buf[size_t(i)] = pack64(wetC[size_t(i) * 4u + 0u], wetC[size_t(i) * 4u + 1u],
                                                 wetC[size_t(i) * 4u + 2u], wetA[size_t(i)]);
                }
                struct SpCase { uint32_t radius, stretch, ow, mode, bright, blurMode; };
                const SpCase spCases[] = {
                    {1u, 0u, 1u, 0u, 0u, 0u},
                    {3u, 16384u, 1u, 0u, 0u, 0u},
                    {2u, 20000u, 1u, 1u, 2u, 0u},
                    {3u, 12000u, 0u, 1u, 4u, 0u},
                    {8u, 18000u, 1u, 1u, 1u, 1u},
                };
                for (const auto& sc : spCases) {
                    UploadM1CarryFromHost(reinterpret_cast<const uint8_t*>(prevHost.data()), kDim * 8, kDim);
                    std::vector<uint64_t> expCarry = prevHost;
                    BlurGenSpatialCB scb{};
                    scb.originX = 0; scb.originY = 0;
                    scb.localX0 = 1; scb.localY0 = 1; scb.localX1 = kDim - 1; scb.localY1 = kDim - 1;
                    scb.prevX0 = 2; scb.prevY0 = 2; scb.prevX1 = kDim - 2; scb.prevY1 = kDim - 2;
                    scb.blurDim = kDim;
                    scb.blurRadius = sc.radius;
                    scb.stretch = sc.stretch;
                    scb.overwriteFlag = sc.ow;
                    scb.colorMode = sc.mode;
                    scb.brightness = sc.bright;
                    scb.hasPrevRect = 1u;
                    scb.blurMode = sc.blurMode;
                    if (!SubmitBlurGenSpatial(scb, tiles)) { ok = false; break; }
                    if (!ReadbackM1CarryToHost(reinterpret_cast<uint8_t*>(gpuOut.data()), kDim * 8, kDim)) { ok = false; break; }
                    ComputeBlurGenSpatialScalar(src64Buf, kDim, scb.localX0, scb.localY0, scb.localX1, scb.localY1,
                                                scb.prevX0, scb.prevY0, scb.prevX1, scb.prevY1,
                                                sc.radius, sc.stretch, sc.ow, sc.mode, sc.bright, true, expCarry, sc.blurMode);
                    for (int32_t i = 0; i < kDim * kDim; ++i) {
                        if (gpuOut[size_t(i)] != expCarry[size_t(i)]) {
                            ok = false;
                            break;
                        }
                    }
                    if (!ok) break;
                }
            }

            if (wetPool_) {
                const int32_t slot = wetPool_->Find(ti.key);
                if (slot >= 0) wetPool_->EvictSlot(static_cast<uint32_t>(slot));
            }
            ResetStats();
            return ok;
        } catch (...) {
            return false;
        }
    }

    // -------------------------------------------------------------------------
    // Phase 11: Async Hardware Auto-Calibrator (runs once on isolated GPU worker
    // right after warmup; 0 host API calls, ~8-20ms live / ~2ms mock).
    // Measures actual GPU fillrate + PCIe VRAM->RAM staging readback bandwidth
    // and primary display refresh rate to auto-tune Ping-Pong split threshold,
    // heavy-dab micro-coalescing window, and VSync StrokeToLayer composite pace.
    // -------------------------------------------------------------------------
    HardwareCalibration RunHardwareCalibration(bool fastMock = false) noexcept {
        HardwareCalibration cal{};
        try {
            if (!device_ || !context_ || !tilePoolBuf_ || !readbackBuf_[0] || !clearShader_ || !pool_) {
                return cal;
            }
            // Query primary display refresh rate first (fast Win32 lookup, needed for cache key).
            DEVMODEW dm{};
            dm.dmSize = sizeof(dm);
            uint32_t hz = 60u;
            if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm) &&
                dm.dmDisplayFrequency >= 50u && dm.dmDisplayFrequency <= 480u) {
                hz = static_cast<uint32_t>(dm.dmDisplayFrequency);
            }
            const uint32_t cappedHz = (std::min)(hz, 120u);
            const uint32_t rawMs = (cappedHz > 0u) ? ((1000u + cappedHz / 2u) / cappedHz) : 16u;
            const uint32_t recPaceMs = std::clamp<uint32_t>(rawMs > 1u ? (rawMs - 1u) : rawMs, 8u, 16u);

            // Fast adapter-keyed disk cache for production launches (~0.2 ms vs GPU stall).
            struct HwCalDiskRecord {
                uint32_t magic;
                uint32_t version;
                uint32_t vendorId;
                uint32_t deviceId;
                uint32_t subSysId;
                uint32_t revision;
                uint64_t dedicatedVram;
                uint32_t readbackMBps;
                uint32_t fillMPixPerSec;
                uint32_t pingPongThresholdTiles;
                uint32_t microCoalesceUs;
                uint32_t megaCoalesceUs;
                uint32_t reserved;
            };
            constexpr uint32_t kHwCalMagic = 0x4C414348u; // 'HCAL'
            constexpr uint32_t kHwCalVersion = 1u;
            DXGI_ADAPTER_DESC adapterDesc{};
            bool hasAdapterDesc = false;
            std::wstring cachePath;
            if (!fastMock) {
                ComPtr<IDXGIDevice> dxgiDev;
                ComPtr<IDXGIAdapter> adapter;
                if (SUCCEEDED(device_.As(&dxgiDev)) && SUCCEEDED(dxgiDev->GetAdapter(&adapter)) &&
                    SUCCEEDED(adapter->GetDesc(&adapterDesc))) {
                    hasAdapterDesc = true;
                }
                wchar_t localApp[MAX_PATH]{};
                const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, MAX_PATH);
                if (n > 0 && n < MAX_PATH - 48) {
                    std::wstring dir(localApp, n);
                    dir += L"\\CSPBrushLab";
                    CreateDirectoryW(dir.c_str(), nullptr);
                    cachePath = dir + L"\\hw-cal-v1.bin";
                }
                if (hasAdapterDesc && !cachePath.empty()) {
                    HANDLE hFile = CreateFileW(cachePath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                    if (hFile != INVALID_HANDLE_VALUE) {
                        HwCalDiskRecord rec{};
                        DWORD got = 0;
                        const BOOL rdOk = ReadFile(hFile, &rec, sizeof(rec), &got, nullptr);
                        CloseHandle(hFile);
                        if (rdOk && got == sizeof(rec) &&
                            rec.magic == kHwCalMagic && rec.version == kHwCalVersion &&
                            rec.vendorId == adapterDesc.VendorId &&
                            rec.deviceId == adapterDesc.DeviceId &&
                            rec.subSysId == adapterDesc.SubSysId &&
                            rec.revision == adapterDesc.Revision &&
                            rec.dedicatedVram == static_cast<uint64_t>(adapterDesc.DedicatedVideoMemory) &&
                            rec.readbackMBps > 0u && rec.fillMPixPerSec > 0u &&
                            rec.pingPongThresholdTiles >= 6u && rec.pingPongThresholdTiles <= 16u &&
                            rec.microCoalesceUs >= 100u && rec.microCoalesceUs <= 500u &&
                            rec.megaCoalesceUs >= 100u && rec.megaCoalesceUs <= 800u) {
                            cal.completed = true;
                            cal.readbackMBps = rec.readbackMBps;
                            cal.fillMPixPerSec = rec.fillMPixPerSec;
                            cal.pingPongThresholdTiles = rec.pingPongThresholdTiles;
                            cal.microCoalesceUs = rec.microCoalesceUs;
                            cal.megaCoalesceUs = rec.megaCoalesceUs;
                            cal.displayRefreshHz = hz;
                            cal.recommendedCompositePaceMs = recPaceMs;
                            pingPongThresholdTiles_ = cal.pingPongThresholdTiles;
                            calibration_ = cal;
                            ResetStats();
                            return cal;
                        }
                    }
                }
            }

            const uint32_t slotPixels = static_cast<uint32_t>(pool_->SlotStridePixels());
            const uint32_t availTiles = (std::min)(pool_->MaxSlots(), readbackCapacityTiles_);
            const uint32_t benchTiles = (std::max)(1u, (std::min)(availTiles, fastMock ? 4u : 16u));
            const uint32_t totalPixels = benchTiles * slotPixels;
            const uint32_t totalBytes = static_cast<uint32_t>(uint64_t(totalPixels) * sizeof(Pixel));
            const uint32_t fillPasses = fastMock ? 2u : 6u;

            // 1. Shader compute fillrate micro-bench (with 4B staging fence to ensure completion).
            UnbindUavs();
            DispatchClearTile(0u, totalPixels); // Warmup pass
            UnbindUavs();
            {
                D3D11_BOX fenceBox{0, 0, 0, sizeof(Pixel), 1, 1};
                context_->CopySubresourceRegion(readbackBuf_[0].Get(), 0, 0, 0, 0, tilePoolBuf_.Get(), 0, &fenceBox);
                D3D11_MAPPED_SUBRESOURCE m{};
                if (SUCCEEDED(context_->Map(readbackBuf_[0].Get(), 0, D3D11_MAP_READ, 0, &m))) {
                    context_->Unmap(readbackBuf_[0].Get(), 0);
                }
            }
            const auto tFill0 = std::chrono::steady_clock::now();
            for (uint32_t i = 0; i < fillPasses; ++i) {
                DispatchClearTile(0u, totalPixels);
            }
            UnbindUavs();
            {
                D3D11_BOX fenceBox{0, 0, 0, sizeof(Pixel), 1, 1};
                context_->CopySubresourceRegion(readbackBuf_[0].Get(), 0, 0, 0, 0, tilePoolBuf_.Get(), 0, &fenceBox);
                D3D11_MAPPED_SUBRESOURCE m{};
                if (SUCCEEDED(context_->Map(readbackBuf_[0].Get(), 0, D3D11_MAP_READ, 0, &m))) {
                    context_->Unmap(readbackBuf_[0].Get(), 0);
                }
            }
            const double fillUs = (std::max)(10.0, ElapsedUs(tFill0));
            const double totalFillPixels = double(totalPixels) * double(fillPasses);
            cal.fillMPixPerSec = static_cast<uint32_t>((std::min)(1000000.0, (totalFillPixels / fillUs)));

            // 2. PCIe VRAM->RAM staging readback bandwidth micro-bench (warmup + timed).
            D3D11_BOX fullBox{0, 0, 0, totalBytes, 1, 1};
            auto doReadbackPass = [&]() noexcept -> uint32_t {
                uint32_t checksum = 0;
                context_->CopySubresourceRegion(readbackBuf_[0].Get(), 0, 0, 0, 0, tilePoolBuf_.Get(), 0, &fullBox);
                D3D11_MAPPED_SUBRESOURCE m{};
                if (SUCCEEDED(context_->Map(readbackBuf_[0].Get(), 0, D3D11_MAP_READ, 0, &m))) {
                    const auto* p = static_cast<const uint8_t*>(m.pData);
                    for (uint32_t off = 0; off < totalBytes; off += 4096u) {
                        checksum ^= p[off];
                    }
                    context_->Unmap(readbackBuf_[0].Get(), 0);
                }
                return checksum;
            };
            volatile uint32_t sink = doReadbackPass(); // Warmup
            const uint32_t rbPasses = fastMock ? 1u : 2u;
            const auto tRb0 = std::chrono::steady_clock::now();
            for (uint32_t i = 0; i < rbPasses; ++i) {
                sink ^= doReadbackPass();
            }
            (void)sink;
            const double rbUs = (std::max)(10.0, ElapsedUs(tRb0));
            const double rbMB = (double(totalBytes) * double(rbPasses)) / (1024.0 * 1024.0);
            cal.readbackMBps = static_cast<uint32_t>((std::min)(200000.0, (rbMB / (rbUs * 1e-6))));

            // 3. Auto-tune Ping-Pong split threshold and micro-coalescing windows.
            // Real large-brush B1 flushes typically read back 6-14 tiles; keep threshold in [6, 12]
            // so dual-staging overlaps GPU DMA with CPU tile unpack on real strokes.
            if (cal.readbackMBps < 4000u) {
                cal.pingPongThresholdTiles = 6u;
            } else if (cal.readbackMBps <= 15000u) {
                cal.pingPongThresholdTiles = 8u;
            } else {
                cal.pingPongThresholdTiles = 12u;
            }

            if (cal.fillMPixPerSec >= 2000u) {
                cal.microCoalesceUs = 180u;
                cal.megaCoalesceUs = 320u;
            } else if (cal.fillMPixPerSec >= 500u) {
                cal.microCoalesceUs = 240u;
                cal.megaCoalesceUs = 380u;
            } else {
                cal.microCoalesceUs = 320u;
                cal.megaCoalesceUs = 450u;
            }

            // 4. Primary display refresh rate -> recommended StrokeToLayer VSync pace [8, 16] ms.
            cal.displayRefreshHz = hz;
            cal.recommendedCompositePaceMs = recPaceMs;

            cal.completed = true;
            pingPongThresholdTiles_ = cal.pingPongThresholdTiles;
            calibration_ = cal;

            if (!fastMock && hasAdapterDesc && !cachePath.empty() &&
                cal.readbackMBps > 0u && cal.fillMPixPerSec > 0u) {
                HwCalDiskRecord rec{};
                rec.magic = kHwCalMagic;
                rec.version = kHwCalVersion;
                rec.vendorId = adapterDesc.VendorId;
                rec.deviceId = adapterDesc.DeviceId;
                rec.subSysId = adapterDesc.SubSysId;
                rec.revision = adapterDesc.Revision;
                rec.dedicatedVram = static_cast<uint64_t>(adapterDesc.DedicatedVideoMemory);
                rec.readbackMBps = cal.readbackMBps;
                rec.fillMPixPerSec = cal.fillMPixPerSec;
                rec.pingPongThresholdTiles = cal.pingPongThresholdTiles;
                rec.microCoalesceUs = cal.microCoalesceUs;
                rec.megaCoalesceUs = cal.megaCoalesceUs;
                const std::wstring tmpPath = cachePath + L".tmp";
                HANDLE hOut = CreateFileW(tmpPath.c_str(), GENERIC_WRITE, 0, nullptr,
                                          CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (hOut != INVALID_HANDLE_VALUE) {
                    DWORD written = 0;
                    const BOOL wrOk = WriteFile(hOut, &rec, sizeof(rec), &written, nullptr);
                    CloseHandle(hOut);
                    if (wrOk && written == sizeof(rec)) {
                        MoveFileExW(tmpPath.c_str(), cachePath.c_str(), MOVEFILE_REPLACE_EXISTING);
                    } else {
                        DeleteFileW(tmpPath.c_str());
                    }
                }
            }
            ResetStats();
        } catch (...) {
            cal.completed = false;
        }
        return cal;
    }

    const HardwareCalibration& Calibration() const noexcept { return calibration_; }

private:
    static constexpr uint32_t kRowRingCapacity = 65536;
    static constexpr uint32_t kTileMapRingCapacity = 16384;
    static constexpr uint32_t kMultiTileRingCapacity = 16384;
    static constexpr uint32_t kMultiPairRingCapacity = 65536;
    static constexpr uint32_t kMultiDabRingCapacity = 4096;
    static constexpr uint32_t kMaxCompositeJobsPerChunk = 64;
    static constexpr uint32_t kDestSlotStridePixels = 256u * 256u;

    struct DestTileSlot {
        bool occupied = false;
        bool dirty = false;
        bool dirtyColor = false;
        bool dirtyAlpha = false;
        uintptr_t destPagedBlock = 0;
        uint32_t tileW = 0;
        uint32_t tileH = 0;
        uint8_t* destAlphaBase = nullptr;
        int32_t destAlphaPitch = 0;
        uint8_t* destColorBase = nullptr;
        int32_t destColorPitch = 0;
        int32_t dirtyX0 = 0;
        int32_t dirtyY0 = 0;
        int32_t dirtyX1 = 0;
        int32_t dirtyY1 = 0;
        uint64_t lastUse = 0;
    };

    enum class BoundPipeline : uint8_t { None = 0, Clear, Rows, Dab2D, Dab2DMip, MultiDab2D, MultiDab2DMip, WetClear, WetM3, WetM2, WetM1 };
    enum class BoundUavMode : uint8_t { None = 0, Tile8, WetClear, WetM3 };

    struct MultiUniqueTile {
        TileKey key{};
        HostTileView host{};
        int32_t dirtyX0 = 0;
        int32_t dirtyY0 = 0;
        int32_t dirtyX1 = 0;
        int32_t dirtyY1 = 0;
        uint32_t pairCount = 0;
        uint32_t writeCursor = 0;
    };

    struct MultiRawPair {
        uint32_t tileIdx = 0;
        MultiDabTilePair pair{};
    };

    struct CachedTex {
        uint64_t id = 0;
        size_t count = 0;
        size_t capacity = 0;
        uint64_t lastUse = 0;
        ComPtr<ID3D11Buffer> buf;
        ComPtr<ID3D11ShaderResourceView> srv;
    };

    struct CachedTex2D {
        uint64_t id = 0;
        size_t count = 0;
        uint32_t texW = 0;
        uint32_t texH = 0;
        uint64_t lastUse = 0;
        ComPtr<ID3D11Texture2D> tex;
        ComPtr<ID3D11ShaderResourceView> srv;
        // Phase 2.4 optional lazy GPU Mipmap pyramid (only allocated when mipmapEnabled_ == true!)
        ComPtr<ID3D11Texture2D> mipTex;
        ComPtr<ID3D11ShaderResourceView> mipSrv;
        uint32_t mipTipMode = UINT32_MAX;
        bool mipReady = false;
    };

    static void CheckHr(HRESULT hr) {
        if (FAILED(hr)) throw hr;
    }

    static double ElapsedUs(std::chrono::steady_clock::time_point t0) noexcept {
        return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
    }

    void CreateComputeShaderCached(const char* src, size_t len, const char* name,
                                   const char* entry, const D3D_SHADER_MACRO* macros,
                                   ComPtr<ID3D11ComputeShader>& out) {
        const uint64_t sourceHash = ComputeShaderSourceHash(name, entry, macros, src, len);
        const void* dxbc = nullptr;
        size_t dxbcSize = 0;
        if (FindPrecompiledShaderDxbc(name, sourceHash, dxbc, dxbcSize) && dxbc && dxbcSize) {
            if (SUCCEEDED(device_->CreateComputeShader(dxbc, dxbcSize, nullptr, &out))) {
                ++stats_.precompiledShaderHits;
                return;
            }
        }
        ComPtr<ID3DBlob> code, err;
        HRESULT hr = D3DCompile(src, len, name, macros, nullptr, entry, "cs_5_0",
                                D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err);
        if (FAILED(hr)) throw hr;
        CheckHr(device_->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &out));
        ++stats_.runtimeShaderCompiles;
    }

    void CompileShaders() {
        auto compile = [&](const char* src, size_t len, const char* name, ComPtr<ID3D11ComputeShader>& out) {
            CreateComputeShaderCached(src, len, name, "main", nullptr, out);
        };
        auto compileWithColorMixHelper = [&](const char* src, size_t len, const char* name, ComPtr<ID3D11ComputeShader>& out) {
            std::string merged;
            merged.reserve((sizeof(colorMixSelfMixHlslHelper) - 1) + len + 2);
            merged.append(colorMixSelfMixHlslHelper, sizeof(colorMixSelfMixHlslHelper) - 1);
            merged.push_back('\n');
            merged.append(src, len);
            compile(merged.data(), merged.size(), name, out);
        };
        auto compileWithColorMixAndPaperHelper = [&](const char* src, size_t len, const char* name, ComPtr<ID3D11ComputeShader>& out) {
            std::string merged;
            merged.reserve((sizeof(colorMixSelfMixHlslHelper) - 1) + (sizeof(paperTexHlslHelper) - 1) + len + 4);
            merged.append(colorMixSelfMixHlslHelper, sizeof(colorMixSelfMixHlslHelper) - 1);
            merged.push_back('\n');
            merged.append(paperTexHlslHelper, sizeof(paperTexHlslHelper) - 1);
            merged.push_back('\n');
            merged.append(src, len);
            compile(merged.data(), merged.size(), name, out);
        };
        compile(clearTileShaderText, sizeof(clearTileShaderText) - 1, "VramClearTile", clearShader_);
        compileWithColorMixHelper(updateColorMixTipShaderText, sizeof(updateColorMixTipShaderText) - 1, "VramUpdateColorMixTip", updateColorMixTipShader_);
        compileWithColorMixHelper(accumulateRowsShaderText, sizeof(accumulateRowsShaderText) - 1, "VramAccRows", rowsShader_);
        compileWithColorMixAndPaperHelper(accumulateDab2DShaderText, sizeof(accumulateDab2DShaderText) - 1, "VramAccDab2D", dab2DShader_);
        compileWithColorMixAndPaperHelper(accumulateMultiDab2DShaderText, sizeof(accumulateMultiDab2DShaderText) - 1, "VramAccMultiDab2D", multiDabShader_);
        compileWithColorMixAndPaperHelper(accumulateMultiDab2DMipShaderText, sizeof(accumulateMultiDab2DMipShaderText) - 1, "VramAccMultiDab2DMip", multiDabMipShader_);
        compile(buildTipMip0ShaderText, sizeof(buildTipMip0ShaderText) - 1, "VramMip0", buildMip0Shader_);
        compile(downsampleTipMipHShaderText, sizeof(downsampleTipMipHShaderText) - 1, "VramMipDownH", downsampleMipHShader_);
        compile(downsampleTipMipVShaderText, sizeof(downsampleTipMipVShaderText) - 1, "VramMipDownV", downsampleMipVShader_);
        compileWithColorMixAndPaperHelper(accumulateDab2DMipShaderText, sizeof(accumulateDab2DMipShaderText) - 1, "VramAccDab2DMip", dab2DMipShader_);

        D3D11_SAMPLER_DESC sd{};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        CheckHr(device_->CreateSamplerState(&sd, &linearClampSampler_));

        sd.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
        sd.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
        sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        CheckHr(device_->CreateSamplerState(&sd, &linearWrapSampler_));
    }

    bool ShouldUseMipmapForDab2D(const Dab2DDesc& desc) const noexcept {
        if (tipSamplingMode_ == TipSamplingMode::Exact || desc.nonHq != 0u) return false;
        if (tipSamplingMode_ == TipSamplingMode::CrispPS) {
            return desc.tipW >= 16u && desc.tipH >= 16u;
        }
        if (desc.tipW < 256u || desc.tipH < 256u) return false;
        const double lenX = std::hypot(double(desc.stepX0) * 2.0, double(desc.stepY0) * 2.0) / 32768.0;
        const double lenY = std::hypot(double(desc.rowStepX0), double(desc.rowStepY0)) / 32768.0;
        return (std::max)(lenX, lenY) >= 1.75;
    }

    bool EnsureMultiDabInitialized() noexcept {
        if (multiDabCb_ && multiTileRingSrv_ && multiPairRingSrv_ && multiDabRingSrv_) return true;
        if (!multiDabShader_) return false;
        try {
            auto makeRing = [&](uint32_t cap, UINT stride, ComPtr<ID3D11Buffer>& buf, ComPtr<ID3D11ShaderResourceView>& srv) {
                D3D11_BUFFER_DESC d{};
                d.ByteWidth = cap * stride;
                d.Usage = D3D11_USAGE_DYNAMIC;
                d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
                d.StructureByteStride = stride;
                CheckHr(device_->CreateBuffer(&d, nullptr, &buf));
                CheckHr(device_->CreateShaderResourceView(buf.Get(), nullptr, &srv));
            };
            makeRing(kMultiTileRingCapacity, sizeof(MultiDabTileHeader), multiTileRingBuf_, multiTileRingSrv_);
            makeRing(kMultiPairRingCapacity, sizeof(MultiDabTilePair), multiPairRingBuf_, multiPairRingSrv_);
            makeRing(kMultiDabRingCapacity, sizeof(BatchDabItem), multiDabRingBuf_, multiDabRingSrv_);

            D3D11_BUFFER_DESC cbDesc{};
            cbDesc.ByteWidth = (sizeof(MultiDabCB) + 15u) & ~15u;
            cbDesc.Usage = D3D11_USAGE_DYNAMIC;
            cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            CheckHr(device_->CreateBuffer(&cbDesc, nullptr, &multiDabCb_));
            return true;
        } catch (...) {
            multiTileRingSrv_.Reset(); multiTileRingBuf_.Reset();
            multiPairRingSrv_.Reset(); multiPairRingBuf_.Reset();
            multiDabRingSrv_.Reset();  multiDabRingBuf_.Reset();
            multiDabCb_.Reset();
            return false;
        }
    }

    void InitBudgetAndBuffers(PoolConfig poolCfg) {
        budget_ = DetectVramMemoryBudget(device_.Get());
        if (!poolCfg.autoDetectBudget) {
            pool_ = std::make_unique<VramTilePool>(poolCfg);
            budget_.maxSlots = pool_->MaxSlots();
            budget_.maxVramBytes = pool_->TotalPoolBytes();
            budget_.maxDabTiles = (std::max)(256u, pool_->MaxSlots());
            budget_.readbackBatchTiles = (std::min)(pool_->MaxSlots(), budget_.readbackBatchTiles);
            CreateBuffers();
            return;
        }
        uint32_t tier = budget_.tier;
        for (;;) {
            budget_ = MakeBudgetForTier(tier, budget_.dedicatedVramBytes);
            PoolConfig tierCfg = poolCfg;
            tierCfg.maxSlots = budget_.maxSlots;
            tierCfg.maxVramBytes = budget_.maxVramBytes;
            pool_ = std::make_unique<VramTilePool>(tierCfg);
            try {
                CreateBuffers();
                budget_.maxSlots = pool_->MaxSlots();
                budget_.maxVramBytes = pool_->TotalPoolBytes();
                return;
            } catch (HRESULT hr) {
                tilePoolBuf_.Reset();
                tilePoolUav_.Reset();
                tilePoolSrv_.Reset();
                readbackBuf_[0].Reset();
                readbackBuf_[1].Reset();
                rowRingBuf_.Reset();
                rowRingSrv_.Reset();
                tileMapRingBuf_.Reset();
                tileMapRingSrv_.Reset();
                clearCb_.Reset();
                rowCb_.Reset();
                dabCb_.Reset();
                mipCb_.Reset();
                dummyMaskBuf_.Reset();
                dummyMaskSrv_.Reset();
                if (hr == E_OUTOFMEMORY && tier > 0u) {
                    --tier;
                    continue;
                }
                throw;
            }
        }
    }

    void ReleaseTipSlotBuffer(size_t slotIdx) noexcept {
        if (slotIdx >= tipCache_.size()) return;
        if (boundTipSrv_ == tipCache_[slotIdx].srv.Get() ||
            (tipCache_[slotIdx].mipSrv && boundTipSrv_ == tipCache_[slotIdx].mipSrv.Get())) {
            boundTipSrv_ = nullptr;
            boundPipeline_ = BoundPipeline::None;
        }
        tipCache_[slotIdx].id = 0;
        tipCache_[slotIdx].count = 0;
        tipCache_[slotIdx].texW = 0;
        tipCache_[slotIdx].texH = 0;
        tipCache_[slotIdx].lastUse = 0;
        tipCache_[slotIdx].tex.Reset();
        tipCache_[slotIdx].srv.Reset();
        tipCache_[slotIdx].mipTex.Reset();
        tipCache_[slotIdx].mipSrv.Reset();
        tipCache_[slotIdx].mipTipMode = UINT32_MAX;
        tipCache_[slotIdx].mipReady = false;
    }

    void UploadTexture2DU32(CachedTex2D& slot, uint64_t id, uint32_t w, uint32_t h,
                            const std::vector<uint32_t>& values) {
        if (slot.texW != w || slot.texH != h || !slot.tex || !slot.srv) {
            D3D11_TEXTURE2D_DESC td{};
            td.Width = w;
            td.Height = h;
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R32_UINT;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DEFAULT;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            ComPtr<ID3D11Texture2D> tex;
            ComPtr<ID3D11ShaderResourceView> srv;
            CheckHr(device_->CreateTexture2D(&td, nullptr, &tex));
            D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
            sd.Format = DXGI_FORMAT_R32_UINT;
            sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            sd.Texture2D.MostDetailedMip = 0;
            sd.Texture2D.MipLevels = 1;
            CheckHr(device_->CreateShaderResourceView(tex.Get(), &sd, &srv));
            slot.tex = std::move(tex);
            slot.srv = std::move(srv);
            slot.texW = w;
            slot.texH = h;
        }
        // Invalidate any cached mip pyramid whenever texture content changes.
        slot.mipTex.Reset();
        slot.mipSrv.Reset();
        slot.mipTipMode = UINT32_MAX;
        slot.mipReady = false;

        D3D11_BOX box{0, 0, 0, w, h, 1};
        context_->UpdateSubresource(slot.tex.Get(), 0, &box, values.data(),
                                    static_cast<UINT>(w * sizeof(uint32_t)), 0);
        slot.id = id;
        slot.count = values.size();
        slot.lastUse = ++texClock_;
        boundPipeline_ = BoundPipeline::None;
        boundTipSrv_ = nullptr;
        boundExtraTipSrvs_.fill(nullptr);
        boundPaperSrv_ = nullptr;
        boundPaperMipSrv_ = nullptr;
        boundMaskSrv_ = nullptr;
        boundWetM2ResSrv_ = nullptr;
    }

    void UploadTip2DWithOomRetry(size_t slotIdx, uint64_t tipId, uint32_t w, uint32_t h,
                                 const std::vector<uint32_t>& tipPixels) {
        try {
            UploadTexture2DU32(tipCache_[slotIdx], tipId, w, h, tipPixels);
            return;
        } catch (HRESULT hr) {
            if (hr != E_OUTOFMEMORY) throw;
            for (size_t k = 0; k < tipCache_.size(); ++k) {
                if (k == slotIdx) continue;
                if (tipCache_[k].tex || tipMeta_[k].allocBytes) {
                    ReleaseTipSlotBuffer(k);
                    tipMeta_[k] = {};
                    ++stats_.tipBudgetEvictions;
                }
            }
            UploadTexture2DU32(tipCache_[slotIdx], tipId, w, h, tipPixels);
        }
    }

    // Lazily build 2-Pass Separable Lanczos-3 premultiplied RGBA16_UNORM GPU Mipmap pyramid
    // (wrapMode=0: Clamp for brush tips; wrapMode=1: Wrap-seamless for tiling paper textures!).
    bool EnsureMipPyramid(CachedTex2D& slot, uint32_t minDim, uint32_t baseMode,
                          uint32_t wrapMode, uint64_t& buildCounter) noexcept {
        if (!slot.srv || slot.texW < minDim || slot.texH < minDim) return false;
        if (slot.mipReady && slot.mipSrv && slot.mipTipMode == baseMode) return true;
        try {
            uint32_t levels = 1u;
            uint32_t mw = slot.texW, mh = slot.texH;
            while (mw > 1u || mh > 1u) {
                mw = (std::max)(1u, mw >> 1);
                mh = (std::max)(1u, mh >> 1);
                ++levels;
            }
            D3D11_TEXTURE2D_DESC td{};
            td.Width = slot.texW;
            td.Height = slot.texH;
            td.MipLevels = levels;
            td.ArraySize = 1;
            // 16-bit premultiplied RGBA UNORM eliminates low-alpha unpremultiply color banding at feathered edges!
            td.Format = DXGI_FORMAT_R16G16B16A16_UNORM;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DEFAULT;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
            ComPtr<ID3D11Texture2D> mipTex;
            CheckHr(device_->CreateTexture2D(&td, nullptr, &mipTex));

            // Clear existing bindings cleanly so there are zero SRV/UAV hazards.
            ID3D11UnorderedAccessView* nullUav[2] = {nullptr, nullptr};
            ID3D11ShaderResourceView* nullSrvs[7] = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
            context_->CSSetUnorderedAccessViews(0, 2, nullUav, nullptr);
            context_->CSSetShaderResources(0, 7, nullSrvs);
            boundUav_ = BoundUavMode::None;
            boundPipeline_ = BoundPipeline::None;
            boundTipSrv_ = nullptr;
            boundPaperSrv_ = nullptr;
            boundPaperMipSrv_ = nullptr;
            boundMaskSrv_ = nullptr;

            // Level 0: R32_UINT -> premultiplied RGBA16 mip 0
            {
                D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
                ud.Format = DXGI_FORMAT_R16G16B16A16_UNORM;
                ud.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
                ud.Texture2D.MipSlice = 0;
                ComPtr<ID3D11UnorderedAccessView> uav0;
                CheckHr(device_->CreateUnorderedAccessView(mipTex.Get(), &ud, &uav0));

                D3D11_MAPPED_SUBRESOURCE m{};
                CheckHr(context_->Map(mipCb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
                MipBuildCB cb{slot.texW, slot.texH, slot.texW, slot.texH, baseMode, wrapMode, 0u, 0u};
                std::memcpy(m.pData, &cb, sizeof(cb));
                context_->Unmap(mipCb_.Get(), 0);

                ID3D11Buffer* cbs[] = {mipCb_.Get()};
                ID3D11ShaderResourceView* srvs[] = {slot.srv.Get()};
                ID3D11UnorderedAccessView* uavs[] = {uav0.Get()};
                context_->CSSetShader(buildMip0Shader_.Get(), nullptr, 0);
                context_->CSSetConstantBuffers(0, 1, cbs);
                context_->CSSetShaderResources(0, 1, srvs);
                context_->CSSetUnorderedAccessViews(0, 1, uavs, nullptr);
                context_->Dispatch((slot.texW + 7u) / 8u, (slot.texH + 7u) / 8u, 1u);
                context_->CSSetUnorderedAccessViews(0, 1, nullUav, nullptr);
                context_->CSSetShaderResources(0, 1, nullSrvs);
            }

            // Levels 1..levels-1: 2-Pass Separable Lanczos-3 premultiplied filter via RGBA16F scratch!
            if (levels > 1u) {
                D3D11_TEXTURE2D_DESC tmpDesc{};
                tmpDesc.Width = (std::max)(1u, slot.texW >> 1);
                tmpDesc.Height = slot.texH;
                tmpDesc.MipLevels = 1;
                tmpDesc.ArraySize = 1;
                tmpDesc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
                tmpDesc.SampleDesc.Count = 1;
                tmpDesc.Usage = D3D11_USAGE_DEFAULT;
                tmpDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
                ComPtr<ID3D11Texture2D> tmpTex;
                CheckHr(device_->CreateTexture2D(&tmpDesc, nullptr, &tmpTex));
                ComPtr<ID3D11ShaderResourceView> tmpSrv;
                ComPtr<ID3D11UnorderedAccessView> tmpUav;
                CheckHr(device_->CreateShaderResourceView(tmpTex.Get(), nullptr, &tmpSrv));
                CheckHr(device_->CreateUnorderedAccessView(tmpTex.Get(), nullptr, &tmpUav));

                uint32_t curW = slot.texW, curH = slot.texH;
                ID3D11Buffer* cbs[] = {mipCb_.Get()};
                context_->CSSetConstantBuffers(0, 1, cbs);
                for (uint32_t lvl = 1u; lvl < levels; ++lvl) {
                    const uint32_t nextW = (std::max)(1u, curW >> 1);
                    const uint32_t nextH = (std::max)(1u, curH >> 1);

                    D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
                    sd.Format = DXGI_FORMAT_R16G16B16A16_UNORM;
                    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                    sd.Texture2D.MostDetailedMip = lvl - 1u;
                    sd.Texture2D.MipLevels = 1u;
                    ComPtr<ID3D11ShaderResourceView> srcSrv;
                    CheckHr(device_->CreateShaderResourceView(mipTex.Get(), &sd, &srcSrv));

                    D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
                    ud.Format = DXGI_FORMAT_R16G16B16A16_UNORM;
                    ud.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
                    ud.Texture2D.MipSlice = lvl;
                    ComPtr<ID3D11UnorderedAccessView> dstUav;
                    CheckHr(device_->CreateUnorderedAccessView(mipTex.Get(), &ud, &dstUav));

                    // Pass 1 (Horizontal): srcMip[lvl-1] (curW x curH) -> tmpTex (nextW x curH)
                    {
                        D3D11_MAPPED_SUBRESOURCE m{};
                        CheckHr(context_->Map(mipCb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
                        MipBuildCB cb{curW, curH, nextW, curH, baseMode, wrapMode, 0u, 0u};
                        std::memcpy(m.pData, &cb, sizeof(cb));
                        context_->Unmap(mipCb_.Get(), 0);

                        ID3D11ShaderResourceView* srvs[] = {srcSrv.Get()};
                        ID3D11UnorderedAccessView* uavs[] = {tmpUav.Get()};
                        context_->CSSetShader(downsampleMipHShader_.Get(), nullptr, 0);
                        context_->CSSetShaderResources(0, 1, srvs);
                        context_->CSSetUnorderedAccessViews(0, 1, uavs, nullptr);
                        context_->Dispatch((nextW + 7u) / 8u, (curH + 7u) / 8u, 1u);
                        context_->CSSetUnorderedAccessViews(0, 1, nullUav, nullptr);
                        context_->CSSetShaderResources(0, 1, nullSrvs);
                    }

                    // Pass 2 (Vertical): tmpTex (nextW x curH) -> dstMip[lvl] (nextW x nextH)
                    {
                        D3D11_MAPPED_SUBRESOURCE m{};
                        CheckHr(context_->Map(mipCb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
                        MipBuildCB cb{nextW, curH, nextW, nextH, baseMode, wrapMode, 0u, 0u};
                        std::memcpy(m.pData, &cb, sizeof(cb));
                        context_->Unmap(mipCb_.Get(), 0);

                        ID3D11ShaderResourceView* srvs[] = {tmpSrv.Get()};
                        ID3D11UnorderedAccessView* uavs[] = {dstUav.Get()};
                        context_->CSSetShader(downsampleMipVShader_.Get(), nullptr, 0);
                        context_->CSSetShaderResources(0, 1, srvs);
                        context_->CSSetUnorderedAccessViews(0, 1, uavs, nullptr);
                        context_->Dispatch((nextW + 7u) / 8u, (nextH + 7u) / 8u, 1u);
                        context_->CSSetUnorderedAccessViews(0, 1, nullUav, nullptr);
                        context_->CSSetShaderResources(0, 1, nullSrvs);
                    }

                    curW = nextW;
                    curH = nextH;
                }
            }

            D3D11_SHADER_RESOURCE_VIEW_DESC fullSd{};
            fullSd.Format = DXGI_FORMAT_R16G16B16A16_UNORM;
            fullSd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            fullSd.Texture2D.MostDetailedMip = 0;
            fullSd.Texture2D.MipLevels = levels;
            ComPtr<ID3D11ShaderResourceView> fullSrv;
            CheckHr(device_->CreateShaderResourceView(mipTex.Get(), &fullSd, &fullSrv));

            slot.mipTex = std::move(mipTex);
            slot.mipSrv = std::move(fullSrv);
            slot.mipTipMode = baseMode;
            slot.mipReady = true;
            ++buildCounter;
            return true;
        } catch (...) {
            slot.mipTex.Reset();
            slot.mipSrv.Reset();
            slot.mipTipMode = UINT32_MAX;
            slot.mipReady = false;
            return false;
        }
    }

    bool EnsureTipSlotMipmap(size_t slotIdx, uint32_t tipMode) noexcept {
        if (slotIdx >= tipCache_.size()) return false;
        const uint32_t minDim = (tipSamplingMode_ == TipSamplingMode::CrispPS) ? 16u : 256u;
        return EnsureMipPyramid(tipCache_[slotIdx], minDim, tipMode & 3u, /*wrapMode=*/0u, stats_.tipMipBuilds);
    }

    bool EnsureActiveTipMipmap(uint32_t tipMode) noexcept {
        return EnsureTipSlotMipmap(activeTipSlot_, tipMode);
    }

    // Phase 8B: Wrap-seamless Lanczos-3 Mipmap pyramid for Paper Texture anti-aliasing in CrispPS Mode 2!
    bool EnsureActivePaperMipmap() noexcept {
        return EnsureMipPyramid(paperCache_[activePaperSlot_], 16u, /*baseMode=*/1u, /*wrapMode=*/1u, stats_.paperMipBuilds);
    }

    void EvictLruBatch(uint32_t wantCount, const std::vector<uint8_t>& protectedMask) {
        if (!wantCount) return;
        const uint32_t n = pool_->CollectLruVictimsExcluding(wantCount, protectedMask, evictAllScratch_, evictDirtyScratch_);
        if (n == 0) return;
        if (!evictDirtyScratch_.empty()) {
            FlushSlotList(evictDirtyScratch_);
            pool_->MutableStats().dirtyEvictionFlushes += evictDirtyScratch_.size();
        }
        for (uint32_t idx : evictAllScratch_) {
            RecordDrainedSlot(pool_->Slot(idx));
            pool_->EvictSlot(idx);
            ++pool_->MutableStats().lruEvictions;
        }
        ++pool_->MutableStats().lruBatchEvictions;
    }

    void CreateBuffers() {
        // 1. Unified VRAM Tile Pool (RWStructuredBuffer<uint2> + SRV for Phase 14 GPU StrokeToLayer)
        {
            D3D11_BUFFER_DESC d{};
            d.ByteWidth = static_cast<UINT>(pool_->TotalPoolBytes());
            d.Usage = D3D11_USAGE_DEFAULT;
            d.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
            d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            d.StructureByteStride = sizeof(Pixel);
            CheckHr(device_->CreateBuffer(&d, nullptr, &tilePoolBuf_));
            CheckHr(device_->CreateUnorderedAccessView(tilePoolBuf_.Get(), nullptr, &tilePoolUav_));
            CheckHr(device_->CreateShaderResourceView(tilePoolBuf_.Get(), nullptr, &tilePoolSrv_));
        }
        // 2. Ping-Pong Double-Buffered Staging Readback Buffers (overlaps GPU DMA with CPU unpack!)
        {
            const uint32_t batchCap = budget_.readbackBatchTiles ? budget_.readbackBatchTiles : 64u;
            const uint32_t totalBatch = (std::min)(pool_->MaxSlots(), batchCap);
            readbackCapacityTiles_ = (totalBatch <= 32u) ? (std::max)(1u, totalBatch) : ((totalBatch + 1u) / 2u);
            D3D11_BUFFER_DESC d{};
            d.ByteWidth = static_cast<UINT>(uint64_t(readbackCapacityTiles_) * pool_->SlotStridePixels() * sizeof(Pixel));
            d.Usage = D3D11_USAGE_STAGING;
            d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            CheckHr(device_->CreateBuffer(&d, nullptr, &readbackBuf_[0]));
            CheckHr(device_->CreateBuffer(&d, nullptr, &readbackBuf_[1]));
        }
        // 3. Dynamic Row Ring SRV Buffer (Mode A)
        {
            D3D11_BUFFER_DESC d{};
            d.ByteWidth = kRowRingCapacity * sizeof(Row);
            d.Usage = D3D11_USAGE_DYNAMIC;
            d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            d.StructureByteStride = sizeof(Row);
            CheckHr(device_->CreateBuffer(&d, nullptr, &rowRingBuf_));
            CheckHr(device_->CreateShaderResourceView(rowRingBuf_.Get(), nullptr, &rowRingSrv_));
        }
        // 4. Dynamic Tile-Grid Ring SRV Buffer (Mode B — 32B TileGridCell per cell)
        {
            D3D11_BUFFER_DESC d{};
            d.ByteWidth = kTileMapRingCapacity * sizeof(TileGridCell);
            d.Usage = D3D11_USAGE_DYNAMIC;
            d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            d.StructureByteStride = sizeof(TileGridCell);
            CheckHr(device_->CreateBuffer(&d, nullptr, &tileMapRingBuf_));
            CheckHr(device_->CreateShaderResourceView(tileMapRingBuf_.Get(), nullptr, &tileMapRingSrv_));
        }
        // 5. Dynamic Constant Buffers
        auto makeCb = [&](UINT bytes, ComPtr<ID3D11Buffer>& out) {
            D3D11_BUFFER_DESC d{};
            d.ByteWidth = (bytes + 15u) & ~15u;
            d.Usage = D3D11_USAGE_DYNAMIC;
            d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            CheckHr(device_->CreateBuffer(&d, nullptr, &out));
        };
        makeCb(sizeof(ClearTileCB), clearCb_);
        makeCb(sizeof(RowDispatchCB), rowCb_);
        makeCb(sizeof(Dab2DDesc), dabCb_);
        makeCb(sizeof(MipBuildCB), mipCb_);
        makeCb(sizeof(ColorMixTipUpdateCB), colorMixTipUpdateCb_);
        // 6. 1-word Dummy Mask SRV (bound to t3 when no 1-bit selection/clipping mask is active)
        {
            const uint32_t zeroWord = 0u;
            D3D11_BUFFER_DESC d{};
            d.ByteWidth = sizeof(uint32_t);
            d.Usage = D3D11_USAGE_IMMUTABLE;
            d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            d.StructureByteStride = sizeof(uint32_t);
            D3D11_SUBRESOURCE_DATA init{&zeroWord, 0, 0};
            CheckHr(device_->CreateBuffer(&d, &init, &dummyMaskBuf_));
            CheckHr(device_->CreateShaderResourceView(dummyMaskBuf_.Get(), nullptr, &dummyMaskSrv_));
        }
        // 7. ColorMix bristle-carry VRAM brush-tip state buffer (3 x uint4 = 48 B) & sample cells ring (256 x 48 B)
        {
            const uint32_t zeroState[12] = {};
            D3D11_BUFFER_DESC d{};
            d.ByteWidth = sizeof(zeroState);
            d.Usage = D3D11_USAGE_DEFAULT;
            d.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
            d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            d.StructureByteStride = 16u;
            D3D11_SUBRESOURCE_DATA init{zeroState, 0, 0};
            CheckHr(device_->CreateBuffer(&d, &init, &colorMixTipStateBuf_));
            CheckHr(device_->CreateShaderResourceView(colorMixTipStateBuf_.Get(), nullptr, &colorMixTipStateSrv_));
            CheckHr(device_->CreateUnorderedAccessView(colorMixTipStateBuf_.Get(), nullptr, &colorMixTipStateUav_));
        }
        {
            D3D11_BUFFER_DESC d{};
            d.ByteWidth = kMaxColorMixSampleCells * sizeof(ColorMixSampleCell);
            d.Usage = D3D11_USAGE_DYNAMIC;
            d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            d.StructureByteStride = sizeof(ColorMixSampleCell);
            CheckHr(device_->CreateBuffer(&d, nullptr, &colorMixSampleCellsBuf_));
            CheckHr(device_->CreateShaderResourceView(colorMixSampleCellsBuf_.Get(), nullptr, &colorMixSampleCellsSrv_));
        }
    }

    void UploadStructuredU32(CachedTex& slot, uint64_t id, const std::vector<uint32_t>& values) {
        if (slot.capacity < values.size()) {
            size_t cap = 256;
            while (cap < values.size()) cap *= 2;
            D3D11_BUFFER_DESC d{};
            d.ByteWidth = static_cast<UINT>(cap * sizeof(uint32_t));
            d.Usage = D3D11_USAGE_DEFAULT;
            d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            d.StructureByteStride = sizeof(uint32_t);
            ComPtr<ID3D11Buffer> buf;
            ComPtr<ID3D11ShaderResourceView> srv;
            CheckHr(device_->CreateBuffer(&d, nullptr, &buf));
            CheckHr(device_->CreateShaderResourceView(buf.Get(), nullptr, &srv));
            slot.buf = std::move(buf);
            slot.srv = std::move(srv);
            slot.capacity = cap;
        }
        D3D11_BOX box{0, 0, 0, static_cast<UINT>(values.size() * sizeof(uint32_t)), 1, 1};
        context_->UpdateSubresource(slot.buf.Get(), 0, &box, values.data(), 0, 0);
        slot.id = id;
        slot.count = values.size();
        slot.lastUse = ++texClock_;
        boundPipeline_ = BoundPipeline::None;
        boundTipSrv_ = nullptr;
        boundExtraTipSrvs_.fill(nullptr);
        boundPaperSrv_ = nullptr;
        boundPaperMipSrv_ = nullptr;
        boundMaskSrv_ = nullptr;
        boundWetM2ResSrv_ = nullptr;
    }

    template <class EvictFn>
    int32_t AcquireOrUploadTile(const TileKey& key, const HostTileView& host,
                                bool& outWasMiss, EvictFn&& onEvictDirty) {
        const int32_t slotIdx = pool_->Acquire(key, host, outWasMiss, onEvictDirty);
        if (slotIdx < 0 || !outWasMiss) return slotIdx;

        const auto t0 = std::chrono::steady_clock::now();
        const uint32_t uSlot = static_cast<uint32_t>(slotIdx);
        const uint32_t tilePixels = key.width * key.height;
        const uint32_t slotBasePixel = static_cast<uint32_t>(uint64_t(uSlot) * pool_->SlotStridePixels());

        const bool isBlank = PackHostTileToPixels(host, key.width, key.height, uploadScratch_);
        if (isBlank) {
            pool_->Slot(uSlot).uploadedFromBlank = true;
            ++pool_->MutableStats().blankFastInits;
            DispatchClearTile(slotBasePixel, tilePixels);
        } else {
            const UINT byteOffset = static_cast<UINT>(uint64_t(slotBasePixel) * sizeof(Pixel));
            const UINT byteSize = static_cast<UINT>(uint64_t(tilePixels) * sizeof(Pixel));
            D3D11_BOX dstBox{byteOffset, 0, 0, byteOffset + byteSize, 1, 1};
            context_->UpdateSubresource(tilePoolBuf_.Get(), 0, &dstBox, uploadScratch_.data(), 0, 0);
            ++pool_->MutableStats().nonBlankUploads;
            pool_->MutableStats().uploadBytes += byteSize;
        }
        stats_.totalUploadUs += ElapsedUs(t0);
        return slotIdx;
    }

    void DispatchColorMixTipUpdateCells(const ColorMixTipUpdateJob& job) {
        const uint32_t cellCount = static_cast<uint32_t>(colorMixSampleCellsScratch_.size());
        if (cellCount > 0u) {
            D3D11_MAPPED_SUBRESOURCE m{};
            CheckHr(context_->Map(colorMixSampleCellsBuf_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
            std::memcpy(m.pData, colorMixSampleCellsScratch_.data(), size_t(cellCount) * sizeof(ColorMixSampleCell));
            context_->Unmap(colorMixSampleCellsBuf_.Get(), 0);
        }
        {
            D3D11_MAPPED_SUBRESOURCE m{};
            CheckHr(context_->Map(colorMixTipUpdateCb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
            ColorMixTipUpdateCB cb{};
            cb.clipX = job.clipX;
            cb.clipY = job.clipY;
            cb.width = job.width;
            cb.height = job.height;
            cb.cellCount = cellCount;
            cb.slotStridePixels = static_cast<uint32_t>(pool_->SlotStridePixels());
            cb.underlayStridePixels = underlayPool_ ? static_cast<uint32_t>(underlayPool_->SlotStridePixels()) : 0u;
            cb.mode = job.mode;
            cb.fgColorBgr = job.fgColorBgr & 0x00FFFFFFu;
            cb.resetState = job.resetState;
            cb.hasBaseLayer = (activeStrokeBaseImg_ != 0u) ? 1u : 0u;
            cb.strokeOpacity15 = job.strokeOpacity15;
            cb.blending = job.blending;
            cb.dilution = job.dilution;
            cb.persistence = job.persistence;
            cb.steps = job.steps;
            cb.epochTag = job.epochTag;
            cb.tipFlags = job.tipFlags;
            cb.pressure = job.pressure;
            cb.minPressure = job.minPressure;
            cb.maxAlpha = job.maxAlpha;
            cb.tipW = job.tipW;
            cb.tipH = job.tipH;
            cb.tipClampBits = job.tipClampBits;
            cb.tipRefX = job.tipRefX;
            cb.tipRefY = job.tipRefY;
            cb.tipOrigin0X = job.tipOrigin0X;
            cb.tipOrigin0Y = job.tipOrigin0Y;
            cb.tipStepX0 = job.tipStepX0;
            cb.tipStepY0 = job.tipStepY0;
            cb.tipRowStepX0 = job.tipRowStepX0;
            cb.tipRowStepY0 = job.tipRowStepY0;
            std::memcpy(m.pData, &cb, sizeof(cb));
            context_->Unmap(colorMixTipUpdateCb_.Get(), 0);
        }
        if (activeStrokeBaseImg_ != 0u) {
            colorMixTipHadBase_ = true;
        }
        // Strictly unbind tilePoolUav_ (u0) AND colorMixTipStateSrv_ (t14) before binding them in reversed roles!
        UnbindUavs();
        ID3D11ShaderResourceView* nullT14 = nullptr;
        context_->CSSetShaderResources(14, 1, &nullT14);

        ID3D11Buffer* cbs[] = {colorMixTipUpdateCb_.Get()};
        ID3D11ShaderResourceView* tipTexSrv =
            ((job.tipFlags & 256u) != 0u && tipCache_[activeTipSlot_].srv)
            ? tipCache_[activeTipSlot_].srv.Get()
            : nullptr;
        ID3D11ShaderResourceView* srvs[4] = {
            tilePoolSrv_.Get(),
            underlayPoolSrv_ ? underlayPoolSrv_.Get() : dummyMaskSrv_.Get(),
            colorMixSampleCellsSrv_.Get(),
            tipTexSrv
        };
        ID3D11UnorderedAccessView* uavs[2] = {colorMixTipStateUav_.Get(), nullptr};
        context_->CSSetShader(updateColorMixTipShader_.Get(), nullptr, 0);
        context_->CSSetConstantBuffers(0, 1, cbs);
        context_->CSSetShaderResources(0, 4, srvs);
        context_->CSSetUnorderedAccessViews(0, 2, uavs, nullptr);
        boundPipeline_ = BoundPipeline::None;
        boundUav_ = BoundUavMode::None;

        context_->Dispatch(1u, 1u, 1u);

        ID3D11UnorderedAccessView* nullUavs[2] = {nullptr, nullptr};
        ID3D11ShaderResourceView* nullSrvs[4] = {nullptr, nullptr, nullptr, nullptr};
        context_->CSSetUnorderedAccessViews(0, 2, nullUavs, nullptr);
        context_->CSSetShaderResources(0, 4, nullSrvs);
    }

    void DispatchClearTile(uint32_t slotBasePixel, uint32_t pixelCount) {
        D3D11_MAPPED_SUBRESOURCE m{};
        CheckHr(context_->Map(clearCb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
        ClearTileCB cb{slotBasePixel, pixelCount, 0u, 0u};
        std::memcpy(m.pData, &cb, sizeof(cb));
        context_->Unmap(clearCb_.Get(), 0);

        ID3D11Buffer* cbs[] = {clearCb_.Get()};
        if (boundPipeline_ != BoundPipeline::Clear) {
            context_->CSSetShader(clearShader_.Get(), nullptr, 0);
            context_->CSSetConstantBuffers(0, 1, cbs);
            boundPipeline_ = BoundPipeline::Clear;
        }
        BindUav(BoundUavMode::Tile8);
        context_->Dispatch((pixelCount + 255u) / 256u, 1u, 1u);
        ++stats_.gpuClearDispatches;
    }

    void DispatchPendingRows(uint32_t maxRowWidth, uint64_t batchPixels, const MaskDispatchParams& mask,
                             uint32_t colorMixFlags = 0u, uint32_t colorMixFgColorBgr = 0u,
                             uint32_t colorMixSelfMixGainQ15 = 32768u, uint32_t colorMixPad = 0u) {
        const auto t0 = std::chrono::steady_clock::now();
        const uint32_t count = static_cast<uint32_t>(pendingRows_.size());
        bool discard = false;
        if (rowRingCursor_ + count > kRowRingCapacity) {
            rowRingCursor_ = 0;
            discard = true;
            ++stats_.ringDiscards;
        }
        const uint32_t startRow = rowRingCursor_;
        {
            D3D11_MAPPED_SUBRESOURCE m{};
            CheckHr(context_->Map(rowRingBuf_.Get(), 0,
                                  discard ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE, 0, &m));
            std::memcpy(static_cast<Row*>(m.pData) + startRow, pendingRows_.data(), size_t(count) * sizeof(Row));
            context_->Unmap(rowRingBuf_.Get(), 0);
        }
        rowRingCursor_ += count;

        {
            D3D11_MAPPED_SUBRESOURCE m{};
            CheckHr(context_->Map(rowCb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
            RowDispatchCB cb{};
            cb.rowOffset = startRow;
            cb.rowCount = count;
            cb.maskEnabled = (mask.enabled && maskActive_ && maskCache_.srv) ? 1u : 0u;
            cb.maskStrideWords = mask.strideWords;
            cb.maskBaseX = mask.baseX;
            cb.maskBaseY = mask.baseY;
            cb.maskWidthPx = mask.widthPx;
            cb.maskHeightPx = mask.heightPx;
            cb.colorMixFlags = colorMixFlags;
            cb.colorMixFgColorBgr = colorMixFgColorBgr;
            cb.colorMixSelfMixGainQ15 = colorMixSelfMixGainQ15;
            cb.colorMixPad = colorMixPad;
            std::memcpy(m.pData, &cb, sizeof(cb));
            context_->Unmap(rowCb_.Get(), 0);
        }

        ID3D11ShaderResourceView* tipSrv = tipCache_[activeTipSlot_].srv.Get();
        ID3D11ShaderResourceView* paperSrv = paperCache_[activePaperSlot_].srv.Get();
        ID3D11ShaderResourceView* maskSrv = (mask.enabled && maskActive_ && maskCache_.srv) ? maskCache_.srv.Get() : dummyMaskSrv_.Get();
        if (boundPipeline_ != BoundPipeline::Rows || boundTipSrv_ != tipSrv || boundPaperSrv_ != paperSrv || boundMaskSrv_ != maskSrv) {
            ID3D11Buffer* cbs[] = {rowCb_.Get()};
            ID3D11ShaderResourceView* srvs[] = {tipSrv, paperSrv, rowRingSrv_.Get(), maskSrv};
            ID3D11ShaderResourceView* tipStateSrv = colorMixTipStateSrv_.Get();
            context_->CSSetShader(rowsShader_.Get(), nullptr, 0);
            context_->CSSetConstantBuffers(0, 1, cbs);
            context_->CSSetShaderResources(0, 4, srvs);
            context_->CSSetShaderResources(14, 1, &tipStateSrv);
            boundPipeline_ = BoundPipeline::Rows;
            boundTipSrv_ = tipSrv;
            boundPaperSrv_ = paperSrv;
            boundMaskSrv_ = maskSrv;
        }
        BindUav(BoundUavMode::Tile8);
        context_->Dispatch((maxRowWidth + 63u) / 64u, count, 1u);

        ++stats_.dabRowDispatches;
        stats_.rowsDispatched += count;
        stats_.pixelsDispatched += batchPixels;
        stats_.totalDispatchSubmitUs += ElapsedUs(t0);
    }

    void DispatchDab2D(Dab2DDesc desc, const std::vector<TileGridCell>& tileCells, bool allowMip = true) {
        const auto t0 = std::chrono::steady_clock::now();
        const uint32_t mapCount = static_cast<uint32_t>(tileCells.size());
        bool discard = false;
        if (tileMapRingCursor_ + mapCount > kTileMapRingCapacity) {
            tileMapRingCursor_ = 0;
            discard = true;
            ++stats_.ringDiscards;
        }
        const uint32_t mapOffset = tileMapRingCursor_;
        {
            D3D11_MAPPED_SUBRESOURCE m{};
            CheckHr(context_->Map(tileMapRingBuf_.Get(), 0,
                                  discard ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE, 0, &m));
            std::memcpy(static_cast<TileGridCell*>(m.pData) + mapOffset, tileCells.data(), size_t(mapCount) * sizeof(TileGridCell));
            context_->Unmap(tileMapRingBuf_.Get(), 0);
        }
        tileMapRingCursor_ += mapCount;
        desc.tileMapOffset = mapOffset;
        if (desc.maskEnabled && (!maskActive_ || !maskCache_.srv)) {
            desc.maskEnabled = 0u;
        }

        // Phase 2.4 / Phase 5 / Phase 8B optional Mipmap / CrispPS + Paper Mipmap (default Exact is 100% 0-LSB!).
        const bool useMip = allowMip && ShouldUseMipmapForDab2D(desc) && EnsureActiveTipMipmap(desc.tipMode);
        bool usePaperMip = false;
        if (useMip && tipSamplingMode_ == TipSamplingMode::CrispPS) {
            desc.tipMode = (desc.tipMode & 3u) | 0x100u;
            if (desc.textured != 0u && EnsureActivePaperMipmap()) {
                desc.tipMode |= 0x200u;
                usePaperMip = true;
            }
        }

        {
            D3D11_MAPPED_SUBRESOURCE m{};
            CheckHr(context_->Map(dabCb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
            std::memcpy(m.pData, &desc, sizeof(desc));
            context_->Unmap(dabCb_.Get(), 0);
        }

        ID3D11ShaderResourceView* tipSrv = useMip
            ? tipCache_[activeTipSlot_].mipSrv.Get()
            : tipCache_[activeTipSlot_].srv.Get();
        ID3D11ShaderResourceView* paperSrv = paperCache_[activePaperSlot_].srv.Get();
        ID3D11ShaderResourceView* paperMipSrv = (usePaperMip && paperCache_[activePaperSlot_].mipSrv)
            ? paperCache_[activePaperSlot_].mipSrv.Get()
            : tipSrv;
        ID3D11ShaderResourceView* maskSrv = (desc.maskEnabled && maskActive_ && maskCache_.srv) ? maskCache_.srv.Get() : dummyMaskSrv_.Get();
        const BoundPipeline wantPipe = useMip ? BoundPipeline::Dab2DMip : BoundPipeline::Dab2D;
        if (boundPipeline_ != wantPipe || boundTipSrv_ != tipSrv || boundPaperSrv_ != paperSrv ||
            (useMip && boundPaperMipSrv_ != paperMipSrv) || boundMaskSrv_ != maskSrv) {
            ID3D11Buffer* cbs[] = {dabCb_.Get()};
            ID3D11ShaderResourceView* srvs[] = {tipSrv, paperSrv, tileMapRingSrv_.Get(), maskSrv};
            ID3D11ShaderResourceView* tipStateSrv = colorMixTipStateSrv_.Get();
            context_->CSSetShader(useMip ? dab2DMipShader_.Get() : dab2DShader_.Get(), nullptr, 0);
            context_->CSSetConstantBuffers(0, 1, cbs);
            context_->CSSetShaderResources(0, 4, srvs);
            context_->CSSetShaderResources(14, 1, &tipStateSrv);
            if (useMip) {
                context_->CSSetShaderResources(6, 1, &paperMipSrv);
                ID3D11SamplerState* samps[] = {linearClampSampler_.Get(), linearWrapSampler_.Get()};
                context_->CSSetSamplers(0, 2, samps);
            }
            boundPipeline_ = wantPipe;
            boundTipSrv_ = tipSrv;
            boundPaperSrv_ = paperSrv;
            boundPaperMipSrv_ = useMip ? paperMipSrv : nullptr;
            boundMaskSrv_ = maskSrv;
        }
        BindUav(BoundUavMode::Tile8);
        context_->Dispatch((desc.width + 7u) / 8u, (desc.height + 7u) / 8u, 1u);

        ++stats_.dab2DDispatches;
        if (useMip) ++stats_.dab2DMipDispatches;
        stats_.pixelsDispatched += uint64_t(desc.width) * uint64_t(desc.height);
        stats_.totalDispatchSubmitUs += ElapsedUs(t0);
    }

    void FlushSingleSlot(uint32_t slotIdx) {
        singleSlotTmp_[0] = slotIdx;
        FlushSlotList(singleSlotTmp_.data(), 1);
    }

    void FlushSlotList(const std::vector<uint32_t>& indices) {
        if (!indices.empty()) FlushSlotList(indices.data(), indices.size());
    }

    // Ping-Pong Double-Buffered Staging Readback: overlaps GPU DMA for chunk c+1 into
    // readbackBuf_[(c+1)&1] WHILE CPU unpacks chunk c from readbackBuf_[c&1] into CSP RAM!
    // Phase 7A-1: Adaptive chunk sizing activates real Ping-Pong overlap on medium/large
    // B1 flushes (12..128 tiles, e.g. size > 600 brushes) instead of waiting on 1 giant chunk!
    void FlushSlotList(const uint32_t* indices, size_t count) {
        if (!indices || !count) return;
        const auto t0 = std::chrono::steady_clock::now();
        const uint64_t slotStrideBytes = pool_->SlotStridePixels() * sizeof(Pixel);

        // Unbind UAV before copy-out so driver has zero resource-state hazards.
        UnbindUavs();

        const size_t maxChunk = static_cast<size_t>(readbackCapacityTiles_);
        size_t chunkLimit = maxChunk;
        const size_t ppThresh = static_cast<size_t>(pingPongThresholdTiles_ >= 6u ? pingPongThresholdTiles_ : 12u);
        if (count >= ppThresh && maxChunk >= 8) {
            if (count < ppThresh * 2u) {
                chunkLimit = (std::min)(maxChunk, (count + 1) / 2);
            } else if (count < ppThresh * 4u) {
                chunkLimit = (std::min)(maxChunk, (count + 2) / 3);
            } else {
                chunkLimit = (std::min)(maxChunk, std::clamp<size_t>((count + 3) / 4, 12, 32));
            }
        }

        auto enqueueChunk = [&](size_t startPos, int bufIdx, uint64_t& outBytes) -> size_t {
            const size_t chunk = (std::min)(chunkLimit, count - startPos);
            uint64_t stagingByteCursor = 0;
            auto& metaList = chunkMeta_[bufIdx];
            metaList.clear();
            metaList.reserve(chunk);

            for (size_t i = 0; i < chunk; ++i) {
                const uint32_t slotIdx = indices[startPos + i];
                const TileSlot& s = pool_->Slot(slotIdx);
                if (!s.occupied || !s.dirty) continue;
                const int32_t y0 = s.dirtyRect.valid ? (std::max)(0, s.dirtyRect.minY) : 0;
                const int32_t y1 = s.dirtyRect.valid ? (std::min)(int32_t(s.key.height), s.dirtyRect.maxY) : int32_t(s.key.height);
                if (y1 <= y0) {
                    RecordDrainedSlot(s);
                    pool_->MarkClean(slotIdx);
                    continue;
                }
                const uint32_t rowStrideBytes = s.key.width * static_cast<uint32_t>(sizeof(Pixel));
                const uint32_t bandBytes = static_cast<uint32_t>(y1 - y0) * rowStrideBytes;
                const UINT srcByteStart = static_cast<UINT>(uint64_t(slotIdx) * slotStrideBytes + uint64_t(y0) * rowStrideBytes);
                D3D11_BOX srcBox{srcByteStart, 0, 0, srcByteStart + bandBytes, 1, 1};
                context_->CopySubresourceRegion(readbackBuf_[bufIdx].Get(), 0,
                                                static_cast<UINT>(stagingByteCursor), 0, 0,
                                                tilePoolBuf_.Get(), 0, &srcBox);
                metaList.push_back({slotIdx, y0, stagingByteCursor, bandBytes});
                stagingByteCursor += bandBytes;
            }
            outBytes = stagingByteCursor;
            return chunk;
        };

        bool anyConsumed = false;
        auto consumeChunk = [&](int bufIdx, uint64_t bytes) {
            const auto& metaList = chunkMeta_[bufIdx];
            if (metaList.empty()) return;
            D3D11_MAPPED_SUBRESOURCE mapped{};
            CheckHr(context_->Map(readbackBuf_[bufIdx].Get(), 0, D3D11_MAP_READ, 0, &mapped));
            const auto* baseBytes = static_cast<const uint8_t*>(mapped.pData);
            for (const auto& meta : metaList) {
                TileSlot& s = pool_->Slot(meta.slotIdx);
                const auto* bandPixels = reinterpret_cast<const Pixel*>(baseBytes + meta.stagingOffset);
                UnpackRowBandToHostTile(bandPixels, meta.bandY0, s.key.width, s.key.height, s.dirtyRect, s.host);
                RecordDrainedSlot(s);
                pool_->MarkClean(meta.slotIdx);
            }
            context_->Unmap(readbackBuf_[bufIdx].Get(), 0);

            stats_.gpuTilesReadBack += metaList.size();
            pool_->MutableStats().flushedTiles += metaList.size();
            pool_->MutableStats().readbackBytes += bytes;
            anyConsumed = true;
        };

        size_t pos = 0;
        int curBuf = 0;
        uint64_t curBytes = 0;
        bool hasCur = false;

        // Prime first non-empty chunk into readbackBuf_[0]
        while (pos < count && !hasCur) {
            pos += enqueueChunk(pos, curBuf, curBytes);
            if (!chunkMeta_[curBuf].empty()) {
                context_->Flush();
                hasCur = true;
            }
        }

        while (hasCur) {
            int nextBuf = curBuf ^ 1;
            uint64_t nextBytes = 0;
            bool hasNext = false;
            // Enqueue next chunk into alternate buffer BEFORE blocking on Map(curBuf) -> GPU DMA overlaps CPU unpack!
            while (pos < count && !hasNext) {
                pos += enqueueChunk(pos, nextBuf, nextBytes);
                if (!chunkMeta_[nextBuf].empty()) {
                    context_->Flush();
                    hasNext = true;
                    ++stats_.pingPongOverlaps;
                }
            }
            consumeChunk(curBuf, curBytes);
            curBuf = nextBuf;
            curBytes = nextBytes;
            hasCur = hasNext;
        }
        if (anyConsumed) {
            ++stats_.gpuSyncFlushes;
            ++pool_->MutableStats().batchedFlushes;
        }

        stats_.totalReadbackSyncUs += ElapsedUs(t0);
    }

    void BindUav(BoundUavMode mode) noexcept {
        if (boundUav_ == mode) return;
        ID3D11UnorderedAccessView* uavs[2] = {nullptr, nullptr};
        if (mode == BoundUavMode::Tile8) {
            uavs[0] = tilePoolUav_.Get();
        } else if (mode == BoundUavMode::WetClear) {
            uavs[0] = wetPoolUav_.Get();
        } else if (mode == BoundUavMode::WetM3) {
            uavs[0] = wetPoolUav_.Get();
            uavs[1] = samplerAccumUav_.Get();
        }
        context_->CSSetUnorderedAccessViews(0, 2, uavs, nullptr);
        boundUav_ = mode;
    }

    void UnbindUavs() noexcept {
        BindUav(BoundUavMode::None);
    }

    // Lazily compile Mode M3 shaders and allocate 16-bit WetMix VRAM pool + 768 KB perceptual LUT
    // + 40-byte sampler reduction buffer. Zero VRAM overhead when only 8-bit brushes are used!
    void EnsureWetPoolInitialized() {
        if (wetPool_ && wetPoolBuf_ && wetPoolUav_ && wetM3Shader_ && perceptualLutSrv_ && perceptualLut16Srv_) return;

        auto compile = [&](const char* src, size_t len, const char* name, ComPtr<ID3D11ComputeShader>& out) {
            CreateComputeShaderCached(src, len, name, "main", nullptr, out);
        };
        if (!wetClearShader_) {
            compile(clearWetTileShaderText, sizeof(clearWetTileShaderText) - 1, "VramClearWetTile", wetClearShader_);
        }
        if (!wetM3Shader_) {
            std::string m3Src;
            m3Src.reserve((sizeof(paperTexHlslHelper) - 1) +
                          (sizeof(naturalMediaHlslHelpers) - 1) +
                          (sizeof(accumulateWetM3ShaderPart1) - 1) +
                          (sizeof(accumulateWetM3ShaderPart2) - 1) + 2);
            m3Src.append(paperTexHlslHelper, sizeof(paperTexHlslHelper) - 1);
            m3Src.push_back('\n');
            m3Src.append(naturalMediaHlslHelpers, sizeof(naturalMediaHlslHelpers) - 1);
            m3Src.append(accumulateWetM3ShaderPart1, sizeof(accumulateWetM3ShaderPart1) - 1);
            m3Src.append(accumulateWetM3ShaderPart2, sizeof(accumulateWetM3ShaderPart2) - 1);
            compile(m3Src.data(), m3Src.size(), "VramAccWetM3", wetM3Shader_);
        }

        if (!wetCb_) {
            D3D11_BUFFER_DESC d{};
            d.ByteWidth = (static_cast<UINT>(sizeof(DabWetM3Desc)) + 15u) & ~15u;
            d.Usage = D3D11_USAGE_DYNAMIC;
            d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            CheckHr(device_->CreateBuffer(&d, nullptr, &wetCb_));
        }

        if (!samplerAccumBuf_ || !samplerAccumUav_ || !samplerReadbackBuf_) {
            D3D11_BUFFER_DESC d{};
            d.ByteWidth = 10u * sizeof(uint32_t);
            d.Usage = D3D11_USAGE_DEFAULT;
            d.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
            d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            d.StructureByteStride = sizeof(uint32_t);
            CheckHr(device_->CreateBuffer(&d, nullptr, &samplerAccumBuf_));
            CheckHr(device_->CreateUnorderedAccessView(samplerAccumBuf_.Get(), nullptr, &samplerAccumUav_));

            D3D11_BUFFER_DESC sd{};
            sd.ByteWidth = 10u * sizeof(uint32_t);
            sd.Usage = D3D11_USAGE_STAGING;
            sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            CheckHr(device_->CreateBuffer(&sd, nullptr, &samplerReadbackBuf_));
        }

        if (!perceptualLutBuf_ || !perceptualLutSrv_ || !perceptualLut16Buf_ || !perceptualLut16Srv_) {
            const auto packed = BuildPackedPerceptualGpuLuts(GetPerceptualLutTable());
            if (!perceptualLutBuf_ || !perceptualLutSrv_) {
                D3D11_BUFFER_DESC d{};
                d.ByteWidth = static_cast<UINT>(packed.size() * sizeof(uint32_t));
                d.Usage = D3D11_USAGE_IMMUTABLE;
                d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
                d.StructureByteStride = sizeof(uint32_t);
                D3D11_SUBRESOURCE_DATA init{packed.data(), 0, 0};
                CheckHr(device_->CreateBuffer(&d, &init, &perceptualLutBuf_));
                CheckHr(device_->CreateShaderResourceView(perceptualLutBuf_.Get(), nullptr, &perceptualLutSrv_));
            }
            if (!perceptualLut16Buf_ || !perceptualLut16Srv_) {
                std::vector<uint16_t> lut16(12u * 32769u, 0u);
                for (uint32_t tbl = 0u; tbl < 12u; ++tbl) {
                    for (uint32_t i = 0u; i < 32769u; ++i) {
                        const uint32_t w = packed[tbl * 16385u + (i >> 1)];
                        lut16[tbl * 32769u + i] = static_cast<uint16_t>((i & 1u) ? (w >> 16) : (w & 0xFFFFu));
                    }
                }
                D3D11_BUFFER_DESC d16{};
                d16.ByteWidth = static_cast<UINT>(lut16.size() * sizeof(uint16_t));
                d16.Usage = D3D11_USAGE_IMMUTABLE;
                d16.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                D3D11_SUBRESOURCE_DATA init16{lut16.data(), 0, 0};
                CheckHr(device_->CreateBuffer(&d16, &init16, &perceptualLut16Buf_));
                D3D11_SHADER_RESOURCE_VIEW_DESC srvd{};
                srvd.Format = DXGI_FORMAT_R16_UINT;
                srvd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
                srvd.Buffer.NumElements = static_cast<UINT>(lut16.size());
                CheckHr(device_->CreateShaderResourceView(perceptualLut16Buf_.Get(), &srvd, &perceptualLut16Srv_));
            }
        }

        const PoolConfig& baseCfg = pool_->Config();
        uint32_t wantSlots = baseCfg.autoDetectBudget
            ? (budget_.tier >= 2u ? 256u : (budget_.tier == 1u ? 192u : 64u))
            : (std::min)(baseCfg.maxSlots, 256u);
        if (wantSlots == 0u) wantSlots = 16u;

        for (;;) {
            PoolConfig wCfg{};
            wCfg.maxTileWidth = baseCfg.maxTileWidth;
            wCfg.maxTileHeight = baseCfg.maxTileHeight;
            wCfg.maxSlots = wantSlots;
            wCfg.maxVramBytes = size_t(wantSlots) * size_t(wCfg.maxTileWidth) * size_t(wCfg.maxTileHeight) * sizeof(Pixel16);
            wCfg.autoDetectBudget = false;
            auto candidatePool = std::make_unique<VramWetTilePool>(wCfg);
            try {
                D3D11_BUFFER_DESC d{};
                d.ByteWidth = static_cast<UINT>(candidatePool->TotalPoolBytes());
                d.Usage = D3D11_USAGE_DEFAULT;
                d.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
                d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
                d.StructureByteStride = sizeof(Pixel16);
                ComPtr<ID3D11Buffer> buf;
                ComPtr<ID3D11UnorderedAccessView> uav;
                ComPtr<ID3D11ShaderResourceView> srv;
                CheckHr(device_->CreateBuffer(&d, nullptr, &buf));
                CheckHr(device_->CreateUnorderedAccessView(buf.Get(), nullptr, &uav));
                CheckHr(device_->CreateShaderResourceView(buf.Get(), nullptr, &srv));

                const uint32_t rbTiles = (std::max)(1u, (std::min)(candidatePool->MaxSlots(), 16u));
                D3D11_BUFFER_DESC rd{};
                rd.ByteWidth = static_cast<UINT>(uint64_t(rbTiles) * candidatePool->SlotStridePixels() * sizeof(Pixel16));
                rd.Usage = D3D11_USAGE_STAGING;
                rd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                ComPtr<ID3D11Buffer> rb0, rb1;
                CheckHr(device_->CreateBuffer(&rd, nullptr, &rb0));
                CheckHr(device_->CreateBuffer(&rd, nullptr, &rb1));

                wetPool_ = std::move(candidatePool);
                wetPoolBuf_ = std::move(buf);
                wetPoolUav_ = std::move(uav);
                wetPoolSrv_ = std::move(srv);
                wetReadbackBuf_[0] = std::move(rb0);
                wetReadbackBuf_[1] = std::move(rb1);
                wetReadbackCapacityTiles_ = rbTiles;
                return;
            } catch (HRESULT hr) {
                if (hr == E_OUTOFMEMORY && wantSlots > 16u) {
                    wantSlots = (std::max)(16u, wantSlots / 2u);
                    continue;
                }
                throw;
            }
        }
    }

    template <class EvictFn>
    int32_t AcquireOrUploadWetTile(const TileKey& key, const WetHostTileView& host,
                                   bool& outWasMiss, EvictFn&& onEvictDirty) {
        const int32_t slotIdx = wetPool_->Acquire(key, host, outWasMiss, onEvictDirty);
        if (slotIdx < 0 || !outWasMiss) return slotIdx;

        const auto t0 = std::chrono::steady_clock::now();
        const uint32_t uSlot = static_cast<uint32_t>(slotIdx);
        const uint32_t tilePixels = key.width * key.height;
        const uint32_t slotBasePixel = static_cast<uint32_t>(uint64_t(uSlot) * wetPool_->SlotStridePixels());

        const bool isBlank = PackHostWetTileToPixels(host, key.width, key.height, wetUploadScratch_);
        if (isBlank) {
            wetPool_->Slot(uSlot).uploadedFromBlank = true;
            ++wetPool_->MutableStats().blankFastInits;
            DispatchClearWetTile(slotBasePixel, tilePixels);
        } else {
            const UINT byteOffset = static_cast<UINT>(uint64_t(slotBasePixel) * sizeof(Pixel16));
            const UINT byteSize = static_cast<UINT>(uint64_t(tilePixels) * sizeof(Pixel16));
            D3D11_BOX dstBox{byteOffset, 0, 0, byteOffset + byteSize, 1, 1};
            context_->UpdateSubresource(wetPoolBuf_.Get(), 0, &dstBox, wetUploadScratch_.data(), 0, 0);
            ++wetPool_->MutableStats().nonBlankUploads;
            wetPool_->MutableStats().uploadBytes += byteSize;
        }
        stats_.totalUploadUs += ElapsedUs(t0);
        return slotIdx;
    }

    void DispatchClearWetTile(uint32_t slotBasePixel, uint32_t pixelCount) {
        D3D11_MAPPED_SUBRESOURCE m{};
        CheckHr(context_->Map(clearCb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
        ClearTileCB cb{slotBasePixel, pixelCount, 0u, 0u};
        std::memcpy(m.pData, &cb, sizeof(cb));
        context_->Unmap(clearCb_.Get(), 0);

        ID3D11Buffer* cbs[] = {clearCb_.Get()};
        if (boundPipeline_ != BoundPipeline::WetClear) {
            context_->CSSetShader(wetClearShader_.Get(), nullptr, 0);
            context_->CSSetConstantBuffers(0, 1, cbs);
            boundPipeline_ = BoundPipeline::WetClear;
        }
        BindUav(BoundUavMode::WetClear);
        context_->Dispatch((pixelCount + 255u) / 256u, 1u, 1u);
        ++stats_.gpuClearDispatches;
    }

    void DispatchWetM3(DabWetM3Desc desc, const std::vector<TileGridCell>& tileCells) {
        const auto t0 = std::chrono::steady_clock::now();
        const uint32_t mapCount = static_cast<uint32_t>(tileCells.size());
        bool discard = false;
        if (tileMapRingCursor_ + mapCount > kTileMapRingCapacity) {
            tileMapRingCursor_ = 0;
            discard = true;
            ++stats_.ringDiscards;
        }
        const uint32_t mapOffset = tileMapRingCursor_;
        {
            D3D11_MAPPED_SUBRESOURCE m{};
            CheckHr(context_->Map(tileMapRingBuf_.Get(), 0,
                                  discard ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE, 0, &m));
            std::memcpy(static_cast<TileGridCell*>(m.pData) + mapOffset, tileCells.data(), size_t(mapCount) * sizeof(TileGridCell));
            context_->Unmap(tileMapRingBuf_.Get(), 0);
        }
        tileMapRingCursor_ += mapCount;
        desc.tileMapOffset = mapOffset;
        if (desc.maskEnabled && (!maskActive_ || !maskCache_.srv)) {
            desc.maskEnabled = 0u;
        }

        // Precompute PerceptualFwd(brushRGB) once on CPU so every GPU thread skips 1 full forward transform!
        if (desc.perceptualMode == 1u) {
            PerceptualFwdScalar(GetPerceptualLutTable(),
                                desc.brushR, desc.brushG, desc.brushB,
                                desc.perceptualBrightness,
                                desc.brushPercep0, desc.brushPercep1, desc.brushPercep2);
        }

        {
            D3D11_MAPPED_SUBRESOURCE m{};
            CheckHr(context_->Map(wetCb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
            std::memcpy(m.pData, &desc, sizeof(desc));
            context_->Unmap(wetCb_.Get(), 0);
        }

        ID3D11ShaderResourceView* tipSrv = tipCache_[activeTipSlot_].srv.Get();
        ID3D11ShaderResourceView* paperSrv = paperCache_[activePaperSlot_].srv.Get();
        ID3D11ShaderResourceView* maskSrv = (desc.maskEnabled && maskActive_ && maskCache_.srv) ? maskCache_.srv.Get() : dummyMaskSrv_.Get();
        if (boundPipeline_ != BoundPipeline::WetM3 || boundTipSrv_ != tipSrv || boundPaperSrv_ != paperSrv || boundMaskSrv_ != maskSrv) {
            ID3D11Buffer* cbs[] = {wetCb_.Get()};
            ID3D11ShaderResourceView* srvs[] = {tipSrv, paperSrv, tileMapRingSrv_.Get(), maskSrv, perceptualLutSrv_.Get()};
            context_->CSSetShader(wetM3Shader_.Get(), nullptr, 0);
            context_->CSSetConstantBuffers(0, 1, cbs);
            context_->CSSetShaderResources(0, 5, srvs);
            boundPipeline_ = BoundPipeline::WetM3;
            boundTipSrv_ = tipSrv;
            boundPaperSrv_ = paperSrv;
            boundMaskSrv_ = maskSrv;
        }
        BindUav(BoundUavMode::WetM3);
        context_->Dispatch((desc.width + 7u) / 8u, (desc.height + 7u) / 8u, 1u);

        ++stats_.wetM3Dispatches;
        ++stats_.dab2DDispatches;
        if (desc.perceptualMode == 1u || desc.samplerPerceptual == 1u) {
            ++stats_.wetM3PerceptualDispatches;
        }
        stats_.pixelsDispatched += uint64_t(desc.width) * uint64_t(desc.height);
        stats_.totalDispatchSubmitUs += ElapsedUs(t0);
    }

    // Lazily compile Mode M1 Blur/Smudge shader + CB (zero overhead if Mode M1 is unused).
    void EnsureWetM1Initialized() {
        EnsureWetPoolInitialized();
        if (wetM1Shader_ && wetM1Cb_) return;
        if (!wetM1Shader_) {
            std::string m1Src;
            m1Src.reserve((sizeof(naturalMediaHlslHelpers) - 1) +
                          (sizeof(paperTexHlslHelper) - 1) +
                          (sizeof(accumulateWetM1ShaderText) - 1) + 4);
            m1Src.append(naturalMediaHlslHelpers, sizeof(naturalMediaHlslHelpers) - 1);
            m1Src.push_back('\n');
            m1Src.append(paperTexHlslHelper, sizeof(paperTexHlslHelper) - 1);
            m1Src.push_back('\n');
            m1Src.append(accumulateWetM1ShaderText, sizeof(accumulateWetM1ShaderText) - 1);
            CreateComputeShaderCached(m1Src.data(), m1Src.size(), "VramAccWetM1", "main", nullptr, wetM1Shader_);
        }
        if (!wetM1Cb_) {
            D3D11_BUFFER_DESC d{};
            d.ByteWidth = (static_cast<UINT>(sizeof(DabWetM1Desc)) + 15u) & ~15u;
            d.Usage = D3D11_USAGE_DYNAMIC;
            d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            CheckHr(device_->CreateBuffer(&d, nullptr, &wetM1Cb_));
        }
    }

    void UploadBlurBuffer(const std::vector<uint64_t>& blurPixels) {
        if (blurBuf_.capacity < blurPixels.size()) {
            size_t cap = 4096;
            while (cap < blurPixels.size()) cap *= 2;
            D3D11_BUFFER_DESC d{};
            d.ByteWidth = static_cast<UINT>(cap * sizeof(uint64_t));
            d.Usage = D3D11_USAGE_DEFAULT;
            d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            d.StructureByteStride = sizeof(uint64_t);
            ComPtr<ID3D11Buffer> buf;
            ComPtr<ID3D11ShaderResourceView> srv;
            CheckHr(device_->CreateBuffer(&d, nullptr, &buf));
            CheckHr(device_->CreateShaderResourceView(buf.Get(), nullptr, &srv));
            blurBuf_.buf = std::move(buf);
            blurBuf_.srv = std::move(srv);
            blurBuf_.capacity = cap;
            boundPipeline_ = BoundPipeline::None;
        }
        const auto t0 = std::chrono::steady_clock::now();
        D3D11_BOX box{0, 0, 0, static_cast<UINT>(blurPixels.size() * sizeof(uint64_t)), 1, 1};
        context_->UpdateSubresource(blurBuf_.buf.Get(), 0, &box, blurPixels.data(), 0, 0);
        blurBuf_.count = blurPixels.size();
        stats_.totalUploadUs += ElapsedUs(t0);
    }

    // Lazily compile Mode M1 BlurGenCarry shader + CB (Phase 15A).
    void EnsureBlurGenCarryInitialized() {
        EnsureWetPoolInitialized();
        if (blurGenCarryShader_ && blurGenCarryCb_) return;
        if (!blurGenCarryShader_) {
            CreateComputeShaderCached(blurGenCarryShaderText, sizeof(blurGenCarryShaderText) - 1,
                                      "VramBlurGenCarry", "main", nullptr, blurGenCarryShader_);
        }
        if (!blurGenCarryCb_) {
            D3D11_BUFFER_DESC d{};
            d.ByteWidth = (static_cast<UINT>(sizeof(BlurGenCarryCB)) + 15u) & ~15u;
            d.Usage = D3D11_USAGE_DYNAMIC;
            d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            CheckHr(device_->CreateBuffer(&d, nullptr, &blurGenCarryCb_));
        }
    }

    void EnsureM1CarryCapacity(uint32_t dim) {
        const uint32_t needPx = dim * dim;
        if (m1CarryBuf_ && m1CarryCapPixels_ >= needPx) return;
        uint32_t cap = 65536u;
        while (cap < needPx) cap *= 2u;
        D3D11_BUFFER_DESC d{};
        d.ByteWidth = static_cast<UINT>(uint64_t(cap) * sizeof(uint64_t));
        d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
        d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        d.StructureByteStride = sizeof(uint64_t);
        ComPtr<ID3D11Buffer> buf;
        ComPtr<ID3D11UnorderedAccessView> uav;
        ComPtr<ID3D11ShaderResourceView> srv;
        CheckHr(device_->CreateBuffer(&d, nullptr, &buf));
        CheckHr(device_->CreateUnorderedAccessView(buf.Get(), nullptr, &uav));
        CheckHr(device_->CreateShaderResourceView(buf.Get(), nullptr, &srv));
        m1CarryBuf_ = std::move(buf);
        m1CarryUav_ = std::move(uav);
        m1CarrySrv_ = std::move(srv);
        m1CarryCapPixels_ = cap;
        boundBlurSrv_ = nullptr;
        boundPipeline_ = BoundPipeline::None;
    }

    void EnsureM1CarryReadbackCapacity(uint32_t needPx) {
        if (m1CarryReadbackBuf_ && m1CarryReadbackCapPixels_ >= needPx) return;
        uint32_t cap = 65536u;
        while (cap < needPx) cap *= 2u;
        D3D11_BUFFER_DESC d{};
        d.ByteWidth = static_cast<UINT>(uint64_t(cap) * sizeof(uint64_t));
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Buffer> rb;
        CheckHr(device_->CreateBuffer(&d, nullptr, &rb));
        m1CarryReadbackBuf_ = std::move(rb);
        m1CarryReadbackCapPixels_ = cap;
    }

    void DispatchWetM1(DabWetM1Desc desc, const std::vector<TileGridCell>& tileCells, bool useGpuCarry = false) {
        const auto t0 = std::chrono::steady_clock::now();
        const uint32_t mapCount = static_cast<uint32_t>(tileCells.size());
        bool discard = false;
        if (tileMapRingCursor_ + mapCount > kTileMapRingCapacity) {
            tileMapRingCursor_ = 0;
            discard = true;
            ++stats_.ringDiscards;
        }
        const uint32_t mapOffset = tileMapRingCursor_;
        {
            D3D11_MAPPED_SUBRESOURCE m{};
            CheckHr(context_->Map(tileMapRingBuf_.Get(), 0,
                                  discard ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE, 0, &m));
            std::memcpy(static_cast<TileGridCell*>(m.pData) + mapOffset, tileCells.data(), size_t(mapCount) * sizeof(TileGridCell));
            context_->Unmap(tileMapRingBuf_.Get(), 0);
        }
        tileMapRingCursor_ += mapCount;
        desc.tileMapOffset = mapOffset;
        if (desc.maskEnabled && (!maskActive_ || !maskCache_.srv)) {
            desc.maskEnabled = 0u;
        }
        if (desc.perceptualMode == 1u && desc.paintAlpha != 0u && desc.paintAmt != 0u && desc.paintAmt < 32768u) {
            PerceptualFwdScalar(GetPerceptualLutTable(),
                                desc.brushR, desc.brushG, desc.brushB,
                                desc.perceptualBrightness,
                                desc.brushPercep0, desc.brushPercep1, desc.brushPercep2);
        }
        {
            D3D11_MAPPED_SUBRESOURCE m{};
            CheckHr(context_->Map(wetM1Cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
            std::memcpy(m.pData, &desc, sizeof(desc));
            context_->Unmap(wetM1Cb_.Get(), 0);
        }

        ID3D11ShaderResourceView* tipSrv = tipCache_[activeTipSlot_].srv.Get();
        ID3D11ShaderResourceView* paperSrv = paperCache_[activePaperSlot_].srv.Get();
        ID3D11ShaderResourceView* maskSrv = (desc.maskEnabled && maskActive_ && maskCache_.srv) ? maskCache_.srv.Get() : dummyMaskSrv_.Get();
        ID3D11ShaderResourceView* blurSrv = useGpuCarry ? m1CarrySrv_.Get() : blurBuf_.srv.Get();
        if (boundPipeline_ != BoundPipeline::WetM1 || boundTipSrv_ != tipSrv || boundPaperSrv_ != paperSrv ||
            boundMaskSrv_ != maskSrv || boundBlurSrv_ != blurSrv) {
            ID3D11Buffer* cbs[] = {wetM1Cb_.Get()};
            ID3D11ShaderResourceView* srvs[] = {tipSrv, paperSrv, tileMapRingSrv_.Get(), maskSrv, perceptualLut16Srv_.Get(), blurSrv};
            context_->CSSetShader(wetM1Shader_.Get(), nullptr, 0);
            context_->CSSetConstantBuffers(0, 1, cbs);
            context_->CSSetShaderResources(0, 6, srvs);
            boundPipeline_ = BoundPipeline::WetM1;
            boundTipSrv_ = tipSrv;
            boundPaperSrv_ = paperSrv;
            boundMaskSrv_ = maskSrv;
            boundBlurSrv_ = blurSrv;
        }
        BindUav(BoundUavMode::WetClear); // u0 = wetPoolUav_ only (Mode M1 has no sampler UAV)
        context_->Dispatch((desc.width + 7u) / 8u, (desc.height + 7u) / 8u, 1u);

        ++stats_.wetM1Dispatches;
        ++stats_.dab2DDispatches;
        if (desc.perceptualMode == 1u) {
            ++stats_.wetM1PerceptualDispatches;
        }
        stats_.pixelsDispatched += uint64_t(desc.width) * uint64_t(desc.height);
        stats_.totalDispatchSubmitUs += ElapsedUs(t0);
    }

    // Shared read-only 8-bit BGRA underlay/base-layer VRAM tile cache (reused by Mode M2 & Phase 14!).
    void EnsureUnderlayPoolOnly() {
        if (underlayPool_ && underlayPoolBuf_ && underlayPoolSrv_) return;
        const PoolConfig& baseCfg = pool_->Config();
        uint32_t wantSlots = baseCfg.autoDetectBudget
            ? (budget_.tier >= 2u ? 256u : (budget_.tier == 1u ? 128u : 64u))
            : (std::max)(16u, (std::min)(baseCfg.maxSlots, 256u));

        for (;;) {
            PoolConfig uCfg{};
            uCfg.maxTileWidth = baseCfg.maxTileWidth;
            uCfg.maxTileHeight = baseCfg.maxTileHeight;
            uCfg.maxSlots = wantSlots;
            uCfg.maxVramBytes = size_t(wantSlots) * size_t(uCfg.maxTileWidth) * size_t(uCfg.maxTileHeight) * sizeof(uint32_t);
            uCfg.autoDetectBudget = false;
            auto cand = std::make_unique<VramUnderlayPool>(uCfg);
            try {
                D3D11_BUFFER_DESC d{};
                d.ByteWidth = static_cast<UINT>(cand->TotalPoolBytes());
                d.Usage = D3D11_USAGE_DEFAULT;
                d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
                d.StructureByteStride = sizeof(uint32_t);
                ComPtr<ID3D11Buffer> buf;
                ComPtr<ID3D11ShaderResourceView> srv;
                CheckHr(device_->CreateBuffer(&d, nullptr, &buf));
                CheckHr(device_->CreateShaderResourceView(buf.Get(), nullptr, &srv));
                underlayPool_ = std::move(cand);
                underlayPoolBuf_ = std::move(buf);
                underlayPoolSrv_ = std::move(srv);
                return;
            } catch (HRESULT hr) {
                if (hr == E_OUTOFMEMORY && wantSlots > 16u) {
                    wantSlots = (std::max)(16u, wantSlots / 2u);
                    continue;
                }
                throw;
            }
        }
    }

    // Lazily compile Phase 14 StrokeToLayer Compute Shader & allocate output/ping-pong buffers.
    void EnsureDestPoolInitialized() {
        if (destPoolBuf_ && destPoolUav_ && destReadbackBuf_) return;
        const UINT poolBytes = static_cast<UINT>(uint64_t(kDestPoolMaxSlots) * uint64_t(kDestSlotStridePixels) * sizeof(uint32_t));
        D3D11_BUFFER_DESC pd{};
        pd.ByteWidth = poolBytes;
        pd.Usage = D3D11_USAGE_DEFAULT;
        pd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        pd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        pd.StructureByteStride = sizeof(uint32_t);
        CheckHr(device_->CreateBuffer(&pd, nullptr, &destPoolBuf_));
        CheckHr(device_->CreateUnorderedAccessView(destPoolBuf_.Get(), nullptr, &destPoolUav_));

        D3D11_BUFFER_DESC rd{};
        rd.ByteWidth = static_cast<UINT>(uint64_t(kDestSlotStridePixels) * sizeof(uint32_t));
        rd.Usage = D3D11_USAGE_STAGING;
        rd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        CheckHr(device_->CreateBuffer(&rd, nullptr, &destReadbackBuf_));
    }

    uint32_t DestDirtyCount() const noexcept {
        uint32_t n = 0;
        for (const auto& s : destSlots_) if (s.occupied && s.dirty) ++n;
        return n;
    }

    uint32_t DestOccupiedCount() const noexcept {
        uint32_t n = 0;
        for (const auto& s : destSlots_) if (s.occupied) ++n;
        return n;
    }

    int32_t FindDestSlotByBlock(uintptr_t pagedBlock) const noexcept {
        if (!pagedBlock) return -1;
        for (uint32_t i = 0; i < kDestPoolMaxSlots; ++i) {
            if (destSlots_[i].occupied && destSlots_[i].destPagedBlock == pagedBlock) {
                return static_cast<int32_t>(i);
            }
        }
        return -1;
    }

    void FlushDestSlot(uint32_t slotIdx) {
        if (slotIdx >= kDestPoolMaxSlots) return;
        auto& s = destSlots_[slotIdx];
        if (!s.occupied || !s.dirty || !destPoolBuf_ || !destReadbackBuf_) return;
        const int32_t y0 = (std::max)(0, s.dirtyY0);
        const int32_t y1 = (std::min)(int32_t(s.tileH), s.dirtyY1);
        const int32_t x0 = (std::max)(0, s.dirtyX0);
        const int32_t x1 = (std::min)(int32_t(s.tileW), s.dirtyX1);
        if (y1 <= y0 || x1 <= x0) {
            s.dirty = false;
            return;
        }
        const auto t0 = std::chrono::steady_clock::now();
        UnbindUavs();
        const uint32_t rowStrideBytes = s.tileW * static_cast<uint32_t>(sizeof(uint32_t));
        const uint32_t bandBytes = static_cast<uint32_t>(y1 - y0) * rowStrideBytes;
        const UINT srcByteStart = static_cast<UINT>((uint64_t(slotIdx) * kDestSlotStridePixels +
                                                     uint64_t(y0) * s.tileW) * sizeof(uint32_t));
        D3D11_BOX srcBox{srcByteStart, 0, 0, srcByteStart + bandBytes, 1, 1};
        context_->CopySubresourceRegion(destReadbackBuf_.Get(), 0, 0, 0, 0, destPoolBuf_.Get(), 0, &srcBox);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        CheckHr(context_->Map(destReadbackBuf_.Get(), 0, D3D11_MAP_READ, 0, &mapped));
        const auto* bandBgra = static_cast<const uint32_t*>(mapped.pData);
        const __m128i rgbMask = _mm_set1_epi32(0x00FFFFFF);
        const __m128i xMask = _mm_set1_epi32(static_cast<int>(0xFF000000u));
        const bool doC = s.dirtyColor && (s.destColorBase != nullptr);
        const bool doA = s.dirtyAlpha && (s.destAlphaBase != nullptr);
        const uint32_t spanW = static_cast<uint32_t>(x1 - x0);
        for (int32_t y = y0; y < y1; ++y) {
            const uint32_t* sRow = bandBgra + size_t(y - y0) * size_t(s.tileW) + size_t(x0);
            uint32_t* cRow = doC ? (reinterpret_cast<uint32_t*>(s.destColorBase + size_t(y) * size_t(s.destColorPitch)) + x0) : nullptr;
            uint8_t* aRow = doA ? (s.destAlphaBase + size_t(y) * size_t(s.destAlphaPitch) + x0) : nullptr;
            uint32_t x = 0;
            if (doC && doA) {
                for (; x + 4u <= spanW; x += 4u) {
                    const __m128i gpuV = _mm_loadu_si128(reinterpret_cast<const __m128i*>(sRow + x));
                    const __m128i curC = _mm_loadu_si128(reinterpret_cast<const __m128i*>(cRow + x));
                    const __m128i outC = _mm_or_si128(_mm_and_si128(gpuV, rgbMask), _mm_and_si128(curC, xMask));
                    _mm_storeu_si128(reinterpret_cast<__m128i*>(cRow + x), outC);
                    const __m128i a32 = _mm_srli_epi32(gpuV, 24);
                    const __m128i a16 = _mm_packs_epi32(a32, a32);
                    const __m128i a8 = _mm_packus_epi16(a16, a16);
                    const uint32_t packed4 = static_cast<uint32_t>(_mm_cvtsi128_si32(a8));
                    std::memcpy(aRow + x, &packed4, 4);
                }
                for (; x < spanW; ++x) {
                    const uint32_t px = sRow[x];
                    cRow[x] = (px & 0x00FFFFFFu) | (cRow[x] & 0xFF000000u);
                    aRow[x] = static_cast<uint8_t>(px >> 24);
                }
            } else if (doC) {
                for (; x + 4u <= spanW; x += 4u) {
                    const __m128i gpuV = _mm_loadu_si128(reinterpret_cast<const __m128i*>(sRow + x));
                    const __m128i curC = _mm_loadu_si128(reinterpret_cast<const __m128i*>(cRow + x));
                    const __m128i outC = _mm_or_si128(_mm_and_si128(gpuV, rgbMask), _mm_and_si128(curC, xMask));
                    _mm_storeu_si128(reinterpret_cast<__m128i*>(cRow + x), outC);
                }
                for (; x < spanW; ++x) cRow[x] = (sRow[x] & 0x00FFFFFFu) | (cRow[x] & 0xFF000000u);
            } else if (doA) {
                for (; x + 4u <= spanW; x += 4u) {
                    const __m128i gpuV = _mm_loadu_si128(reinterpret_cast<const __m128i*>(sRow + x));
                    const __m128i a32 = _mm_srli_epi32(gpuV, 24);
                    const __m128i a16 = _mm_packs_epi32(a32, a32);
                    const __m128i a8 = _mm_packus_epi16(a16, a16);
                    const uint32_t packed4 = static_cast<uint32_t>(_mm_cvtsi128_si32(a8));
                    std::memcpy(aRow + x, &packed4, 4);
                }
                for (; x < spanW; ++x) aRow[x] = static_cast<uint8_t>(sRow[x] >> 24);
            }
        }
        context_->Unmap(destReadbackBuf_.Get(), 0);
        s.dirty = false;
        s.dirtyColor = false;
        s.dirtyAlpha = false;
        ++stats_.strokeCompositeDestFlushes;
        stats_.totalReadbackSyncUs += ElapsedUs(t0);
    }

    void EvictDestSlot(uint32_t slotIdx) noexcept {
        if (slotIdx >= kDestPoolMaxSlots || !destSlots_[slotIdx].occupied) return;
        try {
            if (destSlots_[slotIdx].destPagedBlock) {
                drainedBlocks_.push_back(destSlots_[slotIdx].destPagedBlock);
            }
        } catch (...) {}
        destSlots_[slotIdx] = {};
    }

    uint32_t FlushAllDirtyDestTiles(bool evict) {
        uint32_t flushed = 0;
        for (uint32_t i = 0; i < kDestPoolMaxSlots; ++i) {
            if (!destSlots_[i].occupied) continue;
            if (destSlots_[i].dirty) {
                FlushDestSlot(i);
                ++flushed;
            }
            if (evict) EvictDestSlot(i);
        }
        return flushed;
    }

    int32_t AcquireOrPrepareDestSlot(const StrokeCompositeTileInput& t, bool writeColor, bool writeAlpha,
                                     const std::array<bool, kDestPoolMaxSlots>& protectedMask,
                                     bool forceUploadDest = false) {
        const int32_t existing = FindDestSlotByBlock(t.destPagedBlock);
        if (existing >= 0) {
            auto& s = destSlots_[static_cast<size_t>(existing)];
            if (s.dirty && (s.dirtyColor != writeColor || s.dirtyAlpha != writeAlpha)) {
                FlushDestSlot(static_cast<uint32_t>(existing));
            }
            s.lastUse = ++destClock_;
            s.destAlphaBase = t.destTileAlphaBase;
            s.destAlphaPitch = t.destAlphaPitch;
            s.destColorBase = t.destTileColorBase;
            s.destColorPitch = t.destColorPitch;
            return existing;
        }
        int32_t chosen = -1;
        uint64_t oldest = UINT64_MAX;
        for (uint32_t i = 0; i < kDestPoolMaxSlots; ++i) {
            if (!destSlots_[i].occupied) { chosen = static_cast<int32_t>(i); break; }
            if (protectedMask[i]) continue;
            if (destSlots_[i].lastUse < oldest) {
                oldest = destSlots_[i].lastUse;
                chosen = static_cast<int32_t>(i);
            }
        }
        if (chosen < 0) return -1;
        if (destSlots_[static_cast<size_t>(chosen)].occupied) {
            if (destSlots_[static_cast<size_t>(chosen)].dirty) FlushDestSlot(static_cast<uint32_t>(chosen));
            EvictDestSlot(static_cast<uint32_t>(chosen));
        }
        auto& s = destSlots_[static_cast<size_t>(chosen)];
        s.occupied = true;
        s.dirty = false;
        s.dirtyColor = false;
        s.dirtyAlpha = false;
        s.destPagedBlock = t.destPagedBlock;
        s.tileW = t.destTileW;
        s.tileH = t.destTileH;
        s.destAlphaBase = t.destTileAlphaBase;
        s.destAlphaPitch = t.destAlphaPitch;
        s.destColorBase = t.destTileColorBase;
        s.destColorPitch = t.destColorPitch;
        s.lastUse = ++destClock_;

        const bool fullOverwrite = !forceUploadDest &&
                                   (t.destSubX0 == 0 && t.destSubY0 == 0 &&
                                    t.subW == t.destTileW && t.subH == t.destTileH &&
                                    writeColor && writeAlpha);
        if (!fullOverwrite) {
            const size_t pxCount = size_t(t.destTileW) * size_t(t.destTileH);
            destUploadScratch_.resize(pxCount);
            for (uint32_t y = 0; y < t.destTileH; ++y) {
                const uint8_t* aRow = t.destTileAlphaBase + size_t(y) * size_t(t.destAlphaPitch);
                const uint32_t* cRow = reinterpret_cast<const uint32_t*>(t.destTileColorBase + size_t(y) * size_t(t.destColorPitch));
                uint32_t* dstRow = destUploadScratch_.data() + size_t(y) * size_t(t.destTileW);
                for (uint32_t x = 0; x < t.destTileW; ++x) {
                    dstRow[x] = (cRow[x] & 0x00FFFFFFu) | (uint32_t(aRow[x]) << 24);
                }
            }
            const UINT dstByteOff = static_cast<UINT>(uint64_t(chosen) * kDestSlotStridePixels * sizeof(uint32_t));
            const UINT byteSize = static_cast<UINT>(pxCount * sizeof(uint32_t));
            D3D11_BOX box{dstByteOff, 0, 0, dstByteOff + byteSize, 1, 1};
            context_->UpdateSubresource(destPoolBuf_.Get(), 0, &box, destUploadScratch_.data(), 0, 0);
        }
        return chosen;
    }

    void EnsureBlurGenSpatialVariant(uint32_t hTier) {
        auto compileVariant = [&](const char* src, size_t len, const char* dbgName,
                                  const char* entry, const D3D_SHADER_MACRO* macros,
                                  ComPtr<ID3D11ComputeShader>& dst) {
            if (dst) return;
            CreateComputeShaderCached(src, len, dbgName, entry, macros, dst);
        };
        static constexpr D3D_SHADER_MACRO kMac512[] = {
            {"BLUR_H_MAX", "512"}, {"TG_N", "128"}, {"SCAN_STEPS", "7"}, {nullptr, nullptr}
        };
        static constexpr D3D_SHADER_MACRO kMac1024[] = {
            {"BLUR_H_MAX", "1024"}, {"TG_N", "128"}, {"SCAN_STEPS", "7"}, {nullptr, nullptr}
        };
        static constexpr D3D_SHADER_MACRO kMac2048[] = {
            {"BLUR_H_MAX", "2048"}, {"TG_N", "128"}, {"SCAN_STEPS", "7"}, {nullptr, nullptr}
        };
        if (hTier == 0u) {
            compileVariant(blurGenSpatialHShaderText, sizeof(blurGenSpatialHShaderText) - 1,
                           "VramBlurSpatialH512", "mainFast", kMac512, blurGenSpatialH512Shader_);
        } else if (hTier == 1u) {
            compileVariant(blurGenSpatialHShaderText, sizeof(blurGenSpatialHShaderText) - 1,
                           "VramBlurSpatialH1024", "mainFast", kMac1024, blurGenSpatialH1024Shader_);
        } else {
            compileVariant(blurGenSpatialHShaderText, sizeof(blurGenSpatialHShaderText) - 1,
                           "VramBlurSpatialH2048", "mainFast", kMac2048, blurGenSpatialHShader_);
        }
        compileVariant(blurGenSpatialVChunkSumShaderText, sizeof(blurGenSpatialVChunkSumShaderText) - 1,
                       "VramBlurSpatialVChunkSum", "mainVChunkSum16", nullptr, blurGenSpatialVChunkSumShader_);
        compileVariant(blurGenSpatialVShaderText, sizeof(blurGenSpatialVShaderText) - 1,
                       "VramBlurSpatialVChunkBox", "mainVChunkBox", nullptr, blurGenSpatialVShader_);
    }

    void EnsureBlurGenSpatialInitialized() {
        if (!blurGenSpatialCb_) {
            D3D11_BUFFER_DESC d{};
            d.ByteWidth = (static_cast<UINT>(sizeof(BlurGenSpatialCB)) + 15u) & ~15u;
            d.Usage = D3D11_USAGE_DYNAMIC;
            d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            CheckHr(device_->CreateBuffer(&d, nullptr, &blurGenSpatialCb_));
        }
        EnsureBlurGenSpatialVariant(0u);
    }

    void EnsureM1BlurTmpCapacity(uint32_t blurDim) {
        const uint32_t alignedStride = (blurDim + 15u) & ~15u;
        const uint32_t needPx = (std::max)(64u * 64u, alignedStride * blurDim);
        const uint32_t needChunks = (std::max)(64u * 4u, ((blurDim + 15u) / 16u) * alignedStride);
        if (m1BlurTmpRgbaBuf_ && m1BlurChunkBuf_ && m1BlurPingBuf_ &&
            m1BlurTmpCapPixels_ >= needPx && m1BlurChunkCapElems_ >= needChunks) {
            return;
        }
        m1BlurTmpRgbaUav_.Reset(); m1BlurTmpRgbaSrv_.Reset(); m1BlurTmpRgbaBuf_.Reset();
        m1BlurChunkUav_.Reset(); m1BlurChunkSrv_.Reset(); m1BlurChunkBuf_.Reset();
        m1BlurPingUav_.Reset(); m1BlurPingSrv_.Reset(); m1BlurPingBuf_.Reset();

        D3D11_BUFFER_DESC d1{};
        d1.ByteWidth = static_cast<UINT>(uint64_t(needPx) * sizeof(uint64_t));
        d1.Usage = D3D11_USAGE_DEFAULT;
        d1.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
        d1.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        d1.StructureByteStride = sizeof(uint64_t);
        CheckHr(device_->CreateBuffer(&d1, nullptr, &m1BlurTmpRgbaBuf_));
        CheckHr(device_->CreateUnorderedAccessView(m1BlurTmpRgbaBuf_.Get(), nullptr, &m1BlurTmpRgbaUav_));
        CheckHr(device_->CreateShaderResourceView(m1BlurTmpRgbaBuf_.Get(), nullptr, &m1BlurTmpRgbaSrv_));

        CheckHr(device_->CreateBuffer(&d1, nullptr, &m1BlurPingBuf_));
        CheckHr(device_->CreateUnorderedAccessView(m1BlurPingBuf_.Get(), nullptr, &m1BlurPingUav_));
        CheckHr(device_->CreateShaderResourceView(m1BlurPingBuf_.Get(), nullptr, &m1BlurPingSrv_));

        D3D11_BUFFER_DESC d2{};
        d2.ByteWidth = static_cast<UINT>(uint64_t(needChunks) * 16u);
        d2.Usage = D3D11_USAGE_DEFAULT;
        d2.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
        d2.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        d2.StructureByteStride = 16u;
        CheckHr(device_->CreateBuffer(&d2, nullptr, &m1BlurChunkBuf_));
        CheckHr(device_->CreateUnorderedAccessView(m1BlurChunkBuf_.Get(), nullptr, &m1BlurChunkUav_));
        CheckHr(device_->CreateShaderResourceView(m1BlurChunkBuf_.Get(), nullptr, &m1BlurChunkSrv_));
        m1BlurTmpCapPixels_ = needPx;
        m1BlurChunkCapElems_ = needChunks;
    }

    // Lazily compile Phase 14 StrokeToLayer Compute Shader & allocate output/ping-pong buffers.
    void EnsureStrokeCompositeInitialized() {
        EnsureUnderlayPoolOnly();
        if (strokeCompositeShader_ && strokeCompositeCb_ && strokeCompositeJobSrv_ &&
            strokeCompositeOutUav_ && strokeCompositeReadbackBuf_[0] && strokeCompositeReadbackBuf_[1]) {
            return;
        }
        if (!strokeCompositeShader_) {
            std::string compSrc;
            compSrc.reserve((sizeof(colorMixSelfMixHlslHelper) - 1) +
                            (sizeof(strokeCompositeNormTransHlslHelper) - 1) +
                            (sizeof(strokeCompositeShaderText) - 1) + 4);
            compSrc.append(colorMixSelfMixHlslHelper, sizeof(colorMixSelfMixHlslHelper) - 1);
            compSrc.push_back('\n');
            compSrc.append(strokeCompositeNormTransHlslHelper, sizeof(strokeCompositeNormTransHlslHelper) - 1);
            compSrc.push_back('\n');
            compSrc.append(strokeCompositeShaderText, sizeof(strokeCompositeShaderText) - 1);
            CreateComputeShaderCached(compSrc.data(), compSrc.size(),
                                      "VramCompositeStrokeToLayer", "main", nullptr, strokeCompositeShader_);
        }
        if (!strokeCompositeCb_) {
            D3D11_BUFFER_DESC d{};
            d.ByteWidth = (static_cast<UINT>(sizeof(StrokeCompositeCB)) + 15u) & ~15u;
            d.Usage = D3D11_USAGE_DYNAMIC;
            d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            CheckHr(device_->CreateBuffer(&d, nullptr, &strokeCompositeCb_));
        }
        if (!strokeCompositeJobBuf_ || !strokeCompositeJobSrv_) {
            D3D11_BUFFER_DESC d{};
            d.ByteWidth = kMaxCompositeJobsPerChunk * sizeof(StrokeCompositeTileJob);
            d.Usage = D3D11_USAGE_DYNAMIC;
            d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            d.StructureByteStride = sizeof(StrokeCompositeTileJob);
            CheckHr(device_->CreateBuffer(&d, nullptr, &strokeCompositeJobBuf_));
            CheckHr(device_->CreateShaderResourceView(strokeCompositeJobBuf_.Get(), nullptr, &strokeCompositeJobSrv_));
        }
        if (!strokeCompositeOutBuf_ || !strokeCompositeOutUav_ ||
            !strokeCompositeReadbackBuf_[0] || !strokeCompositeReadbackBuf_[1]) {
            // Up to 16 full 256x256 tiles (4 MB) per Ping-Pong chunk!
            const uint32_t slotPx = static_cast<uint32_t>(pool_->SlotStridePixels());
            const uint32_t chunkTiles = (std::max)(1u, (std::min)(16u, pool_->MaxSlots()));
            compositeOutCapPixels_ = chunkTiles * slotPx;
            const UINT byteCap = static_cast<UINT>(uint64_t(compositeOutCapPixels_) * sizeof(uint32_t));

            D3D11_BUFFER_DESC od{};
            od.ByteWidth = byteCap;
            od.Usage = D3D11_USAGE_DEFAULT;
            od.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
            od.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            od.StructureByteStride = sizeof(uint32_t);
            CheckHr(device_->CreateBuffer(&od, nullptr, &strokeCompositeOutBuf_));
            CheckHr(device_->CreateUnorderedAccessView(strokeCompositeOutBuf_.Get(), nullptr, &strokeCompositeOutUav_));

            D3D11_BUFFER_DESC rd{};
            rd.ByteWidth = byteCap;
            rd.Usage = D3D11_USAGE_STAGING;
            rd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            CheckHr(device_->CreateBuffer(&rd, nullptr, &strokeCompositeReadbackBuf_[0]));
            CheckHr(device_->CreateBuffer(&rd, nullptr, &strokeCompositeReadbackBuf_[1]));
        }
    }

    int32_t AcquireOrUploadBaseTile(const UnderlayTileKey& key, const UnderlayHostTileView& host) {
        if (!host.alphaData || !host.colorData || !key.width || !key.height) return -1;
        bool wasMiss = false;
        const int32_t slotIdx = underlayPool_->Acquire(key, host.pagedBlock, host.gen, wasMiss);
        if (slotIdx < 0) return -1;
        const uint32_t uSlot = static_cast<uint32_t>(slotIdx);
        if (!wasMiss) {
            ++stats_.strokeCompositeBaseHits;
            return underlayPool_->Slot(uSlot).allBlank ? -1 : slotIdx;
        }
        const auto t0 = std::chrono::steady_clock::now();
        const bool isBlank = PackHostUnderlayTileToU32(host, key.width, key.height, underlayUploadScratch_);
        if (isBlank) {
            underlayPool_->MarkBlank(uSlot);
            return -1;
        }
        const uint32_t slotBasePixel = static_cast<uint32_t>(uint64_t(uSlot) * underlayPool_->SlotStridePixels());
        const UINT byteOffset = static_cast<UINT>(uint64_t(slotBasePixel) * sizeof(uint32_t));
        const UINT byteSize = static_cast<UINT>(uint64_t(key.width) * uint64_t(key.height) * sizeof(uint32_t));
        D3D11_BOX dstBox{byteOffset, 0, 0, byteOffset + byteSize, 1, 1};
        context_->UpdateSubresource(underlayPoolBuf_.Get(), 0, &dstBox, underlayUploadScratch_.data(), 0, 0);
        ++stats_.strokeCompositeBaseUploads;
        stats_.totalUploadUs += ElapsedUs(t0);
        return slotIdx;
    }

    // Lazily compile Mode M2 shader and allocate read-only 8-bit underlay VRAM cache + M2 tile map ring.
    // Zero VRAM overhead when Mode M2 Running Color / Watercolor brushes are never used!
    void EnsureWetM2Initialized() {
        EnsureWetPoolInitialized();
        EnsureUnderlayPoolOnly();
        if (underlayPool_ && underlayPoolBuf_ && underlayPoolSrv_ && wetM2Shader_ && wetM2Cb_ && wetM2TileMapRingSrv_ && colorMixResDummySrv_) {
            return;
        }
        if (!wetM2Shader_) {
            std::string m2Src;
            m2Src.reserve((sizeof(naturalMediaHlslHelpers) - 1) +
                          (sizeof(accumulateWetM2ShaderPart1) - 1) +
                          (sizeof(accumulateWetM2ShaderPart2) - 1) +
                          (sizeof(accumulateWetM2ShaderPart3) - 1));
            m2Src.append(paperTexHlslHelper, sizeof(paperTexHlslHelper) - 1);
            m2Src.push_back('\n');
            m2Src.append(naturalMediaHlslHelpers, sizeof(naturalMediaHlslHelpers) - 1);
            m2Src.append(accumulateWetM2ShaderPart1, sizeof(accumulateWetM2ShaderPart1) - 1);
            m2Src.append(accumulateWetM2ShaderPart2, sizeof(accumulateWetM2ShaderPart2) - 1);
            m2Src.append(accumulateWetM2ShaderPart3, sizeof(accumulateWetM2ShaderPart3) - 1);
            CreateComputeShaderCached(m2Src.data(), m2Src.size(), "VramAccWetM2", "main", nullptr, wetM2Shader_);
        }
        if (!wetM2Cb_) {
            D3D11_BUFFER_DESC d{};
            d.ByteWidth = (static_cast<UINT>(sizeof(DabWetM2Desc)) + 15u) & ~15u;
            d.Usage = D3D11_USAGE_DYNAMIC;
            d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            CheckHr(device_->CreateBuffer(&d, nullptr, &wetM2Cb_));
        }
        if (!wetM2TileMapRingBuf_ || !wetM2TileMapRingSrv_) {
            D3D11_BUFFER_DESC d{};
            d.ByteWidth = static_cast<UINT>(uint64_t(kTileMapRingCapacity) * sizeof(WetM2TileGridCell));
            d.Usage = D3D11_USAGE_DYNAMIC;
            d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            d.StructureByteStride = sizeof(WetM2TileGridCell);
            CheckHr(device_->CreateBuffer(&d, nullptr, &wetM2TileMapRingBuf_));
            CheckHr(device_->CreateShaderResourceView(wetM2TileMapRingBuf_.Get(), nullptr, &wetM2TileMapRingSrv_));
        }
        if (!colorMixResDummyTex_ || !colorMixResDummySrv_) {
            D3D11_TEXTURE2D_DESC td{};
            td.Width = 1;
            td.Height = 1;
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_IMMUTABLE;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            static constexpr float kZero4[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            D3D11_SUBRESOURCE_DATA init{kZero4, sizeof(kZero4), 0};
            CheckHr(device_->CreateTexture2D(&td, &init, &colorMixResDummyTex_));
            CheckHr(device_->CreateShaderResourceView(colorMixResDummyTex_.Get(), nullptr, &colorMixResDummySrv_));
        }
    }

    // Scheme 2: Lazy-allocate 64x64 ping-pong RGBA32F 2D Bristle Pigment Reservoir (128 KB total VRAM).
    void EnsureColorMixReservoirInitialized() {
        EnsureWetM2Initialized();
        if (colorMixResShader_ && colorMixResCb_ && colorMixResSrv_[0] && colorMixResSrv_[1] && colorMixResUav_[0] && colorMixResUav_[1]) {
            return;
        }
        if (!colorMixResShader_) {
            std::string src;
            src.reserve((sizeof(colorMixSelfMixHlslHelper) - 1) + (sizeof(updateColorMixReservoirShaderText) - 1) + 2);
            src.append(colorMixSelfMixHlslHelper, sizeof(colorMixSelfMixHlslHelper) - 1);
            src.push_back('\n');
            src.append(updateColorMixReservoirShaderText, sizeof(updateColorMixReservoirShaderText) - 1);
            CreateComputeShaderCached(src.data(), src.size(), "VramUpdateColorMixReservoir", "main", nullptr, colorMixResShader_);
        }
        if (!colorMixResCb_) {
            D3D11_BUFFER_DESC d{};
            d.ByteWidth = (static_cast<UINT>(sizeof(ColorMixReservoirUpdateCB)) + 15u) & ~15u;
            d.Usage = D3D11_USAGE_DYNAMIC;
            d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            CheckHr(device_->CreateBuffer(&d, nullptr, &colorMixResCb_));
        }
        for (uint32_t i = 0; i < 2u; ++i) {
            if (!colorMixResTex_[i] || !colorMixResSrv_[i] || !colorMixResUav_[i]) {
                D3D11_TEXTURE2D_DESC td{};
                td.Width = 64u;
                td.Height = 64u;
                td.MipLevels = 1;
                td.ArraySize = 1;
                td.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
                td.SampleDesc.Count = 1;
                td.Usage = D3D11_USAGE_DEFAULT;
                td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
                CheckHr(device_->CreateTexture2D(&td, nullptr, &colorMixResTex_[i]));
                CheckHr(device_->CreateShaderResourceView(colorMixResTex_[i].Get(), nullptr, &colorMixResSrv_[i]));
                CheckHr(device_->CreateUnorderedAccessView(colorMixResTex_[i].Get(), nullptr, &colorMixResUav_[i]));
            }
        }
    }

    void DispatchColorMixReservoirUpdate(const DabWetM2Desc& desc, uint32_t mapOffset, bool partialTile, bool partialFirst) {
        EnsureColorMixReservoirInitialized();
        const bool strokeFirst = ((desc.colorMixHybridFlags & 2u) != 0u) || !colorMixResValid_;
        const bool isFirst = (strokeFirst && (!partialTile || partialFirst)) || !colorMixResValid_;
        const uint32_t srcIdx = colorMixResCurIdx_;
        const uint32_t dstIdx = srcIdx ^ 1u;

        ColorMixReservoirUpdateCB cb{};
        cb.clipX = desc.clipX;
        cb.clipY = desc.clipY;
        cb.width = desc.width;
        cb.height = desc.height;
        cb.gridOriginX = desc.gridOriginX;
        cb.gridOriginY = desc.gridOriginY;
        cb.tileW = desc.tileW;
        cb.tileH = desc.tileH;
        cb.gridCols = desc.gridCols;
        cb.gridRows = desc.gridRows;
        cb.slotStridePixels = desc.slotStridePixels;
        cb.underlayStridePixels = desc.underlayStridePixels;
        cb.tileMapOffset = mapOffset;
        cb.paintMode = desc.colorMixPaintMode;
        const bool wholeFootprint = (desc.colorMixResFlags & 4u) != 0u;
        const uint32_t stW15 = ((desc.colorMixExtraFlags & 8u) != 0u) ? (desc.colorMixPad >> 16) : 32768u;
        const uint32_t wakeW15 = wholeFootprint ? (desc.colorMixResFlags >> 16) : 0u;
        cb.stWeight15 = (stW15 & 0xFFFFu) | ((wakeW15 & 0xFFFFu) << 16);
        cb.flags = (isFirst ? 1u : 0u) |
                   ((desc.colorMixHybridFlags & 4u) ? 2u : 0u) |
                   ((desc.colorMixHybridFlags & 8u) ? 4u : 0u) |
                   ((desc.colorMixHybridFlags & 16u) ? 8u : 0u) |
                   (partialTile ? 16u : 0u) |
                   (partialFirst ? 32u : 0u) |
                   ((desc.colorMixResFlags & 2u) ? 64u : 0u) |
                   (strokeFirst ? 128u : 0u) |
                   (wholeFootprint ? 256u : 0u);
        cb.dabCx = desc.colorMixGradOriginX;
        cb.dabCy = desc.colorMixGradOriginY;
        cb.halfSpan = (desc.colorMixResHalfSpan >= 2.0f) ? desc.colorMixResHalfSpan : 2.0f;
        cb.diffW = desc.colorMixResDiffW;
        cb.fgR = static_cast<float>(desc.mainR8) * (1.0f / 255.0f);
        cb.fgG = static_cast<float>(desc.mainG8) * (1.0f / 255.0f);
        cb.fgB = static_cast<float>(desc.mainB8) * (1.0f / 255.0f);
        cb.maxAlpha = desc.colorMixResMaxAlpha;
        cb.kLoadBase = desc.colorMixResKLoad;
        cb.kDilute = desc.colorMixResKDilute;
        cb.blending = desc.colorMixResBlending;
        cb.kpRgb = desc.colorMixResKpRgb;
        cb.kpA = desc.colorMixResKpA;
        cb.halfH = desc.colorMixResHalfH;
        cb.basisUx = desc.colorMixResBasisUx;
        cb.basisUy = desc.colorMixResBasisUy;

        {
            D3D11_MAPPED_SUBRESOURCE m{};
            CheckHr(context_->Map(colorMixResCb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
            std::memcpy(m.pData, &cb, sizeof(cb));
            context_->Unmap(colorMixResCb_.Get(), 0);
        }

        // Prevent D3D11 SRV/UAV hazards on both wetPoolBuf_ and ping-pong colorMixResTex_!
        UnbindUavs();
        ID3D11ShaderResourceView* nullSrvs7[7] = {};
        context_->CSSetShaderResources(0, 7, nullSrvs7);

        ID3D11Buffer* cbs[1] = {colorMixResCb_.Get()};
        ID3D11ShaderResourceView* srvs[4] = {
            wetM2TileMapRingSrv_.Get(),
            underlayPoolSrv_.Get(),
            wetPoolSrv_.Get(),
            colorMixResSrv_[srcIdx].Get()
        };
        ID3D11SamplerState* samps[1] = {linearClampSampler_.Get()};
        ID3D11UnorderedAccessView* uavs[1] = {colorMixResUav_[dstIdx].Get()};

        context_->CSSetShader(colorMixResShader_.Get(), nullptr, 0);
        context_->CSSetConstantBuffers(0, 1, cbs);
        context_->CSSetShaderResources(0, 4, srvs);
        context_->CSSetSamplers(0, 1, samps);
        context_->CSSetUnorderedAccessViews(0, 1, uavs, nullptr);
        const uint32_t groups = wholeFootprint ? 1u : 8u;
        context_->Dispatch(groups, groups, 1u);

        ID3D11UnorderedAccessView* nullUav[1] = {nullptr};
        context_->CSSetUnorderedAccessViews(0, 1, nullUav, nullptr);
        context_->CSSetShaderResources(0, 4, nullSrvs7);
        boundPipeline_ = BoundPipeline::None;
        boundUav_ = BoundUavMode::None;
        boundWetM2ResSrv_ = nullptr;

        colorMixResCurIdx_ = dstIdx;
        colorMixResValid_ = true;
        ++stats_.colorMixReservoirDispatches;
    }

    int32_t AcquireOrUploadUnderlayTile(const SingleTileWetM2& t) {
        if (!t.hasUnderlay || !t.underlayKey.width || !t.underlayKey.height) {
            return -1;
        }
        // Async cached-underlay fast path: reuse resident GPU underlay slot without reading host RAM!
        if (!t.underlayHost.alphaData || !t.underlayHost.colorData) {
            const int32_t existing = underlayPool_->Find(t.underlayKey, t.underlayHost.pagedBlock, t.underlayHost.gen);
            if (existing < 0) {
                ++stats_.wetM2AsyncUnderlayMisses;
                return -1;
            }
            ++stats_.wetM2UnderlayHits;
            return underlayPool_->Slot(static_cast<uint32_t>(existing)).allBlank ? -1 : existing;
        }
        bool wasMiss = false;
        const int32_t slotIdx = underlayPool_->Acquire(t.underlayKey, t.underlayHost.pagedBlock, t.underlayHost.gen, wasMiss);
        if (slotIdx < 0) return -1;
        const uint32_t uSlot = static_cast<uint32_t>(slotIdx);
        if (!wasMiss) {
            ++stats_.wetM2UnderlayHits;
            return underlayPool_->Slot(uSlot).allBlank ? -1 : slotIdx;
        }

        const auto t0 = std::chrono::steady_clock::now();
        const bool isBlank = PackHostUnderlayTileToU32(t.underlayHost, t.underlayKey.width, t.underlayKey.height, underlayUploadScratch_);
        if (isBlank) {
            underlayPool_->MarkBlank(uSlot);
            return -1;
        }
        const uint32_t slotBasePixel = static_cast<uint32_t>(uint64_t(uSlot) * underlayPool_->SlotStridePixels());
        const UINT byteOffset = static_cast<UINT>(uint64_t(slotBasePixel) * sizeof(uint32_t));
        const UINT byteSize = static_cast<UINT>(uint64_t(t.underlayKey.width) * uint64_t(t.underlayKey.height) * sizeof(uint32_t));
        D3D11_BOX dstBox{byteOffset, 0, 0, byteOffset + byteSize, 1, 1};
        context_->UpdateSubresource(underlayPoolBuf_.Get(), 0, &dstBox, underlayUploadScratch_.data(), 0, 0);
        ++stats_.wetM2UnderlayUploads;
        stats_.totalUploadUs += ElapsedUs(t0);
        return slotIdx;
    }

    uint32_t UploadWetM2TileGrid(const std::vector<WetM2TileGridCell>& tileCells) {
        const uint32_t mapCount = static_cast<uint32_t>(tileCells.size());
        bool discard = false;
        if (wetM2TileMapRingCursor_ + mapCount > kTileMapRingCapacity) {
            wetM2TileMapRingCursor_ = 0;
            discard = true;
            ++stats_.ringDiscards;
        }
        const uint32_t mapOffset = wetM2TileMapRingCursor_;
        {
            D3D11_MAPPED_SUBRESOURCE m{};
            CheckHr(context_->Map(wetM2TileMapRingBuf_.Get(), 0,
                                  (discard || mapOffset == 0u) ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE, 0, &m));
            std::memcpy(static_cast<WetM2TileGridCell*>(m.pData) + mapOffset, tileCells.data(),
                        size_t(mapCount) * sizeof(WetM2TileGridCell));
            context_->Unmap(wetM2TileMapRingBuf_.Get(), 0);
        }
        wetM2TileMapRingCursor_ += mapCount;
        return mapOffset;
    }

    void DispatchWetM2Shader(DabWetM2Desc desc, bool useRes2D) {
        const auto t0 = std::chrono::steady_clock::now();
        if (desc.maskEnabled && (!maskActive_ || !maskCache_.srv)) {
            desc.maskEnabled = 0u;
        }

        desc.sampW = (desc.sampA != 0u && desc.paintAmt < 32768u)
            ? static_cast<uint32_t>((uint64_t(32768u - desc.paintAmt) * uint64_t(desc.sampA)) / 65535u)
            : 0u;

        // Precompute constant PerceptualFwd vectors once on CPU!
        if (desc.perceptualMode == 1u || desc.tipPerceptual != 0u) {
            const auto& lut = GetPerceptualLutTable();
            if (desc.tipMode == 0u && desc.tipPerceptual != 0u) {
                PerceptualFwdScalar(lut, desc.mainR8 * 257u, desc.mainG8 * 257u, desc.mainB8 * 257u,
                                    desc.perceptualBrightness, desc.mainPercep0, desc.mainPercep1, desc.mainPercep2);
                PerceptualFwdScalar(lut, desc.subR8 * 257u, desc.subG8 * 257u, desc.subB8 * 257u,
                                    desc.perceptualBrightness, desc.subPercep0, desc.subPercep1, desc.subPercep2);
            }
            if (desc.perceptualMode == 1u) {
                if (desc.usePrecomputedPureColor != 0u) {
                    PerceptualFwdScalar(lut, desc.prePureR16, desc.prePureG16, desc.prePureB16,
                                        desc.perceptualBrightness, desc.prePurePercep0, desc.prePurePercep1, desc.prePurePercep2);
                } else if (desc.sampA != 0u && desc.paintAmt != 0u) {
                    PerceptualFwdScalar(lut, desc.sampR16, desc.sampG16, desc.sampB16,
                                        desc.perceptualBrightness, desc.sampPercep0, desc.sampPercep1, desc.sampPercep2);
                }
            }
        }

        {
            D3D11_MAPPED_SUBRESOURCE m{};
            CheckHr(context_->Map(wetM2Cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
            std::memcpy(m.pData, &desc, sizeof(desc));
            context_->Unmap(wetM2Cb_.Get(), 0);
        }

        ID3D11ShaderResourceView* tipSrv = tipCache_[activeTipSlot_].srv.Get();
        ID3D11ShaderResourceView* paperSrv = paperCache_[activePaperSlot_].srv.Get();
        ID3D11ShaderResourceView* maskSrv = (desc.maskEnabled && maskActive_ && maskCache_.srv) ? maskCache_.srv.Get() : dummyMaskSrv_.Get();
        ID3D11ShaderResourceView* resSrv = (useRes2D && colorMixResValid_ && colorMixResSrv_[colorMixResCurIdx_])
            ? colorMixResSrv_[colorMixResCurIdx_].Get()
            : colorMixResDummySrv_.Get();
        if (boundPipeline_ != BoundPipeline::WetM2 || boundTipSrv_ != tipSrv || boundPaperSrv_ != paperSrv ||
            boundMaskSrv_ != maskSrv || boundWetM2ResSrv_ != resSrv) {
            ID3D11Buffer* cbs[] = {wetM2Cb_.Get()};
            ID3D11ShaderResourceView* srvs[] = {
                tipSrv, paperSrv, wetM2TileMapRingSrv_.Get(), maskSrv, perceptualLut16Srv_.Get(), underlayPoolSrv_.Get(), resSrv
            };
            ID3D11SamplerState* samps[] = {linearClampSampler_.Get()};
            context_->CSSetShader(wetM2Shader_.Get(), nullptr, 0);
            context_->CSSetConstantBuffers(0, 1, cbs);
            context_->CSSetShaderResources(0, 7, srvs);
            context_->CSSetSamplers(0, 1, samps);
            boundPipeline_ = BoundPipeline::WetM2;
            boundTipSrv_ = tipSrv;
            boundPaperSrv_ = paperSrv;
            boundMaskSrv_ = maskSrv;
            boundWetM2ResSrv_ = resSrv;
        }
        BindUav(BoundUavMode::WetM3);
        context_->Dispatch((desc.width + 7u) / 8u, (desc.height + 7u) / 8u, 1u);

        ++stats_.wetM2Dispatches;
        ++stats_.dab2DDispatches;
        if (desc.perceptualMode == 1u || desc.samplerPerceptual == 1u || desc.tipPerceptual != 0u) {
            ++stats_.wetM2PerceptualDispatches;
        }
        stats_.pixelsDispatched += uint64_t(desc.width) * uint64_t(desc.height);
        stats_.totalDispatchSubmitUs += ElapsedUs(t0);
    }

    void DispatchWetM2(DabWetM2Desc desc, const std::vector<WetM2TileGridCell>& tileCells,
                       bool partialTile = false, bool partialFirst = true) {
        const uint32_t mapOffset = UploadWetM2TileGrid(tileCells);
        desc.tileMapOffset = mapOffset;

        const bool useRes2D = (desc.colorMixPaintMode != 0u) && ((desc.colorMixHybridFlags & 1u) != 0u) && (desc.colorPickupOnly == 0u);
        if (useRes2D) {
            const bool skipUpdate = ((desc.colorMixResFlags & 1u) != 0u) && colorMixResValid_;
            if (skipUpdate) {
                ++stats_.colorMixReservoirCoalescedSkips;
            } else {
                DispatchColorMixReservoirUpdate(desc, mapOffset, partialTile, partialFirst);
            }
        }
        DispatchWetM2Shader(desc, useRes2D);
    }

    void EvictWetLruBatch(uint32_t wantCount, const std::vector<uint8_t>& protectedMask) {
        if (!wantCount || !wetPool_) return;
        const uint32_t n = wetPool_->CollectLruVictimsExcluding(wantCount, protectedMask, evictAllScratch_, evictDirtyScratch_);
        if (n == 0) return;
        if (!evictDirtyScratch_.empty()) {
            FlushWetSlotList(evictDirtyScratch_);
            wetPool_->MutableStats().dirtyEvictionFlushes += evictDirtyScratch_.size();
        }
        for (uint32_t idx : evictAllScratch_) {
            RecordDrainedWetSlot(wetPool_->Slot(idx));
            wetPool_->EvictSlot(idx);
            ++wetPool_->MutableStats().lruEvictions;
        }
        ++wetPool_->MutableStats().lruBatchEvictions;
    }

    void FlushWetSingleSlot(uint32_t slotIdx) {
        singleSlotTmp_[0] = slotIdx;
        FlushWetSlotList(singleSlotTmp_.data(), 1);
    }

    void FlushWetSlotList(const std::vector<uint32_t>& indices) {
        if (!indices.empty()) FlushWetSlotList(indices.data(), indices.size());
    }

    void FlushWetSlotList(const uint32_t* indices, size_t count) {
        if (!indices || !count || !wetPool_) return;
        const auto t0 = std::chrono::steady_clock::now();
        const uint64_t slotStrideBytes = wetPool_->SlotStridePixels() * sizeof(Pixel16);

        UnbindUavs();

        const size_t maxChunk = static_cast<size_t>(wetReadbackCapacityTiles_);
        size_t chunkLimit = maxChunk;
        if (count >= 8 && maxChunk >= 4) {
            if (count < 16) {
                chunkLimit = (std::min)(maxChunk, (count + 1) / 2);
            } else {
                chunkLimit = (std::min)(maxChunk, std::clamp<size_t>((count + 2) / 3, 6, 16));
            }
        }

        auto enqueueChunk = [&](size_t startPos, int bufIdx, uint64_t& outBytes) -> size_t {
            const size_t chunk = (std::min)(chunkLimit, count - startPos);
            uint64_t stagingByteCursor = 0;
            auto& metaList = chunkMeta_[bufIdx];
            metaList.clear();
            metaList.reserve(chunk);

            for (size_t i = 0; i < chunk; ++i) {
                const uint32_t slotIdx = indices[startPos + i];
                const WetTileSlot& s = wetPool_->Slot(slotIdx);
                if (!s.occupied || !s.dirty) continue;
                const int32_t y0 = s.dirtyRect.valid ? (std::max)(0, s.dirtyRect.minY) : 0;
                const int32_t y1 = s.dirtyRect.valid ? (std::min)(int32_t(s.key.height), s.dirtyRect.maxY) : int32_t(s.key.height);
                if (y1 <= y0) {
                    RecordDrainedWetSlot(s);
                    wetPool_->MarkClean(slotIdx);
                    continue;
                }
                const uint32_t rowStrideBytes = s.key.width * static_cast<uint32_t>(sizeof(Pixel16));
                const uint32_t bandBytes = static_cast<uint32_t>(y1 - y0) * rowStrideBytes;
                const UINT srcByteStart = static_cast<UINT>(uint64_t(slotIdx) * slotStrideBytes + uint64_t(y0) * rowStrideBytes);
                D3D11_BOX srcBox{srcByteStart, 0, 0, srcByteStart + bandBytes, 1, 1};
                context_->CopySubresourceRegion(wetReadbackBuf_[bufIdx].Get(), 0,
                                                static_cast<UINT>(stagingByteCursor), 0, 0,
                                                wetPoolBuf_.Get(), 0, &srcBox);
                metaList.push_back({slotIdx, y0, stagingByteCursor, bandBytes});
                stagingByteCursor += bandBytes;
            }
            outBytes = stagingByteCursor;
            return chunk;
        };

        bool anyConsumed = false;
        auto consumeChunk = [&](int bufIdx, uint64_t bytes) {
            const auto& metaList = chunkMeta_[bufIdx];
            if (metaList.empty()) return;
            D3D11_MAPPED_SUBRESOURCE mapped{};
            CheckHr(context_->Map(wetReadbackBuf_[bufIdx].Get(), 0, D3D11_MAP_READ, 0, &mapped));
            const auto* baseBytes = static_cast<const uint8_t*>(mapped.pData);
            for (const auto& meta : metaList) {
                WetTileSlot& s = wetPool_->Slot(meta.slotIdx);
                const auto* bandPixels = reinterpret_cast<const Pixel16*>(baseBytes + meta.stagingOffset);
                UnpackWetRowBandToHostTile(bandPixels, meta.bandY0, s.key.width, s.key.height, s.dirtyRect, s.host);
                RecordDrainedWetSlot(s);
                wetPool_->MarkClean(meta.slotIdx);
            }
            context_->Unmap(wetReadbackBuf_[bufIdx].Get(), 0);

            stats_.gpuTilesReadBack += metaList.size();
            wetPool_->MutableStats().flushedTiles += metaList.size();
            wetPool_->MutableStats().readbackBytes += bytes;
            anyConsumed = true;
        };

        size_t pos = 0;
        int curBuf = 0;
        uint64_t curBytes = 0;
        bool hasCur = false;

        while (pos < count && !hasCur) {
            pos += enqueueChunk(pos, curBuf, curBytes);
            if (!chunkMeta_[curBuf].empty()) {
                context_->Flush();
                hasCur = true;
            }
        }

        while (hasCur) {
            int nextBuf = curBuf ^ 1;
            uint64_t nextBytes = 0;
            bool hasNext = false;
            while (pos < count && !hasNext) {
                pos += enqueueChunk(pos, nextBuf, nextBytes);
                if (!chunkMeta_[nextBuf].empty()) {
                    context_->Flush();
                    hasNext = true;
                    ++stats_.pingPongOverlaps;
                }
            }
            consumeChunk(curBuf, curBytes);
            curBuf = nextBuf;
            curBytes = nextBytes;
            hasCur = hasNext;
        }
        if (anyConsumed) {
            ++stats_.gpuSyncFlushes;
            ++wetPool_->MutableStats().batchedFlushes;
        }

        stats_.totalReadbackSyncUs += ElapsedUs(t0);
    }

    void RecordDrainedSlot(const TileSlot& s) noexcept {
        try {
            if (s.host.alphaBlock) drainedBlocks_.push_back(s.host.alphaBlock);
            if (s.host.colorBlock && s.host.colorBlock != s.host.alphaBlock) {
                drainedBlocks_.push_back(s.host.colorBlock);
            }
        } catch (...) {}
    }

    void RecordDrainedWetSlot(const WetTileSlot& s) noexcept {
        try {
            if (s.host.wetBlock) drainedBlocks_.push_back(s.host.wetBlock);
            if (s.host.maskBlock && s.host.maskBlock != s.host.wetBlock) {
                drainedBlocks_.push_back(s.host.maskBlock);
            }
            if (s.host.alphaBlock && s.host.alphaBlock != s.host.wetBlock && s.host.alphaBlock != s.host.maskBlock) {
                drainedBlocks_.push_back(s.host.alphaBlock);
            }
        } catch (...) {}
    }

    void EnsureLiquifyResources(uint32_t needSrcPixels, uint32_t needDstPixels) {
        if (!liquifyWarpShader_) {
            CreateComputeShaderCached(liquifyWarpBilinearShaderText, sizeof(liquifyWarpBilinearShaderText) - 1,
                                      "VramLiquifyWarpBilinear", "main", nullptr, liquifyWarpShader_);
        }
        if (!liquifyWarpCb_) {
            D3D11_BUFFER_DESC d{};
            d.ByteWidth = (static_cast<UINT>(sizeof(LiquifyWarpBilinearCB)) + 15u) & ~15u;
            d.Usage = D3D11_USAGE_DYNAMIC;
            d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            CheckHr(device_->CreateBuffer(&d, nullptr, &liquifyWarpCb_));
        }
        if (needSrcPixels > liquifySrcCapPixels_) {
            const uint32_t cap = (std::max)(needSrcPixels, (std::max)(liquifySrcCapPixels_ * 2u, 65536u));
            liquifySrcSrv_.Reset();
            liquifySrcBuf_.Reset();
            D3D11_BUFFER_DESC d{};
            d.ByteWidth = static_cast<UINT>(uint64_t(cap) * sizeof(uint32_t));
            d.Usage = D3D11_USAGE_DYNAMIC;
            d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            d.StructureByteStride = sizeof(uint32_t);
            CheckHr(device_->CreateBuffer(&d, nullptr, &liquifySrcBuf_));
            CheckHr(device_->CreateShaderResourceView(liquifySrcBuf_.Get(), nullptr, &liquifySrcSrv_));
            liquifySrcCapPixels_ = cap;
        }
        if (needDstPixels > liquifyDstCapPixels_) {
            const uint32_t cap = (std::max)(needDstPixels, (std::max)(liquifyDstCapPixels_ * 2u, 65536u));
            liquifyDispSrv_.Reset();
            liquifyDispBuf_.Reset();
            liquifyOutUav_.Reset();
            liquifyOutBuf_.Reset();
            liquifyReadbackBuf_.Reset();
            {
                D3D11_BUFFER_DESC d{};
                d.ByteWidth = static_cast<UINT>(uint64_t(cap) * 2u * sizeof(int32_t));
                d.Usage = D3D11_USAGE_DYNAMIC;
                d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
                d.StructureByteStride = 2u * sizeof(int32_t);
                CheckHr(device_->CreateBuffer(&d, nullptr, &liquifyDispBuf_));
                CheckHr(device_->CreateShaderResourceView(liquifyDispBuf_.Get(), nullptr, &liquifyDispSrv_));
            }
            {
                D3D11_BUFFER_DESC d{};
                d.ByteWidth = static_cast<UINT>(uint64_t(cap) * sizeof(uint32_t));
                d.Usage = D3D11_USAGE_DEFAULT;
                d.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
                d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
                d.StructureByteStride = sizeof(uint32_t);
                CheckHr(device_->CreateBuffer(&d, nullptr, &liquifyOutBuf_));
                CheckHr(device_->CreateUnorderedAccessView(liquifyOutBuf_.Get(), nullptr, &liquifyOutUav_));
            }
            {
                D3D11_BUFFER_DESC d{};
                d.ByteWidth = static_cast<UINT>(uint64_t(cap) * sizeof(uint32_t));
                d.Usage = D3D11_USAGE_STAGING;
                d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                CheckHr(device_->CreateBuffer(&d, nullptr, &liquifyReadbackBuf_));
            }
            liquifyDstCapPixels_ = cap;
        }
    }

    struct ChunkCopyMeta {
        uint32_t slotIdx = 0;
        int32_t bandY0 = 0;
        uint64_t stagingOffset = 0;
        uint32_t byteSize = 0;
    };

    VramMemoryBudget budget_{};
    std::unique_ptr<VramTilePool> pool_;
    std::unique_ptr<VramWetTilePool> wetPool_;
    std::unique_ptr<VramUnderlayPool> underlayPool_;
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<ID3D11ComputeShader> clearShader_, updateColorMixTipShader_, rowsShader_, dab2DShader_, multiDabShader_, multiDabMipShader_;
    ComPtr<ID3D11ComputeShader> buildMip0Shader_, downsampleMipHShader_, downsampleMipVShader_, dab2DMipShader_;
    ComPtr<ID3D11ComputeShader> wetClearShader_, wetM3Shader_, wetM2Shader_, wetM1Shader_, colorMixResShader_;
    ComPtr<ID3D11ComputeShader> strokeCompositeShader_, blurGenCarryShader_;
    ComPtr<ID3D11ComputeShader> blurGenSpatialHShader_, blurGenSpatialVShader_, blurGenSpatialVChunkSumShader_;
    ComPtr<ID3D11ComputeShader> blurGenSpatialH512Shader_, blurGenSpatialH1024Shader_;
    ComPtr<ID3D11ComputeShader> liquifyWarpShader_;
    ComPtr<ID3D11SamplerState> linearClampSampler_, linearWrapSampler_;
    ComPtr<ID3D11Buffer> tilePoolBuf_, rowRingBuf_, tileMapRingBuf_, dummyMaskBuf_;
    ComPtr<ID3D11Buffer> colorMixTipStateBuf_, colorMixSampleCellsBuf_, colorMixTipUpdateCb_;
    ComPtr<ID3D11Buffer> multiTileRingBuf_, multiPairRingBuf_, multiDabRingBuf_, multiDabCb_;
    ComPtr<ID3D11Buffer> readbackBuf_[2];
    ComPtr<ID3D11Buffer> clearCb_, rowCb_, dabCb_, mipCb_, wetCb_, wetM2Cb_, wetM1Cb_, blurGenCarryCb_, blurGenSpatialCb_, colorMixResCb_;
    ComPtr<ID3D11Buffer> liquifyWarpCb_, liquifySrcBuf_, liquifyDispBuf_, liquifyOutBuf_, liquifyReadbackBuf_;
    ComPtr<ID3D11Texture2D> colorMixResTex_[2], colorMixResDummyTex_;
    ComPtr<ID3D11ShaderResourceView> colorMixResSrv_[2], colorMixResDummySrv_;
    ComPtr<ID3D11UnorderedAccessView> colorMixResUav_[2];
    uint32_t colorMixResCurIdx_ = 0u;
    bool colorMixResValid_ = false;
    ComPtr<ID3D11Buffer> wetPoolBuf_, wetReadbackBuf_[2], m1CarryBuf_, m1CarryReadbackBuf_;
    ComPtr<ID3D11Buffer> m1BlurTmpRgbaBuf_, m1BlurChunkBuf_, m1BlurPingBuf_;
    ComPtr<ID3D11Buffer> samplerAccumBuf_, samplerReadbackBuf_, perceptualLutBuf_, perceptualLut16Buf_;
    ComPtr<ID3D11Buffer> wetM2TileMapRingBuf_, underlayPoolBuf_;
    ComPtr<ID3D11Buffer> strokeCompositeCb_, strokeCompositeJobBuf_, strokeCompositeOutBuf_, strokeCompositeReadbackBuf_[2];
    ComPtr<ID3D11Buffer> destPoolBuf_, destReadbackBuf_;
    ComPtr<ID3D11UnorderedAccessView> tilePoolUav_, wetPoolUav_, samplerAccumUav_, strokeCompositeOutUav_, m1CarryUav_, colorMixTipStateUav_;
    ComPtr<ID3D11UnorderedAccessView> destPoolUav_, m1BlurTmpRgbaUav_, m1BlurChunkUav_, m1BlurPingUav_, liquifyOutUav_;
    ComPtr<ID3D11ShaderResourceView> tilePoolSrv_, wetPoolSrv_, m1CarrySrv_, rowRingSrv_, tileMapRingSrv_, dummyMaskSrv_, perceptualLutSrv_, perceptualLut16Srv_;
    ComPtr<ID3D11ShaderResourceView> colorMixTipStateSrv_, colorMixSampleCellsSrv_;
    ComPtr<ID3D11ShaderResourceView> m1BlurTmpRgbaSrv_, m1BlurChunkSrv_, m1BlurPingSrv_, liquifySrcSrv_, liquifyDispSrv_;
    ComPtr<ID3D11ShaderResourceView> multiTileRingSrv_, multiPairRingSrv_, multiDabRingSrv_;
    ComPtr<ID3D11ShaderResourceView> wetM2TileMapRingSrv_, underlayPoolSrv_, strokeCompositeJobSrv_;

    static constexpr uint32_t kMaxColorMixSampleCells = 256u;
    uintptr_t activeStrokeBaseImg_ = 0u;
    bool colorMixTipHadBase_ = false;
    std::vector<ColorMixSampleCell> colorMixSampleCellsScratch_;

    std::array<DestTileSlot, kDestPoolMaxSlots> destSlots_{};
    uint64_t destClock_ = 0;
    std::vector<uint32_t> destUploadScratch_;
    uint32_t m1BlurTmpCapPixels_ = 0;
    uint32_t m1BlurChunkCapElems_ = 0;
    uint32_t liquifySrcCapPixels_ = 0;
    uint32_t liquifyDstCapPixels_ = 0;

    std::array<CachedTex2D, kTipCacheSlots> tipCache_{};
    std::array<TipCacheSlotMeta, kTipCacheSlots> tipMeta_{};
    uint64_t tipClock_ = 0;
    std::vector<size_t> tipBudgetEvictScratch_;
    std::array<CachedTex2D, kPaperCacheSlots> paperCache_{};
    CachedTex maskCache_{};
    CachedTex blurBuf_{};
    CachedTex compositeMaskTex_{};
    uint32_t compositeOutCapPixels_ = 0;
    uint32_t m1CarryCapPixels_ = 0;
    uint32_t m1CarryReadbackCapPixels_ = 0;
    ID3D11ShaderResourceView* boundBlurSrv_ = nullptr;
    std::vector<uint64_t> m1CarryHostScratch_;
    std::vector<int32_t> compositeTileSlotsScratch_;
    std::vector<int32_t> compositeDualTileSlotsScratch_;
    std::vector<uint32_t> compositeMaskWordsScratch_;
    std::vector<StrokeCompositeTileJob> compositeJobsScratch_[2];
    std::vector<size_t> compositeTileIdxScratch_[2];
    bool maskActive_ = false;
    uint32_t pingPongThresholdTiles_ = 12u;
    HardwareCalibration calibration_{};
    TipSamplingMode tipSamplingMode_ = TipSamplingMode::Exact;
    size_t activeTipSlot_ = 0;
    size_t activePaperSlot_ = 0;
    uint64_t texClock_ = 0;

    uint32_t readbackCapacityTiles_ = 0;
    uint32_t wetReadbackCapacityTiles_ = 0;
    uint32_t rowRingCursor_ = 0;
    uint32_t tileMapRingCursor_ = 0;
    uint32_t multiTileRingCursor_ = 0;
    uint32_t multiPairRingCursor_ = 0;
    uint32_t multiDabRingCursor_ = 0;
    uint32_t wetM2TileMapRingCursor_ = 0;
    uint64_t submitSeq_ = 0;

    std::vector<Pixel> uploadScratch_;
    std::vector<Pixel16> wetUploadScratch_;
    std::vector<uint32_t> underlayUploadScratch_;
    std::vector<Row> pendingRows_;
    std::vector<uint8_t> inBatchMask_;
    std::vector<uint8_t> protectedSlotMask_;
    std::vector<uint32_t> evictAllScratch_;
    std::vector<uint32_t> evictDirtyScratch_;
    std::vector<size_t> mergedIdxScratch_;
    std::vector<size_t> fallbackIdxScratch_;
    std::vector<TileGridCell> tileGridScratch_;
    std::vector<WetM2TileGridCell> wetM2TileGridScratch_;
    std::unordered_map<TileKey, uint32_t, TileKeyHash> multiTileIdxMap_;
    std::vector<MultiUniqueTile> multiUniqueTilesScratch_;
    std::vector<MultiRawPair> multiRawPairsScratch_;
    std::vector<MultiDabTileHeader> multiHeadersScratch_;
    std::vector<MultiDabTilePair> multiPairsScratch_;
    std::vector<BatchDabItem> multiDabsScratch_;
    std::vector<uint32_t> dirtyScratch_;
    std::vector<uintptr_t> drainedBlocks_;
    std::array<uint32_t, 1> singleSlotTmp_{};
    std::vector<ChunkCopyMeta> chunkMeta_[2];
    BoundPipeline boundPipeline_ = BoundPipeline::None;
    BoundUavMode boundUav_ = BoundUavMode::None;
    ID3D11ShaderResourceView* boundTipSrv_ = nullptr;
    std::array<ID3D11ShaderResourceView*, 7> boundExtraTipSrvs_{};
    ID3D11ShaderResourceView* boundPaperSrv_ = nullptr;
    ID3D11ShaderResourceView* boundPaperMipSrv_ = nullptr;
    ID3D11ShaderResourceView* boundMaskSrv_ = nullptr;
    ID3D11ShaderResourceView* boundWetM2ResSrv_ = nullptr;
    DabDeviceStats stats_{};
};

} // namespace BrushLabVram
