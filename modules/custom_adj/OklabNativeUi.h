#pragma once
/*
 * OklabNativeUi.h — Pure Native Win32 + Direct2D Layout, Interaction & Rendering API
 *
 * Pure Win32 + Direct2D native UI with zero third-party GUI dependencies. Exposes deterministic DPI layout math,
 * interaction state machines, and Direct2D offscreen/onscreen renderers so
 * OklabAdjustments.cpp and oklab_native_dialog_tests share one source of truth.
 */

#include "CspPlusCoreApi.h"
#include "OklabCurvesMath.h"
#include "OklabHueSatMath.h"

#include <array>
#include <cstdint>
#include <vector>

namespace OklabNativeUi
{
inline constexpr size_t kHistBins = 64;

inline int ScaleDpi(int logicalPx, UINT dpi) noexcept
{
    const UINT safeDpi = (dpi >= 48u && dpi <= 480u) ? dpi : 96u;
    return ::MulDiv(logicalPx, static_cast<int>(safeDpi), 96);
}

inline int RectWidth(const RECT& r) noexcept { return r.right - r.left; }
inline int RectHeight(const RECT& r) noexcept { return r.bottom - r.top; }

inline bool RectsOverlap(const RECT& a, const RECT& b) noexcept
{
    return a.left < b.right && a.right > b.left && a.top < b.bottom && a.bottom > b.top;
}

inline bool RectInsideClient(const RECT& r, int clientW, int clientH) noexcept
{
    return r.left >= 0 && r.top >= 0 && r.right <= clientW && r.bottom <= clientH &&
        r.right > r.left && r.bottom > r.top;
}

// ============================================================================
// 1. DPI-Aware Layout Geometry (100% / 125% / 150% / 200% DPI deterministic)
// ============================================================================

struct CurvesDialogLayout
{
    UINT dpi = 96;
    UINT effectiveDpi = 96;
    int maxClientWidth = 0;
    int maxClientHeight = 0;
    int clientWidth = 0;
    int clientHeight = 0;
    int viewportWidth = 0;
    int viewportHeight = 0;
    int fontHeightPx = 0;
    int smallFontHeightPx = 0;
    bool compactApplied = false;
    bool narrowReflowApplied = false;
    bool hScrollRequired = false;
    bool vScrollRequired = false;
    bool scrollRequired = false;

    RECT lblChannel{};
    std::array<RECT, OklabCurvesMath::kChannelCount> btnChannels{};
    RECT graph{};
    RECT lblInput{};
    RECT editInput{};
    RECT lblOutput{};
    RECT editOutput{};
    RECT btnRemove{};
    RECT chkPreview{};
    RECT lblStatus{};
    RECT btnReset{};
    RECT btnCancel{};
    RECT btnApply{};

    std::vector<RECT> AllControlRects() const
    {
        std::vector<RECT> out;
        out.reserve(16);
        out.push_back(lblChannel);
        for (const auto& r : btnChannels) out.push_back(r);
        out.push_back(graph);
        out.push_back(lblInput);
        out.push_back(editInput);
        out.push_back(lblOutput);
        out.push_back(editOutput);
        out.push_back(btnRemove);
        out.push_back(chkPreview);
        out.push_back(lblStatus);
        out.push_back(btnReset);
        out.push_back(btnCancel);
        out.push_back(btnApply);
        return out;
    }

    bool ValidateGeometry() const
    {
        if (clientWidth <= 0 || clientHeight <= 0)
            return false;
        const auto rects = AllControlRects();
        for (size_t i = 0; i < rects.size(); ++i)
        {
            if (!RectInsideClient(rects[i], clientWidth, clientHeight))
                return false;
            for (size_t j = i + 1; j < rects.size(); ++j)
            {
                if (RectsOverlap(rects[i], rects[j]))
                    return false;
            }
        }
        return true;
    }
};

struct HueSatDialogLayout
{
    UINT dpi = 96;
    UINT effectiveDpi = 96;
    int maxClientWidth = 0;
    int maxClientHeight = 0;
    int clientWidth = 0;
    int clientHeight = 0;
    int viewportWidth = 0;
    int viewportHeight = 0;
    int fontHeightPx = 0;
    int smallFontHeightPx = 0;
    bool compactApplied = false;
    bool narrowReflowApplied = false;
    bool hScrollRequired = false;
    bool vScrollRequired = false;
    bool scrollRequired = false;

    std::array<RECT, OklabHueSatMath::kBandCount> btnBands{};
    std::array<RECT, 3> lblSliders{};
    std::array<RECT, 3> sliders{};
    std::array<RECT, 3> editSliders{};
    std::array<RECT, 3> btnPickers{};
    RECT chkColorize{};
    RECT lblStatus{};
    RECT rangeCanvas{};
    RECT lblRangeHelp{};
    RECT chkPreview{};
    RECT btnReset{};
    RECT btnCancel{};
    RECT btnApply{};

    std::vector<RECT> AllControlRects() const
    {
        std::vector<RECT> out;
        out.reserve(26);
        for (const auto& r : btnBands) out.push_back(r);
        for (size_t i = 0; i < 3; ++i)
        {
            out.push_back(lblSliders[i]);
            out.push_back(sliders[i]);
            out.push_back(editSliders[i]);
        }
        for (const auto& r : btnPickers) out.push_back(r);
        out.push_back(chkColorize);
        out.push_back(lblStatus);
        out.push_back(rangeCanvas);
        out.push_back(lblRangeHelp);
        out.push_back(chkPreview);
        out.push_back(btnReset);
        out.push_back(btnCancel);
        out.push_back(btnApply);
        return out;
    }

