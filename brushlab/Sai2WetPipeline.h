#pragma once
// Channel C / Channel A Decoupled SAI2 Vivid & Deep Wet-Mix Pipeline Module.
//
// Architectural boundary:
//   - Owns ALL late-bound cross-DLL bridge calls into CSPMODVP.dll (ZERO static imports!).
//   - Owns ALL SAI2 per-stroke state machines (cadence, geometric self-overlap, jitter filters,
//     sub-cadence smoother, spatial trail, exact 0x32300 bristle state, and Scheme 2 64x64 2D
//     Pigment Reservoir tracking & sub-texel coalescing).
//   - VramHostEngine.cpp (Channel A) retains tile management, B1-B4 barriers, D3D11 worker queue,
//     and native CSP WetM3/WetM2/WetM1 pipelines without duplicating Channel C's SAI2 math.

#include "../modules/sai2_blend/Sai2BlendMath.h"
#include "VramDabDevice.h"
#include "VramHostEngine.h"
#include "CoreModuleResolve.h"

#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <mutex>

namespace BrushLabSai2 {

// -----------------------------------------------------------------------------
// Dynamic late-bound bridge to CSPMODVP.dll (ZERO static import dependency!)
// for SAI2 Vivid (1) / Deep (2) / Multiply (3) brush blending modes & "通常化透明像素".
// -----------------------------------------------------------------------------
using CompanionGetSai2ModeFn     = uint32_t (*)();
using CompanionQuerySai2StateFn  = int32_t (*)(Sai2BlendMath::Sai2BrushStateV2*);
using CompanionQuerySai2ExtV3Fn  = int32_t (*)(Sai2BlendMath::Sai2BrushStateExtV3*);
using CompanionQueryDefocusV1Fn  = int32_t (*)(Sai2BlendMath::Sai2DefocusStateV1*);
using CompanionSetGpuActiveFn    = void (*)(int32_t);
using CompanionTryCpuStlFn       = int32_t (*)(void*, const int32_t*);
using CompanionPostNormTransFn   = int32_t (*)(void*, const int32_t*);
using CompanionNotifyStrokeEndFn = void (*)();

struct CompanionBridgeState {
    std::atomic<CompanionGetSai2ModeFn>     getMode{nullptr};
    std::atomic<CompanionQuerySai2StateFn>  queryStateV2{nullptr};
    std::atomic<CompanionQuerySai2ExtV3Fn>  queryStateV3{nullptr};
    std::atomic<CompanionQueryDefocusV1Fn>  queryDefocusV1{nullptr};
    std::atomic<CompanionSetGpuActiveFn>    setGpuActive{nullptr};
    std::atomic<CompanionTryCpuStlFn>       tryCpuStl{nullptr};
    std::atomic<CompanionPostNormTransFn>   postNormTrans{nullptr};
    std::atomic<CompanionNotifyStrokeEndFn> notifyStrokeEnd{nullptr};
    std::atomic<HMODULE>                    resolvedMod{nullptr};

    // Optional deterministic unit-test override (default OFF; used exclusively by TestApi).
    std::atomic<bool>                   testOverrideActive{false};
    std::mutex                          testOverrideMutex;
    Sai2BlendMath::Sai2BrushStateV2     testSt{};
    Sai2BlendMath::Sai2BrushStateExtV3  testExt{};
    float                               testMixSoftness = -1.0f;
    bool                                testApplyMicroGlaze = false;
    double                              testInitSpacingD = 0.0;
};

inline CompanionBridgeState& Bridge() noexcept {
    static CompanionBridgeState b{};
    return b;
}

inline void SetTestOverride(
    bool enable,
    const Sai2BlendMath::Sai2BrushStateV2& st = Sai2BlendMath::Sai2BrushStateV2{},
    const Sai2BlendMath::Sai2BrushStateExtV3& ext = Sai2BlendMath::Sai2BrushStateExtV3{},
    float mixSoftness = -1.0f,
    bool applyMicroGlaze = false,
    double initSpacingD = 0.0) noexcept
{
    auto& b = Bridge();
    std::lock_guard<std::mutex> lk(b.testOverrideMutex);
    b.testSt = st;
    b.testExt = ext;
    b.testMixSoftness = mixSoftness;
    b.testApplyMicroGlaze = applyMicroGlaze;
    b.testInitSpacingD = initSpacingD;
    b.testOverrideActive.store(enable, std::memory_order_release);
}

inline bool HasTestOverride() noexcept {
    return Bridge().testOverrideActive.load(std::memory_order_acquire);
}

inline void EnsureBridgeResolved() noexcept {
    auto& b = Bridge();
    HMODULE mod = BrushLabCoreResolve::ResolveCompanionModule();
    if (!mod) {
        if (b.resolvedMod.load(std::memory_order_relaxed) != nullptr) {
            b.getMode.store(nullptr, std::memory_order_relaxed);
            b.queryStateV2.store(nullptr, std::memory_order_relaxed);
            b.queryStateV3.store(nullptr, std::memory_order_relaxed);
            b.queryDefocusV1.store(nullptr, std::memory_order_relaxed);
            b.setGpuActive.store(nullptr, std::memory_order_relaxed);
            b.tryCpuStl.store(nullptr, std::memory_order_relaxed);
            b.postNormTrans.store(nullptr, std::memory_order_relaxed);
            b.notifyStrokeEnd.store(nullptr, std::memory_order_relaxed);
            b.resolvedMod.store(nullptr, std::memory_order_release);
        }
        return;
    }
    if (b.resolvedMod.load(std::memory_order_acquire) == mod) return;
    b.getMode.store(reinterpret_cast<CompanionGetSai2ModeFn>(GetProcAddress(mod, "CSPPlus_GetActiveSai2PaintMode")),
                    std::memory_order_release);
    b.queryStateV2.store(reinterpret_cast<CompanionQuerySai2StateFn>(GetProcAddress(mod, "CSPPlus_QuerySai2BrushStateV2")),
                         std::memory_order_release);
    b.queryStateV3.store(reinterpret_cast<CompanionQuerySai2ExtV3Fn>(GetProcAddress(mod, "CSPPlus_QuerySai2BrushStateV3")),
                         std::memory_order_release);
    b.queryDefocusV1.store(reinterpret_cast<CompanionQueryDefocusV1Fn>(GetProcAddress(mod, "CSPPlus_QuerySai2DefocusStateV1")),
                           std::memory_order_release);
    b.setGpuActive.store(reinterpret_cast<CompanionSetGpuActiveFn>(GetProcAddress(mod, "CSPPlus_SetBrushLabGpuActive")),
                         std::memory_order_release);
    b.tryCpuStl.store(reinterpret_cast<CompanionTryCpuStlFn>(GetProcAddress(mod, "CSPPlus_TryCpuSai2StrokeToLayer")),
                      std::memory_order_release);
    b.postNormTrans.store(reinterpret_cast<CompanionPostNormTransFn>(GetProcAddress(mod, "CSPPlus_PostApplyCpuNormTrans")),
                          std::memory_order_release);
    b.notifyStrokeEnd.store(reinterpret_cast<CompanionNotifyStrokeEndFn>(GetProcAddress(mod, "CSPPlus_NotifySai2StrokeEnd")),
                            std::memory_order_release);
    b.resolvedMod.store(mod, std::memory_order_release);
}

inline uint32_t QueryPaintMode() noexcept {
    auto& b = Bridge();
    if (b.testOverrideActive.load(std::memory_order_acquire)) {
        std::lock_guard<std::mutex> lk(b.testOverrideMutex);
        const uint32_t m = b.testSt.paintMode;
        return (m >= 1u && m <= 3u) ? m : 0u;
    }
    EnsureBridgeResolved();
    auto fn = b.getMode.load(std::memory_order_acquire);
    if (!fn) return 0u;
    const uint32_t m = fn();
    return (m >= 1u && m <= 3u) ? m : 0u;
}

inline void QueryStateV2(Sai2BlendMath::Sai2BrushStateV2& out) noexcept {
    out = Sai2BlendMath::Sai2BrushStateV2{};
    auto& b = Bridge();
    if (b.testOverrideActive.load(std::memory_order_acquire)) {
        std::lock_guard<std::mutex> lk(b.testOverrideMutex);
        out = b.testSt;
        if (out.paintMode > 3u) out.paintMode = 0u;
        return;
    }
    EnsureBridgeResolved();
    if (auto fn = b.queryStateV2.load(std::memory_order_acquire)) {
        if (fn(&out) != 0) {
            if (out.paintMode > 3u) out.paintMode = 0u;
            return;
        }
        out = Sai2BlendMath::Sai2BrushStateV2{};
    }
    // Graceful fallback if an older CSPMODVP.dll without V2 export is loaded.
    const uint32_t m = QueryPaintMode();
    out.paintMode = m;
    if (m != 0u) {
        out.flags = Sai2BlendMath::kStateFlagSelfMix | Sai2BlendMath::kStateFlagSoftOpaqueAuto;
    }
}

inline void QueryStateV3(Sai2BlendMath::Sai2BrushStateExtV3& out) noexcept {
    out = Sai2BlendMath::Sai2BrushStateExtV3{};
    auto& b = Bridge();
    if (b.testOverrideActive.load(std::memory_order_acquire)) {
        std::lock_guard<std::mutex> lk(b.testOverrideMutex);
        out = b.testExt;
        return;
    }
    EnsureBridgeResolved();
    if (auto fn = b.queryStateV3.load(std::memory_order_acquire)) {
        if (fn(&out) != 0 && out.structSize >= sizeof(Sai2BlendMath::Sai2BrushStateExtV3)) {
            return;
        }
        out = Sai2BlendMath::Sai2BrushStateExtV3{};
    }
}

inline uint32_t QueryActiveMaterialDefocusPct() noexcept {
    EnsureBridgeResolved();
    auto fn = Bridge().queryDefocusV1.load(std::memory_order_acquire);
    if (!fn) return 0u;
    Sai2BlendMath::Sai2DefocusStateV1 ds{};
    if (fn(&ds) == 0) return 0u;
    constexpr uint32_t kNeed = Sai2BlendMath::kDefocusFlagEnabled |
                               Sai2BlendMath::kDefocusFlagApplyToMaterial |
                               Sai2BlendMath::kDefocusFlagIsMaterialTip;
    if ((ds.flags & kNeed) != kNeed || ds.defocusPct == 0u) return 0u;
    return (ds.defocusPct > 100u) ? 100u : ds.defocusPct;
}

inline float QueryActiveMixSoftness01(bool* outApplyMicroGlaze = nullptr, double* outInitSpacingD = nullptr) noexcept {
    if (outApplyMicroGlaze) *outApplyMicroGlaze = false;
    if (outInitSpacingD)    *outInitSpacingD    = 0.0;
    auto& b = Bridge();
    if (b.testOverrideActive.load(std::memory_order_acquire)) {
        std::lock_guard<std::mutex> lk(b.testOverrideMutex);
        if (outApplyMicroGlaze) *outApplyMicroGlaze = b.testApplyMicroGlaze;
        if (outInitSpacingD)    *outInitSpacingD    = b.testInitSpacingD;
        return b.testMixSoftness;
    }
    EnsureBridgeResolved();
    auto fn = b.queryDefocusV1.load(std::memory_order_acquire);
    if (!fn) return -1.0f;
    Sai2BlendMath::Sai2DefocusStateV1 ds{};
    if (fn(&ds) == 0) return -1.0f;
    if (outApplyMicroGlaze) *outApplyMicroGlaze = Sai2BlendMath::ShouldApplySai2MicroGlaze(ds);
    if (outInitSpacingD)    *outInitSpacingD    = Sai2BlendMath::ExtractSai2DefocusSpacingD(ds);
    return Sai2BlendMath::ExtractSai2MixSoftness01(ds);
}

inline void NotifyBrushLabGpuActive(bool active) noexcept {
    EnsureBridgeResolved();
    if (auto fn = Bridge().setGpuActive.load(std::memory_order_acquire)) {
        fn(active ? 1 : 0);
    }
}

inline bool TryCpuSai2StrokeToLayer(void* comp, const int32_t* rect) noexcept {
    EnsureBridgeResolved();
    auto fn = Bridge().tryCpuStl.load(std::memory_order_acquire);
    return fn && (fn(comp, rect) != 0);
}

inline bool PostApplyCpuNormTrans(void* comp, const int32_t* rect) noexcept {
    EnsureBridgeResolved();
    auto fn = Bridge().postNormTrans.load(std::memory_order_acquire);
    return fn && (fn(comp, rect) != 0);
}

inline void NotifyStrokeEnd() noexcept {
    EnsureBridgeResolved();
    if (auto fn = Bridge().notifyStrokeEnd.load(std::memory_order_acquire)) {
        fn();
    }
}

// -----------------------------------------------------------------------------
// Per-dab snapshot passed from FillCommonWetM2Desc to CommitWetM2Locked.
// -----------------------------------------------------------------------------
struct WetM2CommitSnapshot {
    Sai2BlendMath::Sai2BrushStateV2     st{};
    Sai2BlendMath::Sai2BrushStateExtV3  ext{};
    float    mixSoftness = -1.0f;
    bool     needSample = false;
    bool     consumedPickup = false;
    bool     hasExactGeom = false;
    int32_t  cL = 0, cT = 0, cR = 0, cB = 0;
    double   curCx = 0.0, curCy = 0.0, curDiam = 4.0;
};

// -----------------------------------------------------------------------------
// Decoupled SAI2 Vivid / Deep Wet-Mix & Scheme 2 2D Reservoir Controller.
// Thread-safe via internal mutex_; strictly leaf-locked (never acquires hostMutex_).
// -----------------------------------------------------------------------------
class WetController {
public:
    static double ComputeCadenceD(const Sai2BlendMath::Sai2BrushStateExtV3& ext, double diam, float overlapW = 0.0f) noexcept {
        (void)overlapW;
        return Sai2BlendMath::ComputeSai2EffectiveCadenceD(ext, diam);
    }

