#pragma once
#include <cstdint>
#include "BrushSizeHudMath.h"

// Companion-owned feature (SAI2-Inspired Brush-Size Modifier Floating HUD):
// Shows a lightweight non-activating floating parameter HUD at a fixed offset to
// the upper-right of the cursor whenever CSP enters "更改画笔尺寸"
// (PWBrushSizeChange, default Ctrl+Alt or any custom Modifier Key setting).
// Dragging outside the HUD resizes the brush normally with live size readout;
// moving into the HUD lets the user adjust high-frequency brush parameters
// (Opacity, Brush Size, Flow/Density, Hardness, Stabilization, Anti-Alias, etc.)
// directly through CSP's native SubTool property system without stealing focus
// or polluting Undo history.
// Dedicated settings tab ("画笔浮窗") lives inside CSP+ Tool Settings.
namespace CspProfileV2 { struct BrushSizeHudBinding; }

namespace BrushSizeHudModule {

void Prepare(const wchar_t* ini, bool supported) noexcept;
bool InitializeHooks(void* base, const CspProfileV2::BrushSizeHudBinding* binding) noexcept;
bool Available() noexcept;
bool ToggleFromShortcut() noexcept;
BrushSizeHudMath::Config GetConfig() noexcept;
bool SetConfig(const BrushSizeHudMath::Config& cfg, bool persistToIni = false) noexcept;
bool SaveConfigToIni(const BrushSizeHudMath::Config& cfg) noexcept;
void Shutdown() noexcept;

} // namespace BrushSizeHudModule
