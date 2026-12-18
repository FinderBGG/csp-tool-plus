#define NOMINMAX
#include "HistoryModule.h"
#include "HistoryMath.h"
#include "CanvasFlipModule.h"
#include "ChannelBBindings.h"
#include "CspPlus.h"
#include "NativeBridge.h"
#include <atomic>
#include <cstdio>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace {

// Verified PWUndoStack layout (CSP 5.1.5 & 5.2.0.0 — zero collision with Channel A AddDoCommand):
struct PwUndoListNode {
    PwUndoListNode* next; // +0x00
    PwUndoListNode* prev; // +0x08
    void* cmd;            // +0x10 (PWDoCommand*)
    void* ctrl;           // +0x18 (std::_Ref_count_base*)
};

struct PwUndoStack {
    PwUndoListNode* head;   // +0x00 sentinel
    size_t size;            // +0x08 total node count
    int32_t maxUndoCount;   // +0x10 user's 还原次数上限 (-1 unlimited, 0 disabled)
    int32_t pad14;          // +0x14
    PwUndoListNode* curAlt; // +0x18
    PwUndoListNode* cur;    // +0x20 first redoable node, or head when at tip
};

using EditRotateFlipCanvasFn = int(*)(NativeShared*, int);
using UndoModelNotifyChangedFn = void(*)(void*, int, int, NativeShared*);
using UndoModelVoidFn = void(*)(void*);
using UndoModelStepNFn = void(*)(void*, int);
using UndoModelQueryFn = int(*)(void*);
using UndoModelGetCurrentStackFn = NativeShared*(*)(void*, NativeShared*);
using UndoStackPushFn = void(*)(PwUndoStack*, NativeShared*);
using UndoStackEraseRangeFn = void*(*)(PwUndoStack*, void*, PwUndoListNode*, PwUndoListNode*);
using UndoStackGetAtFn = NativeShared*(*)(PwUndoStack*, NativeShared*, int);

unsigned char* g_hostBase = nullptr;
EditRotateFlipCanvasFn g_origEditRotateFlip = nullptr;
UndoModelNotifyChangedFn g_origNotifyChanged = nullptr;
UndoModelVoidFn g_origModelUndo = nullptr;
UndoModelStepNFn g_origModelUndoN = nullptr;
UndoModelVoidFn g_origModelRedo = nullptr;
UndoModelStepNFn g_origModelRedoN = nullptr;
UndoModelQueryFn g_origModelCanUndo = nullptr;
UndoModelQueryFn g_origModelCanRedo = nullptr;
UndoStackPushFn g_origStackPush = nullptr;
UndoStackEraseRangeFn g_origStackEraseRange = nullptr;
UndoStackGetAtFn g_origStackGetUndoAt = nullptr;
UndoStackGetAtFn g_origStackGetRedoAt = nullptr;
UndoModelGetCurrentStackFn g_fnGetCurrentStack = nullptr;

std::atomic<bool> g_supportedHost{false};
std::atomic<bool> g_hooksInstalled{false};
std::atomic<bool> g_requested{false};
std::atomic<bool> g_enabled{false};
std::atomic<size_t> g_totalTaggedCount{0};

struct TaggedNode {
    const PwUndoStack* stack = nullptr;
    const void* cmd = nullptr;
    const void* ctrl = nullptr;
    int mode = -1;
};

std::mutex g_tagMutex;
std::unordered_map<const PwUndoListNode*, TaggedNode> g_taggedNodes;
std::unordered_map<const PwUndoStack*, size_t> g_stackTagCounts;

thread_local int g_rotateFlipDepth = 0;
thread_local int g_rotateFlipMode = -1;
thread_local bool g_pushedHiddenFlipInRotate = false;
thread_local int g_undoRedoDispatchDepth = 0;

struct RotateFlipScope {
    int prevMode;
    bool prevPushed;
    explicit RotateFlipScope(int mode) noexcept
        : prevMode(g_rotateFlipMode), prevPushed(g_pushedHiddenFlipInRotate)
    {
        ++g_rotateFlipDepth;
        g_rotateFlipMode = mode;
        g_pushedHiddenFlipInRotate = false;
    }
    ~RotateFlipScope() noexcept {
        --g_rotateFlipDepth;
        g_rotateFlipMode = prevMode;
        g_pushedHiddenFlipInRotate = prevPushed;
    }
};

struct DispatchScope {
    DispatchScope() noexcept { ++g_undoRedoDispatchDepth; }
    ~DispatchScope() noexcept { --g_undoRedoDispatchDepth; }
};

