#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Shared C ABI between CSPPlusCore.dll (RTTI vtable hook layer) and
// SmoothFilter_NativePasses.dll (on-demand D3D11 compute engine).
// Zero hardcoded RVAs: all host offscreen accessor pointers are resolved
// dynamically via RTTI + instruction verification at runtime.

enum NativePassKind : uint32_t {
    NATIVE_PASS_UNKNOWN = 0,
    // Phase 1: Color Filter (9/9 presets) + Filter Gallery (15/19 cards)
    NATIVE_PASS_COLOR_FILTER           = 1,  // PWColorFilterPass
    NATIVE_PASS_GAUSSIAN_BLUR          = 2,  // PWGaussianBlurFilterPass
    NATIVE_PASS_LATERAL_BLUR           = 3,  // PWLateralBlurFilterPass (Motion Blur)
    NATIVE_PASS_RADIAL_BLUR            = 4,  // PWRadialBlurFilterPass
    NATIVE_PASS_LENS_BLUR              = 5,  // PWLensBlurFilterPass
    NATIVE_PASS_UNSHARP_MASK           = 6,  // PWUnsharpMaskFilterPass
    NATIVE_PASS_CHROMATIC_ABERRATION   = 7,  // PWChromaticAberrationFilterPass
    NATIVE_PASS_FILM_CAMERA_STYLE      = 8,  // PWFilmCameraStyleFilterPass (Retro Film)
    NATIVE_PASS_NOISE                  = 9,  // PWNoiseFilterPass
    NATIVE_PASS_FLOW_BASED_ABSTRACTION = 10, // PWFlowBasedAbstractionFilterPass (Artistic)
    // Phase 2: Remaining 5 built-in PWRasterFilterPass effects (19/19 Filter Gallery + Effects)
    NATIVE_PASS_DRAWING_EXTRACTION     = 11, // PWDrawingExtractionFilterPass
    NATIVE_PASS_CRYSTALIZE             = 12, // PWCrystalizeFilterPass
    NATIVE_PASS_DROP_SHADOW            = 13, // PWDropShadowFilterPass
    NATIVE_PASS_GLOW_EFFECT            = 14, // PWGlowEffectFilterPass
    NATIVE_PASS_INFLATE                = 15, // PWInflateFilterPass
};

struct NativeRect {
    int32_t left;
    int32_t top;
    int32_t right;
    int32_t bottom;
};

struct NativePoint {
    int32_t x;
    int32_t y;
};

// Dynamically resolved Planeswalker::PWVOffscreenAccessor & LUT host helpers.
struct NativeOffscreenHostApi {
    uint32_t structSize;
    uint32_t reserved;

    // void* Accessor_Ctor(void* accBuf, void* offscreen)
    void* (*accessorCtor)(void* accBuf, void* offscreen);
    // void Accessor_Dtor(void* accBuf)
    void  (*accessorDtor)(void* accBuf);
    // int Accessor_Lock(void* accBuf, int writeMode) // 0=read, 1=write
    int   (*accessorLock)(void* accBuf, int writeMode);
    // int Accessor_LockRect(void* accBuf, int writeMode, const NativeRect* rc)
    int   (*accessorLockRect)(void* accBuf, int writeMode, const NativeRect* rc);
    // int Accessor_MoveTo(void* accBuf, int x, int y)
    int   (*accessorMoveTo)(void* accBuf, int x, int y);
    // const uint8_t* Lut_GetTable(void* lutObj) -> 256-byte LUT
    const uint8_t* (*lutGetTable)(void* lutObj);
};

// Dynamically resolved RTTI vtable addresses of PWRasterColorFilter subclasses.
struct NativeColorFilterVtables {
    const void* vtIdentity;
    const void* vtLookupTable;
    const void* vtHsv;
    const void* vtSepia;
    const void* vtChromaticAdaptation;
};

// R03 / P04: Explicit 3-state failure & cancellation return codes for NativePasses_Execute.
// Callers MUST distinguish untouched/restored clean fallbacks from unrecoverable dirty aborts
// and stale-generation cancellations:
//  - SUCCESS (1): GPU completed & verified written.
//  - FALLBACK_UNTOUCHED (0) / FALLBACK_RESTORED (-1): safe to fall back to native CPU path.
//  - DIRTY_ABORT (-2) / CANCELLED_DIRTY (-4): undo restore failed — target is DIRTY!
//    Caller MUST NOT fall back to native CPU on the dirty target.
//  - CANCELLED (-3): superseded/cancelled epoch (untouched or fully restored); do NOT retry CPU.
enum NativePassExecResult : int32_t {
    NATIVE_PASS_RC_SUCCESS            =  1,
    NATIVE_PASS_RC_FALLBACK_UNTOUCHED =  0,
    NATIVE_PASS_RC_FALLBACK_RESTORED  = -1,
    NATIVE_PASS_RC_DIRTY_ABORT        = -2,
    NATIVE_PASS_RC_CANCELLED          = -3,
    NATIVE_PASS_RC_CANCELLED_DIRTY    = -4,
};

