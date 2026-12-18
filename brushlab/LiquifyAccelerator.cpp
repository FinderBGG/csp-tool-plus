#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "LiquifyAccelerator.h"
#include "VramHostEngine.h"

#include <MinHook.h>
#include <windows.h>
#include <intrin.h>
#include <immintrin.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <vector>

namespace BrushLabLiquify {
namespace {

// Verified PWVOffscreenAccessor offsets (dynamically checked at Install() against 1-instruction getters!)
constexpr size_t kAccOffImage        = 0x08u;
constexpr size_t kAccOffTileBase     = 0x50u;
constexpr size_t kAccOffAlphaPtr     = 0x58u;
constexpr size_t kAccOffColorPtr     = 0x60u;
constexpr size_t kAccOffTileL        = 0x70u;
constexpr size_t kAccOffTileT        = 0x74u;
constexpr size_t kAccOffTileR        = 0x78u;
constexpr size_t kAccOffTileB        = 0x7cu;
constexpr size_t kAccOffFlags        = 0x80u;
constexpr size_t kAccOffColorPlane   = 0x90u;
constexpr size_t kAccOffColorStep    = 0x94u;
constexpr size_t kAccOffColorStride  = 0x98u;
constexpr size_t kAccOffAlphaStep    = 0x9cu;
constexpr size_t kAccOffAlphaStride  = 0xa0u;

using SetPosFn       = void(*)(void* acc, int32_t x, int32_t y);
using GetFillAlphaFn = uint32_t(*)(void* image);
using LiqWarpFn      = void(*)(void* dstAcc, void* dispAcc, void* srcAcc, const int32_t* rect);
using LiqApplyFn     = void(*)(void* self, void* dstAcc, void* deltaAcc, void* prevAcc,
                               void* maskAcc, const int32_t* rect, const int32_t* deltaRect,
                               int32_t scaleDown, int32_t scaleUp, int32_t maskOffX, int32_t maskOffY);

struct LiquifyState {
    std::mutex mutex;
    bool installed = false;
    std::atomic<bool> enabled{false};
    std::atomic<uint32_t> inFlight{0};
    bool avx2Supported = false;
    bool layoutVerified = false;
    uint32_t resolvedMask = 0;

    void* targetWarpNearest = nullptr;
    void* targetWarpBilinear = nullptr;
    void* targetApplyNearest = nullptr;

    LiqWarpFn origWarpNearest = nullptr;
    LiqWarpFn origWarpBilinear = nullptr;
    LiqApplyFn origApplyNearest = nullptr;
    SetPosFn setPos = nullptr;
    GetFillAlphaFn getFillAlpha = nullptr;

