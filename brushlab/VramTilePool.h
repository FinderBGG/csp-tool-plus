#pragma once
// Phase 2.2 VRAM-Resident Tile Pool (CPU-side metadata, LRU, dirty-rect & barrier directory).
// Independent of CSP native APIs: GPU worker threads never call host functions.
// Designed for direct reuse by both Tier 1 offline benchmarks and Phase 2.3 host barriers.

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <functional>
#include <unordered_map>
#include <vector>
#if defined(_M_X64) || defined(__x86_64__)
#include <emmintrin.h>
#endif

#include "OwnedBridgeAbi.h"

namespace BrushLabVram {

using Pixel = BrushGpuCompute::Pixel;

// Unique identity of one paired (alpha + color) CSP canvas tile.
struct TileKey {
    uintptr_t alphaImage = 0;
    uintptr_t colorImage = 0;
    int32_t tileL = 0;
    int32_t tileT = 0;
    uint32_t width = 0;
    uint32_t height = 0;

    bool operator==(const TileKey& o) const noexcept {
        return alphaImage == o.alphaImage && colorImage == o.colorImage &&
               tileL == o.tileL && tileT == o.tileT &&
               width == o.width && height == o.height;
    }
};

struct TileKeyHash {
    size_t operator()(const TileKey& k) const noexcept {
        uint64_t h = uint64_t(k.alphaImage) * 0x9e3779b97f4a7c15ULL;
        h ^= uint64_t(k.colorImage) * 0xbf58476d1ce4e5b9ULL;
        h ^= (uint64_t(uint32_t(k.tileL)) << 32) | uint64_t(uint32_t(k.tileT));
        h ^= (uint64_t(k.width) << 16) ^ uint64_t(k.height);
        h ^= h >> 30;
        h *= 0xbf58476d1ce4e5b9ULL;
        h ^= h >> 27;
        h *= 0x94d049bb133111ebULL;
        h ^= h >> 31;
        return static_cast<size_t>(h);
    }
};

// Host RAM tile plane view (matching CSP 5.1.5 BrushNativeBatch::Output).
// alphaData points to uint16_t rows with byte stride alphaPitch.
// colorData points to uint32_t rows (after plane offset) with byte stride colorPitch.
struct HostTileView {
    uint8_t* alphaData = nullptr;
    int32_t alphaPitch = 0;
    uint8_t* colorData = nullptr;
    int32_t colorPitch = 0;
    uintptr_t alphaBlock = 0; // PagedBlock* for O(1) B1/B2/B3/B4 barrier lookup
    uintptr_t colorBlock = 0; // PagedBlock* for O(1) B1/B2/B3/B4 barrier lookup
    uint32_t alphaGen = 0;
    uint32_t colorGen = 0;
};

struct DirtyRect {
    int32_t minX = 0;
    int32_t minY = 0;
    int32_t maxX = 0; // exclusive
    int32_t maxY = 0; // exclusive
    bool valid = false;

    void Reset() noexcept { minX = minY = maxX = maxY = 0; valid = false; }
    void Expand(int32_t x0, int32_t y0, int32_t x1, int32_t y1) noexcept {
        if (x1 <= x0 || y1 <= y0) return;
        if (!valid) {
            minX = x0; minY = y0; maxX = x1; maxY = y1; valid = true;
        } else {
            if (x0 < minX) minX = x0;
            if (y0 < minY) minY = y0;
            if (x1 > maxX) maxX = x1;
            if (y1 > maxY) maxY = y1;
        }
    }
};

struct TileSlot {
    uint32_t index = 0;
    bool occupied = false;
    bool dirty = false;
    bool uploadedFromBlank = false;
    TileKey key{};
    HostTileView host{};
    DirtyRect dirtyRect{};
    uint64_t lastUseTick = 0;
    uint64_t dirtySeq = 0; // monotonic dab/write sequence for Plan B ACK
};

struct PoolConfig {
    uint32_t maxTileWidth = 256;
    uint32_t maxTileHeight = 256;
    uint32_t maxSlots = 256;          // 256 * 256*256 * 8 B = 128 MB default (up to 1024 / 512 MB on >=6GB GPU)
    size_t maxVramBytes = 128ULL * 1024ULL * 1024ULL;
    bool autoDetectBudget = false;    // When true, VramDabDevice scales pool & budgets from DXGI DedicatedVideoMemory
};

struct PoolStats {
    uint64_t tileHits = 0;
    uint64_t tileMisses = 0;
    uint64_t blankFastInits = 0;
    uint64_t nonBlankUploads = 0;
    uint64_t uploadBytes = 0;
    uint64_t lruEvictions = 0;
    uint64_t lruBatchEvictions = 0;
    uint64_t dirtyEvictionFlushes = 0;
    uint64_t batchedFlushes = 0;
    uint64_t flushedTiles = 0;
    uint64_t readbackBytes = 0;
    uint64_t barrierReadFlushes = 0;
    uint64_t barrierUndoFlushes = 0;
    uint64_t barrierWriteInvalidates = 0;
    uint64_t abortedDiscards = 0;
};

// Pack CSP RAM tile (uint16 alpha + uint32 color) into contiguous Pixel buffer.
// Returns true if the entire tile alpha plane is zero (allows zero-upload GPU clear!).
inline bool PackHostTileToPixels(const HostTileView& host, uint32_t w, uint32_t h,
                                 std::vector<Pixel>& out) noexcept {
    if (!host.alphaData || !host.colorData || !w || !h) return false;
    // Fast all-zero alpha check first: blank canvas tiles skip upload completely!
    bool allZero = true;
    for (uint32_t y = 0; y < h && allZero; ++y) {
        const auto* aRow = reinterpret_cast<const uint16_t*>(host.alphaData + size_t(y) * size_t(host.alphaPitch));
        uint32_t x = 0;
        const auto* a64 = reinterpret_cast<const uint64_t*>(aRow);
        const uint32_t n64 = w / 4;
        for (; x < n64; ++x) {
            if (a64[x] != 0) { allZero = false; break; }
        }
        if (allZero) {
            for (uint32_t rem = n64 * 4; rem < w; ++rem) {
                if (aRow[rem] != 0) { allZero = false; break; }
            }
        }
    }
    if (allZero) {
        // Check if color high bytes are all zero too (preserve high byte invariant!)
        bool highBytesZero = true;
        for (uint32_t y = 0; y < h && highBytesZero; ++y) {
            const auto* cRow = reinterpret_cast<const uint32_t*>(host.colorData + size_t(y) * size_t(host.colorPitch));
            const auto* c64 = reinterpret_cast<const uint64_t*>(cRow);
            const uint32_t n64 = w / 2;
            for (uint32_t x = 0; x < n64; ++x) {
                if ((c64[x] & 0xff000000ff000000ULL) != 0ULL) { highBytesZero = false; break; }
            }
            if (highBytesZero && (w & 1u)) {
                if ((cRow[w - 1] & 0xff000000u) != 0u) highBytesZero = false;
            }
        }
        if (highBytesZero) return true;
    }

    out.resize(size_t(w) * size_t(h));
    for (uint32_t y = 0; y < h; ++y) {
        const auto* aRow = reinterpret_cast<const uint16_t*>(host.alphaData + size_t(y) * size_t(host.alphaPitch));
        const auto* cRow = reinterpret_cast<const uint32_t*>(host.colorData + size_t(y) * size_t(host.colorPitch));
        Pixel* dst = out.data() + size_t(y) * size_t(w);
        uint32_t x = 0;
#if defined(_M_X64) || defined(__x86_64__)
        const __m128i zero = _mm_setzero_si128();
        for (; x + 8u <= w; x += 8u) {
            const __m128i a8 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(aRow + x));
            const __m128i aLo = _mm_unpacklo_epi16(a8, zero);
            const __m128i aHi = _mm_unpackhi_epi16(a8, zero);
            const __m128i cLo = _mm_loadu_si128(reinterpret_cast<const __m128i*>(cRow + x));
            const __m128i cHi = _mm_loadu_si128(reinterpret_cast<const __m128i*>(cRow + x + 4u));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + x + 0u), _mm_unpacklo_epi32(aLo, cLo));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + x + 2u), _mm_unpackhi_epi32(aLo, cLo));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + x + 4u), _mm_unpacklo_epi32(aHi, cHi));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + x + 6u), _mm_unpackhi_epi32(aHi, cHi));
        }
