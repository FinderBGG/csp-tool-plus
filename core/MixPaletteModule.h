#pragma once
#include <cstdint>

// Companion-owned feature (CSP 5.1.5 Color Mixing Palette Unified Operations):
// When the stylus/cursor is inside a visible, unoccluded Color Mixing ("混色")
// palette, unified canvas commands (Undo, Redo, Clear, Fill, Zoom In/Out,
// Reset/Fit View) target the Color Mixing mini-canvas (URMixPaletteModel /
// URMixPaletteView) directly instead of the main document canvas.
// Toggle lives in 全局开关 -> 更好的.... Never pass this bit into the older
// Companion feature bit kept outside FeatureBits::AllCore.
namespace CspProfileV2 { struct MixPaletteBinding; }

namespace MixPaletteModule {
inline constexpr std::uint32_t Feature = 2048;

void Prepare(const wchar_t* ini, bool supported) noexcept;
bool InitializeHooks(void* base) noexcept;
bool InitializeHooks(void* base, const CspProfileV2::MixPaletteBinding* binding) noexcept;
bool Available() noexcept;
bool Requested() noexcept;
bool Active() noexcept;
bool SetEnabled(bool enabled) noexcept;
void CommitPreference(bool enabled) noexcept;

// Called by CspPlusMenu's existing central PWCommandRouter hooks (0x1a415c0 /
// 0x1a41770) to avoid duplicating command-router hooks.
bool TryHandleExecute(std::uint32_t commandAtomId) noexcept;
bool TryHandleDispatch(std::uint32_t commandAtomId, bool isQuery, bool* enabledOut) noexcept;

void Shutdown() noexcept;
} // namespace MixPaletteModule
