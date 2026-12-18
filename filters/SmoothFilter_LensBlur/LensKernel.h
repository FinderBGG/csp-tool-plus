#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace lens_kernel {

struct TapOffset {
    int32_t dx;
    int32_t dy;
};

struct LensKernelPlan {
    int32_t intRadius = 0;
    int32_t totalPixels = 0;

    // Contiguous tap buffer partitioned by block size:
    // [0 .. off16x4)           : 16x16 blocks (area 256)
    // [off16x4 .. off4x4)      : 16x4  blocks (area 64)
    // [off4x4  .. off4x1)      : 4x4   blocks (area 16)
    // [off4x1  .. off1x4)      : 4x1   strips (area 4)
    // [off1x4  .. off1x1)      : 1x4   strips (area 4)
    // [off1x1  .. totalTaps)   : 1x1   pixels (area 1)
    uint32_t count16x16 = 0;
    uint32_t count16x4  = 0;
    uint32_t count4x4   = 0;
    uint32_t count4x1   = 0;
    uint32_t count1x4   = 0;
    uint32_t count1x1   = 0;

    std::vector<TapOffset> taps;
    std::vector<uint8_t> mask; // (2*intRadius + 1)^2 binary aperture mask
};

inline double ComputeGamma(double brightness) noexcept {
    const double b = std::clamp(brightness, 0.0, 100.0);
    return 2.2 + b * 0.2; // Exact native CSP PWLensBlurFilterPass: 2.2 .. 22.2
}

inline double ComputeScaleK(double gamma) noexcept {
    // Keep both (1/255 * k)^gamma and 32000 * k^gamma comfortably within float32 normal range.
    return std::exp2(std::clamp((gamma - 2.2) * 0.2, 0.0, 4.0));
}

// Exact 360-vertex rounded & rotated N-gon aperture contour matching
// CSP 5.2.1 PWLensBlurFilterPass (0x2f02be0..0x2f02f8e).
inline std::array<std::pair<double, double>, 360> BuildAperturePolygon(
    double radius,
    int sides,
    double roundness,
    int angleDeg) noexcept
{
    constexpr double kPi = 3.14159265358979323846;
    constexpr double kDegToRad = kPi / 180.0;

    const double R = std::clamp(radius, 0.0, 100.0);
    const double flatness = 1.0 - std::clamp(roundness, 0.0, 100.0) / 100.0;
    const int step = (sides >= 3 && (360 / sides) > 0) ? (360 / sides) : 60;

    std::array<double, 451> sinTab{};
    for (int d = 0; d <= 450; ++d) {
        sinTab[d] = std::sin(static_cast<double>(d) * kDegToRad);
    }
    auto sinDeg = [&](int d) noexcept -> double { return sinTab[d]; };
    auto cosDeg = [&](int d) noexcept -> double { return sinTab[d + 90]; };

    std::array<std::pair<double, double>, 360> verts{};
    int nextDeg = 0;
    bool past180 = false;
    double x0 = 0.0, y0 = 0.0;
    double slope = 0.0, perpSlope = 0.0;

    for (int deg = 0; deg <= 180; ++deg) {
        if (deg % step == 0) {
            nextDeg += step;
            x0 = R * cosDeg(deg);
            y0 = R * sinDeg(deg);
            if (nextDeg > 180) {
                past180 = true;
            } else {
                const double x1 = R * cosDeg(nextDeg);
                const double y1 = R * sinDeg(nextDeg);
                slope = (y1 - y0) / (x1 - x0);
                if (slope != 0.0) {
                    perpSlope = -1.0 / slope;
                }
            }
        }

        double x = R * cosDeg(deg);
        double y = R * sinDeg(deg);
        double dx = 0.0;
        double dy = 0.0;

        if (slope == 0.0) {
            dy = std::fabs(y - y0);
        } else if (past180) {
            dx = std::fabs(x - x0);
        } else {
            const double num = std::fabs((y - slope * x) - (y0 - slope * x0));
            const double dist = num / std::sqrt(slope * slope + 1.0);
            dx = dist / std::sqrt(perpSlope * perpSlope + 1.0);
            dy = std::fabs(dx * perpSlope);
        }

        if (slope > 0.0 || past180) {
            x += flatness * dx;
        } else {
            x -= flatness * dx;
        }
        y -= flatness * dy;

        if (deg == 0 || deg == 180) {
            verts[deg] = { x, 0.0 };
        } else {
            verts[deg] = { x, y };
            verts[360 - deg] = { x, -y };
        }
    }

    const int rot = ((angleDeg % 360) + 360) % 360;
    const double ca = cosDeg(rot);
    const double sa = sinDeg(rot);
    for (int i = 0; i < 360; ++i) {
        const double vx = verts[i].first;
        const double vy = verts[i].second;
        verts[i].first  = vx * ca - vy * sa;
        verts[i].second = vy * ca + vx * sa;
    }
    return verts;
}

