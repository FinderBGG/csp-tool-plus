#include "TestAssert.h"
#include "NavigatorPreviewMath.h"
#include <cstdio>
#include <cstring>
#include <vector>

using namespace NavigatorPreviewMath;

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

static void TestRec709GrayscaleMath() {
    // Pure primaries & endpoints
    EXPECT_EQ(RgbToRec709Gray(0, 0, 0), 0);
    EXPECT_EQ(RgbToRec709Gray(255, 255, 255), 255);
    // Neutral grays stay exact!
    for (int v = 0; v <= 255; ++v) {
        EXPECT_EQ(RgbToRec709Gray(static_cast<uint8_t>(v), static_cast<uint8_t>(v), static_cast<uint8_t>(v)), v);
    }
    // Rec.709 perceptual ordering: Green > Red > Blue
    const uint8_t yR = RgbToRec709Gray(255, 0, 0);
    const uint8_t yG = RgbToRec709Gray(0, 255, 0);
    const uint8_t yB = RgbToRec709Gray(0, 0, 255);
    EXPECT_TRUE(yG > yR && yR > yB);
    EXPECT_TRUE(yR >= 52 && yR <= 56);
    EXPECT_TRUE(yG >= 180 && yG <= 185);
    EXPECT_TRUE(yB >= 17 && yB <= 21);

    // BGRA32 buffer preserves alpha channel verbatim
    uint8_t buf[8] = {
        255, 0, 0, 123,   // pure blue, alpha=123
        0, 255, 0, 200    // pure green, alpha=200
    };
    ApplyGrayscaleBgraBuffer(buf, 2, 1, 8);
    EXPECT_EQ(buf[0], yB);
    EXPECT_EQ(buf[1], yB);
    EXPECT_EQ(buf[2], yB);
    EXPECT_EQ(buf[3], 123);
    EXPECT_EQ(buf[4], yG);
    EXPECT_EQ(buf[5], yG);
    EXPECT_EQ(buf[6], yG);
    EXPECT_EQ(buf[7], 200);
}

