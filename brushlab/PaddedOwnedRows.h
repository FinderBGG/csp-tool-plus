#pragma once

#include "OwnedBrushCommand.h"
#include <array>
#include <emmintrin.h>

namespace BrushLabOwned { class CpuPool; }

namespace BrushComputeNext {
using namespace BrushLabOwned;

// Bound to immutable copied resources. One transparent texel on every edge
// gives the ordinary out-of-range sample its exact value (zero contribution).
class PaddedTip {
    std::weak_ptr<const Resources> owner_;
    uint32_t width_, height_;
    std::vector<uint16_t> cells_;
    int activeGray_ = -1;
    // Pure width descriptor; never retains a paper pointer or row state.
    BrushRow::Modulo paperWidth_;

    static bool WithinHalo(int32_t origin, int32_t step, uint32_t last, uint32_t size) noexcept {
        const int64_t end = int64_t(origin) + int64_t(step) * last;
        const int64_t ceiling = (int64_t(size) + 1) * 32768;
        return origin >= -32768 && origin < ceiling && end >= -32768 && end < ceiling;
    }

public:
    explicit PaddedTip(const Command& command)
        : owner_(command.Source()), width_(command.Rows().front().geometry[2]),
          height_(command.Rows().front().geometry[3]),
          cells_(size_t(width_ + 2) * (height_ + 2), 0) {
        paperWidth_.Init(uint32_t(command.Rows().front().paper[0]));
        const auto& source = command.Source()->Input().tip;
        for (uint32_t y = 0; y < height_; ++y) {
            for (uint32_t x = 0; x < width_; ++x) {
                const auto value = source[size_t(y) * width_ + x];
                cells_[size_t(y + 1) * Stride() + x + 1] = static_cast<uint16_t>(value);
                if ((value & 255) && activeGray_ != -2) {
                    const int gray = int(value >> 8);
                    if (activeGray_ == -1) activeGray_ = gray;
                    else if (activeGray_ != gray) activeGray_ = -2;
                }
            }
        }
    }
    uint32_t Stride() const noexcept { return width_ + 2; }
    int ActiveGray() const noexcept { return activeGray_; }
    const BrushRow::Modulo& PaperWidth() const noexcept { return paperWidth_; }
    const uint16_t* Data() const noexcept { return cells_.data(); }
    bool Matches(const Command& c) const noexcept {
        // Compare the control blocks. A cache entry cannot keep a previous
        // paper plane alive, or accidentally match a recycled raw address.
        return !owner_.owner_before(c.Source()) && !c.Source().owner_before(owner_);
    }
    bool SameShape(const Row& r) const noexcept {
        return width_ == r.geometry[2] && height_ == r.geometry[3];
    }

    bool Covers(const Row& r) const noexcept {
        if (r.flags[0] || r.flags[1] || width_ > 8192 || height_ > 8192 || !SameShape(r))
            return false;
        // The two origins describe lanes at n=0,1,2,...,2*count-1.
        // Both ends fit the signed interval, so every intervening linear step
        // is in bounds and none can wrap a 32-bit signed coordinate.
        const uint32_t last = 2 * r.geometry[1] - 1;
        return WithinHalo(r.origin[0], r.step[0], last, width_)
            && WithinHalo(r.origin[1], r.step[1], last, height_)
            && WithinHalo(r.origin[2], r.step[2], last, width_)
            && WithinHalo(r.origin[3], r.step[3], last, height_);
    }
};

// Axis-aligned paper transforms hit every recorded row. Compute the
// nonvarying y remainder once. A signed x wrap inside a row still goes to
// the original kernel, which evaluates each coordinate independently.
struct PaperRow {
    uint64_t u, du;
    BrushRow::Modulo width;
    const uint32_t* data;

