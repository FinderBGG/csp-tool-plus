#define NOMINMAX
#include "NavigatorPreviewModule.h"
#include "NavigatorPreviewMath.h"
#include "ChannelBBindings.h"
#include "CspPlus.h"
#include "NativeBridge.h"
#include "NativeSkin.h"
#include "ScrollbarHideModule.h"
#include "UiLanguage.h"
#include <windowsx.h>
#include <commctrl.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "comctl32.lib")

namespace NavigatorPreviewModule {
namespace {

using namespace NavigatorPreviewMath;

// Native CSP function signatures (strictly Profile v2 bound, zero hardcoded RVAs)
using NavViewLayoutChildrenFn      = void (*)(void* navView);
using NavViewSyncMainFn            = void (*)(NativeShared* navViewSp, NativeShared* mainViewSp);
using NavViewDtorFn                = void* (*)(void* navView, uint32_t flags);
using NavToolBarDtorFn             = void* (*)(void* tb, uint32_t flags);
using ColorTransPrepareFn          = int (*)(void* colorTrans);
using ColorTransTranslateRgbFn     = int (*)(void* colorTrans, uint8_t* r, uint8_t* g, uint8_t* b);
using DisplayInvalidateRectFn      = void (*)(NativeShared* displaySp, const RECT* canvasRect);
using DisplayInvalidateRectDelFn   = void (*)(NativeShared* displaySp, const RECT* canvasRect, const void* delay);
using DisplayInvalidateRectDefFn   = void (*)(NativeShared* displaySp, const RECT* canvasRect);

using GetCanvasDisplayFn           = NativeShared* (*)(NativeShared* out, NativeShared* innerViewSp);
using GetPWCanvasViewFn            = NativeShared* (*)(NativeShared* out, NativeShared* displaySp);
using DisplayGetColorPreviewFn     = int (*)(NativeShared* displaySp);
using DisplaySetColorPreviewFn     = void (*)(NativeShared* displaySp, int enabled);
using CanvasViewFlushRenderCacheFn = void (*)(void* canvasView);
using ViewGetRectFn                = void (*)(void* view, RECT* outRect);
using ViewIsVisibleFn              = int (*)(void* view);
using ViewGetWindowFn              = NativeShared* (*)(void* view, NativeShared* outWin);
using ViewConvertRectToScreenFn    = int (*)(void* view, RECT* outScreen, const RECT* inLocal);
using ViewInvalidateFn             = void (*)(void* view);
using ViewSetRectVirtFn            = void (*)(void* view, const RECT* rect);

constexpr wchar_t  kOverlayClassName[]   = L"CSPToolPLUS.NavPreviewBar.1";
constexpr wchar_t  kLiveMsgClassName[]   = L"CSPToolPLUS.NavLiveMsg.1";
constexpr UINT_PTR kSyncTimerId          = 0x5210;
constexpr UINT_PTR kLiveFlushTimerId     = 0x5211;
constexpr UINT     kSyncTimerMs          = 220;
constexpr UINT     WM_APP_NAV_LIVE_FLUSH = WM_APP + 521;
constexpr UINT     WM_APP_NAV_ARM_TIMER  = WM_APP + 522;
constexpr size_t   kMaxColorTransSlots   = 8;

// Global module state
unsigned char*                        gHost = nullptr;
CspProfileV2::NavigatorPreviewBinding gBinding{};
std::wstring                          gIniPath;
SRWLOCK                               gConfigLock = SRWLOCK_INIT;
Config                                gConfig = DefaultConfig();
PreviewSyncState                      gSyncState{};

std::atomic<bool>  gSupported{false};
std::atomic<bool>  gHooksInstalled{false};
std::atomic<bool>  gShuttingDown{false};
std::atomic<DWORD> gUiThreadId{0};

// Wait-free atomic state read by tile worker threads & canvas invalidation hooks:
std::array<std::atomic<uintptr_t>, kMaxColorTransSlots> gNavColorTransSlots{};
std::array<std::atomic<uintptr_t>, kMaxColorTransSlots> gNavDisplaySlots{};
std::atomic<uintptr_t>      gActiveMainDisplay{0};
std::atomic<LiveRefreshFps> gLiveFpsMode{kDefaultLiveRefreshFps};
std::atomic<bool> gRunGrayscale{false};
std::atomic<bool> gRunIcc{false};
std::atomic<bool> gMainCanvasIcc{false};
std::atomic<bool> gNavIccActive{false};
std::atomic<int>      gDiagApplyLogs{0};
std::atomic<int>      gDiagSyncLogs{0};
std::atomic<uint64_t> gDiagPrepHits{0};
std::atomic<uint64_t> gDiagTransHits{0};

// Originals
NavViewLayoutChildrenFn    gOrigNavViewLayoutChildren     = nullptr;
NavViewSyncMainFn          gOrigNavViewSyncMain           = nullptr;
NavViewDtorFn              gOrigNavViewDtor               = nullptr;
NavToolBarDtorFn           gOrigNavToolBarDtor            = nullptr;
ColorTransPrepareFn        gOrigColorTransPrepare         = nullptr;
ColorTransTranslateRgbFn   gOrigColorTransTranslateRgb    = nullptr;
DisplayInvalidateRectFn    gOrigDisplayInvalidateRect     = nullptr;
DisplayInvalidateRectDelFn gOrigDisplayInvalidateRectDel  = nullptr;
DisplayInvalidateRectDefFn gOrigDisplayInvalidateRectDef  = nullptr;

// UI-thread tracked Navigator instances (typically 1)
struct TrackedNav {
    void*         navView       = nullptr;
    void*         toolBar       = nullptr;
    void*         colorTrans    = nullptr;
    void*         navDisplay    = nullptr;
    HWND          hostHwnd      = nullptr;
    HWND          overlayHwnd   = nullptr;
    HWND          tooltipHwnd   = nullptr;
    int           dpi           = 96;
    ToolbarLayout layout{};
    ButtonId      hoverBtn      = ButtonId::None;
    ButtonId      pressedBtn    = ButtonId::None;
    bool          mouseTracking = false;
    RECT          lastOverlayRc{};
};

std::mutex              gNavMutex;
std::vector<TrackedNav> gNavs;
bool                    gOverlayClassRegistered = false;
bool                    gLiveMsgClassRegistered = false;
bool                    gInLayoutAdjust = false;

// Live-refresh pacer & UI-thread message-only window state
std::mutex             gLiveMutex;
LiveRefreshPacer       gLivePacer{};
bool                   gReadyHasRect = false;
RectI                  gReadyFlushRect{};
std::atomic<bool>      gFlushMsgPosted{false};
std::atomic<HWND>      gLiveMsgHwnd{nullptr};
LARGE_INTEGER          gQpcFreq{};
thread_local bool      tInNavLiveRefresh = false;

// Native Navigator palette ≡ submenu ("实时显示") command IDs
std::atomic<uint32_t> gNavLiveSubmenuParentId{0};
std::array<std::atomic<uint32_t>, kLiveRefreshOptionCount> gNavLiveCmdIds{};

inline unsigned char* Bytes(void* p) noexcept {
    return static_cast<unsigned char*>(p);
}

template <class T>
inline T RawFn(uint32_t rva) noexcept {
    return reinterpret_cast<T>(gHost + rva);
}

inline bool ReadPtrSafe(uintptr_t addr, void* out, size_t len) noexcept {
    if (!addr || !out || !len) return false;
    if (!NativeReadable(reinterpret_cast<const void*>(addr), len)) return false;
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(addr), out, len, &got) != FALSE && got == len;
}

inline bool TryRetainShared(const NativeShared& src, NativeShared& dst) noexcept {
    dst = NativeShared{};
    if (!src.object) return false;
    if (!src.control) {
        dst.object = src.object;
        return true;
    }
    if (!NativeReadable(src.control, 0x10)) return false;
    auto* uses = reinterpret_cast<volatile LONG*>(Bytes(src.control) + 8);
    for (;;) {
        LONG cur = *uses;
        if (cur <= 0) return false;
        if (InterlockedCompareExchange(uses, cur + 1, cur) == cur) {
            dst.object = src.object;
            dst.control = src.control;
            return true;
        }
    }
}

inline void ReleaseShared(NativeShared& sp) noexcept {
    void* ctrl = sp.control;
    sp.object = nullptr;
    sp.control = nullptr;
    if (!ctrl || !NativeReadable(ctrl, 0x10)) return;
    auto* uses = reinterpret_cast<volatile LONG*>(Bytes(ctrl) + 8);
    if (InterlockedDecrement(uses) == 0) {
        auto** vtbl = *reinterpret_cast<void(***)(void*)>(ctrl);
        if (vtbl && NativeReadable(vtbl, 0x18) && vtbl[1]) vtbl[1](ctrl);
        auto* weaks = reinterpret_cast<volatile LONG*>(Bytes(ctrl) + 12);
        if (InterlockedDecrement(weaks) == 0) {
            if (vtbl && NativeReadable(vtbl, 0x18) && vtbl[2]) vtbl[2](ctrl);
        }
    }
}

inline HWND ExtractHostHwndFromPwWindowObj(void* winObj) noexcept {
    if (!winObj) return nullptr;
    const uintptr_t winAddr = reinterpret_cast<uintptr_t>(winObj);
    auto probePwWindow = [&](uintptr_t pwWinAddr) noexcept -> HWND {
        uintptr_t osWin = 0;
        if (!ReadPtrSafe(pwWinAddr + gBinding.offPwWindowOsWin, &osWin, sizeof(osWin)) || osWin < 0x10000) {
            return nullptr;
        }
        HWND h = nullptr;
        if (ReadPtrSafe(osWin + gBinding.offPwOsWindowHwnd, &h, sizeof(h)) && h && IsWindow(h)) {
            return h;
        }
        return nullptr;
    };
    uintptr_t pwWinObj = 0, pwWinCtrl = 0;
    LONG pwWinUses = 0;
    if (ReadPtrSafe(winAddr + 0x240, &pwWinObj, sizeof(pwWinObj)) && pwWinObj >= 0x10000 &&
        ReadPtrSafe(winAddr + 0x248, &pwWinCtrl, sizeof(pwWinCtrl)) && pwWinCtrl >= 0x10000 &&
        ReadPtrSafe(pwWinCtrl + 8, &pwWinUses, sizeof(pwWinUses)) && pwWinUses > 0) {
        if (HWND h = probePwWindow(pwWinObj)) return h;
    }
    return probePwWindow(winAddr);
}

inline int QueryWindowDpi(HWND hwnd) noexcept {
    if (HMODULE user32 = GetModuleHandleW(L"user32.dll")) {
        using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
        if (auto fn = reinterpret_cast<GetDpiForWindowFn>(GetProcAddress(user32, "GetDpiForWindow"))) {
            if (hwnd && IsWindow(hwnd)) {
                const UINT d = fn(hwnd);
                if (d >= 72 && d <= 480) return static_cast<int>(d);
            }
        }
    }
    HDC dc = GetDC(hwnd);
    int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
    if (dc) ReleaseDC(hwnd, dc);
    return (dpi >= 72 && dpi <= 480) ? dpi : 96;
}

inline COLORREF BlendColor(COLORREF a, COLORREF b, int num, int den) noexcept {
    const int r  = (GetRValue(a) * (den - num) + GetRValue(b) * num) / den;
    const int g  = (GetGValue(a) * (den - num) + GetGValue(b) * num) / den;
    const int bl = (GetBValue(a) * (den - num) + GetBValue(b) * num) / den;
    return RGB(std::clamp(r, 0, 255), std::clamp(g, 0, 255), std::clamp(bl, 0, 255));
}

inline int Luminance(COLORREF c) noexcept {
    return (GetRValue(c) * 299 + GetGValue(c) * 587 + GetBValue(c) * 114) / 1000;
}

// Wait-free slot management for Navigator PWColorTranslation*
inline void RegisterColorTransSlot(void* ct) noexcept {
    if (!ct) return;
    const uintptr_t v = reinterpret_cast<uintptr_t>(ct);
    for (auto& slot : gNavColorTransSlots) {
        if (slot.load(std::memory_order_acquire) == v) return;
    }
    for (auto& slot : gNavColorTransSlots) {
        uintptr_t expected = 0;
        if (slot.compare_exchange_strong(expected, v, std::memory_order_release, std::memory_order_relaxed)) {
            return;
        }
    }
    // Overwrite oldest slot if all 8 somehow filled
    gNavColorTransSlots[0].store(v, std::memory_order_release);
}

inline void UnregisterColorTransSlot(void* ct) noexcept {
    if (!ct) return;
    const uintptr_t v = reinterpret_cast<uintptr_t>(ct);
    for (auto& slot : gNavColorTransSlots) {
        uintptr_t expected = v;
        slot.compare_exchange_strong(expected, 0, std::memory_order_release, std::memory_order_relaxed);
    }
}

inline bool IsNavigatorColorTrans(void* ct) noexcept {
    if (!ct) return false;
    const uintptr_t v = reinterpret_cast<uintptr_t>(ct);
    for (const auto& slot : gNavColorTransSlots) {
        if (slot.load(std::memory_order_acquire) == v) return true;
    }
    return false;
}

inline void RegisterDisplaySlot(void* disp) noexcept {
    if (!disp) return;
    const uintptr_t v = reinterpret_cast<uintptr_t>(disp);
    for (auto& slot : gNavDisplaySlots) {
        if (slot.load(std::memory_order_acquire) == v) return;
    }
    for (auto& slot : gNavDisplaySlots) {
        uintptr_t expected = 0;
        if (slot.compare_exchange_strong(expected, v, std::memory_order_release, std::memory_order_relaxed)) {
            return;
        }
    }
    gNavDisplaySlots[0].store(v, std::memory_order_release);
}

inline void UnregisterDisplaySlot(void* disp) noexcept {
    if (!disp) return;
    const uintptr_t v = reinterpret_cast<uintptr_t>(disp);
    for (auto& slot : gNavDisplaySlots) {
        uintptr_t expected = v;
        slot.compare_exchange_strong(expected, 0, std::memory_order_release, std::memory_order_relaxed);
    }
}

inline bool IsNavigatorDisplay(void* disp) noexcept {
    if (!disp) return false;
    const uintptr_t v = reinterpret_cast<uintptr_t>(disp);
    for (const auto& slot : gNavDisplaySlots) {
        if (slot.load(std::memory_order_acquire) == v) return true;
    }
    return false;
}

inline int64_t NowUs() noexcept {
    if (gQpcFreq.QuadPart <= 0) {
        QueryPerformanceFrequency(&gQpcFreq);
        if (gQpcFreq.QuadPart <= 0) return 0;
    }
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    const int64_t q = now.QuadPart;
    const int64_t f = gQpcFreq.QuadPart;
    return (q / f) * 1000000LL + ((q % f) * 1000000LL) / f;
}

inline void UpdateAtomicRenderFlags() noexcept {
    Config cfg{};
    PreviewSyncState st{};
    AcquireSRWLockShared(&gConfigLock);
    cfg = gConfig;
    st  = gSyncState;
    ReleaseSRWLockShared(&gConfigLock);

    gMainCanvasIcc.store(st.mainCanvasIcc, std::memory_order_release);
    gNavIccActive.store(st.navIccActive && !cfg.grayscalePreview, std::memory_order_release);
    gLiveFpsMode.store(ResolveEffectiveLiveRefreshFps(cfg), std::memory_order_release);
    const EffectiveRenderMode mode = ResolveRenderMode(cfg, st.navIccActive, st.mainCanvasIcc);
    gRunIcc.store(mode.runIccTransform, std::memory_order_release);
    gRunGrayscale.store(mode.runGrayscalePass, std::memory_order_release);
}

// Safely resolve Navigator's inner PWView*, CanvasDisplay, PWCanvasView, and PWColorTranslation*
inline bool ResolveNavCanvasObjects(
    void* navView,
    void*& outInnerView,
    NativeShared& outDisplay,
    NativeShared& outCanvasView,
    void*& outColorTrans) noexcept
{
    outInnerView = nullptr;
    outDisplay = NativeShared{};
    outCanvasView = NativeShared{};
    outColorTrans = nullptr;
    if (!navView || !gHost || !gBinding.present) return false;

    NativeShared innerRaw{};
    if (!ReadPtrSafe(reinterpret_cast<uintptr_t>(navView) + gBinding.offNavInnerView, &innerRaw, sizeof(innerRaw))) {
        return false;
    }
    NativeShared innerCopy{};
    if (!TryRetainShared(innerRaw, innerCopy)) return false;
    outInnerView = innerRaw.object;

    // GetCanvasDisplay consumes innerCopy
    RawFn<GetCanvasDisplayFn>(gBinding.rvaGetCanvasDisplay)(&outDisplay, &innerCopy);
    if (!outDisplay.object) return false;

    NativeShared dispCopy{};
    if (TryRetainShared(outDisplay, dispCopy)) {
        // GetPWCanvasView consumes dispCopy
        RawFn<GetPWCanvasViewFn>(gBinding.rvaGetPWCanvasView)(&outCanvasView, &dispCopy);
    }
    if (outCanvasView.object) {
        void* ct = nullptr;
        if (ReadPtrSafe(reinterpret_cast<uintptr_t>(outCanvasView.object) + gBinding.offCanvasColorTrans, &ct, sizeof(ct)) && ct) {
            outColorTrans = ct;
        }
    }
    return true;
}

inline void SafeInvalidatePwView(void* view) noexcept {
    if (!view || !gHost || !gBinding.rvaViewInvalidate) return;
    if (!NativeReadable(view, sizeof(void*))) return;
    void** vtbl = *reinterpret_cast<void***>(view);
    // PWView::Invalidate calls [vtbl + 0x370]; verify vtable spans that slot before calling.
    if (!vtbl || !NativeReadable(vtbl, 0x378) || !vtbl[0x370 / sizeof(void*)]) return;
    RawFn<ViewInvalidateFn>(gBinding.rvaViewInvalidate)(view);
}

// Push effective preview pipeline state onto a Navigator view & force immediate Navigator tile repaint.
inline void ApplyPreviewStateToNav(void* navView, bool forceRepaint) noexcept {
    if (!navView || !gHost || !gBinding.present || gShuttingDown.load(std::memory_order_acquire)) return;

    UpdateAtomicRenderFlags();
    Config cfg{};
    PreviewSyncState st{};
    AcquireSRWLockShared(&gConfigLock);
    cfg = gConfig;
    st  = gSyncState;
    ReleaseSRWLockShared(&gConfigLock);
    const EffectiveRenderMode mode = ResolveRenderMode(cfg, st.navIccActive, st.mainCanvasIcc);

    void* innerView = nullptr;
    NativeShared navDisplay{};
    NativeShared navCanvasView{};
    void* ct = nullptr;
    if (!ResolveNavCanvasObjects(navView, innerView, navDisplay, navCanvasView, ct)) {
        ReleaseShared(navCanvasView);
        ReleaseShared(navDisplay);
        return;
    }

    if (navDisplay.object) {
        RegisterDisplaySlot(navDisplay.object);
        std::lock_guard<std::mutex> lk(gNavMutex);
        for (auto& n : gNavs) {
            if (n.navView == navView) {
                if (n.navDisplay && n.navDisplay != navDisplay.object) {
                    UnregisterDisplaySlot(n.navDisplay);
                }
                n.navDisplay = navDisplay.object;
                break;
            }
        }
    }

    if (ct) {
        RegisterColorTransSlot(ct);
        std::lock_guard<std::mutex> lk(gNavMutex);
        for (auto& n : gNavs) {
            if (n.navView == navView) {
                if (n.colorTrans && n.colorTrans != ct) {
                    UnregisterColorTransSlot(n.colorTrans);
                }
                n.colorTrans = ct;
                break;
            }
        }
    }

    // Apply pipeline enable via CSP's CanvasDisplay::SetColorProfilePreviewEnabled first so the
    // model stays in sync, then explicitly enforce [PWCanvasView + offCanvasColorEnabled] = want!
    // CRITICAL for CSP 5.1/5.2: PWCanvasDisplay::OnPropertyChanged compares targetProfile vs
    // monitorProfile and immediately resets [PWCanvasView + 0x138] back to 0 on default sRGB
    // canvases, which silently disabled Grayscale (and default ICC) preview before our fix.
    auto setPrevFn = RawFn<DisplaySetColorPreviewFn>(gBinding.rvaDisplaySetColorProfilePreview);
    auto getPrevFn = RawFn<DisplayGetColorPreviewFn>(gBinding.rvaDisplayGetColorProfilePreview);

    int curEnabled = 0;
    {
        NativeShared copy{};
        if (TryRetainShared(navDisplay, copy)) {
            curEnabled = getPrevFn(&copy);
        }
    }
    const int want = mode.enablePipeline ? 1 : 0;
    if (curEnabled != want) {
        NativeShared copySet{};
        if (TryRetainShared(navDisplay, copySet)) {
            setPrevFn(&copySet, want);
        }
    }

    int32_t flagBefore = -1;
    int32_t flagAfter  = -1;
    if (navCanvasView.object) {
        auto* pEnabled = reinterpret_cast<volatile int32_t*>(
            Bytes(navCanvasView.object) + gBinding.offCanvasColorEnabled);
        if (NativeReadable(const_cast<int32_t*>(pEnabled), sizeof(int32_t))) {
            flagBefore = *pEnabled;
            *pEnabled  = want;
            flagAfter  = *pEnabled;
        }
        // When ICC preview is enabled on Navigator, mark PWCanvasView's color-profile dirty flag
        // (+0x78) so PWCanvasView::OnDraw pushes target/monitor profiles and prepares m_colorTrans.
        if (want && mode.runIccTransform && gBinding.offCanvasColorDirty) {
            auto* pDirty = reinterpret_cast<volatile int32_t*>(
                Bytes(navCanvasView.object) + gBinding.offCanvasColorDirty);
            if (NativeReadable(const_cast<int32_t*>(pDirty), sizeof(int32_t))) {
                *pDirty = 1;
            }
        }
        if ((curEnabled != want || flagBefore != want || forceRepaint) && gBinding.rvaCanvasViewFlushRenderCache) {
            RawFn<CanvasViewFlushRenderCacheFn>(gBinding.rvaCanvasViewFlushRenderCache)(navCanvasView.object);
        }
    }

    if (curEnabled != want || flagBefore != want || forceRepaint) {
        // Invalidate Navigator's inner PWCanvasDisplayView* (exact same call CSP makes at OnPropertyChanged + 0x2af091f).
        SafeInvalidatePwView(innerView ? innerView : navView);
        if (forceRepaint && gDiagApplyLogs.fetch_add(1, std::memory_order_relaxed) < 8) {
            char msg[256];
            sprintf_s(msg,
                "NavigatorPreview: apply want=%d (gray=%d icc=%d mainIcc=%d) cv=%p ct=%p flag138=%d->%d prepHits=%llu transHits=%llu",
                want, mode.runGrayscalePass ? 1 : 0, mode.runIccTransform ? 1 : 0, st.mainCanvasIcc ? 1 : 0,
                navCanvasView.object, ct, flagBefore, flagAfter,
                static_cast<unsigned long long>(gDiagPrepHits.load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(gDiagTransHits.load(std::memory_order_relaxed)));
            CspIdleLog(msg);
        }
    }

    ReleaseShared(navCanvasView);
    ReleaseShared(navDisplay);
}

inline void ApplyPreviewStateToAllNavs(bool forceRepaint) noexcept {
    std::vector<void*> views;
    std::vector<HWND> overlays;
    {
        std::lock_guard<std::mutex> lk(gNavMutex);
        for (const auto& n : gNavs) {
            if (n.navView) views.push_back(n.navView);
            if (n.overlayHwnd && IsWindow(n.overlayHwnd)) overlays.push_back(n.overlayHwnd);
        }
    }
    for (void* v : views) {
        ApplyPreviewStateToNav(v, forceRepaint);
    }
    for (HWND h : overlays) {
        InvalidateRect(h, nullptr, FALSE);
    }
}

// ============================================================================
// NativeSkin-themed Vertical 2-Button Toolbar Overlay
// ============================================================================
void PaintButtonGlyphGrayscale(HDC dc, const RectI& r, COLORREF fg, COLORREF bg, int dpi) noexcept {
    const int cx = (r.left + r.right) / 2;
    const int cy = (r.top + r.bottom) / 2;
    const int minDim = std::min(r.Width(), r.Height());
    const int rad = std::max(4, (minDim * 32) / 100);

    // Draw crisp split contrast circle: left half filled, right half outline (classic B&W icon)
    HPEN pen = CreatePen(PS_SOLID, std::max(1, ScaleDpi(1, dpi)), fg);
    HBRUSH hollow = static_cast<HBRUSH>(GetStockObject(NULL_BRUSH));
    HBRUSH fillBr = CreateSolidBrush(fg);
    HBRUSH bgBr   = CreateSolidBrush(bg);

    HGDIOBJ oldPen = SelectObject(dc, pen);
    HGDIOBJ oldBr  = SelectObject(dc, bgBr);
    Ellipse(dc, cx - rad, cy - rad, cx + rad + 1, cy + rad + 1);

    // Left semicircle filled with fg
    SelectObject(dc, fillBr);
    Chord(dc, cx - rad, cy - rad, cx + rad + 1, cy + rad + 1, cx, cy - rad, cx, cy + rad + 1);

    // Crisp outer ring
    SelectObject(dc, hollow);
    Ellipse(dc, cx - rad, cy - rad, cx + rad + 1, cy + rad + 1);

    SelectObject(dc, oldBr);
    SelectObject(dc, oldPen);
    DeleteObject(bgBr);
    DeleteObject(fillBr);
    DeleteObject(pen);
}

void PaintButtonGlyphColorProfile(HDC dc, const RectI& r, COLORREF fg, bool active, int dpi) noexcept {
    const int cx = (r.left + r.right) / 2;
    const int cy = (r.top + r.bottom) / 2;
    const int minDim = std::min(r.Width(), r.Height());
    const int dotR = std::max(2, (minDim * 18) / 100);
    const int off  = std::max(2, (minDim * 16) / 100);

    // Three overlapping CMY / ICC gamut circles in a crisp triangle (color-profile emblem)
    const COLORREF c1 = active ? RGB(115, 224, 255) : RGB(86, 178, 224); // Cyan
    const COLORREF c2 = active ? RGB(255, 132, 188) : RGB(214, 96, 152); // Magenta
    const COLORREF c3 = active ? RGB(255, 226, 112) : RGB(224, 186, 72); // Yellow

    struct Dot { int dx; int dy; COLORREF col; };
    const Dot dots[3] = {
        { 0,   -off,      c1 },
        { -off, off - 1,  c2 },
        {  off, off - 1,  c3 },
    };

    HPEN borderPen = CreatePen(PS_SOLID, std::max(1, ScaleDpi(1, dpi)), BlendColor(fg, RGB(0, 0, 0), 35, 100));
    HGDIOBJ oldPen = SelectObject(dc, borderPen);
    for (const auto& d : dots) {
        HBRUSH br = CreateSolidBrush(d.col);
        HGDIOBJ oldBr = SelectObject(dc, br);
        Ellipse(dc, cx + d.dx - dotR, cy + d.dy - dotR, cx + d.dx + dotR + 1, cy + d.dy + dotR + 1);
        SelectObject(dc, oldBr);
        DeleteObject(br);
    }
    SelectObject(dc, oldPen);
    DeleteObject(borderPen);
}

void PaintOverlay(HWND hwnd, const TrackedNav& nav) noexcept {
    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(hwnd, &ps);
    if (!hdc) return;

    RECT rc{};
    GetClientRect(hwnd, &rc);
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) {
        EndPaint(hwnd, &ps);
        return;
    }

    HDC memDc = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ oldBmp = SelectObject(memDc, bmp);

    // Match CSP NativeSkin toolbar surface & text colors
    NativeSkin::Color cPanel{}, cText{}, cBorder{};
    const bool hasPanel  = NativeSkin::Palette(6, cPanel);
    const bool hasText   = NativeSkin::Palette(7, cText);
    const bool hasBorder = NativeSkin::Palette(51, cBorder);

    const COLORREF bgCol     = hasPanel  ? NativeSkin::ToRGB(cPanel)  : RGB(48, 48, 48);
    const COLORREF textCol   = hasText   ? NativeSkin::ToRGB(cText)   : RGB(220, 220, 220);
    const COLORREF borderCol = hasBorder ? NativeSkin::ToRGB(cBorder) : RGB(86, 86, 86);
    const bool isDark        = Luminance(bgCol) < 128;

    const COLORREF hoverBg    = isDark ? BlendColor(bgCol, RGB(255, 255, 255), 14, 100)
                                       : BlendColor(bgCol, RGB(0, 0, 0), 10, 100);
    const COLORREF activeBg   = isDark ? RGB(56, 106, 178) : RGB(70, 132, 214);
    const COLORREF activeHov  = isDark ? RGB(68, 122, 198) : RGB(84, 146, 228);
    const COLORREF activeBdr  = isDark ? RGB(108, 166, 240) : RGB(44, 102, 186);
    const COLORREF sepCol     = BlendColor(bgCol, borderCol, 55, 100);

    HBRUSH bgBrush = CreateSolidBrush(bgCol);
    FillRect(memDc, &rc, bgBrush);
    DeleteObject(bgBrush);

    // Right vertical separator dividing our 2-button column from CSP's native command rows
    HPEN sepPen = CreatePen(PS_SOLID, 1, sepCol);
    HGDIOBJ oldPen = SelectObject(memDc, sepPen);
    MoveToEx(memDc, w - 1, 2, nullptr);
    LineTo(memDc, w - 1, h - 2);
    SelectObject(memDc, oldPen);
    DeleteObject(sepPen);

    Config cfg{};
    AcquireSRWLockShared(&gConfigLock);
    cfg = gConfig;
    ReleaseSRWLockShared(&gConfigLock);

    auto drawBtn = [&](ButtonId id, const RectI& br, bool isOn) {
        if (br.IsEmpty()) return;
        const bool isHover   = (nav.hoverBtn == id);
        const bool isPressed = (nav.pressedBtn == id);

        COLORREF fill = bgCol;
        COLORREF bdr  = bgCol;
        if (isOn) {
            fill = isPressed ? BlendColor(activeBg, RGB(0, 0, 0), 14, 100)
                             : (isHover ? activeHov : activeBg);
            bdr  = activeBdr;
        } else if (isPressed) {
            fill = BlendColor(bgCol, isDark ? RGB(0, 0, 0) : RGB(0, 0, 0), 18, 100);
            bdr  = borderCol;
        } else if (isHover) {
            fill = hoverBg;
            bdr  = BlendColor(bgCol, borderCol, 70, 100);
        }

        const int rad = std::max(2, ScaleDpi(3, nav.dpi));
        HBRUSH fBr = CreateSolidBrush(fill);
        HPEN   bPn = CreatePen(PS_SOLID, 1, bdr);
        HGDIOBJ op = SelectObject(memDc, bPn);
        HGDIOBJ ob = SelectObject(memDc, fBr);
        RoundRect(memDc, br.left, br.top, br.right, br.bottom, rad, rad);
        SelectObject(memDc, ob);
        SelectObject(memDc, op);
        DeleteObject(fBr);
        DeleteObject(bPn);

        const COLORREF glyphFg = isOn ? RGB(248, 248, 248) : textCol;
        if (id == ButtonId::Grayscale) {
            PaintButtonGlyphGrayscale(memDc, br, glyphFg, fill, nav.dpi);
        } else {
            PaintButtonGlyphColorProfile(memDc, br, glyphFg, isOn, nav.dpi);
        }
    };

    drawBtn(ButtonId::Grayscale,    nav.layout.btnGrayscale,    cfg.grayscalePreview);
    drawBtn(ButtonId::ColorProfile, nav.layout.btnColorProfile, gNavIccActive.load(std::memory_order_acquire));

    BitBlt(hdc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
    SelectObject(memDc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(memDc);
    EndPaint(hwnd, &ps);
}

void UpdateTooltipRegions(TrackedNav& nav) noexcept {
    if (!nav.overlayHwnd || !IsWindow(nav.overlayHwnd)) return;
    if (!nav.tooltipHwnd || !IsWindow(nav.tooltipHwnd)) {
        INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_WIN95_CLASSES};
        InitCommonControlsEx(&icc);
        nav.tooltipHwnd = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TRANSPARENT,
            TOOLTIPS_CLASSW, nullptr,
            WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
            CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
            nav.overlayHwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (nav.tooltipHwnd) {
            SendMessageW(nav.tooltipHwnd, TTM_SETMAXTIPWIDTH, 0, 260);
            SendMessageW(nav.tooltipHwnd, TTM_SETDELAYTIME, TTDT_INITIAL, 350);
        }
    }
    if (!nav.tooltipHwnd) return;

    auto setTool = [&](UINT_PTR id, const RectI& r, const wchar_t* text) {
        TTTOOLINFOW ti{};
        ti.cbSize = sizeof(ti);
        ti.uFlags = TTF_SUBCLASS;
        ti.hwnd   = nav.overlayHwnd;
        ti.uId    = id;
        ti.rect   = RECT{r.left, r.top, r.right, r.bottom};
        ti.lpszText = const_cast<wchar_t*>(text);
        if (!SendMessageW(nav.tooltipHwnd, TTM_NEWTOOLRECTW, 0, reinterpret_cast<LPARAM>(&ti))) {
            SendMessageW(nav.tooltipHwnd, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
        } else {
            SendMessageW(nav.tooltipHwnd, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&ti));
        }
    };

    setTool(1, nav.layout.btnGrayscale,
            CspPlus::UiLanguage::Pick(L"黑白预览（仅导航器；开启时自动关闭颜色配置预览）",
                                      L"Grayscale Preview (Navigator only; disables Color Profile preview)"));
    setTool(2, nav.layout.btnColorProfile,
            CspPlus::UiLanguage::Pick(L"颜色配置预览（仅导航器；开启时自动关闭黑白预览）",
                                      L"Color Profile Preview (Navigator only; disables Grayscale preview)"));
}

void SyncNavOverlayGeometry(TrackedNav& nav) noexcept;

LRESULT CALLBACK OverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        TrackedNav copy{};
        {
            std::lock_guard<std::mutex> lk(gNavMutex);
            for (const auto& n : gNavs) {
                if (n.overlayHwnd == hwnd) { copy = n; break; }
            }
        }
        PaintOverlay(hwnd, copy);
        return 0;
    }
    case WM_MOUSEMOVE: {
        const int x = GET_X_LPARAM(lParam);
        const int y = GET_Y_LPARAM(lParam);
        bool changed = false;
        bool needTrack = false;
        {
            std::lock_guard<std::mutex> lk(gNavMutex);
            for (auto& n : gNavs) {
                if (n.overlayHwnd == hwnd) {
                    const ButtonId hit = HitTestButtons(n.layout, x, y);
                    if (hit != n.hoverBtn) {
                        n.hoverBtn = hit;
                        changed = true;
                    }
                    if (!n.mouseTracking) {
                        n.mouseTracking = true;
                        needTrack = true;
                    }
                    break;
                }
            }
        }
        if (needTrack) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
        }
        if (changed) InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSELEAVE: {
        bool changed = false;
        {
            std::lock_guard<std::mutex> lk(gNavMutex);
            for (auto& n : gNavs) {
                if (n.overlayHwnd == hwnd) {
                    n.mouseTracking = false;
                    if (n.hoverBtn != ButtonId::None || n.pressedBtn != ButtonId::None) {
                        n.hoverBtn = ButtonId::None;
                        n.pressedBtn = ButtonId::None;
                        changed = true;
                    }
                    break;
                }
            }
        }
        if (changed) InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        const int x = GET_X_LPARAM(lParam);
        const int y = GET_Y_LPARAM(lParam);
        {
            std::lock_guard<std::mutex> lk(gNavMutex);
            for (auto& n : gNavs) {
                if (n.overlayHwnd == hwnd) {
                    n.pressedBtn = HitTestButtons(n.layout, x, y);
                    break;
                }
            }
        }
        SetCapture(hwnd);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_LBUTTONUP: {
        const int x = GET_X_LPARAM(lParam);
        const int y = GET_Y_LPARAM(lParam);
        ButtonId clicked = ButtonId::None;
        {
            std::lock_guard<std::mutex> lk(gNavMutex);
            for (auto& n : gNavs) {
                if (n.overlayHwnd == hwnd) {
                    const ButtonId hit = HitTestButtons(n.layout, x, y);
                    if (hit != ButtonId::None && hit == n.pressedBtn) {
                        clicked = hit;
                    }
                    n.pressedBtn = ButtonId::None;
                    break;
                }
            }
        }
        if (GetCapture() == hwnd) ReleaseCapture();
        if (clicked == ButtonId::Grayscale) {
            Config cfg = GetConfig();
            SetGrayscalePreview(!cfg.grayscalePreview);
        } else if (clicked == ButtonId::ColorProfile) {
            const bool curIcc = gNavIccActive.load(std::memory_order_acquire);
            SetColorProfilePreview(!curIcc);
        } else {
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_TIMER: {
        if (wParam == kSyncTimerId) {
            void* navView = nullptr;
            {
                std::lock_guard<std::mutex> lk(gNavMutex);
                for (auto& n : gNavs) {
                    if (n.overlayHwnd == hwnd) {
                        navView = n.navView;
                        break;
                    }
                }
            }
            if (navView && !gShuttingDown.load(std::memory_order_acquire)) {
                std::lock_guard<std::mutex> lk(gNavMutex);
                for (auto& n : gNavs) {
                    if (n.overlayHwnd == hwnd) {
                        SyncNavOverlayGeometry(n);
                        break;
                    }
                }
            }
            return 0;
        }
        break;
    }
    case WM_SETCURSOR:
        SetCursor(LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)));
        return TRUE;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

inline void EnsureOverlayClassRegistered() noexcept {
    if (gOverlayClassRegistered) return;
    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc   = OverlayWndProc;
    wc.hInstance     = GetModuleHandleW(nullptr);
    wc.hCursor       = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.lpszClassName = kOverlayClassName;
    if (RegisterClassExW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
        gOverlayClassRegistered = true;
    }
}

void DestroyNavOverlay(TrackedNav& nav) noexcept {
    if (nav.tooltipHwnd && IsWindow(nav.tooltipHwnd)) {
        DestroyWindow(nav.tooltipHwnd);
    }
    nav.tooltipHwnd = nullptr;
    if (nav.overlayHwnd && IsWindow(nav.overlayHwnd)) {
        KillTimer(nav.overlayHwnd, kSyncTimerId);
        DestroyWindow(nav.overlayHwnd);
    }
    nav.overlayHwnd = nullptr;
}

// Called with gNavMutex held, on host UI thread!
void SyncNavOverlayGeometry(TrackedNav& nav) noexcept {
    if (!nav.navView || !gHost || !gBinding.present) return;

    void* tb = nullptr;
    ReadPtrSafe(reinterpret_cast<uintptr_t>(nav.navView) + gBinding.offNavToolBar, &tb, sizeof(tb));
    nav.toolBar = tb;
    if (!tb || !NativeReadable(tb, 0x260)) {
        if (nav.overlayHwnd && IsWindow(nav.overlayHwnd)) ShowWindow(nav.overlayHwnd, SW_HIDE);
        return;
    }

    Config cfg{};
    AcquireSRWLockShared(&gConfigLock);
    cfg = gConfig;
    ReleaseSRWLockShared(&gConfigLock);

    auto isVisFn   = RawFn<ViewIsVisibleFn>(gBinding.rvaViewIsVisible);
    auto getRectFn = RawFn<ViewGetRectFn>(gBinding.rvaViewGetRect);
    auto getWinFn  = RawFn<ViewGetWindowFn>(gBinding.rvaViewGetWindow);
    auto toScrFn   = RawFn<ViewConvertRectToScreenFn>(gBinding.rvaViewConvertRectToScreen);

    const bool navVis = isVisFn(nav.navView) != 0;
    const bool tbVis  = navVis && (isVisFn(tb) != 0);

    NativeShared winSp{};
    getWinFn(tb, &winSp);
    HWND hostHwnd = ExtractHostHwndFromPwWindowObj(winSp.object);
    ReleaseShared(winSp);

    if (!hostHwnd || !IsWindow(hostHwnd) || !IsWindowVisible(hostHwnd) || !tbVis || !cfg.enabled) {
        if (nav.overlayHwnd && IsWindow(nav.overlayHwnd)) ShowWindow(nav.overlayHwnd, SW_HIDE);
        return;
    }

    RECT tbLocal{};
    getRectFn(tb, &tbLocal);
    const int tbW = tbLocal.right - tbLocal.left;
    const int tbH = tbLocal.bottom - tbLocal.top;

    // Convert toolbar local rect {0, 0, tbW, tbH} to screen coordinates, then to hostHwnd client coords
    RECT zeroLocal{0, 0, tbW, tbH};
    RECT scrRect{};
    if (!toScrFn(tb, &scrRect, &zeroLocal) || scrRect.right <= scrRect.left || scrRect.bottom <= scrRect.top) {
        if (nav.overlayHwnd && IsWindow(nav.overlayHwnd)) ShowWindow(nav.overlayHwnd, SW_HIDE);
        return;
    }

    POINT tl{scrRect.left, scrRect.top};
    POINT br{scrRect.right, scrRect.bottom};
    ScreenToClient(hostHwnd, &tl);
    ScreenToClient(hostHwnd, &br);
    const int hostW = br.x - tl.x;
    const int hostH = br.y - tl.y;

    void* row2 = nullptr;
    ReadPtrSafe(reinterpret_cast<uintptr_t>(tb) + gBinding.offTbRow2, &row2, sizeof(row2));
    const bool row2Vis = row2 && NativeReadable(row2, 0x40) && (isVisFn(row2) != 0);

    const int dpi = QueryWindowDpi(hostHwnd);
    nav.dpi = dpi;
    const ToolbarLayout lay = ComputeToolbarLayout(hostW, hostH, dpi, cfg.enabled, tbVis, row2Vis);
    nav.layout = lay;

    if (!lay.visible) {
        if (nav.overlayHwnd && IsWindow(nav.overlayHwnd)) ShowWindow(nav.overlayHwnd, SW_HIDE);
        return;
    }

    // Re-create child window if palette was docked/undocked into a different host HWND
    if (nav.overlayHwnd && IsWindow(nav.overlayHwnd) && nav.hostHwnd != hostHwnd) {
        DestroyNavOverlay(nav);
    }
    nav.hostHwnd = hostHwnd;

    if (!nav.overlayHwnd || !IsWindow(nav.overlayHwnd)) {
        EnsureOverlayClassRegistered();
        nav.overlayHwnd = CreateWindowExW(
            0, kOverlayClassName, L"",
            WS_CHILD | WS_CLIPSIBLINGS,
            tl.x + lay.overlayRect.left, tl.y + lay.overlayRect.top,
            lay.overlayRect.Width(), lay.overlayRect.Height(),
            hostHwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (nav.overlayHwnd) {
            SetTimer(nav.overlayHwnd, kSyncTimerId, kSyncTimerMs, nullptr);
        }
    }

    if (nav.overlayHwnd && IsWindow(nav.overlayHwnd)) {
        const RECT wantRc{
            tl.x + lay.overlayRect.left,
            tl.y + lay.overlayRect.top,
            tl.x + lay.overlayRect.right,
            tl.y + lay.overlayRect.bottom
        };
        if (!EqualRect(&wantRc, &nav.lastOverlayRc) || !IsWindowVisible(nav.overlayHwnd)) {
            nav.lastOverlayRc = wantRc;
            SetWindowPos(nav.overlayHwnd, HWND_TOP,
                         wantRc.left, wantRc.top,
                         wantRc.right - wantRc.left, wantRc.bottom - wantRc.top,
                         SWP_NOACTIVATE | SWP_SHOWWINDOW);
            UpdateTooltipRegions(nav);
            InvalidateRect(nav.overlayHwnd, nullptr, FALSE);
        }
    }
}

// Shift CSP's native URCanvasNavigatorToolBar row1 & row2 right by colW so there is zero overlap!
void ShiftNavigatorToolBarRows(void* navView) noexcept {
    if (!navView || !gHost || !gBinding.present) return;
    Config cfg{};
    AcquireSRWLockShared(&gConfigLock);
    cfg = gConfig;
    ReleaseSRWLockShared(&gConfigLock);
    if (!cfg.enabled) return;

    void* tb = nullptr;
    if (!ReadPtrSafe(reinterpret_cast<uintptr_t>(navView) + gBinding.offNavToolBar, &tb, sizeof(tb)) || !tb ||
        !NativeReadable(tb, 0x260)) {
        return;
    }

    auto isVisFn   = RawFn<ViewIsVisibleFn>(gBinding.rvaViewIsVisible);
    auto getRectFn = RawFn<ViewGetRectFn>(gBinding.rvaViewGetRect);
    auto getWinFn  = RawFn<ViewGetWindowFn>(gBinding.rvaViewGetWindow);

    if (!isVisFn(tb)) return;

    RECT tbLocal{};
    getRectFn(tb, &tbLocal);
    const int tbW = tbLocal.right - tbLocal.left;
    const int tbH = tbLocal.bottom - tbLocal.top;

    int dpi = 96;
    NativeShared winSp{};
    getWinFn(tb, &winSp);
    if (HWND hostHwnd = ExtractHostHwndFromPwWindowObj(winSp.object)) {
        dpi = QueryWindowDpi(hostHwnd);
    }
    ReleaseShared(winSp);

    void* row1 = nullptr;
    void* row2 = nullptr;
    ReadPtrSafe(reinterpret_cast<uintptr_t>(tb) + gBinding.offTbRow1, &row1, sizeof(row1));
    ReadPtrSafe(reinterpret_cast<uintptr_t>(tb) + gBinding.offTbRow2, &row2, sizeof(row2));
    const bool row2Vis = row2 && NativeReadable(row2, 0x40) && (isVisFn(row2) != 0);

    const ToolbarLayout lay = ComputeToolbarLayout(tbW, tbH, dpi, cfg.enabled, true, row2Vis);
    if (!lay.visible) return;

    auto callSetRect = [](void* view, const RectI& r) noexcept {
        if (!view || !NativeReadable(view, sizeof(void*))) return;
        auto** vtbl = *reinterpret_cast<void***>(view);
        if (!vtbl || !NativeReadable(vtbl, 0x48) || !vtbl[8]) return;
        RECT rc{r.left, r.top, r.right, r.bottom};
        reinterpret_cast<ViewSetRectVirtFn>(vtbl[8])(view, &rc);
    };

    if (row1 && !lay.nativeRow1.IsEmpty()) {
        callSetRect(row1, lay.nativeRow1);
    }
    if (row2Vis && row2 && !lay.nativeRow2.IsEmpty()) {
        callSetRect(row2, lay.nativeRow2);
    }
}

bool EnsureTrackedNav(void* navView) noexcept {
    if (!navView) return false;
    std::lock_guard<std::mutex> lk(gNavMutex);
    for (const auto& n : gNavs) {
        if (n.navView == navView) return false;
    }
    TrackedNav entry{};
    entry.navView = navView;
    gNavs.push_back(entry);
    return true;
}

// ============================================================================
// Live Refresh Engine (Mid-stroke Navigator real-time updates: 15/30/60/90/120/Realtime)
// ============================================================================

void FlushDirtyRectToAllNavs(const RectI& canvasRect) noexcept {
    if (canvasRect.IsEmpty() || !gHost || !gBinding.present || !gOrigDisplayInvalidateRect) return;
    if (gShuttingDown.load(std::memory_order_acquire)) return;

    std::vector<void*> views;
    {
        std::lock_guard<std::mutex> lk(gNavMutex);
        views.reserve(gNavs.size());
        for (const auto& n : gNavs) {
            if (n.navView) views.push_back(n.navView);
        }
    }
    if (views.empty()) return;

    auto isVisFn   = RawFn<ViewIsVisibleFn>(gBinding.rvaViewIsVisible);
    auto getWinFn  = RawFn<ViewGetWindowFn>(gBinding.rvaViewGetWindow);

    const RECT rc{canvasRect.left, canvasRect.top, canvasRect.right, canvasRect.bottom};
    for (void* navView : views) {
        if (!navView || !NativeReadable(navView, 0x260)) continue;
        if (!isVisFn(navView)) continue;

        void* innerView = nullptr;
        NativeShared navDisplay{};
        NativeShared navCanvasView{};
        void* ct = nullptr;
        if (!ResolveNavCanvasObjects(navView, innerView, navDisplay, navCanvasView, ct) ||
            !navDisplay.object || !innerView) {
            ReleaseShared(navCanvasView);
            ReleaseShared(navDisplay);
            continue;
        }
        RegisterDisplaySlot(navDisplay.object);

        NativeShared dispCopy{};
        if (TryRetainShared(navDisplay, dispCopy)) {
            struct ReentryGuard {
                ReentryGuard() noexcept { tInNavLiveRefresh = true; }
                ~ReentryGuard() noexcept { tInNavLiveRefresh = false; }
            } guard;
            // Consumes dispCopy; converts canvasRect -> Navigator view coords, invalidates ONLY
            // the dirty tiles in Navigator's render cache (preserving Grayscale/ICC hooks!),
            // and marks the dirty rect on Navigator's HWND.
            gOrigDisplayInvalidateRect(&dispCopy, &rc);
        }

        // Flush pending WM_PAINT on Navigator's host HWND right at top-level message dispatch
        // so high-polling-rate pen input (200-500 Hz) never starves Navigator repaints.
        NativeShared winSp{};
        getWinFn(innerView, &winSp);
        HWND hostHwnd = ExtractHostHwndFromPwWindowObj(winSp.object);
        ReleaseShared(winSp);
        if (hostHwnd && IsWindow(hostHwnd) && IsWindowVisible(hostHwnd) &&
            GetUpdateRect(hostHwnd, nullptr, FALSE) != FALSE) {
            UpdateWindow(hostHwnd);
        }

        ReleaseShared(navCanvasView);
        ReleaseShared(navDisplay);
    }
}

LRESULT CALLBACK LiveMsgWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_APP_NAV_LIVE_FLUSH) {
        gFlushMsgPosted.store(false, std::memory_order_release);
        RectI flushRect{};
        bool hasRect = false;
        {
            std::lock_guard<std::mutex> lk(gLiveMutex);
            if (gReadyHasRect) {
                flushRect = gReadyFlushRect;
                gReadyHasRect = false;
                gReadyFlushRect = RectI{};
                hasRect = true;
            }
        }
        if (hasRect &&
            !gShuttingDown.load(std::memory_order_acquire) &&
            nativeCallbacksActive.load(std::memory_order_acquire) &&
            gLiveFpsMode.load(std::memory_order_acquire) != LiveRefreshFps::Off) {
            FlushDirtyRectToAllNavs(flushRect);
        }
        return 0;
    }
    if (msg == WM_APP_NAV_ARM_TIMER) {
        const UINT delayMs = static_cast<UINT>((std::clamp)(static_cast<uintptr_t>(wParam), uintptr_t{1}, uintptr_t{1000}));
        SetTimer(hwnd, kLiveFlushTimerId, delayMs, nullptr);
        return 0;
    }
    if (msg == WM_TIMER && wParam == kLiveFlushTimerId) {
        KillTimer(hwnd, kLiveFlushTimerId);
        const LiveRefreshFps mode = gLiveFpsMode.load(std::memory_order_acquire);
        if (gShuttingDown.load(std::memory_order_acquire) ||
            !nativeCallbacksActive.load(std::memory_order_acquire) ||
            mode == LiveRefreshFps::Off) {
            return 0;
        }
        LiveRefreshAction act{};
        {
            std::lock_guard<std::mutex> lk(gLiveMutex);
            act = gLivePacer.OnTimerTick(mode, NowUs());
        }
        if (act.flushNow) {
            FlushDirtyRectToAllNavs(act.flushRect);
        } else if (act.armTimer) {
            SetTimer(hwnd, kLiveFlushTimerId, act.timerDelayMs, nullptr);
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void EnsureLiveMsgWindowOnUiThread() noexcept {
    if (gShuttingDown.load(std::memory_order_acquire)) return;
    HWND cur = gLiveMsgHwnd.load(std::memory_order_acquire);
    if (cur && IsWindow(cur)) return;
    const DWORD uiTid = gUiThreadId.load(std::memory_order_acquire);
    if (uiTid != 0 && GetCurrentThreadId() != uiTid) return;

    if (!gLiveMsgClassRegistered) {
        WNDCLASSEXW wc{};
        wc.cbSize        = sizeof(wc);
        wc.lpfnWndProc   = LiveMsgWndProc;
        wc.hInstance     = GetModuleHandleW(nullptr);
        wc.lpszClassName = kLiveMsgClassName;
        if (RegisterClassExW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
            gLiveMsgClassRegistered = true;
        }
    }
    if (!gLiveMsgClassRegistered) return;

    HWND h = CreateWindowExW(
        0, kLiveMsgClassName, L"", 0, 0, 0, 0, 0,
        HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (h) {
        gLiveMsgHwnd.store(h, std::memory_order_release);
    }
}

void DestroyLiveMsgWindow() noexcept {
    HWND h = gLiveMsgHwnd.exchange(nullptr, std::memory_order_acq_rel);
    if (h && IsWindow(h)) {
        KillTimer(h, kLiveFlushTimerId);
        DestroyWindow(h);
    }
}

inline bool CaptureMainCanvasDirty(NativeShared* displaySp, const RECT* canvasRect, void*& outDispObj, RECT& outRc) noexcept {
    outDispObj = nullptr;
    if (tInNavLiveRefresh) return false;
    if (!nativeCallbacksActive.load(std::memory_order_acquire) ||
        gShuttingDown.load(std::memory_order_acquire)) {
        return false;
    }
    if (gLiveFpsMode.load(std::memory_order_acquire) == LiveRefreshFps::Off) return false;
    if (!displaySp || !canvasRect) return false;
    if (!NativeReadable(displaySp, sizeof(void*)) || !NativeReadable(canvasRect, sizeof(RECT))) return false;

    void* dispObj = displaySp->object;
    if (!dispObj) return false;
    if (IsNavigatorDisplay(dispObj)) {
        // CSP natively invalidated Navigator (e.g. stroke commit); drop stale pending trailing rect.
        std::lock_guard<std::mutex> lk(gLiveMutex);
        gLivePacer.OnNativeNavInvalidated();
        return false;
    }
    const uintptr_t activeMain = gActiveMainDisplay.load(std::memory_order_acquire);
    if (activeMain != 0 && activeMain != reinterpret_cast<uintptr_t>(dispObj)) {
        return false;
    }
    RECT rc = *canvasRect;
    if (rc.right <= rc.left || rc.bottom <= rc.top) return false;
    outDispObj = dispObj;
    outRc = rc;
    return true;
}

void OnMainCanvasDirtyRect(const RECT& canvasRect) noexcept {
    const LiveRefreshFps mode = gLiveFpsMode.load(std::memory_order_acquire);
    if (mode == LiveRefreshFps::Off || gShuttingDown.load(std::memory_order_acquire)) return;

    const DWORD uiTid = gUiThreadId.load(std::memory_order_acquire);
    if (uiTid == 0 || GetCurrentThreadId() == uiTid) {
        EnsureLiveMsgWindowOnUiThread();
    }
    HWND msgHwnd = gLiveMsgHwnd.load(std::memory_order_acquire);
    if (!msgHwnd || !IsWindow(msgHwnd)) return;

    const RectI r{canvasRect.left, canvasRect.top, canvasRect.right, canvasRect.bottom};
    LiveRefreshAction act{};
    bool shouldPostFlush = false;
    {
        std::lock_guard<std::mutex> lk(gLiveMutex);
        act = gLivePacer.OnDirtyRect(mode, r, NowUs());
        if (act.flushNow) {
            gReadyFlushRect = gReadyHasRect ? UnionRectI(gReadyFlushRect, act.flushRect) : act.flushRect;
            gReadyHasRect = true;
            shouldPostFlush = true;
        }
    }

    if (shouldPostFlush) {
        if (!gFlushMsgPosted.exchange(true, std::memory_order_acq_rel)) {
            if (!PostMessageW(msgHwnd, WM_APP_NAV_LIVE_FLUSH, 0, 0)) {
                gFlushMsgPosted.store(false, std::memory_order_release);
            }
        }
    } else if (act.armTimer) {
        if (uiTid != 0 && GetCurrentThreadId() == uiTid) {
            SetTimer(msgHwnd, kLiveFlushTimerId, act.timerDelayMs, nullptr);
        } else {
            PostMessageW(msgHwnd, WM_APP_NAV_ARM_TIMER, static_cast<WPARAM>(act.timerDelayMs), 0);
        }
    }
}

void HookDisplayInvalidateRect(NativeShared* displaySp, const RECT* canvasRect) {
    void* dispObj = nullptr;
    RECT rc{};
    const bool capture = CaptureMainCanvasDirty(displaySp, canvasRect, dispObj, rc);
    if (gOrigDisplayInvalidateRect) {
        gOrigDisplayInvalidateRect(displaySp, canvasRect);
    }
    if (capture) {
        OnMainCanvasDirtyRect(rc);
    }
}

void HookDisplayInvalidateRectDelayed(NativeShared* displaySp, const RECT* canvasRect, const void* delay) {
    void* dispObj = nullptr;
    RECT rc{};
    const bool capture = CaptureMainCanvasDirty(displaySp, canvasRect, dispObj, rc);
    if (gOrigDisplayInvalidateRectDel) {
        gOrigDisplayInvalidateRectDel(displaySp, canvasRect, delay);
    }
    if (capture) {
        OnMainCanvasDirtyRect(rc);
    }
}

void HookDisplayInvalidateRectDelayedDefault(NativeShared* displaySp, const RECT* canvasRect) {
    void* dispObj = nullptr;
    RECT rc{};
    const bool capture = CaptureMainCanvasDirty(displaySp, canvasRect, dispObj, rc);
    if (gOrigDisplayInvalidateRectDef) {
        gOrigDisplayInvalidateRectDef(displaySp, canvasRect);
    }
    if (capture) {
        OnMainCanvasDirtyRect(rc);
    }
}

// ============================================================================
// Native Navigator Palette ≡ Submenu ("实时显示" -> 无/15/30/60/90/120/实时)
// ============================================================================

constexpr char kNavLiveCmdGuid[] = "742DEA58-ED6B-4402-BC11-20DFC6D08040";
constexpr const char* kNavLiveCmdNames[kLiveRefreshOptionCount] = {
    "cspplusnavliverefresh_off",
    "cspplusnavliverefresh_15",
    "cspplusnavliverefresh_30",
    "cspplusnavliverefresh_60",
    "cspplusnavliverefresh_90",
    "cspplusnavliverefresh_120",
    "cspplusnavliverefresh_realtime",
};

bool EnsureNavLiveMenuCommands(const ScrollbarHideModule::PaletteMenuBuilderApi* api) noexcept {
    if (!api || !api->registerCommand) return false;
    if (gNavLiveSubmenuParentId.load(std::memory_order_acquire) == 0) {
        const uint32_t parentId = api->registerCommand(kNavLiveCmdGuid, "cspplusnavliverefreshparent");
        if (!parentId) return false;
        gNavLiveSubmenuParentId.store(parentId, std::memory_order_release);
    }
    for (size_t i = 0; i < kLiveRefreshOptionCount; ++i) {
        if (gNavLiveCmdIds[i].load(std::memory_order_acquire) == 0) {
            const uint32_t id = api->registerCommand(kNavLiveCmdGuid, kNavLiveCmdNames[i]);
            if (!id) return false;
            gNavLiveCmdIds[i].store(id, std::memory_order_release);
        }
    }
    return true;
}

bool IsActiveViewNavigatorPalette(void* activeView, const ScrollbarHideModule::PaletteMenuBuilderApi* api) noexcept {
    if (!activeView || !api || !api->containsViewInSubtree) return false;
    std::vector<void*> navViews;
    {
        std::lock_guard<std::mutex> lk(gNavMutex);
        navViews.reserve(gNavs.size());
        for (const auto& n : gNavs) {
            if (n.navView) navViews.push_back(n.navView);
        }
    }
    for (void* nv : navViews) {
        if (activeView == nv || api->containsViewInSubtree(activeView, nv)) {
            return true;
        }
    }
    return false;
}

void OnNavPaletteQueryMenu(void* /*booth*/, void* activeView, void* menu, const ScrollbarHideModule::PaletteMenuBuilderApi* api) {
    if (!gHooksInstalled.load(std::memory_order_acquire) ||
        gShuttingDown.load(std::memory_order_acquire) ||
        !Enabled() ||
        !activeView || !menu || !api || !api->addSubmenu) {
        return;
    }
    if (!IsActiveViewNavigatorPalette(activeView, api)) return;
    if (!EnsureNavLiveMenuCommands(api)) return;

    const bool isEn = CspPlus::UiLanguage::IsEnglish();
    ScrollbarHideModule::PaletteMenuSubItemSpec specs[kLiveRefreshOptionCount]{};
    for (size_t i = 0; i < kLiveRefreshOptionCount; ++i) {
        specs[i].label = LiveRefreshMenuLabelForLang(kLiveRefreshOptions[i], isEn);
        specs[i].cmdId = gNavLiveCmdIds[i].load(std::memory_order_acquire);
    }
    const uint32_t parentId = gNavLiveSubmenuParentId.load(std::memory_order_acquire);
    const bool prependSep = !ScrollbarHideModule::Active();
    api->addSubmenu(menu, isEn ? L"Live Refresh" : L"实时显示", parentId, specs, kLiveRefreshOptionCount, prependSep);
}

bool OnNavPaletteCommandQuery(void* /*booth*/, void* /*activeView*/, uint32_t cmdId, bool* outEnabled, bool* outChecked) {
    if (!cmdId || !outEnabled || !outChecked) return false;
    const uint32_t parentId = gNavLiveSubmenuParentId.load(std::memory_order_acquire);
    if (parentId != 0 && cmdId == parentId) {
        *outEnabled = true;
        *outChecked = false;
        return true;
    }
    const LiveRefreshFps cur = gLiveFpsMode.load(std::memory_order_acquire);
    for (size_t i = 0; i < kLiveRefreshOptionCount; ++i) {
        if (gNavLiveCmdIds[i].load(std::memory_order_acquire) == cmdId) {
            *outEnabled = true;
            *outChecked = (cur == kLiveRefreshOptions[i]);
            return true;
        }
    }
    return false;
}

bool OnNavPaletteCommandExecute(void* /*booth*/, void* /*activeView*/, uint32_t cmdId) {
    if (!cmdId) return false;
    for (size_t i = 0; i < kLiveRefreshOptionCount; ++i) {
        if (gNavLiveCmdIds[i].load(std::memory_order_acquire) == cmdId) {
            SetLiveRefreshFps(kLiveRefreshOptions[i]);
            return true;
        }
    }
    return false;
}

// ============================================================================
// Native Hooks
// ============================================================================

void HookNavViewLayoutChildren(void* navView) {
    if (gOrigNavViewLayoutChildren) {
        gOrigNavViewLayoutChildren(navView);
    }
    if (!nativeCallbacksActive.load(std::memory_order_acquire) ||
        gShuttingDown.load(std::memory_order_acquire) ||
        !navView || gInLayoutAdjust) {
        return;
    }
    gUiThreadId.store(GetCurrentThreadId(), std::memory_order_release);
    EnsureLiveMsgWindowOnUiThread();
    gInLayoutAdjust = true;
    const bool isNew = EnsureTrackedNav(navView);
    bool needsColorTrans = isNew;
    if (!needsColorTrans) {
        std::lock_guard<std::mutex> lk(gNavMutex);
        for (const auto& n : gNavs) {
            if (n.navView == navView) {
                needsColorTrans = (n.colorTrans == nullptr);
                break;
            }
        }
    }
    ShiftNavigatorToolBarRows(navView);
    {
        std::lock_guard<std::mutex> lk(gNavMutex);
        for (auto& n : gNavs) {
            if (n.navView == navView) {
                SyncNavOverlayGeometry(n);
                break;
            }
        }
    }
    gInLayoutAdjust = false;

    // On first sight of a Navigator view (or after doc change creates its PWCanvasView), seed
    // initial ICC state if SyncFromMainCanvas hasn't fired yet and register its PWColorTranslation*.
    if (needsColorTrans && gHost && gBinding.present) {
        void* innerView = nullptr;
        NativeShared navDisplay{};
        NativeShared navCanvasView{};
        void* ct = nullptr;
        if (ResolveNavCanvasObjects(navView, innerView, navDisplay, navCanvasView, ct)) {
            bool initNeeded = false;
            AcquireSRWLockShared(&gConfigLock);
            initNeeded = !gSyncState.initialized;
            ReleaseSRWLockShared(&gConfigLock);
            if (initNeeded && navDisplay.object) {
                NativeShared copy{};
                if (TryRetainShared(navDisplay, copy)) {
                    const bool initIcc = (RawFn<DisplayGetColorPreviewFn>(gBinding.rvaDisplayGetColorProfilePreview)(&copy) != 0);
                    AcquireSRWLockExclusive(&gConfigLock);
                    ApplyMainCanvasIccSync(gConfig, gSyncState, initIcc);
                    ReleaseSRWLockExclusive(&gConfigLock);
                }
            }
            ReleaseShared(navCanvasView);
            ReleaseShared(navDisplay);
            ApplyPreviewStateToNav(navView, false);
        } else {
            ReleaseShared(navCanvasView);
            ReleaseShared(navDisplay);
        }
    }
}

void HookNavViewSyncMain(NativeShared* navViewSp, NativeShared* mainViewSp) {
    // Capture mainCanvas ICC state BEFORE original consumes shared_ptrs!
    // NOTE: navViewSp->object here is URCanvasNavigatorController*, NOT URCanvasNavigatorView*,
    // so never add it to gNavs (real URCanvasNavigatorView* instances come from LayoutChildren).
    bool mainIcc = false;
    bool gotMainIcc = false;
    if (mainViewSp && NativeReadable(mainViewSp, sizeof(NativeShared)) && mainViewSp->object && gHost && gBinding.present) {
        NativeShared mainCopy{};
        if (TryRetainShared(*mainViewSp, mainCopy)) {
            NativeShared mainDisp{};
            RawFn<GetCanvasDisplayFn>(gBinding.rvaGetCanvasDisplay)(&mainDisp, &mainCopy);
            if (mainDisp.object) {
                gActiveMainDisplay.store(reinterpret_cast<uintptr_t>(mainDisp.object), std::memory_order_release);
                NativeShared dispCopy{};
                if (TryRetainShared(mainDisp, dispCopy)) {
                    mainIcc = (RawFn<DisplayGetColorPreviewFn>(gBinding.rvaDisplayGetColorProfilePreview)(&dispCopy) != 0);
                    gotMainIcc = true;
                }
            }
            ReleaseShared(mainDisp);
        }
    }

    if (gOrigNavViewSyncMain) {
        gOrigNavViewSyncMain(navViewSp, mainViewSp);
    }

    if (!nativeCallbacksActive.load(std::memory_order_acquire) ||
        gShuttingDown.load(std::memory_order_acquire)) {
        return;
    }
    gUiThreadId.store(GetCurrentThreadId(), std::memory_order_release);
    EnsureLiveMsgWindowOnUiThread();

    if (gotMainIcc) {
        bool navIccAfter = false;
        AcquireSRWLockExclusive(&gConfigLock);
        ApplyMainCanvasIccSync(gConfig, gSyncState, mainIcc);
        navIccAfter = gSyncState.navIccActive;
        ReleaseSRWLockExclusive(&gConfigLock);
        UpdateAtomicRenderFlags();

        if (gDiagSyncLogs.fetch_add(1, std::memory_order_relaxed) < 8) {
            size_t navCount = 0;
            {
                std::lock_guard<std::mutex> lk(gNavMutex);
                navCount = gNavs.size();
            }
            char msg[192];
            sprintf_s(msg,
                "NavigatorPreview: SyncFromMainCanvas mainIcc=%d -> navIcc=%d navCount=%zu",
                mainIcc ? 1 : 0, navIccAfter ? 1 : 0, navCount);
            CspIdleLog(msg);
        }
    }

    // Re-apply effective Navigator state (and repaint overlay buttons) onto all tracked
    // URCanvasNavigatorView* instances right after CSP finishes copying main-canvas settings!
    ApplyPreviewStateToAllNavs(true);
}

void* HookNavViewDtor(void* navView, uint32_t flags) {
    if (navView) {
        std::lock_guard<std::mutex> lk(gNavMutex);
        for (auto it = gNavs.begin(); it != gNavs.end(); ) {
            if (it->navView == navView) {
                UnregisterColorTransSlot(it->colorTrans);
                UnregisterDisplaySlot(it->navDisplay);
                DestroyNavOverlay(*it);
                it = gNavs.erase(it);
            } else {
                ++it;
            }
        }
    }
    return gOrigNavViewDtor ? gOrigNavViewDtor(navView, flags) : navView;
}

void* HookNavToolBarDtor(void* tb, uint32_t flags) {
    if (tb) {
        std::lock_guard<std::mutex> lk(gNavMutex);
        for (auto& n : gNavs) {
            if (n.toolBar == tb) {
                DestroyNavOverlay(n);
                n.toolBar = nullptr;
            }
        }
    }
    return gOrigNavToolBarDtor ? gOrigNavToolBarDtor(tb, flags) : tb;
}

// Called from render & tile worker threads! Must be 100% wait-free & lock-free.
int HookColorTransPrepare(void* colorTrans) {
    if (nativeCallbacksActive.load(std::memory_order_acquire) &&
        !gShuttingDown.load(std::memory_order_acquire) &&
        IsNavigatorColorTrans(colorTrans)) {
        gDiagPrepHits.fetch_add(1, std::memory_order_relaxed);
        const bool runGray = gRunGrayscale.load(std::memory_order_acquire);
        const bool runIcc  = gRunIcc.load(std::memory_order_acquire);
        if (runGray && !runIcc) {
            // Pure Navigator grayscale: bypass ICC profile compilation and report active!
            return 1;
        }
        const int origRes = gOrigColorTransPrepare ? gOrigColorTransPrepare(colorTrans) : 0;
        if (runGray) {
            // Even if canvas has no ICC profile configured, still keep Grayscale active!
            return 1;
        }
        return origRes;
    }
    return gOrigColorTransPrepare ? gOrigColorTransPrepare(colorTrans) : 0;
}

// Called per-pixel on tile worker threads! Wait-free fast path.
int HookColorTransTranslateRgb(void* colorTrans, uint8_t* r, uint8_t* g, uint8_t* b) {
    if (nativeCallbacksActive.load(std::memory_order_acquire) &&
        !gShuttingDown.load(std::memory_order_acquire) &&
        IsNavigatorColorTrans(colorTrans)) {
        gDiagTransHits.fetch_add(1, std::memory_order_relaxed);
        const bool runIcc  = gRunIcc.load(std::memory_order_acquire);
        const bool runGray = gRunGrayscale.load(std::memory_order_acquire);
        int res = 1;
        if (runIcc && gOrigColorTransTranslateRgb && gBinding.offColorTransPrepared) {
            const int32_t prepared = *reinterpret_cast<const int32_t*>(
                Bytes(colorTrans) + gBinding.offColorTransPrepared);
            if (prepared != 0) {
                // Run CSP's authentic ICC/CMYK color translation first (only when transform is actually compiled)!
                res = gOrigColorTransTranslateRgb(colorTrans, r, g, b);
            }
        }
        if (runGray && r && g && b) {
            // Stack Rec.709 perceptual grayscale on top (works standalone OR stacked with ICC!)
            ApplyGrayscalePixelInPlace(*r, *g, *b);
            res = 1;
        }
        return res;
    }
    return gOrigColorTransTranslateRgb ? gOrigColorTransTranslateRgb(colorTrans, r, g, b) : 0;
}

inline void TriggerLayoutRelayoutAll() noexcept {
    if (!gHost || !gBinding.present || !gOrigNavViewLayoutChildren) return;
    std::vector<void*> views;
    {
        std::lock_guard<std::mutex> lk(gNavMutex);
        for (const auto& n : gNavs) {
            if (n.navView) views.push_back(n.navView);
        }
    }
    for (void* v : views) {
        if (NativeReadable(v, 0x260)) {
            HookNavViewLayoutChildren(v);
        }
    }
}

} // namespace

// ============================================================================
// Public API
// ============================================================================

void Prepare(const wchar_t* iniPath, bool hostSupported) noexcept {
    gIniPath = (iniPath && *iniPath) ? std::wstring(iniPath) : std::wstring();
    gSupported.store(hostSupported, std::memory_order_release);
    ReloadFromIni();
    UpdateAtomicRenderFlags();
}

bool InitializeHooks(unsigned char* hostBase, const CspProfileV2::NavigatorPreviewBinding* binding) noexcept {
    if (!hostBase || !binding || !binding->present) return false;
    if (gHooksInstalled.load(std::memory_order_acquire)) return true;

    const auto baseAddr = reinterpret_cast<uintptr_t>(hostBase);
    uint8_t bLayout[32]{}, bSync[32]{}, bNavDtor[32]{}, bTbDtor[32]{}, bPrep[32]{}, bTrans[32]{};
    uint8_t bInvImm[32]{}, bInvDel[32]{}, bInvDef[32]{};

    const bool guardsOk =
        CspProfileV2::VerifyGuardAndRead(baseAddr, binding->guardNavViewLayoutChildren, CspProfileV2::DefaultProcessMemReader, bLayout) == CspProfileV2::ModuleStatus::Ready &&
        CspProfileV2::VerifyGuardAndRead(baseAddr, binding->guardNavViewSyncMain, CspProfileV2::DefaultProcessMemReader, bSync) == CspProfileV2::ModuleStatus::Ready &&
        CspProfileV2::VerifyGuardAndRead(baseAddr, binding->guardNavViewDtor, CspProfileV2::DefaultProcessMemReader, bNavDtor) == CspProfileV2::ModuleStatus::Ready &&
        CspProfileV2::VerifyGuardAndRead(baseAddr, binding->guardNavToolBarDtor, CspProfileV2::DefaultProcessMemReader, bTbDtor) == CspProfileV2::ModuleStatus::Ready &&
        CspProfileV2::VerifyGuardAndRead(baseAddr, binding->guardColorTransPrepare, CspProfileV2::DefaultProcessMemReader, bPrep) == CspProfileV2::ModuleStatus::Ready &&
        CspProfileV2::VerifyGuardAndRead(baseAddr, binding->guardColorTransTranslateRgb, CspProfileV2::DefaultProcessMemReader, bTrans) == CspProfileV2::ModuleStatus::Ready &&
        CspProfileV2::VerifyGuardAndRead(baseAddr, binding->guardDisplayInvalidateCanvasRect, CspProfileV2::DefaultProcessMemReader, bInvImm) == CspProfileV2::ModuleStatus::Ready &&
        CspProfileV2::VerifyGuardAndRead(baseAddr, binding->guardDisplayInvalidateCanvasRectDelayed, CspProfileV2::DefaultProcessMemReader, bInvDel) == CspProfileV2::ModuleStatus::Ready &&
        CspProfileV2::VerifyGuardAndRead(baseAddr, binding->guardDisplayInvalidateCanvasRectDelayedDefault, CspProfileV2::DefaultProcessMemReader, bInvDef) == CspProfileV2::ModuleStatus::Ready &&
        CspProfileV2::VerifyGuards(baseAddr, binding->helperGuards, CspProfileV2::DefaultProcessMemReader) == CspProfileV2::ModuleStatus::Ready;
    if (!guardsOk) {
        CspIdleLog("NavigatorPreview: Profile v2 guard mismatch; module disabled.");
        return false;
    }

    QueryPerformanceFrequency(&gQpcFreq);
    gHost = hostBase;
    gBinding = *binding;
    gShuttingDown.store(false, std::memory_order_release);
    UpdateAtomicRenderFlags();

    const bool ok =
        InstallNativeHook(hostBase + binding->rvaNavViewLayoutChildren,                   reinterpret_cast<void*>(HookNavViewLayoutChildren),               bLayout,  binding->guardNavViewLayoutChildren.len,                   &gOrigNavViewLayoutChildren) != nullptr &&
        InstallNativeHook(hostBase + binding->rvaNavViewSyncMain,                         reinterpret_cast<void*>(HookNavViewSyncMain),                     bSync,    binding->guardNavViewSyncMain.len,                         &gOrigNavViewSyncMain) != nullptr &&
        InstallNativeHook(hostBase + binding->rvaNavViewDtor,                             reinterpret_cast<void*>(HookNavViewDtor),                         bNavDtor, binding->guardNavViewDtor.len,                             &gOrigNavViewDtor) != nullptr &&
        InstallNativeHook(hostBase + binding->rvaNavToolBarDtor,                          reinterpret_cast<void*>(HookNavToolBarDtor),                      bTbDtor,  binding->guardNavToolBarDtor.len,                          &gOrigNavToolBarDtor) != nullptr &&
        InstallNativeHook(hostBase + binding->rvaColorTransPrepare,                       reinterpret_cast<void*>(HookColorTransPrepare),                   bPrep,    binding->guardColorTransPrepare.len,                       &gOrigColorTransPrepare) != nullptr &&
        InstallNativeHook(hostBase + binding->rvaColorTransTranslateRgb,                  reinterpret_cast<void*>(HookColorTransTranslateRgb),              bTrans,   binding->guardColorTransTranslateRgb.len,                  &gOrigColorTransTranslateRgb) != nullptr &&
        InstallNativeHook(hostBase + binding->rvaDisplayInvalidateCanvasRect,             reinterpret_cast<void*>(HookDisplayInvalidateRect),               bInvImm,  binding->guardDisplayInvalidateCanvasRect.len,             &gOrigDisplayInvalidateRect) != nullptr &&
        InstallNativeHook(hostBase + binding->rvaDisplayInvalidateCanvasRectDelayed,      reinterpret_cast<void*>(HookDisplayInvalidateRectDelayed),        bInvDel,  binding->guardDisplayInvalidateCanvasRectDelayed.len,      &gOrigDisplayInvalidateRectDel) != nullptr &&
        InstallNativeHook(hostBase + binding->rvaDisplayInvalidateCanvasRectDelayedDefault, reinterpret_cast<void*>(HookDisplayInvalidateRectDelayedDefault), bInvDef,  binding->guardDisplayInvalidateCanvasRectDelayedDefault.len, &gOrigDisplayInvalidateRectDef) != nullptr;

    if (!ok) {
        CspIdleLog("NavigatorPreview: failed to install native hooks.");
        return false;
    }

    ScrollbarHideModule::PaletteMenuExtension navMenuExt{};
    navMenuExt.name             = "NavigatorLiveRefresh";
    navMenuExt.onQueryMenu      = OnNavPaletteQueryMenu;
    navMenuExt.onCommandQuery   = OnNavPaletteCommandQuery;
    navMenuExt.onCommandExecute = OnNavPaletteCommandExecute;
    ScrollbarHideModule::RegisterPaletteMenuExtension(navMenuExt);

    gHooksInstalled.store(true, std::memory_order_release);
    gSupported.store(true, std::memory_order_release);
    CspIdleLog("NavigatorPreview: installed Profile v2 hooks (Grayscale + ColorProfile stacked preview + LiveRefresh FPS submenu).");
    return true;
}

void Shutdown() noexcept {
    gShuttingDown.store(true, std::memory_order_release);
    ScrollbarHideModule::UnregisterPaletteMenuExtension("NavigatorLiveRefresh");
    gRunGrayscale.store(false, std::memory_order_release);
    gRunIcc.store(false, std::memory_order_release);
    gNavIccActive.store(false, std::memory_order_release);
    gMainCanvasIcc.store(false, std::memory_order_release);
    gLiveFpsMode.store(LiveRefreshFps::Off, std::memory_order_release);
    gActiveMainDisplay.store(0, std::memory_order_release);
    gFlushMsgPosted.store(false, std::memory_order_release);
    DestroyLiveMsgWindow();
    {
        std::lock_guard<std::mutex> lk(gLiveMutex);
        gLivePacer.Reset();
        gReadyHasRect = false;
        gReadyFlushRect = RectI{};
    }
    AcquireSRWLockExclusive(&gConfigLock);
    gSyncState = PreviewSyncState{};
    ReleaseSRWLockExclusive(&gConfigLock);
    for (auto& slot : gNavColorTransSlots) {
        slot.store(0, std::memory_order_release);
    }
    for (auto& slot : gNavDisplaySlots) {
        slot.store(0, std::memory_order_release);
    }
    std::lock_guard<std::mutex> lk(gNavMutex);
    for (auto& n : gNavs) {
        DestroyNavOverlay(n);
    }
    gNavs.clear();
    gHooksInstalled.store(false, std::memory_order_release);
}

bool Available() noexcept {
    return gSupported.load(std::memory_order_acquire);
}

bool Requested() noexcept {
    return Enabled();
}

bool Active() noexcept {
    return gHooksInstalled.load(std::memory_order_acquire) && Enabled();
}

bool Supported() noexcept {
    return gSupported.load(std::memory_order_acquire);
}

bool Enabled() noexcept {
    AcquireSRWLockShared(&gConfigLock);
    const bool en = gConfig.enabled;
    ReleaseSRWLockShared(&gConfigLock);
    return en;
}

Config GetConfig() noexcept {
    AcquireSRWLockShared(&gConfigLock);
    const Config c = gConfig;
    ReleaseSRWLockShared(&gConfigLock);
    return c;
}

bool SetEnabled(bool enabled) noexcept {
    if (!gSupported.load(std::memory_order_acquire)) return !enabled;
    Config c{};
    AcquireSRWLockExclusive(&gConfigLock);
    gConfig.enabled = enabled;
    c = gConfig;
    ReleaseSRWLockExclusive(&gConfigLock);
    SaveToIni(c);
    UpdateAtomicRenderFlags();
    const LiveRefreshFps effFps = ResolveEffectiveLiveRefreshFps(c);
    {
        std::lock_guard<std::mutex> lk(gLiveMutex);
        gLivePacer.Reset();
        gReadyHasRect = false;
        gReadyFlushRect = RectI{};
    }
    if (effFps == LiveRefreshFps::Off) {
        if (HWND h = gLiveMsgHwnd.load(std::memory_order_acquire); h && IsWindow(h)) {
            KillTimer(h, kLiveFlushTimerId);
        }
    } else if (gHooksInstalled.load(std::memory_order_acquire)) {
        EnsureLiveMsgWindowOnUiThread();
    }
    if (gHooksInstalled.load(std::memory_order_acquire)) {
        TriggerLayoutRelayoutAll();
        ApplyPreviewStateToAllNavs(true);
    }
    return true;
}

void CommitPreference(bool enabled) noexcept {
    AcquireSRWLockExclusive(&gConfigLock);
    gConfig.enabled = enabled;
    ReleaseSRWLockExclusive(&gConfigLock);
    UpdateAtomicRenderFlags();
}

void SetGrayscalePreview(bool on) noexcept {
    Config c{};
    AcquireSRWLockExclusive(&gConfigLock);
    ApplyGrayscaleToggle(gConfig, gSyncState, on);
    c = gConfig;
    ReleaseSRWLockExclusive(&gConfigLock);
    SaveToIni(c);
    UpdateAtomicRenderFlags();
    if (gHooksInstalled.load(std::memory_order_acquire)) {
        ApplyPreviewStateToAllNavs(true);
    }
}

void SetColorProfilePreview(bool on) noexcept {
    Config c{};
    AcquireSRWLockExclusive(&gConfigLock);
    ApplyColorProfileToggle(gConfig, gSyncState, on);
    c = gConfig;
    ReleaseSRWLockExclusive(&gConfigLock);
    SaveToIni(c);
    UpdateAtomicRenderFlags();
    if (gHooksInstalled.load(std::memory_order_acquire)) {
        ApplyPreviewStateToAllNavs(true);
    }
}

LiveRefreshFps GetLiveRefreshFps() noexcept {
    AcquireSRWLockShared(&gConfigLock);
    const LiveRefreshFps m = gConfig.liveRefreshFps;
    ReleaseSRWLockShared(&gConfigLock);
    return m;
}

void SetLiveRefreshFps(LiveRefreshFps mode) noexcept {
    const LiveRefreshFps clean = SanitizeLiveRefreshFps(static_cast<int32_t>(mode));
    Config c{};
    AcquireSRWLockExclusive(&gConfigLock);
    gConfig.liveRefreshFps = clean;
    c = gConfig;
    ReleaseSRWLockExclusive(&gConfigLock);
    SaveToIni(c);
    UpdateAtomicRenderFlags();
    const LiveRefreshFps effFps = ResolveEffectiveLiveRefreshFps(c);
    {
        std::lock_guard<std::mutex> lk(gLiveMutex);
        gLivePacer.Reset();
        gReadyHasRect = false;
        gReadyFlushRect = RectI{};
    }
    if (effFps == LiveRefreshFps::Off) {
        if (HWND h = gLiveMsgHwnd.load(std::memory_order_acquire); h && IsWindow(h)) {
            KillTimer(h, kLiveFlushTimerId);
        }
    } else {
        EnsureLiveMsgWindowOnUiThread();
    }
    char msg[128];
    sprintf_s(msg, "NavigatorPreview: LiveRefreshFps set to %d", static_cast<int>(clean));
    CspIdleLog(msg);
}

void ReloadFromIni() noexcept {
    Config c = DefaultConfig();
    if (!gIniPath.empty()) {
        c.enabled             = GetPrivateProfileIntW(L"NavigatorPreview", L"Enabled", 1, gIniPath.c_str()) != 0;
        c.grayscalePreview    = GetPrivateProfileIntW(L"NavigatorPreview", L"Grayscale", 0, gIniPath.c_str()) != 0;
        c.colorProfilePreview = GetPrivateProfileIntW(L"NavigatorPreview", L"ColorProfile", 0, gIniPath.c_str()) != 0;
        if (c.grayscalePreview && c.colorProfilePreview) {
            c.colorProfilePreview = false;
        }
        const int rawFps      = static_cast<int>(GetPrivateProfileIntW(
            L"NavigatorPreview", L"LiveRefreshFps", static_cast<INT>(kDefaultLiveRefreshFps), gIniPath.c_str()));
        c.liveRefreshFps      = SanitizeLiveRefreshFps(rawFps);
    }
    AcquireSRWLockExclusive(&gConfigLock);
    gConfig = c;
    if (!gSyncState.initialized) {
        gSyncState.navIccActive = c.colorProfilePreview;
    }
    ReleaseSRWLockExclusive(&gConfigLock);
    UpdateAtomicRenderFlags();
}

void SaveToIni(const Config& cfg) noexcept {
    if (gIniPath.empty()) return;
    WritePrivateProfileStringW(L"NavigatorPreview", L"Enabled",      cfg.enabled ? L"1" : L"0", gIniPath.c_str());
    WritePrivateProfileStringW(L"NavigatorPreview", L"Grayscale",    cfg.grayscalePreview ? L"1" : L"0", gIniPath.c_str());
    WritePrivateProfileStringW(L"NavigatorPreview", L"ColorProfile", cfg.colorProfilePreview ? L"1" : L"0", gIniPath.c_str());
    wchar_t fpsBuf[16]{};
    swprintf_s(fpsBuf, L"%d", static_cast<int>(cfg.liveRefreshFps));
    WritePrivateProfileStringW(L"NavigatorPreview", L"LiveRefreshFps", fpsBuf, gIniPath.c_str());
}

bool QueryViewVisible(void* view) noexcept {
    if (!view || !gHost || !gBinding.present || !gBinding.rvaViewIsVisible) return true;
    __try {
        return RawFn<ViewIsVisibleFn>(gBinding.rvaViewIsVisible)(view) != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

} // namespace NavigatorPreviewModule