static void TestRenderModeMutualExclusion() {
    // Default config: enabled=true, default live refresh = 15 FPS, previews OFF
    {
        const Config def = DefaultConfig();
        EXPECT_TRUE(def.enabled && !def.grayscalePreview && !def.colorProfilePreview);
        EXPECT_EQ(static_cast<int>(def.liveRefreshFps), static_cast<int>(LiveRefreshFps::Fps15));
        EXPECT_EQ(static_cast<int>(ResolveEffectiveLiveRefreshFps(def)), static_cast<int>(LiveRefreshFps::Fps15));
        Config offCfg = def;
        offCfg.enabled = false;
        EXPECT_EQ(static_cast<int>(ResolveEffectiveLiveRefreshFps(offCfg)), static_cast<int>(LiveRefreshFps::Off));
    }
    // Both OFF, main ICC OFF
    {
        auto m = ResolveRenderMode(Config{true, false, false}, false, false);
        EXPECT_TRUE(!m.runIccTransform && !m.runGrayscalePass && !m.enablePipeline);
    }
    // Grayscale ON only, nav ICC OFF
    {
        auto m = ResolveRenderMode(Config{true, true, false}, false, false);
        EXPECT_TRUE(!m.runIccTransform && m.runGrayscalePass && m.enablePipeline);
    }
    // Color Profile ON only, main ICC OFF
    {
        auto m = ResolveRenderMode(Config{true, false, true}, true, false);
        EXPECT_TRUE(m.runIccTransform && !m.runGrayscalePass && m.enablePipeline);
    }
    // Defense-in-depth: ResolveRenderMode NEVER runs ICC and Grayscale simultaneously!
    {
        auto m = ResolveRenderMode(Config{true, true, true}, true, false);
        EXPECT_TRUE(!(m.runIccTransform && m.runGrayscalePass));
        EXPECT_TRUE(m.runGrayscalePass && !m.runIccTransform && m.enablePipeline);
    }
    // Strict mutual exclusion across toolbar toggles and main-canvas View->ColorProfile->Preview sync:
    {
        Config cfg = DefaultConfig();
        PreviewSyncState st{};
        // Initial open with main ICC OFF
        EXPECT_TRUE(!ApplyMainCanvasIccSync(cfg, st, false));
        EXPECT_TRUE(!st.navIccActive && !st.mainCanvasIcc && !cfg.grayscalePreview);

        // Turn ON Grayscale -> pure grayscale
        ApplyGrayscaleToggle(cfg, st, true);
        EXPECT_TRUE(cfg.grayscalePreview && !cfg.colorProfilePreview && !st.navIccActive);
        auto mGray = ResolveRenderMode(cfg, st.navIccActive, st.mainCanvasIcc);
        EXPECT_TRUE(mGray.runGrayscalePass && !mGray.runIccTransform && mGray.enablePipeline);

        // Turn ON Color Profile -> automatically turns OFF Grayscale!
        ApplyColorProfileToggle(cfg, st, true);
        EXPECT_TRUE(!cfg.grayscalePreview && cfg.colorProfilePreview && st.navIccActive);
        auto mIcc = ResolveRenderMode(cfg, st.navIccActive, st.mainCanvasIcc);
        EXPECT_TRUE(mIcc.runIccTransform && !mIcc.runGrayscalePass && mIcc.enablePipeline);

        // Turn ON Grayscale again -> automatically turns OFF Color Profile!
        ApplyGrayscaleToggle(cfg, st, true);
        EXPECT_TRUE(cfg.grayscalePreview && !cfg.colorProfilePreview && !st.navIccActive);

        // User turns View -> Color Profile -> Preview ON while Grayscale is ON:
        // Navigator Color Profile lights ON and automatically turns OFF Grayscale!
        EXPECT_TRUE(ApplyMainCanvasIccSync(cfg, st, true));
        EXPECT_TRUE(st.navIccActive && st.mainCanvasIcc && !cfg.grayscalePreview);
        auto mSyncOn = ResolveRenderMode(cfg, st.navIccActive, st.mainCanvasIcc);
        EXPECT_TRUE(mSyncOn.runIccTransform && !mSyncOn.runGrayscalePass && mSyncOn.enablePipeline);

        // User clicks Grayscale ON while main canvas preview is STILL ON:
        // Navigator switches cleanly to pure Grayscale and turns Color Profile button OFF!
        ApplyGrayscaleToggle(cfg, st, true);
        EXPECT_TRUE(cfg.grayscalePreview && !st.navIccActive && st.mainCanvasIcc);
        auto mGrayOverride = ResolveRenderMode(cfg, st.navIccActive, st.mainCanvasIcc);
        EXPECT_TRUE(mGrayOverride.runGrayscalePass && !mGrayOverride.runIccTransform && mGrayOverride.enablePipeline);

        // Repeated SyncFromMainCanvas with unchanged main=true preserves Grayscale override!
        EXPECT_TRUE(!ApplyMainCanvasIccSync(cfg, st, true));
        EXPECT_TRUE(cfg.grayscalePreview && !st.navIccActive);

        // Clicking Grayscale OFF returns Navigator to original unproofed colors
        ApplyGrayscaleToggle(cfg, st, false);
        auto mOrig = ResolveRenderMode(cfg, st.navIccActive, st.mainCanvasIcc);
        EXPECT_TRUE(!mOrig.runIccTransform && !mOrig.runGrayscalePass && !mOrig.enablePipeline);

        // Turning View -> Color Profile -> Preview OFF then ON again re-syncs Color Profile ON!
        EXPECT_TRUE(!ApplyMainCanvasIccSync(cfg, st, false));
        EXPECT_TRUE(!st.navIccActive && !st.mainCanvasIcc);
        EXPECT_TRUE(ApplyMainCanvasIccSync(cfg, st, true));
        EXPECT_TRUE(st.navIccActive && st.mainCanvasIcc && !cfg.grayscalePreview);

        // Opening fresh canvas with View -> Color Profile -> Preview ON while Grayscale was ON clears Grayscale!
        Config cfgFresh = DefaultConfig();
        cfgFresh.grayscalePreview = true;
        PreviewSyncState stFresh{};
        EXPECT_TRUE(ApplyMainCanvasIccSync(cfgFresh, stFresh, true));
        EXPECT_TRUE(stFresh.navIccActive && stFresh.mainCanvasIcc && !cfgFresh.grayscalePreview);
    }
    // Feature master disabled -> falls back cleanly to main canvas ICC only
    {
        auto m = ResolveRenderMode(Config{false, true, true}, true, false);
        EXPECT_TRUE(!m.runIccTransform && !m.runGrayscalePass && !m.enablePipeline);
        auto m2 = ResolveRenderMode(Config{false, true, true}, false, true);
        EXPECT_TRUE(m2.runIccTransform && !m2.runGrayscalePass && m2.enablePipeline);
    }
}

