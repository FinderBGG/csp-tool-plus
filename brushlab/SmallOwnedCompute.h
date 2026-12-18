#pragma once
#include "region_tail_legacy/BrushGpuOwnedBatch.h"
#include "RegionTailTelemetry.h"
#include "SharedGpuScope.h"
#include "TipInterior.h"
#include "OwnedPixelAlpha.h"
#include "FixedPaperLayout.h"
#include <atomic>
#include <emmintrin.h>
#include <functional>
#include <utility>
#include <type_traits>

namespace BrushLabSmallOwned {
using Job=BrushGpuCompute::Job;
using Pixel=BrushGpuCompute::Pixel;
using Calculator=std::function<bool(const Job&,std::vector<Pixel>&)>;

// This counter describes completed small-row calculations, before native publication.
inline std::atomic<uint64_t> sampledAxisPaperRows{0};

struct SourceColorSample {
    size_t covered=0, direct=0, sampledRows=0, commonPaperRows=0, fixedCoordinateRows=0;
    size_t eligibleRows{}, eligiblePixels{}, interiorRows{}, interiorPixels{};
    void operator()(bool firstColor) noexcept {
        ++covered;
        direct+=firstColor;
    }
};
struct SourceColorTotals {
    std::atomic<uint64_t> finishedBatches{0}, covered{0}, direct{0}, sampledRows{0}, commonPaperRows{0}, fixedCoordinateRows{0};
    std::atomic<uint64_t> eligibleRows{0}, eligiblePixels{0}, interiorRows{0}, interiorPixels{0};
    void Record(const SourceColorSample& sample) noexcept {
        covered.fetch_add(sample.covered,std::memory_order_relaxed);
        direct.fetch_add(sample.direct,std::memory_order_relaxed);
        sampledRows.fetch_add(sample.sampledRows,std::memory_order_relaxed);
        commonPaperRows.fetch_add(sample.commonPaperRows,std::memory_order_relaxed);
        fixedCoordinateRows.fetch_add(sample.fixedCoordinateRows,std::memory_order_relaxed);
        eligibleRows.fetch_add(sample.eligibleRows,std::memory_order_relaxed);
        eligiblePixels.fetch_add(sample.eligiblePixels,std::memory_order_relaxed);
        interiorRows.fetch_add(sample.interiorRows,std::memory_order_relaxed);
        interiorPixels.fetch_add(sample.interiorPixels,std::memory_order_relaxed);
        finishedBatches.fetch_add(1,std::memory_order_relaxed);
    }
};
inline SourceColorTotals sourceColors;

// With dv == 0 every covered pixel reads the same paper row. The first sample
// prepares that row and its width divisor. Blank rows do neither operation.
template<bool FixedLayout>
class AxisPaperSamplerImpl {
    const Job& job_;
    const BrushGpuCompute::Row& row_;
    const uint64_t du_;
    const uint32_t xOrigin_;
    const uint32_t* pixels_ = nullptr;
    BrushLabR67Row::Modulo width_;
    static constexpr int32_t CommonPaperSize = 200;

    // Exact signed high word of (coordinate * 2.5 in 32.32), followed by positive modulo 200.
    static uint32_t FixedIndex(uint32_t coordinate) noexcept {
        const uint32_t half = (coordinate >> 1) | (coordinate & 0x80000000u);
        const int32_t scaled = BrushLabR67Row::Signed((coordinate << 1) + half);
        const int32_t at = scaled % CommonPaperSize;
        return uint32_t(at < 0 ? at + CommonPaperSize : at);
    }

