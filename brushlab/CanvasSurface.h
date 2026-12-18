#pragma once
#include "PendingStroke.h"
#include <windows.h>
#include <d2d1_1.h>
#include <dcomp.h>
#include <wrl/client.h>
#include <exception>
#include <list>

// All methods run on the display consumer thread. The input recorder and native
// brush own their original events and document pixels independently.
namespace BrushLabGuide {
using BrushLabPendingPreview::PendingStroke;
using BrushLabPendingPreview::Point;
using BrushLabPendingPreview::StrokeKey;
template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
struct DisplayFailure : std::exception {
    HRESULT code;
    explicit DisplayFailure(HRESULT value) noexcept : code(value) {}
    const char* what() const noexcept override { return "Windows canvas composition failed"; }
};

struct Appearance {
    D2D1_COLOR_F color{0.94f, 0.98f, 1.0f, 0.96f};
    float width = 1.8f;
    D2D1_COLOR_F outerColor{0.06f, 0.10f, 0.18f, 0.88f};
    float outerWidth = 0.0f; // When > width, draws outer casing before inner core for universal contrast.
    D2D1_COLOR_F proxyRibbonColor{0.58f, 0.78f, 0.98f, 0.16f};
    float proxyRibbonMaxWidth = 0.0f; // Phase 7B: When >= 16px, draws soft pressure-width proxy ribbon beneath guide line.
};
// Phase 9B + 15C + 18: Unlimited-size (>256px..262144px / 6400% zoom) vector + affine GPU brush outline descriptor.
struct BrushOutlineOverlay {
    bool visible = false;
    float centerX = 0.0f;
    float centerY = 0.0f;
    float radiusX = 0.0f;
    float radiusY = 0.0f;
    float angleRad = 0.0f;
    float m11 = 1.0f;        // Phase 18: exact 2x2 screen affine matrix for normalized [-0.5,+0.5]^2 geometry
    float m12 = 0.0f;
    float m21 = 0.0f;
    float m22 = 1.0f;
    bool useAffine = false;
    bool showOverflowHud = true;
    bool allowEllipseFallback = false; // Never flash a synthetic circle unless explicitly requested!
    uint64_t spriteId = 0;    // fallback cached GPU sprite from BrushLabOutlineBus
    uint64_t vectorGeoId = 0; // Phase 18: preferred zoom-invariant vector contour geometry (FIXED 1.2px stroke)
};
// Phase 16A (Opt-In, Default OFF): 1-frame bounded kinematic stroke prediction cap.
struct PredictiveCapOverlay {
    bool visible = false;
    Point anchor{};
    Point predicted{};
    Appearance appearance{};
};
// A second instance in this DLL must never add another guide for a canvas.
struct CanvasLease {
    HWND window{};
    explicit CanvasLease(HWND);
    ~CanvasLease();
    void Reset() noexcept;
    CanvasLease(const CanvasLease&)=delete;
    CanvasLease& operator=(const CanvasLease&)=delete;
};
enum class Placement : unsigned { None, CanvasLower, CanvasUpper };
enum class RenderBackend : unsigned { None = 0, DCompHardware = 1, DCompWarp = 2 };
class CanvasSurface {
    struct Entry {
        StrokeKey key;
        PendingStroke pending;
        Appearance appearance;
        Entry(StrokeKey k,Point p,Appearance a):key(k),pending(k,p),appearance(a){}
    };
    std::list<Entry> strokes_;
    std::list<Entry>::iterator Find(StrokeKey);
    CanvasLease lease_;
    HWND canvas_{};
    Placement placement_{};
    RenderBackend backend_{RenderBackend::None};
    RECT client_{}, viewport_{}, previous_{};
    UINT dpi_{};
    uint64_t lastStroke_{};
    StrokeKey view_{};
    Ptr<ID2D1Factory> factory_;
    Ptr<ID2D1StrokeStyle> style_;
    Ptr<ID2D1StrokeStyle1> fixedOutlineStyle_;
    Ptr<IDCompositionDesktopDevice> composition_;
    Ptr<IDCompositionTarget> target_;
    Ptr<IDCompositionVisual2> visual_;
    Ptr<IDCompositionSurface> surface_;
    Ptr<ID2D1Bitmap> outlineSpriteBitmap_;
    uint64_t outlineSpriteCachedId_ = 0;
    Ptr<ID2D1PathGeometry> outlineVectorGeo_;
    uint64_t outlineVectorCachedId_ = 0;
    BrushOutlineOverlay outline_{};
    PredictiveCapOverlay predictiveCap_{};
    bool first_=true,dirty_=true;
    void BindTarget();
    void Draw();
public:
    CanvasSurface(HWND canvas,RECT viewport,StrokeKey view);
    ~CanvasSurface();
    CanvasSurface(const CanvasSurface&)=delete;
    CanvasSurface& operator=(const CanvasSurface&)=delete;
    bool Begin(StrokeKey,Point,Appearance);
    bool Move(StrokeKey,Point);
    bool Release(StrokeKey,Point);
    // The caller must confirm this contiguous prefix in the original canvas
    // presentation. An invalidation or completed brush callback is insufficient.
    bool NativePresentedThrough(StrokeKey,uint64_t sequence);
    bool Cancel(StrokeKey);
    void CancelAll() noexcept;
    // Phase 9B: DirectComposition GPU brush outline layer (unlimited diameter, 0 HCURSOR churn).
    bool SetBrushOutline(const BrushOutlineOverlay& o) noexcept;
    void ClearBrushOutline() noexcept;
    bool HasBrushOutline() const noexcept { return outline_.visible; }
    // Phase 16A (Opt-In): Bounded 1-frame kinematic prediction cap ahead of active stroke tip.
    bool SetPredictiveCap(const PredictiveCapOverlay& cap) noexcept;
    void ClearPredictiveCap() noexcept;
    bool HasPredictiveCap() const noexcept { return predictiveCap_.visible; }
    bool HasActiveStrokes() const noexcept {return !strokes_.empty();}
    Placement TargetPlacement() const noexcept {return placement_;}
    RenderBackend Backend() const noexcept {return backend_;}
    const char* BackendName() const noexcept {
        switch(backend_){
        case RenderBackend::DCompHardware:return "dcomp_hw";
        case RenderBackend::DCompWarp:return "dcomp_warp";
        default:return "none";
        }
    }
    HRESULT Present() noexcept;
    void Detach() noexcept;
};
}