static void TestVerticalToolbarLayoutAcrossDpis() {
    const int dpis[] = {96, 120, 144, 192};
    for (int dpi : dpis) {
        const int tbW = ScaleDpi(240, dpi);
        const int tbH = ScaleDpi(48, dpi);
        const ToolbarLayout lay = ComputeToolbarLayout(tbW, tbH, dpi, true, true, true);
        EXPECT_TRUE(lay.visible);
        EXPECT_EQ(lay.overlayRect.left, 0);
        EXPECT_EQ(lay.overlayRect.right, lay.reservedColWidth);
        EXPECT_EQ(lay.overlayRect.Height(), tbH);

        // Strictly vertically stacked (Grayscale top, ColorProfile bottom, zero overlap)
        EXPECT_TRUE(lay.btnGrayscale.bottom <= lay.btnColorProfile.top);
        EXPECT_EQ(lay.btnGrayscale.left, lay.btnColorProfile.left);
        EXPECT_EQ(lay.btnGrayscale.right, lay.btnColorProfile.right);
        EXPECT_TRUE(lay.btnGrayscale.Width() >= 14);
        EXPECT_TRUE(lay.btnGrayscale.Height() >= 14);
        EXPECT_TRUE(lay.btnColorProfile.Height() >= 14);

        // Native CSP rows shifted strictly right of overlayRect (zero overlap!)
        EXPECT_EQ(lay.nativeRow1.left, lay.overlayRect.right);
        EXPECT_EQ(lay.nativeRow2.left, lay.overlayRect.right);
        EXPECT_EQ(lay.nativeRow1.right, tbW);
        EXPECT_EQ(lay.nativeRow2.right, tbW);
        EXPECT_EQ(lay.nativeRow1.bottom, lay.nativeRow2.top);

        // Hit testing hits exact stacked buttons
        EXPECT_EQ(HitTestButtons(lay,
            (lay.btnGrayscale.left + lay.btnGrayscale.right) / 2,
            (lay.btnGrayscale.top + lay.btnGrayscale.bottom) / 2), ButtonId::Grayscale);
        EXPECT_EQ(HitTestButtons(lay,
            (lay.btnColorProfile.left + lay.btnColorProfile.right) / 2,
            (lay.btnColorProfile.top + lay.btnColorProfile.bottom) / 2), ButtonId::ColorProfile);
        EXPECT_EQ(HitTestButtons(lay, lay.reservedColWidth + 4, 4), ButtonId::None);
    }

    // Hidden toolbar or disabled feature hides cleanly
    EXPECT_TRUE(!ComputeToolbarLayout(240, 48, 96, false, true, true).visible);
    EXPECT_TRUE(!ComputeToolbarLayout(240, 48, 96, true, false, true).visible);
    EXPECT_TRUE(!ComputeToolbarLayout(50, 48, 96, true, true, true).visible);
    EXPECT_TRUE(!ComputeToolbarLayout(240, 10, 96, true, true, true).visible);
}