#endif
        for (; x < w; ++x) {
            dst[x].alpha = aRow[x];
            dst[x].rgb = cRow[x];
        }
    }
    return false;
}

// Scatter-unpack dirty rect from contiguous VRAM readback Pixel slice into CSP RAM tile.
// bandSrc points to row bandY0 of the tile (allowing partial row-band GPU->CPU readbacks).
inline void UnpackRowBandToHostTile(const Pixel* bandSrc, int32_t bandY0, uint32_t w, uint32_t h,
                                    const DirtyRect& dirty, const HostTileView& host) noexcept {
    if (!bandSrc || !host.alphaData || !host.colorData || !w || !h) return;
    const int32_t x0 = dirty.valid ? (std::max)(0, dirty.minX) : 0;
    const int32_t y0 = dirty.valid ? (std::max)(0, dirty.minY) : 0;
    const int32_t x1 = dirty.valid ? (std::min)(int32_t(w), dirty.maxX) : int32_t(w);
    const int32_t y1 = dirty.valid ? (std::min)(int32_t(h), dirty.maxY) : int32_t(h);
    if (x1 <= x0 || y1 <= y0 || y0 < bandY0) return;

    for (int32_t y = y0; y < y1; ++y) {
        auto* aRow = reinterpret_cast<uint16_t*>(host.alphaData + size_t(y) * size_t(host.alphaPitch));
        auto* cRow = reinterpret_cast<uint32_t*>(host.colorData + size_t(y) * size_t(host.colorPitch));
        const Pixel* sRow = bandSrc + size_t(y - bandY0) * size_t(w);
        int32_t x = x0;
#if defined(_M_X64) || defined(__x86_64__)
        for (; x + 8 <= x1; x += 8) {
            const __m128i p0 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(sRow + x + 0));
            const __m128i p1 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(sRow + x + 2));
            const __m128i p2 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(sRow + x + 4));
            const __m128i p3 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(sRow + x + 6));
            const __m128 f0 = _mm_castsi128_ps(p0);
            const __m128 f1 = _mm_castsi128_ps(p1);
            const __m128 f2 = _mm_castsi128_ps(p2);
            const __m128 f3 = _mm_castsi128_ps(p3);
            const __m128i rgb01 = _mm_castps_si128(_mm_shuffle_ps(f0, f1, _MM_SHUFFLE(3, 1, 3, 1)));
            const __m128i rgb23 = _mm_castps_si128(_mm_shuffle_ps(f2, f3, _MM_SHUFFLE(3, 1, 3, 1)));
            const __m128i al01 = _mm_castps_si128(_mm_shuffle_ps(f0, f1, _MM_SHUFFLE(2, 0, 2, 0)));
            const __m128i al23 = _mm_castps_si128(_mm_shuffle_ps(f2, f3, _MM_SHUFFLE(2, 0, 2, 0)));
            // Sign-extend low 16 bits into int32 so _mm_packs_epi32 preserves all uint16 [0..65535] bit-exact!
            const __m128i sAl01 = _mm_srai_epi32(_mm_slli_epi32(al01, 16), 16);
            const __m128i sAl23 = _mm_srai_epi32(_mm_slli_epi32(al23, 16), 16);
            _mm_storeu_si128(reinterpret_cast<__m128i*>(cRow + x + 0), rgb01);
            _mm_storeu_si128(reinterpret_cast<__m128i*>(cRow + x + 4), rgb23);
            _mm_storeu_si128(reinterpret_cast<__m128i*>(aRow + x), _mm_packs_epi32(sAl01, sAl23));
        }
#endif
        for (; x < x1; ++x) {
            aRow[x] = static_cast<uint16_t>(sRow[x].alpha);
            cRow[x] = sRow[x].rgb;
        }
    }
}

inline void UnpackPixelsToHostTile(const Pixel* src, uint32_t w, uint32_t h,
                                   const DirtyRect& dirty, const HostTileView& host) noexcept {
    UnpackRowBandToHostTile(src, 0, w, h, dirty, host);
}

class VramTilePool {
public:
    explicit VramTilePool(PoolConfig cfg = {}) : config_(Normalize(cfg)) {
        slotStridePixels_ = uint64_t(config_.maxTileWidth) * uint64_t(config_.maxTileHeight);
        slots_.resize(config_.maxSlots);
        for (uint32_t i = 0; i < config_.maxSlots; ++i) {
            slots_[i].index = i;
        }
        keyMap_.reserve(config_.maxSlots * 2);
        blockMap_.reserve(config_.maxSlots * 4);
    }

    const PoolConfig& Config() const noexcept { return config_; }
    uint32_t MaxSlots() const noexcept { return config_.maxSlots; }
    uint64_t SlotStridePixels() const noexcept { return slotStridePixels_; }
    uint64_t TotalPoolPixels() const noexcept { return slotStridePixels_ * uint64_t(config_.maxSlots); }
    uint64_t TotalPoolBytes() const noexcept { return TotalPoolPixels() * sizeof(Pixel); }
    uint32_t DirtyCount() const noexcept { return dirtyCount_.load(std::memory_order_acquire); }
    uint32_t OccupiedCount() const noexcept { return occupiedCount_; }
    const PoolStats& Stats() const noexcept { return stats_; }
    PoolStats& MutableStats() noexcept { return stats_; }

