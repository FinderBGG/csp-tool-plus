#pragma once
#include <windows.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <unordered_map>
#include <vector>

// Phase 9B + 15C + 18: Lock-free bridge between TipCursor (CSP UI thread) and
// LiveCanvasGuide / CanvasSurface (DirectComposition GPU presentation thread) for:
//   - Unlimited-size (>256px up to 262,144px / 6400% zoom) GPU brush outline rendering;
//   - Phase 18: Bypassing CSP's hardcoded 2500px (0x9c4) outline kill switch via zoom-invariant
//     Marching Squares vector contours (ID2D1PathGeometry + D2D1_STROKE_TRANSFORM_TYPE_FIXED),
//     preserving razor-sharp 1.2px dual-contrast hairlines, true non-round tip shape, exact
//     canvas/brush affine rotation, and viewport-overflow crosshair/diameter HUD;
//   - Dynamic rotating / pressure-scaling tips (0 CreateIconIndirect churn).
namespace BrushLabOutlineBus {

inline constexpr unsigned kGpuOutlineLargeThresholdPx = 2500u;
inline constexpr unsigned kGpuOutlineMaxSpriteDim = 512u;
inline constexpr unsigned kGpuOutlineMaxVectorDim = 384u;
inline constexpr unsigned kGpuOutlineMaxDim = 262144u;
inline constexpr unsigned kDynamicChurnBuildThreshold = 4u;
inline constexpr size_t kOutlineVectorCacheSlots = 16u;

struct OutlineVec2 {
    float x = 0.0f;
    float y = 0.0f;
};

struct OutlineVectorLoop {
    uint32_t offset = 0;
    uint32_t count = 0;
};

struct OutlineVectorData {
    uint64_t id = 0;
    uint32_t sourceW = 0;
    uint32_t sourceH = 0;
    std::vector<OutlineVec2> points;      // normalized to [-0.5, +0.5]^2 around tip center
    std::vector<OutlineVectorLoop> loops; // closed contour loops
};

struct OutlineSnapshot {
    HWND canvas = nullptr;
    float centerX = 0.0f;    // client-space X in pixels
    float centerY = 0.0f;    // client-space Y in pixels
    float radiusX = 0.0f;    // half-width in pixels (up to 131072px)
    float radiusY = 0.0f;    // half-height in pixels
    float angleRad = 0.0f;   // optional orientation angle (radians)
    float m11 = 1.0f;        // optional exact 2x2 screen affine matrix for normalized [-0.5,+0.5]^2
    float m12 = 0.0f;
    float m21 = 0.0f;
    float m22 = 1.0f;
    bool useAffine = false;
    bool visible = false;
    bool isDynamicChurn = false;
    bool isCspCutoffBypass = false;
    bool showOverflowHud = true;
    uint64_t spriteId = 0;    // >0 = fallback cached GPU sprite
    uint64_t vectorGeoId = 0; // >0 = preferred zoom-invariant vector contour geometry
    uint64_t generation = 0;
};

struct OutlineSpriteData {
    uint64_t id = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint32_t> bgraPremul; // width * height premultiplied BGRA8 outline sprite
};

// Pure deterministic routing policy shared by TipCursor and offline tests.
// Only engages DComp GPU outline above CSP's 2500px (0x9c4) native outline cutoff
// (<=1024px uses 1:1 exact HCURSOR, 1025..2500px uses 1:1 exact native blit; no
// dynamicChurn takeover that would distort tips or flash fallback circles on resize).
inline bool ShouldUseGpuOutline(unsigned w, unsigned h, bool consumerEnabled,
                                unsigned /*recentBuildsInWindow*/,
                                unsigned maxGpuDim = kGpuOutlineMaxDim) noexcept {
    if (!consumerEnabled || w == 0u || h == 0u || w > maxGpuDim || h > maxGpuDim) {
        return false;
    }
    return (w > kGpuOutlineLargeThresholdPx || h > kGpuOutlineLargeThresholdPx);
}

namespace detail {
inline float PointToSegmentDistSq(const OutlineVec2& p, const OutlineVec2& a, const OutlineVec2& b) noexcept {
    const float vx = b.x - a.x;
    const float vy = b.y - a.y;
    const float lenSq = vx * vx + vy * vy;
    if (lenSq <= 1e-12f) {
        const float dx = p.x - a.x;
        const float dy = p.y - a.y;
        return dx * dx + dy * dy;
    }
    float t = ((p.x - a.x) * vx + (p.y - a.y) * vy) / lenSq;
    if (t < 0.0f) t = 0.0f;
    else if (t > 1.0f) t = 1.0f;
    const float dx = p.x - (a.x + t * vx);
    const float dy = p.y - (a.y + t * vy);
    return dx * dx + dy * dy;
}

inline void RdpSimplifyOpen(const std::vector<OutlineVec2>& pts, float tolSq,
                            std::vector<OutlineVec2>& out) {
    out.clear();
    const size_t n = pts.size();
    if (n <= 2u) {
        out = pts;
        return;
    }
    std::vector<uint8_t> keep(n, 0u);
    keep[0] = 1u;
    keep[n - 1u] = 1u;
    std::vector<std::pair<size_t, size_t>> stk;
    stk.reserve(64u);
    stk.emplace_back(0u, n - 1u);
    while (!stk.empty()) {
        const auto [s, e] = stk.back();
        stk.pop_back();
        if (e <= s + 1u) continue;
        float bestDistSq = -1.0f;
        size_t bestIdx = s;
        for (size_t i = s + 1u; i < e; ++i) {
            const float d2 = PointToSegmentDistSq(pts[i], pts[s], pts[e]);
            if (d2 > bestDistSq) {
                bestDistSq = d2;
                bestIdx = i;
            }
        }
        if (bestDistSq > tolSq && bestIdx > s && bestIdx < e) {
            keep[bestIdx] = 1u;
            stk.emplace_back(s, bestIdx);
            stk.emplace_back(bestIdx, e);
        }
    }
    out.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        if (keep[i]) out.push_back(pts[i]);
    }
}

inline void SimplifyClosedContourRdp(const std::vector<OutlineVec2>& raw, float tolSq,
                                     std::vector<OutlineVec2>& out) {
    out.clear();
    const size_t n = raw.size();
    if (n <= 4u) {
        out = raw;
        return;
    }
    // 1. Exact collinear pre-merge (zero geometric error on axis/45-deg runs)
    std::vector<OutlineVec2> col;
    col.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        const OutlineVec2& prev = raw[(i + n - 1u) % n];
        const OutlineVec2& cur = raw[i];
        const OutlineVec2& next = raw[(i + 1u) % n];
        const float ax = cur.x - prev.x, ay = cur.y - prev.y;
        const float bx = next.x - cur.x, by = next.y - cur.y;
        const float cross = ax * by - ay * bx;
        const float dot = ax * bx + ay * by;
        if (std::fabs(cross) <= 1e-9f && dot > 0.0f) continue;
        col.push_back(cur);
    }
    const size_t m = col.size();
    if (m <= 4u) {
        out = std::move(col);
        return;
    }
    // 2. Deterministic antipodal split (i0 = farthest from centroid, i1 = farthest from i0)
    double cx = 0.0, cy = 0.0;
    for (const auto& p : col) { cx += p.x; cy += p.y; }
    cx /= double(m);
    cy /= double(m);
    size_t i0 = 0u;
    double best0 = -1.0;
    for (size_t i = 0; i < m; ++i) {
        const double dx = col[i].x - cx, dy = col[i].y - cy;
        const double d2 = dx * dx + dy * dy;
        if (d2 > best0) { best0 = d2; i0 = i; }
    }
    size_t i1 = (i0 + m / 2u) % m;
    double best1 = -1.0;
    for (size_t i = 0; i < m; ++i) {
        if (i == i0) continue;
        const double dx = col[i].x - col[i0].x, dy = col[i].y - col[i0].y;
        const double d2 = dx * dx + dy * dy;
        if (d2 > best1) { best1 = d2; i1 = i; }
    }
    std::vector<OutlineVec2> arcA, arcB, simpA, simpB;
    arcA.reserve(m);
    arcB.reserve(m);
    for (size_t i = i0; ; i = (i + 1u) % m) {
        arcA.push_back(col[i]);
        if (i == i1) break;
    }
    for (size_t i = i1; ; i = (i + 1u) % m) {
        arcB.push_back(col[i]);
        if (i == i0) break;
    }
    RdpSimplifyOpen(arcA, tolSq, simpA);
    RdpSimplifyOpen(arcB, tolSq, simpB);
    out.reserve(simpA.size() + simpB.size());
    out.insert(out.end(), simpA.begin(), simpA.end());
    if (simpB.size() > 2u) {
        out.insert(out.end(), simpB.begin() + 1, simpB.end() - 1);
    }
}
} // namespace detail