    bool ValidateGeometry() const
    {
        if (clientWidth <= 0 || clientHeight <= 0)
            return false;
        const auto rects = AllControlRects();
        for (size_t i = 0; i < rects.size(); ++i)
        {
            if (!RectInsideClient(rects[i], clientWidth, clientHeight))
                return false;
            for (size_t j = i + 1; j < rects.size(); ++j)
            {
                if (RectsOverlap(rects[i], rects[j]))
                    return false;
            }
        }
        return true;
    }
};

namespace detail
{
inline CurvesDialogLayout BuildCurvesDialogLayoutCore(UINT requestedDpi, UINT layoutDpi,
    int overrideGraphSide, bool compactSpacing) noexcept
{
    CurvesDialogLayout l{};
    l.dpi = (requestedDpi >= 48u && requestedDpi <= 480u) ? requestedDpi : 96u;
    l.effectiveDpi = (layoutDpi >= 48u && layoutDpi <= 480u) ? layoutDpi : l.dpi;
    const auto S = [&](int px) noexcept { return ScaleDpi(px, l.effectiveDpi); };

    l.fontHeightPx = S(14);
    l.smallFontHeightPx = S(12);
    l.clientWidth = S(480);

    const int padX = S(compactSpacing ? 12 : 16);
    const int padY = S(compactSpacing ? 10 : 14);
    const int contentW = l.clientWidth - 2 * padX;
    const int contentRight = padX + contentW;
    const int gapY = S(compactSpacing ? 6 : 10);
    const int gapX = S(6);

    int y = padY;

    // Row 1: Channel label + 4 channel toggle buttons
    const int row1H = S(compactSpacing ? 28 : 30);
    const int chLblW = S(62);
    l.lblChannel = {padX, y, padX + chLblW, y + row1H};
    const int chStart = l.lblChannel.right + gapX;
    const int chAvail = contentRight - chStart;
    constexpr int chCount = static_cast<int>(OklabCurvesMath::kChannelCount);
    const int totalChGap = (chCount - 1) * gapX;
    const int baseBtnW = (chAvail - totalChGap) / chCount;
    int curX = chStart;
    for (int i = 0; i < chCount; ++i)
    {
        const int right = (i + 1 == chCount) ? contentRight : (curX + baseBtnW);
        l.btnChannels[static_cast<size_t>(i)] = {curX, y, right, y + row1H};
        curX = right + gapX;
    }
    y += row1H + gapY;

    // Row 2: Square 1:1 Direct2D curve graph canvas
    const int nominalGraph = S(360);
    const int graphSide = (overrideGraphSide > 0)
        ? (std::min)(overrideGraphSide, contentW)
        : (std::min)(nominalGraph, contentW);
    const int graphX = (l.clientWidth - graphSide) / 2;
    l.graph = {graphX, y, graphX + graphSide, y + graphSide};
    y += graphSide + gapY;

    // Row 3: Input / Output numeric fields + Remove Point button
    const int row3H = S(compactSpacing ? 26 : 28);
    const int ioLblW = S(46);
    const int ioEditW = S(68);
    const int removeW = S(104);
    l.lblInput = {padX, y, padX + ioLblW, y + row3H};
    l.editInput = {l.lblInput.right + S(4), y + S(1), l.lblInput.right + S(4) + ioEditW, y + row3H - S(1)};
    l.lblOutput = {l.editInput.right + S(12), y, l.editInput.right + S(12) + ioLblW, y + row3H};
    l.editOutput = {l.lblOutput.right + S(4), y + S(1), l.lblOutput.right + S(4) + ioEditW, y + row3H - S(1)};
    l.btnRemove = {contentRight - removeW, y, contentRight, y + row3H};
    y += row3H + gapY;

    // Row 4: Preview checkbox + point-count status
    const int row4H = S(compactSpacing ? 22 : 24);
    const int prevW = S(160);
    const int statW = S(120);
    l.chkPreview = {padX, y, padX + prevW, y + row4H};
    l.lblStatus = {contentRight - statW, y, contentRight, y + row4H};
    y += row4H + S(compactSpacing ? 8 : 12);

    // Row 5: Reset / Cancel / OK
    const int row5H = S(compactSpacing ? 28 : 30);
    const int resetW = S(108);
    const int actionW = S(96);
    const int actionGap = S(8);
    l.btnReset = {padX, y, padX + resetW, y + row5H};
    l.btnApply = {contentRight - actionW, y, contentRight, y + row5H};
    l.btnCancel = {l.btnApply.left - actionGap - actionW, y, l.btnApply.left - actionGap, y + row5H};
    y += row5H + padY;

    l.clientHeight = y;
    l.viewportWidth = l.clientWidth;
    l.viewportHeight = y;
    return l;
}

inline CurvesDialogLayout BuildCurvesNarrowLayoutCore(UINT requestedDpi, UINT layoutDpi,
    int targetClientWidth, int overrideGraphSide) noexcept
{
    CurvesDialogLayout l{};
    l.dpi = (requestedDpi >= 48u && requestedDpi <= 480u) ? requestedDpi : 96u;
    l.effectiveDpi = (layoutDpi >= 48u && layoutDpi <= 480u) ? layoutDpi : l.dpi;
    l.clientWidth = (std::max)(240, targetClientWidth);
    l.fontHeightPx = (std::clamp)(ScaleDpi(13, l.effectiveDpi), 11, 14);
    l.smallFontHeightPx = (std::clamp)(ScaleDpi(11, l.effectiveDpi), 10, 12);
    l.compactApplied = true;
    l.narrowReflowApplied = true;

    const int padX = 8;
    const int padY = 8;
    const int contentW = l.clientWidth - 2 * padX;
    const int contentRight = padX + contentW;
    const int gapX = 4;
    const int gapY = 5;

    int y = padY;

    // Row 1a: Channel label on its own full-width header line
    const int lblH = 18;
    l.lblChannel = {padX, y, contentRight, y + lblH};
    y += lblH + 3;

    // Row 1b: 4 equal channel buttons across full narrow width
    const int chRowH = 24;
    constexpr int chCount = static_cast<int>(OklabCurvesMath::kChannelCount);
    const int baseChW = (contentW - (chCount - 1) * gapX) / chCount;
    int curX = padX;
    for (int i = 0; i < chCount; ++i)
    {
        const int right = (i + 1 == chCount) ? contentRight : (curX + baseChW);
        l.btnChannels[static_cast<size_t>(i)] = {curX, y, right, y + chRowH};
        curX = right + gapX;
    }
    y += chRowH + gapY;

    // Row 2: Centered 1:1 square curve graph
    const int defaultGraph = (std::min)(contentW, 240);
    const int graphSide = (overrideGraphSide > 0)
        ? (std::min)(overrideGraphSide, contentW)
        : defaultGraph;
    const int graphX = (l.clientWidth - graphSide) / 2;
    l.graph = {graphX, y, graphX + graphSide, y + graphSide};
    y += graphSide + gapY;

    // Row 3a: Input & Output numeric pairs cleanly split into 2 halves
    const int ioRowH = 24;
    const int midGap = 8;
    const int halfW = (contentW - midGap) / 2;
    const int ioLblW = (std::clamp)(halfW * 38 / 100, 32, 42);
    const int ioEditW = (std::max)(36, halfW - ioLblW - 4);
    l.lblInput = {padX, y, padX + ioLblW, y + ioRowH};
    l.editInput = {l.lblInput.right + 4, y + 1, l.lblInput.right + 4 + ioEditW, y + ioRowH - 1};
    const int outX = padX + halfW + midGap;
    l.lblOutput = {outX, y, outX + ioLblW, y + ioRowH};
    l.editOutput = {l.lblOutput.right + 4, y + 1, contentRight, y + ioRowH - 1};
    y += ioRowH + gapY;

    // Row 3b: Remove Point button + point-count status
    const int remRowH = 24;
    const int remW = (contentW * 56) / 100;
    l.btnRemove = {padX, y, padX + remW, y + remRowH};
    l.lblStatus = {l.btnRemove.right + 6, y, contentRight, y + remRowH};
    y += remRowH + gapY;

    // Row 4: Preview checkbox
    const int prevH = 20;
    l.chkPreview = {padX, y, contentRight, y + prevH};
    y += prevH + gapY;

    // Row 5: Reset / Cancel / OK proportionally fitted across narrow contentW
    const int actRowH = 26;
    const int actGap = 4;
    const int resetW = ((contentW - 2 * actGap) * 38) / 100;
    const int actW = (contentW - 2 * actGap - resetW) / 2;
    l.btnReset = {padX, y, padX + resetW, y + actRowH};
    l.btnCancel = {l.btnReset.right + actGap, y, l.btnReset.right + actGap + actW, y + actRowH};
    l.btnApply = {l.btnCancel.right + actGap, y, contentRight, y + actRowH};
    y += actRowH + padY;

    l.clientHeight = y;
    l.viewportWidth = l.clientWidth;
    l.viewportHeight = y;
    return l;
}

inline HueSatDialogLayout BuildHueSatDialogLayoutCore(UINT requestedDpi, UINT layoutDpi,
    int overrideRangeH, bool compactSpacing) noexcept
{
    HueSatDialogLayout l{};
    l.dpi = (requestedDpi >= 48u && requestedDpi <= 480u) ? requestedDpi : 96u;
    l.effectiveDpi = (layoutDpi >= 48u && layoutDpi <= 480u) ? layoutDpi : l.dpi;
    const auto S = [&](int px) noexcept { return ScaleDpi(px, l.effectiveDpi); };

    l.fontHeightPx = S(14);
    l.smallFontHeightPx = S(12);
    l.clientWidth = S(560);

    const int padX = S(compactSpacing ? 12 : 16);
    const int padY = S(compactSpacing ? 10 : 14);
    const int contentW = l.clientWidth - 2 * padX;
    const int contentRight = padX + contentW;
    const int gapY = S(compactSpacing ? 5 : 8);

    int y = padY;

    // Row 1: 7 band buttons
    const int bandH = S(compactSpacing ? 27 : 30);
    const int bandGap = S(5);
    constexpr int bandCount = static_cast<int>(OklabHueSatMath::kBandCount);
    const int baseBandW = (contentW - (bandCount - 1) * bandGap) / bandCount;
    int curX = padX;
    for (int i = 0; i < bandCount; ++i)
    {
        const int right = (i + 1 == bandCount) ? contentRight : (curX + baseBandW);
        l.btnBands[static_cast<size_t>(i)] = {curX, y, right, y + bandH};
        curX = right + bandGap;
    }
    y += bandH + S(compactSpacing ? 6 : 10);

    // Rows 2..4: Hue / Saturation / Lightness sliders
    const int sliderRowH = S(compactSpacing ? 26 : 30);
    const int lblW = S(78);
    const int editW = S(62);
    const int slGap = S(8);
    for (size_t i = 0; i < 3; ++i)
    {
        l.lblSliders[i] = {padX, y, padX + lblW, y + sliderRowH};
        l.editSliders[i] = {contentRight - editW, y + S(2), contentRight, y + sliderRowH - S(2)};
        l.sliders[i] = {l.lblSliders[i].right + slGap, y, l.editSliders[i].left - slGap, y + sliderRowH};
        y += sliderRowH + gapY;
    }

    // Row 5: 3 eyedropper buttons + Colorize checkbox + Status label
    const int pickH = S(compactSpacing ? 26 : 30);
    const int pickW = S(34);
    const int pickGap = S(6);
    curX = padX;
    for (size_t i = 0; i < 3; ++i)
    {
        l.btnPickers[i] = {curX, y, curX + pickW, y + pickH};
        curX += pickW + pickGap;
    }
    const int colorizeX = curX + S(8);
    const int colorizeW = S(110);
    l.chkColorize = {colorizeX, y + S(2), colorizeX + colorizeW, y + pickH - S(2)};
    l.lblStatus = {l.chkColorize.right + S(8), y + S(2), contentRight, y + pickH - S(2)};
    y += pickH + gapY;

    // Row 6: D2D Hue Range Spectrum Control
    const int rangeH = (overrideRangeH > 0) ? overrideRangeH : S(76);
    l.rangeCanvas = {padX, y, contentRight, y + rangeH};
    y += rangeH + S(compactSpacing ? 4 : 6);

    // Row 7: Range help hint
    const int helpH = S(compactSpacing ? 18 : 20);
    l.lblRangeHelp = {padX, y, contentRight, y + helpH};
    y += helpH + gapY;

    // Row 8: Preview checkbox
    const int prevH = S(compactSpacing ? 22 : 24);
    l.chkPreview = {padX, y, padX + S(160), y + prevH};
    y += prevH + S(compactSpacing ? 8 : 12);

    // Row 9: Reset / Cancel / OK
    const int btnH = S(compactSpacing ? 27 : 30);
    const int resetW = S(112);
    const int actionW = S(96);
    const int actionGap = S(8);
    l.btnReset = {padX, y, padX + resetW, y + btnH};
    l.btnApply = {contentRight - actionW, y, contentRight, y + btnH};
    l.btnCancel = {l.btnApply.left - actionGap - actionW, y, l.btnApply.left - actionGap, y + btnH};
    y += btnH + padY;

    l.clientHeight = y;
    l.viewportWidth = l.clientWidth;
    l.viewportHeight = y;
    return l;
}

inline HueSatDialogLayout BuildHueSatNarrowLayoutCore(UINT requestedDpi, UINT layoutDpi,
    int targetClientWidth, int overrideRangeH) noexcept
{
    HueSatDialogLayout l{};
    l.dpi = (requestedDpi >= 48u && requestedDpi <= 480u) ? requestedDpi : 96u;
    l.effectiveDpi = (layoutDpi >= 48u && layoutDpi <= 480u) ? layoutDpi : l.dpi;
    l.clientWidth = (std::max)(240, targetClientWidth);
    l.fontHeightPx = (std::clamp)(ScaleDpi(13, l.effectiveDpi), 11, 14);
    l.smallFontHeightPx = (std::clamp)(ScaleDpi(11, l.effectiveDpi), 10, 12);
    l.compactApplied = true;
    l.narrowReflowApplied = true;

    const int padX = 8;
    const int padY = 8;
    const int contentW = l.clientWidth - 2 * padX;
    const int contentRight = padX + contentW;
    const int gapX = 4;
    const int gapY = 5;

    int y = padY;

    // Row 1a + 1b: 7 color bands reflowed into 4 + 3 legible buttons
    const int bandH = 24;
    {
        const int w4 = (contentW - 3 * gapX) / 4;
        int curX = padX;
        for (int i = 0; i < 4; ++i)
        {
            const int right = (i == 3) ? contentRight : (curX + w4);
            l.btnBands[static_cast<size_t>(i)] = {curX, y, right, y + bandH};
            curX = right + gapX;
        }
        y += bandH + 4;

        const int w3 = (contentW - 2 * gapX) / 3;
        curX = padX;
        for (int i = 0; i < 3; ++i)
        {
            const int right = (i == 2) ? contentRight : (curX + w3);
            l.btnBands[static_cast<size_t>(4 + i)] = {curX, y, right, y + bandH};
            curX = right + gapX;
        }
        y += bandH + gapY;
    }

    // Rows 2..4: Hue / Saturation / Lightness sliders
    const int sliderRowH = 24;
    const int lblW = (std::clamp)(contentW * 20 / 100, 44, 62);
    const int editW = (std::clamp)(contentW * 18 / 100, 42, 54);
    for (size_t i = 0; i < 3; ++i)
    {
        l.lblSliders[i] = {padX, y, padX + lblW, y + sliderRowH};
        l.editSliders[i] = {contentRight - editW, y + 1, contentRight, y + sliderRowH - 1};
        l.sliders[i] = {l.lblSliders[i].right + gapX, y, l.editSliders[i].left - gapX, y + sliderRowH};
        y += sliderRowH + gapY;
    }

    // Row 5a: 3 eyedroppers + Colorize checkbox
    const int pickH = 24;
    const int pickW = 26;
    int curX = padX;
    for (size_t i = 0; i < 3; ++i)
    {
        l.btnPickers[i] = {curX, y, curX + pickW, y + pickH};
        curX += pickW + gapX;
    }
    l.chkColorize = {curX + 4, y + 1, contentRight, y + pickH - 1};
    y += pickH + 4;

    // Row 5b: Status label on dedicated full-width line
    const int statH = 16;
    l.lblStatus = {padX, y, contentRight, y + statH};
    y += statH + gapY;

    // Row 6: D2D Hue Range Spectrum Control
    const int rangeH = (overrideRangeH > 0) ? overrideRangeH : 60;
    l.rangeCanvas = {padX, y, contentRight, y + rangeH};
    y += rangeH + 4;

    // Row 7: Range help hint
    const int helpH = 16;
    l.lblRangeHelp = {padX, y, contentRight, y + helpH};
    y += helpH + gapY;

    // Row 8: Preview checkbox
    const int prevH = 20;
    l.chkPreview = {padX, y, contentRight, y + prevH};
    y += prevH + gapY;

    // Row 9: Reset / Cancel / OK proportionally fitted across narrow contentW
    const int btnH = 26;
    const int actGap = 4;
    const int resetW = ((contentW - 2 * actGap) * 38) / 100;
    const int actW = (contentW - 2 * actGap - resetW) / 2;
    l.btnReset = {padX, y, padX + resetW, y + btnH};
    l.btnCancel = {l.btnReset.right + actGap, y, l.btnReset.right + actGap + actW, y + btnH};
    l.btnApply = {l.btnCancel.right + actGap, y, contentRight, y + btnH};
    y += btnH + padY;

    l.clientHeight = y;
    l.viewportWidth = l.clientWidth;
    l.viewportHeight = y;
    return l;
}
} // namespace detail

inline CurvesDialogLayout ComputeCurvesDialogLayout(UINT dpi,
    int maxClientWidth = 0, int maxClientHeight = 0) noexcept
{
    const UINT safeDpi = (dpi >= 48u && dpi <= 480u) ? dpi : 96u;
    CurvesDialogLayout nominal = detail::BuildCurvesDialogLayoutCore(safeDpi, safeDpi, 0, false);
    nominal.maxClientWidth = maxClientWidth;
    nominal.maxClientHeight = maxClientHeight;

    const bool fitsW = (maxClientWidth <= 0 || nominal.clientWidth <= maxClientWidth);
    const bool fitsH = (maxClientHeight <= 0 || nominal.clientHeight <= maxClientHeight);
    if (fitsW && fitsH)
        return nominal;

    // Tier 1A: Keep requested DPI fonts/rows, compact vertical spacing, shrink 1:1 square graph
    if (fitsW && maxClientHeight > 0)
    {
        const CurvesDialogLayout probe = detail::BuildCurvesDialogLayoutCore(safeDpi, safeDpi, 1, true);
        const int chromeH = probe.clientHeight - 1;
        const int availGraph = maxClientHeight - chromeH;
        const int minGraph = (std::max)(140, ScaleDpi(160, safeDpi));
        const int maxGraph = ScaleDpi(360, safeDpi);
        if (availGraph >= minGraph)
        {
            const int chosenGraph = (std::min)(maxGraph, availGraph);
            CurvesDialogLayout adapted = detail::BuildCurvesDialogLayoutCore(safeDpi, safeDpi, chosenGraph, true);
            adapted.maxClientWidth = maxClientWidth;
            adapted.maxClientHeight = maxClientHeight;
            adapted.compactApplied = true;
            adapted.scrollRequired = false;
            adapted.viewportHeight = adapted.clientHeight;
            if (adapted.ValidateGeometry() && adapted.clientHeight <= maxClientHeight)
                return adapted;
        }
    }

    // Tier 1B: Gently scale effective DPI down to [72..safeDpi] with compact spacing + 1:1 square graph
    constexpr UINT kMinEffectiveDpi = 72u;
    const UINT startDpi = (safeDpi > kMinEffectiveDpi) ? safeDpi : kMinEffectiveDpi;
    for (UINT eff = startDpi; eff >= kMinEffectiveDpi; eff = (eff >= kMinEffectiveDpi + 2u) ? (eff - 2u) : 0u)
    {
        const CurvesDialogLayout probe = detail::BuildCurvesDialogLayoutCore(safeDpi, eff, 1, true);
        if (maxClientWidth > 0 && probe.clientWidth > maxClientWidth)
        {
            if (eff == kMinEffectiveDpi) break;
            continue;
        }
        const int chromeH = probe.clientHeight - 1;
        const int minGraph = (std::max)(120, ScaleDpi(150, eff));
        const int maxGraph = ScaleDpi(360, eff);
        const int availGraph = (maxClientHeight > 0) ? (maxClientHeight - chromeH) : maxGraph;
        if (availGraph >= minGraph)
        {
            const int chosenGraph = (std::min)(maxGraph, availGraph);
            CurvesDialogLayout adapted = detail::BuildCurvesDialogLayoutCore(safeDpi, eff, chosenGraph, true);
            adapted.maxClientWidth = maxClientWidth;
            adapted.maxClientHeight = maxClientHeight;
            adapted.compactApplied = true;
            adapted.scrollRequired = false;
            adapted.viewportHeight = adapted.clientHeight;
            if (adapted.ValidateGeometry() &&
                (maxClientWidth <= 0 || adapted.clientWidth <= maxClientWidth) &&
                (maxClientHeight <= 0 || adapted.clientHeight <= maxClientHeight))
                return adapted;
        }
        if (eff == kMinEffectiveDpi) break;
    }

    // Tier 1C: Narrow multi-row reflow for tight widths (e.g., maxClientWidth = 240..359)
    // Keeps clientWidth strictly <= maxClientWidth down to kMinNarrowWidth (240px) with 0 overlap.
    constexpr int kMinNarrowWidth = 240;
    if (maxClientWidth > 0 && maxClientWidth < ScaleDpi(480, kMinEffectiveDpi))
    {
        const int targetW = (std::max)(kMinNarrowWidth, maxClientWidth);
        const CurvesDialogLayout probe = detail::BuildCurvesNarrowLayoutCore(safeDpi, kMinEffectiveDpi, targetW, 1);
        const int chromeH = probe.clientHeight - 1;
        const int maxGraph = (std::min)(targetW - 16, 240);
        const int minGraph = 120;
        const int availGraph = (maxClientHeight > 0) ? (maxClientHeight - chromeH) : maxGraph;
        const int chosenGraph = (availGraph >= minGraph) ? (std::min)(maxGraph, availGraph) : minGraph;
        CurvesDialogLayout narrow = detail::BuildCurvesNarrowLayoutCore(safeDpi, kMinEffectiveDpi, targetW, chosenGraph);
        narrow.maxClientWidth = maxClientWidth;
        narrow.maxClientHeight = maxClientHeight;
        narrow.hScrollRequired = (narrow.clientWidth > maxClientWidth);
        narrow.vScrollRequired = (maxClientHeight > 0 && narrow.clientHeight > maxClientHeight);
        narrow.scrollRequired = narrow.hScrollRequired || narrow.vScrollRequired;
        narrow.viewportWidth = (std::min)(narrow.clientWidth, maxClientWidth);
        narrow.viewportHeight = (maxClientHeight > 0)
            ? (std::min)(narrow.clientHeight, maxClientHeight)
            : narrow.clientHeight;
        return narrow;
    }

    // Tier 2: Ultra-constrained viewport (< minimum legible height) -> minimum legible layout + scroll
    CurvesDialogLayout floorLayout = detail::BuildCurvesDialogLayoutCore(
        safeDpi, (std::min)(safeDpi, kMinEffectiveDpi), 120, true);
    floorLayout.maxClientWidth = maxClientWidth;
    floorLayout.maxClientHeight = maxClientHeight;
    floorLayout.compactApplied = true;
    floorLayout.hScrollRequired = (maxClientWidth > 0 && floorLayout.clientWidth > maxClientWidth);
    floorLayout.vScrollRequired = (maxClientHeight > 0 && floorLayout.clientHeight > maxClientHeight);
    floorLayout.scrollRequired = floorLayout.hScrollRequired || floorLayout.vScrollRequired;
    floorLayout.viewportWidth = (maxClientWidth > 0)
        ? (std::min)(floorLayout.clientWidth, maxClientWidth)
        : floorLayout.clientWidth;
    floorLayout.viewportHeight = (maxClientHeight > 0)
        ? (std::min)(floorLayout.clientHeight, maxClientHeight)
        : floorLayout.clientHeight;
    return floorLayout;
}

inline HueSatDialogLayout ComputeHueSatDialogLayout(UINT dpi,
    int maxClientWidth = 0, int maxClientHeight = 0) noexcept
{
    const UINT safeDpi = (dpi >= 48u && dpi <= 480u) ? dpi : 96u;
    HueSatDialogLayout nominal = detail::BuildHueSatDialogLayoutCore(safeDpi, safeDpi, 0, false);
    nominal.maxClientWidth = maxClientWidth;
    nominal.maxClientHeight = maxClientHeight;

    const bool fitsW = (maxClientWidth <= 0 || nominal.clientWidth <= maxClientWidth);
    const bool fitsH = (maxClientHeight <= 0 || nominal.clientHeight <= maxClientHeight);
    if (fitsW && fitsH)
        return nominal;

    // Tier 1A: Keep requested DPI fonts/rows, compact vertical spacing, slightly shrink range bar
    if (fitsW && maxClientHeight > 0)
    {
        const HueSatDialogLayout probe = detail::BuildHueSatDialogLayoutCore(safeDpi, safeDpi, 1, true);
        const int chromeH = probe.clientHeight - 1;
        const int availRange = maxClientHeight - chromeH;
        const int minRange = (std::max)(44, ScaleDpi(52, safeDpi));
        const int maxRange = ScaleDpi(76, safeDpi);
        if (availRange >= minRange)
        {
            const int chosenRange = (std::min)(maxRange, availRange);
            HueSatDialogLayout adapted = detail::BuildHueSatDialogLayoutCore(safeDpi, safeDpi, chosenRange, true);
            adapted.maxClientWidth = maxClientWidth;
            adapted.maxClientHeight = maxClientHeight;
            adapted.compactApplied = true;
            adapted.scrollRequired = false;
            adapted.viewportHeight = adapted.clientHeight;
            if (adapted.ValidateGeometry() && adapted.clientHeight <= maxClientHeight)
                return adapted;
        }
    }

    // Tier 1B: Gently scale effective DPI down to [72..safeDpi] with compact spacing
    constexpr UINT kMinEffectiveDpi = 72u;
    const UINT startDpi = (safeDpi > kMinEffectiveDpi) ? safeDpi : kMinEffectiveDpi;
    for (UINT eff = startDpi; eff >= kMinEffectiveDpi; eff = (eff >= kMinEffectiveDpi + 2u) ? (eff - 2u) : 0u)
    {
        const HueSatDialogLayout probe = detail::BuildHueSatDialogLayoutCore(safeDpi, eff, 1, true);
        if (maxClientWidth > 0 && probe.clientWidth > maxClientWidth)
        {
            if (eff == kMinEffectiveDpi) break;
            continue;
        }
        const int chromeH = probe.clientHeight - 1;
        const int minRange = (std::max)(40, ScaleDpi(48, eff));
        const int maxRange = ScaleDpi(76, eff);
        const int availRange = (maxClientHeight > 0) ? (maxClientHeight - chromeH) : maxRange;
        if (availRange >= minRange)
        {
            const int chosenRange = (std::min)(maxRange, availRange);
            HueSatDialogLayout adapted = detail::BuildHueSatDialogLayoutCore(safeDpi, eff, chosenRange, true);
            adapted.maxClientWidth = maxClientWidth;
            adapted.maxClientHeight = maxClientHeight;
            adapted.compactApplied = true;
            adapted.scrollRequired = false;
            adapted.viewportHeight = adapted.clientHeight;
            if (adapted.ValidateGeometry() &&
                (maxClientWidth <= 0 || adapted.clientWidth <= maxClientWidth) &&
                (maxClientHeight <= 0 || adapted.clientHeight <= maxClientHeight))
                return adapted;
        }
        if (eff == kMinEffectiveDpi) break;
    }

    // Tier 1C: Narrow multi-row reflow for tight widths (e.g., maxClientWidth = 240..419)
    constexpr int kMinNarrowWidth = 240;
    if (maxClientWidth > 0 && maxClientWidth < ScaleDpi(560, kMinEffectiveDpi))
    {
        const int targetW = (std::max)(kMinNarrowWidth, maxClientWidth);
        const HueSatDialogLayout probe = detail::BuildHueSatNarrowLayoutCore(safeDpi, kMinEffectiveDpi, targetW, 1);
        const int chromeH = probe.clientHeight - 1;
        const int maxRange = 64;
        const int minRange = 40;
        const int availRange = (maxClientHeight > 0) ? (maxClientHeight - chromeH) : maxRange;
        const int chosenRange = (availRange >= minRange) ? (std::min)(maxRange, availRange) : minRange;
        HueSatDialogLayout narrow = detail::BuildHueSatNarrowLayoutCore(safeDpi, kMinEffectiveDpi, targetW, chosenRange);
        narrow.maxClientWidth = maxClientWidth;
        narrow.maxClientHeight = maxClientHeight;
        narrow.hScrollRequired = (narrow.clientWidth > maxClientWidth);
        narrow.vScrollRequired = (maxClientHeight > 0 && narrow.clientHeight > maxClientHeight);
        narrow.scrollRequired = narrow.hScrollRequired || narrow.vScrollRequired;
        narrow.viewportWidth = (std::min)(narrow.clientWidth, maxClientWidth);
        narrow.viewportHeight = (maxClientHeight > 0)
            ? (std::min)(narrow.clientHeight, maxClientHeight)
            : narrow.clientHeight;
        return narrow;
    }

    // Tier 2: Ultra-constrained viewport -> minimum legible layout + scroll
    HueSatDialogLayout floorLayout = detail::BuildHueSatDialogLayoutCore(
        safeDpi, (std::min)(safeDpi, kMinEffectiveDpi), 44, true);
    floorLayout.maxClientWidth = maxClientWidth;
    floorLayout.maxClientHeight = maxClientHeight;
    floorLayout.compactApplied = true;
    floorLayout.hScrollRequired = (maxClientWidth > 0 && floorLayout.clientWidth > maxClientWidth);
    floorLayout.vScrollRequired = (maxClientHeight > 0 && floorLayout.clientHeight > maxClientHeight);
    floorLayout.scrollRequired = floorLayout.hScrollRequired || floorLayout.vScrollRequired;
    floorLayout.viewportWidth = (maxClientWidth > 0)
        ? (std::min)(floorLayout.clientWidth, maxClientWidth)
        : floorLayout.clientWidth;
    floorLayout.viewportHeight = (maxClientHeight > 0)
        ? (std::min)(floorLayout.clientHeight, maxClientHeight)
        : floorLayout.clientHeight;
    return floorLayout;
}

// ============================================================================
// 2. Deterministic Interactive Controllers (shared by Win32 widgets & tests)
// ============================================================================

class CurveInteractionController
{
public:
    OklabCurvesMath::CurveState state{};
    size_t activeChannel = 0;
    size_t selectedIndex = 0;
    bool dragging = false;

