#pragma once
#include "BrushGpuCompute.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <immintrin.h>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

// Isolated request handoff. Only owned vectors cross the worker boundary. A
// timed-out owner never keeps a native buffer or reader alive for the worker.
// P06: Unified entry-to-exit budget (copy + queue + wait + fallback),
// pre-copy oversized job fast-rejection, optional async handoff, and
// lightweight adaptive timeout-rate backoff.
namespace BrushOwnedWorker {
using BrushGpuCompute::Job;
using BrushGpuCompute::Pixel;

struct BudgetPolicy {
    // Budgets >= warmupThresholdUs bypass live pre-copy size caps and backoff so
    // cold device/shader warmup (e.g., 5,000,000 us) is never refused.
    uint64_t warmupThresholdUs = 1000000ULL;
    // Conservative copy+upload allowance: baseCopyAllowanceBytes + budgetUs * estimatedCopyBytesPerUs,
    // capped at maxLiveJobBytes. Jobs larger than this are refused BEFORE copying.
    uint64_t estimatedCopyBytesPerUs = 2048ULL;
    uint64_t baseCopyAllowanceBytes = 512ULL * 1024ULL;
    uint64_t maxLiveJobBytes = 8ULL * 1024ULL * 1024ULL;
    // If copying leaves fewer than minRemainingWaitUs before the entry deadline,
    // abort before queueing to the worker so we do not spawn doomed GPU work.
    uint64_t minRemainingWaitUs = 50ULL;
    // Lightweight adaptive backoff driven by consecutive timeouts or sliding-window timeout rate.
    uint32_t consecutiveTimeoutThreshold = 3u;
    uint32_t rateWindowSize = 8u;
    uint32_t rateTimeoutNumerator = 5u;
    uint64_t baseBackoffUs = 25000ULL;
    uint64_t maxBackoffUs = 200000ULL;
    bool enableBackoff = true;
};

class Worker {
    using Clock = std::chrono::steady_clock;

    struct Request {
        explicit Request(const Job& input) : job(input) {}
        Request(const Job& input, std::function<void(bool, std::vector<Pixel>&&)> cb)
            : job(input), onDone(std::move(cb)) {}
        const Job job;
        std::vector<Pixel> result;
        std::function<void(bool, std::vector<Pixel>&&)> onDone;
        std::atomic<bool> done{false}, cancelled{false};
        bool success = false;
    };

    static int64_t ToNs(Clock::time_point tp) noexcept {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(tp.time_since_epoch()).count();
    }

    static uint32_t PopCount32(uint32_t v) noexcept {
        uint32_t c = 0;
        while (v) {
            v &= (v - 1u);
            ++c;
        }
        return c;
    }

    void RecordEntryElapsed(Clock::time_point entryTime, uint64_t copyUs) noexcept {
        const auto totalUs = static_cast<uint64_t>(
            (std::max<int64_t>)(0, std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - entryTime).count()));
        lastCopyUs.store(copyUs, std::memory_order_relaxed);
        lastEntryTotalUs.store(totalUs, std::memory_order_relaxed);
        uint64_t prev = maxEntryTotalUs.load(std::memory_order_relaxed);
        while (totalUs > prev && !maxEntryTotalUs.compare_exchange_weak(prev, totalUs, std::memory_order_relaxed)) {}
    }