    template<bool CommonSize>
    void LocateRow(int32_t coordinate) noexcept {
        const int32_t width = CommonSize ? CommonPaperSize : row_.paper[0];
        const int32_t height = CommonSize ? CommonPaperSize : row_.paper[1];
        int32_t y = coordinate % height;
        if (y < 0) y += height;
        width_.Init(uint32_t(width));
        pixels_ = job_.paper.data() + size_t(y) * width_.divisor;
    }

public:
    static constexpr bool UsesFixedCoordinates = FixedLayout;
    bool HasCommonSize() const noexcept {
        return row_.paper[0] == CommonPaperSize && row_.paper[1] == CommonPaperSize;
    }
    AxisPaperSamplerImpl(const Job& job,const BrushGpuCompute::Row& row) noexcept
        : job_(job), row_(row), du_(uint64_t(row.affine[0]) | (uint64_t(row.affine[1]) << 32)),
          xOrigin_(uint32_t(row.location[0]) + uint32_t(row.paper[2])) {}

    uint32_t operator()(size_t x) noexcept {
        if constexpr (FixedLayout) {
            if (!pixels_) {
                const uint32_t y = uint32_t(row_.location[1]) + uint32_t(row_.paper[3]);
                pixels_ = job_.paper.data() + FixedIndex(y) * CommonPaperSize;
            }
            return pixels_[FixedIndex(xOrigin_ + uint32_t(x))];
        } else {
            if (!pixels_) {
                const int32_t py = BrushLabR67Row::Signed(uint32_t(row_.location[1]) + uint32_t(row_.paper[3]));
                const uint64_t v = du_ * uint64_t(int64_t(py));
                const int32_t coordinate = BrushLabR67Row::Signed(uint32_t(v >> 32));
                if (HasCommonSize()) LocateRow<true>(coordinate);
                else LocateRow<false>(coordinate);
            }
            // Apply the original 32-bit wrap before sign extension, including a
            // wrap in the middle of a row or a gap between nonzero tip samples.
            const int32_t px = BrushLabR67Row::Signed(xOrigin_ + uint32_t(x));
            const uint64_t u = du_ * uint64_t(int64_t(px));
            return pixels_[width_.Apply(BrushLabR67Row::Signed(uint32_t(u >> 32)))];
        }
    }

