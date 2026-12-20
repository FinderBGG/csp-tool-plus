/*
 * ColorMixStub.cpp — Standalone Wave 2 link stub for Channel C's ColorMix
 *
 * Compiled ONLY for Wave 2 standalone Channel B builds of CSPPlusCore.dll
 * before Channel C's ColorMixModule.cpp is integrated in Wave 3.
 * Satisfies the 8 frozen CspPlusExports.h ColorMix C ABI exports and internal
 * ColorMixModule namespace with safe no-op defaults.
 */

#include "ColorMixModule.h"
#include "CspPlusExports.h"

namespace ColorMixModule {

void Prepare(const wchar_t*, bool) noexcept {}
bool InitializeHooks(unsigned char*, const CspProfileV2::ColorMixBinding*) noexcept { return false; }
void Shutdown() noexcept {}

bool Available() noexcept { return false; }
bool Requested() noexcept { return false; }
bool Active() noexcept { return false; }
bool Supported() noexcept { return false; }
bool Enabled() noexcept { return false; }
bool SetEnabled(bool enabled) noexcept { return !enabled; }
void CommitPreference(bool) noexcept {}

uint32_t GetActivePaintMode() noexcept { return 0u; }
bool QueryBrushStateV2(ColorMixMath::ColorMixBrushStateV2*) noexcept { return false; }
bool QueryBrushStateV3(ColorMixMath::ColorMixBrushStateExtV3*) noexcept { return false; }
bool QueryDefocusStateV1(ColorMixMath::ColorMixDefocusStateV1*) noexcept { return false; }
void SetBrushLabGpuActive(bool) noexcept {}
bool PostApplyCpuNormTrans(void*, const int32_t*) noexcept { return false; }
void NotifyStrokeEnd() noexcept {}

} // namespace ColorMixModule

extern "C" {

CSPPLUS_EXPORT uint32_t CSPPlus_GetActiveColorMixPaintMode(void) {
    return ColorMixModule::GetActivePaintMode();
}

CSPPLUS_EXPORT int32_t CSPPlus_QueryColorMixBrushStateV2(CspPlusColorMixBrushStateV2Ptr out) {
    return ColorMixModule::QueryBrushStateV2(out) ? 1 : 0;
}

CSPPLUS_EXPORT int32_t CSPPlus_QueryColorMixBrushStateV3(CspPlusColorMixBrushStateExtV3Ptr out) {
    return ColorMixModule::QueryBrushStateV3(out) ? 1 : 0;
}

CSPPLUS_EXPORT int32_t CSPPlus_QueryColorMixDefocusStateV1(CspPlusColorMixDefocusStateV1Ptr out) {
    return ColorMixModule::QueryDefocusStateV1(out) ? 1 : 0;
}

CSPPLUS_EXPORT void CSPPlus_SetBrushLabGpuActive(int32_t active) {
    ColorMixModule::SetBrushLabGpuActive(active != 0);
}

CSPPLUS_EXPORT int32_t CSPPlus_TryCpuColorMixStrokeToLayer(void*, const int32_t*) {
    return 0;
}

CSPPLUS_EXPORT int32_t CSPPlus_PostApplyCpuNormTrans(void* comp, const int32_t* rect) {
    return ColorMixModule::PostApplyCpuNormTrans(comp, rect) ? 1 : 0;
}

CSPPLUS_EXPORT void CSPPlus_NotifyColorMixStrokeEnd(void) {
    ColorMixModule::NotifyStrokeEnd();
}

} // extern "C"
