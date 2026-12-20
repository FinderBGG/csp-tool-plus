/*
 * loader_r01_s03_tests.cpp — Regression tests for R01 (commit/export failure
 * handling + degraded distinction), S03 (strict host-dir path verification),
 * B08 (productVersion receipt separation), and P05 (process creation timestamp).
 */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "TriglavAbi.h"
#include "CspPlusExports.h"
#include "CspPlusVersion.h"

#ifdef NDEBUG
#error "loader_r01_s03_tests must never be compiled with NDEBUG"
#endif

namespace {

void Require(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        std::exit(1);
    }
}

TriglavPlugInInt TRIGLAV_PLUGIN_API MockGetHostVersionApi(TriglavPlugInInt* outVer, TriglavPlugInHostObject) {
    if (outVer) *outVer = kTriglavPlugInNeedHostVersion;
    return kTriglavPlugInAPIResultSuccess;
}
TriglavPlugInInt TRIGLAV_PLUGIN_API MockSetModuleId(TriglavPlugInHostObject, TriglavPlugInStringObject) {
    return kTriglavPlugInAPIResultSuccess;
}
TriglavPlugInInt TRIGLAV_PLUGIN_API MockSetModuleKind(TriglavPlugInHostObject, TriglavPlugInInt) {
    return kTriglavPlugInAPIResultSuccess;
}
TriglavPlugInInt TRIGLAV_PLUGIN_API MockCreateAscii(TriglavPlugInStringObject* outObj, const char* ascii, TriglavPlugInInt len) {
    if (!outObj || !ascii || len <= 0) return kTriglavPlugInAPIResultFailed;
    char* copy = static_cast<char*>(std::malloc(static_cast<size_t>(len) + 1));
    if (!copy) return kTriglavPlugInAPIResultFailed;
    std::memcpy(copy, ascii, static_cast<size_t>(len));
    copy[len] = '\0';
    *outObj = reinterpret_cast<TriglavPlugInStringObject>(copy);
    return kTriglavPlugInAPIResultSuccess;
}
TriglavPlugInInt TRIGLAV_PLUGIN_API MockReleaseString(TriglavPlugInStringObject obj) {
    if (obj) std::free(obj);
    return kTriglavPlugInAPIResultSuccess;
}

using PFN_TriglavPluginCall = void(TRIGLAV_PLUGIN_API*)(
    TriglavPlugInInt*, TriglavPlugInPtr*, TriglavPlugInInt, TriglavPlugInServer*, TriglavPlugInPtr);
using PFN_MockConfigure = void(__cdecl*)(int initRet, int commitRet, uint32_t phase, uint32_t flags, const char* reason);
using PFN_MockConfigureRaw = void(__cdecl*)(
    int initRet, int commitRet, uint32_t abiVersion, uint32_t structSize,
    uint32_t phase, uint32_t flags, uint32_t reqTotal, uint32_t reqOk,
    uint32_t optTotal, uint32_t optOk, const char* reason);
using PFN_MockGetCounts = void(__cdecl*)(int* outInit, int* outCommit, int* outAbort);

std::wstring GetRuntimeReceiptPath() {
    wchar_t localApp[1024]{};
    DWORD nLocal = GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, 1024);
    Require(nLocal > 0 && nLocal < 900, "LOCALAPPDATA missing");
    return std::wstring(localApp) + L"\\CSPPlus\\runtime\\runtime-" +
           std::to_wstring(GetCurrentProcessId()) + L".json";
}

std::wstring GetExeDirPath() {
    wchar_t exeBuf[4096]{};
    DWORD len = GetModuleFileNameW(nullptr, exeBuf, 4096);
    Require(len > 0 && len < 4000, "GetModuleFileNameW failed");
    std::wstring s(exeBuf, len);
    size_t cut = s.find_last_of(L"\\/");
    Require(cut != std::wstring::npos, "Exe dir slash missing");
    return s.substr(0, cut + 1);
}