    static RECT PlotRect(int width, int height, UINT dpi) noexcept
    {
        const int pad = ScaleDpi(12, dpi);
        return {pad, pad, (std::max)(pad + 1, width - pad), (std::max)(pad + 1, height - pad)};
    }

    static POINT PointToPixel(const RECT& plot, const OklabCurvesMath::Point& p) noexcept
    {
        const int pw = (std::max)(1, RectWidth(plot));
        const int ph = (std::max)(1, RectHeight(plot));
        const int x = plot.left + static_cast<int>(std::lround((p.x / double(OklabCurvesMath::kCoordMax)) * pw));
        const int y = plot.bottom - static_cast<int>(std::lround((p.y / double(OklabCurvesMath::kCoordMax)) * ph));
        return {x, y};
    }

    static OklabCurvesMath::Point PixelToPoint(const RECT& plot, POINT pt) noexcept
    {
        const int pw = (std::max)(1, RectWidth(plot));
        const int ph = (std::max)(1, RectHeight(plot));
        const double nx = double(pt.x - plot.left) / double(pw);
        const double ny = double(plot.bottom - pt.y) / double(ph);
        return {
            (std::clamp)(static_cast<int>(std::lround(nx * OklabCurvesMath::kCoordMax)), 0, OklabCurvesMath::kCoordMax),
            (std::clamp)(static_cast<int>(std::lround(ny * OklabCurvesMath::kCoordMax)), 0, OklabCurvesMath::kCoordMax)
        };
    }

