#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

// Pure, host-independent logic for Approach B (non-destructive side-table
// blend-mode hover preview on CSP < 5.2.0, mirroring CSP 5.2.0's exact
// GetEffectiveCompositeMode + IsThroughMode semantics without mutating
// Layer::compositeMode at +0x1a4).
namespace BlendModePreviewMath {

inline constexpr int32_t kModeThrough = 0x1e; // Folder "穿过" (Through) mode enum
inline constexpr size_t kPwViewChildrenHeadOffset = 0x38;
inline constexpr size_t kPwViewChildrenSizeOffset = 0x40;

// Walks a PWView subtree whose children are stored in MSVC std::list<shared_ptr<PWView>>
// (head sentinel ptr at +0x38, element count at +0x40; each list node has next at +0x00
// and shared_ptr<PWView>::_Ptr at +0x10). Used to unwrap the inner PWListBox when
// PWPopupButton::ShowPopupMenu wraps it inside PWScrollView -> viewport -> PWListBox.
template <class ReadableFn>
inline void* FindViewByVtable(
    void* view,
    uintptr_t expectedVtable,
    ReadableFn&& readable,
    int maxDepth = 8,
    size_t maxChildrenPerNode = 64) noexcept
{
    if (!view || maxDepth < 0 || !readable(view, sizeof(void*))) return nullptr;
    if (*reinterpret_cast<const uintptr_t*>(view) == expectedVtable) return view;
    if (maxDepth == 0) return nullptr;
    if (!readable(view, kPwViewChildrenSizeOffset + sizeof(size_t))) return nullptr;
    const auto* bytes = static_cast<const unsigned char*>(view);
    void* head = *reinterpret_cast<void* const*>(bytes + kPwViewChildrenHeadOffset);
    const size_t count = *reinterpret_cast<const size_t*>(bytes + kPwViewChildrenSizeOffset);
    if (!head || count == 0 || count > maxChildrenPerNode || !readable(head, 0x10)) return nullptr;
    void* node = *reinterpret_cast<void* const*>(head);
    for (size_t i = 0; i < count && node && node != head; ++i) {
        if (!readable(node, 0x20)) break;
        const auto* nbytes = static_cast<const unsigned char*>(node);
        void* child = *reinterpret_cast<void* const*>(nbytes + 0x10);
        if (child && child != view) {
            if (void* found = FindViewByVtable(child, expectedVtable, readable, maxDepth - 1, maxChildrenPerNode)) {
                return found;
            }
        }
        node = *reinterpret_cast<void* const*>(nbytes);
    }
    return nullptr;
}

inline bool NeedsFolderTreeRebuild(
    bool isFolder,
    int32_t oldMode,
    int32_t newMode,
    int32_t throughMode = kModeThrough) noexcept
{
    if (!isFolder) return false;
    return (oldMode == throughMode) != (newMode == throughMode);
}

inline bool IsCompositorReturnAddress(
    uintptr_t returnAddress,
    uintptr_t hostBase,
    const uint32_t* compositorReturnPcs,
    size_t count) noexcept
{
    if (!compositorReturnPcs || count == 0 || returnAddress < hostBase) return false;
    const uintptr_t delta = returnAddress - hostBase;
    if (delta > 0xFFFFFFFFull) return false;
    const uint32_t rva = static_cast<uint32_t>(delta);
    for (size_t i = 0; i < count; ++i) {
        if (compositorReturnPcs[i] == rva) return true;
    }
    return false;
}

struct PreviewEntry {
    const void* layer = nullptr;
    int32_t previewMode = 0;
    int32_t originalMode = 0;
    bool isFolder = false;
};

class PreviewTable {
public:
    void Set(const std::vector<PreviewEntry>& entries) {
        entries_ = entries;
        ++generation_;
    }

    void Clear() noexcept {
        if (!entries_.empty()) {
            entries_.clear();
            ++generation_;
        }
    }

    bool Empty() const noexcept { return entries_.empty(); }
    size_t Size() const noexcept { return entries_.size(); }
    uint64_t Generation() const noexcept { return generation_; }

