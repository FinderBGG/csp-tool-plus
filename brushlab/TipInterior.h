#pragma once
#include <algorithm>
#include <cstdint>

namespace BrushTipInterior {
struct Span { uint32_t first{}, end{}; };

// Intersect the four fixed-point coordinate progressions before rounding. Only
// complete pairs belong to a pixel. A valid wrapped sample may be left to the
// general kernel; every sample admitted here has its original signed value.
template<class Row>
Span Find(const Row& row) noexcept {
    const uint32_t count = row.geometry[1];
    if (!count || count > 4096) return {};
    const uint32_t last = count*2 - 1;
    uint32_t low = 0, high = last;
    for (unsigned lane = 0; lane < 4; ++lane) {
        const uint32_t extent = row.geometry[2 + (lane & 1)];
        if (!extent) return {};
        const int64_t limit = int64_t((std::min)(extent, 65536u)) << 15;
        const int64_t origin = row.origin[lane], step = row.step[lane];
        const int64_t endpoint = origin + step * last;
        const int64_t firstValue = (std::min)(origin, endpoint);
        const int64_t lastValue = (std::max)(origin, endpoint);
        if (lastValue < 0 || firstValue >= limit) return {};
        if (firstValue >= 0 && lastValue < limit) continue;

        // At least one end is outside and one might be inside, so the step is nonzero.
        const int64_t magnitude = step < 0 ? -step : step;
        const uint32_t enter = firstValue >= 0 ? 0u : uint32_t((-firstValue + magnitude - 1) / magnitude);
        const uint32_t leave = lastValue < limit ? last : uint32_t((limit - 1 - firstValue) / magnitude);
        low = (std::max)(low, step < 0 ? last - leave : enter);
        high = (std::min)(high, step < 0 ? last - enter : leave);
        if (low > high) return {};
    }
    const Span pixels{(low + 1) / 2, (high + 1) / 2};
    return pixels.first < pixels.end ? pixels : Span{};
}
}
