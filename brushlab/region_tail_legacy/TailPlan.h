#pragma once
#include <array>
#include <cstdint>

// Offline geometry classifier only. A plan is NOT permission to accept a row:
// it says nothing about native reader state, aliases, ownership or publication.
namespace BrushTailPlan {
constexpr uint32_t maxRow = 4096;
constexpr uint32_t maxTail = 32;
struct Geometry {
    std::array<int32_t, 4> origin{}, step{}; // x0,y0,x1,y1
    int32_t width = 0, height = 0;
    bool clampX = false, clampY = false;
};
enum class Kind : uint8_t { Invalid, AlreadyInside, BoundedTail, NoAnchor };
struct Result {
    Kind kind = Kind::Invalid;
    uint32_t prefix = 0, tail = 0, probes = 0;
    uint8_t finalMask = 0; // Four taps, each requiring both x and y in bounds.
};
inline int32_t Coordinate(uint32_t bits, int32_t extent, bool clamp) noexcept {
    // Explicit signed interpretation and floor division avoid implementation-
    // defined signed conversion/right shift while matching MSVC arithmetic >>15.
    const int64_t raw = bits <= 0x7fffffffU ? int64_t(bits) : int64_t(bits) - 0x100000000LL;
    int64_t pixel = raw >= 0 ? raw / 32768 : -((-raw + 32767) / 32768);
    if (clamp) {
        if (pixel < 0) pixel = 0;
        if (pixel >= extent) pixel = int64_t(extent) - 1;
    }
    return static_cast<int32_t>(pixel);
}
inline bool Valid(const Geometry& g, uint32_t count) noexcept {
    return count > 0 && count <= maxRow && g.width > 0 && g.height > 0;
}
namespace Detail {
// A valid unclamped 17.15 coordinate has a clear sign bit and an integer part
// below the extent. Clamping always puts the coordinate inside a positive extent.
inline uint64_t ExclusiveLimit(int32_t extent, bool clamp) noexcept {
    if (clamp) return uint64_t{1} << 32;
    const uint32_t visible = extent < 65536 ? uint32_t(extent) : 65536u;
    return visible << 15;
}

class Endpoint {
    const Geometry& geometry_;
    uint64_t xLimit_, yLimit_;
    std::array<uint32_t, 4> first_;

    uint8_t PairMask(unsigned path) const noexcept {
        const unsigned i = 2 * path;
        const uint32_t x = first_[i], y = first_[i + 1];
        const uint32_t nextX = x + uint32_t(geometry_.step[i]);
        const uint32_t nextY = y + uint32_t(geometry_.step[i + 1]);
        const bool firstInside = x < xLimit_ && y < yLimit_;
        const bool secondInside = nextX < xLimit_ && nextY < yLimit_;
        return uint8_t(unsigned(firstInside) | (unsigned(secondInside) << 1));
    }
public:
    Endpoint(const Geometry& g, uint32_t count) noexcept
        : geometry_(g), xLimit_(ExclusiveLimit(g.width, g.clampX)), yLimit_(ExclusiveLimit(g.height, g.clampY)) {
        const uint32_t offset = 2u * (count - 1u);
        for (unsigned i = 0; i < first_.size(); ++i)
            first_[i] = uint32_t(g.origin[i]) + uint32_t(g.step[i]) * offset;
    }
    uint8_t Mask() const noexcept { return uint8_t(PairMask(0) | (PairMask(1) << 2)); }
    // This endpoint represents the preceding pixel. Recheck the two taps of the axis
    // that failed at the final pixel using this snapshot, including unsigned wrap.
    bool NextPixelOutsideOnAxis(unsigned coordinate) const noexcept {
        const uint32_t step = uint32_t(geometry_.step[coordinate]);
        const uint32_t first = first_[coordinate] + 2u * step;
        const uint64_t limit = (coordinate & 1u) ? yLimit_ : xLimit_;
        return first >= limit || (first + step) >= limit;
    }
    void Previous() noexcept {
        for (unsigned i = 0; i < first_.size(); ++i)
            first_[i] -= 2u * uint32_t(geometry_.step[i]);
    }
};
}
inline uint8_t MaskAt(const Geometry& g, uint32_t count) noexcept {
    return Valid(g, count) ? Detail::Endpoint(g, count).Mask() : 0;
}
inline Result Find(const Geometry& g, uint32_t count) noexcept {
    Result result;
    if (!Valid(g, count)) return result;
    Detail::Endpoint endpoint(g, count);
    result.finalMask = endpoint.Mask();
    result.probes = 1;
    if (result.finalMask == 15) {
        result.kind = Kind::AlreadyInside;
        result.prefix = count;
        return result;
    }
    result.kind = Kind::NoAnchor;
    // Never inspect earlier than the bounded suffix. Keep the nearest complete
    // original-guard endpoint; an arbitrary nonzero tap mask is insufficient.
    for (uint32_t tail = 1; tail <= maxTail && tail < count; ++tail) {
        ++result.probes;
        endpoint.Previous();
        if (endpoint.Mask() == 15) {
            result.kind = Kind::BoundedTail;
            result.prefix = count - tail;
            result.tail = tail;
            return result;
        }
    }
    return result;
}

// Admission needs the nearest complete prefix, while diagnostics also need the
// exact final four-bit mask and the probe count supplied by Find.
struct AdmissionAnchor {
    Kind kind = Kind::Invalid;
    uint32_t prefix = 0, tail = 0;
};
inline AdmissionAnchor FindForAdmission(const Geometry& g, uint32_t count, unsigned failedCoordinate) noexcept {
    if (!Valid(g, count)) return {};
    if (count > 1 && failedCoordinate < 4) {
        Detail::Endpoint previous(g, count - 1);
        if (previous.NextPixelOutsideOnAxis(failedCoordinate)) {
            const uint32_t limit = (count - 1 < maxTail) ? count - 1 : maxTail;
            for (uint32_t tail = 1; ; ++tail) {
                if (previous.Mask() == 15) return {Kind::BoundedTail, count - tail, tail};
                if (tail == limit) return {Kind::NoAnchor, 0, 0};
                previous.Previous();
            }
        }
    }
    // A changed coordinate, a one-pixel row, or an unavailable hint uses the
    // complete classifier on the same snapshot. A hint by itself admits nothing.
    const Result full = Find(g, count);
    return {full.kind, full.prefix, full.tail};
}
}