    void SetLastAlphaWriteEnabled(uint32_t enabled) noexcept {
        lastAlphaWriteEnabled_.store(enabled ? 1u : 0u, std::memory_order_release);
    }

    uint32_t LastAlphaWriteEnabled() const noexcept {
        return lastAlphaWriteEnabled_.load(std::memory_order_acquire);
    }

    void ClearLastPaintMode() noexcept {
        lastPaintMode_.store(0u, std::memory_order_relaxed);
    }

    void RecordShortCircuitTelemetry(uint32_t paintMode, uint32_t flags) noexcept {
        lastPaintMode_.store(paintMode, std::memory_order_relaxed);
        lastLinkSliders_.store((flags & Sai2BlendMath::kStateFlagLinkCspSliders) != 0u, std::memory_order_relaxed);
    }

    void RecordPickupShortCircuit() noexcept {
        std::lock_guard<std::mutex> sl(mutex_);
        lastPaintMode_.store(dabState_.paintMode, std::memory_order_relaxed);
        lastLinkSliders_.store((dabState_.flags & Sai2BlendMath::kStateFlagLinkCspSliders) != 0u, std::memory_order_relaxed);
    }

    void ResetTelemetry() noexcept {
        lastPaintMode_.store(0u, std::memory_order_relaxed);
        wetDabs_.store(0u, std::memory_order_relaxed);
        lastBlendingPct_.store(0u, std::memory_order_relaxed);
        lastPersistPct_.store(0u, std::memory_order_relaxed);
        lastLinkSliders_.store(false, std::memory_order_relaxed);
        lastFgRgb_.store(0u, std::memory_order_relaxed);
        lastPaintRgb_.store(0u, std::memory_order_relaxed);
        reservoirCoalescedSkips_.store(0u, std::memory_order_relaxed);
    }

    void FillStatus(BrushLabVramHost::Status& s) const noexcept {
        s.sai2PaintMode = lastPaintMode_.load(std::memory_order_relaxed);
        s.sai2WetDabs = wetDabs_.load(std::memory_order_relaxed);
        s.sai2BlendingPct = lastBlendingPct_.load(std::memory_order_relaxed);
        s.sai2PersistPct = lastPersistPct_.load(std::memory_order_relaxed);
        s.sai2LinkSliders = lastLinkSliders_.load(std::memory_order_relaxed);
        s.sai2LastFgRgb = lastFgRgb_.load(std::memory_order_relaxed);
        s.sai2LastPaintRgb = lastPaintRgb_.load(std::memory_order_relaxed);
    }

    void ResetStroke() noexcept {
        std::lock_guard<std::mutex> sl(mutex_);
        solidCadence_.Reset();
        wetCadence_.Reset();
        wetOverlap_.Reset();
        paintAmtFilter_.Reset();
        alphaAmtFilter_.Reset();
        smoother_.Reset();
        lookahead_.Reset();
        trail_.Reset();
        exact_.Reset();
        lastCtx_ = nullptr;
        lastAlphaImg_ = nullptr;
        lastColorImg_ = nullptr;
        lastUnderlayImg_ = nullptr;
        pendingPickupValid_ = false;
        pendingPickupHasSample_ = false;
        pendingPickupDelta_ = {};
        pendingPickupHasExactGeom_ = false;
        dabConsumedPickup_ = false;
        prevOverlapW_ = 0.0f;
        dabNeedSample_ = false;
        hasExactGeom_ = false;
        hasPrevPaintPos_ = false;
        resHasPrev_ = false;
        resCoalescedStreak_ = 0u;
        dabResCoalesced_ = false;
        hasEmaStepD_ = false;
        // Preserve lastSolidOpacity15_ & lastAlphaWriteEnabled_ across strokes of the same subtool.
        strokeEpochTag_ = (strokeEpochTag_ == 0xFFFFFFFFu) ? 1u : (strokeEpochTag_ + 1u);
    }

