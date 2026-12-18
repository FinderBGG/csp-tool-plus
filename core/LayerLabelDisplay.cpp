#include "ChannelBBindings.h"
#include "CspPlus.h"
#include "LayerLabelStyle.h"
#include "NativeBridge.h"
#include "NativeSkin.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace {

struct RawColor {
    uint32_t r, g, b;
};

struct Rational {
    int64_t num = 0;
    int64_t den = 1;
};

using IntRect = LayerLabel::RectI;

using DrawItemFn = void(*)(
    void* view, void* painter, void* item, int isActiveRow,
    const RawColor* textColor, const uint32_t* alpha,
    void* fontProvider, uint64_t scrollPacked,
    void* arg9, void* arg10, void* arg11);

using DrawTextFn = void(*)(
    void* painter, int left, int top, int right, int bottom,
    const void* pwString, void* pwFont, int alignH, int flags,
    const RawColor* color, const uint32_t* alpha);

unsigned char* gBase = nullptr;
CspProfileV2::LayerLabelBinding gBinding{};
DrawItemFn gOriginalDrawItem = nullptr;
std::atomic<bool> gHookInstalled{false};
std::atomic<bool> gHookErrorLogged{false};

// Weak reference to the most recently painted URLayerListView for live repaint.
SRWLOCK gViewLock = SRWLOCK_INIT;
void* gTrackedViewObj = nullptr;
void* gTrackedViewCtrl = nullptr;
DWORD gTrackedUiThread = 0;

template<class T>
T Fn(uintptr_t rva) noexcept {
    return reinterpret_cast<T>(gBase + rva);
}

struct ScopedPwString {
    alignas(16) unsigned char storage[0x30]{};
    bool alive = false;

    ScopedPwString() noexcept {
        if (gBase && gBinding.rvaPwStrCtor) {
            Fn<void*(*)(void*)>(gBinding.rvaPwStrCtor)(storage);
            alive = true;
        }
    }
    explicit ScopedPwString(const std::wstring& value) noexcept : ScopedPwString() {
        Assign(value);
    }
    ~ScopedPwString() noexcept {
        if (alive && gBase && gBinding.rvaPwStrDtor) Fn<void(*)(void*)>(gBinding.rvaPwStrDtor)(storage);
    }
    ScopedPwString(const ScopedPwString&) = delete;
    ScopedPwString& operator=(const ScopedPwString&) = delete;

    void Assign(const std::wstring& value) noexcept {
        if (!alive || !gBase || !gBinding.rvaPwStrResize) return;
        const int len = static_cast<int>((std::min)(value.size(), static_cast<size_t>(512)));
        auto* dst = Fn<wchar_t*(*)(void*, int)>(gBinding.rvaPwStrResize)(storage, len);
        if (dst && len > 0) std::memcpy(dst, value.data(), static_cast<size_t>(len) * sizeof(wchar_t));
    }
};

struct ScopedShared {
    NativeShared ptr{};
    ~ScopedShared() noexcept { NativeSkin::Release(ptr); }
    ScopedShared() = default;
    ScopedShared(const ScopedShared&) = delete;
    ScopedShared& operator=(const ScopedShared&) = delete;
};

template<class T>
bool SafeRead(const void* addr, T& out) noexcept {
    if (!addr) return false;
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), addr, &out, sizeof(T), &got) && got == sizeof(T);
}

std::wstring ReadPwString(const void* pwStr) {
    if (!pwStr) return {};
    const auto* bytes = static_cast<const unsigned char*>(pwStr);
    int32_t len = 0;
    if (!SafeRead(bytes + gBinding.offPwStringLen, len) || len <= 0 || len > 4096) return {};
    const wchar_t* heapPtr = nullptr;
    if (!SafeRead(bytes + gBinding.offPwStringHeapPtr, heapPtr)) return {};
    const wchar_t* src = heapPtr ? heapPtr : reinterpret_cast<const wchar_t*>(bytes + gBinding.offPwStringInlineBuf);
    std::wstring out(static_cast<size_t>(len), L'\0');
    SIZE_T got = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), src, out.data(), static_cast<size_t>(len) * sizeof(wchar_t), &got) ||
        got != static_cast<size_t>(len) * sizeof(wchar_t)) {
        return {};
    }
    return out;
}

