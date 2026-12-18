#pragma once
#include <cstddef>
#include <cstdint>
#include <type_traits>

// Offline candidate only. This is a synthetic, fully owned capacity-preparation
// job, not a user stroke or a cached result. It must run on the same worker and
// Device that will later receive real jobs. No thread or GPU call occurs here.
namespace BrushGpuCapacityPreparation {
inline constexpr uint32_t RowCount = 256;
inline constexpr uint32_t PixelsPerRow = 64;
inline constexpr uint32_t PixelCount = RowCount * PixelsPerRow;
inline constexpr uint32_t TipWidth = 128;
inline constexpr uint32_t TipHeight = 128;
inline constexpr uint32_t PaperWidth = 256;
inline constexpr uint32_t PaperHeight = 256;
static_assert(PixelCount == 16384);

template<class Job> Job Build() {
    Job job;
    using Row = typename decltype(job.rows)::value_type;
    using Pixel = typename decltype(job.before)::value_type;
    using TipValue = typename decltype(job.tip)::value_type;
    using PaperValue = typename decltype(job.paper)::value_type;
    static_assert(sizeof(Row) == 144 && sizeof(Pixel) == 8, "Exact owned row/pixel ABI required");
    static_assert(std::is_same_v<TipValue, uint32_t> && std::is_same_v<PaperValue, uint32_t> &&
                  sizeof(TipValue) == 4, "Owned uint32 source planes required");
    job.tip.resize(TipWidth * TipHeight);
    job.paper.resize(PaperWidth * PaperHeight);
    job.rows.resize(RowCount);
    job.before.resize(PixelCount);

    // Preserve the deterministic input patterns of the exact R67 WarmJob.
    // Every source element and before pixel is initialized independently of
    // any archived job, expected after-image, or native source pointer.
    for (std::size_t i = 0; i < job.tip.size(); ++i)
        job.tip[i] = uint32_t((i * 13 + 1) & 255) |
                     (uint32_t((i * 17 + 9) & 255) << 8);
    for (std::size_t i = 0; i < job.paper.size(); ++i)
        job.paper[i] = uint32_t(i * 7) & 255;
    for (std::size_t i = 0; i < job.before.size(); ++i)
        job.before[i] = {uint32_t((i * 137) % 65536), uint32_t(i * 1234567)};

    for (uint32_t y = 0; y < RowCount; ++y) {
        auto& row = job.rows[y]; // value-initialized, including unused fields
        row.geometry[0] = y * PixelsPerRow;
        row.geometry[1] = PixelsPerRow;
        row.geometry[2] = TipWidth;
        row.geometry[3] = TipHeight;
        row.origin[0] = -32768;
        row.origin[1] = int32_t((y % TipHeight) * 32768);
        row.origin[2] = 0;
        row.origin[3] = row.origin[1];
        row.step[0] = row.step[2] = 16384;
        row.flags[0] = row.flags[1] = 1;
        row.ink[0] = 27001;
        row.ink[1] = 30013;
        row.ink[3] = 1;
        row.colors[0] = 0x12efab;
        row.colors[1] = 0xfa4103;
        row.colors[2] = 713;
        row.colors[3] = y & 1;
        row.paper[0] = PaperWidth;
        row.paper[1] = PaperHeight;
        row.paper[2] = -7;
        row.paper[3] = 11;
        row.location[0] = -129;
        row.location[1] = int32_t(y) - 33;
        row.affine[0] = 0xc0000000;
        row.affine[1] = 1;
        row.affine[2] = 0x20000000;
        row.affine[3] = 0xffffffffu;
    }
    // job.after intentionally remains empty: preparation has no stored output.
    return job;
}
}
