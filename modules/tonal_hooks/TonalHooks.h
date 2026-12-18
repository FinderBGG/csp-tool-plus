#pragma once
/*
 * TonalHooks.h — Clean-Room Live-Preview Hooks for HSV, Color Balance & Tone Curve
 *
 * Resolves all host addresses strictly through CspPlusAddresses (HostProfileV2)
 * with runtime opcode guards, hot-toggle rollback, and zero unguarded RVAs.
 * Integrates with WorkTimeSettings kTonalSmoothUnifiedMask via FeatureBits.
 */

namespace TonalHooks
{

namespace Hsv
{
bool Initialize() noexcept;
void Shutdown() noexcept;
bool Available() noexcept;
bool Active() noexcept;
bool SetEnabled(bool enabled) noexcept;
bool RegisterModule() noexcept;
} // namespace Hsv

namespace ColorBalance
{
bool Initialize() noexcept;
void Shutdown() noexcept;
bool Available() noexcept;
bool Active() noexcept;
bool SetEnabled(bool enabled) noexcept;
bool RegisterModule() noexcept;
} // namespace ColorBalance

namespace ToneCurve
{
bool Initialize() noexcept;
void Shutdown() noexcept;
bool Available() noexcept;
bool Active() noexcept;
bool SetEnabled(bool enabled) noexcept;
bool RegisterModule() noexcept;
} // namespace ToneCurve

// Register all 3 tonal preview modules with CspPlusModules.
bool RegisterAll() noexcept;

} // namespace TonalHooks