    const TileSlot& Slot(uint32_t index) const noexcept { return slots_[index]; }
    TileSlot& Slot(uint32_t index) noexcept { return slots_[index]; }

    // O(1) lookup by TileKey. Returns -1 if not resident.
    int32_t Find(const TileKey& key) const noexcept {
        auto it = keyMap_.find(key);
        return it == keyMap_.end() ? -1 : int32_t(it->second);
    }

    // O(1) lookup by PagedBlock* for Phase 2.3 host barriers (B1/B2/B3/B4).
    // Returns -1 if this PagedBlock has no resident tile in VRAM.
    int32_t FindByBlock(uintptr_t pagedBlock) const noexcept {
        if (!pagedBlock || occupiedCount_ == 0) return -1;
        auto it = blockMap_.find(pagedBlock);
        return it == blockMap_.end() ? -1 : int32_t(it->second);
    }

    // Acquire or allocate a VRAM slot for (key, host).
    // If an LRU eviction is required and the victim slot is dirty, calls onEvictDirty(victimIndex)
    // BEFORE unbinding the victim so the GPU engine flushes it back to RAM cleanly!
    // Sets outWasMiss = true when caller must upload (or GPU-clear) initial RAM pixels into the slot.
    template <class EvictDirtyFn>
    int32_t Acquire(const TileKey& key, const HostTileView& host,
                    bool& outWasMiss, EvictDirtyFn&& onEvictDirty) {
        outWasMiss = false;
        if (!key.width || !key.height ||
            key.width > config_.maxTileWidth || key.height > config_.maxTileHeight) {
            return -1;
        }
        const uint64_t tick = ++useClock_;
        if (auto it = keyMap_.find(key); it != keyMap_.end()) {
            TileSlot& s = slots_[it->second];
            // Check if host RAM pointers / block identities changed (e.g., CoW cloned block!).
            const bool sameBacking =
                s.host.alphaData == host.alphaData && s.host.colorData == host.colorData &&
                s.host.alphaBlock == host.alphaBlock && s.host.colorBlock == host.colorBlock &&
                s.host.alphaGen == host.alphaGen && s.host.colorGen == host.colorGen;
            if (sameBacking) {
                s.lastUseTick = tick;
                ++stats_.tileHits;
                return int32_t(s.index);
            }
            // Backing changed unexpectedly — flush if dirty, then re-bind & re-upload.
            if (s.dirty) {
                onEvictDirty(s.index);
                ++stats_.dirtyEvictionFlushes;
            }
            UnindexSlot(s);
            BindSlot(s, key, host, tick);
            outWasMiss = true;
            ++stats_.tileMisses;
            return int32_t(s.index);
        }

        // Miss: find a free slot or evict least-recently-used slot.
        uint32_t target = UINT32_MAX;
        for (uint32_t i = 0; i < config_.maxSlots; ++i) {
            if (!slots_[i].occupied) { target = i; break; }
        }
        if (target == UINT32_MAX) {
            uint64_t oldest = UINT64_MAX;
            for (uint32_t i = 0; i < config_.maxSlots; ++i) {
                if (slots_[i].lastUseTick < oldest) {
                    oldest = slots_[i].lastUseTick;
                    target = i;
                }
            }
            TileSlot& victim = slots_[target];
            if (victim.dirty) {
                onEvictDirty(victim.index);
                ++stats_.dirtyEvictionFlushes;
            }
            UnindexSlot(victim);
            ++stats_.lruEvictions;
        }

        TileSlot& slot = slots_[target];
        BindSlot(slot, key, host, tick);
        outWasMiss = true;
        ++stats_.tileMisses;
        return int32_t(slot.index);
    }

    void MarkDirty(uint32_t slotIndex, int32_t localX0, int32_t localY0,
                   int32_t localX1, int32_t localY1, uint64_t seq) noexcept {
        TileSlot& s = slots_[slotIndex];
        if (!s.occupied) return;
        if (!s.dirty) {
            s.dirty = true;
            dirtyCount_.fetch_add(1, std::memory_order_release);
        }
        s.dirtyRect.Expand(localX0, localY0, localX1, localY1);
        s.dirtySeq = seq;
        s.lastUseTick = ++useClock_;
    }

    void MarkClean(uint32_t slotIndex) noexcept {
        TileSlot& s = slots_[slotIndex];
        if (s.dirty) {
            s.dirty = false;
            s.dirtyRect.Reset();
            dirtyCount_.fetch_sub(1, std::memory_order_release);
        }
    }

    // Drop a single slot (after flushing if needed, or on abort/dtor/foreign-write invalidate).
    void EvictSlot(uint32_t slotIndex) noexcept {
        TileSlot& s = slots_[slotIndex];
        if (!s.occupied) return;
        if (s.dirty) {
            s.dirty = false;
            dirtyCount_.fetch_sub(1, std::memory_order_release);
        }
        UnindexSlot(s);
    }

    // Discard all dirty tiles WITHOUT writing back to RAM (for stroke Cancel / Esc abort).
    void DiscardAllDirty() noexcept {
        for (auto& s : slots_) {
            if (s.occupied && s.dirty) {
                s.dirty = false;
                s.dirtyRect.Reset();
                dirtyCount_.fetch_sub(1, std::memory_order_release);
                UnindexSlot(s);
                ++stats_.abortedDiscards;
            }
        }
    }

    // Collect indices of all currently dirty slots (sorted by slot index for linear staging copies).
    void CollectDirtySlots(std::vector<uint32_t>& out) const {
        out.clear();
        if (dirtyCount_.load(std::memory_order_acquire) == 0) return;
        for (const auto& s : slots_) {
            if (s.occupied && s.dirty) out.push_back(s.index);
        }
    }

    // Collect all dirty slots belonging to a specific layer image pair (or either plane).
    void CollectDirtyForImage(uintptr_t imagePtr, std::vector<uint32_t>& out) const {
        out.clear();
        if (!imagePtr || dirtyCount_.load(std::memory_order_acquire) == 0) return;
        for (const auto& s : slots_) {
            if (s.occupied && s.dirty &&
                (s.key.alphaImage == imagePtr || s.key.colorImage == imagePtr)) {
                out.push_back(s.index);
            }
        }
    }

