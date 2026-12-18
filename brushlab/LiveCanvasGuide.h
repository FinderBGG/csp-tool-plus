#pragma once
#include "CanvasMouseArchive.h"
#include "CanvasSurface.h"
#include "GuideScope.h"
#include "InputDspFilter.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace BrushLabGuide {

// Dual-color high-contrast guide line (dark-slate outer casing + bright sky-white core).
// Crisp on white, black, mid-gray, saturated colored, and transparent checkerboard canvases.
inline constexpr Appearance DualColorGuideInk{
    {0.94f, 0.98f, 1.0f, 0.96f},
    1.8f,
    {0.06f, 0.10f, 0.18f, 0.88f},
    3.6f
};

// Translucent pressure-aware pen ink preview (ice-white core + deep-navy halo).
inline constexpr Appearance DualColorPenInk{
    {0.90f, 0.97f, 1.0f, 0.86f},
    1.8f,
    {0.05f, 0.12f, 0.24f, 0.74f},
    3.6f
};

// Distinct translucent eraser ink preview (warm rose-white core + dark crimson-slate halo).
inline constexpr Appearance DualColorEraserInk{
    {1.0f, 0.86f, 0.90f, 0.88f},
    2.0f,
    {0.36f, 0.08f, 0.14f, 0.78f},
    3.8f
};

inline constexpr uint8_t kGuideFlagPen = BrushLabPendingPreview::kPointFlagPen;
inline constexpr uint8_t kGuideFlagEraser = BrushLabPendingPreview::kPointFlagEraser;

// Lock-free SPSC event feed from WH_MOUSE_LL or UI-thread WM_POINTER producer
// to the presentation worker thread. Supports arbitrary multi-stroke persistent
// sessions, canvas tab switches, pressure/eraser metadata, and instant aborts.
struct GuideEvent {
    uint64_t qpc = 0;
    HWND canvas = nullptr;
    LONG x = 0;
    LONG y = 0;
    UINT message = 0; // WM_LBUTTONDOWN, WM_MOUSEMOVE, WM_LBUTTONUP
    uint16_t pressure = 0; // 0 = uniform mouse, 1..1024 = PT_PEN pressure
    uint8_t flags = 0;     // kGuideFlagPen | kGuideFlagEraser
};

class GuideFeed {
public:
    static constexpr size_t Capacity = 8192;
    static constexpr size_t Mask = Capacity - 1;

    void Push(const GuideEvent& ev) noexcept {
        const uint64_t w = write_.load(std::memory_order_relaxed);
        const uint64_t r = read_.load(std::memory_order_acquire);
        if (w - r >= Capacity) {
            overflow_.fetch_add(1, std::memory_order_relaxed);
            abortGen_.fetch_add(1, std::memory_order_release);
            return;
        }
        ring_[size_t(w & Mask)] = ev;
        write_.store(w + 1, std::memory_order_release);
    }

    void Abort(uint64_t = 0) noexcept {
        abortGen_.fetch_add(1, std::memory_order_release);
    }

    bool Peek(GuideEvent& out) const noexcept {
        const uint64_t r = read_.load(std::memory_order_relaxed);
        const uint64_t w = write_.load(std::memory_order_acquire);
        if (r >= w) return false;
        out = ring_[size_t(r & Mask)];
        return true;
    }

    bool Pop(GuideEvent& out) noexcept {
        const uint64_t r = read_.load(std::memory_order_relaxed);
        const uint64_t w = write_.load(std::memory_order_acquire);
        if (r >= w) return false;
        out = ring_[size_t(r & Mask)];
        read_.store(r + 1, std::memory_order_release);
        return true;
    }

    void SkipToLatest() noexcept {
        read_.store(write_.load(std::memory_order_acquire), std::memory_order_release);
    }

    uint64_t AbortGeneration() const noexcept {
        return abortGen_.load(std::memory_order_acquire);
    }

    uint64_t OverflowCount() const noexcept {
        return overflow_.load(std::memory_order_acquire);
    }

private:
    std::array<GuideEvent, Capacity> ring_{};
    std::atomic<uint64_t> write_{0};
    std::atomic<uint64_t> read_{0};
    std::atomic<uint64_t> abortGen_{0};
    std::atomic<uint64_t> overflow_{0};
};

// Internal consumption progress published by MouseBridge (CSP UI thread) and read
// lock-free by LiveCanvasGuide (presentation worker thread) via seqlock.
// Replaces BitBlt screen polling and white-paper pixel heuristics.
struct ConsumeProgress {
    struct Snapshot {
        uint64_t downQpc = 0;
        uint64_t committedQpc = 0;
        uint64_t releasedQpc = 0;
        uint64_t abortGen = 0;
        HWND canvas = nullptr;
        uint64_t abortUpToQpc = 0;
    };