void ReleaseNativeShared(NativeShared& sp) noexcept {
    void* ctrl = sp.control;
    sp.object = nullptr;
    sp.control = nullptr;
    if (!ctrl) return;
    auto* uses = reinterpret_cast<volatile LONG*>(static_cast<unsigned char*>(ctrl) + 8);
    if (InterlockedDecrement(uses) == 0) {
        auto** vtbl = *reinterpret_cast<void(***)(void*)>(ctrl);
        if (vtbl && vtbl[1]) vtbl[1](ctrl);
        auto* weaks = reinterpret_cast<volatile LONG*>(static_cast<unsigned char*>(ctrl) + 12);
        if (InterlockedDecrement(weaks) == 0) {
            if (vtbl && vtbl[2]) vtbl[2](ctrl);
        }
    }
}

void RetainNativeControl(void* ctrl) noexcept {
    if (!ctrl) return;
    auto* uses = reinterpret_cast<volatile LONG*>(static_cast<unsigned char*>(ctrl) + 8);
    InterlockedIncrement(uses);
}

bool GetCurrentStackSeh(void* model, NativeShared* outSp) noexcept {
    if (!outSp) return false;
    outSp->object = nullptr;
    outSp->control = nullptr;
    if (!model || !g_fnGetCurrentStack) return false;
    __try {
        g_fnGetCurrentStack(model, outSp);
        return outSp->object != nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        outSp->object = nullptr;
        outSp->control = nullptr;
        return false;
    }
}

bool IsTaggedLocked(const PwUndoStack* stack, const PwUndoListNode* node) noexcept {
    auto it = g_taggedNodes.find(node);
    if (it == g_taggedNodes.end()) return false;
    const auto& entry = it->second;
    return entry.stack == stack && entry.cmd == node->cmd && entry.ctrl == node->ctrl;
}

void TagNode(const PwUndoStack* stack, const PwUndoListNode* node, const void* cmd, const void* ctrl, int mode) noexcept {
    if (!stack || !node || !cmd) return;
    std::lock_guard<std::mutex> lock(g_tagMutex);
    auto it = g_taggedNodes.find(node);
    if (it != g_taggedNodes.end()) {
        if (it->second.stack != stack) {
            auto sc = g_stackTagCounts.find(it->second.stack);
            if (sc != g_stackTagCounts.end() && sc->second > 0) {
                if (--sc->second == 0) g_stackTagCounts.erase(sc);
            }
            ++g_stackTagCounts[stack];
        }
        it->second = TaggedNode{stack, cmd, ctrl, mode};
    } else {
        g_taggedNodes.emplace(node, TaggedNode{stack, cmd, ctrl, mode});
        ++g_stackTagCounts[stack];
    }
    g_totalTaggedCount.store(g_taggedNodes.size(), std::memory_order_release);
}

void UntagNode(const PwUndoListNode* node) noexcept {
    if (!node) return;
    std::lock_guard<std::mutex> lock(g_tagMutex);
    auto it = g_taggedNodes.find(node);
    if (it == g_taggedNodes.end()) return;
    const PwUndoStack* owner = it->second.stack;
    g_taggedNodes.erase(it);
    auto sc = g_stackTagCounts.find(owner);
    if (sc != g_stackTagCounts.end() && sc->second > 0) {
        if (--sc->second == 0) g_stackTagCounts.erase(sc);
    }
    g_totalTaggedCount.store(g_taggedNodes.size(), std::memory_order_release);
}

void UntagNodes(const std::vector<const PwUndoListNode*>& nodes) noexcept {
    if (nodes.empty()) return;
    std::lock_guard<std::mutex> lock(g_tagMutex);
    for (const PwUndoListNode* node : nodes) {
        auto it = g_taggedNodes.find(node);
        if (it == g_taggedNodes.end()) continue;
        const PwUndoStack* owner = it->second.stack;
        g_taggedNodes.erase(it);
        auto sc = g_stackTagCounts.find(owner);
        if (sc != g_stackTagCounts.end() && sc->second > 0) {
            if (--sc->second == 0) g_stackTagCounts.erase(sc);
        }
    }
    g_totalTaggedCount.store(g_taggedNodes.size(), std::memory_order_release);
}

void ClearTagsForStack(const PwUndoStack* stack) noexcept {
    if (!stack || g_totalTaggedCount.load(std::memory_order_acquire) == 0) return;
    std::lock_guard<std::mutex> lock(g_tagMutex);
    auto sc = g_stackTagCounts.find(stack);
    if (sc == g_stackTagCounts.end()) return;
    g_stackTagCounts.erase(sc);
    for (auto it = g_taggedNodes.begin(); it != g_taggedNodes.end();) {
        if (it->second.stack == stack) it = g_taggedNodes.erase(it);
        else ++it;
    }
    g_totalTaggedCount.store(g_taggedNodes.size(), std::memory_order_release);
}