    __forceinline PaperRow(const KernelInput& input, const Row& r, const BrushRow::Modulo* cachedWidth) noexcept {
        const auto x = BrushRow::Signed(uint32_t(r.location[0]) + uint32_t(r.paper[2]));
        const auto y = BrushRow::Signed(uint32_t(r.location[1]) + uint32_t(r.paper[3]));
        du = uint64_t(r.affine[0]) | (uint64_t(r.affine[1]) << 32);
        u = uint64_t(int64_t(x)) * du;
        const auto v = uint64_t(int64_t(y)) * du;
        int32_t yy = BrushRow::Signed(uint32_t(v >> 32)) % r.paper[1];
        if (yy < 0) yy += r.paper[1];
        data = input.paper.data() + size_t(yy) * r.paper[0];
        // Resource identity does not prove the current width/height factorization.
        // Reuse only the width scalar; height, row pointer and phase stay per-row.
        width.divisor = uint32_t(r.paper[0]);
        if (cachedWidth && cachedWidth->divisor == width.divisor) width.reciprocal = cachedWidth->reciprocal;
        else width.Init(width.divisor);
    }
    static bool Covers(const Row& r) noexcept {
        const auto x = BrushRow::Signed(uint32_t(r.location[0]) + uint32_t(r.paper[2]));
        return r.ink[3] && !r.affine[2] && !r.affine[3]
            && int64_t(x) + r.geometry[1] - 1 <= INT32_MAX;
    }
    uint32_t Apply(const Row& r, uint32_t coverage) const noexcept {
        auto gray = data[width.Apply(BrushRow::Signed(uint32_t(u >> 32)))];
        if (r.colors[3]) gray = 255 - gray;
        const auto strength = r.colors[2];
        const auto density = uint32_t(BrushRow::Signed((((gray * 257) + 1) >> 1) * strength) >> 10);
        const auto value = BrushRow::Signed(uint32_t(BrushRow::Signed(coverage * (strength + 1024)) >> 10) - density);
        const int32_t nonnegative = value < 0 ? 0 : value;
        return uint32_t(nonnegative > 32768 ? 32768 : nonnegative);
    }
};

// Four independent fixed-point cursors. Coordinates past either end of the
// legal row are never dereferenced. Unsigned step increments preserve wrapping.
struct Samples {
    uint32_t x[4], y[4], dx[4], dy[4];

