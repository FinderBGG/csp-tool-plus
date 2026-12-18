#pragma once
#include <cmath>
#include <cstdint>

namespace CanvasFlip {

enum class Axis : int {
    None = 0,
    Horz = 1,
    Vert = 2,
};

enum class PivotMode : int {
    SmartCenter  = 0,
    BrushCursor  = 1,
    WindowCenter = 2,
};

inline constexpr PivotMode SanitizePivotMode(int raw) noexcept {
    if (raw == static_cast<int>(PivotMode::BrushCursor)) return PivotMode::BrushCursor;
    if (raw == static_cast<int>(PivotMode::WindowCenter)) return PivotMode::WindowCenter;
    return PivotMode::SmartCenter;
}

inline constexpr bool UsesNativeWindowCenterPivot(PivotMode mode) noexcept {
    return mode == PivotMode::WindowCenter;
}

struct Point2d {
    double x = 0.0;
    double y = 0.0;
};

struct RectI {
    int32_t left = 0;
    int32_t top = 0;
    int32_t right = 0;
    int32_t bottom = 0;
};

struct ScrollOffset {
    int32_t x = 0;
    int32_t y = 0;
};

inline uint64_t PackScrollOffset(int32_t x, int32_t y) noexcept {
    return static_cast<uint64_t>(static_cast<uint32_t>(x)) |
           (static_cast<uint64_t>(static_cast<uint32_t>(y)) << 32);
}

inline ScrollOffset UnpackScrollOffset(uint64_t packed) noexcept {
    return {
        static_cast<int32_t>(static_cast<uint32_t>(packed & 0xffffffffu)),
        static_cast<int32_t>(static_cast<uint32_t>(packed >> 32))
    };
}

struct ViewScrollSnapshot {
    uintptr_t viewKey = 0;
    uint64_t savedPackedOffset = 0;
    bool hasBrushPin = false;
    Point2d targetCanvasPt{};
    Point2d targetWinPt{};
    double dpiScale = 1.0;
};

struct WholeCanvasSnapshot {
    static constexpr size_t kMaxViews = 4;
    ViewScrollSnapshot views[kMaxViews]{};
    size_t count = 0;
    bool active = false;

    void Clear() noexcept {
        count = 0;
        active = false;
    }

    bool Record(uintptr_t viewKey, uint64_t packedOffset) noexcept {
        if (viewKey == 0) return false;
        for (size_t i = 0; i < count; ++i) {
            if (views[i].viewKey == viewKey) {
                views[i].savedPackedOffset = packedOffset;
                active = true;
                return true;
            }
        }
        if (count >= kMaxViews) return false;
        ViewScrollSnapshot entry{};
        entry.viewKey = viewKey;
        entry.savedPackedOffset = packedOffset;
        views[count++] = entry;
        active = true;
        return true;
    }

    bool RecordBrushPin(
        uintptr_t viewKey,
        const Point2d& targetCanvasPt,
        const Point2d& targetWinPt,
        double dpiScale) noexcept
    {
        if (viewKey == 0) return false;
        for (size_t i = 0; i < count; ++i) {
            if (views[i].viewKey == viewKey) {
                views[i].hasBrushPin = true;
                views[i].targetCanvasPt = targetCanvasPt;
                views[i].targetWinPt = targetWinPt;
                views[i].dpiScale = dpiScale;
                active = true;
                return true;
            }
        }
        if (count >= kMaxViews) return false;
        ViewScrollSnapshot entry{};
        entry.viewKey = viewKey;
        entry.hasBrushPin = true;
        entry.targetCanvasPt = targetCanvasPt;
        entry.targetWinPt = targetWinPt;
        entry.dpiScale = dpiScale;
        views[count++] = entry;
        active = true;
        return true;
    }

