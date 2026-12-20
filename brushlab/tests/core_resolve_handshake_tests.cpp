// S03 Regression Suite: BrushLabCoreResolve Handshake & Decoy DLL Rejection Tests.
// Compiled with /UNDEBUG (standard assert() guaranteed active).
// Verifies canonical path + export + live CSPPlus_GetInitStatusV1 ABI/phase/flags enforcement.

#ifdef NDEBUG
#error "S03 test suite must never be compiled with NDEBUG (B07 rule)"
#endif

#include "CoreModuleResolve.h"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>

namespace {

using PFN_DecoyConfigure = void (*)(
    uint32_t structSize,
    uint32_t abiVersion,
    uint32_t phase,
    uint32_t flags,
    uint32_t requiredTotal,
    uint32_t requiredSucceeded,
    uint32_t optionalTotal,
    uint32_t optionalSucceeded,
    int returnOk,
    int triggerAccessViolation);

std::wstring ExeDir() {
    wchar_t buf[4096]{};
    const DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(_countof(buf)));
    assert(n > 0 && n < _countof(buf));
    std::wstring s(buf, n);
    const size_t slash = s.find_last_of(L"\\/");
    assert(slash != std::wstring::npos);
    return s.substr(0, slash);
}

void CheckReason(const char* actual, const char* expected) {
    assert(actual != nullptr);
    if (std::strcmp(actual, expected) != 0) {
        std::fprintf(stderr, "[FAIL] expected rejectReason='%s', got '%s'\n", expected, actual);
        assert(false);
    }
}

} // namespace