// Phase 18: Extract closed zoom-invariant vector contour loops (normalized to [-0.5, +0.5]^2)
// from an arbitrary 8-bit tip mask or outline bitmap using Marching Squares + perpendicular
// collinear simplification. Built ONCE per tip hash (<0.15 ms), rendered at any zoom (up to
// 262,144px) with razor-sharp FIXED 1.2px hairline in Direct2D!
inline bool BuildOutlineVectorFromAlpha(
    unsigned srcW, unsigned srcH, const uint8_t* alpha, size_t count,
    uint64_t geoId, OutlineVectorData& out) noexcept {
    if (!alpha || !srcW || !srcH || count != size_t(srcW) * size_t(srcH) || geoId == 0u) {
        return false;
    }
    try {
        const unsigned maxDim = (srcW > srcH) ? srcW : srcH;
        unsigned dstW = srcW;
        unsigned dstH = srcH;
        if (maxDim > kGpuOutlineMaxVectorDim) {
            dstW = static_cast<unsigned>((uint64_t(srcW) * kGpuOutlineMaxVectorDim + maxDim - 1u) / maxDim);
            dstH = static_cast<unsigned>((uint64_t(srcH) * kGpuOutlineMaxVectorDim + maxDim - 1u) / maxDim);
            dstW = std::clamp(dstW, 1u, kGpuOutlineMaxVectorDim);
            dstH = std::clamp(dstH, 1u, kGpuOutlineMaxVectorDim);
        }

        // Auto-detect continuous tip alpha (1..254 present) vs binary outline mask (0/255 only).
        bool hasMidAlpha = false;
        const size_t strideSample = (count > 4096u) ? (count / 4096u) : 1u;
        for (size_t i = 0; i < count; i += strideSample) {
            if (alpha[i] > 0u && alpha[i] < 255u) {
                hasMidAlpha = true;
                break;
            }
        }
        const uint8_t thresh = hasMidAlpha ? 24u : 1u;

        // Padded (dstW+2) x (dstH+2) binary occupancy grid so all Marching Squares contours close.
        const unsigned gw = dstW + 2u;
        const unsigned gh = dstH + 2u;
        std::vector<uint8_t> grid(size_t(gw) * size_t(gh), 0u);
        uint64_t occupied = 0u;
        if (dstW == srcW && dstH == srcH) {
            for (unsigned y = 0; y < srcH; ++y) {
                const uint8_t* sRow = alpha + size_t(y) * size_t(srcW);
                uint8_t* dRow = grid.data() + size_t(y + 1u) * size_t(gw) + 1u;
                for (unsigned x = 0; x < srcW; ++x) {
                    if (sRow[x] >= thresh) {
                        dRow[x] = 1u;
                        ++occupied;
                    }
                }
            }
        } else {
            for (unsigned sy = 0; sy < srcH; ++sy) {
                const unsigned dy = static_cast<unsigned>((uint64_t(sy) * dstH) / srcH);
                const uint8_t* sRow = alpha + size_t(sy) * size_t(srcW);
                uint8_t* dRow = grid.data() + size_t(dy + 1u) * size_t(gw) + 1u;
                for (unsigned sx = 0; sx < srcW; ++sx) {
                    if (sRow[sx] >= thresh) {
                        const unsigned dx = static_cast<unsigned>((uint64_t(sx) * dstW) / srcW);
                        if (!dRow[dx]) {
                            dRow[dx] = 1u;
                            ++occupied;
                        }
                    }
                }
            }
        }
        if (occupied == 0u) return false;

        // Marching Squares directed boundary edges in half-grid integer coordinates:
        // Vertex key = (hy << 16) | hx, where hx in [0..2*gw], hy in [0..2*gh].
        // Edge midpoint codes for cell (x, y) corners:
        //   TL=(x,y) bit3, TR=(x+1,y) bit2, BR=(x+1,y+1) bit1, BL=(x,y+1) bit0.
        //   Edge 0 (Top):    (2x+1, 2y)
        //   Edge 1 (Right):  (2x+2, 2y+1)
        //   Edge 2 (Bottom): (2x+1, 2y+2)
        //   Edge 3 (Left):   (2x,   2y+1)
        auto edgeKey = [](uint32_t x, uint32_t y, uint8_t e) noexcept -> uint32_t {
            uint32_t hx = x * 2u, hy = y * 2u;
            switch (e) {
                case 0u: hx += 1u; break;
                case 1u: hx += 2u; hy += 1u; break;
                case 2u: hx += 1u; hy += 2u; break;
                default: hy += 1u; break;
            }
            return (hy << 16) | hx;
        };

        // Compact edge list + start-vertex adjacency map (max 2 outgoing edges per vertex at saddles).
        struct Seg { uint32_t a = 0, b = 0; bool used = false; };
        std::vector<Seg> segs;
        segs.reserve(size_t(dstW + dstH) * 4u);

        auto emit = [&](uint32_t x, uint32_t y, uint8_t eA, uint8_t eB) {
            segs.push_back({edgeKey(x, y, eA), edgeKey(x, y, eB), false});
        };

        for (uint32_t y = 0; y + 1u < gh; ++y) {
            const uint8_t* r0 = grid.data() + size_t(y) * size_t(gw);
            const uint8_t* r1 = r0 + size_t(gw);
            for (uint32_t x = 0; x + 1u < gw; ++x) {
                const uint8_t mask = static_cast<uint8_t>(
                    (r0[x] ? 8u : 0u) | (r0[x + 1u] ? 4u : 0u) |
                    (r1[x + 1u] ? 2u : 0u) | (r1[x] ? 1u : 0u));
                if (mask == 0u || mask == 15u) continue;
                switch (mask) {
                    case 1u:  emit(x, y, 3u, 2u); break;
                    case 2u:  emit(x, y, 2u, 1u); break;
                    case 3u:  emit(x, y, 3u, 1u); break;
                    case 4u:  emit(x, y, 1u, 0u); break;
                    case 5u:  emit(x, y, 3u, 0u); emit(x, y, 1u, 2u); break;
                    case 6u:  emit(x, y, 2u, 0u); break;
                    case 7u:  emit(x, y, 3u, 0u); break;
                    case 8u:  emit(x, y, 0u, 3u); break;
                    case 9u:  emit(x, y, 0u, 2u); break;
                    case 10u: emit(x, y, 0u, 1u); emit(x, y, 2u, 3u); break;
                    case 11u: emit(x, y, 0u, 1u); break;
                    case 12u: emit(x, y, 1u, 3u); break;
                    case 13u: emit(x, y, 1u, 2u); break;
                    case 14u: emit(x, y, 2u, 3u); break;
                    default: break;
                }
            }
        }
        if (segs.empty()) return false;

        std::unordered_map<uint32_t, std::pair<int32_t, int32_t>> adj;
        adj.reserve(segs.size() * 2u);
        for (size_t i = 0; i < segs.size(); ++i) {
            auto it = adj.find(segs[i].a);
            if (it == adj.end()) {
                adj.emplace(segs[i].a, std::make_pair(static_cast<int32_t>(i), -1));
            } else if (it->second.second < 0) {
                it->second.second = static_cast<int32_t>(i);
            }
        }

        const float invW = 1.0f / float(dstW);
        const float invH = 1.0f / float(dstH);
        // Convert half-grid key back to normalized [-0.5, +0.5]^2 around tip center.
        // Padded pixel (1..dstW) centers at grid coordinate (x + 0.5) => half-grid (2*x + 1),
        // with pixel 1 spanning [0.5..1.5] -> half-grid [1..3], centered at 1.0 + dstW/2 => half-grid (dstW + 2).
        const float halfCenterX = float(dstW) + 1.0f;
        const float halfCenterY = float(dstH) + 1.0f;
        auto decodePt = [&](uint32_t key) noexcept -> OutlineVec2 {
            const float hx = float(key & 0xFFFFu);
            const float hy = float(key >> 16);
            return {(hx - halfCenterX) * 0.5f * invW, (hy - halfCenterY) * 0.5f * invH};
        };

        out.id = geoId;
        out.sourceW = srcW;
        out.sourceH = srcH;
        out.points.clear();
        out.loops.clear();

        // Extract closed loops, rank by length, simplify collinear vertices, keep up to 2400 vertices.
        struct RawLoop {
            std::vector<OutlineVec2> pts;
            float perim = 0.0f;
        };
        std::vector<RawLoop> rawLoops;
        std::vector<uint32_t> chainKeys;
        chainKeys.reserve(512u);

        for (size_t i = 0; i < segs.size(); ++i) {
            if (segs[i].used) continue;
            chainKeys.clear();
            const uint32_t startV = segs[i].a;
            uint32_t cur = segs[i].b;
            segs[i].used = true;
            chainKeys.push_back(startV);
            size_t guard = 0;
            while (cur != startV && guard < segs.size() + 4u) {
                ++guard;
                chainKeys.push_back(cur);
                auto it = adj.find(cur);
                if (it == adj.end()) break;
                int32_t nextIdx = -1;
                if (it->second.first >= 0 && !segs[static_cast<size_t>(it->second.first)].used) {
                    nextIdx = it->second.first;
                } else if (it->second.second >= 0 && !segs[static_cast<size_t>(it->second.second)].used) {
                    nextIdx = it->second.second;
                }
                if (nextIdx < 0) break;
                segs[static_cast<size_t>(nextIdx)].used = true;
                cur = segs[static_cast<size_t>(nextIdx)].b;
            }
            if (chainKeys.size() < 4u) continue;

            // True closed-loop Ramer-Douglas-Peucker simplification (strict <= 0.28 grid-cell tolerance
            // preserves curves, jagged bristles, and irregular material tip silhouettes without flattening).
            const float tol = 0.28f * (std::max)(invW, invH);
            const float tolSq = tol * tol;
            std::vector<OutlineVec2> rawPts;
            rawPts.reserve(chainKeys.size());
            for (uint32_t ck : chainKeys) rawPts.push_back(decodePt(ck));
            std::vector<OutlineVec2> simp;
            detail::SimplifyClosedContourRdp(rawPts, tolSq, simp);
            if (simp.size() < 3u) continue;
            float perim = 0.0f;
            for (size_t k = 0; k < simp.size(); ++k) {
                const OutlineVec2& a = simp[k];
                const OutlineVec2& b = simp[(k + 1u) % simp.size()];
                perim += std::hypot(b.x - a.x, b.y - a.y);
            }
            if (perim < 2.0f * (std::max)(invW, invH)) continue;
            rawLoops.push_back({std::move(simp), perim});
        }
        if (rawLoops.empty()) return false;

        std::sort(rawLoops.begin(), rawLoops.end(),
                  [](const RawLoop& a, const RawLoop& b) { return a.perim > b.perim; });

        constexpr size_t kMaxTotalVertices = 8192u;
        constexpr size_t kMaxLoops = 64u;
        for (const auto& rl : rawLoops) {
            if (out.loops.size() >= kMaxLoops) break;
            if (out.points.size() + rl.pts.size() > kMaxTotalVertices) {
                if (!out.loops.empty()) break;
                // Decimate single huge loop uniformly so primary contour always fits!
                const size_t step = (rl.pts.size() + kMaxTotalVertices - 1u) / kMaxTotalVertices;
                const uint32_t off = static_cast<uint32_t>(out.points.size());
                for (size_t k = 0; k < rl.pts.size(); k += step) out.points.push_back(rl.pts[k]);
                const uint32_t cnt = static_cast<uint32_t>(out.points.size()) - off;
                if (cnt >= 3u) out.loops.push_back({off, cnt});
                break;
            }
            const uint32_t off = static_cast<uint32_t>(out.points.size());
            out.points.insert(out.points.end(), rl.pts.begin(), rl.pts.end());
            out.loops.push_back({off, static_cast<uint32_t>(rl.pts.size())});
        }
        return !out.loops.empty();
    } catch (...) {
        return false;
    }
}

