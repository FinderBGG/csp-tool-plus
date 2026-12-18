#pragma once
// Pure geometry, width-threshold, click-anywhere hit-test, and unified floating
// search-bar layout (left history magnifying glass + center native PWPopupEditBox + right clear 'x')
// for channelB.searchBoxPopup.
// Zero Win32/CSP runtime dependencies for full standalone unit testing.

#include <algorithm>
#include <cstdint>
#include <string>

namespace SearchBoxPopupMath {

struct Config {
    bool enabled              = true;  // Master feature toggle
    bool alwaysPopup          = false; // If true, expand even on wide search bars
    int  narrowThresholdPx96  = 260;   // Auto-expand when search bar logical width < threshold (96 DPI)
    int  popupWidthPx96       = 260;   // Expanded center edit box logical width at 96 DPI (total bar ~318px with wings)
    int  popupHeightPx96      = 24;    // Minimum inner edit height at 96 DPI (CSP inflates +5px border)
};

constexpr Config DefaultConfig() noexcept {
    return Config{true, false, 260, 260, 24};
}

constexpr int kMinThresholdPx96 = 80;
constexpr int kMaxThresholdPx96 = 500;
constexpr int kMinPopupWidth96  = 160;
constexpr int kMaxPopupWidth96  = 480;
constexpr int kMinPopupHeight96 = 18;
constexpr int kMaxPopupHeight96 = 48;

// Exact inflate applied by CSP's PWPopupEditBox::Create (InflateRect(rc, 5, 5))
constexpr int kNativePopupInflatePx = 5;

inline Config SanitizeConfig(Config cfg) noexcept {
    cfg.narrowThresholdPx96 = std::clamp(cfg.narrowThresholdPx96, kMinThresholdPx96, kMaxThresholdPx96);
    cfg.popupWidthPx96      = std::clamp(cfg.popupWidthPx96, kMinPopupWidth96, kMaxPopupWidth96);
    cfg.popupHeightPx96     = std::clamp(cfg.popupHeightPx96, kMinPopupHeight96, kMaxPopupHeight96);
    return cfg;
}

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

constexpr int ScaleDpi(int px96, int dpi) noexcept {
    const int d = (dpi >= 72 && dpi <= 480) ? dpi : 96;
    return (px96 * d + 48) / 96;
}

constexpr int UnscaleDpi(int pxPhysical, int dpi) noexcept {
    const int d = (dpi >= 72 && dpi <= 480) ? dpi : 96;
    return (pxPhysical * 96 + d / 2) / d;
}

enum class ChromeButtonId : uint8_t {
    None    = 0,
    History = 1, // Left search-history magnifying-glass dropdown button
    Clear   = 2, // Right clear 'x' button
};

// Decide whether a WH_MOUSE WM_LBUTTONDOWN on URLayerKeywordField should be intercepted
// to trigger URClearableEditBox::BeginInlineEdit directly (click-anywhere behavior!).
inline bool ShouldInterceptClickAnywhere(
    const Config& cfg,
    const RectI& keywordFieldRect,
    const RectI& clearableRect,
    const RectI& staticTextRect,
    const RectI& clearBtnRect,
    bool clearBtnVisible,
    bool textNonEmpty,
    int clickX,
    int clickY,
    int dpi) noexcept
{
    if (!cfg.enabled) return false;
    if (keywordFieldRect.IsEmpty()) return false;
    if (!keywordFieldRect.Contains(clickX, clickY)) return false;

    // Preserve 1-click native clear button when keyword text is non-empty.
    if (clearBtnVisible && textNonEmpty && !clearBtnRect.IsEmpty() &&
        clearBtnRect.Contains(clickX, clickY)) {
        return false;
    }

    const Config s = SanitizeConfig(cfg);
    const int logicalKwW = UnscaleDpi(keywordFieldRect.Width(), dpi);
    const int logicalClW = clearableRect.IsEmpty() ? 0 : UnscaleDpi(clearableRect.Width(), dpi);

    // Narrow / cramped search bar OR alwaysPopup: clicking ANYWHERE on URLayerKeywordField expands!
    // Check BOTH outer container width and inner clearable width against narrowThresholdPx96 so
    // click-anywhere matches ShouldExpandInlineEdit consistently (e.g. 226px inner edit inside 280px kw).
    if (s.alwaysPopup || logicalKwW < s.narrowThresholdPx96 || logicalClW < s.narrowThresholdPx96) {
        return true;
    }

    // Wide search bar: clicking inside URClearableEditBox outside its PWStaticText still opens cleanly!
    if (!clearableRect.IsEmpty() && clearableRect.Contains(clickX, clickY)) {
        if (staticTextRect.IsEmpty() || !staticTextRect.Contains(clickX, clickY)) {
            return true;
        }
    }
    return false;
}

// Decide whether PWPopupEditBox::RunInlineEdit should expand its opts->screenRect (+0x30).
inline bool ShouldExpandInlineEdit(
    const Config& cfg,
    const RectI& nativeInlineRect,
    bool forcedByClickAnywhere,
    int dpi) noexcept
{
    if (!cfg.enabled) return false;
    if (forcedByClickAnywhere) return true;
    const Config s = SanitizeConfig(cfg);
    if (s.alwaysPopup) return true;
    const int logicalW = nativeInlineRect.IsEmpty() ? 0 : UnscaleDpi(nativeInlineRect.Width(), dpi);
    return logicalW < s.narrowThresholdPx96;
}

struct ExpandedBarLayout {
    RectI chromeScreenRect{};     // Full outer floating bar: [leftWing | centerOuter | rightWing]
    RectI centerOuterRect{};      // Expected PWPopupEditBox outer HWND rect (after CSP's +5px inflate)
    RectI inlineOptsRect{};       // Inner RECT written to [opts + 0x30] before PWPopupEditBox::Create
    RectI leftWingScreenRect{};   // Flush non-overlapping left HWND [centerOuter.left - leftW, top, centerOuter.left, bottom]
    RectI rightWingScreenRect{};  // Flush non-overlapping right HWND [centerOuter.right, top, centerOuter.right + rightW, bottom]
    RectI historyScreenRect{};    // Left magnifying-glass history button (screen coords)
    RectI clearScreenRect{};      // Right clear 'x' button (screen coords)
    RectI historyLocalRect{};     // Left button in left-wing client coords
    RectI clearLocalRect{};       // Right button in right-wing client coords
    int   leftWingW  = 0;
    int   rightWingW = 0;
};

inline int ChromeLeftWingWidth(int dpi) noexcept {
    return ScaleDpi(32, dpi);
}

inline int ChromeRightWingWidth(int dpi) noexcept {
    return ScaleDpi(26, dpi);
}

// Recompute flush non-overlapping left & right wing rectangles snapped pixel-for-pixel
// to an actual PWPopupEditBox outer window rectangle.
inline ExpandedBarLayout SnapChromeToPopupRect(const RectI& actualPopupScreenRect, int dpi) noexcept {
    ExpandedBarLayout out{};
    if (actualPopupScreenRect.IsEmpty()) return out;

    const int leftW  = ChromeLeftWingWidth(dpi);
    const int rightW = ChromeRightWingWidth(dpi);

    out.leftWingW       = leftW;
    out.rightWingW      = rightW;
    out.centerOuterRect = actualPopupScreenRect;
    out.chromeScreenRect = RectI{
        actualPopupScreenRect.left - leftW,
        actualPopupScreenRect.top,
        actualPopupScreenRect.right + rightW,
        actualPopupScreenRect.bottom
    };
    out.inlineOptsRect = RectI{
        actualPopupScreenRect.left + kNativePopupInflatePx,
        actualPopupScreenRect.top + kNativePopupInflatePx,
        actualPopupScreenRect.right - kNativePopupInflatePx,
        actualPopupScreenRect.bottom - kNativePopupInflatePx
    };

    out.leftWingScreenRect = RectI{
        actualPopupScreenRect.left - leftW,
        actualPopupScreenRect.top,
        actualPopupScreenRect.left,
        actualPopupScreenRect.bottom
    };
    out.rightWingScreenRect = RectI{
        actualPopupScreenRect.right,
        actualPopupScreenRect.top,
        actualPopupScreenRect.right + rightW,
        actualPopupScreenRect.bottom
    };

    const int ch = actualPopupScreenRect.Height();
    out.historyLocalRect  = RectI{0, 0, leftW, ch};
    out.clearLocalRect    = RectI{0, 0, rightW, ch};
    out.historyScreenRect = out.leftWingScreenRect;
    out.clearScreenRect   = out.rightWingScreenRect;
    return out;
}

// Compute the unified floating search bar [🔍▾ | PWPopupEditBox | ×] clamped cleanly inside workArea.
// Guarantees both left & right wing buttons stay 100% on-screen even when the search bar is docked
// flush against the left/right/bottom edge of the monitor.
inline ExpandedBarLayout ComputeExpandedBarLayout(
    const RectI& anchorRect,       // Optional URLayerKeywordField screen rect (may be empty)
    const RectI& nativeInlineRect, // Original [opts + 0x30] screen rect from BeginInlineEdit
    const RectI& workArea,
    const Config& cfg,
    int dpi) noexcept
{
    const Config s = SanitizeConfig(cfg);
    const int leftW   = ChromeLeftWingWidth(dpi);
    const int rightW  = ChromeRightWingWidth(dpi);
    const int minEditW = ScaleDpi(s.popupWidthPx96, dpi);
    const int minInnerH = ScaleDpi(18, dpi);
    const int margin  = ScaleDpi(4, dpi);

    const bool hasNativeY = nativeInlineRect.bottom > nativeInlineRect.top;
    const bool hasAnchor  = !anchorRect.IsEmpty();

    const int baseInnerW = (std::max)(nativeInlineRect.Width(), hasAnchor ? (anchorRect.Width() - leftW - rightW) : 0);
    int innerW = (std::max)(minEditW, baseInnerW);

    int innerH = hasNativeY
        ? nativeInlineRect.Height()
        : (hasAnchor ? (std::max)(minInnerH, anchorRect.Height() - kNativePopupInflatePx * 2) : ScaleDpi(s.popupHeightPx96, dpi));
    if (innerH < minInnerH) innerH = minInnerH;

    int outerCenterW = innerW + kNativePopupInflatePx * 2;
    int outerH       = innerH + kNativePopupInflatePx * 2;
    int totalW       = leftW + outerCenterW + rightW;

    const int waW = workArea.Width();
    const int waH = workArea.Height();
    if (waW > 0 && totalW > waW - margin * 2) {
        totalW = (std::max)(leftW + rightW + ScaleDpi(120, dpi), waW - margin * 2);
        outerCenterW = totalW - leftW - rightW;
    }
    if (waH > 0 && outerH > waH - margin * 2) {
        outerH = (std::max)(minInnerH + kNativePopupInflatePx * 2, waH - margin * 2);
    }

    // Align the full floating bar's left edge with the search box (anchorRect) when available
    int barX = hasAnchor ? anchorRect.left : (nativeInlineRect.left - kNativePopupInflatePx - leftW);
    int barY = hasNativeY
        ? (nativeInlineRect.top - kNativePopupInflatePx + ((nativeInlineRect.Height() + kNativePopupInflatePx * 2) - outerH) / 2)
        : (hasAnchor ? (anchorRect.top + (anchorRect.Height() - outerH) / 2) : (nativeInlineRect.top - kNativePopupInflatePx));

    if (waW > 0) {
        if (barX + totalW > workArea.right - margin) barX = workArea.right - margin - totalW;
        if (barX < workArea.left + margin)           barX = workArea.left + margin;
    }
    if (waH > 0) {
        if (barY + outerH > workArea.bottom - margin) barY = workArea.bottom - margin - outerH;
        if (barY < workArea.top + margin)             barY = workArea.top + margin;
    }

    const RectI centerOuter{
        barX + leftW,
        barY,
        barX + leftW + outerCenterW,
        barY + outerH
    };
    return SnapChromeToPopupRect(centerOuter, dpi);
}

inline ChromeButtonId HitTestChromeScreen(const ExpandedBarLayout& lay, int screenX, int screenY) noexcept {
    if (lay.historyScreenRect.Contains(screenX, screenY)) return ChromeButtonId::History;
    if (lay.clearScreenRect.Contains(screenX, screenY))   return ChromeButtonId::Clear;
    return ChromeButtonId::None;
}

// ============================================================================
// Native Search History Dropdown Geometry & Hit-Testing
// ============================================================================
constexpr int kHistoryHitNone  = -1;
constexpr int kHistoryHitClear = -2;

struct HistoryDropdownLayout {
    RectI windowRect{};       // Outer screen rect of HWND_TOPMOST history dropdown
    int   itemCount   = 0;    // Number of native search history rows (0..10+)
    int   padY        = 0;    // Top/bottom inner vertical padding
    int   rowH        = 0;    // Height of each history row & footer row
    int   sepY        = 0;    // Local Y of horizontal separator above Clear History row
    int   sepH        = 0;    // Total separator block height
    int   clearRowTop = 0;    // Local top Y of native Clear History row (only when itemCount > 0)
    bool  flippedAbove = false;
};

inline HistoryDropdownLayout ComputeHistoryDropdownLayout(
    const RectI& barScreenRect,
    const RectI& workArea,
    int itemCount,
    int dpi) noexcept
{
    HistoryDropdownLayout out{};
    if (barScreenRect.IsEmpty()) return out;

    const int n      = (std::max)(0, itemCount);
    const int padY   = ScaleDpi(4, dpi);
    const int rowH   = ScaleDpi(24, dpi);
    const int sepH   = (n > 0) ? ScaleDpi(9, dpi) : 0;
    const int gapY   = ScaleDpi(2, dpi);
    const int margin = ScaleDpi(4, dpi);

    const int w = barScreenRect.Width();
    const int h = (n > 0)
        ? (padY * 2 + n * rowH + sepH + rowH)
        : (padY * 2 + rowH);

    int x = barScreenRect.left;
    int y = barScreenRect.bottom + gapY;
    bool flipped = false;

    const int waW = workArea.Width();
    const int waH = workArea.Height();
    if (waW > 0) {
        if (x + w > workArea.right - margin) x = workArea.right - margin - w;
        if (x < workArea.left + margin)      x = workArea.left + margin;
    }
    if (waH > 0) {
        if (y + h > workArea.bottom - margin) {
            const int aboveY = barScreenRect.top - gapY - h;
            if (aboveY >= workArea.top + margin) {
                y = aboveY;
                flipped = true;
            } else {
                y = (std::max)(workArea.top + margin, workArea.bottom - margin - h);
            }
        }
        if (y < workArea.top + margin) y = workArea.top + margin;
    }

    out.windowRect   = RectI{x, y, x + w, y + h};
    out.itemCount    = n;
    out.padY         = padY;
    out.rowH         = rowH;
    out.sepH         = sepH;
    out.sepY         = (n > 0) ? (padY + n * rowH + sepH / 2) : 0;
    out.clearRowTop  = (n > 0) ? (padY + n * rowH + sepH) : 0;
    out.flippedAbove = flipped;
    return out;
}

inline int HitTestHistoryDropdownScreen(const HistoryDropdownLayout& drop, int screenX, int screenY) noexcept {
    if (drop.windowRect.IsEmpty() || !drop.windowRect.Contains(screenX, screenY)) {
        return kHistoryHitNone;
    }
    if (drop.itemCount <= 0 || drop.rowH <= 0) {
        return kHistoryHitNone;
    }
    const int ly = screenY - drop.windowRect.top;
    if (ly >= drop.padY && ly < drop.padY + drop.itemCount * drop.rowH) {
        const int idx = (ly - drop.padY) / drop.rowH;
        if (idx >= 0 && idx < drop.itemCount) return idx;
    }
    if (ly >= drop.clearRowTop && ly < drop.clearRowTop + drop.rowH) {
        return kHistoryHitClear;
    }
    return kHistoryHitNone;
}

} // namespace SearchBoxPopupMath
