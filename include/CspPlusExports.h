#pragma once
/*
 * CspPlusExports.h — Frozen Wave 0 External C ABI Contract for CSPPlusCore.dll
 *
 * Ownership: Integrator / Release Gate (read-only after Wave 0 freeze;
 *            any modification requires cross-channel broadcast & sync).
 *
 * Design rules:
 *  - Pure C11 / C++17+ compatible external C ABI declarations.
 *  - Consumers (CSP_BrushLab.dll, AA_CSPPlusLoader.dll, 31x SmoothFilter_*.dll)
 *    MUST resolve exports dynamically via GetModuleHandleW + GetProcAddress and
 *    maintain ZERO static PE imports against CSPPlusCore.dll.
 *    Accordingly, CSPPLUS_EXPORT only emits __declspec(dllexport) when
 *    CSPPLUS_CORE_EXPORTS is defined while compiling CSPPlusCore.dll itself.
 *  - Retired legacy exports (old cross-DLL UI/string/config functions, legacy
 *    plugin setup / easter-egg symbols, 1,213 SDL_* symbols, and 178 KERNEL32
 *    proxy forwarders) are permanently removed and prohibited by build gates.
 */

#include <stddef.h>
#include <stdint.h>
#ifndef __cplusplus
#include <stdbool.h>
#endif

#if defined(_WIN32) && defined(CSPPLUS_CORE_EXPORTS)
#define CSPPLUS_EXPORT __declspec(dllexport)
#else
#define CSPPLUS_EXPORT
#endif

#define CSPPLUS_CORE_DLL_NAME_A     "CSPPlusCore.dll"
#define CSPPLUS_CORE_DLL_NAME_W     L"CSPPlusCore.dll"
#define CSPPLUS_EXPORTS_CONTRACT_V1 1u

/* ============================================================================
 * 1. Brush Bridge V1 Binary-Compatible C ABI (unchanged x64 layout for BrushLab)
 * ============================================================================ */

#define CSPMOD_BRUSH_BRIDGE_ABI_V1  1u
#define CSPPLUS_BRUSH_BRIDGE_ABI_V1 1u

typedef enum CspModBrushBridgeSlot {
    CSPMOD_BRUSH_SLOT_ROW_TRY          = 0u,
    CSPMOD_BRUSH_SLOT_WORKER_TRY       = 1u,
    CSPMOD_BRUSH_SLOT_NATIVE_REFERENCE = 2u,
    CSPMOD_BRUSH_SLOT_REGION_TRY_ROW   = 3u,
    CSPMOD_BRUSH_SLOT_EVENT            = 4u,
    CSPMOD_BRUSH_SLOT_STAGE_ROW        = 5u,
    CSPMOD_BRUSH_SLOT_STAGE_BEFORE     = 6u,
    CSPMOD_BRUSH_SLOT_STAGE_INIT       = 7u,
    CSPMOD_BRUSH_SLOT_STAGE_EXIT       = 8u,
    CSPMOD_BRUSH_SLOT_COUNT            = 9u
} CspModBrushBridgeSlot;

typedef enum CspModBrushBridgeFlags {
    CSPMOD_BRUSH_FLAG_CORE_INITIALIZED    = 1u << 0,
    CSPMOD_BRUSH_FLAG_PERF_AVAILABLE      = 1u << 1,
    CSPMOD_BRUSH_FLAG_GPU_BATCH_AVAILABLE = 1u << 2,
    CSPMOD_BRUSH_FLAG_ROUTE_AVAILABLE     = 1u << 3
} CspModBrushBridgeFlags;

typedef struct CspModBrushPixelV1 {
    uint32_t alpha;
    uint32_t rgb;
} CspModBrushPixelV1;

typedef void     (*CspModRowSampleFn)(void* context, uint32_t* coverage, uint32_t* gray);
typedef unsigned (*CspModDefaultRowTryFn)(void* context, int32_t start, int32_t end, int32_t y, CspModRowSampleFn sample, void* stats);
typedef unsigned (*CspModRowTryHookFn)(CspModDefaultRowTryFn next, void* context, int32_t start, int32_t end, int32_t y, CspModRowSampleFn sample, void* stats);

typedef bool (*CspModDefaultWorkerTryFn)(void* worker, const void* job, void* outputPixelVector, unsigned budgetUs);
typedef bool (*CspModWorkerTryHookFn)(CspModDefaultWorkerTryFn next, void* worker, const void* job, void* outputPixelVector, unsigned budgetUs);

typedef void (*CspModDefaultNativeReferenceFn)(void* region, const void* job, void* outputPixelVector);
typedef void (*CspModNativeReferenceHookFn)(CspModDefaultNativeReferenceFn next, void* region, const void* job, void* outputPixelVector);

