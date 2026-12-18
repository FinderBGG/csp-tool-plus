#pragma once
#include "region_tail_legacy/TailPlan.h"
#include "PendingEdgeRows.h"
#include <array>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace BrushShortEdge {

constexpr unsigned MaxPixels = 4;
constexpr unsigned MaxRecords = 64;

struct Pixel {
    static constexpr bool observe = true;
    std::array<uint16_t, 4> taps{};
    uint8_t mask{};
    bool observed{}, native{}, readAlpha{}, readColor{}, wrote{};
    uint32_t initial{}, coverage{}, gray{}, effective{};
    uint32_t priorAlpha{}, priorColor{}, outputAlpha{}, outputColor{};

    void Sample(bool usedNative, uint32_t initialValue, uint32_t raw, uint32_t grayValue) noexcept {
        observed = true;
        native = usedNative;
        initial = initialValue;
        coverage = effective = raw;
        gray = grayValue;
    }
    void PriorAlpha(uint32_t v) noexcept { readAlpha = true; priorAlpha = v; }
    void PriorColor(uint32_t v) noexcept { readColor = true; priorColor = v; }
    void Wrote(uint32_t alpha, uint32_t color) noexcept {
        wrote = true;
        outputAlpha = alpha;
        outputColor = color & 0xffffffu;
    }
};

struct Record {
    static constexpr bool observe = true;
    BrushPendingEdge::Evidence pending{};
    BrushTailPlan::Geometry geometry{};
    std::array<Pixel, MaxPixels> pixels{};
    uint64_t sequence{};
    uint32_t ordinal{}, count{}, target{}, color0{}, color1{}, result{};
    int32_t first{}, last{}, y{};
    bool ownedSource{}, matched{}, interrupted{}, refusedReturned{}, fallbackReturned{}, textured{}, maximum{};

    // The previous owned tip is a prediction source only. Missing bytes and
    // legitimate zero-valued taps stay distinguishable even for an empty mask.
    void Describe(const std::vector<uint32_t>& tip, int ownedWidth, int ownedHeight) noexcept {
        const auto& g = geometry;
        ownedSource = g.width > 0 && g.height > 0 && g.width == ownedWidth && g.height == ownedHeight &&
                      uint64_t(g.width) * uint32_t(g.height) == tip.size();
        for (unsigned i = 0; i < count; ++i) {
            auto& pixel = pixels[i];
            pixel.mask = BrushTailPlan::MaskAt(g, i + 1);
            if (!ownedSource) continue;
            for (unsigned tap = 0; tap < 4; ++tap) {
                if (!(pixel.mask & (1u << tap))) continue;
                const unsigned lane = tap & 2u;
                const unsigned offset = i * 2 + (tap & 1u);
                const auto at = [&](unsigned axis, int extent, bool clamp) {
                    return BrushTailPlan::Coordinate(uint32_t(g.origin[axis]) + uint32_t(g.step[axis]) * offset, extent, clamp);
                };
                const int x = at(lane, g.width, g.clampX);
                const int yTip = at(lane + 1, g.height, g.clampY);
                pixel.taps[tap] = uint16_t(tip[size_t(yTip) * uint32_t(g.width) + uint32_t(x)]);
            }
        }
    }
};

struct Ledger {
    std::array<Record, MaxRecords> records{};
    unsigned used{}, omitted{};
    Record* Add(uint64_t sequence, uint32_t ordinal, int first, int last, int y,
                const BrushTailPlan::Geometry& g) noexcept {
        const int64_t n = int64_t(last) - first + 1;
        if (n < 1 || n > MaxPixels || !BrushTailPlan::Valid(g, unsigned(n))) return nullptr;
        if (used == MaxRecords) {
            if (omitted != UINT32_MAX) ++omitted;
            return nullptr;
        }
        Record& r = records[used++];
        r.sequence = sequence; r.ordinal = ordinal;
        r.first = first; r.last = last; r.y = y; r.count = unsigned(n); r.geometry = g;
        return &r;
    }
};

// Called only by the existing writer after the one-generation survey drains.
inline void Append(FILE* file, const Ledger& ledger) noexcept {
    std::fprintf(file, ",\"short_refused_edges\":{\"schema\":1,\"capacity\":%u,\"omitted\":%u,\"records\":[",
                 MaxRecords, ledger.omitted);
    for (unsigned i = 0; i < ledger.used; ++i) {
        const auto& r = ledger.records[i];
        const auto& g = r.geometry;
        std::fprintf(file, "%s{\"sequence\":%llu,\"ordinal\":%u,\"first\":%d,\"last\":%d,\"y\":%d,"
            "\"size\":[%d,%d],\"clamp\":[%d,%d],\"origin\":[%d,%d,%d,%d],\"step\":[%d,%d,%d,%d],"
            "\"owned_source\":%d,\"refused_returned\":%d,\"matched\":%d,\"interrupted\":%d,"
            "\"fallback_returned\":%d,\"result\":%u,\"target\":%u,\"colors\":[%u,%u],"
            "\"maximum\":%d,\"textured\":%d,",
            i ? "," : "", static_cast<unsigned long long>(r.sequence), r.ordinal, r.first, r.last, r.y,
            g.width, g.height, g.clampX, g.clampY, g.origin[0], g.origin[1], g.origin[2], g.origin[3],
            g.step[0], g.step[1], g.step[2], g.step[3], r.ownedSource, r.refusedReturned, r.matched,
            r.interrupted, r.fallbackReturned, r.result, r.target, r.color0, r.color1, r.maximum, r.textured);
        r.pending.Append(file);
        std::fputs("\"pixels\":[",file);
        for (unsigned j = 0; j < r.count; ++j) {
            const auto& p = r.pixels[j];
            std::fprintf(file, "%s{\"mask\":%u,\"taps\":[%u,%u,%u,%u],\"observed\":%d,\"native\":%d,"
                "\"initial\":%u,\"coverage\":%u,\"gray\":%u,\"effective\":%u,"
                "\"read_alpha\":%d,\"prior_alpha\":%u,\"read_color\":%d,\"prior_color\":%u,"
                "\"wrote\":%d,\"output_alpha\":%u,\"output_rgb24\":%u}",
                j ? "," : "", unsigned(p.mask), unsigned(p.taps[0]), unsigned(p.taps[1]), unsigned(p.taps[2]), unsigned(p.taps[3]),
                p.observed, p.native, p.initial, p.coverage, p.gray, p.effective, p.readAlpha, p.priorAlpha,
                p.readColor, p.priorColor, p.wrote, p.outputAlpha, p.outputColor);
        }
        std::fputs("]}", file);
    }
    std::fputs("]}", file);
}
}
