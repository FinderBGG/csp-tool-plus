#include "OklabAdjustments.h"

#include "CspPlusCoreApi.h"
#include "CustomAdjustmentLayer.h"
#include "OklabCurvesMath.h"
#include "OklabHueSatMath.h"
#include "OklabNativeUi.h"

#include <CommCtrl.h>
#include <d2d1.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <windowsx.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "uxtheme.lib")
#pragma comment(lib, "comctl32.lib")

namespace OklabNativeUi
{
namespace
{
D2D1_COLOR_F ToD2DColor(COLORREF c, float alpha = 1.0f) noexcept
{
    return D2D1::ColorF(
        GetRValue(c) / 255.0f,
        GetGValue(c) / 255.0f,
        GetBValue(c) / 255.0f,
        alpha);
}

COLORREF BlendColor(COLORREF a, COLORREF b, float t) noexcept
{
    t = (std::clamp)(t, 0.0f, 1.0f);
    const auto lerpByte = [t](BYTE x, BYTE y) -> BYTE {
        return static_cast<BYTE>((std::clamp)(static_cast<int>(std::lround(x + (y - x) * t)), 0, 255));
    };
    return RGB(
        lerpByte(GetRValue(a), GetRValue(b)),
        lerpByte(GetGValue(a), GetGValue(b)),
        lerpByte(GetBValue(a), GetBValue(b)));
}

ID2D1Factory* GetD2DFactory() noexcept
{
    static ID2D1Factory* sFactory = []() -> ID2D1Factory* {
        ID2D1Factory* f = nullptr;
        const HRESULT hr = ::D2D1CreateFactory(D2D1_FACTORY_TYPE_MULTI_THREADED, &f);
        return SUCCEEDED(hr) ? f : nullptr;
    }();
    return sFactory;
}

ID2D1DCRenderTarget* GetThreadDCRenderTarget() noexcept
{
    struct ThreadTargetHolder
    {
        ID2D1DCRenderTarget* rt = nullptr;
        ~ThreadTargetHolder()
        {
            if (rt)
            {
                rt->Release();
                rt = nullptr;
            }
        }
    };
    static thread_local ThreadTargetHolder holder;
    if (!holder.rt)
    {
        ID2D1Factory* factory = GetD2DFactory();
        if (!factory)
            return nullptr;
        const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f,
            D2D1_RENDER_TARGET_USAGE_NONE,
            D2D1_FEATURE_LEVEL_DEFAULT);
        if (FAILED(factory->CreateDCRenderTarget(&props, &holder.rt)))
            holder.rt = nullptr;
    }
    return holder.rt;
}

void ResetThreadDCRenderTarget() noexcept
{
    // If D2DERR_RECREATE_TARGET occurs, next paint can recreate cleanly on a fresh target.
}

struct OffscreenDib
{
    HDC dc = nullptr;
    HBITMAP bmp = nullptr;
    HGDIOBJ oldBmp = nullptr;
    uint8_t* bits = nullptr;
    int width = 0;
    int height = 0;

    bool Create(HDC refDc, int w, int h) noexcept
    {
        if (w <= 0 || h <= 0)
            return false;
        dc = ::CreateCompatibleDC(refDc);
        if (!dc)
            return false;
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -h; // top-down
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void* rawBits = nullptr;
        bmp = ::CreateDIBSection(dc, &bmi, DIB_RGB_COLORS, &rawBits, nullptr, 0);
        if (!bmp || !rawBits)
        {
            Destroy();
            return false;
        }
        oldBmp = ::SelectObject(dc, bmp);
        bits = static_cast<uint8_t*>(rawBits);
        width = w;
        height = h;
        return true;
    }

    void Destroy() noexcept
    {
        if (dc && oldBmp)
            ::SelectObject(dc, oldBmp);
        if (bmp)
            ::DeleteObject(bmp);
        if (dc)
            ::DeleteDC(dc);
        dc = nullptr;
        bmp = nullptr;
        oldBmp = nullptr;
        bits = nullptr;
        width = 0;
        height = 0;
    }

    ~OffscreenDib() { Destroy(); }
};

template <typename DrawFn>
bool RenderWithD2DDoubleBuffer(HDC targetDc, int width, int height, DrawFn&& drawFn) noexcept
{
    if (!targetDc || width <= 0 || height <= 0)
        return false;
    OffscreenDib dib;
    if (!dib.Create(targetDc, width, height))
        return false;

    ID2D1DCRenderTarget* rt = GetThreadDCRenderTarget();
    if (!rt)
        return false;

    const RECT bindRect{0, 0, width, height};
    if (FAILED(rt->BindDC(dib.dc, &bindRect)))
        return false;

    rt->BeginDraw();
    drawFn(rt);
    const HRESULT hr = rt->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET)
    {
        ResetThreadDCRenderTarget();
        return false;
    }
    if (FAILED(hr))
        return false;

    ::BitBlt(targetDc, 0, 0, width, height, dib.dc, 0, 0, SRCCOPY);
    return true;
}

template <typename ComT>
void SafeRelease(ComT*& p) noexcept
{
    if (p)
    {
        p->Release();
        p = nullptr;
    }
}
} // namespace

bool RenderCurvesCanvasD2D(HDC targetDc, int width, int height, UINT dpi,
    const OklabCurvesMath::CurveState& state, size_t activeChannel, size_t selectedIndex,
    const std::array<float, kHistBins>& hist, const CspPlus::NativeThemeColors& theme) noexcept
{
    if (width < 32 || height < 32)
        return false;

    return RenderWithD2DDoubleBuffer(targetDc, width, height, [&](ID2D1DCRenderTarget* rt) {
        const RECT plot = CurveInteractionController::PlotRect(width, height, dpi);
        const float pw = static_cast<float>((std::max)(1, RectWidth(plot)));
        const float ph = static_cast<float>((std::max)(1, RectHeight(plot)));
        const float px1 = static_cast<float>((std::max)(1, ScaleDpi(1, dpi)));

        const D2D1_COLOR_F outerBg = theme.isDark
            ? D2D1::ColorF(34 / 255.0f, 34 / 255.0f, 38 / 255.0f, 1.0f)
            : ToD2DColor(theme.panelBg);
        const D2D1_COLOR_F plotBg = theme.isDark
            ? D2D1::ColorF(24 / 255.0f, 24 / 255.0f, 28 / 255.0f, 1.0f)
            : D2D1::ColorF(0.95f, 0.95f, 0.96f, 1.0f);
        const D2D1_COLOR_F borderCol = ToD2DColor(theme.border);
        const D2D1_COLOR_F gridCol = theme.isDark
            ? D2D1::ColorF(56 / 255.0f, 56 / 255.0f, 64 / 255.0f, 1.0f)
            : D2D1::ColorF(0.80f, 0.80f, 0.83f, 1.0f);
        const D2D1_COLOR_F diagCol = theme.isDark
            ? D2D1::ColorF(92 / 255.0f, 92 / 255.0f, 106 / 255.0f, 1.0f)
            : D2D1::ColorF(0.65f, 0.65f, 0.70f, 1.0f);

        rt->Clear(outerBg);

        ID2D1SolidColorBrush* brush = nullptr;
        if (FAILED(rt->CreateSolidColorBrush(plotBg, &brush)))
            return;

        const D2D1_RECT_F plotRf = D2D1::RectF(
            static_cast<float>(plot.left), static_cast<float>(plot.top),
            static_cast<float>(plot.right), static_cast<float>(plot.bottom));

        rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
        rt->FillRectangle(plotRf, brush);

        // 4x4 grid lines
        brush->SetColor(gridCol);
        for (int i = 1; i < 4; ++i)
        {
            const float gx = std::round(plotRf.left + pw * (i / 4.0f)) + 0.5f;
            const float gy = std::round(plotRf.top + ph * (i / 4.0f)) + 0.5f;
            rt->DrawLine(D2D1::Point2F(gx, plotRf.top), D2D1::Point2F(gx, plotRf.bottom), brush, px1);
            rt->DrawLine(D2D1::Point2F(plotRf.left, gy), D2D1::Point2F(plotRf.right, gy), brush, px1);
        }

        // Channel accent & histogram colors
        const size_t ch = (activeChannel < OklabCurvesMath::kChannelCount) ? activeChannel : 0u;
        const std::array<D2D1_COLOR_F, OklabCurvesMath::kChannelCount> curveColors{
            D2D1::ColorF(238 / 255.0f, 238 / 255.0f, 242 / 255.0f, 1.0f), // L
            D2D1::ColorF(244 / 255.0f, 178 / 255.0f, 72 / 255.0f, 1.0f),  // C
            D2D1::ColorF(232 / 255.0f, 104 / 255.0f, 124 / 255.0f, 1.0f), // a
            D2D1::ColorF(108 / 255.0f, 176 / 255.0f, 242 / 255.0f, 1.0f)  // b
        };
        const std::array<D2D1_COLOR_F, OklabCurvesMath::kChannelCount> histColors{
            D2D1::ColorF(180 / 255.0f, 185 / 255.0f, 200 / 255.0f, 0.34f),
            D2D1::ColorF(220 / 255.0f, 165 / 255.0f, 70 / 255.0f, 0.34f),
            D2D1::ColorF(210 / 255.0f, 95 / 255.0f, 115 / 255.0f, 0.34f),
            D2D1::ColorF(95 / 255.0f, 155 / 255.0f, 220 / 255.0f, 0.34f)
        };

        // Live source histogram backdrop
        brush->SetColor(histColors[ch]);
        for (size_t i = 0; i < kHistBins; ++i)
        {
            if (hist[i] <= 0.005f)
                continue;
            const float x0 = plotRf.left + std::floor(pw * static_cast<float>(i) / static_cast<float>(kHistBins));
            const float x1 = (std::max)(x0 + 1.0f,
                plotRf.left + std::ceil(pw * static_cast<float>(i + 1) / static_cast<float>(kHistBins)));
            const float h = std::round(hist[i] * ph * 0.85f);
            rt->FillRectangle(D2D1::RectF(x0, plotRf.bottom - h, x1, plotRf.bottom), brush);
        }

        // Plot border
        brush->SetColor(borderCol);
        rt->DrawRectangle(D2D1::RectF(plotRf.left + 0.5f, plotRf.top + 0.5f,
            plotRf.right - 0.5f, plotRf.bottom - 0.5f), brush, px1);

        // Smooth anti-aliased identity diagonal + spline + control points
        rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        brush->SetColor(diagCol);
        rt->DrawLine(D2D1::Point2F(plotRf.left, plotRf.bottom),
            D2D1::Point2F(plotRf.right, plotRf.top), brush, px1);

        const auto& pts = state.channels[ch];
        const auto lut = OklabCurvesMath::BuildChannelLut(pts);
        const float strokeW = static_cast<float>((std::max)(2, ScaleDpi(2, dpi)));

        ID2D1PathGeometry* pathGeom = nullptr;
        ID2D1Factory* factory = GetD2DFactory();
        if (factory && SUCCEEDED(factory->CreatePathGeometry(&pathGeom)))
        {
            ID2D1GeometrySink* sink = nullptr;
            if (SUCCEEDED(pathGeom->Open(&sink)))
            {
                constexpr int segs = 160;
                sink->BeginFigure(
                    D2D1::Point2F(plotRf.left, plotRf.bottom - OklabCurvesMath::SampleLut(lut, 0.0f) * ph),
                    D2D1_FIGURE_BEGIN_HOLLOW);
                for (int s = 1; s <= segs; ++s)
                {
                    const float t = static_cast<float>(s) / static_cast<float>(segs);
                    sink->AddLine(D2D1::Point2F(
                        plotRf.left + t * pw,
                        plotRf.bottom - OklabCurvesMath::SampleLut(lut, t) * ph));
                }
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
                sink->Close();
                SafeRelease(sink);
            }
            brush->SetColor(curveColors[ch]);
            rt->DrawGeometry(pathGeom, brush, strokeW);
            SafeRelease(pathGeom);
        }

        // Control points
        const size_t sel = (selectedIndex < pts.size()) ? selectedIndex : 0u;
        const float selR = static_cast<float>(ScaleDpi(6, dpi));
        const float normR = static_cast<float>(ScaleDpi(4, dpi));
        const float ringW = static_cast<float>((std::max)(1.5f, ScaleDpi(15, dpi) / 10.0f));
        for (size_t i = 0; i < pts.size(); ++i)
        {
            const POINT sp = CurveInteractionController::PointToPixel(plot, pts[i]);
            const D2D1_ELLIPSE ell = D2D1::Ellipse(
                D2D1::Point2F(static_cast<float>(sp.x), static_cast<float>(sp.y)),
                i == sel ? selR : normR,
                i == sel ? selR : normR);
            if (i == sel)
            {
                brush->SetColor(ToD2DColor(theme.accent));
                rt->FillEllipse(ell, brush);
                brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f));
                rt->DrawEllipse(ell, brush, ringW);
            }
            else
            {
                brush->SetColor(plotBg);
                rt->FillEllipse(ell, brush);
                brush->SetColor(curveColors[ch]);
                rt->DrawEllipse(ell, brush, ringW);
            }
        }

        SafeRelease(brush);
    });
}

bool RenderHueRangeD2D(HDC targetDc, int width, int height, UINT dpi,
    const OklabHueSatMath::HueSatState& state, size_t activeBand,
    const CspPlus::NativeThemeColors& theme) noexcept
{
    if (width < 40 || height < 40)
        return false;

    return RenderWithD2DDoubleBuffer(targetDc, width, height, [&](ID2D1DCRenderTarget* rt) {
        const int padX = ScaleDpi(8, dpi);
        const int left = padX;
        const int right = (std::max)(left + 1, width - padX);
        const int w = (std::max)(1, right - left);
        const int topBarY0 = ScaleDpi(4, dpi);
        const int topBarY1 = topBarY0 + ScaleDpi(18, dpi);
        const int midY0 = topBarY1 + ScaleDpi(3, dpi);
        const int midY1 = midY0 + ScaleDpi(24, dpi);
        const int botBarY0 = midY1 + ScaleDpi(3, dpi);
        const int botBarY1 = (std::min)(height - ScaleDpi(4, dpi), botBarY0 + ScaleDpi(18, dpi));
        const float px1 = static_cast<float>((std::max)(1, ScaleDpi(1, dpi)));

        rt->Clear(ToD2DColor(theme.panelBg));
        rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);

        ID2D1SolidColorBrush* brush = nullptr;
        if (FAILED(rt->CreateSolidColorBrush(ToD2DColor(theme.border), &brush)))
            return;

        const auto compiled = OklabHueSatMath::CompiledHueSat::Build(state);

        // Source (top) and transformed output (bottom) OKLab hue spectra
        const int step = (w > 320) ? 2 : 1;
        auto toByte = [](float v) -> uint8_t {
            if (!std::isfinite(v) || v <= 0.0f) return 0;
            if (v >= 1.0f) return 255;
            return static_cast<uint8_t>((std::clamp)(static_cast<int>(std::lround(v * 255.0f)), 0, 255));
        };
        for (int dx = 0; dx < w; dx += step)
        {
            const float hNorm = static_cast<float>(dx) / static_cast<float>(w);
            const ok_color::RGB srcRgb = ok_color::okhsl_to_srgb({hNorm, 0.85f, 0.56f});
            const uint8_t sr = toByte(srcRgb.r), sg = toByte(srcRgb.g), sb = toByte(srcRgb.b);
            const float x0 = static_cast<float>(left + dx);
            const float x1 = static_cast<float>((std::min)(right, left + dx + step));

            brush->SetColor(D2D1::ColorF(sr / 255.0f, sg / 255.0f, sb / 255.0f, 1.0f));
            rt->FillRectangle(D2D1::RectF(x0, static_cast<float>(topBarY0), x1, static_cast<float>(topBarY1)), brush);

            const uint8_t bgrIn[3]{sb, sg, sr};
            uint8_t bgrOut[3]{};
            compiled.TransformBgrPixel(bgrOut, bgrIn);
            brush->SetColor(D2D1::ColorF(bgrOut[2] / 255.0f, bgrOut[1] / 255.0f, bgrOut[0] / 255.0f, 1.0f));
            rt->FillRectangle(D2D1::RectF(x0, static_cast<float>(botBarY0), x1, static_cast<float>(botBarY1)), brush);
        }

        brush->SetColor(ToD2DColor(theme.border));
        rt->DrawRectangle(D2D1::RectF(static_cast<float>(left) + 0.5f, static_cast<float>(topBarY0) + 0.5f,
            static_cast<float>(right) - 0.5f, static_cast<float>(topBarY1) - 0.5f), brush, px1);
        rt->DrawRectangle(D2D1::RectF(static_cast<float>(left) + 0.5f, static_cast<float>(botBarY0) + 0.5f,
            static_cast<float>(right) - 0.5f, static_cast<float>(botBarY1) - 0.5f), brush, px1);

        // Middle cyclic range track
        const D2D1_COLOR_F trackBg = theme.isDark
            ? D2D1::ColorF(28 / 255.0f, 28 / 255.0f, 32 / 255.0f, 1.0f)
            : D2D1::ColorF(0.86f, 0.86f, 0.88f, 1.0f);
        brush->SetColor(trackBg);
        rt->FillRectangle(D2D1::RectF(static_cast<float>(left), static_cast<float>(midY0),
            static_cast<float>(right), static_cast<float>(midY1)), brush);

        if (!state.colorize && activeBand >= 1 && activeBand <= OklabHueSatMath::kColorBandCount)
        {
            const auto& r = state.ranges[activeBand - 1];
            auto drawCyclicSpan = [&](int fromDeg, int toDeg, int y0, int y1, D2D1_COLOR_F col) {
                const int span = OklabHueSatMath::CyclicSpan(fromDeg, toDeg);
                if (span <= 0) return;
                brush->SetColor(col);
                const int end = fromDeg + span;
                if (end <= 360)
                {
                    const int x0 = left + (fromDeg * w) / 360;
                    const int x1 = left + (end * w) / 360;
                    rt->FillRectangle(D2D1::RectF(static_cast<float>(x0), static_cast<float>(y0),
                        static_cast<float>((std::max)(x0 + 1, x1)), static_cast<float>(y1)), brush);
                }
                else
                {
                    const int x0 = left + (fromDeg * w) / 360;
                    const int xWrap = left + ((end - 360) * w) / 360;
                    rt->FillRectangle(D2D1::RectF(static_cast<float>(x0), static_cast<float>(y0),
                        static_cast<float>(right), static_cast<float>(y1)), brush);
                    rt->FillRectangle(D2D1::RectF(static_cast<float>(left), static_cast<float>(y0),
                        static_cast<float>((std::max)(left + 1, xWrap)), static_cast<float>(y1)), brush);
                }
            };

            const int falloffInset = ScaleDpi(6, dpi);
            const int innerInset = ScaleDpi(3, dpi);
            const D2D1_COLOR_F falloffCol = ToD2DColor(BlendColor(theme.accent, theme.controlBg, 0.45f), 0.72f);
            const D2D1_COLOR_F innerCol = ToD2DColor(theme.accent, 1.0f);
            drawCyclicSpan(r.outerLow, r.innerLow, midY0 + falloffInset, midY1 - falloffInset, falloffCol);
            drawCyclicSpan(r.innerHigh, r.outerHigh, midY0 + falloffInset, midY1 - falloffInset, falloffCol);
            drawCyclicSpan(r.innerLow, r.innerHigh, midY0 + innerInset, midY1 - innerInset, innerCol);

            const int halfHandle = (std::max)(2, ScaleDpi(2, dpi));
            const std::array<int, 4> handles{r.outerLow, r.innerLow, r.innerHigh, r.outerHigh};
            for (int i = 0; i < 4; ++i)
            {
                const int hx = left + (handles[static_cast<size_t>(i)] * w) / 360;
                const bool inner = (i == 1 || i == 2);
                brush->SetColor(inner
                    ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f)
                    : D2D1::ColorF(0.78f, 0.84f, 0.92f, 1.0f));
                rt->FillRectangle(D2D1::RectF(
                    static_cast<float>(hx - halfHandle), static_cast<float>(midY0 + 1),
                    static_cast<float>(hx + halfHandle + 1), static_cast<float>(midY1 - 1)), brush);
            }
        }

        SafeRelease(brush);
    });
}

bool RenderDarkSliderD2D(HDC targetDc, int width, int height, UINT dpi,
    int minVal, int maxVal, int value, bool hovered, bool dragging, bool disabled,
    const CspPlus::NativeThemeColors& theme) noexcept
{
    if (width < 16 || height < 10 || maxVal <= minVal)
        return false;

    return RenderWithD2DDoubleBuffer(targetDc, width, height, [&](ID2D1DCRenderTarget* rt) {
        rt->Clear(ToD2DColor(theme.windowBg));
        rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

        ID2D1SolidColorBrush* brush = nullptr;
        if (FAILED(rt->CreateSolidColorBrush(ToD2DColor(theme.controlBg), &brush)))
            return;

        const float padX = static_cast<float>(ScaleDpi(9, dpi));
        const float trackLeft = padX;
        const float trackRight = (std::max)(trackLeft + 4.0f, static_cast<float>(width) - padX);
        const float trackW = trackRight - trackLeft;
        const float cy = static_cast<float>(height) * 0.5f;
        const float trackH = static_cast<float>((std::max)(4, ScaleDpi(5, dpi)));
        const float trackR = trackH * 0.5f;

        // Track background
        const D2D1_ROUNDED_RECT trackRr = D2D1::RoundedRect(
            D2D1::RectF(trackLeft, cy - trackH * 0.5f, trackRight, cy + trackH * 0.5f),
            trackR, trackR);
        brush->SetColor(ToD2DColor(BlendColor(theme.controlBg, RGB(0, 0, 0), 0.25f)));
        rt->FillRoundedRectangle(trackRr, brush);

        const float normVal = static_cast<float>((std::clamp)(value, minVal, maxVal) - minVal) /
            static_cast<float>(maxVal - minVal);
        const float thumbX = trackLeft + normVal * trackW;

        // Fill active span from 0 (if 0 is inside range) or from minVal
        const float zeroNorm = (minVal < 0 && maxVal > 0)
            ? static_cast<float>(-minVal) / static_cast<float>(maxVal - minVal)
            : 0.0f;
        const float zeroX = trackLeft + zeroNorm * trackW;
        const float fillLeft = (std::min)(zeroX, thumbX);
        const float fillRight = (std::max)(zeroX, thumbX);
        if (fillRight - fillLeft > 0.5f)
        {
            const COLORREF activeCol = disabled ? theme.border : theme.accent;
            brush->SetColor(ToD2DColor(activeCol));
            rt->FillRoundedRectangle(D2D1::RoundedRect(
                D2D1::RectF(fillLeft, cy - trackH * 0.5f, fillRight, cy + trackH * 0.5f),
                trackR, trackR), brush);
        }

        // Center zero tick mark
        if (minVal < 0 && maxVal > 0)
        {
            brush->SetColor(ToD2DColor(theme.border));
            const float tickH = static_cast<float>(ScaleDpi(4, dpi));
            rt->DrawLine(
                D2D1::Point2F(zeroX, cy + trackH * 0.5f + 1.0f),
                D2D1::Point2F(zeroX, cy + trackH * 0.5f + tickH),
                brush, static_cast<float>((std::max)(1, ScaleDpi(1, dpi))));
        }

        // Track border
        brush->SetColor(ToD2DColor(theme.border, 0.7f));
        rt->DrawRoundedRectangle(trackRr, brush, static_cast<float>((std::max)(1, ScaleDpi(1, dpi))));

        // Circular thumb
        const float thumbR = static_cast<float>(ScaleDpi(dragging ? 7 : 6, dpi));
        const D2D1_ELLIPSE thumbEll = D2D1::Ellipse(D2D1::Point2F(thumbX, cy), thumbR, thumbR);
        COLORREF thumbFill = theme.textPrimary;
        if (disabled) thumbFill = theme.textMuted;
        else if (dragging) thumbFill = theme.accent;
        else if (hovered) thumbFill = BlendColor(theme.textPrimary, theme.accent, 0.30f);

        brush->SetColor(ToD2DColor(thumbFill));
        rt->FillEllipse(thumbEll, brush);
        brush->SetColor(ToD2DColor(dragging ? RGB(255, 255, 255) : theme.border));
        rt->DrawEllipse(thumbEll, brush, static_cast<float>((std::max)(1, ScaleDpi(1, dpi))));

        SafeRelease(brush);
    });
}
} // namespace OklabNativeUi

