#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mutex>

namespace vhsv::loader {
// Strict 2-level lock hierarchy shared across native UI hooks (never invert):
//   Level 1: native_ui_callback_mutex() - unified recursive mutex protecting
//            NativeDecimalTrial and NativeWheelTrial state and hook lifecycle.
//   Level 2: native_ui_patch_mutex() - leaf non-recursive mutex serializing
//            all VirtualProtect / atomic code-edit / vtable-slot operations
//            across NativeUiRedirect and NativeUiSlot.
inline std::recursive_mutex& native_ui_callback_mutex() noexcept {
    static std::recursive_mutex mutex;
    return mutex;
}
inline std::mutex& native_ui_patch_mutex() noexcept {
    static std::mutex mutex;
    return mutex;
}
// Packed hosts (e.g. CSP 5.1.0) intercept pseudo-handle (-1) VirtualProtect on
// mapped image pages (returning ERROR_NOACCESS); fall back to an explicit real
// process handle via OpenProcess(PROCESS_VM_OPERATION) + VirtualProtectEx,
// matching CspVirtualProtect.cpp while keeping header-only VHSV
// tests free of a core link dependency.
inline BOOL protect_memory(LPVOID address, SIZE_T size, DWORD protection, PDWORD previous) noexcept {
    const DWORD before = GetLastError();
    if (VirtualProtect(address, size, protection, previous)) {
        SetLastError(before);
        return TRUE;
    }
    BOOL ok = FALSE;
    DWORD final_error = GetLastError();
    HANDLE process = OpenProcess(PROCESS_VM_OPERATION, FALSE, GetCurrentProcessId());
    if (process) {
        ok = VirtualProtectEx(process, address, size, protection, previous);
        if (!ok) final_error = GetLastError();
        CloseHandle(process);
    }
    SetLastError(ok ? before : final_error);
    return ok;
}
}
