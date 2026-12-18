#pragma once
// Copyright (c) 2021 Björn Ottosson
//
// Permission is hereby granted, free of charge, to any person obtaining a copy of
// this software and associated documentation files (the "Software"), to deal in
// the Software without restriction, including without limitation the rights to
// use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
// of the Software, and to permit persons to whom the Software is furnished to do
// so, subject to the following conditions:
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#include <cfloat>
#include <cmath>

namespace ok_color
{

struct Lab { float L; float a; float b; };
struct RGB { float r; float g; float b; };
struct HSV { float h; float s; float v; };
struct HSL { float h; float s; float l; };
struct LC  { float L; float C; };

// Alternative representation of (L_cusp, C_cusp)
// Encoded so S = C_cusp/L_cusp and T = C_cusp/(1-L_cusp)
// The maximum value for C in the triangle is then found as fmin(S*L, T*(1-L)), for a given L
struct ST { float S; float T; };

inline constexpr float pi = 3.1415926535897932384626433832795028841971693993751058209749445923078164062f;

inline float clamp(float x, float minVal, float maxVal) noexcept
{
    if (x < minVal)
        return minVal;
    if (x > maxVal)
        return maxVal;
    return x;
}

inline float sgn(float x) noexcept
{
    return static_cast<float>(0.f < x) - static_cast<float>(x < 0.f);
}

inline float srgb_transfer_function(float a) noexcept
{
    return 0.0031308f >= a ? 12.92f * a : 1.055f * std::pow(a, 0.4166666666666667f) - 0.055f;
}

inline float srgb_transfer_function_inv(float a) noexcept
{
    return 0.04045f < a ? std::pow((a + 0.055f) / 1.055f, 2.4f) : a / 12.92f;
}

inline Lab linear_srgb_to_oklab(RGB c) noexcept
{
    const float l = 0.4122214708f * c.r + 0.5363325363f * c.g + 0.0514459929f * c.b;
    const float m = 0.2119034982f * c.r + 0.6806995451f * c.g + 0.1073969566f * c.b;
    const float s = 0.0883024619f * c.r + 0.2817188376f * c.g + 0.6299787005f * c.b;

    const float l_ = std::cbrt(l);
    const float m_ = std::cbrt(m);
    const float s_ = std::cbrt(s);

    return {
        0.2104542553f * l_ + 0.7936177850f * m_ - 0.0040720468f * s_,
        1.9779984951f * l_ - 2.4285922050f * m_ + 0.4505937099f * s_,
        0.0259040371f * l_ + 0.7827717662f * m_ - 0.8086757660f * s_,
    };
}

inline RGB oklab_to_linear_srgb(Lab c) noexcept
{
    const float l_ = c.L + 0.3963377774f * c.a + 0.2158037573f * c.b;
    const float m_ = c.L - 0.1055613458f * c.a - 0.0638541728f * c.b;
    const float s_ = c.L - 0.0894841775f * c.a - 1.2914855480f * c.b;

    const float l = l_ * l_ * l_;
    const float m = m_ * m_ * m_;
    const float s = s_ * s_ * s_;

    return {
        +4.0767416621f * l - 3.3077115913f * m + 0.2309699292f * s,
        -1.2684380046f * l + 2.6097574011f * m - 0.3413193965f * s,
        -0.0041960863f * l - 0.7034186147f * m + 1.7076147010f * s,
    };
}

inline float compute_max_saturation(float a, float b) noexcept
{
    float k0, k1, k2, k3, k4, wl, wm, ws;

    if (-1.88170328f * a - 0.80936493f * b > 1.f)
    {
        k0 = +1.19086277f; k1 = +1.76576728f; k2 = +0.59662641f; k3 = +0.75515197f; k4 = +0.56771245f;
        wl = +4.0767416621f; wm = -3.3077115913f; ws = +0.2309699292f;
    }
    else if (1.81444104f * a - 1.19445276f * b > 1.f)
    {
        k0 = +0.73956515f; k1 = -0.45954404f; k2 = +0.08285427f; k3 = +0.12541070f; k4 = +0.14503204f;
        wl = -1.2684380046f; wm = +2.6097574011f; ws = -0.3413193965f;
    }
    else
    {
        k0 = +1.35733652f; k1 = -0.00915799f; k2 = -1.15130210f; k3 = -0.50559606f; k4 = +0.00692167f;
        wl = -0.0041960863f; wm = -0.7034186147f; ws = +1.7076147010f;
    }

    float S = k0 + k1 * a + k2 * b + k3 * a * a + k4 * a * b;

    const float k_l = +0.3963377774f * a + 0.2158037573f * b;
    const float k_m = -0.1055613458f * a - 0.0638541728f * b;
    const float k_s = -0.0894841775f * a - 1.2914855480f * b;

    {
        const float l_ = 1.f + S * k_l;
        const float m_ = 1.f + S * k_m;
        const float s_ = 1.f + S * k_s;

        const float l = l_ * l_ * l_;
        const float m = m_ * m_ * m_;
        const float s = s_ * s_ * s_;

        const float l_dS = 3.f * k_l * l_ * l_;
        const float m_dS = 3.f * k_m * m_ * m_;
        const float s_dS = 3.f * k_s * s_ * s_;

        const float l_dS2 = 6.f * k_l * k_l * l_;
        const float m_dS2 = 6.f * k_m * k_m * m_;
        const float s_dS2 = 6.f * k_s * k_s * s_;

        const float f  = wl * l     + wm * m     + ws * s;
        const float f1 = wl * l_dS  + wm * m_dS  + ws * s_dS;
        const float f2 = wl * l_dS2 + wm * m_dS2 + ws * s_dS2;

        S = S - f * f1 / (f1 * f1 - 0.5f * f * f2);
    }

    return S;
}

inline LC find_cusp(float a, float b) noexcept
{
    const float S_cusp = compute_max_saturation(a, b);
    const RGB rgb_at_max = oklab_to_linear_srgb({ 1.f, S_cusp * a, S_cusp * b });
    const float L_cusp = std::cbrt(1.f / std::fmax(std::fmax(rgb_at_max.r, rgb_at_max.g), rgb_at_max.b));
    const float C_cusp = L_cusp * S_cusp;
    return { L_cusp, C_cusp };
}

inline float find_gamut_intersection(float a, float b, float L1, float C1, float L0, LC cusp) noexcept
{
    float t;
    if (((L1 - L0) * cusp.C - (cusp.L - L0) * C1) <= 0.f)
    {
        t = cusp.C * L0 / (C1 * cusp.L + cusp.C * (L0 - L1));
    }
    else
    {
        t = cusp.C * (L0 - 1.f) / (C1 * (cusp.L - 1.f) + cusp.C * (L0 - L1));

        {
            const float dL = L1 - L0;
            const float dC = C1;

            const float k_l = +0.3963377774f * a + 0.2158037573f * b;
            const float k_m = -0.1055613458f * a - 0.0638541728f * b;
            const float k_s = -0.0894841775f * a - 1.2914855480f * b;

            const float l_dt = dL + dC * k_l;
            const float m_dt = dL + dC * k_m;
            const float s_dt = dL + dC * k_s;

            {
                const float L = L0 * (1.f - t) + t * L1;
                const float C = t * C1;

                const float l_ = L + C * k_l;
                const float m_ = L + C * k_m;
                const float s_ = L + C * k_s;

                const float l = l_ * l_ * l_;
                const float m = m_ * m_ * m_;
                const float s = s_ * s_ * s_;

                const float ldt = 3.f * l_dt * l_ * l_;
                const float mdt = 3.f * m_dt * m_ * m_;
                const float sdt = 3.f * s_dt * s_ * s_;

                const float ldt2 = 6.f * l_dt * l_dt * l_;
                const float mdt2 = 6.f * m_dt * m_dt * m_;
                const float sdt2 = 6.f * s_dt * s_dt * s_;

                const float r  = 4.0767416621f * l    - 3.3077115913f * m    + 0.2309699292f * s - 1.f;
                const float r1 = 4.0767416621f * ldt  - 3.3077115913f * mdt  + 0.2309699292f * sdt;
                const float r2 = 4.0767416621f * ldt2 - 3.3077115913f * mdt2 + 0.2309699292f * sdt2;

                const float u_r = r1 / (r1 * r1 - 0.5f * r * r2);
                float t_r = -r * u_r;

                const float g  = -1.2684380046f * l    + 2.6097574011f * m    - 0.3413193965f * s - 1.f;
                const float g1 = -1.2684380046f * ldt  + 2.6097574011f * mdt  - 0.3413193965f * sdt;
                const float g2 = -1.2684380046f * ldt2 + 2.6097574011f * mdt2 - 0.3413193965f * sdt2;

                const float u_g = g1 / (g1 * g1 - 0.5f * g * g2);
                float t_g = -g * u_g;

                const float bl  = -0.0041960863f * l    - 0.7034186147f * m    + 1.7076147010f * s - 1.f;
                const float bl1 = -0.0041960863f * ldt  - 0.7034186147f * mdt  + 1.7076147010f * sdt;
                const float bl2 = -0.0041960863f * ldt2 - 0.7034186147f * mdt2 + 1.7076147010f * sdt2;

                const float u_b = bl1 / (bl1 * bl1 - 0.5f * bl * bl2);
                float t_b = -bl * u_b;

                t_r = u_r >= 0.f ? t_r : FLT_MAX;
                t_g = u_g >= 0.f ? t_g : FLT_MAX;
                t_b = u_b >= 0.f ? t_b : FLT_MAX;

                t += std::fmin(t_r, std::fmin(t_g, t_b));
            }
        }
    }

    return t;
}

inline float find_gamut_intersection(float a, float b, float L1, float C1, float L0) noexcept
{
    const LC cusp = find_cusp(a, b);
    return find_gamut_intersection(a, b, L1, C1, L0, cusp);
}

inline RGB gamut_clip_preserve_chroma(RGB rgb) noexcept
{
    if (rgb.r < 1.f && rgb.g < 1.f && rgb.b < 1.f && rgb.r > 0.f && rgb.g > 0.f && rgb.b > 0.f)
        return rgb;

    const Lab lab = linear_srgb_to_oklab(rgb);

    const float L = lab.L;
    constexpr float eps = 0.00001f;
    const float C = std::fmax(eps, std::sqrt(lab.a * lab.a + lab.b * lab.b));
    const float a_ = lab.a / C;
    const float b_ = lab.b / C;

    const float L0 = clamp(L, 0.f, 1.f);

    const float t = find_gamut_intersection(a_, b_, L, C, L0);
    const float L_clipped = L0 * (1.f - t) + t * L;
    const float C_clipped = t * C;

    return oklab_to_linear_srgb({ L_clipped, C_clipped * a_, C_clipped * b_ });
}

inline RGB gamut_clip_project_to_0_5(RGB rgb) noexcept
{
    if (rgb.r < 1.f && rgb.g < 1.f && rgb.b < 1.f && rgb.r > 0.f && rgb.g > 0.f && rgb.b > 0.f)
        return rgb;

    const Lab lab = linear_srgb_to_oklab(rgb);

    const float L = lab.L;
    constexpr float eps = 0.00001f;
    const float C = std::fmax(eps, std::sqrt(lab.a * lab.a + lab.b * lab.b));
    const float a_ = lab.a / C;
    const float b_ = lab.b / C;

    constexpr float L0 = 0.5f;

    const float t = find_gamut_intersection(a_, b_, L, C, L0);
    const float L_clipped = L0 * (1.f - t) + t * L;
    const float C_clipped = t * C;

    return oklab_to_linear_srgb({ L_clipped, C_clipped * a_, C_clipped * b_ });
}

inline RGB gamut_clip_project_to_L_cusp(RGB rgb) noexcept
{
    if (rgb.r < 1.f && rgb.g < 1.f && rgb.b < 1.f && rgb.r > 0.f && rgb.g > 0.f && rgb.b > 0.f)
        return rgb;

    const Lab lab = linear_srgb_to_oklab(rgb);

    const float L = lab.L;
    constexpr float eps = 0.00001f;
    const float C = std::fmax(eps, std::sqrt(lab.a * lab.a + lab.b * lab.b));
    const float a_ = lab.a / C;
    const float b_ = lab.b / C;

    const LC cusp = find_cusp(a_, b_);
    const float L0 = cusp.L;

    const float t = find_gamut_intersection(a_, b_, L, C, L0);
    const float L_clipped = L0 * (1.f - t) + t * L;
    const float C_clipped = t * C;

    return oklab_to_linear_srgb({ L_clipped, C_clipped * a_, C_clipped * b_ });
}

inline RGB gamut_clip_adaptive_L0_0_5(RGB rgb, float alpha = 0.05f) noexcept
{
    if (rgb.r < 1.f && rgb.g < 1.f && rgb.b < 1.f && rgb.r > 0.f && rgb.g > 0.f && rgb.b > 0.f)
        return rgb;

    const Lab lab = linear_srgb_to_oklab(rgb);

    const float L = lab.L;
    constexpr float eps = 0.00001f;
    const float C = std::fmax(eps, std::sqrt(lab.a * lab.a + lab.b * lab.b));
    const float a_ = lab.a / C;
    const float b_ = lab.b / C;

    const float Ld = L - 0.5f;
    const float e1 = 0.5f + std::fabs(Ld) + alpha * C;
    const float L0 = 0.5f * (1.f + sgn(Ld) * (e1 - std::sqrt(e1 * e1 - 2.f * std::fabs(Ld))));

    const float t = find_gamut_intersection(a_, b_, L, C, L0);
    const float L_clipped = L0 * (1.f - t) + t * L;
    const float C_clipped = t * C;

    return oklab_to_linear_srgb({ L_clipped, C_clipped * a_, C_clipped * b_ });
}

inline RGB gamut_clip_adaptive_L0_L_cusp(RGB rgb, float alpha = 0.05f) noexcept
{
    if (rgb.r < 1.f && rgb.g < 1.f && rgb.b < 1.f && rgb.r > 0.f && rgb.g > 0.f && rgb.b > 0.f)
        return rgb;

    const Lab lab = linear_srgb_to_oklab(rgb);

    const float L = lab.L;
    constexpr float eps = 0.00001f;
    const float C = std::fmax(eps, std::sqrt(lab.a * lab.a + lab.b * lab.b));
    const float a_ = lab.a / C;
    const float b_ = lab.b / C;

    const LC cusp = find_cusp(a_, b_);

    const float Ld = L - cusp.L;
    const float k = 2.f * (Ld > 0.f ? 1.f - cusp.L : cusp.L);

    const float e1 = 0.5f * k + std::fabs(Ld) + alpha * C / k;
    const float L0 = cusp.L + 0.5f * (sgn(Ld) * (e1 - std::sqrt(e1 * e1 - 2.f * k * std::fabs(Ld))));

    const float t = find_gamut_intersection(a_, b_, L, C, L0);
    const float L_clipped = L0 * (1.f - t) + t * L;
    const float C_clipped = t * C;

    return oklab_to_linear_srgb({ L_clipped, C_clipped * a_, C_clipped * b_ });
}

inline float toe(float x) noexcept
{
    constexpr float k_1 = 0.206f;
    constexpr float k_2 = 0.03f;
    constexpr float k_3 = (1.f + k_1) / (1.f + k_2);
    return 0.5f * (k_3 * x - k_1 + std::sqrt((k_3 * x - k_1) * (k_3 * x - k_1) + 4.f * k_2 * k_3 * x));
}

inline float toe_inv(float x) noexcept
{
    constexpr float k_1 = 0.206f;
    constexpr float k_2 = 0.03f;
    constexpr float k_3 = (1.f + k_1) / (1.f + k_2);
    return (x * x + k_1 * x) / (k_3 * (x + k_2));
}

inline ST to_ST(LC cusp) noexcept
{
    const float L = cusp.L;
    const float C = cusp.C;
    return { C / L, C / (1.f - L) };
}

inline ST get_ST_mid(float a_, float b_) noexcept
{
    const float S = 0.11516993f + 1.f / (
        +7.44778970f + 4.15901240f * b_
        + a_ * (-2.19557347f + 1.75198401f * b_
            + a_ * (-2.13704948f - 10.02301043f * b_
                + a_ * (-4.24894561f + 5.38770819f * b_ + 4.69891013f * a_
                    )))
        );

    const float T = 0.11239642f + 1.f / (
        +1.61320320f - 0.68124379f * b_
        + a_ * (+0.40370612f + 0.90148123f * b_
            + a_ * (-0.27087943f + 0.61223990f * b_
                + a_ * (+0.00299215f - 0.45399568f * b_ - 0.14661872f * a_
                    )))
        );

    return { S, T };
}

struct Cs { float C_0; float C_mid; float C_max; };

inline Cs get_Cs(float L, float a_, float b_) noexcept
{
    const LC cusp = find_cusp(a_, b_);

    const float C_max = find_gamut_intersection(a_, b_, L, 1.f, L, cusp);
    const ST ST_max = to_ST(cusp);

    const float k = C_max / std::fmin((L * ST_max.S), (1.f - L) * ST_max.T);

    float C_mid;
    {
        const ST ST_mid = get_ST_mid(a_, b_);
        const float C_a = L * ST_mid.S;
        const float C_b = (1.f - L) * ST_mid.T;
        C_mid = 0.9f * k * std::sqrt(std::sqrt(1.f / (1.f / (C_a * C_a * C_a * C_a) + 1.f / (C_b * C_b * C_b * C_b))));
    }

    float C_0;
    {
        const float C_a = L * 0.4f;
        const float C_b = (1.f - L) * 0.8f;
        C_0 = std::sqrt(1.f / (1.f / (C_a * C_a) + 1.f / (C_b * C_b)));
    }

    return { C_0, C_mid, C_max };
}

inline RGB okhsl_to_srgb(HSL hsl) noexcept
{
    const float h = hsl.h;
    const float s = hsl.s;
    const float l = hsl.l;

    if (l == 1.0f)
        return { 1.f, 1.f, 1.f };
    if (l == 0.0f)
        return { 0.f, 0.f, 0.f };

    const float a_ = std::cos(2.f * pi * h);
    const float b_ = std::sin(2.f * pi * h);
    const float L = toe_inv(l);

    const Cs cs = get_Cs(L, a_, b_);
    const float C_0 = cs.C_0;
    const float C_mid = cs.C_mid;
    const float C_max = cs.C_max;

    constexpr float mid = 0.8f;
    constexpr float mid_inv = 1.25f;

    float C;
    if (s < mid)
    {
        const float t = mid_inv * s;
        const float k_1 = mid * C_0;
        const float k_2 = 1.f - k_1 / C_mid;
        C = t * k_1 / (1.f - k_2 * t);
    }
    else
    {
        const float t = (s - mid) / (1.f - mid);
        const float k_0 = C_mid;
        const float k_1 = (1.f - mid) * C_mid * C_mid * mid_inv * mid_inv / C_0;
        const float k_2 = 1.f - k_1 / (C_max - C_mid);
        C = k_0 + t * k_1 / (1.f - k_2 * t);
    }

    const RGB rgb = oklab_to_linear_srgb({ L, C * a_, C * b_ });
    return {
        srgb_transfer_function(rgb.r),
        srgb_transfer_function(rgb.g),
        srgb_transfer_function(rgb.b),
    };
}

inline HSL srgb_to_okhsl(RGB rgb) noexcept
{
    const Lab lab = linear_srgb_to_oklab({
        srgb_transfer_function_inv(rgb.r),
        srgb_transfer_function_inv(rgb.g),
        srgb_transfer_function_inv(rgb.b)
    });

    const float C = std::sqrt(lab.a * lab.a + lab.b * lab.b);
    const float L = lab.L;
    if (L <= 1e-7f)
        return { 0.f, 0.f, 0.f };
    if (L >= 1.f - 1e-7f)
        return { 0.f, 0.f, 1.f };
    if (C < 1e-7f)
        return { 0.f, 0.f, toe(L) };

    const float a_ = lab.a / C;
    const float b_ = lab.b / C;
    const float h = 0.5f + 0.5f * std::atan2(-lab.b, -lab.a) / pi;

    const Cs cs = get_Cs(L, a_, b_);
    const float C_0 = cs.C_0;
    const float C_mid = cs.C_mid;
    const float C_max = cs.C_max;

    constexpr float mid = 0.8f;
    constexpr float mid_inv = 1.25f;

    float s;
    if (C < C_mid)
    {
        const float k_1 = mid * C_0;
        const float k_2 = 1.f - k_1 / C_mid;
        const float t = C / (k_1 + k_2 * C);
        s = t * mid;
    }
    else
    {
        const float k_0 = C_mid;
        const float k_1 = (1.f - mid) * C_mid * C_mid * mid_inv * mid_inv / C_0;
        const float k_2 = 1.f - k_1 / (C_max - C_mid);
        const float t = (C - k_0) / (k_1 + k_2 * (C - k_0));
        s = mid + (1.f - mid) * t;
    }

    const float l = toe(L);
    return { h, s, l };
}

inline RGB okhsv_to_srgb(HSV hsv) noexcept
{
    const float h = hsv.h;
    const float s = hsv.s;
    const float v = hsv.v;

    if (v <= 0.f)
        return { 0.f, 0.f, 0.f };

    const float a_ = std::cos(2.f * pi * h);
    const float b_ = std::sin(2.f * pi * h);

    const LC cusp = find_cusp(a_, b_);
    const ST ST_max = to_ST(cusp);
    const float S_max = ST_max.S;
    const float T_max = ST_max.T;
    constexpr float S_0 = 0.5f;
    const float k = 1.f - S_0 / S_max;

    const float L_v = 1.f - s * S_0 / (S_0 + T_max - T_max * k * s);
    const float C_v = s * T_max * S_0 / (S_0 + T_max - T_max * k * s);

    float L = v * L_v;
    float C = v * C_v;

    const float L_vt = toe_inv(L_v);
    const float C_vt = C_v * L_vt / L_v;

    const float L_new = toe_inv(L);
    C = C * L_new / L;
    L = L_new;

    const RGB rgb_scale = oklab_to_linear_srgb({ L_vt, a_ * C_vt, b_ * C_vt });
    const float scale_L = std::cbrt(1.f / std::fmax(std::fmax(rgb_scale.r, rgb_scale.g), std::fmax(rgb_scale.b, 0.f)));

    L = L * scale_L;
    C = C * scale_L;

    const RGB rgb = oklab_to_linear_srgb({ L, C * a_, C * b_ });
    return {
        srgb_transfer_function(rgb.r),
        srgb_transfer_function(rgb.g),
        srgb_transfer_function(rgb.b),
    };
}

inline HSV srgb_to_okhsv(RGB rgb) noexcept
{
    const Lab lab = linear_srgb_to_oklab({
        srgb_transfer_function_inv(rgb.r),
        srgb_transfer_function_inv(rgb.g),
        srgb_transfer_function_inv(rgb.b)
    });

    const float C = std::sqrt(lab.a * lab.a + lab.b * lab.b);
    float L = lab.L;
    if (L <= 1e-7f)
        return { 0.f, 0.f, 0.f };
    if (C < 1e-7f)
        return { 0.f, 0.f, clamp(toe(L), 0.f, 1.f) };

    const float a_ = lab.a / C;
    const float b_ = lab.b / C;
    const float h = 0.5f + 0.5f * std::atan2(-lab.b, -lab.a) / pi;

    const LC cusp = find_cusp(a_, b_);
    const ST ST_max = to_ST(cusp);
    const float S_max = ST_max.S;
    const float T_max = ST_max.T;
    constexpr float S_0 = 0.5f;
    const float k = 1.f - S_0 / S_max;

    const float t = T_max / (C + L * T_max);
    const float L_v = t * L;
    const float C_v = t * C;

    const float L_vt = toe_inv(L_v);
    const float C_vt = C_v * L_vt / L_v;

    const RGB rgb_scale = oklab_to_linear_srgb({ L_vt, a_ * C_vt, b_ * C_vt });
    const float scale_L = std::cbrt(1.f / std::fmax(std::fmax(rgb_scale.r, rgb_scale.g), std::fmax(rgb_scale.b, 0.f)));

    L = L / scale_L;
    float C_scaled = C / scale_L;

    C_scaled = C_scaled * toe(L) / L;
    L = toe(L);

    const float v = L / L_v;
    const float s = (S_0 + T_max) * C_v / ((T_max * S_0) + T_max * k * C_v);

    return { h, s, v };
}

} // namespace ok_color
