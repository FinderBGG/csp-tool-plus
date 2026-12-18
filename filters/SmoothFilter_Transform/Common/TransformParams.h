#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace SmoothTransform {

static constexpr double kPi = 3.14159265358979323846;
static constexpr uint32_t kLutSize = 4096;
static constexpr int kMaxWaves = 20;

enum class TransformKind : int32_t {
    FishEyeCorrect = 0, // GeometricDistortionFishEye.dll — 失真修正
    Panorama       = 1, // GeometricDistortionPanorama.dll — 全景转换
    FishEyeLens    = 2, // LensDistortion.dll — 鱼眼镜头
    Pinch          = 3, // Pinch.dll — 拉伸
    PolarCoord     = 4, // PolarCd.dll — 极坐标转换
    SimpleWave     = 5, // SimpleWave.dll — 波
    CurvedSurface  = 6, // Sphere.dll — 曲面投影
    Twirl          = 7, // Spiral.dll — 漩涡
    Wave           = 8, // Waveform.dll — 波形
    Ripple         = 9, // Zigzag.dll — 锯齿
};

struct TransformParams {
    TransformKind kind = TransformKind::Pinch;
    double p0 = 0.0; // primary amount / distortion / angle / twist / rotation
    double p1 = 0.0; // secondary param (radius / amplitude / tension / numWaves / wlMin)
    double p2 = 0.0; // tertiary param (shape / numWaves / angle / wlMax)
    double p3 = 0.0; // extra (ampMin)
    double p4 = 0.0; // extra (ampMax)
    double p5 = 0.0; // extra (horizScale)
    double p6 = 0.0; // extra (vertScale)
    int32_t i0 = 0;  // enum/int 0 (scaleRatio / area / method / waveShape)
    int32_t i1 = 0;  // enum/int 1 (axisAngle / area / numWaves)
    int32_t i2 = 0;  // enum/int 2 (undefMode)
    int32_t i3 = 0;  // enum/int 3 (seed)
    int32_t centerX = 0;
    int32_t centerY = 0;
    bool hasSelection = false;

    bool operator==(const TransformParams& o) const noexcept {
        return kind == o.kind &&
               p0 == o.p0 && p1 == o.p1 && p2 == o.p2 && p3 == o.p3 &&
               p4 == o.p4 && p5 == o.p5 && p6 == o.p6 &&
               i0 == o.i0 && i1 == o.i1 && i2 == o.i2 && i3 == o.i3 &&
               centerX == o.centerX && centerY == o.centerY &&
               hasSelection == o.hasSelection;
    }
    bool operator!=(const TransformParams& o) const noexcept { return !(*this == o); }
};

struct alignas(16) TransformUniform {
    int32_t kind;
    int32_t normMode;      // 0 = symmetric box, 1 = asymmetric center
    int32_t modeA;
    int32_t modeB;

    int32_t inputOriginX;
    int32_t inputOriginY;
    int32_t outOriginX;
    int32_t outOriginY;

    int32_t inputW;
    int32_t inputH;
    int32_t outW;
    int32_t outH;

    int32_t selL;
    int32_t selT;
    int32_t selR;
    int32_t selB;

    int32_t boxL;
    int32_t boxT;
    int32_t boxR;
    int32_t boxB;

    int32_t clipToBox;     // 1 => outside box keeps original pixel
    int32_t oobMode;       // 0 = transparent, 1 = original, 2 = clamp, 3 = wrap
    int32_t waveCount;     // Waveform 1..20
    int32_t useLut;

    float centerX;
    float centerY;
    float halfL;
    float halfR;

    float halfT;
    float halfB;
    float midX;
    float midY;

    float boxHalfW;
    float boxHalfH;
    float lutMaxR;
    float lutInvMaxR;

    float f0;
    float f1;
    float f2;
    float f3;

    float f4;
    float f5;
    float f6;
    float f7;

    float waveTable[kMaxWaves][4]; // x=wavelength (norm), y=amplitude (norm), z=0, w=0
};
static_assert(sizeof(TransformUniform) % 16 == 0, "Constant buffer must be 16-byte aligned");