namespace OklabAdjustments
{
namespace
{
using CustomAdjustmentLayer::AdjustmentLayer;
using CustomAdjustmentLayer::Parameters;
using CustomAdjustmentLayer::PixelRow;
using CustomAdjustmentLayer::Preview;
using CustomAdjustmentLayer::RowRenderer;
using CustomAdjustmentLayer::SourceColor;
using CustomAdjustmentLayer::SourceRowObserver;

constexpr UINT kMsgSliderChanged = WM_APP + 0x201;
constexpr UINT_PTR kCurvesHistTimerId = 0x4F4B01;
constexpr UINT_PTR kHueSatSampleTimerId = 0x4F4B02;
constexpr UINT_PTR kHoverBtnSubclassId = 0x4F4B10;
constexpr UINT_PTR kDarkCheckSubclassId = 0x4F4B11;

constexpr wchar_t kCurveCanvasClass[] = L"CSPToolPLUS.OklabCurveCanvas.1";
constexpr wchar_t kHueRangeClass[]    = L"CSPToolPLUS.OklabHueRange.1";
constexpr wchar_t kDarkSliderClass[]  = L"CSPToolPLUS.OklabDarkSlider.1";
constexpr wchar_t kCurvesDlgClass[]   = L"CSPToolPLUS.OklabCurvesDialog.1";
constexpr wchar_t kHueSatDlgClass[]   = L"CSPToolPLUS.OklabHueSatDialog.1";

bool IsChineseLang(LANGID lang) noexcept { return PRIMARYLANGID(lang) == LANG_CHINESE; }
bool IsJapaneseLang(LANGID lang) noexcept { return PRIMARYLANGID(lang) == LANG_JAPANESE; }

std::wstring LangStr(const wchar_t* id, const wchar_t* fallback)
{
    const wchar_t* s = CspPlus::CspPlusStrings::Get(id, nullptr);
    return (s && *s) ? std::wstring(s) : std::wstring(fallback ? fallback : L"");
}

std::optional<int> ParseIntStrict(const std::wstring& text)
{
    if (text.empty())
        return std::nullopt;
    const wchar_t* start = text.c_str();
    while (*start == L' ' || *start == L'\t') ++start;
    if (!*start) return std::nullopt;
    wchar_t* end = nullptr;
    const long v = std::wcstol(start, &end, 10);
    if (end == start) return std::nullopt;
    while (*end == L' ' || *end == L'\t') ++end;
    if (*end != 0) return std::nullopt;
    return static_cast<int>(v);
}

std::wstring GetEditText(HWND edit)
{
    if (!edit || !::IsWindow(edit))
        return {};
    const int len = ::GetWindowTextLengthW(edit);
    if (len <= 0)
        return {};
    std::wstring buf(static_cast<size_t>(len) + 1, L'\0');
    const int got = ::GetWindowTextW(edit, buf.data(), len + 1);
    buf.resize(static_cast<size_t>((std::max)(0, got)));
    return buf;
}

UINT QueryWindowDpi(HWND hwnd) noexcept
{
    using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
    static const auto pGetDpiForWindow = reinterpret_cast<GetDpiForWindowFn>(
        ::GetProcAddress(::GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
    if (pGetDpiForWindow && hwnd)
    {
        const UINT d = pGetDpiForWindow(hwnd);
        if (d >= 48u && d <= 480u)
            return d;
    }
    HDC dc = ::GetDC(hwnd);
    const int logY = dc ? ::GetDeviceCaps(dc, LOGPIXELSY) : 96;
    if (dc) ::ReleaseDC(hwnd, dc);
    return (logY >= 48 && logY <= 480) ? static_cast<UINT>(logY) : 96u;
}

BOOL AdjustWindowRectForTargetDpi(RECT* rc, DWORD style, BOOL hasMenu, DWORD exStyle, UINT dpi) noexcept
{
    if (!rc) return FALSE;
    using AdjustWindowRectExForDpiFn = BOOL(WINAPI*)(LPRECT, DWORD, BOOL, DWORD, UINT);
    static const auto pAdjustForDpi = reinterpret_cast<AdjustWindowRectExForDpiFn>(
        ::GetProcAddress(::GetModuleHandleW(L"user32.dll"), "AdjustWindowRectExForDpi"));
    const UINT safeDpi = (dpi >= 48u && dpi <= 480u) ? dpi : 96u;
    if (pAdjustForDpi)
        return pAdjustForDpi(rc, style, hasMenu, exStyle, safeDpi);
    return ::AdjustWindowRectEx(rc, style, hasMenu, exStyle);
}

UINT QueryEffectiveNonClientDpi(HWND owner) noexcept
{
    // Determine actual thread DPI awareness to match OS non-client frame scaling
    using GetThreadDpiCtxFn = HANDLE(WINAPI*)(void);
    using GetAwarenessFn = int(WINAPI*)(HANDLE);
    HMODULE u32 = ::GetModuleHandleW(L"user32.dll");
    const auto pGetCtx = reinterpret_cast<GetThreadDpiCtxFn>(::GetProcAddress(u32, "GetThreadDpiAwarenessContext"));
    const auto pGetAw = reinterpret_cast<GetAwarenessFn>(::GetProcAddress(u32, "GetAwarenessFromDpiAwarenessContext"));
    if (pGetCtx && pGetAw)
    {
        const int mode = pGetAw(pGetCtx());
        if (mode == 0) // DPI_AWARENESS_UNAWARE -> Windows always draws NC frame at 96 DPI
            return 96u;
    }
    return QueryWindowDpi(owner);
}

void SyncWindowClientSizeExact(HWND hwnd, int reqClientW, int reqClientH, int maxWinW, int maxWinH) noexcept
{
    if (!hwnd || !::IsWindow(hwnd)) return;
    RECT wr{}, cr{};
    if (!::GetWindowRect(hwnd, &wr) || !::GetClientRect(hwnd, &cr)) return;
    const int curWinW = static_cast<int>(wr.right - wr.left);
    const int curWinH = static_cast<int>(wr.bottom - wr.top);
    const int curCliW = static_cast<int>(cr.right - cr.left);
    const int curCliH = static_cast<int>(cr.bottom - cr.top);
    if (curCliW == reqClientW && curCliH == reqClientH)
        return;
    const int ncW = (std::max)(0, curWinW - curCliW);
    const int ncH = (std::max)(0, curWinH - curCliH);
    int targetWinW = reqClientW + ncW;
    int targetWinH = reqClientH + ncH;
    if (maxWinW > 0 && targetWinW > maxWinW) targetWinW = maxWinW;
    if (maxWinH > 0 && targetWinH > maxWinH) targetWinH = maxWinH;
    ::SetWindowPos(hwnd, nullptr, 0, 0, targetWinW, targetWinH,
        SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

int QuerySystemMetricForDpi(int index, UINT dpi) noexcept
{
    using GetSystemMetricsForDpiFn = int(WINAPI*)(int, UINT);
    static const auto pGetMetricsForDpi = reinterpret_cast<GetSystemMetricsForDpiFn>(
        ::GetProcAddress(::GetModuleHandleW(L"user32.dll"), "GetSystemMetricsForDpi"));
    const UINT safeDpi = (dpi >= 48u && dpi <= 480u) ? dpi : 96u;
    if (pGetMetricsForDpi)
        return pGetMetricsForDpi(index, safeDpi);
    return ::GetSystemMetrics(index);
}

RECT QueryWorkAreaForWindow(HWND owner) noexcept
{
    HMONITOR mon = (owner && ::IsWindow(owner))
        ? ::MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST)
        : ::MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (mon && ::GetMonitorInfoW(mon, &mi))
        return mi.rcWork;
    RECT wa{};
    if (::SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0))
        return wa;
    return RECT{0, 0, ::GetSystemMetrics(SM_CXSCREEN), ::GetSystemMetrics(SM_CYSCREEN)};
}

void QueryThreadDpiAwarenessName(char* out, size_t cap) noexcept
{
    if (!out || cap == 0) return;
    using GetThreadDpiCtxFn = HANDLE(WINAPI*)(void);
    using GetAwarenessFn = int(WINAPI*)(HANDLE);
    using AreDpiCtxEqualFn = BOOL(WINAPI*)(HANDLE, HANDLE);
    HMODULE u32 = ::GetModuleHandleW(L"user32.dll");
    const auto pGetCtx = reinterpret_cast<GetThreadDpiCtxFn>(::GetProcAddress(u32, "GetThreadDpiAwarenessContext"));
    const auto pGetAw = reinterpret_cast<GetAwarenessFn>(::GetProcAddress(u32, "GetAwarenessFromDpiAwarenessContext"));
    const auto pEq = reinterpret_cast<AreDpiCtxEqualFn>(::GetProcAddress(u32, "AreDpiAwarenessContextsEqual"));
    const char* name = "Unknown";
    if (pGetCtx)
    {
        HANDLE ctx = pGetCtx();
        if (pEq && pEq(ctx, reinterpret_cast<HANDLE>(static_cast<INT_PTR>(-4))))
            name = "PerMonitorAwareV2";
        else if (pGetAw)
        {
            switch (pGetAw(ctx))
            {
            case 0: name = "Unaware"; break;
            case 1: name = "SystemAware"; break;
            case 2: name = "PerMonitorAware"; break;
            default: name = "Unknown"; break;
            }
        }
    }
    std::snprintf(out, cap, "%s", name);
}

// Scoped thread-local override for WM_GETMINMAXINFO during CreateWindowExW (which fires
// WM_GETMINMAXINFO before WM_NCCREATE). Used strictly for offscreen fixed-canvas DPI benchmarks
// and simulated high-resolution monitor tests so a 1024x768 CI runner's SM_CYMAXTRACK never
// distorts a simulated 1920x1080/4K test or fixed-canvas benchmark.
thread_local SIZE gPendingMaxTrackFloor{0, 0};

struct ScopedMaxTrackFloor
{
    SIZE prev{};
    explicit ScopedMaxTrackFloor(int minMaxW, int minMaxH) noexcept : prev(gPendingMaxTrackFloor)
    {
        gPendingMaxTrackFloor = {minMaxW, minMaxH};
    }
    ~ScopedMaxTrackFloor() noexcept
    {
        gPendingMaxTrackFloor = prev;
    }
};

void ApplyDarkTitleBar(HWND hwnd, bool isDark) noexcept
{
    if (!hwnd) return;
    const BOOL darkFlag = isDark ? TRUE : FALSE;
    // Attribute 20 on Win10 2004+ / Win11; attribute 19 on Win10 1809-1909
    if (FAILED(::DwmSetWindowAttribute(hwnd, 20, &darkFlag, sizeof(darkFlag))))
        ::DwmSetWindowAttribute(hwnd, 19, &darkFlag, sizeof(darkFlag));
}

HFONT CreateUiFont(int pixelHeight, LANGID lang, bool bold = false) noexcept
{
    const wchar_t* face = L"Segoe UI";
    if (IsChineseLang(lang)) face = L"Microsoft YaHei UI";
    else if (IsJapaneseLang(lang)) face = L"Yu Gothic UI";
    return ::CreateFontW(
        -pixelHeight, 0, 0, 0, bold ? FW_SEMIBOLD : FW_NORMAL,
        FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_SWISS, face);
}

COLORREF ShadeColor(COLORREF base, float factor) noexcept
{
    const auto sc = [factor](BYTE c) -> BYTE {
        return static_cast<BYTE>((std::clamp)(static_cast<int>(std::lround(c * factor)), 0, 255));
    };
    return RGB(sc(GetRValue(base)), sc(GetGValue(base)), sc(GetBValue(base)));
}

COLORREF MixColor(COLORREF a, COLORREF b, float t) noexcept
{
    t = (std::clamp)(t, 0.0f, 1.0f);
    const auto m = [t](BYTE x, BYTE y) -> BYTE {
        return static_cast<BYTE>((std::clamp)(static_cast<int>(std::lround(x + (y - x) * t)), 0, 255));
    };
    return RGB(m(GetRValue(a), GetRValue(b)), m(GetGValue(a), GetGValue(b)), m(GetBValue(a), GetBValue(b)));
}

// ============================================================================
// Reusable Native Dark-Theme Owner-Draw Button & Checkbox Helpers
// ============================================================================

struct OwnerButtonState
{
    bool selected = false;
    bool primaryAccent = false;
    bool hovered = false;
    int pickerGlyph = 0; // 0=text, 1=eyedropper, 2=eyedropper+, 3=eyedropper-
};

LRESULT CALLBACK HoverButtonSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
    UINT_PTR id, DWORD_PTR refData)
{
    auto* st = reinterpret_cast<OwnerButtonState*>(refData);
    if (msg == WM_MOUSEMOVE && st && !st->hovered)
    {
        st->hovered = true;
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
        ::TrackMouseEvent(&tme);
        ::InvalidateRect(hwnd, nullptr, FALSE);
    }
    else if (msg == WM_MOUSELEAVE && st)
    {
        st->hovered = false;
        ::InvalidateRect(hwnd, nullptr, FALSE);
    }
    else if (msg == WM_NCDESTROY)
    {
        ::RemoveWindowSubclass(hwnd, HoverButtonSubclassProc, id);
    }
    return ::DefSubclassProc(hwnd, msg, wp, lp);
}

void DrawDarkButton(const DRAWITEMSTRUCT& dis, const OwnerButtonState& st,
    const CspPlus::NativeThemeColors& theme, UINT dpi, HFONT font) noexcept
{
    HDC dc = dis.hDC;
    const RECT rc = dis.rcItem;
    const bool disabled = (dis.itemState & ODS_DISABLED) != 0;
    const bool pressed = (dis.itemState & ODS_SELECTED) != 0;
    const bool accent = st.selected || st.primaryAccent;

    COLORREF bg = theme.controlBg;
    COLORREF border = theme.border;
    COLORREF textCol = theme.textPrimary;

    if (disabled)
    {
        bg = MixColor(theme.panelBg, theme.controlBg, 0.35f);
        border = MixColor(theme.panelBg, theme.border, 0.50f);
        textCol = theme.textMuted;
    }
    else if (accent)
    {
        bg = pressed ? ShadeColor(theme.accent, 0.80f)
            : (st.hovered ? MixColor(theme.accent, RGB(255, 255, 255), 0.14f) : theme.accent);
        border = MixColor(theme.accent, RGB(255, 255, 255), 0.18f);
        textCol = RGB(255, 255, 255);
    }
    else
    {
        if (pressed) bg = ShadeColor(theme.controlBg, 0.80f);
        else if (st.hovered) bg = MixColor(theme.controlBg, RGB(255, 255, 255), 0.10f);
    }

    const int rad = OklabNativeUi::ScaleDpi(4, dpi);
    HBRUSH fillBr = ::CreateSolidBrush(bg);
    HPEN borderPen = ::CreatePen(PS_SOLID, (std::max)(1, OklabNativeUi::ScaleDpi(1, dpi)), border);
    HGDIOBJ oldBr = ::SelectObject(dc, fillBr);
    HGDIOBJ oldPen = ::SelectObject(dc, borderPen);

    ::RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, rad, rad);

    ::SelectObject(dc, oldBr);
    ::SelectObject(dc, oldPen);
    ::DeleteObject(fillBr);
    ::DeleteObject(borderPen);

    if (st.pickerGlyph != 0)
    {
        // Crisp vector eyedropper icon (+ optional '+' or '-')
        const int cx = (rc.left + rc.right) / 2;
        const int cy = (rc.top + rc.bottom) / 2;
        const int u = (std::max)(1, OklabNativeUi::ScaleDpi(1, dpi));
        HPEN pen = ::CreatePen(PS_SOLID, (std::max)(1, u * 2), textCol);
        HGDIOBJ prevPen = ::SelectObject(dc, pen);

        // Diagonal dropper body from bottom-left tip to top-right bulb
        ::MoveToEx(dc, cx - 6 * u, cy + 5 * u, nullptr);
        ::LineTo(dc, cx + 2 * u, cy - 3 * u);
        // Collar bar
        ::MoveToEx(dc, cx - 1 * u, cy - 5 * u, nullptr);
        ::LineTo(dc, cx + 4 * u, cy + 0 * u);
        // Bulb
        ::MoveToEx(dc, cx + 2 * u, cy - 3 * u, nullptr);
        ::LineTo(dc, cx + 5 * u, cy - 6 * u);

        if (st.pickerGlyph == 2 || st.pickerGlyph == 3)
        {
            const int gx = cx + 5 * u;
            const int gy = cy + 5 * u;
            const int arm = 3 * u;
            ::MoveToEx(dc, gx - arm, gy, nullptr);
            ::LineTo(dc, gx + arm + 1, gy);
            if (st.pickerGlyph == 2)
            {
                ::MoveToEx(dc, gx, gy - arm, nullptr);
                ::LineTo(dc, gx, gy + arm + 1);
            }
        }
        ::SelectObject(dc, prevPen);
        ::DeleteObject(pen);
        return;
    }

    wchar_t text[128]{};
    ::GetWindowTextW(dis.hwndItem, text, static_cast<int>(std::size(text)));
    HGDIOBJ oldFont = font ? ::SelectObject(dc, font) : nullptr;
    ::SetBkMode(dc, TRANSPARENT);
    ::SetTextColor(dc, textCol);
    RECT textRc = rc;
    ::DrawTextW(dc, text, -1, &textRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    if (oldFont) ::SelectObject(dc, oldFont);
}

struct DarkCheckboxContext
{
    CspPlus::NativeThemeColors theme{};
    UINT dpi = 96;
    HFONT font = nullptr;
    bool hovered = false;
};

LRESULT CALLBACK DarkCheckboxSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
    UINT_PTR id, DWORD_PTR refData)
{
    auto* ctx = reinterpret_cast<DarkCheckboxContext*>(refData);
    if (msg == WM_MOUSEMOVE && ctx && !ctx->hovered)
    {
        ctx->hovered = true;
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
        ::TrackMouseEvent(&tme);
        ::InvalidateRect(hwnd, nullptr, FALSE);
    }
    else if (msg == WM_MOUSELEAVE && ctx)
    {
        ctx->hovered = false;
        ::InvalidateRect(hwnd, nullptr, FALSE);
    }
    else if (msg == WM_ERASEBKGND)
    {
        return 1;
    }
    else if ((msg == WM_PAINT || msg == WM_PRINTCLIENT) && ctx)
    {
        PAINTSTRUCT ps{};
        HDC dc = (msg == WM_PRINTCLIENT) ? reinterpret_cast<HDC>(wp) : ::BeginPaint(hwnd, &ps);
        if (dc)
        {
            RECT rc{};
            ::GetClientRect(hwnd, &rc);
            HBRUSH bgBr = ::CreateSolidBrush(ctx->theme.windowBg);
            ::FillRect(dc, &rc, bgBr);
            ::DeleteObject(bgBr);

            const bool checked = (::SendMessageW(hwnd, BM_GETCHECK, 0, 0) == BST_CHECKED);
            const bool disabled = !::IsWindowEnabled(hwnd);
            const int boxSide = OklabNativeUi::ScaleDpi(15, ctx->dpi);
            const int boxY = rc.top + ((rc.bottom - rc.top) - boxSide) / 2;
            const RECT boxRc{rc.left + 1, boxY, rc.left + 1 + boxSide, boxY + boxSide};

            const COLORREF fillCol = checked
                ? (disabled ? ctx->theme.border : ctx->theme.accent)
                : (ctx->hovered ? MixColor(ctx->theme.controlBg, RGB(255, 255, 255), 0.08f) : ctx->theme.controlBg);
            const COLORREF brdCol = checked ? fillCol : ctx->theme.border;
            HBRUSH boxBr = ::CreateSolidBrush(fillCol);
            HPEN boxPen = ::CreatePen(PS_SOLID, (std::max)(1, OklabNativeUi::ScaleDpi(1, ctx->dpi)), brdCol);
            HGDIOBJ oldBr = ::SelectObject(dc, boxBr);
            HGDIOBJ oldPen = ::SelectObject(dc, boxPen);
            const int rad = OklabNativeUi::ScaleDpi(3, ctx->dpi);
            ::RoundRect(dc, boxRc.left, boxRc.top, boxRc.right, boxRc.bottom, rad, rad);
            ::SelectObject(dc, oldBr);
            ::SelectObject(dc, oldPen);
            ::DeleteObject(boxBr);
            ::DeleteObject(boxPen);

            if (checked)
            {
                const int penW = (std::max)(2, OklabNativeUi::ScaleDpi(2, ctx->dpi));
                HPEN chkPen = ::CreatePen(PS_SOLID, penW, RGB(255, 255, 255));
                HGDIOBJ prevPen = ::SelectObject(dc, chkPen);
                ::MoveToEx(dc, boxRc.left + boxSide * 22 / 100, boxRc.top + boxSide * 52 / 100, nullptr);
                ::LineTo(dc, boxRc.left + boxSide * 44 / 100, boxRc.top + boxSide * 74 / 100);
                ::LineTo(dc, boxRc.left + boxSide * 80 / 100, boxRc.top + boxSide * 28 / 100);
                ::SelectObject(dc, prevPen);
                ::DeleteObject(chkPen);
            }

            wchar_t text[128]{};
            ::GetWindowTextW(hwnd, text, static_cast<int>(std::size(text)));
            HGDIOBJ oldFont = ctx->font ? ::SelectObject(dc, ctx->font) : nullptr;
            ::SetBkMode(dc, TRANSPARENT);
            ::SetTextColor(dc, disabled ? ctx->theme.textMuted : ctx->theme.textPrimary);
            RECT txtRc = rc;
            txtRc.left = boxRc.right + OklabNativeUi::ScaleDpi(7, ctx->dpi);
            ::DrawTextW(dc, text, -1, &txtRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            if (oldFont) ::SelectObject(dc, oldFont);
        }
        if (msg == WM_PAINT)
            ::EndPaint(hwnd, &ps);
        return 0;
    }
    else if (msg == WM_NCDESTROY)
    {
        ::RemoveWindowSubclass(hwnd, DarkCheckboxSubclassProc, id);
        delete ctx;
    }
    return ::DefSubclassProc(hwnd, msg, wp, lp);
}

DarkCheckboxContext* AttachDarkCheckbox(HWND chk, const CspPlus::NativeThemeColors& theme, UINT dpi, HFONT font)
{
    if (!chk) return nullptr;
    ::SetWindowTheme(chk, L"", L"");
    auto* ctx = new DarkCheckboxContext{theme, dpi, font, false};
    if (!::SetWindowSubclass(chk, DarkCheckboxSubclassProc, kDarkCheckSubclassId, reinterpret_cast<DWORD_PTR>(ctx)))
    {
        delete ctx;
        return nullptr;
    }
    return ctx;
}

// ============================================================================
// Reusable Direct2D Dark Slider Child Control
// ============================================================================

struct DarkSliderData
{
    int minVal = -100;
    int maxVal = 100;
    int value = 0;
    int controlId = 0;
    UINT dpi = 96;
    bool hovered = false;
    bool dragging = false;
    CspPlus::NativeThemeColors theme{};

    int ValueFromX(HWND hwnd, int x) const noexcept
    {
        RECT rc{};
        ::GetClientRect(hwnd, &rc);
        const int pad = OklabNativeUi::ScaleDpi(9, dpi);
        const int w = (std::max)(1, static_cast<int>(rc.right - rc.left) - 2 * pad);
        const double t = (std::clamp)(static_cast<double>(x - pad) / static_cast<double>(w), 0.0, 1.0);
        return (std::clamp)(minVal + static_cast<int>(std::lround(t * (maxVal - minVal))), minVal, maxVal);
    }

    void SetValueAndNotify(HWND hwnd, int v) noexcept
    {
        const int clamped = (std::clamp)(v, minVal, maxVal);
        if (clamped == value)
            return;
        value = clamped;
        ::InvalidateRect(hwnd, nullptr, FALSE);
        if (HWND parent = ::GetParent(hwnd))
            ::SendMessageW(parent, kMsgSliderChanged, static_cast<WPARAM>(controlId), static_cast<LPARAM>(value));
    }
};

LRESULT CALLBACK DarkSliderWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    auto* data = reinterpret_cast<DarkSliderData*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg)
    {
    case WM_NCCREATE:
    {
        auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lp);
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
    case WM_PRINTCLIENT:
    {
        PAINTSTRUCT ps{};
        HDC dc = (msg == WM_PRINTCLIENT) ? reinterpret_cast<HDC>(wp) : ::BeginPaint(hwnd, &ps);
        if (dc && data)
        {
            RECT rc{};
            ::GetClientRect(hwnd, &rc);
            OklabNativeUi::RenderDarkSliderD2D(dc, rc.right - rc.left, rc.bottom - rc.top,
                data->dpi, data->minVal, data->maxVal, data->value,
                data->hovered, data->dragging, !::IsWindowEnabled(hwnd), data->theme);
        }
        if (msg == WM_PAINT)
            ::EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_LBUTTONDOWN:
        if (data && ::IsWindowEnabled(hwnd))
        {
            ::SetFocus(hwnd);
            ::SetCapture(hwnd);
            data->dragging = true;
            data->SetValueAndNotify(hwnd, data->ValueFromX(hwnd, GET_X_LPARAM(lp)));
            ::InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_MOUSEMOVE:
        if (data)
        {
            if (!data->hovered)
            {
                data->hovered = true;
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
                ::TrackMouseEvent(&tme);
                ::InvalidateRect(hwnd, nullptr, FALSE);
            }
            if (data->dragging)
                data->SetValueAndNotify(hwnd, data->ValueFromX(hwnd, GET_X_LPARAM(lp)));
        }
        return 0;
    case WM_MOUSELEAVE:
        if (data)
        {
            data->hovered = false;
            ::InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONUP:
        if (data && data->dragging)
        {
            data->dragging = false;
            if (::GetCapture() == hwnd)
                ::ReleaseCapture();
            ::InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (data && data->dragging)
        {
            data->dragging = false;
            ::InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONDBLCLK:
        if (data && ::IsWindowEnabled(hwnd))
            data->SetValueAndNotify(hwnd, 0);
        return 0;
    case WM_MOUSEWHEEL:
        if (data && ::IsWindowEnabled(hwnd))
        {
            const int delta = GET_WHEEL_DELTA_WPARAM(wp);
            const int step = (::GetKeyState(VK_SHIFT) < 0) ? 10 : 1;
            data->SetValueAndNotify(hwnd, data->value + (delta > 0 ? step : -step));
        }
        return 0;
    case WM_KEYDOWN:
        if (data && ::IsWindowEnabled(hwnd))
        {
            const int step = (::GetKeyState(VK_SHIFT) < 0) ? 10 : 1;
            if (wp == VK_LEFT || wp == VK_DOWN) data->SetValueAndNotify(hwnd, data->value - step);
            else if (wp == VK_RIGHT || wp == VK_UP) data->SetValueAndNotify(hwnd, data->value + step);
            else if (wp == VK_PRIOR) data->SetValueAndNotify(hwnd, data->value + 10);
            else if (wp == VK_NEXT) data->SetValueAndNotify(hwnd, data->value - 10);
            else if (wp == VK_HOME) data->SetValueAndNotify(hwnd, data->minVal);
            else if (wp == VK_END) data->SetValueAndNotify(hwnd, data->maxVal);
            else break;
            return 0;
        }
        break;
    default:
        break;
    }
    return ::DefWindowProcW(hwnd, msg, wp, lp);
}

// ============================================================================
// Modal Message Loop Helper (supports allowCanvasNavigation + owner mouse hook)
// ============================================================================

void RunNativeModalLoop(HWND dialogHwnd, HWND ownerHwnd, bool disableOwner,
    std::function<bool(const MSG&)> onKeyDown,
    std::function<bool(const MSG&)> onOwnerMouse)
{
    const bool ownerWasEnabled = (disableOwner && ownerHwnd && ::IsWindow(ownerHwnd) && ::IsWindowEnabled(ownerHwnd));
    if (ownerWasEnabled)
        ::EnableWindow(ownerHwnd, FALSE);

    ::ShowWindow(dialogHwnd, SW_SHOWNORMAL);
    ::UpdateWindow(dialogHwnd);
    ::SetForegroundWindow(dialogHwnd);

    MSG msg{};
    while (::IsWindow(dialogHwnd) && ::GetMessageW(&msg, nullptr, 0, 0) > 0)
    {
        if (msg.message == WM_KEYDOWN && onKeyDown &&
            (msg.hwnd == dialogHwnd || ::IsChild(dialogHwnd, msg.hwnd)))
        {
            if (onKeyDown(msg))
                continue;
        }
        if (onOwnerMouse && ownerHwnd &&
            (msg.hwnd == ownerHwnd || ::IsChild(ownerHwnd, msg.hwnd)) &&
            (msg.message == WM_MOUSEMOVE || msg.message == WM_LBUTTONDOWN))
        {
            if (onOwnerMouse(msg))
                continue;
        }
        if (!::IsDialogMessageW(dialogHwnd, &msg))
        {
            ::TranslateMessage(&msg);
            ::DispatchMessageW(&msg);
        }
    }

    if (ownerWasEnabled && ::IsWindow(ownerHwnd))
    {
        ::EnableWindow(ownerHwnd, TRUE);
        ::SetForegroundWindow(ownerHwnd);
    }
}

void RegisterWindowClassesOnce() noexcept
{
    static std::atomic<bool> done{false};
    if (done.exchange(true, std::memory_order_acq_rel))
        return;

    HINSTANCE hInst = ::GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = hInst;
    wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);

    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = DarkSliderWndProc;
    wc.lpszClassName = kDarkSliderClass;
    ::RegisterClassExW(&wc);
}

// ============================================================================
// Layer 1: OKLab / OKLCH Curves Adjustment Layer
// ============================================================================
namespace Curves
{
using namespace OklabCurvesMath;

constexpr size_t kHistBins = OklabNativeUi::kHistBins;

struct HistogramData
{
    std::array<std::array<std::atomic<uint64_t>, kHistBins>, kChannelCount> bins{};
    std::atomic<uint64_t> samples{0};
    std::atomic<const void*> targetInfo{nullptr};

    void Reset(const void* info) noexcept
    {
        for (auto& ch : bins)
            for (auto& b : ch)
                b.store(0, std::memory_order_relaxed);
        samples.store(0, std::memory_order_relaxed);
        targetInfo.store(info, std::memory_order_release);
    }

    void ClearTarget() noexcept { targetInfo.store(nullptr, std::memory_order_release); }

    std::array<float, kHistBins> Normalized(size_t channel) const noexcept
    {
        std::array<float, kHistBins> out{};
        if (channel >= kChannelCount) return out;
        uint64_t peak = 0;
        std::array<uint64_t, kHistBins> raw{};
        for (size_t i = 0; i < kHistBins; ++i)
        {
            raw[i] = bins[channel][i].load(std::memory_order_relaxed);
            if (raw[i] > peak) peak = raw[i];
        }
        if (!peak) return out;
        const double denom = std::log1p(static_cast<double>(peak));
        for (size_t i = 0; i < kHistBins; ++i)
            out[i] = denom > 0.0 ? static_cast<float>(std::log1p(static_cast<double>(raw[i])) / denom) : 0.0f;
        return out;
    }
};

HistogramData gHistogram;

class HistogramObserver final : public SourceRowObserver
{
public:
    void CaptureRow(int /*x*/, int y, const PixelRow& row) override
    {
        if ((y & 3) != 0 || !row.source || !row.alpha || row.width <= 0)
            return;
        const auto& s2l = SrgbToLinearLut();
        uint64_t localCount = 0;
        std::array<std::array<uint32_t, kHistBins>, kChannelCount> local{};
        for (int i = 0; i < row.width; i += 4)
        {
            if (!row.alpha[static_cast<ptrdiff_t>(i) * row.alphaStride])
                continue;
            const uint8_t* px = row.source + static_cast<ptrdiff_t>(i) * row.sourceStride;
            const ok_color::Lab lab = ok_color::linear_srgb_to_oklab({s2l[px[2]], s2l[px[1]], s2l[px[0]]});
            const float c = std::sqrt(lab.a * lab.a + lab.b * lab.b);
            auto binOf = [](float norm) -> size_t {
                if (!std::isfinite(norm)) return 0;
                const int b = static_cast<int>((std::clamp)(norm, 0.0f, 0.9999f) * float(kHistBins));
                return static_cast<size_t>((std::clamp)(b, 0, int(kHistBins - 1)));
            };
            ++local[0][binOf(lab.L)];
            ++local[1][binOf(c / kChromaScale)];
            ++local[2][binOf(lab.a / kAbScale + 0.5f)];
            ++local[3][binOf(lab.b / kAbScale + 0.5f)];
            ++localCount;
        }
        if (localCount)
        {
            for (size_t ch = 0; ch < kChannelCount; ++ch)
                for (size_t b = 0; b < kHistBins; ++b)
                    if (local[ch][b])
                        gHistogram.bins[ch][b].fetch_add(local[ch][b], std::memory_order_relaxed);
            gHistogram.samples.fetch_add(localCount, std::memory_order_relaxed);
        }
    }
};

class CurvesRenderer final : public RowRenderer
{
public:
    explicit CurvesRenderer(const CurveState& state) : compiled(CompiledCurves::Build(state)) {}

    void RenderRow(const PixelRow& row) const override
    {
        if (compiled.identity)
        {
            row.CopyBgr();
            return;
        }
        row.TransformBgr([this](uint8_t* dst, const uint8_t* src) {
            compiled.TransformBgrPixel(dst, src);
        });
    }

private:
    CompiledCurves compiled;
};

struct CurveCanvasHost
{
    OklabNativeUi::CurveInteractionController* controller = nullptr;
    CspPlus::NativeThemeColors theme{};
    UINT dpi = 96;
    std::function<std::array<float, kHistBins>(size_t)> getHist;
    std::function<void()> onChanged;
};

LRESULT CALLBACK CurveCanvasWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    auto* host = reinterpret_cast<CurveCanvasHost*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg)
    {
    case WM_NCCREATE:
    {
        auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lp);
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
    case WM_PRINTCLIENT:
    {
        PAINTSTRUCT ps{};
        HDC dc = (msg == WM_PRINTCLIENT) ? reinterpret_cast<HDC>(wp) : ::BeginPaint(hwnd, &ps);
        if (dc && host && host->controller)
        {
            RECT rc{};
            ::GetClientRect(hwnd, &rc);
            const size_t ch = host->controller->ActiveCh();
            const auto hist = host->getHist ? host->getHist(ch) : std::array<float, kHistBins>{};
            OklabNativeUi::RenderCurvesCanvasD2D(dc, rc.right - rc.left, rc.bottom - rc.top,
                host->dpi, host->controller->state, ch, host->controller->selectedIndex, hist, host->theme);
        }
        if (msg == WM_PAINT)
            ::EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_LBUTTONDOWN:
        if (host && host->controller)
        {
            RECT rc{};
            ::GetClientRect(hwnd, &rc);
            ::SetFocus(hwnd);
            ::SetCapture(hwnd);
            if (host->controller->OnLeftDown(rc.right - rc.left, rc.bottom - rc.top, host->dpi,
                    {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}))
            {
                ::InvalidateRect(hwnd, nullptr, FALSE);
                if (host->onChanged) host->onChanged();
            }
        }
        return 0;
    case WM_MOUSEMOVE:
        if (host && host->controller && host->controller->dragging)
        {
            RECT rc{};
            ::GetClientRect(hwnd, &rc);
            if (host->controller->OnMouseMove(rc.right - rc.left, rc.bottom - rc.top, host->dpi,
                    {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}))
            {
                ::InvalidateRect(hwnd, nullptr, FALSE);
                if (host->onChanged) host->onChanged();
            }
        }
        return 0;
    case WM_LBUTTONUP:
        if (host && host->controller)
        {
            host->controller->OnLeftUp();
            if (::GetCapture() == hwnd)
                ::ReleaseCapture();
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (host && host->controller)
            host->controller->OnLeftUp();
        return 0;
    case WM_RBUTTONDOWN:
        if (host && host->controller)
        {
            RECT rc{};
            ::GetClientRect(hwnd, &rc);
            if (host->controller->OnRightDown(rc.right - rc.left, rc.bottom - rc.top, host->dpi,
                    {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}))
            {
                ::InvalidateRect(hwnd, nullptr, FALSE);
                if (host->onChanged) host->onChanged();
            }
        }
        return 0;
    default:
        break;
    }
    return ::DefWindowProcW(hwnd, msg, wp, lp);
}

class NativeCurvesDialog final
{
public:
    enum ControlId : int
    {
        IdChannel0 = 1001,
        IdChannel1 = 1002,
        IdChannel2 = 1003,
        IdChannel3 = 1004,
        IdGraph    = 1010,
        IdEditIn   = 1011,
        IdEditOut  = 1012,
        IdRemove   = 1013,
        IdPreview  = 1014,
        IdStatus   = 1015,
        IdReset    = 1016,
        IdCancel   = 1017,
        IdApply    = 1018
    };

    NativeCurvesDialog(CurveState initial, const Preview& previewCb,
        std::optional<std::array<float, kHistBins>> overrideHist = std::nullopt)
        : preview_(previewCb), overrideHist_(overrideHist)
    {
        controller_.state = std::move(initial);
    }

    ~NativeCurvesDialog()
    {
        DestroyResources();
    }

    bool Accepted() const noexcept { return accepted_; }
    const CurveState& Result() const noexcept { return controller_.state; }
    HWND GetHwnd() const noexcept { return hwnd_; }
    const OklabNativeUi::CurvesDialogLayout& Layout() const noexcept { return layout_; }
    int MaxScrollX() const noexcept { return maxScrollX_; }
    int MaxScrollY() const noexcept { return maxScrollY_; }
    bool HScrollEnabled() const noexcept { return maxScrollX_ > 0; }
    bool ScrollEnabled() const noexcept { return maxScrollY_ > 0; }
    HWND ResetHwnd() const noexcept { return btnReset_; }
    HWND CancelHwnd() const noexcept { return btnCancel_; }
    HWND ApplyHwnd() const noexcept { return btnApply_; }
    void SetInitialChannelAndSelection(size_t ch, size_t sel) noexcept
    {
        controller_.activeChannel = (ch < kChannelCount) ? ch : 0u;
        controller_.selectedIndex = sel;
    }

    bool Create(HWND owner, UINT forceDpi = 0, bool offscreen = false,
        bool fixedCanvas = false, const RECT* workAreaOverride = nullptr)
    {
        RegisterClassesOnce();
        theme_ = CspPlus::CspPlusHost::GetNativeThemeColors();
        lang_ = CspPlus::CspPlusHost::GetHostLanguage();
        dpi_ = forceDpi ? forceDpi : QueryWindowDpi(owner);
        fixedCanvas_ = fixedCanvas;
        scrollX_ = 0;
        maxScrollX_ = 0;
        scrollY_ = 0;
        maxScrollY_ = 0;
        hasWorkAreaOverride_ = (workAreaOverride != nullptr);
        if (workAreaOverride)
            workAreaOverride_ = *workAreaOverride;

        const DWORD style = fixedCanvas
            ? (WS_POPUP | WS_CLIPCHILDREN)
            : (WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN);
        const DWORD exStyle = (fixedCanvas ? 0u : WS_EX_DLGMODALFRAME) |
            (offscreen ? (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE) : 0u);

        RECT workArea = workAreaOverride ? *workAreaOverride : QueryWorkAreaForWindow(owner);
        const int workW = (std::max)(160, static_cast<int>(workArea.right - workArea.left));
        const int workH = (std::max)(160, static_cast<int>(workArea.bottom - workArea.top));

        const UINT ncDpi = QueryEffectiveNonClientDpi(owner);
        int maxClientW = 0;
        int maxClientH = 0;
        int ncW = 0;
        int ncH = 0;
        if (!fixedCanvas)
        {
            RECT probeRc{0, 0, 200, 200};
            AdjustWindowRectForTargetDpi(&probeRc, style, FALSE, exStyle, ncDpi);
            ncW = static_cast<int>((probeRc.right - probeRc.left) - 200);
            ncH = static_cast<int>((probeRc.bottom - probeRc.top) - 200);
            maxClientW = (std::max)(120, workW - ncW);
            maxClientH = (std::max)(120, workH - ncH);
        }

        layout_ = OklabNativeUi::ComputeCurvesDialogLayout(dpi_, maxClientW, maxClientH);
        DWORD createStyle = style;
        int reqClientW = layout_.viewportWidth > 0 ? layout_.viewportWidth : layout_.clientWidth;
        int reqClientH = layout_.viewportHeight > 0 ? layout_.viewportHeight : layout_.clientHeight;
        int initWinClientW = reqClientW;
        int initWinClientH = reqClientH;
        if (!fixedCanvas)
        {
            if (layout_.vScrollRequired)
            {
                createStyle |= WS_VSCROLL;
                const int vScrollW = QuerySystemMetricForDpi(SM_CXVSCROLL, ncDpi);
                initWinClientW = (std::min)(maxClientW, reqClientW + vScrollW);
                reqClientH = (std::min)(maxClientH, reqClientH);
                initWinClientH = reqClientH;
            }
            if (layout_.hScrollRequired)
            {
                createStyle |= WS_HSCROLL;
                const int hScrollH = QuerySystemMetricForDpi(SM_CYHSCROLL, ncDpi);
                initWinClientH = (std::min)(maxClientH, initWinClientH + hScrollH);
                reqClientW = (std::min)(maxClientW, reqClientW);
                initWinClientW = (std::min)(maxClientW, initWinClientW);
            }
        }

        RECT winRc{0, 0, initWinClientW, initWinClientH};
        AdjustWindowRectForTargetDpi(&winRc, createStyle, FALSE, exStyle, ncDpi);
        const int winW = fixedCanvas ? static_cast<int>(winRc.right - winRc.left)
                                     : (std::min)(workW, static_cast<int>(winRc.right - winRc.left));
        const int winH = fixedCanvas ? static_cast<int>(winRc.bottom - winRc.top)
                                     : (std::min)(workH, static_cast<int>(winRc.bottom - winRc.top));

        int posX = offscreen ? -32000 : CW_USEDEFAULT;
        int posY = offscreen ? -32000 : CW_USEDEFAULT;
        if (!offscreen)
        {
            RECT refRc{};
            if (owner && ::IsWindow(owner) && ::GetWindowRect(owner, &refRc))
            {
                posX = refRc.left + ((refRc.right - refRc.left) - winW) / 2;
                posY = refRc.top + ((refRc.bottom - refRc.top) - winH) / 2;
            }
            else
            {
                posX = workArea.left + (workW - winW) / 2;
                posY = workArea.top + (workH - winH) / 2;
            }
            posX = (std::clamp)(posX, static_cast<int>(workArea.left), (std::max)(static_cast<int>(workArea.left), static_cast<int>(workArea.right) - winW));
            posY = (std::clamp)(posY, static_cast<int>(workArea.top), (std::max)(static_cast<int>(workArea.top), static_cast<int>(workArea.bottom) - winH));
        }

        // Lift WM_GETMINMAXINFO floor ONLY for fixed-canvas DPI benchmarks or simulated
        // monitors larger than the current headless runner's desktop.
        int trackFloorW = 0;
        int trackFloorH = 0;
        if (fixedCanvas)
        {
            trackFloorW = winW + 32;
            trackFloorH = winH + 32;
        }
        else if (workAreaOverride)
        {
            if (workW > ::GetSystemMetrics(SM_CXMAXTRACK)) trackFloorW = workW + 32;
            if (workH > ::GetSystemMetrics(SM_CYMAXTRACK)) trackFloorH = workH + 32;
        }
        maxTrackFloor_ = {trackFloorW, trackFloorH};
        ScopedMaxTrackFloor scopedFloor(trackFloorW, trackFloorH);

        const std::wstring title = LangStr(L"STRID_OKCURVES_TITLE", L"OKLab / OKLCH Curves");
        hwnd_ = ::CreateWindowExW(exStyle, kCurvesDlgClass, title.c_str(), createStyle,
            posX, posY, winW, winH, offscreen ? nullptr : owner, nullptr, ::GetModuleHandleW(nullptr), this);
        if (!hwnd_)
            return false;

        if (!fixedCanvas)
        {
            ApplyDarkTitleBar(hwnd_, theme_.isDark);
            SyncWindowClientSizeExact(hwnd_, reqClientW, reqClientH, workW, workH);
        }
        UpdateScrollBarsForClientHeight();
        return true;
    }

    bool RunModal(HWND owner, bool allowCanvasNavigation)
    {
        if (!Create(owner, 0, false))
            return false;
        RunNativeModalLoop(hwnd_, owner, !allowCanvasNavigation,
            [this](const MSG& msg) { return HandleKeyDown(msg); },
            nullptr);
        return accepted_;
    }

    void CloseDialog()
    {
        if (hwnd_ && ::IsWindow(hwnd_))
            ::DestroyWindow(hwnd_);
    }

private:
    static void RegisterClassesOnce() noexcept
    {
        RegisterWindowClassesOnce();
        static std::atomic<bool> done{false};
        if (done.exchange(true, std::memory_order_acq_rel))
            return;
        HINSTANCE hInst = ::GetModuleHandleW(nullptr);
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.hInstance = hInst;
        wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);

        wc.lpfnWndProc = CurveCanvasWndProc;
        wc.lpszClassName = kCurveCanvasClass;
        ::RegisterClassExW(&wc);

        wc.lpfnWndProc = DialogWndProc;
        wc.lpszClassName = kCurvesDlgClass;
        ::RegisterClassExW(&wc);
    }

    void RecreateGdiResources() noexcept
    {
        DestroyResources();
        bgBrush_ = ::CreateSolidBrush(theme_.windowBg);
        editBrush_ = ::CreateSolidBrush(theme_.controlBg);
        font_ = CreateUiFont(layout_.fontHeightPx, lang_, false);
        smallFont_ = CreateUiFont(layout_.smallFontHeightPx, lang_, false);
    }

    void DestroyResources() noexcept
    {
        if (bgBrush_) { ::DeleteObject(bgBrush_); bgBrush_ = nullptr; }
        if (editBrush_) { ::DeleteObject(editBrush_); editBrush_ = nullptr; }
        if (font_) { ::DeleteObject(font_); font_ = nullptr; }
        if (smallFont_) { ::DeleteObject(smallFont_); smallFont_ = nullptr; }
    }

    HWND MakeStatic(const RECT& r, const std::wstring& text, DWORD extraStyle = SS_LEFT | SS_CENTERIMAGE, HFONT f = nullptr)
    {
        HWND h = ::CreateWindowExW(0, L"STATIC", text.c_str(),
            WS_CHILD | WS_VISIBLE | extraStyle,
            r.left, r.top, r.right - r.left, r.bottom - r.top,
            hwnd_, nullptr, ::GetModuleHandleW(nullptr), nullptr);
        if (h) ::SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(f ? f : font_), FALSE);
        return h;
    }

    HWND MakeOwnerButton(const RECT& r, int id, const std::wstring& text, OwnerButtonState& st)
    {
        HWND h = ::CreateWindowExW(0, L"BUTTON", text.c_str(),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            r.left, r.top, r.right - r.left, r.bottom - r.top,
            hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), ::GetModuleHandleW(nullptr), nullptr);
        if (h)
        {
            ::SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font_), FALSE);
            ::SetWindowSubclass(h, HoverButtonSubclassProc, kHoverBtnSubclassId, reinterpret_cast<DWORD_PTR>(&st));
        }
        return h;
    }