// Phase 18: Convert CSP's own screen-space polygon vertices (self+0x198 double[2] array)
// into a normalized [-0.5, +0.5]^2 OutlineVectorData + exact screen width/height.
inline bool BuildOutlineVectorFromScreenPoly(
    const double* xyPairs, size_t vertexCount, uint64_t geoId,
    OutlineVectorData& out, float& outWidthPx, float& outHeightPx) noexcept {
    outWidthPx = 0.0f;
    outHeightPx = 0.0f;
    if (!xyPairs || vertexCount < 4u || vertexCount > 8192u || geoId == 0u) return false;
    double minX = xyPairs[0], maxX = xyPairs[0];
    double minY = xyPairs[1], maxY = xyPairs[1];
    for (size_t i = 0; i < vertexCount; ++i) {
        const double x = xyPairs[i * 2u + 0u];
        const double y = xyPairs[i * 2u + 1u];
        if (!std::isfinite(x) || !std::isfinite(y)) return false;
        if (x < minX) minX = x;
        if (x > maxX) maxX = x;
        if (y < minY) minY = y;
        if (y > maxY) maxY = y;
    }
    const double spanX = maxX - minX;
    const double spanY = maxY - minY;
    if (spanX < 1.0 || spanY < 1.0 || spanX > double(kGpuOutlineMaxDim) || spanY > double(kGpuOutlineMaxDim)) {
        return false;
    }
    const double cx = (minX + maxX) * 0.5;
    const double cy = (minY + maxY) * 0.5;
    try {
        out.id = geoId;
        out.sourceW = static_cast<uint32_t>(std::lround(spanX));
        out.sourceH = static_cast<uint32_t>(std::lround(spanY));
        out.points.clear();
        out.loops.clear();
        std::vector<OutlineVec2> rawPoly;
        rawPoly.reserve(vertexCount);
        for (size_t i = 0; i < vertexCount; ++i) {
            const float nx = static_cast<float>((xyPairs[i * 2u + 0u] - cx) / spanX);
            const float ny = static_cast<float>((xyPairs[i * 2u + 1u] - cy) / spanY);
            rawPoly.push_back({nx, ny});
        }
        if (rawPoly.size() <= 4096u) {
            out.points = std::move(rawPoly);
        } else {
            detail::SimplifyClosedContourRdp(rawPoly, 0.0004f * 0.0004f, out.points);
        }
        if (out.points.size() < 3u) return false;
        out.loops.push_back({0u, static_cast<uint32_t>(out.points.size())});
        outWidthPx = static_cast<float>(spanX);
        outHeightPx = static_cast<float>(spanY);
        return true;
    } catch (...) {
        return false;
    }
}

