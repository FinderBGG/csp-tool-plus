#pragma once
/*
 * ColorMixModule.h — Channel B <-> Channel C boundary header inside
 * cspplus-clean/core/.
 *
 * Keeps Wave 2 standalone CSPPlusCore.dll decoupled from Channel C's
 * ColorMixModule.cpp / ColorMixMath.h (which live exclusively in Channel C's
 * write scope). In Wave 2, core/ColorMixStub.cpp provides safe disabled
 * defaults; in Wave 3, the Integrator links Channel C's real ColorMixModule.cpp
 * instead of ColorMixStub.cpp.
 */

#include <cstdint>

namespace CspProfileV2 {
struct ColorMixBinding;
}

namespace ColorMixMath {
struct ColorMixBrushStateV2;
struct ColorMixBrushStateExtV3;
struct ColorMixDefocusStateV1;
}

namespace ColorMixModule {

inline constexpr uint32_t Feature = 32768u; // 1u << 15

void Prepare(const wchar_t* iniPath, bool hostSupported) noexcept;
bool InitializeHooks(unsigned char* hostBase, const CspProfileV2::ColorMixBinding* binding) noexcept;
void Shutdown() noexcept;

bool Available() noexcept;
bool Requested() noexcept;
bool Active() noexcept;
bool Supported() noexcept;
bool Enabled() noexcept;
bool SetEnabled(bool enabled) noexcept;
void CommitPreference(bool enabled) noexcept;

uint32_t GetActivePaintMode() noexcept;
bool     QueryBrushStateV2(ColorMixMath::ColorMixBrushStateV2* out) noexcept;
bool     QueryBrushStateV3(ColorMixMath::ColorMixBrushStateExtV3* out) noexcept;
bool     QueryDefocusStateV1(ColorMixMath::ColorMixDefocusStateV1* out) noexcept;
void     SetBrushLabGpuActive(bool active) noexcept;
bool     PostApplyCpuNormTrans(void* comp, const int32_t* rect) noexcept;
void     NotifyStrokeEnd() noexcept;

} // namespace ColorMixModule