    HWND MakeEdit(const RECT& r, int id)
    {
        HWND h = ::CreateWindowExW(0, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER | ES_CENTER | ES_NUMBER | ES_AUTOHSCROLL,
            r.left, r.top, r.right - r.left, r.bottom - r.top,
            hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), ::GetModuleHandleW(nullptr), nullptr);
        if (h)
        {
            ::SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font_), FALSE);
            ::SendMessageW(h, EM_SETLIMITTEXT, 4, 0);
        }
        return h;
    }

    void OnCreate(HWND hwnd)
    {
        syncing_ = true;
        hwnd_ = hwnd;
        RecreateGdiResources();

        lblChannel_ = MakeStatic(layout_.lblChannel, LangStr(L"STRID_OKCURVES_CHANNEL", L"Channel"));
        const std::array<std::pair<const wchar_t*, const wchar_t*>, kChannelCount> chText{{
            {L"STRID_OKCURVES_L", L"L Lightness"},
            {L"STRID_OKCURVES_C", L"C Chroma"},
            {L"STRID_OKCURVES_A", L"a Green-Red"},
            {L"STRID_OKCURVES_B", L"b Blue-Yellow"}
        }};
        for (size_t c = 0; c < kChannelCount; ++c)
        {
            btnChannels_[c] = MakeOwnerButton(layout_.btnChannels[c], IdChannel0 + static_cast<int>(c),
                LangStr(chText[c].first, chText[c].second), btnChannelStates_[c]);
        }

        canvasHost_.controller = &controller_;
        canvasHost_.theme = theme_;
        canvasHost_.dpi = layout_.effectiveDpi;
        canvasHost_.getHist = [this](size_t ch) {
            return overrideHist_.has_value() ? *overrideHist_ : gHistogram.Normalized(ch);
        };
        canvasHost_.onChanged = [this] {
            SyncUi();
            PushPreview();
        };
        hwndGraph_ = ::CreateWindowExW(0, kCurveCanvasClass, L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP,
            layout_.graph.left, layout_.graph.top,
            OklabNativeUi::RectWidth(layout_.graph), OklabNativeUi::RectHeight(layout_.graph),
            hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IdGraph)),
            ::GetModuleHandleW(nullptr), &canvasHost_);

        lblInput_ = MakeStatic(layout_.lblInput, LangStr(L"STRID_OKCURVES_INPUT", L"Input"));
        editInput_ = MakeEdit(layout_.editInput, IdEditIn);
        lblOutput_ = MakeStatic(layout_.lblOutput, LangStr(L"STRID_OKCURVES_OUTPUT", L"Output"));
        editOutput_ = MakeEdit(layout_.editOutput, IdEditOut);
        btnRemove_ = MakeOwnerButton(layout_.btnRemove, IdRemove,
            LangStr(L"STRID_OKCURVES_REMOVE", L"Remove Point"), btnRemoveState_);

        chkPreview_ = ::CreateWindowExW(0, L"BUTTON",
            LangStr(L"STRID_CUSTOMADJUSTMENT_PREVIEW", L"Preview").c_str(),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
            layout_.chkPreview.left, layout_.chkPreview.top,
            OklabNativeUi::RectWidth(layout_.chkPreview), OklabNativeUi::RectHeight(layout_.chkPreview),
            hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IdPreview)),
            ::GetModuleHandleW(nullptr), nullptr);
        if (chkPreview_)
        {
            ::SendMessageW(chkPreview_, WM_SETFONT, reinterpret_cast<WPARAM>(font_), FALSE);
            chkPreviewCtx_ = AttachDarkCheckbox(chkPreview_, theme_, layout_.effectiveDpi, font_);
            CustomAdjustmentLayer::BindPreviewCheckbox(chkPreview_, preview_.setEnabled);
        }

        lblStatus_ = MakeStatic(layout_.lblStatus, L"2 / 16", SS_RIGHT | SS_CENTERIMAGE, smallFont_);

        btnReset_ = MakeOwnerButton(layout_.btnReset, IdReset,
            LangStr(L"STRID_OKCURVES_RESET", L"Reset Channel"), btnResetState_);
        btnCancel_ = MakeOwnerButton(layout_.btnCancel, IdCancel,
            LangStr(L"STRING_CANCEL", L"Cancel"), btnCancelState_);
        btnApplyState_.primaryAccent = true;
        btnApply_ = MakeOwnerButton(layout_.btnApply, IdApply,
            LangStr(L"STRING_OK", L"OK"), btnApplyState_);

        SyncUi();
        if (!overrideHist_.has_value())
            ::SetTimer(hwnd_, kCurvesHistTimerId, 120, nullptr);
    }

    void RepositionAllChildren(bool updateFonts) noexcept
    {
        const int dx = -scrollX_;
        const int dy = -scrollY_;
        auto moveCtrl = [dx, dy, updateFonts](HWND h, const RECT& r, HFONT f) {
            if (!h) return;
            if (updateFonts && f)
                ::SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(f), FALSE);
            ::MoveWindow(h, r.left + dx, r.top + dy, r.right - r.left, r.bottom - r.top, TRUE);
        };
        moveCtrl(lblChannel_, layout_.lblChannel, font_);
        for (size_t c = 0; c < kChannelCount; ++c)
            moveCtrl(btnChannels_[c], layout_.btnChannels[c], font_);
        moveCtrl(hwndGraph_, layout_.graph, nullptr);
        moveCtrl(lblInput_, layout_.lblInput, font_);
        moveCtrl(editInput_, layout_.editInput, font_);
        moveCtrl(lblOutput_, layout_.lblOutput, font_);
        moveCtrl(editOutput_, layout_.editOutput, font_);
        moveCtrl(btnRemove_, layout_.btnRemove, font_);
        moveCtrl(chkPreview_, layout_.chkPreview, font_);
        moveCtrl(lblStatus_, layout_.lblStatus, smallFont_);
        moveCtrl(btnReset_, layout_.btnReset, font_);
        moveCtrl(btnCancel_, layout_.btnCancel, font_);
        moveCtrl(btnApply_, layout_.btnApply, font_);
    }

    void UpdateScrollBarsForClientHeight() noexcept
    {
        if (!hwnd_ || !::IsWindow(hwnd_))
            return;
        RECT cli{};
        if (!::GetClientRect(hwnd_, &cli))
            return;
        const int actualW = static_cast<int>(cli.right - cli.left);
        const int actualH = static_cast<int>(cli.bottom - cli.top);
        const int contentW = layout_.clientWidth;
        const int contentH = layout_.clientHeight;
        const int newMaxScrollX = (contentW > actualW && actualW > 0) ? (contentW - actualW) : 0;
        const int newMaxScrollY = (contentH > actualH && actualH > 0) ? (contentH - actualH) : 0;
        const int clampedX = (std::clamp)(scrollX_, 0, newMaxScrollX);
        const int clampedY = (std::clamp)(scrollY_, 0, newMaxScrollY);
        const bool scrollChanged = (clampedX != scrollX_) || (clampedY != scrollY_);
        maxScrollX_ = newMaxScrollX;
        maxScrollY_ = newMaxScrollY;
        scrollX_ = clampedX;
        scrollY_ = clampedY;

        if (maxScrollX_ > 0)
        {
            const LONG_PTR st = ::GetWindowLongPtrW(hwnd_, GWL_STYLE);
            if ((st & WS_HSCROLL) == 0)
                ::SetWindowLongPtrW(hwnd_, GWL_STYLE, st | WS_HSCROLL);
            SCROLLINFO si{};
            si.cbSize = sizeof(si);
            si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
            si.nMin = 0;
            si.nMax = (std::max)(0, contentW - 1);
            si.nPage = static_cast<UINT>(actualW);
            si.nPos = scrollX_;
            ::ShowScrollBar(hwnd_, SB_HORZ, TRUE);
            ::SetScrollInfo(hwnd_, SB_HORZ, &si, TRUE);
        }
        else
        {
            ::ShowScrollBar(hwnd_, SB_HORZ, FALSE);
        }

        if (maxScrollY_ > 0)
        {
            const LONG_PTR st = ::GetWindowLongPtrW(hwnd_, GWL_STYLE);
            if ((st & WS_VSCROLL) == 0)
                ::SetWindowLongPtrW(hwnd_, GWL_STYLE, st | WS_VSCROLL);
            SCROLLINFO si{};
            si.cbSize = sizeof(si);
            si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
            si.nMin = 0;
            si.nMax = (std::max)(0, contentH - 1);
            si.nPage = static_cast<UINT>(actualH);
            si.nPos = scrollY_;
            ::ShowScrollBar(hwnd_, SB_VERT, TRUE);
            ::SetScrollInfo(hwnd_, SB_VERT, &si, TRUE);
        }
        else
        {
            ::ShowScrollBar(hwnd_, SB_VERT, FALSE);
        }
        if (scrollChanged)
            RepositionAllChildren(false);
    }

    void ScrollToX(int newX) noexcept
    {
        const int clamped = (std::clamp)(newX, 0, maxScrollX_);
        if (clamped == scrollX_)
            return;
        scrollX_ = clamped;
        if (hwnd_ && maxScrollX_ > 0)
        {
            SCROLLINFO si{};
            si.cbSize = sizeof(si);
            si.fMask = SIF_POS;
            si.nPos = scrollX_;
            ::SetScrollInfo(hwnd_, SB_HORZ, &si, TRUE);
        }
        RepositionAllChildren(false);
        if (hwnd_)
            ::InvalidateRect(hwnd_, nullptr, TRUE);
    }

    void ScrollToY(int newY) noexcept
    {
        const int clamped = (std::clamp)(newY, 0, maxScrollY_);
        if (clamped == scrollY_)
            return;
        scrollY_ = clamped;
        if (hwnd_ && maxScrollY_ > 0)
        {
            SCROLLINFO si{};
            si.cbSize = sizeof(si);
            si.fMask = SIF_POS;
            si.nPos = scrollY_;
            ::SetScrollInfo(hwnd_, SB_VERT, &si, TRUE);
        }
        RepositionAllChildren(false);
        if (hwnd_)
            ::InvalidateRect(hwnd_, nullptr, TRUE);
    }

    void ApplyDpiLayout(UINT newDpi, const RECT* suggestedWinRect)
    {
        dpi_ = newDpi;
        const DWORD style = static_cast<DWORD>(::GetWindowLongPtrW(hwnd_, GWL_STYLE))
            & ~static_cast<DWORD>(WS_VSCROLL | WS_HSCROLL);
        const DWORD exStyle = static_cast<DWORD>(::GetWindowLongPtrW(hwnd_, GWL_EXSTYLE));
        RECT workArea = hasWorkAreaOverride_ ? workAreaOverride_ : QueryWorkAreaForWindow(hwnd_);
        const int workW = (std::max)(160, static_cast<int>(workArea.right - workArea.left));
        const int workH = (std::max)(160, static_cast<int>(workArea.bottom - workArea.top));

        const UINT ncDpi = QueryEffectiveNonClientDpi(hwnd_);
        int maxClientW = 0;
        int maxClientH = 0;
        if (!fixedCanvas_)
        {
            RECT probeRc{0, 0, 200, 200};
            AdjustWindowRectForTargetDpi(&probeRc, style, FALSE, exStyle, ncDpi);
            maxClientW = (std::max)(120, workW - static_cast<int>((probeRc.right - probeRc.left) - 200));
            maxClientH = (std::max)(120, workH - static_cast<int>((probeRc.bottom - probeRc.top) - 200));
        }

        layout_ = OklabNativeUi::ComputeCurvesDialogLayout(dpi_, maxClientW, maxClientH);
        scrollX_ = 0;
        scrollY_ = 0;
        RecreateGdiResources();
        canvasHost_.dpi = layout_.effectiveDpi;
        if (chkPreviewCtx_)
        {
            chkPreviewCtx_->dpi = layout_.effectiveDpi;
            chkPreviewCtx_->font = font_;
        }

        RepositionAllChildren(true);

        const int reqClientW = layout_.viewportWidth > 0 ? layout_.viewportWidth : layout_.clientWidth;
        const int reqClientH = layout_.viewportHeight > 0 ? layout_.viewportHeight : layout_.clientHeight;
        RECT winRc{0, 0, reqClientW, reqClientH};
        AdjustWindowRectForTargetDpi(&winRc, style, FALSE, exStyle, ncDpi);
        const int winW = fixedCanvas_ ? static_cast<int>(winRc.right - winRc.left)
                                      : (std::min)(workW, static_cast<int>(winRc.right - winRc.left));
        const int winH = fixedCanvas_ ? static_cast<int>(winRc.bottom - winRc.top)
                                      : (std::min)(workH, static_cast<int>(winRc.bottom - winRc.top));
        const int x = suggestedWinRect ? suggestedWinRect->left : 0;
        const int y = suggestedWinRect ? suggestedWinRect->top : 0;
        const UINT swpFlags = SWP_NOZORDER | SWP_NOACTIVATE | (suggestedWinRect ? 0u : SWP_NOMOVE);
        ::SetWindowPos(hwnd_, nullptr, x, y, winW, winH, swpFlags);
        UpdateScrollBarsForClientHeight();
        ::InvalidateRect(hwnd_, nullptr, TRUE);
    }

    void PushPreview()
    {
        if (preview_.update)
            preview_.update(Serialize(controller_.state));
    }

    void SyncUi()
    {
        syncing_ = true;
        const size_t ch = controller_.ActiveCh();
        for (size_t c = 0; c < kChannelCount; ++c)
        {
            btnChannelStates_[c].selected = (c == ch);
            if (btnChannels_[c])
                ::InvalidateRect(btnChannels_[c], nullptr, FALSE);
        }
        auto& pts = controller_.state.channels[ch];
        if (controller_.selectedIndex >= pts.size())
            controller_.selectedIndex = 0;
        const Point& p = pts[controller_.selectedIndex];
        if (editInput_) ::SetWindowTextW(editInput_, std::to_wstring(p.x).c_str());
        if (editOutput_) ::SetWindowTextW(editOutput_, std::to_wstring(p.y).c_str());
        if (btnRemove_)
        {
            ::EnableWindow(btnRemove_, controller_.CanRemoveSelected() ? TRUE : FALSE);
            ::InvalidateRect(btnRemove_, nullptr, FALSE);
        }
        if (lblStatus_)
        {
            wchar_t buf[64]{};
            swprintf_s(buf, L"%zu / %zu", pts.size(), kMaxPoints);
            ::SetWindowTextW(lblStatus_, buf);
        }
        if (hwndGraph_)
            ::InvalidateRect(hwndGraph_, nullptr, FALSE);
        syncing_ = false;
    }

    void ApplyNumberEdits()
    {
        if (syncing_) return;
        const auto inVal = ParseIntStrict(GetEditText(editInput_));
        const auto outVal = ParseIntStrict(GetEditText(editOutput_));
        const auto& pts = controller_.state.channels[controller_.ActiveCh()];
        if (controller_.selectedIndex >= pts.size()) return;
        const int curX = pts[controller_.selectedIndex].x;
        const int curY = pts[controller_.selectedIndex].y;
        if (controller_.ApplyNumericEdit(inVal.value_or(curX), outVal.value_or(curY)))
        {
            if (hwndGraph_) ::InvalidateRect(hwndGraph_, nullptr, FALSE);
            PushPreview();
        }
    }

    bool HandleKeyDown(const MSG& msg)
    {
        const HWND focused = ::GetFocus();
        const bool editFocused = (focused == editInput_ || focused == editOutput_);
        if (msg.wParam == VK_ESCAPE)
        {
            accepted_ = false;
            CloseDialog();
            return true;
        }
        if (msg.wParam == VK_RETURN)
        {
            if (editFocused)
            {
                ApplyNumberEdits();
                SyncUi();
                return true;
            }
            accepted_ = true;
            CloseDialog();
            return true;
        }
        if ((msg.wParam == VK_DELETE || msg.wParam == VK_BACK) && !editFocused)
        {
            if (controller_.RemoveSelected())
            {
                SyncUi();
                PushPreview();
            }
            return true;
        }
        return false;
    }

    OwnerButtonState* FindButtonState(int id) noexcept
    {
        if (id >= IdChannel0 && id < IdChannel0 + static_cast<int>(kChannelCount))
            return &btnChannelStates_[static_cast<size_t>(id - IdChannel0)];
        if (id == IdRemove) return &btnRemoveState_;
        if (id == IdReset)  return &btnResetState_;
        if (id == IdCancel) return &btnCancelState_;
        if (id == IdApply)  return &btnApplyState_;
        return nullptr;
    }

    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
    {
        switch (msg)
        {
        case WM_CREATE:
            OnCreate(hwnd);
            return 0;
        case WM_ERASEBKGND:
        {
            HDC dc = reinterpret_cast<HDC>(wp);
            RECT rc{};
            ::GetClientRect(hwnd, &rc);
            if (bgBrush_) ::FillRect(dc, &rc, bgBrush_);
            return 1;
        }
        case WM_CTLCOLORSTATIC:
        {
            HDC dc = reinterpret_cast<HDC>(wp);
            ::SetTextColor(dc, theme_.textPrimary);
            ::SetBkColor(dc, theme_.windowBg);
            return reinterpret_cast<LRESULT>(bgBrush_);
        }
        case WM_CTLCOLOREDIT:
        {
            HDC dc = reinterpret_cast<HDC>(wp);
            ::SetTextColor(dc, theme_.textPrimary);
            ::SetBkColor(dc, theme_.controlBg);
            return reinterpret_cast<LRESULT>(editBrush_);
        }
        case WM_DRAWITEM:
        {
            const auto* dis = reinterpret_cast<const DRAWITEMSTRUCT*>(lp);
            if (dis && dis->CtlType == ODT_BUTTON)
            {
                if (auto* st = FindButtonState(static_cast<int>(dis->CtlID)))
                {
                    DrawDarkButton(*dis, *st, theme_, layout_.effectiveDpi, font_);
                    return TRUE;
                }
            }
            return FALSE;
        }
        case WM_SIZE:
            UpdateScrollBarsForClientHeight();
            return 0;
        case WM_HSCROLL:
        {
            if (maxScrollX_ <= 0)
                return 0;
            RECT cli{};
            ::GetClientRect(hwnd, &cli);
            const int page = (std::max)(24, static_cast<int>(cli.right - cli.left));
            const int line = (std::max)(16, OklabNativeUi::ScaleDpi(24, layout_.effectiveDpi));
            int nextX = scrollX_;
            switch (LOWORD(wp))
            {
            case SB_LINELEFT:    nextX -= line; break;
            case SB_LINERIGHT:   nextX += line; break;
            case SB_PAGELEFT:    nextX -= page; break;
            case SB_PAGERIGHT:   nextX += page; break;
            case SB_LEFT:        nextX = 0; break;
            case SB_RIGHT:       nextX = maxScrollX_; break;
            case SB_THUMBTRACK:
            case SB_THUMBPOSITION:
            {
                SCROLLINFO si{};
                si.cbSize = sizeof(si);
                si.fMask = SIF_TRACKPOS;
                if (::GetScrollInfo(hwnd, SB_HORZ, &si))
                    nextX = si.nTrackPos;
                break;
            }
            default:
                break;
            }
            ScrollToX(nextX);
            return 0;
        }
        case WM_VSCROLL:
        {
            if (maxScrollY_ <= 0)
                return 0;
            RECT cli{};
            ::GetClientRect(hwnd, &cli);
            const int page = (std::max)(24, static_cast<int>(cli.bottom - cli.top));
            const int line = (std::max)(16, OklabNativeUi::ScaleDpi(24, layout_.effectiveDpi));
            int nextY = scrollY_;
            switch (LOWORD(wp))
            {
            case SB_LINEUP:      nextY -= line; break;
            case SB_LINEDOWN:    nextY += line; break;
            case SB_PAGEUP:      nextY -= page; break;
            case SB_PAGEDOWN:    nextY += page; break;
            case SB_TOP:         nextY = 0; break;
            case SB_BOTTOM:      nextY = maxScrollY_; break;
            case SB_THUMBTRACK:
            case SB_THUMBPOSITION:
            {
                SCROLLINFO si{};
                si.cbSize = sizeof(si);
                si.fMask = SIF_TRACKPOS;
                if (::GetScrollInfo(hwnd, SB_VERT, &si))
                    nextY = si.nTrackPos;
                break;
            }
            default:
                break;
            }
            ScrollToY(nextY);
            return 0;
        }
        case WM_MOUSEWHEEL:
        {
            if (maxScrollY_ > 0)
            {
                const int delta = GET_WHEEL_DELTA_WPARAM(wp);
                const int step = (std::max)(24, OklabNativeUi::ScaleDpi(36, layout_.effectiveDpi));
                ScrollToY(scrollY_ - (delta / WHEEL_DELTA) * step);
                return 0;
            }
            break;
        }
#ifdef WM_MOUSEHWHEEL
        case WM_MOUSEHWHEEL:
        {
            if (maxScrollX_ > 0)
            {
                const int delta = GET_WHEEL_DELTA_WPARAM(wp);
                const int step = (std::max)(24, OklabNativeUi::ScaleDpi(36, layout_.effectiveDpi));
                ScrollToX(scrollX_ + (delta / WHEEL_DELTA) * step);
                return 0;
            }
            break;
        }
#endif
        case WM_COMMAND:
        {
            const int id = LOWORD(wp);
            const int code = HIWORD(wp);
            if (code == BN_CLICKED)
            {
                if (id >= IdChannel0 && id < IdChannel0 + static_cast<int>(kChannelCount))
                {
                    controller_.activeChannel = static_cast<size_t>(id - IdChannel0);
                    controller_.selectedIndex = 0;
                    SyncUi();
                    return 0;
                }
                if (id == IdRemove)
                {
                    if (controller_.RemoveSelected())
                    {
                        SyncUi();
                        PushPreview();
                    }
                    return 0;
                }
                if (id == IdReset)
                {
                    controller_.ResetActiveChannel();
                    SyncUi();
                    PushPreview();
                    return 0;
                }
                if (id == IdApply)
                {
                    accepted_ = true;
                    CloseDialog();
                    return 0;
                }
                if (id == IdCancel)
                {
                    accepted_ = false;
                    CloseDialog();
                    return 0;
                }
            }
            else if (code == EN_CHANGE && (id == IdEditIn || id == IdEditOut))
            {
                ApplyNumberEdits();
                return 0;
            }
            break;
        }
        case WM_TIMER:
            if (wp == kCurvesHistTimerId)
            {
                if (hwndGraph_) ::InvalidateRect(hwndGraph_, nullptr, FALSE);
                if (++histTicks_ >= 8)
                    ::KillTimer(hwnd, kCurvesHistTimerId);
                return 0;
            }
            break;
        case WM_DPICHANGED:
            ApplyDpiLayout(HIWORD(wp), reinterpret_cast<const RECT*>(lp));
            return 0;
        case WM_CLOSE:
            accepted_ = false;
            CloseDialog();
            return 0;
        case WM_DESTROY:
            ::KillTimer(hwnd, kCurvesHistTimerId);
            if (chkPreview_) CustomAdjustmentLayer::UnbindPreviewCheckbox(chkPreview_);
            hwnd_ = nullptr;
            return 0;
        default:
            break;
        }
        return ::DefWindowProcW(hwnd, msg, wp, lp);
    }

    static LRESULT CALLBACK DialogWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
    {
        if (msg == WM_GETMINMAXINFO)
        {
            const LRESULT defRes = ::DefWindowProcW(hwnd, msg, wp, lp);
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
            if (mmi)
            {
                auto* self = reinterpret_cast<NativeCurvesDialog*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
                const SIZE floorSz = self ? self->maxTrackFloor_ : gPendingMaxTrackFloor;
                if (floorSz.cx > 0 && mmi->ptMaxTrackSize.x < floorSz.cx)
                    mmi->ptMaxTrackSize.x = floorSz.cx;
                if (floorSz.cy > 0 && mmi->ptMaxTrackSize.y < floorSz.cy)
                    mmi->ptMaxTrackSize.y = floorSz.cy;
            }
            return defRes;
        }
        NativeCurvesDialog* self = nullptr;
        if (msg == WM_NCCREATE)
        {
            const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lp);
            self = static_cast<NativeCurvesDialog*>(cs->lpCreateParams);
            ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        else
        {
            self = reinterpret_cast<NativeCurvesDialog*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }
        return self ? self->HandleMessage(hwnd, msg, wp, lp) : ::DefWindowProcW(hwnd, msg, wp, lp);
    }

    OklabNativeUi::CurveInteractionController controller_{};
    const Preview& preview_;
    std::optional<std::array<float, kHistBins>> overrideHist_;
    CspPlus::NativeThemeColors theme_{};
    LANGID lang_ = 0x0409;
    UINT dpi_ = 96;
    OklabNativeUi::CurvesDialogLayout layout_{};
    bool fixedCanvas_ = false;
    bool hasWorkAreaOverride_ = false;
    RECT workAreaOverride_{};
    SIZE maxTrackFloor_{0, 0};
    int scrollX_ = 0;
    int maxScrollX_ = 0;
    int scrollY_ = 0;
    int maxScrollY_ = 0;
    bool accepted_ = false;
    bool syncing_ = false;
    int histTicks_ = 0;

    HWND hwnd_ = nullptr;
    HBRUSH bgBrush_ = nullptr;
    HBRUSH editBrush_ = nullptr;
    HFONT font_ = nullptr;
    HFONT smallFont_ = nullptr;

    HWND lblChannel_ = nullptr;
    std::array<HWND, kChannelCount> btnChannels_{};
    std::array<OwnerButtonState, kChannelCount> btnChannelStates_{};
    CurveCanvasHost canvasHost_{};
    HWND hwndGraph_ = nullptr;
    HWND lblInput_ = nullptr;
    HWND editInput_ = nullptr;
    HWND lblOutput_ = nullptr;
    HWND editOutput_ = nullptr;
    HWND btnRemove_ = nullptr;
    OwnerButtonState btnRemoveState_{};
    HWND chkPreview_ = nullptr;
    DarkCheckboxContext* chkPreviewCtx_ = nullptr;
    HWND lblStatus_ = nullptr;
    HWND btnReset_ = nullptr;
    OwnerButtonState btnResetState_{};
    HWND btnCancel_ = nullptr;
    OwnerButtonState btnCancelState_{};
    HWND btnApply_ = nullptr;
    OwnerButtonState btnApplyState_{};
};