    void PrepareSolidTipUpdate(
        const Sai2BlendMath::Sai2BrushStateV2& st,
        uint32_t fgBgr, uint32_t inkDensity15, uint32_t targetAlpha15, bool maxMode,
        int32_t cL, int32_t cT, int32_t cR, int32_t cB,
        bool inStrokeFlushFinish, bool mockMode,
        bool& outTipUpdate, BrushLabVram::Sai2TipUpdateJob& outJob) noexcept
    {
        outTipUpdate = false;
        outJob = {};
        if (st.paintMode == 0u || (st.flags & Sai2BlendMath::kStateFlagSelfMix) == 0u || cR <= cL || cB <= cT) {
            return;
        }
        Sai2BlendMath::Sai2BrushStateExtV3 ext{};
        if (!mockMode || HasTestOverride()) QueryStateV3(ext);
        std::lock_guard<std::mutex> sl(mutex_);
        if (st.strokeResetEpoch != lastSubtoolEpoch_) {
            lastSolidOpacity15_ = 32768u;
            lastAlphaWriteEnabled_.store(1u, std::memory_order_release);
            lastSubtoolEpoch_ = st.strokeResetEpoch;
        }

        const double cx = 0.5 * (double(cL) + double(cR));
        const double cy = 0.5 * (double(cT) + double(cB));
        const double diam = (std::max)(4.0, 0.5 * (double(cR - cL) + double(cB - cT)));
        const double baseCadenceD = Sai2BlendMath::GetSai2CadenceD(ext);
        double cadenceD = baseCadenceD;
        if ((ext.extFlags & Sai2BlendMath::kExtFlagDiamCadence) != 0u && ext.minCadenceDQ15 > 0u) {
            cadenceD = Sai2BlendMath::ComputeSai2StepD(
                diam, double(ext.minCadenceDQ15) * (1.0 / 32768.0), baseCadenceD);
        }
        bool doReset = false;
        float steps = 1.0f;
        if (!solidCadence_.CheckDab(st.paintMode, st.strokeResetEpoch, cx, cy, diam, doReset, steps, cadenceD)) {
            return;
        }
        if (doReset) {
            strokeEpochTag_ = (strokeEpochTag_ == 0xFFFFFFFFu) ? 1u : (strokeEpochTag_ + 1u);
        }
        const float blending    = Sai2BlendMath::GetSai2Blending01(st);
        const float dilution    = Sai2BlendMath::GetSai2Dilution01(ext);
        const float persistence = Sai2BlendMath::GetSai2Persistence01(st);
        const float minPressure = Sai2BlendMath::GetSai2MinPressure01(ext);
        const float inkF        = Sai2BlendMath::Clamp01(float(inkDensity15) * (1.0f / 32768.0f));
        const float taF         = Sai2BlendMath::Clamp01(float(targetAlpha15) * (1.0f / 32768.0f));
        const float pressure    = maxMode ? inkF : Sai2BlendMath::Clamp01(inkF * taF);
        const float maxAlpha    = maxMode ? taF : 1.0f;

        const bool softOpaqueCap   = Sai2BlendMath::ResolveSoftOpaqueCap(st, /*isWatercolorTool=*/false);
        const bool preserveOpacity = (lastAlphaWriteEnabled_.load(std::memory_order_acquire) == 0u);
        const bool keepOpacity     = (st.flags & Sai2BlendMath::kStateFlagKeepOpacity) != 0u;
        const bool wcD0Fill        = (ext.extFlags & Sai2BlendMath::kExtFlagWcD0Fill) != 0u;
        const bool strokeEndFlush  = ((ext.extFlags & Sai2BlendMath::kExtFlagStrokeEndFlush) != 0u) && inStrokeFlushFinish;
        const bool pressureBlend   = (st.flags & Sai2BlendMath::kStateFlagPressureBlend) != 0u;
        const bool pressureDilute  = (st.flags & Sai2BlendMath::kStateFlagPressureDilute) != 0u;
        const bool transparentFg   = (st.flags & Sai2BlendMath::kStateFlagTransparentFg) != 0u;

        uint32_t tipFlags = 0u;
        if (softOpaqueCap)   tipFlags |= 1u;
        if (preserveOpacity) tipFlags |= 2u;
        if (keepOpacity)     tipFlags |= 4u;
        if (wcD0Fill)        tipFlags |= 8u;
        if (strokeEndFlush)  tipFlags |= 16u;
        if (pressureBlend)   tipFlags |= 32u;
        if (pressureDilute)  tipFlags |= 64u;
        if (transparentFg)   tipFlags |= 128u;

        const uint32_t effStrokeOp15 = (ext.subToolOpacity15 != 0u && ext.subToolOpacity15 <= 32768u)
            ? ext.subToolOpacity15
            : lastSolidOpacity15_;

        outTipUpdate = true;
        outJob.clipX = cL;
        outJob.clipY = cT;
        outJob.width = static_cast<uint32_t>(cR - cL);
        outJob.height = static_cast<uint32_t>(cB - cT);
        outJob.mode = st.paintMode;
        outJob.fgColorBgr = fgBgr & 0x00FFFFFFu;
        outJob.resetState = doReset ? 1u : 0u;
        outJob.strokeOpacity15 = effStrokeOp15;
        outJob.blending = blending;
        outJob.dilution = dilution;
        outJob.persistence = persistence;
        outJob.steps = steps;
        outJob.epochTag = strokeEpochTag_;
        outJob.tipFlags = tipFlags;
        outJob.pressure = pressure;
        outJob.minPressure = minPressure;
        outJob.maxAlpha = maxAlpha;
    }

