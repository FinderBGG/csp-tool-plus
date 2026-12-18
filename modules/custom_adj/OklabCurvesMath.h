#pragma once

#include "ok_color.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace OklabCurvesMath
{
inline constexpr uint32_t kParamMagic = 0x4F4B4301u; // "OKC\x01"
inline constexpr size_t kChannelCount = 4;           // 0:L, 1:C, 2:a, 3:b
inline constexpr size_t kMinPoints = 2;
inline constexpr size_t kMaxPoints = 16;
inline constexpr int kCoordMax = 1000;
inline constexpr size_t kLutSize = 1025;
inline constexpr float kChromaScale = 0.35f;
inline constexpr float kAbScale = 0.40f;

struct Point
{
    int x = 0; // 0..1000
    int y = 0; // 0..1000
    bool operator==(const Point& o) const noexcept { return x == o.x && y == o.y; }
    bool operator!=(const Point& o) const noexcept { return !(*this == o); }
};

struct CurveState
{
    std::array<std::vector<Point>, kChannelCount> channels;

    CurveState()
    {
        for (auto& ch : channels)
            ch = {{0, 0}, {kCoordMax, kCoordMax}};
    }

    bool operator==(const CurveState& o) const noexcept { return channels == o.channels; }
};

inline bool IsChannelIdentity(const std::vector<Point>& pts) noexcept
{
    return pts.size() == 2 && pts[0].x == 0 && pts[0].y == 0 &&
        pts[1].x == kCoordMax && pts[1].y == kCoordMax;
}

inline bool IsStateIdentity(const CurveState& s) noexcept
{
    for (const auto& ch : s.channels)
        if (!IsChannelIdentity(ch))
            return false;
    return true;
}

inline std::vector<Point> NormalizeChannel(std::vector<Point> pts)
{
    for (auto& p : pts)
    {
        p.x = (std::clamp)(p.x, 0, kCoordMax);
        p.y = (std::clamp)(p.y, 0, kCoordMax);
    }
    std::sort(pts.begin(), pts.end(), [](const Point& a, const Point& b) {
        return a.x != b.x ? a.x < b.x : a.y < b.y;
    });
    std::vector<Point> dedup;
    dedup.reserve((std::min)(pts.size(), kMaxPoints));
    for (const auto& p : pts)
    {
        if (!dedup.empty() && dedup.back().x == p.x)
            dedup.back().y = p.y;
        else if (dedup.size() < kMaxPoints)
            dedup.push_back(p);
    }
    if (dedup.size() < kMinPoints)
        return {{0, 0}, {kCoordMax, kCoordMax}};
    return dedup;
}

inline std::vector<uint32_t> Serialize(const CurveState& state)
{
    CurveState norm;
    for (size_t c = 0; c < kChannelCount; ++c)
        norm.channels[c] = NormalizeChannel(state.channels[c]);
    std::vector<uint32_t> words;
    size_t totalPts = 0;
    for (const auto& ch : norm.channels) totalPts += ch.size();
    words.reserve(2 + totalPts);
    words.push_back(kParamMagic);
    uint32_t counts = 0;
    for (size_t c = 0; c < kChannelCount; ++c)
        counts |= static_cast<uint32_t>(norm.channels[c].size()) << (c * 8);
    words.push_back(counts);
    for (size_t c = 0; c < kChannelCount; ++c)
    {
        for (const auto& p : norm.channels[c])
            words.push_back((static_cast<uint32_t>(p.x) << 16) | static_cast<uint32_t>(p.y));
    }
    return words;
}

inline CurveState Deserialize(const std::vector<uint32_t>& words)
{
    CurveState state;
    if (words.size() < 2 || words[0] != kParamMagic)
        return state;
    const uint32_t counts = words[1];
    size_t expected = 2;
    std::array<size_t, kChannelCount> n{};
    for (size_t c = 0; c < kChannelCount; ++c)
    {
        n[c] = (counts >> (c * 8)) & 0xFFu;
        if (n[c] < kMinPoints || n[c] > kMaxPoints)
            return CurveState{};
        expected += n[c];
    }
    if (words.size() < expected)
        return CurveState{};
    size_t idx = 2;
    for (size_t c = 0; c < kChannelCount; ++c)
    {
        std::vector<Point> pts;
        pts.reserve(n[c]);
        for (size_t i = 0; i < n[c]; ++i)
        {
            const uint32_t w = words[idx++];
            pts.push_back({static_cast<int>((w >> 16) & 0xFFFFu), static_cast<int>(w & 0xFFFFu)});
        }
        state.channels[c] = NormalizeChannel(std::move(pts));
    }
    return state;
}

// Fritsch-Carlson monotone cubic Hermite spline -> 1025-entry float LUT in [0, 1].
inline std::array<float, kLutSize> BuildChannelLut(const std::vector<Point>& rawPts)
{
    std::array<float, kLutSize> lut{};
    const auto pts = NormalizeChannel(rawPts);
    const size_t n = pts.size();
    std::vector<double> xs(n), ys(n);
    for (size_t i = 0; i < n; ++i)
    {
        xs[i] = pts[i].x / double(kCoordMax);
        ys[i] = pts[i].y / double(kCoordMax);
    }

    std::vector<double> d(n - 1, 0.0);
    std::vector<double> m(n, 0.0);
    for (size_t i = 0; i + 1 < n; ++i)
    {
        const double h = xs[i + 1] - xs[i];
        d[i] = h > 1e-9 ? (ys[i + 1] - ys[i]) / h : 0.0;
    }
    m[0] = d[0];
    m[n - 1] = d[n - 2];
    for (size_t i = 1; i + 1 < n; ++i)
    {
        if (d[i - 1] * d[i] <= 0.0)
            m[i] = 0.0;
        else
            m[i] = 0.5 * (d[i - 1] + d[i]);
    }
    for (size_t i = 0; i + 1 < n; ++i)
    {
        if (std::abs(d[i]) < 1e-12)
        {
            m[i] = 0.0;
            m[i + 1] = 0.0;
        }
        else
        {
            const double a = m[i] / d[i];
            const double b = m[i + 1] / d[i];
            const double r = a * a + b * b;
            if (r > 9.0)
            {
                const double tau = 3.0 / std::sqrt(r);
                m[i] = tau * a * d[i];
                m[i + 1] = tau * b * d[i];
            }
        }
    }

    size_t seg = 0;
    for (size_t k = 0; k < kLutSize; ++k)
    {
        const double x = double(k) / double(kLutSize - 1);
        double y = 0.0;
        if (x <= xs.front())
            y = ys.front();
        else if (x >= xs.back())
            y = ys.back();
        else
        {
            while (seg + 1 < n - 1 && x > xs[seg + 1])
                ++seg;
            const double h = xs[seg + 1] - xs[seg];
            if (h <= 1e-9)
                y = ys[seg];
            else
            {
                const double t = (x - xs[seg]) / h;
                const double t2 = t * t;
                const double t3 = t2 * t;
                const double h00 = 2.0 * t3 - 3.0 * t2 + 1.0;
                const double h10 = t3 - 2.0 * t2 + t;
                const double h01 = -2.0 * t3 + 3.0 * t2;
                const double h11 = t3 - t2;
                y = h00 * ys[seg] + h10 * h * m[seg] + h01 * ys[seg + 1] + h11 * h * m[seg + 1];
            }
        }
        lut[k] = static_cast<float>((std::clamp)(y, 0.0, 1.0));
    }
    return lut;
}

inline float SampleLut(const std::array<float, kLutSize>& lut, float x) noexcept
{
    if (!std::isfinite(x))
        return 0.0f;
    const float clamped = (std::clamp)(x, 0.0f, 1.0f);
    const float pos = clamped * float(kLutSize - 1);
    const size_t i0 = static_cast<size_t>(pos);
    const size_t i1 = i0 + 1 < kLutSize ? i0 + 1 : i0;
    const float f = pos - float(i0);
    return lut[i0] + (lut[i1] - lut[i0]) * f;
}

inline const std::array<float, 256>& SrgbToLinearLut() noexcept
{
    static const std::array<float, 256> table = [] {
        std::array<float, 256> t{};
        for (int i = 0; i < 256; ++i)
            t[static_cast<size_t>(i)] = ok_color::srgb_transfer_function_inv(i / 255.0f);
        return t;
    }();
    return table;
}

inline uint8_t LinearToSrgbByte(float lin) noexcept
{
    if (!std::isfinite(lin) || lin <= 0.0f)
        return 0;
    if (lin >= 1.0f)
        return 255;
    const float s = ok_color::srgb_transfer_function(lin);
    return static_cast<uint8_t>((std::clamp)(static_cast<int>(std::lround(s * 255.0f)), 0, 255));
}

struct CompiledCurves
{
    std::array<std::array<float, kLutSize>, kChannelCount> luts{};
    std::array<bool, kChannelCount> active{};
    bool identity = true;

    static CompiledCurves Build(const CurveState& state)
    {
        CompiledCurves out;
        out.identity = true;
        for (size_t c = 0; c < kChannelCount; ++c)
        {
            out.active[c] = !IsChannelIdentity(state.channels[c]);
            if (out.active[c])
                out.identity = false;
            out.luts[c] = BuildChannelLut(state.channels[c]);
        }
        return out;
    }

    inline void TransformBgrPixel(uint8_t* dst, const uint8_t* src) const noexcept
    {
        if (identity)
        {
            dst[0] = src[0];
            dst[1] = src[1];
            dst[2] = src[2];
            return;
        }
        const auto& s2l = SrgbToLinearLut();
        ok_color::Lab lab = ok_color::linear_srgb_to_oklab({s2l[src[2]], s2l[src[1]], s2l[src[0]]});
        if (active[0])
            lab.L = SampleLut(luts[0], lab.L);
        if (active[1])
        {
            const float c = std::sqrt(lab.a * lab.a + lab.b * lab.b);
            if (c > 1e-6f)
            {
                const float cNew = SampleLut(luts[1], c / kChromaScale) * kChromaScale;
                const float scale = cNew / c;
                lab.a *= scale;
                lab.b *= scale;
            }
        }
        if (active[2])
            lab.a = (SampleLut(luts[2], lab.a / kAbScale + 0.5f) - 0.5f) * kAbScale;
        if (active[3])
            lab.b = (SampleLut(luts[3], lab.b / kAbScale + 0.5f) - 0.5f) * kAbScale;

        ok_color::RGB lin = ok_color::oklab_to_linear_srgb(lab);
        if (lin.r < 0.0f || lin.g < 0.0f || lin.b < 0.0f || lin.r > 1.0f || lin.g > 1.0f || lin.b > 1.0f)
            lin = ok_color::gamut_clip_preserve_chroma(lin);
        dst[2] = LinearToSrgbByte(lin.r);
        dst[1] = LinearToSrgbByte(lin.g);
        dst[0] = LinearToSrgbByte(lin.b);
    }
};
} // namespace OklabCurvesMath