    // Collect up to wantCount least-recently-used occupied slots NOT marked in protectedMask,
    // enabling 1 batched GPU readback instead of N per-slot FlushSingleSlot stalls on large dabs!
    uint32_t CollectLruVictimsExcluding(uint32_t wantCount, const std::vector<uint8_t>& protectedMask,
                                        std::vector<uint32_t>& outAllVictims,
                                        std::vector<uint32_t>& outDirtyVictims) const {
        outAllVictims.clear();
        outDirtyVictims.clear();
        if (!wantCount || occupiedCount_ == 0) return 0;
        std::vector<uint32_t> candidates;
        candidates.reserve(occupiedCount_);
        for (uint32_t i = 0; i < config_.maxSlots; ++i) {
            if (!slots_[i].occupied) continue;
            if (i < protectedMask.size() && protectedMask[i]) continue;
            candidates.push_back(i);
        }
        if (candidates.empty()) return 0;
        const size_t take = (std::min)(size_t(wantCount), candidates.size());
        if (take < candidates.size()) {
            std::partial_sort(candidates.begin(), candidates.begin() + static_cast<ptrdiff_t>(take), candidates.end(),
                              [&](uint32_t a, uint32_t b) { return slots_[a].lastUseTick < slots_[b].lastUseTick; });
        }
        outAllVictims.assign(candidates.begin(), candidates.begin() + static_cast<ptrdiff_t>(take));
        for (uint32_t idx : outAllVictims) {
            if (slots_[idx].dirty) outDirtyVictims.push_back(idx);
        }
        std::sort(outDirtyVictims.begin(), outDirtyVictims.end());
        return static_cast<uint32_t>(outAllVictims.size());
    }

    void ResetAll() noexcept {
        for (auto& s : slots_) {
            s.occupied = false;
            s.dirty = false;
            s.uploadedFromBlank = false;
            s.key = {};
            s.host = {};
            s.dirtyRect.Reset();
            s.lastUseTick = 0;
            s.dirtySeq = 0;
        }
        keyMap_.clear();
        blockMap_.clear();
        occupiedCount_ = 0;
        dirtyCount_.store(0, std::memory_order_release);
    }

private:
    static PoolConfig Normalize(PoolConfig c) noexcept {
        if (c.maxTileWidth == 0) c.maxTileWidth = 256;
        if (c.maxTileHeight == 0) c.maxTileHeight = 256;
        if (c.maxSlots == 0) c.maxSlots = 1;
        const size_t bytesPerSlot = size_t(c.maxTileWidth) * size_t(c.maxTileHeight) * sizeof(Pixel);
        const size_t capBytes = (std::min)(c.maxVramBytes, size_t(512ULL * 1024ULL * 1024ULL));
        const size_t maxByMem = (std::max)(size_t(1), capBytes / bytesPerSlot);
        if (c.maxSlots > maxByMem) c.maxSlots = static_cast<uint32_t>(maxByMem);
        return c;
    }

    void BindSlot(TileSlot& s, const TileKey& key, const HostTileView& host, uint64_t tick) {
        s.occupied = true;
        s.dirty = false;
        s.uploadedFromBlank = false;
        s.key = key;
        s.host = host;
        s.dirtyRect.Reset();
        s.lastUseTick = tick;
        s.dirtySeq = 0;
        keyMap_[key] = s.index;
        if (host.alphaBlock) blockMap_[host.alphaBlock] = s.index;
        if (host.colorBlock) blockMap_[host.colorBlock] = s.index;
        ++occupiedCount_;
    }

    void UnindexSlot(TileSlot& s) noexcept {
        if (!s.occupied) return;
        keyMap_.erase(s.key);
        if (s.host.alphaBlock) {
            auto it = blockMap_.find(s.host.alphaBlock);
            if (it != blockMap_.end() && it->second == s.index) blockMap_.erase(it);
        }
        if (s.host.colorBlock) {
            auto it = blockMap_.find(s.host.colorBlock);
            if (it != blockMap_.end() && it->second == s.index) blockMap_.erase(it);
        }
        s.occupied = false;
        s.dirty = false;
        s.uploadedFromBlank = false;
        s.key = {};
        s.host = {};
        s.dirtyRect.Reset();
        if (occupiedCount_ > 0) --occupiedCount_;
    }

    PoolConfig config_{};
    uint64_t slotStridePixels_ = 0;
    std::vector<TileSlot> slots_;
    std::unordered_map<TileKey, uint32_t, TileKeyHash> keyMap_;
    std::unordered_map<uintptr_t, uint32_t> blockMap_;
    uint32_t occupiedCount_ = 0;
    std::atomic<uint32_t> dirtyCount_{0};
    uint64_t useClock_ = 0;
    PoolStats stats_{};
};

// -----------------------------------------------------------------------------
// Phase 3A: 16-bit Wet-Mix Tile Pool (Mode M3 Direct Wet-Mix, lazily allocated).
// Stores 16-bit alpha + 16-bit BGRX (ctx+0x150) + optional 16-bit stroke mask
// (ctx+0x148) in 12 bytes/pixel (Pixel16 == HLSL uint3).
// -----------------------------------------------------------------------------
struct Pixel16 {
    uint32_t alphaMask = 0; // low16 = a16 (0..65535), high16 = mask16 (0..32768)
    uint32_t bg = 0;        // low16 = b16, high16 = g16
    uint32_t rx = 0;        // low16 = r16, high16 = x16 (preserved verbatim)
};
static_assert(sizeof(Pixel16) == 12);

struct WetHostTileView {
    uint8_t* alphaData = nullptr; // uint16_t rows (M3: ctx+0x150 alpha; M2: ctx+0x148 stroke alpha, step=2)
    int32_t alphaPitch = 0;
    uint8_t* colorData = nullptr; // uint16_t[4] BGRX rows (ctx+0x150 color plane, step=8)
    int32_t colorPitch = 0;
    uint8_t* maskData = nullptr;  // optional uint16_t rows (M3 ctx+0x148 stroke mask, step=2)
    int32_t maskPitch = 0;
    uintptr_t wetBlock = 0;       // PagedBlock* of ctx+0x150
    uintptr_t maskBlock = 0;      // optional PagedBlock* of M3 ctx+0x148
    uintptr_t alphaBlock = 0;     // optional separate PagedBlock* of M2 ctx+0x148 (0 == same as wetBlock)
    uint32_t wetGen = 0;
    uint32_t maskGen = 0;
    uint32_t alphaGen = 0;

    uintptr_t EffectiveAlphaBlock() const noexcept { return alphaBlock ? alphaBlock : wetBlock; }
};

struct WetTileSlot {
    uint32_t index = 0;
    bool occupied = false;
    bool dirty = false;
    bool uploadedFromBlank = false;
    TileKey key{};
    WetHostTileView host{};
    DirtyRect dirtyRect{};
    uint64_t lastUseTick = 0;
    uint64_t dirtySeq = 0;
};