void ReleaseWeakControl(void* ctrl) noexcept {
    if (!ctrl) return;
    if (InterlockedDecrement(reinterpret_cast<volatile LONG*>(static_cast<unsigned char*>(ctrl) + 12)) == 0) {
        void** vtable = nullptr;
        if (SafeRead(ctrl, vtable) && vtable) {
            void* destroyThis = nullptr;
            if (SafeRead(vtable + 2, destroyThis) && destroyThis) {
                reinterpret_cast<void(*)(void*)>(destroyThis)(ctrl);
            }
        }
    }
}

void TrackLayerListView(void* view) noexcept {
    if (!view || !gBase || !gBinding.rvaLayerViewVtable) return;
    uintptr_t vt = 0;
    if (!SafeRead(view, vt) || vt != reinterpret_cast<uintptr_t>(gBase + gBinding.rvaLayerViewVtable)) return;
    NativeShared selfWeak{};
    if (!SafeRead(static_cast<unsigned char*>(view) + 0x18, selfWeak) || selfWeak.object != view || !selfWeak.control)
        return;

    void* oldCtrl = nullptr;
    AcquireSRWLockExclusive(&gViewLock);
    gTrackedUiThread = GetCurrentThreadId();
    if (gTrackedViewObj != view || gTrackedViewCtrl != selfWeak.control) {
        InterlockedIncrement(reinterpret_cast<volatile LONG*>(static_cast<unsigned char*>(selfWeak.control) + 12));
        oldCtrl = gTrackedViewCtrl;
        gTrackedViewObj = view;
        gTrackedViewCtrl = selfWeak.control;
    }
    ReleaseSRWLockExclusive(&gViewLock);
    if (oldCtrl) ReleaseWeakControl(oldCtrl);
}

// RAII guard temporarily masking [item+0x178] (name PWString*) and [item+0x70]
// (line2Rect) while calling original DrawItem so all native row chrome, icons,
// thumbnails, and masks paint intact while native text drawing is skipped.
struct ItemTextMaskGuard {
    unsigned char* itemBytes = nullptr;
    void* savedNamePtr = nullptr;
    IntRect savedSubRect{};
    bool active = false;

    ItemTextMaskGuard(void* item, void* emptyPwStr) noexcept {
        if (!item || !emptyPwStr) return;
        itemBytes = static_cast<unsigned char*>(item);
        std::memcpy(&savedNamePtr, itemBytes + 0x178, sizeof(savedNamePtr));
        std::memcpy(&savedSubRect, itemBytes + 0x70, sizeof(savedSubRect));
        std::memcpy(itemBytes + 0x178, &emptyPwStr, sizeof(emptyPwStr));
        constexpr IntRect emptyRect{0, 0, 0, 0};
        std::memcpy(itemBytes + 0x70, &emptyRect, sizeof(emptyRect));
        active = true;
    }
    void Restore() noexcept {
        if (!active) return;
        std::memcpy(itemBytes + 0x178, &savedNamePtr, sizeof(savedNamePtr));
        std::memcpy(itemBytes + 0x70, &savedSubRect, sizeof(savedSubRect));
        active = false;
    }
    ~ItemTextMaskGuard() noexcept { Restore(); }
    ItemTextMaskGuard(const ItemTextMaskGuard&) = delete;
    ItemTextMaskGuard& operator=(const ItemTextMaskGuard&) = delete;
};

