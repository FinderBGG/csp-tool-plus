#pragma once
// Phase 23: Native Multi-Layer Liquify Accelerator (CSP 5.x & UDM 4.x, 0 hardcoded RVAs, 0 code patches).
// Architecture:
//   - Dynamic RTTI + .pdata + 1-instruction getter verification (Planeswalker::PWLiquify -> vtable[4]).
//   - Stage-1 (CPU): 64x64 L1 Cache Tiling + T0First pinned-tile fast path + runtime-detected AVX2 (YMM 8-wide)
//                    with automatic SSE4.1/scalar fallback, strictly 0-LSB EXACT(0) vs native CSP/UDM.
//   - Stage-2 (GPU): D3D11 Compute Shader VramLiquifyWarpBilinear (exact integer formula) for large multi-layer warps.
//   - Safe hot-toggle (SetEnabled) via MinHook with atomic in-flight drain.

#include <cstdint>
#include <cstdio>

namespace BrushLabLiquify {

struct ResolvedTargets {
    uintptr_t vtableRva = 0;
    uintptr_t vtableSlot4Rva = 0;
    uintptr_t warpNearestRva = 0;
    uintptr_t warpBilinearRva = 0;
    uintptr_t applyNearestRva = 0;
    uintptr_t setPosRva = 0;
    uintptr_t getFillAlphaRva = 0;
    bool layoutVerified = false;
};

struct Status {
    bool installed = false;
    bool enabled = false;
    bool avx2Supported = false;
    bool gpuReady = false;
    bool layoutVerified = false;
    uint32_t resolvedMask = 0; // bit0=WarpNearest, bit1=WarpBilinear, bit2=ApplyNearest
    uint64_t warpBilinearCalls = 0;
    uint64_t warpNearestCalls = 0;
    uint64_t applyNearestCalls = 0;
    uint64_t gpuWarpCalls = 0;
    uint64_t pixelsWarped = 0;
    uint64_t t0TileHits = 0;
    uint64_t t0TileMisses = 0;
    uint64_t fallbacks = 0;
};

// Dynamically resolve all PWLiquify targets and verify PWVOffscreenAccessor getter offsets (0 hardcoded RVAs).
ResolvedTargets ResolveTargets(uintptr_t hostBase) noexcept;

// Install hooks (idempotent; safe if targets not matched on an unsupported host).
bool Install(uintptr_t verifiedHostBase) noexcept;

// Runtime hot-toggle (Phase 26B): dynamically enables/disables Liquify hooks without restarting CSP.
bool SetEnabled(bool on) noexcept;
bool Enabled() noexcept;

// Shutdown / unhook cleanly on DLL unload.
void Shutdown() noexcept;

Status GetStatus() noexcept;
void Write(FILE* f) noexcept;

// Pure mathematical & kernel test entry points (strictly 0-LSB verified in T42-T44).
namespace TestApi {
ResolvedTargets ResolveFromPeBufferForTests(const uint8_t* imageBase, size_t imageSize) noexcept;

struct MockAccessor {
    uint8_t pad00[0x08]{};
    void* image = nullptr;       // +0x08
    int32_t mode = 0;            // +0x10
    int32_t begun = 0;           // +0x14 (1 = real PWVOffscreen TileImage accessor)
    uint8_t pad18[0x20]{};
    // +0x38 TileCache
    uint8_t cachePad[0x18]{};    // +0x38..+0x4f
    void* tileData = nullptr;    // +0x50 (cache + 0x18)
    uint8_t* alphaPtr = nullptr; // +0x58
    uint8_t* colorPtr = nullptr; // +0x60
    uint8_t pad68[0x08]{};       // +0x68..+0x6f
    int32_t tileL = 0;           // +0x70 (cache + 0x38)
    int32_t tileT = 0;           // +0x74 (cache + 0x3c)
    int32_t tileR = 0;           // +0x78 (cache + 0x40)
    int32_t tileB = 0;           // +0x7c (cache + 0x44)
    uint32_t formatFlags = 0x20; // +0x80
    uint8_t pad84[0x0c]{};       // +0x84..+0x8f
    int32_t colorPlaneOff = 0;   // +0x90 (cache + 0x58)
    int32_t colorStep = 4;       // +0x94 (cache + 0x5c)
    int32_t colorStride = 0;     // +0x98 (cache + 0x60)
    int32_t alphaStep = 1;       // +0x9c (cache + 0x64)
    int32_t alphaStride = 0;     // +0xa0 (cache + 0x68)
};

using SetPosFn = void(*)(void* acc, int32_t x, int32_t y);

void WarpBilinearCpuRefForTests(
    void* dstAcc, void* dispAcc, void* srcAcc, const int32_t rect[4],
    uint8_t fillAlpha, SetPosFn setPos) noexcept;

void WarpBilinearFastForTests(
    void* dstAcc, void* dispAcc, void* srcAcc, const int32_t rect[4],
    uint8_t fillAlpha, SetPosFn setPos, bool forceScalar = false) noexcept;

bool WarpBilinearGpuForTests(
    void* dstAcc, void* dispAcc, void* srcAcc, const int32_t rect[4],
    uint8_t fillAlpha, SetPosFn setPos) noexcept;

void WarpNearestCpuRefForTests(
    void* dstAcc, void* dispAcc, void* srcAcc, const int32_t rect[4],
    uint32_t fillAlpha, SetPosFn setPos) noexcept;

void WarpNearestFastForTests(
    void* dstAcc, void* dispAcc, void* srcAcc, const int32_t rect[4],
    uint32_t fillAlpha, SetPosFn setPos, bool forceScalar = false) noexcept;

bool ApplyNearestFastForTests(
    void* self, void* dstAcc, void* deltaAcc, void* prevAcc,
    void* maskAcc, const int32_t* rect, const int32_t* deltaRect,
    int32_t scaleDown, int32_t scaleUp, int32_t maskOffX, int32_t maskOffY,
    SetPosFn setPos) noexcept;

void ResetStatsForTests() noexcept;
} // namespace TestApi

} // namespace BrushLabLiquify
