#include "TestAssert.h"
#include "SearchBoxPopupMath.h"
#include <cstdio>

using namespace SearchBoxPopupMath;

static int gFailures = 0;

#define EXPECT_TRUE(cond) do { \
    ::CspPlusTestAssert::RegisterSummaryOnce(); \
    ::CspPlusTestAssert::ExecutedCounter().fetch_add(1u, std::memory_order_relaxed); \
    if (!(cond)) { \
        ::CspPlusTestAssert::FailedCounter().fetch_add(1u, std::memory_order_relaxed); \
        std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #cond); \
        ++gFailures; \
    } \
} while (0)

#define EXPECT_EQ(a, b) do { \
    ::CspPlusTestAssert::RegisterSummaryOnce(); \
    ::CspPlusTestAssert::ExecutedCounter().fetch_add(1u, std::memory_order_relaxed); \
    auto _a = (a); auto _b = (b); \
    if (_a != _b) { \
        ::CspPlusTestAssert::FailedCounter().fetch_add(1u, std::memory_order_relaxed); \
        std::fprintf(stderr, "FAIL line %d: %s (%lld) != %s (%lld)\n", __LINE__, #a, (long long)_a, #b, (long long)_b); \
        ++gFailures; \
    } \
} while (0)

static void TestClickAnywhereHitTest() {
    const Config cfg = DefaultConfig(); // narrowThreshold = 260px @ 96 DPI
    const RectI narrowKw{100, 50, 240, 74};       // 140px wide (< 260)
    const RectI narrowClearable{124, 52, 238, 72};
    const RectI narrowStatic{128, 54, 218, 70};
    const RectI narrowClearBtn{220, 54, 236, 70};

    // Clicking magnifying glass / left icon on narrow bar -> intercepts & expands!
    EXPECT_TRUE(ShouldInterceptClickAnywhere(cfg, narrowKw, narrowClearable, narrowStatic, narrowClearBtn, true, false, 110, 62, 96));
    // Clicking inner text area on narrow bar -> intercepts & expands!
    EXPECT_TRUE(ShouldInterceptClickAnywhere(cfg, narrowKw, narrowClearable, narrowStatic, narrowClearBtn, true, true, 160, 62, 96));
    // Clicking clear 'x' button while text is NON-EMPTY -> lets CSP native 1-click clear handle it!
    EXPECT_TRUE(!ShouldInterceptClickAnywhere(cfg, narrowKw, narrowClearable, narrowStatic, narrowClearBtn, true, true, 228, 62, 96));
    // Clicking clear area while text is EMPTY -> opens expanded search box!
    EXPECT_TRUE(ShouldInterceptClickAnywhere(cfg, narrowKw, narrowClearable, narrowStatic, narrowClearBtn, true, false, 228, 62, 96));
    // Clicking outside container -> never intercepts
    EXPECT_TRUE(!ShouldInterceptClickAnywhere(cfg, narrowKw, narrowClearable, narrowStatic, narrowClearBtn, true, false, 95, 62, 96));

    // Extreme squeeze: URClearableEditBox collapsed to 0px width -> clicking ANYWHERE in kw opens!
    const RectI squeezedKw{1840, 50, 1910, 74}; // 70px wide
    EXPECT_TRUE(ShouldInterceptClickAnywhere(cfg, squeezedKw, RectI{1870, 52, 1870, 72}, RectI{}, RectI{}, false, false, 1855, 62, 96));

    // Wide search bar (340px >= 260px)
    const RectI wideKw{100, 50, 440, 74};
    const RectI wideCl{128, 52, 438, 72};
    const RectI wideSt{134, 54, 412, 70};
    EXPECT_TRUE(!ShouldInterceptClickAnywhere(cfg, wideKw, wideCl, wideSt, RectI{}, false, false, 220, 62, 96));
    EXPECT_TRUE(ShouldInterceptClickAnywhere(cfg, wideKw, wideCl, wideSt, RectI{}, false, false, 425, 62, 96));
    EXPECT_TRUE(!ShouldInterceptClickAnywhere(cfg, wideKw, wideCl, wideSt, RectI{}, false, false, 112, 62, 96));

    // AlwaysPopup overrides wide threshold
    Config alwaysCfg = cfg;
    alwaysCfg.alwaysPopup = true;
    EXPECT_TRUE(ShouldInterceptClickAnywhere(alwaysCfg, wideKw, wideCl, wideSt, RectI{}, false, false, 112, 62, 96));
    EXPECT_TRUE(ShouldInterceptClickAnywhere(alwaysCfg, wideKw, wideCl, wideSt, RectI{}, false, false, 220, 62, 96));

    // Disabled never intercepts
    Config offCfg = cfg;
    offCfg.enabled = false;
    EXPECT_TRUE(!ShouldInterceptClickAnywhere(offCfg, narrowKw, narrowClearable, narrowStatic, narrowClearBtn, false, false, 110, 62, 96));

    // High-DPI scaling (150% = 144 DPI): 300 physical px = 200 logical px (< 260) -> intercepts!
    const RectI hiDpiKw{100, 50, 400, 86};
    const RectI hiDpiCl{140, 54, 396, 82};
    EXPECT_TRUE(ShouldInterceptClickAnywhere(cfg, hiDpiKw, hiDpiCl, hiDpiCl, RectI{}, false, false, 200, 68, 144));
}

