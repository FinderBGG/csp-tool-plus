#pragma once
// Phase 3A: Exact 0-LSB CSP Perceptual Color Mixing LUT & Scalar Reference.
// 100% pure-math reconstruction of CSP 2.0-5.2 / UDM 4.0.5 perceptual color space
// (Hunt-Pointer-Estevez LMS + SMPTE ST 2084 PQ @ 80 nits + 5-level brightness gamma),
// requiring ZERO hardcoded host RVAs and ZERO host binary reads.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace BrushLabVram {

inline constexpr uint32_t kPerceptualLutEntries = 32769u; // 0..32768 inclusive
inline constexpr uint32_t kPerceptualLutPackedWordsPerTable = 16385u; // ceil(32769 / 2)
inline constexpr uint32_t kPerceptualLutTableCount = 12u; // 5 fwdGamma + 1 fwdPost + 1 invPre + 5 invGamma

struct PerceptualLutTable {
    // Column-major 3x3 Q15 matrices matching CSP PerceptualTransform (0x26226d0) & PerceptualInv (0x26224f0):
    //   out0 = M[0]*t0 + M[3]*t1 + M[6]*t2
    //   out1 = M[1]*t0 + M[4]*t1 + M[7]*t2
    //   out2 = M[2]*t0 + M[5]*t1 + M[8]*t2
    std::array<int32_t, 9> fwdMat = {
        10287,  5089,   581,
        20957, 24837,  3587,
         1525,  2842, 28605
    };
    std::array<int32_t, 9> invMat = {
         179316, -36854,    981,
        -152104,  75122,  -6332,
           5555,  -5499,  38114
    };

    std::array<uint16_t, kPerceptualLutEntries> fwdPostLut{};
    std::array<uint16_t, kPerceptualLutEntries> invPreLut{};
    std::array<std::array<uint16_t, kPerceptualLutEntries>, 5> fwdGammaLut{};
    std::array<std::array<uint16_t, kPerceptualLutEntries>, 5> invGammaLut{};
};

namespace detail {

inline double BitsToDouble(uint64_t bits) noexcept {
    double d = 0.0;
    std::memcpy(&d, &bits, sizeof(d));
    return d;
}

inline uint16_t QuantizeLutQ15(double v) noexcept {
    const double s = v * 32768.0 + 0.5;
    if (!(s >= 1.0)) return 0u;
    if (s >= 32768.0) return 0x8000u;
    return static_cast<uint16_t>(static_cast<int32_t>(s));
}

// Exact match to CSP 0x2621d10 (SMPTE ST 2084 PQ OETF @ 80 nits, c2 = 18.875).
inline double EvalPqForward(double x) noexcept {
    if (x < 0.0) x = -x;
    const double m1 = BitsToDouble(0x3fc4640000000000ULL); // 0.1593017578125
    const double m2 = BitsToDouble(0x4053b60000000000ULL); // 78.84375
    const double c1 = BitsToDouble(0x3feac00000000000ULL); // 0.8359375
    const double c2 = BitsToDouble(0x4032e00000000000ULL); // 18.875
    const double c3 = BitsToDouble(0x4032b00000000000ULL); // 18.6875
    const double y = std::pow((x * 80.0) / 10000.0, m1);
    return std::pow((c1 + c2 * y) / (1.0 + c3 * y), m2);
}

// Exact match to CSP 0x2621d90 (SMPTE ST 2084 PQ EOTF @ 80 nits, c2 = 18.875).
inline double EvalPqInverse(double x) noexcept {
    if (x < 0.0) x = -x;
    const double invM2 = BitsToDouble(0x3f89f9b5860989b1ULL); // 1.0 / 78.84375
    const double invM1 = BitsToDouble(0x40191c0d56e7162bULL); // 1.0 / 0.1593017578125
    const double c1 = BitsToDouble(0x3feac00000000000ULL);    // 0.8359375
    const double c2 = BitsToDouble(0x4032e00000000000ULL);    // 18.875
    const double c3 = BitsToDouble(0x4032b00000000000ULL);    // 18.6875
    const double p = std::pow(x, invM2);
    const double num = (p > c1) ? (p - c1) : 0.0;
    const double den = c2 - c3 * p;
    return (std::pow(num / den, invM1) * 10000.0) / 80.0;
}

// Exact match to CSP 0x2622f20 (parameterized sRGB-style EOTF, t in {0, 0.25, 0.5, 0.75, 1.0}).
inline double EvalGammaForward(double x, double t) noexcept {
    const double gamma = t * 1.4 + 1.0;
    const double a = t * BitsToDouble(0x3fac28f5c28f5c29ULL);        // 0.055
    const double b = t * BitsToDouble(0x3fac28f5c28f5c20ULL) + 1.0;  // 1.0 + (1.055 - 1.0)*t
    const double k0 = BitsToDouble(0x3fa41c8216c61523ULL);           // 0.03928
    if (x > k0) {
        return std::pow((a + x) / b, gamma);
    }
    return (std::pow((a + k0) / b, gamma) / k0) * x;
}

// Exact match to CSP 0x2622e30 (inverse of EvalGammaForward).
inline double EvalGammaInverse(double y, double t) noexcept {
    const double gamma = t * 1.4 + 1.0;
    const double a = t * BitsToDouble(0x3fac28f5c28f5c29ULL);        // 0.055
    const double b = t * BitsToDouble(0x3fac28f5c28f5c20ULL) + 1.0;  // 1.0 + (1.055 - 1.0)*t
    const double k0 = BitsToDouble(0x3fa41c8216c61523ULL);           // 0.03928
    const double y0 = std::pow((a + k0) / b, gamma);
    const double invGamma = 1.0 / gamma;
    if (y > y0) {
        return std::pow(y, invGamma) * b - a;
    }
    return ((std::pow(y0, invGamma) * b - a) / y0) * y;
}

inline int32_t DivTrunc32768Clamp(int64_t s) noexcept {
    // Matches x86-64: cqo; and edx, 0x7fff; add rax, rdx; sar rax, 15; clamp [0, 0x8000].
    const int64_t q = s / 32768;
    if (q <= 0) return 0;
    if (q >= 32768) return 32768;
    return static_cast<int32_t>(q);
}

} // namespace detail

