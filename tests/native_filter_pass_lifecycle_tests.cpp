/*
 * native_filter_pass_lifecycle_tests.cpp — Regression tests for R04 (per-Prepare
 * backend pinning) and R10 (RAII SRW locks + exception-safe state allocation).
 */

#include "TestAssert.h"
#include "NativeFilterPassLifecycle.h"

#include <cstdio>
#include <stdexcept>
#include <vector>

using namespace NativeFilterPassLifecycle;

namespace {

void TestR04MultiStepCpuFallbackStaysPinned() {
    PassLifecycleRegistry reg;
    int fakeObj = 0;
    void* self = &fakeObj;

    bool globalGpuEnabled = true;
    bool gpuHealthy = false; // Step 1 fails GPU, recovers on Step 2!
    int gpuAttempts = 0;
    int origPrepareCalls = 0;
    int origExecuteCalls = 0;
    std::vector<int> output(3, 0);

    // Prepare with GPU enabled -> deferred prepare
    const bool deferred = reg.OnPrepare(self, globalGpuEnabled);
    CSPPLUS_REQUIRE(deferred);

    // Step 1: GPU fails -> runs origPrepare ONCE, runs CPU step 0, pins to CPU!
    {
        const int rc = reg.DispatchExecuteStep(
            self,
            [&]() { return globalGpuEnabled; },
            [&]() {
                ++gpuAttempts;
                return gpuHealthy;
            },
            [&]() { ++origPrepareCalls; },
            [&]() {
                const int idx = origExecuteCalls++;
                output[idx] = 101 + idx;
                return 1; // more steps remaining
            },
            []() {});
        CSPPLUS_REQUIRE(rc == 1);
        CSPPLUS_REQUIRE(gpuAttempts == 1);
        CSPPLUS_REQUIRE(origPrepareCalls == 1);
        CSPPLUS_REQUIRE(origExecuteCalls == 1);
        CSPPLUS_REQUIRE(reg.Lookup(self).backend == PassBackend::CpuPinned);
    }

    // Step 2: GPU recovers mid-pass -> MUST NOT switch back to GPU!
    gpuHealthy = true;
    {
        const int rc = reg.DispatchExecuteStep(
            self,
            [&]() { return globalGpuEnabled; },
            [&]() {
                ++gpuAttempts;
                return gpuHealthy;
            },
            [&]() { ++origPrepareCalls; },
            [&]() {
                const int idx = origExecuteCalls++;
                output[idx] = 101 + idx;
                return 1;
            },
            []() {});
        CSPPLUS_REQUIRE(rc == 1);
        CSPPLUS_REQUIRE(gpuAttempts == 1); // ZERO retry on step 2!
        CSPPLUS_REQUIRE(origPrepareCalls == 1);
        CSPPLUS_REQUIRE(origExecuteCalls == 2);
    }

    // Step 3: Global toggle flips OFF->ON mid-pass -> STILL pinned to CPU!
    globalGpuEnabled = false;
    globalGpuEnabled = true;
    {
        const int rc = reg.DispatchExecuteStep(
            self,
            [&]() { return globalGpuEnabled; },
            [&]() {
                ++gpuAttempts;
                return gpuHealthy;
            },
            [&]() { ++origPrepareCalls; },
            [&]() {
                const int idx = origExecuteCalls++;
                output[idx] = 101 + idx;
                return 0; // finished
            },
            []() {});
        CSPPLUS_REQUIRE(rc == 0);
        CSPPLUS_REQUIRE(gpuAttempts == 1); // STILL zero retries!
        CSPPLUS_REQUIRE(origPrepareCalls == 1);
        CSPPLUS_REQUIRE(origExecuteCalls == 3);
        CSPPLUS_REQUIRE(output[0] == 101 && output[1] == 102 && output[2] == 103);
    }

    // Reset + fresh Prepare -> NOW allowed to use recovered GPU!
    reg.OnResetOrDestroy(self);
    const bool deferred2 = reg.OnPrepare(self, true);
    CSPPLUS_REQUIRE(deferred2);
    int progressMarked = 0;
    {
        const int rc = reg.DispatchExecuteStep(
            self,
            [&]() { return true; },
            [&]() {
                ++gpuAttempts;
                return true;
            },
            [&]() { ++origPrepareCalls; },
            [&]() { return 99; },
            [&]() { ++progressMarked; });
        CSPPLUS_REQUIRE(rc == 0);
        CSPPLUS_REQUIRE(gpuAttempts == 2);
        CSPPLUS_REQUIRE(origPrepareCalls == 1);
        CSPPLUS_REQUIRE(reg.Lookup(self).backend == PassBackend::GpuDone);
    }
    // Subsequent step on GpuDone just reports 1/1 done
    {
        const int rc = reg.DispatchExecuteStep(
            self,
            [&]() { return true; },
            [&]() { ++gpuAttempts; return true; },
            [&]() { ++origPrepareCalls; },
            [&]() { return 99; },
            [&]() { ++progressMarked; });
        CSPPLUS_REQUIRE(rc == 0);
        CSPPLUS_REQUIRE(progressMarked == 1);
        CSPPLUS_REQUIRE(gpuAttempts == 2);
    }
}

void TestR04PreparedCpuNeverSwitchesToGpuMidPass() {
    PassLifecycleRegistry reg;
    int fakeObj = 0;
    void* self = &fakeObj;

    // Prepare with GPU disabled -> pinned to CPU immediately
    const bool deferred = reg.OnPrepare(self, false);
    CSPPLUS_REQUIRE(!deferred);
    CSPPLUS_REQUIRE(reg.Lookup(self).backend == PassBackend::CpuPinned);

    // Mid-pass user turns GPU ON -> ExecuteStep MUST remain on CPU!
    int gpuAttempts = 0;
    int cpuSteps = 0;
    for (int step = 0; step < 3; ++step) {
        const int rc = reg.DispatchExecuteStep(
            self,
            []() { return true; },
            [&]() { ++gpuAttempts; return true; },
            []() { CSPPLUS_REQUIRE_MSG(false, "origPrepare must not re-run"); },
            [&]() { ++cpuSteps; return step < 2 ? 1 : 0; },
            []() {});
        CSPPLUS_REQUIRE(rc == (step < 2 ? 1 : 0));
    }
    CSPPLUS_REQUIRE(gpuAttempts == 0);
    CSPPLUS_REQUIRE(cpuSteps == 3);
}

void TestR10AllocFailureNoEscapeNoLockLeak() {
    PassLifecycleRegistry reg;
    int fakeObj = 0;
    void* self = &fakeObj;

    // Inject std::bad_alloc during OnPrepare -> must NOT throw, must NOT leak SRW lock, must fall back to CPU!
    reg.SetInjectAllocFailureForTests(true);
    const bool deferred = reg.OnPrepare(self, true);
    CSPPLUS_REQUIRE(!deferred);
    // Lock MUST NOT be leaked -> Reset, Lookup, and next Prepare after clearing failure must all complete cleanly!
    CSPPLUS_REQUIRE(reg.Lookup(self).backend == PassBackend::CpuPinned);

    // ExecuteStep throwing inside GPU callback must ALSO be caught cleanly & pin CPU!
    reg.SetInjectAllocFailureForTests(false);
    const bool deferredOk = reg.OnPrepare(self, true);
    CSPPLUS_REQUIRE(deferredOk);
    int origPrep = 0, origExec = 0;
    const int rc = reg.DispatchExecuteStep(
        self,
        []() { return true; },
        []() -> bool { throw std::runtime_error("simulated GPU exception"); },
        [&]() { ++origPrep; },
        [&]() { ++origExec; return 0; },
        []() {});
    CSPPLUS_REQUIRE(rc == 0);
    CSPPLUS_REQUIRE(origPrep == 1 && origExec == 1);
    CSPPLUS_REQUIRE(reg.Lookup(self).backend == PassBackend::CpuPinned);

    // Reset + fresh Prepare succeeds cleanly
    reg.OnResetOrDestroy(self);
    CSPPLUS_REQUIRE(reg.SizeForTests() == 0);
    const bool deferredAfter = reg.OnPrepare(self, true);
    CSPPLUS_REQUIRE(deferredAfter);
    CSPPLUS_REQUIRE(reg.SizeForTests() == 1);
}

void TestP04ReentrantResetAndPrepareEpochIsolation() {
    PassLifecycleRegistry reg;
    int obj = 0;
    void* self = &obj;

    // Case A: Re-entrant Reset + new Prepare happens while old GPU callback returns SUCCESS.
    // Old completion MUST NOT mark the new epoch as GpuDone!
    uint64_t epoch1 = 0, epoch2 = 0;
    CSPPLUS_REQUIRE(reg.OnPrepare(self, true, 0x1001u, &epoch1));
    CSPPLUS_REQUIRE(epoch1 > 0);
    int origPrepCalls = 0, origExecCalls = 0, doneMarks = 0;
    reg.DispatchExecuteStepEx(
        self,
        0x1001u,
        []() { return true; },
        [&](uint64_t g) -> int {
            CSPPLUS_REQUIRE(g == epoch1);
            reg.OnResetOrDestroy(self);
            CSPPLUS_REQUIRE(reg.OnPrepare(self, true, 0x2002u, &epoch2));
            CSPPLUS_REQUIRE(epoch2 > epoch1);
            CSPPLUS_REQUIRE(!reg.IsEpochCurrent(self, epoch1, 0x1001u));
            CSPPLUS_REQUIRE(reg.IsEpochCurrent(self, epoch2, 0x2002u));
            return kExecRcSuccess; // Stale epoch completes AFTER new epoch was prepared!
        },
        [&]() { ++origPrepCalls; },
        [&]() { ++origExecCalls; return 5; },
        [&]() { ++doneMarks; });
    CSPPLUS_REQUIRE(origPrepCalls == 0);
    CSPPLUS_REQUIRE(origExecCalls == 0);
    CSPPLUS_REQUIRE(doneMarks == 0);
    CSPPLUS_REQUIRE(reg.StaleCancelCount() == 1u);
    CSPPLUS_REQUIRE(reg.Lookup(self).backend == PassBackend::GpuPending);
    CSPPLUS_REQUIRE(reg.Lookup(self).generation == epoch2);

    // New epoch MUST actually execute on GPU (not skipped as GpuDone)!
    int newEpochGpuCalls = 0;
    reg.DispatchExecuteStepEx(
        self,
        0x2002u,
        []() { return true; },
        [&](uint64_t g) -> int {
            CSPPLUS_REQUIRE(g == epoch2);
            ++newEpochGpuCalls;
            return kExecRcSuccess;
        },
        [&]() { ++origPrepCalls; },
        [&]() { ++origExecCalls; return 5; },
        [&]() { ++doneMarks; });
    CSPPLUS_REQUIRE(newEpochGpuCalls == 1);
    CSPPLUS_REQUIRE(doneMarks == 0);
    CSPPLUS_REQUIRE(reg.Lookup(self).backend == PassBackend::GpuDone);

    // Case B: Re-entrant Reset + Prepare while old GPU callback returns FAILURE.
    // Stale failure MUST be cancelled — MUST NOT overwrite new epoch to CpuPinned or run CPU fallback!
    uint64_t epoch3 = 0, epoch4 = 0;
    reg.OnResetOrDestroy(self);
    CSPPLUS_REQUIRE(reg.OnPrepare(self, true, 0x3003u, &epoch3));
    reg.DispatchExecuteStepEx(
        self,
        0x3003u,
        []() { return true; },
        [&](uint64_t g) -> int {
            CSPPLUS_REQUIRE(g == epoch3);
            reg.OnResetOrDestroy(self);
            CSPPLUS_REQUIRE(reg.OnPrepare(self, true, 0x4004u, &epoch4));
            return kExecRcFallbackUntouched;
        },
        [&]() { ++origPrepCalls; },
        [&]() { ++origExecCalls; return 5; },
        [&]() { ++doneMarks; });
    CSPPLUS_REQUIRE(origPrepCalls == 0);
    CSPPLUS_REQUIRE(origExecCalls == 0);
    CSPPLUS_REQUIRE(reg.Lookup(self).backend == PassBackend::GpuPending);
    CSPPLUS_REQUIRE(reg.Lookup(self).generation == epoch4);

    // Case C: Owner-token mismatch (e.g. pointer address reused with a different FilterCtx) is rejected!
    int wrongOwnerGpuCalls = 0;
    reg.DispatchExecuteStepEx(
        self,
        0x9999u, // mismatched ownerToken!
        []() { return true; },
        [&](uint64_t) -> int { ++wrongOwnerGpuCalls; return kExecRcSuccess; },
        [&]() { ++origPrepCalls; },
        [&]() { ++origExecCalls; return 5; },
        [&]() { ++doneMarks; });
    CSPPLUS_REQUIRE(wrongOwnerGpuCalls == 0);
    CSPPLUS_REQUIRE(origExecCalls == 0);

    // Cleanup on Reset/Destroy reclaims map entry cleanly.
    reg.OnResetOrDestroy(self);
    CSPPLUS_REQUIRE(reg.SizeForTests() == 0);
}

void TestR03ThreeStateOutcomesAndDirtyAbortGuard() {
    PassLifecycleRegistry reg;
    int obj = 0;
    void* self = &obj;

    // 1. kExecRcDirtyAbort (-2): destination target is dirty after restore failure ->
    //    MUST transition to DirtyAborted and FORBID running origPrepare / origExecute on this & future steps!
    CSPPLUS_REQUIRE(reg.OnPrepare(self, true, 0xA1u));
    int origPrep = 0, origExec = 0, doneMarks = 0;
    reg.DispatchExecuteStepEx(
        self,
        0xA1u,
        []() { return true; },
        [](uint64_t) -> int { return kExecRcDirtyAbort; },
        [&]() { ++origPrep; },
        [&]() { ++origExec; return 1; },
        [&]() { ++doneMarks; });
    CSPPLUS_REQUIRE(origPrep == 0 && origExec == 0 && doneMarks == 0);
    CSPPLUS_REQUIRE(reg.Lookup(self).backend == PassBackend::DirtyAborted);
    CSPPLUS_REQUIRE(reg.DirtyAbortCount() == 1u);

    // Subsequent step on DirtyAborted MUST STILL refuse CPU fallback and NOT mark done!
    int gpuRetry = 0;
    reg.DispatchExecuteStepEx(
        self,
        0xA1u,
        []() { return true; },
        [&](uint64_t) -> int { ++gpuRetry; return kExecRcSuccess; },
        [&]() { ++origPrep; },
        [&]() { ++origExec; return 1; },
        [&]() { ++doneMarks; });
    CSPPLUS_REQUIRE(gpuRetry == 0 && origPrep == 0 && origExec == 0 && doneMarks == 0);

    // 2. kExecRcFallbackRestored (-1): 100% restored target -> safe to fall back to CPU and pin!
    reg.OnResetOrDestroy(self);
    CSPPLUS_REQUIRE(reg.OnPrepare(self, true, 0xA2u));
    const int rcRestored = reg.DispatchExecuteStepEx(
        self,
        0xA2u,
        []() { return true; },
        [](uint64_t) -> int { return kExecRcFallbackRestored; },
        [&]() { ++origPrep; },
        [&]() { ++origExec; return 7; },
        [&]() { ++doneMarks; });
    CSPPLUS_REQUIRE(rcRestored == 7);
    CSPPLUS_REQUIRE(origPrep == 1 && origExec == 1 && doneMarks == 0);
    CSPPLUS_REQUIRE(reg.Lookup(self).backend == PassBackend::CpuPinned);

    // 3. kExecRcCancelled (-3): expired generation -> do NOT retry CPU fallback as a failure!
    reg.OnResetOrDestroy(self);
    CSPPLUS_REQUIRE(reg.OnPrepare(self, true, 0xA3u));
    const uint64_t cancelsBefore = reg.StaleCancelCount();
    reg.DispatchExecuteStepEx(
        self,
        0xA3u,
        []() { return true; },
        [](uint64_t) -> int { return kExecRcCancelled; },
        [&]() { ++origPrep; },
        [&]() { ++origExec; return 9; },
        [&]() { ++doneMarks; });
    CSPPLUS_REQUIRE(origPrep == 1 && origExec == 1 && doneMarks == 0);
    CSPPLUS_REQUIRE(reg.StaleCancelCount() == cancelsBefore + 1u);
}

} // namespace

int main() {
    TestR04MultiStepCpuFallbackStaysPinned();
    TestR04PreparedCpuNeverSwitchesToGpuMidPass();
    TestR10AllocFailureNoEscapeNoLockLeak();
    TestP04ReentrantResetAndPrepareEpochIsolation();
    TestR03ThreeStateOutcomesAndDirtyAbortGuard();
    std::puts("PASS native_filter_pass_lifecycle_tests: R03 3-state dirty-abort, R04 per-Prepare pinning, R10 RAII SRW, P04 generation/ownership isolation");
    return 0;
}