void DrawOptionalBadgeIcon(void* view, void* painter, const unsigned char* itemBytes,
    const uint32_t* alpha, const Rational scales[2], IntRect& targetRect) noexcept {
    int32_t badge1 = 0, badge2 = 0;
    if (!SafeRead(itemBytes + 0x1dc, badge1) || !badge1) return;
    if (!SafeRead(itemBytes + 0x1e0, badge2) || !badge2) return;
    void* iconHandle = nullptr;
    if (!SafeRead(gBase + gBinding.rvaBadgeIconGlobal, iconHandle) || !iconHandle) return;

    int32_t iconSize[2]{};
    Fn<void(*)(void*, int32_t[2], const void*)>(gBinding.rvaIconGetSize)(iconHandle, iconSize, scales);
    if (iconSize[0] <= 0 || iconSize[1] <= 0) return;

    IntRect iconRect{
        targetRect.right - iconSize[0],
        targetRect.top,
        targetRect.right,
        targetRect.top + iconSize[1]
    };
    uint32_t iconAlpha = *alpha;
    if ((badge2 & 1) == 0) iconAlpha >>= 1;
    const int tone = Fn<int(*)()>(gBinding.rvaGetThemeTone)();
    Fn<void(*)(void*, void*, const IntRect*, const void*, const uint32_t*, int)>(gBinding.rvaDrawBadgeIcon)(
        view, painter, &iconRect, gBase + gBinding.rvaBadgeIconGlobal, &iconAlpha, tone);
    targetRect.right = iconRect.left + 4;
}

void DrawSingleLine(void* painter, void* fontObj, const IntRect& box, const std::wstring& text,
    const RawColor& baseColor, const uint32_t* alpha, bool containsName, bool blendWarning,
    uint32_t statusFlags) noexcept {
    if (text.empty() || !box.IsNonEmpty() || !painter || !fontObj) return;
    void** vtable = nullptr;
    if (!SafeRead(painter, vtable) || !vtable) return;
    void* drawEllipsisAddr = nullptr;
    if (!SafeRead(vtable + (0x170 / sizeof(void*)), drawEllipsisAddr) || !drawEllipsisAddr) return;

    ScopedPwString pw(text);
    int32_t measured[2]{};
    Fn<void(*)(void*, int32_t[2], const void*, unsigned)>(gBinding.rvaMeasureText)(fontObj, measured, pw.storage, 0u);
    const int32_t textH = measured[1] > 0 ? measured[1] : (box.bottom - box.top);
    const int32_t top = box.top + ((box.bottom - box.top) - textH) / 2;
    const int32_t bottom = top + textH;

    RawColor color = baseColor;
    if (containsName && statusFlags) {
        if (statusFlags & (1u << 12)) {
            Fn<void(*)(RawColor*, unsigned char, unsigned char, unsigned char)>(gBinding.rvaColorSetRgb)(&color, 0xff, 0, 0);
        } else if (statusFlags & (1u << 13)) {
            Fn<void(*)(RawColor*, unsigned char, unsigned char, unsigned char)>(gBinding.rvaColorSetRgb)(&color, 0xc0, 0, 0);
        }
    } else if (blendWarning) {
        Fn<void(*)(RawColor*, unsigned char, unsigned char, unsigned char)>(gBinding.rvaColorSetRgb)(&color, 0xdc, 0, 0);
    }

    reinterpret_cast<DrawTextFn>(drawEllipsisAddr)(
        painter, box.left, top, box.right, bottom,
        pw.storage, fontObj, 0, 0, &color, alpha);
}

