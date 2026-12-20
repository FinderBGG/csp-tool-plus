#include "../CustomAdjustmentLayer.h"
#include "../OklabAdjustments.h"
#include "../OklabCurvesMath.h"
#include "../OklabHueSatMath.h"
#include "../OklabNativeUi.h"

#include <Windows.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <set>
#include <string>
#include <vector>

namespace CspPlus::TestMock
{
void SetHostLang(LANGID lang) noexcept;
size_t RegisteredModuleCount() noexcept;
const ModuleDescriptor* FindModule(const char* name) noexcept;
const CustomAdjustmentProvider& CurrentCustomAdjProvider() noexcept;
} // namespace CspPlus::TestMock

namespace
{
int gChecksExecuted = 0;
int gFailures = 0;

void Check(bool cond, const char* expr, int line)
{
    ++gChecksExecuted;
    if (!cond)
    {
        std::printf("[FAIL] line %d: %s\n", line, expr);
        ++gFailures;
    }
}

#define EXPECT(cond) Check((cond), #cond, __LINE__)

bool SaveBmp32(const char* path, const OklabNativeUi::CapturedBitmap& bmp)
{
    if (!path || bmp.width <= 0 || bmp.height <= 0 || bmp.bgra.empty())
        return false;
    BITMAPFILEHEADER bfh{};
    BITMAPINFOHEADER bih{};
    bih.biSize = sizeof(BITMAPINFOHEADER);
    bih.biWidth = bmp.width;
    bih.biHeight = -bmp.height; // top-down
    bih.biPlanes = 1;
    bih.biBitCount = 32;
    bih.biCompression = BI_RGB;
    bih.biSizeImage = static_cast<DWORD>(bmp.bgra.size());

    bfh.bfType = 0x4D42; // 'BM'
    bfh.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
    bfh.bfSize = bfh.bfOffBits + bih.biSizeImage;

    std::ofstream out(path, std::ios::binary);
    if (!out) return false;
    out.write(reinterpret_cast<const char*>(&bfh), sizeof(bfh));
    out.write(reinterpret_cast<const char*>(&bih), sizeof(bih));
    out.write(reinterpret_cast<const char*>(bmp.bgra.data()), static_cast<std::streamsize>(bmp.bgra.size()));
    return out.good();
}

size_t CountDistinctColors(const OklabNativeUi::CapturedBitmap& bmp)
{
    std::set<uint32_t> colors;
    for (size_t i = 0; i + 3 < bmp.bgra.size(); i += 4)
    {
        const uint32_t c = static_cast<uint32_t>(bmp.bgra[i]) |
            (static_cast<uint32_t>(bmp.bgra[i + 1]) << 8) |
            (static_cast<uint32_t>(bmp.bgra[i + 2]) << 16);
        colors.insert(c);
    }
    return colors.size();
}

void TestDpiLayoutsAllScales()
{
    const UINT dpis[] = {96u, 120u, 144u, 192u};
    int prevCurveW = 0, prevCurveH = 0;
    int prevHueW = 0, prevHueH = 0;

    std::printf("[INFO] DPI Layout Geometry Verification:\n");
    for (UINT dpi : dpis)
    {
        const auto cl = OklabNativeUi::ComputeCurvesDialogLayout(dpi);
        EXPECT(cl.ValidateGeometry());
        EXPECT(cl.clientWidth > prevCurveW);
        EXPECT(cl.clientHeight > prevCurveH);
        // Curve canvas must remain exact 1:1 square
        EXPECT(OklabNativeUi::RectWidth(cl.graph) == OklabNativeUi::RectHeight(cl.graph));
        prevCurveW = cl.clientWidth;
        prevCurveH = cl.clientHeight;

        const auto hl = OklabNativeUi::ComputeHueSatDialogLayout(dpi);
        EXPECT(hl.ValidateGeometry());
        EXPECT(hl.clientWidth > prevHueW);
        EXPECT(hl.clientHeight > prevHueH);
        prevHueW = hl.clientWidth;
        prevHueH = hl.clientHeight;

        std::printf("  DPI %3u (%3u%%): Curves=%dx%d (graph=%dx%d, 16 ctrls 0-overlap) | HueSat=%dx%d (range=%dx%d, 26 ctrls 0-overlap)\n",
            dpi, dpi * 100u / 96u,
            cl.clientWidth, cl.clientHeight, OklabNativeUi::RectWidth(cl.graph), OklabNativeUi::RectHeight(cl.graph),
            hl.clientWidth, hl.clientHeight, OklabNativeUi::RectWidth(hl.rangeCanvas), OklabNativeUi::RectHeight(hl.rangeCanvas));
    }
}

void TestCurveControlPointInteraction()
{
    using namespace OklabCurvesMath;
    OklabNativeUi::CurveInteractionController ctrl;
    constexpr int w = 360;
    constexpr int h = 360;
    constexpr UINT dpi = 96;
    const RECT plot = OklabNativeUi::CurveInteractionController::PlotRect(w, h, dpi);

    // Initially 2 endpoints on L channel, cannot delete endpoint
    EXPECT(ctrl.state.channels[0].size() == 2u);
    EXPECT(!ctrl.CanRemoveSelected());

    // Click center -> inserts point around (500, 500) and selects index 1
    const POINT center = OklabNativeUi::CurveInteractionController::PointToPixel(plot, {500, 500});
    EXPECT(ctrl.OnLeftDown(w, h, dpi, center));
    EXPECT(ctrl.dragging);
    EXPECT(ctrl.state.channels[0].size() == 3u);
    EXPECT(ctrl.selectedIndex == 1u);
    EXPECT(std::abs(ctrl.state.channels[0][1].x - 500) <= 3);
    EXPECT(std::abs(ctrl.state.channels[0][1].y - 500) <= 3);
    EXPECT(ctrl.CanRemoveSelected());

    // Drag up to (500, 750)
    const POINT dragPt = OklabNativeUi::CurveInteractionController::PointToPixel(plot, {500, 750});
    EXPECT(ctrl.OnMouseMove(w, h, dpi, dragPt));
    EXPECT(std::abs(ctrl.state.channels[0][1].y - 750) <= 3);

    // Try dragging past left endpoint X=0 -> must clamp to >= 1
    const POINT farLeft = OklabNativeUi::CurveInteractionController::PointToPixel(plot, {0, 800});
    ctrl.OnMouseMove(w, h, dpi, farLeft);
    EXPECT(ctrl.state.channels[0][1].x >= 1);
    EXPECT(ctrl.state.channels[0][1].x <= 999);
    ctrl.OnLeftUp();
    EXPECT(!ctrl.dragging);

    // Numeric edit clamping
    EXPECT(ctrl.ApplyNumericEdit(400, 680));
    EXPECT(ctrl.state.channels[0][1].x == 400);
    EXPECT(ctrl.state.channels[0][1].y == 680);

    // Clicking near existing point selects without adding another point
    const POINT nearPt = OklabNativeUi::CurveInteractionController::PointToPixel(plot, {400, 680});
    EXPECT(ctrl.OnLeftDown(w, h, dpi, {nearPt.x + 2, nearPt.y - 2}));
    EXPECT(ctrl.state.channels[0].size() == 3u);
    EXPECT(ctrl.selectedIndex == 1u);
    ctrl.OnLeftUp();

    // Right-click interior point deletes it
    EXPECT(ctrl.OnRightDown(w, h, dpi, nearPt));
    EXPECT(ctrl.state.channels[0].size() == 2u);

    // Right-click endpoint does NOT delete it
    const POINT startPt = OklabNativeUi::CurveInteractionController::PointToPixel(plot, {0, 0});
    EXPECT(!ctrl.OnRightDown(w, h, dpi, startPt));
    EXPECT(ctrl.state.channels[0].size() == 2u);

    // Max point cap = kMaxPoints (16)
    for (int i = 1; i <= 20; ++i)
    {
        const POINT p = OklabNativeUi::CurveInteractionController::PointToPixel(plot, {i * 45, 500});
        ctrl.OnLeftDown(w, h, dpi, p);
        ctrl.OnLeftUp();
    }
    EXPECT(ctrl.state.channels[0].size() == kMaxPoints);

    // Reset restores identity
    ctrl.ResetActiveChannel();
    EXPECT(IsChannelIdentity(ctrl.state.channels[0]));
}

void TestHueRangeInteraction()
{
    using namespace OklabHueSatMath;
    HueSatState st;
    OklabNativeUi::HueRangeInteractionController ctrl;
    constexpr int w = 528;
    constexpr UINT dpi = 96;

    // Master band (0) ignores drag
    EXPECT(!ctrl.OnLeftDown(st, 0, w, dpi, 100));

    // Reds band (1): default outerLow=353, innerLow=11, innerHigh=47, outerHigh=65
    const HueRange before = st.ranges[0];
    const int padX = OklabNativeUi::ScaleDpi(8, dpi);
    const int spanW = w - 2 * padX;
    const int innerHighX = padX + (before.innerHigh * spanW) / 360;
    EXPECT(ctrl.OnLeftDown(st, 1, w, dpi, innerHighX));
    EXPECT(ctrl.dragTarget == 2);

    const int moveX = padX + ((before.innerHigh + 10) * spanW) / 360;
    EXPECT(ctrl.OnMouseMove(st, 1, w, dpi, moveX));
    EXPECT(st.ranges[0].innerHigh != before.innerHigh);
    ctrl.OnLeftUp();
    EXPECT(ctrl.dragTarget == -1);
}

void TestOklabMathZeroRegression()
{
    // 1. OKLab Curves math
    {
        using namespace OklabCurvesMath;
        CurveState idState;
        EXPECT(IsStateIdentity(idState));
        const auto idWords = Serialize(idState);
        const auto idRt = Deserialize(idWords);
        EXPECT(idRt == idState);

        const auto idCompiled = CompiledCurves::Build(idState);
        EXPECT(idCompiled.identity);
        for (int b = 0; b <= 255; b += 51)
        {
            for (int g = 0; g <= 255; g += 51)
            {
                for (int r = 0; r <= 255; r += 51)
                {
                    const uint8_t src[3]{static_cast<uint8_t>(b), static_cast<uint8_t>(g), static_cast<uint8_t>(r)};
                    uint8_t dst[3]{};
                    idCompiled.TransformBgrPixel(dst, src);
                    EXPECT(dst[0] == src[0] && dst[1] == src[1] && dst[2] == src[2]);
                }
            }
        }

        // L-channel boost midtones must strictly brighten neutral gray (128, 128, 128)
        CurveState brightState;
        brightState.channels[0] = {{0, 0}, {500, 720}, {1000, 1000}};
        brightState.channels[1] = {{0, 0}, {400, 560}, {1000, 1000}};
        const auto words = Serialize(brightState);
        EXPECT(Deserialize(words) == brightState);

        // Monotonicity of Fritsch-Carlson spline for monotone points
        const auto lut = BuildChannelLut(brightState.channels[0]);
        for (size_t i = 1; i < lut.size(); ++i)
            EXPECT(lut[i] >= lut[i - 1] - 1e-6f);
        EXPECT(std::abs(SampleLut(lut, 0.5f) - 0.72f) < 0.01f);

        const auto compiled = CompiledCurves::Build(brightState);
        const uint8_t grayIn[3]{128, 128, 128};
        uint8_t grayOut[3]{};
        compiled.TransformBgrPixel(grayOut, grayIn);
        EXPECT(grayOut[0] > 160 && grayOut[1] > 160 && grayOut[2] > 160);
    }

    // 2. OKLab Hue/Sat math
    {
        using namespace OklabHueSatMath;
        HueSatState idState;
        EXPECT(IsIdentity(idState));
        const auto idWords = Serialize(idState);
        EXPECT(idWords.size() == kWordCount);
        EXPECT(Deserialize(idWords) == idState);

        // Cyclic BandWeight wrap-around for Reds (center ~29 deg, outerLow ~353 deg)
        const HueRange red = DefaultRanges()[0];
        EXPECT(BandWeight(29.0f, red) == 1.0f);
        EXPECT(BandWeight(200.0f, red) == 0.0f);
        const float edgeW = BandWeight(2.0f, red);
        EXPECT(edgeW > 0.0f && edgeW < 1.0f);

        // Hue shift +120 deg on pure red shifts towards green
        HueSatState shift;
        shift.bands[0].hue = 120;
        shift.bands[1].saturation = 25;
        shift.ranges[0] = ExpandRangeWithHue(shift.ranges[0], 60);
        const auto shiftWords = Serialize(shift);
        EXPECT(Deserialize(shiftWords) == NormalizeState(shift));

        const auto compiled = CompiledHueSat::Build(shift);
        const uint8_t redBgr[3]{30, 30, 220};
        uint8_t outBgr[3]{};
        compiled.TransformBgrPixel(outBgr, redBgr);
        EXPECT(outBgr[1] > outBgr[2]); // Green channel now dominates Red

        // Colorize converts neutral gray to tinted color
        HueSatState col;
        col.colorize = true;
        col.bands[0] = {264, 50, 0}; // Blue tint
        const auto colCompiled = CompiledHueSat::Build(col);
        const uint8_t gray[3]{128, 128, 128};
        uint8_t blueOut[3]{};
        colCompiled.TransformBgrPixel(blueOut, gray);
        EXPECT(blueOut[0] > blueOut[2] + 20);
    }
}

void TestWin32PreviewCheckboxAndModuleRegistration()
{
    // Real Win32 HWND checkbox test (replaces legacy DUI ui::CheckBox)
    HWND parent = ::CreateWindowExW(0, L"STATIC", L"", WS_POPUP, -32000, -32000, 200, 60,
        nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr);
    EXPECT(parent != nullptr);
    HWND chk = ::CreateWindowExW(0, L"BUTTON", L"Preview", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
        10, 10, 120, 24, parent, reinterpret_cast<HMENU>(101), ::GetModuleHandleW(nullptr), nullptr);
    EXPECT(chk != nullptr);

    std::vector<bool> events;
    CustomAdjustmentLayer::BindPreviewCheckbox(chk, [&](bool on) { events.push_back(on); });
    EXPECT(::SendMessageW(chk, BM_GETCHECK, 0, 0) == BST_CHECKED);
    EXPECT(events.empty()); // Initial check must not spuriously fire

    ::SendMessageW(chk, BM_SETCHECK, BST_UNCHECKED, 0);
    EXPECT(events.size() == 1u && events[0] == false);

    ::SendMessageW(chk, BM_SETCHECK, BST_CHECKED, 0);
    EXPECT(events.size() == 2u && events[1] == true);

    ::DestroyWindow(parent);

    // Module registration & localization check
    OklabAdjustments::RegisterLocalizedStrings();
    EXPECT(CustomAdjustmentLayer::RegisterModule());
    EXPECT(CspPlus::TestMock::FindModule("channelC.customAdj") != nullptr);
    const auto& prov = CspPlus::TestMock::CurrentCustomAdjProvider();
    EXPECT(prov.available != nullptr);
    EXPECT(prov.tryDispatchCommand != nullptr);
    EXPECT(prov.canCreateByType != nullptr);
    EXPECT(prov.createByType != nullptr);
    EXPECT(prov.trackCanvasMouse != nullptr);

    // Localized string verification across zh-CN / zh-TW / ja-JP / en-US
    EXPECT(std::wstring(CspPlus::CspPlusStrings::GetForLang(L"STRID_OKCURVES_TITLE", 0x0804u)) == L"Lab曲线");
    EXPECT(std::wstring(CspPlus::CspPlusStrings::GetForLang(L"STRID_OKCURVES_TITLE", 0x0404u)) == L"Lab曲線");
    EXPECT(std::wstring(CspPlus::CspPlusStrings::GetForLang(L"STRID_OKCURVES_TITLE", 0x0411u)) == L"OKLab / OKLCH トーンカーブ");
    EXPECT(std::wstring(CspPlus::CspPlusStrings::GetForLang(L"STRID_OKCURVES_TITLE", 0x0409u)) == L"OKLab / OKLCH Curves");
}

void TestLiveNativeDialogRendering(const char* outDir)
{
    CspPlus::TestMock::SetHostLang(0x0804u); // zh-CN

    // Prepare rich visual test states
    OklabCurvesMath::CurveState cState;
    cState.channels[0] = {{0, 0}, {240, 175}, {540, 620}, {790, 860}, {1000, 1000}};
    cState.channels[1] = {{0, 0}, {420, 540}, {1000, 1000}};
    std::array<float, OklabNativeUi::kHistBins> hist{};
    for (size_t i = 0; i < hist.size(); ++i)
    {
        const float x = static_cast<float>(i) / static_cast<float>(hist.size() - 1);
        const float g1 = std::exp(-((x - 0.34f) * (x - 0.34f)) / 0.025f);
        const float g2 = 0.72f * std::exp(-((x - 0.68f) * (x - 0.68f)) / 0.032f);
        hist[i] = (std::clamp)(g1 + g2, 0.0f, 1.0f);
    }

    OklabHueSatMath::HueSatState hState;
    hState.bands[1] = {18, 35, 10};

    const auto hostDiag = OklabNativeUi::QueryHostDisplayMetrics(nullptr);
    std::printf("[INFO] Host Display Diagnostics: screen=%dx%d workArea=%dx%d maxTrack=%dx%d threadDpiAwareness=%s\n",
        hostDiag.screenWidth, hostDiag.screenHeight,
        OklabNativeUi::RectWidth(hostDiag.workArea), OklabNativeUi::RectHeight(hostDiag.workArea),
        hostDiag.maxTrackWidth, hostDiag.maxTrackHeight, hostDiag.threadDpiAwareness);

    // 1. Fixed-canvas DPI geometry benchmark (exact nominal dimensions, immune to CI desktop max-track cap)
    const UINT renderDpis[] = {96u, 144u, 192u};
    for (UINT dpi : renderDpis)
    {
        const auto cLayout = OklabNativeUi::ComputeCurvesDialogLayout(dpi);
        OklabNativeUi::CapturedBitmap cBmp;
        EXPECT(OklabNativeUi::RenderCurvesDialogSelfTestBitmap(dpi, cState, 0, 2, hist, cBmp));
        EXPECT(cBmp.width == cLayout.clientWidth);
        EXPECT(cBmp.height == cLayout.clientHeight);
        const size_t cColors = CountDistinctColors(cBmp);
        EXPECT(cColors > 25u);

        const auto hLayout = OklabNativeUi::ComputeHueSatDialogLayout(dpi);
        OklabNativeUi::CapturedBitmap hBmp;
        EXPECT(OklabNativeUi::RenderHueSatDialogSelfTestBitmap(dpi, hState, 1, hBmp));
        EXPECT(hBmp.width == hLayout.clientWidth);
        EXPECT(hBmp.height == hLayout.clientHeight);
        const size_t hColors = CountDistinctColors(hBmp);
        EXPECT(hColors > 120u); // Rainbow OKLab spectra + dark UI

        std::printf("[INFO] Fixed-Canvas Win32+D2D Render @%u DPI: Curves=%dx%d (exp=%dx%d, %zu colors) | HueSat=%dx%d (exp=%dx%d, %zu colors)\n",
            dpi, cBmp.width, cBmp.height, cLayout.clientWidth, cLayout.clientHeight, cColors,
            hBmp.width, hBmp.height, hLayout.clientWidth, hLayout.clientHeight, hColors);

        if (outDir && *outDir && (dpi == 96u || dpi == 144u))
        {
            const std::string cPath = std::string(outDir) + "/oklab_curves_dpi" + std::to_string(dpi) + ".bmp";
            const std::string hPath = std::string(outDir) + "/oklab_huesat_dpi" + std::to_string(dpi) + ".bmp";
            EXPECT(SaveBmp32(cPath.c_str(), cBmp));
            EXPECT(SaveBmp32(hPath.c_str(), hBmp));
        }
    }

    // 2. Real top-level dialog adaptation across 1024x768 (CI), 1366x768, 1920x1080, 4K x 100%/150%/200%
    struct ScreenScenario
    {
        const char* label;
        RECT workArea;
    };
    const ScreenScenario scenarios[] = {
        {"1024x768_CI",  {0, 0, 1024, 728}},
        {"1366x768",     {0, 0, 1366, 728}},
        {"1920x1080",    {0, 0, 1920, 1040}},
        {"3840x2160_4K", {0, 0, 3840, 2100}},
    };
    const UINT matrixDpis[] = {96u, 144u, 192u};
    std::printf("[INFO] Top-Level Constrained Work-Area Matrix Verification:\n");
    for (const auto& sc : scenarios)
    {
        const int workW = OklabNativeUi::RectWidth(sc.workArea);
        const int workH = OklabNativeUi::RectHeight(sc.workArea);
        for (UINT dpi : matrixDpis)
        {
            const auto cNominal = OklabNativeUi::ComputeCurvesDialogLayout(dpi);
            OklabNativeUi::CapturedBitmap cBmp;
            OklabNativeUi::DialogMetricsReport cRep{};
            EXPECT(OklabNativeUi::RenderCurvesDialogConstrainedSelfTest(dpi, &sc.workArea, cState, 0, 2, hist, cBmp, cRep));
            EXPECT(cRep.actualWindowWidth <= workW);
            EXPECT(cRep.actualWindowHeight <= workH);
            EXPECT(cRep.actualClientWidth == cRep.layoutClientWidth);
            EXPECT(cRep.actualClientHeight <= cRep.layoutClientHeight);
            EXPECT(cRep.allControlsInsideAndNonOverlapping);
            EXPECT(cRep.bottomButtonsInsideClient);
            EXPECT(cRep.bottomButtonsReachableAfterScroll);
            EXPECT(cRep.keyboardFocusTabStopsValid);
            EXPECT(CountDistinctColors(cBmp) > 25u);
            if (workH >= 2000)
            {
                EXPECT(!cRep.compactApplied);
                EXPECT(cRep.actualClientWidth == cNominal.clientWidth);
                EXPECT(cRep.actualClientHeight == cNominal.clientHeight);
            }
            if (workH == 728 && dpi == 144u)
            {
                EXPECT(cRep.compactApplied);
                EXPECT(cRep.actualClientHeight < cNominal.clientHeight);
            }
            if (workH == 1040 && dpi == 192u)
            {
                EXPECT(cRep.compactApplied);
                EXPECT(cRep.actualClientHeight < cNominal.clientHeight);
            }

            const auto hNominal = OklabNativeUi::ComputeHueSatDialogLayout(dpi);
            OklabNativeUi::CapturedBitmap hBmp;
            OklabNativeUi::DialogMetricsReport hRep{};
            EXPECT(OklabNativeUi::RenderHueSatDialogConstrainedSelfTest(dpi, &sc.workArea, hState, 1, hBmp, hRep));
            EXPECT(hRep.actualWindowWidth <= workW);
            EXPECT(hRep.actualWindowHeight <= workH);
            EXPECT(hRep.actualClientWidth == hRep.layoutClientWidth);
            EXPECT(hRep.actualClientHeight <= hRep.layoutClientHeight);
            EXPECT(hRep.allControlsInsideAndNonOverlapping);
            EXPECT(hRep.bottomButtonsInsideClient);
            EXPECT(hRep.bottomButtonsReachableAfterScroll);
            EXPECT(hRep.keyboardFocusTabStopsValid);
            EXPECT(CountDistinctColors(hBmp) > 120u);
            if (workH >= 2000)
            {
                EXPECT(!hRep.compactApplied);
                EXPECT(hRep.actualClientWidth == hNominal.clientWidth);
                EXPECT(hRep.actualClientHeight == hNominal.clientHeight);
            }

            std::printf("  %-12s @%3u DPI: Curves win=%dx%d cli=%dx%d effDpi=%u compact=%d btnsOk=%d | HueSat win=%dx%d cli=%dx%d effDpi=%u compact=%d btnsOk=%d\n",
                sc.label, dpi,
                cRep.actualWindowWidth, cRep.actualWindowHeight, cRep.actualClientWidth, cRep.actualClientHeight,
                cRep.effectiveDpi, cRep.compactApplied ? 1 : 0, cRep.bottomButtonsInsideClient ? 1 : 0,
                hRep.actualWindowWidth, hRep.actualWindowHeight, hRep.actualClientWidth, hRep.actualClientHeight,
                hRep.effectiveDpi, hRep.compactApplied ? 1 : 0, hRep.bottomButtonsInsideClient ? 1 : 0);

            if (outDir && *outDir && workW == 1366 && dpi == 144u)
            {
                const std::string cPath = std::string(outDir) + "/oklab_curves_1366x768_dpi144.bmp";
                EXPECT(SaveBmp32(cPath.c_str(), cBmp));
            }
        }
    }

    // 3. Live host desktop work-area verification (nullptr override = real current OS work area)
    for (UINT dpi : matrixDpis)
    {
        OklabNativeUi::CapturedBitmap cBmp, hBmp;
        OklabNativeUi::DialogMetricsReport cRep{}, hRep{};
        EXPECT(OklabNativeUi::RenderCurvesDialogConstrainedSelfTest(dpi, nullptr, cState, 0, 2, hist, cBmp, cRep));
        EXPECT(cRep.allControlsInsideAndNonOverlapping);
        EXPECT(cRep.bottomButtonsReachableAfterScroll);
        EXPECT(OklabNativeUi::RenderHueSatDialogConstrainedSelfTest(dpi, nullptr, hState, 1, hBmp, hRep));
        EXPECT(hRep.allControlsInsideAndNonOverlapping);
        EXPECT(hRep.bottomButtonsReachableAfterScroll);
    }

    // 4. Ultra-short work area (520x230) Tier-2 vertical scroll fallback verification
    {
        const RECT tinyWork{0, 0, 520, 230};
        OklabNativeUi::CapturedBitmap cBmp, hBmp;
        OklabNativeUi::DialogMetricsReport cRep{}, hRep{};
        EXPECT(OklabNativeUi::RenderCurvesDialogConstrainedSelfTest(144u, &tinyWork, cState, 0, 2, hist, cBmp, cRep));
        EXPECT(cRep.compactApplied);
        EXPECT(cRep.scrollEnabled);
        EXPECT(cRep.maxScrollY > 0);
        EXPECT(!cRep.bottomButtonsInsideClient); // Before scrolling, bottom bar is below fold
        EXPECT(cRep.allControlsInsideAndNonOverlapping);
        EXPECT(cRep.bottomButtonsReachableAfterScroll);
        EXPECT(cRep.keyboardFocusTabStopsValid);

        EXPECT(OklabNativeUi::RenderHueSatDialogConstrainedSelfTest(144u, &tinyWork, hState, 1, hBmp, hRep));
        EXPECT(hRep.compactApplied);
        EXPECT(hRep.scrollEnabled);
        EXPECT(hRep.maxScrollY > 0);
        EXPECT(!hRep.bottomButtonsInsideClient); // Before scrolling, bottom bar is below fold
        EXPECT(hRep.allControlsInsideAndNonOverlapping);
        EXPECT(hRep.bottomButtonsReachableAfterScroll);
        EXPECT(hRep.keyboardFocusTabStopsValid);

        std::printf("[INFO] Ultra-Short Scroll Fallback (520x230 @144 DPI): Curves cli=%dx%d maxScroll=%d reachOk=%d | HueSat cli=%dx%d maxScroll=%d reachOk=%d\n",
            cRep.actualClientWidth, cRep.actualClientHeight, cRep.maxScrollY, cRep.bottomButtonsReachableAfterScroll ? 1 : 0,
            hRep.actualClientWidth, hRep.actualClientHeight, hRep.maxScrollY, hRep.bottomButtonsReachableAfterScroll ? 1 : 0);
    }

    // 5. X03: Ultra-narrow width adaptation (300/320/360/480/520/720 across 96..240 DPI) + sub-floor horizontal scroll
    {
        const UINT narrowDpis[] = {96u, 120u, 144u, 192u, 240u};
        const int narrowWidths[] = {300, 320, 360, 480, 520, 720};
        for (UINT dpi : narrowDpis)
        {
            for (int maxW : narrowWidths)
            {
                const auto cl = OklabNativeUi::ComputeCurvesDialogLayout(dpi, maxW, 680);
                EXPECT(cl.ValidateGeometry());
                EXPECT(cl.clientWidth <= maxW);
                EXPECT(cl.viewportWidth <= maxW);
                EXPECT(cl.viewportWidth == cl.clientWidth);
                EXPECT(cl.clientHeight <= 680);
                EXPECT(!cl.hScrollRequired);
                EXPECT(!cl.vScrollRequired);
                EXPECT(!cl.scrollRequired);
                EXPECT(OklabNativeUi::RectWidth(cl.graph) == OklabNativeUi::RectHeight(cl.graph));
                if (maxW < 360)
                    EXPECT(cl.narrowReflowApplied);

                const auto hl = OklabNativeUi::ComputeHueSatDialogLayout(dpi, maxW, 680);
                EXPECT(hl.ValidateGeometry());
                EXPECT(hl.clientWidth <= maxW);
                EXPECT(hl.viewportWidth <= maxW);
                EXPECT(hl.viewportWidth == hl.clientWidth);
                EXPECT(hl.clientHeight <= 680);
                EXPECT(!hl.hScrollRequired);
                EXPECT(!hl.vScrollRequired);
                EXPECT(!hl.scrollRequired);
                if (maxW < 420)
                    EXPECT(hl.narrowReflowApplied);
            }

            // Sub-floor width (200px < 240px min reflow width) must activate horizontal scroll without exceeding maxW viewport
            const auto clSub = OklabNativeUi::ComputeCurvesDialogLayout(dpi, 200, 680);
            EXPECT(clSub.ValidateGeometry());
            EXPECT(clSub.narrowReflowApplied);
            EXPECT(clSub.clientWidth == 240);
            EXPECT(clSub.viewportWidth == 200);
            EXPECT(clSub.hScrollRequired);
            EXPECT(clSub.scrollRequired);

            const auto hlSub = OklabNativeUi::ComputeHueSatDialogLayout(dpi, 200, 680);
            EXPECT(hlSub.ValidateGeometry());
            EXPECT(hlSub.narrowReflowApplied);
            EXPECT(hlSub.clientWidth == 240);
            EXPECT(hlSub.viewportWidth == 200);
            EXPECT(hlSub.hScrollRequired);
            EXPECT(hlSub.scrollRequired);
        }

        // Live Win32 top-level dialogs under narrow work areas (producing ~300px, ~320px, ~360px max client width)
        const ScreenScenario narrowScreens[] = {
            {"Narrow300", {0, 0, 316, 720}},
            {"Narrow320", {0, 0, 336, 720}},
            {"Narrow360", {0, 0, 376, 720}},
        };
        const UINT liveNarrowDpis[] = {96u, 144u, 192u};
        std::printf("[INFO] X03 Ultra-Narrow Live Top-Level Verification:\n");
        for (const auto& sc : narrowScreens)
        {
            const int workW = OklabNativeUi::RectWidth(sc.workArea);
            const int workH = OklabNativeUi::RectHeight(sc.workArea);
            for (UINT dpi : liveNarrowDpis)
            {
                OklabNativeUi::CapturedBitmap cBmp, hBmp;
                OklabNativeUi::DialogMetricsReport cRep{}, hRep{};
                EXPECT(OklabNativeUi::RenderCurvesDialogConstrainedSelfTest(dpi, &sc.workArea, cState, 0, 2, hist, cBmp, cRep));
                EXPECT(cRep.actualWindowWidth <= workW);
                EXPECT(cRep.actualWindowHeight <= workH);
                EXPECT(cRep.actualClientWidth <= workW);
                EXPECT(cRep.actualClientWidth == cRep.layoutClientWidth);
                EXPECT(!cRep.hScrollEnabled);
                EXPECT(!cRep.scrollEnabled);
                EXPECT(cRep.allControlsInsideAndNonOverlapping);
                EXPECT(cRep.bottomButtonsInsideClient);
                EXPECT(cRep.bottomButtonsReachableAfterScroll);
                EXPECT(cRep.keyboardFocusTabStopsValid);
                EXPECT(CountDistinctColors(cBmp) > 25u);

                EXPECT(OklabNativeUi::RenderHueSatDialogConstrainedSelfTest(dpi, &sc.workArea, hState, 1, hBmp, hRep));
                EXPECT(hRep.actualWindowWidth <= workW);
                EXPECT(hRep.actualWindowHeight <= workH);
                EXPECT(hRep.actualClientWidth <= workW);
                EXPECT(hRep.actualClientWidth == hRep.layoutClientWidth);
                EXPECT(!hRep.hScrollEnabled);
                EXPECT(!hRep.scrollEnabled);
                EXPECT(hRep.allControlsInsideAndNonOverlapping);
                EXPECT(hRep.bottomButtonsInsideClient);
                EXPECT(hRep.bottomButtonsReachableAfterScroll);
                EXPECT(hRep.keyboardFocusTabStopsValid);
                EXPECT(CountDistinctColors(hBmp) > 120u);

                std::printf("  %-10s @%3u DPI: Curves win=%dx%d cli=%dx%d narrow=%d hScr=%d tabOk=%d | HueSat win=%dx%d cli=%dx%d narrow=%d hScr=%d tabOk=%d\n",
                    sc.label, dpi,
                    cRep.actualWindowWidth, cRep.actualWindowHeight, cRep.actualClientWidth, cRep.actualClientHeight,
                    cRep.narrowReflowApplied ? 1 : 0, cRep.hScrollEnabled ? 1 : 0, cRep.keyboardFocusTabStopsValid ? 1 : 0,
                    hRep.actualWindowWidth, hRep.actualWindowHeight, hRep.actualClientWidth, hRep.actualClientHeight,
                    hRep.narrowReflowApplied ? 1 : 0, hRep.hScrollEnabled ? 1 : 0, hRep.keyboardFocusTabStopsValid ? 1 : 0);

                if (outDir && *outDir && workW == 316 && dpi == 144u)
                {
                    const std::string cPath = std::string(outDir) + "/oklab_curves_narrow300_dpi144.bmp";
                    const std::string hPath = std::string(outDir) + "/oklab_huesat_narrow300_dpi144.bmp";
                    EXPECT(SaveBmp32(cPath.c_str(), cBmp));
                    EXPECT(SaveBmp32(hPath.c_str(), hBmp));
                }
            }
        }

        // Live Win32 extreme sub-floor narrow horizontal scroll fallback (workArea 216x720 -> maxClientW ~200 < 240)
        const RECT extremeNarrowWork{0, 0, 216, 720};
        OklabNativeUi::CapturedBitmap cBmp, hBmp;
        OklabNativeUi::DialogMetricsReport cRep{}, hRep{};
        EXPECT(OklabNativeUi::RenderCurvesDialogConstrainedSelfTest(144u, &extremeNarrowWork, cState, 0, 2, hist, cBmp, cRep));
        EXPECT(cRep.actualWindowWidth <= 216);
        EXPECT(cRep.actualClientWidth < cRep.layoutClientWidth);
        EXPECT(cRep.narrowReflowApplied);
        EXPECT(cRep.hScrollEnabled);
        EXPECT(cRep.maxScrollX > 0);
        EXPECT(cRep.allControlsInsideAndNonOverlapping);
        EXPECT(cRep.bottomButtonsReachableAfterScroll);
        EXPECT(cRep.keyboardFocusTabStopsValid);

        EXPECT(OklabNativeUi::RenderHueSatDialogConstrainedSelfTest(144u, &extremeNarrowWork, hState, 1, hBmp, hRep));
        EXPECT(hRep.actualWindowWidth <= 216);
        EXPECT(hRep.actualClientWidth < hRep.layoutClientWidth);
        EXPECT(hRep.narrowReflowApplied);
        EXPECT(hRep.hScrollEnabled);
        EXPECT(hRep.maxScrollX > 0);
        EXPECT(hRep.allControlsInsideAndNonOverlapping);
        EXPECT(hRep.bottomButtonsReachableAfterScroll);
        EXPECT(hRep.keyboardFocusTabStopsValid);

        std::printf("[INFO] X03 Extreme Sub-Floor HScroll (216x720 @144 DPI): Curves win=%dx%d cli=%dx%d contentW=%d maxScrX=%d reachOk=%d | HueSat win=%dx%d cli=%dx%d contentW=%d maxScrX=%d reachOk=%d\n",
            cRep.actualWindowWidth, cRep.actualWindowHeight, cRep.actualClientWidth, cRep.actualClientHeight,
            cRep.layoutClientWidth, cRep.maxScrollX, cRep.bottomButtonsReachableAfterScroll ? 1 : 0,
            hRep.actualWindowWidth, hRep.actualWindowHeight, hRep.actualClientWidth, hRep.actualClientHeight,
            hRep.layoutClientWidth, hRep.maxScrollX, hRep.bottomButtonsReachableAfterScroll ? 1 : 0);
    }
}
} // namespace

int main(int argc, char** argv)
{
    const char* outDir = nullptr;
    bool negativeControl = false;
    for (int i = 1; i < argc; ++i)
    {
        if (std::strcmp(argv[i], "--negative-control") == 0)
            negativeControl = true;
        else if (!outDir)
            outDir = argv[i];
    }

    if (negativeControl)
    {
        EXPECT(1 == 2); // Intentional failing check to verify assertions are live and return non-zero
        std::printf("[NEGATIVE-CONTROL] executed=%d failures=%d\n", gChecksExecuted, gFailures);
        return gFailures > 0 ? 1 : 0;
    }

    TestDpiLayoutsAllScales();
    TestCurveControlPointInteraction();
    TestHueRangeInteraction();
    TestOklabMathZeroRegression();
    TestWin32PreviewCheckboxAndModuleRegistration();
    TestLiveNativeDialogRendering(outDir);

    if (gFailures == 0)
    {
        std::printf("[PASS] oklab_native_dialog_tests: %d checks passed (0 DUI/Skia/SDL3 deps).\n", gChecksExecuted);
        return 0;
    }
    std::printf("[FAIL] oklab_native_dialog_tests: %d failure(s) out of %d checks.\n", gFailures, gChecksExecuted);
    return 1;
}
