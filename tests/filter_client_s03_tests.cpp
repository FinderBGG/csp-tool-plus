/*
 * filter_client_s03_tests.cpp — Regression tests for S03[Filters]:
 * verifies canonical path match, required V2 export checks, live GetInitStatusV1
 * ABI/structSize/phase/5-bit mandatory flag policy enforcement, rejection of
 * same-path same-symbol wrong-ABI / wrong-phase / missing-POST_BATCH_OK impostors,
 * and zero legacy DLL fallback.
 */

#include "TestAssert.h"
#include "CspPlusFilterClient.h"

#include <cstdio>
#include <cstring>
#include <string>

using PFN_MockCore_SetStatus = void (*)(
    uint32_t structSize, uint32_t abiVersion, uint32_t phase, uint32_t flags,
    uint32_t reqT, uint32_t reqS, uint32_t optT, uint32_t optS, int returnOk);

int wmain(int argc, wchar_t** argv) {
    CSPPLUS_REQUIRE_MSG(argc >= 5, "Usage: filter_client_s03_tests <validDir> <wrongDir> <badExportsDir> <badAbiDir>");
    const std::wstring validDir  = argv[1];
    const std::wstring wrongDir  = argv[2];
    const std::wstring badExpDir = argv[3];
    const std::wstring badAbiDir = argv[4];

    const std::wstring validDllPath  = validDir  + L"\\CSPPlusCore.dll";
    const std::wstring wrongDllPath  = wrongDir  + L"\\CSPPlusCore.dll";
    const std::wstring badExpDllPath = badExpDir + L"\\CSPPlusCore.dll";
    const std::wstring badAbiDllPath = badAbiDir + L"\\CSPPlusCore.dll";

    // 1. Not loaded -> returns nullptr with "not_loaded"
    {
        const char* reason = "";
        HMODULE mod = CspPlusFilter::ResolveCoreModule(validDir.c_str(), &reason);
        CSPPLUS_REQUIRE(mod == nullptr);
        CSPPLUS_REQUIRE(std::strcmp(reason, "not_loaded") == 0);
    }

    // 2. Load same-basename CSPPlusCore.dll from WRONG directory -> MUST reject with "path_mismatch"!
    {
        HMODULE wrongMod = LoadLibraryW(wrongDllPath.c_str());
        CSPPLUS_REQUIRE(wrongMod != nullptr);
        const char* reason = "";
        HMODULE resolved = CspPlusFilter::ResolveCoreModule(validDir.c_str(), &reason);
        CSPPLUS_REQUIRE(resolved == nullptr);
        CSPPLUS_REQUIRE(std::strcmp(reason, "path_mismatch") == 0);
        const BOOL freed = FreeLibrary(wrongMod);
        CSPPLUS_REQUIRE(freed != FALSE);
    }

    // 3. Load CSPPlusCore.dll from expected directory but missing required V2 export -> MUST reject!
    {
        HMODULE badMod = LoadLibraryW(badExpDllPath.c_str());
        CSPPLUS_REQUIRE(badMod != nullptr);
        const char* reason = "";
        HMODULE resolved = CspPlusFilter::ResolveCoreModule(badExpDir.c_str(), &reason);
        CSPPLUS_REQUIRE(resolved == nullptr);
        CSPPLUS_REQUIRE(std::strcmp(reason, "missing_required_exports") == 0);
        const BOOL freed = FreeLibrary(badMod);
        CSPPLUS_REQUIRE(freed != FALSE);
    }

    // 4. S03 Round-2: Separate same-path, same-symbol impostor DLL returning wrong ABI version -> MUST reject!
    {
        HMODULE badAbiMod = LoadLibraryW(badAbiDllPath.c_str());
        CSPPLUS_REQUIRE(badAbiMod != nullptr);
        const char* reasonReq = "";
        const char* reasonPrep = "";
        CSPPLUS_REQUIRE(CspPlusFilter::ResolveCoreModule(badAbiDir.c_str(), &reasonReq, CSPPLUS_CORE_REQUIRE_COMMITTED) == nullptr);
        CSPPLUS_REQUIRE(std::strcmp(reasonReq, "status_abi_invalid") == 0);
        CSPPLUS_REQUIRE(CspPlusFilter::ResolveCoreModule(badAbiDir.c_str(), &reasonPrep, CSPPLUS_CORE_ALLOW_PREPARED_OR_OK) == nullptr);
        CSPPLUS_REQUIRE(std::strcmp(reasonPrep, "status_abi_invalid") == 0);
        const BOOL freed = FreeLibrary(badAbiMod);
        CSPPLUS_REQUIRE(freed != FALSE);
    }

    // 5. Same-path, same-symbol DLL: comprehensive ABI / phase / mandatory-flag / policy matrix!
    {
        HMODULE goodMod = LoadLibraryW(validDllPath.c_str());
        CSPPLUS_REQUIRE(goodMod != nullptr);
        auto setSt = reinterpret_cast<PFN_MockCore_SetStatus>(GetProcAddress(goodMod, "MockCore_SetStatus"));
        CSPPLUS_REQUIRE(setSt != nullptr);

        const uint32_t sz = static_cast<uint32_t>(sizeof(CspPlusInitStatusV1));
        const uint32_t abi = CSPPLUS_INIT_STATUS_ABI_V1;
        const uint32_t all5 = CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS;
        const char* reason = "";
        CspPlusInitStatusV1 gotSt{};

        // 5a. Valid committed READY (all 5 flags) -> ACCEPTED under both policies
        setSt(sz, abi, CSPPLUS_INIT_PHASE_READY, all5, 3, 3, 2, 2, 1);
        CSPPLUS_REQUIRE(CspPlusFilter::ResolveCoreModule(validDir.c_str(), &reason, CSPPLUS_CORE_REQUIRE_COMMITTED, &gotSt) == goodMod);
        CSPPLUS_REQUIRE(std::strcmp(reason, "verified") == 0 && gotSt.phase == CSPPLUS_INIT_PHASE_READY);
        CSPPLUS_REQUIRE(CspPlusFilter::ResolveCoreModule(validDir.c_str(), &reason, CSPPLUS_CORE_ALLOW_PREPARED_OR_OK) == goodMod);

        // 5b. Valid committed DEGRADED (all 5 flags, optional 1/2) -> ACCEPTED under both policies
        setSt(sz, abi, CSPPLUS_INIT_PHASE_DEGRADED, all5, 3, 3, 2, 1, 1);
        CSPPLUS_REQUIRE(CspPlusFilter::ResolveCoreModule(validDir.c_str(), &reason, CSPPLUS_CORE_REQUIRE_COMMITTED) == goodMod);
        CSPPLUS_REQUIRE(std::strcmp(reason, "verified") == 0);
        CSPPLUS_REQUIRE(CspPlusFilter::ResolveCoreModule(validDir.c_str(), &reason, CSPPLUS_CORE_ALLOW_PREPARED_OR_OK) == goodMod);

        // 5c. PREPARED + REQUIRED_OK -> REJECTED by default REQUIRE_COMMITTED, ACCEPTED by explicit ALLOW_PREPARED_OR_OK!
        setSt(sz, abi, CSPPLUS_INIT_PHASE_PREPARED, CSPPLUS_INIT_FLAG_REQUIRED_OK, 3, 3, 2, 2, 1);
        CSPPLUS_REQUIRE(CspPlusFilter::ResolveCoreModule(validDir.c_str(), &reason, CSPPLUS_CORE_REQUIRE_COMMITTED) == nullptr);
        CSPPLUS_REQUIRE(std::strcmp(reason, "status_phase_not_committed") == 0);
        CSPPLUS_REQUIRE(CspPlusFilter::ResolveCoreModule(validDir.c_str(), &reason, CSPPLUS_CORE_ALLOW_PREPARED_OR_OK) == goodMod);
        CSPPLUS_REQUIRE(std::strcmp(reason, "verified") == 0);

        // 5d. PREPARED WITHOUT REQUIRED_OK -> REJECTED under BOTH policies!
        setSt(sz, abi, CSPPLUS_INIT_PHASE_PREPARED, 0u, 3, 2, 2, 2, 1);
        CSPPLUS_REQUIRE(CspPlusFilter::ResolveCoreModule(validDir.c_str(), &reason, CSPPLUS_CORE_REQUIRE_COMMITTED) == nullptr);
        CSPPLUS_REQUIRE(CspPlusFilter::ResolveCoreModule(validDir.c_str(), &reason, CSPPLUS_CORE_ALLOW_PREPARED_OR_OK) == nullptr);
        CSPPLUS_REQUIRE(std::strcmp(reason, "status_phase_not_prepared_or_ok") == 0);

        // 5e. IDLE and FAILED phases -> REJECTED under BOTH policies!
        for (uint32_t badPhase : { static_cast<uint32_t>(CSPPLUS_INIT_PHASE_IDLE), static_cast<uint32_t>(CSPPLUS_INIT_PHASE_FAILED) }) {
            setSt(sz, abi, badPhase, all5, 3, 3, 2, 2, 1);
            CSPPLUS_REQUIRE(CspPlusFilter::ResolveCoreModule(validDir.c_str(), &reason, CSPPLUS_CORE_REQUIRE_COMMITTED) == nullptr);
            CSPPLUS_REQUIRE(std::strcmp(reason, "status_phase_not_committed") == 0);
            CSPPLUS_REQUIRE(CspPlusFilter::ResolveCoreModule(validDir.c_str(), &reason, CSPPLUS_CORE_ALLOW_PREPARED_OR_OK) == nullptr);
            CSPPLUS_REQUIRE(std::strcmp(reason, "status_phase_not_prepared_or_ok") == 0);
        }

        // 5f. Missing EACH of the 5 mandatory commit flags (specifically POST_BATCH_OK!) -> REJECTED under BOTH policies!
        const uint32_t mandatoryBits[5] = {
            CSPPLUS_INIT_FLAG_REQUIRED_OK,
            CSPPLUS_INIT_FLAG_HOOKS_COMMITTED,
            CSPPLUS_INIT_FLAG_HOOKS_SEALED,
            CSPPLUS_INIT_FLAG_COMPANION_COMMIT,
            CSPPLUS_INIT_FLAG_POST_BATCH_OK,
        };
        for (uint32_t bit : mandatoryBits) {
            setSt(sz, abi, CSPPLUS_INIT_PHASE_READY, all5 & ~bit, 3, 3, 2, 2, 1);
            CSPPLUS_REQUIRE(CspPlusFilter::ResolveCoreModule(validDir.c_str(), &reason, CSPPLUS_CORE_REQUIRE_COMMITTED) == nullptr);
            CSPPLUS_REQUIRE(std::strcmp(reason, "status_missing_mandatory_flags") == 0);
            CSPPLUS_REQUIRE(CspPlusFilter::ResolveCoreModule(validDir.c_str(), &reason, CSPPLUS_CORE_ALLOW_PREPARED_OR_OK) == nullptr);
            CSPPLUS_REQUIRE(std::strcmp(reason, "status_missing_mandatory_flags") == 0);
        }

        // 5g. ROLLBACK_BROKEN set -> REJECTED under BOTH policies!
        setSt(sz, abi, CSPPLUS_INIT_PHASE_READY, all5 | CSPPLUS_INIT_FLAG_ROLLBACK_BROKEN, 3, 3, 2, 2, 1);
        CSPPLUS_REQUIRE(CspPlusFilter::ResolveCoreModule(validDir.c_str(), &reason, CSPPLUS_CORE_REQUIRE_COMMITTED) == nullptr);
        CSPPLUS_REQUIRE(std::strcmp(reason, "status_rollback_broken") == 0);
        CSPPLUS_REQUIRE(CspPlusFilter::ResolveCoreModule(validDir.c_str(), &reason, CSPPLUS_CORE_ALLOW_PREPARED_OR_OK) == nullptr);
        CSPPLUS_REQUIRE(std::strcmp(reason, "status_rollback_broken") == 0);

        // 5h. Contradictory READY with optional degraded & contradictory required count -> REJECTED!
        setSt(sz, abi, CSPPLUS_INIT_PHASE_READY, all5, 3, 3, 2, 1, 1);
        CSPPLUS_REQUIRE(CspPlusFilter::ResolveCoreModule(validDir.c_str(), &reason, CSPPLUS_CORE_REQUIRE_COMMITTED) == nullptr);
        CSPPLUS_REQUIRE(std::strcmp(reason, "status_contradictory_ready_optional") == 0);

        setSt(sz, abi, CSPPLUS_INIT_PHASE_DEGRADED, all5, 3, 2, 2, 2, 1);
        CSPPLUS_REQUIRE(CspPlusFilter::ResolveCoreModule(validDir.c_str(), &reason, CSPPLUS_CORE_REQUIRE_COMMITTED) == nullptr);
        CSPPLUS_REQUIRE(std::strcmp(reason, "status_contradictory_required_count") == 0);

        // 5i. Wrong structSize / wrong abiVersion / invalid phase / query returning false -> REJECTED!
        setSt(64u, abi, CSPPLUS_INIT_PHASE_READY, all5, 3, 3, 2, 2, 1);
        CSPPLUS_REQUIRE(CspPlusFilter::ResolveCoreModule(validDir.c_str(), &reason) == nullptr);
        CSPPLUS_REQUIRE(std::strcmp(reason, "status_abi_invalid") == 0);

        setSt(sz, 99u, CSPPLUS_INIT_PHASE_READY, all5, 3, 3, 2, 2, 1);
        CSPPLUS_REQUIRE(CspPlusFilter::ResolveCoreModule(validDir.c_str(), &reason) == nullptr);
        CSPPLUS_REQUIRE(std::strcmp(reason, "status_abi_invalid") == 0);

        setSt(sz, abi, 99u, all5, 3, 3, 2, 2, 1);
        CSPPLUS_REQUIRE(CspPlusFilter::ResolveCoreModule(validDir.c_str(), &reason) == nullptr);
        CSPPLUS_REQUIRE(std::strcmp(reason, "status_abi_invalid") == 0);

        setSt(sz, abi, CSPPLUS_INIT_PHASE_READY, all5, 3, 3, 2, 2, 0);
        CSPPLUS_REQUIRE(CspPlusFilter::ResolveCoreModule(validDir.c_str(), &reason) == nullptr);
        CSPPLUS_REQUIRE(std::strcmp(reason, "status_query_failed") == 0);

        // Restore valid READY and verify querying from wrongDir still rejects with path_mismatch!
        setSt(sz, abi, CSPPLUS_INIT_PHASE_READY, all5, 3, 3, 2, 2, 1);
        const char* reason2 = "";
        CSPPLUS_REQUIRE(CspPlusFilter::ResolveCoreModule(wrongDir.c_str(), &reason2) == nullptr);
        CSPPLUS_REQUIRE(std::strcmp(reason2, "path_mismatch") == 0);

        const BOOL freed = FreeLibrary(goodMod);
        CSPPLUS_REQUIRE(freed != FALSE);
    }

    std::puts("PASS filter_client_s03_tests: canonical path, V2 exports, ABI/phase/5-bit mandatory flags, policy split, impostor rejection, zero legacy fallback");
    return 0;
}