void HookDrawLayerItem(
    void* view, void* painter, void* item, int isActiveRow,
    const RawColor* textColor, const uint32_t* alpha,
    void* fontProvider, uint64_t scrollPacked,
    void* arg9, void* arg10, void* arg11) {
    if (!gOriginalDrawItem) return;
    if (!nativeCallbacksActive.load(std::memory_order_acquire)) {
        gOriginalDrawItem(view, painter, item, isActiveRow, textColor, alpha, fontProvider, scrollPacked, arg9, arg10, arg11);
        return;
    }

    TrackLayerListView(view);
    const auto style = GetLayerLabelStyle();
    if (!style.enabled || !view || !painter || !item || !textColor || !alpha) {
        gOriginalDrawItem(view, painter, item, isActiveRow, textColor, alpha, fontProvider, scrollPacked, arg9, arg10, arg11);
        return;
    }

    try {
        const auto* itemBytes = static_cast<const unsigned char*>(item);
        IntRect rowBounds40{}, nameRect60{}, subRect70{};
        void* namePtr = nullptr;
        void* celPtr = nullptr;
        void* extraPtr = nullptr;
        int32_t celPrefix = 0, hasOpacity = 0, opacityRaw = 256, blendFlag = 0, blendModeId = 0;
        uint32_t statusFlags = 0;

        if (!SafeRead(itemBytes + 0x40, rowBounds40) ||
            !SafeRead(itemBytes + 0x60, nameRect60) ||
            !SafeRead(itemBytes + 0x70, subRect70) ||
            !SafeRead(itemBytes + 0x178, namePtr) ||
            !SafeRead(itemBytes + 0x188, celPtr) ||
            !SafeRead(itemBytes + 0x198, celPrefix) ||
            !SafeRead(itemBytes + 0x1a0, extraPtr) ||
            !SafeRead(itemBytes + 0x1b0, hasOpacity) ||
            !SafeRead(itemBytes + 0x1b4, opacityRaw) ||
            !SafeRead(itemBytes + 0x1b8, blendFlag) ||
            !SafeRead(itemBytes + 0x1bc, blendModeId) ||
            !SafeRead(itemBytes + 0x1c8, statusFlags)) {
            gOriginalDrawItem(view, painter, item, isActiveRow, textColor, alpha, fontProvider, scrollPacked, arg9, arg10, arg11);
            return;
        }

        const std::wstring nameStr = ReadPwString(namePtr);
        if (nameStr.empty() || !nameRect60.IsNonEmpty()) {
            gOriginalDrawItem(view, painter, item, isActiveRow, textColor, alpha, fontProvider, scrollPacked, arg9, arg10, arg11);
            return;
        }

        const std::wstring celStr = ReadPwString(celPtr);
        const std::wstring extraStr = ReadPwString(extraPtr);

        // 1. Let original DrawItem paint background, selection, thumbnails, masks, and tree chrome.
        {
            ScopedPwString emptyStr;
            ItemTextMaskGuard maskGuard(item, emptyStr.storage);
            gOriginalDrawItem(view, painter, item, isActiveRow, textColor, alpha, fontProvider, scrollPacked, arg9, arg10, arg11);
        }

        // 2. Compute screen-space text rects using the exact scroll offset.
        const int32_t scrollX = static_cast<int32_t>(scrollPacked & 0xffffffffu);
        const int32_t scrollY = static_cast<int32_t>(scrollPacked >> 32);
        const bool hasSubRect = subRect70.IsNonEmpty();
        if (rowBounds40.IsNonEmpty()) rowBounds40.Offset(-scrollX, -scrollY);
        nameRect60.Offset(-scrollX, -scrollY);
        if (hasSubRect) subRect70.Offset(-scrollX, -scrollY);

        // 3. Acquire CSP's native UI scale & layer list font.
        Rational scales[2]{};
        Fn<void(*)(void*, Rational[2])>(gBinding.rvaViewGetScale)(view, scales);
        ScopedShared font;
        Fn<void(*)(NativeShared*, void*, const Rational[2])>(gBinding.rvaGetFont)(&font.ptr, fontProvider, scales);
        if (!font.ptr.object) return;

        // 4. Paint native right-side status icons & optional badge icon in CSP's native slot.
        IntRect& iconSlot = hasSubRect ? subRect70 : nameRect60;
        Fn<void(*)(void*, void*, void*, const uint32_t*, IntRect*)>(gBinding.rvaDrawStatusIcons)(
            view, painter, item, alpha, &iconSlot);
        DrawOptionalBadgeIcon(view, painter, itemBytes, alpha, scales, iconSlot);

        // 5. Resolve localized blend mode string natively when supported by this layer.
        std::wstring blendStr;
        if (blendFlag != 0) {
            ScopedPwString nativeBlend;
            Fn<void(*)(void*, int)>(gBinding.rvaGetBlendName)(nativeBlend.storage, blendModeId);
            blendStr = ReadPwString(nativeBlend.storage);
        }

        // 6. Resolve visual 1/2/3-line rects (CSP 5.1.5 puts [item+0x70] above [item+0x60])
        //    and format according to user's 3-row configuration.
        const auto boxes = LayerLabel::ResolveTextBoxes(nameRect60, subRect70, hasSubRect, rowBounds40);
        LayerLabel::RowInput rowIn{};
        rowIn.name = nameStr;
        rowIn.extraSuffix = extraStr;
        rowIn.celLabel = celStr;
        rowIn.celPrefix = (celPrefix != 0);
        rowIn.hasOpacity = (hasOpacity != 0);
        rowIn.opacityPercent = LayerLabel::OpacityRawToPercent(opacityRaw);
        rowIn.hasBlendMode = (blendFlag != 0);
        rowIn.blendModeId = blendModeId;
        rowIn.blendModeFlag = blendFlag;
        rowIn.blendModeName = blendStr;

        const auto formatted = LayerLabel::FormatRow(style, rowIn, boxes.hasTwoLines);
        if (formatted.isThreeLine() && boxes.hasTwoLines) {
            DrawSingleLine(painter, font.ptr.object, boxes.threeLines[0], formatted.line1, *textColor, alpha,
                formatted.line1ContainsName, formatted.line1BlendWarning, statusFlags);
            DrawSingleLine(painter, font.ptr.object, boxes.threeLines[1], formatted.line2, *textColor, alpha,
                formatted.line2ContainsName, formatted.line2BlendWarning, statusFlags);
            DrawSingleLine(painter, font.ptr.object, boxes.threeLines[2], formatted.line3, *textColor, alpha,
                formatted.line3ContainsName, formatted.line3BlendWarning, statusFlags);
        } else if (formatted.isTwoLine() && boxes.hasTwoLines) {
            DrawSingleLine(painter, font.ptr.object, boxes.topLine, formatted.line1, *textColor, alpha,
                formatted.line1ContainsName, formatted.line1BlendWarning, statusFlags);
            DrawSingleLine(painter, font.ptr.object, boxes.bottomLine, formatted.line2, *textColor, alpha,
                formatted.line2ContainsName, formatted.line2BlendWarning, statusFlags);
        } else if (!formatted.line1.empty()) {
            DrawSingleLine(painter, font.ptr.object, boxes.singleLine, formatted.line1, *textColor, alpha,
                formatted.line1ContainsName, formatted.line1BlendWarning, statusFlags);
        }
    } catch (...) {
        if (!gHookErrorLogged.exchange(true)) {
            CspIdleLog("Layer label display hook encountered an unexpected exception; falling back gracefully.");
        }
    }
}

} // namespace

