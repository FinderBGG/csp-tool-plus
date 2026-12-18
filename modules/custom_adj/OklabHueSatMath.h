#pragma once

#include "ok_color.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace OklabHueSatMath
{
inline constexpr uint32_t kParamMagic = 0x4F4B4801u; // "OKH\x01"
inline constexpr size_t kBandCount = 7;              // 0:Master, 1..6: R,Y,G,C,B,M
inline constexpr size_t kColorBandCount = 6;
inline constexpr size_t kWordCount = 21;

struct BandAdjust
{
    int hue = 0;        // -180..+180 deg
    int saturation = 0; // -100..+100 %
    int lightness = 0;  // -100..+100 %
    bool operator==(const BandAdjust& o) const noexcept
    {
        return hue == o.hue && saturation == o.saturation && lightness == o.lightness;
    }
};

struct HueRange
{
    // Cyclic degrees [0, 360): outerLow -> innerLow -> innerHigh -> outerHigh
    int outerLow = 0;
    int innerLow = 0;
    int innerHigh = 0;
    int outerHigh = 0;
    bool operator==(const HueRange& o) const noexcept
    {
        return outerLow == o.outerLow && innerLow == o.innerLow &&
            innerHigh == o.innerHigh && outerHigh == o.outerHigh;
    }
};

inline int WrapDeg(int d) noexcept
{
    const int r = d % 360;
    return r < 0 ? r + 360 : r;
}

inline float WrapDegF(float d) noexcept
{
    const float r = std::fmod(d, 360.0f);
    return r < 0.0f ? r + 360.0f : r;
}

inline int CyclicSpan(int from, int to) noexcept
{
    return WrapDeg(to - from);
}

inline HueRange MakeRangeFromCenter(int centerDeg, int innerHalf = 15, int falloff = 15) noexcept
{
    return {
        WrapDeg(centerDeg - innerHalf - falloff),
        WrapDeg(centerDeg - innerHalf),
        WrapDeg(centerDeg + innerHalf),
        WrapDeg(centerDeg + innerHalf + falloff)
    };
}

// Perceptually accurate OKLab primary hue centers (in degrees):
// Red ~29, Yellow ~105, Green ~145, Cyan ~198, Blue ~264, Magenta ~328
inline std::array<HueRange, kColorBandCount> DefaultRanges() noexcept
{
    return {
        MakeRangeFromCenter(29, 18, 18),  // Reds
        MakeRangeFromCenter(105, 16, 16), // Yellows
        MakeRangeFromCenter(145, 18, 18), // Greens
        MakeRangeFromCenter(198, 18, 18), // Cyans
        MakeRangeFromCenter(264, 18, 18), // Blues
        MakeRangeFromCenter(328, 18, 18)  // Magentas
    };
}

struct HueSatState
{
    bool colorize = false;
    std::array<BandAdjust, kBandCount> bands{};
    std::array<HueRange, kColorBandCount> ranges = DefaultRanges();

    bool operator==(const HueSatState& o) const noexcept
    {
        return colorize == o.colorize && bands == o.bands && ranges == o.ranges;
    }
};

inline HueRange NormalizeRange(HueRange r, const HueRange& fallback) noexcept
{
    r.outerLow = WrapDeg(r.outerLow);
    r.innerLow = WrapDeg(r.innerLow);
    r.innerHigh = WrapDeg(r.innerHigh);
    r.outerHigh = WrapDeg(r.outerHigh);
    const int s1 = CyclicSpan(r.outerLow, r.innerLow);
    const int s2 = CyclicSpan(r.innerLow, r.innerHigh);
    const int s3 = CyclicSpan(r.innerHigh, r.outerHigh);
    if (s1 + s2 + s3 >= 359 || (s2 == 0 && s1 == 0 && s3 == 0))
        return fallback;
    return r;
}

inline HueSatState NormalizeState(HueSatState s) noexcept
{
    const auto def = DefaultRanges();
    for (auto& b : s.bands)
    {
        b.hue = (std::clamp)(b.hue, -180, 180);
        b.saturation = (std::clamp)(b.saturation, -100, 100);
        b.lightness = (std::clamp)(b.lightness, -100, 100);
    }
    for (size_t i = 0; i < kColorBandCount; ++i)
        s.ranges[i] = NormalizeRange(s.ranges[i], def[i]);
    return s;
}

inline bool IsIdentity(const HueSatState& s) noexcept
{
    if (s.colorize)
        return false;
    for (const auto& b : s.bands)
        if (b.hue != 0 || b.saturation != 0 || b.lightness != 0)
            return false;
    return true;
}

inline std::vector<uint32_t> Serialize(const HueSatState& raw)
{
    const HueSatState s = NormalizeState(raw);
    std::vector<uint32_t> words;
    words.reserve(kWordCount);
    words.push_back(kParamMagic);
    words.push_back(s.colorize ? 1u : 0u);
    for (const auto& b : s.bands)
    {
        const uint32_t h = static_cast<uint32_t>(b.hue + 180) & 0x3FFu;
        const uint32_t sat = static_cast<uint32_t>(b.saturation + 100) & 0x3FFu;
        const uint32_t l = static_cast<uint32_t>(b.lightness + 100) & 0x3FFu;
        words.push_back(h | (sat << 10) | (l << 20));
    }
    for (const auto& r : s.ranges)
    {
        words.push_back((static_cast<uint32_t>(r.outerLow) << 16) | static_cast<uint32_t>(r.innerLow));
        words.push_back((static_cast<uint32_t>(r.innerHigh) << 16) | static_cast<uint32_t>(r.outerHigh));
    }
    return words;
}

inline HueSatState Deserialize(const std::vector<uint32_t>& words)
{
    HueSatState s;
    if (words.size() < kWordCount || words[0] != kParamMagic)
        return s;
    s.colorize = (words[1] & 1u) != 0;
    size_t idx = 2;
    for (auto& b : s.bands)
    {
        const uint32_t w = words[idx++];
        b.hue = static_cast<int>(w & 0x3FFu) - 180;
        b.saturation = static_cast<int>((w >> 10) & 0x3FFu) - 100;
        b.lightness = static_cast<int>((w >> 20) & 0x3FFu) - 100;
    }
    for (auto& r : s.ranges)
    {
        const uint32_t w0 = words[idx++];
        const uint32_t w1 = words[idx++];
        r.outerLow = static_cast<int>((w0 >> 16) & 0xFFFFu);
        r.innerLow = static_cast<int>(w0 & 0xFFFFu);
        r.innerHigh = static_cast<int>((w1 >> 16) & 0xFFFFu);
        r.outerHigh = static_cast<int>(w1 & 0xFFFFu);
    }
    return NormalizeState(s);
}

inline float SmoothStep(float t) noexcept
{
    t = (std::clamp)(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

inline float BandWeight(float hueDeg, const HueRange& r) noexcept
{
    const float h = WrapDegF(hueDeg);
    const float dFromOuter = WrapDegF(h - float(r.outerLow));
    const float spanRise = float(CyclicSpan(r.outerLow, r.innerLow));
    const float spanFlat = float(CyclicSpan(r.innerLow, r.innerHigh));
    const float spanFall = float(CyclicSpan(r.innerHigh, r.outerHigh));
    const float total = spanRise + spanFlat + spanFall;
    if (dFromOuter > total)
        return 0.0f;
    if (dFromOuter < spanRise)
        return spanRise > 1e-4f ? SmoothStep(dFromOuter / spanRise) : 1.0f;
    if (dFromOuter <= spanRise + spanFlat)
        return 1.0f;
    const float down = dFromOuter - (spanRise + spanFlat);
    return spanFall > 1e-4f ? 1.0f - SmoothStep(down / spanFall) : 0.0f;
}

inline int FindNearestColorBand(float hueDeg) noexcept
{
    const auto def = DefaultRanges();
    int best = 1;
    float bestDist = 360.0f;
    const float h = WrapDegF(hueDeg);
    for (size_t i = 0; i < kColorBandCount; ++i)
    {
        const float center = WrapDegF(float(def[i].innerLow) + 0.5f * float(CyclicSpan(def[i].innerLow, def[i].innerHigh)));
        float diff = std::abs(h - center);
        if (diff > 180.0f) diff = 360.0f - diff;
        if (diff < bestDist)
        {
            bestDist = diff;
            best = static_cast<int>(i + 1);
        }
    }
    return best;
}

inline HueRange ExpandRangeWithHue(const HueRange& r, int sampleDeg) noexcept
{
    const int s = WrapDeg(sampleDeg);
    const int dOuter = CyclicSpan(r.outerLow, s);
    const int s1 = CyclicSpan(r.outerLow, r.innerLow);
    const int s2 = CyclicSpan(r.innerLow, r.innerHigh);
    const int s3 = CyclicSpan(r.innerHigh, r.outerHigh);
    if (dOuter >= s1 && dOuter <= s1 + s2)
        return r;
    const int distFromInnerLow = CyclicSpan(s, r.innerLow);
    const int distFromInnerHigh = CyclicSpan(r.innerHigh, s);
    HueRange out = r;
    if (distFromInnerLow <= distFromInnerHigh)
    {
        const int falloff = (std::max)(s1, 10);
        out.innerLow = s;
        out.outerLow = WrapDeg(s - falloff);
    }
    else
    {
        const int falloff = (std::max)(s3, 10);
        out.innerHigh = s;
        out.outerHigh = WrapDeg(s + falloff);
    }
    return NormalizeRange(out, r);
}

inline HueRange NarrowRangeWithHue(const HueRange& r, int sampleDeg) noexcept
{
    const int s = WrapDeg(sampleDeg);
    const int s1 = CyclicSpan(r.outerLow, r.innerLow);
    const int s2 = CyclicSpan(r.innerLow, r.innerHigh);
    const int s3 = CyclicSpan(r.innerHigh, r.outerHigh);
    const int total = s1 + s2 + s3;
    const int dOuter = CyclicSpan(r.outerLow, s);
    if (dOuter >= total)
        return r;
    HueRange out = r;
    if (dOuter < total / 2)
    {
        out.outerLow = WrapDeg(s + 2);
        if (CyclicSpan(out.outerLow, out.innerLow) > 180)
            out.innerLow = WrapDeg(out.outerLow + 5);
    }
    else
    {
        out.outerHigh = WrapDeg(s - 2);
        if (CyclicSpan(out.innerHigh, out.outerHigh) > 180)
            out.innerHigh = WrapDeg(out.outerHigh - 5);
    }
    return NormalizeRange(out, r);
}

struct CompiledHueSat
{
    HueSatState state;
    bool identity = true;
    std::array<bool, kColorBandCount> bandActive{};

    static CompiledHueSat Build(const HueSatState& raw) noexcept
    {
        CompiledHueSat c;
        c.state = NormalizeState(raw);
        c.identity = IsIdentity(c.state);
        for (size_t i = 0; i < kColorBandCount; ++i)
        {
            const auto& b = c.state.bands[i + 1];
            c.bandActive[i] = (b.hue != 0 || b.saturation != 0 || b.lightness != 0);
        }
        return c;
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
        const ok_color::RGB rgbIn{src[2] / 255.0f, src[1] / 255.0f, src[0] / 255.0f};
        ok_color::HSL hsl = ok_color::srgb_to_okhsl(rgbIn);
        if (!std::isfinite(hsl.h)) hsl.h = 0.0f;
        if (!std::isfinite(hsl.s)) hsl.s = 0.0f;
        if (!std::isfinite(hsl.l)) hsl.l = 0.0f;

        float h = hsl.h;
        float s = (std::clamp)(hsl.s, 0.0f, 1.0f);
        float l = (std::clamp)(hsl.l, 0.0f, 1.0f);

        if (state.colorize)
        {
            const auto& m = state.bands[0];
            h = WrapDegF(float(m.hue)) / 360.0f;
            s = (std::clamp)((float(m.saturation) + 100.0f) * 0.005f, 0.0f, 1.0f);
            const float dl = float(m.lightness) * 0.01f;
            l = dl >= 0.0f ? (l + (1.0f - l) * dl) : (l * (1.0f + dl));
        }
        else
        {
            float dH = float(state.bands[0].hue);
            float dS = float(state.bands[0].saturation);
            float dL = float(state.bands[0].lightness);
            if (s > 1e-4f)
            {
                const float hueDeg = h * 360.0f;
                for (size_t i = 0; i < kColorBandCount; ++i)
                {
                    if (!bandActive[i])
                        continue;
                    const float w = BandWeight(hueDeg, state.ranges[i]);
                    if (w > 0.0f)
                    {
                        const auto& b = state.bands[i + 1];
                        dH += w * float(b.hue);
                        dS += w * float(b.saturation);
                        dL += w * float(b.lightness);
                    }
                }
            }
            if (s > 1e-4f && std::abs(dH) > 1e-4f)
                h = WrapDegF(h * 360.0f + dH) / 360.0f;

            const float dsNorm = (std::clamp)(dS, -100.0f, 100.0f) * 0.01f;
            if (dsNorm < 0.0f)
                s = s * (1.0f + dsNorm);
            else if (dsNorm > 0.0f && s > 1e-4f)
                s = (std::clamp)(s + (1.0f - s) * dsNorm * (0.25f + 0.75f * std::sqrt(s)), 0.0f, 1.0f);

            const float dlNorm = (std::clamp)(dL, -100.0f, 100.0f) * 0.01f;
            if (dlNorm >= 0.0f)
                l = l + (1.0f - l) * dlNorm;
            else
                l = l * (1.0f + dlNorm);
        }

        h = WrapDegF(h * 360.0f) / 360.0f;
        s = (std::clamp)(s, 0.0f, 1.0f);
        l = (std::clamp)(l, 0.0f, 1.0f);

        const ok_color::RGB rgbOut = ok_color::okhsl_to_srgb({h, s, l});
        auto toByte = [](float v) -> uint8_t {
            if (!std::isfinite(v) || v <= 0.0f) return 0;
            if (v >= 1.0f) return 255;
            return static_cast<uint8_t>((std::clamp)(static_cast<int>(std::lround(v * 255.0f)), 0, 255));
        };
        dst[2] = toByte(rgbOut.r);
        dst[1] = toByte(rgbOut.g);
        dst[0] = toByte(rgbOut.b);
    }
};
} // namespace OklabHueSatMath
