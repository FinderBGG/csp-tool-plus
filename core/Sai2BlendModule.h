#pragma once
/*
 * Sai2BlendModule.h — Channel B <-> Channel C boundary header inside
 * cspplus-clean/core/.
 *
 * Keeps Wave 2 standalone CSPPlusCore.dll decoupled from Channel C's
 * Sai2BlendModule.cpp / Sai2BlendMath.h (which live exclusively in Channel C's
 * write scope). In Wave 2, core/Sai2BlendStub.cpp provides safe disabled
 * defaults; in Wave 3, the Integrator links Channel C's real Sai2BlendModule.cpp
 * instead of Sai2BlendStub.cpp.
 */

#include <cstdint>

namespace CspProfileV2 {
struct Sai2BlendBinding;
}

namespace Sai2BlendMath {
struct Sai2BrushStateV2;
struct Sai2BrushStateExtV3;
struct Sai2DefocusStateV1;
}

namespace Sai2BlendModule {

inline constexpr uint32_t Feature = 32768u; // 1u << 15

void Prepare(const wchar_t* iniPath, bool hostSupported) noexcept;
bool InitializeHooks(unsigned char* hostBase, const CspProfileV2::Sai2BlendBinding* binding) noexcept;
void Shutdown() noexcept;

bool Available() noexcept;
bool Requested() noexcept;
bool Active() noexcept;
bool Supported() noexcept;
bool Enabled() noexcept;
bool SetEnabled(bool enabled) noexcept;
void CommitPreference(bool enabled) noexcept;

uint32_t GetActivePaintMode() noexcept;
bool     QueryBrushStateV2(Sai2BlendMath::Sai2BrushStateV2* out) noexcept;
bool     QueryBrushStateV3(Sai2BlendMath::Sai2BrushStateExtV3* out) noexcept;
bool     QueryDefocusStateV1(Sai2BlendMath::Sai2DefocusStateV1* out) noexcept;
void     SetBrushLabGpuActive(bool active) noexcept;
bool     PostApplyCpuNormTrans(void* comp, const int32_t* rect) noexcept;
void     NotifyStrokeEnd() noexcept;

} // namespace Sai2BlendModule