bool IsLayerLabelDisplayReady() noexcept {
    return gHookInstalled.load(std::memory_order_acquire);
}

void ShutdownLayerLabelDisplay() noexcept {
    gHookInstalled.store(false, std::memory_order_release);
    gBinding = {};
    gOriginalDrawItem = nullptr;
    SetLayerLabelSupported(false);
}

bool InitializeLayerLabelDisplay(void* base, const CspProfileV2::LayerLabelBinding* binding) {
    if (!base || !binding || !binding->present) return false;
    if (gHookInstalled.load(std::memory_order_acquire)) return true;
    gBase = static_cast<unsigned char*>(base);
    gBinding = *binding;

    const auto baseAddr = reinterpret_cast<uintptr_t>(base);
    uint8_t actualDrawItemPrologue[32]{};
    if (CspProfileV2::VerifyGuardAndRead(
            baseAddr, gBinding.guardDrawItem, CspProfileV2::DefaultProcessMemReader, actualDrawItemPrologue) !=
        CspProfileV2::ModuleStatus::Ready) {
        CspIdleLog("Layer label display hook skipped: DrawItem prologue mismatch.");
        gBinding = {};
        return false;
    }
    if (!gBinding.helperGuards.empty() &&
        CspProfileV2::VerifyGuards(baseAddr, gBinding.helperGuards, CspProfileV2::DefaultProcessMemReader) !=
        CspProfileV2::ModuleStatus::Ready) {
        CspIdleLog("Layer label display hook skipped: helper guard mismatch.");
        gBinding = {};
        return false;
    }
    if (gBinding.hasGuardBadgeIconGlobal &&
        CspProfileV2::VerifyGuardAndRead(
            baseAddr, gBinding.guardBadgeIconGlobal, CspProfileV2::DefaultProcessMemReader, nullptr) !=
        CspProfileV2::ModuleStatus::Ready) {
        CspIdleLog("Layer label display hook skipped: badgeIconGlobal DataRef mismatch.");
        gBinding = {};
        return false;
    }

    if (!InstallNativeHook(gBase + gBinding.rvaDrawItem, reinterpret_cast<void*>(&HookDrawLayerItem),
            actualDrawItemPrologue, gBinding.guardDrawItem.len, &gOriginalDrawItem)) {
        CspIdleLog("Layer label display hook installation failed; original layer panel retained.");
        gBinding = {};
        return false;
    }
    gHookInstalled.store(true, std::memory_order_release);
    SetLayerLabelSupported(true);
    char line[160];
    sprintf_s(line, "Installed configurable layer label display hook via Profile v2 (URLayerListView::DrawItem @ 0x%x).",
              gBinding.rvaDrawItem);
    CspIdleLog(line);
    return true;
}

