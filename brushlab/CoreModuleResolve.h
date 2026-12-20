#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstdint>
#include <cstdlib>
#include <cwchar>

#include <CspPlusExports.h>

namespace BrushLabCoreResolve {

inline const wchar_t* StripExtendedPrefix(const wchar_t* p) noexcept {
    if (!p) return L"";
    if (p[0] == L'\\' && p[1] == L'\\' && p[2] == L'?' && p[3] == L'\\') {
        return p + 4;
    }
    return p;
}

inline bool BuildExpectedCorePath(wchar_t* outPath, DWORD outChars) noexcept {
    if (!outPath || outChars < 32) return false;
    wchar_t exePath[4096]{};
    const DWORD n = GetModuleFileNameW(nullptr, exePath, static_cast<DWORD>(_countof(exePath)));
    if (!n || n >= _countof(exePath) - 32) return false;
    exePath[n] = L'\0';
    wchar_t* slash = std::wcsrchr(exePath, L'\\');
    if (!slash) slash = std::wcsrchr(exePath, L'/');
    if (!slash) return false;
    slash[1] = L'\0';
    if (wcscat_s(exePath, _countof(exePath), CSPPLUS_CORE_DLL_NAME_W) != 0) return false;
    const DWORD fn = GetFullPathNameW(exePath, outChars, outPath, nullptr);
    return fn > 0 && fn < outChars;
}

inline bool CallGetInitStatusSafe(
    PFN_CSPPlus_GetInitStatusV1 fn,
    CspPlusInitStatusV1* outStatus) noexcept {
    if (!fn || !outStatus) return false;
    __try {
        return fn(outStatus);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// S03: Strictly validates a loaded CSPPlusCore.dll handle against:
//  1) canonical <HostDir>\CSPPlusCore.dll full path,
//  2) required frozen V2 ABI exports, AND
//  3) live CSPPlus_GetInitStatusV1 handshake verifying structSize, abiVersion,
//     phase, ROLLBACK_BROKEN==0, and all 5 mandatory commit flags (incl. POST_BATCH_OK)
//     via CSPPlus_IsInitStatusSatisfyingPolicy(status, policy).
// Retired legacy dynamic fallback branches are permanently removed.
inline HMODULE VerifyCoreModuleHandle(
    HMODULE candidate,
    CspPlusCoreResolvePolicy policy = CSPPLUS_CORE_REQUIRE_COMMITTED,
    const char** rejectReasonOut = nullptr,
    CspPlusInitStatusV1* outStatus = nullptr) noexcept {
    auto fail = [&](const char* reason) noexcept -> HMODULE {
        if (rejectReasonOut) *rejectReasonOut = reason;
        return nullptr;
    };
    if (!candidate) return fail("null_handle");

    wchar_t expectedPath[4096]{};
    if (!BuildExpectedCorePath(expectedPath, static_cast<DWORD>(_countof(expectedPath)))) {
        return fail("expected_path_failed");
    }

    wchar_t rawActualPath[4096]{};
    const DWORD actualLen = GetModuleFileNameW(candidate, rawActualPath, static_cast<DWORD>(_countof(rawActualPath)));
    if (!actualLen || actualLen >= _countof(rawActualPath)) {
        return fail("actual_path_failed");
    }
    rawActualPath[actualLen] = L'\0';

    wchar_t actualPath[4096]{};
    const DWORD normLen = GetFullPathNameW(rawActualPath, static_cast<DWORD>(_countof(actualPath)), actualPath, nullptr);
    if (!normLen || normLen >= _countof(actualPath)) {
        return fail("actual_path_norm_failed");
    }

    if (_wcsicmp(StripExtendedPrefix(actualPath), StripExtendedPrefix(expectedPath)) != 0) {
        return fail("path_mismatch");
    }

    // Verify frozen Core V2 exports before trusting handshake.
    const FARPROC pGetProfile = GetProcAddress(candidate, CSPPLUS_SYM_GET_HOST_PROFILE_V2);
    const FARPROC pGetInitStatus = GetProcAddress(candidate, CSPPLUS_SYM_GET_INIT_STATUS_V1);
    const FARPROC pGetBridge = GetProcAddress(candidate, CSPPLUS_SYM_GET_BRUSH_BRIDGE_V1);
    if (!pGetProfile || !pGetInitStatus || !pGetBridge) {
        return fail("missing_exports");
    }

    // S03: Invoke CSPPlus_GetInitStatusV1 and verify ABI version, structSize, phase, and flags.
    CspPlusInitStatusV1 st{};
    st.structSize = static_cast<uint32_t>(sizeof(CspPlusInitStatusV1));
    auto getInitStatusFn = reinterpret_cast<PFN_CSPPlus_GetInitStatusV1>(reinterpret_cast<void*>(pGetInitStatus));
    if (!CallGetInitStatusSafe(getInitStatusFn, &st)) {
        return fail("init_status_call_failed");
    }
    if (!CSPPlus_IsInitStatusAbiValid(&st)) {
        return fail("abi_invalid");
    }
    if (!CSPPlus_IsInitStatusSatisfyingPolicy(&st, policy)) {
        if ((st.flags & static_cast<uint32_t>(CSPPLUS_INIT_FLAG_ROLLBACK_BROKEN)) != 0u) {
            return fail("rollback_broken");
        }
        if ((st.phase == static_cast<uint32_t>(CSPPLUS_INIT_PHASE_READY) ||
             st.phase == static_cast<uint32_t>(CSPPLUS_INIT_PHASE_DEGRADED)) &&
            (st.flags & CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS) != CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS) {
            return fail("missing_mandatory_flags");
        }
        return fail("phase_or_policy_rejected");
    }

    if (outStatus) *outStatus = st;
    if (rejectReasonOut) *rejectReasonOut = "ok";
    return candidate;
}

// Unified runtime-only core DLL resolver (ZERO static PE imports, S03 canonical path + ABI/phase verified).
inline HMODULE ResolveCoreModule(
    const wchar_t** matchedNameOut = nullptr,
    CspPlusCoreResolvePolicy policy = CSPPLUS_CORE_REQUIRE_COMMITTED,
    const char** rejectReasonOut = nullptr,
    CspPlusInitStatusV1* outStatus = nullptr) noexcept {
    wchar_t expectedPath[4096]{};
    HMODULE m = nullptr;
    if (BuildExpectedCorePath(expectedPath, static_cast<DWORD>(_countof(expectedPath)))) {
        m = GetModuleHandleW(expectedPath);
    }
    if (!m) {
        m = GetModuleHandleW(CSPPLUS_CORE_DLL_NAME_W);
    }
    m = VerifyCoreModuleHandle(m, policy, rejectReasonOut, outStatus);
    if (matchedNameOut) *matchedNameOut = m ? CSPPLUS_CORE_DLL_NAME_W : nullptr;
    return m;
}

inline HMODULE ResolveCompanionModule(
    const wchar_t** matchedNameOut = nullptr,
    CspPlusCoreResolvePolicy policy = CSPPLUS_CORE_REQUIRE_COMMITTED,
    const char** rejectReasonOut = nullptr,
    CspPlusInitStatusV1* outStatus = nullptr) noexcept {
    return ResolveCoreModule(matchedNameOut, policy, rejectReasonOut, outStatus);
}

inline bool MatchesResolvedCore(
    uintptr_t verifiedMain,
    CspPlusCoreResolvePolicy policy = CSPPLUS_CORE_REQUIRE_COMMITTED) noexcept {
    if (!verifiedMain) return false;
    if (HMODULE core = ResolveCoreModule(nullptr, policy)) {
        return reinterpret_cast<uintptr_t>(core) == verifiedMain;
    }
    return false;
}

} // namespace BrushLabCoreResolve