    void RecordTimeoutAndMaybeBackoff(Clock::time_point now, unsigned budgetUs) noexcept {
        try {
            std::lock_guard<std::mutex> lock(stateMutex_);
            const BudgetPolicy p = policy_;
            const uint32_t winSize = (std::max<uint32_t>)(1u, (std::min<uint32_t>)(p.rateWindowSize, 32u));
            const uint32_t winMask = (winSize >= 32u) ? 0xFFFFFFFFu : ((1u << winSize) - 1u);
            windowBits_ = ((windowBits_ << 1) | 1u) & winMask;
            if (windowCount_ < winSize) ++windowCount_;
            ++consecutiveTimeoutCount_;
            consecutiveTimeouts.store(consecutiveTimeoutCount_, std::memory_order_relaxed);

            if (!p.enableBackoff || uint64_t(budgetUs) >= p.warmupThresholdUs) return;
            const uint32_t windowTimeouts = PopCount32(windowBits_);
            const bool hitConsecutive =
                p.consecutiveTimeoutThreshold > 0u && consecutiveTimeoutCount_ >= p.consecutiveTimeoutThreshold;
            const bool hitRate =
                p.rateTimeoutNumerator > 0u && windowCount_ >= winSize && windowTimeouts >= p.rateTimeoutNumerator;
            if (hitConsecutive || hitRate) {
                const uint32_t shift = (std::min<uint32_t>)(backoffLevel_, 4u);
                const uint64_t baseUs = (std::max<uint64_t>)(1ULL, p.baseBackoffUs);
                const uint64_t maxUs = (std::max<uint64_t>)(baseUs, p.maxBackoffUs);
                const uint64_t scaledUs = (baseUs <= (maxUs >> shift)) ? (baseUs << shift) : maxUs;
                const int64_t untilNs = ToNs(now) + static_cast<int64_t>(scaledUs) * 1000LL;
                backoffUntilNs_.store(untilNs, std::memory_order_release);
                if (backoffLevel_ < 4u) ++backoffLevel_;
                backoffActivations.fetch_add(1, std::memory_order_relaxed);
            }
        } catch (...) {}
    }

    void RecordSuccess() noexcept {
        try {
            std::lock_guard<std::mutex> lock(stateMutex_);
            const uint32_t winSize = (std::max<uint32_t>)(1u, (std::min<uint32_t>)(policy_.rateWindowSize, 32u));
            const uint32_t winMask = (winSize >= 32u) ? 0xFFFFFFFFu : ((1u << winSize) - 1u);
            windowBits_ = (windowBits_ << 1) & winMask;
            if (windowCount_ < winSize) ++windowCount_;
            consecutiveTimeoutCount_ = 0;
            consecutiveTimeouts.store(0, std::memory_order_relaxed);
            backoffUntilNs_.store(0, std::memory_order_release);
            if (backoffLevel_ > 0u) --backoffLevel_;
        } catch (...) {}
    }

    std::function<std::vector<Pixel>(const Job&)> calculate;
    std::mutex mutex;
    std::condition_variable wake;
    std::shared_ptr<Request> queued;
    std::atomic<bool> stopping{false}, busy{false};
    std::thread thread;

    mutable std::mutex stateMutex_;
    BudgetPolicy policy_{};
    std::function<void(const Job&)> beforeCopyHook_;
    uint32_t windowBits_ = 0;
    uint32_t windowCount_ = 0;
    uint32_t consecutiveTimeoutCount_ = 0;
    uint32_t backoffLevel_ = 0;
    std::atomic<int64_t> backoffUntilNs_{0};

    void Run() noexcept {
        for (;;) {
            std::shared_ptr<Request> request;
            {
                std::unique_lock<std::mutex> lock(mutex);
                wake.wait(lock, [&] { return stopping.load(std::memory_order_acquire) || queued; });
                if (stopping.load(std::memory_order_acquire) && !queued) return;
                request = std::move(queued);
            }
            if (!request) continue;
            try {
                if (!request->cancelled.load(std::memory_order_acquire)) {
                    auto computed = calculate(request->job);
                    if (!request->cancelled.load(std::memory_order_acquire)) {
                        request->result = std::move(computed);
                        request->success = true;
                    }
                }
            } catch (...) {
                ++errors;
            }
            if (request->onDone) {
                try {
                    request->onDone(request->success, std::move(request->result));
                } catch (...) {
                    ++errors;
                }
            }
            request->done.store(true, std::memory_order_release);
            busy.store(false, std::memory_order_release);
            ++completed;
        }
    }

public:
    std::atomic<uint64_t> submitted{0}, completed{0}, timeouts{0}, busyRefusals{0}, errors{0}, copiedBytes{0};
    std::atomic<uint64_t> overBudgetRefusals{0}, copyBudgetExceeded{0}, backoffRefusals{0}, asyncSubmitted{0};
    std::atomic<uint64_t> backoffActivations{0}, lastCopyUs{0}, lastEntryTotalUs{0}, maxEntryTotalUs{0};
    std::atomic<uint32_t> consecutiveTimeouts{0};

