#define NOMINMAX
#include "BrushSizeHudModule.h"
#include "BrushSizeHudMath.h"
#include "CanvasFlipModule.h"
#include "ChannelBBindings.h"
#include "CspPlus.h"
#include "NativeBridge.h"
#include "NativeSkin.h"
#include "VhsvModule.h"
#include <windowsx.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")

namespace BrushSizeHudModule {
namespace {

using namespace BrushSizeHudMath;

// Native CSP Planeswalker::SLength layout (16 bytes):
// double value at +0x00, int32_t unit at +0x08 (0 = px, 2 = mm), int32_t pad at +0x0C.
struct NativeSLength {
    double  value = 0.0;
    int32_t unit  = 0;
    int32_t pad   = 0;
};
static_assert(sizeof(NativeSLength) == 16, "Planeswalker::SLength must be 16 bytes");

// Native CSP BrushTipSpec layout (48 bytes / 0x30) populated by BuildBrushTipSpec:
//   +0x00: shared_ptr<PWBrushPatternImage> patternImage (non-null for material tips; caller releases!)
//   +0x10: double radius (half diameter in canvas px)
//   +0x18: double thickness (prop 0x41a * 0.01)
//   +0x20: double rotationDeg (includes V-flip +180 and ribbon snap)
//   +0x28: uint32_t flags (bit0=fixedScreenPx, bit4=flipH, bit5=thicknessVertical, bit6=squareCrop)
struct NativeBrushTipSpec {
    NativeShared patternImage{};
    double       radius      = 0.0;
    double       thickness   = 1.0;
    double       rotationDeg = 0.0;
    uint32_t     flags       = 0;
    uint32_t     pad         = 0;
};
static_assert(sizeof(NativeBrushTipSpec) == 0x30, "NativeBrushTipSpec must be 48 bytes");

// Native function signatures (strictly Profile v2 bound, zero hardcoded RVAs):
using ToolMgrUpdateCursorFn   = void (*)(void* toolMgr);
using BrushSizeChangeDownFn   = void (*)(void* self, void* ctx, void* flag);
using BrushSizeChangeMoveFn   = void (*)(void* self, void* ctx, void* flag);
using OverlayUpdateFn         = void (*)(
    void* overlay,
    NativeShared* viewSp,
    const POINT* pos,
    int32_t flag,
    void* a5,
    uint64_t a6,
    uint64_t a7,
    void* a8,
    uint64_t a9,
    void* a10);
using BuildBrushTipSpecFn     = void (*)(NativeShared* tmSpByVal, double canvasDpi, uint32_t flags, NativeBrushTipSpec* outSpec);

#pragma pack(push, 4)
struct BrushLabOptStateV1 {
    uint32_t structSize;
    uint32_t version;
    uint32_t flags;
    uint8_t  catchup;
    uint8_t  catchupShowPath;
    uint8_t  tipCursor;
    uint8_t  ownedCpu;
    uint8_t  drawingOpt;
    uint8_t  regionTail;
    uint8_t  hoverDedup;
    uint8_t  pacing;
    uint8_t  dragOpt;
    uint8_t  previewQueue;
    uint8_t  vramMipmap;
    uint8_t  reserved[1];
    uint32_t runtimeStatus;
    uint32_t reserved2[5];
};
#pragma pack(pop)
static_assert(sizeof(BrushLabOptStateV1) == 48, "BrushLabOptStateV1 ABI size");
using PatternGetTipImageFn    = NativeShared* (*)(void* patternImageObj, NativeShared* outVImg, double targetSize, int32_t quality, double* outScale);
using ToolMgrGetInstanceFn    = NativeShared* (*)(NativeShared* out);
using ToolMgrGetSubToolFn     = NativeShared* (*)(void* toolMgr, NativeShared* out, int32_t mode);
using SubToolHasPropertyFn    = int (*)(void* subTool, int32_t propId);
using ToolMgrGetPropSLengthFn = int (*)(void* toolMgr, int32_t propId, int32_t mode, NativeSLength* out);
using ToolMgrSetPropSLengthFn = void (*)(void* toolMgr, int32_t propId, int32_t mode, const NativeSLength* val);
using ToolMgrGetPropIntFn     = int (*)(void* toolMgr, int32_t propId, int32_t mode, int32_t* out);
using ToolMgrSetPropIntFn     = void (*)(void* toolMgr, int32_t propId, int32_t mode, const int32_t* val);
using ToolMgrGetPropUIntFn    = int (*)(void* toolMgr, int32_t propId, int32_t mode, uint32_t* out);
using ToolMgrSetPropUIntFn    = void (*)(void* toolMgr, int32_t propId, int32_t mode, const uint32_t* val);
using ToolMgrGetPropDoubleFn  = int (*)(void* toolMgr, int32_t propId, int32_t mode, double* out);
using ToolMgrSetPropDoubleFn  = void (*)(void* toolMgr, int32_t propId, int32_t mode, const double* val);

constexpr wchar_t  kHudClassName[]     = L"CSPToolPLUS.BrushSizeHud.1";
constexpr wchar_t  kPreviewClassName[] = L"CSPToolPLUS.BrushTipPreview.1";
constexpr UINT_PTR kGuardTimerId       = 0x5180;
constexpr UINT     kGuardTimerMs       = 60;
constexpr int32_t  kSubToolMode        = 1; // Matches PWBrushSizeChange::Down / Move active brush SubTool mode
constexpr uint32_t kBuildTipSpecFlags  = (1u << 22) | (1u << 16); // Enable brush shape + material tip bitmap

// Module state
unsigned char*                   gHost = nullptr;
CspProfileV2::BrushSizeHudBinding gBinding{};
std::wstring                     gIniPath;
SRWLOCK                          gConfigLock = SRWLOCK_INIT;
Config                           gConfig = DefaultConfig();
SnapStore                        gSnapStore{};

std::atomic<bool>  gSupported{false};
std::atomic<bool>  gHooksInstalled{false};
std::atomic<bool>  gShuttingDown{false};
std::atomic<DWORD> gUiThreadId{0};
std::atomic<HHOOK> gGetMsgHook{nullptr};

ToolMgrUpdateCursorFn gOrigToolMgrUpdateCursor = nullptr;
BrushSizeChangeDownFn gOrigBrushSizeChangeDown = nullptr;
BrushSizeChangeMoveFn gOrigBrushSizeChangeMove = nullptr;
OverlayUpdateFn       gOrigOverlayUpdate       = nullptr;

// UI-thread-only HUD state
enum class HitPart : uint8_t {
    None    = 0,
    Track   = 1,
    SnapBtn = 2,
    EnumSeg = 3,
};

struct HudRow {
    ItemId  id           = ItemId::BrushSize;
    int32_t activePropId = 0;
    int32_t lengthUnit   = 0;
    double  value        = 0.0;
    bool    hasUseRev    = false;
    RECT    rowRect{};
    RECT    labelRect{};
    RECT    trackRect{};
    RECT    valRect{};
    RECT    snapBtnRect{};
};

struct HudTheme {
    COLORREF bg                  = RGB(46, 46, 46);
    COLORREF headerBg            = RGB(39, 39, 39);
    COLORREF border              = RGB(114, 114, 114);
    COLORREF separator           = RGB(64, 64, 64);
    COLORREF text                = RGB(224, 224, 224);
    COLORREF mutedText           = RGB(154, 154, 154);
    COLORREF trackBg             = RGB(34, 34, 34);
    COLORREF trackBorder         = RGB(74, 74, 74);
    COLORREF trackHover          = RGB(132, 132, 132);
    COLORREF fillNormal          = RGB(154, 154, 154);
    COLORREF fillHover           = RGB(186, 186, 186);
    COLORREF fillActive          = RGB(214, 214, 214);
    COLORREF fillCap             = RGB(180, 180, 180);
    COLORREF segActiveBg         = RGB(96, 96, 96);
    COLORREF segActiveTxt        = RGB(248, 248, 248);
    COLORREF tickColor           = RGB(76, 76, 76);
    COLORREF snapTick            = RGB(104, 104, 104);
    COLORREF snapTickHover       = RGB(156, 156, 156);
    COLORREF snapActive          = RGB(255, 206, 84);
    COLORREF snapBtnMinusBg      = RGB(66, 56, 36);
    COLORREF snapBtnMinusHoverBg = RGB(92, 54, 48);
};

struct CachedBrushTip {
    bool                 valid          = false;
    void*                subToolObj     = nullptr;
    void*                patternObj     = nullptr;
    uint32_t             flags          = 0;
    std::vector<uint8_t> mask;
    int                  maskW          = 0;
    int                  maskH          = 0;
    ULONGLONG            lastCheckTick  = 0;
};

HWND                gHudHwnd = nullptr;
bool                gHudClassRegistered = false;
HWND                 gPreviewHwnd = nullptr;
bool                 gPreviewClassRegistered = false;
bool                 gPreviewActive = false;
bool                 gPausedBrushLabTipCursor = false;
void*                gLastOverlayObj = nullptr;
POINT                gPreviewAnchorPt{};
float                gPreviewMaxDiam = 640.0f;
int32_t              gPreviewSizePropId = kPropBrushSize;
BrushPreviewParams   gPreviewParams{};
std::vector<uint8_t> gPreviewTipMask;
int                  gPreviewTipMaskW = 0;
int                  gPreviewTipMaskH = 0;
double               gPreviewRotOffsetDeg = 0.0;
CachedBrushTip       gCachedTip{};
void*                gLastLoggedTipPat = nullptr;
uint32_t             gLastLoggedTipFlags = 0xFFFFFFFFu;
int                  gLastLoggedTipW = -1;
int                  gLastLoggedTipH = -1;
int                  gLastLoggedTipSrc = -1;
int                 gHudDpi = 96;
POINT               gHudPos{};
SIZE                gHudSize{};
RECT                gCardRect{};
int                 gShadowL = 6;
int                 gShadowT = 4;
int                 gShadowR = 6;
int                 gShadowB = 8;
HFONT               gFontMain = nullptr;
HFONT               gFontSmall = nullptr;
HFONT               gFontBold = nullptr;
HudTheme            gTheme{};
HudSessionState     gSession{};
std::vector<HudRow> gRows;
int                 gHoverRow = -1;
HitPart             gHoverPart = HitPart::None;
int                 gHoverSeg = -1;
int                 gHoverSnapIdx = -1;
bool                gMouseTracking = false;
bool                gWritingProperty = false;
void*               gLastToolMgr = nullptr;

inline unsigned char* Bytes(void* p) noexcept {
    return static_cast<unsigned char*>(p);
}

template <class T>
inline T RawFn(uint32_t rva) noexcept {
    return reinterpret_cast<T>(gHost + rva);
}

inline void ReleaseNative(NativeShared& sp) noexcept {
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

inline HWND GetHostMainHwnd() noexcept {
    if (gHost && gBinding.present && gBinding.rvaNativeWindowHandleGlobal &&
        NativeReadable(gHost + gBinding.rvaNativeWindowHandleGlobal, sizeof(HWND))) {
        HWND h = *reinterpret_cast<HWND*>(gHost + gBinding.rvaNativeWindowHandleGlobal);
        if (h && IsWindow(h)) return h;
    }
    return nullptr;
}

inline bool IsOnHostUiThread() noexcept {
    const DWORD tid = GetCurrentThreadId();
    const DWORD known = gUiThreadId.load(std::memory_order_acquire);
    if (known != 0) return tid == known;
    const DWORD selfPid = GetCurrentProcessId();
    if (HWND mainHwnd = GetHostMainHwnd()) {
        DWORD pid = 0;
        const DWORD mainTid = GetWindowThreadProcessId(mainHwnd, &pid);
        if (pid == selfPid && mainTid != 0) {
            gUiThreadId.store(mainTid, std::memory_order_release);
            return tid == mainTid;
        }
    }
    HWND fallback = GetActiveWindow();
    if (!fallback) fallback = GetForegroundWindow();
    if (fallback && IsWindow(fallback)) {
        DWORD pid = 0;
        const DWORD wndTid = GetWindowThreadProcessId(fallback, &pid);
        if (pid == selfPid && wndTid != 0) {
            return tid == wndTid;
        }
    }
    return false;
}

inline bool IsHostProcessForeground() noexcept {
    HWND fg = GetForegroundWindow();
    if (!fg || !IsWindow(fg)) return false;
    DWORD fgPid = 0;
    GetWindowThreadProcessId(fg, &fgPid);
    if (fgPid != GetCurrentProcessId()) return false;
    if (HWND mainHwnd = GetHostMainHwnd()) {
        if (IsIconic(mainHwnd)) return false;
    }
    return true;
}

inline bool IsCursorOverHostProcess() noexcept {
    POINT pt{};
    if (!GetCursorPos(&pt)) return false;
    HWND hit = WindowFromPoint(pt);
    if (!hit || !IsWindow(hit)) return false;
    DWORD hitPid = 0;
    GetWindowThreadProcessId(hit, &hitPid);
    return hitPid == GetCurrentProcessId();
}

inline bool IsTextInputFocused() noexcept {
    HWND focus = GetFocus();
    if (!focus || !IsWindow(focus)) return false;
    wchar_t cls[64]{};
    if (GetClassNameW(focus, cls, _countof(cls)) > 0) {
        if (_wcsicmp(cls, L"Edit") == 0 ||
            _wcsicmp(cls, L"RICHEDIT50W") == 0 ||
            _wcsicmp(cls, L"RichEdit20W") == 0) {
            return true;
        }
    }
    return false;
}

inline bool IsHostReadyForHud() noexcept {
    if (!IsHostProcessForeground()) return false;
    if (HWND mainHwnd = GetHostMainHwnd()) {
        // Modal dialogs (Preferences, Shortcut Settings, Save As, Filters) disable mainHwnd.
        if (!IsWindowEnabled(mainHwnd)) return false;
    }
    if (IsTextInputFocused()) return false;
    return true;
}

inline bool IsModifierVk(WPARAM vk) noexcept {
    return vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL ||
           vk == VK_MENU    || vk == VK_LMENU    || vk == VK_RMENU    ||
           vk == VK_SHIFT   || vk == VK_LSHIFT   || vk == VK_RSHIFT;
}

inline void ReadLiveAsyncModifiers(bool& ctrlDown, bool& altDown, bool& shiftDown) noexcept {
    ctrlDown  = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    altDown   = (GetAsyncKeyState(VK_MENU)    & 0x8000) != 0;
    shiftDown = (GetAsyncKeyState(VK_SHIFT)   & 0x8000) != 0;
}

inline int ScalePx(int px, int dpi) noexcept {
    return MulDiv(px, dpi > 0 ? dpi : 96, 96);
}

inline int QueryPointDpi(POINT pt, HWND fallbackHwnd) noexcept {
    if (HMODULE shcore = GetModuleHandleW(L"shcore.dll")) {
        using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
        if (auto fn = reinterpret_cast<GetDpiForMonitorFn>(GetProcAddress(shcore, "GetDpiForMonitor"))) {
            if (HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST)) {
                UINT dx = 96, dy = 96;
                if (SUCCEEDED(fn(mon, 0 /* MDT_EFFECTIVE_DPI */, &dx, &dy)) && dx >= 72 && dx <= 480) {
                    return static_cast<int>(dx);
                }
            }
        }
    }
    if (HMODULE user32 = GetModuleHandleW(L"user32.dll")) {
        using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
        if (auto fn = reinterpret_cast<GetDpiForWindowFn>(GetProcAddress(user32, "GetDpiForWindow"))) {
            if (fallbackHwnd && IsWindow(fallbackHwnd)) {
                const UINT d = fn(fallbackHwnd);
                if (d >= 72 && d <= 480) return static_cast<int>(d);
            }
        }
    }
    HDC dc = GetDC(nullptr);
    int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
    if (dc) ReleaseDC(nullptr, dc);
    return (dpi >= 72 && dpi <= 480) ? dpi : 96;
}

inline COLORREF BlendColor(COLORREF a, COLORREF b, int num, int den) noexcept {
    const int r = (GetRValue(a) * (den - num) + GetRValue(b) * num) / den;
    const int g = (GetGValue(a) * (den - num) + GetGValue(b) * num) / den;
    const int bl = (GetBValue(a) * (den - num) + GetBValue(b) * num) / den;
    return RGB(std::clamp(r, 0, 255), std::clamp(g, 0, 255), std::clamp(bl, 0, 255));
}

inline int Luminance(COLORREF c) noexcept {
    return (GetRValue(c) * 299 + GetGValue(c) * 587 + GetBValue(c) * 114) / 1000;
}

inline void RefreshTheme() noexcept {
    HudTheme t{};
    NativeSkin::Color cPanel{}, cText{}, cTrack{}, cBorder{};
    const bool hasPanel  = NativeSkin::Palette(6, cPanel);
    const bool hasText   = NativeSkin::Palette(7, cText);
    const bool hasTrack  = NativeSkin::InsetPalette(6, cTrack);
    // Match WorkTimeSettings.cpp (0x264 / 12 = 51) exact outer border color.
    const bool hasBorder = NativeSkin::Palette(51, cBorder);

    if (hasPanel && hasText) {
        const COLORREF panel = NativeSkin::ToRGB(cPanel);
        const COLORREF text  = NativeSkin::ToRGB(cText);
        const bool isDark = Luminance(panel) < 128;

        t.bg        = panel;
        t.headerBg  = isDark ? BlendColor(panel, RGB(0, 0, 0), 18, 100)
                             : BlendColor(panel, RGB(0, 0, 0), 8, 100);
        t.border    = hasBorder ? NativeSkin::ToRGB(cBorder)
                                : (isDark ? RGB(114, 114, 114) : RGB(156, 156, 156));
        t.separator = BlendColor(panel, t.border, 55, 100);
        t.text      = text;
        t.mutedText = BlendColor(text, panel, 36, 100);
        t.trackBg   = hasTrack ? NativeSkin::ToRGB(cTrack)
                               : (isDark ? BlendColor(panel, RGB(0, 0, 0), 26, 100)
                                         : BlendColor(panel, RGB(0, 0, 0), 12, 100));
        t.trackBorder = BlendColor(t.trackBg, t.border, 68, 100);

        if (isDark) {
            t.fillNormal          = RGB(154, 154, 154);
            t.fillHover           = RGB(186, 186, 186);
            t.fillActive          = RGB(214, 214, 214);
            t.fillCap             = RGB(180, 180, 180);
            t.trackHover          = BlendColor(t.trackBorder, RGB(220, 220, 220), 38, 100);
            t.segActiveBg         = RGB(94, 94, 94);
            t.segActiveTxt        = RGB(248, 248, 248);
            t.tickColor           = BlendColor(t.trackBg, RGB(255, 255, 255), 18, 100);
            t.snapTick            = RGB(104, 104, 104);
            t.snapTickHover       = RGB(156, 156, 156);
            t.snapActive          = RGB(255, 206, 84);
            t.snapBtnMinusBg      = BlendColor(t.trackBg, RGB(230, 170, 56), 24, 100);
            t.snapBtnMinusHoverBg = BlendColor(t.trackBg, RGB(224, 96, 84), 38, 100);
        } else {
            t.fillNormal          = RGB(116, 116, 116);
            t.fillHover           = RGB(86, 86, 86);
            t.fillActive          = RGB(58, 58, 58);
            t.fillCap             = RGB(86, 86, 86);
            t.trackHover          = BlendColor(t.trackBorder, RGB(40, 40, 40), 38, 100);
            t.segActiveBg         = RGB(122, 122, 122);
            t.segActiveTxt        = RGB(255, 255, 255);
            t.tickColor           = BlendColor(t.trackBg, RGB(0, 0, 0), 16, 100);
            t.snapTick            = RGB(154, 154, 154);
            t.snapTickHover       = RGB(112, 112, 112);
            t.snapActive          = RGB(214, 136, 14);
            t.snapBtnMinusBg      = BlendColor(t.trackBg, RGB(224, 152, 24), 22, 100);
            t.snapBtnMinusHoverBg = BlendColor(t.trackBg, RGB(214, 72, 62), 26, 100);
        }
    } else {
        t.border = RGB(114, 114, 114);
    }
    gTheme = t;
}

inline void EnsureFonts(int dpi) noexcept {
    if (gHudDpi == dpi && gFontMain && gFontSmall && gFontBold) return;
    if (gFontMain)  { DeleteObject(gFontMain);  gFontMain = nullptr; }
    if (gFontSmall) { DeleteObject(gFontSmall); gFontSmall = nullptr; }
    if (gFontBold)  { DeleteObject(gFontBold);  gFontBold = nullptr; }
    gHudDpi = dpi;
    auto mk = [&](int ptPx, int weight) -> HFONT {
        return CreateFontW(-ScalePx(ptPx, dpi), 0, 0, 0, weight, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                           CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    };
    // Compact 20%-shrunk HUD font sizes (10px body / 9px header at 96 DPI).
    gFontMain  = mk(10, FW_NORMAL);
    gFontSmall = mk(9,  FW_NORMAL);
    gFontBold  = mk(10, FW_SEMIBOLD);
}

inline void DestroyFonts() noexcept {
    if (gFontMain)  { DeleteObject(gFontMain);  gFontMain = nullptr; }
    if (gFontSmall) { DeleteObject(gFontSmall); gFontSmall = nullptr; }
    if (gFontBold)  { DeleteObject(gFontBold);  gFontBold = nullptr; }
}

inline SnapList GetSnapListCopy(ItemId id, int32_t lengthUnit) noexcept {
    const size_t slot = SnapSlotIndex(id, lengthUnit);
    AcquireSRWLockShared(&gConfigLock);
    SnapList out = gSnapStore.slots[slot];
    ReleaseSRWLockShared(&gConfigLock);
    return out;
}

inline bool SaveSnapSlotToIni(size_t slot, const SnapList& list) noexcept {
    if (slot >= kSnapSlotCount) return false;
    std::wstring path;
    AcquireSRWLockShared(&gConfigLock);
    path = gIniPath;
    ReleaseSRWLockShared(&gConfigLock);
    if (path.empty()) return false;

    wchar_t buf[256]{};
    FormatSnapListForIni(list, slot, buf, _countof(buf));
    return WritePrivateProfileStringW(
               L"BrushSizeHud",
               SnapIniKeyForSlot(slot),
               buf[0] ? buf : nullptr,
               path.c_str()) != FALSE;
}

inline SnapToggleResult ToggleRowSnapPoint(const HudRow& row) noexcept {
    const size_t slot = SnapSlotIndex(row.id, row.lengthUnit);
    SnapList updated{};
    AcquireSRWLockExclusive(&gConfigLock);
    const SnapToggleResult res = ToggleSnapPoint(
        gSnapStore.slots[slot], row.id, row.value, row.lengthUnit, row.activePropId);
    updated = gSnapStore.slots[slot];
    ReleaseSRWLockExclusive(&gConfigLock);

    if (res == SnapToggleResult::Added || res == SnapToggleResult::Removed) {
        SaveSnapSlotToIni(slot, updated);
    }
    return res;
}

// Safe SEH read of PWToolManager::m_isBrushSizeChangeActive
inline bool ReadBrushSizeActiveFlag(void* toolMgr, bool& outActive) noexcept {
    outActive = false;
    if (!toolMgr || !gBinding.present || gBinding.offBrushSizeActive == 0) return false;
    __try {
        const int32_t v = *reinterpret_cast<const int32_t*>(Bytes(toolMgr) + gBinding.offBrushSizeActive);
        outActive = (v != 0);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline NativeShared AcquireToolManager() noexcept {
    NativeShared out{};
    if (!gHost || !gBinding.present) return out;
    __try {
        RawFn<ToolMgrGetInstanceFn>(gBinding.rvaToolMgrGetInstance)(&out);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out = {};
    }
    return out;
}

inline bool QuerySubToolPropertyValue(
    void* toolMgr,
    void* subTool,
    const ItemSpec& spec,
    bool waterColorActive,
    HudRow& outRow) noexcept
{
    if (!toolMgr || !subTool || !gHost || !gBinding.present) return false;
    if (spec.requireWaterColor && !waterColorActive) return false;

    auto hasPropFn = RawFn<SubToolHasPropertyFn>(gBinding.rvaSubToolHasProperty);

    int32_t resolvedId = spec.propId;
    if (!hasPropFn(subTool, resolvedId)) {
        if (spec.altPropId != 0 && hasPropFn(subTool, spec.altPropId)) {
            resolvedId = spec.altPropId;
        } else {
            return false;
        }
    }

    outRow = HudRow{};
    outRow.id = spec.id;
    outRow.activePropId = resolvedId;

    switch (spec.kind) {
    case ValueKind::SLength: {
        NativeSLength len{};
        if (!RawFn<ToolMgrGetPropSLengthFn>(gBinding.rvaToolMgrGetPropSLength)(
                toolMgr, resolvedId, kSubToolMode, &len)) {
            return false;
        }
        if (!std::isfinite(len.value) || len.value <= 0.0) return false;
        outRow.lengthUnit = len.unit;
        outRow.value = len.value;
        return true;
    }
    case ValueKind::Int:
    case ValueKind::Enum4: {
        int32_t v = 0;
        if (!RawFn<ToolMgrGetPropIntFn>(gBinding.rvaToolMgrGetPropInt)(
                toolMgr, resolvedId, kSubToolMode, &v)) {
            return false;
        }
        if (spec.id == ItemId::Stabilization) {
            outRow.hasUseRev = (hasPropFn(subTool, kPropBrushUseRevision) != 0);
            if (outRow.hasUseRev) {
                uint32_t useRev = 1;
                if (RawFn<ToolMgrGetPropUIntFn>(gBinding.rvaToolMgrGetPropUInt)(
                        toolMgr, kPropBrushUseRevision, kSubToolMode, &useRev) && useRev == 0) {
                    v = 0;
                }
            }
        }
        outRow.value = static_cast<double>(v);
        return true;
    }
    case ValueKind::Double: {
        double d = 0.0;
        if (!RawFn<ToolMgrGetPropDoubleFn>(gBinding.rvaToolMgrGetPropDouble)(
                toolMgr, resolvedId, kSubToolMode, &d)) {
            return false;
        }
        if (!std::isfinite(d)) return false;
        outRow.value = d;
        return true;
    }
    }
    return false;
}

inline bool PopulateRowsFromActiveTool(void* toolMgr, uint32_t itemMask, std::vector<HudRow>& rowsOut) noexcept {
    rowsOut.clear();
    if (!toolMgr || !gHost || !gBinding.present || (itemMask & kAllItemsMask) == 0) return false;

    NativeShared subTool{};
    __try {
        RawFn<ToolMgrGetSubToolFn>(gBinding.rvaToolMgrGetSubTool)(toolMgr, &subTool, kSubToolMode);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        subTool = {};
    }
    if (!subTool.object) {
        ReleaseNative(subTool);
        return false;
    }

    bool waterColorActive = false;
    __try {
        if (RawFn<SubToolHasPropertyFn>(gBinding.rvaSubToolHasProperty)(subTool.object, kPropBrushUseWaterColor)) {
            uint32_t wc = 0;
            if (RawFn<ToolMgrGetPropUIntFn>(gBinding.rvaToolMgrGetPropUInt)(
                    toolMgr, kPropBrushUseWaterColor, kSubToolMode, &wc)) {
                waterColorActive = (wc != 0);
            }
        }
        for (size_t i = 0; i < kItemCount; ++i) {
            const auto& spec = kItemSpecs[i];
            if ((itemMask & ItemBit(spec.id)) == 0) continue;
            HudRow row{};
            if (QuerySubToolPropertyValue(toolMgr, subTool.object, spec, waterColorActive, row)) {
                rowsOut.push_back(row);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        rowsOut.clear();
    }

    ReleaseNative(subTool);
    return !rowsOut.empty();
}

struct VImageLayout {
    int32_t        w           = 0;
    int32_t        h           = 0;
    int32_t        cols        = 0;
    int32_t        rows        = 0;
    int32_t        formatFlags = 0;
    int32_t        colorOff    = 0;
    int32_t        colorBpp    = 0;
    int32_t        colorStride = 0;
    int32_t        alphaBpp    = 0;
    int32_t        alphaStride = 0;
    int32_t        tileW       = 0;
    int32_t        tileH       = 0;
    int32_t        is1BitMono  = 0;
    unsigned char* tiles       = nullptr;
};

struct TipExtractDiag {
    VImageLayout lay{};
    int          failStage = 0;
    uint8_t      minA      = 0;
    uint8_t      maxA      = 0;
    uint8_t      minG      = 0;
    uint8_t      maxG      = 0;
    int          usedMode  = 0; // 1=alpha, 2=1bit, 3=alpha*invGray, 4=invGray
};

inline bool ReadVImageHeaderSeh(void* vImg, VImageLayout& out) noexcept {
    out = VImageLayout{};
    if (!vImg || !NativeReadable(vImg, 0x108)) return false;
    __try {
        const auto* b = Bytes(vImg);
        out.w           = *reinterpret_cast<const int32_t*>(b + 0x60);
        out.h           = *reinterpret_cast<const int32_t*>(b + 0x64);
        out.cols        = *reinterpret_cast<const int32_t*>(b + 0x90);
        out.rows        = *reinterpret_cast<const int32_t*>(b + 0x94);
        out.formatFlags = *reinterpret_cast<const int32_t*>(b + 0x98);
        out.colorOff    = *reinterpret_cast<const int32_t*>(b + 0xa8);
        out.colorBpp    = *reinterpret_cast<const int32_t*>(b + 0xac);
        out.colorStride = *reinterpret_cast<const int32_t*>(b + 0xb0);
        out.alphaBpp    = *reinterpret_cast<const int32_t*>(b + 0xb4);
        out.alphaStride = *reinterpret_cast<const int32_t*>(b + 0xb8);
        out.tileW       = *reinterpret_cast<const int32_t*>(b + 0xc0);
        out.tileH       = *reinterpret_cast<const int32_t*>(b + 0xc4);
        out.is1BitMono  = *reinterpret_cast<const int32_t*>(b + 0xd0);
        out.tiles       = *reinterpret_cast<unsigned char* const*>(b + 0x100);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out = VImageLayout{};
        return false;
    }
}

enum class TileReadMode : uint8_t {
    Alpha8Or16    = 0,
    Mono1Bit      = 1,
    GrayInv8Or16  = 2,
    AlphaXGrayInv = 3,
};

inline bool ReadVImageTilePlaneSeh(
    void* tile,
    const VImageLayout& lay,
    TileReadMode mode,
    int tileX0, int tileY0,
    int cropX, int cropY, int cropW, int cropH,
    uint8_t* dst,
    uint8_t& outMin,
    uint8_t& outMax) noexcept
{
    if (!tile || !dst) return false;
    const int xStart = (std::max)(tileX0, cropX);
    const int yStart = (std::max)(tileY0, cropY);
    const int xEnd   = (std::min)(tileX0 + lay.tileW, cropX + cropW);
    const int yEnd   = (std::min)(tileY0 + lay.tileH, cropY + cropH);
    if (xStart >= xEnd || yStart >= yEnd) return true;

    // Skip unallocated sparse tiles ([tile + 0x38] == nullptr) without mutating cached brush tiles.
    bool tileHasBlock = false;
    __try {
        tileHasBlock = (*reinterpret_cast<void* const*>(Bytes(tile) + 0x38) != nullptr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    if (!tileHasBlock) {
        if (0u < outMin) outMin = 0u;
        return true;
    }

    int changed = 0;
    unsigned char* raw = nullptr;
    bool ok = false;
    __try {
        raw = NativeSkin::LockVImageTile(tile, &changed);
        if (raw) {
            for (int y = yStart; y < yEnd; ++y) {
                const int ly = y - tileY0;
                uint8_t* dstRow = dst + static_cast<size_t>(y - cropY) * static_cast<size_t>(cropW);
                if (mode == TileReadMode::Mono1Bit) {
                    const unsigned char* srcRow = raw + ly * lay.alphaStride;
                    for (int x = xStart; x < xEnd; ++x) {
                        const int lx = x - tileX0;
                        const uint8_t bit = static_cast<uint8_t>((srcRow[lx >> 3] >> (7 - (lx & 7))) & 1u);
                        const uint8_t v = bit ? 255u : 0u;
                        dstRow[x - cropX] = v;
                        if (v < outMin) outMin = v;
                        if (v > outMax) outMax = v;
                    }
                } else if (mode == TileReadMode::GrayInv8Or16) {
                    const unsigned char* srcRow = raw + lay.colorOff + ly * lay.colorStride;
                    if (lay.colorBpp == 2) {
                        for (int x = xStart; x < xEnd; ++x) {
                            uint16_t g16 = 0;
                            std::memcpy(&g16, srcRow + (x - tileX0) * 2, sizeof(g16));
                            const uint8_t v = static_cast<uint8_t>(255u - static_cast<uint8_t>(g16 >> 8));
                            dstRow[x - cropX] = v;
                            if (v < outMin) outMin = v;
                            if (v > outMax) outMax = v;
                        }
                    } else {
                        for (int x = xStart; x < xEnd; ++x) {
                            const uint8_t v = static_cast<uint8_t>(255u - srcRow[x - tileX0]);
                            dstRow[x - cropX] = v;
                            if (v < outMin) outMin = v;
                            if (v > outMax) outMax = v;
                        }
                    }
                } else if (mode == TileReadMode::AlphaXGrayInv) {
                    const unsigned char* aRow = raw + ly * lay.alphaStride;
                    const unsigned char* cRow = raw + lay.colorOff + ly * lay.colorStride;
                    for (int x = xStart; x < xEnd; ++x) {
                        const int lx = x - tileX0;
                        uint8_t a8 = 0;
                        if (lay.alphaBpp == 2) {
                            uint16_t a16 = 0;
                            std::memcpy(&a16, aRow + lx * 2, sizeof(a16));
                            a8 = static_cast<uint8_t>(a16 >> 8);
                        } else {
                            a8 = aRow[lx];
                        }
                        uint8_t g8 = 0;
                        if (lay.colorBpp == 2) {
                            uint16_t g16 = 0;
                            std::memcpy(&g16, cRow + lx * 2, sizeof(g16));
                            g8 = static_cast<uint8_t>(g16 >> 8);
                        } else {
                            g8 = cRow[lx];
                        }
                        const uint8_t v = static_cast<uint8_t>((static_cast<uint32_t>(a8) * (255u - g8) + 127u) / 255u);
                        dstRow[x - cropX] = v;
                        if (v < outMin) outMin = v;
                        if (v > outMax) outMax = v;
                    }
                } else if (lay.alphaBpp == 2) {
                    const unsigned char* srcRow = raw + ly * lay.alphaStride;
                    for (int x = xStart; x < xEnd; ++x) {
                        uint16_t a16 = 0;
                        std::memcpy(&a16, srcRow + (x - tileX0) * 2, sizeof(a16));
                        const uint8_t v = static_cast<uint8_t>(a16 >> 8);
                        dstRow[x - cropX] = v;
                        if (v < outMin) outMin = v;
                        if (v > outMax) outMax = v;
                    }
                } else {
                    const unsigned char* srcRow = raw + ly * lay.alphaStride;
                    for (int x = xStart; x < xEnd; ++x) {
                        const uint8_t v = srcRow[x - tileX0];
                        dstRow[x - cropX] = v;
                        if (v < outMin) outMin = v;
                        if (v > outMax) outMax = v;
                    }
                }
            }
            ok = true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
    }
    if (raw) {
        __try {
            NativeSkin::UnlockVImageTile(tile);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
    return ok;
}

inline bool ExtractTipMaskFromVImage(
    void* vImg,
    uint32_t specFlags,
    std::vector<uint8_t>& outMask,
    int& outW,
    int& outH,
    TipExtractDiag* diag = nullptr) noexcept
{
    outMask.clear();
    outW = 0;
    outH = 0;
    if (diag) *diag = TipExtractDiag{};

    VImageLayout lay{};
    if (!ReadVImageHeaderSeh(vImg, lay)) {
        if (diag) diag->failStage = 1;
        return false;
    }
    if (diag) diag->lay = lay;
    if (lay.w < 1 || lay.h < 1 || lay.w > 4096 || lay.h > 4096) {
        if (diag) diag->failStage = 2;
        return false;
    }
    if (lay.tileW <= 0 || lay.tileW > 1024 || lay.tileH <= 0 || lay.tileH > 1024) {
        if (diag) diag->failStage = 3;
        return false;
    }
    if (lay.cols != (lay.w + lay.tileW - 1) / lay.tileW ||
        lay.rows != (lay.h + lay.tileH - 1) / lay.tileH ||
        !lay.tiles) {
        if (diag) diag->failStage = 4;
        return false;
    }

    const bool has1BitMono = (lay.is1BitMono != 0) &&
                             lay.alphaStride >= (lay.tileW + 7) / 8 &&
                             lay.alphaStride <= 4096;
    const bool hasAlphaPlane = !has1BitMono &&
                               (lay.alphaBpp == 1 || lay.alphaBpp == 2) &&
                               lay.alphaStride >= lay.tileW * lay.alphaBpp &&
                               lay.alphaStride <= 4096;
    const bool isGrayFormat = ((lay.formatFlags & 0x70) == 0x10) || (lay.colorBpp == 1);
    const int  minColorOff  = hasAlphaPlane ? (lay.alphaStride * lay.tileH) : 0;
    const bool hasGrayColorPlane = isGrayFormat &&
                                   (lay.colorBpp == 1 || lay.colorBpp == 2) &&
                                   lay.colorOff >= minColorOff && lay.colorOff <= 524288 &&
                                   lay.colorStride >= lay.tileW * lay.colorBpp &&
                                   lay.colorStride <= 4096;
    if (!has1BitMono && !hasAlphaPlane && !hasGrayColorPlane) {
        if (diag) diag->failStage = 5;
        return false;
    }

    // Apply CSP ribbon square crop (Overlay::RebuildBitmap) when spec flags & 0x40
    int cropX = 0, cropY = 0, cropW = lay.w, cropH = lay.h;
    if ((specFlags & 0x40u) != 0u) {
        if ((specFlags & 0x1000u) != 0u) {
            if (lay.w > lay.h) {
                cropW = lay.h;
                if ((specFlags & 0x2000u) != 0u) cropX = lay.w - lay.h;
            }
        } else {
            if (lay.h > lay.w) {
                cropH = lay.w;
                if ((specFlags & 0x2000u) != 0u) cropY = lay.h - lay.w;
            }
        }
    }
    if (cropW < 1 || cropH < 1) {
        if (diag) diag->failStage = 6;
        return false;
    }

    std::vector<uint8_t> rawCrop(static_cast<size_t>(cropW) * static_cast<size_t>(cropH), 0u);
    auto readPlane = [&](TileReadMode mode, uint8_t& outMin, uint8_t& outMax) -> bool {
        std::fill(rawCrop.begin(), rawCrop.end(), 0u);
        outMin = 255u;
        outMax = 0u;
        for (int ty = 0; ty < lay.rows; ++ty) {
            const int tileY0 = ty * lay.tileH;
            if (tileY0 + lay.tileH <= cropY || tileY0 >= cropY + cropH) continue;
            for (int tx = 0; tx < lay.cols; ++tx) {
                const int tileX0 = tx * lay.tileW;
                if (tileX0 + lay.tileW <= cropX || tileX0 >= cropX + cropW) continue;
                void* tile = lay.tiles + static_cast<size_t>(ty * lay.cols + tx) * 0x48u;
                if (!ReadVImageTilePlaneSeh(tile, lay, mode, tileX0, tileY0,
                                            cropX, cropY, cropW, cropH, rawCrop.data(), outMin, outMax)) {
                    return false;
                }
            }
        }
        return true;
    };

    uint8_t minA = 255u, maxA = 0u;
    if (has1BitMono) {
        if (!readPlane(TileReadMode::Mono1Bit, minA, maxA)) {
            if (diag) diag->failStage = 7;
            return false;
        }
        if (diag) { diag->minA = minA; diag->maxA = maxA; diag->usedMode = 2; }
    } else if (hasAlphaPlane) {
        // Match CSP Overlay::Rasterize plane-0 (alpha) readout directly.
        if (!readPlane(TileReadMode::Alpha8Or16, minA, maxA)) {
            if (diag) diag->failStage = 10;
            return false;
        }
        if (diag) { diag->minA = minA; diag->maxA = maxA; diag->usedMode = 1; }
        // Only when alpha is completely opaque (255 everywhere) on a Gray+Alpha tip,
        // extract ink density from the Gray plane so black-on-white tips keep their grain.
        if (minA == 255u && hasGrayColorPlane) {
            uint8_t minC = 255u, maxC = 0u;
            if (readPlane(TileReadMode::AlphaXGrayInv, minC, maxC)) {
                if (diag) { diag->minG = minC; diag->maxG = maxC; }
                if (maxC > 0u) {
                    minA = minC;
                    maxA = maxC;
                    if (diag) { diag->usedMode = 3; }
                } else {
                    // Restore alpha plane if Gray channel was blank white
                    readPlane(TileReadMode::Alpha8Or16, minA, maxA);
                }
            } else {
                readPlane(TileReadMode::Alpha8Or16, minA, maxA);
            }
        }
    } else {
        if (!readPlane(TileReadMode::GrayInv8Or16, minA, maxA)) {
            if (diag) diag->failStage = 11;
            return false;
        }
        if (diag) { diag->minA = minA; diag->maxA = maxA; diag->usedMode = 4; }
    }
    if (maxA == 0u) {
        if (diag) diag->failStage = 12;
        return false;
    }

    // Downsample cleanly to <= 256px max dimension for 60+ FPS slider rotation/scaling
    constexpr int kMaxMaskDim = 256;
    if (cropW <= kMaxMaskDim && cropH <= kMaxMaskDim) {
        outMask = std::move(rawCrop);
        outW = cropW;
        outH = cropH;
        return true;
    }

    const double scale = static_cast<double>(kMaxMaskDim) / static_cast<double>((std::max)(cropW, cropH));
    outW = (std::max)(1, static_cast<int>(std::lround(static_cast<double>(cropW) * scale)));
    outH = (std::max)(1, static_cast<int>(std::lround(static_cast<double>(cropH) * scale)));
    outMask.resize(static_cast<size_t>(outW) * static_cast<size_t>(outH), 0u);

    for (int dy = 0; dy < outH; ++dy) {
        const int sy0 = (dy * cropH) / outH;
        const int sy1 = (std::max)(sy0 + 1, ((dy + 1) * cropH) / outH);
        uint8_t* dstRow = outMask.data() + static_cast<size_t>(dy) * static_cast<size_t>(outW);
        for (int dx = 0; dx < outW; ++dx) {
            const int sx0 = (dx * cropW) / outW;
            const int sx1 = (std::max)(sx0 + 1, ((dx + 1) * cropW) / outW);
            uint32_t sum = 0, cnt = 0;
            for (int sy = sy0; sy < sy1 && sy < cropH; ++sy) {
                const uint8_t* srcRow = rawCrop.data() + static_cast<size_t>(sy) * static_cast<size_t>(cropW);
                for (int sx = sx0; sx < sx1 && sx < cropW; ++sx) {
                    sum += srcRow[sx];
                    ++cnt;
                }
            }
            dstRow[dx] = cnt ? static_cast<uint8_t>((sum + cnt / 2u) / cnt) : 0u;
        }
    }
    return true;
}

inline bool CallBuildBrushTipSpecSeh(double canvasDpi, NativeBrushTipSpec* outSpec) noexcept {
    if (!gHost || !gBinding.present || !gBinding.rvaBuildBrushTipSpec || !outSpec) return false;
    *outSpec = NativeBrushTipSpec{};
    // BuildBrushTipSpec consumes (releases!) its by-value shared_ptr<PWToolManager> argument.
    NativeShared tmCopy = AcquireToolManager();
    if (!tmCopy.object) {
        ReleaseNative(tmCopy);
        return false;
    }
    bool ok = false;
    __try {
        RawFn<BuildBrushTipSpecFn>(gBinding.rvaBuildBrushTipSpec)(
            &tmCopy, canvasDpi, kBuildTipSpecFlags, outSpec);
        tmCopy = {}; // refcount already released by BuildBrushTipSpec epilogue
        ok = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        tmCopy = {};
        *outSpec = NativeBrushTipSpec{};
        ok = false;
    }
    return ok;
}

inline bool CallPatternGetTipImageSeh(void* patternObj, double targetSize, NativeShared* outVImg) noexcept {
    if (!gHost || !gBinding.present || !gBinding.rvaPatternGetTipImage || !patternObj || !outVImg) return false;
    *outVImg = NativeShared{};
    double outScale = 1.0;
    bool ok = false;
    __try {
        RawFn<PatternGetTipImageFn>(gBinding.rvaPatternGetTipImage)(
            patternObj, outVImg, targetSize, 3, &outScale);
        ok = (outVImg->object != nullptr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *outVImg = NativeShared{};
        ok = false;
    }
    return ok;
}

inline void RefreshPreviewActiveColor(BrushPreviewParams& p) noexcept {
    uint8_t r = 32, g = 32, b = 32;
    bool isTrans = false;
    if (VhsvModule::QueryActiveDrawingColor(r, g, b, isTrans)) {
        p.colorR = r;
        p.colorG = g;
        p.colorB = b;
        p.isTransparentColor = isTrans;
    }
}

inline void LogTipDiagOnce(
    int srcId,
    const char* srcName,
    void* patObj,
    uint32_t flags,
    double radius,
    double thickness,
    double rotDeg,
    bool gotVImg,
    const TipExtractDiag& tipDiag,
    int mw,
    int mh) noexcept
{
    if (srcId == gLastLoggedTipSrc &&
        patObj == gLastLoggedTipPat &&
        flags == gLastLoggedTipFlags &&
        mw == gLastLoggedTipW &&
        mh == gLastLoggedTipH) {
        return;
    }
    gLastLoggedTipSrc = srcId;
    gLastLoggedTipPat = patObj;
    gLastLoggedTipFlags = flags;
    gLastLoggedTipW = mw;
    gLastLoggedTipH = mh;
    char dbg[340];
    sprintf_s(dbg,
              "BrushSizeHud tip(%s): pat=%d flags=0x%x r=%.1f th=%.2f rot=%.1f gotImg=%d img=%dx%d fmt=0x%x mono=%d aBpp=%d aStr=%d cOff=%d cBpp=%d cStr=%d mask=%dx%d mode=%d fail=%d range=%u..%u",
              srcName, patObj ? 1 : 0, flags, radius, thickness, rotDeg,
              gotVImg ? 1 : 0, tipDiag.lay.w, tipDiag.lay.h, tipDiag.lay.formatFlags,
              tipDiag.lay.is1BitMono, tipDiag.lay.alphaBpp, tipDiag.lay.alphaStride,
              tipDiag.lay.colorOff, tipDiag.lay.colorBpp, tipDiag.lay.colorStride,
              mw, mh, tipDiag.usedMode, tipDiag.failStage,
              static_cast<unsigned>(tipDiag.minA), static_cast<unsigned>(tipDiag.maxA));
    CspIdleLog(dbg);
}

// Refreshes the cached material brush tip while hovering with NO modifier keys held.
// Why: when Ctrl+Alt is held, CSP swaps PWToolState+0xc0 to the temporary ChangeBrushSize
// tool (which has no brush properties), so BuildBrushTipSpec returns r=0/pat=0 during Ctrl+Alt,
// whereas during normal hover PWToolState+0xc0 holds the active brush SubTool.
inline void RefreshCachedBrushTipForHover(void* toolMgr) noexcept {
    if (!toolMgr || !gHost || !gBinding.present) return;
    if (!gBinding.rvaBuildBrushTipSpec || !gBinding.rvaPatternGetTipImage) return;
    if ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0) return;

    NativeShared subTool{};
    __try {
        RawFn<ToolMgrGetSubToolFn>(gBinding.rvaToolMgrGetSubTool)(toolMgr, &subTool, kSubToolMode);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        subTool = {};
    }
    void* activeSubToolObj = subTool.object;
    ReleaseNative(subTool);
    if (!activeSubToolObj) return;

    const ULONGLONG now = GetTickCount64();
    if (gCachedTip.valid &&
        gCachedTip.subToolObj == activeSubToolObj &&
        (now - gCachedTip.lastCheckTick) < 250ull) {
        return;
    }
    gCachedTip.lastCheckTick = now;

    NativeBrushTipSpec spec{};
    if (!CallBuildBrushTipSpecSeh(72.0, &spec)) return;
    if (!(std::isfinite(spec.radius) && spec.radius > 0.0)) {
        ReleaseNative(spec.patternImage);
        return;
    }

    const bool sameTip = gCachedTip.valid &&
                         gCachedTip.subToolObj == activeSubToolObj &&
                         gCachedTip.patternObj == spec.patternImage.object &&
                         gCachedTip.flags == spec.flags &&
                         (!spec.patternImage.object || !gCachedTip.mask.empty());
    if (sameTip) {
        ReleaseNative(spec.patternImage);
        return;
    }

    gCachedTip.valid = true;
    gCachedTip.subToolObj = activeSubToolObj;
    gCachedTip.patternObj = spec.patternImage.object;
    gCachedTip.flags = spec.flags;
    gCachedTip.mask.clear();
    gCachedTip.maskW = 0;
    gCachedTip.maskH = 0;

    int mw = 0, mh = 0;
    bool gotVImg = false;
    TipExtractDiag tipDiag{};
    if (spec.patternImage.object) {
        NativeShared vImg{};
        gotVImg = CallPatternGetTipImageSeh(spec.patternImage.object, 256.0, &vImg);
        if (gotVImg && ExtractTipMaskFromVImage(vImg.object, spec.flags, gCachedTip.mask, mw, mh, &tipDiag)) {
            gCachedTip.maskW = mw;
            gCachedTip.maskH = mh;
        }
        ReleaseNative(vImg);
    }
    LogTipDiagOnce(1, "hover", spec.patternImage.object, spec.flags,
                   spec.radius, spec.thickness, spec.rotationDeg, gotVImg, tipDiag, mw, mh);
    ReleaseNative(spec.patternImage);
}

inline bool PopulatePreviewParamsFromActiveTool(void* toolMgr, POINT cursorScreen, BrushPreviewParams& out) noexcept {
    out = BrushPreviewParams{};
    gPreviewSizePropId = kPropBrushSize;
    gPreviewTipMask.clear();
    gPreviewTipMaskW = 0;
    gPreviewTipMaskH = 0;
    gPreviewRotOffsetDeg = 0.0;
    if (!toolMgr || !gHost || !gBinding.present) return false;

    CanvasFlipModule::CanvasTransformInfo xform{};
    const bool hitCanvas = CanvasFlipModule::QueryCanvasTransformAtScreenPoint(
        cursorScreen.x, cursorScreen.y, xform);
    if (xform.hasTrackedViews && !hitCanvas) {
        // Cursor is outside all visible canvas viewports (e.g. over a side palette or toolbar).
        return false;
    }
    if (hitCanvas && xform.valid) {
        // CSP Overlay::RebuildBitmap draws the brush outline in screen-aligned coordinates
        // (never applying canvas rotation or flip), so keep axis basis at identity (1,0,0,1).
        out.screenPxPerCanvasPx = xform.screenPxPerCanvasPx;
        out.canvasDpi = xform.canvasDpi;
    }

    RefreshPreviewActiveColor(out);

    NativeShared subTool{};
    __try {
        RawFn<ToolMgrGetSubToolFn>(gBinding.rvaToolMgrGetSubTool)(toolMgr, &subTool, kSubToolMode);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        subTool = {};
    }
    if (!subTool.object) {
        ReleaseNative(subTool);
        return false;
    }

    void* activeSubToolObj = subTool.object;
    bool hasSize = false;
    double rawPropRotationDeg = 0.0;
    uint32_t propSpecifyByPx = 0;
    uint32_t propUseSpray    = 0;
    uint32_t propRibbon      = 0;
    int32_t  propVertThick   = 0;
    int32_t  propUsePattern  = 0;
    int32_t  propFlipH       = 0;
    int32_t  propFlipV       = 0;
    __try {
        HudRow probe{};
        if (QuerySubToolPropertyValue(toolMgr, subTool.object, SpecOf(ItemId::BrushSize), false, probe)) {
            out.brushSize = probe.value;
            out.lengthUnit = probe.lengthUnit;
            gPreviewSizePropId = probe.activePropId;
            hasSize = true;
        }
        if (hasSize) {
            if (QuerySubToolPropertyValue(toolMgr, subTool.object, SpecOf(ItemId::Opacity), false, probe)) {
                out.opacity = probe.value;
            }
            if (QuerySubToolPropertyValue(toolMgr, subTool.object, SpecOf(ItemId::Flow), false, probe)) {
                out.flow = probe.value;
            }
            if (QuerySubToolPropertyValue(toolMgr, subTool.object, SpecOf(ItemId::Hardness), false, probe)) {
                out.hardness = probe.value;
            }
            if (QuerySubToolPropertyValue(toolMgr, subTool.object, SpecOf(ItemId::Thickness), false, probe)) {
                out.thickness = probe.value;
            }
            if (QuerySubToolPropertyValue(toolMgr, subTool.object, SpecOf(ItemId::Rotation), false, probe)) {
                rawPropRotationDeg = probe.value;
                out.rotationDeg = probe.value;
            }
            // Read CSP BuildBrushTipSpec properties using mode=1 (valid even when Ctrl+Alt activates ChangeBrushSize)
            auto hasProp = RawFn<SubToolHasPropertyFn>(gBinding.rvaSubToolHasProperty);
            auto getUInt = RawFn<ToolMgrGetPropUIntFn>(gBinding.rvaToolMgrGetPropUInt);
            auto getInt  = RawFn<ToolMgrGetPropIntFn>(gBinding.rvaToolMgrGetPropInt);
            if (hasProp(subTool.object, 0x3ea)) getUInt(toolMgr, 0x3ea, kSubToolMode, &propSpecifyByPx);
            if (hasProp(subTool.object, 0x46a)) getUInt(toolMgr, 0x46a, kSubToolMode, &propUseSpray);
            if (hasProp(subTool.object, 0x41c)) getInt (toolMgr, 0x41c, kSubToolMode, &propVertThick);
            if (hasProp(subTool.object, 0x431)) getInt (toolMgr, 0x431, kSubToolMode, &propUsePattern);
            if (hasProp(subTool.object, 0x432)) getInt (toolMgr, 0x432, kSubToolMode, &propFlipH);
            if (hasProp(subTool.object, 0x433)) getInt (toolMgr, 0x433, kSubToolMode, &propFlipV);
            if (hasProp(subTool.object, 0x456)) getUInt(toolMgr, 0x456, kSubToolMode, &propRibbon);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        hasSize = false;
    }

    ReleaseNative(subTool);

    // Query CSP's native BrushTipSpec + material tip bitmap (live when PWToolState+0xc0 holds the brush,
    // or mode=1 properties + hover-cached material tip when Ctrl+Alt temporarily swaps +0xc0 to ChangeBrushSize).
    if (hasSize && gBinding.rvaBuildBrushTipSpec && gBinding.rvaPatternGetTipImage) {
        NativeBrushTipSpec spec{};
        const bool calledSpec = CallBuildBrushTipSpecSeh(out.canvasDpi, &spec);
        if (calledSpec && std::isfinite(spec.radius) && spec.radius > 0.0) {
            out.fixedScreenPx     = (spec.flags & 0x01u) != 0u;
            out.tipFlipH          = (spec.flags & 0x10u) != 0u;
            out.thicknessVertical = (spec.flags & 0x20u) != 0u;
            if (std::isfinite(spec.thickness) && spec.thickness > 0.0) {
                out.thickness = std::clamp(spec.thickness * 100.0, 1.0, 1000.0);
            }
            if (std::isfinite(spec.rotationDeg)) {
                gPreviewRotOffsetDeg = spec.rotationDeg - rawPropRotationDeg;
                out.rotationDeg = spec.rotationDeg;
            }
            int mw = 0, mh = 0;
            bool gotVImg = false;
            TipExtractDiag tipDiag{};
            if (spec.patternImage.object) {
                const double baseCanvasPx = (out.lengthUnit == 2)
                    ? (out.brushSize * (out.canvasDpi / 25.4))
                    : out.brushSize;
                const double rawScreenDiam = baseCanvasPx * (out.fixedScreenPx ? 1.0 : out.screenPxPerCanvasPx);
                const double thFactor = (std::max)(1.0, out.thickness * 0.01);
                const double targetSize = 0.5 * std::clamp(
                    rawScreenDiam * thFactor, 64.0, static_cast<double>(gPreviewMaxDiam));
                NativeShared vImg{};
                gotVImg = CallPatternGetTipImageSeh(spec.patternImage.object, targetSize, &vImg);
                if (gotVImg) {
                    if (ExtractTipMaskFromVImage(vImg.object, spec.flags, gPreviewTipMask, mw, mh, &tipDiag)) {
                        gPreviewTipMaskW = mw;
                        gPreviewTipMaskH = mh;
                        out.tipMaskW = mw;
                        out.tipMaskH = mh;
                    }
                }
                ReleaseNative(vImg);
            }
            // Also refresh hover cache from live spec
            gCachedTip.valid = true;
            gCachedTip.subToolObj = activeSubToolObj;
            gCachedTip.patternObj = spec.patternImage.object;
            gCachedTip.flags = spec.flags;
            gCachedTip.mask = gPreviewTipMask;
            gCachedTip.maskW = mw;
            gCachedTip.maskH = mh;
            gCachedTip.lastCheckTick = GetTickCount64();
            LogTipDiagOnce(2, "live", spec.patternImage.object, spec.flags,
                           spec.radius, spec.thickness, spec.rotationDeg, gotVImg, tipDiag, mw, mh);
            ReleaseNative(spec.patternImage);
        } else {
            if (calledSpec) {
                ReleaseNative(spec.patternImage);
            }
            // Fallback for Ctrl+Alt modifier mode: exact CSP BuildBrushTipSpec rules from mode=1 properties
            out.fixedScreenPx = (propSpecifyByPx != 0u);
            uint32_t synthFlags = (out.fixedScreenPx ? 0x01u : 0u);
            if (propUseSpray != 0u) {
                out.thickness = 100.0;
                out.thicknessVertical = false;
                out.tipFlipH = false;
                out.rotationDeg = 0.0;
                gPreviewRotOffsetDeg = -rawPropRotationDeg;
            } else {
                out.thicknessVertical = (propVertThick != 0);
                if (out.thicknessVertical) synthFlags |= 0x20u;
                bool flipH = (propUsePattern != 0 && propFlipH == 1);
                double rot = rawPropRotationDeg;
                if (propUsePattern != 0 && propFlipV == 1) {
                    flipH = !flipH;
                    rot += 180.0;
                    if (rot > 360.0) rot -= 360.0;
                }
                if (propUsePattern != 0 && propRibbon != 0u) {
                    synthFlags |= 0x40u;
                    if (rot >= 45.0 && rot < 135.0)       rot = 90.0;
                    else if (rot >= 135.0 && rot < 225.0) rot = 180.0;
                    else if (rot >= 225.0 && rot < 315.0) rot = 270.0;
                    else                                  rot = 0.0;
                }
                if (flipH) synthFlags |= 0x10u;
                out.tipFlipH = flipH;
                out.rotationDeg = rot;
                gPreviewRotOffsetDeg = rot - rawPropRotationDeg;

                if (propUsePattern != 0 &&
                    gCachedTip.valid &&
                    gCachedTip.subToolObj == activeSubToolObj &&
                    !gCachedTip.mask.empty()) {
                    gPreviewTipMask = gCachedTip.mask;
                    gPreviewTipMaskW = gCachedTip.maskW;
                    gPreviewTipMaskH = gCachedTip.maskH;
                    out.tipMaskW = gCachedTip.maskW;
                    out.tipMaskH = gCachedTip.maskH;
                }
            }
            TipExtractDiag emptyDiag{};
            const bool usedCache = !gPreviewTipMask.empty();
            LogTipDiagOnce(usedCache ? 3 : 4, usedCache ? "cache" : "mode1-nocache",
                           usedCache ? gCachedTip.patternObj : nullptr, synthFlags,
                           out.brushSize * 0.5, out.thickness * 0.01, out.rotationDeg,
                           usedCache, emptyDiag, gPreviewTipMaskW, gPreviewTipMaskH);
        }
    }

    out.valid = hasSize;
    return hasSize;
}

inline bool SyncRowValueToPreview(const HudRow& row) noexcept {
    if (!gPreviewParams.valid) return false;
    switch (row.id) {
    case ItemId::BrushSize:
        gPreviewParams.brushSize = row.value;
        gPreviewParams.lengthUnit = row.lengthUnit;
        return true;
    case ItemId::Opacity:
        gPreviewParams.opacity = row.value;
        return true;
    case ItemId::Flow:
        gPreviewParams.flow = row.value;
        return true;
    case ItemId::Hardness:
        gPreviewParams.hardness = row.value;
        return true;
    case ItemId::Thickness:
        gPreviewParams.thickness = row.value;
        return true;
    case ItemId::Rotation:
        gPreviewParams.rotationDeg = row.value + gPreviewRotOffsetDeg;
        return true;
    default:
        return false;
    }
}

inline void RenderPreviewLayered() noexcept;

inline bool WriteRowValueToHost(HudRow& row, double newVal) noexcept {
    if (!gHost || !gBinding.present || !IsOnHostUiThread()) return false;
    if (gWritingProperty) return false;

    const auto& spec = SpecOf(row.id);
    if (spec.kind == ValueKind::SLength) {
        const double lo = BrushSizeMinForUnit(row.lengthUnit, row.activePropId);
        const double hi = BrushSizeMaxForUnit(row.lengthUnit, row.activePropId);
        newVal = std::clamp(std::round(newVal * 10.0) / 10.0, lo, hi);
        if (std::fabs(newVal - row.value) < 0.04) return false;
    } else if (spec.kind == ValueKind::Double) {
        newVal = std::clamp(std::round(newVal), spec.minVal, spec.maxVal);
        if (std::fabs(newVal - row.value) < 0.5) return false;
    } else {
        newVal = std::clamp(std::round(newVal), spec.minVal, spec.maxVal);
        if (static_cast<int32_t>(std::lround(newVal)) == static_cast<int32_t>(std::lround(row.value))) {
            return false;
        }
    }

    NativeShared tm = AcquireToolManager();
    if (!tm.object) {
        ReleaseNative(tm);
        return false;
    }

    gWritingProperty = true;
    bool ok = false;
    __try {
        switch (spec.kind) {
        case ValueKind::SLength: {
            NativeSLength len{};
            len.value = newVal;
            len.unit  = row.lengthUnit;
            len.pad   = 0;
            RawFn<ToolMgrSetPropSLengthFn>(gBinding.rvaToolMgrSetPropSLength)(
                tm.object, row.activePropId, kSubToolMode, &len);
            ok = true;
            break;
        }
        case ValueKind::Int:
        case ValueKind::Enum4: {
            const int32_t iv = static_cast<int32_t>(std::lround(newVal));
            if (row.id == ItemId::Stabilization && row.hasUseRev && iv > 0) {
                uint32_t one = 1;
                RawFn<ToolMgrSetPropUIntFn>(gBinding.rvaToolMgrSetPropUInt)(
                    tm.object, kPropBrushUseRevision, kSubToolMode, &one);
            }
            RawFn<ToolMgrSetPropIntFn>(gBinding.rvaToolMgrSetPropInt)(
                tm.object, row.activePropId, kSubToolMode, &iv);
            ok = true;
            break;
        }
        case ValueKind::Double: {
            double dv = newVal;
            RawFn<ToolMgrSetPropDoubleFn>(gBinding.rvaToolMgrSetPropDouble)(
                tm.object, row.activePropId, kSubToolMode, &dv);
            ok = true;
            break;
        }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
    }
    gWritingProperty = false;
    ReleaseNative(tm);

    if (ok) {
        row.value = newVal;
        if (gPreviewActive && SyncRowValueToPreview(row)) {
            RenderPreviewLayered();
        }
    }
    return ok;
}

// ============================================================================
// HUD Layout & Antialiased Layered Painting (Rounded Card + 3-Sided Border + Wide Rounded-Rect Slider)
// ============================================================================
inline void ComputeSliderLineBounds(const RECT& tr, int dpi, float& outLineL, float& outLineR, float& outBarRadius) noexcept {
    const float dpiScale = static_cast<float>(dpi > 0 ? dpi : 96) / 96.0f;
    outBarRadius = (std::max)(2.0f, 2.25f * dpiScale);
    const float pad = outBarRadius + 3.5f * dpiScale;
    outLineL = static_cast<float>(tr.left) + pad;
    outLineR = (std::max)(outLineL + 1.0f, static_cast<float>(tr.right) - pad);
}

inline void ComputeHudLayout(int dpi, int& outCardW, int& outCardH) noexcept {
    // Compact rounded card:
    // [Label 48px] [Wide rounded-rect slider 132px] [Formatted value + unit 44px] [+/- snap btn 18px]
    gShadowL = ScalePx(6, dpi);
    gShadowT = ScalePx(4, dpi);
    gShadowR = ScalePx(6, dpi);
    gShadowB = ScalePx(8, dpi);

    const int padX     = ScalePx(8, dpi);
    const int headerH  = ScalePx(19, dpi);
    const int topGap   = ScalePx(5, dpi);
    const int padBot   = ScalePx(7, dpi);
    const int rowH     = ScalePx(21, dpi);
    const int rowGap   = ScalePx(4, dpi);
    const int labelW   = ScalePx(CspPlus::UiLanguage::IsEnglish() ? 66 : 48, dpi);
    const int labelGap = ScalePx(5, dpi);
    const int trackW   = ScalePx(132, dpi);
    const int valGap   = ScalePx(5, dpi);
    const int valW     = ScalePx(44, dpi);
    const int btnGap   = ScalePx(5, dpi);
    const int btnW     = ScalePx(18, dpi);
    const int cardW    = padX + labelW + labelGap + trackW + valGap + valW + btnGap + btnW + padX;

    const int ox = gShadowL;
    const int oy = gShadowT;
    int y = oy + headerH + topGap;
    const int rowR   = ox + cardW - padX;
    const int labelL = ox + padX;
    const int labelR = labelL + labelW;
    const int trackL = labelR + labelGap;
    const int trackR = trackL + trackW;
    const int valL   = trackR + valGap;
    const int valR   = valL + valW;
    const int btnL   = valR + btnGap;

    for (size_t i = 0; i < gRows.size(); ++i) {
        gRows[i].rowRect   = RECT{ labelL, y, rowR, y + rowH };
        gRows[i].labelRect = RECT{ labelL, y, labelR, y + rowH };
        if (SpecOf(gRows[i].id).kind == ValueKind::Enum4) {
            gRows[i].valRect     = RECT{ 0, 0, 0, 0 };
            gRows[i].snapBtnRect = RECT{ 0, 0, 0, 0 };
            gRows[i].trackRect   = RECT{ trackL, y, rowR, y + rowH };
        } else {
            gRows[i].trackRect   = RECT{ trackL, y, trackR, y + rowH };
            gRows[i].valRect     = RECT{ valL, y, valR, y + rowH };
            gRows[i].snapBtnRect = RECT{ btnL, y, rowR, y + rowH };
        }
        y += rowH + (i + 1 < gRows.size() ? rowGap : 0);
    }
    const int cardH = (y - oy) + padBot;
    gCardRect = RECT{ ox, oy, ox + cardW, oy + cardH };
    outCardW = cardW;
    outCardH = cardH;
}

inline RECT ComputeEnumSegmentRect(const RECT& trackRect, int dpi, int segIndex) noexcept {
    const int areaL = trackRect.left;
    const int areaR = trackRect.right;
    const int totalW = (std::max)(16, areaR - areaL);
    const int gap = ScalePx(2, dpi);
    const int segW = (std::max)(4, (totalW - gap * 3) / 4);
    const int left = areaL + segIndex * (segW + gap);
    const int right = (segIndex == 3) ? areaR : (left + segW);
    return RECT{ left, trackRect.top + 1, right, trackRect.bottom - 1 };
}

inline void FillRoundedRect(HDC dc, const RECT& r, int radius, COLORREF fill, COLORREF border) noexcept {
    HBRUSH br = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ oldBr = SelectObject(dc, br);
    HGDIOBJ oldPen = SelectObject(dc, pen);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, radius, radius);
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBr);
    DeleteObject(pen);
    DeleteObject(br);
}

// Antialiased rounded rectangle with optional 1px inner border rasterized directly into the 32bpp BGRA DIB.
inline void DrawRoundedRectFilledSdf(
    uint32_t* pixels, int bufW, int bufH,
    float l, float t, float r, float b,
    float radius, float borderW,
    COLORREF fill, COLORREF border) noexcept
{
    if (!pixels || bufW <= 0 || bufH <= 0 || r <= l || b <= t) return;
    const int minX = (std::max)(0, static_cast<int>(std::floor(l - 1.0f)));
    const int maxX = (std::min)(bufW - 1, static_cast<int>(std::ceil(r + 1.0f)));
    const int minY = (std::max)(0, static_cast<int>(std::floor(t - 1.0f)));
    const int maxY = (std::min)(bufH - 1, static_cast<int>(std::ceil(b + 1.0f)));

    const float fr = static_cast<float>(GetRValue(fill));
    const float fg = static_cast<float>(GetGValue(fill));
    const float fb = static_cast<float>(GetBValue(fill));
    const float br = static_cast<float>(GetRValue(border));
    const float bg = static_cast<float>(GetGValue(border));
    const float bb = static_cast<float>(GetBValue(border));

    for (int py = minY; py <= maxY; ++py) {
        const float fy = static_cast<float>(py) + 0.5f;
        uint32_t* rowPtr = pixels + static_cast<size_t>(py) * static_cast<size_t>(bufW);
        for (int px = minX; px <= maxX; ++px) {
            const float fx = static_cast<float>(px) + 0.5f;
            const float d = RoundedRectSdf(fx, fy, l, t, r, b, radius);
            const float cov = std::clamp(0.5f - d, 0.0f, 1.0f);
            if (cov <= 0.001f) continue;

            float sr = fr, sg = fg, sb = fb;
            if (borderW > 0.0f) {
                const float bCov = std::clamp(d + borderW + 0.5f, 0.0f, 1.0f);
                if (bCov > 0.001f) {
                    const float invB = 1.0f - bCov;
                    sr = fr * invB + br * bCov;
                    sg = fg * invB + bg * bCov;
                    sb = fb * invB + bb * bCov;
                }
            }

            const uint32_t dst = rowPtr[px];
            const float db = static_cast<float>(dst & 0xFFu);
            const float dg = static_cast<float>((dst >> 8) & 0xFFu);
            const float dr = static_cast<float>((dst >> 16) & 0xFFu);
            const float inv = 1.0f - cov;
            const uint32_t ob = static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(db * inv + sb * cov)), 0, 255));
            const uint32_t og = static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(dg * inv + sg * cov)), 0, 255));
            const uint32_t or_ = static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(dr * inv + sr * cov)), 0, 255));
            rowPtr[px] = 0xFF000000u | (or_ << 16) | (og << 8) | ob;
        }
    }
}

// Antialiased round-capped vertical line (capsule) rasterized directly into the 32bpp BGRA DIB.
inline void DrawRoundCapVerticalLine(
    uint32_t* pixels, int bufW, int bufH,
    float cx, float y0, float y1, float radius,
    COLORREF color, float opacity) noexcept
{
    if (!pixels || bufW <= 0 || bufH <= 0 || opacity <= 0.0f) return;
    if (y1 < y0) std::swap(y0, y1);
    const int minX = (std::max)(0, static_cast<int>(std::floor(cx - radius - 1.0f)));
    const int maxX = (std::min)(bufW - 1, static_cast<int>(std::ceil(cx + radius + 1.0f)));
    const int minY = (std::max)(0, static_cast<int>(std::floor(y0 - radius - 1.0f)));
    const int maxY = (std::min)(bufH - 1, static_cast<int>(std::ceil(y1 + radius + 1.0f)));

    const float sr = static_cast<float>(GetRValue(color));
    const float sg = static_cast<float>(GetGValue(color));
    const float sb = static_cast<float>(GetBValue(color));

    for (int py = minY; py <= maxY; ++py) {
        const float fy = static_cast<float>(py) + 0.5f;
        const float clampedY = std::clamp(fy, y0, y1);
        const float dy = fy - clampedY;
        const float dy2 = dy * dy;
        uint32_t* rowPtr = pixels + static_cast<size_t>(py) * static_cast<size_t>(bufW);
        for (int px = minX; px <= maxX; ++px) {
            const float dx = (static_cast<float>(px) + 0.5f) - cx;
            const float dist = std::sqrt(dx * dx + dy2);
            const float cov = std::clamp(radius + 0.5f - dist, 0.0f, 1.0f) * opacity;
            if (cov <= 0.001f) continue;

            const uint32_t dst = rowPtr[px];
            const float db = static_cast<float>(dst & 0xFFu);
            const float dg = static_cast<float>((dst >> 8) & 0xFFu);
            const float dr = static_cast<float>((dst >> 16) & 0xFFu);
            const float inv = 1.0f - cov;
            const uint32_t ob = static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(db * inv + sb * cov)), 0, 255));
            const uint32_t og = static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(dg * inv + sg * cov)), 0, 255));
            const uint32_t or_ = static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(dr * inv + sr * cov)), 0, 255));
            rowPtr[px] = 0xFF000000u | (or_ << 16) | (og << 8) | ob;
        }
    }
}

