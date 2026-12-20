/*
 * CspPlusCoreMain.cpp — DLL Entrypoint & Frozen External C ABI Exports
 *
 * Implements the frozen Wave 0 C ABI in CspPlusExports.h for CSPPlusCore.dll
 * with ZERO KERNEL32 proxy forwarders, ZERO third-party UI/audio symbols,
 * and ZERO retired cross-DLL UI/string/config exports.
 */

#include "CspPlusCoreApi.h"
#include "CspPlusExports.h"
#include "CspPlusInternal.h"
#include "CspPlus.h"
#include "HostProfileSession.h"
#include "NativeAboutDialog.h"

#include <atomic>
#include <cstring>

namespace CspPlusInternal {
namespace {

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

SRWLOCK gCoreLifecycleLock = SRWLOCK_INIT;
bool gCorePrepared = false;
bool gCoreCommitted = false;
bool gCoreRollbackBroken = false;
bool gCoreAbortedOnce = false;

CompanionInitReport gLastCompanionInit{};
ModuleInitReport gLastModuleInit{};
CspPlusInitStatusV1 gInitStatus{};
CoreLifecycleTestSeam gTestSeam{};
bool gHasTestSeam = false;

void SetStatusReason(CspPlusInitStatusV1& st, const char* reason) noexcept {
    std::memset(st.reason, 0, sizeof(st.reason));
    if (reason && *reason) {
        strncpy_s(st.reason, sizeof(st.reason), reason, _TRUNCATE);
    }
}

void ResetStatusLocked(CspPlusInitPhase phase, uint32_t flags, const char* reason) noexcept {
    std::memset(&gInitStatus, 0, sizeof(gInitStatus));
    gInitStatus.structSize = sizeof(CspPlusInitStatusV1);
    gInitStatus.abiVersion = CSPPLUS_INIT_STATUS_ABI_V1;
    gInitStatus.phase = static_cast<uint32_t>(phase);
    gInitStatus.flags = flags;
    SetStatusReason(gInitStatus, reason);
}

bool ValidateOutStatusArg(const CspPlusInitStatusV1* outStatus) noexcept {
    if (!outStatus) return true;
    return outStatus->structSize == 0u || outStatus->structSize >= sizeof(CspPlusInitStatusV1);
}

void CopyStatusOutLocked(CspPlusInitStatusV1* outStatus) noexcept {
    if (!outStatus) return;
    gInitStatus.structSize = sizeof(CspPlusInitStatusV1);
    gInitStatus.abiVersion = CSPPLUS_INIT_STATUS_ABI_V1;
    *outStatus = gInitStatus;
}

bool CallInitCompanion(HMODULE self, CompanionInitReport* outRep) {
    if (gHasTestSeam && gTestSeam.initCompanion) {
        return gTestSeam.initCompanion(self, outRep);
    }
    return InitializeCompanionCoreWithReport(self, outRep);
}

bool CallCommitCompanion(CompanionCommitReport* outRep) {
    if (gHasTestSeam && gTestSeam.commitCompanion) {
        return gTestSeam.commitCompanion(outRep);
    }
    return CommitCompanionCoreWithReport(outRep);
}

bool CallAbortCompanion() {
    if (gHasTestSeam && gTestSeam.abortCompanion) {
        return gTestSeam.abortCompanion();
    }
    return AbortCompanionCore();
}

bool CallHooksCommit() noexcept {
    if (gHasTestSeam && gTestSeam.hooksCommit) {
        return gTestSeam.hooksCommit();
    }
    return CspPlus::CspPlusHooks::Commit();
}

bool CallHooksSeal() noexcept {
    if (gHasTestSeam && gTestSeam.hooksSeal) {
        return gTestSeam.hooksSeal();
    }
    return CspPlus::CspPlusHooks::Seal();
}

bool CallHooksPatchHealthy() noexcept {
    if (gHasTestSeam && gTestSeam.hooksPatchHealthy) {
        return gTestSeam.hooksPatchHealthy();
    }
    return CspPlus::CspPlusHooks::PatchStateHealthy();
}

bool PerformRollbackLocked() noexcept {
    CspPlus::CspPlusModules::ShutdownAll();
    CspPlus::CspPlusHooks::Abort();
    const bool companionAborted = CallAbortCompanion();
    const bool hooksHealthy = CallHooksPatchHealthy();
    gCorePrepared = false;
    gCoreCommitted = false;
    gCoreAbortedOnce = true;
    if (!companionAborted || !hooksHealthy) {
        gCoreRollbackBroken = true;
        return false;
    }
    return true;
}

bool ShowAboutChain() noexcept {
    if (ShowAboutDialog()) return true;
    try {
        return NativeAboutDialog::Show();
    } catch (...) {
        return false;
    }
}

} // namespace

void SetCoreLifecycleTestSeamForTests(const CoreLifecycleTestSeam* seam) noexcept {
    ScopedSrwExclusive guard(gCoreLifecycleLock);
    if (seam) {
        gTestSeam = *seam;
        gHasTestSeam = true;
    } else {
        gTestSeam = {};
        gHasTestSeam = false;
    }
}

void ResetCoreLifecycleStateForTests() noexcept {
    ScopedSrwExclusive guard(gCoreLifecycleLock);
    gCorePrepared = false;
    gCoreCommitted = false;
    gCoreRollbackBroken = false;
    gCoreAbortedOnce = false;
    gLastCompanionInit = {};
    gLastModuleInit = {};
    ResetStatusLocked(CSPPLUS_INIT_PHASE_IDLE, 0u, "idle");
}

} // namespace CspPlusInternal

