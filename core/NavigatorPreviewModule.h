#pragma once
// channelB.navigatorPreview — Navigator-only Grayscale & Color Profile Preview
// with two vertically stacked toggle buttons on the leftmost edge of the
// Navigator palette's bottom command bar (URCanvasNavigatorToolBar).

#include "NavigatorPreviewMath.h"

namespace CspProfileV2 {
struct NavigatorPreviewBinding;
}

namespace NavigatorPreviewModule {

inline constexpr std::uint32_t Feature = 8192;

// Lifecycle & Profile v2 integration
void Prepare(const wchar_t* iniPath, bool hostSupported) noexcept;
bool InitializeHooks(unsigned char* hostBase, const CspProfileV2::NavigatorPreviewBinding* binding) noexcept;
void Shutdown() noexcept;

// Configuration & live state (compatible with WorkTimeSettings Page 0 toggle contract)
bool Available() noexcept;
bool Requested() noexcept;
bool Active() noexcept;
bool Supported() noexcept;
bool Enabled() noexcept;
NavigatorPreviewMath::Config GetConfig() noexcept;
bool SetEnabled(bool enabled) noexcept;
void CommitPreference(bool enabled) noexcept;
void SetGrayscalePreview(bool on) noexcept;
void SetColorProfilePreview(bool on) noexcept;
NavigatorPreviewMath::LiveRefreshFps GetLiveRefreshFps() noexcept;
void SetLiveRefreshFps(NavigatorPreviewMath::LiveRefreshFps mode) noexcept;
void ReloadFromIni() noexcept;
void SaveToIni(const NavigatorPreviewMath::Config& cfg) noexcept;
// SEH-safe read-only query of PWView::IsVisible (returns true when helper unavailable).
bool QueryViewVisible(void* view) noexcept;

} // namespace NavigatorPreviewModule
