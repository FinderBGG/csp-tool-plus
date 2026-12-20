#pragma once
#include <cstddef>
#include <cstdint>
#include <CspPlusExports.h>

// Versioned C ABI bridge between CSPPlusCore.dll and independent CSP_BrushLab.dll.
// Canonical ABI types (CspModBrushBridgeV1, CspModBrushPixelV1, CspModBrushStageHooksV1,
// CspModBrushBridgeSlot, CspModBrushBridgeFlags, and callback typedefs) come directly
// from frozen Wave 0 include\CspPlusExports.h.

using CspModGetBrushBridgeV1Fn = PFN_CSPPlus_GetBrushBridgeV1;

inline constexpr uint32_t CspModBrushBridgeCrtFlags() noexcept {
    uint32_t f = 0;
#ifdef _MT
    f |= 1u;
#endif
#ifdef _DLL
    f |= 2u;
#endif
#if !defined(_DEBUG) && (!defined(_ITERATOR_DEBUG_LEVEL) || _ITERATOR_DEBUG_LEVEL == 0)
    f |= 4u;
#endif
    return f;
}

inline constexpr uint32_t CspModBrushBridgeMsvcMajor() noexcept {
#ifdef _MSC_VER
    return static_cast<uint32_t>(_MSC_VER / 100);
#else
    return 0u;
#endif
}

inline bool CspModBrushBridgeValidateHeader(
    const CspModBrushBridgeV1& b,
    uint32_t expectedRegionSize,
    uint32_t expectedJobSize,
    uint32_t expectedRowSize,
    uint32_t expectedPixelSize,
    uint32_t expectedRowStatsSize,
    uint32_t expectedOffsetAcceptedRows,
    uint32_t expectedOffsetRefusalReasons) noexcept {
    return b.structSize == sizeof(CspModBrushBridgeV1)
        && b.abiVersion == CSPMOD_BRUSH_BRIDGE_ABI_V1
        && b.msvcMajor == CspModBrushBridgeMsvcMajor()
        && b.crtFlags == CspModBrushBridgeCrtFlags()
        && b.crtFlags == 7u
        && b.sizeofRegion == expectedRegionSize
        && b.sizeofJob == expectedJobSize
        && b.sizeofRow == expectedRowSize
        && b.sizeofPixel == expectedPixelSize
        && b.sizeofRowStats == expectedRowStatsSize
        && b.offsetRegionAcceptedRows == expectedOffsetAcceptedRows
        && b.offsetRegionRefusalReasons == expectedOffsetRefusalReasons
        && b.defaultRowTry != nullptr
        && b.defaultWorkerTry != nullptr
        && b.scalarComputePixel != nullptr
        && b.getPublishedWorker != nullptr
        && b.regionFinish != nullptr
        && b.registerRowTryHook != nullptr
        && b.registerWorkerTryHook != nullptr
        && b.registerNativeReferenceHook != nullptr
        && b.registerRegionTryRowHook != nullptr
        && b.registerEventHook != nullptr
        && b.registerStageHooks != nullptr
        && b.isHookOwned != nullptr;
}
