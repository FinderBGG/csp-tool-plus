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
#define CSPPLUS_EXPORTS_CONTRACT_V2 2u

/* ============================================================================
 * 0. Initialization & Commit Status Contract V1 (R01 — Pure C11 / C++20 ABI)
 * ============================================================================ */

#define CSPPLUS_INIT_STATUS_ABI_V1  1u

typedef enum CspPlusInitPhase {
    CSPPLUS_INIT_PHASE_IDLE     = 0u,
    CSPPLUS_INIT_PHASE_PREPARED = 1u,
    CSPPLUS_INIT_PHASE_READY    = 2u,
    CSPPLUS_INIT_PHASE_DEGRADED = 3u,
    CSPPLUS_INIT_PHASE_FAILED   = 4u
} CspPlusInitPhase;

typedef enum CspPlusInitStatusFlags {
    CSPPLUS_INIT_FLAG_REQUIRED_OK      = 1u << 0,
    CSPPLUS_INIT_FLAG_HOOKS_COMMITTED  = 1u << 1,
    CSPPLUS_INIT_FLAG_HOOKS_SEALED     = 1u << 2,
    CSPPLUS_INIT_FLAG_COMPANION_COMMIT = 1u << 3,
    CSPPLUS_INIT_FLAG_POST_BATCH_OK    = 1u << 4,
    CSPPLUS_INIT_FLAG_ROLLBACK_BROKEN  = 1u << 5
} CspPlusInitStatusFlags;

typedef struct CspPlusInitStatusV1 {
    uint32_t structSize;        /* Caller MUST initialize to sizeof(CspPlusInitStatusV1) */
    uint32_t abiVersion;        /* Set to CSPPLUS_INIT_STATUS_ABI_V1 (1u) */
    uint32_t phase;             /* CspPlusInitPhase */
    uint32_t flags;             /* CspPlusInitStatusFlags bitmask */
    uint32_t requiredTotal;
    uint32_t requiredSucceeded;
    uint32_t optionalTotal;
    uint32_t optionalSucceeded;
    char     reason[64];        /* NUL-terminated ASCII reason code */
} CspPlusInitStatusV1;

#ifdef __cplusplus
static_assert(sizeof(CspPlusInitStatusV1) == 96, "CspPlusInitStatusV1 ABI size mismatch");
#endif

/* Canonical mandatory commit flag bitmask shared by Core, Loader, Filters, and BrushLab (R01 / S03). */
#define CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS \
    ((uint32_t)(CSPPLUS_INIT_FLAG_REQUIRED_OK | \
                CSPPLUS_INIT_FLAG_HOOKS_COMMITTED | \
                CSPPLUS_INIT_FLAG_HOOKS_SEALED | \
                CSPPLUS_INIT_FLAG_COMPANION_COMMIT | \
                CSPPLUS_INIT_FLAG_POST_BATCH_OK))

/* Consumer handshake policy modes for S03 status/ABI/phase verification. */
typedef enum CspPlusCoreResolvePolicy {
    /* Default for bridge/hook/preview/profile/ColorMix consumers: require committed READY or DEGRADED core. */
    CSPPLUS_CORE_REQUIRE_COMMITTED    = 0u,
    /* Explicit opt-in ONLY for calls permitted during PREPARED init phase (e.g. early diagnostic/registration). */
    CSPPLUS_CORE_ALLOW_PREPARED_OR_OK = 1u
} CspPlusCoreResolvePolicy;

static inline int CSPPlus_IsInitStatusAbiValid(const CspPlusInitStatusV1* st) {
    if (st == NULL) {
        return 0;
    }
    if (st->structSize != (uint32_t)sizeof(CspPlusInitStatusV1)) {
        return 0;
    }
    if (st->abiVersion != CSPPLUS_INIT_STATUS_ABI_V1) {
        return 0;
    }
    if (st->phase > (uint32_t)CSPPLUS_INIT_PHASE_FAILED) {
        return 0;
    }
    return 1;
}

static inline int CSPPlus_IsInitStatusCommittedUsable(const CspPlusInitStatusV1* st) {
    if (!CSPPlus_IsInitStatusAbiValid(st)) {
        return 0;
    }
    if (st->phase != (uint32_t)CSPPLUS_INIT_PHASE_READY &&
        st->phase != (uint32_t)CSPPLUS_INIT_PHASE_DEGRADED) {
        return 0;
    }
    if ((st->flags & CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS) != CSPPLUS_INIT_MANDATORY_COMMIT_FLAGS) {
        return 0;
    }
    if ((st->flags & (uint32_t)CSPPLUS_INIT_FLAG_ROLLBACK_BROKEN) != 0u) {
        return 0;
    }
    if (st->requiredTotal > 0u && st->requiredSucceeded < st->requiredTotal) {
        return 0;
    }
    if (st->phase == (uint32_t)CSPPLUS_INIT_PHASE_READY &&
        st->optionalTotal > st->optionalSucceeded) {
        return 0;
    }
    return 1;
}