// Exact MSVC CRT LCG rand() used by official CSP Waveform.dll (srand / rand)
struct MsvcRand {
    uint32_t state = 1u;
    void Seed(int32_t s) noexcept { state = static_cast<uint32_t>(s); }
    int32_t Next() noexcept {
        state = state * 214013u + 2531011u;
        return static_cast<int32_t>((state >> 16) & 0x7FFFu);
    }
};

// Build exact 4096-entry radial LUT for FishEyeCorrect (GeometricDistortionFishEye.dll 0x2ba0)
inline void BuildFishEyeCorrectLut(double distortion, std::array<float, kLutSize>& lut, float& outMaxR) {
    const double R = 32768.0 / std::tan(70.0 * kPi / 180.0);
    const double diag = 46340.2429050604;
    const double h = std::hypot(diag, R);
    const double tMin = R * 0.1;
    double t = tMin;
    if (6.0 * h - R > 0.001) {
        t = (h - R) * (6.0 * R) / (6.0 * h - R);
    }
    if (t <= 0.0 || t >= R) t = tMin;

    const bool atEdge = (distortion > 0.999);
    const double D = atEdge ? 0.0 : ((2.0 * R - 2.0 * t) / (1.0 - distortion) + 2.0 * t - R);

    double maxRUnits = 46340.0;
    if (!atEdge && D <= R) {
        if (D < 0.001) {
            maxRUnits = 0.0;
        } else {
            const double h46 = std::hypot(46340.0, R);
            const double val = h46 * (R * 46340.0) / (R * R + 46340.0 * 46340.0);
            const double thresh = (R * 46340.0 - val * R) / 46340.0;
            if (thresh - R * 0.001 >= D) {
                maxRUnits = 0.0;
            } else {
                maxRUnits = val * D / (D - thresh);
            }
        }
    } else if (atEdge) {
        maxRUnits = (std::min)(46340.0, R);
    } else if (D > 1.01 * R) {
        const double bound = std::floor((-D / (R - D)) * R);
        if (bound < diag && bound > 0.0) maxRUnits = bound;
    }

    auto evalRadius = [&](double rDst) -> double {
        if (rDst <= 0.0) return 0.0;
        if (!atEdge && D < 0.001) return -1.0;
        double u = 0.0;
        double w = 0.0;
        if (atEdge) {
            if (rDst > R) return -1.0;
            const double s2 = R * R - rDst * rDst;
            const double z = (s2 > 0.0) ? std::sqrt(s2) : 0.0;
            u = rDst;
            w = R - z;
        } else {
            const double disc = (2.0 * R / D) * (rDst * rDst) + (R * R - rDst * rDst);
            if (disc < 0.0) return -1.0;
            const double sq = (disc > 0.0) ? std::sqrt(disc) : 0.0;
            u = (sq + (D - R)) * (rDst * D) / (D * D + rDst * rDst);
            const double v = u * D / rDst;
            w = D - v;
        }
        if (w >= R) return -1.0;
        return (u / (R - w)) * R;
    };

    // Binary-search exact valid cutoff <= maxRUnits where rSrc <= diag
    double validMax = 0.0;
    if (maxRUnits > 0.0) {
        double lo = 0.0, hi = maxRUnits;
        for (int it = 0; it < 40; ++it) {
            const double mid = 0.5 * (lo + hi);
            const double rs = evalRadius(mid);
            if (rs >= 0.0 && rs <= diag) lo = mid;
            else hi = mid;
        }
        validMax = lo;
    }

    outMaxR = static_cast<float>(validMax / 32768.0);
    if (validMax <= 1e-6) {
        lut.fill(0.0f);
        return;
    }
    for (uint32_t i = 0; i < kLutSize; ++i) {
        const double rDst = validMax * (static_cast<double>(i) / static_cast<double>(kLutSize - 1));
        const double rs = evalRadius(rDst);
        lut[i] = (rs >= 0.0) ? static_cast<float>(rs / 32768.0) : static_cast<float>(diag / 32768.0);
    }
}