inline void RenderHudLayered(HWND hwnd) noexcept {
    if (!hwnd || !IsWindow(hwnd)) return;
    const int w = gHudSize.cx;
    const int h = gHudSize.cy;
    if (w <= 0 || h <= 0) return;

    HDC screenDc = GetDC(nullptr);
    if (!screenDc) return;

    HDC dc = CreateCompatibleDC(screenDc);
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h; // top-down 32bpp BGRA
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* rawBits = nullptr;
    HBITMAP bmp = dc ? CreateDIBSection(dc, &bmi, DIB_RGB_COLORS, &rawBits, nullptr, 0) : nullptr;
    auto* pixels = static_cast<uint32_t*>(rawBits);
    if (!dc || !bmp || !pixels) {
        if (bmp) DeleteObject(bmp);
        if (dc) DeleteDC(dc);
        ReleaseDC(nullptr, screenDc);
        return;
    }
    HGDIOBJ oldBmp = SelectObject(dc, bmp);

    const int dpi = gHudDpi;
    const float dpiScale = static_cast<float>(dpi > 0 ? dpi : 96) / 96.0f;
    const int headerH = ScalePx(19, dpi);
    const int btnRad  = ScalePx(4, dpi);
    const int cL = gCardRect.left;
    const int cT = gCardRect.top;
    const int cR = gCardRect.right;
    const int cB = gCardRect.bottom;

    // 1. Fill opaque card interior & compact title strip (clipped to antialiased rounded corners below)
    RECT fullCard{ cL, cT, cR, cB };
    HBRUSH bgBr = CreateSolidBrush(gTheme.bg);
    FillRect(dc, &fullCard, bgBr);
    DeleteObject(bgBr);

    RECT hdrRc{ cL, cT, cR, cT + headerH };
    HBRUSH hdrBr = CreateSolidBrush(gTheme.headerBg);
    FillRect(dc, &hdrRc, hdrBr);
    DeleteObject(hdrBr);

    HPEN sepPen = CreatePen(PS_SOLID, 1, gTheme.separator);
    HGDIOBJ oldPen = SelectObject(dc, sepPen);
    MoveToEx(dc, cL, cT + headerH, nullptr);
    LineTo(dc, cR, cT + headerH);
    SelectObject(dc, oldPen);
    DeleteObject(sepPen);

    SetBkMode(dc, TRANSPARENT);
    HGDIOBJ oldFont = SelectObject(dc, gFontSmall);
    SetTextColor(dc, gTheme.mutedText);
    RECT hdrTitleRc{ cL + ScalePx(8, dpi), cT, cR - ScalePx(8, dpi), cT + headerH };
    DrawTextW(dc, CspPlus::UiLanguage::Pick(L"画笔快捷浮窗", L"Brush Quick HUD"), -1, &hdrTitleRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    // 2. Paint GDI text, Enum4 segments, and +/- snap buttons first; then flush & rasterize
    //    antialiased thick round-capped gray line sliders & snap calibration ticks into the DIB.
    for (int i = 0; i < static_cast<int>(gRows.size()); ++i) {
        const auto& row = gRows[i];
        const auto& spec = SpecOf(row.id);
        const bool isDrag = (gSession.draggingRow == i);
        const bool isHover = (gHoverRow == i);

        // Parameter name cleanly on the LEFT
        SelectObject(dc, gFontMain);
        SetTextColor(dc, (isDrag || isHover) ? gTheme.text : BlendColor(gTheme.text, gTheme.mutedText, 22, 100));
        RECT lblRc = row.labelRect;
        DrawTextW(dc, ItemLabel(row.id), -1, &lblRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

        if (spec.kind == ValueKind::Enum4) {
            const int curIdx = std::clamp(static_cast<int>(std::lround(row.value)), 0, 3);
            for (int seg = 0; seg < 4; ++seg) {
                const RECT sr = ComputeEnumSegmentRect(row.trackRect, dpi, seg);
                const bool activeSeg = (seg == curIdx);
                const bool hotSeg = (isHover && gHoverPart == HitPart::EnumSeg && gHoverSeg == seg);
                const COLORREF segBg = activeSeg ? gTheme.segActiveBg
                                                 : (hotSeg ? BlendColor(gTheme.trackBg, gTheme.fillHover, 35, 100)
                                                           : gTheme.trackBg);
                const COLORREF segBd = activeSeg ? gTheme.fillCap
                                                 : (hotSeg ? gTheme.trackHover : gTheme.trackBorder);
                FillRoundedRect(dc, sr, ScalePx(3, dpi), segBg, segBd);
                SelectObject(dc, activeSeg ? gFontBold : gFontMain);
                SetTextColor(dc, activeSeg ? gTheme.segActiveTxt : gTheme.text);
                RECT textRc = sr;
                DrawTextW(dc, AntiAliasLabel(seg), -1, &textRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }
            continue;
        }

        const SnapList snaps = GetSnapListCopy(row.id, row.lengthUnit);
        const int matchedSnapIdx = FindSnapMatch(snaps, row.id, row.value);
        const bool atSnap = (matchedSnapIdx >= 0);
        const bool hotTrack = (isDrag || (isHover && gHoverPart == HitPart::Track));

        // Unitless formatted numeric value right-aligned in dedicated value column
        RECT valRc = row.valRect;
        wchar_t valBuf[48]{};
        FormatValueText(row.id, row.value, row.lengthUnit, valBuf, _countof(valBuf));
        SetTextColor(dc, atSnap ? gTheme.snapActive : gTheme.text);
        SelectObject(dc, (hotTrack || atSnap) ? gFontBold : gFontMain);
        DrawTextW(dc, valBuf, -1, &valRc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

        // Right '+' / '-' calibration snap button
        {
            const RECT& br = row.snapBtnRect;
            const bool hotBtn = (!isDrag && isHover && gHoverPart == HitPart::SnapBtn);
            COLORREF btnBg = gTheme.trackBg;
            COLORREF btnBd = gTheme.trackBorder;
            COLORREF glyphCol = gTheme.mutedText;
            if (atSnap) {
                btnBg = hotBtn ? gTheme.snapBtnMinusHoverBg : gTheme.snapBtnMinusBg;
                btnBd = hotBtn ? gTheme.snapActive : BlendColor(gTheme.trackBorder, gTheme.snapActive, 65, 100);
                glyphCol = hotBtn ? gTheme.text : gTheme.snapActive;
            } else {
                btnBg = hotBtn ? BlendColor(gTheme.trackBg, gTheme.fillHover, 28, 100) : gTheme.trackBg;
                btnBd = hotBtn ? gTheme.trackHover : gTheme.trackBorder;
                glyphCol = hotBtn ? gTheme.text : gTheme.mutedText;
            }
            FillRoundedRect(dc, br, btnRad, btnBg, btnBd);

            const int cx = (br.left + br.right) / 2;
            const int cy = (br.top + br.bottom) / 2;
            const int thick = (dpi >= 144) ? 2 : 1;
            const int halfT = thick / 2;
            const int arm = (std::max)(3, ScalePx(3, dpi));
            HBRUSH gBr = CreateSolidBrush(glyphCol);
            RECT hBar{ cx - halfT - arm, cy - halfT, cx - halfT + thick + arm, cy - halfT + thick };
            FillRect(dc, &hBar, gBr);
            if (!atSnap) {
                RECT vBar{ cx - halfT, cy - halfT - arm, cx - halfT + thick, cy - halfT + thick + arm };
                FillRect(dc, &vBar, gBr);
            }
            DeleteObject(gBr);
        }
    }

    // Flush all GDI calls before direct antialiased pixel rasterization into the 32bpp DIB
    GdiFlush();

    // 3. Wide antialiased rounded-rect sliders with thick round-capped gray vertical progress indicator
    //    and gray snap calibration ticks that highlight when progress lands on a snap point.
    for (int i = 0; i < static_cast<int>(gRows.size()); ++i) {
        const auto& row = gRows[i];
        const auto& spec = SpecOf(row.id);
        if (spec.kind == ValueKind::Enum4) continue;

        const bool isDrag = (gSession.draggingRow == i);
        const bool isHover = (gHoverRow == i);
        const bool hotTrack = (isDrag || (isHover && gHoverPart == HitPart::Track));
        const SnapList snaps = GetSnapListCopy(row.id, row.lengthUnit);
        const int matchedSnapIdx = FindSnapMatch(snaps, row.id, row.value);
        const bool atSnap = (matchedSnapIdx >= 0);
        const int hoveredSnapIdx = (isHover && gHoverPart == HitPart::Track) ? gHoverSnapIdx : -1;

        const RECT& tr = row.trackRect;
        const float fl = static_cast<float>(tr.left);
        const float ft = static_cast<float>(tr.top + 1);
        const float fr = static_cast<float>(tr.right);
        const float fb = static_cast<float>(tr.bottom - 1);
        const float cy = 0.5f * (ft + fb);
        const float halfTrackH = (std::max)(4.0f, 0.5f * (fb - ft));
        const float trackR = (std::min)(halfTrackH, (std::max)(4.0f, 5.0f * dpiScale));
        const float trackBorderW = (std::max)(1.0f, 1.0f * dpiScale);

        // 3a. Wide rounded-rect slider housing
        const COLORREF trackBd = atSnap
            ? BlendColor(gTheme.trackBorder, gTheme.snapActive, hotTrack ? 72 : 52, 100)
            : (hotTrack ? gTheme.trackHover : gTheme.trackBorder);
        DrawRoundedRectFilledSdf(pixels, w, h, fl, ft, fr, fb, trackR, trackBorderW, gTheme.trackBg, trackBd);

        float lineL = 0.0f, lineR = 0.0f, barR = 2.25f;
        ComputeSliderLineBounds(tr, dpi, lineL, lineR, barR);

        // Subtle center reference mark for Thickness (100 = 1:1)
        if (row.id == ItemId::Thickness) {
            const float midX = 0.5f * (lineL + lineR);
            const float refR = (std::max)(0.55f, 0.60f * dpiScale);
            const float refSeg = (std::max)(0.5f, halfTrackH - 4.8f * dpiScale - refR);
            DrawRoundCapVerticalLine(pixels, w, h, midX, cy - refSeg, cy + refSeg, refR, gTheme.tickColor, 0.55f);
        }

        // 3b. Idle / hovered snap calibration ticks (neutral gray when not matched; highlight on match below)
        if (snaps.count > 0 && lineR > lineL + 2.0f) {
            const double lo = (row.id == ItemId::BrushSize)
                ? BrushSizeMinForUnit(row.lengthUnit, row.activePropId)
                : spec.minVal;
            const double hi = (row.id == ItemId::BrushSize)
                ? BrushSizeMaxForUnit(row.lengthUnit, row.activePropId)
                : spec.maxVal;
            const float tickR       = (std::max)(0.90f, 1.00f * dpiScale);
            const float tickVisH    = (std::max)(tickR + 0.5f, halfTrackH - 4.8f * dpiScale);
            const float tickSeg     = (std::max)(0.25f, tickVisH - tickR);
            const float hoverTickR  = (std::max)(1.30f, 1.40f * dpiScale);
            const float hoverVisH   = (std::max)(hoverTickR + 0.5f, halfTrackH - 3.6f * dpiScale);
            const float hoverSeg    = (std::max)(0.25f, hoverVisH - hoverTickR);
            const size_t n = (std::min)(snaps.count, kMaxSnapPointsPerSlot);

            for (size_t si = 0; si < n; ++si) {
                if (static_cast<int>(si) == matchedSnapIdx) continue; // drawn highlighted with progress bar
                const double sv = snaps.values[si];
                if (sv < lo - 1e-6 || sv > hi + 1e-6) continue;
                const bool isHovered = (static_cast<int>(si) == hoveredSnapIdx);
                const double st = ValueToNormalized(row.id, sv, row.lengthUnit, row.activePropId);
                const float cx = std::clamp(lineL + static_cast<float>(st) * (lineR - lineL), lineL, lineR);
                const float r = isHovered ? hoverTickR : tickR;
                const float seg = isHovered ? hoverSeg : tickSeg;
                const COLORREF col = isHovered ? gTheme.snapTickHover : gTheme.snapTick;
                DrawRoundCapVerticalLine(pixels, w, h, cx, cy - seg, cy + seg, r, col, isHovered ? 0.96f : 0.85f);
            }
        }

        // 3c. Thick round-capped vertical line for current progress (gray normally; highlights at snap point)
        const double t = ValueToNormalized(row.id, row.value, row.lengthUnit, row.activePropId);
        const float curX = std::clamp(lineL + static_cast<float>(t) * (lineR - lineL), lineL, lineR);
        const float curR = (hotTrack || atSnap) ? (barR + 0.25f * dpiScale) : barR;
        const float barVisH = (std::max)(curR + 0.5f, halfTrackH - (atSnap ? 2.4f : 2.8f) * dpiScale);
        const float barSeg = (std::max)(0.4f, barVisH - curR);

        if (atSnap) {
            // Soft inner highlight halo when progress lands on a snap point
            DrawRoundCapVerticalLine(
                pixels, w, h, curX, cy - barSeg, cy + barSeg,
                curR + 2.1f * dpiScale, gTheme.snapActive, 0.24f);
            const COLORREF hiCol = (isDrag || hotTrack)
                ? BlendColor(gTheme.snapActive, RGB(255, 255, 255), 22, 100)
                : gTheme.snapActive;
            DrawRoundCapVerticalLine(pixels, w, h, curX, cy - barSeg, cy + barSeg, curR, hiCol, 1.0f);
        } else {
            const COLORREF barCol = isDrag ? gTheme.fillActive : (hotTrack ? gTheme.fillHover : gTheme.fillNormal);
            DrawRoundCapVerticalLine(pixels, w, h, curX, cy - barSeg, cy + barSeg, curR, barCol, 1.0f);
        }
    }

    // 4. Single-pass antialiased rounded window corners + true 3-sided border line (left/bottom/right,
    //    starting strictly below the title bar!) + soft premultiplied outer drop shadow.
    const float fcL = static_cast<float>(cL);
    const float fcT = static_cast<float>(cT);
    const float fcR = static_cast<float>(cR);
    const float fcB = static_cast<float>(cB);
    const float cornerR = (std::max)(5.0f, 7.5f * dpiScale);
    const float bodyTop = static_cast<float>(cT + headerH);
    const float borderW = (std::max)(1.0f, 1.0f * dpiScale);
    const float brR = static_cast<float>(GetRValue(gTheme.border));
    const float brG = static_cast<float>(GetGValue(gTheme.border));
    const float brB = static_cast<float>(GetBValue(gTheme.border));
    const float shOffY = 2.0f * dpiScale;
    const float shSigma = (std::max)(2.0f, 2.5f * dpiScale);
    const float inv2Sigma2 = 1.0f / (2.0f * shSigma * shSigma);
    const float shMaxAlpha = 0.34f;

    for (int py = 0; py < h; ++py) {
        const float fy = static_cast<float>(py) + 0.5f;
        const float edgeY = (std::min)(fy, static_cast<float>(h) - fy);
        uint32_t* rowPtr = pixels + static_cast<size_t>(py) * static_cast<size_t>(w);
        for (int px = 0; px < w; ++px) {
            const float fx = static_cast<float>(px) + 0.5f;
            const float d = RoundedRectSdf(fx, fy, fcL, fcT, fcR, fcB, cornerR);
            const float cardCov = std::clamp(0.5f - d, 0.0f, 1.0f);

            float cr = 0.0f, cg = 0.0f, cb = 0.0f;
            if (cardCov > 0.0f) {
                const uint32_t dst = rowPtr[px];
                cb = static_cast<float>(dst & 0xFFu);
                cg = static_cast<float>((dst >> 8) & 0xFFu);
                cr = static_cast<float>((dst >> 16) & 0xFFu);

                // True 3-sided border line strictly below the title bar (left + bottom rounded + right)
                if (fy >= bodyTop) {
                    const float innerEdge = std::clamp(d + borderW + 0.5f, 0.0f, 1.0f);
                    const float bCov = innerEdge;
                    if (bCov > 0.001f) {
                        const float invB = 1.0f - bCov;
                        cr = cr * invB + brR * bCov;
                        cg = cg * invB + brG * bCov;
                        cb = cb * invB + brB * bCov;
                    }
                }
            }

            float shA = 0.0f;
            if (cardCov < 1.0f) {
                const float dSh = RoundedRectSdf(fx, fy - shOffY, fcL, fcT, fcR, fcB, cornerR);
                const float rawSh = (dSh <= 0.0f) ? shMaxAlpha : (shMaxAlpha * std::exp(-(dSh * dSh) * inv2Sigma2));
                const float edgeMin = (std::min)(edgeY, (std::min)(fx, static_cast<float>(w) - fx));
                const float edgeFade = std::clamp(edgeMin / 1.5f, 0.0f, 1.0f);
                shA = rawSh * edgeFade;
            }

            // Porter-Duff Source-Over: card (cr,cg,cb, cardCov) over black drop shadow (0,0,0, shA)
            const float outA = cardCov + shA * (1.0f - cardCov);
            const uint32_t a8 = static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(outA * 255.0f)), 0, 255));
            if (a8 == 0u) {
                rowPtr[px] = 0u;
            } else {
                const uint32_t r8 = (std::min)(a8, static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(cr * cardCov)), 0, 255)));
                const uint32_t g8 = (std::min)(a8, static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(cg * cardCov)), 0, 255)));
                const uint32_t b8 = (std::min)(a8, static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(cb * cardCov)), 0, 255)));
                rowPtr[px] = (a8 << 24) | (r8 << 16) | (g8 << 8) | b8;
            }
        }
    }

    POINT srcPt{ 0, 0 };
    POINT wndPos = gHudPos;
    SIZE  wndSize = gHudSize;
    BLENDFUNCTION blend{};
    blend.BlendOp = AC_SRC_OVER;
    blend.SourceConstantAlpha = 255;
    blend.AlphaFormat = AC_SRC_ALPHA;
    UpdateLayeredWindow(hwnd, screenDc, &wndPos, &wndSize, dc, &srcPt, 0, &blend, ULW_ALPHA);

    SelectObject(dc, oldFont);
    SelectObject(dc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(dc);
    ReleaseDC(nullptr, screenDc);
}