    const ViewScrollSnapshot* Find(uintptr_t viewKey) const noexcept {
        if (!active || viewKey == 0) return nullptr;
        for (size_t i = 0; i < count; ++i) {
            if (views[i].viewKey == viewKey) {
                return &views[i];
            }
        }
        return nullptr;
    }
};

struct FlipCacheEntry {
    bool valid = false;
    uintptr_t viewKey = 0;
    Axis axis = Axis::None;
    PivotMode pivotMode = PivotMode::SmartCenter;
    double predictedCenterWinX = 0.0;
    double predictedCenterWinY = 0.0;
    double spanW = 0.0;
    double spanH = 0.0;
    double canvasW = 0.0;
    double canvasH = 0.0;
    bool usedCanvasCenter = false;
    bool usedBrushCursor = false;
    Point2d cursorLocalWin{};
    Point2d pivotCanvas{};
    uint64_t stamp = 0;
};

struct SmartPivotResult {
    Point2d pivotCanvas{};
    bool usedCanvasCenter = false;
    bool usedBrushCursor = false;
    bool reusedFromCache = false;
    FlipCacheEntry nextState{};
};

inline bool IsFinitePoint(const Point2d& p) noexcept {
    return std::isfinite(p.x) && std::isfinite(p.y);
}

inline double QuantizeSpan(double v) noexcept {
    return std::floor(v * 10000.0 + 0.5) * 0.0001;
}

// Computes the exact window-space reflection center used by CSP 5.1.5's
// GetViewportCenterInCanvasCoords (0x2a9f370 -> 0x210db70: sar 1, then +0.5).
inline Point2d NativeViewportPivotWin(const RectI& rc) noexcept {
    const double sumX = static_cast<double>(rc.left) + static_cast<double>(rc.right);
    const double sumY = static_cast<double>(rc.top) + static_cast<double>(rc.bottom);
    return {std::floor(sumX * 0.5) + 0.5, std::floor(sumY * 0.5) + 0.5};
}

// Computes the optimal flip pivot in canvas coordinates:
// - If the rotated/scaled canvas fits within the viewport on the flipped axis,
//   or the canvas center lies inside the viewport on that axis, anchors the
//   exact canvas geometric center (W/2, H/2) so the canvas flips strictly in
//   place with zero displacement.
// - Otherwise (deeply zoomed into an off-center region with canvas center
//   outside the viewport), keeps CSP's native viewport-center pivot so the
//   local detail currently under focus stays centered on screen.
// - When toggling flip back without panning/zooming in between, reuses the
//   paired branch & pivot so double-flip is an exact 0-pixel involution even
//   right on the viewport-edge threshold or at fractional DPI scales.
inline SmartPivotResult ComputeSmartPivot(
    Axis axis,
    uintptr_t viewKey,
    double canvasW,
    double canvasH,
    const RectI& viewport,
    const Point2d& p00Win,
    const Point2d& pW0Win,
    const Point2d& p0HWin,
    const Point2d& nativePivotCanvas,
    const FlipCacheEntry* previous,
    uint64_t nextStamp) noexcept
{
    SmartPivotResult out{};
    out.pivotCanvas = nativePivotCanvas;
    out.usedCanvasCenter = false;
    out.reusedFromCache = false;

    if (axis != Axis::Horz && axis != Axis::Vert) {
        return out;
    }
    const double vw = static_cast<double>(viewport.right) - static_cast<double>(viewport.left);
    const double vh = static_cast<double>(viewport.bottom) - static_cast<double>(viewport.top);
    if (!(vw > 0.0) || !(vh > 0.0) || !(canvasW > 0.0) || !(canvasH > 0.0) ||
        !std::isfinite(canvasW) || !std::isfinite(canvasH) ||
        !IsFinitePoint(p00Win) || !IsFinitePoint(pW0Win) || !IsFinitePoint(p0HWin) ||
        !IsFinitePoint(nativePivotCanvas)) {
        return out;
    }

    const double ux = pW0Win.x - p00Win.x;
    const double uy = pW0Win.y - p00Win.y;
    const double vx = p0HWin.x - p00Win.x;
    const double vy = p0HWin.y - p00Win.y;
    const double det = ux * vy - uy * vx;
    if (!std::isfinite(det) || std::fabs(det) < 1e-9) {
        return out;
    }

    const double centerWinX = 0.5 * (pW0Win.x + p0HWin.x);
    const double centerWinY = 0.5 * (pW0Win.y + p0HWin.y);
    const double spanW = std::fabs(ux) + std::fabs(vx);
    const double spanH = std::fabs(uy) + std::fabs(vy);
    if (!std::isfinite(centerWinX) || !std::isfinite(centerWinY) ||
        !std::isfinite(spanW) || !std::isfinite(spanH)) {
        return out;
    }

    const Point2d pivWin = NativeViewportPivotWin(viewport);
    const Point2d canvasCenter{canvasW * 0.5, canvasH * 0.5};

    bool useCanvasCenter = false;
    Point2d chosenPivot = nativePivotCanvas;
    bool reused = false;

    if (previous && previous->valid && previous->viewKey == viewKey && previous->axis == axis &&
        previous->pivotMode == PivotMode::SmartCenter &&
        std::fabs(centerWinX - previous->predictedCenterWinX) <= 2.0 &&
        std::fabs(centerWinY - previous->predictedCenterWinY) <= 2.0 &&
        std::fabs(spanW - previous->spanW) <= 1.0 &&
        std::fabs(spanH - previous->spanH) <= 1.0 &&
        std::fabs(canvasW - previous->canvasW) < 0.5 &&
        std::fabs(canvasH - previous->canvasH) < 0.5 &&
        IsFinitePoint(previous->pivotCanvas)) {
        useCanvasCenter = previous->usedCanvasCenter;
        chosenPivot = useCanvasCenter ? canvasCenter : previous->pivotCanvas;
        reused = true;
    } else {
        if (axis == Axis::Horz) {
            const double spanWQ = QuantizeSpan(spanW);
            useCanvasCenter = (spanWQ <= vw) || (std::fabs(centerWinX - pivWin.x) <= vw * 0.5);
        } else {
            const double spanHQ = QuantizeSpan(spanH);
            useCanvasCenter = (spanHQ <= vh) || (std::fabs(centerWinY - pivWin.y) <= vh * 0.5);
        }
        chosenPivot = useCanvasCenter ? canvasCenter : nativePivotCanvas;
    }

    const double predX = useCanvasCenter
        ? centerWinX
        : (axis == Axis::Horz ? (2.0 * pivWin.x - centerWinX) : centerWinX);
    const double predY = useCanvasCenter
        ? centerWinY
        : (axis == Axis::Vert ? (2.0 * pivWin.y - centerWinY) : centerWinY);

    out.pivotCanvas = chosenPivot;
    out.usedCanvasCenter = useCanvasCenter;
    out.reusedFromCache = reused;
    out.nextState.valid = true;
    out.nextState.viewKey = viewKey;
    out.nextState.axis = axis;
    out.nextState.pivotMode = PivotMode::SmartCenter;
    out.nextState.predictedCenterWinX = predX;
    out.nextState.predictedCenterWinY = predY;
    out.nextState.spanW = spanW;
    out.nextState.spanH = spanH;
    out.nextState.canvasW = canvasW;
    out.nextState.canvasH = canvasH;
    out.nextState.usedCanvasCenter = useCanvasCenter;
    out.nextState.usedBrushCursor = false;
    out.nextState.pivotCanvas = chosenPivot;
    out.nextState.stamp = nextStamp;
    return out;
}

// Self-calibrating Win32 screen cursor -> PWView local coordinate conversion.
// Works identically whether PWView::GetRect is logical or physical pixels,
// matching CSP's pixel-center (+0.5) convention (0x2a9f3bb).
inline bool MapScreenCursorToViewLocal(
    const RectI& localRect,
    const RectI& screenRect,
    int32_t cursorScreenX,
    int32_t cursorScreenY,
    Point2d& outLocal) noexcept
{
    const double localW = static_cast<double>(localRect.right) - static_cast<double>(localRect.left);
    const double localH = static_cast<double>(localRect.bottom) - static_cast<double>(localRect.top);
    const double screenW = static_cast<double>(screenRect.right) - static_cast<double>(screenRect.left);
    const double screenH = static_cast<double>(screenRect.bottom) - static_cast<double>(screenRect.top);
    if (!(localW > 0.0) || !(localH > 0.0) || !(screenW > 0.0) || !(screenH > 0.0)) {
        return false;
    }
    if (cursorScreenX < screenRect.left || cursorScreenX >= screenRect.right ||
        cursorScreenY < screenRect.top || cursorScreenY >= screenRect.bottom) {
        return false;
    }
    const double nx = (static_cast<double>(cursorScreenX - screenRect.left) + 0.5) / screenW;
    const double ny = (static_cast<double>(cursorScreenY - screenRect.top) + 0.5) / screenH;
    outLocal.x = static_cast<double>(localRect.left) + nx * localW;
    outLocal.y = static_cast<double>(localRect.top) + ny * localH;
    return IsFinitePoint(outLocal);
}

// Given post-transform canvas dimensions `(postW, postH)` and `editMode` (0..4),
// recovers the pre-transform canvas dimensions `(outPreW, outPreH)`.
// Modes 0 (CW 90) and 2 (CCW 90) swap width/height; modes 1/3/4 preserve them.
inline bool PreTransformCanvasDimensions(
    double postW,
    double postH,
    int editMode,
    double& outPreW,
    double& outPreH) noexcept
{
    if (!(postW > 0.0) || !(postH > 0.0) || !std::isfinite(postW) || !std::isfinite(postH)) {
        return false;
    }
    if (editMode == 0 || editMode == 2) {
        outPreW = postH;
        outPreH = postW;
        return true;
    }
    if (editMode == 1 || editMode == 3 || editMode == 4) {
        outPreW = postW;
        outPreH = postH;
        return true;
    }
    return false;
}

// Tracks an Edit -> Rotate/Flip Canvas command across CSP 5.1.5's deferred
// WholeCanvasTransformed notification (0x5a5d70 enqueues event 0x55ca4d8 onto
// [doc + 0x78] and returns BEFORE 0x51d2ce -> 0x2aadcb0 OnWholeCanvasTransformed
// executes). Supports multi-window views of the same document while preventing
// duplicate consumption on the same view container or stale reuse on Undo/Redo.
struct PendingEditFlipTracker {
    static constexpr uint64_t kPostCompletionWindowMs = 2000;
    static constexpr size_t kMaxConsumedContainers = 8;

