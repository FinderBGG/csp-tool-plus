/*
 * core_lifecycle_r01_tests.cpp — Unit tests for R01 strict lifecycle,
 * CSPPlus_CommitInitializationV2, CSPPlus_GetInitStatusV1, rollback & retry.
 */

#include "TestAssert.h"
#include "CspPlusCoreApi.h"
#include "CspPlusExports.h"
#include "CspPlusInternal.h"

#include <cstdio>
#include <cstring>
#include <string>

// Minimal stubs for symbols referenced by CspPlusCoreMain.cpp & helper_objs.
void CspIdleLog(const char*) {}
bool ShowAboutDialog() { return false; }

namespace NativeAboutDialog {
bool Show() { return false; }
} // namespace NativeAboutDialog

namespace CspPlusInternal {
bool InitializeCompanionCoreWithReport(HMODULE, CompanionInitReport* outReport) {
    if (outReport) {
        *outReport = {};
        outReport->foundationOk = false;
        strncpy_s(outReport->reason, sizeof(outReport->reason), "stub_unconfigured", _TRUNCATE);
    }
    return false;
}
bool CommitCompanionCoreWithReport(CompanionCommitReport* outReport) {
    if (outReport) {
        *outReport = {};
        outReport->commitOk = false;
    }
    return false;
}
bool InitializeCompanionCore(HMODULE) { return false; }
bool AbortCompanionCore() { return true; }
void CommitCompanionCore() {}
} // namespace CspPlusInternal

namespace {

struct FakeLifecycleConfig {
    bool compInitRet = true;
    bool compFoundationOk = true;
    bool compPreCommitOk = true;
    uint32_t compReqTotal = 2u;
    uint32_t compReqOk = 2u;
    uint32_t compOptTotal = 1u;
    uint32_t compOptOk = 1u;
    const char* compInitReason = "";

    bool compCommitRet = true;
    bool compPostBatchOk = true;
    bool compHookConflict = false;
    uint32_t compPostOptTotal = 1u;
    uint32_t compPostOptOk = 1u;
    const char* compCommitReason = "";

    bool compAbortRet = true;
    bool hooksCommitRet = true;
    bool hooksSealRet = true;
    bool hooksHealthyRet = true;