typedef int (*PFN_NativePassIsEpochCurrent)(void* userCtx, void* passObj, uint64_t prepareEpoch);

struct NativePassRequest {
    uint32_t structSize;
    uint32_t passKind; // NativePassKind
    void*    passObj;  // Planeswalker::PW*FilterPass*
    void*    progress; // Planeswalker::Progress*
    void*    ctx;      // Planeswalker::FilterCtx*
    const NativeOffscreenHostApi*   hostApi;
    const NativeColorFilterVtables* colorFilterVts;
    // Optional v2 fields (active when structSize >= sizeof(NativePassRequest)):
    uint64_t                     prepareEpoch;
    PFN_NativePassIsEpochCurrent isEpochCurrent;
    void*                        epochUserCtx;
};

// ---------------------------------------------------------------------------
// Standalone CPU-buffer test API (for unit/parity testing without CSP host)
// ---------------------------------------------------------------------------
enum NativeColorOpType : uint32_t {
    COLOR_OP_NONE  = 0,
    COLOR_OP_LUT   = 1,
    COLOR_OP_HSV   = 2,
    COLOR_OP_SEPIA = 3,
    COLOR_OP_CAT   = 4, // Chromatic Adaptation Transform 3x3 in XYZ
};

struct NativeColorOpDesc {
    uint32_t type;       // NativeColorOpType
    uint32_t flags;      // LUT: bit0 = grayFirst
    float    strength;   // LUT / Sepia: 0..1
    int32_t  iParams[3]; // HSV: hueShift (0..0x30000), satDelta (Q15), valDelta (Q15)
    float    mat[9];     // CAT: row-major 3x3 XYZ matrix
    uint8_t  lutR[256];
    uint8_t  lutG[256];
    uint8_t  lutB[256];
    uint8_t  lutGray[256];
};

// Telemetry & diagnostic snapshot for R03 / R05 / R09 / P03 / P04 verification
struct NativePassPerfStats {
    uint32_t structSize;
    uint32_t initState;             // 0=Uninitialized, 1=Available, 2=TransientFailure, 3=Unsupported
    uint32_t createThreadId;
    uint32_t lastExecThreadId;
    uint32_t crossThreadCallCount;
    uint32_t debugLayerActive;
    uint32_t deviceRemovedResets;
    uint32_t backoffSkips;
    uint32_t supersededAborts;
    uint32_t tiledExecutions;
    uint64_t totalExecCalls;
    uint64_t totalLockWaitUs;
    uint64_t totalGpuSubmitUs;
    uint64_t totalMapReadbackUs;
    uint64_t peakCpuScratchBytes;
    uint64_t peakVramPoolBytes;
    // Extended R03 / P03 / P04 telemetry (v2):
    uint64_t activeCpuScratchBytes;
    uint64_t totalCancelUs;
    uint32_t budgetRejections;
    uint32_t rollbackRestores;
    uint32_t dirtyAborts;
    uint32_t generationMapSize;
    // Extended R09 D3D11 debug layer diagnostics (v3):
    uint32_t debugCorruptionCount;
    uint32_t debugErrorCount;
    uint32_t debugWarningCount;
    uint32_t debugLiveObjectLeaks;
};

// Exported DLL entrypoints
typedef int  (*PFN_NativePasses_Execute)(const NativePassRequest* req);
typedef void (*PFN_NativePasses_Shutdown)(void);
typedef void (*PFN_NativePasses_NotifyPassReset)(void* passObj, uint64_t prepareEpoch);

#ifdef NATIVE_PASSES_EXPORTS
#define NATIVE_PASSES_API __declspec(dllexport)
#else
#define NATIVE_PASSES_API __declspec(dllimport)
#endif

NATIVE_PASSES_API int  NativePasses_Execute(const NativePassRequest* req);
NATIVE_PASSES_API void NativePasses_Shutdown(void);
NATIVE_PASSES_API void NativePasses_NotifyPassReset(void* passObj, uint64_t prepareEpoch);
NATIVE_PASSES_API int  NativePasses_GetPerfStats(NativePassPerfStats* outStats);
NATIVE_PASSES_API void NativePasses_ResetPerfStats(void);
NATIVE_PASSES_API int  NativePasses_EstimateMemoryBudget(
    int width, int height, int haloPx, int hasSel, uint32_t passKind,
    int isGray, int writeAlpha,
    uint64_t* outCpuBytes, uint64_t* outVramBytes, int* outTileCount);
NATIVE_PASSES_API size_t NativePasses_TestGetGenerationMapSize(void);