class OklabCurvesLayer final : public AdjustmentLayer
{
public:
    OklabCurvesLayer()
        : AdjustmentLayer(CustomAdjustmentLayer::CspPlusStart + 1, "cspplus.create.oklabcurves", L"STRID_OKCURVES_NEW") {}

    const wchar_t* Title(LANGID lang) const override
    {
        if (IsChineseLang(lang)) return L"Lab曲线调整图层";
        if (IsJapaneseLang(lang)) return L"OKLab / OKLCH トーンカーブ補正レイヤー";
        return L"OKLab / OKLCH Curves Correction Layer";
    }

    const wchar_t* DefaultLayerName(LANGID lang) const override
    {
        if (IsChineseLang(lang)) return L"Lab曲线";
        if (IsJapaneseLang(lang)) return L"OKLab トーンカーブ";
        return L"OKLab Curves";
    }

    Parameters DefaultParameters() const override { return Serialize(CurveState{}); }
    Parameters NormalizeParameters(const Parameters& parameters) const override { return Serialize(Deserialize(parameters)); }
    size_t ParameterWordLimit() const override { return 2 + kChannelCount * kMaxPoints + 4; }

    std::unique_ptr<const RowRenderer> PrepareRender(const Parameters& parameters, const RowRenderer*) const override
    {
        return std::make_unique<CurvesRenderer>(Deserialize(parameters));
    }