    std::atomic<uint64_t> seqLock{0};
    std::atomic<uint64_t> downQpc{0};
    std::atomic<uint64_t> committedQpc{0};
    std::atomic<uint64_t> releasedQpc{0};
    std::atomic<uint64_t> canvasPtr{0};
    std::atomic<uint64_t> abortGen{0};
    std::atomic<uint64_t> abortUpToQpc{0};

    void PublishProgress(HWND canvas, uint64_t down, uint64_t committed, bool released) noexcept {
        if (!down || committed < down) return;
        const uint64_t s = seqLock.load(std::memory_order_relaxed);
        seqLock.store(s + 1, std::memory_order_release);
        canvasPtr.store(reinterpret_cast<uintptr_t>(canvas), std::memory_order_relaxed);
        downQpc.store(down, std::memory_order_relaxed);
        committedQpc.store(committed, std::memory_order_relaxed);
        releasedQpc.store(released ? committed : 0ULL, std::memory_order_relaxed);
        seqLock.store(s + 2, std::memory_order_release);
    }

    void PublishAbort(uint64_t upToQpc = 0) noexcept {
        if (upToQpc) {
            uint64_t cur = abortUpToQpc.load(std::memory_order_relaxed);
            while (upToQpc > cur && !abortUpToQpc.compare_exchange_weak(cur, upToQpc, std::memory_order_release, std::memory_order_relaxed)) {}
        }
        abortGen.fetch_add(1, std::memory_order_acq_rel);
    }

    Snapshot Read() const noexcept {
        for (unsigned tries = 0; tries < 8; ++tries) {
            const uint64_t s1 = seqLock.load(std::memory_order_acquire);
            if (s1 & 1u) continue;
            Snapshot out{};
            out.downQpc = downQpc.load(std::memory_order_relaxed);
            out.committedQpc = committedQpc.load(std::memory_order_relaxed);
            out.releasedQpc = releasedQpc.load(std::memory_order_relaxed);
            out.canvas = reinterpret_cast<HWND>(canvasPtr.load(std::memory_order_relaxed));
            out.abortGen = abortGen.load(std::memory_order_acquire);
            out.abortUpToQpc = abortUpToQpc.load(std::memory_order_acquire);
            const uint64_t s2 = seqLock.load(std::memory_order_acquire);
            if (s1 == s2) return out;
        }
        return Snapshot{0, 0, 0, abortGen.load(std::memory_order_acquire), nullptr,
                        abortUpToQpc.load(std::memory_order_acquire)};
    }
};

// Pure deterministic prefix-retraction planner shared by LiveCanvasGuide and offline tests.
struct RetractDecision {
    uint64_t targetSequence = 0; // 0 = no retraction; 1..N = call NativePresentedThrough(key, targetSequence)
    bool completeStroke = false; // true = stroke fully committed & VRAM flushed, ready to retire
};

// Pure deterministic catchup-pressure visibility gate (with hysteresis) so smooth/low-lag
// strokes never flash a distracting guide path, while genuinely lagging strokes reveal
// promptly and retract smoothly without flickering.
struct CatchupVisibilityPolicy {
    double standardMinAgeMs = 110.0;  // Above normal frame + 100ms VRAM pace backstop
    float  standardMinArcDip = 48.0f; // Unrendered polyline length (96-DPI logical px)
    size_t standardMinPoints = 4;

    double burstMinAgeMs = 75.0;      // Fast heavy-backlog sweep threshold (ms)
    float  burstMinArcDip = 160.0f;   // Large unrendered trail (96-DPI logical px)
    size_t burstMinPoints = 5;

    // Exit hysteresis: once shown, keep visible until CSP genuinely catches up.
    double hideMaxAgeMs = 25.0;
    float  hideMaxArcDip = 14.0f;
};

struct CatchupVisibilityInput {
    bool currentlyVisible = false;
    size_t pendingPoints = 0;        // Unrendered points strictly after presentedSeq_
    double oldestPendingAgeMs = 0.0; // Wall-clock ms since oldest unrendered point
    float pendingArcDip = 0.0f;      // DPI-normalized unrendered polyline length
};

inline Appearance SelectGuideInkWithProxy(uint8_t flags, unsigned screenBrushDiameterPx = 0) noexcept {
    Appearance app = ((flags & kGuideFlagEraser) != 0) ? DualColorEraserInk
                   : ((flags & kGuideFlagPen) != 0) ? DualColorPenInk
                                                    : DualColorGuideInk;
    if (screenBrushDiameterPx >= 28u) {
        const float scaled = static_cast<float>(screenBrushDiameterPx) * 0.85f;
        app.proxyRibbonMaxWidth = (scaled < 20.0f) ? 20.0f : (scaled > 220.0f ? 220.0f : scaled);
        if ((flags & kGuideFlagEraser) != 0) {
            app.proxyRibbonColor = {0.96f, 0.56f, 0.64f, 0.16f};
        } else {
            app.proxyRibbonColor = {0.58f, 0.78f, 0.98f, 0.16f};
        }
    }
    return app;
}