// Test-only controls for deterministic R05 (device failure/removed) and P03 (budget/tiling) verification
NATIVE_PASSES_API void NativePasses_TestSetMemoryBudgets(uint64_t maxCpuBytes, uint64_t maxVramBytes, int maxTileDim);
NATIVE_PASSES_API void NativePasses_TestInjectDeviceFault(int mode, uint64_t backoffMs);
NATIVE_PASSES_API void NativePasses_TestAdvanceClockMs(uint64_t deltaMs);
NATIVE_PASSES_API int  NativePasses_TestProbeDeviceInit(void);
NATIVE_PASSES_API int  NativePasses_TestGaussianBlurTiled(
    const uint8_t* srcRgba, uint8_t* dstRgba, const uint8_t* selMaskA,
    int width, int height, double radius, int alphaLocked, int* outTileCount);

// Direct RGBA8 test harnesses (pixels are tightly packed R,G,B,A bytes, straight alpha)
NATIVE_PASSES_API int NativePasses_TestColorFilter(
    const uint8_t* srcRgba, uint8_t* dstRgba, const uint8_t* selMaskA,
    int width, int height, const NativeColorOpDesc* ops, int opCount);

NATIVE_PASSES_API int NativePasses_TestGaussianBlur(
    const uint8_t* srcRgba, uint8_t* dstRgba, const uint8_t* selMaskA,
    int width, int height, double radius, int alphaLocked);

NATIVE_PASSES_API int NativePasses_TestUnsharpMask(
    const uint8_t* srcRgba, uint8_t* dstRgba, const uint8_t* selMaskA,
    int width, int height, int radius, int strength, int threshold, int alphaLocked);

NATIVE_PASSES_API int NativePasses_TestMotionBlur(
    const uint8_t* srcRgba, uint8_t* dstRgba, const uint8_t* selMaskA,
    int width, int height, double distance, int angleDeg, int dirMode, int algoMode, int alphaLocked);

NATIVE_PASSES_API int NativePasses_TestRadialBlur(
    const uint8_t* srcRgba, uint8_t* dstRgba, const uint8_t* selMaskA,
    int width, int height, double amount, int centerX, int centerY, int dirMode, int algoMode, int alphaLocked);

NATIVE_PASSES_API int NativePasses_TestLensBlur(
    const uint8_t* srcRgba, uint8_t* dstRgba, const uint8_t* selMaskA,
    int width, int height, double radius, int sides, double gamma, double bladeAngle, int edgeMode, int alphaLocked);

NATIVE_PASSES_API int NativePasses_TestChromaticAberration(
    const uint8_t* srcRgba, uint8_t* dstRgba, const uint8_t* selMaskA,
    int width, int height, int mode, double intensity, double angleTurns, int centerX, int centerY, int alphaLocked);

NATIVE_PASSES_API int NativePasses_TestFilmCameraStyle(
    const uint8_t* srcRgba, uint8_t* dstRgba, const uint8_t* selMaskA,
    int width, int height, int mode, double intensity, double sepiaTone,
    double chromAbIntensity, double noiseAmount, int centerX, int centerY, uint32_t seed, int alphaLocked);

NATIVE_PASSES_API int NativePasses_TestNoise(
    const uint8_t* srcRgba, uint8_t* dstRgba, const uint8_t* selMaskA,
    int width, int height, int colorMode, float strength, uint32_t seed, int alphaLocked);

NATIVE_PASSES_API int NativePasses_TestFlowBasedAbstraction(
    const uint8_t* srcRgba, uint8_t* dstRgba, const uint8_t* selMaskA,
    int width, int height, int processMode, const int32_t params9[9], int alphaLocked);

// Phase-2 standalone test harnesses
NATIVE_PASSES_API int NativePasses_TestDrawingExtraction(
    const uint8_t* srcRgba, uint8_t* dstRgba, const uint8_t* selMaskA,
    int width, int height, int radius, int alphaLocked);

NATIVE_PASSES_API int NativePasses_TestCrystalize(
    const uint8_t* srcRgba, uint8_t* dstRgba, const uint8_t* selMaskA,
    int width, int height, double cellSize, int randomness, int seedX, int seedY, int alphaLocked);

NATIVE_PASSES_API int NativePasses_TestDropShadow(
    const uint8_t* srcRgba, uint8_t* dstRgba, const uint8_t* selMaskA,
    int width, int height, double blurRadius, double angleDeg, double distance,
    uint8_t shadowR, uint8_t shadowG, uint8_t shadowB, double opacityPct, int alphaLocked);

NATIVE_PASSES_API int NativePasses_TestGlowEffect(
    const uint8_t* srcRgba, uint8_t* dstRgba, const uint8_t* selMaskA,
    int width, int height, int blurRadius, int brightness, int intensity, int alphaLocked);

NATIVE_PASSES_API int NativePasses_TestInflate(
    const uint8_t* srcRgba, uint8_t* dstRgba, const uint8_t* selMaskA,
    int width, int height, double radius, double heightScale, double ambient,
    double lightIntensity, double specularStrength, const double lightDir3[3], int alphaLocked);

#ifdef __cplusplus
}
#endif
