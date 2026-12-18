#define NOMINMAX
#include "BlendModePreviewModule.h"
#include "BlendModePreviewMath.h"
#include "ChannelBBindings.h"
#include "CspPlus.h"
#include "NativeBridge.h"
#include <intrin.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

#pragma intrinsic(_ReturnAddress)

namespace BlendModePreviewModule {
namespace {

struct NativeWeak {
    void* object = nullptr;
    void* control = nullptr;
};

template <class T>
struct NativeVector {
    T* first = nullptr;
    T* last = nullptr;
    T* end = nullptr;
};
static_assert(sizeof(NativeVector<int32_t>) == 24, "MSVC x64 vector layout");
static_assert(sizeof(NativeVector<NativeShared>) == 24, "MSVC x64 shared_ptr vector layout");

using ShowPopupMenuFn             = void (*)(void*, int);
using OnPopupWinEventFn           = uintptr_t (*)(void*, void*);
using ListBoxEventFn              = void (*)(void*, void*);
using LayerGetCompositeModeFn     = int32_t (*)(void*);
using LayerIsThroughModeFn        = int (*)(void*);
using SetActiveLayersCompModeFn   = int (*)(NativeShared*, int32_t, void*);
using LayerOrderCtrlOnDocEvFn     = uintptr_t (*)(void*, void*, void*, void*);

using GetPopupListBoxFn           = NativeShared* (*)(void*, NativeShared*, int);
using GetAvailableModesFn         = void (*)(void*, NativeVector<int32_t>*);
using GetSelectedLayersFn         = void (*)(void*, int32_t, int32_t, NativeVector<NativeShared>*);
using PwStlFreeFn                 = void (*)(void*);
using LayerIsFolderFn             = int (*)(void*);
using CheckThroughCondFn          = int (*)(NativeShared*);
using InvFolderTreeFn             = void* (*)(void*, void*, NativeShared*, int);
using RebuildRenderTreeFn         = void (*)(void*);
using InvRenderCacheFn            = void* (*)(void*, void*, NativeShared*, int);
using NotifyPackFn                = void (*)(void*, uint32_t, NativeShared*, int, NativeShared*);
using DocDispatchFn               = void (*)(void*, void*);
using GetAtomIdFn                 = uint32_t (*)(void*);
using EventInitFn                 = void (*)(void*);
using EventDestroyFn              = void (*)(void*);

unsigned char* gHost = nullptr;
CspProfileV2::BlendModePreviewBinding gBinding{};

std::atomic<bool> gSupported{false};
std::atomic<bool> gHooksInstalled{false};
std::atomic<bool> gRequested{true};
std::atomic<bool> gActive{false};
std::atomic<bool> gShuttingDown{false};
std::atomic<DWORD> gUiThreadId{0};
std::atomic<uint32_t> gAtomRenderInvalidate{0};
std::atomic<uint32_t> gDiagLoggedMask{0};

inline bool ClaimDiagOnce(uint32_t bit) noexcept {
    const uint32_t mask = 1u << bit;
    if ((gDiagLoggedMask.load(std::memory_order_relaxed) & mask) != 0) return false;
    return (gDiagLoggedMask.fetch_or(mask, std::memory_order_relaxed) & mask) == 0;
}

// Trampolines to original host functions
ShowPopupMenuFn           gOrigShowPopupMenu = nullptr;
OnPopupWinEventFn         gOrigOnPopupWinEvent = nullptr;
ListBoxEventFn            gOrigListBoxMouseMove = nullptr;
ListBoxEventFn            gOrigListBoxMouseBtn = nullptr;
ListBoxEventFn            gOrigListBoxKeyDown = nullptr;
LayerGetCompositeModeFn   gOrigLayerGetCompositeMode = nullptr;
LayerIsThroughModeFn      gOrigLayerIsThroughMode = nullptr;
SetActiveLayersCompModeFn gOrigSetActiveLayersCompMode = nullptr;
LayerOrderCtrlOnDocEvFn   gOrigLayerOrderCtrlOnDocEv = nullptr;

// Thread-safe compositor side-table (read concurrently by render worker threads!)
struct ActivePreviewItem {
    const void* layer = nullptr;
    NativeShared layerSp{};
    int32_t previewMode = 0;
};
SRWLOCK gPreviewLock = SRWLOCK_INIT;
std::atomic<bool> gPreviewActive{false};
std::vector<ActivePreviewItem> gPreviewItems;

// Latest active Document weak_ptr captured from URLayerOrderController / SetActiveLayersCompositeMode
SRWLOCK gDocWeakLock = SRWLOCK_INIT;
NativeWeak gLastActiveDocWeak{};

// UI-thread-only active dropdown preview session
struct SessionLayer {
    void* layer = nullptr;
    NativeShared layerSp{};
    int32_t originalMode = 0;
    bool isFolder = false;
};

struct PreviewSession {
    void* popupButton = nullptr;
    void* popupWindow = nullptr;
    void* listBox = nullptr;
    NativeShared docSp{};
    std::vector<SessionLayer> layers;
    std::vector<int32_t> availableModes;
    BlendModePreviewMath::HoverStateMachine sm;
};
std::recursive_mutex gSessionMutex;
PreviewSession gSession;

inline unsigned char* Bytes(void* p) noexcept {
    return static_cast<unsigned char*>(p);
}

inline const unsigned char* Bytes(const void* p) noexcept {
    return static_cast<const unsigned char*>(p);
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

inline NativeWeak MakeWeakFromShared(const NativeShared& sp) noexcept {
    NativeWeak wp{};
    if (!sp.object || !sp.control || !NativeReadable(sp.control, 0x10)) return wp;
    InterlockedIncrement(reinterpret_cast<volatile LONG*>(Bytes(sp.control) + 12));
    wp.object = sp.object;
    wp.control = sp.control;
    return wp;
}

inline void ReleaseWeak(NativeWeak& wp) noexcept {
    void* ctrl = wp.control;
    wp.object = nullptr;
    wp.control = nullptr;
    if (!ctrl || !NativeReadable(ctrl, 0x10)) return;
    auto* weaks = reinterpret_cast<volatile LONG*>(Bytes(ctrl) + 12);
    if (InterlockedDecrement(weaks) == 0) {
        auto** vtbl = *reinterpret_cast<void(***)(void*)>(ctrl);
        if (vtbl && NativeReadable(vtbl, 0x18) && vtbl[2]) vtbl[2](ctrl);
    }
}

inline NativeShared LockWeakRaw(void* obj, void* ctrl) noexcept {
    NativeShared out{};
    if (!obj || !ctrl || !NativeReadable(ctrl, 0x10)) return out;
    auto* uses = reinterpret_cast<volatile LONG*>(Bytes(ctrl) + 8);
    for (;;) {
        const LONG cur = InterlockedCompareExchange(uses, 0, 0);
        if (cur <= 0) return out;
        if (InterlockedCompareExchange(uses, cur + 1, cur) == cur) {
            out.object = obj;
            out.control = ctrl;
            return out;
        }
    }
}

inline NativeShared LockWeakAt(const void* owner, uint16_t offset) noexcept {
    if (!owner || !NativeReadable(Bytes(owner) + offset, 16)) return {};
    void* obj = *reinterpret_cast<void* const*>(Bytes(owner) + offset);
    void* ctrl = *reinterpret_cast<void* const*>(Bytes(owner) + offset + 8);
    return LockWeakRaw(obj, ctrl);
}

inline void UpdateLastActiveDoc(const NativeShared& docSp) noexcept {
    if (!docSp.object || !docSp.control) return;
    NativeWeak next = MakeWeakFromShared(docSp);
    if (!next.control) return;
    NativeWeak old{};
    AcquireSRWLockExclusive(&gDocWeakLock);
    old = gLastActiveDocWeak;
    gLastActiveDocWeak = next;
    ReleaseSRWLockExclusive(&gDocWeakLock);
    ReleaseWeak(old);
}

inline NativeShared LockLastActiveDoc() noexcept {
    NativeWeak snap{};
    AcquireSRWLockShared(&gDocWeakLock);
    if (gLastActiveDocWeak.object && gLastActiveDocWeak.control &&
        NativeReadable(gLastActiveDocWeak.control, 0x10)) {
        InterlockedIncrement(reinterpret_cast<volatile LONG*>(Bytes(gLastActiveDocWeak.control) + 12));
        snap = gLastActiveDocWeak;
    }
    ReleaseSRWLockShared(&gDocWeakLock);
    NativeShared locked = LockWeakRaw(snap.object, snap.control);
    ReleaseWeak(snap);
    return locked;
}

inline void ClearLastActiveDoc() noexcept {
    NativeWeak old{};
    AcquireSRWLockExclusive(&gDocWeakLock);
    old = gLastActiveDocWeak;
    gLastActiveDocWeak = {};
    ReleaseSRWLockExclusive(&gDocWeakLock);
    ReleaseWeak(old);
}

inline bool IsOnHostUiThread() noexcept {
    const DWORD tid = GetCurrentThreadId();
    const DWORD known = gUiThreadId.load(std::memory_order_acquire);
    if (known != 0) return tid == known;
    const DWORD selfPid = GetCurrentProcessId();
    HWND mainHwnd = nullptr;
    if (gHost && gBinding.present && gBinding.rvaNativeWindowHandleGlobal &&
        NativeReadable(gHost + gBinding.rvaNativeWindowHandleGlobal, sizeof(HWND))) {
        mainHwnd = *reinterpret_cast<HWND*>(gHost + gBinding.rvaNativeWindowHandleGlobal);
    }
    if (mainHwnd && IsWindow(mainHwnd)) {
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

inline uint32_t EnsureRenderInvalidateAtom() noexcept {
    uint32_t id = gAtomRenderInvalidate.load(std::memory_order_acquire);
    if (id != 0) return id;
    if (!gHost || !gBinding.present) return 0;
    id = RawFn<GetAtomIdFn>(gBinding.rvaGetAtomId)(gHost + gBinding.rvaAtomLayerRenderInvalidate);
    if (id != 0) gAtomRenderInvalidate.store(id, std::memory_order_release);
    return id;
}

inline void PublishPreviewMode(const std::vector<SessionLayer>& layers, int32_t previewMode) noexcept {
    std::vector<ActivePreviewItem> next;
    next.reserve(layers.size());
    for (const auto& sl : layers) {
        if (!sl.layer || !sl.layerSp.object) continue;
        ActivePreviewItem item{};
        item.layer = sl.layer;
        item.layerSp = RetainNative(sl.layerSp);
        item.previewMode = previewMode;
        next.push_back(item);
    }

    std::vector<ActivePreviewItem> old;
    AcquireSRWLockExclusive(&gPreviewLock);
    old.swap(gPreviewItems);
    gPreviewItems.swap(next);
    gPreviewActive.store(!gPreviewItems.empty(), std::memory_order_release);
    ReleaseSRWLockExclusive(&gPreviewLock);

    for (auto& o : old) {
        ReleaseNative(o.layerSp);
    }
}

inline void ClearPublishedPreview() noexcept {
    std::vector<ActivePreviewItem> old;
    AcquireSRWLockExclusive(&gPreviewLock);
    old.swap(gPreviewItems);
    gPreviewActive.store(false, std::memory_order_release);
    ReleaseSRWLockExclusive(&gPreviewLock);

    for (auto& o : old) {
        ReleaseNative(o.layerSp);
    }
}

// Mirrors CSP 5.2.0's 0x5d3bb0 + 0x610eb0..0x610f57 canvas invalidation & redraw pipeline
// without creating any Undo transaction or mutating Layer::compositeMode (+0x1a4).
void InvalidateAndRedrawLayers(
    const NativeShared& docSp,
    const std::vector<SessionLayer>& layers,
    int32_t oldEffectiveMode, // -1 means each layer's originalMode was in effect
    int32_t newEffectiveMode  // -1 means reverting to each layer's originalMode
) noexcept {
    if (!gHost || !gBinding.present || !docSp.object || layers.empty()) return;
    const uint32_t atomId = EnsureRenderInvalidateAtom();
    if (!atomId) return;

    auto invFolderTree     = RawFn<InvFolderTreeFn>(gBinding.rvaInvFolderTree);
    auto rebuildRenderTree = RawFn<RebuildRenderTreeFn>(gBinding.rvaRebuildRenderTree);
    auto invRenderCache    = RawFn<InvRenderCacheFn>(gBinding.rvaInvRenderCache);
    auto eventInit         = RawFn<EventInitFn>(gBinding.rvaEventInit);
    auto eventDestroy      = RawFn<EventDestroyFn>(gBinding.rvaEventDestroy);
    auto notifyPack        = RawFn<NotifyPackFn>(gBinding.rvaNotifyPack);
    auto docDispatch       = RawFn<DocDispatchFn>(gBinding.rvaDocDispatch);

    std::vector<const SessionLayer*> changed;
    changed.reserve(layers.size());

    for (const auto& sl : layers) {
        if (!sl.layer || !sl.layerSp.object) continue;
        const int32_t prevMode = (oldEffectiveMode >= 0) ? oldEffectiveMode : sl.originalMode;
        const int32_t nextMode = (newEffectiveMode >= 0) ? newEffectiveMode : sl.originalMode;
        if (prevMode == nextMode) continue;

        if (BlendModePreviewMath::NeedsFolderTreeRebuild(sl.isFolder, prevMode, nextMode, gBinding.modeThrough)) {
            alignas(16) unsigned char rectOut[32]{};
            NativeShared emptySp{};
            invFolderTree(sl.layer, rectOut, &emptySp, 1);
            rebuildRenderTree(docSp.object);
        }

        alignas(16) unsigned char rectOut[32]{};
        NativeShared layerCopy = RetainNative(sl.layerSp);
        invRenderCache(sl.layer, rectOut, &layerCopy, 1);
        changed.push_back(&sl);
    }

    for (const SessionLayer* sl : changed) {
        alignas(16) unsigned char evBuf[128]{};
        eventInit(evBuf);
        NativeShared docCopy = RetainNative(docSp);
        NativeShared layerCopy = RetainNative(sl->layerSp);
        notifyPack(evBuf, atomId, &docCopy, 0, &layerCopy);
        docDispatch(docSp.object, evBuf);
        eventDestroy(evBuf);
    }
}

void ReleaseSessionResources(PreviewSession& s) noexcept {
    s.popupButton = nullptr;
    s.popupWindow = nullptr;
    s.listBox = nullptr;
    for (auto& sl : s.layers) {
        ReleaseNative(sl.layerSp);
    }
    s.layers.clear();
    s.availableModes.clear();
    ReleaseNative(s.docSp);
}

void CancelActiveSession(bool restoreCanvas) noexcept {
    std::lock_guard<std::recursive_mutex> lock(gSessionMutex);
    int32_t prevMode = -1;
    const bool needRedraw = gSession.sm.OnPopupClosed(&prevMode);
    ClearPublishedPreview();
    if (restoreCanvas && needRedraw && gSession.docSp.object && !gSession.layers.empty() && IsOnHostUiThread()) {
        InvalidateAndRedrawLayers(gSession.docSp, gSession.layers, prevMode, -1);
    }
    ReleaseSessionResources(gSession);
}

// PWPopupButton::ShowPopupMenu wraps the dropdown PWListBox inside a PWScrollView
// (PWScrollView -> clip viewport -> PWListBox), so getPopupListBox(popupWin, &sp, 1)
// returns the outer PWScrollView rather than PWListBox directly. Walk PWView's
// standard child list (+0x38 head, +0x40 count) to locate the inner PWListBox.
void* FindListBoxInViewSubtree(void* view, uintptr_t expectedVt) noexcept {
    return BlendModePreviewMath::FindViewByVtable(
        view, expectedVt, [](const void* p, size_t n) noexcept { return NativeReadable(p, n); });
}

bool IsLayerCompositePopupButton(void* btn, void*& layerPaletteOut) noexcept {
    layerPaletteOut = nullptr;
    if (!btn || !gHost || !gBinding.present) return false;
    const uintptr_t expectedVt = reinterpret_cast<uintptr_t>(gHost + gBinding.rvaVtURLayerOrderPropertyView);
    void* cur = btn;
    for (int hop = 0; hop < 4; ++hop) {
        if (!cur || !NativeReadable(Bytes(cur) + gBinding.offPwViewParentPx, sizeof(void*))) return false;
        void* parent = *reinterpret_cast<void**>(Bytes(cur) + gBinding.offPwViewParentPx);
        if (!parent || parent == cur || !NativeReadable(parent, sizeof(void*))) return false;
        if (*reinterpret_cast<const uintptr_t*>(parent) == expectedVt) {
            if (!NativeReadable(parent, static_cast<size_t>(gBinding.offLpActiveLayerWeak) + 16)) return false;
            void* compositePopup = *reinterpret_cast<void**>(Bytes(parent) + gBinding.offLpCompositePopup);
            if (compositePopup != btn) return false;
            layerPaletteOut = parent;
            return true;
        }
        cur = parent;
    }
    return false;
}

bool IsLayerEditableForCompositeMode(void* layer) noexcept {
    if (!layer || !NativeReadable(layer, sizeof(void*))) return false;
    auto** vt = *reinterpret_cast<void***>(layer);
    if (!vt || !NativeReadable(vt, 0x30) || !vt[5]) return false;
    // Matches 5.1.5 0x628330 (`call qword ptr [rax + 0x28]; test eax, eax; jne skip`).
    return reinterpret_cast<int(*)(void*)>(vt[5])(layer) == 0;
}

void HandleHoverIndexUpdate(void* lb, int32_t idx) noexcept {
    std::lock_guard<std::recursive_mutex> lock(gSessionMutex);
    if (!gSession.sm.SessionOpen() || gSession.listBox != lb) return;
    if (!gActive.load(std::memory_order_acquire) || !nativeCallbacksActive.load(std::memory_order_acquire)) {
        CancelActiveSession(true);
        return;
    }

    const auto decision = gSession.sm.OnHoverIndex(
        idx, gSession.availableModes.data(), gSession.availableModes.size());
    if (decision.action == BlendModePreviewMath::HoverAction::ApplyPreview) {
        PublishPreviewMode(gSession.layers, decision.targetMode);
        InvalidateAndRedrawLayers(
            gSession.docSp, gSession.layers,
            decision.previousEffectiveMode, decision.targetMode);
        if (ClaimDiagOnce(6)) {
            char line[160];
            sprintf_s(line, "BlendModePreview: hover preview applied (idx=%d, mode=%d, layers=%zu).",
                      idx, decision.targetMode, gSession.layers.size());
            CspIdleLog(line);
        }
    } else if (decision.action == BlendModePreviewMath::HoverAction::RestoreOriginal) {
        ClearPublishedPreview();
        InvalidateAndRedrawLayers(
            gSession.docSp, gSession.layers,
            decision.previousEffectiveMode, -1);
    }
}

// ============================================================================
// Engine Render-Read Hooks (Non-Destructive Side-Table, 1:1 Mirror of 5.2.0)
// ============================================================================
int32_t HookLayerGetCompositeMode(void* layer) {
    if (!gPreviewActive.load(std::memory_order_acquire) || !layer) {
        return gOrigLayerGetCompositeMode(layer);
    }
    const uintptr_t retAddr = reinterpret_cast<uintptr_t>(_ReturnAddress());
    if (!BlendModePreviewMath::IsCompositorReturnAddress(
            retAddr,
            reinterpret_cast<uintptr_t>(gHost),
            gBinding.compositorReturnPcs.data(),
            gBinding.compositorReturnPcs.size())) {
        return gOrigLayerGetCompositeMode(layer);
    }

    int32_t previewMode = 0;
    bool found = false;
    AcquireSRWLockShared(&gPreviewLock);
    for (const auto& item : gPreviewItems) {
        if (item.layer == layer) {
            previewMode = item.previewMode;
            found = true;
            break;
        }
    }
    ReleaseSRWLockShared(&gPreviewLock);
    if (found) {
        if (ClaimDiagOnce(7)) {
            char line[160];
            sprintf_s(line, "BlendModePreview: compositor override hit (ret=+0x%x, mode=%d).",
                      static_cast<uint32_t>(retAddr - reinterpret_cast<uintptr_t>(gHost)), previewMode);
            CspIdleLog(line);
        }
        return previewMode;
    }
    return gOrigLayerGetCompositeMode(layer);
}

int HookLayerIsThroughMode(void* layer) {
    if (!gPreviewActive.load(std::memory_order_acquire) || !layer) {
        return gOrigLayerIsThroughMode(layer);
    }

    int32_t previewMode = 0;
    NativeShared spCopy{};
    bool found = false;
    AcquireSRWLockShared(&gPreviewLock);
    for (const auto& item : gPreviewItems) {
        if (item.layer == layer) {
            previewMode = item.previewMode;
            if (previewMode == gBinding.modeThrough) {
                spCopy = RetainNative(item.layerSp);
            }
            found = true;
            break;
        }
    }
    ReleaseSRWLockShared(&gPreviewLock);

    if (!found) return gOrigLayerIsThroughMode(layer);
    if (previewMode != gBinding.modeThrough) return 0;
    if (!spCopy.object) return 0;

    // Exact 5.1.5 0x22a1260 / 5.2.0 0x233b710 semantics without touching [layer + 0x1a4].
    auto checkA = RawFn<CheckThroughCondFn>(gBinding.rvaCheckThroughA);
    auto checkB = RawFn<CheckThroughCondFn>(gBinding.rvaCheckThroughB);
    NativeShared spA = RetainNative(spCopy);
    if (checkA(&spA) != 0) {
        ReleaseNative(spCopy);
        return 0;
    }
    return (checkB(&spCopy) == 0) ? 1 : 0;
}

// ============================================================================
// UI & Document Lifecycle Hooks
// ============================================================================
uintptr_t HookLayerOrderCtrlOnDocEv(void* ctrl, void* a2, void* a3, void* a4) {
    const uintptr_t rv = gOrigLayerOrderCtrlOnDocEv(ctrl, a2, a3, a4);
    if (ctrl && !gShuttingDown.load(std::memory_order_acquire) &&
        nativeCallbacksActive.load(std::memory_order_acquire)) {
        NativeShared docSp = LockWeakAt(ctrl, gBinding.offLocActiveDocWeak);
        if (docSp.object) {
            UpdateLastActiveDoc(docSp);
            ReleaseNative(docSp);
        }
    }
    return rv;
}

void HookShowPopupMenu(void* btn, int flag) {
    if (gSession.sm.SessionOpen()) {
        CancelActiveSession(true);
    }

    gOrigShowPopupMenu(btn, flag);

    if (!gActive.load(std::memory_order_acquire) ||
        gShuttingDown.load(std::memory_order_acquire) ||
        !nativeCallbacksActive.load(std::memory_order_acquire) ||
        !IsOnHostUiThread()) {
        return;
    }

    void* layerPalette = nullptr;
    if (!IsLayerCompositePopupButton(btn, layerPalette)) return;

    if (!NativeReadable(Bytes(btn) + gBinding.offPbPopupWin, sizeof(void*))) return;
    void* popupWin = *reinterpret_cast<void**>(Bytes(btn) + gBinding.offPbPopupWin);
    if (!popupWin) return;

    NativeShared lbSp{};
    RawFn<GetPopupListBoxFn>(gBinding.rvaGetPopupListBox)(popupWin, &lbSp, 1);
    void* rootView = lbSp.object;
    const uintptr_t expectedLbVt = reinterpret_cast<uintptr_t>(gHost + gBinding.rvaVtPWListBox);
    void* listBox = FindListBoxInViewSubtree(rootView, expectedLbVt);
    const bool wrappedInScrollView = (listBox != nullptr && listBox != rootView);
    if (!listBox && ClaimDiagOnce(1)) {
        uintptr_t rootVtDelta = 0;
        if (rootView && NativeReadable(rootView, sizeof(void*))) {
            const uintptr_t vt = *reinterpret_cast<const uintptr_t*>(rootView);
            if (vt >= reinterpret_cast<uintptr_t>(gHost)) rootVtDelta = vt - reinterpret_cast<uintptr_t>(gHost);
        }
        char line[192];
        sprintf_s(line, "BlendModePreview: popup PWListBox not found in subtree (root=%p, rootVt=+0x%llx, expectedVt=+0x%x).",
                  rootView, static_cast<unsigned long long>(rootVtDelta), gBinding.rvaVtPWListBox);
        CspIdleLog(line);
    }
    ReleaseNative(lbSp);
    if (!listBox) return;

    NativeShared activeLayerSp = LockWeakAt(layerPalette, gBinding.offLpActiveLayerWeak);
    if (!activeLayerSp.object) {
        if (ClaimDiagOnce(2)) CspIdleLog("BlendModePreview: activeLayerWeak empty on dropdown open.");
        return;
    }

    NativeShared docSp = LockLastActiveDoc();
    if (!docSp.object) {
        if (ClaimDiagOnce(3)) CspIdleLog("BlendModePreview: active document weak_ptr empty on dropdown open.");
        ReleaseNative(activeLayerSp);
        return;
    }

    // Query dropdown's exact index -> blend-mode enum mapping from activeLayer
    NativeVector<int32_t> rawModes{};
    RawFn<GetAvailableModesFn>(gBinding.rvaGetAvailableModes)(activeLayerSp.object, &rawModes);
    std::vector<int32_t> modes;
    if (rawModes.first && rawModes.last > rawModes.first) {
        const size_t n = static_cast<size_t>(rawModes.last - rawModes.first);
        if (n <= 128) modes.assign(rawModes.first, rawModes.last);
    }
    if (rawModes.first) RawFn<PwStlFreeFn>(gBinding.rvaPwStlFree)(rawModes.first);

    if (modes.empty()) {
        if (ClaimDiagOnce(4)) CspIdleLog("BlendModePreview: getAvailableModes returned empty vector.");
        ReleaseNative(activeLayerSp);
        ReleaseNative(docSp);
        return;
    }

    // Query all currently selected layers on active document (supports multi-select!)
    NativeVector<NativeShared> rawLayers{};
    RawFn<GetSelectedLayersFn>(gBinding.rvaGetSelectedLayers)(docSp.object, 0, 1, &rawLayers);
    std::vector<SessionLayer> layers;
    bool containsActiveLayer = false;
    auto isFolderFn = RawFn<LayerIsFolderFn>(gBinding.rvaLayerIsFolder);
    if (rawLayers.first && rawLayers.last > rawLayers.first) {
        const size_t count = static_cast<size_t>(rawLayers.last - rawLayers.first);
        layers.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            NativeShared& item = rawLayers.first[i];
            if (item.object == activeLayerSp.object) containsActiveLayer = true;
            if (item.object && IsLayerEditableForCompositeMode(item.object)) {
                SessionLayer sl{};
                sl.layer = item.object;
                sl.layerSp = RetainNative(item);
                sl.originalMode = gOrigLayerGetCompositeMode(item.object);
                sl.isFolder = (isFolderFn(item.object) != 0);
                layers.push_back(sl);
            }
            ReleaseNative(item);
        }
    }
    if (rawLayers.first) RawFn<PwStlFreeFn>(gBinding.rvaPwStlFree)(rawLayers.first);

    if (!containsActiveLayer || layers.empty()) {
        // Avoid mismatching documents if activeLayer does not belong to docSp.
        if (ClaimDiagOnce(5)) {
            char line[160];
            sprintf_s(line, "BlendModePreview: selected layers mismatch (containsActive=%d, editable=%zu).",
                      containsActiveLayer ? 1 : 0, layers.size());
            CspIdleLog(line);
        }
        for (auto& sl : layers) ReleaseNative(sl.layerSp);
        ReleaseNative(activeLayerSp);
        ReleaseNative(docSp);
        return;
    }
    ReleaseNative(activeLayerSp);

    std::lock_guard<std::recursive_mutex> lock(gSessionMutex);
    ReleaseSessionResources(gSession);
    gSession.popupButton = btn;
    gSession.popupWindow = popupWin;
    gSession.listBox = listBox;
    gSession.docSp = docSp; // ownership transferred
    gSession.layers = std::move(layers);
    gSession.availableModes = std::move(modes);
    gSession.sm.BeginSession();
    if (ClaimDiagOnce(0)) {
        char line[192];
        sprintf_s(line, "BlendModePreview: session opened (layers=%zu, modes=%zu, scrollWrapped=%d).",
                  gSession.layers.size(), gSession.availableModes.size(), wrappedInScrollView ? 1 : 0);
        CspIdleLog(line);
    }
}

void HookListBoxMouseMove(void* lb, void* ev) {
    gOrigListBoxMouseMove(lb, ev);
    if (!lb || !gSession.sm.SessionOpen() || gSession.listBox != lb || !IsOnHostUiThread()) return;
    if (!NativeReadable(Bytes(lb) + gBinding.offLbHoverIndex, sizeof(int32_t))) return;
    const int32_t hoverIdx = *reinterpret_cast<const int32_t*>(Bytes(lb) + gBinding.offLbHoverIndex);
    HandleHoverIndexUpdate(lb, hoverIdx);
}

void HookListBoxMouseBtn(void* lb, void* ev) {
    gOrigListBoxMouseBtn(lb, ev);
    if (!lb || !gSession.sm.SessionOpen() || gSession.listBox != lb || !IsOnHostUiThread()) return;
    if (!NativeReadable(Bytes(lb) + gBinding.offLbHoverIndex, sizeof(int32_t))) return;
    const int32_t hoverIdx = *reinterpret_cast<const int32_t*>(Bytes(lb) + gBinding.offLbHoverIndex);
    if (hoverIdx >= 0) {
        HandleHoverIndexUpdate(lb, hoverIdx);
    }
}

void HookListBoxKeyDown(void* lb, void* ev) {
    gOrigListBoxKeyDown(lb, ev);
    if (!lb || !gSession.sm.SessionOpen() || gSession.listBox != lb || !IsOnHostUiThread()) return;
    if (!NativeReadable(Bytes(lb) + gBinding.offLbSelectedIndex, sizeof(int32_t))) return;
    const int32_t selIdx = *reinterpret_cast<const int32_t*>(Bytes(lb) + gBinding.offLbSelectedIndex);
    if (selIdx >= 0) {
        HandleHoverIndexUpdate(lb, selIdx);
    }
}

int HookSetActiveLayersCompositeMode(NativeShared* docSp, int32_t targetMode, void* undoTitle) {
    if (docSp && docSp->object && !gShuttingDown.load(std::memory_order_acquire)) {
        UpdateLastActiveDoc(*docSp);
    }

    int32_t prevPreviewMode = -1;
    bool hadPreview = false;
    NativeShared snapDoc{};
    std::vector<SessionLayer> snapLayers;

    {
        std::lock_guard<std::recursive_mutex> lock(gSessionMutex);
        if (gSession.sm.SessionOpen()) {
            hadPreview = gSession.sm.OnNativeCommitBegin(&prevPreviewMode);
            ClearPublishedPreview();
            if (hadPreview && gSession.docSp.object) {
                snapDoc = RetainNative(gSession.docSp);
                snapLayers.reserve(gSession.layers.size());
                for (const auto& sl : gSession.layers) {
                    SessionLayer copy{};
                    copy.layer = sl.layer;
                    copy.layerSp = RetainNative(sl.layerSp);
                    copy.originalMode = sl.originalMode;
                    copy.isFolder = sl.isFolder;
                    snapLayers.push_back(copy);
                }
            }
        }
    }

    // Native commit runs with real Layer+0x1a4 untouched: creates exactly 1 clean Undo
    // record (or 0 if user clicked their original mode!).
    const int result = gOrigSetActiveLayersCompMode(docSp, targetMode, undoTitle);

    // If any layer stayed at its originalMode (e.g., user hovered Multiply then clicked
    // back on Normal), native commit skipped it without redrawing — refresh it now!
    if (hadPreview && prevPreviewMode >= 0 && snapDoc.object && !snapLayers.empty()) {
        std::vector<SessionLayer> untouched;
        for (const auto& sl : snapLayers) {
            const int32_t liveRealMode = gOrigLayerGetCompositeMode(sl.layer);
            if (liveRealMode == sl.originalMode && liveRealMode != prevPreviewMode) {
                untouched.push_back(sl);
            }
        }
        if (!untouched.empty()) {
            InvalidateAndRedrawLayers(snapDoc, untouched, prevPreviewMode, -1);
        }
    }

    for (auto& sl : snapLayers) ReleaseNative(sl.layerSp);
    ReleaseNative(snapDoc);
    return result;
}

uintptr_t HookOnPopupWinEvent(void* btn, void* ev) {
    const uintptr_t rv = gOrigOnPopupWinEvent(btn, ev);
    if (!btn || !gSession.sm.SessionOpen() || gSession.popupButton != btn) return rv;
    if (!NativeReadable(Bytes(btn) + gBinding.offPbPopupWin, sizeof(void*))) {
        CancelActiveSession(true);
        return rv;
    }
    void* popupWin = *reinterpret_cast<void**>(Bytes(btn) + gBinding.offPbPopupWin);
    if (!popupWin) {
        CancelActiveSession(true);
    }
    return rv;
}

} // namespace

void Prepare(const wchar_t* ini, bool supported) noexcept {
    gSupported.store(supported, std::memory_order_release);
    const bool req = (!ini || !*ini) ? true : (GetPrivateProfileIntW(L"BlendModePreview", L"Enabled", 1, ini) != 0);
    gRequested.store(req, std::memory_order_release);
    gActive.store(supported && gHooksInstalled.load(std::memory_order_acquire) && req, std::memory_order_release);
}

bool InitializeHooks(void* base, const CspProfileV2::BlendModePreviewBinding* binding) noexcept {
    if (gHooksInstalled.load(std::memory_order_acquire)) return true;
    if (!base || !binding || !binding->present) return false;

    gHost = static_cast<unsigned char*>(base);
    gBinding = *binding;
    gShuttingDown.store(false, std::memory_order_release);
    gAtomRenderInvalidate.store(0, std::memory_order_release);
    gDiagLoggedMask.store(0, std::memory_order_relaxed);

    const auto baseAddr = reinterpret_cast<uintptr_t>(base);
    uint8_t pShow[32]{}, pWinEv[32]{}, pMove[32]{}, pBtn[32]{}, pKey[32]{};
    uint8_t pGetMode[32]{}, pIsThrough[32]{}, pSetMode[32]{}, pDocEv[32]{};

    auto checkHookGuard = [&](const CspProfileV2::GuardSpec& g, uint8_t* out, const char* name) -> bool {
        if (CspProfileV2::VerifyGuardAndRead(baseAddr, g, CspProfileV2::DefaultProcessMemReader, out) !=
            CspProfileV2::ModuleStatus::Ready) {
            char line[192];
            sprintf_s(line, "BlendModePreview: hook guard mismatch at %s (0x%x); skipped.", name, g.rva);
            CspIdleLog(line);
            return false;
        }
        return true;
    };

    if (!checkHookGuard(gBinding.guardShowPopupMenu, pShow, "showPopupMenu") ||
        !checkHookGuard(gBinding.guardOnPopupWinEvent, pWinEv, "onPopupWinEvent") ||
        !checkHookGuard(gBinding.guardListBoxMouseMove, pMove, "listBoxMouseMove") ||
        !checkHookGuard(gBinding.guardListBoxMouseBtn, pBtn, "listBoxMouseBtn") ||
        !checkHookGuard(gBinding.guardListBoxKeyDown, pKey, "listBoxKeyDown") ||
        !checkHookGuard(gBinding.guardLayerGetCompositeMode, pGetMode, "layerGetCompositeMode") ||
        !checkHookGuard(gBinding.guardLayerIsThroughMode, pIsThrough, "layerIsThroughMode") ||
        !checkHookGuard(gBinding.guardSetActiveLayersCompositeMode, pSetMode, "setActiveLayersCompositeMode") ||
        !checkHookGuard(gBinding.guardLayerOrderCtrlOnDocEv, pDocEv, "layerOrderCtrlOnDocEv")) {
        gBinding = {};
        return false;
    }

    if (!gBinding.helperGuards.empty() &&
        CspProfileV2::VerifyGuards(baseAddr, gBinding.helperGuards, CspProfileV2::DefaultProcessMemReader) !=
            CspProfileV2::ModuleStatus::Ready) {
        CspIdleLog("BlendModePreview: helper guard mismatch; skipped.");
        gBinding = {};
        return false;
    }
    if (!gBinding.dataRefGuards.empty() &&
        CspProfileV2::VerifyGuards(baseAddr, gBinding.dataRefGuards, CspProfileV2::DefaultProcessMemReader) !=
            CspProfileV2::ModuleStatus::Ready) {
        CspIdleLog("BlendModePreview: DataRef guard mismatch; skipped.");
        gBinding = {};
        return false;
    }

    if (!InstallNativeHook(gHost + gBinding.rvaShowPopupMenu, reinterpret_cast<void*>(&HookShowPopupMenu), pShow, gBinding.guardShowPopupMenu.len, &gOrigShowPopupMenu) ||
        !InstallNativeHook(gHost + gBinding.rvaOnPopupWinEvent, reinterpret_cast<void*>(&HookOnPopupWinEvent), pWinEv, gBinding.guardOnPopupWinEvent.len, &gOrigOnPopupWinEvent) ||
        !InstallNativeHook(gHost + gBinding.rvaListBoxMouseMove, reinterpret_cast<void*>(&HookListBoxMouseMove), pMove, gBinding.guardListBoxMouseMove.len, &gOrigListBoxMouseMove) ||
        !InstallNativeHook(gHost + gBinding.rvaListBoxMouseBtn, reinterpret_cast<void*>(&HookListBoxMouseBtn), pBtn, gBinding.guardListBoxMouseBtn.len, &gOrigListBoxMouseBtn) ||
        !InstallNativeHook(gHost + gBinding.rvaListBoxKeyDown, reinterpret_cast<void*>(&HookListBoxKeyDown), pKey, gBinding.guardListBoxKeyDown.len, &gOrigListBoxKeyDown) ||
        !InstallNativeHook(gHost + gBinding.rvaLayerGetCompositeMode, reinterpret_cast<void*>(&HookLayerGetCompositeMode), pGetMode, gBinding.guardLayerGetCompositeMode.len, &gOrigLayerGetCompositeMode) ||
        !InstallNativeHook(gHost + gBinding.rvaLayerIsThroughMode, reinterpret_cast<void*>(&HookLayerIsThroughMode), pIsThrough, gBinding.guardLayerIsThroughMode.len, &gOrigLayerIsThroughMode) ||
        !InstallNativeHook(gHost + gBinding.rvaSetActiveLayersCompositeMode, reinterpret_cast<void*>(&HookSetActiveLayersCompositeMode), pSetMode, gBinding.guardSetActiveLayersCompositeMode.len, &gOrigSetActiveLayersCompMode) ||
        !InstallNativeHook(gHost + gBinding.rvaLayerOrderCtrlOnDocEv, reinterpret_cast<void*>(&HookLayerOrderCtrlOnDocEv), pDocEv, gBinding.guardLayerOrderCtrlOnDocEv.len, &gOrigLayerOrderCtrlOnDocEv)) {
        CspIdleLog("BlendModePreview: failed to install one or more native hooks.");
        gBinding = {};
        return false;
    }

    gSupported.store(true, std::memory_order_release);
    gHooksInstalled.store(true, std::memory_order_release);
    gActive.store(gRequested.load(std::memory_order_acquire), std::memory_order_release);

    char line[224];
    sprintf_s(line, "BlendModePreview: active via Profile v2 (9 hooks, %zu compositor return PCs, enabled=%d, non-destructive side-table).",
              gBinding.compositorReturnPcs.size(), gActive.load(std::memory_order_acquire) ? 1 : 0);
    CspIdleLog(line);
    return true;
}

bool InitializeHooks(void*) noexcept {
    // Strictly Profile v2 driven (zero hardcoded 5.1.5 RVAs).
    return false;
}

bool Available() noexcept {
    return gSupported.load(std::memory_order_acquire) && gHooksInstalled.load(std::memory_order_acquire);
}

bool Requested() noexcept {
    return gRequested.load(std::memory_order_acquire);
}

bool Active() noexcept {
    return Available() && gActive.load(std::memory_order_acquire);
}

bool SetEnabled(bool enabled) noexcept {
    if (!Available()) return !enabled;
    gActive.store(enabled, std::memory_order_release);
    if (!enabled) {
        CancelActiveSession(true);
    }
    return true;
}

void CommitPreference(bool enabled) noexcept {
    gRequested.store(enabled, std::memory_order_release);
}

void Shutdown() noexcept {
    gShuttingDown.store(true, std::memory_order_release);
    gActive.store(false, std::memory_order_release);
    CancelActiveSession(false);
    ClearLastActiveDoc();
    gHooksInstalled.store(false, std::memory_order_release);
    gSupported.store(false, std::memory_order_release);
    gAtomRenderInvalidate.store(0, std::memory_order_release);
    gDiagLoggedMask.store(0, std::memory_order_relaxed);
    gBinding = {};
}

} // namespace BlendModePreviewModule