    int abortCalls = 0;
    int reqModInitCalls = 0;
    int reqModShutCalls = 0;
    int optModInitCalls = 0;
    int optModShutCalls = 0;
    bool reqModOk = true;
    bool optModOk = true;
};

FakeLifecycleConfig gCfg{};

bool FakeInitCompanion(HMODULE, CspPlusInternal::CompanionInitReport* outRep) {
    if (outRep) {
        *outRep = {};
        outRep->foundationOk = gCfg.compFoundationOk;
        outRep->preCommitBatchOk = gCfg.compPreCommitOk;
        outRep->anyModuleActive = (gCfg.compReqOk > 0u || gCfg.compOptOk > 0u);
        outRep->requiredTotal = gCfg.compReqTotal;
        outRep->requiredSucceeded = gCfg.compReqOk;
        outRep->optionalTotal = gCfg.compOptTotal;
        outRep->optionalSucceeded = gCfg.compOptOk;
        if (gCfg.compInitReason && *gCfg.compInitReason) {
            strncpy_s(outRep->reason, sizeof(outRep->reason), gCfg.compInitReason, _TRUNCATE);
        }
    }
    return gCfg.compInitRet;
}

bool FakeCommitCompanion(CspPlusInternal::CompanionCommitReport* outRep) {
    if (outRep) {
        *outRep = {};
        outRep->hookConflict = gCfg.compHookConflict;
        outRep->postBatchOk = gCfg.compPostBatchOk;
        outRep->commitOk = gCfg.compCommitRet && gCfg.compPostBatchOk && !gCfg.compHookConflict;
        outRep->optionalTotal = gCfg.compPostOptTotal;
        outRep->optionalSucceeded = gCfg.compPostOptOk;
        if (gCfg.compCommitReason && *gCfg.compCommitReason) {
            strncpy_s(outRep->reason, sizeof(outRep->reason), gCfg.compCommitReason, _TRUNCATE);
        }
    }
    return gCfg.compCommitRet && gCfg.compPostBatchOk && !gCfg.compHookConflict;
}

bool FakeAbortCompanion() {
    ++gCfg.abortCalls;
    return gCfg.compAbortRet;
}

bool FakeHooksCommit() {
    if (!gCfg.hooksCommitRet) {
        CspPlus::CspPlusHooks::Abort();
        return false;
    }
    return CspPlus::CspPlusHooks::Commit();
}

bool FakeHooksSeal() {
    if (!gCfg.hooksSealRet) {
        CspPlus::CspPlusHooks::Abort();
        return false;
    }
    return CspPlus::CspPlusHooks::Seal();
}

bool FakeHooksHealthy() {
    return gCfg.hooksHealthyRet && CspPlus::CspPlusHooks::PatchStateHealthy();
}

bool ModReqInit() noexcept {
    ++gCfg.reqModInitCalls;
    return gCfg.reqModOk;
}
void ModReqShut() noexcept {
    ++gCfg.reqModShutCalls;
}
bool ModOptInit() noexcept {
    ++gCfg.optModInitCalls;
    return gCfg.optModOk;
}
void ModOptShut() noexcept {
    ++gCfg.optModShutCalls;
}

void ResetAll() {
    gCfg = {};
    CspPlusInternal::ResetCoreModuleRegistryForTests();
    CspPlusInternal::ResetCoreLifecycleStateForTests();
    CspPlusInternal::CoreLifecycleTestSeam seam{};
    seam.initCompanion = &FakeInitCompanion;
    seam.commitCompanion = &FakeCommitCompanion;
    seam.abortCompanion = &FakeAbortCompanion;
    seam.hooksCommit = &FakeHooksCommit;
    seam.hooksSeal = &FakeHooksSeal;
    seam.hooksPatchHealthy = &FakeHooksHealthy;
    CspPlusInternal::SetCoreLifecycleTestSeamForTests(&seam);

    CspPlus::ModuleDescriptor req{};
    req.name = "test.required.t1";
    req.tier = 1u;
    req.initFn = &ModReqInit;
    req.shutdownFn = &ModReqShut;
    const bool regReq = CspPlus::CspPlusModules::RegisterModule(req);
    CSPPLUS_REQUIRE(regReq);

    CspPlus::ModuleDescriptor opt{};
    opt.name = "test.optional.t2";
    opt.tier = 2u;
    opt.initFn = &ModOptInit;
    opt.shutdownFn = &ModOptShut;
    const bool regOpt = CspPlus::CspPlusModules::RegisterModule(opt);
    CSPPLUS_REQUIRE(regOpt);
}

constexpr uint32_t kMandatoryCommitFlags =
    CSPPLUS_INIT_FLAG_REQUIRED_OK |
    CSPPLUS_INIT_FLAG_HOOKS_COMMITTED |
    CSPPLUS_INIT_FLAG_HOOKS_SEALED |
    CSPPLUS_INIT_FLAG_COMPANION_COMMIT |
    CSPPLUS_INIT_FLAG_POST_BATCH_OK;

void TestNotPreparedAndInvalidStructSize() {
    ResetAll();
    CspPlusInitStatusV1 bad{};
    bad.structSize = 16u;
    const bool badCommit = CSPPlus_CommitInitializationV2(&bad);
    CSPPLUS_REQUIRE(!badCommit);
    const bool badGet = CSPPlus_GetInitStatusV1(&bad);
    CSPPLUS_REQUIRE(!badGet);
    const bool nullGet = CSPPlus_GetInitStatusV1(nullptr);
    CSPPLUS_REQUIRE(!nullGet);

    CspPlusInitStatusV1 st{};
    st.structSize = sizeof(st);
    const bool commitEarly = CSPPlus_CommitInitializationV2(&st);
    CSPPLUS_REQUIRE(!commitEarly);
    CSPPLUS_REQUIRE(st.phase == CSPPLUS_INIT_PHASE_FAILED);
    CSPPLUS_REQUIRE(std::strcmp(st.reason, "not_prepared") == 0);
}

void TestRequiredModuleFailureBlocksInitAndAllowsRetry() {
    ResetAll();
    gCfg.reqModOk = false;
    gCfg.optModOk = true;

    const bool initOk = CSPPlus_Initialize();
    CSPPLUS_REQUIRE(!initOk);
    CSPPLUS_REQUIRE(gCfg.abortCalls == 1);
    CSPPLUS_REQUIRE(gCfg.optModShutCalls == 1);

    CspPlusInitStatusV1 st{};
    st.structSize = sizeof(st);
    const bool got = CSPPlus_GetInitStatusV1(&st);
    CSPPLUS_REQUIRE(got);
    CSPPLUS_REQUIRE(st.phase == CSPPLUS_INIT_PHASE_FAILED);
    CSPPLUS_REQUIRE((st.flags & CSPPLUS_INIT_FLAG_ROLLBACK_BROKEN) == 0u);
    CSPPLUS_REQUIRE(st.requiredTotal == 3u && st.requiredSucceeded == 2u);
    CSPPLUS_REQUIRE(std::strcmp(st.reason, "required_module_failed") == 0);

    // Retry after fixing required module must succeed cleanly!
    gCfg.reqModOk = true;
    const bool retryInit = CSPPlus_Initialize();
    CSPPLUS_REQUIRE(retryInit);
    CspPlusInitStatusV1 commitSt{};
    commitSt.structSize = sizeof(commitSt);
    const bool retryCommit = CSPPlus_CommitInitializationV2(&commitSt);
    CSPPLUS_REQUIRE(retryCommit);
    CSPPLUS_REQUIRE(commitSt.phase == CSPPLUS_INIT_PHASE_READY);
    CSPPLUS_REQUIRE((commitSt.flags & kMandatoryCommitFlags) == kMandatoryCommitFlags);
}

void TestCompanionFoundationFailureNoOrBypass() {
    ResetAll();
    // Companion fails while registered modules all succeed -> MUST NOT bypass via companionOk || modulesOk!
    gCfg.compInitRet = false;
    gCfg.compFoundationOk = false;
    gCfg.compPreCommitOk = false;
    gCfg.compReqTotal = 0u;
    gCfg.compReqOk = 0u;
    gCfg.compInitReason = "unsupported_host_profile";
    gCfg.reqModOk = true;
    gCfg.optModOk = true;

    const bool initOk = CSPPlus_Initialize();
    CSPPLUS_REQUIRE(!initOk);
    CSPPLUS_REQUIRE(gCfg.abortCalls == 1);
    CSPPLUS_REQUIRE(gCfg.reqModShutCalls == 1);
    CSPPLUS_REQUIRE(gCfg.optModShutCalls == 1);

    CspPlusInitStatusV1 st{};
    st.structSize = sizeof(st);
    const bool got = CSPPlus_GetInitStatusV1(&st);
    CSPPLUS_REQUIRE(got);
    CSPPLUS_REQUIRE(st.phase == CSPPLUS_INIT_PHASE_FAILED);
    CSPPLUS_REQUIRE(std::strcmp(st.reason, "unsupported_host_profile") == 0);
}

void TestHooksCommitFailureRollsBackAndRetries() {
    ResetAll();
    const bool initOk = CSPPlus_Initialize();
    CSPPLUS_REQUIRE(initOk);

    gCfg.hooksCommitRet = false;
    CspPlusInitStatusV1 st{};
    st.structSize = sizeof(st);
    const bool commitOk = CSPPlus_CommitInitializationV2(&st);
    CSPPLUS_REQUIRE(!commitOk);
    CSPPLUS_REQUIRE(st.phase == CSPPLUS_INIT_PHASE_FAILED);
    CSPPLUS_REQUIRE((st.flags & CSPPLUS_INIT_FLAG_HOOKS_COMMITTED) == 0u);
    CSPPLUS_REQUIRE((st.flags & CSPPLUS_INIT_FLAG_ROLLBACK_BROKEN) == 0u);
    CSPPLUS_REQUIRE(std::strcmp(st.reason, "hooks_commit_failed") == 0);
    CSPPLUS_REQUIRE(gCfg.abortCalls == 1);

    // Safe retry succeeds
    gCfg.hooksCommitRet = true;
    const bool retryInit = CSPPlus_Initialize();
    CSPPLUS_REQUIRE(retryInit);
    const bool retryCommit = CSPPlus_CommitInitializationV2(&st);
    CSPPLUS_REQUIRE(retryCommit);
    CSPPLUS_REQUIRE(st.phase == CSPPLUS_INIT_PHASE_READY);
}

void TestPostBatchFailureRollsBackAndRetries() {
    ResetAll();
    const bool initOk = CSPPlus_Initialize();
    CSPPLUS_REQUIRE(initOk);

    gCfg.compPostBatchOk = false;
    gCfg.compCommitReason = "post_batch_commit_failed";
    CspPlusInitStatusV1 st{};
    st.structSize = sizeof(st);
    const bool commitOk = CSPPlus_CommitInitializationV2(&st);
    CSPPLUS_REQUIRE(!commitOk);
    CSPPLUS_REQUIRE(st.phase == CSPPLUS_INIT_PHASE_FAILED);
    CSPPLUS_REQUIRE((st.flags & CSPPLUS_INIT_FLAG_POST_BATCH_OK) == 0u);
    CSPPLUS_REQUIRE((st.flags & CSPPLUS_INIT_FLAG_HOOKS_SEALED) == 0u);
    CSPPLUS_REQUIRE(std::strcmp(st.reason, "post_batch_commit_failed") == 0);
    CSPPLUS_REQUIRE(gCfg.abortCalls == 1);

    // Retry after post-batch recovers
    gCfg.compPostBatchOk = true;
    gCfg.compCommitReason = "";
    const bool retryInit = CSPPlus_Initialize();
    CSPPLUS_REQUIRE(retryInit);
    const bool retryCommit = CSPPlus_CommitInitializationV2(&st);
    CSPPLUS_REQUIRE(retryCommit);
    CSPPLUS_REQUIRE(st.phase == CSPPLUS_INIT_PHASE_READY);
}

void TestHooksSealFailureRollsBackAndRetries() {
    ResetAll();
    const bool initOk = CSPPlus_Initialize();
    CSPPLUS_REQUIRE(initOk);

    gCfg.hooksSealRet = false;
    CspPlusInitStatusV1 st{};
    st.structSize = sizeof(st);
    const bool commitOk = CSPPlus_CommitInitializationV2(&st);
    CSPPLUS_REQUIRE(!commitOk);
    CSPPLUS_REQUIRE(st.phase == CSPPLUS_INIT_PHASE_FAILED);
    CSPPLUS_REQUIRE((st.flags & CSPPLUS_INIT_FLAG_HOOKS_SEALED) == 0u);
    CSPPLUS_REQUIRE(std::strcmp(st.reason, "hooks_seal_failed") == 0);
    CSPPLUS_REQUIRE(gCfg.abortCalls == 1);

    // Retry succeeds
    gCfg.hooksSealRet = true;
    const bool retryInit = CSPPlus_Initialize();
    CSPPLUS_REQUIRE(retryInit);
    const bool retryCommit = CSPPlus_CommitInitializationV2(&st);
    CSPPLUS_REQUIRE(retryCommit);
    CSPPLUS_REQUIRE(st.phase == CSPPLUS_INIT_PHASE_READY);
}

void TestOptionalModuleDegradedAndIdempotentCommit() {
    ResetAll();
    gCfg.optModOk = false; // Optional T2 module fails; all required succeed

    const bool initOk = CSPPlus_Initialize();
    CSPPLUS_REQUIRE(initOk);

    CspPlusInitStatusV1 st{};
    st.structSize = sizeof(st);
    const bool commitOk = CSPPlus_CommitInitializationV2(&st);
    CSPPLUS_REQUIRE(commitOk);
    CSPPLUS_REQUIRE(st.structSize == sizeof(CspPlusInitStatusV1));
    CSPPLUS_REQUIRE(st.abiVersion == CSPPLUS_INIT_STATUS_ABI_V1);
    CSPPLUS_REQUIRE(st.phase == CSPPLUS_INIT_PHASE_DEGRADED);
    CSPPLUS_REQUIRE((st.flags & CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS) == CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS);
    CSPPLUS_REQUIRE(CSPPlus_IsInitStatusCommittedUsable(&st) == 1);
    CSPPLUS_REQUIRE(CSPPlus_IsInitStatusSatisfyingPolicy(&st, CSPPLUS_CORE_REQUIRE_COMMITTED) == 1);
    CSPPLUS_REQUIRE(CSPPlus_IsInitStatusSatisfyingPolicy(&st, CSPPLUS_CORE_ALLOW_PREPARED_OR_OK) == 1);
    CSPPLUS_REQUIRE((st.flags & CSPPLUS_INIT_FLAG_ROLLBACK_BROKEN) == 0u);
    CSPPLUS_REQUIRE(st.requiredTotal == 3u && st.requiredSucceeded == 3u);
    CSPPLUS_REQUIRE(st.optionalTotal == 3u && st.optionalSucceeded == 2u);
    CSPPLUS_REQUIRE(std::strcmp(st.reason, "optional_degraded") == 0);

    // Idempotent second CommitV2 and GetInitStatusV1 match
    CspPlusInitStatusV1 st2{};
    st2.structSize = sizeof(st2);
    const bool commitAgain = CSPPlus_CommitInitializationV2(&st2);
    CSPPLUS_REQUIRE(commitAgain);
    CSPPLUS_REQUIRE(st2.phase == CSPPLUS_INIT_PHASE_DEGRADED);
    CSPPLUS_REQUIRE(st2.optionalSucceeded == 2u);

    CspPlusInitStatusV1 st3{};
    st3.structSize = sizeof(st3);
    const bool got = CSPPlus_GetInitStatusV1(&st3);
    CSPPLUS_REQUIRE(got);
    CSPPLUS_REQUIRE(st3.phase == CSPPLUS_INIT_PHASE_DEGRADED);
    CSPPLUS_REQUIRE(std::strcmp(st3.reason, "optional_degraded") == 0);
}

void TestLegacyCommitDelegatesToV2() {
    ResetAll();
    const bool initOk = CSPPlus_Initialize();
    CSPPLUS_REQUIRE(initOk);

    CSPPlus_CommitInitialization();
    CspPlusInitStatusV1 st{};
    st.structSize = sizeof(st);
    const bool got = CSPPlus_GetInitStatusV1(&st);
    CSPPLUS_REQUIRE(got);
    CSPPLUS_REQUIRE(st.phase == CSPPLUS_INIT_PHASE_READY);
    CSPPLUS_REQUIRE((st.flags & CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS) == CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS);
    CSPPLUS_REQUIRE(CSPPlus_IsInitStatusCommittedUsable(&st) == 1);
    CSPPLUS_REQUIRE(CSPPlus_IsInitStatusSatisfyingPolicy(&st, CSPPLUS_CORE_REQUIRE_COMMITTED) == 1);
}

void TestWave0MandatoryCommitFlagContractMatrix() {
    // R01 / S03: Verify Core status contract agrees 100% with Wave 0 CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS (all 5 bits).
    CSPPLUS_REQUIRE(kMandatoryCommitFlags == CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS);

    CspPlusInitStatusV1 base{};
    base.structSize = sizeof(CspPlusInitStatusV1);
    base.abiVersion = CSPPLUS_INIT_STATUS_ABI_V1;
    base.phase = CSPPLUS_INIT_PHASE_READY;
    base.flags = CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS;
    base.requiredTotal = 3u;
    base.requiredSucceeded = 3u;
    base.optionalTotal = 2u;
    base.optionalSucceeded = 2u;
    CSPPLUS_REQUIRE(CSPPlus_IsInitStatusAbiValid(&base) == 1);
    CSPPLUS_REQUIRE(CSPPlus_IsInitStatusCommittedUsable(&base) == 1);
    CSPPLUS_REQUIRE(CSPPlus_IsInitStatusSatisfyingPolicy(&base, CSPPLUS_CORE_REQUIRE_COMMITTED) == 1);

    // Dropping ANY single mandatory bit (including POST_BATCH_OK!) MUST fail CommittedUsable & BOTH policies!
    const uint32_t bits[5] = {
        CSPPLUS_INIT_FLAG_REQUIRED_OK,
        CSPPLUS_INIT_FLAG_HOOKS_COMMITTED,
        CSPPLUS_INIT_FLAG_HOOKS_SEALED,
        CSPPLUS_INIT_FLAG_COMPANION_COMMIT,
        CSPPLUS_INIT_FLAG_POST_BATCH_OK,
    };
    for (uint32_t bit : bits) {
        CspPlusInitStatusV1 missing = base;
        missing.flags &= ~bit;
        CSPPLUS_REQUIRE(CSPPlus_IsInitStatusCommittedUsable(&missing) == 0);
        CSPPLUS_REQUIRE(CSPPlus_IsInitStatusSatisfyingPolicy(&missing, CSPPLUS_CORE_REQUIRE_COMMITTED) == 0);
        CSPPLUS_REQUIRE(CSPPlus_IsInitStatusSatisfyingPolicy(&missing, CSPPLUS_CORE_ALLOW_PREPARED_OR_OK) == 0);
    }

    // PREPARED + REQUIRED_OK satisfies ALLOW_PREPARED_OR_OK only, NEVER REQUIRE_COMMITTED!
    CspPlusInitStatusV1 prep = base;
    prep.phase = CSPPLUS_INIT_PHASE_PREPARED;
    prep.flags = CSPPLUS_INIT_FLAG_REQUIRED_OK;
    CSPPLUS_REQUIRE(CSPPlus_IsInitStatusCommittedUsable(&prep) == 0);
    CSPPLUS_REQUIRE(CSPPlus_IsInitStatusSatisfyingPolicy(&prep, CSPPLUS_CORE_REQUIRE_COMMITTED) == 0);
    CSPPLUS_REQUIRE(CSPPlus_IsInitStatusSatisfyingPolicy(&prep, CSPPLUS_CORE_ALLOW_PREPARED_OR_OK) == 1);

    // Contradictory READY (optionalSucceeded < optionalTotal) MUST fail; DEGRADED MUST pass!
    CspPlusInitStatusV1 contraReady = base;
    contraReady.optionalSucceeded = 1u;
    CSPPLUS_REQUIRE(CSPPlus_IsInitStatusCommittedUsable(&contraReady) == 0);
    CspPlusInitStatusV1 validDeg = contraReady;
    validDeg.phase = CSPPLUS_INIT_PHASE_DEGRADED;
    CSPPLUS_REQUIRE(CSPPlus_IsInitStatusCommittedUsable(&validDeg) == 1);

    // ROLLBACK_BROKEN invalidates all policies!
    CspPlusInitStatusV1 broken = base;
    broken.flags |= CSPPLUS_INIT_FLAG_ROLLBACK_BROKEN;
    CSPPLUS_REQUIRE(CSPPlus_IsInitStatusCommittedUsable(&broken) == 0);
    CSPPLUS_REQUIRE(CSPPlus_IsInitStatusSatisfyingPolicy(&broken, CSPPLUS_CORE_ALLOW_PREPARED_OR_OK) == 0);
}

void TestRollbackBrokenLocksOutRetry() {
    ResetAll();
    const bool initOk = CSPPlus_Initialize();
    CSPPLUS_REQUIRE(initOk);

    gCfg.hooksSealRet = false;
    gCfg.compAbortRet = false; // Simulate unrecoverable rollback failure
    CspPlusInitStatusV1 st{};
    st.structSize = sizeof(st);
    const bool commitOk = CSPPlus_CommitInitializationV2(&st);
    CSPPLUS_REQUIRE(!commitOk);
    CSPPLUS_REQUIRE(st.phase == CSPPLUS_INIT_PHASE_FAILED);
    CSPPLUS_REQUIRE((st.flags & CSPPLUS_INIT_FLAG_ROLLBACK_BROKEN) != 0u);

    // Subsequent re-init and commit must be rejected cleanly
    gCfg.hooksSealRet = true;
    gCfg.compAbortRet = true;
    const bool retryInit = CSPPlus_Initialize();
    CSPPLUS_REQUIRE(!retryInit);
    const bool retryCommit = CSPPlus_CommitInitializationV2(&st);
    CSPPLUS_REQUIRE(!retryCommit);
    CSPPLUS_REQUIRE((st.flags & CSPPLUS_INIT_FLAG_ROLLBACK_BROKEN) != 0u);
}

} // namespace

int main() {
    TestNotPreparedAndInvalidStructSize();
    TestRequiredModuleFailureBlocksInitAndAllowsRetry();
    TestCompanionFoundationFailureNoOrBypass();
    TestHooksCommitFailureRollsBackAndRetries();
    TestPostBatchFailureRollsBackAndRetries();
    TestHooksSealFailureRollsBackAndRetries();
    TestOptionalModuleDegradedAndIdempotentCommit();
    TestLegacyCommitDelegatesToV2();
    TestWave0MandatoryCommitFlagContractMatrix();
    TestRollbackBrokenLocksOutRetry();
    CspPlusInternal::SetCoreLifecycleTestSeamForTests(nullptr);
    std::puts("PASS core_lifecycle_r01_tests: required/optional tiers, CommitV2, GetInitStatusV1, rollback & safe retry");
    return 0;
}
