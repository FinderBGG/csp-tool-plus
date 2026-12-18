#pragma once
/*
 * ApplyEffectsBatch.h — Clean-Room Batch Effects Executor & Core Module Registration
 *
 * Applies an EFFECTS/后期 folder to all eligible layers beneath it inside a
 * single atomic native undo entry, displaying a pure Win32 progress overlay.
 */

namespace CspPlusEffectsBatch {

void Init() noexcept;
bool Available() noexcept;
void Enable() noexcept;
void Disable() noexcept;
bool IsEnabled() noexcept;

bool CanApplyEffects() noexcept;
void RunApplyEffects() noexcept;
void SetDetailedHistory(bool enabled) noexcept;
bool IsDetailedHistory() noexcept;

// Registers EffectsBatchProvider + FeatureBits::ApplyEffects with CspPlusModules.
void RegisterWithCore() noexcept;

} // namespace CspPlusEffectsBatch
