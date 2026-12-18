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
#include "CspPlusExports.h"

namespace CspPlusFilter {

// Resolves the host-resident core DLL with zero static PE imports.
// Prefers CSPPlusCore.dll; during Wave 1-2 transition allows fallback to CSPMODVP.dll.
inline HMODULE ResolveCoreModule() noexcept {
    if (HMODULE core = GetModuleHandleW(CSPPLUS_CORE_DLL_NAME_W)) {
        return core;
    }
    return GetModuleHandleW(L"CSPMODVP.dll");
}

inline void NotifySmoothFilterLoaded(const char* filterName) noexcept {
    if (!filterName || !*filterName) return;
    if (HMODULE core = ResolveCoreModule()) {
        auto fn = reinterpret_cast<PFN_CSPPlus_NotifySmoothFilterLoaded>(
            GetProcAddress(core, CSPPLUS_SYM_NOTIFY_SMOOTH_FILTER_LOADED));
        if (fn) {
            fn(filterName);
        }
    }
}

inline bool IsHostPreviewEnabled() noexcept {
    if (HMODULE core = ResolveCoreModule()) {
        auto fn = reinterpret_cast<PFN_CSPPlus_IsFilterPreviewEnabled>(
            GetProcAddress(core, CSPPLUS_SYM_IS_FILTER_PREVIEW_ENABLED));
        if (fn) {
            return fn() != 0;
        }
    }
    return true;
}

inline void LogDiagnostic(const char* message) noexcept {
    if (!message || !*message) return;
    if (HMODULE core = ResolveCoreModule()) {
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