    bool SupportsParallelPreview() const override { return true; }

    bool BeginSourceObservation(const void* info) const override
    {
        gHistogram.Reset(info);
        return true;
    }

    void EndSourceObservation() const override { gHistogram.ClearTarget(); }

    std::unique_ptr<SourceRowObserver> ObserveSource(const void* info) const override
    {
        if (gHistogram.targetInfo.load(std::memory_order_acquire) != info)
            return {};
        return std::make_unique<HistogramObserver>();
    }

    bool Edit(HWND owner, Parameters& parameters, const Preview& preview, bool allowCanvasNavigation) const override
    {
        NativeCurvesDialog dialog(Deserialize(parameters), preview);
        if (!dialog.RunModal(owner, allowCanvasNavigation))
            return false;
        parameters = Serialize(dialog.Result());
        return true;
    }
};
} // namespace Curves

// ============================================================================
// Layer 2: OKLab Hue / Saturation / Lightness Adjustment Layer
// ============================================================================
namespace HueSat
{
using namespace OklabHueSatMath;

class HueSatRenderer final : public RowRenderer
{
public:
    explicit HueSatRenderer(const HueSatState& state) : compiled(CompiledHueSat::Build(state)) {}

    void RenderRow(const PixelRow& row) const override
    {
        if (compiled.identity)
        {
            row.CopyBgr();
            return;
        }
        row.TransformBgr([this](uint8_t* dst, const uint8_t* src) {
            compiled.TransformBgrPixel(dst, src);
        });
    }

private:
    CompiledHueSat compiled;
};

struct HueRangeHost
{
    HueSatState* state = nullptr;
    size_t* activeBand = nullptr;
    OklabNativeUi::HueRangeInteractionController controller{};
    CspPlus::NativeThemeColors theme{};
    UINT dpi = 96;
    std::function<void()> onChanged;
};

LRESULT CALLBACK HueRangeWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    auto* host = reinterpret_cast<HueRangeHost*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg)
    {
    case WM_NCCREATE:
    {
        auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lp);
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
    case WM_PRINTCLIENT:
    {
        PAINTSTRUCT ps{};
        HDC dc = (msg == WM_PRINTCLIENT) ? reinterpret_cast<HDC>(wp) : ::BeginPaint(hwnd, &ps);
        if (dc && host && host->state && host->activeBand)
        {
            RECT rc{};
            ::GetClientRect(hwnd, &rc);
            OklabNativeUi::RenderHueRangeD2D(dc, rc.right - rc.left, rc.bottom - rc.top,
                host->dpi, *host->state, *host->activeBand, host->theme);
        }
        if (msg == WM_PAINT)
            ::EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_LBUTTONDOWN:
        if (host && host->state && host->activeBand)
        {
            RECT rc{};
            ::GetClientRect(hwnd, &rc);
            if (host->controller.OnLeftDown(*host->state, *host->activeBand,
                    rc.right - rc.left, host->dpi, GET_X_LPARAM(lp)))
            {
                ::SetCapture(hwnd);
            }
        }
        return 0;
    case WM_MOUSEMOVE:
        if (host && host->state && host->activeBand && host->controller.dragTarget >= 0)
        {
            RECT rc{};
            ::GetClientRect(hwnd, &rc);
            if (host->controller.OnMouseMove(*host->state, *host->activeBand,
                    rc.right - rc.left, host->dpi, GET_X_LPARAM(lp)))
            {
                ::InvalidateRect(hwnd, nullptr, FALSE);
                if (host->onChanged) host->onChanged();
            }
        }
        return 0;
    case WM_LBUTTONUP:
        if (host)
        {
            host->controller.OnLeftUp();
            if (::GetCapture() == hwnd)
                ::ReleaseCapture();
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (host)
            host->controller.OnLeftUp();
        return 0;
    default:
        break;
    }
    return ::DefWindowProcW(hwnd, msg, wp, lp);
}

class NativeHueSatDialog final
{
public:
    enum class PickerMode { None, Pick, Add, Subtract };

    enum ControlId : int
    {
        IdBand0      = 2000, // 2000..2006
        IdSliderHue  = 2010,
        IdSliderSat  = 2011,
        IdSliderLit  = 2012,
        IdEditHue    = 2020,
        IdEditSat    = 2021,
        IdEditLit    = 2022,
        IdPick       = 2030,
        IdPickAdd    = 2031,
        IdPickSub    = 2032,
        IdColorize   = 2033,
        IdStatus     = 2034,
        IdRange      = 2035,
        IdRangeHelp  = 2036,
        IdPreview    = 2037,
        IdReset      = 2040,
        IdCancel     = 2041,
        IdApply      = 2042
    };

    NativeHueSatDialog(HueSatState initial, const Preview& previewCb)
        : state_(NormalizeState(initial)), preview_(previewCb) {}

    ~NativeHueSatDialog()
    {
        StopSampling();
        DestroyResources();
    }

    bool Accepted() const noexcept { return accepted_; }
    const HueSatState& Result() const noexcept { return state_; }
    HWND GetHwnd() const noexcept { return hwnd_; }
    const OklabNativeUi::HueSatDialogLayout& Layout() const noexcept { return layout_; }
    int MaxScrollX() const noexcept { return maxScrollX_; }
    int MaxScrollY() const noexcept { return maxScrollY_; }
    bool HScrollEnabled() const noexcept { return maxScrollX_ > 0; }
    bool ScrollEnabled() const noexcept { return maxScrollY_ > 0; }
    HWND ResetHwnd() const noexcept { return btnReset_; }
    HWND CancelHwnd() const noexcept { return btnCancel_; }
    HWND ApplyHwnd() const noexcept { return btnApply_; }
    void SetInitialBand(size_t band) noexcept
    {
        activeBand_ = (band < kBandCount) ? band : 0u;
    }

    bool Create(HWND owner, UINT forceDpi = 0, bool offscreen = false,
        bool fixedCanvas = false, const RECT* workAreaOverride = nullptr)
    {
        RegisterClassesOnce();
        theme_ = CspPlus::CspPlusHost::GetNativeThemeColors();
        lang_ = CspPlus::CspPlusHost::GetHostLanguage();
        dpi_ = forceDpi ? forceDpi : QueryWindowDpi(owner);
        fixedCanvas_ = fixedCanvas;
        scrollX_ = 0;
        maxScrollX_ = 0;
        scrollY_ = 0;
        maxScrollY_ = 0;
        hasWorkAreaOverride_ = (workAreaOverride != nullptr);
        if (workAreaOverride)
            workAreaOverride_ = *workAreaOverride;

        const DWORD style = fixedCanvas
            ? (WS_POPUP | WS_CLIPCHILDREN)
            : (WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN);
        const DWORD exStyle = (fixedCanvas ? 0u : WS_EX_DLGMODALFRAME) |
            (offscreen ? (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE) : 0u);

        RECT workArea = workAreaOverride ? *workAreaOverride : QueryWorkAreaForWindow(owner);
        const int workW = (std::max)(160, static_cast<int>(workArea.right - workArea.left));
        const int workH = (std::max)(160, static_cast<int>(workArea.bottom - workArea.top));

        const UINT ncDpi = QueryEffectiveNonClientDpi(owner);
        int maxClientW = 0;
        int maxClientH = 0;
        if (!fixedCanvas)
        {
            RECT probeRc{0, 0, 200, 200};
            AdjustWindowRectForTargetDpi(&probeRc, style, FALSE, exStyle, ncDpi);
            maxClientW = (std::max)(120, workW - static_cast<int>((probeRc.right - probeRc.left) - 200));
            maxClientH = (std::max)(120, workH - static_cast<int>((probeRc.bottom - probeRc.top) - 200));
        }

        layout_ = OklabNativeUi::ComputeHueSatDialogLayout(dpi_, maxClientW, maxClientH);
        DWORD createStyle = style;
        int reqClientW = layout_.viewportWidth > 0 ? layout_.viewportWidth : layout_.clientWidth;
        int reqClientH = layout_.viewportHeight > 0 ? layout_.viewportHeight : layout_.clientHeight;
        int initWinClientW = reqClientW;
        int initWinClientH = reqClientH;
        if (!fixedCanvas)
        {
            if (layout_.vScrollRequired)
            {
                createStyle |= WS_VSCROLL;
                const int vScrollW = QuerySystemMetricForDpi(SM_CXVSCROLL, ncDpi);
                initWinClientW = (std::min)(maxClientW, reqClientW + vScrollW);
                reqClientH = (std::min)(maxClientH, reqClientH);
                initWinClientH = reqClientH;
            }
            if (layout_.hScrollRequired)
            {
                createStyle |= WS_HSCROLL;
                const int hScrollH = QuerySystemMetricForDpi(SM_CYHSCROLL, ncDpi);
                initWinClientH = (std::min)(maxClientH, initWinClientH + hScrollH);
                reqClientW = (std::min)(maxClientW, reqClientW);
                initWinClientW = (std::min)(maxClientW, initWinClientW);
            }
        }

        RECT winRc{0, 0, initWinClientW, initWinClientH};
        AdjustWindowRectForTargetDpi(&winRc, createStyle, FALSE, exStyle, ncDpi);
        const int winW = fixedCanvas ? static_cast<int>(winRc.right - winRc.left)
                                     : (std::min)(workW, static_cast<int>(winRc.right - winRc.left));
        const int winH = fixedCanvas ? static_cast<int>(winRc.bottom - winRc.top)
                                     : (std::min)(workH, static_cast<int>(winRc.bottom - winRc.top));

        int posX = offscreen ? -32000 : CW_USEDEFAULT;
        int posY = offscreen ? -32000 : CW_USEDEFAULT;
        if (!offscreen)
        {
            RECT refRc{};
            if (owner && ::IsWindow(owner) && ::GetWindowRect(owner, &refRc))
            {
                posX = refRc.left + ((refRc.right - refRc.left) - winW) / 2;
                posY = refRc.top + ((refRc.bottom - refRc.top) - winH) / 2;
            }
            else
            {
                posX = workArea.left + (workW - winW) / 2;
                posY = workArea.top + (workH - winH) / 2;
            }
            posX = (std::clamp)(posX, static_cast<int>(workArea.left), (std::max)(static_cast<int>(workArea.left), static_cast<int>(workArea.right) - winW));
            posY = (std::clamp)(posY, static_cast<int>(workArea.top), (std::max)(static_cast<int>(workArea.top), static_cast<int>(workArea.bottom) - winH));
        }

        int trackFloorW = 0;
        int trackFloorH = 0;
        if (fixedCanvas)
        {
            trackFloorW = winW + 32;
            trackFloorH = winH + 32;
        }
        else if (workAreaOverride)
        {
            if (workW > ::GetSystemMetrics(SM_CXMAXTRACK)) trackFloorW = workW + 32;
            if (workH > ::GetSystemMetrics(SM_CYMAXTRACK)) trackFloorH = workH + 32;
        }
        maxTrackFloor_ = {trackFloorW, trackFloorH};
        ScopedMaxTrackFloor scopedFloor(trackFloorW, trackFloorH);

        const std::wstring title = LangStr(L"STRID_OKHUESAT_TITLE", L"OKLab Hue / Saturation / Lightness");
        hwnd_ = ::CreateWindowExW(exStyle, kHueSatDlgClass, title.c_str(), createStyle,
            posX, posY, winW, winH, offscreen ? nullptr : owner, nullptr, ::GetModuleHandleW(nullptr), this);
        if (!hwnd_)
            return false;

        if (!fixedCanvas)
        {
            ApplyDarkTitleBar(hwnd_, theme_.isDark);
            SyncWindowClientSizeExact(hwnd_, reqClientW, reqClientH, workW, workH);
        }
        UpdateScrollBarsForClientHeight();
        return true;
    }

    bool RunModal(HWND owner, bool allowCanvasNavigation)
    {
        if (!Create(owner, 0, false))
            return false;
        RunNativeModalLoop(hwnd_, owner, !allowCanvasNavigation,
            [this](const MSG& msg) { return HandleKeyDown(msg); },
            [this](const MSG& msg) { return HandleOwnerMouse(msg); });
        return accepted_;
    }

    void CloseDialog()
    {
        StopSampling();
        if (hwnd_ && ::IsWindow(hwnd_))
            ::DestroyWindow(hwnd_);
    }

private:
    static void RegisterClassesOnce() noexcept
    {
        RegisterWindowClassesOnce();
        static std::atomic<bool> done{false};
        if (done.exchange(true, std::memory_order_acq_rel))
            return;
        HINSTANCE hInst = ::GetModuleHandleW(nullptr);
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.hInstance = hInst;
        wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);

        wc.lpfnWndProc = HueRangeWndProc;
        wc.lpszClassName = kHueRangeClass;
        ::RegisterClassExW(&wc);

        wc.lpfnWndProc = DialogWndProc;
        wc.lpszClassName = kHueSatDlgClass;
        ::RegisterClassExW(&wc);
    }

    void RecreateGdiResources() noexcept
    {
        DestroyResources();
        bgBrush_ = ::CreateSolidBrush(theme_.windowBg);
        editBrush_ = ::CreateSolidBrush(theme_.controlBg);
        font_ = CreateUiFont(layout_.fontHeightPx, lang_, false);
        smallFont_ = CreateUiFont(layout_.smallFontHeightPx, lang_, false);
    }

    void DestroyResources() noexcept
    {
        if (bgBrush_) { ::DeleteObject(bgBrush_); bgBrush_ = nullptr; }
        if (editBrush_) { ::DeleteObject(editBrush_); editBrush_ = nullptr; }
        if (font_) { ::DeleteObject(font_); font_ = nullptr; }
        if (smallFont_) { ::DeleteObject(smallFont_); smallFont_ = nullptr; }
    }

    HWND MakeStatic(const RECT& r, const std::wstring& text, DWORD extraStyle = SS_LEFT | SS_CENTERIMAGE, HFONT f = nullptr)
    {
        HWND h = ::CreateWindowExW(0, L"STATIC", text.c_str(),
            WS_CHILD | WS_VISIBLE | extraStyle,
            r.left, r.top, r.right - r.left, r.bottom - r.top,
            hwnd_, nullptr, ::GetModuleHandleW(nullptr), nullptr);
        if (h) ::SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(f ? f : font_), FALSE);
        return h;
    }

    HWND MakeOwnerButton(const RECT& r, int id, const std::wstring& text, OwnerButtonState& st)
    {
        HWND h = ::CreateWindowExW(0, L"BUTTON", text.c_str(),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            r.left, r.top, r.right - r.left, r.bottom - r.top,
            hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), ::GetModuleHandleW(nullptr), nullptr);
        if (h)
        {
            ::SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font_), FALSE);
            ::SetWindowSubclass(h, HoverButtonSubclassProc, kHoverBtnSubclassId, reinterpret_cast<DWORD_PTR>(&st));
        }
        return h;
    }

    HWND MakeSignedEdit(const RECT& r, int id)
    {
        HWND h = ::CreateWindowExW(0, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER | ES_CENTER | ES_AUTOHSCROLL,
            r.left, r.top, r.right - r.left, r.bottom - r.top,
            hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), ::GetModuleHandleW(nullptr), nullptr);
        if (h)
        {
            ::SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font_), FALSE);
            ::SendMessageW(h, EM_SETLIMITTEXT, 5, 0);
        }
        return h;
    }

    void OnCreate(HWND hwnd)
    {
        syncing_ = true;
        hwnd_ = hwnd;
        RecreateGdiResources();

        const std::array<std::pair<const wchar_t*, const wchar_t*>, kBandCount> bandText{{
            {L"STRID_OKHUESAT_ALL", L"Master"},
            {L"STRID_OKHUESAT_REDS", L"Reds"},
            {L"STRID_OKHUESAT_YELLOWS", L"Yellows"},
            {L"STRID_OKHUESAT_GREENS", L"Greens"},
            {L"STRID_OKHUESAT_CYANS", L"Cyans"},
            {L"STRID_OKHUESAT_BLUES", L"Blues"},
            {L"STRID_OKHUESAT_MAGENTAS", L"Magentas"}
        }};
        for (size_t i = 0; i < kBandCount; ++i)
        {
            btnBands_[i] = MakeOwnerButton(layout_.btnBands[i], IdBand0 + static_cast<int>(i),
                LangStr(bandText[i].first, bandText[i].second), btnBandStates_[i]);
        }

        const std::array<std::pair<const wchar_t*, const wchar_t*>, 3> sliderLabels{{
            {L"STRID_OKHUESAT_HUE", L"Hue"},
            {L"STRID_OKHUESAT_SATURATION", L"Saturation"},
            {L"STRID_OKHUESAT_LIGHTNESS", L"Lightness"}
        }};
        const std::array<int, 3> mins{-180, -100, -100};
        const std::array<int, 3> maxs{180, 100, 100};
        const std::array<int, 3> slIds{IdSliderHue, IdSliderSat, IdSliderLit};
        const std::array<int, 3> edIds{IdEditHue, IdEditSat, IdEditLit};

        for (size_t i = 0; i < 3; ++i)
        {
            lblSliders_[i] = MakeStatic(layout_.lblSliders[i], LangStr(sliderLabels[i].first, sliderLabels[i].second));
            sliderData_[i].minVal = mins[i];
            sliderData_[i].maxVal = maxs[i];
            sliderData_[i].value = 0;
            sliderData_[i].controlId = slIds[i];
            sliderData_[i].dpi = layout_.effectiveDpi;
            sliderData_[i].theme = theme_;
            hwndSliders_[i] = ::CreateWindowExW(0, kDarkSliderClass, L"",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                layout_.sliders[i].left, layout_.sliders[i].top,
                OklabNativeUi::RectWidth(layout_.sliders[i]), OklabNativeUi::RectHeight(layout_.sliders[i]),
                hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(slIds[i])),
                ::GetModuleHandleW(nullptr), &sliderData_[i]);
            editSliders_[i] = MakeSignedEdit(layout_.editSliders[i], edIds[i]);
        }

        for (size_t i = 0; i < 3; ++i)
        {
            btnPickerStates_[i].pickerGlyph = static_cast<int>(i) + 1;
            btnPickers_[i] = MakeOwnerButton(layout_.btnPickers[i], IdPick + static_cast<int>(i),
                L"", btnPickerStates_[i]);
        }

        chkColorize_ = ::CreateWindowExW(0, L"BUTTON",
            LangStr(L"STRID_OKHUESAT_COLORIZE", L"Colorize").c_str(),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
            layout_.chkColorize.left, layout_.chkColorize.top,
            OklabNativeUi::RectWidth(layout_.chkColorize), OklabNativeUi::RectHeight(layout_.chkColorize),
            hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IdColorize)),
            ::GetModuleHandleW(nullptr), nullptr);
        if (chkColorize_)
        {
            ::SendMessageW(chkColorize_, WM_SETFONT, reinterpret_cast<WPARAM>(font_), FALSE);
            chkColorizeCtx_ = AttachDarkCheckbox(chkColorize_, theme_, layout_.effectiveDpi, font_);
        }

        lblStatus_ = MakeStatic(layout_.lblStatus, L"", SS_RIGHT | SS_CENTERIMAGE, smallFont_);

        rangeHost_.state = &state_;
        rangeHost_.activeBand = &activeBand_;
        rangeHost_.theme = theme_;
        rangeHost_.dpi = layout_.effectiveDpi;
        rangeHost_.onChanged = [this] { PushPreview(); };
        hwndRange_ = ::CreateWindowExW(0, kHueRangeClass, L"",
            WS_CHILD | WS_VISIBLE,
            layout_.rangeCanvas.left, layout_.rangeCanvas.top,
            OklabNativeUi::RectWidth(layout_.rangeCanvas), OklabNativeUi::RectHeight(layout_.rangeCanvas),
            hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IdRange)),
            ::GetModuleHandleW(nullptr), &rangeHost_);

        lblRangeHelp_ = MakeStatic(layout_.lblRangeHelp,
            LangStr(L"STRID_OKHUESAT_RANGE_HELP", L"Inner handles set full strength. Outer handles set falloff."),
            SS_LEFT | SS_CENTERIMAGE, smallFont_);

        chkPreview_ = ::CreateWindowExW(0, L"BUTTON",
            LangStr(L"STRID_CUSTOMADJUSTMENT_PREVIEW", L"Preview").c_str(),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
            layout_.chkPreview.left, layout_.chkPreview.top,
            OklabNativeUi::RectWidth(layout_.chkPreview), OklabNativeUi::RectHeight(layout_.chkPreview),
            hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IdPreview)),
            ::GetModuleHandleW(nullptr), nullptr);
        if (chkPreview_)
        {
            ::SendMessageW(chkPreview_, WM_SETFONT, reinterpret_cast<WPARAM>(font_), FALSE);
            chkPreviewCtx_ = AttachDarkCheckbox(chkPreview_, theme_, layout_.effectiveDpi, font_);
            CustomAdjustmentLayer::BindPreviewCheckbox(chkPreview_, preview_.setEnabled);
        }

        btnReset_ = MakeOwnerButton(layout_.btnReset, IdReset,
            LangStr(L"STRID_OKHUESAT_RESET", L"Reset Range"), btnResetState_);
        btnCancel_ = MakeOwnerButton(layout_.btnCancel, IdCancel,
            LangStr(L"STRING_CANCEL", L"Cancel"), btnCancelState_);
        btnApplyState_.primaryAccent = true;
        btnApply_ = MakeOwnerButton(layout_.btnApply, IdApply,
            LangStr(L"STRING_OK", L"OK"), btnApplyState_);

        SyncUi();
    }

    void RepositionAllChildren(bool updateFonts) noexcept
    {
        const int dx = -scrollX_;
        const int dy = -scrollY_;
        auto moveCtrl = [dx, dy, updateFonts](HWND h, const RECT& r, HFONT f) {
            if (!h) return;
            if (updateFonts && f)
                ::SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(f), FALSE);
            ::MoveWindow(h, r.left + dx, r.top + dy, r.right - r.left, r.bottom - r.top, TRUE);
        };
        for (size_t i = 0; i < kBandCount; ++i)
            moveCtrl(btnBands_[i], layout_.btnBands[i], font_);
        for (size_t i = 0; i < 3; ++i)
        {
            moveCtrl(lblSliders_[i], layout_.lblSliders[i], font_);
            moveCtrl(hwndSliders_[i], layout_.sliders[i], nullptr);
            moveCtrl(editSliders_[i], layout_.editSliders[i], font_);
            moveCtrl(btnPickers_[i], layout_.btnPickers[i], font_);
        }
        moveCtrl(chkColorize_, layout_.chkColorize, font_);
        moveCtrl(lblStatus_, layout_.lblStatus, smallFont_);
        moveCtrl(hwndRange_, layout_.rangeCanvas, nullptr);
        moveCtrl(lblRangeHelp_, layout_.lblRangeHelp, smallFont_);
        moveCtrl(chkPreview_, layout_.chkPreview, font_);
        moveCtrl(btnReset_, layout_.btnReset, font_);
        moveCtrl(btnCancel_, layout_.btnCancel, font_);
        moveCtrl(btnApply_, layout_.btnApply, font_);
    }

    void UpdateScrollBarsForClientHeight() noexcept
    {
        if (!hwnd_ || !::IsWindow(hwnd_))
            return;
        RECT cli{};
        if (!::GetClientRect(hwnd_, &cli))
            return;
        const int actualW = static_cast<int>(cli.right - cli.left);
        const int actualH = static_cast<int>(cli.bottom - cli.top);
        const int contentW = layout_.clientWidth;
        const int contentH = layout_.clientHeight;
        const int newMaxScrollX = (contentW > actualW && actualW > 0) ? (contentW - actualW) : 0;
        const int newMaxScrollY = (contentH > actualH && actualH > 0) ? (contentH - actualH) : 0;
        const int clampedX = (std::clamp)(scrollX_, 0, newMaxScrollX);
        const int clampedY = (std::clamp)(scrollY_, 0, newMaxScrollY);
        const bool scrollChanged = (clampedX != scrollX_) || (clampedY != scrollY_);
        maxScrollX_ = newMaxScrollX;
        maxScrollY_ = newMaxScrollY;
        scrollX_ = clampedX;
        scrollY_ = clampedY;

        if (maxScrollX_ > 0)
        {
            const LONG_PTR st = ::GetWindowLongPtrW(hwnd_, GWL_STYLE);
            if ((st & WS_HSCROLL) == 0)
                ::SetWindowLongPtrW(hwnd_, GWL_STYLE, st | WS_HSCROLL);
            SCROLLINFO si{};
            si.cbSize = sizeof(si);
            si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
            si.nMin = 0;
            si.nMax = (std::max)(0, contentW - 1);
            si.nPage = static_cast<UINT>(actualW);
            si.nPos = scrollX_;
            ::ShowScrollBar(hwnd_, SB_HORZ, TRUE);
            ::SetScrollInfo(hwnd_, SB_HORZ, &si, TRUE);
        }
        else
        {
            ::ShowScrollBar(hwnd_, SB_HORZ, FALSE);
        }

        if (maxScrollY_ > 0)
        {
            const LONG_PTR st = ::GetWindowLongPtrW(hwnd_, GWL_STYLE);
            if ((st & WS_VSCROLL) == 0)
                ::SetWindowLongPtrW(hwnd_, GWL_STYLE, st | WS_VSCROLL);
            SCROLLINFO si{};
            si.cbSize = sizeof(si);
            si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
            si.nMin = 0;
            si.nMax = (std::max)(0, contentH - 1);
            si.nPage = static_cast<UINT>(actualH);
            si.nPos = scrollY_;
            ::ShowScrollBar(hwnd_, SB_VERT, TRUE);
            ::SetScrollInfo(hwnd_, SB_VERT, &si, TRUE);
        }
        else
        {
            ::ShowScrollBar(hwnd_, SB_VERT, FALSE);
        }
        if (scrollChanged)
            RepositionAllChildren(false);
    }

    void ScrollToX(int newX) noexcept
    {
        const int clamped = (std::clamp)(newX, 0, maxScrollX_);
        if (clamped == scrollX_)
            return;
        scrollX_ = clamped;
        if (hwnd_ && maxScrollX_ > 0)
        {
            SCROLLINFO si{};
            si.cbSize = sizeof(si);
            si.fMask = SIF_POS;
            si.nPos = scrollX_;
            ::SetScrollInfo(hwnd_, SB_HORZ, &si, TRUE);
        }
        RepositionAllChildren(false);
        if (hwnd_)
            ::InvalidateRect(hwnd_, nullptr, TRUE);
    }

    void ScrollToY(int newY) noexcept
    {
        const int clamped = (std::clamp)(newY, 0, maxScrollY_);
        if (clamped == scrollY_)
            return;
        scrollY_ = clamped;
        if (hwnd_ && maxScrollY_ > 0)
        {
            SCROLLINFO si{};
            si.cbSize = sizeof(si);
            si.fMask = SIF_POS;
            si.nPos = scrollY_;
            ::SetScrollInfo(hwnd_, SB_VERT, &si, TRUE);
        }
        RepositionAllChildren(false);
        if (hwnd_)
            ::InvalidateRect(hwnd_, nullptr, TRUE);
    }

    void ApplyDpiLayout(UINT newDpi, const RECT* suggestedWinRect)
    {
        dpi_ = newDpi;
        const DWORD style = static_cast<DWORD>(::GetWindowLongPtrW(hwnd_, GWL_STYLE))
            & ~static_cast<DWORD>(WS_VSCROLL | WS_HSCROLL);
        const DWORD exStyle = static_cast<DWORD>(::GetWindowLongPtrW(hwnd_, GWL_EXSTYLE));
        RECT workArea = hasWorkAreaOverride_ ? workAreaOverride_ : QueryWorkAreaForWindow(hwnd_);
        const int workW = (std::max)(160, static_cast<int>(workArea.right - workArea.left));
        const int workH = (std::max)(160, static_cast<int>(workArea.bottom - workArea.top));

        const UINT ncDpi = QueryEffectiveNonClientDpi(hwnd_);
        int maxClientW = 0;
        int maxClientH = 0;
        if (!fixedCanvas_)
        {
            RECT probeRc{0, 0, 200, 200};
            AdjustWindowRectForTargetDpi(&probeRc, style, FALSE, exStyle, ncDpi);
            maxClientW = (std::max)(120, workW - static_cast<int>((probeRc.right - probeRc.left) - 200));
            maxClientH = (std::max)(120, workH - static_cast<int>((probeRc.bottom - probeRc.top) - 200));
        }

        layout_ = OklabNativeUi::ComputeHueSatDialogLayout(dpi_, maxClientW, maxClientH);
        scrollX_ = 0;
        scrollY_ = 0;
        RecreateGdiResources();
        rangeHost_.dpi = layout_.effectiveDpi;
        for (auto& sd : sliderData_) sd.dpi = layout_.effectiveDpi;
        if (chkColorizeCtx_) { chkColorizeCtx_->dpi = layout_.effectiveDpi; chkColorizeCtx_->font = font_; }
        if (chkPreviewCtx_) { chkPreviewCtx_->dpi = layout_.effectiveDpi; chkPreviewCtx_->font = font_; }

        RepositionAllChildren(true);

        const int reqClientW = layout_.viewportWidth > 0 ? layout_.viewportWidth : layout_.clientWidth;
        const int reqClientH = layout_.viewportHeight > 0 ? layout_.viewportHeight : layout_.clientHeight;
        RECT winRc{0, 0, reqClientW, reqClientH};
        AdjustWindowRectForTargetDpi(&winRc, style, FALSE, exStyle, ncDpi);
        const int winW = fixedCanvas_ ? static_cast<int>(winRc.right - winRc.left)
                                      : (std::min)(workW, static_cast<int>(winRc.right - winRc.left));
        const int winH = fixedCanvas_ ? static_cast<int>(winRc.bottom - winRc.top)
                                      : (std::min)(workH, static_cast<int>(winRc.bottom - winRc.top));
        const int x = suggestedWinRect ? suggestedWinRect->left : 0;
        const int y = suggestedWinRect ? suggestedWinRect->top : 0;
        const UINT swpFlags = SWP_NOZORDER | SWP_NOACTIVATE | (suggestedWinRect ? 0u : SWP_NOMOVE);
        ::SetWindowPos(hwnd_, nullptr, x, y, winW, winH, swpFlags);
        UpdateScrollBarsForClientHeight();
        ::InvalidateRect(hwnd_, nullptr, TRUE);
    }

    void StopSampling() noexcept
    {
        samplingPending_ = false;
        if (hwnd_ && ::IsWindow(hwnd_))
            ::KillTimer(hwnd_, kHueSatSampleTimerId);
        CustomAdjustmentLayer::CancelCanvasSample();
    }

    void SetPickerMode(PickerMode mode)
    {
        pickerMode_ = mode;
        btnPickerStates_[0].selected = (pickerMode_ == PickerMode::Pick);
        btnPickerStates_[1].selected = (pickerMode_ == PickerMode::Add);
        btnPickerStates_[2].selected = (pickerMode_ == PickerMode::Subtract);
        for (HWND h : btnPickers_)
            if (h) ::InvalidateRect(h, nullptr, FALSE);
        if (lblStatus_)
        {
            const std::wstring text = (pickerMode_ == PickerMode::None)
                ? std::wstring()
                : LangStr(L"STRID_OKHUESAT_PICK_HINT", L"Click a color on the canvas.");
            ::SetWindowTextW(lblStatus_, text.c_str());
        }
    }

    void PollSample()
    {
        std::optional<SourceColor> color;
        if (CustomAdjustmentLayer::ReadCanvasSample(color))
        {
            StopSampling();
            if (!color)
            {
                if (lblStatus_) ::SetWindowTextW(lblStatus_, LangStr(L"STRID_OKHUESAT_PICK_FAILED", L"Could not sample here.").c_str());
                return;
            }
            const ok_color::HSL hsl = ok_color::srgb_to_okhsl({(*color)[2] / 255.0f, (*color)[1] / 255.0f, (*color)[0] / 255.0f});
            if (!std::isfinite(hsl.s) || hsl.s <= 0.04f)
            {
                if (lblStatus_) ::SetWindowTextW(lblStatus_, LangStr(L"STRID_OKHUESAT_NEUTRAL", L"Pick a colored pixel.").c_str());
                return;
            }
            const int sampleDeg = WrapDeg(static_cast<int>(std::lround(hsl.h * 360.0f)));
            if (activeBand_ == 0)
                activeBand_ = static_cast<size_t>(FindNearestColorBand(float(sampleDeg)));
            HueRange& range = state_.ranges[activeBand_ - 1];
            if (pickerMode_ == PickerMode::Pick)
                range = MakeRangeFromCenter(sampleDeg, 18, 18);
            else if (pickerMode_ == PickerMode::Add)
                range = ExpandRangeWithHue(range, sampleDeg);
            else if (pickerMode_ == PickerMode::Subtract)
                range = NarrowRangeWithHue(range, sampleDeg);
            if (lblStatus_) ::SetWindowTextW(lblStatus_, L"");
            SyncUi();
            PushPreview();
            return;
        }
        if (++samplePolls_ >= 20)
        {
            StopSampling();
            if (lblStatus_) ::SetWindowTextW(lblStatus_, LangStr(L"STRID_OKHUESAT_PICK_FAILED", L"Could not sample here.").c_str());
        }
    }

    void PushPreview()
    {
        if (preview_.update)
            preview_.update(Serialize(state_));
    }

    void SyncNumbersAndRange()
    {
        syncing_ = true;
        const auto& b = state_.bands[activeBand_];
        if (editSliders_[0]) ::SetWindowTextW(editSliders_[0], std::to_wstring(b.hue).c_str());
        if (editSliders_[1]) ::SetWindowTextW(editSliders_[1], std::to_wstring(b.saturation).c_str());
        if (editSliders_[2]) ::SetWindowTextW(editSliders_[2], std::to_wstring(b.lightness).c_str());
        if (hwndRange_) ::InvalidateRect(hwndRange_, nullptr, FALSE);
        syncing_ = false;
    }

    void SyncUi()
    {
        syncing_ = true;
        if (chkColorize_)
        {
            ::SendMessageW(chkColorize_, BM_SETCHECK, state_.colorize ? BST_CHECKED : BST_UNCHECKED, 0);
            ::InvalidateRect(chkColorize_, nullptr, FALSE);
        }
        for (size_t i = 0; i < kBandCount; ++i)
        {
            btnBandStates_[i].selected = (i == activeBand_);
            if (btnBands_[i])
            {
                ::EnableWindow(btnBands_[i], (!state_.colorize || i == 0) ? TRUE : FALSE);
                ::InvalidateRect(btnBands_[i], nullptr, FALSE);
            }
        }
        const auto& b = state_.bands[activeBand_];
        sliderData_[0].value = b.hue;
        sliderData_[1].value = b.saturation;
        sliderData_[2].value = b.lightness;
        for (HWND h : hwndSliders_)
            if (h) ::InvalidateRect(h, nullptr, FALSE);
        if (editSliders_[0]) ::SetWindowTextW(editSliders_[0], std::to_wstring(b.hue).c_str());
        if (editSliders_[1]) ::SetWindowTextW(editSliders_[1], std::to_wstring(b.saturation).c_str());
        if (editSliders_[2]) ::SetWindowTextW(editSliders_[2], std::to_wstring(b.lightness).c_str());

        const bool canPick = !state_.colorize && CustomAdjustmentLayer::CanSampleCanvas();
        if (btnPickers_[0]) ::EnableWindow(btnPickers_[0], canPick ? TRUE : FALSE);
        if (btnPickers_[1]) ::EnableWindow(btnPickers_[1], (canPick && activeBand_ >= 1) ? TRUE : FALSE);
        if (btnPickers_[2]) ::EnableWindow(btnPickers_[2], (canPick && activeBand_ >= 1) ? TRUE : FALSE);
        btnPickerStates_[0].selected = (pickerMode_ == PickerMode::Pick);
        btnPickerStates_[1].selected = (pickerMode_ == PickerMode::Add);
        btnPickerStates_[2].selected = (pickerMode_ == PickerMode::Subtract);
        for (HWND h : btnPickers_)
            if (h) ::InvalidateRect(h, nullptr, FALSE);
        if (hwndRange_) ::InvalidateRect(hwndRange_, nullptr, FALSE);
        syncing_ = false;
    }

    void OnEditChanged(size_t idx)
    {
        if (syncing_ || idx >= 3) return;
        const auto v = ParseIntStrict(GetEditText(editSliders_[idx]));
        if (!v) return;
        const int clamped = (std::clamp)(*v, sliderData_[idx].minVal, sliderData_[idx].maxVal);
        if (idx == 0) state_.bands[activeBand_].hue = clamped;
        else if (idx == 1) state_.bands[activeBand_].saturation = clamped;
        else state_.bands[activeBand_].lightness = clamped;
        sliderData_[idx].value = clamped;
        if (hwndSliders_[idx]) ::InvalidateRect(hwndSliders_[idx], nullptr, FALSE);
        if (hwndRange_) ::InvalidateRect(hwndRange_, nullptr, FALSE);
        PushPreview();
    }

    bool HandleKeyDown(const MSG& msg)
    {
        const HWND focused = ::GetFocus();
        const bool editFocused = (focused == editSliders_[0] || focused == editSliders_[1] || focused == editSliders_[2]);
        if (msg.wParam == VK_ESCAPE)
        {
            if (pickerMode_ != PickerMode::None)
            {
                SetPickerMode(PickerMode::None);
                return true;
            }
            accepted_ = false;
            CloseDialog();
            return true;
        }
        if (msg.wParam == VK_RETURN)
        {
            if (editFocused)
            {
                SyncUi();
                return true;
            }
            accepted_ = true;
            CloseDialog();
            return true;
        }
        return false;
    }

    bool HandleOwnerMouse(const MSG& msg)
    {
        if (msg.message == WM_MOUSEMOVE)
            return CustomAdjustmentLayer::TrackCanvasMouse(msg);
        if (pickerMode_ != PickerMode::None && msg.message == WM_LBUTTONDOWN)
        {
            if (CustomAdjustmentLayer::RequestCanvasSample(msg))
            {
                samplingPending_ = true;
                samplePolls_ = 0;
                if (hwnd_) ::SetTimer(hwnd_, kHueSatSampleTimerId, 25, nullptr);
            }
            else if (lblStatus_)
            {
                ::SetWindowTextW(lblStatus_, LangStr(L"STRID_OKHUESAT_PICK_FAILED", L"Could not sample here.").c_str());
            }
            return true;
        }
        return false;
    }

    OwnerButtonState* FindButtonState(int id) noexcept
    {
        if (id >= IdBand0 && id < IdBand0 + static_cast<int>(kBandCount))
            return &btnBandStates_[static_cast<size_t>(id - IdBand0)];
        if (id >= IdPick && id <= IdPickSub)
            return &btnPickerStates_[static_cast<size_t>(id - IdPick)];
        if (id == IdReset)  return &btnResetState_;
        if (id == IdCancel) return &btnCancelState_;
        if (id == IdApply)  return &btnApplyState_;
        return nullptr;
    }

    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
    {
        switch (msg)
        {
        case WM_CREATE:
            OnCreate(hwnd);
            return 0;
        case WM_ERASEBKGND:
        {
            HDC dc = reinterpret_cast<HDC>(wp);
            RECT rc{};
            ::GetClientRect(hwnd, &rc);
            if (bgBrush_) ::FillRect(dc, &rc, bgBrush_);
            return 1;
        }
        case WM_CTLCOLORSTATIC:
        {
            HDC dc = reinterpret_cast<HDC>(wp);
            const HWND ctl = reinterpret_cast<HWND>(lp);
            ::SetTextColor(dc, (ctl == lblRangeHelp_ || ctl == lblStatus_) ? theme_.textMuted : theme_.textPrimary);
            ::SetBkColor(dc, theme_.windowBg);
            return reinterpret_cast<LRESULT>(bgBrush_);
        }
        case WM_CTLCOLOREDIT:
        {
            HDC dc = reinterpret_cast<HDC>(wp);
            ::SetTextColor(dc, theme_.textPrimary);
            ::SetBkColor(dc, theme_.controlBg);
            return reinterpret_cast<LRESULT>(editBrush_);
        }
        case WM_DRAWITEM:
        {
            const auto* dis = reinterpret_cast<const DRAWITEMSTRUCT*>(lp);
            if (dis && dis->CtlType == ODT_BUTTON)
            {
                if (auto* st = FindButtonState(static_cast<int>(dis->CtlID)))
                {
                    DrawDarkButton(*dis, *st, theme_, layout_.effectiveDpi, font_);
                    return TRUE;
                }
            }
            return FALSE;
        }
        case WM_SIZE:
            UpdateScrollBarsForClientHeight();
            return 0;
        case WM_HSCROLL:
        {
            if (maxScrollX_ <= 0)
                return 0;
            RECT cli{};
            ::GetClientRect(hwnd, &cli);
            const int page = (std::max)(24, static_cast<int>(cli.right - cli.left));
            const int line = (std::max)(16, OklabNativeUi::ScaleDpi(24, layout_.effectiveDpi));
            int nextX = scrollX_;
            switch (LOWORD(wp))
            {
            case SB_LINELEFT:    nextX -= line; break;
            case SB_LINERIGHT:   nextX += line; break;
            case SB_PAGELEFT:    nextX -= page; break;
            case SB_PAGERIGHT:   nextX += page; break;
            case SB_LEFT:        nextX = 0; break;
            case SB_RIGHT:       nextX = maxScrollX_; break;
            case SB_THUMBTRACK:
            case SB_THUMBPOSITION:
            {
                SCROLLINFO si{};
                si.cbSize = sizeof(si);
                si.fMask = SIF_TRACKPOS;
                if (::GetScrollInfo(hwnd, SB_HORZ, &si))
                    nextX = si.nTrackPos;
                break;
            }
            default:
                break;
            }
            ScrollToX(nextX);
            return 0;
        }
        case WM_VSCROLL:
        {
            if (maxScrollY_ <= 0)
                return 0;
            RECT cli{};
            ::GetClientRect(hwnd, &cli);
            const int page = (std::max)(24, static_cast<int>(cli.bottom - cli.top));
            const int line = (std::max)(16, OklabNativeUi::ScaleDpi(24, layout_.effectiveDpi));
            int nextY = scrollY_;
            switch (LOWORD(wp))
            {
            case SB_LINEUP:      nextY -= line; break;
            case SB_LINEDOWN:    nextY += line; break;
            case SB_PAGEUP:      nextY -= page; break;
            case SB_PAGEDOWN:    nextY += page; break;
            case SB_TOP:         nextY = 0; break;
            case SB_BOTTOM:      nextY = maxScrollY_; break;
            case SB_THUMBTRACK:
            case SB_THUMBPOSITION:
            {
                SCROLLINFO si{};
                si.cbSize = sizeof(si);
                si.fMask = SIF_TRACKPOS;
                if (::GetScrollInfo(hwnd, SB_VERT, &si))
                    nextY = si.nTrackPos;
                break;
            }
            default:
                break;
            }
            ScrollToY(nextY);
            return 0;
        }
        case WM_MOUSEWHEEL:
        {
            if (maxScrollY_ > 0)
            {
                const int delta = GET_WHEEL_DELTA_WPARAM(wp);
                const int step = (std::max)(24, OklabNativeUi::ScaleDpi(36, layout_.effectiveDpi));
                ScrollToY(scrollY_ - (delta / WHEEL_DELTA) * step);
                return 0;
            }
            break;
        }
#ifdef WM_MOUSEHWHEEL
        case WM_MOUSEHWHEEL:
        {
            if (maxScrollX_ > 0)
            {
                const int delta = GET_WHEEL_DELTA_WPARAM(wp);
                const int step = (std::max)(24, OklabNativeUi::ScaleDpi(36, layout_.effectiveDpi));
                ScrollToX(scrollX_ + (delta / WHEEL_DELTA) * step);
                return 0;
            }
            break;
        }
#endif
        case kMsgSliderChanged:
        {
            if (syncing_) return 0;
            const int id = static_cast<int>(wp);
            const int val = static_cast<int>(lp);
            if (id == IdSliderHue) state_.bands[activeBand_].hue = (std::clamp)(val, -180, 180);
            else if (id == IdSliderSat) state_.bands[activeBand_].saturation = (std::clamp)(val, -100, 100);
            else if (id == IdSliderLit) state_.bands[activeBand_].lightness = (std::clamp)(val, -100, 100);
            SyncNumbersAndRange();
            PushPreview();
            return 0;
        }
        case WM_COMMAND:
        {
            const int id = LOWORD(wp);
            const int code = HIWORD(wp);
            if (code == BN_CLICKED)
            {
                if (id >= IdBand0 && id < IdBand0 + static_cast<int>(kBandCount))
                {
                    activeBand_ = static_cast<size_t>(id - IdBand0);
                    if (activeBand_ == 0) SetPickerMode(PickerMode::None);
                    SyncUi();
                    return 0;
                }
                if (id == IdPick || id == IdPickAdd || id == IdPickSub)
                {
                    if (!CustomAdjustmentLayer::CanSampleCanvas())
                    {
                        if (lblStatus_) ::SetWindowTextW(lblStatus_,
                            LangStr(L"STRID_OKHUESAT_PICK_UNAVAILABLE", L"Canvas sampling unavailable.").c_str());
                        return 0;
                    }
                    const PickerMode m = (id == IdPick) ? PickerMode::Pick
                        : (id == IdPickAdd ? PickerMode::Add : PickerMode::Subtract);
                    SetPickerMode(pickerMode_ == m ? PickerMode::None : m);
                    return 0;
                }
                if (id == IdColorize && !syncing_)
                {
                    state_.colorize = (::SendMessageW(chkColorize_, BM_GETCHECK, 0, 0) == BST_CHECKED);
                    if (state_.colorize)
                    {
                        activeBand_ = 0;
                        SetPickerMode(PickerMode::None);
                    }
                    SyncUi();
                    PushPreview();
                    return 0;
                }
                if (id == IdReset)
                {
                    state_.bands[activeBand_] = BandAdjust{};
                    if (activeBand_ >= 1 && activeBand_ <= kColorBandCount)
                        state_.ranges[activeBand_ - 1] = DefaultRanges()[activeBand_ - 1];
                    else
                        state_.colorize = false;
                    SyncUi();
                    PushPreview();
                    return 0;
                }
                if (id == IdApply)
                {
                    accepted_ = true;
                    CloseDialog();
                    return 0;
                }
                if (id == IdCancel)
                {
                    accepted_ = false;
                    CloseDialog();
                    return 0;
                }
            }
            else if (code == EN_CHANGE && (id >= IdEditHue && id <= IdEditLit))
            {
                OnEditChanged(static_cast<size_t>(id - IdEditHue));
                return 0;
            }
            break;
        }
        case WM_TIMER:
            if (wp == kHueSatSampleTimerId)
            {
                PollSample();
                return 0;
            }
            break;
        case WM_DPICHANGED:
            ApplyDpiLayout(HIWORD(wp), reinterpret_cast<const RECT*>(lp));
            return 0;
        case WM_CLOSE:
            accepted_ = false;
            CloseDialog();
            return 0;
        case WM_DESTROY:
            StopSampling();
            if (chkPreview_) CustomAdjustmentLayer::UnbindPreviewCheckbox(chkPreview_);
            hwnd_ = nullptr;
            return 0;
        default:
            break;
        }
        return ::DefWindowProcW(hwnd, msg, wp, lp);
    }

    static LRESULT CALLBACK DialogWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
    {
        if (msg == WM_GETMINMAXINFO)
        {
            const LRESULT defRes = ::DefWindowProcW(hwnd, msg, wp, lp);
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
            if (mmi)
            {
                auto* self = reinterpret_cast<NativeHueSatDialog*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
                const SIZE floorSz = self ? self->maxTrackFloor_ : gPendingMaxTrackFloor;
                if (floorSz.cx > 0 && mmi->ptMaxTrackSize.x < floorSz.cx)
                    mmi->ptMaxTrackSize.x = floorSz.cx;
                if (floorSz.cy > 0 && mmi->ptMaxTrackSize.y < floorSz.cy)
                    mmi->ptMaxTrackSize.y = floorSz.cy;
            }
            return defRes;
        }
        NativeHueSatDialog* self = nullptr;
        if (msg == WM_NCCREATE)
        {
            const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lp);
            self = static_cast<NativeHueSatDialog*>(cs->lpCreateParams);
            ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        else
        {
            self = reinterpret_cast<NativeHueSatDialog*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }
        return self ? self->HandleMessage(hwnd, msg, wp, lp) : ::DefWindowProcW(hwnd, msg, wp, lp);
    }

    HueSatState state_;
    const Preview& preview_;
    size_t activeBand_ = 0;
    PickerMode pickerMode_ = PickerMode::None;
    CspPlus::NativeThemeColors theme_{};
    LANGID lang_ = 0x0409;
    UINT dpi_ = 96;
    OklabNativeUi::HueSatDialogLayout layout_{};
    bool fixedCanvas_ = false;
    bool hasWorkAreaOverride_ = false;
    RECT workAreaOverride_{};
    SIZE maxTrackFloor_{0, 0};
    int scrollX_ = 0;
    int maxScrollX_ = 0;
    int scrollY_ = 0;
    int maxScrollY_ = 0;
    bool accepted_ = false;
    bool syncing_ = false;
    bool samplingPending_ = false;
    int samplePolls_ = 0;

    HWND hwnd_ = nullptr;
    HBRUSH bgBrush_ = nullptr;
    HBRUSH editBrush_ = nullptr;
    HFONT font_ = nullptr;
    HFONT smallFont_ = nullptr;

    std::array<HWND, kBandCount> btnBands_{};
    std::array<OwnerButtonState, kBandCount> btnBandStates_{};
    std::array<HWND, 3> lblSliders_{};
    std::array<HWND, 3> hwndSliders_{};
    std::array<DarkSliderData, 3> sliderData_{};
    std::array<HWND, 3> editSliders_{};
    std::array<HWND, 3> btnPickers_{};
    std::array<OwnerButtonState, 3> btnPickerStates_{};
    HWND chkColorize_ = nullptr;
    DarkCheckboxContext* chkColorizeCtx_ = nullptr;
    HWND lblStatus_ = nullptr;
    HueRangeHost rangeHost_{};
    HWND hwndRange_ = nullptr;
    HWND lblRangeHelp_ = nullptr;
    HWND chkPreview_ = nullptr;
    DarkCheckboxContext* chkPreviewCtx_ = nullptr;
    HWND btnReset_ = nullptr;
    OwnerButtonState btnResetState_{};
    HWND btnCancel_ = nullptr;
    OwnerButtonState btnCancelState_{};
    HWND btnApply_ = nullptr;
    OwnerButtonState btnApplyState_{};
};

