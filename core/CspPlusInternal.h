#pragma once
/*
 * CspPlusInternal.h — Internal coordination helpers shared inside
 * cspplus-clean/core/ and cspplus-clean/ui/.
 *
 * Strictly internal to CSPPlusCore.dll (never exported; Wave 0 contracts in
 * cspplus-clean/include/ remain untouched).
 */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <string>

#include "CspPlusCoreApi.h"

namespace CspPlusInternal {

// Core module handle registration (set by DllMain on DLL_PROCESS_ATTACH).
void SetCoreModuleHandle(HMODULE mod) noexcept;
HMODULE GetCoreModuleHandle() noexcept;

// Canonical 5.1.0 RVA lookup via Profile v2 channelA.core.constants.canonicalRvas
// (zero JsonCpp dependency; parses HostProfileV2::rawJsonUtf8 once on demand).
uint32_t LookupCanonical510Rva(uint32_t canonical510Rva) noexcept;

// Companion core lifecycle hooks implemented by CSPIdleGate.cpp.
bool InitializeCompanionCore(HMODULE selfModule);
bool AbortCompanionCore();
void CommitCompanionCore();

// Filter live-preview state query implemented by CspPlusMenu.cpp.
int QueryFilterPreviewEnabled() noexcept;

// Smooth filter presence synchronization helper (for WorkTimeSettings UI).
std::atomic<uint64_t>& SmoothFiltersMaskAtom() noexcept;
uint64_t GetLoadedSmoothFiltersMask() noexcept;
void NotifySmoothFilterLoaded(const char* name) noexcept;

// Internal native message box entrypoint used by CspPlusHost::ShowNativeMessage.
void InitNativeMessageBox() noexcept;
int ShowNativeMessageBoxOwned(HWND owner, const wchar_t* title, const wchar_t* text, unsigned kind, bool confirm) noexcept;

// Optional config INI path override (used by unit tests to isolate INI I/O).
void SetConfigIniPathOverrideForTests(const wchar_t* iniPath);
void ClearConfigIniPathOverrideForTests();

// Optional Profile v2 override (used by core API unit tests).
void ResetCoreModuleRegistryForTests() noexcept;

} // namespace CspPlusInternal