    bool active = false;
    bool inFlight = false;
    int depth = 0;
    int mode = -1;
    bool hasCursor = false;
    int32_t cursorScreenX = 0;
    int32_t cursorScreenY = 0;
    uint64_t completedStampMs = 0;
    uintptr_t consumedContainers[kMaxConsumedContainers]{};
    size_t consumedCount = 0;

    void Clear() noexcept {
        active = false;
        inFlight = false;
        depth = 0;
        mode = -1;
        hasCursor = false;
        cursorScreenX = 0;
        cursorScreenY = 0;
        completedStampMs = 0;
        consumedCount = 0;
    }

    void Begin(int editMode, bool cursorValid, int32_t sx, int32_t sy) noexcept {
        ++depth;
        if (depth != 1) return;
        Clear();
        depth = 1;
        if (editMode < 0 || editMode > 4) return;
        active = true;
        inFlight = true;
        mode = editMode;
        hasCursor = cursorValid;
        cursorScreenX = sx;
        cursorScreenY = sy;
    }

    void End(bool succeeded, uint64_t nowMs) noexcept {
        if (depth > 0) --depth;
        if (depth != 0) return;
        if (!active) return;
        if (!succeeded) {
            Clear();
            return;
        }
        inFlight = false;
        completedStampMs = nowMs;
    }

    void Cancel() noexcept {
        if (depth == 0) {
            Clear();
        }
    }

    bool TryConsumeForContainer(
        uintptr_t containerKey,
        uint64_t nowMs,
        int& outMode,
        bool& outHasCursor,
        int32_t& outScreenX,
        int32_t& outScreenY) noexcept
    {
        if (!active || containerKey == 0) return false;
        if (!inFlight) {
            if (nowMs < completedStampMs || (nowMs - completedStampMs) > kPostCompletionWindowMs) {
                Clear();
                return false;
            }
        }
        for (size_t i = 0; i < consumedCount; ++i) {
            if (consumedContainers[i] == containerKey) {
                return false;
            }
        }
        if (consumedCount < kMaxConsumedContainers) {
            consumedContainers[consumedCount++] = containerKey;
        }
        outMode = mode;
        outHasCursor = hasCursor;
        outScreenX = cursorScreenX;
        outScreenY = cursorScreenY;
        return true;
    }
};

// Exact pixel/coordinate image of canvas point p under CSP's 5 Edit -> Rotate/Flip Canvas modes:
// 0 = CW 90, 1 = 180, 2 = CCW 90, 3 = Flip H, 4 = Flip V.
inline bool TransformCanvasPoint(
    const Point2d& p,
    double canvasW,
    double canvasH,
    int editMode,
    Point2d& out) noexcept
{
    if (!(canvasW > 0.0) || !(canvasH > 0.0) || !IsFinitePoint(p)) return false;
    switch (editMode) {
    case 0: out = {canvasH - p.y, p.x}; return true;           // CW 90
    case 1: out = {canvasW - p.x, canvasH - p.y}; return true; // 180
    case 2: out = {p.y, canvasW - p.x}; return true;           // CCW 90
    case 3: out = {canvasW - p.x, p.y}; return true;           // Flip H
    case 4: out = {p.x, canvasH - p.y}; return true;           // Flip V
    default: return false;
    }
}

// Given a canvas point currently rendered at `actualWin` that must stay pinned
// at `targetWin`, computes the exact integer scrollOffset delta in surface pixels.
inline ScrollOffset ComputeScrollAdjustment(
    const ScrollOffset& currentOffset,
    const Point2d& actualWin,
    const Point2d& targetWin,
    double dpiScale) noexcept
{
    if (!IsFinitePoint(actualWin) || !IsFinitePoint(targetWin) ||
        !std::isfinite(dpiScale) || !(dpiScale > 0.0)) {
        return currentOffset;
    }
    const double dx = std::floor((targetWin.x - actualWin.x) * dpiScale + 0.5);
    const double dy = std::floor((targetWin.y - actualWin.y) * dpiScale + 0.5);
    auto addClamp = [](int32_t base, double delta) -> int32_t {
        const double sum = static_cast<double>(base) + delta;
        if (sum >= static_cast<double>(INT32_MAX)) return INT32_MAX;
        if (sum <= static_cast<double>(INT32_MIN)) return INT32_MIN;
        return static_cast<int32_t>(sum);
    };
    return {addClamp(currentOffset.x, dx), addClamp(currentOffset.y, dy)};
}

// Computes the brush-cursor-anchored flip pivot for View Flip (Axis::Horz / Vert).
// Reuses the cached brush pivot when double-flipping without moving the brush or
// panning/zooming, ensuring an exact 0-pixel round-trip involution.
inline SmartPivotResult ComputeBrushPivot(
    Axis axis,
    uintptr_t viewKey,
    double canvasW,
    double canvasH,
    const RectI& viewport,
    const Point2d& p00Win,
    const Point2d& pW0Win,
    const Point2d& p0HWin,
    const Point2d& cursorLocalWin,
    const Point2d& cursorCanvasPt,
    const Point2d& nativePivotCanvas,
    const FlipCacheEntry* previous,
    uint64_t nextStamp) noexcept
{
    SmartPivotResult out{};
    out.pivotCanvas = nativePivotCanvas;
    if (axis != Axis::Horz && axis != Axis::Vert) {
        return out;
    }
    const double vw = static_cast<double>(viewport.right) - static_cast<double>(viewport.left);
    const double vh = static_cast<double>(viewport.bottom) - static_cast<double>(viewport.top);
    if (!(vw > 0.0) || !(vh > 0.0) || !(canvasW > 0.0) || !(canvasH > 0.0) ||
        !std::isfinite(canvasW) || !std::isfinite(canvasH) ||
        !IsFinitePoint(p00Win) || !IsFinitePoint(pW0Win) || !IsFinitePoint(p0HWin) ||
        !IsFinitePoint(cursorLocalWin) || !IsFinitePoint(cursorCanvasPt)) {
        return ComputeSmartPivot(axis, viewKey, canvasW, canvasH, viewport,
                                 p00Win, pW0Win, p0HWin, nativePivotCanvas, previous, nextStamp);
    }

    const double ux = pW0Win.x - p00Win.x;
    const double uy = pW0Win.y - p00Win.y;
    const double vx = p0HWin.x - p00Win.x;
    const double vy = p0HWin.y - p00Win.y;
    const double det = ux * vy - uy * vx;
    if (!std::isfinite(det) || std::fabs(det) < 1e-9) {
        return ComputeSmartPivot(axis, viewKey, canvasW, canvasH, viewport,
                                 p00Win, pW0Win, p0HWin, nativePivotCanvas, previous, nextStamp);
    }

    const double centerWinX = 0.5 * (pW0Win.x + p0HWin.x);
    const double centerWinY = 0.5 * (pW0Win.y + p0HWin.y);
    const double spanW = std::fabs(ux) + std::fabs(vx);
    const double spanH = std::fabs(uy) + std::fabs(vy);

    Point2d chosenPivot = cursorCanvasPt;
    bool reused = false;
    if (previous && previous->valid && previous->viewKey == viewKey && previous->axis == axis &&
        previous->pivotMode == PivotMode::BrushCursor && previous->usedBrushCursor &&
        std::fabs(cursorLocalWin.x - previous->cursorLocalWin.x) <= 1.0 &&
        std::fabs(cursorLocalWin.y - previous->cursorLocalWin.y) <= 1.0 &&
        std::fabs(centerWinX - previous->predictedCenterWinX) <= 2.5 &&
        std::fabs(centerWinY - previous->predictedCenterWinY) <= 2.5 &&
        std::fabs(spanW - previous->spanW) <= 1.0 &&
        std::fabs(spanH - previous->spanH) <= 1.0 &&
        std::fabs(canvasW - previous->canvasW) < 0.5 &&
        std::fabs(canvasH - previous->canvasH) < 0.5 &&
        IsFinitePoint(previous->pivotCanvas)) {
        chosenPivot = previous->pivotCanvas;
        reused = true;
    }

    const double predX = (axis == Axis::Horz) ? (2.0 * cursorLocalWin.x - centerWinX) : centerWinX;
    const double predY = (axis == Axis::Vert) ? (2.0 * cursorLocalWin.y - centerWinY) : centerWinY;

    out.pivotCanvas = chosenPivot;
    out.usedCanvasCenter = false;
    out.usedBrushCursor = true;
    out.reusedFromCache = reused;
    out.nextState.valid = true;
    out.nextState.viewKey = viewKey;
    out.nextState.axis = axis;
    out.nextState.pivotMode = PivotMode::BrushCursor;
    out.nextState.predictedCenterWinX = predX;
    out.nextState.predictedCenterWinY = predY;
    out.nextState.spanW = spanW;
    out.nextState.spanH = spanH;
    out.nextState.canvasW = canvasW;
    out.nextState.canvasH = canvasH;
    out.nextState.usedCanvasCenter = false;
    out.nextState.usedBrushCursor = true;
    out.nextState.cursorLocalWin = cursorLocalWin;
    out.nextState.pivotCanvas = chosenPivot;
    out.nextState.stamp = nextStamp;
    return out;
}

// Rate-limits long-press OS auto-repeat flips while NEVER dropping deliberate
// fresh taps (even rapid multi-taps queued before Flip #1 finishes) or mouse /
// toolbar / Quick Access clicks.
struct ShortcutHoldThrottle {
    static constexpr uint64_t kDefaultIntervalMs = 1000;
    static constexpr uint64_t kViewFlipIntervalMs = 300;
    static constexpr uint64_t kAsyncDispatchWindowMs = 300;
    static constexpr uint64_t kAsyncArmHoldWindowMs = 300;
    static constexpr uint64_t kPostReleaseDrainMs = 200;
    static constexpr uint64_t kStaleHeldKeyTimeoutMs = 600;
    static constexpr size_t kMaxHeldKeys = 16;