// Build exact 4096-entry LUT for CurvedSurface (Sphere.dll 0x293a & 0x2b9f)
inline void BuildCurvedSurfaceLut(double amount, std::array<float, kLutSize>& lut) {
    const double a = std::clamp(amount, -100.0, 100.0) / 100.0;
    if (a >= 0.0) {
        constexpr int N = 4096;
        std::array<double, N> arc{};
        arc[0] = 0.0;
        double prevS = 0.0, prevC = a;
        for (int i = 1; i < N; ++i) {
            const double t = (static_cast<double>(i) / static_cast<double>(N - 1)) * (kPi * 0.5);
            const double s = std::sin(t);
            const double c = std::cos(t) * a;
            arc[i] = arc[i - 1] + std::hypot(s - prevS, c - prevC);
            prevS = s;
            prevC = c;
        }
        const double total = (arc[N - 1] > 1e-12) ? arc[N - 1] : 1.0;
        for (uint32_t i = 0; i < kLutSize; ++i) {
            const double r = static_cast<double>(i) / static_cast<double>(kLutSize - 1);
            const double theta = std::asin(std::clamp(r, 0.0, 1.0));
            const double fidx = (theta / (kPi * 0.5)) * static_cast<double>(N - 1);
            const int i0 = std::clamp(static_cast<int>(fidx), 0, N - 2);
            const double frac = fidx - static_cast<double>(i0);
            const double val = (arc[i0] * (1.0 - frac) + arc[i0 + 1] * frac) / total;
            lut[i] = static_cast<float>(val);
        }
    } else {
        for (uint32_t i = 0; i < kLutSize; ++i) {
            const double r = static_cast<double>(i) / static_cast<double>(kLutSize - 1);
            const double rs = r - (std::sin(r * kPi * 0.5) - r) * a;
            lut[i] = static_cast<float>(std::clamp(rs, 0.0, 1.0));
        }
    }
}