    // Populates all SAI2 fields of DabWetM2Desc (both Scheme 2 2D Reservoir & Scheme 1 Hybrid)
    // and records per-dab snapshot state for CommitWetM2Locked.
    void PopulateWetM2Desc(
        void* ctx, void* alphaImg, void* colorImg, void* underlayImg,
        int32_t cL, int32_t cT, int32_t cR, int32_t cB,
        bool hasExactGeom, double exactCx, double exactCy, double exactDiam,
        float tipMeanAlpha,
        float tipHalfW, float tipHalfH,
        float tipBasisUx, float tipBasisUy, bool tipFlipV,
        bool colorPickupOnly, bool maxMode,
        uint32_t targetAlpha, uint32_t mainR8, uint32_t mainG8, uint32_t mainB8,
        uint32_t paintAmt, uint32_t liveParams280,
        bool mockMode, bool inStrokeFlushFinish,
        BrushLabVram::DabWetM2Desc& d) noexcept
    {
        Sai2BlendMath::Sai2BrushStateV2 st{};
        Sai2BlendMath::Sai2BrushStateExtV3 ext{};
        float mixSoftness = -1.0f;
        bool applyMicroGlaze = false;
        double initSpacingD = 0.0;
        if (!mockMode || HasTestOverride()) {
            QueryStateV2(st);
            if (st.paintMode != 0u) {
                QueryStateV3(ext);
                mixSoftness = QueryActiveMixSoftness01(&applyMicroGlaze, &initSpacingD);
            }
        }

        std::lock_guard<std::mutex> sl(mutex_);
        dabState_ = st;
        dabExt_ = ext;
        dabMixSoftness_ = mixSoftness;
        dabApplyMicroGlaze_ = applyMicroGlaze;
        dabInitSpacingD_ = initSpacingD;
        SyncWetEpochLocked(dabState_, ctx, alphaImg, colorImg, underlayImg);
        curCL_ = cL; curCT_ = cT; curCR_ = cR; curCB_ = cB;
        hasExactGeom_ = hasExactGeom;
        curCx_ = hasExactGeom ? exactCx : (0.5 * (double(cL) + double(cR)));
        curCy_ = hasExactGeom ? exactCy : (0.5 * (double(cT) + double(cB)));
        curDiam_ = hasExactGeom
            ? (std::max)(4.0, exactDiam)
            : (std::max)(4.0, 0.5 * (double(cR - cL) + double(cB - cT)));
        dabNeedSample_ = false;
        dabConsumedPickup_ = false;
        d.sai2PaintMode = dabState_.paintMode;
        if (d.sai2PaintMode == 0u) return;

        // Vivid/Deep live directly under 基色混合 (0x0438 -> underlying 2=叠色/WetM2):
        // bypass CSP Perceptual (知觉) LMS blend, Natural Media optical/wet-edge overlays (P1-2),
        // and native CSP sampRGB double-blending so GPU matches 0x32300 CPU color math 0-LSB.
        d.perceptualMode = 0u;
        d.tipPerceptual = 0u;
        d.naturalMediaMode = 0u;
        d.sampA = 0u;
        d.sampW = 0u;

        const bool useRes2D = (dabExt_.extFlags & Sai2BlendMath::kExtFlagReservoir2D) != 0u;
        float ovW = 0.0f;
        bool needSample = false;
        double effCadD = Sai2BlendMath::GetSai2CadenceD(dabExt_);
        if (useRes2D) {
            ovW = wetOverlap_.PeekOverlapWeight(curCx_, curCy_, curDiam_);
            needSample = false;
            dabConsumedPickup_ = false;
        } else if (!colorPickupOnly && pendingPickupValid_) {
            const auto pickupDelta = pendingPickupDelta_;
            const bool pickupHasSample = pendingPickupHasSample_;
            const int32_t pCL = pendingPickupCL_, pCT = pendingPickupCT_;
            const int32_t pCR = pendingPickupCR_, pCB = pendingPickupCB_;
            const bool pHasGeom = pendingPickupHasExactGeom_;
            const double pCx = pendingPickupCx_, pCy = pendingPickupCy_, pDiam = pendingPickupDiam_;
            const uint32_t pBright = pendingPickupSampBright_;
            pendingPickupValid_ = false;
            pendingPickupHasSample_ = false;
            pendingPickupDelta_ = {};

            const float inkF = Sai2BlendMath::Clamp01(float(d.inkDensity) * (1.0f / 32768.0f));
            const float taF  = Sai2BlendMath::Clamp01(float(targetAlpha) * (1.0f / 32768.0f));
            const float livePress = maxMode ? inkF : Sai2BlendMath::Clamp01(inkF * taF);
            const float maxAlpha  = maxMode ? taF : 1.0f;
            const uint32_t livePaintAmt15 = Sai2BlendMath::UnpackWetM2LinearPaintAmt15(
                liveParams280,
                (dabExt_.extFlags & Sai2BlendMath::kExtFlagLivePaintAmt) != 0u,
                paintAmt);
            const uint32_t liveAlphaAmt15 =
                ((dabExt_.extFlags & Sai2BlendMath::kExtFlagLiveAlphaAmt) != 0u)
                    ? Sai2BlendMath::UnpackWetM2AlphaAmt15(liveParams280)
                    : 0xFFFFFFFFu;
            AdvanceWetFromDeltaLocked(
                dabState_, dabExt_, /*isWatercolorTool=*/false,
                pCL, pCT, pCR, pCB, pHasGeom, pCx, pCy, pDiam,
                static_cast<uint16_t>(mainR8 * 257u),
                static_cast<uint16_t>(mainG8 * 257u),
                static_cast<uint16_t>(mainB8 * 257u),
                pickupDelta, false, pBright,
                livePress, maxAlpha, livePaintAmt15,
                pickupHasSample, /*useSelfOverlapGating=*/true, liveAlphaAmt15,
                /*countTelemetryDab=*/false, inStrokeFlushFinish, dabMixSoftness_);
            dabConsumedPickup_ = true;
            ovW = prevOverlapW_;
            effCadD = ComputeCadenceD(dabExt_, curDiam_, ovW);
            needSample = false;
        } else {
            ovW = wetOverlap_.PeekOverlapWeight(curCx_, curCy_, curDiam_);
            effCadD = ComputeCadenceD(dabExt_, curDiam_, ovW);
            // Cadence-gate Scheme 1 colorPickupOnly passes too (after Dab 0): non-cadence
            // pickup passes previously forced 36 B GPU->CPU Map(READ) stalls only for
            // AdvanceWetFromDeltaLocked::CheckDab to discard them!
            needSample = !exact_.valid ||
                         wetCadence_.PeekDab(d.sai2PaintMode, dabState_.strokeResetEpoch,
                                             curCx_, curCy_, curDiam_, effCadD);
        }
        dabNeedSample_ = needSample;
        const uint32_t stW15 = Sai2BlendMath::FloatToU15(ovW);
        d.sai2ExtraFlags = ((dabState_.flags & Sai2BlendMath::kStateFlagNormTrans) ? 1u : 0u) |
                           ((dabState_.flags & Sai2BlendMath::kStateFlagSelfMix) ? 2u : 0u) |
                           8u;
        d.samplerEnabled = needSample ? 1u : 0u;
        d.samplerPerceptual = 0u;
        d.sai2Pad = (stW15 << 16);

        if (colorPickupOnly) {
            d.sai2CarryRG = 0u;
            d.sai2CarryBW = 0u;
            d.sai2TailRG = 0u;
            d.sai2TailBK = 0u;
            d.sai2GradOriginX = 0.0f;
            d.sai2GradOriginY = 0.0f;
            d.sai2GradDirX = 0.0f;
            d.sai2GradDirY = 0.0f;
            d.sai2HybridLocalW15 = 0u;
            d.sai2HybridFlags = 0u;
            return;
        }

        const float inkF = Sai2BlendMath::Clamp01(float(d.inkDensity) * (1.0f / 32768.0f));
        const float taF  = Sai2BlendMath::Clamp01(float(targetAlpha) * (1.0f / 32768.0f));
        const float livePress = maxMode ? inkF : Sai2BlendMath::Clamp01(inkF * taF);
        const float effTipDens = Sai2BlendMath::Clamp01(tipMeanAlpha);
        const float effInkForGlaze = Sai2BlendMath::Clamp01(inkF * ((effTipDens > 0.05f) ? effTipDens : 0.05f));
        constexpr uint32_t colorFlowQ15 = 32768u;
        uint32_t microGlazeQ15 = 32768u;
        if (hasPrevPaintPos_) {
            const double distPx = std::hypot(curCx_ - prevPaintCx_, curCy_ - prevPaintCy_);
            const double stepD = distPx / (std::max)(4.0, curDiam_);
            if (dabApplyMicroGlaze_ && dabMixSoftness_ >= 0.0f) {
                const double effStepD = (stepD >= 0.45)
                    ? stepD
                    : (hasEmaStepD_ ? (0.5 * emaStepD_ + 0.5 * stepD) : stepD);
                emaStepD_ = effStepD;
                hasEmaStepD_ = (stepD < 0.45);
                microGlazeQ15 = Sai2BlendMath::ComputeSai2MicroGlazeScaleQ15(
                    dabMixSoftness_, effStepD, effInkForGlaze);
            } else {
                hasEmaStepD_ = false;
            }
        } else {
            if (dabApplyMicroGlaze_ && dabMixSoftness_ >= 0.0f) {
                const double stepD0 = (dabInitSpacingD_ > 1e-4)
                    ? dabInitSpacingD_
                    : Sai2BlendMath::ComputeSai2DefocusSpacingD(dabMixSoftness_);
                emaStepD_ = stepD0;
                hasEmaStepD_ = (stepD0 < 0.45);
                microGlazeQ15 = Sai2BlendMath::ComputeSai2MicroGlazeScaleQ15(
                    dabMixSoftness_, stepD0, effInkForGlaze);
            } else {
                hasEmaStepD_ = false;
            }
        }
        prevPaintCx_ = curCx_;
        prevPaintCy_ = curCy_;
        hasPrevPaintPos_ = true;

        float blending = Sai2BlendMath::GetSai2Blending01(dabState_);
        if ((dabState_.flags & Sai2BlendMath::kStateFlagLinkCspSliders) != 0u &&
            (dabState_.flags & Sai2BlendMath::kStateFlagHasSubToolOvr) == 0u) {
            if (useRes2D && paintAmtFilter_.hasObs && paintAmtFilter_.jitterEma > 0.05f) {
                blending = Sai2BlendMath::Clamp01(1.0f - paintAmtFilter_.slowEma);
            } else if (!useRes2D && lookahead_.valid && paintAmtFilter_.jitterEma > 0.05f) {
                blending = lookahead_.blending;
            } else {
                const uint32_t livePaintAmt15 = Sai2BlendMath::UnpackWetM2LinearPaintAmt15(
                    liveParams280,
                    (dabExt_.extFlags & Sai2BlendMath::kExtFlagLivePaintAmt) != 0u,
                    paintAmt);
                if (livePaintAmt15 <= 32768u) {
                    blending = Sai2BlendMath::Clamp01(1.0f - float(livePaintAmt15) * (1.0f / 32768.0f));
                }
            }
        }
        const float persistence = Sai2BlendMath::GetSai2Persistence01(dabState_);
        const float pEff = Sai2BlendMath::ComputeSai2PressureEff(
            livePress, Sai2BlendMath::GetSai2MinPressure01(dabExt_));
        const bool pBlend = (dabState_.flags & Sai2BlendMath::kStateFlagPressureBlend) != 0u;
        const bool pDilute = (dabState_.flags & Sai2BlendMath::kStateFlagPressureDilute) != 0u;
        const bool softCap = Sai2BlendMath::ResolveSoftOpaqueCap(dabState_, /*isWatercolorTool=*/false);
        const float softFactor = softCap ? (1.0f - ((blending > 0.5f) ? 0.5f : blending)) : 1.0f;
        const float kLoadBase = Sai2BlendMath::Clamp01(
            std::pow(1.0f - blending, 1.6f) * (pBlend ? pEff : 1.0f));
        const float kLoad = Sai2BlendMath::Clamp01(kLoadBase * softFactor);
        const uint32_t kLoadQ15 = Sai2BlendMath::FloatToU15(kLoad);

        if (useRes2D) {
            const bool isFirstDab = !resHasPrev_;
            const double diam = (std::max)(4.0, curDiam_);
            const double distPx = isFirstDab
                ? 0.0
                : std::hypot(curCx_ - resPrevCx_, curCy_ - resPrevCy_);
            const double resStepD = distPx / diam;
            float dilution = Sai2BlendMath::GetSai2Dilution01(dabExt_);
            if ((dabExt_.extFlags & Sai2BlendMath::kExtFlagLiveAlphaAmt) != 0u &&
                (dabState_.flags & Sai2BlendMath::kStateFlagLinkCspSliders) != 0u &&
                (dabState_.flags & Sai2BlendMath::kStateFlagHasSubToolOvr) == 0u) {
                if (alphaAmtFilter_.hasObs && alphaAmtFilter_.jitterEma > 0.05f) {
                    dilution = Sai2BlendMath::Clamp01(1.0f - alphaAmtFilter_.slowEma);
                } else {
                    const uint32_t liveAlphaAmt15 = Sai2BlendMath::UnpackWetM2AlphaAmt15(liveParams280);
                    if (liveAlphaAmt15 <= 32768u) {
                        dilution = Sai2BlendMath::Clamp01(1.0f - float(liveAlphaAmt15) * (1.0f / 32768.0f));
                    }
                }
            }
            const float kDilute = Sai2BlendMath::Clamp01(
                std::pow(1.0f - dilution, 1.6f) * (pDilute ? pEff : 1.0f));
            const float kPers1 = std::pow(1.0f - persistence, 2.4f);
            const float refBatchCount = (dabMixSoftness_ >= 0.0f)
                ? Sai2BlendMath::ComputeSai2DefocusBatchCount(dabMixSoftness_)
                : Sai2BlendMath::kSai2RefBatchCount;
            const double refSpanD = (dabMixSoftness_ >= 0.0f)
                ? Sai2BlendMath::ComputeSai2DefocusBatchSpanD(dabMixSoftness_)
                : Sai2BlendMath::kSai2RefBatchSpanD;
            const float kPersBatch = Sai2BlendMath::ComputeSai2BatchPersistence(kPers1, refBatchCount);
            const float f0 = (dabMixSoftness_ >= 0.0f)
                ? Sai2BlendMath::ComputeSai2DefocusWakeBase(livePress, dabMixSoftness_)
                : Sai2BlendMath::ComputeSai2DiskWakeBase(livePress);
            const float fbScale = Sai2BlendMath::ComputeSai2FeedbackRateScale(f0, dabMixSoftness_);
            const float dt = isFirstDab
                ? 1.0f
                : static_cast<float>((std::min)(21.0, resStepD / (std::max)(0.05, refSpanD)));
            const bool preserveOpacity = (lastAlphaWriteEnabled_.load(std::memory_order_acquire) == 0u);
            const bool transparentFg = (dabState_.flags & Sai2BlendMath::kStateFlagTransparentFg) != 0u;
            const float alphaRgb = transparentFg
                ? Sai2BlendMath::Clamp01(1.0f - f0 * (1.0f - kDilute))
                : Sai2BlendMath::Clamp01(1.0f - f0 * (1.0f - kLoad));
            const float alphaA = Sai2BlendMath::Clamp01(1.0f - f0 * (1.0f - kDilute));
            const float kpRgb = isFirstDab
                ? 1.0f
                : Sai2BlendMath::ComputeSai2BlendedSubstepPersistence(kPersBatch, alphaRgb, dt, ovW, fbScale);
            const float kpA = isFirstDab
                ? 1.0f
                : Sai2BlendMath::ComputeSai2BlendedSubstepPersistence(kPersBatch, alphaA, dt, ovW, fbScale);
            const float userDiff01 = Sai2BlendMath::GetSai2ReservoirDiffusion01(dabExt_);
            const float diffRate = Sai2BlendMath::ComputeSai2ReservoirDiffusionRate(
                dabMixSoftness_, userDiff01);
            const float diffW = isFirstDab
                ? 0.0f
                : Sai2BlendMath::ComputeSai2ReservoirDiffusionWeight(resStepD, diffRate);
            const bool useLocalBristle = (dabExt_.extFlags & Sai2BlendMath::kExtFlagReservoirLocal) != 0u;
            const bool useWholeFootprint = !useLocalBristle;
            const double travelD = wetOverlap_.TotalArcD(curCx_, curCy_, diam);
            const float startRamp = (dabMixSoftness_ >= 0.0f)
                ? Sai2BlendMath::ComputeSai2StrokeStartWakeRamp(travelD)
                : 1.0f;
            const float ovClamped = Sai2BlendMath::Clamp01(ovW);
            const float wWake = useWholeFootprint ? ((1.0f - ovClamped) * f0 * startRamp) : 0.0f;
            const uint32_t wWake15 = Sai2BlendMath::FloatToU15(wWake);
            const float maxAlpha = maxMode ? taF : 1.0f;

            const float fallbackHalf = Sai2BlendMath::ComputeSai2ReservoirHalfSpanPx(diam);
            const float resHalfW = (tipHalfW >= 2.0f) ? tipHalfW : fallbackHalf;
            const float resHalfH = (tipHalfH >= 2.0f) ? tipHalfH : resHalfW;
            const float bLen = std::hypot(tipBasisUx, tipBasisUy);
            const float resUx = (bLen > 1e-5f) ? (tipBasisUx / bLen) : 1.0f;
            const float resUy = (bLen > 1e-5f) ? (tipBasisUy / bLen) : 0.0f;
            const uint32_t curMainRgb = (mainR8 & 0xFFu) | ((mainG8 & 0xFFu) << 8) | ((mainB8 & 0xFFu) << 16);

            // Sub-texel reservoir coalescing (keeps BoundPipeline::WetM2 hot on dense small-spacing dabs).
            bool canCoalesceRes = false;
            if (!isFirstDab && resCoalescedStreak_ < 6u) {
                const double minAxisDiam = 2.0 * (std::min)(double(resHalfW), double(resHalfH));
                const double subTexelThresh = (std::max)(0.5, minAxisDiam / 64.0);
                const float dotBasis = resUx * resLastUx_ + resUy * resLastUy_;
                const bool sameAngle = (tipFlipV == resLastFlipV_) && (dotBasis >= 0.999f);
                const bool sameSize =
                    (std::fabs(resHalfW - resLastHalfW_) <= (std::max)(0.5f, resLastHalfW_ * 0.02f)) &&
                    (std::fabs(resHalfH - resLastHalfH_) <= (std::max)(0.5f, resLastHalfH_ * 0.02f));
                const bool samePaint =
                    (curMainRgb == resLastMainRgb_) &&
                    (std::fabs(kLoadBase - resLastKLoad_) <= 0.015f) &&
                    (std::fabs(kDilute - resLastKDilute_) <= 0.015f) &&
                    (std::abs(int(stW15) - int(resLastStW15_)) <= 512);
                if (distPx < subTexelThresh && sameAngle && sameSize && samePaint) {
                    canCoalesceRes = true;
                }
            }
            dabResCoalesced_ = canCoalesceRes;
            dabResHalfW_ = resHalfW;
            dabResHalfH_ = resHalfH;
            dabResUx_ = resUx;
            dabResUy_ = resUy;
            dabResFlipV_ = tipFlipV;
            dabResMainRgb_ = curMainRgb;
            dabResStW15_ = stW15;
            dabResKLoad_ = kLoadBase;
            dabResKDilute_ = kDilute;
            dabResBlendingPct_ = static_cast<uint32_t>(blending * 100.0f + 0.5f);
            dabResPersistPct_ = static_cast<uint32_t>(persistence * 100.0f + 0.5f);

            d.sai2CarryRG = 0u;
            d.sai2CarryBW = (colorFlowQ15 << 16);
            d.sai2Pad = (stW15 << 16) | 32768u;
            d.sai2TailRG = 0u;
            d.sai2TailBK = (kLoadQ15 << 16);
            d.sai2GradOriginX = static_cast<float>(curCx_);
            d.sai2GradOriginY = static_cast<float>(curCy_);
            d.sai2GradDirX = 0.0f;
            d.sai2GradDirY = 0.0f;
            d.sai2HybridLocalW15 = 0u;
            d.sai2HybridFlags = 1u |
                (isFirstDab ? 2u : 0u) |
                (softCap ? 4u : 0u) |
                (preserveOpacity ? 8u : 0u) |
                (transparentFg ? 16u : 0u);
            d.sai2ResHalfSpan = resHalfW;
            d.sai2ResKpRgb = kpRgb;
            d.sai2ResKpA = kpA;
            d.sai2ResDiffW = diffW;
            d.sai2ResKLoad = kLoadBase;
            d.sai2ResKDilute = kDilute;
            d.sai2ResBlending = blending;
            d.sai2ResMaxAlpha = maxAlpha;
            d.sai2ResHalfH = resHalfH;
            d.sai2ResBasisUx = resUx;
            d.sai2ResBasisUy = resUy;
            d.sai2ResFlags = (canCoalesceRes ? 1u : 0u) |
                             (tipFlipV ? 2u : 0u) |
                             (useWholeFootprint ? 4u : 0u) |
                             ((wWake15 & 0xFFFFu) << 16);
        } else if (exact_.valid) {
            uint16_t useR16 = exact_.paintR16;
            uint16_t useG16 = exact_.paintG16;
            uint16_t useB16 = exact_.paintB16;
            uint16_t useA15 = exact_.paintAlpha15;
            if (smoother_.valid) {
                const double distD = dabConsumedPickup_
                    ? 0.0
                    : wetCadence_.UnclampedDistanceD(curCx_, curCy_, curDiam_);
                Sai2BlendMath::EvalSai2PredictiveColor(
                    smoother_, distD, effCadD,
                    exact_, lookahead_,
                    useR16, useG16, useB16, useA15);
            }
            trail_.Update(curCx_, curCy_, curDiam_, useR16, useG16, useB16);
            // Disable per-pixel underlay hybridLocalW15 (0u) so GPU Scheme 1 matches CPU / SAI2
            // whole-footprint opaque mixing 1:1 without X-raying underlying stroke silhouettes!
            const uint32_t hybridLocalW15 = 0u;
            d.sai2CarryRG = uint32_t(useR16) | (uint32_t(useG16) << 16);
            d.sai2CarryBW = uint32_t(useB16) | (colorFlowQ15 << 16);
            d.sai2Pad = (stW15 << 16) | (uint32_t(useA15) & 0xFFFFu);
            d.sai2ExtraFlags |= 4u;
            d.sai2TailRG = uint32_t(trail_.tailR16) | (uint32_t(trail_.tailG16) << 16);
            d.sai2TailBK = uint32_t(trail_.tailB16) | (kLoadQ15 << 16);
            d.sai2GradOriginX = static_cast<float>(curCx_);
            d.sai2GradOriginY = static_cast<float>(curCy_);
            d.sai2GradDirX = trail_.GradDirX(curDiam_);
            d.sai2GradDirY = trail_.GradDirY(curDiam_);
            d.sai2HybridLocalW15 = hybridLocalW15;
            d.sai2HybridFlags = 0u;
            if (trail_.HasGradient(useR16, useG16, useB16)) {
                d.sai2ExtraFlags |= 16u;
            }
        } else {
            float dilution = Sai2BlendMath::GetSai2Dilution01(dabExt_);
            if ((dabExt_.extFlags & Sai2BlendMath::kExtFlagLiveAlphaAmt) != 0u &&
                (dabState_.flags & Sai2BlendMath::kStateFlagLinkCspSliders) != 0u &&
                (dabState_.flags & Sai2BlendMath::kStateFlagHasSubToolOvr) == 0u) {
                if (alphaAmtFilter_.hasObs && alphaAmtFilter_.jitterEma > 0.05f) {
                    dilution = Sai2BlendMath::Clamp01(1.0f - alphaAmtFilter_.slowEma);
                } else {
                    const uint32_t liveAlphaAmt15 = Sai2BlendMath::UnpackWetM2AlphaAmt15(liveParams280);
                    if (liveAlphaAmt15 <= 32768u) {
                        dilution = Sai2BlendMath::Clamp01(1.0f - float(liveAlphaAmt15) * (1.0f / 32768.0f));
                    }
                }
            }
            const uint32_t outA15 = Sai2BlendMath::FloatToU15(
                Sai2BlendMath::Clamp01(std::pow(1.0f - dilution, 1.6f) * (pDilute ? pEff : 1.0f)));
            d.sai2CarryRG = 0u;
            d.sai2CarryBW = kLoadQ15 & 0xFFFFu;
            d.sai2Pad = (stW15 << 16) | (outA15 & 0xFFFFu);
            d.sai2TailRG = 0u;
            d.sai2TailBK = (kLoadQ15 << 16);
            d.sai2GradOriginX = 0.0f;
            d.sai2GradOriginY = 0.0f;
            d.sai2GradDirX = 0.0f;
            d.sai2GradDirY = 0.0f;
            d.sai2HybridLocalW15 = 0u;
            d.sai2HybridFlags = 0u;
        }
        if (microGlazeQ15 < 32768u) {
            d.sai2ExtraFlags |= (microGlazeQ15 << 16);
        }
    }

