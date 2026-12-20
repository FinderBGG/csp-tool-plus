#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <string>
#include <HostProfileV2.h>
#include "CspPlusExports.h"

namespace CspProfileV2 {

class HostProfileSession {
public:
    static HostProfileSession& Instance() noexcept;

    // Stage A: compute host EXE SHA-256 once, select best ABI-compatible profile
    // across %LOCALAPPDATA%\CSPPlus\profiles, <install>\profiles, and builtins,
    // and evaluate CrashGuardSentinel (init.lock).
    bool EnsureStageA(HMODULE selfModule = nullptr);

    // Stage B: verify optional runtime .text section hash (for packed hosts).
    bool EnsureStageB(void* hostBase);

    const HostProfileV2View* View() const noexcept;
    const HostProfileV2* Profile() const noexcept;
    bool HasProfile() const noexcept;
    bool IsStageBValid() const noexcept;
    uint8_t StageBCodeHashState() const noexcept; // CspProfileV2::CodeHashState
    bool DevOverrideActive() const noexcept;
    const std::string& ProfileTrustNote() const noexcept;
    const std::string& ExeSha256() const noexcept;

    // Crash Guard Sentinel hooks
    bool GlobalSafeMode() const noexcept;
    bool RecordedCrashOnThisLaunch() const noexcept;
    const std::string& LastCrashedStage() const noexcept;
    bool IsStageBlocked(const char* stage, ModuleTier tier = ModuleTier::T2) const noexcept;
    void EnterStage(const char* stage);
    void MarkStartupHealthy() noexcept;
    // Lock-free, allocation-free init.lock cleanup safe for DllMain(DLL_PROCESS_DETACH).
    static void MarkStartupHealthyOnProcessDetach() noexcept;

    // Per-module status registry & compact diagnostic summary
    void SetModuleStatus(const char* moduleName, ModuleStatus status);
    ModuleStatus GetModuleStatus(const char* moduleName) const noexcept;
    bool HasVerifiedModule(const char* moduleName) const noexcept;
    std::string FormatHostSummaryLine() const;
    std::string FormatModulesSummaryLine() const;
};

} // namespace CspProfileV2

extern "C" {
CSPPLUS_EXPORT const CspProfileV2::HostProfileV2View* CSPPlus_GetHostProfileV2();
CSPPLUS_EXPORT bool CSPPlus_IsStageBlockedBySafeMode(const char* stageName, uint32_t tier);
CSPPLUS_EXPORT void CSPPlus_NotifyStageEnter(const char* stageName);
CSPPLUS_EXPORT void CSPPlus_MarkStartupHealthy();
}
