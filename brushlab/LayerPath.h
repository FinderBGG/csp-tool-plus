#pragma once
#include "LayerSites.h"
#include <algorithm>
#include <cstdlib>

namespace BrushLabLayerDigest {

struct SegmentAlpha {
    unsigned count{}, centerInk{}, empty{}, longestEmpty{}, clipped{};
};
constexpr unsigned MaxPathVisits = 32768;

inline unsigned Steps(Site a, Site b) noexcept {
    const auto dx = std::llabs(int64_t(a.x) - b.x);
    const auto dy = std::llabs(int64_t(a.y) - b.y);
    return static_cast<unsigned>((std::max)(dx, dy));
}

inline bool FitsPath(const Sites& sites, LONG left, LONG top, LONG width, LONG height) noexcept {
    if (sites.count < 2 || sites.count > MaxSites) return false;
    uint64_t visits = 0;
    for (size_t i = 0; i < sites.count; ++i) {
        const Site p = sites.points[i];
        const int64_t x = int64_t(p.x) - left, y = int64_t(p.y) - top;
        if (x < 0 || x >= width || y < 0 || y >= height) return false;
        if (i) visits += uint64_t(Steps(sites.points[i-1], p)) + 1;
    }
    return visits <= MaxPathVisits;
}

// The two endpoints are included in each segment. Round to the nearest pixel
// with half ties toward the larger coordinate, independent of travel direction.
inline SegmentAlpha ReadSegment(const BYTE* base, LONG stride, LONG channel, LONG left,
                                LONG top, LONG width, LONG height, Site a, Site b) noexcept {
    SegmentAlpha out{};
    const unsigned steps = Steps(a, b);
    unsigned run = 0;
    auto coordinate = [steps](LONG from, LONG to, unsigned i) -> LONG {
        if (!steps) return from;
        const int64_t n = (int64_t(to) - from) * i + steps / 2;
        auto q = n / steps;
        if (n % steps < 0) --q;
        return static_cast<LONG>(int64_t(from) + q);
    };
    for (unsigned i = 0; i <= steps; ++i) {
        Site p{coordinate(a.x, b.x, i), coordinate(a.y, b.y, i)};
        const auto window = SampleAlpha(base, stride, channel, left, top, width, height, p);
        ++out.count;
        out.centerInk += window.center > 0;
        out.clipped += window.valid != 9;
        if (!window.ink) {
            ++out.empty;
            out.longestEmpty = (std::max)(out.longestEmpty, ++run);
        } else {
            run = 0;
        }
    }
    return out;
}
}