inline int HitTestRow(POINT clientPt, HitPart& outPart, int& outSeg, int& outSnapIdx) noexcept {
    outPart = HitPart::None;
    outSeg = -1;
    outSnapIdx = -1;
    for (int i = 0; i < static_cast<int>(gRows.size()); ++i) {
        if (!PtInRect(&gRows[i].rowRect, clientPt)) continue;
        if (SpecOf(gRows[i].id).kind == ValueKind::Enum4) {
            if (!PtInRect(&gRows[i].trackRect, clientPt)) return -1;
            outPart = HitPart::EnumSeg;
            for (int seg = 0; seg < 4; ++seg) {
                const RECT sr = ComputeEnumSegmentRect(gRows[i].trackRect, gHudDpi, seg);
                if (PtInRect(&sr, clientPt)) {
                    outSeg = seg;
                    break;
                }
            }
            return i;
        }
        if (PtInRect(&gRows[i].snapBtnRect, clientPt)) {
            outPart = HitPart::SnapBtn;
            return i;
        }
        if (PtInRect(&gRows[i].trackRect, clientPt)) {
            outPart = HitPart::Track;
            float lineL = 0.0f, lineR = 0.0f, rad = 2.8f;
            ComputeSliderLineBounds(gRows[i].trackRect, gHudDpi, lineL, lineR, rad);
            const double span = (std::max)(1.0, static_cast<double>(lineR - lineL));
            const double ptrT = std::clamp((static_cast<double>(clientPt.x) - static_cast<double>(lineL)) / span, 0.0, 1.0);
            const double tolT = static_cast<double>(ScalePx(6, gHudDpi)) / span;
            const SnapList snaps = GetSnapListCopy(gRows[i].id, gRows[i].lengthUnit);
            outSnapIdx = FindHoveredSnapIndex(snaps, gRows[i].id, ptrT, tolT, gRows[i].lengthUnit, gRows[i].activePropId);
            return i;
        }
        return -1;
    }
    return -1;
}

