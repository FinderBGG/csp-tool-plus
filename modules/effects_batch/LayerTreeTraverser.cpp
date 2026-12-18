#include "LayerTreeTraverser.h"
#include "ChannelAProfileRuntime.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <unordered_set>

namespace CspPlusEffects::LayerOps {
namespace {

using Fn1 = void(*)(void*);
using Fn2 = void(*)(void*, void*);
using Fn3 = void(*)(void*, void*, void*);
using Fn4 = void(*)(void*, void*, void*, void*);

struct HostTable {
    void* baseGlobal = nullptr;
    void* selectLayer = nullptr;
    void* duplicate = nullptr;
    void* moveUp = nullptr;
    void* moveDown = nullptr;
    void* mergeDown = nullptr;
    void* mergeDownPatch = nullptr;
    void* mergeSelect = nullptr;
    void* createLayer = nullptr;
    void* initParam2 = nullptr;
    void* releaseParam2 = nullptr;
    std::array<uint8_t, 5> mergeDownOrigBytes{};
    bool mergeDownOrigValid = false;
};

HostTable gHost{};

constexpr size_t kLayerMinSpan = 0x1f0;
constexpr size_t kOffNamePtr = 0x138;
constexpr size_t kOffKindFlags = 0x160;
constexpr size_t kOffSelectBits = 0x16c;
constexpr size_t kOffVisBits = 0x170;
constexpr size_t kOffLockBits = 0x174;
constexpr size_t kOffClipBits = 0x178;
constexpr size_t kOffOpacity = 0x1a0;
constexpr size_t kOffFolderBits = 0x1bc;
constexpr size_t kOffChildBegin = 0x1e0;
constexpr size_t kOffChildEnd = 0x1e8;

constexpr uint32_t kKindAdjustmentBit = 0x1000u;
constexpr uint32_t kKindNonDuplicatableMask = 0x500u;
constexpr int kMaxTreeNodes = 20000;
constexpr size_t kMaxTreeDepth = 64;
constexpr uint64_t kMaxMovesPerLayer = 4096;
constexpr uint64_t kMaxTotalMoves = 100000;
constexpr size_t kMaxTargetLayers = 10000;

bool ReadBit(uintptr_t obj, size_t offset, uint8_t mask) noexcept {
    uint8_t v = 0;
    return obj != 0 && ChannelAClean::SafeReadField(obj, offset, v) && (v & mask) != 0;
}

bool WriteBit(uintptr_t obj, size_t offset, uint8_t mask, bool enable) noexcept {
    uint8_t v = 0;
    if (!obj || !ChannelAClean::SafeReadField(obj, offset, v)) return false;
    v = enable ? static_cast<uint8_t>(v | mask) : static_cast<uint8_t>(v & ~mask);
    return ChannelAClean::SafeWrite(obj + offset, &v, sizeof(v));
}

bool AtomicRetainControlBlock(uintptr_t refCtrl) noexcept {
    if (!refCtrl || refCtrl > (std::numeric_limits<uintptr_t>::max)() - 12 ||
        (refCtrl + 8) % alignof(LONG) != 0 ||
        !ChannelAClean::SafeRange(refCtrl + 8, sizeof(LONG), true)) {
        return false;
    }
    auto* counter = reinterpret_cast<volatile LONG*>(refCtrl + 8);
    LONG current = InterlockedCompareExchange(counter, 0, 0);
    while (current > 0 && current < LONG_MAX) {
        const LONG actual = InterlockedCompareExchange(counter, current + 1, current);
        if (actual == current) return true;
        current = actual;
    }
    return false;
}

uintptr_t WalkPointerChain(uintptr_t rootAddr, std::initializer_list<size_t> offsets) noexcept {
    uintptr_t cursor = 0;
    if (!rootAddr || !ChannelAClean::SafeRead(rootAddr, cursor) || !cursor) return 0;
    for (const size_t off : offsets) {
        if (!ChannelAClean::SafeReadField(cursor, off, cursor) || !cursor) return 0;
    }
    return cursor;
}

bool AcquireCommandContext(uintptr_t (&ctx)[2], uintptr_t* outRefCtrl = nullptr) noexcept {
    if (!gHost.baseGlobal) return false;
    uintptr_t root = 0;
    uintptr_t ctrl = 0;
    if (!ChannelAClean::SafeRead(reinterpret_cast<uintptr_t>(gHost.baseGlobal), root) ||
        !ChannelAClean::SafeReadField(root, 0x1d0, ctx[0]) ||
        !ChannelAClean::SafeReadField(root, 0x1d8, ctrl) ||
        !ChannelAClean::SafeReadField(ctx[0], 0x30, ctx[1]) ||
        !AtomicRetainControlBlock(ctrl)) {
        return false;
    }
    if (outRefCtrl) *outRefCtrl = ctrl;
    return true;
}

bool InvokeMoveCommand(void* moveFn) noexcept {
    if (!moveFn || !gHost.initParam2 || !gHost.releaseParam2) return false;
    uintptr_t ctx[2]{};
    if (!AcquireCommandContext(ctx)) return false;
    uintptr_t scratch[400]{};
    reinterpret_cast<Fn1>(gHost.initParam2)(scratch);
    struct ScratchGuard {
        void* releaseFn;
        void* buffer;
        ~ScratchGuard() { reinterpret_cast<Fn1>(releaseFn)(buffer); }
    } guard{gHost.releaseParam2, scratch};
    reinterpret_cast<Fn2>(moveFn)(ctx, scratch);
    return true;
}

} // namespace

void Init() noexcept {
    gHost = {};
    auto& cache = ChannelAClean::ProfileCache::Instance();
    gHost.baseGlobal = cache.LookupCoreAddress("LayerObject_Base");
    gHost.selectLayer = cache.LookupCoreAddress("LayerObject_SelectThisLayer_Func");
    gHost.duplicate = cache.LookupCoreAddress("LayerObject_Duplicate_Func");
    gHost.moveUp = cache.LookupCoreAddress("LayerObject_MoveUp_Func");
    gHost.moveDown = cache.LookupCoreAddress("LayerObject_MoveDown_Func");
    gHost.mergeDown = cache.LookupCoreAddress("LayerObject_MergeDown_Func");
    gHost.mergeDownPatch = cache.LookupCoreAddress("LayerObject_MergeDownPatchAddr");
    gHost.mergeSelect = cache.LookupCoreAddress("LayerObject_MergeSelect_Func");
    gHost.createLayer = cache.LookupCoreAddress("LayerObject_CreateLayer_Func");
    gHost.initParam2 = cache.LookupCoreAddress("LayerObject_GetMenuFuncParam2_Func");
    gHost.releaseParam2 = cache.LookupCoreAddress("LayerObject_ReleaseMenuFuncParam2_Func");

    if (gHost.mergeDownPatch) {
        std::array<uint8_t, 5> probe{};
        if (ChannelAClean::SafeRead(reinterpret_cast<uintptr_t>(gHost.mergeDownPatch), probe.data(), probe.size()) &&
            probe[0] == 0xe8u) {
            gHost.mergeDownOrigBytes = probe;
            gHost.mergeDownOrigValid = true;
        } else {
            CspPlus::CspPlusHost::Log("EffectsBatch", "MergeDown patch site byte validation failed");
            gHost.mergeDownPatch = nullptr;
        }
    }
}

bool IsReady() noexcept {
    return gHost.baseGlobal && gHost.selectLayer && gHost.duplicate &&
           gHost.moveUp && gHost.moveDown && gHost.mergeDown &&
           gHost.mergeDownPatch && gHost.mergeDownOrigValid &&
           gHost.mergeSelect && gHost.createLayer &&
           gHost.initParam2 && gHost.releaseParam2;
}

LayerRef ActiveLayer() noexcept {
    const uintptr_t model = WalkPointerChain(reinterpret_cast<uintptr_t>(gHost.baseGlobal),
                                             {0x1d0, 0x100, 0xa0, 0x88});
    LayerRef layer{};
    LONG refCount = 0;
    if (!model || !ChannelAClean::SafeReadField(model, 0x18, layer) ||
        !IsValidHandle(layer) ||
        !ChannelAClean::SafeReadField(layer.refCtrl, 8, refCount) || refCount <= 0) {
        return {};
    }
    return layer;
}

LayerRef DocumentRoot() noexcept {
    const uintptr_t holder = WalkPointerChain(reinterpret_cast<uintptr_t>(gHost.baseGlobal),
                                              {0x290, 0x20, 0x38, 0x270, 0});
    LayerRef root{};
    if (!holder || !ChannelAClean::SafeReadField(holder, 0x20, root) || !IsValidHandle(root)) {
        return {};
    }
    return root;
}

void* ActiveHostModel() noexcept {
    return reinterpret_cast<void*>(
        WalkPointerChain(reinterpret_cast<uintptr_t>(gHost.baseGlobal), {0x1d0, 0x100, 0xa0, 0x88, 0}));
}

bool IsValidHandle(const LayerRef& layer) noexcept {
    return layer.ptr != 0 && ChannelAClean::SafeRange(layer.ptr, kLayerMinSpan);
}

bool TryRetain(const LayerRef& layer) noexcept {
    return IsValidHandle(layer) && AtomicRetainControlBlock(layer.refCtrl);
}

int ChildCount(const LayerRef& folder) noexcept {
    uintptr_t begin = 0, end = 0;
    if (!IsValidHandle(folder) ||
        !ChannelAClean::SafeReadField(folder.ptr, kOffChildBegin, begin) ||
        !ChannelAClean::SafeReadField(folder.ptr, kOffChildEnd, end) ||
        end < begin || (end - begin) % sizeof(LayerRef) != 0) {
        return 0;
    }
    const size_t count = (end - begin) / sizeof(LayerRef);
    if (count > 1000000 || (count > 0 && !ChannelAClean::SafeRange(begin, end - begin))) {
        return 0;
    }
    return static_cast<int>(count);
}

LayerRef ChildBottomUp(const LayerRef& folder, int index) noexcept {
    if (index < 0 || index >= ChildCount(folder)) return {};
    uintptr_t begin = 0;
    LayerRef child{};
    if (!ChannelAClean::SafeReadField(folder.ptr, kOffChildBegin, begin) ||
        !ChannelAClean::SafeRead(begin + static_cast<size_t>(index) * sizeof(LayerRef), child) ||
        !IsValidHandle(child)) {
        return {};
    }
    return child;
}

LayerRef ChildTopDown(const LayerRef& folder, int index) noexcept {
    const int n = ChildCount(folder);
    return (index >= 0 && index < n) ? ChildBottomUp(folder, n - 1 - index) : LayerRef{};
}

std::wstring_view Name(const LayerRef& layer) noexcept {
    uintptr_t textPtr = 0;
    if (!layer.ptr || !ChannelAClean::SafeReadField(layer.ptr, kOffNamePtr, textPtr) || !textPtr) {
        return {};
    }
    for (size_t i = 0; i < 1024; ++i) {
        wchar_t ch = 0;
        if (!ChannelAClean::SafeReadField(textPtr, i * sizeof(wchar_t), ch)) return {};
        if (ch == L'\0') return std::wstring_view(reinterpret_cast<const wchar_t*>(textPtr), i);
    }
    return {};
}

bool ReadKindFlags(const LayerRef& layer, uint32_t& outFlags) noexcept {
    return layer.ptr != 0 && ChannelAClean::SafeReadField(layer.ptr, kOffKindFlags, outFlags);
}

bool IsLocked(const LayerRef& layer) noexcept { return ReadBit(layer.ptr, kOffLockBits, 0x01u); }
bool IsVisible(const LayerRef& layer) noexcept { return ReadBit(layer.ptr, kOffVisBits, 0x01u); }
bool IsMaskVisible(const LayerRef& layer) noexcept { return ReadBit(layer.ptr, kOffVisBits, 0x02u); }
bool IsClipped(const LayerRef& layer) noexcept { return ReadBit(layer.ptr, kOffClipBits, 0x01u); }
bool IsFolder(const LayerRef& layer) noexcept { return ReadBit(layer.ptr, kOffFolderBits, 0x01u); }
bool IsFolderExpanded(const LayerRef& layer) noexcept { return IsFolder(layer) && !ReadBit(layer.ptr, kOffFolderBits, 0x10u); }

bool IsAdjustment(const LayerRef& layer) noexcept {
    uint32_t flags = 0;
    return ReadKindFlags(layer, flags) && (flags & kKindAdjustmentBit) != 0;
}

uint16_t Opacity(const LayerRef& layer) noexcept {
    uint16_t raw = 0;
    if (!layer.ptr || !ChannelAClean::SafeReadField(layer.ptr, kOffOpacity, raw)) return 0;
    return static_cast<uint16_t>(raw & 0x01ffu);
}

bool AppendSelection(const LayerRef& layer) noexcept { return WriteBit(layer.ptr, kOffSelectBits, 0x01u, true); }
bool SetVisible(const LayerRef& layer, bool visible) noexcept { return WriteBit(layer.ptr, kOffVisBits, 0x01u, visible); }
bool SetMaskVisible(const LayerRef& layer, bool visible) noexcept { return WriteBit(layer.ptr, kOffVisBits, 0x02u, visible); }
bool SetLocked(const LayerRef& layer, bool locked) noexcept { return WriteBit(layer.ptr, kOffLockBits, 0x01u, locked); }
bool SetClipped(const LayerRef& layer, bool clipped) noexcept { return WriteBit(layer.ptr, kOffClipBits, 0x01u, clipped); }

bool SetFolderExpanded(const LayerRef& layer, bool expanded) noexcept {
    if (layer.ptr != 0 && layer.ptr == DocumentRoot().ptr) return true;
    return IsFolder(layer) && WriteBit(layer.ptr, kOffFolderBits, 0x10u, !expanded);
}

bool SetOpacity(const LayerRef& layer, uint16_t opacity) noexcept {
    if (!layer.ptr || opacity > 256u) return false;
    uint16_t raw = 0;
    if (!ChannelAClean::SafeReadField(layer.ptr, kOffOpacity, raw)) return false;
    const uint16_t updated = static_cast<uint16_t>((raw & 0xfe00u) | opacity);
    return ChannelAClean::SafeWrite(layer.ptr + kOffOpacity, &updated, sizeof(updated));
}

bool SelectOnly(const LayerRef& layer, bool selected) noexcept {
    if (!gHost.selectLayer || !IsValidHandle(layer) ||
        !ChannelAClean::SafeRange(layer.refCtrl + 8, sizeof(LONG), true)) {
        return false;
    }
    uintptr_t ctx[2]{};
    uintptr_t docCtrl = 0;
    if (!AcquireCommandContext(ctx, &docCtrl)) return false;
    if (!TryRetain(layer)) {
        InterlockedDecrement(reinterpret_cast<volatile LONG*>(docCtrl + 8));
        return false;
    }
    LayerRef mutableCopy = layer;
    reinterpret_cast<Fn4>(gHost.selectLayer)(
        ctx, &mutableCopy, reinterpret_cast<void*>(static_cast<uintptr_t>(selected ? 1u : 0u)), nullptr);
    return true;
}

bool DuplicateSelection() noexcept {
    uintptr_t ctx[2]{};
    if (!gHost.duplicate || !AcquireCommandContext(ctx)) return false;
    reinterpret_cast<Fn3>(gHost.duplicate)(ctx, nullptr, nullptr);
    return true;
}

bool CreateRasterLayer() noexcept {
    uintptr_t ctx[2]{};
    if (!gHost.createLayer || !AcquireCommandContext(ctx)) return false;
    reinterpret_cast<Fn1>(gHost.createLayer)(ctx);
    return true;
}

bool MergeSelectedLayers() noexcept {
    uintptr_t ctx[2]{};
    if (!gHost.mergeSelect || !AcquireCommandContext(ctx)) return false;
    reinterpret_cast<Fn1>(gHost.mergeSelect)(ctx);
    return true;
}

bool MoveSelectionUp() noexcept { return InvokeMoveCommand(gHost.moveUp); }
bool MoveSelectionDown() noexcept { return InvokeMoveCommand(gHost.moveDown); }

bool MergeLayerDown() noexcept {
    if (!gHost.mergeDown || !gHost.mergeDownPatch || !gHost.mergeDownOrigValid) return false;
    std::array<uint8_t, 5> curBytes{};
    if (!ChannelAClean::SafeRead(reinterpret_cast<uintptr_t>(gHost.mergeDownPatch), curBytes.data(), curBytes.size()) ||
        curBytes[0] != 0xe8u || curBytes != gHost.mergeDownOrigBytes) {
        CspPlus::CspPlusHost::Log("EffectsBatch", "MergeLayerDown patch bytes mismatch");
        return false;
    }
    const uint8_t skipDialog[5] = {0xb8u, 4u, 0u, 0u, 0u};
    ChannelAClean::ScopedCodePatch patch;
    if (!patch.Apply(reinterpret_cast<uintptr_t>(gHost.mergeDownPatch), skipDialog, sizeof(skipDialog))) {
        return false;
    }
    uintptr_t ctx[2]{};
    if (!AcquireCommandContext(ctx)) return false;
    reinterpret_cast<Fn3>(gHost.mergeDown)(ctx, reinterpret_cast<void*>(static_cast<uintptr_t>(1u)), nullptr);
    patch.Restore();
    return true;
}

bool IsEffectsFolderName(std::wstring_view name) noexcept {
    return name == L"EFFECTS" || name == L"Effects" || name == L"effects" || name == L"\x540e\x671f";
}

bool LocateEffectsFolder(const LayerRef& root, EffectsLocation& outLocation) {
    outLocation = {};
    if (!IsValidHandle(root)) return false;
    std::unordered_set<uintptr_t> visited;
    std::vector<LayerRef> ancestors;
    std::vector<int> path;

    std::function<int(const LayerRef&)> search = [&](const LayerRef& parent) -> int {
        if (!IsValidHandle(parent) || ancestors.size() > kMaxTreeDepth ||
            !visited.insert(parent.ptr).second || visited.size() > static_cast<size_t>(kMaxTreeNodes)) {
            return -1;
        }
        const int count = ChildCount(parent);
        if (count < 0 || count > kMaxTreeNodes) return -1;
        // Direct children at current depth take priority.
        for (int i = 0; i < count; ++i) {
            const LayerRef item = ChildTopDown(parent, i);
            if (!IsValidHandle(item)) return -1;
            if (i + 1 < count && IsFolder(item) && !IsLocked(item) &&
                ChildCount(item) > 0 && IsEffectsFolderName(Name(item))) {
                outLocation.effectsFolder = item;
                outLocation.parentFolder = parent;
                outLocation.effectsIndex = i;
                outLocation.ancestorFolders = ancestors;
                outLocation.parentPath = path;
                return 1;
            }
        }
        // Recurse into unlocked non-effects folders top-to-bottom.
        for (int i = 0; i < count; ++i) {
            const LayerRef item = ChildTopDown(parent, i);
            if (!IsFolder(item) || IsLocked(item) || IsEffectsFolderName(Name(item))) continue;
            ancestors.push_back(item);
            path.push_back(i);
            const int found = search(item);
            path.pop_back();
            ancestors.pop_back();
            if (found != 0) return found;
        }
        return 0;
    };

    return search(root) == 1;
}

bool BuildBatchPlan(const LayerRef& root, BatchPlan& outPlan) {
    outPlan = {};
    outPlan.documentRoot = root;
    if (!LocateEffectsFolder(root, outPlan.location)) return false;

    std::unordered_set<uintptr_t> visited;
    const int effectsIdx = outPlan.location.effectsIndex;

    std::function<bool(const LayerRef&, std::vector<int>)> collect =
        [&](const LayerRef& node, std::vector<int> relPath) -> bool {
        if (!IsValidHandle(node) || relPath.size() > kMaxTreeDepth || !visited.insert(node.ptr).second) {
            return false;
        }
        uint32_t kind = 0;
        if (!ReadKindFlags(node, kind)) return false;
        if (kind & kKindNonDuplicatableMask) {
            CspPlus::CspPlusHost::Logf("EffectsBatch",
                "Skipping non-duplicatable layer=%p kind=0x%08x",
                reinterpret_cast<void*>(node.ptr), kind);
            return true;
        }
        if (IsLocked(node) || IsAdjustment(node)) return true;

        if (IsFolder(node)) {
            outPlan.savedFolders.push_back({node, IsFolderExpanded(node)});
            const int childCount = ChildCount(node);
            for (int i = 0; i < childCount; ++i) {
                auto nextPath = relPath;
                nextPath.push_back(i);
                if (!collect(ChildTopDown(node, i), std::move(nextPath))) return false;
            }
        } else {
            uint64_t moves = 0;
            for (const int step : relPath) moves += static_cast<uint64_t>(step) + 1ULL;
            const uint64_t baseline = static_cast<uint64_t>(effectsIdx) + 1ULL;
            moves = (moves > baseline) ? (moves - baseline) : 0ULL;
            if (moves > kMaxMovesPerLayer ||
                outPlan.plannedMoves + moves > kMaxTotalMoves ||
                outPlan.targetLayers.size() >= kMaxTargetLayers) {
                return false;
            }
            outPlan.plannedMoves += moves;
            outPlan.targetPaths.push_back(std::move(relPath));
            outPlan.targetLayers.push_back(node);
        }
        return true;
    };

    const int siblingCount = ChildCount(outPlan.location.parentFolder);
    for (int i = effectsIdx + 1; i < siblingCount; ++i) {
        if (!collect(ChildTopDown(outPlan.location.parentFolder, i), {i})) {
            outPlan.targetPaths.clear();
            outPlan.targetLayers.clear();
            outPlan.budgetExceeded = true;
            return false;
        }
    }

    // Bottom-to-top execution preserves indices of all remaining unprocessed layers.
    std::reverse(outPlan.targetPaths.begin(), outPlan.targetPaths.end());
    std::reverse(outPlan.targetLayers.begin(), outPlan.targetLayers.end());

    auto recordFolder = [&](const LayerRef& candidate) {
        if (!IsFolder(candidate)) return;
        const bool exists = std::any_of(outPlan.savedFolders.begin(), outPlan.savedFolders.end(),
            [&](const FolderSnapshot& s) { return s.folder.ptr == candidate.ptr; });
        if (!exists) outPlan.savedFolders.push_back({candidate, IsFolderExpanded(candidate)});
    };
    for (int i = 0; i < siblingCount; ++i) recordFolder(ChildTopDown(outPlan.location.parentFolder, i));
    for (const auto& anc : outPlan.location.ancestorFolders) recordFolder(anc);
    return true;
}

} // namespace CspPlusEffects::LayerOps