    int HitTest(const RECT& plot, POINT pt, UINT dpi) const noexcept
    {
        const auto& pts = state.channels[ActiveCh()];
        const int radius = ScaleDpi(11, dpi);
        int best = -1;
        int bestD2 = radius * radius;
        for (size_t i = 0; i < pts.size(); ++i)
        {
            const POINT sp = PointToPixel(plot, pts[i]);
            const int dx = pt.x - sp.x;
            const int dy = pt.y - sp.y;
            const int d2 = dx * dx + dy * dy;
            if (d2 <= bestD2)
            {
                bestD2 = d2;
                best = static_cast<int>(i);
            }
        }
        return best;
    }

    bool OnLeftDown(int width, int height, UINT dpi, POINT pt)
    {
        const RECT plot = PlotRect(width, height, dpi);
        if (RectWidth(plot) < 16 || RectHeight(plot) < 16)
            return false;
        auto& pts = state.channels[ActiveCh()];
        const int hit = HitTest(plot, pt, dpi);
        if (hit >= 0)
        {
            selectedIndex = static_cast<size_t>(hit);
            dragging = true;
            return true;
        }
        if (pts.size() >= OklabCurvesMath::kMaxPoints)
            return false;

        const OklabCurvesMath::Point np = PixelToPoint(plot, pt);
        auto it = std::lower_bound(pts.begin(), pts.end(), np.x,
            [](const OklabCurvesMath::Point& a, int x) { return a.x < x; });
        if (it != pts.end() && it->x == np.x)
        {
            it->y = np.y;
            selectedIndex = static_cast<size_t>(it - pts.begin());
        }
        else
        {
            it = pts.insert(it, np);
            selectedIndex = static_cast<size_t>(it - pts.begin());
        }
        dragging = true;
        return true;
    }