    void CaptureWetM2CommitSnapshot(WetM2CommitSnapshot& out) noexcept {
        std::lock_guard<std::mutex> sl(mutex_);
        out.st = dabState_;
        out.ext = dabExt_;
        out.mixSoftness = dabMixSoftness_;
        out.needSample = dabNeedSample_;
        out.consumedPickup = dabConsumedPickup_;
        out.hasExactGeom = hasExactGeom_;
        out.cL = curCL_; out.cT = curCT_; out.cR = curCR_; out.cB = curCB_;
        out.curCx = curCx_; out.curCy = curCy_; out.curDiam = curDiam_;
    }

    void OnWetM2Committed(
        const WetM2CommitSnapshot& snap,
        bool isSai2Mode, bool isSai2Res2D,
        bool colorPickupOnly, bool maxMode,
        uint32_t inkDensity15, uint32_t targetAlpha,
        uint32_t mainR8, uint32_t mainG8, uint32_t mainB8,
        uint32_t paintAmt, uint32_t liveParams280,
        uint32_t samplerBrightness,
        const BrushLabVram::SamplerAccumDelta& samplerDelta,
        bool inStrokeFlushFinish) noexcept
    {
        if (!isSai2Mode) {
            lastPaintMode_.store(0u, std::memory_order_relaxed);
            return;
        }
        if (isSai2Res2D) {
            const uint32_t livePaintAmt15 = Sai2BlendMath::UnpackWetM2LinearPaintAmt15(
                liveParams280,
                (snap.ext.extFlags & Sai2BlendMath::kExtFlagLivePaintAmt) != 0u,
                paintAmt);
            std::lock_guard<std::mutex> sl(mutex_);
            if (livePaintAmt15 <= 32768u) {
                paintAmtFilter_.Observe(livePaintAmt15);
            }
            if ((snap.ext.extFlags & Sai2BlendMath::kExtFlagLiveAlphaAmt) != 0u) {
                const uint32_t liveAlphaAmt15 = Sai2BlendMath::UnpackWetM2AlphaAmt15(liveParams280);
                if (liveAlphaAmt15 <= 32768u) {
                    alphaAmtFilter_.Observe(liveAlphaAmt15);
                }
            }
            wetOverlap_.UpdateOverlapWeight(snap.curCx, snap.curCy, snap.curDiam);
            if (dabResCoalesced_) {
                ++resCoalescedStreak_;
                reservoirCoalescedSkips_.fetch_add(1, std::memory_order_relaxed);
            } else {
                resPrevCx_ = snap.curCx;
                resPrevCy_ = snap.curCy;
                resHasPrev_ = true;
                resLastHalfW_ = dabResHalfW_;
                resLastHalfH_ = dabResHalfH_;
                resLastUx_ = dabResUx_;
                resLastUy_ = dabResUy_;
                resLastFlipV_ = dabResFlipV_;
                resLastMainRgb_ = dabResMainRgb_;
                resLastStW15_ = dabResStW15_;
                resLastKLoad_ = dabResKLoad_;
                resLastKDilute_ = dabResKDilute_;
                resCoalescedStreak_ = 0u;
            }
            const uint32_t fgRgb24 =
                ((mainR8 & 0xFFu) << 16) | ((mainG8 & 0xFFu) << 8) | (mainB8 & 0xFFu);
            lastBlendingPct_.store(dabResBlendingPct_, std::memory_order_relaxed);
            lastPersistPct_.store(dabResPersistPct_, std::memory_order_relaxed);
            lastFgRgb_.store(fgRgb24, std::memory_order_relaxed);
            lastPaintRgb_.store(fgRgb24, std::memory_order_relaxed);
            lastPaintMode_.store(snap.st.paintMode, std::memory_order_relaxed);
            wetDabs_.fetch_add(1, std::memory_order_relaxed);
            lastLinkSliders_.store((snap.st.flags & Sai2BlendMath::kStateFlagLinkCspSliders) != 0u, std::memory_order_relaxed);
        } else if (colorPickupOnly) {
            std::lock_guard<std::mutex> sl(mutex_);
            lastPaintMode_.store(snap.st.paintMode, std::memory_order_relaxed);
            wetDabs_.fetch_add(1, std::memory_order_relaxed);
            lastLinkSliders_.store((snap.st.flags & Sai2BlendMath::kStateFlagLinkCspSliders) != 0u, std::memory_order_relaxed);
            pendingPickupValid_ = true;
            pendingPickupHasSample_ = snap.needSample;
            pendingPickupDelta_ = samplerDelta;
            pendingPickupCL_ = snap.cL;
            pendingPickupCT_ = snap.cT;
            pendingPickupCR_ = snap.cR;
            pendingPickupCB_ = snap.cB;
            pendingPickupHasExactGeom_ = snap.hasExactGeom;
            pendingPickupCx_ = snap.curCx;
            pendingPickupCy_ = snap.curCy;
            pendingPickupDiam_ = snap.curDiam;
            pendingPickupSampBright_ = samplerBrightness;
        } else if (snap.consumedPickup) {
            lastPaintMode_.store(snap.st.paintMode, std::memory_order_relaxed);
            wetDabs_.fetch_add(1, std::memory_order_relaxed);
            lastLinkSliders_.store((snap.st.flags & Sai2BlendMath::kStateFlagLinkCspSliders) != 0u, std::memory_order_relaxed);
        } else {
            const float inkF = Sai2BlendMath::Clamp01(float(inkDensity15) * (1.0f / 32768.0f));
            const float taF  = Sai2BlendMath::Clamp01(float(targetAlpha) * (1.0f / 32768.0f));
            const float livePress = maxMode ? inkF : Sai2BlendMath::Clamp01(inkF * taF);
            const float maxAlpha  = maxMode ? taF : 1.0f;
            const uint32_t livePaintAmt15 = Sai2BlendMath::UnpackWetM2LinearPaintAmt15(
                liveParams280,
                (snap.ext.extFlags & Sai2BlendMath::kExtFlagLivePaintAmt) != 0u,
                paintAmt);
            const uint32_t liveAlphaAmt15 =
                ((snap.ext.extFlags & Sai2BlendMath::kExtFlagLiveAlphaAmt) != 0u)
                    ? Sai2BlendMath::UnpackWetM2AlphaAmt15(liveParams280)
                    : 0xFFFFFFFFu;
            std::lock_guard<std::mutex> sl(mutex_);
            AdvanceWetFromDeltaLocked(
                snap.st, snap.ext, /*isWatercolorTool=*/false,
                snap.cL, snap.cT, snap.cR, snap.cB,
                snap.hasExactGeom, snap.curCx, snap.curCy, snap.curDiam,
                static_cast<uint16_t>(mainR8 * 257u),
                static_cast<uint16_t>(mainG8 * 257u),
                static_cast<uint16_t>(mainB8 * 257u),
                samplerDelta, false, samplerBrightness,
                livePress, maxAlpha, livePaintAmt15,
                snap.needSample, /*useSelfOverlapGating=*/true, liveAlphaAmt15,
                /*countTelemetryDab=*/true, inStrokeFlushFinish, snap.mixSoftness);
        }
    }

private:
    void SyncWetEpochLocked(
        const Sai2BlendMath::Sai2BrushStateV2& st,
        void* ctx, void* alphaImg, void* colorImg, void* underlayImg) noexcept
    {
        if (st.paintMode == 0u ||
            st.strokeResetEpoch != lastEpoch_ ||
            st.paintMode != lastMode_ ||
            ctx != lastCtx_ ||
            alphaImg != lastAlphaImg_ ||
            colorImg != lastColorImg_ ||
            underlayImg != lastUnderlayImg_) {
            wetCadence_.Reset();
            wetOverlap_.Reset();
            paintAmtFilter_.Reset();
            alphaAmtFilter_.Reset();
            smoother_.Reset();
            lookahead_.Reset();
            trail_.Reset();
            exact_.Reset();
            pendingPickupValid_ = false;
            pendingPickupHasSample_ = false;
            pendingPickupDelta_ = {};
            pendingPickupHasExactGeom_ = false;
            dabConsumedPickup_ = false;
            prevOverlapW_ = 0.0f;
            hasExactGeom_ = false;
            hasPrevPaintPos_ = false;
            resHasPrev_ = false;
            resCoalescedStreak_ = 0u;
            dabResCoalesced_ = false;
            hasEmaStepD_ = false;
            lastEpoch_       = st.strokeResetEpoch;
            lastMode_        = st.paintMode;
            lastCtx_         = (st.paintMode != 0u) ? ctx : nullptr;
            lastAlphaImg_    = (st.paintMode != 0u) ? alphaImg : nullptr;
            lastColorImg_    = (st.paintMode != 0u) ? colorImg : nullptr;
            lastUnderlayImg_ = (st.paintMode != 0u) ? underlayImg : nullptr;
        }
    }

