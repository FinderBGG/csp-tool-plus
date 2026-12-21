#include "BrushSizeHudMath.h"
#include <array>
#include "TestAssert.h"
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

using namespace BrushSizeHudMath;

static void TestUpperRightPlacement() {
    const RectI work{ 0, 0, 1920, 1040 };
    const int hudW = 232, hudH = 190, offX = 28, offY = 28, margin = 8;

    // 1. Center of monitor: exact upper-right placement (bottom-left at cursor + (offX, -offY))
    {
        const RectI r = ComputeUpperRightHudRect(800, 600, hudW, hudH, offX, offY, work, margin);
        CSPPLUS_REQUIRE(r.left == 800 + offX);
        CSPPLUS_REQUIRE(r.bottom == 600 - offY);
        CSPPLUS_REQUIRE(r.top == 600 - offY - hudH);
        CSPPLUS_REQUIRE(r.Width() == hudW && r.Height() == hudH);
    }

    // 2. Near right edge: flips horizontally to left of cursor while staying above cursor
    {
        const RectI r = ComputeUpperRightHudRect(1850, 600, hudW, hudH, offX, offY, work, margin);
        CSPPLUS_REQUIRE(r.right == 1850 - offX);
        CSPPLUS_REQUIRE(r.bottom == 600 - offY);
        CSPPLUS_REQUIRE(r.right <= work.right - margin && r.left >= work.left + margin);
    }

    // 3. Near top edge: flips vertically below cursor while staying right of cursor
    {
        const RectI r = ComputeUpperRightHudRect(800, 100, hudW, hudH, offX, offY, work, margin);
        CSPPLUS_REQUIRE(r.left == 800 + offX);
        CSPPLUS_REQUIRE(r.top == 100 + offY);
        CSPPLUS_REQUIRE(r.top >= work.top + margin && r.bottom <= work.bottom - margin);
    }

    // 4. Extreme top-right corner: flips both axes and stays strictly inside work area
    {
        const RectI r = ComputeUpperRightHudRect(1915, 10, hudW, hudH, offX, offY, work, margin);
        CSPPLUS_REQUIRE(r.left >= work.left + margin && r.right <= work.right - margin);
        CSPPLUS_REQUIRE(r.top >= work.top + margin && r.bottom <= work.bottom - margin);
    }

    // 5. Left secondary monitor with negative coordinates
    {
        const RectI leftMon{ -1920, 0, 0, 1040 };
        const RectI r = ComputeUpperRightHudRect(-960, 500, hudW, hudH, offX, offY, leftMon, margin);
        CSPPLUS_REQUIRE(r.left == -960 + offX);
        CSPPLUS_REQUIRE(r.bottom == 500 - offY);
        CSPPLUS_REQUIRE(r.left >= leftMon.left + margin && r.right <= leftMon.right - margin);

        // Near right edge of left monitor (x = -40): must flip left inside left monitor!
        const RectI rEdge = ComputeUpperRightHudRect(-40, 500, hudW, hudH, offX, offY, leftMon, margin);
        CSPPLUS_REQUIRE(rEdge.right <= leftMon.right - margin);
        CSPPLUS_REQUIRE(rEdge.left >= leftMon.left + margin);
    }

    // 6. All 9 grid anchors at center of monitor + edge flips + offset text parsing
    {
        // TopLeft
        const RectI tl = ComputeAnchoredHudRect(800, 600, hudW, hudH, AnchorPos::TopLeft, offX, offY, work, margin);
        CSPPLUS_REQUIRE(tl.right == 800 - offX && tl.bottom == 600 - offY);
        // TopCenter (X centered on cursor, Y above)
        const RectI tc = ComputeAnchoredHudRect(800, 600, hudW, hudH, AnchorPos::TopCenter, offX, offY, work, margin);
        CSPPLUS_REQUIRE(tc.left == 800 - hudW / 2 && tc.bottom == 600 - offY);
        CSPPLUS_REQUIRE(!AnchorUsesOffsetX(AnchorPos::TopCenter) && AnchorUsesOffsetY(AnchorPos::TopCenter));
        // MiddleLeft (X left, Y centered)
        const RectI ml = ComputeAnchoredHudRect(800, 600, hudW, hudH, AnchorPos::MiddleLeft, offX, offY, work, margin);
        CSPPLUS_REQUIRE(ml.right == 800 - offX && ml.top == 600 - hudH / 2);
        CSPPLUS_REQUIRE(AnchorUsesOffsetX(AnchorPos::MiddleLeft) && !AnchorUsesOffsetY(AnchorPos::MiddleLeft));
        // Center (dead-center on cursor)
        const RectI cc = ComputeAnchoredHudRect(800, 600, hudW, hudH, AnchorPos::Center, offX, offY, work, margin);
        CSPPLUS_REQUIRE(cc.left == 800 - hudW / 2 && cc.top == 600 - hudH / 2);
        CSPPLUS_REQUIRE(!AnchorUsesOffsetX(AnchorPos::Center) && !AnchorUsesOffsetY(AnchorPos::Center));
        // MiddleRight
        const RectI mr = ComputeAnchoredHudRect(800, 600, hudW, hudH, AnchorPos::MiddleRight, offX, offY, work, margin);
        CSPPLUS_REQUIRE(mr.left == 800 + offX && mr.top == 600 - hudH / 2);
        // BottomLeft (and near left/bottom edges flips cleanly!)
        const RectI bl = ComputeAnchoredHudRect(800, 600, hudW, hudH, AnchorPos::BottomLeft, offX, offY, work, margin);
        CSPPLUS_REQUIRE(bl.right == 800 - offX && bl.top == 600 + offY);
        const RectI blFlip = ComputeAnchoredHudRect(50, 990, hudW, hudH, AnchorPos::BottomLeft, offX, offY, work, margin);
        CSPPLUS_REQUIRE(blFlip.left == 50 + offX && blFlip.bottom == 990 - offY);
        // BottomCenter
        const RectI bc = ComputeAnchoredHudRect(800, 600, hudW, hudH, AnchorPos::BottomCenter, offX, offY, work, margin);
        CSPPLUS_REQUIRE(bc.left == 800 - hudW / 2 && bc.top == 600 + offY);
        // BottomRight
        const RectI br = ComputeAnchoredHudRect(800, 600, hudW, hudH, AnchorPos::BottomRight, offX, offY, work, margin);
        CSPPLUS_REQUIRE(br.left == 800 + offX && br.top == 600 + offY);

        int px = -1;
        CSPPLUS_REQUIRE(ParseOffsetPxText(L"28", px) && px == 28);
        CSPPLUS_REQUIRE(ParseOffsetPxText(L"  0 ", px) && px == 0);
        CSPPLUS_REQUIRE(ParseOffsetPxText(L"240", px) && px == 240);
        CSPPLUS_REQUIRE(ParseOffsetPxText(L"-5", px) && px == -5);
        CSPPLUS_REQUIRE(ParseOffsetPxText(L" -240 ", px) && px == -240);
        CSPPLUS_REQUIRE(ParseOffsetPxText(L"+28", px) && px == 28);
        CSPPLUS_REQUIRE(ParseOffsetPxText(L"-0", px) && px == 0);
        CSPPLUS_REQUIRE(!ParseOffsetPxText(L"241", px));
        CSPPLUS_REQUIRE(!ParseOffsetPxText(L"-241", px));
        CSPPLUS_REQUIRE(!ParseOffsetPxText(L"-", px));
        { const bool _csp_ok = static_cast<bool>(!ParseOffsetPxText(L"--5", px)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!ParseOffsetPxText(L\"--5\", px)"); }
        CSPPLUS_REQUIRE(!ParseOffsetPxText(L"- 5", px));
        CSPPLUS_REQUIRE(!ParseOffsetPxText(L"12px", px));
        CSPPLUS_REQUIRE(!ParseOffsetPxText(L"", px));

        CSPPLUS_REQUIRE(ParseIniOffsetPx(L"-35", 28) == -35);
        CSPPLUS_REQUIRE(ParseIniOffsetPx(L" -500 ", 28) == kMinOffsetPx);
        CSPPLUS_REQUIRE(ParseIniOffsetPx(L"999", 28) == kMaxOffsetPx);
        CSPPLUS_REQUIRE(ParseIniOffsetPx(L"", 28) == 28);
        CSPPLUS_REQUIRE(ParseIniOffsetPx(L"bad", 28) == 28);

        // Negative offsets shift inward/opposite to anchor direction and stay safe near edges
        const RectI negTr = ComputeAnchoredHudRect(800, 600, hudW, hudH, AnchorPos::TopRight, -30, -40, work, margin);
        CSPPLUS_REQUIRE(negTr.left == 800 - 30 && negTr.bottom == 600 + 40);
        const RectI negTl = ComputeAnchoredHudRect(800, 600, hudW, hudH, AnchorPos::TopLeft, -30, -40, work, margin);
        CSPPLUS_REQUIRE(negTl.right == 800 + 30 && negTl.bottom == 600 + 40);
        const RectI negBr = ComputeAnchoredHudRect(800, 600, hudW, hudH, AnchorPos::BottomRight, -30, -40, work, margin);
        CSPPLUS_REQUIRE(negBr.left == 800 - 30 && negBr.top == 600 - 40);
        // Near right edge with moderate negative offset (-30): flips cleanly to left of cursor
        const RectI negFlip = ComputeAnchoredHudRect(1850, 600, hudW, hudH, AnchorPos::TopRight, -30, 28, work, margin);
        CSPPLUS_REQUIRE(negFlip.right == 1850 + 30 && negFlip.right <= work.right - margin);
        // Near right edge with large negative offset (-200): stays clamped without flipping further right
        const RectI negClamp = ComputeAnchoredHudRect(1850, 600, hudW, hudH, AnchorPos::TopRight, -200, 28, work, margin);
        CSPPLUS_REQUIRE(negClamp.left >= work.left + margin && negClamp.right <= work.right - margin);
    }
}

static void TestSliderValueMapping() {
    // 1. BrushSize px logarithmic mapping (0.2 .. 600.0): <1 steps by 0.2, >=1 integer steps (no .5)
    {
        CSPPLUS_REQUIRE(std::fabs(ValueToNormalized(ItemId::BrushSize, 0.2, 0, kPropBrushSize) - 0.0) < 1e-6);
        CSPPLUS_REQUIRE(std::fabs(ValueToNormalized(ItemId::BrushSize, 600.0, 0, kPropBrushSize) - 1.0) < 1e-6);
        CSPPLUS_REQUIRE(std::fabs(ValueToNormalized(ItemId::BrushSize, 800.0, 0, kPropBrushSize) - 1.0) < 1e-6);
        CSPPLUS_REQUIRE(std::fabs(NormalizedToValue(ItemId::BrushSize, 0.0, 0, kPropBrushSize) - 0.2) < 1e-6);
        CSPPLUS_REQUIRE(std::fabs(NormalizedToValue(ItemId::BrushSize, 1.0, 0, kPropBrushSize) - 600.0) < 1e-6);
        const double mid = NormalizedToValue(ItemId::BrushSize, 0.5, 0, kPropBrushSize);
        // sqrt(0.2 * 600) = ~10.95 -> quantized to integer 11
        CSPPLUS_REQUIRE(mid == 11.0);

        // Direct quantization checks: <1 by 0.2, >=1 integer only, max 600
        CSPPLUS_REQUIRE(std::fabs(QuantizeBrushSize(0.1, 0, kPropBrushSize) - 0.2) < 1e-6);
        CSPPLUS_REQUIRE(std::fabs(QuantizeBrushSize(0.2, 0, kPropBrushSize) - 0.2) < 1e-6);
        CSPPLUS_REQUIRE(std::fabs(QuantizeBrushSize(0.3, 0, kPropBrushSize) - 0.4) < 1e-6);
        CSPPLUS_REQUIRE(std::fabs(QuantizeBrushSize(0.5, 0, kPropBrushSize) - 0.6) < 1e-6);
        CSPPLUS_REQUIRE(std::fabs(QuantizeBrushSize(0.7, 0, kPropBrushSize) - 0.8) < 1e-6);
        CSPPLUS_REQUIRE(std::fabs(QuantizeBrushSize(0.9, 0, kPropBrushSize) - 1.0) < 1e-6);
        CSPPLUS_REQUIRE(std::fabs(QuantizeBrushSize(1.4, 0, kPropBrushSize) - 1.0) < 1e-6);
        CSPPLUS_REQUIRE(std::fabs(QuantizeBrushSize(1.5, 0, kPropBrushSize) - 2.0) < 1e-6);
        CSPPLUS_REQUIRE(std::fabs(QuantizeBrushSize(4.5, 0, kPropBrushSize) - 5.0) < 1e-6);
        CSPPLUS_REQUIRE(std::fabs(QuantizeBrushSize(10.5, 0, kPropBrushSize) - 11.0) < 1e-6);
        CSPPLUS_REQUIRE(std::fabs(QuantizeBrushSize(32.5, 0, kPropBrushSize) - 33.0) < 1e-6);
        CSPPLUS_REQUIRE(std::fabs(QuantizeBrushSize(999.0, 0, kPropBrushSize) - 600.0) < 1e-6);

        // Full slider sweep: monotonic, <1 exact 0.2 multiples, >=1 exact integers (zero .5 steps!)
        double prev = 0.0;
        for (int i = 0; i <= 1000; ++i) {
            const double t = static_cast<double>(i) / 1000.0;
            const double v = NormalizedToValue(ItemId::BrushSize, t, 0, kPropBrushSize);
            CSPPLUS_REQUIRE(v >= prev - 1e-9);
            CSPPLUS_REQUIRE(v >= 0.2 - 1e-9 && v <= 600.0 + 1e-9);
            if (v < 1.0 - 1e-6) {
                CSPPLUS_REQUIRE(std::fabs(v * 5.0 - std::round(v * 5.0)) < 1e-6);
            } else {
                CSPPLUS_REQUIRE(std::fabs(v - std::round(v)) < 1e-6);
            }
            prev = v;
        }

        // Round-trip stability for valid quantized values
        for (double v : { 0.2, 0.4, 0.6, 0.8, 1.0, 5.0, 12.0, 48.0, 250.0, 600.0 }) {
            const double t = ValueToNormalized(ItemId::BrushSize, v, 0, kPropBrushSize);
            const double back = NormalizedToValue(ItemId::BrushSize, t, 0, kPropBrushSize);
            CSPPLUS_REQUIRE(std::fabs(back - v) < 1e-6);
        }
        // mm unit (unit == 2: 0.2 .. 100.0)
        CSPPLUS_REQUIRE(std::fabs(NormalizedToValue(ItemId::BrushSize, 0.0, 2, kPropBrushSize) - 0.2) < 1e-6);
        CSPPLUS_REQUIRE(std::fabs(NormalizedToValue(ItemId::BrushSize, 1.0, 2, kPropBrushSize) - 100.0) < 1e-6);
        // Alt prop (0x2080 Liquify: px 1.0..600.0, mm 0.2..50.0)
        CSPPLUS_REQUIRE(std::fabs(NormalizedToValue(ItemId::BrushSize, 0.0, 0, kPropBrushSizeAlt) - 1.0) < 1e-6);
        CSPPLUS_REQUIRE(std::fabs(NormalizedToValue(ItemId::BrushSize, 1.0, 0, kPropBrushSizeAlt) - 600.0) < 1e-6);
        CSPPLUS_REQUIRE(std::fabs(NormalizedToValue(ItemId::BrushSize, 0.0, 2, kPropBrushSizeAlt) - 0.2) < 1e-6);
        CSPPLUS_REQUIRE(std::fabs(NormalizedToValue(ItemId::BrushSize, 1.0, 2, kPropBrushSizeAlt) - 50.0) < 1e-6);
    }

    // 2. Opacity / Flow / Hardness / Stabilization / Mix linear mappings
    {
        CSPPLUS_REQUIRE(NormalizedToValue(ItemId::Opacity, 0.0) == 1.0);
        CSPPLUS_REQUIRE(NormalizedToValue(ItemId::Opacity, 1.0) == 100.0);
        CSPPLUS_REQUIRE(NormalizedToValue(ItemId::Flow, 0.0) == 1.0);
        CSPPLUS_REQUIRE(NormalizedToValue(ItemId::Flow, 1.0) == 100.0);
        CSPPLUS_REQUIRE(NormalizedToValue(ItemId::Hardness, 0.0) == 1.0);
        CSPPLUS_REQUIRE(NormalizedToValue(ItemId::Hardness, 1.0) == 100.0);
        CSPPLUS_REQUIRE(NormalizedToValue(ItemId::Stabilization, 0.0) == 0.0);
        CSPPLUS_REQUIRE(NormalizedToValue(ItemId::Stabilization, 1.0) == 100.0);
        CSPPLUS_REQUIRE(NormalizedToValue(ItemId::MixColor, 0.0) == 0.0);
        CSPPLUS_REQUIRE(NormalizedToValue(ItemId::MixColor, 1.0) == 100.0);
        CSPPLUS_REQUIRE(NormalizedToValue(ItemId::Rotation, 0.5) == 180.0);
        CSPPLUS_REQUIRE(NormalizedToValue(ItemId::Rotation, 1.0) == 360.0);
    }

    // 3. Thickness piecewise mapping: 100 sits dead-center at t = 0.5
    {
        CSPPLUS_REQUIRE(std::fabs(ValueToNormalized(ItemId::Thickness, 1.0) - 0.0) < 1e-6);
        CSPPLUS_REQUIRE(std::fabs(ValueToNormalized(ItemId::Thickness, 100.0) - 0.5) < 1e-6);
        CSPPLUS_REQUIRE(std::fabs(ValueToNormalized(ItemId::Thickness, 1000.0) - 1.0) < 1e-6);
        CSPPLUS_REQUIRE(NormalizedToValue(ItemId::Thickness, 0.5) == 100.0);
        CSPPLUS_REQUIRE(NormalizedToValue(ItemId::Thickness, 0.25) == 51.0);
        CSPPLUS_REQUIRE(NormalizedToValue(ItemId::Thickness, 0.75) == 550.0);
    }

    // 4. AntiAlias discrete 0..3
    {
        for (int v = 0; v <= 3; ++v) {
            const double t = ValueToNormalized(ItemId::AntiAlias, static_cast<double>(v));
            CSPPLUS_REQUIRE(static_cast<int>(NormalizedToValue(ItemId::AntiAlias, t)) == v);
        }
    }
}

static void TestWheelAndFormatting() {
    CSPPLUS_REQUIRE(StepValueByWheel(ItemId::Opacity, 50.0, 1, false) == 55.0);
    CSPPLUS_REQUIRE(StepValueByWheel(ItemId::Opacity, 50.0, 1, true) == 51.0);
    CSPPLUS_REQUIRE(StepValueByWheel(ItemId::Opacity, 1.0, -1, false) == 1.0);
    CSPPLUS_REQUIRE(StepValueByWheel(ItemId::Opacity, 100.0, 1, false) == 100.0);
    CSPPLUS_REQUIRE(StepValueByWheel(ItemId::Rotation, 2.0, -1, false) == 357.0);
    CSPPLUS_REQUIRE(StepValueByWheel(ItemId::Rotation, 358.0, 1, false) == 3.0);
    CSPPLUS_REQUIRE(StepValueByWheel(ItemId::AntiAlias, 1.0, 1, false) == 2.0);
    CSPPLUS_REQUIRE(StepValueByWheel(ItemId::AntiAlias, 3.0, 1, false) == 3.0);
    CSPPLUS_REQUIRE(StepValueByWheel(ItemId::BrushSize, 10.0, 1, false, 0, kPropBrushSize) == 11.0);
    CSPPLUS_REQUIRE(StepValueByWheel(ItemId::BrushSize, 10.0, -1, false, 0, kPropBrushSize) == 9.0);
    // BrushSize wheel below 1.0 steps strictly by 0.2; above 1.0 steps by integers with zero .5 stops; max 600
    CSPPLUS_REQUIRE(std::fabs(StepValueByWheel(ItemId::BrushSize, 0.2, 1, false, 0, kPropBrushSize) - 0.4) < 1e-6);
    CSPPLUS_REQUIRE(std::fabs(StepValueByWheel(ItemId::BrushSize, 0.4, 1, false, 0, kPropBrushSize) - 0.6) < 1e-6);
    CSPPLUS_REQUIRE(std::fabs(StepValueByWheel(ItemId::BrushSize, 0.6, 1, false, 0, kPropBrushSize) - 0.8) < 1e-6);
    CSPPLUS_REQUIRE(std::fabs(StepValueByWheel(ItemId::BrushSize, 0.8, 1, false, 0, kPropBrushSize) - 1.0) < 1e-6);
    CSPPLUS_REQUIRE(std::fabs(StepValueByWheel(ItemId::BrushSize, 1.0, 1, false, 0, kPropBrushSize) - 2.0) < 1e-6);
    CSPPLUS_REQUIRE(std::fabs(StepValueByWheel(ItemId::BrushSize, 2.0, 1, true,  0, kPropBrushSize) - 3.0) < 1e-6);
    CSPPLUS_REQUIRE(std::fabs(StepValueByWheel(ItemId::BrushSize, 2.0, -1, false, 0, kPropBrushSize) - 1.0) < 1e-6);
    CSPPLUS_REQUIRE(std::fabs(StepValueByWheel(ItemId::BrushSize, 1.0, -1, false, 0, kPropBrushSize) - 0.8) < 1e-6);
    CSPPLUS_REQUIRE(std::fabs(StepValueByWheel(ItemId::BrushSize, 0.8, -1, true,  0, kPropBrushSize) - 0.6) < 1e-6);
    CSPPLUS_REQUIRE(std::fabs(StepValueByWheel(ItemId::BrushSize, 0.2, -1, false, 0, kPropBrushSize) - 0.2) < 1e-6);
    CSPPLUS_REQUIRE(std::fabs(StepValueByWheel(ItemId::BrushSize, 599.0, 1, false, 0, kPropBrushSize) - 600.0) < 1e-6);
    CSPPLUS_REQUIRE(std::fabs(StepValueByWheel(ItemId::BrushSize, 600.0, 1, false, 0, kPropBrushSize) - 600.0) < 1e-6);
    // Out-of-range external values never shrink on scroll-up or grow on scroll-down
    CSPPLUS_REQUIRE(std::fabs(StepValueByWheel(ItemId::BrushSize, 800.0, 1, false, 0, kPropBrushSize) - 800.0) < 1e-6);
    CSPPLUS_REQUIRE(std::fabs(StepValueByWheel(ItemId::BrushSize, 800.0, -1, false, 0, kPropBrushSize) - 600.0) < 1e-6);
    CSPPLUS_REQUIRE(std::fabs(StepValueByWheel(ItemId::BrushSize, 0.1, -1, false, 0, kPropBrushSize) - 0.1) < 1e-6);
    CSPPLUS_REQUIRE(std::fabs(StepValueByWheel(ItemId::BrushSize, 0.1, 1, false, 0, kPropBrushSize) - 0.2) < 1e-6);

    wchar_t buf[48]{};
    FormatValueText(ItemId::BrushSize, 0.2, 0, buf, 48);
    CSPPLUS_REQUIRE(std::wstring(buf) == L"0.2 px");
    FormatValueText(ItemId::BrushSize, 0.8, 0, buf, 48);
    CSPPLUS_REQUIRE(std::wstring(buf) == L"0.8 px");
    FormatValueText(ItemId::BrushSize, 1.0, 0, buf, 48);
    CSPPLUS_REQUIRE(std::wstring(buf) == L"1 px");
    FormatValueText(ItemId::BrushSize, 4.0, 0, buf, 48);
    CSPPLUS_REQUIRE(std::wstring(buf) == L"4 px");
    FormatValueText(ItemId::BrushSize, 4.5, 0, buf, 48);
    CSPPLUS_REQUIRE(std::wstring(buf) == L"4.5 px");
    FormatValueText(ItemId::BrushSize, 120.0, 0, buf, 48);
    CSPPLUS_REQUIRE(std::wstring(buf) == L"120 px");
    FormatValueText(ItemId::BrushSize, 600.0, 0, buf, 48);
    CSPPLUS_REQUIRE(std::wstring(buf) == L"600 px");
    FormatValueText(ItemId::BrushSize, 3.2, 2, buf, 48);
    CSPPLUS_REQUIRE(std::wstring(buf) == L"3.2 mm");
    FormatValueText(ItemId::BrushSize, 3.0, 2, buf, 48);
    CSPPLUS_REQUIRE(std::wstring(buf) == L"3 mm");
    FormatValueText(ItemId::Opacity, 75.0, 0, buf, 48);
    CSPPLUS_REQUIRE(std::wstring(buf) == L"75%");
    FormatValueText(ItemId::Rotation, 180.0, 0, buf, 48);
    CSPPLUS_REQUIRE(std::wstring(buf) == L"180\u00B0");
    FormatValueText(ItemId::Stabilization, 15.0, 0, buf, 48);
    CSPPLUS_REQUIRE(std::wstring(buf) == L"15");
    CspPlus::UiLanguage::SetMode(CspPlus::UiLanguage::Mode::ZhCN);
    FormatValueText(ItemId::AntiAlias, 2.0, 0, buf, 48);
    CSPPLUS_REQUIRE(std::wstring(buf) == L"中");
    CSPPLUS_REQUIRE(std::wstring(ItemLabel(ItemId::BrushSize)) == L"画笔尺寸");
    CSPPLUS_REQUIRE(std::wstring(AnchorShortLabel(AnchorPos::TopRight)) == L"右上");
    CspPlus::UiLanguage::SetMode(CspPlus::UiLanguage::Mode::EnUS);
    FormatValueText(ItemId::AntiAlias, 2.0, 0, buf, 48);
    CSPPLUS_REQUIRE(std::wstring(buf) == L"Mid");
    CSPPLUS_REQUIRE(std::wstring(ItemLabel(ItemId::BrushSize)) == L"Brush Size");
    CSPPLUS_REQUIRE(std::wstring(AnchorShortLabel(AnchorPos::TopRight)) == L"TR");
    CspPlus::UiLanguage::ResetForTests();

    // RoundedRectSdf checks: interior < 0, straight edge == 0, rounded outer corner > 0
    CSPPLUS_REQUIRE(RoundedRectSdf(50.0f, 50.0f, 0.0f, 0.0f, 100.0f, 100.0f, 8.0f) < -40.0f);
    CSPPLUS_REQUIRE(std::fabs(RoundedRectSdf(0.0f, 50.0f, 0.0f, 0.0f, 100.0f, 100.0f, 8.0f)) < 1e-5f);
    CSPPLUS_REQUIRE(std::fabs(RoundedRectSdf(50.0f, 100.0f, 0.0f, 0.0f, 100.0f, 100.0f, 8.0f)) < 1e-5f);
    const float cornerDist = RoundedRectSdf(0.0f, 0.0f, 0.0f, 0.0f, 100.0f, 100.0f, 8.0f);
    CSPPLUS_REQUIRE(std::fabs(cornerDist - (8.0f * std::sqrt(2.0f) - 8.0f)) < 1e-4f);
    CSPPLUS_REQUIRE(cornerDist > 0.0f);
    // Point right on bottom-right corner arc center + rad*(cos45, sin45) has distance 0
    const float arcX = 92.0f + 8.0f / std::sqrt(2.0f);
    const float arcY = 92.0f + 8.0f / std::sqrt(2.0f);
    CSPPLUS_REQUIRE(std::fabs(RoundedRectSdf(arcX, arcY, 0.0f, 0.0f, 100.0f, 100.0f, 8.0f)) < 1e-4f);
}

static void TestSessionDragLatchStateMachine() {
    HudSessionState sm{};

    // 1. Incompatible tool (canShow = false) never shows HUD
    { const bool _csp_ok = static_cast<bool>(sm.OnModifierChanged(true, false) == HudAction::None); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnModifierChanged(true, false) == HudAction::None"); }
    CSPPLUS_REQUIRE(!sm.visible && sm.modifierActive);
    { const bool _csp_ok = static_cast<bool>(sm.OnModifierChanged(false, false) == HudAction::None); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnModifierChanged(false, false) == HudAction::None"); }

    // 2. Normal press -> show, release -> hide
    { const bool _csp_ok = static_cast<bool>(sm.OnModifierChanged(true, true) == HudAction::Show); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnModifierChanged(true, true) == HudAction::Show"); }
    CSPPLUS_REQUIRE(sm.visible && sm.modifierActive);
    { const bool _csp_ok = static_cast<bool>(sm.OnModifierChanged(true, true) == HudAction::None); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnModifierChanged(true, true) == HudAction::None"); } // idempotent
    { const bool _csp_ok = static_cast<bool>(sm.OnModifierChanged(false, false) == HudAction::Hide); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnModifierChanged(false, false) == HudAction::Hide"); }
    CSPPLUS_REQUIRE(!sm.visible && !sm.modifierActive);

    // 3. Drag-latch: user releases Ctrl+Alt while dragging slider -> defer hide until mouse-up!
    { const bool _csp_ok = static_cast<bool>(sm.OnModifierChanged(true, true) == HudAction::Show); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnModifierChanged(true, true) == HudAction::Show"); }
    sm.OnSliderDragStart(1);
    CSPPLUS_REQUIRE(sm.draggingRow == 1);
    { const bool _csp_ok = static_cast<bool>(sm.OnModifierChanged(false, false) == HudAction::None); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnModifierChanged(false, false) == HudAction::None"); }
    CSPPLUS_REQUIRE(sm.visible && sm.pendingHide && !sm.modifierActive);
    { const bool _csp_ok = static_cast<bool>(sm.OnSliderDragEnd() == HudAction::Hide); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnSliderDragEnd() == HudAction::Hide"); }
    CSPPLUS_REQUIRE(!sm.visible && !sm.pendingHide && sm.draggingRow == -1);

    // 4. User releases and re-presses Ctrl+Alt BEFORE finishing slider drag -> stay visible after mouse-up!
    { const bool _csp_ok = static_cast<bool>(sm.OnModifierChanged(true, true) == HudAction::Show); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnModifierChanged(true, true) == HudAction::Show"); }
    sm.OnSliderDragStart(0);
    { const bool _csp_ok = static_cast<bool>(sm.OnModifierChanged(false, false) == HudAction::None); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnModifierChanged(false, false) == HudAction::None"); }
    CSPPLUS_REQUIRE(sm.pendingHide);
    { const bool _csp_ok = static_cast<bool>(sm.OnModifierChanged(true, true) == HudAction::None); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnModifierChanged(true, true) == HudAction::None"); }
    CSPPLUS_REQUIRE(!sm.pendingHide && sm.visible);
    { const bool _csp_ok = static_cast<bool>(sm.OnSliderDragEnd() == HudAction::None); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnSliderDragEnd() == HudAction::None"); }
    CSPPLUS_REQUIRE(sm.visible);
    { const bool _csp_ok = static_cast<bool>(sm.OnModifierChanged(false, false) == HudAction::Hide); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnModifierChanged(false, false) == HudAction::Hide"); }

    // 5. Force close (e.g. Alt-Tab) cleans everything up cleanly
    { const bool _csp_ok = static_cast<bool>(sm.OnModifierChanged(true, true) == HudAction::Show); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnModifierChanged(true, true) == HudAction::Show"); }
    sm.OnSliderDragStart(2);
    { const bool _csp_ok = static_cast<bool>(sm.OnForceClose() == HudAction::Hide); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnForceClose() == HudAction::Hide"); }
    CSPPLUS_REQUIRE(!sm.visible && !sm.modifierActive && sm.draggingRow == -1 && !sm.pendingHide);
}

static void TestConfigSanitize() {
    Config c{};
    CSPPLUS_REQUIRE(c.enabled);
    CSPPLUS_REQUIRE(c.itemMask == kDefaultItemMask);
    CSPPLUS_REQUIRE((c.itemMask & ItemBit(ItemId::BrushSize)) != 0);
    CSPPLUS_REQUIRE((c.itemMask & ItemBit(ItemId::Opacity)) != 0);
    CSPPLUS_REQUIRE((c.itemMask & ItemBit(ItemId::Flow)) != 0);
    CSPPLUS_REQUIRE((c.itemMask & ItemBit(ItemId::Hardness)) != 0);
    CSPPLUS_REQUIRE((c.itemMask & ItemBit(ItemId::Stabilization)) != 0);

    Config dirty{};
    dirty.itemMask = 0xFFFFFFFFu;
    dirty.offsetX = -500;
    dirty.offsetY = 9999;
    dirty.triggerMods = 0xFFu;
    const Config clean = SanitizeConfig(dirty);
    CSPPLUS_REQUIRE(clean.itemMask == kAllItemsMask);
    CSPPLUS_REQUIRE(clean.offsetX == kMinOffsetPx && kMinOffsetPx == -240);
    CSPPLUS_REQUIRE(clean.offsetY == kMaxOffsetPx && kMaxOffsetPx == 240);
    Config negValid = DefaultConfig();
    negValid.offsetX = -50;
    negValid.offsetY = -120;
    CSPPLUS_REQUIRE(SanitizeConfig(negValid).offsetX == -50 && SanitizeConfig(negValid).offsetY == -120);
    CSPPLUS_REQUIRE(clean.triggerMods == kAllTriggerModsMask);
    CSPPLUS_REQUIRE(DefaultConfig().triggerMods == kDefaultTriggerMods);
    CSPPLUS_REQUIRE(!DefaultConfig().tipColorPreview);
    Config tipOn = DefaultConfig();
    tipOn.tipColorPreview = true;
    CSPPLUS_REQUIRE(tipOn != DefaultConfig());
    CSPPLUS_REQUIRE(SanitizeConfig(tipOn).tipColorPreview);
}

static void TestTriggerModifiersAndShortcutSticky() {
    // 1. Exact open matching & mask=0 disables modifier trigger
    CSPPLUS_REQUIRE(!MatchesTriggerModifiers(kModNone, false, false, false));
    CSPPLUS_REQUIRE(!MatchesTriggerModifiers(kModNone, true, true, false));
    CSPPLUS_REQUIRE(!AreTriggerModifiersHeld(kModNone, true, true, true));

    CSPPLUS_REQUIRE(MatchesTriggerModifiers(kDefaultTriggerMods, true, true, false));
    CSPPLUS_REQUIRE(!MatchesTriggerModifiers(kDefaultTriggerMods, true, false, false));
    CSPPLUS_REQUIRE(!MatchesTriggerModifiers(kDefaultTriggerMods, false, true, false));
    CSPPLUS_REQUIRE(!MatchesTriggerModifiers(kDefaultTriggerMods, true, true, true)); // extra Shift doesn't open Ctrl+Alt
    // Superset hold check keeps Ctrl+Alt HUD open when pressing Shift for fine wheel / snap bypass
    CSPPLUS_REQUIRE(AreTriggerModifiersHeld(kDefaultTriggerMods, true, true, true));
    CSPPLUS_REQUIRE(!AreTriggerModifiersHeld(kDefaultTriggerMods, true, false, true));

    // Single & custom combos
    CSPPLUS_REQUIRE(MatchesTriggerModifiers(kModShift, false, false, true));
    CSPPLUS_REQUIRE(!MatchesTriggerModifiers(kModShift, true, false, true));
    CSPPLUS_REQUIRE(MatchesTriggerModifiers(kModCtrl | kModShift, true, false, true));
    CSPPLUS_REQUIRE(!MatchesTriggerModifiers(kModCtrl | kModShift, true, true, true));
    CSPPLUS_REQUIRE(MatchesTriggerModifiers(kModAlt | kModShift, false, true, true));
    CSPPLUS_REQUIRE(MatchesTriggerModifiers(kAllTriggerModsMask, true, true, true));

    // Shift fine-adjust safety when Shift is a configured trigger modifier
    CSPPLUS_REQUIRE(CanUseShiftForFineAdjust(false, kModCtrl | kModAlt, true));
    CSPPLUS_REQUIRE(!CanUseShiftForFineAdjust(false, kModCtrl | kModShift, true));
    CSPPLUS_REQUIRE(!CanUseShiftForFineAdjust(false, kModShift, true));
    CSPPLUS_REQUIRE(CanUseShiftForFineAdjust(true, kModShift, true)); // Sticky shortcut mode always allows Shift fine-adjust!
    CSPPLUS_REQUIRE(!CanUseShiftForFineAdjust(true, kModCtrl | kModAlt, false));

    // 2. Shortcut sticky session lifecycle
    HudSessionState sm{};
    { const bool _csp_ok = static_cast<bool>(sm.OnShortcutToggle(false) == HudAction::None); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnShortcutToggle(false) == HudAction::None"); }
    CSPPLUS_REQUIRE(!sm.visible && !sm.sticky);
    { const bool _csp_ok = static_cast<bool>(sm.OnShortcutToggle(true) == HudAction::Show); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnShortcutToggle(true) == HudAction::Show"); }
    CSPPLUS_REQUIRE(sm.visible && sm.sticky);

    // Modifier press/release does NOT hide sticky session
    { const bool _csp_ok = static_cast<bool>(sm.OnModifierChanged(true, true) == HudAction::None); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnModifierChanged(true, true) == HudAction::None"); }
    { const bool _csp_ok = static_cast<bool>(sm.OnModifierChanged(false, false) == HudAction::None); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnModifierChanged(false, false) == HudAction::None"); }
    CSPPLUS_REQUIRE(sm.visible && sm.sticky);

    // Slider drag inside sticky session does NOT hide on mouse-up
    sm.OnSliderDragStart(0);
    { const bool _csp_ok = static_cast<bool>(sm.OnOutsideClick() == HudAction::None); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnOutsideClick() == HudAction::None"); } // guarded while dragging
    { const bool _csp_ok = static_cast<bool>(sm.OnSliderDragEnd() == HudAction::None); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnSliderDragEnd() == HudAction::None"); }
    CSPPLUS_REQUIRE(sm.visible && sm.sticky);

    // Arbitrary non-Escape key does NOT close sticky session (so user's toggle shortcut reaches ToggleFromShortcut)
    { const bool _csp_ok = static_cast<bool>(sm.OnNonModifierKeyDown(false) == HudAction::None); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnNonModifierKeyDown(false) == HudAction::None"); }
    CSPPLUS_REQUIRE(sm.visible && sm.sticky);

    // Click outside HUD dismisses sticky session immediately
    { const bool _csp_ok = static_cast<bool>(sm.OnOutsideClick() == HudAction::Hide); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnOutsideClick() == HudAction::Hide"); }
    CSPPLUS_REQUIRE(!sm.visible && !sm.sticky);

    // Escape dismisses sticky session
    { const bool _csp_ok = static_cast<bool>(sm.OnShortcutToggle(true) == HudAction::Show); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnShortcutToggle(true) == HudAction::Show"); }
    { const bool _csp_ok = static_cast<bool>(sm.OnNonModifierKeyDown(true) == HudAction::Hide); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnNonModifierKeyDown(true) == HudAction::Hide"); }
    CSPPLUS_REQUIRE(!sm.visible && !sm.sticky);

    // Second shortcut press toggles sticky session OFF cleanly
    { const bool _csp_ok = static_cast<bool>(sm.OnShortcutToggle(true) == HudAction::Show); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnShortcutToggle(true) == HudAction::Show"); }
    { const bool _csp_ok = static_cast<bool>(sm.OnShortcutToggle(true) == HudAction::Hide); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnShortcutToggle(true) == HudAction::Hide"); }
    CSPPLUS_REQUIRE(!sm.visible && !sm.sticky);

    // 3. Non-modifier key during modifier hold (e.g. Ctrl+Shift+Z) dismisses & suppresses until release!
    { const bool _csp_ok = static_cast<bool>(sm.OnModifierChanged(true, true) == HudAction::Show); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnModifierChanged(true, true) == HudAction::Show"); }
    CSPPLUS_REQUIRE(sm.visible && !sm.sticky);
    { const bool _csp_ok = static_cast<bool>(sm.OnNonModifierKeyDown(false) == HudAction::Hide); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnNonModifierKeyDown(false) == HudAction::Hide"); }
    CSPPLUS_REQUIRE(!sm.visible && sm.modifierSuppressed);
    { const bool _csp_ok = static_cast<bool>(sm.OnModifierChanged(true, true) == HudAction::None); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnModifierChanged(true, true) == HudAction::None"); } // stays suppressed while held
    { const bool _csp_ok = static_cast<bool>(sm.OnModifierChanged(false, false) == HudAction::None); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnModifierChanged(false, false) == HudAction::None"); } // clears suppression on release
    CSPPLUS_REQUIRE(!sm.modifierSuppressed);
    { const bool _csp_ok = static_cast<bool>(sm.OnModifierChanged(true, true) == HudAction::Show); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnModifierChanged(true, true) == HudAction::Show"); } // fresh hold works again
    { const bool _csp_ok = static_cast<bool>(sm.OnForceClose() == HudAction::Hide); CSPPLUS_REQUIRE_MSG(_csp_ok, "sm.OnForceClose() == HudAction::Hide"); }
}

static void TestSnapCalibrationPoints() {
    // 1. Toggle add / match ('+' -> '-') / remove ('-' -> '+') + sorted order
    SnapList opSnaps{};
    CSPPLUS_REQUIRE(FindSnapMatch(opSnaps, ItemId::Opacity, 50.0) == -1);
    { const bool _csp_ok = static_cast<bool>(ToggleSnapPoint(opSnaps, ItemId::Opacity, 75.0) == SnapToggleResult::Added); CSPPLUS_REQUIRE_MSG(_csp_ok, "ToggleSnapPoint(opSnaps, ItemId::Opacity, 75.0) == SnapToggleResult::Added"); }
    { const bool _csp_ok = static_cast<bool>(ToggleSnapPoint(opSnaps, ItemId::Opacity, 25.0) == SnapToggleResult::Added); CSPPLUS_REQUIRE_MSG(_csp_ok, "ToggleSnapPoint(opSnaps, ItemId::Opacity, 25.0) == SnapToggleResult::Added"); }
    { const bool _csp_ok = static_cast<bool>(ToggleSnapPoint(opSnaps, ItemId::Opacity, 50.0) == SnapToggleResult::Added); CSPPLUS_REQUIRE_MSG(_csp_ok, "ToggleSnapPoint(opSnaps, ItemId::Opacity, 50.0) == SnapToggleResult::Added"); }
    CSPPLUS_REQUIRE(opSnaps.count == 3);
    CSPPLUS_REQUIRE(opSnaps.values[0] == 25.0 && opSnaps.values[1] == 50.0 && opSnaps.values[2] == 75.0);
    CSPPLUS_REQUIRE(FindSnapMatch(opSnaps, ItemId::Opacity, 50.0) == 1);
    CSPPLUS_REQUIRE(FindSnapMatch(opSnaps, ItemId::Opacity, 49.0) == -1);
    CSPPLUS_REQUIRE(FindSnapMatch(opSnaps, ItemId::Opacity, 51.0) == -1);

    // Clicking '-' while at snap point removes it cleanly
    { const bool _csp_ok = static_cast<bool>(ToggleSnapPoint(opSnaps, ItemId::Opacity, 50.0) == SnapToggleResult::Removed); CSPPLUS_REQUIRE_MSG(_csp_ok, "ToggleSnapPoint(opSnaps, ItemId::Opacity, 50.0) == SnapToggleResult::Removed"); }
    CSPPLUS_REQUIRE(opSnaps.count == 2);
    CSPPLUS_REQUIRE(opSnaps.values[0] == 25.0 && opSnaps.values[1] == 75.0);
    CSPPLUS_REQUIRE(FindSnapMatch(opSnaps, ItemId::Opacity, 50.0) == -1);

    // Enum4 (AntiAlias) rejects snap toggles
    SnapList aaSnaps{};
    { const bool _csp_ok = static_cast<bool>(ToggleSnapPoint(aaSnaps, ItemId::AntiAlias, 2.0) == SnapToggleResult::Invalid); CSPPLUS_REQUIRE_MSG(_csp_ok, "ToggleSnapPoint(aaSnaps, ItemId::AntiAlias, 2.0) == SnapToggleResult::Invalid"); }
    CSPPLUS_REQUIRE(aaSnaps.count == 0);

    // 2. Magnetic snapping & hover snap-tick hit-testing, closest wins, Shift bypass skips snapping
    const double t25 = ValueToNormalized(ItemId::Opacity, 25.0);
    const double t75 = ValueToNormalized(ItemId::Opacity, 75.0);
    CSPPLUS_REQUIRE(FindHoveredSnapIndex(opSnaps, ItemId::Opacity, t25 + 0.015, 0.04) == 0);
    CSPPLUS_REQUIRE(FindHoveredSnapIndex(opSnaps, ItemId::Opacity, t75 - 0.02, 0.04) == 1);
    CSPPLUS_REQUIRE(FindHoveredSnapIndex(opSnaps, ItemId::Opacity, 0.5, 0.04) == -1);
    CSPPLUS_REQUIRE(FindHoveredSnapIndex(aaSnaps, ItemId::AntiAlias, 0.5, 0.1) == -1);
    bool snapped = false;
    // Near 25% (within tol=0.035) snaps exactly to 25%
    CSPPLUS_REQUIRE(NormalizedToValueWithSnap(ItemId::Opacity, t25 + 0.02, 0.035, opSnaps, false, 0, 0, &snapped) == 25.0);
    CSPPLUS_REQUIRE(snapped);
    // Bypass with Shift does NOT snap
    const double rawNear25 = NormalizedToValueWithSnap(ItemId::Opacity, t25 + 0.02, 0.035, opSnaps, true, 0, 0, &snapped);
    CSPPLUS_REQUIRE(!snapped && rawNear25 != 25.0);
    // Far from both snap points does NOT snap
    CSPPLUS_REQUIRE(NormalizedToValueWithSnap(ItemId::Opacity, 0.5, 0.035, opSnaps, false, 0, 0, &snapped) == 51.0);
    CSPPLUS_REQUIRE(!snapped);
    // Near 75% snaps exactly to 75%
    CSPPLUS_REQUIRE(NormalizedToValueWithSnap(ItemId::Opacity, t75 - 0.015, 0.035, opSnaps, false, 0, 0, &snapped) == 75.0);
    CSPPLUS_REQUIRE(snapped);

    // 3. BrushSize exact 0.1px calibration (e.g. 12.34px canvas drag -> stores 12.3 -> matches immediately -> snaps to exact 12.3!)
    SnapList pxSnaps{};
    CSPPLUS_REQUIRE(SnapSlotIndex(ItemId::BrushSize, 0) == 0);
    CSPPLUS_REQUIRE(SnapSlotIndex(ItemId::BrushSize, 2) == kItemCount);
    { const bool _csp_ok = static_cast<bool>(ToggleSnapPoint(pxSnaps, ItemId::BrushSize, 12.34, 0, kPropBrushSize) == SnapToggleResult::Added); CSPPLUS_REQUIRE_MSG(_csp_ok, "ToggleSnapPoint(pxSnaps, ItemId::BrushSize, 12.34, 0, kPropBrushSize) == SnapToggleResult::Added"); }
    CSPPLUS_REQUIRE(pxSnaps.count == 1 && std::fabs(pxSnaps.values[0] - 12.3) < 1e-6);
    CSPPLUS_REQUIRE(FindSnapMatch(pxSnaps, ItemId::BrushSize, 12.34) == 0);
    const double t123 = ValueToNormalized(ItemId::BrushSize, 12.3, 0, kPropBrushSize);
    const double snappedBrush = NormalizedToValueWithSnap(
        ItemId::BrushSize, t123 + 0.01, 0.035, pxSnaps, false, 0, kPropBrushSize, &snapped);
    CSPPLUS_REQUIRE(snapped && std::fabs(snappedBrush - 12.3) < 1e-6);

    // 4. Capacity cap at kMaxSnapPointsPerSlot (16)
    SnapList fullList{};
    for (size_t i = 0; i < kMaxSnapPointsPerSlot; ++i) {
        { const bool _csp_ok = static_cast<bool>(ToggleSnapPoint(fullList, ItemId::Flow, static_cast<double>(5 + i * 5)) == SnapToggleResult::Added); CSPPLUS_REQUIRE_MSG(_csp_ok, "ToggleSnapPoint(fullList, ItemId::Flow, static_cast<double>(5 + i * 5)) == SnapToggleResult::Added"); }
    }
    CSPPLUS_REQUIRE(fullList.count == kMaxSnapPointsPerSlot);
    { const bool _csp_ok = static_cast<bool>(ToggleSnapPoint(fullList, ItemId::Flow, 99.0) == SnapToggleResult::Full); CSPPLUS_REQUIRE_MSG(_csp_ok, "ToggleSnapPoint(fullList, ItemId::Flow, 99.0) == SnapToggleResult::Full"); }

    // 5. INI serialization & deserialization round-trip + sanitization
    wchar_t iniBuf[256]{};
    ToggleSnapPoint(pxSnaps, ItemId::BrushSize, 50.0, 0, kPropBrushSize);
    FormatSnapListForIni(pxSnaps, 0, iniBuf, _countof(iniBuf));
    CSPPLUS_REQUIRE(std::wstring(iniBuf) == L"12.3,50");
    const SnapList parsedPx = ParseSnapListFromIni(L" 50 , bad, 12.3, 12.3, 99999 ", 0);
    CSPPLUS_REQUIRE(parsedPx.count == 3);
    CSPPLUS_REQUIRE(std::fabs(parsedPx.values[0] - 12.3) < 1e-6);
    CSPPLUS_REQUIRE(std::fabs(parsedPx.values[1] - 50.0) < 1e-6);
    CSPPLUS_REQUIRE(std::fabs(parsedPx.values[2] - 600.0) < 1e-6);

    FormatSnapListForIni(opSnaps, static_cast<size_t>(ItemId::Opacity), iniBuf, _countof(iniBuf));
    CSPPLUS_REQUIRE(std::wstring(iniBuf) == L"25,75");
    const SnapList parsedOp = ParseSnapListFromIni(iniBuf, static_cast<size_t>(ItemId::Opacity));
    CSPPLUS_REQUIRE(parsedOp.count == 2 && parsedOp.values[0] == 25.0 && parsedOp.values[1] == 75.0);
}

static void TestPenTipBrushPreview() {
    auto alphaOf = [](uint32_t bgra) noexcept -> uint8_t {
        return static_cast<uint8_t>((bgra >> 24) & 0xFFu);
    };
    auto rOf = [](uint32_t bgra) noexcept -> uint8_t {
        return static_cast<uint8_t>((bgra >> 16) & 0xFFu);
    };
    auto gOf = [](uint32_t bgra) noexcept -> uint8_t {
        return static_cast<uint8_t>((bgra >> 8) & 0xFFu);
    };
    auto bOf = [](uint32_t bgra) noexcept -> uint8_t {
        return static_cast<uint8_t>(bgra & 0xFFu);
    };

    // 1. Exact 1:1 zoom scaling, exact canvasDpi mm conversion, fixedScreenPx & giant/tiny bounds
    {
        BrushPreviewParams p{};
        p.valid = true;
        p.brushSize = 50.0;
        p.screenPxPerCanvasPx = 2.0; // 200% zoom -> 100px diameter -> rx=ry=50
        const PreviewEllipseGeometry g200 = ComputePreviewEllipseGeometry(p, 640.0f, 1.0f);
        CSPPLUS_REQUIRE(!g200.capped);
        CSPPLUS_REQUIRE(std::fabs(g200.rx - 50.0f) < 1e-4f && std::fabs(g200.ry - 50.0f) < 1e-4f);
        CSPPLUS_REQUIRE((g200.bitmapSize % 2) == 1);

        p.screenPxPerCanvasPx = 0.5; // 50% zoom -> 25px diameter -> rx=ry=12.5
        const PreviewEllipseGeometry g50 = ComputePreviewEllipseGeometry(p, 640.0f, 1.0f);
        CSPPLUS_REQUIRE(std::fabs(g50.rx - 12.5f) < 1e-4f && std::fabs(g50.ry - 12.5f) < 1e-4f);

        // BrushSpecifyByPixel ignores canvas zoom scale
        p.fixedScreenPx = true;
        p.screenPxPerCanvasPx = 3.0;
        const PreviewEllipseGeometry gFixed = ComputePreviewEllipseGeometry(p, 640.0f, 1.0f);
        CSPPLUS_REQUIRE(std::fabs(gFixed.rx - 25.0f) < 1e-4f && std::fabs(gFixed.ry - 25.0f) < 1e-4f);
        p.fixedScreenPx = false;

        // Exact document canvasDpi conversion for mm (25.4 mm at 300 DPI = 300 canvas px -> rx=150)
        p.brushSize = 25.4;
        p.lengthUnit = 2;
        p.canvasDpi = 300.0;
        p.screenPxPerCanvasPx = 1.0;
        const PreviewEllipseGeometry gMm = ComputePreviewEllipseGeometry(p, 640.0f, 1.0f);
        CSPPLUS_REQUIRE(std::fabs(gMm.rx - 150.0f) < 1e-3f && std::fabs(gMm.ry - 150.0f) < 1e-3f);
        p.lengthUnit = 0;

        p.brushSize = 2000.0;
        p.screenPxPerCanvasPx = 2.0;
        const PreviewEllipseGeometry gHuge = ComputePreviewEllipseGeometry(p, 500.0f, 1.0f);
        CSPPLUS_REQUIRE(gHuge.capped && std::fabs(gHuge.rx - 250.0f) < 1e-4f);

        p.brushSize = 0.5;
        p.screenPxPerCanvasPx = 0.5;
        const PreviewEllipseGeometry gTiny = ComputePreviewEllipseGeometry(p, 500.0f, 1.0f);
        CSPPLUS_REQUIRE(!gTiny.capped && gTiny.rx >= 1.0f && gTiny.ry >= 1.0f);
    }

    // 2. Exact CSP ThicknessDirection (Horizontal vs Vertical), non-square material tip aspect & Rotation
    {
        BrushPreviewParams p{};
        p.valid = true;
        p.brushSize = 100.0;
        p.thickness = 50.0;
        p.thicknessVertical = false; // CSP default: horizontal axis scales by thickness/100
        const PreviewEllipseGeometry gHorzThin = ComputePreviewEllipseGeometry(p, 640.0f, 1.0f);
        CSPPLUS_REQUIRE(std::fabs(gHorzThin.rx - 25.0f) < 1e-4f && std::fabs(gHorzThin.ry - 50.0f) < 1e-4f);

        p.thickness = 200.0;
        const PreviewEllipseGeometry gHorzWide = ComputePreviewEllipseGeometry(p, 640.0f, 1.0f);
        CSPPLUS_REQUIRE(std::fabs(gHorzWide.rx - 100.0f) < 1e-4f && std::fabs(gHorzWide.ry - 50.0f) < 1e-4f);

        p.thickness = 50.0;
        p.thicknessVertical = true; // Vertical direction scales Y axis
        const PreviewEllipseGeometry gVertThin = ComputePreviewEllipseGeometry(p, 640.0f, 1.0f);
        CSPPLUS_REQUIRE(std::fabs(gVertThin.rx - 50.0f) < 1e-4f && std::fabs(gVertThin.ry - 25.0f) < 1e-4f);

        // Material tip aspect ratio preservation (100x50 -> drawW=100, drawH=50) & rotated corner extent
        p.thickness = 100.0;
        p.thicknessVertical = false;
        p.tipMaskW = 100;
        p.tipMaskH = 50;
        const PreviewEllipseGeometry gAspect = ComputePreviewEllipseGeometry(p, 640.0f, 1.0f);
        CSPPLUS_REQUIRE(std::fabs(gAspect.rx - 50.0f) < 1e-4f && std::fabs(gAspect.ry - 25.0f) < 1e-4f);
        CSPPLUS_REQUIRE(std::fabs(gAspect.maxRadius - std::hypot(50.0f, 25.0f)) < 1e-3f);

        p.tipMaskW = 0;
        p.tipMaskH = 0;
        p.rotationDeg = 90.0;
        const PreviewEllipseGeometry gRot = ComputePreviewEllipseGeometry(p, 640.0f, 1.0f);
        CSPPLUS_REQUIRE(std::fabs(gRot.ux) < 1e-4f && std::fabs(gRot.uy - 1.0f) < 1e-4f);
        CSPPLUS_REQUIRE(std::fabs(gRot.vx + 1.0f) < 1e-4f && std::fabs(gRot.vy) < 1e-4f);
    }

    // 3. Live drawing color, transparent checkerboard, Hardness feathering, Opacity/Flow, angle cue & premul invariant
    {
        BrushPreviewParams hardP{};
        hardP.valid = true;
        hardP.brushSize = 80.0;
        hardP.hardness = 100.0;
        hardP.opacity = 100.0;
        hardP.flow = 100.0;
        hardP.colorR = 20;
        hardP.colorG = 180;
        hardP.colorB = 240;
        const PreviewEllipseGeometry gHard = ComputePreviewEllipseGeometry(hardP, 640.0f, 1.0f);

        BrushPreviewParams softP = hardP;
        softP.hardness = 10.0;
        const PreviewEllipseGeometry gSoft = ComputePreviewEllipseGeometry(softP, 640.0f, 1.0f);

        BrushPreviewParams lowOpP = hardP;
        lowOpP.opacity = 30.0;
        lowOpP.flow = 50.0;
        const PreviewEllipseGeometry gLowOp = ComputePreviewEllipseGeometry(lowOpP, 640.0f, 1.0f);

        const uint32_t hardCenterPx = EvaluatePreviewPixelPremulBgra(0.0f, 0.0f, gHard, false, 1.0f);
        const uint8_t hardCenter = alphaOf(hardCenterPx);
        const uint8_t hardRim    = alphaOf(EvaluatePreviewPixelPremulBgra(32.0f, 0.0f, gHard, false, 1.0f));
        const uint8_t softCenter = alphaOf(EvaluatePreviewPixelPremulBgra(0.0f, 0.0f, gSoft, false, 1.0f));
        const uint8_t softMid    = alphaOf(EvaluatePreviewPixelPremulBgra(20.0f, 0.0f, gSoft, false, 1.0f));
        const uint8_t softRim    = alphaOf(EvaluatePreviewPixelPremulBgra(32.0f, 0.0f, gSoft, false, 1.0f));
        const uint8_t lowCenter  = alphaOf(EvaluatePreviewPixelPremulBgra(0.0f, 0.0f, gLowOp, false, 1.0f));
        // Center reflects live cyan drawing color (B > G > R)
        CSPPLUS_REQUIRE(bOf(hardCenterPx) > gOf(hardCenterPx) && gOf(hardCenterPx) > rOf(hardCenterPx) * 4);
        CSPPLUS_REQUIRE(hardCenter == hardRim && hardCenter >= 200);
        CSPPLUS_REQUIRE(softCenter == hardCenter);
        CSPPLUS_REQUIRE(softCenter > softMid && softMid > softRim && softRim < 45);
        CSPPLUS_REQUIRE(lowCenter < hardCenter / 2);

        // Transparent drawing target renders neutral alternating checkerboard + visible +2px stroke
        BrushPreviewParams transP = hardP;
        transP.isTransparentColor = true;
        const PreviewEllipseGeometry gTrans = ComputePreviewEllipseGeometry(transP, 640.0f, 1.0f);
        const uint32_t chkA = EvaluatePreviewPixelPremulBgra(1.0f, 1.0f, gTrans, false, 1.0f);
        const uint32_t chkB = EvaluatePreviewPixelPremulBgra(5.0f, 1.0f, gTrans, false, 1.0f);
        CSPPLUS_REQUIRE(rOf(chkA) == gOf(chkA) && gOf(chkA) == bOf(chkA));
        CSPPLUS_REQUIRE(rOf(chkB) == gOf(chkB) && gOf(chkB) == bOf(chkB));
        CSPPLUS_REQUIRE(rOf(chkA) != rOf(chkB));
        const uint32_t transStroke = EvaluatePreviewPixelPremulBgra(42.0f, 0.0f, gTrans, false, 1.0f);
        CSPPLUS_REQUIRE(alphaOf(transStroke) >= 200u && rOf(transStroke) == gOf(transStroke) && gOf(transStroke) == bOf(transStroke));

        // Self-owned live-color outer stroke expanded +2px beyond preview contour (r=40 -> gap at 41, stroke at 42, empty at 44),
        // remaining razor-crisp in live drawing color even when brush opacity/hardness are at minimum!
        BrushPreviewParams faintP = hardP;
        faintP.opacity = 1.0;
        faintP.hardness = 1.0;
        const PreviewEllipseGeometry gFaint = ComputePreviewEllipseGeometry(faintP, 640.0f, 1.0f);
        CSPPLUS_REQUIRE(alphaOf(EvaluatePreviewPixelPremulBgra(40.0f, 0.0f, gFaint, false, 1.0f)) < 20u);
        CSPPLUS_REQUIRE(EvaluatePreviewPixelPremulBgra(41.0f, 0.0f, gHard, false, 1.0f) == 0u);
        const uint32_t hardStrokePx  = EvaluatePreviewPixelPremulBgra(42.0f, 0.0f, gHard, false, 1.0f);
        const uint32_t faintStrokePx = EvaluatePreviewPixelPremulBgra(42.0f, 0.0f, gFaint, false, 1.0f);
        CSPPLUS_REQUIRE(alphaOf(hardStrokePx) >= 220u && bOf(hardStrokePx) > gOf(hardStrokePx) && gOf(hardStrokePx) > rOf(hardStrokePx) * 4);
        CSPPLUS_REQUIRE(alphaOf(faintStrokePx) >= 220u && bOf(faintStrokePx) > gOf(faintStrokePx) && gOf(faintStrokePx) > rOf(faintStrokePx) * 4);
        CSPPLUS_REQUIRE(EvaluatePreviewPixelPremulBgra(44.0f, 0.0f, gHard, false, 1.0f) == 0u);
        CSPPLUS_REQUIRE(EvaluatePreviewPixelPremulBgra(45.5f, 0.0f, gFaint, false, 1.0f) == 0u);

        // Angle cue tick appears outside the +2px stroke only when showAngleCue is enabled
        CSPPLUS_REQUIRE(EvaluatePreviewPixelPremulBgra(46.0f, 0.0f, gHard, false, 1.0f) == 0u);
        CSPPLUS_REQUIRE(alphaOf(EvaluatePreviewPixelPremulBgra(46.0f, 0.0f, gHard, true, 1.0f)) >= 180);

        // Verify strict premultiplied BGRA invariant (b,g,r <= a) over full rendered tile
        const int half = gSoft.bitmapSize / 2;
        for (int py = 0; py < gSoft.bitmapSize; ++py) {
            for (int px = 0; px < gSoft.bitmapSize; ++px) {
                const uint32_t c = EvaluatePreviewPixelPremulBgra(
                    static_cast<float>(px - half), static_cast<float>(py - half), gSoft, true, 1.0f);
                CSPPLUS_REQUIRE(bOf(c) <= alphaOf(c) && gOf(c) <= alphaOf(c) && rOf(c) <= alphaOf(c));
            }
        }
    }

    // 4. Real textured brush tip live-color fill + exact Euclidean +2px expanded live-color outer stroke,
    //    closed interior pinhole exclusion & H-flip mirroring
    {
        // Build an asymmetric 64x64 hollow-ring / crescent material tip:
        // solid ring r in [12..26] on the RIGHT half (x >= 28), completely empty inside the central hole!
        constexpr int kM = 64;
        std::vector<uint8_t> mask(kM * kM, 0u);
        for (int y = 0; y < kM; ++y) {
            for (int x = 0; x < kM; ++x) {
                const float dx = static_cast<float>(x) - 31.5f;
                const float dy = static_cast<float>(y) - 31.5f;
                const float d = std::sqrt(dx * dx + dy * dy);
                if (x >= 28 && d >= 12.0f && d <= 26.0f) {
                    mask[static_cast<size_t>(y) * kM + x] = 255u;
                }
            }
        }

        BrushPreviewParams tp{};
        tp.valid = true;
        tp.brushSize = 64.0;
        tp.opacity = 100.0;
        tp.flow = 100.0;
        tp.tipMaskW = kM;
        tp.tipMaskH = kM;
        tp.colorR = 230;
        tp.colorG = 60;
        tp.colorB = 40;
        const PreviewEllipseGeometry gTex = ComputePreviewEllipseGeometry(tp, 640.0f, 1.0f);
        const int sz = gTex.bitmapSize;
        const int half = sz / 2;
        std::vector<uint32_t> pixels(static_cast<size_t>(sz) * sz, 0u);

        RenderTexturedTipPreviewPremulBgra(
            pixels.data(), sz, gTex, false, mask.data(), kM, kM, 1.0f);

        auto pxAt = [&](int relX, int relY) -> uint32_t {
            return pixels[static_cast<size_t>(half + relY) * sz + (half + relX)];
        };

        // Central hole (0, 0) and far empty left side (-19, 0) remain completely transparent
        CSPPLUS_REQUIRE(alphaOf(pxAt(0, 0)) == 0u);
        CSPPLUS_REQUIRE(alphaOf(pxAt(-19, 0)) == 0u);
        // Solid right-side interior (relX=+19, relY=0) must be tinted with live warm red color (R >> B)
        const uint32_t rightInk = pxAt(19, 0);
        CSPPLUS_REQUIRE(alphaOf(rightInk) >= 200u && rOf(rightInk) > bOf(rightInk) * 3);
        // Outer silhouette ends around relX=+26: 1px gap at +27 is empty, +2px stroke at +28 is crisp live warm red, +31 is empty!
        CSPPLUS_REQUIRE(alphaOf(pxAt(27, 0)) == 0u);
        const uint32_t outerStroke = pxAt(28, 0);
        CSPPLUS_REQUIRE(alphaOf(outerStroke) >= 220u && rOf(outerStroke) > bOf(outerStroke) * 3);
        CSPPLUS_REQUIRE(alphaOf(pxAt(31, 0)) == 0u);

        // Verify strict premultiplied alpha invariant across entire textured bitmap
        for (uint32_t c : pixels) {
            CSPPLUS_REQUIRE(bOf(c) <= alphaOf(c) && gOf(c) <= alphaOf(c) && rOf(c) <= alphaOf(c));
        }

        // Horizontal flip mirrors BOTH interior fill AND +2px outer stroke from +X to -X
        tp.tipFlipH = true;
        const PreviewEllipseGeometry gFlip = ComputePreviewEllipseGeometry(tp, 640.0f, 1.0f);
        RenderTexturedTipPreviewPremulBgra(
            pixels.data(), sz, gFlip, false, mask.data(), kM, kM, 1.0f);
        CSPPLUS_REQUIRE(alphaOf(pxAt(-19, 0)) >= 200u && rOf(pxAt(-19, 0)) > bOf(pxAt(-19, 0)) * 3);
        CSPPLUS_REQUIRE(alphaOf(pxAt(-28, 0)) >= 220u && rOf(pxAt(-28, 0)) > bOf(pxAt(-28, 0)) * 3);
        CSPPLUS_REQUIRE(alphaOf(pxAt(19, 0)) == 0u);
        CSPPLUS_REQUIRE(alphaOf(pxAt(28, 0)) == 0u);

        // Closed interior grain void inside a solid textured tip must NOT receive a spurious inner stroke,
        // while the exterior +2px perimeter receives the full live-color stroke!
        std::vector<uint8_t> hollowBox(kM * kM, 0u);
        for (int y = 12; y < 52; ++y) {
            for (int x = 12; x < 52; ++x) {
                if (x >= 26 && x < 38 && y >= 26 && y < 38) continue; // enclosed 12x12 interior void
                hollowBox[static_cast<size_t>(y) * kM + x] = 255u;
            }
        }
        tp.tipFlipH = false;
        const PreviewEllipseGeometry gBox = ComputePreviewEllipseGeometry(tp, 640.0f, 1.0f);
        std::vector<uint32_t> boxPx(static_cast<size_t>(gBox.bitmapSize) * gBox.bitmapSize, 0u);
        RenderTexturedTipPreviewPremulBgra(
            boxPx.data(), gBox.bitmapSize, gBox, false, hollowBox.data(), kM, kM, 1.0f);
        const int bHalf = gBox.bitmapSize / 2;
        auto boxAt = [&](int rx, int ry) -> uint32_t {
            return boxPx[static_cast<size_t>(bHalf + ry) * gBox.bitmapSize + (bHalf + rx)];
        };
        // Enclosed interior hole (including 2px inside the inner wall!) must stay 100% transparent
        for (int ry = -5; ry <= 5; ++ry) {
            for (int rx = -5; rx <= 5; ++rx) {
                CSPPLUS_REQUIRE(alphaOf(boxAt(rx, ry)) == 0u);
            }
        }
        // Exterior +2px perimeter around the 40x40 box (edges at +-20 -> stroke at +-22) is crisp live red
        for (const auto& pt : std::array<std::pair<int, int>, 4>{{ {22, 0}, {-22, 0}, {0, 22}, {0, -22} }}) {
            const uint32_t sc = boxAt(pt.first, pt.second);
            CSPPLUS_REQUIRE(alphaOf(sc) >= 220u && rOf(sc) > bOf(sc) * 3);
        }
        for (uint32_t c : boxPx) {
            CSPPLUS_REQUIRE(bOf(c) <= alphaOf(c) && gOf(c) <= alphaOf(c) && rOf(c) <= alphaOf(c));
        }
    }
}

int main() {
    TestUpperRightPlacement();
    TestSliderValueMapping();
    TestWheelAndFormatting();
    TestSessionDragLatchStateMachine();
    TestConfigSanitize();
    TestTriggerModifiersAndShortcutSticky();
    TestSnapCalibrationPoints();
    TestPenTipBrushPreview();
    puts("PASS brush_size_hud_tests: placement/flip/clamp, log+piecewise+linear+enum mapping, wheel/format, drag-latch, trigger-mods/shortcut-sticky, config, snap points & pen-tip preview");
    return 0;
}