    bool OnMouseMove(int width, int height, UINT dpi, POINT pt)
    {
        if (!dragging)
            return false;
        const RECT plot = PlotRect(width, height, dpi);
        auto& pts = state.channels[ActiveCh()];
        if (selectedIndex >= pts.size())
            return false;

        OklabCurvesMath::Point np = PixelToPoint(plot, pt);
        const size_t idx = selectedIndex;
        const int minX = (idx == 0) ? 0 : (pts[idx - 1].x + 1);
        const int maxX = (idx + 1 == pts.size()) ? OklabCurvesMath::kCoordMax : (pts[idx + 1].x - 1);
        if (minX <= maxX)
            np.x = (std::clamp)(np.x, minX, maxX);
        else
            np.x = pts[idx].x;
        if (pts[idx] == np)
            return false;
        pts[idx] = np;
        return true;
    }

    void OnLeftUp() noexcept { dragging = false; }

    bool OnRightDown(int width, int height, UINT dpi, POINT pt)
    {
        const RECT plot = PlotRect(width, height, dpi);
        auto& pts = state.channels[ActiveCh()];
        const int hit = HitTest(plot, pt, dpi);
        if (hit > 0 && hit + 1 < static_cast<int>(pts.size()))
        {
            pts.erase(pts.begin() + hit);
            if (selectedIndex >= pts.size())
                selectedIndex = pts.size() - 1;
            dragging = false;
            return true;
        }
        return false;
    }

