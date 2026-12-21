#pragma once
// Pure math, color conversion, toolbar button geometry, and config logic for
// channelB.navigatorPreview (Navigator-only Grayscale + Color Profile Preview).
// Zero Win32/CSP runtime dependencies so it can be thoroughly unit-tested standalone.

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace NavigatorPreviewMath {

enum class LiveRefreshFps : int32_t {
    Off      = 0,
    Fps15    = 15,
    Fps30    = 30,
    Fps60    = 60,
    Fps90    = 90,
    Fps120   = 120,
    Realtime = -1,
};

constexpr size_t kLiveRefreshOptionCount = 7;

constexpr LiveRefreshFps kLiveRefreshOptions[kLiveRefreshOptionCount] = {
    LiveRefreshFps::Off,
    LiveRefreshFps::Fps15,
    LiveRefreshFps::Fps30,
    LiveRefreshFps::Fps60,
    LiveRefreshFps::Fps90,
    LiveRefreshFps::Fps120,
    LiveRefreshFps::Realtime,
};

constexpr LiveRefreshFps SanitizeLiveRefreshFps(int32_t raw) noexcept {
    switch (raw) {
    case 0:   return LiveRefreshFps::Off;
    case 15:  return LiveRefreshFps::Fps15;
    case 30:  return LiveRefreshFps::Fps30;
    case 60:  return LiveRefreshFps::Fps60;
    case 90:  return LiveRefreshFps::Fps90;
    case 120: return LiveRefreshFps::Fps120;
    case -1:  return LiveRefreshFps::Realtime;
    default:  return LiveRefreshFps::Off;
    }
}

constexpr int64_t LiveRefreshIntervalUs(LiveRefreshFps mode) noexcept {
    switch (mode) {
    case LiveRefreshFps::Fps15:    return 66667; // 1,000,000 / 15
    case LiveRefreshFps::Fps30:    return 33333; // 1,000,000 / 30
    case LiveRefreshFps::Fps60:    return 16667; // 1,000,000 / 60
    case LiveRefreshFps::Fps90:    return 11111; // 1,000,000 / 90
    case LiveRefreshFps::Fps120:   return 8333;  // 1,000,000 / 120
    case LiveRefreshFps::Realtime: return 0;
    case LiveRefreshFps::Off:
    default:                       return 0;
    }
}

constexpr const wchar_t* LiveRefreshMenuLabelForLang(LiveRefreshFps mode, bool english) noexcept {
    switch (mode) {
    case LiveRefreshFps::Off:      return english ? L"Off" : L"无";
    case LiveRefreshFps::Fps15:    return L"15 FPS";
    case LiveRefreshFps::Fps30:    return L"30 FPS";
    case LiveRefreshFps::Fps60:    return L"60 FPS";
    case LiveRefreshFps::Fps90:    return L"90 FPS";
    case LiveRefreshFps::Fps120:   return L"120 FPS";
    case LiveRefreshFps::Realtime: return english ? L"Realtime" : L"实时";
    default:                       return english ? L"Off" : L"无";
    }
}

constexpr const wchar_t* LiveRefreshMenuLabel(LiveRefreshFps mode) noexcept {
    return LiveRefreshMenuLabelForLang(mode, false);
}

inline constexpr LiveRefreshFps kDefaultLiveRefreshFps = LiveRefreshFps::Fps15;

struct Config {
    bool           enabled             = true;                   // Master feature toggle ("导航器增强": live display + preview buttons)
    bool           grayscalePreview    = false;                  // Navigator-only Rec.709 perceptual grayscale preview (mutually exclusive with ICC)
    bool           colorProfilePreview = false;                  // Navigator-only ICC color profile simulation preview (mutually exclusive with Grayscale)
    LiveRefreshFps liveRefreshFps      = kDefaultLiveRefreshFps; // Navigator mid-stroke live refresh FPS mode (default 15 FPS)
};

constexpr Config DefaultConfig() noexcept {
    return Config{true, false, false, kDefaultLiveRefreshFps};
}

constexpr LiveRefreshFps ResolveEffectiveLiveRefreshFps(const Config& cfg) noexcept {
    return cfg.enabled ? SanitizeLiveRefreshFps(static_cast<int32_t>(cfg.liveRefreshFps))
                       : LiveRefreshFps::Off;
}

constexpr int kButtonColWidth96   = 26; // Logical px width at 96 DPI reserved on leftmost toolbar edge
constexpr int kMinToolbarWidth96  = 80; // Don't steal width if toolbar is impossibly tiny
constexpr int kMinToolbarHeight96 = 16; // Hide stacked buttons if toolbar is collapsed/hidden

struct RectI {
    int left   = 0;
    int top    = 0;
    int right  = 0;
    int bottom = 0;

    constexpr int Width() const noexcept { return right - left; }
    constexpr int Height() const noexcept { return bottom - top; }
    constexpr bool IsEmpty() const noexcept { return right <= left || bottom <= top; }
    constexpr bool Contains(int x, int y) const noexcept {
        return x >= left && x < right && y >= top && y < bottom;
    }
};

struct ToolbarLayout {
    bool  visible          = false;
    int   reservedColWidth = 0;
    RectI overlayRect{};      // Leftmost vertical strip in toolbar-local coordinates
    RectI btnGrayscale{};     // Top button (local to overlayRect)
    RectI btnColorProfile{};  // Bottom button (local to overlayRect)
    RectI nativeRow1{};       // Shifted top command bar row (toolbar-local)
    RectI nativeRow2{};       // Shifted bottom command bar row (toolbar-local)
};

constexpr int ScaleDpi(int px96, int dpi) noexcept {
    const int d = (dpi >= 72 && dpi <= 480) ? dpi : 96;
    return (px96 * d + 48) / 96;
}

// Compute Navigator toolbar vertical 2-button layout and shifted native rows.
// toolbarLocalW / toolbarLocalH are the URCanvasNavigatorToolBar dimensions in px.
// row2Visible mirrors whether CSP's second command row (fit/rotate/flip) is shown.
inline ToolbarLayout ComputeToolbarLayout(
    int toolbarLocalW,
    int toolbarLocalH,
    int dpi,
    bool featureEnabled,
    bool toolbarVisible,
    bool row2Visible) noexcept
{
    ToolbarLayout out{};
    if (!featureEnabled || !toolbarVisible) return out;
    const int minW = ScaleDpi(kMinToolbarWidth96, dpi);
    const int minH = ScaleDpi(kMinToolbarHeight96, dpi);
    if (toolbarLocalW < minW || toolbarLocalH < minH) return out;

    const int colW = (std::max)(18, ScaleDpi(kButtonColWidth96, dpi));
    if (toolbarLocalW <= colW + 24) return out;

    out.visible = true;
    out.reservedColWidth = colW;
    out.overlayRect = RectI{0, 0, colW, toolbarLocalH};

    // Vertical stacking: Grayscale on top, Color Profile on bottom.
    // Keep 1px crisp divider/padding so both buttons align cleanly with CSP's 2 command rows.
    const int padX = (std::max)(1, ScaleDpi(2, dpi));
    const int padY = (std::max)(1, ScaleDpi(2, dpi));
    const int gapY = (std::max)(1, ScaleDpi(2, dpi));
    const int availH = (std::max)(2, toolbarLocalH - padY * 2 - gapY);
    const int topH = availH / 2;
    const int botTop = padY + topH + gapY;
    const int botBottom = (std::max)(botTop + 1, toolbarLocalH - padY);

    out.btnGrayscale    = RectI{padX, padY, (std::max)(padX + 1, colW - padX), padY + (std::max)(1, topH)};
    out.btnColorProfile = RectI{padX, botTop, (std::max)(padX + 1, colW - padX), botBottom};

    // Shift both native CSP rows right by colW so there is zero overlap.
    if (row2Visible) {
        const int halfH = toolbarLocalH / 2;
        out.nativeRow1 = RectI{colW, 0, toolbarLocalW, halfH};
        out.nativeRow2 = RectI{colW, halfH, toolbarLocalW, toolbarLocalH};
    } else {
        out.nativeRow1 = RectI{colW, 0, toolbarLocalW, toolbarLocalH};
        out.nativeRow2 = RectI{colW, 0, toolbarLocalW, 0};
    }
    return out;
}

// Effective pipeline flags for a Navigator PWCanvasView:
// - navIccActive mirrors main canvas's "View -> Color Profile -> Preview" whenever main canvas toggles,
//   and can be independently overridden on the Navigator by clicking the Navigator Color Profile button
//   (e.g. clicking OFF while main canvas preview is ON returns Navigator to original unproofed colors).
// - enablePipeline: true when either runIccTransform OR runGrayscalePass is ON (causes
//   PWCanvasView::m_colorProfileEnabled = 1 so the per-tile color translation callback runs).
struct PreviewSyncState {
    bool mainCanvasIcc = false;
    bool navIccActive  = false;
    bool initialized   = false;
};

inline bool OnMainCanvasIccObserved(PreviewSyncState& st, bool newMainIcc) noexcept {
    if (!st.initialized) {
        st.initialized = true;
        st.mainCanvasIcc = newMainIcc;
        if (newMainIcc) {
            const bool changed = !st.navIccActive;
            st.navIccActive = true;
            return changed;
        }
        return false;
    }
    if (newMainIcc != st.mainCanvasIcc) {
        st.mainCanvasIcc = newMainIcc;
        const bool changed = (st.navIccActive != newMainIcc);
        st.navIccActive = newMainIcc;
        return changed;
    }
    return false;
}

inline bool OnUserToggleNavIcc(PreviewSyncState& st, bool newOn) noexcept {
    const bool changed = (st.navIccActive != newOn);
    st.navIccActive = newOn;
    return changed;
}

// Mutually exclusive preview toggles: enabling Grayscale automatically turns OFF
// Color Profile Preview, and enabling Color Profile Preview automatically turns OFF Grayscale.
inline void ApplyGrayscaleToggle(Config& cfg, PreviewSyncState& st, bool on) noexcept {
    cfg.grayscalePreview = on;
    if (on) {
        cfg.colorProfilePreview = false;
        OnUserToggleNavIcc(st, false);
    }
}

inline void ApplyColorProfileToggle(Config& cfg, PreviewSyncState& st, bool on) noexcept {
    cfg.colorProfilePreview = on;
    OnUserToggleNavIcc(st, on);
    if (on) {
        cfg.grayscalePreview = false;
    }
}

inline bool ApplyMainCanvasIccSync(Config& cfg, PreviewSyncState& st, bool newMainIcc) noexcept {
    const bool changed = OnMainCanvasIccObserved(st, newMainIcc);
    if (st.navIccActive && cfg.grayscalePreview) {
        cfg.grayscalePreview = false;
        return true;
    }
    return changed;
}

struct EffectiveRenderMode {
    bool runIccTransform  = false;
    bool runGrayscalePass = false;
    bool enablePipeline   = false;
};

constexpr EffectiveRenderMode ResolveRenderMode(
    const Config& cfg,
    bool navIccActive,
    bool mainCanvasIccEnabled = false) noexcept
{
    if (!cfg.enabled) {
        return EffectiveRenderMode{mainCanvasIccEnabled, false, mainCanvasIccEnabled};
    }
    // Enforce strict mutual exclusion at the render pipeline boundary too.
    const bool runGray = cfg.grayscalePreview;
    const bool runIcc  = !runGray && navIccActive;
    return EffectiveRenderMode{runIcc, runGray, runIcc || runGray};
}

// Rec.709 / sRGB perceptual luminance (0.2126 R + 0.7152 G + 0.0722 B).
// Exact fixed-point weights summing to 256: 54/256 (0.2109) + 183/256 (0.7148) + 19/256 (0.0742) = 1.0000.
// Guarantees pure white (255,255,255) -> 255, pure black (0,0,0) -> 0, and neutral grays (v,v,v) -> v.
constexpr uint8_t RgbToRec709Gray(uint8_t r, uint8_t g, uint8_t b) noexcept {
    const uint32_t lum = (54u * static_cast<uint32_t>(r) +
                          183u * static_cast<uint32_t>(g) +
                          19u * static_cast<uint32_t>(b) + 128u) >> 8;
    return static_cast<uint8_t>(lum > 255u ? 255u : lum);
}

inline void ApplyGrayscalePixelInPlace(uint8_t& r, uint8_t& g, uint8_t& b) noexcept {
    const uint8_t y = RgbToRec709Gray(r, g, b);
    r = y;
    g = y;
    b = y;
}

// BGRA32 buffer helper (preserves Alpha byte verbatim).
inline void ApplyGrayscaleBgraBuffer(
    uint8_t* pixels,
    int width,
    int height,
    int strideBytes) noexcept
{
    if (!pixels || width <= 0 || height <= 0 || strideBytes < width * 4) return;
    for (int y = 0; y < height; ++y) {
        uint8_t* row = pixels + static_cast<size_t>(y) * static_cast<size_t>(strideBytes);
        for (int x = 0; x < width; ++x) {
            uint8_t* px = row + static_cast<size_t>(x) * 4u;
            const uint8_t lum = RgbToRec709Gray(px[2], px[1], px[0]);
            px[0] = lum; // B
            px[1] = lum; // G
            px[2] = lum; // R
            // px[3] (A) untouched
        }
    }
}

enum class ButtonId : uint8_t {
    None         = 0,
    Grayscale    = 1,
    ColorProfile = 2,
};

inline ButtonId HitTestButtons(const ToolbarLayout& layout, int localX, int localY) noexcept {
    if (!layout.visible) return ButtonId::None;
    if (layout.btnGrayscale.Contains(localX, localY)) return ButtonId::Grayscale;
    if (layout.btnColorProfile.Contains(localX, localY)) return ButtonId::ColorProfile;
    return ButtonId::None;
}

constexpr RectI UnionRectI(const RectI& a, const RectI& b) noexcept {
    if (a.IsEmpty()) return b;
    if (b.IsEmpty()) return a;
    return RectI{
        (std::min)(a.left, b.left),
        (std::min)(a.top, b.top),
        (std::max)(a.right, b.right),
        (std::max)(a.bottom, b.bottom),
    };
}

struct LiveRefreshAction {
    bool     flushNow     = false;
    RectI    flushRect{};
    bool     armTimer     = false;
    uint32_t timerDelayMs = 0;
};

// Pure QPC-timestamped zero-drift frame pacer + dirty-rect union coalescer for Navigator live refresh.
// - Off: no-op.
// - Realtime: flushes every valid dirty rect immediately with zero throttling.
// - 15/30/60/90/120 FPS: leading-edge immediate flush when due, phase-locked nextDueUs advancement
//   so quantized pen polling (e.g. 200-500 Hz) sustains exact target FPS with zero drift and zero
//   catch-up burst after idle pauses, plus trailing-edge timer flush for mid-interval pauses.
struct LiveRefreshPacer {
    bool    hasPending = false;
    RectI   pendingRect{};
    int64_t nextDueUs  = 0;
    bool    hasFlushed = false;

    void Reset() noexcept {
        hasPending = false;
        pendingRect = RectI{};
        nextDueUs = 0;
        hasFlushed = false;
    }

    void OnNativeNavInvalidated() noexcept {
        hasPending = false;
        pendingRect = RectI{};
    }

    LiveRefreshAction OnDirtyRect(LiveRefreshFps mode, const RectI& canvasRect, int64_t nowUs) noexcept {
        LiveRefreshAction act{};
        if (mode == LiveRefreshFps::Off || canvasRect.IsEmpty()) return act;

        pendingRect = hasPending ? UnionRectI(pendingRect, canvasRect) : canvasRect;
        hasPending = true;

        if (mode == LiveRefreshFps::Realtime) {
            act.flushNow = true;
            act.flushRect = pendingRect;
            hasPending = false;
            pendingRect = RectI{};
            nextDueUs = nowUs;
            hasFlushed = true;
            return act;
        }

        const int64_t intervalUs = LiveRefreshIntervalUs(mode);
        const bool clockBack = hasFlushed && (nowUs < (nextDueUs - intervalUs * 2));
        if (!hasFlushed || clockBack || nowUs >= nextDueUs) {
            act.flushNow = true;
            act.flushRect = pendingRect;
            hasPending = false;
            pendingRect = RectI{};
            // Advance phase-locked by exactly intervalUs during active strokes; snap to now+interval
            // after an idle gap (>= 1 full missed frame) so there is never a catch-up burst.
            if (!hasFlushed || clockBack || nowUs >= nextDueUs + intervalUs) {
                nextDueUs = nowUs + intervalUs;
            } else {
                nextDueUs += intervalUs;
            }
            hasFlushed = true;
            return act;
        }

        const int64_t remainUs = nextDueUs - nowUs;
        const int64_t delayMs = (remainUs + 999) / 1000;
        act.armTimer = true;
        act.timerDelayMs = static_cast<uint32_t>((std::clamp)(delayMs, int64_t{1}, int64_t{1000}));
        return act;
    }

    LiveRefreshAction OnTimerTick(LiveRefreshFps mode, int64_t nowUs) noexcept {
        LiveRefreshAction act{};
        if (mode == LiveRefreshFps::Off || !hasPending || pendingRect.IsEmpty()) {
            hasPending = false;
            pendingRect = RectI{};
            return act;
        }

        if (mode != LiveRefreshFps::Realtime && hasFlushed) {
            const int64_t intervalUs = LiveRefreshIntervalUs(mode);
            const bool clockBack = (nowUs < (nextDueUs - intervalUs * 2));
            // Allow 1.5ms tolerance for Win32 timer jitter; re-arm if fired significantly early.
            if (!clockBack && nowUs + 1500 < nextDueUs) {
                const int64_t remainUs = nextDueUs - nowUs;
                const int64_t delayMs = (remainUs + 999) / 1000;
                act.armTimer = true;
                act.timerDelayMs = static_cast<uint32_t>((std::clamp)(delayMs, int64_t{1}, int64_t{1000}));
                return act;
            }
            act.flushNow = true;
            act.flushRect = pendingRect;
            hasPending = false;
            pendingRect = RectI{};
            if (clockBack || nowUs >= nextDueUs + intervalUs) {
                nextDueUs = nowUs + intervalUs;
            } else {
                nextDueUs += intervalUs;
            }
            return act;
        }

        act.flushNow = true;
        act.flushRect = pendingRect;
        hasPending = false;
        pendingRect = RectI{};
        nextDueUs = nowUs;
        hasFlushed = true;
        return act;
    }
};

} // namespace NavigatorPreviewMath