    static size_t EstimateJobBytes(const Job& job) noexcept {
        return job.tip.size() * sizeof(uint32_t) +
               job.paper.size() * sizeof(uint32_t) +
               job.rows.size() * sizeof(BrushGpuCompute::Row) +
               job.before.size() * sizeof(Pixel);
    }

    explicit Worker(std::function<std::vector<Pixel>(const Job&)> fn, BudgetPolicy policy = {})
        : calculate(std::move(fn)), policy_(policy), thread([this] { Run(); }) {}
    Worker(const Worker&) = delete;
    Worker& operator=(const Worker&) = delete;
    ~Worker() {
        Stop();
        if (thread.joinable()) thread.join();
    }

    // Production integration must stop from the normal application lifecycle,
    // never run this destructor/join inside DllMain or a native brush callback.
    void Stop() noexcept {
        try {
            std::lock_guard<std::mutex> lock(mutex);
            stopping.store(true, std::memory_order_release);
        } catch (...) {
            stopping.store(true, std::memory_order_release);
        }
        wake.notify_one();
    }

    void SetPolicy(const BudgetPolicy& policy) noexcept {
        try {
            std::lock_guard<std::mutex> lock(stateMutex_);
            policy_ = policy;
        } catch (...) {}
    }

    BudgetPolicy Policy() const noexcept {
        try {
            std::lock_guard<std::mutex> lock(stateMutex_);
            return policy_;
        } catch (...) {
            return {};
        }
    }

    void SetBeforeCopyHookForTest(std::function<void(const Job&)> hook) noexcept {
        try {
            std::lock_guard<std::mutex> lock(stateMutex_);
            beforeCopyHook_ = std::move(hook);
        } catch (...) {}
    }

    void ResetBackoffForTest() noexcept {
        try {
            std::lock_guard<std::mutex> lock(stateMutex_);
            windowBits_ = 0;
            windowCount_ = 0;
            consecutiveTimeoutCount_ = 0;
            backoffLevel_ = 0;
            consecutiveTimeouts.store(0, std::memory_order_relaxed);
            backoffUntilNs_.store(0, std::memory_order_release);
        } catch (...) {}
    }

    bool Idle() const noexcept {
        return !stopping.load(std::memory_order_acquire) && !busy.load(std::memory_order_acquire);
    }

    bool InBackoff() const noexcept {
        const int64_t untilNs = backoffUntilNs_.load(std::memory_order_acquire);
        return untilNs > 0 && ToNs(Clock::now()) < untilNs;
    }

    uint64_t MaxBytesForBudget(unsigned microseconds) const noexcept {
        const BudgetPolicy p = Policy();
        if (uint64_t(microseconds) >= p.warmupThresholdUs) return UINT64_MAX;
        const uint64_t scaled = p.baseCopyAllowanceBytes + uint64_t(microseconds) * p.estimatedCopyBytesPerUs;
        return (std::min)(scaled, p.maxLiveJobBytes);
    }

