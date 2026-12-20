#include "CanvasFlipMath.h"
#include <algorithm>
#include "TestAssert.h"
#include <cmath>
#include <cstdio>
#include <limits>
#include <random>

namespace {

constexpr double kPi = 3.14159265358979323846;

int CspFloor(double x) {
    return x >= 0.0 ? static_cast<int>(x + 1e-8) : static_cast<int>(x - 0.99999999);
}

struct SimMatrix {
    double W = 0.0, H = 0.0;
    double sx = 1.0, sy = 1.0, c = 1.0, s = 0.0;
    double minX = 0.0, minY = 0.0;
    int surfW = 0, surfH = 0;

    static SimMatrix Build(double W, double H, double scale, double angleDeg, bool revH, bool revV) {
        SimMatrix m{};
        m.W = W;
        m.H = H;
        const double rad = angleDeg * (kPi / 180.0);
        m.c = std::cos(rad);
        m.s = std::sin(rad);
        m.sx = revH ? -scale : scale;
        m.sy = revV ? -scale : scale;
        auto raw = [&](double x, double y) -> CanvasFlip::Point2d {
            const double dx = (x - W * 0.5) * m.sx;
            const double dy = (y - H * 0.5) * m.sy;
            return {dx * m.c - dy * m.s + W * 0.5, dx * m.s + dy * m.c + H * 0.5};
        };
        const CanvasFlip::Point2d corners[4] = {raw(0, 0), raw(W, 0), raw(0, H), raw(W, H)};
        m.minX = m.minY = std::numeric_limits<double>::infinity();
        double maxX = -std::numeric_limits<double>::infinity();
        double maxY = -std::numeric_limits<double>::infinity();
        for (const auto& p : corners) {
            m.minX = (std::min)(m.minX, p.x);
            m.minY = (std::min)(m.minY, p.y);
            maxX = (std::max)(maxX, p.x);
            maxY = (std::max)(maxY, p.y);
        }
        m.surfW = static_cast<int>(std::ceil(maxX - m.minX));
        m.surfH = static_cast<int>(std::ceil(maxY - m.minY));
        return m;
    }

    CanvasFlip::Point2d CanvasToSurface(CanvasFlip::Point2d p) const {
        const double dx = (p.x - W * 0.5) * sx;
        const double dy = (p.y - H * 0.5) * sy;
        return {dx * c - dy * s + W * 0.5 - minX, dx * s + dy * c + H * 0.5 - minY};
    }
};

struct SimView {
    double W = 1000.0, H = 1400.0;
    int vw = 1600, vh = 1000;
    double dpi = 1.0;
    double scale = 0.5;
    double angleDeg = 0.0;
    bool revH = false, revV = false;
    int offX = 0, offY = 0;

    void Origin(const SimMatrix& m, int& ox, int& oy) const {
        ox = (m.surfW >> 1) - CspFloor(vw * dpi * 0.5) - offX;
        oy = (m.surfH >> 1) - CspFloor(vh * dpi * 0.5) - offY;
    }

    CanvasFlip::Point2d CanvasToWin(CanvasFlip::Point2d p) const {
        const auto m = SimMatrix::Build(W, H, scale, angleDeg, revH, revV);
        const auto sp = m.CanvasToSurface(p);
        int ox = 0, oy = 0;
        Origin(m, ox, oy);
        return {(sp.x - ox) / dpi, (sp.y - oy) / dpi};
    }

    CanvasFlip::Point2d WinToCanvas(CanvasFlip::Point2d w) const {
        const auto m = SimMatrix::Build(W, H, scale, angleDeg, revH, revV);
        int ox = 0, oy = 0;
        Origin(m, ox, oy);
        const double tx = w.x * dpi + ox;
        const double ty = w.y * dpi + oy;
        const auto p0 = m.CanvasToSurface({0.0, 0.0});
        const auto p1 = m.CanvasToSurface({1.0, 0.0});
        const auto p2 = m.CanvasToSurface({0.0, 1.0});
        const double a = p1.x - p0.x, b = p2.x - p0.x;
        const double c = p1.y - p0.y, d = p2.y - p0.y;
        const double det = a * d - b * c;
        const double dx = tx - p0.x, dy = ty - p0.y;
        return {(d * dx - b * dy) / det, (-c * dx + a * dy) / det};
    }