inline int HitTestRowBounds(POINT clientPt) noexcept {
    for (int i = 0; i < static_cast<int>(gRows.size()); ++i) {
        if (PtInRect(&gRows[i].rowRect, clientPt)) return i;
    }
    return -1;
}

inline void ApplySliderPointerX(int rowIdx, int clientX) noexcept {
    if (rowIdx < 0 || rowIdx >= static_cast<int>(gRows.size())) return;
    auto& row = gRows[rowIdx];
    const auto& spec = SpecOf(row.id);
    if (spec.kind == ValueKind::Enum4) return;
    float lineL = 0.0f, lineR = 0.0f, rad = 2.8f;
    ComputeSliderLineBounds(row.trackRect, gHudDpi, lineL, lineR, rad);
    const double span = (std::max)(1.0, static_cast<double>(lineR - lineL));
    const double t = std::clamp((static_cast<double>(clientX) - static_cast<double>(lineL)) / span, 0.0, 1.0);
    const double snapTolT = static_cast<double>(ScalePx(6, gHudDpi)) / span;
    const Config cfg = GetConfig();
    const bool bypassSnap = CanUseShiftForFineAdjust(
        gSession.sticky, cfg.triggerMods, (GetKeyState(VK_SHIFT) & 0x8000) != 0);
    const SnapList snaps = GetSnapListCopy(row.id, row.lengthUnit);
    const double nextVal = NormalizedToValueWithSnap(
        row.id, t, snapTolT, snaps, bypassSnap, row.lengthUnit, row.activePropId);
    if (WriteRowValueToHost(row, nextVal)) {
        if (gHudHwnd && IsWindow(gHudHwnd)) {
            RenderHudLayered(gHudHwnd);
        }
    }
}

