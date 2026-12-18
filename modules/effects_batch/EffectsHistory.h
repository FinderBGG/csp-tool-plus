#pragma once
/*
 * EffectsHistory.h — Synchronous Document-Scoped Native Compound Undo Transaction
 *
 * 100% self-authored module migrated cleanly onto CspPlusCoreApi.h + LayerRef.
 */

#include <memory>
#include <string>
#include <vector>
#include "LayerTreeTraverser.h"

namespace CspPlusEffects {

class EffectsHistory {
public:
    EffectsHistory();
    ~EffectsHistory();
    EffectsHistory(const EffectsHistory&) = delete;
    EffectsHistory& operator=(const EffectsHistory&) = delete;

    static bool Init() noexcept;
    bool Begin(LayerRef root);
    bool Commit();
    bool Checkpoint(const std::wstring& description);
    // The rendered temporary is immediately above its unchanged carrier.
    // parentPath uses top-to-bottom child indexes relative to Begin's root.
    bool ReplacePixels(LayerRef destination, LayerRef source,
                       const std::vector<int>& parentPath, int sourceIndex);
    bool DeleteTemporary(LayerRef layer, LayerRef carrier,
                         const std::vector<int>& parentPath, int sourceIndex);
    bool Rollback();
    bool Active() const noexcept;

private:
    struct State;
    std::unique_ptr<State> state;
};

} // namespace CspPlusEffects