    bool Used() const noexcept { return pixels_ != nullptr; }
};

using AxisPaperSampler = AxisPaperSamplerImpl<false>;

// This synchronous path borrows only the current Batch's already-owned Job.
// No native resource, worker request or Job pointer survives this invocation.
inline bool Valid(const Job& job) noexcept {
    const auto count=job.before.size();
    if(!count||count>=4096||job.rows.empty()||job.rows.size()>256||
       job.tip.empty()||job.paper.empty()||job.tip.size()>4*1024*1024||job.paper.size()>4*1024*1024)return false;
    size_t next=0;
    for(const auto& row:job.rows){
        if(!BrushOwnedBatch::Valid(job,row)||row.geometry[0]!=next||
           row.geometry[1]>count-next)return false;
        next+=row.geometry[1];
    }
    if(next!=count)return false;
    return BrushLabPixelAlpha::Valid(job.before.data(),count);
}
struct IgnoreInteriorTaps {
    void Madd(unsigned) const noexcept {}
    void WideFallback() const noexcept {}
};

// Deduplicate the four tip taps across a certified interior span. TipInterior::Find
// guarantees every admitted sample satisfies 0 <= x < min(tipW,65536) and
// 0 <= y < min(tipH,65536) without 32-bit coordinate wrap. When both extents fit
// signed 16 bits, _mm_madd_epi16 computes all four linear texel indices directly
// and each distinct texel in a pixel is read at most once.
template<class ReadPaper, class ObserveColor, class ObserveTaps = IgnoreInteriorTaps>
inline void ComputeInteriorSpan(const Job& job,const BrushGpuCompute::Row& row,size_t start,
                                BrushTipInterior::Span interior,std::vector<Pixel>& output,
                                ReadPaper& paper,ObserveColor& observeColor,
                                ObserveTaps& observeTaps) noexcept {
    const uint32_t* const tip = job.tip.data();
    const Pixel* const before = job.before.data() + start;
    Pixel* const out = output.data() + start;
    const uint32_t tipW = row.geometry[2], tipH = row.geometry[3];
    if (tipW > 32767u || tipH > 32767u) {
        for (size_t x = interior.first; x < interior.end; ++x) {
            observeTaps.WideFallback();
            out[x] = BrushOwnedBatch::ComputePixelWithPaper<true>(job,row,x,before[x],paper,observeColor);
        }
        return;
    }

    const uint32_t first2 = uint32_t(2u * interior.first);
    const uint32_t u0 = BrushOwnedBatch::Advance(row.origin[0],row.step[0],first2);
    const uint32_t v0 = BrushOwnedBatch::Advance(row.origin[1],row.step[1],first2);
    const uint32_t u2 = BrushOwnedBatch::Advance(row.origin[2],row.step[2],first2);
    const uint32_t v2 = BrushOwnedBatch::Advance(row.origin[3],row.step[3],first2);
    const uint32_t s0 = uint32_t(row.step[0]), s1 = uint32_t(row.step[1]);
    const uint32_t s2 = uint32_t(row.step[2]), s3 = uint32_t(row.step[3]);

    using BrushLabR67Row::Signed;
    __m128i ux = _mm_set_epi32(Signed(u2 + s2), Signed(u2), Signed(u0 + s0), Signed(u0));
    __m128i uy = _mm_set_epi32(Signed(v2 + s3), Signed(v2), Signed(v0 + s1), Signed(v0));
    const __m128i dux = _mm_set_epi32(Signed(s2 * 2u), Signed(s2 * 2u), Signed(s0 * 2u), Signed(s0 * 2u));
    const __m128i duy = _mm_set_epi32(Signed(s3 * 2u), Signed(s3 * 2u), Signed(s1 * 2u), Signed(s1 * 2u));
    const __m128i stride = _mm_set1_epi32(Signed((tipW << 16) | 1u));

    for (size_t x = interior.first; x < interior.end; ++x) {
        const __m128i tx = _mm_srai_epi32(ux, 15);
        const __m128i ty = _mm_srai_epi32(uy, 15);
        ux = _mm_add_epi32(ux, dux);
        uy = _mm_add_epi32(uy, duy);

        const __m128i idx = _mm_madd_epi16(_mm_or_si128(tx, _mm_slli_epi32(ty, 16)), stride);
        const int m0 = _mm_movemask_ps(_mm_castsi128_ps(_mm_cmpeq_epi32(idx, _mm_shuffle_epi32(idx, 0))));
        const uint64_t i01 = static_cast<uint64_t>(_mm_cvtsi128_si64(idx));
        const uint32_t i0 = uint32_t(i01);

        if (m0 == 15) {
            observeTaps.Madd(1u);
            out[x] = BrushOwnedBatch::ComputeSingleTexelWithPaper(row,x,before[x],tip[size_t(i0)],paper,observeColor);
            continue;
        }
        const uint32_t i1 = uint32_t(i01 >> 32);
        uint32_t secondIdx = i1, w0 = 0u;
        if (m0 == 13) {
            w0 = 3u;
        } else {
            const uint64_t i23 = static_cast<uint64_t>(_mm_cvtsi128_si64(_mm_srli_si128(idx, 8)));
            const uint32_t i2 = uint32_t(i23), i3 = uint32_t(i23 >> 32);
            if (m0 == 11) { secondIdx = i2; w0 = 3u; }
            else if (m0 == 7) { secondIdx = i3; w0 = 3u; }
            else if (m0 == 5 && i1 == i3) { w0 = 2u; }
            else if (m0 == 3 && i2 == i3) { secondIdx = i2; w0 = 2u; }
            else if (m0 == 1 && i1 == i2 && i1 == i3) { w0 = 1u; }
            else if (m0 == 9 && i1 == i2) { w0 = 2u; }
            else {
                // Three or four distinct texels: still read each unique texel once.
                uint32_t sum = 0, gray = 0, count = 0;
                unsigned reads = 1u;
                const uint32_t v0Tex = tip[size_t(i0)], a0 = v0Tex & 255u;
                const uint32_t wFirst = 1u + uint32_t((m0 >> 1) & 1) + uint32_t((m0 >> 2) & 1) + uint32_t((m0 >> 3) & 1);
                if (a0) { sum = a0 * wFirst; gray = ((v0Tex >> 8) & 255u) * wFirst; count = wFirst; }
                if (!(m0 & 2)) {
                    ++reads;
                    const uint32_t w1 = 1u + uint32_t(!(m0 & 4) && i1 == i2) + uint32_t(!(m0 & 8) && i1 == i3);
                    const uint32_t v1Tex = tip[size_t(i1)], a1 = v1Tex & 255u;
                    if (a1) { sum += a1 * w1; gray += ((v1Tex >> 8) & 255u) * w1; count += w1; }
                }
                if (!(m0 & 4) && i2 != i1) {
                    ++reads;
                    const uint32_t w2 = 1u + uint32_t(!(m0 & 8) && i2 == i3);
                    const uint32_t v2Tex = tip[size_t(i2)], a2 = v2Tex & 255u;
                    if (a2) { sum += a2 * w2; gray += ((v2Tex >> 8) & 255u) * w2; count += w2; }
                }
                if (!(m0 & 8) && i3 != i1 && i3 != i2) {
                    ++reads;
                    const uint32_t v3Tex = tip[size_t(i3)], a3 = v3Tex & 255u;
                    if (a3) { sum += a3; gray += (v3Tex >> 8) & 255u; ++count; }
                }
                observeTaps.Madd(reads);
                out[x] = sum ? BrushOwnedBatch::ComputePixelFromSumsWithPaper(row,x,before[x],sum,gray,count,paper,observeColor)
                             : before[x];
                continue;
            }
        }
        observeTaps.Madd(2u);
        out[x] = BrushOwnedBatch::ComputeTwoTexelsWithPaper(row,x,before[x],tip[size_t(i0)],w0,tip[size_t(secondIdx)],4u-w0,paper,observeColor);
    }
}

template<class ObserveColor, class ObserveTaps = IgnoreInteriorTaps>
inline bool ComputeWithPaperRows(const Job& job,std::vector<Pixel>& output,size_t& sampledRows,
                                 ObserveColor&& observeColor,ObserveTaps&& observeTaps = IgnoreInteriorTaps{}) {
    sampledRows = 0;
    if(!Valid(job))return false;
    // Allocation completes before computation; the native destinations remain
    // untouched until the original Region::Finish/Batch::Flush publishes them.
    output.resize(job.before.size());
    for(const auto& row:job.rows){
        const size_t start = row.geometry[0], count = row.geometry[1];
        if (count > 1 && row.ink[3] && !row.affine[2] && !row.affine[3]) {
            auto computeRow = [&](auto& paper) {
                const auto interior = BrushTipInterior::Find(row);
                size_t x = 0;
                for (; x < interior.first; ++x)
                    output[start+x] = BrushOwnedBatch::ComputePixelWithPaper(job,row,x,job.before[start+x],paper,observeColor);
                if (interior.first < interior.end) {
                    ComputeInteriorSpan(job,row,start,interior,output,paper,observeColor,observeTaps);
                    x = interior.end;
                }
                for (; x < count; ++x)
                    output[start+x] = BrushOwnedBatch::ComputePixelWithPaper(job,row,x,job.before[start+x],paper,observeColor);
                sampledRows += paper.Used();
                if constexpr (std::is_same_v<std::decay_t<ObserveColor>,SourceColorSample>) {
                    ++observeColor.eligibleRows;
                    observeColor.eligiblePixels += count;
                    observeColor.interiorRows += interior.end != interior.first;
                    observeColor.interiorPixels += interior.end - interior.first;
                    if (paper.Used()) {
                        ++observeColor.sampledRows;
                        observeColor.commonPaperRows += paper.HasCommonSize();
                        observeColor.fixedCoordinateRows += paper.UsesFixedCoordinates;
                    }
                }
            };
            if (BrushLabFixedPaper::Matches(row)) {
                AxisPaperSamplerImpl<true> paper(job,row);
                computeRow(paper);
            } else {
                AxisPaperSampler paper(job,row);
                computeRow(paper);
            }
        } else if (count > 1 && !row.ink[3]) {
            // Untextured rows still deduplicate interior 4-taps while keeping
            // R219's axis-paper SourceColorSample counters untouched.
            BrushOwnedBatch::NoPaper noPaper;
            BrushOwnedBatch::IgnoreSourceColor ignoreColor;
            const auto interior = BrushTipInterior::Find(row);
            size_t x = 0;
            for (; x < interior.first; ++x)
                output[start+x] = BrushOwnedBatch::ComputePixelWithPaper(job,row,x,job.before[start+x],noPaper,ignoreColor);
            if (interior.first < interior.end) {
                ComputeInteriorSpan(job,row,start,interior,output,noPaper,ignoreColor,observeTaps);
                x = interior.end;
            }
            for (; x < count; ++x)
                output[start+x] = BrushOwnedBatch::ComputePixelWithPaper(job,row,x,job.before[start+x],noPaper,ignoreColor);
        } else {
            for (size_t x = 0; x < count; ++x)
                output[start+x] = BrushOwnedBatch::ComputePixel(job,row,x,job.before[start+x]);
        }
    }
    return true;
}
inline bool ComputeWithPaperRows(const Job& job,std::vector<Pixel>& output,size_t& sampledRows) {
    return ComputeWithPaperRows(job,output,sampledRows,BrushOwnedBatch::IgnoreSourceColor{});
}
inline bool Compute(const Job& job,std::vector<Pixel>& output) {
    size_t sampledRows = 0;
    return ComputeWithPaperRows(job,output,sampledRows);
}
// The private callable follows the original region's calculator lifetime.
struct OwnedCalculator {
    Calculator original;
    uint64_t region;
    const BrushOwnedBatch::Batch* owner;
    BrushDestinationBounds::Bounds destinations;
    BrushPaperSource::Binding paper;