typedef bool (*CspModDefaultRegionTryRowFn)(void* region, void* context, int32_t first, int32_t last, int32_t y, CspModRowSampleFn sample);
typedef bool (*CspModRegionTryRowHookFn)(CspModDefaultRegionTryRowFn next, void* region, void* context, int32_t first, int32_t last, int32_t y, CspModRowSampleFn sample);

typedef uintptr_t (*CspModDefaultEventFn)(void* self, const void* raw);
typedef uintptr_t (*CspModEventHookFn)(CspModDefaultEventFn next, void* self, const void* raw, uintptr_t hostCaller);

typedef bool (*CspModDefaultStageRowFn)(void* context, int32_t first, int32_t last, int32_t y, CspModRowSampleFn sample);
typedef bool (*CspModStageRowHookFn)(CspModDefaultStageRowFn next, void* context, int32_t first, int32_t last, int32_t y, CspModRowSampleFn sample);

typedef void (*CspModDefaultStageBeforeFn)(void* context, int32_t first, int32_t last, int32_t y);
typedef void (*CspModStageBeforeHookFn)(CspModDefaultStageBeforeFn next, void* context, int32_t first, int32_t last, int32_t y);

typedef bool (*CspModDefaultStageInitFn)(void* region, void* context, const void* texture, const void* alphaOutput, const void* colorOutput);
typedef bool (*CspModStageInitHookFn)(CspModDefaultStageInitFn next, void* region, void* context, const void* texture, const void* alphaOutput, const void* colorOutput);

typedef void (*CspModDefaultStageExitFn)(void* regionHandle);
typedef void (*CspModStageExitHookFn)(CspModDefaultStageExitFn next, void* regionHandle);

typedef CspModBrushPixelV1 (*CspModScalarComputePixelFn)(const void* job, const void* row, size_t x, CspModBrushPixelV1 before);
typedef void* (*CspModGetPublishedWorkerFn)(void);
typedef void  (*CspModRegionFinishFn)(void* region, int flushReason);

typedef struct CspModBrushStageHooksV1 {
    uint32_t                structSize;
    uint32_t                reserved;
    CspModStageRowHookFn    onOwnedRow;
    CspModStageBeforeHookFn onBeforeRow;
    CspModStageInitHookFn   onSourceInit;
    CspModStageExitHookFn   onRegionExit;
} CspModBrushStageHooksV1;

typedef struct CspModBrushBridgeV1 {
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

    CspModDefaultRowTryFn      defaultRowTry;
    CspModDefaultWorkerTryFn   defaultWorkerTry;
    CspModScalarComputePixelFn scalarComputePixel;
    CspModGetPublishedWorkerFn getPublishedWorker;
    CspModRegionFinishFn       regionFinish;

    bool (*registerRowTryHook)(CspModRowTryHookFn hook);
    bool (*registerWorkerTryHook)(CspModWorkerTryHookFn hook);
    bool (*registerNativeReferenceHook)(CspModNativeReferenceHookFn hook);
    bool (*registerRegionTryRowHook)(CspModRegionTryRowHookFn hook);
    bool (*registerEventHook)(CspModEventHookFn hook);
    bool (*registerStageHooks)(const CspModBrushStageHooksV1* hooks);
    bool (*isHookOwned)(uint32_t slot, const void* expectedFn);
} CspModBrushBridgeV1;

typedef CspModBrushBridgeV1     CspPlusBrushBridgeV1;
typedef CspModBrushStageHooksV1 CspPlusBrushStageHooksV1;
typedef CspModBrushPixelV1      CspPlusBrushPixelV1;

#ifdef __cplusplus
static_assert(sizeof(CspModBrushPixelV1) == 8, "CspModBrushPixelV1 ABI size mismatch");
static_assert(sizeof(CspModBrushStageHooksV1) == 40, "CspModBrushStageHooksV1 ABI size mismatch");
static_assert(sizeof(CspModBrushBridgeV1) == 144, "CspModBrushBridgeV1 ABI size mismatch");
#endif

/* ============================================================================
 * 2. Forward Declarations for Read-Only Profile v2 & Mixed-Color ABI Structs
 * ============================================================================ */

