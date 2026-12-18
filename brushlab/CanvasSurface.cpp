#include "CanvasSurface.h"
#include "GpuBrushOutlineBus.h"
#include <d2d1helper.h>
#include <d3d11.h>
#include <dxgi.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <new>
#include <vector>

namespace BrushLabGuide {
namespace {
void Check(HRESULT h) { if (FAILED(h)) throw DisplayFailure{h}; }
struct PressureSegment {
    D2D1_POINT_2F a{}, b{};
    float coreWidth = 0.0f;
    float outerWidth = 0.0f;
    float proxyWidth = 0.0f;
};
struct Shape {
    Ptr<ID2D1PathGeometry> geometry;
    std::vector<PressureSegment> segments;
    D2D1_POINT_2F dot{};
    Appearance appearance{};
    float dotCoreWidth = 0.0f;
    float dotOuterWidth = 0.0f;
    float dotProxyWidth = 0.0f;
    bool hasLength=false, hasPoint=false, pressureAware=false;
};
D2D1_POINT_2F Center(Point p) { return {float(p.x)+0.5f,float(p.y)+0.5f}; }
bool IsPressurePoint(Point p) noexcept {
    return p.pressure > 0 || (p.flags & BrushLabPendingPreview::kPointFlagPen) != 0;
}
float ProxyRibbonWidth(const Appearance& app, uint16_t pA, uint16_t pB, bool pressureAware) noexcept {
    if (app.proxyRibbonMaxWidth < 16.0f) return 0.0f;
    if (pressureAware) {
        const float avg = (pA || pB) ? (float(pA) + float(pB)) * 0.5f / 1024.0f : 0.5f;
        const float norm = std::clamp(avg, 0.08f, 1.0f);
        return std::clamp(app.proxyRibbonMaxWidth * (0.28f + 0.72f * norm), 8.0f, 220.0f);
    }
    return std::clamp(app.proxyRibbonMaxWidth * 0.75f, 12.0f, 220.0f);
}
void PressureWidths(const Appearance& app, uint16_t pA, uint16_t pB, float& coreW, float& outerW, float& proxyW) noexcept {
    const float avg = (pA || pB) ? (float(pA) + float(pB)) * 0.5f / 1024.0f : 0.5f;
    const float norm = std::clamp(avg, 0.08f, 1.0f);
    coreW = app.width * (0.65f + 1.65f * norm);
    const float haloDelta = (app.outerWidth > app.width) ? (app.outerWidth - app.width) : 0.0f;
    outerW = haloDelta > 0.0f ? (coreW + haloDelta) : 0.0f;
    proxyW = ProxyRibbonWidth(app, pA, pB, true);
}
bool ValidColor(const D2D1_COLOR_F& c) {
    return c.r>=0 && c.r<=1 && c.g>=0 && c.g<=1 && c.b>=0 && c.b<=1 && c.a>=0 && c.a<=1;
}
// Phase 18: Check if the brush contour completely encloses all 4 viewport corners
// (so the outline ring lies off-screen and the user benefits from center/edge/diameter HUD).
bool IsOutlineRingOffscreen(const BrushOutlineOverlay& o, LONG width, LONG height) noexcept {
    if (!o.visible || width <= 0 || height <= 0) return false;
    float effMinR = (std::min)(o.radiusX, o.radiusY);
    if (o.useAffine) {
        const float colA = std::hypot(o.m11, o.m12) * 0.5f;
        const float colB = std::hypot(o.m21, o.m22) * 0.5f;
        effMinR = (std::min)(colA, colB);
    }
    const float thresh = effMinR * 0.88f;
    if (thresh < 32.0f) return false;
    const float cx = o.centerX, cy = o.centerY;
    const float fw = float(width), fh = float(height);
    const float d0 = std::hypot(0.0f - cx, 0.0f - cy);
    const float d1 = std::hypot(fw - cx, 0.0f - cy);
    const float d2 = std::hypot(0.0f - cx, fh - cy);
    const float d3 = std::hypot(fw - cx, fh - cy);
    return (d0 < thresh && d1 < thresh && d2 < thresh && d3 < thresh);
}
// Phase 18: Pure Direct2D stroked vector glyphs ('@' = diameter symbol, '0'-'9', 'p', 'x', ' ').
// Zero dwrite.dll import dependency!
void DrawHudVectorGlyph(ID2D1DeviceContext* dc, ID2D1Brush* brush, ID2D1StrokeStyle* style,
                        char ch, float x, float y, float w, float h, float sw) noexcept {
    auto line = [&](float ax, float ay, float bx, float by) {
        dc->DrawLine({x + ax * w, y + ay * h}, {x + bx * w, y + by * h}, brush, sw, style);
    };
    switch (ch) {
    case '@': { // Diameter symbol (circle + diagonal slash)
        dc->DrawEllipse(D2D1::Ellipse({x + 0.5f * w, y + 0.52f * h}, 0.36f * w, 0.32f * h), brush, sw, style);
        line(0.16f, 0.90f, 0.84f, 0.14f);
        break;
    }
    case '0':
        line(0.15f, 0.10f, 0.85f, 0.10f); line(0.85f, 0.10f, 0.85f, 0.90f);
        line(0.85f, 0.90f, 0.15f, 0.90f); line(0.15f, 0.90f, 0.15f, 0.10f);
        break;
    case '1':
        line(0.52f, 0.10f, 0.52f, 0.90f); line(0.28f, 0.24f, 0.52f, 0.10f);
        line(0.25f, 0.90f, 0.80f, 0.90f);
        break;
    case '2':
        line(0.15f, 0.10f, 0.85f, 0.10f); line(0.85f, 0.10f, 0.85f, 0.50f);
        line(0.85f, 0.50f, 0.15f, 0.50f); line(0.15f, 0.50f, 0.15f, 0.90f);
        line(0.15f, 0.90f, 0.85f, 0.90f);
        break;
    case '3':
        line(0.15f, 0.10f, 0.85f, 0.10f); line(0.85f, 0.10f, 0.85f, 0.90f);
        line(0.22f, 0.50f, 0.85f, 0.50f); line(0.15f, 0.90f, 0.85f, 0.90f);
        break;
    case '4':
        line(0.15f, 0.10f, 0.15f, 0.52f); line(0.15f, 0.52f, 0.85f, 0.52f);
        line(0.85f, 0.10f, 0.85f, 0.90f);
        break;
    case '5':
        line(0.85f, 0.10f, 0.15f, 0.10f); line(0.15f, 0.10f, 0.15f, 0.50f);
        line(0.15f, 0.50f, 0.85f, 0.50f); line(0.85f, 0.50f, 0.85f, 0.90f);
        line(0.85f, 0.90f, 0.15f, 0.90f);
        break;
    case '6':
        line(0.85f, 0.10f, 0.15f, 0.10f); line(0.15f, 0.10f, 0.15f, 0.90f);
        line(0.15f, 0.90f, 0.85f, 0.90f); line(0.85f, 0.90f, 0.85f, 0.50f);
        line(0.85f, 0.50f, 0.15f, 0.50f);
        break;
    case '7':
        line(0.15f, 0.10f, 0.85f, 0.10f); line(0.85f, 0.10f, 0.42f, 0.90f);
        break;
    case '8':
        line(0.15f, 0.10f, 0.85f, 0.10f); line(0.85f, 0.10f, 0.85f, 0.90f);
        line(0.85f, 0.90f, 0.15f, 0.90f); line(0.15f, 0.90f, 0.15f, 0.10f);
        line(0.15f, 0.50f, 0.85f, 0.50f);
        break;
    case '9':
        line(0.15f, 0.90f, 0.85f, 0.90f); line(0.85f, 0.90f, 0.85f, 0.10f);
        line(0.85f, 0.10f, 0.15f, 0.10f); line(0.15f, 0.10f, 0.15f, 0.50f);
        line(0.15f, 0.50f, 0.85f, 0.50f);
        break;
    case 'p':
        line(0.18f, 0.36f, 0.18f, 1.05f); line(0.18f, 0.36f, 0.82f, 0.36f);
        line(0.82f, 0.36f, 0.82f, 0.78f); line(0.82f, 0.78f, 0.18f, 0.78f);
        break;
    case 'x':
        line(0.18f, 0.36f, 0.82f, 0.90f); line(0.82f, 0.36f, 0.18f, 0.90f);
        break;
    default:
        break;
    }
}
void DrawHudVectorString(ID2D1DeviceContext* dc, ID2D1Brush* brush, ID2D1StrokeStyle* style,
                         const char* text, float x, float y, float glyphW, float glyphH, float advance, float sw) noexcept {
    if (!text) return;
    float curX = x;
    for (const char* p = text; *p; ++p) {
        if (*p != ' ') {
            DrawHudVectorGlyph(dc, brush, style, *p, curX, y, glyphW, glyphH, sw);
        }
        curX += (*p == ' ') ? (advance * 0.55f) : advance;
    }
}
}

namespace {
SRWLOCK leaseLock=SRWLOCK_INIT;
std::array<HWND,16> activeCanvases{};
struct LeaseLock {
    LeaseLock(){AcquireSRWLockExclusive(&leaseLock);}
    ~LeaseLock(){ReleaseSRWLockExclusive(&leaseLock);}
};
}
CanvasLease::CanvasLease(HWND canvas) {
    if(!canvas)throw DisplayFailure{E_INVALIDARG};
    LeaseLock lock;
    if(std::find(activeCanvases.begin(),activeCanvases.end(),canvas)!=activeCanvases.end())
        throw DisplayFailure{DCOMPOSITION_ERROR_WINDOW_ALREADY_COMPOSED};
    auto empty=std::find(activeCanvases.begin(),activeCanvases.end(),nullptr);
    if(empty==activeCanvases.end())throw DisplayFailure{E_OUTOFMEMORY};
    *empty=canvas;window=canvas;
}
CanvasLease::~CanvasLease(){Reset();}
void CanvasLease::Reset() noexcept {
    if(!window)return;
    LeaseLock lock;
    auto it=std::find(activeCanvases.begin(),activeCanvases.end(),window);
    if(it!=activeCanvases.end())*it=nullptr;
    window=nullptr;
}
void CanvasSurface::BindTarget() {
    HRESULT hr=composition_->CreateTargetForHwnd(canvas_,FALSE,&target_);
    if(SUCCEEDED(hr)){placement_=Placement::CanvasLower;return;}
    if(hr!=DCOMPOSITION_ERROR_WINDOW_ALREADY_COMPOSED)throw DisplayFailure{hr};
    hr=composition_->CreateTargetForHwnd(canvas_,TRUE,&target_);
    if(SUCCEEDED(hr)){placement_=Placement::CanvasUpper;return;}
    throw DisplayFailure{hr};
}

CanvasSurface::CanvasSurface(HWND hwnd,RECT viewport,StrokeKey view):lease_(hwnd),canvas_(hwnd),viewport_(viewport),view_(view) {
    DWORD process=0;
    if (!GetWindowThreadProcessId(hwnd,&process) || process!=GetCurrentProcessId() ||
        !GetClientRect(hwnd,&client_) || !view.root || !view.sdkObservation || !view.viewGeneration ||
        viewport.left<0 || viewport.top<0 || viewport.right>client_.right || viewport.bottom>client_.bottom ||
        IsRectEmpty(&viewport)) throw DisplayFailure{E_INVALIDARG};
    dpi_=GetDpiForWindow(hwnd);
    Ptr<ID3D11Device> gpu;
    HRESULT d3dHr=D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                    nullptr,0,D3D11_SDK_VERSION,&gpu,nullptr,nullptr);
    if (SUCCEEDED(d3dHr)) {
        backend_=RenderBackend::DCompHardware;
    } else {
        Check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                nullptr,0,D3D11_SDK_VERSION,&gpu,nullptr,nullptr));
        backend_=RenderBackend::DCompWarp;
    }
    Ptr<IDXGIDevice> dxgi; Check(gpu.As(&dxgi));
    Ptr<ID2D1Device> draw;
    Check(D2D1CreateDevice(dxgi.Get(),nullptr,&draw));
    draw->GetFactory(&factory_);
    D2D1_STROKE_STYLE_PROPERTIES pen{};
    pen.startCap=pen.endCap=pen.dashCap=D2D1_CAP_STYLE_ROUND;
    pen.lineJoin=D2D1_LINE_JOIN_ROUND; pen.miterLimit=10;
    Check(factory_->CreateStrokeStyle(pen,nullptr,0,&style_));
    Ptr<ID2D1Factory1> factory1;
    if (SUCCEEDED(factory_.As(&factory1))) {
        D2D1_STROKE_STYLE_PROPERTIES1 fixedPen{};
        fixedPen.startCap = D2D1_CAP_STYLE_ROUND;
        fixedPen.endCap = D2D1_CAP_STYLE_ROUND;
        fixedPen.dashCap = D2D1_CAP_STYLE_ROUND;
        fixedPen.lineJoin = D2D1_LINE_JOIN_ROUND;
        fixedPen.miterLimit = 4.0f;
        fixedPen.dashStyle = D2D1_DASH_STYLE_SOLID;
        fixedPen.transformType = D2D1_STROKE_TRANSFORM_TYPE_FIXED;
        factory1->CreateStrokeStyle(fixedPen, nullptr, 0, &fixedOutlineStyle_);
    }
    Check(DCompositionCreateDevice2(draw.Get(),IID_PPV_ARGS(&composition_)));
    BindTarget();
    Check(composition_->CreateVisual(&visual_));
    Check(composition_->CreateSurface(viewport.right-viewport.left,viewport.bottom-viewport.top,
                                      DXGI_FORMAT_B8G8R8A8_UNORM,DXGI_ALPHA_MODE_PREMULTIPLIED,&surface_));
    Check(visual_->SetOffsetX(float(viewport.left)));
    Check(visual_->SetOffsetY(float(viewport.top)));
    const D2D_RECT_F clipRect{
        0.0f, 0.0f,
        float(viewport.right - viewport.left),
        float(viewport.bottom - viewport.top)
    };
    Check(visual_->SetClip(clipRect));
    Check(visual_->SetContent(surface_.Get()));
    Check(target_->SetRoot(visual_.Get()));
    Draw();
}
CanvasSurface::~CanvasSurface() { Detach(); }
void CanvasSurface::Detach() noexcept {
    if (target_) { target_->SetRoot(nullptr); composition_->Commit(); }
    target_.Reset(); visual_.Reset(); surface_.Reset(); outlineSpriteBitmap_.Reset();
    outlineSpriteCachedId_ = 0;
    outlineVectorGeo_.Reset();
    outlineVectorCachedId_ = 0;
    canvas_=nullptr;lease_.Reset();strokes_.clear();outline_={};predictiveCap_={};dirty_=false;
}
std::list<CanvasSurface::Entry>::iterator CanvasSurface::Find(StrokeKey key) {
    return std::find_if(strokes_.begin(),strokes_.end(),[&](const Entry& e){return key==e.key;});
}
bool CanvasSurface::Begin(StrokeKey key,Point point,Appearance ink) {
    if (!canvas_ || key.root!=view_.root || key.sdkObservation!=view_.sdkObservation ||
        key.viewGeneration!=view_.viewGeneration || key.stroke<=lastStroke_ ||
        !ValidColor(ink.color) || !std::isfinite(ink.width) || ink.width<=0 ||
        !std::isfinite(ink.outerWidth) || ink.outerWidth<0 ||
        (ink.outerWidth>ink.width && !ValidColor(ink.outerColor)) ||
        !std::isfinite(ink.proxyRibbonMaxWidth) || ink.proxyRibbonMaxWidth<0 ||
        (ink.proxyRibbonMaxWidth>=16.0f && !ValidColor(ink.proxyRibbonColor))) return false;
    strokes_.emplace_back(key,point,ink);lastStroke_=key.stroke;dirty_=true;
    return true;
}
bool CanvasSurface::Move(StrokeKey key,Point p) {
    auto it=Find(key);
    if (it==strokes_.end() || !it->pending.Move(key,p)) return false;
    dirty_=true; return true;
}
bool CanvasSurface::Release(StrokeKey key,Point p) {
    auto it=Find(key);
    if (it==strokes_.end() || !it->pending.Release(key,p)) return false;
    dirty_=true; return true;
}
bool CanvasSurface::NativePresentedThrough(StrokeKey key,uint64_t sequence) {
    auto it=Find(key);
    if (it==strokes_.end() || !it->pending.PresentedThrough(key,sequence)) return false;
    if (it->pending.Finished()) strokes_.erase(it);
    dirty_=true; return true;
}
bool CanvasSurface::Cancel(StrokeKey key) {
    auto it=Find(key);
    if (it==strokes_.end() || !it->pending.Cancel(key)) return false;
    strokes_.erase(it);dirty_=true;return true;
}
void CanvasSurface::CancelAll() noexcept {
    if (strokes_.empty() && !predictiveCap_.visible) return;
    strokes_.clear();
    predictiveCap_={};
    dirty_=true;
}
bool CanvasSurface::SetBrushOutline(const BrushOutlineOverlay& o) noexcept {
    if (!canvas_) return false;
    if (!o.visible) {
        if (!outline_.visible) return false;
        outline_={};
        dirty_=true;
        return true;
    }
    if (!std::isfinite(o.centerX) || !std::isfinite(o.centerY) ||
        !std::isfinite(o.radiusX) || !std::isfinite(o.radiusY) || !std::isfinite(o.angleRad) ||
        o.radiusX < 0.5f || o.radiusY < 0.5f || o.radiusX > 131072.0f || o.radiusY > 131072.0f) {
        return false;
    }
    if (o.useAffine && (!std::isfinite(o.m11) || !std::isfinite(o.m12) ||
                        !std::isfinite(o.m21) || !std::isfinite(o.m22))) {
        return false;
    }
    const bool same = outline_.visible &&
        std::fabs(outline_.centerX - o.centerX) < 0.25f &&
        std::fabs(outline_.centerY - o.centerY) < 0.25f &&
        std::fabs(outline_.radiusX - o.radiusX) < 0.25f &&
        std::fabs(outline_.radiusY - o.radiusY) < 0.25f &&
        std::fabs(outline_.angleRad - o.angleRad) < 1e-3f &&
        outline_.useAffine == o.useAffine &&
        (!o.useAffine || (std::fabs(outline_.m11 - o.m11) < 0.25f &&
                          std::fabs(outline_.m12 - o.m12) < 0.25f &&
                          std::fabs(outline_.m21 - o.m21) < 0.25f &&
                          std::fabs(outline_.m22 - o.m22) < 0.25f)) &&
        outline_.showOverflowHud == o.showOverflowHud &&
        outline_.allowEllipseFallback == o.allowEllipseFallback &&
        outline_.spriteId == o.spriteId &&
        outline_.vectorGeoId == o.vectorGeoId;
    if (same) return false;
    outline_=o;
    dirty_=true;
    return true;
}
void CanvasSurface::ClearBrushOutline() noexcept {
    if (!outline_.visible) return;
    outline_={};
    dirty_=true;
}
bool CanvasSurface::SetPredictiveCap(const PredictiveCapOverlay& cap) noexcept {
    if (!canvas_) return false;
    if (!cap.visible) {
        if (!predictiveCap_.visible) return false;
        predictiveCap_ = {};
        dirty_ = true;
        return true;
    }
    if (!ValidColor(cap.appearance.color) || !std::isfinite(cap.appearance.width) || cap.appearance.width <= 0.0f) {
        return false;
    }
    const bool same = predictiveCap_.visible &&
        predictiveCap_.anchor.x == cap.anchor.x && predictiveCap_.anchor.y == cap.anchor.y &&
        predictiveCap_.predicted.x == cap.predicted.x && predictiveCap_.predicted.y == cap.predicted.y &&
        predictiveCap_.anchor.pressure == cap.anchor.pressure;
    if (same) return false;
    predictiveCap_ = cap;
    dirty_ = true;
    return true;
}
void CanvasSurface::ClearPredictiveCap() noexcept {
    if (!predictiveCap_.visible) return;
    predictiveCap_ = {};
    dirty_ = true;
}
HRESULT CanvasSurface::Present() noexcept {
    RECT now{};
    if (!canvas_ || !GetClientRect(canvas_,&now) || !EqualRect(&now,&client_) || GetDpiForWindow(canvas_)!=dpi_) {
        Detach();return E_HANDLE;
    }
    if (!dirty_) return S_FALSE;
    try { Draw();return S_OK; }
    catch (const DisplayFailure& f) { Detach();return f.code; }
    catch (const std::bad_alloc&) { Detach();return E_OUTOFMEMORY; }
    catch (...) { Detach();return E_FAIL; }
}
void CanvasSurface::Draw() {
    const LONG width=viewport_.right-viewport_.left,height=viewport_.bottom-viewport_.top;
    RECT bounds{};
    std::vector<Shape> shapes;
    for (auto& entry:strokes_) {
        Shape shape; shape.appearance=entry.appearance;
        shape.dotCoreWidth=entry.appearance.width;
        shape.dotOuterWidth=entry.appearance.outerWidth;
        shape.dotProxyWidth=ProxyRibbonWidth(entry.appearance,0,0,false);
        Ptr<ID2D1GeometrySink> sink;
        bool figure=false,dotRequested=false;
        auto pointMaxWidth=[&](Point p) noexcept -> float {
            if (IsPressurePoint(p)) {
                float cw=0.0f,ow=0.0f,pw=0.0f;
                PressureWidths(entry.appearance,p.pressure,p.pressure,cw,ow,pw);
                return (std::max)((std::max)(cw,ow),pw);
            }
            const float pw=ProxyRibbonWidth(entry.appearance,0,0,false);
            return (std::max)((std::max)(entry.appearance.width,entry.appearance.outerWidth),pw);
        };
        auto include=[&](Point p) {
            const float maxStrokeWidth=pointMaxWidth(p);
            const double margin=double(maxStrokeWidth)*0.5+2.0;
            auto clipped=[](double v,LONG cap){return LONG(std::clamp(v,0.0,double(cap)));};
            const RECT box{clipped(std::floor(p.x-margin),width),clipped(std::floor(p.y-margin),height),
                           clipped(std::ceil(p.x+margin+1),width),clipped(std::ceil(p.y+margin+1),height)};
            // Track true extrema even when both endpoints lie outside the viewport.
            // Individual clipped boxes may be empty but the line between them can cross it.
            if (!shape.hasPoint) {
                shape.dot=Center(p);shape.hasPoint=true;
                if (IsPressurePoint(p)) {
                    shape.pressureAware=true;
                    PressureWidths(entry.appearance,p.pressure,p.pressure,shape.dotCoreWidth,shape.dotOuterWidth,shape.dotProxyWidth);
                }
            }
            return box;
        };
        RECT extent{width,height,0,0};
        auto point=[&](Point p) {
            const RECT box=include(p);
            extent.left=(std::min)(extent.left,box.left);extent.right=(std::max)(extent.right,box.right);
            extent.top=(std::min)(extent.top,box.top);extent.bottom=(std::max)(extent.bottom,box.bottom);
        };
        entry.pending.DrawPending([&](Point p) {dotRequested=true;point(p);},[&](Point a,Point b) {
            if (!shape.hasPoint) point(a);
            point(b);
            if (a.x==b.x && a.y==b.y) return;
            if (shape.pressureAware || IsPressurePoint(a) || IsPressurePoint(b)) {
                shape.pressureAware=true;
                float cw=0.0f,ow=0.0f,pw=0.0f;
                PressureWidths(entry.appearance,a.pressure,b.pressure,cw,ow,pw);
                shape.segments.push_back({Center(a),Center(b),cw,ow,pw});
                shape.hasLength=true;
                return;
            }
            if (!figure) {
                Check(factory_->CreatePathGeometry(&shape.geometry));
                Check(shape.geometry->Open(&sink));
                sink->BeginFigure(Center(a),D2D1_FIGURE_BEGIN_HOLLOW);figure=true;
            }
            sink->AddLine(Center(b));shape.hasLength=true;
        });
        if (figure) {sink->EndFigure(D2D1_FIGURE_END_OPEN);Check(sink->Close());}
        if ((shape.hasLength || dotRequested) && !IsRectEmpty(&extent)) {
            UnionRect(&bounds,&bounds,&extent);
            shapes.push_back(std::move(shape));
        }
    }
    if (predictiveCap_.visible) {
        float cw = predictiveCap_.appearance.width, ow = predictiveCap_.appearance.outerWidth, pw = 0.0f;
        if (IsPressurePoint(predictiveCap_.anchor)) {
            PressureWidths(predictiveCap_.appearance, predictiveCap_.anchor.pressure, predictiveCap_.predicted.pressure, cw, ow, pw);
        } else {
            pw = ProxyRibbonWidth(predictiveCap_.appearance, 0, 0, false);
        }
        const double margin = double((std::max)((std::max)(cw, ow), pw)) * 0.5 + 3.0;
        auto clipCoord = [](double v, LONG cap) noexcept {
            return LONG(std::clamp(v, 0.0, double(cap)));
        };
        const double minX = double((std::min)(predictiveCap_.anchor.x, predictiveCap_.predicted.x));
        const double maxX = double((std::max)(predictiveCap_.anchor.x, predictiveCap_.predicted.x));
        const double minY = double((std::min)(predictiveCap_.anchor.y, predictiveCap_.predicted.y));
        const double maxY = double((std::max)(predictiveCap_.anchor.y, predictiveCap_.predicted.y));
        const RECT pBox{
            clipCoord(std::floor(minX - margin), width),
            clipCoord(std::floor(minY - margin), height),
            clipCoord(std::ceil(maxX + margin + 1.0), width),
            clipCoord(std::ceil(maxY + margin + 1.0), height)
        };
        if (!IsRectEmpty(&pBox)) {
            UnionRect(&bounds, &bounds, &pBox);
        }
    }
    if (outline_.visible && outline_.radiusX >= 0.5f && outline_.radiusY >= 0.5f) {
        double maxR = double((std::max)(outline_.radiusX, outline_.radiusY)) + 6.0;
        if (outline_.useAffine) {
            const double ax = (std::fabs(double(outline_.m11)) + std::fabs(double(outline_.m21))) * 0.5 + 8.0;
            const double ay = (std::fabs(double(outline_.m12)) + std::fabs(double(outline_.m22))) * 0.5 + 8.0;
            maxR = (std::max)(maxR, (std::max)(ax, ay));
        }
        auto clipCoord = [](double v, LONG cap) noexcept {
            return LONG(std::clamp(v, 0.0, double(cap)));
        };
        const RECT oBox{
            clipCoord(std::floor(double(outline_.centerX) - maxR), width),
            clipCoord(std::floor(double(outline_.centerY) - maxR), height),
            clipCoord(std::ceil(double(outline_.centerX) + maxR + 1.0), width),
            clipCoord(std::ceil(double(outline_.centerY) + maxR + 1.0), height)
        };
        if (!IsRectEmpty(&oBox)) {
            UnionRect(&bounds, &bounds, &oBox);
        }
        // Always include local crosshair & HUD pill region around cursor.
        const RECT hudBox{
            clipCoord(std::floor(double(outline_.centerX) - 110.0), width),
            clipCoord(std::floor(double(outline_.centerY) - 48.0), height),
            clipCoord(std::ceil(double(outline_.centerX) + 128.0), width),
            clipCoord(std::ceil(double(outline_.centerY) + 48.0), height)
        };
        if (!IsRectEmpty(&hudBox)) {
            UnionRect(&bounds, &bounds, &hudBox);
        }
    }
    RECT update{0,0,width,height};
    if (!first_ && !UnionRect(&update,&bounds,&previous_)) {dirty_=false;return;}
    Ptr<ID2D1DeviceContext> dc;POINT offset{};
    Check(surface_->BeginDraw(&update,IID_PPV_ARGS(&dc),&offset));
    HRESULT drawingResult=S_OK;
    try {
        dc->SetDpi(96,96);dc->SetUnitMode(D2D1_UNIT_MODE_PIXELS);
        dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        dc->SetTransform(D2D1::Matrix3x2F::Translation(float(offset.x-update.left),float(offset.y-update.top)));
        const D2D1_RECT_F updateRectF=D2D1::RectF(float(update.left),float(update.top),float(update.right),float(update.bottom));
        dc->PushAxisAlignedClip(updateRectF,D2D1_ANTIALIAS_MODE_ALIASED);
        dc->Clear(D2D1::ColorF(0,0,0,0));
        Ptr<ID2D1SolidColorBrush> brush;
        drawingResult=dc->CreateSolidColorBrush(D2D1::ColorF(0,0,0,1),&brush);
        if (SUCCEEDED(drawingResult)) for (const auto& shape:shapes) {
            if (shape.pressureAware && !shape.segments.empty()) {
                // Phase 7B: Soft pressure-width brush proxy ribbon rendered inside an opacity
                // layer so overlapping round caps composite at exact uniform alpha (zero beading!).
                if (shape.appearance.proxyRibbonMaxWidth>=16.0f && shape.appearance.proxyRibbonColor.a>0.0f) {
                    D2D1_LAYER_PARAMETERS1 lp{};
                    lp.contentBounds=updateRectF;
                    lp.geometricMask=nullptr;
                    lp.maskAntialiasMode=D2D1_ANTIALIAS_MODE_PER_PRIMITIVE;
                    lp.maskTransform=D2D1::Matrix3x2F::Identity();
                    lp.opacity=shape.appearance.proxyRibbonColor.a;
                    lp.opacityBrush=nullptr;
                    lp.layerOptions=D2D1_LAYER_OPTIONS1_NONE;
                    dc->PushLayer(lp,nullptr);
                    brush->SetColor(D2D1::ColorF(shape.appearance.proxyRibbonColor.r,
                                                 shape.appearance.proxyRibbonColor.g,
                                                 shape.appearance.proxyRibbonColor.b,1.0f));
                    for (const auto& seg:shape.segments) {
                        if (seg.proxyWidth>0.0f) {
                            dc->DrawLine(seg.a,seg.b,brush.Get(),seg.proxyWidth,style_.Get());
                        }
                    }
                    dc->PopLayer();
                }
                if (shape.appearance.outerWidth>shape.appearance.width) {
                    brush->SetColor(shape.appearance.outerColor);
                    for (const auto& seg:shape.segments) {
                        dc->DrawLine(seg.a,seg.b,brush.Get(),seg.outerWidth,style_.Get());
                    }
                }
                brush->SetColor(shape.appearance.color);
                for (const auto& seg:shape.segments) {
                    dc->DrawLine(seg.a,seg.b,brush.Get(),seg.coreWidth,style_.Get());
                }
            } else {
                if (shape.appearance.proxyRibbonMaxWidth>=16.0f && shape.appearance.proxyRibbonColor.a>0.0f) {
                    brush->SetColor(shape.appearance.proxyRibbonColor);
                    if (shape.hasLength && shape.geometry) {
                        const float uniformProxyW=ProxyRibbonWidth(shape.appearance,0,0,false);
                        dc->DrawGeometry(shape.geometry.Get(),brush.Get(),uniformProxyW,style_.Get());
                    } else if (shape.dotProxyWidth>0.0f) {
                        const float proxyRadius=shape.dotProxyWidth*0.5f;
                        dc->FillEllipse(D2D1::Ellipse(shape.dot,proxyRadius,proxyRadius),brush.Get());
                    }
                }
                if (shape.appearance.outerWidth>shape.appearance.width) {
                    brush->SetColor(shape.appearance.outerColor);
                    if (shape.hasLength && shape.geometry)
                        dc->DrawGeometry(shape.geometry.Get(),brush.Get(),shape.appearance.outerWidth,style_.Get());
                    else {
                        const float outerRadius=shape.dotOuterWidth*0.5f;
                        dc->FillEllipse(D2D1::Ellipse(shape.dot,outerRadius,outerRadius),brush.Get());
                    }
                }
                brush->SetColor(shape.appearance.color);
                if (shape.hasLength && shape.geometry)
                    dc->DrawGeometry(shape.geometry.Get(),brush.Get(),shape.appearance.width,style_.Get());
                else {
                    const float radius=shape.dotCoreWidth*0.5f;
                    dc->FillEllipse(D2D1::Ellipse(shape.dot,radius,radius),brush.Get());
                }
            }
        }
        // Phase 16A (Opt-In): Bounded 1-frame kinematic prediction cap ahead of active stroke tip.
        if (SUCCEEDED(drawingResult) && predictiveCap_.visible) {
            const D2D1_POINT_2F pA = Center(predictiveCap_.anchor);
            const D2D1_POINT_2F pB = Center(predictiveCap_.predicted);
            float cw = predictiveCap_.appearance.width;
            float ow = predictiveCap_.appearance.outerWidth;
            float pw = 0.0f;
            if (IsPressurePoint(predictiveCap_.anchor)) {
                PressureWidths(predictiveCap_.appearance, predictiveCap_.anchor.pressure, predictiveCap_.predicted.pressure, cw, ow, pw);
            } else {
                pw = ProxyRibbonWidth(predictiveCap_.appearance, 0, 0, false);
            }
            if (pw >= 16.0f && predictiveCap_.appearance.proxyRibbonColor.a > 0.0f) {
                D2D1_COLOR_F pc = predictiveCap_.appearance.proxyRibbonColor;
                pc.a *= 0.80f;
                brush->SetColor(pc);
                dc->DrawLine(pA, pB, brush.Get(), pw, style_.Get());
            }
            if (ow > cw) {
                D2D1_COLOR_F oc = predictiveCap_.appearance.outerColor;
                oc.a *= 0.72f;
                brush->SetColor(oc);
                dc->DrawLine(pA, pB, brush.Get(), ow, style_.Get());
            }
            D2D1_COLOR_F cc = predictiveCap_.appearance.color;
            cc.a *= 0.78f;
            brush->SetColor(cc);
            dc->DrawLine(pA, pB, brush.Get(), cw, style_.Get());
        }
        // Phase 9B + 15C + 18: DirectComposition GPU brush outline (>256px..262144px / 6400% zoom).
        // Priority: (1) Zoom-invariant Marching Squares / CSP vector geometry with FIXED 1.2px stroke;
        //           (2) Cached GPU sprite bitmap fallback;
        //           (3) Analytical dual-contrast ellipse fallback;
        //           (4) Viewport-overflow crosshair + edge ticks + pure-D2D diameter HUD pill!
        if (SUCCEEDED(drawingResult) && outline_.visible && outline_.radiusX >= 0.5f && outline_.radiusY >= 0.5f) {
            const D2D1_POINT_2F center{outline_.centerX + 0.5f, outline_.centerY + 0.5f};
            D2D1_MATRIX_3X2_F savedXf{};
            dc->GetTransform(&savedXf);
            ID2D1StrokeStyle* fixedSt = fixedOutlineStyle_
                ? static_cast<ID2D1StrokeStyle*>(fixedOutlineStyle_.Get())
                : style_.Get();
            bool drewOutline = false;

            if (outline_.vectorGeoId != 0u) {
                if (outlineVectorCachedId_ != outline_.vectorGeoId || !outlineVectorGeo_) {
                    BrushLabOutlineBus::OutlineVectorData vec{};
                    if (BrushLabOutlineBus::CopyOutlineVectorIfMatch(outline_.vectorGeoId, vec)) {
                        Ptr<ID2D1PathGeometry> geo;
                        Ptr<ID2D1GeometrySink> sink;
                        if (SUCCEEDED(factory_->CreatePathGeometry(&geo)) && SUCCEEDED(geo->Open(&sink))) {
                            bool anyLoop = false;
                            for (const auto& lp : vec.loops) {
                                if (lp.count < 3u || size_t(lp.offset) + size_t(lp.count) > vec.points.size()) continue;
                                const auto& p0 = vec.points[lp.offset];
                                sink->BeginFigure({p0.x, p0.y}, D2D1_FIGURE_BEGIN_HOLLOW);
                                for (uint32_t i = 1u; i < lp.count; ++i) {
                                    const auto& pt = vec.points[size_t(lp.offset) + i];
                                    sink->AddLine({pt.x, pt.y});
                                }
                                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                                anyLoop = true;
                            }
                            if (anyLoop && SUCCEEDED(sink->Close())) {
                                outlineVectorGeo_ = geo;
                                outlineVectorCachedId_ = vec.id;
                            }
                        }
                    }
                }
                if (outlineVectorGeo_ && outlineVectorCachedId_ == outline_.vectorGeoId) {
                    D2D1_MATRIX_3X2_F geoXf{};
                    if (outline_.useAffine) {
                        geoXf = D2D1::Matrix3x2F(outline_.m11, outline_.m12, outline_.m21, outline_.m22, center.x, center.y);
                    } else {
                        const float deg = outline_.angleRad * (180.0f / 3.14159265f);
                        geoXf = D2D1::Matrix3x2F::Scale(outline_.radiusX * 2.0f, outline_.radiusY * 2.0f) *
                                D2D1::Matrix3x2F::Rotation(deg) *
                                D2D1::Matrix3x2F::Translation(center.x, center.y);
                    }
                    dc->SetTransform(geoXf * savedXf);
                    brush->SetColor(D2D1::ColorF(0.04f, 0.06f, 0.10f, 0.84f));
                    dc->DrawGeometry(outlineVectorGeo_.Get(), brush.Get(), 2.8f, fixedSt);
                    brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f));
                    dc->DrawGeometry(outlineVectorGeo_.Get(), brush.Get(), 1.2f, fixedSt);
                    dc->SetTransform(savedXf);
                    drewOutline = true;
                }
            }

            if (!drewOutline) {
                if (std::fabs(outline_.angleRad) > 1e-4f) {
                    const float deg = outline_.angleRad * (180.0f / 3.14159265f);
                    dc->SetTransform(D2D1::Matrix3x2F::Rotation(deg, center) * savedXf);
                }
                if (outline_.spriteId != 0u) {
                    if (outlineSpriteCachedId_ != outline_.spriteId) {
                        BrushLabOutlineBus::OutlineSpriteData sp{};
                        if (BrushLabOutlineBus::CopyOutlineSpriteIfMatch(outline_.spriteId, sp)) {
                            D2D1_BITMAP_PROPERTIES props{};
                            props.pixelFormat = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
                            props.dpiX = 96.0f;
                            props.dpiY = 96.0f;
                            Ptr<ID2D1Bitmap> bmp;
                            if (SUCCEEDED(dc->CreateBitmap(D2D1::SizeU(sp.width, sp.height),
                                                           sp.bgraPremul.data(), sp.width * 4u, props, &bmp))) {
                                outlineSpriteBitmap_ = bmp;
                                outlineSpriteCachedId_ = sp.id;
                            }
                        }
                    }
                    if (outlineSpriteBitmap_ && outlineSpriteCachedId_ == outline_.spriteId) {
                        const D2D1_RECT_F dst = D2D1::RectF(
                            center.x - outline_.radiusX, center.y - outline_.radiusY,
                            center.x + outline_.radiusX, center.y + outline_.radiusY);
                        dc->DrawBitmap(outlineSpriteBitmap_.Get(), dst, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                        drewOutline = true;
                    }
                }
                if (!drewOutline && outline_.allowEllipseFallback) {
                    const D2D1_ELLIPSE ring = D2D1::Ellipse(center, outline_.radiusX, outline_.radiusY);
                    brush->SetColor(D2D1::ColorF(0.04f, 0.06f, 0.10f, 0.84f));
                    dc->DrawEllipse(ring, brush.Get(), 2.8f, fixedSt);
                    brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f));
                    dc->DrawEllipse(ring, brush.Get(), 1.2f, fixedSt);
                    drewOutline = true;
                }
                if (std::fabs(outline_.angleRad) > 1e-4f) {
                    dc->SetTransform(savedXf);
                }
            }

            if (drewOutline) {
                const bool isOffscreenRing = IsOutlineRingOffscreen(outline_, width, height);
                // Crisp dual-contrast center crosshair (+/- 4px normal, +/- 6px when contour overflows viewport)
                const float arm = isOffscreenRing ? 6.0f : 4.0f;
                brush->SetColor(D2D1::ColorF(0.04f, 0.06f, 0.10f, 0.82f));
                dc->DrawLine({center.x - arm, center.y}, {center.x + arm, center.y}, brush.Get(), 2.4f);
                dc->DrawLine({center.x, center.y - arm}, {center.x, center.y + arm}, brush.Get(), 2.4f);
                brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.95f));
                dc->DrawLine({center.x - arm, center.y}, {center.x + arm, center.y}, brush.Get(), 1.1f);
                dc->DrawLine({center.x, center.y - arm}, {center.x, center.y + arm}, brush.Get(), 1.1f);

                // Phase 18 Anti-Lost Viewport-Overflow HUD: edge axis ticks + compact pure-D2D diameter badge!
                if (isOffscreenRing && outline_.showOverflowHud && width >= 64 && height >= 48) {
                    const float fw = float(width);
                    const float fh = float(height);
                    const float tx = std::clamp(center.x, 12.0f, fw - 12.0f);
                    const float ty = std::clamp(center.y, 12.0f, fh - 12.0f);
                    constexpr float kTick = 8.0f;
                    brush->SetColor(D2D1::ColorF(0.04f, 0.06f, 0.10f, 0.78f));
                    dc->DrawLine({tx, 0.0f}, {tx, kTick}, brush.Get(), 2.8f);
                    dc->DrawLine({tx, fh - kTick}, {tx, fh}, brush.Get(), 2.8f);
                    dc->DrawLine({0.0f, ty}, {kTick, ty}, brush.Get(), 2.8f);
                    dc->DrawLine({fw - kTick, ty}, {fw, ty}, brush.Get(), 2.8f);
                    brush->SetColor(D2D1::ColorF(0.95f, 0.98f, 1.0f, 0.92f));
                    dc->DrawLine({tx, 0.0f}, {tx, kTick}, brush.Get(), 1.2f);
                    dc->DrawLine({tx, fh - kTick}, {tx, fh}, brush.Get(), 1.2f);
                    dc->DrawLine({0.0f, ty}, {kTick, ty}, brush.Get(), 1.2f);
                    dc->DrawLine({fw - kTick, ty}, {fw, ty}, brush.Get(), 1.2f);

                    float diamF = (std::max)(outline_.radiusX, outline_.radiusY) * 2.0f;
                    if (outline_.useAffine) {
                        diamF = (std::max)(diamF, (std::max)(std::hypot(outline_.m11, outline_.m12),
                                                             std::hypot(outline_.m21, outline_.m22)));
                    }
                    const unsigned diamPx = static_cast<unsigned>(std::clamp(std::lround(diamF), 1L, 999999L));
                    char label[32]{};
                    std::snprintf(label, sizeof(label), "@ %upx", diamPx);
                    constexpr float kGlyphW = 6.2f;
                    constexpr float kGlyphH = 9.0f;
                    constexpr float kAdv = 8.2f;
                    float textW = 0.0f;
                    for (const char* p = label; *p; ++p) textW += (*p == ' ') ? (kAdv * 0.55f) : kAdv;
                    const float pillW = textW + 12.0f;
                    const float pillH = 18.0f;
                    float px = center.x + 14.0f;
                    float py = center.y + 14.0f;
                    if (px + pillW > fw - 8.0f) px = center.x - 14.0f - pillW;
                    if (py + pillH > fh - 8.0f) py = center.y - 14.0f - pillH;
                    px = std::clamp(px, 8.0f, (std::max)(8.0f, fw - pillW - 8.0f));
                    py = std::clamp(py, 8.0f, (std::max)(8.0f, fh - pillH - 8.0f));
                    const D2D1_ROUNDED_RECT pill = D2D1::RoundedRect(D2D1::RectF(px, py, px + pillW, py + pillH), 4.0f, 4.0f);
                    brush->SetColor(D2D1::ColorF(0.05f, 0.07f, 0.11f, 0.80f));
                    dc->FillRoundedRectangle(pill, brush.Get());
                    brush->SetColor(D2D1::ColorF(0.86f, 0.92f, 1.0f, 0.45f));
                    dc->DrawRoundedRectangle(pill, brush.Get(), 1.0f);
                    brush->SetColor(D2D1::ColorF(0.96f, 0.98f, 1.0f, 0.96f));
                    DrawHudVectorString(dc.Get(), brush.Get(), style_.Get(), label, px + 6.0f, py + 4.5f, kGlyphW, kGlyphH, kAdv, 1.25f);
                }
            }
        }
        dc->PopAxisAlignedClip();
    } catch (...) { surface_->EndDraw();throw; }
    Check(surface_->EndDraw());
    Check(drawingResult);
    Check(composition_->Commit());
    previous_=bounds;first_=false;dirty_=false;
}
}