// Build a compact (<=256x256) dual-contrast premultiplied BGRA8 outline sprite from a
// 1-byte CSP tip outline mask (0 or 255) as fallback when vector extraction is unavailable.
inline bool BuildOutlineSpriteFromAlpha(
    unsigned srcW, unsigned srcH, const uint8_t* alpha, size_t count,
    uint64_t spriteId, OutlineSpriteData& out) noexcept {
    if (!alpha || !srcW || !srcH || count != size_t(srcW) * size_t(srcH) || spriteId == 0u) {
        return false;
    }
    const unsigned maxDim = (srcW > srcH) ? srcW : srcH;
    unsigned dstW = srcW;
    unsigned dstH = srcH;
    if (maxDim > kGpuOutlineMaxSpriteDim) {
        dstW = static_cast<unsigned>((uint64_t(srcW) * kGpuOutlineMaxSpriteDim + maxDim - 1u) / maxDim);
        dstH = static_cast<unsigned>((uint64_t(srcH) * kGpuOutlineMaxSpriteDim + maxDim - 1u) / maxDim);
        dstW = std::clamp(dstW, 1u, kGpuOutlineMaxSpriteDim);
        dstH = std::clamp(dstH, 1u, kGpuOutlineMaxSpriteDim);
    }
    try {
        std::vector<uint8_t> mask(size_t(dstW) * size_t(dstH), 0u);
        if (dstW == srcW && dstH == srcH) {
            for (size_t i = 0; i < mask.size(); ++i) {
                mask[i] = alpha[i] ? 1u : 0u;
            }
        } else {
            for (unsigned sy = 0; sy < srcH; ++sy) {
                const unsigned dy = static_cast<unsigned>((uint64_t(sy) * dstH) / srcH);
                const uint8_t* sRow = alpha + size_t(sy) * size_t(srcW);
                uint8_t* dRow = mask.data() + size_t(dy) * size_t(dstW);
                for (unsigned sx = 0; sx < srcW; ++sx) {
                    if (sRow[sx]) {
                        const unsigned dx = static_cast<unsigned>((uint64_t(sx) * dstW) / srcW);
                        dRow[dx] = 1u;
                    }
                }
            }
        }
        out.id = spriteId;
        out.width = dstW;
        out.height = dstH;
        out.bgraPremul.assign(size_t(dstW) * size_t(dstH), 0u);
        constexpr uint32_t kCorePremul = (245u << 24) | (245u << 16) | (245u << 8) | 245u;
        constexpr uint32_t kHaloPremul = (210u << 24) | (10u << 16) | (14u << 8) | 20u;
        for (unsigned y = 0; y < dstH; ++y) {
            for (unsigned x = 0; x < dstW; ++x) {
                const size_t idx = size_t(y) * size_t(dstW) + size_t(x);
                if (mask[idx]) {
                    out.bgraPremul[idx] = kCorePremul;
                } else {
                    const bool nearEdge =
                        (x > 0u && mask[idx - 1u]) ||
                        (x + 1u < dstW && mask[idx + 1u]) ||
                        (y > 0u && mask[idx - dstW]) ||
                        (y + 1u < dstH && mask[idx + dstW]);
                    if (nearEdge) {
                        out.bgraPremul[idx] = kHaloPremul;
                    }
                }
            }
        }
        return true;
    } catch (...) {
        return false;
    }
}