// Pack CSP 16-bit wet tile (+ optional mask tile) into contiguous Pixel16 buffer.
// Returns true if alpha, x16, and optional mask are all zero (enables 0-byte GPU clear).
inline bool PackHostWetTileToPixels(const WetHostTileView& host, uint32_t w, uint32_t h,
                                    std::vector<Pixel16>& out) noexcept {
    if (!host.alphaData || !host.colorData || !w || !h) return false;
    bool allZero = true;
    for (uint32_t y = 0; y < h && allZero; ++y) {
        const auto* aRow = reinterpret_cast<const uint16_t*>(host.alphaData + size_t(y) * size_t(host.alphaPitch));
        const auto* cRow = reinterpret_cast<const uint16_t*>(host.colorData + size_t(y) * size_t(host.colorPitch));
        const auto* mRow = host.maskData
            ? reinterpret_cast<const uint16_t*>(host.maskData + size_t(y) * size_t(host.maskPitch))
            : nullptr;
        for (uint32_t x = 0; x < w; ++x) {
            if (aRow[x] != 0u || cRow[size_t(x) * 4u + 3u] != 0u || (mRow && mRow[x] != 0u)) {
                allZero = false;
                break;
            }
        }
    }
    if (allZero) return true;

    out.resize(size_t(w) * size_t(h));
    for (uint32_t y = 0; y < h; ++y) {
        const auto* aRow = reinterpret_cast<const uint16_t*>(host.alphaData + size_t(y) * size_t(host.alphaPitch));
        const auto* cRow = reinterpret_cast<const uint16_t*>(host.colorData + size_t(y) * size_t(host.colorPitch));
        const auto* mRow = host.maskData
            ? reinterpret_cast<const uint16_t*>(host.maskData + size_t(y) * size_t(host.maskPitch))
            : nullptr;
        Pixel16* dst = out.data() + size_t(y) * size_t(w);
        for (uint32_t x = 0; x < w; ++x) {
            const uint32_t a16 = aRow[x];
            const uint32_t m16 = mRow ? uint32_t(mRow[x]) : 0u;
            const size_t ci = size_t(x) * 4u;
            dst[x].alphaMask = a16 | (m16 << 16);
            dst[x].bg = uint32_t(cRow[ci + 0u]) | (uint32_t(cRow[ci + 1u]) << 16);
            dst[x].rx = uint32_t(cRow[ci + 2u]) | (uint32_t(cRow[ci + 3u]) << 16);
        }
    }
    return false;
}

inline void UnpackWetRowBandToHostTile(const Pixel16* bandSrc, int32_t bandY0, uint32_t w, uint32_t h,
                                       const DirtyRect& dirty, const WetHostTileView& host) noexcept {
    if (!bandSrc || !host.alphaData || !host.colorData || !w || !h) return;
    const int32_t x0 = dirty.valid ? (std::max)(0, dirty.minX) : 0;
    const int32_t y0 = dirty.valid ? (std::max)(0, dirty.minY) : 0;
    const int32_t x1 = dirty.valid ? (std::min)(int32_t(w), dirty.maxX) : int32_t(w);
    const int32_t y1 = dirty.valid ? (std::min)(int32_t(h), dirty.maxY) : int32_t(h);
    if (x1 <= x0 || y1 <= y0 || y0 < bandY0) return;

    for (int32_t y = y0; y < y1; ++y) {
        auto* aRow = reinterpret_cast<uint16_t*>(host.alphaData + size_t(y) * size_t(host.alphaPitch));
        auto* cRow = reinterpret_cast<uint64_t*>(host.colorData + size_t(y) * size_t(host.colorPitch));
        const Pixel16* sRow = bandSrc + size_t(y - bandY0) * size_t(w);
        if (host.maskData) {
            auto* mRow = reinterpret_cast<uint16_t*>(host.maskData + size_t(y) * size_t(host.maskPitch));
            for (int32_t x = x0; x < x1; ++x) {
                const Pixel16 px = sRow[x];
                aRow[x] = static_cast<uint16_t>(px.alphaMask & 0xFFFFu);
                mRow[x] = static_cast<uint16_t>(px.alphaMask >> 16);
                cRow[x] = uint64_t(px.bg) | (uint64_t(px.rx) << 32);
            }
        } else {
            for (int32_t x = x0; x < x1; ++x) {
                const Pixel16 px = sRow[x];
                aRow[x] = static_cast<uint16_t>(px.alphaMask & 0xFFFFu);
                cRow[x] = uint64_t(px.bg) | (uint64_t(px.rx) << 32);
            }
        }
    }
}

class VramWetTilePool {
public:
    explicit VramWetTilePool(PoolConfig cfg = {}) : config_(Normalize(cfg)) {
        slotStridePixels_ = uint64_t(config_.maxTileWidth) * uint64_t(config_.maxTileHeight);
        slots_.resize(config_.maxSlots);
        for (uint32_t i = 0; i < config_.maxSlots; ++i) {
            slots_[i].index = i;
        }
        keyMap_.reserve(config_.maxSlots * 2);
        blockMap_.reserve(config_.maxSlots * 4);
    }

    const PoolConfig& Config() const noexcept { return config_; }
    uint32_t MaxSlots() const noexcept { return config_.maxSlots; }
    uint64_t SlotStridePixels() const noexcept { return slotStridePixels_; }
    uint64_t TotalPoolPixels() const noexcept { return slotStridePixels_ * uint64_t(config_.maxSlots); }
    uint64_t TotalPoolBytes() const noexcept { return TotalPoolPixels() * sizeof(Pixel16); }
    uint32_t DirtyCount() const noexcept { return dirtyCount_.load(std::memory_order_acquire); }
    uint32_t OccupiedCount() const noexcept { return occupiedCount_; }
    const PoolStats& Stats() const noexcept { return stats_; }
    PoolStats& MutableStats() noexcept { return stats_; }

    const WetTileSlot& Slot(uint32_t index) const noexcept { return slots_[index]; }
    WetTileSlot& Slot(uint32_t index) noexcept { return slots_[index]; }

    int32_t Find(const TileKey& key) const noexcept {
        auto it = keyMap_.find(key);
        return it == keyMap_.end() ? -1 : int32_t(it->second);
    }

    int32_t FindByBlock(uintptr_t pagedBlock) const noexcept {
        if (!pagedBlock || occupiedCount_ == 0) return -1;
        auto it = blockMap_.find(pagedBlock);
        return it == blockMap_.end() ? -1 : int32_t(it->second);
    }

