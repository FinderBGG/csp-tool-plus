#define NOMINMAX
#include "SearchBoxPopupModule.h"
#include "SearchBoxPopupMath.h"
#include "ChannelBBindings.h"
#include "CspPlus.h"
#include "NativeBridge.h"
#include "NativeSkin.h"
#include <dwmapi.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")

namespace SearchBoxPopupModule {
namespace {

using namespace SearchBoxPopupMath;

// Native CSP function signatures (strictly Profile v2 bound, zero hardcoded RVAs)
using LayerKeywordFieldCtorFn         = NativeShared* (*)(NativeShared* out);
using LayerKeywordFieldDtorFn         = void* (*)(void* self, uint32_t flags);
using LayerKeywordFieldOnDrawFn       = void (*)(void* self, void* dc);
using RunInlineEditFn                 = int (*)(void* outPwString, void* opts, void* callbacks);
using ClearableBeginInlineEditFn      = void (*)(void* clearable);
using LayerKeywordFieldClearHistoryFn = void (*)(void* kw);
using LayerKeywordFieldSyncPopupFn    = void (*)(void* kw);

using PopupEditCreateFn          = NativeShared* (*)(NativeShared* outSp, void* opts, void* callbacks);
using PopupEditGetEditBoxFn      = NativeShared* (*)(NativeShared* outEditSp, NativeShared* popupSp);
using PopupEditExecuteModalFn    = int (*)(NativeShared* popupSp, void* outPwString, int arg3, uint32_t flags);
using EditBoxGetLiveTextFn       = void (*)(void* editBox, void* pwStringOut);
using EditBoxSetLiveTextFn       = void (*)(void* editBox, const void* pwString);
using EditBoxSetTextFn           = void (*)(NativeShared* editBoxSp, const void* pwString);
using PopupBtnShowMenuFn         = void (*)(void* popupBtn, int flag);
using WindowCloseFn              = void (*)(void* pwWindow);
using ViewInvalidateFn           = void (*)(void* view);
using ViewGetRectFn              = void (*)(void* view, RECT* outRect);
using ViewIsVisibleFn            = int (*)(void* view);
using ViewConvertRectToScreenFn  = int (*)(void* view, RECT* outScreen, const RECT* inLocal);
using ViewGetWindowFn            = NativeShared* (*)(void* view, NativeShared* outWin);
using PwStrCtorFn                = void* (*)(void* s);
using PwStrDtorFn                = void* (*)(void* s);
using PwStrResizeFn              = wchar_t* (*)(void* s, int len);

constexpr wchar_t  kHelperClassName[]      = L"CSPToolPLUS.SearchBoxInlineHelper.1";
constexpr wchar_t  kChromeClassName[]      = L"CSPToolPLUS.SearchBoxChrome.1";
constexpr wchar_t  kHistoryDropClassName[] = L"CSPToolPLUS.SearchBoxHistoryDrop.1";
constexpr UINT     kMsgBeginInlineEdit     = WM_APP + 0x43;
constexpr UINT     kMsgChromeClear         = WM_APP + 0x44;
constexpr UINT     kMsgChromeHistory       = WM_APP + 0x45;
constexpr UINT     kMsgHistoryItemClick    = WM_APP + 0x47;
constexpr UINT     kMsgClearHistory        = WM_APP + 0x48;
constexpr UINT_PTR kChromeSyncTimerId      = 0x5321;
constexpr UINT     kChromeSyncTimerMs      = 25;
constexpr size_t   kFastKwCacheSlots       = 4;

// Global module state
unsigned char*                      gHost = nullptr;
CspProfileV2::SearchBoxPopupBinding gBinding{};
std::wstring                        gIniPath;
SRWLOCK                             gConfigLock = SRWLOCK_INIT;
Config                              gConfig = DefaultConfig();

std::atomic<bool>  gSupported{false};
std::atomic<bool>  gHooksInstalled{false};
std::atomic<bool>  gShuttingDown{false};
std::atomic<bool>  gInRunInlineEdit{false};
std::atomic<DWORD> gUiThreadId{0};
std::atomic<int>   gExpandLogCount{0};
std::atomic<int>   gSnapLogCount{0};

// Originals
LayerKeywordFieldCtorFn   gOrigLayerKeywordFieldCtor   = nullptr;
LayerKeywordFieldDtorFn   gOrigLayerKeywordFieldDtor   = nullptr;
LayerKeywordFieldOnDrawFn gOrigLayerKeywordFieldOnDraw = nullptr;
RunInlineEditFn           gOrigRunInlineEdit           = nullptr;

// Fast wait-free pointer cache for HookLayerKeywordFieldOnDraw so steady-state paint overhead is ~2ns
std::array<std::atomic<uintptr_t>, kFastKwCacheSlots> gFastKwCache{};
std::mutex         gTrackMutex;
std::vector<void*> gKeywordFields; // URLayerKeywordField* (Quick Access + Layer Search)

// UI-thread click-anywhere, flush dual-wing chrome, and live native history dropdown state
HHOOK gMouseHook = nullptr;
HWND  gHelperHwnd = nullptr;
HWND  gLeftWingHwnd = nullptr;    // Flush left [ 🔍▾ ] HWND_TOPMOST wing (zero overlap with PWPopupEditBox!)
HWND  gRightWingHwnd = nullptr;   // Flush right [ × ] HWND_TOPMOST wing (zero overlap with PWPopupEditBox!)
HWND  gHistoryDropHwnd = nullptr; // Flush below/above HWND_TOPMOST native search history dropdown!
bool  gClassesRegistered = false;
bool  gSwallowNextLButtonUp = false;

// Pending click-anywhere trigger -> helper HWND -> BeginInlineEdit -> HookRunInlineEdit
struct PendingInlineEdit {
    void* keywordField        = nullptr;
    void* clearable           = nullptr;
    RectI anchorRect{};
    bool  openHistoryDropdown = false;
};
std::mutex        gPendingMutex;
PendingInlineEdit gPendingEdit{};
bool              gHasPendingEdit = false;

// UI-thread-only context bridging BeginInlineEdit -> HookRunInlineEdit -> Chrome bar + History dropdown
bool  gForceExpandNextEdit        = false;
bool  gHasPendingAnchor           = false;
bool  gPendingOpenHistoryDropdown = false;
void* gPendingKeywordField        = nullptr;
RectI gPendingAnchorRect{};

// Active modal inline-edit session (UI thread only)
struct ChromeTheme {
    COLORREF bg         = RGB(46, 46, 46);
    COLORREF insetBg    = RGB(36, 36, 36);
    COLORREF border     = RGB(110, 110, 110);
    COLORREF accent     = RGB(86, 146, 228);
    COLORREF iconFg     = RGB(224, 224, 224);
    COLORREF iconMuted  = RGB(130, 130, 130);
    COLORREF hoverBg    = RGB(68, 68, 68);
    COLORREF divider    = RGB(74, 74, 74);
};
ChromeTheme              gChromeTheme{};
ExpandedBarLayout        gActiveBarLayout{};
HistoryDropdownLayout    gHistoryDropLayout{};
RectI                    gActiveWorkArea{};
int                      gActiveChromeDpi = 96;
ChromeButtonId           gChromeHover = ChromeButtonId::None;
int                      gHistoryDropHover = kHistoryHitNone;
bool                     gHistoryDropVisible = false;
void*                    gActiveKeywordField = nullptr;
void*                    gActivePopupWin = nullptr;
HWND                     gActivePopupHwnd = nullptr;
NativeShared             gActiveEditBoxSp{};
bool                     gActiveHasHistoryMenu = false;
bool                     gActiveHasText = false;
bool                     gChromeSnappedToLivePopup = false;
bool                     gChromeSnapLoggedThisOpen = false;
std::vector<std::wstring> gActiveHistoryItems;
std::wstring             gActiveHistoryCurrentKw;
std::wstring             gActiveHistoryClearLabel;
bool                     gHasPendingCommitKeyword = false;
std::wstring             gPendingCommitKeyword;
bool                     gClearHistoryAfterModal = false;
void*                    gPendingHistoryKeywordField = nullptr;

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

inline uintptr_t ReadVtableRva(void* obj) noexcept {
    if (!obj || !gHost) return 0;
    uintptr_t vt = 0;
    if (!ReadPtrSafe(reinterpret_cast<uintptr_t>(obj), &vt, sizeof(vt))) return 0;
    const uintptr_t base = reinterpret_cast<uintptr_t>(gHost);
    return (vt >= base) ? (vt - base) : 0;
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

inline void SafeInvalidatePwView(void* view) noexcept {
    if (!view || !gHost || !gBinding.rvaViewInvalidate) return;
    if (!NativeReadable(view, sizeof(void*))) return;
    void** vtbl = *reinterpret_cast<void***>(view);
    if (!vtbl || !NativeReadable(vtbl, 0x378) || !vtbl[0x370 / sizeof(void*)]) return;
    RawFn<ViewInvalidateFn>(gBinding.rvaViewInvalidate)(view);
}

inline bool ReadNativePwString(const void* pwStr, std::wstring& out) noexcept {
    out.clear();
    if (!pwStr) return false;
    const uintptr_t addr = reinterpret_cast<uintptr_t>(pwStr);
    uint32_t len = 0;
    if (!ReadPtrSafe(addr + gBinding.offPwStringLen, &len, sizeof(len))) return false;
    if (len == 0) return true;
    if (len > 4096) return false;
    uintptr_t heapPtr = 0;
    if (!ReadPtrSafe(addr + gBinding.offPwStringHeapPtr, &heapPtr, sizeof(heapPtr))) return false;
    const uintptr_t bufAddr = (heapPtr >= 0x10000) ? heapPtr : (addr + gBinding.offPwStringInlineBuf);
    out.resize(len);
    if (!ReadPtrSafe(bufAddr, out.data(), static_cast<size_t>(len) * sizeof(wchar_t))) {
        out.clear();
        return false;
    }
    return true;
}

inline bool WriteNativePwString(void* pwStr, const std::wstring& text) noexcept {
    if (!pwStr || !gHost || !gBinding.rvaPwStrResize) return false;
    const int len = static_cast<int>((std::min<size_t>)(text.size(), 4096));
    wchar_t* dst = RawFn<PwStrResizeFn>(gBinding.rvaPwStrResize)(pwStr, len);
    if (!dst) return false;
    if (len > 0) {
        memcpy(dst, text.data(), static_cast<size_t>(len) * sizeof(wchar_t));
    }
    dst[len] = L'\0';
    return true;
}

// PWString RAII wrapper (strictly Profile v2 bound)
struct NativePwString {
    alignas(8) unsigned char bytes[0x40]{};
    bool constructed = false;

    NativePwString() noexcept {
        if (gHost && gBinding.rvaPwStrCtor) {
            RawFn<PwStrCtorFn>(gBinding.rvaPwStrCtor)(bytes);
            constructed = true;
        }
    }
    ~NativePwString() noexcept {
        if (constructed && gHost && gBinding.rvaPwStrDtor) {
            RawFn<PwStrDtorFn>(gBinding.rvaPwStrDtor)(bytes);
        }
    }
    NativePwString(const NativePwString&) = delete;
    NativePwString& operator=(const NativePwString&) = delete;

    uint32_t Length() const noexcept {
        if (!constructed) return 0;
        uint32_t len = 0;
        memcpy(&len, bytes + gBinding.offPwStringLen, sizeof(len));
        return (len <= 16384) ? len : 0;
    }

    bool WriteEmpty() noexcept {
        if (!constructed || !gHost || !gBinding.rvaPwStrResize) return false;
        RawFn<PwStrResizeFn>(gBinding.rvaPwStrResize)(bytes, 0);
        return true;
    }

    bool WriteText(const std::wstring& text) noexcept {
        if (!constructed) return false;
        return WriteNativePwString(bytes, text);
    }
};

// Read CSP's live native search history vector from URLayerKeywordField + 0x2a0
// (std::vector<shared_ptr<PWString>>), current keyword (+0x240), and native localized
// "Clear history" label (+0x2d8).
void ReadNativeSearchHistory(
    void* kw,
    std::vector<std::wstring>& outItems,
    std::wstring& outActiveKeyword,
    std::wstring& outClearLabel) noexcept
{
    outItems.clear();
    outActiveKeyword.clear();
    outClearLabel = L"\x6e05\x9664\x641c\x7d22\x5386\x53f2"; // Fallback: "清除搜索历史"

    if (!kw || !NativeReadable(kw, gBinding.offKeywordClearHistoryLabel + 0x30)) return;
    if (ReadVtableRva(kw) != gBinding.rvaVtURLayerKeywordField) return;

    const uintptr_t kwAddr = reinterpret_cast<uintptr_t>(kw);

    // 1. Native history std::vector<shared_ptr<PWString>> at [kw + offKeywordHistoryVec]
    uintptr_t vecBegin = 0, vecEnd = 0;
    if (ReadPtrSafe(kwAddr + gBinding.offKeywordHistoryVec, &vecBegin, sizeof(vecBegin)) &&
        ReadPtrSafe(kwAddr + gBinding.offKeywordHistoryVec + sizeof(void*), &vecEnd, sizeof(vecEnd)) &&
        vecBegin >= 0x10000 && vecEnd >= vecBegin && ((vecEnd - vecBegin) % sizeof(NativeShared)) == 0) {
        const size_t rawCount = (vecEnd - vecBegin) / sizeof(NativeShared);
        const size_t count = (std::min<size_t>)(rawCount, 32);
        outItems.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            NativeShared sp{};
            if (!ReadPtrSafe(vecBegin + i * sizeof(NativeShared), &sp, sizeof(sp)) || !sp.object) continue;
            std::wstring s;
            if (ReadNativePwString(sp.object, s) && !s.empty()) {
                outItems.push_back(std::move(s));
            }
        }
    }

    // 2. Native active search keyword at [kw + offKeywordCurrentText]
    ReadNativePwString(reinterpret_cast<const void*>(kwAddr + gBinding.offKeywordCurrentText), outActiveKeyword);

    // 3. CSP's own localized "Clear history" string at [kw + offKeywordClearHistoryLabel]
    std::wstring nativeClearLabel;
    if (ReadNativePwString(reinterpret_cast<const void*>(kwAddr + gBinding.offKeywordClearHistoryLabel), nativeClearLabel) &&
        !nativeClearLabel.empty()) {
        outClearLabel = std::move(nativeClearLabel);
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

inline bool IsPointOccludedForHost(POINT screenPt, HWND hostHwnd) noexcept {
    if (!hostHwnd || !IsWindow(hostHwnd)) return true;
    HWND hostRoot = GetAncestor(hostHwnd, GA_ROOT);
    if (!hostRoot) hostRoot = hostHwnd;
    HWND hit = WindowFromPoint(screenPt);
    if (!hit) return true;
    auto matchesHost = [&](HWND cand) noexcept {
        if (!cand) return false;
        if (cand == hostHwnd || cand == hostRoot) return true;
        if (IsChild(hostHwnd, cand) || IsChild(hostRoot, cand)) return true;
        HWND candRoot = GetAncestor(cand, GA_ROOT);
        return candRoot == hostRoot;
    };
    if (matchesHost(hit)) return false;
    for (HWND cur = GetTopWindow(nullptr); cur; cur = GetWindow(cur, GW_HWNDNEXT)) {
        if (!IsWindowVisible(cur) || IsIconic(cur)) continue;
        RECT r{};
        if (!GetWindowRect(cur, &r) || !PtInRect(&r, screenPt)) continue;
        const LONG_PTR ex = GetWindowLongPtrW(cur, GWL_EXSTYLE);
        if ((ex & WS_EX_TRANSPARENT) != 0) continue;
        return !matchesHost(cur);
    }
    return true;
}

inline int QueryPointDpi(POINT pt, HWND fallbackHwnd) noexcept {
    if (HMODULE shcore = GetModuleHandleW(L"shcore.dll")) {
        using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
        if (auto fn = reinterpret_cast<GetDpiForMonitorFn>(GetProcAddress(shcore, "GetDpiForMonitor"))) {
            if (HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST)) {
                UINT dx = 96, dy = 96;
                if (SUCCEEDED(fn(mon, 0, &dx, &dy)) && dx >= 72 && dx <= 480) return static_cast<int>(dx);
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
    return 96;
}

inline RectI QueryMonitorWorkArea(POINT pt) noexcept {
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    if (mon && GetMonitorInfoW(mon, &mi)) {
        return RectI{mi.rcWork.left, mi.rcWork.top, mi.rcWork.right, mi.rcWork.bottom};
    }
    return RectI{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
}

inline bool QueryViewScreenRect(void* view, RectI& out) noexcept {
    out = RectI{};
    if (!view || !gHost || !gBinding.rvaViewGetRect || !gBinding.rvaViewConvertRectToScreen) return false;
    RECT local{};
    RawFn<ViewGetRectFn>(gBinding.rvaViewGetRect)(view, &local);
    const int w = local.right - local.left;
    const int h = local.bottom - local.top;
    if (w <= 0 || h <= 0) return false;
    RECT zeroLocal{0, 0, w, h};
    RECT scr{};
    if (!RawFn<ViewConvertRectToScreenFn>(gBinding.rvaViewConvertRectToScreen)(view, &scr, &zeroLocal)) return false;
    if (scr.right <= scr.left || scr.bottom <= scr.top) return false;
    out = RectI{scr.left, scr.top, scr.right, scr.bottom};
    return true;
}

inline HWND QueryViewHostHwnd(void* view) noexcept {
    if (!view || !gHost || !gBinding.rvaViewGetWindow) return nullptr;
    NativeShared winSp{};
    RawFn<ViewGetWindowFn>(gBinding.rvaViewGetWindow)(view, &winSp);
    HWND h = ExtractHostHwndFromPwWindowObj(winSp.object);
    ReleaseShared(winSp);
    return h;
}

inline bool IsClearableKeywordNonEmpty(void* clearable) noexcept {
    if (!clearable) return false;
    uint32_t len = 0;
    const uintptr_t lenAddr = reinterpret_cast<uintptr_t>(clearable) + gBinding.offClearableText + gBinding.offPwStringLen;
    if (!ReadPtrSafe(lenAddr, &len, sizeof(len))) return false;
    return len > 0 && len <= 16384;
}

inline bool QueryActiveEditBoxHasText() noexcept {
    if (!gActiveEditBoxSp.object || !gHost || !gBinding.rvaEditBoxGetLiveText) return false;
    NativePwString s;
    RawFn<EditBoxGetLiveTextFn>(gBinding.rvaEditBoxGetLiveText)(gActiveEditBoxSp.object, s.bytes);
    return s.Length() > 0;
}

inline HWND GetHostMainHwnd() noexcept {
    if (gHost && gBinding.rvaNativeWindowHandleGlobal &&
        NativeReadable(gHost + gBinding.rvaNativeWindowHandleGlobal, sizeof(HWND))) {
        HWND mainHwnd = *reinterpret_cast<HWND*>(gHost + gBinding.rvaNativeWindowHandleGlobal);
        if (mainHwnd && IsWindow(mainHwnd)) return mainHwnd;
    }
    return nullptr;
}

inline bool IsOnHostUiThread() noexcept {
    const DWORD tid = GetCurrentThreadId();
    if (HWND mainHwnd = GetHostMainHwnd()) {
        DWORD pid = 0;
        const DWORD mainTid = GetWindowThreadProcessId(mainHwnd, &pid);
        if (mainTid != 0) return mainTid == tid;
    }
    return true;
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

void RefreshChromeTheme() noexcept {
    ChromeTheme t{};
    NativeSkin::Color cPanel{}, cText{}, cInset{}, cBorder{};
    const bool hasPanel  = NativeSkin::Palette(6, cPanel);
    const bool hasText   = NativeSkin::Palette(7, cText);
    const bool hasInset  = NativeSkin::InsetPalette(6, cInset);
    const bool hasBorder = NativeSkin::Palette(51, cBorder);

    if (hasPanel && hasText) {
        const COLORREF panel = NativeSkin::ToRGB(cPanel);
        const COLORREF text  = NativeSkin::ToRGB(cText);
        const bool isDark    = Luminance(panel) < 128;

        t.bg        = panel;
        t.insetBg   = hasInset ? NativeSkin::ToRGB(cInset)
                               : (isDark ? BlendColor(panel, RGB(0, 0, 0), 18, 100)
                                         : RGB(255, 255, 255));
        t.border    = hasBorder ? NativeSkin::ToRGB(cBorder)
                                : (isDark ? RGB(108, 108, 108) : RGB(150, 150, 150));
        t.accent    = isDark ? RGB(86, 146, 228) : RGB(46, 116, 212);
        t.iconFg    = text;
        t.iconMuted = BlendColor(text, t.insetBg, 58, 100);
        t.hoverBg   = isDark ? BlendColor(t.insetBg, RGB(255, 255, 255), 14, 100)
                             : BlendColor(t.insetBg, RGB(0, 0, 0), 10, 100);
        t.divider   = BlendColor(t.insetBg, t.border, 50, 100);
    }
    gChromeTheme = t;
}

inline void InvalidateChromeWings() noexcept {
    if (gLeftWingHwnd && IsWindow(gLeftWingHwnd))   InvalidateRect(gLeftWingHwnd, nullptr, FALSE);
    if (gRightWingHwnd && IsWindow(gRightWingHwnd)) InvalidateRect(gRightWingHwnd, nullptr, FALSE);
}

void PaintChromeWing(HWND hwnd) noexcept {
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

    const auto wingId = static_cast<ChromeButtonId>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth       = w;
    bmi.bmiHeader.biHeight      = -h;
    bmi.bmiHeader.biPlanes      = 1;
    bmi.bmiHeader.biBitCount    = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HDC memDc = CreateCompatibleDC(hdc);
    HBITMAP dib = CreateDIBSection(memDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib || !bits) {
        if (dib) DeleteObject(dib);
        DeleteDC(memDc);
        EndPaint(hwnd, &ps);
        return;
    }
    HGDIOBJ oldBmp = SelectObject(memDc, dib);

    // Fill unified surface matching CSP's input inset background
    HBRUSH bgBr = CreateSolidBrush(gChromeTheme.insetBg);
    FillRect(memDc, &rc, bgBr);
    DeleteObject(bgBr);

    const int dpi     = gActiveChromeDpi;
    const int pad     = ScaleDpi(2, dpi);
    const int rCorner = ScaleDpi(4, dpi);
    const COLORREF outerBdr = BlendColor(gChromeTheme.border, gChromeTheme.accent, 45, 100);

    if (wingId == ChromeButtonId::History) {
        // Left wing: Search-history magnifying glass + downward dropdown triangle (🔍▾)
        const bool activeOrHov = gHistoryDropVisible || (gChromeHover == ChromeButtonId::History);
        if (activeOrHov) {
            const COLORREF fillCol = gHistoryDropVisible
                ? BlendColor(gChromeTheme.hoverBg, gChromeTheme.accent, 26, 100)
                : gChromeTheme.hoverBg;
            HBRUSH hb = CreateSolidBrush(fillCol);
            HPEN hp = CreatePen(PS_SOLID, 1, fillCol);
            HGDIOBJ op = SelectObject(memDc, hp);
            HGDIOBJ ob = SelectObject(memDc, hb);
            RoundRect(memDc, 1 + pad, 1 + pad, (std::max)(2, w - 1 - pad), (std::max)(2, h - 1 - pad), rCorner, rCorner);
            SelectObject(memDc, ob);
            SelectObject(memDc, op);
            DeleteObject(hb);
            DeleteObject(hp);
        }

        const COLORREF fg = gChromeTheme.iconFg;
        const int stroke = (dpi >= 144) ? 2 : 1;
        const int rad    = (std::max)(3, ScaleDpi(4, dpi));
        const int shiftX = -ScaleDpi(4, dpi);
        const int cx     = w / 2 + shiftX;
        const int cy     = h / 2 - ScaleDpi(1, dpi);

        HPEN icPen = CreatePen(PS_SOLID, stroke, fg);
        HGDIOBJ op = SelectObject(memDc, icPen);
        HGDIOBJ ob = SelectObject(memDc, GetStockObject(NULL_BRUSH));
        Ellipse(memDc, cx - rad, cy - rad, cx + rad + 1, cy + rad + 1);
        const int hx0 = cx + (rad * 72) / 100;
        const int hy0 = cy + (rad * 72) / 100;
        const int hx1 = hx0 + (std::max)(3, ScaleDpi(3, dpi));
        const int hy1 = hy0 + (std::max)(3, ScaleDpi(3, dpi));
        MoveToEx(memDc, hx0, hy0, nullptr);
        LineTo(memDc, hx1, hy1);
        SelectObject(memDc, ob);
        SelectObject(memDc, op);
        DeleteObject(icPen);

        // Always render crisp dropdown triangle ▾ (every URLayerKeywordField supports native search history!)
        {
            const int tx = w - ScaleDpi(7, dpi);
            const int ty = h / 2 + ScaleDpi(1, dpi);
            const int tw = (std::max)(2, ScaleDpi(3, dpi));
            const int th = (std::max)(2, ScaleDpi(3, dpi));
            POINT tri[3] = {
                { tx - tw, ty - th / 2 },
                { tx + tw, ty - th / 2 },
                { tx,      ty + (th + 1) / 2 }
            };
            HBRUSH tb = CreateSolidBrush(fg);
            HPEN tp = CreatePen(PS_SOLID, 1, fg);
            HGDIOBJ op2 = SelectObject(memDc, tp);
            HGDIOBJ ob2 = SelectObject(memDc, tb);
            Polygon(memDc, tri, 3);
            SelectObject(memDc, ob2);
            SelectObject(memDc, op2);
            DeleteObject(tb);
            DeleteObject(tp);
        }

        // Seamless 3-sided outer border (top, left, bottom) + subtle right divider joining PWPopupEditBox
        HPEN bdrPen = CreatePen(PS_SOLID, 1, outerBdr);
        HGDIOBJ op3 = SelectObject(memDc, bdrPen);
        MoveToEx(memDc, w - 1, 0, nullptr);
        LineTo(memDc, 0, 0);
        LineTo(memDc, 0, h - 1);
        LineTo(memDc, w, h - 1);
        SelectObject(memDc, op3);
        DeleteObject(bdrPen);

        HPEN divPen = CreatePen(PS_SOLID, 1, gChromeTheme.divider);
        HGDIOBJ op4 = SelectObject(memDc, divPen);
        MoveToEx(memDc, w - 1, ScaleDpi(4, dpi), nullptr);
        LineTo(memDc, w - 1, (std::max)(ScaleDpi(4, dpi) + 1, h - ScaleDpi(4, dpi)));
        SelectObject(memDc, op4);
        DeleteObject(divPen);
    } else if (wingId == ChromeButtonId::Clear) {
        // Right wing: Clear '×' button
        const bool hov = (gChromeHover == ChromeButtonId::Clear);
        if (hov) {
            HBRUSH hb = CreateSolidBrush(gChromeTheme.hoverBg);
            HPEN hp = CreatePen(PS_SOLID, 1, gChromeTheme.hoverBg);
            HGDIOBJ op = SelectObject(memDc, hp);
            HGDIOBJ ob = SelectObject(memDc, hb);
            RoundRect(memDc, 1 + pad, 1 + pad, (std::max)(2, w - 1 - pad), (std::max)(2, h - 1 - pad), rCorner, rCorner);
            SelectObject(memDc, ob);
            SelectObject(memDc, op);
            DeleteObject(hb);
            DeleteObject(hp);
        }

        const COLORREF xCol = (gActiveHasText || hov)
            ? gChromeTheme.iconFg
            : BlendColor(gChromeTheme.iconFg, gChromeTheme.iconMuted, 45, 100);
        const int cx  = w / 2;
        const int cy  = h / 2;
        const int arm = (std::max)(3, ScaleDpi(4, dpi));
        const int stroke = (dpi >= 144) ? 2 : 1;
        HPEN xPen = CreatePen(PS_SOLID, stroke, xCol);
        HGDIOBJ op = SelectObject(memDc, xPen);
        MoveToEx(memDc, cx - arm, cy - arm, nullptr);
        LineTo(memDc, cx + arm + 1, cy + arm + 1);
        MoveToEx(memDc, cx + arm, cy - arm, nullptr);
        LineTo(memDc, cx - arm - 1, cy + arm + 1);
        SelectObject(memDc, op);
        DeleteObject(xPen);

        // Seamless 3-sided outer border (top, right, bottom) + subtle left divider joining PWPopupEditBox
        HPEN bdrPen = CreatePen(PS_SOLID, 1, outerBdr);
        HGDIOBJ op2 = SelectObject(memDc, bdrPen);
        MoveToEx(memDc, 0, 0, nullptr);
        LineTo(memDc, w - 1, 0);
        LineTo(memDc, w - 1, h - 1);
        LineTo(memDc, -1, h - 1);
        SelectObject(memDc, op2);
        DeleteObject(bdrPen);

        HPEN divPen = CreatePen(PS_SOLID, 1, gChromeTheme.divider);
        HGDIOBJ op3 = SelectObject(memDc, divPen);
        MoveToEx(memDc, 0, ScaleDpi(4, dpi), nullptr);
        LineTo(memDc, 0, (std::max)(ScaleDpi(4, dpi) + 1, h - ScaleDpi(4, dpi)));
        SelectObject(memDc, op3);
        DeleteObject(divPen);
    }

    // Force alpha = 0xFF across entire 32bpp DIB
    auto* px = static_cast<uint32_t*>(bits);
    const size_t count = static_cast<size_t>(w) * static_cast<size_t>(h);
    for (size_t i = 0; i < count; ++i) {
        px[i] |= 0xFF000000u;
    }

    BitBlt(hdc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
    SelectObject(memDc, oldBmp);
    DeleteObject(dib);
    DeleteDC(memDc);
    EndPaint(hwnd, &ps);
}

// ============================================================================
// Live Native Search History Dropdown Window (HWND_TOPMOST, zero overlap!)
// Reads CSP's live [URLayerKeywordField + 0x2a0] history vector directly and
// commits selected items / clears history back through CSP's native pipeline!
// ============================================================================
void PaintHistoryDropdown(HWND hwnd) noexcept {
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

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth       = w;
    bmi.bmiHeader.biHeight      = -h;
    bmi.bmiHeader.biPlanes      = 1;
    bmi.bmiHeader.biBitCount    = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HDC memDc = CreateCompatibleDC(hdc);
    HBITMAP dib = CreateDIBSection(memDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib || !bits) {
        if (dib) DeleteObject(dib);
        DeleteDC(memDc);
        EndPaint(hwnd, &ps);
        return;
    }
    HGDIOBJ oldBmp = SelectObject(memDc, dib);

    HBRUSH bgBr = CreateSolidBrush(gChromeTheme.bg);
    FillRect(memDc, &rc, bgBr);
    DeleteObject(bgBr);

    const int dpi     = gActiveChromeDpi;
    const int padX    = ScaleDpi(4, dpi);
    const int rCorner = ScaleDpi(3, dpi);
    const int gutterW = ScaleDpi(24, dpi);
    const int rightPad = ScaleDpi(10, dpi);

    HFONT font = CreateFontW(
        -ScaleDpi(12, dpi), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
    HGDIOBJ oldFont = font ? SelectObject(memDc, font) : nullptr;
    SetBkMode(memDc, TRANSPARENT);

    const HistoryDropdownLayout& drop = gHistoryDropLayout;
    if (gActiveHistoryItems.empty()) {
        RECT rowRc{gutterW, drop.padY, (std::max)(gutterW + 1, w - rightPad), drop.padY + drop.rowH};
        SetTextColor(memDc, gChromeTheme.iconMuted);
        DrawTextW(memDc, L"\x6682\x65e0\x641c\x7d22\x5386\x53f2", -1, &rowRc,
                  DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    } else {
        const int n = static_cast<int>(gActiveHistoryItems.size());
        for (int i = 0; i < n; ++i) {
            const int rowTop = drop.padY + i * drop.rowH;
            const int rowBot = rowTop + drop.rowH;
            const bool hov   = (gHistoryDropHover == i);
            const bool isCur = (!gActiveHistoryCurrentKw.empty() && gActiveHistoryItems[i] == gActiveHistoryCurrentKw);

            if (hov) {
                HBRUSH hb = CreateSolidBrush(gChromeTheme.hoverBg);
                HPEN hp = CreatePen(PS_SOLID, 1, gChromeTheme.hoverBg);
                HGDIOBJ op = SelectObject(memDc, hp);
                HGDIOBJ ob = SelectObject(memDc, hb);
                RoundRect(memDc, 1 + padX, rowTop + 1, (std::max)(2, w - 1 - padX), (std::max)(rowTop + 2, rowBot - 1), rCorner, rCorner);
                SelectObject(memDc, ob);
                SelectObject(memDc, op);
                DeleteObject(hb);
                DeleteObject(hp);
            }

            // Crisp checkmark ✓ in left gutter when this entry matches CSP's active keyword
            if (isCur) {
                const int cx = ScaleDpi(13, dpi);
                const int cy = (rowTop + rowBot) / 2;
                const int sz = (std::max)(3, ScaleDpi(4, dpi));
                HPEN chkPen = CreatePen(PS_SOLID, (dpi >= 144) ? 2 : 1, gChromeTheme.accent);
                HGDIOBJ op = SelectObject(memDc, chkPen);
                MoveToEx(memDc, cx - sz, cy, nullptr);
                LineTo(memDc, cx - sz / 4, cy + sz - 1);
                LineTo(memDc, cx + sz + 1, cy - sz + 1);
                SelectObject(memDc, op);
                DeleteObject(chkPen);
            }

            RECT txtRc{gutterW, rowTop, (std::max)(gutterW + 1, w - rightPad), rowBot};
            SetTextColor(memDc, gChromeTheme.iconFg);
            DrawTextW(memDc, gActiveHistoryItems[i].c_str(), static_cast<int>(gActiveHistoryItems[i].size()),
                      &txtRc, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        }

        // Crisp horizontal divider before native "Clear history" item
        HPEN sepPen = CreatePen(PS_SOLID, 1, gChromeTheme.divider);
        HGDIOBJ op = SelectObject(memDc, sepPen);
        MoveToEx(memDc, ScaleDpi(8, dpi), drop.sepY, nullptr);
        LineTo(memDc, (std::max)(ScaleDpi(8, dpi) + 1, w - ScaleDpi(8, dpi)), drop.sepY);
        SelectObject(memDc, op);
        DeleteObject(sepPen);

        // Native localized "Clear history" footer row (from [URLayerKeywordField + 0x2d8])
        const int cTop = drop.clearRowTop;
        const int cBot = cTop + drop.rowH;
        const bool cHov = (gHistoryDropHover == kHistoryHitClear);
        if (cHov) {
            HBRUSH hb = CreateSolidBrush(gChromeTheme.hoverBg);
            HPEN hp = CreatePen(PS_SOLID, 1, gChromeTheme.hoverBg);
            HGDIOBJ op2 = SelectObject(memDc, hp);
            HGDIOBJ ob2 = SelectObject(memDc, hb);
            RoundRect(memDc, 1 + padX, cTop + 1, (std::max)(2, w - 1 - padX), (std::max)(cTop + 2, cBot - 1), rCorner, rCorner);
            SelectObject(memDc, ob2);
            SelectObject(memDc, op2);
            DeleteObject(hb);
            DeleteObject(hp);
        }

        RECT clrRc{gutterW, cTop, (std::max)(gutterW + 1, w - rightPad), cBot};
        SetTextColor(memDc, cHov ? gChromeTheme.iconFg : BlendColor(gChromeTheme.iconFg, gChromeTheme.iconMuted, 25, 100));
        DrawTextW(memDc, gActiveHistoryClearLabel.c_str(), static_cast<int>(gActiveHistoryClearLabel.size()),
                  &clrRc, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    }

    if (oldFont) SelectObject(memDc, oldFont);
    if (font) DeleteObject(font);

    // Crisp outer 1px border matching CSP panels & floating search bar
    HPEN bdrPen = CreatePen(PS_SOLID, 1, gChromeTheme.border);
    HGDIOBJ opB = SelectObject(memDc, bdrPen);
    HGDIOBJ obB = SelectObject(memDc, GetStockObject(NULL_BRUSH));
    Rectangle(memDc, 0, 0, w, h);
    SelectObject(memDc, obB);
    SelectObject(memDc, opB);
    DeleteObject(bdrPen);

    // Force alpha = 0xFF across entire 32bpp DIB
    auto* px = static_cast<uint32_t*>(bits);
    const size_t count = static_cast<size_t>(w) * static_cast<size_t>(h);
    for (size_t i = 0; i < count; ++i) {
        px[i] |= 0xFF000000u;
    }

    BitBlt(hdc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
    SelectObject(memDc, oldBmp);
    DeleteObject(dib);
    DeleteDC(memDc);
    EndPaint(hwnd, &ps);
}

void PositionHistoryDropdownTopmost() noexcept {
    if (!gHistoryDropVisible) return;
    gHistoryDropLayout = ComputeHistoryDropdownLayout(
        gActiveBarLayout.chromeScreenRect,
        gActiveWorkArea,
        static_cast<int>(gActiveHistoryItems.size()),
        gActiveChromeDpi);
    if (gHistoryDropHwnd && IsWindow(gHistoryDropHwnd) && !gHistoryDropLayout.windowRect.IsEmpty()) {
        SetWindowPos(gHistoryDropHwnd, HWND_TOPMOST,
                     gHistoryDropLayout.windowRect.left, gHistoryDropLayout.windowRect.top,
                     gHistoryDropLayout.windowRect.Width(), gHistoryDropLayout.windowRect.Height(),
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
        InvalidateRect(gHistoryDropHwnd, nullptr, FALSE);
    }
}

void ShowHistoryDropdown() noexcept {
    if (gShuttingDown.load(std::memory_order_acquire) || !gActiveKeywordField) return;
    ReadNativeSearchHistory(gActiveKeywordField, gActiveHistoryItems, gActiveHistoryCurrentKw, gActiveHistoryClearLabel);
    gHistoryDropVisible = true;
    gHistoryDropHover   = kHistoryHitNone;

    gHistoryDropLayout = ComputeHistoryDropdownLayout(
        gActiveBarLayout.chromeScreenRect,
        gActiveWorkArea,
        static_cast<int>(gActiveHistoryItems.size()),
        gActiveChromeDpi);

    if (!gHistoryDropHwnd || !IsWindow(gHistoryDropHwnd)) {
        gHistoryDropHwnd = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            kHistoryDropClassName, L"",
            WS_POPUP,
            gHistoryDropLayout.windowRect.left, gHistoryDropLayout.windowRect.top,
            gHistoryDropLayout.windowRect.Width(), gHistoryDropLayout.windowRect.Height(),
            GetHostMainHwnd(), nullptr, GetModuleHandleW(nullptr), nullptr);
    }

    PositionHistoryDropdownTopmost();
    InvalidateChromeWings();
}

void HideHistoryDropdown() noexcept {
    gHistoryDropVisible = false;
    gHistoryDropHover   = kHistoryHitNone;
    if (gHistoryDropHwnd && IsWindow(gHistoryDropHwnd)) {
        ShowWindow(gHistoryDropHwnd, SW_HIDE);
    }
    InvalidateChromeWings();
}

void ToggleHistoryDropdown() noexcept {
    if (gHistoryDropVisible) {
        HideHistoryDropdown();
    } else {
        ShowHistoryDropdown();
    }
}

LRESULT CALLBACK HistoryDropWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_NCHITTEST:
        return HTCLIENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE; // NEVER steal focus or dismiss CSP's native PWPopupEditBox!
    case WM_NCACTIVATE:
        return TRUE;
    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
        mmi->ptMinTrackSize.x = 16;
        mmi->ptMinTrackSize.y = 16;
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        PaintHistoryDropdown(hwnd);
        return 0;
    case WM_SETCURSOR: {
        const bool hand = (gHistoryDropHover >= 0 || gHistoryDropHover == kHistoryHitClear);
        SetCursor(LoadCursorW(nullptr, hand ? MAKEINTRESOURCEW(32649) : MAKEINTRESOURCEW(32512)));
        return TRUE;
    }
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void PositionChromeWingsTopmost(const ExpandedBarLayout& lay) noexcept {
    // CRITICAL Win32 Z-order invariant:
    // Left & right wings have ZERO pixel overlap with PWPopupEditBox, so ALWAYS position them
    // with HWND_TOPMOST (NEVER pass gActivePopupHwnd as hWndInsertAfter, which strips topmost
    // and buries unowned/owned popups behind CSP's main window!).
    if (gLeftWingHwnd && IsWindow(gLeftWingHwnd) && !lay.leftWingScreenRect.IsEmpty()) {
        SetWindowPos(gLeftWingHwnd, HWND_TOPMOST,
                     lay.leftWingScreenRect.left, lay.leftWingScreenRect.top,
                     lay.leftWingScreenRect.Width(), lay.leftWingScreenRect.Height(),
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
        InvalidateRect(gLeftWingHwnd, nullptr, FALSE);
    }
    if (gRightWingHwnd && IsWindow(gRightWingHwnd) && !lay.rightWingScreenRect.IsEmpty()) {
        SetWindowPos(gRightWingHwnd, HWND_TOPMOST,
                     lay.rightWingScreenRect.left, lay.rightWingScreenRect.top,
                     lay.rightWingScreenRect.Width(), lay.rightWingScreenRect.Height(),
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
        InvalidateRect(gRightWingHwnd, nullptr, FALSE);
    }
}

void SyncChromePositionAndState() noexcept {
    if (!gInRunInlineEdit.load(std::memory_order_acquire)) return;

    // Re-resolve activePopupHwnd once PWWindow::ShowWindow has created its Win32 HWND
    if ((!gActivePopupHwnd || !IsWindow(gActivePopupHwnd)) && gActivePopupWin) {
        gActivePopupHwnd = ExtractHostHwndFromPwWindowObj(gActivePopupWin);
    }

    if (gActivePopupHwnd && IsWindow(gActivePopupHwnd) && IsWindowVisible(gActivePopupHwnd)) {
        RECT popRc{};
        if (GetWindowRect(gActivePopupHwnd, &popRc) && popRc.right > popRc.left && popRc.bottom > popRc.top) {
            const RectI actualPopup{popRc.left, popRc.top, popRc.right, popRc.bottom};
            const ExpandedBarLayout snapped = SnapChromeToPopupRect(actualPopup, gActiveChromeDpi);
            const RectI& prevL = gActiveBarLayout.leftWingScreenRect;
            const RectI& prevR = gActiveBarLayout.rightWingScreenRect;
            const bool moved =
                !gChromeSnappedToLivePopup ||
                snapped.leftWingScreenRect.left != prevL.left || snapped.leftWingScreenRect.top != prevL.top ||
                snapped.leftWingScreenRect.right != prevL.right || snapped.leftWingScreenRect.bottom != prevL.bottom ||
                snapped.rightWingScreenRect.left != prevR.left || snapped.rightWingScreenRect.top != prevR.top ||
                snapped.rightWingScreenRect.right != prevR.right || snapped.rightWingScreenRect.bottom != prevR.bottom ||
                (gLeftWingHwnd && !IsWindowVisible(gLeftWingHwnd)) ||
                (gRightWingHwnd && !IsWindowVisible(gRightWingHwnd));
            if (moved) {
                gActiveBarLayout = snapped;
                gChromeSnappedToLivePopup = true;
                PositionChromeWingsTopmost(snapped);
                if (gHistoryDropVisible) {
                    PositionHistoryDropdownTopmost();
                }
                if (!gChromeSnapLoggedThisOpen) {
                    gChromeSnapLoggedThisOpen = true;
                    if (gSnapLogCount.fetch_add(1, std::memory_order_relaxed) < 5) {
                        char msg[256];
                        sprintf_s(msg,
                            "SearchBoxPopup: wings snapped TOPMOST popup=(%d,%d %dx%d) left=(%d,%d %dx%d) right=(%d,%d %dx%d) histItems=%zu drop=%d hasText=%d.",
                            actualPopup.left, actualPopup.top, actualPopup.Width(), actualPopup.Height(),
                            snapped.leftWingScreenRect.left, snapped.leftWingScreenRect.top,
                            snapped.leftWingScreenRect.Width(), snapped.leftWingScreenRect.Height(),
                            snapped.rightWingScreenRect.left, snapped.rightWingScreenRect.top,
                            snapped.rightWingScreenRect.Width(), snapped.rightWingScreenRect.Height(),
                            gActiveHistoryItems.size(), gHistoryDropVisible ? 1 : 0, gActiveHasText ? 1 : 0);
                        CspIdleLog(msg);
                    }
                }
            }
        }
    }

    const bool nowHasText = QueryActiveEditBoxHasText();
    if (nowHasText != gActiveHasText) {
        gActiveHasText = nowHasText;
        if (gRightWingHwnd && IsWindow(gRightWingHwnd)) {
            InvalidateRect(gRightWingHwnd, nullptr, FALSE);
        }
    }
}

void ShowChromeWings(const ExpandedBarLayout& initialLayout, int dpi) noexcept {
    if (gShuttingDown.load(std::memory_order_acquire)) return;
    RefreshChromeTheme();
    gActiveBarLayout = initialLayout;
    gActiveChromeDpi = dpi;
    gChromeHover = ChromeButtonId::None;
    gChromeSnappedToLivePopup = false;
    gChromeSnapLoggedThisOpen = false;

    HWND owner = GetHostMainHwnd();
    HINSTANCE hInst = GetModuleHandleW(nullptr);

    if (!gLeftWingHwnd || !IsWindow(gLeftWingHwnd)) {
        gLeftWingHwnd = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            kChromeClassName, L"",
            WS_POPUP,
            initialLayout.leftWingScreenRect.left, initialLayout.leftWingScreenRect.top,
            initialLayout.leftWingScreenRect.Width(), initialLayout.leftWingScreenRect.Height(),
            owner, nullptr, hInst, nullptr);
        if (gLeftWingHwnd) {
            SetWindowLongPtrW(gLeftWingHwnd, GWLP_USERDATA, static_cast<LONG_PTR>(ChromeButtonId::History));
        }
    }
    if (!gRightWingHwnd || !IsWindow(gRightWingHwnd)) {
        gRightWingHwnd = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            kChromeClassName, L"",
            WS_POPUP,
            initialLayout.rightWingScreenRect.left, initialLayout.rightWingScreenRect.top,
            initialLayout.rightWingScreenRect.Width(), initialLayout.rightWingScreenRect.Height(),
            owner, nullptr, hInst, nullptr);
        if (gRightWingHwnd) {
            SetWindowLongPtrW(gRightWingHwnd, GWLP_USERDATA, static_cast<LONG_PTR>(ChromeButtonId::Clear));
        }
    }

    PositionChromeWingsTopmost(initialLayout);
    if (gLeftWingHwnd && IsWindow(gLeftWingHwnd)) {
        SetTimer(gLeftWingHwnd, kChromeSyncTimerId, kChromeSyncTimerMs, nullptr);
    }
}

void HideChromeWings() noexcept {
    HideHistoryDropdown();
    gChromeHover = ChromeButtonId::None;
    gChromeSnappedToLivePopup = false;
    gChromeSnapLoggedThisOpen = false;
    if (gLeftWingHwnd && IsWindow(gLeftWingHwnd)) {
        KillTimer(gLeftWingHwnd, kChromeSyncTimerId);
        ShowWindow(gLeftWingHwnd, SW_HIDE);
    }
    if (gRightWingHwnd && IsWindow(gRightWingHwnd)) {
        ShowWindow(gRightWingHwnd, SW_HIDE);
    }
}

LRESULT CALLBACK ChromeWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_NCHITTEST:
        return HTCLIENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE; // NEVER steal focus or close CSP's native PWPopupEditBox!
    case WM_NCACTIVATE:
        return TRUE;
    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
        mmi->ptMinTrackSize.x = 16;
        mmi->ptMinTrackSize.y = 16;
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        PaintChromeWing(hwnd);
        return 0;
    case WM_TIMER:
        if (wParam == kChromeSyncTimerId) {
            SyncChromePositionAndState();
            return 0;
        }
        break;
    case WM_SETCURSOR: {
        const auto wingId = static_cast<ChromeButtonId>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        const bool hand = (wingId == ChromeButtonId::History) || (wingId == ChromeButtonId::Clear);
        SetCursor(LoadCursorW(nullptr, hand ? MAKEINTRESOURCEW(32649) : MAKEINTRESOURCEW(32512)));
        return TRUE;
    }
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void EnsureUiThreadHookInstalled() noexcept;

inline void TrackKeywordField(void* kw) noexcept {
    if (!kw) return;
    const uintptr_t addr = reinterpret_cast<uintptr_t>(kw);
    for (const auto& slot : gFastKwCache) {
        if (slot.load(std::memory_order_acquire) == addr) {
            if (!gMouseHook) EnsureUiThreadHookInstalled();
            return;
        }
    }
    {
        std::lock_guard<std::mutex> lk(gTrackMutex);
        if (std::find(gKeywordFields.begin(), gKeywordFields.end(), kw) == gKeywordFields.end()) {
            gKeywordFields.push_back(kw);
        }
    }
    for (auto& slot : gFastKwCache) {
        uintptr_t expected = 0;
        if (slot.compare_exchange_strong(expected, addr, std::memory_order_release, std::memory_order_relaxed)) {
            break;
        }
    }
    EnsureUiThreadHookInstalled();
}

inline void UntrackKeywordField(void* kw) noexcept {
    if (!kw) return;
    const uintptr_t addr = reinterpret_cast<uintptr_t>(kw);
    for (auto& slot : gFastKwCache) {
        uintptr_t expected = addr;
        slot.compare_exchange_strong(expected, 0, std::memory_order_release, std::memory_order_relaxed);
    }
    if (gActiveKeywordField == kw) gActiveKeywordField = nullptr;
    if (gPendingHistoryKeywordField == kw) gPendingHistoryKeywordField = nullptr;
    std::lock_guard<std::mutex> lk(gTrackMutex);
    gKeywordFields.erase(std::remove(gKeywordFields.begin(), gKeywordFields.end(), kw), gKeywordFields.end());
}

// Find the tracked visible URLayerKeywordField owning a direct/stylus RunInlineEdit call
void* FindOwningKeywordFieldForRect(const RectI& nativeInlineRect, RectI& outAnchorRect) noexcept {
    outAnchorRect = RectI{};
    if (!gHost || !gBinding.rvaViewIsVisible) return nullptr;
    std::vector<void*> kwCopy;
    {
        std::lock_guard<std::mutex> lk(gTrackMutex);
        kwCopy = gKeywordFields;
    }
    if (kwCopy.empty()) return nullptr;
    auto isVisFn = RawFn<ViewIsVisibleFn>(gBinding.rvaViewIsVisible);

    const int cx = (nativeInlineRect.left + nativeInlineRect.right) / 2;
    const int cy = (nativeInlineRect.top + nativeInlineRect.bottom) / 2;
    void* bestKw = nullptr;
    RectI bestRc{};
    long long bestDist2 = 1LL << 60;

    for (void* kw : kwCopy) {
        if (!kw || !NativeReadable(kw, gBinding.offKeywordClearable + sizeof(void*))) continue;
        if (ReadVtableRva(kw) != gBinding.rvaVtURLayerKeywordField) continue;
        if (!isVisFn(kw)) continue;
        RectI kwRc{};
        if (!QueryViewScreenRect(kw, kwRc)) continue;
        if (kwRc.Contains(cx, cy)) {
            outAnchorRect = kwRc;
            return kw;
        }
        const long long kx = (kwRc.left + kwRc.right) / 2;
        const long long ky = (kwRc.top + kwRc.bottom) / 2;
        // Squeezed/clipped search box fallback: must sit on the SAME horizontal row as URLayerKeywordField
        // so unrelated inline edits (e.g. renaming a layer below the search bar) NEVER falsely match!
        if (std::abs(ky - cy) <= 28 && std::abs(kx - cx) <= 80) {
            const long long d2 = (kx - cx) * (kx - cx) + (ky - cy) * (ky - cy);
            if (d2 < bestDist2) {
                bestDist2 = d2;
                bestKw = kw;
                bestRc = kwRc;
            }
        }
    }
    if (bestKw) outAnchorRect = bestRc;
    return bestKw;
}

// ============================================================================
// UI-Thread Helper Window + WH_MOUSE Click-Anywhere & Chrome Bar Interceptor
// ============================================================================
bool TryHitTestKeywordFields(POINT clickPt, HWND clickedHwnd, PendingInlineEdit& out) noexcept {
    out = PendingInlineEdit{};
    if (!gHost || !gBinding.present || !gBinding.rvaViewIsVisible) return false;
    const Config cfg = GetConfig();
    if (!cfg.enabled) return false;

    std::vector<void*> kwCopy;
    {
        std::lock_guard<std::mutex> lk(gTrackMutex);
        kwCopy = gKeywordFields;
    }
    if (kwCopy.empty()) return false;

    auto isVisFn = RawFn<ViewIsVisibleFn>(gBinding.rvaViewIsVisible);

    for (void* kw : kwCopy) {
        if (!kw || !NativeReadable(kw, gBinding.offKeywordClearable + sizeof(void*))) continue;
        if (ReadVtableRva(kw) != gBinding.rvaVtURLayerKeywordField) continue;
        if (!isVisFn(kw)) continue;

        RectI kwRc{};
        if (!QueryViewScreenRect(kw, kwRc)) continue;
        if (!kwRc.Contains(clickPt.x, clickPt.y)) continue;

        HWND hostHwnd = QueryViewHostHwnd(kw);
        if (!hostHwnd || !IsWindowVisible(hostHwnd)) continue;
        if (clickedHwnd) {
            HWND clickRoot = GetAncestor(clickedHwnd, GA_ROOT);
            HWND hostRoot  = GetAncestor(hostHwnd, GA_ROOT);
            if (clickRoot != hostRoot) continue;
        }
        if (IsPointOccludedForHost(clickPt, hostHwnd)) continue;

        void* clearable = nullptr;
        if (!ReadPtrSafe(reinterpret_cast<uintptr_t>(kw) + gBinding.offKeywordClearable, &clearable, sizeof(clearable)) ||
            !clearable || !NativeReadable(clearable, gBinding.offClearableText + 0x20)) {
            continue;
        }
        if (ReadVtableRva(clearable) != gBinding.rvaVtURClearableEditBox) continue;

        RectI clRc{};
        QueryViewScreenRect(clearable, clRc);

        void* staticText = nullptr;
        void* clearBtn   = nullptr;
        ReadPtrSafe(reinterpret_cast<uintptr_t>(clearable) + gBinding.offClearableStaticText, &staticText, sizeof(staticText));
        ReadPtrSafe(reinterpret_cast<uintptr_t>(clearable) + gBinding.offClearableClearBtn,   &clearBtn,   sizeof(clearBtn));

        RectI staticRc{};
        if (staticText && NativeReadable(staticText, 0x40)) {
            QueryViewScreenRect(staticText, staticRc);
        }

        RectI clearRc{};
        bool clearVis = false;
        if (clearBtn && NativeReadable(clearBtn, 0x40) && isVisFn(clearBtn)) {
            clearVis = QueryViewScreenRect(clearBtn, clearRc);
        }

        const bool textNonEmpty = IsClearableKeywordNonEmpty(clearable);
        const int dpi = QueryPointDpi(clickPt, hostHwnd);

        if (!ShouldInterceptClickAnywhere(cfg, kwRc, clRc, staticRc, clearRc, clearVis, textNonEmpty, clickPt.x, clickPt.y, dpi)) {
            continue;
        }

        // Detect whether user clicked the magnifying-glass button on URLayerKeywordField:
        // when true, opening the floating search bar will SIMULTANEOUSLY show the native search history dropdown!
        void* popupBtn = nullptr;
        RectI popupBtnRc{};
        if (ReadPtrSafe(reinterpret_cast<uintptr_t>(kw) + gBinding.offKeywordPopupBtn, &popupBtn, sizeof(popupBtn)) &&
            popupBtn && NativeReadable(popupBtn, 0x40)) {
            QueryViewScreenRect(popupBtn, popupBtnRc);
        }
        const bool clickedMagnifier =
            (!popupBtnRc.IsEmpty() && popupBtnRc.Contains(clickPt.x, clickPt.y)) ||
            (clickPt.x < kwRc.left + ScaleDpi(26, dpi));

        out.keywordField        = kw;
        out.clearable           = clearable;
        out.anchorRect          = kwRc;
        out.openHistoryDropdown = clickedMagnifier;
        return true;
    }
    return false;
}

void HandleChromeClearClick() noexcept {
    if (!gInRunInlineEdit.load(std::memory_order_acquire) || !gActiveEditBoxSp.object || !gHost) return;
    NativePwString emptyStr;
    if (!emptyStr.WriteEmpty()) return;

    if (gBinding.rvaEditBoxSetLiveText) {
        RawFn<EditBoxSetLiveTextFn>(gBinding.rvaEditBoxSetLiveText)(gActiveEditBoxSp.object, emptyStr.bytes);
    }
    if (gBinding.rvaEditBoxSetText) {
        NativeShared copy{};
        if (TryRetainShared(gActiveEditBoxSp, copy)) {
            RawFn<EditBoxSetTextFn>(gBinding.rvaEditBoxSetText)(&copy, emptyStr.bytes);
        }
    }
    SafeInvalidatePwView(gActiveEditBoxSp.object);
    gActiveHasText = false;
    InvalidateChromeWings();
}

void HandleChromeHistoryClick() noexcept {
    if (!gInRunInlineEdit.load(std::memory_order_acquire) || !gActiveKeywordField) return;
    // Toggle live native search history dropdown directly below/above the floating search bar
    // WITHOUT closing CSP's native PWPopupEditBox!
    ToggleHistoryDropdown();
}

void DismissActivePopupModal(HWND fallbackFocusTarget) noexcept {
    // 1. Deactivate PWPopupEditBox by activating its owner (or host main window):
    //    delivers genuine Win32 WM_ACTIVATE(WA_INACTIVE) + WM_KILLFOCUS so CSP's
    //    PWPopupEditBox::ExecuteModal exits IMMEDIATELY on a single click — even if
    //    IME composition is active or the edit box is empty!
    HWND owner = nullptr;
    if (gActivePopupHwnd && IsWindow(gActivePopupHwnd)) {
        owner = GetWindow(gActivePopupHwnd, GW_OWNER);
        if (!owner || !IsWindow(owner)) {
            owner = GetAncestor(gActivePopupHwnd, GA_ROOTOWNER);
            if (owner == gActivePopupHwnd) owner = nullptr;
        }
    }
    if ((!owner || !IsWindow(owner)) && gHost && gBinding.rvaNativeWindowHandleGlobal &&
        NativeReadable(gHost + gBinding.rvaNativeWindowHandleGlobal, sizeof(HWND))) {
        HWND mainHwnd = *reinterpret_cast<HWND*>(gHost + gBinding.rvaNativeWindowHandleGlobal);
        if (mainHwnd && IsWindow(mainHwnd)) owner = mainHwnd;
    }
    if (owner && IsWindow(owner) && owner != gActivePopupHwnd) {
        SetActiveWindow(owner);
    }

    // 2. Belt-and-suspenders: also send WM_ACTIVATE(WA_INACTIVE) + VK_RETURN (with real scan code)
    //    so ExecuteModal always breaks out of RunModal on the very next message pump tick.
    if (gActivePopupHwnd && IsWindow(gActivePopupHwnd)) {
        PostMessageW(gActivePopupHwnd, WM_ACTIVATE, MAKEWPARAM(WA_INACTIVE, 0), reinterpret_cast<LPARAM>(owner));
    }
    if (fallbackFocusTarget && IsWindow(fallbackFocusTarget)) {
        const UINT sc = MapVirtualKeyW(VK_RETURN, MAPVK_VK_TO_VSC);
        const LPARAM downLp = 1 | (static_cast<LPARAM>(sc) << 16);
        const LPARAM upLp   = downLp | (static_cast<LPARAM>(0xC0000000u));
        PostMessageW(fallbackFocusTarget, WM_KEYDOWN, VK_RETURN, downLp);
        PostMessageW(fallbackFocusTarget, WM_KEYUP, VK_RETURN, upLp);
    } else if (gActivePopupWin && gHost && gBinding.rvaWindowClose) {
        RawFn<WindowCloseFn>(gBinding.rvaWindowClose)(gActivePopupWin);
    }
}

void HandleHistoryItemClick(int hit) noexcept {
    if (!gInRunInlineEdit.load(std::memory_order_acquire) || !gActiveKeywordField) return;

    HWND target = GetFocus();
    if (!target || !gActivePopupHwnd || (target != gActivePopupHwnd && !IsChild(gActivePopupHwnd, target))) {
        target = gActivePopupHwnd;
    }

    if (hit == kHistoryHitClear) {
        gClearHistoryAfterModal = true;
        gPendingHistoryKeywordField = gActiveKeywordField;
        HideHistoryDropdown();
        DismissActivePopupModal(target);
        return;
    }

    if (hit < 0 || static_cast<size_t>(hit) >= gActiveHistoryItems.size()) return;

    const std::wstring selected = gActiveHistoryItems[static_cast<size_t>(hit)];
    gPendingCommitKeyword = selected;
    gHasPendingCommitKeyword = true;

    // Mirror selected native history text immediately into live PWEditBox, then exit ExecuteModal!
    if (gActiveEditBoxSp.object && gHost) {
        NativePwString pwStr;
        if (pwStr.WriteText(selected)) {
            if (gBinding.rvaEditBoxSetLiveText) {
                RawFn<EditBoxSetLiveTextFn>(gBinding.rvaEditBoxSetLiveText)(gActiveEditBoxSp.object, pwStr.bytes);
            }
            if (gBinding.rvaEditBoxSetText) {
                NativeShared copy{};
                if (TryRetainShared(gActiveEditBoxSp, copy)) {
                    RawFn<EditBoxSetTextFn>(gBinding.rvaEditBoxSetText)(&copy, pwStr.bytes);
                }
            }
            SafeInvalidatePwView(gActiveEditBoxSp.object);
        }
    }

    HideHistoryDropdown();
    // HookRunInlineEdit guarantees outPwString = gPendingCommitKeyword and result = 1!
    DismissActivePopupModal(target);
}

void HandleClearHistory() noexcept {
    void* kw = gPendingHistoryKeywordField;
    gPendingHistoryKeywordField = nullptr;
    if (!kw || !gHost || !gBinding.rvaLayerKeywordFieldClearHistory || gShuttingDown.load(std::memory_order_acquire)) return;

    bool stillTracked = false;
    {
        std::lock_guard<std::mutex> lk(gTrackMutex);
        stillTracked = (std::find(gKeywordFields.begin(), gKeywordFields.end(), kw) != gKeywordFields.end());
    }
    if (!stillTracked || ReadVtableRva(kw) != gBinding.rvaVtURLayerKeywordField) return;

    // Invoke CSP's own native URLayerKeywordField::ClearHistory(kw) + SyncPopupSelection(kw)
    // (shows CSP's native confirmation dialog, clears [kw+0x2a0], and persists natively!)
    RawFn<LayerKeywordFieldClearHistoryFn>(gBinding.rvaLayerKeywordFieldClearHistory)(kw);
    if (gBinding.rvaLayerKeywordFieldSyncPopup) {
        RawFn<LayerKeywordFieldSyncPopupFn>(gBinding.rvaLayerKeywordFieldSyncPopup)(kw);
    }
}

LRESULT CALLBACK HelperWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case kMsgBeginInlineEdit: {
        PendingInlineEdit req{};
        bool has = false;
        {
            std::lock_guard<std::mutex> lk(gPendingMutex);
            if (gHasPendingEdit) {
                req = gPendingEdit;
                gHasPendingEdit = false;
                has = true;
            }
        }
        if (!has || !req.keywordField || !req.clearable || !gHost || !gBinding.rvaClearableBeginInlineEdit) {
            return 0;
        }
        if (gShuttingDown.load(std::memory_order_acquire) || gInRunInlineEdit.load(std::memory_order_acquire)) {
            return 0;
        }
        bool stillTracked = false;
        {
            std::lock_guard<std::mutex> lk(gTrackMutex);
            stillTracked = (std::find(gKeywordFields.begin(), gKeywordFields.end(), req.keywordField) != gKeywordFields.end());
        }
        if (!stillTracked) return 0;

        void* curClearable = nullptr;
        if (!ReadPtrSafe(reinterpret_cast<uintptr_t>(req.keywordField) + gBinding.offKeywordClearable, &curClearable, sizeof(curClearable)) ||
            curClearable != req.clearable ||
            ReadVtableRva(req.clearable) != gBinding.rvaVtURClearableEditBox) {
            return 0;
        }

        gForceExpandNextEdit        = true;
        gHasPendingAnchor           = true;
        gPendingOpenHistoryDropdown = req.openHistoryDropdown;
        gPendingKeywordField        = req.keywordField;
        gPendingAnchorRect          = req.anchorRect;

        RawFn<ClearableBeginInlineEditFn>(gBinding.rvaClearableBeginInlineEdit)(req.clearable);

        gForceExpandNextEdit        = false;
        gHasPendingAnchor           = false;
        gPendingOpenHistoryDropdown = false;
        gPendingKeywordField        = nullptr;
        return 0;
    }
    case kMsgChromeClear:
        HandleChromeClearClick();
        return 0;
    case kMsgChromeHistory:
        HandleChromeHistoryClick();
        return 0;
    case kMsgHistoryItemClick:
        HandleHistoryItemClick(static_cast<int>(static_cast<intptr_t>(wParam)));
        return 0;
    case kMsgClearHistory:
        HandleClearHistory();
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK UiThreadMouseHookProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION &&
        nativeCallbacksActive.load(std::memory_order_acquire) &&
        !gShuttingDown.load(std::memory_order_acquire) &&
        lParam) {
        const auto* mhs = reinterpret_cast<const MOUSEHOOKSTRUCT*>(lParam);

        if (wParam == WM_LBUTTONUP && gSwallowNextLButtonUp) {
            gSwallowNextLButtonUp = false;
            return 1;
        }

        // While CSP's native PWPopupEditBox modal loop is active, intercept hover & clicks on our
        // live native search history dropdown and flanking [🔍▾] / [×] wings BEFORE RunModal sees them!
        if (gInRunInlineEdit.load(std::memory_order_acquire)) {
            // 1. Live native search history dropdown
            if (gHistoryDropVisible && gHistoryDropHwnd && IsWindowVisible(gHistoryDropHwnd) &&
                gHistoryDropLayout.windowRect.Contains(mhs->pt.x, mhs->pt.y)) {
                const int dropHit = HitTestHistoryDropdownScreen(gHistoryDropLayout, mhs->pt.x, mhs->pt.y);
                if (wParam == WM_MOUSEMOVE) {
                    if (gChromeHover != ChromeButtonId::None) {
                        gChromeHover = ChromeButtonId::None;
                        InvalidateChromeWings();
                    }
                    if (dropHit != gHistoryDropHover) {
                        gHistoryDropHover = dropHit;
                        InvalidateRect(gHistoryDropHwnd, nullptr, FALSE);
                    }
                } else if (wParam == WM_LBUTTONDOWN) {
                    if ((dropHit >= 0 || dropHit == kHistoryHitClear) && gHelperHwnd && IsWindow(gHelperHwnd)) {
                        PostMessageW(gHelperHwnd, kMsgHistoryItemClick, static_cast<WPARAM>(static_cast<intptr_t>(dropHit)), 0);
                    }
                    gSwallowNextLButtonUp = true;
                    return 1; // Keep native inline-edit modal undisturbed while our handler commits or clears!
                }
                return CallNextHookEx(gMouseHook, nCode, wParam, lParam);
            } else if (wParam == WM_MOUSEMOVE && gHistoryDropHover != kHistoryHitNone) {
                gHistoryDropHover = kHistoryHitNone;
                if (gHistoryDropHwnd && IsWindow(gHistoryDropHwnd)) {
                    InvalidateRect(gHistoryDropHwnd, nullptr, FALSE);
                }
            }

            // 2. Flanking left [🔍▾] and right [×] wings
            const bool wingsVis =
                (gLeftWingHwnd && IsWindowVisible(gLeftWingHwnd)) ||
                (gRightWingHwnd && IsWindowVisible(gRightWingHwnd));
            if (wingsVis) {
                const ChromeButtonId hit = HitTestChromeScreen(gActiveBarLayout, mhs->pt.x, mhs->pt.y);
                if (wParam == WM_MOUSEMOVE) {
                    if (hit != gChromeHover) {
                        gChromeHover = hit;
                        InvalidateChromeWings();
                    }
                } else if (wParam == WM_LBUTTONDOWN) {
                    if (hit == ChromeButtonId::Clear) {
                        if (gHelperHwnd && IsWindow(gHelperHwnd)) {
                            PostMessageW(gHelperHwnd, kMsgChromeClear, 0, 0);
                        }
                        gSwallowNextLButtonUp = true;
                        return 1; // Keep native inline edit open & focused!
                    }
                    if (hit == ChromeButtonId::History) {
                        if (gHelperHwnd && IsWindow(gHelperHwnd)) {
                            PostMessageW(gHelperHwnd, kMsgChromeHistory, 0, 0);
                        }
                        gSwallowNextLButtonUp = true;
                        return 1; // Keep native inline edit open & focused while toggling history dropdown!
                    }
                }
            }
            return CallNextHookEx(gMouseHook, nCode, wParam, lParam);
        }

        // Normal idle state: click-anywhere on narrow URLayerKeywordField opens full floating search bar!
        if (wParam == WM_LBUTTONDOWN) {
            PendingInlineEdit found{};
            if (TryHitTestKeywordFields(mhs->pt, mhs->hwnd, found)) {
                {
                    std::lock_guard<std::mutex> lk(gPendingMutex);
                    gPendingEdit = found;
                    gHasPendingEdit = true;
                }
                if (gHelperHwnd && IsWindow(gHelperHwnd)) {
                    PostMessageW(gHelperHwnd, kMsgBeginInlineEdit, 0, 0);
                }
                gSwallowNextLButtonUp = true;
                return 1;
            }
        }
    }
    return CallNextHookEx(gMouseHook, nCode, wParam, lParam);
}

void EnsureUiThreadHookInstalled() noexcept {
    if (gShuttingDown.load(std::memory_order_acquire)) return;
    if (!IsOnHostUiThread()) return;

    const DWORD tid = GetCurrentThreadId();
    gUiThreadId.store(tid, std::memory_order_release);

    if (!gClassesRegistered) {
        HINSTANCE hInst = GetModuleHandleW(nullptr);
        WNDCLASSEXW hwc{};
        hwc.cbSize        = sizeof(hwc);
        hwc.lpfnWndProc   = HelperWndProc;
        hwc.hInstance     = hInst;
        hwc.lpszClassName = kHelperClassName;
        RegisterClassExW(&hwc);

        WNDCLASSEXW cwc{};
        cwc.cbSize        = sizeof(cwc);
        cwc.style         = CS_HREDRAW | CS_VREDRAW | CS_DROPSHADOW;
        cwc.lpfnWndProc   = ChromeWndProc;
        cwc.hInstance     = hInst;
        cwc.hCursor       = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        cwc.lpszClassName = kChromeClassName;
        RegisterClassExW(&cwc);

        WNDCLASSEXW dwc{};
        dwc.cbSize        = sizeof(dwc);
        dwc.style         = CS_HREDRAW | CS_VREDRAW | CS_DROPSHADOW;
        dwc.lpfnWndProc   = HistoryDropWndProc;
        dwc.hInstance     = hInst;
        dwc.hCursor       = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        dwc.lpszClassName = kHistoryDropClassName;
        RegisterClassExW(&dwc);

        gClassesRegistered = true;
    }

    if (!gHelperHwnd || !IsWindow(gHelperHwnd)) {
        gHelperHwnd = CreateWindowExW(
            0, kHelperClassName, L"", 0, 0, 0, 0, 0,
            HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
    }

    if (!gMouseHook) {
        gMouseHook = SetWindowsHookExW(WH_MOUSE, UiThreadMouseHookProc, nullptr, tid);
    }
}

// ============================================================================
// Native Hooks
// ============================================================================
NativeShared* HookLayerKeywordFieldCtor(NativeShared* out) {
    NativeShared* ret = gOrigLayerKeywordFieldCtor ? gOrigLayerKeywordFieldCtor(out) : out;
    if (nativeCallbacksActive.load(std::memory_order_acquire) &&
        !gShuttingDown.load(std::memory_order_acquire) &&
        ret && ret->object) {
        TrackKeywordField(ret->object);
    }
    return ret;
}

void* HookLayerKeywordFieldDtor(void* self, uint32_t flags) {
    if (self) {
        UntrackKeywordField(self);
    }
    return gOrigLayerKeywordFieldDtor ? gOrigLayerKeywordFieldDtor(self, flags) : self;
}

void HookLayerKeywordFieldOnDraw(void* self, void* dc) {
    if (nativeCallbacksActive.load(std::memory_order_acquire) &&
        !gShuttingDown.load(std::memory_order_acquire) &&
        self) {
        TrackKeywordField(self);
    }
    if (gOrigLayerKeywordFieldOnDraw) {
        gOrigLayerKeywordFieldOnDraw(self, dc);
    }
}

int HookRunInlineEdit(void* outPwString, void* opts, void* callbacks) {
    const bool  forced      = gForceExpandNextEdit;
    const bool  hasAnchor   = gHasPendingAnchor;
    const bool  openDropNow = gPendingOpenHistoryDropdown;
    void*       kw          = gPendingKeywordField;
    RectI       anchorRc    = gPendingAnchorRect;
    gForceExpandNextEdit        = false;
    gHasPendingAnchor           = false;
    gPendingOpenHistoryDropdown = false;
    gPendingKeywordField        = nullptr;

    if (!nativeCallbacksActive.load(std::memory_order_acquire) ||
        gShuttingDown.load(std::memory_order_acquire) ||
        !opts || !gBinding.present) {
        return gOrigRunInlineEdit ? gOrigRunInlineEdit(outPwString, opts, callbacks) : 0;
    }

    EnsureUiThreadHookInstalled();

    auto* rc = reinterpret_cast<RECT*>(Bytes(opts) + gBinding.offInlineEditRect);
    if (!NativeReadable(rc, sizeof(RECT))) {
        return gOrigRunInlineEdit ? gOrigRunInlineEdit(outPwString, opts, callbacks) : 0;
    }

    const RectI origRc{rc->left, rc->top, rc->right, rc->bottom};
    if (!kw) {
        RectI foundAnchor{};
        kw = FindOwningKeywordFieldForRect(origRc, foundAnchor);
        if (kw && !hasAnchor) {
            anchorRc = foundAnchor;
        }
    }
    const bool useAnchor = !anchorRc.IsEmpty();

    const POINT pt{
        useAnchor ? (anchorRc.left + anchorRc.right) / 2 : (origRc.left + origRc.right) / 2,
        useAnchor ? (anchorRc.top + anchorRc.bottom) / 2 : (origRc.top + origRc.bottom) / 2
    };
    const int dpi = QueryPointDpi(pt, nullptr);
    const Config cfg = GetConfig();

    if (!kw || !ShouldExpandInlineEdit(cfg, origRc, forced, dpi)) {
        // Non-search inline edit (e.g. layer rename) or wide search bar: run CSP's original RunInlineEdit untouched!
        struct RunGuard {
            RunGuard() noexcept  { gInRunInlineEdit.store(true,  std::memory_order_release); }
            ~RunGuard() noexcept { gInRunInlineEdit.store(false, std::memory_order_release); }
        } guard;
        return gOrigRunInlineEdit ? gOrigRunInlineEdit(outPwString, opts, callbacks) : 0;
    }

    // Compute unified floating bar [ 🔍▾ | PWPopupEditBox | × ] clamped cleanly inside monitor workArea!
    const RectI workArea = QueryMonitorWorkArea(pt);
    const ExpandedBarLayout lay = ComputeExpandedBarLayout(
        useAnchor ? anchorRc : RectI{},
        origRc, workArea, cfg, dpi);

    rc->left   = lay.inlineOptsRect.left;
    rc->top    = lay.inlineOptsRect.top;
    rc->right  = lay.inlineOptsRect.right;
    rc->bottom = lay.inlineOptsRect.bottom;

    // Run CSP's exact 2-step RunInlineEdit sequence (Create -> Show Topmost Wings -> ExecuteModal -> Hide Wings)
    // so we hold the live PWPopupEditBox HWND + PWEditBox* for the flanking [🔍▾] and [×] wings!
    NativeShared popupSp{};
    RawFn<PopupEditCreateFn>(gBinding.rvaPopupEditCreate)(&popupSp, opts, callbacks);
    if (!popupSp.object) {
        ReleaseShared(popupSp);
        return 0;
    }

    NativeShared editBoxSp{};
    {
        NativeShared popupCopyForEdit{};
        if (TryRetainShared(popupSp, popupCopyForEdit)) {
            RawFn<PopupEditGetEditBoxFn>(gBinding.rvaPopupEditGetEditBox)(&editBoxSp, &popupCopyForEdit);
        }
    }

    bool initHasText = false;
    {
        void* clearable = nullptr;
        if (ReadPtrSafe(reinterpret_cast<uintptr_t>(kw) + gBinding.offKeywordClearable, &clearable, sizeof(clearable)) && clearable) {
            initHasText = IsClearableKeywordNonEmpty(clearable);
        }
    }

    gActiveWorkArea          = workArea;
    gActiveKeywordField      = kw;
    gActivePopupWin          = popupSp.object;
    gActivePopupHwnd         = ExtractHostHwndFromPwWindowObj(popupSp.object);
    gActiveEditBoxSp         = editBoxSp;
    gActiveHasHistoryMenu    = true;
    gActiveHasText           = QueryActiveEditBoxHasText() || initHasText;
    gHasPendingCommitKeyword = false;
    gPendingCommitKeyword.clear();
    gClearHistoryAfterModal  = false;
    ReadNativeSearchHistory(kw, gActiveHistoryItems, gActiveHistoryCurrentKw, gActiveHistoryClearLabel);

    if (gExpandLogCount.fetch_add(1, std::memory_order_relaxed) < 5) {
        char msg[256];
        sprintf_s(msg,
            "SearchBoxPopup: expanded dual-wing bar (%dx%d -> edit=%dx%d bar=%dx%d @ dpi=%d forced=%d openDrop=%d histItems=%zu hasText=%d).",
            origRc.Width(), origRc.Height(),
            lay.inlineOptsRect.Width(), lay.inlineOptsRect.Height(),
            lay.chromeScreenRect.Width(), lay.chromeScreenRect.Height(),
            dpi, forced ? 1 : 0, openDropNow ? 1 : 0, gActiveHistoryItems.size(), gActiveHasText ? 1 : 0);
        CspIdleLog(msg);
    }

    ShowChromeWings(lay, dpi);
    if (openDropNow) {
        ShowHistoryDropdown();
    }

    uint32_t modalFlags = 0;
    ReadPtrSafe(reinterpret_cast<uintptr_t>(opts) + gBinding.offInlineEditFlags, &modalFlags, sizeof(modalFlags));

    int result = 0;
    {
        struct RunGuard {
            RunGuard() noexcept  { gInRunInlineEdit.store(true,  std::memory_order_release); }
            ~RunGuard() noexcept { gInRunInlineEdit.store(false, std::memory_order_release); }
        } guard;

        NativeShared popupCopyForModal{};
        if (TryRetainShared(popupSp, popupCopyForModal)) {
            result = RawFn<PopupEditExecuteModalFn>(gBinding.rvaPopupEditExecuteModal)(
                &popupCopyForModal, outPwString, 0, modalFlags);
        }
    }

    const bool clearHistory = gClearHistoryAfterModal;
    gClearHistoryAfterModal = false;

    // If user clicked "Clear history", force cancel (result=0) so we NEVER alter/commit the search box
    // text before immediately invoking CSP's native ClearHistory confirmation dialog!
    // Otherwise, if user clicked a native search history item, guarantee outPwString & result=1.
    if (clearHistory) {
        result = 0;
    } else if (gHasPendingCommitKeyword && outPwString) {
        if (WriteNativePwString(outPwString, gPendingCommitKeyword)) {
            result = 1;
        }
    }
    gHasPendingCommitKeyword = false;
    gPendingCommitKeyword.clear();

    HideChromeWings();
    gActiveKeywordField   = nullptr;
    gActivePopupWin       = nullptr;
    gActivePopupHwnd      = nullptr;
    gActiveHasHistoryMenu = false;
    gActiveHasText        = false;
    gActiveHistoryItems.clear();
    gActiveHistoryCurrentKw.clear();
    ReleaseShared(gActiveEditBoxSp);
    ReleaseShared(popupSp);

    if (clearHistory && gPendingHistoryKeywordField && gHelperHwnd && IsWindow(gHelperHwnd)) {
        PostMessageW(gHelperHwnd, kMsgClearHistory, 0, 0);
    }
    return result;
}

} // namespace

// ============================================================================
// Public API
// ============================================================================
void Prepare(const wchar_t* iniPath, bool hostSupported) noexcept {
    gIniPath = (iniPath && *iniPath) ? std::wstring(iniPath) : std::wstring();
    gSupported.store(hostSupported, std::memory_order_release);
    ReloadFromIni();
}

bool InitializeHooks(unsigned char* hostBase, const CspProfileV2::SearchBoxPopupBinding* binding) noexcept {
    if (!hostBase || !binding || !binding->present) return false;
    if (gHooksInstalled.load(std::memory_order_acquire)) return true;

    const auto baseAddr = reinterpret_cast<uintptr_t>(hostBase);
    uint8_t bKwCtor[32]{}, bKwDtor[32]{}, bKwDraw[32]{}, bRunEdit[32]{};

    const bool guardsOk =
        CspProfileV2::VerifyGuardAndRead(baseAddr, binding->guardLayerKeywordFieldCtor, CspProfileV2::DefaultProcessMemReader, bKwCtor) == CspProfileV2::ModuleStatus::Ready &&
        CspProfileV2::VerifyGuardAndRead(baseAddr, binding->guardLayerKeywordFieldDtor, CspProfileV2::DefaultProcessMemReader, bKwDtor) == CspProfileV2::ModuleStatus::Ready &&
        CspProfileV2::VerifyGuardAndRead(baseAddr, binding->guardLayerKeywordFieldOnDraw, CspProfileV2::DefaultProcessMemReader, bKwDraw) == CspProfileV2::ModuleStatus::Ready &&
        CspProfileV2::VerifyGuardAndRead(baseAddr, binding->guardRunInlineEdit, CspProfileV2::DefaultProcessMemReader, bRunEdit) == CspProfileV2::ModuleStatus::Ready &&
        CspProfileV2::VerifyGuards(baseAddr, binding->helperGuards, CspProfileV2::DefaultProcessMemReader) == CspProfileV2::ModuleStatus::Ready;
    if (!guardsOk) {
        CspIdleLog("SearchBoxPopup: Profile v2 guard mismatch; module disabled.");
        return false;
    }

    gHost = hostBase;
    gBinding = *binding;
    gShuttingDown.store(false, std::memory_order_release);
    gInRunInlineEdit.store(false, std::memory_order_release);

    const bool ok =
        InstallNativeHook(hostBase + binding->rvaLayerKeywordFieldCtor,   reinterpret_cast<void*>(HookLayerKeywordFieldCtor),   bKwCtor,  binding->guardLayerKeywordFieldCtor.len,   &gOrigLayerKeywordFieldCtor) != nullptr &&
        InstallNativeHook(hostBase + binding->rvaLayerKeywordFieldDtor,   reinterpret_cast<void*>(HookLayerKeywordFieldDtor),   bKwDtor,  binding->guardLayerKeywordFieldDtor.len,   &gOrigLayerKeywordFieldDtor) != nullptr &&
        InstallNativeHook(hostBase + binding->rvaLayerKeywordFieldOnDraw, reinterpret_cast<void*>(HookLayerKeywordFieldOnDraw), bKwDraw,  binding->guardLayerKeywordFieldOnDraw.len, &gOrigLayerKeywordFieldOnDraw) != nullptr &&
        InstallNativeHook(hostBase + binding->rvaRunInlineEdit,           reinterpret_cast<void*>(HookRunInlineEdit),           bRunEdit, binding->guardRunInlineEdit.len,           &gOrigRunInlineEdit) != nullptr;

    if (!ok) {
        CspIdleLog("SearchBoxPopup: failed to install native hooks.");
        return false;
    }

    EnsureUiThreadHookInstalled();

    gHooksInstalled.store(true, std::memory_order_release);
    gSupported.store(true, std::memory_order_release);
    CspIdleLog("SearchBoxPopup: installed Profile v2 unified floating search bar (history + native inline-edit + clear).");
    return true;
}

void Shutdown() noexcept {
    gShuttingDown.store(true, std::memory_order_release);
    if (gMouseHook) {
        UnhookWindowsHookEx(gMouseHook);
        gMouseHook = nullptr;
    }
    HideChromeWings();
    if (gHistoryDropHwnd && IsWindow(gHistoryDropHwnd)) {
        DestroyWindow(gHistoryDropHwnd);
    }
    gHistoryDropHwnd = nullptr;
    if (gLeftWingHwnd && IsWindow(gLeftWingHwnd)) {
        DestroyWindow(gLeftWingHwnd);
    }
    gLeftWingHwnd = nullptr;
    if (gRightWingHwnd && IsWindow(gRightWingHwnd)) {
        DestroyWindow(gRightWingHwnd);
    }
    gRightWingHwnd = nullptr;
    if (gHelperHwnd && IsWindow(gHelperHwnd)) {
        DestroyWindow(gHelperHwnd);
    }
    gHelperHwnd = nullptr;
    gSwallowNextLButtonUp = false;
    gForceExpandNextEdit = false;
    gHasPendingAnchor = false;
    gPendingOpenHistoryDropdown = false;
    gPendingKeywordField = nullptr;
    gPendingHistoryKeywordField = nullptr;
    gHasPendingCommitKeyword = false;
    gPendingCommitKeyword.clear();
    gClearHistoryAfterModal = false;
    gActiveHistoryItems.clear();
    gActiveHistoryCurrentKw.clear();
    for (auto& slot : gFastKwCache) {
        slot.store(0, std::memory_order_release);
    }
    {
        std::lock_guard<std::mutex> lk(gTrackMutex);
        gKeywordFields.clear();
    }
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
    return true;
}

void CommitPreference(bool enabled) noexcept {
    AcquireSRWLockExclusive(&gConfigLock);
    gConfig.enabled = enabled;
    ReleaseSRWLockExclusive(&gConfigLock);
}

void SetConfig(const Config& cfg) noexcept {
    const Config clean = SanitizeConfig(cfg);
    AcquireSRWLockExclusive(&gConfigLock);
    gConfig = clean;
    ReleaseSRWLockExclusive(&gConfigLock);
    SaveToIni(clean);
}

void ReloadFromIni() noexcept {
    Config c = DefaultConfig();
    if (!gIniPath.empty()) {
        c.enabled             = GetPrivateProfileIntW(L"SearchBoxPopup", L"Enabled", 1, gIniPath.c_str()) != 0;
        c.alwaysPopup         = GetPrivateProfileIntW(L"SearchBoxPopup", L"AlwaysPopup", 0, gIniPath.c_str()) != 0;
        c.narrowThresholdPx96 = static_cast<int>(GetPrivateProfileIntW(L"SearchBoxPopup", L"NarrowThresholdPx", c.narrowThresholdPx96, gIniPath.c_str()));
        c.popupWidthPx96      = static_cast<int>(GetPrivateProfileIntW(L"SearchBoxPopup", L"PopupWidthPx", c.popupWidthPx96, gIniPath.c_str()));
        c.popupHeightPx96     = static_cast<int>(GetPrivateProfileIntW(L"SearchBoxPopup", L"PopupHeightPx", c.popupHeightPx96, gIniPath.c_str()));
    }
    c = SanitizeConfig(c);
    AcquireSRWLockExclusive(&gConfigLock);
    gConfig = c;
    ReleaseSRWLockExclusive(&gConfigLock);
}

void SaveToIni(const Config& cfg) noexcept {
    if (gIniPath.empty()) return;
    const Config c = SanitizeConfig(cfg);
    wchar_t buf[32]{};
    WritePrivateProfileStringW(L"SearchBoxPopup", L"Enabled",     c.enabled ? L"1" : L"0", gIniPath.c_str());
    WritePrivateProfileStringW(L"SearchBoxPopup", L"AlwaysPopup", c.alwaysPopup ? L"1" : L"0", gIniPath.c_str());
    swprintf_s(buf, L"%d", c.narrowThresholdPx96);
    WritePrivateProfileStringW(L"SearchBoxPopup", L"NarrowThresholdPx", buf, gIniPath.c_str());
    swprintf_s(buf, L"%d", c.popupWidthPx96);
    WritePrivateProfileStringW(L"SearchBoxPopup", L"PopupWidthPx", buf, gIniPath.c_str());
    swprintf_s(buf, L"%d", c.popupHeightPx96);
    WritePrivateProfileStringW(L"SearchBoxPopup", L"PopupHeightPx", buf, gIniPath.c_str());
}

} // namespace SearchBoxPopupModule