class OklabHueSaturationLayer final : public AdjustmentLayer
{
public:
    OklabHueSaturationLayer()
        : AdjustmentLayer(CustomAdjustmentLayer::CspPlusStart + 2, "cspplus.create.oklabhuesaturation", L"STRID_OKHUESAT_NEW") {}

    const wchar_t* Title(LANGID lang) const override
    {
        if (IsChineseLang(lang)) return L"Lab色相/饱和度/明度调整图层";
        if (IsJapaneseLang(lang)) return L"OKLab 色相・彩度・明度補正レイヤー";
        return L"OKLab Hue / Saturation / Lightness Correction Layer";
    }

    const wchar_t* DefaultLayerName(LANGID lang) const override
    {
        if (IsChineseLang(lang)) return L"Lab色相/饱和度";
        if (IsJapaneseLang(lang)) return L"OKLab 色相・彩度";
        return L"OKLab Hue/Saturation";
    }

    Parameters DefaultParameters() const override { return Serialize(HueSatState{}); }
    Parameters NormalizeParameters(const Parameters& parameters) const override { return Serialize(Deserialize(parameters)); }
    size_t ParameterWordLimit() const override { return kWordCount + 11; }

    std::unique_ptr<const RowRenderer> PrepareRender(const Parameters& parameters, const RowRenderer*) const override
    {
        return std::make_unique<HueSatRenderer>(Deserialize(parameters));
    }