void ClearAllTags() noexcept {
    std::lock_guard<std::mutex> lock(g_tagMutex);
    g_taggedNodes.clear();
    g_stackTagCounts.clear();
    g_totalTaggedCount.store(0, std::memory_order_release);
}

bool StackHasAnyTagged(const PwUndoStack* stack) noexcept {
    if (!stack || g_totalTaggedCount.load(std::memory_order_acquire) == 0) return false;
    std::lock_guard<std::mutex> lock(g_tagMutex);
    auto it = g_stackTagCounts.find(stack);
    return it != g_stackTagCounts.end() && it->second > 0;
}

constexpr size_t kMaxWalkLimit = 65536;

// Snapshot [head->next .. cur) in chronological order (oldest -> newest).
bool SnapshotActiveUndo(
    const PwUndoStack* stack,
    std::vector<const PwUndoListNode*>& outNodes,
    std::vector<bool>& outIsHidden) noexcept
{
    outNodes.clear();
    outIsHidden.clear();
    if (!stack || !stack->head || stack->size == 0) return true;
    const PwUndoListNode* head = stack->head;
    const PwUndoListNode* cur = stack->cur;
    if (!cur) return false;
    const size_t limit = (std::min)(stack->size + 1, kMaxWalkLimit);
    std::lock_guard<std::mutex> lock(g_tagMutex);
    const PwUndoListNode* node = head->next;
    size_t steps = 0;
    while (node && node != cur && node != head && steps < limit) {
        outNodes.push_back(node);
        outIsHidden.push_back(IsTaggedLocked(stack, node));
        node = node->next;
        ++steps;
    }
    return node == cur;
}

// Snapshot [cur .. head) in redo order (first redoable -> newest).
bool SnapshotRedoTail(
    const PwUndoStack* stack,
    std::vector<const PwUndoListNode*>& outNodes,
    std::vector<bool>& outIsHidden) noexcept
{
    outNodes.clear();
    outIsHidden.clear();
    if (!stack || !stack->head || stack->size == 0) return true;
    const PwUndoListNode* head = stack->head;
    const PwUndoListNode* cur = stack->cur;
    if (!cur) return false;
    const size_t limit = (std::min)(stack->size + 1, kMaxWalkLimit);
    std::lock_guard<std::mutex> lock(g_tagMutex);
    const PwUndoListNode* node = cur;
    size_t steps = 0;
    while (node && node != head && steps < limit) {
        outNodes.push_back(node);
        outIsHidden.push_back(IsTaggedLocked(stack, node));
        node = node->next;
        ++steps;
    }
    return node == head;
}

int HookEditRotateFlipCanvas(NativeShared* docSp, int mode) {
    if (!nativeCallbacksActive.load(std::memory_order_acquire)) {
        return g_origEditRotateFlip(docSp, mode);
    }
    if ((mode == 3 || mode == 4) && !CanvasFlipModule::AllowShortcutFlip()) {
        if (docSp) ReleaseNativeShared(*docSp);
        return 0;
    }
    RotateFlipScope scope(mode);
    struct EditFlipScope {
        bool succeeded = false;
        explicit EditFlipScope(int m) noexcept {
            CanvasFlipModule::BeginEditRotateFlip(m);
        }
        ~EditFlipScope() noexcept {
            CanvasFlipModule::EndEditRotateFlip(succeeded);
        }
    } flipScope(mode);
    const int ret = g_origEditRotateFlip(docSp, mode);
    // CSP 5.1.5 EditRotateFlipCanvas (0x5a5d70 -> 0x5a6030) returns 0 on success.
    flipScope.succeeded = (ret == 0);
    return ret;
}

void HookUndoModelNotifyChanged(void* model, int changeKind, int isNew, NativeShared* cmdSp) {
    if (nativeCallbacksActive.load(std::memory_order_acquire) &&
        g_enabled.load(std::memory_order_acquire) &&
        g_rotateFlipDepth > 0 &&
        g_pushedHiddenFlipInRotate &&
        changeKind == 1 &&
        isNew != 0) {
        g_pushedHiddenFlipInRotate = false;
        // Report "merged / no new visible history row" (isNew=0) so telemetry
        // listeners don't log a duplicate row while History palette still refreshes.
        g_origNotifyChanged(model, changeKind, 0, cmdSp);
        return;
    }
    g_origNotifyChanged(model, changeKind, isNew, cmdSp);
}