    template <class EvictDirtyFn>
    int32_t Acquire(const TileKey& key, const WetHostTileView& host,
                    bool& outWasMiss, EvictDirtyFn&& onEvictDirty) {
        outWasMiss = false;
        if (!key.width || !key.height ||
            key.width > config_.maxTileWidth || key.height > config_.maxTileHeight) {
            return -1;
        }
        const uint64_t tick = ++useClock_;
        if (auto it = keyMap_.find(key); it != keyMap_.end()) {
            WetTileSlot& s = slots_[it->second];
            const bool sameBacking =
                s.host.alphaData == host.alphaData && s.host.colorData == host.colorData &&
                s.host.maskData == host.maskData &&
                s.host.wetBlock == host.wetBlock && s.host.maskBlock == host.maskBlock &&
                s.host.alphaBlock == host.alphaBlock &&
                s.host.wetGen == host.wetGen && s.host.maskGen == host.maskGen &&
                s.host.alphaGen == host.alphaGen;
            if (sameBacking) {
                s.lastUseTick = tick;
                ++stats_.tileHits;
                return int32_t(s.index);
            }
            if (s.dirty) {
                onEvictDirty(s.index);
                ++stats_.dirtyEvictionFlushes;
            }
            UnindexSlot(s);
            BindSlot(s, key, host, tick);
            outWasMiss = true;
            ++stats_.tileMisses;
            return int32_t(s.index);
        }

        // Prevent aliasing if any backing block (wetBlock, maskBlock, alphaBlock) is already resident
        // under a different TileKey (e.g., switching between M3/M2 or unmasked/masked on the same buffer).
        for (uintptr_t blk : {host.wetBlock, host.maskBlock, host.EffectiveAlphaBlock()}) {
            if (!blk) continue;
            const int32_t aliasIdx = FindByBlock(blk);
            if (aliasIdx >= 0) {
                WetTileSlot& aliasSlot = slots_[static_cast<uint32_t>(aliasIdx)];
                if (aliasSlot.dirty) {
                    onEvictDirty(aliasSlot.index);
                    ++stats_.dirtyEvictionFlushes;
                }
                UnindexSlot(aliasSlot);
            }
        }

        uint32_t target = UINT32_MAX;
        for (uint32_t i = 0; i < config_.maxSlots; ++i) {
            if (!slots_[i].occupied) { target = i; break; }
        }
        if (target == UINT32_MAX) {
            uint64_t oldest = UINT64_MAX;
            for (uint32_t i = 0; i < config_.maxSlots; ++i) {
                if (slots_[i].lastUseTick < oldest) {
                    oldest = slots_[i].lastUseTick;
                    target = i;
                }
            }
            WetTileSlot& victim = slots_[target];
            if (victim.dirty) {
                onEvictDirty(victim.index);
                ++stats_.dirtyEvictionFlushes;
            }
            UnindexSlot(victim);
            ++stats_.lruEvictions;
        }

        WetTileSlot& slot = slots_[target];
        BindSlot(slot, key, host, tick);
        outWasMiss = true;
        ++stats_.tileMisses;
        return int32_t(slot.index);
    }

    void MarkDirty(uint32_t slotIndex, int32_t localX0, int32_t localY0,
                   int32_t localX1, int32_t localY1, uint64_t seq) noexcept {
        WetTileSlot& s = slots_[slotIndex];
        if (!s.occupied) return;
        if (!s.dirty) {
            s.dirty = true;
            dirtyCount_.fetch_add(1, std::memory_order_release);
        }
        s.dirtyRect.Expand(localX0, localY0, localX1, localY1);
        s.dirtySeq = seq;
        s.lastUseTick = ++useClock_;
    }

    void MarkClean(uint32_t slotIndex) noexcept {
        WetTileSlot& s = slots_[slotIndex];
        if (s.dirty) {
            s.dirty = false;
            s.dirtyRect.Reset();
            dirtyCount_.fetch_sub(1, std::memory_order_release);
        }
    }

    void EvictSlot(uint32_t slotIndex) noexcept {
        WetTileSlot& s = slots_[slotIndex];
        if (!s.occupied) return;
        if (s.dirty) {
            s.dirty = false;
            dirtyCount_.fetch_sub(1, std::memory_order_release);
        }
        UnindexSlot(s);
    }

    void DiscardAllDirty() noexcept {
        for (auto& s : slots_) {
            if (s.occupied && s.dirty) {
                s.dirty = false;
                s.dirtyRect.Reset();
                dirtyCount_.fetch_sub(1, std::memory_order_release);
                UnindexSlot(s);
                ++stats_.abortedDiscards;
            }
        }
    }

    void CollectDirtySlots(std::vector<uint32_t>& out) const {
        out.clear();
        if (dirtyCount_.load(std::memory_order_acquire) == 0) return;
        for (const auto& s : slots_) {
            if (s.occupied && s.dirty) out.push_back(s.index);
        }
    }

    uint32_t CollectLruVictimsExcluding(uint32_t wantCount, const std::vector<uint8_t>& protectedMask,
                                        std::vector<uint32_t>& outAllVictims,
                                        std::vector<uint32_t>& outDirtyVictims) const {
        outAllVictims.clear();
        outDirtyVictims.clear();
        if (!wantCount || occupiedCount_ == 0) return 0;
        std::vector<uint32_t> candidates;
        candidates.reserve(occupiedCount_);
        for (uint32_t i = 0; i < config_.maxSlots; ++i) {
            if (!slots_[i].occupied) continue;
            if (i < protectedMask.size() && protectedMask[i]) continue;
            candidates.push_back(i);
        }
        if (candidates.empty()) return 0;
        const size_t take = (std::min)(size_t(wantCount), candidates.size());
        if (take < candidates.size()) {
            std::partial_sort(candidates.begin(), candidates.begin() + static_cast<ptrdiff_t>(take), candidates.end(),
                              [&](uint32_t a, uint32_t b) { return slots_[a].lastUseTick < slots_[b].lastUseTick; });
        }
        outAllVictims.assign(candidates.begin(), candidates.begin() + static_cast<ptrdiff_t>(take));
        for (uint32_t idx : outAllVictims) {
            if (slots_[idx].dirty) outDirtyVictims.push_back(idx);
        }
        std::sort(outDirtyVictims.begin(), outDirtyVictims.end());
        return static_cast<uint32_t>(outAllVictims.size());
    }

    void ResetAll() noexcept {
        for (auto& s : slots_) {
            s.occupied = false;
            s.dirty = false;
            s.uploadedFromBlank = false;
            s.key = {};
            s.host = {};
            s.dirtyRect.Reset();
            s.lastUseTick = 0;
            s.dirtySeq = 0;
        }
        keyMap_.clear();
        blockMap_.clear();
        occupiedCount_ = 0;
        dirtyCount_.store(0, std::memory_order_release);
    }

private:
    static PoolConfig Normalize(PoolConfig c) noexcept {
        if (c.maxTileWidth == 0) c.maxTileWidth = 256;
        if (c.maxTileHeight == 0) c.maxTileHeight = 256;
        if (c.maxSlots == 0) c.maxSlots = 1;
        const size_t bytesPerSlot = size_t(c.maxTileWidth) * size_t(c.maxTileHeight) * sizeof(Pixel16);
        const size_t capBytes = (std::min)(c.maxVramBytes, size_t(256ULL * 1024ULL * 1024ULL));
        const size_t maxByMem = (std::max)(size_t(1), capBytes / bytesPerSlot);
        if (c.maxSlots > maxByMem) c.maxSlots = static_cast<uint32_t>(maxByMem);
        return c;
    }