    explicit Samples(const Row& r) noexcept {
        for (unsigned lane = 0; lane < 4; ++lane) {
            const unsigned p = lane & 2;
            x[lane] = Advance(r.origin[p], r.step[p], lane & 1);
            y[lane] = Advance(r.origin[p+1], r.step[p+1], lane & 1);
            dx[lane] = 2u * uint32_t(r.step[p]);
            dy[lane] = 2u * uint32_t(r.step[p+1]);
        }
    }
    template<bool ConstantGray>
    uint32_t Take(const uint16_t* const data, const __m128i packedStride, uint32_t& gray) noexcept {
        uint32_t alpha = 0, graySum = 0, active = 0;
        if constexpr (!ConstantGray) {
            // Existing Covers proves sampled x/y+1 in 0..4097 and stride<=4098.
            // Signed16 packing cannot saturate; PMADDWD yields exact indices.
            // Four scalar texel reads remain ordered within this output pixel.
            const auto rawX = _mm_loadu_si128(reinterpret_cast<const __m128i*>(x));
            const auto rawY = _mm_loadu_si128(reinterpret_cast<const __m128i*>(y));
            const auto ones = _mm_set1_epi32(1);
            const auto xx = _mm_add_epi32(_mm_srai_epi32(rawX, 15), ones);
            const auto yy = _mm_add_epi32(_mm_srai_epi32(rawY, 15), ones);
            const auto xy = _mm_packs_epi32(_mm_unpacklo_epi32(xx, yy), _mm_unpackhi_epi32(xx, yy));
            auto offsets = _mm_madd_epi16(xy, packedStride);
            for (unsigned lane = 0; lane < 4; ++lane) {
                const auto v = data[uint32_t(_mm_cvtsi128_si32(offsets))];
                offsets = _mm_srli_si128(offsets, 4);
                const auto a = v & 255;
                alpha += a;
                if (a) { graySum += v >> 8; ++active; }
            }
            // Same modulo-2^32 final cursor advance; no next output is read.
            _mm_storeu_si128(reinterpret_cast<__m128i*>(x), _mm_add_epi32(rawX, _mm_loadu_si128(reinterpret_cast<const __m128i*>(dx))));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(y), _mm_add_epi32(rawY, _mm_loadu_si128(reinterpret_cast<const __m128i*>(dy))));
        } else {
            // Existing Covers proves sampled x/y+1 in 0..4097 and stride<=4098.
            // Signed16 packing cannot saturate; PMADDWD yields exact indices.
            // Four scalar texel reads remain ordered within this output pixel.
            const auto rawX = _mm_loadu_si128(reinterpret_cast<const __m128i*>(x));
            const auto rawY = _mm_loadu_si128(reinterpret_cast<const __m128i*>(y));
            const auto ones = _mm_set1_epi32(1);
            const auto xx = _mm_add_epi32(_mm_srai_epi32(rawX, 15), ones);
            const auto yy = _mm_add_epi32(_mm_srai_epi32(rawY, 15), ones);
            const auto xy = _mm_packs_epi32(_mm_unpacklo_epi32(xx, yy), _mm_unpackhi_epi32(xx, yy));
            auto offsets = _mm_madd_epi16(xy, packedStride);
            for (unsigned lane = 0; lane < 4; ++lane) {
                const auto v = data[uint32_t(_mm_cvtsi128_si32(offsets))];
                offsets = _mm_srli_si128(offsets, 4);
                const auto a = v & 255;
                alpha += a;
            }
            // Same modulo-2^32 final cursor advance; no next output is read.
            _mm_storeu_si128(reinterpret_cast<__m128i*>(x), _mm_add_epi32(rawX, _mm_loadu_si128(reinterpret_cast<const __m128i*>(dx))));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(y), _mm_add_epi32(rawY, _mm_loadu_si128(reinterpret_cast<const __m128i*>(dy))));
        }
        if constexpr (!ConstantGray) {
            // Exactly four uint16 texels: active is 0..4 and graySum is
            // 0..255*active (zero when inactive). This bounded reciprocal
            // computes floor(graySum/active), including inactive -> zero;
            // it is not a general uint32 division replacement.
            static constexpr uint32_t reciprocal[5] = {0, 65536, 32768, 21846, 16384};
            gray = (graySum * reciprocal[active]) >> 16;
        }
        return alpha;
    }
    // Compatibility entry; the production row passes its immutable borrowed
    // address values once. No ownership or coverage proof is retained here.
    template<bool ConstantGray>
    uint32_t Take(const PaddedTip& tip, uint32_t& gray) noexcept {
        return Take<ConstantGray>(tip.Data(),
            _mm_set1_epi32(int((tip.Stride() << 16) | 1u)), gray);
    }
};

// Endpoints belong to the immutable validated row. Select once per row,
// independently of whether sampled tip gray is constant.
inline bool HasGraySourceEndpoints(const Row& r) noexcept {
    return r.colors[0] == (r.colors[0] & 255u) * 0x010101u &&
           r.colors[1] == (r.colors[1] & 255u) * 0x010101u;
}
inline uint32_t GraySourceColor(uint32_t a, uint32_t b, uint32_t weight) noexcept {
    const uint32_t value = ((((a & 255u) * (32768u - weight) +
        (b & 255u) * weight + 16384u) >> 15) & 255u);
    return value | (value << 8) | (value << 16);
}