void HookUndoStackPush(PwUndoStack* stack, NativeShared* cmdSp) {
    if (!nativeCallbacksActive.load(std::memory_order_acquire) || !stack || !cmdSp) {
        g_origStackPush(stack, cmdSp);
        return;
    }

    // If the stack was cleared/recreated empty, purge any stale entries for this address.
    if (stack->size == 0) {
        ClearTagsForStack(stack);
    }

    void* const incomingCmd = cmdSp->object;
    void* const incomingCtrl = cmdSp->control;
    const int32_t baseMax = stack->maxUndoCount;
    const bool featureOn = g_enabled.load(std::memory_order_acquire);
    const bool incomingIsHidden = featureOn && (g_rotateFlipDepth > 0) && (incomingCmd != nullptr);

    // If disabled and this stack has no tagged nodes, run completely stock.
    if (!incomingIsHidden && (!featureOn || !StackHasAnyTagged(stack))) {
        if (!featureOn && StackHasAnyTagged(stack) && baseMax > 0 && incomingCmd) {
            std::vector<const PwUndoListNode*> activeNodes;
            std::vector<bool> activeHidden;
            if (SnapshotActiveUndo(stack, activeNodes, activeHidden) &&
                activeNodes.size() >= static_cast<size_t>(baseMax)) {
                const size_t evict = activeNodes.size() - static_cast<size_t>(baseMax) + 1;
                std::vector<const PwUndoListNode*> toUntag;
                toUntag.reserve(evict);
                for (size_t i = 0; i < evict && i < activeNodes.size(); ++i) {
                    if (activeHidden[i]) toUntag.push_back(activeNodes[i]);
                }
                UntagNodes(toUntag);
            }
        }
        g_origStackPush(stack, cmdSp);
        // Zero-ABA invariant: always ensure the newly appended node is untagged.
        if (incomingCmd && stack->head && stack->head->prev && stack->head->prev != stack->head) {
            const PwUndoListNode* tail = stack->head->prev;
            if (tail->cmd == incomingCmd && tail->ctrl == incomingCtrl) {
                UntagNode(tail);
            }
        }
        return;
    }

    // If undo is disabled (0) or cmd is null, stock Push drops it without inserting.
    if (baseMax == 0 || !incomingCmd) {
        g_origStackPush(stack, cmdSp);
        return;
    }

    HistoryMath::PushEvictionPlan plan{};
    std::vector<const PwUndoListNode*> activeNodes;
    std::vector<bool> activeHidden;
    if (baseMax > 0 && SnapshotActiveUndo(stack, activeNodes, activeHidden)) {
        plan = HistoryMath::PlanPushEviction(activeHidden, baseMax, incomingIsHidden);
        if (plan.frontEvictCount > 0) {
            std::vector<const PwUndoListNode*> toUntag;
            const size_t n = (std::min)(plan.frontEvictCount, activeNodes.size());
            toUntag.reserve(n);
            for (size_t i = 0; i < n; ++i) {
                if (activeHidden[i]) toUntag.push_back(activeNodes[i]);
            }
            UntagNodes(toUntag);
        }
    }

    if (plan.overrideMaxUndo && plan.tempMaxUndo > 0) {
        stack->maxUndoCount = plan.tempMaxUndo;
    }
    g_origStackPush(stack, cmdSp);
    if (plan.overrideMaxUndo) {
        stack->maxUndoCount = baseMax;
    }

    if (stack->head && stack->head->prev && stack->head->prev != stack->head) {
        const PwUndoListNode* tail = stack->head->prev;
        if (tail->cmd == incomingCmd && tail->ctrl == incomingCtrl) {
            if (incomingIsHidden) {
                TagNode(stack, tail, incomingCmd, incomingCtrl, g_rotateFlipMode);
                g_pushedHiddenFlipInRotate = true;
            } else {
                UntagNode(tail);
            }
        }
    }
}

void* HookUndoStackEraseRange(
    PwUndoStack* stack,
    void* outIter,
    PwUndoListNode* first,
    PwUndoListNode* last)
{
    if (nativeCallbacksActive.load(std::memory_order_acquire) &&
        stack && first && first != last && StackHasAnyTagged(stack)) {
        std::vector<const PwUndoListNode*> toUntag;
        const size_t limit = (std::min)(stack->size + 1, kMaxWalkLimit);
        const PwUndoListNode* node = first;
        size_t steps = 0;
        while (node && node != last && steps < limit) {
            toUntag.push_back(node);
            node = node->next;
            ++steps;
        }
        UntagNodes(toUntag);
    }
    return g_origStackEraseRange(stack, outIter, first, last);
}