    bool RemoveSelected()
    {
        auto& pts = state.channels[ActiveCh()];
        if (selectedIndex > 0 && selectedIndex + 1 < pts.size())
        {
            pts.erase(pts.begin() + static_cast<ptrdiff_t>(selectedIndex));
            if (selectedIndex >= pts.size())
                selectedIndex = pts.size() - 1;
            dragging = false;
            return true;
        }
        return false;
    }

    bool ApplyNumericEdit(int newX, int newY)
    {
        auto& pts = state.channels[ActiveCh()];
        if (selectedIndex >= pts.size())
            return false;
        const int minX = (selectedIndex == 0) ? 0 : (pts[selectedIndex - 1].x + 1);
        const int maxX = (selectedIndex + 1 == pts.size()) ? OklabCurvesMath::kCoordMax : (pts[selectedIndex + 1].x - 1);
        const int clampedX = (minX <= maxX) ? (std::clamp)(newX, minX, maxX) : pts[selectedIndex].x;
        const int clampedY = (std::clamp)(newY, 0, OklabCurvesMath::kCoordMax);
        if (pts[selectedIndex].x == clampedX && pts[selectedIndex].y == clampedY)
            return false;
        pts[selectedIndex] = {clampedX, clampedY};
        return true;
    }

    void ResetActiveChannel()
    {
        state.channels[ActiveCh()] = {{0, 0}, {OklabCurvesMath::kCoordMax, OklabCurvesMath::kCoordMax}};
        selectedIndex = 0;
        dragging = false;
    }

