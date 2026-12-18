#pragma once
/*
 * LayerTreeTraverser.h — Clean-Room Host Layer Tree Handle, Property Access & Traversal
 *
 * Zero legacy dependencies. Uses only CspPlusCoreApi.h and ChannelAProfileRuntime.h.
 */

#include <cstdint>
#include <string_view>
#include <vector>

namespace CspPlusEffects {

// Binary layout matches host std::shared_ptr<Layer> (16 bytes on x64).
struct LayerRef {
    uintptr_t ptr = 0;
    uintptr_t refCtrl = 0;

    bool IsNull() const noexcept { return ptr == 0; }
    bool SameAs(const LayerRef& other) const noexcept {
        return ptr == other.ptr && refCtrl == other.refCtrl;
    }
};
static_assert(sizeof(LayerRef) == 16, "LayerRef must match 16-byte host shared_ptr ABI");

struct FolderSnapshot {
    LayerRef folder;
    bool wasExpanded = false;
};

struct EffectsLocation {
    LayerRef effectsFolder;
    LayerRef parentFolder;
    int effectsIndex = -1;
    std::vector<LayerRef> ancestorFolders;
    std::vector<int> parentPath;
};

struct BatchPlan {
    LayerRef documentRoot;
    EffectsLocation location;
    std::vector<std::vector<int>> targetPaths;
    std::vector<LayerRef> targetLayers;
    std::vector<FolderSnapshot> savedFolders;
    uint64_t plannedMoves = 0;
    bool budgetExceeded = false;
};

namespace LayerOps {

void Init() noexcept;
bool IsReady() noexcept;

// Document-scoped queries (safe against unreadable/expired host pointers).
LayerRef ActiveLayer() noexcept;
LayerRef DocumentRoot() noexcept;
void* ActiveHostModel() noexcept;

// Validation & refcount helpers.
bool IsValidHandle(const LayerRef& layer) noexcept;
bool TryRetain(const LayerRef& layer) noexcept;

// Child traversal (bottom-to-top native order and top-to-bottom UI order).
int ChildCount(const LayerRef& folder) noexcept;
LayerRef ChildBottomUp(const LayerRef& folder, int index) noexcept;
LayerRef ChildTopDown(const LayerRef& folder, int index) noexcept;

// Layer metadata & state accessors.
std::wstring_view Name(const LayerRef& layer) noexcept;
bool ReadKindFlags(const LayerRef& layer, uint32_t& outFlags) noexcept;
bool IsLocked(const LayerRef& layer) noexcept;
bool IsVisible(const LayerRef& layer) noexcept;
bool IsMaskVisible(const LayerRef& layer) noexcept;
bool IsClipped(const LayerRef& layer) noexcept;
bool IsFolder(const LayerRef& layer) noexcept;
bool IsFolderExpanded(const LayerRef& layer) noexcept;
bool IsAdjustment(const LayerRef& layer) noexcept;
uint16_t Opacity(const LayerRef& layer) noexcept;

// Safe in-place state mutators.
bool AppendSelection(const LayerRef& layer) noexcept;
bool SetVisible(const LayerRef& layer, bool visible) noexcept;
bool SetMaskVisible(const LayerRef& layer, bool visible) noexcept;
bool SetLocked(const LayerRef& layer, bool locked) noexcept;
bool SetClipped(const LayerRef& layer, bool clipped) noexcept;
bool SetFolderExpanded(const LayerRef& layer, bool expanded) noexcept;
bool SetOpacity(const LayerRef& layer, uint16_t opacity) noexcept;

// Synchronous host layer-stack commands.
bool SelectOnly(const LayerRef& layer, bool selected = true) noexcept;
bool DuplicateSelection() noexcept;
bool CreateRasterLayer() noexcept;
bool MergeSelectedLayers() noexcept;
bool MoveSelectionUp() noexcept;
bool MoveSelectionDown() noexcept;
bool MergeLayerDown() noexcept;

// Pure tree-planning helpers (usable directly in unit tests).
bool IsEffectsFolderName(std::wstring_view name) noexcept;
bool LocateEffectsFolder(const LayerRef& root, EffectsLocation& outLocation);
bool BuildBatchPlan(const LayerRef& root, BatchPlan& outPlan);

} // namespace LayerOps

} // namespace CspPlusEffects
