#pragma once
#include "OwnedBrushMath.h"
#include "OwnedPixelAlpha.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <stdexcept>

namespace BrushLabOwned {

struct GpuPixelCopyStats {
    size_t reusedPixels = 0;
    size_t skippedPixels = 0;
};

class Command;

class GpuSnapshotPixels {
    friend class Command;
    static constexpr size_t Block = 16;
    static constexpr size_t MaxPixels = 65536;
    std::array<uint64_t, MaxPixels / (Block * 64)> zeroBlocks_{};

    template<bool Copy>
    static bool ReadBlock(const Pixel* source, Pixel* target, bool previouslyZero, size_t& skipped,
                          __m128i& observed) noexcept {
        __m128i words[Block / 2];
        auto combined = _mm_setzero_si128();
        for (size_t i = 0; i < Block / 2; ++i) {
            words[i] = _mm_loadu_si128(reinterpret_cast<const __m128i*>(source + 2*i));
            combined = _mm_or_si128(combined, words[i]);
        }
        observed = _mm_or_si128(observed, combined);
        const bool empty = _mm_movemask_epi8(_mm_cmpeq_epi8(combined, _mm_setzero_si128())) == 0xffff;
        if constexpr (Copy) {
            if (empty && previouslyZero) {
                skipped += Block;
            } else {
                for (size_t i = 0; i < Block / 2; ++i)
                    _mm_storeu_si128(reinterpret_cast<__m128i*>(target + 2*i), words[i]);
            }
        }
        return empty;
    }

    std::vector<Pixel> pixels;

    // Only the last owner can return this storage. A failed capture destroys it.
    // Bits outside the retained live prefix are never used as evidence of a zero.
    GpuPixelCopyStats Capture(const std::vector<Pixel>& source) {
        static_assert(sizeof(Pixel) == 8 && offsetof(Pixel,alpha) == 0 && offsetof(Pixel,rgb) == 4);
        if (source.empty() || source.size() > MaxPixels)
            throw std::invalid_argument("GPU snapshot pixel count");
        GpuPixelCopyStats work;
        const size_t count = source.size();
        if (pixels.capacity() < count) {
            std::vector<Pixel>(source).swap(pixels);
        } else {
            work.reusedPixels = (std::min)(pixels.size(),count) / Block * Block;
            pixels.resize(work.reusedPixels);
            pixels.insert(pixels.end(), source.begin()+work.reusedPixels, source.end());
        }
        auto observed = _mm_setzero_si128();
        const size_t blocks = count / Block;
        const size_t retained = work.reusedPixels / Block;
        for (size_t word = 0; word * 64 < blocks; ++word) {
            const size_t start = word * 64;
            const size_t end = (std::min)(blocks,start+64);
            const uint64_t previous = zeroBlocks_[word];
            uint64_t next = 0;
            size_t b = start;
            for (; b < (std::min)(end,retained); ++b) {
                const uint64_t bit = uint64_t{1} << (b-start);
                if (ReadBlock<true>(source.data()+b*Block, pixels.data()+b*Block,
                                    (previous & bit)!=0, work.skippedPixels, observed))
                    next |= bit;
            }
            for (; b < end; ++b) {
                if (ReadBlock<false>(pixels.data()+b*Block,nullptr,false,work.skippedPixels,observed))
                    next |= uint64_t{1} << (b-start);
            }
            zeroBlocks_[word] = next;
        }
        const auto invalid = _mm_and_si128(observed,_mm_set_epi32(0,-65536,0,-65536));
        const size_t tail = blocks * Block;
        if (_mm_movemask_epi8(_mm_cmpeq_epi32(invalid,_mm_setzero_si128())) != 0xffff ||
            !BrushLabPixelAlpha::Valid(pixels.data()+tail,count-tail))
            throw std::invalid_argument("before alpha");
        return work;
    }
};

// One slot per capture session. Taking the slot transfers exclusive ownership.
// A detached worker can only release storage into its original session's pool.
class GpuSnapshotPixelPool {
    friend class Command;
    std::atomic<GpuSnapshotPixels*> spare_{nullptr};
public:
    ~GpuSnapshotPixelPool() { delete spare_.load(std::memory_order_relaxed); }
private:
    std::unique_ptr<GpuSnapshotPixels> Take() {
        std::unique_ptr<GpuSnapshotPixels> result(spare_.exchange(nullptr,std::memory_order_acq_rel));
        if (!result) result = std::make_unique<GpuSnapshotPixels>();
        return result;
    }
    void Return(std::unique_ptr<GpuSnapshotPixels> result) noexcept {
        delete spare_.exchange(result.release(),std::memory_order_acq_rel);
    }
};
}