static void TestLiveRefreshFpsOptionsAndSanitize() {
    EXPECT_EQ(kLiveRefreshOptionCount, 7u);
    EXPECT_EQ(static_cast<int>(SanitizeLiveRefreshFps(0)),   static_cast<int>(LiveRefreshFps::Off));
    EXPECT_EQ(static_cast<int>(SanitizeLiveRefreshFps(15)),  static_cast<int>(LiveRefreshFps::Fps15));
    EXPECT_EQ(static_cast<int>(SanitizeLiveRefreshFps(30)),  static_cast<int>(LiveRefreshFps::Fps30));
    EXPECT_EQ(static_cast<int>(SanitizeLiveRefreshFps(60)),  static_cast<int>(LiveRefreshFps::Fps60));
    EXPECT_EQ(static_cast<int>(SanitizeLiveRefreshFps(90)),  static_cast<int>(LiveRefreshFps::Fps90));
    EXPECT_EQ(static_cast<int>(SanitizeLiveRefreshFps(120)), static_cast<int>(LiveRefreshFps::Fps120));
    EXPECT_EQ(static_cast<int>(SanitizeLiveRefreshFps(-1)),  static_cast<int>(LiveRefreshFps::Realtime));
    // Unknown values safely default to Off
    EXPECT_EQ(static_cast<int>(SanitizeLiveRefreshFps(45)),  static_cast<int>(LiveRefreshFps::Off));
    EXPECT_EQ(static_cast<int>(SanitizeLiveRefreshFps(999)), static_cast<int>(LiveRefreshFps::Off));
    EXPECT_EQ(static_cast<int>(SanitizeLiveRefreshFps(-99)), static_cast<int>(LiveRefreshFps::Off));

    // Exact microsecond intervals
    EXPECT_EQ(LiveRefreshIntervalUs(LiveRefreshFps::Off),      0);
    EXPECT_EQ(LiveRefreshIntervalUs(LiveRefreshFps::Fps15),    66667);
    EXPECT_EQ(LiveRefreshIntervalUs(LiveRefreshFps::Fps30),    33333);
    EXPECT_EQ(LiveRefreshIntervalUs(LiveRefreshFps::Fps60),    16667);
    EXPECT_EQ(LiveRefreshIntervalUs(LiveRefreshFps::Fps90),    11111);
    EXPECT_EQ(LiveRefreshIntervalUs(LiveRefreshFps::Fps120),   8333);
    EXPECT_EQ(LiveRefreshIntervalUs(LiveRefreshFps::Realtime), 0);

    // Every option has a non-empty localized menu label in both Chinese and English
    for (size_t i = 0; i < kLiveRefreshOptionCount; ++i) {
        const wchar_t* lblZh = LiveRefreshMenuLabel(kLiveRefreshOptions[i]);
        const wchar_t* lblEn = LiveRefreshMenuLabelForLang(kLiveRefreshOptions[i], true);
        EXPECT_TRUE(lblZh != nullptr && lblZh[0] != L'\0');
        EXPECT_TRUE(lblEn != nullptr && lblEn[0] != L'\0');
    }
    EXPECT_TRUE(std::wcscmp(LiveRefreshMenuLabelForLang(LiveRefreshFps::Off, true), L"Off") == 0);
    EXPECT_TRUE(std::wcscmp(LiveRefreshMenuLabelForLang(LiveRefreshFps::Realtime, true), L"Realtime") == 0);
}

