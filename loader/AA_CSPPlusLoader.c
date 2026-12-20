/*
 * AA_CSPPlusLoader.c — Clean-Room Minimal Host Bootstrap Plugin (~18 KB)
 *
 * Placed in <HostDir>\PlugIn\PAINT\AA_CSPPlusLoader.dll so the host's
 * alphabetical plugin scan loads CSPPlusCore.dll strictly from <HostDir>
 * before other plugins, executes the hardened R01/S03 two-phase C ABI
 * (CSPPlus_Initialize -> CSPPlus_CommitInitializationV2 / AbortInitialization),
 * verifies actual commit/seal status before writing runtime receipts,
 * and registers with moduleKind=0 (no visible Filter menu entry).
 */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#include "TriglavAbi.h"
#include "CspPlusExports.h"
#include "CspPlusVersion.h"

static const char kLoaderModuleId[] = "6b48c3e1-9f72-4a5d-b21e-7c0d5a9f3e41";
static const TriglavPlugInInt kHiddenModuleKind = 0;

static volatile LONG gBootstrapState = 0; /* 0 = idle, 1 = running, 2 = done */
static int gInstanceSentinel = 1;

static void SanitizeAsciiToken(const char* src, const char* fallback, char* dst, size_t dstCap) {
    if (dst == NULL || dstCap == 0) {
        return;
    }
    size_t out = 0;
    if (src != NULL) {
        for (size_t i = 0; src[i] != '\0' && out + 1 < dstCap; ++i) {
            unsigned char c = (unsigned char)src[i];
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.') {
                dst[out++] = (char)c;
            } else if (c == ' ' || c == ':' || c == '/') {
                dst[out++] = '_';
            }
        }
    }
    if (out == 0 && fallback != NULL) {
        for (size_t i = 0; fallback[i] != '\0' && out + 1 < dstCap; ++i) {
            dst[out++] = fallback[i];
        }
    }
    dst[out] = '\0';
}

static uint64_t GetCurrentProcessCreationTime100ns(void) {
    FILETIME createFt, exitFt, kernelFt, userFt;
    if (!GetProcessTimes(GetCurrentProcess(), &createFt, &exitFt, &kernelFt, &userFt)) {
        return 0u;
    }
    return (((uint64_t)createFt.dwHighDateTime) << 32) | (uint64_t)createFt.dwLowDateTime;
}

static void ReadHostInstallationId(char* dst, size_t dstCap) {
    if (dst == NULL || dstCap == 0) {
        return;
    }
    dst[0] = '\0';

    wchar_t receiptPath[4096];
    DWORD len = GetModuleFileNameW(NULL, receiptPath, (DWORD)(sizeof(receiptPath) / sizeof(receiptPath[0])));
    if (len == 0 || len >= (DWORD)(sizeof(receiptPath) / sizeof(receiptPath[0]) - 32)) {
        return;
    }
    receiptPath[len] = L'\0';
    DWORD cut = len;
    while (cut > 0 && receiptPath[cut - 1] != L'\\' && receiptPath[cut - 1] != L'/') {
        --cut;
    }
    if (cut == 0) {
        return;
    }
    static const wchar_t kReceiptName[] = L"CSPPlus-install.json";
    const DWORD nameLen = (DWORD)(sizeof(kReceiptName) / sizeof(kReceiptName[0])) - 1u;
    if (cut + nameLen + 1u >= (DWORD)(sizeof(receiptPath) / sizeof(receiptPath[0]))) {
        return;
    }
    for (DWORD i = 0; i <= nameLen; ++i) {
        receiptPath[cut + i] = kReceiptName[i];
    }

    HANDLE hFile = CreateFileW(
        receiptPath,
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        NULL,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        NULL);
    if (hFile == INVALID_HANDLE_VALUE) {
        return;
    }

    LARGE_INTEGER sz;
    if (!GetFileSizeEx(hFile, &sz) || sz.QuadPart <= 0 || sz.QuadPart > 131072) {
        CloseHandle(hFile);
        return;
    }

    static char sReceiptBuf[131073];
    DWORD toRead = (DWORD)sz.QuadPart;
    DWORD got = 0;
    BOOL ok = ReadFile(hFile, sReceiptBuf, toRead, &got, NULL);
    CloseHandle(hFile);
    if (!ok || got == 0) {
        return;
    }
    sReceiptBuf[got] = '\0';

    const char* key = "\"InstallationId\"";
    const char* p = strstr(sReceiptBuf, key);
    if (p == NULL) {
        return;
    }
    p += strlen(key);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
        ++p;
    }
    if (*p != ':') {
        return;
    }
    ++p;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
        ++p;
    }
    if (*p != '"') {
        return;
    }
    ++p;
    size_t out = 0;
    while (*p != '\0' && *p != '"' && out + 1 < dstCap) {
        unsigned char c = (unsigned char)*p++;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_') {
            dst[out++] = (char)c;
        } else {
            out = 0;
            break;
        }
    }
    if (*p != '"') {
        out = 0;
    }
    dst[out] = '\0';
}

