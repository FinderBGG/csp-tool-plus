/*
 * Sai2BlendStub.cpp — Standalone Wave 2 link stub for Channel C's Sai2Blend
 *
 * Compiled ONLY for Wave 2 standalone Channel B builds of CSPPlusCore.dll
 * before Channel C's Sai2BlendModule.cpp is integrated in Wave 3.
 * Satisfies the 8 frozen CspPlusExports.h Sai2 C ABI exports and internal
 * Sai2BlendModule namespace with safe no-op defaults.
 */

#include "Sai2BlendModule.h"
#include "CspPlusExports.h"

namespace Sai2BlendModule {

void Prepare(const wchar_t*, bool) noexcept {}
bool InitializeHooks(unsigned char*, const CspProfileV2::Sai2BlendBinding*) noexcept { return false; }
void Shutdown() noexcept {}

bool Available() noexcept { return false; }
bool Requested() noexcept { return false; }
bool Active() noexcept { return false; }
bool Supported() noexcept { return false; }
bool Enabled() noexcept { return false; }
bool SetEnabled(bool enabled) noexcept { return !enabled; }
void CommitPreference(bool) noexcept {}

uint32_t GetActivePaintMode() noexcept { return 0u; }
bool QueryBrushStateV2(Sai2BlendMath::Sai2BrushStateV2*) noexcept { return false; }
bool QueryBrushStateV3(Sai2BlendMath::Sai2BrushStateExtV3*) noexcept { return false; }
bool QueryDefocusStateV1(Sai2BlendMath::Sai2DefocusStateV1*) noexcept { return false; }
void SetBrushLabGpuActive(bool) noexcept {}
bool PostApplyCpuNormTrans(void*, const int32_t*) noexcept { return false; }
void NotifyStrokeEnd() noexcept {}

} // namespace Sai2BlendModule

extern "C" {

CSPPLUS_EXPORT uint32_t CSPPlus_GetActiveSai2PaintMode(void) {
    return Sai2BlendModule::GetActivePaintMode();
}

CSPPLUS_EXPORT int32_t CSPPlus_QuerySai2BrushStateV2(CspPlusSai2BrushStateV2Ptr out) {
    return Sai2BlendModule::QueryBrushStateV2(out) ? 1 : 0;
}

CSPPLUS_EXPORT int32_t CSPPlus_QuerySai2BrushStateV3(CspPlusSai2BrushStateExtV3Ptr out) {
    return Sai2BlendModule::QueryBrushStateV3(out) ? 1 : 0;
}

CSPPLUS_EXPORT int32_t CSPPlus_QuerySai2DefocusStateV1(CspPlusSai2DefocusStateV1Ptr out) {
    return Sai2BlendModule::QueryDefocusStateV1(out) ? 1 : 0;
}

CSPPLUS_EXPORT void CSPPlus_SetBrushLabGpuActive(int32_t active) {
    Sai2BlendModule::SetBrushLabGpuActive(active != 0);
}

CSPPLUS_EXPORT int32_t CSPPlus_TryCpuSai2StrokeToLayer(void*, const int32_t*) {
    return 0;
}

CSPPLUS_EXPORT int32_t CSPPlus_PostApplyCpuNormTrans(void* comp, const int32_t* rect) {
    return Sai2BlendModule::PostApplyCpuNormTrans(comp, rect) ? 1 : 0;
}

CSPPLUS_EXPORT void CSPPlus_NotifySai2StrokeEnd(void) {
    Sai2BlendModule::NotifyStrokeEnd();
}

} // extern "C"
