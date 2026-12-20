#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstdio>
#include <cstdint>
#include <cwchar>
#include "CspPlusExports.h"

namespace CspPlusFilter {

// S03: Canonicalize path via GetFullPathNameW and compare case-insensitively.
inline bool NormalizePathW(const wchar_t* inPath, wchar_t* outPath, DWORD outChars) noexcept {
    if (!inPath || !*inPath || !outPath || outChars < 4) return false;
    const DWORD n = GetFullPathNameW(inPath, outChars, outPath, nullptr);
    return n > 0 && n < outChars;
}

inline bool BuildExpectedCorePathW(const wchar_t* hostDirOverride, wchar_t* outPath, DWORD outChars) noexcept {
    if (!outPath || outChars < 32) return false;
    wchar_t dirBuf[32768]{};
    if (hostDirOverride && *hostDirOverride) {
        const size_t len = std::wcslen(hostDirOverride);
        if (len == 0 || len + 32 >= _countof(dirBuf)) return false;
        wmemcpy(dirBuf, hostDirOverride, len);
        dirBuf[len] = L'\0';
        if (dirBuf[len - 1] != L'\\' && dirBuf[len - 1] != L'/') {
            dirBuf[len] = L'\\';
            dirBuf[len + 1] = L'\0';
        }
    } else {
        const DWORD n = GetModuleFileNameW(nullptr, dirBuf, static_cast<DWORD>(_countof(dirBuf)));
        if (!n || n >= _countof(dirBuf) - 32) return false;
        dirBuf[n] = L'\0';
        wchar_t* slash = std::wcsrchr(dirBuf, L'\\');
        if (!slash) slash = std::wcsrchr(dirBuf, L'/');
        if (!slash) return false;
        slash[1] = L'\0';
    }
    if (wcscat_s(dirBuf, _countof(dirBuf), CSPPLUS_CORE_DLL_NAME_W) != 0) return false;
    return NormalizePathW(dirBuf, outPath, outChars);
}

// S03: Strictly validates a candidate CSPPlusCore.dll handle against:
//  1) expected canonical host directory path,
//  2) required frozen V2 core ABI exports, AND
//  3) live CSPPlus_GetInitStatusV1() ABI version, structSize, phase, rollback health,
//     and all 5 mandatory commit flags (CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS) per policy.
// Retired legacy DLL fallback branches are permanently removed.
inline HMODULE VerifyCoreModuleHandle(
    HMODULE candidate,
    const wchar_t* expectedHostDirOverride = nullptr,
    const char** outReason = nullptr,
    CspPlusCoreResolvePolicy policy = CSPPLUS_CORE_REQUIRE_COMMITTED,
    CspPlusInitStatusV1* outStatus = nullptr) noexcept
{
    auto setReason = [&](const char* r) noexcept {
        if (outReason) *outReason = r;
    };
    if (outStatus) {
        *outStatus = CspPlusInitStatusV1{};
    }
    if (!candidate) {
        setReason("not_loaded");
        return nullptr;
    }

    wchar_t expectedPath[32768]{};
    if (!BuildExpectedCorePathW(expectedHostDirOverride, expectedPath, static_cast<DWORD>(_countof(expectedPath)))) {
        setReason("expected_path_error");
        return nullptr;
    }

    wchar_t rawActualPath[32768]{};
    const DWORD actualLen = GetModuleFileNameW(candidate, rawActualPath, static_cast<DWORD>(_countof(rawActualPath)));
    if (!actualLen || actualLen >= _countof(rawActualPath)) {
        setReason("actual_path_error");
        return nullptr;
    }
    rawActualPath[actualLen] = L'\0';

    wchar_t actualPath[32768]{};
    if (!NormalizePathW(rawActualPath, actualPath, static_cast<DWORD>(_countof(actualPath)))) {
        setReason("actual_path_normalize_error");
        return nullptr;
    }

    if (_wcsicmp(actualPath, expectedPath) != 0) {
        setReason("path_mismatch");
        return nullptr;
    }

    // Verify required frozen Core exports (including V2 status ABI) before invoking handshake.
    auto fnGetStatus = reinterpret_cast<PFN_CSPPlus_GetInitStatusV1>(
        GetProcAddress(candidate, CSPPLUS_SYM_GET_INIT_STATUS_V1));
    if (!GetProcAddress(candidate, CSPPLUS_SYM_NOTIFY_SMOOTH_FILTER_LOADED) ||
        !GetProcAddress(candidate, CSPPLUS_SYM_IS_FILTER_PREVIEW_ENABLED) ||
        !GetProcAddress(candidate, CSPPLUS_SYM_LOG_DIAGNOSTIC) ||
        !fnGetStatus) {
        setReason("missing_required_exports");
        return nullptr;
    }

    // S03: Invoke CSPPlus_GetInitStatusV1 and verify ABI version, structSize, phase, and all 5 mandatory flags.
    CspPlusInitStatusV1 st{};
    st.structSize = sizeof(CspPlusInitStatusV1);
    if (!fnGetStatus(&st)) {
        setReason("status_query_failed");
        return nullptr;
    }
    if (outStatus) {
        *outStatus = st;
    }
    if (!CSPPlus_IsInitStatusAbiValid(&st)) {
        setReason("status_abi_invalid");
        return nullptr;
    }
    if ((st.flags & static_cast<uint32_t>(CSPPLUS_INIT_FLAG_ROLLBACK_BROKEN)) != 0u) {
        setReason("status_rollback_broken");
        return nullptr;
    }
    if (!CSPPlus_IsInitStatusSatisfyingPolicy(&st, policy)) {
        if (st.phase == static_cast<uint32_t>(CSPPLUS_INIT_PHASE_READY) ||
            st.phase == static_cast<uint32_t>(CSPPLUS_INIT_PHASE_DEGRADED)) {
            if ((st.flags & CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS) != CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS) {
                setReason("status_missing_mandatory_flags");
                return nullptr;
            }
            if (st.requiredTotal > 0u && st.requiredSucceeded < st.requiredTotal) {
                setReason("status_contradictory_required_count");
                return nullptr;
            }
            if (st.phase == static_cast<uint32_t>(CSPPLUS_INIT_PHASE_READY) &&
                st.optionalTotal > st.optionalSucceeded) {
                setReason("status_contradictory_ready_optional");
                return nullptr;
            }
        }
        setReason(policy == CSPPLUS_CORE_REQUIRE_COMMITTED
                      ? "status_phase_not_committed"
                      : "status_phase_not_prepared_or_ok");
        return nullptr;
    }

    setReason("verified");
    return candidate;
}

// Resolves the host-resident CSPPlusCore.dll with zero static PE imports,
// canonical full-path verification, required export validation, and live
// CSPPlus_GetInitStatusV1 ABI/phase/flag policy enforcement (S03).
inline HMODULE ResolveCoreModule(
    const wchar_t* expectedHostDirOverride = nullptr,
    const char** outReason = nullptr,
    CspPlusCoreResolvePolicy policy = CSPPLUS_CORE_REQUIRE_COMMITTED,
    CspPlusInitStatusV1* outStatus = nullptr) noexcept
{
    wchar_t expectedPath[32768]{};
    if (!BuildExpectedCorePathW(expectedHostDirOverride, expectedPath, static_cast<DWORD>(_countof(expectedPath)))) {
        if (outReason) *outReason = "expected_path_error";
        return nullptr;
    }
    // Look up by full canonical path first; if absent, inspect basename only to report path_mismatch.
    HMODULE core = GetModuleHandleW(expectedPath);
    if (!core) {
        core = GetModuleHandleW(CSPPLUS_CORE_DLL_NAME_W);
    }
    return VerifyCoreModuleHandle(core, expectedHostDirOverride, outReason, policy, outStatus);
}

// Explicitly permitted during PREPARED init phase (early plugin registration during ModuleInitialize).
inline void NotifySmoothFilterLoaded(const char* filterName) noexcept {
    if (!filterName || !*filterName) return;
    if (HMODULE core = ResolveCoreModule(nullptr, nullptr, CSPPLUS_CORE_ALLOW_PREPARED_OR_OK)) {
        auto fn = reinterpret_cast<PFN_CSPPlus_NotifySmoothFilterLoaded>(
            GetProcAddress(core, CSPPLUS_SYM_NOTIFY_SMOOTH_FILTER_LOADED));
        if (fn) {
            fn(filterName);
        }
    }
}

// Runtime preview query strictly requires a fully committed READY or DEGRADED core.
inline bool IsHostPreviewEnabled() noexcept {
    if (HMODULE core = ResolveCoreModule(nullptr, nullptr, CSPPLUS_CORE_REQUIRE_COMMITTED)) {
        auto fn = reinterpret_cast<PFN_CSPPlus_IsFilterPreviewEnabled>(
            GetProcAddress(core, CSPPLUS_SYM_IS_FILTER_PREVIEW_ENABLED));
        if (fn) {
            return fn() != 0;
        }
    }
    return true;
}

// Explicitly permitted during PREPARED init phase (early diagnostic logging).
inline void LogDiagnostic(const char* message) noexcept {
    if (!message || !*message) return;
    if (HMODULE core = ResolveCoreModule(nullptr, nullptr, CSPPLUS_CORE_ALLOW_PREPARED_OR_OK)) {
        auto fn = reinterpret_cast<PFN_CSPPlus_LogDiagnostic>(
            GetProcAddress(core, CSPPLUS_SYM_LOG_DIAGNOSTIC));
        if (fn) {
            fn(message);
        }
    }
}

inline void ReportPreviewSession(
    const char* filterName,
    unsigned long long liveFrames,
    unsigned long long forcedFrames,
    bool success) noexcept
{
    if (!filterName) return;
    char msg[240]{};
    std::snprintf(
        msg, sizeof(msg),
        "%s preview session: liveFrames=%llu forcedFrames=%llu success=%d",
        filterName, liveFrames, forcedFrames, success ? 1 : 0);
    LogDiagnostic(msg);
}

} // namespace CspPlusFilter