    // Non-blocking async dispatch for large jobs when caller can consume the
    // result asynchronously instead of waiting on the owner thread.
    bool TryAsync(const Job& job, std::function<void(bool, std::vector<Pixel>&&)> onDone) noexcept {
        bool free = false;
        if (stopping.load(std::memory_order_acquire) ||
            !busy.compare_exchange_strong(free, true, std::memory_order_acq_rel)) {
            ++busyRefusals;
            return false;
        }
        try {
            const size_t jobBytes = EstimateJobBytes(job);
            auto request = std::make_shared<Request>(job, std::move(onDone));
            copiedBytes.fetch_add(jobBytes, std::memory_order_relaxed);
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (stopping.load(std::memory_order_acquire)) {
                    busy.store(false, std::memory_order_release);
                    return false;
                }
                queued = std::move(request);
            }
            ++submitted;
            ++asyncSubmitted;
            wake.notify_one();
            return true;
        } catch (...) {
            busy.store(false, std::memory_order_release);
            ++errors;
            return false;
        }
    }

    bool Try(const Job& job, std::vector<Pixel>& result, unsigned microseconds = 500) noexcept {
        // Start unified total-budget timer at function entry BEFORE job copy,
        // queueing, waiting, and fallback decisions.
        const auto entryTime = Clock::now();
        const auto deadline = entryTime + std::chrono::microseconds(microseconds);

        if (stopping.load(std::memory_order_acquire)) {
            ++busyRefusals;
            return false;
        }
        if (microseconds == 0u) {
            ++overBudgetRefusals;
            RecordEntryElapsed(entryTime, 0);
            return false;
        }

        const BudgetPolicy p = Policy();
        const bool isLiveBudget = uint64_t(microseconds) < p.warmupThresholdUs;

        // Lightweight adaptive backoff refuses BEFORE copying any job buffers.
        if (isLiveBudget && p.enableBackoff) {
            const int64_t untilNs = backoffUntilNs_.load(std::memory_order_acquire);
            if (untilNs > 0 && ToNs(entryTime) < untilNs) {
                ++backoffRefusals;
                RecordEntryElapsed(entryTime, 0);
                return false;
            }
        }

        // Pre-copy check: refuse obviously over-budget large jobs BEFORE copying
        // so the caller immediately falls back to CPU (or explicit async dispatch).
        const size_t jobBytes = EstimateJobBytes(job);
        if (isLiveBudget) {
            const uint64_t maxBytes = (std::min)(
                p.baseCopyAllowanceBytes + uint64_t(microseconds) * p.estimatedCopyBytesPerUs,
                p.maxLiveJobBytes);
            if (uint64_t(jobBytes) > maxBytes) {
                ++overBudgetRefusals;
                RecordEntryElapsed(entryTime, 0);
                return false;
            }
        }

        bool free = false;
        if (stopping.load(std::memory_order_acquire) ||
            !busy.compare_exchange_strong(free, true, std::memory_order_acq_rel)) {
            ++busyRefusals;
            RecordEntryElapsed(entryTime, 0);
            return false;
        }

        std::shared_ptr<Request> request;
        uint64_t copyUs = 0;
        try {
            std::function<void(const Job&)> hookCopy;
            {
                std::lock_guard<std::mutex> lock(stateMutex_);
                hookCopy = beforeCopyHook_;
            }
            if (hookCopy) hookCopy(job);

            request = std::make_shared<Request>(job);
            copiedBytes.fetch_add(jobBytes, std::memory_order_relaxed);

            const auto afterCopy = Clock::now();
            copyUs = static_cast<uint64_t>(
                (std::max<int64_t>)(0, std::chrono::duration_cast<std::chrono::microseconds>(afterCopy - entryTime).count()));
            const int64_t remainingUs =
                std::chrono::duration_cast<std::chrono::microseconds>(deadline - afterCopy).count();

            // If creating/copying the job already consumed the entry budget (or
            // left insufficient wait margin), fall back immediately without waking
            // the GPU worker to run doomed work.
            if (afterCopy >= deadline || (isLiveBudget && remainingUs < static_cast<int64_t>(p.minRemainingWaitUs))) {
                busy.store(false, std::memory_order_release);
                ++copyBudgetExceeded;
                ++timeouts;
                RecordTimeoutAndMaybeBackoff(afterCopy, microseconds);
                RecordEntryElapsed(entryTime, copyUs);
                return false;
            }

            {
                std::lock_guard<std::mutex> lock(mutex);
                if (stopping.load(std::memory_order_acquire)) {
                    busy.store(false, std::memory_order_release);
                    RecordEntryElapsed(entryTime, copyUs);
                    return false;
                }
                queued = request;
            }
            ++submitted;
            wake.notify_one();
        } catch (...) {
            busy.store(false, std::memory_order_release);
            ++errors;
            RecordEntryElapsed(entryTime, copyUs);
            return false;
        }

        // No OS timer-granularity sleep and no UI message pumping on the owner.
        // Checked against the SAME entry-based deadline covering copy + queue + wait.
        while (!request->done.load(std::memory_order_acquire)) {
            const auto now = Clock::now();
            if (now >= deadline) {
                request->cancelled.store(true, std::memory_order_release);
                ++timeouts;
                RecordTimeoutAndMaybeBackoff(now, microseconds);
                RecordEntryElapsed(entryTime, copyUs);
                return false;
            }
            _mm_pause();
        }
        if (!request->success) {
            RecordEntryElapsed(entryTime, copyUs);
            return false;
        }
        RecordSuccess();
        result = std::move(request->result);
        RecordEntryElapsed(entryTime, copyUs);
        return true;
    }
};
} // namespace BrushOwnedWorker