    bool CanRemoveSelected() const noexcept
    {
        const auto& pts = state.channels[ActiveCh()];
        return selectedIndex > 0 && selectedIndex + 1 < pts.size();
    }

    size_t ActiveCh() const noexcept
    {
        return activeChannel < OklabCurvesMath::kChannelCount ? activeChannel : 0u;
    }
};

class HueRangeInteractionController
{
public:
    int dragTarget = -1; // 0..3 handle, 4 whole band
    int dragStartDeg = 0;
    OklabHueSatMath::HueRange dragStartRange{};

    static int XToDeg(int x, int width, UINT dpi) noexcept
    {
        const int padX = ScaleDpi(8, dpi);
        const int w = (std::max)(1, width - 2 * padX);
        const int clamped = (std::clamp)(x - padX, 0, w - 1);
        return OklabHueSatMath::WrapDeg((clamped * 360) / w);
    }

    bool OnLeftDown(OklabHueSatMath::HueSatState& state, size_t activeBand, int width, UINT dpi, int mouseX) noexcept
    {
        if (state.colorize || activeBand < 1 || activeBand > OklabHueSatMath::kColorBandCount)
            return false;
        const int padX = ScaleDpi(8, dpi);
        const int w = (std::max)(1, width - 2 * padX);
        const auto& r = state.ranges[activeBand - 1];
        const std::array<int, 4> handles{r.outerLow, r.innerLow, r.innerHigh, r.outerHigh};

        dragTarget = -1;
        int bestDist = ScaleDpi(10, dpi);
        for (int i = 0; i < 4; ++i)
        {
            const int hx = padX + (handles[static_cast<size_t>(i)] * w) / 360;
            const int dist = std::abs(mouseX - hx);
            if (dist <= bestDist)
            {
                bestDist = dist;
                dragTarget = i;
            }
        }
        if (dragTarget < 0)
        {
            const int deg = XToDeg(mouseX, width, dpi);
            if (OklabHueSatMath::CyclicSpan(r.innerLow, deg) <= OklabHueSatMath::CyclicSpan(r.innerLow, r.innerHigh))
            {
                dragTarget = 4;
                dragStartDeg = deg;
                dragStartRange = r;
            }
        }
        return dragTarget >= 0;
    }

