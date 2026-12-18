#pragma once
#include <windows.h>
#include <cstdint>

namespace CspProfileV2 { struct VhsvBinding; }

// Companion-owned feature; never pass this bit into the older core ABI.
namespace VhsvModule {
inline constexpr std::uint32_t Feature = 128;
void SetBinding(const CspProfileV2::VhsvBinding* binding, std::uint32_t mainHwndRva) noexcept;
void Prepare(const wchar_t* ini, bool supported) noexcept;
bool Available() noexcept;
bool Requested() noexcept;
bool Active() noexcept;
const wchar_t* LastError() noexcept;
// True also permits a deferred activation while native color controls are not
// ready. Requested() is the persisted intent; Active() is the actual hook state.
bool SetEnabled(bool enabled) noexcept;
void CommitPreference(bool enabled) noexcept;
void OnNativeMenu() noexcept;
// Read-only query of CSP's live active drawing color (Main / Sub / Transparent).
// Works across all Profile v2 hosts even when V-HSV UI is disabled.
bool QueryActiveDrawingColor(std::uint8_t& outR, std::uint8_t& outG, std::uint8_t& outB, bool& outTransparent) noexcept;
void Shutdown() noexcept;
}
