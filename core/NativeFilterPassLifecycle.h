#pragma once
/*
 * NativeFilterPassLifecycle.h — Per-Prepare Backend Pinning (R04),
 * Prepare-Owned Monotonic Generation & Ownership Guard (P04),
 * 3-State Dirty-Abort Protection (R03), and
 * RAII SRW Exception-Safe State Registry (R10) for NativeFilterPassModule.
 */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <new>
#include <unordered_map>

namespace NativeFilterPassLifecycle {

struct ScopedSrwExclusive {
    SRWLOCK* lock;
    explicit ScopedSrwExclusive(SRWLOCK& l) noexcept : lock(&l) { AcquireSRWLockExclusive(lock); }
    ~ScopedSrwExclusive() noexcept { ReleaseSRWLockExclusive(lock); }
    ScopedSrwExclusive(const ScopedSrwExclusive&) = delete;
    ScopedSrwExclusive& operator=(const ScopedSrwExclusive&) = delete;
};

struct ScopedSrwShared {
    SRWLOCK* lock;
    explicit ScopedSrwShared(SRWLOCK& l) noexcept : lock(&l) { AcquireSRWLockShared(lock); }
    ~ScopedSrwShared() noexcept { ReleaseSRWLockShared(lock); }
    ScopedSrwShared(const ScopedSrwShared&) = delete;
    ScopedSrwShared& operator=(const ScopedSrwShared&) = delete;
};

// R03 / P04: Canonical GPU execution outcome codes matching NativePassExecResult in NativeFilterPassApi.h.
inline constexpr int kExecRcSuccess           =  1;
inline constexpr int kExecRcFallbackUntouched =  0;
inline constexpr int kExecRcFallbackRestored  = -1;
inline constexpr int kExecRcDirtyAbort        = -2;
inline constexpr int kExecRcCancelled         = -3;
inline constexpr int kExecRcCancelledDirty    = -4;

// R04 + R03: Execution backend is pinned for the entire Prepare -> ExecuteStep* -> Reset lifecycle.
// Once a pass begins executing on CPU (either prepared on CPU or step-1 clean/restored GPU fallback),
// subsequent ExecuteStep calls NEVER switch back to GPU until Reset() or a new Prepare().
// If a GPU write fails AND rollback restore fails (DirtyAborted), CPU fallback is FORBIDDEN.
enum class PassBackend : uint8_t {
    Unprepared   = 0,
    GpuPending   = 1, // Prepare deferred; eligible for single-shot GPU attempt on first step
    GpuDone      = 2, // Single-shot GPU pass completed successfully
    CpuPinned    = 3, // Pinned to native CPU path until Reset() or next Prepare()
    DirtyAborted = 4, // R03: Destination target dirty after restore failure; CPU fallback FORBIDDEN
};

struct PassInstanceState {
    PassBackend backend = PassBackend::Unprepared;
    bool        deferredPrepare = false;
    uint64_t    generation = 0;   // P04: Strictly monotonic epoch assigned per OnPrepare
    uintptr_t   ownerToken = 0;   // P04: Optional target/context ownership binding
};

class PassLifecycleRegistry {
public:
    PassLifecycleRegistry() = default;

    // Optional test hook to inject std::bad_alloc during state map insertion (R10).
    void SetInjectAllocFailureForTests(bool enable) noexcept {
        ScopedSrwExclusive lk(lock_);
        injectAllocFailure_ = enable;
    }

    // Prepare phase: assigns a fresh monotonic generation epoch and decides whether to defer
    // native Prepare for GPU or pin immediately to CPU.
    // Returns true if native Prepare is deferred (GPU candidate stored safely),
    // or false if caller MUST execute origPrepare(self, ctx) immediately on CPU.
    // Never throws across host callback boundaries (R10).
    bool OnPrepare(void* self, bool wantGpu, uintptr_t ownerToken = 0, uint64_t* outGeneration = nullptr) noexcept {
        const uint64_t gen = nextGeneration_.fetch_add(1u, std::memory_order_acq_rel) + 1u;
        if (outGeneration) *outGeneration = gen;
        try {
            ScopedSrwExclusive lk(lock_);
            if (wantGpu) {
                if (injectAllocFailure_) {
                    throw std::bad_alloc();
                }
                states_[self] = PassInstanceState{ PassBackend::GpuPending, true, gen, ownerToken };
                return true;
            }
            if (injectAllocFailure_) {
                auto it = states_.find(self);
                if (it != states_.end()) {
                    it->second = PassInstanceState{ PassBackend::CpuPinned, false, gen, ownerToken };
                }
                return false;
            }
            states_[self] = PassInstanceState{ PassBackend::CpuPinned, false, gen, ownerToken };
            return false;
        } catch (...) {
            // R10: Allocation failed before any GPU writeback; invalidate any stale GPU entry and fall back to CPU.
            try {
                ScopedSrwExclusive lk(lock_);
                auto it = states_.find(self);
                if (it != states_.end()) {
                    it->second = PassInstanceState{ PassBackend::CpuPinned, false, gen, ownerToken };
                }
            } catch (...) {
            }
            return false;
        }
    }