// Compute active box, normalization parameters, and filter-specific constants on CPU
inline void PackTransformUniform(
    const TransformParams& tp,
    int inputOriginX, int inputOriginY, int inputW, int inputH,
    int selL, int selT, int selR, int selB,
    int canvasW, int canvasH,
    TransformUniform& u,
    std::array<float, kLutSize>& lutOut,
    bool& lutUsedOut)
{
    std::memset(&u, 0, sizeof(u));
    lutUsedOut = false;

    u.kind = static_cast<int32_t>(tp.kind);
    u.inputOriginX = inputOriginX;
    u.inputOriginY = inputOriginY;
    u.outOriginX = selL;
    u.outOriginY = selT;
    u.inputW = inputW;
    u.inputH = inputH;
    u.outW = selR - selL;
    u.outH = selB - selT;
    u.selL = selL;
    u.selT = selT;
    u.selR = selR;
    u.selB = selB;

    const int selW = selR - selL;
    const int selH = selB - selT;

    auto setupAreaBox = [&](int areaMode, double radiusPct, double shapeVal) {
        if (areaMode == 0) {
            u.normMode = 1; // asymmetric center over full selection
            u.boxL = selL; u.boxT = selT; u.boxR = selR; u.boxB = selB;
            u.clipToBox = 0;
            const int cx = std::clamp(tp.centerX, selL, selR - 1);
            const int cy = std::clamp(tp.centerY, selT, selB - 1);
            u.centerX = static_cast<float>(cx);
            u.centerY = static_cast<float>(cy);
            u.halfL = static_cast<float>(std::abs(selL - cx) + 1);
            u.halfR = static_cast<float>((std::max)(1, std::abs(selR - cx)));
            u.halfT = static_cast<float>(std::abs(selT - cy) + 1);
            u.halfB = static_cast<float>((std::max)(1, std::abs(selB - cy)));
        } else {
            u.normMode = 0; // symmetric ellipse box around center
            u.clipToBox = 1;
            const int minDim = (std::min)(selW, selH);
            const int baseR = static_cast<int>(static_cast<double>(minDim) * radiusPct / 100.0);
            int rx = baseR, ry = baseR;
            if (shapeVal <= 0.0) {
                rx = baseR;
                ry = static_cast<int>((1.0 + shapeVal) * static_cast<double>(baseR));
            } else {
                rx = static_cast<int>((1.0 - shapeVal) * static_cast<double>(baseR));
                ry = baseR;
            }
            u.boxL = tp.centerX - rx;
            u.boxR = tp.centerX + rx;
            u.boxT = tp.centerY - ry;
            u.boxB = tp.centerY + ry;
            u.midX = 0.5f * static_cast<float>(u.boxL + u.boxR);
            u.midY = 0.5f * static_cast<float>(u.boxT + u.boxB);
            u.boxHalfW = (std::max)(0.0f, 0.5f * static_cast<float>(u.boxR - u.boxL));
            u.boxHalfH = (std::max)(0.0f, 0.5f * static_cast<float>(u.boxB - u.boxT));
        }
    };

    auto setupSymSelBox = [&]() {
        u.normMode = 0;
        u.clipToBox = 0;
        u.boxL = selL; u.boxT = selT; u.boxR = selR; u.boxB = selB;
        u.midX = 0.5f * static_cast<float>(selL + selR);
        u.midY = 0.5f * static_cast<float>(selT + selB);
        u.boxHalfW = (std::max)(0.5f, 0.5f * static_cast<float>(selR - selL));
        u.boxHalfH = (std::max)(0.5f, 0.5f * static_cast<float>(selB - selT));
    };

    switch (tp.kind) {
    case TransformKind::FishEyeCorrect: {
        // GeometricDistortionFishEye: p0=distortion(-1..1), i0=scaleRatio(10..500), center
        u.normMode = 0;
        u.clipToBox = 0;
        u.oobMode = 0; // transparent outside
        if (!tp.hasSelection) {
            const int r0 = std::abs(tp.centerX);
            const int r1 = std::abs(tp.centerX - canvasW);
            const int r2 = std::abs(tp.centerY);
            const int r3 = std::abs(tp.centerY - canvasH);
            const int maxDist = (std::max)((std::max)(r0, r1), (std::max)(r2, r3));
            u.boxL = tp.centerX - maxDist;
            u.boxR = tp.centerX + maxDist;
            u.boxT = tp.centerY - maxDist;
            u.boxB = tp.centerY + maxDist;
        } else {
            u.boxL = selL; u.boxT = selT; u.boxR = selR; u.boxB = selB;
        }
        u.midX = 0.5f * static_cast<float>(u.boxL + u.boxR);
        u.midY = 0.5f * static_cast<float>(u.boxT + u.boxB);
        u.boxHalfW = (std::max)(0.5f, 0.5f * static_cast<float>(u.boxR - u.boxL));
        u.boxHalfH = (std::max)(0.5f, 0.5f * static_cast<float>(u.boxB - u.boxT));
        const double scale = (tp.i0 > 0) ? (static_cast<double>(tp.i0) / 100.0) : 1.0;
        u.f0 = static_cast<float>(1.0 / scale);
        float maxR = 0.0f;
        BuildFishEyeCorrectLut(std::clamp(tp.p0, -1.0, 1.0), lutOut, maxR);
        u.useLut = 1;
        u.lutMaxR = maxR;
        u.lutInvMaxR = (maxR > 1e-6f) ? (1.0f / maxR) : 0.0f;
        lutUsedOut = true;
        break;
    }
    case TransformKind::Panorama: {
        // GeometricDistortionPanorama: p0=distortion(0..100), i1=axisAngle(-90..90), i0=scaleRatio(10..500), center
        u.normMode = 0;
        u.clipToBox = 0;
        u.oobMode = 0; // transparent outside
        if (!tp.hasSelection) {
            const int r0 = std::abs(tp.centerX);
            const int r1 = std::abs(tp.centerX - canvasW);
            const int r2 = std::abs(tp.centerY);
            const int r3 = std::abs(tp.centerY - canvasH);
            const int maxDist = (std::max)((std::max)(r0, r1), (std::max)(r2, r3));
            u.boxL = tp.centerX - maxDist;
            u.boxR = tp.centerX + maxDist;
            u.boxT = tp.centerY - maxDist;
            u.boxB = tp.centerY + maxDist;
        } else {
            u.boxL = selL; u.boxT = selT; u.boxR = selR; u.boxB = selB;
        }
        u.midX = 0.5f * static_cast<float>(u.boxL + u.boxR);
        u.midY = 0.5f * static_cast<float>(u.boxT + u.boxB);
        u.boxHalfW = (std::max)(0.5f, 0.5f * static_cast<float>(u.boxR - u.boxL));
        u.boxHalfH = (std::max)(0.5f, 0.5f * static_cast<float>(u.boxB - u.boxT));
        const double scale = (tp.i0 > 0) ? (static_cast<double>(tp.i0) / 100.0) : 1.0;
        const double distNorm = std::clamp(tp.p0, 0.0, 100.0) / 100.0;
        const double e5 = std::exp(5.0);
        const double A = e5 * 14.8 / (e5 - 1.0);
        const double f = std::exp(-5.0 * distNorm) * A + (15.0 - A);
        const double rad = static_cast<double>(tp.i1) * kPi / 180.0;
        u.f0 = static_cast<float>(1.0 / scale);
        u.f1 = static_cast<float>(distNorm);
        u.f2 = static_cast<float>(f);
        u.f3 = static_cast<float>(1.0 / f);
        u.f4 = static_cast<float>(std::cos(rad));
        u.f5 = static_cast<float>(std::sin(rad));
        break;
    }
    case TransformKind::FishEyeLens: {
        // LensDistortion: p0=distortion(0..100), i0=area(0/1), p1=radius(0..100), p2=shape(-0.9..0.9), center
        setupAreaBox(tp.i0, tp.p1, tp.p2);
        u.oobMode = 1; // outside leaves original pixel
        const double d = std::clamp(tp.p0, 0.0, 100.0);
        const double k = (d >= 10.0) ? (1.0 - (d - 10.0) / 90.0) : (1.0 + (10.0 - d) * 0.9);
        const double F = k + 21845.0 / 32768.0;
        const double tanEdge = std::tan(1.0 / F);
        u.f0 = static_cast<float>(F);
        u.f1 = static_cast<float>(1.0 / F);
        u.f2 = static_cast<float>((std::abs(tanEdge) > 1e-9) ? (1.0 / tanEdge) : 1.0);
        break;
    }
    case TransformKind::Pinch: {
        // Pinch: p0=amount(-100..100), i0=area(0/1), p1=radius(0..100), p2=shape(-0.9..0.9), center
        setupAreaBox(tp.i0, tp.p1, tp.p2);
        u.oobMode = 2; // clamp
        const double v = std::clamp(tp.p0, -100.0, 100.0) / 100.0;
        const double p = (v >= 0.0) ? (1.0 / (1.0 + v)) : (1.0 - v);
        u.f0 = static_cast<float>(p);
        break;
    }
    case TransformKind::PolarCoord: {
        // PolarCd: i0=method(0=Rect->Polar, 1=Polar->Rect, 2=Spherize)
        setupSymSelBox();
        u.modeA = std::clamp(tp.i0, 0, 2);
        u.oobMode = 1; // original outside unit circle for Spherize
        break;
    }
    case TransformKind::SimpleWave: {
        // SimpleWave: p0=angle(0..180), p1=amplitude(0..200), p2=numWaves(1..20)
        setupSymSelBox();
        u.oobMode = 0; // transparent outside
        const double rad = std::clamp(tp.p0, 0.0, 180.0) * kPi / 180.0;
        u.f0 = static_cast<float>(std::cos(rad));
        u.f1 = static_cast<float>(std::sin(rad));
        u.f2 = static_cast<float>(2.0 * std::clamp(tp.p1, 0.0, 200.0) / 100.0);
        u.f3 = static_cast<float>(std::clamp(tp.p2, 1.0, 20.0));
        break;
    }
    case TransformKind::CurvedSurface: {
        // Sphere: p0=amount(-100..100), i0=method(0=Sphere,1=Cylinder), p1=angle(-180..180),
        //         i1=area(0/1), p2=radius(0.1..100), p3=shape(-0.9..0.9), center
        setupAreaBox(tp.i1, tp.p2, tp.p3);
        u.modeA = std::clamp(tp.i0, 0, 1);
        u.oobMode = 2; // clamp
        const double rad = std::clamp(tp.p1, -180.0, 180.0) * kPi / 180.0;
        u.f0 = static_cast<float>(std::cos(rad));
        u.f1 = static_cast<float>(std::sin(rad));
        BuildCurvedSurfaceLut(tp.p0, lutOut);
        u.useLut = 1;
        u.lutMaxR = 1.0f;
        u.lutInvMaxR = 1.0f;
        lutUsedOut = true;
        break;
    }
    case TransformKind::Twirl: {
        // Spiral: p0=twist(-900..900), p1=tension(0.1..4.0), i0=area(0/1), p2=radius(0..100), p3=shape(-0.9..0.9), center
        setupAreaBox(tp.i0, tp.p2, tp.p3);
        u.oobMode = 1; // original outside
        u.f0 = static_cast<float>(std::clamp(tp.p0, -900.0, 900.0) * kPi / 180.0);
        u.f1 = static_cast<float>(std::clamp(tp.p1, 0.1, 4.0));
        break;
    }
    case TransformKind::Wave: {
        // Waveform: i0=shape(0=Sine,1=Triangle,2=Rect), i1=numWaves(1..20),
        //           p0=wlMin, p1=wlMax, p2=ampMin, p3=ampMax, p4=horizScale, p5=vertScale,
        //           i2=undefMode(0=Wrap,1=RepeatEdge), i3=seed(0..32767)
        setupSymSelBox();
        u.modeA = std::clamp(tp.i0, 0, 2);
        u.modeB = std::clamp(tp.i2, 0, 1);
        u.oobMode = (u.modeB == 0) ? 3 : 2;
        const int nWaves = std::clamp(tp.i1, 1, kMaxWaves);
        u.waveCount = nWaves;
        const double aspect = static_cast<double>((std::max)(1, selW)) / static_cast<double>((std::max)(1, selH));
        const double scaleX = (aspect > 1.0) ? (1.0 / aspect) : 1.0;
        const double scaleY = (aspect < 1.0) ? aspect : 1.0;
        const double offX = (1.0 - scaleX) * 0.5 / scaleX;
        const double offY = (1.0 - scaleY) * 0.5 / scaleY;
        const double wlMin = std::clamp(tp.p0, 0.1, 100.0) / 100.0;
        const double wlMax = std::clamp(tp.p1, 0.1, 100.0) / 100.0;
        const double ampMin = std::clamp(tp.p2, 0.1, 100.0) / 100.0;
        const double ampMax = std::clamp(tp.p3, 0.1, 100.0) / 100.0;
        const double hRatio = std::clamp(tp.p4, 0.0, 100.0) / 100.0;
        const double vRatio = std::clamp(tp.p5, 0.0, 100.0) / 100.0;
        u.f0 = static_cast<float>(scaleX);
        u.f1 = static_cast<float>(scaleY);
        u.f2 = static_cast<float>(offX);
        u.f3 = static_cast<float>(offY);
        u.f4 = static_cast<float>(hRatio);
        u.f5 = static_cast<float>(vRatio);
        u.f6 = static_cast<float>(wlMin);

        MsvcRand rng;
        rng.Seed(tp.i3);
        for (int i = 0; i < nWaves; ++i) {
            const double r = static_cast<double>(rng.Next()) / 32767.0;
            const double wl = wlMin + (wlMax - wlMin) * r;
            const double amp = (ampMin + (ampMax - ampMin) * r) / static_cast<double>(nWaves);
            // Note: in Waveform.dll, amplitude is in 1/65536 units scaled by 4096 (so 100% = 2.0 in [-1,1] space? Let's scale cleanly and verify via Oracle!)
            u.waveTable[i][0] = static_cast<float>((std::max)(1e-5, wl));
            u.waveTable[i][1] = static_cast<float>(amp);
            u.waveTable[i][2] = 0.0f;
            u.waveTable[i][3] = 0.0f;
        }
        break;
    }
    case TransformKind::Ripple: {
        // Zigzag: p0=rotation(0..180), p1=numWaves(0.1..30), i0=area(0/1), p2=radius(0.1..100), p3=shape(-0.9..0.9), center
        setupAreaBox(tp.i0, tp.p2, tp.p3);
        u.oobMode = 1; // original outside unit circle
        u.f0 = static_cast<float>(std::clamp(tp.p0, 0.0, 180.0) * kPi / 180.0);
        u.f1 = static_cast<float>(std::clamp(tp.p1, 0.1, 30.0));
        break;
    }
    }
}

} // namespace SmoothTransform