static inline int CSPPlus_IsInitStatusSatisfyingPolicy(
    const CspPlusInitStatusV1* st,
    CspPlusCoreResolvePolicy policy)
{
    if (!CSPPlus_IsInitStatusAbiValid(st)) {
        return 0;
    }
    if ((st->flags & (uint32_t)CSPPLUS_INIT_FLAG_ROLLBACK_BROKEN) != 0u) {
        return 0;
    }
    if (CSPPlus_IsInitStatusCommittedUsable(st)) {
        return 1;
    }
    if (policy == CSPPLUS_CORE_ALLOW_PREPARED_OR_OK &&
        st->phase == (uint32_t)CSPPLUS_INIT_PHASE_PREPARED &&
        (st->flags & (uint32_t)CSPPLUS_INIT_FLAG_REQUIRED_OK) != 0u) {
        return 1;
    }
    return 0;
}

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
namespace ColorMixMath {
struct ColorMixBrushStateV2;
struct ColorMixBrushStateExtV3;
struct ColorMixDefocusStateV1;
}
typedef const CspProfileV2::HostProfileV2View* CspPlusHostProfileV2ViewPtr;
typedef ColorMixMath::ColorMixBrushStateV2*       CspPlusColorMixBrushStateV2Ptr;
typedef ColorMixMath::ColorMixBrushStateExtV3*    CspPlusColorMixBrushStateExtV3Ptr;
typedef ColorMixMath::ColorMixDefocusStateV1*     CspPlusColorMixDefocusStateV1Ptr;
#else
struct CspPlusOpaqueHostProfileV2View;
struct CspPlusOpaqueColorMixBrushStateV2;
struct CspPlusOpaqueColorMixBrushStateExtV3;
struct CspPlusOpaqueColorMixDefocusStateV1;
typedef const struct CspPlusOpaqueHostProfileV2View* CspPlusHostProfileV2ViewPtr;
typedef struct CspPlusOpaqueColorMixBrushStateV2*        CspPlusColorMixBrushStateV2Ptr;
typedef struct CspPlusOpaqueColorMixBrushStateExtV3*     CspPlusColorMixBrushStateExtV3Ptr;
typedef struct CspPlusOpaqueColorMixDefocusStateV1*      CspPlusColorMixDefocusStateV1Ptr;
#endif

/* ============================================================================
 * 3. Canonical Dynamic Lookup Symbol Names (for GetProcAddress)
 * ============================================================================ */

#define CSPPLUS_SYM_INITIALIZE                   "CSPPlus_Initialize"
#define CSPPLUS_SYM_ABORT_INITIALIZATION         "CSPPlus_AbortInitialization"
#define CSPPLUS_SYM_COMMIT_INITIALIZATION        "CSPPlus_CommitInitialization"
#define CSPPLUS_SYM_COMMIT_INITIALIZATION_V2     "CSPPlus_CommitInitializationV2"
#define CSPPLUS_SYM_GET_INIT_STATUS_V1           "CSPPlus_GetInitStatusV1"
#define CSPPLUS_SYM_GET_HOST_PROFILE_V2          "CSPPlus_GetHostProfileV2"
#define CSPPLUS_SYM_IS_STAGE_BLOCKED             "CSPPlus_IsStageBlockedBySafeMode"
#define CSPPLUS_SYM_NOTIFY_STAGE_ENTER           "CSPPlus_NotifyStageEnter"
#define CSPPLUS_SYM_MARK_STARTUP_HEALTHY         "CSPPlus_MarkStartupHealthy"
#define CSPPLUS_SYM_GET_BRUSH_BRIDGE_V1          "CSPPlus_GetBrushBridgeV1"
#define CSPPLUS_SYM_GET_BRUSH_BRIDGE_V1_LEGACY   "CSPMOD_GetBrushBridgeV1"
#define CSPPLUS_SYM_NOTIFY_SMOOTH_FILTER_LOADED  "CSPPlus_NotifySmoothFilterLoaded"
#define CSPPLUS_SYM_IS_FILTER_PREVIEW_ENABLED    "CSPPlus_IsFilterPreviewEnabled"
#define CSPPLUS_SYM_LOG_DIAGNOSTIC               "CSPPlus_LogDiagnostic"
#define CSPPLUS_SYM_GET_ACTIVE_COLOR_MIX_PAINT_MODE   "CSPPlus_GetActiveColorMixPaintMode"
#define CSPPLUS_SYM_QUERY_COLOR_MIX_BRUSH_STATE_V2    "CSPPlus_QueryColorMixBrushStateV2"
#define CSPPLUS_SYM_QUERY_COLOR_MIX_BRUSH_STATE_V3    "CSPPlus_QueryColorMixBrushStateV3"
#define CSPPLUS_SYM_QUERY_COLOR_MIX_DEFOCUS_STATE_V1  "CSPPlus_QueryColorMixDefocusStateV1"
#define CSPPLUS_SYM_SET_BRUSHLAB_GPU_ACTIVE      "CSPPlus_SetBrushLabGpuActive"
#define CSPPLUS_SYM_TRY_CPU_COLOR_MIX_STROKE_TO_LAYER "CSPPlus_TryCpuColorMixStrokeToLayer"
#define CSPPLUS_SYM_POST_APPLY_CPU_NORM_TRANS    "CSPPlus_PostApplyCpuNormTrans"
#define CSPPLUS_SYM_NOTIFY_COLOR_MIX_STROKE_END       "CSPPlus_NotifyColorMixStrokeEnd"