inline CatchupVisibilityPolicy EffectiveVisibilityPolicy(
    const CatchupVisibilityPolicy& base, unsigned screenBrushDiameterPx) noexcept
{
    if (screenBrushDiameterPx < 120u) return base;
    CatchupVisibilityPolicy p = base;
    if (p.standardMinAgeMs > 60.0) p.standardMinAgeMs = 60.0;
    if (p.burstMinAgeMs > 45.0) p.burstMinAgeMs = 45.0;
    return p;
}

inline bool EvaluateCatchupVisibility(
    const CatchupVisibilityInput& in,
    const CatchupVisibilityPolicy& pol = {}) noexcept
{
    if (in.pendingPoints == 0) return false;
    if (!in.currentlyVisible) {
        const bool standardHit =
            in.oldestPendingAgeMs >= pol.standardMinAgeMs &&
            in.pendingArcDip >= pol.standardMinArcDip &&
            in.pendingPoints >= pol.standardMinPoints;
        const bool burstHit =
            in.oldestPendingAgeMs >= pol.burstMinAgeMs &&
            in.pendingArcDip >= pol.burstMinArcDip &&
            in.pendingPoints >= pol.burstMinPoints;
        return standardHit || burstHit;
    }
    if (in.oldestPendingAgeMs <= pol.hideMaxAgeMs && in.pendingArcDip <= pol.hideMaxArcDip) {
        return false;
    }
    return true;
}

inline RetractDecision ComputeRetract(
    const std::vector<uint64_t>& pointQpcs,
    uint64_t presentedSeq,
    uint64_t strokeDownQpc,
    uint64_t strokeUpQpc,
    bool strokeReleased,
    const ConsumeProgress::Snapshot& ack,
    bool vramDirty,
    uint64_t vramLastFlushQpc) noexcept
{
    RetractDecision d{};
    if (pointQpcs.empty() || !strokeDownQpc || ack.downQpc != strokeDownQpc) return d;

    uint64_t safeQpc = ack.committedQpc;
    if (safeQpc < strokeDownQpc) return d;
    if (vramDirty) {
        if (vramLastFlushQpc < strokeDownQpc) return d;
        if (vramLastFlushQpc < safeQpc) safeQpc = vramLastFlushQpc;
    }

    const uint64_t total = static_cast<uint64_t>(pointQpcs.size());
    if (strokeReleased && !vramDirty && strokeUpQpc && ack.releasedQpc >= strokeUpQpc) {
        if (total > presentedSeq || !presentedSeq) {
            d.targetSequence = total;
        }
        d.completeStroke = true;
        return d;
    }

    uint64_t target = presentedSeq;
    while (target < total && pointQpcs[size_t(target)] <= safeQpc) {
        ++target;
    }
    // Never finalize a released stroke while VRAM still holds unflushed dirty tiles.
    if (strokeReleased && vramDirty && target >= total) {
        target = total > 1 ? (total - 1) : 0;
    }
    if (target > presentedSeq) {
        d.targetSequence = target;
    }
    return d;
}

// Phase 16A / 21: Process-wide opt-in toggle for 1-frame predictive cap (default OFF).
void SetGlobalPredictiveCapEnabled(bool on) noexcept;
bool GlobalPredictiveCapEnabled() noexcept;

// Presentation-thread owner for the DirectComposition dual-color guide overlay.
// Performs zero BitBlt / GDI screen reads, works on arbitrary backgrounds, supports
// multi-stroke persistent sessions, and clears immediately on all interruption boundaries.
class LiveCanvasGuide {
    const BrushLabInput::CanvasMouseArchive* archive_{};
    GuideFeed* feed_{};
    GuideFeed* penFeed_{};
    std::unique_ptr<CanvasSurface> surface_;
    std::vector<uint64_t> pointQpcs_;
    std::vector<Point> strokePoints_;
    std::vector<float> pointArcPx_;
    HWND root_{}, panel_{}, activeCanvas_{};
    DWORD owner_{};
    UINT canvasDpi_ = 96;
    uint64_t session_{}, sdkObservation_{}, qpcFreq_{}, strokeId_{};
    RECT client_{};
    POINT origin_{};
    StrokeKey key_{};
    uint64_t first_{}, last_{}, releaseObservedQpc_{}, presentedSeq_{};
    uint64_t lastProgressAbortGen_{}, lastFeedAbortGen_{}, lastFeedOverflow_{};
    uint64_t lastPenFeedAbortGen_{}, lastPenFeedOverflow_{}, suppressedDownQpc_{};
    uint64_t firstFrame_{}, movingFrame_{}, releaseFrame_{}, handoff_{};
    uint64_t frames_{}, dragFrames_{}, drawnPoints_{};
    uint64_t progressiveTrims_{}, strokesCompleted_{}, penStrokesCompleted_{}, eraserStrokesCompleted_{}, abortsCleared_{};
    uint64_t strokesShown_{}, strokesSuppressedLowLag_{};
    size_t consumed_{};
    const char* outcome_ = "not_requested";
    const char* backendName_ = "none";
    HRESULT error_ = S_OK;
    Placement placement_ = Placement::None;
    CatchupVisibilityPolicy visibilityPolicy_{};
    BrushLabInputDsp::PredictiveCapConfig predictiveCapCfg_{};
    bool predictiveCapExplicit_ = false;
    uint64_t predictiveCapsRendered_ = 0;
    unsigned activeBrushDiameterPx_ = 0;
    uint8_t activeStrokeFlags_ = 0;
    bool persistent_ = false, armed_ = false, started_ = false, released_ = false, reportWritten_ = false;
    bool lagGateEnabled_ = true, strokeVisible_ = false, strokeEverShown_ = false;

