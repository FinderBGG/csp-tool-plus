#include "VramHostEngine.h"
#include "VramHostProfile.h"
#include "VramDabDevice.h"
#include "WetMixPipeline.h"
#include "PassiveTelemetry.h"
#include <MinHook.h>

#pragma warning(push)
#pragma warning(disable:4458)
#include "region_tail_legacy/BrushGpuPinnedSource.h"
#include "region_tail_legacy/BrushGpuOwnedBatch.h"
#include "region_tail_legacy/BrushRowKernel.h"
#pragma warning(pop)

#include <windows.h>
#include <intrin.h>
#pragma comment(lib, "user32.lib")
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace BrushLabVramHost {
namespace {

using BrushLabR67Sampling::Load;
using BrushLabR67Sampling::Store;
using BrushLabR67Sampling::CtxOff;
using BrushLabR67Sampling::CtxLoad;
using BrushLabR67Sampling::CtxStore;
using BrushOwnedBatch::Range;
using BrushOwnedBatch::Span;
using BrushOwnedBatch::Overlap;

std::atomic<DabPollFn> gDabPollCb{nullptr};

// Decoupled Channel C ColorMix bridge aliases (implementation lives in WetMixPipeline.h).
inline uint32_t QueryCompanionColorMixPaintMode() noexcept { return BrushLabColorMix::QueryPaintMode(); }
inline void QueryCompanionColorMixStateV2(ColorMixMath::ColorMixBrushStateV2& out) noexcept { BrushLabColorMix::QueryStateV2(out); }
inline void QueryCompanionColorMixStateV3(ColorMixMath::ColorMixBrushStateExtV3& out) noexcept { BrushLabColorMix::QueryStateV3(out); }
inline uint32_t QueryActiveMaterialDefocusPct() noexcept { return BrushLabColorMix::QueryActiveMaterialDefocusPct(); }
inline float QueryActiveMixSoftness01(bool* outApplyMicroGlaze = nullptr, double* outInitSpacingD = nullptr) noexcept {
    return BrushLabColorMix::QueryActiveMixSoftness01(outApplyMicroGlaze, outInitSpacingD);
}

thread_local bool gInStrokeFlushFinish = false;

inline void NotifyCompanionBrushLabGpuActive(bool active) noexcept { BrushLabColorMix::NotifyBrushLabGpuActive(active); }
inline bool TryCompanionCpuColorMixStrokeToLayer(void* comp, const int32_t* rect) noexcept {
    return BrushLabColorMix::TryCpuColorMixStrokeToLayer(comp, rect);
}
inline bool PostApplyCompanionCpuNormTrans(void* comp, const int32_t* rect) noexcept {
    return BrushLabColorMix::PostApplyCpuNormTrans(comp, rect);
}
inline void NotifyCompanionColorMixStrokeEnd() noexcept { BrushLabColorMix::NotifyStrokeEnd(); }

// -----------------------------------------------------------------------------
// Tiny SEH leaf helpers (no C++ destructors inside __try blocks).
// -----------------------------------------------------------------------------
bool SafeCopyBytes(void* dst, const void* src, size_t bytes) noexcept {
    if (!dst || !src) return false;
    __try {
        std::memcpy(dst, src, bytes);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeMemEqual(const void* hostSrc, const void* localRef, size_t bytes) noexcept {
    if (!hostSrc || !localRef) return false;
    __try {
        return std::memcmp(hostSrc, localRef, bytes) == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeReadable(const void* ptr, size_t bytes) noexcept {
    if (!ptr || !bytes) return false;
    __try {
        const auto* p = static_cast<const volatile uint8_t*>(ptr);
        uint8_t acc = p[0];
        acc ^= p[bytes - 1];
        for (size_t off = 4096; off < bytes; off += 4096) acc ^= p[off];
        (void)acc;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

uintptr_t SafeLoadPtr(const void* addr, size_t offset = 0) noexcept {
    if (!addr) return 0;
    __try {
        uintptr_t v = 0;
        std::memcpy(&v, static_cast<const uint8_t*>(addr) + offset, sizeof(v));
        return v;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

int32_t SafeLoadI32(const void* addr, size_t offset = 0) noexcept {
    if (!addr) return 0;
    __try {
        int32_t v = 0;
        std::memcpy(&v, static_cast<const uint8_t*>(addr) + offset, sizeof(v));
        return v;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

bool SafeStoreI32(void* addr, size_t offset, int32_t value) noexcept {
    if (!addr) return false;
    __try {
        std::memcpy(static_cast<uint8_t*>(addr) + offset, &value, sizeof(value));
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeVerifyTilePin(const void* aBh, uintptr_t aBlk, uintptr_t aCtrl,
                       const void* gBh, uintptr_t gBlk, uintptr_t gCtrl) noexcept {
    if (!aBh || !aBlk || !aCtrl || !gBh || !gBlk || !gCtrl) return false;
    __try {
        uintptr_t curABlk = 0, curACtrl = 0, curGBlk = 0, curGCtrl = 0;
        int32_t aUses = 0, gUses = 0;
        std::memcpy(&curABlk, static_cast<const uint8_t*>(aBh), sizeof(curABlk));
        std::memcpy(&curACtrl, static_cast<const uint8_t*>(aBh) + 8, sizeof(curACtrl));
        if (curABlk != aBlk || curACtrl != aCtrl) return false;
        std::memcpy(&aUses, reinterpret_cast<const uint8_t*>(aCtrl) + 8, sizeof(aUses));
        if (aUses != 1) return false;
        std::memcpy(&curGBlk, static_cast<const uint8_t*>(gBh), sizeof(curGBlk));
        std::memcpy(&curGCtrl, static_cast<const uint8_t*>(gBh) + 8, sizeof(curGCtrl));
        if (curGBlk != gBlk || curGCtrl != gCtrl) return false;
        std::memcpy(&gUses, reinterpret_cast<const uint8_t*>(gCtrl) + 8, sizeof(gUses));
        return gUses == 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeVerifyWetTilePin(const void* wetBh, uintptr_t wetBlk, uintptr_t wetCtrl,
                          const void* maskBh, uintptr_t maskBlk, uintptr_t maskCtrl) noexcept {
    if (!wetBh || !wetBlk || !wetCtrl) return false;
    __try {
        uintptr_t curWBlk = 0, curWCtrl = 0;
        int32_t wUses = 0;
        std::memcpy(&curWBlk, static_cast<const uint8_t*>(wetBh), sizeof(curWBlk));
        std::memcpy(&curWCtrl, static_cast<const uint8_t*>(wetBh) + 8, sizeof(curWCtrl));
        if (curWBlk != wetBlk || curWCtrl != wetCtrl) return false;
        std::memcpy(&wUses, reinterpret_cast<const uint8_t*>(wetCtrl) + 8, sizeof(wUses));
        if (wUses != 1) return false;
        if (maskBh || maskBlk || maskCtrl) {
            if (!maskBh || !maskBlk || !maskCtrl) return false;
            uintptr_t curMBlk = 0, curMCtrl = 0;
            int32_t mUses = 0;
            std::memcpy(&curMBlk, static_cast<const uint8_t*>(maskBh), sizeof(curMBlk));
            std::memcpy(&curMCtrl, static_cast<const uint8_t*>(maskBh) + 8, sizeof(curMCtrl));
            if (curMBlk != maskBlk || curMCtrl != maskCtrl) return false;
            std::memcpy(&mUses, reinterpret_cast<const uint8_t*>(maskCtrl) + 8, sizeof(mUses));
            if (mUses != 1) return false;
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Fast 64-bit content hash (FNV-1a / Wyhash-inspired 64-bit mix) for GPU tip/paper cache keys.
uint64_t HashU32Buffer(const std::vector<uint32_t>& data) noexcept {
    uint64_t h = 0xcbf29ce484222325ULL ^ uint64_t(data.size());
    const uint32_t* p = data.data();
    size_t i = 0;
    const size_t n = data.size();
    for (; i + 1 < n; i += 2) {
        const uint64_t w = uint64_t(p[i]) | (uint64_t(p[i + 1]) << 32);
        h ^= w;
        h *= 0x100000001b3ULL;
    }
    if (i < n) {
        h ^= uint64_t(p[i]);
        h *= 0x100000001b3ULL;
    }
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdULL;
    h ^= h >> 33;
    return h ? h : 1ULL;
}

int64_t QpcNow() noexcept {
    LARGE_INTEGER q{};
    QueryPerformanceCounter(&q);
    return q.QuadPart;
}

// -----------------------------------------------------------------------------
// CSP 5.1.5 output & format readers (exact parity with BrushNativeBatch).
// -----------------------------------------------------------------------------
struct HostOutputTile {
    void* reader = nullptr;
    void* image = nullptr;
    const void* data = nullptr; // Raw PagedBlock buffer start (before plane offset)
    int32_t l = 0, t = 0, r = 0, b = 0;
    int32_t step = 0, pitch = 0, plane = 0;
    int32_t tileIdx = -1;
    Range span{};
    void* row = nullptr;
    void* blockHandle = nullptr; // TileRecord + 0x38 (std::shared_ptr<PagedBlock>)
    uintptr_t pagedBlock = 0;    // *(PagedBlock**)blockHandle
    uintptr_t ctrlBlock = 0;     // _Ref_count_base*
    int32_t sharedUses = 0;      // _Ref_count_base::_Uses

    bool Read(void* pointer, bool color, int32_t x, int32_t end, int32_t y) noexcept {
        if (!pointer) return false;
        reader = pointer;
        const auto* p = static_cast<const uint8_t*>(pointer);
        image = Load<void*>(p, 8);
        if (!image || Load<int32_t>(p, 0x10) != 1 || Load<int32_t>(p, 0x14) != 1) return false;
        const auto* cache = p + 0x38;
        // CRITICAL CSP 5.1.5 invariant (verified in 0x341c874 / 0x341caaf):
        // cache+0x84 == 0 guarantees cache+0x18 IS the direct PagedBlock RAM buffer
        // with NO temporary format-conversion shadow copy.
        if (Load<int32_t>(cache, 0x84) != 0) return false;

        data = Load<void*>(cache, 0x18);
        tileIdx = Load<int32_t>(cache, 0x10);
        l = Load<int32_t>(cache, 0x38);
        t = Load<int32_t>(cache, 0x3c);
        r = Load<int32_t>(cache, 0x40);
        b = Load<int32_t>(cache, 0x44);
        step = Load<int32_t>(cache, color ? 0x5c : 0x64);
        pitch = Load<int32_t>(cache, color ? 0x60 : 0x68);
        plane = color ? Load<int32_t>(cache, 0x58) : 0;
        if (!data || tileIdx < 0 ||
            int64_t(r) - l <= 0 || int64_t(b) - t <= 0 ||
            int64_t(r) - l > 256 || int64_t(b) - t > 256 ||
            step != (color ? 4 : 2) ||
            pitch < int64_t(r - l) * step || pitch > 65536 ||
            plane < 0 || plane > 64 * 1024 * 1024 ||
            x < l || end >= r || end < x || y < t || y >= b) {
            return false;
        }
        const auto raw = Span(data, size_t(plane) + size_t(b - t) * size_t(pitch));
        if (!raw.first) return false;
        span = {raw.first + size_t(plane), raw.last};
        const auto expected = span.first + size_t(y - t) * size_t(pitch) + size_t(x - l) * size_t(step);
        row = Load<void*>(p, color ? 0x60 : 0x58);
        if (reinterpret_cast<uintptr_t>(row) != expected) return false;

        // Resolve exact TileRecord* from Image+0x100..+0x108 (verified in Image::LockTile 0x33c5530)
        const uintptr_t trBegin = SafeLoadPtr(image, 0x100);
        const uintptr_t trEnd = SafeLoadPtr(image, 0x108);
        if (!trBegin || trEnd <= trBegin) return false;
        const uint64_t byteSpan = trEnd - trBegin;
        constexpr uint64_t kTileRecordSize = 0x48;
        if ((byteSpan % kTileRecordSize) != 0) return false;
        const uint64_t tileCount = byteSpan / kTileRecordSize;
        if (uint64_t(tileIdx) >= tileCount) return false;

        const uintptr_t tr = trBegin + uint64_t(tileIdx) * kTileRecordSize;
        blockHandle = reinterpret_cast<void*>(tr + 0x38);
        pagedBlock = SafeLoadPtr(blockHandle, 0);
        ctrlBlock = SafeLoadPtr(blockHandle, 8);
        if (!pagedBlock || !ctrlBlock) return false;
        sharedUses = SafeLoadI32(reinterpret_cast<const void*>(ctrlBlock), 8);
        return true;
    }
};

// Phase 3A: CSP 16-bit RGBA+Alpha wet-mix tile view (ctx+0x150, alphaStep==2, colorStep==8).
struct HostWetTile {
    void* reader = nullptr;
    void* image = nullptr;
    const void* data = nullptr;
    int32_t l = 0, t = 0, r = 0, b = 0;
    int32_t alphaPitch = 0, colorPitch = 0, colorPlane = 0;
    int32_t tileIdx = -1;
    Range span{};
    void* blockHandle = nullptr;
    uintptr_t pagedBlock = 0;
    uintptr_t ctrlBlock = 0;
    int32_t sharedUses = 0;

    bool Read(void* pointer, int32_t x, int32_t y) noexcept {
        if (!pointer) return false;
        reader = pointer;
        const auto* p = static_cast<const uint8_t*>(pointer);
        image = Load<void*>(p, 8);
        if (!image || Load<int32_t>(p, 0x10) != 1 || Load<int32_t>(p, 0x14) != 1) return false;
        const auto* cache = p + 0x38;
        if (Load<int32_t>(cache, 0x84) != 0) return false;

        data = Load<void*>(cache, 0x18);
        tileIdx = Load<int32_t>(cache, 0x10);
        l = Load<int32_t>(cache, 0x38);
        t = Load<int32_t>(cache, 0x3c);
        r = Load<int32_t>(cache, 0x40);
        b = Load<int32_t>(cache, 0x44);
        const int32_t alphaStep = Load<int32_t>(cache, 0x64);
        alphaPitch = Load<int32_t>(cache, 0x68);
        colorPlane = Load<int32_t>(cache, 0x58);
        const int32_t colorStep = Load<int32_t>(cache, 0x5c);
        colorPitch = Load<int32_t>(cache, 0x60);
        if (!data || tileIdx < 0 ||
            int64_t(r) - l <= 0 || int64_t(b) - t <= 0 ||
            int64_t(r) - l > 256 || int64_t(b) - t > 256 ||
            alphaStep != 2 || colorStep != 8 ||
            alphaPitch < int64_t(r - l) * 2 || alphaPitch > 65536 ||
            colorPitch < int64_t(r - l) * 8 || colorPitch > 65536 ||
            colorPlane < 0 || colorPlane > 64 * 1024 * 1024 ||
            x < l || x >= r || y < t || y >= b) {
            return false;
        }
        const size_t totalBytes = (std::max)(
            size_t(b - t) * size_t(alphaPitch),
            size_t(colorPlane) + size_t(b - t) * size_t(colorPitch));
        span = Span(data, totalBytes);
        if (!span.first) return false;
        const auto expectedA = span.first + size_t(y - t) * size_t(alphaPitch) + size_t(x - l) * 2u;
        const auto expectedC = span.first + size_t(colorPlane) + size_t(y - t) * size_t(colorPitch) + size_t(x - l) * 8u;
        if (reinterpret_cast<uintptr_t>(Load<void*>(p, 0x58)) != expectedA ||
            reinterpret_cast<uintptr_t>(Load<void*>(p, 0x60)) != expectedC) {
            return false;
        }

        const uintptr_t trBegin = SafeLoadPtr(image, 0x100);
        const uintptr_t trEnd = SafeLoadPtr(image, 0x108);
        if (!trBegin || trEnd <= trBegin) return false;
        const uint64_t byteSpan = trEnd - trBegin;
        constexpr uint64_t kTileRecordSize = 0x48;
        if ((byteSpan % kTileRecordSize) != 0) return false;
        if (uint64_t(tileIdx) >= byteSpan / kTileRecordSize) return false;

        const uintptr_t tr = trBegin + uint64_t(tileIdx) * kTileRecordSize;
        blockHandle = reinterpret_cast<void*>(tr + 0x38);
        pagedBlock = SafeLoadPtr(blockHandle, 0);
        ctrlBlock = SafeLoadPtr(blockHandle, 8);
        if (!pagedBlock || !ctrlBlock) return false;
        sharedUses = SafeLoadI32(reinterpret_cast<const void*>(ctrlBlock), 8);
        return true;
    }
};

// Phase 3B: Mode M2 16-bit stroke color tile view (ctx+0x150, colorStep==8 BGRX uint16[4]).
struct HostWetColorTile {
    void* reader = nullptr;
    void* image = nullptr;
    const void* data = nullptr;
    int32_t l = 0, t = 0, r = 0, b = 0;
    int32_t colorPitch = 0, colorPlane = 0;
    int32_t tileIdx = -1;
    Range span{};
    void* blockHandle = nullptr;
    uintptr_t pagedBlock = 0;
    uintptr_t ctrlBlock = 0;
    int32_t sharedUses = 0;

    bool Read(void* pointer, int32_t x, int32_t y) noexcept {
        if (!pointer) return false;
        reader = pointer;
        const auto* p = static_cast<const uint8_t*>(pointer);
        image = Load<void*>(p, 8);
        if (!image || Load<int32_t>(p, 0x10) != 1 || Load<int32_t>(p, 0x14) != 1) return false;
        const auto* cache = p + 0x38;
        if (Load<int32_t>(cache, 0x84) != 0) return false;

        data = Load<void*>(cache, 0x18);
        tileIdx = Load<int32_t>(cache, 0x10);
        l = Load<int32_t>(cache, 0x38);
        t = Load<int32_t>(cache, 0x3c);
        r = Load<int32_t>(cache, 0x40);
        b = Load<int32_t>(cache, 0x44);
        colorPlane = Load<int32_t>(cache, 0x58);
        const int32_t colorStep = Load<int32_t>(cache, 0x5c);
        colorPitch = Load<int32_t>(cache, 0x60);
        if (!data || tileIdx < 0 ||
            int64_t(r) - l <= 0 || int64_t(b) - t <= 0 ||
            int64_t(r) - l > 256 || int64_t(b) - t > 256 ||
            colorStep != 8 ||
            colorPitch < int64_t(r - l) * 8 || colorPitch > 65536 ||
            colorPlane < 0 || colorPlane > 64 * 1024 * 1024 ||
            x < l || x >= r || y < t || y >= b) {
            return false;
        }
        const auto raw = Span(data, size_t(colorPlane) + size_t(b - t) * size_t(colorPitch));
        if (!raw.first) return false;
        span = {raw.first + size_t(colorPlane), raw.last};
        const auto expected = span.first + size_t(y - t) * size_t(colorPitch) + size_t(x - l) * 8u;
        if (reinterpret_cast<uintptr_t>(Load<void*>(p, 0x60)) != expected) return false;

        const uintptr_t trBegin = SafeLoadPtr(image, 0x100);
        const uintptr_t trEnd = SafeLoadPtr(image, 0x108);
        if (!trBegin || trEnd <= trBegin) return false;
        constexpr uint64_t kTileRecordSize = 0x48;
        if (((trEnd - trBegin) % kTileRecordSize) != 0) return false;
        if (uint64_t(tileIdx) >= (trEnd - trBegin) / kTileRecordSize) return false;

        const uintptr_t tr = trBegin + uint64_t(tileIdx) * kTileRecordSize;
        blockHandle = reinterpret_cast<void*>(tr + 0x38);
        pagedBlock = SafeLoadPtr(blockHandle, 0);
        ctrlBlock = SafeLoadPtr(blockHandle, 8);
        if (!pagedBlock || !ctrlBlock) return false;
        sharedUses = SafeLoadI32(reinterpret_cast<const void*>(ctrlBlock), 8);
        return true;
    }
};

// Phase 3B: Mode M2 read-only 8-bit RGBA underlay tile view (ctx+0x140).
// Handles both populated tiles (hasData==true) and blank tiles (hasData==false).
struct HostUnderlayTile {
    void* image = nullptr;
    const void* data = nullptr;
    int32_t l = 0, t = 0, r = 0, b = 0;
    int32_t alphaPitch = 0, colorPitch = 0, colorPlane = 0, colorStep = 4;
    bool hasData = false;
    void* blockHandle = nullptr;
    uintptr_t pagedBlock = 0;
    uintptr_t ctrlBlock = 0;

    bool Read(void* pointer, int32_t seekResult, int32_t x, int32_t y) noexcept {
        *this = {};
        if (!pointer) return false;
        const auto* p = static_cast<const uint8_t*>(pointer);
        image = Load<void*>(p, 8);
        const int32_t mode = Load<int32_t>(p, 0x10);
        const int32_t begun = Load<int32_t>(p, 0x14);
        if (!image || (mode != 0 && mode != 1) || begun != 1) return false;
        // Reader+0x80 (ReaderGetFmt 0xfab430) & 0x20 == 8-bit RGBA layer
        if ((Load<uint32_t>(p, 0x80) & 0x20u) == 0u) return false;

        const auto* cache = p + 0x38;
        l = Load<int32_t>(cache, 0x38);
        t = Load<int32_t>(cache, 0x3c);
        r = Load<int32_t>(cache, 0x40);
        b = Load<int32_t>(cache, 0x44);
        data = Load<void*>(cache, 0x18);
        if (seekResult == 0 || !data) {
            if (int64_t(r) - l <= 0 || int64_t(b) - t <= 0 ||
                x < l || x >= r || y < t || y >= b) {
                return false;
            }
            hasData = false;
            return true;
        }
        if (seekResult != 1 || Load<int32_t>(cache, 0x84) != 0) return false;
        const int32_t tileIdx = Load<int32_t>(cache, 0x10);
        const int32_t alphaStep = Load<int32_t>(cache, 0x64);
        alphaPitch = Load<int32_t>(cache, 0x68);
        colorPlane = Load<int32_t>(cache, 0x58);
        colorStep = Load<int32_t>(cache, 0x5c);
        colorPitch = Load<int32_t>(cache, 0x60);
        if (tileIdx < 0 ||
            int64_t(r) - l <= 0 || int64_t(b) - t <= 0 ||
            int64_t(r) - l > 256 || int64_t(b) - t > 256 ||
            alphaStep != 1 || colorStep < 3 || colorStep > 8 ||
            alphaPitch < int64_t(r - l) || alphaPitch > 65536 ||
            colorPitch < int64_t(r - l) * colorStep || colorPitch > 65536 ||
            colorPlane < 0 || colorPlane > 64 * 1024 * 1024 ||
            x < l || x >= r || y < t || y >= b) {
            return false;
        }

        const uintptr_t trBegin = SafeLoadPtr(image, 0x100);
        const uintptr_t trEnd = SafeLoadPtr(image, 0x108);
        if (!trBegin || trEnd <= trBegin) return false;
        constexpr uint64_t kTileRecordSize = 0x48;
        if (((trEnd - trBegin) % kTileRecordSize) != 0) return false;
        if (uint64_t(tileIdx) >= (trEnd - trBegin) / kTileRecordSize) return false;

        const uintptr_t tr = trBegin + uint64_t(tileIdx) * kTileRecordSize;
        blockHandle = reinterpret_cast<void*>(tr + 0x38);
        pagedBlock = SafeLoadPtr(blockHandle, 0);
        ctrlBlock = SafeLoadPtr(blockHandle, 8);
        if (!pagedBlock || !ctrlBlock) return false;
        hasData = true;
        return true;
    }
};

// Exact match to CSP Image::HasTile (0x33c3bd0) + TileHasData (0x343e040) with zero host RVAs.
bool ImageHasTileAt(void* image, int32_t x, int32_t y) noexcept {
    if (!image || x < 0 || y < 0) return false;
    const int32_t imgW = SafeLoadI32(image, 0x60);
    const int32_t imgH = SafeLoadI32(image, 0x64);
    if (x >= imgW || y >= imgH) return false;
    const int32_t tilesX = SafeLoadI32(image, 0x90);
    const int32_t shiftX = SafeLoadI32(image, 0xc8);
    const int32_t shiftY = SafeLoadI32(image, 0xcc);
    if (tilesX <= 0 || shiftX < 4 || shiftX > 12 || shiftY < 4 || shiftY > 12) return false;
    const int64_t tileIdx = int64_t(y >> shiftY) * int64_t(tilesX) + int64_t(x >> shiftX);
    if (tileIdx < 0) return false;
    const uintptr_t trBegin = SafeLoadPtr(image, 0x100);
    const uintptr_t trEnd = SafeLoadPtr(image, 0x108);
    if (!trBegin || trEnd <= trBegin) return false;
    constexpr uint64_t kTileRecordSize = 0x48;
    const uint64_t tileCount = (trEnd - trBegin) / kTileRecordSize;
    if (uint64_t(tileIdx) >= tileCount) return false;
    return SafeLoadPtr(reinterpret_cast<const void*>(trBegin + uint64_t(tileIdx) * kTileRecordSize + 0x38), 0) != 0;
}

struct WetM3FormatInfo {
    bool nonHq = false;
    bool hasMask = false;
    bool hasStrokeMask = false;
    bool strokeMaskAccum = false;
    bool colorPickupOnly = false;      // Phase 6B-1: true when ctx+0x26c != 0 (read-only sampler pickup)
    uint32_t perceptualMode = 0;       // 1 if ctx+0x1f4 == 1
    uint32_t perceptualBrightness = 0; // 0..4 (ctx+0x1f8)
    bool samplerEnabled = false;
    uint32_t samplerPerceptual = 0;    // 1 if s+0x40 == 1
    uint32_t samplerBrightness = 0;    // 0..4 (s+0x44)
    uint32_t brushR = 0;
    uint32_t brushG = 0;
    uint32_t brushB = 0;
    uint32_t paintAlpha = 0;
};

bool ValidateFlatTipContext(void* context, uint32_t tipFormat) noexcept {
    if (!context || tipFormat > 2u) return false;
    const auto* flatPtr = reinterpret_cast<const uint8_t*>(SafeLoadPtr(context, CtxOff(0x238)));
    const int32_t flatPitch = SafeLoadI32(context, CtxOff(0x240));
    const int32_t flatStep = SafeLoadI32(context, CtxOff(0x244));
    const int32_t tipW = SafeLoadI32(context, CtxOff(0x1fc));
    const int32_t tipH = SafeLoadI32(context, CtxOff(0x200));
    const int32_t expectedStep = (tipFormat == 2u) ? 4 : ((tipFormat == 0u) ? 2 : 1);
    if (!flatPtr || tipW <= 0 || tipH <= 0 || tipW > 4096 || tipH > 4096) return false;
    if (flatStep != expectedStep) return false;
    if (flatPitch < tipW * flatStep || flatPitch > 65536) return false;
    if (uint64_t(tipH) * uint64_t(flatPitch) > 256ULL * 1024ULL * 1024ULL) return false;
    return true;
}

// Shared immutable BaseLayer/underlay generation tag in VramUnderlayPool (P0-1):
// MUST match across ExecuteWetM2Dab2D, HandleStrokeToLayerGpuImpl, and async lookup so
// WetM2 and GPU StrokeToLayer share 100% of cached BaseLayer slots with zero ping-pong!
constexpr uint32_t kImmutableUnderlayGen = 1u;

bool ReadWetM3Format(void* context, WetM3FormatInfo& out) noexcept {
    out = {};
    if (!context) return false;
    // Mode M3 exact predicate: tiled image tip (0x90==0) OR flat contiguous Pure-Alpha tip (0x90!=0, step==1),
    // wet active (0x268!=0), NOT running-color/watercolor (0x270==0 && 0x274==0), NOT prior-dab copy (0x2a0==0).
    // Phase 6B-1: ctx+0x26c!=0 (Ctx26c_Handler 0x27b7cc0 / 0x201b090) handled as read-only pickup!
    if (CtxLoad<int32_t>(context, 0x268) == 0 ||
        CtxLoad<int32_t>(context, 0x270) != 0 ||
        CtxLoad<int32_t>(context, 0x274) != 0 ||
        CtxLoad<int32_t>(context, 0x2a0) != 0) {
        return false;
    }
    // P0-4: Only accelerate 32-bit RGBA color layers (Reader+0x80 & 0x20, initialized in CacheCtor
    // during ReaderConstruct on both CSP 5.2.1 0xfbc180 and UDM 4.0.5 0xd91380). Rejects monochrome
    // Sub Tool preview strips before colorPickupOnly can ever pin/B4-thrash them on GPU.
    void* wetReader = Load<void*>(context, 0x150);
    if (!wetReader || (SafeLoadI32(wetReader, 0x80) & 0x20) == 0) {
        return false;
    }
    if (CtxLoad<int32_t>(context, 0x90) != 0) {
        // In CSP's SampleTipAlpha (0x27abca0 -> 0x27b2c80), HQ flat sampling reads byte [rax+0] directly,
        // matching Pure-Alpha (step==1, (ctx+0x22c & 0x30)==0) at exact 0-LSB.
        if ((CtxLoad<uint32_t>(context, 0x22c) & 0x30u) != 0u) return false;
        if (!ValidateFlatTipContext(context, 1u)) return false;
    }
    if (CtxLoad<uint32_t>(context, 0x1e4) > 32768u) return false;
    out.colorPickupOnly = (CtxLoad<int32_t>(context, 0x26c) != 0);
    if (!out.colorPickupOnly) {
        out.brushR = CtxLoad<uint32_t>(context, 0x24c);
        out.brushG = CtxLoad<uint32_t>(context, 0x250);
        out.brushB = CtxLoad<uint32_t>(context, 0x254);
        out.paintAlpha = CtxLoad<uint32_t>(context, 0x258);
        if (out.brushR > 65535u || out.brushG > 65535u || out.brushB > 65535u || out.paintAlpha > 65535u) {
            return false;
        }
        out.perceptualMode = (CtxLoad<int32_t>(context, 0x1f4) == 1) ? 1u : 0u;
        out.perceptualBrightness = CtxLoad<uint32_t>(context, 0x1f8);
        if (out.perceptualMode == 1u && out.perceptualBrightness > 4u) return false;
    }

    if (void* sampler = Load<void*>(context, 0x20)) {
        out.samplerEnabled = true;
        out.samplerPerceptual = (SafeLoadI32(sampler, 0x40) == 1) ? 1u : 0u;
        out.samplerBrightness = static_cast<uint32_t>(SafeLoadI32(sampler, 0x44));
        if (out.samplerPerceptual == 1u && out.samplerBrightness > 4u) return false;
    } else if (out.colorPickupOnly) {
        return false;
    }
    out.nonHq = (CtxLoad<int32_t>(context, 0x1d0) == 0);
    out.hasMask = (Load<void*>(context, 0x158) != nullptr);
    {
        void* strokeMaskReader = Load<void*>(context, 0x148);
        const bool strokeMaskEnabled = (CtxLoad<int32_t>(context, 0x1ec) != 0);
        if (!strokeMaskEnabled && strokeMaskReader != nullptr) {
            // RowDisp skips seeking ctx+0x148 when ctx+0x1ec==0 in Mode M3; refuse both pickup and
            // paint dabs if pre-sought externally so pickup never diverges from paint onto GPU.
            if (SafeLoadPtr(strokeMaskReader, 0x58) != 0) return false;
        }
        if (!out.colorPickupOnly) {
            out.hasStrokeMask = (strokeMaskEnabled && strokeMaskReader != nullptr);
            out.strokeMaskAccum = (strokeMaskEnabled && CtxLoad<int32_t>(context, 0x1f0) == 1);
        }
    }
    return true;
}

// Phase 10 (Batch 6B-2): Mode M1 Blur / Color-Stretch / Smudge (ctx+0x274 != 0).
struct WetM1FormatInfo {
    bool nonHq = false;
    bool hasMask = false;
    bool hasStrokeMask = false;
    bool strokeMaskAccum = false;
    uint32_t perceptualMode = 0;       // 1 if ctx+0x1f4 == 1
    uint32_t perceptualBrightness = 0; // 0..4 (ctx+0x1f8)
    uint32_t brushR = 0;
    uint32_t brushG = 0;
    uint32_t brushB = 0;
    uint32_t paintAlpha = 0;           // ctx+0x258 (0..65535)
    uint32_t paintAmt = 0;             // ctx+0x27c (0..32768)
    uint32_t alphaAmt = 0;             // ctx+0x280 (0..32768)
    int32_t blurOriginX = 0;
    int32_t blurOriginY = 0;
    int32_t blurDim = 0;
    int32_t blurPitch = 0;
    const uint8_t* blurData = nullptr;
};

bool ReadWetM1Format(void* context, WetM1FormatInfo& out) noexcept {
    out = {};
    if (!context) return false;
    if (CtxLoad<int32_t>(context, 0x268) == 0 ||
        CtxLoad<int32_t>(context, 0x274) == 0 ||
        CtxLoad<int32_t>(context, 0x2a0) != 0) {
        return false;
    }
    // P0-4: Only accelerate 32-bit RGBA color layers (Reader+0x80 & 0x20, CSP 0xfbc180 / UDM 0xd91380).
    void* wetReader = Load<void*>(context, 0x150);
    if (!wetReader || (SafeLoadI32(wetReader, 0x80) & 0x20) == 0) {
        return false;
    }
    if (CtxLoad<int32_t>(context, 0x90) != 0) {
        if ((CtxLoad<uint32_t>(context, 0x22c) & 0x30u) != 0u) return false;
        if (!ValidateFlatTipContext(context, 1u)) return false;
    }
    if (CtxLoad<uint32_t>(context, 0x1e4) > 32768u) return false;
    out.brushR = CtxLoad<uint32_t>(context, 0x24c);
    out.brushG = CtxLoad<uint32_t>(context, 0x250);
    out.brushB = CtxLoad<uint32_t>(context, 0x254);
    out.paintAlpha = CtxLoad<uint32_t>(context, 0x258);
    out.paintAmt = CtxLoad<uint32_t>(context, 0x27c);
    out.alphaAmt = CtxLoad<uint32_t>(context, 0x280);
    if (out.brushR > 65535u || out.brushG > 65535u || out.brushB > 65535u ||
        out.paintAlpha > 65535u || out.paintAmt > 32768u || out.alphaAmt > 32768u) {
        return false;
    }
    out.perceptualMode = (CtxLoad<int32_t>(context, 0x1f4) == 1) ? 1u : 0u;
    out.perceptualBrightness = CtxLoad<uint32_t>(context, 0x1f8);
    if (out.perceptualMode == 1u && out.perceptualBrightness > 4u) return false;

    const void* blurObj = reinterpret_cast<const void*>(SafeLoadPtr(context, 0x50));
    if (!blurObj) return false;
    const bool isUdm = BrushLabR67Sampling::gUdm405ContextLayout.load(std::memory_order_relaxed);
    const void* blurImg = reinterpret_cast<const void*>(SafeLoadPtr(blurObj, 0x18));
    if (!blurImg) return false;
    const int32_t blurDim = SafeLoadI32(blurObj, isUdm ? 0x38u : 0x68u);
    const int32_t blurOx = SafeLoadI32(blurObj, isUdm ? 0x64u : 0x94u);
    const int32_t blurOy = SafeLoadI32(blurObj, isUdm ? 0x68u : 0x98u);
    const int32_t imgW = SafeLoadI32(blurImg, 0x08);
    const int32_t imgH = SafeLoadI32(blurImg, 0x0c);
    const int32_t imgPitch = SafeLoadI32(blurImg, 0x14);
    const int32_t imgStep = SafeLoadI32(blurImg, 0x28);
    const auto* imgData = reinterpret_cast<const uint8_t*>(SafeLoadPtr(blurImg, 0x40));
    if (!imgData || blurDim <= 0 || blurDim > 4096 || blurDim > imgW || blurDim > imgH ||
        imgStep != 8 || imgPitch < blurDim * 8 || imgPitch > 65536) {
        return false;
    }
    out.blurOriginX = blurOx;
    out.blurOriginY = blurOy;
    out.blurDim = blurDim;
    out.blurPitch = imgPitch;
    out.blurData = imgData;

    out.nonHq = (CtxLoad<int32_t>(context, 0x1d0) == 0);
    out.hasMask = (Load<void*>(context, 0x158) != nullptr);
    void* strokeMaskReader = Load<void*>(context, 0x148);
    const bool seekMask = (CtxLoad<int32_t>(context, 0x1ec) != 0 || CtxLoad<int32_t>(context, 0x270) != 0);
    if (seekMask) {
        out.hasStrokeMask = (strokeMaskReader != nullptr);
    } else if (strokeMaskReader != nullptr) {
        if (SafeLoadPtr(strokeMaskReader, 0x58) != 0) return false;
        out.hasStrokeMask = false;
    } else {
        out.hasStrokeMask = false;
    }
    out.strokeMaskAccum = (CtxLoad<int32_t>(context, 0x1ec) != 0 && CtxLoad<int32_t>(context, 0x1f0) == 1);
    return true;
}

struct WetM2FormatInfo {
    uint32_t tipMode = 0;              // 0=Gray+Alpha, 1=Pure-Alpha, 2=Full RGBA
    bool usePrecomputedPureColor = false; // true when ctx+0x22c == 1
    bool colorPickupOnly = false;      // true when ctx+0x26c != 0
    bool maxMode = false;              // true when ctx+0x1dc != 0
    bool nonHq = false;
    bool hasMask = false;
    uint32_t perceptualMode = 0;       // 1 if ctx+0x1f4 == 1
    uint32_t perceptualBrightness = 0; // 0..4 (ctx+0x1f8)
    bool tipPerceptual = false;        // true when !colorPickupOnly && perceptualMode == 1
    bool samplerEnabled = false;
    uint32_t samplerPerceptual = 0;    // 1 if s+0x40 == 1
    uint32_t samplerBrightness = 0;    // 0..4 (s+0x44)
    uint32_t targetAlpha = 0;          // ctx+0x1e0 (0..32768)
    uint32_t mainR8 = 0, mainG8 = 0, mainB8 = 0;
    uint32_t subR8 = 0, subG8 = 0, subB8 = 0;
    uint32_t prePureR16 = 0, prePureG16 = 0, prePureB16 = 0;
    uint32_t paintAmt = 0;             // ctx+0x27c (0..32768, CSP WetM2 pow(p, 2.5) curved)
    uint32_t liveParams280 = 0xFFFFu;  // ctx+0x280 sideband packed by HookSetDabParams: [15:0]=alphaAmt15, [31:16]=linearPaintAmt15+1
    uint32_t sampR16 = 0, sampG16 = 0, sampB16 = 0, sampA = 0;
};

bool ReadWetM2Format(void* context, WetM2FormatInfo& out, bool isCircleTip = false) noexcept {
    out = {};
    if (!context) return false;
    // Mode M2 exact predicate: tiled/flat/circle tip,
    // wet active (0x268!=0), running-color/watercolor (0x270!=0), NOT Mode M1 blur/smudge (0x274==0),
    // NOT prior-dab copy (0x2a0==0).
    if (CtxLoad<int32_t>(context, 0x268) == 0 ||
        CtxLoad<int32_t>(context, 0x270) == 0 ||
        CtxLoad<int32_t>(context, 0x274) != 0 ||
        CtxLoad<int32_t>(context, 0x2a0) != 0) {
        return false;
    }
    if (CtxLoad<uint32_t>(context, 0x1e4) > 32768u ||
        CtxLoad<uint32_t>(context, 0x1e0) > 32768u ||
        CtxLoad<uint32_t>(context, 0x27c) > 32768u) {
        return false;
    }
    void* underlayReader = Load<void*>(context, 0x140);
    void* alphaReader = Load<void*>(context, 0x148);
    void* colorReader = Load<void*>(context, 0x150);
    if (!underlayReader || !alphaReader || !colorReader) return false;
    // Only accelerate RGBA color layers (Reader+0x80 & 0x20, matching ReaderGetFmt 0xfab430).
    if ((SafeLoadI32(underlayReader, 0x80) & 0x20) == 0) return false;

    const int32_t pMode = CtxLoad<int32_t>(context, 0x1f4);
    if (pMode != 0 && pMode != 1) return false;
    out.perceptualMode = static_cast<uint32_t>(pMode);
    out.perceptualBrightness = CtxLoad<uint32_t>(context, 0x1f8);
    if (out.perceptualMode == 1u && out.perceptualBrightness > 4u) return false;

    out.colorPickupOnly = (CtxLoad<int32_t>(context, 0x26c) != 0);
    // CSP SetDabColor (0x27b78e0) intentionally skips writing ctx+0x24c/250/254 (mainR8/G8/B8)
    // and ctx+0x294/298/29c (prePureR16/G16/B16) when colorPickupOnly != 0: on Stroke 1 they are
    // 0 (#000000), after a color change they hold the previous stroke's RGB, and after a WetM3
    // stroke they can hold 16-bit values > 255. Never trust or reject on them during pickup-only.
    out.subR8 = CtxLoad<uint32_t>(context, 0x25c);
    out.subG8 = CtxLoad<uint32_t>(context, 0x260);
    out.subB8 = CtxLoad<uint32_t>(context, 0x264);
    if (out.subR8 > 255u || out.subG8 > 255u || out.subB8 > 255u) {
        return false;
    }
    if (!out.colorPickupOnly) {
        out.mainR8 = CtxLoad<uint32_t>(context, 0x24c);
        out.mainG8 = CtxLoad<uint32_t>(context, 0x250);
        out.mainB8 = CtxLoad<uint32_t>(context, 0x254);
        if (out.mainR8 > 255u || out.mainG8 > 255u || out.mainB8 > 255u) {
            return false;
        }
    }

    out.sampR16 = CtxLoad<uint32_t>(context, 0x284);
    out.sampG16 = CtxLoad<uint32_t>(context, 0x288);
    out.sampB16 = CtxLoad<uint32_t>(context, 0x28c);
    out.sampA = CtxLoad<uint32_t>(context, 0x290);
    if (out.sampR16 > 65535u || out.sampG16 > 65535u || out.sampB16 > 65535u || out.sampA > 65535u) {
        return false;
    }
    if (!out.colorPickupOnly) {
        out.prePureR16 = CtxLoad<uint32_t>(context, 0x294);
        out.prePureG16 = CtxLoad<uint32_t>(context, 0x298);
        out.prePureB16 = CtxLoad<uint32_t>(context, 0x29c);
        if (out.prePureR16 > 65535u || out.prePureG16 > 65535u || out.prePureB16 > 65535u) {
            return false;
        }
    }

    if (isCircleTip) {
        out.tipMode = 3u; // Analytic Circle / Rotated Ellipse + optional radial softness/defocus LUT
        out.usePrecomputedPureColor = false;
    } else {
        const uint32_t f = CtxLoad<uint32_t>(context, 0x22c);
        if (f & 0x20u) {
            out.tipMode = 2u; // Full RGBA color stamp
            out.usePrecomputedPureColor = false;
        } else if (f & 0x10u) {
            out.tipMode = 0u; // Gray+Alpha dual-color
            out.usePrecomputedPureColor = false;
        } else {
            out.tipMode = 1u; // Pure-Alpha
            out.usePrecomputedPureColor = (f == 1u);
        }
        if (CtxLoad<int32_t>(context, 0x90) != 0 && !ValidateFlatTipContext(context, out.tipMode)) {
            return false;
        }
    }

    out.maxMode = (CtxLoad<int32_t>(context, 0x1dc) != 0);
    out.nonHq = (CtxLoad<int32_t>(context, 0x1d0) == 0);
    out.hasMask = (Load<void*>(context, 0x158) != nullptr);
    out.tipPerceptual = (!out.colorPickupOnly && out.perceptualMode == 1u);
    out.targetAlpha = CtxLoad<uint32_t>(context, 0x1e0);
    out.paintAmt = CtxLoad<uint32_t>(context, 0x27c);
    out.liveParams280 = CtxLoad<uint32_t>(context, 0x280);

    if (void* sampler = Load<void*>(context, 0x20)) {
        out.samplerEnabled = true;
        out.samplerPerceptual = (SafeLoadI32(sampler, 0x40) == 1) ? 1u : 0u;
        out.samplerBrightness = static_cast<uint32_t>(SafeLoadI32(sampler, 0x44));
        if (out.samplerPerceptual == 1u && out.samplerBrightness > 4u) return false;
    }
    return true;
}

struct BrushFormatInfo {
    uint32_t tipMode = 0; // 0=Gray+Alpha, 1=Pure-Alpha, 2=Full RGBA
    bool nonHq = false;   // true when ctx+0x1d0 == 0 (1x1 nearest)
    bool hasMask = false; // true when ctx+0x158 != nullptr (1-bit selection/clipping mask)
};

bool ReadBrushFormat(void* context, BrushFormatInfo& out) noexcept {
    out = {};
    if (!context) return false;
    // Exclude wet/smudge color-mixing (ctx+0x268) and prior-dab copy mode (ctx+0x2a0).
    // Phase 8C: Both tiled image tips (ctx+0x90==0) AND flat contiguous RAM tips (ctx+0x90!=0)
    // are supported across all 3 formats (step==1 Pure-Alpha, step==2 Gray+Alpha, step==4 RGBA).
    if (CtxLoad<int32_t>(context, 0x268) ||
        CtxLoad<int32_t>(context, 0x2a0) ||
        CtxLoad<uint32_t>(context, 0x1e4) > 32768u || CtxLoad<uint32_t>(context, 0x1e0) > 32768u) {
        return false;
    }
    for (size_t off : {0x24cu, 0x250u, 0x254u, 0x25cu, 0x260u, 0x264u}) {
        if (CtxLoad<uint32_t>(context, off) > 255u) return false;
    }
    const auto f = CtxLoad<uint32_t>(context, 0x22c);
    if (f & 0x20u) out.tipMode = 2u;      // Full RGBA color stamp
    else if (f & 0x10u) out.tipMode = 0u; // Gray+Alpha dual-color
    else out.tipMode = 1u;                // Pure-Alpha (G-Pen / Round / Airbrush / Eraser)
    if (CtxLoad<int32_t>(context, 0x90) != 0 && !ValidateFlatTipContext(context, out.tipMode)) {
        return false;
    }
    out.nonHq = (CtxLoad<int32_t>(context, 0x1d0) == 0);
    out.hasMask = (CtxLoad<void*>(context, 0x158) != nullptr);
    return true;
}

// Exact 1-bit MSB-first mask slice extraction matching CSP 5.1.5 FillRow (0x26f4012..0x26f4140).
bool ReadMaskSlice(void* ctx, int32_t cL, int32_t cT, int32_t cR, int32_t cB,
                   BrushLabVram::MaskDispatchParams& outParams,
                   std::vector<uint32_t>& outWords, uint64_t& outMaskId) noexcept {
    outParams = {};
    outWords.clear();
    outMaskId = 0;
    if (!ctx || cR <= cL || cB <= cT) return false;
    const void* maskObj = Load<void*>(ctx, 0x158);
    if (!maskObj) return true; // no mask active
    const int32_t strideBytes = SafeLoadI32(maskObj, 0x10);
    const auto* maskBits = reinterpret_cast<const uint8_t*>(SafeLoadPtr(maskObj, 0x28));
    if (!maskBits || strideBytes <= 0 || strideBytes > 65536) return false;
    const int32_t originX = SafeLoadI32(ctx, 0x170);
    const int32_t originY = SafeLoadI32(ctx, 0x174);
    const int64_t mxStart = int64_t(cL) - int64_t(originX);
    const int64_t mxEnd = int64_t(cR - 1) - int64_t(originX);
    const int64_t myStart = int64_t(cT) - int64_t(originY);
    const int64_t myEnd = int64_t(cB - 1) - int64_t(originY);
    if (mxStart < 0 || myStart < 0 || mxEnd < mxStart || myEnd < myStart) return false;
    const int64_t startByte = mxStart >> 3;
    const int64_t endByte = (mxEnd >> 3) + 1;
    if (endByte > strideBytes) return false;
    const int64_t copyBytes = endByte - startByte;
    const int64_t rows = int64_t(cB) - int64_t(cT);
    if (copyBytes <= 0 || rows <= 0 || rows > 8192 || copyBytes * rows > 16 * 1024 * 1024) return false;
    const uint32_t strideWords = static_cast<uint32_t>((copyBytes + 3) / 4);
    try {
        outWords.assign(static_cast<size_t>(rows) * size_t(strideWords), 0u);
    } catch (...) {
        return false;
    }
    for (int64_t ry = 0; ry < rows; ++ry) {
        const uint8_t* srcRow = maskBits + static_cast<size_t>(myStart + ry) * size_t(strideBytes) + static_cast<size_t>(startByte);
        auto* dstRow = reinterpret_cast<uint8_t*>(outWords.data() + static_cast<size_t>(ry) * size_t(strideWords));
        if (!SafeCopyBytes(dstRow, srcRow, static_cast<size_t>(copyBytes))) {
            outWords.clear();
            return false;
        }
    }
    const int32_t alignedBaseX = originX + static_cast<int32_t>(startByte << 3);
    outParams.enabled = 1u;
    outParams.strideWords = strideWords;
    outParams.baseX = alignedBaseX;
    outParams.baseY = cT;
    outParams.widthPx = static_cast<uint32_t>(cR - alignedBaseX);
    outParams.heightPx = static_cast<uint32_t>(rows);
    outMaskId = HashU32Buffer(outWords);
    return true;
}

bool TestMaskPixel(const BrushLabVram::MaskDispatchParams& mask, const std::vector<uint32_t>& words,
                   int32_t cx, int32_t cy) noexcept {
    if (!mask.enabled) return true;
    const int32_t rmx = cx - mask.baseX;
    const int32_t rmy = cy - mask.baseY;
    if (rmx < 0 || rmy < 0 || uint32_t(rmx) >= mask.widthPx || uint32_t(rmy) >= mask.heightPx) return false;
    const uint32_t byteIdx = uint32_t(rmx) >> 3;
    const size_t wordIdx = size_t(rmy) * size_t(mask.strideWords) + size_t(byteIdx >> 2);
    if (wordIdx >= words.size()) return false;
    const uint32_t maskByte = (words[wordIdx] >> ((byteIdx & 3u) * 8u)) & 255u;
    return (maskByte & (0x80u >> (uint32_t(rmx) & 7u))) != 0u;
}

// Universal 0-LSB CSP/UDM Paper Texture validation & scalar reference (exact mirror of
// CSP 5.2.1 0x27d8b20 + 0x27d8d30 & UDM 4.0.5 0x203bf10 + 0x203c120):
// supports ALL 10 blend modes (0..9), bilinear sampling (+0x7c), emphasize density (+0x80/+0x84/+0x50),
// brightness/contrast (+0x88..+0x9c), and invert (+0x54).
bool AcceptsGpuPaperTexture(const void* t, int32_t x, int32_t end) noexcept {
    if (!t || Load<int32_t>(t, 0x28) != 0) return false;
    const int32_t mode = Load<int32_t>(t, 0x48);
    if (mode < 0 || mode > 9) return false;
    const int32_t w = Load<int32_t>(t, 0x70);
    const int32_t h = Load<int32_t>(t, 0x74);
    const int32_t pitch = Load<int32_t>(t, 0x78);
    const uint8_t* pixels = Load<const uint8_t*>(t, 0x40);
    if (!pixels || w <= 0 || h <= 0 || w > 65536 || h > 65536 ||
        pitch < w || pitch > 65536 || int64_t(pitch) * h > 0x7fffffff) {
        return false;
    }
    const int64_t first = int64_t(x) + Load<int32_t>(t, 0x68);
    const int64_t last = int64_t(end) + Load<int32_t>(t, 0x68);
    if (first < INT32_MIN || last > INT32_MAX) return false;
    return true;
}

template <class DescT>
void FillPaperTexFields(const void* tex, DescT& d) noexcept {
    if (!tex) {
        d.paperStrength = 0u;
        d.paperInvert = 0u;
        d.paperFlags = 4u;
        d.paperParam50 = 0;
        d.paperEmphMid = 0;
        d.paperBcLo = 0;
        d.paperBcHi = 0;
        d.paperBcOutLo = 0;
        d.paperBcOutHi = 0;
        d.paperBcSlope = 0;
        return;
    }
    const uint32_t mode = static_cast<uint32_t>(Load<int32_t>(tex, 0x48)) & 0xFu;
    const uint32_t bilinear = (Load<int32_t>(tex, 0x7c) != 0) ? 16u : 0u;
    const uint32_t emph = (Load<int32_t>(tex, 0x80) != 0) ? 32u : 0u;
    const uint32_t bc = (Load<int32_t>(tex, 0x88) != 0) ? 64u : 0u;
    d.paperStrength = Load<uint32_t>(tex, 0x4c);
    d.paperInvert = (Load<int32_t>(tex, 0x54) == 0) ? 1u : 0u;
    d.paperFlags = mode | bilinear | emph | bc;
    d.paperParam50 = Load<int32_t>(tex, 0x50);
    d.paperEmphMid = emph ? Load<int32_t>(tex, 0x84) : 0;
    if (bc) {
        d.paperBcLo = Load<int32_t>(tex, 0x8c);
        d.paperBcHi = Load<int32_t>(tex, 0x90);
        d.paperBcOutLo = Load<int32_t>(tex, 0x94);
        d.paperBcOutHi = Load<int32_t>(tex, 0x98);
        d.paperBcSlope = Load<int32_t>(tex, 0x9c);
    } else {
        d.paperBcLo = 0;
        d.paperBcHi = 0;
        d.paperBcOutLo = 0;
        d.paperBcOutHi = 0;
        d.paperBcSlope = 0;
    }
    d.paperOffX = Load<int32_t>(tex, 0x68);
    d.paperOffY = Load<int32_t>(tex, 0x6c);
    const uint64_t du = Load<uint64_t>(tex, 0x60);
    const uint64_t dv = Load<uint64_t>(tex, 0x58);
    d.affineDuLo = static_cast<uint32_t>(du);
    d.affineDuHi = static_cast<uint32_t>(du >> 32);
    d.affineDvLo = static_cast<uint32_t>(dv);
    d.affineDvHi = static_cast<uint32_t>(dv >> 32);
}

template <class DescT>
uint32_t ApplyPaperTextureCpu(const std::vector<uint32_t>& paper, const DescT& d,
                              int32_t cx, int32_t cy, uint32_t coverage) noexcept {
    const int32_t px = BrushLabR67Row::Signed(uint32_t(cx) + uint32_t(d.paperOffX));
    const int32_t py = BrushLabR67Row::Signed(uint32_t(cy) + uint32_t(d.paperOffY));
    const uint64_t du = uint64_t(d.affineDuLo) | (uint64_t(d.affineDuHi) << 32);
    const uint64_t dv = uint64_t(d.affineDvLo) | (uint64_t(d.affineDvHi) << 32);
    const uint64_t u = du * uint64_t(int64_t(px)) - dv * uint64_t(int64_t(py));
    const uint64_t v = dv * uint64_t(int64_t(px)) + du * uint64_t(int64_t(py));
    int32_t x0 = BrushLabR67Row::Signed(uint32_t(u >> 32)) % d.paperW;
    int32_t y0 = BrushLabR67Row::Signed(uint32_t(v >> 32)) % d.paperH;
    if (x0 < 0) x0 += d.paperW;
    if (y0 < 0) y0 += d.paperH;
    uint32_t pg = 0u;
    if ((d.paperFlags & 16u) == 0u) {
        pg = paper[size_t(y0) * size_t(d.paperW) + size_t(x0)] & 255u;
    } else {
        const uint32_t fx = static_cast<uint32_t>((u >> 24) & 0xFFu);
        const uint32_t fy = static_cast<uint32_t>((v >> 24) & 0xFFu);
        const uint32_t invFx = 256u - fx;
        const uint32_t invFy = 256u - fy;
        const int32_t x1 = (x0 + 1 < d.paperW) ? (x0 + 1) : 0;
        const int32_t y1 = (y0 + 1 < d.paperH) ? (y0 + 1) : 0;
        const uint32_t p00 = paper[size_t(y0) * size_t(d.paperW) + size_t(x0)] & 255u;
        const uint32_t p10 = paper[size_t(y0) * size_t(d.paperW) + size_t(x1)] & 255u;
        const uint32_t p01 = paper[size_t(y1) * size_t(d.paperW) + size_t(x0)] & 255u;
        const uint32_t p11 = paper[size_t(y1) * size_t(d.paperW) + size_t(x1)] & 255u;
        pg = ((p00 * invFy + p01 * fy) * invFx + (p10 * invFy + p11 * fy) * fx) >> 16;
    }
    const uint32_t raw = d.paperInvert ? (255u - pg) : pg;
    int32_t dens = static_cast<int32_t>((raw * 257u + 1u) >> 1);
    if ((d.paperFlags & 64u) != 0u) {
        if (dens <= d.paperBcLo) {
            dens = d.paperBcOutLo;
        } else if (dens >= d.paperBcHi) {
            dens = d.paperBcOutHi;
        } else {
            dens = static_cast<int32_t>((int32_t(uint32_t(dens - d.paperBcLo) * uint32_t(d.paperBcSlope)) >> 15) + d.paperBcOutLo);
            if (dens > d.paperBcOutHi) dens = d.paperBcOutHi;
        }
    }
    const uint32_t mode = d.paperFlags & 15u;
    const bool emph = ((d.paperFlags & 32u) != 0u);
    if (mode != 9u) {
        if (emph) {
            dens = static_cast<int32_t>((int32_t(uint32_t(dens - d.paperEmphMid) * d.paperStrength) >> 10) + d.paperEmphMid);
            dens = (std::max)(0, (std::min)(32768, dens));
        } else {
            dens = BrushLabR67Row::Signed(uint32_t(dens) * d.paperStrength) >> 10;
        }
    }
    int64_t cv = int64_t(coverage);
    switch (mode) {
    case 0u: {
        const int32_t base = emph ? d.paperEmphMid : 16384;
        const uint32_t fac = static_cast<uint32_t>(base - dens + 32768);
        cv = (cv * int64_t(uint64_t(fac))) >> 15;
        break;
    }
    case 1u: {
        const uint32_t fac = static_cast<uint32_t>(32768 - dens);
        cv = (cv * int64_t(uint64_t(fac))) >> 15;
        break;
    }
    case 2u: {
        int64_t dd = emph ? ((int64_t(dens) * int64_t(d.paperParam50)) >> 15) : int64_t(dens);
        cv = int64_t(int32_t(cv) - int32_t(dd));
        break;
    }
    case 3u: {
        int64_t a = int64_t(32768 - dens);
        if (emph) a = (a * int64_t(d.paperParam50)) >> 15;
        if (int32_t(a) < int32_t(cv)) cv = int32_t(a);
        break;
    }
    case 4u: {
        if (emph) {
            const int32_t t1 = static_cast<int32_t>(((cv - 16384) * int64_t(int32_t(d.paperStrength))) >> 10) + 16384;
            const int32_t t2 = static_cast<int32_t>((int64_t(dens) * int64_t(d.paperParam50)) >> 15);
            cv = int64_t(t1 - t2);
        } else {
            cv = BrushLabR67Row::Signed(uint32_t(BrushLabR67Row::Signed(coverage * (d.paperStrength + 1024u)) >> 10) - uint32_t(dens));
        }
        break;
    }
    case 5u: {
        const uint32_t invD = static_cast<uint32_t>(32768 - dens);
        const int64_t prod = cv * int64_t(uint64_t(invD));
        if (cv < 16384) {
            cv = (prod * 2 + 16384) >> 15;
        } else {
            cv = ((cv - ((prod + 16384) >> 15) + int64_t(uint64_t(invD))) * 2) - 32768;
        }
        break;
    }
    case 6u: {
        if (int32_t(cv) > dens) cv = 32768;
        else if (dens <= 0) cv = 0;
        else cv = (cv << 15) / int64_t(dens);
        break;
    }
    case 7u: {
        const uint32_t invD = static_cast<uint32_t>(32768 - dens);
        if (invD + coverage < 32768u) cv = 0;
        else if (invD == 0u || coverage >= 32768u) cv = 32768;
        else cv = 32768 - ((int64_t(32768u - coverage) << 15) / int64_t(int32_t(invD)));
        break;
    }
    case 8u:
        cv = int64_t(int32_t(cv) * 2 - dens);
        break;
    case 9u: {
        const int32_t t1 = static_cast<int32_t>((int64_t(int32_t(d.paperStrength)) * cv) >> 10);
        const uint32_t invD = static_cast<uint32_t>(32768 - dens);
        const int32_t t2 = static_cast<int32_t>((int64_t(uint64_t(invD)) * int64_t(d.paperParam50)) >> 15);
        const int32_t diff = t1 - t2;
        cv = (diff <= d.paperParam50) ? diff : d.paperParam50;
        break;
    }
    default:
        break;
    }
    const int32_t cv32 = static_cast<int32_t>(cv);
    return uint32_t((std::max)(0, (std::min)(32768, cv32)));
}

// Exact 0-LSB scalar reference supporting Gray+Alpha, Pure-Alpha, Full RGBA, Non-HQ 1x1, 1-bit Mask,
// and all 10 CSP Paper Texture modes (when paperDesc is provided by Dab2D).
BrushGpuCompute::Pixel ComputeExtendedPixel(
    const std::vector<uint32_t>& tip, const std::vector<uint32_t>& paper,
    const BrushLabVram::MaskDispatchParams& mask, const std::vector<uint32_t>& maskWords,
    const BrushGpuCompute::Row& r, size_t x, BrushGpuCompute::Pixel before,
    const BrushLabVram::Dab2DDesc* paperDesc = nullptr) noexcept {
    const int32_t cx = r.location[0] + int32_t(x);
    const int32_t cy = r.location[1];
    if (mask.enabled && r.flags[3] != 0u && !TestMaskPixel(mask, maskWords, cx, cy)) return before;

    const uint32_t tipMode = r.flags[2] & 3u;
    const bool nonHq = ((r.flags[2] >> 4) & 1u) != 0u;
    const uint32_t tipW = r.geometry[2];
    const uint32_t tipH = r.geometry[3];

    uint32_t coverage = 0u;
    uint32_t color = r.colors[0] & 0x00ffffffu;
    if (nonHq) {
        int32_t xx = BrushLabR67Row::Signed(BrushOwnedBatch::Advance(r.origin[0], r.step[0], uint32_t(x))) >> 15;
        int32_t yy = BrushLabR67Row::Signed(BrushOwnedBatch::Advance(r.origin[1], r.step[1], uint32_t(x))) >> 15;
        if (r.flags[0]) xx = (std::max)(0, (std::min)(int32_t(tipW) - 1, xx));
        if (r.flags[1]) yy = (std::max)(0, (std::min)(int32_t(tipH) - 1, yy));
        if (xx < 0 || yy < 0 || uint32_t(xx) >= tipW || uint32_t(yy) >= tipH) return before;
        const uint32_t value = tip[size_t(yy) * size_t(tipW) + size_t(xx)];
        const uint32_t a = value & 255u;
        if (!a) return before;
        coverage = (a * r.ink[0]) / 255u;
        if (!coverage) return before;
        if (tipMode == 0u) {
            const uint32_t g = (value >> 8) & 255u;
            color = BrushOwnedBatch::Mix(r.colors[0], r.colors[1], (g * 257u + 1u) >> 1);
        } else if (tipMode == 2u) {
            color = (value >> 8) & 0x00ffffffu;
        }
    } else {
        uint32_t sum = 0u, count = 0u, acc0 = 0u, acc1 = 0u, acc2 = 0u;
        for (unsigned s = 0; s < 4u; ++s) {
            const unsigned p = s < 2u ? 0u : 2u;
            int32_t xx = BrushLabR67Row::Signed(BrushOwnedBatch::Advance(r.origin[p], r.step[p], uint32_t(2u * x + (s & 1u)))) >> 15;
            int32_t yy = BrushLabR67Row::Signed(BrushOwnedBatch::Advance(r.origin[p + 1u], r.step[p + 1u], uint32_t(2u * x + (s & 1u)))) >> 15;
            if (r.flags[0]) xx = (std::max)(0, (std::min)(int32_t(tipW) - 1, xx));
            if (r.flags[1]) yy = (std::max)(0, (std::min)(int32_t(tipH) - 1, yy));
            if (xx < 0 || yy < 0 || uint32_t(xx) >= tipW || uint32_t(yy) >= tipH) continue;
            const uint32_t value = tip[size_t(yy) * size_t(tipW) + size_t(xx)];
            const uint32_t a = value & 255u;
            if (a) {
                sum += a;
                ++count;
                if (tipMode == 0u) {
                    acc0 += (value >> 8) & 255u;
                } else if (tipMode == 2u) {
                    acc0 += (value >> 8) & 255u;
                    acc1 += (value >> 16) & 255u;
                    acc2 += (value >> 24) & 255u;
                }
            }
        }
        coverage = (sum * r.ink[0]) / 1020u;
        if (!coverage) return before;
        if (tipMode == 0u) {
            const uint32_t gray = count ? (acc0 / count) : 0u;
            color = BrushOwnedBatch::Mix(r.colors[0], r.colors[1], (gray * 257u + 1u) >> 1);
        } else if (tipMode == 2u) {
            const uint32_t cb = count ? (acc0 / count) : 0u;
            const uint32_t cg = count ? (acc1 / count) : 0u;
            const uint32_t cr = count ? (acc2 / count) : 0u;
            color = cb | (cg << 8) | (cr << 16);
        }
    }

    if (r.ink[3]) {
        if (paperDesc != nullptr) {
            coverage = ApplyPaperTextureCpu(paper, *paperDesc, cx, cy, coverage);
        } else {
            const int32_t px = BrushLabR67Row::Signed(uint32_t(cx) + uint32_t(r.paper[2]));
            const int32_t py = BrushLabR67Row::Signed(uint32_t(cy) + uint32_t(r.paper[3]));
            const uint64_t du = uint64_t(r.affine[0]) | (uint64_t(r.affine[1]) << 32);
            const uint64_t dv = uint64_t(r.affine[2]) | (uint64_t(r.affine[3]) << 32);
            const uint64_t u = du * uint64_t(int64_t(px)) - dv * uint64_t(int64_t(py));
            const uint64_t v = dv * uint64_t(int64_t(px)) + du * uint64_t(int64_t(py));
            int32_t xx = BrushLabR67Row::Signed(uint32_t(u >> 32)) % r.paper[0];
            int32_t yy = BrushLabR67Row::Signed(uint32_t(v >> 32)) % r.paper[1];
            if (xx < 0) xx += r.paper[0];
            if (yy < 0) yy += r.paper[1];
            uint32_t pg = paper[size_t(yy) * size_t(r.paper[0]) + size_t(xx)];
            if (r.colors[3]) pg = 255u - pg;
            const uint32_t density = uint32_t(BrushLabR67Row::Signed((((pg * 257u) + 1u) >> 1) * r.colors[2]) >> 10);
            const int32_t cv = BrushLabR67Row::Signed(uint32_t(BrushLabR67Row::Signed(coverage * (r.colors[2] + 1024u)) >> 10) - density);
            coverage = uint32_t((std::max)(0, (std::min)(32768, cv)));
        }
    }

    uint32_t prior = before.alpha;
    const uint32_t scaled = (std::min)(r.ink[1] * coverage, 0x40000000u);
    const uint32_t alpha = scaled >> 15;
    if (!alpha) return before;
    if (r.ink[2]) {
        if (alpha <= prior) return before;
        prior = alpha;
    } else if (!prior || alpha == 32768u) {
        prior = alpha;
    } else {
        if (prior < r.ink[1]) prior += ((r.ink[1] - prior) * coverage) >> 15;
        if (prior != alpha) color = BrushOwnedBatch::Mix(before.rgb, color, scaled / prior);
    }
    return {prior, (before.rgb & 0xff000000u) | (color & 0x00ffffffu)};
}

// Exact 0-LSB scalar reference for Mode M3 Direct Wet-Mix (Linear + Perceptual, HQ/Non-HQ,
// 1-bit selection mask, Paper texture, optional ctx+0x148 mask, and ctx+0x20 sampler).
BrushLabVram::Pixel16 ComputeWetM3Pixel(
    const std::vector<uint32_t>& tip, const std::vector<uint32_t>& paper,
    const BrushLabVram::MaskDispatchParams& mask, const std::vector<uint32_t>& maskWords,
    const BrushLabVram::DabWetM3Desc& d, uint32_t dx, uint32_t dy,
    BrushLabVram::Pixel16 before, BrushLabVram::SamplerAccumDelta* ioSampler) noexcept {
    const int32_t cx = d.clipX + int32_t(dx);
    const int32_t cy = d.clipY + int32_t(dy);
    if (d.maskEnabled && !TestMaskPixel(mask, maskWords, cx, cy)) return before;

    auto mulHiU32 = [](uint32_t a, uint32_t b) noexcept -> uint32_t {
        return static_cast<uint32_t>((uint64_t(a) * uint64_t(b)) >> 32);
    };
    const int32_t b0x = static_cast<int32_t>(uint32_t(d.origin0X) + uint32_t(d.rowStepX0) * dy + mulHiU32(d.rowStepFracX0, dy));
    const int32_t b0y = static_cast<int32_t>(uint32_t(d.origin0Y) + uint32_t(d.rowStepY0) * dy + mulHiU32(d.rowStepFracY0, dy));
    const int32_t b2x = static_cast<int32_t>(uint32_t(d.origin2X) + uint32_t(d.rowStepX2) * dy + mulHiU32(d.rowStepFracX2, dy));
    const int32_t b2y = static_cast<int32_t>(uint32_t(d.origin2Y) + uint32_t(d.rowStepY2) * dy + mulHiU32(d.rowStepFracY2, dy));

    uint32_t coverage = 0u;
    if (d.nonHq) {
        int32_t xx = BrushLabR67Row::Signed(BrushOwnedBatch::Advance(b0x, d.stepX0, dx)) >> 15;
        int32_t yy = BrushLabR67Row::Signed(BrushOwnedBatch::Advance(b0y, d.stepY0, dx)) >> 15;
        if (d.clampX) xx = (std::max)(0, (std::min)(int32_t(d.tipW) - 1, xx));
        if (d.clampY) yy = (std::max)(0, (std::min)(int32_t(d.tipH) - 1, yy));
        if (xx >= 0 && yy >= 0 && uint32_t(xx) < d.tipW && uint32_t(yy) < d.tipH) {
            const uint32_t a = tip[size_t(yy) * size_t(d.tipW) + size_t(xx)] & 255u;
            if (a) coverage = (a * d.inkDensity) / 255u;
        }
    } else {
        uint32_t sum = 0u;
        for (uint32_t s = 0; s < 4u; ++s) {
            const int32_t bx = (s < 2u) ? b0x : b2x;
            const int32_t by = (s < 2u) ? b0y : b2y;
            const int32_t sx = (s < 2u) ? d.stepX0 : d.stepX2;
            const int32_t sy = (s < 2u) ? d.stepY0 : d.stepY2;
            int32_t xx = BrushLabR67Row::Signed(BrushOwnedBatch::Advance(bx, sx, 2u * dx + (s & 1u))) >> 15;
            int32_t yy = BrushLabR67Row::Signed(BrushOwnedBatch::Advance(by, sy, 2u * dx + (s & 1u))) >> 15;
            if (d.clampX) xx = (std::max)(0, (std::min)(int32_t(d.tipW) - 1, xx));
            if (d.clampY) yy = (std::max)(0, (std::min)(int32_t(d.tipH) - 1, yy));
            if (xx >= 0 && yy >= 0 && uint32_t(xx) < d.tipW && uint32_t(yy) < d.tipH) {
                sum += tip[size_t(yy) * size_t(d.tipW) + size_t(xx)] & 255u;
            }
        }
        coverage = (sum * d.inkDensity) / 1020u;
    }
    if (!coverage) return before;

    if (d.textured && !d.pickupOnly) {
        coverage = ApplyPaperTextureCpu(paper, d, cx, cy, coverage);
        if (!coverage) return before;
    }

    const uint32_t dstA = before.alphaMask & 0xFFFFu;
    const uint32_t dstMask = before.alphaMask >> 16;
    const uint32_t dstB = before.bg & 0xFFFFu;
    const uint32_t dstG = before.bg >> 16;
    const uint32_t dstR = before.rx & 0xFFFFu;
    const uint32_t dstX = before.rx >> 16;

    if (d.samplerEnabled && ioSampler) {
        ++ioSampler->count;
        if (dstA != 0u) {
            ioSampler->sumA += dstA;
            if (d.samplerPerceptual == 1u) {
                uint32_t c0 = 0, c1 = 0, c2 = 0;
                BrushLabVram::PerceptualFwdScalar(BrushLabVram::GetPerceptualLutTable(),
                                                  dstR, dstG, dstB, d.samplerBrightness, c0, c1, c2);
                ioSampler->sumR += uint64_t(uint32_t(c0 * dstA));
                ioSampler->sumG += uint64_t(uint32_t(c1 * dstA));
                ioSampler->sumB += uint64_t(uint32_t(c2 * dstA));
            } else {
                ioSampler->sumR += uint64_t(uint32_t(dstR * dstA));
                ioSampler->sumG += uint64_t(uint32_t(dstG * dstA));
                ioSampler->sumB += uint64_t(uint32_t(dstB * dstA));
            }
        }
    }

    if (d.pickupOnly) return before;

    const uint32_t covPaint = coverage * d.paintAlpha;
    const uint32_t newA = (covPaint + (32768u - coverage) * dstA + 16384u) >> 15;
    uint32_t newR = d.brushR;
    uint32_t newG = d.brushG;
    uint32_t newB = d.brushB;
    if (dstA != 0u) {
        const uint32_t denom = (covPaint >> 15) + dstA;
        const uint32_t wDst = (dstA << 15) / denom;
        const uint32_t wSrc = 32768u - wDst;
        if (d.perceptualMode == 1u) {
            BrushLabVram::PerceptualMixScalar(BrushLabVram::GetPerceptualLutTable(),
                                              dstR, dstG, dstB, d.brushR, d.brushG, d.brushB,
                                              wDst, wSrc, d.perceptualBrightness, newR, newG, newB);
        } else {
            newR = (dstR * wDst + d.brushR * wSrc + 16384u) >> 15;
            newG = (dstG * wDst + d.brushG * wSrc + 16384u) >> 15;
            newB = (dstB * wDst + d.brushB * wSrc + 16384u) >> 15;
        }
    }

    uint32_t newMask = dstMask;
    if (d.hasStrokeMask) {
        if (d.strokeMaskAccum) {
            if (newMask < 32768u) {
                newMask += ((32768u - newMask) * coverage) >> 15;
            }
        } else {
            const uint32_t cand = (newA * coverage) >> 16;
            if (cand > newMask) newMask = cand;
        }
    }

    return {newA | (newMask << 16), newB | (newG << 16), newR | (dstX << 16)};
}

// Exact 0-LSB scalar reference for Mode M1 Blur / Color-Stretch / Smudge (MixMode1_274).
BrushLabVram::Pixel16 ComputeWetM1Pixel(
    const std::vector<uint32_t>& tip, const std::vector<uint32_t>& paper,
    const BrushLabVram::MaskDispatchParams& mask, const std::vector<uint32_t>& maskWords,
    const std::vector<uint64_t>& blurBuf,
    const BrushLabVram::DabWetM1Desc& d, uint32_t dx, uint32_t dy,
    BrushLabVram::Pixel16 before) noexcept {
    const int32_t cx = d.clipX + int32_t(dx);
    const int32_t cy = d.clipY + int32_t(dy);
    if (d.maskEnabled && !TestMaskPixel(mask, maskWords, cx, cy)) return before;

    auto mulHiU32 = [](uint32_t a, uint32_t b) noexcept -> uint32_t {
        return static_cast<uint32_t>((uint64_t(a) * uint64_t(b)) >> 32);
    };
    const int32_t b0x = static_cast<int32_t>(uint32_t(d.origin0X) + uint32_t(d.rowStepX0) * dy + mulHiU32(d.rowStepFracX0, dy));
    const int32_t b0y = static_cast<int32_t>(uint32_t(d.origin0Y) + uint32_t(d.rowStepY0) * dy + mulHiU32(d.rowStepFracY0, dy));
    const int32_t b2x = static_cast<int32_t>(uint32_t(d.origin2X) + uint32_t(d.rowStepX2) * dy + mulHiU32(d.rowStepFracX2, dy));
    const int32_t b2y = static_cast<int32_t>(uint32_t(d.origin2Y) + uint32_t(d.rowStepY2) * dy + mulHiU32(d.rowStepFracY2, dy));

    uint32_t coverage = 0u;
    if (d.nonHq) {
        int32_t xx = BrushLabR67Row::Signed(BrushOwnedBatch::Advance(b0x, d.stepX0, dx)) >> 15;
        int32_t yy = BrushLabR67Row::Signed(BrushOwnedBatch::Advance(b0y, d.stepY0, dx)) >> 15;
        if (d.clampX) xx = (std::max)(0, (std::min)(int32_t(d.tipW) - 1, xx));
        if (d.clampY) yy = (std::max)(0, (std::min)(int32_t(d.tipH) - 1, yy));
        if (xx >= 0 && yy >= 0 && uint32_t(xx) < d.tipW && uint32_t(yy) < d.tipH) {
            const uint32_t a = tip[size_t(yy) * size_t(d.tipW) + size_t(xx)] & 255u;
            if (a) coverage = (a * d.inkDensity) / 255u;
        }
    } else {
        uint32_t sum = 0u;
        for (uint32_t s = 0; s < 4u; ++s) {
            const int32_t bx = (s < 2u) ? b0x : b2x;
            const int32_t by = (s < 2u) ? b0y : b2y;
            const int32_t sx = (s < 2u) ? d.stepX0 : d.stepX2;
            const int32_t sy = (s < 2u) ? d.stepY0 : d.stepY2;
            int32_t xx = BrushLabR67Row::Signed(BrushOwnedBatch::Advance(bx, sx, 2u * dx + (s & 1u))) >> 15;
            int32_t yy = BrushLabR67Row::Signed(BrushOwnedBatch::Advance(by, sy, 2u * dx + (s & 1u))) >> 15;
            if (d.clampX) xx = (std::max)(0, (std::min)(int32_t(d.tipW) - 1, xx));
            if (d.clampY) yy = (std::max)(0, (std::min)(int32_t(d.tipH) - 1, yy));
            if (xx >= 0 && yy >= 0 && uint32_t(xx) < d.tipW && uint32_t(yy) < d.tipH) {
                sum += tip[size_t(yy) * size_t(d.tipW) + size_t(xx)] & 255u;
            }
        }
        coverage = (sum * d.inkDensity) / 1020u;
    }
    if (!coverage) return before;

    if (d.textured) {
        coverage = ApplyPaperTextureCpu(paper, d, cx, cy, coverage);
        if (!coverage) return before;
    }

    const int32_t bx = (std::max)(0, (std::min)(d.blurDim - 1, cx - d.blurOriginX)) - d.blurSubX;
    const int32_t by = (std::max)(0, (std::min)(d.blurDim - 1, cy - d.blurOriginY)) - d.blurSubY;
    const uint64_t bpx = blurBuf[size_t(by) * size_t(d.blurSubW) + size_t(bx)];
    const uint32_t blurB = static_cast<uint32_t>(bpx & 0xFFFFu);
    const uint32_t blurG = static_cast<uint32_t>((bpx >> 16) & 0xFFFFu);
    const uint32_t blurR = static_cast<uint32_t>((bpx >> 32) & 0xFFFFu);
    const uint32_t blurA = static_cast<uint32_t>((bpx >> 48) & 0xFFFFu);

    uint32_t srcR = blurR, srcG = blurG, srcB = blurB, srcA = blurA;
    const bool hasPaint = (d.paintAlpha != 0u && d.paintAmt != 0u);
    if (hasPaint) {
        if (blurA == 0u || d.paintAmt >= 32768u) {
            srcR = d.brushR; srcG = d.brushG; srcB = d.brushB;
        } else if (d.perceptualMode == 1u) {
            BrushLabVram::PerceptualMixScalar(BrushLabVram::GetPerceptualLutTable(),
                                              blurR, blurG, blurB, d.brushR, d.brushG, d.brushB,
                                              32768u - d.paintAmt, d.paintAmt, d.perceptualBrightness,
                                              srcR, srcG, srcB);
        } else {
            const uint32_t wBlur = 32768u - d.paintAmt;
            srcR = (blurR * wBlur + d.brushR * d.paintAmt) >> 15;
            srcG = (blurG * wBlur + d.brushG * d.paintAmt) >> 15;
            srcB = (blurB * wBlur + d.brushB * d.paintAmt) >> 15;
        }
    }
    if (blurA != 0u || hasPaint) {
        srcA = (blurA * (32768u - d.alphaAmt) + d.paintAlpha * d.alphaAmt) >> 15;
    } else {
        srcA = 0u;
    }

    const uint32_t dstA = before.alphaMask & 0xFFFFu;
    const uint32_t dstMask = before.alphaMask >> 16;
    const uint32_t dstB = before.bg & 0xFFFFu;
    const uint32_t dstG = before.bg >> 16;
    const uint32_t dstR = before.rx & 0xFFFFu;
    const uint32_t dstX = before.rx >> 16;

    const uint32_t newA = (srcA * coverage + (32768u - coverage) * dstA + 16384u) >> 15;
    uint32_t newR = srcR, newG = srcG, newB = srcB;
    if (dstA != 0u) {
        const uint32_t denom = ((coverage * d.paintAlpha) >> 15) + dstA;
        const uint32_t wDst = (dstA << 15) / denom;
        const uint32_t wSrc = 32768u - wDst;
        if (d.perceptualMode == 1u) {
            BrushLabVram::PerceptualMixScalar(BrushLabVram::GetPerceptualLutTable(),
                                              dstR, dstG, dstB, srcR, srcG, srcB,
                                              wDst, wSrc, d.perceptualBrightness, newR, newG, newB);
        } else {
            newR = (dstR * wDst + srcR * wSrc + 16384u) >> 15;
            newG = (dstG * wDst + srcG * wSrc + 16384u) >> 15;
            newB = (dstB * wDst + srcB * wSrc + 16384u) >> 15;
        }
    }

    uint32_t newMask = dstMask;
    if (d.hasStrokeMask) {
        if (d.strokeMaskAccum) {
            if (newMask < 32768u) {
                newMask += ((32768u - newMask) * coverage) >> 15;
            }
        } else {
            const uint32_t cand = (newA * coverage) >> 16;
            if (cand > newMask) newMask = cand;
        }
    }

    return {newA | (newMask << 16), newB | (newG << 16), newR | (dstX << 16)};
}

// Exact 0-LSB scalar reference for Mode M2 Running Color / Watercolor / Multi-Color Material Mixing
// (matches CSP MixMode2 0x26f2380 + SamplerAccum_8b16b 0x26ccc30 + MixSetup 0x26f5f50 + SampleTipHQ/NonHQ).
BrushLabVram::Pixel16 ComputeWetM2Pixel(
    const std::vector<uint32_t>& tip, const std::vector<uint32_t>& paper,
    const BrushLabVram::MaskDispatchParams& mask, const std::vector<uint32_t>& maskWords,
    const BrushLabVram::DabWetM2Desc& d, uint32_t dx, uint32_t dy,
    BrushLabVram::Pixel16 before, uint32_t underlayPackedU32,
    BrushLabVram::SamplerAccumDelta* ioSampler) noexcept {
    const int32_t cx = d.clipX + int32_t(dx);
    const int32_t cy = d.clipY + int32_t(dy);
    if (d.maskEnabled && !TestMaskPixel(mask, maskWords, cx, cy)) return before;

    auto mulHiU32 = [](uint32_t a, uint32_t b) noexcept -> uint32_t {
        return static_cast<uint32_t>((uint64_t(a) * uint64_t(b)) >> 32);
    };
    const int32_t b0x = static_cast<int32_t>(uint32_t(d.origin0X) + uint32_t(d.rowStepX0) * dy + mulHiU32(d.rowStepFracX0, dy));
    const int32_t b0y = static_cast<int32_t>(uint32_t(d.origin0Y) + uint32_t(d.rowStepY0) * dy + mulHiU32(d.rowStepFracY0, dy));
    const int32_t b2x = static_cast<int32_t>(uint32_t(d.origin2X) + uint32_t(d.rowStepX2) * dy + mulHiU32(d.rowStepFracX2, dy));
    const int32_t b2y = static_cast<int32_t>(uint32_t(d.origin2Y) + uint32_t(d.rowStepY2) * dy + mulHiU32(d.rowStepFracY2, dy));

    const auto& lut = BrushLabVram::GetPerceptualLutTable();
    uint32_t coverage = 0u;
    uint32_t r8 = d.mainR8, g8 = d.mainG8, b8 = d.mainB8;
    if (d.nonHq) {
        int32_t xx = BrushLabR67Row::Signed(uint32_t(b0x) + uint32_t(d.stepX0) * dx) >> 15;
        int32_t yy = BrushLabR67Row::Signed(uint32_t(b0y) + uint32_t(d.stepY0) * dx) >> 15;
        if (d.clampX) xx = (std::max)(0, (std::min)(int32_t(d.tipW) - 1, xx));
        if (d.clampY) yy = (std::max)(0, (std::min)(int32_t(d.tipH) - 1, yy));
        if (xx >= 0 && yy >= 0 && uint32_t(xx) < d.tipW && uint32_t(yy) < d.tipH) {
            const uint32_t px = tip[size_t(yy) * size_t(d.tipW) + size_t(xx)];
            const uint32_t a = px & 255u;
            if (a) {
                coverage = (a * d.inkDensity) / 255u;
                if (d.tipMode == 2u) {
                    b8 = (px >> 8) & 255u; g8 = (px >> 16) & 255u; r8 = (px >> 24) & 255u;
                } else if (d.tipMode == 0u) {
                    const uint32_t gray = (px >> 8) & 255u;
                    const uint32_t wSub = ((gray * 257u) + 1u) >> 1;
                    const uint32_t wMain = 32768u - wSub;
                    if (d.tipPerceptual) {
                        uint32_t mr = 0, mg = 0, mb = 0;
                        BrushLabVram::PerceptualMixScalar(lut, d.mainR8 * 257u, d.mainG8 * 257u, d.mainB8 * 257u,
                                                          d.subR8 * 257u, d.subG8 * 257u, d.subB8 * 257u,
                                                          wMain, wSub, d.perceptualBrightness, mr, mg, mb);
                        r8 = mr >> 8; g8 = mg >> 8; b8 = mb >> 8;
                    } else {
                        r8 = (d.mainR8 * wMain + d.subR8 * wSub + 16384u) >> 15;
                        g8 = (d.mainG8 * wMain + d.subG8 * wSub + 16384u) >> 15;
                        b8 = (d.mainB8 * wMain + d.subB8 * wSub + 16384u) >> 15;
                    }
                }
            }
        }
    } else {
        uint32_t sumA = 0u, acc0 = 0u, acc1 = 0u, acc2 = 0u, cnt = 0u;
        for (uint32_t s = 0; s < 4u; ++s) {
            const int32_t bx = (s < 2u) ? b0x : b2x;
            const int32_t by = (s < 2u) ? b0y : b2y;
            const int32_t sx = (s < 2u) ? d.stepX0 : d.stepX2;
            const int32_t sy = (s < 2u) ? d.stepY0 : d.stepY2;
            int32_t xx = BrushLabR67Row::Signed(uint32_t(bx) + uint32_t(sx) * (2u * dx + (s & 1u))) >> 15;
            int32_t yy = BrushLabR67Row::Signed(uint32_t(by) + uint32_t(sy) * (2u * dx + (s & 1u))) >> 15;
            if (d.clampX) xx = (std::max)(0, (std::min)(int32_t(d.tipW) - 1, xx));
            if (d.clampY) yy = (std::max)(0, (std::min)(int32_t(d.tipH) - 1, yy));
            if (xx >= 0 && yy >= 0 && uint32_t(xx) < d.tipW && uint32_t(yy) < d.tipH) {
                const uint32_t px = tip[size_t(yy) * size_t(d.tipW) + size_t(xx)];
                const uint32_t a = px & 255u;
                if (a) {
                    sumA += a;
                    ++cnt;
                    if (d.tipMode == 0u) {
                        acc0 += (px >> 8) & 255u;
                    } else if (d.tipMode == 2u) {
                        acc0 += (px >> 8) & 255u;
                        acc1 += (px >> 16) & 255u;
                        acc2 += (px >> 24) & 255u;
                    }
                }
            }
        }
        if (cnt) {
            coverage = (sumA * d.inkDensity) / 1020u;
            if (coverage) {
                if (d.tipMode == 0u) {
                    const uint32_t gray = (cnt == 4u) ? (acc0 >> 2) : (acc0 / cnt);
                    const uint32_t wSub = ((gray * 257u) + 1u) >> 1;
                    const uint32_t wMain = 32768u - wSub;
                    if (d.tipPerceptual) {
                        uint32_t mr = 0, mg = 0, mb = 0;
                        BrushLabVram::PerceptualMixScalar(lut, d.mainR8 * 257u, d.mainG8 * 257u, d.mainB8 * 257u,
                                                          d.subR8 * 257u, d.subG8 * 257u, d.subB8 * 257u,
                                                          wMain, wSub, d.perceptualBrightness, mr, mg, mb);
                        r8 = mr >> 8; g8 = mg >> 8; b8 = mb >> 8;
                    } else {
                        r8 = (d.mainR8 * wMain + d.subR8 * wSub + 16384u) >> 15;
                        g8 = (d.mainG8 * wMain + d.subG8 * wSub + 16384u) >> 15;
                        b8 = (d.mainB8 * wMain + d.subB8 * wSub + 16384u) >> 15;
                    }
                } else if (d.tipMode == 2u) {
                    b8 = (cnt == 4u) ? (acc0 >> 2) : (acc0 / cnt);
                    g8 = (cnt == 4u) ? (acc1 >> 2) : (acc1 / cnt);
                    r8 = (cnt == 4u) ? (acc2 >> 2) : (acc2 / cnt);
                }
            }
        }
    }
    if (!coverage) return before;

    if (d.textured) {
        coverage = ApplyPaperTextureCpu(paper, d, cx, cy, coverage);
        if (!coverage) return before;
    }

    const uint32_t stA = before.alphaMask & 0xFFFFu;
    const uint32_t stM = before.alphaMask >> 16;
    const uint32_t stB = before.bg & 0xFFFFu;
    const uint32_t stG = before.bg >> 16;
    const uint32_t stR = before.rx & 0xFFFFu;
    const uint32_t stX = before.rx >> 16;

    if (d.samplerEnabled && ioSampler) {
        const uint32_t u8A = underlayPackedU32 & 255u;
        const uint32_t u8B = (underlayPackedU32 >> 8) & 255u;
        const uint32_t u8G = (underlayPackedU32 >> 16) & 255u;
        const uint32_t u8R = (underlayPackedU32 >> 24) & 255u;
        ++ioSampler->count;
        if (stA == 0u) {
            if (u8A != 0u) {
                const uint32_t wU = u8A * 257u;
                ioSampler->sumA += wU;
                if (d.samplerPerceptual == 1u) {
                    uint32_t p0 = 0, p1 = 0, p2 = 0;
                    BrushLabVram::PerceptualFwdScalar(lut, u8R * 257u, u8G * 257u, u8B * 257u, d.samplerBrightness, p0, p1, p2);
                    ioSampler->sumR += uint64_t(uint32_t(p0 * wU));
                    ioSampler->sumG += uint64_t(uint32_t(p1 * wU));
                    ioSampler->sumB += uint64_t(uint32_t(p2 * wU));
                } else {
                    const uint32_t cW = wU * 257u;
                    ioSampler->sumR += uint64_t(uint32_t(u8R * cW));
                    ioSampler->sumG += uint64_t(uint32_t(u8G * cW));
                    ioSampler->sumB += uint64_t(uint32_t(u8B * cW));
                }
            }
        } else if (stA >= 32768u || u8A == 0u) {
            const uint32_t wS = (stA * 65535u) >> 15;
            ioSampler->sumA += wS;
            if (d.samplerPerceptual == 1u) {
                uint32_t p0 = 0, p1 = 0, p2 = 0;
                BrushLabVram::PerceptualFwdScalar(lut, stR, stG, stB, d.samplerBrightness, p0, p1, p2);
                ioSampler->sumR += uint64_t(uint32_t(p0 * wS));
                ioSampler->sumG += uint64_t(uint32_t(p1 * wS));
                ioSampler->sumB += uint64_t(uint32_t(p2 * wS));
            } else {
                ioSampler->sumR += uint64_t(uint32_t(stR * wS));
                ioSampler->sumG += uint64_t(uint32_t(stG * wS));
                ioSampler->sumB += uint64_t(uint32_t(stB * wS));
            }
        } else {
            const uint32_t wS = (stA * 65535u) >> 15;
            const uint32_t wU = ((0x808000u - stA * 257u) * u8A) >> 15;
            ioSampler->sumA += (wS + wU);
            if (d.samplerPerceptual == 1u) {
                uint32_t sp0 = 0, sp1 = 0, sp2 = 0, up0 = 0, up1 = 0, up2 = 0;
                BrushLabVram::PerceptualFwdScalar(lut, stR, stG, stB, d.samplerBrightness, sp0, sp1, sp2);
                BrushLabVram::PerceptualFwdScalar(lut, u8R * 257u, u8G * 257u, u8B * 257u, d.samplerBrightness, up0, up1, up2);
                ioSampler->sumR += uint64_t(uint32_t(sp0 * wS + up0 * wU));
                ioSampler->sumG += uint64_t(uint32_t(sp1 * wS + up1 * wU));
                ioSampler->sumB += uint64_t(uint32_t(sp2 * wS + up2 * wU));
            } else {
                const uint32_t cWU = wU * 257u;
                ioSampler->sumR += uint64_t(uint32_t(stR * wS + u8R * cWU));
                ioSampler->sumG += uint64_t(uint32_t(stG * wS + u8G * cWU));
                ioSampler->sumB += uint64_t(uint32_t(stB * wS + u8B * cWU));
            }
        }
    }

    if (d.colorPickupOnly) return before;

    uint32_t srcR = 0, srcG = 0, srcB = 0;
    if (d.usePrecomputedPureColor) {
        srcR = d.prePureR16; srcG = d.prePureG16; srcB = d.prePureB16;
    } else {
        srcR = r8 * 257u; srcG = g8 * 257u; srcB = b8 * 257u;
        if (d.sampA != 0u) {
            if (d.paintAmt == 0u) {
                srcR = d.sampR16; srcG = d.sampG16; srcB = d.sampB16;
            } else {
                const uint32_t wSamp = static_cast<uint32_t>((uint64_t(32768u - d.paintAmt) * uint64_t(d.sampA)) / 65535u);
                if (d.perceptualMode == 1u) {
                    BrushLabVram::PerceptualMixScalar(lut, srcR, srcG, srcB, d.sampR16, d.sampG16, d.sampB16,
                                                      d.paintAmt, wSamp, d.perceptualBrightness, srcR, srcG, srcB);
                } else {
                    const uint32_t denom = d.paintAmt + wSamp;
                    srcR = (srcR * d.paintAmt + d.sampR16 * wSamp) / denom;
                    srcG = (srcG * d.paintAmt + d.sampG16 * wSamp) / denom;
                    srcB = (srcB * d.paintAmt + d.sampB16 * wSamp) / denom;
                }
            }
        }
    }

    const uint32_t scaled = (std::min)(d.targetAlpha * coverage, 0x40000000u);
    const uint32_t alpha = scaled >> 15;
    uint32_t outA = stA, outR = stR, outG = stG, outB = stB;
    if (d.maxMode) {
        if (alpha <= stA) return before;
        outA = alpha; outR = srcR; outG = srcG; outB = srcB;
    } else if (stA == 0u || alpha == 32768u) {
        outA = alpha; outR = srcR; outG = srcG; outB = srcB;
    } else {
        uint32_t newA = stA;
        if (newA < d.targetAlpha) newA += ((d.targetAlpha - newA) * coverage) >> 15;
        outA = newA;
        if (newA == alpha) {
            outR = srcR; outG = srcG; outB = srcB;
        } else {
            const uint32_t wSrc = scaled / newA;
            const uint32_t wDst = 32768u - wSrc;
            if (d.perceptualMode == 1u) {
                BrushLabVram::PerceptualMixScalar(lut, stR, stG, stB, srcR, srcG, srcB,
                                                  wDst, wSrc, d.perceptualBrightness, outR, outG, outB);
            } else {
                outR = (stR * wDst + srcR * wSrc + 16384u) >> 15;
                outG = (stG * wDst + srcG * wSrc + 16384u) >> 15;
                outB = (stB * wDst + srcB * wSrc + 16384u) >> 15;
            }
        }
    }
    return {outA | (stM << 16), outB | (outG << 16), outR | (stX << 16)};
}

// Zero-RVA first-touch 8-bit->16-bit tile initializer matching CSP Init16_26efe10.
// Validates src8Img format BEFORE calling seek(wetReader) so unsupported sources leave
// wetImg completely untouched for native CPU fallback!
bool SeekAndInitWetTile(const BrushOwnedSource::Api& api, void* wetReader, void* wetImg,
                        void* src8Img, int32_t tx, int32_t ty,
                        HostWetTile& outTile, bool& outInitializedFromSrc8) noexcept {
    outInitializedFromSrc8 = false;
    if (!api.seek || !wetReader || !wetImg) return false;
    const bool hadTile = ImageHasTileAt(wetImg, tx, ty);
    if (hadTile) {
        if (api.seek(wetReader, tx, ty) != 1) return false;
        return outTile.Read(wetReader, tx, ty);
    }

    // Tile does not yet exist in ctx+0x150. Inspect underlying ctx+0x130 (8-bit canvas) first.
    struct ScopedReader {
        alignas(16) uint8_t buf[0x140]{};
        const BrushOwnedSource::Api& api;
        bool active = false;
        explicit ScopedReader(const BrushOwnedSource::Api& a) noexcept : api(a) {}
        ~ScopedReader() noexcept { if (active && api.destroy) api.destroy(buf); }
    };

    ScopedReader srcReader(api);
    bool hasSrc8Data = false;
    const uint8_t* srcData = nullptr;
    int32_t srcL = 0, srcT = 0, srcR = 0, srcB = 0;
    int32_t srcAPitch = 0, srcCPlane = 0, srcCPitch = 0;
    int32_t srcImgW = 0, srcImgH = 0;

    if (src8Img) {
        srcImgW = SafeLoadI32(src8Img, 0x60);
        srcImgH = SafeLoadI32(src8Img, 0x64);
        if (ImageHasTileAt(src8Img, tx, ty)) {
            if (!api.construct || !api.begin || !api.destroy) return false;
            api.construct(srcReader.buf, src8Img);
            srcReader.active = true;
            if (api.begin(srcReader.buf, 0) != 1) return false;
            if (api.seek(srcReader.buf, tx, ty) != 1) return false;
            const auto* cache = srcReader.buf + 0x38;
            srcData = Load<const uint8_t*>(cache, 0x18);
            srcL = Load<int32_t>(cache, 0x38);
            srcT = Load<int32_t>(cache, 0x3c);
            srcR = Load<int32_t>(cache, 0x40);
            srcB = Load<int32_t>(cache, 0x44);
            const int32_t aStep = Load<int32_t>(cache, 0x64);
            srcAPitch = Load<int32_t>(cache, 0x68);
            srcCPlane = Load<int32_t>(cache, 0x58);
            const int32_t cStep = Load<int32_t>(cache, 0x5c);
            srcCPitch = Load<int32_t>(cache, 0x60);
            if (!srcData || aStep != 1 || cStep != 4 ||
                srcAPitch < (srcR - srcL) || srcCPitch < (srcR - srcL) * 4 ||
                srcCPlane < 0 || srcCPlane > 64 * 1024 * 1024) {
                return false;
            }
            hasSrc8Data = true;
        }
    }

    if (api.seek(wetReader, tx, ty) != 1) return false;
    if (!outTile.Read(wetReader, tx, ty)) return false;

    if (hasSrc8Data) {
        if (outTile.l < srcL || outTile.t < srcT || outTile.r > srcR || outTile.b > srcB) {
            return false;
        }
        const int32_t copyR = (srcImgW > 0) ? (std::min)(outTile.r, srcImgW) : outTile.r;
        const int32_t copyB = (srcImgH > 0) ? (std::min)(outTile.b, srcImgH) : outTile.b;
        const int32_t copyW = copyR - outTile.l;
        const int32_t copyH = copyB - outTile.t;
        const int32_t ox = outTile.l - srcL;
        const int32_t oy = outTile.t - srcT;
        auto* dstBase = const_cast<uint8_t*>(static_cast<const uint8_t*>(outTile.data));
        for (int32_t y = 0; y < copyH; ++y) {
            const uint8_t* sA = srcData + size_t(oy + y) * size_t(srcAPitch) + size_t(ox);
            const uint8_t* sC = srcData + size_t(srcCPlane) + size_t(oy + y) * size_t(srcCPitch) + size_t(ox) * 4u;
            auto* dA = reinterpret_cast<uint16_t*>(dstBase + size_t(y) * size_t(outTile.alphaPitch));
            auto* dC = reinterpret_cast<uint16_t*>(dstBase + size_t(outTile.colorPlane) + size_t(y) * size_t(outTile.colorPitch));
            for (int32_t x = 0; x < copyW; ++x) {
                const uint8_t a8 = sA[x];
                if (a8 != 0u) {
                    dA[x] = static_cast<uint16_t>(uint32_t(a8) * 257u);
                    const size_t si = size_t(x) * 4u;
                    dC[si + 0u] = static_cast<uint16_t>(uint32_t(sC[si + 0u]) * 257u);
                    dC[si + 1u] = static_cast<uint16_t>(uint32_t(sC[si + 1u]) * 257u);
                    dC[si + 2u] = static_cast<uint16_t>(uint32_t(sC[si + 2u]) * 257u);
                }
            }
        }
        outInitializedFromSrc8 = true;
    } else if (src8Img && SafeLoadI32(src8Img, 0xd8) != 0) {
        const uint16_t fillA16 = static_cast<uint16_t>(static_cast<uint32_t>(SafeLoadI32(src8Img, 0xdc)) >> 16);
        if (fillA16 != 0u) {
            const int32_t copyR = (srcImgW > 0) ? (std::min)(outTile.r, srcImgW) : outTile.r;
            const int32_t copyB = (srcImgH > 0) ? (std::min)(outTile.b, srcImgH) : outTile.b;
            const int32_t copyW = copyR - outTile.l;
            const int32_t copyH = copyB - outTile.t;
            auto* dstBase = const_cast<uint8_t*>(static_cast<const uint8_t*>(outTile.data));
            for (int32_t y = 0; y < copyH; ++y) {
                auto* dA = reinterpret_cast<uint16_t*>(dstBase + size_t(y) * size_t(outTile.alphaPitch));
                for (int32_t x = 0; x < copyW; ++x) {
                    dA[x] = fillA16;
                }
            }
            outInitializedFromSrc8 = true;
        }
    }
    return true;
}

void RectUnionInPlace(void* ctx, int32_t cL, int32_t cT, int32_t cR, int32_t cB) noexcept {
    if (cR <= cL || cB <= cT) return;
    int32_t dL = CtxLoad<int32_t>(ctx, 0x1a0);
    int32_t dT = CtxLoad<int32_t>(ctx, 0x1a4);
    int32_t dR = CtxLoad<int32_t>(ctx, 0x1a8);
    int32_t dB = CtxLoad<int32_t>(ctx, 0x1ac);
    if (dL >= dR || dT >= dB) {
        dL = cL; dT = cT; dR = cR; dB = cB;
    } else {
        if (cL < dL) dL = cL;
        if (cT < dT) dT = cT;
        if (cR > dR) dR = cR;
        if (cB > dB) dB = cB;
    }
    CtxStore<int32_t>(ctx, 0x1a0, dL);
    CtxStore<int32_t>(ctx, 0x1a4, dT);
    CtxStore<int32_t>(ctx, 0x1a8, dR);
    CtxStore<int32_t>(ctx, 0x1ac, dB);
}

void AdvanceLastSample(void* context, uint32_t count, CspModRowSampleFn native, uint32_t tipMode, bool nonHq) {
    if (tipMode == 0u && !nonHq) {
        for (size_t off : {0x20cu, 0x210u, 0x21cu, 0x220u}) {
            CtxStore<uint32_t>(context, off,
                BrushOwnedBatch::Advance(CtxLoad<int32_t>(context, off), CtxLoad<int32_t>(context, off + 8), 2u * (count - 1u)));
        }
        uint32_t coverage = CtxLoad<uint32_t>(context, 0x1e4);
        uint32_t gray = 0;
        native(context, &coverage, &gray);
    } else if (nonHq) {
        for (size_t off : {0x20cu, 0x210u}) {
            CtxStore<uint32_t>(context, off,
                BrushOwnedBatch::Advance(CtxLoad<int32_t>(context, off), CtxLoad<int32_t>(context, off + 8), count));
        }
    } else {
        for (size_t off : {0x20cu, 0x210u, 0x21cu, 0x220u}) {
            CtxStore<uint32_t>(context, off,
                BrushOwnedBatch::Advance(CtxLoad<int32_t>(context, off), CtxLoad<int32_t>(context, off + 8), 2u * count));
        }
    }
}

// -----------------------------------------------------------------------------
// Hook function typedefs (100% verified against CSP 5.1.5 disassembly).
// -----------------------------------------------------------------------------
using PinForReadFn              = void* (*)(void* bh, int32_t mode);
using PinForWriteFn             = void* (*)(void* bh, void* pool);
using UnpinFn                   = void (*)(void* bh);
using TileRecordCopyFromFn      = uintptr_t (*)(void* dstTr, void* srcTr, int32_t copyDirty);
using TileRecordMoveFromFn      = uintptr_t (*)(void* dstTr, void* srcTr);
using BlockCompressFn           = void (*)(void* bh, int32_t mode);
using BlockEvictRawFn           = void (*)(void* bh);
using BlockBgCompressFn         = void (*)(void* a, void* list);
using TileRecordDtorFn          = void (*)(void* tr);
using TileRecordCompactOrFreeFn = uintptr_t (*)(void* tr);
using TileRecordClearFn         = uintptr_t (*)(void* tr);
using TileRecordResetBlockFn    = void (*)(void* tr);
using BlockSerializeFn          = void (*)(void* stream, void* bh);
using StrokeFlushFinishFn       = void (*)(void* self, void* rect, int32_t flag);
using StrokeCompositeDirtyRectFn = void (*)(void* self, int32_t* rect);
using ShouldUse2ThreadSplitFn   = int32_t (*)(void* brushSettings, double brushSize, int32_t flag);
using StrokeToLayerFn           = void (*)(void* comp, const int32_t* rect);
using AccessorMoveToFn          = void (*)(void* accessor, int32_t x, int32_t y);
using RenderDabFn               = void (*)(void* ctx, const void* pt, const void* clip, double radius,
                                           uint64_t a5, uint64_t a6, uint64_t a7, uint64_t a8, uint64_t a9,
                                           uint64_t a10, uint64_t a11, uint64_t a12, uint64_t a13, uint64_t a14);
using BlurGenFn                 = void (*)(void* ctx, const int32_t* dabRect, int32_t blurRadius);
using RenderRibbonDabFn         = void (*)(void* ctx, const void* clip, const void* tipSharedPtr, uint32_t dabType,
                                           uint64_t a5, uint64_t a6, uint64_t a7, uint64_t a8, uint64_t a9,
                                           uint64_t a10, uint64_t a11, uint64_t a12, uint64_t a13, uint64_t a14,
                                           uint64_t a15, uint64_t a16, uint64_t a17, uint64_t a18);
using CircleAaFn                = void (*)(void* ctx, const int32_t* dabRect, double aaWidth);
using CircleHardFn              = void (*)(void* ctx, const int32_t* dabRect);
using EllipseAaFn               = void (*)(void* ctx, const int32_t* dabRect, double aaWidth, double thickness, double sinA, double cosA);
using EllipseHardFn             = void (*)(void* ctx, const int32_t* dabRect, double thickness, double sinA, double cosA);
using ThinEllipseAaFn           = void (*)(void* ctx, const int32_t* dabRect, double aaWidth, double innerMinor, double innerMajor, double sinA, double cosA);

struct HostCallTable {
    PinForReadFn              origPinForRead = nullptr;
    PinForWriteFn             origPinForWrite = nullptr;
    UnpinFn                   origUnpin = nullptr;
    TileRecordCopyFromFn      origCopyFrom = nullptr;
    TileRecordMoveFromFn      origMoveFrom = nullptr;
    BlockCompressFn           origCompress = nullptr;
    BlockEvictRawFn           origEvictRaw = nullptr;
    BlockBgCompressFn         origBgCompress = nullptr;
    TileRecordDtorFn          origTileDtor = nullptr;
    TileRecordCompactOrFreeFn origCompactOrFree = nullptr;
    TileRecordClearFn         origTileClear = nullptr;
    TileRecordResetBlockFn    origResetBlock = nullptr;
    BlockSerializeFn          origSerialize = nullptr;
    StrokeFlushFinishFn       origStrokeFlushFinish = nullptr;
    StrokeCompositeDirtyRectFn origStrokeCompositeDirtyRect = nullptr;
    ShouldUse2ThreadSplitFn   origShouldUse2ThreadSplit = nullptr;
    StrokeToLayerFn           origStrokeToLayer = nullptr;
    StrokeToLayerFn           origWet16StrokeToLayer = nullptr;
    AccessorMoveToFn          accessorMoveTo = nullptr;
    RenderDabFn               origRenderDab = nullptr;
    BlurGenFn                 origBlurGen = nullptr;
    RenderRibbonDabFn         origRenderRibbonDab = nullptr;
    CircleAaFn                origCircleAA = nullptr;
    CircleHardFn              origCircleHard = nullptr;
    ThinEllipseAaFn           origThinEllipseAA = nullptr;
    EllipseAaFn               origEllipseAA = nullptr;
    EllipseHardFn             origEllipseHard = nullptr;
    BrushOwnedSource::Api     readerApi{};
};

// -----------------------------------------------------------------------------
// Dedicated Single D3D11 Worker Thread (ZERO CSP native API calls!).
// -----------------------------------------------------------------------------
enum class WorkerOp : uint32_t {
    None = 0,
    Warmup,
    SubmitDab,
    SubmitDab2D,
    SubmitWetM3,
    SubmitWetM2,
    SubmitWetM1,
    BlurGenCarry,
    BlurGenSpatial,
    UploadM1Carry,
    ReadbackM1Carry,
    CompositeStrokeToLayer,
    LiquifyWarpBilinear,
    FlushAllKeepResident,
    FlushRectKeepResident,
    FlushAllAndEvict,
    BarrierReadBatched,
    BarrierUndoEvict,
    BarrierForeignWrite,
    BarrierTileLifecycle,
    DiscardAllDirty,
};

struct WorkerRequest {
    WorkerOp op = WorkerOp::None;
    uint64_t tipId = 0;
    uint32_t tipW = 0;
    uint32_t tipH = 0;
    const std::vector<uint32_t>* tipPixels = nullptr;
    uint64_t paperId = 0;
    uint32_t paperW = 1;
    uint32_t paperH = 1;
    const std::vector<uint32_t>* paperPixels = nullptr;
    uint64_t maskId = 0;
    const std::vector<uint32_t>* maskWords = nullptr;
    BrushLabVram::MaskDispatchParams maskParams{};
    const std::vector<BrushLabVram::TileRowSubmission>* dabRows = nullptr;
    uint32_t colorMixRowFlags = 0;
    uint32_t colorMixRowFgColorBgr = 0;
    uint32_t colorMixRowGainQ15 = 32768u;
    uint32_t colorMixRowPad = 0u;
    bool colorMixTipUpdate = false;
    BrushLabVram::ColorMixTipUpdateJob colorMixTipJob{};
    const std::vector<BrushLabVram::SingleTileDab2D>* dab2DTiles = nullptr;
    const std::vector<BrushLabVram::SingleTileWetM3>* wetM3Tiles = nullptr;
    const std::vector<BrushLabVram::SingleTileWetM2>* wetM2Tiles = nullptr;
    const std::vector<BrushLabVram::SingleTileWetM1>* wetM1Tiles = nullptr;
    const std::vector<uint64_t>* blurPixels = nullptr;
    bool useGpuCarry = false;
    BrushLabVram::BlurGenCarryCB blurGenCb{};
    BrushLabVram::BlurGenSpatialCB blurSpatialCb{};
    const std::vector<BrushLabVram::BlurGenCarryTileInput>* blurGenTiles = nullptr;
    uint8_t* m1CarryHostData = nullptr;
    int32_t m1CarryHostPitch = 0;
    int32_t m1CarryHostDim = 0;
    BrushLabVram::StrokeCompositeParams compositeParams{};
    const std::vector<BrushLabVram::StrokeCompositeTileInput>* compositeTiles = nullptr;
    const std::vector<uint8_t>* compositeMaskBytes = nullptr;
    uintptr_t colorMixActiveBaseImg = 0u;
    const std::vector<BrushLabVram::ColorMixPrefetchBaseTile>* colorMixPrefetchBaseTiles = nullptr;
    bool deferDestReadback = false;
    // Phase 23 Stage-2 GPU Liquify Bilinear Warp fields:
    const uint32_t* liquifySrcPixels = nullptr;
    uint32_t liquifySrcW = 0;
    uint32_t liquifySrcH = 0;
    int32_t liquifySrcOriginX = 0;
    int32_t liquifySrcOriginY = 0;
    const int32_t* liquifyDispXY = nullptr;
    uint32_t liquifyDstW = 0;
    uint32_t liquifyDstH = 0;
    int32_t liquifyDstOriginX = 0;
    int32_t liquifyDstOriginY = 0;
    uint8_t liquifyFillAlpha = 0;
    uint32_t liquifyNumCh = 3;
    uint32_t* liquifyOutPixels = nullptr;
    bool liquifyAccepted = false;
    uintptr_t blockA = 0;
    uintptr_t blockB = 0;
    int32_t flushRect[4] = {};
    bool preserveData = true;
    bool clearTexIds = false;
    bool resetColorMixTip = true;
    bool recreateDevice = false;
    // Outputs populated by worker before signaling done:
    bool ok = false;
    bool gpuCompositeWarmupOk = false;
    bool gpuBlurGenWarmupOk = false;
    bool wetM3LinWarmupOk = false;
    bool wetM3PercWarmupOk = false;
    bool wetM2LinWarmupOk = false;
    bool wetM2PercWarmupOk = false;
    bool wetM1LinWarmupOk = false;
    bool wetM1PercWarmupOk = false;
    bool compositeAccepted = false;
    bool destDeferred = false;
    bool blurGenAccepted = false;
    uint32_t affectedTiles = 0;
    uint32_t dirtyCountAfter = 0;
    uint32_t occupiedCountAfter = 0;
    BrushLabVram::SamplerAccumDelta samplerDelta{};
    std::vector<uintptr_t> drainedBlocks;
    BrushLabVram::DabDeviceStats deviceStats{};
    BrushLabVram::PoolStats poolStats{};
    BrushLabVram::VramMemoryBudget budgetAfter{};
    BrushLabVram::HardwareCalibration calibrationAfter{};
};

// 16K-pixel bit-exact GPU self-test executed on GPU worker startup before ready=true.
bool RunDeviceWarmupSelfTest(BrushLabVram::VramDabDevice& dev) {
    constexpr uint32_t kW = 128, kH = 128;
    std::vector<uint32_t> tip(kW * kH);
    std::vector<uint32_t> paper(17 * 19);
    std::vector<uint16_t> alphaPlane(kW * kH);
    std::vector<uint32_t> colorPlane(kW * kH);
    std::vector<BrushGpuCompute::Pixel> beforePx(kW * kH);

    for (size_t i = 0; i < tip.size(); ++i) {
        tip[i] = uint32_t((i * 13 + 1) & 255) | (uint32_t((i * 17 + 9) & 255) << 8);
        alphaPlane[i] = uint16_t((i * 137) % 32769);
        colorPlane[i] = uint32_t(i * 1234567) & 0x00ffffffu;
        beforePx[i] = {alphaPlane[i], colorPlane[i]};
    }
    for (size_t i = 0; i < paper.size(); ++i) paper[i] = uint32_t(i * 7) & 255u;

    BrushLabVram::TileKey key{0x1111, 0x2222, 0, 0, kW, kH};
    BrushLabVram::HostTileView host{};
    host.alphaData = reinterpret_cast<uint8_t*>(alphaPlane.data());
    host.alphaPitch = int32_t(kW * sizeof(uint16_t));
    host.colorData = reinterpret_cast<uint8_t*>(colorPlane.data());
    host.colorPitch = int32_t(kW * sizeof(uint32_t));
    host.alphaBlock = 0xaaaa0001;
    host.colorBlock = 0xaaaa0001;

    std::vector<BrushLabVram::TileRowSubmission> subs;
    subs.reserve(kH);
    BrushGpuCompute::Job scalarJob{};
    scalarJob.tip = tip;
    scalarJob.paper = paper;
    scalarJob.before = beforePx;
    scalarJob.rows.reserve(kH);

    for (uint32_t y = 0; y < kH; ++y) {
        BrushGpuCompute::Row r{};
        r.geometry[0] = y * kW;
        r.geometry[1] = kW;
        r.geometry[2] = kW;
        r.geometry[3] = kH;
        r.origin[0] = -32768;
        r.origin[1] = int32_t(y * 32768);
        r.origin[2] = 0;
        r.origin[3] = int32_t(y * 32768);
        r.step[0] = r.step[2] = 16384;
        r.flags[0] = r.flags[1] = 1;
        r.ink[0] = 27001;
        r.ink[1] = 30013;
        r.ink[3] = 1;
        r.colors[0] = 0x12efab;
        r.colors[1] = 0xfa4103;
        r.colors[2] = 713;
        r.colors[3] = y & 1u;
        r.paper[0] = 17;
        r.paper[1] = 19;
        r.paper[2] = -7;
        r.paper[3] = 11;
        r.location[0] = -129;
        r.location[1] = int32_t(y) - 33;
        r.affine[0] = 0xc0000000u;
        r.affine[1] = 1u;
        r.affine[2] = 0x20000000u;
        r.affine[3] = 0xffffffffu;
        scalarJob.rows.push_back(r);
        subs.push_back({key, host, r, 0, int32_t(y)});
    }

    dev.BindTip(0xdeadbeef0001ULL, kW, kH, tip);
    dev.BindPaper(0xdeadbeef0002ULL, 17, 19, paper);
    dev.SubmitDabRows(subs);
    dev.FlushAllDirtyAndEvict();
    std::vector<uintptr_t> ignored;
    dev.TakeDrainedBlocks(ignored);

    for (uint32_t y = 0; y < kH; ++y) {
        const auto& r = scalarJob.rows[y];
        for (uint32_t x = 0; x < kW; ++x) {
            const size_t idx = size_t(y) * kW + x;
            const auto exp = BrushOwnedBatch::ComputePixel(scalarJob, r, x, beforePx[idx]);
            if (alphaPlane[idx] != exp.alpha || colorPlane[idx] != exp.rgb) {
                return false;
            }
        }
    }
    dev.ResetTextureCacheIds();
    dev.ResetStats();
    return true;
}

// Startup 16x16 bit-exact 0-LSB prewarm & self-verification for all 3 wet-mix pipelines
// (WetM3 混色, WetM2 叠色/鲜艳/深沉, WetM1 渗化) across Linear & Perceptual modes.
// Eliminates lazy CreateComputeShader JIT stalls and 64K-pixel first-dab CPU verification
// freezes when switching between Base Color Mixing modes!
void RunWetPipelinesWarmupSelfTest(
    BrushLabVram::VramDabDevice& dev,
    bool& outM3Lin, bool& outM3Perc,
    bool& outM2Lin, bool& outM2Perc,
    bool& outM1Lin, bool& outM1Perc) noexcept
{
    outM3Lin = outM3Perc = outM2Lin = outM2Perc = outM1Lin = outM1Perc = false;
    try {
        dev.PrewarmWetResources();

        constexpr uint32_t kW = 16u, kH = 16u;
        constexpr size_t kN = size_t(kW) * size_t(kH);
        std::vector<uint32_t> tip(kN);
        std::vector<uint32_t> paper(1, 0u);
        BrushLabVram::MaskDispatchParams noMask{};
        std::vector<uint32_t> noMaskWords;
        for (size_t i = 0; i < kN; ++i) {
            const uint32_t a = static_cast<uint32_t>((i * 13u + 19u) & 255u);
            const uint32_t g = static_cast<uint32_t>((i * 29u + 7u) & 255u);
            tip[i] = a | (g << 8);
        }
        dev.BindTip(0xdeadbeef1001ULL, kW, kH, tip);
        dev.BindPaper(0xdeadbeef1002ULL, 1u, 1u, paper);
        dev.ClearMask();

        auto cleanup = [&]() {
            dev.FlushAllDirtyAndEvict();
            std::vector<uintptr_t> ignored;
            dev.TakeDrainedBlocks(ignored);
        };

        // 1. Mode M3 (混色): Linear (0) + Perceptual (1)
        for (uint32_t pMode = 0u; pMode < 2u; ++pMode) {
            std::vector<uint16_t> aPlane(kN), cPlane(kN * 4u);
            std::vector<BrushLabVram::Pixel16> before(kN);
            for (size_t i = 0; i < kN; ++i) {
                const uint16_t a16 = (i % 5u == 0u) ? 0u : static_cast<uint16_t>((i * 1733u + 4111u) & 0xFFFFu);
                const uint16_t b16 = static_cast<uint16_t>((i * 2111u + 901u) & 0xFFFFu);
                const uint16_t g16 = static_cast<uint16_t>((i * 3571u + 1303u) & 0xFFFFu);
                const uint16_t r16 = static_cast<uint16_t>((i * 4219u + 2017u) & 0xFFFFu);
                aPlane[i] = a16;
                cPlane[i * 4u + 0u] = b16;
                cPlane[i * 4u + 1u] = g16;
                cPlane[i * 4u + 2u] = r16;
                cPlane[i * 4u + 3u] = 0u;
                before[i] = {uint32_t(a16), uint32_t(b16) | (uint32_t(g16) << 16), uint32_t(r16)};
            }
            BrushLabVram::SingleTileWetM3 job{};
            job.key = {0x7001u + pMode, 0x7011u + pMode, 0, 0, kW, kH};
            job.host.alphaData = reinterpret_cast<uint8_t*>(aPlane.data());
            job.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
            job.host.colorData = reinterpret_cast<uint8_t*>(cPlane.data());
            job.host.colorPitch = int32_t(kW * 4u * sizeof(uint16_t));
            job.host.wetBlock = 0x7101u + pMode;
            auto& d = job.desc;
            d.clipX = 0; d.clipY = 0; d.width = kW; d.height = kH;
            d.tipW = kW; d.tipH = kH; d.clampX = 1; d.clampY = 1;
            d.origin0X = 0; d.origin0Y = 0; d.origin2X = 0; d.origin2Y = 16384;
            d.stepX0 = 16384; d.stepY0 = 0; d.stepX2 = 16384; d.stepY2 = 0;
            d.rowStepX0 = 0; d.rowStepY0 = 32768; d.rowStepX2 = 0; d.rowStepY2 = 32768;
            d.inkDensity = 27000u; d.paintAlpha = 50000u;
            d.brushR = 52000u; d.brushG = 18000u; d.brushB = 41000u;
            d.perceptualMode = pMode; d.perceptualBrightness = pMode ? 2u : 0u;
            d.samplerEnabled = 1u; d.samplerPerceptual = pMode; d.samplerBrightness = pMode ? 2u : 0u;

            std::vector<BrushLabVram::SingleTileWetM3> tiles{job};
            BrushLabVram::SamplerAccumDelta gpuSamp{};
            dev.SubmitWetM3Tiles(tiles, &gpuSamp);
            cleanup();

            BrushLabVram::SamplerAccumDelta expSamp{};
            bool ok = true;
            for (uint32_t y = 0; y < kH && ok; ++y) {
                for (uint32_t x = 0; x < kW; ++x) {
                    const size_t i = size_t(y) * kW + x;
                    const auto exp = ComputeWetM3Pixel(tip, paper, noMask, noMaskWords, d, x, y, before[i], &expSamp);
                    if (aPlane[i] != uint16_t(exp.alphaMask & 0xFFFFu) ||
                        cPlane[i * 4u + 0u] != uint16_t(exp.bg & 0xFFFFu) ||
                        cPlane[i * 4u + 1u] != uint16_t(exp.bg >> 16) ||
                        cPlane[i * 4u + 2u] != uint16_t(exp.rx & 0xFFFFu) ||
                        cPlane[i * 4u + 3u] != uint16_t(exp.rx >> 16)) {
                        ok = false;
                        break;
                    }
                }
            }
            if (ok && (gpuSamp.sumA != expSamp.sumA || gpuSamp.sumR != expSamp.sumR ||
                       gpuSamp.sumG != expSamp.sumG || gpuSamp.sumB != expSamp.sumB ||
                       gpuSamp.count != expSamp.count)) {
                ok = false;
            }
            if (pMode == 0u) outM3Lin = ok;
            else outM3Perc = ok;
        }

        // 2. Mode M2 (叠色 / 鲜艳 / 深沉): Linear (0) + Perceptual (1)
        for (uint32_t pMode = 0u; pMode < 2u; ++pMode) {
            std::vector<uint16_t> aPlane(kN), cPlane(kN * 4u);
            std::vector<uint8_t> uAlpha(kN), uColor(kN * 4u);
            std::vector<BrushLabVram::Pixel16> before(kN);
            std::vector<uint32_t> uPacked(kN);
            for (size_t i = 0; i < kN; ++i) {
                const uint16_t a16 = (i % 4u == 0u) ? 0u : static_cast<uint16_t>((i * 131u + 9000u) % 32769u);
                const uint16_t b16 = static_cast<uint16_t>((i * 1997u + 503u) & 0xFFFFu);
                const uint16_t g16 = static_cast<uint16_t>((i * 3011u + 1117u) & 0xFFFFu);
                const uint16_t r16 = static_cast<uint16_t>((i * 4093u + 2207u) & 0xFFFFu);
                aPlane[i] = a16;
                cPlane[i * 4u + 0u] = b16;
                cPlane[i * 4u + 1u] = g16;
                cPlane[i * 4u + 2u] = r16;
                cPlane[i * 4u + 3u] = 0u;
                before[i] = {uint32_t(a16), uint32_t(b16) | (uint32_t(g16) << 16), uint32_t(r16)};
                const uint8_t ua = (i % 7u == 0u) ? 0u : static_cast<uint8_t>((i * 17u + 64u) & 255u);
                const uint8_t ub = static_cast<uint8_t>((i * 23u + 31u) & 255u);
                const uint8_t ug = static_cast<uint8_t>((i * 41u + 83u) & 255u);
                const uint8_t ur = static_cast<uint8_t>((i * 59u + 127u) & 255u);
                uAlpha[i] = ua;
                uColor[i * 4u + 0u] = ub; uColor[i * 4u + 1u] = ug; uColor[i * 4u + 2u] = ur; uColor[i * 4u + 3u] = 0u;
                uPacked[i] = ua ? (uint32_t(ua) | (uint32_t(ub) << 8) | (uint32_t(ug) << 16) | (uint32_t(ur) << 24)) : 0u;
            }
            BrushLabVram::SingleTileWetM2 job{};
            job.key = {0x7201u + pMode, 0x7211u + pMode, 0, 0, kW, kH};
            job.host.alphaData = reinterpret_cast<uint8_t*>(aPlane.data());
            job.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
            job.host.colorData = reinterpret_cast<uint8_t*>(cPlane.data());
            job.host.colorPitch = int32_t(kW * 4u * sizeof(uint16_t));
            job.host.wetBlock = 0x7301u + pMode;
            job.host.alphaBlock = 0x7311u + pMode;
            job.hasUnderlay = true;
            job.underlayKey = {0x7401u + pMode, 0, 0, kW, kH};
            job.underlayHost.alphaData = uAlpha.data();
            job.underlayHost.alphaPitch = int32_t(kW);
            job.underlayHost.colorData = uColor.data();
            job.underlayHost.colorPitch = int32_t(kW * 4u);
            job.underlayHost.colorStep = 4;
            job.underlayHost.pagedBlock = 0x7411u + pMode;
            job.underlayHost.gen = 1u;
            auto& d = job.desc;
            d.clipX = 0; d.clipY = 0; d.width = kW; d.height = kH;
            d.tipW = kW; d.tipH = kH; d.clampX = 1; d.clampY = 1;
            d.origin0X = 0; d.origin0Y = 0; d.origin2X = 0; d.origin2Y = 16384;
            d.stepX0 = 16384; d.stepY0 = 0; d.stepX2 = 16384; d.stepY2 = 0;
            d.rowStepX0 = 0; d.rowStepY0 = 32768; d.rowStepX2 = 0; d.rowStepY2 = 32768;
            d.inkDensity = 26000u; d.targetAlpha = 28000u; d.maxMode = 0u;
            d.tipMode = 1u; d.mainR8 = 210u; d.mainG8 = 95u; d.mainB8 = 160u;
            d.subR8 = 40u; d.subG8 = 180u; d.subB8 = 220u;
            d.tipPerceptual = pMode; d.perceptualMode = pMode; d.perceptualBrightness = pMode ? 2u : 0u;
            d.paintAmt = 16384u; d.sampA = 48000u;
            d.sampW = static_cast<uint32_t>((uint64_t(32768u - d.paintAmt) * uint64_t(d.sampA)) / 65535u);
            d.sampR16 = 30000u; d.sampG16 = 44000u; d.sampB16 = 22000u;
            d.samplerEnabled = 1u; d.samplerPerceptual = pMode; d.samplerBrightness = pMode ? 2u : 0u;

            std::vector<BrushLabVram::SingleTileWetM2> tiles{job};
            BrushLabVram::SamplerAccumDelta gpuSamp{};
            dev.SubmitWetM2Tiles(tiles, &gpuSamp);
            cleanup();

            BrushLabVram::SamplerAccumDelta expSamp{};
            bool ok = true;
            for (uint32_t y = 0; y < kH && ok; ++y) {
                for (uint32_t x = 0; x < kW; ++x) {
                    const size_t i = size_t(y) * kW + x;
                    const auto exp = ComputeWetM2Pixel(tip, paper, noMask, noMaskWords, d, x, y, before[i], uPacked[i], &expSamp);
                    if (aPlane[i] != uint16_t(exp.alphaMask & 0xFFFFu) ||
                        cPlane[i * 4u + 0u] != uint16_t(exp.bg & 0xFFFFu) ||
                        cPlane[i * 4u + 1u] != uint16_t(exp.bg >> 16) ||
                        cPlane[i * 4u + 2u] != uint16_t(exp.rx & 0xFFFFu) ||
                        cPlane[i * 4u + 3u] != uint16_t(exp.rx >> 16)) {
                        ok = false;
                        break;
                    }
                }
            }
            if (ok && (gpuSamp.sumA != expSamp.sumA || gpuSamp.sumR != expSamp.sumR ||
                       gpuSamp.sumG != expSamp.sumG || gpuSamp.sumB != expSamp.sumB ||
                       gpuSamp.count != expSamp.count)) {
                ok = false;
            }
            if (pMode == 0u) outM2Lin = ok;
            else outM2Perc = ok;
        }

        // 3. Mode M1 (渗化): Linear (0) + Perceptual (1)
        for (uint32_t pMode = 0u; pMode < 2u; ++pMode) {
            std::vector<uint16_t> aPlane(kN), cPlane(kN * 4u);
            std::vector<uint64_t> blurBuf(kN);
            std::vector<BrushLabVram::Pixel16> before(kN);
            for (size_t i = 0; i < kN; ++i) {
                const uint16_t a16 = (i % 5u == 0u) ? 0u : static_cast<uint16_t>((i * 1553u + 3779u) & 0xFFFFu);
                const uint16_t b16 = static_cast<uint16_t>((i * 1117u + 2909u) & 0xFFFFu);
                const uint16_t g16 = static_cast<uint16_t>((i * 4211u + 1709u) & 0xFFFFu);
                const uint16_t r16 = static_cast<uint16_t>((i * 2903u + 5101u) & 0xFFFFu);
                aPlane[i] = a16;
                cPlane[i * 4u + 0u] = b16;
                cPlane[i * 4u + 1u] = g16;
                cPlane[i * 4u + 2u] = r16;
                cPlane[i * 4u + 3u] = 0u;
                before[i] = {uint32_t(a16), uint32_t(b16) | (uint32_t(g16) << 16), uint32_t(r16)};
                const uint16_t ba = (i % 6u == 0u) ? 0u : static_cast<uint16_t>((i * 2017u + 1409u) & 0xFFFFu);
                const uint16_t bb = static_cast<uint16_t>((i * 2777u + 613u) & 0xFFFFu);
                const uint16_t bg = static_cast<uint16_t>((i * 1999u + 1231u) & 0xFFFFu);
                const uint16_t br = static_cast<uint16_t>((i * 3811u + 887u) & 0xFFFFu);
                blurBuf[i] = uint64_t(bb) | (uint64_t(bg) << 16) | (uint64_t(br) << 32) | (uint64_t(ba) << 48);
            }
            BrushLabVram::SingleTileWetM1 job{};
            job.key = {0x7501u + pMode, 0x7511u + pMode, 0, 0, kW, kH};
            job.host.alphaData = reinterpret_cast<uint8_t*>(aPlane.data());
            job.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
            job.host.colorData = reinterpret_cast<uint8_t*>(cPlane.data());
            job.host.colorPitch = int32_t(kW * 4u * sizeof(uint16_t));
            job.host.wetBlock = 0x7601u + pMode;
            auto& d = job.desc;
            d.clipX = 0; d.clipY = 0; d.width = kW; d.height = kH;
            d.tipW = kW; d.tipH = kH; d.clampX = 1; d.clampY = 1;
            d.origin0X = 0; d.origin0Y = 0; d.origin2X = 0; d.origin2Y = 16384;
            d.stepX0 = 16384; d.stepY0 = 0; d.stepX2 = 16384; d.stepY2 = 0;
            d.rowStepX0 = 0; d.rowStepY0 = 32768; d.rowStepX2 = 0; d.rowStepY2 = 32768;
            d.inkDensity = 26000u; d.paintAlpha = 50000u;
            d.brushR = 54000u; d.brushG = 22000u; d.brushB = 39000u;
            d.perceptualMode = pMode; d.perceptualBrightness = pMode ? 2u : 0u;
            d.paintAmt = 18000u; d.alphaAmt = 24000u;
            d.blurOriginX = 0; d.blurOriginY = 0; d.blurDim = int32_t(kW);
            d.blurSubX = 0; d.blurSubY = 0; d.blurSubW = kW; d.blurSubH = kH;

            std::vector<BrushLabVram::SingleTileWetM1> tiles{job};
            dev.SubmitWetM1Tiles(tiles, blurBuf, /*useGpuCarry=*/false);
            cleanup();

            bool ok = true;
            for (uint32_t y = 0; y < kH && ok; ++y) {
                for (uint32_t x = 0; x < kW; ++x) {
                    const size_t i = size_t(y) * kW + x;
                    const auto exp = ComputeWetM1Pixel(tip, paper, noMask, noMaskWords, blurBuf, d, x, y, before[i]);
                    if (aPlane[i] != uint16_t(exp.alphaMask & 0xFFFFu) ||
                        cPlane[i * 4u + 0u] != uint16_t(exp.bg & 0xFFFFu) ||
                        cPlane[i * 4u + 1u] != uint16_t(exp.bg >> 16) ||
                        cPlane[i * 4u + 2u] != uint16_t(exp.rx & 0xFFFFu) ||
                        cPlane[i * 4u + 3u] != uint16_t(exp.rx >> 16)) {
                        ok = false;
                        break;
                    }
                }
            }
            if (pMode == 0u) outM1Lin = ok;
            else outM1Perc = ok;
        }

        dev.ResetTextureCacheIds();
        dev.ResetStats();
    } catch (...) {
        outM3Lin = outM3Perc = outM2Lin = outM2Perc = outM1Lin = outM1Perc = false;
    }
}

bool DisabledBySentinel() noexcept {
    wchar_t localApp[MAX_PATH]{};
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, MAX_PATH);
    if (!n || n >= MAX_PATH - 32) return false;
    wchar_t path[MAX_PATH]{};
    swprintf_s(path, L"%s\\CSPPlus\\DISABLE_VRAM", localApp);
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

bool ParallelSplitSuppressDisabledBySentinel() noexcept {
    wchar_t localApp[MAX_PATH]{};
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, MAX_PATH);
    if (!n || n >= MAX_PATH - 48) return false;
    wchar_t path[MAX_PATH]{};
    swprintf_s(path, L"%s\\CSPPlus\\DISABLE_PARALLEL_SPLIT_SUPPRESS", localApp);
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

bool GpuCompositeDisabledBySentinel() noexcept {
    wchar_t localApp[MAX_PATH]{};
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, MAX_PATH);
    if (!n || n >= MAX_PATH - 48) return false;
    wchar_t path[MAX_PATH]{};
    swprintf_s(path, L"%s\\CSPPlus\\DISABLE_GPU_COMPOSITE", localApp);
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

bool GpuDestResidentDisabledBySentinel() noexcept {
    wchar_t localApp[MAX_PATH]{};
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, MAX_PATH);
    if (!n || n >= MAX_PATH - 56) return false;
    wchar_t path[MAX_PATH]{};
    swprintf_s(path, L"%s\\CSPPlus\\DISABLE_GPU_DEST_RESIDENT", localApp);
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

bool GpuBlurGenDisabledBySentinel() noexcept {
    wchar_t localApp[MAX_PATH]{};
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, MAX_PATH);
    if (!n || n >= MAX_PATH - 48) return false;
    wchar_t path[MAX_PATH]{};
    swprintf_s(path, L"%s\\CSPPlus\\DISABLE_GPU_BLURGEN", localApp);
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

uint8_t TipSamplingModeBySentinel() noexcept {
    wchar_t localApp[MAX_PATH]{};
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, MAX_PATH);
    if (!n || n >= MAX_PATH - 40) return 0u;
    wchar_t path[MAX_PATH]{};
    swprintf_s(path, L"%s\\CSPPlus\\ENABLE_VRAM_MIPMAP", localApp);
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) return 0u;
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"rb") == 0 && f) {
        char buf[8]{};
        const size_t rd = std::fread(buf, 1, sizeof(buf) - 1, f);
        std::fclose(f);
        for (size_t i = 0; i < rd; ++i) {
            if (buf[i] == '2') return 2u;
            if (buf[i] == '1') return 1u;
            if (buf[i] == '0') return 0u;
        }
    }
    return 1u;
}

uint32_t NaturalMediaModeBySentinel() noexcept {
    wchar_t localApp[MAX_PATH]{};
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, MAX_PATH);
    if (!n || n >= MAX_PATH - 48) return 0u;
    wchar_t path[MAX_PATH]{};
    swprintf_s(path, L"%s\\CSPPlus\\ENABLE_NATURAL_MEDIA", localApp);
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) return 0u;
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"rb") == 0 && f) {
        char buf[8]{};
        const size_t rd = std::fread(buf, 1, sizeof(buf) - 1, f);
        std::fclose(f);
        for (size_t i = 0; i < rd; ++i) {
            if (buf[i] == '3') return 3u;
            if (buf[i] == '2') return 2u;
            if (buf[i] == '1') return 1u;
            if (buf[i] == '0') return 0u;
        }
    }
    return 3u;
}

// -----------------------------------------------------------------------------
// Global Engine Singleton (pinned process lifetime, zero teardown in DllMain).
// -----------------------------------------------------------------------------
thread_local bool gInVramDabEligible = false;
thread_local bool gInVramHostInternal = false;

struct EngineState {
    // Lock order invariant (strictly unidirectional, acyclic):
    //   renderDabMutex_ -> BrushGpuBatch::lease -> hostMutex_ -> workerMutex_ -> statsMutex_
    //   hostMutex_ -> origUnpin / origPinForRead (PagedBlock+0x40)
    // NEVER acquire hostMutex_ while holding PagedBlock+0x40!
    // GPU worker thread ONLY locks workerMutex_ and statsMutex_ (ZERO CSP APIs).
    std::recursive_mutex renderDabMutex_;
    std::mutex hostMutex_;
    std::mutex workerMutex_;
    std::mutex statsMutex_;
    std::condition_variable workerCv_;
    std::condition_variable doneCv_;
    std::condition_variable spaceCv_;

    static constexpr size_t kAsyncQueueCap = 128;
    static constexpr size_t kHostTipCacheSlots = BrushLabVram::kTipCacheSlots; // 32 slots matching VramDabDevice
    static constexpr size_t kMaxFastTipWatch = 256;

    enum class AsyncPacketKind : uint8_t {
        DabRows = 0,
        Dab2D   = 1,
        WetM3   = 2,
        WetM2   = 3,
    };

    struct AsyncDabPacket {
        AsyncPacketKind kind = AsyncPacketKind::DabRows;
        bool isDab2D = false;
        uint64_t tipId = 0;
        uint32_t tipW = 0;
        uint32_t tipH = 0;
        bool hasTipPixels = false;
        std::vector<uint32_t> tipPixels;
        uint64_t paperId = 0;
        uint32_t paperW = 1;
        uint32_t paperH = 1;
        bool hasPaperPixels = false;
        std::vector<uint32_t> paperPixels;
        uint64_t maskId = 0;
        bool hasMaskWords = false;
        BrushLabVram::MaskDispatchParams maskParams{};
        std::vector<uint32_t> maskWords;
        std::vector<BrushLabVram::TileRowSubmission> dabRows;
        uint32_t colorMixRowFlags = 0;
        uint32_t colorMixRowFgColorBgr = 0;
        uint32_t colorMixRowGainQ15 = 32768u;
        uint32_t colorMixRowPad = 0u;
        bool colorMixTipUpdate = false;
        BrushLabVram::ColorMixTipUpdateJob colorMixTipJob{};
        std::vector<BrushLabVram::SingleTileDab2D> dab2DTiles;
        std::vector<BrushLabVram::SingleTileWetM3> wetM3Tiles;
        std::vector<BrushLabVram::SingleTileWetM2> wetM2Tiles;
    };

    // Displacement-cadence sampler state for native Wet M3 (混色) and Wet M2 (叠色).
    // Skips redundant per-dab D3D11_MAP_READ stalls on dense low-spacing strokes while
    // keeping dab #0, pickup passes, first-dab 0-LSB verification, and mockMode tests exact.
    struct NativeWetSamplerCadence {
        void* ctx = nullptr;
        double lastX = 0.0;
        double lastY = 0.0;
        uint32_t skipped = 0;
        bool valid = false;
        BrushLabVram::SamplerAccumDelta lastDelta{};
        void Reset() noexcept {
            ctx = nullptr;
            lastX = 0.0;
            lastY = 0.0;
            skipped = 0;
            valid = false;
            lastDelta = {};
        }
    };
    NativeWetSamplerCadence nativeM3Cadence_{};
    NativeWetSamplerCadence nativeM2Cadence_{};
    std::atomic<bool> nativeWetCadenceEnabled_{true};
    std::atomic<bool> nativeWetCadenceTestOverride_{false};
    std::atomic<uint64_t> wetSamplerCadenceSkips_{0};
    std::atomic<uint32_t> underlayPoolMaxSlots_{256u};
    double nativeM3CurCx_ = 0.0, nativeM3CurCy_ = 0.0, nativeM3CurDiam_ = 4.0;
    std::unordered_map<BrushLabVram::UnderlayTileKey, uintptr_t, BrushLabVram::UnderlayTileKeyHash> hostUnderlayMirroredKeys_;

    void EraseMirroredUnderlayBlockLocked(uintptr_t blk) noexcept {
        if (!blk || hostUnderlayMirroredKeys_.empty()) return;
        for (auto it = hostUnderlayMirroredKeys_.begin(); it != hostUnderlayMirroredKeys_.end(); ) {
            if (it->second == blk) it = hostUnderlayMirroredKeys_.erase(it);
            else ++it;
        }
    }

    // Decoupled Channel C ColorMix Vivid / Deep Wet-Mix & Scheme 2 2D Reservoir controller
    // (full implementation isolated in WetMixPipeline.h).
    BrushLabColorMix::WetController colorMix_{};
    std::atomic<uintptr_t> activeVramCtx_{0u};
    // P1-3: Mirrors whether CSPMODVP.dll has been notified that BrushLab GPU StrokeToLayer
    // is active (i.e. CSPMODVP's HookStrokeToLayer is suppressing its own CPU NormTrans).
    // Prevents double NormTrans execution during the warmup window before gpuCompositeReady_ flips true.
    std::atomic<bool> companionGpuActiveNotified_{false};

    void SetCompanionGpuActiveNotified(bool active) noexcept {
        companionGpuActiveNotified_.store(active, std::memory_order_release);
        if (!mockMode_) {
            NotifyCompanionBrushLabGpuActive(active);
        }
    }

    bool ShouldPostApplyCpuNormTrans(bool needCpuNormTrans) const noexcept {
        return needCpuNormTrans && companionGpuActiveNotified_.load(std::memory_order_acquire);
    }
    uint32_t dabColorMixRowFlags_ = 0u;
    uint32_t dabColorMixRowFgColorBgr_ = 0u;
    uint32_t dabColorMixRowGainQ15_ = 32768u;
    uint32_t dabColorMixRowPad_ = 0u;
    uint32_t dabColorMixFlags_ = 0u;
    uint32_t dabColorMixFgBgr_ = 0u;
    uint32_t dabColorMixGainQ15_ = 32768u;
    bool     dabColorMixHasFg_ = false;
    bool     dabColorMixTipUpdate_ = false;
    BrushLabVram::ColorMixTipUpdateJob dabColorMixTipJob_{};
    std::unordered_set<uint64_t> colorMixPrefetchedBaseKeys_;
    uintptr_t colorMixPrefetchedBaseImg_ = 0u;
    std::vector<uint32_t> dabCircleLutPixels_;
    uint64_t dabCircleLutHash_ = 0u;
    std::atomic<bool> circleHooksInstalled_{false};
    std::atomic<uint64_t> circleWetM2Dabs_{0u};

    void ResetColorMixStrokeState() noexcept {
        colorMix_.ResetStroke();
        colorMixPrefetchedBaseKeys_.clear();
        colorMixPrefetchedBaseImg_ = 0u;
    }

    void PrepareColorMixSolidTipUpdate(
        const ColorMixMath::ColorMixBrushStateV2& st,
        uint32_t fgBgr, uint32_t inkDensity15, uint32_t targetAlpha15, bool maxMode,
        int32_t cL, int32_t cT, int32_t cR, int32_t cB) noexcept
    {
        colorMix_.PrepareSolidTipUpdate(
            st, fgBgr, inkDensity15, targetAlpha15, maxMode,
            cL, cT, cR, cB, gInStrokeFlushFinish, mockMode_,
            dabColorMixTipUpdate_, dabColorMixTipJob_);
    }

    HostCallTable calls_{};
    uintptr_t hostBase_ = 0;
    uint64_t hostImageSize_ = 0;
    uint32_t readerSeekRva_ = 0;
    bool mockMode_ = false;
    bool mockUseAutoBudget_ = false;
    uint32_t poolMaxSlots_ = 256;
    uint32_t dirtyPressureSlots_ = 192;
    uint32_t maxDabTiles_ = 256;
    size_t maxTipPixels_ = 4ULL * 1024ULL * 1024ULL;
    size_t tipCacheMaxBytes_ = 64ULL * 1024ULL * 1024ULL;
    BrushLabVram::VramMemoryBudget activeBudget_{};
    BrushLabVram::HardwareCalibration activeCalibration_{};
    int64_t qpcFreq_ = 1;
    int64_t displayPaceTicks_ = 0;
    std::atomic<int64_t> compositePaceTicks_{0};
    std::atomic<uint32_t> compositePaceMs_{14u};
    std::atomic<bool> compositePaceExplicit_{false};
    std::atomic<uint32_t> microCoalesceUs_{180u};
    std::atomic<uint32_t> megaCoalesceUs_{350u};

    // Phase 9A: VSync-Paced StrokeToLayer Composite Coalescer (NEVER held across orig calls or inside hostMutex_).
    std::mutex compositeMutex_;
    std::atomic<bool> compositePacerHooked_{false};
    std::atomic<bool> compositePacerEnabled_{true};
    uint32_t strokeFlushFinishRva_ = 0;
    bool burstCompositeActive_ = false;
    void* activeCompositeEngine_ = nullptr;
    uint32_t strokeCompositeCount_ = 0;
    int64_t lastCompositeQpc_ = 0;
    int64_t lastCompositeCallQpc_ = 0;
    uint32_t rapidCompositeStreak_ = 0;
    bool hasPendingComposite_ = false;
    std::atomic<bool> hasPendingCompositeAtomic_{false};
    void* pendingCompositeEngine_ = nullptr;
    DWORD pendingCompositeThread_ = 0;
    int32_t pendingCompositeRect_[4]{};
    uint32_t deferredCompositeCount_ = 0;
    std::atomic<uint64_t> strokeCompositesDeferred_{0};
    std::atomic<uint64_t> strokeCompositesFlushed_{0};
    std::atomic<uint32_t> compositeLastRejectMask_{0};

    // Phase 12: >600px (and >200/300/400px wet) 2-thread split suppression state (lock-free atomics only!).
    std::atomic<bool> parallelSplitHooked_{false};
    std::atomic<bool> parallelSplitSuppressEnabled_{true};
    std::atomic<uint64_t> parallelSplitsSuppressed_{0};

    // Phase 14 / 20A: Full GPU StrokeToLayer VRAM Compositor + DestLayer VRAM Residency (0-LSB!)
    std::atomic<bool> gpuCompositeHooked_{false};
    std::atomic<bool> gpuCompositeReady_{false};
    std::atomic<bool> gpuCompositeEnabled_{true};
    std::atomic<bool> gpuDestResidentEnabled_{true};
    uint32_t stlFlagOff_ = 0x1e0u;
    uint32_t stlColorROff_ = 0x1ccu;
    std::atomic<uint64_t> gpuStrokeComposites_{0};
    std::atomic<uint64_t> gpuStrokeCompositeTiles_{0};
    std::atomic<uint64_t> gpuStrokeCompositeFallbacks_{0};
    std::atomic<uint64_t> gpuStrokeCompositeColorStrokes_{0};
    std::atomic<uint64_t> gpuDualBrushComposites_{0};
    std::atomic<uint32_t> gpuCompositeLastRejectMask_{0};
    std::atomic<uint32_t> compositeDiagFlags_{0};
    // Tracks StrokeAlphaImage -> resident {TileKey, alphaBlock} submitted during the active stroke (under hostMutex_).
    struct TrackedStrokeTile {
        BrushLabVram::TileKey key{};
        uintptr_t alphaBlock = 0;
    };
    std::unordered_map<uintptr_t, std::vector<TrackedStrokeTile>> vramStrokeAlphaTiles_;
    struct TrackedWetStrokeTile {
        BrushLabVram::TileKey key{};
        uintptr_t alphaBlock = 0;
        uintptr_t colorBlock = 0;
    };
    std::unordered_map<uintptr_t, std::vector<TrackedWetStrokeTile>> vramWetStrokeTiles_;
    std::atomic<bool> wet16CompositeHooked_{false};

    // Phase 15A/15B/20B: Mode M1 Full-VRAM BlurGen Carry + 2-Pass Spatial Blur + Dual/Ribbon Serialization.
    std::atomic<bool> gpuBlurGenHooked_{false};
    std::atomic<bool> gpuBlurGenReady_{false};
    std::atomic<bool> gpuBlurGenEnabled_{true};
    std::atomic<uint64_t> gpuBlurGenCarries_{0};
    std::atomic<uint64_t> gpuBlurGenSpatial_{0};
    std::atomic<uint64_t> gpuBlurGenFallbacks_{0};
    std::atomic<uint64_t> gpuBlurGenHostSyncs_{0};
    std::atomic<uint32_t> gpuBlurGenLastRejectMask_{0};
    std::atomic<uint32_t> gpuBlurGenLastDim_{0};
    std::atomic<uint32_t> gpuBlurGenLastW_{0};
    std::atomic<uint32_t> gpuBlurGenLastH_{0};
    std::atomic<uint32_t> gpuBlurGenLastRadius_{0};
    std::atomic<uint32_t> gpuBlurGenLastMode_{0};
    std::atomic<uint32_t> gpuBlurGenLastStretch_{0};
    std::atomic<bool> ribbonBrushHooked_{false};
    std::atomic<uint64_t> ribbonDabsSerialized_{0};
    void* m1CarryBlurObj_ = nullptr;
    int32_t m1CarryDim_ = 0;
    bool m1CarryGpuValid_ = false;
    std::atomic<bool> m1CarryGpuValidFast_{false};
    bool m1CarryDirtyHost_ = false;
    bool dabUseGpuCarry_ = false;

    void RecordVramStrokeTileLocked(const BrushLabVram::TileKey& k, uintptr_t alphaBlock) noexcept {
        if (!k.alphaImage || !k.width || !k.height) return;
        try {
            auto& vec = vramStrokeAlphaTiles_[k.alphaImage];
            for (auto& existing : vec) {
                if (existing.key == k) {
                    existing.alphaBlock = alphaBlock;
                    return;
                }
            }
            if (vec.size() < 4096u) vec.push_back({k, alphaBlock});
        } catch (...) {}
    }

    void RecordVramWetStrokeTileLocked(const BrushLabVram::TileKey& k, uintptr_t alphaBlock, uintptr_t colorBlock) noexcept {
        if (!k.alphaImage || !k.width || !k.height) return;
        try {
            auto& vec = vramWetStrokeTiles_[k.alphaImage];
            for (auto& existing : vec) {
                if (existing.key == k) {
                    existing.alphaBlock = alphaBlock;
                    existing.colorBlock = colorBlock;
                    return;
                }
            }
            if (vec.size() < 4096u) vec.push_back({k, alphaBlock, colorBlock});
        } catch (...) {}
    }

    void EraseVramWetStrokeBlockLocked(uintptr_t blk) noexcept {
        if (!blk || vramWetStrokeTiles_.empty()) return;
        for (auto it = vramWetStrokeTiles_.begin(); it != vramWetStrokeTiles_.end(); ) {
            auto& vec = it->second;
            for (size_t i = 0; i < vec.size(); ) {
                if (vec[i].alphaBlock == blk || vec[i].colorBlock == blk) {
                    vec[i] = vec.back();
                    vec.pop_back();
                } else {
                    ++i;
                }
            }
            if (vec.empty()) it = vramWetStrokeTiles_.erase(it);
            else ++it;
        }
    }

    void EraseVramStrokeBlockLocked(uintptr_t blk) noexcept {
        if (!blk) return;
        EraseVramWetStrokeBlockLocked(blk);
        EraseMirroredUnderlayBlockLocked(blk);
        if (vramStrokeAlphaTiles_.empty()) return;
        for (auto it = vramStrokeAlphaTiles_.begin(); it != vramStrokeAlphaTiles_.end(); ) {
            auto& vec = it->second;
            for (size_t i = 0; i < vec.size(); ) {
                if (vec[i].alphaBlock == blk) {
                    vec[i] = vec.back();
                    vec.pop_back();
                } else {
                    ++i;
                }
            }
            if (vec.empty()) it = vramStrokeAlphaTiles_.erase(it);
            else ++it;
        }
    }
    std::atomic<uintptr_t> suppressedSplitSettings_{0};
    std::atomic<uint64_t> strokeStartDabsSubmitted_{0};
    std::atomic<uint64_t> strokeRenderDabCalls_{0};
    static constexpr size_t kCpuOnlySettingsCap = 8;
    std::array<std::atomic<uintptr_t>, kCpuOnlySettingsCap> cpuOnlySettingsRing_{};
    std::atomic<uint32_t> cpuOnlySettingsWrite_{0};

    bool IsCpuOnlyBrushSettings(uintptr_t settingsPtr) const noexcept {
        if (!settingsPtr) return false;
        for (const auto& slot : cpuOnlySettingsRing_) {
            if (slot.load(std::memory_order_acquire) == settingsPtr) return true;
        }
        return false;
    }

    void MarkCpuOnlyBrushSettings(uintptr_t settingsPtr) noexcept {
        if (!settingsPtr) return;
        for (auto& slot : cpuOnlySettingsRing_) {
            if (slot.load(std::memory_order_acquire) == settingsPtr) return;
        }
        for (auto& slot : cpuOnlySettingsRing_) {
            uintptr_t expected = 0;
            if (slot.compare_exchange_strong(expected, settingsPtr, std::memory_order_acq_rel)) return;
        }
        const uint32_t idx = cpuOnlySettingsWrite_.fetch_add(1, std::memory_order_relaxed) %
                             static_cast<uint32_t>(kCpuOnlySettingsCap);
        cpuOnlySettingsRing_[idx].store(settingsPtr, std::memory_order_release);
    }

    void UnmarkCpuOnlyBrushSettings(uintptr_t settingsPtr) noexcept {
        if (!settingsPtr) return;
        for (auto& slot : cpuOnlySettingsRing_) {
            uintptr_t expected = settingsPtr;
            slot.compare_exchange_strong(expected, 0, std::memory_order_acq_rel);
        }
    }

    void EvaluateLastSuppressedSplitStroke() noexcept {
        const uintptr_t prev = suppressedSplitSettings_.exchange(0, std::memory_order_acq_rel);
        if (!prev) return;
        const uint64_t dabsNow = dabsSubmitted_.load(std::memory_order_relaxed);
        const uint64_t dabsStart = strokeStartDabsSubmitted_.load(std::memory_order_relaxed);
        const uint64_t gpuDabs = (dabsNow >= dabsStart) ? (dabsNow - dabsStart) : 0ULL;
        const uint64_t rdCalls = strokeRenderDabCalls_.load(std::memory_order_relaxed);
        if (gpuDabs > 0ULL) {
            UnmarkCpuOnlyBrushSettings(prev);
        } else if (rdCalls >= 16ULL) {
            MarkCpuOnlyBrushSettings(prev);
        }
    }
    int64_t keepAliveTicks_ = 0;
    int64_t lastFlushQpc_ = 0;
    int64_t lastKeepAliveQpc_ = 0;
    std::atomic<uint64_t> lastFlushQpcAtomic_{0};

    void RecordFlushQpc(int64_t qpc = 0) noexcept {
        const int64_t t = qpc > 0 ? qpc : QpcNow();
        lastFlushQpc_ = t;
        if (t > 0) lastFlushQpcAtomic_.store(static_cast<uint64_t>(t), std::memory_order_release);
    }

    void ApplyDetectedBudgetLocked(const BrushLabVram::VramMemoryBudget& b) noexcept {
        activeBudget_ = b;
        poolMaxSlots_ = b.maxSlots ? b.maxSlots : 256u;
        dirtyPressureSlots_ = (mockMode_ && !mockUseAutoBudget_)
            ? (std::max)(48u, (poolMaxSlots_ * 3u) / 4u)
            : (b.dirtyPressureSlots ? b.dirtyPressureSlots : 192u);
        maxDabTiles_ = b.maxDabTiles ? b.maxDabTiles : (std::max)(256u, poolMaxSlots_);
        maxTipPixels_ = b.maxTipPixels ? b.maxTipPixels : (4ULL * 1024ULL * 1024ULL);
        tipCacheMaxBytes_ = b.tipCacheMaxBytes ? b.tipCacheMaxBytes : (64ULL * 1024ULL * 1024ULL);
    }

    void ApplyCalibrationLocked(const BrushLabVram::HardwareCalibration& cal) noexcept {
        {
            std::lock_guard<std::mutex> sl(statsMutex_);
            activeCalibration_ = cal;
        }
        if (!cal.completed) return;
        microCoalesceUs_.store(std::clamp<uint32_t>(cal.microCoalesceUs, 120u, 500u), std::memory_order_release);
        megaCoalesceUs_.store(std::clamp<uint32_t>(cal.megaCoalesceUs, 200u, 600u), std::memory_order_release);
        if (!compositePaceExplicit_.load(std::memory_order_acquire) && qpcFreq_ > 0) {
            const uint32_t ms = std::clamp<uint32_t>(cal.recommendedCompositePaceMs, 8u, 16u);
            compositePaceMs_.store(ms, std::memory_order_release);
            compositePaceTicks_.store((std::max<int64_t>)(1, qpcFreq_ * int64_t(ms) / 1000), std::memory_order_release);
        }
    }

    std::atomic<bool> installAttempted_{false};
    std::atomic<bool> installed_{false};
    std::atomic<bool> dab2DHooksInstalled_{false};
    std::atomic<bool> enabled_{false};
    std::atomic<uint8_t> tipSamplingMode_{0u};
    std::atomic<bool> mipmapExplicit_{false};
    std::atomic<uint32_t> naturalMediaMode_{0u};
    std::atomic<bool> naturalMediaExplicit_{false};
    std::atomic<bool> ready_{false};
    std::atomic<bool> faulted_{false};
    std::atomic<bool> firstDabVerified_{false};
    std::atomic<bool> firstWetLinearVerified_{false};
    std::atomic<bool> firstWetPerceptualVerified_{false};
    std::atomic<bool> firstWetM2LinearVerified_{false};
    std::atomic<bool> firstWetM2PerceptualVerified_{false};
    std::atomic<bool> firstWetM1LinearVerified_{false};
    std::atomic<bool> firstWetM1PerceptualVerified_{false};
    std::atomic<void*> lastRefusedWetCtx_{nullptr};
    std::atomic<uint32_t> faultCode_{0};
    std::atomic<uint32_t> activeSlots_{0};
    std::atomic<uint32_t> dirtySlots_{0};
    std::atomic<uint32_t> pinnedCount_{0};
    std::atomic<uint32_t> pendingAsyncDabs_{0};

    // Dedicated GPU worker state (ONLY accessed by worker thread, except queue/req under workerMutex_)
    bool workerStarted_ = false;
    std::atomic<bool> workerStartedAtomic_{false};
    bool workerStop_ = false;
    WorkerRequest* pendingReq_ = nullptr;
    bool reqDone_ = false;
    std::array<AsyncDabPacket, kAsyncQueueCap> asyncRing_{};
    size_t asyncHead_ = 0;
    size_t asyncTail_ = 0;
    size_t asyncCount_ = 0;
    std::array<BrushLabVram::TipCacheSlotMeta, kHostTipCacheSlots> gpuTipMirror_{};
    std::vector<size_t> gpuTipEvictScratch_;
    uint64_t gpuTipClock_ = 0;
    struct GpuPaperMirrorSlot {
        uint64_t id = 0;
        uint32_t w = 0;
        uint32_t h = 0;
        uint64_t lastUse = 0;
    };
    std::array<GpuPaperMirrorSlot, BrushLabVram::kPaperCacheSlots> gpuPaperMirror_{};
    uint64_t gpuPaperClock_ = 0;
    std::vector<const std::vector<BrushLabVram::SingleTileDab2D>*> workerMultiDabLists_;
    std::vector<uint64_t> workerMultiDabTipIds_;
    std::unique_ptr<BrushLabVram::VramDabDevice> device_;

    // Phase 4B: Precomputed 0-LSB sparse tip metadata (Tight-Bounds + 8x8 non-zero alpha block mask).
    struct TipSparseMeta {
        bool valid = false;
        bool allZero = false;
        bool borderXHasAlpha = false;
        bool borderYHasAlpha = false;
        int32_t nzMinX = 0;
        int32_t nzMinY = 0;
        int32_t nzMaxX = -1;
        int32_t nzMaxY = -1;
        uint64_t mask8x8 = ~0ULL;
        float meanAlpha01 = 1.0f;
    };

    static TipSparseMeta ComputeTipSparseMeta(const std::vector<uint32_t>& pixels, int32_t w, int32_t h) noexcept {
        TipSparseMeta m{};
        if (w <= 0 || h <= 0 || pixels.size() < size_t(w) * size_t(h)) return m;
        m.valid = true;
        m.nzMinX = w;
        m.nzMinY = h;
        m.nzMaxX = -1;
        m.nzMaxY = -1;
        m.mask8x8 = 0ULL;
        uint64_t sumAlpha = 0ULL;
        uint64_t nzCount = 0ULL;
        const int32_t blkW = (w + 7) / 8;
        const int32_t blkH = (h + 7) / 8;
        const uint32_t* p = pixels.data();
        for (int32_t y = 0; y < h; ++y) {
            const uint32_t* row = p + size_t(y) * size_t(w);
            const int32_t by = (std::min)(7, y / blkH);
            const bool isBorderY = (y == 0 || y == h - 1);
            int32_t rowMinX = w;
            int32_t rowMaxX = -1;
            uint32_t rowBlkBits = 0u;
            for (int32_t x = 0; x < w; ++x) {
                const uint32_t a8 = row[x] & 255u;
                if (a8 != 0u) {
                    sumAlpha += a8;
                    ++nzCount;
                    if (rowMinX == w) rowMinX = x;
                    rowMaxX = x;
                    rowBlkBits |= (1u << (std::min)(7, x / blkW));
                }
            }
            if (rowMaxX >= 0) {
                if (rowMinX < m.nzMinX) m.nzMinX = rowMinX;
                if (rowMaxX > m.nzMaxX) m.nzMaxX = rowMaxX;
                if (y < m.nzMinY) m.nzMinY = y;
                m.nzMaxY = y;
                if (rowMinX == 0 || rowMaxX == w - 1) m.borderXHasAlpha = true;
                if (isBorderY) m.borderYHasAlpha = true;
                m.mask8x8 |= (uint64_t(rowBlkBits) << (by * 8));
            }
        }
        if (m.nzMaxX < m.nzMinX || m.nzMaxY < m.nzMinY) {
            m.allZero = true;
            m.nzMinX = 0;
            m.nzMinY = 0;
            m.nzMaxX = -1;
            m.nzMaxY = -1;
            m.mask8x8 = 0ULL;
            m.meanAlpha01 = 0.0f;
        } else if (nzCount > 0ULL) {
            m.meanAlpha01 = ColorMixMath::Clamp01(static_cast<float>(double(sumAlpha) / (double(nzCount) * 255.0)));
        }
        return m;
    }

    // Lock-free 32-slot LRU B4/B2/B3-coherent tip image hot cache with 64-bit Bloom filter
    // (eliminates per-dab Snapshot::Read + hash + GPU re-upload even on 32-stamp 4096px brushes!).
    struct HostTipSlot {
        std::atomic<bool> valid{false};
        std::atomic<uint32_t> watchCount{0};
        std::atomic<uint64_t> watchBloom{0};
        std::array<std::atomic<uintptr_t>, kMaxFastTipWatch> watchSlots{};
        void* image = nullptr;
        int32_t w = 0;
        int32_t h = 0;
        uint32_t format = 0;
        uint32_t defocusPct = 0;
        uint64_t hash = 0;
        uint64_t lastUse = 0;
        TipSparseMeta sparse{};
        std::vector<uintptr_t> blocks;
        std::vector<Range> spans;
        std::vector<uint32_t> pixels;
    };
    std::array<HostTipSlot, kHostTipCacheSlots> hostTipCache_{};
    std::atomic<uint32_t> hostTipActiveMask_{0};
    std::atomic<uint64_t> nonDabMutateEpoch_{1};
    uint64_t hostTipClock_ = 0;
    std::vector<uintptr_t> scratchTipBlocks_;
    bool dabTipFromCache_ = false;
    int32_t dabTipCacheSlot_ = -1;
    TipSparseMeta dabTipSparse_{};

    // Phase 8C: 16-slot LRU exact-verified cache for CSP's flat contiguous RAM tip buffers (ctx+0x90!=0:
    // G-Pen, Soft Airbrush, Hard/Soft Round Brush, Round Eraser, flat-cached tips).
    static constexpr size_t kFlatTipCacheSlots = 16;
    struct FlatTipSlot {
        bool valid = false;
        const uint8_t* ptr = nullptr;
        int32_t w = 0;
        int32_t h = 0;
        int32_t pitch = 0;
        int32_t step = 0;
        uint32_t format = 0;
        uint32_t defocusPct = 0;
        uint64_t hash = 0;
        uint64_t lastUse = 0;
        TipSparseMeta sparse{};
        std::vector<uint8_t> rawBytes;
        std::vector<uint32_t> pixels;
    };
    std::array<FlatTipSlot, kFlatTipCacheSlots> flatTipCache_{};
    uint64_t flatTipClock_ = 0;
    bool dabSourceIsFlat_ = false;
    const uint8_t* dabFlatPtr_ = nullptr;
    int32_t dabFlatPitch_ = 0;
    int32_t dabFlatStep_ = 0;
    Range dabFlatSpan_{};
    int32_t dabFlatCacheSlot_ = -1;

    // Blocks currently holding 1 extra RawBuf read-pin from VramHostEngine (protected by hostMutex_)
    std::unordered_set<uintptr_t> pinnedBlocks_;
    // Phase 20A: DestLayer blocks resident in VRAM destPoolBuf_ holding 1 persistent RawBuf read-pin (protected by hostMutex_)
    std::unordered_set<uintptr_t> destPinnedBlocks_;
    // Blocks staged in the drawing thread's currently open dabRows_ (protected by hostMutex_).
    // Background barriers (e.g. BgCompress/PinForRead) MUST NOT unpin these until OnRegionExit finishes!
    std::unordered_set<uintptr_t> dabStagedBlocks_;

    void UpdatePinnedCountLocked() noexcept {
        pinnedCount_.store(static_cast<uint32_t>(pinnedBlocks_.size() + destPinnedBlocks_.size()),
                           std::memory_order_release);
    }
    bool AnyPinnedLocked() const noexcept {
        return !pinnedBlocks_.empty() || !destPinnedBlocks_.empty();
    }
    bool IsAnyPinnedBlockLocked(uintptr_t block) const noexcept {
        return pinnedBlocks_.find(block) != pinnedBlocks_.end() ||
               destPinnedBlocks_.find(block) != destPinnedBlocks_.end();
    }

    // Active dab staging state (exclusively owned by dabStageOwnerTid_ thread!)
    // Serializes Mode-A (TryRow / OnRegionExit) and Mode-B (Execute*Dab2D) against
    // concurrent CSP parallel worker threads (e.g. LeaseBusy Region::~Region()).
    std::atomic<DWORD> dabStageOwnerTid_{0};
    bool TryAcquireDabStageOwner(DWORD tid) noexcept {
        if (!tid) return false;
        if (dabStageOwnerTid_.load(std::memory_order_acquire) == tid) return true;
        DWORD expected = 0u;
        return dabStageOwnerTid_.compare_exchange_strong(expected, tid, std::memory_order_acq_rel);
    }
    void ReleaseDabStageOwner(DWORD tid) noexcept {
        if (!tid) return;
        DWORD expected = tid;
        dabStageOwnerTid_.compare_exchange_strong(expected, 0u, std::memory_order_acq_rel);
    }
    struct DabStageLeaseGuard {
        EngineState& eng;
        DWORD tid = 0;
        bool owned = false;
        explicit DabStageLeaseGuard(EngineState& e) noexcept : eng(e), tid(GetCurrentThreadId()) {
            DWORD expected = 0u;
            owned = eng.dabStageOwnerTid_.compare_exchange_strong(expected, tid, std::memory_order_acq_rel);
        }
        ~DabStageLeaseGuard() noexcept {
            if (owned) eng.ReleaseDabStageOwner(tid);
        }
    };
    void* dabContext_ = nullptr;
    void* dabSourceReader_ = nullptr;
    void* dabSourceImage_ = nullptr;
    int32_t dabSourceW_ = 0;
    int32_t dabSourceH_ = 0;
    uint32_t dabTipFormat_ = 0;
    bool dabNonHq_ = false;
    bool dabHasMask_ = false;
    const void* dabPaperData_ = nullptr;
    int32_t dabPaperW_ = 0;
    int32_t dabPaperH_ = 0;
    int32_t dabPaperPitch_ = 0;
    bool dabSourceReady_ = false;
    std::unique_ptr<BrushPinnedSource::Snapshot> dabTipPins_;
    std::vector<uint32_t> dabTipPixels_;
    uint64_t dabTipHash_ = 0;
    std::vector<uint32_t> dabPaperPixels_;
    uint64_t dabPaperHash_ = 0;
    std::vector<uint32_t> dabMaskWords_;
    BrushLabVram::MaskDispatchParams dabMaskParams_{};
    uint64_t dabMaskId_ = 0;
    std::vector<BrushLabVram::SingleTileDab2D> dab2DTiles_;
    std::vector<BrushLabVram::SingleTileWetM3> dabWetM3Tiles_;
    std::vector<BrushLabVram::SingleTileWetM2> dabWetM2Tiles_;
    std::vector<BrushLabVram::SingleTileWetM1> dabWetM1Tiles_;
    std::vector<uint64_t> dabBlurPixels_;

    // Phase 4A + Phase 6: 4-slot Paper LRU with 4-pointer multi-thread alias table + 5-point 64B probes
    // & targeted epoch (immune to unrelated viewport writes AND dual-thread CSP/UDM buffer ping-pong!).
    static constexpr size_t kPaperCacheSlots = 4;
    static constexpr size_t kPaperAliasSlots = 4;
    struct PaperAlias {
        const void* data = nullptr;
        int32_t pitch = 0;
    };
    struct PaperCacheSlot {
        bool valid = false;
        const void* data = nullptr;
        int32_t w = 0;
        int32_t h = 0;
        int32_t pitch = 0;
        uint64_t hash = 0;
        uint64_t epoch = 0;
        uint64_t lastUse = 0;
        size_t sampleLen = 0;
        std::array<PaperAlias, kPaperAliasSlots> aliases{};
        uint8_t aliasCount = 0;
        uint8_t aliasCursor = 0;
        std::array<std::array<uint8_t, 64>, 5> samples{};
        std::vector<uint8_t> raw;
        std::vector<uint32_t> pixels;

        bool MatchesAlias(const void* ptr, int32_t p) const noexcept {
            for (uint8_t i = 0; i < aliasCount; ++i) {
                if (aliases[i].data == ptr && aliases[i].pitch == p) return true;
            }
            return false;
        }
        void AddAlias(const void* ptr, int32_t p) noexcept {
            if (MatchesAlias(ptr, p)) return;
            if (aliasCount < kPaperAliasSlots) {
                aliases[aliasCount++] = {ptr, p};
            } else {
                aliases[aliasCursor] = {ptr, p};
                aliasCursor = static_cast<uint8_t>((aliasCursor + 1u) % kPaperAliasSlots);
            }
        }
    };
    std::array<PaperCacheSlot, kPaperCacheSlots> paperCache_{};
    uint64_t paperCacheClock_ = 0;
    uint64_t dabPaperPixelsHash_ = 0;
    std::atomic<uint64_t> paperMutateEpoch_{1};
    std::vector<uint8_t> paperScratchRaw_;
    std::vector<BrushLabVram::TileRowSubmission> dabRows_;
    std::vector<uintptr_t> dabLocalPinned_; // Thread-local-style fast set avoiding per-row mutex locks!

    // Cached device & pool stats (protected by statsMutex_)
    BrushLabVram::DabDeviceStats lastDevStats_{};
    BrushLabVram::PoolStats lastPoolStats_{};

    // Host-side atomic counters
    std::atomic<uint64_t> dabsSubmitted_{0};
    std::atomic<uint64_t> rowsAccepted_{0};
    std::atomic<uint64_t> rowsRefused_{0};
    std::atomic<uint64_t> pixelsAccepted_{0};
    std::atomic<uint64_t> displayPaceFlushes_{0};
    std::atomic<uint64_t> strokeEndFlushes_{0};
    std::atomic<uint64_t> b1ReadFlushes_{0};
    std::atomic<uint64_t> b2UndoFlushes_{0};
    std::atomic<uint64_t> b3EvictFlushes_{0};
    std::atomic<uint64_t> b3BgCompressFlushes_{0};
    std::atomic<uint64_t> b3LifecycleEvicts_{0};
    std::atomic<uint64_t> b4CowFlushes_{0};
    std::atomic<uint64_t> b4ForeignWriteInvalidates_{0};
    std::atomic<uint64_t> b4SerializeFlushes_{0};
    std::atomic<uint64_t> midDabFallbackFlushes_{0};
    std::atomic<uint64_t> tipCacheHits_{0};
    std::atomic<uint64_t> asyncDabsQueued_{0};
    std::atomic<uint64_t> renderDabSerialized_{0};
    std::atomic<uint64_t> dabs2DSubmitted_{0};
    std::atomic<uint64_t> dabs2DQuadSubmitted_{0};
    std::atomic<uint64_t> alphaOnlyDabs_{0};
    std::atomic<uint64_t> rgbaTipDabs_{0};
    std::atomic<uint64_t> nonHqDabs_{0};
    std::atomic<uint64_t> maskedDabs_{0};
    std::atomic<uint64_t> flatTipDabs_{0};

    // Phase 0/1 large-material-brush telemetry counters
    std::atomic<uint64_t> tipCacheMissWatchOverflow_{0};
    std::atomic<uint64_t> tipCacheMissOversize_{0};
    std::atomic<uint64_t> paperFastReuses_{0};
    std::atomic<uint64_t> paperFullCompares_{0};
    std::atomic<uint64_t> dab2DRefusedTileLimit_{0};
    std::atomic<uint64_t> dab2DRefusedWetMix_{0};
    std::atomic<uint64_t> pressureFlushes_{0};

    // Phase 2.2 Stroke Tile Directory Cache (owned strictly by serialized VRAM dab thread,
    // invalidated atomically on ANY unpin or B2/B3/B4/StrokeEnd barrier via strokeDirEpoch_).
    struct StrokeTileDirEntry {
        HostOutputTile a{};
        HostOutputTile g{};
        uint64_t pinnedEpoch = 0;
    };
    std::atomic<uint64_t> strokeDirEpoch_{1};
    std::atomic<uint64_t> strokePinEpoch_{1};
    uint64_t strokeDirCachedEpoch_ = 0;
    void* strokeDirAlphaImg_ = nullptr;
    void* strokeDirColorImg_ = nullptr;
    uintptr_t strokeDirAlphaTrBegin_ = 0;
    uintptr_t strokeDirColorTrBegin_ = 0;
    int32_t strokeDirTileW_ = 0;
    int32_t strokeDirTileH_ = 0;
    std::unordered_map<uint64_t, StrokeTileDirEntry> strokeTileDir_;
    std::atomic<uint64_t> strokeDirHits_{0};
    std::atomic<uint64_t> strokeDirMisses_{0};
    std::atomic<uint64_t> strokeDirRetries_{0};
    std::atomic<uint64_t> strokeDirB1Repins_{0};

    // Phase 3A: Mode M3 Wet-Mix stroke tile directory & counters (shares strokeDirEpoch_!).
    struct StrokeWetTileDirEntry {
        HostWetTile wt{};
        HostOutputTile mask{};
        bool hasMask = false;
        uint64_t pinnedEpoch = 0;
    };
    uint64_t strokeWetDirCachedEpoch_ = 0;
    void* strokeWetDirImg_ = nullptr;
    void* strokeWetDirMaskImg_ = nullptr;
    uintptr_t strokeWetDirTrBegin_ = 0;
    uintptr_t strokeWetDirMaskTrBegin_ = 0;
    int32_t strokeWetDirTileW_ = 0;
    int32_t strokeWetDirTileH_ = 0;
    std::unordered_map<uint64_t, StrokeWetTileDirEntry> strokeWetTileDir_;
    std::atomic<uint64_t> wetM3Dabs_{0};
    std::atomic<uint64_t> wetM3PerceptualDabs_{0};
    std::atomic<uint64_t> wetM3Init16Tiles_{0};

    // Phase 3B: Mode M2 Running Color / Watercolor stroke tile directory & counters (shares strokeDirEpoch_!).
    struct StrokeWetM2TileDirEntry {
        HostOutputTile alpha{};
        HostWetColorTile color{};
        HostUnderlayTile underlay{};
        uint64_t pinnedEpoch = 0;
    };
    uint64_t strokeWetM2DirCachedEpoch_ = 0;
    void* strokeWetM2DirAlphaImg_ = nullptr;
    void* strokeWetM2DirColorImg_ = nullptr;
    void* strokeWetM2DirUnderlayImg_ = nullptr;
    uintptr_t strokeWetM2DirAlphaTrBegin_ = 0;
    uintptr_t strokeWetM2DirColorTrBegin_ = 0;
    uintptr_t strokeWetM2DirUnderlayTrBegin_ = 0;
    int32_t strokeWetM2DirTileW_ = 0;
    int32_t strokeWetM2DirTileH_ = 0;
    std::unordered_map<uint64_t, StrokeWetM2TileDirEntry> strokeWetM2TileDir_;
    std::atomic<uint64_t> wetM2Dabs_{0};
    std::atomic<uint64_t> wetM2PerceptualDabs_{0};
    std::atomic<uint64_t> wetM1Dabs_{0};
    std::atomic<uint64_t> wetM1PerceptualDabs_{0};

    // Phase 4A/4B/4C/8A: 512-bit (k=3) targeted strokeDir Bloom filter,
    // sparse culling & B1 caller profiler (<0.5% FP even at 32 giant tiles, 0% FN!).
    std::array<std::atomic<uint64_t>, 8> strokeDirBlockBloom_{};
    std::atomic<uint64_t> sparseTilesCulled_{0};
    std::atomic<uint64_t> sparseDabsShrunk_{0};
    std::array<Status::B1CallerEntry, Status::kMaxB1Callers> b1Callers_{};
    uint32_t b1CallerCount_ = 0;

    void RecordB1CallerLocked(uintptr_t callerReturn, uint32_t tiles) noexcept {
        uint32_t rva = 0u;
        if (!mockMode_ && hostBase_ != 0 && hostImageSize_ != 0) {
            // Phase 6/7A deep stack unwind: skip tile-storage plumbing frames
            // (Image::PinTile -> ReaderCache::LoadTile -> SeekImpl/NextTile -> [ReaderSeek])
            // to attribute B1 sync flushes to the true CSP caller (viewport/navigator/thumbnail).
            void* frames[12]{};
            const USHORT captured = RtlCaptureStackBackTrace(1, 12, frames, nullptr);
            uint32_t hostFrames[12]{};
            uint32_t hostCount = 0;
            for (USHORT i = 0; i < captured; ++i) {
                const uintptr_t ip = reinterpret_cast<uintptr_t>(frames[i]);
                if (ip >= hostBase_ && (ip - hostBase_) < hostImageSize_) {
                    hostFrames[hostCount++] = static_cast<uint32_t>(ip - hostBase_);
                }
            }
            if (hostCount >= 4u) {
                uint32_t pick = 3u;
                if (readerSeekRva_ != 0u && hostCount >= 5u &&
                    hostFrames[3] >= readerSeekRva_ && hostFrames[3] < readerSeekRva_ + 0x40u) {
                    pick = 4u;
                }
                rva = hostFrames[pick];
            } else if (hostCount > 0u) {
                rva = hostFrames[hostCount - 1u];
            }
        }
        if (rva == 0u && callerReturn != 0 && hostBase_ != 0 && callerReturn >= hostBase_ &&
            (callerReturn - hostBase_) <= 0xFFFFFFFFULL) {
            rva = static_cast<uint32_t>(callerReturn - hostBase_);
        }
        std::lock_guard<std::mutex> sl(statsMutex_);
        for (uint32_t i = 0; i < b1CallerCount_; ++i) {
            if (b1Callers_[i].rva == rva) {
                ++b1Callers_[i].flushes;
                b1Callers_[i].tiles += tiles;
                return;
            }
        }
        if (b1CallerCount_ < Status::kMaxB1Callers) {
            b1Callers_[b1CallerCount_++] = {rva, 1ULL, uint64_t(tiles)};
            return;
        }
        // Replace lowest-count slot if full.
        uint32_t minIdx = 0;
        for (uint32_t i = 1; i < Status::kMaxB1Callers; ++i) {
            if (b1Callers_[i].flushes < b1Callers_[minIdx].flushes) minIdx = i;
        }
        b1Callers_[minIdx] = {rva, 1ULL, uint64_t(tiles)};
    }

    static uint64_t HashBlockPtr(uintptr_t blk) noexcept {
        uint64_t h = uint64_t(blk) ^ (uint64_t(blk) >> 17);
        h *= 0x9e3779b97f4a7c15ULL;
        h ^= h >> 31;
        h *= 0xbf58476d1ce4e5b9ULL;
        h ^= h >> 27;
        return h;
    }

    void WatchStrokeDirBlock(uintptr_t blk) noexcept {
        if (!blk) return;
        const uint64_t h = HashBlockPtr(blk);
        const uint32_t b0 = static_cast<uint32_t>(h & 511u);
        const uint32_t b1 = static_cast<uint32_t>((h >> 9) & 511u);
        const uint32_t b2 = static_cast<uint32_t>((h >> 18) & 511u);
        strokeDirBlockBloom_[b0 >> 6].fetch_or(1ULL << (b0 & 63u), std::memory_order_release);
        strokeDirBlockBloom_[b1 >> 6].fetch_or(1ULL << (b1 & 63u), std::memory_order_release);
        strokeDirBlockBloom_[b2 >> 6].fetch_or(1ULL << (b2 & 63u), std::memory_order_release);
    }

    void InvalidateStrokeTileDirEpoch() noexcept {
        for (auto& w : strokeDirBlockBloom_) w.store(0ULL, std::memory_order_release);
        strokeDirEpoch_.fetch_add(1, std::memory_order_release);
        strokePinEpoch_.fetch_add(1, std::memory_order_release);
    }

    void InvalidateStrokeDirIfWatched(uintptr_t block) noexcept {
        if (!block) return;
        const uint64_t h = HashBlockPtr(block);
        const uint32_t b0 = static_cast<uint32_t>(h & 511u);
        if ((strokeDirBlockBloom_[b0 >> 6].load(std::memory_order_acquire) & (1ULL << (b0 & 63u))) == 0ULL) return;
        const uint32_t b1 = static_cast<uint32_t>((h >> 9) & 511u);
        if ((strokeDirBlockBloom_[b1 >> 6].load(std::memory_order_acquire) & (1ULL << (b1 & 63u))) == 0ULL) return;
        const uint32_t b2 = static_cast<uint32_t>((h >> 18) & 511u);
        if ((strokeDirBlockBloom_[b2 >> 6].load(std::memory_order_acquire) & (1ULL << (b2 & 63u))) == 0ULL) return;
        InvalidateStrokeTileDirEpoch();
    }

    static uint64_t TipBlockBloomMask(uintptr_t blk) noexcept {
        uint64_t h = uint64_t(blk) ^ (uint64_t(blk) >> 17);
        h *= 0x9e3779b97f4a7c15ULL;
        h ^= h >> 31;
        h *= 0xbf58476d1ce4e5b9ULL;
        const uint32_t b1 = static_cast<uint32_t>(h & 63u);
        const uint32_t b2 = static_cast<uint32_t>((h >> 6) & 63u);
        return (1ULL << b1) | (1ULL << b2);
    }

    void InvalidateTipCache() noexcept {
        hostTipActiveMask_.store(0u, std::memory_order_release);
        for (auto& slot : hostTipCache_) {
            slot.valid.store(false, std::memory_order_release);
            slot.watchBloom.store(0ULL, std::memory_order_relaxed);
        }
    }

    void InvalidateTipIfWatched(uintptr_t block) noexcept {
        const uint32_t mask = hostTipActiveMask_.load(std::memory_order_acquire);
        if (!block || !mask) return;
        const uint64_t needBits = TipBlockBloomMask(block);
        for (size_t s = 0; s < kHostTipCacheSlots; ++s) {
            if (!(mask & (1u << s))) continue;
            auto& slot = hostTipCache_[s];
            if (!slot.valid.load(std::memory_order_acquire)) continue;
            const uint32_t count = slot.watchCount.load(std::memory_order_acquire);
            if (count == 0 || count > kMaxFastTipWatch) {
                slot.valid.store(false, std::memory_order_release);
                continue;
            }
            // O(1) 64-bit Bloom fast reject: 99.9%+ of unrelated foreign writes skip the 256-slot scan!
            const uint64_t bloom = slot.watchBloom.load(std::memory_order_relaxed);
            if ((bloom & needBits) != needBits) continue;
            for (uint32_t i = 0; i < count; ++i) {
                if (slot.watchSlots[i].load(std::memory_order_relaxed) == block) {
                    slot.valid.store(false, std::memory_order_release);
                    break;
                }
            }
        }
    }

    // Exact 32-slot LRU + byte-budget mirror of VramDabDevice::tipCache_[32].
    // Calls the exact same PlanTipCacheBind() function as VramDabDevice::BindTip so
    // hot async binds and byte-budget evictions stay 100% deterministic and in lockstep!
    bool MirrorGpuTipResident(uint64_t tipId, size_t pixelCount) noexcept {
        size_t slotIdx = 0;
        bool wasLruEvict = false;
        return BrushLabVram::PlanTipCacheBind(gpuTipMirror_, gpuTipClock_, tipCacheMaxBytes_,
                                              tipId, pixelCount, slotIdx, wasLruEvict, gpuTipEvictScratch_);
    }

    void ResetGpuTipMirror() noexcept {
        for (auto& e : gpuTipMirror_) e = {};
        gpuTipClock_ = 0;
    }

    // Exact 4-slot LRU mirror of VramDabDevice::paperCache_[4].
    bool MirrorGpuPaperResident(uint64_t paperId, uint32_t w, uint32_t h) noexcept {
        for (auto& sl : gpuPaperMirror_) {
            if (sl.id == paperId && sl.w == w && sl.h == h && sl.id != 0) {
                sl.lastUse = ++gpuPaperClock_;
                return true;
            }
        }
        size_t victim = 0;
        uint64_t oldest = UINT64_MAX;
        for (size_t i = 0; i < gpuPaperMirror_.size(); ++i) {
            if (gpuPaperMirror_[i].id == 0) { victim = i; break; }
            if (gpuPaperMirror_[i].lastUse < oldest) { oldest = gpuPaperMirror_[i].lastUse; victim = i; }
        }
        gpuPaperMirror_[victim] = {paperId, w, h, ++gpuPaperClock_};
        return false;
    }

    void ResetGpuPaperMirror() noexcept {
        for (auto& sl : gpuPaperMirror_) sl = {};
        gpuPaperClock_ = 0;
    }

    const std::vector<uint32_t>& ActiveDabTipPixels() const noexcept {
        if (dabSourceIsFlat_ && dabFlatCacheSlot_ >= 0 &&
            static_cast<size_t>(dabFlatCacheSlot_) < kFlatTipCacheSlots) {
            return flatTipCache_[static_cast<size_t>(dabFlatCacheSlot_)].pixels;
        }
        if (dabTipFromCache_ && dabTipCacheSlot_ >= 0 &&
            static_cast<size_t>(dabTipCacheSlot_) < kHostTipCacheSlots) {
            return hostTipCache_[static_cast<size_t>(dabTipCacheSlot_)].pixels;
        }
        return dabTipPixels_;
    }

    bool ReadImageTipBlocks(void* image, std::vector<uintptr_t>& outBlocks, bool* outOverflow = nullptr) noexcept {
        outBlocks.clear();
        if (outOverflow) *outOverflow = false;
        if (!image) return false;
        const uintptr_t trBegin = SafeLoadPtr(image, 0x100);
        const uintptr_t trEnd = SafeLoadPtr(image, 0x108);
        if (trBegin < 0x10000 || trEnd <= trBegin) return false;
        const uint64_t byteSpan = trEnd - trBegin;
        constexpr uint64_t kTileRecordSize = 0x48;
        if ((byteSpan % kTileRecordSize) != 0) return false;
        const uint64_t tileCount = byteSpan / kTileRecordSize;
        if (tileCount == 0) return false;
        if (tileCount > kMaxFastTipWatch) {
            if (outOverflow) *outOverflow = true;
            return false;
        }
        try {
            outBlocks.resize(static_cast<size_t>(tileCount));
        } catch (...) {
            return false;
        }
        bool anyNonZero = false;
        for (size_t i = 0; i < static_cast<size_t>(tileCount); ++i) {
            const uintptr_t blk = SafeLoadPtr(reinterpret_cast<const void*>(trBegin + i * kTileRecordSize + 0x38), 0);
            outBlocks[i] = blk;
            if (blk) anyNonZero = true;
        }
        return anyNonZero;
    }

    bool TipAliasesOutput(const Range& aSpan, const Range& gSpan) const noexcept {
        if (dabSourceIsFlat_) {
            return dabFlatSpan_.first &&
                   (Overlap(dabFlatSpan_, aSpan) || (gSpan.first && Overlap(dabFlatSpan_, gSpan)));
        }
        if (dabTipPins_) {
            return dabTipPins_->Aliases(aSpan) || dabTipPins_->Aliases(gSpan);
        }
        if (dabTipFromCache_ && dabTipCacheSlot_ >= 0 &&
            static_cast<size_t>(dabTipCacheSlot_) < kHostTipCacheSlots) {
            for (const auto& sp : hostTipCache_[static_cast<size_t>(dabTipCacheSlot_)].spans) {
                if (Overlap(sp, aSpan) || Overlap(sp, gSpan)) return true;
            }
        }
        return false;
    }

    bool ShouldSerializeRenderDab(void* ctx, uint32_t dabType, uint32_t flag2a0) const noexcept {
        if (!ActiveFast() || !ctx || dabType == 0u || flag2a0 != 0u) return false;
        // Phase 8C + Phase 10: Serialize all VRAM-eligible tiled image tips (ctx+0x90==0) AND flat
        // contiguous RAM tips (ctx+0x90!=0) across 8-bit normal/masked, Mode M3 wet-mix (+ dry-pickup),
        // Mode M2 running-color/watercolor, AND Mode M1 blur/color-stretch/smudge (ctx+0x274!=0).
        const bool isFlat = (SafeLoadI32(ctx, CtxOff(0x90)) != 0);
        if (isFlat && SafeLoadPtr(ctx, CtxOff(0x238)) == 0) return false;
        if (SafeLoadI32(ctx, CtxOff(0x268)) == 0) return true;
        // Skip global renderDabMutex_ on live refused wet contexts (e.g. CSP's 329-dab Tool Property
        // brush preview stroke triggered 55ms after switching modes) so CPU preview never stalls real strokes!
        if (!mockMode_ && ctx == lastRefusedWetCtx_.load(std::memory_order_acquire)) {
            return false;
        }
        const bool isWetM1 = (SafeLoadI32(ctx, CtxOff(0x274)) != 0);
        const bool isWetM2 = !isWetM1 && (SafeLoadI32(ctx, CtxOff(0x270)) != 0);
        if (isWetM1) {
            if (isFlat && (static_cast<uint32_t>(SafeLoadI32(ctx, CtxOff(0x22c))) & 0x30u) != 0u) return false;
            if (SafeLoadPtr(ctx, 0x50) == 0) return false;
        } else if (!isWetM2 && isFlat) {
            // Mode M3 with ctx+0x90!=0 only supports Pure-Alpha (step==1, (ctx+0x22c & 0x30)==0).
            if ((static_cast<uint32_t>(SafeLoadI32(ctx, CtxOff(0x22c))) & 0x30u) != 0u) return false;
        }
        // Invariant reader/texture pre-check when non-null (preserves synthetic probe unit tests with null readers).
        if (!mockMode_) {
            if (const void* wetReader = reinterpret_cast<const void*>(SafeLoadPtr(ctx, 0x150u))) {
                if (SafeLoadI32(wetReader, 0x10) != 1 || SafeLoadI32(wetReader, 0x14) != 1) return false;
                const void* wetImg = reinterpret_cast<const void*>(SafeLoadPtr(wetReader, 8u));
                if (!wetImg || SafeLoadPtr(wetImg, 0x100u) == 0) return false;
            }
            if (isWetM2) {
                if (const void* uReader = reinterpret_cast<const void*>(SafeLoadPtr(ctx, 0x140u))) {
                    if ((SafeLoadI32(uReader, 0x80) & 0x20) == 0) return false;
                }
            }
            if (SafeLoadI32(ctx, CtxOff(0x1e8)) != 0 && SafeLoadI32(ctx, CtxOff(0x26c)) == 0) {
                if (const void* tex = reinterpret_cast<const void*>(SafeLoadPtr(ctx, 0x38u))) {
                    if (SafeLoadI32(tex, 0x28) != 0 || SafeLoadPtr(tex, 0x40u) == 0) return false;
                }
            }
        }
        return true;
    }

    bool ActiveFast() const noexcept {
        return installed_.load(std::memory_order_acquire) &&
               enabled_.load(std::memory_order_acquire) &&
               ready_.load(std::memory_order_acquire) &&
               !faulted_.load(std::memory_order_acquire);
    }

    void TripFault(uint32_t code) noexcept {
        uint32_t expected = 0;
        faultCode_.compare_exchange_strong(expected, code, std::memory_order_acq_rel);
        faulted_.store(true, std::memory_order_release);
        ready_.store(false, std::memory_order_release);
        gInVramDabEligible = false;
    }

    // Host-thread-only internal pin/unpin (never called from GPU worker thread!).
    void* CallPinForReadInternal(void* bh) noexcept {
        if (!calls_.origPinForRead || !bh) return nullptr;
        const bool prev = gInVramHostInternal;
        gInVramHostInternal = true;
        void* ptr = nullptr;
        __try {
            ptr = calls_.origPinForRead(bh, 0);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            ptr = nullptr;
        }
        gInVramHostInternal = prev;
        return ptr;
    }

    void CallUnpinInternal(uintptr_t pagedBlock) noexcept {
        if (!calls_.origUnpin || !pagedBlock) return;
        const bool prev = gInVramHostInternal;
        gInVramHostInternal = true;
        void* localBh[2] = {reinterpret_cast<void*>(pagedBlock), nullptr};
        __try {
            calls_.origUnpin(localBh);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            // Best-effort unpin; never crash host.
        }
        gInVramHostInternal = prev;
    }

    // Must be called under hostMutex_. Respects dabStagedBlocks_ unless forceIgnoreStaged is true.
    // Phase 7A-2: Clean B1/DisplayPace readbacks pass preserveDir=true to bump strokePinEpoch_
    // WITHOUT wiping strokeTileDir_ (next dab re-pins directly via blockHandle with 0 ReaderSeeks!).
    void UnpinBlocksLocked(const std::vector<uintptr_t>& blocks, bool forceIgnoreStaged = false, bool preserveDir = false) noexcept {
        bool anyStrokeUnpinned = false;
        for (uintptr_t blk : blocks) {
            if (!blk) continue;
            if (!forceIgnoreStaged && dabStagedBlocks_.find(blk) != dabStagedBlocks_.end()) continue;
            if (!preserveDir) {
                EraseVramStrokeBlockLocked(blk);
            }
            auto it = pinnedBlocks_.find(blk);
            if (it != pinnedBlocks_.end()) {
                CallUnpinInternal(blk);
                pinnedBlocks_.erase(it);
                anyStrokeUnpinned = true;
                continue;
            }
            auto dit = destPinnedBlocks_.find(blk);
            if (dit != destPinnedBlocks_.end()) {
                CallUnpinInternal(blk);
                destPinnedBlocks_.erase(dit);
            }
        }
        if (anyStrokeUnpinned) {
            if (preserveDir) {
                strokePinEpoch_.fetch_add(1, std::memory_order_release);
            } else {
                InvalidateStrokeTileDirEpoch();
            }
        }
        UpdatePinnedCountLocked();
    }

    // Must be called under hostMutex_.
    void UnpinSingleBlockLocked(uintptr_t blk, bool forceIgnoreStaged = false) noexcept {
        if (!blk) return;
        if (forceIgnoreStaged) {
            dabStagedBlocks_.erase(blk);
        } else if (dabStagedBlocks_.find(blk) != dabStagedBlocks_.end()) {
            return;
        }
        EraseVramStrokeBlockLocked(blk);
        auto it = pinnedBlocks_.find(blk);
        if (it != pinnedBlocks_.end()) {
            CallUnpinInternal(blk);
            pinnedBlocks_.erase(it);
            InvalidateStrokeTileDirEpoch();
            UpdatePinnedCountLocked();
            return;
        }
        auto dit = destPinnedBlocks_.find(blk);
        if (dit != destPinnedBlocks_.end()) {
            CallUnpinInternal(blk);
            destPinnedBlocks_.erase(dit);
            UpdatePinnedCountLocked();
        }
    }

    // Must be called under hostMutex_.
    void UnpinAllRemainingLocked(bool forceIgnoreStaged = false) noexcept {
        bool anyStrokeUnpinned = false;
        if (forceIgnoreStaged) {
            dabStagedBlocks_.clear();
            for (uintptr_t blk : pinnedBlocks_) {
                CallUnpinInternal(blk);
                anyStrokeUnpinned = true;
            }
            pinnedBlocks_.clear();
        } else {
            for (auto it = pinnedBlocks_.begin(); it != pinnedBlocks_.end(); ) {
                if (dabStagedBlocks_.find(*it) == dabStagedBlocks_.end()) {
                    CallUnpinInternal(*it);
                    it = pinnedBlocks_.erase(it);
                    anyStrokeUnpinned = true;
                } else {
                    ++it;
                }
            }
        }
        for (uintptr_t blk : destPinnedBlocks_) {
            CallUnpinInternal(blk);
        }
        destPinnedBlocks_.clear();
        if (anyStrokeUnpinned) InvalidateStrokeTileDirEpoch();
        UpdatePinnedCountLocked();
    }

    // Release dabStagedBlocks_ after CommitStagedDabLocked or dab abort (under hostMutex_).
    // If the pool has zero dirty slots (e.g., flushed/faulted), unpins all released blocks too!
    void ReleaseDabStagedLocked(bool unpinIfPoolClean) noexcept {
        if (dabStagedBlocks_.empty()) return;
        std::vector<uintptr_t> released;
        try {
            released.assign(dabStagedBlocks_.begin(), dabStagedBlocks_.end());
        } catch (...) {}
        dabStagedBlocks_.clear();
        if (unpinIfPoolClean ||
            (dirtySlots_.load(std::memory_order_acquire) == 0 &&
             pendingAsyncDabs_.load(std::memory_order_acquire) == 0)) {
            UnpinBlocksLocked(released, true, /*preserveDir=*/!unpinIfPoolClean);
        }
    }

    // Enqueue one dab (Mode A rows OR Mode B 2D tiles) asynchronously to the GPU worker FIFO ring.
    // Must be called under hostMutex_. Strict FIFO ordering ensures any subsequent synchronous
    // barrier (B1/B2/B3/B4/StrokeEnd) drains all queued async dabs before flushing!
    bool EnqueueAsyncDabLocked(bool isDab2D = false) noexcept {
        if (!workerStarted_ || faulted_.load(std::memory_order_acquire)) return false;
        try {
            const auto& activeTip = ActiveDabTipPixels();
            const uint32_t pW = (dabPaperW_ > 0 && dabPaperH_ > 0) ? static_cast<uint32_t>(dabPaperW_) : 1u;
            const uint32_t pH = (dabPaperW_ > 0 && dabPaperH_ > 0) ? static_cast<uint32_t>(dabPaperH_) : 1u;
            const bool tipAlreadyOnGpu = MirrorGpuTipResident(dabTipHash_, activeTip.size());
            const bool needTip = !tipAlreadyOnGpu;
            const bool needPaper = !MirrorGpuPaperResident(dabPaperHash_, pW, pH);
            const bool hasMask = dabMaskParams_.enabled != 0u && !dabMaskWords_.empty();
            std::vector<uint32_t> tipCopy;
            std::vector<uint32_t> paperCopy;
            std::vector<uint32_t> maskCopy;
            if (needTip) tipCopy = activeTip;
            if (needPaper) paperCopy = dabPaperPixels_;
            if (hasMask) maskCopy.swap(dabMaskWords_);

            {
                std::unique_lock<std::mutex> wl(workerMutex_);
                spaceCv_.wait(wl, [&]() { return asyncCount_ < kAsyncQueueCap || workerStop_; });
                if (workerStop_) return false;
                auto& pkt = asyncRing_[asyncTail_];
                pkt.kind = isDab2D ? AsyncPacketKind::Dab2D : AsyncPacketKind::DabRows;
                pkt.isDab2D = isDab2D;
                pkt.wetM3Tiles.clear();
                pkt.wetM2Tiles.clear();
                pkt.tipId = dabTipHash_;
                pkt.tipW = static_cast<uint32_t>(dabSourceW_);
                pkt.tipH = static_cast<uint32_t>(dabSourceH_);
                pkt.hasTipPixels = needTip;
                if (needTip) pkt.tipPixels.swap(tipCopy);
                else pkt.tipPixels.clear();
                pkt.paperId = dabPaperHash_;
                pkt.paperW = pW;
                pkt.paperH = pH;
                pkt.hasPaperPixels = needPaper;
                if (needPaper) pkt.paperPixels.swap(paperCopy);
                else pkt.paperPixels.clear();
                pkt.maskId = hasMask ? dabMaskId_ : 0ULL;
                pkt.hasMaskWords = hasMask;
                pkt.maskParams = hasMask ? dabMaskParams_ : BrushLabVram::MaskDispatchParams{};
                if (hasMask) pkt.maskWords.swap(maskCopy);
                else pkt.maskWords.clear();
                if (isDab2D) {
                    pkt.dabRows.clear();
                    pkt.dab2DTiles.swap(dab2DTiles_);
                    dab2DTiles_.clear();
                } else {
                    pkt.dab2DTiles.clear();
                    pkt.dabRows.swap(dabRows_);
                    dabRows_.clear();
                    pkt.colorMixRowFlags = dabColorMixRowFlags_;
                    pkt.colorMixRowFgColorBgr = dabColorMixRowFgColorBgr_;
                    pkt.colorMixRowGainQ15 = dabColorMixRowGainQ15_;
                    pkt.colorMixRowPad = dabColorMixRowPad_;
                }
                pkt.colorMixTipUpdate = dabColorMixTipUpdate_;
                pkt.colorMixTipJob = dabColorMixTipJob_;
                dabColorMixTipUpdate_ = false;
                asyncTail_ = (asyncTail_ + 1) % kAsyncQueueCap;
                ++asyncCount_;
                pendingAsyncDabs_.fetch_add(1, std::memory_order_release);
            }
            asyncDabsQueued_.fetch_add(1, std::memory_order_relaxed);
            workerCv_.notify_one();
            return true;
        } catch (...) {
            TripFault(111u);
            return false;
        }
    }

    // Asynchronously enqueue a non-sampling Wet M3 or Wet M2 dab onto the worker ring.
    // All output blocks are already pinned in pinnedBlocks_; for WetM2 all underlay tiles
    // are guaranteed resident in GPU underlayPool_ (host underlay pointers cleared for safety).
    bool EnqueueAsyncWetLocked(AsyncPacketKind kind) noexcept {
        if (!workerStarted_ || faulted_.load(std::memory_order_acquire)) return false;
        if (kind != AsyncPacketKind::WetM3 && kind != AsyncPacketKind::WetM2) return false;
        try {
            const auto& activeTip = ActiveDabTipPixels();
            const uint32_t pW = (dabPaperW_ > 0 && dabPaperH_ > 0) ? static_cast<uint32_t>(dabPaperW_) : 1u;
            const uint32_t pH = (dabPaperW_ > 0 && dabPaperH_ > 0) ? static_cast<uint32_t>(dabPaperH_) : 1u;
            const bool needTip = !MirrorGpuTipResident(dabTipHash_, activeTip.size());
            const bool needPaper = !MirrorGpuPaperResident(dabPaperHash_, pW, pH);
            const bool hasMask = dabMaskParams_.enabled != 0u && !dabMaskWords_.empty();
            std::vector<uint32_t> tipCopy;
            std::vector<uint32_t> paperCopy;
            std::vector<uint32_t> maskCopy;
            if (needTip) tipCopy = activeTip;
            if (needPaper) paperCopy = dabPaperPixels_;
            if (hasMask) maskCopy.swap(dabMaskWords_);

            if (kind == AsyncPacketKind::WetM2) {
                for (auto& t : dabWetM2Tiles_) {
                    // Never dereference unpinned host underlay pointers asynchronously!
                    t.underlayHost.alphaData = nullptr;
                    t.underlayHost.colorData = nullptr;
                }
            }

            {
                std::unique_lock<std::mutex> wl(workerMutex_);
                spaceCv_.wait(wl, [&]() { return asyncCount_ < kAsyncQueueCap || workerStop_; });
                if (workerStop_) return false;
                auto& pkt = asyncRing_[asyncTail_];
                pkt.kind = kind;
                pkt.isDab2D = false;
                pkt.tipId = dabTipHash_;
                pkt.tipW = static_cast<uint32_t>(dabSourceW_);
                pkt.tipH = static_cast<uint32_t>(dabSourceH_);
                pkt.hasTipPixels = needTip;
                if (needTip) pkt.tipPixels.swap(tipCopy);
                else pkt.tipPixels.clear();
                pkt.paperId = dabPaperHash_;
                pkt.paperW = pW;
                pkt.paperH = pH;
                pkt.hasPaperPixels = needPaper;
                if (needPaper) pkt.paperPixels.swap(paperCopy);
                else pkt.paperPixels.clear();
                pkt.maskId = hasMask ? dabMaskId_ : 0ULL;
                pkt.hasMaskWords = hasMask;
                pkt.maskParams = hasMask ? dabMaskParams_ : BrushLabVram::MaskDispatchParams{};
                if (hasMask) pkt.maskWords.swap(maskCopy);
                else pkt.maskWords.clear();
                pkt.dabRows.clear();
                pkt.dab2DTiles.clear();
                pkt.colorMixTipUpdate = false;
                if (kind == AsyncPacketKind::WetM3) {
                    pkt.wetM2Tiles.clear();
                    pkt.wetM3Tiles.swap(dabWetM3Tiles_);
                    dabWetM3Tiles_.clear();
                } else {
                    pkt.wetM3Tiles.clear();
                    pkt.wetM2Tiles.swap(dabWetM2Tiles_);
                    dabWetM2Tiles_.clear();
                }
                asyncTail_ = (asyncTail_ + 1) % kAsyncQueueCap;
                ++asyncCount_;
                pendingAsyncDabs_.fetch_add(1, std::memory_order_release);
            }
            asyncDabsQueued_.fetch_add(1, std::memory_order_relaxed);
            workerCv_.notify_one();
            return true;
        } catch (...) {
            TripFault(111u);
            return false;
        }
    }

    // Synchronously dispatch one operation to the dedicated D3D11 worker thread.
    // Automatically drains any prior queued async dabs in strict FIFO order first.
    // Must be called under hostMutex_ (except initial Warmup).
    bool ExecOnWorkerLocked(WorkerRequest& req) noexcept {
        if (!workerStarted_) return false;
        req.ok = false;
        req.affectedTiles = 0;
        req.drainedBlocks.clear();
        {
            std::lock_guard<std::mutex> wl(workerMutex_);
            pendingReq_ = &req;
            reqDone_ = false;
        }
        workerCv_.notify_one();
        {
            std::unique_lock<std::mutex> wl(workerMutex_);
            doneCv_.wait(wl, [&]() { return reqDone_; });
        }
        activeSlots_.store(req.occupiedCountAfter, std::memory_order_release);
        dirtySlots_.store(req.dirtyCountAfter, std::memory_order_release);
        {
            std::lock_guard<std::mutex> sl(statsMutex_);
            lastDevStats_ = req.deviceStats;
            lastPoolStats_ = req.poolStats;
        }
        if (!req.drainedBlocks.empty()) {
            const bool preserveDir = (req.op == WorkerOp::BarrierReadBatched ||
                                      req.op == WorkerOp::FlushAllKeepResident ||
                                      req.op == WorkerOp::FlushRectKeepResident);
            UnpinBlocksLocked(req.drainedBlocks, false, preserveDir);
        }
        if (req.occupiedCountAfter == 0 &&
            (req.op == WorkerOp::FlushAllAndEvict || req.op == WorkerOp::DiscardAllDirty)) {
            vramStrokeAlphaTiles_.clear();
            vramWetStrokeTiles_.clear();
            hostUnderlayMirroredKeys_.clear();
            if (AnyPinnedLocked()) {
                UnpinAllRemainingLocked();
            }
        }
        if (!req.ok && req.op != WorkerOp::Warmup) {
            TripFault(100u + static_cast<uint32_t>(req.op));
        }
        return req.ok;
    }

    static DWORD WINAPI WorkerThreadEntry(LPVOID param) {
        static_cast<EngineState*>(param)->WorkerLoop();
        return 0;
    }

    void ExecuteAsyncDabBatch(AsyncDabPacket** pkts, size_t count) noexcept {
        if (!device_ || faulted_.load(std::memory_order_acquire) || !pkts || count == 0) return;
        try {
            auto& p0 = *pkts[0];
            device_->SetTipSamplingMode(tipSamplingMode_.load(std::memory_order_acquire));
            if (p0.hasTipPixels && !p0.tipPixels.empty()) {
                device_->BindTip(p0.tipId, p0.tipW, p0.tipH, p0.tipPixels);
            } else if (!device_->BindCachedTip(p0.tipId)) {
                TripFault(112u);
                return;
            }
            if (p0.hasPaperPixels && !p0.paperPixels.empty()) {
                device_->BindPaper(p0.paperId, p0.paperW, p0.paperH, p0.paperPixels);
            } else if (!device_->BindCachedPaper(p0.paperId)) {
                TripFault(113u);
                return;
            }
            if (p0.hasMaskWords && !p0.maskWords.empty()) {
                device_->BindMask(p0.maskId, p0.maskWords);
            } else {
                device_->ClearMask();
            }
            if (p0.colorMixTipUpdate) {
                if (p0.isDab2D && !p0.dab2DTiles.empty()) {
                    device_->DispatchColorMixTipUpdate(p0.colorMixTipJob, p0.dab2DTiles);
                } else if (!p0.isDab2D && !p0.dabRows.empty()) {
                    device_->DispatchColorMixTipUpdateRows(p0.colorMixTipJob, p0.dabRows);
                }
            }
            if (count >= 2 && p0.isDab2D) {
                workerMultiDabLists_.clear();
                workerMultiDabTipIds_.clear();
                workerMultiDabLists_.reserve(count);
                workerMultiDabTipIds_.reserve(count);
                for (size_t i = 0; i < count; ++i) {
                    if (!pkts[i]->dab2DTiles.empty()) {
                        workerMultiDabLists_.push_back(&pkts[i]->dab2DTiles);
                        workerMultiDabTipIds_.push_back(pkts[i]->tipId);
                    }
                }
                if (workerMultiDabLists_.size() >= 2) {
                    device_->SubmitMultiDab2D(workerMultiDabLists_, /*allowMip=*/true, &workerMultiDabTipIds_);
                } else if (workerMultiDabLists_.size() == 1) {
                    device_->SubmitDab2DTiles(*workerMultiDabLists_[0], /*allowMip=*/true);
                }
            } else if (p0.isDab2D) {
                if (!p0.dab2DTiles.empty()) {
                    device_->SubmitDab2DTiles(p0.dab2DTiles, /*allowMip=*/true);
                }
            } else if (!p0.dabRows.empty()) {
                device_->SubmitDabRows(p0.dabRows, p0.hasMaskWords ? &p0.maskParams : nullptr,
                                       p0.colorMixRowFlags, p0.colorMixRowFgColorBgr, p0.colorMixRowGainQ15, p0.colorMixRowPad);
            }
            activeSlots_.store(device_->TotalOccupiedCount(), std::memory_order_release);
            dirtySlots_.store(device_->TotalDirtyCount(), std::memory_order_release);
            {
                std::lock_guard<std::mutex> sl(statsMutex_);
                lastDevStats_ = device_->Stats();
                lastPoolStats_ = device_->CombinedPoolStats();
            }
        } catch (...) {
            TripFault(114u);
        }
    }

    void ExecuteAsyncWetBatch(AsyncDabPacket** pkts, size_t count) noexcept {
        if (!device_ || faulted_.load(std::memory_order_acquire) || !pkts || count == 0) return;
        try {
            device_->SetTipSamplingMode(tipSamplingMode_.load(std::memory_order_acquire));
            uint64_t boundTipId = 0;
            bool hasBoundTip = false;
            uint64_t boundPaperId = 0;
            bool hasBoundPaper = false;
            bool boundHasMask = false;
            uint64_t boundMaskId = 0;
            bool maskStateSet = false;

            for (size_t i = 0; i < count; ++i) {
                auto& p = *pkts[i];
                if (p.hasTipPixels && !p.tipPixels.empty()) {
                    device_->BindTip(p.tipId, p.tipW, p.tipH, p.tipPixels);
                    boundTipId = p.tipId;
                    hasBoundTip = true;
                } else if (!hasBoundTip || boundTipId != p.tipId) {
                    if (!device_->BindCachedTip(p.tipId)) {
                        TripFault(112u);
                        return;
                    }
                    boundTipId = p.tipId;
                    hasBoundTip = true;
                }
                if (p.hasPaperPixels && !p.paperPixels.empty()) {
                    device_->BindPaper(p.paperId, p.paperW, p.paperH, p.paperPixels);
                    boundPaperId = p.paperId;
                    hasBoundPaper = true;
                } else if (!hasBoundPaper || boundPaperId != p.paperId) {
                    if (!device_->BindCachedPaper(p.paperId)) {
                        TripFault(113u);
                        return;
                    }
                    boundPaperId = p.paperId;
                    hasBoundPaper = true;
                }
                if (p.hasMaskWords && !p.maskWords.empty()) {
                    if (!maskStateSet || !boundHasMask || boundMaskId != p.maskId) {
                        device_->BindMask(p.maskId, p.maskWords);
                        boundHasMask = true;
                        boundMaskId = p.maskId;
                        maskStateSet = true;
                    }
                } else if (!maskStateSet || boundHasMask) {
                    device_->ClearMask();
                    boundHasMask = false;
                    boundMaskId = 0;
                    maskStateSet = true;
                }
                if (p.kind == AsyncPacketKind::WetM3) {
                    if (!p.wetM3Tiles.empty()) {
                        device_->SubmitWetM3Tiles(p.wetM3Tiles, nullptr);
                    }
                } else if (p.kind == AsyncPacketKind::WetM2) {
                    if (!p.wetM2Tiles.empty()) {
                        device_->SubmitWetM2Tiles(p.wetM2Tiles, nullptr);
                    }
                }
            }
            activeSlots_.store(device_->TotalOccupiedCount(), std::memory_order_release);
            dirtySlots_.store(device_->TotalDirtyCount(), std::memory_order_release);
            {
                std::lock_guard<std::mutex> sl(statsMutex_);
                lastDevStats_ = device_->Stats();
                lastPoolStats_ = device_->CombinedPoolStats();
            }
        } catch (...) {
            TripFault(114u);
        }
    }

    void WorkerLoop() noexcept {
        // ZERO CSP native API calls anywhere inside this thread!
        // Phase 13A: Super Multi-Dab K=64 register batching (asyncRing_=128) with adaptive
        // stream-burst coalescing so dense 600-2000px strokes fuse 16-64 overlapping dabs
        // into ONE VRAM pass instead of 1-3 dab micro-dispatches.
        static constexpr size_t kMaxMultiDabCoalesce = 64;
        AsyncDabPacket* batchPkts[kMaxMultiDabCoalesce]{};
        bool hasLastDabBatch = false;
        std::chrono::steady_clock::time_point lastDabBatchTime{};
        for (;;) {
            size_t batchCount = 0;
            WorkerRequest* req = nullptr;
            {
                std::unique_lock<std::mutex> wl(workerMutex_);
                workerCv_.wait(wl, [&]() {
                    return workerStop_ || asyncCount_ > 0 || pendingReq_ != nullptr;
                });
                if (workerStop_ && asyncCount_ == 0 && !pendingReq_) break;
                // Phase 7A-3 + Phase 13A: Adaptive stream-burst coalescing for heavy Dab2D bursts
                // (>=4 tiles, e.g. size > 300-2000px). Zero delay on single clicks/taps (idle>=4ms),
                // zero delay on small brushes (<4 tiles), and instant 0us wakeup on ANY barrier (pendingReq_)!
                if (asyncCount_ > 0 && asyncCount_ < 32 && !pendingReq_ && !workerStop_) {
                    const AsyncDabPacket* p0 = &asyncRing_[asyncHead_];
                    if (p0->isDab2D && p0->dab2DTiles.size() >= 4 && !p0->hasTipPixels && !p0->hasPaperPixels) {
                        const auto now = std::chrono::steady_clock::now();
                        if (hasLastDabBatch && (now - lastDabBatchTime) < std::chrono::milliseconds(4)) {
                            const bool megaDab = p0->dab2DTiles.size() >= 9;
                            const uint32_t baseUs = megaDab
                                ? megaCoalesceUs_.load(std::memory_order_acquire)
                                : microCoalesceUs_.load(std::memory_order_acquire);
                            const uint32_t waitVal = megaDab
                                ? (std::min<uint32_t>)(1200u, baseUs * 3u)
                                : (std::min<uint32_t>)(650u, baseUs * 3u);
                            const auto waitUs = std::chrono::microseconds(waitVal);
                            const size_t targetK = megaDab ? 32u : 16u;
                            workerCv_.wait_for(wl, waitUs, [&]() {
                                return workerStop_ || pendingReq_ != nullptr || asyncCount_ >= targetK;
                            });
                        }
                    }
                }
                if (asyncCount_ > 0) {
                    // Strict FIFO: always execute queued async dabs BEFORE any synchronous barrier!
                    // Phase 4C + 13A + 19: Coalesce up to 64 consecutive compatible Dab2D packets
                    // spanning up to 8 distinct resident brush tips (cycling/randomized multi-tip
                    // brushes!) sharing the same paper and mask into ONE Multi-Dab Dispatch!
                    AsyncDabPacket* p0 = &asyncRing_[asyncHead_];
                    batchPkts[0] = p0;
                    batchCount = 1;
                    if (p0->kind == AsyncPacketKind::WetM3 || p0->kind == AsyncPacketKind::WetM2) {
                        // Drain consecutive queued async WetM3/WetM2 dabs in one lock-free GPU loop!
                        const size_t maxTake = (std::min)(asyncCount_, kMaxMultiDabCoalesce);
                        for (size_t k = 1; k < maxTake; ++k) {
                            AsyncDabPacket* pk = &asyncRing_[(asyncHead_ + k) % kAsyncQueueCap];
                            if (pk->kind != p0->kind) break;
                            batchPkts[batchCount++] = pk;
                        }
                    } else if (p0->isDab2D && !p0->dab2DTiles.empty()) {
                        uint64_t batchTips[BrushLabVram::VramDabDevice::kMaxMultiDabTipSlots]{};
                        size_t uniqueTipCount = 1u;
                        batchTips[0] = p0->tipId;
                        const size_t maxTake = (std::min)(asyncCount_, kMaxMultiDabCoalesce);
                        for (size_t k = 1; k < maxTake; ++k) {
                            AsyncDabPacket* pk = &asyncRing_[(asyncHead_ + k) % kAsyncQueueCap];
                            if (pk->kind != AsyncPacketKind::Dab2D || !pk->isDab2D || pk->dab2DTiles.empty()) break;
                            if (pk->hasTipPixels || pk->colorMixTipUpdate) break;
                            if (pk->tipId != p0->tipId) {
                                bool seen = false;
                                for (size_t s = 0; s < uniqueTipCount; ++s) {
                                    if (batchTips[s] == pk->tipId) { seen = true; break; }
                                }
                                if (!seen) {
                                    if (uniqueTipCount >= BrushLabVram::VramDabDevice::kMaxMultiDabTipSlots) break;
                                    batchTips[uniqueTipCount++] = pk->tipId;
                                }
                            }
                            if (pk->paperId != p0->paperId || pk->hasPaperPixels) break;
                            if (pk->hasMaskWords != p0->hasMaskWords) break;
                            if (pk->hasMaskWords &&
                                (pk->maskId != p0->maskId || pk->maskWords.size() != p0->maskWords.size())) {
                                break;
                            }
                            batchPkts[batchCount++] = pk;
                        }
                    }
                } else if (pendingReq_ != nullptr) {
                    req = pendingReq_;
                    pendingReq_ = nullptr;
                }
            }
            if (batchCount > 0) {
                if (batchPkts[0]->kind == AsyncPacketKind::WetM3 || batchPkts[0]->kind == AsyncPacketKind::WetM2) {
                    ExecuteAsyncWetBatch(batchPkts, batchCount);
                } else {
                    ExecuteAsyncDabBatch(batchPkts, batchCount);
                }
                lastDabBatchTime = std::chrono::steady_clock::now();
                hasLastDabBatch = true;
                {
                    std::lock_guard<std::mutex> wl(workerMutex_);
                    for (size_t i = 0; i < batchCount; ++i) {
                        auto* pkt = batchPkts[i];
                        pkt->dabRows.clear();
                        pkt->dab2DTiles.clear();
                        pkt->wetM3Tiles.clear();
                        pkt->wetM2Tiles.clear();
                        pkt->tipPixels.clear();
                        pkt->paperPixels.clear();
                        pkt->maskWords.clear();
                    }
                    asyncHead_ = (asyncHead_ + batchCount) % kAsyncQueueCap;
                    asyncCount_ -= batchCount;
                    pendingAsyncDabs_.fetch_sub(static_cast<uint32_t>(batchCount), std::memory_order_release);
                }
                spaceCv_.notify_all();
            } else if (req) {
                ExecuteWorkerRequest(*req);
                {
                    std::lock_guard<std::mutex> wl(workerMutex_);
                    reqDone_ = true;
                }
                doneCv_.notify_one();
            }
        }
    }

    void ExecuteWorkerRequest(WorkerRequest& req) noexcept {
        try {
            if (req.op == WorkerOp::Warmup) {
                if (req.recreateDevice && device_) {
                    device_->FlushAllDirtyAndEvict();
                    device_->TakeDrainedBlocks(req.drainedBlocks);
                    device_.reset();
                }
                if (!device_) {
                    BrushLabVram::PoolConfig cfg{};
                    cfg.maxTileWidth = 256;
                    cfg.maxTileHeight = 256;
                    cfg.autoDetectBudget = (!mockMode_ || mockUseAutoBudget_);
                    cfg.maxSlots = poolMaxSlots_ ? poolMaxSlots_ : 256u;
                    cfg.maxVramBytes = (std::max)(size_t(128ULL * 1024ULL * 1024ULL),
                                                  size_t(cfg.maxSlots) * 256ULL * 256ULL * sizeof(BrushGpuCompute::Pixel));
                    device_ = std::make_unique<BrushLabVram::VramDabDevice>(cfg);
                }
                req.ok = RunDeviceWarmupSelfTest(*device_);
                if (req.ok) {
                    req.gpuCompositeWarmupOk = device_->WarmupStrokeCompositeSelfTest();
                    gpuCompositeReady_.store(req.gpuCompositeWarmupOk, std::memory_order_release);
                    if (!mockMode_ && req.gpuCompositeWarmupOk && gpuCompositeHooked_.load(std::memory_order_acquire) &&
                        gpuCompositeEnabled_.load(std::memory_order_acquire) && enabled_.load(std::memory_order_acquire)) {
                        SetCompanionGpuActiveNotified(true);
                    }
                    req.gpuBlurGenWarmupOk = device_->WarmupBlurGenSelfTest();
                    gpuBlurGenReady_.store(req.gpuBlurGenWarmupOk, std::memory_order_release);
                    RunWetPipelinesWarmupSelfTest(
                        *device_,
                        req.wetM3LinWarmupOk, req.wetM3PercWarmupOk,
                        req.wetM2LinWarmupOk, req.wetM2PercWarmupOk,
                        req.wetM1LinWarmupOk, req.wetM1PercWarmupOk);
                    if (const uint32_t uMax = device_->UnderlayPoolMaxSlots(); uMax > 0u) {
                        underlayPoolMaxSlots_.store(uMax, std::memory_order_release);
                    }
                    req.calibrationAfter = device_->RunHardwareCalibration(mockMode_);
                    req.budgetAfter = device_->Budget();
                    req.deviceStats = device_->Stats();
                    req.poolStats = device_->Pool().Stats();
                    req.occupiedCountAfter = device_->Pool().OccupiedCount();
                    req.dirtyCountAfter = device_->Pool().DirtyCount();
                } else {
                    gpuCompositeReady_.store(false, std::memory_order_release);
                    gpuBlurGenReady_.store(false, std::memory_order_release);
                    device_.reset();
                }
                return;
            }

            if (!device_) {
                req.ok = false;
                return;
            }

            switch (req.op) {
            case WorkerOp::SubmitDab:
                if (req.tipPixels && !req.tipPixels->empty()) {
                    device_->BindTip(req.tipId, req.tipW, req.tipH, *req.tipPixels);
                }
                if (req.paperPixels && !req.paperPixels->empty()) {
                    device_->BindPaper(req.paperId, req.paperW, req.paperH, *req.paperPixels);
                }
                if (req.maskParams.enabled && req.maskWords && !req.maskWords->empty()) {
                    device_->BindMask(req.maskId, *req.maskWords);
                } else {
                    device_->ClearMask();
                }
                if (req.dabRows && !req.dabRows->empty()) {
                    if (req.colorMixTipUpdate) {
                        device_->DispatchColorMixTipUpdateRows(req.colorMixTipJob, *req.dabRows);
                    }
                    device_->SubmitDabRows(*req.dabRows, req.maskParams.enabled ? &req.maskParams : nullptr,
                                           req.colorMixRowFlags, req.colorMixRowFgColorBgr, req.colorMixRowGainQ15, req.colorMixRowPad);
                }
                req.ok = true;
                break;

            case WorkerOp::SubmitDab2D:
                // Synchronous first-dab verify ALWAYS runs with allowMip=false so the 0-LSB
                // hardware self-verification checks the exact path even when Mipmap mode is on!
                if (req.tipPixels && !req.tipPixels->empty()) {
                    device_->BindTip(req.tipId, req.tipW, req.tipH, *req.tipPixels);
                }
                if (req.paperPixels && !req.paperPixels->empty()) {
                    device_->BindPaper(req.paperId, req.paperW, req.paperH, *req.paperPixels);
                }
                if (req.maskParams.enabled && req.maskWords && !req.maskWords->empty()) {
                    device_->BindMask(req.maskId, *req.maskWords);
                } else {
                    device_->ClearMask();
                }
                if (req.dab2DTiles && !req.dab2DTiles->empty()) {
                    if (req.colorMixTipUpdate) {
                        device_->DispatchColorMixTipUpdate(req.colorMixTipJob, *req.dab2DTiles);
                    }
                    device_->SubmitDab2DTiles(*req.dab2DTiles, /*allowMip=*/false);
                }
                req.ok = true;
                break;

            case WorkerOp::SubmitWetM3:
                if (!device_->BindCachedTip(req.tipId)) {
                    if (req.tipPixels && !req.tipPixels->empty()) {
                        device_->BindTip(req.tipId, req.tipW, req.tipH, *req.tipPixels);
                    } else {
                        req.ok = false;
                        break;
                    }
                }
                if (!device_->BindCachedPaper(req.paperId)) {
                    if (req.paperPixels && !req.paperPixels->empty()) {
                        device_->BindPaper(req.paperId, req.paperW, req.paperH, *req.paperPixels);
                    } else {
                        req.ok = false;
                        break;
                    }
                }
                if (req.maskParams.enabled && req.maskWords && !req.maskWords->empty()) {
                    device_->BindMask(req.maskId, *req.maskWords);
                } else {
                    device_->ClearMask();
                }
                if (req.wetM3Tiles && !req.wetM3Tiles->empty()) {
                    device_->SubmitWetM3Tiles(*req.wetM3Tiles, &req.samplerDelta);
                }
                req.ok = true;
                break;

            case WorkerOp::SubmitWetM2:
                if (!device_->BindCachedTip(req.tipId)) {
                    if (req.tipPixels && !req.tipPixels->empty()) {
                        device_->BindTip(req.tipId, req.tipW, req.tipH, *req.tipPixels);
                    } else {
                        req.ok = false;
                        break;
                    }
                }
                if (!device_->BindCachedPaper(req.paperId)) {
                    if (req.paperPixels && !req.paperPixels->empty()) {
                        device_->BindPaper(req.paperId, req.paperW, req.paperH, *req.paperPixels);
                    } else {
                        req.ok = false;
                        break;
                    }
                }
                if (req.maskParams.enabled && req.maskWords && !req.maskWords->empty()) {
                    device_->BindMask(req.maskId, *req.maskWords);
                } else {
                    device_->ClearMask();
                }
                if (req.wetM2Tiles && !req.wetM2Tiles->empty()) {
                    device_->SubmitWetM2Tiles(*req.wetM2Tiles, &req.samplerDelta);
                }
                req.ok = true;
                break;

            case WorkerOp::SubmitWetM1:
                if (!device_->BindCachedTip(req.tipId)) {
                    if (req.tipPixels && !req.tipPixels->empty()) {
                        device_->BindTip(req.tipId, req.tipW, req.tipH, *req.tipPixels);
                    } else {
                        req.ok = false;
                        break;
                    }
                }
                if (!device_->BindCachedPaper(req.paperId)) {
                    if (req.paperPixels && !req.paperPixels->empty()) {
                        device_->BindPaper(req.paperId, req.paperW, req.paperH, *req.paperPixels);
                    } else {
                        req.ok = false;
                        break;
                    }
                }
                if (req.maskParams.enabled && req.maskWords && !req.maskWords->empty()) {
                    device_->BindMask(req.maskId, *req.maskWords);
                } else {
                    device_->ClearMask();
                }
                if (req.wetM1Tiles && !req.wetM1Tiles->empty() &&
                    (req.useGpuCarry || (req.blurPixels && !req.blurPixels->empty()))) {
                    static const std::vector<uint64_t> kEmptyBlur{};
                    device_->SubmitWetM1Tiles(*req.wetM1Tiles, req.blurPixels ? *req.blurPixels : kEmptyBlur, req.useGpuCarry);
                }
                req.ok = true;
                break;

            case WorkerOp::BlurGenCarry:
                if (req.blurGenTiles) {
                    req.blurGenAccepted = device_->SubmitBlurGenCarry(req.blurGenCb, *req.blurGenTiles);
                    req.affectedTiles = req.blurGenAccepted ? static_cast<uint32_t>(req.blurGenTiles->size()) : 0u;
                } else {
                    req.blurGenAccepted = false;
                }
                req.ok = true;
                break;

            case WorkerOp::BlurGenSpatial:
                if (req.blurGenTiles) {
                    req.blurGenAccepted = device_->SubmitBlurGenSpatial(req.blurSpatialCb, *req.blurGenTiles);
                    req.affectedTiles = req.blurGenAccepted ? static_cast<uint32_t>(req.blurGenTiles->size()) : 0u;
                } else {
                    req.blurGenAccepted = false;
                }
                req.ok = true;
                break;

            case WorkerOp::UploadM1Carry:
                if (req.m1CarryHostData && req.m1CarryHostDim > 0) {
                    device_->UploadM1CarryFromHost(req.m1CarryHostData, req.m1CarryHostPitch, req.m1CarryHostDim);
                    req.ok = true;
                } else {
                    req.ok = false;
                }
                break;

            case WorkerOp::ReadbackM1Carry:
                if (req.m1CarryHostData && req.m1CarryHostDim > 0) {
                    req.ok = device_->ReadbackM1CarryToHost(req.m1CarryHostData, req.m1CarryHostPitch, req.m1CarryHostDim);
                } else {
                    req.ok = false;
                }
                break;

            case WorkerOp::CompositeStrokeToLayer:
                req.destDeferred = false;
                if (req.compositeTiles && req.compositeMaskBytes) {
                    req.compositeAccepted = device_->SubmitStrokeToLayerComposite(
                        req.compositeParams, *req.compositeTiles, *req.compositeMaskBytes,
                        req.deferDestReadback, &req.destDeferred);
                    req.affectedTiles = req.compositeAccepted
                        ? static_cast<uint32_t>(req.compositeTiles->size())
                        : 0u;
                    if (req.compositeAccepted && req.compositeParams.colorMixPaintMode != 0u) {
                        if (req.colorMixPrefetchBaseTiles && !req.colorMixPrefetchBaseTiles->empty()) {
                            device_->PrefetchColorMixBaseTiles(*req.colorMixPrefetchBaseTiles);
                        }
                        if (req.colorMixActiveBaseImg != 0u) {
                            device_->SetActiveStrokeBaseImg(req.colorMixActiveBaseImg);
                        }
                    }
                } else {
                    req.compositeAccepted = false;
                }
                req.ok = true;
                break;

            case WorkerOp::LiquifyWarpBilinear:
                req.liquifyAccepted = device_->SubmitLiquifyWarpBilinear(
                    req.liquifySrcPixels, req.liquifySrcW, req.liquifySrcH,
                    req.liquifySrcOriginX, req.liquifySrcOriginY,
                    req.liquifyDispXY, req.liquifyDstW, req.liquifyDstH,
                    req.liquifyDstOriginX, req.liquifyDstOriginY,
                    req.liquifyFillAlpha, req.liquifyNumCh,
                    req.liquifyOutPixels);
                req.ok = true;
                break;

            case WorkerOp::FlushAllKeepResident:
                req.affectedTiles = device_->FlushAllDirty();
                req.ok = true;
                break;

            case WorkerOp::FlushRectKeepResident:
                req.affectedTiles = device_->FlushDirtyInRect(
                    req.flushRect[0], req.flushRect[1], req.flushRect[2], req.flushRect[3]);
                req.ok = true;
                break;

            case WorkerOp::FlushAllAndEvict:
                req.affectedTiles = device_->FlushAllDirtyAndEvict();
                if (req.resetColorMixTip) device_->ResetColorMixTipState(true);
                if (req.clearTexIds) device_->ResetTextureCacheIds();
                req.ok = true;
                break;

            case WorkerOp::BarrierReadBatched:
                req.affectedTiles = device_->BarrierBeforeReadBatched(req.blockA);
                req.ok = true;
                break;

            case WorkerOp::BarrierUndoEvict: {
                uint32_t hit = 0;
                if (req.blockA && device_->BarrierBeforeTileLifecycle(req.blockA, true)) ++hit;
                if (req.blockB && req.blockB != req.blockA &&
                    device_->BarrierBeforeTileLifecycle(req.blockB, true)) ++hit;
                req.affectedTiles = hit;
                req.ok = true;
                break;
            }

            case WorkerOp::BarrierForeignWrite: {
                uint32_t hit = 0;
                if (req.blockA && device_->BarrierBeforeForeignWrite(req.blockA)) ++hit;
                if (req.blockB && req.blockB != req.blockA &&
                    device_->BarrierBeforeForeignWrite(req.blockB)) ++hit;
                req.affectedTiles = hit;
                req.ok = true;
                break;
            }

            case WorkerOp::BarrierTileLifecycle:
                req.affectedTiles = (req.blockA && device_->BarrierBeforeTileLifecycle(req.blockA, req.preserveData)) ? 1u : 0u;
                req.ok = true;
                break;

            case WorkerOp::DiscardAllDirty:
                device_->DiscardAllDirty();
                req.ok = true;
                break;

            default:
                req.ok = false;
                break;
            }

            device_->TakeDrainedBlocks(req.drainedBlocks);
            req.occupiedCountAfter = device_->TotalOccupiedCount();
            req.dirtyCountAfter = device_->TotalDirtyCount();
            req.deviceStats = device_->Stats();
            req.poolStats = device_->CombinedPoolStats();
        } catch (...) {
            req.ok = false;
            if (device_) {
                device_->TakeDrainedBlocks(req.drainedBlocks);
                req.occupiedCountAfter = device_->TotalOccupiedCount();
                req.dirtyCountAfter = device_->TotalDirtyCount();
            }
        }
    }

    static DWORD WINAPI AsyncWarmupThread(LPVOID param) {
        auto* self = static_cast<EngineState*>(param);
        std::lock_guard<std::mutex> hl(self->hostMutex_);
        if (self->faulted_.load(std::memory_order_acquire) || self->ready_.load(std::memory_order_acquire)) {
            return 0;
        }
        WorkerRequest req{};
        req.op = WorkerOp::Warmup;
        if (self->ExecOnWorkerLocked(req)) {
            if (!self->mockMode_) {
                if (req.wetM3LinWarmupOk) self->firstWetLinearVerified_.store(true, std::memory_order_release);
                if (req.wetM3PercWarmupOk) self->firstWetPerceptualVerified_.store(true, std::memory_order_release);
                if (req.wetM2LinWarmupOk) self->firstWetM2LinearVerified_.store(true, std::memory_order_release);
                if (req.wetM2PercWarmupOk) self->firstWetM2PerceptualVerified_.store(true, std::memory_order_release);
                if (req.wetM1LinWarmupOk) self->firstWetM1LinearVerified_.store(true, std::memory_order_release);
                if (req.wetM1PercWarmupOk) self->firstWetM1PerceptualVerified_.store(true, std::memory_order_release);
            }
            self->ApplyDetectedBudgetLocked(req.budgetAfter);
            self->ApplyCalibrationLocked(req.calibrationAfter);
            self->RecordFlushQpc();
            self->ready_.store(true, std::memory_order_release);
        } else {
            self->TripFault(1u);
        }
        return 0;
    }

    void StartWorkerAndWarmupLocked() noexcept {
        if (workerStarted_) return;
        LARGE_INTEGER freq{};
        if (QueryPerformanceFrequency(&freq) && freq.QuadPart > 0) qpcFreq_ = freq.QuadPart;
        // 100 ms backstop pace: B1 PinForRead already triggers instant on-demand batched flush
        // whenever CSP's viewport paints, while 100 ms avoids redundant 30 Hz GPU pipeline stalls
        // during tight MouseBridge catch-up bursts (dirty pressure >=48 slots also flushes early).
        if (displayPaceTicks_ == 0) displayPaceTicks_ = (std::max<int64_t>)(1, qpcFreq_ * 100 / 1000);
        if (compositePaceTicks_.load(std::memory_order_acquire) == 0) {
            compositePaceTicks_.store((std::max<int64_t>)(1, qpcFreq_ * 14 / 1000), std::memory_order_release);
        }
        if (keepAliveTicks_ == 0) keepAliveTicks_ = (std::max<int64_t>)(1, qpcFreq_ * 50 / 1000);

        HANDLE wThread = CreateThread(nullptr, 0, &WorkerThreadEntry, this, 0, nullptr);
        if (!wThread) {
            TripFault(2u);
            return;
        }
        CloseHandle(wThread);
        workerStarted_ = true;
        workerStartedAtomic_.store(true, std::memory_order_release);

        HANDLE bootThread = CreateThread(nullptr, 0, &AsyncWarmupThread, this, 0, nullptr);
        if (!bootThread) {
            TripFault(3u);
            return;
        }
        CloseHandle(bootThread);
    }

    static bool VerifyFlatTipExact(const FlatTipSlot& slot, const uint8_t* ptr,
                                   int32_t w, int32_t h, int32_t pitch, int32_t step) noexcept {
        const size_t rowBytes = size_t(w) * size_t(step);
        const size_t totalBytes = rowBytes * size_t(h);
        if (!ptr || totalBytes == 0 || slot.rawBytes.size() != totalBytes) return false;
        if (size_t(pitch) == rowBytes) {
            return SafeMemEqual(ptr, slot.rawBytes.data(), totalBytes);
        }
        for (int32_t y = 0; y < h; ++y) {
            if (!SafeMemEqual(ptr + size_t(y) * size_t(pitch),
                              slot.rawBytes.data() + size_t(y) * rowBytes, rowBytes)) {
                return false;
            }
        }
        return true;
    }

    static bool ReadAndPackFlatTip(const uint8_t* ptr, int32_t w, int32_t h,
                                   int32_t pitch, int32_t step, uint32_t tipFormat,
                                   std::vector<uint8_t>& outRaw,
                                   std::vector<uint32_t>& outPixels) noexcept {
        if (!ptr || w <= 0 || h <= 0 || step <= 0 || pitch < w * step) return false;
        const size_t rowBytes = size_t(w) * size_t(step);
        const size_t totalRaw = rowBytes * size_t(h);
        const size_t totalPx = size_t(w) * size_t(h);
        try {
            outRaw.resize(totalRaw);
            outPixels.resize(totalPx);
        } catch (...) {
            outRaw.clear();
            outPixels.clear();
            return false;
        }
        if (size_t(pitch) == rowBytes) {
            if (!SafeCopyBytes(outRaw.data(), ptr, totalRaw)) return false;
        } else {
            for (int32_t y = 0; y < h; ++y) {
                if (!SafeCopyBytes(outRaw.data() + size_t(y) * rowBytes,
                                   ptr + size_t(y) * size_t(pitch), rowBytes)) {
                    return false;
                }
            }
        }
        const uint8_t* src = outRaw.data();
        uint32_t* dst = outPixels.data();
        if (tipFormat == 1u) {
            for (size_t i = 0; i < totalPx; ++i) {
                dst[i] = uint32_t(src[i]);
            }
        } else if (tipFormat == 0u) {
            for (size_t i = 0; i < totalPx; ++i) {
                const uint32_t g = src[i * 2u + 0u];
                const uint32_t a = src[i * 2u + 1u];
                dst[i] = a | (g << 8);
            }
        } else if (tipFormat == 2u) {
            for (size_t i = 0; i < totalPx; ++i) {
                const uint32_t b = src[i * 4u + 0u];
                const uint32_t g = src[i * 4u + 1u];
                const uint32_t r = src[i * 4u + 2u];
                const uint32_t a = src[i * 4u + 3u];
                dst[i] = a | (b << 8) | (g << 16) | (r << 24);
            }
        } else {
            return false;
        }
        return true;
    }

    void ResetDabState() noexcept {
        dabRows_.clear();
        dab2DTiles_.clear();
        dabWetM3Tiles_.clear();
        dabWetM2Tiles_.clear();
        dabWetM1Tiles_.clear();
        dabBlurPixels_.clear();
        dabUseGpuCarry_ = false;
        dabLocalPinned_.clear();
        dabTipPins_.reset();
        dabMaskWords_.clear();
        dabMaskParams_ = {};
        dabMaskId_ = 0;
        dabContext_ = nullptr;
        dabSourceReader_ = nullptr;
        dabSourceImage_ = nullptr;
        dabSourceW_ = 0;
        dabSourceH_ = 0;
        dabTipFormat_ = 0;
        dabNonHq_ = false;
        dabHasMask_ = false;
        dabPaperData_ = nullptr;
        dabPaperW_ = 0;
        dabPaperH_ = 0;
        dabPaperPitch_ = 0;
        dabSourceReady_ = false;
        dabTipFromCache_ = false;
        dabTipCacheSlot_ = -1;
        dabTipSparse_ = {};
        dabSourceIsFlat_ = false;
        dabFlatPtr_ = nullptr;
        dabFlatPitch_ = 0;
        dabFlatStep_ = 0;
        dabFlatSpan_ = {};
        dabFlatCacheSlot_ = -1;
    }

    // Read-only verified lookup of cached tip sparse metadata BEFORE seeking any canvas tiles.
    bool PeekCachedTipSparse(void* ctx, int32_t tipW, int32_t tipH, uint32_t tipFormat, TipSparseMeta& out) noexcept {
        out = {};
        if (!ctx || tipW <= 0 || tipH <= 0) return false;
        const uint32_t curMatDefocusPct = QueryActiveMaterialDefocusPct();
        if (CtxLoad<int32_t>(ctx, 0x90) != 0) {
            const auto* flatPtr = reinterpret_cast<const uint8_t*>(SafeLoadPtr(ctx, CtxOff(0x238)));
            const int32_t flatPitch = SafeLoadI32(ctx, CtxOff(0x240));
            const int32_t flatStep = SafeLoadI32(ctx, CtxOff(0x244));
            const int32_t expectedStep = (tipFormat == 2u) ? 4 : ((tipFormat == 0u) ? 2 : 1);
            if (!flatPtr || flatStep != expectedStep || flatPitch < tipW * flatStep || flatPitch > 65536) return false;
            // Exact byte-verified pre-seek lookup for <=256KB flat tips (<=12us, mathematically 0-LSB safe).
            if (uint64_t(tipW) * uint64_t(tipH) * uint64_t(flatStep) > 256ULL * 1024ULL) return false;
            for (size_t s = 0; s < kFlatTipCacheSlots; ++s) {
                const auto& slot = flatTipCache_[s];
                if (!slot.valid || !slot.sparse.valid) continue;
                if (slot.ptr == flatPtr && slot.w == tipW && slot.h == tipH &&
                    slot.pitch == flatPitch && slot.step == flatStep && slot.format == tipFormat &&
                    slot.defocusPct == curMatDefocusPct &&
                    VerifyFlatTipExact(slot, flatPtr, tipW, tipH, flatPitch, flatStep)) {
                    out = slot.sparse;
                    return true;
                }
            }
            return false;
        }
        if (hostTipActiveMask_.load(std::memory_order_acquire) == 0u) return false;
        void* reader = Load<void*>(ctx, 0xb8);
        if (!reader || Load<int32_t>(reader, 0x10) != 0 || Load<int32_t>(reader, 0x14) != 1) return false;
        void* img = Load<void*>(reader, 8);
        if (!img) return false;
        bool overflow = false;
        if (!ReadImageTipBlocks(img, scratchTipBlocks_, &overflow)) return false;
        for (size_t s = 0; s < kHostTipCacheSlots; ++s) {
            const auto& slot = hostTipCache_[s];
            if (!slot.valid.load(std::memory_order_acquire)) continue;
            if (slot.image == img && slot.w == tipW && slot.h == tipH &&
                slot.format == tipFormat && slot.defocusPct == curMatDefocusPct &&
                slot.sparse.valid &&
                slot.blocks == scratchTipBlocks_) {
                out = slot.sparse;
                return slot.valid.load(std::memory_order_acquire);
            }
        }
        return false;
    }

    // Mathematically conservative 0-LSB tile culling test using exact 17.15 fixed-point corner bounds
    // against TipSparseMeta Tight-Bounds and 8x8 non-zero alpha block bitmask.
    template <class DescT>
    static bool CanCullSubRectBySparseMeta(const TipSparseMeta& m, int32_t tipW, int32_t tipH,
                                           bool clampX, bool clampY, bool nonHq,
                                           int32_t subL, int32_t subT, int32_t subR, int32_t subB,
                                           const DescT& d) noexcept {
        if (!m.valid || tipW <= 0 || tipH <= 0 || subR <= subL || subB <= subT) return false;
        if ((clampX && m.borderXHasAlpha) || (clampY && m.borderYHasAlpha)) return false;
        if (m.allZero) return true;

        const uint32_t wMinus1 = static_cast<uint32_t>(subR - subL - 1);
        const uint32_t hMinus1 = static_cast<uint32_t>(subB - subT - 1);
        const uint32_t xMaxIdx = nonHq ? wMinus1 : (2u * wMinus1 + 1u);

        // Guard against 32-bit wrap in fixed-point corner evaluation.
        const int64_t spanUX0 = std::abs(int64_t(d.stepX0)) * int64_t(xMaxIdx) + std::abs(int64_t(d.rowStepX0)) * int64_t(hMinus1);
        const int64_t spanUY0 = std::abs(int64_t(d.stepY0)) * int64_t(xMaxIdx) + std::abs(int64_t(d.rowStepY0)) * int64_t(hMinus1);
        const int64_t spanUX2 = std::abs(int64_t(d.stepX2)) * int64_t(xMaxIdx) + std::abs(int64_t(d.rowStepX2)) * int64_t(hMinus1);
        const int64_t spanUY2 = std::abs(int64_t(d.stepY2)) * int64_t(xMaxIdx) + std::abs(int64_t(d.rowStepY2)) * int64_t(hMinus1);
        if (spanUX0 > (1LL << 29) || spanUY0 > (1LL << 29) || spanUX2 > (1LL << 29) || spanUY2 > (1LL << 29)) return false;

        auto mulHi = [](uint32_t frac, uint32_t dy) noexcept -> int64_t {
            return static_cast<int64_t>((uint64_t(frac) * uint64_t(dy)) >> 32);
        };

        int64_t minUfp = INT64_MAX, maxUfp = INT64_MIN;
        int64_t minVfp = INT64_MAX, maxVfp = INT64_MIN;
        const uint32_t dyVals[2] = {0u, hMinus1};
        const uint32_t dxVals[2] = {0u, xMaxIdx};
        for (uint32_t dy : dyVals) {
            const int64_t b0x = int64_t(d.origin0X) + int64_t(d.rowStepX0) * int64_t(dy) + mulHi(d.rowStepFracX0, dy);
            const int64_t b0y = int64_t(d.origin0Y) + int64_t(d.rowStepY0) * int64_t(dy) + mulHi(d.rowStepFracY0, dy);
            for (uint32_t xi : dxVals) {
                const int64_t u = b0x + int64_t(d.stepX0) * int64_t(xi);
                const int64_t v = b0y + int64_t(d.stepY0) * int64_t(xi);
                if (u < minUfp) minUfp = u;
                if (u > maxUfp) maxUfp = u;
                if (v < minVfp) minVfp = v;
                if (v > maxVfp) maxVfp = v;
            }
            if (!nonHq) {
                const int64_t b2x = int64_t(d.origin2X) + int64_t(d.rowStepX2) * int64_t(dy) + mulHi(d.rowStepFracX2, dy);
                const int64_t b2y = int64_t(d.origin2Y) + int64_t(d.rowStepY2) * int64_t(dy) + mulHi(d.rowStepFracY2, dy);
                for (uint32_t xi : dxVals) {
                    const int64_t u = b2x + int64_t(d.stepX2) * int64_t(xi);
                    const int64_t v = b2y + int64_t(d.stepY2) * int64_t(xi);
                    if (u < minUfp) minUfp = u;
                    if (u > maxUfp) maxUfp = u;
                    if (v < minVfp) minVfp = v;
                    if (v > maxVfp) maxVfp = v;
                }
            }
        }

        // Conservative +-1 texel pad for rounding / fractional carry safety.
        int32_t minU = static_cast<int32_t>(minUfp >> 15) - 1;
        int32_t maxU = static_cast<int32_t>(maxUfp >> 15) + 1;
        int32_t minV = static_cast<int32_t>(minVfp >> 15) - 1;
        int32_t maxV = static_cast<int32_t>(maxVfp >> 15) + 1;

        if (minU < 0) minU = 0;
        if (maxU >= tipW) maxU = tipW - 1;
        if (minV < 0) minV = 0;
        if (maxV >= tipH) maxV = tipH - 1;
        if (minU > maxU || minV > maxV) return true;
        if (maxU < m.nzMinX || minU > m.nzMaxX || maxV < m.nzMinY || minV > m.nzMaxY) return true;

        const int32_t blkW = (tipW + 7) / 8;
        const int32_t blkH = (tipH + 7) / 8;
        const int32_t bx0 = (std::max)(0, (std::min)(7, minU / blkW));
        const int32_t bx1 = (std::max)(0, (std::min)(7, maxU / blkW));
        const int32_t by0 = (std::max)(0, (std::min)(7, minV / blkH));
        const int32_t by1 = (std::max)(0, (std::min)(7, maxV / blkH));
        uint64_t tileMask = 0ULL;
        const uint64_t rowBits = ((1ULL << (bx1 - bx0 + 1)) - 1ULL) << bx0;
        for (int32_t by = by0; by <= by1; ++by) {
            tileMask |= (rowBits << (by * 8));
        }
        return (tileMask & m.mask8x8) == 0ULL;
    }

    bool InitDabSource(void* c, const void* texture, const HostOutputTile& a, const HostOutputTile& g,
                       uint32_t tipFormat) {
        return InitDabSourceSpans(c, texture, a.image, g.image, a.span, g.span, tipFormat);
    }

    bool InitDabSourceSpans(void* c, const void* texture, void* outImgA, void* outImgB,
                            Range outSpanA, Range outSpanB, uint32_t tipFormat) {
        const bool isCircle = (tipFormat == 3u);
        const bool isFlat = !isCircle && (CtxLoad<int32_t>(c, 0x90) != 0);
        const uint32_t curMatDefocusPct = isCircle ? 0u : QueryActiveMaterialDefocusPct();
        dabSourceIsFlat_ = isFlat;
        dabFlatPtr_ = nullptr;
        dabFlatPitch_ = 0;
        dabFlatStep_ = 0;
        dabFlatSpan_ = {};
        dabFlatCacheSlot_ = -1;
        dabTipFromCache_ = false;
        dabTipCacheSlot_ = -1;

        std::unique_ptr<BrushPinnedSource::Snapshot> pins;
        if (isCircle) {
            dabSourceReader_ = nullptr;
            dabSourceImage_ = nullptr;
            if (dabCircleLutPixels_.empty() || dabCircleLutPixels_.size() > 4097u) return false;
            dabSourceW_ = static_cast<int32_t>(dabCircleLutPixels_.size());
            dabSourceH_ = 1;
            dabTipFormat_ = 3u;
            dabTipHash_ = dabCircleLutHash_ ? dabCircleLutHash_ : 0xC1EC1E0000000001ULL;
            dabTipPixels_ = dabCircleLutPixels_;
            dabTipSparse_ = {};
        } else if (isFlat) {
            dabSourceReader_ = nullptr;
            dabSourceImage_ = nullptr;
            dabSourceW_ = CtxLoad<int32_t>(c, 0x1fc);
            dabSourceH_ = CtxLoad<int32_t>(c, 0x200);
            dabTipFormat_ = tipFormat;
            const auto* flatPtr = reinterpret_cast<const uint8_t*>(SafeLoadPtr(c, CtxOff(0x238)));
            const int32_t flatPitch = SafeLoadI32(c, CtxOff(0x240));
            const int32_t flatStep = SafeLoadI32(c, CtxOff(0x244));
            const int32_t expectedStep = (tipFormat == 2u) ? 4 : ((tipFormat == 0u) ? 2 : 1);
            if (!flatPtr || dabSourceW_ <= 0 || dabSourceH_ <= 0 ||
                dabSourceW_ > 4096 || dabSourceH_ > 4096 ||
                flatStep != expectedStep || flatPitch < dabSourceW_ * flatStep || flatPitch > 65536) {
                return false;
            }
            if (uint64_t(dabSourceW_) * uint64_t(dabSourceH_) > maxTipPixels_) {
                tipCacheMissOversize_.fetch_add(1, std::memory_order_relaxed);
                return false;
            }
            const uint64_t spanBytes = uint64_t(dabSourceH_) * uint64_t(flatPitch);
            if (spanBytes > 256ULL * 1024ULL * 1024ULL) return false;
            const Range flatSpan = Span(flatPtr, static_cast<size_t>(spanBytes));
            if (!flatSpan.first || Overlap(flatSpan, outSpanA) || (outSpanB.first && Overlap(flatSpan, outSpanB))) {
                return false;
            }
            dabFlatPtr_ = flatPtr;
            dabFlatPitch_ = flatPitch;
            dabFlatStep_ = flatStep;
            dabFlatSpan_ = flatSpan;

            bool flatHit = false;
            for (size_t s = 0; s < kFlatTipCacheSlots; ++s) {
                auto& slot = flatTipCache_[s];
                if (!slot.valid || slot.ptr != flatPtr || slot.w != dabSourceW_ || slot.h != dabSourceH_ ||
                    slot.pitch != flatPitch || slot.step != flatStep || slot.format != tipFormat ||
                    slot.defocusPct != curMatDefocusPct || slot.pixels.empty()) {
                    continue;
                }
                if (VerifyFlatTipExact(slot, flatPtr, dabSourceW_, dabSourceH_, flatPitch, flatStep)) {
                    slot.lastUse = ++flatTipClock_;
                    dabTipHash_ = slot.hash;
                    dabFlatCacheSlot_ = static_cast<int32_t>(s);
                    dabTipSparse_ = slot.sparse;
                    tipCacheHits_.fetch_add(1, std::memory_order_relaxed);
                    flatHit = true;
                    break;
                }
            }
            if (!flatHit) {
                std::vector<uint8_t> tmpRaw;
                std::vector<uint32_t> tmpPixels;
                if (!ReadAndPackFlatTip(flatPtr, dabSourceW_, dabSourceH_, flatPitch, flatStep,
                                        tipFormat, tmpRaw, tmpPixels)) {
                    return false;
                }
                if (curMatDefocusPct > 0u) {
                    ColorMixMath::ApplyColorMixRadialDefocusToTipPixels(
                        tmpPixels.data(), dabSourceW_, dabSourceH_, curMatDefocusPct);
                }
                uint64_t h = HashU32Buffer(tmpPixels) ^ (uint64_t(tipFormat + 1u) * 0x9e3779b97f4a7c15ULL);
                if (curMatDefocusPct > 0u) h ^= uint64_t(curMatDefocusPct) * 0x94d049bb133111ebULL;
                h ^= 0x517cc1b727220a95ULL;
                dabTipHash_ = h ? h : 1ULL;
                dabTipSparse_ = ComputeTipSparseMeta(tmpPixels, dabSourceW_, dabSourceH_);

                size_t victim = kFlatTipCacheSlots;
                for (size_t s = 0; s < kFlatTipCacheSlots; ++s) {
                    if (flatTipCache_[s].ptr == flatPtr && flatTipCache_[s].format == tipFormat &&
                        flatTipCache_[s].defocusPct == curMatDefocusPct) {
                        victim = s;
                        break;
                    }
                }
                if (victim == kFlatTipCacheSlots) {
                    uint64_t oldest = UINT64_MAX;
                    for (size_t s = 0; s < kFlatTipCacheSlots; ++s) {
                        if (!flatTipCache_[s].valid) { victim = s; break; }
                        if (flatTipCache_[s].lastUse < oldest) { oldest = flatTipCache_[s].lastUse; victim = s; }
                    }
                }
                auto& slot = flatTipCache_[victim];
                slot.valid = true;
                slot.ptr = flatPtr;
                slot.w = dabSourceW_;
                slot.h = dabSourceH_;
                slot.pitch = flatPitch;
                slot.step = flatStep;
                slot.format = tipFormat;
                slot.defocusPct = curMatDefocusPct;
                slot.hash = dabTipHash_;
                slot.lastUse = ++flatTipClock_;
                slot.sparse = dabTipSparse_;
                slot.rawBytes = std::move(tmpRaw);
                slot.pixels = std::move(tmpPixels);
                dabFlatCacheSlot_ = static_cast<int32_t>(victim);

                const size_t flatBudget = tipCacheMaxBytes_
                    ? (std::max)(size_t(32ULL * 1024 * 1024), tipCacheMaxBytes_ / 2)
                    : size_t(64ULL * 1024 * 1024);
                size_t totalFlatBytes = 0;
                for (const auto& sl : flatTipCache_) {
                    if (sl.valid) totalFlatBytes += sl.rawBytes.size() + sl.pixels.size() * sizeof(uint32_t);
                }
                while (totalFlatBytes > flatBudget) {
                    size_t drop = kFlatTipCacheSlots;
                    uint64_t dropOldest = UINT64_MAX;
                    for (size_t s = 0; s < kFlatTipCacheSlots; ++s) {
                        if (s == victim || !flatTipCache_[s].valid) continue;
                        if (flatTipCache_[s].lastUse < dropOldest) {
                            dropOldest = flatTipCache_[s].lastUse;
                            drop = s;
                        }
                    }
                    if (drop == kFlatTipCacheSlots) break;
                    auto& ds = flatTipCache_[drop];
                    totalFlatBytes -= (ds.rawBytes.size() + ds.pixels.size() * sizeof(uint32_t));
                    ds.valid = false;
                    ds.rawBytes.clear();
                    ds.rawBytes.shrink_to_fit();
                    ds.pixels.clear();
                    ds.pixels.shrink_to_fit();
                }
            }
        } else {
            dabSourceReader_ = Load<void*>(c, 0xb8);
            if (!dabSourceReader_ || Load<int32_t>(dabSourceReader_, 0x10) != 0 || Load<int32_t>(dabSourceReader_, 0x14) != 1) {
                return false;
            }
            dabSourceImage_ = Load<void*>(dabSourceReader_, 8);
            dabSourceW_ = CtxLoad<int32_t>(c, 0x1fc);
            dabSourceH_ = CtxLoad<int32_t>(c, 0x200);
            dabTipFormat_ = tipFormat;
            if (!dabSourceImage_ || dabSourceImage_ == outImgA || (outImgB && dabSourceImage_ == outImgB)) return false;
            if (dabSourceW_ <= 0 || dabSourceH_ <= 0 ||
                uint64_t(dabSourceW_) * uint64_t(dabSourceH_) > maxTipPixels_) {
                tipCacheMissOversize_.fetch_add(1, std::memory_order_relaxed);
                return false;
            }

            // Fast 32-slot LRU B4/B2/B3-coherent tip cache hit: skips Snapshot::Read + SafeCopyBytes +
            // HashU32Buffer when dabSourceImage_, dimensions, format, defocusPct, and every tile's PagedBlock*
            // match an unmutated cached slot (handles 32-stamp 4096px cycling brushes at ~100% hit rate!).
            bool tipCacheHit = false;
            bool watchOverflow = false;
            const bool hasImageBlocks = ReadImageTipBlocks(dabSourceImage_, scratchTipBlocks_, &watchOverflow);
            if (watchOverflow) {
                tipCacheMissWatchOverflow_.fetch_add(1, std::memory_order_relaxed);
            }
            if (hasImageBlocks && hostTipActiveMask_.load(std::memory_order_acquire) != 0u) {
                for (size_t s = 0; s < kHostTipCacheSlots; ++s) {
                    auto& slot = hostTipCache_[s];
                    if (!slot.valid.load(std::memory_order_acquire)) continue;
                    if (slot.image != dabSourceImage_ ||
                        slot.w != dabSourceW_ ||
                        slot.h != dabSourceH_ ||
                        slot.format != tipFormat ||
                        slot.defocusPct != curMatDefocusPct ||
                        slot.blocks != scratchTipBlocks_ ||
                        slot.pixels.empty()) {
                        continue;
                    }
                    bool aliasesOut = false;
                    for (const auto& sp : slot.spans) {
                        if (Overlap(sp, outSpanA) || (outSpanB.first && Overlap(sp, outSpanB))) {
                            aliasesOut = true;
                            break;
                        }
                    }
                    if (!aliasesOut && slot.valid.load(std::memory_order_acquire)) {
                        slot.lastUse = ++hostTipClock_;
                        dabTipHash_ = slot.hash;
                        dabTipFromCache_ = true;
                        dabTipCacheSlot_ = static_cast<int32_t>(s);
                        dabTipSparse_ = slot.sparse;
                        tipCacheHits_.fetch_add(1, std::memory_order_relaxed);
                        tipCacheHit = true;
                        break;
                    }
                }
            }

            if (!tipCacheHit) {
                const uint64_t epochBefore = nonDabMutateEpoch_.load(std::memory_order_acquire);
                pins = std::make_unique<BrushPinnedSource::Snapshot>();
                if (!pins->Read(calls_.readerApi, dabSourceImage_, dabSourceW_, dabSourceH_,
                                &SafeCopyBytes, outSpanA, outSpanB, &SafeReadable, tipFormat)) {
                    return false;
                }
                dabTipPixels_ = pins->Pixels();
                if (curMatDefocusPct > 0u) {
                    ColorMixMath::ApplyColorMixRadialDefocusToTipPixels(
                        dabTipPixels_.data(), dabSourceW_, dabSourceH_, curMatDefocusPct);
                }
                uint64_t h = HashU32Buffer(dabTipPixels_) ^ (uint64_t(tipFormat + 1u) * 0x9e3779b97f4a7c15ULL);
                if (curMatDefocusPct > 0u) h ^= uint64_t(curMatDefocusPct) * 0x94d049bb133111ebULL;
                dabTipHash_ = h ? h : 1ULL;
                dabTipFromCache_ = false;
                dabTipCacheSlot_ = -1;
                dabTipSparse_ = ComputeTipSparseMeta(dabTipPixels_, dabSourceW_, dabSourceH_);

                bool postOverflow = false;
                if (hasImageBlocks && ReadImageTipBlocks(dabSourceImage_, scratchTipBlocks_, &postOverflow)) {
                    const uint32_t nWatch = static_cast<uint32_t>(scratchTipBlocks_.size());
                    if (nWatch > 0 && nWatch <= kMaxFastTipWatch) {
                        // Reuse existing slot for the same (image, format, defocusPct), else pick first invalid or LRU slot.
                        size_t victim = kHostTipCacheSlots;
                        for (size_t s = 0; s < kHostTipCacheSlots; ++s) {
                            if (hostTipCache_[s].image == dabSourceImage_ && hostTipCache_[s].format == tipFormat &&
                                hostTipCache_[s].defocusPct == curMatDefocusPct) {
                                victim = s;
                                break;
                            }
                        }
                        if (victim == kHostTipCacheSlots) {
                            uint64_t oldest = UINT64_MAX;
                            for (size_t s = 0; s < kHostTipCacheSlots; ++s) {
                                if (!hostTipCache_[s].valid.load(std::memory_order_acquire)) { victim = s; break; }
                                if (hostTipCache_[s].lastUse < oldest) { oldest = hostTipCache_[s].lastUse; victim = s; }
                            }
                        }
                        auto& slot = hostTipCache_[victim];
                        slot.valid.store(false, std::memory_order_release);
                        uint64_t bloom = 0ULL;
                        for (uint32_t i = 0; i < nWatch; ++i) {
                            slot.watchSlots[i].store(scratchTipBlocks_[i], std::memory_order_relaxed);
                            bloom |= TipBlockBloomMask(scratchTipBlocks_[i]);
                        }
                        slot.watchBloom.store(bloom, std::memory_order_relaxed);
                        slot.watchCount.store(nWatch, std::memory_order_release);
                        slot.image = dabSourceImage_;
                        slot.w = dabSourceW_;
                        slot.h = dabSourceH_;
                        slot.format = tipFormat;
                        slot.defocusPct = curMatDefocusPct;
                        slot.hash = dabTipHash_;
                        slot.lastUse = ++hostTipClock_;
                        slot.sparse = dabTipSparse_;
                        slot.blocks = scratchTipBlocks_;
                        slot.spans = pins->Spans();
                        slot.pixels = dabTipPixels_;
                        slot.valid.store(true, std::memory_order_release);
                        hostTipActiveMask_.fetch_or(1u << victim, std::memory_order_acq_rel);
                        if (nonDabMutateEpoch_.load(std::memory_order_acquire) != epochBefore) {
                            slot.valid.store(false, std::memory_order_release);
                        } else if (tipCacheMaxBytes_ > 0) {
                            // Bound host RAM tip cache bytes cleanly (prevents 32 x 4096px = 2GB RAM bloat!).
                            size_t totalHostBytes = 0;
                            for (size_t s = 0; s < kHostTipCacheSlots; ++s) {
                                if (hostTipCache_[s].valid.load(std::memory_order_acquire)) {
                                    totalHostBytes += hostTipCache_[s].pixels.size() * sizeof(uint32_t);
                                }
                            }
                            while (totalHostBytes > tipCacheMaxBytes_) {
                                size_t drop = kHostTipCacheSlots;
                                uint64_t dropOldest = UINT64_MAX;
                                for (size_t s = 0; s < kHostTipCacheSlots; ++s) {
                                    if (s == victim) continue;
                                    if (!hostTipCache_[s].valid.load(std::memory_order_acquire) || hostTipCache_[s].pixels.empty()) continue;
                                    if (hostTipCache_[s].lastUse < dropOldest) {
                                        dropOldest = hostTipCache_[s].lastUse;
                                        drop = s;
                                    }
                                }
                                if (drop == kHostTipCacheSlots) break;
                                auto& ds = hostTipCache_[drop];
                                ds.valid.store(false, std::memory_order_release);
                                totalHostBytes -= ds.pixels.size() * sizeof(uint32_t);
                                ds.pixels.clear();
                                ds.pixels.shrink_to_fit();
                            }
                        }
                    }
                }
            }
        }

        dabPaperW_ = texture ? Load<int32_t>(texture, 0x70) : 1;
        dabPaperH_ = texture ? Load<int32_t>(texture, 0x74) : 1;
        dabPaperPitch_ = texture ? Load<int32_t>(texture, 0x78) : 1;
        dabPaperData_ = texture ? Load<void*>(texture, 0x40) : nullptr;
        if (dabPaperW_ <= 0 || dabPaperH_ <= 0 || dabPaperPitch_ < dabPaperW_ ||
            dabPaperPitch_ > 65536 || uint64_t(dabPaperW_) * uint64_t(dabPaperH_) > BrushOwnedSource::maxPixels) {
            return false;
        }

        if (texture) {
            const auto paperSpan = Span(dabPaperData_, size_t(dabPaperH_) * size_t(dabPaperPitch_));
            if (!paperSpan.first || Overlap(outSpanA, paperSpan) || (outSpanB.first && Overlap(outSpanB, paperSpan))) return false;
            const size_t totalPaperBytes = size_t(dabPaperW_) * size_t(dabPaperH_);
            const uint64_t curPaperEpoch = paperMutateEpoch_.load(std::memory_order_acquire);
            const auto* pBase = static_cast<const uint8_t*>(dabPaperData_);
            const size_t sampleLen = (std::min)(size_t(64), size_t(dabPaperW_));
            const size_t tailCol = size_t(dabPaperW_) - sampleLen;
            const size_t probeRows[5] = {
                0u,
                size_t(dabPaperH_ / 4),
                size_t(dabPaperH_ / 2),
                size_t((dabPaperH_ * 3) / 4),
                size_t(dabPaperH_ - 1)
            };
            const size_t probeCols[5] = {0u, tailCol / 2, tailCol / 2, tailCol / 2, tailCol};
            auto probeMatches = [&](const PaperCacheSlot& sl) noexcept -> bool {
                for (size_t pi = 0; pi < 5; ++pi) {
                    if (!SafeMemEqual(pBase + probeRows[pi] * size_t(dabPaperPitch_) + probeCols[pi],
                                      sl.samples[pi].data(), sampleLen)) {
                        return false;
                    }
                }
                return true;
            };
            auto captureProbesFromRaw = [&](PaperCacheSlot& sl) noexcept {
                for (size_t pi = 0; pi < 5; ++pi) {
                    std::memcpy(sl.samples[pi].data(),
                                sl.raw.data() + probeRows[pi] * size_t(dabPaperW_) + probeCols[pi],
                                sampleLen);
                }
            };

            // Phase 4A + Phase 6: 4-slot Paper LRU with 4-pointer multi-thread alias table + 5-point 64B probes
            // (eliminates false paper_full_compares from viewport writes AND dual-thread paper pointer ping-pong!).
            size_t matchedSlot = kPaperCacheSlots;
            for (size_t s = 0; s < kPaperCacheSlots; ++s) {
                auto& sl = paperCache_[s];
                if (!sl.valid || !sl.MatchesAlias(dabPaperData_, dabPaperPitch_) ||
                    sl.w != dabPaperW_ || sl.h != dabPaperH_ ||
                    sl.epoch != curPaperEpoch || sl.sampleLen != sampleLen ||
                    sl.raw.size() != totalPaperBytes || sl.pixels.size() != totalPaperBytes) {
                    continue;
                }
                if (probeMatches(sl)) {
                    sl.lastUse = ++paperCacheClock_;
                    matchedSlot = s;
                    paperFastReuses_.fetch_add(1, std::memory_order_relaxed);
                    break;
                }
            }
            if (matchedSlot == kPaperCacheSlots) {
                for (size_t s = 0; s < kPaperCacheSlots; ++s) {
                    auto& sl = paperCache_[s];
                    if (!sl.valid || sl.w != dabPaperW_ || sl.h != dabPaperH_ ||
                        sl.raw.size() != totalPaperBytes || sl.pixels.size() != totalPaperBytes) {
                        continue;
                    }
                    // Quick 1-probe reject before spending full SafeMemEqual across non-matching LRU slots.
                    if (sl.sampleLen == sampleLen &&
                        !SafeMemEqual(pBase, sl.samples[0].data(), sampleLen)) {
                        continue;
                    }
                    paperFullCompares_.fetch_add(1, std::memory_order_relaxed);
                    bool fullEq = false;
                    if (dabPaperPitch_ == dabPaperW_) {
                        fullEq = SafeMemEqual(dabPaperData_, sl.raw.data(), totalPaperBytes);
                    } else {
                        fullEq = true;
                        for (int32_t y = 0; y < dabPaperH_; ++y) {
                            if (!SafeMemEqual(pBase + size_t(y) * size_t(dabPaperPitch_),
                                              sl.raw.data() + size_t(y) * size_t(dabPaperW_),
                                              size_t(dabPaperW_))) {
                                fullEq = false;
                                break;
                            }
                        }
                    }
                    if (fullEq) {
                        if (sl.epoch != curPaperEpoch) {
                            sl.aliasCount = 0;
                            sl.aliasCursor = 0;
                        }
                        sl.data = dabPaperData_;
                        sl.pitch = dabPaperPitch_;
                        sl.epoch = curPaperEpoch;
                        sl.sampleLen = sampleLen;
                        sl.lastUse = ++paperCacheClock_;
                        sl.AddAlias(dabPaperData_, dabPaperPitch_);
                        captureProbesFromRaw(sl);
                        matchedSlot = s;
                        break;
                    }
                }
            }
            if (matchedSlot < kPaperCacheSlots) {
                const auto& sl = paperCache_[matchedSlot];
                dabPaperHash_ = sl.hash;
                if (dabPaperPixelsHash_ != sl.hash || dabPaperPixels_.size() != sl.pixels.size()) {
                    dabPaperPixels_ = sl.pixels;
                    dabPaperPixelsHash_ = sl.hash;
                }
            } else {
                if (!SafeReadable(dabPaperData_, size_t(dabPaperH_) * size_t(dabPaperPitch_))) return false;
                paperScratchRaw_.resize(totalPaperBytes);
                if (dabPaperPitch_ == dabPaperW_) {
                    if (!SafeCopyBytes(paperScratchRaw_.data(), dabPaperData_, totalPaperBytes)) return false;
                } else {
                    for (int32_t y = 0; y < dabPaperH_; ++y) {
                        if (!SafeCopyBytes(paperScratchRaw_.data() + size_t(y) * size_t(dabPaperW_),
                                           pBase + size_t(y) * size_t(dabPaperPitch_),
                                           size_t(dabPaperW_))) {
                            return false;
                        }
                    }
                }
                dabPaperPixels_.resize(totalPaperBytes);
                for (size_t i = 0; i < totalPaperBytes; ++i) {
                    dabPaperPixels_[i] = paperScratchRaw_[i];
                }
                dabPaperHash_ = HashU32Buffer(dabPaperPixels_);
                dabPaperPixelsHash_ = dabPaperHash_;

                // Pick LRU or invalid slot in 4-slot paper cache.
                size_t victim = 0;
                uint64_t oldest = UINT64_MAX;
                for (size_t s = 0; s < kPaperCacheSlots; ++s) {
                    if (!paperCache_[s].valid) { victim = s; break; }
                    if (paperCache_[s].lastUse < oldest) { oldest = paperCache_[s].lastUse; victim = s; }
                }
                auto& sl = paperCache_[victim];
                sl.valid = true;
                sl.data = dabPaperData_;
                sl.w = dabPaperW_;
                sl.h = dabPaperH_;
                sl.pitch = dabPaperPitch_;
                sl.hash = dabPaperHash_;
                sl.epoch = curPaperEpoch;
                sl.lastUse = ++paperCacheClock_;
                sl.sampleLen = sampleLen;
                sl.aliasCount = 0;
                sl.aliasCursor = 0;
                sl.AddAlias(dabPaperData_, dabPaperPitch_);
                sl.raw.swap(paperScratchRaw_);
                sl.pixels = dabPaperPixels_;
                captureProbesFromRaw(sl);
            }
        } else {
            if (dabPaperPixels_.size() != 1 || dabPaperPixels_[0] != 0u) {
                dabPaperPixels_.assign(1, 0u);
            }
            dabPaperHash_ = 1ULL;
            dabPaperPixelsHash_ = 1ULL;
        }

        dabTipPins_ = std::move(pins);
        dabSourceReady_ = true;
        return true;
    }

    void RecordFormatCounters(uint32_t tipMode, bool nonHq, bool hasMask) noexcept {
        if (tipMode == 1u) alphaOnlyDabs_.fetch_add(1, std::memory_order_relaxed);
        else if (tipMode == 2u) rgbaTipDabs_.fetch_add(1, std::memory_order_relaxed);
        if (nonHq) nonHqDabs_.fetch_add(1, std::memory_order_relaxed);
        if (hasMask) maskedDabs_.fetch_add(1, std::memory_order_relaxed);
        if (dabSourceIsFlat_) flatTipDabs_.fetch_add(1, std::memory_order_relaxed);
    }

    void KeepAliveGuiThread() noexcept {
        // Refresh win32k's pti->timeLastRead every ~50ms on the GUI drawing thread
        // without removing messages or dispatching SendMessage, preventing Windows 5s
        // HungAppTimeout / DWM Ghost even during multi-second giant-brush strokes.
        if (!mockMode_ && keepAliveTicks_ > 0 && IsGUIThread(FALSE)) {
            const int64_t now = QpcNow();
            if (lastKeepAliveQpc_ == 0 || (now - lastKeepAliveQpc_) >= keepAliveTicks_) {
                lastKeepAliveQpc_ = now;
                const DWORD savedErr = GetLastError();
                MSG dummy{};
                PeekMessageW(&dummy, nullptr, 0, 0, PM_NOREMOVE | PM_NOYIELD | PM_QS_INPUT);
                SetLastError(savedErr);
            }
        }
    }

    void MaybeDisplayPaceFlushLocked(bool allowDisplayPace) noexcept {
        if (!allowDisplayPace) return;
        if (dirtySlots_.load(std::memory_order_acquire) == 0 &&
            pendingAsyncDabs_.load(std::memory_order_acquire) == 0) {
            return;
        }
        const int64_t now = QpcNow();
        const bool gpuCompActive = !mockMode_ &&
            gpuCompositeHooked_.load(std::memory_order_relaxed) &&
            gpuCompositeReady_.load(std::memory_order_relaxed) &&
            gpuCompositeEnabled_.load(std::memory_order_relaxed);
        const bool timeDue = !gpuCompActive && ((now - lastFlushQpc_) >= displayPaceTicks_);
        const bool pressureDue = dirtySlots_.load(std::memory_order_relaxed) >= dirtyPressureSlots_;
        if (timeDue || pressureDue) {
            WorkerRequest paceReq{};
            paceReq.op = WorkerOp::FlushAllKeepResident;
            if (ExecOnWorkerLocked(paceReq)) {
                RecordFlushQpc(now);
                displayPaceFlushes_.fetch_add(1, std::memory_order_relaxed);
                if (pressureDue) pressureFlushes_.fetch_add(1, std::memory_order_relaxed);
            }
        }
    }

    // Submit currently staged Mode A dab rows to GPU worker, optionally running first-dab
    // 0-LSB scalar verification or display-pace batched flush.
    bool CommitStagedDabLocked(bool allowDisplayPace) noexcept {
        if (dabRows_.empty()) return true;
        // Vivid/Deep live under Color Mixing -> 基色混合 (0x0438, underlying 2=叠色/WetM2) and run on WetMix
        // (WetM2/WetM3/WetM1). 8-bit Solid rows (Color Mixing OFF) stay 100% native 0-LSB.
        dabColorMixRowFlags_ = 0u;
        dabColorMixRowFgColorBgr_ = 0u;
        dabColorMixRowGainQ15_ = 32768u;
        dabColorMixRowPad_ = 0u;
        dabColorMixTipUpdate_ = false;
        dabColorMixTipJob_ = {};
        const bool needFirstVerify = !firstDabVerified_.load(std::memory_order_acquire);

        // Extract tight 1-bit mask slice if selection/clipping mask is active on this dab.
        dabMaskParams_ = {};
        dabMaskWords_.clear();
        dabMaskId_ = 0;
        if (dabHasMask_ && dabContext_) {
            int32_t minX = INT32_MAX, minY = INT32_MAX, maxX = INT32_MIN, maxY = INT32_MIN;
            for (const auto& sub : dabRows_) {
                const int32_t x0 = sub.row.location[0];
                const int32_t x1 = x0 + int32_t(sub.row.geometry[1]);
                const int32_t y0 = sub.row.location[1];
                if (x0 < minX) minX = x0;
                if (x1 > maxX) maxX = x1;
                if (y0 < minY) minY = y0;
                if (y0 + 1 > maxY) maxY = y0 + 1;
            }
            if (minX < maxX && minY < maxY) {
                if (!ReadMaskSlice(dabContext_, minX, minY, maxX, maxY,
                                   dabMaskParams_, dabMaskWords_, dabMaskId_)) {
                    ReleaseDabStagedLocked(true);
                    return false;
                }
            }
        }

        // First-dab bit-exact verification: capture pre-dab RAM pixels (up to 64K px)
        // BEFORE submitting to VRAM, flush after submit, and verify 0-LSB equality!
        struct VerifyRow {
            size_t subIdx;
            size_t offset;
            size_t count;
        };
        std::vector<VerifyRow> verifyRows;
        std::vector<BrushGpuCompute::Pixel> verifyBefore;
        if (needFirstVerify) {
            try {
                // Flush any prior dirty tiles (normally 0 on first dab) so RAM is exact pre-dab state.
                if (dirtySlots_.load(std::memory_order_acquire) > 0) {
                    WorkerRequest preFlush{};
                    preFlush.op = WorkerOp::FlushAllKeepResident;
                    if (!ExecOnWorkerLocked(preFlush)) return false;
                }
                size_t totalPx = 0;
                for (size_t i = 0; i < dabRows_.size() && totalPx < 65536; ++i) {
                    const auto& sub = dabRows_[i];
                    const size_t n = sub.row.geometry[1];
                    if (totalPx + n > 65536) break;
                    verifyRows.push_back({i, verifyBefore.size(), n});
                    const auto* aRow = reinterpret_cast<const uint16_t*>(
                        sub.host.alphaData + size_t(sub.localY) * size_t(sub.host.alphaPitch)) + sub.localX;
                    const auto* cRow = reinterpret_cast<const uint32_t*>(
                        sub.host.colorData + size_t(sub.localY) * size_t(sub.host.colorPitch)) + sub.localX;
                    for (size_t x = 0; x < n; ++x) {
                        verifyBefore.push_back({aRow[x], cRow[x]});
                    }
                    totalPx += n;
                }
            } catch (...) {
                TripFault(10u);
                return false;
            }
        }

        for (const auto& sub : dabRows_) {
            RecordVramStrokeTileLocked(sub.key, sub.host.alphaBlock);
        }

        bool submitted = false;
        const auto& tipPixelsRef = ActiveDabTipPixels();
        const uint32_t paperW = (dabPaperW_ > 0 && dabPaperH_ > 0) ? static_cast<uint32_t>(dabPaperW_) : 1u;
        const uint32_t paperH = (dabPaperW_ > 0 && dabPaperH_ > 0) ? static_cast<uint32_t>(dabPaperH_) : 1u;
        if (!dabSourceReady_ || dabSourceW_ <= 0 || dabSourceH_ <= 0 || !dabTipHash_ || !dabPaperHash_ ||
            tipPixelsRef.size() != size_t(dabSourceW_) * size_t(dabSourceH_) ||
            dabPaperPixels_.size() != size_t(paperW) * size_t(paperH)) {
            ReleaseDabStagedLocked(true);
            return false;
        }
        if (needFirstVerify) {
            WorkerRequest req{};
            req.op = WorkerOp::SubmitDab;
            req.tipId = dabTipHash_;
            req.tipW = static_cast<uint32_t>(dabSourceW_);
            req.tipH = static_cast<uint32_t>(dabSourceH_);
            req.tipPixels = &tipPixelsRef;
            req.paperId = dabPaperHash_;
            req.paperW = paperW;
            req.paperH = paperH;
            req.paperPixels = &dabPaperPixels_;
            req.maskId = dabMaskId_;
            req.maskWords = dabMaskParams_.enabled ? &dabMaskWords_ : nullptr;
            req.maskParams = dabMaskParams_;
            req.dabRows = &dabRows_;
            req.colorMixRowFlags = dabColorMixRowFlags_;
            req.colorMixRowFgColorBgr = dabColorMixRowFgColorBgr_;
            req.colorMixRowGainQ15 = dabColorMixRowGainQ15_;
            req.colorMixRowPad = dabColorMixRowPad_;
            submitted = ExecOnWorkerLocked(req);
            if (submitted) {
                MirrorGpuTipResident(dabTipHash_, tipPixelsRef.size());
                MirrorGpuPaperResident(dabPaperHash_, req.paperW, req.paperH);
            }
        } else {
            submitted = EnqueueAsyncDabLocked(/*isDab2D=*/false);
        }
        // Once SubmitDab is queued/executed on the worker, tiles are tracked by VramTilePool/FIFO.
        // Release dabStagedBlocks_ BEFORE any subsequent flush so flushed tiles can be unpinned!
        ReleaseDabStagedLocked(!submitted);
        if (!submitted) return false;
        if (dabContext_) activeVramCtx_.store(reinterpret_cast<uintptr_t>(dabContext_), std::memory_order_release);

        dabsSubmitted_.fetch_add(1, std::memory_order_relaxed);
        RecordFormatCounters(dabTipFormat_, dabNonHq_, dabHasMask_);
        BrushLabTelemetry::NotifyActivity();

        if (needFirstVerify) {
            WorkerRequest flushReq{};
            flushReq.op = WorkerOp::FlushAllKeepResident;
            if (!ExecOnWorkerLocked(flushReq)) return false;
            RecordFlushQpc();

            const auto& tipRef = ActiveDabTipPixels();
            bool allExact = true;
            for (const auto& vr : verifyRows) {
                const auto& sub = dabRows_[vr.subIdx];
                auto* aRow = reinterpret_cast<uint16_t*>(
                    sub.host.alphaData + size_t(sub.localY) * size_t(sub.host.alphaPitch)) + sub.localX;
                auto* cRow = reinterpret_cast<uint32_t*>(
                    sub.host.colorData + size_t(sub.localY) * size_t(sub.host.colorPitch)) + sub.localX;
                for (size_t x = 0; x < vr.count; ++x) {
                    const auto expected = ComputeExtendedPixel(
                        tipRef, dabPaperPixels_, dabMaskParams_, dabMaskWords_,
                        sub.row, x, verifyBefore[vr.offset + x]);
                    if (aRow[x] != expected.alpha || cRow[x] != expected.rgb) {
                        allExact = false;
                        // Repair pixel immediately so user canvas is never corrupted!
                        aRow[x] = static_cast<uint16_t>(expected.alpha);
                        cRow[x] = expected.rgb;
                    }
                }
            }
            if (!allExact) {
                WorkerRequest evictAll{};
                evictAll.op = WorkerOp::FlushAllAndEvict;
                ExecOnWorkerLocked(evictAll);
                TripFault(11u);
                return false;
            }
            firstDabVerified_.store(true, std::memory_order_release);
            return true;
        }

        MaybeDisplayPaceFlushLocked(allowDisplayPace);
        return true;
    }

    // Submit Mode B direct-2D per-tile dab batch to GPU worker (with 0-LSB first-dab verify).
    bool CommitDab2DLocked(bool isQuad, uint64_t totalDabPixels) noexcept {
        if (dab2DTiles_.empty()) return true;
        const bool isColorMixDab = (dab2DTiles_[0].desc.colorMixFlags & 3u) != 0u;
        const bool needFirstVerify = !isColorMixDab && !firstDabVerified_.load(std::memory_order_acquire);

        struct VerifyTile2D {
            size_t tileIdx;
            size_t offset;
            uint32_t verifyRows;
        };
        std::vector<VerifyTile2D> verifyTiles;
        std::vector<BrushGpuCompute::Pixel> verifyBefore;
        if (needFirstVerify) {
            try {
                if (dirtySlots_.load(std::memory_order_acquire) > 0 ||
                    pendingAsyncDabs_.load(std::memory_order_acquire) > 0) {
                    WorkerRequest preFlush{};
                    preFlush.op = WorkerOp::FlushAllKeepResident;
                    if (!ExecOnWorkerLocked(preFlush)) return false;
                }
                size_t totalPx = 0;
                for (size_t ti = 0; ti < dab2DTiles_.size() && totalPx < 65536; ++ti) {
                    const auto& t = dab2DTiles_[ti];
                    const uint32_t w = t.desc.width;
                    if (!w || !t.desc.height) continue;
                    const uint32_t maxRows = static_cast<uint32_t>((65536 - totalPx) / w);
                    const uint32_t rowsToCheck = (std::min)(t.desc.height, maxRows);
                    if (!rowsToCheck) break;
                    verifyTiles.push_back({ti, verifyBefore.size(), rowsToCheck});
                    const int32_t locX0 = t.desc.clipX - t.key.tileL;
                    const int32_t locY0 = t.desc.clipY - t.key.tileT;
                    for (uint32_t dy = 0; dy < rowsToCheck; ++dy) {
                        const auto* aRow = reinterpret_cast<const uint16_t*>(
                            t.host.alphaData + size_t(locY0 + int32_t(dy)) * size_t(t.host.alphaPitch)) + locX0;
                        const auto* cRow = reinterpret_cast<const uint32_t*>(
                            t.host.colorData + size_t(locY0 + int32_t(dy)) * size_t(t.host.colorPitch)) + locX0;
                        for (uint32_t dx = 0; dx < w; ++dx) {
                            verifyBefore.push_back({aRow[dx], cRow[dx]});
                        }
                    }
                    totalPx += size_t(rowsToCheck) * size_t(w);
                }
            } catch (...) {
                TripFault(10u);
                return false;
            }
        }

        for (const auto& t : dab2DTiles_) {
            RecordVramStrokeTileLocked(t.key, t.host.alphaBlock);
        }

        bool submitted = false;
        if (needFirstVerify) {
            const auto& tipPixelsRef = ActiveDabTipPixels();
            WorkerRequest req{};
            req.op = WorkerOp::SubmitDab2D;
            req.tipId = dabTipHash_;
            req.tipW = static_cast<uint32_t>(dabSourceW_);
            req.tipH = static_cast<uint32_t>(dabSourceH_);
            req.tipPixels = &tipPixelsRef;
            req.paperId = dabPaperHash_;
            req.paperW = (dabPaperW_ > 0 && dabPaperH_ > 0) ? static_cast<uint32_t>(dabPaperW_) : 1u;
            req.paperH = (dabPaperW_ > 0 && dabPaperH_ > 0) ? static_cast<uint32_t>(dabPaperH_) : 1u;
            req.paperPixels = &dabPaperPixels_;
            req.maskId = dabMaskId_;
            req.maskWords = dabMaskParams_.enabled ? &dabMaskWords_ : nullptr;
            req.maskParams = dabMaskParams_;
            req.dab2DTiles = &dab2DTiles_;
            submitted = ExecOnWorkerLocked(req);
            if (submitted) {
                MirrorGpuTipResident(dabTipHash_, tipPixelsRef.size());
                MirrorGpuPaperResident(dabPaperHash_, req.paperW, req.paperH);
            }
        } else {
            submitted = EnqueueAsyncDabLocked(/*isDab2D=*/true);
        }
        ReleaseDabStagedLocked(!submitted);
        if (!submitted) return false;
        if (dabContext_) activeVramCtx_.store(reinterpret_cast<uintptr_t>(dabContext_), std::memory_order_release);

        dabsSubmitted_.fetch_add(1, std::memory_order_relaxed);
        dabs2DSubmitted_.fetch_add(1, std::memory_order_relaxed);
        if (isQuad) dabs2DQuadSubmitted_.fetch_add(1, std::memory_order_relaxed);
        pixelsAccepted_.fetch_add(totalDabPixels, std::memory_order_relaxed);
        RecordFormatCounters(dabTipFormat_, dabNonHq_, dabHasMask_);
        BrushLabTelemetry::NotifyActivity();

        if (needFirstVerify) {
            WorkerRequest flushReq{};
            flushReq.op = WorkerOp::FlushAllKeepResident;
            if (!ExecOnWorkerLocked(flushReq)) return false;
            RecordFlushQpc();

            const auto& tipRef = ActiveDabTipPixels();
            auto mulHiU32 = [](uint32_t a, uint32_t b) noexcept -> uint32_t {
                return static_cast<uint32_t>((uint64_t(a) * uint64_t(b)) >> 32);
            };
            bool allExact = true;
            for (const auto& vt : verifyTiles) {
                const auto& t = dab2DTiles_[vt.tileIdx];
                const auto& d = t.desc;
                const int32_t locX0 = d.clipX - t.key.tileL;
                const int32_t locY0 = d.clipY - t.key.tileT;
                size_t cursor = vt.offset;
                for (uint32_t dy = 0; dy < vt.verifyRows; ++dy) {
                    BrushGpuCompute::Row row{};
                    row.geometry[1] = d.width;
                    row.geometry[2] = d.tipW;
                    row.geometry[3] = d.tipH;
                    row.flags[0] = d.clampX;
                    row.flags[1] = d.clampY;
                    row.flags[2] = (d.tipMode & 3u) | (d.nonHq ? 0x10u : 0u);
                    row.flags[3] = d.maskEnabled;
                    row.origin[0] = static_cast<int32_t>(uint32_t(d.origin0X) + uint32_t(d.rowStepX0) * dy + mulHiU32(d.rowStepFracX0, dy));
                    row.origin[1] = static_cast<int32_t>(uint32_t(d.origin0Y) + uint32_t(d.rowStepY0) * dy + mulHiU32(d.rowStepFracY0, dy));
                    row.origin[2] = static_cast<int32_t>(uint32_t(d.origin2X) + uint32_t(d.rowStepX2) * dy + mulHiU32(d.rowStepFracX2, dy));
                    row.origin[3] = static_cast<int32_t>(uint32_t(d.origin2Y) + uint32_t(d.rowStepY2) * dy + mulHiU32(d.rowStepFracY2, dy));
                    row.step[0] = d.stepX0; row.step[1] = d.stepY0;
                    row.step[2] = d.stepX2; row.step[3] = d.stepY2;
                    row.ink[0] = d.inkDensity; row.ink[1] = d.targetAlpha;
                    row.ink[2] = d.maxMode; row.ink[3] = d.textured;
                    row.colors[0] = d.color0; row.colors[1] = d.color1;
                    row.colors[2] = d.paperStrength; row.colors[3] = d.paperInvert;
                    row.paper[0] = d.paperW; row.paper[1] = d.paperH;
                    row.paper[2] = d.paperOffX; row.paper[3] = d.paperOffY;
                    row.affine[0] = d.affineDuLo; row.affine[1] = d.affineDuHi;
                    row.affine[2] = d.affineDvLo; row.affine[3] = d.affineDvHi;
                    row.location[0] = d.clipX;
                    row.location[1] = d.clipY + int32_t(dy);

                    auto* aRow = reinterpret_cast<uint16_t*>(
                        t.host.alphaData + size_t(locY0 + int32_t(dy)) * size_t(t.host.alphaPitch)) + locX0;
                    auto* cRow = reinterpret_cast<uint32_t*>(
                        t.host.colorData + size_t(locY0 + int32_t(dy)) * size_t(t.host.colorPitch)) + locX0;
                    for (uint32_t dx = 0; dx < d.width; ++dx) {
                        const auto expected = ComputeExtendedPixel(
                            tipRef, dabPaperPixels_, dabMaskParams_, dabMaskWords_,
                            row, dx, verifyBefore[cursor++], &d);
                        if (aRow[dx] != expected.alpha || cRow[dx] != expected.rgb) {
                            allExact = false;
                            aRow[dx] = static_cast<uint16_t>(expected.alpha);
                            cRow[dx] = expected.rgb;
                        }
                    }
                }
            }
            if (!allExact) {
                WorkerRequest evictAll{};
                evictAll.op = WorkerOp::FlushAllAndEvict;
                ExecOnWorkerLocked(evictAll);
                TripFault(12u);
                return false;
            }
            firstDabVerified_.store(true, std::memory_order_release);
            return true;
        }

        MaybeDisplayPaceFlushLocked(true);
        return true;
    }

    // Flush staged dab rows + flush & evict the refused tile (or all dirty if unknown)
    // before returning false to Phase 1 / CSP CPU fallback.
    // MUST only be called by the current dabStageOwnerTid_ thread!
    void HandleMidDabRefusal(uintptr_t blockA, uintptr_t blockB) noexcept {
        rowsRefused_.fetch_add(1, std::memory_order_relaxed);
        gInVramDabEligible = false;
        const DWORD tid = GetCurrentThreadId();
        if (dabRows_.empty() && activeSlots_.load(std::memory_order_acquire) == 0 &&
            pendingAsyncDabs_.load(std::memory_order_acquire) == 0 &&
            pinnedCount_.load(std::memory_order_acquire) == 0) {
            ResetDabState();
            ReleaseDabStageOwner(tid);
            return;
        }
        std::lock_guard<std::mutex> hl(hostMutex_);
        if (!dabRows_.empty()) {
            CommitStagedDabLocked(false);
            dabRows_.clear();
        } else {
            ReleaseDabStagedLocked(true);
        }
        ResetDabState();
        if (activeSlots_.load(std::memory_order_acquire) > 0 ||
            pendingAsyncDabs_.load(std::memory_order_acquire) > 0) {
            WorkerRequest req{};
            if (blockA || blockB) {
                req.op = WorkerOp::BarrierForeignWrite;
                req.blockA = blockA;
                req.blockB = blockB;
            } else {
                req.op = WorkerOp::FlushAllAndEvict;
            }
            ExecOnWorkerLocked(req);
            if (blockA) UnpinSingleBlockLocked(blockA, true);
            if (blockB && blockB != blockA) UnpinSingleBlockLocked(blockB, true);
            midDabFallbackFlushes_.fetch_add(1, std::memory_order_relaxed);
        } else {
            if (blockA) UnpinSingleBlockLocked(blockA, true);
            if (blockB && blockB != blockA) UnpinSingleBlockLocked(blockB, true);
        }
        ReleaseDabStageOwner(tid);
    }

    // Main-thread dab row entry (Mode A).
    bool TryRowImpl(void* c, int32_t first, int32_t last, int32_t y, CspModRowSampleFn native) noexcept {
        if (!ActiveFast() || !c || !native) return false;
        const DWORD tid = GetCurrentThreadId();
        if (!TryAcquireDabStageOwner(tid)) {
            // Concurrent CSP parallel worker thread: NEVER mutate the active owner's
            // dabRows_/dabSource* state! Drop eligibility and flush target output tiles
            // safely if VRAM currently holds them so CPU fallback writes coherent RAM.
            gInVramDabEligible = false;
            rowsRefused_.fetch_add(1, std::memory_order_relaxed);
            if (activeSlots_.load(std::memory_order_acquire) > 0 ||
                pendingAsyncDabs_.load(std::memory_order_acquire) > 0) {
                uintptr_t blkA = 0, blkB = 0;
                HostOutputTile a{}, g{};
                if (a.Read(Load<void*>(c, 0x148), false, first, last, y)) blkA = a.pagedBlock;
                if (g.Read(Load<void*>(c, 0x150), true, first, last, y)) blkB = g.pagedBlock;
                std::lock_guard<std::mutex> hl(hostMutex_);
                if (activeSlots_.load(std::memory_order_acquire) > 0 ||
                    pendingAsyncDabs_.load(std::memory_order_acquire) > 0) {
                    WorkerRequest req{};
                    if (blkA || blkB) {
                        req.op = WorkerOp::BarrierForeignWrite;
                        req.blockA = blkA;
                        req.blockB = blkB;
                    } else {
                        req.op = WorkerOp::FlushAllAndEvict;
                    }
                    ExecOnWorkerLocked(req);
                    if (blkA) UnpinSingleBlockLocked(blkA, false);
                    if (blkB && blkB != blkA) UnpinSingleBlockLocked(blkB, false);
                    midDabFallbackFlushes_.fetch_add(1, std::memory_order_relaxed);
                }
            }
            return false;
        }
        uintptr_t resolvedBlockA = 0;
        uintptr_t resolvedBlockB = 0;
        BrushFormatInfo fmt{};
        try {
            const int64_t n = int64_t(last) - first + 1;
            const int32_t tipW = CtxLoad<int32_t>(c, 0x1fc);
            const int32_t tipH = CtxLoad<int32_t>(c, 0x200);
            if (!ReadBrushFormat(c, fmt) || n <= 0 || n > 4096 || tipW <= 0 || tipH <= 0) {
                HandleMidDabRefusal(0, 0);
                return false;
            }

            const bool textured = CtxLoad<int32_t>(c, 0x1e8) != 0;
            const void* t = textured ? Load<void*>(c, 0x38) : nullptr;
            if (textured && !BrushLabR67Row::Texture::AcceptsRow(t, first, last)) {
                HandleMidDabRefusal(0, 0);
                return false;
            }

            HostOutputTile a{}, g{};
            if (!a.Read(Load<void*>(c, 0x148), false, first, last, y) ||
                !g.Read(Load<void*>(c, 0x150), true, first, last, y)) {
                HandleMidDabRefusal(a.pagedBlock, g.pagedBlock);
                return false;
            }
            resolvedBlockA = a.pagedBlock;
            resolvedBlockB = g.pagedBlock;

            // Require identical tile rect on alpha & color planes and unique CoW ownership (_Uses == 1).
            if (a.l != g.l || a.t != g.t || a.r != g.r || a.b != g.b ||
                a.sharedUses != 1 || g.sharedUses != 1) {
                HandleMidDabRefusal(resolvedBlockA, resolvedBlockB);
                return false;
            }

            // If context changed unexpectedly mid-dab, flush previous dab first.
            if (dabContext_ && dabContext_ != c) {
                std::lock_guard<std::mutex> hl(hostMutex_);
                CommitStagedDabLocked(false);
                ResetDabState();
            }
            dabContext_ = c;

            if (!dabSourceReady_) {
                if (!InitDabSource(c, t, a, g, fmt.tipMode)) {
                    HandleMidDabRefusal(resolvedBlockA, resolvedBlockB);
                    return false;
                }
                dabNonHq_ = fmt.nonHq;
                dabHasMask_ = fmt.hasMask;
            } else {
                const bool curIsFlat = (CtxLoad<int32_t>(c, 0x90) != 0);
                bool srcChanged = (curIsFlat != dabSourceIsFlat_) ||
                                  (CtxLoad<int32_t>(c, 0x1fc) != dabSourceW_) ||
                                  (CtxLoad<int32_t>(c, 0x200) != dabSourceH_) ||
                                  (dabTipFormat_ != fmt.tipMode) ||
                                  (dabNonHq_ != fmt.nonHq) ||
                                  (dabHasMask_ != fmt.hasMask);
                if (!srcChanged) {
                    if (curIsFlat) {
                        srcChanged = (reinterpret_cast<const uint8_t*>(SafeLoadPtr(c, CtxOff(0x238))) != dabFlatPtr_) ||
                                     (SafeLoadI32(c, CtxOff(0x240)) != dabFlatPitch_) ||
                                     (SafeLoadI32(c, CtxOff(0x244)) != dabFlatStep_);
                    } else {
                        srcChanged = (Load<void*>(c, 0xb8) != dabSourceReader_) ||
                                     (!dabSourceReader_ || Load<void*>(dabSourceReader_, 8) != dabSourceImage_);
                    }
                }
                if (srcChanged) {
                    HandleMidDabRefusal(resolvedBlockA, resolvedBlockB);
                    return false;
                }
                if (TipAliasesOutput(a.span, g.span)) {
                    HandleMidDabRefusal(resolvedBlockA, resolvedBlockB);
                    return false;
                }
                if ((textured && (dabPaperData_ != Load<void*>(t, 0x40) ||
                                  dabPaperW_ != Load<int32_t>(t, 0x70) ||
                                  dabPaperH_ != Load<int32_t>(t, 0x74) ||
                                  dabPaperPitch_ != Load<int32_t>(t, 0x78))) ||
                    (!textured && dabPaperData_ != nullptr)) {
                    HandleMidDabRefusal(resolvedBlockA, resolvedBlockB);
                    return false;
                }
                if (dabPaperData_) {
                    const auto paperSpan = Span(dabPaperData_, size_t(dabPaperH_) * size_t(dabPaperPitch_));
                    if (Overlap(a.span, paperSpan) || Overlap(g.span, paperSpan)) {
                        HandleMidDabRefusal(resolvedBlockA, resolvedBlockB);
                        return false;
                    }
                }
            }

            // Pin-while-dirty: acquire 1 extra RawBuf read-pin on first touch of each PagedBlock.
            // Fast dab-local check avoids locking hostMutex_ on every row of the same tile!
            const bool needPinA = std::find(dabLocalPinned_.begin(), dabLocalPinned_.end(), a.pagedBlock) == dabLocalPinned_.end();
            const bool needPinG = (g.pagedBlock != a.pagedBlock) &&
                (std::find(dabLocalPinned_.begin(), dabLocalPinned_.end(), g.pagedBlock) == dabLocalPinned_.end());
            if (needPinA || needPinG) {
                std::lock_guard<std::mutex> hl(hostMutex_);
                auto ensurePinned = [&](void* bh, uintptr_t block, const void* expectedRaw) -> bool {
                    if (pinnedBlocks_.find(block) == pinnedBlocks_.end()) {
                        void* ptr = CallPinForReadInternal(bh);
                        if (!ptr || ptr != expectedRaw) {
                            if (ptr) CallUnpinInternal(block);
                            return false;
                        }
                        pinnedBlocks_.insert(block);
                        UpdatePinnedCountLocked();
                    }
                    dabStagedBlocks_.insert(block);
                    return true;
                };
                if (needPinA) {
                    if (!ensurePinned(a.blockHandle, a.pagedBlock, a.data)) throw 1;
                    dabLocalPinned_.push_back(a.pagedBlock);
                }
                if (needPinG) {
                    if (!ensurePinned(g.blockHandle, g.pagedBlock, g.data)) throw 2;
                    dabLocalPinned_.push_back(g.pagedBlock);
                }
            }

            BrushGpuCompute::Row row{};
            row.geometry[1] = static_cast<uint32_t>(n);
            row.geometry[2] = static_cast<uint32_t>(dabSourceW_);
            row.geometry[3] = static_cast<uint32_t>(dabSourceH_);
            row.flags[0] = CtxLoad<int32_t>(c, 0x230) != 0 ? 1u : 0u;
            row.flags[1] = CtxLoad<int32_t>(c, 0x234) != 0 ? 1u : 0u;
            row.flags[2] = (fmt.tipMode & 3u) | (fmt.nonHq ? 0x10u : 0u);
            row.flags[3] = fmt.hasMask ? 1u : 0u;
            for (unsigned i = 0; i < 4; ++i) {
                const size_t base = (i < 2 ? 0x20cu : 0x21cu) + (i & 1u) * 4u;
                row.origin[i] = CtxLoad<int32_t>(c, base);
                row.step[i] = CtxLoad<int32_t>(c, base + 8);
            }
            row.ink[0] = CtxLoad<uint32_t>(c, 0x1e4);
            row.ink[1] = CtxLoad<uint32_t>(c, 0x1e0);
            row.ink[2] = CtxLoad<int32_t>(c, 0x1dc) != 0 ? 1u : 0u;
            row.ink[3] = textured ? 1u : 0u;
            for (unsigned i = 0; i < 2; ++i) {
                row.colors[i] = BrushLabR67Row::PackColor(
                    CtxLoad<uint32_t>(c, 0x24c + 16 * i),
                    CtxLoad<uint32_t>(c, 0x250 + 16 * i),
                    CtxLoad<uint32_t>(c, 0x254 + 16 * i));
            }
            row.colors[2] = textured ? Load<uint32_t>(t, 0x4c) : 0u;
            row.colors[3] = (textured && Load<int32_t>(t, 0x54) == 0) ? 1u : 0u;
            row.paper[0] = dabPaperW_;
            row.paper[1] = dabPaperH_;
            if (textured) {
                row.paper[2] = Load<int32_t>(t, 0x68);
                row.paper[3] = Load<int32_t>(t, 0x6c);
                const uint64_t du = Load<uint64_t>(t, 0x60);
                const uint64_t dv = Load<uint64_t>(t, 0x58);
                row.affine[0] = static_cast<uint32_t>(du);
                row.affine[1] = static_cast<uint32_t>(du >> 32);
                row.affine[2] = static_cast<uint32_t>(dv);
                row.affine[3] = static_cast<uint32_t>(dv >> 32);
            }
            row.location[0] = first;
            row.location[1] = y;

            BrushLabVram::TileRowSubmission sub{};
            sub.key = {
                reinterpret_cast<uintptr_t>(a.image),
                reinterpret_cast<uintptr_t>(g.image),
                a.l, a.t,
                static_cast<uint32_t>(a.r - a.l),
                static_cast<uint32_t>(a.b - a.t)
            };
            sub.host.alphaData = const_cast<uint8_t*>(static_cast<const uint8_t*>(a.data));
            sub.host.alphaPitch = a.pitch;
            sub.host.colorData = const_cast<uint8_t*>(static_cast<const uint8_t*>(g.data)) + g.plane;
            sub.host.colorPitch = g.pitch;
            sub.host.alphaBlock = a.pagedBlock;
            sub.host.colorBlock = g.pagedBlock;
            sub.row = row;
            sub.localX = first - a.l;
            sub.localY = y - a.t;

            dabRows_.push_back(sub);
            rowsAccepted_.fetch_add(1, std::memory_order_relaxed);
            pixelsAccepted_.fetch_add(static_cast<uint64_t>(n), std::memory_order_relaxed);
        } catch (...) {
            HandleMidDabRefusal(resolvedBlockA, resolvedBlockB);
            return false;
        }

        // Row is now owned by VramHostEngine; advance CSP's native sampling state!
        AdvanceLastSample(c, static_cast<uint32_t>(int64_t(last) - first + 1), native, fmt.tipMode, fmt.nonHq);
        return true;
    }

    // Preserve exact CSP per-tile 17.15 fixed-point origins even when Stage 1 sparse tight-bounds
    // shrinks [origCL, origCT) to [cL, cT): advances from unshrunk tile sub-origin using exact
    // mod-2^32 shader stepping (and keeps origSubT on the single partial top tile when 0.32 frac Y != 0).
    template <class DescT, class FillOriginsFn>
    static void FillExactShrunkOrigins(int32_t origCL, int32_t origCT, int32_t tileL, int32_t tileT,
                                       int32_t subL, int32_t& ioSubT, bool nonHq,
                                       DescT& d, FillOriginsFn&& fillTileOrigins) noexcept {
        const int32_t origSubL = (std::max)(origCL, tileL);
        const int32_t origSubT = (std::max)(origCT, tileT);
        const bool hasFracY = (d.rowStepFracX0 | d.rowStepFracY0 | d.rowStepFracX2 | d.rowStepFracY2) != 0u;
        if (hasFracY && ioSubT > origSubT) {
            ioSubT = origSubT;
        }
        fillTileOrigins(origSubL, origSubT, d);
        const uint32_t dx = (subL > origSubL) ? static_cast<uint32_t>(subL - origSubL) : 0u;
        const uint32_t dy = (ioSubT > origSubT) ? static_cast<uint32_t>(ioSubT - origSubT) : 0u;
        if (dx != 0u || dy != 0u) {
            const uint32_t xMul = nonHq ? 1u : 2u;
            d.origin0X = static_cast<int32_t>(uint32_t(d.origin0X) + uint32_t(d.stepX0) * (xMul * dx) + uint32_t(d.rowStepX0) * dy);
            d.origin0Y = static_cast<int32_t>(uint32_t(d.origin0Y) + uint32_t(d.stepY0) * (xMul * dx) + uint32_t(d.rowStepY0) * dy);
            d.origin2X = static_cast<int32_t>(uint32_t(d.origin2X) + uint32_t(d.stepX2) * (xMul * dx) + uint32_t(d.rowStepX2) * dy);
            d.origin2Y = static_cast<int32_t>(uint32_t(d.origin2Y) + uint32_t(d.stepY2) * (xMul * dx) + uint32_t(d.rowStepY2) * dy);
        }
    }

    // Shared Mode B (Direct-2D Whole-Dab) tile discovery, pin-while-dirty, dirty-rect union & GPU commit.
    // Bypasses ALL per-row HookRow / FillRow / AdvanceLastSample overhead AND accelerates Pure-Alpha,
    // Gray+Alpha, Full RGBA, Non-HQ 1x1, and 1-bit selection/clipping masks!
    // Phase 17B: Read canonical CSP/UDM power-of-two tile grid dimensions from Image+0xc8/+0xcc
    // so touching a cropped right/bottom edge tile (e.g. 128px on 1920x1080) first never poisons
    // strokeDirTileW_/H_ and causes thousands of false interior directory misses.
    static void InitCanonicalTileGridDim(const void* image, int32_t& outW, int32_t& outH) noexcept {
        outW = 0;
        outH = 0;
        if (!image) return;
        const int32_t shX = SafeLoadI32(image, 0xc8);
        const int32_t shY = SafeLoadI32(image, 0xcc);
        if (shX >= 5 && shX <= 8 && shY >= 5 && shY <= 8) {
            outW = 1 << shX;
            outH = 1 << shY;
        }
    }

    template <class FillOriginsFn>
    bool ExecuteDab2D(void* ctx, const BrushFormatInfo& fmt, bool isQuad,
                      int32_t origCL, int32_t origCT,
                      int32_t cL, int32_t cT, int32_t cR, int32_t cB,
                      int32_t tipW, int32_t tipH,
                      const BrushLabVram::Dab2DDesc& baseDesc,
                      FillOriginsFn&& fillTileOrigins) noexcept {
        DabStageLeaseGuard stageLease(*this);
        if (!stageLease.owned || !dabRows_.empty() || !calls_.readerApi.seek) return false;
        void* alphaReader = Load<void*>(ctx, 0x148);
        void* colorReader = Load<void*>(ctx, 0x150);
        if (!alphaReader || !colorReader) return false;

        const bool textured = CtxLoad<int32_t>(ctx, 0x1e8) != 0;
        const void* tex = textured ? Load<void*>(ctx, 0x38) : nullptr;
        if (textured && !AcceptsGpuPaperTexture(tex, cL, cR - 1)) return false;

        void* alphaImg = reinterpret_cast<void*>(SafeLoadPtr(alphaReader, 8));
        void* colorImg = reinterpret_cast<void*>(SafeLoadPtr(colorReader, 8));
        if (!alphaImg || !colorImg ||
            SafeLoadI32(alphaReader, 0x10) != 1 || SafeLoadI32(alphaReader, 0x14) != 1 ||
            SafeLoadI32(colorReader, 0x10) != 1 || SafeLoadI32(colorReader, 0x14) != 1) {
            return false;
        }
        const uintptr_t alphaTrBegin = SafeLoadPtr(alphaImg, 0x100);
        const uintptr_t colorTrBegin = SafeLoadPtr(colorImg, 0x100);
        if (!alphaTrBegin || !colorTrBegin) return false;

        // Protect gInVramDabEligible across ReaderSeek so B4 PinForWrite takes the fast path on _Uses==1
        // and flushes+evicts cleanly on _Uses>1 CoW clones!
        struct EligibleGuard {
            bool prev;
            EligibleGuard() noexcept : prev(gInVramDabEligible) { gInVramDabEligible = true; }
            ~EligibleGuard() noexcept { gInVramDabEligible = prev; }
        } eligibleGuard;

        std::vector<uintptr_t> newlyPinned;
        auto rollbackOnRefuse = [&]() noexcept {
            if (!newlyPinned.empty() || !dabLocalPinned_.empty()) {
                std::lock_guard<std::mutex> hl(hostMutex_);
                for (uintptr_t blk : newlyPinned) {
                    UnpinSingleBlockLocked(blk, true);
                }
                dabStagedBlocks_.clear();
            }
            newlyPinned.clear();
            ResetDabState();
        };

        auto isPow2TileDim = [](int32_t v) noexcept -> bool {
            return v >= 16 && v <= 256 && (v & (v - 1)) == 0;
        };
        auto packTileKey = [](int32_t tileL, int32_t tileT) noexcept -> uint64_t {
            return (uint64_t(static_cast<uint32_t>(tileL)) << 32) | uint64_t(static_cast<uint32_t>(tileT));
        };

        std::vector<std::pair<uint64_t, StrokeTileDirEntry>> pendingDirInserts;
        std::vector<uint64_t> pendingPinEpochKeys;
        for (int attempt = 0; attempt < 2; ++attempt) {
            newlyPinned.clear();
            pendingDirInserts.clear();
            pendingPinEpochKeys.clear();
            const uint64_t dirEpochStart = strokeDirEpoch_.load(std::memory_order_acquire);
            const uint64_t pinEpochStart = strokePinEpoch_.load(std::memory_order_acquire);
            const bool verifiedBefore = firstDabVerified_.load(std::memory_order_acquire);
            const bool allowDirCache = (attempt == 0) && verifiedBefore;
            if (!allowDirCache ||
                strokeDirCachedEpoch_ != dirEpochStart ||
                strokeDirAlphaImg_ != alphaImg ||
                strokeDirColorImg_ != colorImg ||
                strokeDirAlphaTrBegin_ != alphaTrBegin ||
                strokeDirColorTrBegin_ != colorTrBegin) {
                strokeTileDir_.clear();
                strokeDirCachedEpoch_ = dirEpochStart;
                strokeDirAlphaImg_ = alphaImg;
                strokeDirColorImg_ = colorImg;
                strokeDirAlphaTrBegin_ = alphaTrBegin;
                strokeDirColorTrBegin_ = colorTrBegin;
                InitCanonicalTileGridDim(alphaImg, strokeDirTileW_, strokeDirTileH_);
            }

            bool usedCachedTile = false;
            bool usedFastPinnedTile = false;
            bool repinRaceRetry = false;
            try {
                ResetDabState();
                dabContext_ = ctx;
                dabNonHq_ = fmt.nonHq;
                dabHasMask_ = fmt.hasMask;

                // 1. Pre-extract 1-bit selection/clipping mask slice for exact dab rect [cL, cT, cR, cB).
                if (fmt.hasMask) {
                    if (!ReadMaskSlice(ctx, cL, cT, cR, cB, dabMaskParams_, dabMaskWords_, dabMaskId_)) {
                        rollbackOnRefuse();
                        return false;
                    }
                }

                // 2. Walk every intersected canvas tile once. On consecutive overlapping dabs within
                // the same stroke, Phase 2.2 Stroke Tile Directory Cache skips redundant ReaderSeek
                // and per-tile hostMutex_ pin checks while keeping strict epoch + _Uses==1 coherence.
                // Phase 4B: Pre-seek & post-seek 8x8 sparse tip culling skips pure-transparent corner tiles (0-LSB!).
                TipSparseMeta activeSparse{};
                const bool hasPreSparse = PeekCachedTipSparse(ctx, tipW, tipH, fmt.tipMode, activeSparse);
                uint64_t totalPixels = 0;
                uint32_t tilesVisited = 0;
                uint32_t tilesCulled = 0;
                for (int32_t ty = cT; ty < cB; ) {
                    int32_t bandBottom = cB;
                    for (int32_t tx = cL; tx < cR; ) {
                        // Phase 4B Stage 2 (pre-seek): when grid dimensions and cached sparse metadata
                        // are known, test the conservative aligned tile box BEFORE ReaderSeek / PinForRead!
                        if ((hasPreSparse || dabTipSparse_.valid) && strokeDirTileW_ > 0 && strokeDirTileH_ > 0) {
                            const TipSparseMeta& sp = dabTipSparse_.valid ? dabTipSparse_ : activeSparse;
                            const int32_t alignedL = tx & ~(strokeDirTileW_ - 1);
                            const int32_t alignedT = ty & ~(strokeDirTileH_ - 1);
                            const int32_t predSubR = (std::min)(cR, alignedL + strokeDirTileW_);
                            const int32_t predSubB = (std::min)(cB, alignedT + strokeDirTileH_);
                            if (predSubR > tx && predSubB > ty) {
                                BrushLabVram::Dab2DDesc tmpD = baseDesc;
                                int32_t predSubT = ty;
                                FillExactShrunkOrigins(origCL, origCT, alignedL, alignedT, tx, predSubT, fmt.nonHq, tmpD, fillTileOrigins);
                                if (CanCullSubRectBySparseMeta(sp, tipW, tipH,
                                                               baseDesc.clampX != 0u, baseDesc.clampY != 0u,
                                                               fmt.nonHq, tx, predSubT, predSubR, predSubB, tmpD)) {
                                    bandBottom = (std::min)(bandBottom, predSubB);
                                    ++tilesCulled;
                                    tx = predSubR;
                                    continue;
                                }
                            }
                        }

                        if (++tilesVisited > maxDabTiles_) {
                            dab2DRefusedTileLimit_.fetch_add(1, std::memory_order_relaxed);
                            rollbackOnRefuse();
                            return false;
                        }

                        HostOutputTile a{}, g{};
                        bool dirHit = false;
                        uint64_t dirEntryPinnedEpoch = 0;
                        uint64_t dirEntryKey = 0;
                        if (allowDirCache && strokeDirTileW_ > 0 && strokeDirTileH_ > 0 && !strokeTileDir_.empty()) {
                            const int32_t alignedL = tx & ~(strokeDirTileW_ - 1);
                            const int32_t alignedT = ty & ~(strokeDirTileH_ - 1);
                            const uint64_t k = packTileKey(alignedL, alignedT);
                            auto it = strokeTileDir_.find(k);
                            if (it != strokeTileDir_.end()) {
                                const auto& ent = it->second;
                                if (tx >= ent.a.l && tx < ent.a.r && ty >= ent.a.t && ty < ent.a.b &&
                                    SafeVerifyTilePin(ent.a.blockHandle, ent.a.pagedBlock, ent.a.ctrlBlock,
                                                      ent.g.blockHandle, ent.g.pagedBlock, ent.g.ctrlBlock)) {
                                    a = ent.a;
                                    g = ent.g;
                                    dirHit = true;
                                    dirEntryPinnedEpoch = ent.pinnedEpoch;
                                    dirEntryKey = k;
                                    usedCachedTile = true;
                                    strokeDirHits_.fetch_add(1, std::memory_order_relaxed);
                                } else {
                                    strokeTileDir_.erase(it);
                                }
                            }
                        }

                        if (!dirHit) {
                            strokeDirMisses_.fetch_add(1, std::memory_order_relaxed);
                            if (calls_.readerApi.seek(alphaReader, tx, ty) != 1 ||
                                calls_.readerApi.seek(colorReader, tx, ty) != 1) {
                                rollbackOnRefuse();
                                return false;
                            }
                            if (!a.Read(alphaReader, false, tx, tx, ty) ||
                                !g.Read(colorReader, true, tx, tx, ty)) {
                                rollbackOnRefuse();
                                return false;
                            }
                            if (a.l != g.l || a.t != g.t || a.r != g.r || a.b != g.b ||
                                a.sharedUses != 1 || g.sharedUses != 1) {
                                rollbackOnRefuse();
                                return false;
                            }
                        }

                        const int32_t subR = (std::min)(cR, a.r);
                        const int32_t subB = (std::min)(cB, a.b);
                        if (subR <= tx || subB <= ty) {
                            rollbackOnRefuse();
                            return false;
                        }
                        bandBottom = (std::min)(bandBottom, subB);

                        if (!dabSourceReady_) {
                            if (!InitDabSource(ctx, tex, a, g, fmt.tipMode)) {
                                rollbackOnRefuse();
                                return false;
                            }
                            if (dabSourceW_ != tipW || dabSourceH_ != tipH) {
                                rollbackOnRefuse();
                                return false;
                            }
                        } else {
                            if (TipAliasesOutput(a.span, g.span)) {
                                rollbackOnRefuse();
                                return false;
                            }
                            if (dabPaperData_) {
                                const auto paperSpan = Span(dabPaperData_, size_t(dabPaperH_) * size_t(dabPaperPitch_));
                                if (Overlap(a.span, paperSpan) || Overlap(g.span, paperSpan)) {
                                    rollbackOnRefuse();
                                    return false;
                                }
                            }
                        }

                        if (dabSourceReady_ && dabTipSparse_.valid) {
                            BrushLabVram::Dab2DDesc tmpD = baseDesc;
                            int32_t chkSubT = ty;
                            FillExactShrunkOrigins(origCL, origCT, a.l, a.t, tx, chkSubT, fmt.nonHq, tmpD, fillTileOrigins);
                            if (CanCullSubRectBySparseMeta(dabTipSparse_, tipW, tipH,
                                                           baseDesc.clampX != 0u, baseDesc.clampY != 0u,
                                                           fmt.nonHq, tx, chkSubT, subR, subB, tmpD)) {
                                ++tilesCulled;
                                tx = subR;
                                continue;
                            }
                        }

                        // Pin-while-dirty (Phase 7A-2 Zero-Seek B1 Retention):
                        // - If dirHit && dirEntryPinnedEpoch == pinEpochStart: already pinned (0 seeks, 0 locks!).
                        // - If dirHit && dirEntryPinnedEpoch != pinEpochStart: clean B1 unpinned tiles; re-pin
                        //   directly via cached blockHandle with 0 ReaderSeek calls!
                        const bool needEnsurePin = !dirHit || (dirEntryPinnedEpoch != pinEpochStart);
                        if (needEnsurePin) {
                            const bool needPinA = std::find(dabLocalPinned_.begin(), dabLocalPinned_.end(), a.pagedBlock) == dabLocalPinned_.end();
                            const bool needPinG = (g.pagedBlock != a.pagedBlock) &&
                                (std::find(dabLocalPinned_.begin(), dabLocalPinned_.end(), g.pagedBlock) == dabLocalPinned_.end());
                            if (needPinA || needPinG) {
                                bool pinOk = true;
                                {
                                    std::lock_guard<std::mutex> hl(hostMutex_);
                                    auto ensurePinned = [&](void* bh, uintptr_t block, const void* expectedRaw) -> bool {
                                        if (pinnedBlocks_.find(block) == pinnedBlocks_.end()) {
                                            void* ptr = CallPinForReadInternal(bh);
                                            if (!ptr || ptr != expectedRaw) {
                                                if (ptr) CallUnpinInternal(block);
                                                return false;
                                            }
                                            pinnedBlocks_.insert(block);
                                            newlyPinned.push_back(block);
                                            UpdatePinnedCountLocked();
                                        }
                                        dabStagedBlocks_.insert(block);
                                        return true;
                                    };
                                    if (needPinA) {
                                        if (!ensurePinned(a.blockHandle, a.pagedBlock, a.data)) pinOk = false;
                                        else dabLocalPinned_.push_back(a.pagedBlock);
                                    }
                                    if (pinOk && needPinG) {
                                        if (!ensurePinned(g.blockHandle, g.pagedBlock, g.data)) pinOk = false;
                                        else dabLocalPinned_.push_back(g.pagedBlock);
                                    }
                                    if (!pinOk && dirHit) {
                                        for (uintptr_t blk : newlyPinned) {
                                            UnpinSingleBlockLocked(blk, true);
                                        }
                                        dabStagedBlocks_.clear();
                                        repinRaceRetry = true;
                                    }
                                }
                                if (repinRaceRetry) break;
                                if (!pinOk) {
                                    rollbackOnRefuse();
                                    return false;
                                }
                            }
                            if (dirHit) {
                                pendingPinEpochKeys.push_back(dirEntryKey);
                                strokeDirB1Repins_.fetch_add(1, std::memory_order_relaxed);
                            } else {
                                const int32_t tw = a.r - a.l;
                                const int32_t th = a.b - a.t;
                                if (strokeDirTileW_ == 0 && isPow2TileDim(tw) && (a.l & (tw - 1)) == 0) {
                                    strokeDirTileW_ = tw;
                                }
                                if (strokeDirTileH_ == 0 && isPow2TileDim(th) && (a.t & (th - 1)) == 0) {
                                    strokeDirTileH_ = th;
                                }
                                if (strokeDirTileW_ > 0 && strokeDirTileH_ > 0 &&
                                    (a.l & (strokeDirTileW_ - 1)) == 0 && (a.t & (strokeDirTileH_ - 1)) == 0) {
                                    pendingDirInserts.push_back({packTileKey(a.l, a.t), StrokeTileDirEntry{a, g, 0ULL}});
                                }
                            }
                        } else {
                            usedFastPinnedTile = true;
                        }

                        BrushLabVram::SingleTileDab2D job{};
                        job.key = {
                            reinterpret_cast<uintptr_t>(a.image),
                            reinterpret_cast<uintptr_t>(g.image),
                            a.l, a.t,
                            static_cast<uint32_t>(a.r - a.l),
                            static_cast<uint32_t>(a.b - a.t)
                        };
                        job.host.alphaData = const_cast<uint8_t*>(static_cast<const uint8_t*>(a.data));
                        job.host.alphaPitch = a.pitch;
                        job.host.colorData = const_cast<uint8_t*>(static_cast<const uint8_t*>(g.data)) + g.plane;
                        job.host.colorPitch = g.pitch;
                        job.host.alphaBlock = a.pagedBlock;
                        job.host.colorBlock = g.pagedBlock;

                        job.desc = baseDesc;
                        int32_t jobSubT = ty;
                        FillExactShrunkOrigins(origCL, origCT, a.l, a.t, tx, jobSubT, fmt.nonHq, job.desc, fillTileOrigins);
                        job.desc.clipX = tx;
                        job.desc.clipY = jobSubT;
                        job.desc.width = static_cast<uint32_t>(subR - tx);
                        job.desc.height = static_cast<uint32_t>(subB - jobSubT);
                        job.desc.tipW = static_cast<uint32_t>(tipW);
                        job.desc.tipH = static_cast<uint32_t>(tipH);
                        job.desc.paperW = dabPaperW_;
                        job.desc.paperH = dabPaperH_;
                        job.desc.tipMode = fmt.tipMode;
                        job.desc.nonHq = fmt.nonHq ? 1u : 0u;
                        job.desc.maskEnabled = dabMaskParams_.enabled;
                        job.desc.maskStrideWords = dabMaskParams_.strideWords;
                        job.desc.maskBaseX = dabMaskParams_.baseX;
                        job.desc.maskBaseY = dabMaskParams_.baseY;
                        job.desc.maskWidthPx = dabMaskParams_.widthPx;
                        job.desc.maskHeightPx = dabMaskParams_.heightPx;
                        if (dabColorMixFlags_ != 0u) {
                            const bool isPureAlpha = (fmt.tipMode == 1u);
                            job.desc.colorMixFlags = dabColorMixFlags_ | (isPureAlpha ? 8u : 0u);
                            job.desc.colorMixFgColorBgr = dabColorMixHasFg_ ? dabColorMixFgBgr_ : (job.desc.color0 & 0x00FFFFFFu);
                            job.desc.colorMixSelfMixGainQ15 = dabColorMixGainQ15_;
                            job.desc.colorMixPad = 0u;
                        }

                        dab2DTiles_.push_back(job);
                        totalPixels += uint64_t(job.desc.width) * uint64_t(job.desc.height);
                        tx = subR;
                    }
                    if (repinRaceRetry) break;
                    if (bandBottom <= ty) {
                        rollbackOnRefuse();
                        return false;
                    }
                    ty = bandBottom;
                }

                if (repinRaceRetry) {
                    newlyPinned.clear();
                    pendingDirInserts.clear();
                    pendingPinEpochKeys.clear();
                    ResetDabState();
                    strokeTileDir_.clear();
                    strokeDirRetries_.fetch_add(1, std::memory_order_relaxed);
                    continue;
                }

                if (tilesCulled > 0) {
                    sparseTilesCulled_.fetch_add(tilesCulled, std::memory_order_relaxed);
                }
                if (dab2DTiles_.empty()) {
                    rollbackOnRefuse();
                    return tilesCulled > 0;
                }

                // 3. All tiles validated & pinned! Re-verify strokeDirEpoch_ & strokePinEpoch_ under
                // hostMutex_ so no concurrent barrier/unpin raced with a cached tile, then commit to GPU!
                bool retryNeeded = false;
                bool ok = false;
                {
                    std::lock_guard<std::mutex> hl(hostMutex_);
                    if ((usedCachedTile && strokeDirEpoch_.load(std::memory_order_acquire) != dirEpochStart) ||
                        (usedFastPinnedTile && strokePinEpoch_.load(std::memory_order_acquire) != pinEpochStart)) {
                        for (uintptr_t blk : newlyPinned) {
                            UnpinSingleBlockLocked(blk, true);
                        }
                        dabStagedBlocks_.clear();
                        retryNeeded = true;
                    } else {
                        ok = CommitDab2DLocked(isQuad, totalPixels);
                    }
                }
                if (retryNeeded) {
                    newlyPinned.clear();
                    pendingDirInserts.clear();
                    pendingPinEpochKeys.clear();
                    ResetDabState();
                    strokeTileDir_.clear();
                    strokeDirRetries_.fetch_add(1, std::memory_order_relaxed);
                    continue;
                }
                if (ok) {
                    if (verifiedBefore && strokeDirEpoch_.load(std::memory_order_acquire) == dirEpochStart) {
                        const uint64_t postPinEpoch =
                            (strokePinEpoch_.load(std::memory_order_acquire) == pinEpochStart) ? pinEpochStart : 0ULL;
                        for (uint64_t k : pendingPinEpochKeys) {
                            auto it = strokeTileDir_.find(k);
                            if (it != strokeTileDir_.end()) it->second.pinnedEpoch = postPinEpoch;
                        }
                        if (!pendingDirInserts.empty() &&
                            strokeTileDir_.size() + pendingDirInserts.size() <= 4096) {
                            for (auto& kv : pendingDirInserts) {
                                kv.second.pinnedEpoch = postPinEpoch;
                                strokeTileDir_[kv.first] = kv.second;
                                WatchStrokeDirBlock(kv.second.a.pagedBlock);
                                WatchStrokeDirBlock(kv.second.g.pagedBlock);
                            }
                        }
                    }
                    RectUnionInPlace(ctx, cL, cT, cR, cB);
                    ResetDabState();
                    KeepAliveGuiThread();
                    return true;
                }
                ResetDabState();
                return false;
            } catch (...) {
                rollbackOnRefuse();
                return false;
            }
        }
        return false;
    }

    void FillCommonDab2DDesc(void* ctx, int32_t cL, int32_t cT, int32_t cR, int32_t cB, BrushLabVram::Dab2DDesc& d) noexcept {
        const bool textured = CtxLoad<int32_t>(ctx, 0x1e8) != 0;
        const void* tex = textured ? Load<void*>(ctx, 0x38) : nullptr;
        d.clampX = CtxLoad<int32_t>(ctx, 0x230) != 0 ? 1u : 0u;
        d.clampY = CtxLoad<int32_t>(ctx, 0x234) != 0 ? 1u : 0u;
        d.inkDensity = CtxLoad<uint32_t>(ctx, 0x1e4);
        d.targetAlpha = CtxLoad<uint32_t>(ctx, 0x1e0);
        d.maxMode = CtxLoad<int32_t>(ctx, 0x1dc) != 0 ? 1u : 0u;
        d.textured = textured ? 1u : 0u;
        d.color0 = BrushLabR67Row::PackColor(
            CtxLoad<uint32_t>(ctx, 0x24c), CtxLoad<uint32_t>(ctx, 0x250), CtxLoad<uint32_t>(ctx, 0x254));
        d.color1 = BrushLabR67Row::PackColor(
            CtxLoad<uint32_t>(ctx, 0x25c), CtxLoad<uint32_t>(ctx, 0x260), CtxLoad<uint32_t>(ctx, 0x264));
        FillPaperTexFields(tex, d);

        // Vivid/Deep live under Color Mixing -> 基色混合 (0x0438, underlying 2=叠色/WetM2) and run on WetMix
        // (WetM2/WetM3/WetM1). 8-bit Solid Dab2D (Color Mixing OFF) stays 100% native 0-LSB.
        dabColorMixFlags_ = 0u;
        dabColorMixFgBgr_ = 0u;
        dabColorMixGainQ15_ = 32768u;
        dabColorMixHasFg_ = false;
        dabColorMixTipUpdate_ = false;
        dabColorMixTipJob_ = {};
        (void)cL; (void)cT; (void)cR; (void)cB;
    }

    void FillCommonWetM3Desc(void* ctx, const WetM3FormatInfo& fmt, int32_t cL, int32_t cT, int32_t cR, int32_t cB, BrushLabVram::DabWetM3Desc& d,
                             bool hasExactGeom = false, double exactCx = 0.0, double exactCy = 0.0, double exactDiam = 4.0) noexcept {
        const bool textured = !fmt.colorPickupOnly && (CtxLoad<int32_t>(ctx, 0x1e8) != 0);
        const void* tex = textured ? Load<void*>(ctx, 0x38) : nullptr;
        d.clampX = CtxLoad<int32_t>(ctx, 0x230) != 0 ? 1u : 0u;
        d.clampY = CtxLoad<int32_t>(ctx, 0x234) != 0 ? 1u : 0u;
        d.inkDensity = CtxLoad<uint32_t>(ctx, 0x1e4);
        d.paintAlpha = fmt.paintAlpha;
        d.textured = textured ? 1u : 0u;
        d.brushR = fmt.brushR;
        d.brushG = fmt.brushG;
        d.brushB = fmt.brushB;
        FillPaperTexFields(tex, d);
        d.nonHq = fmt.nonHq ? 1u : 0u;
        d.perceptualMode = fmt.perceptualMode;
        d.perceptualBrightness = fmt.perceptualBrightness;
        d.samplerEnabled = fmt.samplerEnabled ? 1u : 0u;
        d.samplerPerceptual = fmt.samplerPerceptual;
        d.samplerBrightness = fmt.samplerBrightness;
        d.hasStrokeMask = fmt.hasStrokeMask ? 1u : 0u;
        d.strokeMaskAccum = fmt.strokeMaskAccum ? 1u : 0u;
        d.pickupOnly = fmt.colorPickupOnly ? 1u : 0u;
        d.naturalMediaMode = naturalMediaMode_.load(std::memory_order_acquire);
        // Vivid/Deep live exclusively under 基色混合 (0x0438 -> native 2 = 叠色 / WetM2).
        // Never intercept native WetM3 (0x0438 == 0 混色) or touch shared colorMixWetExact_ state
        // (eliminates mode-switch preview races where cancelled WetM3 previews poisoned Stroke 1!).
        // Keep exact dab geometry populated for CommitWetM3Locked's nativeM3Cadence_.
        if (hasExactGeom) {
            nativeM3CurCx_ = exactCx;
            nativeM3CurCy_ = exactCy;
            nativeM3CurDiam_ = (std::max)(4.0, exactDiam);
        } else {
            nativeM3CurCx_ = 0.5 * (double(cL) + double(cR));
            nativeM3CurCy_ = 0.5 * (double(cT) + double(cB));
            nativeM3CurDiam_ = (std::max)(4.0, 0.5 * (double(cR - cL) + double(cB - cT)));
        }
        d.colorMixPaintMode = 0u;
        d.colorMixFgColorBgr = 0u;
        d.colorMixExtraFlags = 0u;
        d.colorMixCarryRG = 0u;
        d.colorMixCarryBW = 0u;
    }

    // Phase 3A: Commit Mode M3 Direct Wet-Mix dab synchronously (36-byte sampler feedback only;
    // all 16-bit tiles stay VRAM-resident!) with independent 0-LSB first-dab verification.
    bool CommitWetM3Locked(void* ctx, const WetM3FormatInfo& fmt, bool isQuad, uint64_t totalDabPixels) noexcept {
        if (dabWetM3Tiles_.empty()) return true;
        const bool isPerceptual = (fmt.perceptualMode == 1u || fmt.samplerPerceptual == 1u);
        const bool isNaturalMedia = (naturalMediaMode_.load(std::memory_order_acquire) != 0u);
        const bool needFirstVerify = !isNaturalMedia && (isPerceptual
            ? !firstWetPerceptualVerified_.load(std::memory_order_acquire)
            : !firstWetLinearVerified_.load(std::memory_order_acquire));

        struct VerifyWetTile {
            size_t tileIdx;
            size_t offset;
            uint32_t verifyRows;
        };
        std::vector<VerifyWetTile> verifyTiles;
        std::vector<BrushLabVram::Pixel16> verifyBefore;
        uint64_t verifyTotalPx = 0;
        if (needFirstVerify) {
            try {
                if (dirtySlots_.load(std::memory_order_acquire) > 0 ||
                    pendingAsyncDabs_.load(std::memory_order_acquire) > 0) {
                    WorkerRequest preFlush{};
                    preFlush.op = WorkerOp::FlushAllKeepResident;
                    if (!ExecOnWorkerLocked(preFlush)) return false;
                }
                for (size_t ti = 0; ti < dabWetM3Tiles_.size() && verifyTotalPx < 65536; ++ti) {
                    const auto& t = dabWetM3Tiles_[ti];
                    const uint32_t w = t.desc.width;
                    if (!w || !t.desc.height) continue;
                    const uint32_t maxRows = static_cast<uint32_t>((65536 - verifyTotalPx) / w);
                    const uint32_t rowsToCheck = (std::min)(t.desc.height, maxRows);
                    if (!rowsToCheck) break;
                    verifyTiles.push_back({ti, verifyBefore.size(), rowsToCheck});
                    const int32_t locX0 = t.desc.clipX - t.key.tileL;
                    const int32_t locY0 = t.desc.clipY - t.key.tileT;
                    for (uint32_t dy = 0; dy < rowsToCheck; ++dy) {
                        const auto* aRow = reinterpret_cast<const uint16_t*>(
                            t.host.alphaData + size_t(locY0 + int32_t(dy)) * size_t(t.host.alphaPitch)) + locX0;
                        const auto* cRow = reinterpret_cast<const uint16_t*>(
                            t.host.colorData + size_t(locY0 + int32_t(dy)) * size_t(t.host.colorPitch)) + size_t(locX0) * 4u;
                        const auto* mRow = t.host.maskData
                            ? (reinterpret_cast<const uint16_t*>(
                                  t.host.maskData + size_t(locY0 + int32_t(dy)) * size_t(t.host.maskPitch)) + locX0)
                            : nullptr;
                        for (uint32_t dx = 0; dx < w; ++dx) {
                            const uint32_t a16 = aRow[dx];
                            const uint32_t m16 = mRow ? uint32_t(mRow[dx]) : 0u;
                            const size_t ci = size_t(dx) * 4u;
                            verifyBefore.push_back({
                                a16 | (m16 << 16),
                                uint32_t(cRow[ci + 0u]) | (uint32_t(cRow[ci + 1u]) << 16),
                                uint32_t(cRow[ci + 2u]) | (uint32_t(cRow[ci + 3u]) << 16)
                            });
                        }
                    }
                    verifyTotalPx += uint64_t(rowsToCheck) * uint64_t(w);
                }
            } catch (...) {
                TripFault(13u);
                return false;
            }
        }

        // Native Wet M3: Production displacement-cadence sampling (Channel A policy: gentle 0.08*D clamped
        // [1.5, 8.0] px, <=15 skips, forced real sample on initial/pickup/0x2c!=0; INI NativeWetCadence=0 disables).
        void* m3SamplerPtr = fmt.samplerEnabled ? Load<void*>(ctx, 0x20) : nullptr;
        const bool allowCadence = ((!mockMode_ && nativeWetCadenceEnabled_.load(std::memory_order_acquire)) ||
                                   nativeWetCadenceTestOverride_.load(std::memory_order_acquire)) &&
                                  !needFirstVerify && !fmt.colorPickupOnly;
        bool skipM3Sampler = false;
        if (allowCadence && fmt.samplerEnabled && m3SamplerPtr &&
            nativeM3Cadence_.valid && nativeM3Cadence_.ctx == ctx &&
            nativeM3Cadence_.lastDelta.count > 0u &&
            SafeLoadI32(m3SamplerPtr, 0x2c) == 0 &&
            nativeM3Cadence_.skipped < 15u) {
            const double stepPx = (std::max)(1.5, (std::min)(8.0, nativeM3CurDiam_ * 0.08));
            const double dx = nativeM3CurCx_ - nativeM3Cadence_.lastX;
            const double dy = nativeM3CurCy_ - nativeM3Cadence_.lastY;
            if ((dx * dx + dy * dy) < (stepPx * stepPx)) {
                skipM3Sampler = true;
                for (auto& t : dabWetM3Tiles_) {
                    t.desc.samplerEnabled = 0u;
                }
            }
        }
        const bool canAsyncM3 = !needFirstVerify && !fmt.colorPickupOnly &&
                                (!fmt.samplerEnabled || skipM3Sampler);

        for (const auto& t : dabWetM3Tiles_) {
            RecordVramWetStrokeTileLocked(t.key, t.host.EffectiveAlphaBlock(), t.host.wetBlock);
        }

        WorkerRequest req{};
        bool submitted = false;
        if (canAsyncM3) {
            submitted = EnqueueAsyncWetLocked(AsyncPacketKind::WetM3);
        } else {
            const auto& tipPixelsRef = ActiveDabTipPixels();
            req.op = WorkerOp::SubmitWetM3;
            req.tipId = dabTipHash_;
            req.tipW = static_cast<uint32_t>(dabSourceW_);
            req.tipH = static_cast<uint32_t>(dabSourceH_);
            req.tipPixels = &tipPixelsRef;
            req.paperId = dabPaperHash_;
            req.paperW = (dabPaperW_ > 0 && dabPaperH_ > 0) ? static_cast<uint32_t>(dabPaperW_) : 1u;
            req.paperH = (dabPaperW_ > 0 && dabPaperH_ > 0) ? static_cast<uint32_t>(dabPaperH_) : 1u;
            req.paperPixels = &dabPaperPixels_;
            req.maskId = dabMaskId_;
            req.maskWords = dabMaskParams_.enabled ? &dabMaskWords_ : nullptr;
            req.maskParams = dabMaskParams_;
            req.wetM3Tiles = &dabWetM3Tiles_;
            submitted = ExecOnWorkerLocked(req);
            if (submitted) {
                MirrorGpuTipResident(dabTipHash_, tipPixelsRef.size());
                MirrorGpuPaperResident(dabPaperHash_, req.paperW, req.paperH);
            }
        }
        ReleaseDabStagedLocked(!submitted);
        if (!submitted) return false;
        if (ctx) activeVramCtx_.store(reinterpret_cast<uintptr_t>(ctx), std::memory_order_release);

        dabsSubmitted_.fetch_add(1, std::memory_order_relaxed);
        dabs2DSubmitted_.fetch_add(1, std::memory_order_relaxed);
        if (isQuad) dabs2DQuadSubmitted_.fetch_add(1, std::memory_order_relaxed);
        wetM3Dabs_.fetch_add(1, std::memory_order_relaxed);
        if (isPerceptual) wetM3PerceptualDabs_.fetch_add(1, std::memory_order_relaxed);
        pixelsAccepted_.fetch_add(totalDabPixels, std::memory_order_relaxed);
        RecordFormatCounters(1u, fmt.nonHq, fmt.hasMask);
        BrushLabTelemetry::NotifyActivity();

        if (needFirstVerify) {
            WorkerRequest flushReq{};
            flushReq.op = WorkerOp::FlushAllKeepResident;
            if (!ExecOnWorkerLocked(flushReq)) return false;
            RecordFlushQpc();

            const auto& tipRef = ActiveDabTipPixels();
            BrushLabVram::SamplerAccumDelta expSampler{};
            bool allExact = true;
            for (const auto& vt : verifyTiles) {
                const auto& t = dabWetM3Tiles_[vt.tileIdx];
                const auto& d = t.desc;
                const int32_t locX0 = d.clipX - t.key.tileL;
                const int32_t locY0 = d.clipY - t.key.tileT;
                size_t cursor = vt.offset;
                for (uint32_t dy = 0; dy < vt.verifyRows; ++dy) {
                    auto* aRow = reinterpret_cast<uint16_t*>(
                        t.host.alphaData + size_t(locY0 + int32_t(dy)) * size_t(t.host.alphaPitch)) + locX0;
                    auto* cRow = reinterpret_cast<uint16_t*>(
                        t.host.colorData + size_t(locY0 + int32_t(dy)) * size_t(t.host.colorPitch)) + size_t(locX0) * 4u;
                    auto* mRow = t.host.maskData
                        ? (reinterpret_cast<uint16_t*>(
                              t.host.maskData + size_t(locY0 + int32_t(dy)) * size_t(t.host.maskPitch)) + locX0)
                        : nullptr;
                    for (uint32_t dx = 0; dx < d.width; ++dx) {
                        const auto exp = ComputeWetM3Pixel(
                            tipRef, dabPaperPixels_, dabMaskParams_, dabMaskWords_,
                            d, dx, dy, verifyBefore[cursor++], &expSampler);
                        const uint16_t expA = static_cast<uint16_t>(exp.alphaMask & 0xFFFFu);
                        const uint16_t expM = static_cast<uint16_t>(exp.alphaMask >> 16);
                        const uint16_t expB = static_cast<uint16_t>(exp.bg & 0xFFFFu);
                        const uint16_t expG = static_cast<uint16_t>(exp.bg >> 16);
                        const uint16_t expR = static_cast<uint16_t>(exp.rx & 0xFFFFu);
                        const uint16_t expX = static_cast<uint16_t>(exp.rx >> 16);
                        const size_t ci = size_t(dx) * 4u;
                        if (aRow[dx] != expA ||
                            cRow[ci + 0u] != expB || cRow[ci + 1u] != expG ||
                            cRow[ci + 2u] != expR || cRow[ci + 3u] != expX ||
                            (mRow && mRow[dx] != expM)) {
                            allExact = false;
                            aRow[dx] = expA;
                            cRow[ci + 0u] = expB;
                            cRow[ci + 1u] = expG;
                            cRow[ci + 2u] = expR;
                            cRow[ci + 3u] = expX;
                            if (mRow) mRow[dx] = expM;
                        }
                    }
                }
            }
            if (allExact && verifyTotalPx == totalDabPixels && fmt.samplerEnabled) {
                if (req.samplerDelta.sumA != expSampler.sumA ||
                    req.samplerDelta.sumR != expSampler.sumR ||
                    req.samplerDelta.sumG != expSampler.sumG ||
                    req.samplerDelta.sumB != expSampler.sumB ||
                    req.samplerDelta.count != expSampler.count) {
                    allExact = false;
                }
            }
            if (!allExact) {
                WorkerRequest evictAll{};
                evictAll.op = WorkerOp::FlushAllAndEvict;
                ExecOnWorkerLocked(evictAll);
                TripFault(13u);
                return false;
            }
            if (!fmt.colorPickupOnly) {
                if (isPerceptual) firstWetPerceptualVerified_.store(true, std::memory_order_release);
                else firstWetLinearVerified_.store(true, std::memory_order_release);
            }
        }

        // Write back the 36-byte GPU sampler reduction (or displacement-cadence cached delta) into CSP's ctx+0x20!
        if (fmt.samplerEnabled) {
            if (void* sampler = m3SamplerPtr) {
                const auto& delta = skipM3Sampler ? nativeM3Cadence_.lastDelta : req.samplerDelta;
                Store<uint64_t>(sampler, 0x08, Load<uint64_t>(sampler, 0x08) + delta.sumA);
                Store<uint64_t>(sampler, 0x10, Load<uint64_t>(sampler, 0x10) + delta.sumR);
                Store<uint64_t>(sampler, 0x18, Load<uint64_t>(sampler, 0x18) + delta.sumG);
                Store<uint64_t>(sampler, 0x20, Load<uint64_t>(sampler, 0x20) + delta.sumB);
                Store<uint32_t>(sampler, 0x28, Load<uint32_t>(sampler, 0x28) + delta.count);
            }
            if (skipM3Sampler) {
                ++nativeM3Cadence_.skipped;
                wetSamplerCadenceSkips_.fetch_add(1, std::memory_order_relaxed);
            } else {
                nativeM3Cadence_.ctx = ctx;
                nativeM3Cadence_.lastX = nativeM3CurCx_;
                nativeM3Cadence_.lastY = nativeM3CurCy_;
                nativeM3Cadence_.skipped = 0;
                nativeM3Cadence_.valid = true;
                nativeM3Cadence_.lastDelta = req.samplerDelta;
            }
        }
        colorMix_.ClearLastPaintMode();

        if (lastRefusedWetCtx_.load(std::memory_order_relaxed) == ctx) {
            lastRefusedWetCtx_.store(nullptr, std::memory_order_release);
        }
        if (!needFirstVerify) {
            MaybeDisplayPaceFlushLocked(true);
        }
        return true;
    }

    // Phase 3A: Direct-2D Mode M3 Wet-Mix tile discovery, zero-RVA 8->16 first-touch init,
    // stroke tile directory cache, pin-while-dirty, and synchronous 36-byte sampler feedback.
    template <class FillOriginsFn>
    bool ExecuteWetM3Dab2D(void* ctx, const WetM3FormatInfo& fmt, bool isQuad,
                           int32_t origCL, int32_t origCT,
                           int32_t cL, int32_t cT, int32_t cR, int32_t cB,
                           int32_t tipW, int32_t tipH,
                           const BrushLabVram::DabWetM3Desc& baseDesc,
                           FillOriginsFn&& fillTileOrigins) noexcept {
        DabStageLeaseGuard stageLease(*this);
        if (!stageLease.owned || !dabRows_.empty() || !calls_.readerApi.seek) return false;
        void* wetReader = Load<void*>(ctx, 0x150);
        void* maskReader = fmt.hasStrokeMask ? Load<void*>(ctx, 0x148) : nullptr;
        void* src8Img = Load<void*>(ctx, 0x130);
        if (!wetReader) return false;

        const bool textured = !fmt.colorPickupOnly && (CtxLoad<int32_t>(ctx, 0x1e8) != 0);
        const void* tex = textured ? Load<void*>(ctx, 0x38) : nullptr;
        if (textured && !AcceptsGpuPaperTexture(tex, cL, cR - 1)) return false;

        void* wetImg = reinterpret_cast<void*>(SafeLoadPtr(wetReader, 8));
        if (!wetImg || SafeLoadI32(wetReader, 0x10) != 1 || SafeLoadI32(wetReader, 0x14) != 1) {
            return false;
        }
        const uintptr_t wetTrBegin = SafeLoadPtr(wetImg, 0x100);
        if (!wetTrBegin) return false;

        void* maskImg = nullptr;
        uintptr_t maskTrBegin = 0;
        if (maskReader) {
            maskImg = reinterpret_cast<void*>(SafeLoadPtr(maskReader, 8));
            if (!maskImg || SafeLoadI32(maskReader, 0x10) != 1 || SafeLoadI32(maskReader, 0x14) != 1) {
                return false;
            }
            maskTrBegin = SafeLoadPtr(maskImg, 0x100);
            if (!maskTrBegin) return false;
        }

        struct EligibleGuard {
            bool prev;
            EligibleGuard() noexcept : prev(gInVramDabEligible) { gInVramDabEligible = true; }
            ~EligibleGuard() noexcept { gInVramDabEligible = prev; }
        } eligibleGuard;

        std::vector<uintptr_t> newlyPinned;
        auto rollbackOnRefuse = [&]() noexcept {
            if (!newlyPinned.empty() || !dabLocalPinned_.empty()) {
                std::lock_guard<std::mutex> hl(hostMutex_);
                for (uintptr_t blk : newlyPinned) {
                    UnpinSingleBlockLocked(blk, true);
                }
                dabStagedBlocks_.clear();
            }
            newlyPinned.clear();
            ResetDabState();
        };

        auto isPow2TileDim = [](int32_t v) noexcept -> bool {
            return v >= 16 && v <= 256 && (v & (v - 1)) == 0;
        };
        auto packTileKey = [](int32_t tileL, int32_t tileT) noexcept -> uint64_t {
            return (uint64_t(static_cast<uint32_t>(tileL)) << 32) | uint64_t(static_cast<uint32_t>(tileT));
        };

        const bool isPerceptual = (fmt.perceptualMode == 1u || fmt.samplerPerceptual == 1u);
        std::vector<std::pair<uint64_t, StrokeWetTileDirEntry>> pendingDirInserts;
        std::vector<uint64_t> pendingPinEpochKeys;
        for (int attempt = 0; attempt < 2; ++attempt) {
            newlyPinned.clear();
            pendingDirInserts.clear();
            pendingPinEpochKeys.clear();
            const uint64_t dirEpochStart = strokeDirEpoch_.load(std::memory_order_acquire);
            const uint64_t pinEpochStart = strokePinEpoch_.load(std::memory_order_acquire);
            const bool verifiedYet = isPerceptual
                ? firstWetPerceptualVerified_.load(std::memory_order_acquire)
                : firstWetLinearVerified_.load(std::memory_order_acquire);
            const bool allowDirCache = (attempt == 0) && (verifiedYet || baseDesc.colorMixPaintMode != 0u);
            if (!allowDirCache ||
                strokeWetDirCachedEpoch_ != dirEpochStart ||
                strokeWetDirImg_ != wetImg ||
                strokeWetDirMaskImg_ != maskImg ||
                strokeWetDirTrBegin_ != wetTrBegin ||
                strokeWetDirMaskTrBegin_ != maskTrBegin) {
                strokeWetTileDir_.clear();
                strokeWetDirCachedEpoch_ = dirEpochStart;
                strokeWetDirImg_ = wetImg;
                strokeWetDirMaskImg_ = maskImg;
                strokeWetDirTrBegin_ = wetTrBegin;
                strokeWetDirMaskTrBegin_ = maskTrBegin;
                InitCanonicalTileGridDim(wetImg, strokeWetDirTileW_, strokeWetDirTileH_);
            }

            bool usedCachedTile = false;
            bool usedFastPinnedTile = false;
            bool repinRaceRetry = false;
            try {
                ResetDabState();
                dabContext_ = ctx;
                dabNonHq_ = fmt.nonHq;
                dabHasMask_ = fmt.hasMask;

                if (fmt.hasMask) {
                    if (!ReadMaskSlice(ctx, cL, cT, cR, cB, dabMaskParams_, dabMaskWords_, dabMaskId_)) {
                        rollbackOnRefuse();
                        return false;
                    }
                }

                uint64_t totalPixels = 0;
                uint32_t tilesVisited = 0;
                for (int32_t ty = cT; ty < cB; ) {
                    int32_t bandBottom = cB;
                    for (int32_t tx = cL; tx < cR; ) {
                        if (++tilesVisited > maxDabTiles_) {
                            dab2DRefusedTileLimit_.fetch_add(1, std::memory_order_relaxed);
                            rollbackOnRefuse();
                            return false;
                        }

                        HostWetTile wt{};
                        HostOutputTile mt{};
                        bool dirHit = false;
                        uint64_t dirEntryPinnedEpoch = 0;
                        uint64_t dirEntryKey = 0;
                        if (allowDirCache && strokeWetDirTileW_ > 0 && strokeWetDirTileH_ > 0 && !strokeWetTileDir_.empty()) {
                            const int32_t alignedL = tx & ~(strokeWetDirTileW_ - 1);
                            const int32_t alignedT = ty & ~(strokeWetDirTileH_ - 1);
                            const uint64_t k = packTileKey(alignedL, alignedT);
                            auto it = strokeWetTileDir_.find(k);
                            if (it != strokeWetTileDir_.end()) {
                                const auto& ent = it->second;
                                if (ent.hasMask == (maskReader != nullptr) &&
                                    tx >= ent.wt.l && tx < ent.wt.r && ty >= ent.wt.t && ty < ent.wt.b &&
                                    SafeVerifyWetTilePin(ent.wt.blockHandle, ent.wt.pagedBlock, ent.wt.ctrlBlock,
                                                         ent.hasMask ? ent.mask.blockHandle : nullptr,
                                                         ent.hasMask ? ent.mask.pagedBlock : 0,
                                                         ent.hasMask ? ent.mask.ctrlBlock : 0)) {
                                    wt = ent.wt;
                                    if (ent.hasMask) mt = ent.mask;
                                    dirHit = true;
                                    dirEntryPinnedEpoch = ent.pinnedEpoch;
                                    dirEntryKey = k;
                                    usedCachedTile = true;
                                    strokeDirHits_.fetch_add(1, std::memory_order_relaxed);
                                } else {
                                    strokeWetTileDir_.erase(it);
                                }
                            }
                        }

                        if (!dirHit) {
                            strokeDirMisses_.fetch_add(1, std::memory_order_relaxed);
                            bool didInit16 = false;
                            if (!SeekAndInitWetTile(calls_.readerApi, wetReader, wetImg, src8Img, tx, ty, wt, didInit16)) {
                                rollbackOnRefuse();
                                return false;
                            }
                            if (didInit16) {
                                wetM3Init16Tiles_.fetch_add(1, std::memory_order_relaxed);
                            }
                            if (wt.sharedUses != 1) {
                                rollbackOnRefuse();
                                return false;
                            }
                            if (maskReader) {
                                if (calls_.readerApi.seek(maskReader, tx, ty) != 1 ||
                                    !mt.Read(maskReader, false, tx, tx, ty) ||
                                    mt.l != wt.l || mt.t != wt.t || mt.r != wt.r || mt.b != wt.b ||
                                    mt.sharedUses != 1) {
                                    rollbackOnRefuse();
                                    return false;
                                }
                            }
                        }

                        const int32_t subR = (std::min)(cR, wt.r);
                        const int32_t subB = (std::min)(cB, wt.b);
                        if (subR <= tx || subB <= ty) {
                            rollbackOnRefuse();
                            return false;
                        }
                        bandBottom = (std::min)(bandBottom, subB);

                        const Range maskSpan = maskReader ? mt.span : Range{};
                        if (!dabSourceReady_) {
                            // Mode M3 only reads alpha channel of tip (tipFormat = 1u).
                            if (!InitDabSourceSpans(ctx, tex, wt.image, maskReader ? mt.image : nullptr,
                                                    wt.span, maskSpan, /*tipFormat=*/1u)) {
                                rollbackOnRefuse();
                                return false;
                            }
                            if (dabSourceW_ != tipW || dabSourceH_ != tipH) {
                                rollbackOnRefuse();
                                return false;
                            }
                        } else {
                            if (TipAliasesOutput(wt.span, maskSpan)) {
                                rollbackOnRefuse();
                                return false;
                            }
                            if (dabPaperData_) {
                                const auto paperSpan = Span(dabPaperData_, size_t(dabPaperH_) * size_t(dabPaperPitch_));
                                if (Overlap(wt.span, paperSpan) || (maskSpan.first && Overlap(maskSpan, paperSpan))) {
                                    rollbackOnRefuse();
                                    return false;
                                }
                            }
                        }

                        const bool needEnsurePin = !dirHit || (dirEntryPinnedEpoch != pinEpochStart);
                        if (needEnsurePin) {
                            const bool needPinW = std::find(dabLocalPinned_.begin(), dabLocalPinned_.end(), wt.pagedBlock) == dabLocalPinned_.end();
                            const bool needPinM = maskReader && (mt.pagedBlock != wt.pagedBlock) &&
                                (std::find(dabLocalPinned_.begin(), dabLocalPinned_.end(), mt.pagedBlock) == dabLocalPinned_.end());
                            if (needPinW || needPinM) {
                                bool pinOk = true;
                                {
                                    std::lock_guard<std::mutex> hl(hostMutex_);
                                    auto ensurePinned = [&](void* bh, uintptr_t block, const void* expectedRaw) -> bool {
                                        if (pinnedBlocks_.find(block) == pinnedBlocks_.end()) {
                                            void* ptr = CallPinForReadInternal(bh);
                                            if (!ptr || ptr != expectedRaw) {
                                                if (ptr) CallUnpinInternal(block);
                                                return false;
                                            }
                                            pinnedBlocks_.insert(block);
                                            newlyPinned.push_back(block);
                                            UpdatePinnedCountLocked();
                                        }
                                        dabStagedBlocks_.insert(block);
                                        return true;
                                    };
                                    if (needPinW) {
                                        if (!ensurePinned(wt.blockHandle, wt.pagedBlock, wt.data)) pinOk = false;
                                        else dabLocalPinned_.push_back(wt.pagedBlock);
                                    }
                                    if (pinOk && needPinM) {
                                        if (!ensurePinned(mt.blockHandle, mt.pagedBlock, mt.data)) pinOk = false;
                                        else dabLocalPinned_.push_back(mt.pagedBlock);
                                    }
                                    if (!pinOk && dirHit) {
                                        for (uintptr_t blk : newlyPinned) {
                                            UnpinSingleBlockLocked(blk, true);
                                        }
                                        dabStagedBlocks_.clear();
                                        repinRaceRetry = true;
                                    }
                                }
                                if (repinRaceRetry) break;
                                if (!pinOk) {
                                    rollbackOnRefuse();
                                    return false;
                                }
                            }
                            if (dirHit) {
                                pendingPinEpochKeys.push_back(dirEntryKey);
                                strokeDirB1Repins_.fetch_add(1, std::memory_order_relaxed);
                            } else {
                                const int32_t tw = wt.r - wt.l;
                                const int32_t th = wt.b - wt.t;
                                if (strokeWetDirTileW_ == 0 && isPow2TileDim(tw) && (wt.l & (tw - 1)) == 0) {
                                    strokeWetDirTileW_ = tw;
                                }
                                if (strokeWetDirTileH_ == 0 && isPow2TileDim(th) && (wt.t & (th - 1)) == 0) {
                                    strokeWetDirTileH_ = th;
                                }
                                if (strokeWetDirTileW_ > 0 && strokeWetDirTileH_ > 0 &&
                                    (wt.l & (strokeWetDirTileW_ - 1)) == 0 && (wt.t & (strokeWetDirTileH_ - 1)) == 0) {
                                    pendingDirInserts.push_back({packTileKey(wt.l, wt.t), StrokeWetTileDirEntry{wt, mt, maskReader != nullptr, 0ULL}});
                                }
                            }
                        } else {
                            usedFastPinnedTile = true;
                        }

                        BrushLabVram::SingleTileWetM3 job{};
                        job.key = {
                            reinterpret_cast<uintptr_t>(wt.image),
                            maskReader ? reinterpret_cast<uintptr_t>(mt.image) : 0u,
                            wt.l, wt.t,
                            static_cast<uint32_t>(wt.r - wt.l),
                            static_cast<uint32_t>(wt.b - wt.t)
                        };
                        job.host.alphaData = const_cast<uint8_t*>(static_cast<const uint8_t*>(wt.data));
                        job.host.alphaPitch = wt.alphaPitch;
                        job.host.colorData = const_cast<uint8_t*>(static_cast<const uint8_t*>(wt.data)) + wt.colorPlane;
                        job.host.colorPitch = wt.colorPitch;
                        job.host.wetBlock = wt.pagedBlock;
                        if (maskReader) {
                            job.host.maskData = const_cast<uint8_t*>(static_cast<const uint8_t*>(mt.data));
                            job.host.maskPitch = mt.pitch;
                            job.host.maskBlock = mt.pagedBlock;
                        }

                        job.desc = baseDesc;
                        int32_t jobSubT = ty;
                        FillExactShrunkOrigins(origCL, origCT, wt.l, wt.t, tx, jobSubT, fmt.nonHq, job.desc, fillTileOrigins);
                        job.desc.clipX = tx;
                        job.desc.clipY = jobSubT;
                        job.desc.width = static_cast<uint32_t>(subR - tx);
                        job.desc.height = static_cast<uint32_t>(subB - jobSubT);
                        job.desc.tipW = static_cast<uint32_t>(tipW);
                        job.desc.tipH = static_cast<uint32_t>(tipH);
                        job.desc.paperW = dabPaperW_;
                        job.desc.paperH = dabPaperH_;
                        job.desc.maskEnabled = dabMaskParams_.enabled;
                        job.desc.maskStrideWords = dabMaskParams_.strideWords;
                        job.desc.maskBaseX = dabMaskParams_.baseX;
                        job.desc.maskBaseY = dabMaskParams_.baseY;
                        job.desc.maskWidthPx = dabMaskParams_.widthPx;
                        job.desc.maskHeightPx = dabMaskParams_.heightPx;

                        dabWetM3Tiles_.push_back(job);
                        totalPixels += uint64_t(job.desc.width) * uint64_t(job.desc.height);
                        tx = subR;
                    }
                    if (repinRaceRetry) break;
                    if (bandBottom <= ty) {
                        rollbackOnRefuse();
                        return false;
                    }
                    ty = bandBottom;
                }

                if (repinRaceRetry) {
                    newlyPinned.clear();
                    pendingDirInserts.clear();
                    pendingPinEpochKeys.clear();
                    ResetDabState();
                    strokeWetTileDir_.clear();
                    strokeDirRetries_.fetch_add(1, std::memory_order_relaxed);
                    continue;
                }

                if (dabWetM3Tiles_.empty()) {
                    rollbackOnRefuse();
                    return false;
                }

                bool retryNeeded = false;
                bool ok = false;
                {
                    std::lock_guard<std::mutex> hl(hostMutex_);
                    if ((usedCachedTile && strokeDirEpoch_.load(std::memory_order_acquire) != dirEpochStart) ||
                        (usedFastPinnedTile && strokePinEpoch_.load(std::memory_order_acquire) != pinEpochStart)) {
                        for (uintptr_t blk : newlyPinned) {
                            UnpinSingleBlockLocked(blk, true);
                        }
                        dabStagedBlocks_.clear();
                        retryNeeded = true;
                    } else {
                        ok = CommitWetM3Locked(ctx, fmt, isQuad, totalPixels);
                    }
                }
                if (retryNeeded) {
                    newlyPinned.clear();
                    pendingDirInserts.clear();
                    pendingPinEpochKeys.clear();
                    ResetDabState();
                    strokeWetTileDir_.clear();
                    strokeDirRetries_.fetch_add(1, std::memory_order_relaxed);
                    continue;
                }
                if (ok) {
                    if ((verifiedYet || baseDesc.colorMixPaintMode != 0u) && strokeDirEpoch_.load(std::memory_order_acquire) == dirEpochStart) {
                        const uint64_t postPinEpoch =
                            (strokePinEpoch_.load(std::memory_order_acquire) == pinEpochStart) ? pinEpochStart : 0ULL;
                        for (uint64_t k : pendingPinEpochKeys) {
                            auto it = strokeWetTileDir_.find(k);
                            if (it != strokeWetTileDir_.end()) it->second.pinnedEpoch = postPinEpoch;
                        }
                        if (!pendingDirInserts.empty() &&
                            strokeWetTileDir_.size() + pendingDirInserts.size() <= 4096) {
                            for (auto& kv : pendingDirInserts) {
                                kv.second.pinnedEpoch = postPinEpoch;
                                strokeWetTileDir_[kv.first] = kv.second;
                                WatchStrokeDirBlock(kv.second.wt.pagedBlock);
                                if (kv.second.hasMask) WatchStrokeDirBlock(kv.second.mask.pagedBlock);
                            }
                        }
                    }
                    RectUnionInPlace(ctx, cL, cT, cR, cB);
                    ResetDabState();
                    KeepAliveGuiThread();
                    return true;
                }
                ResetDabState();
                return false;
            } catch (...) {
                rollbackOnRefuse();
                return false;
            }
        }
        return false;
    }

    // -------------------------------------------------------------------------
    // Phase 3B: Mode M2 Running Color / Watercolor / Multi-Color Material Mixing
    // -------------------------------------------------------------------------
    // P1-3(2): Early colorPickupOnly short-circuit for Scheme 2 2D Reservoir BEFORE tile seeks or Pin/Unpin.
    bool TryShortCircuitColorMixRes2DPickupOnly(void* ctx, const WetM2FormatInfo& fmt) noexcept {
        if ((mockMode_ && !BrushLabColorMix::HasTestOverride()) || !fmt.colorPickupOnly) return false;
        ColorMixMath::ColorMixBrushStateV2 st{};
        QueryCompanionColorMixStateV2(st);
        if (st.paintMode == 0u) return false;
        ColorMixMath::ColorMixBrushStateExtV3 ext{};
        QueryCompanionColorMixStateV3(ext);
        if ((ext.extFlags & ColorMixMath::kExtFlagReservoir2D) == 0u) return false;
        if (fmt.samplerEnabled) {
            if (void* sampler = Load<void*>(ctx, 0x20)) {
                Store<uint32_t>(sampler, 0x28, Load<uint32_t>(sampler, 0x28) + 1u);
            }
        }
        if (ctx) activeVramCtx_.store(reinterpret_cast<uintptr_t>(ctx), std::memory_order_release);
        colorMix_.RecordShortCircuitTelemetry(st.paintMode, st.flags);
        return true;
    }

    void FillCommonWetM2Desc(void* ctx, const WetM2FormatInfo& fmt, int32_t cL, int32_t cT, int32_t cR, int32_t cB,
                             BrushLabVram::DabWetM2Desc& d,
                             bool hasExactGeom = false, double exactCx = 0.0, double exactCy = 0.0, double exactDiam = 4.0,
                             float tipMeanAlpha = 1.0f,
                             float tipHalfW = 0.0f, float tipHalfH = 0.0f,
                             float tipBasisUx = 1.0f, float tipBasisUy = 0.0f, bool tipFlipV = false) noexcept {
        const bool textured = CtxLoad<int32_t>(ctx, 0x1e8) != 0;
        const void* tex = textured ? Load<void*>(ctx, 0x38) : nullptr;
        d.clampX = CtxLoad<int32_t>(ctx, 0x230) != 0 ? 1u : 0u;
        d.clampY = CtxLoad<int32_t>(ctx, 0x234) != 0 ? 1u : 0u;
        d.inkDensity = CtxLoad<uint32_t>(ctx, 0x1e4);
        d.targetAlpha = fmt.targetAlpha;
        d.maxMode = fmt.maxMode ? 1u : 0u;
        d.textured = textured ? 1u : 0u;
        d.tipMode = fmt.tipMode;
        d.nonHq = fmt.nonHq ? 1u : 0u;
        FillPaperTexFields(tex, d);
        d.colorPickupOnly = fmt.colorPickupOnly ? 1u : 0u;
        d.mainR8 = fmt.mainR8; d.mainG8 = fmt.mainG8; d.mainB8 = fmt.mainB8;
        d.usePrecomputedPureColor = fmt.usePrecomputedPureColor ? 1u : 0u;
        d.subR8 = fmt.subR8; d.subG8 = fmt.subG8; d.subB8 = fmt.subB8;
        d.tipPerceptual = fmt.tipPerceptual ? 1u : 0u;
        d.prePureR16 = fmt.prePureR16; d.prePureG16 = fmt.prePureG16; d.prePureB16 = fmt.prePureB16;
        d.perceptualMode = fmt.perceptualMode;
        d.paintAmt = fmt.paintAmt;
        d.sampA = fmt.sampA;
        d.sampW = (fmt.sampA != 0u && fmt.paintAmt < 32768u)
            ? static_cast<uint32_t>((uint64_t(32768u - fmt.paintAmt) * uint64_t(fmt.sampA)) / 65535u)
            : 0u;
        d.perceptualBrightness = fmt.perceptualBrightness;
        d.sampR16 = fmt.sampR16; d.sampG16 = fmt.sampG16; d.sampB16 = fmt.sampB16;
        d.samplerEnabled = fmt.samplerEnabled ? 1u : 0u;
        d.samplerPerceptual = fmt.samplerPerceptual;
        d.samplerBrightness = fmt.samplerBrightness;
        d.naturalMediaMode = naturalMediaMode_.load(std::memory_order_acquire);

        void* underlayReader = reinterpret_cast<void*>(SafeLoadPtr(ctx, 0x140u));
        void* alphaReader    = reinterpret_cast<void*>(SafeLoadPtr(ctx, 0x148u));
        void* colorReader    = reinterpret_cast<void*>(SafeLoadPtr(ctx, 0x150u));
        void* alphaImg       = alphaReader    ? reinterpret_cast<void*>(SafeLoadPtr(alphaReader, 8u))    : nullptr;
        void* colorImg       = colorReader    ? reinterpret_cast<void*>(SafeLoadPtr(colorReader, 8u))    : nullptr;
        void* underlayImg    = underlayReader ? reinterpret_cast<void*>(SafeLoadPtr(underlayReader, 8u)) : nullptr;

        colorMix_.PopulateWetM2Desc(
            ctx, alphaImg, colorImg, underlayImg,
            cL, cT, cR, cB,
            hasExactGeom, exactCx, exactCy, exactDiam,
            tipMeanAlpha, tipHalfW, tipHalfH, tipBasisUx, tipBasisUy, tipFlipV,
            fmt.colorPickupOnly, fmt.maxMode, fmt.targetAlpha,
            fmt.mainR8, fmt.mainG8, fmt.mainB8,
            fmt.paintAmt, fmt.liveParams280,
            mockMode_, gInStrokeFlushFinish, d);
    }

    bool CommitWetM2Locked(void* ctx, const WetM2FormatInfo& fmt, bool isQuad, uint64_t totalDabPixels) noexcept {
        if (dabWetM2Tiles_.empty()) return true;
        const bool isPerceptual = (fmt.perceptualMode == 1u || fmt.samplerPerceptual == 1u || fmt.tipPerceptual);
        const bool isNaturalMedia = (naturalMediaMode_.load(std::memory_order_acquire) != 0u);
        BrushLabColorMix::WetM2CommitSnapshot colorMixSnap{};
        colorMix_.CaptureWetM2CommitSnapshot(colorMixSnap);
        const bool isColorMixMode = ((!mockMode_ || BrushLabColorMix::HasTestOverride()) && colorMixSnap.st.paintMode != 0u);
        const bool isColorMixRes2D = isColorMixMode &&
            ((colorMixSnap.ext.extFlags & ColorMixMath::kExtFlagReservoir2D) != 0u);
        const bool localNeedSample = colorMixSnap.needSample;
        const double localCurCx = colorMixSnap.curCx;
        const double localCurCy = colorMixSnap.curCy;
        const double localCurDiam = colorMixSnap.curDiam;
        const bool needFirstVerify = !isNaturalMedia && !isColorMixMode && (fmt.tipMode != 3u) && (isPerceptual
            ? !firstWetM2PerceptualVerified_.load(std::memory_order_acquire)
            : !firstWetM2LinearVerified_.load(std::memory_order_acquire));

        if ((isColorMixRes2D || (isColorMixMode && !localNeedSample)) && fmt.colorPickupOnly) {
            if (fmt.samplerEnabled) {
                if (void* sampler = Load<void*>(ctx, 0x20)) {
                    Store<uint32_t>(sampler, 0x28, Load<uint32_t>(sampler, 0x28) + 1u);
                }
            }
            ReleaseDabStagedLocked(/*unpinIfPoolClean=*/false);
            if (ctx) activeVramCtx_.store(reinterpret_cast<uintptr_t>(ctx), std::memory_order_release);
            colorMix_.RecordShortCircuitTelemetry(colorMixSnap.st.paintMode, colorMixSnap.st.flags);
            return true;
        }

        struct VerifyM2Tile {
            size_t tileIdx;
            size_t offset;
            uint32_t verifyRows;
        };
        std::vector<VerifyM2Tile> verifyTiles;
        std::vector<BrushLabVram::Pixel16> verifyBefore;
        std::vector<uint32_t> verifyUnderlay;
        uint64_t verifyTotalPx = 0;
        if (needFirstVerify) {
            try {
                if (dirtySlots_.load(std::memory_order_acquire) > 0 ||
                    pendingAsyncDabs_.load(std::memory_order_acquire) > 0) {
                    WorkerRequest preFlush{};
                    preFlush.op = WorkerOp::FlushAllKeepResident;
                    if (!ExecOnWorkerLocked(preFlush)) return false;
                }
                for (size_t ti = 0; ti < dabWetM2Tiles_.size() && verifyTotalPx < 65536; ++ti) {
                    const auto& t = dabWetM2Tiles_[ti];
                    const uint32_t w = t.desc.width;
                    if (!w || !t.desc.height) continue;
                    const uint32_t maxRows = static_cast<uint32_t>((65536 - verifyTotalPx) / w);
                    const uint32_t rowsToCheck = (std::min)(t.desc.height, maxRows);
                    if (!rowsToCheck) break;
                    verifyTiles.push_back({ti, verifyBefore.size(), rowsToCheck});
                    const int32_t locX0 = t.desc.clipX - t.key.tileL;
                    const int32_t locY0 = t.desc.clipY - t.key.tileT;
                    const bool hasU = t.hasUnderlay && t.underlayHost.alphaData && t.underlayHost.colorData;
                    const int32_t uLocX0 = hasU ? (t.desc.clipX - t.underlayKey.tileL) : 0;
                    const int32_t uLocY0 = hasU ? (t.desc.clipY - t.underlayKey.tileT) : 0;
                    const size_t uStep = hasU ? static_cast<size_t>(t.underlayHost.colorStep) : 4u;
                    for (uint32_t dy = 0; dy < rowsToCheck; ++dy) {
                        const auto* aRow = reinterpret_cast<const uint16_t*>(
                            t.host.alphaData + size_t(locY0 + int32_t(dy)) * size_t(t.host.alphaPitch)) + locX0;
                        const auto* cRow = reinterpret_cast<const uint16_t*>(
                            t.host.colorData + size_t(locY0 + int32_t(dy)) * size_t(t.host.colorPitch)) + size_t(locX0) * 4u;
                        const uint8_t* uARow = hasU
                            ? (t.underlayHost.alphaData + size_t(uLocY0 + int32_t(dy)) * size_t(t.underlayHost.alphaPitch) + size_t(uLocX0))
                            : nullptr;
                        const uint8_t* uCRow = hasU
                            ? (t.underlayHost.colorData + size_t(uLocY0 + int32_t(dy)) * size_t(t.underlayHost.colorPitch) + size_t(uLocX0) * uStep)
                            : nullptr;
                        for (uint32_t dx = 0; dx < w; ++dx) {
                            const size_t ci = size_t(dx) * 4u;
                            BrushLabVram::Pixel16 p{};
                            p.alphaMask = uint32_t(aRow[dx]);
                            p.bg = uint32_t(cRow[ci + 0u]) | (uint32_t(cRow[ci + 1u]) << 16);
                            p.rx = uint32_t(cRow[ci + 2u]) | (uint32_t(cRow[ci + 3u]) << 16);
                            verifyBefore.push_back(p);
                            uint32_t uPx = 0u;
                            if (uARow && uARow[dx]) {
                                const uint8_t* uc = uCRow + size_t(dx) * uStep;
                                uPx = uint32_t(uARow[dx]) | (uint32_t(uc[0]) << 8) |
                                      (uint32_t(uc[1]) << 16) | (uint32_t(uc[2]) << 24);
                            }
                            verifyUnderlay.push_back(uPx);
                        }
                    }
                    verifyTotalPx += uint64_t(w) * uint64_t(rowsToCheck);
                }
            } catch (...) {
                return false;
            }
        }

        // Native Wet M2: Production displacement-cadence sampling (Channel A policy: gentle 0.08*D clamped
        // [1.5, 8.0] px, <=15 skips, forced real sample on initial/pickup/0x2c!=0; INI NativeWetCadence=0 disables).
        void* m2SamplerPtr = fmt.samplerEnabled ? Load<void*>(ctx, 0x20) : nullptr;
        const bool allowM2Cadence = ((!mockMode_ && nativeWetCadenceEnabled_.load(std::memory_order_acquire)) ||
                                     nativeWetCadenceTestOverride_.load(std::memory_order_acquire)) &&
                                    !isColorMixMode && !needFirstVerify && !fmt.colorPickupOnly;
        bool skipM2Sampler = false;
        if (allowM2Cadence && fmt.samplerEnabled && m2SamplerPtr &&
            nativeM2Cadence_.valid && nativeM2Cadence_.ctx == ctx &&
            nativeM2Cadence_.lastDelta.count > 0u &&
            SafeLoadI32(m2SamplerPtr, 0x2c) == 0 &&
            nativeM2Cadence_.skipped < 15u) {
            const double stepPx = (std::max)(1.5, (std::min)(8.0, localCurDiam * 0.08));
            const double dx = localCurCx - nativeM2Cadence_.lastX;
            const double dy = localCurCy - nativeM2Cadence_.lastY;
            if ((dx * dx + dy * dy) < (stepPx * stepPx)) {
                skipM2Sampler = true;
                for (auto& t : dabWetM2Tiles_) {
                    t.desc.samplerEnabled = 0u;
                }
            }
        }

        const uint32_t uCap = underlayPoolMaxSlots_.load(std::memory_order_acquire);
        bool allUnderlayCached = (uCap > 32u) && (hostUnderlayMirroredKeys_.size() * 2u + 32u < uCap);
        if (allUnderlayCached) {
            for (const auto& t : dabWetM2Tiles_) {
                if (t.hasUnderlay && t.underlayHost.alphaData && t.underlayHost.colorData &&
                    t.underlayKey.width && t.underlayKey.height) {
                    // P0-1: Verify BOTH geometric key AND exact PagedBlock identity (blocks CoW-swapped false hit!).
                    const auto it = hostUnderlayMirroredKeys_.find(t.underlayKey);
                    if (it == hostUnderlayMirroredKeys_.end() || it->second != t.underlayHost.pagedBlock) {
                        allUnderlayCached = false;
                        break;
                    }
                }
            }
        }
        const bool canAsyncM2 = !needFirstVerify && !fmt.colorPickupOnly && allUnderlayCached &&
                                ((isColorMixMode && !localNeedSample) ||
                                 (!isColorMixMode && (!fmt.samplerEnabled || skipM2Sampler)));

        for (const auto& t : dabWetM2Tiles_) {
            RecordVramWetStrokeTileLocked(t.key, t.host.EffectiveAlphaBlock(), t.host.wetBlock);
        }

        WorkerRequest req{};
        bool submitted = false;
        if (canAsyncM2) {
            submitted = EnqueueAsyncWetLocked(AsyncPacketKind::WetM2);
        } else {
            const auto& tipPixelsRef = ActiveDabTipPixels();
            req.op = WorkerOp::SubmitWetM2;
            req.tipId = dabTipHash_;
            req.tipW = static_cast<uint32_t>(dabSourceW_);
            req.tipH = static_cast<uint32_t>(dabSourceH_);
            req.tipPixels = &tipPixelsRef;
            req.paperId = dabPaperHash_;
            req.paperW = (dabPaperW_ > 0 && dabPaperH_ > 0) ? static_cast<uint32_t>(dabPaperW_) : 1u;
            req.paperH = (dabPaperW_ > 0 && dabPaperH_ > 0) ? static_cast<uint32_t>(dabPaperH_) : 1u;
            req.paperPixels = &dabPaperPixels_;
            req.maskId = dabMaskId_;
            req.maskWords = dabMaskParams_.enabled ? &dabMaskWords_ : nullptr;
            req.maskParams = dabMaskParams_;
            req.wetM2Tiles = &dabWetM2Tiles_;
            submitted = ExecOnWorkerLocked(req);
            if (submitted) {
                MirrorGpuTipResident(dabTipHash_, tipPixelsRef.size());
                MirrorGpuPaperResident(dabPaperHash_, req.paperW, req.paperH);
                if (uCap > 32u) {
                    for (const auto& t : dabWetM2Tiles_) {
                        if (t.hasUnderlay && t.underlayHost.alphaData && t.underlayHost.colorData &&
                            t.underlayKey.width && t.underlayKey.height &&
                            (hostUnderlayMirroredKeys_.find(t.underlayKey) != hostUnderlayMirroredKeys_.end() ||
                             hostUnderlayMirroredKeys_.size() * 2u + 32u < uCap)) {
                            hostUnderlayMirroredKeys_[t.underlayKey] = t.underlayHost.pagedBlock;
                        }
                    }
                }
            }
        }
        ReleaseDabStagedLocked(!submitted);
        if (!submitted) return false;
        if (ctx) activeVramCtx_.store(reinterpret_cast<uintptr_t>(ctx), std::memory_order_release);

        dabsSubmitted_.fetch_add(1, std::memory_order_relaxed);
        dabs2DSubmitted_.fetch_add(1, std::memory_order_relaxed);
        if (isQuad) dabs2DQuadSubmitted_.fetch_add(1, std::memory_order_relaxed);
        wetM2Dabs_.fetch_add(1, std::memory_order_relaxed);
        if (isPerceptual) wetM2PerceptualDabs_.fetch_add(1, std::memory_order_relaxed);
        pixelsAccepted_.fetch_add(totalDabPixels, std::memory_order_relaxed);
        RecordFormatCounters(fmt.tipMode, fmt.nonHq, fmt.hasMask);
        BrushLabTelemetry::NotifyActivity();

        if (needFirstVerify) {
            if (!fmt.colorPickupOnly) {
                WorkerRequest flushReq{};
                flushReq.op = WorkerOp::FlushAllKeepResident;
                if (!ExecOnWorkerLocked(flushReq)) return false;
                RecordFlushQpc();
            }

            const auto& tipRef = ActiveDabTipPixels();
            BrushLabVram::SamplerAccumDelta expSampler{};
            bool allExact = true;
            for (const auto& vt : verifyTiles) {
                const auto& t = dabWetM2Tiles_[vt.tileIdx];
                const auto& d = t.desc;
                const int32_t locX0 = d.clipX - t.key.tileL;
                const int32_t locY0 = d.clipY - t.key.tileT;
                size_t cursor = vt.offset;
                for (uint32_t dy = 0; dy < vt.verifyRows; ++dy) {
                    auto* aRow = reinterpret_cast<uint16_t*>(
                        t.host.alphaData + size_t(locY0 + int32_t(dy)) * size_t(t.host.alphaPitch)) + locX0;
                    auto* cRow = reinterpret_cast<uint16_t*>(
                        t.host.colorData + size_t(locY0 + int32_t(dy)) * size_t(t.host.colorPitch)) + size_t(locX0) * 4u;
                    for (uint32_t dx = 0; dx < d.width; ++dx) {
                        const auto exp = ComputeWetM2Pixel(
                            tipRef, dabPaperPixels_, dabMaskParams_, dabMaskWords_,
                            d, dx, dy, verifyBefore[cursor], verifyUnderlay[cursor], &expSampler);
                        ++cursor;
                        const uint16_t expA = static_cast<uint16_t>(exp.alphaMask & 0xFFFFu);
                        const uint16_t expB = static_cast<uint16_t>(exp.bg & 0xFFFFu);
                        const uint16_t expG = static_cast<uint16_t>(exp.bg >> 16);
                        const uint16_t expR = static_cast<uint16_t>(exp.rx & 0xFFFFu);
                        const uint16_t expX = static_cast<uint16_t>(exp.rx >> 16);
                        const size_t ci = size_t(dx) * 4u;
                        if (aRow[dx] != expA ||
                            cRow[ci + 0u] != expB || cRow[ci + 1u] != expG ||
                            cRow[ci + 2u] != expR || cRow[ci + 3u] != expX) {
                            allExact = false;
                            aRow[dx] = expA;
                            cRow[ci + 0u] = expB;
                            cRow[ci + 1u] = expG;
                            cRow[ci + 2u] = expR;
                            cRow[ci + 3u] = expX;
                        }
                    }
                }
            }
            if (allExact && verifyTotalPx == totalDabPixels && fmt.samplerEnabled) {
                if (req.samplerDelta.sumA != expSampler.sumA ||
                    req.samplerDelta.sumR != expSampler.sumR ||
                    req.samplerDelta.sumG != expSampler.sumG ||
                    req.samplerDelta.sumB != expSampler.sumB ||
                    req.samplerDelta.count != expSampler.count) {
                    allExact = false;
                }
            }
            if (!allExact) {
                WorkerRequest evictAll{};
                evictAll.op = WorkerOp::FlushAllAndEvict;
                ExecOnWorkerLocked(evictAll);
                TripFault(14u);
                return false;
            }
            if (isPerceptual) firstWetM2PerceptualVerified_.store(true, std::memory_order_release);
            else firstWetM2LinearVerified_.store(true, std::memory_order_release);
        }

        // Write back the exact 36-byte GPU sampler reduction into CSP's ctx+0x20 color sampler!
        // CRITICAL (CSP 5.2.1 @ 0x2788e70 / 0x26ae36f / 0x26b366d): SamplerFinalize returns 0 whenever
        // sampler->count == 0, which causes CSP's stroke loop to set colorPickupOnly=1 on the NEXT dab
        // (skipping pixel output completely!). On non-cadence ColorMix dabs where we skip the synchronous GPU
        // Map(READ) stall, increment sampler->count (+1 with sumA=0 -> fast branch 0x2788ecc -> returns 1!).
        if (fmt.samplerEnabled) {
            if (void* sampler = m2SamplerPtr) {
                if (!isColorMixMode) {
                    const auto& delta = skipM2Sampler ? nativeM2Cadence_.lastDelta : req.samplerDelta;
                    Store<uint64_t>(sampler, 0x08, Load<uint64_t>(sampler, 0x08) + delta.sumA);
                    Store<uint64_t>(sampler, 0x10, Load<uint64_t>(sampler, 0x10) + delta.sumR);
                    Store<uint64_t>(sampler, 0x18, Load<uint64_t>(sampler, 0x18) + delta.sumG);
                    Store<uint64_t>(sampler, 0x20, Load<uint64_t>(sampler, 0x20) + delta.sumB);
                    Store<uint32_t>(sampler, 0x28, Load<uint32_t>(sampler, 0x28) + delta.count);
                } else if (localNeedSample) {
                    const uint32_t addCnt = (!fmt.colorPickupOnly && req.samplerDelta.count == 0u)
                        ? 1u : req.samplerDelta.count;
                    Store<uint64_t>(sampler, 0x08, Load<uint64_t>(sampler, 0x08) + req.samplerDelta.sumA);
                    Store<uint64_t>(sampler, 0x10, Load<uint64_t>(sampler, 0x10) + req.samplerDelta.sumR);
                    Store<uint64_t>(sampler, 0x18, Load<uint64_t>(sampler, 0x18) + req.samplerDelta.sumG);
                    Store<uint64_t>(sampler, 0x20, Load<uint64_t>(sampler, 0x20) + req.samplerDelta.sumB);
                    Store<uint32_t>(sampler, 0x28, Load<uint32_t>(sampler, 0x28) + addCnt);
                } else {
                    Store<uint32_t>(sampler, 0x28, Load<uint32_t>(sampler, 0x28) + 1u);
                }
            }
            if (!isColorMixMode) {
                if (skipM2Sampler) {
                    ++nativeM2Cadence_.skipped;
                    wetSamplerCadenceSkips_.fetch_add(1, std::memory_order_relaxed);
                } else {
                    nativeM2Cadence_.ctx = ctx;
                    nativeM2Cadence_.lastX = localCurCx;
                    nativeM2Cadence_.lastY = localCurCy;
                    nativeM2Cadence_.skipped = 0;
                    nativeM2Cadence_.valid = true;
                    nativeM2Cadence_.lastDelta = req.samplerDelta;
                }
            }
        }
        colorMix_.OnWetM2Committed(
            colorMixSnap, isColorMixMode, isColorMixRes2D,
            fmt.colorPickupOnly, fmt.maxMode,
            CtxLoad<uint32_t>(ctx, 0x1e4), fmt.targetAlpha,
            fmt.mainR8, fmt.mainG8, fmt.mainB8,
            fmt.paintAmt, fmt.liveParams280,
            fmt.samplerBrightness, req.samplerDelta, gInStrokeFlushFinish);

        if (lastRefusedWetCtx_.load(std::memory_order_relaxed) == ctx) {
            lastRefusedWetCtx_.store(nullptr, std::memory_order_release);
        }
        if (!needFirstVerify && !fmt.colorPickupOnly) {
            MaybeDisplayPaceFlushLocked(true);
        }
        return true;
    }

    template <class FillOriginsFn>
    bool ExecuteWetM2Dab2D(void* ctx, const WetM2FormatInfo& fmt, bool isQuad,
                           int32_t origCL, int32_t origCT,
                           int32_t cL, int32_t cT, int32_t cR, int32_t cB,
                           int32_t tipW, int32_t tipH,
                           const BrushLabVram::DabWetM2Desc& baseDesc,
                           FillOriginsFn&& fillTileOrigins) noexcept {
        // Early Scheme 1 non-cadence colorPickupOnly short-circuit BEFORE tile seeks / Pin / 36 B Map(READ).
        // Dab 0 (!exact_.valid) and cadence ticks keep baseDesc.samplerEnabled == 1 and run real GPU sampling.
        if (fmt.colorPickupOnly && baseDesc.colorMixPaintMode != 0u && baseDesc.samplerEnabled == 0u) {
            if (fmt.samplerEnabled) {
                if (void* sampler = Load<void*>(ctx, 0x20)) {
                    Store<uint32_t>(sampler, 0x28, Load<uint32_t>(sampler, 0x28) + 1u);
                }
            }
            if (ctx) activeVramCtx_.store(reinterpret_cast<uintptr_t>(ctx), std::memory_order_release);
            colorMix_.RecordPickupShortCircuit();
            return true;
        }
        DabStageLeaseGuard stageLease(*this);
        if (!stageLease.owned || !dabRows_.empty() || !calls_.readerApi.seek) return false;
        void* underlayReader = Load<void*>(ctx, 0x140);
        void* alphaReader = Load<void*>(ctx, 0x148);
        void* colorReader = Load<void*>(ctx, 0x150);
        if (!underlayReader || !alphaReader || !colorReader) return false;

        const bool textured = CtxLoad<int32_t>(ctx, 0x1e8) != 0;
        const void* tex = textured ? Load<void*>(ctx, 0x38) : nullptr;
        if (textured && !AcceptsGpuPaperTexture(tex, cL, cR - 1)) return false;

        void* alphaImg = reinterpret_cast<void*>(SafeLoadPtr(alphaReader, 8));
        void* colorImg = reinterpret_cast<void*>(SafeLoadPtr(colorReader, 8));
        void* underlayImg = reinterpret_cast<void*>(SafeLoadPtr(underlayReader, 8));
        if (!alphaImg || !colorImg || !underlayImg) return false;
        if (underlayImg == alphaImg || underlayImg == colorImg) return false;
        if (SafeLoadI32(alphaReader, 0x10) != 1 || SafeLoadI32(alphaReader, 0x14) != 1 ||
            SafeLoadI32(colorReader, 0x10) != 1 || SafeLoadI32(colorReader, 0x14) != 1) {
            return false;
        }
        const int32_t uMode = SafeLoadI32(underlayReader, 0x10);
        if ((uMode != 0 && uMode != 1) || SafeLoadI32(underlayReader, 0x14) != 1) return false;

        const uintptr_t alphaTrBegin = SafeLoadPtr(alphaImg, 0x100);
        const uintptr_t colorTrBegin = SafeLoadPtr(colorImg, 0x100);
        const uintptr_t underlayTrBegin = SafeLoadPtr(underlayImg, 0x100);
        if (!alphaTrBegin || !colorTrBegin || !underlayTrBegin) return false;

        struct EligibleGuard {
            bool prev;
            EligibleGuard() noexcept : prev(gInVramDabEligible) { gInVramDabEligible = true; }
            ~EligibleGuard() noexcept { gInVramDabEligible = prev; }
        } eligibleGuard;

        std::vector<uintptr_t> newlyPinned;
        std::vector<uintptr_t> tempUnderlayPins;
        auto releaseTempUnderlayPins = [&]() noexcept {
            for (uintptr_t blk : tempUnderlayPins) {
                CallUnpinInternal(blk);
            }
            tempUnderlayPins.clear();
        };
        auto rollbackOnRefuse = [&]() noexcept {
            releaseTempUnderlayPins();
            if (!newlyPinned.empty() || !dabLocalPinned_.empty()) {
                std::lock_guard<std::mutex> hl(hostMutex_);
                for (uintptr_t blk : newlyPinned) {
                    UnpinSingleBlockLocked(blk, true);
                }
                dabStagedBlocks_.clear();
            }
            newlyPinned.clear();
            ResetDabState();
        };

        auto isPow2TileDim = [](int32_t v) noexcept -> bool {
            return v >= 16 && v <= 256 && (v & (v - 1)) == 0;
        };
        auto packTileKey = [](int32_t tileL, int32_t tileT) noexcept -> uint64_t {
            return (uint64_t(static_cast<uint32_t>(tileL)) << 32) | uint64_t(static_cast<uint32_t>(tileT));
        };

        const bool isPerceptual = (fmt.perceptualMode == 1u || fmt.samplerPerceptual == 1u || fmt.tipPerceptual);
        std::vector<std::pair<uint64_t, StrokeWetM2TileDirEntry>> pendingDirInserts;
        std::vector<uint64_t> pendingPinEpochKeys;
        for (int attempt = 0; attempt < 2; ++attempt) {
            newlyPinned.clear();
            releaseTempUnderlayPins();
            pendingDirInserts.clear();
            pendingPinEpochKeys.clear();
            const uint64_t dirEpochStart = strokeDirEpoch_.load(std::memory_order_acquire);
            const uint64_t pinEpochStart = strokePinEpoch_.load(std::memory_order_acquire);
            const bool verifiedYet = isPerceptual
                ? firstWetM2PerceptualVerified_.load(std::memory_order_acquire)
                : firstWetM2LinearVerified_.load(std::memory_order_acquire);
            const bool allowDirCache = (attempt == 0) && (verifiedYet || baseDesc.colorMixPaintMode != 0u);
            if (!allowDirCache ||
                strokeWetM2DirCachedEpoch_ != dirEpochStart ||
                strokeWetM2DirAlphaImg_ != alphaImg ||
                strokeWetM2DirColorImg_ != colorImg ||
                strokeWetM2DirUnderlayImg_ != underlayImg ||
                strokeWetM2DirAlphaTrBegin_ != alphaTrBegin ||
                strokeWetM2DirColorTrBegin_ != colorTrBegin ||
                strokeWetM2DirUnderlayTrBegin_ != underlayTrBegin) {
                strokeWetM2TileDir_.clear();
                strokeWetM2DirCachedEpoch_ = dirEpochStart;
                strokeWetM2DirAlphaImg_ = alphaImg;
                strokeWetM2DirColorImg_ = colorImg;
                strokeWetM2DirUnderlayImg_ = underlayImg;
                strokeWetM2DirAlphaTrBegin_ = alphaTrBegin;
                strokeWetM2DirColorTrBegin_ = colorTrBegin;
                strokeWetM2DirUnderlayTrBegin_ = underlayTrBegin;
                InitCanonicalTileGridDim(alphaImg, strokeWetM2DirTileW_, strokeWetM2DirTileH_);
            }

            bool usedCachedTile = false;
            bool usedFastPinnedTile = false;
            bool repinRaceRetry = false;
            try {
                ResetDabState();
                dabContext_ = ctx;
                dabNonHq_ = fmt.nonHq;
                dabHasMask_ = fmt.hasMask;

                if (fmt.hasMask) {
                    if (!ReadMaskSlice(ctx, cL, cT, cR, cB, dabMaskParams_, dabMaskWords_, dabMaskId_)) {
                        rollbackOnRefuse();
                        return false;
                    }
                }

                uint64_t totalPixels = 0;
                uint32_t tilesVisited = 0;
                for (int32_t ty = cT; ty < cB; ) {
                    int32_t bandBottom = cB;
                    for (int32_t tx = cL; tx < cR; ) {
                        if (++tilesVisited > maxDabTiles_) {
                            dab2DRefusedTileLimit_.fetch_add(1, std::memory_order_relaxed);
                            rollbackOnRefuse();
                            return false;
                        }

                        HostOutputTile at{};
                        HostWetColorTile ct{};
                        HostUnderlayTile ut{};
                        bool dirHit = false;
                        uint64_t dirEntryPinnedEpoch = 0;
                        uint64_t dirEntryKey = 0;
                        if (allowDirCache && strokeWetM2DirTileW_ > 0 && strokeWetM2DirTileH_ > 0 && !strokeWetM2TileDir_.empty()) {
                            const int32_t alignedL = tx & ~(strokeWetM2DirTileW_ - 1);
                            const int32_t alignedT = ty & ~(strokeWetM2DirTileH_ - 1);
                            const uint64_t k = packTileKey(alignedL, alignedT);
                            auto it = strokeWetM2TileDir_.find(k);
                            if (it != strokeWetM2TileDir_.end()) {
                                const auto& ent = it->second;
                                const bool underlayStillValid = ent.underlay.hasData
                                    ? (SafeLoadPtr(ent.underlay.blockHandle, 0) == ent.underlay.pagedBlock &&
                                       SafeLoadPtr(ent.underlay.blockHandle, 8) == ent.underlay.ctrlBlock)
                                    : !ImageHasTileAt(underlayImg, tx, ty);
                                if (tx >= ent.alpha.l && tx < ent.alpha.r && ty >= ent.alpha.t && ty < ent.alpha.b &&
                                    underlayStillValid &&
                                    SafeVerifyWetTilePin(ent.alpha.blockHandle, ent.alpha.pagedBlock, ent.alpha.ctrlBlock,
                                                         ent.color.blockHandle, ent.color.pagedBlock, ent.color.ctrlBlock)) {
                                    at = ent.alpha;
                                    ct = ent.color;
                                    ut = ent.underlay;
                                    dirHit = true;
                                    dirEntryPinnedEpoch = ent.pinnedEpoch;
                                    dirEntryKey = k;
                                    usedCachedTile = true;
                                    strokeDirHits_.fetch_add(1, std::memory_order_relaxed);
                                } else {
                                    strokeWetM2TileDir_.erase(it);
                                }
                            }
                        }

                        if (!dirHit) {
                            strokeDirMisses_.fetch_add(1, std::memory_order_relaxed);
                            if (calls_.readerApi.seek(alphaReader, tx, ty) != 1 ||
                                !at.Read(alphaReader, false, tx, tx, ty) ||
                                at.sharedUses != 1) {
                                rollbackOnRefuse();
                                return false;
                            }
                            if (calls_.readerApi.seek(colorReader, tx, ty) != 1 ||
                                !ct.Read(colorReader, tx, ty) ||
                                ct.sharedUses != 1 ||
                                ct.l != at.l || ct.t != at.t || ct.r != at.r || ct.b != at.b) {
                                rollbackOnRefuse();
                                return false;
                            }
                            const int32_t uFound = calls_.readerApi.seek(underlayReader, tx, ty);
                            if (!ut.Read(underlayReader, uFound, tx, ty)) {
                                rollbackOnRefuse();
                                return false;
                            }
                        }

                        const int32_t subR = (std::min)(cR, (std::min)(at.r, ut.r));
                        const int32_t subB = (std::min)(cB, (std::min)(at.b, ut.b));
                        if (subR <= tx || subB <= ty) {
                            rollbackOnRefuse();
                            return false;
                        }
                        bandBottom = (std::min)(bandBottom, subB);

                        if (!dabSourceReady_) {
                            if (!InitDabSourceSpans(ctx, tex, at.image, ct.image, at.span, ct.span, fmt.tipMode)) {
                                rollbackOnRefuse();
                                return false;
                            }
                            if (dabSourceW_ != tipW || dabSourceH_ != tipH ||
                                (!dabSourceIsFlat_ && dabSourceImage_ == underlayImg)) {
                                rollbackOnRefuse();
                                return false;
                            }
                        } else {
                            if (TipAliasesOutput(at.span, ct.span)) {
                                rollbackOnRefuse();
                                return false;
                            }
                            if (dabPaperData_) {
                                const auto paperSpan = Span(dabPaperData_, size_t(dabPaperH_) * size_t(dabPaperPitch_));
                                if (Overlap(at.span, paperSpan) || Overlap(ct.span, paperSpan)) {
                                    rollbackOnRefuse();
                                    return false;
                                }
                            }
                        }

                        // Hold temporary read-pin on populated read-only underlay block during synchronous SubmitWetM2.
                        if (ut.hasData && ut.pagedBlock &&
                            std::find(tempUnderlayPins.begin(), tempUnderlayPins.end(), ut.pagedBlock) == tempUnderlayPins.end()) {
                            void* uPtr = CallPinForReadInternal(ut.blockHandle);
                            if (!uPtr || uPtr != ut.data) {
                                if (uPtr) CallUnpinInternal(ut.pagedBlock);
                                rollbackOnRefuse();
                                return false;
                            }
                            tempUnderlayPins.push_back(ut.pagedBlock);
                        }

                        const bool needEnsurePin = !dirHit || (dirEntryPinnedEpoch != pinEpochStart);
                        if (needEnsurePin) {
                            const bool needPinC = std::find(dabLocalPinned_.begin(), dabLocalPinned_.end(), ct.pagedBlock) == dabLocalPinned_.end();
                            const bool needPinA = (at.pagedBlock != ct.pagedBlock) &&
                                (std::find(dabLocalPinned_.begin(), dabLocalPinned_.end(), at.pagedBlock) == dabLocalPinned_.end());
                            if (needPinC || needPinA) {
                                bool pinOk = true;
                                {
                                    std::lock_guard<std::mutex> hl(hostMutex_);
                                    auto ensurePinned = [&](void* bh, uintptr_t block, const void* expectedRaw) -> bool {
                                        if (pinnedBlocks_.find(block) == pinnedBlocks_.end()) {
                                            void* ptr = CallPinForReadInternal(bh);
                                            if (!ptr || ptr != expectedRaw) {
                                                if (ptr) CallUnpinInternal(block);
                                                return false;
                                            }
                                            pinnedBlocks_.insert(block);
                                            newlyPinned.push_back(block);
                                            UpdatePinnedCountLocked();
                                        }
                                        dabStagedBlocks_.insert(block);
                                        return true;
                                    };
                                    if (needPinC) {
                                        if (!ensurePinned(ct.blockHandle, ct.pagedBlock, ct.data)) pinOk = false;
                                        else dabLocalPinned_.push_back(ct.pagedBlock);
                                    }
                                    if (pinOk && needPinA) {
                                        if (!ensurePinned(at.blockHandle, at.pagedBlock, at.data)) pinOk = false;
                                        else dabLocalPinned_.push_back(at.pagedBlock);
                                    }
                                    if (!pinOk && dirHit) {
                                        for (uintptr_t blk : newlyPinned) {
                                            UnpinSingleBlockLocked(blk, true);
                                        }
                                        dabStagedBlocks_.clear();
                                        repinRaceRetry = true;
                                    }
                                }
                                if (repinRaceRetry) break;
                                if (!pinOk) {
                                    rollbackOnRefuse();
                                    return false;
                                }
                            }
                            if (dirHit) {
                                pendingPinEpochKeys.push_back(dirEntryKey);
                                strokeDirB1Repins_.fetch_add(1, std::memory_order_relaxed);
                            } else {
                                const int32_t tw = at.r - at.l;
                                const int32_t th = at.b - at.t;
                                if (strokeWetM2DirTileW_ == 0 && isPow2TileDim(tw) && (at.l & (tw - 1)) == 0) {
                                    strokeWetM2DirTileW_ = tw;
                                }
                                if (strokeWetM2DirTileH_ == 0 && isPow2TileDim(th) && (at.t & (th - 1)) == 0) {
                                    strokeWetM2DirTileH_ = th;
                                }
                                if (strokeWetM2DirTileW_ > 0 && strokeWetM2DirTileH_ > 0 &&
                                    (at.l & (strokeWetM2DirTileW_ - 1)) == 0 && (at.t & (strokeWetM2DirTileH_ - 1)) == 0 &&
                                    ut.l <= at.l && ut.t <= at.t && ut.r >= at.r && ut.b >= at.b) {
                                    pendingDirInserts.push_back({packTileKey(at.l, at.t), StrokeWetM2TileDirEntry{at, ct, ut, 0ULL}});
                                }
                            }
                        } else {
                            usedFastPinnedTile = true;
                        }

                        BrushLabVram::SingleTileWetM2 job{};
                        job.key = {
                            reinterpret_cast<uintptr_t>(at.image),
                            reinterpret_cast<uintptr_t>(ct.image),
                            at.l, at.t,
                            static_cast<uint32_t>(at.r - at.l),
                            static_cast<uint32_t>(at.b - at.t)
                        };
                        job.host.alphaData = const_cast<uint8_t*>(static_cast<const uint8_t*>(at.data));
                        job.host.alphaPitch = at.pitch;
                        job.host.colorData = const_cast<uint8_t*>(static_cast<const uint8_t*>(ct.data)) + ct.colorPlane;
                        job.host.colorPitch = ct.colorPitch;
                        job.host.wetBlock = ct.pagedBlock;
                        job.host.alphaBlock = (at.pagedBlock != ct.pagedBlock) ? at.pagedBlock : 0u;
                        job.host.maskData = nullptr;
                        job.host.maskBlock = 0u;

                        if (ut.hasData) {
                            job.hasUnderlay = true;
                            job.underlayKey = {
                                reinterpret_cast<uintptr_t>(ut.image),
                                ut.l, ut.t,
                                static_cast<uint32_t>(ut.r - ut.l),
                                static_cast<uint32_t>(ut.b - ut.t)
                            };
                            job.underlayHost.alphaData = static_cast<const uint8_t*>(ut.data);
                            job.underlayHost.alphaPitch = ut.alphaPitch;
                            job.underlayHost.colorData = static_cast<const uint8_t*>(ut.data) + ut.colorPlane;
                            job.underlayHost.colorPitch = ut.colorPitch;
                            job.underlayHost.colorStep = ut.colorStep;
                            job.underlayHost.pagedBlock = ut.pagedBlock;
                            // P0-1: Align gen with HandleStrokeToLayerGpuImpl (kImmutableUnderlayGen=1u)
                            // so WetM2 and GPU StrokeToLayer share VramUnderlayPool slots with 0 ping-pong!
                            job.underlayHost.gen = kImmutableUnderlayGen;
                        }

                        job.desc = baseDesc;
                        int32_t jobSubT = ty;
                        FillExactShrunkOrigins(origCL, origCT, at.l, at.t, tx, jobSubT, fmt.nonHq, job.desc, fillTileOrigins);
                        job.desc.clipX = tx;
                        job.desc.clipY = jobSubT;
                        job.desc.width = static_cast<uint32_t>(subR - tx);
                        job.desc.height = static_cast<uint32_t>(subB - jobSubT);
                        job.desc.tipW = static_cast<uint32_t>(tipW);
                        job.desc.tipH = static_cast<uint32_t>(tipH);
                        job.desc.paperW = dabPaperW_;
                        job.desc.paperH = dabPaperH_;
                        job.desc.maskEnabled = dabMaskParams_.enabled;
                        job.desc.maskStrideWords = dabMaskParams_.strideWords;
                        job.desc.maskBaseX = dabMaskParams_.baseX;
                        job.desc.maskBaseY = dabMaskParams_.baseY;
                        job.desc.maskWidthPx = dabMaskParams_.widthPx;
                        job.desc.maskHeightPx = dabMaskParams_.heightPx;

                        dabWetM2Tiles_.push_back(job);
                        totalPixels += uint64_t(job.desc.width) * uint64_t(job.desc.height);
                        tx = subR;
                    }
                    if (repinRaceRetry) break;
                    if (bandBottom <= ty) {
                        rollbackOnRefuse();
                        return false;
                    }
                    ty = bandBottom;
                }

                if (repinRaceRetry) {
                    releaseTempUnderlayPins();
                    newlyPinned.clear();
                    pendingDirInserts.clear();
                    pendingPinEpochKeys.clear();
                    ResetDabState();
                    strokeWetM2TileDir_.clear();
                    strokeDirRetries_.fetch_add(1, std::memory_order_relaxed);
                    continue;
                }

                if (dabWetM2Tiles_.empty()) {
                    rollbackOnRefuse();
                    return false;
                }

                bool retryNeeded = false;
                bool ok = false;
                {
                    std::lock_guard<std::mutex> hl(hostMutex_);
                    if ((usedCachedTile && strokeDirEpoch_.load(std::memory_order_acquire) != dirEpochStart) ||
                        (usedFastPinnedTile && strokePinEpoch_.load(std::memory_order_acquire) != pinEpochStart)) {
                        for (uintptr_t blk : newlyPinned) {
                            UnpinSingleBlockLocked(blk, true);
                        }
                        dabStagedBlocks_.clear();
                        retryNeeded = true;
                    } else {
                        ok = CommitWetM2Locked(ctx, fmt, isQuad, totalPixels);
                    }
                }
                releaseTempUnderlayPins();
                if (retryNeeded) {
                    newlyPinned.clear();
                    pendingDirInserts.clear();
                    pendingPinEpochKeys.clear();
                    ResetDabState();
                    strokeWetM2TileDir_.clear();
                    strokeDirRetries_.fetch_add(1, std::memory_order_relaxed);
                    continue;
                }
                if (ok) {
                    if ((verifiedYet || baseDesc.colorMixPaintMode != 0u) && strokeDirEpoch_.load(std::memory_order_acquire) == dirEpochStart) {
                        const uint64_t postPinEpoch =
                            (strokePinEpoch_.load(std::memory_order_acquire) == pinEpochStart) ? pinEpochStart : 0ULL;
                        for (uint64_t k : pendingPinEpochKeys) {
                            auto it = strokeWetM2TileDir_.find(k);
                            if (it != strokeWetM2TileDir_.end()) it->second.pinnedEpoch = postPinEpoch;
                        }
                        if (!pendingDirInserts.empty() &&
                            strokeWetM2TileDir_.size() + pendingDirInserts.size() <= 4096) {
                            for (auto& kv : pendingDirInserts) {
                                kv.second.pinnedEpoch = postPinEpoch;
                                strokeWetM2TileDir_[kv.first] = kv.second;
                                WatchStrokeDirBlock(kv.second.alpha.pagedBlock);
                                WatchStrokeDirBlock(kv.second.color.pagedBlock);
                                if (kv.second.underlay.hasData) WatchStrokeDirBlock(kv.second.underlay.pagedBlock);
                            }
                        }
                    }
                    RectUnionInPlace(ctx, cL, cT, cR, cB);
                    ResetDabState();
                    KeepAliveGuiThread();
                    return true;
                }
                ResetDabState();
                return false;
            } catch (...) {
                rollbackOnRefuse();
                return false;
            }
        }
        return false;
    }

    // Phase 2 (Channel A): Native Circular / Elliptical Brushes (BrushUsePatternImage == 0)
    // unified onto GPU WetM2 Scheme 2 2D Pigment Reservoir with exact analytic circle/ellipse AA
    // and optional 1D radial softness / Contour Defocus LUT extracted from maskObj (ctx+0x08).
    bool BuildCircleRadialLut(void* ctx, std::vector<uint32_t>& outPixels, uint64_t& outHash, bool& outHasLut) noexcept {
        outHasLut = false;
        if (!ctx) return false;
        const int32_t hasMaskObj = CtxLoad<int32_t>(ctx, 0x1d4);
        if (hasMaskObj == 0) {
            try {
                outPixels.assign(1u, 255u);
            } catch (...) {
                return false;
            }
            outHash = 0xC1EC1E0000000001ULL;
            return true;
        }
        void* maskObj = Load<void*>(ctx, 0x08);
        if (!maskObj) return false;
        const int32_t dim = SafeLoadI32(maskObj, 0x10);
        const int32_t mode = SafeLoadI32(maskObj, 0x20);
        if (dim <= 0 || dim > 4096) return false;
        try {
            outPixels.resize(static_cast<size_t>(dim) + 1u);
        } catch (...) {
            return false;
        }
        if (mode == 0) {
            const auto* lut16 = reinterpret_cast<const uint16_t*>(SafeLoadPtr(maskObj, 0x08));
            if (!lut16 || !SafeReadable(lut16, size_t(dim) * sizeof(uint16_t))) return false;
            std::vector<uint16_t> row0;
            try {
                row0.resize(static_cast<size_t>(dim));
            } catch (...) {
                return false;
            }
            if (!SafeCopyBytes(row0.data(), lut16, size_t(dim) * sizeof(uint16_t))) return false;
            for (int32_t i = 0; i < dim; ++i) {
                outPixels[static_cast<size_t>(i)] = uint32_t(row0[static_cast<size_t>(i)]);
            }
        } else {
            // Preserve exact raw lut32 values: all 9/9 CSP 5.2.1 SoftCircleMask::LookupLut32 callers
            // compute (lut32 * r14) >> 15 without dividing by row0[0], relying on >32768 clipping for
            // native mode!=0 density-linked hardness (CSP SoftCircleBuild 0x27d821c).
            const auto* lut32 = reinterpret_cast<const uint32_t*>(SafeLoadPtr(maskObj, 0x28));
            if (!lut32 || !SafeReadable(lut32, size_t(dim) * sizeof(uint32_t))) return false;
            if (!SafeCopyBytes(outPixels.data(), lut32, size_t(dim) * sizeof(uint32_t))) return false;
        }
        outPixels[static_cast<size_t>(dim)] = 0u; // Exact boundary value at rNorm == 1.0
        const uint64_t h = HashU32Buffer(outPixels) ^ 0xC1EC1E50F7000000ULL ^ (uint64_t(dim) * 0x9e3779b97f4a7c15ULL);
        outHash = h ? h : 0xC1EC1E0000000002ULL;
        outHasLut = true;
        return true;
    }

    bool TryCircleWetM2Impl(void* ctx, const int32_t dabRect[4],
                            double rx, double ry, double sinA, double cosA, double aaWidth) noexcept {
        if (!ActiveFast() || !ctx || !dabRect) return false;
        if (!std::isfinite(rx) || !std::isfinite(ry) || rx <= 0.0 || ry <= 0.0 || rx > 4096.0 || ry > 4096.0) return false;
        if (!std::isfinite(sinA) || !std::isfinite(cosA)) return false;

        WetM2FormatInfo fmt{};
        if (!ReadWetM2Format(ctx, fmt, /*isCircleTip=*/true)) return false;
        // Strictly route Vivid/Deep circular/elliptical brushes onto GPU Scheme 2/1 WetM2;
        // native CSP circular brushes keep CSP's native span rasterizer untouched.
        if (QueryCompanionColorMixPaintMode() == 0u) return false;

        if (TryShortCircuitColorMixRes2DPickupOnly(ctx, fmt)) {
            circleWetM2Dabs_.fetch_add(1, std::memory_order_relaxed);
            return true;
        }

        auto flushOnMidStrokeFallback = [&]() noexcept {
            // P0-2: If GPU previously accumulated dirty tiles for this active circle stroke context
            // and now declines mid-stroke (e.g. paper/LUT/tile limit), flush dabRect to RAM so CPU
            // fallback (origCircleAA / HookCircleRowDispatch / SampleWetM2RowSafe) reads coherent tiles.
            if (activeVramCtx_.load(std::memory_order_acquire) == reinterpret_cast<uintptr_t>(ctx) &&
                (dirtySlots_.load(std::memory_order_acquire) > 0 ||
                 pendingAsyncDabs_.load(std::memory_order_acquire) > 0)) {
                FlushRectKeepResidentForCpuComposite(dabRect);
            }
        };

        const int32_t rL = dabRect[0], rT = dabRect[1], rR = dabRect[2], rB = dabRect[3];
        if (rR <= rL || rB <= rT) return true;

        const double cxRaw = CtxLoad<double>(ctx, 0x1b0);
        const double cyRaw = CtxLoad<double>(ctx, 0x1b8);
        if (!std::isfinite(cxRaw) || !std::isfinite(cyRaw)) {
            flushOnMidStrokeFallback();
            return false;
        }
        const double cx0 = cxRaw - 0.5;
        const double cy0 = cyRaw - 0.5;

        const double norm = std::hypot(cosA, sinA);
        const double uCos = (norm > 1e-6) ? (cosA / norm) : 1.0;
        const double uSin = (norm > 1e-6) ? (sinA / norm) : 0.0;

        const double extX = std::hypot(rx * uCos, ry * uSin) + 2.0;
        const double extY = std::hypot(rx * uSin, ry * uCos) + 2.0;
        const int32_t cL = (std::max)(rL, static_cast<int32_t>(std::floor(cx0 - extX)));
        const int32_t cT = (std::max)(rT, static_cast<int32_t>(std::floor(cy0 - extY)));
        const int32_t cR = (std::min)(rR, static_cast<int32_t>(std::ceil(cx0 + extX)) + 1);
        const int32_t cB = (std::min)(rB, static_cast<int32_t>(std::ceil(cy0 + extY)) + 1);
        if (cR <= cL || cB <= cT) {
            RectUnionInPlace(ctx, rL, rT, rR, rB);
            return true;
        }

        bool hasLut = false;
        if (!BuildCircleRadialLut(ctx, dabCircleLutPixels_, dabCircleLutHash_, hasLut)) {
            flushOnMidStrokeFallback();
            return false;
        }

        const double effDiam = 2.0 * (std::max)(rx, ry);
        BrushLabVram::DabWetM2Desc baseM2{};
        FillCommonWetM2Desc(
            ctx, fmt, cL, cT, cR, cB, baseM2,
            /*hasExactGeom=*/true, cx0, cy0, effDiam,
            /*tipMeanAlpha=*/1.0f,
            /*tipHalfW=*/static_cast<float>(rx),
            /*tipHalfH=*/static_cast<float>(ry),
            /*tipBasisUx=*/static_cast<float>(uCos),
            /*tipBasisUy=*/static_cast<float>(uSin),
            /*tipFlipV=*/false);
        if (baseM2.colorMixPaintMode == 0u) return false;

        baseM2.circleCx = static_cast<float>(cx0);
        baseM2.circleCy = static_cast<float>(cy0);
        baseM2.circleRx = static_cast<float>(rx);
        baseM2.circleRy = static_cast<float>(ry);
        baseM2.circleCosA = static_cast<float>(uCos);
        baseM2.circleSinA = static_cast<float>(uSin);
        baseM2.circleAaWidth = static_cast<float>((std::isfinite(aaWidth) && aaWidth > 0.0) ? aaWidth : 0.0);
        baseM2.circleFlags = hasLut ? 1u : 0u;

        const bool ok = ExecuteWetM2Dab2D(
            ctx, fmt, /*isQuad=*/false, cL, cT, cL, cT, cR, cB,
            static_cast<int32_t>(dabCircleLutPixels_.size()), 1, baseM2,
            [](int32_t, int32_t, BrushLabVram::DabWetM2Desc&) noexcept {});
        if (ok) {
            circleWetM2Dabs_.fetch_add(1, std::memory_order_relaxed);
            return true;
        }
        flushOnMidStrokeFallback();
        return false;
    }

    // -------------------------------------------------------------------------
    // Phase 10 (Batch 6B-2): Mode M1 Blur / Color-Stretch / Smudge (ctx+0x274 != 0)
    // -------------------------------------------------------------------------
    void FillCommonWetM1Desc(void* ctx, const WetM1FormatInfo& fmt, int32_t cL, int32_t cT, int32_t cR, int32_t cB, BrushLabVram::DabWetM1Desc& d) noexcept {
        const bool textured = CtxLoad<int32_t>(ctx, 0x1e8) != 0;
        const void* tex = textured ? Load<void*>(ctx, 0x38) : nullptr;
        d.clampX = CtxLoad<int32_t>(ctx, 0x230) != 0 ? 1u : 0u;
        d.clampY = CtxLoad<int32_t>(ctx, 0x234) != 0 ? 1u : 0u;
        d.inkDensity = CtxLoad<uint32_t>(ctx, 0x1e4);
        d.paintAlpha = fmt.paintAlpha;
        d.textured = textured ? 1u : 0u;
        d.brushR = fmt.brushR;
        d.brushG = fmt.brushG;
        d.brushB = fmt.brushB;
        FillPaperTexFields(tex, d);
        d.nonHq = fmt.nonHq ? 1u : 0u;
        d.perceptualMode = fmt.perceptualMode;
        d.perceptualBrightness = fmt.perceptualBrightness;
        d.hasStrokeMask = fmt.hasStrokeMask ? 1u : 0u;
        d.strokeMaskAccum = fmt.strokeMaskAccum ? 1u : 0u;
        d.paintAmt = fmt.paintAmt;
        d.alphaAmt = fmt.alphaAmt;
        d.blurOriginX = fmt.blurOriginX;
        d.blurOriginY = fmt.blurOriginY;
        d.blurDim = fmt.blurDim;
        // Vivid/Deep live exclusively under 基色混合 (0x0438 -> native 2 = 叠色 / WetM2).
        // Never intercept native WetM1 (0x0438 == 1 渗化) or mutate shared colorMixWetExact_ state.
        (void)cL; (void)cT; (void)cR; (void)cB;
        d.colorMixPaintMode = 0u;
        d.colorMixFgColorBgr = 0u;
        d.colorMixExtraFlags = 0u;
    }

    bool SyncGpuCarryToHostLocked(void* blurObj) noexcept {
        if (!m1CarryGpuValid_ || !m1CarryDirtyHost_ || !blurObj || blurObj != m1CarryBlurObj_ || m1CarryDim_ <= 0) {
            if (!blurObj || blurObj == m1CarryBlurObj_) {
                m1CarryGpuValid_ = false;
                m1CarryGpuValidFast_.store(false, std::memory_order_release);
                m1CarryDirtyHost_ = false;
                m1CarryBlurObj_ = nullptr;
                m1CarryDim_ = 0;
            }
            return true;
        }
        const void* blurImg = reinterpret_cast<const void*>(SafeLoadPtr(blurObj, 0x18));
        if (!blurImg) {
            m1CarryGpuValid_ = false;
            m1CarryGpuValidFast_.store(false, std::memory_order_release);
            m1CarryDirtyHost_ = false;
            m1CarryBlurObj_ = nullptr;
            m1CarryDim_ = 0;
            return false;
        }
        const int32_t imgW = SafeLoadI32(blurImg, 0x08);
        const int32_t imgH = SafeLoadI32(blurImg, 0x0c);
        const int32_t imgPitch = SafeLoadI32(blurImg, 0x14);
        const int32_t imgStep = SafeLoadI32(blurImg, 0x28);
        auto* imgData = reinterpret_cast<uint8_t*>(SafeLoadPtr(blurImg, 0x40));
        bool ok = false;
        if (imgData && imgStep == 8 && m1CarryDim_ <= imgW && m1CarryDim_ <= imgH &&
            imgPitch >= m1CarryDim_ * 8 && imgPitch <= 65536) {
            WorkerRequest rb{};
            rb.op = WorkerOp::ReadbackM1Carry;
            rb.m1CarryHostData = imgData;
            rb.m1CarryHostPitch = imgPitch;
            rb.m1CarryHostDim = m1CarryDim_;
            ok = ExecOnWorkerLocked(rb);
            if (ok) {
                gpuBlurGenHostSyncs_.fetch_add(1, std::memory_order_relaxed);
            }
        }
        m1CarryGpuValid_ = false;
        m1CarryGpuValidFast_.store(false, std::memory_order_release);
        m1CarryDirtyHost_ = false;
        m1CarryBlurObj_ = nullptr;
        m1CarryDim_ = 0;
        return ok;
    }

    bool CommitWetM1Locked(void* ctx, const WetM1FormatInfo& fmt, bool isQuad, uint64_t totalDabPixels) noexcept {
        if (dabWetM1Tiles_.empty() || (!dabUseGpuCarry_ && dabBlurPixels_.empty())) return true;
        const bool isPerceptual = (fmt.perceptualMode == 1u);
        const bool isColorMixMode = (!mockMode_ && dabWetM1Tiles_[0].desc.colorMixPaintMode != 0u);
        const bool needFirstVerify = !dabUseGpuCarry_ && !isColorMixMode && (isPerceptual
            ? !firstWetM1PerceptualVerified_.load(std::memory_order_acquire)
            : !firstWetM1LinearVerified_.load(std::memory_order_acquire));

        struct VerifyM1Tile {
            size_t tileIdx;
            size_t offset;
            uint32_t verifyRows;
        };
        std::vector<VerifyM1Tile> verifyTiles;
        std::vector<BrushLabVram::Pixel16> verifyBefore;
        uint64_t verifyTotalPx = 0;
        if (needFirstVerify) {
            try {
                if (dirtySlots_.load(std::memory_order_acquire) > 0 ||
                    pendingAsyncDabs_.load(std::memory_order_acquire) > 0) {
                    WorkerRequest preFlush{};
                    preFlush.op = WorkerOp::FlushAllKeepResident;
                    if (!ExecOnWorkerLocked(preFlush)) return false;
                }
                for (size_t ti = 0; ti < dabWetM1Tiles_.size() && verifyTotalPx < 65536; ++ti) {
                    const auto& t = dabWetM1Tiles_[ti];
                    const uint32_t w = t.desc.width;
                    if (!w || !t.desc.height) continue;
                    const uint32_t maxRows = static_cast<uint32_t>((65536 - verifyTotalPx) / w);
                    const uint32_t rowsToCheck = (std::min)(t.desc.height, maxRows);
                    if (!rowsToCheck) break;
                    verifyTiles.push_back({ti, verifyBefore.size(), rowsToCheck});
                    const int32_t locX0 = t.desc.clipX - t.key.tileL;
                    const int32_t locY0 = t.desc.clipY - t.key.tileT;
                    for (uint32_t dy = 0; dy < rowsToCheck; ++dy) {
                        const auto* aRow = reinterpret_cast<const uint16_t*>(
                            t.host.alphaData + size_t(locY0 + int32_t(dy)) * size_t(t.host.alphaPitch)) + locX0;
                        const auto* cRow = reinterpret_cast<const uint16_t*>(
                            t.host.colorData + size_t(locY0 + int32_t(dy)) * size_t(t.host.colorPitch)) + size_t(locX0) * 4u;
                        const auto* mRow = t.host.maskData
                            ? (reinterpret_cast<const uint16_t*>(
                                  t.host.maskData + size_t(locY0 + int32_t(dy)) * size_t(t.host.maskPitch)) + locX0)
                            : nullptr;
                        for (uint32_t dx = 0; dx < w; ++dx) {
                            const uint32_t a16 = aRow[dx];
                            const uint32_t m16 = mRow ? uint32_t(mRow[dx]) : 0u;
                            const size_t ci = size_t(dx) * 4u;
                            verifyBefore.push_back({
                                a16 | (m16 << 16),
                                uint32_t(cRow[ci + 0u]) | (uint32_t(cRow[ci + 1u]) << 16),
                                uint32_t(cRow[ci + 2u]) | (uint32_t(cRow[ci + 3u]) << 16)
                            });
                        }
                    }
                    verifyTotalPx += uint64_t(rowsToCheck) * uint64_t(w);
                }
            } catch (...) {
                TripFault(15u);
                return false;
            }
        }

        const auto& tipPixelsRef = ActiveDabTipPixels();
        WorkerRequest req{};
        req.op = WorkerOp::SubmitWetM1;
        req.tipId = dabTipHash_;
        req.tipW = static_cast<uint32_t>(dabSourceW_);
        req.tipH = static_cast<uint32_t>(dabSourceH_);
        req.tipPixels = &tipPixelsRef;
        req.paperId = dabPaperHash_;
        req.paperW = (dabPaperW_ > 0 && dabPaperH_ > 0) ? static_cast<uint32_t>(dabPaperW_) : 1u;
        req.paperH = (dabPaperW_ > 0 && dabPaperH_ > 0) ? static_cast<uint32_t>(dabPaperH_) : 1u;
        req.paperPixels = &dabPaperPixels_;
        req.maskId = dabMaskId_;
        req.maskWords = dabMaskParams_.enabled ? &dabMaskWords_ : nullptr;
        req.maskParams = dabMaskParams_;
        req.wetM1Tiles = &dabWetM1Tiles_;
        req.blurPixels = dabUseGpuCarry_ ? nullptr : &dabBlurPixels_;
        req.useGpuCarry = dabUseGpuCarry_;
        const bool submitted = ExecOnWorkerLocked(req);
        if (submitted) {
            MirrorGpuTipResident(dabTipHash_, tipPixelsRef.size());
            MirrorGpuPaperResident(dabPaperHash_, req.paperW, req.paperH);
            for (const auto& t : dabWetM1Tiles_) {
                RecordVramWetStrokeTileLocked(t.key, t.host.EffectiveAlphaBlock(), t.host.wetBlock);
            }
        }
        ReleaseDabStagedLocked(!submitted);
        if (!submitted) return false;
        if (ctx) activeVramCtx_.store(reinterpret_cast<uintptr_t>(ctx), std::memory_order_release);

        dabsSubmitted_.fetch_add(1, std::memory_order_relaxed);
        dabs2DSubmitted_.fetch_add(1, std::memory_order_relaxed);
        if (isQuad) dabs2DQuadSubmitted_.fetch_add(1, std::memory_order_relaxed);
        wetM1Dabs_.fetch_add(1, std::memory_order_relaxed);
        if (isPerceptual) wetM1PerceptualDabs_.fetch_add(1, std::memory_order_relaxed);
        pixelsAccepted_.fetch_add(totalDabPixels, std::memory_order_relaxed);
        RecordFormatCounters(1u, fmt.nonHq, fmt.hasMask);
        BrushLabTelemetry::NotifyActivity();

        if (needFirstVerify) {
            WorkerRequest flushReq{};
            flushReq.op = WorkerOp::FlushAllKeepResident;
            if (!ExecOnWorkerLocked(flushReq)) return false;
            RecordFlushQpc();

            const auto& tipRef = ActiveDabTipPixels();
            bool allExact = true;
            for (const auto& vt : verifyTiles) {
                const auto& t = dabWetM1Tiles_[vt.tileIdx];
                const auto& d = t.desc;
                const int32_t locX0 = d.clipX - t.key.tileL;
                const int32_t locY0 = d.clipY - t.key.tileT;
                size_t cursor = vt.offset;
                for (uint32_t dy = 0; dy < vt.verifyRows; ++dy) {
                    auto* aRow = reinterpret_cast<uint16_t*>(
                        t.host.alphaData + size_t(locY0 + int32_t(dy)) * size_t(t.host.alphaPitch)) + locX0;
                    auto* cRow = reinterpret_cast<uint16_t*>(
                        t.host.colorData + size_t(locY0 + int32_t(dy)) * size_t(t.host.colorPitch)) + size_t(locX0) * 4u;
                    auto* mRow = t.host.maskData
                        ? (reinterpret_cast<uint16_t*>(
                              t.host.maskData + size_t(locY0 + int32_t(dy)) * size_t(t.host.maskPitch)) + locX0)
                        : nullptr;
                    for (uint32_t dx = 0; dx < d.width; ++dx) {
                        const auto exp = ComputeWetM1Pixel(
                            tipRef, dabPaperPixels_, dabMaskParams_, dabMaskWords_,
                            dabBlurPixels_, d, dx, dy, verifyBefore[cursor++]);
                        const uint16_t expA = static_cast<uint16_t>(exp.alphaMask & 0xFFFFu);
                        const uint16_t expM = static_cast<uint16_t>(exp.alphaMask >> 16);
                        const uint16_t expB = static_cast<uint16_t>(exp.bg & 0xFFFFu);
                        const uint16_t expG = static_cast<uint16_t>(exp.bg >> 16);
                        const uint16_t expR = static_cast<uint16_t>(exp.rx & 0xFFFFu);
                        const uint16_t expX = static_cast<uint16_t>(exp.rx >> 16);
                        const size_t ci = size_t(dx) * 4u;
                        if (aRow[dx] != expA ||
                            cRow[ci + 0u] != expB || cRow[ci + 1u] != expG ||
                            cRow[ci + 2u] != expR || cRow[ci + 3u] != expX ||
                            (mRow && mRow[dx] != expM)) {
                            allExact = false;
                            aRow[dx] = expA;
                            cRow[ci + 0u] = expB;
                            cRow[ci + 1u] = expG;
                            cRow[ci + 2u] = expR;
                            cRow[ci + 3u] = expX;
                            if (mRow) mRow[dx] = expM;
                        }
                    }
                }
            }
            if (!allExact) {
                WorkerRequest evictAll{};
                evictAll.op = WorkerOp::FlushAllAndEvict;
                ExecOnWorkerLocked(evictAll);
                TripFault(15u);
                return false;
            }
            if (isPerceptual) firstWetM1PerceptualVerified_.store(true, std::memory_order_release);
            else firstWetM1LinearVerified_.store(true, std::memory_order_release);
        }

        if (!isColorMixMode) {
            colorMix_.ClearLastPaintMode();
        }
        if (lastRefusedWetCtx_.load(std::memory_order_relaxed) == ctx) {
            lastRefusedWetCtx_.store(nullptr, std::memory_order_release);
        }
        if (!needFirstVerify) {
            MaybeDisplayPaceFlushLocked(true);
        }
        (void)ctx;
        return true;
    }

    template <class FillOriginsFn>
    bool ExecuteWetM1Dab2D(void* ctx, const WetM1FormatInfo& fmt, bool isQuad,
                           int32_t origCL, int32_t origCT,
                           int32_t cL, int32_t cT, int32_t cR, int32_t cB,
                           int32_t tipW, int32_t tipH,
                           BrushLabVram::DabWetM1Desc baseDesc,
                           FillOriginsFn&& fillTileOrigins) noexcept {
        DabStageLeaseGuard stageLease(*this);
        if (!stageLease.owned || !dabRows_.empty() || !calls_.readerApi.seek) return false;
        void* wetReader = Load<void*>(ctx, 0x150);
        void* maskReader = fmt.hasStrokeMask ? Load<void*>(ctx, 0x148) : nullptr;
        void* src8Img = Load<void*>(ctx, 0x130);
        if (!wetReader) return false;

        const bool textured = (CtxLoad<int32_t>(ctx, 0x1e8) != 0);
        const void* tex = textured ? Load<void*>(ctx, 0x38) : nullptr;
        if (textured && !AcceptsGpuPaperTexture(tex, cL, cR - 1)) return false;

        void* wetImg = reinterpret_cast<void*>(SafeLoadPtr(wetReader, 8));
        if (!wetImg || SafeLoadI32(wetReader, 0x10) != 1 || SafeLoadI32(wetReader, 0x14) != 1) {
            return false;
        }
        const uintptr_t wetTrBegin = SafeLoadPtr(wetImg, 0x100);
        if (!wetTrBegin) return false;

        void* maskImg = nullptr;
        uintptr_t maskTrBegin = 0;
        if (maskReader) {
            maskImg = reinterpret_cast<void*>(SafeLoadPtr(maskReader, 8));
            if (!maskImg || SafeLoadI32(maskReader, 0x10) != 1 || SafeLoadI32(maskReader, 0x14) != 1) {
                return false;
            }
            maskTrBegin = SafeLoadPtr(maskImg, 0x100);
            if (!maskTrBegin) return false;
        }

        void* blurObjPtr = reinterpret_cast<void*>(SafeLoadPtr(ctx, 0x50));
        bool useGpuCarry = false;
        {
            std::lock_guard<std::mutex> hl(hostMutex_);
            useGpuCarry = m1CarryGpuValid_ && blurObjPtr != nullptr &&
                          m1CarryBlurObj_ == blurObjPtr && m1CarryDim_ == fmt.blurDim;
        }

        // Compute exact clamped blur sub-rectangle for [cL, cR-1] x [cT, cB-1].
        const int32_t blurSubX = useGpuCarry ? 0 : (std::max)(0, (std::min)(fmt.blurDim - 1, cL - fmt.blurOriginX));
        const int32_t blurSubMaxX = useGpuCarry ? (fmt.blurDim - 1) : (std::max)(0, (std::min)(fmt.blurDim - 1, (cR - 1) - fmt.blurOriginX));
        const int32_t blurSubY = useGpuCarry ? 0 : (std::max)(0, (std::min)(fmt.blurDim - 1, cT - fmt.blurOriginY));
        const int32_t blurSubMaxY = useGpuCarry ? (fmt.blurDim - 1) : (std::max)(0, (std::min)(fmt.blurDim - 1, (cB - 1) - fmt.blurOriginY));
        if (blurSubMaxX < blurSubX || blurSubMaxY < blurSubY) return false;
        const uint32_t blurSubW = static_cast<uint32_t>(blurSubMaxX - blurSubX + 1);
        const uint32_t blurSubH = static_cast<uint32_t>(blurSubMaxY - blurSubY + 1);
        const uint64_t blurSubPx = uint64_t(blurSubW) * uint64_t(blurSubH);
        if (blurSubPx == 0 || blurSubPx > 16ULL * 1024ULL * 1024ULL) return false;

        baseDesc.blurSubX = blurSubX;
        baseDesc.blurSubY = blurSubY;
        baseDesc.blurSubW = blurSubW;
        baseDesc.blurSubH = blurSubH;

        const Range blurSpan = useGpuCarry
            ? Range{}
            : Span(fmt.blurData + size_t(blurSubY) * size_t(fmt.blurPitch),
                   size_t(blurSubH) * size_t(fmt.blurPitch));
        if (!useGpuCarry && !blurSpan.first) return false;

        struct EligibleGuard {
            bool prev;
            EligibleGuard() noexcept : prev(gInVramDabEligible) { gInVramDabEligible = true; }
            ~EligibleGuard() noexcept { gInVramDabEligible = prev; }
        } eligibleGuard;

        std::vector<uintptr_t> newlyPinned;
        auto rollbackOnRefuse = [&]() noexcept {
            if (!newlyPinned.empty() || !dabLocalPinned_.empty() || useGpuCarry) {
                std::lock_guard<std::mutex> hl(hostMutex_);
                for (uintptr_t blk : newlyPinned) {
                    UnpinSingleBlockLocked(blk, true);
                }
                dabStagedBlocks_.clear();
                if (useGpuCarry && blurObjPtr) {
                    SyncGpuCarryToHostLocked(blurObjPtr);
                }
            }
            newlyPinned.clear();
            ResetDabState();
        };

        auto isPow2TileDim = [](int32_t v) noexcept -> bool {
            return v >= 16 && v <= 256 && (v & (v - 1)) == 0;
        };
        auto packTileKey = [](int32_t tileL, int32_t tileT) noexcept -> uint64_t {
            return (uint64_t(static_cast<uint32_t>(tileL)) << 32) | uint64_t(static_cast<uint32_t>(tileT));
        };

        const bool isPerceptual = (fmt.perceptualMode == 1u);
        std::vector<std::pair<uint64_t, StrokeWetTileDirEntry>> pendingDirInserts;
        std::vector<uint64_t> pendingPinEpochKeys;
        for (int attempt = 0; attempt < 2; ++attempt) {
            newlyPinned.clear();
            pendingDirInserts.clear();
            pendingPinEpochKeys.clear();
            const uint64_t dirEpochStart = strokeDirEpoch_.load(std::memory_order_acquire);
            const uint64_t pinEpochStart = strokePinEpoch_.load(std::memory_order_acquire);
            const bool verifiedYet = isPerceptual
                ? firstWetM1PerceptualVerified_.load(std::memory_order_acquire)
                : firstWetM1LinearVerified_.load(std::memory_order_acquire);
            const bool allowDirCache = (attempt == 0) && (verifiedYet || baseDesc.colorMixPaintMode != 0u);
            if (!allowDirCache ||
                strokeWetDirCachedEpoch_ != dirEpochStart ||
                strokeWetDirImg_ != wetImg ||
                strokeWetDirMaskImg_ != maskImg ||
                strokeWetDirTrBegin_ != wetTrBegin ||
                strokeWetDirMaskTrBegin_ != maskTrBegin) {
                strokeWetTileDir_.clear();
                strokeWetDirCachedEpoch_ = dirEpochStart;
                strokeWetDirImg_ = wetImg;
                strokeWetDirMaskImg_ = maskImg;
                strokeWetDirTrBegin_ = wetTrBegin;
                strokeWetDirMaskTrBegin_ = maskTrBegin;
                InitCanonicalTileGridDim(wetImg, strokeWetDirTileW_, strokeWetDirTileH_);
            }

            bool usedCachedTile = false;
            bool usedFastPinnedTile = false;
            bool repinRaceRetry = false;
            try {
                ResetDabState();
                dabContext_ = ctx;
                dabNonHq_ = fmt.nonHq;
                dabHasMask_ = fmt.hasMask;
                dabUseGpuCarry_ = useGpuCarry;

                // Snapshot the clipped blurImg sub-rect ONLY when GPU Carry is inactive!
                if (!useGpuCarry) {
                    dabBlurPixels_.resize(static_cast<size_t>(blurSubPx));
                    const size_t rowCopyBytes = size_t(blurSubW) * sizeof(uint64_t);
                    for (uint32_t r = 0; r < blurSubH; ++r) {
                        const uint8_t* srcRow = fmt.blurData + size_t(blurSubY + int32_t(r)) * size_t(fmt.blurPitch) +
                                                size_t(blurSubX) * sizeof(uint64_t);
                        if (!SafeCopyBytes(dabBlurPixels_.data() + size_t(r) * size_t(blurSubW), srcRow, rowCopyBytes)) {
                            rollbackOnRefuse();
                            return false;
                        }
                    }
                }

                if (fmt.hasMask) {
                    if (!ReadMaskSlice(ctx, cL, cT, cR, cB, dabMaskParams_, dabMaskWords_, dabMaskId_)) {
                        rollbackOnRefuse();
                        return false;
                    }
                }

                uint64_t totalPixels = 0;
                uint32_t tilesVisited = 0;
                for (int32_t ty = cT; ty < cB; ) {
                    int32_t bandBottom = cB;
                    for (int32_t tx = cL; tx < cR; ) {
                        if (++tilesVisited > maxDabTiles_) {
                            dab2DRefusedTileLimit_.fetch_add(1, std::memory_order_relaxed);
                            rollbackOnRefuse();
                            return false;
                        }

                        HostWetTile wt{};
                        HostOutputTile mt{};
                        bool dirHit = false;
                        uint64_t dirEntryPinnedEpoch = 0;
                        uint64_t dirEntryKey = 0;
                        if (allowDirCache && strokeWetDirTileW_ > 0 && strokeWetDirTileH_ > 0 && !strokeWetTileDir_.empty()) {
                            const int32_t alignedL = tx & ~(strokeWetDirTileW_ - 1);
                            const int32_t alignedT = ty & ~(strokeWetDirTileH_ - 1);
                            const uint64_t k = packTileKey(alignedL, alignedT);
                            auto it = strokeWetTileDir_.find(k);
                            if (it != strokeWetTileDir_.end()) {
                                const auto& ent = it->second;
                                if (ent.hasMask == (maskReader != nullptr) &&
                                    tx >= ent.wt.l && tx < ent.wt.r && ty >= ent.wt.t && ty < ent.wt.b &&
                                    SafeVerifyWetTilePin(ent.wt.blockHandle, ent.wt.pagedBlock, ent.wt.ctrlBlock,
                                                         ent.hasMask ? ent.mask.blockHandle : nullptr,
                                                         ent.hasMask ? ent.mask.pagedBlock : 0,
                                                         ent.hasMask ? ent.mask.ctrlBlock : 0)) {
                                    wt = ent.wt;
                                    if (ent.hasMask) mt = ent.mask;
                                    dirHit = true;
                                    dirEntryPinnedEpoch = ent.pinnedEpoch;
                                    dirEntryKey = k;
                                    usedCachedTile = true;
                                    strokeDirHits_.fetch_add(1, std::memory_order_relaxed);
                                } else {
                                    strokeWetTileDir_.erase(it);
                                }
                            }
                        }

                        if (!dirHit) {
                            strokeDirMisses_.fetch_add(1, std::memory_order_relaxed);
                            bool didInit16 = false;
                            if (!SeekAndInitWetTile(calls_.readerApi, wetReader, wetImg, src8Img, tx, ty, wt, didInit16)) {
                                rollbackOnRefuse();
                                return false;
                            }
                            if (didInit16) {
                                wetM3Init16Tiles_.fetch_add(1, std::memory_order_relaxed);
                            }
                            if (wt.sharedUses != 1) {
                                rollbackOnRefuse();
                                return false;
                            }
                            if (maskReader) {
                                if (calls_.readerApi.seek(maskReader, tx, ty) != 1 ||
                                    !mt.Read(maskReader, false, tx, tx, ty) ||
                                    mt.l != wt.l || mt.t != wt.t || mt.r != wt.r || mt.b != wt.b ||
                                    mt.sharedUses != 1) {
                                    rollbackOnRefuse();
                                    return false;
                                }
                            }
                        }

                        const int32_t subR = (std::min)(cR, wt.r);
                        const int32_t subB = (std::min)(cB, wt.b);
                        if (subR <= tx || subB <= ty) {
                            rollbackOnRefuse();
                            return false;
                        }
                        bandBottom = (std::min)(bandBottom, subB);

                        const Range maskSpan = maskReader ? mt.span : Range{};
                        if ((!useGpuCarry && Overlap(wt.span, blurSpan)) ||
                            (!useGpuCarry && maskSpan.first && Overlap(maskSpan, blurSpan))) {
                            rollbackOnRefuse();
                            return false;
                        }
                        if (!dabSourceReady_) {
                            if (!InitDabSourceSpans(ctx, tex, wt.image, maskReader ? mt.image : nullptr,
                                                    wt.span, maskSpan, /*tipFormat=*/1u)) {
                                rollbackOnRefuse();
                                return false;
                            }
                            if (dabSourceW_ != tipW || dabSourceH_ != tipH) {
                                rollbackOnRefuse();
                                return false;
                            }
                        } else {
                            if (TipAliasesOutput(wt.span, maskSpan)) {
                                rollbackOnRefuse();
                                return false;
                            }
                            if (dabPaperData_) {
                                const auto paperSpan = Span(dabPaperData_, size_t(dabPaperH_) * size_t(dabPaperPitch_));
                                if (Overlap(wt.span, paperSpan) || (maskSpan.first && Overlap(maskSpan, paperSpan))) {
                                    rollbackOnRefuse();
                                    return false;
                                }
                            }
                        }

                        const bool needEnsurePin = !dirHit || (dirEntryPinnedEpoch != pinEpochStart);
                        if (needEnsurePin) {
                            const bool needPinW = std::find(dabLocalPinned_.begin(), dabLocalPinned_.end(), wt.pagedBlock) == dabLocalPinned_.end();
                            const bool needPinM = maskReader && (mt.pagedBlock != wt.pagedBlock) &&
                                (std::find(dabLocalPinned_.begin(), dabLocalPinned_.end(), mt.pagedBlock) == dabLocalPinned_.end());
                            if (needPinW || needPinM) {
                                bool pinOk = true;
                                {
                                    std::lock_guard<std::mutex> hl(hostMutex_);
                                    auto ensurePinned = [&](void* bh, uintptr_t block, const void* expectedRaw) -> bool {
                                        if (pinnedBlocks_.find(block) == pinnedBlocks_.end()) {
                                            void* ptr = CallPinForReadInternal(bh);
                                            if (!ptr || ptr != expectedRaw) {
                                                if (ptr) CallUnpinInternal(block);
                                                return false;
                                            }
                                            pinnedBlocks_.insert(block);
                                            newlyPinned.push_back(block);
                                            UpdatePinnedCountLocked();
                                        }
                                        dabStagedBlocks_.insert(block);
                                        return true;
                                    };
                                    if (needPinW) {
                                        if (!ensurePinned(wt.blockHandle, wt.pagedBlock, wt.data)) pinOk = false;
                                        else dabLocalPinned_.push_back(wt.pagedBlock);
                                    }
                                    if (pinOk && needPinM) {
                                        if (!ensurePinned(mt.blockHandle, mt.pagedBlock, mt.data)) pinOk = false;
                                        else dabLocalPinned_.push_back(mt.pagedBlock);
                                    }
                                    if (!pinOk && dirHit) {
                                        for (uintptr_t blk : newlyPinned) {
                                            UnpinSingleBlockLocked(blk, true);
                                        }
                                        dabStagedBlocks_.clear();
                                        repinRaceRetry = true;
                                    }
                                }
                                if (repinRaceRetry) break;
                                if (!pinOk) {
                                    rollbackOnRefuse();
                                    return false;
                                }
                            }
                            if (dirHit) {
                                pendingPinEpochKeys.push_back(dirEntryKey);
                                strokeDirB1Repins_.fetch_add(1, std::memory_order_relaxed);
                            } else {
                                const int32_t tw = wt.r - wt.l;
                                const int32_t th = wt.b - wt.t;
                                if (strokeWetDirTileW_ == 0 && isPow2TileDim(tw) && (wt.l & (tw - 1)) == 0) {
                                    strokeWetDirTileW_ = tw;
                                }
                                if (strokeWetDirTileH_ == 0 && isPow2TileDim(th) && (wt.t & (th - 1)) == 0) {
                                    strokeWetDirTileH_ = th;
                                }
                                if (strokeWetDirTileW_ > 0 && strokeWetDirTileH_ > 0 &&
                                    (wt.l & (strokeWetDirTileW_ - 1)) == 0 && (wt.t & (strokeWetDirTileH_ - 1)) == 0) {
                                    pendingDirInserts.push_back({packTileKey(wt.l, wt.t), StrokeWetTileDirEntry{wt, mt, maskReader != nullptr, 0ULL}});
                                }
                            }
                        } else {
                            usedFastPinnedTile = true;
                        }

                        BrushLabVram::SingleTileWetM1 job{};
                        job.key = {
                            reinterpret_cast<uintptr_t>(wt.image),
                            maskReader ? reinterpret_cast<uintptr_t>(mt.image) : 0u,
                            wt.l, wt.t,
                            static_cast<uint32_t>(wt.r - wt.l),
                            static_cast<uint32_t>(wt.b - wt.t)
                        };
                        job.host.alphaData = const_cast<uint8_t*>(static_cast<const uint8_t*>(wt.data));
                        job.host.alphaPitch = wt.alphaPitch;
                        job.host.colorData = const_cast<uint8_t*>(static_cast<const uint8_t*>(wt.data)) + wt.colorPlane;
                        job.host.colorPitch = wt.colorPitch;
                        job.host.wetBlock = wt.pagedBlock;
                        if (maskReader) {
                            job.host.maskData = const_cast<uint8_t*>(static_cast<const uint8_t*>(mt.data));
                            job.host.maskPitch = mt.pitch;
                            job.host.maskBlock = mt.pagedBlock;
                        }

                        job.desc = baseDesc;
                        int32_t jobSubT = ty;
                        FillExactShrunkOrigins(origCL, origCT, wt.l, wt.t, tx, jobSubT, fmt.nonHq, job.desc, fillTileOrigins);
                        job.desc.clipX = tx;
                        job.desc.clipY = jobSubT;
                        job.desc.width = static_cast<uint32_t>(subR - tx);
                        job.desc.height = static_cast<uint32_t>(subB - jobSubT);
                        job.desc.tipW = static_cast<uint32_t>(tipW);
                        job.desc.tipH = static_cast<uint32_t>(tipH);
                        job.desc.paperW = dabPaperW_;
                        job.desc.paperH = dabPaperH_;
                        job.desc.maskEnabled = dabMaskParams_.enabled;
                        job.desc.maskStrideWords = dabMaskParams_.strideWords;
                        job.desc.maskBaseX = dabMaskParams_.baseX;
                        job.desc.maskBaseY = dabMaskParams_.baseY;
                        job.desc.maskWidthPx = dabMaskParams_.widthPx;
                        job.desc.maskHeightPx = dabMaskParams_.heightPx;

                        dabWetM1Tiles_.push_back(job);
                        totalPixels += uint64_t(job.desc.width) * uint64_t(job.desc.height);
                        tx = subR;
                    }
                    if (repinRaceRetry) break;
                    if (bandBottom <= ty) {
                        rollbackOnRefuse();
                        return false;
                    }
                    ty = bandBottom;
                }

                if (repinRaceRetry) {
                    newlyPinned.clear();
                    pendingDirInserts.clear();
                    pendingPinEpochKeys.clear();
                    ResetDabState();
                    strokeWetTileDir_.clear();
                    strokeDirRetries_.fetch_add(1, std::memory_order_relaxed);
                    continue;
                }

                if (dabWetM1Tiles_.empty()) {
                    rollbackOnRefuse();
                    return false;
                }

                bool retryNeeded = false;
                bool ok = false;
                {
                    std::lock_guard<std::mutex> hl(hostMutex_);
                    if ((usedCachedTile && strokeDirEpoch_.load(std::memory_order_acquire) != dirEpochStart) ||
                        (usedFastPinnedTile && strokePinEpoch_.load(std::memory_order_acquire) != pinEpochStart)) {
                        for (uintptr_t blk : newlyPinned) {
                            UnpinSingleBlockLocked(blk, true);
                        }
                        dabStagedBlocks_.clear();
                        retryNeeded = true;
                    } else {
                        ok = CommitWetM1Locked(ctx, fmt, isQuad, totalPixels);
                    }
                }
                if (retryNeeded) {
                    newlyPinned.clear();
                    pendingDirInserts.clear();
                    pendingPinEpochKeys.clear();
                    ResetDabState();
                    strokeWetTileDir_.clear();
                    strokeDirRetries_.fetch_add(1, std::memory_order_relaxed);
                    continue;
                }
                if (ok) {
                    if ((verifiedYet || baseDesc.colorMixPaintMode != 0u) && strokeDirEpoch_.load(std::memory_order_acquire) == dirEpochStart) {
                        const uint64_t postPinEpoch =
                            (strokePinEpoch_.load(std::memory_order_acquire) == pinEpochStart) ? pinEpochStart : 0ULL;
                        for (uint64_t k : pendingPinEpochKeys) {
                            auto it = strokeWetTileDir_.find(k);
                            if (it != strokeWetTileDir_.end()) it->second.pinnedEpoch = postPinEpoch;
                        }
                        if (!pendingDirInserts.empty() &&
                            strokeWetTileDir_.size() + pendingDirInserts.size() <= 4096) {
                            for (auto& kv : pendingDirInserts) {
                                kv.second.pinnedEpoch = postPinEpoch;
                                strokeWetTileDir_[kv.first] = kv.second;
                                WatchStrokeDirBlock(kv.second.wt.pagedBlock);
                                if (kv.second.hasMask) WatchStrokeDirBlock(kv.second.mask.pagedBlock);
                            }
                        }
                    }
                    RectUnionInPlace(ctx, cL, cT, cR, cB);
                    ResetDabState();
                    KeepAliveGuiThread();
                    return true;
                }
                ResetDabState();
                return false;
            } catch (...) {
                rollbackOnRefuse();
                return false;
            }
        }
        return false;
    }

    // Mode B entry for axis-aligned dabs (CSP 5.1.5 HookAxis 0x26f99b0).
    // Bit-for-bit EXACT(0) with CSP's HookAxis across all tiles, HQ/Non-HQ, Pure-Alpha/Gray/RGBA,
    // 1-bit masks, AND Phase 3A/3B/10 Wet-Mix Modes M3/M2/M1 (Linear + Perceptual)!
    bool TryAxis2DImpl(void* ctx, double scaleX, double scaleY, int32_t tipW, int32_t tipH, uintptr_t callerReturn) noexcept {
        if (!ActiveFast() || gInVramHostInternal || !ctx) return false;
        if (!mockMode_ && callerReturn != hostBase_ + BrushLabProfileV2::Active().brush.AxisCallerReturn) return false;
        if (tipW <= 0 || tipH <= 0 || tipW > 4096 || tipH > 4096) return false;
        if (!std::isfinite(scaleX) || !std::isfinite(scaleY) || scaleX <= 1e-6 || scaleY <= 1e-6) return false;

        const bool isWetCtx = (CtxLoad<int32_t>(ctx, 0x268) != 0);
        const bool isWetM1 = isWetCtx && (CtxLoad<int32_t>(ctx, 0x274) != 0);
        const bool isWetM2 = isWetCtx && !isWetM1 && (CtxLoad<int32_t>(ctx, 0x270) != 0);
        // If Phase 15A GPU BlurGenCarry ran for this dab and we fall back to CPU, sync carry back 0-LSB!
        struct M1FallbackGuard {
            EngineState& eng;
            void* ctxPtr;
            bool active;
            bool handled = false;
            ~M1FallbackGuard() noexcept {
                if (active && !handled) {
                    void* bObj = reinterpret_cast<void*>(SafeLoadPtr(ctxPtr, 0x50));
                    if (bObj) {
                        std::lock_guard<std::mutex> hl(eng.hostMutex_);
                        if (eng.m1CarryGpuValid_ && eng.m1CarryBlurObj_ == bObj) {
                            eng.SyncGpuCarryToHostLocked(bObj);
                        }
                    }
                }
            }
        } m1Guard{*this, ctx, isWetM1};
        BrushFormatInfo fmt{};
        WetM3FormatInfo wetFmt{};
        WetM2FormatInfo wetM2Fmt{};
        WetM1FormatInfo wetM1Fmt{};
        if (isWetM1) {
            if (!ReadWetM1Format(ctx, wetM1Fmt)) {
                dab2DRefusedWetMix_.fetch_add(1, std::memory_order_relaxed);
                if (!mockMode_) lastRefusedWetCtx_.store(ctx, std::memory_order_release);
                return false;
            }
        } else if (isWetM2) {
            if (!ReadWetM2Format(ctx, wetM2Fmt)) {
                dab2DRefusedWetMix_.fetch_add(1, std::memory_order_relaxed);
                if (!mockMode_) lastRefusedWetCtx_.store(ctx, std::memory_order_release);
                return false;
            }
            if (wetM2Fmt.colorPickupOnly && TryShortCircuitColorMixRes2DPickupOnly(ctx, wetM2Fmt)) {
                m1Guard.handled = true;
                return true;
            }
        } else if (isWetCtx) {
            if (!ReadWetM3Format(ctx, wetFmt)) {
                dab2DRefusedWetMix_.fetch_add(1, std::memory_order_relaxed);
                lastRefusedWetCtx_.store(ctx, std::memory_order_release);
                return false;
            }
            // P0-4: Never hijack colorPickupOnly alone onto GPU for a context whose paint dab was refused!
            if (wetFmt.colorPickupOnly && ctx == lastRefusedWetCtx_.load(std::memory_order_acquire)) {
                return false;
            }
        } else if (!ReadBrushFormat(ctx, fmt)) {
            return false;
        }

        const double cx = CtxLoad<double>(ctx, 0x1b0);
        const double cy = CtxLoad<double>(ctx, 0x1b8);
        if (!std::isfinite(cx) || !std::isfinite(cy)) return false;

        const double hw = double(tipW) * scaleX * 0.5;
        const double hh = double(tipH) * scaleY * 0.5;
        const double fL = cx - hw, fT = cy - hh, fR = cx + hw, fB = cy + hh;
        if (!(fR > fL && fB > fT)) return false;
        if (std::abs(fL) > 1e8 || std::abs(fT) > 1e8 || std::abs(fR) > 1e8 || std::abs(fB) > 1e8) return false;

        int32_t cL = static_cast<int32_t>(std::floor(fL));
        int32_t cT = static_cast<int32_t>(std::floor(fT));
        int32_t cR = static_cast<int32_t>(std::ceil(fR));
        int32_t cB = static_cast<int32_t>(std::ceil(fB));
        cL = (std::max)(cL, CtxLoad<int32_t>(ctx, 0x190));
        cT = (std::max)(cT, CtxLoad<int32_t>(ctx, 0x194));
        cR = (std::min)(cR, CtxLoad<int32_t>(ctx, 0x198));
        cB = (std::min)(cB, CtxLoad<int32_t>(ctx, 0x19c));
        if (cR <= cL || cB <= cT) return false;
        const int64_t area = int64_t(cR - cL) * int64_t(cB - cT);
        // P0-4: Context-isolate the <1024 px gate so foreign preview contexts never borrow
        // the main canvas's activeSlots_ > 0 to bypass the small-area gate.
        const bool isActiveCtx = (activeVramCtx_.load(std::memory_order_acquire) == reinterpret_cast<uintptr_t>(ctx));
        if (!mockMode_ && area < 1024 &&
            (!isActiveCtx ||
             (activeSlots_.load(std::memory_order_acquire) == 0 &&
              pendingAsyncDabs_.load(std::memory_order_acquire) == 0 &&
              !(isWetM1 && m1CarryGpuValidFast_.load(std::memory_order_acquire))))) {
            if (!isWetM2) return false;
            ColorMixMath::ColorMixBrushStateV2 colorMixChk{};
            QueryCompanionColorMixStateV2(colorMixChk);
            if (colorMixChk.paintMode == 0u) return false;
        }

        const double invScaleX = 1.0 / scaleX;
        const double invScaleY = 1.0 / scaleY;
        if (invScaleX * 32768.0 > 1e9 || invScaleY * 32768.0 > 1e9) return false;

        const int32_t origCL = cL, origCT = cT;
        const bool nonHq = isWetM1 ? wetM1Fmt.nonHq : (isWetM2 ? wetM2Fmt.nonHq : (isWetCtx ? wetFmt.nonHq : fmt.nonHq));
        const uint32_t sparseTipFmt = isWetM1 ? 1u : (isWetM2 ? wetM2Fmt.tipMode : (isWetCtx ? 1u : fmt.tipMode));
        float tipMeanAlpha = 1.0f;
        {
            TipSparseMeta sp{};
            const bool clampX = CtxLoad<int32_t>(ctx, 0x230) != 0;
            const bool clampY = CtxLoad<int32_t>(ctx, 0x234) != 0;
            if (PeekCachedTipSparse(ctx, tipW, tipH, sparseTipFmt, sp)) {
                tipMeanAlpha = sp.meanAlpha01;
                if ((!clampX || !sp.borderXHasAlpha) && (!clampY || !sp.borderYHasAlpha)) {
                if (sp.allZero) {
                    sparseDabsShrunk_.fetch_add(1, std::memory_order_relaxed);
                    m1Guard.handled = true;
                    return true;
                }
                const double tL = fL + (double(sp.nzMinX) - 1.5) * scaleX - 2.0;
                const double tR = fL + (double(sp.nzMaxX) + 2.5) * scaleX + 2.0;
                const double tT = fT + (double(sp.nzMinY) - 1.5) * scaleY - 2.0;
                const double tB = fT + (double(sp.nzMaxY) + 2.5) * scaleY + 2.0;
                const int32_t nL = (std::max)(cL, static_cast<int32_t>(std::floor(tL)));
                const int32_t nT = (std::max)(cT, static_cast<int32_t>(std::floor(tT)));
                const int32_t nR = (std::min)(cR, static_cast<int32_t>(std::ceil(tR)));
                const int32_t nB = (std::min)(cB, static_cast<int32_t>(std::ceil(tB)));
                if (nL >= nR || nT >= nB) {
                    sparseDabsShrunk_.fetch_add(1, std::memory_order_relaxed);
                    m1Guard.handled = true;
                    return true;
                }
                if (nL > cL || nT > cT || nR < cR || nB < cB) {
                    cL = nL; cT = nT; cR = nR; cB = nB;
                    sparseDabsShrunk_.fetch_add(1, std::memory_order_relaxed);
                }
                }
            }
        }
        const double halfOff = nonHq ? 0.5 : 0.0;
        const int32_t stepX = nonHq
            ? static_cast<int32_t>(invScaleX * 32768.0)
            : static_cast<int32_t>((invScaleX * 32768.0) * 0.5);
        const int32_t rowStepY = static_cast<int32_t>(invScaleY * 32768.0);

        if (isWetM1) {
            BrushLabVram::DabWetM1Desc baseM1{};
            FillCommonWetM1Desc(ctx, wetM1Fmt, cL, cT, cR, cB, baseM1);
            baseM1.stepX0 = stepX;
            baseM1.stepY0 = 0;
            baseM1.stepX2 = stepX;
            baseM1.stepY2 = 0;
            baseM1.rowStepX0 = 0;
            baseM1.rowStepY0 = rowStepY;
            baseM1.rowStepX2 = 0;
            baseM1.rowStepY2 = rowStepY;
            if (!ExecuteWetM1Dab2D(ctx, wetM1Fmt, /*isQuad=*/false, origCL, origCT, cL, cT, cR, cB, tipW, tipH, baseM1,
                [&](int32_t subL, int32_t subT, BrushLabVram::DabWetM1Desc& d) noexcept {
                    const int32_t orig0X = static_cast<int32_t>(((double(subL) - fL) + halfOff) * invScaleX * 32768.0);
                    const int32_t orig0Y = static_cast<int32_t>(((double(subT) - fT) + halfOff) * invScaleY * 32768.0);
                    d.origin0X = orig0X;
                    d.origin0Y = orig0Y;
                    d.origin2X = orig0X;
                    d.origin2Y = orig0Y + (rowStepY >> 1);
                })) {
                dab2DRefusedWetMix_.fetch_add(1, std::memory_order_relaxed);
                return false;
            }
            m1Guard.handled = true;
            return true;
        }

        if (isWetM2) {
            BrushLabVram::DabWetM2Desc baseM2{};
            const double exactDiam = (std::max)(4.0, hw + hh);
            const float tipHalfW = static_cast<float>((std::max)(2.0, hw));
            const float tipHalfH = static_cast<float>((std::max)(2.0, hh));
            FillCommonWetM2Desc(ctx, wetM2Fmt, cL, cT, cR, cB, baseM2, /*hasExactGeom=*/true, cx, cy, exactDiam, tipMeanAlpha,
                                tipHalfW, tipHalfH, 1.0f, 0.0f, /*tipFlipV=*/false);
            baseM2.stepX0 = stepX;
            baseM2.stepY0 = 0;
            baseM2.stepX2 = stepX;
            baseM2.stepY2 = 0;
            baseM2.rowStepX0 = 0;
            baseM2.rowStepY0 = rowStepY;
            baseM2.rowStepX2 = 0;
            baseM2.rowStepY2 = rowStepY;
            if (!ExecuteWetM2Dab2D(ctx, wetM2Fmt, /*isQuad=*/false, origCL, origCT, cL, cT, cR, cB, tipW, tipH, baseM2,
                [&](int32_t subL, int32_t subT, BrushLabVram::DabWetM2Desc& d) noexcept {
                    const int32_t orig0X = static_cast<int32_t>(((double(subL) - fL) + halfOff) * invScaleX * 32768.0);
                    const int32_t orig0Y = static_cast<int32_t>(((double(subT) - fT) + halfOff) * invScaleY * 32768.0);
                    d.origin0X = orig0X;
                    d.origin0Y = orig0Y;
                    d.origin2X = orig0X;
                    d.origin2Y = orig0Y + (rowStepY >> 1);
                })) {
                dab2DRefusedWetMix_.fetch_add(1, std::memory_order_relaxed);
                return false;
            }
            m1Guard.handled = true;
            return true;
        }

        if (isWetCtx) {
            BrushLabVram::DabWetM3Desc baseWet{};
            const double exactDiam = (std::max)(4.0, hw + hh);
            FillCommonWetM3Desc(ctx, wetFmt, cL, cT, cR, cB, baseWet, /*hasExactGeom=*/true, cx, cy, exactDiam);
            baseWet.stepX0 = stepX;
            baseWet.stepY0 = 0;
            baseWet.stepX2 = stepX;
            baseWet.stepY2 = 0;
            baseWet.rowStepX0 = 0;
            baseWet.rowStepY0 = rowStepY;
            baseWet.rowStepX2 = 0;
            baseWet.rowStepY2 = rowStepY;
            if (!ExecuteWetM3Dab2D(ctx, wetFmt, /*isQuad=*/false, origCL, origCT, cL, cT, cR, cB, tipW, tipH, baseWet,
                [&](int32_t subL, int32_t subT, BrushLabVram::DabWetM3Desc& d) noexcept {
                    const int32_t orig0X = static_cast<int32_t>(((double(subL) - fL) + halfOff) * invScaleX * 32768.0);
                    const int32_t orig0Y = static_cast<int32_t>(((double(subT) - fT) + halfOff) * invScaleY * 32768.0);
                    d.origin0X = orig0X;
                    d.origin0Y = orig0Y;
                    d.origin2X = orig0X;
                    d.origin2Y = orig0Y + (rowStepY >> 1);
                })) {
                dab2DRefusedWetMix_.fetch_add(1, std::memory_order_relaxed);
                lastRefusedWetCtx_.store(ctx, std::memory_order_release);
                return false;
            }
            m1Guard.handled = true;
            return true;
        }

        BrushLabVram::Dab2DDesc baseDesc{};
        FillCommonDab2DDesc(ctx, cL, cT, cR, cB, baseDesc);
        baseDesc.stepX0 = stepX;
        baseDesc.stepY0 = 0;
        baseDesc.stepX2 = stepX;
        baseDesc.stepY2 = 0;
        baseDesc.rowStepX0 = 0;
        baseDesc.rowStepY0 = rowStepY;
        baseDesc.rowStepX2 = 0;
        baseDesc.rowStepY2 = rowStepY;

        return ExecuteDab2D(ctx, fmt, /*isQuad=*/false, origCL, origCT, cL, cT, cR, cB, tipW, tipH, baseDesc,
            [&](int32_t subL, int32_t subT, BrushLabVram::Dab2DDesc& d) noexcept {
                const int32_t orig0X = static_cast<int32_t>(((double(subL) - fL) + halfOff) * invScaleX * 32768.0);
                const int32_t orig0Y = static_cast<int32_t>(((double(subT) - fT) + halfOff) * invScaleY * 32768.0);
                d.origin0X = orig0X;
                d.origin0Y = orig0Y;
                d.origin2X = orig0X;
                d.origin2Y = orig0Y + (rowStepY >> 1);
            });
    }

    // Mode B entry for rotated/flipped parallelogram dabs (CSP 5.1.5 HookQuad 0x26f8e00).
    // Requires !clampX && !clampY so out-of-quad pixels in the AABB sample zero alpha cleanly.
    bool TryQuad2DImpl(void* ctx, const void* points, int32_t mode, uintptr_t callerReturn) noexcept {
        if (!ActiveFast() || gInVramHostInternal || !ctx || !points || mode != 0) return false;
        if (!mockMode_ && callerReturn != hostBase_ + BrushLabProfileV2::Active().brush.QuadCallerReturn) return false;

        const bool isWetCtx = (CtxLoad<int32_t>(ctx, 0x268) != 0);
        const bool isWetM1 = isWetCtx && (CtxLoad<int32_t>(ctx, 0x274) != 0);
        const bool isWetM2 = isWetCtx && !isWetM1 && (CtxLoad<int32_t>(ctx, 0x270) != 0);
        // If Phase 15A GPU BlurGenCarry ran for this dab and we fall back to CPU, sync carry back 0-LSB!
        struct M1FallbackGuard {
            EngineState& eng;
            void* ctxPtr;
            bool active;
            bool handled = false;
            ~M1FallbackGuard() noexcept {
                if (active && !handled) {
                    void* bObj = reinterpret_cast<void*>(SafeLoadPtr(ctxPtr, 0x50));
                    if (bObj) {
                        std::lock_guard<std::mutex> hl(eng.hostMutex_);
                        if (eng.m1CarryGpuValid_ && eng.m1CarryBlurObj_ == bObj) {
                            eng.SyncGpuCarryToHostLocked(bObj);
                        }
                    }
                }
            }
        } m1Guard{*this, ctx, isWetM1};
        BrushFormatInfo fmt{};
        WetM3FormatInfo wetFmt{};
        WetM2FormatInfo wetM2Fmt{};
        WetM1FormatInfo wetM1Fmt{};
        if (isWetM1) {
            if (!ReadWetM1Format(ctx, wetM1Fmt)) {
                dab2DRefusedWetMix_.fetch_add(1, std::memory_order_relaxed);
                if (!mockMode_) lastRefusedWetCtx_.store(ctx, std::memory_order_release);
                return false;
            }
        } else if (isWetM2) {
            if (!ReadWetM2Format(ctx, wetM2Fmt)) {
                dab2DRefusedWetMix_.fetch_add(1, std::memory_order_relaxed);
                if (!mockMode_) lastRefusedWetCtx_.store(ctx, std::memory_order_release);
                return false;
            }
            if (wetM2Fmt.colorPickupOnly && TryShortCircuitColorMixRes2DPickupOnly(ctx, wetM2Fmt)) {
                m1Guard.handled = true;
                return true;
            }
        } else if (isWetCtx) {
            if (!ReadWetM3Format(ctx, wetFmt)) {
                dab2DRefusedWetMix_.fetch_add(1, std::memory_order_relaxed);
                lastRefusedWetCtx_.store(ctx, std::memory_order_release);
                return false;
            }
            if (wetFmt.colorPickupOnly && ctx == lastRefusedWetCtx_.load(std::memory_order_acquire)) {
                return false;
            }
        } else if (!ReadBrushFormat(ctx, fmt)) {
            return false;
        }
        if (CtxLoad<int32_t>(ctx, 0x230) != 0 || CtxLoad<int32_t>(ctx, 0x234) != 0) return false;

        const int32_t tipW = CtxLoad<int32_t>(ctx, 0x1fc);
        const int32_t tipH = CtxLoad<int32_t>(ctx, 0x200);
        if (tipW <= 0 || tipH <= 0 || tipW > 4096 || tipH > 4096) return false;

        double v[4][4]{};
        if (!SafeCopyBytes(v, points, sizeof(v))) return false;
        for (int i = 0; i < 4; ++i) {
            for (int j = 0; j < 4; ++j) {
                if (!std::isfinite(v[i][j])) return false;
            }
            if (std::abs(v[i][0]) > 1e8 || std::abs(v[i][1]) > 1e8) return false;
        }
        // Verify exact parallelogram + linear axis-aligned UV domain matching RenderDab (0x26fa2fc..0x26fa3b8).
        if (std::abs((v[0][0] + v[2][0]) - (v[1][0] + v[3][0])) > 1e-4 ||
            std::abs((v[0][1] + v[2][1]) - (v[1][1] + v[3][1])) > 1e-4) {
            return false;
        }
        if (v[0][3] != v[1][3] || v[2][3] != v[3][3] || v[0][2] != v[3][2] || v[1][2] != v[2][2]) {
            return false;
        }
        const double e1x = v[1][0] - v[0][0];
        const double e1y = v[1][1] - v[0][1];
        const double e2x = v[3][0] - v[0][0];
        const double e2y = v[3][1] - v[0][1];
        const double det = e1x * e2y - e1y * e2x;
        if (std::abs(det) <= 1e-6) return false;

        const double invDet = 1.0 / det;
        const double du_s = v[1][2] - v[0][2];
        const double dv_t = v[3][3] - v[0][3];
        const double du_dx = ( e2y * invDet) * du_s;
        const double du_dy = (-e2x * invDet) * du_s;
        const double dv_dx = (-e1y * invDet) * dv_t;
        const double dv_dy = ( e1x * invDet) * dv_t;
        if (std::abs(du_dx) * 32768.0 > 1e9 || std::abs(dv_dx) * 32768.0 > 1e9 ||
            std::abs(du_dy) * 32768.0 > 1e9 || std::abs(dv_dy) * 32768.0 > 1e9) {
            return false;
        }

        double fL = v[0][0], fR = v[0][0], fT = v[0][1], fB = v[0][1];
        for (int i = 1; i < 4; ++i) {
            if (v[i][0] < fL) fL = v[i][0];
            if (v[i][0] > fR) fR = v[i][0];
            if (v[i][1] < fT) fT = v[i][1];
            if (v[i][1] > fB) fB = v[i][1];
        }
        int32_t cL = static_cast<int32_t>(std::floor(fL));
        int32_t cT = static_cast<int32_t>(std::floor(fT));
        int32_t cR = static_cast<int32_t>(std::ceil(fR));
        int32_t cB = static_cast<int32_t>(std::ceil(fB));
        cL = (std::max)(cL, CtxLoad<int32_t>(ctx, 0x190));
        cT = (std::max)(cT, CtxLoad<int32_t>(ctx, 0x194));
        cR = (std::min)(cR, CtxLoad<int32_t>(ctx, 0x198));
        cB = (std::min)(cB, CtxLoad<int32_t>(ctx, 0x19c));
        if (cR <= cL || cB <= cT) return false;
        const int64_t area = int64_t(cR - cL) * int64_t(cB - cT);
        const bool isActiveCtx = (activeVramCtx_.load(std::memory_order_acquire) == reinterpret_cast<uintptr_t>(ctx));
        if (!mockMode_ && area < 1024 &&
            (!isActiveCtx ||
             (activeSlots_.load(std::memory_order_acquire) == 0 &&
              pendingAsyncDabs_.load(std::memory_order_acquire) == 0 &&
              !(isWetM1 && m1CarryGpuValidFast_.load(std::memory_order_acquire))))) {
            if (!isWetM2) return false;
            ColorMixMath::ColorMixBrushStateV2 colorMixChk{};
            QueryCompanionColorMixStateV2(colorMixChk);
            if (colorMixChk.paintMode == 0u) return false;
        }

        const int32_t origCL = cL, origCT = cT;
        const bool nonHq = isWetM1 ? wetM1Fmt.nonHq : (isWetM2 ? wetM2Fmt.nonHq : (isWetCtx ? wetFmt.nonHq : fmt.nonHq));
        const uint32_t sparseTipFmt = isWetM1 ? 1u : (isWetM2 ? wetM2Fmt.tipMode : (isWetCtx ? 1u : fmt.tipMode));
        float tipMeanAlpha = 1.0f;
        if (std::abs(du_s) > 1e-6 && std::abs(dv_t) > 1e-6) {
            TipSparseMeta sp{};
            if (PeekCachedTipSparse(ctx, tipW, tipH, sparseTipFmt, sp)) {
                tipMeanAlpha = sp.meanAlpha01;
                if (sp.allZero) {
                    sparseDabsShrunk_.fetch_add(1, std::memory_order_relaxed);
                    m1Guard.handled = true;
                    return true;
                }
                const double uVals[2] = {double(sp.nzMinX) - 1.5, double(sp.nzMaxX) + 2.5};
                const double tVals[2] = {double(sp.nzMinY) - 1.5, double(sp.nzMaxY) + 2.5};
                double minX = 1e30, maxX = -1e30, minY = 1e30, maxY = -1e30;
                for (double u : uVals) {
                    const double s = (u - v[0][2]) / du_s;
                    for (double t : tVals) {
                        const double r = (t - v[0][3]) / dv_t;
                        const double px = v[0][0] + s * e1x + r * e2x;
                        const double py = v[0][1] + s * e1y + r * e2y;
                        if (px < minX) minX = px;
                        if (px > maxX) maxX = px;
                        if (py < minY) minY = py;
                        if (py > maxY) maxY = py;
                    }
                }
                const int32_t nL = (std::max)(cL, static_cast<int32_t>(std::floor(minX - 2.0)));
                const int32_t nT = (std::max)(cT, static_cast<int32_t>(std::floor(minY - 2.0)));
                const int32_t nR = (std::min)(cR, static_cast<int32_t>(std::ceil(maxX + 2.0)));
                const int32_t nB = (std::min)(cB, static_cast<int32_t>(std::ceil(maxY + 2.0)));
                if (nL >= nR || nT >= nB) {
                    sparseDabsShrunk_.fetch_add(1, std::memory_order_relaxed);
                    m1Guard.handled = true;
                    return true;
                }
                if (nL > cL || nT > cT || nR < cR || nB < cB) {
                    cL = nL; cT = nT; cR = nR; cB = nB;
                    sparseDabsShrunk_.fetch_add(1, std::memory_order_relaxed);
                }
            }
        }
        const double xStepScale = nonHq ? 32768.0 : 16384.0;
        const int32_t stepX = static_cast<int32_t>(du_dx * xStepScale);
        const int32_t stepY = static_cast<int32_t>(dv_dx * xStepScale);

        auto splitStep = [](double d, int32_t& outInt, uint32_t& outFrac) noexcept {
            const double scaled = d * 32768.0;
            const double fl = std::floor(scaled);
            outInt = static_cast<int32_t>(fl);
            double f = (scaled - fl) * 4294967296.0;
            if (f < 0.0) f = 0.0;
            if (f >= 4294967295.0) f = 4294967295.0;
            outFrac = static_cast<uint32_t>(f);
        };
        int32_t rowStepX = 0, rowStepY = 0;
        uint32_t rowStepFracX = 0, rowStepFracY = 0;
        splitStep(du_dy, rowStepX, rowStepFracX);
        splitStep(dv_dy, rowStepY, rowStepFracY);

        const double ox0 = nonHq ? 0.5 : 0.0;
        const double oy0 = nonHq ? 0.5 : 0.0;
        if (isWetM1) {
            BrushLabVram::DabWetM1Desc baseM1{};
            FillCommonWetM1Desc(ctx, wetM1Fmt, cL, cT, cR, cB, baseM1);
            baseM1.stepX0 = stepX;
            baseM1.stepY0 = stepY;
            baseM1.stepX2 = stepX;
            baseM1.stepY2 = stepY;
            baseM1.rowStepX0 = rowStepX;
            baseM1.rowStepY0 = rowStepY;
            baseM1.rowStepX2 = rowStepX;
            baseM1.rowStepY2 = rowStepY;
            baseM1.rowStepFracX0 = rowStepFracX;
            baseM1.rowStepFracY0 = rowStepFracY;
            baseM1.rowStepFracX2 = rowStepFracX;
            baseM1.rowStepFracY2 = rowStepFracY;
            if (!ExecuteWetM1Dab2D(ctx, wetM1Fmt, /*isQuad=*/true, origCL, origCT, cL, cT, cR, cB, tipW, tipH, baseM1,
                [&](int32_t subL, int32_t subT, BrushLabVram::DabWetM1Desc& d) noexcept {
                    const double dx0 = (double(subL) + ox0) - v[0][0];
                    const double dy0 = (double(subT) + oy0) - v[0][1];
                    d.origin0X = static_cast<int32_t>((v[0][2] + dx0 * du_dx + dy0 * du_dy) * 32768.0);
                    d.origin0Y = static_cast<int32_t>((v[0][3] + dx0 * dv_dx + dy0 * dv_dy) * 32768.0);
                    const double dy2 = (double(subT) + 0.5) - v[0][1];
                    d.origin2X = static_cast<int32_t>((v[0][2] + dx0 * du_dx + dy2 * du_dy) * 32768.0);
                    d.origin2Y = static_cast<int32_t>((v[0][3] + dx0 * dv_dx + dy2 * dv_dy) * 32768.0);
                })) {
                dab2DRefusedWetMix_.fetch_add(1, std::memory_order_relaxed);
                return false;
            }
            m1Guard.handled = true;
            return true;
        }
        if (isWetM2) {
            BrushLabVram::DabWetM2Desc baseM2{};
            const double exactCx = 0.5 * (v[0][0] + v[2][0]);
            const double exactCy = 0.5 * (v[0][1] + v[2][1]);
            const double len1 = std::hypot(e1x, e1y);
            const double len2 = std::hypot(e2x, e2y);
            const double exactDiam = (std::max)(4.0, 0.5 * (len1 + len2));
            const float tipHalfW = static_cast<float>((std::max)(2.0, 0.5 * len1));
            const float tipHalfH = static_cast<float>((std::max)(2.0, 0.5 * len2));
            const float basisUx = (len1 > 1e-6) ? static_cast<float>(e1x / len1) : 1.0f;
            const float basisUy = (len1 > 1e-6) ? static_cast<float>(e1y / len1) : 0.0f;
            const bool flipBasisV = (det < 0.0);
            FillCommonWetM2Desc(ctx, wetM2Fmt, cL, cT, cR, cB, baseM2, /*hasExactGeom=*/true, exactCx, exactCy, exactDiam, tipMeanAlpha,
                                tipHalfW, tipHalfH, basisUx, basisUy, flipBasisV);
            baseM2.stepX0 = stepX;
            baseM2.stepY0 = stepY;
            baseM2.stepX2 = stepX;
            baseM2.stepY2 = stepY;
            baseM2.rowStepX0 = rowStepX;
            baseM2.rowStepY0 = rowStepY;
            baseM2.rowStepX2 = rowStepX;
            baseM2.rowStepY2 = rowStepY;
            baseM2.rowStepFracX0 = rowStepFracX;
            baseM2.rowStepFracY0 = rowStepFracY;
            baseM2.rowStepFracX2 = rowStepFracX;
            baseM2.rowStepFracY2 = rowStepFracY;
            if (!ExecuteWetM2Dab2D(ctx, wetM2Fmt, /*isQuad=*/true, origCL, origCT, cL, cT, cR, cB, tipW, tipH, baseM2,
                [&](int32_t subL, int32_t subT, BrushLabVram::DabWetM2Desc& d) noexcept {
                    const double dx0 = (double(subL) + ox0) - v[0][0];
                    const double dy0 = (double(subT) + oy0) - v[0][1];
                    d.origin0X = static_cast<int32_t>((v[0][2] + dx0 * du_dx + dy0 * du_dy) * 32768.0);
                    d.origin0Y = static_cast<int32_t>((v[0][3] + dx0 * dv_dx + dy0 * dv_dy) * 32768.0);
                    const double dy2 = (double(subT) + 0.5) - v[0][1];
                    d.origin2X = static_cast<int32_t>((v[0][2] + dx0 * du_dx + dy2 * du_dy) * 32768.0);
                    d.origin2Y = static_cast<int32_t>((v[0][3] + dx0 * dv_dx + dy2 * dv_dy) * 32768.0);
                })) {
                dab2DRefusedWetMix_.fetch_add(1, std::memory_order_relaxed);
                return false;
            }
            m1Guard.handled = true;
            return true;
        }
        if (isWetCtx) {
            BrushLabVram::DabWetM3Desc baseWet{};
            const double exactCx = 0.5 * (v[0][0] + v[2][0]);
            const double exactCy = 0.5 * (v[0][1] + v[2][1]);
            const double exactDiam = (std::max)(4.0, 0.5 * (std::hypot(e1x, e1y) + std::hypot(e2x, e2y)));
            FillCommonWetM3Desc(ctx, wetFmt, cL, cT, cR, cB, baseWet, /*hasExactGeom=*/true, exactCx, exactCy, exactDiam);
            baseWet.stepX0 = stepX;
            baseWet.stepY0 = stepY;
            baseWet.stepX2 = stepX;
            baseWet.stepY2 = stepY;
            baseWet.rowStepX0 = rowStepX;
            baseWet.rowStepY0 = rowStepY;
            baseWet.rowStepX2 = rowStepX;
            baseWet.rowStepY2 = rowStepY;
            baseWet.rowStepFracX0 = rowStepFracX;
            baseWet.rowStepFracY0 = rowStepFracY;
            baseWet.rowStepFracX2 = rowStepFracX;
            baseWet.rowStepFracY2 = rowStepFracY;
            if (!ExecuteWetM3Dab2D(ctx, wetFmt, /*isQuad=*/true, origCL, origCT, cL, cT, cR, cB, tipW, tipH, baseWet,
                [&](int32_t subL, int32_t subT, BrushLabVram::DabWetM3Desc& d) noexcept {
                    const double dx0 = (double(subL) + ox0) - v[0][0];
                    const double dy0 = (double(subT) + oy0) - v[0][1];
                    d.origin0X = static_cast<int32_t>((v[0][2] + dx0 * du_dx + dy0 * du_dy) * 32768.0);
                    d.origin0Y = static_cast<int32_t>((v[0][3] + dx0 * dv_dx + dy0 * dv_dy) * 32768.0);
                    const double dy2 = (double(subT) + 0.5) - v[0][1];
                    d.origin2X = static_cast<int32_t>((v[0][2] + dx0 * du_dx + dy2 * du_dy) * 32768.0);
                    d.origin2Y = static_cast<int32_t>((v[0][3] + dx0 * dv_dx + dy2 * dv_dy) * 32768.0);
                })) {
                dab2DRefusedWetMix_.fetch_add(1, std::memory_order_relaxed);
                lastRefusedWetCtx_.store(ctx, std::memory_order_release);
                return false;
            }
            m1Guard.handled = true;
            return true;
        }

        BrushLabVram::Dab2DDesc baseDesc{};
        FillCommonDab2DDesc(ctx, cL, cT, cR, cB, baseDesc);
        baseDesc.stepX0 = stepX;
        baseDesc.stepY0 = stepY;
        baseDesc.stepX2 = stepX;
        baseDesc.stepY2 = stepY;
        baseDesc.rowStepX0 = rowStepX;
        baseDesc.rowStepY0 = rowStepY;
        baseDesc.rowStepX2 = rowStepX;
        baseDesc.rowStepY2 = rowStepY;
        baseDesc.rowStepFracX0 = rowStepFracX;
        baseDesc.rowStepFracY0 = rowStepFracY;
        baseDesc.rowStepFracX2 = rowStepFracX;
        baseDesc.rowStepFracY2 = rowStepFracY;

        return ExecuteDab2D(ctx, fmt, /*isQuad=*/true, origCL, origCT, cL, cT, cR, cB, tipW, tipH, baseDesc,
            [&](int32_t subL, int32_t subT, BrushLabVram::Dab2DDesc& d) noexcept {
                const double dx0 = (double(subL) + ox0) - v[0][0];
                const double dy0 = (double(subT) + oy0) - v[0][1];
                d.origin0X = static_cast<int32_t>((v[0][2] + dx0 * du_dx + dy0 * du_dy) * 32768.0);
                d.origin0Y = static_cast<int32_t>((v[0][3] + dx0 * dv_dx + dy0 * dv_dy) * 32768.0);
                const double dy2 = (double(subT) + 0.5) - v[0][1];
                d.origin2X = static_cast<int32_t>((v[0][2] + dx0 * du_dx + dy2 * du_dy) * 32768.0);
                d.origin2Y = static_cast<int32_t>((v[0][3] + dx0 * dv_dx + dy2 * dv_dy) * 32768.0);
            });
    }

    void OnRegionExitImpl() noexcept {
        gInVramDabEligible = false;
        const DWORD tid = GetCurrentThreadId();
        if (dabStageOwnerTid_.load(std::memory_order_acquire) != tid) {
            return;
        }
        if (!dabRows_.empty()) {
            std::lock_guard<std::mutex> hl(hostMutex_);
            CommitStagedDabLocked(true);
        } else if (!dabLocalPinned_.empty()) {
            std::lock_guard<std::mutex> hl(hostMutex_);
            ReleaseDabStagedLocked(true);
        }
        ResetDabState();
        ReleaseDabStageOwner(tid);
        KeepAliveGuiThread();
    }

    // -------------------------------------------------------------------------
    // 4-Barrier Handlers (invoked on ANY thread BEFORE CSP locks PagedBlock+0x40!)
    // -------------------------------------------------------------------------
    void HandleB1PinForRead(void* bh, uintptr_t callerReturn = 0) noexcept {
        if (gInVramHostInternal) return;
        if (dirtySlots_.load(std::memory_order_acquire) == 0 &&
            pendingAsyncDabs_.load(std::memory_order_acquire) == 0) return;
        const uintptr_t block = SafeLoadPtr(bh, 0);
        if (!block) return;
        std::lock_guard<std::mutex> hl(hostMutex_);
        if (dirtySlots_.load(std::memory_order_acquire) == 0 &&
            pendingAsyncDabs_.load(std::memory_order_acquire) == 0) return;
        // Pin-while-dirty invariant: every dirty/queued VRAM tile registers its alpha/color/dest
        // PagedBlocks in pinnedBlocks_ or destPinnedBlocks_. Non-dirty blocks cannot need a readback!
        if (!IsAnyPinnedBlockLocked(block)) return;
        WorkerRequest req{};
        req.op = WorkerOp::BarrierReadBatched;
        req.blockA = block;
        if (ExecOnWorkerLocked(req) && req.affectedTiles > 0) {
            RecordFlushQpc();
            b1ReadFlushes_.fetch_add(1, std::memory_order_relaxed);
            RecordB1CallerLocked(callerReturn, req.affectedTiles);
        }
    }

    void HandleB4PinForWrite(void* bh) noexcept {
        if (gInVramHostInternal) return;
        const uintptr_t block = SafeLoadPtr(bh, 0);
        // Always check tip cache coherence BEFORE the activeSlots_==0 fast exit!
        // Phase 4A: Targeted stroke-dir Bloom filter avoids wiping strokeTileDir_ & paperCache_
        // on unrelated CSP viewport compositor / thumbnail buffer writes!
        if (block && !gInVramDabEligible) {
            nonDabMutateEpoch_.fetch_add(1, std::memory_order_release);
            InvalidateStrokeDirIfWatched(block);
            InvalidateTipIfWatched(block);
        }
        if (activeSlots_.load(std::memory_order_acquire) == 0 &&
            pendingAsyncDabs_.load(std::memory_order_acquire) == 0) return;
        if (gInVramDabEligible) {
            // Our own active VRAM dab: skip flush if shared_ptr _Uses == 1 (no CoW clone!).
            const uintptr_t ctrl = SafeLoadPtr(bh, 8);
            const int32_t uses = ctrl ? SafeLoadI32(reinterpret_cast<const void*>(ctrl), 8) : 0;
            if (uses == 1) return;
            // _Uses != 1 -> CoW clone imminent! Flush + evict before CSP clones RAM!
            InvalidateStrokeTileDirEpoch();
            if (!block) return;
            InvalidateTipIfWatched(block);
            std::lock_guard<std::mutex> hl(hostMutex_);
            if (activeSlots_.load(std::memory_order_acquire) == 0 &&
                pendingAsyncDabs_.load(std::memory_order_acquire) == 0) return;
            WorkerRequest req{};
            req.op = WorkerOp::BarrierForeignWrite;
            req.blockA = block;
            if (ExecOnWorkerLocked(req) && req.affectedTiles > 0) {
                b4CowFlushes_.fetch_add(1, std::memory_order_relaxed);
            }
            EraseVramStrokeBlockLocked(block);
            return;
        }
        // Foreign writer (eraser, liquify, filter, fill, CPU-fallback brush):
        if (!block) return;
        std::lock_guard<std::mutex> hl(hostMutex_);
        if (activeSlots_.load(std::memory_order_acquire) == 0 &&
            pendingAsyncDabs_.load(std::memory_order_acquire) == 0) return;
        WorkerRequest req{};
        req.op = WorkerOp::BarrierForeignWrite;
        req.blockA = block;
        if (ExecOnWorkerLocked(req) && req.affectedTiles > 0) {
            InvalidateStrokeTileDirEpoch();
            paperMutateEpoch_.fetch_add(1, std::memory_order_release);
            b4ForeignWriteInvalidates_.fetch_add(1, std::memory_order_relaxed);
        }
        EraseVramStrokeBlockLocked(block);
    }

    void HandleB2CopyOrMove(void* dstTr, void* srcTr) noexcept {
        if (gInVramHostInternal) return;
        const uintptr_t srcBlock = srcTr ? SafeLoadPtr(srcTr, 0x38) : 0;
        const uintptr_t dstBlock = dstTr ? SafeLoadPtr(dstTr, 0x38) : 0;
        if (srcBlock || dstBlock) {
            nonDabMutateEpoch_.fetch_add(1, std::memory_order_release);
            paperMutateEpoch_.fetch_add(1, std::memory_order_release);
            // Phase 8A: Targeted Bloom check prevents unrelated compositor/layer tile copies
            // during 0x27c8d13 StrokeToLayer from wiping strokeTileDir_ (0% false negatives).
            if (srcBlock) {
                InvalidateStrokeDirIfWatched(srcBlock);
                InvalidateTipIfWatched(srcBlock);
            }
            if (dstBlock) {
                InvalidateStrokeDirIfWatched(dstBlock);
                InvalidateTipIfWatched(dstBlock);
            }
        }
        if (activeSlots_.load(std::memory_order_acquire) == 0 &&
            pendingAsyncDabs_.load(std::memory_order_acquire) == 0) return;
        if (!srcBlock && !dstBlock) return;
        std::lock_guard<std::mutex> hl(hostMutex_);
        if (activeSlots_.load(std::memory_order_acquire) == 0 &&
            pendingAsyncDabs_.load(std::memory_order_acquire) == 0 &&
            !AnyPinnedLocked()) return;
        WorkerRequest req{};
        req.op = WorkerOp::BarrierUndoEvict;
        req.blockA = srcBlock;
        req.blockB = dstBlock;
        if (ExecOnWorkerLocked(req) && req.affectedTiles > 0) {
            b2UndoFlushes_.fetch_add(1, std::memory_order_relaxed);
        }
        if (srcBlock) UnpinSingleBlockLocked(srcBlock);
        if (dstBlock && dstBlock != srcBlock) UnpinSingleBlockLocked(dstBlock);
    }

    void HandleB3CompressOrEvict(void* bh) noexcept {
        if (gInVramHostInternal) return;
        const uintptr_t block = SafeLoadPtr(bh, 0);
        if (block) {
            nonDabMutateEpoch_.fetch_add(1, std::memory_order_release);
            InvalidateStrokeDirIfWatched(block);
            InvalidateTipIfWatched(block);
        }
        if (activeSlots_.load(std::memory_order_acquire) == 0 &&
            pendingAsyncDabs_.load(std::memory_order_acquire) == 0) return;
        if (!block) return;
        std::lock_guard<std::mutex> hl(hostMutex_);
        if (activeSlots_.load(std::memory_order_acquire) == 0 &&
            pendingAsyncDabs_.load(std::memory_order_acquire) == 0 &&
            !AnyPinnedLocked()) return;
        WorkerRequest req{};
        req.op = WorkerOp::BarrierTileLifecycle;
        req.blockA = block;
        req.preserveData = true;
        if (ExecOnWorkerLocked(req) && req.affectedTiles > 0) {
            b3EvictFlushes_.fetch_add(1, std::memory_order_relaxed);
        }
        UnpinSingleBlockLocked(block);
    }

    void HandleB3BgCompress() noexcept {
        if (gInVramHostInternal) return;
        nonDabMutateEpoch_.fetch_add(1, std::memory_order_release);
        InvalidateStrokeTileDirEpoch();
        InvalidateTipCache();
        if (activeSlots_.load(std::memory_order_acquire) == 0 &&
            pendingAsyncDabs_.load(std::memory_order_acquire) == 0) return;
        std::lock_guard<std::mutex> hl(hostMutex_);
        if (activeSlots_.load(std::memory_order_acquire) == 0 &&
            pendingAsyncDabs_.load(std::memory_order_acquire) == 0 &&
            !AnyPinnedLocked()) return;
        WorkerRequest req{};
        req.op = WorkerOp::FlushAllAndEvict;
        req.resetColorMixTip = false;
        if (ExecOnWorkerLocked(req)) {
            RecordFlushQpc();
            b3BgCompressFlushes_.fetch_add(1, std::memory_order_relaxed);
        }
        vramStrokeAlphaTiles_.clear();
        vramWetStrokeTiles_.clear();
        hostUnderlayMirroredKeys_.clear();
    }

    void HandleB3TileRecordLifecycle(void* tr, bool preserveData) noexcept {
        if (gInVramHostInternal) return;
        const uintptr_t block = tr ? SafeLoadPtr(tr, 0x38) : 0;
        if (block) {
            nonDabMutateEpoch_.fetch_add(1, std::memory_order_release);
            InvalidateStrokeDirIfWatched(block);
            InvalidateTipIfWatched(block);
        }
        if (activeSlots_.load(std::memory_order_acquire) == 0 &&
            pendingAsyncDabs_.load(std::memory_order_acquire) == 0 &&
            pinnedCount_.load(std::memory_order_acquire) == 0) return;
        if (!block) return;
        std::lock_guard<std::mutex> hl(hostMutex_);
        if (activeSlots_.load(std::memory_order_acquire) > 0 ||
            pendingAsyncDabs_.load(std::memory_order_acquire) > 0) {
            WorkerRequest req{};
            req.op = WorkerOp::BarrierTileLifecycle;
            req.blockA = block;
            req.preserveData = preserveData;
            if (ExecOnWorkerLocked(req) && req.affectedTiles > 0) {
                b3LifecycleEvicts_.fetch_add(1, std::memory_order_relaxed);
            }
        }
        // Always ensure block is unpinned before TileRecord destroys/resets its shared_ptr!
        UnpinSingleBlockLocked(block, true);
    }

    void HandleB4Serialize(void* bh) noexcept {
        if (gInVramHostInternal) return;
        if (dirtySlots_.load(std::memory_order_acquire) == 0 &&
            pendingAsyncDabs_.load(std::memory_order_acquire) == 0) return;
        const uintptr_t block = SafeLoadPtr(bh, 0);
        if (!block) return;
        std::lock_guard<std::mutex> hl(hostMutex_);
        if (dirtySlots_.load(std::memory_order_acquire) == 0 &&
            pendingAsyncDabs_.load(std::memory_order_acquire) == 0) return;
        if (!IsAnyPinnedBlockLocked(block)) return;
        WorkerRequest req{};
        req.op = WorkerOp::BarrierReadBatched;
        req.blockA = block;
        if (ExecOnWorkerLocked(req) && req.affectedTiles > 0) {
            RecordFlushQpc();
            b4SerializeFlushes_.fetch_add(1, std::memory_order_relaxed);
        }
    }

    void FlushAllKeepResidentForCpuComposite() noexcept {
        if (gInVramHostInternal) return;
        if (dirtySlots_.load(std::memory_order_acquire) == 0 &&
            pendingAsyncDabs_.load(std::memory_order_acquire) == 0) {
            return;
        }
        std::lock_guard<std::mutex> hl(hostMutex_);
        const DWORD tid = GetCurrentThreadId();
        const DWORD stageOwner = dabStageOwnerTid_.load(std::memory_order_acquire);
        if ((stageOwner == 0u || stageOwner == tid) && !dabRows_.empty()) {
            CommitStagedDabLocked(false);
            ResetDabState();
            if (stageOwner == tid) ReleaseDabStageOwner(tid);
        }
        if (dirtySlots_.load(std::memory_order_acquire) > 0 ||
            pendingAsyncDabs_.load(std::memory_order_acquire) > 0) {
            WorkerRequest req{};
            req.op = WorkerOp::FlushAllKeepResident;
            if (ExecOnWorkerLocked(req)) {
                RecordFlushQpc();
            }
        }
    }

    // Rect-scoped flush for CPU StrokeToLayer fallback (e.g. WetM2 0x0438=2 native 叠色 & ColorMix):
    // flushes ONLY dirty tiles overlapping rect (0 GPU syncs when already clean, never disturbs
    // unrelated dirty tiles across the canvas!).
    void FlushRectKeepResidentForCpuComposite(const int32_t* rect) noexcept {
        if (gInVramHostInternal) return;
        if (dirtySlots_.load(std::memory_order_acquire) == 0 &&
            pendingAsyncDabs_.load(std::memory_order_acquire) == 0) {
            return;
        }
        if (!rect || rect[2] <= rect[0] || rect[3] <= rect[1]) {
            FlushAllKeepResidentForCpuComposite();
            return;
        }
        std::lock_guard<std::mutex> hl(hostMutex_);
        const DWORD tid = GetCurrentThreadId();
        const DWORD stageOwner = dabStageOwnerTid_.load(std::memory_order_acquire);
        if ((stageOwner == 0u || stageOwner == tid) && !dabRows_.empty()) {
            CommitStagedDabLocked(false);
            ResetDabState();
            if (stageOwner == tid) ReleaseDabStageOwner(tid);
        }
        if (dirtySlots_.load(std::memory_order_acquire) > 0 ||
            pendingAsyncDabs_.load(std::memory_order_acquire) > 0) {
            WorkerRequest req{};
            req.op = WorkerOp::FlushRectKeepResident;
            req.flushRect[0] = rect[0];
            req.flushRect[1] = rect[1];
            req.flushRect[2] = rect[2];
            req.flushRect[3] = rect[3];
            if (ExecOnWorkerLocked(req) && req.affectedTiles > 0) {
                RecordFlushQpc();
            }
        }
    }

    void FlushStagedDabRowsBeforeStrokeEnd() noexcept {
        if (gInVramHostInternal) return;
        const DWORD tid = GetCurrentThreadId();
        const DWORD stageOwner = dabStageOwnerTid_.load(std::memory_order_acquire);
        if (stageOwner == 0u || stageOwner == tid) {
            std::lock_guard<std::mutex> hl(hostMutex_);
            const DWORD ownerNow = dabStageOwnerTid_.load(std::memory_order_acquire);
            if ((ownerNow == 0u || ownerNow == tid) && !dabRows_.empty()) {
                CommitStagedDabLocked(false);
                ResetDabState();
                if (ownerNow == tid) ReleaseDabStageOwner(tid);
            } else if (ownerNow == tid) {
                ResetDabState();
                ReleaseDabStageOwner(tid);
            }
        }
    }

    // Isolate concurrent background Tool Property preview StrokeEngine finishes from a live
    // GPU canvas stroke (or active CPU circle stroke): verified CSP 5.2.1 (+0x140/+0x150) &
    // UDM 4.0.5 (+0x128/+0x138) worker0/worker1 -> (+0x08 primary ctx, +0x18 dual ctx).
    bool ShouldSkipForeignStrokeFlushFinish(void* self) noexcept {
        if (mockMode_ || !self) return false;
        const bool isUdm = (BrushLabProfileV2::Active().hostFamily == CspProfileV2::HostFamily::UdmPro) ||
                           BrushLabR67Sampling::gUdm405ContextLayout.load(std::memory_order_relaxed);
        const uintptr_t worker0 = SafeLoadPtr(self, isUdm ? 0x128u : 0x140u);
        const uintptr_t worker1 = SafeLoadPtr(self, isUdm ? 0x138u : 0x150u);
        const uintptr_t ctx0     = worker0 ? SafeLoadPtr(reinterpret_cast<const void*>(worker0), 0x08u) : 0u;
        const uintptr_t ctx0Dual = worker0 ? SafeLoadPtr(reinterpret_cast<const void*>(worker0), 0x18u) : 0u;
        const uintptr_t ctx1     = worker1 ? SafeLoadPtr(reinterpret_cast<const void*>(worker1), 0x08u) : 0u;
        const uintptr_t ctx1Dual = worker1 ? SafeLoadPtr(reinterpret_cast<const void*>(worker1), 0x18u) : 0u;
        const uintptr_t activeCtx = activeVramCtx_.load(std::memory_order_acquire);
        const auto clearIfRefused = [&]() noexcept {
            void* cur = lastRefusedWetCtx_.load(std::memory_order_acquire);
            if (!cur) return;
            const uintptr_t curU = reinterpret_cast<uintptr_t>(cur);
            if (curU == ctx0 || curU == ctx0Dual || curU == ctx1 || curU == ctx1Dual) {
                lastRefusedWetCtx_.compare_exchange_strong(cur, nullptr, std::memory_order_acq_rel);
            }
        };
        if (activeCtx != 0u && (ctx0 != 0u || ctx1 != 0u)) {
            if (activeCtx != ctx0 && activeCtx != ctx0Dual && activeCtx != ctx1 && activeCtx != ctx1Dual) {
                clearIfRefused();
                return true;
            }
            return false;
        }
        // When no GPU canvas stroke is active, still skip a refused monochrome preview finish
        // so it cannot bump gCpuWetStrokeSeq mid-stroke on an active CPU circle brush!
        void* refused = lastRefusedWetCtx_.load(std::memory_order_acquire);
        if (refused && activeSlots_.load(std::memory_order_acquire) == 0 &&
            pendingAsyncDabs_.load(std::memory_order_acquire) == 0 &&
            pinnedCount_.load(std::memory_order_acquire) == 0) {
            const uintptr_t refU = reinterpret_cast<uintptr_t>(refused);
            if (refU == ctx0 || refU == ctx0Dual || refU == ctx1 || refU == ctx1Dual) {
                lastRefusedWetCtx_.compare_exchange_strong(refused, nullptr, std::memory_order_acq_rel);
                return true;
            }
        }
        return false;
    }

    void HandleStrokeEnd() noexcept {
        if (gInVramHostInternal) return;
        activeVramCtx_.store(0u, std::memory_order_release);
        lastRefusedWetCtx_.store(nullptr, std::memory_order_release);
        EvaluateLastSuppressedSplitStroke();
        InvalidateStrokeTileDirEpoch();
        InvalidateTipCache();
        ResetColorMixStrokeState();
        if (!mockMode_) NotifyCompanionColorMixStrokeEnd();
        if (activeSlots_.load(std::memory_order_acquire) == 0 &&
            pendingAsyncDabs_.load(std::memory_order_acquire) == 0 &&
            pinnedCount_.load(std::memory_order_acquire) == 0) {
            std::lock_guard<std::mutex> hl(hostMutex_);
            nativeM3Cadence_.Reset();
            nativeM2Cadence_.Reset();
            return;
        }
        std::lock_guard<std::mutex> hl(hostMutex_);
        nativeM3Cadence_.Reset();
        nativeM2Cadence_.Reset();
        const DWORD tid = GetCurrentThreadId();
        const DWORD stageOwner = dabStageOwnerTid_.load(std::memory_order_acquire);
        if ((stageOwner == 0u || stageOwner == tid) && !dabRows_.empty()) {
            CommitStagedDabLocked(false);
            ResetDabState();
            if (stageOwner == tid) ReleaseDabStageOwner(tid);
        } else if (stageOwner == tid) {
            ResetDabState();
            ReleaseDabStageOwner(tid);
        }
        if (activeSlots_.load(std::memory_order_acquire) > 0 ||
            pendingAsyncDabs_.load(std::memory_order_acquire) > 0) {
            WorkerRequest req{};
            req.op = WorkerOp::FlushAllAndEvict;
            if (ExecOnWorkerLocked(req)) {
                RecordFlushQpc();
                strokeEndFlushes_.fetch_add(1, std::memory_order_relaxed);
            }
        }
        vramStrokeAlphaTiles_.clear();
        vramWetStrokeTiles_.clear();
        hostUnderlayMirroredKeys_.clear();
        m1CarryGpuValid_ = false;
        m1CarryGpuValidFast_.store(false, std::memory_order_release);
        m1CarryDirtyHost_ = false;
        m1CarryBlurObj_ = nullptr;
        m1CarryDim_ = 0;
        UnpinAllRemainingLocked(true);
    }
};

EngineState& Engine() noexcept {
    static EngineState* instance = new EngineState(); // Pinned process lifetime
    return *instance;
}

// -----------------------------------------------------------------------------
// 14 MinHook Detours (strict ABI parity with verified CSP 5.1.5 functions)
// -----------------------------------------------------------------------------
__declspec(noinline) void* DetourPinForRead(void* bh, int32_t mode) {
    Engine().HandleB1PinForRead(bh, reinterpret_cast<uintptr_t>(_ReturnAddress()));
    return Engine().calls_.origPinForRead(bh, mode);
}

__declspec(noinline) void* DetourPinForWrite(void* bh, void* pool) {
    Engine().HandleB4PinForWrite(bh);
    return Engine().calls_.origPinForWrite(bh, pool);
}

__declspec(noinline) uintptr_t DetourTileRecordCopyFrom(void* dstTr, void* srcTr, int32_t copyDirty) {
    Engine().HandleB2CopyOrMove(dstTr, srcTr);
    return Engine().calls_.origCopyFrom(dstTr, srcTr, copyDirty);
}

__declspec(noinline) uintptr_t DetourTileRecordMoveFrom(void* dstTr, void* srcTr) {
    Engine().HandleB2CopyOrMove(dstTr, srcTr);
    return Engine().calls_.origMoveFrom(dstTr, srcTr);
}

__declspec(noinline) void DetourBlockCompress(void* bh, int32_t mode) {
    Engine().HandleB3CompressOrEvict(bh);
    Engine().calls_.origCompress(bh, mode);
}

__declspec(noinline) void DetourBlockEvictRaw(void* bh) {
    Engine().HandleB3CompressOrEvict(bh);
    Engine().calls_.origEvictRaw(bh);
}

__declspec(noinline) void DetourBlockBgCompress(void* a, void* list) {
    Engine().HandleB3BgCompress();
    Engine().calls_.origBgCompress(a, list);
}

__declspec(noinline) void DetourTileRecordDtor(void* tr) {
    Engine().HandleB3TileRecordLifecycle(tr, false);
    Engine().calls_.origTileDtor(tr);
}

__declspec(noinline) uintptr_t DetourTileRecordCompactOrFree(void* tr) {
    Engine().HandleB3TileRecordLifecycle(tr, false);
    return Engine().calls_.origCompactOrFree(tr);
}

__declspec(noinline) uintptr_t DetourTileRecordClear(void* tr) {
    Engine().HandleB3TileRecordLifecycle(tr, false);
    return Engine().calls_.origTileClear(tr);
}

__declspec(noinline) void DetourTileRecordResetBlock(void* tr) {
    Engine().HandleB3TileRecordLifecycle(tr, false);
    Engine().calls_.origResetBlock(tr);
}

__declspec(noinline) void DetourBlockSerialize(void* stream, void* bh) {
    Engine().HandleB4Serialize(bh);
    Engine().calls_.origSerialize(stream, bh);
}

thread_local bool gInCompositeFlush = false;
thread_local bool gInShouldUse2ThreadSplit = false;
thread_local bool gInGpuStrokeToLayer = false;

// Phase 14: Dynamically resolve StrokeCompositor::CompositeStandardRect (StrokeToLayer)
// strictly 1-of-1 via CompositeDirtyRect -> CompositeSync -> CompositeRect -> StrokeToLayer,
// plus AccessorMoveTo and per-version flagOff/colorROff (0 hardcoded host RVAs, works on
// both CSP 5.2.0 and UDM 4.0.5!).
TestApi::StrokeToLayerResolvedInfo ResolveStrokeToLayerInfo(
    uintptr_t hostBase, uintptr_t compositeDirtyRectRva,
    uintptr_t textBegin, uintptr_t textEnd) noexcept {
    TestApi::StrokeToLayerResolvedInfo info{};
    if (!hostBase || !compositeDirtyRectRva || compositeDirtyRectRva < textBegin || textEnd <= compositeDirtyRectRva + 0x20u) {
        return info;
    }
    info.compositeDirtyRectRva = compositeDirtyRectRva;

    auto readWin = [&](uintptr_t rva, size_t len, std::vector<uint8_t>& out) noexcept -> bool {
        if (rva < textBegin || rva + len > textEnd) return false;
        try {
            out.resize(len);
        } catch (...) {
            return false;
        }
        return SafeCopyBytes(out.data(), reinterpret_cast<const void*>(hostBase + rva), len);
    };

    std::vector<uint8_t> buf;
    // Step A: CompositeDirtyRect -> CompositeSync
    if (!readWin(compositeDirtyRectRva, 0x120u, buf)) return {};
    uintptr_t syncRva = 0;
    for (size_t i = 0; i + 17u <= buf.size(); ++i) {
        if (buf[i] == 0x48u && buf[i + 1] == 0x8bu && buf[i + 2] == 0x8bu &&
            ((buf[i + 3] == 0x40u && buf[i + 4] == 0x01u) || (buf[i + 3] == 0x28u && buf[i + 4] == 0x01u)) &&
            buf[i + 5] == 0x00u && buf[i + 6] == 0x00u) {
            if (buf[i + 7] == 0xe8u) {
                int32_t rel = 0;
                std::memcpy(&rel, buf.data() + i + 8u, sizeof(rel));
                const int64_t cand = static_cast<int64_t>(compositeDirtyRectRva + i + 12u) + static_cast<int64_t>(rel);
                if (cand >= static_cast<int64_t>(textBegin) && cand + 0x100 <= static_cast<int64_t>(textEnd)) {
                    syncRva = static_cast<uintptr_t>(cand);
                    break;
                }
            } else if (buf[i + 7] == 0x48u && buf[i + 8] == 0x83u && buf[i + 9] == 0xc4u &&
                       buf[i + 11] == 0x5bu && buf[i + 12] == 0xe9u) {
                int32_t rel = 0;
                std::memcpy(&rel, buf.data() + i + 13u, sizeof(rel));
                const int64_t cand = static_cast<int64_t>(compositeDirtyRectRva + i + 17u) + static_cast<int64_t>(rel);
                if (cand >= static_cast<int64_t>(textBegin) && cand + 0x100 <= static_cast<int64_t>(textEnd)) {
                    syncRva = static_cast<uintptr_t>(cand);
                    break;
                }
            }
        }
    }
    if (!syncRva) return {};
    info.compositeSyncRva = syncRva;

    // Step B: CompositeSync -> CompositeRect (2 calls after mov rcx, [reg+0x28])
    if (!readWin(syncRva, 0x100u, buf)) return {};
    uintptr_t compRectRva = 0;
    uint32_t rectHits = 0;
    for (size_t i = 0; i + 9u <= buf.size(); ++i) {
        if (buf[i] == 0x48u && buf[i + 1] == 0x8bu &&
            (buf[i + 2] == 0x49u || buf[i + 2] == 0x4bu || buf[i + 2] == 0x4eu || buf[i + 2] == 0x4fu) &&
            buf[i + 3] == 0x28u && buf[i + 4] == 0xe8u) {
            int32_t rel = 0;
            std::memcpy(&rel, buf.data() + i + 5u, sizeof(rel));
            const int64_t cand = static_cast<int64_t>(syncRva + i + 9u) + static_cast<int64_t>(rel);
            if (cand >= static_cast<int64_t>(textBegin) && cand + 0x760 <= static_cast<int64_t>(textEnd)) {
                const uintptr_t target = static_cast<uintptr_t>(cand);
                if (rectHits == 0u) compRectRva = target;
                else if (compRectRva != target) return {};
                ++rectHits;
            }
        }
    }
    if (rectHits != 2u || !compRectRva) return {};
    info.compositeRectRva = compRectRva;

    // Step C: CompositeRect -> StrokeToLayer (2 calls after cmp dword ptr [rdi+0x1a8], 0)
    // AND Wet16StrokeToLayer (2 calls after cmp dword ptr [rdi+0x190], 0 in the same dispatch!).
    if (!readWin(compRectRva, 0x760u, buf)) return {};
    uintptr_t stlRva = 0;
    uint32_t stlHits = 0;
    uintptr_t wet16Rva = 0;
    uint32_t wet16Hits = 0;
    for (size_t i = 0; i + 21u <= buf.size(); ++i) {
        if (buf[i] == 0x83u && buf[i + 1] == 0xbfu &&
            buf[i + 2] == 0xa8u && buf[i + 3] == 0x01u && buf[i + 4] == 0x00u && buf[i + 5] == 0x00u && buf[i + 6] == 0x00u &&
            buf[i + 7] == 0x74u && buf[i + 8] == 0x07u &&
            buf[i + 9] == 0xe8u && buf[i + 14] == 0xebu && buf[i + 16] == 0xe8u) {
            int32_t rel = 0;
            std::memcpy(&rel, buf.data() + i + 17u, sizeof(rel));
            const int64_t cand = static_cast<int64_t>(compRectRva + i + 21u) + static_cast<int64_t>(rel);
            if (cand >= static_cast<int64_t>(textBegin) && cand + 0x460 <= static_cast<int64_t>(textEnd)) {
                const uintptr_t target = static_cast<uintptr_t>(cand);
                if (stlHits == 0u) stlRva = target;
                else if (stlRva != target) return {};
                ++stlHits;
            }
        }
        if (buf[i] == 0x83u && buf[i + 1] == 0xbfu &&
            buf[i + 2] == 0x90u && buf[i + 3] == 0x01u && buf[i + 4] == 0x00u && buf[i + 5] == 0x00u && buf[i + 6] == 0x00u &&
            buf[i + 7] == 0x74u && buf[i + 8] == 0x07u &&
            buf[i + 9] == 0xe8u && buf[i + 14] == 0xebu) {
            int32_t rel = 0;
            std::memcpy(&rel, buf.data() + i + 10u, sizeof(rel));
            const int64_t cand = static_cast<int64_t>(compRectRva + i + 14u) + static_cast<int64_t>(rel);
            if (cand >= static_cast<int64_t>(textBegin) && cand + 0x200 <= static_cast<int64_t>(textEnd)) {
                const uintptr_t target = static_cast<uintptr_t>(cand);
                if (wet16Hits == 0u) wet16Rva = target;
                else if (wet16Rva != target) wet16Rva = 0;
                ++wet16Hits;
            }
        }
    }
    if (stlHits != 2u || !stlRva) return {};
    info.strokeToLayerRva = stlRva;
    if (wet16Hits == 2u && wet16Rva != 0 && wet16Rva != stlRva) {
        info.wet16StrokeToLayerRva = wet16Rva;
    }

    // Step D: Inside StrokeToLayer, extract flagOff, accessorMoveToRva, and colorROff dynamically.
    if (!readWin(stlRva, 0x460u, buf)) return {};
    for (size_t i = 0; i + 7u <= 0x100u && i + 7u <= buf.size(); ++i) {
        if (buf[i] == 0x83u && (buf[i + 1] == 0xb9u || buf[i + 1] == 0xbbu) && buf[i + 6] == 0x00u) {
            uint32_t disp = 0;
            std::memcpy(&disp, buf.data() + i + 2u, sizeof(disp));
            if (disp >= 0x1c0u && disp <= 0x200u) {
                info.flagOff = disp;
                break;
            }
        }
    }
    for (size_t i = 0x80u; i + 9u <= 0x280u && i + 9u <= buf.size(); ++i) {
        if (buf[i] == 0x48u && buf[i + 1] == 0x8bu && buf[i + 2] == 0x4bu && buf[i + 3] == 0x60u && buf[i + 4] == 0xe8u) {
            int32_t rel = 0;
            std::memcpy(&rel, buf.data() + i + 5u, sizeof(rel));
            const int64_t cand = static_cast<int64_t>(stlRva + i + 9u) + static_cast<int64_t>(rel);
            if (cand >= static_cast<int64_t>(textBegin) && cand < static_cast<int64_t>(textEnd)) {
                info.accessorMoveToRva = static_cast<uintptr_t>(cand);
                break;
            }
        }
    }
    for (size_t i = 0x280u; i + 24u <= 0x440u && i + 24u <= buf.size(); ++i) {
        if (buf[i] == 0x44u && buf[i + 1] == 0x0fu && buf[i + 2] == 0xb6u && (buf[i + 3] & 0xc7u) == 0x83u &&
            buf[i + 8] == 0x44u && buf[i + 9] == 0x0fu && buf[i + 10] == 0xb6u && (buf[i + 11] & 0xc7u) == 0x83u &&
            buf[i + 16] == 0x44u && buf[i + 17] == 0x0fu && buf[i + 18] == 0xb6u && (buf[i + 19] & 0xc7u) == 0x83u) {
            uint32_t d0 = 0, d1 = 0, d2 = 0;
            std::memcpy(&d0, buf.data() + i + 4u, sizeof(d0));
            std::memcpy(&d1, buf.data() + i + 12u, sizeof(d1));
            std::memcpy(&d2, buf.data() + i + 20u, sizeof(d2));
            if (d0 >= 0x1c0u && d0 <= 0x1dcu && d1 == d0 + 4u && d2 == d0 + 8u) {
                info.colorROff = d0;
                break;
            }
        }
    }
    if (!info.flagOff || !info.accessorMoveToRva || !info.colorROff) return {};
    return info;
}

struct DirtyAllocTile {
    int32_t tileL = 0;
    int32_t tileT = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    void* blockHandle = nullptr;
    uintptr_t pagedBlock = 0;
};

// Enumerate ONLY allocated tiles of `imagePtr` whose grid bounds intersect [rx0, ry0, rx1, ry1).
// Eliminates false gRej=1024 rejections from untouched pooled/prior-stroke tiles outside dirtyRect!
bool CollectDirtyRectAllocatedTiles(uintptr_t imagePtr, int32_t rx0, int32_t ry0, int32_t rx1, int32_t ry1,
                                    std::vector<DirtyAllocTile>& outTiles) noexcept {
    outTiles.clear();
    if (!imagePtr || rx0 >= rx1 || ry0 >= ry1) return false;
    const auto* img = reinterpret_cast<const void*>(imagePtr);
    const int32_t imgW = SafeLoadI32(img, 0x60);
    const int32_t imgH = SafeLoadI32(img, 0x64);
    const int32_t tilesX = SafeLoadI32(img, 0x90);
    const int32_t shiftX = SafeLoadI32(img, 0xc8);
    const int32_t shiftY = SafeLoadI32(img, 0xcc);
    if (imgW <= 0 || imgH <= 0 || tilesX <= 0 || shiftX < 4 || shiftX > 12 || shiftY < 4 || shiftY > 12) {
        return false;
    }
    const uintptr_t trBegin = SafeLoadPtr(img, 0x100u);
    const uintptr_t trEnd = SafeLoadPtr(img, 0x108u);
    if (trBegin < 0x10000u || trEnd <= trBegin) return false;
    constexpr uint64_t kTileRecordSize = 0x48u;
    const uint64_t byteSpan = trEnd - trBegin;
    if ((byteSpan % kTileRecordSize) != 0u) return false;
    const uint64_t total = byteSpan / kTileRecordSize;
    if (total == 0u || total > 65536u) return false;

    const int32_t cx0 = (std::max)(rx0, 0);
    const int32_t cy0 = (std::max)(ry0, 0);
    const int32_t cx1 = (std::min)(rx1, imgW);
    const int32_t cy1 = (std::min)(ry1, imgH);
    if (cx0 >= cx1 || cy0 >= cy1) return true;

    const int32_t tileW = 1 << shiftX;
    const int32_t tileH = 1 << shiftY;
    const int32_t txMin = cx0 >> shiftX;
    const int32_t txMax = (cx1 - 1) >> shiftX;
    const int32_t tyMin = cy0 >> shiftY;
    const int32_t tyMax = (cy1 - 1) >> shiftY;
    try {
        for (int32_t ty = tyMin; ty <= tyMax; ++ty) {
            for (int32_t tx = txMin; tx <= txMax; ++tx) {
                const int64_t tileIdx = int64_t(ty) * int64_t(tilesX) + int64_t(tx);
                if (tileIdx < 0 || uint64_t(tileIdx) >= total) return false;
                void* bh = reinterpret_cast<void*>(trBegin + uint64_t(tileIdx) * kTileRecordSize + 0x38u);
                const uintptr_t blk = SafeLoadPtr(bh, 0);
                if (!blk) continue;
                const int32_t tL = tx << shiftX;
                const int32_t tT = ty << shiftY;
                const int32_t tR = (std::min)(imgW, tL + tileW);
                const int32_t tB = (std::min)(imgH, tT + tileH);
                if (tR <= tL || tB <= tT) continue;
                outTiles.push_back({tL, tT, static_cast<uint32_t>(tR - tL), static_cast<uint32_t>(tB - tT), bh, blk});
            }
        }
    } catch (...) {
        return false;
    }
    return true;
}

// Verifies whether an allocated, non-VRAM stroke-alpha tile is 100% zero inside [sx0..sx1, sy0..sy1).
// Uses the stroke alpha accessor (comp+0x160 / comp+0x170) so pitch/step are exact (0-LSB safe!).
bool IsZeroStrokeAlphaSubRect(AccessorMoveToFn moveTo, uintptr_t readerPtr, uintptr_t expectedImg,
                              int32_t sx0, int32_t sy0, int32_t sx1, int32_t sy1) noexcept {
    if (!moveTo || !readerPtr || !expectedImg || sx0 >= sx1 || sy0 >= sy1) return false;
    if (SafeLoadPtr(reinterpret_cast<const void*>(readerPtr), 8u) != expectedImg) return false;
    const bool prevInternal = gInVramHostInternal;
    gInVramHostInternal = true;
    struct InternalReset {
        bool prev;
        ~InternalReset() noexcept { gInVramHostInternal = prev; }
    } internalReset{prevInternal};
    try {
        moveTo(reinterpret_cast<void*>(readerPtr), sx0, sy0);
        const auto* rp = reinterpret_cast<const uint8_t*>(readerPtr);
        const auto* rCache = rp + 0x38u;
        const auto* aPtr = Load<const uint8_t*>(rp, 0x58u);
        if (!aPtr) return true; // Unallocated / blank tile -> mathematically 0 alpha
        const int32_t rL = Load<int32_t>(rCache, 0x38u);
        const int32_t rT = Load<int32_t>(rCache, 0x3cu);
        const int32_t rR = Load<int32_t>(rCache, 0x40u);
        const int32_t rB = Load<int32_t>(rCache, 0x44u);
        const int32_t aStep = Load<int32_t>(rCache, 0x64u);
        const int32_t aPitch = Load<int32_t>(rp, 0xa0u);
        const uint32_t subW = static_cast<uint32_t>(sx1 - sx0);
        const uint32_t subH = static_cast<uint32_t>(sy1 - sy0);
        if (aStep != 2 || sx0 < rL || sy0 < rT || sx1 > rR || sy1 > rB || aPitch < int32_t(subW) * 2) {
            return false;
        }
        const size_t rowBytes = size_t(subW) * 2u;
        for (uint32_t dy = 0; dy < subH; ++dy) {
            const uint8_t* row = aPtr + size_t(dy) * size_t(aPitch);
            size_t off = 0;
            uint64_t acc = 0;
            for (; off + 8u <= rowBytes; off += 8u) {
                uint64_t v = 0;
                std::memcpy(&v, row + off, 8u);
                acc |= v;
            }
            if (acc != 0u) return false;
            for (; off < rowBytes; ++off) {
                if (row[off] != 0u) return false;
            }
        }
        return true;
    } catch (...) {
        return false;
    }
}

// Phase 17A + Phase 22A/B: Exact CSP 5.2.0 (0x27305f0 -> 0x8d8330: [sub+0x24], AND 0x272cc80
// entry guard: cmp dword ptr [sub+0x08], 0; jle noop!) & UDM 4.0.5 comp+0x38 IsActive predicate.
// When ep+0x164==1 && sub!=null && *(sub+0x08)<=0, 0x272cc80 is a 100% mathematical NO-OP!
// Diagnostic bits (outDiag):
//   bit0 = ep!=0, bit1 = (ep+0x164==1), bit2 = (sub!=0),
//   bit3 = (*(sub+0x24)!=0), bit4 = (*(sub+0x08)>0), bit5 = (ep+0x18!=0).
bool IsExtraCompositeEffectActive(const void* ep, bool isUdm, uint32_t* outDiag = nullptr) noexcept {
    if (!ep) {
        if (outDiag) *outDiag = 0u;
        return false;
    }
    uint32_t diag = 1u;
    const int32_t mode164 = SafeLoadI32(ep, 0x164);
    if (!isUdm && mode164 == 1) {
        diag |= 2u;
        const uintptr_t sub = SafeLoadPtr(ep, 0x168u);
        if (sub != 0) {
            diag |= 4u;
            const bool f24 = SafeLoadI32(reinterpret_cast<const void*>(sub), 0x24) != 0;
            const bool f08 = SafeLoadI32(reinterpret_cast<const void*>(sub), 0x08) > 0;
            if (f24) diag |= 8u;
            if (f08) diag |= 16u;
            if (outDiag) *outDiag = diag;
            return f24 && f08;
        }
    }
    const bool f18 = SafeLoadI32(ep, 0x18) != 0;
    if (f18) diag |= 32u;
    if (outDiag) *outDiag = diag;
    return f18;
}

bool HandleStrokeToLayerGpuImpl(void* comp, const int32_t* rect, bool isWet16Direct = false) noexcept {
    auto& e = Engine();
    if (gInGpuStrokeToLayer || !comp || !rect) return false;
    const int32_t rx0 = rect[0], ry0 = rect[1], rx1 = rect[2], ry1 = rect[3];
    if (rx0 >= rx1 || ry0 >= ry1) return false;
    if (!e.ActiveFast() || !e.gpuCompositeReady_.load(std::memory_order_acquire) ||
        !e.gpuCompositeEnabled_.load(std::memory_order_acquire) || !e.calls_.accessorMoveTo) {
        return false;
    }
    if (e.activeSlots_.load(std::memory_order_acquire) == 0 &&
        e.pendingAsyncDabs_.load(std::memory_order_acquire) == 0) {
        return false;
    }
    uint32_t diagFlags = 0u;
    auto rejectGpuComp = [&](uint32_t mask) noexcept -> bool {
        e.gpuCompositeLastRejectMask_.store(mask, std::memory_order_relaxed);
        e.compositeDiagFlags_.store(diagFlags, std::memory_order_relaxed);
        return false;
    };

    // SEH-safe precondition check on StrokeCompositor (comp)
    const bool isUdm = (BrushLabProfileV2::Active().hostFamily == CspProfileV2::HostFamily::UdmPro) ||
                       BrushLabR67Sampling::gUdm405ContextLayout.load(std::memory_order_relaxed);
    const uintptr_t destImg = SafeLoadPtr(comp, 0x50u);
    const uintptr_t destReader = SafeLoadPtr(comp, 0x60u);
    uintptr_t baseImg = SafeLoadPtr(comp, 0x68u);
    uintptr_t baseReader = SafeLoadPtr(comp, 0x78u);
    if (!destImg || !destReader) return rejectGpuComp(1u);
    const int32_t activeFlag = SafeLoadI32(comp, e.stlFlagOff_);
    const uintptr_t strokeAlphaImg = isWet16Direct
        ? SafeLoadPtr(comp, activeFlag != 0 ? 0xc0u : 0xb0u)
        : SafeLoadPtr(comp, activeFlag != 0 ? 0x90u : 0x80u);
    if (!strokeAlphaImg || strokeAlphaImg == destImg || (!isWet16Direct && strokeAlphaImg == baseImg)) {
        return rejectGpuComp(2u);
    }

    bool dualActive = false;
    uintptr_t dualAlphaImg = 0u;
    uintptr_t acc170 = 0u;
    uintptr_t strokeColorImg = 0u;
    bool usePerPixelStrokeColor = false;
    uint32_t dualBlendMode = 0u;
    int32_t blendMode = 0;
    uint32_t constR = 0u, constG = 0u, constB = 0u;
    bool colorMixNormTransOn = false;
    ColorMixMath::ColorMixBrushStateV2 colorMixSt{};

    const uintptr_t extraObj = SafeLoadPtr(comp, 0x38u);
    uint32_t extraDiag = 0u;
    const bool extraActive = (extraObj != 0) &&
        IsExtraCompositeEffectActive(reinterpret_cast<const void*>(extraObj), isUdm, &extraDiag);
    diagFlags |= (extraDiag & 0xFFu);
    if (extraActive) {
        return rejectGpuComp(16u);
    }
    const uint32_t fmtFlags = static_cast<uint32_t>(SafeLoadI32(comp, 0x198));
    if ((fmtFlags & 0x20u) == 0u) return rejectGpuComp(32u); // 32-bit RGBA color layer only
    const int32_t opacity = SafeLoadI32(comp, 0x1a4);
    if (opacity <= 0 || opacity > 32768) return rejectGpuComp(128u);
    const uint32_t alphaWriteEnabled = (SafeLoadI32(comp, 0x1a0) != 0) ? 1u : 0u;
    const uintptr_t selMaskImg = SafeLoadPtr(comp, 0x140u);
    const uintptr_t selMaskReader = SafeLoadPtr(comp, 0x150u);
    if (selMaskImg && selMaskImg == strokeAlphaImg) return rejectGpuComp(256u);
    const int32_t maskOffX = SafeLoadI32(comp, 0x158);
    const int32_t maskOffY = SafeLoadI32(comp, 0x15c);

    if (isWet16Direct) {
        if (SafeLoadI32(comp, 0x1ac) != 0) return rejectGpuComp(8u);
        if (!e.gpuDestResidentEnabled_.load(std::memory_order_acquire)) return rejectGpuComp(1024u);
        strokeColorImg = strokeAlphaImg;
        usePerPixelStrokeColor = true;
        // Fast path (CSP 0x27d5d85..0x27d5eef): opacity==100% && !selMask never reads BaseLayer!
        if (opacity >= 32768 && !selMaskReader) {
            baseImg = 0u;
            baseReader = 0u;
        }
    } else {
        // Phase 22A/22B + Phase 24A:
        //   - comp+0x168 = per-pixel StrokeColor accessor (comp+0xb0 / comp+0xc0); BGRX already resident in gStrokePool.y or gWetPool!
        //   - comp+0x170 + comp+0x184 = Dual Brush secondary StrokeAlpha (comp+0xe0 / comp+0xf0), fused on GPU for
        //     all 13 CSP alpha-mask combine modes (comp+0x188 in 0..12, comp+0x18c == 0, comp+0x178 == null)!
        const uintptr_t acc168 = SafeLoadPtr(comp, 0x168u);
        acc170 = SafeLoadPtr(comp, 0x170u);
        const uintptr_t acc178 = SafeLoadPtr(comp, 0x178u);
        const bool dualFlag = (SafeLoadI32(comp, 0x184) != 0);
        const bool dualColorBlend = (SafeLoadI32(comp, 0x18c) != 0);
        dualBlendMode = static_cast<uint32_t>(SafeLoadI32(comp, 0x188));
        if (acc168 != 0) diagFlags |= (1u << 8);
        if (acc170 != 0) diagFlags |= (1u << 9);
        if (acc178 != 0) diagFlags |= (1u << 10);
        if (dualFlag) diagFlags |= (1u << 13);

        if (acc178 != 0) {
            return rejectGpuComp(4u);
        }
        if (dualFlag || acc170 != 0) {
            if (!dualFlag || dualColorBlend || dualBlendMode > 12u) {
                return rejectGpuComp(4u);
            }
            dualAlphaImg = SafeLoadPtr(comp, activeFlag != 0 ? 0xf0u : 0xe0u);
            if (!dualAlphaImg || dualAlphaImg == destImg || dualAlphaImg == baseImg ||
                dualAlphaImg == strokeAlphaImg) {
                return rejectGpuComp(4u);
            }
            dualActive = true;
        }
        if (acc168 != 0) {
            strokeColorImg = SafeLoadPtr(comp, activeFlag != 0 ? 0xc0u : 0xb0u);
            if (!strokeColorImg || strokeColorImg == destImg || strokeColorImg == baseImg ||
                strokeColorImg == strokeAlphaImg) {
                return rejectGpuComp(4u);
            }
            usePerPixelStrokeColor = true;
        }
        if (SafeLoadI32(comp, 0x180) != 0 ||
            SafeLoadI32(comp, 0x190) != 0 || SafeLoadI32(comp, 0x194) != 0 ||
            SafeLoadI32(comp, 0x1a8) != 0 || SafeLoadI32(comp, 0x1ac) != 0 ||
            SafeLoadI32(comp, 0x1b8) != 0) {
            return rejectGpuComp(8u);
        }
        blendMode = SafeLoadI32(comp, 0x19c);
        if (!e.mockMode_) QueryCompanionColorMixStateV2(colorMixSt);
        colorMixNormTransOn = (!e.mockMode_ &&
            (colorMixSt.flags & ColorMixMath::kStateFlagNormTrans) != 0u &&
            (colorMixSt.flags & ColorMixMath::kStateFlagTransparentFg) == 0u);
        if (!BrushLabVram::IsSupportedGpuStrokeBlendModeForNormTrans(blendMode, colorMixNormTransOn, alphaWriteEnabled != 0u)) {
            return rejectGpuComp(64u);
        }
        constR = static_cast<uint32_t>(SafeLoadI32(comp, e.stlColorROff_)) & 0xFFu;
        constG = static_cast<uint32_t>(SafeLoadI32(comp, e.stlColorROff_ + 4u)) & 0xFFu;
        constB = static_cast<uint32_t>(SafeLoadI32(comp, e.stlColorROff_ + 8u)) & 0xFFu;
    }

    // Dirty-rect scoped completeness check: verify EVERY allocated tile in strokeAlphaImg (and
    // dualAlphaImg if Dual Brush) intersecting dirtyRect is either resident in VRAM OR verified
    // 100% zero-alpha in RAM (untouched pooled tile from an earlier stroke -> 0-LSB NO-OP!).
    std::vector<DirtyAllocTile> primaryAllocTiles;
    if (!CollectDirtyRectAllocatedTiles(strokeAlphaImg, rx0, ry0, rx1, ry1, primaryAllocTiles)) {
        return rejectGpuComp(512u);
    }
    std::vector<DirtyAllocTile> dualAllocTiles;
    if (dualActive) {
        if (!CollectDirtyRectAllocatedTiles(dualAlphaImg, rx0, ry0, rx1, ry1, dualAllocTiles)) {
            return rejectGpuComp(512u);
        }
    }
    if (primaryAllocTiles.empty() && dualAllocTiles.empty()) {
        return rejectGpuComp(1024u);
    }

    struct CompositeTilePair {
        int32_t tileL = 0;
        int32_t tileT = 0;
        uint32_t width = 0;
        uint32_t height = 0;
        bool hasPrimary = false;
        BrushLabVram::TileKey primaryKey{};
        bool hasWet = false;
        BrushLabVram::TileKey wetKey{};
        bool hasDual = false;
        BrushLabVram::TileKey dualKey{};
    };
    std::vector<CompositeTilePair> tilePairs;
    std::vector<DirtyAllocTile> missingPrimaryTiles;
    std::vector<DirtyAllocTile> missingDualTiles;
    bool colorImageMismatch = false;
    bool untrackedOrPinnedMissing = false;
    bool useWetPoolM2Stroke = false;
    try {
        std::lock_guard<std::mutex> hl(e.hostMutex_);
        if (!primaryAllocTiles.empty()) {
            if (isWet16Direct) {
                auto wit = e.vramWetStrokeTiles_.find(strokeAlphaImg);
                if (wit == e.vramWetStrokeTiles_.end()) {
                    untrackedOrPinnedMissing = true;
                } else {
                    for (const auto& dt : primaryAllocTiles) {
                        bool found = false;
                        for (const auto& tracked : wit->second) {
                            if (tracked.alphaBlock == dt.pagedBlock &&
                                tracked.colorBlock == dt.pagedBlock &&
                                tracked.key.alphaImage == strokeAlphaImg &&
                                tracked.key.tileL == dt.tileL && tracked.key.tileT == dt.tileT &&
                                tracked.key.width == dt.width && tracked.key.height == dt.height) {
                                CompositeTilePair tp{};
                                tp.tileL = dt.tileL; tp.tileT = dt.tileT; tp.width = dt.width; tp.height = dt.height;
                                tp.hasWet = true; tp.wetKey = tracked.key;
                                tilePairs.push_back(tp);
                                found = true;
                                break;
                            }
                        }
                        if (!found) {
                            untrackedOrPinnedMissing = true;
                            break;
                        }
                    }
                }
            } else {
                auto it = e.vramStrokeAlphaTiles_.find(strokeAlphaImg);
                auto wit = (it == e.vramStrokeAlphaTiles_.end() && usePerPixelStrokeColor && !dualActive)
                    ? e.vramWetStrokeTiles_.find(strokeAlphaImg)
                    : e.vramWetStrokeTiles_.end();
                if (wit != e.vramWetStrokeTiles_.end()) {
                    useWetPoolM2Stroke = true;
                    for (const auto& dt : primaryAllocTiles) {
                        bool found = false;
                        for (const auto& tracked : wit->second) {
                            if (tracked.alphaBlock == dt.pagedBlock &&
                                tracked.key.tileL == dt.tileL && tracked.key.tileT == dt.tileT &&
                                tracked.key.width == dt.width && tracked.key.height == dt.height) {
                                if (tracked.key.colorImage != strokeColorImg) {
                                    colorImageMismatch = true;
                                } else {
                                    CompositeTilePair tp{};
                                    tp.tileL = dt.tileL; tp.tileT = dt.tileT; tp.width = dt.width; tp.height = dt.height;
                                    tp.hasWet = true; tp.wetKey = tracked.key;
                                    tilePairs.push_back(tp);
                                }
                                found = true;
                                break;
                            }
                        }
                        if (colorImageMismatch) break;
                        if (!found) {
                            if (e.pinnedBlocks_.find(dt.pagedBlock) != e.pinnedBlocks_.end() ||
                                e.destPinnedBlocks_.find(dt.pagedBlock) != e.destPinnedBlocks_.end()) {
                                untrackedOrPinnedMissing = true;
                                break;
                            }
                            missingPrimaryTiles.push_back(dt);
                        }
                    }
                } else if (!dualActive && it == e.vramStrokeAlphaTiles_.end()) {
                    // Stroke image is not tracked in VramTilePool or VramWetTilePool:
                    // NEVER probe stale host RAM via IsZeroStrokeAlphaSubRect or swallow origStrokeToLayer!
                    untrackedOrPinnedMissing = true;
                } else {
                    for (const auto& dt : primaryAllocTiles) {
                        bool found = false;
                        if (it != e.vramStrokeAlphaTiles_.end()) {
                            for (const auto& tracked : it->second) {
                                if (tracked.alphaBlock == dt.pagedBlock &&
                                    tracked.key.tileL == dt.tileL && tracked.key.tileT == dt.tileT &&
                                    tracked.key.width == dt.width && tracked.key.height == dt.height) {
                                    if (usePerPixelStrokeColor && tracked.key.colorImage != strokeColorImg) {
                                        colorImageMismatch = true;
                                    } else {
                                        CompositeTilePair tp{};
                                        tp.tileL = dt.tileL; tp.tileT = dt.tileT; tp.width = dt.width; tp.height = dt.height;
                                        tp.hasPrimary = true; tp.primaryKey = tracked.key;
                                        tilePairs.push_back(tp);
                                    }
                                    found = true;
                                    break;
                                }
                            }
                        }
                        if (colorImageMismatch) break;
                        if (!found) {
                            if (e.pinnedBlocks_.find(dt.pagedBlock) != e.pinnedBlocks_.end() ||
                                e.destPinnedBlocks_.find(dt.pagedBlock) != e.destPinnedBlocks_.end()) {
                                // Tile is pinned/dirty in VRAM: host RAM is stale!
                                untrackedOrPinnedMissing = true;
                                break;
                            }
                            missingPrimaryTiles.push_back(dt);
                        }
                    }
                }
            }
        }
        if (!colorImageMismatch && !untrackedOrPinnedMissing && dualActive && !dualAllocTiles.empty()) {
            auto dit = e.vramStrokeAlphaTiles_.find(dualAlphaImg);
            for (const auto& dt : dualAllocTiles) {
                bool found = false;
                if (dit != e.vramStrokeAlphaTiles_.end()) {
                    for (const auto& tracked : dit->second) {
                        if (tracked.alphaBlock == dt.pagedBlock &&
                            tracked.key.tileL == dt.tileL && tracked.key.tileT == dt.tileT &&
                            tracked.key.width == dt.width && tracked.key.height == dt.height) {
                            bool matched = false;
                            for (auto& tp : tilePairs) {
                                if (tp.tileL == dt.tileL && tp.tileT == dt.tileT &&
                                    tp.width == dt.width && tp.height == dt.height) {
                                    tp.hasDual = true;
                                    tp.dualKey = tracked.key;
                                    matched = true;
                                    break;
                                }
                            }
                            if (!matched) {
                                CompositeTilePair tp{};
                                tp.tileL = dt.tileL; tp.tileT = dt.tileT; tp.width = dt.width; tp.height = dt.height;
                                tp.hasDual = true; tp.dualKey = tracked.key;
                                tilePairs.push_back(tp);
                            }
                            found = true;
                            break;
                        }
                    }
                }
                if (!found) {
                    if (e.pinnedBlocks_.find(dt.pagedBlock) != e.pinnedBlocks_.end() ||
                        e.destPinnedBlocks_.find(dt.pagedBlock) != e.destPinnedBlocks_.end()) {
                        untrackedOrPinnedMissing = true;
                        break;
                    }
                    missingDualTiles.push_back(dt);
                }
            }
        }
    } catch (...) {
        return false;
    }
    if (colorImageMismatch) {
        return rejectGpuComp(4u);
    }
    if (untrackedOrPinnedMissing || tilePairs.empty()) {
        return rejectGpuComp(1024u);
    }

    // Any allocated dirty-rect tile not in VRAM must be 100% zero-alpha in RAM to skip safely.
    if (!missingPrimaryTiles.empty()) {
        const uintptr_t strokeAlphaReader = SafeLoadPtr(comp, 0x160u);
        for (const auto& dt : missingPrimaryTiles) {
            const int32_t sx0 = (std::max)(rx0, dt.tileL);
            const int32_t sy0 = (std::max)(ry0, dt.tileT);
            const int32_t sx1 = (std::min)(rx1, dt.tileL + static_cast<int32_t>(dt.width));
            const int32_t sy1 = (std::min)(ry1, dt.tileT + static_cast<int32_t>(dt.height));
            if (sx0 >= sx1 || sy0 >= sy1) continue;
            if (!IsZeroStrokeAlphaSubRect(e.calls_.accessorMoveTo, strokeAlphaReader, strokeAlphaImg, sx0, sy0, sx1, sy1)) {
                diagFlags |= (1u << 15);
                return rejectGpuComp(1024u);
            }
        }
    }
    if (!missingDualTiles.empty()) {
        for (const auto& dt : missingDualTiles) {
            const int32_t sx0 = (std::max)(rx0, dt.tileL);
            const int32_t sy0 = (std::max)(ry0, dt.tileT);
            const int32_t sx1 = (std::min)(rx1, dt.tileL + static_cast<int32_t>(dt.width));
            const int32_t sy1 = (std::min)(ry1, dt.tileT + static_cast<int32_t>(dt.height));
            if (sx0 >= sx1 || sy0 >= sy1) continue;
            if (!IsZeroStrokeAlphaSubRect(e.calls_.accessorMoveTo, acc170, dualAlphaImg, sx0, sy0, sx1, sy1)) {
                diagFlags |= (1u << 15);
                return rejectGpuComp(1024u);
            }
        }
    }

    if (usePerPixelStrokeColor) {
        diagFlags |= (1u << 11) | (1u << 12);
    }
    if (dualActive) {
        diagFlags |= (1u << 14);
    }
    e.compositeDiagFlags_.store(diagFlags, std::memory_order_relaxed);

    // Prepare DestLayer / BaseLayer / SelMask tile views on HostThread with balanced temp pins.
    // Supports shifted/straddling DestLayer, BaseLayer, and SelMask tile grids via sub-rect splitting.
    bool accepted = false;
    uint32_t fbReasonBits = 0u;
    {
        struct TempPinGuard {
            EngineState& eng;
            std::vector<uintptr_t> pins;
            ~TempPinGuard() noexcept {
                for (uintptr_t blk : pins) {
                    eng.CallUnpinInternal(blk);
                }
            }
            bool HasPin(uintptr_t blk) const noexcept {
                return std::find(pins.begin(), pins.end(), blk) != pins.end();
            }
        } pinGuard{e, {}};

        auto lookupBlockHandle = [](uintptr_t imagePtr, int32_t tileIdx, void*& outBh, uintptr_t& outBlk) noexcept -> bool {
            if (!imagePtr || tileIdx < 0) return false;
            const auto* img = reinterpret_cast<const void*>(imagePtr);
            const uintptr_t trBegin = SafeLoadPtr(img, 0x100u);
            const uintptr_t trEnd = SafeLoadPtr(img, 0x108u);
            constexpr uint64_t kTileRecordSize = 0x48u;
            if (trBegin < 0x10000u || trEnd <= trBegin || ((trEnd - trBegin) % kTileRecordSize) != 0u) return false;
            if (uint64_t(tileIdx) >= (trEnd - trBegin) / kTileRecordSize) return false;
            outBh = reinterpret_cast<void*>(trBegin + uint64_t(tileIdx) * kTileRecordSize + 0x38u);
            outBlk = SafeLoadPtr(outBh, 0);
            return outBlk != 0;
        };

        std::vector<BrushLabVram::StrokeCompositeTileInput> inputs;
        std::vector<BrushLabVram::ColorMixPrefetchBaseTile> colorMixPrefetchTiles;
        std::vector<uint8_t> maskBytes;
        const bool colorMixWantBasePrefetch = false; // Vivid/Deep now live exclusively in Color Mixing (WetMix)
        bool colorMixSawAnyBase = false;
        bool prepOk = true;
        bool canDeferAll = e.gpuDestResidentEnabled_.load(std::memory_order_acquire);
        try {
            inputs.reserve(tilePairs.size());
            const bool prevInternal = gInVramHostInternal;
            gInVramHostInternal = true;
            struct InternalReset {
                bool prev;
                ~InternalReset() noexcept { gInVramHostInternal = prev; }
            } internalReset{prevInternal};

            for (const auto& tp : tilePairs) {
                const int32_t sx0 = (std::max)(rx0, tp.tileL);
                const int32_t sy0 = (std::max)(ry0, tp.tileT);
                const int32_t sx1 = (std::min)(rx1, tp.tileL + static_cast<int32_t>(tp.width));
                const int32_t sy1 = (std::min)(ry1, tp.tileT + static_cast<int32_t>(tp.height));
                if (sx1 <= sx0 || sy1 <= sy0) continue;

                // Split [sx0..sx1, sy0..sy1) along DestLayer / BaseLayer / SelMask tile boundaries
                // so offset/moved layers never fail single-tile bounds checks.
                for (int32_t curY = sy0; curY < sy1 && prepOk; ) {
                    int32_t bandBottom = sy1;
                    for (int32_t curX = sx0; curX < sx1 && prepOk; ) {
                        // 1. Seek DestLayer accessor at (curX, curY) (COW-detaches Dest tile cleanly!)
                        e.calls_.accessorMoveTo(reinterpret_cast<void*>(destReader), curX, curY);
                        const auto* dp = reinterpret_cast<const uint8_t*>(destReader);
                        const auto* dCache = dp + 0x38u;
                        const void* dData = Load<const void*>(dCache, 0x18u);
                        const int32_t dTileIdx = Load<int32_t>(dCache, 0x10u);
                        const int32_t dL = Load<int32_t>(dCache, 0x38u);
                        const int32_t dT = Load<int32_t>(dCache, 0x3cu);
                        const int32_t dR = Load<int32_t>(dCache, 0x40u);
                        const int32_t dB = Load<int32_t>(dCache, 0x44u);
                        const int32_t dAStep = Load<int32_t>(dCache, 0x64u);
                        const int32_t dAPitchBase = Load<int32_t>(dCache, 0x68u);
                        const int32_t dCPlane = Load<int32_t>(dCache, 0x58u);
                        const int32_t dCStep = Load<int32_t>(dCache, 0x5cu);
                        const int32_t dCPitchBase = Load<int32_t>(dCache, 0x60u);
                        auto* dAPtr = Load<uint8_t*>(dp, 0x58u);
                        auto* dCPtr = Load<uint8_t*>(dp, 0x60u);
                        const int32_t dAPitch = Load<int32_t>(dp, 0xa0u);
                        const int32_t dCPitch = Load<int32_t>(dp, 0x98u);
                        if (!dData || !dAPtr || !dCPtr || dAStep != 1 || dCStep != 4 ||
                            curX < dL || curY < dT || dR <= curX || dB <= curY) {
                            fbReasonBits |= (1u << 17);
                            prepOk = false;
                            break;
                        }
                        int32_t chunkX1 = (std::min)(sx1, dR);
                        int32_t chunkY1 = (std::min)(sy1, dB);

                        // 2. Optional Selection Mask bounds & tile clip
                        bool hasTileMask = false;
                        bool maskFullyOutside = false;
                        const uint8_t* mPtr = nullptr;
                        int32_t mPitch = 0;
                        if (selMaskReader) {
                            const int32_t mx0 = curX - maskOffX;
                            const int32_t my0 = curY - maskOffY;
                            e.calls_.accessorMoveTo(reinterpret_cast<void*>(selMaskReader), mx0, my0);
                            const auto* mp = reinterpret_cast<const uint8_t*>(selMaskReader);
                            mPtr = Load<const uint8_t*>(mp, 0x58u);
                            const auto* mCache = mp + 0x38u;
                            const int32_t mL = Load<int32_t>(mCache, 0x38u);
                            const int32_t mT = Load<int32_t>(mCache, 0x3cu);
                            const int32_t mR = Load<int32_t>(mCache, 0x40u);
                            const int32_t mB = Load<int32_t>(mCache, 0x44u);
                            if (!mPtr) {
                                // Advance past blank mask tile if bounds are valid, else skip remaining sub-rect.
                                if (mR > mx0 && mB > my0) {
                                    chunkX1 = (std::min)(chunkX1, mR + maskOffX);
                                    chunkY1 = (std::min)(chunkY1, mB + maskOffY);
                                }
                                maskFullyOutside = true;
                            } else {
                                const int32_t mStep = Load<int32_t>(mCache, 0x64u);
                                mPitch = Load<int32_t>(mp, 0xa0u);
                                if (mx0 < mL || my0 < mT || mR <= mx0 || mB <= my0 || mStep != 1) {
                                    fbReasonBits |= (1u << 16);
                                    prepOk = false;
                                    break;
                                }
                                chunkX1 = (std::min)(chunkX1, mR + maskOffX);
                                chunkY1 = (std::min)(chunkY1, mB + maskOffY);
                                hasTileMask = true;
                            }
                        }

                        // 3. Optional BaseLayer bounds & tile clip
                        bool hasBaseChunk = false;
                        const void* bData = nullptr;
                        int32_t bTileIdx = -1, bL = 0, bT = 0, bR = 0, bB = 0;
                        int32_t bAPitch = 0, bCPlane = 0, bCPitch = 0;
                        if (!maskFullyOutside && baseReader && baseImg) {
                            e.calls_.accessorMoveTo(reinterpret_cast<void*>(baseReader), curX, curY);
                            const auto* bp = reinterpret_cast<const uint8_t*>(baseReader);
                            const auto* bAPtr = Load<const uint8_t*>(bp, 0x58u);
                            if (bAPtr) {
                                const auto* bCache = bp + 0x38u;
                                bData = Load<const void*>(bCache, 0x18u);
                                bTileIdx = Load<int32_t>(bCache, 0x10u);
                                bL = Load<int32_t>(bCache, 0x38u);
                                bT = Load<int32_t>(bCache, 0x3cu);
                                bR = Load<int32_t>(bCache, 0x40u);
                                bB = Load<int32_t>(bCache, 0x44u);
                                const int32_t bAStep = Load<int32_t>(bCache, 0x64u);
                                bAPitch = Load<int32_t>(bCache, 0x68u);
                                bCPlane = Load<int32_t>(bCache, 0x58u);
                                const int32_t bCStep = Load<int32_t>(bCache, 0x5cu);
                                bCPitch = Load<int32_t>(bCache, 0x60u);
                                if (!bData || bAStep != 1 || bCStep != 4 ||
                                    curX < bL || curY < bT || bR <= curX || bB <= curY ||
                                    bR - bL <= 0 || bB - bT <= 0 || bR - bL > 256 || bB - bT > 256 ||
                                    bCPlane < 0 || bCPlane > 64 * 1024 * 1024) {
                                    fbReasonBits |= (1u << 19);
                                    prepOk = false;
                                    break;
                                }
                                chunkX1 = (std::min)(chunkX1, bR);
                                chunkY1 = (std::min)(chunkY1, bB);
                                hasBaseChunk = true;
                            }
                        }

                        if (chunkX1 <= curX || chunkY1 <= curY) {
                            fbReasonBits |= (1u << 17);
                            prepOk = false;
                            break;
                        }
                        bandBottom = (std::min)(bandBottom, chunkY1);

                        if (maskFullyOutside) {
                            curX = chunkX1;
                            continue;
                        }

                        const uint32_t subW = static_cast<uint32_t>(chunkX1 - curX);
                        const uint32_t subH = static_cast<uint32_t>(chunkY1 - curY);
                        if (dAPitch < int32_t(subW) || dCPitch < int32_t(subW) * 4) {
                            fbReasonBits |= (1u << 17);
                            prepOk = false;
                            break;
                        }

                        uint32_t tileMaskOffset = 0u;
                        if (hasTileMask) {
                            if (mPitch < int32_t(subW)) {
                                fbReasonBits |= (1u << 16);
                                prepOk = false;
                                break;
                            }
                            tileMaskOffset = static_cast<uint32_t>(maskBytes.size());
                            maskBytes.resize(size_t(tileMaskOffset) + size_t(subW) * size_t(subH));
                            for (uint32_t dy = 0; dy < subH; ++dy) {
                                std::memcpy(maskBytes.data() + tileMaskOffset + size_t(dy) * size_t(subW),
                                            mPtr + size_t(dy) * size_t(mPitch), subW);
                            }
                        }

                        void* dBh = nullptr;
                        uintptr_t dBlk = 0;
                        if (!lookupBlockHandle(destImg, dTileIdx, dBh, dBlk)) {
                            fbReasonBits |= (1u << 18);
                            prepOk = false;
                            break;
                        }
                        if (!pinGuard.HasPin(dBlk)) {
                            void* dPinned = e.CallPinForReadInternal(dBh);
                            if (!dPinned || dPinned != dData) {
                                if (dPinned) e.CallUnpinInternal(dBlk);
                                fbReasonBits |= (1u << 18);
                                prepOk = false;
                                break;
                            }
                            pinGuard.pins.push_back(dBlk);
                        }

                        BrushLabVram::StrokeCompositeTileInput in{};
                        if (tp.hasWet) {
                            in.wetStrokeKey = tp.wetKey;
                            in.subX0 = curX - tp.wetKey.tileL;
                            in.subY0 = curY - tp.wetKey.tileT;
                        } else if (tp.hasPrimary) {
                            in.strokeKey = tp.primaryKey;
                            in.subX0 = curX - tp.primaryKey.tileL;
                            in.subY0 = curY - tp.primaryKey.tileT;
                        }
                        if (tp.hasDual) {
                            in.hasDualStroke = true;
                            in.dualStrokeKey = tp.dualKey;
                            in.dualSubX0 = curX - tp.dualKey.tileL;
                            in.dualSubY0 = curY - tp.dualKey.tileT;
                        }
                        in.subW = subW;
                        in.subH = subH;
                        in.destAlphaData = dAPtr;
                        in.destAlphaPitch = dAPitch;
                        in.destColorData = dCPtr;
                        in.destColorPitch = dCPitch;
                        in.destPagedBlock = dBlk;
                        const int32_t dTileW = dR - dL;
                        const int32_t dTileH = dB - dT;
                        if (canDeferAll && dTileW > 0 && dTileH > 0 && dTileW <= 256 && dTileH <= 256 &&
                            dCPlane >= 0 && dCPlane <= 64 * 1024 * 1024 &&
                            dAPitchBase == dAPitch && dCPitchBase == dCPitch) {
                            in.destTileAlphaBase = const_cast<uint8_t*>(static_cast<const uint8_t*>(dData));
                            in.destTileColorBase = const_cast<uint8_t*>(static_cast<const uint8_t*>(dData)) + dCPlane;
                            in.destTileW = static_cast<uint32_t>(dTileW);
                            in.destTileH = static_cast<uint32_t>(dTileH);
                            in.destSubX0 = curX - dL;
                            in.destSubY0 = curY - dT;
                        } else {
                            canDeferAll = false;
                        }
                        in.hasMask = hasTileMask;
                        in.maskOffsetBytes = tileMaskOffset;

                        if (hasBaseChunk) {
                            void* bBh = nullptr;
                            uintptr_t bBlk = 0;
                            if (!lookupBlockHandle(baseImg, bTileIdx, bBh, bBlk) || bBlk == dBlk) {
                                fbReasonBits |= (1u << 19);
                                prepOk = false;
                                break;
                            }
                            if (!pinGuard.HasPin(bBlk)) {
                                void* bPinned = e.CallPinForReadInternal(bBh);
                                if (!bPinned || bPinned != bData) {
                                    if (bPinned) e.CallUnpinInternal(bBlk);
                                    fbReasonBits |= (1u << 19);
                                    prepOk = false;
                                    break;
                                }
                                pinGuard.pins.push_back(bBlk);
                            }
                            in.hasBase = true;
                            in.baseKey = {
                                baseImg, bL, bT,
                                static_cast<uint32_t>(bR - bL),
                                static_cast<uint32_t>(bB - bT)
                            };
                            in.baseHost.alphaData = const_cast<uint8_t*>(static_cast<const uint8_t*>(bData));
                            in.baseHost.alphaPitch = bAPitch;
                            in.baseHost.colorData = const_cast<uint8_t*>(static_cast<const uint8_t*>(bData)) + bCPlane;
                            in.baseHost.colorPitch = bCPitch;
                            in.baseHost.colorStep = 4;
                            in.baseHost.pagedBlock = bBlk;
                            in.baseHost.gen = kImmutableUnderlayGen;
                            in.baseSubX0 = curX - bL;
                            in.baseSubY0 = curY - bT;
                        }

                        inputs.push_back(in);
                        curX = chunkX1;
                    }
                    if (!prepOk || bandBottom <= curY) break;
                    curY = bandBottom;
                }
            }

            // Prefetch 1-tile BaseLayer ring around dirty rect for exact GPU ColorMix bristle-carry sampling!
            if (prepOk && colorMixWantBasePrefetch && !inputs.empty()) {
                auto packBaseKey = [](int32_t l, int32_t t) noexcept -> uint64_t {
                    return (uint64_t(static_cast<uint32_t>(l)) << 32) | uint64_t(static_cast<uint32_t>(t));
                };
                if (e.colorMixPrefetchedBaseImg_ != baseImg) {
                    e.colorMixPrefetchedBaseKeys_.clear();
                    e.colorMixPrefetchedBaseImg_ = baseImg;
                }
                for (const auto& in : inputs) {
                    if (in.hasBase) {
                        colorMixSawAnyBase = true;
                        e.colorMixPrefetchedBaseKeys_.insert(packBaseKey(in.baseKey.tileL, in.baseKey.tileT));
                    }
                }
                const int32_t baseWImg = SafeLoadI32(reinterpret_cast<const void*>(baseImg), 0x60);
                const int32_t baseHImg = SafeLoadI32(reinterpret_cast<const void*>(baseImg), 0x64);
                const int32_t step = 256;
                const int32_t dirtySpan = (std::max)(rx1 - rx0, ry1 - ry0);
                const int32_t ringPad = (dirtySpan > 200) ? (step * 2) : step;
                const size_t  maxPrefetch = (dirtySpan > 200) ? 48u : 24u;
                const int32_t pX0 = (std::max)(0, ((rx0 - ringPad) & ~(step - 1)));
                const int32_t pY0 = (std::max)(0, ((ry0 - ringPad) & ~(step - 1)));
                const int32_t pX1 = (baseWImg > 0) ? (std::min)(baseWImg - 1, rx1 + ringPad) : (rx1 + ringPad);
                const int32_t pY1 = (baseHImg > 0) ? (std::min)(baseHImg - 1, ry1 + ringPad) : (ry1 + ringPad);
                for (int32_t py = pY0; py <= pY1 && colorMixPrefetchTiles.size() < maxPrefetch; py += step) {
                    for (int32_t px = pX0; px <= pX1 && colorMixPrefetchTiles.size() < maxPrefetch; px += step) {
                        const uint64_t approxKey = packBaseKey(px & ~(step - 1), py & ~(step - 1));
                        if (e.colorMixPrefetchedBaseKeys_.find(approxKey) != e.colorMixPrefetchedBaseKeys_.end()) continue;
                        e.calls_.accessorMoveTo(reinterpret_cast<void*>(baseReader), px, py);
                        const auto* bp = reinterpret_cast<const uint8_t*>(baseReader);
                        const auto* bAPtr = Load<const uint8_t*>(bp, 0x58u);
                        if (!bAPtr) continue;
                        const auto* bCache = bp + 0x38u;
                        const void* bData = Load<const void*>(bCache, 0x18u);
                        const int32_t bTileIdx = Load<int32_t>(bCache, 0x10u);
                        const int32_t bL = Load<int32_t>(bCache, 0x38u);
                        const int32_t bT = Load<int32_t>(bCache, 0x3cu);
                        const int32_t bR = Load<int32_t>(bCache, 0x40u);
                        const int32_t bB = Load<int32_t>(bCache, 0x44u);
                        const int32_t bAStep = Load<int32_t>(bCache, 0x64u);
                        const int32_t bAPitch = Load<int32_t>(bCache, 0x68u);
                        const int32_t bCPlane = Load<int32_t>(bCache, 0x58u);
                        const int32_t bCStep = Load<int32_t>(bCache, 0x5cu);
                        const int32_t bCPitch = Load<int32_t>(bCache, 0x60u);
                        if (!bData || bAStep != 1 || bCStep != 4 || bR <= bL || bB <= bT ||
                            bR - bL > 256 || bB - bT > 256 || bCPlane < 0 || bCPlane > 64 * 1024 * 1024) {
                            continue;
                        }
                        const uint64_t exactKey = packBaseKey(bL, bT);
                        if (!e.colorMixPrefetchedBaseKeys_.insert(exactKey).second) continue;
                        void* bBh = nullptr;
                        uintptr_t bBlk = 0;
                        if (!lookupBlockHandle(baseImg, bTileIdx, bBh, bBlk)) continue;
                        if (!pinGuard.HasPin(bBlk)) {
                            void* bPinned = e.CallPinForReadInternal(bBh);
                            if (!bPinned || bPinned != bData) {
                                if (bPinned) e.CallUnpinInternal(bBlk);
                                continue;
                            }
                            pinGuard.pins.push_back(bBlk);
                        }
                        BrushLabVram::ColorMixPrefetchBaseTile pt{};
                        pt.key = {
                            baseImg, bL, bT,
                            static_cast<uint32_t>(bR - bL),
                            static_cast<uint32_t>(bB - bT)
                        };
                        pt.host.alphaData = const_cast<uint8_t*>(static_cast<const uint8_t*>(bData));
                        pt.host.alphaPitch = bAPitch;
                        pt.host.colorData = const_cast<uint8_t*>(static_cast<const uint8_t*>(bData)) + bCPlane;
                        pt.host.colorPitch = bCPitch;
                        pt.host.colorStep = 4;
                        pt.host.pagedBlock = bBlk;
                        pt.host.gen = 1u;
                        colorMixPrefetchTiles.push_back(pt);
                        colorMixSawAnyBase = true;
                    }
                }
            }
        } catch (...) {
            fbReasonBits |= (1u << 22);
            prepOk = false;
        }

        if (prepOk && inputs.empty()) {
            return true; // All tiles fully masked out
        }

        if (prepOk) {
            std::lock_guard<std::mutex> hl(e.hostMutex_);
            // Safety: confirm no DestLayer block is concurrently tracked inside VramTilePool/WetPool!
            bool destConflict = false;
            for (const auto& in : inputs) {
                if (e.pinnedBlocks_.find(in.destPagedBlock) != e.pinnedBlocks_.end()) {
                    destConflict = true;
                    break;
                }
            }
            if (destConflict) {
                fbReasonBits |= (1u << 20);
            } else {
                WorkerRequest req{};
                req.op = WorkerOp::CompositeStrokeToLayer;
                req.compositeParams.blendMode = static_cast<uint32_t>(blendMode);
                req.compositeParams.opacity = static_cast<uint32_t>(opacity);
                req.compositeParams.alphaWriteEnabled = alphaWriteEnabled;
                req.compositeParams.constR = constR;
                req.compositeParams.constG = constG;
                req.compositeParams.constB = constB;
                req.compositeParams.usePerPixelStrokeColor = usePerPixelStrokeColor ? 1u : 0u;
                req.compositeParams.dualActive = dualActive ? 1u : 0u;
                req.compositeParams.dualBlendMode = dualActive ? dualBlendMode : 0u;
                req.compositeParams.colorMixPaintMode = 0u;
                req.compositeParams.useColorMixSelfMixedColor = 0u;
                req.compositeParams.normalizeTransparent = colorMixNormTransOn ? 1u : 0u;
                req.compositeParams.normTransNonTs = (colorMixNormTransOn &&
                    (colorMixSt.flags & ColorMixMath::kStateFlagNormTransNonTs) != 0u) ? 1u : 0u;
                req.compositeParams.colorMixSoftOpaqueCap = 0u;
                req.compositeParams.colorMixingQ15 = (colorMixSt.reserved != 0u) ? colorMixSt.reserved : 14746u;
                req.compositeParams.useWetPoolM2Stroke = useWetPoolM2Stroke ? 1u : 0u;
                req.compositeParams.useWet16Direct = isWet16Direct ? 1u : 0u;
                req.compositeParams.enableWetM2Dither = (useWetPoolM2Stroke && colorMixSt.paintMode != 0u) ? 1u : 0u;
                e.colorMix_.SetLastAlphaWriteEnabled(alphaWriteEnabled);
                req.compositeTiles = &inputs;
                req.compositeMaskBytes = &maskBytes;
                req.deferDestReadback = canDeferAll &&
                    (inputs.size() <= BrushLabVram::VramDabDevice::kDestPoolMaxSlots);
                if ((!isWet16Direct || req.deferDestReadback) && e.ExecOnWorkerLocked(req) && req.compositeAccepted) {
                    accepted = true;
                    const uint32_t uCap = e.underlayPoolMaxSlots_.load(std::memory_order_acquire);
                    for (const auto& in : inputs) {
                        if (in.destPagedBlock) {
                            e.EraseMirroredUnderlayBlockLocked(in.destPagedBlock);
                        }
                    }
                    // P0-1: Mirror BaseLayer tiles uploaded by GPU StrokeToLayer into hostUnderlayMirroredKeys_
                    // so subsequent async WetM2 dabs immediately hit them without redundant sync upload.
                    if (uCap > 32u) {
                        for (const auto& in : inputs) {
                            if (in.hasBase && in.baseHost.alphaData && in.baseHost.colorData &&
                                in.baseHost.pagedBlock && in.baseHost.pagedBlock != in.destPagedBlock &&
                                in.baseKey.width && in.baseKey.height &&
                                (e.hostUnderlayMirroredKeys_.find(in.baseKey) != e.hostUnderlayMirroredKeys_.end() ||
                                 e.hostUnderlayMirroredKeys_.size() * 2u + 32u < uCap)) {
                                e.hostUnderlayMirroredKeys_[in.baseKey] = in.baseHost.pagedBlock;
                            }
                        }
                    }
                    if (req.destDeferred) {
                        for (const auto& in : inputs) {
                            if (in.destPagedBlock &&
                                e.destPinnedBlocks_.find(in.destPagedBlock) == e.destPinnedBlocks_.end()) {
                                auto pit = std::find(pinGuard.pins.begin(), pinGuard.pins.end(), in.destPagedBlock);
                                if (pit != pinGuard.pins.end()) {
                                    pinGuard.pins.erase(pit);
                                    e.destPinnedBlocks_.insert(in.destPagedBlock);
                                }
                            }
                        }
                        e.UpdatePinnedCountLocked();
                    }
                    e.gpuStrokeComposites_.fetch_add(1, std::memory_order_relaxed);
                    e.gpuStrokeCompositeTiles_.fetch_add(inputs.size(), std::memory_order_relaxed);
                    if (usePerPixelStrokeColor) {
                        e.gpuStrokeCompositeColorStrokes_.fetch_add(1, std::memory_order_relaxed);
                    }
                    if (dualActive) {
                        e.gpuDualBrushComposites_.fetch_add(1, std::memory_order_relaxed);
                    }
                } else {
                    fbReasonBits |= (1u << 21);
                }
            }
        }
    } // TempPinGuard releases ALL temp pins here BEFORE optional fallback to orig!

    if (!accepted) {
        e.compositeDiagFlags_.store(diagFlags | fbReasonBits, std::memory_order_relaxed);
        e.gpuCompositeLastRejectMask_.store(2048u, std::memory_order_relaxed);
        e.gpuStrokeCompositeFallbacks_.fetch_add(1, std::memory_order_relaxed);
    } else {
        e.gpuCompositeLastRejectMask_.store(0u, std::memory_order_relaxed);
    }
    return accepted;
}

__declspec(noinline) void DetourStrokeToLayer(void* comp, const int32_t* rect) {
    if (HandleStrokeToLayerGpuImpl(comp, rect, /*isWet16Direct=*/false)) {
        return;
    }
    const bool prev = gInGpuStrokeToLayer;
    gInGpuStrokeToLayer = true;
    auto& e = Engine();
    ColorMixMath::ColorMixBrushStateV2 colorMixSt{};
    if (!e.mockMode_ && comp && rect) {
        QueryCompanionColorMixStateV2(colorMixSt);
    }
    const int32_t bm = (comp != nullptr) ? SafeLoadI32(comp, 0x19c) : -1;
    if (comp != nullptr && (SafeLoadI32(comp, 0x198) & 0x20) != 0) {
        e.colorMix_.SetLastAlphaWriteEnabled((SafeLoadI32(comp, 0x1a0) != 0) ? 1u : 0u);
    }
    const bool needCpuNormTrans = !e.mockMode_ && comp && rect &&
        ColorMixMath::IsNormTransCandidateNativeBlendMode(bm) &&
        SafeLoadI32(comp, 0x1a0) != 0 &&
        (colorMixSt.flags & ColorMixMath::kStateFlagNormTrans) != 0u &&
        (colorMixSt.flags & ColorMixMath::kStateFlagTransparentFg) == 0u;
    if (needCpuNormTrans ||
        e.dirtySlots_.load(std::memory_order_acquire) > 0 ||
        e.pendingAsyncDabs_.load(std::memory_order_acquire) > 0) {
        // Rect-scoped VRAM->RAM coherence before CPU origStrokeToLayer: flushes ONLY dirty tiles
        // overlapping rect (0 syncs if clean; never stalls/unpins unrelated tiles on WetM2 叠色 or ColorMix!).
        e.FlushRectKeepResidentForCpuComposite(rect);
    }
    e.calls_.origStrokeToLayer(comp, rect);
    // P1-3: Only invoke companion PostApplyCpuNormTrans when we previously told CSPMODVP.dll that
    // BrushLab GPU StrokeToLayer is active (causing HookStrokeToLayer to defer NormTrans to us).
    // During the warmup window before gpuCompositeReady_, CSPMODVP executes NormTrans itself once.
    if (e.ShouldPostApplyCpuNormTrans(needCpuNormTrans)) {
        PostApplyCompanionCpuNormTrans(comp, rect);
    }
    gInGpuStrokeToLayer = prev;
}

__declspec(noinline) void DetourWet16StrokeToLayer(void* comp, const int32_t* rect) {
    if (HandleStrokeToLayerGpuImpl(comp, rect, /*isWet16Direct=*/true)) {
        return;
    }
    const bool prev = gInGpuStrokeToLayer;
    gInGpuStrokeToLayer = true;
    auto& e = Engine();
    if (e.dirtySlots_.load(std::memory_order_acquire) > 0 ||
        e.pendingAsyncDabs_.load(std::memory_order_acquire) > 0) {
        // Clean single rect-scoped flush before CPU Wet16StrokeToLayer (prevents per-tile B1 stalls at 0x27d5ea2).
        e.FlushRectKeepResidentForCpuComposite(rect);
    }
    e.calls_.origWet16StrokeToLayer(comp, rect);
    gInGpuStrokeToLayer = prev;
}

bool HasPendingInputPacket() noexcept {
    const DWORD qs = GetQueueStatus(QS_MOUSEMOVE | QS_POSTMESSAGE | QS_INPUT);
    if ((HIWORD(qs) & QS_MOUSEMOVE) != 0) return true;
    if ((HIWORD(qs) & QS_POSTMESSAGE) != 0) {
        MSG msg{};
        // Wintab standard WT_PACKET / WT_PACKETEXT message range (0x7FF0..0x7FFF)
        if (PeekMessageW(&msg, nullptr, 0x7FF0u, 0x7FFFu, PM_NOREMOVE | PM_NOYIELD | PM_QS_POSTMESSAGE)) {
            return true;
        }
    }
    if ((HIWORD(qs) & QS_INPUT) != 0) {
        MSG msg{};
        // Windows Ink WM_POINTERUPDATE (0x0245)
        if (PeekMessageW(&msg, nullptr, 0x0245u, 0x0245u, PM_NOREMOVE | PM_NOYIELD | PM_QS_INPUT)) {
            return true;
        }
    }
    return false;
}

// Phase 12: Dynamically resolve BrushSettings::ShouldUse2ThreadSplit strictly 1-of-1 from
// StrokeEngine::StartStroke above Vram.StrokeFlushFinish (0 hardcoded host RVAs!).
// Matches both CSP 5.x ([rdi+0x160]=2) and UDM 4.x ([rdi+0x148]=2), and cross-verifies
// the target's prologue + self-recursive dual-brush call.
uintptr_t ResolveShouldUse2ThreadSplitRva(uintptr_t hostBase, uintptr_t strokeFlushFinishRva,
                                          uintptr_t textBegin, uintptr_t textEnd) noexcept {
    if (!hostBase || strokeFlushFinishRva < textBegin || textEnd <= strokeFlushFinishRva + 0x20u) return 0;
    const uintptr_t winStart = strokeFlushFinishRva;
    const uintptr_t winEnd = (std::min)(textEnd - 0x20u, strokeFlushFinishRva + 0x3000u);
    if (winEnd <= winStart) return 0;
    const size_t winBytes = static_cast<size_t>(winEnd - winStart) + 0x20u;
    std::vector<uint8_t> buf;
    try {
        buf.resize(winBytes);
    } catch (...) {
        return 0;
    }
    if (!SafeCopyBytes(buf.data(), reinterpret_cast<const void*>(hostBase + winStart), winBytes)) {
        return 0;
    }
    static constexpr uint8_t kTargetPrologue[10] = {
        0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x30
    };
    uintptr_t found = 0;
    uint32_t matchCount = 0;
    const size_t scanLen = static_cast<size_t>(winEnd - winStart);
    for (size_t i = 0; i < scanLen; ++i) {
        if (buf[i] != 0xe8u) continue;
        // test eax, eax; je +0x0a; mov dword ptr [rdi + (0x160|0x148)], 2
        if (buf[i + 5] != 0x85u || buf[i + 6] != 0xc0u ||
            buf[i + 7] != 0x74u || buf[i + 8] != 0x0au ||
            buf[i + 9] != 0xc7u || buf[i + 10] != 0x87u) {
            continue;
        }
        if (buf[i + 11] != 0x60u && buf[i + 11] != 0x48u) continue;
        if (buf[i + 12] != 0x01u || buf[i + 13] != 0x00u || buf[i + 14] != 0x00u ||
            buf[i + 15] != 0x02u || buf[i + 16] != 0x00u || buf[i + 17] != 0x00u || buf[i + 18] != 0x00u) {
            continue;
        }
        int32_t rel = 0;
        std::memcpy(&rel, buf.data() + i + 1, sizeof(rel));
        const int64_t targetSigned = static_cast<int64_t>(winStart + i + 5u) + static_cast<int64_t>(rel);
        if (targetSigned < static_cast<int64_t>(textBegin) ||
            targetSigned + 0x40 > static_cast<int64_t>(textEnd)) {
            continue;
        }
        const uintptr_t target = static_cast<uintptr_t>(targetSigned);
        uint8_t tbytes[0x40]{};
        if (!SafeCopyBytes(tbytes, reinterpret_cast<const void*>(hostBase + target), sizeof(tbytes))) {
            continue;
        }
        if (std::memcmp(tbytes, kTargetPrologue, sizeof(kTargetPrologue)) != 0) continue;
        bool selfRecursive = false;
        for (size_t k = 0x10u; k + 5u <= 0x35u; ++k) {
            if (tbytes[k] == 0xe8u) {
                int32_t r2 = 0;
                std::memcpy(&r2, tbytes + k + 1u, sizeof(r2));
                if (static_cast<int64_t>(target + k + 5u) + static_cast<int64_t>(r2) ==
                    static_cast<int64_t>(target)) {
                    selfRecursive = true;
                    break;
                }
            }
        }
        if (!selfRecursive) continue;
        found = target;
        ++matchCount;
        if (matchCount > 1u) return 0;
    }
    return (matchCount == 1u) ? found : 0;
}

int32_t HandleShouldUse2ThreadSplitImpl(void* brushSettings, double brushSize, int32_t flag) noexcept {
    auto& e = Engine();
    auto orig = e.calls_.origShouldUse2ThreadSplit;
    if (!orig) return 0;
    if (gInShouldUse2ThreadSplit) {
        return orig(brushSettings, brushSize, flag);
    }
    e.EvaluateLastSuppressedSplitStroke();
    gInShouldUse2ThreadSplit = true;
    const int32_t nativeWant = orig(brushSettings, brushSize, flag);
    gInShouldUse2ThreadSplit = false;
    if (nativeWant == 0) return 0;
    if (!e.ActiveFast() || !e.parallelSplitSuppressEnabled_.load(std::memory_order_acquire)) {
        return nativeWant;
    }
    const uintptr_t key = reinterpret_cast<uintptr_t>(brushSettings);
    if (e.IsCpuOnlyBrushSettings(key)) {
        return nativeWant;
    }
    e.strokeStartDabsSubmitted_.store(e.dabsSubmitted_.load(std::memory_order_relaxed), std::memory_order_relaxed);
    e.strokeRenderDabCalls_.store(0, std::memory_order_relaxed);
    e.suppressedSplitSettings_.store(key, std::memory_order_release);
    e.parallelSplitsSuppressed_.fetch_add(1, std::memory_order_relaxed);
    return 0;
}

__declspec(noinline) int32_t DetourShouldUse2ThreadSplit(void* brushSettings, double brushSize, int32_t flag) {
    return HandleShouldUse2ThreadSplitImpl(brushSettings, brushSize, flag);
}

uintptr_t ResolveCompositeDirtyRectRva(uintptr_t hostBase, uintptr_t strokeFlushFinishRva,
                                       uintptr_t textBegin, uintptr_t textEnd) noexcept {
    if (!hostBase || strokeFlushFinishRva <= 0x3000u || textEnd <= textBegin) return 0;
    const uintptr_t winStart = (std::max)(textBegin + 1u, strokeFlushFinishRva - 0x3000u);
    const uintptr_t winEnd = (std::min)(textEnd > 0x120u ? textEnd - 0x120u : textBegin, strokeFlushFinishRva);
    if (winEnd <= winStart) return 0;
    const size_t winBytes = static_cast<size_t>(winEnd - winStart) + 0x120u;
    std::vector<uint8_t> buf;
    try {
        buf.resize(winBytes);
    } catch (...) {
        return 0;
    }
    if (!SafeCopyBytes(buf.data(), reinterpret_cast<const void*>(hostBase + winStart - 1u), winBytes)) {
        return 0;
    }
    auto hasRdxDisp = [](const uint8_t* p, size_t len, uint8_t disp) noexcept -> bool {
        for (size_t i = 0; i + 2u < len; ++i) {
            if ((p[i] == 0x8bu || p[i] == 0x3bu || p[i] == 0x39u) &&
                ((p[i + 1] & 0xc7u) == 0x42u) && p[i + 2] == disp) {
                return true;
            }
        }
        return false;
    };
    auto hasBytes = [](const uint8_t* p, size_t len, const uint8_t* pat, size_t patLen) noexcept -> bool {
        if (patLen > len) return false;
        for (size_t i = 0; i + patLen <= len; ++i) {
            if (std::memcmp(p + i, pat, patLen) == 0) return true;
        }
        return false;
    };
    static constexpr uint8_t kXorR8[3] = {0x45, 0x33, 0xc0};
    static constexpr uint8_t kMtCspA[7] = {0x83, 0xbb, 0x60, 0x01, 0x00, 0x00, 0x00};
    static constexpr uint8_t kMtCspB[7] = {0x83, 0xb9, 0x60, 0x01, 0x00, 0x00, 0x00};
    static constexpr uint8_t kMtUdmA[7] = {0x83, 0xb9, 0x48, 0x01, 0x00, 0x00, 0x00};
    static constexpr uint8_t kMtUdmB[7] = {0x83, 0xbb, 0x48, 0x01, 0x00, 0x00, 0x00};
    uintptr_t found = 0;
    uint32_t matchCount = 0;
    const size_t scanLen = static_cast<size_t>(winEnd - winStart);
    for (size_t i = 0; i < scanLen; ++i) {
        const uint8_t prev = buf[i];
        if (prev != 0xccu && prev != 0x90u && prev != 0xc3u) continue;
        const uint8_t* body = buf.data() + i + 1u;
        if (body[0] != 0x40u || body[1] != 0x53u || body[2] != 0x48u || body[3] != 0x83u || body[4] != 0xecu) {
            continue;
        }
        if (!hasRdxDisp(body, 64u, 0x08u) || !hasRdxDisp(body, 64u, 0x04u) || !hasRdxDisp(body, 64u, 0x0cu)) {
            continue;
        }
        if (!hasBytes(body, 0xe0u, kXorR8, sizeof(kXorR8))) continue;
        if (!hasBytes(body, 0x120u, kMtCspA, sizeof(kMtCspA)) &&
            !hasBytes(body, 0x120u, kMtCspB, sizeof(kMtCspB)) &&
            !hasBytes(body, 0x120u, kMtUdmA, sizeof(kMtUdmA)) &&
            !hasBytes(body, 0x120u, kMtUdmB, sizeof(kMtUdmB))) {
            continue;
        }
        found = winStart + i;
        ++matchCount;
        if (matchCount > 1u) return 0;
    }
    return (matchCount == 1u) ? found : 0;
}

bool IsStandardIdempotentStrokeEngine(void* self, uint32_t* outRejectMask = nullptr) noexcept {
    uint32_t rej = 0u;
    if (!self) {
        if (outRejectMask) *outRejectMask = 1u;
        return false;
    }
    const bool isUdm = (BrushLabProfileV2::Active().hostFamily == CspProfileV2::HostFamily::UdmPro) ||
                       BrushLabR67Sampling::gUdm405ContextLayout.load(std::memory_order_relaxed);
    const uintptr_t worker0 = SafeLoadPtr(self, isUdm ? 0x128u : 0x140u);
    if (!worker0) {
        if (outRejectMask) *outRejectMask = rej | 4u;
        return false;
    }
    // Phase 17A: Match CSP 0x26b1723 -> 0x2782ae0 -> 0x272ec00 & UDM 0x1f9b1a0 exact pre-expand check:
    // self+0xd0 bit 0 only triggers watercolor-edge pre-expansion when worker0+0xa8 is non-null,
    // does NOT have the CSP 5.2.0 (+0x164==1 && +0x168!=0) bypass sub-object, AND has +0x54 != 0!
    if ((SafeLoadI32(self, 0xd0) & 1) != 0) {
        const uintptr_t preExpObj = SafeLoadPtr(reinterpret_cast<const void*>(worker0), 0xa8u);
        if (preExpObj != 0) {
            const auto* pe = reinterpret_cast<const void*>(preExpObj);
            const bool hasSub = !isUdm && SafeLoadI32(pe, 0x164) == 1 && SafeLoadPtr(pe, 0x168u) != 0;
            if (!hasSub && SafeLoadI32(pe, 0x54) != 0) {
                rej |= 2u;
            }
        }
    }
    const uintptr_t comp = SafeLoadPtr(reinterpret_cast<const void*>(worker0), 0x28u);
    if (!comp) {
        if (outRejectMask) *outRejectMask = rej | 4u;
        return false;
    }
    const auto* cp = reinterpret_cast<const void*>(comp);
    // Note: cp+0x190 != 0 is CSP's 16-bit direct wet-mix compositor (0x27d4d3a -> 0x27d5d20 for
    // WetM3 混色 & WetM1 渗化), which purely reads cumulative 16-bit wet tiles (+ immutable BaseLayer)
    // and overwrites DestLayer over rect -> strictly idempotent for VSync composite pacing!
    if (SafeLoadI32(cp, 0x194) != 0 ||
        SafeLoadI32(cp, 0x1a8) != 0 || SafeLoadI32(cp, 0x1ac) != 0 ||
        SafeLoadI32(cp, 0x1b8) != 0) {
        rej |= 8u;
    }
    // Phase 17A + Phase 22B: Exact CSP 0x27305f0 -> 0x8d8330 (+0x24) & 0x272cc80 (+0x08) check.
    // Note: For Phase 9A VSync composite pacing, CSP 5.2.0's ep+0x164==1 && ep+0x168!=null sub-object
    // ONLY stores rect into [sub+0x48] (0x272b5c0) and evaluates functionally from immutable stroke tiles,
    // so union-rect deferral is strictly idempotent even when sub+0x08 > 0! Only legacy stateful
    // ep+0x18 != 0 (when ep+0x164 != 1) is non-idempotent and must set rej |= 16u.
    const uintptr_t extraObj = SafeLoadPtr(cp, 0x38u);
    if (extraObj != 0) {
        uint32_t diag = 0u;
        const bool active = IsExtraCompositeEffectActive(reinterpret_cast<const void*>(extraObj), isUdm, &diag);
        const bool isIdempotentSub = !isUdm && ((diag & 6u) == 6u);
        Engine().compositeDiagFlags_.fetch_or(diag & 0xFFu, std::memory_order_relaxed);
        if (active && !isIdempotentSub) {
            rej |= 16u;
        }
    }
    if (outRejectMask) *outRejectMask = rej;
    return rej == 0u;
}

void HandleStrokeCompositeDirtyRectImpl(void* self, int32_t* rect, uintptr_t /*callerReturn*/, bool forceFinish) noexcept {
    auto& e = Engine();
    auto orig = e.calls_.origStrokeCompositeDirtyRect;
    if (!orig) return;
    if (gInCompositeFlush || !self || !rect || rect[0] >= rect[2] || rect[1] >= rect[3]) {
        orig(self, rect);
        return;
    }
    const bool isFinishCaller = forceFinish || gInStrokeFlushFinish;
    const bool eligibleGpu = e.ActiveFast() && e.compositePacerEnabled_.load(std::memory_order_acquire) &&
                             (e.dirtySlots_.load(std::memory_order_acquire) > 0 ||
                              e.pendingAsyncDabs_.load(std::memory_order_acquire) > 0);
    uint32_t rejectMask = 0u;
    const bool idempotent = !isFinishCaller && eligibleGpu && IsStandardIdempotentStrokeEngine(self, &rejectMask);
    if (!isFinishCaller && eligibleGpu) {
        e.compositeLastRejectMask_.store(rejectMask, std::memory_order_relaxed);
    }
    const int64_t now = QpcNow();

    int32_t flushRect[4] = {rect[0], rect[1], rect[2], rect[3]};
    bool hadPending = false;
    {
        std::lock_guard<std::mutex> cl(e.compositeMutex_);
        const int64_t paceTicks = e.compositePaceTicks_.load(std::memory_order_acquire);
        // Large brushes can spend 10..13ms per composite (slightly over 9ms VSync pace);
        // widen rapid-stream detection to 1.5x paceTicks while keeping deferral capped at paceTicks.
        const int64_t burstDetectTicks = (paceTicks * 3) / 2;
        if (!isFinishCaller && self == e.activeCompositeEngine_ && e.lastCompositeCallQpc_ > 0 &&
            burstDetectTicks > 0 && (now - e.lastCompositeCallQpc_) < burstDetectTicks) {
            if (e.rapidCompositeStreak_ < 64u) ++e.rapidCompositeStreak_;
        } else if (!isFinishCaller) {
            e.rapidCompositeStreak_ = 0u;
        }
        e.lastCompositeCallQpc_ = now;

        // Phase 13B: Recognize MouseBridge bursts, OS input queues (Mouse/WT_PACKET/Pointer),
        // AND sustained rapid Wintab composite streams (>=2 consecutive calls faster than VSync pace).
        const bool inRapidWintabStream = (!e.mockMode_ && e.rapidCompositeStreak_ >= 2u);
        const bool inBurst = e.burstCompositeActive_ ||
                             (!e.mockMode_ && HasPendingInputPacket()) ||
                             inRapidWintabStream;
        if (idempotent && self == e.activeCompositeEngine_ && e.strokeCompositeCount_ > 0u &&
            inBurst && e.deferredCompositeCount_ < 64u &&
            paceTicks > 0 && (now - e.lastCompositeQpc_) < paceTicks) {
            if (!e.hasPendingComposite_ || e.pendingCompositeEngine_ != self) {
                e.pendingCompositeRect_[0] = rect[0];
                e.pendingCompositeRect_[1] = rect[1];
                e.pendingCompositeRect_[2] = rect[2];
                e.pendingCompositeRect_[3] = rect[3];
            } else {
                e.pendingCompositeRect_[0] = (std::min)(e.pendingCompositeRect_[0], rect[0]);
                e.pendingCompositeRect_[1] = (std::min)(e.pendingCompositeRect_[1], rect[1]);
                e.pendingCompositeRect_[2] = (std::max)(e.pendingCompositeRect_[2], rect[2]);
                e.pendingCompositeRect_[3] = (std::max)(e.pendingCompositeRect_[3], rect[3]);
            }
            e.hasPendingComposite_ = true;
            e.hasPendingCompositeAtomic_.store(true, std::memory_order_release);
            e.pendingCompositeEngine_ = self;
            e.pendingCompositeThread_ = GetCurrentThreadId();
            ++e.deferredCompositeCount_;
            e.strokeCompositesDeferred_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        if (e.hasPendingComposite_ && e.pendingCompositeEngine_ == self) {
            flushRect[0] = (std::min)(flushRect[0], e.pendingCompositeRect_[0]);
            flushRect[1] = (std::min)(flushRect[1], e.pendingCompositeRect_[1]);
            flushRect[2] = (std::max)(flushRect[2], e.pendingCompositeRect_[2]);
            flushRect[3] = (std::max)(flushRect[3], e.pendingCompositeRect_[3]);
            hadPending = true;
            e.hasPendingComposite_ = false;
            e.hasPendingCompositeAtomic_.store(false, std::memory_order_release);
            e.pendingCompositeEngine_ = nullptr;
            e.deferredCompositeCount_ = 0;
        }
        if (isFinishCaller) {
            e.activeCompositeEngine_ = nullptr;
            e.strokeCompositeCount_ = 0;
            e.rapidCompositeStreak_ = 0;
        } else {
            if (e.activeCompositeEngine_ != self) {
                e.activeCompositeEngine_ = self;
                e.strokeCompositeCount_ = 0;
                e.rapidCompositeStreak_ = 0;
                e.hasPendingComposite_ = false;
                e.hasPendingCompositeAtomic_.store(false, std::memory_order_release);
                e.pendingCompositeEngine_ = nullptr;
                e.deferredCompositeCount_ = 0;
            }
            ++e.strokeCompositeCount_;
            e.lastCompositeQpc_ = now;
        }
    }

    if (hadPending) {
        rect[0] = flushRect[0];
        rect[1] = flushRect[1];
        rect[2] = flushRect[2];
        rect[3] = flushRect[3];
    }
    gInCompositeFlush = true;
    orig(self, flushRect);
    gInCompositeFlush = false;
    if (hadPending) {
        e.strokeCompositesFlushed_.fetch_add(1, std::memory_order_relaxed);
    }
}

void FlushPendingStrokeCompositeImpl(bool onlyIfPaceDue) noexcept {
    auto& e = Engine();
    if (gInCompositeFlush || !e.calls_.origStrokeCompositeDirtyRect) return;
    if (!e.hasPendingCompositeAtomic_.load(std::memory_order_acquire)) return;
    void* eng = nullptr;
    int32_t r[4]{};
    {
        std::lock_guard<std::mutex> cl(e.compositeMutex_);
        if (!e.hasPendingComposite_ || !e.pendingCompositeEngine_ ||
            e.pendingCompositeThread_ != GetCurrentThreadId()) {
            return;
        }
        const int64_t now = QpcNow();
        const int64_t paceTicks = e.compositePaceTicks_.load(std::memory_order_acquire);
        if (onlyIfPaceDue && paceTicks > 0 && (now - e.lastCompositeQpc_) < paceTicks) {
            return;
        }
        eng = e.pendingCompositeEngine_;
        std::memcpy(r, e.pendingCompositeRect_, sizeof(r));
        e.hasPendingComposite_ = false;
        e.hasPendingCompositeAtomic_.store(false, std::memory_order_release);
        e.pendingCompositeEngine_ = nullptr;
        e.deferredCompositeCount_ = 0;
        e.lastCompositeQpc_ = now;
    }
    gInCompositeFlush = true;
    e.calls_.origStrokeCompositeDirtyRect(eng, r);
    gInCompositeFlush = false;
    e.strokeCompositesFlushed_.fetch_add(1, std::memory_order_relaxed);
}

void FlushPendingBeforeStrokeEnd(void* self, void* rect) noexcept {
    auto& e = Engine();
    void* eng = nullptr;
    int32_t r[4]{};
    {
        std::lock_guard<std::mutex> cl(e.compositeMutex_);
        if (e.hasPendingComposite_ && e.pendingCompositeEngine_ == self &&
            e.pendingCompositeThread_ == GetCurrentThreadId()) {
            eng = self;
            std::memcpy(r, e.pendingCompositeRect_, sizeof(r));
        }
        if (e.pendingCompositeEngine_ == self) {
            e.hasPendingComposite_ = false;
            e.hasPendingCompositeAtomic_.store(false, std::memory_order_release);
            e.pendingCompositeEngine_ = nullptr;
            e.deferredCompositeCount_ = 0;
        }
        if (e.activeCompositeEngine_ == self) {
            e.activeCompositeEngine_ = nullptr;
            e.strokeCompositeCount_ = 0;
            e.rapidCompositeStreak_ = 0;
        }
    }
    if (eng && e.calls_.origStrokeCompositeDirtyRect) {
        gInCompositeFlush = true;
        e.calls_.origStrokeCompositeDirtyRect(eng, r);
        gInCompositeFlush = false;
        if (rect) {
            auto* dst = static_cast<int32_t*>(rect);
            if (dst[0] >= dst[2] || dst[1] >= dst[3]) {
                std::memcpy(dst, r, sizeof(r));
            } else {
                dst[0] = (std::min)(dst[0], r[0]);
                dst[1] = (std::min)(dst[1], r[1]);
                dst[2] = (std::max)(dst[2], r[2]);
                dst[3] = (std::max)(dst[3], r[3]);
            }
        }
        e.strokeCompositesFlushed_.fetch_add(1, std::memory_order_relaxed);
    }
}

__declspec(noinline) void DetourStrokeCompositeDirtyRect(void* self, int32_t* rect) {
    HandleStrokeCompositeDirtyRectImpl(self, rect, reinterpret_cast<uintptr_t>(_ReturnAddress()), false);
}

__declspec(noinline) void DetourStrokeFlushFinish(void* self, void* rect, int32_t flag) {
    if (Engine().ShouldSkipForeignStrokeFlushFinish(self)) {
        Engine().calls_.origStrokeFlushFinish(self, rect, flag);
        return;
    }
    const bool prevFinish = gInStrokeFlushFinish;
    gInStrokeFlushFinish = true;
    // CRITICAL ORDER: Commit staged rows and flush any deferred VSync-paced composite rect
    // BEFORE HandleStrokeEnd() evicts VramTilePool, clears vramStrokeAlphaTiles_, and wipes
    // ColorMix GPU/CPU bristle state! Otherwise the final deferred rect rejects GPU composite,
    // loses single-color tilePool.y mixed pigment, falls back to CPU with wiped shadow cache,
    // and paints a sharp rectangle of raw unmixed foreground color at stroke end!
    Engine().FlushStagedDabRowsBeforeStrokeEnd();
    FlushPendingBeforeStrokeEnd(self, rect);
    Engine().HandleStrokeEnd();
    Engine().calls_.origStrokeFlushFinish(self, rect, flag);
    gInStrokeFlushFinish = prevFinish;
}

__declspec(noinline) void DetourRenderDab(
    void* ctx, const void* pt, const void* clip, double radius,
    uint64_t a5, uint64_t a6, uint64_t a7, uint64_t a8, uint64_t a9,
    uint64_t a10, uint64_t a11, uint64_t a12, uint64_t a13, uint64_t a14) {
    if (const auto poll = gDabPollCb.load(std::memory_order_relaxed)) poll();
    auto& e = Engine();
    e.strokeRenderDabCalls_.fetch_add(1, std::memory_order_relaxed);
    if (e.ShouldSerializeRenderDab(ctx, static_cast<uint32_t>(a6), static_cast<uint32_t>(a14))) {
        std::unique_lock<std::recursive_mutex> lk(e.renderDabMutex_, std::try_to_lock);
        if (!lk.owns_lock()) {
            e.renderDabSerialized_.fetch_add(1, std::memory_order_relaxed);
            for (int spin = 0; spin < 64 && !lk.owns_lock(); ++spin) {
                _mm_pause();
                if (lk.try_lock()) break;
            }
            if (!lk.owns_lock()) {
                lk.lock();
            }
        }
        e.calls_.origRenderDab(ctx, pt, clip, radius, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14);
        return;
    }
    e.calls_.origRenderDab(ctx, pt, clip, radius, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14);
}

// -----------------------------------------------------------------------------
// Phase 15A/15B: Zero-Hardcoded-RVA 1-of-1 Resolvers & Detours for:
//   15A: Mode M1 BlurGen (CSP 5.x & UDM 4.x) -> Full-VRAM GPU BlurGenCarry
//   15B: RenderRibbonDab (Ribbon & Dual-Brush Ribbon) -> renderDabMutex_ serialization
// -----------------------------------------------------------------------------
TestApi::Phase15ResolvedInfo ResolvePhase15Info(
    uintptr_t hostBase, uintptr_t renderDabRva, uintptr_t hookQuadRva,
    uint32_t m1CtxOff, uintptr_t textBegin, uintptr_t textEnd) noexcept {
    TestApi::Phase15ResolvedInfo info{};
    if (!hostBase || !renderDabRva || textEnd <= textBegin || renderDabRva < textBegin || renderDabRva >= textEnd) {
        return info;
    }

    auto readWin = [&](uintptr_t rva, size_t len, std::vector<uint8_t>& out) noexcept -> bool {
        if (rva < textBegin || rva + len > textEnd) return false;
        try {
            out.resize(len);
        } catch (...) {
            return false;
        }
        return SafeCopyBytes(out.data(), reinterpret_cast<const void*>(hostBase + rva), len);
    };

    // 15A: Inside RenderDab[0x280..0x600], locate unique:
    //   cmp dword ptr [rdi + m1CtxOff], 0  (83 bf <m1CtxOff:u32> 00)
    //   je +disp8                           (74 <u8>)
    //   mov r8d, dword ptr [rdi + m1CtxOff+4] (44 8b 87 <m1CtxOff+4:u32>)
    //   ... mov rcx, rdi; call BlurGen     (48 8b cf e8 <rel32>)
    std::vector<uint8_t> rdBuf;
    const size_t rdScanLen = (std::min)(size_t(0x600u), static_cast<size_t>(textEnd - renderDabRva));
    if (rdScanLen > 0x2c0u && readWin(renderDabRva, rdScanLen, rdBuf)) {
        uint8_t pat1[8]{0x83, 0xbf, 0, 0, 0, 0, 0x00, 0x74};
        uint8_t pat2[7]{0x44, 0x8b, 0x87, 0, 0, 0, 0};
        std::memcpy(pat1 + 2, &m1CtxOff, 4);
        const uint32_t m1RadOff = m1CtxOff + 4u;
        std::memcpy(pat2 + 3, &m1RadOff, 4);
        uintptr_t blurFound = 0;
        uint32_t blurCount = 0;
        for (size_t i = 0x280u; i + 26u <= rdBuf.size(); ++i) {
            if (std::memcmp(rdBuf.data() + i, pat1, 8) == 0 &&
                std::memcmp(rdBuf.data() + i + 9u, pat2, 7) == 0) {
                for (size_t k = 16u; k < 26u && i + k + 8u <= rdBuf.size(); ++k) {
                    if (rdBuf[i + k] == 0x48u && rdBuf[i + k + 1u] == 0x8bu &&
                        rdBuf[i + k + 2u] == 0xcfu && rdBuf[i + k + 3u] == 0xe8u) {
                        int32_t rel = 0;
                        std::memcpy(&rel, rdBuf.data() + i + k + 4u, 4);
                        const int64_t candSigned = static_cast<int64_t>(renderDabRva + i + k + 8u) + static_cast<int64_t>(rel);
                        if (candSigned >= static_cast<int64_t>(textBegin) &&
                            candSigned + 0x60 <= static_cast<int64_t>(textEnd)) {
                            const uintptr_t cand = static_cast<uintptr_t>(candSigned);
                            uint8_t cb[0x60]{};
                            if (SafeCopyBytes(cb, reinterpret_cast<const void*>(hostBase + cand), sizeof(cb))) {
                                // Structural verify: loads wetImg shared_ptr fields at [rcx+0x100] & [rcx+0x108].
                                bool has100 = false, has108 = false;
                                for (size_t j = 0; j + 4u <= sizeof(cb); ++j) {
                                    if (cb[j] == 0x00u && cb[j + 1u] == 0x01u && cb[j + 2u] == 0x00u && cb[j + 3u] == 0x00u) has100 = true;
                                    if (cb[j] == 0x08u && cb[j + 1u] == 0x01u && cb[j + 2u] == 0x00u && cb[j + 3u] == 0x00u) has108 = true;
                                }
                                if (has100 && has108) {
                                    blurFound = cand;
                                    ++blurCount;
                                }
                            }
                        }
                        break;
                    }
                }
            }
        }
        if (blurCount == 1u) info.blurGenRva = blurFound;
    }

    // 15B: Locate unique E8 caller of RenderDab in .text (0x2782770 in CSP / 0x1feaa10 in UDM),
    // then in [-0x120..-0x10] locate sibling `mov rcx, rsi; call Ribbon; jmp commonEpilogue`
    // and structurally verify Ribbon calls HookQuad!
    if (hookQuadRva >= textBegin && hookQuadRva < textEnd) {
        const uintptr_t scanLo = (renderDabRva > textBegin + 0x100000u) ? (renderDabRva - 0x100000u) : textBegin;
        const uintptr_t scanHi = (renderDabRva + 0x100000u < textEnd) ? (renderDabRva + 0x100000u) : textEnd;
        std::vector<uint8_t> chunk;
        uintptr_t rdCallRva = 0;
        uint32_t rdCallCount = 0;
        const size_t chunkSpan = static_cast<size_t>(scanHi - scanLo);
        if (chunkSpan > 16u && readWin(scanLo, chunkSpan, chunk)) {
            for (size_t i = 0; i + 10u <= chunk.size(); ++i) {
                if (chunk[i] == 0xe8u) {
                    int32_t rel = 0;
                    std::memcpy(&rel, chunk.data() + i + 1u, 4);
                    if (static_cast<int64_t>(scanLo + i + 5u) + static_cast<int64_t>(rel) ==
                        static_cast<int64_t>(renderDabRva)) {
                        rdCallRva = scanLo + i;
                        ++rdCallCount;
                        if (rdCallCount > 1u) break;
                    }
                }
            }
        }
        if (rdCallCount == 1u && rdCallRva >= textBegin + 0x120u && rdCallRva + 10u <= textEnd) {
            uint8_t post[5]{};
            if (SafeCopyBytes(post, reinterpret_cast<const void*>(hostBase + rdCallRva + 5u), sizeof(post))) {
                int64_t commonTgt = 0;
                if (post[0] == 0xebu) {
                    commonTgt = static_cast<int64_t>(rdCallRva + 7u) + static_cast<int64_t>(static_cast<int8_t>(post[1]));
                } else if (post[0] == 0xe9u) {
                    int32_t r = 0;
                    std::memcpy(&r, post + 1, 4);
                    commonTgt = static_cast<int64_t>(rdCallRva + 10u) + static_cast<int64_t>(r);
                }
                if (commonTgt >= static_cast<int64_t>(textBegin) && commonTgt < static_cast<int64_t>(textEnd)) {
                    const uintptr_t winStart = rdCallRva - 0x120u;
                    std::vector<uint8_t> wb;
                    if (readWin(winStart, 0x120u, wb)) {
                        uintptr_t ribFound = 0;
                        uint32_t ribCount = 0;
                        for (size_t i = 0; i + 13u <= wb.size(); ++i) {
                            if (wb[i] == 0x48u && wb[i + 1u] == 0x8bu && wb[i + 2u] == 0xceu && wb[i + 3u] == 0xe8u) {
                                int32_t rel = 0;
                                std::memcpy(&rel, wb.data() + i + 4u, 4);
                                const int64_t candSigned = static_cast<int64_t>(winStart + i + 8u) + static_cast<int64_t>(rel);
                                int64_t jt = 0;
                                if (wb[i + 8u] == 0xe9u) {
                                    int32_t jr = 0;
                                    std::memcpy(&jr, wb.data() + i + 9u, 4);
                                    jt = static_cast<int64_t>(winStart + i + 13u) + static_cast<int64_t>(jr);
                                } else if (wb[i + 8u] == 0xebu) {
                                    jt = static_cast<int64_t>(winStart + i + 10u) + static_cast<int64_t>(static_cast<int8_t>(wb[i + 9u]));
                                }
                                if (jt == commonTgt &&
                                    candSigned >= static_cast<int64_t>(textBegin) &&
                                    candSigned + 0x620 <= static_cast<int64_t>(textEnd)) {
                                    const uintptr_t cand = static_cast<uintptr_t>(candSigned);
                                    std::vector<uint8_t> qb;
                                    if (readWin(cand, 0x620u, qb)) {
                                        bool callsQuad = false;
                                        for (size_t q = 0; q + 5u <= qb.size(); ++q) {
                                            if (qb[q] == 0xe8u) {
                                                int32_t qr = 0;
                                                std::memcpy(&qr, qb.data() + q + 1u, 4);
                                                if (static_cast<int64_t>(cand + q + 5u) + static_cast<int64_t>(qr) ==
                                                    static_cast<int64_t>(hookQuadRva)) {
                                                    callsQuad = true;
                                                    break;
                                                }
                                            }
                                        }
                                        if (callsQuad) {
                                            ribFound = cand;
                                            ++ribCount;
                                        }
                                    }
                                }
                            }
                        }
                        if (ribCount == 1u) info.renderRibbonDabRva = ribFound;
                    }
                }
            }
        }
    }
    return info;
}

// -----------------------------------------------------------------------------
// Phase 2 (Channel A): Zero-hardcoded-RVA 1-of-1 dynamic resolver for
// RenderDabCircle and its 5 exact rasterizer callees (CircleAA, CircleHard,
// ThinEllipseAA, EllipseAA, EllipseHard) across CSP 5.x & UDM 4.x.
// -----------------------------------------------------------------------------
TestApi::CircleRasterizerResolvedInfo ResolveCircleRasterizerInfo(
    uintptr_t hostBase, uintptr_t renderDabRva,
    uintptr_t textBegin, uintptr_t textEnd) noexcept {
    TestApi::CircleRasterizerResolvedInfo info{};
    if (!hostBase || !renderDabRva || textEnd <= textBegin || renderDabRva < textBegin || renderDabRva >= textEnd) {
        return info;
    }
    auto readWin = [&](uintptr_t rva, size_t len, std::vector<uint8_t>& out) noexcept -> bool {
        if (rva < textBegin || rva + len > textEnd) return false;
        try {
            out.resize(len);
        } catch (...) {
            return false;
        }
        return SafeCopyBytes(out.data(), reinterpret_cast<const void*>(hostBase + rva), len);
    };

    // Step 1: Locate unique E8 caller of vram.RenderDab (RenderDabMaterial) inside outer RenderDab dispatcher.
    const uintptr_t scanLo = (renderDabRva > textBegin + 0x100000u) ? (renderDabRva - 0x100000u) : textBegin;
    const uintptr_t scanHi = (renderDabRva + 0x100000u < textEnd) ? (renderDabRva + 0x100000u) : textEnd;
    std::vector<uint8_t> chunk;
    uintptr_t rdCallRva = 0;
    uint32_t rdCallCount = 0;
    if (scanHi <= scanLo + 16u || !readWin(scanLo, static_cast<size_t>(scanHi - scanLo), chunk)) {
        return info;
    }
    for (size_t i = 0; i + 10u <= chunk.size(); ++i) {
        if (chunk[i] == 0xe8u) {
            int32_t rel = 0;
            std::memcpy(&rel, chunk.data() + i + 1u, 4);
            if (static_cast<int64_t>(scanLo + i + 5u) + static_cast<int64_t>(rel) ==
                static_cast<int64_t>(renderDabRva)) {
                rdCallRva = scanLo + i;
                ++rdCallCount;
                if (rdCallCount > 1u) return info;
            }
        }
    }
    if (rdCallCount != 1u || rdCallRva + 10u > textEnd) return info;

    // Step 2: Follow `jmp commonTgt` right after `call vram.RenderDab`; the fallthrough call ending right at
    // `commonTgt` (`[commonTgt - 5] == 0xE8`) is RenderDabCircle on both CSP 5.x & UDM 4.x!
    uint8_t post[5]{};
    if (!SafeCopyBytes(post, reinterpret_cast<const void*>(hostBase + rdCallRva + 5u), sizeof(post))) return info;
    int64_t commonTgtSigned = 0;
    if (post[0] == 0xebu) {
        commonTgtSigned = static_cast<int64_t>(rdCallRva + 7u) + static_cast<int64_t>(static_cast<int8_t>(post[1]));
    } else if (post[0] == 0xe9u) {
        int32_t r = 0;
        std::memcpy(&r, post + 1, 4);
        commonTgtSigned = static_cast<int64_t>(rdCallRva + 10u) + static_cast<int64_t>(r);
    } else {
        return info;
    }
    if (commonTgtSigned < static_cast<int64_t>(textBegin + 5u) || commonTgtSigned >= static_cast<int64_t>(textEnd)) {
        return info;
    }
    const uintptr_t commonTgt = static_cast<uintptr_t>(commonTgtSigned);
    uint8_t preCall[5]{};
    if (!SafeCopyBytes(preCall, reinterpret_cast<const void*>(hostBase + commonTgt - 5u), sizeof(preCall))) return info;
    if (preCall[0] != 0xe8u) return info;
    int32_t rdcRel = 0;
    std::memcpy(&rdcRel, preCall + 1, 4);
    const int64_t rdcSigned = static_cast<int64_t>(commonTgt) + static_cast<int64_t>(rdcRel);
    if (rdcSigned < static_cast<int64_t>(textBegin) || rdcSigned + 0x880 > static_cast<int64_t>(textEnd)) return info;
    const uintptr_t rdcRva = static_cast<uintptr_t>(rdcSigned);
    if (rdcRva == renderDabRva) return info;

    // Step 3: Inside RenderDabCircle [rdcRva .. rdcRva + 0x880], locate the unique epilogue target `epiRva`
    // reached by EXACTLY 4 `(call + jmp epiRva)` pairs (CircleAA, CircleHard, ThinEllipseAA, EllipseAA in order)
    // AND immediately preceded by 1 fallthrough `call` at `epiRva - 5` (EllipseHard), with all 5 targets
    // distinct and structurally verified to load `[ctx + 0xd0]` in their prologue.
    std::vector<uint8_t> win;
    if (!readWin(rdcRva, 0x880u, win)) return info;

    struct CallToEpi {
        uintptr_t epi = 0;
        uintptr_t callSite = 0;
        uintptr_t callee = 0;
    };
    std::vector<CallToEpi> pairs;
    for (size_t i = 0; i + 10u <= win.size(); ++i) {
        if (win[i] != 0xe8u) continue;
        int32_t rel = 0;
        std::memcpy(&rel, win.data() + i + 1u, 4);
        const int64_t calleeSigned = static_cast<int64_t>(rdcRva + i + 5u) + static_cast<int64_t>(rel);
        if (calleeSigned < static_cast<int64_t>(textBegin) || calleeSigned + 0x100 > static_cast<int64_t>(textEnd)) continue;
        int64_t jt = -1;
        if (win[i + 5u] == 0xe9u) {
            int32_t jr = 0;
            std::memcpy(&jr, win.data() + i + 6u, 4);
            jt = static_cast<int64_t>(rdcRva + i + 10u) + static_cast<int64_t>(jr);
        } else if (win[i + 5u] == 0xebu) {
            jt = static_cast<int64_t>(rdcRva + i + 7u) + static_cast<int64_t>(static_cast<int8_t>(win[i + 6u]));
        }
        if (jt > static_cast<int64_t>(rdcRva + 0x400u) && jt < static_cast<int64_t>(rdcRva + 0x880u)) {
            pairs.push_back({static_cast<uintptr_t>(jt), rdcRva + i, static_cast<uintptr_t>(calleeSigned)});
        }
    }

    auto verifyRasterizerPrologue = [&](uintptr_t fnRva) noexcept -> bool {
        uint8_t pb[0x100]{};
        if (!SafeCopyBytes(pb, reinterpret_cast<const void*>(hostBase + fnRva), sizeof(pb))) return false;
        for (size_t j = 0; j + 4u <= sizeof(pb); ++j) {
            if (pb[j] == 0xd0u && pb[j + 1u] == 0x00u && pb[j + 2u] == 0x00u && pb[j + 3u] == 0x00u) {
                return true;
            }
        }
        return false;
    };

    uint32_t validMatchCount = 0;
    TestApi::CircleRasterizerResolvedInfo matched{};
    std::vector<uintptr_t> seenEpis;
    for (const auto& p : pairs) {
        if (std::find(seenEpis.begin(), seenEpis.end(), p.epi) != seenEpis.end()) continue;
        seenEpis.push_back(p.epi);
        std::vector<uintptr_t> four;
        for (const auto& q : pairs) {
            if (q.epi == p.epi) four.push_back(q.callee);
        }
        if (four.size() != 4u) continue;
        if (p.epi < rdcRva + 5u || p.epi > rdcRva + win.size()) continue;
        const size_t e5Off = static_cast<size_t>(p.epi - rdcRva - 5u);
        if (win[e5Off] != 0xe8u) continue;
        int32_t c5Rel = 0;
        std::memcpy(&c5Rel, win.data() + e5Off + 1u, 4);
        const int64_t c5Signed = static_cast<int64_t>(p.epi) + static_cast<int64_t>(c5Rel);
        if (c5Signed < static_cast<int64_t>(textBegin) || c5Signed + 0x100 > static_cast<int64_t>(textEnd)) continue;
        const uintptr_t cands[5] = {four[0], four[1], four[2], four[3], static_cast<uintptr_t>(c5Signed)};
        bool allDistinctAndValid = true;
        for (int a = 0; a < 5; ++a) {
            if (!verifyRasterizerPrologue(cands[a])) { allDistinctAndValid = false; break; }
            for (int b = a + 1; b < 5; ++b) {
                if (cands[a] == cands[b]) { allDistinctAndValid = false; break; }
            }
            if (!allDistinctAndValid) break;
        }
        if (allDistinctAndValid) {
            ++validMatchCount;
            matched.renderDabCircleRva = rdcRva;
            matched.circleAaRva = cands[0];
            matched.circleHardRva = cands[1];
            matched.thinEllipseAaRva = cands[2];
            matched.ellipseAaRva = cands[3];
            matched.ellipseHardRva = cands[4];
        }
    }
    if (validMatchCount == 1u) {
        info = matched;
    }
    return info;
}

thread_local bool gInGpuBlurGen = false;

bool HandleBlurGenGpuImpl(void* ctx, const int32_t* dabRect, int32_t blurRadius) noexcept {
    auto& e = Engine();
    if (!ctx || !dabRect) return false;
    void* blurObj = reinterpret_cast<void*>(SafeLoadPtr(ctx, 0x50));
    if (!blurObj) return false;

    auto syncCarryBeforeFallback = [&]() noexcept {
        std::lock_guard<std::mutex> hl(e.hostMutex_);
        if (e.m1CarryGpuValid_ && e.m1CarryBlurObj_ == blurObj) {
            e.SyncGpuCarryToHostLocked(blurObj);
        }
    };

    auto rejectBlurGen = [&](uint32_t mask) noexcept -> bool {
        e.gpuBlurGenLastRejectMask_.store(mask, std::memory_order_relaxed);
        syncCarryBeforeFallback();
        return false;
    };

    if (!e.ActiveFast() || !e.gpuBlurGenEnabled_.load(std::memory_order_acquire) ||
        !e.gpuBlurGenReady_.load(std::memory_order_acquire) || !e.calls_.readerApi.seek) {
        return rejectBlurGen(1u);
    }
    if (blurRadius < 0 || blurRadius > 512 ||
        CtxLoad<int32_t>(ctx, 0x268) == 0 ||
        CtxLoad<int32_t>(ctx, 0x274) == 0 ||
        CtxLoad<int32_t>(ctx, 0x2a0) != 0) {
        return rejectBlurGen(2u);
    }
    if (blurRadius > 0 && Load<void*>(ctx, 0x158) != nullptr) {
        return rejectBlurGen(4u);
    }

    const int32_t colorMode = CtxLoad<int32_t>(ctx, 0x1f4);
    const uint32_t brightness = CtxLoad<uint32_t>(ctx, 0x1f8);
    if ((colorMode != 0 && colorMode != 1) || (colorMode == 1 && brightness > 4u)) {
        return rejectBlurGen(8u);
    }

    // Wait until Phase 10's first-dab Mode M1 CPU oracle verification completes once per mode.
    const bool m1Verified = (colorMode == 1)
        ? e.firstWetM1PerceptualVerified_.load(std::memory_order_acquire)
        : e.firstWetM1LinearVerified_.load(std::memory_order_acquire);
    if (!m1Verified && !e.mockMode_) {
        return rejectBlurGen(16u);
    }

    // Anti-thrash pre-check: NEVER upload/run GPU BlurGen if the immediately-following
    // TryAxis2D/TryQuad2D/ExecuteWetM1Dab2D will refuse the dab and force 2x synchronous
    // GPU<->CPU carry stalls per dab!
    if (CtxLoad<int32_t>(ctx, 0x1e8) != 0) {
        const void* tex = Load<void*>(ctx, 0x38);
        if (!AcceptsGpuPaperTexture(tex, dabRect[0], dabRect[2] - 1)) {
            return rejectBlurGen(8192u);
        }
    }
    if (!e.mockMode_) {
        WetM1FormatInfo preFmt{};
        if (!ReadWetM1Format(ctx, preFmt) ||
            CtxLoad<int32_t>(ctx, 0x230) != 0 || CtxLoad<int32_t>(ctx, 0x234) != 0) {
            return rejectBlurGen(4096u);
        }
        const int32_t tipW = CtxLoad<int32_t>(ctx, 0x1fc);
        const int32_t tipH = CtxLoad<int32_t>(ctx, 0x200);
        if (tipW <= 0 || tipH <= 0 || tipW > 4096 || tipH > 4096) {
            return rejectBlurGen(4096u);
        }
    }

    const bool isUdm = BrushLabR67Sampling::gUdm405ContextLayout.load(std::memory_order_relaxed);
    const size_t offShift = isUdm ? 0x30u : 0u;
    const void* blurImg = reinterpret_cast<const void*>(SafeLoadPtr(blurObj, 0x18));
    if (!blurImg) {
        return rejectBlurGen(32u);
    }
    const int32_t blurDim = SafeLoadI32(blurObj, 0x68u - offShift);
    const int32_t stretch = SafeLoadI32(blurObj, 0x70u - offShift);
    const int32_t expandFlag = SafeLoadI32(blurObj, 0xacu - offShift);
    // UDM 4.0.5 BlurObj (0x203e5c0) is 0x80 bytes ending at +0x7c (expandFlag) and only supports
    // box blur (mode 0); reading +0x84 on UDM reads past the object into heap garbage!
    const int32_t blurMode = isUdm ? 0 : SafeLoadI32(blurObj, 0xb4u);
    if (blurRadius > 0 && blurMode != 0 && !(blurMode == 1 && blurRadius >= 6)) {
        return rejectBlurGen(64u);
    }
    const int32_t imgW = SafeLoadI32(blurImg, 0x08);
    const int32_t imgH = SafeLoadI32(blurImg, 0x0c);
    const int32_t imgPitch = SafeLoadI32(blurImg, 0x14);
    const int32_t imgStep = SafeLoadI32(blurImg, 0x28);
    auto* imgData = reinterpret_cast<uint8_t*>(SafeLoadPtr(blurImg, 0x40));
    if (!imgData || blurDim <= 0 || blurDim > 2048 || blurDim > imgW || blurDim > imgH ||
        imgStep != 8 || imgPitch < blurDim * 8 || imgPitch > 65536 ||
        stretch < 0 || stretch > 32768) {
        return rejectBlurGen(128u);
    }

    void* wetReader = Load<void*>(ctx, 0x150);
    void* src8Img = Load<void*>(ctx, 0x130);
    if (!wetReader) {
        return rejectBlurGen(256u);
    }
    void* wetImg = reinterpret_cast<void*>(SafeLoadPtr(wetReader, 8));
    void* ctxWetImg = reinterpret_cast<void*>(SafeLoadPtr(ctx, 0x100));
    if (!wetImg || (ctxWetImg && wetImg != ctxWetImg) ||
        SafeLoadI32(wetReader, 0x10) != 1 || SafeLoadI32(wetReader, 0x14) != 1) {
        return rejectBlurGen(256u);
    }
    const int32_t wetImgW = SafeLoadI32(wetImg, 0x60);
    const int32_t wetImgH = SafeLoadI32(wetImg, 0x64);
    if (wetImgW <= 0 || wetImgH <= 0) {
        return rejectBlurGen(256u);
    }

    // Compute exact 0x27de960 origin & clipped localRect.
    int32_t rL = dabRect[0], rT = dabRect[1], rR = dabRect[2], rB = dabRect[3];
    const int32_t rw = rR - rL;
    const int32_t rh = rB - rT;
    if (rw <= 0 || rh <= 0) {
        return rejectBlurGen(512u);
    }
    int32_t originX = rL - ((blurDim - rw) >> 1);
    int32_t originY = rT - ((blurDim - rh) >> 1);
    if (rw > blurDim) {
        rL += (rw - blurDim) / 2;
        rR = rL + blurDim;
        originX = rL;
    }
    if (rh > blurDim) {
        rT += (rh - blurDim) / 2;
        rB = rT + blurDim;
        originY = rT;
    }
    rL = (std::max)(rL, 0);
    rT = (std::max)(rT, 0);
    rR = (std::min)(rR, wetImgW);
    rB = (std::min)(rB, wetImgH);
    if (rL >= rR || rT >= rB) {
        return rejectBlurGen(512u);
    }
    const int32_t localX0 = rL - originX;
    const int32_t localY0 = rT - originY;
    const int32_t localX1 = rR - originX;
    const int32_t localY1 = rB - originY;
    if (localX0 < 0 || localY0 < 0 || localX1 > blurDim || localY1 > blurDim) {
        return rejectBlurGen(512u);
    }

    const int32_t prevX0 = SafeLoadI32(blurObj, 0x84u - offShift);
    const int32_t prevY0 = SafeLoadI32(blurObj, 0x88u - offShift);
    const int32_t prevX1 = SafeLoadI32(blurObj, 0x8cu - offShift);
    const int32_t prevY1 = SafeLoadI32(blurObj, 0x90u - offShift);
    const bool hasPrevRect = (prevX0 < prevX1 && prevY0 < prevY1);

    // Collect & init16 wetImg tiles covering [rL, rT, rR, rB] with ZERO B1 readbacks!
    // Reuse strokeWetTileDir_ (populated by ExecuteWetM1Dab2D) when epochs match to avoid
    // redundant CSP readerSeek calls and collapse 18+ per-tile mutex locks into 1 lock/dab!
    struct PendingBlurPin {
        void* blockHandle = nullptr;
        uintptr_t pagedBlock = 0;
        const void* expectedData = nullptr;
    };
    std::vector<BrushLabVram::BlurGenCarryTileInput> tiles;
    std::vector<PendingBlurPin> allTilePins;
    std::vector<PendingBlurPin> needPinList;
    std::vector<uintptr_t> newlyPinned;
    const uint64_t dirEpochStart = e.strokeDirEpoch_.load(std::memory_order_acquire);
    const uint64_t pinEpochStart = e.strokePinEpoch_.load(std::memory_order_acquire);
    const uintptr_t wetTrBegin = SafeLoadPtr(wetImg, 0x100u);
    const bool canUseWetDir =
        (e.strokeWetDirCachedEpoch_ == dirEpochStart &&
         e.strokeWetDirImg_ == wetImg &&
         e.strokeWetDirTrBegin_ == wetTrBegin &&
         e.strokeWetDirTileW_ > 0 && e.strokeWetDirTileH_ > 0 &&
         !e.strokeWetTileDir_.empty());
    bool usedDirHit = false;
    bool usedFastPinned = false;
    bool prepOk = true;
    try {
        const bool prevInternal = gInVramHostInternal;
        gInVramHostInternal = true;
        struct InternalReset {
            bool prev;
            ~InternalReset() noexcept { gInVramHostInternal = prev; }
        } internalReset{prevInternal};

        auto packTileKeyBlur = [](int32_t l, int32_t t) noexcept -> uint64_t {
            return (uint64_t(static_cast<uint32_t>(l)) << 32) | uint64_t(static_cast<uint32_t>(t));
        };

        uint32_t tilesVisited = 0;
        for (int32_t ty = rT; ty < rB && prepOk; ) {
            int32_t bandBottom = rB;
            for (int32_t tx = rL; tx < rR; ) {
                if (++tilesVisited > e.maxDabTiles_) {
                    prepOk = false;
                    break;
                }
                HostWetTile wt{};
                bool dirHit = false;
                uint64_t entryPinnedEpoch = 0ULL;
                if (canUseWetDir) {
                    const int32_t alignedL = tx & ~(e.strokeWetDirTileW_ - 1);
                    const int32_t alignedT = ty & ~(e.strokeWetDirTileH_ - 1);
                    auto it = e.strokeWetTileDir_.find(packTileKeyBlur(alignedL, alignedT));
                    if (it != e.strokeWetTileDir_.end()) {
                        const auto& ent = it->second;
                        if (tx >= ent.wt.l && tx < ent.wt.r && ty >= ent.wt.t && ty < ent.wt.b &&
                            SafeVerifyWetTilePin(ent.wt.blockHandle, ent.wt.pagedBlock, ent.wt.ctrlBlock,
                                                 nullptr, 0, 0)) {
                            wt = ent.wt;
                            dirHit = true;
                            usedDirHit = true;
                            entryPinnedEpoch = ent.pinnedEpoch;
                            e.strokeDirHits_.fetch_add(1, std::memory_order_relaxed);
                        }
                    }
                }
                if (!dirHit) {
                    bool didInit16 = false;
                    if (!SeekAndInitWetTile(e.calls_.readerApi, wetReader, wetImg, src8Img, tx, ty, wt, didInit16)) {
                        prepOk = false;
                        break;
                    }
                    if (didInit16) {
                        e.wetM3Init16Tiles_.fetch_add(1, std::memory_order_relaxed);
                    }
                }
                if (wt.sharedUses != 1 || wt.r <= tx || wt.b <= ty) {
                    prepOk = false;
                    break;
                }
                bandBottom = (std::min)(bandBottom, (std::min)(rB, wt.b));

                const PendingBlurPin pp{wt.blockHandle, wt.pagedBlock, wt.data};
                allTilePins.push_back(pp);
                if (dirHit && entryPinnedEpoch == pinEpochStart && pinEpochStart != 0ULL) {
                    usedFastPinned = true;
                } else {
                    needPinList.push_back(pp);
                }

                BrushLabVram::BlurGenCarryTileInput in{};
                in.key = {reinterpret_cast<uintptr_t>(wt.image), 0u, wt.l, wt.t,
                          static_cast<uint32_t>(wt.r - wt.l), static_cast<uint32_t>(wt.b - wt.t)};
                in.host.alphaData = const_cast<uint8_t*>(static_cast<const uint8_t*>(wt.data));
                in.host.alphaPitch = wt.alphaPitch;
                in.host.colorData = const_cast<uint8_t*>(static_cast<const uint8_t*>(wt.data)) + wt.colorPlane;
                in.host.colorPitch = wt.colorPitch;
                in.host.maskData = nullptr;
                in.host.maskPitch = 0;
                in.host.wetBlock = wt.pagedBlock;
                in.host.maskBlock = 0;
                in.host.alphaBlock = 0;
                tiles.push_back(in);

                tx = (std::min)(rR, wt.r);
            }
            if (!prepOk || bandBottom <= ty) break;
            ty = bandBottom;
        }
    } catch (...) {
        prepOk = false;
    }

    if (!prepOk || tiles.empty()) {
        e.gpuBlurGenLastRejectMask_.store(1024u, std::memory_order_relaxed);
        std::lock_guard<std::mutex> hl(e.hostMutex_);
        if (e.m1CarryGpuValid_ && e.m1CarryBlurObj_ == blurObj) {
            e.SyncGpuCarryToHostLocked(blurObj);
        }
        return false;
    }

    // Exact 0x27e22d0 overwriteFlag calculation.
    const int32_t curW = localX1 - localX0;
    const int32_t curH = localY1 - localY0;
    int32_t maxW = SafeLoadI32(blurObj, 0x9cu - offShift);
    int32_t maxH = SafeLoadI32(blurObj, 0xa0u - offShift);
    int32_t newMaxW = maxW, newMaxH = maxH;
    uint32_t overwriteFlag = 1u;
    if (expandFlag != 0) {
        const int32_t prevW = prevX1 - prevX0;
        const int32_t prevH = prevY1 - prevY0;
        if (curW > maxW || curH > maxH) {
            newMaxW = curW;
            newMaxH = curH;
            overwriteFlag = 1u;
        } else if (curW > prevW || curH > prevH) {
            overwriteFlag = 0u;
        } else {
            overwriteFlag = 1u;
        }
    }

    bool accepted = false;
    {
        std::lock_guard<std::mutex> hl(e.hostMutex_);
        // Single-lock batch pin: if a B2/B4 dirEpoch raced, reject cleanly; if pinEpoch raced, verify/re-pin ALL tiles!
        if (usedDirHit && e.strokeDirEpoch_.load(std::memory_order_acquire) != dirEpochStart) {
            e.gpuBlurGenLastRejectMask_.store(1024u, std::memory_order_relaxed);
            if (e.m1CarryGpuValid_ && e.m1CarryBlurObj_ == blurObj) {
                e.SyncGpuCarryToHostLocked(blurObj);
            }
            return false;
        }
        const bool pinEpochChanged = usedFastPinned &&
            (e.strokePinEpoch_.load(std::memory_order_acquire) != pinEpochStart);
        const auto& pinsToCheck = pinEpochChanged ? allTilePins : needPinList;
        bool pinOk = true;
        if (!pinsToCheck.empty()) {
            const bool prevInternal = gInVramHostInternal;
            gInVramHostInternal = true;
            for (const auto& pp : pinsToCheck) {
                if (e.pinnedBlocks_.find(pp.pagedBlock) == e.pinnedBlocks_.end()) {
                    void* ptr = e.CallPinForReadInternal(pp.blockHandle);
                    if (!ptr || ptr != pp.expectedData) {
                        if (ptr) e.CallUnpinInternal(pp.pagedBlock);
                        pinOk = false;
                        break;
                    }
                    e.pinnedBlocks_.insert(pp.pagedBlock);
                    newlyPinned.push_back(pp.pagedBlock);
                }
            }
            if (!newlyPinned.empty()) {
                e.UpdatePinnedCountLocked();
            }
            gInVramHostInternal = prevInternal;
        }
        if (!pinOk) {
            e.gpuBlurGenLastRejectMask_.store(1024u, std::memory_order_relaxed);
            for (uintptr_t blk : newlyPinned) {
                e.UnpinSingleBlockLocked(blk, true);
            }
            if (e.m1CarryGpuValid_ && e.m1CarryBlurObj_ == blurObj) {
                e.SyncGpuCarryToHostLocked(blurObj);
            }
            return false;
        }
        const bool needInitialUpload =
            (stretch > 0 && hasPrevRect) &&
            (!e.m1CarryGpuValid_ || e.m1CarryBlurObj_ != blurObj || e.m1CarryDim_ != blurDim);
        bool uploadOk = true;
        if (needInitialUpload) {
            WorkerRequest up{};
            up.op = WorkerOp::UploadM1Carry;
            up.m1CarryHostData = imgData;
            up.m1CarryHostPitch = imgPitch;
            up.m1CarryHostDim = blurDim;
            uploadOk = e.ExecOnWorkerLocked(up);
            if (uploadOk) {
                e.gpuBlurGenHostSyncs_.fetch_add(1, std::memory_order_relaxed);
            }
        }
        if (uploadOk) {
            WorkerRequest req{};
            if (blurRadius == 0) {
                req.op = WorkerOp::BlurGenCarry;
                req.blurGenCb.originX = originX;
                req.blurGenCb.originY = originY;
                req.blurGenCb.localX0 = localX0;
                req.blurGenCb.localY0 = localY0;
                req.blurGenCb.localX1 = localX1;
                req.blurGenCb.localY1 = localY1;
                req.blurGenCb.prevX0 = prevX0;
                req.blurGenCb.prevY0 = prevY0;
                req.blurGenCb.prevX1 = prevX1;
                req.blurGenCb.prevY1 = prevY1;
                req.blurGenCb.blurDim = blurDim;
                req.blurGenCb.stretch = static_cast<uint32_t>(stretch);
                req.blurGenCb.overwriteFlag = overwriteFlag;
                req.blurGenCb.colorMode = static_cast<uint32_t>(colorMode);
                req.blurGenCb.brightness = brightness;
                req.blurGenCb.hasPrevRect = hasPrevRect ? 1u : 0u;
            } else {
                req.op = WorkerOp::BlurGenSpatial;
                req.blurSpatialCb.originX = originX;
                req.blurSpatialCb.originY = originY;
                req.blurSpatialCb.localX0 = localX0;
                req.blurSpatialCb.localY0 = localY0;
                req.blurSpatialCb.localX1 = localX1;
                req.blurSpatialCb.localY1 = localY1;
                req.blurSpatialCb.prevX0 = prevX0;
                req.blurSpatialCb.prevY0 = prevY0;
                req.blurSpatialCb.prevX1 = prevX1;
                req.blurSpatialCb.prevY1 = prevY1;
                req.blurSpatialCb.blurDim = blurDim;
                req.blurSpatialCb.blurRadius = static_cast<uint32_t>(blurRadius);
                req.blurSpatialCb.stretch = static_cast<uint32_t>(stretch);
                req.blurSpatialCb.overwriteFlag = overwriteFlag;
                req.blurSpatialCb.colorMode = static_cast<uint32_t>(colorMode);
                req.blurSpatialCb.brightness = brightness;
                req.blurSpatialCb.hasPrevRect = hasPrevRect ? 1u : 0u;
                req.blurSpatialCb.blurMode = static_cast<uint32_t>(blurMode);
            }
            req.blurGenTiles = &tiles;
            accepted = e.ExecOnWorkerLocked(req) && req.blurGenAccepted;
            if (accepted) {
                e.m1CarryGpuValid_ = true;
                e.m1CarryGpuValidFast_.store(true, std::memory_order_release);
                e.m1CarryDirtyHost_ = true;
                e.m1CarryBlurObj_ = blurObj;
                e.m1CarryDim_ = blurDim;
            } else {
                // Evict & release any newly pinned blocks cleanly on failure!
                WorkerRequest ev{};
                ev.op = WorkerOp::FlushAllAndEvict;
                e.ExecOnWorkerLocked(ev);
                for (uintptr_t blk : newlyPinned) {
                    if (e.pinnedBlocks_.find(blk) != e.pinnedBlocks_.end()) {
                        e.UnpinSingleBlockLocked(blk, true);
                    }
                }
                if (e.m1CarryGpuValid_ && e.m1CarryBlurObj_ == blurObj) {
                    e.SyncGpuCarryToHostLocked(blurObj);
                }
            }
        } else {
            for (uintptr_t blk : newlyPinned) {
                e.UnpinSingleBlockLocked(blk, true);
            }
        }
    }

    if (!accepted) {
        e.gpuBlurGenLastRejectMask_.store(2048u, std::memory_order_relaxed);
        return false;
    }
    e.gpuBlurGenLastRejectMask_.store(0u, std::memory_order_relaxed);
    e.gpuBlurGenLastDim_.store(static_cast<uint32_t>(blurDim), std::memory_order_relaxed);
    e.gpuBlurGenLastW_.store(static_cast<uint32_t>(localX1 - localX0), std::memory_order_relaxed);
    e.gpuBlurGenLastH_.store(static_cast<uint32_t>(localY1 - localY0), std::memory_order_relaxed);
    e.gpuBlurGenLastRadius_.store(static_cast<uint32_t>(blurRadius), std::memory_order_relaxed);
    e.gpuBlurGenLastMode_.store(static_cast<uint32_t>(blurMode), std::memory_order_relaxed);
    e.gpuBlurGenLastStretch_.store(static_cast<uint32_t>(stretch), std::memory_order_relaxed);

    // Update blurObj metadata identically to 0x27de960!
    SafeStoreI32(blurObj, 0x6cu - offShift, blurRadius);
    SafeStoreI32(blurObj, 0xa4u - offShift, colorMode);
    SafeStoreI32(blurObj, 0xa8u - offShift, static_cast<int32_t>(brightness));
    SafeStoreI32(blurObj, 0x94u - offShift, originX);
    SafeStoreI32(blurObj, 0x98u - offShift, originY);
    SafeStoreI32(blurObj, 0x74u - offShift, localX0);
    SafeStoreI32(blurObj, 0x78u - offShift, localY0);
    SafeStoreI32(blurObj, 0x7cu - offShift, localX1);
    SafeStoreI32(blurObj, 0x80u - offShift, localY1);
    SafeStoreI32(blurObj, 0x84u - offShift, localX0);
    SafeStoreI32(blurObj, 0x88u - offShift, localY0);
    SafeStoreI32(blurObj, 0x8cu - offShift, localX1);
    SafeStoreI32(blurObj, 0x90u - offShift, localY1);
    if (expandFlag != 0 && (newMaxW != maxW || newMaxH != maxH)) {
        SafeStoreI32(blurObj, 0x9cu - offShift, newMaxW);
        SafeStoreI32(blurObj, 0xa0u - offShift, newMaxH);
    }
    if (blurRadius > 0) {
        e.gpuBlurGenSpatial_.fetch_add(1, std::memory_order_relaxed);
    } else {
        e.gpuBlurGenCarries_.fetch_add(1, std::memory_order_relaxed);
    }
    return true;
}

__declspec(noinline) void DetourBlurGen(void* ctx, const int32_t* dabRect, int32_t blurRadius) {
    auto& e = Engine();
    if (!gInGpuBlurGen) {
        gInGpuBlurGen = true;
        const bool handled = HandleBlurGenGpuImpl(ctx, dabRect, blurRadius);
        gInGpuBlurGen = false;
        if (handled) return;
        e.gpuBlurGenFallbacks_.fetch_add(1, std::memory_order_relaxed);
    }
    if (e.calls_.origBlurGen) {
        e.calls_.origBlurGen(ctx, dabRect, blurRadius);
    }
}

__declspec(noinline) void DetourRenderRibbonDab(
    void* ctx, const void* clip, const void* tipSharedPtr, uint32_t dabType,
    uint64_t a5, uint64_t a6, uint64_t a7, uint64_t a8, uint64_t a9,
    uint64_t a10, uint64_t a11, uint64_t a12, uint64_t a13, uint64_t a14,
    uint64_t a15, uint64_t a16, uint64_t a17, uint64_t a18) {
    if (const auto poll = gDabPollCb.load(std::memory_order_relaxed)) poll();
    auto& e = Engine();
    e.strokeRenderDabCalls_.fetch_add(1, std::memory_order_relaxed);
    if (e.ShouldSerializeRenderDab(ctx, dabType, static_cast<uint32_t>(a18))) {
        std::unique_lock<std::recursive_mutex> lk(e.renderDabMutex_, std::try_to_lock);
        if (!lk.owns_lock()) {
            e.renderDabSerialized_.fetch_add(1, std::memory_order_relaxed);
            for (int spin = 0; spin < 64 && !lk.owns_lock(); ++spin) {
                _mm_pause();
                if (lk.try_lock()) break;
            }
            if (!lk.owns_lock()) {
                lk.lock();
            }
        }
        e.ribbonDabsSerialized_.fetch_add(1, std::memory_order_relaxed);
        e.calls_.origRenderRibbonDab(ctx, clip, tipSharedPtr, dabType,
                                     a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18);
        return;
    }
    e.calls_.origRenderRibbonDab(ctx, clip, tipSharedPtr, dabType,
                                 a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18);
}

// -----------------------------------------------------------------------------
// Phase 2 (Channel A): Circular / Elliptical Rasterizer Detours
// Ultra-fast ~2ns pass-through for native CSP brushes; routes Vivid/Deep WetM2
// circular/elliptical dabs onto GPU Scheme 2 2D Pigment Reservoir with clean
// CPU fallback to Channel C's HookCircleRowDispatch whenever GPU declines.
// -----------------------------------------------------------------------------
inline bool FastShouldInterceptCircleWetM2(void* ctx, const int32_t* dabRect) noexcept {
    auto& e = Engine();
    if (!e.ActiveFast() || !ctx || !dabRect) return false;
    if (CtxLoad<int32_t>(ctx, 0x268) == 0 ||
        CtxLoad<int32_t>(ctx, 0x270) == 0 ||
        CtxLoad<int32_t>(ctx, 0x274) != 0 ||
        CtxLoad<int32_t>(ctx, 0x2a0) != 0) {
        return false;
    }
    return QueryCompanionColorMixPaintMode() != 0u;
}

inline bool RunSerializedCircleWetM2(
    void* ctx, const int32_t* dabRect,
    double rx, double ry, double sinA, double cosA, double aaWidth) noexcept {
    auto& e = Engine();
    if (const auto poll = gDabPollCb.load(std::memory_order_relaxed)) poll();
    std::lock_guard<std::recursive_mutex> lk(e.renderDabMutex_);
    return e.TryCircleWetM2Impl(ctx, dabRect, rx, ry, sinA, cosA, aaWidth);
}

__declspec(noinline) void DetourCircleAA(void* ctx, const int32_t* dabRect, double aaWidth) {
    auto& e = Engine();
    if (FastShouldInterceptCircleWetM2(ctx, dabRect)) {
        const double r = CtxLoad<double>(ctx, 0x1c0);
        if (RunSerializedCircleWetM2(ctx, dabRect, r, r, 0.0, 1.0, aaWidth)) return;
    }
    if (e.calls_.origCircleAA) e.calls_.origCircleAA(ctx, dabRect, aaWidth);
}

__declspec(noinline) void DetourCircleHard(void* ctx, const int32_t* dabRect) {
    auto& e = Engine();
    if (FastShouldInterceptCircleWetM2(ctx, dabRect)) {
        const double r = CtxLoad<double>(ctx, 0x1c0);
        if (RunSerializedCircleWetM2(ctx, dabRect, r, r, 0.0, 1.0, 0.0)) return;
    }
    if (e.calls_.origCircleHard) e.calls_.origCircleHard(ctx, dabRect);
}

__declspec(noinline) void DetourEllipseAA(
    void* ctx, const int32_t* dabRect, double aaWidth, double thickness, double sinA, double cosA) {
    auto& e = Engine();
    if (FastShouldInterceptCircleWetM2(ctx, dabRect)) {
        const double r = CtxLoad<double>(ctx, 0x1c0);
        if (RunSerializedCircleWetM2(ctx, dabRect, r * thickness, r, sinA, cosA, aaWidth)) return;
    }
    if (e.calls_.origEllipseAA) e.calls_.origEllipseAA(ctx, dabRect, aaWidth, thickness, sinA, cosA);
}

__declspec(noinline) void DetourEllipseHard(
    void* ctx, const int32_t* dabRect, double thickness, double sinA, double cosA) {
    auto& e = Engine();
    if (FastShouldInterceptCircleWetM2(ctx, dabRect)) {
        const double r = CtxLoad<double>(ctx, 0x1c0);
        if (RunSerializedCircleWetM2(ctx, dabRect, r * thickness, r, sinA, cosA, 0.0)) return;
    }
    if (e.calls_.origEllipseHard) e.calls_.origEllipseHard(ctx, dabRect, thickness, sinA, cosA);
}

__declspec(noinline) void DetourThinEllipseAA(
    void* ctx, const int32_t* dabRect, double aaWidth, double innerMinor, double innerMajor, double sinA, double cosA) {
    auto& e = Engine();
    if (FastShouldInterceptCircleWetM2(ctx, dabRect)) {
        const double r = CtxLoad<double>(ctx, 0x1c0);
        const double rx = (innerMinor >= 0.5) ? (innerMinor + 0.5) : (innerMinor * 2.0);
        const double ry = (r > 0.0) ? r : (innerMajor + 0.5);
        const double effAa = (aaWidth > 0.0) ? aaWidth : 1.0;
        if (RunSerializedCircleWetM2(ctx, dabRect, (std::max)(0.5, rx), (std::max)(0.5, ry), sinA, cosA, effAa)) return;
    }
    if (e.calls_.origThinEllipseAA) {
        e.calls_.origThinEllipseAA(ctx, dabRect, aaWidth, innerMinor, innerMajor, sinA, cosA);
    }
}

} // namespace

#ifdef BRUSHLAB_ENABLE_DAB2D_ASM
extern "C" {
void BrushLabVramAxisThunk();
void BrushLabVramQuadThunk();
void* gBrushLabOrigHookAxis = nullptr;
void* gBrushLabOrigHookQuad = nullptr;
uint8_t BrushLabVramTryAxis2D(void* ctx, double scaleX, double scaleY, int32_t tipW, int32_t tipH, uintptr_t callerReturn) noexcept {
    return Engine().TryAxis2DImpl(ctx, scaleX, scaleY, tipW, tipH, callerReturn) ? 1u : 0u;
}
uint8_t BrushLabVramTryQuad2D(void* ctx, const void* points, int32_t mode, uintptr_t callerReturn) noexcept {
    return Engine().TryQuad2DImpl(ctx, points, mode, callerReturn) ? 1u : 0u;
}
}
#endif

void PrewarmDeviceAsync() noexcept {
    auto& e = Engine();
    if (e.workerStartedAtomic_.load(std::memory_order_acquire) ||
        e.faulted_.load(std::memory_order_acquire) ||
        DisabledBySentinel()) {
        return;
    }
    // Check user's saved BrushOptimize settings (%LOCALAPPDATA%\CSPPlus\CSPMOD-Idle.ini)
    // so users with GPU brush acceleration turned OFF incur zero D3D11/VRAM overhead.
    wchar_t localApp[MAX_PATH]{};
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, MAX_PATH);
    if (n == 0 || n >= MAX_PATH - 48) return;
    std::wstring ini(localApp, n);
    ini += L"\\CSPPlus\\CSPMOD-Idle.ini";
    const int gpuVramRaw = GetPrivateProfileIntW(L"BrushOptimize", L"GpuVram", -1, ini.c_str());
    const int gpuVram = (gpuVramRaw < 0)
        ? GetPrivateProfileIntW(L"BrushOptimize", L"OwnedCpu", 0, ini.c_str())
        : gpuVramRaw;
    if (gpuVram == 0) return;
    const int master = GetPrivateProfileIntW(L"BrushOptimize", L"Enabled", -1, ini.c_str());
    if (master == 0) return;

    std::lock_guard<std::mutex> hl(e.hostMutex_);
    if (e.workerStarted_ || e.faulted_.load(std::memory_order_acquire)) return;
    e.mockMode_ = false;
    e.StartWorkerAndWarmupLocked();
}

bool Install(uintptr_t verifiedHostBase) noexcept {
    auto& e = Engine();
    if (e.installed_.load(std::memory_order_acquire)) {
        return !e.mockMode_ && e.hostBase_ == verifiedHostBase && !e.faulted_.load(std::memory_order_acquire);
    }
    if (DisabledBySentinel()) return false;
    if (e.installAttempted_.exchange(true, std::memory_order_acq_rel)) return false;
    if (!BrushLabProfileV2::EnsureInitialized(verifiedHostBase)) return false;
    if (!BrushLabVramProfile::VerifyAll(verifiedHostBase)) return false;
    {
        wchar_t localApp[MAX_PATH]{};
        const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, MAX_PATH);
        if (n > 0 && n < MAX_PATH - 48) {
            std::wstring ini(localApp, n);
            ini += L"\\CSPPlus\\CSPMOD-Idle.ini";
            const int nwc = GetPrivateProfileIntW(L"BrushOptimize", L"NativeWetCadence", 1, ini.c_str());
            e.nativeWetCadenceEnabled_.store(nwc != 0, std::memory_order_release);
        }
    }
    const auto& vram = BrushLabProfileV2::Active().vram;

    // Populate host metadata & install ALL mandatory + optional hooks in ONE single
    // MH_ApplyQueued() transaction WITHOUT blocking on AsyncWarmupThread's hostMutex_!
    e.hostBase_ = verifiedHostBase;
    e.hostImageSize_ = 0x10000000ULL;
    if (SafeReadable(reinterpret_cast<const void*>(verifiedHostBase), sizeof(IMAGE_DOS_HEADER))) {
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(verifiedHostBase);
        if (dos->e_magic == IMAGE_DOS_SIGNATURE && dos->e_lfanew > 0 && dos->e_lfanew < 0x1000) {
            const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(verifiedHostBase + static_cast<size_t>(dos->e_lfanew));
            if (SafeReadable(nt, sizeof(IMAGE_NT_HEADERS64)) && nt->Signature == IMAGE_NT_SIGNATURE &&
                nt->OptionalHeader.SizeOfImage > 0) {
                e.hostImageSize_ = nt->OptionalHeader.SizeOfImage;
            }
        }
    }
    e.readerSeekRva_ = static_cast<uint32_t>(vram.ReaderSeek);
    e.strokeFlushFinishRva_ = static_cast<uint32_t>(vram.StrokeFlushFinish);
    e.calls_.origUnpin = reinterpret_cast<UnpinFn>(verifiedHostBase + vram.BlockUnpin);
    e.calls_.readerApi.construct = reinterpret_cast<decltype(e.calls_.readerApi.construct)>(
        verifiedHostBase + vram.ReaderConstruct);
    e.calls_.readerApi.begin = reinterpret_cast<decltype(e.calls_.readerApi.begin)>(
        verifiedHostBase + vram.ReaderBegin);
    e.calls_.readerApi.seek = reinterpret_cast<decltype(e.calls_.readerApi.seek)>(
        verifiedHostBase + vram.ReaderSeek);
    e.calls_.readerApi.destroy = reinterpret_cast<decltype(e.calls_.readerApi.destroy)>(
        verifiedHostBase + vram.ReaderDestroy);

    struct HookSpec {
        uintptr_t rva;
        void* detour;
        void** original;
    };
    const std::array<HookSpec, 14> specs = {{
        {vram.PinForRead,              reinterpret_cast<void*>(&DetourPinForRead),              reinterpret_cast<void**>(&e.calls_.origPinForRead)},
        {vram.PinForWrite,             reinterpret_cast<void*>(&DetourPinForWrite),             reinterpret_cast<void**>(&e.calls_.origPinForWrite)},
        {vram.TileRecordCopyFrom,      reinterpret_cast<void*>(&DetourTileRecordCopyFrom),      reinterpret_cast<void**>(&e.calls_.origCopyFrom)},
        {vram.TileRecordMoveFrom,      reinterpret_cast<void*>(&DetourTileRecordMoveFrom),      reinterpret_cast<void**>(&e.calls_.origMoveFrom)},
        {vram.BlockCompress,           reinterpret_cast<void*>(&DetourBlockCompress),           reinterpret_cast<void**>(&e.calls_.origCompress)},
        {vram.BlockEvictRaw,           reinterpret_cast<void*>(&DetourBlockEvictRaw),           reinterpret_cast<void**>(&e.calls_.origEvictRaw)},
        {vram.BlockBgCompress,         reinterpret_cast<void*>(&DetourBlockBgCompress),         reinterpret_cast<void**>(&e.calls_.origBgCompress)},
        {vram.TileRecordDtor,          reinterpret_cast<void*>(&DetourTileRecordDtor),          reinterpret_cast<void**>(&e.calls_.origTileDtor)},
        {vram.TileRecordCompactOrFree, reinterpret_cast<void*>(&DetourTileRecordCompactOrFree), reinterpret_cast<void**>(&e.calls_.origCompactOrFree)},
        {vram.TileRecordClear,         reinterpret_cast<void*>(&DetourTileRecordClear),         reinterpret_cast<void**>(&e.calls_.origTileClear)},
        {vram.TileRecordResetBlock,    reinterpret_cast<void*>(&DetourTileRecordResetBlock),    reinterpret_cast<void**>(&e.calls_.origResetBlock)},
        {vram.BlockSerialize,          reinterpret_cast<void*>(&DetourBlockSerialize),          reinterpret_cast<void**>(&e.calls_.origSerialize)},
        {vram.StrokeFlushFinish,       reinterpret_cast<void*>(&DetourStrokeFlushFinish),       reinterpret_cast<void**>(&e.calls_.origStrokeFlushFinish)},
        {vram.RenderDab,               reinterpret_cast<void*>(&DetourRenderDab),               reinterpret_cast<void**>(&e.calls_.origRenderDab)},
    }};

    size_t created = 0;
    bool queued = true;
    for (; created < specs.size(); ++created) {
        if (MH_CreateHook(reinterpret_cast<void*>(verifiedHostBase + specs[created].rva),
                          specs[created].detour, specs[created].original) != MH_OK) {
            break;
        }
    }
    if (created == specs.size()) {
        for (const auto& s : specs) {
            if (MH_QueueEnableHook(reinterpret_cast<void*>(verifiedHostBase + s.rva)) != MH_OK) {
                queued = false;
                break;
            }
        }
    }
    if (created != specs.size() || !queued) {
        for (size_t i = 0; i < created; ++i) {
            MH_RemoveHook(reinterpret_cast<void*>(verifiedHostBase + specs[i].rva));
        }
        return false;
    }

    // Queue all optional hooks into the SAME MinHook transaction so only ONE thread freeze occurs!
    std::vector<void*> optionalQueued;
    optionalQueued.reserve(16);
    bool optDab2D = false;
    bool optComp = false;
    bool optStl = false;
    bool optWet16 = false;
    bool optSplit = false;
    bool optBlurGen = false;
    bool optRibbon = false;
    bool optCircle = false;

#ifdef BRUSHLAB_ENABLE_DAB2D_ASM
    if (BrushLabVramProfile::VerifyDab2DHooks(verifiedHostBase)) {
        void* axisTarget = reinterpret_cast<void*>(verifiedHostBase + vram.HookAxis);
        void* quadTarget = reinterpret_cast<void*>(verifiedHostBase + vram.HookQuad);
        const bool axisCreated = (MH_CreateHook(axisTarget, reinterpret_cast<void*>(&BrushLabVramAxisThunk), &gBrushLabOrigHookAxis) == MH_OK);
        const bool quadCreated = axisCreated && (MH_CreateHook(quadTarget, reinterpret_cast<void*>(&BrushLabVramQuadThunk), &gBrushLabOrigHookQuad) == MH_OK);
        if (axisCreated && quadCreated &&
            MH_QueueEnableHook(axisTarget) == MH_OK &&
            MH_QueueEnableHook(quadTarget) == MH_OK) {
            optionalQueued.push_back(axisTarget);
            optionalQueued.push_back(quadTarget);
            optDab2D = true;
        } else {
            if (quadCreated) MH_RemoveHook(quadTarget);
            if (axisCreated) MH_RemoveHook(axisTarget);
            gBrushLabOrigHookAxis = nullptr;
            gBrushLabOrigHookQuad = nullptr;
        }
    }
#endif

    {
        const auto& prof = BrushLabProfileV2::Active();
        const uintptr_t compRva = ResolveCompositeDirtyRectRva(
            verifiedHostBase, vram.StrokeFlushFinish, prof.textBegin, prof.textEnd);
        if (compRva != 0) {
            void* compTarget = reinterpret_cast<void*>(verifiedHostBase + compRva);
            if (MH_CreateHook(compTarget, reinterpret_cast<void*>(&DetourStrokeCompositeDirtyRect),
                              reinterpret_cast<void**>(&e.calls_.origStrokeCompositeDirtyRect)) == MH_OK) {
                if (MH_QueueEnableHook(compTarget) == MH_OK) {
                    optionalQueued.push_back(compTarget);
                    optComp = true;
                } else {
                    MH_RemoveHook(compTarget);
                    e.calls_.origStrokeCompositeDirtyRect = nullptr;
                }
            }
            const auto stlInfo = ResolveStrokeToLayerInfo(verifiedHostBase, compRva, prof.textBegin, prof.textEnd);
            if (stlInfo.strokeToLayerRva != 0 && stlInfo.accessorMoveToRva != 0) {
                e.calls_.accessorMoveTo = reinterpret_cast<AccessorMoveToFn>(
                    verifiedHostBase + stlInfo.accessorMoveToRva);
                e.stlFlagOff_ = stlInfo.flagOff;
                e.stlColorROff_ = stlInfo.colorROff;
                void* stlTarget = reinterpret_cast<void*>(verifiedHostBase + stlInfo.strokeToLayerRva);
                if (MH_CreateHook(stlTarget, reinterpret_cast<void*>(&DetourStrokeToLayer),
                                  reinterpret_cast<void**>(&e.calls_.origStrokeToLayer)) == MH_OK) {
                    if (MH_QueueEnableHook(stlTarget) == MH_OK) {
                        optionalQueued.push_back(stlTarget);
                        optStl = true;
                    } else {
                        MH_RemoveHook(stlTarget);
                        e.calls_.origStrokeToLayer = nullptr;
                    }
                }
                if (stlInfo.wet16StrokeToLayerRva != 0) {
                    void* wet16Target = reinterpret_cast<void*>(verifiedHostBase + stlInfo.wet16StrokeToLayerRva);
                    if (MH_CreateHook(wet16Target, reinterpret_cast<void*>(&DetourWet16StrokeToLayer),
                                      reinterpret_cast<void**>(&e.calls_.origWet16StrokeToLayer)) == MH_OK) {
                        if (MH_QueueEnableHook(wet16Target) == MH_OK) {
                            optionalQueued.push_back(wet16Target);
                            optWet16 = true;
                        } else {
                            MH_RemoveHook(wet16Target);
                            e.calls_.origWet16StrokeToLayer = nullptr;
                        }
                    }
                }
            }
        }
        const uintptr_t splitRva = ResolveShouldUse2ThreadSplitRva(
            verifiedHostBase, vram.StrokeFlushFinish, prof.textBegin, prof.textEnd);
        if (splitRva != 0) {
            void* splitTarget = reinterpret_cast<void*>(verifiedHostBase + splitRva);
            if (MH_CreateHook(splitTarget, reinterpret_cast<void*>(&DetourShouldUse2ThreadSplit),
                              reinterpret_cast<void**>(&e.calls_.origShouldUse2ThreadSplit)) == MH_OK) {
                if (MH_QueueEnableHook(splitTarget) == MH_OK) {
                    optionalQueued.push_back(splitTarget);
                    optSplit = true;
                } else {
                    MH_RemoveHook(splitTarget);
                    e.calls_.origShouldUse2ThreadSplit = nullptr;
                }
            }
        }
        const auto p15 = ResolvePhase15Info(
            verifiedHostBase, vram.RenderDab, vram.HookQuad,
            static_cast<uint32_t>(CtxOff(0x274)), prof.textBegin, prof.textEnd);
        if (p15.blurGenRva != 0) {
            void* bgTarget = reinterpret_cast<void*>(verifiedHostBase + p15.blurGenRva);
            if (MH_CreateHook(bgTarget, reinterpret_cast<void*>(&DetourBlurGen),
                              reinterpret_cast<void**>(&e.calls_.origBlurGen)) == MH_OK) {
                if (MH_QueueEnableHook(bgTarget) == MH_OK) {
                    optionalQueued.push_back(bgTarget);
                    optBlurGen = true;
                } else {
                    MH_RemoveHook(bgTarget);
                    e.calls_.origBlurGen = nullptr;
                }
            }
        }
        if (p15.renderRibbonDabRva != 0) {
            void* ribTarget = reinterpret_cast<void*>(verifiedHostBase + p15.renderRibbonDabRva);
            if (MH_CreateHook(ribTarget, reinterpret_cast<void*>(&DetourRenderRibbonDab),
                              reinterpret_cast<void**>(&e.calls_.origRenderRibbonDab)) == MH_OK) {
                if (MH_QueueEnableHook(ribTarget) == MH_OK) {
                    optionalQueued.push_back(ribTarget);
                    optRibbon = true;
                } else {
                    MH_RemoveHook(ribTarget);
                    e.calls_.origRenderRibbonDab = nullptr;
                }
            }
        }
        const auto cInfo = ResolveCircleRasterizerInfo(
            verifiedHostBase, vram.RenderDab, prof.textBegin, prof.textEnd);
        if (cInfo.circleAaRva != 0 && cInfo.circleHardRva != 0 && cInfo.thinEllipseAaRva != 0 &&
            cInfo.ellipseAaRva != 0 && cInfo.ellipseHardRva != 0) {
            const HookSpec circleSpecs[5] = {
                {cInfo.circleAaRva,      reinterpret_cast<void*>(&DetourCircleAA),      reinterpret_cast<void**>(&e.calls_.origCircleAA)},
                {cInfo.circleHardRva,    reinterpret_cast<void*>(&DetourCircleHard),    reinterpret_cast<void**>(&e.calls_.origCircleHard)},
                {cInfo.thinEllipseAaRva, reinterpret_cast<void*>(&DetourThinEllipseAA), reinterpret_cast<void**>(&e.calls_.origThinEllipseAA)},
                {cInfo.ellipseAaRva,     reinterpret_cast<void*>(&DetourEllipseAA),     reinterpret_cast<void**>(&e.calls_.origEllipseAA)},
                {cInfo.ellipseHardRva,   reinterpret_cast<void*>(&DetourEllipseHard),   reinterpret_cast<void**>(&e.calls_.origEllipseHard)},
            };
            size_t cCreated = 0;
            bool cQueued = true;
            for (; cCreated < 5; ++cCreated) {
                if (MH_CreateHook(reinterpret_cast<void*>(verifiedHostBase + circleSpecs[cCreated].rva),
                                  circleSpecs[cCreated].detour, circleSpecs[cCreated].original) != MH_OK) {
                    break;
                }
            }
            if (cCreated == 5) {
                for (size_t i = 0; i < 5; ++i) {
                    if (MH_QueueEnableHook(reinterpret_cast<void*>(verifiedHostBase + circleSpecs[i].rva)) != MH_OK) {
                        cQueued = false;
                        break;
                    }
                }
            }
            if (cCreated == 5 && cQueued) {
                for (size_t i = 0; i < 5; ++i) {
                    optionalQueued.push_back(reinterpret_cast<void*>(verifiedHostBase + circleSpecs[i].rva));
                }
                optCircle = true;
            } else {
                for (size_t i = 0; i < cCreated; ++i) {
                    MH_RemoveHook(reinterpret_cast<void*>(verifiedHostBase + circleSpecs[i].rva));
                }
                e.calls_.origCircleAA = nullptr;
                e.calls_.origCircleHard = nullptr;
                e.calls_.origThinEllipseAA = nullptr;
                e.calls_.origEllipseAA = nullptr;
                e.calls_.origEllipseHard = nullptr;
            }
        }
    }

    if (MH_ApplyQueued() != MH_OK) {
        // Apply may have partially enabled hooks; disable only, never remove live trampolines.
        for (const auto& s : specs) {
            MH_DisableHook(reinterpret_cast<void*>(verifiedHostBase + s.rva));
        }
        for (void* opt : optionalQueued) {
            MH_DisableHook(opt);
        }
        return false;
    }

    if (optDab2D) e.dab2DHooksInstalled_.store(true, std::memory_order_release);
    if (optComp) e.compositePacerHooked_.store(true, std::memory_order_release);
    if (optStl) e.gpuCompositeHooked_.store(true, std::memory_order_release);
    if (optWet16) e.wet16CompositeHooked_.store(true, std::memory_order_release);
    if (optSplit) e.parallelSplitHooked_.store(true, std::memory_order_release);
    if (optBlurGen) e.gpuBlurGenHooked_.store(true, std::memory_order_release);
    if (optRibbon) e.ribbonBrushHooked_.store(true, std::memory_order_release);
    if (optCircle) e.circleHooksInstalled_.store(true, std::memory_order_release);

    e.parallelSplitSuppressEnabled_.store(!ParallelSplitSuppressDisabledBySentinel(), std::memory_order_release);
    e.gpuCompositeEnabled_.store(!GpuCompositeDisabledBySentinel(), std::memory_order_release);
    e.gpuDestResidentEnabled_.store(!GpuDestResidentDisabledBySentinel(), std::memory_order_release);
    e.gpuBlurGenEnabled_.store(!GpuBlurGenDisabledBySentinel(), std::memory_order_release);

    if (!e.mipmapExplicit_.load(std::memory_order_acquire)) {
        e.tipSamplingMode_.store(TipSamplingModeBySentinel(), std::memory_order_release);
    }
    if (!e.naturalMediaExplicit_.load(std::memory_order_acquire)) {
        e.naturalMediaMode_.store(NaturalMediaModeBySentinel(), std::memory_order_release);
    }
    if (!e.workerStartedAtomic_.load(std::memory_order_acquire)) {
        std::lock_guard<std::mutex> hl(e.hostMutex_);
        e.mockMode_ = false;
        e.StartWorkerAndWarmupLocked();
    }
    if (e.faulted_.load(std::memory_order_acquire)) return false;
    e.installed_.store(true, std::memory_order_release);
    return true;
}

bool SetEnabled(bool on) noexcept {
    auto& e = Engine();
    if (!on) {
        e.enabled_.store(false, std::memory_order_release);
        e.SetCompanionGpuActiveNotified(false);
        FlushAllAndEvict();
        return true;
    }
    if (!e.installed_.load(std::memory_order_acquire) ||
        e.faulted_.load(std::memory_order_acquire) ||
        DisabledBySentinel()) {
        e.enabled_.store(false, std::memory_order_release);
        e.SetCompanionGpuActiveNotified(false);
        return false;
    }
    e.enabled_.store(true, std::memory_order_release);
    const bool gpuStlReady = e.gpuCompositeHooked_.load(std::memory_order_acquire) &&
                             e.gpuCompositeReady_.load(std::memory_order_acquire) &&
                             e.gpuCompositeEnabled_.load(std::memory_order_acquire);
    e.SetCompanionGpuActiveNotified(gpuStlReady);
    return true;
}

bool SetTipSamplingMode(uint8_t mode) noexcept {
    const uint8_t clamped = (mode >= 2u) ? 2u : ((mode == 1u) ? 1u : 0u);
    Engine().mipmapExplicit_.store(true, std::memory_order_release);
    Engine().tipSamplingMode_.store(clamped, std::memory_order_release);
    return true;
}

uint8_t GetTipSamplingMode() noexcept {
    return Engine().tipSamplingMode_.load(std::memory_order_acquire);
}

bool SetMipmapEnabled(bool on) noexcept {
    return SetTipSamplingMode(on ? 1u : 0u);
}

bool MipmapEnabled() noexcept {
    return GetTipSamplingMode() != 0u;
}

bool Enabled() noexcept {
    return Engine().ActiveFast();
}

void OnBeforeRow(void* context, int32_t, int32_t, int32_t) noexcept {
    auto& e = Engine();
    if (!e.ActiveFast() || !context) return;
    const DWORD owner = e.dabStageOwnerTid_.load(std::memory_order_acquire);
    const DWORD tid = GetCurrentThreadId();
    gInVramDabEligible = (owner == 0u || owner == tid);
}

bool TryRow(void* context, int32_t first, int32_t last, int32_t y, CspModRowSampleFn sample) noexcept {
    return Engine().TryRowImpl(context, first, last, y, sample);
}

void OnRegionExit() noexcept {
    Engine().OnRegionExitImpl();
}

void FlushAllAndEvict() noexcept {
    Engine().HandleStrokeEnd();
}

void FlushAllKeepResident() noexcept {
    Engine().FlushAllKeepResidentForCpuComposite();
}

bool HasDirtyTiles() noexcept {
    auto& e = Engine();
    return e.dirtySlots_.load(std::memory_order_acquire) != 0 ||
           e.pendingAsyncDabs_.load(std::memory_order_acquire) != 0;
}

uint64_t LastFlushQpc() noexcept {
    return Engine().lastFlushQpcAtomic_.load(std::memory_order_acquire);
}

void SetDabPollCallback(DabPollFn fn) noexcept {
    gDabPollCb.store(fn, std::memory_order_release);
}

void NotifyCompositeBurstAction(unsigned action) noexcept {
    auto& e = Engine();
    if (action == 0u) {
        std::lock_guard<std::mutex> cl(e.compositeMutex_);
        e.burstCompositeActive_ = true;
    } else if (action == 1u) {
        FlushPendingStrokeCompositeImpl(/*onlyIfPaceDue=*/true);
    } else {
        {
            std::lock_guard<std::mutex> cl(e.compositeMutex_);
            e.burstCompositeActive_ = false;
        }
        FlushPendingStrokeCompositeImpl(/*onlyIfPaceDue=*/false);
    }
}

void FlushPendingStrokeComposite() noexcept {
    FlushPendingStrokeCompositeImpl(/*onlyIfPaceDue=*/false);
}

void FlushPendingStrokeCompositeIfDue() noexcept {
    FlushPendingStrokeCompositeImpl(/*onlyIfPaceDue=*/true);
}

void SetCompositePaceMs(uint32_t ms) noexcept {
    auto& e = Engine();
    const uint32_t clamped = (std::max)(4u, (std::min)(33u, ms));
    e.compositePaceExplicit_.store(true, std::memory_order_release);
    e.compositePaceMs_.store(clamped, std::memory_order_release);
    if (e.qpcFreq_ > 0) {
        e.compositePaceTicks_.store((std::max<int64_t>)(1, e.qpcFreq_ * int64_t(clamped) / 1000), std::memory_order_release);
    }
}

void SetParallelSplitSuppressEnabled(bool on) noexcept {
    Engine().parallelSplitSuppressEnabled_.store(on, std::memory_order_release);
}

bool ParallelSplitSuppressEnabled() noexcept {
    return Engine().parallelSplitSuppressEnabled_.load(std::memory_order_acquire);
}

void SetGpuCompositeEnabled(bool on) noexcept {
    auto& e = Engine();
    e.gpuCompositeEnabled_.store(on, std::memory_order_release);
    const bool gpuStlReady = on &&
                             e.enabled_.load(std::memory_order_acquire) &&
                             e.gpuCompositeHooked_.load(std::memory_order_acquire) &&
                             e.gpuCompositeReady_.load(std::memory_order_acquire);
    e.SetCompanionGpuActiveNotified(gpuStlReady);
}

bool GpuCompositeEnabled() noexcept {
    return Engine().gpuCompositeEnabled_.load(std::memory_order_acquire);
}

void SetGpuDestResidentEnabled(bool on) noexcept {
    Engine().gpuDestResidentEnabled_.store(on, std::memory_order_release);
}

bool GpuDestResidentEnabled() noexcept {
    return Engine().gpuDestResidentEnabled_.load(std::memory_order_acquire);
}

void SetGpuBlurGenEnabled(bool on) noexcept {
    Engine().gpuBlurGenEnabled_.store(on, std::memory_order_release);
}

bool GpuBlurGenEnabled() noexcept {
    return Engine().gpuBlurGenEnabled_.load(std::memory_order_acquire);
}

void SetNaturalMediaMode(uint32_t mode) noexcept {
    Engine().naturalMediaExplicit_.store(true, std::memory_order_release);
    Engine().naturalMediaMode_.store(mode & 3u, std::memory_order_release);
}

uint32_t GetNaturalMediaMode() noexcept {
    return Engine().naturalMediaMode_.load(std::memory_order_acquire);
}

bool IsGpuReady() noexcept {
    auto& e = Engine();
    return e.ready_.load(std::memory_order_acquire) && !e.faulted_.load(std::memory_order_acquire);
}

bool TrySubmitLiquifyWarpBilinear(
    const uint32_t* srcPixels, uint32_t srcW, uint32_t srcH,
    int32_t srcOriginX, int32_t srcOriginY,
    const int32_t* dispXY, uint32_t dstW, uint32_t dstH,
    int32_t dstOriginX, int32_t dstOriginY,
    uint8_t fillAlpha, uint32_t numCh,
    uint32_t* outPixels) noexcept {
    auto& e = Engine();
    if (!e.ready_.load(std::memory_order_acquire) || e.faulted_.load(std::memory_order_acquire)) {
        return false;
    }
    if (!srcPixels || !dispXY || !outPixels || !srcW || !srcH || !dstW || !dstH) return false;
    std::lock_guard<std::mutex> hl(e.hostMutex_);
    WorkerRequest req{};
    req.op = WorkerOp::LiquifyWarpBilinear;
    req.liquifySrcPixels = srcPixels;
    req.liquifySrcW = srcW;
    req.liquifySrcH = srcH;
    req.liquifySrcOriginX = srcOriginX;
    req.liquifySrcOriginY = srcOriginY;
    req.liquifyDispXY = dispXY;
    req.liquifyDstW = dstW;
    req.liquifyDstH = dstH;
    req.liquifyDstOriginX = dstOriginX;
    req.liquifyDstOriginY = dstOriginY;
    req.liquifyFillAlpha = fillAlpha;
    req.liquifyNumCh = numCh;
    req.liquifyOutPixels = outPixels;
    return e.ExecOnWorkerLocked(req) && req.liquifyAccepted;
}

Status GetStatus() noexcept {
    auto& e = Engine();
    Status s{};
    s.installed = e.installed_.load(std::memory_order_acquire);
    s.enabled = e.enabled_.load(std::memory_order_acquire);
    s.ready = e.ready_.load(std::memory_order_acquire);
    s.faulted = e.faulted_.load(std::memory_order_acquire);
    s.firstDabVerified = e.firstDabVerified_.load(std::memory_order_acquire);
    s.activeSlots = e.activeSlots_.load(std::memory_order_acquire);
    s.dirtySlots = e.dirtySlots_.load(std::memory_order_acquire);
    s.pinnedBlocks = e.pinnedCount_.load(std::memory_order_acquire);
    s.faultCode = e.faultCode_.load(std::memory_order_acquire);

    s.dabsSubmitted = e.dabsSubmitted_.load(std::memory_order_relaxed);
    s.rowsAccepted = e.rowsAccepted_.load(std::memory_order_relaxed);
    s.rowsRefused = e.rowsRefused_.load(std::memory_order_relaxed);
    s.pixelsAccepted = e.pixelsAccepted_.load(std::memory_order_relaxed);
    s.displayPaceFlushes = e.displayPaceFlushes_.load(std::memory_order_relaxed);
    s.strokeEndFlushes = e.strokeEndFlushes_.load(std::memory_order_relaxed);
    s.b1ReadFlushes = e.b1ReadFlushes_.load(std::memory_order_relaxed);
    s.b2UndoFlushes = e.b2UndoFlushes_.load(std::memory_order_relaxed);
    s.b3EvictFlushes = e.b3EvictFlushes_.load(std::memory_order_relaxed);
    s.b3BgCompressFlushes = e.b3BgCompressFlushes_.load(std::memory_order_relaxed);
    s.b3LifecycleEvicts = e.b3LifecycleEvicts_.load(std::memory_order_relaxed);
    s.b4CowFlushes = e.b4CowFlushes_.load(std::memory_order_relaxed);
    s.b4ForeignWriteInvalidates = e.b4ForeignWriteInvalidates_.load(std::memory_order_relaxed);
    s.b4SerializeFlushes = e.b4SerializeFlushes_.load(std::memory_order_relaxed);
    s.midDabFallbackFlushes = e.midDabFallbackFlushes_.load(std::memory_order_relaxed);
    s.tipCacheHits = e.tipCacheHits_.load(std::memory_order_relaxed);
    s.asyncDabsQueued = e.asyncDabsQueued_.load(std::memory_order_relaxed);
    s.renderDabSerialized = e.renderDabSerialized_.load(std::memory_order_relaxed);
    s.dabs2DSubmitted = e.dabs2DSubmitted_.load(std::memory_order_relaxed);
    s.dabs2DQuadSubmitted = e.dabs2DQuadSubmitted_.load(std::memory_order_relaxed);
    s.alphaOnlyDabs = e.alphaOnlyDabs_.load(std::memory_order_relaxed);
    s.rgbaTipDabs = e.rgbaTipDabs_.load(std::memory_order_relaxed);
    s.nonHqDabs = e.nonHqDabs_.load(std::memory_order_relaxed);
    s.maskedDabs = e.maskedDabs_.load(std::memory_order_relaxed);
    s.flatTipDabs = e.flatTipDabs_.load(std::memory_order_relaxed);
    s.dab2DHooksInstalled = e.dab2DHooksInstalled_.load(std::memory_order_acquire);

    s.tipCacheMissWatchOverflow = e.tipCacheMissWatchOverflow_.load(std::memory_order_relaxed);
    s.tipCacheMissOversize = e.tipCacheMissOversize_.load(std::memory_order_relaxed);
    s.paperFastReuses = e.paperFastReuses_.load(std::memory_order_relaxed);
    s.paperFullCompares = e.paperFullCompares_.load(std::memory_order_relaxed);
    s.dab2DRefusedTileLimit = e.dab2DRefusedTileLimit_.load(std::memory_order_relaxed);
    s.dab2DRefusedWetMix = e.dab2DRefusedWetMix_.load(std::memory_order_relaxed);
    s.pressureFlushes = e.pressureFlushes_.load(std::memory_order_relaxed);
    s.tipSamplingMode = e.tipSamplingMode_.load(std::memory_order_acquire);
    s.mipmapEnabled = (s.tipSamplingMode != 0u);
    s.strokeDirHits = e.strokeDirHits_.load(std::memory_order_relaxed);
    s.strokeDirMisses = e.strokeDirMisses_.load(std::memory_order_relaxed);
    s.strokeDirRetries = e.strokeDirRetries_.load(std::memory_order_relaxed);
    s.strokeDirB1Repins = e.strokeDirB1Repins_.load(std::memory_order_relaxed);
    s.firstWetDabVerified = e.firstWetLinearVerified_.load(std::memory_order_acquire) ||
                            e.firstWetPerceptualVerified_.load(std::memory_order_acquire);
    s.wetM3Dabs = e.wetM3Dabs_.load(std::memory_order_relaxed);
    s.wetM3PerceptualDabs = e.wetM3PerceptualDabs_.load(std::memory_order_relaxed);
    s.wetM3Init16Tiles = e.wetM3Init16Tiles_.load(std::memory_order_relaxed);
    s.firstWetM2DabVerified = e.firstWetM2LinearVerified_.load(std::memory_order_acquire) ||
                              e.firstWetM2PerceptualVerified_.load(std::memory_order_acquire);
    s.wetM2Dabs = e.wetM2Dabs_.load(std::memory_order_relaxed);
    s.wetM2PerceptualDabs = e.wetM2PerceptualDabs_.load(std::memory_order_relaxed);
    s.firstWetM1DabVerified = e.firstWetM1LinearVerified_.load(std::memory_order_acquire) ||
                              e.firstWetM1PerceptualVerified_.load(std::memory_order_acquire);
    s.wetM1Dabs = e.wetM1Dabs_.load(std::memory_order_relaxed);
    s.wetM1PerceptualDabs = e.wetM1PerceptualDabs_.load(std::memory_order_relaxed);
    s.wetSamplerCadenceSkips = e.wetSamplerCadenceSkips_.load(std::memory_order_relaxed);
    s.sparseTilesCulled = e.sparseTilesCulled_.load(std::memory_order_relaxed);
    s.sparseDabsShrunk = e.sparseDabsShrunk_.load(std::memory_order_relaxed);
    s.compositePacerHooked = e.compositePacerHooked_.load(std::memory_order_acquire);
    s.strokeCompositesDeferred = e.strokeCompositesDeferred_.load(std::memory_order_relaxed);
    s.strokeCompositesFlushed = e.strokeCompositesFlushed_.load(std::memory_order_relaxed);
    s.compositeLastRejectMask = e.compositeLastRejectMask_.load(std::memory_order_relaxed);
    s.parallelSplitHooked = e.parallelSplitHooked_.load(std::memory_order_acquire);
    s.parallelSplitsSuppressed = e.parallelSplitsSuppressed_.load(std::memory_order_relaxed);
    s.gpuCompositeHooked = e.gpuCompositeHooked_.load(std::memory_order_acquire);
    s.wet16CompositeHooked = e.wet16CompositeHooked_.load(std::memory_order_acquire);
    s.gpuCompositeReady = e.gpuCompositeReady_.load(std::memory_order_acquire);
    s.gpuDestResident = e.gpuDestResidentEnabled_.load(std::memory_order_acquire);
    s.gpuStrokeComposites = e.gpuStrokeComposites_.load(std::memory_order_relaxed);
    s.gpuStrokeCompositeTiles = e.gpuStrokeCompositeTiles_.load(std::memory_order_relaxed);
    s.gpuStrokeCompositeFallbacks = e.gpuStrokeCompositeFallbacks_.load(std::memory_order_relaxed);
    s.gpuStrokeCompositeColorStrokes = e.gpuStrokeCompositeColorStrokes_.load(std::memory_order_relaxed);
    s.gpuDualBrushComposites = e.gpuDualBrushComposites_.load(std::memory_order_relaxed);
    s.gpuCompositeLastRejectMask = e.gpuCompositeLastRejectMask_.load(std::memory_order_relaxed);
    s.compositeDiagFlags = e.compositeDiagFlags_.load(std::memory_order_relaxed);
    s.gpuBlurGenHooked = e.gpuBlurGenHooked_.load(std::memory_order_acquire);
    s.gpuBlurGenReady = e.gpuBlurGenReady_.load(std::memory_order_acquire);
    s.gpuBlurGenCarries = e.gpuBlurGenCarries_.load(std::memory_order_relaxed);
    s.gpuBlurGenSpatial = e.gpuBlurGenSpatial_.load(std::memory_order_relaxed);
    s.gpuBlurGenFallbacks = e.gpuBlurGenFallbacks_.load(std::memory_order_relaxed);
    s.gpuBlurGenHostSyncs = e.gpuBlurGenHostSyncs_.load(std::memory_order_relaxed);
    s.gpuBlurGenLastRejectMask = e.gpuBlurGenLastRejectMask_.load(std::memory_order_relaxed);
    s.gpuBlurGenLastDim = e.gpuBlurGenLastDim_.load(std::memory_order_relaxed);
    s.gpuBlurGenLastW = e.gpuBlurGenLastW_.load(std::memory_order_relaxed);
    s.gpuBlurGenLastH = e.gpuBlurGenLastH_.load(std::memory_order_relaxed);
    s.gpuBlurGenLastRadius = e.gpuBlurGenLastRadius_.load(std::memory_order_relaxed);
    s.gpuBlurGenLastMode = e.gpuBlurGenLastMode_.load(std::memory_order_relaxed);
    s.gpuBlurGenLastStretch = e.gpuBlurGenLastStretch_.load(std::memory_order_relaxed);
    s.ribbonBrushHooked = e.ribbonBrushHooked_.load(std::memory_order_acquire);
    s.ribbonDabsSerialized = e.ribbonDabsSerialized_.load(std::memory_order_relaxed);
    s.naturalMediaMode = e.naturalMediaMode_.load(std::memory_order_acquire);
    e.colorMix_.FillStatus(s);
    s.circleHooksInstalled = e.circleHooksInstalled_.load(std::memory_order_acquire);
    s.circleWetM2Dabs = e.circleWetM2Dabs_.load(std::memory_order_relaxed);
    s.compositePaceMs = e.compositePaceMs_.load(std::memory_order_acquire);
    s.calibratedMicroCoalesceUs = e.microCoalesceUs_.load(std::memory_order_acquire);

    {
        std::lock_guard<std::mutex> sl(e.statsMutex_);
        s.b1CallerCount = e.b1CallerCount_;
        for (uint32_t i = 0; i < e.b1CallerCount_ && i < Status::kMaxB1Callers; ++i) {
            s.b1Callers[i] = e.b1Callers_[i];
        }
        s.calibrationCompleted = e.activeCalibration_.completed;
        s.calibratedReadbackMBps = e.activeCalibration_.readbackMBps;
        s.calibratedFillMPixPerSec = e.activeCalibration_.fillMPixPerSec;
        s.calibratedPingPongThreshold = e.activeCalibration_.pingPongThresholdTiles;
        s.displayRefreshHz = e.activeCalibration_.displayRefreshHz;
        s.memoryTier = e.activeBudget_.tier;
        s.poolMaxSlots = e.poolMaxSlots_;
        s.dirtyPressureSlots = e.dirtyPressureSlots_;
        s.maxDabTiles = e.maxDabTiles_;
        s.dedicatedVramBytes = e.activeBudget_.dedicatedVramBytes;
        s.tipCacheMaxBytes = e.tipCacheMaxBytes_;
        s.gpuSyncFlushes = e.lastDevStats_.gpuSyncFlushes;
        s.gpuTilesReadBack = e.lastDevStats_.gpuTilesReadBack;
        s.tipUploads = e.lastDevStats_.tipUploads;
        s.tipReuses = e.lastDevStats_.tipReuses;
        s.tipCacheLruEvictions = e.lastDevStats_.tipLruEvictions;
        s.tipCacheBudgetEvictions = e.lastDevStats_.tipBudgetEvictions;
        s.dab2DMergedDispatches = e.lastDevStats_.dab2DMergedDispatches;
        s.dab2DPerTileDispatches = e.lastDevStats_.dab2DPerTileDispatches;
        s.dab2DMipDispatches = e.lastDevStats_.dab2DMipDispatches;
        s.tipMipBuilds = e.lastDevStats_.tipMipBuilds;
        s.paperMipBuilds = e.lastDevStats_.paperMipBuilds;
        s.pingPongOverlaps = e.lastDevStats_.pingPongOverlaps;
        s.multiDabBatches = e.lastDevStats_.multiDabBatches;
        s.multiDabDabsCoalesced = e.lastDevStats_.multiDabDabsCoalesced;
        s.multiDabCrossTipBatches = e.lastDevStats_.multiDabCrossTipBatches;
        s.wetM3SamplerBytesRead = e.lastDevStats_.wetM3SamplerBytesRead;
        s.wetM2UnderlayUploads = e.lastDevStats_.wetM2UnderlayUploads;
        s.wetM2UnderlayHits = e.lastDevStats_.wetM2UnderlayHits;
        s.wetM2AsyncUnderlayMisses = e.lastDevStats_.wetM2AsyncUnderlayMisses;
        s.wetM2SamplerBytesRead = e.lastDevStats_.wetM2SamplerBytesRead;
        s.gpuStrokeCompositeBaseHits = e.lastDevStats_.strokeCompositeBaseHits;
        s.gpuStrokeCompositeBaseUploads = e.lastDevStats_.strokeCompositeBaseUploads;
        s.gpuStrokeCompositeDestDeferred = e.lastDevStats_.strokeCompositeDestDeferred;
        s.gpuStrokeCompositeDestFlushes = e.lastDevStats_.strokeCompositeDestFlushes;
        s.precompiledShaderHits = e.lastDevStats_.precompiledShaderHits;
        s.runtimeShaderCompiles = e.lastDevStats_.runtimeShaderCompiles;
        s.paperUploads = e.lastDevStats_.paperUploads;
        s.paperReuses = e.lastDevStats_.paperReuses;
        s.tileHits = e.lastPoolStats_.tileHits;
        s.tileMisses = e.lastPoolStats_.tileMisses;
        s.blankFastInits = e.lastPoolStats_.blankFastInits;
        s.lruDirtyEvictions = e.lastPoolStats_.dirtyEvictionFlushes;
        s.lruBatchEvictions = e.lastPoolStats_.lruBatchEvictions;
    }
    return s;
}

void Write(FILE* f) noexcept {
    if (!f) return;
    const auto s = GetStatus();
    std::fprintf(f,
        "\"vram_host\":{\"installed\":%s,\"enabled\":%s,\"ready\":%s,\"faulted\":%s,\"first_dab_verified\":%s,"
        "\"mipmap_enabled\":%s,\"tip_sampling_mode\":%u,"
        "\"fault_code\":%u,\"memory_tier\":%u,\"pool_max_slots\":%u,\"dirty_pressure_slots\":%u,\"max_dab_tiles\":%u,"
        "\"dedicated_vram_mb\":%llu,\"tip_cache_budget_mb\":%llu,"
        "\"active_slots\":%u,\"dirty_slots\":%u,\"pinned_blocks\":%u,"
        "\"dabs\":%llu,\"rows_accepted\":%llu,\"rows_refused\":%llu,\"pixels\":%llu,"
        "\"gpu_sync_flushes\":%llu,\"tiles_read_back\":%llu,\"ping_pong_overlaps\":%llu,\"tile_hits\":%llu,\"tile_misses\":%llu,"
        "\"blank_fast_inits\":%llu,\"tip_uploads\":%llu,\"tip_reuses\":%llu,\"paper_uploads\":%llu,\"paper_reuses\":%llu,"
        "\"display_pace_flushes\":%llu,\"pressure_flushes\":%llu,\"stroke_end_flushes\":%llu,"
        "\"lru_dirty_evictions\":%llu,\"lru_batch_evictions\":%llu,"
        "\"b1_read_flushes\":%llu,\"b2_undo_flushes\":%llu,\"b3_evict_flushes\":%llu,"
        "\"b3_bg_compress_flushes\":%llu,\"b3_lifecycle_evicts\":%llu,\"b4_cow_flushes\":%llu,"
        "\"b4_foreign_write_invalidates\":%llu,\"b4_serialize_flushes\":%llu,\"mid_dab_fallback_flushes\":%llu,"
        "\"tip_cache_hits\":%llu,\"tip_watch_overflow\":%llu,\"tip_oversize\":%llu,"
        "\"tip_lru_evictions\":%llu,\"tip_budget_evictions\":%llu,"
        "\"paper_fast_reuses\":%llu,\"paper_full_compares\":%llu,"
        "\"stroke_dir_hits\":%llu,\"stroke_dir_misses\":%llu,\"stroke_dir_retries\":%llu,\"stroke_dir_b1_repins\":%llu,"
        "\"async_dabs_queued\":%llu,\"render_dab_serialized\":%llu,"
        "\"dab2d_hooks\":%s,\"dabs_2d\":%llu,\"dabs_2d_quad\":%llu,"
        "\"dab2d_merged_dispatches\":%llu,\"dab2d_per_tile_dispatches\":%llu,"
        "\"dab2d_mip_dispatches\":%llu,\"tip_mip_builds\":%llu,\"paper_mip_builds\":%llu,"
        "\"dab2d_refused_tiles\":%llu,\"dab2d_refused_wet_mix\":%llu,"
        "\"wet_m3_dabs\":%llu,\"wet_m3_perceptual_dabs\":%llu,\"wet_m3_init16_tiles\":%llu,\"wet_m3_sampler_bytes\":%llu,"
        "\"wet_m2_dabs\":%llu,\"wet_m2_perceptual_dabs\":%llu,\"wet_m2_underlay_uploads\":%llu,\"wet_m2_underlay_hits\":%llu,\"wet_m2_async_underlay_misses\":%llu,\"wet_m2_sampler_bytes\":%llu,"
        "\"wet_m1_dabs\":%llu,\"wet_m1_perceptual_dabs\":%llu,\"wet_sampler_cadence_skips\":%llu,"
        "\"cal_done\":%s,\"cal_readback_mbps\":%u,\"cal_fill_mpixs\":%u,\"cal_pp_thresh\":%u,\"cal_micro_us\":%u,\"display_hz\":%u,\"comp_pace_ms\":%u,"
        "\"sparse_tiles_culled\":%llu,\"sparse_dabs_shrunk\":%llu,\"multi_dab_batches\":%llu,\"multi_dab_dabs_coalesced\":%llu,\"multi_dab_cross_tip_batches\":%llu,"
        "\"composite_pacer_hooked\":%s,\"composites_deferred\":%llu,\"composites_flushed\":%llu,"
        "\"parallel_split_hooked\":%s,\"parallel_splits_suppressed\":%llu,"
        "\"gpu_composite_hooked\":%s,\"wet16_composite_hooked\":%s,\"gpu_composite_ready\":%s,\"gpu_dest_resident\":%s,\"gpu_composites\":%llu,\"gpu_composite_tiles\":%llu,"
        "\"gpu_composite_fallbacks\":%llu,\"gpu_composite_base_hits\":%llu,\"gpu_composite_base_uploads\":%llu,"
        "\"gpu_composite_dest_deferred\":%llu,\"gpu_composite_dest_flushes\":%llu,\"gpu_composite_color_strokes\":%llu,\"gpu_dual_brush_composites\":%llu,\"gpu_composite_reject_mask\":%u,\"comp_diag_flags\":%u,"
        "\"gpu_blurgen_hooked\":%s,\"gpu_blurgen_ready\":%s,\"gpu_blurgen_carries\":%llu,\"gpu_blurgen_spatial\":%llu,\"gpu_blurgen_fallbacks\":%llu,"
        "\"gpu_blurgen_host_syncs\":%llu,\"gpu_blurgen_reject_mask\":%u,\"ribbon_brush_hooked\":%s,\"ribbon_dabs_serialized\":%llu,"
        "\"circle_hooks\":%s,\"circle_wet_m2_dabs\":%llu,"
        "\"natural_media_mode\":%u,"
        "\"alpha_only_dabs\":%llu,\"rgba_tip_dabs\":%llu,\"non_hq_dabs\":%llu,\"masked_dabs\":%llu,\"flat_tip_dabs\":%llu,\"b1_callers\":[",
        s.installed ? "true" : "false", s.enabled ? "true" : "false", s.ready ? "true" : "false",
        s.faulted ? "true" : "false", s.firstDabVerified ? "true" : "false",
        s.mipmapEnabled ? "true" : "false", static_cast<unsigned>(s.tipSamplingMode),
        s.faultCode, s.memoryTier, s.poolMaxSlots, s.dirtyPressureSlots, s.maxDabTiles,
        static_cast<unsigned long long>(s.dedicatedVramBytes / (1024ULL * 1024ULL)),
        static_cast<unsigned long long>(s.tipCacheMaxBytes / (1024ULL * 1024ULL)),
        s.activeSlots, s.dirtySlots, s.pinnedBlocks,
        static_cast<unsigned long long>(s.dabsSubmitted),
        static_cast<unsigned long long>(s.rowsAccepted),
        static_cast<unsigned long long>(s.rowsRefused),
        static_cast<unsigned long long>(s.pixelsAccepted),
        static_cast<unsigned long long>(s.gpuSyncFlushes),
        static_cast<unsigned long long>(s.gpuTilesReadBack),
        static_cast<unsigned long long>(s.pingPongOverlaps),
        static_cast<unsigned long long>(s.tileHits),
        static_cast<unsigned long long>(s.tileMisses),
        static_cast<unsigned long long>(s.blankFastInits),
        static_cast<unsigned long long>(s.tipUploads),
        static_cast<unsigned long long>(s.tipReuses),
        static_cast<unsigned long long>(s.paperUploads),
        static_cast<unsigned long long>(s.paperReuses),
        static_cast<unsigned long long>(s.displayPaceFlushes),
        static_cast<unsigned long long>(s.pressureFlushes),
        static_cast<unsigned long long>(s.strokeEndFlushes),
        static_cast<unsigned long long>(s.lruDirtyEvictions),
        static_cast<unsigned long long>(s.lruBatchEvictions),
        static_cast<unsigned long long>(s.b1ReadFlushes),
        static_cast<unsigned long long>(s.b2UndoFlushes),
        static_cast<unsigned long long>(s.b3EvictFlushes),
        static_cast<unsigned long long>(s.b3BgCompressFlushes),
        static_cast<unsigned long long>(s.b3LifecycleEvicts),
        static_cast<unsigned long long>(s.b4CowFlushes),
        static_cast<unsigned long long>(s.b4ForeignWriteInvalidates),
        static_cast<unsigned long long>(s.b4SerializeFlushes),
        static_cast<unsigned long long>(s.midDabFallbackFlushes),
        static_cast<unsigned long long>(s.tipCacheHits),
        static_cast<unsigned long long>(s.tipCacheMissWatchOverflow),
        static_cast<unsigned long long>(s.tipCacheMissOversize),
        static_cast<unsigned long long>(s.tipCacheLruEvictions),
        static_cast<unsigned long long>(s.tipCacheBudgetEvictions),
        static_cast<unsigned long long>(s.paperFastReuses),
        static_cast<unsigned long long>(s.paperFullCompares),
        static_cast<unsigned long long>(s.strokeDirHits),
        static_cast<unsigned long long>(s.strokeDirMisses),
        static_cast<unsigned long long>(s.strokeDirRetries),
        static_cast<unsigned long long>(s.strokeDirB1Repins),
        static_cast<unsigned long long>(s.asyncDabsQueued),
        static_cast<unsigned long long>(s.renderDabSerialized),
        s.dab2DHooksInstalled ? "true" : "false",
        static_cast<unsigned long long>(s.dabs2DSubmitted),
        static_cast<unsigned long long>(s.dabs2DQuadSubmitted),
        static_cast<unsigned long long>(s.dab2DMergedDispatches),
        static_cast<unsigned long long>(s.dab2DPerTileDispatches),
        static_cast<unsigned long long>(s.dab2DMipDispatches),
        static_cast<unsigned long long>(s.tipMipBuilds),
        static_cast<unsigned long long>(s.paperMipBuilds),
        static_cast<unsigned long long>(s.dab2DRefusedTileLimit),
        static_cast<unsigned long long>(s.dab2DRefusedWetMix),
        static_cast<unsigned long long>(s.wetM3Dabs),
        static_cast<unsigned long long>(s.wetM3PerceptualDabs),
        static_cast<unsigned long long>(s.wetM3Init16Tiles),
        static_cast<unsigned long long>(s.wetM3SamplerBytesRead),
        static_cast<unsigned long long>(s.wetM2Dabs),
        static_cast<unsigned long long>(s.wetM2PerceptualDabs),
        static_cast<unsigned long long>(s.wetM2UnderlayUploads),
        static_cast<unsigned long long>(s.wetM2UnderlayHits),
        static_cast<unsigned long long>(s.wetM2AsyncUnderlayMisses),
        static_cast<unsigned long long>(s.wetM2SamplerBytesRead),
        static_cast<unsigned long long>(s.wetM1Dabs),
        static_cast<unsigned long long>(s.wetM1PerceptualDabs),
        static_cast<unsigned long long>(s.wetSamplerCadenceSkips),
        s.calibrationCompleted ? "true" : "false",
        s.calibratedReadbackMBps,
        s.calibratedFillMPixPerSec,
        s.calibratedPingPongThreshold,
        s.calibratedMicroCoalesceUs,
        s.displayRefreshHz,
        s.compositePaceMs,
        static_cast<unsigned long long>(s.sparseTilesCulled),
        static_cast<unsigned long long>(s.sparseDabsShrunk),
        static_cast<unsigned long long>(s.multiDabBatches),
        static_cast<unsigned long long>(s.multiDabDabsCoalesced),
        static_cast<unsigned long long>(s.multiDabCrossTipBatches),
        s.compositePacerHooked ? "true" : "false",
        static_cast<unsigned long long>(s.strokeCompositesDeferred),
        static_cast<unsigned long long>(s.strokeCompositesFlushed),
        s.parallelSplitHooked ? "true" : "false",
        static_cast<unsigned long long>(s.parallelSplitsSuppressed),
        s.gpuCompositeHooked ? "true" : "false",
        s.wet16CompositeHooked ? "true" : "false",
        s.gpuCompositeReady ? "true" : "false",
        s.gpuDestResident ? "true" : "false",
        static_cast<unsigned long long>(s.gpuStrokeComposites),
        static_cast<unsigned long long>(s.gpuStrokeCompositeTiles),
        static_cast<unsigned long long>(s.gpuStrokeCompositeFallbacks),
        static_cast<unsigned long long>(s.gpuStrokeCompositeBaseHits),
        static_cast<unsigned long long>(s.gpuStrokeCompositeBaseUploads),
        static_cast<unsigned long long>(s.gpuStrokeCompositeDestDeferred),
        static_cast<unsigned long long>(s.gpuStrokeCompositeDestFlushes),
        static_cast<unsigned long long>(s.gpuStrokeCompositeColorStrokes),
        static_cast<unsigned long long>(s.gpuDualBrushComposites),
        s.gpuCompositeLastRejectMask,
        s.compositeDiagFlags,
        s.gpuBlurGenHooked ? "true" : "false",
        s.gpuBlurGenReady ? "true" : "false",
        static_cast<unsigned long long>(s.gpuBlurGenCarries),
        static_cast<unsigned long long>(s.gpuBlurGenSpatial),
        static_cast<unsigned long long>(s.gpuBlurGenFallbacks),
        static_cast<unsigned long long>(s.gpuBlurGenHostSyncs),
        s.gpuBlurGenLastRejectMask,
        s.ribbonBrushHooked ? "true" : "false",
        static_cast<unsigned long long>(s.ribbonDabsSerialized),
        s.circleHooksInstalled ? "true" : "false",
        static_cast<unsigned long long>(s.circleWetM2Dabs),
        s.naturalMediaMode,
        static_cast<unsigned long long>(s.alphaOnlyDabs),
        static_cast<unsigned long long>(s.rgbaTipDabs),
        static_cast<unsigned long long>(s.nonHqDabs),
        static_cast<unsigned long long>(s.maskedDabs),
        static_cast<unsigned long long>(s.flatTipDabs));
    for (uint32_t i = 0; i < s.b1CallerCount && i < Status::kMaxB1Callers; ++i) {
        std::fprintf(f, "%s{\"rva\":\"0x%x\",\"flushes\":%llu,\"tiles\":%llu}",
            i ? "," : "", s.b1Callers[i].rva,
            static_cast<unsigned long long>(s.b1Callers[i].flushes),
            static_cast<unsigned long long>(s.b1Callers[i].tiles));
    }
    std::fprintf(f, "]},");
}

// -----------------------------------------------------------------------------
// Offline Test API (reuses the exact production worker, barriers, and pin table).
// -----------------------------------------------------------------------------
namespace TestApi {

bool InstallMockForTests(const MockHostOps& ops) noexcept {
    auto& e = Engine();
    std::lock_guard<std::mutex> hl(e.hostMutex_);
    const bool wantAuto = (ops.maxSlots == 0);
    const bool needRecreate = e.workerStarted_ &&
                              (wantAuto != e.mockUseAutoBudget_ ||
                               (!wantAuto && ops.maxSlots != e.poolMaxSlots_));
    e.mockMode_ = true;
    e.mockUseAutoBudget_ = wantAuto;
    e.hostBase_ = 0;
    e.poolMaxSlots_ = ops.maxSlots;
    LARGE_INTEGER freq{};
    QueryPerformanceFrequency(&freq);
    e.qpcFreq_ = freq.QuadPart > 0 ? freq.QuadPart : 1;
    e.displayPaceTicks_ = (std::max<int64_t>)(1, e.qpcFreq_ * int64_t(ops.displayPaceMs) / 1000);
    const uint32_t compMs = ops.compositePaceMs ? ops.compositePaceMs : 14u;
    e.compositePaceExplicit_.store(ops.compositePaceMs != 0u, std::memory_order_release);
    e.compositePaceMs_.store(compMs, std::memory_order_release);
    e.compositePaceTicks_.store((std::max<int64_t>)(1, e.qpcFreq_ * int64_t(compMs) / 1000), std::memory_order_release);
    e.calls_.origStrokeCompositeDirtyRect = ops.strokeCompositeDirtyRect;
    e.compositePacerHooked_.store(ops.strokeCompositeDirtyRect != nullptr, std::memory_order_release);
    e.calls_.origShouldUse2ThreadSplit = ops.shouldUse2ThreadSplit;
    e.parallelSplitHooked_.store(ops.shouldUse2ThreadSplit != nullptr, std::memory_order_release);
    e.parallelSplitSuppressEnabled_.store(true, std::memory_order_release);
    e.calls_.origPinForRead = ops.pinForRead;
    e.calls_.origUnpin = ops.unpin;
    e.calls_.readerApi.construct = ops.readerConstruct;
    e.calls_.readerApi.begin = ops.readerBegin;
    e.calls_.readerApi.seek = ops.readerSeek;
    e.calls_.readerApi.destroy = ops.readerDestroy;
    e.faulted_.store(false, std::memory_order_release);
    e.faultCode_.store(0, std::memory_order_release);
    e.firstDabVerified_.store(false, std::memory_order_release);
    e.firstWetLinearVerified_.store(false, std::memory_order_release);
    e.firstWetPerceptualVerified_.store(false, std::memory_order_release);
    e.firstWetM2LinearVerified_.store(false, std::memory_order_release);
    e.firstWetM2PerceptualVerified_.store(false, std::memory_order_release);
    e.firstWetM1LinearVerified_.store(false, std::memory_order_release);
    e.firstWetM1PerceptualVerified_.store(false, std::memory_order_release);
    if (!e.workerStarted_) {
        e.StartWorkerAndWarmupLocked();
    } else if (needRecreate || !e.ready_.load(std::memory_order_acquire)) {
        e.ResetGpuTipMirror();
        e.ResetGpuPaperMirror();
        WorkerRequest req{};
        req.op = WorkerOp::Warmup;
        req.recreateDevice = needRecreate;
        if (e.ExecOnWorkerLocked(req)) {
            e.ApplyDetectedBudgetLocked(req.budgetAfter);
            e.ApplyCalibrationLocked(req.calibrationAfter);
            e.ready_.store(true, std::memory_order_release);
        }
    }
    e.installed_.store(true, std::memory_order_release);
    return true;
}

void WaitForReadyForTests(uint32_t timeoutMs) noexcept {
    auto& e = Engine();
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    while (!e.ready_.load(std::memory_order_acquire) &&
           !e.faulted_.load(std::memory_order_acquire) &&
           GetTickCount64() < deadline) {
        Sleep(5);
    }
}

void ResetForTests() noexcept {
    auto& e = Engine();
    std::lock_guard<std::mutex> hl(e.hostMutex_);
    if (e.workerStarted_ && e.ready_.load(std::memory_order_acquire)) {
        WorkerRequest req{};
        req.op = WorkerOp::FlushAllAndEvict;
        req.clearTexIds = true;
        e.ExecOnWorkerLocked(req);
    }
    e.UnpinAllRemainingLocked();
    e.ResetDabState();
    e.dabStageOwnerTid_.store(0u, std::memory_order_release);
    e.InvalidateTipCache();
    for (auto& slot : e.hostTipCache_) {
        slot.image = nullptr;
        slot.w = 0;
        slot.h = 0;
        slot.format = 0;
        slot.hash = 0;
        slot.lastUse = 0;
        slot.sparse = {};
        slot.blocks.clear();
        slot.spans.clear();
        slot.pixels.clear();
    }
    e.hostTipClock_ = 0;
    for (auto& sl : e.flatTipCache_) sl = {};
    e.flatTipClock_ = 0;
    e.ResetGpuTipMirror();
    e.ResetGpuPaperMirror();
    for (auto& sl : e.paperCache_) sl = {};
    e.paperCacheClock_ = 0;
    e.dabPaperPixelsHash_ = 0;
    e.paperMutateEpoch_.store(1, std::memory_order_release);
    {
        std::lock_guard<std::mutex> sl(e.statsMutex_);
        e.b1CallerCount_ = 0;
        e.b1Callers_ = {};
    }
    e.sparseTilesCulled_.store(0);
    e.sparseDabsShrunk_.store(0);
    e.lastFlushQpc_ = 0;
    e.lastFlushQpcAtomic_.store(0, std::memory_order_release);
    e.faulted_.store(false, std::memory_order_release);
    e.faultCode_.store(0, std::memory_order_release);
    e.firstDabVerified_.store(false, std::memory_order_release);
    e.firstWetLinearVerified_.store(false, std::memory_order_release);
    e.firstWetPerceptualVerified_.store(false, std::memory_order_release);
    e.firstWetM2LinearVerified_.store(false, std::memory_order_release);
    e.firstWetM2PerceptualVerified_.store(false, std::memory_order_release);
    e.firstWetM1LinearVerified_.store(false, std::memory_order_release);
    e.firstWetM1PerceptualVerified_.store(false, std::memory_order_release);
    e.dabsSubmitted_.store(0);
    e.rowsAccepted_.store(0);
    e.rowsRefused_.store(0);
    e.pixelsAccepted_.store(0);
    e.displayPaceFlushes_.store(0);
    e.strokeEndFlushes_.store(0);
    e.b1ReadFlushes_.store(0);
    e.b2UndoFlushes_.store(0);
    e.b3EvictFlushes_.store(0);
    e.b3BgCompressFlushes_.store(0);
    e.b3LifecycleEvicts_.store(0);
    e.b4CowFlushes_.store(0);
    e.b4ForeignWriteInvalidates_.store(0);
    e.b4SerializeFlushes_.store(0);
    e.midDabFallbackFlushes_.store(0);
    e.tipCacheHits_.store(0);
    e.asyncDabsQueued_.store(0);
    e.renderDabSerialized_.store(0);
    e.dabs2DSubmitted_.store(0);
    e.dabs2DQuadSubmitted_.store(0);
    e.alphaOnlyDabs_.store(0);
    e.rgbaTipDabs_.store(0);
    e.nonHqDabs_.store(0);
    e.maskedDabs_.store(0);
    e.flatTipDabs_.store(0);
    e.tipCacheMissWatchOverflow_.store(0);
    e.tipCacheMissOversize_.store(0);
    e.paperFastReuses_.store(0);
    e.paperFullCompares_.store(0);
    e.dab2DRefusedTileLimit_.store(0);
    e.dab2DRefusedWetMix_.store(0);
    e.pressureFlushes_.store(0);
    e.tipSamplingMode_.store(0u, std::memory_order_release);
    e.mipmapExplicit_.store(false, std::memory_order_release);
    e.naturalMediaMode_.store(0u, std::memory_order_release);
    e.naturalMediaExplicit_.store(false, std::memory_order_release);
    e.strokeTileDir_.clear();
    e.strokeDirCachedEpoch_ = 0;
    e.strokeDirAlphaImg_ = nullptr;
    e.strokeDirColorImg_ = nullptr;
    e.strokeDirAlphaTrBegin_ = 0;
    e.strokeDirColorTrBegin_ = 0;
    e.strokeDirTileW_ = 0;
    e.strokeDirTileH_ = 0;
    e.InvalidateStrokeTileDirEpoch();
    e.strokeDirHits_.store(0);
    e.strokeDirMisses_.store(0);
    e.strokeDirRetries_.store(0);
    e.strokeDirB1Repins_.store(0);
    e.strokeWetTileDir_.clear();
    e.strokeWetDirCachedEpoch_ = 0;
    e.strokeWetDirImg_ = nullptr;
    e.strokeWetDirMaskImg_ = nullptr;
    e.strokeWetDirTrBegin_ = 0;
    e.strokeWetDirMaskTrBegin_ = 0;
    e.strokeWetDirTileW_ = 0;
    e.strokeWetDirTileH_ = 0;
    e.wetM3Dabs_.store(0);
    e.wetM3PerceptualDabs_.store(0);
    e.wetM3Init16Tiles_.store(0);
    e.strokeWetM2TileDir_.clear();
    e.strokeWetM2DirCachedEpoch_ = 0;
    e.strokeWetM2DirAlphaImg_ = nullptr;
    e.strokeWetM2DirColorImg_ = nullptr;
    e.strokeWetM2DirUnderlayImg_ = nullptr;
    e.strokeWetM2DirAlphaTrBegin_ = 0;
    e.strokeWetM2DirColorTrBegin_ = 0;
    e.strokeWetM2DirUnderlayTrBegin_ = 0;
    e.strokeWetM2DirTileW_ = 0;
    e.strokeWetM2DirTileH_ = 0;
    e.wetM2Dabs_.store(0);
    e.wetM2PerceptualDabs_.store(0);
    e.wetM1Dabs_.store(0);
    e.wetM1PerceptualDabs_.store(0);
    e.circleWetM2Dabs_.store(0, std::memory_order_relaxed);
    e.colorMix_.ResetTelemetry();
    BrushLabColorMix::SetTestOverride(false);
    {
        std::lock_guard<std::mutex> cl(e.compositeMutex_);
        e.burstCompositeActive_ = false;
        e.activeCompositeEngine_ = nullptr;
        e.strokeCompositeCount_ = 0;
        e.lastCompositeQpc_ = 0;
        e.lastCompositeCallQpc_ = 0;
        e.rapidCompositeStreak_ = 0;
        e.hasPendingComposite_ = false;
        e.hasPendingCompositeAtomic_.store(false, std::memory_order_release);
        e.pendingCompositeEngine_ = nullptr;
        e.pendingCompositeThread_ = 0;
        std::memset(e.pendingCompositeRect_, 0, sizeof(e.pendingCompositeRect_));
        e.deferredCompositeCount_ = 0;
    }
    e.strokeCompositesDeferred_.store(0);
    e.strokeCompositesFlushed_.store(0);
    e.compositeLastRejectMask_.store(0, std::memory_order_relaxed);
    e.parallelSplitsSuppressed_.store(0);
    e.suppressedSplitSettings_.store(0, std::memory_order_release);
    e.strokeStartDabsSubmitted_.store(0, std::memory_order_relaxed);
    e.strokeRenderDabCalls_.store(0, std::memory_order_relaxed);
    for (auto& slot : e.cpuOnlySettingsRing_) slot.store(0, std::memory_order_release);
    e.cpuOnlySettingsWrite_.store(0, std::memory_order_relaxed);
    e.gpuStrokeComposites_.store(0, std::memory_order_relaxed);
    e.gpuStrokeCompositeTiles_.store(0, std::memory_order_relaxed);
    e.gpuStrokeCompositeFallbacks_.store(0, std::memory_order_relaxed);
    e.gpuStrokeCompositeColorStrokes_.store(0, std::memory_order_relaxed);
    e.gpuCompositeLastRejectMask_.store(0u, std::memory_order_relaxed);
    e.compositeDiagFlags_.store(0u, std::memory_order_relaxed);
    e.gpuBlurGenCarries_.store(0, std::memory_order_relaxed);
    e.gpuBlurGenSpatial_.store(0, std::memory_order_relaxed);
    e.gpuBlurGenFallbacks_.store(0, std::memory_order_relaxed);
    e.gpuBlurGenHostSyncs_.store(0, std::memory_order_relaxed);
    e.gpuBlurGenLastRejectMask_.store(0u, std::memory_order_relaxed);
    e.gpuBlurGenLastDim_.store(0u, std::memory_order_relaxed);
    e.gpuBlurGenLastW_.store(0u, std::memory_order_relaxed);
    e.gpuBlurGenLastH_.store(0u, std::memory_order_relaxed);
    e.gpuBlurGenLastRadius_.store(0u, std::memory_order_relaxed);
    e.gpuBlurGenLastMode_.store(0u, std::memory_order_relaxed);
    e.gpuBlurGenLastStretch_.store(0u, std::memory_order_relaxed);
    e.ribbonDabsSerialized_.store(0, std::memory_order_relaxed);
    e.m1CarryGpuValid_ = false;
    e.m1CarryGpuValidFast_.store(false, std::memory_order_release);
    e.m1CarryDirtyHost_ = false;
    e.m1CarryBlurObj_ = nullptr;
    e.m1CarryDim_ = 0;
    e.vramStrokeAlphaTiles_.clear();
    e.vramWetStrokeTiles_.clear();
    e.hostUnderlayMirroredKeys_.clear();
    e.wetSamplerCadenceSkips_.store(0, std::memory_order_relaxed);
    e.nativeWetCadenceTestOverride_.store(false, std::memory_order_release);
    e.nativeM3Cadence_.Reset();
    e.nativeM2Cadence_.Reset();
    e.activeVramCtx_.store(0u, std::memory_order_release);
    e.lastRefusedWetCtx_.store(nullptr, std::memory_order_release);
    e.companionGpuActiveNotified_.store(false, std::memory_order_release);
    e.ResetColorMixStrokeState();
}

void InjectFaultForTests() noexcept {
    Engine().TripFault(999u);
}

void BarrierPinForRead(void* bh) noexcept { Engine().HandleB1PinForRead(bh); }
void BarrierPinForWrite(void* bh) noexcept { Engine().HandleB4PinForWrite(bh); }
void BarrierTileRecordCopyFrom(void* dstTr, void* srcTr) noexcept { Engine().HandleB2CopyOrMove(dstTr, srcTr); }
void BarrierTileRecordMoveFrom(void* dstTr, void* srcTr) noexcept { Engine().HandleB2CopyOrMove(dstTr, srcTr); }
void BarrierBlockCompress(void* bh) noexcept { Engine().HandleB3CompressOrEvict(bh); }
void BarrierBlockEvictRaw(void* bh) noexcept { Engine().HandleB3CompressOrEvict(bh); }
void BarrierBlockBgCompress() noexcept { Engine().HandleB3BgCompress(); }
void BarrierTileRecordLifecycle(void* tr, bool preserveData) noexcept { Engine().HandleB3TileRecordLifecycle(tr, preserveData); }
void BarrierBlockSerialize(void* bh) noexcept { Engine().HandleB4Serialize(bh); }
void BarrierStrokeEnd() noexcept { Engine().HandleStrokeEnd(); }

bool ShouldSerializeRenderDabForTests(void* ctx, uint32_t dabType, uint32_t flag2a0) noexcept {
    return Engine().ShouldSerializeRenderDab(ctx, dabType, flag2a0);
}

void RunSerializedRenderDabForTests(void* ctx, uint32_t dabType, uint32_t flag2a0, void (*fn)(void*), void* arg) noexcept {
    if (!fn) return;
    auto& e = Engine();
    e.strokeRenderDabCalls_.fetch_add(1, std::memory_order_relaxed);
    if (e.ShouldSerializeRenderDab(ctx, dabType, flag2a0)) {
        std::unique_lock<std::recursive_mutex> lk(e.renderDabMutex_, std::try_to_lock);
        if (!lk.owns_lock()) {
            e.renderDabSerialized_.fetch_add(1, std::memory_order_relaxed);
            for (int spin = 0; spin < 64 && !lk.owns_lock(); ++spin) {
                _mm_pause();
                if (lk.try_lock()) break;
            }
            if (!lk.owns_lock()) {
                lk.lock();
            }
        }
        fn(arg);
        return;
    }
    fn(arg);
}

bool TryAxis2DForTests(void* ctx, double scaleX, double scaleY, int32_t tipW, int32_t tipH) noexcept {
    return Engine().TryAxis2DImpl(ctx, scaleX, scaleY, tipW, tipH, 0);
}

bool TryQuad2DForTests(void* ctx, const void* points, int32_t mode) noexcept {
    return Engine().TryQuad2DImpl(ctx, points, mode, 0);
}

void CallStrokeCompositeForTests(void* self, int32_t rect[4], bool isStrokeEndCaller) noexcept {
    HandleStrokeCompositeDirtyRectImpl(self, rect, 0, isStrokeEndCaller);
}

void CallStrokeFlushFinishForTests(void* self, int32_t rect[4], int32_t) noexcept {
    const bool prevFinish = gInStrokeFlushFinish;
    gInStrokeFlushFinish = true;
    Engine().FlushStagedDabRowsBeforeStrokeEnd();
    FlushPendingBeforeStrokeEnd(self, rect);
    Engine().HandleStrokeEnd();
    gInStrokeFlushFinish = prevFinish;
}

int32_t CallShouldUse2ThreadSplitForTests(void* brushSettings, double brushSize, int32_t flag) noexcept {
    return HandleShouldUse2ThreadSplitImpl(brushSettings, brushSize, flag);
}

uintptr_t ResolveShouldUse2ThreadSplitRvaForTests(uintptr_t base, uintptr_t sffRva, uintptr_t textBegin, uintptr_t textEnd) noexcept {
    return ResolveShouldUse2ThreadSplitRva(base, sffRva, textBegin, textEnd);
}

StrokeToLayerResolvedInfo ResolveStrokeToLayerInfoForTests(uintptr_t base, uintptr_t sffRva, uintptr_t textBegin, uintptr_t textEnd) noexcept {
    const uintptr_t cdr = ResolveCompositeDirtyRectRva(base, sffRva, textBegin, textEnd);
    if (!cdr) return {};
    return ResolveStrokeToLayerInfo(base, cdr, textBegin, textEnd);
}

bool CallGpuStrokeToLayerForTests(
    void* strokeAlphaImage, int32_t tileL, int32_t tileT, uint32_t tileW, uint32_t tileH,
    int32_t subX0, int32_t subY0, uint32_t subW, uint32_t subH,
    uint32_t blendMode, uint32_t opacity, uint32_t alphaWriteEnabled,
    uint32_t constR, uint32_t constG, uint32_t constB,
    bool hasBase, void* baseImage, uint8_t* baseAlpha, int32_t baseAlphaPitch,
    uint8_t* baseColor, int32_t baseColorPitch, uintptr_t basePagedBlock,
    uint8_t* destAlpha, int32_t destAlphaPitch, uint8_t* destColor, int32_t destColorPitch,
    uintptr_t destPagedBlock, const uint8_t* maskSubBytes,
    bool deferDestReadback, void* destBlockHandle,
    bool usePerPixelStrokeColor,
    bool dualActive, uint32_t dualBlendMode, void* dualAlphaImage) noexcept {
    auto& e = Engine();
    if (!e.ready_.load(std::memory_order_acquire) || !e.gpuCompositeReady_.load(std::memory_order_acquire)) {
        return false;
    }
    std::lock_guard<std::mutex> hl(e.hostMutex_);
    auto findKey = [&](void* alphaImg) -> BrushLabVram::TileKey {
        if (!alphaImg) return {};
        auto it = e.vramStrokeAlphaTiles_.find(reinterpret_cast<uintptr_t>(alphaImg));
        if (it != e.vramStrokeAlphaTiles_.end()) {
            for (const auto& tracked : it->second) {
                if (tracked.key.tileL == tileL && tracked.key.tileT == tileT &&
                    tracked.key.width == tileW && tracked.key.height == tileH) {
                    return tracked.key;
                }
            }
        }
        return {reinterpret_cast<uintptr_t>(alphaImg), 0u, tileL, tileT, tileW, tileH};
    };

    BrushLabVram::StrokeCompositeTileInput in{};
    if (strokeAlphaImage) {
        in.strokeKey = findKey(strokeAlphaImage);
        in.subX0 = subX0;
        in.subY0 = subY0;
    }
    if (dualActive && dualAlphaImage) {
        in.hasDualStroke = true;
        in.dualStrokeKey = findKey(dualAlphaImage);
        in.dualSubX0 = subX0;
        in.dualSubY0 = subY0;
    }
    in.subW = subW;
    in.subH = subH;
    in.hasBase = hasBase;
    if (hasBase) {
        in.baseKey = {reinterpret_cast<uintptr_t>(baseImage), tileL, tileT, tileW, tileH};
        in.baseHost.alphaData = baseAlpha;
        in.baseHost.alphaPitch = baseAlphaPitch;
        in.baseHost.colorData = baseColor;
        in.baseHost.colorPitch = baseColorPitch;
        in.baseHost.colorStep = 4;
        in.baseHost.pagedBlock = basePagedBlock;
        in.baseHost.gen = 1u;
        in.baseSubX0 = subX0;
        in.baseSubY0 = subY0;
    }
    in.destAlphaData = destAlpha + size_t(subY0) * size_t(destAlphaPitch) + size_t(subX0);
    in.destAlphaPitch = destAlphaPitch;
    in.destColorData = destColor + size_t(subY0) * size_t(destColorPitch) + size_t(subX0) * 4u;
    in.destColorPitch = destColorPitch;
    in.destPagedBlock = destPagedBlock;
    in.destTileAlphaBase = destAlpha;
    in.destTileColorBase = destColor;
    in.destTileW = tileW;
    in.destTileH = tileH;
    in.destSubX0 = subX0;
    in.destSubY0 = subY0;

    std::vector<uint8_t> maskVec;
    if (maskSubBytes) {
        in.hasMask = true;
        in.maskOffsetBytes = 0u;
        maskVec.assign(maskSubBytes, maskSubBytes + size_t(subW) * size_t(subH));
    }

    bool tempPinned = false;
    if (deferDestReadback && destPagedBlock && destBlockHandle &&
        e.destPinnedBlocks_.find(destPagedBlock) == e.destPinnedBlocks_.end()) {
        if (e.CallPinForReadInternal(destBlockHandle)) {
            tempPinned = true;
        }
    }

    std::vector<BrushLabVram::StrokeCompositeTileInput> inputs{in};
    WorkerRequest req{};
    req.op = WorkerOp::CompositeStrokeToLayer;
    req.compositeParams = {blendMode, opacity, alphaWriteEnabled, constR, constG, constB,
                           usePerPixelStrokeColor ? 1u : 0u,
                           dualActive ? 1u : 0u,
                           dualActive ? dualBlendMode : 0u};
    req.compositeTiles = &inputs;
    req.compositeMaskBytes = &maskVec;
    req.deferDestReadback = deferDestReadback;
    if (e.ExecOnWorkerLocked(req) && req.compositeAccepted) {
        if (req.destDeferred && destPagedBlock) {
            if (tempPinned) {
                e.destPinnedBlocks_.insert(destPagedBlock);
                e.UpdatePinnedCountLocked();
                tempPinned = false;
            } else if (!destBlockHandle) {
                e.destPinnedBlocks_.insert(destPagedBlock);
                e.UpdatePinnedCountLocked();
            }
        }
        if (tempPinned) e.CallUnpinInternal(destPagedBlock);
        e.gpuStrokeComposites_.fetch_add(1, std::memory_order_relaxed);
        e.gpuStrokeCompositeTiles_.fetch_add(1, std::memory_order_relaxed);
        return true;
    }
    if (tempPinned) e.CallUnpinInternal(destPagedBlock);
    return false;
}

bool TestIsExtraCompositeEffectActiveForTests(const void* ep, bool isUdm, uint32_t* outDiag) noexcept {
    return IsExtraCompositeEffectActive(ep, isUdm, outDiag);
}

bool CallHandleStrokeToLayerFullForTests(
    void* comp, const int32_t rect[4],
    void (*accessorMoveTo)(void* reader, int32_t x, int32_t y),
    uint32_t flagOff, uint32_t colorROff) noexcept {
    auto& e = Engine();
    const auto prevMove = e.calls_.accessorMoveTo;
    const uint32_t prevFlag = e.stlFlagOff_;
    const uint32_t prevColor = e.stlColorROff_;
    e.calls_.accessorMoveTo = accessorMoveTo;
    e.stlFlagOff_ = flagOff;
    e.stlColorROff_ = colorROff;
    const bool ok = HandleStrokeToLayerGpuImpl(comp, rect);
    e.calls_.accessorMoveTo = prevMove;
    e.stlFlagOff_ = prevFlag;
    e.stlColorROff_ = prevColor;
    return ok;
}

bool CallHandleWet16StrokeToLayerFullForTests(
    void* comp, const int32_t rect[4],
    void (*accessorMoveTo)(void* reader, int32_t x, int32_t y),
    uint32_t flagOff) noexcept {
    auto& e = Engine();
    const auto prevMove = e.calls_.accessorMoveTo;
    const uint32_t prevFlag = e.stlFlagOff_;
    e.calls_.accessorMoveTo = accessorMoveTo;
    e.stlFlagOff_ = flagOff;
    const bool ok = HandleStrokeToLayerGpuImpl(comp, rect, /*isWet16Direct=*/true);
    e.calls_.accessorMoveTo = prevMove;
    e.stlFlagOff_ = prevFlag;
    return ok;
}

void SetNativeWetCadenceForTests(bool enable) noexcept {
    auto& e = Engine();
    std::lock_guard<std::mutex> hl(e.hostMutex_);
    e.nativeWetCadenceTestOverride_.store(enable, std::memory_order_release);
    e.nativeM3Cadence_.Reset();
    e.nativeM2Cadence_.Reset();
}

Phase15ResolvedInfo ResolvePhase15InfoForTests(
    uintptr_t base, uintptr_t renderDabRva, uintptr_t hookQuadRva,
    uint32_t m1CtxOff, uintptr_t textBegin, uintptr_t textEnd) noexcept {
    return ResolvePhase15Info(base, renderDabRva, hookQuadRva, m1CtxOff, textBegin, textEnd);
}

bool CallGpuBlurGenForTests(void* ctx, const int32_t dabRect[4], int32_t blurRadius) noexcept {
    return HandleBlurGenGpuImpl(ctx, dabRect, blurRadius);
}

bool SyncGpuCarryToHostForTests(void* blurObj) noexcept {
    auto& e = Engine();
    std::lock_guard<std::mutex> hl(e.hostMutex_);
    return e.SyncGpuCarryToHostLocked(blurObj);
}

CircleRasterizerResolvedInfo ResolveCircleRasterizerInfoForTests(
    uintptr_t base, uintptr_t renderDabRva, uintptr_t textBegin, uintptr_t textEnd) noexcept {
    return ResolveCircleRasterizerInfo(base, renderDabRva, textBegin, textEnd);
}

void SetColorMixTestOverrideForTests(
    bool enable, const void* stV2, const void* extV3,
    float mixSoftness, bool applyMicroGlaze, double initSpacingD) noexcept {
    ColorMixMath::ColorMixBrushStateV2 st{};
    ColorMixMath::ColorMixBrushStateExtV3 ext{};
    if (stV2) std::memcpy(&st, stV2, sizeof(st));
    if (extV3) std::memcpy(&ext, extV3, sizeof(ext));
    BrushLabColorMix::SetTestOverride(enable, st, ext, mixSoftness, applyMicroGlaze, initSpacingD);
}

bool TryCircleWetM2ForTests(
    void* ctx, const int32_t dabRect[4],
    double rx, double ry, double sinA, double cosA, double aaWidth) noexcept {
    return Engine().TryCircleWetM2Impl(ctx, dabRect, rx, ry, sinA, cosA, aaWidth);
}

bool IsCompanionGpuActiveNotifiedForTests() noexcept {
    return Engine().companionGpuActiveNotified_.load(std::memory_order_acquire);
}

void SetCompanionGpuActiveNotifiedForTests(bool active) noexcept {
    Engine().SetCompanionGpuActiveNotified(active);
}

bool ShouldPostApplyCpuNormTransForTests(bool needCpuNormTrans) noexcept {
    return Engine().ShouldPostApplyCpuNormTrans(needCpuNormTrans);
}

} // namespace TestApi

} // namespace BrushLabVramHost