/* ============================================================================
 * 4. Function Pointer Typedefs (for zero-static-import dynamic resolution)
 * ============================================================================ */

typedef bool (*PFN_CSPPlus_Initialize)(void);
typedef void (*PFN_CSPPlus_AbortInitialization)(void);
typedef void (*PFN_CSPPlus_CommitInitialization)(void);
typedef bool (*PFN_CSPPlus_CommitInitializationV2)(CspPlusInitStatusV1* outStatus);
typedef bool (*PFN_CSPPlus_GetInitStatusV1)(CspPlusInitStatusV1* outStatus);

typedef CspPlusHostProfileV2ViewPtr (*PFN_CSPPlus_GetHostProfileV2)(void);
typedef bool (*PFN_CSPPlus_IsStageBlockedBySafeMode)(const char* stageName, uint32_t tier);
typedef void (*PFN_CSPPlus_NotifyStageEnter)(const char* stageName);
typedef void (*PFN_CSPPlus_MarkStartupHealthy)(void);

typedef bool (*PFN_CSPPlus_GetBrushBridgeV1)(CspModBrushBridgeV1* out);

typedef void (*PFN_CSPPlus_NotifySmoothFilterLoaded)(const char* filterName);
typedef int  (*PFN_CSPPlus_IsFilterPreviewEnabled)(void);
typedef void (*PFN_CSPPlus_LogDiagnostic)(const char* message);

typedef uint32_t (*PFN_CSPPlus_GetActiveColorMixPaintMode)(void);
typedef int32_t  (*PFN_CSPPlus_QueryColorMixBrushStateV2)(CspPlusColorMixBrushStateV2Ptr out);
typedef int32_t  (*PFN_CSPPlus_QueryColorMixBrushStateV3)(CspPlusColorMixBrushStateExtV3Ptr out);
typedef int32_t  (*PFN_CSPPlus_QueryColorMixDefocusStateV1)(CspPlusColorMixDefocusStateV1Ptr out);
typedef void     (*PFN_CSPPlus_SetBrushLabGpuActive)(int32_t active);
typedef int32_t  (*PFN_CSPPlus_TryCpuColorMixStrokeToLayer)(void* comp, const int32_t* rect);
typedef int32_t  (*PFN_CSPPlus_PostApplyCpuNormTrans)(void* comp, const int32_t* rect);
typedef void     (*PFN_CSPPlus_NotifyColorMixStrokeEnd)(void);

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
CSPPLUS_EXPORT bool CSPPlus_CommitInitializationV2(CspPlusInitStatusV1* outStatus);
CSPPLUS_EXPORT bool CSPPlus_GetInitStatusV1(CspPlusInitStatusV1* outStatus);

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
CSPPLUS_EXPORT uint32_t CSPPlus_GetActiveColorMixPaintMode(void);
CSPPLUS_EXPORT int32_t  CSPPlus_QueryColorMixBrushStateV2(CspPlusColorMixBrushStateV2Ptr out);
CSPPLUS_EXPORT int32_t  CSPPlus_QueryColorMixBrushStateV3(CspPlusColorMixBrushStateExtV3Ptr out);
CSPPLUS_EXPORT int32_t  CSPPlus_QueryColorMixDefocusStateV1(CspPlusColorMixDefocusStateV1Ptr out);
CSPPLUS_EXPORT void     CSPPlus_SetBrushLabGpuActive(int32_t active);
CSPPLUS_EXPORT int32_t  CSPPlus_TryCpuColorMixStrokeToLayer(void* comp, const int32_t* rect);
CSPPLUS_EXPORT int32_t  CSPPlus_PostApplyCpuNormTrans(void* comp, const int32_t* rect);
CSPPLUS_EXPORT void     CSPPlus_NotifyColorMixStrokeEnd(void);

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