static void TestUnifiedFloatingBarLayout() {
    const Config cfg = DefaultConfig(); // threshold=260, popupWidth=260 @ 96 DPI
    const RectI workArea{0, 0, 1920, 1040};

    // Narrow native inline rect (80px) -> should expand!
    const RectI narrowNative{100, 120, 180, 140};
    EXPECT_TRUE(ShouldExpandInlineEdit(cfg, narrowNative, false, 96));

    // Wide native inline rect (320px) -> does NOT expand unless forced or alwaysPopup
    const RectI wideNative{100, 120, 420, 140};
    EXPECT_TRUE(!ShouldExpandInlineEdit(cfg, wideNative, false, 96));
    EXPECT_TRUE(ShouldExpandInlineEdit(cfg, wideNative, true, 96));

    // Docked far-right palette: BOTH wings (🔍▾ left + × right) + center MUST fit inside workArea!
    const RectI rightAnchor{1820, 118, 1916, 142};
    const RectI rightNative{1846, 120, 1910, 140};
    const ExpandedBarLayout layR = ComputeExpandedBarLayout(rightAnchor, rightNative, workArea, cfg, 96);
    EXPECT_EQ(layR.inlineOptsRect.Width(), cfg.popupWidthPx96);
    EXPECT_EQ(layR.inlineOptsRect.Height(), rightNative.Height());
    EXPECT_EQ(layR.centerOuterRect.left, layR.inlineOptsRect.left - kNativePopupInflatePx);
    EXPECT_EQ(layR.centerOuterRect.right, layR.inlineOptsRect.right + kNativePopupInflatePx);
    EXPECT_TRUE(layR.chromeScreenRect.right <= workArea.right - 4);
    EXPECT_TRUE(layR.chromeScreenRect.left >= workArea.left + 4);
    EXPECT_EQ(layR.historyScreenRect.right, layR.centerOuterRect.left);
    EXPECT_EQ(layR.clearScreenRect.left, layR.centerOuterRect.right);
    EXPECT_EQ(layR.leftWingScreenRect.right, layR.centerOuterRect.left);
    EXPECT_EQ(layR.rightWingScreenRect.left, layR.centerOuterRect.right);
    EXPECT_EQ(layR.leftWingScreenRect.top, layR.centerOuterRect.top);
    EXPECT_EQ(layR.leftWingScreenRect.bottom, layR.centerOuterRect.bottom);
    EXPECT_EQ(layR.rightWingScreenRect.top, layR.centerOuterRect.top);
    EXPECT_EQ(layR.rightWingScreenRect.bottom, layR.centerOuterRect.bottom);

    // Hit-testing history & clear buttons on screen
    EXPECT_EQ(static_cast<int>(HitTestChromeScreen(layR, layR.historyScreenRect.left + 5, layR.historyScreenRect.top + 5)),
              static_cast<int>(ChromeButtonId::History));
    EXPECT_EQ(static_cast<int>(HitTestChromeScreen(layR, layR.clearScreenRect.left + 5, layR.clearScreenRect.top + 5)),
              static_cast<int>(ChromeButtonId::Clear));
    EXPECT_EQ(static_cast<int>(HitTestChromeScreen(layR, layR.centerOuterRect.left + 20, layR.centerOuterRect.top + 5)),
              static_cast<int>(ChromeButtonId::None));

    // Negative/zero-width squeezed native rect (like live -36x22 @ 120 DPI!) still produces crisp full bar!
    const RectI negNative{1890, 120, 1854, 142};
    EXPECT_TRUE(ShouldExpandInlineEdit(cfg, negNative, false, 120));
    const ExpandedBarLayout layNeg = ComputeExpandedBarLayout(rightAnchor, negNative, workArea, cfg, 120);
    EXPECT_EQ(layNeg.inlineOptsRect.Width(), ScaleDpi(cfg.popupWidthPx96, 120));
    EXPECT_TRUE(layNeg.chromeScreenRect.right <= workArea.right - ScaleDpi(4, 120));
    EXPECT_TRUE(layNeg.historyScreenRect.Width() >= ScaleDpi(30, 120));
    EXPECT_TRUE(layNeg.clearScreenRect.Width() >= ScaleDpi(24, 120));

    // SnapChromeToPopupRect aligns exact pixel edges across DPIs
    for (int dpi : {96, 120, 144, 192}) {
        const RectI popup{500, 200, 840, 234};
        const ExpandedBarLayout snap = SnapChromeToPopupRect(popup, dpi);
        EXPECT_EQ(snap.chromeScreenRect.top, popup.top);
        EXPECT_EQ(snap.chromeScreenRect.bottom, popup.bottom);
        EXPECT_EQ(snap.chromeScreenRect.left, popup.left - ChromeLeftWingWidth(dpi));
        EXPECT_EQ(snap.chromeScreenRect.right, popup.right + ChromeRightWingWidth(dpi));
    }

    // History dropdown geometry, clamping, flip-above, and hit-testing
    const RectI barRc{500, 200, 860, 234};
    const HistoryDropdownLayout drop3 = ComputeHistoryDropdownLayout(barRc, workArea, 3, 96);
    EXPECT_EQ(drop3.windowRect.left, barRc.left);
    EXPECT_EQ(drop3.windowRect.right, barRc.right);
    EXPECT_EQ(drop3.windowRect.top, barRc.bottom + 2);
    EXPECT_TRUE(!drop3.flippedAbove);
    EXPECT_EQ(HitTestHistoryDropdownScreen(drop3, 600, drop3.windowRect.top + drop3.padY + 5), 0);
    EXPECT_EQ(HitTestHistoryDropdownScreen(drop3, 600, drop3.windowRect.top + drop3.padY + drop3.rowH + 5), 1);
    EXPECT_EQ(HitTestHistoryDropdownScreen(drop3, 600, drop3.windowRect.top + drop3.padY + drop3.rowH * 2 + 5), 2);
    EXPECT_EQ(HitTestHistoryDropdownScreen(drop3, 600, drop3.windowRect.top + drop3.sepY), kHistoryHitNone);
    EXPECT_EQ(HitTestHistoryDropdownScreen(drop3, 600, drop3.windowRect.top + drop3.clearRowTop + 5), kHistoryHitClear);
    EXPECT_EQ(HitTestHistoryDropdownScreen(drop3, 400, drop3.windowRect.top + 10), kHistoryHitNone);

    // Empty history shows single placeholder row (non-clickable)
    const HistoryDropdownLayout drop0 = ComputeHistoryDropdownLayout(barRc, workArea, 0, 96);
    EXPECT_EQ(drop0.windowRect.Height(), drop0.padY * 2 + drop0.rowH);
    EXPECT_EQ(HitTestHistoryDropdownScreen(drop0, 600, drop0.windowRect.top + 10), kHistoryHitNone);

    // Near bottom edge of monitor -> dropdown flips cleanly ABOVE the floating search bar!
    const RectI bottomBar{500, 990, 860, 1024};
    const HistoryDropdownLayout dropUp = ComputeHistoryDropdownLayout(bottomBar, workArea, 4, 96);
    EXPECT_TRUE(dropUp.flippedAbove);
    EXPECT_EQ(dropUp.windowRect.bottom, bottomBar.top - 2);
    EXPECT_TRUE(dropUp.windowRect.top >= workArea.top + 4);
}

int main() {
    TestClickAnywhereHitTest();
    TestUnifiedFloatingBarLayout();
    if (gFailures == 0) {
        std::printf("search_box_popup_tests: ALL PASSED\n");
        return 0;
    }
    std::fprintf(stderr, "search_box_popup_tests: %d FAILED\n", gFailures);
    return 1;
}