NativeShared* HookUndoStackGetUndoAt(PwUndoStack* stack, NativeShared* outSp, int idx1Based) {
    if (!nativeCallbacksActive.load(std::memory_order_acquire) ||
        !g_enabled.load(std::memory_order_acquire) ||
        !stack || !outSp || !StackHasAnyTagged(stack)) {
        return g_origStackGetUndoAt(stack, outSp, idx1Based);
    }
    outSp->object = nullptr;
    outSp->control = nullptr;
    if (idx1Based <= 0 || stack->size == 0 || !stack->head || !stack->cur) {
        return outSp;
    }
    std::vector<const PwUndoListNode*> nodes;
    std::vector<bool> hidden;
    if (!SnapshotActiveUndo(stack, nodes, hidden)) {
        return g_origStackGetUndoAt(stack, outSp, idx1Based);
    }
    const int idx = HistoryMath::ResolveVisibleUndoIndex(hidden, idx1Based);
    if (idx < 0 || static_cast<size_t>(idx) >= nodes.size()) {
        return outSp;
    }
    const PwUndoListNode* target = nodes[static_cast<size_t>(idx)];
    RetainNativeControl(target->ctrl);
    outSp->object = target->cmd;
    outSp->control = target->ctrl;
    return outSp;
}

NativeShared* HookUndoStackGetRedoAt(PwUndoStack* stack, NativeShared* outSp, int idx1Based) {
    if (!nativeCallbacksActive.load(std::memory_order_acquire) ||
        !g_enabled.load(std::memory_order_acquire) ||
        !stack || !outSp || !StackHasAnyTagged(stack)) {
        return g_origStackGetRedoAt(stack, outSp, idx1Based);
    }
    outSp->object = nullptr;
    outSp->control = nullptr;
    if (idx1Based <= 0 || stack->size == 0 || !stack->head || !stack->cur) {
        return outSp;
    }
    std::vector<const PwUndoListNode*> nodes;
    std::vector<bool> hidden;
    if (!SnapshotRedoTail(stack, nodes, hidden)) {
        return g_origStackGetRedoAt(stack, outSp, idx1Based);
    }
    const int idx = HistoryMath::ResolveVisibleRedoIndex(hidden, idx1Based);
    if (idx < 0 || static_cast<size_t>(idx) >= nodes.size()) {
        return outSp;
    }
    const PwUndoListNode* target = nodes[static_cast<size_t>(idx)];
    RetainNativeControl(target->ctrl);
    outSp->object = target->cmd;
    outSp->control = target->ctrl;
    return outSp;
}

int HookUndoModelCanUndo(void* model) {
    const int stock = g_origModelCanUndo(model);
    if (!stock ||
        !nativeCallbacksActive.load(std::memory_order_acquire) ||
        !g_enabled.load(std::memory_order_acquire) ||
        g_totalTaggedCount.load(std::memory_order_acquire) == 0) {
        return stock;
    }
    NativeShared stackSp{};
    if (!GetCurrentStackSeh(model, &stackSp)) {
        return stock;
    }
    auto* stack = static_cast<PwUndoStack*>(stackSp.object);
    int result = stock;
    if (StackHasAnyTagged(stack)) {
        std::vector<const PwUndoListNode*> nodes;
        std::vector<bool> hidden;
        if (SnapshotActiveUndo(stack, nodes, hidden)) {
            result = HistoryMath::HasVisibleEntry(hidden) ? 1 : 0;
        }
    }
    ReleaseNativeShared(stackSp);
    return result;
}

int HookUndoModelCanRedo(void* model) {
    const int stock = g_origModelCanRedo(model);
    if (!stock ||
        !nativeCallbacksActive.load(std::memory_order_acquire) ||
        !g_enabled.load(std::memory_order_acquire) ||
        g_totalTaggedCount.load(std::memory_order_acquire) == 0) {
        return stock;
    }
    NativeShared stackSp{};
    if (!GetCurrentStackSeh(model, &stackSp)) {
        return stock;
    }
    auto* stack = static_cast<PwUndoStack*>(stackSp.object);
    int result = stock;
    if (StackHasAnyTagged(stack)) {
        std::vector<const PwUndoListNode*> nodes;
        std::vector<bool> hidden;
        if (SnapshotRedoTail(stack, nodes, hidden)) {
            result = HistoryMath::HasVisibleEntry(hidden) ? 1 : 0;
        }
    }
    ReleaseNativeShared(stackSp);
    return result;
}