    struct HeldKey {
        bool used = false;
        uint32_t keyCode = 0;
        uint32_t modifiers = 0;
        uint64_t lastDownMs = 0;
    };

    struct LastKeyDown {
        bool valid = false;
        bool isRepeat = false;
        bool osRepeatFlag = false;
        uint32_t keyCode = 0;
        uint32_t modifiers = 0;
        uint64_t ms = 0;
    };

    HeldKey held[kMaxHeldKeys]{};
    LastKeyDown lastKeyDown{};
    uint32_t recentFreshKey = 0;
    uint32_t recentFreshMods = 0;
    uint64_t recentFreshMs = 0;
    uint32_t recentFreshTokens = 0;
    bool hasActiveHold = false;
    bool sawRepeatDuringHold = false;
    uint32_t activeKeyCode = 0;
    uint32_t activeModifiers = 0;
    uint64_t lastFlipMs = 0;
    uint64_t holdReleasedAtMs = 0;
    uint64_t intervalMs = kDefaultIntervalMs;

    void Reset() noexcept {
        for (auto& h : held) h = HeldKey{};
        lastKeyDown = LastKeyDown{};
        recentFreshKey = 0;
        recentFreshMods = 0;
        recentFreshMs = 0;
        recentFreshTokens = 0;
        hasActiveHold = false;
        sawRepeatDuringHold = false;
        activeKeyCode = 0;
        activeModifiers = 0;
        lastFlipMs = 0;
        holdReleasedAtMs = 0;
    }