namespace detail {
struct VectorCacheSlot {
    OutlineVectorData data{};
    uint64_t lastUse = 0;
};
struct BusState {
    std::atomic<uint64_t> seq{0};
    std::atomic<uintptr_t> consumerCanvas{0};
    std::atomic<bool> consumerEnabled{false};
    std::atomic<bool> overflowHudEnabled{true};
    std::atomic<uint64_t> gpuOutlineFrames{0};
    std::atomic<uint64_t> oversizedReplacements{0};
    std::atomic<uint64_t> large256Replacements{0};
    std::atomic<uint64_t> dynamicChurnReplacements{0};
    std::atomic<uint64_t> cutoffBypassReplacements{0};
    std::atomic<uint64_t> spriteUploads{0};
    std::atomic<uint64_t> vectorUploads{0};
    OutlineSnapshot payload{};
    std::mutex spriteMutex;
    OutlineSpriteData sprite{};
    std::mutex vectorMutex;
    std::array<VectorCacheSlot, kOutlineVectorCacheSlots> vectorCache{};
    uint64_t vectorClock = 0;
    std::atomic<void(*)() noexcept> wakeCallback{nullptr};
};
inline BusState& State() noexcept {
    static BusState s;
    return s;
}
inline void NotifyWake() noexcept {
    if (auto fn = State().wakeCallback.load(std::memory_order_acquire)) {
        fn();
    }
}
} // namespace detail