// ============================================================================
// Click-Through Pen-Tip Live Brush Preview Overlay
// ============================================================================
inline bool EnsurePreviewWindowCreated(HWND owner) noexcept {
    if (gPreviewHwnd && IsWindow(gPreviewHwnd)) return true;

    HINSTANCE hInst = GetModuleHandleW(nullptr);
    if (!gPreviewClassRegistered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.hInstance = hInst;
        wc.lpszClassName = kPreviewClassName;
        wc.lpfnWndProc = [](HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) -> LRESULT {
            switch (msg) {
            case WM_NCHITTEST:
                return HTTRANSPARENT;
            case WM_MOUSEACTIVATE:
                return MA_NOACTIVATE;
            case WM_ERASEBKGND:
                return 1;
            case WM_PAINT: {
                PAINTSTRUCT ps{};
                BeginPaint(hwnd, &ps);
                EndPaint(hwnd, &ps);
                return 0;
            }
            default:
                break;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        };
        if (RegisterClassExW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
            gPreviewClassRegistered = true;
        } else {
            return false;
        }
    }

    gPreviewHwnd = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
        kPreviewClassName,
        L"",
        WS_POPUP,
        0, 0, 1, 1,
        owner,
        nullptr,
        hInst,
        nullptr);
    return gPreviewHwnd != nullptr;
}