inline bool PointInAperturePolygon(
    const std::array<std::pair<double, double>, 360>& poly,
    double px,
    double py) noexcept
{
    bool inside = false;
    for (int i = 0, j = 359; i < 360; j = i++) {
        const double xi = poly[i].first;
        const double yi = poly[i].second;
        const double xj = poly[j].first;
        const double yj = poly[j].second;

        // Include points lying directly on a polygon edge.
        const double dx = xj - xi;
        const double dy = yj - yi;
        const double lenSq = dx * dx + dy * dy;
        if (lenSq > 1e-18) {
            const double cross = (px - xi) * dy - (py - yi) * dx;
            if (cross * cross <= 1e-16 * lenSq) {
                const double dot = (px - xi) * dx + (py - yi) * dy;
                if (dot >= -1e-9 && dot <= lenSq + 1e-9) {
                    return true;
                }
            }
        }

        const bool crosses = ((yi > py) != (yj > py));
        if (crosses) {
            const double xIntersect = xj + (py - yj) * (xi - xj) / (yi - yj);
            if (px < xIntersect) {
                inside = !inside;
            }
        }
    }
    return inside;
}

// Rasterizes the exact aperture mask and greedily tiles it into disjoint
// additive-only blocks (16x16, 16x4, 4x4, 4x1, 1x1) with zero overlap.
inline LensKernelPlan BuildLensKernelPlan(
    double radius,
    int sides,
    double roundness,
    int angleDeg)
{
    LensKernelPlan plan{};
    const double clampedR = std::clamp(radius, 0.0, 100.0);
    const int iR = static_cast<int>(clampedR);
    plan.intRadius = iR;

    const int side = 2 * iR + 1;
    plan.mask.assign(static_cast<size_t>(side) * static_cast<size_t>(side), 0u);

    if (iR <= 0) {
        plan.mask[0] = 1u;
        plan.totalPixels = 1;
        plan.count1x1 = 1;
        plan.taps.push_back({ 0, 0 });
        return plan;
    }

    const auto poly = BuildAperturePolygon(clampedR, sides, roundness, angleDeg);
    int total = 0;
    for (int y = 0; y < side; ++y) {
        const double dy = static_cast<double>(y - iR);
        for (int x = 0; x < side; ++x) {
            const double dx = static_cast<double>(x - iR);
            if (PointInAperturePolygon(poly, dx, dy)) {
                plan.mask[static_cast<size_t>(y) * side + x] = 1u;
                ++total;
            }
        }
    }
    if (plan.mask[static_cast<size_t>(iR) * side + iR] == 0u) {
        plan.mask[static_cast<size_t>(iR) * side + iR] = 1u;
        ++total;
    }
    plan.totalPixels = total;

    std::vector<uint8_t> avail = plan.mask;

    auto extractBlocks = [&](int bw, int bh, std::vector<TapOffset>& out) {
        if (side < bw || side < bh) return;
        for (int y = 0; y <= side - bh; ++y) {
            for (int x = 0; x <= side - bw; ++x) {
                bool full = true;
                for (int j = 0; j < bh && full; ++j) {
                    const uint8_t* row = avail.data() + static_cast<size_t>(y + j) * side + x;
                    for (int i = 0; i < bw; ++i) {
                        if (!row[i]) {
                            full = false;
                            break;
                        }
                    }
                }
                if (full) {
                    for (int j = 0; j < bh; ++j) {
                        uint8_t* row = avail.data() + static_cast<size_t>(y + j) * side + x;
                        for (int i = 0; i < bw; ++i) row[i] = 0u;
                    }
                    out.push_back({ x - iR, y - iR });
                    x += bw - 1;
                }
            }
        }
    };

    std::vector<TapOffset> t16x16, t16x4, t4x4, t4x1, t1x4, t1x1;
    extractBlocks(16, 16, t16x16);
    extractBlocks(16, 4, t16x4);
    extractBlocks(4, 4, t4x4);
    extractBlocks(4, 1, t4x1);
    extractBlocks(1, 4, t1x4);
    for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) {
            if (avail[static_cast<size_t>(y) * side + x]) {
                t1x1.push_back({ x - iR, y - iR });
            }
        }
    }

    plan.count16x16 = static_cast<uint32_t>(t16x16.size());
    plan.count16x4  = static_cast<uint32_t>(t16x4.size());
    plan.count4x4   = static_cast<uint32_t>(t4x4.size());
    plan.count4x1   = static_cast<uint32_t>(t4x1.size());
    plan.count1x4   = static_cast<uint32_t>(t1x4.size());
    plan.count1x1   = static_cast<uint32_t>(t1x1.size());

    plan.taps.reserve(t16x16.size() + t16x4.size() + t4x4.size() + t4x1.size() + t1x4.size() + t1x1.size());
    plan.taps.insert(plan.taps.end(), t16x16.begin(), t16x16.end());
    plan.taps.insert(plan.taps.end(), t16x4.begin(),  t16x4.end());
    plan.taps.insert(plan.taps.end(), t4x4.begin(),   t4x4.end());
    plan.taps.insert(plan.taps.end(), t4x1.begin(),   t4x1.end());
    plan.taps.insert(plan.taps.end(), t1x4.begin(),   t1x4.end());
    plan.taps.insert(plan.taps.end(), t1x1.begin(),   t1x1.end());
    return plan;
}

} // namespace lens_kernel