    // Call on keydown (type == 1) before CSP dispatches shortcuts.
    // Returns true if this keydown is a repeat/long-press (OS KF_REPEAT, repeatCount > 1,
    // or rapid repeated keydown without an intervening keyup for the same keyCode).
    bool OnKeyDown(
        uint32_t keyCode,
        uint32_t modifiers,
        bool osRepeatFlag,
        uint32_t repeatCount,
        uint64_t nowMs = 0) noexcept
    {
        bool alreadyHeld = false;
        size_t freeSlot = kMaxHeldKeys;
        for (size_t i = 0; i < kMaxHeldKeys; ++i) {
            if (held[i].used && held[i].keyCode == keyCode) {
                // Auto-heal stale held[] entry if focus loss dropped WM_KEYUP and
                // a fresh non-OS-repeat press arrives > 600ms later.
                const bool staleHeld =
                    !osRepeatFlag && repeatCount <= 1 &&
                    nowMs != 0 && held[i].lastDownMs != 0 &&
                    nowMs >= held[i].lastDownMs &&
                    (nowMs - held[i].lastDownMs) >= kStaleHeldKeyTimeoutMs;
                if (!staleHeld) {
                    alreadyHeld = true;
                }
                held[i].modifiers = modifiers;
                held[i].lastDownMs = nowMs;
                freeSlot = i;
                break;
            }
            if (!held[i].used && freeSlot == kMaxHeldKeys) {
                freeSlot = i;
            }
        }
        if (!alreadyHeld && (freeSlot == kMaxHeldKeys || !held[freeSlot].used || held[freeSlot].keyCode != keyCode)) {
            const size_t idx = (freeSlot < kMaxHeldKeys) ? freeSlot : 0;
            held[idx] = HeldKey{true, keyCode, modifiers, nowMs};
        }
        const bool isRepeat = osRepeatFlag || (repeatCount > 1) || alreadyHeld;
        if (!isRepeat) {
            const bool sameFreshKey =
                recentFreshTokens > 0 &&
                recentFreshKey == keyCode &&
                recentFreshMods == modifiers &&
                (nowMs == 0 || (nowMs >= recentFreshMs && (nowMs - recentFreshMs) <= kAsyncDispatchWindowMs));
            if (sameFreshKey) {
                if (recentFreshTokens < 8) ++recentFreshTokens;
            } else {
                recentFreshKey = keyCode;
                recentFreshMods = modifiers;
                recentFreshTokens = 1;
            }
            recentFreshMs = nowMs;
            holdReleasedAtMs = 0;
        } else if (hasActiveHold && keyCode == activeKeyCode && modifiers == activeModifiers) {
            sawRepeatDuringHold = true;
        }
        lastKeyDown = LastKeyDown{true, isRepeat, osRepeatFlag, keyCode, modifiers, nowMs};
        return isRepeat;
    }

    // Only drop strictly OS-flagged auto-repeat (KF_REPEAT) keydowns right at
    // OnKeyCallback for the proven active flip key, so a missed WM_KEYUP from a
    // tablet/ExpressKey driver can NEVER swallow a deliberate tap.
    bool ShouldSuppressRepeatAtKeyCallback(
        uint32_t keyCode,
        uint32_t modifiers,
        bool osRepeatFlag,
        uint64_t nowMs,
        uint64_t customIntervalMs = 0) const noexcept
    {
        if (!osRepeatFlag || !hasActiveHold) return false;
        if (keyCode != activeKeyCode || modifiers != activeModifiers) return false;
        const uint64_t limit = (customIntervalMs > 0) ? customIntervalMs : intervalMs;
        return nowMs >= lastFlipMs && (nowMs - lastFlipMs) < limit;
    }

    // Call on keyup (type == 2). Clears held state for this keyCode and resets
    // any active flip hold matching this keyCode (or any modifier change).
    void OnKeyUp(uint32_t keyCode, uint32_t modifiersAfter, uint64_t nowMs = 0) noexcept {
        for (auto& h : held) {
            if (h.used && h.keyCode == keyCode) {
                h = HeldKey{};
            }
        }
        if (hasActiveHold && (keyCode == activeKeyCode || modifiersAfter != activeModifiers)) {
            if (sawRepeatDuringHold && nowMs != 0) {
                holdReleasedAtMs = nowMs;
            } else {
                holdReleasedAtMs = 0;
            }
            hasActiveHold = false;
            sawRepeatDuringHold = false;
            activeKeyCode = 0;
            activeModifiers = 0;
            lastFlipMs = 0;
        }
    }

    // Call from a flip handler while synchronously inside a keydown shortcut scope.
    bool ShouldAllowShortcutFlip(
        uint32_t keyCode,
        uint32_t modifiers,
        bool isRepeat,
        uint64_t nowMs,
        uint64_t customIntervalMs = 0) noexcept
    {
        const uint64_t limit = (customIntervalMs > 0) ? customIntervalMs : intervalMs;
        if (!isRepeat) {
            if (recentFreshTokens > 0 && recentFreshKey == keyCode && recentFreshMods == modifiers) {
                --recentFreshTokens;
            }
            hasActiveHold = true;
            sawRepeatDuringHold = false;
            holdReleasedAtMs = 0;
            activeKeyCode = keyCode;
            activeModifiers = modifiers;
            lastFlipMs = nowMs;
            return true;
        }
        if (!hasActiveHold || activeKeyCode != keyCode || activeModifiers != modifiers) {
            hasActiveHold = true;
            sawRepeatDuringHold = true;
            holdReleasedAtMs = 0;
            activeKeyCode = keyCode;
            activeModifiers = modifiers;
            lastFlipMs = nowMs;
            return true;
        }
        sawRepeatDuringHold = true;
        if (nowMs >= lastFlipMs && (nowMs - lastFlipMs) < limit) {
            return false;
        }
        lastFlipMs = nowMs;
        return true;
    }