    bool OnMouseMove(OklabHueSatMath::HueSatState& state, size_t activeBand, int width, UINT dpi, int mouseX) noexcept
    {
        if (dragTarget < 0 || state.colorize || activeBand < 1 || activeBand > OklabHueSatMath::kColorBandCount)
            return false;
        auto& r = state.ranges[activeBand - 1];
        const int deg = XToDeg(mouseX, width, dpi);
        auto candidate = r;
        if (dragTarget == 4)
        {
            const int delta = deg - dragStartDeg;
            candidate.outerLow = OklabHueSatMath::WrapDeg(dragStartRange.outerLow + delta);
            candidate.innerLow = OklabHueSatMath::WrapDeg(dragStartRange.innerLow + delta);
            candidate.innerHigh = OklabHueSatMath::WrapDeg(dragStartRange.innerHigh + delta);
            candidate.outerHigh = OklabHueSatMath::WrapDeg(dragStartRange.outerHigh + delta);
        }
        else if (dragTarget == 0) candidate.outerLow = deg;
        else if (dragTarget == 1) candidate.innerLow = deg;
        else if (dragTarget == 2) candidate.innerHigh = deg;
        else if (dragTarget == 3) candidate.outerHigh = deg;

        const int s1 = OklabHueSatMath::CyclicSpan(candidate.outerLow, candidate.innerLow);
        const int s2 = OklabHueSatMath::CyclicSpan(candidate.innerLow, candidate.innerHigh);
        const int s3 = OklabHueSatMath::CyclicSpan(candidate.innerHigh, candidate.outerHigh);
        if (s1 >= 1 && s2 >= 2 && s3 >= 1 && s1 + s2 + s3 <= 320)
        {
            r = candidate;
            return true;
        }
        return false;
    }

    void OnLeftUp() noexcept { dragTarget = -1; }
};

// ============================================================================
// 3. Direct2D Double-Buffered Renderers & Headless Self-Test Snapshot API
// ============================================================================

bool RenderCurvesCanvasD2D(HDC targetDc, int width, int height, UINT dpi,
    const OklabCurvesMath::CurveState& state, size_t activeChannel, size_t selectedIndex,
    const std::array<float, kHistBins>& hist, const CspPlus::NativeThemeColors& theme) noexcept;

bool RenderHueRangeD2D(HDC targetDc, int width, int height, UINT dpi,
    const OklabHueSatMath::HueSatState& state, size_t activeBand,
    const CspPlus::NativeThemeColors& theme) noexcept;

bool RenderDarkSliderD2D(HDC targetDc, int width, int height, UINT dpi,
    int minVal, int maxVal, int value, bool hovered, bool dragging, bool disabled,
    const CspPlus::NativeThemeColors& theme) noexcept;

// Headless offscreen self-test helpers: instantiate real Win32 + D2D dialog controls,
// paint them into a 32-bit BGRA bitmap at the requested DPI, and return pixel bytes.
struct CapturedBitmap
{
    int width = 0;
    int height = 0;
    std::vector<uint8_t> bgra; // top-down, stride = width * 4
};

struct DialogMetricsReport
{
    int screenWidth = 0;
    int screenHeight = 0;
    int maxTrackWidth = 0;
    int maxTrackHeight = 0;
    RECT workArea{};
    char threadDpiAwareness[32]{};

    UINT requestedDpi = 96;
    UINT effectiveDpi = 96;
    int layoutClientWidth = 0;
    int layoutClientHeight = 0;
    int actualWindowWidth = 0;
    int actualWindowHeight = 0;
    int actualClientWidth = 0;
    int actualClientHeight = 0;

    bool compactApplied = false;
    bool narrowReflowApplied = false;
    bool hScrollEnabled = false;
    bool scrollEnabled = false;
    int maxScrollX = 0;
    int maxScrollY = 0;
    bool bottomButtonsInsideClient = false;
    bool allControlsInsideAndNonOverlapping = false;
    bool bottomButtonsReachableAfterScroll = false;
    bool keyboardFocusTabStopsValid = false;
};

DialogMetricsReport QueryHostDisplayMetrics(const RECT* simulatedWorkArea = nullptr) noexcept;

// Fixed-canvas DPI self-test renderers: immune to runner desktop SM_CYMAXTRACK clamping
// so exact nominal geometry (e.g. 720x813 @ 144 DPI, 960x1084 @ 192 DPI) is always verified.
bool RenderCurvesDialogSelfTestBitmap(UINT dpi, const OklabCurvesMath::CurveState& state,
    size_t activeChannel, size_t selectedIndex, const std::array<float, kHistBins>& hist,
    CapturedBitmap& outBitmap);

bool RenderHueSatDialogSelfTestBitmap(UINT dpi, const OklabHueSatMath::HueSatState& state,
    size_t activeBand, CapturedBitmap& outBitmap);

// Real top-level constrained work-area self-test renderers: instantiate actual WS_OVERLAPPED
// dialogs adapted to simulatedWorkArea (or host work area when nullptr) and verify live child
// HWNDs, non-overlap, bottom action button visibility, and vertical scroll reachability.
bool RenderCurvesDialogConstrainedSelfTest(UINT dpi, const RECT* simulatedWorkArea,
    const OklabCurvesMath::CurveState& state, size_t activeChannel, size_t selectedIndex,
    const std::array<float, kHistBins>& hist, CapturedBitmap& outBitmap,
    DialogMetricsReport& outReport);

bool RenderHueSatDialogConstrainedSelfTest(UINT dpi, const RECT* simulatedWorkArea,
    const OklabHueSatMath::HueSatState& state, size_t activeBand,
    CapturedBitmap& outBitmap, DialogMetricsReport& outReport);

} // namespace OklabNativeUi