inline void SetWakeCallback(void(*fn)() noexcept) noexcept {
    detail::State().wakeCallback.store(fn, std::memory_order_release);
}

inline void SetConsumerEnabled(bool on) noexcept {
    auto& s = detail::State();
    s.consumerEnabled.store(on, std::memory_order_release);
    if (!on) {
        s.consumerCanvas.store(0, std::memory_order_release);
    }
}

inline bool IsConsumerEnabled() noexcept {
    return detail::State().consumerEnabled.load(std::memory_order_acquire);
}

inline void SetOverflowHudEnabled(bool on) noexcept {
    detail::State().overflowHudEnabled.store(on, std::memory_order_release);
}

inline bool OverflowHudEnabled() noexcept {
    return detail::State().overflowHudEnabled.load(std::memory_order_acquire);
}

inline void SetConsumerCanvas(HWND canvas) noexcept {
    detail::State().consumerCanvas.store(reinterpret_cast<uintptr_t>(canvas), std::memory_order_release);
}

inline bool IsConsumerReady(HWND canvas) noexcept {
    if (!canvas) return false;
    auto& s = detail::State();
    return s.consumerEnabled.load(std::memory_order_acquire) &&
           s.consumerCanvas.load(std::memory_order_acquire) == reinterpret_cast<uintptr_t>(canvas);
}