extern "C" {

CSPPLUS_EXPORT bool CSPPlus_Initialize(void) {
    CspPlusInternal::ScopedSrwExclusive guard(CspPlusInternal::gCoreLifecycleLock);
    if (CspPlusInternal::gCoreRollbackBroken) {
        CspPlusInternal::ResetStatusLocked(
            CSPPLUS_INIT_PHASE_FAILED,
            CSPPLUS_INIT_FLAG_ROLLBACK_BROKEN,
            "rollback_broken");
        return false;
    }
    if (CspPlusInternal::gCorePrepared) {
        return true;
    }

    HMODULE self = CspPlusInternal::GetCoreModuleHandle();
    CspPlus::CspPlusHost::Log(
        "Core",
        CspPlusInternal::gCoreAbortedOnce
            ? "=== CSPPlusCore re-initialization after abort ==="
            : "=== CSPPlusCore initialization ===");

    CspPlus::AboutDialogProvider aboutProv{};
    aboutProv.showAbout = &CspPlusInternal::ShowAboutChain;
    CspPlus::CspPlusModules::RegisterAboutDialogProvider(aboutProv);

    CspPlus::CspPlusHooks::Begin();

    CspPlusInternal::CompanionInitReport compInit{};
    const bool companionOk = CspPlusInternal::CallInitCompanion(self, &compInit);
    CspPlusInternal::InitNativeMessageBox();

    CspPlusInternal::ModuleInitReport modInit{};
    const bool modulesReqOk = CspPlusInternal::InitializeModulesWithReport(&modInit);

    const uint32_t effectiveCompReqTotal = compInit.requiredTotal > 0u ? compInit.requiredTotal : 1u;
    const uint32_t effectiveCompReqOk =
        (compInit.requiredTotal > 0u)
            ? compInit.requiredSucceeded
            : ((companionOk && compInit.foundationOk && compInit.preCommitBatchOk) ? 1u : 0u);

    const uint32_t reqTotal = effectiveCompReqTotal + modInit.requiredTotal;
    const uint32_t reqSucceeded = effectiveCompReqOk + modInit.requiredSucceeded;
    const uint32_t optTotal = compInit.optionalTotal + modInit.optionalTotal;
    const uint32_t optSucceeded = compInit.optionalSucceeded + modInit.optionalSucceeded;

    const bool requiredOk =
        companionOk &&
        compInit.foundationOk &&
        compInit.preCommitBatchOk &&
        modulesReqOk &&
        (reqSucceeded == reqTotal) &&
        CspPlusInternal::CallHooksPatchHealthy();

    CspPlusInternal::gLastCompanionInit = compInit;
    CspPlusInternal::gLastModuleInit = modInit;

    if (!requiredOk) {
        const char* failReason = "required_init_failed";
        if (!compInit.foundationOk) {
            failReason = compInit.reason[0] ? compInit.reason : "companion_foundation_failed";
        } else if (compInit.requiredSucceeded < compInit.requiredTotal) {
            failReason = compInit.reason[0] ? compInit.reason : "required_companion_failed";
        } else if (!compInit.preCommitBatchOk || !companionOk) {
            failReason = compInit.reason[0] ? compInit.reason : "companion_precommit_failed";
        } else if (!modulesReqOk || modInit.requiredSucceeded < modInit.requiredTotal) {
            failReason = "required_module_failed";
        } else if (!CspPlusInternal::CallHooksPatchHealthy()) {
            failReason = "patch_state_unhealthy";
        }

        const bool rollbackOk = CspPlusInternal::PerformRollbackLocked();
        uint32_t flags = rollbackOk ? 0u : CSPPLUS_INIT_FLAG_ROLLBACK_BROKEN;
        CspPlusInternal::ResetStatusLocked(
            CSPPLUS_INIT_PHASE_FAILED,
            flags,
            rollbackOk ? failReason : "init_rollback_broken");
        CspPlusInternal::gInitStatus.requiredTotal = reqTotal;
        CspPlusInternal::gInitStatus.requiredSucceeded = reqSucceeded;
        CspPlusInternal::gInitStatus.optionalTotal = optTotal;
        CspPlusInternal::gInitStatus.optionalSucceeded = optSucceeded;
        return false;
    }

    CspPlusInternal::gCorePrepared = true;
    CspPlusInternal::gCoreCommitted = false;
    CspPlusInternal::ResetStatusLocked(
        CSPPLUS_INIT_PHASE_PREPARED,
        CSPPLUS_INIT_FLAG_REQUIRED_OK,
        "prepared");
    CspPlusInternal::gInitStatus.requiredTotal = reqTotal;
    CspPlusInternal::gInitStatus.requiredSucceeded = reqSucceeded;
    CspPlusInternal::gInitStatus.optionalTotal = optTotal;
    CspPlusInternal::gInitStatus.optionalSucceeded = optSucceeded;
    return true;
}

CSPPLUS_EXPORT void CSPPlus_AbortInitialization(void) {
    CspPlusInternal::ScopedSrwExclusive guard(CspPlusInternal::gCoreLifecycleLock);
    const bool rollbackOk = CspPlusInternal::PerformRollbackLocked();
    CspPlusInternal::ResetStatusLocked(
        rollbackOk ? CSPPLUS_INIT_PHASE_IDLE : CSPPLUS_INIT_PHASE_FAILED,
        rollbackOk ? 0u : CSPPLUS_INIT_FLAG_ROLLBACK_BROKEN,
        rollbackOk ? "aborted" : "abort_rollback_broken");
}

CSPPLUS_EXPORT bool CSPPlus_CommitInitializationV2(CspPlusInitStatusV1* outStatus) {
    if (!CspPlusInternal::ValidateOutStatusArg(outStatus)) {
        return false;
    }
    CspPlusInternal::ScopedSrwExclusive guard(CspPlusInternal::gCoreLifecycleLock);
    if (CspPlusInternal::gCoreRollbackBroken) {
        if (CspPlusInternal::gInitStatus.phase != CSPPLUS_INIT_PHASE_FAILED) {
            CspPlusInternal::ResetStatusLocked(
                CSPPLUS_INIT_PHASE_FAILED,
                CSPPLUS_INIT_FLAG_ROLLBACK_BROKEN,
                "rollback_broken");
        }
        CspPlusInternal::CopyStatusOutLocked(outStatus);
        return false;
    }
    if (CspPlusInternal::gCoreCommitted) {
        CspPlusInternal::CopyStatusOutLocked(outStatus);
        return CspPlusInternal::gInitStatus.phase == CSPPLUS_INIT_PHASE_READY ||
               CspPlusInternal::gInitStatus.phase == CSPPLUS_INIT_PHASE_DEGRADED;
    }
    if (!CspPlusInternal::gCorePrepared) {
        CspPlusInternal::ResetStatusLocked(CSPPLUS_INIT_PHASE_FAILED, 0u, "not_prepared");
        CspPlusInternal::CopyStatusOutLocked(outStatus);
        return false;
    }

    const uint32_t reqTotal = CspPlusInternal::gInitStatus.requiredTotal;
    const uint32_t reqSucceeded = CspPlusInternal::gInitStatus.requiredSucceeded;
    uint32_t optTotal = CspPlusInternal::gLastCompanionInit.optionalTotal +
                        CspPlusInternal::gLastModuleInit.optionalTotal;
    uint32_t optSucceeded = CspPlusInternal::gLastCompanionInit.optionalSucceeded +
                            CspPlusInternal::gLastModuleInit.optionalSucceeded;
    uint32_t flags = CSPPLUS_INIT_FLAG_REQUIRED_OK;

    auto failAndRollback = [&](const char* reason) -> bool {
        const bool rollbackOk = CspPlusInternal::PerformRollbackLocked();
        const uint32_t failFlags = rollbackOk ? 0u : CSPPLUS_INIT_FLAG_ROLLBACK_BROKEN;
        CspPlusInternal::ResetStatusLocked(
            CSPPLUS_INIT_PHASE_FAILED,
            failFlags,
            rollbackOk ? reason : "commit_rollback_broken");
        CspPlusInternal::gInitStatus.requiredTotal = reqTotal;
        CspPlusInternal::gInitStatus.requiredSucceeded = reqSucceeded;
        CspPlusInternal::gInitStatus.optionalTotal = optTotal;
        CspPlusInternal::gInitStatus.optionalSucceeded = optSucceeded;
        CspPlusInternal::CopyStatusOutLocked(outStatus);
        return false;
    };

    // 1. Commit MinHook & transactional code patches FIRST (do NOT mark committed early).
    if (!CspPlusInternal::CallHooksCommit()) {
        return failAndRollback("hooks_commit_failed");
    }
    flags |= CSPPLUS_INIT_FLAG_HOOKS_COMMITTED;

    // 2. Commit companion post-commit hooks & verify no pre-commit collision.
    CspPlusInternal::CompanionCommitReport compCommit{};
    const bool companionCommitOk = CspPlusInternal::CallCommitCompanion(&compCommit);
    optTotal += compCommit.optionalTotal;
    optSucceeded += compCommit.optionalSucceeded;
    if (!companionCommitOk || !compCommit.commitOk || !compCommit.postBatchOk || compCommit.hookConflict) {
        const char* reason = compCommit.reason[0]
            ? compCommit.reason
            : (!compCommit.postBatchOk ? "post_batch_commit_failed" : "companion_commit_failed");
        return failAndRollback(reason);
    }
    flags |= CSPPLUS_INIT_FLAG_COMPANION_COMMIT | CSPPLUS_INIT_FLAG_POST_BATCH_OK;

    // 3. Seal hook transaction permanently.
    if (!CspPlusInternal::CallHooksSeal()) {
        return failAndRollback("hooks_seal_failed");
    }
    flags |= CSPPLUS_INIT_FLAG_HOOKS_SEALED;

    // 4. Final patch-state health & canonical mandatory-flag invariant check before publishing committed state (R01).
    if (!CspPlusInternal::CallHooksPatchHealthy()) {
        return failAndRollback("patch_state_unhealthy");
    }
    if ((flags & CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS) != CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS) {
        return failAndRollback("missing_mandatory_commit_flags");
    }

    // Only mark committed AFTER every mandatory commit/post-batch/seal check succeeded.
    CspPlusInternal::gCoreCommitted = true;
    const bool degraded = (optTotal > optSucceeded);
    CspPlusInternal::ResetStatusLocked(
        degraded ? CSPPLUS_INIT_PHASE_DEGRADED : CSPPLUS_INIT_PHASE_READY,
        flags,
        degraded ? "optional_degraded" : "ready");
    CspPlusInternal::gInitStatus.requiredTotal = reqTotal;
    CspPlusInternal::gInitStatus.requiredSucceeded = reqSucceeded;
    CspPlusInternal::gInitStatus.optionalTotal = optTotal;
    CspPlusInternal::gInitStatus.optionalSucceeded = optSucceeded;
    CspPlusInternal::CopyStatusOutLocked(outStatus);
    return true;
}

CSPPLUS_EXPORT void CSPPlus_CommitInitialization(void) {
    (void)CSPPlus_CommitInitializationV2(nullptr);
}

CSPPLUS_EXPORT bool CSPPlus_GetInitStatusV1(CspPlusInitStatusV1* outStatus) {
    if (!outStatus || !CspPlusInternal::ValidateOutStatusArg(outStatus)) {
        return false;
    }
    CspPlusInternal::ScopedSrwShared guard(CspPlusInternal::gCoreLifecycleLock);
    CspPlusInternal::CopyStatusOutLocked(outStatus);
    return true;
}

CSPPLUS_EXPORT bool CSPPlus_GetBrushBridgeV1(CspModBrushBridgeV1* out) {
    return CspPlus::CspPlusModules::QueryBrushBridgeV1(out);
}

CSPPLUS_EXPORT bool CSPMOD_GetBrushBridgeV1(CspModBrushBridgeV1* out) {
    return CspPlus::CspPlusModules::QueryBrushBridgeV1(out);
}

CSPPLUS_EXPORT void CSPPlus_LogDiagnostic(const char* message) {
    CspPlus::CspPlusHost::Log("Diag", message);
}

} // extern "C"

BOOL WINAPI DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        CspPlusInternal::SetCoreModuleHandle(module);
    } else if (reason == DLL_PROCESS_DETACH) {
        CspProfileV2::HostProfileSession::MarkStartupHealthyOnProcessDetach();
    }
    return TRUE;
}