void HookUndoModelUndo(void* model) {
    CanvasFlipModule::CancelPendingEditRotateFlip();
    if (!nativeCallbacksActive.load(std::memory_order_acquire) ||
        !g_enabled.load(std::memory_order_acquire) ||
        g_undoRedoDispatchDepth > 0 ||
        g_totalTaggedCount.load(std::memory_order_acquire) == 0) {
        g_origModelUndo(model);
        return;
    }
    NativeShared stackSp{};
    if (!GetCurrentStackSeh(model, &stackSp)) {
        g_origModelUndo(model);
        return;
    }
    auto* stack = static_cast<PwUndoStack*>(stackSp.object);
    int rawSteps = -1;
    if (StackHasAnyTagged(stack)) {
        std::vector<const PwUndoListNode*> nodes;
        std::vector<bool> hidden;
        if (SnapshotActiveUndo(stack, nodes, hidden)) {
            rawSteps = HistoryMath::PlanUndoRawSteps(hidden, 1);
        }
    }
    ReleaseNativeShared(stackSp);

    if (rawSteps == 0) {
        return; // Only hidden canvas rotate/flip steps exist before cursor.
    }
    DispatchScope scope;
    if (rawSteps > 1) {
        g_origModelUndoN(model, rawSteps);
    } else {
        g_origModelUndo(model);
    }
}

void HookUndoModelUndoN(void* model, int visibleCount) {
    CanvasFlipModule::CancelPendingEditRotateFlip();
    if (!nativeCallbacksActive.load(std::memory_order_acquire) ||
        !g_enabled.load(std::memory_order_acquire) ||
        g_undoRedoDispatchDepth > 0 ||
        visibleCount <= 0 ||
        g_totalTaggedCount.load(std::memory_order_acquire) == 0) {
        g_origModelUndoN(model, visibleCount);
        return;
    }
    NativeShared stackSp{};
    if (!GetCurrentStackSeh(model, &stackSp)) {
        g_origModelUndoN(model, visibleCount);
        return;
    }
    auto* stack = static_cast<PwUndoStack*>(stackSp.object);
    int rawSteps = visibleCount;
    if (StackHasAnyTagged(stack)) {
        std::vector<const PwUndoListNode*> nodes;
        std::vector<bool> hidden;
        if (SnapshotActiveUndo(stack, nodes, hidden)) {
            rawSteps = HistoryMath::PlanUndoRawSteps(hidden, visibleCount);
        }
    }
    ReleaseNativeShared(stackSp);

    if (rawSteps <= 0) {
        return;
    }
    DispatchScope scope;
    g_origModelUndoN(model, rawSteps);
}

void HookUndoModelRedo(void* model) {
    CanvasFlipModule::CancelPendingEditRotateFlip();
    if (!nativeCallbacksActive.load(std::memory_order_acquire) ||
        !g_enabled.load(std::memory_order_acquire) ||
        g_undoRedoDispatchDepth > 0 ||
        g_totalTaggedCount.load(std::memory_order_acquire) == 0) {
        g_origModelRedo(model);
        return;
    }
    NativeShared stackSp{};
    if (!GetCurrentStackSeh(model, &stackSp)) {
        g_origModelRedo(model);
        return;
    }
    auto* stack = static_cast<PwUndoStack*>(stackSp.object);
    int rawSteps = -1;
    if (StackHasAnyTagged(stack)) {
        std::vector<const PwUndoListNode*> nodes;
        std::vector<bool> hidden;
        if (SnapshotRedoTail(stack, nodes, hidden)) {
            rawSteps = HistoryMath::PlanRedoRawSteps(hidden, 1);
        }
    }
    ReleaseNativeShared(stackSp);

    if (rawSteps == 0) {
        return; // Only hidden canvas rotate/flip steps exist in redo tail.
    }
    DispatchScope scope;
    if (rawSteps > 1) {
        g_origModelRedoN(model, rawSteps);
    } else {
        g_origModelRedo(model);
    }
}

void HookUndoModelRedoN(void* model, int visibleCount) {
    CanvasFlipModule::CancelPendingEditRotateFlip();
    if (!nativeCallbacksActive.load(std::memory_order_acquire) ||
        !g_enabled.load(std::memory_order_acquire) ||
        g_undoRedoDispatchDepth > 0 ||
        visibleCount <= 0 ||
        g_totalTaggedCount.load(std::memory_order_acquire) == 0) {
        g_origModelRedoN(model, visibleCount);
        return;
    }
    NativeShared stackSp{};
    if (!GetCurrentStackSeh(model, &stackSp)) {
        g_origModelRedoN(model, visibleCount);
        return;
    }
    auto* stack = static_cast<PwUndoStack*>(stackSp.object);
    int rawSteps = visibleCount;
    if (StackHasAnyTagged(stack)) {
        std::vector<const PwUndoListNode*> nodes;
        std::vector<bool> hidden;
        if (SnapshotRedoTail(stack, nodes, hidden)) {
            rawSteps = HistoryMath::PlanRedoRawSteps(hidden, visibleCount);
        }
    }
    ReleaseNativeShared(stackSp);

    if (rawSteps <= 0) {
        return;
    }
    DispatchScope scope;
    g_origModelRedoN(model, rawSteps);
}

} // namespace

