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

namespace CspPlusInternal {
namespace {
SRWLOCK gCoreLifecycleLock = SRWLOCK_INIT;
bool gCorePrepared = false;
bool gCoreCommitted = false;
bool gCoreRollbackBroken = false;
bool gCoreAbortedOnce = false;

bool ShowAboutChain() noexcept {
    if (ShowAboutDialog()) return true;
    try {
        return NativeAboutDialog::Show();
    } catch (...) {
        return false;
    }
}
} // namespace

} // namespace CspPlusInternal

extern "C" {

CSPPLUS_EXPORT bool CSPPlus_Initialize(void) {
    AcquireSRWLockExclusive(&CspPlusInternal::gCoreLifecycleLock);
    if (CspPlusInternal::gCoreRollbackBroken) {
        ReleaseSRWLockExclusive(&CspPlusInternal::gCoreLifecycleLock);
        return false;
    }
    if (CspPlusInternal::gCorePrepared) {
        ReleaseSRWLockExclusive(&CspPlusInternal::gCoreLifecycleLock);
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
    const bool companionOk = CspPlusInternal::InitializeCompanionCore(self);
    CspPlusInternal::InitNativeMessageBox();
    const bool modulesOk = CspPlus::CspPlusModules::InitializeAll();
    const bool ok = companionOk || modulesOk;

    CspPlusInternal::gCorePrepared = ok;
    CspPlusInternal::gCoreCommitted = false;
    ReleaseSRWLockExclusive(&CspPlusInternal::gCoreLifecycleLock);
    return ok;
}

CSPPLUS_EXPORT void CSPPlus_AbortInitialization(void) {
    AcquireSRWLockExclusive(&CspPlusInternal::gCoreLifecycleLock);
    CspPlus::CspPlusModules::ShutdownAll();
    CspPlus::CspPlusHooks::Abort();
    const bool ok = CspPlusInternal::AbortCompanionCore();
    CspPlusInternal::gCorePrepared = false;
    CspPlusInternal::gCoreCommitted = false;
    CspPlusInternal::gCoreAbortedOnce = true;
    if (!ok) {
        CspPlusInternal::gCoreRollbackBroken = true;
    }
    ReleaseSRWLockExclusive(&CspPlusInternal::gCoreLifecycleLock);
}

CSPPLUS_EXPORT void CSPPlus_CommitInitialization(void) {
    AcquireSRWLockExclusive(&CspPlusInternal::gCoreLifecycleLock);
    if (!CspPlusInternal::gCorePrepared || CspPlusInternal::gCoreCommitted) {
        ReleaseSRWLockExclusive(&CspPlusInternal::gCoreLifecycleLock);
        return;
    }
    CspPlusInternal::gCoreCommitted = true;
    (void)CspPlus::CspPlusHooks::Commit();
    CspPlusInternal::CommitCompanionCore();
    (void)CspPlus::CspPlusHooks::Seal();
    ReleaseSRWLockExclusive(&CspPlusInternal::gCoreLifecycleLock);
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