    // Reset or Destroy phase: clears per-instance state so any in-flight older epoch sees
    // cancellation and a fresh Prepare gets a brand-new monotonic generation (P04).
    // Never throws across host callback boundaries (R10).
    void OnResetOrDestroy(void* self, uint64_t* outPrevGeneration = nullptr) noexcept {
        if (outPrevGeneration) *outPrevGeneration = 0;
        try {
            ScopedSrwExclusive lk(lock_);
            auto it = states_.find(self);
            if (it != states_.end()) {
                if (outPrevGeneration) *outPrevGeneration = it->second.generation;
                states_.erase(it);
            }
        } catch (...) {
        }
    }

    void ClearAll() noexcept {
        try {
            ScopedSrwExclusive lk(lock_);
            states_.clear();
        } catch (...) {
        }
    }

    PassInstanceState Lookup(void* self) const noexcept {
        try {
            ScopedSrwShared lk(lock_);
            auto it = states_.find(self);
            if (it != states_.end()) {
                return it->second;
            }
        } catch (...) {
        }
        return PassInstanceState{ PassBackend::CpuPinned, false, 0, 0 };
    }

    // P04: Verifies that (self, generation, ownerToken) is still the active live epoch.
    bool IsEpochCurrent(void* self, uint64_t generation, uintptr_t ownerToken = 0) const noexcept {
        if (generation == 0) return false;
        try {
            ScopedSrwShared lk(lock_);
            auto it = states_.find(self);
            if (it == states_.end()) return false;
            if (it->second.generation != generation) return false;
            if (ownerToken != 0 && it->second.ownerToken != 0 && it->second.ownerToken != ownerToken) {
                return false;
            }
            return true;
        } catch (...) {
            return false;
        }
    }