bool InitializeLayerLabelDisplay(void* base) {
    if (!base || !CspHost::IsCsp515()) return false;
    CspProfileV2::HostProfileV2 prof{};
    CspProfileV2::LayerLabelBinding b{};
    if (!CspProfileV2::TryBuildBuiltinProfileV2(Csp515::Hash, prof) ||
        !CspProfileV2::ExtractLayerLabelBinding(prof, b)) {
        return false;
    }
    return InitializeLayerLabelDisplay(base, &b);
}

void RequestLayerListRepaint() {
    if (!gBase || !gHookInstalled.load(std::memory_order_acquire)) return;
    void* obj = nullptr;
    void* ctrl = nullptr;
    DWORD uiTid = 0;
    AcquireSRWLockShared(&gViewLock);
    obj = gTrackedViewObj;
    ctrl = gTrackedViewCtrl;
    uiTid = gTrackedUiThread;
    if (ctrl) InterlockedIncrement(reinterpret_cast<volatile LONG*>(static_cast<unsigned char*>(ctrl) + 12));
    ReleaseSRWLockShared(&gViewLock);
    if (!obj || !ctrl) return;

    struct WeakGuard { void* c; ~WeakGuard() { ReleaseWeakControl(c); } } wg{ctrl};
    if (uiTid && uiTid != GetCurrentThreadId()) return;

    // Atomically lock strong refcount > 0 before touching the tracked view.
    auto* strongPtr = reinterpret_cast<volatile LONG*>(static_cast<unsigned char*>(ctrl) + 8);
    LONG strong = *strongPtr;
    while (strong > 0) {
        const LONG prev = InterlockedCompareExchange(strongPtr, strong + 1, strong);
        if (prev == strong) break;
        strong = prev;
    }
    if (strong <= 0) return;

    NativeShared locked{obj, ctrl};
    uintptr_t vt = 0;
    if (SafeRead(obj, vt) && vt == reinterpret_cast<uintptr_t>(gBase + gBinding.rvaLayerViewVtable)) {
        Fn<void(*)(void*)>(gBinding.rvaViewInvalidate)(obj);
    }
    NativeSkin::Release(locked);
}