static void TestLiveRefreshPacerBehavior() {
    // 1. Off mode: never flushes, never arms timer
    {
        LiveRefreshPacer p{};
        auto a = p.OnDirtyRect(LiveRefreshFps::Off, RectI{10, 20, 50, 60}, 1000000);
        EXPECT_TRUE(!a.flushNow && !a.armTimer && !p.hasPending);
    }

    // 2. Empty/inverted rects rejected cleanly
    {
        LiveRefreshPacer p{};
        auto a1 = p.OnDirtyRect(LiveRefreshFps::Realtime, RectI{50, 20, 50, 60}, 1000000);
        auto a2 = p.OnDirtyRect(LiveRefreshFps::Fps60, RectI{50, 60, 10, 20}, 1000000);
        EXPECT_TRUE(!a1.flushNow && !a1.armTimer);
        EXPECT_TRUE(!a2.flushNow && !a2.armTimer);
    }

    // 3. Realtime mode: flushes EVERY single dirty rect immediately without throttling
    {
        LiveRefreshPacer p{};
        for (int i = 0; i < 10; ++i) {
            RectI r{i * 10, i * 10, i * 10 + 20, i * 10 + 20};
            auto a = p.OnDirtyRect(LiveRefreshFps::Realtime, r, 1000000 + i * 500); // 2000Hz!
            EXPECT_TRUE(a.flushNow && !a.armTimer);
            EXPECT_EQ(a.flushRect.left, r.left);
            EXPECT_EQ(a.flushRect.right, r.right);
        }
    }

    // 4. Leading-edge flush + dirty-rect union coalescing + trailing-edge timer flush (15 FPS)
    {
        LiveRefreshPacer p{};
        // t = 0: immediate leading-edge flush
        auto a0 = p.OnDirtyRect(LiveRefreshFps::Fps15, RectI{0, 0, 20, 20}, 1000000);
        EXPECT_TRUE(a0.flushNow && !a0.armTimer);
        EXPECT_EQ(a0.flushRect.right, 20);

        // t = +10ms and +25ms: within 66.7ms interval -> coalesced union + timer armed
        auto a1 = p.OnDirtyRect(LiveRefreshFps::Fps15, RectI{10, 5, 40, 30}, 1010000);
        EXPECT_TRUE(!a1.flushNow && a1.armTimer && a1.timerDelayMs >= 56 && a1.timerDelayMs <= 57);
        auto a2 = p.OnDirtyRect(LiveRefreshFps::Fps15, RectI{30, 20, 90, 80}, 1025000);
        EXPECT_TRUE(!a2.flushNow && a2.armTimer && a2.timerDelayMs >= 41 && a2.timerDelayMs <= 42);

        // Early timer jitter at +40ms -> re-arms without premature flush
        auto tEarly = p.OnTimerTick(LiveRefreshFps::Fps15, 1040000);
        EXPECT_TRUE(!tEarly.flushNow && tEarly.armTimer && tEarly.timerDelayMs >= 26 && tEarly.timerDelayMs <= 27);

        // Trailing timer at +67ms -> flushes COMPLETE unioned rect {10, 5, 90, 80}
        auto tDone = p.OnTimerTick(LiveRefreshFps::Fps15, 1067000);
        EXPECT_TRUE(tDone.flushNow && !tDone.armTimer);
        EXPECT_EQ(tDone.flushRect.left, 10);
        EXPECT_EQ(tDone.flushRect.top, 5);
        EXPECT_EQ(tDone.flushRect.right, 90);
        EXPECT_EQ(tDone.flushRect.bottom, 80);
        EXPECT_TRUE(!p.hasPending);
    }

    // 5. Native Navigator invalidation cancels stale pending trailing rect
    {
        LiveRefreshPacer p{};
        p.OnDirtyRect(LiveRefreshFps::Fps30, RectI{0, 0, 10, 10}, 1000000);
        p.OnDirtyRect(LiveRefreshFps::Fps30, RectI{10, 10, 30, 30}, 1005000);
        EXPECT_TRUE(p.hasPending);
        p.OnNativeNavInvalidated();
        EXPECT_TRUE(!p.hasPending);
        auto t = p.OnTimerTick(LiveRefreshFps::Fps30, 1040000);
        EXPECT_TRUE(!t.flushNow && !t.armTimer);
    }

    // 6. Steady-state 500Hz pen stroke simulation for 1 second across 15/30/60/90/120 FPS
    const struct { LiveRefreshFps mode; int minFps; int maxFps; } cases[] = {
        {LiveRefreshFps::Fps15,  14, 16},
        {LiveRefreshFps::Fps30,  29, 31},
        {LiveRefreshFps::Fps60,  58, 62},
        {LiveRefreshFps::Fps90,  86, 94},
        {LiveRefreshFps::Fps120, 114, 126},
    };
    for (const auto& tc : cases) {
        LiveRefreshPacer p{};
        int flushes = 0;
        // 500 packets over 1,000,000 us (every 2000 us = 2ms)
        for (int i = 0; i < 500; ++i) {
            const int64_t tUs = 2000000LL + static_cast<int64_t>(i) * 2000LL;
            auto a = p.OnDirtyRect(tc.mode, RectI{i, 0, i + 10, 10}, tUs);
            if (a.flushNow) ++flushes;
        }
        EXPECT_TRUE(flushes >= tc.minFps && flushes <= tc.maxFps);
    }
}

int main() {
    TestRec709GrayscaleMath();
    TestRenderModeMutualExclusion();
    TestVerticalToolbarLayoutAcrossDpis();
    TestLiveRefreshFpsOptionsAndSanitize();
    TestLiveRefreshPacerBehavior();
    if (gFailures == 0) {
        std::printf("navigator_preview_tests: ALL PASSED\n");
        return 0;
    }
    std::fprintf(stderr, "navigator_preview_tests: %d FAILED\n", gFailures);
    return 1;
}