namespace HistoryModule {

void Prepare(const wchar_t* ini, bool supported) noexcept {
    g_supportedHost.store(supported, std::memory_order_release);
    bool wantSkip = false;
    if (ini && *ini) {
        wantSkip = GetPrivateProfileIntW(L"History", L"SkipCanvasRotateFlip", 0, ini) != 0;
    }
    g_requested.store(wantSkip, std::memory_order_release);
    if (!supported) {
        g_enabled.store(false, std::memory_order_release);
    } else if (g_hooksInstalled.load(std::memory_order_acquire)) {
        g_enabled.store(wantSkip, std::memory_order_release);
    }
}

bool InitializeHooks(void* base, const CspProfileV2::HistoryBinding* binding) noexcept {
    if (!base || !binding || !binding->present) {
        g_hooksInstalled.store(false, std::memory_order_release);
        return false;
    }
    if (g_hooksInstalled.load(std::memory_order_acquire)) {
        return true;
    }
    auto* host = static_cast<unsigned char*>(base);
    const auto baseAddr = reinterpret_cast<uintptr_t>(base);

    struct GuardSlot {
        const CspProfileV2::GuardSpec* spec;
        const char* name;
        uint8_t actual[32]{};
    };
    GuardSlot slots[13] = {
        {&binding->guardEditRotateFlipCanvas,     "EditRotateFlipCanvas"},
        {&binding->guardUndoModelNotifyChanged,   "PWUndoModel::NotifyChanged"},
        {&binding->guardUndoModelUndo,            "PWUndoModel::Undo"},
        {&binding->guardUndoModelUndoN,           "PWUndoModel::UndoN"},
        {&binding->guardUndoModelRedo,            "PWUndoModel::Redo"},
        {&binding->guardUndoModelRedoN,           "PWUndoModel::RedoN"},
        {&binding->guardUndoModelCanUndo,         "PWUndoModel::CanUndo"},
        {&binding->guardUndoModelCanRedo,         "PWUndoModel::CanRedo"},
        {&binding->guardUndoStackPush,            "PWUndoStack::Push"},
        {&binding->guardUndoStackEraseRange,      "PWUndoStack::EraseRange"},
        {&binding->guardUndoStackGetUndoAt,       "PWUndoStack::GetUndoAt"},
        {&binding->guardUndoStackGetRedoAt,       "PWUndoStack::GetRedoAt"},
        {&binding->guardUndoModelGetCurrentStack, "PWUndoModel::GetCurrentStack"},
    };
    for (auto& s : slots) {
        if (CspProfileV2::VerifyGuardAndRead(
                baseAddr, *s.spec, CspProfileV2::DefaultProcessMemReader, s.actual) !=
            CspProfileV2::ModuleStatus::Ready) {
            char line[192];
            sprintf_s(line, "HistoryOptimize: guard mismatch at %s (RVA 0x%x); filter inactive.",
                      s.name, s.spec->rva);
            CspIdleLog(line);
            return false;
        }
    }
    if (!binding->extraGuards.empty() &&
        CspProfileV2::VerifyGuards(baseAddr, binding->extraGuards, CspProfileV2::DefaultProcessMemReader) !=
        CspProfileV2::ModuleStatus::Ready) {
        CspIdleLog("HistoryOptimize: extra guard mismatch; filter inactive.");
        return false;
    }
    {
        std::lock_guard<std::recursive_mutex> lock(nativeHookMutex);
        if (nativeHookCount + 12 > _countof(nativeHooks)) {
            CspIdleLog("HistoryOptimize: hook table capacity insufficient; filter skipped.");
            return false;
        }
    }

    g_hostBase = host;
    g_fnGetCurrentStack = reinterpret_cast<UndoModelGetCurrentStackFn>(host + binding->rvaUndoModelGetCurrentStack);

    bool ok = InstallNativeHook(host + binding->rvaEditRotateFlipCanvas, reinterpret_cast<void*>(HookEditRotateFlipCanvas),
                                slots[0].actual, slots[0].spec->len, &g_origEditRotateFlip) != nullptr;
    ok = ok && InstallNativeHook(host + binding->rvaUndoModelNotifyChanged, reinterpret_cast<void*>(HookUndoModelNotifyChanged),
                                 slots[1].actual, slots[1].spec->len, &g_origNotifyChanged) != nullptr;
    ok = ok && InstallNativeHook(host + binding->rvaUndoStackPush, reinterpret_cast<void*>(HookUndoStackPush),
                                 slots[8].actual, slots[8].spec->len, &g_origStackPush) != nullptr;
    ok = ok && InstallNativeHook(host + binding->rvaUndoStackEraseRange, reinterpret_cast<void*>(HookUndoStackEraseRange),
                                 slots[9].actual, slots[9].spec->len, &g_origStackEraseRange) != nullptr;
    ok = ok && InstallNativeHook(host + binding->rvaUndoStackGetUndoAt, reinterpret_cast<void*>(HookUndoStackGetUndoAt),
                                 slots[10].actual, slots[10].spec->len, &g_origStackGetUndoAt) != nullptr;
    ok = ok && InstallNativeHook(host + binding->rvaUndoStackGetRedoAt, reinterpret_cast<void*>(HookUndoStackGetRedoAt),
                                 slots[11].actual, slots[11].spec->len, &g_origStackGetRedoAt) != nullptr;
    ok = ok && InstallNativeHook(host + binding->rvaUndoModelCanUndo, reinterpret_cast<void*>(HookUndoModelCanUndo),
                                 slots[6].actual, slots[6].spec->len, &g_origModelCanUndo) != nullptr;
    ok = ok && InstallNativeHook(host + binding->rvaUndoModelCanRedo, reinterpret_cast<void*>(HookUndoModelCanRedo),
                                 slots[7].actual, slots[7].spec->len, &g_origModelCanRedo) != nullptr;
    ok = ok && InstallNativeHook(host + binding->rvaUndoModelUndo, reinterpret_cast<void*>(HookUndoModelUndo),
                                 slots[2].actual, slots[2].spec->len, &g_origModelUndo) != nullptr;
    ok = ok && InstallNativeHook(host + binding->rvaUndoModelUndoN, reinterpret_cast<void*>(HookUndoModelUndoN),
                                 slots[3].actual, slots[3].spec->len, &g_origModelUndoN) != nullptr;
    ok = ok && InstallNativeHook(host + binding->rvaUndoModelRedo, reinterpret_cast<void*>(HookUndoModelRedo),
                                 slots[4].actual, slots[4].spec->len, &g_origModelRedo) != nullptr;
    ok = ok && InstallNativeHook(host + binding->rvaUndoModelRedoN, reinterpret_cast<void*>(HookUndoModelRedoN),
                                 slots[5].actual, slots[5].spec->len, &g_origModelRedoN) != nullptr;

    if (!ok) {
        CspIdleLog("HistoryOptimize: failed to install all 12 native hooks; filter inactive.");
        return false;
    }

    g_hooksInstalled.store(true, std::memory_order_release);
    g_supportedHost.store(true, std::memory_order_release);
    g_enabled.store(g_requested.load(std::memory_order_acquire), std::memory_order_release);
    char line[180];
    sprintf_s(line, "HistoryOptimize installed via Profile v2 (12 hooks + 1 helper guard, skipCanvasRotateFlip=%d).",
              g_enabled.load(std::memory_order_acquire) ? 1 : 0);
    CspIdleLog(line);
    return true;
}

bool InitializeHooks(void* base) noexcept {
    if (!CspHost::IsCsp515() || !base) {
        g_hooksInstalled.store(false, std::memory_order_release);
        return false;
    }
    CspProfileV2::HostProfileV2 prof{};
    CspProfileV2::HistoryBinding b{};
    if (!CspProfileV2::TryBuildBuiltinProfileV2(Csp515::Hash, prof) ||
        !CspProfileV2::ExtractHistoryBinding(prof, b)) {
        return false;
    }
    return InitializeHooks(base, &b);
}

bool Available() noexcept {
    return g_supportedHost.load(std::memory_order_acquire) &&
           g_hooksInstalled.load(std::memory_order_acquire);
}

Settings GetSettings() noexcept {
    return Settings{g_requested.load(std::memory_order_acquire)};
}

bool SetSkipCanvasRotateFlip(bool enabled) noexcept {
    if (!Available()) {
        return !enabled;
    }
    g_enabled.store(enabled, std::memory_order_release);
    char line[128];
    sprintf_s(line, "HistoryOptimize toggled: skipCanvasRotateFlip=%d", enabled ? 1 : 0);
    CspIdleLog(line);
    return true;
}

void CommitPreference(bool enabled) noexcept {
    g_requested.store(enabled, std::memory_order_release);
}

void Shutdown() noexcept {
    g_enabled.store(false, std::memory_order_release);
    g_hooksInstalled.store(false, std::memory_order_release);
    ClearAllTags();
}

} // namespace HistoryModule