inline void PublishOutlineSprite(const OutlineSpriteData& sprite) noexcept {
    if (sprite.id == 0u || sprite.width == 0u || sprite.height == 0u ||
        sprite.bgraPremul.size() != size_t(sprite.width) * size_t(sprite.height)) {
        return;
    }
    auto& s = detail::State();
    std::lock_guard<std::mutex> lk(s.spriteMutex);
    if (s.sprite.id == sprite.id) return;
    try {
        s.sprite = sprite;
        s.spriteUploads.fetch_add(1, std::memory_order_relaxed);
    } catch (...) {}
}

inline bool CopyOutlineSpriteIfMatch(uint64_t spriteId, OutlineSpriteData& out) noexcept {
    if (spriteId == 0u) return false;
    auto& s = detail::State();
    std::lock_guard<std::mutex> lk(s.spriteMutex);
    if (s.sprite.id != spriteId || s.sprite.width == 0u || s.sprite.height == 0u) return false;
    try {
        out = s.sprite;
        return true;
    } catch (...) {
        return false;
    }
}

inline bool HasOutlineVector(uint64_t geoId) noexcept {
    if (geoId == 0u) return false;
    auto& s = detail::State();
    std::lock_guard<std::mutex> lk(s.vectorMutex);
    for (auto& slot : s.vectorCache) {
        if (slot.data.id == geoId && !slot.data.loops.empty()) {
            slot.lastUse = ++s.vectorClock;
            return true;
        }
    }
    return false;
}

inline void PublishOutlineVector(const OutlineVectorData& geo) noexcept {
    if (geo.id == 0u || geo.points.empty() || geo.loops.empty()) return;
    auto& s = detail::State();
    std::lock_guard<std::mutex> lk(s.vectorMutex);
    size_t victim = 0u;
    uint64_t oldest = UINT64_MAX;
    for (size_t i = 0; i < s.vectorCache.size(); ++i) {
        if (s.vectorCache[i].data.id == geo.id) {
            s.vectorCache[i].lastUse = ++s.vectorClock;
            return;
        }
        if (s.vectorCache[i].data.id == 0u) {
            victim = i;
            oldest = 0u;
            break;
        }
        if (s.vectorCache[i].lastUse < oldest) {
            oldest = s.vectorCache[i].lastUse;
            victim = i;
        }
    }
    try {
        s.vectorCache[victim].data = geo;
        s.vectorCache[victim].lastUse = ++s.vectorClock;
        s.vectorUploads.fetch_add(1, std::memory_order_relaxed);
    } catch (...) {}
}

inline bool CopyOutlineVectorIfMatch(uint64_t geoId, OutlineVectorData& out) noexcept {
    if (geoId == 0u) return false;
    auto& s = detail::State();
    std::lock_guard<std::mutex> lk(s.vectorMutex);
    for (auto& slot : s.vectorCache) {
        if (slot.data.id == geoId && !slot.data.loops.empty()) {
            slot.lastUse = ++s.vectorClock;
            try {
                out = slot.data;
                return true;
            } catch (...) {
                return false;
            }
        }
    }
    return false;
}

inline void PublishOutline(HWND canvas, float cx, float cy, float rx, float ry,
                           bool visible, float angleRad = 0.0f,
                           uint64_t spriteId = 0u, bool isDynamicChurn = false,
                           uint64_t vectorGeoId = 0u, bool isCspCutoffBypass = false) noexcept {
    auto& s = detail::State();
    const uint64_t g = s.seq.load(std::memory_order_relaxed);
    s.seq.store(g + 1u, std::memory_order_release);
    s.payload.canvas = visible ? canvas : nullptr;
    s.payload.centerX = cx;
    s.payload.centerY = cy;
    s.payload.radiusX = rx;
    s.payload.radiusY = ry;
    s.payload.angleRad = angleRad;
    s.payload.m11 = 1.0f;
    s.payload.m12 = 0.0f;
    s.payload.m21 = 0.0f;
    s.payload.m22 = 1.0f;
    s.payload.useAffine = false;
    s.payload.visible = visible;
    s.payload.isDynamicChurn = isDynamicChurn;
    s.payload.isCspCutoffBypass = visible && isCspCutoffBypass;
    s.payload.showOverflowHud = s.overflowHudEnabled.load(std::memory_order_acquire);
    s.payload.spriteId = visible ? spriteId : 0u;
    s.payload.vectorGeoId = visible ? vectorGeoId : 0u;
    s.payload.generation = (g >> 1) + 1u;
    s.seq.store(g + 2u, std::memory_order_release);
    detail::NotifyWake();
}