    // Call from a flip handler when invoked asynchronously (outside OnKeyCallback).
    // Deliberate fresh taps (recentFreshTokens > 0 within async window) and mouse /
    // menu / toolbar clicks ALWAYS pass immediately with 0 drops; only active OS
    // auto-repeats (and leftover repeats draining right after releasing a held key)
    // are throttled.
    bool ShouldAllowAsyncShortcutFlip(uint64_t nowMs, uint64_t customIntervalMs = 0) noexcept {
        const uint64_t limit = (customIntervalMs > 0) ? customIntervalMs : intervalMs;
        if (recentFreshTokens > 0 &&
            (recentFreshMs == 0 || (nowMs >= recentFreshMs && (nowMs - recentFreshMs) <= kAsyncDispatchWindowMs))) {
            --recentFreshTokens;
            if (recentFreshMs != 0 && nowMs >= recentFreshMs &&
                (nowMs - recentFreshMs) <= kAsyncArmHoldWindowMs) {
                bool stillHeld = false;
                for (const auto& h : held) {
                    if (h.used && h.keyCode == recentFreshKey) {
                        stillHeld = true;
                        break;
                    }
                }
                if (stillHeld) {
                    hasActiveHold = true;
                    sawRepeatDuringHold = false;
                    activeKeyCode = recentFreshKey;
                    activeModifiers = recentFreshMods;
                    lastFlipMs = nowMs;
                }
            }
            holdReleasedAtMs = 0;
            return true;
        }
        if (!hasActiveHold && holdReleasedAtMs != 0 &&
            nowMs >= holdReleasedAtMs && (nowMs - holdReleasedAtMs) <= kPostReleaseDrainMs) {
            return false;
        }
        if (hasActiveHold) {
            bool stillHeld = false;
            for (const auto& h : held) {
                if (h.used && h.keyCode == activeKeyCode) {
                    stillHeld = true;
                    break;
                }
            }
            if (stillHeld) {
                sawRepeatDuringHold = true;
                if (nowMs >= lastFlipMs && (nowMs - lastFlipMs) < limit) {
                    return false;
                }
                lastFlipMs = nowMs;
                return true;
            }
        }
        return true;
    }
};

// Quantize rotation angle to [0, 3600000) in units of 0.0001 deg so IEEE-754
// ULP drift from (360.0 - (360.0 - theta)) during View Flip never causes false
// cache misses, while genuine user rotation changes immediately mismatch.
inline int64_t QuantizeRotateDeg(double rotateDeg) noexcept {
    if (!std::isfinite(rotateDeg)) return 0;
    double norm = std::fmod(rotateDeg, 360.0);
    if (norm < 0.0) norm += 360.0;
    int64_t q = static_cast<int64_t>(std::floor(norm * 10000.0 + 0.5)) % 3600000LL;
    if (q < 0) q += 3600000LL;
    return q;
}

inline int64_t OppositeQuantizedRotate(int64_t qRot) noexcept {
    int64_t q = qRot % 3600000LL;
    if (q < 0) q += 3600000LL;
    return (q == 0) ? 0 : (3600000LL - q);
}

// Canonical rotation key invariant under View Flip (theta <-> (360 - theta) % 360).
inline int64_t CanonicalFlipRotateKey(int64_t qRot) noexcept {
    const int64_t opp = OppositeQuantizedRotate(qRot);
    return (qRot <= opp) ? qRot : opp;
}

inline int64_t CanonicalFlipRotateKey(double rotateDeg) noexcept {
    return CanonicalFlipRotateKey(QuantizeRotateDeg(rotateDeg));
}

// Dual-slot viewport offscreen surface cache for View Flip at identical scale,
// canonical rotation, display format, and unedited canvas state.
// Dirty/stale slots are RECYCLED into [PWCanvasView + 0x1348] before native
// SetTransform instead of being VirtualFree'd & VirtualAlloc'd on every edit+flip,
// eliminating UI-thread page-fault thrashing while guaranteeing 0 stale pixels.
// Carries a View Flip post-ApplyViewInfo scroll/pin adjustment across CSP 5.1.5's
// deferred notification boundary (0x4fc117 SetReverseHorz -> returns -> 0x4fc11f 0x2a70010
// -> OnViewPropertyChanged -> ApplyViewInfo), so stale ViewInfo+0x40 never snaps the canvas
// back to center and BrushCursor pinning remains exact even on async ApplyViewInfo.
struct PendingViewFlipPostApply {
    static constexpr uint64_t kExpiryMs = 500;

    bool valid = false;
    uintptr_t viewKey = 0;
    bool preserveScroll = false;
    uint64_t savedOffset = 0;
    bool pinToTarget = false;
    Point2d pinCanvasPt{};
    Point2d pinTargetWin{};
    double pinDpiScale = 1.0;
    uint64_t armedAtMs = 0;

    void Clear() noexcept {
        *this = PendingViewFlipPostApply{};
    }

    void ArmPreserveScroll(uintptr_t key, uint64_t packedOff, uint64_t nowMs) noexcept {
        Clear();
        if (key == 0) return;
        valid = true;
        viewKey = key;
        preserveScroll = true;
        savedOffset = packedOff;
        armedAtMs = nowMs;
    }

    void ArmPinToTarget(uintptr_t key, Point2d canvasPt, Point2d targetWin, double dpiScale, uint64_t nowMs) noexcept {
        Clear();
        if (key == 0 || !IsFinitePoint(canvasPt) || !IsFinitePoint(targetWin)) return;
        valid = true;
        viewKey = key;
        pinToTarget = true;
        pinCanvasPt = canvasPt;
        pinTargetWin = targetWin;
        pinDpiScale = (std::isfinite(dpiScale) && dpiScale > 0.0) ? dpiScale : 1.0;
        armedAtMs = nowMs;
    }

    bool TryConsume(uintptr_t key, uint64_t nowMs, PendingViewFlipPostApply& out) noexcept {
        if (!valid || key == 0) return false;
        if (armedAtMs != 0 && nowMs >= armedAtMs && (nowMs - armedAtMs) > kExpiryMs) {
            Clear();
            return false;
        }
        if (viewKey != key) return false;
        out = *this;
        Clear();
        return true;
    }
};

template <typename Handle>
struct FlipSurfaceCache {
    static constexpr size_t kMaxSlots = 4;
    static constexpr size_t kMaxTrackedViews = 16;

    struct Slot {
        bool occupied = false;
        bool dirty = false;
        uintptr_t canvasViewKey = 0;
        uintptr_t mipmap28 = 0;
        uintptr_t mipmap38 = 0;
        uint64_t scaleBits = 0;
        int64_t rotKey = 0;
        int64_t canonicalRotKey = 0;
        int32_t formatA = 0;
        int32_t formatB = 0;
        uint64_t displayHash = 0;
        int32_t totalWidth = 0;
        int32_t totalHeight = 0;
        uint8_t flipMask = 0;
        uint64_t lruTick = 0;
        Handle handle{};
    };

    struct LiveViewState {
        bool valid = false;
        uintptr_t canvasViewKey = 0;
        uintptr_t mipmap28 = 0;
        uintptr_t mipmap38 = 0;
        uintptr_t liveCachePtr = 0;
        uint64_t scaleBits = 0;
        int64_t rotKey = 0;
        int64_t canonicalRotKey = 0;
        int32_t formatA = 0;
        int32_t formatB = 0;
        uint64_t displayHash = 0;
        uint8_t flipMask = 0;
        uint64_t touchTick = 0;
    };

    Slot slots[kMaxSlots]{};
    LiveViewState views[kMaxTrackedViews]{};
    uint64_t tick = 0;
    uint64_t hits = 0;
    uint64_t misses = 0;
    uint64_t stores = 0;
    uint64_t recycles = 0;
    uint64_t dirtyInvalidations = 0;
    uint64_t nonFlipTransforms = 0;

    // Detect whether an incoming PWCanvasView::SetTransform is a pure View Flip
    // even when ApplyViewInfo/SetTransform runs asynchronously AFTER SetReverseHorz
    // returned (outside ViewFlipScope).
    // - If `canvasViewKey` has a prior LiveViewState: requires exact scale, canonical
    //   rotation (theta <-> 360-theta), and a single-axis flipMask toggle (XOR 1 or 2).
    // - If `canvasViewKey` has no prior LiveViewState yet (first flip on an already-open
    //   document): falls back to explicit sync/pending flip axis hint.
    Axis DetectViewFlipAxis(
        uintptr_t canvasViewKey,
        uint64_t scaleBits,
        int64_t canonicalRotKey,
        uint8_t newFlipMask,
        uintptr_t mipmap28,
        uintptr_t mipmap38,
        int32_t formatA,
        int32_t formatB,
        Axis hintAxis,
        uint64_t displayHash = 0) const noexcept
    {
        if (canvasViewKey == 0) return Axis::None;
        const LiveViewState* prev = nullptr;
        for (const auto& v : views) {
            if (v.valid && v.canvasViewKey == canvasViewKey) {
                prev = &v;
                break;
            }
        }
        if (prev) {
            const uint8_t delta = static_cast<uint8_t>(prev->flipMask ^ newFlipMask);
            if ((delta == 1u || delta == 2u) &&
                prev->scaleBits == scaleBits &&
                prev->canonicalRotKey == canonicalRotKey &&
                prev->mipmap28 == mipmap28 &&
                prev->mipmap38 == mipmap38 &&
                prev->formatA == formatA &&
                prev->formatB == formatB &&
                prev->displayHash == displayHash) {
                return (delta == 1u) ? Axis::Horz : Axis::Vert;
            }
            return Axis::None;
        }
        return (hintAxis == Axis::Horz || hintAxis == Axis::Vert) ? hintAxis : Axis::None;
    }