std::string ReadAndDeleteReceipt() {
    wchar_t localApp[1024]{};
    DWORD nLocal = GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, 1024);
    Require(nLocal > 0 && nLocal < 900, "LOCALAPPDATA missing");
    std::wstring receiptPath = std::wstring(localApp) + L"\\CSPPlus\\runtime\\runtime-" +
                               std::to_wstring(GetCurrentProcessId()) + L".json";
    HANDLE hFile = CreateFileW(receiptPath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Require(hFile != INVALID_HANDLE_VALUE, "RuntimeStatus receipt missing");
    char rbuf[4800]{};
    DWORD rlen = 0;
    Require(ReadFile(hFile, rbuf, sizeof(rbuf) - 1, &rlen, nullptr) && rlen > 0, "RuntimeStatus receipt unreadable");
    CloseHandle(hFile);
    DeleteFileW(receiptPath.c_str());
    return std::string(rbuf, rlen);
}

void InvokeLoaderOnce(const wchar_t* loaderPath) {
    HMODULE hLoader = LoadLibraryW(loaderPath);
    Require(hLoader != nullptr, "LoadLibraryW(AA_CSPPlusLoader.dll) failed");
    auto fnCall = reinterpret_cast<PFN_TriglavPluginCall>(GetProcAddress(hLoader, "TriglavPluginCall"));
    Require(fnCall != nullptr, "TriglavPluginCall missing");

    TriglavPlugInModuleInitializeRecord modRec{};
    modRec.getHostVersionProc = MockGetHostVersionApi;
    modRec.setModuleIDProc = MockSetModuleId;
    modRec.setModuleKindProc = MockSetModuleKind;
    TriglavPlugInStringService strSvc{};
    strSvc.createWithAsciiStringProc = MockCreateAscii;
    strSvc.releaseProc = MockReleaseString;
    int hostDummy = 1;
    TriglavPlugInServer server{};
    server.recordSuite.moduleInitializeRecord = &modRec;
    server.serviceSuite.stringService = &strSvc;
    server.hostObject = reinterpret_cast<TriglavPlugInHostObject>(&hostDummy);

    TriglavPlugInInt res = 0;
    TriglavPlugInPtr data = nullptr;
    fnCall(&res, &data, kTriglavPlugInSelectorModuleInitialize, &server, nullptr);
    Require(res == kTriglavPlugInCallResultSuccess && data != nullptr, "ModuleInitialize must still return success to host");
    fnCall(&res, &data, kTriglavPlugInSelectorModuleTerminate, &server, nullptr);
    FreeLibrary(hLoader);
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc < 4) {
        std::fprintf(stderr, "Usage: loader_r01_s03_tests.exe --main <loader.dll> <valid_mock.dll> <wrong_dir.dll> | --missing-exports <loader.dll> <missing_core.dll>\n");
        return 2;
    }

    if (std::wcscmp(argv[1], L"--missing-exports") == 0) {
        const wchar_t* loaderPath = argv[2];
        const wchar_t* missingExportsPath = argv[3];
        HMODULE hBad = LoadLibraryW(missingExportsPath);
        Require(hBad != nullptr, "LoadLibraryW(missingExportsCore) failed");
        InvokeLoaderOnce(loaderPath);
        std::string receipt = ReadAndDeleteReceipt();
        Require(receipt.find("\"phase\":\"failed\"") != std::string::npos, "R01 missing exports: must emit phase=failed");
        Require(receipt.find("\"reason\":\"core_required_exports_missing\"") != std::string::npos, "R01 missing exports reason");
        Require(receipt.find("\"phase\":\"ready\"") == std::string::npos, "R01 missing exports must never emit ready");
        FreeLibrary(hBad);
        std::printf("PASS: loader_r01_s03_tests --missing-exports (R01_missing_exports=OK)\n");
        return 0;
    }

    if (std::wcscmp(argv[1], L"--main") != 0 || argc < 5) {
        std::fprintf(stderr, "Invalid mode\n");
        return 2;
    }
    const wchar_t* loaderPath = argv[2];
    const wchar_t* validMockPath = argv[3];
    const wchar_t* wrongDirCorePath = argv[4];

    const uint32_t allGoodFlags = CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS;

    // Case 1 (S03): Preloaded CSPPlusCore.dll from WRONG directory must be rejected without invoking Initialize.
    {
        HMODULE hWrong = LoadLibraryW(wrongDirCorePath);
        Require(hWrong != nullptr, "LoadLibraryW(wrongDirCore) failed");
        auto fnCfg = reinterpret_cast<PFN_MockConfigure>(GetProcAddress(hWrong, "MockCore_Configure"));
        auto fnGet = reinterpret_cast<PFN_MockGetCounts>(GetProcAddress(hWrong, "MockCore_GetCounts"));
        Require(fnCfg && fnGet, "wrongDirCore mock helpers missing");
        fnCfg(1, 1, CSPPLUS_INIT_PHASE_READY, allGoodFlags, "initialization_complete");

        InvokeLoaderOnce(loaderPath);
        std::string receipt = ReadAndDeleteReceipt();
        int ci = 0, cc = 0, ca = 0;
        fnGet(&ci, &cc, &ca);
        Require(ci == 0 && cc == 0 && ca == 0, "S03: Loader must NOT call mismatched-path CSPPlusCore.dll");
        Require(receipt.find("\"phase\":\"failed\"") != std::string::npos, "S03: Must emit phase=failed");
        Require(receipt.find("\"reason\":\"core_path_mismatch\"") != std::string::npos, "S03: Must emit reason=core_path_mismatch");
        FreeLibrary(hWrong);
    }

    // Cases 2-5 using valid same-dir mock CSPPlusCore.dll
    {
        HMODULE hCore = LoadLibraryW(validMockPath);
        Require(hCore != nullptr, "LoadLibraryW(validMockCore) failed");
        auto fnCfg = reinterpret_cast<PFN_MockConfigure>(GetProcAddress(hCore, "MockCore_Configure"));
        auto fnCfgRaw = reinterpret_cast<PFN_MockConfigureRaw>(GetProcAddress(hCore, "MockCore_ConfigureRaw"));
        auto fnGet = reinterpret_cast<PFN_MockGetCounts>(GetProcAddress(hCore, "MockCore_GetCounts"));
        Require(fnCfg && fnCfgRaw && fnGet, "validMockCore helpers missing");

        // Case 2 (R01): Commit fails (hooks_commit_failed) -> must call Abort and emit failed, never ready
        fnCfg(1, 0, CSPPLUS_INIT_PHASE_FAILED, CSPPLUS_INIT_FLAG_REQUIRED_OK, "hooks_commit_failed");
        InvokeLoaderOnce(loaderPath);
        std::string rCommitFail = ReadAndDeleteReceipt();
        int ci = 0, cc = 0, ca = 0;
        fnGet(&ci, &cc, &ca);
        Require(ci == 1 && cc == 1 && ca == 1, "R01 commit fail must call Init, CommitV2, then Abort");
        Require(rCommitFail.find("\"phase\":\"failed\"") != std::string::npos, "R01 commit fail must emit failed");
        Require(rCommitFail.find("\"reason\":\"hooks_commit_failed\"") != std::string::npos, "R01 commit fail reason");
        Require(rCommitFail.find("\"phase\":\"ready\"") == std::string::npos, "R01 commit fail must never emit ready");

        // Case 3 (R01): Every individual mandatory commit flag missing must reject & abort!
        struct FlagTestCase {
            uint32_t missingBit;
            const char* expectedDiag;
        };
        const FlagTestCase flagCases[] = {
            { CSPPLUS_INIT_FLAG_REQUIRED_OK,      "missing_required_ok" },
            { CSPPLUS_INIT_FLAG_HOOKS_COMMITTED,  "missing_hooks_committed" },
            { CSPPLUS_INIT_FLAG_HOOKS_SEALED,     "missing_hooks_sealed" },
            { CSPPLUS_INIT_FLAG_COMPANION_COMMIT, "missing_companion_commit" },
            { CSPPLUS_INIT_FLAG_POST_BATCH_OK,    "missing_post_batch_ok" },
        };
        for (const auto& tc : flagCases) {
            fnCfg(1, 1, CSPPLUS_INIT_PHASE_READY, allGoodFlags & ~tc.missingBit, "claimed_ok");
            InvokeLoaderOnce(loaderPath);
            std::string rMissing = ReadAndDeleteReceipt();
            fnGet(&ci, &cc, &ca);
            Require(ci == 1 && cc == 1 && ca == 1, "R01 missing mandatory flag must trigger Abort");
            Require(rMissing.find("\"phase\":\"failed\"") != std::string::npos, "R01 missing mandatory flag must emit failed");
            Require(rMissing.find("\"phase\":\"ready\"") == std::string::npos, "R01 missing mandatory flag must never emit ready");
            Require(rMissing.find(std::string("\"reason\":\"") + tc.expectedDiag + "\"") != std::string::npos,
                    "R01 missing mandatory flag must emit explicit diagnostic reason");
        }

        // Case 3b (R01): Contradictory statuses (ROLLBACK_BROKEN, bad ABI, bad phase, contradictory READY counts)
        fnCfg(1, 1, CSPPLUS_INIT_PHASE_READY, allGoodFlags | CSPPLUS_INIT_FLAG_ROLLBACK_BROKEN, "broken");
        InvokeLoaderOnce(loaderPath);
        std::string rBroken = ReadAndDeleteReceipt();
        fnGet(&ci, &cc, &ca);
        Require(ca == 1 && rBroken.find("\"phase\":\"failed\"") != std::string::npos &&
                rBroken.find("\"reason\":\"core_rollback_broken\"") != std::string::npos,
                "R01 ROLLBACK_BROKEN must fail and abort");

        fnCfgRaw(1, 1, 99u, (uint32_t)sizeof(CspPlusInitStatusV1),
                 CSPPLUS_INIT_PHASE_READY, allGoodFlags, 1u, 1u, 1u, 1u, "bad_abi");
        InvokeLoaderOnce(loaderPath);
        std::string rBadAbi = ReadAndDeleteReceipt();
        fnGet(&ci, &cc, &ca);
        Require(ca == 1 && rBadAbi.find("\"phase\":\"failed\"") != std::string::npos &&
                rBadAbi.find("\"reason\":\"core_init_status_abi_invalid\"") != std::string::npos,
                "R01 mismatched abiVersion must fail and abort");

        fnCfgRaw(1, 1, CSPPLUS_INIT_STATUS_ABI_V1, (uint32_t)sizeof(CspPlusInitStatusV1),
                 CSPPLUS_INIT_PHASE_READY, allGoodFlags, 1u, 1u, 2u, 1u, "opt_mismatch");
        InvokeLoaderOnce(loaderPath);
        std::string rOptContra = ReadAndDeleteReceipt();
        fnGet(&ci, &cc, &ca);
        Require(ca == 1 && rOptContra.find("\"phase\":\"failed\"") != std::string::npos &&
                rOptContra.find("\"reason\":\"contradictory_optional_counts\"") != std::string::npos,
                "R01 contradictory READY optional counts must fail and abort");

        fnCfgRaw(1, 1, CSPPLUS_INIT_STATUS_ABI_V1, (uint32_t)sizeof(CspPlusInitStatusV1),
                 CSPPLUS_INIT_PHASE_PREPARED, allGoodFlags, 1u, 1u, 1u, 1u, "still_prepared");
        InvokeLoaderOnce(loaderPath);
        std::string rPrepared = ReadAndDeleteReceipt();
        fnGet(&ci, &cc, &ca);
        Require(ca == 1 && rPrepared.find("\"phase\":\"failed\"") != std::string::npos &&
                rPrepared.find("\"reason\":\"core_commit_phase_not_usable\"") != std::string::npos,
                "R01 PREPARED phase on commit must fail and abort");

        // Case 4 (R01): Optional module degraded -> Loader emits phase=degraded (distinct from ready and failed)
        fnCfg(1, 1, CSPPLUS_INIT_PHASE_DEGRADED, allGoodFlags, "optional_modules_degraded");
        InvokeLoaderOnce(loaderPath);
        std::string rDegraded = ReadAndDeleteReceipt();
        fnGet(&ci, &cc, &ca);
        Require(ci == 1 && cc == 1 && ca == 0, "R01 degraded must not abort");
        Require(rDegraded.find("\"phase\":\"degraded\"") != std::string::npos, "R01 degraded must emit phase=degraded");
        Require(rDegraded.find("\"reason\":\"optional_modules_degraded\"") != std::string::npos, "R01 degraded reason");

        // Case 5 (R01 + B08 + P05): Full READY + packageVersion + installationId + creationTime100ns
        const std::wstring hostInstallReceipt = GetExeDirPath() + L"CSPPlus-install.json";
        {
            const char* installJson = "{\"InstallationId\":\"gen-test-987654\",\"ProductVersion\":\"" CSPPLUS_PRODUCT_VERSION_A "\"}";
            HANDLE hf = CreateFileW(hostInstallReceipt.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            Require(hf != INVALID_HANDLE_VALUE, "Failed to write test CSPPlus-install.json");
            DWORD w = 0;
            Require(WriteFile(hf, installJson, (DWORD)std::strlen(installJson), &w, nullptr) != 0, "Write install receipt failed");
            CloseHandle(hf);
        }
        fnCfg(1, 1, CSPPLUS_INIT_PHASE_READY, allGoodFlags, "initialization_complete");
        InvokeLoaderOnce(loaderPath);
        DeleteFileW(hostInstallReceipt.c_str());
        std::string rReady = ReadAndDeleteReceipt();
        fnGet(&ci, &cc, &ca);
        Require(ci == 1 && cc == 1 && ca == 0, "R01 ready counts");
        Require(rReady.find("\"phase\":\"ready\"") != std::string::npos, "R01 ready phase");
        std::string expectedPkg = std::string("\"packageVersion\":\"") + CSPPLUS_PRODUCT_VERSION_A + "\"";
        std::string expectedVer = std::string("\"productVersion\":\"") + CSPPLUS_PRODUCT_VERSION_A + "\"";
        Require(rReady.find(expectedPkg) != std::string::npos, "B08 packageVersion missing from receipt");
        Require(rReady.find(expectedVer) != std::string::npos, "B08 productVersion missing from receipt");
        Require(rReady.find("\"installationId\":\"gen-test-987654\"") != std::string::npos,
                "B08 installationId missing from receipt");
        Require(rReady.find("\"creationTime100ns\":") != std::string::npos &&
                rReady.find("\"creationTime100ns\":0,") == std::string::npos,
                "P05 non-zero process creationTime100ns required in receipt");

        // Case 6 (R01 I/O cleanup): If target receipt path is blocked by a directory, MoveFileExW fails and .tmp MUST be deleted.
        const std::wstring receiptPath = GetRuntimeReceiptPath();
        const std::wstring tmpPath = receiptPath + L".tmp";
        DeleteFileW(receiptPath.c_str());
        DeleteFileW(tmpPath.c_str());
        Require(CreateDirectoryW(receiptPath.c_str(), nullptr) != 0, "Failed to create blocking dir at receiptPath");
        fnCfg(1, 1, CSPPLUS_INIT_PHASE_READY, allGoodFlags, "initialization_complete");
        InvokeLoaderOnce(loaderPath);
        DWORD tmpAttr = GetFileAttributesW(tmpPath.c_str());
        RemoveDirectoryW(receiptPath.c_str());
        Require(tmpAttr == INVALID_FILE_ATTRIBUTES, "R01 I/O replace failure left residual .tmp file");

        FreeLibrary(hCore);
    }

    std::printf("PASS: loader_r01_s03_tests --main (13/13 cases: S03_path_mismatch=OK, R01_commit_fail=OK, R01_5x_missing_flags=OK, R01_4x_contradictory=OK, R01_degraded=OK, R01_B08_P05_ready=OK, R01_tmp_cleanup=OK)\n");
    return 0;
}