inline void RenderPreviewLayered() noexcept {
    if (!gPreviewActive || !gPreviewParams.valid || !gPreviewHwnd || !IsWindow(gPreviewHwnd)) return;

    // Always pull live active drawing color right before rendering (tracks X/C/color-wheel changes).
    RefreshPreviewActiveColor(gPreviewParams);

    const float dpiScale = static_cast<float>(gHudDpi > 0 ? gHudDpi : 96) / 96.0f;
    const PreviewEllipseGeometry geom = ComputePreviewEllipseGeometry(
        gPreviewParams, gPreviewMaxDiam, dpiScale);
    const int sz = geom.bitmapSize;
    if (sz <= 0) return;

    HDC screenDc = GetDC(nullptr);
    if (!screenDc) return;

    HDC dc = CreateCompatibleDC(screenDc);
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = sz;
    bmi.bmiHeader.biHeight = -sz; // top-down 32bpp premultiplied BGRA
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* rawBits = nullptr;
    HBITMAP bmp = dc ? CreateDIBSection(dc, &bmi, DIB_RGB_COLORS, &rawBits, nullptr, 0) : nullptr;
    auto* pixels = static_cast<uint32_t*>(rawBits);
    if (!dc || !bmp || !pixels) {
        if (bmp) DeleteObject(bmp);
        if (dc) DeleteDC(dc);
        ReleaseDC(nullptr, screenDc);
        return;
    }
    HGDIOBJ oldBmp = SelectObject(dc, bmp);

    const int half = sz / 2;
    const bool showCue = gPreviewParams.showAngleCue;
    if (!gPreviewTipMask.empty() && gPreviewTipMaskW > 0 && gPreviewTipMaskH > 0) {
        RenderTexturedTipPreviewPremulBgra(
            pixels, sz, geom, showCue,
            gPreviewTipMask.data(), gPreviewTipMaskW, gPreviewTipMaskH, dpiScale);
    } else {
        for (int py = 0; py < sz; ++py) {
            const float dy = static_cast<float>(py - half);
            uint32_t* rowPtr = pixels + static_cast<size_t>(py) * static_cast<size_t>(sz);
            for (int px = 0; px < sz; ++px) {
                const float dx = static_cast<float>(px - half);
                rowPtr[px] = EvaluatePreviewPixelPremulBgra(dx, dy, geom, showCue, dpiScale);
            }
        }
    }

    POINT srcPt{ 0, 0 };
    POINT wndPos{ gPreviewAnchorPt.x - half, gPreviewAnchorPt.y - half };
    SIZE  wndSize{ sz, sz };
    BLENDFUNCTION blend{};
    blend.BlendOp = AC_SRC_OVER;
    blend.SourceConstantAlpha = 255;
    blend.AlphaFormat = AC_SRC_ALPHA;
    UpdateLayeredWindow(gPreviewHwnd, screenDc, &wndPos, &wndSize, dc, &srcPt, 0, &blend, ULW_ALPHA);

    SelectObject(dc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(dc);
    ReleaseDC(nullptr, screenDc);
}

inline void PauseBrushLabTipCursorIfActive(HWND owner) noexcept {
    if (gPausedBrushLabTipCursor || !owner || !IsWindow(owner)) return;
    HMODULE bl = GetModuleHandleW(L"CSP_BrushLab.dll");
    if (!bl) return;
    using QueryFn = BOOL(*)(BrushLabOptStateV1*);
    using ApplyFn = BOOL(*)(HWND, const BrushLabOptStateV1*);
    auto query = reinterpret_cast<QueryFn>(GetProcAddress(bl, "CSPBrushLab_QueryOptimizationStateV1"));
    auto apply = reinterpret_cast<ApplyFn>(GetProcAddress(bl, "CSPBrushLab_ApplyOptimizationSettingsV1"));
    if (!query || !apply) return;

    BrushLabOptStateV1 st{};
    st.structSize = sizeof(st);
    st.version = 1;
    bool ok = false;
    __try {
        if (query(&st) && st.tipCursor != 0u && (st.runtimeStatus & 2u) == 0u) {
            st.tipCursor = 0u;
            ok = (apply(owner, &st) != FALSE);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
    }
    if (ok) {
        gPausedBrushLabTipCursor = true;
    }
}

inline void ResumeBrushLabTipCursorIfPaused(HWND owner) noexcept {
    if (!gPausedBrushLabTipCursor) return;
    gPausedBrushLabTipCursor = false;
    if (!owner || !IsWindow(owner)) return;
    HMODULE bl = GetModuleHandleW(L"CSP_BrushLab.dll");
    if (!bl) return;
    using QueryFn = BOOL(*)(BrushLabOptStateV1*);
    using ApplyFn = BOOL(*)(HWND, const BrushLabOptStateV1*);
    auto query = reinterpret_cast<QueryFn>(GetProcAddress(bl, "CSPBrushLab_QueryOptimizationStateV1"));
    auto apply = reinterpret_cast<ApplyFn>(GetProcAddress(bl, "CSPBrushLab_ApplyOptimizationSettingsV1"));
    if (!query || !apply) return;

    BrushLabOptStateV1 st{};
    st.structSize = sizeof(st);
    st.version = 1;
    __try {
        if (query(&st) && st.tipCursor == 0u && (st.runtimeStatus & 2u) == 0u) {
            st.tipCursor = 1u;
            apply(owner, &st);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

inline void HideNativeOverlayNow(POINT anchorPt) noexcept {
    if (!gOrigOverlayUpdate || !gLastOverlayObj || !gBinding.present) return;
    NativeShared viewSp{};
    void* rawCanvasHwnd = nullptr;
    if (!CanvasFlipModule::AcquireCanvasViewAtScreenPoint(anchorPt.x, anchorPt.y, viewSp, rawCanvasHwnd)) {
        return;
    }
    if (!viewSp.object) {
        ReleaseNative(viewSp);
        return;
    }

    bool called = false;
    const size_t minRead = (std::max)(static_cast<size_t>(0x68u), static_cast<size_t>(gBinding.offOverlayMode) + 4u);
    if (NativeReadable(gLastOverlayObj, minRead)) {
        __try {
            void* existingSpec = *reinterpret_cast<void* const*>(Bytes(gLastOverlayObj) + 0x60);
            const int32_t mode = *reinterpret_cast<const int32_t*>(Bytes(gLastOverlayObj) + gBinding.offOverlayMode);
            if (existingSpec && mode == 0) {
                const POINT hiddenPos{ -1, -1 };
                uint32_t zeroColor[4]{};
                gOrigOverlayUpdate(
                    gLastOverlayObj, &viewSp, &hiddenPos, 0,
                    existingSpec, 0u, 1u, zeroColor, 1u, zeroColor);
                viewSp = {}; // Overlay::Update consumes (releases) its by-value shared_ptr<PWView>
                called = true;
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            viewSp = {};
            called = true;
        }
    }
    if (!called) {
        ReleaseNative(viewSp);
    }
    if (HWND canvasHwnd = static_cast<HWND>(rawCanvasHwnd); canvasHwnd && IsWindow(canvasHwnd)) {
        UpdateWindow(canvasHwnd);
    }
}

inline void HidePreviewWindow() noexcept {
    const bool wasActive = gPreviewActive;
    gPreviewActive = false;
    gPreviewParams.showAngleCue = false;
    gPreviewTipMask.clear();
    gPreviewTipMaskW = 0;
    gPreviewTipMaskH = 0;
    gPreviewRotOffsetDeg = 0.0;
    if (gPreviewHwnd && IsWindow(gPreviewHwnd)) {
        ShowWindow(gPreviewHwnd, SW_HIDE);
    }
    if (wasActive || gPausedBrushLabTipCursor) {
        ResumeBrushLabTipCursorIfPaused(GetHostMainHwnd());
        if (wasActive && IsOnHostUiThread() && !gShuttingDown.load(std::memory_order_acquire)) {
            POINT curPt{};
            if (GetCursorPos(&curPt) &&
                (GetAsyncKeyState(VK_LBUTTON) & 0x8000) == 0 &&
                (GetAsyncKeyState(VK_RBUTTON) & 0x8000) == 0) {
                HWND hit = WindowFromPoint(curPt);
                DWORD hitPid = 0;
                if (hit && IsWindow(hit) && hit != gHudHwnd && hit != gPreviewHwnd &&
                    GetWindowThreadProcessId(hit, &hitPid) != 0 && hitPid == GetCurrentProcessId()) {
                    POINT clPt = curPt;
                    if (ScreenToClient(hit, &clPt)) {
                        PostMessageW(hit, WM_MOUSEMOVE, 0, MAKELPARAM(clPt.x, clPt.y));
                    }
                }
            }
        }
    }
}

inline void ShowPreviewAtAnchor(HWND owner, POINT anchorPt, const RectI& work) noexcept {
    if (!gPreviewParams.valid) {
        HidePreviewWindow();
        return;
    }
    if (!EnsurePreviewWindowCreated(owner)) {
        HidePreviewWindow();
        return;
    }
    gPreviewAnchorPt = anchorPt;
    const float shortSide = static_cast<float>((std::min)(work.Width(), work.Height()));
    gPreviewMaxDiam = std::clamp(0.72f * shortSide, 320.0f, 720.0f);
    gPreviewParams.showAngleCue = false;
    gPreviewActive = true;
    PauseBrushLabTipCursorIfActive(owner);
    HideNativeOverlayNow(anchorPt);
    RenderPreviewLayered();
    SetWindowPos(
        gPreviewHwnd, HWND_TOPMOST,
        0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

inline void RefreshPreviewAngleCue() noexcept {
    if (!gPreviewActive || !gPreviewParams.valid) return;
    bool wantCue = false;
    if (gSession.draggingRow >= 0 && gSession.draggingRow < static_cast<int>(gRows.size())) {
        wantCue = (gRows[gSession.draggingRow].id == ItemId::Rotation);
    } else if (gHoverRow >= 0 && gHoverRow < static_cast<int>(gRows.size())) {
        wantCue = (gRows[gHoverRow].id == ItemId::Rotation);
    }
    if (wantCue != gPreviewParams.showAngleCue) {
        gPreviewParams.showAngleCue = wantCue;
        RenderPreviewLayered();
    }
}

inline void HideHudWindow() noexcept {
    HidePreviewWindow();
    if (gHudHwnd && IsWindow(gHudHwnd)) {
        KillTimer(gHudHwnd, kGuardTimerId);
        if (GetCapture() == gHudHwnd) {
            ReleaseCapture();
        }
        ShowWindow(gHudHwnd, SW_HIDE);
    }
    gHoverRow = -1;
    gHoverPart = HitPart::None;
    gHoverSeg = -1;
    gHoverSnapIdx = -1;
    gMouseTracking = false;
}

inline bool EnsureHudWindowCreated(HWND owner) noexcept {
    if (gHudHwnd && IsWindow(gHudHwnd)) return true;

    HINSTANCE hInst = GetModuleHandleW(nullptr);
    if (!gHudClassRegistered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
        wc.lpszClassName = kHudClassName;
        wc.lpfnWndProc = [](HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) -> LRESULT {
            switch (msg) {
            case WM_NCHITTEST: {
                POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
                if (ScreenToClient(hwnd, &pt) && PtInRect(&gCardRect, pt)) {
                    return HTCLIENT;
                }
                return HTTRANSPARENT; // Shadow padding clicks pass through straight to CSP canvas
            }
            case WM_MOUSEACTIVATE:
                return MA_NOACTIVATE;
            case WM_ERASEBKGND:
                return 1;
            case WM_PAINT: {
                PAINTSTRUCT ps{};
                BeginPaint(hwnd, &ps);
                EndPaint(hwnd, &ps);
                return 0;
            }
            case WM_SETCURSOR: {
                if (LOWORD(lp) == HTCLIENT) {
                    POINT pt{};
                    if (GetCursorPos(&pt) && ScreenToClient(hwnd, &pt)) {
                        HitPart part = HitPart::None;
                        int seg = -1, snapIdx = -1;
                        const int row = HitTestRow(pt, part, seg, snapIdx);
                        if (row >= 0) {
                            const LPCWSTR cursorId = reinterpret_cast<LPCWSTR>(
                                (part == HitPart::Track && snapIdx < 0) ? IDC_SIZEWE : IDC_HAND);
                            SetCursor(LoadCursorW(nullptr, cursorId));
                            return TRUE;
                        }
                    }
                    SetCursor(LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW)));
                    return TRUE;
                }
                break;
            }
            case WM_LBUTTONDOWN: {
                POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
                HitPart part = HitPart::None;
                int seg = -1, snapIdx = -1;
                const int row = HitTestRow(pt, part, seg, snapIdx);
                if (row >= 0) {
                    if (part == HitPart::EnumSeg) {
                        if (seg >= 0) {
                            if (WriteRowValueToHost(gRows[row], static_cast<double>(seg))) {
                                RenderHudLayered(hwnd);
                            }
                        }
                    } else if (part == HitPart::SnapBtn) {
                        const SnapToggleResult res = ToggleRowSnapPoint(gRows[row]);
                        if (res == SnapToggleResult::Added || res == SnapToggleResult::Removed) {
                            RenderHudLayered(hwnd);
                        }
                    } else if (part == HitPart::Track) {
                        gHoverRow = row;
                        gHoverPart = HitPart::Track;
                        gHoverSnapIdx = snapIdx;
                        gSession.OnSliderDragStart(row);
                        SetCapture(hwnd);
                        RefreshPreviewAngleCue();
                        ApplySliderPointerX(row, pt.x);
                        RenderHudLayered(hwnd);
                    }
                }
                return 0;
            }
            case WM_MOUSEMOVE: {
                POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
                if (gSession.draggingRow >= 0) {
                    const int dr = gSession.draggingRow;
                    bool needRepaint = false;
                    if (dr < static_cast<int>(gRows.size())) {
                        float lineL = 0.0f, lineR = 0.0f, rad = 2.8f;
                        ComputeSliderLineBounds(gRows[dr].trackRect, gHudDpi, lineL, lineR, rad);
                        const double span = (std::max)(1.0, static_cast<double>(lineR - lineL));
                        const double ptrT = std::clamp((static_cast<double>(pt.x) - static_cast<double>(lineL)) / span, 0.0, 1.0);
                        const double tolT = static_cast<double>(ScalePx(6, gHudDpi)) / span;
                        const SnapList snaps = GetSnapListCopy(gRows[dr].id, gRows[dr].lengthUnit);
                        const int newSnap = FindHoveredSnapIndex(snaps, gRows[dr].id, ptrT, tolT, gRows[dr].lengthUnit, gRows[dr].activePropId);
                        if (newSnap != gHoverSnapIdx || gHoverRow != dr || gHoverPart != HitPart::Track) {
                            gHoverRow = dr;
                            gHoverPart = HitPart::Track;
                            gHoverSnapIdx = newSnap;
                            needRepaint = true;
                        }
                    }
                    ApplySliderPointerX(dr, pt.x);
                    if (needRepaint) RenderHudLayered(hwnd);
                    return 0;
                }
                if (!gMouseTracking) {
                    TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
                    if (TrackMouseEvent(&tme)) gMouseTracking = true;
                }
                HitPart part = HitPart::None;
                int seg = -1, snapIdx = -1;
                const int row = HitTestRow(pt, part, seg, snapIdx);
                if (row != gHoverRow || part != gHoverPart || seg != gHoverSeg || snapIdx != gHoverSnapIdx) {
                    gHoverRow = row;
                    gHoverPart = part;
                    gHoverSeg = seg;
                    gHoverSnapIdx = snapIdx;
                    RefreshPreviewAngleCue();
                    RenderHudLayered(hwnd);
                }
                return 0;
            }
            case WM_MOUSELEAVE: {
                gMouseTracking = false;
                if (gHoverRow != -1 || gHoverPart != HitPart::None || gHoverSeg != -1 || gHoverSnapIdx != -1) {
                    gHoverRow = -1;
                    gHoverPart = HitPart::None;
                    gHoverSeg = -1;
                    gHoverSnapIdx = -1;
                    RefreshPreviewAngleCue();
                    RenderHudLayered(hwnd);
                }
                return 0;
            }
            case WM_LBUTTONUP: {
                if (gSession.draggingRow >= 0) {
                    const int prevRow = gSession.draggingRow;
                    if (GetCapture() == hwnd) ReleaseCapture();
                    const HudAction act = gSession.OnSliderDragEnd();
                    if (act == HudAction::Hide) {
                        HideHudWindow();
                    } else if (prevRow >= 0 && prevRow < static_cast<int>(gRows.size())) {
                        RefreshPreviewAngleCue();
                        RenderHudLayered(hwnd);
                    }
                }
                return 0;
            }
            case WM_CAPTURECHANGED: {
                if (gSession.draggingRow >= 0 && reinterpret_cast<HWND>(lp) != hwnd) {
                    const HudAction act = gSession.OnSliderDragEnd();
                    if (act == HudAction::Hide) {
                        HideHudWindow();
                    } else {
                        RefreshPreviewAngleCue();
                        RenderHudLayered(hwnd);
                    }
                }
                return 0;
            }
            case WM_MOUSEWHEEL: {
                const int delta = GET_WHEEL_DELTA_WPARAM(wp);
                if (delta == 0) return 0;
                POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
                if (!ScreenToClient(hwnd, &pt)) return 0;
                const int row = HitTestRowBounds(pt);
                if (row >= 0 && row < static_cast<int>(gRows.size())) {
                    // Use Shift for fine adjustment unless Shift is currently keeping a modifier HUD open.
                    const Config cfg = GetConfig();
                    const bool fine = CanUseShiftForFineAdjust(
                        gSession.sticky, cfg.triggerMods, (GetKeyState(VK_SHIFT) & 0x8000) != 0);
                    const int steps = (delta > 0) ? 1 : -1;
                    auto& r = gRows[row];
                    const double nextVal = StepValueByWheel(r.id, r.value, steps, fine, r.lengthUnit, r.activePropId);
                    if (std::fabs(nextVal - r.value) > 1e-6 && WriteRowValueToHost(r, nextVal)) {
                        RenderHudLayered(hwnd);
                    }
                }
                return 0;
            }
            case WM_TIMER: {
                if (wp == kGuardTimerId) {
                    if (!gSession.visible) {
                        KillTimer(hwnd, kGuardTimerId);
                        return 0;
                    }
                    // Auto-hide immediately if CSP loses focus, minimizes, opens a modal dialog, or enters a text box.
                    if (!IsHostReadyForHud()) {
                        gSession.OnForceClose();
                        HideHudWindow();
                        return 0;
                    }
                    // Safety net for modifier-triggered sessions: verify configured modifiers are still physically held.
                    if (!gSession.sticky && gSession.draggingRow < 0) {
                        const Config cfg = GetConfig();
                        bool ctrlDown = false, altDown = false, shiftDown = false;
                        ReadLiveAsyncModifiers(ctrlDown, altDown, shiftDown);
                        const bool stillHeld = cfg.enabled &&
                            AreTriggerModifiersHeld(cfg.triggerMods, ctrlDown, altDown, shiftDown);
                        if (!stillHeld) {
                            const HudAction act = gSession.OnModifierChanged(false, false);
                            if (act == HudAction::Hide) {
                                HideHudWindow();
                                return 0;
                            }
                        }
                    }
                    // Keep pen-tip preview color synchronized in real time (e.g. X/C or eyedropper while open).
                    if (gPreviewActive && gPreviewParams.valid) {
                        uint8_t r = gPreviewParams.colorR, g = gPreviewParams.colorG, b = gPreviewParams.colorB;
                        bool isTrans = gPreviewParams.isTransparentColor;
                        if (VhsvModule::QueryActiveDrawingColor(r, g, b, isTrans)) {
                            if (r != gPreviewParams.colorR ||
                                g != gPreviewParams.colorG ||
                                b != gPreviewParams.colorB ||
                                isTrans != gPreviewParams.isTransparentColor) {
                                gPreviewParams.colorR = r;
                                gPreviewParams.colorG = g;
                                gPreviewParams.colorB = b;
                                gPreviewParams.isTransparentColor = isTrans;
                                RenderPreviewLayered();
                            }
                        }
                    }
                    return 0;
                }
                break;
            }
            case WM_DESTROY:
                KillTimer(hwnd, kGuardTimerId);
                return 0;
            default:
                break;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        };
        if (RegisterClassExW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
            gHudClassRegistered = true;
        } else {
            return false;
        }
    }

    gHudHwnd = CreateWindowExW(
        WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED,
        kHudClassName,
        L"",
        WS_POPUP,
        0, 0, 1, 1,
        owner,
        nullptr,
        hInst,
        nullptr);
    return gHudHwnd != nullptr;
}

inline void ShowHudAtCursorUpperRight(void* toolMgr, const Config& cfg, bool showPenTipPreview) noexcept {
    POINT cursor{};
    if (!GetCursorPos(&cursor)) return;

    HWND owner = GetHostMainHwnd();
    const int dpi = QueryPointDpi(cursor, owner);
    EnsureFonts(dpi);
    RefreshTheme();

    if (!EnsureHudWindowCreated(owner)) {
        gSession.OnForceClose();
        return;
    }

    int cardW = 0, cardH = 0;
    ComputeHudLayout(dpi, cardW, cardH);

    RectI work{ 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    if (HMONITOR mon = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST)) {
        MONITORINFO mi{ sizeof(mi) };
        if (GetMonitorInfoW(mon, &mi)) {
            work = RectI{ mi.rcWork.left, mi.rcWork.top, mi.rcWork.right, mi.rcWork.bottom };
        }
    }

    const int offX = ScalePx(cfg.offsetX, dpi);
    const int offY = ScalePx(cfg.offsetY, dpi);
    const int margin = ScalePx(8, dpi);
    const RectI placed = ComputeAnchoredHudRect(
        cursor.x, cursor.y, cardW, cardH, cfg.anchor, offX, offY, work, margin);

    gHoverRow = -1;
    gHoverPart = HitPart::None;
    gHoverSeg = -1;
    gHoverSnapIdx = -1;
    gMouseTracking = false;
    gLastToolMgr = toolMgr;

    // Show click-through pen-tip preview BEFORE HUD so HUD always stays Z-ordered above preview
    // (experimental feature gated by cfg.tipColorPreview).
    const float shortSide = static_cast<float>((std::min)(work.Width(), work.Height()));
    gPreviewMaxDiam = std::clamp(0.72f * shortSide, 320.0f, 720.0f);
    if (showPenTipPreview && cfg.tipColorPreview &&
        PopulatePreviewParamsFromActiveTool(toolMgr, cursor, gPreviewParams)) {
        ShowPreviewAtAnchor(owner, cursor, work);
    } else {
        HidePreviewWindow();
    }

    gHudPos = POINT{ placed.left - gShadowL, placed.top - gShadowT };
    gHudSize = SIZE{ cardW + gShadowL + gShadowR, cardH + gShadowT + gShadowB };

    // Render premultiplied ARGB surface BEFORE showing so there is zero frame flash.
    RenderHudLayered(gHudHwnd);
    SetWindowPos(
        gHudHwnd, HWND_TOPMOST,
        0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    SetTimer(gHudHwnd, kGuardTimerId, kGuardTimerMs, nullptr);
}

inline void RefreshBrushSizeRowLive(bool forcePreviewRender = false) noexcept {
    if (!gSession.visible || !gHudHwnd || !IsWindow(gHudHwnd)) return;
    if (!IsOnHostUiThread() || gWritingProperty) return;

    int brushRowIdx = -1;
    for (int i = 0; i < static_cast<int>(gRows.size()); ++i) {
        if (gRows[i].id == ItemId::BrushSize) {
            brushRowIdx = i;
            break;
        }
    }
    if (brushRowIdx >= 0 && gSession.draggingRow == brushRowIdx) return;
    if (brushRowIdx < 0 && !gPreviewActive) return;

    const int32_t sizePropId = (brushRowIdx >= 0) ? gRows[brushRowIdx].activePropId : gPreviewSizePropId;

    NativeShared tm = AcquireToolManager();
    if (!tm.object) {
        ReleaseNative(tm);
        if (forcePreviewRender && gPreviewActive && gPreviewParams.valid) {
            RenderPreviewLayered();
        }
        return;
    }
    NativeSLength len{};
    bool ok = false;
    __try {
        ok = RawFn<ToolMgrGetPropSLengthFn>(gBinding.rvaToolMgrGetPropSLength)(
                 tm.object, sizePropId, kSubToolMode, &len) != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
    }
    ReleaseNative(tm);

    bool previewRendered = false;
    if (ok && std::isfinite(len.value) && len.value > 0.0) {
        if (brushRowIdx >= 0 &&
            (std::fabs(len.value - gRows[brushRowIdx].value) >= 0.05 ||
             len.unit != gRows[brushRowIdx].lengthUnit)) {
            gRows[brushRowIdx].value = len.value;
            gRows[brushRowIdx].lengthUnit = len.unit;
            RenderHudLayered(gHudHwnd);
        }
        if (gPreviewActive && gPreviewParams.valid &&
            (std::fabs(len.value - gPreviewParams.brushSize) >= 0.05 ||
             len.unit != gPreviewParams.lengthUnit)) {
            gPreviewParams.brushSize = len.value;
            gPreviewParams.lengthUnit = len.unit;
            RenderPreviewLayered();
            previewRendered = true;
        }
    }
    if (forcePreviewRender && !previewRendered && gPreviewActive && gPreviewParams.valid) {
        RenderPreviewLayered();
    }
}

inline bool ReadBrushSizeChangeStateSeh(
    void* self, void* ctx, void*& outPwView, double& outCx, double& outCy) noexcept
{
    outPwView = nullptr;
    outCx = 0.0;
    outCy = 0.0;
    if (!self || !ctx || !gBinding.present || gBinding.offBrushSizeCenter == 0) return false;
    if (!NativeReadable(ctx, 0x18) || !NativeReadable(self, static_cast<size_t>(gBinding.offBrushSizeCenter) + 16)) {
        return false;
    }
    __try {
        outPwView = *reinterpret_cast<void* const*>(Bytes(ctx) + 0x10);
        outCx     = *reinterpret_cast<const double*>(Bytes(self) + gBinding.offBrushSizeCenter);
        outCy     = *reinterpret_cast<const double*>(Bytes(self) + gBinding.offBrushSizeCenter + 8);
        return (outPwView != nullptr) && std::isfinite(outCx) && std::isfinite(outCy);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        outPwView = nullptr;
        return false;
    }
}

// Keeps our pen-tip preview locked at the modifier-triggered pen-tip anchor position during
// PWBrushSizeChange::Down / Move (never jumping to CSP's edge-drag offset [self+offBrushSizeCenter]
// = clickPos - dir*R), while refreshing live zoom/DPI and revealing at cursor if triggered off-canvas.
inline bool SyncPreviewWithNativeBrushSizeChange(void* self, void* ctx, bool allowReveal) noexcept {
    if (!gSession.visible || gSession.sticky || !IsOnHostUiThread()) return false;
    if (!GetConfig().tipColorPreview) return false;
    void* pwView = nullptr;
    double cx = 0.0, cy = 0.0;
    const bool hasNativeView = ReadBrushSizeChangeStateSeh(self, ctx, pwView, cx, cy);

    CanvasFlipModule::CanvasTransformInfo xform{};
    if (hasNativeView) {
        int32_t unusedSx = 0, unusedSy = 0;
        CanvasFlipModule::ConvertViewLocalPointToScreen(
            pwView, std::round(cx), std::round(cy), unusedSx, unusedSy, &xform);
    }

    if (!gPreviewActive && allowReveal) {
        POINT clickPt{};
        if (!GetCursorPos(&clickPt)) return false;
        NativeShared tm = AcquireToolManager();
        if (tm.object) {
            RectI work{ 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
            if (HMONITOR mon = MonitorFromPoint(clickPt, MONITOR_DEFAULTTONEAREST)) {
                MONITORINFO mi{ sizeof(mi) };
                if (GetMonitorInfoW(mon, &mi)) {
                    work = RectI{ mi.rcWork.left, mi.rcWork.top, mi.rcWork.right, mi.rcWork.bottom };
                }
            }
            const float shortSide = static_cast<float>((std::min)(work.Width(), work.Height()));
            gPreviewMaxDiam = std::clamp(0.72f * shortSide, 320.0f, 720.0f);
            if (PopulatePreviewParamsFromActiveTool(tm.object, clickPt, gPreviewParams)) {
                if (xform.valid) {
                    gPreviewParams.screenPxPerCanvasPx = xform.screenPxPerCanvasPx;
                    gPreviewParams.canvasDpi = xform.canvasDpi;
                }
                ShowPreviewAtAnchor(GetHostMainHwnd(), clickPt, work);
                if (gHudHwnd && IsWindow(gHudHwnd)) {
                    SetWindowPos(gHudHwnd, HWND_TOPMOST, 0, 0, 0, 0,
                                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                }
                ReleaseNative(tm);
                return true;
            }
        }
        ReleaseNative(tm);
        return false;
    }

    if (!gPreviewActive || !gPreviewParams.valid) return false;

    bool changed = false;
    if (xform.valid) {
        if (std::fabs(gPreviewParams.screenPxPerCanvasPx - xform.screenPxPerCanvasPx) > 1e-4 ||
            std::fabs(gPreviewParams.canvasDpi - xform.canvasDpi) > 1e-2) {
            changed = true;
        }
        gPreviewParams.screenPxPerCanvasPx = xform.screenPxPerCanvasPx;
        gPreviewParams.canvasDpi = xform.canvasDpi;
    }
    return changed;
}

// ============================================================================
// Modifier Trigger Evaluation & UI-Thread Input Hook (zero global hooks)
// ============================================================================
inline void EvaluateModifierTrigger(void* toolMgrHint, bool ctrlDown, bool altDown, bool shiftDown) noexcept {
    if (!nativeCallbacksActive.load(std::memory_order_acquire) ||
        gShuttingDown.load(std::memory_order_acquire) ||
        !gHooksInstalled.load(std::memory_order_acquire) ||
        !IsOnHostUiThread()) {
        return;
    }

    const Config cfg = GetConfig();
    if (!cfg.enabled || (cfg.triggerMods & kAllTriggerModsMask) == 0u || (cfg.itemMask & kAllItemsMask) == 0u) {
        if (!gSession.sticky && (gSession.visible || gSession.modifierActive)) {
            const HudAction act = gSession.OnModifierChanged(false, false);
            if (act == HudAction::Hide) {
                HideHudWindow();
            }
        }
        return;
    }

    if (!IsHostReadyForHud()) {
        if (gSession.visible || gSession.modifierActive) {
            gSession.OnForceClose();
            HideHudWindow();
        }
        return;
    }

    const bool active = (!gSession.sticky && (gSession.visible || gSession.modifierSuppressed))
        ? AreTriggerModifiersHeld(cfg.triggerMods, ctrlDown, altDown, shiftDown)
        : MatchesTriggerModifiers(cfg.triggerMods, ctrlDown, altDown, shiftDown);

    if (active == gSession.modifierActive) return;

    if (active) {
        if (gSession.sticky || gSession.modifierSuppressed) {
            gSession.OnModifierChanged(true, false);
            return;
        }
        if (!IsCursorOverHostProcess()) return;

        NativeShared acquired{};
        void* tm = toolMgrHint;
        if (!tm) {
            acquired = AcquireToolManager();
            tm = acquired.object;
        }
        std::vector<HudRow> rows;
        const bool canShow = tm && PopulateRowsFromActiveTool(tm, cfg.itemMask, rows);
        const HudAction act = gSession.OnModifierChanged(true, canShow);
        if (act == HudAction::Show) {
            gRows = std::move(rows);
            ShowHudAtCursorUpperRight(tm, cfg, true);
        }
        if (acquired.control || acquired.object) {
            ReleaseNative(acquired);
        }
    } else {
        const HudAction act = gSession.OnModifierChanged(false, false);
        if (act == HudAction::Hide) {
            HideHudWindow();
        }
    }
}

LRESULT CALLBACK HudGetMsgProc(int code, WPARAM wParam, LPARAM lParam) {
    if (code == HC_ACTION && wParam == PM_REMOVE && lParam != 0 &&
        nativeCallbacksActive.load(std::memory_order_acquire) &&
        !gShuttingDown.load(std::memory_order_acquire) &&
        gHooksInstalled.load(std::memory_order_acquire)) {
        const auto* msg = reinterpret_cast<const MSG*>(lParam);
        const UINT m = msg->message;
        if (m == WM_ACTIVATEAPP && msg->wParam == FALSE) {
            if (gSession.visible || gSession.modifierActive) {
                gSession.OnForceClose();
                HideHudWindow();
            }
        } else if (m == WM_KEYDOWN || m == WM_SYSKEYDOWN || m == WM_KEYUP || m == WM_SYSKEYUP) {
            const WPARAM vk = msg->wParam;
            if (IsModifierVk(vk)) {
                bool ctrlDown = false, altDown = false, shiftDown = false;
                ReadLiveAsyncModifiers(ctrlDown, altDown, shiftDown);
                const bool isDown = (m == WM_KEYDOWN || m == WM_SYSKEYDOWN);
                if (vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL) ctrlDown = isDown;
                else if (vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU) altDown = isDown;
                else if (vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT) shiftDown = isDown;
                EvaluateModifierTrigger(nullptr, ctrlDown, altDown, shiftDown);
            } else if ((m == WM_KEYDOWN || m == WM_SYSKEYDOWN) &&
                       vk != VK_CAPITAL && vk != VK_NUMLOCK && vk != VK_SCROLL) {
                const HudAction act = gSession.OnNonModifierKeyDown(vk == VK_ESCAPE);
                if (act == HudAction::Hide) {
                    HideHudWindow();
                }
            }
        } else if (gSession.visible && gSession.sticky &&
                   (m == WM_LBUTTONDOWN || m == WM_RBUTTONDOWN || m == WM_MBUTTONDOWN ||
                    m == WM_NCLBUTTONDOWN || m == WM_NCRBUTTONDOWN ||
                    m == 0x0246u /* WM_POINTERDOWN */ || m == 0x0242u /* WM_NCPOINTERDOWN */)) {
            if (msg->hwnd != gHudHwnd && (!gHudHwnd || !IsChild(gHudHwnd, msg->hwnd))) {
                const HudAction act = gSession.OnOutsideClick();
                if (act == HudAction::Hide) {
                    HideHudWindow();
                }
            }
        }
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

inline void EnsureUiThreadHookInstalled() noexcept {
    if (gShuttingDown.load(std::memory_order_acquire) ||
        !gHooksInstalled.load(std::memory_order_acquire)) {
        return;
    }
    if (gGetMsgHook.load(std::memory_order_acquire) != nullptr) return;
    if (!IsOnHostUiThread()) return;
    HHOOK hk = SetWindowsHookExW(WH_GETMESSAGE, HudGetMsgProc, nullptr, GetCurrentThreadId());
    if (hk) {
        HHOOK expected = nullptr;
        if (!gGetMsgHook.compare_exchange_strong(expected, hk, std::memory_order_acq_rel)) {
            UnhookWindowsHookEx(hk);
        }
    }
}

// ============================================================================
// Native Hooks (2 core + 1 optional Down center-sync hook, zero collisions)
// ============================================================================
void HookToolMgrUpdateCursor(void* toolMgr) {
    if (gOrigToolMgrUpdateCursor) {
        gOrigToolMgrUpdateCursor(toolMgr);
    }
    if (!nativeCallbacksActive.load(std::memory_order_acquire) ||
        gShuttingDown.load(std::memory_order_acquire) ||
        !gHooksInstalled.load(std::memory_order_acquire)) {
        return;
    }
    if (!toolMgr || !IsOnHostUiThread()) return;
    EnsureUiThreadHookInstalled();

    bool ctrlDown = false, altDown = false, shiftDown = false;
    ReadLiveAsyncModifiers(ctrlDown, altDown, shiftDown);
    if (!ctrlDown && !altDown && !shiftDown && !gSession.visible && GetConfig().tipColorPreview) {
        RefreshCachedBrushTipForHover(toolMgr);
    }
    EvaluateModifierTrigger(toolMgr, ctrlDown, altDown, shiftDown);
}

void HookBrushSizeChangeDown(void* self, void* ctx, void* flag) {
    if (gOrigBrushSizeChangeDown) {
        gOrigBrushSizeChangeDown(self, ctx, flag);
    }
    if (!nativeCallbacksActive.load(std::memory_order_acquire) ||
        gShuttingDown.load(std::memory_order_acquire) ||
        !gSession.visible) {
        return;
    }
    const bool synced = SyncPreviewWithNativeBrushSizeChange(self, ctx, true);
    RefreshBrushSizeRowLive(synced);
}

void HookOverlayUpdate(
    void* overlay,
    NativeShared* viewSp,
    const POINT* pos,
    int32_t flag,
    void* a5,
    uint64_t a6,
    uint64_t a7,
    void* a8,
    uint64_t a9,
    void* a10)
{
    if (!gOrigOverlayUpdate) return;
    if (overlay && IsOnHostUiThread()) {
        gLastOverlayObj = overlay;
    }
    if (nativeCallbacksActive.load(std::memory_order_acquire) &&
        !gShuttingDown.load(std::memory_order_acquire) &&
        gHooksInstalled.load(std::memory_order_acquire) &&
        gPreviewActive &&
        IsOnHostUiThread() &&
        GetConfig().tipColorPreview) {
        const POINT hiddenPos{ -1, -1 };
        gOrigOverlayUpdate(overlay, viewSp, &hiddenPos, flag, a5, a6, a7, a8, a9, a10);
        return;
    }
    gOrigOverlayUpdate(overlay, viewSp, pos, flag, a5, a6, a7, a8, a9, a10);
}

void HookBrushSizeChangeMove(void* self, void* ctx, void* flag) {
    if (gOrigBrushSizeChangeMove) {
        gOrigBrushSizeChangeMove(self, ctx, flag);
    }
    if (!nativeCallbacksActive.load(std::memory_order_acquire) ||
        gShuttingDown.load(std::memory_order_acquire) ||
        !gSession.visible) {
        return;
    }
    const bool synced = SyncPreviewWithNativeBrushSizeChange(self, ctx, false);
    RefreshBrushSizeRowLive(synced);
}

} // namespace

// ============================================================================
// Public Module API
// ============================================================================
void Prepare(const wchar_t* ini, bool supported) noexcept {
    AcquireSRWLockExclusive(&gConfigLock);
    gIniPath = (ini && *ini) ? std::wstring(ini) : std::wstring();
    Config loaded = DefaultConfig();
    SnapStore loadedSnaps{};
    if (!gIniPath.empty()) {
        loaded.enabled = GetPrivateProfileIntW(L"BrushSizeHud", L"Enabled", 1, gIniPath.c_str()) != 0;
        const UINT mask = GetPrivateProfileIntW(
            L"BrushSizeHud", L"ItemsMask", static_cast<INT>(kDefaultItemMask), gIniPath.c_str());
        loaded.itemMask = static_cast<uint32_t>(mask);
        const UINT anchorVal = GetPrivateProfileIntW(
            L"BrushSizeHud", L"Anchor", static_cast<INT>(kDefaultAnchor), gIniPath.c_str());
        loaded.anchor = static_cast<AnchorPos>(anchorVal);
        wchar_t oxBuf[32]{}, oyBuf[32]{};
        GetPrivateProfileStringW(L"BrushSizeHud", L"OffsetX", L"", oxBuf, _countof(oxBuf), gIniPath.c_str());
        GetPrivateProfileStringW(L"BrushSizeHud", L"OffsetY", L"", oyBuf, _countof(oyBuf), gIniPath.c_str());
        loaded.offsetX = ParseIniOffsetPx(oxBuf, kDefaultOffsetX);
        loaded.offsetY = ParseIniOffsetPx(oyBuf, kDefaultOffsetY);
        loaded.triggerMods = static_cast<uint32_t>(GetPrivateProfileIntW(
            L"BrushSizeHud", L"TriggerMods", static_cast<INT>(kDefaultTriggerMods), gIniPath.c_str()));
        loaded.tipColorPreview = GetPrivateProfileIntW(L"BrushSizeHud", L"TipColorPreview", 0, gIniPath.c_str()) != 0;
        for (size_t slot = 0; slot < kSnapSlotCount; ++slot) {
            wchar_t snapBuf[256]{};
            GetPrivateProfileStringW(
                L"BrushSizeHud", SnapIniKeyForSlot(slot), L"",
                snapBuf, _countof(snapBuf), gIniPath.c_str());
            loadedSnaps.slots[slot] = ParseSnapListFromIni(snapBuf, slot);
        }
    }
    gConfig = SanitizeConfig(loaded);
    gSnapStore = loadedSnaps;
    ReleaseSRWLockExclusive(&gConfigLock);
    gSupported.store(supported, std::memory_order_release);
}

bool InitializeHooks(void* base, const CspProfileV2::BrushSizeHudBinding* binding) noexcept {
    if (!base || !binding || !binding->present) {
        gSupported.store(false, std::memory_order_release);
        return false;
    }
    if (gHooksInstalled.load(std::memory_order_acquire)) {
        return true;
    }

    auto* hostBytes = static_cast<unsigned char*>(base);
    const uintptr_t baseAddr = reinterpret_cast<uintptr_t>(hostBytes);

    // Verify all helper & data-ref byte guards before patching anything
    if (!binding->helperGuards.empty()) {
        if (CspProfileV2::VerifyGuards(baseAddr, binding->helperGuards,
                                       CspProfileV2::DefaultProcessMemReader) !=
            CspProfileV2::ModuleStatus::Ready) {
            CspIdleLog("BrushSizeHud: helper guard verification failed; disabled.");
            gSupported.store(false, std::memory_order_release);
            return false;
        }
    }

    // Verify hook prologues (exact/masked bytes >= 12) and capture live bytes for InstallNativeHook
    uint8_t actualCursor[32]{};
    uint8_t actualMove[32]{};
    if (CspProfileV2::VerifyGuardAndRead(baseAddr, binding->guardToolMgrUpdateCursor,
                                         CspProfileV2::DefaultProcessMemReader, actualCursor) !=
            CspProfileV2::ModuleStatus::Ready ||
        CspProfileV2::VerifyGuardAndRead(baseAddr, binding->guardBrushSizeChangeMove,
                                         CspProfileV2::DefaultProcessMemReader, actualMove) !=
            CspProfileV2::ModuleStatus::Ready) {
        CspIdleLog("BrushSizeHud: hook prologue guard mismatch; disabled.");
        gSupported.store(false, std::memory_order_release);
        return false;
    }

    gHost = hostBytes;
    gBinding = *binding;
    gShuttingDown.store(false, std::memory_order_release);

    const bool ok1 = InstallNativeHook(
        gHost + gBinding.rvaToolMgrUpdateCursor,
        reinterpret_cast<void*>(&HookToolMgrUpdateCursor),
        actualCursor,
        gBinding.guardToolMgrUpdateCursor.len,
        &gOrigToolMgrUpdateCursor) != nullptr;
    const bool ok2 = ok1 && InstallNativeHook(
        gHost + gBinding.rvaBrushSizeChangeMove,
        reinterpret_cast<void*>(&HookBrushSizeChangeMove),
        actualMove,
        gBinding.guardBrushSizeChangeMove.len,
        &gOrigBrushSizeChangeMove) != nullptr;

    if (!ok1 || !ok2) {
        CspIdleLog("BrushSizeHud: InstallNativeHook failed; disabled.");
        gSupported.store(false, std::memory_order_release);
        return false;
    }

    // Optional PWBrushSizeChange::Down hook for pixel-exact native brush-size outline center sync
    bool downHooked = false;
    if (gBinding.rvaBrushSizeChangeDown && gBinding.hasGuardBrushSizeChangeDown) {
        uint8_t actualDown[32]{};
        if (CspProfileV2::VerifyGuardAndRead(baseAddr, gBinding.guardBrushSizeChangeDown,
                                             CspProfileV2::DefaultProcessMemReader, actualDown) ==
            CspProfileV2::ModuleStatus::Ready) {
            downHooked = InstallNativeHook(
                gHost + gBinding.rvaBrushSizeChangeDown,
                reinterpret_cast<void*>(&HookBrushSizeChangeDown),
                actualDown,
                gBinding.guardBrushSizeChangeDown.len,
                &gOrigBrushSizeChangeDown) != nullptr;
        }
    }

    // Optional PWBrushCursorOverlay::Update hook to cleanly suppress native/resize outline while tip preview is active
    bool overlayHooked = false;
    if (gBinding.rvaOverlayUpdate && gBinding.hasGuardOverlayUpdate) {
        uint8_t actualOverlay[32]{};
        if (CspProfileV2::VerifyGuardAndRead(baseAddr, gBinding.guardOverlayUpdate,
                                             CspProfileV2::DefaultProcessMemReader, actualOverlay) ==
            CspProfileV2::ModuleStatus::Ready) {
            overlayHooked = InstallNativeHook(
                gHost + gBinding.rvaOverlayUpdate,
                reinterpret_cast<void*>(&HookOverlayUpdate),
                actualOverlay,
                gBinding.guardOverlayUpdate.len,
                &gOrigOverlayUpdate) != nullptr;
        }
    }

    gHooksInstalled.store(true, std::memory_order_release);
    gSupported.store(true, std::memory_order_release);

    char msg[336];
    const Config cfgNow = GetConfig();
    sprintf_s(msg,
              "BrushSizeHud: ready (updateCursor=0x%x, move=0x%x, down=0x%x(%d), overlayUpd=0x%x(%d), tipSpec=0x%x, tipImg=0x%x, activeOff=0x%x, centerOff=0x%x, enabled=%d, mask=0x%x, mods=0x%x, tipColor=%d).",
              gBinding.rvaToolMgrUpdateCursor, gBinding.rvaBrushSizeChangeMove,
              gBinding.rvaBrushSizeChangeDown, downHooked ? 1 : 0,
              gBinding.rvaOverlayUpdate, overlayHooked ? 1 : 0,
              gBinding.rvaBuildBrushTipSpec, gBinding.rvaPatternGetTipImage,
              static_cast<unsigned>(gBinding.offBrushSizeActive),
              static_cast<unsigned>(gBinding.offBrushSizeCenter),
              cfgNow.enabled ? 1 : 0, cfgNow.itemMask, cfgNow.triggerMods, cfgNow.tipColorPreview ? 1 : 0);
    CspIdleLog(msg);
    return true;
}

bool Available() noexcept {
    return gSupported.load(std::memory_order_acquire) && gHooksInstalled.load(std::memory_order_acquire);
}

bool ToggleFromShortcut() noexcept {
    if (!Available() || !nativeCallbacksActive.load(std::memory_order_acquire) ||
        gShuttingDown.load(std::memory_order_acquire)) {
        return false;
    }
    if (!IsOnHostUiThread()) return false;
    EnsureUiThreadHookInstalled();

    if (gSession.visible) {
        const HudAction act = gSession.OnShortcutToggle(false);
        if (act == HudAction::Hide) {
            HideHudWindow();
        }
        return true;
    }

    if (!IsHostReadyForHud()) return false;

    const Config cfg = GetConfig();
    if ((cfg.itemMask & kAllItemsMask) == 0u) return false;

    NativeShared tm = AcquireToolManager();
    if (!tm.object) {
        ReleaseNative(tm);
        return false;
    }

    std::vector<HudRow> rows;
    const bool canShow = PopulateRowsFromActiveTool(tm.object, cfg.itemMask, rows);
    const HudAction act = gSession.OnShortcutToggle(canShow);
    if (act == HudAction::Show) {
        gRows = std::move(rows);
        ShowHudAtCursorUpperRight(tm.object, cfg, false);
    }
    ReleaseNative(tm);
    return act == HudAction::Show;
}

Config GetConfig() noexcept {
    AcquireSRWLockShared(&gConfigLock);
    Config c = gConfig;
    ReleaseSRWLockShared(&gConfigLock);
    return c;
}

bool SaveConfigToIni(const Config& rawCfg) noexcept {
    const Config cfg = SanitizeConfig(rawCfg);
    std::wstring path;
    AcquireSRWLockShared(&gConfigLock);
    path = gIniPath;
    ReleaseSRWLockShared(&gConfigLock);
    if (path.empty()) return false;

    wchar_t maskBuf[32]{}, anchorBuf[32]{}, oxBuf[32]{}, oyBuf[32]{}, modsBuf[32]{};
    swprintf_s(maskBuf, L"%u", static_cast<unsigned>(cfg.itemMask));
    swprintf_s(anchorBuf, L"%u", static_cast<unsigned>(cfg.anchor));
    swprintf_s(oxBuf, L"%d", cfg.offsetX);
    swprintf_s(oyBuf, L"%d", cfg.offsetY);
    swprintf_s(modsBuf, L"%u", static_cast<unsigned>(cfg.triggerMods));

    const bool ok1 = WritePrivateProfileStringW(L"BrushSizeHud", L"Enabled", cfg.enabled ? L"1" : L"0", path.c_str()) != FALSE;
    const bool ok2 = WritePrivateProfileStringW(L"BrushSizeHud", L"ItemsMask", maskBuf, path.c_str()) != FALSE;
    const bool ok3 = WritePrivateProfileStringW(L"BrushSizeHud", L"Anchor", anchorBuf, path.c_str()) != FALSE;
    const bool ok4 = WritePrivateProfileStringW(L"BrushSizeHud", L"OffsetX", oxBuf, path.c_str()) != FALSE;
    const bool ok5 = WritePrivateProfileStringW(L"BrushSizeHud", L"OffsetY", oyBuf, path.c_str()) != FALSE;
    const bool ok6 = WritePrivateProfileStringW(L"BrushSizeHud", L"TriggerMods", modsBuf, path.c_str()) != FALSE;
    const bool ok7 = WritePrivateProfileStringW(L"BrushSizeHud", L"TipColorPreview", cfg.tipColorPreview ? L"1" : L"0", path.c_str()) != FALSE;
    return ok1 && ok2 && ok3 && ok4 && ok5 && ok6 && ok7;
}

bool SetConfig(const Config& rawCfg, bool persistToIni) noexcept {
    const Config cfg = SanitizeConfig(rawCfg);
    AcquireSRWLockExclusive(&gConfigLock);
    gConfig = cfg;
    ReleaseSRWLockExclusive(&gConfigLock);

    if (IsOnHostUiThread()) {
        if (!cfg.tipColorPreview && gPreviewActive) {
            HidePreviewWindow();
        }
        if (gSession.visible) {
            const bool noItems = (cfg.itemMask & kAllItemsMask) == 0u;
            const bool modDisabled = !cfg.enabled || (cfg.triggerMods & kAllTriggerModsMask) == 0u;
            if (noItems || (!gSession.sticky && modDisabled)) {
                gSession.OnForceClose();
                HideHudWindow();
            }
        }
    }
    if (persistToIni) {
        return SaveConfigToIni(cfg);
    }
    return true;
}

void Shutdown() noexcept {
    gShuttingDown.store(true, std::memory_order_release);
    if (HHOOK hk = gGetMsgHook.exchange(nullptr, std::memory_order_acq_rel)) {
        UnhookWindowsHookEx(hk);
    }
    if (IsOnHostUiThread()) {
        gSession.OnForceClose();
        HidePreviewWindow();
        if (gPreviewHwnd && IsWindow(gPreviewHwnd)) {
            DestroyWindow(gPreviewHwnd);
        }
        gPreviewHwnd = nullptr;
        if (gHudHwnd && IsWindow(gHudHwnd)) {
            KillTimer(gHudHwnd, kGuardTimerId);
            DestroyWindow(gHudHwnd);
        }
        gHudHwnd = nullptr;
        DestroyFonts();
    }
    gHooksInstalled.store(false, std::memory_order_release);
    gSupported.store(false, std::memory_order_release);
    gOrigToolMgrUpdateCursor = nullptr;
    gOrigBrushSizeChangeDown = nullptr;
    gOrigBrushSizeChangeMove = nullptr;
    gOrigOverlayUpdate = nullptr;
    gLastOverlayObj = nullptr;
    gPausedBrushLabTipCursor = false;
    gPreviewTipMask.clear();
    gPreviewTipMaskW = 0;
    gPreviewTipMaskH = 0;
    gCachedTip = CachedBrushTip{};
    gLastLoggedTipPat = nullptr;
    gLastLoggedTipFlags = 0xFFFFFFFFu;
    gLastLoggedTipW = -1;
    gLastLoggedTipH = -1;
    gLastLoggedTipSrc = -1;
}

} // namespace BrushSizeHudModule
