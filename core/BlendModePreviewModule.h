#pragma once
#include <cstdint>

// Companion-owned feature (CSP < 5.2.0 Non-Destructive Layer Blend-Mode Hover Preview):
// Mirrors CSP 5.2.0's native URLayerCompositeModePopupButton live canvas preview on
// lower CSP versions (e.g., 5.1.5.0) using a thread-safe compositor side-table that
// NEVER mutates Layer::compositeMode (+0x1a4) — guaranteeing zero Undo pollution,
// zero Auto-Recovery/Save contamination, and native CSP compositor visual fidelity
// (including multi-select and folder "Through" mode render-tree rebuilds).
// Automatically disabled on CSP 5.2.0+ where CSP provides native hover preview.
// Toggle lives in 全局开关 -> 视觉优化. Kept in Channel B bit space.
namespace CspProfileV2 { struct BlendModePreviewBinding; }

namespace BlendModePreviewModule {
inline constexpr std::uint32_t Feature = 4096;

void Prepare(const wchar_t* ini, bool supported) noexcept;
bool InitializeHooks(void* base) noexcept;
bool InitializeHooks(void* base, const CspProfileV2::BlendModePreviewBinding* binding) noexcept;
bool Available() noexcept;
bool Requested() noexcept;
bool Active() noexcept;
bool SetEnabled(bool enabled) noexcept;
void CommitPreference(bool enabled) noexcept;
void Shutdown() noexcept;
} // namespace BlendModePreviewModule
