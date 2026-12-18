#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstdint>

namespace BrushLabCoreResolve {

// Unified runtime-only core DLL resolver (ZERO static PE imports).
// Wave 1-2 transition: prefers CSPPlusCore.dll, falls back to legacy CSPMOD.dll.
inline HMODULE ResolveCoreModule(const wchar_t** matchedNameOut = nullptr) noexcept {
    if (HMODULE m = GetModuleHandleW(L"CSPPlusCore.dll")) {
        if (matchedNameOut) *matchedNameOut = L"CSPPlusCore.dll";
        return m;
    }
    if (HMODULE m = GetModuleHandleW(L"CSPMOD.dll")) {
        if (matchedNameOut) *matchedNameOut = L"CSPMOD.dll";
        return m;
    }
    if (matchedNameOut) *matchedNameOut = nullptr;
    return nullptr;
}

// Unified runtime-only companion/core DLL resolver (ZERO static PE imports).
// Wave 1-2 transition: prefers CSPPlusCore.dll, falls back to legacy CSPMODVP.dll.
inline HMODULE ResolveCompanionModule(const wchar_t** matchedNameOut = nullptr) noexcept {
    if (HMODULE m = GetModuleHandleW(L"CSPPlusCore.dll")) {
        if (matchedNameOut) *matchedNameOut = L"CSPPlusCore.dll";
        return m;
    }
    if (HMODULE m = GetModuleHandleW(L"CSPMODVP.dll")) {
        if (matchedNameOut) *matchedNameOut = L"CSPMODVP.dll";
        return m;
    }
    if (matchedNameOut) *matchedNameOut = nullptr;
    return nullptr;
}

inline bool MatchesResolvedCore(uintptr_t verifiedMain) noexcept {
    if (!verifiedMain) return false;
    if (HMODULE core = GetModuleHandleW(L"CSPPlusCore.dll")) {
        if (reinterpret_cast<uintptr_t>(core) == verifiedMain) return true;
    }
    if (HMODULE legacy = GetModuleHandleW(L"CSPMOD.dll")) {
        if (reinterpret_cast<uintptr_t>(legacy) == verifiedMain) return true;
    }
    return false;
}

} // namespace BrushLabCoreResolve