    bool ViewCurrent() const noexcept;
    bool EnsureSurfaceForCanvas(HWND canvas) noexcept;
    bool MaterializeStrokeOnSurface() noexcept;
    bool HideStrokeOnSurface(bool presentNow) noexcept;
    CatchupVisibilityInput ComputeVisibilityInput(uint64_t nowQpc, const ConsumeProgress::Snapshot& ack) const noexcept;
    void ResetActiveStrokeBuffers() noexcept;
    void CancelActiveStroke(const char* why, bool presentNow = true, bool forcePresent = false) noexcept;
    void DetachSurface(const char* why, HRESULT code = S_OK) noexcept;
    void End(const char* why, HRESULT error = S_OK) noexcept;
    bool PopNextPersistentEvent(GuideEvent& out) noexcept;
    void ProcessArchive(const ConsumeProgress& progress, bool vramDirty, uint64_t vramLastFlushQpc, bool assumeForeground);
    void ProcessPersistent(const ConsumeProgress& progress, bool vramDirty, uint64_t vramLastFlushQpc, bool assumeForeground);

public:
    void Arm(const BrushLabInput::CanvasMouseArchive& archive, Observation sdk, uint64_t session) noexcept;
    void ArmPersistent(GuideFeed& feed, HWND root, HWND panel, DWORD owner, uint64_t session, uint64_t qpcFreq,
                       GuideFeed* penFeed = nullptr) noexcept;
    void SetCatchupVisibilityPolicy(const CatchupVisibilityPolicy& policy, bool enabled = true) noexcept {
        visibilityPolicy_ = policy;
        lagGateEnabled_ = enabled;
    }
    // Phase 16A (Opt-In, Default OFF): 1-frame kinematic prediction cap configuration.
    void SetPredictiveCapConfig(const BrushLabInputDsp::PredictiveCapConfig& cfg) noexcept {
        predictiveCapExplicit_ = true;
        predictiveCapCfg_ = cfg;
    }
    const BrushLabInputDsp::PredictiveCapConfig& GetPredictiveCapConfig() const noexcept {
        return predictiveCapCfg_;
    }
    uint64_t PredictiveCapsRendered() const noexcept { return predictiveCapsRendered_; }
    void Tick(const ConsumeProgress& progress, bool enabled, bool fenced,
              bool vramDirty, uint64_t vramLastFlushQpc, bool assumeForeground = false,
              unsigned screenBrushDiameterPx = 0) noexcept;
    bool IsStrokeActive() const noexcept { return started_; }
    bool IsStrokeVisible() const noexcept { return strokeVisible_; }
    uint64_t FramesPresented() const noexcept { return frames_; }
    uint64_t StrokesShown() const noexcept { return strokesShown_; }
    uint64_t StrokesSuppressedLowLag() const noexcept { return strokesSuppressedLowLag_; }
    void Finish(const wchar_t* directory) noexcept;
};

// Phase 18+: Standalone lightweight DirectComposition GPU brush outline consumer.
// Runs whenever TipCursor is enabled (even without MouseBridge/LiveCanvasGuide),
// automatically yields CanvasLease to LiveCanvasGuide when a persistent guide arms,
// and resumes cleanly on LiveCanvasGuide::Finish. Zero CPU when no outline is active.
bool StartStandaloneOutlineConsumer() noexcept;
void StopStandaloneOutlineConsumer() noexcept;
bool IsStandaloneOutlineConsumerRunning() noexcept;
bool IsPointOnUnoccludedCanvasForTests(HWND canvas, POINT screenPt) noexcept;

} // namespace BrushLabGuide
