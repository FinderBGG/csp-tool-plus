#pragma once
#include <cstddef>
#include <cstdint>

// Versioned C ABI bridge between CSPMOD.dll and independent CSP_BrushLab.dll.
// Both modules share the exact release shared-CRT (/MD, _ITERATOR_DEBUG_LEVEL=0)
// x64 layout verified at handshake time; no hardcoded CSPMOD SHA-256 or RVAs.

inline constexpr uint32_t CSPMOD_BRUSH_BRIDGE_ABI_V1 = 1u;

enum CspModBrushBridgeSlot : uint32_t {
    CSPMOD_BRUSH_SLOT_ROW_TRY = 0,
    CSPMOD_BRUSH_SLOT_WORKER_TRY = 1,
    CSPMOD_BRUSH_SLOT_NATIVE_REFERENCE = 2,
    CSPMOD_BRUSH_SLOT_REGION_TRY_ROW = 3,
    CSPMOD_BRUSH_SLOT_EVENT = 4,
    CSPMOD_BRUSH_SLOT_STAGE_ROW = 5,
    CSPMOD_BRUSH_SLOT_STAGE_BEFORE = 6,
    CSPMOD_BRUSH_SLOT_STAGE_INIT = 7,
    CSPMOD_BRUSH_SLOT_STAGE_EXIT = 8,
    CSPMOD_BRUSH_SLOT_COUNT = 9
};

enum CspModBrushBridgeFlags : uint32_t {
    CSPMOD_BRUSH_FLAG_CORE_INITIALIZED = 1u << 0,
    CSPMOD_BRUSH_FLAG_PERF_AVAILABLE = 1u << 1,
    CSPMOD_BRUSH_FLAG_GPU_BATCH_AVAILABLE = 1u << 2,
    CSPMOD_BRUSH_FLAG_ROUTE_AVAILABLE = 1u << 3
};

struct CspModBrushPixelV1 {
    uint32_t alpha;
    uint32_t rgb;
};
static_assert(sizeof(CspModBrushPixelV1) == 8, "CspModBrushPixelV1 must be 8 bytes");

using CspModRowSampleFn = void(*)(void* context, uint32_t* coverage, uint32_t* gray);
using CspModDefaultRowTryFn = unsigned(*)(void* context, int32_t start, int32_t end, int32_t y, CspModRowSampleFn sample, void* stats);
using CspModRowTryHookFn = unsigned(*)(CspModDefaultRowTryFn next, void* context, int32_t start, int32_t end, int32_t y, CspModRowSampleFn sample, void* stats);

using CspModDefaultWorkerTryFn = bool(*)(void* worker, const void* job, void* outputPixelVector, unsigned budgetUs);
using CspModWorkerTryHookFn = bool(*)(CspModDefaultWorkerTryFn next, void* worker, const void* job, void* outputPixelVector, unsigned budgetUs);

using CspModDefaultNativeReferenceFn = void(*)(void* region, const void* job, void* outputPixelVector);
using CspModNativeReferenceHookFn = void(*)(CspModDefaultNativeReferenceFn next, void* region, const void* job, void* outputPixelVector);

using CspModDefaultRegionTryRowFn = bool(*)(void* region, void* context, int32_t first, int32_t last, int32_t y, CspModRowSampleFn sample);
using CspModRegionTryRowHookFn = bool(*)(CspModDefaultRegionTryRowFn next, void* region, void* context, int32_t first, int32_t last, int32_t y, CspModRowSampleFn sample);

using CspModDefaultEventFn = uintptr_t(*)(void* self, const void* raw);
using CspModEventHookFn = uintptr_t(*)(CspModDefaultEventFn next, void* self, const void* raw, uintptr_t hostCaller);

using CspModDefaultStageRowFn = bool(*)(void* context, int32_t first, int32_t last, int32_t y, CspModRowSampleFn sample);
using CspModStageRowHookFn = bool(*)(CspModDefaultStageRowFn next, void* context, int32_t first, int32_t last, int32_t y, CspModRowSampleFn sample);

using CspModDefaultStageBeforeFn = void(*)(void* context, int32_t first, int32_t last, int32_t y);
using CspModStageBeforeHookFn = void(*)(CspModDefaultStageBeforeFn next, void* context, int32_t first, int32_t last, int32_t y);

using CspModDefaultStageInitFn = bool(*)(void* region, void* context, const void* texture, const void* alphaOutput, const void* colorOutput);
using CspModStageInitHookFn = bool(*)(CspModDefaultStageInitFn next, void* region, void* context, const void* texture, const void* alphaOutput, const void* colorOutput);

using CspModDefaultStageExitFn = void(*)(void* regionHandle);
using CspModStageExitHookFn = void(*)(CspModDefaultStageExitFn next, void* regionHandle);

using CspModScalarComputePixelFn = CspModBrushPixelV1(*)(const void* job, const void* row, size_t x, CspModBrushPixelV1 before) noexcept;
using CspModGetPublishedWorkerFn = void*(*)() noexcept;
using CspModRegionFinishFn = void(*)(void* region, int flushReason) noexcept;

struct CspModBrushStageHooksV1 {
    uint32_t structSize;
    uint32_t reserved;
    CspModStageRowHookFn onOwnedRow;
    CspModStageBeforeHookFn onBeforeRow;
    CspModStageInitHookFn onSourceInit;
    CspModStageExitHookFn onRegionExit;
};

struct CspModBrushBridgeV1 {
    uint32_t structSize;
    uint32_t abiVersion;
    uint32_t msvcMajor;
    uint32_t crtFlags;
    uint32_t sizeofRegion;
    uint32_t sizeofJob;
    uint32_t sizeofRow;
    uint32_t sizeofPixel;
    uint32_t sizeofRowStats;
    uint32_t offsetRegionAcceptedRows;
    uint32_t offsetRegionRefusalReasons;
    uint32_t flags;

    CspModDefaultRowTryFn defaultRowTry;
    CspModDefaultWorkerTryFn defaultWorkerTry;
    CspModScalarComputePixelFn scalarComputePixel;
    CspModGetPublishedWorkerFn getPublishedWorker;
    CspModRegionFinishFn regionFinish;

    bool (*registerRowTryHook)(CspModRowTryHookFn hook) noexcept;
    bool (*registerWorkerTryHook)(CspModWorkerTryHookFn hook) noexcept;
    bool (*registerNativeReferenceHook)(CspModNativeReferenceHookFn hook) noexcept;
    bool (*registerRegionTryRowHook)(CspModRegionTryRowHookFn hook) noexcept;
    bool (*registerEventHook)(CspModEventHookFn hook) noexcept;
    bool (*registerStageHooks)(const CspModBrushStageHooksV1* hooks) noexcept;
    bool (*isHookOwned)(uint32_t slot, const void* expectedFn) noexcept;
};

using CspModGetBrushBridgeV1Fn = bool(*)(CspModBrushBridgeV1* out) noexcept;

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
