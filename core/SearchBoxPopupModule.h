#pragma once
// channelB.searchBoxPopup — Narrow Search Box Floating Input Popup
// Clicking anywhere on narrow CSP search boxes (Quick Access, Layer Search,
// Material Search, Font Filter, etc.) opens an expanded NativeSkin-themed
// floating input box with full Chinese IME support and real-time live filtering.

#include "SearchBoxPopupMath.h"

namespace CspProfileV2 {
struct SearchBoxPopupBinding;
}

namespace SearchBoxPopupModule {

inline constexpr std::uint32_t Feature = 16384;

// Lifecycle & Profile v2 integration
void Prepare(const wchar_t* iniPath, bool hostSupported) noexcept;
bool InitializeHooks(unsigned char* hostBase, const CspProfileV2::SearchBoxPopupBinding* binding) noexcept;
void Shutdown() noexcept;

// Configuration & live state (compatible with WorkTimeSettings Page 0 toggle contract)
bool Available() noexcept;
bool Requested() noexcept;
bool Active() noexcept;
bool Supported() noexcept;
bool Enabled() noexcept;
SearchBoxPopupMath::Config GetConfig() noexcept;
bool SetEnabled(bool enabled) noexcept;
void CommitPreference(bool enabled) noexcept;
void SetConfig(const SearchBoxPopupMath::Config& cfg) noexcept;
void ReloadFromIni() noexcept;
void SaveToIni(const SearchBoxPopupMath::Config& cfg) noexcept;

} // namespace SearchBoxPopupModule