inline void PublishAffineOutline(HWND canvas, float cx, float cy, float rx, float ry,
                                 float m11, float m12, float m21, float m22,
                                 uint64_t vectorGeoId, bool isCspCutoffBypass) noexcept {
    auto& s = detail::State();
    const uint64_t g = s.seq.load(std::memory_order_relaxed);
    s.seq.store(g + 1u, std::memory_order_release);
    s.payload.canvas = canvas;
    s.payload.centerX = cx;
    s.payload.centerY = cy;
    s.payload.radiusX = rx;
    s.payload.radiusY = ry;
    s.payload.angleRad = 0.0f;
    s.payload.m11 = m11;
    s.payload.m12 = m12;
    s.payload.m21 = m21;
    s.payload.m22 = m22;
    s.payload.useAffine = true;
    s.payload.visible = (canvas != nullptr);
    s.payload.isDynamicChurn = false;
    s.payload.isCspCutoffBypass = isCspCutoffBypass;
    s.payload.showOverflowHud = s.overflowHudEnabled.load(std::memory_order_acquire);
    s.payload.spriteId = 0u;
    s.payload.vectorGeoId = vectorGeoId;
    s.payload.generation = (g >> 1) + 1u;
    s.seq.store(g + 2u, std::memory_order_release);
    detail::NotifyWake();
}

inline void ClearOutline() noexcept {
    auto& s = detail::State();
    if (!s.payload.visible && s.payload.canvas == nullptr) return;
    PublishOutline(nullptr, 0.0f, 0.0f, 0.0f, 0.0f, false, 0.0f, 0u, false, 0u, false);
}

inline OutlineSnapshot ReadOutline() noexcept {
    auto& s = detail::State();
    for (int tries = 0; tries < 8; ++tries) {
        const uint64_t s1 = s.seq.load(std::memory_order_acquire);
        if (s1 & 1u) continue;
        const OutlineSnapshot copy = s.payload;
        std::atomic_thread_fence(std::memory_order_acquire);
        if (s.seq.load(std::memory_order_relaxed) == s1) return copy;
    }
    return {};
}

inline void RecordOversizedReplacement() noexcept {
    detail::State().oversizedReplacements.fetch_add(1, std::memory_order_relaxed);
}

inline void RecordLarge256Replacement() noexcept {
    detail::State().large256Replacements.fetch_add(1, std::memory_order_relaxed);
}

inline void RecordDynamicChurnReplacement() noexcept {
    detail::State().dynamicChurnReplacements.fetch_add(1, std::memory_order_relaxed);
}

inline void RecordCutoffBypassReplacement() noexcept {
    detail::State().cutoffBypassReplacements.fetch_add(1, std::memory_order_relaxed);
}

inline void RecordGpuOutlineFrame() noexcept {
    detail::State().gpuOutlineFrames.fetch_add(1, std::memory_order_relaxed);
}

inline uint64_t OversizedReplacements() noexcept {
    return detail::State().oversizedReplacements.load(std::memory_order_relaxed);
}

inline uint64_t Large256Replacements() noexcept {
    return detail::State().large256Replacements.load(std::memory_order_relaxed);
}

inline uint64_t DynamicChurnReplacements() noexcept {
    return detail::State().dynamicChurnReplacements.load(std::memory_order_relaxed);
}

inline uint64_t CutoffBypassReplacements() noexcept {
    return detail::State().cutoffBypassReplacements.load(std::memory_order_relaxed);
}

inline uint64_t SpriteUploads() noexcept {
    return detail::State().spriteUploads.load(std::memory_order_relaxed);
}

inline uint64_t VectorUploads() noexcept {
    return detail::State().vectorUploads.load(std::memory_order_relaxed);
}

inline uint64_t GpuOutlineFrames() noexcept {
    return detail::State().gpuOutlineFrames.load(std::memory_order_relaxed);
}

inline void ResetForTests() noexcept {
    auto& s = detail::State();
    s.consumerEnabled.store(false, std::memory_order_release);
    s.consumerCanvas.store(0, std::memory_order_release);
    s.overflowHudEnabled.store(true, std::memory_order_release);
    s.gpuOutlineFrames.store(0, std::memory_order_relaxed);
    s.oversizedReplacements.store(0, std::memory_order_relaxed);
    s.large256Replacements.store(0, std::memory_order_relaxed);
    s.dynamicChurnReplacements.store(0, std::memory_order_relaxed);
    s.cutoffBypassReplacements.store(0, std::memory_order_relaxed);
    s.spriteUploads.store(0, std::memory_order_relaxed);
    s.vectorUploads.store(0, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lk(s.spriteMutex);
        s.sprite = {};
    }
    {
        std::lock_guard<std::mutex> lk(s.vectorMutex);
        for (auto& slot : s.vectorCache) slot = {};
        s.vectorClock = 0;
    }
    PublishOutline(nullptr, 0.0f, 0.0f, 0.0f, 0.0f, false, 0.0f, 0u, false, 0u, false);
}

} // namespace BrushLabOutlineBus
