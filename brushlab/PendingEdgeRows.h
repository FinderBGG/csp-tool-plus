#pragma once
#include <cstdint>
#include <cstdio>

namespace BrushPendingEdge {

// All inputs are the adapter's already-owned metadata. Addresses are compared
// only inside the same synchronous row and never dereferenced or serialized.
struct Interval { uintptr_t first{}, end{}; };
struct Expected { uintptr_t alpha{}, color{}; };

inline bool Intersects(Interval a, Interval b) noexcept {
    return a.first && b.first && a.first < b.end && b.first < a.end;
}

template<class Output, class Tile>
inline Interval Project(const Output& out, Tile tile, int first, int last, int y, unsigned bytes) noexcept {
    if (!tile.first || tile.last <= tile.first || tile.first != out.span.first || tile.last != out.span.last ||
        out.step != int(bytes) || first > last || first < out.l || last >= out.r || y < out.t || y >= out.b)
        return {};
    const auto width = int64_t(out.r) - out.l, height = int64_t(out.b) - out.t;
    if (width < 1 || height < 1 || width > 4096 || height > 4096 ||
        out.pitch < width * bytes || out.pitch > 65536) return {};
    const auto offset = uint64_t(int64_t(y) - out.t) * unsigned(out.pitch) + uint64_t(int64_t(first) - out.l) * bytes;
    const auto length = uint64_t(int64_t(last) - first + 1) * bytes;
    const auto extent = tile.last - tile.first;
    if (offset > extent || length > extent - offset) return {};
    const auto start = tile.first + uintptr_t(offset);
    return {start, start + uintptr_t(length)};
}

struct Evidence {
    uint32_t rows{}, pixels{}, references{}, sameScanline{}, logicalOverlap{}, alphaOverlap{}, colorOverlap{}, crossPlaneOverlap{};
    bool captured{}, shapeValid{}, projected{}, checked{}, alphaMatches{}, colorMatches{};

    template<class Rows, class Destinations, class Output, class Tile>
    Expected Describe(const Rows& pending, size_t pixelCount, const Destinations& dst, size_t refs,
                      const Output& alpha, const Output& color, Tile alphaTile, Tile colorTile,
                      int first, int last, int y) noexcept {
        captured = true;
        if (pending.size() > 256 || pixelCount > 65536 || refs > 256 || dst.size() != pending.size() ||
            (first > last || int64_t(last) - first + 1 > 4)) return {};
        rows = uint32_t(pending.size()); pixels = uint32_t(pixelCount); references = uint32_t(refs);
        const auto a = Project(alpha, alphaTile, first, last, y, 2);
        const auto c = Project(color, colorTile, first, last, y, 4);
        uint32_t total = 0;
        for (size_t i = 0; i < rows; ++i) {
            const auto& row = pending[i]; const auto& d = dst[i];
            const auto n = row.geometry[1];
            const auto da = reinterpret_cast<uintptr_t>(d.alpha), dc = reinterpret_cast<uintptr_t>(d.rgb);
            if (n == 0 || n > 4096 || n != d.count || n > pixels - total ||
                !da || !dc || !alphaTile.first || !colorTile.first || da < alphaTile.first || dc < colorTile.first ||
                da > alphaTile.last || dc > colorTile.last || n * 2 > alphaTile.last - da || n * 4 > colorTile.last - dc)
                return {};
            total += n;
            if (row.location[1] == y) {
                ++sameScanline;
                if (int64_t(first) < int64_t(row.location[0]) + n && row.location[0] <= last) ++logicalOverlap;
            }
            const Interval pa{da, da + n * 2}, pc{dc, dc + n * 4};
            alphaOverlap += Intersects(a, pa);
            colorOverlap += Intersects(c, pc);
            crossPlaneOverlap += Intersects(a, pc) || Intersects(c, pa);
        }
        if (total != pixels) return {};
        shapeValid = true;
        projected = rows && a.first && c.first && !Intersects(a,c);
        return projected ? Expected{a.first,c.first} : Expected{};
    }
    void Match(Expected expected, const void* alpha, const void* color) noexcept {
        if (!projected || !expected.alpha || !expected.color) return;
        checked = true;
        alphaMatches = expected.alpha == reinterpret_cast<uintptr_t>(alpha);
        colorMatches = expected.color == reinterpret_cast<uintptr_t>(color);
    }
    void Append(FILE* f) const noexcept {
        std::fprintf(f,"\"pending\":{\"captured\":%d,\"valid\":%d,\"rows\":%u,\"pixels\":%u,\"reference_rows\":%u,"
            "\"same_y_rows\":%u,\"logical_overlap_rows\":%u,\"projected\":%d,\"checked\":%d,"
            "\"alpha_matches\":%d,\"color_matches\":%d,\"alpha_overlap_rows\":%u,\"color_overlap_rows\":%u,\"cross_plane_rows\":%u},",
            captured,shapeValid,rows,pixels,references,sameScanline,logicalOverlap,projected,checked,alphaMatches,
            colorMatches,alphaOverlap,colorOverlap,crossPlaneOverlap);
    }
};
}
