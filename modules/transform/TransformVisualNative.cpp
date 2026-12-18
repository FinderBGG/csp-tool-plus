#include "TransformVisualNative.h"
#include "FreeTransform.h"
#include "ChannelAProfileRuntime.h"
#include <array>
#include <atomic>
#include <cstring>
#include <exception>
#include <intrin.h>
#include <mutex>

namespace TransformVisualNative {
namespace {
bool SupportedHost() noexcept {
    return ChannelAClean::ProfileCache::Instance().HasVerifiedCore() &&
           (ChannelAClean::IsCsp() || ChannelAClean::IsUdm());
}

uintptr_t HostRva(uintptr_t cspRva) noexcept {
    return static_cast<uintptr_t>(
        ChannelAClean::ResolveCanonicalRva(static_cast<uint32_t>(cspRva)));
}

size_t ToolDragOffset() noexcept { return ChannelAClean::IsUdm() ? 0x2fc : 0x314; }
size_t RendererCachesOffset() noexcept { return ChannelAClean::IsUdm() ? 0x1318 : 0x1348; }

using SharedFn = uintptr_t(*)(uintptr_t, uintptr_t);
using Unary = void(*)(uintptr_t);
using CastFn = uintptr_t(*)(uintptr_t);
using ParentFn = int32_t(*)(uintptr_t, uintptr_t, int32_t, int32_t, int32_t, int32_t);
using WorkerFn = int32_t(*)(uintptr_t, uintptr_t, int32_t, int32_t, int32_t);
using IteratorFn = int32_t(*)(uintptr_t, uintptr_t, uintptr_t, int32_t);
using SamplerFn = int32_t(*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, double, uintptr_t, int32_t, int32_t, int32_t, int32_t, int32_t);
using InvalidateFn = void(*)(uintptr_t, uintptr_t, int32_t);
using DownFn = void(*)(uintptr_t, uintptr_t, uintptr_t);
using EndFn = void(*)(uintptr_t, uintptr_t, uintptr_t, int32_t);

DownFn originalDown = nullptr;
EndFn originalEnd = nullptr;
Unary originalDestroy = nullptr;
SharedFn copyShared = nullptr, getContext = nullptr, getRenderer = nullptr, getRoot = nullptr, lockWeakWindow = nullptr;
CastFn consumeCanvasCast = nullptr;
Unary releaseControl = nullptr, refreshView = nullptr, presentView = nullptr;
InvalidateFn invalidateCache = nullptr;
ParentFn originalParent = nullptr;
WorkerFn originalWorker = nullptr;
IteratorFn originalIterator = nullptr;
SamplerFn originalSampler = nullptr;
uintptr_t nativeBase = 0;
bool available = false;
std::atomic<bool> faulted{false};
thread_local MoveScope* currentMove = nullptr;
thread_local CanvasScope* currentCanvas = nullptr;
thread_local unsigned restoreDepth = 0, terminalDepth = 0;

#ifdef CSPPLUS_VISUAL_NATIVE_TEST
uintptr_t testReturnAddress = 0;
#define CSP_VISUAL_RETURN_ADDRESS testReturnAddress
#else
#define CSP_VISUAL_RETURN_ADDRESS reinterpret_cast<uintptr_t>(_ReturnAddress())
#endif

struct AtomicCounters {
    std::atomic<uint64_t> parents{0}, workers{0}, softenedSamplers{0}, reconciliations{0};
    std::atomic<uint64_t> cacheInvalidations{0}, restoreRequests{0}, restoreCompleted{0};
    std::atomic<uint64_t> restorePending{0}, deniedScopes{0}, slotOverflow{0}, errors{0};
    std::atomic<uint64_t> downArmed{0}, gestureStarted{0}, gestureEnded{0}, asyncCanvas{0}, paintFallback{0};
    std::atomic<uint64_t> moveUnarmed{0}, moveInactive{0}, movePending{0}, moveToolRejected{0}, moveOwnerRejected{0};
} counters;

thread_local const char* lastReject = "none";
thread_local uintptr_t lastRejectValue = 0;

bool Reject(const char* reason, uintptr_t value = 0) noexcept {
    lastReject = reason;
    lastRejectValue = value;
    return false;
}

void Fault(const char* reason) noexcept {
    ++counters.errors;
    faulted.store(true);
    TransformVisualPreview::SetEnabled(false);
    TransformVisualPreview::Reset();
    try {
        CspPlus::CspPlusHost::Logf("TransformVisualNative",
            "CSP+ visual preview disabled; restoration remains pending: %s", reason);
    } catch (...) {}
}

void Release(uintptr_t (&pair)[2]) noexcept {
    if (!pair[1]) { pair[0] = 0; return; }
    auto control = pair[1];
    pair[0] = pair[1] = 0;
    try { releaseControl(reinterpret_cast<uintptr_t>(&control)); }
    catch (...) { Fault("native shared-reference cleanup failed"); }
}

struct Shared {
    uintptr_t pair[2]{};
    ~Shared() { Release(pair); }
    uintptr_t Address() { return reinterpret_cast<uintptr_t>(pair); }
};

bool KnownView(uintptr_t view) {
    uintptr_t table = 0; uint32_t active = 0;
    if (!view || !ChannelAClean::SafeRead(view, table)) return Reject("canvas-unreadable");
    if (table != nativeBase + HostRva(0x46046e0)) return Reject("canvas-vtable", table - nativeBase);
    if (!ChannelAClean::SafeReadField(view, 0x1a8, active) || active != 1) return Reject("canvas-inactive", active);
    return true;
}

bool AttachedRoot(uintptr_t view, uintptr_t (&root)[2]) {
    if (!KnownView(view)) return false;
    getRoot(view, reinterpret_cast<uintptr_t>(root));
    uintptr_t table = 0, backend = 0, handle = 0;
    if (!root[0] || !root[1] || !ChannelAClean::SafeRead(root[0], table)) return Reject("root-missing");
    if (table != nativeBase + HostRva(0x4596e20)) return Reject("root-vtable", table - nativeBase);
    uintptr_t weak[2]{}; uint32_t strong = 0;
    if (!ChannelAClean::SafeReadField(root[0], 0x240, weak) || !weak[1] ||
        !ChannelAClean::SafeReadField(weak[1], 8, strong)) {
        return Reject("window-weak-unreadable");
    }
    Shared window;
    lockWeakWindow(root[0] + 0x240, window.Address());
    if (!window.pair[0] || !window.pair[1]) return Reject("window-expired");
    if (!ChannelAClean::SafeReadField(window.pair[0], 0x20, backend) || !backend) return Reject("window-backend-missing");
    if (!ChannelAClean::SafeReadField(backend, 0xd0, handle) || !handle) return Reject("window-handle-missing");
    DWORD pid = 0;
    const auto thread = GetWindowThreadProcessId(reinterpret_cast<HWND>(handle), &pid);
    if (!IsWindow(reinterpret_cast<HWND>(handle))) return Reject("window-invalid");
    if (pid != GetCurrentProcessId()) return Reject("window-process", pid);
    if (thread != GetCurrentThreadId()) return Reject("window-thread", thread);
    return true;
}

bool KeepContextView(uintptr_t context, uintptr_t (&keeper)[2], uintptr_t& view) {
    uintptr_t pair[2]{};
    if (!context || !ChannelAClean::SafeReadField(context, 0x10, pair) || !pair[0] || !pair[1]) {
        return Reject("context-view-missing");
    }
    copyShared(reinterpret_cast<uintptr_t>(keeper), context + 0x10);
    Shared castInput;
    copyShared(castInput.Address(), reinterpret_cast<uintptr_t>(keeper));
    auto input = castInput.pair;
    uintptr_t consumed[2]{input[0], input[1]};
    input[0] = input[1] = 0;
    view = consumeCanvasCast(reinterpret_cast<uintptr_t>(consumed));
    Shared root;
    if (view != keeper[0]) return Reject("canvas-cast-adjusted", view ? 1 : 0);
    return AttachedRoot(view, root.pair);
}

struct DirtyEntry { uintptr_t renderer = 0, view = 0; uint32_t parents = 0; bool dirty = false, displayRestore = false; };
std::array<DirtyEntry, 16> dirtyEntries{};
std::mutex dirtyMutex;
std::atomic<uint32_t> activeOrDirty{0};
constexpr size_t noSlot = 16;

bool SlotActive(const DirtyEntry& entry) noexcept {
    return entry.parents > 0 || entry.dirty || entry.displayRestore;
}

void SyncSlotActive(DirtyEntry& entry, bool wasActive) noexcept {
    const bool nowActive = SlotActive(entry);
    if (!wasActive && nowActive) activeOrDirty.fetch_add(1, std::memory_order_acq_rel);
    else if (wasActive && !nowActive) {
        entry.renderer = 0; entry.view = 0;
        activeOrDirty.fetch_sub(1, std::memory_order_acq_rel);
    }
}

size_t Reserve(uintptr_t renderer, uintptr_t view, bool allowNew) {
    std::lock_guard<std::mutex> lock(dirtyMutex);
    for (size_t i = 0; i < dirtyEntries.size(); ++i) if (dirtyEntries[i].renderer == renderer) {
        auto& entry = dirtyEntries[i];
        const bool wasActive = SlotActive(entry);
        if (view && entry.view != view && !entry.dirty && !entry.displayRestore && !entry.parents) entry.view = view;
        ++entry.parents; SyncSlotActive(entry, wasActive); return i;
    }
    if (!allowNew) return noSlot;
    for (size_t i = 0; i < dirtyEntries.size(); ++i) {
        if (!dirtyEntries[i].parents && !dirtyEntries[i].dirty && !dirtyEntries[i].displayRestore) {
            dirtyEntries[i] = {renderer, view, 1, false, false};
            SyncSlotActive(dirtyEntries[i], false);
            return i;
        }
    }
    ++counters.slotOverflow;
    return noSlot;
}

bool SameView(size_t slot, uintptr_t view) {
    std::lock_guard<std::mutex> lock(dirtyMutex);
    return slot < dirtyEntries.size() && dirtyEntries[slot].view == view;
}

bool AnyDirty() {
    std::lock_guard<std::mutex> lock(dirtyMutex);
    for (const auto& entry : dirtyEntries) if (entry.dirty || entry.displayRestore) return true;
    return false;
}

bool MarkDirty(size_t slot) {
    std::lock_guard<std::mutex> lock(dirtyMutex);
    if (slot >= dirtyEntries.size() || !dirtyEntries[slot].parents) return false;
    const bool wasActive = SlotActive(dirtyEntries[slot]);
    dirtyEntries[slot].dirty = true; dirtyEntries[slot].displayRestore = true;
    SyncSlotActive(dirtyEntries[slot], wasActive);
    return true;
}

bool IsDirty(size_t slot) {
    std::lock_guard<std::mutex> lock(dirtyMutex);
    return slot < dirtyEntries.size() && dirtyEntries[slot].dirty;
}

void FinishSlot(size_t slot, bool modified) noexcept {
    if (slot == noSlot) return;
    try {
        std::lock_guard<std::mutex> lock(dirtyMutex);
        auto& entry = dirtyEntries[slot];
        const bool wasActive = SlotActive(entry);
        entry.dirty |= modified;
        if (entry.parents) --entry.parents;
        SyncSlotActive(entry, wasActive);
    } catch (...) { Fault("renderer identity bookkeeping failed"); }
}

bool DirtyView(uintptr_t view) {
    std::lock_guard<std::mutex> lock(dirtyMutex);
    for (const auto& entry : dirtyEntries) if (entry.view == view && entry.dirty) return true;
    return false;
}

bool NeedsRestore(uintptr_t view) {
    std::lock_guard<std::mutex> lock(dirtyMutex);
    for (const auto& entry : dirtyEntries) if (entry.view == view && (entry.dirty || entry.displayRestore)) return true;
    return false;
}

void ClearDisplayRestore(uintptr_t view) {
    std::lock_guard<std::mutex> lock(dirtyMutex);
    for (auto& entry : dirtyEntries) if (entry.view == view && !entry.dirty) {
        const bool wasActive = SlotActive(entry);
        entry.displayRestore = false;
        SyncSlotActive(entry, wasActive);
    }
}

struct ParentState {
    ParentState* previous = nullptr;
    uintptr_t renderer = 0;
    size_t slot = noSlot;
    bool eligible = false, iteratorSeen = false;
    TransformVisualPreview::RendererScope* policy = nullptr;
};
thread_local ParentState* currentParent = nullptr;

struct Gesture { uintptr_t keeper[2]{}, tool = 0, view = 0; };
thread_local Gesture gesture{};
thread_local uintptr_t armedTool = 0, pendingKeeper[2]{}, pendingView = 0;
thread_local uint64_t gestureEpoch = 0;
thread_local bool pendingRender = false;

void FlushPending() noexcept;
void CloseGesture(bool restore = true, bool flush = true) noexcept;

bool ToolMatches(uintptr_t tool) {
    uintptr_t table = 0, global = 0; uint32_t dragging = 0;
    if (!tool || !ChannelAClean::SafeRead(tool, table)) return Reject("tool-unreadable");
    if (table != nativeBase + HostRva(0x460dba0)) return Reject("tool-vtable", table - nativeBase);
    if (!ChannelAClean::SafeReadField(tool, ToolDragOffset(), dragging) || dragging != 1) return Reject("tool-not-dragging", dragging);
    if (!ChannelAClean::SafeRead(nativeBase + HostRva(0x55d52e8), global) || global != tool) return Reject("tool-global-mismatch");
    return true;
}

bool LeaseMatches(uintptr_t view) {
    if (!gesture.keeper[0] || gesture.view != view || !armedTool || armedTool != gesture.tool ||
        !TransformVisualPreview::IsEnabled() || faulted.load() || restoreDepth) {
        return false;
    }
    uintptr_t global = 0;
    if (ChannelAClean::SafeRead(nativeBase + HostRva(0x55d52e8), global) && global == gesture.tool) return true;
    CloseGesture(true, true);
    return false;
}

struct WorkerState { WorkerState* previous = nullptr; size_t slot = noSlot; bool marked = false; };
thread_local WorkerState* currentWorker = nullptr;

bool InvalidateWholeCache(uintptr_t cache) {
    if (!cache) return true;
    int32_t size[2]{};
    if (!ChannelAClean::SafeReadField(cache, 8, size) || size[0] < 0 || size[1] < 0 ||
        size[0] > 0x10000000 || size[1] > 0x10000000) {
        return false;
    }
    if (!size[0] || !size[1]) return true;
    const int32_t rect[4]{0, 0, size[0], size[1]};
    invalidateCache(cache, reinterpret_cast<uintptr_t>(rect), 1);
    ++counters.cacheInvalidations;
    return true;
}

bool Reconcile(ParentState& parent, uintptr_t borrowedCache) {
    uintptr_t caches[4]{};
    if (!ChannelAClean::SafeReadField(parent.renderer, RendererCachesOffset(), caches) ||
        (borrowedCache != caches[0] && borrowedCache != caches[2])) {
        return false;
    }
    if (!InvalidateWholeCache(caches[0]) ||
        (caches[2] != caches[0] && !InvalidateWholeCache(caches[2]))) {
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(dirtyMutex);
        auto& entry = dirtyEntries[parent.slot];
        const bool wasActive = SlotActive(entry);
        entry.dirty = false;
        SyncSlotActive(entry, wasActive);
    }
    ++counters.reconciliations;
    return true;
}

void RestoreView(uintptr_t view) noexcept {
    if (!available || !view || restoreDepth || terminalDepth || currentParent) return;
    if (std::uncaught_exceptions() > 0) {
        ++counters.restorePending;
        Fault("repaint deferred during native exception unwind");
        return;
    }
    try {
        if (!NeedsRestore(view)) return;
        ++counters.restoreRequests;
        TransformVisualPreview::BlockScope block;
        struct Depth { Depth() { ++restoreDepth; } ~Depth() { --restoreDepth; } } depth;
        Shared root;
        if (!AttachedRoot(view, root.pair)) {
            ++counters.restorePending;
            Fault("restore view detached or closed");
            return;
        }
        refreshView(view);
        presentView(view);
        if (DirtyView(view)) {
            ++counters.restorePending;
            Fault("full cache repaint was not observed");
        } else {
            ClearDisplayRestore(view);
            ++counters.restoreCompleted;
        }
    } catch (...) {
        ++counters.restorePending;
        Fault("native full-view restoration failed");
    }
}

void FlushPending() noexcept {
    if (currentParent || restoreDepth || terminalDepth || !pendingKeeper[0]) return;
    uintptr_t owned[2]{pendingKeeper[0], pendingKeeper[1]};
    const auto view = pendingView;
    bool render = pendingRender;
    if (render && std::uncaught_exceptions() > 0) {
        render = false;
        ++counters.restorePending;
        Fault("gesture restoration deferred during native exception unwind");
    }
    pendingKeeper[0] = pendingKeeper[1] = pendingView = 0;
    pendingRender = false;
    struct PendingCountGuard {
        ~PendingCountGuard() { activeOrDirty.fetch_sub(1, std::memory_order_acq_rel); }
    } pendingGuard;
    if (render) RestoreView(view);
    Release(owned);
}

void CloseGesture(bool restore, bool flush) noexcept {
    ++gestureEpoch;
    armedTool = 0;
    TransformVisualPreview::Reset();
    if (gesture.keeper[0]) {
        if (pendingKeeper[0]) { Fault("overlapping pending gesture ownership"); return; }
        pendingKeeper[0] = gesture.keeper[0];
        pendingKeeper[1] = gesture.keeper[1];
        pendingView = gesture.view;
        pendingRender = restore;
        gesture = {};
        ++counters.gestureEnded;
    } else if (restore && pendingKeeper[0]) {
        pendingRender = true;
    }
    if (flush) FlushPending();
}

struct EndScope {
    TransformVisualPreview::BlockScope block;
    bool finished = false;
    EndScope() { ++terminalDepth; CloseGesture(true, false); }
    void Finish() noexcept { if (!finished) { finished = true; --terminalDepth; FlushPending(); } }
    ~EndScope() {
        if (!finished) {
            --terminalDepth;
            pendingRender = false;
            ++counters.restorePending;
            Fault("native gesture terminal interrupted");
            FlushPending();
        }
    }
};

bool Preflight(uintptr_t base) {
    if (!base || !SupportedHost()) return false;
    const uintptr_t required[] = {
        0x1e1f30, 0x2a91f60, 0x183270, 0x19ce1b0, 0x2a9a670, 0x19cdee0, 0x1f4d40,
        0x2a95810, 0x19ca9b0, 0x264b020, 0x246c9b0, 0x246cda0, 0x264a6c0, 0x3436270,
        0x2d56490, 0x2d53a20, 0x2d526f0, 0x246ca80, 0x246d5df, 0x246d6b6,
        0x46046e0, 0x4596e20, 0x1b5b230, 0x460dba0, 0x55d52e8
    };
    for (const uintptr_t canonical : required) {
        if (HostRva(canonical) == 0) return false;
    }
    uintptr_t target = 0;
    return ChannelAClean::SafeRead(base + HostRva(0x46046e0) + 0x70, target) &&
           target == base + HostRva(0x2a95810) &&
           ChannelAClean::SafeRead(base + HostRva(0x4596e20) + 0x2b0, target) &&
           target == base + HostRva(0x1b5b230);
}
} // namespace

struct NativeCanvasAccess {
    static uintptr_t Renderer() { return currentCanvas ? currentCanvas->renderer_[0] : 0; }
    static uintptr_t View() { return currentCanvas ? currentCanvas->view_ : 0; }
};

namespace {
void HookDown(uintptr_t self, uintptr_t context, uintptr_t handled) {
    EndScope old;
    old.Finish();
    const auto epoch = gestureEpoch;
    try { originalDown(self, context, handled); }
    catch (...) { Fault("native gesture Down interrupted"); CloseGesture(false, true); throw; }
    uint32_t didHandle = 0;
    if (available && TransformVisualPreview::IsEnabled() && !faulted.load() && !pendingKeeper[0] &&
        epoch == gestureEpoch && ChannelAClean::SafeRead(handled, didHandle) && didHandle == 1 && ToolMatches(self)) {
        armedTool = self;
        ++counters.downArmed;
    }
}

void HookEnd(uintptr_t a, uintptr_t b, uintptr_t view, int32_t cancel) {
    FreeTransform::OnHostEnd();
    EndScope end;
    originalEnd(a, b, view, cancel);
    end.Finish();
}

void HookDestroy(uintptr_t self) {
    FreeTransform::OnHostEnd();
    EndScope end;
    originalDestroy(self);
    end.Finish();
}

int32_t HookParent(uintptr_t renderer, uintptr_t rect, int32_t a3, int32_t a4, int32_t a5, int32_t a6) {
    ++counters.parents;
    if (activeOrDirty.load(std::memory_order_acquire) == 0 &&
        !TransformVisualPreview::CanOpenRendererFrame() && !gesture.keeper[0]) {
        return originalParent(renderer, rect, a3, a4, a5, a6);
    }
    std::optional<CanvasScope> paint;
    if (!currentCanvas && LeaseMatches(gesture.view)) {
        paint.emplace(gesture.view, true);
        if (NativeCanvasAccess::Renderer() == renderer && TransformVisualPreview::CanOpenRendererFrame()) {
            ++counters.paintFallback;
        }
    }
    const bool expected = available && !faulted.load() && !restoreDepth &&
        NativeCanvasAccess::Renderer() == renderer && TransformVisualPreview::CanOpenRendererFrame();
    size_t slot = noSlot;
    try { slot = Reserve(renderer, NativeCanvasAccess::View(), expected); }
    catch (...) { Fault("renderer registry failed"); }
    std::optional<TransformVisualPreview::FrameScope> denied;
    if (!expected || slot == noSlot || !SameView(slot, NativeCanvasAccess::View())) denied.emplace(0, false);
    TransformVisualPreview::RendererScope policy(renderer);
    ParentState state{currentParent, renderer, slot, expected && slot != noSlot && policy.IsAllowed(), false, &policy};
    currentParent = &state;
    struct Finish {
        ParentState& s;
        TransformVisualPreview::RendererScope& policy;
        ~Finish() { FinishSlot(s.slot, false); currentParent = s.previous; FlushPending(); }
    } finish{state, policy};
    return originalParent(renderer, rect, a3, a4, a5, a6);
}

int32_t HookWorker(uintptr_t renderer, uintptr_t regions, int32_t index, int32_t quality, int32_t kind) {
    ++counters.workers;
    if (activeOrDirty.load(std::memory_order_acquire) == 0) {
        return originalWorker(renderer, regions, index, quality, kind);
    }
    size_t slot = noSlot;
    try { slot = Reserve(renderer, 0, false); }
    catch (...) { Fault("worker renderer registry failed"); }
    WorkerState state{currentWorker, slot, false};
    currentWorker = &state;
    struct Finish {
        WorkerState& s;
        ~Finish() { FinishSlot(s.slot, false); currentWorker = s.previous; }
    } finish{state};
    TransformVisualPreview::WorkerScope policy(renderer);
    return originalWorker(renderer, regions, index, quality, kind);
}

int32_t HookIterator(uintptr_t cache, uintptr_t iterator, uintptr_t rect, int32_t flag) {
    auto* parent = currentParent;
    if (parent && !parent->iteratorSeen && CSP_VISUAL_RETURN_ADDRESS == nativeBase + HostRva(0x246ca80)) {
        parent->iteratorSeen = true;
        if (parent->slot != noSlot && (!parent->eligible || !parent->policy->IsAllowed())) {
            try { if (IsDirty(parent->slot) && !Reconcile(*parent, cache)) Fault("locked cache reconciliation rejected"); }
            catch (...) { Fault("locked native cache invalidation failed"); }
        }
    }
    return originalIterator(cache, iterator, rect, flag);
}

int32_t HookSampler(uintptr_t dst, uintptr_t rect, uintptr_t offset, uintptr_t src,
    uintptr_t matrix, double scale, uintptr_t style, int32_t mode, int32_t a9, int32_t a10, int32_t a11, int32_t a12) {
    const auto caller = CSP_VISUAL_RETURN_ADDRESS;
    if (available && !faulted.load() && currentWorker && currentWorker->slot != noSlot &&
        (caller == nativeBase + HostRva(0x246d5df) || caller == nativeBase + HostRva(0x246d6b6)) &&
        (a9 == 0 || a9 == 1) && (a12 == 0 || a12 == 1)) {
        const auto selected = TransformVisualPreview::SelectSamplerMode(mode, scale);
        if (selected != mode) {
            try { if (!currentWorker->marked) currentWorker->marked = MarkDirty(currentWorker->slot); }
            catch (...) { Fault("soft sampler dirty publication failed"); }
            if (currentWorker->marked && !faulted.load()) { ++counters.softenedSamplers; mode = selected; }
        }
    }
    return originalSampler(dst, rect, offset, src, matrix, scale, style, mode, a9, a10, a11, a12);
}
} // namespace

bool Available() { return available; }
bool IsRestoring() noexcept { return restoreDepth != 0; }

void SetEnabled(bool enabled) noexcept {
    TransformVisualPreview::SetEnabled(available && enabled && !faulted.load() && SupportedHost());
    if (!enabled) { CloseGesture(true, true); RestoreView(NativeCanvasAccess::View()); }
}

MoveScope::MoveScope(uintptr_t self, uintptr_t context, bool enabled) noexcept
    : previous_(currentMove), uncaught_(std::uncaught_exceptions()) {
    currentMove = this;
    if (!available || !enabled || faulted.load() || !SupportedHost() || restoreDepth) { ++counters.moveInactive; return; }
    if (armedTool != self) { ++counters.moveUnarmed; return; }
    if (pendingKeeper[0]) { ++counters.movePending; return; }
    try {
        lastReject = "none"; lastRejectValue = 0;
        eligible_ = ToolMatches(self);
        if (!eligible_) ++counters.moveToolRejected;
        else { eligible_ = KeepContextView(context, keeper_, view_); if (!eligible_) ++counters.moveOwnerRejected; }
        if (eligible_ && gesture.keeper[0] && (gesture.tool != self || gesture.view != view_)) eligible_ = false;
        if (eligible_ && !gesture.keeper[0]) {
            copyShared(reinterpret_cast<uintptr_t>(gesture.keeper), reinterpret_cast<uintptr_t>(keeper_));
            if (gesture.keeper[0]) activeOrDirty.fetch_add(1, std::memory_order_acq_rel);
            gesture.tool = self; gesture.view = view_; ++counters.gestureStarted;
        }
        if (!eligible_) {
            CspPlus::CspPlusHost::Logf("TransformVisualNative",
                "CSP+ visual preview move rejected: reason=%s detail=%llu",
                lastReject, static_cast<unsigned long long>(lastRejectValue));
            CloseGesture(true, true);
        }
    } catch (...) {
        eligible_ = false;
        Fault("move view ownership acquisition failed");
        CloseGesture(true, true);
    }
    if (!eligible_) ++counters.deniedScopes;
}

MoveScope::~MoveScope() {
    if (std::uncaught_exceptions() > uncaught_) {
        ++counters.restorePending;
        Fault("native gesture Move interrupted");
        CloseGesture(false, true);
    }
    currentMove = previous_;
    Release(keeper_);
}

CanvasScope::CanvasScope(uintptr_t view, bool allowed) noexcept
    : previous_(currentCanvas), view_(view), uncaught_(std::uncaught_exceptions()) {
    currentCanvas = this;
    if (!allowed && ((currentMove && currentMove->view_ == view) || gesture.view == view)) {
        if (currentMove && currentMove->view_ == view) currentMove->eligible_ = false;
        CloseGesture(true, true);
    }
    bool eligible = available && allowed && !faulted.load() && !restoreDepth &&
        (!currentMove || (currentMove->eligible_ && currentMove->view_ == view)) && LeaseMatches(view);
    const bool attempted = eligible;
    if (eligible) try {
        copyShared(reinterpret_cast<uintptr_t>(viewKeeper_), reinterpret_cast<uintptr_t>(gesture.keeper));
        eligible = viewKeeper_[0] == view && viewKeeper_[1] && AttachedRoot(view, root_);
        if (eligible) {
            Shared context;
            getContext(view, context.Address());
            if (!context.pair[0] || !context.pair[1]) eligible = false;
            else {
                uintptr_t consumed[2]{context.pair[0], context.pair[1]};
                context.pair[0] = context.pair[1] = 0;
                getRenderer(reinterpret_cast<uintptr_t>(renderer_), reinterpret_cast<uintptr_t>(consumed));
                eligible = renderer_[0] && renderer_[1];
            }
        }
    } catch (...) {
        eligible = false;
        Fault("canvas renderer ownership acquisition failed");
    }
    if (attempted && !eligible) {
        Fault("active gesture canvas ownership validation failed");
        CloseGesture(false, true);
    }
    if (!eligible) ++counters.deniedScopes;
    else { leaseCounted_ = true; activeOrDirty.fetch_add(1, std::memory_order_acq_rel); }
    frame_.emplace(view, eligible);
    if (!currentMove && TransformVisualPreview::CanOpenRendererFrame()) ++counters.asyncCanvas;
}

CanvasScope::~CanvasScope() {
    if (std::uncaught_exceptions() > uncaught_) {
        ++counters.restorePending;
        Fault("native canvas preview interrupted");
        CloseGesture(false, true);
    }
    const bool revoked = faulted.load() || !TransformVisualPreview::IsEnabled() ||
        (currentMove && currentMove->view_ == view_ && !currentMove->eligible_);
    frame_.reset();
    if (revoked && viewKeeper_[0] == view_ && renderer_[0] && root_[0]) RestoreView(view_);
    FlushPending();
    if (leaseCounted_) { leaseCounted_ = false; activeOrDirty.fetch_sub(1, std::memory_order_acq_rel); }
    currentCanvas = previous_;
    Release(renderer_); Release(root_); Release(viewKeeper_);
}

ReleaseScope::ReleaseScope(uintptr_t context) noexcept {
    ++terminalDepth;
    CloseGesture(true, false);
    if (!available || !SupportedHost()) return;
    try { if (!KeepContextView(context, keeper_, view_)) view_ = 0; }
    catch (...) { Fault("release view ownership acquisition failed"); }
}

void ReleaseScope::Finish() noexcept {
    if (finished_) return;
    finished_ = true;
    --terminalDepth;
    FlushPending();
    if (view_) RestoreView(view_);
    else try {
        if (available && AnyDirty()) {
            ++counters.restorePending;
            Fault("release view could not be retained; ordinary paint reconciliation remains pending");
        }
    } catch (...) { Fault("release pending-state check failed"); }
    const auto c = Snapshot();
    try {
        CspPlus::CspPlusHost::Logf("TransformVisualNative",
            "CSP+ visual preview lifetime: parents=%llu workers=%llu soft_samplers=%llu reconciliations=%llu cache_invalidations=%llu restore_requests=%llu restore_completed=%llu restore_pending=%llu denied=%llu overflow=%llu errors=%llu down_armed=%llu gesture_started=%llu gesture_ended=%llu async_canvas=%llu paint_fallback=%llu",
            c.parents, c.workers, c.softenedSamplers, c.reconciliations, c.cacheInvalidations, c.restoreRequests,
            c.restoreCompleted, c.restorePending, c.deniedScopes, c.slotOverflow, c.errors, c.downArmed,
            c.gestureStarted, c.gestureEnded, c.asyncCanvas, c.paintFallback);
        CspPlus::CspPlusHost::Logf("TransformVisualNative",
            "CSP+ visual preview move rejection lifetime: unarmed=%llu inactive=%llu pending=%llu tool=%llu owner=%llu",
            counters.moveUnarmed.load(), counters.moveInactive.load(), counters.movePending.load(),
            counters.moveToolRejected.load(), counters.moveOwnerRejected.load());
    } catch (...) {}
}

ReleaseScope::~ReleaseScope() {
    if (!finished_) {
        --terminalDepth;
        if (available) {
            pendingRender = false;
            ++counters.restorePending;
            Fault("native release interrupted");
            FlushPending();
        }
    }
    Release(keeper_);
}

Counters Snapshot() noexcept {
    return {counters.parents.load(), counters.workers.load(), counters.softenedSamplers.load(),
        counters.reconciliations.load(), counters.cacheInvalidations.load(), counters.restoreRequests.load(),
        counters.restoreCompleted.load(), counters.restorePending.load(), counters.deniedScopes.load(),
        counters.slotOverflow.load(), counters.errors.load(), counters.downArmed.load(),
        counters.gestureStarted.load(), counters.gestureEnded.load(), counters.asyncCanvas.load(),
        counters.paintFallback.load()};
}

void Init() {
    available = false;
    TransformVisualPreview::SetEnabled(false);
    if (!SupportedHost()) return;
    nativeBase = CspPlus::CspPlusHooks::GetBaseAddr();
    if (!Preflight(nativeBase)) {
        CspPlus::CspPlusHost::Logf("TransformVisualNative",
            "CSP+ visual preview native preflight failed; no hooks queued");
        return;
    }
    copyShared = reinterpret_cast<SharedFn>(nativeBase + HostRva(0x1e1f30));
    consumeCanvasCast = reinterpret_cast<CastFn>(nativeBase + HostRva(0x2a91f60));
    releaseControl = reinterpret_cast<Unary>(nativeBase + HostRva(0x183270));
    getContext = reinterpret_cast<SharedFn>(nativeBase + HostRva(0x19ce1b0));
    getRenderer = reinterpret_cast<SharedFn>(nativeBase + HostRva(0x2a9a670));
    getRoot = reinterpret_cast<SharedFn>(nativeBase + HostRva(0x19cdee0));
    lockWeakWindow = reinterpret_cast<SharedFn>(nativeBase + HostRva(0x1f4d40));
    refreshView = reinterpret_cast<Unary>(nativeBase + HostRva(0x2a95810));
    presentView = reinterpret_cast<Unary>(nativeBase + HostRva(0x19ca9b0));
    invalidateCache = reinterpret_cast<InvalidateFn>(nativeBase + HostRva(0x264b020));
    if (!CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(nativeBase + HostRva(0x246c9b0)), HookParent, reinterpret_cast<void**>(&originalParent)) ||
        !CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(nativeBase + HostRva(0x246cda0)), HookWorker, reinterpret_cast<void**>(&originalWorker)) ||
        !CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(nativeBase + HostRva(0x264a6c0)), HookIterator, reinterpret_cast<void**>(&originalIterator)) ||
        !CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(nativeBase + HostRva(0x3436270)), HookSampler, reinterpret_cast<void**>(&originalSampler)) ||
        !CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(nativeBase + HostRva(0x2d56490)), HookDown, reinterpret_cast<void**>(&originalDown)) ||
        !CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(nativeBase + HostRva(0x2d53a20)), HookEnd, reinterpret_cast<void**>(&originalEnd)) ||
        !CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(nativeBase + HostRva(0x2d526f0)), HookDestroy, reinterpret_cast<void**>(&originalDestroy))) {
        CspPlus::CspPlusHost::Logf("TransformVisualNative",
            "CSP+ visual preview native hook queue failed");
        return;
    }
    faulted.store(false);
    available = true;
    CspPlus::CspPlusHost::Logf("TransformVisualNative",
        "CSP+ visual preview ready: native mode 3 -> 1, zoom > 1, native Down/terminal gesture lease; release restores native cache policy");
}
} // namespace TransformVisualNative
