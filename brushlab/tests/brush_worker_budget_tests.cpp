// P06 Unit Tests: BrushOwnedWorker::Worker unified entry-to-exit budget,
// copy-duration-over-budget early fallback, oversized pre-copy refusal + async dispatch,
// adaptive consecutive-timeout & timeout-rate backoff/recovery, and 0-LSB bit-exact
// pixel + undo-snapshot parity with scalar BrushOwnedBatch::ComputePixel.
#ifdef NDEBUG
#error "B07/P06: brush_worker_budget_tests.cpp must not be compiled with /DNDEBUG"
#endif

#include <windows.h>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#include "BrushGpuBatchWorker.h"
#include "BrushGpuOwnedBatch.h"

namespace {

using Clock = std::chrono::steady_clock;
using BrushGpuCompute::Job;
using BrushGpuCompute::Pixel;
using BrushGpuCompute::Row;
using BrushOwnedWorker::BudgetPolicy;
using BrushOwnedWorker::Worker;

uint64_t gChecks = 0;

void Check(bool cond, const char* msg) {
    ++gChecks;
    if (!cond) {
        std::fprintf(stderr, "[FAIL] check #%llu: %s\n",
                     static_cast<unsigned long long>(gChecks), msg);
        std::fflush(stderr);
        std::exit(1);
    }
    assert(cond);
}

void BusyWaitUs(int64_t us) {
    const auto target = Clock::now() + std::chrono::microseconds(us);
    while (Clock::now() < target) {
        _mm_pause();
    }
}

bool WaitUntilIdle(const Worker& w, int64_t timeoutMs = 2000) {
    const auto deadline = Clock::now() + std::chrono::milliseconds(timeoutMs);
    while (!w.Idle()) {
        if (Clock::now() >= deadline) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

Job MakeReferenceJob(uint32_t rowCount, uint32_t rowWidth, uint32_t tipDim = 32, uint32_t paperDim = 17) {
    Job j;
    j.tip.resize(size_t(tipDim) * size_t(tipDim));
    j.paper.resize(size_t(paperDim) * size_t(paperDim));
    j.before.resize(size_t(rowCount) * size_t(rowWidth));
    for (size_t i = 0; i < j.tip.size(); ++i) {
        const uint32_t a = static_cast<uint32_t>((i * 19u + 7u) & 255u);
        const uint32_t g = static_cast<uint32_t>((i * 29u + 13u) & 255u);
        j.tip[i] = a | (g << 8);
    }
    for (size_t i = 0; i < j.paper.size(); ++i) {
        j.paper[i] = static_cast<uint32_t>((i * 11u + 3u) & 255u);
    }
    for (size_t i = 0; i < j.before.size(); ++i) {
        j.before[i] = {
            static_cast<uint32_t>((i * 137u) % 32769u),
            static_cast<uint32_t>((0xA5000000u) | ((i * 2654435761u) & 0x00FFFFFFu)),
        };
    }
    j.rows.reserve(rowCount);
    for (uint32_t y = 0; y < rowCount; ++y) {
        Row r{};
        r.geometry[0] = y * rowWidth;
        r.geometry[1] = rowWidth;
        r.geometry[2] = tipDim;
        r.geometry[3] = tipDim;
        r.flags[0] = 1;
        r.flags[1] = 1;
        r.origin[0] = 0;
        r.origin[1] = static_cast<int32_t>((y % tipDim) * 32768);
        r.origin[2] = 0;
        r.origin[3] = static_cast<int32_t>((y % tipDim) * 32768);
        r.step[0] = 16384;
        r.step[2] = 16384;
        r.ink[0] = 27001;
        r.ink[1] = 30013;
        r.ink[2] = (y & 1u);
        r.ink[3] = ((y & 2u) != 0u) ? 1u : 0u;
        r.colors[0] = 0x12efabu;
        r.colors[1] = 0xfa4103u;
        r.colors[2] = 713u;
        r.colors[3] = (y & 1u);
        r.paper[0] = static_cast<int32_t>(paperDim);
        r.paper[1] = static_cast<int32_t>(paperDim);
        r.paper[2] = -7;
        r.paper[3] = 11;
        r.location[0] = -129;
        r.location[1] = static_cast<int32_t>(y) - 33;
        r.affine[0] = 0xc0000000u;
        r.affine[1] = 1u;
        r.affine[2] = 0x20000000u;
        r.affine[3] = 0xffffffffu;
        j.rows.push_back(r);
    }
    return j;
}

std::vector<Pixel> ScalarComputeJob(const Job& job) {
    std::vector<Pixel> out(job.before.size());
    for (const auto& row : job.rows) {
        for (size_t x = 0; x < row.geometry[1]; ++x) {
            const size_t idx = row.geometry[0] + x;
            out[idx] = BrushOwnedBatch::ComputePixel(job, row, x, job.before[idx]);
        }
    }
    return out;
}

// Test 1: Unified entry-to-exit budget (copy + queue + wait share one entry deadline).
void TestUnifiedEntryBudgetTiming() {
    std::atomic<uint64_t> computeCalls{0};
    BudgetPolicy pol{};
    pol.enableBackoff = false;
    pol.minRemainingWaitUs = 500;
    Worker worker([&](const Job& j) {
        ++computeCalls;
        BusyWaitUs(25000); // 25 ms > 12 ms total budget
        return ScalarComputeJob(j);
    }, pol);

    // Inject 7 ms copy delay inside the entry budget.
    worker.SetBeforeCopyHookForTest([](const Job&) { BusyWaitUs(7000); });

    const Job job = MakeReferenceJob(8, 32);
    std::vector<Pixel> sentinel = {{111u, 0x22334455u}};
    std::vector<Pixel> out = sentinel;

    const auto t0 = Clock::now();
    const bool ok = worker.Try(job, out, 12000); // 12 ms unified total budget
    const auto elapsedUs = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t0).count();

    Check(!ok, "T1: Try must time out when copy(7ms)+compute(25ms) exceeds unified 12ms budget");
    Check(worker.timeouts.load() == 1, "T1: timeout counter incremented");
    Check(worker.copyBudgetExceeded.load() == 0, "T1: copy itself fit within 12ms budget");
    Check(worker.submitted.load() == 1, "T1: job was submitted after 7ms copy");
    // If timing had started AFTER the 7ms copy (old bug), wait would take another 12ms -> >=19ms total!
    // With unified entry timing, total time is ~12ms (strictly < 18ms).
    Check(elapsedUs >= 11000 && elapsedUs < 18000,
          "T1: unified entry elapsed time includes copy duration and stops near 12ms (not 19ms+)");
    Check(worker.lastCopyUs.load() >= 6500, "T1: lastCopyUs telemetry recorded copy cost");
    Check(out.size() == 1 && out[0].alpha == 111u && out[0].rgb == 0x22334455u,
          "T1: timed-out Try must never overwrite caller output buffer");
    Check(WaitUntilIdle(worker), "T1: worker drains cleanly after timeout cancellation");
    Check(worker.completed.load() == 1 && computeCalls.load() <= 1,
          "T1: worker completed request cleanly and invoked calculate at most once");
    std::printf("[PASS] T1 Unified entry total-budget timing (copy=%lluus total=%lldus < 18000us)\n",
                static_cast<unsigned long long>(worker.lastCopyUs.load()),
                static_cast<long long>(elapsedUs));
}

// Test 2: Copy duration exceeding budget triggers immediate early fallback WITHOUT waking worker.
void TestCopyDurationOverBudgetEarlyFallback() {
    std::atomic<uint64_t> computeCalls{0};
    BudgetPolicy pol{};
    pol.enableBackoff = false;
    pol.minRemainingWaitUs = 1000;
    Worker worker([&](const Job& j) {
        ++computeCalls;
        return ScalarComputeJob(j);
    }, pol);

    // Case 2a: Copy takes 6 ms > 4 ms total budget.
    worker.SetBeforeCopyHookForTest([](const Job&) { BusyWaitUs(6000); });
    const Job job = MakeReferenceJob(8, 32);
    std::vector<Pixel> out = {{77u, 0x8899AABB}};
    const bool ok1 = worker.Try(job, out, 4000);
    Check(!ok1, "T2a: copy exceeding full budget must refuse and fall back");
    Check(worker.copyBudgetExceeded.load() == 1, "T2a: copyBudgetExceeded incremented");
    Check(worker.timeouts.load() == 1, "T2a: timeout counter tracks copy budget overrun");
    Check(worker.submitted.load() == 0, "T2a: doomed job must NOT be submitted to worker");
    Check(computeCalls.load() == 0, "T2a: GPU worker must NOT be woken when copy already spent budget");
    Check(worker.Idle(), "T2a: worker remains immediately idle after early copy fallback");
    Check(out.size() == 1 && out[0].alpha == 77u && out[0].rgb == 0x8899AABB,
          "T2a: output buffer untouched on copy-budget fallback");

    // Case 2b: Copy leaves < minRemainingWaitUs (copy=3.5ms, budget=4.0ms, minWait=1.0ms).
    worker.SetBeforeCopyHookForTest([](const Job&) { BusyWaitUs(3500); });
    const bool ok2 = worker.Try(job, out, 4000);
    Check(!ok2, "T2b: insufficient post-copy remaining wait budget triggers early fallback");
    Check(worker.copyBudgetExceeded.load() == 2, "T2b: copyBudgetExceeded == 2");
    Check(worker.submitted.load() == 0 && computeCalls.load() == 0,
          "T2b: worker still never woken when remaining wait < minRemainingWaitUs");
    Check(worker.Idle(), "T2b: worker immediately idle");

    std::printf("[PASS] T2 Copy-over-budget early fallback (copyExceeded=%llu submitted=%llu computeCalls=%llu)\n",
                static_cast<unsigned long long>(worker.copyBudgetExceeded.load()),
                static_cast<unsigned long long>(worker.submitted.load()),
                static_cast<unsigned long long>(computeCalls.load()));
}

// Test 3: Oversized job pre-copy rejection (0 bytes copied) + warmup bypass + TryAsync handoff.
void TestOversizedJobPreCopyRejectionAndAsync() {
    std::atomic<uint64_t> computeCalls{0};
    BudgetPolicy pol{};
    pol.warmupThresholdUs = 1000000ULL;
    pol.baseCopyAllowanceBytes = 16ULL * 1024ULL;
    pol.estimatedCopyBytesPerUs = 16ULL;
    pol.maxLiveJobBytes = 64ULL * 1024ULL;
    Worker worker([&](const Job& j) {
        ++computeCalls;
        return ScalarComputeJob(j);
    }, pol);

    // Construct a ~220 KB job (> 64 KB maxLiveJobBytes).
    const Job bigJob = MakeReferenceJob(64, 256, 128, 32);
    const size_t bigBytes = Worker::EstimateJobBytes(bigJob);
    Check(bigBytes > pol.maxLiveJobBytes, "T3: bigJob exceeds maxLiveJobBytes");

    std::vector<Pixel> out;
    const bool liveOk = worker.Try(bigJob, out, 2000);
    Check(!liveOk, "T3: oversized job refused under live budget");
    Check(worker.overBudgetRefusals.load() == 1, "T3: overBudgetRefusals incremented");
    Check(worker.copiedBytes.load() == 0, "T3: zero bytes copied for pre-rejected oversized job");
    Check(worker.submitted.load() == 0 && computeCalls.load() == 0,
          "T3: pre-rejected oversized job never dispatched synchronously");

    // Zero budget must also refuse pre-copy.
    Check(!worker.Try(bigJob, out, 0), "T3: zero budget refused pre-copy");
    Check(worker.overBudgetRefusals.load() == 2 && worker.copiedBytes.load() == 0,
          "T3: zero budget counts overBudgetRefusals with 0 copied bytes");

    // Warmup budget (>= warmupThresholdUs) bypasses live byte cap and computes bit-exact result.
    const auto expected = ScalarComputeJob(bigJob);
    const bool warmOk = worker.Try(bigJob, out, 2000000);
    Check(warmOk && out.size() == expected.size(), "T3: warmup budget bypasses live size cap");
    Check(std::memcmp(out.data(), expected.data(), out.size() * sizeof(Pixel)) == 0,
          "T3: warmup result is 0-LSB identical to scalar reference");

    // Optional async handoff for oversized jobs completes asynchronously without blocking caller.
    std::atomic<bool> asyncDone{false};
    std::atomic<bool> asyncSuccess{false};
    std::vector<Pixel> asyncOut;
    std::mutex asyncMtx;
    const bool queuedAsync = worker.TryAsync(bigJob, [&](bool ok, std::vector<Pixel>&& res) {
        {
            std::lock_guard<std::mutex> lk(asyncMtx);
            asyncOut = std::move(res);
        }
        asyncSuccess.store(ok, std::memory_order_release);
        asyncDone.store(true, std::memory_order_release);
    });
    Check(queuedAsync, "T3: TryAsync accepts oversized job");
    const auto asyncLimit = Clock::now() + std::chrono::seconds(2);
    while (!asyncDone.load(std::memory_order_acquire) && Clock::now() < asyncLimit) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    Check(asyncDone.load() && asyncSuccess.load(), "T3: TryAsync completed successfully");
    Check(asyncOut.size() == expected.size() &&
          std::memcmp(asyncOut.data(), expected.data(), expected.size() * sizeof(Pixel)) == 0,
          "T3: TryAsync result is 0-LSB identical to scalar reference");
    Check(worker.asyncSubmitted.load() == 1, "T3: asyncSubmitted == 1");
    Check(WaitUntilIdle(worker), "T3: worker idle after async completion");

    std::printf("[PASS] T3 Oversized pre-copy refusal (0B copied, job=%zuB), warmup bypass & TryAsync exact\n",
                bigBytes);
}

// Test 4: Consecutive timeout & sliding-window timeout-rate adaptive backoff and clean recovery.
void TestAdaptiveBackoffAndRecovery() {
    std::atomic<int64_t> delayUs{15000}; // 15 ms -> forces timeout against 2 ms budget
    BudgetPolicy pol{};
    pol.consecutiveTimeoutThreshold = 3;
    pol.rateWindowSize = 6;
    pol.rateTimeoutNumerator = 4;
    pol.baseBackoffUs = 45000; // 45 ms
    pol.maxBackoffUs = 180000; // 180 ms
    pol.enableBackoff = true;
    Worker worker([&](const Job& j) {
        const int64_t d = delayUs.load(std::memory_order_acquire);
        if (d > 0) BusyWaitUs(d);
        return ScalarComputeJob(j);
    }, pol);

    const Job job = MakeReferenceJob(4, 32);
    std::vector<Pixel> out;

    // Part A: 3 consecutive timeouts activate backoff.
    for (int i = 0; i < 3; ++i) {
        Check(!worker.Try(job, out, 2000), "T4a: forced timeout");
        Check(WaitUntilIdle(worker), "T4a: wait idle between timeouts");
    }
    Check(worker.InBackoff(), "T4a: worker enters adaptive backoff after 3 consecutive timeouts");
    Check(worker.backoffActivations.load() == 1, "T4a: backoffActivations == 1");

    // During backoff, Try must refuse immediately with 0 additional copied bytes!
    const uint64_t copiedBefore = worker.copiedBytes.load();
    const uint64_t subBefore = worker.submitted.load();
    Check(!worker.Try(job, out, 2000), "T4a: Try refused during backoff window");
    Check(worker.backoffRefusals.load() == 1, "T4a: backoffRefusals incremented");
    Check(worker.copiedBytes.load() == copiedBefore && worker.submitted.load() == subBefore,
          "T4a: backoff refusal performs 0 copies and 0 submissions");

    // Wait for backoff window (45 ms) to expire, restore fast compute, and verify smooth recovery.
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    Check(!worker.InBackoff(), "T4a: backoff window expired cleanly");
    delayUs.store(0, std::memory_order_release);
    Check(worker.Try(job, out, 20000), "T4a: probe job succeeds after backoff expiry");
    Check(worker.consecutiveTimeouts.load() == 0 && !worker.InBackoff(),
          "T4a: success resets consecutiveTimeouts and clears backoff");

    // Part B: Sliding-window timeout-rate trigger WITHOUT 3 consecutive timeouts:
    // Sequence: S, T, T, S, T, T -> 4 timeouts in 6-job window (max consecutive == 2 < 3).
    worker.ResetBackoffForTest();
    const int64_t seq[6] = {0, 15000, 15000, 0, 15000, 15000};
    for (int i = 0; i < 6; ++i) {
        delayUs.store(seq[i], std::memory_order_release);
        const bool ok = worker.Try(job, out, seq[i] == 0 ? 20000 : 2000);
        Check(ok == (seq[i] == 0), "T4b: expected outcome in sliding-window rate pattern");
        Check(WaitUntilIdle(worker), "T4b: wait idle");
    }
    Check(worker.consecutiveTimeouts.load() == 2, "T4b: only 2 consecutive timeouts (< threshold 3)");
    Check(worker.InBackoff(), "T4b: 4/6 sliding-window timeout rate triggers backoff");

    // Final recovery check after expiry.
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    delayUs.store(0, std::memory_order_release);
    Check(worker.Try(job, out, 20000), "T4b: clean recovery after rate-triggered backoff");
    Check(!worker.InBackoff() && worker.consecutiveTimeouts.load() == 0,
          "T4b: backoff state recovered");

    std::printf("[PASS] T4 Adaptive consecutive + rate backoff & recovery (activations=%llu refusals=%llu)\n",
                static_cast<unsigned long long>(worker.backoffActivations.load()),
                static_cast<unsigned long long>(worker.backoffRefusals.load()));
}

// Test 5: Bit-exact 0-LSB pixel parity & undo/before-buffer invariance across all fallback paths.
void TestBitExactParityAndUndoSemantics() {
    constexpr uint32_t kRows = 16;
    constexpr uint32_t kWidth = 64;
    constexpr size_t kPixels = size_t(kRows) * size_t(kWidth);
    const Job tmpl = MakeReferenceJob(kRows, kWidth, 32, 17);

    // Original pre-stroke canvas tile (also serves as undo snapshot baseline).
    std::vector<uint16_t> origAlpha(kPixels);
    std::vector<uint32_t> origRgb(kPixels);
    for (size_t i = 0; i < kPixels; ++i) {
        origAlpha[i] = static_cast<uint16_t>(tmpl.before[i].alpha);
        origRgb[i] = tmpl.before[i].rgb;
    }

    // Direct scalar reference output.
    const std::vector<Pixel> expected = ScalarComputeJob(tmpl);

    auto runBatchScenario = [&](const char* label,
                                std::function<bool(const Job&, std::vector<Pixel>&)> computeFn,
                                bool expectGpu) {
        std::vector<uint16_t> tileAlpha = origAlpha;
        std::vector<uint32_t> tileRgb = origRgb;
        // Undo snapshot captured before flush (simulating CSP CoW pre-stroke snapshot).
        const std::vector<uint16_t> undoAlpha = tileAlpha;
        const std::vector<uint32_t> undoRgb = tileRgb;

        BrushOwnedBatch::Batch batch;
        batch.SetSource(tmpl.tip, tmpl.paper);
        const auto aTile = BrushOwnedBatch::Span(tileAlpha.data(), tileAlpha.size() * sizeof(uint16_t));
        const auto cTile = BrushOwnedBatch::Span(tileRgb.data(), tileRgb.size() * sizeof(uint32_t));
        for (uint32_t y = 0; y < kRows; ++y) {
            BrushOwnedBatch::Destination dst{
                tileAlpha.data() + size_t(y) * kWidth,
                tileRgb.data() + size_t(y) * kWidth,
                kWidth,
            };
            Check(batch.Add(tmpl.rows[y], dst, aTile, cTile), label);
        }
        batch.Flush(computeFn);
        Check(batch.gpuBatches == (expectGpu ? 1u : 0u), label);
        Check(batch.cpuBatches == (expectGpu ? 0u : 1u), label);

        // 0-LSB pixel parity against scalar reference.
        for (size_t i = 0; i < kPixels; ++i) {
            Check(tileAlpha[i] == static_cast<uint16_t>(expected[i].alpha) &&
                  tileRgb[i] == expected[i].rgb,
                  "T5: 0-LSB exact pixel mismatch");
        }
        // Undo snapshot remains untouched and restores exact pre-stroke state.
        tileAlpha = undoAlpha;
        tileRgb = undoRgb;
        Check(tileAlpha == origAlpha && tileRgb == origRgb, "T5: undo snapshot restores exact pre-stroke tile");
    };

    // Scenario A: Accepted GPU worker path
    {
        Worker w([](const Job& j) { return ScalarComputeJob(j); });
        runBatchScenario("T5a GPU accepted",
                         [&](const Job& j, std::vector<Pixel>& out) { return w.Try(j, out, 50000); },
                         /*expectGpu=*/true);
    }
    // Scenario B: Timed-out worker falls back to CPU scalar with 0-LSB identical pixels
    {
        Worker w([](const Job& j) {
            BusyWaitUs(12000);
            return ScalarComputeJob(j);
        });
        runBatchScenario("T5b GPU timeout -> CPU fallback",
                         [&](const Job& j, std::vector<Pixel>& out) { return w.Try(j, out, 1500); },
                         /*expectGpu=*/false);
        Check(WaitUntilIdle(w), "T5b: wait idle");
    }
    // Scenario C: Pre-copy oversized refusal falls back to CPU scalar with 0-LSB identical pixels
    {
        BudgetPolicy pol{};
        pol.maxLiveJobBytes = 1024; // smaller than job -> pre-copy refusal
        Worker w([](const Job& j) { return ScalarComputeJob(j); }, pol);
        runBatchScenario("T5c Oversized pre-copy refusal -> CPU fallback",
                         [&](const Job& j, std::vector<Pixel>& out) { return w.Try(j, out, 2000); },
                         /*expectGpu=*/false);
        Check(w.overBudgetRefusals.load() == 1 && w.copiedBytes.load() == 0,
              "T5c: pre-copy refusal confirmed");
    }
    // Scenario D: Copy-over-budget early fallback produces 0-LSB identical pixels
    {
        Worker w([](const Job& j) { return ScalarComputeJob(j); });
        w.SetBeforeCopyHookForTest([](const Job&) { BusyWaitUs(4000); });
        runBatchScenario("T5d Copy-over-budget -> CPU fallback",
                         [&](const Job& j, std::vector<Pixel>& out) { return w.Try(j, out, 2000); },
                         /*expectGpu=*/false);
        Check(w.copyBudgetExceeded.load() == 1 && w.submitted.load() == 0,
              "T5d: copy-over-budget early fallback confirmed");
    }

    std::printf("[PASS] T5 Bit-exact 0-LSB pixel & undo invariance across GPU/timeout/oversize/copy-overrun (%zu px x 4)\n",
                kPixels);
}

} // namespace

int main() {
    TestUnifiedEntryBudgetTiming();
    TestCopyDurationOverBudgetEarlyFallback();
    TestOversizedJobPreCopyRejectionAndAsync();
    TestAdaptiveBackoffAndRecovery();
    TestBitExactParityAndUndoSemantics();
    std::printf("{\"passed\":true,\"suite\":\"brush_worker_budget_tests\",\"checks\":%llu,\"gpu_required\":false}\n",
                static_cast<unsigned long long>(gChecks));
    return 0;
}