    bool operator()(const Job& job, std::vector<Pixel>& output) const {
        const bool enabled = BrushLabRegionTailDetail::Enabled();
        const bool ownJob=enabled && owner && owner->Owns(job);
        BrushLabSharedGpu::RegionScope scope(enabled ? region : 0,ownJob ? &job : nullptr,
                                             ownJob ? &paper : nullptr,owner);
        if(!enabled)return original(job,output);
        // Do not catch original exceptions here: the original Finish owns that
        // fallback decision, including its NativeReference failure semantics.
        if(original(job,output))return true;
        if(!BrushLabRegionTailDetail::Enabled()||job.before.empty()||job.before.size()>=4096)return false;
        const DWORD error=GetLastError();
        struct Restore {DWORD value;~Restore(){SetLastError(value);}} restore{error};
        BrushLabRegionTailDetail::SmallCpuResult(0,0);
        try {
            size_t sampledRows = 0;
            // Count covered axis-paper pixels for one out of 64 owned small jobs on
            // this thread. Unobserved jobs instantiate the empty observer outside the loop.
            static thread_local unsigned sampleIndex=0;
            const bool selected=(sampleIndex++ & 63u)==0;
            SourceColorSample sample;
            const bool calculated=selected ? ComputeWithPaperRows(job,output,sampledRows,sample)
                                           : ComputeWithPaperRows(job,output,sampledRows);
            if(!calculated||!BrushLabRegionTailDetail::Enabled()){
                BrushLabRegionTailDetail::SmallCpuResult(2,0);return false;
            }
            if (selected) sourceColors.Record(sample);
            if (sampledRows) sampledAxisPaperRows.fetch_add(sampledRows,std::memory_order_relaxed);
            BrushLabRegionTailDetail::SmallCpuResult(1,job.before.size());return true;
        }catch(...){
            BrushLabRegionTailDetail::SmallCpuResult(3,0);return false;
        }
    }
};

inline Calculator Wrap(Calculator original,const BrushOwnedBatch::Batch* owner=nullptr,
                       BrushPaperSource::Binding paper={}) {
    return OwnedCalculator{std::move(original),BrushLabSharedGpu::RegionScope::New(),owner,{},std::move(paper)};
}
}
