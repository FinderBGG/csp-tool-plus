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
    int clientWidth = 0;
    int clientHeight = 0;
    int fontHeightPx = 0;
    int smallFontHeightPx = 0;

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
    int clientWidth = 0;
    int clientHeight = 0;
    int fontHeightPx = 0;
    int smallFontHeightPx = 0;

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

inline CurvesDialogLayout ComputeCurvesDialogLayout(UINT dpi) noexcept
{
    CurvesDialogLayout l{};
    l.dpi = (dpi >= 48u && dpi <= 480u) ? dpi : 96u;
    const auto S = [&](int px) noexcept { return ScaleDpi(px, l.dpi); };

    l.fontHeightPx = S(14);
    l.smallFontHeightPx = S(12);
    l.clientWidth = S(480);

    const int padX = S(16);
    const int contentW = l.clientWidth - 2 * padX;
    const int contentRight = padX + contentW;
    const int gapY = S(10);
    const int gapX = S(6);

    int y = S(14);

    // Row 1: Channel label + 4 channel toggle buttons
    const int row1H = S(30);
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
    const int graphSide = S(360);
    const int graphX = (l.clientWidth - graphSide) / 2;
    l.graph = {graphX, y, graphX + graphSide, y + graphSide};
    y += graphSide + gapY;

    // Row 3: Input / Output numeric fields + Remove Point button
    const int row3H = S(28);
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
    const int row4H = S(24);
    const int prevW = S(160);
    const int statW = S(120);
    l.chkPreview = {padX, y, padX + prevW, y + row4H};
    l.lblStatus = {contentRight - statW, y, contentRight, y + row4H};
    y += row4H + S(12);

    // Row 5: Reset / Cancel / OK
    const int row5H = S(30);
    const int resetW = S(108);
    const int actionW = S(96);
    const int actionGap = S(8);
    l.btnReset = {padX, y, padX + resetW, y + row5H};
    l.btnApply = {contentRight - actionW, y, contentRight, y + row5H};
    l.btnCancel = {l.btnApply.left - actionGap - actionW, y, l.btnApply.left - actionGap, y + row5H};
    y += row5H + S(14);

    l.clientHeight = y;
    return l;
}

inline HueSatDialogLayout ComputeHueSatDialogLayout(UINT dpi) noexcept
{
    HueSatDialogLayout l{};
    l.dpi = (dpi >= 48u && dpi <= 480u) ? dpi : 96u;
    const auto S = [&](int px) noexcept { return ScaleDpi(px, l.dpi); };

    l.fontHeightPx = S(14);
    l.smallFontHeightPx = S(12);
    l.clientWidth = S(560);

    const int padX = S(16);
    const int contentW = l.clientWidth - 2 * padX;
    const int contentRight = padX + contentW;
    const int gapY = S(8);

    int y = S(14);

    // Row 1: 7 band buttons
    const int bandH = S(30);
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
    y += bandH + S(10);

    // Rows 2..4: Hue / Saturation / Lightness sliders
    const int sliderRowH = S(30);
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
    const int pickH = S(30);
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
    l.chkColorize = {colorizeX, y + S(3), colorizeX + colorizeW, y + pickH - S(3)};
    l.lblStatus = {l.chkColorize.right + S(8), y + S(3), contentRight, y + pickH - S(3)};
    y += pickH + gapY;

    // Row 6: D2D Hue Range Spectrum Control
    const int rangeH = S(76);
    l.rangeCanvas = {padX, y, contentRight, y + rangeH};
    y += rangeH + S(6);

    // Row 7: Range help hint
    const int helpH = S(20);
    l.lblRangeHelp = {padX, y, contentRight, y + helpH};
    y += helpH + gapY;

    // Row 8: Preview checkbox
    const int prevH = S(24);
    l.chkPreview = {padX, y, padX + S(160), y + prevH};
    y += prevH + S(12);

    // Row 9: Reset / Cancel / OK
    const int btnH = S(30);
    const int resetW = S(112);
    const int actionW = S(96);
    const int actionGap = S(8);
    l.btnReset = {padX, y, padX + resetW, y + btnH};
    l.btnApply = {contentRight - actionW, y, contentRight, y + btnH};
    l.btnCancel = {l.btnApply.left - actionGap - actionW, y, l.btnApply.left - actionGap, y + btnH};
    y += btnH + S(14);

    l.clientHeight = y;
    return l;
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

bool RenderCurvesDialogSelfTestBitmap(UINT dpi, const OklabCurvesMath::CurveState& state,
    size_t activeChannel, size_t selectedIndex, const std::array<float, kHistBins>& hist,
    CapturedBitmap& outBitmap);

bool RenderHueSatDialogSelfTestBitmap(UINT dpi, const OklabHueSatMath::HueSatState& state,
    size_t activeBand, CapturedBitmap& outBitmap);

} // namespace OklabNativeUi