#ifdef __cplusplus
namespace CspProfileV2 {
struct HostProfileV2View;
}
namespace Sai2BlendMath {
struct Sai2BrushStateV2;
struct Sai2BrushStateExtV3;
struct Sai2DefocusStateV1;
}
typedef const CspProfileV2::HostProfileV2View* CspPlusHostProfileV2ViewPtr;
typedef Sai2BlendMath::Sai2BrushStateV2*       CspPlusSai2BrushStateV2Ptr;
typedef Sai2BlendMath::Sai2BrushStateExtV3*    CspPlusSai2BrushStateExtV3Ptr;
typedef Sai2BlendMath::Sai2DefocusStateV1*     CspPlusSai2DefocusStateV1Ptr;
#else
struct CspPlusOpaqueHostProfileV2View;
struct CspPlusOpaqueSai2BrushStateV2;
struct CspPlusOpaqueSai2BrushStateExtV3;
struct CspPlusOpaqueSai2DefocusStateV1;
typedef const struct CspPlusOpaqueHostProfileV2View* CspPlusHostProfileV2ViewPtr;
typedef struct CspPlusOpaqueSai2BrushStateV2*        CspPlusSai2BrushStateV2Ptr;
typedef struct CspPlusOpaqueSai2BrushStateExtV3*     CspPlusSai2BrushStateExtV3Ptr;
typedef struct CspPlusOpaqueSai2DefocusStateV1*      CspPlusSai2DefocusStateV1Ptr;
#endif

/* ============================================================================
 * 3. Canonical Dynamic Lookup Symbol Names (for GetProcAddress)
 * ============================================================================ */

#define CSPPLUS_SYM_INITIALIZE                   "CSPPlus_Initialize"
#define CSPPLUS_SYM_ABORT_INITIALIZATION         "CSPPlus_AbortInitialization"
#define CSPPLUS_SYM_COMMIT_INITIALIZATION        "CSPPlus_CommitInitialization"
#define CSPPLUS_SYM_GET_HOST_PROFILE_V2          "CSPPlus_GetHostProfileV2"
#define CSPPLUS_SYM_IS_STAGE_BLOCKED             "CSPPlus_IsStageBlockedBySafeMode"
#define CSPPLUS_SYM_NOTIFY_STAGE_ENTER           "CSPPlus_NotifyStageEnter"
#define CSPPLUS_SYM_MARK_STARTUP_HEALTHY         "CSPPlus_MarkStartupHealthy"
#define CSPPLUS_SYM_GET_BRUSH_BRIDGE_V1          "CSPPlus_GetBrushBridgeV1"
#define CSPPLUS_SYM_GET_BRUSH_BRIDGE_V1_LEGACY   "CSPMOD_GetBrushBridgeV1"
#define CSPPLUS_SYM_NOTIFY_SMOOTH_FILTER_LOADED  "CSPPlus_NotifySmoothFilterLoaded"
#define CSPPLUS_SYM_IS_FILTER_PREVIEW_ENABLED    "CSPPlus_IsFilterPreviewEnabled"
#define CSPPLUS_SYM_LOG_DIAGNOSTIC               "CSPPlus_LogDiagnostic"
#define CSPPLUS_SYM_GET_ACTIVE_SAI2_PAINT_MODE   "CSPPlus_GetActiveSai2PaintMode"
#define CSPPLUS_SYM_QUERY_SAI2_BRUSH_STATE_V2    "CSPPlus_QuerySai2BrushStateV2"
#define CSPPLUS_SYM_QUERY_SAI2_BRUSH_STATE_V3    "CSPPlus_QuerySai2BrushStateV3"
#define CSPPLUS_SYM_QUERY_SAI2_DEFOCUS_STATE_V1  "CSPPlus_QuerySai2DefocusStateV1"
#define CSPPLUS_SYM_SET_BRUSHLAB_GPU_ACTIVE      "CSPPlus_SetBrushLabGpuActive"
#define CSPPLUS_SYM_TRY_CPU_SAI2_STROKE_TO_LAYER "CSPPlus_TryCpuSai2StrokeToLayer"
#define CSPPLUS_SYM_POST_APPLY_CPU_NORM_TRANS    "CSPPlus_PostApplyCpuNormTrans"
#define CSPPLUS_SYM_NOTIFY_SAI2_STROKE_END       "CSPPlus_NotifySai2StrokeEnd"

/* ============================================================================
 * 4. Function Pointer Typedefs (for zero-static-import dynamic resolution)
 * ============================================================================ */

typedef bool (*PFN_CSPPlus_Initialize)(void);
typedef void (*PFN_CSPPlus_AbortInitialization)(void);
typedef void (*PFN_CSPPlus_CommitInitialization)(void);

typedef CspPlusHostProfileV2ViewPtr (*PFN_CSPPlus_GetHostProfileV2)(void);
typedef bool (*PFN_CSPPlus_IsStageBlockedBySafeMode)(const char* stageName, uint32_t tier);
typedef void (*PFN_CSPPlus_NotifyStageEnter)(const char* stageName);
typedef void (*PFN_CSPPlus_MarkStartupHealthy)(void);

typedef bool (*PFN_CSPPlus_GetBrushBridgeV1)(CspModBrushBridgeV1* out);

