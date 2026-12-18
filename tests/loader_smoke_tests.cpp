/*
 * loader_smoke_tests.cpp — Unit & ABI Smoke Tests for AA_CSPPlusLoader.dll
 *
 * Verifies:
 *  1. Invalid arguments / zero server / hostVersion < 1 are rejected cleanly.
 *  2. Valid ModuleInitialize registers hidden moduleKind == 0, releases string,
 *     loads/finds CSPPlusCore.dll, calls Initialize -> Commit (when Init=true),
 *     or Initialize -> Abort (when Init=false).
 *  3. Repeat ModuleInitialize after Terminate is idempotent (no double-init).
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

namespace {

int gStringsCreated = 0;
int gStringsReleased = 0;
std::string gCapturedModuleId;
TriglavPlugInInt gCapturedModuleKind = -999;
TriglavPlugInInt gHostVersion = kTriglavPlugInNeedHostVersion;

TriglavPlugInInt TRIGLAV_PLUGIN_API MockGetHostVersionApi(TriglavPlugInInt* outVer, TriglavPlugInHostObject) {
    if (outVer) *outVer = gHostVersion;
    return kTriglavPlugInAPIResultSuccess;
}
TriglavPlugInInt TRIGLAV_PLUGIN_API MockSetModuleId(TriglavPlugInHostObject, TriglavPlugInStringObject str) {
    if (!str) return kTriglavPlugInAPIResultFailed;
    gCapturedModuleId = reinterpret_cast<const char*>(str);
    return kTriglavPlugInAPIResultSuccess;
}
TriglavPlugInInt TRIGLAV_PLUGIN_API MockSetModuleKind(TriglavPlugInHostObject, TriglavPlugInInt kind) {
    gCapturedModuleKind = kind;
    return kTriglavPlugInAPIResultSuccess;
}
TriglavPlugInInt TRIGLAV_PLUGIN_API MockCreateAscii(TriglavPlugInStringObject* outObj, const char* ascii, TriglavPlugInInt len) {
    if (!outObj || !ascii || len <= 0) return kTriglavPlugInAPIResultFailed;
    char* copy = static_cast<char*>(std::malloc(static_cast<size_t>(len) + 1));
    if (!copy) return kTriglavPlugInAPIResultFailed;
    std::memcpy(copy, ascii, static_cast<size_t>(len));
    copy[len] = '\0';
    *outObj = reinterpret_cast<TriglavPlugInStringObject>(copy);
    ++gStringsCreated;
    return kTriglavPlugInAPIResultSuccess;
}
TriglavPlugInInt TRIGLAV_PLUGIN_API MockReleaseString(TriglavPlugInStringObject obj) {
    if (obj) {
        std::free(obj);
        ++gStringsReleased;
    }
    return kTriglavPlugInAPIResultSuccess;
}

using PFN_TriglavPluginCall = void(TRIGLAV_PLUGIN_API*)(
    TriglavPlugInInt*, TriglavPlugInPtr*, TriglavPlugInInt, TriglavPlugInServer*, TriglavPlugInPtr);
using PFN_MockSetResult = void(__cdecl*)(int initReturnValue);
using PFN_MockGetCounts = void(__cdecl*)(int* outInit, int* outCommit, int* outAbort);

void Require(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        std::exit(1);
    }
}

void RunCase(const wchar_t* loaderPath, const wchar_t* mockCorePath, int initReturn) {
    gStringsCreated = 0;
    gStringsReleased = 0;
    gCapturedModuleId.clear();
    gCapturedModuleKind = -999;
    gHostVersion = kTriglavPlugInNeedHostVersion;

    HMODULE hCore = LoadLibraryW(mockCorePath);
    Require(hCore != nullptr, "LoadLibraryW(mock CSPPlusCore.dll) failed");
    auto fnSet = reinterpret_cast<PFN_MockSetResult>(GetProcAddress(hCore, "MockCore_SetInitReturn"));
    auto fnGet = reinterpret_cast<PFN_MockGetCounts>(GetProcAddress(hCore, "MockCore_GetCounts"));
    Require(fnSet && fnGet, "Mock core helper exports missing");
    fnSet(initReturn);

    HMODULE hLoader = LoadLibraryW(loaderPath);
    Require(hLoader != nullptr, "LoadLibraryW(AA_CSPPlusLoader.dll) failed");
    auto fnCall = reinterpret_cast<PFN_TriglavPluginCall>(GetProcAddress(hLoader, "TriglavPluginCall"));
    Require(fnCall != nullptr, "TriglavPluginCall export missing");

    TriglavPlugInModuleInitializeRecord modRec{};
    modRec.getHostVersionProc = MockGetHostVersionApi;
    modRec.setModuleIDProc = MockSetModuleId;
    modRec.setModuleKindProc = MockSetModuleKind;

    TriglavPlugInStringService strSvc{};
    strSvc.createWithAsciiStringProc = MockCreateAscii;
    strSvc.releaseProc = MockReleaseString;

    int hostDummy = 42;
    TriglavPlugInServer server{};
    server.recordSuite.moduleInitializeRecord = &modRec;
    server.serviceSuite.stringService = &strSvc;
    server.hostObject = reinterpret_cast<TriglavPlugInHostObject>(&hostDummy);

    // 1. Null/invalid guards
    TriglavPlugInInt res = 0;
    TriglavPlugInPtr data = nullptr;
    fnCall(nullptr, &data, kTriglavPlugInSelectorModuleInitialize, &server, nullptr);
    fnCall(&res, nullptr, kTriglavPlugInSelectorModuleInitialize, &server, nullptr);
    Require(res == kTriglavPlugInCallResultFailed, "null data must fail");

    TriglavPlugInServer zeroServer{};
    fnCall(&res, &data, kTriglavPlugInSelectorModuleInitialize, &zeroServer, nullptr);
    Require(res == kTriglavPlugInCallResultFailed && data == nullptr, "zero server must fail");

    gHostVersion = 0;
    fnCall(&res, &data, kTriglavPlugInSelectorModuleInitialize, &server, nullptr);
    Require(res == kTriglavPlugInCallResultFailed && data == nullptr, "hostVersion=0 must fail");
    gHostVersion = kTriglavPlugInNeedHostVersion;

    // 2. Valid ModuleInitialize
    fnCall(&res, &data, kTriglavPlugInSelectorModuleInitialize, &server, nullptr);
    Require(res == kTriglavPlugInCallResultSuccess && data != nullptr, "valid ModuleInitialize must succeed");
    Require(gCapturedModuleKind == 0, "moduleKind must be 0 (hidden)");
    Require(!gCapturedModuleId.empty(), "moduleId must be set");
    Require(gStringsCreated == 1 && gStringsReleased == 1, "string object leaked");

    int cInit = 0, cCommit = 0, cAbort = 0;
    fnGet(&cInit, &cCommit, &cAbort);
    Require(cInit == 1, "CSPPlus_Initialize must be called exactly once");
    if (initReturn) {
        Require(cCommit == 1 && cAbort == 0, "Init=true must trigger Commit only");
    } else {
        Require(cCommit == 0 && cAbort == 1, "Init=false must trigger Abort only");
    }

    // Verify TrialMonitor startup receipt written by AA_CSPPlusLoader.dll
    wchar_t localApp[1024]{};
    DWORD nLocal = GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, 1024);
    Require(nLocal > 0 && nLocal < 900, "LOCALAPPDATA missing");
    std::wstring receiptPath = std::wstring(localApp) + L"\\CSPPlus\\runtime\\runtime-" +
                               std::to_wstring(GetCurrentProcessId()) + L".json";
    HANDLE hFile = CreateFileW(receiptPath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Require(hFile != INVALID_HANDLE_VALUE, "RuntimeStatus receipt must be created");
    char rbuf[4096]{};
    DWORD rlen = 0;
    Require(ReadFile(hFile, rbuf, sizeof(rbuf) - 1, &rlen, nullptr) && rlen > 0, "RuntimeStatus receipt unreadable");
    CloseHandle(hFile);
    DeleteFileW(receiptPath.c_str());
    std::string receiptText(rbuf, rlen);
    Require(receiptText.find("\"build\":\"CSPPlus-ui-trial-20261008\"") != std::string::npos, "Receipt missing trial build tag");
    if (initReturn) {
        Require(receiptText.find("\"phase\":\"ready\"") != std::string::npos, "Init=true must emit phase=ready");
    } else {
        Require(receiptText.find("\"phase\":\"failed\"") != std::string::npos, "Init=false must emit phase=failed");
    }

    // 3. Repeat ModuleInitialize while active must fail; Terminate clears *data; second init is idempotent
    fnCall(&res, &data, kTriglavPlugInSelectorModuleInitialize, &server, nullptr);
    Require(res == kTriglavPlugInCallResultFailed, "duplicate ModuleInitialize with non-null data must fail");

    fnCall(&res, &data, kTriglavPlugInSelectorModuleTerminate, &server, nullptr);
    Require(res == kTriglavPlugInCallResultSuccess && data == nullptr, "ModuleTerminate must succeed and clear data");

    fnCall(&res, &data, kTriglavPlugInSelectorModuleInitialize, &server, nullptr);
    Require(res == kTriglavPlugInCallResultSuccess && data != nullptr, "re-initialize after terminate must succeed");
    fnGet(&cInit, &cCommit, &cAbort);
    Require(cInit == 1, "BootstrapCoreOnce must remain idempotent");

    FreeLibrary(hLoader);
    FreeLibrary(hCore);
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "Usage: loader_smoke_tests.exe <AA_CSPPlusLoader.dll> <mock_CSPPlusCore.dll>\n");
        return 2;
    }
    RunCase(argv[1], argv[2], 1);
    RunCase(argv[1], argv[2], 0);
    std::printf("PASS: loader_smoke_tests (init_commit=OK, init_abort=OK, hiddenKind=0, idempotent=OK, stringLeaks=0)\n");
    return 0;
}