    std::atomic<uint64_t> warpBilinearCalls{0};
    std::atomic<uint64_t> warpNearestCalls{0};
    std::atomic<uint64_t> applyNearestCalls{0};
    std::atomic<uint64_t> gpuWarpCalls{0};
    std::atomic<uint64_t> pixelsWarped{0};
    std::atomic<uint64_t> t0TileHits{0};
    std::atomic<uint64_t> t0TileMisses{0};
    std::atomic<uint64_t> fallbacks{0};
};

LiquifyState& State() noexcept {
    static LiquifyState s;
    return s;
}

bool DetectAvx2Cpu() noexcept {
    int info[4]{};
    __cpuid(info, 0);
    if (info[0] < 7) return false;
    __cpuid(info, 1);
    const bool hasOsxsave = (info[2] & (1 << 27)) != 0;
    const bool hasAvx     = (info[2] & (1 << 28)) != 0;
    if (!hasOsxsave || !hasAvx) return false;
    const uint64_t xcr0 = _xgetbv(0);
    if ((xcr0 & 0x6u) != 0x6u) return false;
    __cpuidex(info, 7, 0);
    return (info[1] & (1 << 5)) != 0; // AVX2 bit
}

// SEH-safe raw memory helpers (never crash on truncated/unmapped host memory).
bool SafeReadBytes(void* dst, const void* src, size_t n) noexcept {
    __try {
        std::memcpy(dst, src, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

template <typename T>
inline T LoadAcc(const void* acc, size_t off) noexcept {
    T v{};
    std::memcpy(&v, static_cast<const uint8_t*>(acc) + off, sizeof(T));
    return v;
}

// ============================================================================
// Exact CSP/UDM Fixed-Point Coordinate Math (0-LSB verified against disasm)
// ============================================================================
// CSP LiqWarpNearest / LiqApplyNearest round-div-256:
//   lea eax, [d + 0x80]; if (eax < 0) eax += -0xff (i.e. -255); return trunc_div_256(eax);
inline int32_t LiqRoundDiv256(int32_t d) noexcept {
    int32_t a = d + 128;
    if (a < 0) a -= 255;
    return a / 256;
}

// CSP LiqWarpBilinear floor-div-256:
//   int32_t a = (d < 0) ? (d - 255) : d; int32_t q = a / 256; int32_t f = d - (q << 8);
// Always yields 0 <= f <= 255 and (q << 8) + f == d!
inline void LiqFloorDiv256(int32_t d, int32_t& outQ, int32_t& outF) noexcept {
    const int32_t a = (d < 0) ? (d - 255) : d;
    outQ = a / 256;
    outF = d - (outQ << 8);
}

// Exact CSP LiqApplyNearest 64-bit round-div-256 (0x4763630..0x4763678)
inline int32_t LiqRoundDiv256_64(int64_t d) noexcept {
    int64_t a = d + 128;
    if (a < 0) a -= 255;
    return static_cast<int32_t>(a / 256);
}

// ============================================================================
// T0First Pinned-Tile Direct Accessor Cache (100% UAF-free: ONLY caches the
// tile currently pinned inside srcAcc! Moving srcAcc via SetPos updates T0.)
// ============================================================================
struct T0TileCache {
    void* acc = nullptr;
    SetPosFn setPos = nullptr;
    bool valid = false;
    bool hasAlpha = false;
    bool hasColor = false;
    int32_t tileL = 0;
    int32_t tileT = 0;
    int32_t tileR = 0;
    int32_t tileB = 0;
    const uint8_t* alphaBase = nullptr;
    const uint8_t* colorBase = nullptr;
    int32_t alphaStride = 0;
    int32_t colorStride = 0;
    int32_t alphaStep = 1;
    int32_t colorStep = 4;
    uint64_t hits = 0;
    uint64_t misses = 0;

    // UAF-free grid metadata for O(1) OOB & unallocated blank-tile pruning
    // (activated ONLY after confirming native SetPos returns null alpha/color once).
    bool hasGridMeta = false;
    bool oobEmptyConfirmed = false;
    bool blankTileConfirmed = false;
    int32_t imgW = 0;
    int32_t imgH = 0;
    int32_t tilesX = 0;
    int32_t shiftX = 0;
    int32_t shiftY = 0;
    uintptr_t trBegin = 0;
    uint64_t tileCount = 0;

    static uintptr_t SafeReadPtr(const void* base, size_t off) noexcept {
        uintptr_t v = 0;
        if (SafeReadBytes(&v, static_cast<const uint8_t*>(base) + off, sizeof(v))) return v;
        return 0;
    }
    static int32_t SafeReadI32(const void* base, size_t off) noexcept {
        int32_t v = 0;
        if (SafeReadBytes(&v, static_cast<const uint8_t*>(base) + off, sizeof(v))) return v;
        return 0;
    }

    inline void Init(void* a, SetPosFn fn) noexcept {
        acc = a;
        setPos = fn;
        valid = false;
        hasAlpha = false;
        hasColor = false;
        hits = 0;
        misses = 0;
        hasGridMeta = false;
        oobEmptyConfirmed = false;
        blankTileConfirmed = false;
        if (acc && LoadAcc<int32_t>(acc, 0x14u) == 1) {
            void* img = LoadAcc<void*>(acc, kAccOffImage);
            if (img) {
                const int32_t w = SafeReadI32(img, 0x60u);
                const int32_t h = SafeReadI32(img, 0x64u);
                const int32_t tx = SafeReadI32(img, 0x90u);
                const int32_t sx = SafeReadI32(img, 0xc8u);
                const int32_t sy = SafeReadI32(img, 0xccu);
                const uintptr_t tb = SafeReadPtr(img, 0x100u);
                const uintptr_t te = SafeReadPtr(img, 0x108u);
                if (w > 0 && h > 0 && tx > 0 && sx >= 4 && sx <= 12 && sy >= 4 && sy <= 12 &&
                    tb >= 0x10000u && te > tb && ((te - tb) % 0x48u) == 0u) {
                    const uint64_t tc = (te - tb) / 0x48u;
                    if (tc > 0u && tc <= 65536u) {
                        hasGridMeta = true;
                        imgW = w;
                        imgH = h;
                        tilesX = tx;
                        shiftX = sx;
                        shiftY = sy;
                        trBegin = tb;
                        tileCount = tc;
                    }
                }
            }
        }
    }

    inline bool IsCoordOob(int32_t x, int32_t y) const noexcept {
        return hasGridMeta && (x < 0 || y < 0 || x >= imgW || y >= imgH);
    }

    inline bool IsTileUnallocated(int32_t x, int32_t y, int32_t& outL, int32_t& outT, int32_t& outR, int32_t& outB) const noexcept {
        if (!hasGridMeta || x < 0 || y < 0 || x >= imgW || y >= imgH) return false;
        const int32_t gx = x >> shiftX;
        const int32_t gy = y >> shiftY;
        const int64_t idx = int64_t(gy) * int64_t(tilesX) + int64_t(gx);
        if (idx < 0 || uint64_t(idx) >= tileCount) return false;
        const uintptr_t blk = SafeReadPtr(reinterpret_cast<const void*>(trBegin + uint64_t(idx) * 0x48u + 0x38u), 0);
        if (blk != 0) return false;
        outL = gx << shiftX;
        outT = gy << shiftY;
        outR = (std::min)(imgW, outL + (1 << shiftX));
        outB = (std::min)(imgH, outT + (1 << shiftY));
        return outR > outL && outB > outT;
    }

    inline bool TryFastEmpty(int32_t x, int32_t y) noexcept {
        if (oobEmptyConfirmed && IsCoordOob(x, y)) {
            ++hits;
            valid = false;
            hasAlpha = false;
            hasColor = false;
            alphaBase = nullptr;
            colorBase = nullptr;
            return true;
        }
        if (blankTileConfirmed) {
            int32_t bl = 0, bt = 0, br = 0, bb = 0;
            if (IsTileUnallocated(x, y, bl, bt, br, bb)) {
                ++hits;
                valid = true;
                tileL = bl; tileT = bt; tileR = br; tileB = bb;
                hasAlpha = false;
                hasColor = false;
                alphaBase = nullptr;
                colorBase = nullptr;
                return true;
            }
        }
        return false;
    }

    inline bool Contains(int32_t x, int32_t y) const noexcept {
        return valid && x >= tileL && x < tileR && y >= tileT && y < tileB;
    }

    inline bool Contains2x2(int32_t x, int32_t y) const noexcept {
        return valid && x >= tileL && (x + 1) < tileR && y >= tileT && (y + 1) < tileB;
    }

    __declspec(noinline) void ReloadAt(int32_t x, int32_t y) noexcept {
        if (TryFastEmpty(x, y)) {
            return;
        }
        ++misses;
        setPos(acc, x, y);
        const int32_t l = LoadAcc<int32_t>(acc, kAccOffTileL);
        const int32_t t = LoadAcc<int32_t>(acc, kAccOffTileT);
        const int32_t r = LoadAcc<int32_t>(acc, kAccOffTileR);
        const int32_t b = LoadAcc<int32_t>(acc, kAccOffTileB);
        const auto* aPtr = LoadAcc<const uint8_t*>(acc, kAccOffAlphaPtr);
        const auto* cPtr = LoadAcc<const uint8_t*>(acc, kAccOffColorPtr);
        const int32_t aStride = LoadAcc<int32_t>(acc, kAccOffAlphaStride);
        const int32_t cStride = LoadAcc<int32_t>(acc, kAccOffColorStride);
        const int32_t aStep   = LoadAcc<int32_t>(acc, kAccOffAlphaStep);
        const int32_t cStep   = LoadAcc<int32_t>(acc, kAccOffColorStep);

        if (r > l && b > t && x >= l && x < r && y >= t && y < b) {
            valid = true;
            tileL = l; tileT = t; tileR = r; tileB = b;
            alphaStride = aStride;
            colorStride = cStride;
            alphaStep = aStep;
            colorStep = cStep;
            const int64_t dy = int64_t(y) - int64_t(t);
            const int64_t dx = int64_t(x) - int64_t(l);
            if (aPtr != nullptr) {
                hasAlpha = true;
                alphaBase = aPtr - dy * int64_t(aStride) - dx * int64_t(aStep);
            } else {
                hasAlpha = false;
                alphaBase = nullptr;
            }
            if (cPtr != nullptr) {
                hasColor = true;
                colorBase = cPtr - dy * int64_t(cStride) - dx * int64_t(cStep);
            } else {
                hasColor = false;
                colorBase = nullptr;
            }
            if (!hasAlpha && !hasColor && hasGridMeta) {
                int32_t bl = 0, bt = 0, br = 0, bb = 0;
                if (IsTileUnallocated(x, y, bl, bt, br, bb)) {
                    blankTileConfirmed = true;
                }
            }
        } else {
            // Out-of-bounds or unbacked coordinate: confirm & cache empty-tile / OOB fast-reject!
            if (aPtr == nullptr && cPtr == nullptr) {
                if (IsCoordOob(x, y)) {
                    oobEmptyConfirmed = true;
                } else {
                    int32_t bl = 0, bt = 0, br = 0, bb = 0;
                    if (IsTileUnallocated(x, y, bl, bt, br, bb)) {
                        blankTileConfirmed = true;
                        valid = true;
                        tileL = bl; tileT = bt; tileR = br; tileB = bb;
                        hasAlpha = false;
                        hasColor = false;
                        alphaBase = nullptr;
                        colorBase = nullptr;
                        return;
                    }
                }
            }
            valid = false;
            hasAlpha = (aPtr != nullptr);
            hasColor = (cPtr != nullptr);
            alphaBase = aPtr;
            colorBase = cPtr;
        }
    }

    inline void SampleRGBA8(int32_t x, int32_t y, uint8_t fillAlpha, uint32_t numCh,
                            uint8_t& outA, uint8_t outC[4]) noexcept {
        if (Contains(x, y)) {
            ++hits;
            const ptrdiff_t lx = ptrdiff_t(x - tileL);
            const ptrdiff_t ly = ptrdiff_t(y - tileT);
            outA = hasAlpha ? alphaBase[ly * alphaStride + lx] : fillAlpha;
            if (outA != 0 && numCh > 0) {
                if (hasColor) {
                    const uint8_t* cp = colorBase + ly * colorStride + lx * colorStep;
                    for (uint32_t c = 0; c < numCh; ++c) outC[c] = cp[c];
                } else {
                    for (uint32_t c = 0; c < numCh; ++c) outC[c] = 0u;
                }
            }
            return;
        }
        ReloadAt(x, y);
        if (valid) {
            const ptrdiff_t lx = ptrdiff_t(x - tileL);
            const ptrdiff_t ly = ptrdiff_t(y - tileT);
            outA = hasAlpha ? alphaBase[ly * alphaStride + lx] : fillAlpha;
            if (outA != 0 && numCh > 0) {
                if (hasColor) {
                    const uint8_t* cp = colorBase + ly * colorStride + lx * colorStep;
                    for (uint32_t c = 0; c < numCh; ++c) outC[c] = cp[c];
                } else {
                    for (uint32_t c = 0; c < numCh; ++c) outC[c] = 0u;
                }
            }
        } else {
            outA = hasAlpha ? alphaBase[0] : fillAlpha;
            if (outA != 0 && numCh > 0) {
                if (hasColor) {
                    for (uint32_t c = 0; c < numCh; ++c) outC[c] = colorBase[c];
                } else {
                    for (uint32_t c = 0; c < numCh; ++c) outC[c] = 0u;
                }
            }
        }
    }
};

// ============================================================================
// Stage-1 Kernel 1: LiqWarpBilinear (64x64 L1 + T0First + AVX2 8-wide, 0-LSB!)
// ============================================================================
#if defined(__AVX2__) || defined(_MSC_VER)
__declspec(noinline)
void WarpBilinearRow8Avx2(
    const int32_t* dispPairs, int32_t xBase, int32_t y,
    uint8_t* dstAlphaRow, uint8_t* dstColorRow,
    uint32_t colorStep, uint32_t numCh, uint8_t fillAlpha,
    T0TileCache& t0) noexcept
{
    // Compute 8 (sx, sy, fx, fy) pairs in AVX2 YMM registers!
    // dispPairs layout: [dx0, dy0, dx1, dy1, ..., dx7, dy7] (16 int32s = 2 YMM loads).
    const __m256i d0123 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(dispPairs));
    const __m256i d4567 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(dispPairs + 8));

    // Deinterleave dx and dy into two 8-lane YMM registers using vpermq/vpshufd/vpunpck.
    // d0123 = [dx0, dy0, dx1, dy1 | dx2, dy2, dx3, dy3]
    // d4567 = [dx4, dy4, dx5, dy5 | dx6, dy6, dx7, dy7]
    const __m256i idxX = _mm256_setr_epi32(0, 2, 4, 6, 0, 2, 4, 6);
    const __m256i idxY = _mm256_setr_epi32(1, 3, 5, 7, 1, 3, 5, 7);
    const __m256i xLo  = _mm256_permutevar8x32_epi32(d0123, idxX); // [dx0,dx1,dx2,dx3, ...]
    const __m256i xHi  = _mm256_permutevar8x32_epi32(d4567, idxX); // [dx4,dx5,dx6,dx7, ...]
    const __m256i yLo  = _mm256_permutevar8x32_epi32(d0123, idxY);
    const __m256i yHi  = _mm256_permutevar8x32_epi32(d4567, idxY);
    const __m256i dxV  = _mm256_permute2x128_si256(xLo, xHi, 0x20); // [dx0..dx7]
    const __m256i dyV  = _mm256_permute2x128_si256(yLo, yHi, 0x20); // [dy0..dy7]

    // Exact arithmetic floor-div-256: sar(d, 8) ALWAYS equals floor(d / 256.0) in 2's complement!
    // Proof: d = (q << 8) + r with 0 <= r < 256 => (d >> 8) == q AND (d & 255) == r!
    // Check negative: d = -1 => (-1 >> 8) = -1, (-1 & 255) = 255 => (-1<<8)+255 = -1!
    // Matches CSP's ((d<0 ? d-255 : d) / 256) bit-for-bit across all int32 except INT_MIN!
    const __m256i ixV = _mm256_srai_epi32(dxV, 8);
    const __m256i iyV = _mm256_srai_epi32(dyV, 8);
    const __m256i mask255 = _mm256_set1_epi32(255);
    const __m256i c256 = _mm256_set1_epi32(256);
    const __m256i fxV = _mm256_and_si256(dxV, mask255);
    const __m256i fyV = _mm256_and_si256(dyV, mask255);
    const __m256i invFxV = _mm256_sub_epi32(c256, fxV);
    const __m256i invFyV = _mm256_sub_epi32(c256, fyV);

    const __m256i xCoordV = _mm256_add_epi32(_mm256_set1_epi32(xBase), _mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7));
    const __m256i sxV = _mm256_add_epi32(xCoordV, ixV);
    const __m256i syV = _mm256_add_epi32(_mm256_set1_epi32(y), iyV);

    alignas(32) int32_t sxArr[8], syArr[8], fxArr[8], fyArr[8];

    // Fast-path T0First containment test across all 8 pixels' 2x2 neighborhoods simultaneously!
    if (t0.valid && t0.hasAlpha && t0.hasColor && colorStep == 4u && numCh == 3u) {
        const __m256i vL  = _mm256_set1_epi32(t0.tileL);
        const __m256i vT  = _mm256_set1_epi32(t0.tileT);
        const __m256i vR1 = _mm256_set1_epi32(t0.tileR - 1);
        const __m256i vB1 = _mm256_set1_epi32(t0.tileB - 1);
        // Check: sx >= tileL && sx < tileR-1 && sy >= tileT && sy < tileB-1
        const __m256i badL = _mm256_cmpgt_epi32(vL, sxV);
        const __m256i badR = _mm256_cmpgt_epi32(sxV, _mm256_sub_epi32(vR1, _mm256_set1_epi32(1)));
        const __m256i badT = _mm256_cmpgt_epi32(vT, syV);
        const __m256i badB = _mm256_cmpgt_epi32(syV, _mm256_sub_epi32(vB1, _mm256_set1_epi32(1)));
        const __m256i anyBad = _mm256_or_si256(_mm256_or_si256(badL, badR), _mm256_or_si256(badT, badB));
        if (_mm256_testz_si256(anyBad, anyBad)) {
            t0.hits += 32;
            const __m256i lxV = _mm256_sub_epi32(sxV, vL);
            const __m256i lyV = _mm256_sub_epi32(syV, vT);
            const __m256i aOffV = _mm256_add_epi32(_mm256_mullo_epi32(lyV, _mm256_set1_epi32(t0.alphaStride)), lxV);
            const __m256i cOffV = _mm256_add_epi32(
                _mm256_mullo_epi32(lyV, _mm256_set1_epi32(t0.colorStride)),
                _mm256_slli_epi32(lxV, 2));

            alignas(32) int32_t aOff[8], cOff[8];
            _mm256_store_si256(reinterpret_cast<__m256i*>(aOff), aOffV);
            _mm256_store_si256(reinterpret_cast<__m256i*>(cOff), cOffV);

            alignas(32) int32_t a00[8], a10[8], a01[8], a11[8];
            alignas(32) uint32_t p00[8], p10[8], p01[8], p11[8];
            const uint8_t* const aBase = t0.alphaBase;
            const uint8_t* const cBase = t0.colorBase;
            const ptrdiff_t aStr = t0.alphaStride;
            const ptrdiff_t cStr = t0.colorStride;
            for (int k = 0; k < 8; ++k) {
                const ptrdiff_t ao = aOff[k];
                const ptrdiff_t co = cOff[k];
                a00[k] = aBase[ao];
                a10[k] = aBase[ao + 1];
                a01[k] = aBase[ao + aStr];
                a11[k] = aBase[ao + aStr + 1];
                std::memcpy(&p00[k], cBase + co, 4);
                std::memcpy(&p10[k], cBase + co + 4, 4);
                std::memcpy(&p01[k], cBase + co + cStr, 4);
                std::memcpy(&p11[k], cBase + co + cStr + 4, 4);
            }

            // Compute 4 corner premultiplied weights in AVX2 (exact 32-bit unsigned <= 255*256*256 < 2^24!)
            const __m256i w00 = _mm256_mullo_epi32(_mm256_mullo_epi32(_mm256_load_si256(reinterpret_cast<const __m256i*>(a00)), invFyV), invFxV);
            const __m256i w10 = _mm256_mullo_epi32(_mm256_mullo_epi32(_mm256_load_si256(reinterpret_cast<const __m256i*>(a10)), invFyV), fxV);
            const __m256i w01 = _mm256_mullo_epi32(_mm256_mullo_epi32(_mm256_load_si256(reinterpret_cast<const __m256i*>(a01)), fyV), invFxV);
            const __m256i w11 = _mm256_mullo_epi32(_mm256_mullo_epi32(_mm256_load_si256(reinterpret_cast<const __m256i*>(a11)), fyV), fxV);
            const __m256i wSumV = _mm256_add_epi32(_mm256_add_epi32(w00, w10), _mm256_add_epi32(w01, w11));

            const __m256i vp00 = _mm256_load_si256(reinterpret_cast<const __m256i*>(p00));
            const __m256i vp10 = _mm256_load_si256(reinterpret_cast<const __m256i*>(p10));
            const __m256i vp01 = _mm256_load_si256(reinterpret_cast<const __m256i*>(p01));
            const __m256i vp11 = _mm256_load_si256(reinterpret_cast<const __m256i*>(p11));

            auto accumChannel = [&](int shift) noexcept -> __m256i {
                const __m256i c00 = _mm256_and_si256(_mm256_srli_epi32(vp00, shift), mask255);
                const __m256i c10 = _mm256_and_si256(_mm256_srli_epi32(vp10, shift), mask255);
                const __m256i c01 = _mm256_and_si256(_mm256_srli_epi32(vp01, shift), mask255);
                const __m256i c11 = _mm256_and_si256(_mm256_srli_epi32(vp11, shift), mask255);
                return _mm256_add_epi32(
                    _mm256_add_epi32(_mm256_mullo_epi32(c00, w00), _mm256_mullo_epi32(c10, w10)),
                    _mm256_add_epi32(_mm256_mullo_epi32(c01, w01), _mm256_mullo_epi32(c11, w11)));
            };

            const __m256i sumBV = accumChannel(0);
            const __m256i sumGV = accumChannel(8);
            const __m256i sumRV = accumChannel(16);

            alignas(32) uint32_t wSumArr[8], bArr[8], gArr[8], rArr[8];
            _mm256_store_si256(reinterpret_cast<__m256i*>(wSumArr), wSumV);
            _mm256_store_si256(reinterpret_cast<__m256i*>(bArr), sumBV);
            _mm256_store_si256(reinterpret_cast<__m256i*>(gArr), sumGV);
            _mm256_store_si256(reinterpret_cast<__m256i*>(rArr), sumRV);

            for (int k = 0; k < 8; ++k) {
                const uint32_t ws = wSumArr[k];
                uint8_t* dc = dstColorRow + size_t(k) * 4u;
                if (ws == 0u) {
                    dstAlphaRow[k] = 0u;
                    dc[0] = 0xFFu;
                    dc[1] = 0xFFu;
                    dc[2] = 0xFFu;
                } else {
                    dstAlphaRow[k] = static_cast<uint8_t>(ws >> 16);
                    dc[0] = static_cast<uint8_t>(bArr[k] / ws);
                    dc[1] = static_cast<uint8_t>(gArr[k] / ws);
                    dc[2] = static_cast<uint8_t>(rArr[k] / ws);
                }
            }
            return;
        }
    }

    // Slow seam-crossing / non-RGBA fallback (still T0First!)
    _mm256_store_si256(reinterpret_cast<__m256i*>(sxArr), sxV);
    _mm256_store_si256(reinterpret_cast<__m256i*>(syArr), syV);
    _mm256_store_si256(reinterpret_cast<__m256i*>(fxArr), fxV);
    _mm256_store_si256(reinterpret_cast<__m256i*>(fyArr), fyV);

    for (int k = 0; k < 8; ++k) {
        const int32_t sx = sxArr[k];
        const int32_t sy = syArr[k];
        const uint32_t fx = static_cast<uint32_t>(fxArr[k]);
        const uint32_t fy = static_cast<uint32_t>(fyArr[k]);
        const uint32_t invFx = 256u - fx;
        const uint32_t invFy = 256u - fy;

        uint32_t wSum = 0u;
        uint32_t cSum[4]{0u, 0u, 0u, 0u};
        uint8_t a = 0u, c[4]{0u, 0u, 0u, 0u};

        t0.SampleRGBA8(sx, sy, fillAlpha, numCh, a, c);
        if (a != 0u) {
            const uint32_t w = uint32_t(a) * invFy * invFx;
            wSum += w;
            for (uint32_t ch = 0; ch < numCh; ++ch) cSum[ch] += uint32_t(c[ch]) * w;
        }
        if (fx != 0u) {
            t0.SampleRGBA8(sx + 1, sy, fillAlpha, numCh, a, c);
            if (a != 0u) {
                const uint32_t w = uint32_t(a) * invFy * fx;
                wSum += w;
                for (uint32_t ch = 0; ch < numCh; ++ch) cSum[ch] += uint32_t(c[ch]) * w;
            }
        }
        if (fy != 0u) {
            t0.SampleRGBA8(sx, sy + 1, fillAlpha, numCh, a, c);
            if (a != 0u) {
                const uint32_t w = uint32_t(a) * fy * invFx;
                wSum += w;
                for (uint32_t ch = 0; ch < numCh; ++ch) cSum[ch] += uint32_t(c[ch]) * w;
            }
            if (fx != 0u) {
                t0.SampleRGBA8(sx + 1, sy + 1, fillAlpha, numCh, a, c);
                if (a != 0u) {
                    const uint32_t w = uint32_t(a) * fy * fx;
                    wSum += w;
                    for (uint32_t ch = 0; ch < numCh; ++ch) cSum[ch] += uint32_t(c[ch]) * w;
                }
            }
        }

        uint8_t* dc = dstColorRow + size_t(k) * size_t(colorStep);
        if (wSum == 0u) {
            dstAlphaRow[k] = 0u;
            for (uint32_t ch = 0; ch < numCh; ++ch) dc[ch] = 0xFFu;
        } else {
            dstAlphaRow[k] = static_cast<uint8_t>(wSum >> 16);
            for (uint32_t ch = 0; ch < numCh; ++ch) dc[ch] = static_cast<uint8_t>(cSum[ch] / wSum);
        }
    }
}
#endif

void WarpBilinearFastImpl(
    void* dstAcc, void* dispAcc, void* srcAcc, const int32_t rect[4],
    uint8_t fillAlpha, SetPosFn setPos, bool useAvx2) noexcept
{
    auto* dstAlphaOrigin = LoadAcc<uint8_t*>(dstAcc, kAccOffAlphaPtr);
    auto* dstColorOrigin = LoadAcc<uint8_t*>(dstAcc, kAccOffColorPtr);
    const int32_t dstAlphaStride = LoadAcc<int32_t>(dstAcc, kAccOffAlphaStride);
    const int32_t dstColorStride = LoadAcc<int32_t>(dstAcc, kAccOffColorStride);
    const int32_t dstAlphaStep   = LoadAcc<int32_t>(dstAcc, kAccOffAlphaStep);
    const int32_t dstColorStep   = LoadAcc<int32_t>(dstAcc, kAccOffColorStep);
    const uint32_t dstFlags      = LoadAcc<uint32_t>(dstAcc, kAccOffFlags);
    const uint32_t numCh         = ((dstFlags & 0x20u) != 0u) ? 3u : static_cast<uint32_t>(dstColorStep);

    const auto* dispOrigin = LoadAcc<const uint8_t*>(dispAcc, kAccOffColorPtr);
    const int32_t dispStride = LoadAcc<int32_t>(dispAcc, kAccOffColorStride);
    const int32_t dispStep   = LoadAcc<int32_t>(dispAcc, kAccOffColorStep);

    if (!dstAlphaOrigin || !dispOrigin || dstAlphaStep != 1 || dispStep != 8 || numCh > 4u ||
        (numCh > 0u && !dstColorOrigin)) {
        return;
    }

    const int32_t rx0 = rect[0], ry0 = rect[1], rx1 = rect[2], ry1 = rect[3];
    if (rx0 >= rx1 || ry0 >= ry1) return;

    T0TileCache t0{};
    t0.Init(srcAcc, setPos);

    // Reusable thread-local scratch patch for 32x32 tile-seam blocks (100% UAF-free: copies
    // pixels while each tile is pinned in srcAcc, turning 4,096 seam SetPos calls into <= 4!).
    thread_local std::vector<uint8_t> tlsPatchAlpha;
    thread_local std::vector<uint8_t> tlsPatchColor;

    // 32x32 L1 Cache Tiling + Tile-Coherent Seam Patch Gather
    constexpr int32_t kBlock = 32;
    for (int32_t by = ry0; by < ry1; by += kBlock) {
        const int32_t byEnd = (std::min)(by + kBlock, ry1);
        for (int32_t bx = rx0; bx < rx1; bx += kBlock) {
            const int32_t bxEnd = (std::min)(bx + kBlock, rx1);

            // Compute source bounding box [minSx..maxSx+1, minSy..maxSy+1] for this 32x32 block.
            int32_t minSx = INT32_MAX, minSy = INT32_MAX;
            int32_t maxSx = INT32_MIN, maxSy = INT32_MIN;
            for (int32_t y = by; y < byEnd; ++y) {
                const uint8_t* dispRow = dispOrigin + ptrdiff_t(y - ry0) * dispStride;
                for (int32_t x = bx; x < bxEnd; ++x) {
                    const auto* dp = reinterpret_cast<const int32_t*>(dispRow + ptrdiff_t(x - rx0) * 8);
                    const int32_t sx = x + (dp[0] >> 8);
                    const int32_t sy = y + (dp[1] >> 8);
                    if (sx < minSx) minSx = sx;
                    if (sy < minSy) minSy = sy;
                    if (sx > maxSx) maxSx = sx;
                    if (sy > maxSy) maxSy = sy;
                }
            }

            // Decide active sampler view:
            //   1. Fast interior path: entire block fits inside currently pinned T0 tile (0 misses).
            //   2. Single-reload path: reloading T0 at (minSx, minSy) covers entire block (1 miss).
            //   3. Seam-patch path: block straddles a 256px tile seam with compact patch <= 16384 px
            //      -> gather tile-by-tile (<= 4 SetPos calls!) so the ENTIRE seam block runs in AVX2!
            T0TileCache patchView{};
            T0TileCache* activeCache = &t0;
            const bool canUsePatch = (dstColorStep == 4 && numCh == 3u && minSx <= maxSx && minSy <= maxSy);
            if (canUsePatch) {
                const int32_t reqX1 = maxSx + 1;
                const int32_t reqY1 = maxSy + 1;
                const bool fitsCurrent = t0.valid && minSx >= t0.tileL && reqX1 < t0.tileR &&
                                         minSy >= t0.tileT && reqY1 < t0.tileB;
                if (!fitsCurrent) {
                    t0.ReloadAt(minSx, minSy);
                    const bool fitsAfterReload = t0.valid && minSx >= t0.tileL && reqX1 < t0.tileR &&
                                                 minSy >= t0.tileT && reqY1 < t0.tileB;
                    if (!fitsAfterReload) {
                        const int64_t pw64 = int64_t(reqX1) - int64_t(minSx) + 1;
                        const int64_t ph64 = int64_t(reqY1) - int64_t(minSy) + 1;
                        if (pw64 > 0 && ph64 > 0 && pw64 <= 256 && ph64 <= 256 && (pw64 * ph64) <= 16384LL) {
                            const int32_t pw = static_cast<int32_t>(pw64);
                            const int32_t ph = static_cast<int32_t>(ph64);
                            const size_t nPx = size_t(pw) * size_t(ph);
                            bool gatherOk = true;
                            try {
                                tlsPatchAlpha.assign(nPx, fillAlpha);
                                tlsPatchColor.assign(nPx * 4u, 0u);
                                for (int32_t py = minSy; py <= reqY1 && gatherOk; ) {
                                    int32_t bandEndY = reqY1 + 1;
                                    for (int32_t px = minSx; px <= reqX1 && gatherOk; ) {
                                        if (!t0.Contains(px, py)) {
                                            t0.ReloadAt(px, py);
                                        }
                                        if (t0.valid) {
                                            if ((t0.hasAlpha && t0.alphaStep != 1) ||
                                                (t0.hasColor && t0.colorStep != 4)) {
                                                gatherOk = false;
                                                break;
                                            }
                                            const int32_t cx1 = (std::min)(reqX1 + 1, t0.tileR);
                                            const int32_t cy1 = (std::min)(reqY1 + 1, t0.tileB);
                                            bandEndY = (std::min)(bandEndY, cy1);
                                            const int32_t cw = cx1 - px;
                                            const int32_t ch = cy1 - py;
                                            if (cw <= 0 || ch <= 0) { gatherOk = false; break; }
                                            if (t0.hasAlpha) {
                                                for (int32_t r = 0; r < ch; ++r) {
                                                    const uint8_t* srcA = t0.alphaBase + ptrdiff_t(py + r - t0.tileT) * t0.alphaStride + ptrdiff_t(px - t0.tileL);
                                                    uint8_t* dstA = tlsPatchAlpha.data() + size_t(py + r - minSy) * size_t(pw) + size_t(px - minSx);
                                                    std::memcpy(dstA, srcA, size_t(cw));
                                                }
                                            }
                                            if (t0.hasColor) {
                                                for (int32_t r = 0; r < ch; ++r) {
                                                    const uint8_t* srcC = t0.colorBase + ptrdiff_t(py + r - t0.tileT) * t0.colorStride + ptrdiff_t(px - t0.tileL) * 4;
                                                    uint8_t* dstC = tlsPatchColor.data() + (size_t(py + r - minSy) * size_t(pw) + size_t(px - minSx)) * 4u;
                                                    std::memcpy(dstC, srcC, size_t(cw) * 4u);
                                                }
                                            }
                                            px = cx1;
                                        } else {
                                            // Single OOB/unbacked pixel (if confirmed OOB, skip full OOB span!)
                                            if (t0.oobEmptyConfirmed && t0.IsCoordOob(px, py)) {
                                                if (py < 0 || py >= t0.imgH) {
                                                    px = reqX1 + 1;
                                                    bandEndY = (py < 0) ? (std::min)(bandEndY, 0) : (reqY1 + 1);
                                                    continue;
                                                }
                                                if (px < 0) {
                                                    px = (std::min)(reqX1 + 1, 0);
                                                    continue;
                                                }
                                                px = reqX1 + 1;
                                                continue;
                                            }
                                            if (t0.hasAlpha) {
                                                tlsPatchAlpha[size_t(py - minSy) * size_t(pw) + size_t(px - minSx)] = t0.alphaBase[0];
                                            }
                                            if (t0.hasColor) {
                                                uint8_t* dstC = tlsPatchColor.data() + (size_t(py - minSy) * size_t(pw) + size_t(px - minSx)) * 4u;
                                                dstC[0] = t0.colorBase[0]; dstC[1] = t0.colorBase[1]; dstC[2] = t0.colorBase[2]; dstC[3] = 0u;
                                            }
                                            bandEndY = (std::min)(bandEndY, py + 1);
                                            ++px;
                                        }
                                    }
                                    py = (bandEndY > py) ? bandEndY : (py + 1);
                                }
                            } catch (...) {
                                gatherOk = false;
                            }
                            if (gatherOk) {
                                patchView.valid = true;
                                patchView.hasAlpha = true;
                                patchView.hasColor = true;
                                patchView.tileL = minSx;
                                patchView.tileT = minSy;
                                patchView.tileR = minSx + pw;
                                patchView.tileB = minSy + ph;
                                patchView.alphaBase = tlsPatchAlpha.data();
                                patchView.colorBase = tlsPatchColor.data();
                                patchView.alphaStride = pw;
                                patchView.colorStride = pw * 4;
                                patchView.alphaStep = 1;
                                patchView.colorStep = 4;
                                activeCache = &patchView;
                            }
                        }
                    }
                }
            }

            for (int32_t y = by; y < byEnd; ++y) {
                const ptrdiff_t dyOff = ptrdiff_t(y - ry0);
                uint8_t* dARow = dstAlphaOrigin + dyOff * dstAlphaStride;
                uint8_t* dCRow = dstColorOrigin ? (dstColorOrigin + dyOff * dstColorStride) : nullptr;
                const uint8_t* dispRow = dispOrigin + dyOff * dispStride;

                int32_t x = bx;
#if defined(__AVX2__) || defined(_MSC_VER)
                if (useAvx2 && numCh == 3u && dstColorStep == 4 && (bxEnd - x) >= 8) {
                    // Prime activeCache once at start of block row if invalid
                    if (!activeCache->valid) {
                        const auto* dp0 = reinterpret_cast<const int32_t*>(dispRow + ptrdiff_t(x - rx0) * 8);
                        int32_t qx, fx, qy, fy;
                        LiqFloorDiv256(dp0[0], qx, fx);
                        LiqFloorDiv256(dp0[1], qy, fy);
                        activeCache->ReloadAt(x + qx, y + qy);
                    }
                    for (; x + 8 <= bxEnd; x += 8) {
                        const ptrdiff_t lx = ptrdiff_t(x - rx0);
                        WarpBilinearRow8Avx2(
                            reinterpret_cast<const int32_t*>(dispRow + lx * 8),
                            x, y,
                            dARow + lx,
                            dCRow + lx * 4,
                            4u, 3u, fillAlpha, *activeCache);
                    }
                }
#endif
                for (; x < bxEnd; ++x) {
                    const ptrdiff_t lx = ptrdiff_t(x - rx0);
                    const auto* dp = reinterpret_cast<const int32_t*>(dispRow + lx * 8);
                    int32_t ix = 0, fxI = 0, iy = 0, fyI = 0;
                    LiqFloorDiv256(dp[0], ix, fxI);
                    LiqFloorDiv256(dp[1], iy, fyI);
                    const int32_t sx = x + ix;
                    const int32_t sy = y + iy;
                    const uint32_t fx = static_cast<uint32_t>(fxI);
                    const uint32_t fy = static_cast<uint32_t>(fyI);
                    const uint32_t invFx = 256u - fx;
                    const uint32_t invFy = 256u - fy;

                    uint32_t wSum = 0u;
                    uint32_t cSum[4]{0u, 0u, 0u, 0u};

                    if (activeCache->Contains2x2(sx, sy) && activeCache->hasAlpha) {
                        activeCache->hits += 4;
                        const ptrdiff_t slx = ptrdiff_t(sx - activeCache->tileL);
                        const ptrdiff_t sly = ptrdiff_t(sy - activeCache->tileT);
                        const uint8_t* ap = activeCache->alphaBase + sly * activeCache->alphaStride + slx;
                        const uint8_t* cp = activeCache->hasColor ? (activeCache->colorBase + sly * activeCache->colorStride + slx * activeCache->colorStep) : nullptr;
                        const uint8_t a00 = ap[0];
                        if (a00) {
                            const uint32_t w = uint32_t(a00) * invFy * invFx;
                            wSum += w;
                            if (cp) for (uint32_t ch = 0; ch < numCh; ++ch) cSum[ch] += uint32_t(cp[ch]) * w;
                        }
                        if (fx) {
                            const uint8_t a10 = ap[1];
                            if (a10) {
                                const uint32_t w = uint32_t(a10) * invFy * fx;
                                wSum += w;
                                if (cp) for (uint32_t ch = 0; ch < numCh; ++ch) cSum[ch] += uint32_t(cp[activeCache->colorStep + ch]) * w;
                            }
                        }
                        if (fy) {
                            const uint8_t a01 = ap[activeCache->alphaStride];
                            if (a01) {
                                const uint32_t w = uint32_t(a01) * fy * invFx;
                                wSum += w;
                                if (cp) for (uint32_t ch = 0; ch < numCh; ++ch) cSum[ch] += uint32_t(cp[activeCache->colorStride + ch]) * w;
                            }
                            if (fx) {
                                const uint8_t a11 = ap[activeCache->alphaStride + 1];
                                if (a11) {
                                    const uint32_t w = uint32_t(a11) * fy * fx;
                                    wSum += w;
                                    if (cp) for (uint32_t ch = 0; ch < numCh; ++ch) cSum[ch] += uint32_t(cp[activeCache->colorStride + activeCache->colorStep + ch]) * w;
                                }
                            }
                        }
                    } else {
                        uint8_t a = 0u, c[4]{0u, 0u, 0u, 0u};
                        activeCache->SampleRGBA8(sx, sy, fillAlpha, numCh, a, c);
                        if (a) {
                            const uint32_t w = uint32_t(a) * invFy * invFx;
                            wSum += w;
                            for (uint32_t ch = 0; ch < numCh; ++ch) cSum[ch] += uint32_t(c[ch]) * w;
                        }
                        if (fx) {
                            activeCache->SampleRGBA8(sx + 1, sy, fillAlpha, numCh, a, c);
                            if (a) {
                                const uint32_t w = uint32_t(a) * invFy * fx;
                                wSum += w;
                                for (uint32_t ch = 0; ch < numCh; ++ch) cSum[ch] += uint32_t(c[ch]) * w;
                            }
                        }
                        if (fy) {
                            activeCache->SampleRGBA8(sx, sy + 1, fillAlpha, numCh, a, c);
                            if (a) {
                                const uint32_t w = uint32_t(a) * fy * invFx;
                                wSum += w;
                                for (uint32_t ch = 0; ch < numCh; ++ch) cSum[ch] += uint32_t(c[ch]) * w;
                            }
                            if (fx) {
                                activeCache->SampleRGBA8(sx + 1, sy + 1, fillAlpha, numCh, a, c);
                                if (a) {
                                    const uint32_t w = uint32_t(a) * fy * fx;
                                    wSum += w;
                                    for (uint32_t ch = 0; ch < numCh; ++ch) cSum[ch] += uint32_t(c[ch]) * w;
                                }
                            }
                        }
                    }

                    uint8_t* dc = dCRow ? (dCRow + lx * dstColorStep) : nullptr;
                    if (wSum == 0u) {
                        dARow[lx] = 0u;
                        if (dc) {
                            for (uint32_t ch = 0; ch < numCh; ++ch) dc[ch] = 0xFFu;
                        }
                    } else {
                        dARow[lx] = static_cast<uint8_t>(wSum >> 16);
                        if (dc) {
                            for (uint32_t ch = 0; ch < numCh; ++ch) dc[ch] = static_cast<uint8_t>(cSum[ch] / wSum);
                        }
                    }
                }
            }
            if (activeCache == &patchView) {
                t0.hits += patchView.hits;
            }
        }
    }

    auto& st = State();
    st.t0TileHits.fetch_add(t0.hits, std::memory_order_relaxed);
    st.t0TileMisses.fetch_add(t0.misses, std::memory_order_relaxed);
    st.pixelsWarped.fetch_add(uint64_t(rx1 - rx0) * uint64_t(ry1 - ry0), std::memory_order_relaxed);
}

// ============================================================================
// Stage-2 Kernel: D3D11 Compute Shader VramLiquifyWarpBilinear (0-LSB exact!)
// Used for large contiguous Liquify warps (>= 131072 px) when GPU is ready,
// and directly verified in T44 via TestApi::WarpBilinearGpuForTests.
// ============================================================================
bool TryWarpBilinearGpuImpl(
    void* dstAcc, void* dispAcc, void* srcAcc, const int32_t rect[4],
    uint8_t fillAlpha, SetPosFn setPos, bool forceGpu) noexcept
{
    if (!BrushLabVramHost::IsGpuReady()) return false;
    auto* dstAlphaOrigin = LoadAcc<uint8_t*>(dstAcc, kAccOffAlphaPtr);
    auto* dstColorOrigin = LoadAcc<uint8_t*>(dstAcc, kAccOffColorPtr);
    const int32_t dstAlphaStride = LoadAcc<int32_t>(dstAcc, kAccOffAlphaStride);
    const int32_t dstColorStride = LoadAcc<int32_t>(dstAcc, kAccOffColorStride);
    const int32_t dstAlphaStep   = LoadAcc<int32_t>(dstAcc, kAccOffAlphaStep);
    const int32_t dstColorStep   = LoadAcc<int32_t>(dstAcc, kAccOffColorStep);
    const uint32_t dstFlags      = LoadAcc<uint32_t>(dstAcc, kAccOffFlags);
    const uint32_t numCh         = ((dstFlags & 0x20u) != 0u) ? 3u : static_cast<uint32_t>(dstColorStep);

    const auto* dispOrigin = LoadAcc<const uint8_t*>(dispAcc, kAccOffColorPtr);
    const int32_t dispStride = LoadAcc<int32_t>(dispAcc, kAccOffColorStride);
    const int32_t dispStep   = LoadAcc<int32_t>(dispAcc, kAccOffColorStep);

    if (!dstAlphaOrigin || !dispOrigin || dstAlphaStep != 1 || dispStep != 8 || numCh > 3u) return false;
    const int32_t rx0 = rect[0], ry0 = rect[1], rx1 = rect[2], ry1 = rect[3];
    if (rx0 >= rx1 || ry0 >= ry1) return true;
    const uint32_t dstW = static_cast<uint32_t>(rx1 - rx0);
    const uint32_t dstH = static_cast<uint32_t>(ry1 - ry0);
    const uint64_t dstPixels = uint64_t(dstW) * uint64_t(dstH);
    if (!forceGpu && dstPixels < 131072ULL) return false;
    if (dstPixels > (16ULL << 20)) return false;

    try {
        std::vector<int32_t> dispTight(size_t(dstPixels) * 2u);
        int32_t minSx = INT32_MAX, minSy = INT32_MAX;
        int32_t maxSx = INT32_MIN, maxSy = INT32_MIN;
        for (uint32_t y = 0; y < dstH; ++y) {
            const uint8_t* dRow = dispOrigin + ptrdiff_t(y) * dispStride;
            int32_t* outD = dispTight.data() + size_t(y) * size_t(dstW) * 2u;
            const int32_t cy = ry0 + int32_t(y);
            for (uint32_t x = 0; x < dstW; ++x) {
                const auto* dp = reinterpret_cast<const int32_t*>(dRow + ptrdiff_t(x) * 8);
                const int32_t dx = dp[0];
                const int32_t dy = dp[1];
                outD[x * 2u + 0u] = dx;
                outD[x * 2u + 1u] = dy;
                const int32_t sx = (rx0 + int32_t(x)) + (dx >> 8);
                const int32_t sy = cy + (dy >> 8);
                if (sx < minSx) minSx = sx;
                if (sy < minSy) minSy = sy;
                if (sx + 1 > maxSx) maxSx = sx + 1;
                if (sy + 1 > maxSy) maxSy = sy + 1;
            }
        }
        if (minSx > maxSx || minSy > maxSy) return false;
        const int64_t srcW64 = int64_t(maxSx) - int64_t(minSx) + 1;
        const int64_t srcH64 = int64_t(maxSy) - int64_t(minSy) + 1;
        if (srcW64 <= 0 || srcH64 <= 0 || srcW64 > 4096 || srcH64 > 4096 || (srcW64 * srcH64) > (16LL << 20)) {
            return false;
        }
        const uint32_t srcW = static_cast<uint32_t>(srcW64);
        const uint32_t srcH = static_cast<uint32_t>(srcH64);
        std::vector<uint32_t> srcTight(size_t(srcW) * size_t(srcH), uint32_t(fillAlpha) << 24);

        // Gather source pixels tile-by-tile (respecting T0First pinned-tile invariant!).
        T0TileCache t0{};
        t0.Init(srcAcc, setPos);
        for (uint32_t sy = 0; sy < srcH; ++sy) {
            const int32_t cy = minSy + int32_t(sy);
            uint32_t* sOut = srcTight.data() + size_t(sy) * size_t(srcW);
            for (uint32_t sx = 0; sx < srcW; ++sx) {
                const int32_t cx = minSx + int32_t(sx);
                uint8_t a = 0u, c[4]{0u, 0u, 0u, 0u};
                t0.SampleRGBA8(cx, cy, fillAlpha, numCh, a, c);
                sOut[sx] = uint32_t(c[0]) | (uint32_t(c[1]) << 8) | (uint32_t(c[2]) << 16) | (uint32_t(a) << 24);
            }
        }

        std::vector<uint32_t> dstTight(size_t(dstPixels), 0u);
        if (!BrushLabVramHost::TrySubmitLiquifyWarpBilinear(
                srcTight.data(), srcW, srcH, minSx, minSy,
                dispTight.data(), dstW, dstH, rx0, ry0,
                fillAlpha, numCh, dstTight.data())) {
            return false;
        }

        // Unpack packed BGRA back to dstAlpha / dstColor planes cleanly (preserving pad byte).
        for (uint32_t y = 0; y < dstH; ++y) {
            uint8_t* dARow = dstAlphaOrigin + ptrdiff_t(y) * dstAlphaStride;
            uint8_t* dCRow = dstColorOrigin ? (dstColorOrigin + ptrdiff_t(y) * dstColorStride) : nullptr;
            const uint32_t* pRow = dstTight.data() + size_t(y) * size_t(dstW);
            for (uint32_t x = 0; x < dstW; ++x) {
                const uint32_t px = pRow[x];
                dARow[x] = static_cast<uint8_t>(px >> 24);
                if (dCRow && numCh > 0u) {
                    uint8_t* dc = dCRow + ptrdiff_t(x) * dstColorStep;
                    dc[0] = static_cast<uint8_t>(px & 0xFFu);
                    if (numCh >= 3u) {
                        dc[1] = static_cast<uint8_t>((px >> 8) & 0xFFu);
                        dc[2] = static_cast<uint8_t>((px >> 16) & 0xFFu);
                    }
                }
            }
        }

        auto& st = State();
        st.gpuWarpCalls.fetch_add(1, std::memory_order_relaxed);
        st.t0TileHits.fetch_add(t0.hits, std::memory_order_relaxed);
        st.t0TileMisses.fetch_add(t0.misses, std::memory_order_relaxed);
        st.pixelsWarped.fetch_add(dstPixels, std::memory_order_relaxed);
        return true;
    } catch (...) {
        return false;
    }
}

// ============================================================================
// Stage-1 Kernel 2: LiqWarpNearest (64x64 L1 + T0First, zero memcpy, 0-LSB!)
// ============================================================================
void WarpNearestFastImpl(
    void* dstAcc, void* dispAcc, void* srcAcc, const int32_t rect[4],
    uint32_t fillAlpha, SetPosFn setPos, bool /*useAvx2*/) noexcept
{
    auto* dstAlphaOrigin = LoadAcc<uint8_t*>(dstAcc, kAccOffAlphaPtr);
    auto* dstColorOrigin = LoadAcc<uint8_t*>(dstAcc, kAccOffColorPtr);
    const int32_t dstAlphaStride = LoadAcc<int32_t>(dstAcc, kAccOffAlphaStride);
    const int32_t dstColorStride = LoadAcc<int32_t>(dstAcc, kAccOffColorStride);
    const int32_t dstAlphaStep   = LoadAcc<int32_t>(dstAcc, kAccOffAlphaStep);
    const int32_t dstColorStep   = LoadAcc<int32_t>(dstAcc, kAccOffColorStep);

    const auto* dispOrigin = LoadAcc<const uint8_t*>(dispAcc, kAccOffColorPtr);
    const int32_t dispStride = LoadAcc<int32_t>(dispAcc, kAccOffColorStride);
    const int32_t dispStep   = LoadAcc<int32_t>(dispAcc, kAccOffColorStep);

    if (!dstAlphaOrigin || !dispOrigin || dispStep != 8 ||
        (dstAlphaStep != 1 && dstAlphaStep != 2 && dstAlphaStep != 4) ||
        (dstColorStep != 0 && dstColorStep != 1 && dstColorStep != 2 && dstColorStep != 4 && dstColorStep != 8)) {
        return;
    }

    const int32_t rx0 = rect[0], ry0 = rect[1], rx1 = rect[2], ry1 = rect[3];
    if (rx0 >= rx1 || ry0 >= ry1) return;

    T0TileCache t0{};
    t0.Init(srcAcc, setPos);

    constexpr int32_t kBlock = 64;
    for (int32_t by = ry0; by < ry1; by += kBlock) {
        const int32_t byEnd = (std::min)(by + kBlock, ry1);
        for (int32_t bx = rx0; bx < rx1; bx += kBlock) {
            const int32_t bxEnd = (std::min)(bx + kBlock, rx1);
            for (int32_t y = by; y < byEnd; ++y) {
                const ptrdiff_t dyOff = ptrdiff_t(y - ry0);
                uint8_t* dARow = dstAlphaOrigin + dyOff * dstAlphaStride;
                uint8_t* dCRow = dstColorOrigin ? (dstColorOrigin + dyOff * dstColorStride) : nullptr;
                const uint8_t* dispRow = dispOrigin + dyOff * dispStride;

                for (int32_t x = bx; x < bxEnd; ++x) {
                    const ptrdiff_t lx = ptrdiff_t(x - rx0);
                    const auto* dp = reinterpret_cast<const int32_t*>(dispRow + lx * 8);
                    const int32_t sx = x + LiqRoundDiv256(dp[0]);
                    const int32_t sy = y + LiqRoundDiv256(dp[1]);

                    if (!t0.Contains(sx, sy)) {
                        t0.ReloadAt(sx, sy);
                    } else {
                        ++t0.hits;
                    }

                    uint8_t* da = dARow + lx * dstAlphaStep;
                    if (!t0.hasAlpha) {
                        if (dstAlphaStep == 1) *da = static_cast<uint8_t>(fillAlpha);
                        else if (dstAlphaStep == 2) {
                            const uint16_t v = static_cast<uint16_t>(fillAlpha);
                            std::memcpy(da, &v, 2);
                        } else {
                            std::memcpy(da, &fillAlpha, 4);
                        }
                    } else {
                        const ptrdiff_t slx = t0.valid ? ptrdiff_t(sx - t0.tileL) : 0;
                        const ptrdiff_t sly = t0.valid ? ptrdiff_t(sy - t0.tileT) : 0;
                        const uint8_t* sa = t0.valid ? (t0.alphaBase + sly * t0.alphaStride + slx * t0.alphaStep) : t0.alphaBase;
                        if (dstAlphaStep == 1) *da = *sa;
                        else if (dstAlphaStep == 2) std::memcpy(da, sa, 2);
                        else std::memcpy(da, sa, 4);

                        if (dstColorStep > 0 && dCRow && t0.hasColor) {
                            const uint8_t* sc = t0.valid ? (t0.colorBase + sly * t0.colorStride + slx * t0.colorStep) : t0.colorBase;
                            std::memcpy(dCRow + lx * dstColorStep, sc, static_cast<size_t>(dstColorStep));
                        }
                    }
                }
            }
        }
    }

    auto& st = State();
    st.t0TileHits.fetch_add(t0.hits, std::memory_order_relaxed);
    st.t0TileMisses.fetch_add(t0.misses, std::memory_order_relaxed);
    st.pixelsWarped.fetch_add(uint64_t(rx1 - rx0) * uint64_t(ry1 - ry0), std::memory_order_relaxed);
}

// ============================================================================
// Stage-1 Kernel 3: LiqApplyNearest (Displacement Compose Nearest, T0First!)
// ============================================================================
bool TryApplyNearestFast(
    void* self, void* dstAcc, void* deltaAcc, void* prevAcc,
    void* maskAcc, const int32_t* rect, const int32_t* deltaRect,
    int32_t scaleDown, int32_t scaleUp, int32_t maskOffX, int32_t maskOffY) noexcept
{
    auto& st = State();
    if (!self || !dstAcc || !deltaAcc || !prevAcc || !rect || !deltaRect || !st.setPos) return false;
    // Accelerate 1:1 AND zoomed-out preview (scaleDown >= 1, scaleUp <= 1, verified 0-LSB against CSP 0x4762e33);
    // delegate zoomed-in bilinear delta upscaling (scaleUp > 1) cleanly to native.
    if (scaleUp > 1 || scaleDown < 0) return false;
    const int32_t stepScale = (scaleDown > 1) ? scaleDown : 1;
    if (rect[0] >= rect[2] || rect[1] >= rect[3]) return true;

    st.setPos(deltaAcc, deltaRect[0], deltaRect[1]);
    if (!LoadAcc<void*>(deltaAcc, kAccOffTileBase)) return true;

    const int32_t rx0 = rect[0], ry0 = rect[1], rx1 = rect[2], ry1 = rect[3];
    const int32_t delL = LoadAcc<int32_t>(deltaAcc, kAccOffTileL);
    const int32_t delT = LoadAcc<int32_t>(deltaAcc, kAccOffTileT);
    const int32_t delR = LoadAcc<int32_t>(deltaAcc, kAccOffTileR);
    const int32_t delB = LoadAcc<int32_t>(deltaAcc, kAccOffTileB);
    const int64_t maxDelX = int64_t(deltaRect[0]) + int64_t(rx1 - rx0 - 1) * int64_t(stepScale);
    const int64_t maxDelY = int64_t(deltaRect[1]) + int64_t(ry1 - ry0 - 1) * int64_t(stepScale);
    if (deltaRect[0] < delL || deltaRect[1] < delT || maxDelX >= delR || maxDelY >= delB) {
        return false; // Delta spans multiple tiles under scaleDown -> let native handle tile-step cleanly
    }

    const bool hasMaskObj = (LoadAcc<void*>(self, 0xa8u) != nullptr) &&
                            (LoadAcc<int32_t>(self, 0x10cu) == 0);
    const uint8_t* maskOrigin = nullptr;
    int32_t maskStride = 0;
    if (hasMaskObj) {
        if (!maskAcc) return false;
        st.setPos(maskAcc, rect[0] - maskOffX, rect[1] - maskOffY);
        maskOrigin = LoadAcc<const uint8_t*>(maskAcc, kAccOffAlphaPtr);
        if (!maskOrigin) return true;
        maskStride = LoadAcc<int32_t>(maskAcc, kAccOffAlphaStride);
    }

    const int32_t dstStep   = LoadAcc<int32_t>(dstAcc, kAccOffColorStep);
    const int32_t dstStride = LoadAcc<int32_t>(dstAcc, kAccOffColorStride);
    const int32_t delStride = LoadAcc<int32_t>(deltaAcc, kAccOffColorStride);
    if (dstStep != 8) return false;

    st.setPos(dstAcc, rect[0], rect[1]);
    st.setPos(prevAcc, rect[0], rect[1]);
    auto* dstOrigin = LoadAcc<uint8_t*>(dstAcc, kAccOffColorPtr);
    const auto* delOrigin = LoadAcc<const uint8_t*>(deltaAcc, kAccOffColorPtr);
    if (!dstOrigin || !delOrigin) return true;

    T0TileCache t0{};
    t0.Init(prevAcc, st.setPos);

    constexpr int32_t kBlock = 64;
    for (int32_t by = ry0; by < ry1; by += kBlock) {
        const int32_t byEnd = (std::min)(by + kBlock, ry1);
        for (int32_t bx = rx0; bx < rx1; bx += kBlock) {
            const int32_t bxEnd = (std::min)(bx + kBlock, rx1);
            for (int32_t y = by; y < byEnd; ++y) {
                const ptrdiff_t dyOff = ptrdiff_t(y - ry0);
                uint8_t* dRow = dstOrigin + dyOff * dstStride;
                const uint8_t* sRow = delOrigin + dyOff * ptrdiff_t(stepScale) * delStride;
                const uint8_t* mRow = maskOrigin ? (maskOrigin + dyOff * maskStride) : nullptr;

                for (int32_t x = bx; x < bxEnd; ++x) {
                    const ptrdiff_t lx = ptrdiff_t(x - rx0);
                    uint8_t m = 255u;
                    if (mRow) {
                        m = mRow[lx];
                        if (m == 0u) continue;
                    }
                    const auto* sp = reinterpret_cast<const int32_t*>(sRow + lx * ptrdiff_t(stepScale) * 8);
                    int64_t dx = (scaleDown > 1) ? int64_t(sp[0] / scaleDown) : int64_t(sp[0]);
                    int64_t dy = (scaleDown > 1) ? int64_t(sp[1] / scaleDown) : int64_t(sp[1]);
                    auto* dp = reinterpret_cast<int32_t*>(dRow + lx * 8);

                    if (dx == 0 && dy == 0) {
                        if (!t0.Contains(x, y)) t0.ReloadAt(x, y);
                        else ++t0.hits;
                        if (t0.hasColor) {
                            const ptrdiff_t slx = t0.valid ? ptrdiff_t(x - t0.tileL) : 0;
                            const ptrdiff_t sly = t0.valid ? ptrdiff_t(y - t0.tileT) : 0;
                            const auto* pp = reinterpret_cast<const int32_t*>(
                                t0.valid ? (t0.colorBase + sly * t0.colorStride + slx * 8) : t0.colorBase);
                            dp[0] = pp[0];
                            dp[1] = pp[1];
                        } else {
                            dp[0] = 0;
                            dp[1] = 0;
                        }
                        continue;
                    }

                    if (m < 255u) {
                        dx = (dx * int64_t(m)) / 255;
                        dy = (dy * int64_t(m)) / 255;
                    }
                    const int32_t sx = x + LiqRoundDiv256_64(dx);
                    const int32_t sy = y + LiqRoundDiv256_64(dy);
                    if (!t0.Contains(sx, sy)) t0.ReloadAt(sx, sy);
                    else ++t0.hits;
                    if (t0.hasColor) {
                        const ptrdiff_t slx = t0.valid ? ptrdiff_t(sx - t0.tileL) : 0;
                        const ptrdiff_t sly = t0.valid ? ptrdiff_t(sy - t0.tileT) : 0;
                        const auto* pp = reinterpret_cast<const int32_t*>(
                            t0.valid ? (t0.colorBase + sly * t0.colorStride + slx * 8) : t0.colorBase);
                        dx += pp[0];
                        dy += pp[1];
                    }
                    constexpr int64_t kMaxDisp = 0x7fff0000LL;
                    constexpr int64_t kMinDisp = -0x7fff0000LL;
                    if (dx > kMaxDisp) dx = kMaxDisp;
                    else if (dx < kMinDisp) dx = kMinDisp;
                    if (dy > kMaxDisp) dy = kMaxDisp;
                    else if (dy < kMinDisp) dy = kMinDisp;
                    dp[0] = static_cast<int32_t>(dx);
                    dp[1] = static_cast<int32_t>(dy);
                }
            }
        }
    }

    st.t0TileHits.fetch_add(t0.hits, std::memory_order_relaxed);
    st.t0TileMisses.fetch_add(t0.misses, std::memory_order_relaxed);
    st.pixelsWarped.fetch_add(uint64_t(rx1 - rx0) * uint64_t(ry1 - ry0), std::memory_order_relaxed);
    return true;
}

// ============================================================================
// MinHook Detours (with atomic in-flight counter + VRAM barrier coherence)
// ============================================================================
struct InFlightGuard {
    std::atomic<uint32_t>& counter;
    explicit InFlightGuard(std::atomic<uint32_t>& c) noexcept : counter(c) {
        counter.fetch_add(1, std::memory_order_acq_rel);
    }
    ~InFlightGuard() noexcept {
        counter.fetch_sub(1, std::memory_order_acq_rel);
    }
};

__declspec(noinline)
void DetourLiqWarpBilinear(void* dstAcc, void* dispAcc, void* srcAcc, const int32_t* rect) {
    auto& st = State();
    InFlightGuard guard(st.inFlight);
    if (!st.enabled.load(std::memory_order_acquire) || !dstAcc || !dispAcc || !srcAcc || !rect ||
        !st.setPos || !st.getFillAlpha) {
        if (st.origWarpBilinear) st.origWarpBilinear(dstAcc, dispAcc, srcAcc, rect);
        return;
    }
    if (BrushLabVramHost::HasDirtyTiles()) {
        BrushLabVramHost::FlushAllAndEvict();
    }

    const int32_t aStep = LoadAcc<int32_t>(dstAcc, kAccOffAlphaStep);
    const int32_t cStep = LoadAcc<int32_t>(dstAcc, kAccOffColorStep);
    const int32_t dStep = LoadAcc<int32_t>(dispAcc, kAccOffColorStep);
    const uint32_t flags = LoadAcc<uint32_t>(dstAcc, kAccOffFlags);
    const uint32_t numCh = ((flags & 0x20u) != 0u) ? 3u : static_cast<uint32_t>(cStep);
    void* srcImg = LoadAcc<void*>(srcAcc, kAccOffImage);

    if (aStep != 1 || dStep != 8 || numCh > 4u || !srcImg) {
        st.fallbacks.fetch_add(1, std::memory_order_relaxed);
        st.origWarpBilinear(dstAcc, dispAcc, srcAcc, rect);
        return;
    }

    const uint8_t fillAlpha = static_cast<uint8_t>(st.getFillAlpha(srcImg) & 0xFFu);
    if (!TryWarpBilinearGpuImpl(dstAcc, dispAcc, srcAcc, rect, fillAlpha, st.setPos, /*forceGpu=*/false)) {
        WarpBilinearFastImpl(dstAcc, dispAcc, srcAcc, rect, fillAlpha, st.setPos, st.avx2Supported);
    }
    st.warpBilinearCalls.fetch_add(1, std::memory_order_relaxed);
}

__declspec(noinline)
void DetourLiqWarpNearest(void* dstAcc, void* dispAcc, void* srcAcc, const int32_t* rect) {
    auto& st = State();
    InFlightGuard guard(st.inFlight);
    if (!st.enabled.load(std::memory_order_acquire) || !dstAcc || !dispAcc || !srcAcc || !rect ||
        !st.setPos || !st.getFillAlpha) {
        if (st.origWarpNearest) st.origWarpNearest(dstAcc, dispAcc, srcAcc, rect);
        return;
    }
    if (BrushLabVramHost::HasDirtyTiles()) {
        BrushLabVramHost::FlushAllAndEvict();
    }

    const int32_t aStep = LoadAcc<int32_t>(dstAcc, kAccOffAlphaStep);
    const int32_t cStep = LoadAcc<int32_t>(dstAcc, kAccOffColorStep);
    const int32_t dStep = LoadAcc<int32_t>(dispAcc, kAccOffColorStep);
    void* srcImg = LoadAcc<void*>(srcAcc, kAccOffImage);

    if (dStep != 8 || !srcImg ||
        (aStep != 1 && aStep != 2 && aStep != 4) ||
        (cStep != 0 && cStep != 1 && cStep != 2 && cStep != 4 && cStep != 8)) {
        st.fallbacks.fetch_add(1, std::memory_order_relaxed);
        st.origWarpNearest(dstAcc, dispAcc, srcAcc, rect);
        return;
    }

    const uint32_t fillAlpha = st.getFillAlpha(srcImg);
    WarpNearestFastImpl(dstAcc, dispAcc, srcAcc, rect, fillAlpha, st.setPos, st.avx2Supported);
    st.warpNearestCalls.fetch_add(1, std::memory_order_relaxed);
}

__declspec(noinline)
void DetourLiqApplyNearest(void* self, void* dstAcc, void* deltaAcc, void* prevAcc,
                           void* maskAcc, const int32_t* rect, const int32_t* deltaRect,
                           int32_t scaleDown, int32_t scaleUp, int32_t maskOffX, int32_t maskOffY) {
    auto& st = State();
    InFlightGuard guard(st.inFlight);
    if (st.enabled.load(std::memory_order_acquire) &&
        TryApplyNearestFast(self, dstAcc, deltaAcc, prevAcc, maskAcc, rect, deltaRect,
                            scaleDown, scaleUp, maskOffX, maskOffY)) {
        st.applyNearestCalls.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    if (st.enabled.load(std::memory_order_acquire)) {
        st.fallbacks.fetch_add(1, std::memory_order_relaxed);
    }
    if (st.origApplyNearest) {
        st.origApplyNearest(self, dstAcc, deltaAcc, prevAcc, maskAcc, rect, deltaRect,
                            scaleDown, scaleUp, maskOffX, maskOffY);
    }
}

// ============================================================================
// Dynamic Zero-Hardcoded-RVA Semantic Resolver for PWLiquify (CSP 5.x & UDM 4.x)
// ============================================================================
struct PeView {
    const uint8_t* base = nullptr;
    size_t sizeImage = 0;
    uintptr_t textBegin = 0, textEnd = 0;
    uintptr_t rdataBegin = 0, rdataEnd = 0;
    uintptr_t dataBegin = 0, dataEnd = 0;
    uintptr_t pdataBegin = 0, pdataEnd = 0;
    bool isMapped = true; // true = loaded HMODULE, false = raw file buffer
    bool isPackedLayout = false;

    struct Sec { uint32_t vrva, vsz, roff, rsz, chars; char name[9]; };
    std::vector<Sec> secs;

    const uint8_t* PtrAtRva(uintptr_t rva, size_t len = 1) const noexcept {
        if (!base || rva + len < rva) return nullptr;
        if (isMapped) {
            if (rva + len > sizeImage) return nullptr;
            return base + rva;
        }
        for (const auto& s : secs) {
            if (rva >= s.vrva && rva + len <= s.vrva + s.rsz) {
                return base + s.roff + (rva - s.vrva);
            }
        }
        return nullptr;
    }
};

// Page-safe mapped memory scanner (prevents AV if a packer leaves uncommitted/NOACCESS pages).
static bool SafeFindBytesInBuffer(const uint8_t* ptr, size_t len, const uint8_t* pat, size_t patLen, size_t startOff, size_t& outOff) noexcept {
    if (!ptr || !pat || patLen == 0 || startOff + patLen > len) return false;
    __try {
        for (size_t i = startOff; i + patLen <= len; ++i) {
            if (std::memcmp(ptr + i, pat, patLen) == 0) {
                outOff = i;
                return true;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return false;
}

static bool SafeFindColInRdata(const uint8_t* rdataPtr, size_t rdataLen, uintptr_t rdataBegin, uintptr_t tdRva, uintptr_t& outColRva) noexcept {
    if (!rdataPtr || rdataLen < 24u) return false;
    __try {
        for (size_t i = 0; i + 24u <= rdataLen; i += 4u) {
            uint32_t d[6]{};
            std::memcpy(d, rdataPtr + i, sizeof(d));
            const uintptr_t curRva = rdataBegin + i;
            if (d[0] == 1u && d[1] == 0u && d[3] == tdRva && d[5] == curRva) {
                outColRva = curRva;
                return true;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return false;
}

static bool SafeFindU64InRdata(const uint8_t* rdataPtr, size_t rdataLen, uintptr_t rdataBegin, uint64_t expectedVal, uintptr_t& outVtRva) noexcept {
    if (!rdataPtr || rdataLen < 48u) return false;
    __try {
        for (size_t i = 0; i + 48u <= rdataLen; i += 8u) {
            uint64_t v = 0;
            std::memcpy(&v, rdataPtr + i, 8);
            if (v == expectedVal) {
                outVtRva = rdataBegin + i + 8u;
                return true;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return false;
}

bool ParsePeView(const uint8_t* base, size_t maxBytes, bool isMapped, PeView& out) noexcept {
    out = {};
    out.base = base;
    out.isMapped = isMapped;
    IMAGE_DOS_HEADER dos{};
    if (!SafeReadBytes(&dos, base, sizeof(dos)) || dos.e_magic != IMAGE_DOS_SIGNATURE) return false;
    if (dos.e_lfanew < 0x40 || dos.e_lfanew > 0x4000) return false;
    IMAGE_NT_HEADERS64 nt{};
    if (!SafeReadBytes(&nt, base + dos.e_lfanew, sizeof(nt)) || nt.Signature != IMAGE_NT_SIGNATURE ||
        nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        return false;
    }
    out.sizeImage = isMapped ? nt.OptionalHeader.SizeOfImage : maxBytes;
    const auto& exc = nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    out.pdataBegin = exc.VirtualAddress;
    out.pdataEnd   = exc.VirtualAddress + exc.Size;

    const uintptr_t secOff = uintptr_t(dos.e_lfanew) + sizeof(DWORD) + sizeof(IMAGE_FILE_HEADER) +
                             nt.FileHeader.SizeOfOptionalHeader;
    const uint16_t numSec = nt.FileHeader.NumberOfSections;
    if (numSec == 0 || numSec > 64) return false;
    for (uint16_t i = 0; i < numSec; ++i) {
        IMAGE_SECTION_HEADER sh{};
        if (!SafeReadBytes(&sh, base + secOff + size_t(i) * sizeof(sh), sizeof(sh))) return false;
        PeView::Sec sec{};
        sec.vrva = sh.VirtualAddress;
        sec.vsz = sh.Misc.VirtualSize;
        sec.roff = sh.PointerToRawData;
        sec.rsz = sh.SizeOfRawData;
        sec.chars = sh.Characteristics;
        std::memcpy(sec.name, sh.Name, 8);
        sec.name[8] = '\0';
        out.secs.push_back(sec);
        const uint32_t span = isMapped ? (std::max)(sh.Misc.VirtualSize, sh.SizeOfRawData)
                                       : (std::min)(sh.Misc.VirtualSize ? sh.Misc.VirtualSize : sh.SizeOfRawData, sh.SizeOfRawData);
        if (std::memcmp(sh.Name, ".text", 5) == 0 && sh.Name[5] == 0) {
            out.textBegin = sh.VirtualAddress;
            out.textEnd   = sh.VirtualAddress + span;
        } else if (std::memcmp(sh.Name, ".rdata", 6) == 0 && sh.Name[6] == 0) {
            out.rdataBegin = sh.VirtualAddress;
            out.rdataEnd   = sh.VirtualAddress + span;
        } else if (std::memcmp(sh.Name, ".data", 5) == 0 && sh.Name[5] == 0) {
            out.dataBegin = sh.VirtualAddress;
            out.dataEnd   = sh.VirtualAddress + span;
        }
    }

    // Packed MSVC x64 host fallback (e.g. CSP 5.1.0 where section names are stripped to '\0'):
    // Preserve MSVC layout order: sec[0] = .text (BaseOfCode), sec[1] = .rdata, sec[2] = .data,
    // excluding .rsrc/.reloc. Works identically in mapped unpacked memory and synthetic packed tests!
    if ((out.textEnd <= out.textBegin || out.rdataEnd <= out.rdataBegin) && !out.secs.empty()) {
        std::vector<std::pair<uintptr_t, uintptr_t>> unnamed;
        for (const auto& s : out.secs) {
            if (std::strcmp(s.name, ".rsrc") == 0 || std::strcmp(s.name, ".reloc") == 0) continue;
            const uint32_t span = isMapped ? (std::max)(s.vsz, s.rsz)
                                           : (std::min)(s.vsz ? s.vsz : s.rsz, s.rsz);
            if (s.vrva >= 0x1000u && span >= 0x1000u && uintptr_t(s.vrva) + span <= out.sizeImage) {
                unnamed.emplace_back(uintptr_t(s.vrva), uintptr_t(s.vrva) + span);
            }
        }
        if (unnamed.size() >= 2u) {
            out.isPackedLayout = true;
            if (out.textEnd <= out.textBegin) {
                // Prefer section matching OptionalHeader.BaseOfCode when present.
                size_t textIdx = 0;
                for (size_t i = 0; i < unnamed.size(); ++i) {
                    if (unnamed[i].first == nt.OptionalHeader.BaseOfCode) { textIdx = i; break; }
                }
                out.textBegin = unnamed[textIdx].first;
                out.textEnd   = unnamed[textIdx].second;
            }
            if (out.rdataEnd <= out.rdataBegin) {
                for (const auto& r : unnamed) {
                    if (r.first >= out.textEnd) {
                        out.rdataBegin = r.first;
                        out.rdataEnd   = r.second;
                        break;
                    }
                }
            }
            if (out.dataEnd <= out.dataBegin) {
                for (const auto& r : unnamed) {
                    if (r.first >= out.rdataEnd) {
                        out.dataBegin = r.first;
                        out.dataEnd   = r.second;
                        break;
                    }
                }
            }
        }
    }
    return out.textEnd > out.textBegin && out.rdataEnd > out.rdataBegin && out.pdataEnd > out.pdataBegin;
}

// Verify 1-instruction getter: mov rax/eax, [rcx + disp] ; ret
bool ReadGetterDisp(const PeView& pe, uintptr_t rva, uint32_t& outDisp, bool& outIs64) noexcept {
    uint8_t b[12]{};
    const uint8_t* p = pe.PtrAtRva(rva, sizeof(b));
    if (!p || !SafeReadBytes(b, p, sizeof(b))) return false;
    size_t idx = 0;
    outIs64 = false;
    if (b[idx] == 0x48u) { outIs64 = true; ++idx; }
    if (b[idx] != 0x8bu) return false;
    ++idx;
    const uint8_t modrm = b[idx++];
    if ((modrm & 0x3fu) == 0x01u && (modrm & 0xc0u) == 0x40u) { // [rcx + disp8]
        outDisp = b[idx++];
        return b[idx] == 0xc3u;
    }
    if ((modrm & 0x3fu) == 0x01u && (modrm & 0xc0u) == 0x80u) { // [rcx + disp32]
        std::memcpy(&outDisp, b + idx, 4);
        idx += 4;
        return b[idx] == 0xc3u;
    }
    return false;
}

bool ContainsBytes(const uint8_t* hay, size_t hayLen, const uint8_t* pat, size_t patLen) noexcept {
    if (patLen == 0 || patLen > hayLen) return false;
    for (size_t i = 0; i + patLen <= hayLen; ++i) {
        if (std::memcmp(hay + i, pat, patLen) == 0) return true;
    }
    return false;
}

ResolvedTargets ResolveFromPeView(const PeView& pe) noexcept {
    ResolvedTargets res{};
    if (!pe.base || pe.rdataEnd <= pe.rdataBegin) return res;

    // Step 1: Locate ".?AVPWLiquify@Planeswalker@@" TypeDescriptor (lives in .data on MSVC x64; fallback .rdata)
    static constexpr char kRtti[] = ".?AVPWLiquify@Planeswalker@@";
    constexpr size_t kRttiLen = sizeof(kRtti); // includes NUL
    const uint8_t* rdataPtr = pe.PtrAtRva(pe.rdataBegin, pe.rdataEnd - pe.rdataBegin);
    if (!rdataPtr) return res;
    const size_t rdataLen = pe.rdataEnd - pe.rdataBegin;

    auto findTdInRange = [&](uintptr_t secBegin, uintptr_t secEnd) -> uintptr_t {
        if (secEnd <= secBegin) return 0;
        const size_t len = secEnd - secBegin;
        const uint8_t* ptr = pe.PtrAtRva(secBegin, len);
        if (!ptr) return 0;
        size_t hitOff = 0;
        if (SafeFindBytesInBuffer(ptr, len, reinterpret_cast<const uint8_t*>(kRtti), kRttiLen, 0x10u, hitOff)) {
            return secBegin + hitOff - 0x10u;
        }
        return 0;
    };

    uintptr_t tdRva = findTdInRange(pe.dataBegin, pe.dataEnd);
    if (!tdRva) tdRva = findTdInRange(pe.rdataBegin, pe.rdataEnd);
    if (!tdRva && pe.isPackedLayout) {
        for (const auto& s : pe.secs) {
            if (std::strcmp(s.name, ".rsrc") == 0 || std::strcmp(s.name, ".reloc") == 0) continue;
            const uint32_t span = pe.isMapped ? (std::max)(s.vsz, s.rsz)
                                              : (std::min)(s.vsz ? s.vsz : s.rsz, s.rsz);
            if (s.vrva < 0x1000u || span < 0x1000u || uintptr_t(s.vrva) == pe.textBegin) continue;
            tdRva = findTdInRange(s.vrva, uintptr_t(s.vrva) + span);
            if (tdRva) break;
        }
    }
    if (!tdRva) return res;

    // Step 2: Locate MSVC x64 CompleteObjectLocator (sig=1, off=0, pTD=tdRva, pSelf=colRva)
    uintptr_t colRva = 0;
    if (!SafeFindColInRdata(rdataPtr, rdataLen, pe.rdataBegin, tdRva, colRva)) {
        return res;
    }

    // Step 3: Locate vtable pointer right after ptr to COL in .rdata
    // Note: in mapped image, pointer is (base + colRva); in raw PE file, pointer is (ImageBase + colRva).
    uint64_t expectedColVa = 0;
    if (pe.isMapped) {
        expectedColVa = reinterpret_cast<uintptr_t>(pe.base) + colRva;
    } else {
        IMAGE_DOS_HEADER dos{};
        IMAGE_NT_HEADERS64 nt{};
        SafeReadBytes(&dos, pe.base, sizeof(dos));
        SafeReadBytes(&nt, pe.base + dos.e_lfanew, sizeof(nt));
        expectedColVa = nt.OptionalHeader.ImageBase + colRva;
    }

    uintptr_t vtRva = 0;
    if (!SafeFindU64InRdata(rdataPtr, rdataLen, pe.rdataBegin, expectedColVa, vtRva)) {
        return res;
    }
    res.vtableRva = vtRva;

    uint64_t v4Va = 0;
    const uint8_t* v4Ptr = pe.PtrAtRva(vtRva + 4u * 8u, 8);
    if (!v4Ptr || !SafeReadBytes(&v4Va, v4Ptr, 8)) return res;
    const uint64_t imgBase = pe.isMapped ? reinterpret_cast<uintptr_t>(pe.base) : (expectedColVa - colRva);
    if (v4Va <= imgBase + pe.textBegin || v4Va >= imgBase + pe.textEnd) return res;
    res.vtableSlot4Rva = static_cast<uintptr_t>(v4Va - imgBase);

    // Step 4: Scan .pdata runtime function entries in [v4 - 0x9000, v4) for LiqWarpNearest,
    // LiqWarpBilinear, and LiqApplyNearest!
    const size_t pdataBytes = pe.pdataEnd - pe.pdataBegin;
    const uint8_t* pdataPtr = pe.PtrAtRva(pe.pdataBegin, pdataBytes);
    if (!pdataPtr) return res;
    const size_t nFuncs = pdataBytes / 12u;

    struct FuncEntry { uint32_t b, e; };
    std::vector<FuncEntry> nearFuncs;
    const uintptr_t winLo = (res.vtableSlot4Rva > 0x9000u) ? (res.vtableSlot4Rva - 0x9000u) : pe.textBegin;
    const uintptr_t winHi = res.vtableSlot4Rva;
    for (size_t i = 0; i < nFuncs; ++i) {
        uint32_t rf[3]{};
        if (!SafeReadBytes(rf, pdataPtr + i * 12u, 12u)) break;
        if (rf[0] >= winLo && rf[0] < winHi && rf[1] > rf[0]) {
            nearFuncs.push_back({rf[0], rf[1]});
        }
    }

    auto collectDirectCalls = [&](uintptr_t b, uintptr_t e) -> std::vector<uintptr_t> {
        std::vector<uintptr_t> calls;
        const size_t sz = e - b;
        const uint8_t* p = pe.PtrAtRva(b, sz);
        if (!p) return calls;
        for (size_t i = 0; i + 5u <= sz; ++i) {
            if (p[i] == 0xe8u) {
                int32_t rel = 0;
                std::memcpy(&rel, p + i + 1u, 4);
                const int64_t tgt = int64_t(b + i + 5u) + int64_t(rel);
                if (tgt >= int64_t(pe.textBegin) && tgt < int64_t(pe.textEnd)) {
                    calls.push_back(static_cast<uintptr_t>(tgt));
                }
            }
        }
        return calls;
    };

    // 4A. Locate LiqWarpNearest: 500..850 B function containing 0xffffff01 (round-div-256)
    // and verified 1-instruction PWVOffscreenAccessor getters (+0x58, +0x60, +0xa0, +0x98, +0x9c, +0x94, +0x08)!
    static constexpr uint8_t kRoundMask[4] = {0x01u, 0xffu, 0xffu, 0xffu}; // 0xffffff01
    uintptr_t nearestCand = 0;
    uint32_t nearestHits = 0;
    size_t nearestIdx = 0;
    uintptr_t setPosCand = 0;
    uintptr_t fillAlphaCand = 0;

    for (size_t idx = 0; idx < nearFuncs.size(); ++idx) {
        const auto& f = nearFuncs[idx];
        const size_t sz = f.e - f.b;
        if (sz < 480u || sz > 900u) continue;
        const uint8_t* code = pe.PtrAtRva(f.b, sz);
        if (!code || !ContainsBytes(code, sz, kRoundMask, sizeof(kRoundMask))) continue;

        const auto calls = collectDirectCalls(f.b, f.e);
        if (calls.size() < 11u) continue;

        // Verify the initial getter calls match exact PWVOffscreenAccessor offsets!
        bool gotAlphaPtr = false, gotColorPtr = false, gotAStride = false, gotCStride = false;
        bool gotAStep = false, gotCStep = false, gotImg = false;
        uintptr_t candFill = 0, candSetPos = 0;
        for (size_t ci = 0; ci < calls.size(); ++ci) {
            uint32_t disp = 0;
            bool is64 = false;
            if (ReadGetterDisp(pe, calls[ci], disp, is64)) {
                if (is64 && disp == kAccOffAlphaPtr) gotAlphaPtr = true;
                else if (is64 && disp == kAccOffColorPtr) gotColorPtr = true;
                else if (!is64 && disp == kAccOffAlphaStride) gotAStride = true;
                else if (!is64 && disp == kAccOffColorStride) gotCStride = true;
                else if (!is64 && disp == kAccOffAlphaStep) gotAStep = true;
                else if (!is64 && disp == kAccOffColorStep) gotCStep = true;
                else if (is64 && disp == kAccOffImage) {
                    gotImg = true;
                    if (ci + 1u < calls.size()) candFill = calls[ci + 1u];
                }
            } else if (gotImg && !candSetPos && ci > 8u) {
                // First non-getter call in the inner loop (after GetImage/GetFillAlpha) is SetPos(0x34598e0)!
                const uint8_t* sp = pe.PtrAtRva(calls[ci], 0x30u);
                static constexpr uint8_t kSetPosSub[4] = {0x48u, 0x83u, 0xecu, 0x38u};
                if (sp && std::memcmp(sp, kSetPosSub, 4) == 0) {
                    candSetPos = calls[ci];
                }
            }
        }
        if (gotAlphaPtr && gotColorPtr && gotAStride && gotCStride &&
            gotAStep && gotCStep && gotImg && candSetPos && candFill) {
            nearestCand = f.b;
            nearestIdx = idx;
            setPosCand = candSetPos;
            fillAlphaCand = candFill;
            ++nearestHits;
        }
    }
    if (nearestHits != 1u) return res;
    res.warpNearestRva = nearestCand;
    res.setPosRva = setPosCand;
    res.getFillAlphaRva = fillAlphaCand;

    // 4B. Locate LiqWarpBilinear right before LiqWarpNearest:
    // 2 contiguous .pdata chunks (entry ~220..360 B + loop ~1500..2400 B with pmulld `66 0f 38 40` + GetFlags +0x80).
    static constexpr uint8_t kPmulld[4] = {0x66u, 0x0fu, 0x38u, 0x40u};
    bool flagsVerified = false;
    for (size_t idx = (nearestIdx > 6 ? nearestIdx - 6 : 0); idx < nearestIdx; ++idx) {
        const auto& loopF = nearFuncs[idx];
        const size_t loopSz = loopF.e - loopF.b;
        if (loopSz < 1400u || loopSz > 2600u || idx == 0) continue;
        const uint8_t* loopCode = pe.PtrAtRva(loopF.b, loopSz);
        if (!loopCode || !ContainsBytes(loopCode, loopSz, kPmulld, sizeof(kPmulld))) continue;
        const auto& entryF = nearFuncs[idx - 1u];
        if (entryF.e != loopF.b) continue;
        // Verify entry chunk calls GetFlags (+0x80) and SetPos matches setPosCand!
        const auto entryCalls = collectDirectCalls(entryF.b, entryF.e);
        bool gotFlags = false;
        for (uintptr_t c : entryCalls) {
            uint32_t disp = 0; bool is64 = false;
            if (ReadGetterDisp(pe, c, disp, is64) && !is64 && disp == kAccOffFlags) {
                gotFlags = true;
            }
        }
        const auto loopCalls = collectDirectCalls(loopF.b, loopF.e);
        uint32_t spCount = 0;
        for (uintptr_t c : loopCalls) {
            if (c == setPosCand) ++spCount;
        }
        if (gotFlags && spCount >= 4u) {
            res.warpBilinearRva = entryF.b;
            flagsVerified = true;
            break;
        }
    }

    // 4C. Locate LiqApplyNearest: 3 contiguous .pdata chunks (entry ~50..120 B, mid ~280..450 B, loop ~600..900 B)
    // right before vtable[4], verified by magic 0x8080808080808081 & 0x7fff0000 clamp & SetPos calls!
    static constexpr uint8_t kDiv255Magic[8] = {0x81u, 0x80u, 0x80u, 0x80u, 0x80u, 0x80u, 0x80u, 0x80u};
    static constexpr uint8_t kClampMax[4]    = {0x00u, 0x00u, 0xffu, 0x7fu}; // 0x7fff0000
    for (size_t idx = (nearFuncs.size() > 8 ? nearFuncs.size() - 8 : 2); idx < nearFuncs.size(); ++idx) {
        if (idx < 2) continue;
        const auto& loopF  = nearFuncs[idx];
        const auto& midF   = nearFuncs[idx - 1u];
        const auto& entryF = nearFuncs[idx - 2u];
        if (entryF.e != midF.b || midF.e != loopF.b) continue;
        const size_t loopSz = loopF.e - loopF.b;
        if (loopSz < 550u || loopSz > 950u) continue;
        const uint8_t* loopCode = pe.PtrAtRva(loopF.b, loopSz);
        if (!loopCode) continue;
        if (ContainsBytes(loopCode, loopSz, kDiv255Magic, sizeof(kDiv255Magic)) &&
            ContainsBytes(loopCode, loopSz, kClampMax, sizeof(kClampMax))) {
            // Confirm entryF calls GetTileBase (+0x50) and setPosCand
            const auto eCalls = collectDirectCalls(entryF.b, entryF.e);
            bool hasSp = false, hasTb = false;
            for (uintptr_t c : eCalls) {
                if (c == setPosCand) hasSp = true;
                uint32_t disp = 0; bool is64 = false;
                if (ReadGetterDisp(pe, c, disp, is64) && is64 && disp == kAccOffTileBase) hasTb = true;
            }
            if (hasSp && hasTb) {
                res.applyNearestRva = entryF.b;
                break;
            }
        }
    }

    res.layoutVerified = (res.warpNearestRva != 0 && res.warpBilinearRva != 0 && flagsVerified);
    return res;
}

} // namespace

ResolvedTargets ResolveTargets(uintptr_t hostBase) noexcept {
    if (!hostBase) return {};
    PeView pe{};
    if (!ParsePeView(reinterpret_cast<const uint8_t*>(hostBase), 0, true, pe)) return {};
    return ResolveFromPeView(pe);
}

bool Install(uintptr_t verifiedHostBase) noexcept {
    auto& st = State();
    std::lock_guard<std::mutex> lock(st.mutex);
    if (st.installed) return true;
    if (!verifiedHostBase) return false;

    st.avx2Supported = DetectAvx2Cpu();
    const ResolvedTargets rt = ResolveTargets(verifiedHostBase);
    st.layoutVerified = rt.layoutVerified;
    if (!rt.layoutVerified || !rt.setPosRva || !rt.getFillAlphaRva) {
        return false;
    }

    st.setPos = reinterpret_cast<SetPosFn>(verifiedHostBase + rt.setPosRva);
    st.getFillAlpha = reinterpret_cast<GetFillAlphaFn>(verifiedHostBase + rt.getFillAlphaRva);

    uint32_t mask = 0u;
    if (rt.warpNearestRva) {
        void* tgt = reinterpret_cast<void*>(verifiedHostBase + rt.warpNearestRva);
        if (MH_CreateHook(tgt, reinterpret_cast<void*>(&DetourLiqWarpNearest),
                          reinterpret_cast<void**>(&st.origWarpNearest)) == MH_OK) {
            st.targetWarpNearest = tgt;
            mask |= 1u;
        }
    }
    if (rt.warpBilinearRva) {
        void* tgt = reinterpret_cast<void*>(verifiedHostBase + rt.warpBilinearRva);
        if (MH_CreateHook(tgt, reinterpret_cast<void*>(&DetourLiqWarpBilinear),
                          reinterpret_cast<void**>(&st.origWarpBilinear)) == MH_OK) {
            st.targetWarpBilinear = tgt;
            mask |= 2u;
        }
    }
    if (rt.applyNearestRva) {
        void* tgt = reinterpret_cast<void*>(verifiedHostBase + rt.applyNearestRva);
        if (MH_CreateHook(tgt, reinterpret_cast<void*>(&DetourLiqApplyNearest),
                          reinterpret_cast<void**>(&st.origApplyNearest)) == MH_OK) {
            st.targetApplyNearest = tgt;
            mask |= 4u;
        }
    }
    if (mask == 0u) return false;

    st.resolvedMask = mask;
    st.installed = true;

    // Enable immediately unless sentinel DISABLE_LIQUIFY exists
    wchar_t localApp[MAX_PATH]{};
    bool disableBySentinel = false;
    if (GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, MAX_PATH) > 0) {
        wchar_t path[MAX_PATH]{};
        swprintf_s(path, L"%s\\CSPPlus\\DISABLE_LIQUIFY", localApp);
        if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) {
            disableBySentinel = true;
        }
    }
    if (!disableBySentinel) {
        if (st.targetWarpNearest) MH_QueueEnableHook(st.targetWarpNearest);
        if (st.targetWarpBilinear) MH_QueueEnableHook(st.targetWarpBilinear);
        if (st.targetApplyNearest) MH_QueueEnableHook(st.targetApplyNearest);
        if (MH_ApplyQueued() == MH_OK) {
            st.enabled.store(true, std::memory_order_release);
        }
    }
    return true;
}

bool SetEnabled(bool on) noexcept {
    auto& st = State();
    std::lock_guard<std::mutex> lock(st.mutex);
    if (!st.installed) return false;
    const bool prev = st.enabled.load(std::memory_order_acquire);
    if (prev == on) return true;

    if (!on) {
        st.enabled.store(false, std::memory_order_release);
        // Drain any active warp calls cleanly before disabling hooks
        for (int spin = 0; spin < 2000 && st.inFlight.load(std::memory_order_acquire) != 0; ++spin) {
            Sleep(0);
        }
        if (st.targetWarpNearest) MH_QueueDisableHook(st.targetWarpNearest);
        if (st.targetWarpBilinear) MH_QueueDisableHook(st.targetWarpBilinear);
        if (st.targetApplyNearest) MH_QueueDisableHook(st.targetApplyNearest);
        return MH_ApplyQueued() == MH_OK;
    }

    if (st.targetWarpNearest) MH_QueueEnableHook(st.targetWarpNearest);
    if (st.targetWarpBilinear) MH_QueueEnableHook(st.targetWarpBilinear);
    if (st.targetApplyNearest) MH_QueueEnableHook(st.targetApplyNearest);
    if (MH_ApplyQueued() != MH_OK) return false;
    st.enabled.store(true, std::memory_order_release);
    return true;
}

bool Enabled() noexcept {
    return State().enabled.load(std::memory_order_acquire);
}

void Shutdown() noexcept {
    SetEnabled(false);
    auto& st = State();
    std::lock_guard<std::mutex> lock(st.mutex);
    if (!st.installed) return;
    if (st.targetWarpNearest) MH_RemoveHook(st.targetWarpNearest);
    if (st.targetWarpBilinear) MH_RemoveHook(st.targetWarpBilinear);
    if (st.targetApplyNearest) MH_RemoveHook(st.targetApplyNearest);
    st.targetWarpNearest = nullptr;
    st.targetWarpBilinear = nullptr;
    st.targetApplyNearest = nullptr;
    st.installed = false;
}

Status GetStatus() noexcept {
    auto& st = State();
    Status s{};
    s.installed = st.installed;
    s.enabled = st.enabled.load(std::memory_order_acquire);
    s.avx2Supported = st.avx2Supported;
    s.gpuReady = BrushLabVramHost::GetStatus().ready;
    s.layoutVerified = st.layoutVerified;
    s.resolvedMask = st.resolvedMask;
    s.warpBilinearCalls = st.warpBilinearCalls.load(std::memory_order_relaxed);
    s.warpNearestCalls = st.warpNearestCalls.load(std::memory_order_relaxed);
    s.applyNearestCalls = st.applyNearestCalls.load(std::memory_order_relaxed);
    s.gpuWarpCalls = st.gpuWarpCalls.load(std::memory_order_relaxed);
    s.pixelsWarped = st.pixelsWarped.load(std::memory_order_relaxed);
    s.t0TileHits = st.t0TileHits.load(std::memory_order_relaxed);
    s.t0TileMisses = st.t0TileMisses.load(std::memory_order_relaxed);
    s.fallbacks = st.fallbacks.load(std::memory_order_relaxed);
    return s;
}

void Write(FILE* f) noexcept {
    if (!f) return;
    const Status s = GetStatus();
    std::fprintf(f,
        "{\"installed\":%s,\"enabled\":%s,\"avx2\":%s,\"gpu_ready\":%s,\"layout_ok\":%s,\"mask\":%u,"
        "\"warp_bilinear\":%llu,\"warp_nearest\":%llu,\"apply_nearest\":%llu,\"gpu_warps\":%llu,"
        "\"pixels\":%llu,\"t0_hits\":%llu,\"t0_misses\":%llu,\"fallbacks\":%llu}",
        s.installed ? "true" : "false", s.enabled ? "true" : "false",
        s.avx2Supported ? "true" : "false", s.gpuReady ? "true" : "false",
        s.layoutVerified ? "true" : "false", s.resolvedMask,
        static_cast<unsigned long long>(s.warpBilinearCalls),
        static_cast<unsigned long long>(s.warpNearestCalls),
        static_cast<unsigned long long>(s.applyNearestCalls),
        static_cast<unsigned long long>(s.gpuWarpCalls),
        static_cast<unsigned long long>(s.pixelsWarped),
        static_cast<unsigned long long>(s.t0TileHits),
        static_cast<unsigned long long>(s.t0TileMisses),
        static_cast<unsigned long long>(s.fallbacks));
}

namespace TestApi {

ResolvedTargets ResolveFromPeBufferForTests(const uint8_t* imageBase, size_t imageSize) noexcept {
    if (!imageBase || imageSize < 0x1000) return {};
    PeView pe{};
    if (!ParsePeView(imageBase, imageSize, false, pe)) return {};
    return ResolveFromPeView(pe);
}

void WarpBilinearCpuRefForTests(
    void* dstAcc, void* dispAcc, void* srcAcc, const int32_t rect[4],
    uint8_t fillAlpha, SetPosFn setPos) noexcept
{
    auto* dA = LoadAcc<uint8_t*>(dstAcc, kAccOffAlphaPtr);
    auto* dC = LoadAcc<uint8_t*>(dstAcc, kAccOffColorPtr);
    const int32_t dAStr = LoadAcc<int32_t>(dstAcc, kAccOffAlphaStride);
    const int32_t dCStr = LoadAcc<int32_t>(dstAcc, kAccOffColorStride);
    const int32_t dCStep = LoadAcc<int32_t>(dstAcc, kAccOffColorStep);
    const uint32_t numCh = ((LoadAcc<uint32_t>(dstAcc, kAccOffFlags) & 0x20u) != 0u) ? 3u : uint32_t(dCStep);
    const auto* disp = LoadAcc<const uint8_t*>(dispAcc, kAccOffColorPtr);
    const int32_t dispStr = LoadAcc<int32_t>(dispAcc, kAccOffColorStride);

    auto sampleAt = [&](int32_t sx, int32_t sy, uint8_t& outA, uint8_t outC[4]) {
        setPos(srcAcc, sx, sy);
        const auto* ap = LoadAcc<const uint8_t*>(srcAcc, kAccOffAlphaPtr);
        outA = ap ? ap[0] : fillAlpha;
        if (outA != 0 && numCh > 0) {
            const auto* cp = LoadAcc<const uint8_t*>(srcAcc, kAccOffColorPtr);
            if (cp) {
                for (uint32_t ch = 0; ch < numCh; ++ch) outC[ch] = cp[ch];
            } else {
                for (uint32_t ch = 0; ch < numCh; ++ch) outC[ch] = 0;
            }
        }
    };

    for (int32_t y = rect[1]; y < rect[3]; ++y) {
        const ptrdiff_t dyOff = ptrdiff_t(y - rect[1]);
        for (int32_t x = rect[0]; x < rect[2]; ++x) {
            const ptrdiff_t lx = ptrdiff_t(x - rect[0]);
            const auto* dp = reinterpret_cast<const int32_t*>(disp + dyOff * dispStr + lx * 8);
            int32_t ix, fxI, iy, fyI;
            LiqFloorDiv256(dp[0], ix, fxI);
            LiqFloorDiv256(dp[1], iy, fyI);
            const uint32_t fx = uint32_t(fxI), fy = uint32_t(fyI);
            const uint32_t invFx = 256u - fx, invFy = 256u - fy;
            const int32_t sx = x + ix, sy = y + iy;

            uint32_t wSum = 0u, cSum[4]{0u, 0u, 0u, 0u};
            uint8_t a = 0u, c[4]{0u, 0u, 0u, 0u};
            sampleAt(sx, sy, a, c);
            if (a) { const uint32_t w = uint32_t(a) * invFy * invFx; wSum += w; for (uint32_t ch = 0; ch < numCh; ++ch) cSum[ch] += uint32_t(c[ch]) * w; }
            if (fx) { sampleAt(sx + 1, sy, a, c); if (a) { const uint32_t w = uint32_t(a) * invFy * fx; wSum += w; for (uint32_t ch = 0; ch < numCh; ++ch) cSum[ch] += uint32_t(c[ch]) * w; } }
            if (fy) {
                sampleAt(sx, sy + 1, a, c);
                if (a) { const uint32_t w = uint32_t(a) * fy * invFx; wSum += w; for (uint32_t ch = 0; ch < numCh; ++ch) cSum[ch] += uint32_t(c[ch]) * w; }
                if (fx) { sampleAt(sx + 1, sy + 1, a, c); if (a) { const uint32_t w = uint32_t(a) * fy * fx; wSum += w; for (uint32_t ch = 0; ch < numCh; ++ch) cSum[ch] += uint32_t(c[ch]) * w; } }
            }
            uint8_t* dc = dC ? (dC + dyOff * dCStr + lx * dCStep) : nullptr;
            if (wSum == 0u) {
                dA[dyOff * dAStr + lx] = 0u;
                if (dc) for (uint32_t ch = 0; ch < numCh; ++ch) dc[ch] = 0xFFu;
            } else {
                dA[dyOff * dAStr + lx] = static_cast<uint8_t>(wSum >> 16);
                if (dc) for (uint32_t ch = 0; ch < numCh; ++ch) dc[ch] = static_cast<uint8_t>(cSum[ch] / wSum);
            }
        }
    }
}

void WarpBilinearFastForTests(
    void* dstAcc, void* dispAcc, void* srcAcc, const int32_t rect[4],
    uint8_t fillAlpha, SetPosFn setPos, bool forceScalar) noexcept
{
    WarpBilinearFastImpl(dstAcc, dispAcc, srcAcc, rect, fillAlpha, setPos,
                         !forceScalar && DetectAvx2Cpu());
}

bool WarpBilinearGpuForTests(
    void* dstAcc, void* dispAcc, void* srcAcc, const int32_t rect[4],
    uint8_t fillAlpha, SetPosFn setPos) noexcept
{
    return TryWarpBilinearGpuImpl(dstAcc, dispAcc, srcAcc, rect, fillAlpha, setPos, /*forceGpu=*/true);
}

void WarpNearestCpuRefForTests(
    void* dstAcc, void* dispAcc, void* srcAcc, const int32_t rect[4],
    uint32_t fillAlpha, SetPosFn setPos) noexcept
{
    auto* dA = LoadAcc<uint8_t*>(dstAcc, kAccOffAlphaPtr);
    auto* dC = LoadAcc<uint8_t*>(dstAcc, kAccOffColorPtr);
    const int32_t dAStr = LoadAcc<int32_t>(dstAcc, kAccOffAlphaStride);
    const int32_t dCStr = LoadAcc<int32_t>(dstAcc, kAccOffColorStride);
    const int32_t dAStep = LoadAcc<int32_t>(dstAcc, kAccOffAlphaStep);
    const int32_t dCStep = LoadAcc<int32_t>(dstAcc, kAccOffColorStep);
    const auto* disp = LoadAcc<const uint8_t*>(dispAcc, kAccOffColorPtr);
    const int32_t dispStr = LoadAcc<int32_t>(dispAcc, kAccOffColorStride);

    for (int32_t y = rect[1]; y < rect[3]; ++y) {
        const ptrdiff_t dyOff = ptrdiff_t(y - rect[1]);
        for (int32_t x = rect[0]; x < rect[2]; ++x) {
            const ptrdiff_t lx = ptrdiff_t(x - rect[0]);
            const auto* dp = reinterpret_cast<const int32_t*>(disp + dyOff * dispStr + lx * 8);
            const int32_t sx = x + LiqRoundDiv256(dp[0]);
            const int32_t sy = y + LiqRoundDiv256(dp[1]);
            setPos(srcAcc, sx, sy);
            const auto* sa = LoadAcc<const uint8_t*>(srcAcc, kAccOffAlphaPtr);
            uint8_t* da = dA + dyOff * dAStr + lx * dAStep;
            if (!sa) {
                std::memcpy(da, &fillAlpha, static_cast<size_t>(dAStep));
            } else {
                std::memcpy(da, sa, static_cast<size_t>(dAStep));
                if (dCStep > 0 && dC) {
                    const auto* sc = LoadAcc<const uint8_t*>(srcAcc, kAccOffColorPtr);
                    if (sc) std::memcpy(dC + dyOff * dCStr + lx * dCStep, sc, static_cast<size_t>(dCStep));
                }
            }
        }
    }
}

void WarpNearestFastForTests(
    void* dstAcc, void* dispAcc, void* srcAcc, const int32_t rect[4],
    uint32_t fillAlpha, SetPosFn setPos, bool forceScalar) noexcept
{
    WarpNearestFastImpl(dstAcc, dispAcc, srcAcc, rect, fillAlpha, setPos,
                        !forceScalar && DetectAvx2Cpu());
}

bool ApplyNearestFastForTests(
    void* self, void* dstAcc, void* deltaAcc, void* prevAcc,
    void* maskAcc, const int32_t* rect, const int32_t* deltaRect,
    int32_t scaleDown, int32_t scaleUp, int32_t maskOffX, int32_t maskOffY,
    SetPosFn setPos) noexcept
{
    auto& st = State();
    const auto prevFn = st.setPos;
    st.setPos = setPos;
    const bool ok = TryApplyNearestFast(self, dstAcc, deltaAcc, prevAcc, maskAcc,
                                        rect, deltaRect, scaleDown, scaleUp, maskOffX, maskOffY);
    st.setPos = prevFn;
    return ok;
}

void ResetStatsForTests() noexcept {
    auto& st = State();
    st.warpBilinearCalls.store(0);
    st.warpNearestCalls.store(0);
    st.applyNearestCalls.store(0);
    st.gpuWarpCalls.store(0);
    st.pixelsWarped.store(0);
    st.t0TileHits.store(0);
    st.t0TileMisses.store(0);
    st.fallbacks.store(0);
}

} // namespace TestApi

} // namespace BrushLabLiquify