    void AdvanceWetFromDeltaLocked(
        const Sai2BlendMath::Sai2BrushStateV2& st,
        const Sai2BlendMath::Sai2BrushStateExtV3& ext,
        bool isWatercolorTool,
        int32_t cL, int32_t cT, int32_t cR, int32_t cB,
        bool hasExactGeom, double exactCx, double exactCy, double exactDiam,
        uint16_t fgR16, uint16_t fgG16, uint16_t fgB16,
        const BrushLabVram::SamplerAccumDelta& delta,
        bool deltaIsPerceptual, uint32_t samplerBrightness,
        float livePressure, float maxAlpha,
        uint32_t cspPaintAmt15,
        bool hasSampleDelta,
        bool useSelfOverlapGating,
        uint32_t cspAlphaAmt15,
        bool countTelemetryDab,
        bool inStrokeFlushFinish,
        float mixSoftness = -1.0f) noexcept
    {
        if (st.paintMode == 0u || cR <= cL || cB <= cT) return;
        if (countTelemetryDab) {
            lastPaintMode_.store(st.paintMode, std::memory_order_relaxed);
            wetDabs_.fetch_add(1, std::memory_order_relaxed);
            lastLinkSliders_.store((st.flags & Sai2BlendMath::kStateFlagLinkCspSliders) != 0u, std::memory_order_relaxed);
        }
        const double cx = hasExactGeom ? exactCx : (0.5 * (double(cL) + double(cR)));
        const double cy = hasExactGeom ? exactCy : (0.5 * (double(cT) + double(cB)));
        const double diam = hasExactGeom
            ? (std::max)(4.0, exactDiam)
            : (std::max)(4.0, 0.5 * (double(cR - cL) + double(cB - cT)));
        if (cspPaintAmt15 <= 32768u) {
            if (!wetCadence_.hasPos || st.strokeResetEpoch != wetCadence_.lastEpoch || st.paintMode != wetCadence_.lastMode) {
                paintAmtFilter_.Reset();
            }
            paintAmtFilter_.Observe(cspPaintAmt15);
        }
        if (cspAlphaAmt15 <= 32768u) {
            if (!wetCadence_.hasPos || st.strokeResetEpoch != wetCadence_.lastEpoch || st.paintMode != wetCadence_.lastMode) {
                alphaAmtFilter_.Reset();
            }
            alphaAmtFilter_.Observe(cspAlphaAmt15);
        }
        float ovW = 0.0f;
        if (useSelfOverlapGating) {
            ovW = wetOverlap_.UpdateOverlapWeight(cx, cy, diam);
            prevOverlapW_ = ovW;
        }
        const double cadenceD = ComputeCadenceD(ext, diam, ovW);
        bool doReset = false;
        float steps = 1.0f;
        const bool forceStep = useSelfOverlapGating && !exact_.valid;
        if (!wetCadence_.CheckDab(st.paintMode, st.strokeResetEpoch, cx, cy, diam, doReset, steps, cadenceD, forceStep)) {
            return;
        }
        if (!hasSampleDelta) {
            return;
        }
        if (doReset) exact_.Reset();

        uint64_t sumR = delta.sumR, sumG = delta.sumG, sumB = delta.sumB;
        if (deltaIsPerceptual && delta.sumA > 0u) {
            uint32_t avgR = static_cast<uint32_t>((std::min)(uint64_t(65535u), delta.sumR / delta.sumA));
            uint32_t avgG = static_cast<uint32_t>((std::min)(uint64_t(65535u), delta.sumG / delta.sumA));
            uint32_t avgB = static_cast<uint32_t>((std::min)(uint64_t(65535u), delta.sumB / delta.sumA));
            BrushLabVram::PerceptualInvScalar(
                BrushLabVram::GetPerceptualLutTable(), avgR, avgG, avgB, samplerBrightness, avgR, avgG, avgB);
            sumR = uint64_t(avgR) * delta.sumA;
            sumG = uint64_t(avgG) * delta.sumA;
            sumB = uint64_t(avgB) * delta.sumA;
        }

        float blending = Sai2BlendMath::GetSai2Blending01(st);
        if ((st.flags & Sai2BlendMath::kStateFlagLinkCspSliders) != 0u &&
            (st.flags & Sai2BlendMath::kStateFlagHasSubToolOvr) == 0u &&
            cspPaintAmt15 <= 32768u) {
            const float paintAmt01 = paintAmtFilter_.Consume(cspPaintAmt15);
            blending = Sai2BlendMath::Clamp01(1.0f - paintAmt01);
        }
        float dilution = Sai2BlendMath::GetSai2Dilution01(ext);
        if ((ext.extFlags & Sai2BlendMath::kExtFlagLiveAlphaAmt) != 0u &&
            (st.flags & Sai2BlendMath::kStateFlagLinkCspSliders) != 0u &&
            (st.flags & Sai2BlendMath::kStateFlagHasSubToolOvr) == 0u &&
            cspAlphaAmt15 <= 32768u) {
            const float alphaAmt01 = alphaAmtFilter_.Consume(cspAlphaAmt15);
            dilution = Sai2BlendMath::Clamp01(1.0f - alphaAmt01);
        }
        const float persistence = Sai2BlendMath::GetSai2Persistence01(st);

        Sai2BlendMath::Sai2TipStepConfig cfg{};
        cfg.softOpaqueCap    = Sai2BlendMath::ResolveSoftOpaqueCap(st, isWatercolorTool);
        cfg.pressure         = Sai2BlendMath::Clamp01(livePressure);
        cfg.minPressure      = Sai2BlendMath::GetSai2MinPressure01(ext);
        cfg.pressureBlend    = (st.flags & Sai2BlendMath::kStateFlagPressureBlend) != 0u;
        cfg.pressureDilute   = (st.flags & Sai2BlendMath::kStateFlagPressureDilute) != 0u;
        cfg.preserveOpacity  = (lastAlphaWriteEnabled_.load(std::memory_order_acquire) == 0u);
        cfg.keepOpacity      = (st.flags & Sai2BlendMath::kStateFlagKeepOpacity) != 0u;
        cfg.wcD0Fill         = (ext.extFlags & Sai2BlendMath::kExtFlagWcD0Fill) != 0u;
        cfg.transparentFg    = (st.flags & Sai2BlendMath::kStateFlagTransparentFg) != 0u;
        cfg.strokeEndFlush   = ((ext.extFlags & Sai2BlendMath::kExtFlagStrokeEndFlush) != 0u) && inStrokeFlushFinish;
        cfg.maxAlpha         = Sai2BlendMath::Clamp01(maxAlpha);
        cfg.useSai2BatchPers = true;
        cfg.defocusSoftness  = mixSoftness;
        const double travelD = useSelfOverlapGating ? wetOverlap_.TotalArcD(cx, cy, diam) : 1.0;
        float wakeLookaheadWeight = 0.0f;
        if (useSelfOverlapGating) {
            const float  f0    = (mixSoftness >= 0.0f)
                ? Sai2BlendMath::ComputeSai2DefocusWakeBase(cfg.pressure, mixSoftness)
                : Sai2BlendMath::ComputeSai2DiskWakeBase(cfg.pressure);
            const double spanD = (mixSoftness >= 0.0f)
                ? Sai2BlendMath::ComputeSai2DefocusBatchSpanD(mixSoftness)
                : Sai2BlendMath::kSai2RefBatchSpanD;
            const float  dt    = (std::max)(0.05f, (std::min)(21.0f, static_cast<float>((double(steps) * cadenceD) / spanD)));
            const float  invOv = 1.0f - Sai2BlendMath::Clamp01(ovW);
            const float  startRamp = (mixSoftness >= 0.0f)
                ? Sai2BlendMath::ComputeSai2StrokeStartWakeRamp(travelD)
                : 1.0f;
            const float  nextRamp  = (mixSoftness >= 0.0f)
                ? Sai2BlendMath::ComputeSai2StrokeStartWakeRamp(travelD + cadenceD)
                : 1.0f;
            cfg.useBatchSubstep   = true;
            cfg.batchWakeBase     = f0;
            cfg.refStepRatio      = dt;
            cfg.selfOverlapW      = Sai2BlendMath::Clamp01(ovW);
            cfg.virtualWakeWeight = invOv * f0 * startRamp;
            wakeLookaheadWeight   = invOv * f0 * nextRamp;
        }

        exact_.AdvanceFromSamplerDelta16(
            fgR16, fgG16, fgB16,
            delta.sumA, sumR, sumG, sumB, delta.count,
            Sai2BlendMath::SanitizePaintMode(st.paintMode),
            blending, dilution, persistence, steps, cfg);
        {
            constexpr float kInv65535 = 1.0f / 65535.0f;
            lookahead_.pr          = float(fgR16) * kInv65535;
            lookahead_.pg          = float(fgG16) * kInv65535;
            lookahead_.pb          = float(fgB16) * kInv65535;
            lookahead_.mode        = Sai2BlendMath::SanitizePaintMode(st.paintMode);
            lookahead_.blending    = blending;
            lookahead_.dilution    = dilution;
            lookahead_.persistence = persistence;
            lookahead_.cfg         = cfg;
            if (useSelfOverlapGating) {
                lookahead_.cfg.virtualWakeWeight = wakeLookaheadWeight;
            }
            lookahead_.valid       = true;
            uint16_t nextR = exact_.paintR16;
            uint16_t nextG = exact_.paintG16;
            uint16_t nextB = exact_.paintB16;
            uint16_t nextA = exact_.paintAlpha15;
            exact_.PredictAhead(cadenceD, lookahead_, nextR, nextG, nextB, nextA);
            smoother_.OnPredictiveCommit(
                exact_.paintR16, exact_.paintG16, exact_.paintB16,
                exact_.paintAlpha15,
                nextR, nextG, nextB, nextA, doReset);
        }
        lastBlendingPct_.store(static_cast<uint32_t>(blending * 100.0f + 0.5f), std::memory_order_relaxed);
        lastPersistPct_.store(static_cast<uint32_t>(persistence * 100.0f + 0.5f), std::memory_order_relaxed);
        const uint32_t fgR8 = (uint32_t(fgR16) + 128u) / 257u;
        const uint32_t fgG8 = (uint32_t(fgG16) + 128u) / 257u;
        const uint32_t fgB8 = (uint32_t(fgB16) + 128u) / 257u;
        lastFgRgb_.store((fgR8 << 16) | (fgG8 << 8) | fgB8, std::memory_order_relaxed);
        const uint32_t pR8 = (uint32_t(exact_.paintR16) + 128u) / 257u;
        const uint32_t pG8 = (uint32_t(exact_.paintG16) + 128u) / 257u;
        const uint32_t pB8 = (uint32_t(exact_.paintB16) + 128u) / 257u;
        lastPaintRgb_.store((pR8 << 16) | (pG8 << 8) | pB8, std::memory_order_relaxed);
    }