    void BindSlot(WetTileSlot& s, const TileKey& key, const WetHostTileView& host, uint64_t tick) {
        s.occupied = true;
        s.dirty = false;
        s.uploadedFromBlank = false;
        s.key = key;
        s.host = host;
        s.dirtyRect.Reset();
        s.lastUseTick = tick;
        s.dirtySeq = 0;
        keyMap_[key] = s.index;
        if (host.wetBlock) blockMap_[host.wetBlock] = s.index;
        if (host.maskBlock) blockMap_[host.maskBlock] = s.index;
        if (host.alphaBlock) blockMap_[host.alphaBlock] = s.index;
        ++occupiedCount_;
    }

    void UnindexSlot(WetTileSlot& s) noexcept {
        if (!s.occupied) return;
        keyMap_.erase(s.key);
        for (uintptr_t blk : {s.host.wetBlock, s.host.maskBlock, s.host.alphaBlock}) {
            if (!blk) continue;
            auto it = blockMap_.find(blk);
            if (it != blockMap_.end() && it->second == s.index) blockMap_.erase(it);
        }
        s.occupied = false;
        s.dirty = false;
        s.uploadedFromBlank = false;
        s.key = {};
        s.host = {};
        s.dirtyRect.Reset();
        if (occupiedCount_ > 0) --occupiedCount_;
    }

    PoolConfig config_{};
    uint64_t slotStridePixels_ = 0;
    std::vector<WetTileSlot> slots_;
    std::unordered_map<TileKey, uint32_t, TileKeyHash> keyMap_;
    std::unordered_map<uintptr_t, uint32_t> blockMap_;
    uint32_t occupiedCount_ = 0;
    std::atomic<uint32_t> dirtyCount_{0};
    uint64_t useClock_ = 0;
    PoolStats stats_{};
};

// -----------------------------------------------------------------------------
// Phase 3B: Read-Only 8-bit RGBA Underlay Tile Cache (Mode M2 ctx+0x140).
// Lazily allocated ONLY on the first Mode M2 dab (0 VRAM overhead otherwise).
// Packs each pixel into 4 bytes (u8A | u8B<<8 | u8G<<16 | u8R<<24). Because it is
// strictly read-only, eviction is O(1) free with zero GPU sync/readback!
// -----------------------------------------------------------------------------
struct UnderlayTileKey {
    uintptr_t image = 0;
    int32_t tileL = 0;
    int32_t tileT = 0;
    uint32_t width = 0;
    uint32_t height = 0;

    bool operator==(const UnderlayTileKey& o) const noexcept {
        return image == o.image && tileL == o.tileL && tileT == o.tileT &&
               width == o.width && height == o.height;
    }
};

struct UnderlayTileKeyHash {
    size_t operator()(const UnderlayTileKey& k) const noexcept {
        uint64_t h = uint64_t(k.image) * 0x9e3779b97f4a7c15ULL;
        h ^= (uint64_t(uint32_t(k.tileL)) << 32) | uint64_t(uint32_t(k.tileT));
        h ^= (h >> 33);
        h *= 0xff51afd7ed558ccdULL;
        h ^= (uint64_t(k.width) << 16) ^ uint64_t(k.height);
        return static_cast<size_t>(h ^ (h >> 33));
    }
};

struct UnderlayHostTileView {
    const uint8_t* alphaData = nullptr; // 8-bit alpha plane (step=1)
    int32_t alphaPitch = 0;
    const uint8_t* colorData = nullptr; // 8-bit BGRX color plane (step >= 3)
    int32_t colorPitch = 0;
    int32_t colorStep = 4;
    uintptr_t pagedBlock = 0;
    uint32_t gen = 0;
};

struct UnderlayTileSlot {
    uint32_t index = 0;
    bool occupied = false;
    bool allBlank = false;
    UnderlayTileKey key{};
    uintptr_t pagedBlock = 0;
    uint32_t gen = 0;
    uint64_t lastUseTick = 0;
};

// Packs 8-bit RGBA underlay tile into uint32_t (A | B<<8 | G<<16 | R<<24).
// Returns true if every pixel has alpha == 0 (caller skips GPU slot & upload!).
inline bool PackHostUnderlayTileToU32(const UnderlayHostTileView& host, uint32_t w, uint32_t h,
                                      std::vector<uint32_t>& out) noexcept {
    if (!host.alphaData || !host.colorData || host.colorStep < 3 || !w || !h) return true;
    bool allZero = true;
    for (uint32_t y = 0; y < h && allZero; ++y) {
        const uint8_t* aRow = host.alphaData + size_t(y) * size_t(host.alphaPitch);
        const uint8_t* cRow = host.colorData + size_t(y) * size_t(host.colorPitch);
        const size_t step = static_cast<size_t>(host.colorStep);
        for (uint32_t x = 0; x < w; ++x) {
            const uint8_t* c = cRow + size_t(x) * step;
            if (aRow[x] != 0u || c[0] != 0u || c[1] != 0u || c[2] != 0u) {
                allZero = false;
                break;
            }
        }
    }
    if (allZero) return true;

    out.resize(size_t(w) * size_t(h));
    const size_t step = static_cast<size_t>(host.colorStep);
    for (uint32_t y = 0; y < h; ++y) {
        const uint8_t* aRow = host.alphaData + size_t(y) * size_t(host.alphaPitch);
        const uint8_t* cRow = host.colorData + size_t(y) * size_t(host.colorPitch);
        uint32_t* dst = out.data() + size_t(y) * size_t(w);
        for (uint32_t x = 0; x < w; ++x) {
            const uint8_t* c = cRow + size_t(x) * step;
            dst[x] = uint32_t(aRow[x]) | (uint32_t(c[0]) << 8) | (uint32_t(c[1]) << 16) | (uint32_t(c[2]) << 24);
        }
    }
    return false;
}

class VramUnderlayPool {
public:
    explicit VramUnderlayPool(PoolConfig cfg = {}) : config_(Normalize(cfg)) {
        slotStridePixels_ = uint64_t(config_.maxTileWidth) * uint64_t(config_.maxTileHeight);
        slots_.resize(config_.maxSlots);
        for (uint32_t i = 0; i < config_.maxSlots; ++i) {
            slots_[i].index = i;
        }
        keyMap_.reserve(config_.maxSlots * 2);
        blockRefCount_.reserve(config_.maxSlots * 2);
    }