int main() {
    int checks = 0;
    const std::wstring dir = ExeDir();
    const std::wstring canonicalDll = dir + L"\\CSPPlusCore.dll";
    const std::wstring wrongDirDll = dir + L"\\wrongdir\\CSPPlusCore.dll";
    const std::wstring backupCanonicalDll = dir + L"\\CSPPlusCore.full.bak";
    const std::wstring noInitDll = dir + L"\\missing_exports\\CSPPlusCore.dll";

    // 1. Before any CSPPlusCore.dll is loaded -> rejected cleanly as null_handle
    {
        const wchar_t* name = L"sentinel";
        const char* reason = nullptr;
        HMODULE h = BrushLabCoreResolve::ResolveCoreModule(&name, CSPPLUS_CORE_REQUIRE_COMMITTED, &reason);
        assert(h == nullptr);
        assert(name == nullptr);
        CheckReason(reason, "null_handle");
        ++checks;
    }

    // 2. Wrong-path DLL returning valid READY status -> MUST be rejected (path_mismatch)
    {
        HMODULE wrongMod = LoadLibraryW(wrongDirDll.c_str());
        assert(wrongMod != nullptr);
        auto cfg = reinterpret_cast<PFN_DecoyConfigure>(
            reinterpret_cast<void*>(GetProcAddress(wrongMod, "Decoy_ConfigureStatus")));
        assert(cfg != nullptr);
        cfg(sizeof(CspPlusInitStatusV1), CSPPLUS_INIT_STATUS_ABI_V1,
            CSPPLUS_INIT_PHASE_READY, CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS,
            5u, 5u, 3u, 3u, 1, 0);

        const char* reason = nullptr;
        assert(BrushLabCoreResolve::VerifyCoreModuleHandle(wrongMod, CSPPLUS_CORE_REQUIRE_COMMITTED, &reason) == nullptr);
        CheckReason(reason, "path_mismatch");
        assert(BrushLabCoreResolve::ResolveCoreModule(nullptr, CSPPLUS_CORE_REQUIRE_COMMITTED, &reason) == nullptr);
        CheckReason(reason, "path_mismatch");
        assert(!BrushLabCoreResolve::MatchesResolvedCore(reinterpret_cast<uintptr_t>(wrongMod)));
        FreeLibrary(wrongMod);
        checks += 3;
    }

    // 3. Same-path configurable decoy DLL matrix
    {
        HMODULE mod = LoadLibraryW(canonicalDll.c_str());
        assert(mod != nullptr);
        auto cfg = reinterpret_cast<PFN_DecoyConfigure>(
            reinterpret_cast<void*>(GetProcAddress(mod, "Decoy_ConfigureStatus")));
        assert(cfg != nullptr);

        auto expectReject = [&](CspPlusCoreResolvePolicy policy, const char* expectedReason) {
            const wchar_t* matched = L"sentinel";
            const char* reason = nullptr;
            CspPlusInitStatusV1 st{};
            HMODULE r = BrushLabCoreResolve::ResolveCoreModule(&matched, policy, &reason, &st);
            assert(r == nullptr);
            assert(matched == nullptr);
            CheckReason(reason, expectedReason);
            assert(!BrushLabCoreResolve::MatchesResolvedCore(reinterpret_cast<uintptr_t>(mod), policy));
            ++checks;
        };

        auto expectAccept = [&](CspPlusCoreResolvePolicy policy, uint32_t expectedPhase) {
            const wchar_t* matched = nullptr;
            const char* reason = nullptr;
            CspPlusInitStatusV1 st{};
            HMODULE r = BrushLabCoreResolve::ResolveCoreModule(&matched, policy, &reason, &st);
            assert(r == mod);
            assert(matched != nullptr && std::wcscmp(matched, L"CSPPlusCore.dll") == 0);
            CheckReason(reason, "ok");
            assert(st.phase == expectedPhase);
            assert(BrushLabCoreResolve::ResolveCompanionModule(nullptr, policy) == mod);
            assert(BrushLabCoreResolve::MatchesResolvedCore(reinterpret_cast<uintptr_t>(mod), policy));
            ++checks;
        };

        // 3a. Wrong abiVersion (99 and 0) -> abi_invalid
        cfg(sizeof(CspPlusInitStatusV1), 99u, CSPPLUS_INIT_PHASE_READY, CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS, 5u, 5u, 2u, 2u, 1, 0);
        expectReject(CSPPLUS_CORE_REQUIRE_COMMITTED, "abi_invalid");
        cfg(sizeof(CspPlusInitStatusV1), 0u, CSPPLUS_INIT_PHASE_READY, CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS, 5u, 5u, 2u, 2u, 1, 0);
        expectReject(CSPPLUS_CORE_REQUIRE_COMMITTED, "abi_invalid");

        // 3b. Wrong structSize (88, 120, 0) -> abi_invalid
        cfg(88u, CSPPLUS_INIT_STATUS_ABI_V1, CSPPLUS_INIT_PHASE_READY, CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS, 5u, 5u, 2u, 2u, 1, 0);
        expectReject(CSPPLUS_CORE_REQUIRE_COMMITTED, "abi_invalid");
        cfg(120u, CSPPLUS_INIT_STATUS_ABI_V1, CSPPLUS_INIT_PHASE_READY, CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS, 5u, 5u, 2u, 2u, 1, 0);
        expectReject(CSPPLUS_CORE_REQUIRE_COMMITTED, "abi_invalid");
        cfg(0u, CSPPLUS_INIT_STATUS_ABI_V1, CSPPLUS_INIT_PHASE_READY, CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS, 5u, 5u, 2u, 2u, 1, 0);
        expectReject(CSPPLUS_CORE_REQUIRE_COMMITTED, "abi_invalid");

        // 3c. Out-of-range phase -> abi_invalid
        cfg(sizeof(CspPlusInitStatusV1), CSPPLUS_INIT_STATUS_ABI_V1, 99u, CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS, 5u, 5u, 2u, 2u, 1, 0);
        expectReject(CSPPLUS_CORE_REQUIRE_COMMITTED, "abi_invalid");

        // 3d. IDLE & FAILED phases -> phase_or_policy_rejected
        cfg(sizeof(CspPlusInitStatusV1), CSPPLUS_INIT_STATUS_ABI_V1, CSPPLUS_INIT_PHASE_IDLE, 0u, 0u, 0u, 0u, 0u, 1, 0);
        expectReject(CSPPLUS_CORE_REQUIRE_COMMITTED, "phase_or_policy_rejected");
        expectReject(CSPPLUS_CORE_ALLOW_PREPARED_OR_OK, "phase_or_policy_rejected");

        cfg(sizeof(CspPlusInitStatusV1), CSPPLUS_INIT_STATUS_ABI_V1, CSPPLUS_INIT_PHASE_FAILED, 0u, 5u, 2u, 0u, 0u, 1, 0);
        expectReject(CSPPLUS_CORE_REQUIRE_COMMITTED, "phase_or_policy_rejected");
        expectReject(CSPPLUS_CORE_ALLOW_PREPARED_OR_OK, "phase_or_policy_rejected");

        // 3e. PREPARED phase: rejected by default REQUIRE_COMMITTED, accepted ONLY with ALLOW_PREPARED_OR_OK + REQUIRED_OK
        cfg(sizeof(CspPlusInitStatusV1), CSPPLUS_INIT_STATUS_ABI_V1, CSPPLUS_INIT_PHASE_PREPARED, CSPPLUS_INIT_FLAG_REQUIRED_OK, 5u, 5u, 2u, 2u, 1, 0);
        expectReject(CSPPLUS_CORE_REQUIRE_COMMITTED, "phase_or_policy_rejected");
        expectAccept(CSPPLUS_CORE_ALLOW_PREPARED_OR_OK, CSPPLUS_INIT_PHASE_PREPARED);

        // PREPARED without REQUIRED_OK must be rejected even under ALLOW_PREPARED_OR_OK
        cfg(sizeof(CspPlusInitStatusV1), CSPPLUS_INIT_STATUS_ABI_V1, CSPPLUS_INIT_PHASE_PREPARED, 0u, 5u, 4u, 2u, 2u, 1, 0);
        expectReject(CSPPLUS_CORE_ALLOW_PREPARED_OR_OK, "phase_or_policy_rejected");

        // 3f. READY missing POST_BATCH_OK (and each of the other 4 mandatory commit flags) -> missing_mandatory_flags
        const uint32_t mandatoryBits[5] = {
            CSPPLUS_INIT_FLAG_REQUIRED_OK,
            CSPPLUS_INIT_FLAG_HOOKS_COMMITTED,
            CSPPLUS_INIT_FLAG_HOOKS_SEALED,
            CSPPLUS_INIT_FLAG_COMPANION_COMMIT,
            CSPPLUS_INIT_FLAG_POST_BATCH_OK,
        };
        for (uint32_t bit : mandatoryBits) {
            const uint32_t partial = CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS & ~bit;
            cfg(sizeof(CspPlusInitStatusV1), CSPPLUS_INIT_STATUS_ABI_V1,
                CSPPLUS_INIT_PHASE_READY, partial, 5u, 5u, 3u, 3u, 1, 0);
            expectReject(CSPPLUS_CORE_REQUIRE_COMMITTED, "missing_mandatory_flags");
        }

        // 3g. ROLLBACK_BROKEN -> rejected under BOTH policies
        cfg(sizeof(CspPlusInitStatusV1), CSPPLUS_INIT_STATUS_ABI_V1,
            CSPPLUS_INIT_PHASE_READY, CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS | CSPPLUS_INIT_FLAG_ROLLBACK_BROKEN,
            5u, 5u, 3u, 3u, 1, 0);
        expectReject(CSPPLUS_CORE_REQUIRE_COMMITTED, "rollback_broken");
        expectReject(CSPPLUS_CORE_ALLOW_PREPARED_OR_OK, "rollback_broken");

        // 3h. READY with requiredSucceeded < requiredTotal or optionalSucceeded < optionalTotal -> rejected
        cfg(sizeof(CspPlusInitStatusV1), CSPPLUS_INIT_STATUS_ABI_V1,
            CSPPLUS_INIT_PHASE_READY, CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS, 5u, 4u, 3u, 3u, 1, 0);
        expectReject(CSPPLUS_CORE_REQUIRE_COMMITTED, "phase_or_policy_rejected");

        cfg(sizeof(CspPlusInitStatusV1), CSPPLUS_INIT_STATUS_ABI_V1,
            CSPPLUS_INIT_PHASE_READY, CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS, 5u, 5u, 3u, 2u, 1, 0);
        expectReject(CSPPLUS_CORE_REQUIRE_COMMITTED, "phase_or_policy_rejected");

        // 3i. CSPPlus_GetInitStatusV1 returning false OR raising SEH access violation -> init_status_call_failed
        cfg(sizeof(CspPlusInitStatusV1), CSPPLUS_INIT_STATUS_ABI_V1,
            CSPPLUS_INIT_PHASE_READY, CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS, 5u, 5u, 3u, 3u, 0, 0);
        expectReject(CSPPLUS_CORE_REQUIRE_COMMITTED, "init_status_call_failed");

        cfg(sizeof(CspPlusInitStatusV1), CSPPLUS_INIT_STATUS_ABI_V1,
            CSPPLUS_INIT_PHASE_READY, CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS, 5u, 5u, 3u, 3u, 1, 1);
        expectReject(CSPPLUS_CORE_REQUIRE_COMMITTED, "init_status_call_failed");

        // 3j. Valid committed READY & valid committed DEGRADED -> ACCEPTED
        cfg(sizeof(CspPlusInitStatusV1), CSPPLUS_INIT_STATUS_ABI_V1,
            CSPPLUS_INIT_PHASE_READY, CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS, 5u, 5u, 3u, 3u, 1, 0);
        expectAccept(CSPPLUS_CORE_REQUIRE_COMMITTED, CSPPLUS_INIT_PHASE_READY);
        expectAccept(CSPPLUS_CORE_ALLOW_PREPARED_OR_OK, CSPPLUS_INIT_PHASE_READY);

        cfg(sizeof(CspPlusInitStatusV1), CSPPLUS_INIT_STATUS_ABI_V1,
            CSPPLUS_INIT_PHASE_DEGRADED, CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS, 5u, 5u, 3u, 1u, 1, 0);
        expectAccept(CSPPLUS_CORE_REQUIRE_COMMITTED, CSPPLUS_INIT_PHASE_DEGRADED);

        FreeLibrary(mod);
    }

    // 4. Same-path DLL missing CSPPlus_GetInitStatusV1 export -> missing_exports
    {
        assert(CopyFileW(canonicalDll.c_str(), backupCanonicalDll.c_str(), FALSE) != 0);
        assert(CopyFileW(noInitDll.c_str(), canonicalDll.c_str(), FALSE) != 0);
        HMODULE noInitMod = LoadLibraryW(canonicalDll.c_str());
        assert(noInitMod != nullptr);
        const char* reason = nullptr;
        assert(BrushLabCoreResolve::ResolveCoreModule(nullptr, CSPPLUS_CORE_REQUIRE_COMMITTED, &reason) == nullptr);
        CheckReason(reason, "missing_exports");
        FreeLibrary(noInitMod);
        assert(CopyFileW(backupCanonicalDll.c_str(), canonicalDll.c_str(), FALSE) != 0);
        DeleteFileW(backupCanonicalDll.c_str());
        ++checks;
    }

    std::printf("[PASS] core_resolve_handshake_tests: %d S03 checks passed (0 failed)\n", checks);
    return 0;
}
