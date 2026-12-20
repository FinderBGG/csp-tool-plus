#pragma once
/*
 * CspPlusInternal.h — Internal coordination helpers shared inside
 * cspplus-clean/core/ and cspplus-clean/ui/.
 *
 * Strictly internal to CSPPlusCore.dll (never exported; Wave 0 contracts in
 * cspplus-clean/include/ remain untouched).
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
#include <string>

#include "CspPlusCoreApi.h"

namespace CspPlusInternal {

// Core module handle registration (set by DllMain on DLL_PROCESS_ATTACH).
void SetCoreModuleHandle(HMODULE mod) noexcept;
HMODULE GetCoreModuleHandle() noexcept;

// Canonical 5.1.0 RVA lookup via Profile v2 channelA.core.constants.canonicalRvas
// (zero JsonCpp dependency; parses HostProfileV2::rawJsonUtf8 once on demand).
uint32_t LookupCanonical510Rva(uint32_t canonical510Rva) noexcept;

// Companion core lifecycle reports & hooks implemented by CSPIdleGate.cpp (R01).
struct ModuleInitReport {
    uint32_t requiredTotal = 0;
    uint32_t requiredSucceeded = 0;
    uint32_t optionalTotal = 0;
    uint32_t optionalSucceeded = 0;
    bool anySucceeded = false;
};

struct CompanionInitReport {
    bool foundationOk = false;
    bool preCommitBatchOk = false;
    bool anyModuleActive = false;
    uint32_t requiredTotal = 0;
    uint32_t requiredSucceeded = 0;
    uint32_t optionalTotal = 0;
    uint32_t optionalSucceeded = 0;
    char reason[64]{};
};

struct CompanionCommitReport {
    bool hookConflict = false;
    bool postBatchOk = false;
    bool commitOk = false;
    uint32_t optionalTotal = 0;
    uint32_t optionalSucceeded = 0;
    char reason[64]{};
};

bool InitializeModulesWithReport(ModuleInitReport* outReport) noexcept;
bool InitializeCompanionCoreWithReport(HMODULE selfModule, CompanionInitReport* outReport);
bool CommitCompanionCoreWithReport(CompanionCommitReport* outReport);
bool InitializeCompanionCore(HMODULE selfModule);
bool AbortCompanionCore();
void CommitCompanionCore();

// Optional internal lifecycle seam used exclusively by R01 unit tests (all null in production).
struct CoreLifecycleTestSeam {
    bool (*initCompanion)(HMODULE selfModule, CompanionInitReport* outReport) = nullptr;
    bool (*commitCompanion)(CompanionCommitReport* outReport) = nullptr;
    bool (*abortCompanion)() = nullptr;
    bool (*hooksCommit)() = nullptr;
    bool (*hooksSeal)() = nullptr;
    bool (*hooksPatchHealthy)() = nullptr;
};
void SetCoreLifecycleTestSeamForTests(const CoreLifecycleTestSeam* seam) noexcept;
void ResetCoreLifecycleStateForTests() noexcept;

// Filter live-preview state query implemented by CspPlusMenu.cpp.
int QueryFilterPreviewEnabled() noexcept;

// Smooth filter presence synchronization helper (for WorkTimeSettings UI).
std::atomic<uint64_t>& SmoothFiltersMaskAtom() noexcept;
uint64_t GetLoadedSmoothFiltersMask() noexcept;
void NotifySmoothFilterLoaded(const char* name) noexcept;

// Internal native message box entrypoint used by CspPlusHost::ShowNativeMessage.
void InitNativeMessageBox() noexcept;
int ShowNativeMessageBoxOwned(HWND owner, const wchar_t* title, const wchar_t* text, unsigned kind, bool confirm) noexcept;

// Optional config INI path override (used by unit tests to isolate INI I/O).
void SetConfigIniPathOverrideForTests(const wchar_t* iniPath);
void ClearConfigIniPathOverrideForTests();

// Optional Profile v2 override (used by core API unit tests).
void ResetCoreModuleRegistryForTests() noexcept;

} // namespace CspPlusInternal