typedef void (*PFN_CSPPlus_NotifySmoothFilterLoaded)(const char* filterName);
typedef int  (*PFN_CSPPlus_IsFilterPreviewEnabled)(void);
typedef void (*PFN_CSPPlus_LogDiagnostic)(const char* message);

typedef uint32_t (*PFN_CSPPlus_GetActiveSai2PaintMode)(void);
typedef int32_t  (*PFN_CSPPlus_QuerySai2BrushStateV2)(CspPlusSai2BrushStateV2Ptr out);
typedef int32_t  (*PFN_CSPPlus_QuerySai2BrushStateV3)(CspPlusSai2BrushStateExtV3Ptr out);
typedef int32_t  (*PFN_CSPPlus_QuerySai2DefocusStateV1)(CspPlusSai2DefocusStateV1Ptr out);
typedef void     (*PFN_CSPPlus_SetBrushLabGpuActive)(int32_t active);
typedef int32_t  (*PFN_CSPPlus_TryCpuSai2StrokeToLayer)(void* comp, const int32_t* rect);
typedef int32_t  (*PFN_CSPPlus_PostApplyCpuNormTrans)(void* comp, const int32_t* rect);
typedef void     (*PFN_CSPPlus_NotifySai2StrokeEnd)(void);

/* ============================================================================
 * 5. Frozen External C Export Declarations for CSPPlusCore.dll
 * ============================================================================ */

#ifdef __cplusplus
extern "C" {
#endif

/* --- Lifecycle (called by AA_CSPPlusLoader.dll during ModuleInitialize) --- */
CSPPLUS_EXPORT bool CSPPlus_Initialize(void);
CSPPLUS_EXPORT void CSPPlus_AbortInitialization(void);
CSPPLUS_EXPORT void CSPPlus_CommitInitialization(void);

/* --- Profile v2 & Crash-Guard SafeMode --- */
CSPPLUS_EXPORT CspPlusHostProfileV2ViewPtr CSPPlus_GetHostProfileV2(void);
CSPPLUS_EXPORT bool CSPPlus_IsStageBlockedBySafeMode(const char* stageName, uint32_t tier);
CSPPLUS_EXPORT void CSPPlus_NotifyStageEnter(const char* stageName);
CSPPLUS_EXPORT void CSPPlus_MarkStartupHealthy(void);

/* --- Brush Bridge V1 (plus transitional alias during Wave 1-2 migration) --- */
CSPPLUS_EXPORT bool CSPPlus_GetBrushBridgeV1(CspModBrushBridgeV1* out);
CSPPLUS_EXPORT bool CSPMOD_GetBrushBridgeV1(CspModBrushBridgeV1* out);

/* --- Filter Registration, Live Preview Query & Optional Diagnostic Sink --- */
CSPPLUS_EXPORT void CSPPlus_NotifySmoothFilterLoaded(const char* filterName);
CSPPLUS_EXPORT int  CSPPlus_IsFilterPreviewEnabled(void);
CSPPLUS_EXPORT void CSPPlus_LogDiagnostic(const char* message);

/* --- Mixed-Color / Brush State Enhancement Bridge (8 binary-stable exports) --- */
CSPPLUS_EXPORT uint32_t CSPPlus_GetActiveSai2PaintMode(void);
CSPPLUS_EXPORT int32_t  CSPPlus_QuerySai2BrushStateV2(CspPlusSai2BrushStateV2Ptr out);
CSPPLUS_EXPORT int32_t  CSPPlus_QuerySai2BrushStateV3(CspPlusSai2BrushStateExtV3Ptr out);
CSPPLUS_EXPORT int32_t  CSPPlus_QuerySai2DefocusStateV1(CspPlusSai2DefocusStateV1Ptr out);
CSPPLUS_EXPORT void     CSPPlus_SetBrushLabGpuActive(int32_t active);
CSPPLUS_EXPORT int32_t  CSPPlus_TryCpuSai2StrokeToLayer(void* comp, const int32_t* rect);
CSPPLUS_EXPORT int32_t  CSPPlus_PostApplyCpuNormTrans(void* comp, const int32_t* rect);
CSPPLUS_EXPORT void     CSPPlus_NotifySai2StrokeEnd(void);

#ifdef __cplusplus
} /* extern "C" */
#endif

/*
 * RETIRED / PROHIBITED EXPORTS (must NOT be exported by CSPPlusCore.dll):
 *  - Legacy cross-DLL UI, settings, command, and string-table exports
 *    (moved to in-process C++ interfaces in CspPlusCoreApi.h or retired).
 *  - Legacy plugin info entrypoint & legacy easter-egg entrypoint.
 *  - All 1,213 SDL_* symbols (SDL3 statically removed).
 *  - All 178 KERNEL32 proxy forwarders (no import-table redirection).
 */