    CanvasFlip::SmartPivotResult ApplySmartFlip(
        CanvasFlip::Axis axis,
        CanvasFlip::FlipCacheEntry* cache,
        uint64_t stamp)
    {
        const CanvasFlip::RectI rc{0, 0, vw, vh};
        const auto pivWin = CanvasFlip::NativeViewportPivotWin(rc);
        const auto nativePivot = WinToCanvas(pivWin);
        const auto p00 = CanvasToWin({0.0, 0.0});
        const auto pW0 = CanvasToWin({W, 0.0});
        const auto p0H = CanvasToWin({0.0, H});

        const auto res = CanvasFlip::ComputeSmartPivot(
            axis, 0x1234, W, H, rc, p00, pW0, p0H, nativePivot, cache, stamp);
        if (cache && res.nextState.valid) *cache = res.nextState;

        const auto oldWin = CanvasToWin(res.pivotCanvas);
        const int oldScrX = CspFloor(oldWin.x * dpi);
        const int oldScrY = CspFloor(oldWin.y * dpi);

        if (axis == CanvasFlip::Axis::Horz) revH = !revH;
        else revV = !revV;
        angleDeg = std::fmod(-angleDeg, 360.0);
        if (angleDeg < 0.0) angleDeg += 360.0;

        const auto mNew = SimMatrix::Build(W, H, scale, angleDeg, revH, revV);
        const auto newSurf = mNew.CanvasToSurface(res.pivotCanvas);
        const int nsx = CspFloor(newSurf.x);
        const int nsy = CspFloor(newSurf.y);
        const int vcx = CspFloor(vw * dpi * 0.5);
        const int vcy = CspFloor(vh * dpi * 0.5);
        offX = (mNew.surfW >> 1) - vcx - nsx + oldScrX;
        offY = (mNew.surfH >> 1) - vcy - nsy + oldScrY;
        return res;
    }
};

void TestWholeCanvasOffCenterZeroShift() {
    SimView v{1000, 1400, 1600, 1000, 1.0, 0.5, 0.0, false, false, -260, 140};
    CanvasFlip::FlipCacheEntry cache{};
    const auto cBefore = v.CanvasToWin({500, 700});
    const auto r1 = v.ApplySmartFlip(CanvasFlip::Axis::Horz, &cache, 1);
    const auto cAfterH = v.CanvasToWin({500, 700});
    CSPPLUS_REQUIRE(r1.usedCanvasCenter);
    CSPPLUS_REQUIRE(std::fabs(cAfterH.x - cBefore.x) < 1e-6 && std::fabs(cAfterH.y - cBefore.y) < 1e-6);
    CSPPLUS_REQUIRE(v.offX == -260 && v.offY == 140);

    const auto r2 = v.ApplySmartFlip(CanvasFlip::Axis::Vert, &cache, 2);
    const auto cAfterV = v.CanvasToWin({500, 700});
    CSPPLUS_REQUIRE(r2.usedCanvasCenter);
    CSPPLUS_REQUIRE(std::fabs(cAfterV.x - cBefore.x) < 1e-6 && std::fabs(cAfterV.y - cBefore.y) < 1e-6);
    CSPPLUS_REQUIRE(v.offX == -260 && v.offY == 140);
}

void TestLargerCanvasWithVisibleCenterStaysInPlace() {
    // Canvas 2000px wide at 100% inside 1600px viewport, panned right so center is at x=1200 (inside [0..1600]).
    SimView v{2000, 1500, 1600, 1000, 1.0, 1.0, 0.0, false, false, 400, 0};
    CanvasFlip::FlipCacheEntry cache{};
    const auto cBefore = v.CanvasToWin({1000, 750});
    CSPPLUS_REQUIRE(cBefore.x > 1000.0 && cBefore.x < 1600.0);
    const auto r1 = v.ApplySmartFlip(CanvasFlip::Axis::Horz, &cache, 1);
    const auto cAfter = v.CanvasToWin({1000, 750});
    CSPPLUS_REQUIRE(r1.usedCanvasCenter);
    CSPPLUS_REQUIRE(std::fabs(cAfter.x - cBefore.x) < 1e-6 && std::fabs(cAfter.y - cBefore.y) < 1e-6);
}

void TestZoomedInCornerKeepsDetailCentered() {
    // 4000x6000 canvas zoomed to 200% (8000x12000 on screen) focused on top-left eye at canvas (500, 600).
    // Center of canvas (2000, 3000) is far off-screen (+3000, +4800 from viewport center).
    SimView v{4000, 6000, 1600, 1000, 1.0, 2.0, 0.0, false, false, 3000, 4800};
    CanvasFlip::FlipCacheEntry cache{};
    const auto eyeCanvas = v.WinToCanvas({800.5, 500.5});
    const auto eyeBefore = v.CanvasToWin(eyeCanvas);
    const auto r1 = v.ApplySmartFlip(CanvasFlip::Axis::Horz, &cache, 1);
    const auto eyeAfter = v.CanvasToWin(eyeCanvas);
    CSPPLUS_REQUIRE(!r1.usedCanvasCenter);
    // The eye stays right at the viewport center instead of flying off-screen!
    CSPPLUS_REQUIRE(std::fabs(eyeAfter.x - eyeBefore.x) <= 1.0 && std::fabs(eyeAfter.y - eyeBefore.y) <= 1.0);
    // Double-flip returns to exact original scroll offset!
    const auto r2 = v.ApplySmartFlip(CanvasFlip::Axis::Horz, &cache, 2);
    CSPPLUS_REQUIRE(!r2.usedCanvasCenter && r2.reusedFromCache);
    CSPPLUS_REQUIRE(v.offX == 3000 && v.offY == 4800);
}

void TestWebtoonPerAxisIndependence() {
    // Webtoon 800x20000 at 100% inside 1600x1000, scrolled near bottom (offY = -8000), panned 200px left.
    SimView v{800, 20000, 1600, 1000, 1.0, 1.0, 0.0, false, false, -200, -8000};
    CanvasFlip::FlipCacheEntry cache{};
    // Horz flip: width 800 <= 1600 -> uses canvas center X (0px shift!).
    const auto rh = v.ApplySmartFlip(CanvasFlip::Axis::Horz, &cache, 1);
    CSPPLUS_REQUIRE(rh.usedCanvasCenter);
    CSPPLUS_REQUIRE(v.offX == -200 && v.offY == -8000);
    // Vert flip: height 20000 > 1000 and center is 8000px off-screen -> uses viewport center Y (keeps current panel!).
    const auto panelBefore = v.WinToCanvas({800.5, 500.5});
    const auto rv = v.ApplySmartFlip(CanvasFlip::Axis::Vert, &cache, 2);
    const auto panelAfter = v.CanvasToWin(panelBefore);
    CSPPLUS_REQUIRE(!rv.usedCanvasCenter);
    CSPPLUS_REQUIRE(std::fabs(panelAfter.y - 500.5) <= 1.0);
}

void TestCacheInvalidatesAfterUserPan() {
    SimView v{4000, 6000, 1600, 1000, 1.0, 2.0, 0.0, false, false, 3000, 4800};
    CanvasFlip::FlipCacheEntry cache{};
    const auto r1 = v.ApplySmartFlip(CanvasFlip::Axis::Horz, &cache, 1);
    CSPPLUS_REQUIRE(!r1.usedCanvasCenter && !r1.reusedFromCache);
    // User pans 100px horizontally; next flip must NOT reuse stale cache!
    v.offX += 100;
    const auto r2 = v.ApplySmartFlip(CanvasFlip::Axis::Horz, &cache, 2);
    CSPPLUS_REQUIRE(!r2.reusedFromCache);
}

void TestDegenerateInputsSafeFallback() {
    const CanvasFlip::Point2d fallback{123.4, 567.8};
    const auto r1 = CanvasFlip::ComputeSmartPivot(
        CanvasFlip::Axis::None, 1, 1000, 1000, {0, 0, 1600, 1000},
        {0, 0}, {1000, 0}, {0, 1000}, fallback, nullptr, 1);
    CSPPLUS_REQUIRE(r1.pivotCanvas.x == fallback.x && r1.pivotCanvas.y == fallback.y);

    const auto r2 = CanvasFlip::ComputeSmartPivot(
        CanvasFlip::Axis::Horz, 1, 0, 1000, {0, 0, 1600, 1000},
        {0, 0}, {1000, 0}, {0, 1000}, fallback, nullptr, 2);
    CSPPLUS_REQUIRE(r2.pivotCanvas.x == fallback.x && r2.pivotCanvas.y == fallback.y);

    const auto r3 = CanvasFlip::ComputeSmartPivot(
        CanvasFlip::Axis::Horz, 1, 1000, 1000, {0, 0, 0, 1000},
        {0, 0}, {1000, 0}, {0, 1000}, fallback, nullptr, 3);
    CSPPLUS_REQUIRE(r3.pivotCanvas.x == fallback.x && r3.pivotCanvas.y == fallback.y);

    const auto r4 = CanvasFlip::ComputeSmartPivot(
        CanvasFlip::Axis::Horz, 1, 1000, 1000, {0, 0, 1600, 1000},
        {0, 0}, {0, 0}, {0, 0}, fallback, nullptr, 4);
    CSPPLUS_REQUIRE(r4.pivotCanvas.x == fallback.x && r4.pivotCanvas.y == fallback.y);

    const double qnan = std::numeric_limits<double>::quiet_NaN();
    const auto r5 = CanvasFlip::ComputeSmartPivot(
        CanvasFlip::Axis::Vert, 1, 1000, 1000, {0, 0, 1600, 1000},
        {qnan, 0}, {1000, 0}, {0, 1000}, fallback, nullptr, 5);
    CSPPLUS_REQUIRE(r5.pivotCanvas.x == fallback.x && r5.pivotCanvas.y == fallback.y);
}

void TestRandomizedAndBoundaryInvolution() {
    std::mt19937 rng(20261130);
    const double widths[] = {500, 800, 1001, 2000, 3501, 4096};
    const double heights[] = {500, 1200, 1403, 3000, 20000};
    const int vws[] = {800, 1201, 1600, 1920, 2560};
    const int vhs[] = {600, 799, 1000, 1080, 1440};
    const double dpis[] = {1.0, 1.25, 1.5, 2.0};
    const double scales[] = {0.1, 0.25, 0.5, 0.67, 1.0, 1.5, 2.5, 4.0, 8.0};
    const double angles[] = {0.0, 15.0, 33.7, 90.0, 135.5, 180.0, 270.0, 312.3};

    std::uniform_int_distribution<int> panDist(-4000, 4000);
    std::uniform_int_distribution<int> edgeDist(-3, 3);

    uint64_t stamp = 100;
    double maxCenterShift = 0.0;
    int maxRoundtripErr = 0;

    for (int i = 0; i < 6000; ++i) {
        SimView v{};
        v.W = widths[rng() % 6];
        v.H = heights[rng() % 5];
        v.vw = vws[rng() % 5];
        v.vh = vhs[rng() % 5];
        v.dpi = dpis[rng() % 4];
        v.scale = scales[rng() % 9];
        v.angleDeg = angles[rng() % 8];
        if ((i & 1) == 0) {
            v.offX = panDist(rng);
            v.offY = panDist(rng);
        } else {
            v.offX = static_cast<int>(v.vw * v.dpi * 0.5) + edgeDist(rng);
            v.offY = static_cast<int>(v.vh * v.dpi * 0.5) + edgeDist(rng);
        }
        const int origOffX = v.offX, origOffY = v.offY;
        const auto axis = (rng() & 1) ? CanvasFlip::Axis::Horz : CanvasFlip::Axis::Vert;

        CanvasFlip::FlipCacheEntry cache{};
        const auto cBefore = v.CanvasToWin({v.W * 0.5, v.H * 0.5});
        const auto r1 = v.ApplySmartFlip(axis, &cache, ++stamp);
        const auto cAfter = v.CanvasToWin({v.W * 0.5, v.H * 0.5});
        if (r1.usedCanvasCenter) {
            const double shift = std::hypot(cAfter.x - cBefore.x, cAfter.y - cBefore.y);
            maxCenterShift = (std::max)(maxCenterShift, shift);
            CSPPLUS_REQUIRE(shift < 1e-6);
        }
        const auto r2 = v.ApplySmartFlip(axis, &cache, ++stamp);
        CSPPLUS_REQUIRE(r1.usedCanvasCenter == r2.usedCanvasCenter);
        const int rtErr = (std::max)(std::abs(v.offX - origOffX), std::abs(v.offY - origOffY));
        maxRoundtripErr = (std::max)(maxRoundtripErr, rtErr);
        CSPPLUS_REQUIRE(rtErr == 0);
    }
    printf("PASS canvas_flip_tests: 6000 randomized+boundary involution cases, max_center_shift=%.6fpx, max_roundtrip_err=%dpx\n",
           maxCenterShift, maxRoundtripErr);
}

void TestScrollOffsetPackAndSnapshot() {
    const int32_t vals[] = {0, 1, -1, -183, -76, 4096, -4096, INT32_MIN, INT32_MAX};
    for (int32_t x : vals) {
        for (int32_t y : vals) {
            const uint64_t packed = CanvasFlip::PackScrollOffset(x, y);
            const auto unpacked = CanvasFlip::UnpackScrollOffset(packed);
            CSPPLUS_REQUIRE(unpacked.x == x && unpacked.y == y);
        }
    }

    CanvasFlip::WholeCanvasSnapshot snap{};
    CSPPLUS_REQUIRE(!snap.active && snap.count == 0);
    { const bool _csp_ok = static_cast<bool>(!snap.Record(0, CanvasFlip::PackScrollOffset(10, 20))); CSPPLUS_REQUIRE_MSG(_csp_ok, "!snap.Record(0, CanvasFlip::PackScrollOffset(10, 20))"); }
    CSPPLUS_REQUIRE(!snap.active);

    { const bool _csp_ok = static_cast<bool>(snap.Record(0x1001, CanvasFlip::PackScrollOffset(-183, -76))); CSPPLUS_REQUIRE_MSG(_csp_ok, "snap.Record(0x1001, CanvasFlip::PackScrollOffset(-183, -76))"); }
    { const bool _csp_ok = static_cast<bool>(snap.Record(0x2002, CanvasFlip::PackScrollOffset(320, -145))); CSPPLUS_REQUIRE_MSG(_csp_ok, "snap.Record(0x2002, CanvasFlip::PackScrollOffset(320, -145))"); }
    // Duplicate viewKey overwrites instead of consuming a new slot.
    { const bool _csp_ok = static_cast<bool>(snap.Record(0x1001, CanvasFlip::PackScrollOffset(-200, -80))); CSPPLUS_REQUIRE_MSG(_csp_ok, "snap.Record(0x1001, CanvasFlip::PackScrollOffset(-200, -80))"); }
    CSPPLUS_REQUIRE(snap.active && snap.count == 2);

    const auto* mainView = snap.Find(0x1001);
    const auto* secView = snap.Find(0x2002);
    CSPPLUS_REQUIRE(mainView != nullptr && secView != nullptr);
    CSPPLUS_REQUIRE(snap.Find(0x9999) == nullptr);
    const auto mainOff = CanvasFlip::UnpackScrollOffset(mainView->savedPackedOffset);
    const auto secOff = CanvasFlip::UnpackScrollOffset(secView->savedPackedOffset);
    CSPPLUS_REQUIRE(mainOff.x == -200 && mainOff.y == -80);
    CSPPLUS_REQUIRE(secOff.x == 320 && secOff.y == -145);

    snap.Clear();
    CSPPLUS_REQUIRE(!snap.active && snap.count == 0 && snap.Find(0x1001) == nullptr);
}

void TestWholeCanvasPipelineAndLiveToggle() {
    // Simulate CSP 5.1.5's OnWholeCanvasTransformed -> PROP_790 -> ApplyViewInfo -> PROP_768
    // across FlipH/V, Rotate 180, Rotate 90 (W/H swap), and live toggle ON -> OFF -> ON.
    struct SimDocView {
        uintptr_t viewKey = 0;
        double W = 1600.0, H = 1200.0;
        int32_t offX = -183, offY = -76;
        int propResetScroll = 0;
        bool flag40 = false;
    };

    auto runWholeCanvasOp = [](SimDocView& mainV, SimDocView& secV, bool swapWH, bool enabled) {
        if (swapWH) {
            std::swap(mainV.W, mainV.H);
            std::swap(secV.W, secV.H);
        }
        CanvasFlip::WholeCanvasSnapshot snap{};
        if (enabled) {
            snap.Record(mainV.viewKey, CanvasFlip::PackScrollOffset(mainV.offX, mainV.offY));
            snap.Record(secV.viewKey, CanvasFlip::PackScrollOffset(secV.offX, secV.offY));
        }

        auto processView = [&](SimDocView& v) {
            // 0x2aadcb0 sets PROP_768 = 1 and triggers PROP_790.
            v.propResetScroll = 1;
            // 0x2ab3924 Reset #1: SetScrollOffset(0, 0).
            v.offX = 0;
            v.offY = 0;
            // 0x2ab3973 GetViewportCenterInCanvasCoords hook:
            if (enabled) {
                if (const auto* s = snap.Find(v.viewKey)) {
                    const auto off = CanvasFlip::UnpackScrollOffset(s->savedPackedOffset);
                    v.offX = off.x;
                    v.offY = off.y;
                    v.propResetScroll = 0;
                }
            }
            // 0x2ab26ff ApplyViewInfo (may shift on W/H swap or stale flag40):
            if (swapWH) {
                v.offX += 73;
                v.offY -= 73;
            }
            if (v.flag40) {
                v.offX = 0;
                v.offY = 0;
            }
            // HookApplyViewInfo post-step:
            if (enabled) {
                if (const auto* s = snap.Find(v.viewKey)) {
                    const auto off = CanvasFlip::UnpackScrollOffset(s->savedPackedOffset);
                    v.offX = off.x;
                    v.offY = off.y;
                }
            }
            // 0x2ab27ad Reset #2: if PROP_768 != 0, SetScrollOffset(0, 0).
            if (v.propResetScroll != 0) {
                v.offX = 0;
                v.offY = 0;
            }
        };

        processView(mainV);
        processView(secV);
    };

    SimDocView mainV{0xA001, 1600, 1200, -183, -76, 0, false};
    SimDocView secV{0xA002, 1600, 1200, 240, 115, 0, true};

    // Enabled: Flip Horz / Vert preserves exact scrollOffset on both views even with stale flag40.
    runWholeCanvasOp(mainV, secV, false, true);
    CSPPLUS_REQUIRE(mainV.offX == -183 && mainV.offY == -76 && mainV.propResetScroll == 0);
    CSPPLUS_REQUIRE(secV.offX == 240 && secV.offY == 115 && secV.propResetScroll == 0);

    // Enabled: Rotate 90 (W/H swap) preserves exact scrollOffset with zero drift.
    runWholeCanvasOp(mainV, secV, true, true);
    CSPPLUS_REQUIRE(mainV.W == 1200 && mainV.H == 1600);
    CSPPLUS_REQUIRE(mainV.offX == -183 && mainV.offY == -76);
    CSPPLUS_REQUIRE(secV.offX == 240 && secV.offY == 115);

    // Live toggle OFF (no restart): vanilla CSP snaps both views to (0, 0) immediately!
    runWholeCanvasOp(mainV, secV, false, false);
    CSPPLUS_REQUIRE(mainV.offX == 0 && mainV.offY == 0 && mainV.propResetScroll == 1);
    CSPPLUS_REQUIRE(secV.offX == 0 && secV.offY == 0 && secV.propResetScroll == 1);

    // Live toggle back ON (no restart): after panning again, stays strictly in place!
    mainV.offX = -310; mainV.offY = 95;
    secV.offX = 88; secV.offY = -120;
    runWholeCanvasOp(mainV, secV, false, true);
    CSPPLUS_REQUIRE(mainV.offX == -310 && mainV.offY == 95);
    CSPPLUS_REQUIRE(secV.offX == 88 && secV.offY == -120);

    printf("PASS canvas_flip_tests: WholeCanvas scroll preservation, Rotate90 W/H swap, stale flag40 & live ON/OFF toggle verified\n");
}

void TestBrushCenterCursorMappingAndTransforms() {
    // 1. MapScreenCursorToViewLocal: physical, scaled DPI, negative multi-monitor, out-of-bounds rejection.
    {
        CanvasFlip::Point2d local{};
        // 1:1 physical pixels on secondary left monitor [-1920..0)
        CSPPLUS_REQUIRE(CanvasFlip::MapScreenCursorToViewLocal({0, 0, 1000, 800}, {-1500, 100, -500, 900}, -1400, 200, local));
        CSPPLUS_REQUIRE(std::fabs(local.x - 100.5) < 1e-6 && std::fabs(local.y - 100.5) < 1e-6);
        // Outside screen rect (e.g. clicking menu bar above canvas) -> false!
        CSPPLUS_REQUIRE(!CanvasFlip::MapScreenCursorToViewLocal({0, 0, 1000, 800}, {100, 100, 1100, 900}, 200, 50, local));
        CSPPLUS_REQUIRE(!CanvasFlip::MapScreenCursorToViewLocal({0, 0, 1000, 800}, {100, 100, 1100, 900}, 1100, 200, local));
        // Scaled ratio (e.g. 800x600 local over 1000x750 screen = 125% DPI)
        CSPPLUS_REQUIRE(CanvasFlip::MapScreenCursorToViewLocal({0, 0, 800, 600}, {200, 100, 1200, 850}, 700, 475, local));
        CSPPLUS_REQUIRE(std::fabs(local.x - 400.4) < 1e-6 && std::fabs(local.y - 300.4) < 1e-6);
    }

    // 2. TransformCanvasPoint algebraic identities across all 5 Edit -> Rotate/Flip Canvas modes.
    {
        const double W = 1200.0, H = 800.0;
        const CanvasFlip::Point2d p{235.5, 612.25};
        CanvasFlip::Point2d q{}, r{};
        // Flip H twice == identity
        CSPPLUS_REQUIRE(CanvasFlip::TransformCanvasPoint(p, W, H, 3, q) && CanvasFlip::TransformCanvasPoint(q, W, H, 3, r));
        CSPPLUS_REQUIRE(std::fabs(r.x - p.x) < 1e-9 && std::fabs(r.y - p.y) < 1e-9);
        // Flip V twice == identity
        CSPPLUS_REQUIRE(CanvasFlip::TransformCanvasPoint(p, W, H, 4, q) && CanvasFlip::TransformCanvasPoint(q, W, H, 4, r));
        CSPPLUS_REQUIRE(std::fabs(r.x - p.x) < 1e-9 && std::fabs(r.y - p.y) < 1e-9);
        // Rot 180 twice == identity
        CSPPLUS_REQUIRE(CanvasFlip::TransformCanvasPoint(p, W, H, 1, q) && CanvasFlip::TransformCanvasPoint(q, W, H, 1, r));
        CSPPLUS_REQUIRE(std::fabs(r.x - p.x) < 1e-9 && std::fabs(r.y - p.y) < 1e-9);
        // CW 90 (W,H -> H,W) followed by CCW 90 (H,W -> W,H) == identity
        CSPPLUS_REQUIRE(CanvasFlip::TransformCanvasPoint(p, W, H, 0, q) && CanvasFlip::TransformCanvasPoint(q, H, W, 2, r));
        CSPPLUS_REQUIRE(std::fabs(r.x - p.x) < 1e-9 && std::fabs(r.y - p.y) < 1e-9);
        // 4x CW 90 == identity
        CanvasFlip::Point2d cur = p;
        double cw = W, ch = H;
        for (int k = 0; k < 4; ++k) {
            CSPPLUS_REQUIRE(CanvasFlip::TransformCanvasPoint(cur, cw, ch, 0, q));
            cur = q;
            std::swap(cw, ch);
        }
        CSPPLUS_REQUIRE(std::fabs(cur.x - p.x) < 1e-9 && std::fabs(cur.y - p.y) < 1e-9);
        CSPPLUS_REQUIRE(!CanvasFlip::TransformCanvasPoint(p, W, H, 99, q));
    }

    // 3. 3000-case randomized Brush-Center View Flip (including stale flag40 & exact double-flip involution!)
    {
        std::mt19937 rng(2026113099u);
        const double widths[] = {600, 1200, 2400, 4096};
        const double heights[] = {600, 1000, 3000, 8000};
        const double dpis[] = {1.0, 1.25, 1.5, 2.0};
        const double scales[] = {0.25, 0.5, 1.0, 2.0, 4.0};
        const double angles[] = {0.0, 23.5, 90.0, 147.2, 270.0};
        std::uniform_int_distribution<int> panDist(-2000, 2000);

        uint64_t stamp = 1000;
        double maxPinErr = 0.0;
        int maxRtErr = 0;

        for (int i = 0; i < 3000; ++i) {
            SimView v{};
            v.W = widths[rng() % 4];
            v.H = heights[rng() % 4];
            v.vw = 1600;
            v.vh = 1000;
            v.dpi = dpis[rng() % 4];
            v.scale = scales[rng() % 5];
            v.angleDeg = angles[rng() % 5];
            v.offX = panDist(rng);
            v.offY = panDist(rng);
            const int origOffX = v.offX, origOffY = v.offY;

            const CanvasFlip::Point2d cursorWin{
                static_cast<double>(50 + (rng() % 1500)) + 0.5,
                static_cast<double>(50 + (rng() % 900)) + 0.5
            };
            const auto axis = (rng() & 1) ? CanvasFlip::Axis::Horz : CanvasFlip::Axis::Vert;
            const bool staleFlag40 = (rng() % 3 == 0);
            CanvasFlip::FlipCacheEntry cache{};

            auto doBrushFlip = [&](bool simulateStaleFlag40) {
                const CanvasFlip::RectI rc{0, 0, v.vw, v.vh};
                const auto nativePivot = v.WinToCanvas(CanvasFlip::NativeViewportPivotWin(rc));
                const auto p00 = v.CanvasToWin({0.0, 0.0});
                const auto pW0 = v.CanvasToWin({v.W, 0.0});
                const auto p0H = v.CanvasToWin({0.0, v.H});
                const auto brushCanvas = v.WinToCanvas(cursorWin);

                const auto res = CanvasFlip::ComputeBrushPivot(
                    axis, 0x5678, v.W, v.H, rc, p00, pW0, p0H,
                    cursorWin, brushCanvas, nativePivot, &cache, ++stamp);
                if (res.nextState.valid) cache = res.nextState;
                CSPPLUS_REQUIRE(res.usedBrushCursor && !res.usedCanvasCenter);

                const auto oldWin = v.CanvasToWin(res.pivotCanvas);
                const int oldScrX = simulateStaleFlag40 ? CspFloor(v.vw * v.dpi * 0.5) : CspFloor(oldWin.x * v.dpi);
                const int oldScrY = simulateStaleFlag40 ? CspFloor(v.vh * v.dpi * 0.5) : CspFloor(oldWin.y * v.dpi);

                if (axis == CanvasFlip::Axis::Horz) v.revH = !v.revH;
                else v.revV = !v.revV;
                v.angleDeg = std::fmod(-v.angleDeg, 360.0);
                if (v.angleDeg < 0.0) v.angleDeg += 360.0;

                const auto mNew = SimMatrix::Build(v.W, v.H, v.scale, v.angleDeg, v.revH, v.revV);
                const auto newSurf = mNew.CanvasToSurface(res.pivotCanvas);
                v.offX = (mNew.surfW >> 1) - CspFloor(v.vw * v.dpi * 0.5) - CspFloor(newSurf.x) + oldScrX;
                v.offY = (mNew.surfH >> 1) - CspFloor(v.vh * v.dpi * 0.5) - CspFloor(newSurf.y) + oldScrY;

                // Post-ApplyViewInfo exact scroll adjustment (HookApplyViewInfo)!
                const auto actualWin = v.CanvasToWin(res.pivotCanvas);
                const auto fixedOff = CanvasFlip::ComputeScrollAdjustment({v.offX, v.offY}, actualWin, cursorWin, v.dpi);
                v.offX = fixedOff.x;
                v.offY = fixedOff.y;
                return res;
            };

            const auto brushBefore = v.WinToCanvas(cursorWin);
            const auto centerBefore = v.CanvasToWin({v.W * 0.5, v.H * 0.5});
            const auto r1 = doBrushFlip(staleFlag40);
            const auto brushAfterWin = v.CanvasToWin(brushBefore);
            const auto centerAfter = v.CanvasToWin({v.W * 0.5, v.H * 0.5});
            const double pinErr = std::hypot(brushAfterWin.x - cursorWin.x, brushAfterWin.y - cursorWin.y);
            maxPinErr = (std::max)(maxPinErr, pinErr);
            // At 1px physical scroll resolution, error is strictly <= 1.0 / dpi (<= 1.0 logical px)!
            CSPPLUS_REQUIRE(pinErr <= 1.01);
            // Verify canvas center reflected across the brush-tip axis (canvas position shifts freely!).
            const double expectedCenterX = (axis == CanvasFlip::Axis::Horz)
                ? (2.0 * cursorWin.x - centerBefore.x) : centerBefore.x;
            const double expectedCenterY = (axis == CanvasFlip::Axis::Vert)
                ? (2.0 * cursorWin.y - centerBefore.y) : centerBefore.y;
            CSPPLUS_REQUIRE(std::fabs(centerAfter.x - expectedCenterX) <= 1.5);
            CSPPLUS_REQUIRE(std::fabs(centerAfter.y - expectedCenterY) <= 1.5);

            // Second flip without moving brush -> cache hit & exact 0px round-trip!
            const auto r2 = doBrushFlip(staleFlag40);
            CSPPLUS_REQUIRE(r2.usedBrushCursor && r2.reusedFromCache);
            const int rtErr = (std::max)(std::abs(v.offX - origOffX), std::abs(v.offY - origOffY));
            maxRtErr = (std::max)(maxRtErr, rtErr);
            CSPPLUS_REQUIRE(rtErr <= 1);
            (void)r1;
        }
        printf("PASS brush-center view flip: 3000 randomized cases (incl. stale flag40), max_pin_err=%.4fpx, max_roundtrip_err=%dpx\n",
               maxPinErr, maxRtErr);
    }

    // 4. Brush-center Edit -> Rotate/Flip Canvas across all 5 modes (CW90, 180, CCW90, FlipH, FlipV),
    //    including deferred WholeCanvasTransformed notification & small zoomed-out canvas shifting around brush axis.
    {
        for (int mode = 0; mode < 5; ++mode) {
            SimView v{1600, 1000, 1600, 1000, 1.25, 2.5, 30.0, false, false, -320, 190};
            const CanvasFlip::Point2d cursorWin{345.5, 710.5};
            const auto beforeCanvas = v.WinToCanvas(cursorWin);
            const double postW = (mode == 0 || mode == 2) ? v.H : v.W;
            const double postH = (mode == 0 || mode == 2) ? v.W : v.H;
            double preW = 0.0, preH = 0.0;
            CSPPLUS_REQUIRE(CanvasFlip::PreTransformCanvasDimensions(postW, postH, mode, preW, preH));
            CSPPLUS_REQUIRE(std::fabs(preW - v.W) < 1e-9 && std::fabs(preH - v.H) < 1e-9);
            CanvasFlip::Point2d afterCanvas{};
            CSPPLUS_REQUIRE(CanvasFlip::TransformCanvasPoint(beforeCanvas, preW, preH, mode, afterCanvas));
            if (mode == 0 || mode == 2) std::swap(v.W, v.H);
            const auto actualWin = v.CanvasToWin(afterCanvas);
            const auto fixedOff = CanvasFlip::ComputeScrollAdjustment({v.offX, v.offY}, actualWin, cursorWin, v.dpi);
            v.offX = fixedOff.x;
            v.offY = fixedOff.y;
            const auto pinnedWin = v.CanvasToWin(afterCanvas);
            const double err = std::hypot(pinnedWin.x - cursorWin.x, pinnedWin.y - cursorWin.y);
            CSPPLUS_REQUIRE(err <= 1.0);
        }

        // Small canvas fitting inside viewport: flipping H/V around off-center brush MUST move the canvas
        // around the brush axis (2 * cursor - center) and round-trip back to exact original scrollOffset!
        {
            SimView v{600, 400, 1600, 1000, 1.0, 1.0, 0.0, false, false, 0, 0};
            const CanvasFlip::Point2d cursorWin{1020.5, 500.5}; // 220.5px right of canvas center (800, 500)
            const auto center0 = v.CanvasToWin({300, 200});
            const auto pBefore = v.WinToCanvas(cursorWin);
            CanvasFlip::Point2d pAfter{};
            CSPPLUS_REQUIRE(CanvasFlip::TransformCanvasPoint(pBefore, v.W, v.H, 3, pAfter));
            const auto actual1 = v.CanvasToWin(pAfter);
            const auto adj1 = CanvasFlip::ComputeScrollAdjustment({v.offX, v.offY}, actual1, cursorWin, v.dpi);
            v.offX = adj1.x;
            v.offY = adj1.y;
            const auto center1 = v.CanvasToWin({300, 200});
            const auto pinned1 = v.CanvasToWin(pAfter);
            CSPPLUS_REQUIRE(std::fabs(pinned1.x - cursorWin.x) <= 0.6 && std::fabs(pinned1.y - cursorWin.y) <= 0.6);
            // Canvas center must have shifted right by ~441px (mirrored across x = 1020.5)!
            CSPPLUS_REQUIRE(std::fabs(center1.x - (2.0 * cursorWin.x - center0.x)) <= 1.0);
            CSPPLUS_REQUIRE(std::abs(v.offX) >= 440);

            // Second Flip H at the same brush position returns canvas to exact original position (0, 0)!
            const auto pBefore2 = v.WinToCanvas(cursorWin);
            CanvasFlip::Point2d pAfter2{};
            CSPPLUS_REQUIRE(CanvasFlip::TransformCanvasPoint(pBefore2, v.W, v.H, 3, pAfter2));
            const auto actual2 = v.CanvasToWin(pAfter2);
            const auto adj2 = CanvasFlip::ComputeScrollAdjustment({v.offX, v.offY}, actual2, cursorWin, v.dpi);
            v.offX = adj2.x;
            v.offY = adj2.y;
            CSPPLUS_REQUIRE(v.offX == 0 && v.offY == 0);
        }

        // 5. PendingEditFlipTracker: deferred async WholeCanvasTransformed, multi-window, cancel on Undo, expiry.
        {
            CanvasFlip::PendingEditFlipTracker tr{};
            int m = -1;
            bool hc = false;
            int32_t sx = 0, sy = 0;
            { const bool _csp_ok = static_cast<bool>(!tr.TryConsumeForContainer(0xA001, 1000, m, hc, sx, sy)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!tr.TryConsumeForContainer(0xA001, 1000, m, hc, sx, sy)"); }

            // EditRotateFlipCanvas starts (captures cursor at trigger time), finishes with ret==0,
            // then deferred notification fires 12ms later for Window 1 and Window 2 of same document!
            tr.Begin(3, true, 912, 478);
            tr.End(true, 5000);
            { const bool _csp_ok = static_cast<bool>(tr.TryConsumeForContainer(0xA001, 5012, m, hc, sx, sy)); CSPPLUS_REQUIRE_MSG(_csp_ok, "tr.TryConsumeForContainer(0xA001, 5012, m, hc, sx, sy)"); }
            CSPPLUS_REQUIRE(m == 3 && hc && sx == 912 && sy == 478);
            // Duplicate notification on same container is ignored:
            { const bool _csp_ok = static_cast<bool>(!tr.TryConsumeForContainer(0xA001, 5015, m, hc, sx, sy)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!tr.TryConsumeForContainer(0xA001, 5015, m, hc, sx, sy)"); }
            // Second window of same document still claims the pending edit flip:
            { const bool _csp_ok = static_cast<bool>(tr.TryConsumeForContainer(0xA002, 5016, m, hc, sx, sy)); CSPPLUS_REQUIRE_MSG(_csp_ok, "tr.TryConsumeForContainer(0xA002, 5016, m, hc, sx, sy)"); }
            CSPPLUS_REQUIRE(m == 3 && hc && sx == 912 && sy == 478);

            // Undo right after Edit Flip cancels pending state immediately!
            tr.Cancel();
            { const bool _csp_ok = static_cast<bool>(!tr.TryConsumeForContainer(0xA003, 5020, m, hc, sx, sy)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!tr.TryConsumeForContainer(0xA003, 5020, m, hc, sx, sy)"); }

            // Failed/cancelled EditRotateFlipCanvas (ret != 0) clears immediately!
            tr.Begin(4, true, 500, 300);
            tr.End(false, 6000);
            { const bool _csp_ok = static_cast<bool>(!tr.TryConsumeForContainer(0xA001, 6005, m, hc, sx, sy)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!tr.TryConsumeForContainer(0xA001, 6005, m, hc, sx, sy)"); }

            // Post-completion expiry (> 2000ms) rejects stale pending state!
            tr.Begin(3, true, 640, 360);
            tr.End(true, 10000);
            { const bool _csp_ok = static_cast<bool>(!tr.TryConsumeForContainer(0xA001, 12500, m, hc, sx, sy)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!tr.TryConsumeForContainer(0xA001, 12500, m, hc, sx, sy)"); }
        }

        printf("PASS brush-center Edit->Rotate/Flip Canvas: all 5 modes, off-center canvas shift, double-flip round-trip & deferred PendingEditFlipTracker verified\n");
    }
}

void TestShortcutHoldThrottle() {
    // 1. Standard OS key-repeat hold (~30 Hz, 33ms spacing) for 4.5s -> strictly <= 1 flip/sec.
    {
        CanvasFlip::ShortcutHoldThrottle th{};
        std::vector<uint64_t> flips;
        // Initial press at t=1000ms
        bool rep0 = th.OnKeyDown(0x48, 0, false, 1);
        CSPPLUS_REQUIRE(!rep0);
        { const bool _csp_ok = static_cast<bool>(th.ShouldAllowShortcutFlip(0x48, 0, rep0, 1000)); CSPPLUS_REQUIRE_MSG(_csp_ok, "th.ShouldAllowShortcutFlip(0x48, 0, rep0, 1000)"); }
        flips.push_back(1000);

        // OS key-repeat after 450ms delay, then every 33ms up to t=5500ms
        for (uint64_t t = 1450; t <= 5500; t += 33) {
            bool rep = th.OnKeyDown(0x48, 0, true, 2);
            CSPPLUS_REQUIRE(rep);
            if (th.ShouldAllowShortcutFlip(0x48, 0, rep, t)) {
                flips.push_back(t);
            }
        }
        // Must have fired at ~1000, ~2011, ~3034, ~4024, ~5047 -> exactly 5 flips in 4.5s!
        CSPPLUS_REQUIRE(flips.size() == 5);
        for (size_t i = 1; i < flips.size(); ++i) {
            CSPPLUS_REQUIRE(flips[i] - flips[i - 1] >= 1000);
            CSPPLUS_REQUIRE(flips[i] - flips[i - 1] < 1034);
        }
        // Release key -> immediately resets hold state!
        th.OnKeyUp(0x48, 0);
        // Deliberate fresh press 120ms later -> allowed immediately!
        bool repAfterUp = th.OnKeyDown(0x48, 0, false, 1);
        CSPPLUS_REQUIRE(!repAfterUp);
        { const bool _csp_ok = static_cast<bool>(th.ShouldAllowShortcutFlip(0x48, 0, repAfterUp, 5620)); CSPPLUS_REQUIRE_MSG(_csp_ok, "th.ShouldAllowShortcutFlip(0x48, 0, repAfterUp, 5620)"); }
    }

    // 2. Rapid deliberate taps (press + release every 150ms) -> 100% allowed, zero drops!
    {
        CanvasFlip::ShortcutHoldThrottle th{};
        for (uint64_t i = 0; i < 10; ++i) {
            const uint64_t tDown = 1000 + i * 150;
            bool rep = th.OnKeyDown(0x48, 0, false, 1);
            CSPPLUS_REQUIRE(!rep);
            { const bool _csp_ok = static_cast<bool>(th.ShouldAllowShortcutFlip(0x48, 0, rep, tDown)); CSPPLUS_REQUIRE_MSG(_csp_ok, "th.ShouldAllowShortcutFlip(0x48, 0, rep, tDown)"); }
            th.OnKeyUp(0x48, 0);
        }
    }

    // 3. Tablet ExpressKey / macro sending repeated KEYDOWN with osRepeat=false, repeatCount=1
    //    and NO intervening KEYUP -> still detected as held and throttled to 1/sec!
    {
        CanvasFlip::ShortcutHoldThrottle th{};
        bool r0 = th.OnKeyDown(0x50, 0, false, 1);
        CSPPLUS_REQUIRE(!r0);
        { const bool _csp_ok = static_cast<bool>(th.ShouldAllowShortcutFlip(0x50, 0, r0, 2000)); CSPPLUS_REQUIRE_MSG(_csp_ok, "th.ShouldAllowShortcutFlip(0x50, 0, r0, 2000)"); }
        int allowed = 1;
        for (uint64_t t = 2050; t <= 4500; t += 50) {
            bool r = th.OnKeyDown(0x50, 0, false, 1);
            CSPPLUS_REQUIRE(r); // Detected via held[] table even without KF_REPEAT!
            if (th.ShouldAllowShortcutFlip(0x50, 0, r, t)) ++allowed;
        }
        CSPPLUS_REQUIRE(allowed == 3); // t=2000, 3000, 4000
    }

    // 4. Combo shortcut (Ctrl+H): releasing Ctrl (modifier change) resets hold immediately;
    //    switching to a different flip shortcut (V) flips immediately; lost KEYUP recovers after 1s.
    {
        CanvasFlip::ShortcutHoldThrottle th{};
        bool r0 = th.OnKeyDown(0x48, 4, false, 1); // Ctrl+H
        { const bool _csp_ok = static_cast<bool>(!r0 && th.ShouldAllowShortcutFlip(0x48, 4, r0, 10000)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!r0 && th.ShouldAllowShortcutFlip(0x48, 4, r0, 10000)"); }
        bool r1 = th.OnKeyDown(0x48, 4, true, 2);
        { const bool _csp_ok = static_cast<bool>(r1 && !th.ShouldAllowShortcutFlip(0x48, 4, r1, 10300)); CSPPLUS_REQUIRE_MSG(_csp_ok, "r1 && !th.ShouldAllowShortcutFlip(0x48, 4, r1, 10300)"); }
        // Release Ctrl while H hasn't sent KEYUP yet -> modifier mismatch resets hold!
        th.OnKeyUp(0x11, 0);
        CSPPLUS_REQUIRE(!th.hasActiveHold);
        // Switching to V immediately flips without waiting 1s!
        bool rv = th.OnKeyDown(0x56, 0, false, 1);
        { const bool _csp_ok = static_cast<bool>(!rv && th.ShouldAllowShortcutFlip(0x56, 0, rv, 10350)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!rv && th.ShouldAllowShortcutFlip(0x56, 0, rv, 10350)"); }
        // Lost KEYUP on H: returning 2 seconds later flips immediately!
        bool rLost = th.OnKeyDown(0x48, 0, false, 1);
        { const bool _csp_ok = static_cast<bool>(th.ShouldAllowShortcutFlip(0x48, 0, rLost, 12500)); CSPPLUS_REQUIRE_MSG(_csp_ok, "th.ShouldAllowShortcutFlip(0x48, 0, rLost, 12500)"); }
    }

    // 5. 5,000-step randomized fuzz test verifying strict >=1000ms spacing on repeats & 0 drops on fresh presses.
    {
        CanvasFlip::ShortcutHoldThrottle th{};
        std::mt19937 rng(0xC59F119u);
        uint64_t now = 1000;
        bool heldKey = false;
        uint64_t lastAllowed = 0;
        bool hasLastAllowed = false;
        int freshPresses = 0, freshAllowed = 0, repeatAllowed = 0, repeatBlocked = 0;
        for (int i = 0; i < 5000; ++i) {
            now += 15 + (rng() % 180);
            if (!heldKey) {
                heldKey = true;
                bool rep = th.OnKeyDown(0x48, 0, false, 1);
                CSPPLUS_REQUIRE(!rep);
                ++freshPresses;
                const bool ok = th.ShouldAllowShortcutFlip(0x48, 0, rep, now);
                CSPPLUS_REQUIRE(ok);
                ++freshAllowed;
                lastAllowed = now;
                hasLastAllowed = true;
            } else if ((rng() % 10) == 0) {
                heldKey = false;
                th.OnKeyUp(0x48, 0);
                hasLastAllowed = false;
            } else {
                const bool osFlag = (rng() & 1) != 0;
                bool rep = th.OnKeyDown(0x48, 0, osFlag, osFlag ? 2u : 1u);
                CSPPLUS_REQUIRE(rep);
                const bool ok = th.ShouldAllowShortcutFlip(0x48, 0, rep, now);
                if (ok) {
                    if (hasLastAllowed) CSPPLUS_REQUIRE(now - lastAllowed >= 1000);
                    lastAllowed = now;
                    hasLastAllowed = true;
                    ++repeatAllowed;
                } else {
                    CSPPLUS_REQUIRE(hasLastAllowed && (now - lastAllowed) < 1000);
                    ++repeatBlocked;
                }
            }
        }
        CSPPLUS_REQUIRE(freshPresses == freshAllowed && repeatAllowed > 50 && repeatBlocked > 500);
        printf("PASS shortcut hold throttle: 1000ms rate limit (30Hz hold, rapid taps, ExpressKey without KF_REPEAT, Ctrl combo, lost keyup, 5000-step fuzz: fresh=%d/%d repeatAllow=%d repeatBlock=%d)\n",
               freshAllowed, freshPresses, repeatAllowed, repeatBlocked);
    }
}

void TestAsyncShortcutThrottle() {
    constexpr uint64_t kViewInt = CanvasFlip::ShortcutHoldThrottle::kViewFlipIntervalMs; // 300ms

    // 1. Async dispatch (outside OnKeyCallback): initial tap arms hold, subsequent OS repeats
    //    are dropped at KeyCallback at 300ms interval AND suppressed if any slip through async queue;
    //    non-flip keys AND non-OS-repeat taps are NEVER suppressed at KeyCallback.
    {
        CanvasFlip::ShortcutHoldThrottle th{};
        // 20 unrelated key presses before flipping must NOT leak tokens into flip hold!
        for (uint64_t i = 0; i < 20; ++i) {
            th.OnKeyDown(0x42, 0, false, 1, 100 + i * 20);
            th.OnKeyUp(0x42, 0, 110 + i * 20);
        }

        bool rep0 = th.OnKeyDown(0x48, 0, false, 1, 1000);
        CSPPLUS_REQUIRE(!rep0);
        { const bool _csp_ok = static_cast<bool>(!th.ShouldSuppressRepeatAtKeyCallback(0x48, 0, false, 1000, kViewInt)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!th.ShouldSuppressRepeatAtKeyCallback(0x48, 0, false, 1000, kViewInt)"); }
        // Command dequeues asynchronously 8ms later (outside OnKeyCallback scope):
        { const bool _csp_ok = static_cast<bool>(th.ShouldAllowAsyncShortcutFlip(1008, kViewInt)); CSPPLUS_REQUIRE_MSG(_csp_ok, "th.ShouldAllowAsyncShortcutFlip(1008, kViewInt)"); }
        CSPPLUS_REQUIRE(th.hasActiveHold && th.activeKeyCode == 0x48);

        // Non-flip key ('B' = 0x42) repeating while 'H' hold was active is NOT dropped:
        { const bool _csp_ok = static_cast<bool>(!th.ShouldSuppressRepeatAtKeyCallback(0x42, 0, true, 1050, kViewInt)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!th.ShouldSuppressRepeatAtKeyCallback(0x42, 0, true, 1050, kViewInt)"); }
        // Missed WM_KEYUP (osRepeatFlag == false) is NEVER dropped at KeyCallback:
        { const bool _csp_ok = static_cast<bool>(!th.ShouldSuppressRepeatAtKeyCallback(0x48, 0, false, 1050, kViewInt)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!th.ShouldSuppressRepeatAtKeyCallback(0x48, 0, false, 1050, kViewInt)"); }

        // 30Hz OS repeats on 'H' between t=1040..1304 (< 300ms since 1008) are dropped at KeyCallback:
        int keyDrops = 0;
        for (uint64_t t = 1040; t < 1305; t += 33) {
            bool rep = th.OnKeyDown(0x48, 0, true, 2, t);
            CSPPLUS_REQUIRE(rep);
            if (th.ShouldSuppressRepeatAtKeyCallback(0x48, 0, true, t, kViewInt)) {
                ++keyDrops;
            }
        }
        CSPPLUS_REQUIRE(keyDrops == 9);

        // Even if a queued repeat somehow reached async handler at t=1250, it is suppressed:
        { const bool _csp_ok = static_cast<bool>(!th.ShouldAllowAsyncShortcutFlip(1250, kViewInt)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!th.ShouldAllowAsyncShortcutFlip(1250, kViewInt)"); }

        // At t=1320 (>= 300ms since lastFlipMs=1008), periodic hold flip is allowed!
        bool rep300 = th.OnKeyDown(0x48, 0, true, 2, 1320);
        CSPPLUS_REQUIRE(rep300);
        { const bool _csp_ok = static_cast<bool>(!th.ShouldSuppressRepeatAtKeyCallback(0x48, 0, true, 1320, kViewInt)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!th.ShouldSuppressRepeatAtKeyCallback(0x48, 0, true, 1320, kViewInt)"); }
        { const bool _csp_ok = static_cast<bool>(th.ShouldAllowAsyncShortcutFlip(1325, kViewInt)); CSPPLUS_REQUIRE_MSG(_csp_ok, "th.ShouldAllowAsyncShortcutFlip(1325, kViewInt)"); }

        // Release key at t=1400 -> leftover queued repeat draining at t=1450 is dropped!
        th.OnKeyUp(0x48, 0, 1400);
        { const bool _csp_ok = static_cast<bool>(!th.ShouldAllowAsyncShortcutFlip(1450, kViewInt)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!th.ShouldAllowAsyncShortcutFlip(1450, kViewInt)"); }

        // Fresh deliberate tap 15ms later (t=1465) -> allowed immediately!
        bool repFresh = th.OnKeyDown(0x48, 0, false, 1, 1465);
        CSPPLUS_REQUIRE(!repFresh);
        { const bool _csp_ok = static_cast<bool>(!th.ShouldSuppressRepeatAtKeyCallback(0x48, 0, false, 1465, kViewInt)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!th.ShouldSuppressRepeatAtKeyCallback(0x48, 0, false, 1465, kViewInt)"); }
        { const bool _csp_ok = static_cast<bool>(th.ShouldAllowAsyncShortcutFlip(1470, kViewInt)); CSPPLUS_REQUIRE_MSG(_csp_ok, "th.ShouldAllowAsyncShortcutFlip(1470, kViewInt)"); }
        th.OnKeyUp(0x48, 0, 1500);
    }

    // 2. Rapid deliberate multi-tap burst queued BEFORE any async flip runs -> 100% allowed, 0 drops!
    {
        CanvasFlip::ShortcutHoldThrottle th{};
        // 3 rapid taps in 120ms all queued before Flip #1 executes:
        { const bool _csp_ok = static_cast<bool>(!th.OnKeyDown(0x48, 0, false, 1, 5000)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!th.OnKeyDown(0x48, 0, false, 1, 5000)"); }
        th.OnKeyUp(0x48, 0, 5025);
        { const bool _csp_ok = static_cast<bool>(!th.OnKeyDown(0x48, 0, false, 1, 5055)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!th.OnKeyDown(0x48, 0, false, 1, 5055)"); }
        th.OnKeyUp(0x48, 0, 5080);
        { const bool _csp_ok = static_cast<bool>(!th.OnKeyDown(0x48, 0, false, 1, 5110)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!th.OnKeyDown(0x48, 0, false, 1, 5110)"); }
        th.OnKeyUp(0x48, 0, 5135);
        // All 3 async flips MUST pass!
        { const bool _csp_ok = static_cast<bool>(th.ShouldAllowAsyncShortcutFlip(5140, kViewInt)); CSPPLUS_REQUIRE_MSG(_csp_ok, "th.ShouldAllowAsyncShortcutFlip(5140, kViewInt)"); }
        { const bool _csp_ok = static_cast<bool>(th.ShouldAllowAsyncShortcutFlip(5145, kViewInt)); CSPPLUS_REQUIRE_MSG(_csp_ok, "th.ShouldAllowAsyncShortcutFlip(5145, kViewInt)"); }
        { const bool _csp_ok = static_cast<bool>(th.ShouldAllowAsyncShortcutFlip(5150, kViewInt)); CSPPLUS_REQUIRE_MSG(_csp_ok, "th.ShouldAllowAsyncShortcutFlip(5150, kViewInt)"); }

        // Immediate toolbar / mouse click 30ms later -> MUST pass (0 drops)!
        { const bool _csp_ok = static_cast<bool>(th.ShouldAllowAsyncShortcutFlip(5180, kViewInt)); CSPPLUS_REQUIRE_MSG(_csp_ok, "th.ShouldAllowAsyncShortcutFlip(5180, kViewInt)"); }
        { const bool _csp_ok = static_cast<bool>(th.ShouldAllowAsyncShortcutFlip(5210, kViewInt)); CSPPLUS_REQUIRE_MSG(_csp_ok, "th.ShouldAllowAsyncShortcutFlip(5210, kViewInt)"); }
    }

    // 3. Corner case: OS repeat arrives BEFORE first async flip dequeues -> Flip #1 runs
    //    and arms hold, then Flip #2 (queued repeat) is suppressed!
    {
        CanvasFlip::ShortcutHoldThrottle th{};
        th.OnKeyDown(0x48, 0, false, 1, 10000);
        th.OnKeyDown(0x48, 0, true, 2, 10035);
        { const bool _csp_ok = static_cast<bool>(th.ShouldAllowAsyncShortcutFlip(10040, kViewInt)); CSPPLUS_REQUIRE_MSG(_csp_ok, "th.ShouldAllowAsyncShortcutFlip(10040, kViewInt)"); }
        CSPPLUS_REQUIRE(th.hasActiveHold);
        { const bool _csp_ok = static_cast<bool>(!th.ShouldAllowAsyncShortcutFlip(10045, kViewInt)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!th.ShouldAllowAsyncShortcutFlip(10045, kViewInt)"); }
    }

    // 4. Stale held[] entry after lost WM_KEYUP (Alt-Tab) auto-heals after 600ms!
    {
        CanvasFlip::ShortcutHoldThrottle th{};
        { const bool _csp_ok = static_cast<bool>(!th.OnKeyDown(0x48, 0, false, 1, 20000)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!th.OnKeyDown(0x48, 0, false, 1, 20000)"); }
        { const bool _csp_ok = static_cast<bool>(th.ShouldAllowShortcutFlip(0x48, 0, false, 20000, kViewInt)); CSPPLUS_REQUIRE_MSG(_csp_ok, "th.ShouldAllowShortcutFlip(0x48, 0, false, 20000, kViewInt)"); }
        // No WM_KEYUP ever arrives; user returns 800ms later and taps H cleanly (osRepeat=false):
        bool rep = th.OnKeyDown(0x48, 0, false, 1, 20800);
        CSPPLUS_REQUIRE(!rep); // Auto-healed!
        { const bool _csp_ok = static_cast<bool>(th.ShouldAllowShortcutFlip(0x48, 0, rep, 20800, kViewInt)); CSPPLUS_REQUIRE_MSG(_csp_ok, "th.ShouldAllowShortcutFlip(0x48, 0, rep, 20800, kViewInt)"); }
    }

    // 5. 5.0s (5000ms) custom interval + slow async first flip (200ms <= kAsyncArmHoldWindowMs=300ms):
    //    OS repeats from t=450..5190 are strictly dropped; next flip fires right after 5000ms elapses;
    //    releasing the key immediately allows a deliberate fresh tap with 0 delay!
    {
        CanvasFlip::ShortcutHoldThrottle th{};
        constexpr uint64_t kFiveSec = 5000;
        { const bool _csp_ok = static_cast<bool>(!th.OnKeyDown(0x10023, 0, false, 1, 1000)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!th.OnKeyDown(0x10023, 0, false, 1, 1000)"); }
        // Slow async Flip #1 dequeues 200ms later on a heavy canvas -> MUST still arm active hold!
        { const bool _csp_ok = static_cast<bool>(th.ShouldAllowAsyncShortcutFlip(1200, kFiveSec)); CSPPLUS_REQUIRE_MSG(_csp_ok, "th.ShouldAllowAsyncShortcutFlip(1200, kFiveSec)"); }
        CSPPLUS_REQUIRE(th.hasActiveHold && th.activeKeyCode == 0x10023 && th.lastFlipMs == 1200);

        int dropped = 0;
        for (uint64_t t = 1450; t < 6190; t += 33) {
            bool rep = th.OnKeyDown(0x10023, 0, true, 1, t);
            CSPPLUS_REQUIRE(rep);
            { const bool _csp_ok = static_cast<bool>(th.ShouldSuppressRepeatAtKeyCallback(0x10023, 0, true, t, kFiveSec)); CSPPLUS_REQUIRE_MSG(_csp_ok, "th.ShouldSuppressRepeatAtKeyCallback(0x10023, 0, true, t, kFiveSec)"); }
            ++dropped;
        }
        CSPPLUS_REQUIRE(dropped > 140);
        // At t=6210 (>= 5000ms since 1200), periodic repeat flip is allowed!
        { const bool _csp_ok = static_cast<bool>(th.OnKeyDown(0x10023, 0, true, 1, 6210)); CSPPLUS_REQUIRE_MSG(_csp_ok, "th.OnKeyDown(0x10023, 0, true, 1, 6210)"); }
        { const bool _csp_ok = static_cast<bool>(!th.ShouldSuppressRepeatAtKeyCallback(0x10023, 0, true, 6210, kFiveSec)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!th.ShouldSuppressRepeatAtKeyCallback(0x10023, 0, true, 6210, kFiveSec)"); }
        { const bool _csp_ok = static_cast<bool>(th.ShouldAllowAsyncShortcutFlip(6215, kFiveSec)); CSPPLUS_REQUIRE_MSG(_csp_ok, "th.ShouldAllowAsyncShortcutFlip(6215, kFiveSec)"); }
        CSPPLUS_REQUIRE(th.lastFlipMs == 6215);
        // Next repeat 33ms later is dropped again for another 5 seconds:
        { const bool _csp_ok = static_cast<bool>(th.OnKeyDown(0x10023, 0, true, 1, 6248)); CSPPLUS_REQUIRE_MSG(_csp_ok, "th.OnKeyDown(0x10023, 0, true, 1, 6248)"); }
        { const bool _csp_ok = static_cast<bool>(th.ShouldSuppressRepeatAtKeyCallback(0x10023, 0, true, 6248, kFiveSec)); CSPPLUS_REQUIRE_MSG(_csp_ok, "th.ShouldSuppressRepeatAtKeyCallback(0x10023, 0, true, 6248, kFiveSec)"); }
        // Key release resets hold immediately:
        th.OnKeyUp(0x10023, 0, 6280);
        CSPPLUS_REQUIRE(!th.hasActiveHold);
        { const bool _csp_ok = static_cast<bool>(!th.OnKeyDown(0x10023, 0, false, 1, 6320)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!th.OnKeyDown(0x10023, 0, false, 1, 6320)"); }
        { const bool _csp_ok = static_cast<bool>(th.ShouldAllowAsyncShortcutFlip(6325, kFiveSec)); CSPPLUS_REQUIRE_MSG(_csp_ok, "th.ShouldAllowAsyncShortcutFlip(6325, kFiveSec)"); }
    }

    printf("PASS async shortcut hold throttle: 200ms/5000ms hold limits, strict OS KF_REPEAT drop, slow-async arming, multi-tap burst, unrelated key isolation, toolbar passthrough & lost-keyup heal\n");
}

struct FakeCacheHandle {
    uintptr_t ptr = 0;
    int* refCount = nullptr;
};

static uintptr_t ExtractFakePtr(const FakeCacheHandle& h) noexcept {
    return h.ptr;
}

void TestFlipSurfaceCache() {
    using Cache = CanvasFlip::FlipSurfaceCache<FakeCacheHandle>;
    int liveHandles = 0;
    uintptr_t nextId = 0x10000;

    auto allocHandle = [&]() -> FakeCacheHandle {
        int* rc = new int(1);
        ++liveHandles;
        return FakeCacheHandle{nextId += 0x100, rc};
    };
    auto releaseHandle = [&](FakeCacheHandle& h) {
        if (h.refCount) {
            CSPPLUS_REQUIRE(*h.refCount > 0);
            --(*h.refCount);
            if (*h.refCount == 0) {
                delete h.refCount;
                --liveHandles;
            }
        }
        h = FakeCacheHandle{};
    };
    auto releaseBatch = [&](FakeCacheHandle* arr, size_t n) {
        for (size_t i = 0; i < n; ++i) releaseHandle(arr[i]);
    };

    // 0. QuantizeRotateDeg / OppositeQuantizedRotate / CanonicalFlipRotateKey IEEE-754 invariance:
    {
        const double a = 15.3;
        const double b = 360.0 - a;          // 344.7
        const double aRoundTrip = 360.0 - b; // 15.300000000000011 (different raw double bits!)
        const int64_t qa = CanvasFlip::QuantizeRotateDeg(a);
        const int64_t qb = CanvasFlip::QuantizeRotateDeg(b);
        const int64_t qa2 = CanvasFlip::QuantizeRotateDeg(aRoundTrip);
        CSPPLUS_REQUIRE(qa == qa2);
        CSPPLUS_REQUIRE(CanvasFlip::OppositeQuantizedRotate(qb) == qa);
        CSPPLUS_REQUIRE(CanvasFlip::OppositeQuantizedRotate(qa) == qb);
        CSPPLUS_REQUIRE(CanvasFlip::CanonicalFlipRotateKey(qa) == CanvasFlip::CanonicalFlipRotateKey(qb));
        CSPPLUS_REQUIRE(CanvasFlip::CanonicalFlipRotateKey(0.0) == 0);
        CSPPLUS_REQUIRE(CanvasFlip::OppositeQuantizedRotate(0) == 0);
        CSPPLUS_REQUIRE(CanvasFlip::OppositeQuantizedRotate(1800000) == 1800000);
    }

    // 1. Deterministic dual-slot lifecycle on a ROTATED canvas (+15.3 deg <-> 344.7 deg):
    //    Flip #1 cold (stores F0 @ 15.3 even with prev==nullptr!) -> Flip #2..#11 100% HIT ->
    //    mipmap dirty keeps slot parked (0 frees during painting!) -> Flip #12 RECYCLES parked slot ->
    //    zoom marks dirty (0 frees) -> next flip RECYCLES again -> view dtor 0 leaks!
    {
        Cache cache{};
        const uintptr_t cv = 0xCAFE0001;
        const uintptr_t mip28 = 0xAA28, mip38 = 0xAA38;
        const uint64_t s100 = 0x3ff0000000000000ull;

        FakeCacheHandle live = allocHandle();
        const uintptr_t h0Ptr = live.ptr;
        uint8_t curMask = 0;
        double curDeg = 15.3;

        auto doFlip = [&](CanvasFlip::Axis axis, int32_t expectedW, int32_t expectedH, bool secActive = false) -> bool {
            const uint8_t nextMask = static_cast<uint8_t>(curMask ^ (axis == CanvasFlip::Axis::Horz ? 1u : 2u));
            const double nextDeg = (curDeg == 0.0) ? 0.0 : (360.0 - curDeg);
            const int64_t rotKey = CanvasFlip::QuantizeRotateDeg(nextDeg);
            const int64_t canonRot = CanvasFlip::CanonicalFlipRotateKey(rotKey);

            FakeCacheHandle rel[Cache::kMaxSlots]{};
            const auto beginRes = cache.BeginViewFlip(
                cv, axis, s100, rotKey, canonRot, nextMask, mip28, mip38, 1, 2,
                live.ptr != 0, expectedW, expectedH, live, secActive,
                rel, Cache::kMaxSlots);
            releaseBatch(rel, beginRes.releasedCount);
            if (beginRes.detachedCurrent) {
                live = beginRes.hasRecycledForNative ? beginRes.recycledHandle : FakeCacheHandle{};
            }
            // Native SetTransform: if [cv+0x1348] already holds a recycled handle, reuse it in-place;
            // otherwise allocate a tiny empty placeholder.
            FakeCacheHandle nativeActive = live.ptr != 0 ? live : allocHandle();
            live = FakeCacheHandle{};

            FakeCacheHandle matched{};
            const bool hit = cache.EndViewFlipAndTakeMatch(
                cv, s100, rotKey, canonRot, nextMask, mip28, mip38, 1, 2,
                expectedW, expectedH, secActive, nativeActive.ptr,
                &ExtractFakePtr, matched);
            if (hit) {
                live = matched;
                releaseHandle(nativeActive);
            } else {
                live = nativeActive;
            }
            curMask = nextMask;
            curDeg = nextDeg;
            return hit;
        };

        // Flip #1 (F0 @ 15.3 -> F1 @ 344.7): miss on F1, saves F0 with inferred OppositeQuantizedRotate!
        { const bool _csp_ok = static_cast<bool>(!doFlip(CanvasFlip::Axis::Horz, 1920, 1080)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!doFlip(CanvasFlip::Axis::Horz, 1920, 1080)"); }
        CSPPLUS_REQUIRE(cache.OccupiedCount() == 1 && cache.CleanCount() == 1 && liveHandles == 2);
        const uintptr_t h1Ptr = live.ptr;
        CSPPLUS_REQUIRE(h1Ptr != h0Ptr);

        // Flip #2 (F1 @ 344.7 -> F0 @ 15.300000000000011): HIT! Exact h0Ptr returned!
        { const bool _csp_ok = static_cast<bool>(doFlip(CanvasFlip::Axis::Horz, 1920, 1080)); CSPPLUS_REQUIRE_MSG(_csp_ok, "doFlip(CanvasFlip::Axis::Horz, 1920, 1080)"); }
        CSPPLUS_REQUIRE(live.ptr == h0Ptr && cache.OccupiedCount() == 1 && cache.CleanCount() == 1 && liveHandles == 2);

        // Flip #3 (F0 -> F1): HIT! Exact h1Ptr returned!
        { const bool _csp_ok = static_cast<bool>(doFlip(CanvasFlip::Axis::Horz, 1920, 1080)); CSPPLUS_REQUIRE_MSG(_csp_ok, "doFlip(CanvasFlip::Axis::Horz, 1920, 1080)"); }
        CSPPLUS_REQUIRE(live.ptr == h1Ptr && cache.OccupiedCount() == 1 && liveHandles == 2);

        // Flip #4..#11: 100% hits on rotated canvas!
        for (int i = 0; i < 8; ++i) {
            { const bool _csp_ok = static_cast<bool>(doFlip(CanvasFlip::Axis::Horz, 1920, 1080)); CSPPLUS_REQUIRE_MSG(_csp_ok, "doFlip(CanvasFlip::Axis::Horz, 1920, 1080)"); }
        }
        CSPPLUS_REQUIRE(cache.hits == 10 && cache.misses == 1 && cache.recycles == 0);

        // Canvas edit (Mipmap::InvalidateRect) marks slot dirty with ZERO frees during painting!
        { const bool _csp_ok = static_cast<bool>(cache.MarkDirtyByMipmap(mip28) == 1); CSPPLUS_REQUIRE_MSG(_csp_ok, "cache.MarkDirtyByMipmap(mip28) == 1"); }
        CSPPLUS_REQUIRE(cache.OccupiedCount() == 1 && cache.CleanCount() == 0 && liveHandles == 2);
        // Subsequent MarkDirtyByLiveCache is a no-op (already dirty, 0 frees):
        { const bool _csp_ok = static_cast<bool>(cache.MarkDirtyByLiveCache(live.ptr) == 0); CSPPLUS_REQUIRE_MSG(_csp_ok, "cache.MarkDirtyByLiveCache(live.ptr) == 0"); }
        CSPPLUS_REQUIRE(liveHandles == 2);

        // Next flip after stroke MUST MISS (0 stale pixels) AND RECYCLE the parked dirty slot (0 new allocs)!
        const uintptr_t expectedRecycledPtr = (live.ptr == h0Ptr) ? h1Ptr : h0Ptr;
        { const bool _csp_ok = static_cast<bool>(!doFlip(CanvasFlip::Axis::Horz, 1920, 1080)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!doFlip(CanvasFlip::Axis::Horz, 1920, 1080)"); }
        CSPPLUS_REQUIRE(cache.recycles == 1);
        CSPPLUS_REQUIRE(live.ptr == expectedRecycledPtr); // Reused the parked object with 0 allocs!
        CSPPLUS_REQUIRE(cache.OccupiedCount() == 1 && cache.CleanCount() == 1 && liveHandles == 2);

        // Zoom (non-flip SetTransform) marks slot dirty (0 frees) so next flip recycles it!
        const int64_t rq = CanvasFlip::QuantizeRotateDeg(curDeg);
        cache.OnNonFlipTransform(cv, s100 + 1, rq, CanvasFlip::CanonicalFlipRotateKey(rq),
                                 curMask, mip28, mip38, 1, 2, live.ptr);
        CSPPLUS_REQUIRE(cache.OccupiedCount() == 1 && cache.CleanCount() == 0 && liveHandles == 2);

        // Destroy view cleans everything up with 0 leaks:
        FakeCacheHandle rel[Cache::kMaxSlots]{};
        size_t rn = cache.OnCanvasViewDestroyed(cv, rel, Cache::kMaxSlots);
        releaseBatch(rel, rn);
        releaseHandle(live);
        CSPPLUS_REQUIRE(rn == 1 && liveHandles == 0);
    }

    // 1b. Async SetTransform detection (hintAxis == None after SetReverseHorz returned)
    //     + Main Canvas & Navigator concurrent flips (protectedMatch prevents self-eviction!).
    {
        Cache cache{};
        const uintptr_t mainCv = 0xFACE0001, navCv = 0xFACE0002;
        const uintptr_t mip28 = 0x5528, mip38 = 0x5538;
        const uint64_t s100 = 0x3ff0000000000000ull;

        FakeCacheHandle mainLive = allocHandle(), navLive = allocHandle();
        const uintptr_t mainH0 = mainLive.ptr, navH0 = navLive.ptr;
        uint8_t mainMask = 0, navMask = 0;

        auto asyncFlip = [&](uintptr_t cv, FakeCacheHandle& live, uint8_t& mask, CanvasFlip::Axis expectedAxis, CanvasFlip::Axis firstHint) -> bool {
            const uint8_t nextMask = static_cast<uint8_t>(mask ^ (expectedAxis == CanvasFlip::Axis::Horz ? 1u : 2u));
            const int64_t rq = CanvasFlip::QuantizeRotateDeg(22.5 * (nextMask & 1 ? -1.0 : 1.0));
            const int64_t cq = CanvasFlip::CanonicalFlipRotateKey(rq);
            // Notice: once prev exists, pass hintAxis = Axis::None (simulating async SetTransform!).
            const auto detected = cache.DetectViewFlipAxis(cv, s100, cq, nextMask, mip28, mip38, 1, 2, firstHint);
            CSPPLUS_REQUIRE(detected == expectedAxis);

            FakeCacheHandle rel[Cache::kMaxSlots]{};
            const auto br = cache.BeginViewFlip(
                cv, detected, s100, rq, cq, nextMask, mip28, mip38, 1, 2,
                live.ptr != 0, 1920, 1080, live, false, rel, Cache::kMaxSlots);
            releaseBatch(rel, br.releasedCount);
            if (br.detachedCurrent) {
                live = br.hasRecycledForNative ? br.recycledHandle : FakeCacheHandle{};
            }
            FakeCacheHandle active = live.ptr != 0 ? live : allocHandle();
            live = FakeCacheHandle{};
            FakeCacheHandle matched{};
            const bool hit = cache.EndViewFlipAndTakeMatch(
                cv, s100, rq, cq, nextMask, mip28, mip38, 1, 2,
                1920, 1080, false, active.ptr, &ExtractFakePtr, matched);
            if (hit) {
                live = matched;
                releaseHandle(active);
            } else {
                live = active;
            }
            mask = nextMask;
            return hit;
        };

        // Flip #1 on both Main and Navigator (uses pending hint because prev == nullptr):
        { const bool _csp_ok = static_cast<bool>(!asyncFlip(mainCv, mainLive, mainMask, CanvasFlip::Axis::Horz, CanvasFlip::Axis::Horz)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!asyncFlip(mainCv, mainLive, mainMask, CanvasFlip::Axis::Horz, CanvasFlip::Axis::Horz)"); }
        { const bool _csp_ok = static_cast<bool>(!asyncFlip(navCv, navLive, navMask, CanvasFlip::Axis::Horz, CanvasFlip::Axis::Horz)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!asyncFlip(navCv, navLive, navMask, CanvasFlip::Axis::Horz, CanvasFlip::Axis::Horz)"); }

        // Zoom/rotate with hintAxis=None MUST return Axis::None (never misclassified as flip!):
        CSPPLUS_REQUIRE(cache.DetectViewFlipAxis(mainCv, s100 + 1, CanvasFlip::CanonicalFlipRotateKey(22.5), mainMask ^ 1, mip28, mip38, 1, 2, CanvasFlip::Axis::None) == CanvasFlip::Axis::None);
        CSPPLUS_REQUIRE(cache.DetectViewFlipAxis(mainCv, s100, CanvasFlip::CanonicalFlipRotateKey(45.0), mainMask ^ 1, mip28, mip38, 1, 2, CanvasFlip::Axis::None) == CanvasFlip::Axis::None);
        CSPPLUS_REQUIRE(cache.DetectViewFlipAxis(mainCv, s100, CanvasFlip::CanonicalFlipRotateKey(22.5), mainMask, mip28, mip38, 1, 2, CanvasFlip::Axis::Horz) == CanvasFlip::Axis::None);

        // Flip #2..#7 with hintAxis == Axis::None (pure async!) -> 100% HITS on BOTH Main & Navigator!
        for (int i = 0; i < 6; ++i) {
            { const bool _csp_ok = static_cast<bool>(asyncFlip(mainCv, mainLive, mainMask, CanvasFlip::Axis::Horz, CanvasFlip::Axis::None)); CSPPLUS_REQUIRE_MSG(_csp_ok, "asyncFlip(mainCv, mainLive, mainMask, CanvasFlip::Axis::Horz, CanvasFlip::Axis::None)"); }
            { const bool _csp_ok = static_cast<bool>(asyncFlip(navCv, navLive, navMask, CanvasFlip::Axis::Horz, CanvasFlip::Axis::None)); CSPPLUS_REQUIRE_MSG(_csp_ok, "asyncFlip(navCv, navLive, navMask, CanvasFlip::Axis::Horz, CanvasFlip::Axis::None)"); }
            if ((i & 1) == 0) {
                CSPPLUS_REQUIRE(mainLive.ptr == mainH0 && navLive.ptr == navH0);
            }
        }
        CSPPLUS_REQUIRE(cache.hits == 12 && cache.misses == 2);

        FakeCacheHandle rel[Cache::kMaxSlots]{};
        releaseBatch(rel, cache.ClearAll(rel, Cache::kMaxSlots));
        releaseHandle(mainLive);
        releaseHandle(navLive);
        CSPPLUS_REQUIRE(liveHandles == 0);
    }

    // 1c. PendingViewFlipPostApply: carries scroll/pin intent across deferred 0x2a70010 -> ApplyViewInfo
    {
        CanvasFlip::PendingViewFlipPostApply post{}, out{};
        const uint64_t off = CanvasFlip::PackScrollOffset(-240, 115);
        post.ArmPreserveScroll(0xBEEF0001, off, 1000);
        // Wrong viewKey is NOT consumed:
        { const bool _csp_ok = static_cast<bool>(!post.TryConsume(0xBEEF0002, 1010, out)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!post.TryConsume(0xBEEF0002, 1010, out)"); }
        CSPPLUS_REQUIRE(post.valid);
        // Matching viewKey within 500ms consumes once and clears:
        { const bool _csp_ok = static_cast<bool>(post.TryConsume(0xBEEF0001, 1012, out)); CSPPLUS_REQUIRE_MSG(_csp_ok, "post.TryConsume(0xBEEF0001, 1012, out)"); }
        CSPPLUS_REQUIRE(out.preserveScroll && !out.pinToTarget && out.savedOffset == off);
        CSPPLUS_REQUIRE(!post.valid);
        { const bool _csp_ok = static_cast<bool>(!post.TryConsume(0xBEEF0001, 1015, out)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!post.TryConsume(0xBEEF0001, 1015, out)"); }

        // PinToTarget arm + expiry (> 500ms) auto-clears:
        post.ArmPinToTarget(0xBEEF0001, {320.5, 410.25}, {800.5, 500.5}, 1.25, 2000);
        { const bool _csp_ok = static_cast<bool>(!post.TryConsume(0xBEEF0001, 2600, out)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!post.TryConsume(0xBEEF0001, 2600, out)"); }
        CSPPLUS_REQUIRE(!post.valid);

        post.ArmPinToTarget(0xBEEF0001, {320.5, 410.25}, {800.5, 500.5}, 1.25, 3000);
        { const bool _csp_ok = static_cast<bool>(post.TryConsume(0xBEEF0001, 3020, out)); CSPPLUS_REQUIRE_MSG(_csp_ok, "post.TryConsume(0xBEEF0001, 3020, out)"); }
        CSPPLUS_REQUIRE(out.pinToTarget && !out.preserveScroll && out.pinDpiScale == 1.25);
        CSPPLUS_REQUIRE(std::fabs(out.pinCanvasPt.x - 320.5) < 1e-9 && std::fabs(out.pinTargetWin.y - 500.5) < 1e-9);
    }

    // 2. 10,000-step randomized multi-view fuzz test (with rotated canvases & dirty recycling):
    //    zero leaks, zero stale hits, bounded slots <= 2!
    {
        Cache cache{};
        std::mt19937 rng(0xF119CAC5u);
        const double testAngles[] = {0.0, 15.3, 45.0, 127.75, 180.0};
        struct SimDoc {
            uintptr_t cv = 0;
            uintptr_t mip28 = 0;
            uintptr_t mip38 = 0;
            uint64_t scaleBits = 1;
            double rotDeg = 0.0;
            int32_t fmtA = 1, fmtB = 1;
            int32_t w = 1600, h = 900;
            uint8_t mask = 0;
            uint64_t contentGen = 1;
            bool secondary = false;
            FakeCacheHandle live{};
            uint64_t liveGen = 1;
        };
        std::vector<SimDoc> docs(3);
        std::vector<std::pair<uintptr_t, uint64_t>> handleGen;
        auto recordGen = [&](uintptr_t p, uint64_t g) {
            for (auto& kv : handleGen) {
                if (kv.first == p) { kv.second = g; return; }
            }
            handleGen.push_back({p, g});
        };
        auto getGen = [&](uintptr_t p) -> uint64_t {
            for (const auto& kv : handleGen) if (kv.first == p) return kv.second;
            CSPPLUS_REQUIRE(false);
            return 0;
        };
        for (size_t i = 0; i < docs.size(); ++i) {
            docs[i].cv = 0xD000 + i * 0x100;
            docs[i].mip28 = 0xA000 + i * 0x10;
            docs[i].mip38 = 0xB000 + i * 0x10;
            docs[i].rotDeg = testAngles[i];
            docs[i].live = allocHandle();
            docs[i].liveGen = docs[i].contentGen;
            recordGen(docs[i].live.ptr, docs[i].contentGen);
        }

        for (int step = 0; step < 10000; ++step) {
            auto& d = docs[rng() % docs.size()];
            const int op = rng() % 100;
            FakeCacheHandle rel[Cache::kMaxSlots]{};
            if (op < 55) {
                // View Flip H or V (negates angle mod 360 like real CSP!)
                const auto axis = (rng() & 1) ? CanvasFlip::Axis::Horz : CanvasFlip::Axis::Vert;
                const uint8_t nextMask = static_cast<uint8_t>(d.mask ^ (axis == CanvasFlip::Axis::Horz ? 1u : 2u));
                const double nextDeg = (d.rotDeg == 0.0) ? 0.0 : (360.0 - d.rotDeg);
                const int64_t rotKey = CanvasFlip::QuantizeRotateDeg(nextDeg);
                const int64_t canonRot = CanvasFlip::CanonicalFlipRotateKey(rotKey);

                const auto beginRes = cache.BeginViewFlip(
                    d.cv, axis, d.scaleBits, rotKey, canonRot, nextMask, d.mip28, d.mip38, d.fmtA, d.fmtB,
                    d.live.ptr != 0, d.w, d.h, d.live, d.secondary, rel, Cache::kMaxSlots);
                releaseBatch(rel, beginRes.releasedCount);
                if (beginRes.detachedCurrent) {
                    d.live = beginRes.hasRecycledForNative ? beginRes.recycledHandle : FakeCacheHandle{};
                }
                // Native SetTransform: reuses existing/recycled live handle (resetting its validRect -> fresh contentGen),
                // or allocates a new empty placeholder if nullptr.
                FakeCacheHandle nativeActive = d.live.ptr != 0 ? d.live : allocHandle();
                d.live = FakeCacheHandle{};
                recordGen(nativeActive.ptr, d.contentGen);

                FakeCacheHandle matched{};
                const bool hit = cache.EndViewFlipAndTakeMatch(
                    d.cv, d.scaleBits, rotKey, canonRot, nextMask, d.mip28, d.mip38, d.fmtA, d.fmtB,
                    d.w, d.h, d.secondary, nativeActive.ptr, &ExtractFakePtr, matched);
                if (hit) {
                    // CRITICAL INVARIANT: a cache hit MUST NEVER return a stale canvas generation!
                    CSPPLUS_REQUIRE(getGen(matched.ptr) == d.contentGen);
                    d.live = matched;
                    d.liveGen = getGen(matched.ptr);
                    releaseHandle(nativeActive);
                } else {
                    d.live = nativeActive;
                    d.liveGen = d.contentGen;
                }
                d.mask = nextMask;
                d.rotDeg = nextDeg;
            } else if (op < 72) {
                // Brush stroke / mipmap edit on canvas
                ++d.contentGen;
                d.liveGen = d.contentGen;
                recordGen(d.live.ptr, d.contentGen);
                cache.MarkDirtyByMipmap((rng() & 1) ? d.mip28 : d.mip38);
                if (rng() & 1) {
                    cache.MarkDirtyByLiveCache(d.live.ptr);
                }
            } else if (op < 84) {
                // Zoom or Rotate (non-flip SetTransform)
                if (rng() & 1) d.scaleBits = 1 + (rng() % 4);
                else d.rotDeg = testAngles[rng() % 5];
                const int64_t rotKey = CanvasFlip::QuantizeRotateDeg(d.rotDeg);
                cache.OnNonFlipTransform(
                    d.cv, d.scaleBits, rotKey, CanvasFlip::CanonicalFlipRotateKey(rotKey),
                    d.mask, d.mip28, d.mip38, d.fmtA, d.fmtB, d.live.ptr);
            } else if (op < 90) {
                // Toggle secondary cache (color proof mode)
                d.secondary = !d.secondary;
            } else if (op < 96) {
                // Close & reopen view
                size_t rn = cache.OnCanvasViewDestroyed(d.cv, rel, Cache::kMaxSlots);
                releaseBatch(rel, rn);
                releaseHandle(d.live);
                d.live = allocHandle();
                d.contentGen += 1;
                d.liveGen = d.contentGen;
                recordGen(d.live.ptr, d.contentGen);
            } else {
                // Global clear (WholeCanvasTransformed / toggle OFF)
                size_t rn = cache.ClearAll(rel, Cache::kMaxSlots);
                releaseBatch(rel, rn);
            }
            CSPPLUS_REQUIRE(cache.OccupiedCount() <= Cache::kMaxSlots);
            CSPPLUS_REQUIRE(cache.CleanCount() <= cache.OccupiedCount());
            CSPPLUS_REQUIRE(liveHandles == static_cast<int>(docs.size() + cache.OccupiedCount()));
        }

        FakeCacheHandle rel[Cache::kMaxSlots]{};
        size_t rn = cache.ClearAll(rel, Cache::kMaxSlots);
        releaseBatch(rel, rn);
        for (auto& d : docs) releaseHandle(d.live);
        CSPPLUS_REQUIRE(liveHandles == 0);
        CSPPLUS_REQUIRE(cache.hits > 300);
        CSPPLUS_REQUIRE(cache.recycles > 100);
        CSPPLUS_REQUIRE(cache.dirtyInvalidations > 100);

        // Display-option hash mismatch (0x24726c0) MUST invalidate cached flip surfaces cleanly (0 stale pixels).
        {
            Cache dCache{};
            const uintptr_t cv = 0xD150001;
            const uintptr_t m28 = 0x28, m38 = 0x38;
            const uint64_t s100 = 0x3ff0000000000000ull;
            const uint64_t optA = 0x1111222233334444ull;
            const uint64_t optB = 0x9999888877776666ull;
            FakeCacheHandle live = allocHandle();
            FakeCacheHandle dRel[Cache::kMaxSlots]{};
            // Flip 0 -> 1 under optA (parks mask 0 under optA)
            auto b1 = dCache.BeginViewFlip(cv, CanvasFlip::Axis::Horz, s100, 0, 0, 1, m28, m38, 1, 2, true, 800, 600, live, false, dRel, Cache::kMaxSlots, optA);
            releaseBatch(dRel, b1.releasedCount);
            live = allocHandle();
            FakeCacheHandle hitH{};
            { const bool _csp_ok = static_cast<bool>(!dCache.EndViewFlipAndTakeMatch(cv, s100, 0, 0, 1, m28, m38, 1, 2, 800, 600, false, live.ptr, &ExtractFakePtr, hitH, optA)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!dCache.EndViewFlipAndTakeMatch(cv, s100, 0, 0, 1, m28, m38, 1, 2, 800, 600, false, live.ptr, &ExtractFakePtr, hitH, optA)"); }
            // Same optA -> flips back 1 -> 0 with HIT!
            CSPPLUS_REQUIRE(dCache.DetectViewFlipAxis(cv, s100, 0, 0, m28, m38, 1, 2, CanvasFlip::Axis::None, optA) == CanvasFlip::Axis::Horz);
            auto b2 = dCache.BeginViewFlip(cv, CanvasFlip::Axis::Horz, s100, 0, 0, 0, m28, m38, 1, 2, true, 800, 600, live, false, dRel, Cache::kMaxSlots, optA);
            releaseBatch(dRel, b2.releasedCount);
            FakeCacheHandle tmp = allocHandle();
            { const bool _csp_ok = static_cast<bool>(dCache.EndViewFlipAndTakeMatch(cv, s100, 0, 0, 0, m28, m38, 1, 2, 800, 600, false, tmp.ptr, &ExtractFakePtr, hitH, optA)); CSPPLUS_REQUIRE_MSG(_csp_ok, "dCache.EndViewFlipAndTakeMatch(cv, s100, 0, 0, 0, m28, m38, 1, 2, 800, 600, false, tmp.ptr, &ExtractFakePtr, hitH, optA)"); }
            releaseHandle(tmp);
            live = hitH;
            // Now display option changes optA -> optB -> DetectViewFlipAxis rejects stale flip reuse!
            CSPPLUS_REQUIRE(dCache.DetectViewFlipAxis(cv, s100, 0, 1, m28, m38, 1, 2, CanvasFlip::Axis::None, optB) == CanvasFlip::Axis::None);
            dCache.OnNonFlipTransform(cv, s100, 0, 0, 0, m28, m38, 1, 2, live.ptr, optB);
            CSPPLUS_REQUIRE(dCache.CleanCount() == 0);
            size_t dn = dCache.ClearAll(dRel, Cache::kMaxSlots);
            releaseBatch(dRel, dn);
            releaseHandle(live);
            CSPPLUS_REQUIRE(liveHandles == 0);
        }

        printf("PASS flip surface cache: rotated +-deg hits, displayHash invalidation, dirty slot recycling, 10000-step 0-leak 0-stale fuzz (hits=%llu misses=%llu stores=%llu recycles=%llu dirtyInv=%llu)\n",
               static_cast<unsigned long long>(cache.hits),
               static_cast<unsigned long long>(cache.misses),
               static_cast<unsigned long long>(cache.stores),
               static_cast<unsigned long long>(cache.recycles),
               static_cast<unsigned long long>(cache.dirtyInvalidations));
    }
}

void TestWindowCenterNativePivotMode() {
    CSPPLUS_REQUIRE(CanvasFlip::SanitizePivotMode(0) == CanvasFlip::PivotMode::SmartCenter);
    CSPPLUS_REQUIRE(CanvasFlip::SanitizePivotMode(1) == CanvasFlip::PivotMode::BrushCursor);
    CSPPLUS_REQUIRE(CanvasFlip::SanitizePivotMode(2) == CanvasFlip::PivotMode::WindowCenter);
    CSPPLUS_REQUIRE(CanvasFlip::SanitizePivotMode(-1) == CanvasFlip::PivotMode::SmartCenter);
    CSPPLUS_REQUIRE(CanvasFlip::SanitizePivotMode(99) == CanvasFlip::PivotMode::SmartCenter);
    CSPPLUS_REQUIRE(!CanvasFlip::UsesNativeWindowCenterPivot(CanvasFlip::PivotMode::SmartCenter));
    CSPPLUS_REQUIRE(!CanvasFlip::UsesNativeWindowCenterPivot(CanvasFlip::PivotMode::BrushCursor));
    CSPPLUS_REQUIRE(CanvasFlip::UsesNativeWindowCenterPivot(CanvasFlip::PivotMode::WindowCenter));
    puts("PASS window-center pivot mode: sanitization and native-bypass predicate verified");
}

} // namespace

int main() {
    TestWholeCanvasOffCenterZeroShift();
    TestLargerCanvasWithVisibleCenterStaysInPlace();
    TestZoomedInCornerKeepsDetailCentered();
    TestWebtoonPerAxisIndependence();
    TestCacheInvalidatesAfterUserPan();
    TestDegenerateInputsSafeFallback();
    TestRandomizedAndBoundaryInvolution();
    TestScrollOffsetPackAndSnapshot();
    TestWholeCanvasPipelineAndLiveToggle();
    TestBrushCenterCursorMappingAndTransforms();
    TestShortcutHoldThrottle();
    TestAsyncShortcutThrottle();
    TestFlipSurfaceCache();
    TestWindowCenterNativePivotMode();
    return 0;
}