    bool Lookup(const void* layer, int32_t& modeOut) const noexcept {
        if (!layer || entries_.empty()) return false;
        for (const auto& e : entries_) {
            if (e.layer == layer) {
                modeOut = e.previewMode;
                return true;
            }
        }
        return false;
    }

private:
    std::vector<PreviewEntry> entries_;
    uint64_t generation_ = 0;
};

enum class HoverAction : uint8_t {
    NoOp = 0,
    ApplyPreview = 1,
    RestoreOriginal = 2,
};

struct HoverDecision {
    HoverAction action = HoverAction::NoOp;
    int32_t targetMode = -1;
    int32_t previousEffectiveMode = -1; // -1 means original mode was in effect
};

class HoverStateMachine {
public:
    void BeginSession() noexcept {
        sessionOpen_ = true;
        committedByNative_ = false;
        lastAppliedIdx_ = -1;
        lastAppliedMode_ = -1;
    }

    bool SessionOpen() const noexcept { return sessionOpen_; }
    bool IsPreviewing() const noexcept { return sessionOpen_ && lastAppliedMode_ >= 0; }
    int32_t LastAppliedIndex() const noexcept { return lastAppliedIdx_; }
    int32_t LastAppliedMode() const noexcept { return lastAppliedMode_; }
    bool CommittedByNative() const noexcept { return committedByNative_; }

    HoverDecision OnHoverIndex(int32_t idx, const int32_t* modes, size_t modeCount) noexcept {
        HoverDecision d{};
        if (!sessionOpen_) return d;
        if (idx < 0) {
            if (lastAppliedMode_ >= 0) {
                d.action = HoverAction::RestoreOriginal;
                d.previousEffectiveMode = lastAppliedMode_;
                lastAppliedIdx_ = -1;
                lastAppliedMode_ = -1;
            }
            return d;
        }
        if (!modes || static_cast<size_t>(idx) >= modeCount) return d;
        const int32_t mode = modes[idx];
        if (mode == lastAppliedMode_ && idx == lastAppliedIdx_) {
            return d;
        }
        if (mode == lastAppliedMode_) {
            lastAppliedIdx_ = idx;
            return d;
        }
        d.action = HoverAction::ApplyPreview;
        d.targetMode = mode;
        d.previousEffectiveMode = lastAppliedMode_;
        lastAppliedIdx_ = idx;
        lastAppliedMode_ = mode;
        return d;
    }

    // Called immediately BEFORE CSP's native SetActiveLayersCompositeMode runs.
    // Returns true if preview state was active and must be cleared from the
    // compositor side-table prior to native commit.
    bool OnNativeCommitBegin(int32_t* previousModeOut = nullptr) noexcept {
        if (!sessionOpen_) return false;
        committedByNative_ = true;
        const bool wasPreviewing = (lastAppliedMode_ >= 0);
        if (previousModeOut) *previousModeOut = lastAppliedMode_;
        lastAppliedIdx_ = -1;
        lastAppliedMode_ = -1;
        return wasPreviewing;
    }

    // Called when the popup window closes (Esc, click outside, focus loss, or
    // after native commit). Returns true iff canvas needs a cancel-restore
    // invalidation + redraw because the user did not commit.
    bool OnPopupClosed(int32_t* previousModeOut = nullptr) noexcept {
        if (!sessionOpen_) return false;
        const bool needCancelRedraw = (!committedByNative_ && lastAppliedMode_ >= 0);
        if (previousModeOut) *previousModeOut = lastAppliedMode_;
        sessionOpen_ = false;
        committedByNative_ = false;
        lastAppliedIdx_ = -1;
        lastAppliedMode_ = -1;
        return needCancelRedraw;
    }

private:
    bool sessionOpen_ = false;
    bool committedByNative_ = false;
    int32_t lastAppliedIdx_ = -1;
    int32_t lastAppliedMode_ = -1;
};

} // namespace BlendModePreviewMath