template<bool ConstantGray, bool GrayEndpoints = false, bool FullTargetPositive = false>
inline void ComputePadded(const PaddedTip& tip, const KernelInput& input, const Row& r,
                          const Pixel* before, Pixel* after) noexcept {
    static_assert(!FullTargetPositive || (!ConstantGray && GrayEndpoints), "Narrow full-target specialization");
    // MatchedRows has already checked the current row. The caller holds tip
    // throughout this synchronous row; these values never escape the row.
    const auto* const sampleData = tip.Data();
    const auto packedStride = _mm_set1_epi32(int((tip.Stride() << 16) | 1u));
    Samples samples(r);
    // All templates reuse the descriptor only after the constructor checks current row width.
    PaperRow paper(input, r, &tip.PaperWidth());
    uint32_t gray = ConstantGray ? uint32_t(tip.ActiveGray()) : 0;
    const uint32_t constantColor = ConstantGray ? Mix(r.colors[0], r.colors[1], (gray*257+1)>>1) : 0;
    const bool separateOutput = before != after;
    for (uint32_t x = 0; x < r.geometry[1]; ++x, paper.u += paper.du) {
        // An exclusive working row already holds the exact before pixels.
        uint32_t coverage = static_cast<uint32_t>((uint64_t(samples.Take<ConstantGray>(sampleData, packedStride, gray) * r.ink[0]) * 0x80808081ull) >> 41);
        if (!coverage) { if (separateOutput) after[x] = before[x]; continue; }
        coverage = paper.Apply(r, coverage);
        if constexpr (FullTargetPositive) {
            // The private row dispatch proves target=32768 and non-maximum mode.
            // PaperRow clamps coverage, so alpha=coverage without scaling/capping.
            const auto alpha = coverage;
            auto prior = before[x].alpha;
            if (!alpha) { if (separateOutput) after[x] = before[x]; continue; }
            const uint32_t weight = (gray*257+1)>>1;
            auto color = GraySourceColor(r.colors[0], r.colors[1], weight);
            if (!prior || alpha == 32768) prior = alpha;
            else {
                if (prior < 32768) prior += ((32768 - prior) * coverage) >> 15;
                // Form the numerator only where the original final blend needs it.
                if (prior != alpha) color = Mix(before[x].rgb, color, (coverage << 15)/prior);
            }
            after[x] = {prior, (before[x].rgb & 0xff000000u) | (color & 0xffffffu)};
        } else {
            const auto scaled = (std::min)(r.ink[1] * coverage, 0x40000000u);
            const auto alpha = scaled >> 15;
            auto prior = before[x].alpha;
            if (!alpha || (r.ink[2] && alpha <= prior)) { if (separateOutput) after[x] = before[x]; continue; }
            auto color = constantColor;
            if constexpr (!ConstantGray) {
                const uint32_t weight = (gray*257+1)>>1;
                if constexpr (GrayEndpoints) color = GraySourceColor(r.colors[0], r.colors[1], weight);
                else color = Mix(r.colors[0], r.colors[1], weight);
            }
            if (r.ink[2] || !prior || alpha == 32768) prior = alpha;
            else {
                if (prior < r.ink[1]) prior += ((r.ink[1] - prior) * coverage) >> 15;
                if (prior != alpha) color = Mix(before[x].rgb, color, scaled/prior);
            }
            after[x] = {prior, (before[x].rgb & 0xff000000u) | (color & 0xffffffu)};
        }
    }
}

// Only CpuPool may use the matched-resource entry after its final local tip
// is fixed for a chunk. The public entry below always checks resource identity.
class MatchedRows {
    friend class BrushLabOwned::CpuPool;
    friend bool ComputeOne(const Command&, size_t, const PaddedTip*, std::vector<Pixel>&) noexcept;
    static bool ComputeOne(const Command& c, size_t i, const PaddedTip& tip,
                           std::vector<Pixel>& output) noexcept {
    const auto& row = c.Rows()[i];
    if (!tip.Covers(row) || !PaperRow::Covers(row)) {
        ComputeRows(c, i, i+1, output);
        return false;
    }
    auto* before = c.Before().data() + row.geometry[0];
    auto* after = output.data() + row.geometry[0];
    const auto input = c.Source()->Input();
    if (tip.ActiveGray() >= 0) ComputePadded<true>(tip, input, row, before, after);
    else if (HasGraySourceEndpoints(row)) {
        if (row.ink[1] == 32768 && !row.ink[2]) ComputePadded<false, true, true>(tip, input, row, before, after);
        else ComputePadded<false, true>(tip, input, row, before, after);
    }
    else ComputePadded<false>(tip, input, row, before, after);
    return true;
}
};

inline bool ComputeOne(const Command& c, size_t i, const PaddedTip* tip, std::vector<Pixel>& output) noexcept {
    if (!tip || !tip->Matches(c)) {
        ComputeRows(c, i, i+1, output);
        return false;
    }
    return MatchedRows::ComputeOne(c, i, *tip, output);
}
inline size_t Compute(const Command& c, const PaddedTip& tip, std::vector<Pixel>& output) {
    if (output.size() != c.Pixels()) throw std::invalid_argument("output size");
    size_t accepted = 0;
    for (size_t i = 0; i < c.Rows().size(); ++i) accepted += ComputeOne(c, i, &tip, output);
    return accepted;
}
}