inline void BuildPerceptualLutTable(PerceptualLutTable& out) noexcept {
    static constexpr double kBrightnessT[5] = {0.0, 0.25, 0.5, 0.75, 1.0};
    for (uint32_t i = 0; i < kPerceptualLutEntries; ++i) {
        const double x = static_cast<double>(i) / 32768.0;
        out.fwdPostLut[i] = detail::QuantizeLutQ15(detail::EvalPqForward(x));
        out.invPreLut[i] = detail::QuantizeLutQ15(detail::EvalPqInverse(x));
        for (uint32_t b = 0; b < 5u; ++b) {
            out.fwdGammaLut[b][i] = detail::QuantizeLutQ15(detail::EvalGammaForward(x, kBrightnessT[b]));
            out.invGammaLut[b][i] = detail::QuantizeLutQ15(detail::EvalGammaInverse(x, kBrightnessT[b]));
        }
    }
}

// Lazily initialized process-lifetime singleton (0 ms startup cost when unused).
inline const PerceptualLutTable& GetPerceptualLutTable() noexcept {
    static const PerceptualLutTable kTable = []() {
        PerceptualLutTable t{};
        BuildPerceptualLutTable(t);
        return t;
    }();
    return kTable;
}

// Pack all 12 LUTs (each 32769 uint16s -> 16385 uint32 words) into a single 768 KB GPU SRV buffer:
//   table 0..4:  fwdGammaLut[0..4]
//   table 5:     fwdPostLut
//   table 6:     invPreLut
//   table 7..11: invGammaLut[0..4]
inline std::vector<uint32_t> BuildPackedPerceptualGpuLuts(const PerceptualLutTable& t) {
    std::vector<uint32_t> packed(size_t(kPerceptualLutTableCount) * size_t(kPerceptualLutPackedWordsPerTable), 0u);
    auto packTable = [&](uint32_t tableIdx, const uint16_t* src) {
        uint32_t* dst = packed.data() + size_t(tableIdx) * size_t(kPerceptualLutPackedWordsPerTable);
        for (uint32_t i = 0; i < kPerceptualLutEntries; i += 2u) {
            const uint32_t lo = src[i];
            const uint32_t hi = (i + 1u < kPerceptualLutEntries) ? uint32_t(src[i + 1u]) : 0u;
            dst[i >> 1] = lo | (hi << 16);
        }
    };
    for (uint32_t b = 0; b < 5u; ++b) packTable(b, t.fwdGammaLut[b].data());
    packTable(5u, t.fwdPostLut.data());
    packTable(6u, t.invPreLut.data());
    for (uint32_t b = 0; b < 5u; ++b) packTable(7u + b, t.invGammaLut[b].data());
    return packed;
}

