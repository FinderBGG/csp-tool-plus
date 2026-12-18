#pragma once
#include <cstddef>
#include <cstdint>
#include <array>

namespace ColorPreviewDebounceMath {

inline constexpr uint32_t kDefaultDebounceMs = 55u;
inline constexpr size_t kMaxPendingViews = 8u;

enum class Action : uint8_t {
    PassThrough = 0,
    DeferAndArmTimer = 1,
};

// Pure state machine for trailing-edge coalescing of by-value shared_ptr view
// preview refresh requests. Guarantees:
// 1. Duplicate calls for the same view key replace the previous handle and
//    return it for immediate refcount release (zero leaks).
// 2. If capacity is full for a novel view key, returns PassThrough so no
//    update is ever dropped.
// 3. Flush drains all pending entries in FIFO order so each distinct view
//    refreshes exactly once after the burst settles.
template <typename Handle>
class PendingCoalescer {
public:
    struct EnqueueResult {
        Action action = Action::PassThrough;
        bool replacedOld = false;
        Handle oldHandle{};
    };

    EnqueueResult Enqueue(uintptr_t key, Handle handle, bool active, bool inFlush) noexcept {
        EnqueueResult res{};
        if (!active || inFlush || key == 0) {
            res.action = Action::PassThrough;
            return res;
        }
        for (size_t i = 0; i < count_; ++i) {
            if (keys_[i] == key) {
                res.action = Action::DeferAndArmTimer;
                res.replacedOld = true;
                res.oldHandle = handles_[i];
                handles_[i] = handle;
                ++coalesced_;
                return res;
            }
        }
        if (count_ >= kMaxPendingViews) {
            res.action = Action::PassThrough;
            return res;
        }
        keys_[count_] = key;
        handles_[count_] = handle;
        ++count_;
        ++scheduled_;
        res.action = Action::DeferAndArmTimer;
        return res;
    }

    size_t Drain(Handle* outHandles, size_t maxOut) noexcept {
        const size_t n = (count_ < maxOut) ? count_ : maxOut;
        for (size_t i = 0; i < n; ++i) {
            outHandles[i] = handles_[i];
            handles_[i] = Handle{};
            keys_[i] = 0;
        }
        if (n < count_) {
            const size_t rem = count_ - n;
            for (size_t i = 0; i < rem; ++i) {
                keys_[i] = keys_[n + i];
                handles_[i] = handles_[n + i];
                keys_[n + i] = 0;
                handles_[n + i] = Handle{};
            }
            count_ = rem;
        } else {
            count_ = 0;
        }
        flushes_ += n;
        return n;
    }

    size_t PendingCount() const noexcept { return count_; }
    uint64_t ScheduledCount() const noexcept { return scheduled_; }
    uint64_t CoalescedCount() const noexcept { return coalesced_; }
    uint64_t FlushedCount() const noexcept { return flushes_; }

private:
    std::array<uintptr_t, kMaxPendingViews> keys_{};
    std::array<Handle, kMaxPendingViews> handles_{};
    size_t count_ = 0;
    uint64_t scheduled_ = 0;
    uint64_t coalesced_ = 0;
    uint64_t flushes_ = 0;
};

} // namespace ColorPreviewDebounceMath
