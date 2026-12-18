#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

// Pure host-independent state-machine logic for excluding hidden canvas
// rotate/flip undo commands from CSP's History panel and maxUndoCount limit
// without ever breaking pixel/coordinate consistency during Undo/Redo.
namespace HistoryMath {

inline constexpr size_t kDefaultMaxHiddenCap = 512;

struct PushEvictionPlan {
    bool overrideMaxUndo = false;
    int32_t tempMaxUndo = 0;
    // Exact number of oldest active nodes [0 .. frontEvictCount) that
    // PWUndoStack::Push will pop from the front of the list before appending.
    size_t frontEvictCount = 0;
};

// `activeIsHidden` lists nodes in the active undo portion [head->next .. cur)
// in chronological order (index 0 = oldest, back() = newest before cursor).
// After PWUndoStack::Push erases any redo tail [cur .. head), stack->size
// equals activeIsHidden.size().
//
// Stock PWUndoStack::Push eviction semantics (verified in CSP 5.1.5 0x1d4ea20):
//   if (maxUndo > 0) {
//       while ((int)size >= maxUndo) {
//           if ((int)size == maxUndo) baseLabel = front().name;
//           pop_front();
//       }
//   }
//   push_back(incoming);
//
// Key invariant:
// - When evicting real commands because realCount >= baseMaxUndo, the LAST
//   evicted node is guaranteed to be a REAL (non-hidden) command, so CSP's
//   native `size == tempMaxUndo` check copies THAT real command's name into
//   `baseLabel` — never overwriting `baseLabel` with a hidden rotate/flip!
inline PushEvictionPlan PlanPushEviction(
    const std::vector<bool>& activeIsHidden,
    int32_t baseMaxUndo,
    bool incomingIsHidden,
    size_t maxHiddenCap = kDefaultMaxHiddenCap) noexcept
{
    PushEvictionPlan plan{};
    // baseMaxUndo <= 0 means undo disabled (0) or unlimited (-1); never override.
    if (baseMaxUndo <= 0) {
        return plan;
    }

    const size_t activeCount = activeIsHidden.size();
    size_t hiddenCount = 0;
    for (bool h : activeIsHidden) {
        if (h) ++hiddenCount;
    }
    const size_t realCount = activeCount - hiddenCount;
    const size_t cap = (maxHiddenCap == 0) ? 1 : maxHiddenCap;

    if (incomingIsHidden) {
        // Hidden canvas rotate/flip must NEVER evict real steps unless the
        // safety cap on hidden nodes is exceeded.
        if (hiddenCount < cap) {
            plan.overrideMaxUndo = true;
            plan.frontEvictCount = 0;
            plan.tempMaxUndo = static_cast<int32_t>(
                (std::min)(activeCount + 1, static_cast<size_t>(INT32_MAX)));
            return plan;
        }
        // Safety cap reached: evict oldest nodes through the first hidden node
        // (or 1 node) so hiddenCount drops below cap.
        size_t evict = 0;
        for (size_t i = 0; i < activeCount; ++i) {
            ++evict;
            if (activeIsHidden[i]) break;
        }
        if (evict == 0 && activeCount > 0) evict = 1;
        plan.overrideMaxUndo = true;
        plan.frontEvictCount = evict;
        const size_t remainingAfterPop = activeCount - evict;
        plan.tempMaxUndo = static_cast<int32_t>(
            (std::min)(remainingAfterPop + 1, static_cast<size_t>(INT32_MAX)));
        return plan;
    }

    // Incoming is a REAL (non-hidden) command.
    const size_t maxReal = static_cast<size_t>(baseMaxUndo);
    if (realCount < maxReal) {
        // Real count is below limit: do NOT evict any node even if hidden flips
        // pushed activeCount >= baseMaxUndo!
        if (activeCount >= maxReal) {
            plan.overrideMaxUndo = true;
            plan.frontEvictCount = 0;
            plan.tempMaxUndo = static_cast<int32_t>(
                (std::min)(activeCount + 1, static_cast<size_t>(INT32_MAX)));
        }
        return plan;
    }

    // realCount >= maxReal: evict oldest nodes up through the
    // (realCount - maxReal + 1)-th REAL node (inclusive).
    const size_t needEvictReal = realCount - maxReal + 1;
    size_t seenReal = 0;
    size_t evict = 0;
    for (size_t i = 0; i < activeCount; ++i) {
        ++evict;
        if (!activeIsHidden[i]) {
            ++seenReal;
            if (seenReal >= needEvictReal) break;
        }
    }
    plan.overrideMaxUndo = true;
    plan.frontEvictCount = evict;
    const size_t remainingAfterPop = activeCount - evict;
    plan.tempMaxUndo = static_cast<int32_t>(
        (std::min)(remainingAfterPop + 1, static_cast<size_t>(INT32_MAX)));
    return plan;
}

inline bool HasVisibleEntry(const std::vector<bool>& entriesIsHidden) noexcept {
    for (bool h : entriesIsHidden) {
        if (!h) return true;
    }
    return false;
}

inline size_t CountVisibleEntries(const std::vector<bool>& entriesIsHidden) noexcept {
    size_t count = 0;
    for (bool h : entriesIsHidden) {
        if (!h) ++count;
    }
    return count;
}

// `activeIsHidden`: oldest [0] .. newest [size-1] before cursor.
// Returns 0-based index into `activeIsHidden` for the `idx1Based`-th visible
// undo step counting backward from newest, or -1 if out of range.
inline int ResolveVisibleUndoIndex(
    const std::vector<bool>& activeIsHidden,
    int idx1Based) noexcept
{
    if (idx1Based <= 0 || activeIsHidden.empty()) return -1;
    int seen = 0;
    for (size_t rev = activeIsHidden.size(); rev > 0; --rev) {
        const size_t idx = rev - 1;
        if (!activeIsHidden[idx]) {
            ++seen;
            if (seen == idx1Based) return static_cast<int>(idx);
        }
    }
    return -1;
}

// `redoIsHidden`: first redoable [0] .. last redoable [size-1] at/after cursor.
// Returns 0-based index into `redoIsHidden` for the `idx1Based`-th visible
// redo step counting forward from cursor, or -1 if out of range.
inline int ResolveVisibleRedoIndex(
    const std::vector<bool>& redoIsHidden,
    int idx1Based) noexcept
{
    if (idx1Based <= 0 || redoIsHidden.empty()) return -1;
    int seen = 0;
    for (size_t i = 0; i < redoIsHidden.size(); ++i) {
        if (!redoIsHidden[i]) {
            ++seen;
            if (seen == idx1Based) return static_cast<int>(i);
        }
    }
    return -1;
}

// Compute exact raw `PWUndoStack::StepBack` count needed to undo `visibleSteps`
// visible commands without leaving the canvas in an inconsistent orientation.
// Stops immediately after the `visibleSteps`-th real command (or after the last
// available real command if fewer than `visibleSteps` exist; returns 0 if there
// are NO real commands before cursor, so dangling leading hidden flips are NOT
// undone by Ctrl+Z).
inline int PlanUndoRawSteps(
    const std::vector<bool>& activeIsHidden,
    int visibleSteps) noexcept
{
    if (visibleSteps <= 0 || activeIsHidden.empty()) return 0;
    int raw = 0;
    int real = 0;
    int lastRealRaw = 0;
    for (size_t rev = activeIsHidden.size(); rev > 0; --rev) {
        const size_t idx = rev - 1;
        ++raw;
        if (!activeIsHidden[idx]) {
            ++real;
            lastRealRaw = raw;
            if (real >= visibleSteps) return raw;
        }
    }
    return lastRealRaw;
}

// Symmetric raw `PWUndoStack::StepForward` count needed to redo `visibleSteps`
// visible commands. Returns 0 if no real command exists in redo tail.
inline int PlanRedoRawSteps(
    const std::vector<bool>& redoIsHidden,
    int visibleSteps) noexcept
{
    if (visibleSteps <= 0 || redoIsHidden.empty()) return 0;
    int raw = 0;
    int real = 0;
    int lastRealRaw = 0;
    for (size_t i = 0; i < redoIsHidden.size(); ++i) {
        ++raw;
        if (!redoIsHidden[i]) {
            ++real;
            lastRealRaw = raw;
            if (real >= visibleSteps) return raw;
        }
    }
    return lastRealRaw;
}

} // namespace HistoryMath