    static void PushRelease(Handle h, Handle* out, size_t maxOut, size_t& count) noexcept {
        if (out && count < maxOut) {
            out[count++] = h;
        }
    }

    size_t OccupiedCount() const noexcept {
        size_t n = 0;
        for (const auto& s : slots) {
            if (s.occupied) ++n;
        }
        return n;
    }

    size_t CleanCount() const noexcept {
        size_t n = 0;
        for (const auto& s : slots) {
            if (s.occupied && !s.dirty) ++n;
        }
        return n;
    }

    LiveViewState* FindOrAllocView(uintptr_t canvasViewKey) noexcept {
        if (canvasViewKey == 0) return nullptr;
        LiveViewState* oldest = &views[0];
        for (auto& v : views) {
            if (v.valid && v.canvasViewKey == canvasViewKey) {
                return &v;
            }
            if (!v.valid) {
                if (oldest->valid) oldest = &v;
            } else if (oldest->valid && v.touchTick < oldest->touchTick) {
                oldest = &v;
            }
        }
        *oldest = LiveViewState{};
        oldest->valid = true;
        oldest->canvasViewKey = canvasViewKey;
        return oldest;
    }

    LiveViewState* FindView(uintptr_t canvasViewKey) noexcept {
        if (canvasViewKey == 0) return nullptr;
        for (auto& v : views) {
            if (v.valid && v.canvasViewKey == canvasViewKey) return &v;
        }
        return nullptr;
    }

    size_t EvictView(uintptr_t canvasViewKey, Handle* outRelease, size_t maxRelease) noexcept {
        size_t released = 0;
        for (auto& s : slots) {
            if (s.occupied && s.canvasViewKey == canvasViewKey) {
                PushRelease(s.handle, outRelease, maxRelease, released);
                s = Slot{};
            }
        }
        return released;
    }

    // Marks slots dirty ONLY (zero VirtualFree during painting; buffer stays parked
    // so the next flip can recycle its CanvasViewCache in-place!).
    size_t MarkDirtyByMipmap(uintptr_t mipmapPtr) noexcept {
        if (mipmapPtr == 0) return 0;
        size_t marked = 0;
        for (auto& s : slots) {
            if (s.occupied && !s.dirty && (s.mipmap28 == mipmapPtr || s.mipmap38 == mipmapPtr)) {
                s.dirty = true;
                ++marked;
                ++dirtyInvalidations;
            }
        }
        return marked;
    }

    // Marks slots belonging to liveCachePtr's view dirty (keeps buffer parked for recycling).
    size_t MarkDirtyByLiveCache(uintptr_t liveCachePtr) noexcept {
        if (liveCachePtr == 0) return 0;
        uintptr_t ownerView = 0;
        for (const auto& v : views) {
            if (v.valid && v.liveCachePtr == liveCachePtr) {
                ownerView = v.canvasViewKey;
                break;
            }
        }
        if (ownerView == 0) return 0;
        size_t marked = 0;
        for (auto& s : slots) {
            if (s.occupied && !s.dirty && s.canvasViewKey == ownerView) {
                s.dirty = true;
                ++marked;
                ++dirtyInvalidations;
            }
        }
        return marked;
    }

    // On zoom/rotate (non-flip SetTransform), mark view's slots dirty so they stay
    // parked for recycling on the next flip at the new zoom/angle.
    void OnNonFlipTransform(
        uintptr_t canvasViewKey,
        uint64_t scaleBits,
        int64_t rotKey,
        int64_t canonicalRotKey,
        uint8_t flipMask,
        uintptr_t mipmap28,
        uintptr_t mipmap38,
        int32_t formatA,
        int32_t formatB,
        uintptr_t liveCachePtr,
        uint64_t displayHash = 0) noexcept
    {
        ++nonFlipTransforms;
        for (auto& s : slots) {
            if (s.occupied && !s.dirty && s.canvasViewKey == canvasViewKey) {
                s.dirty = true;
                ++dirtyInvalidations;
            }
        }
        if (auto* v = FindOrAllocView(canvasViewKey)) {
            v->mipmap28 = mipmap28;
            v->mipmap38 = mipmap38;
            v->liveCachePtr = liveCachePtr;
            v->scaleBits = scaleBits;
            v->rotKey = rotKey;
            v->canonicalRotKey = canonicalRotKey;
            v->formatA = formatA;
            v->formatB = formatB;
            v->displayHash = displayHash;
            v->flipMask = flipMask;
            v->touchTick = ++tick;
        }
    }

    struct BeginResult {
        bool detachedCurrent = false;
        bool hasRecycledForNative = false;
        Handle recycledHandle{};
        size_t releasedCount = 0;
    };