static void LogLoaderIoFailure(const char* stage, DWORD winErr) {
    char msg[160];
    _snprintf_s(
        msg,
        sizeof(msg),
        _TRUNCATE,
        "AA_CSPPlusLoader: WriteRuntimeStatusReceipt failed stage=%s err=%lu\n",
        stage != NULL ? stage : "unknown",
        (unsigned long)winErr);
    OutputDebugStringA(msg);
}

static int WriteRuntimeStatusReceipt(const char* phase, const char* reason) {
    DWORD savedErr = GetLastError();
    int success = 0;
    wchar_t localApp[1024];
    wchar_t exePath[1024];
    DWORD nLocal = GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, (DWORD)(sizeof(localApp) / sizeof(localApp[0])));
    DWORD nExe = GetModuleFileNameW(NULL, exePath, (DWORD)(sizeof(exePath) / sizeof(exePath[0])));
    if (nLocal == 0 || nLocal >= 900 || nExe == 0 || nExe >= 1020) {
        LogLoaderIoFailure("env_or_exe_path", GetLastError());
        SetLastError(savedErr);
        return 0;
    }

    wchar_t dirPath[1024];
    wchar_t filePath[1024];
    wchar_t tmpPath[1024];
    DWORD pid = GetCurrentProcessId();
    _snwprintf_s(dirPath, sizeof(dirPath) / sizeof(dirPath[0]), _TRUNCATE, L"%ls\\CSPPlus", localApp);
    if (!CreateDirectoryW(dirPath, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) {
        LogLoaderIoFailure("mkdir_root", GetLastError());
        SetLastError(savedErr);
        return 0;
    }
    _snwprintf_s(dirPath, sizeof(dirPath) / sizeof(dirPath[0]), _TRUNCATE, L"%ls\\CSPPlus\\runtime", localApp);
    if (!CreateDirectoryW(dirPath, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) {
        LogLoaderIoFailure("mkdir_runtime", GetLastError());
        SetLastError(savedErr);
        return 0;
    }
    _snwprintf_s(filePath, sizeof(filePath) / sizeof(filePath[0]), _TRUNCATE, L"%ls\\runtime-%lu.json", dirPath, (unsigned long)pid);
    _snwprintf_s(tmpPath, sizeof(tmpPath) / sizeof(tmpPath[0]), _TRUNCATE, L"%ls.tmp", filePath);

    char exeUtf8[2048];
    int utf8Len = WideCharToMultiByte(CP_UTF8, 0, exePath, -1, exeUtf8, (int)sizeof(exeUtf8), NULL, NULL);
    if (utf8Len <= 1) {
        LogLoaderIoFailure("utf8_encode", GetLastError());
        SetLastError(savedErr);
        return 0;
    }

    char escapedExe[4096];
    size_t outPos = 0;
    for (int i = 0; i < utf8Len - 1 && outPos + 8 < sizeof(escapedExe); ++i) {
        unsigned char c = (unsigned char)exeUtf8[i];
        if (c == '\\' || c == '"') {
            escapedExe[outPos++] = '\\';
            escapedExe[outPos++] = (char)c;
        } else if (c < 0x20u) {
            int n = _snprintf_s(escapedExe + outPos, sizeof(escapedExe) - outPos, _TRUNCATE, "\\u%04x", (unsigned)c);
            if (n > 0) outPos += (size_t)n;
        } else {
            escapedExe[outPos++] = (char)c;
        }
    }
    escapedExe[outPos] = '\0';

    char safePhase[32];
    char safeReason[64];
    char installId[64];
    SanitizeAsciiToken(phase, "unknown", safePhase, sizeof(safePhase));
    SanitizeAsciiToken(reason, "", safeReason, sizeof(safeReason));
    ReadHostInstallationId(installId, sizeof(installId));

    SYSTEMTIME st;
    GetSystemTime(&st);
    const uint64_t created100ns = GetCurrentProcessCreationTime100ns();
    char jsonBuf[5120];
    int jsonLen = _snprintf_s(
        jsonBuf,
        sizeof(jsonBuf),
        _TRUNCATE,
        "{\"build\":\"%s\",\"packageVersion\":\"%s\",\"productVersion\":\"%s\",\"installationId\":\"%s\","
        "\"pid\":%lu,\"creationTime100ns\":%llu,\"exe\":\"%s\","
        "\"utc\":\"%04u-%02u-%02uT%02u:%02u:%02u.%03uZ\",\"phase\":\"%s\",\"reason\":\"%s\"}",
        CSPPLUS_TRIAL_PROTOCOL_ID_A,
        CSPPLUS_PRODUCT_VERSION_A,
        CSPPLUS_PRODUCT_VERSION_A,
        installId,
        (unsigned long)pid,
        (unsigned long long)created100ns,
        escapedExe,
        (unsigned)st.wYear, (unsigned)st.wMonth, (unsigned)st.wDay,
        (unsigned)st.wHour, (unsigned)st.wMinute, (unsigned)st.wSecond, (unsigned)st.wMilliseconds,
        safePhase,
        safeReason);

    if (jsonLen > 0) {
        HANDLE hFile = CreateFileW(
            tmpPath,
            GENERIC_WRITE,
            0,
            NULL,
            CREATE_ALWAYS,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH,
            NULL);
        if (hFile == INVALID_HANDLE_VALUE) {
            LogLoaderIoFailure("create_tmp", GetLastError());
        } else {
            DWORD written = 0;
            BOOL ok = WriteFile(hFile, jsonBuf, (DWORD)jsonLen, &written, NULL) && written == (DWORD)jsonLen;
            if (!ok) {
                LogLoaderIoFailure("write_tmp", GetLastError());
            } else if (!FlushFileBuffers(hFile)) {
                ok = FALSE;
                LogLoaderIoFailure("flush_tmp", GetLastError());
            }
            if (!CloseHandle(hFile) && ok) {
                ok = FALSE;
                LogLoaderIoFailure("close_tmp", GetLastError());
            }
            if (ok) {
                if (MoveFileExW(tmpPath, filePath, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                    success = 1;
                    /* P05: Best-effort O(1) incremental latest-receipt pointer for non-running probe fast path. */
                    wchar_t latestPath[1024];
                    wchar_t latestTmp[1024];
                    _snwprintf_s(latestPath, sizeof(latestPath) / sizeof(latestPath[0]), _TRUNCATE, L"%ls\\latest.json", dirPath);
                    _snwprintf_s(latestTmp, sizeof(latestTmp) / sizeof(latestTmp[0]), _TRUNCATE, L"%ls\\latest-%lu.tmp", dirPath, (unsigned long)pid);
                    HANDLE hLatest = CreateFileW(
                        latestTmp,
                        GENERIC_WRITE,
                        0,
                        NULL,
                        CREATE_ALWAYS,
                        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH,
                        NULL);
                    if (hLatest != INVALID_HANDLE_VALUE) {
                        DWORD lw = 0;
                        BOOL lok = WriteFile(hLatest, jsonBuf, (DWORD)jsonLen, &lw, NULL) && lw == (DWORD)jsonLen && FlushFileBuffers(hLatest);
                        if (!CloseHandle(hLatest)) lok = FALSE;
                        if (!lok || !MoveFileExW(latestTmp, latestPath, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                            DeleteFileW(latestTmp);
                        }
                    }
                } else {
                    LogLoaderIoFailure("move_replace", GetLastError());
                    DeleteFileW(tmpPath);
                }
            } else {
                DeleteFileW(tmpPath);
            }
        }
    } else {
        LogLoaderIoFailure("format_json", ERROR_INSUFFICIENT_BUFFER);
    }
    SetLastError(savedErr);
    return success;
}

static const char* DiagnoseInvalidCommitStatus(bool commitOk, const CspPlusInitStatusV1* st) {
    if (!commitOk) {
        return (st != NULL && st->reason[0] != '\0') ? st->reason : "core_commit_failed";
    }
    if (!CSPPlus_IsInitStatusAbiValid(st)) {
        return "core_init_status_abi_invalid";
    }
    if ((st->flags & (uint32_t)CSPPLUS_INIT_FLAG_ROLLBACK_BROKEN) != 0u) {
        return "core_rollback_broken";
    }
    if ((st->flags & (uint32_t)CSPPLUS_INIT_FLAG_REQUIRED_OK) == 0u) {
        return "missing_required_ok";
    }
    if ((st->flags & (uint32_t)CSPPLUS_INIT_FLAG_HOOKS_COMMITTED) == 0u) {
        return "missing_hooks_committed";
    }
    if ((st->flags & (uint32_t)CSPPLUS_INIT_FLAG_HOOKS_SEALED) == 0u) {
        return "missing_hooks_sealed";
    }
    if ((st->flags & (uint32_t)CSPPLUS_INIT_FLAG_COMPANION_COMMIT) == 0u) {
        return "missing_companion_commit";
    }
    if ((st->flags & (uint32_t)CSPPLUS_INIT_FLAG_POST_BATCH_OK) == 0u) {
        return "missing_post_batch_ok";
    }
    if (st->requiredTotal > 0u && st->requiredSucceeded < st->requiredTotal) {
        return "contradictory_required_counts";
    }
    if (st->phase == (uint32_t)CSPPLUS_INIT_PHASE_READY &&
        st->optionalTotal > st->optionalSucceeded) {
        return "contradictory_optional_counts";
    }
    if (st->phase != (uint32_t)CSPPLUS_INIT_PHASE_READY &&
        st->phase != (uint32_t)CSPPLUS_INIT_PHASE_DEGRADED) {
        return "core_commit_phase_not_usable";
    }
    return "core_commit_status_invalid";
}

static int CanonicalPathsEqual(const wchar_t* a, const wchar_t* b) {
    if (a == NULL || b == NULL || a[0] == L'\0' || b[0] == L'\0') {
        return 0;
    }
    wchar_t fullA[4096];
    wchar_t fullB[4096];
    DWORD lenA = GetFullPathNameW(a, (DWORD)(sizeof(fullA) / sizeof(fullA[0])), fullA, NULL);
    DWORD lenB = GetFullPathNameW(b, (DWORD)(sizeof(fullB) / sizeof(fullB[0])), fullB, NULL);
    if (lenA == 0 || lenA >= (DWORD)(sizeof(fullA) / sizeof(fullA[0])) ||
        lenB == 0 || lenB >= (DWORD)(sizeof(fullB) / sizeof(fullB[0]))) {
        return 0;
    }
    return _wcsicmp(fullA, fullB) == 0 ? 1 : 0;
}

typedef enum CoreLoadResult {
    CORE_LOAD_OK = 0,
    CORE_LOAD_HOST_PATH_ERROR = 1,
    CORE_LOAD_PATH_MISMATCH = 2,
    CORE_LOAD_MISSING = 3
} CoreLoadResult;

/*
 * S03 hardened loader resolution:
 *  - Always derives expected <HostDir>\CSPPlusCore.dll before checking loaded modules.
 *  - If CSPPlusCore.dll is already loaded, verifies its full image path matches <HostDir>\CSPPlusCore.dll;
 *    rejects any same-basename module loaded from another directory.
 */
static CoreLoadResult LoadVerifiedCoreFromHostDir(HMODULE* outModule) {
    if (outModule == NULL) {
        return CORE_LOAD_HOST_PATH_ERROR;
    }
    *outModule = NULL;

    wchar_t expectedPath[4096];
    DWORD len = GetModuleFileNameW(NULL, expectedPath, (DWORD)(sizeof(expectedPath) / sizeof(expectedPath[0])));
    if (len == 0 || len >= (DWORD)(sizeof(expectedPath) / sizeof(expectedPath[0]) - 32)) {
        return CORE_LOAD_HOST_PATH_ERROR;
    }
    expectedPath[len] = L'\0';

    DWORD cut = len;
    while (cut > 0 && expectedPath[cut - 1] != L'\\' && expectedPath[cut - 1] != L'/') {
        --cut;
    }
    if (cut == 0) {
        return CORE_LOAD_HOST_PATH_ERROR;
    }

    static const wchar_t kCoreName[] = L"CSPPlusCore.dll";
    const DWORD nameLen = (DWORD)(sizeof(kCoreName) / sizeof(kCoreName[0])) - 1u;
    if (cut + nameLen + 1u >= (DWORD)(sizeof(expectedPath) / sizeof(expectedPath[0]))) {
        return CORE_LOAD_HOST_PATH_ERROR;
    }
    for (DWORD i = 0; i <= nameLen; ++i) {
        expectedPath[cut + i] = kCoreName[i];
    }

    HMODULE existing = GetModuleHandleW(kCoreName);
    if (existing != NULL) {
        wchar_t loadedPath[4096];
        DWORD loadedLen = GetModuleFileNameW(existing, loadedPath, (DWORD)(sizeof(loadedPath) / sizeof(loadedPath[0])));
        if (loadedLen == 0 || loadedLen >= (DWORD)(sizeof(loadedPath) / sizeof(loadedPath[0]))) {
            return CORE_LOAD_PATH_MISMATCH;
        }
        loadedPath[loadedLen] = L'\0';
        if (!CanonicalPathsEqual(expectedPath, loadedPath)) {
            return CORE_LOAD_PATH_MISMATCH;
        }
        *outModule = existing;
        return CORE_LOAD_OK;
    }

    HMODULE loaded = LoadLibraryExW(expectedPath, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (loaded == NULL) {
        return CORE_LOAD_MISSING;
    }

    wchar_t actualPath[4096];
    DWORD actualLen = GetModuleFileNameW(loaded, actualPath, (DWORD)(sizeof(actualPath) / sizeof(actualPath[0])));
    if (actualLen == 0 || actualLen >= (DWORD)(sizeof(actualPath) / sizeof(actualPath[0])) ||
        !CanonicalPathsEqual(expectedPath, actualPath)) {
        FreeLibrary(loaded);
        return CORE_LOAD_PATH_MISMATCH;
    }

    *outModule = loaded;
    return CORE_LOAD_OK;
}

static void BootstrapCoreOnce(void) {
    if (InterlockedCompareExchange(&gBootstrapState, 1, 0) != 0) {
        return;
    }

    WriteRuntimeStatusReceipt("starting", "core_initialization");

    HMODULE core = NULL;
    const CoreLoadResult loadRes = LoadVerifiedCoreFromHostDir(&core);
    if (loadRes == CORE_LOAD_PATH_MISMATCH) {
        WriteRuntimeStatusReceipt("failed", "core_path_mismatch");
    } else if (loadRes != CORE_LOAD_OK || core == NULL) {
        WriteRuntimeStatusReceipt("failed", "core_dll_missing");
    } else {
        PFN_CSPPlus_Initialize fnInit =
            (PFN_CSPPlus_Initialize)GetProcAddress(core, CSPPLUS_SYM_INITIALIZE);
        PFN_CSPPlus_CommitInitializationV2 fnCommitV2 =
            (PFN_CSPPlus_CommitInitializationV2)GetProcAddress(core, CSPPLUS_SYM_COMMIT_INITIALIZATION_V2);
        PFN_CSPPlus_GetInitStatusV1 fnGetStatus =
            (PFN_CSPPlus_GetInitStatusV1)GetProcAddress(core, CSPPLUS_SYM_GET_INIT_STATUS_V1);
        PFN_CSPPlus_AbortInitialization fnAbort =
            (PFN_CSPPlus_AbortInitialization)GetProcAddress(core, CSPPLUS_SYM_ABORT_INITIALIZATION);

        /* R01: All 4 lifecycle contract symbols are mandatory; never claim ready if any is missing. */
        if (fnInit == NULL || fnCommitV2 == NULL || fnGetStatus == NULL || fnAbort == NULL) {
            WriteRuntimeStatusReceipt("failed", "core_required_exports_missing");
        } else if (!fnInit()) {
            CspPlusInitStatusV1 st;
            ZeroMemory(&st, sizeof(st));
            st.structSize = (uint32_t)sizeof(st);
            const char* failReason = "core_initialize_failed";
            if (fnGetStatus(&st) && st.reason[0] != '\0') {
                failReason = st.reason;
            }
            fnAbort();
            WriteRuntimeStatusReceipt("failed", failReason);
        } else {
            CspPlusInitStatusV1 st;
            ZeroMemory(&st, sizeof(st));
            st.structSize = (uint32_t)sizeof(st);
            const bool commitOk = fnCommitV2(&st);
            const bool statusValid = commitOk && (CSPPlus_IsInitStatusCommittedUsable(&st) != 0);

            if (statusValid && st.phase == CSPPLUS_INIT_PHASE_READY) {
                (void)WriteRuntimeStatusReceipt("ready", st.reason[0] != '\0' ? st.reason : "initialization_complete");
            } else if (statusValid && st.phase == CSPPLUS_INIT_PHASE_DEGRADED) {
                (void)WriteRuntimeStatusReceipt("degraded", st.reason[0] != '\0' ? st.reason : "optional_modules_degraded");
            } else {
                const char* diagReason = DiagnoseInvalidCommitStatus(commitOk, &st);
                const char* failReason = (!commitOk && st.reason[0] != '\0') ? st.reason : diagReason;
                fnAbort();
                (void)WriteRuntimeStatusReceipt("failed", failReason);
            }
        }
    }

    InterlockedExchange(&gBootstrapState, 2);
}

static int RegisterHiddenModule(TriglavPlugInServer* server) {
    if (server == NULL || server->hostObject == NULL) {
        return 0;
    }
    const TriglavPlugInModuleInitializeRecord* mod = server->recordSuite.moduleInitializeRecord;
    const TriglavPlugInStringService* strings = server->serviceSuite.stringService;
    if (mod == NULL || strings == NULL ||
        mod->getHostVersionProc == NULL ||
        mod->setModuleIDProc == NULL ||
        mod->setModuleKindProc == NULL ||
        strings->createWithAsciiStringProc == NULL ||
        strings->releaseProc == NULL) {
        return 0;
    }

    TriglavPlugInInt hostVersion = 0;
    if (mod->getHostVersionProc(&hostVersion, server->hostObject) != kTriglavPlugInAPIResultSuccess ||
        hostVersion < kTriglavPlugInNeedHostVersion) {
        return 0;
    }

    TriglavPlugInStringObject idObj = NULL;
    const TriglavPlugInInt idLen = (TriglavPlugInInt)(sizeof(kLoaderModuleId) - 1u);
    if (strings->createWithAsciiStringProc(&idObj, kLoaderModuleId, idLen) != kTriglavPlugInAPIResultSuccess ||
        idObj == NULL) {
        return 0;
    }

    const TriglavPlugInInt setIdRes = mod->setModuleIDProc(server->hostObject, idObj);
    strings->releaseProc(idObj);
    if (setIdRes != kTriglavPlugInAPIResultSuccess) {
        return 0;
    }

    if (mod->setModuleKindProc(server->hostObject, kHiddenModuleKind) != kTriglavPlugInAPIResultSuccess) {
        return 0;
    }
    return 1;
}

__declspec(dllexport) void TRIGLAV_PLUGIN_API TriglavPluginCall(
    TriglavPlugInInt* result,
    TriglavPlugInPtr* data,
    TriglavPlugInInt selector,
    TriglavPlugInServer* server,
    TriglavPlugInPtr reserved)
{
    (void)reserved;
    if (result == NULL) {
        return;
    }
    *result = kTriglavPlugInCallResultFailed;
    if (data == NULL) {
        return;
    }

    if (selector == kTriglavPlugInSelectorModuleInitialize) {
        if (server == NULL || *data != NULL) {
            return;
        }
        if (!RegisterHiddenModule(server)) {
            return;
        }
        BootstrapCoreOnce();
        *data = (TriglavPlugInPtr)&gInstanceSentinel;
        *result = kTriglavPlugInCallResultSuccess;
        return;
    }

    if (selector == kTriglavPlugInSelectorModuleTerminate) {
        /* Never unload CSPPlusCore.dll here; its hooks remain resident until process exit. */
        *data = NULL;
        *result = kTriglavPlugInCallResultSuccess;
        return;
    }
}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID reserved) {
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
    }
    return TRUE;
}