    bool SupportsParallelPreview() const override { return true; }
    bool WantsCanvasSample() const override { return true; }

    bool Edit(HWND owner, Parameters& parameters, const Preview& preview, bool allowCanvasNavigation) const override
    {
        NativeHueSatDialog dialog(Deserialize(parameters), preview);
        if (!dialog.RunModal(owner, allowCanvasNavigation))
            return false;
        parameters = Serialize(dialog.Result());
        return true;
    }
};
} // namespace HueSat

const Curves::OklabCurvesLayer gOklabCurvesLayer;
const HueSat::OklabHueSaturationLayer gOklabHueSatLayer;
std::atomic<bool> gStringsRegistered{false};
std::atomic<bool> gRegistered{false};
} // namespace

void RegisterLocalizedStrings()
{
    if (gStringsRegistered.exchange(true, std::memory_order_acq_rel))
        return;

    using CspPlus::LocalizedStringEntry;
    static constexpr LANGID kDefault = 0u;
    static constexpr LANGID kZhCn = 0x0804u;
    static constexpr LANGID kZhTw = 0x0404u;
    static constexpr LANGID kJaJp = 0x0411u;
    static constexpr LANGID kEnUs = 0x0409u;

    static constexpr LocalizedStringEntry kEntries[] = {
        // Common buttons & preview
        {L"STRING_OK", kDefault, L"OK"},
        {L"STRING_OK", kEnUs,    L"OK"},
        {L"STRING_OK", kZhCn,    L"确定"},
        {L"STRING_OK", kZhTw,    L"確定"},
        {L"STRING_OK", kJaJp,    L"OK"},

        {L"STRING_CANCEL", kDefault, L"Cancel"},
        {L"STRING_CANCEL", kEnUs,    L"Cancel"},
        {L"STRING_CANCEL", kZhCn,    L"取消"},
        {L"STRING_CANCEL", kZhTw,    L"取消"},
        {L"STRING_CANCEL", kJaJp,    L"キャンセル"},

        {L"STRID_CUSTOMADJUSTMENT_PREVIEW", kDefault, L"Preview"},
        {L"STRID_CUSTOMADJUSTMENT_PREVIEW", kEnUs,    L"Preview"},
        {L"STRID_CUSTOMADJUSTMENT_PREVIEW", kZhCn,    L"预览"},
        {L"STRID_CUSTOMADJUSTMENT_PREVIEW", kZhTw,    L"預覽"},
        {L"STRID_CUSTOMADJUSTMENT_PREVIEW", kJaJp,    L"プレビュー"},

        // OKLab Curves
        {L"STRID_OKCURVES_NEW",     kDefault, L"OKLab / OKLCH Curves Correction Layer"},
        {L"STRID_OKCURVES_NEW",     kEnUs,    L"OKLab / OKLCH Curves Correction Layer"},
        {L"STRID_OKCURVES_NEW",     kZhCn,    L"Lab曲线调整图层"},
        {L"STRID_OKCURVES_NEW",     kZhTw,    L"Lab曲線調整圖層"},
        {L"STRID_OKCURVES_NEW",     kJaJp,    L"OKLab / OKLCH トーンカーブ補正レイヤー"},

        {L"STRID_OKCURVES_TITLE",   kDefault, L"OKLab / OKLCH Curves"},
        {L"STRID_OKCURVES_TITLE",   kEnUs,    L"OKLab / OKLCH Curves"},
        {L"STRID_OKCURVES_TITLE",   kZhCn,    L"Lab曲线"},
        {L"STRID_OKCURVES_TITLE",   kZhTw,    L"Lab曲線"},
        {L"STRID_OKCURVES_TITLE",   kJaJp,    L"OKLab / OKLCH トーンカーブ"},

        {L"STRID_OKCURVES_CHANNEL", kDefault, L"Channel"},
        {L"STRID_OKCURVES_CHANNEL", kEnUs,    L"Channel"},
        {L"STRID_OKCURVES_CHANNEL", kZhCn,    L"通道"},
        {L"STRID_OKCURVES_CHANNEL", kZhTw,    L"色版"},
        {L"STRID_OKCURVES_CHANNEL", kJaJp,    L"チャンネル"},

        {L"STRID_OKCURVES_L",       kDefault, L"L Lightness"},
        {L"STRID_OKCURVES_L",       kEnUs,    L"L Lightness"},
        {L"STRID_OKCURVES_L",       kZhCn,    L"L 明度"},
        {L"STRID_OKCURVES_L",       kZhTw,    L"L 明度"},
        {L"STRID_OKCURVES_L",       kJaJp,    L"L 明度"},

        {L"STRID_OKCURVES_C",       kDefault, L"C Chroma"},
        {L"STRID_OKCURVES_C",       kEnUs,    L"C Chroma"},
        {L"STRID_OKCURVES_C",       kZhCn,    L"C 彩度"},
        {L"STRID_OKCURVES_C",       kZhTw,    L"C 彩度"},
        {L"STRID_OKCURVES_C",       kJaJp,    L"C 彩度"},

        {L"STRID_OKCURVES_A",       kDefault, L"a Green-Red"},
        {L"STRID_OKCURVES_A",       kEnUs,    L"a Green-Red"},
        {L"STRID_OKCURVES_A",       kZhCn,    L"a 绿—红"},
        {L"STRID_OKCURVES_A",       kZhTw,    L"a 綠—紅"},
        {L"STRID_OKCURVES_A",       kJaJp,    L"a 緑–赤"},

        {L"STRID_OKCURVES_B",       kDefault, L"b Blue-Yellow"},
        {L"STRID_OKCURVES_B",       kEnUs,    L"b Blue-Yellow"},
        {L"STRID_OKCURVES_B",       kZhCn,    L"b 蓝—黄"},
        {L"STRID_OKCURVES_B",       kZhTw,    L"b 藍—黃"},
        {L"STRID_OKCURVES_B",       kJaJp,    L"b 青–黄"},

        {L"STRID_OKCURVES_INPUT",   kDefault, L"Input"},
        {L"STRID_OKCURVES_INPUT",   kEnUs,    L"Input"},
        {L"STRID_OKCURVES_INPUT",   kZhCn,    L"输入"},
        {L"STRID_OKCURVES_INPUT",   kZhTw,    L"輸入"},
        {L"STRID_OKCURVES_INPUT",   kJaJp,    L"入力"},

        {L"STRID_OKCURVES_OUTPUT",  kDefault, L"Output"},
        {L"STRID_OKCURVES_OUTPUT",  kEnUs,    L"Output"},
        {L"STRID_OKCURVES_OUTPUT",  kZhCn,    L"输出"},
        {L"STRID_OKCURVES_OUTPUT",  kZhTw,    L"輸出"},
        {L"STRID_OKCURVES_OUTPUT",  kJaJp,    L"出力"},

        {L"STRID_OKCURVES_REMOVE",  kDefault, L"Remove Point"},
        {L"STRID_OKCURVES_REMOVE",  kEnUs,    L"Remove Point"},
        {L"STRID_OKCURVES_REMOVE",  kZhCn,    L"删除点"},
        {L"STRID_OKCURVES_REMOVE",  kZhTw,    L"刪除點"},
        {L"STRID_OKCURVES_REMOVE",  kJaJp,    L"点を削除"},

        {L"STRID_OKCURVES_RESET",   kDefault, L"Reset Channel"},
        {L"STRID_OKCURVES_RESET",   kEnUs,    L"Reset Channel"},
        {L"STRID_OKCURVES_RESET",   kZhCn,    L"重置通道"},
        {L"STRID_OKCURVES_RESET",   kZhTw,    L"重置色版"},
        {L"STRID_OKCURVES_RESET",   kJaJp,    L"リセット"},

        // OKLab Hue / Saturation / Lightness
        {L"STRID_OKHUESAT_NEW",              kDefault, L"OKLab Hue / Saturation / Lightness Correction Layer"},
        {L"STRID_OKHUESAT_NEW",              kEnUs,    L"OKLab Hue / Saturation / Lightness Correction Layer"},
        {L"STRID_OKHUESAT_NEW",              kZhCn,    L"Lab色相/饱和度/明度调整图层"},
        {L"STRID_OKHUESAT_NEW",              kZhTw,    L"Lab色相/飽和度/明度調整圖層"},
        {L"STRID_OKHUESAT_NEW",              kJaJp,    L"OKLab 色相・彩度・明度補正レイヤー"},

        {L"STRID_OKHUESAT_TITLE",            kDefault, L"OKLab Hue / Saturation / Lightness"},
        {L"STRID_OKHUESAT_TITLE",            kEnUs,    L"OKLab Hue / Saturation / Lightness"},
        {L"STRID_OKHUESAT_TITLE",            kZhCn,    L"Lab色相/饱和度/明度"},
        {L"STRID_OKHUESAT_TITLE",            kZhTw,    L"Lab色相/飽和度/明度"},
        {L"STRID_OKHUESAT_TITLE",            kJaJp,    L"OKLab 色相・彩度・明度"},

        {L"STRID_OKHUESAT_ALL",              kDefault, L"Master"},
        {L"STRID_OKHUESAT_ALL",              kEnUs,    L"Master"},
        {L"STRID_OKHUESAT_ALL",              kZhCn,    L"全部"},
        {L"STRID_OKHUESAT_ALL",              kZhTw,    L"全部"},
        {L"STRID_OKHUESAT_ALL",              kJaJp,    L"全体"},

        {L"STRID_OKHUESAT_REDS",             kDefault, L"Reds"},
        {L"STRID_OKHUESAT_REDS",             kEnUs,    L"Reds"},
        {L"STRID_OKHUESAT_REDS",             kZhCn,    L"红色"},
        {L"STRID_OKHUESAT_REDS",             kZhTw,    L"紅色"},
        {L"STRID_OKHUESAT_REDS",             kJaJp,    L"レッド"},

        {L"STRID_OKHUESAT_YELLOWS",          kDefault, L"Yellows"},
        {L"STRID_OKHUESAT_YELLOWS",          kEnUs,    L"Yellows"},
        {L"STRID_OKHUESAT_YELLOWS",          kZhCn,    L"黄色"},
        {L"STRID_OKHUESAT_YELLOWS",          kZhTw,    L"黃色"},
        {L"STRID_OKHUESAT_YELLOWS",          kJaJp,    L"イエロー"},

        {L"STRID_OKHUESAT_GREENS",           kDefault, L"Greens"},
        {L"STRID_OKHUESAT_GREENS",           kEnUs,    L"Greens"},
        {L"STRID_OKHUESAT_GREENS",           kZhCn,    L"绿色"},
        {L"STRID_OKHUESAT_GREENS",           kZhTw,    L"綠色"},
        {L"STRID_OKHUESAT_GREENS",           kJaJp,    L"グリーン"},

        {L"STRID_OKHUESAT_CYANS",            kDefault, L"Cyans"},
        {L"STRID_OKHUESAT_CYANS",            kEnUs,    L"Cyans"},
        {L"STRID_OKHUESAT_CYANS",            kZhCn,    L"青色"},
        {L"STRID_OKHUESAT_CYANS",            kZhTw,    L"青色"},
        {L"STRID_OKHUESAT_CYANS",            kJaJp,    L"シアン"},

        {L"STRID_OKHUESAT_BLUES",            kDefault, L"Blues"},
        {L"STRID_OKHUESAT_BLUES",            kEnUs,    L"Blues"},
        {L"STRID_OKHUESAT_BLUES",            kZhCn,    L"蓝色"},
        {L"STRID_OKHUESAT_BLUES",            kZhTw,    L"藍色"},
        {L"STRID_OKHUESAT_BLUES",            kJaJp,    L"ブルー"},

        {L"STRID_OKHUESAT_MAGENTAS",         kDefault, L"Magentas"},
        {L"STRID_OKHUESAT_MAGENTAS",         kEnUs,    L"Magentas"},
        {L"STRID_OKHUESAT_MAGENTAS",         kZhCn,    L"洋红"},
        {L"STRID_OKHUESAT_MAGENTAS",         kZhTw,    L"洋紅"},
        {L"STRID_OKHUESAT_MAGENTAS",         kJaJp,    L"マゼンタ"},

        {L"STRID_OKHUESAT_HUE",              kDefault, L"Hue"},
        {L"STRID_OKHUESAT_HUE",              kEnUs,    L"Hue"},
        {L"STRID_OKHUESAT_HUE",              kZhCn,    L"色相"},
        {L"STRID_OKHUESAT_HUE",              kZhTw,    L"色相"},
        {L"STRID_OKHUESAT_HUE",              kJaJp,    L"色相"},

        {L"STRID_OKHUESAT_SATURATION",       kDefault, L"Saturation"},
        {L"STRID_OKHUESAT_SATURATION",       kEnUs,    L"Saturation"},
        {L"STRID_OKHUESAT_SATURATION",       kZhCn,    L"饱和度"},
        {L"STRID_OKHUESAT_SATURATION",       kZhTw,    L"飽和度"},
        {L"STRID_OKHUESAT_SATURATION",       kJaJp,    L"彩度"},

        {L"STRID_OKHUESAT_LIGHTNESS",        kDefault, L"Lightness"},
        {L"STRID_OKHUESAT_LIGHTNESS",        kEnUs,    L"Lightness"},
        {L"STRID_OKHUESAT_LIGHTNESS",        kZhCn,    L"明度"},
        {L"STRID_OKHUESAT_LIGHTNESS",        kZhTw,    L"明度"},
        {L"STRID_OKHUESAT_LIGHTNESS",        kJaJp,    L"明度"},

        {L"STRID_OKHUESAT_PICK_HINT",        kDefault, L"Click a color on the canvas."},
        {L"STRID_OKHUESAT_PICK_HINT",        kEnUs,    L"Click a color on the canvas."},
        {L"STRID_OKHUESAT_PICK_HINT",        kZhCn,    L"在画布上点击要调整的颜色。"},
        {L"STRID_OKHUESAT_PICK_HINT",        kZhTw,    L"在畫布上點擊要調整的顏色。"},
        {L"STRID_OKHUESAT_PICK_HINT",        kJaJp,    L"キャンバス上の調整したい色をクリックしてください。"},

        {L"STRID_OKHUESAT_PICK_FAILED",      kDefault, L"Could not sample here. Try a colored pixel inside the canvas."},
        {L"STRID_OKHUESAT_PICK_FAILED",      kEnUs,    L"Could not sample here. Try a colored pixel inside the canvas."},
        {L"STRID_OKHUESAT_PICK_FAILED",      kZhCn,    L"此处无法取色，请点击画布内的彩色像素。"},
        {L"STRID_OKHUESAT_PICK_FAILED",      kZhTw,    L"此處無法取色，請點擊畫布內的彩色像素。"},
        {L"STRID_OKHUESAT_PICK_FAILED",      kJaJp,    L"取得できませんでした。キャンバス内の色を選択してください。"},

        {L"STRID_OKHUESAT_PICK_UNAVAILABLE", kDefault, L"Canvas sampling is unavailable in this host."},
        {L"STRID_OKHUESAT_PICK_UNAVAILABLE", kEnUs,    L"Canvas sampling is unavailable in this host."},
        {L"STRID_OKHUESAT_PICK_UNAVAILABLE", kZhCn,    L"当前宿主不支持画布取色。"},
        {L"STRID_OKHUESAT_PICK_UNAVAILABLE", kZhTw,    L"目前宿主不支援畫布取色。"},
        {L"STRID_OKHUESAT_PICK_UNAVAILABLE", kJaJp,    L"この環境ではキャンバスから色を取得できません。"},

        {L"STRID_OKHUESAT_NEUTRAL",          kDefault, L"This pixel has no hue. Pick a colored pixel."},
        {L"STRID_OKHUESAT_NEUTRAL",          kEnUs,    L"This pixel has no hue. Pick a colored pixel."},
        {L"STRID_OKHUESAT_NEUTRAL",          kZhCn,    L"该像素没有色相，请选择彩色像素。"},
        {L"STRID_OKHUESAT_NEUTRAL",          kZhTw,    L"該像素沒有色相，請選擇彩色像素。"},
        {L"STRID_OKHUESAT_NEUTRAL",          kJaJp,    L"色相のあるピクセルを選択してください。"},

        {L"STRID_OKHUESAT_RANGE_HELP",       kDefault, L"Inner handles set full strength. Outer handles set falloff."},
        {L"STRID_OKHUESAT_RANGE_HELP",       kEnUs,    L"Inner handles set full strength. Outer handles set falloff."},
        {L"STRID_OKHUESAT_RANGE_HELP",       kZhCn,    L"内侧手柄设置全量调整区，外侧手柄设置渐变区。"},
        {L"STRID_OKHUESAT_RANGE_HELP",       kZhTw,    L"內側控制點設定全量調整區，外側控制點設定漸變區。"},
        {L"STRID_OKHUESAT_RANGE_HELP",       kJaJp,    L"内側で適用範囲、外側でぼかし範囲を設定します。"},

        {L"STRID_OKHUESAT_RESET",            kDefault, L"Reset Range"},
        {L"STRID_OKHUESAT_RESET",            kEnUs,    L"Reset Range"},
        {L"STRID_OKHUESAT_RESET",            kZhCn,    L"重置范围"},
        {L"STRID_OKHUESAT_RESET",            kZhTw,    L"重置範圍"},
        {L"STRID_OKHUESAT_RESET",            kJaJp,    L"範囲をリセット"},

        {L"STRID_OKHUESAT_COLORIZE",         kDefault, L"Colorize"},
        {L"STRID_OKHUESAT_COLORIZE",         kEnUs,    L"Colorize"},
        {L"STRID_OKHUESAT_COLORIZE",         kZhCn,    L"着色"},
        {L"STRID_OKHUESAT_COLORIZE",         kZhTw,    L"著色"},
        {L"STRID_OKHUESAT_COLORIZE",         kJaJp,    L"色彩の統一"},
    };
    CspPlus::CspPlusStrings::RegisterBatch(kEntries, std::size(kEntries));
}