    // R03 + R04 + R10 + P04: Generation-validated, 3-state result-aware ExecuteStep dispatcher.
    // runGpuEx receives (uint64_t prepareGeneration) and returns NativePassExecResult (1 / 0 / -1 / -2 / -3 / -4).
    template <typename ShouldUseGpuFn, typename RunGpuExFn, typename OrigPrepareFn, typename OrigExecuteFn, typename MarkProgressDoneFn>
    int DispatchExecuteStepEx(
        void* self,
        uintptr_t ownerToken,
        ShouldUseGpuFn&& shouldUseGpu,
        RunGpuExFn&& runGpuEx,
        OrigPrepareFn&& origPrepare,
        OrigExecuteFn&& origExecute,
        MarkProgressDoneFn&& markProgressDone) noexcept
    {
        const PassInstanceState st = Lookup(self);

        if (st.backend == PassBackend::DirtyAborted) {
            // R03: Destination canvas is dirty from an unrecoverable writeback failure;
            // FORBIDDEN to run native CPU fallback or claim progress completion!
            return 0;
        }

        if (st.backend == PassBackend::GpuDone) {
            if (ownerToken != 0 && st.ownerToken != 0 && st.ownerToken != ownerToken) {
                staleCancels_.fetch_add(1u, std::memory_order_relaxed);
                return 0;
            }
            markProgressDone();
            return 0;
        }

        // R04: Only GpuPending (never CpuPinned, DirtyAborted, or Unprepared) may attempt GPU!
        if (st.backend == PassBackend::GpuPending) {
            const uint64_t capturedGen = st.generation;
            const uintptr_t capturedOwner = (ownerToken != 0) ? ownerToken : st.ownerToken;
            if (ownerToken != 0 && st.ownerToken != 0 && st.ownerToken != ownerToken) {
                staleCancels_.fetch_add(1u, std::memory_order_relaxed);
                return 0;
            }

            int gpuRc = kExecRcFallbackUntouched;
            try {
                if (shouldUseGpu()) {
                    gpuRc = runGpuEx(capturedGen);
                }
            } catch (...) {
                gpuRc = kExecRcFallbackUntouched;
            }

            // P04: Re-verify generation & ownership under exclusive lock BEFORE mutating state,
            // marking done, or triggering CPU fallback! If Reset/Destroy/new Prepare happened
            // re-entrantly or concurrently during runGpuEx, treat this completion as cancelled!
            bool stillCurrent = false;
            bool needDeferredPrepare = false;
            try {
                ScopedSrwExclusive lk(lock_);
                auto it = states_.find(self);
                if (it != states_.end() &&
                    it->second.generation == capturedGen &&
                    (capturedOwner == 0 || it->second.ownerToken == 0 || it->second.ownerToken == capturedOwner)) {
                    stillCurrent = true;
                    if (gpuRc == kExecRcSuccess) {
                        it->second.backend = PassBackend::GpuDone;
                        it->second.deferredPrepare = false;
                    } else if (gpuRc == kExecRcDirtyAbort || gpuRc == kExecRcCancelledDirty) {
                        it->second.backend = PassBackend::DirtyAborted;
                        it->second.deferredPrepare = false;
                    } else if (gpuRc == kExecRcCancelled) {
                        // Cancelled cleanly without dirtying target; do not mark GpuDone or retry CPU as a failure.
                    } else {
                        // Clean untouched (0) or 100% restored (-1): permanently pin this Prepare lifecycle to CPU!
                        needDeferredPrepare = it->second.deferredPrepare;
                        it->second.backend = PassBackend::CpuPinned;
                        it->second.deferredPrepare = false;
                    }
                }
            } catch (...) {
                stillCurrent = false;
            }

            if (!stillCurrent) {
                staleCancels_.fetch_add(1u, std::memory_order_relaxed);
                return 0;
            }

            if (gpuRc == kExecRcSuccess) {
                return 0;
            }
            if (gpuRc == kExecRcDirtyAbort || gpuRc == kExecRcCancelledDirty) {
                dirtyAborts_.fetch_add(1u, std::memory_order_relaxed);
                return 0;
            }
            if (gpuRc == kExecRcCancelled) {
                staleCancels_.fetch_add(1u, std::memory_order_relaxed);
                return 0;
            }

            if (needDeferredPrepare) {
                origPrepare();
            }
            return origExecute();
        }

        // Already pinned to CPU for this Prepare lifecycle: go straight to native ExecuteStep!
        return origExecute();
    }

    // Backward-compatible 6-arg overload (wraps bool runGpu() into DispatchExecuteStepEx).
    template <typename ShouldUseGpuFn, typename RunGpuFn, typename OrigPrepareFn, typename OrigExecuteFn, typename MarkProgressDoneFn>
    int DispatchExecuteStep(
        void* self,
        ShouldUseGpuFn&& shouldUseGpu,
        RunGpuFn&& runGpu,
        OrigPrepareFn&& origPrepare,
        OrigExecuteFn&& origExecute,
        MarkProgressDoneFn&& markProgressDone) noexcept
    {
        return DispatchExecuteStepEx(
            self,
            0u,
            static_cast<ShouldUseGpuFn&&>(shouldUseGpu),
            [&](uint64_t) -> int { return runGpu() ? kExecRcSuccess : kExecRcFallbackUntouched; },
            static_cast<OrigPrepareFn&&>(origPrepare),
            static_cast<OrigExecuteFn&&>(origExecute),
            static_cast<MarkProgressDoneFn&&>(markProgressDone));
    }

    size_t SizeForTests() const noexcept {
        ScopedSrwShared lk(lock_);
        return states_.size();
    }

    uint64_t StaleCancelCount() const noexcept { return staleCancels_.load(std::memory_order_relaxed); }
    uint64_t DirtyAbortCount() const noexcept { return dirtyAborts_.load(std::memory_order_relaxed); }

private:
    mutable SRWLOCK lock_ = SRWLOCK_INIT;
    std::unordered_map<void*, PassInstanceState> states_;
    std::atomic<uint64_t> nextGeneration_{ 0 };
    std::atomic<uint64_t> staleCancels_{ 0 };
    std::atomic<uint64_t> dirtyAborts_{ 0 };
    bool injectAllocFailure_ = false;
};

} // namespace NativeFilterPassLifecycle