    uint32_t MaxSlots() const noexcept { return config_.maxSlots; }
    uint64_t SlotStridePixels() const noexcept { return slotStridePixels_; }
    uint64_t TotalPoolPixels() const noexcept { return slotStridePixels_ * uint64_t(config_.maxSlots); }
    uint64_t TotalPoolBytes() const noexcept { return TotalPoolPixels() * sizeof(uint32_t); }
    uint32_t OccupiedCount() const noexcept { return occupiedCount_; }
    const UnderlayTileSlot& Slot(uint32_t idx) const noexcept { return slots_[idx]; }
    void MarkBlank(uint32_t idx) noexcept { if (idx < slots_.size()) slots_[idx].allBlank = true; }
    bool ContainsBlock(uintptr_t pagedBlock) const noexcept {
        if (!pagedBlock || occupiedCount_ == 0) return false;
        auto it = blockRefCount_.find(pagedBlock);
        return it != blockRefCount_.end() && it->second > 0u;
    }

    // Look up an existing read-only underlay tile matching key + pagedBlock + gen.
    int32_t Find(const UnderlayTileKey& key, uintptr_t pagedBlock, uint32_t gen) noexcept {
        auto it = keyMap_.find(key);
        if (it == keyMap_.end()) return -1;
        UnderlayTileSlot& s = slots_[it->second];
        if (s.pagedBlock != pagedBlock || s.gen != gen) return -1;
        s.lastUseTick = ++useClock_;
        return int32_t(s.index);
    }

    // O(1) lookup of an immutable BaseLayer tile by geometry key (ignoring pagedBlock/gen).
    int32_t FindByKey(const UnderlayTileKey& key) const noexcept {
        auto it = keyMap_.find(key);
        if (it == keyMap_.end()) return -1;
        const UnderlayTileSlot& s = slots_[it->second];
        return s.occupied ? int32_t(s.index) : -1;
    }

    // Fallback scan for shifted/straddling BaseLayer tiles covering canvas point (cx, cy).
    int32_t FindCovering(uintptr_t underlayImage, int32_t cx, int32_t cy, UnderlayTileKey& outKey) const noexcept {
        if (!underlayImage || occupiedCount_ == 0u) return -1;
        for (const auto& s : slots_) {
            if (!s.occupied || s.key.image != underlayImage) continue;
            if (cx >= s.key.tileL && cx < s.key.tileL + int32_t(s.key.width) &&
                cy >= s.key.tileT && cy < s.key.tileT + int32_t(s.key.height)) {
                outKey = s.key;
                return int32_t(s.index);
            }
        }
        return -1;
    }

    // Acquire a slot (hit or O(1) free LRU eviction) — sets outWasMiss = true if GPU upload is required.
    int32_t Acquire(const UnderlayTileKey& key, uintptr_t pagedBlock, uint32_t gen, bool& outWasMiss) {
        outWasMiss = false;
        if (!key.width || !key.height ||
            key.width > config_.maxTileWidth || key.height > config_.maxTileHeight) {
            return -1;
        }
        const uint64_t tick = ++useClock_;
        if (auto it = keyMap_.find(key); it != keyMap_.end()) {
            UnderlayTileSlot& s = slots_[it->second];
            if (s.pagedBlock == pagedBlock && s.gen == gen) {
                s.lastUseTick = tick;
                return int32_t(s.index);
            }
            UnindexSlot(s);
            BindSlot(s, key, pagedBlock, gen, tick);
            outWasMiss = true;
            return int32_t(s.index);
        }

        uint32_t target = UINT32_MAX;
        for (uint32_t i = 0; i < config_.maxSlots; ++i) {
            if (!slots_[i].occupied) { target = i; break; }
        }
        if (target == UINT32_MAX) {
            uint64_t oldest = UINT64_MAX;
            for (uint32_t i = 0; i < config_.maxSlots; ++i) {
                if (slots_[i].lastUseTick < oldest) {
                    oldest = slots_[i].lastUseTick;
                    target = i;
                }
            }
            UnindexSlot(slots_[target]);
        }
        BindSlot(slots_[target], key, pagedBlock, gen, tick);
        outWasMiss = true;
        return int32_t(target);
    }

    // O(1) fast-skip when pagedBlock is not cached; invalidates ALL slots referencing pagedBlock (CoW-safe).
    bool InvalidateBlock(uintptr_t pagedBlock) noexcept {
        if (!pagedBlock || occupiedCount_ == 0) return false;
        auto it = blockRefCount_.find(pagedBlock);
        if (it == blockRefCount_.end() || it->second == 0) return false;
        for (auto& s : slots_) {
            if (s.occupied && s.pagedBlock == pagedBlock) {
                UnindexSlot(s);
            }
        }
        return true;
    }

    void ResetAll() noexcept {
        for (auto& s : slots_) {
            s.occupied = false;
            s.allBlank = false;
            s.key = {};
            s.pagedBlock = 0;
            s.gen = 0;
            s.lastUseTick = 0;
        }
        keyMap_.clear();
        blockRefCount_.clear();
        occupiedCount_ = 0;
    }

private:
    static PoolConfig Normalize(PoolConfig c) noexcept {
        if (c.maxTileWidth == 0) c.maxTileWidth = 256;
        if (c.maxTileHeight == 0) c.maxTileHeight = 256;
        if (c.maxSlots == 0) c.maxSlots = 1;
        const size_t bytesPerSlot = size_t(c.maxTileWidth) * size_t(c.maxTileHeight) * sizeof(uint32_t);
        const size_t capBytes = (std::min)(c.maxVramBytes, size_t(64ULL * 1024ULL * 1024ULL));
        const size_t maxByMem = (std::max)(size_t(1), capBytes / bytesPerSlot);
        if (c.maxSlots > maxByMem) c.maxSlots = static_cast<uint32_t>(maxByMem);
        return c;
    }

    void BindSlot(UnderlayTileSlot& s, const UnderlayTileKey& key, uintptr_t blk, uint32_t gen, uint64_t tick) {
        s.occupied = true;
        s.allBlank = false;
        s.key = key;
        s.pagedBlock = blk;
        s.gen = gen;
        s.lastUseTick = tick;
        keyMap_[key] = s.index;
        if (blk) ++blockRefCount_[blk];
        ++occupiedCount_;
    }

    void UnindexSlot(UnderlayTileSlot& s) noexcept {
        if (!s.occupied) return;
        keyMap_.erase(s.key);
        if (s.pagedBlock) {
            auto it = blockRefCount_.find(s.pagedBlock);
            if (it != blockRefCount_.end()) {
                if (it->second <= 1u) blockRefCount_.erase(it);
                else --it->second;
            }
        }
        s.occupied = false;
        s.allBlank = false;
        s.key = {};
        s.pagedBlock = 0;
        s.gen = 0;
        if (occupiedCount_ > 0) --occupiedCount_;
    }

    PoolConfig config_{};
    uint64_t slotStridePixels_ = 0;
    std::vector<UnderlayTileSlot> slots_;
    std::unordered_map<UnderlayTileKey, uint32_t, UnderlayTileKeyHash> keyMap_;
    std::unordered_map<uintptr_t, uint32_t> blockRefCount_;
    uint32_t occupiedCount_ = 0;
    uint64_t useClock_ = 0;
};

} // namespace BrushLabVram