void RegisterAll()
{
    RegisterLocalizedStrings();
    if (gRegistered.exchange(true, std::memory_order_acq_rel))
        return;
    // Keep OKLab adjustment layers hidden from native creation menus while keeping
    // layer factory & thumbnail-edit hooks active for existing .clip documents.
    CustomAdjustmentLayer::Register(gOklabCurvesLayer, false);
    CustomAdjustmentLayer::Register(gOklabHueSatLayer, false);
}
} // namespace OklabAdjustments

namespace OklabNativeUi
{
namespace
{
bool CaptureClientWindowToBitmap(HWND hwnd, CapturedBitmap& outBitmap)
{
    if (!hwnd || !::IsWindow(hwnd))
        return false;
    RECT rc{};
    if (!::GetClientRect(hwnd, &rc))
        return false;
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0)
        return false;

    HDC screenDc = ::GetDC(nullptr);
    OffscreenDib dib;
    const bool ok = dib.Create(screenDc, w, h);
    ::ReleaseDC(nullptr, screenDc);
    if (!ok)
        return false;

    // Paint parent client background directly at (0,0) without non-client caption offset
    ::SendMessageW(hwnd, WM_ERASEBKGND, reinterpret_cast<WPARAM>(dib.dc), 0);

    // Paint every visible child control at its exact client-relative coordinates
    for (HWND child = ::GetWindow(hwnd, GW_CHILD); child; child = ::GetWindow(child, GW_HWNDNEXT))
    {
        if ((::GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE) == 0)
            continue;
        RECT childRc{};
        ::GetWindowRect(child, &childRc);
        POINT pt{childRc.left, childRc.top};
        ::ScreenToClient(hwnd, &pt);
        const int cw = childRc.right - childRc.left;
        const int ch = childRc.bottom - childRc.top;
        if (cw <= 0 || ch <= 0)
            continue;

        const int saved = ::SaveDC(dib.dc);
        ::SetViewportOrgEx(dib.dc, pt.x, pt.y, nullptr);
        ::IntersectClipRect(dib.dc, 0, 0, cw, ch);

        wchar_t cls[64]{};
        ::GetClassNameW(child, cls, static_cast<int>(std::size(cls)));
        const LONG_PTR style = ::GetWindowLongPtrW(child, GWL_STYLE);
        if (_wcsicmp(cls, L"BUTTON") == 0 && (style & BS_TYPEMASK) == BS_OWNERDRAW)
        {
            DRAWITEMSTRUCT dis{};
            dis.CtlType = ODT_BUTTON;
            dis.CtlID = static_cast<UINT>(::GetDlgCtrlID(child));
            dis.itemAction = ODA_DRAWENTIRE;
            dis.itemState = ::IsWindowEnabled(child) ? 0u : ODS_DISABLED;
            dis.hwndItem = child;
            dis.hDC = dib.dc;
            dis.rcItem = {0, 0, cw, ch};
            ::SendMessageW(hwnd, WM_DRAWITEM, static_cast<WPARAM>(dis.CtlID), reinterpret_cast<LPARAM>(&dis));
        }
        else if (_wcsicmp(cls, L"EDIT") == 0)
        {
            const auto theme = CspPlus::CspPlusHost::GetNativeThemeColors();
            HBRUSH bgBr = ::CreateSolidBrush(theme.controlBg);
            HPEN brdPen = ::CreatePen(PS_SOLID, 1, theme.border);
            HGDIOBJ oldBr = ::SelectObject(dib.dc, bgBr);
            HGDIOBJ oldPen = ::SelectObject(dib.dc, brdPen);
            ::Rectangle(dib.dc, 0, 0, cw, ch);
            ::SelectObject(dib.dc, oldBr);
            ::SelectObject(dib.dc, oldPen);
            ::DeleteObject(bgBr);
            ::DeleteObject(brdPen);

            HFONT f = reinterpret_cast<HFONT>(::SendMessageW(child, WM_GETFONT, 0, 0));
            HGDIOBJ oldFont = f ? ::SelectObject(dib.dc, f) : nullptr;
            ::SetBkMode(dib.dc, TRANSPARENT);
            ::SetTextColor(dib.dc, theme.textPrimary);
            wchar_t txt[64]{};
            ::GetWindowTextW(child, txt, static_cast<int>(std::size(txt)));
            RECT tr{2, 0, cw - 2, ch};
            ::DrawTextW(dib.dc, txt, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            if (oldFont) ::SelectObject(dib.dc, oldFont);
        }
        else if (_wcsicmp(cls, L"STATIC") == 0)
        {
            ::SendMessageW(child, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dib.dc), PRF_CLIENT | PRF_ERASEBKGND);
            // Also ensure static text draws with parent's WM_CTLCOLORSTATIC colors
            HBRUSH br = reinterpret_cast<HBRUSH>(::SendMessageW(
                hwnd, WM_CTLCOLORSTATIC, reinterpret_cast<WPARAM>(dib.dc), reinterpret_cast<LPARAM>(child)));
            RECT tr{0, 0, cw, ch};
            if (br) ::FillRect(dib.dc, &tr, br);
            HFONT f = reinterpret_cast<HFONT>(::SendMessageW(child, WM_GETFONT, 0, 0));
            HGDIOBJ oldFont = f ? ::SelectObject(dib.dc, f) : nullptr;
            wchar_t txt[256]{};
            ::GetWindowTextW(child, txt, static_cast<int>(std::size(txt)));
            UINT dtFlags = DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX;
            if ((style & SS_TYPEMASK) == SS_RIGHT) dtFlags |= DT_RIGHT;
            else if ((style & SS_TYPEMASK) == SS_CENTER) dtFlags |= DT_CENTER;
            else dtFlags |= DT_LEFT;
            ::DrawTextW(dib.dc, txt, -1, &tr, dtFlags);
            if (oldFont) ::SelectObject(dib.dc, oldFont);
        }
        else
        {
            ::SendMessageW(child, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dib.dc), PRF_CLIENT | PRF_ERASEBKGND);
        }
        ::RestoreDC(dib.dc, saved);
    }

    outBitmap.width = w;
    outBitmap.height = h;
    outBitmap.bgra.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
    std::memcpy(outBitmap.bgra.data(), dib.bits, outBitmap.bgra.size());
    // Set opaque alpha for clean PNG export
    for (size_t i = 3; i < outBitmap.bgra.size(); i += 4)
        outBitmap.bgra[i] = 255u;
    return true;
}

bool GetChildClientRect(HWND parent, HWND child, RECT& outRc) noexcept
{
    if (!parent || !child || !::IsWindow(child))
        return false;
    RECT wr{};
    if (!::GetWindowRect(child, &wr))
        return false;
    POINT tl{wr.left, wr.top};
    POINT br{wr.right, wr.bottom};
    if (!::ScreenToClient(parent, &tl) || !::ScreenToClient(parent, &br))
        return false;
    outRc = {tl.x, tl.y, br.x, br.y};
    return true;
}

bool VerifyAllLiveChildrenNonOverlappingAndInside(HWND hwnd, int clientW, int clientH, bool requireInside)
{
    std::vector<RECT> rects;
    for (HWND child = ::GetWindow(hwnd, GW_CHILD); child; child = ::GetWindow(child, GW_HWNDNEXT))
    {
        if ((::GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE) == 0)
            continue;
        RECT r{};
        if (!GetChildClientRect(hwnd, child, r))
            return false;
        if (r.right <= r.left || r.bottom <= r.top)
            return false;
        if (requireInside && !RectInsideClient(r, clientW, clientH))
            return false;
        rects.push_back(r);
    }
    if (rects.empty())
        return false;
    for (size_t i = 0; i < rects.size(); ++i)
    {
        for (size_t j = i + 1; j < rects.size(); ++j)
        {
            if (RectsOverlap(rects[i], rects[j]))
                return false;
        }
    }
    return true;
}

bool VerifyBottomButtonsInsideClient(HWND hwnd, HWND btnReset, HWND btnCancel, HWND btnApply,
    int clientW, int clientH) noexcept
{
    const HWND buttons[3]{btnReset, btnCancel, btnApply};
    RECT rs[3]{};
    for (int i = 0; i < 3; ++i)
    {
        if (!GetChildClientRect(hwnd, buttons[i], rs[i]))
            return false;
        if (!RectInsideClient(rs[i], clientW, clientH))
            return false;
    }
    return !RectsOverlap(rs[0], rs[1]) && !RectsOverlap(rs[0], rs[2]) && !RectsOverlap(rs[1], rs[2]);
}

bool VerifyKeyboardTabStops(HWND dlg, HWND btnReset, HWND btnCancel, HWND btnApply) noexcept
{
    if (!dlg || !::IsWindow(dlg))
        return false;
    const HWND buttons[3]{btnReset, btnCancel, btnApply};
    for (HWND b : buttons)
    {
        if (!b || !::IsWindow(b) || !::IsWindowEnabled(b))
            return false;
        const LONG_PTR st = ::GetWindowLongPtrW(b, GWL_STYLE);
        if ((st & (WS_VISIBLE | WS_TABSTOP)) != (WS_VISIBLE | WS_TABSTOP))
            return false;
    }
    bool seen[3]{false, false, false};
    HWND cur = ::GetNextDlgTabItem(dlg, nullptr, FALSE);
    for (int step = 0; step < 64 && cur; ++step)
    {
        for (int i = 0; i < 3; ++i)
            if (cur == buttons[i]) seen[i] = true;
        HWND next = ::GetNextDlgTabItem(dlg, cur, FALSE);
        if (!next || next == cur)
            break;
        cur = next;
    }
    return seen[0] && seen[1] && seen[2];
}

bool VerifyBottomButtonsReachableWithScroll(HWND hwnd, HWND btnReset, HWND btnCancel, HWND btnApply,
    int clientW, int clientH, bool vScroll, bool hScroll) noexcept
{
    if (!vScroll && !hScroll)
        return VerifyBottomButtonsInsideClient(hwnd, btnReset, btnCancel, btnApply, clientW, clientH);

    if (vScroll)
        ::SendMessageW(hwnd, WM_VSCROLL, SB_BOTTOM, 0);

    bool ok = false;
    if (!hScroll)
    {
        ok = VerifyBottomButtonsInsideClient(hwnd, btnReset, btnCancel, btnApply, clientW, clientH);
    }
    else
    {
        const HWND buttons[3]{btnReset, btnCancel, btnApply};
        bool reached[3]{false, false, false};
        auto checkCurrent = [&]() {
            RECT rs[3]{};
            for (int i = 0; i < 3; ++i)
            {
                if (GetChildClientRect(hwnd, buttons[i], rs[i]) && RectInsideClient(rs[i], clientW, clientH))
                    reached[i] = true;
            }
        };
        ::SendMessageW(hwnd, WM_HSCROLL, SB_LEFT, 0);
        checkCurrent();
        for (int step = 0; step < 16; ++step)
        {
            ::SendMessageW(hwnd, WM_HSCROLL, SB_LINERIGHT, 0);
            checkCurrent();
        }
        ::SendMessageW(hwnd, WM_HSCROLL, SB_RIGHT, 0);
        checkCurrent();
        ::SendMessageW(hwnd, WM_HSCROLL, SB_LEFT, 0);

        RECT rs[3]{};
        const bool nonOverlap = GetChildClientRect(hwnd, buttons[0], rs[0]) &&
            GetChildClientRect(hwnd, buttons[1], rs[1]) &&
            GetChildClientRect(hwnd, buttons[2], rs[2]) &&
            !RectsOverlap(rs[0], rs[1]) && !RectsOverlap(rs[0], rs[2]) && !RectsOverlap(rs[1], rs[2]);
        ok = nonOverlap && reached[0] && reached[1] && reached[2];
    }

    if (vScroll)
        ::SendMessageW(hwnd, WM_VSCROLL, SB_TOP, 0);
    return ok;
}

void FillBaseMetrics(DialogMetricsReport& rep, const RECT* simulatedWorkArea) noexcept
{
    rep = {};
    rep.screenWidth = ::GetSystemMetrics(SM_CXSCREEN);
    rep.screenHeight = ::GetSystemMetrics(SM_CYSCREEN);
    rep.maxTrackWidth = ::GetSystemMetrics(SM_CXMAXTRACK);
    rep.maxTrackHeight = ::GetSystemMetrics(SM_CYMAXTRACK);
    rep.workArea = simulatedWorkArea ? *simulatedWorkArea : OklabAdjustments::QueryWorkAreaForWindow(nullptr);
    OklabAdjustments::QueryThreadDpiAwarenessName(rep.threadDpiAwareness, sizeof(rep.threadDpiAwareness));
}
} // namespace

DialogMetricsReport QueryHostDisplayMetrics(const RECT* simulatedWorkArea) noexcept
{
    DialogMetricsReport rep{};
    FillBaseMetrics(rep, simulatedWorkArea);
    return rep;
}

bool RenderCurvesDialogSelfTestBitmap(UINT dpi, const OklabCurvesMath::CurveState& state,
    size_t activeChannel, size_t selectedIndex, const std::array<float, kHistBins>& hist,
    CapturedBitmap& outBitmap)
{
    OklabAdjustments::RegisterLocalizedStrings();
    CustomAdjustmentLayer::Preview dummyPreview{};
    OklabAdjustments::Curves::NativeCurvesDialog dlg(state, dummyPreview, hist);
    dlg.SetInitialChannelAndSelection(activeChannel, selectedIndex);
    if (!dlg.Create(nullptr, dpi, true, /*fixedCanvas=*/true, nullptr))
        return false;
    const bool ok = CaptureClientWindowToBitmap(dlg.GetHwnd(), outBitmap);
    dlg.CloseDialog();
    return ok;
}

bool RenderHueSatDialogSelfTestBitmap(UINT dpi, const OklabHueSatMath::HueSatState& state,
    size_t activeBand, CapturedBitmap& outBitmap)
{
    OklabAdjustments::RegisterLocalizedStrings();
    CustomAdjustmentLayer::Preview dummyPreview{};
    OklabAdjustments::HueSat::NativeHueSatDialog dlg(state, dummyPreview);
    dlg.SetInitialBand(activeBand);
    if (!dlg.Create(nullptr, dpi, true, /*fixedCanvas=*/true, nullptr))
        return false;
    const bool ok = CaptureClientWindowToBitmap(dlg.GetHwnd(), outBitmap);
    dlg.CloseDialog();
    return ok;
}

bool RenderCurvesDialogConstrainedSelfTest(UINT dpi, const RECT* simulatedWorkArea,
    const OklabCurvesMath::CurveState& state, size_t activeChannel, size_t selectedIndex,
    const std::array<float, kHistBins>& hist, CapturedBitmap& outBitmap,
    DialogMetricsReport& outReport)
{
    OklabAdjustments::RegisterLocalizedStrings();
    FillBaseMetrics(outReport, simulatedWorkArea);

    CustomAdjustmentLayer::Preview dummyPreview{};
    OklabAdjustments::Curves::NativeCurvesDialog dlg(state, dummyPreview, hist);
    dlg.SetInitialChannelAndSelection(activeChannel, selectedIndex);
    if (!dlg.Create(nullptr, dpi, true, /*fixedCanvas=*/false, simulatedWorkArea))
        return false;

    HWND hwnd = dlg.GetHwnd();
    RECT wr{}, cr{};
    ::GetWindowRect(hwnd, &wr);
    ::GetClientRect(hwnd, &cr);
    const auto& l = dlg.Layout();
    outReport.requestedDpi = dpi;
    outReport.effectiveDpi = l.effectiveDpi;
    outReport.layoutClientWidth = l.clientWidth;
    outReport.layoutClientHeight = l.clientHeight;
    outReport.actualWindowWidth = static_cast<int>(wr.right - wr.left);
    outReport.actualWindowHeight = static_cast<int>(wr.bottom - wr.top);
    outReport.actualClientWidth = static_cast<int>(cr.right - cr.left);
    outReport.actualClientHeight = static_cast<int>(cr.bottom - cr.top);
    outReport.compactApplied = l.compactApplied;
    outReport.narrowReflowApplied = l.narrowReflowApplied;
    outReport.scrollEnabled = dlg.ScrollEnabled();
    outReport.hScrollEnabled = dlg.HScrollEnabled();
    outReport.maxScrollX = dlg.MaxScrollX();
    outReport.maxScrollY = dlg.MaxScrollY();
    outReport.allControlsInsideAndNonOverlapping = VerifyAllLiveChildrenNonOverlappingAndInside(
        hwnd, outReport.actualClientWidth, outReport.actualClientHeight,
        !outReport.scrollEnabled && !outReport.hScrollEnabled);
    outReport.bottomButtonsInsideClient = VerifyBottomButtonsInsideClient(
        hwnd, dlg.ResetHwnd(), dlg.CancelHwnd(), dlg.ApplyHwnd(),
        outReport.actualClientWidth, outReport.actualClientHeight);
    outReport.bottomButtonsReachableAfterScroll = VerifyBottomButtonsReachableWithScroll(
        hwnd, dlg.ResetHwnd(), dlg.CancelHwnd(), dlg.ApplyHwnd(),
        outReport.actualClientWidth, outReport.actualClientHeight,
        outReport.scrollEnabled, outReport.hScrollEnabled);
    outReport.keyboardFocusTabStopsValid = VerifyKeyboardTabStops(
        hwnd, dlg.ResetHwnd(), dlg.CancelHwnd(), dlg.ApplyHwnd());

    const bool ok = CaptureClientWindowToBitmap(hwnd, outBitmap);
    dlg.CloseDialog();
    return ok;
}

bool RenderHueSatDialogConstrainedSelfTest(UINT dpi, const RECT* simulatedWorkArea,
    const OklabHueSatMath::HueSatState& state, size_t activeBand,
    CapturedBitmap& outBitmap, DialogMetricsReport& outReport)
{
    OklabAdjustments::RegisterLocalizedStrings();
    FillBaseMetrics(outReport, simulatedWorkArea);

    CustomAdjustmentLayer::Preview dummyPreview{};
    OklabAdjustments::HueSat::NativeHueSatDialog dlg(state, dummyPreview);
    dlg.SetInitialBand(activeBand);
    if (!dlg.Create(nullptr, dpi, true, /*fixedCanvas=*/false, simulatedWorkArea))
        return false;

    HWND hwnd = dlg.GetHwnd();
    RECT wr{}, cr{};
    ::GetWindowRect(hwnd, &wr);
    ::GetClientRect(hwnd, &cr);
    const auto& l = dlg.Layout();
    outReport.requestedDpi = dpi;
    outReport.effectiveDpi = l.effectiveDpi;
    outReport.layoutClientWidth = l.clientWidth;
    outReport.layoutClientHeight = l.clientHeight;
    outReport.actualWindowWidth = static_cast<int>(wr.right - wr.left);
    outReport.actualWindowHeight = static_cast<int>(wr.bottom - wr.top);
    outReport.actualClientWidth = static_cast<int>(cr.right - cr.left);
    outReport.actualClientHeight = static_cast<int>(cr.bottom - cr.top);
    outReport.compactApplied = l.compactApplied;
    outReport.narrowReflowApplied = l.narrowReflowApplied;
    outReport.scrollEnabled = dlg.ScrollEnabled();
    outReport.hScrollEnabled = dlg.HScrollEnabled();
    outReport.maxScrollX = dlg.MaxScrollX();
    outReport.maxScrollY = dlg.MaxScrollY();
    outReport.allControlsInsideAndNonOverlapping = VerifyAllLiveChildrenNonOverlappingAndInside(
        hwnd, outReport.actualClientWidth, outReport.actualClientHeight,
        !outReport.scrollEnabled && !outReport.hScrollEnabled);
    outReport.bottomButtonsInsideClient = VerifyBottomButtonsInsideClient(
        hwnd, dlg.ResetHwnd(), dlg.CancelHwnd(), dlg.ApplyHwnd(),
        outReport.actualClientWidth, outReport.actualClientHeight);
    outReport.bottomButtonsReachableAfterScroll = VerifyBottomButtonsReachableWithScroll(
        hwnd, dlg.ResetHwnd(), dlg.CancelHwnd(), dlg.ApplyHwnd(),
        outReport.actualClientWidth, outReport.actualClientHeight,
        outReport.scrollEnabled, outReport.hScrollEnabled);
    outReport.keyboardFocusTabStopsValid = VerifyKeyboardTabStops(
        hwnd, dlg.ResetHwnd(), dlg.CancelHwnd(), dlg.ApplyHwnd());

    const bool ok = CaptureClientWindowToBitmap(hwnd, outBitmap);
    dlg.CloseDialog();
    return ok;
}
} // namespace OklabNativeUi
