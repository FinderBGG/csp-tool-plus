/*
 * CspVirtualProtect.cpp — Packed-host-safe VirtualProtect compatibility layer
 *
 * Preserves full compatibility with packed host binaries (e.g. CSP 5.1.0) where
 * VirtualProtect() on the current-process pseudo-handle (-1) fails with
 * ERROR_NOACCESS for mapped executable pages, falling back to
 * OpenProcess(PROCESS_VM_OPERATION) + VirtualProtectEx().
 *
 * This module does NOT export any KERNEL32 proxy forwarders; it is linked
 * directly into CSPPlusCore.dll and invoked in-process by CspPlusHooks and NativeBridge.
 */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdio>
#include <cstdint>

#include "CspPlusCoreApi.h"

namespace {
volatile LONG gVpCalls = 0;
volatile LONG gVpFailures = 0;
} // namespace

extern "C" BOOL WINAPI CspVirtualProtect(LPVOID address, SIZE_T size, DWORD protection, PDWORD previous) {
    const DWORD before = GetLastError();
    const BOOL direct = VirtualProtect(address, size, protection, previous);
    const DWORD directError = direct ? 0u : GetLastError();
    BOOL result = direct;

    // Packed hosts can reject VirtualProtect() via the current-process pseudo
    // handle (-1) on mapped executable pages; a real PROCESS_VM_OPERATION handle
    // with VirtualProtectEx() succeeds cleanly.
    if (!result) {
        HANDLE process = OpenProcess(PROCESS_VM_OPERATION, FALSE, GetCurrentProcessId());
        if (process != nullptr) {
            result = VirtualProtectEx(process, address, size, protection, previous);
            const DWORD fallbackErr = GetLastError();
            CloseHandle(process);
            SetLastError(fallbackErr);
        }
    }

    const DWORD finalError = result ? 0u : GetLastError();
    const LONG callNum = InterlockedIncrement(&gVpCalls);
    const LONG failNum = result ? 0 : InterlockedIncrement(&gVpFailures);

    if ((!direct && callNum <= 128) || (failNum > 0 && (failNum <= 16 || (failNum % 1024) == 0))) {
        CspPlus::CspPlusHost::Logf(
            "VirtualProtect",
            "#%ld address=%p size=%llu prot=0x%lX direct=%d directErr=%lu fallback=%d finalErr=%lu old=0x%lX",
            callNum,
            address,
            static_cast<unsigned long long>(size),
            static_cast<unsigned long>(protection),
            direct ? 1 : 0,
            static_cast<unsigned long>(directError),
            (!direct && result) ? 1 : 0,
            static_cast<unsigned long>(finalError),
            (result && previous) ? static_cast<unsigned long>(*previous) : 0ul);
    }

    SetLastError(result ? before : finalError);
    return result;
}