    std::mutex mutex_;
    Sai2BlendMath::Sai2CadenceTracker solidCadence_{};
    Sai2BlendMath::Sai2CadenceTracker wetCadence_{};
    Sai2BlendMath::Sai2SelfOverlapTracker wetOverlap_{};
    Sai2BlendMath::Sai2PaintAmtFilter paintAmtFilter_{};
    Sai2BlendMath::Sai2PaintAmtFilter alphaAmtFilter_{};
    Sai2BlendMath::Sai2SubCadenceColorSmoother smoother_{};
    Sai2BlendMath::Sai2LookaheadParams lookahead_{};
    Sai2BlendMath::Sai2SpatialTrailTracker trail_{};
    Sai2BlendMath::Sai2Exact0x32300State exact_{};
    uint32_t strokeEpochTag_ = 1u;
    uint32_t lastSolidOpacity15_ = 32768u;
    std::atomic<uint32_t> lastAlphaWriteEnabled_{1u};
    uint32_t lastSubtoolEpoch_ = 0u;
    uint32_t lastEpoch_ = 0u;
    uint32_t lastMode_ = 0u;
    void*    lastCtx_ = nullptr;
    void*    lastAlphaImg_ = nullptr;
    void*    lastColorImg_ = nullptr;
    void*    lastUnderlayImg_ = nullptr;
    bool     pendingPickupValid_ = false;
    bool     pendingPickupHasSample_ = false;
    BrushLabVram::SamplerAccumDelta pendingPickupDelta_{};
    int32_t  pendingPickupCL_ = 0, pendingPickupCT_ = 0, pendingPickupCR_ = 0, pendingPickupCB_ = 0;
    double   pendingPickupCx_ = 0.0, pendingPickupCy_ = 0.0, pendingPickupDiam_ = 4.0;
    bool     pendingPickupHasExactGeom_ = false;
    uint32_t pendingPickupSampBright_ = 0u;
    bool     dabConsumedPickup_ = false;
    float    prevOverlapW_ = 0.0f;
    bool     dabNeedSample_ = false;
    int32_t  curCL_ = 0, curCT_ = 0, curCR_ = 0, curCB_ = 0;
    double   curCx_ = 0.0, curCy_ = 0.0, curDiam_ = 4.0;
    double   prevPaintCx_ = 0.0, prevPaintCy_ = 0.0;
    bool     hasPrevPaintPos_ = false;
    double   resPrevCx_ = 0.0, resPrevCy_ = 0.0;
    bool     resHasPrev_ = false;
    float    resLastHalfW_ = 0.0f, resLastHalfH_ = 0.0f;
    float    resLastUx_ = 1.0f, resLastUy_ = 0.0f;
    bool     resLastFlipV_ = false;
    uint32_t resLastMainRgb_ = 0u;
    uint32_t resLastStW15_ = 0u;
    float    resLastKLoad_ = 1.0f, resLastKDilute_ = 1.0f;
    uint32_t resCoalescedStreak_ = 0u;
    bool     dabResCoalesced_ = false;
    float    dabResHalfW_ = 0.0f, dabResHalfH_ = 0.0f;
    float    dabResUx_ = 1.0f, dabResUy_ = 0.0f;
    bool     dabResFlipV_ = false;
    uint32_t dabResMainRgb_ = 0u;
    uint32_t dabResStW15_ = 0u;
    float    dabResKLoad_ = 1.0f, dabResKDilute_ = 1.0f;
    uint32_t dabResBlendingPct_ = 0u;
    uint32_t dabResPersistPct_ = 0u;
    bool     hasExactGeom_ = false;
    Sai2BlendMath::Sai2BrushStateV2     dabState_{};
    Sai2BlendMath::Sai2BrushStateExtV3  dabExt_{};
    float    dabMixSoftness_ = -1.0f;
    bool     dabApplyMicroGlaze_ = false;
    double   dabInitSpacingD_ = 0.0;
    double   emaStepD_ = 0.10;
    bool     hasEmaStepD_ = false;

    std::atomic<uint32_t> lastPaintMode_{0u};
    std::atomic<uint64_t> wetDabs_{0u};
    std::atomic<uint32_t> lastBlendingPct_{0u};
    std::atomic<uint32_t> lastPersistPct_{0u};
    std::atomic<bool>     lastLinkSliders_{false};
    std::atomic<uint32_t> lastFgRgb_{0u};
    std::atomic<uint32_t> lastPaintRgb_{0u};
    std::atomic<uint64_t> reservoirCoalescedSkips_{0u};
};

} // namespace BrushLabSai2
