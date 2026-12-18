/*
 * AA_CSPPlusLoader.c — Clean-Room Minimal Host Bootstrap Plugin (~15 KB)
 *
 * Placed in <HostDir>\PlugIn\PAINT\AA_CSPPlusLoader.dll so the host's
 * alphabetical plugin scan loads CSPPlusCore.dll from <HostDir> at startup
 * before other plugins, invokes the frozen two-phase C ABI
 * (CSPPlus_Initialize -> CSPPlus_CommitInitialization / AbortInitialization),
 * and registers with moduleKind=0 (no visible Filter menu entry).
 */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "TriglavAbi.h"
#include "CspPlusExports.h"

static const char kLoaderModuleId[] = "6b48c3e1-9f72-4a5d-b21e-7c0d5a9f3e41";
static const TriglavPlugInInt kHiddenModuleKind = 0;

static volatile LONG gBootstrapState = 0; /* 0 = idle, 1 = running, 2 = done */
static int gInstanceSentinel = 1;

static void WriteRuntimeStatusReceipt(const char* phase, const char* reason) {
    DWORD savedErr = GetLastError();
    wchar_t localApp[1024];
    wchar_t exePath[1024];
    DWORD nLocal = GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, (DWORD)(sizeof(localApp) / sizeof(localApp[0])));
    DWORD nExe = GetModuleFileNameW(NULL, exePath, (DWORD)(sizeof(exePath) / sizeof(exePath[0])));
    if (nLocal == 0 || nLocal >= 900 || nExe == 0 || nExe >= 1020) {
        SetLastError(savedErr);
        return;
    }

    wchar_t dirPath[1024];
    wchar_t filePath[1024];
    wchar_t tmpPath[1024];
    DWORD pid = GetCurrentProcessId();
    _snwprintf_s(dirPath, sizeof(dirPath) / sizeof(dirPath[0]), _TRUNCATE, L"%ls\\CSPPlus", localApp);
    CreateDirectoryW(dirPath, NULL);
    _snwprintf_s(dirPath, sizeof(dirPath) / sizeof(dirPath[0]), _TRUNCATE, L"%ls\\CSPPlus\\runtime", localApp);
    CreateDirectoryW(dirPath, NULL);
    _snwprintf_s(filePath, sizeof(filePath) / sizeof(filePath[0]), _TRUNCATE, L"%ls\\runtime-%lu.json", dirPath, (unsigned long)pid);
    _snwprintf_s(tmpPath, sizeof(tmpPath) / sizeof(tmpPath[0]), _TRUNCATE, L"%ls.tmp", filePath);

    char exeUtf8[2048];
    int utf8Len = WideCharToMultiByte(CP_UTF8, 0, exePath, -1, exeUtf8, (int)sizeof(exeUtf8), NULL, NULL);
    if (utf8Len <= 1) {
        SetLastError(savedErr);
        return;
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

    SYSTEMTIME st;
    GetSystemTime(&st);
    char jsonBuf[4608];
    int jsonLen = _snprintf_s(
        jsonBuf,
        sizeof(jsonBuf),
        _TRUNCATE,
        "{\"build\":\"CSPPlus-ui-trial-20261008\",\"pid\":%lu,\"exe\":\"%s\","
        "\"utc\":\"%04u-%02u-%02uT%02u:%02u:%02u.%03uZ\",\"phase\":\"%s\",\"reason\":\"%s\"}",
        (unsigned long)pid,
        escapedExe,
        (unsigned)st.wYear, (unsigned)st.wMonth, (unsigned)st.wDay,
        (unsigned)st.wHour, (unsigned)st.wMinute, (unsigned)st.wSecond, (unsigned)st.wMilliseconds,
        phase ? phase : "unknown",
        reason ? reason : "");

    if (jsonLen > 0) {
        HANDLE hFile = CreateFileW(tmpPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (hFile != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            BOOL ok = WriteFile(hFile, jsonBuf, (DWORD)jsonLen, &written, NULL) && written == (DWORD)jsonLen;
            CloseHandle(hFile);
            if (ok) {
                MoveFileExW(tmpPath, filePath, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
            } else {
                DeleteFileW(tmpPath);
            }
        }
    }
    SetLastError(savedErr);
}

static HMODULE LoadCoreFromHostDir(void) {
    HMODULE existing = GetModuleHandleW(L"CSPPlusCore.dll");
    if (existing != NULL) {
        return existing;
    }

    wchar_t pathBuf[4096];
    DWORD len = GetModuleFileNameW(NULL, pathBuf, (DWORD)(sizeof(pathBuf) / sizeof(pathBuf[0])));
    if (len == 0 || len >= (DWORD)(sizeof(pathBuf) / sizeof(pathBuf[0]) - 32)) {
        return NULL;
    }
    pathBuf[len] = L'\0';

    DWORD cut = len;
    while (cut > 0 && pathBuf[cut - 1] != L'\\' && pathBuf[cut - 1] != L'/') {
        --cut;
    }
    if (cut == 0) {
        return NULL;
    }

    static const wchar_t kCoreName[] = L"CSPPlusCore.dll";
    const DWORD nameLen = (DWORD)(sizeof(kCoreName) / sizeof(kCoreName[0])) - 1u;
    if (cut + nameLen + 1u >= (DWORD)(sizeof(pathBuf) / sizeof(pathBuf[0]))) {
        return NULL;
    }
    for (DWORD i = 0; i <= nameLen; ++i) {
        pathBuf[cut + i] = kCoreName[i];
    }

    return LoadLibraryExW(pathBuf, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
}

static void BootstrapCoreOnce(void) {
    if (InterlockedCompareExchange(&gBootstrapState, 1, 0) != 0) {
        return;
    }

    WriteRuntimeStatusReceipt("starting", "core_initialization");

    HMODULE core = LoadCoreFromHostDir();
    if (core == NULL) {
        WriteRuntimeStatusReceipt("failed", "core_dll_missing");
    } else {
        PFN_CSPPlus_Initialize fnInit =
            (PFN_CSPPlus_Initialize)GetProcAddress(core, CSPPLUS_SYM_INITIALIZE);
        PFN_CSPPlus_CommitInitialization fnCommit =
            (PFN_CSPPlus_CommitInitialization)GetProcAddress(core, CSPPLUS_SYM_COMMIT_INITIALIZATION);
        PFN_CSPPlus_AbortInitialization fnAbort =
            (PFN_CSPPlus_AbortInitialization)GetProcAddress(core, CSPPLUS_SYM_ABORT_INITIALIZATION);

        if (fnInit == NULL) {
            WriteRuntimeStatusReceipt("failed", "core_init_symbol_missing");
        } else if (fnInit()) {
            if (fnCommit != NULL) {
                fnCommit();
            }
            WriteRuntimeStatusReceipt("ready", "initialization_complete");
        } else {
            if (fnAbort != NULL) {
                fnAbort();
            }
            WriteRuntimeStatusReceipt("failed", "core_initialize_failed");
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