// Exact scalar match to CSP PerceptualTransform (0x26226d0, mode == 1).
inline void PerceptualFwdScalar(const PerceptualLutTable& t,
                                uint32_t r16, uint32_t g16, uint32_t b16, uint32_t brightness,
                                uint32_t& out0, uint32_t& out1, uint32_t& out2) noexcept {
    const uint32_t bi = (brightness <= 4u) ? brightness : 4u;
    const auto& pre = t.fwdGammaLut[bi];
    const uint32_t t0 = pre[(r16 + (r16 & 1u)) >> 1];
    const uint32_t t1 = pre[(g16 + (g16 & 1u)) >> 1];
    const uint32_t t2 = pre[(b16 + (b16 & 1u)) >> 1];

    const auto& M = t.fwdMat;
    const int64_t s0 = int64_t(M[0]) * t0 + int64_t(M[3]) * t1 + int64_t(M[6]) * t2 + 0x4000;
    const int64_t s1 = int64_t(M[1]) * t0 + int64_t(M[4]) * t1 + int64_t(M[7]) * t2 + 0x4000;
    const int64_t s2 = int64_t(M[2]) * t0 + int64_t(M[5]) * t1 + int64_t(M[8]) * t2 + 0x4000;

    const int32_t c0 = detail::DivTrunc32768Clamp(s0);
    const int32_t c1 = detail::DivTrunc32768Clamp(s1);
    const int32_t c2 = detail::DivTrunc32768Clamp(s2);

    out0 = (uint32_t(t.fwdPostLut[static_cast<size_t>(c0)]) * 0xFFFFu + 0x4000u) >> 15;
    out1 = (uint32_t(t.fwdPostLut[static_cast<size_t>(c1)]) * 0xFFFFu + 0x4000u) >> 15;
    out2 = (uint32_t(t.fwdPostLut[static_cast<size_t>(c2)]) * 0xFFFFu + 0x4000u) >> 15;
}

// Exact scalar match to CSP PerceptualInv (0x26224f0, mode == 1).
inline void PerceptualInvScalar(const PerceptualLutTable& t,
                                uint32_t c0, uint32_t c1, uint32_t c2, uint32_t brightness,
                                uint32_t& outR, uint32_t& outG, uint32_t& outB) noexcept {
    const uint32_t bi = (brightness <= 4u) ? brightness : 4u;
    const uint32_t t0 = t.invPreLut[(c0 + (c0 & 1u)) >> 1];
    const uint32_t t1 = t.invPreLut[(c1 + (c1 & 1u)) >> 1];
    const uint32_t t2 = t.invPreLut[(c2 + (c2 & 1u)) >> 1];

    const auto& M = t.invMat;
    const int64_t s0 = int64_t(M[0]) * t0 + int64_t(M[3]) * t1 + int64_t(M[6]) * t2 + 0x4000;
    const int64_t s1 = int64_t(M[1]) * t0 + int64_t(M[4]) * t1 + int64_t(M[7]) * t2 + 0x4000;
    const int64_t s2 = int64_t(M[2]) * t0 + int64_t(M[5]) * t1 + int64_t(M[8]) * t2 + 0x4000;

    const int32_t k0 = detail::DivTrunc32768Clamp(s0);
    const int32_t k1 = detail::DivTrunc32768Clamp(s1);
    const int32_t k2 = detail::DivTrunc32768Clamp(s2);

    const auto& post = t.invGammaLut[bi];
    outR = (uint32_t(post[static_cast<size_t>(k0)]) * 0xFFFFu + 0x4000u) >> 15;
    outG = (uint32_t(post[static_cast<size_t>(k1)]) * 0xFFFFu + 0x4000u) >> 15;
    outB = (uint32_t(post[static_cast<size_t>(k2)]) * 0xFFFFu + 0x4000u) >> 15;
}

// Exact scalar match to CSP PerceptualMix (0x2621a60, mode == 1).
inline void PerceptualMixScalar(const PerceptualLutTable& t,
                                uint32_t rA, uint32_t gA, uint32_t bA,
                                uint32_t rB, uint32_t gB, uint32_t bB,
                                uint32_t wA, uint32_t wB, uint32_t brightness,
                                uint32_t& outR, uint32_t& outG, uint32_t& outB) noexcept {
    if ((rA == rB && gA == gB && bA == bB) || wB == 0u) {
        outR = rA; outG = gA; outB = bA;
        return;
    }
    if (wA == 0u) {
        outR = rB; outG = gB; outB = bB;
        return;
    }
    uint32_t pA0 = 0, pA1 = 0, pA2 = 0;
    uint32_t pB0 = 0, pB1 = 0, pB2 = 0;
    PerceptualFwdScalar(t, rA, gA, bA, brightness, pA0, pA1, pA2);
    PerceptualFwdScalar(t, rB, gB, bB, brightness, pB0, pB1, pB2);

    uint32_t m0 = pA0, m1 = pA1, m2 = pA2;
    if (pA0 != pB0 || pA1 != pB1 || pA2 != pB2) {
        const uint32_t denom = wA + wB;
        const uint32_t half = denom >> 1;
        m0 = (pA0 * wA + pB0 * wB + half) / denom;
        m1 = (pA1 * wA + pB1 * wB + half) / denom;
        m2 = (pA2 * wA + pB2 * wB + half) / denom;
    }
    PerceptualInvScalar(t, m0, m1, m2, brightness, outR, outG, outB);
}

} // namespace BrushLabVram