    // Called BEFORE g_origSetTransform during a View Flip.
    BeginResult BeginViewFlip(
        uintptr_t canvasViewKey,
        Axis axis,
        uint64_t scaleBits,
        int64_t rotKey,
        int64_t canonicalRotKey,
        uint8_t newFlipMask,
        uintptr_t mipmap28,
        uintptr_t mipmap38,
        int32_t formatA,
        int32_t formatB,
        bool hasValidCurrentCache,
        int32_t curTotalW,
        int32_t curTotalH,
        Handle currentCacheHandle,
        bool secondaryCacheActive,
        Handle* outRelease,
        size_t maxRelease,
        uint64_t displayHash = 0) noexcept
    {
        BeginResult res{};
        if (canvasViewKey == 0 || (axis != Axis::Horz && axis != Axis::Vert) || secondaryCacheActive) {
            res.releasedCount = EvictView(canvasViewKey, outRelease, maxRelease);
            return res;
        }

        const LiveViewState* prev = FindView(canvasViewKey);
        uint8_t prevFlipMask = static_cast<uint8_t>(newFlipMask ^ (axis == Axis::Horz ? 1u : 2u));
        int64_t prevRotKey = OppositeQuantizedRotate(rotKey);
        if (prev) {
            const bool sameBasis =
                prev->scaleBits == scaleBits &&
                prev->canonicalRotKey == canonicalRotKey &&
                prev->mipmap28 == mipmap28 &&
                prev->mipmap38 == mipmap38 &&
                prev->formatA == formatA &&
                prev->formatB == formatB &&
                prev->displayHash == displayHash;
            if (!sameBasis) {
                for (auto& s : slots) {
                    if (s.occupied && !s.dirty && s.canvasViewKey == canvasViewKey) {
                        s.dirty = true;
                        ++dirtyInvalidations;
                    }
                }
            } else {
                prevFlipMask = prev->flipMask;
                prevRotKey = prev->rotKey;
            }
        }

        if (!hasValidCurrentCache || curTotalW <= 0 || curTotalH <= 0 || prevFlipMask == newFlipMask) {
            return res;
        }

        // Check if a clean match for the target state already exists in slots.
        const Slot* protectedMatch = nullptr;
        for (const auto& s : slots) {
            if (s.occupied && !s.dirty &&
                s.canvasViewKey == canvasViewKey &&
                s.flipMask == newFlipMask &&
                s.scaleBits == scaleBits &&
                s.rotKey == rotKey &&
                s.mipmap28 == mipmap28 &&
                s.mipmap38 == mipmap38 &&
                s.formatA == formatA &&
                s.formatB == formatB &&
                s.displayHash == displayHash) {
                protectedMatch = &s;
                break;
            }
        }

        // On miss, recycle a parked dirty slot with matching (formatA, formatB)
        // into [cv+0x1348] before native SetTransform so native reuses the object!
        if (!protectedMatch) {
            for (auto& s : slots) {
                if (s.occupied && s.dirty &&
                    s.canvasViewKey == canvasViewKey &&
                    s.formatA == formatA &&
                    s.formatB == formatB) {
                    res.hasRecycledForNative = true;
                    res.recycledHandle = s.handle;
                    s = Slot{};
                    ++recycles;
                    break;
                }
            }
        }

        // Pick target slot to save currentCacheHandle (for prevFlipMask).
        // NEVER evict protectedMatch (the exact slot EndViewFlipAndTakeMatch needs!).
        Slot* target = nullptr;
        Slot* oldest = nullptr;
        for (auto& s : slots) {
            if (&s == protectedMatch) continue;
            if (s.occupied && s.canvasViewKey == canvasViewKey && s.flipMask == prevFlipMask) {
                target = &s;
                break;
            }
            if (!oldest) {
                oldest = &s;
            } else if (!s.occupied) {
                if (oldest->occupied) oldest = &s;
            } else if (oldest->occupied) {
                if (s.dirty && !oldest->dirty) oldest = &s;
                else if (s.dirty == oldest->dirty && s.lruTick < oldest->lruTick) oldest = &s;
            }
        }
        if (!target) target = oldest ? oldest : &slots[0];
        if (target->occupied) {
            PushRelease(target->handle, outRelease, maxRelease, res.releasedCount);
        }
        *target = Slot{};
        target->occupied = true;
        target->dirty = false;
        target->canvasViewKey = canvasViewKey;
        target->mipmap28 = mipmap28;
        target->mipmap38 = mipmap38;
        target->scaleBits = scaleBits;
        target->rotKey = prevRotKey;
        target->canonicalRotKey = canonicalRotKey;
        target->formatA = formatA;
        target->formatB = formatB;
        target->displayHash = displayHash;
        target->totalWidth = curTotalW;
        target->totalHeight = curTotalH;
        target->flipMask = prevFlipMask;
        target->lruTick = ++tick;
        target->handle = currentCacheHandle;
        ++stores;
        res.detachedCurrent = true;
        return res;
    }

    // Called AFTER g_origSetTransform during a View Flip.
    bool EndViewFlipAndTakeMatch(
        uintptr_t canvasViewKey,
        uint64_t scaleBits,
        int64_t rotKey,
        int64_t canonicalRotKey,
        uint8_t newFlipMask,
        uintptr_t mipmap28,
        uintptr_t mipmap38,
        int32_t formatA,
        int32_t formatB,
        int32_t expectedTotalW,
        int32_t expectedTotalH,
        bool secondaryCacheActive,
        uintptr_t fallbackLiveCachePtr,
        uintptr_t (*extractPtr)(const Handle&) noexcept,
        Handle& outMatchedHandle,
        uint64_t displayHash = 0) noexcept
    {
        bool matched = false;
        uintptr_t finalLivePtr = fallbackLiveCachePtr;

        if (!secondaryCacheActive && canvasViewKey != 0 && expectedTotalW > 0 && expectedTotalH > 0) {
            for (auto& s : slots) {
                if (s.occupied && !s.dirty &&
                    s.canvasViewKey == canvasViewKey &&
                    s.flipMask == newFlipMask &&
                    s.scaleBits == scaleBits &&
                    s.rotKey == rotKey &&
                    s.mipmap28 == mipmap28 &&
                    s.mipmap38 == mipmap38 &&
                    s.formatA == formatA &&
                    s.formatB == formatB &&
                    s.displayHash == displayHash &&
                    s.totalWidth == expectedTotalW &&
                    s.totalHeight == expectedTotalH) {
                    outMatchedHandle = s.handle;
                    finalLivePtr = extractPtr ? extractPtr(outMatchedHandle) : fallbackLiveCachePtr;
                    s = Slot{};
                    matched = true;
                    ++hits;
                    break;
                }
            }
        }
        if (!matched) {
            ++misses;
        }
        if (auto* v = FindOrAllocView(canvasViewKey)) {
            v->mipmap28 = mipmap28;
            v->mipmap38 = mipmap38;
            v->liveCachePtr = finalLivePtr;
            v->scaleBits = scaleBits;
            v->rotKey = rotKey;
            v->canonicalRotKey = canonicalRotKey;
            v->formatA = formatA;
            v->formatB = formatB;
            v->displayHash = displayHash;
            v->flipMask = newFlipMask;
            v->touchTick = ++tick;
        }
        return matched;
    }

    size_t OnCanvasViewDestroyed(uintptr_t canvasViewKey, Handle* outRelease, size_t maxRelease) noexcept {
        size_t released = EvictView(canvasViewKey, outRelease, maxRelease);
        for (auto& v : views) {
            if (v.valid && v.canvasViewKey == canvasViewKey) {
                v = LiveViewState{};
            }
        }
        return released;
    }

    size_t ClearAll(Handle* outRelease, size_t maxRelease) noexcept {
        size_t released = 0;
        for (auto& s : slots) {
            if (s.occupied) {
                PushRelease(s.handle, outRelease, maxRelease, released);
                s = Slot{};
            }
        }
        for (auto& v : views) {
            v = LiveViewState{};
        }
        return released;
    }
};

} // namespace CanvasFlip
