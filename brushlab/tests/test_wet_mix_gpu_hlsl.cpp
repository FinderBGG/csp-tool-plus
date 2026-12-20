#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>

#include "VramDabDevice.h"
#include "ColorMixMath.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

using namespace BrushLabVram;
namespace ColorMix = ColorMixMath;

int AbsDiff(int a, int b) noexcept { return a >= b ? (a - b) : (b - a); }

bool TestStrokeCompositeColorMix(VramDabDevice& dev) {
    // First verify ALL 8 native blend modes remain 0-LSB bit-exact when colorMixPaintMode == 0
    if (!dev.WarmupStrokeCompositeSelfTest()) {
        std::printf("[FAIL] WarmupStrokeCompositeSelfTest failed!\n");
        return false;
    }
    std::printf("[PASS] WarmupStrokeCompositeSelfTest (8 native modes x 4 variants, 0-LSB)\n");

    constexpr uint32_t kW = 32, kH = 32, kN = kW * kH;
    std::vector<uint16_t> strokeAlpha(kN, 0u);
    std::vector<uint32_t> strokeColor(kN, 0u);
    std::vector<uint8_t> baseAlpha(kN, 0u);
    std::vector<uint32_t> baseColor(kN, 0u);
    std::vector<uint8_t> maskBytes(kN, 255u);

    uint32_t rng = 0x2468ACE1u;
    auto nextRng = [&]() noexcept -> uint32_t {
        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
        return rng;
    };
    for (uint32_t i = 0; i < kN; ++i) {
        const uint32_t r = nextRng();
        if ((i & 7u) == 0u) strokeAlpha[i] = 0u;
        else if ((i & 7u) == 1u) strokeAlpha[i] = 32768u;
        else strokeAlpha[i] = static_cast<uint16_t>((r & 0x7FFFu) + 1u);

        const uint32_t b = nextRng();
        if ((i & 5u) == 0u) baseAlpha[i] = 0u;
        else if ((i & 5u) == 1u) baseAlpha[i] = 255u;
        else baseAlpha[i] = static_cast<uint8_t>((b & 0xFFu) | 1u);
        baseColor[i] = (b & 0x00FFFFFFu) | 0x5A000000u;
        strokeColor[i] = (nextRng() & 0x00FFFFFFu) | 0xA5000000u;
        maskBytes[i] = ((i & 3u) == 0u) ? 0u : (((i & 3u) == 1u) ? 255u : static_cast<uint8_t>(nextRng() & 0xFFu));
    }

    // Upload stroke tile into VramTilePool via SubmitDab2DTiles? Even simpler: SubmitDab2DTiles with zero-area or
    // use a 1x1 tip dab, OR let's populate stroke tile via SubmitDab2DTiles (identity 1:1 tip!).
    // Actually we can submit a 1-dab 32x32 tile with inkDensity=32768 and a custom tip!
    // Wait: let's upload strokeAlpha/strokeColor directly by running a 0-coverage dab (inkDensity=0) so tile is uploaded as-is!
    std::vector<uint32_t> tip1(1, 0x00000000u);
    dev.BindTip(0x999001ULL, 1u, 1u, tip1);
    std::vector<uint32_t> dummyPaper(1, 128u);
    dev.BindPaper(0x999002ULL, 1u, 1u, dummyPaper);

    SingleTileDab2D seedJob{};
    seedJob.key = {0xD0010001ULL, 0xD0010002ULL, 0, 0, kW, kH};
    seedJob.host.alphaData = reinterpret_cast<uint8_t*>(strokeAlpha.data());
    seedJob.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
    seedJob.host.colorData = reinterpret_cast<uint8_t*>(strokeColor.data());
    seedJob.host.colorPitch = int32_t(kW * sizeof(uint32_t));
    seedJob.host.alphaBlock = 0xD0011001ULL;
    seedJob.host.colorBlock = 0xD0011002ULL;
    seedJob.desc.clipX = 0; seedJob.desc.clipY = 0;
    seedJob.desc.width = kW; seedJob.desc.height = kH;
    seedJob.desc.tipW = 1; seedJob.desc.tipH = 1;
    seedJob.desc.inkDensity = 0; // 0 coverage -> preserves uploaded strokeAlpha & strokeColor verbatim!
    seedJob.desc.tipMode = 0;
    dev.SubmitDab2DTiles({seedJob}, false);

    std::vector<uint8_t> destAlpha(kN);
    std::vector<uint32_t> destColor(kN);
    int maxErrAll = 0;
    uint32_t totalChecked = 0;
    uint32_t totalChangedFromNormal = 0;

    for (uint32_t colorMixMode : {0u, 1u, 2u}) {
        for (int variant = 0; variant < 4; ++variant) {
            const bool alphaLock = (variant == 1);
            const bool useMask = (variant == 2);
            const bool perPixelColor = (variant == 3);
            const uint32_t opacity = (variant == 0) ? 32768u : 22000u;
            const uint8_t constR = 225u, constG = 90u, constB = 45u;

            destAlpha = baseAlpha;
            destColor = baseColor;

            StrokeCompositeParams params{};
            params.blendMode = 0u;
            params.opacity = opacity;
            params.alphaWriteEnabled = alphaLock ? 0u : 1u;
            params.constR = constR;
            params.constG = constG;
            params.constB = constB;
            params.usePerPixelStrokeColor = perPixelColor ? 1u : 0u;
            params.colorMixPaintMode = colorMixMode;

            StrokeCompositeTileInput in{};
            in.strokeKey = seedJob.key;
            in.subX0 = 0; in.subY0 = 0; in.subW = kW; in.subH = kH;
            in.hasBase = true;
            in.baseKey = {0xD0020001ULL, 0, 0, kW, kH};
            in.baseHost.alphaData = baseAlpha.data();
            in.baseHost.alphaPitch = int32_t(kW);
            in.baseHost.colorData = reinterpret_cast<uint8_t*>(baseColor.data());
            in.baseHost.colorPitch = int32_t(kW * sizeof(uint32_t));
            in.baseHost.colorStep = 4;
            in.baseHost.pagedBlock = 0xD0021001ULL;
            in.baseHost.gen = 1u;
            in.baseSubX0 = 0; in.baseSubY0 = 0;
            in.destAlphaData = destAlpha.data();
            in.destAlphaPitch = int32_t(kW);
            in.destColorData = reinterpret_cast<uint8_t*>(destColor.data());
            in.destColorPitch = int32_t(kW * sizeof(uint32_t));
            in.destPagedBlock = 0xD0031001ULL;
            in.hasMask = useMask;
            in.maskOffsetBytes = 0u;

            if (!dev.SubmitStrokeToLayerComposite(params, {in}, maskBytes, false, nullptr)) {
                std::printf("[FAIL] SubmitStrokeToLayerComposite returned false (mode=%u var=%d)\n", colorMixMode, variant);
                return false;
            }

            const int tol = (colorMixMode == 0u) ? 0 : 1;
            for (uint32_t i = 0; i < kN; ++i) {
                const uint32_t baseBgra = (baseColor[i] & 0x00FFFFFFu) | (uint32_t(baseAlpha[i]) << 24);
                uint8_t sR = constR, sG = constG, sB = constB;
                if (perPixelColor && strokeAlpha[i] != 0u) {
                    sB = static_cast<uint8_t>(strokeColor[i] & 0xFFu);
                    sG = static_cast<uint8_t>((strokeColor[i] >> 8) & 0xFFu);
                    sR = static_cast<uint8_t>((strokeColor[i] >> 16) & 0xFFu);
                }

                const uint32_t expBgra = ColorMix::ComputeColorMixStrokeToLayerPixel(
                    strokeAlpha[i], baseBgra, sR, sG, sB,
                    static_cast<ColorMix::PaintMode>(colorMixMode),
                    opacity, alphaLock ? 0u : 1u, useMask, maskBytes[i]);
                const uint32_t normBgra = ColorMix::ComputeColorMixStrokeToLayerPixel(
                    strokeAlpha[i], baseBgra, sR, sG, sB,
                    ColorMix::PaintMode::Normal,
                    opacity, alphaLock ? 0u : 1u, useMask, maskBytes[i]);
                const uint8_t expB = static_cast<uint8_t>(expBgra & 0xFFu);
                const uint8_t expG = static_cast<uint8_t>((expBgra >> 8) & 0xFFu);
                const uint8_t expR = static_cast<uint8_t>((expBgra >> 16) & 0xFFu);
                const uint8_t expA = static_cast<uint8_t>((expBgra >> 24) & 0xFFu);
                const uint8_t normB = static_cast<uint8_t>(normBgra & 0xFFu);
                const uint8_t normG = static_cast<uint8_t>((normBgra >> 8) & 0xFFu);
                const uint8_t normR = static_cast<uint8_t>((normBgra >> 16) & 0xFFu);

                const uint8_t gotB = static_cast<uint8_t>(destColor[i] & 0xFFu);
                const uint8_t gotG = static_cast<uint8_t>((destColor[i] >> 8) & 0xFFu);
                const uint8_t gotR = static_cast<uint8_t>((destColor[i] >> 16) & 0xFFu);
                const uint8_t gotA = destAlpha[i];

                const int eR = AbsDiff(gotR, expR);
                const int eG = AbsDiff(gotG, expG);
                const int eB = AbsDiff(gotB, expB);
                const int eA = AbsDiff(gotA, expA);
                const int em = (std::max)({eR, eG, eB, eA});
                if (em > maxErrAll) maxErrAll = em;
                if (em > tol) {
                    std::printf("[FAIL] StrokeComposite mode=%u var=%d px=%u got=(%u,%u,%u,%u) exp=(%u,%u,%u,%u) err=%d\n",
                        colorMixMode, variant, i, gotR, gotG, gotB, gotA, expR, expG, expB, expA, em);
                    return false;
                }
                if (colorMixMode != 0u && (gotR != normR || gotG != normG || gotB != normB)) {
                    ++totalChangedFromNormal;
                }
                ++totalChecked;
            }
        }
    }
    dev.FlushAllDirtyAndEvict();
    std::printf("[PASS] GPU StrokeComposite ColorMix parity: checked=%u px, maxErr=%d LSB, vivid/deep diffPixels=%u\n",
        totalChecked, maxErrAll, totalChangedFromNormal);
    if (totalChangedFromNormal <= 100u) return false;

    // Test "通常化透明像素" (normalizeTransparent = 1) on ALL 4 GPU native non-alpha-writing modes (7, 8, 11, 14)!
    {
        std::vector<uint16_t> sA(kN, 20000u);
        std::vector<uint32_t> sC(kN, 0x802060E0u); // tagged self-mix BGR (R=0xE0, G=0x60, B=0x20)
        std::vector<uint8_t> bA(kN, 0u);
        std::vector<uint32_t> bC(kN, 0u);
        for (uint32_t i = 0; i < kN; ++i) {
            if ((i % 3u) == 0u) bA[i] = 0u;
            else if ((i % 3u) == 1u) bA[i] = 128u;
            else bA[i] = 255u;
            bC[i] = (40u) | (100u << 8) | (150u << 16);
        }
        SingleTileDab2D sj{};
        sj.key = {0xD0090001ULL, 0xD0090002ULL, 0, 0, kW, kH};
        sj.host.alphaData = reinterpret_cast<uint8_t*>(sA.data());
        sj.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
        sj.host.colorData = reinterpret_cast<uint8_t*>(sC.data());
        sj.host.colorPitch = int32_t(kW * sizeof(uint32_t));
        sj.host.alphaBlock = 0xD0091001ULL;
        sj.host.colorBlock = 0xD0091002ULL;
        sj.desc.width = kW; sj.desc.height = kH; sj.desc.tipW = 1; sj.desc.tipH = 1; sj.desc.inkDensity = 0;
        dev.SubmitDab2DTiles({sj}, false);

        for (uint32_t bm : {1u, 7u, 8u, 11u, 14u}) {
            std::vector<uint8_t> dA0 = bA, dA1 = bA, dALock = bA;
            std::vector<uint32_t> dC0 = bC, dC1 = bC, dCLock = bC;
            auto runBm = [&](uint32_t normTrans, uint32_t alphaWr, std::vector<uint8_t>& dA, std::vector<uint32_t>& dC) -> bool {
                StrokeCompositeParams p{};
                p.blendMode = bm;
                p.opacity = 24576u;
                p.alphaWriteEnabled = alphaWr;
                p.constR = 240u; p.constG = 180u; p.constB = 50u;
                p.normalizeTransparent = normTrans;
                StrokeCompositeTileInput in{};
                in.strokeKey = sj.key;
                in.subW = kW; in.subH = kH;
                in.hasBase = true;
                in.baseKey = {0xD0095000ULL + bm * 4u + normTrans * 2u + alphaWr, 0, 0, kW, kH};
                in.baseHost.alphaData = bA.data(); in.baseHost.alphaPitch = int32_t(kW);
                in.baseHost.colorData = reinterpret_cast<uint8_t*>(bC.data());
                in.baseHost.colorPitch = int32_t(kW * sizeof(uint32_t));
                in.baseHost.colorStep = 4;
                in.baseHost.pagedBlock = in.baseKey.image;
                in.baseHost.gen = 1u;
                in.destAlphaData = dA.data(); in.destAlphaPitch = int32_t(kW);
                in.destColorData = reinterpret_cast<uint8_t*>(dC.data()); in.destColorPitch = int32_t(kW * sizeof(uint32_t));
                in.destPagedBlock = 0xD0099000ULL + bm * 4u + normTrans * 2u + alphaWr;
                return dev.SubmitStrokeToLayerComposite(p, {in}, {}, false, nullptr);
            };
            if (!runBm(0u, 1u, dA0, dC0) || !runBm(1u, 1u, dA1, dC1) || !runBm(1u, 0u, dALock, dCLock)) {
                std::printf("[FAIL] NormTrans native mode=%u dispatch failed\n", bm);
                return false;
            }
            const uint32_t a15 = (20000u * 24576u) >> 15;
            for (uint32_t i = 0; i < kN; ++i) {
                if (bA[i] == 0u) {
                    // Non-alpha modes leave native transparent; Darken writes Normal natively too; AlphaLock stays transparent!
                    if ((bm != 1u && dA0[i] != 0u) || dA1[i] == 0u || dALock[i] != 0u) {
                        std::printf("[FAIL] NormTrans bm=%u blank px=%u dA0=%u dA1=%u dALock=%u\n", bm, i, dA0[i], dA1[i], dALock[i]);
                        return false;
                    }
                    const uint32_t exp = ColorMix::ComputePorterDuffNormTransPixel(0u, 0u, 240u, 180u, 50u, a15);
                    if (dA1[i] != (exp >> 24) || (dC1[i] & 0xFFFFFFu) != (exp & 0xFFFFFFu)) {
                        std::printf("[FAIL] NormTrans bm=%u blank mismatch\n", bm);
                        return false;
                    }
                } else if (bA[i] == 255u) {
                    // 0-LSB exact native CSP output on opaque pixels!
                    if (dA1[i] != 255u || (dC1[i] & 0xFFFFFFu) != (dC0[i] & 0xFFFFFFu)) {
                        std::printf("[FAIL] NormTrans bm=%u opaque 0-LSB mismatch\n", bm);
                        return false;
                    }
                } else {
                    // 0 < baseA < 255: exact Porter-Duff match against CPU helper (un-matted for bm==1 Darken!)
                    const uint32_t cspRef = (bm == 1u)
                        ? ColorMix::ComputeUnmattedBlendOpaquePixel(1, 150u, 100u, 40u, 240u, 180u, 50u, a15)
                        : (dC0[i] & 0xFFFFFFu);
                    const uint32_t exp = ColorMix::ComputePorterDuffNormTransPixel(bA[i], cspRef, 240u, 180u, 50u, a15);
                    if (dA1[i] != (exp >> 24) || (dC1[i] & 0xFFFFFFu) != (exp & 0xFFFFFFu)) {
                        std::printf("[FAIL] NormTrans bm=%u semi px=%u got=(%06X,%u) exp=(%06X,%u)\n",
                            bm, i, dC1[i] & 0xFFFFFFu, dA1[i], exp & 0xFFFFFFu, exp >> 24);
                        return false;
                    }
                }
            }
        }
        dev.FlushAllDirtyAndEvict();
        std::printf("[PASS] GPU StrokeComposite NormTrans (modes 1/7/8/11/14): 0-LSB opaque, exact Normal on blank, un-matted Darken + exact Porter-Duff on semi, AlphaLock respected!\n");
    }
    return true;
}

bool TestNormalBrushSelfMixShaders(VramDabDevice& dev) {
    std::vector<uint32_t> tip1(1, 0x000000FFu); // Pure-Alpha solid tip
    dev.BindTip(0xCC0001ULL, 1u, 1u, tip1);
    std::vector<uint32_t> paper1(1, 128u);
    dev.BindPaper(0xCC0002ULL, 1u, 1u, paper1);

    const uint32_t ochreBgr = 80u | (120u << 8) | (180u << 16);

    // 1. Exact GPU UpdateColorMixTipCS (bristle-carry model) + Dab2D + StrokeComposite:
    //    6-Pass Continuous Hatching [16..96] + 3D Post-Overlap Exit [96..160] on Blank & White (Vivid & Deep)!
    //    Verifies: Blank Pass 1 stays pure fg, soft progression (Vivid > Deep), smooth post-overlap color CARRY
    //    (does NOT snap back to fg on leaving overlap!), and velvety gradient (<= 4 LSB/px, ZERO step cliffs!).
    {
        constexpr uint32_t kW = 192u, kH = 32u, kN = kW * kH;
        constexpr int32_t kD = 16;
        uint32_t blankOvG[2] = {}, whiteOvG[2] = {};
        for (int isWhite = 0; isWhite < 2; ++isWhite) {
            for (uint32_t mode : {1u, 2u}) {
                std::vector<uint16_t> sA(kN, 0u);
                std::vector<uint32_t> sC(kN, 0u);
                std::vector<uint8_t> bA(kN, isWhite ? 255u : 0u);
                std::vector<uint32_t> bC(kN, isWhite ? 0x00FFFFFFu : 0u);
                const uintptr_t baseImg = 0xC0500000ULL + uint64_t(isWhite) * 16u + mode;

                dev.ResetColorMixTipState(true);
                dev.SetActiveStrokeBaseImg(baseImg);
                ColorMixPrefetchBaseTile pf{};
                pf.key = {baseImg, 0, 0, kW, kH};
                pf.host.alphaData = bA.data(); pf.host.alphaPitch = int32_t(kW);
                pf.host.colorData = reinterpret_cast<uint8_t*>(bC.data()); pf.host.colorPitch = int32_t(kW * 4u);
                pf.host.colorStep = 4; pf.host.pagedBlock = baseImg; pf.host.gen = 1u;
                dev.PrefetchColorMixBaseTiles({pf});

                SingleTileDab2D job{};
                job.key = {0xC1000000ULL + uint64_t(isWhite) * 32u + mode * 2u,
                           0xC1000001ULL + uint64_t(isWhite) * 32u + mode * 2u, 0, 0, kW, kH};
                job.host.alphaData = reinterpret_cast<uint8_t*>(sA.data());
                job.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
                job.host.colorData = reinterpret_cast<uint8_t*>(sC.data());
                job.host.colorPitch = int32_t(kW * sizeof(uint32_t));
                job.host.alphaBlock = job.key.alphaImage + 0x1000u;
                job.host.colorBlock = job.key.colorImage + 0x1000u;
                job.desc.tipW = 1; job.desc.tipH = 1;
                job.desc.inkDensity = 16384u; // 50%
                job.desc.targetAlpha = 32768u;
                job.desc.color0 = ochreBgr;
                job.desc.tipMode = 1u;
                job.desc.colorMixFlags = (mode & 3u) | 4u | 8u;
                job.desc.colorMixFgColorBgr = ochreBgr;
                job.desc.colorMixSelfMixGainQ15 = 32768u;

                uint32_t dabIdx = 0u;
                auto stampAt = [&](int32_t cx) {
                    job.desc.clipX = cx - kD / 2;
                    job.desc.clipY = 16 - kD / 2;
                    job.desc.width = uint32_t(kD);
                    job.desc.height = uint32_t(kD);
                    ColorMixTipUpdateJob tj{};
                    tj.clipX = job.desc.clipX; tj.clipY = job.desc.clipY;
                    tj.width = job.desc.width; tj.height = job.desc.height;
                    tj.mode = mode;
                    tj.fgColorBgr = ochreBgr;
                    tj.resetState = (dabIdx == 0u) ? 1u : 0u;
                    tj.strokeOpacity15 = 32768u;
                    tj.blending = 0.45f; tj.dilution = 0.0f; tj.persistence = 0.55f; tj.steps = 1.0f;
                    tj.epochTag = mode;
                    dev.DispatchColorMixTipUpdate(tj, {job});
                    dev.SubmitDab2DTiles({job}, false);
                    ++dabIdx;
                };

                auto compositeCanvas = [&](std::vector<uint32_t>& outC, uint64_t dstTag) -> bool {
                    std::vector<uint8_t> dA = bA;
                    outC = bC;
                    StrokeCompositeParams p{};
                    p.blendMode = 0u; p.opacity = 32768u; p.alphaWriteEnabled = 1u;
                    p.constR = 180u; p.constG = 120u; p.constB = 80u;
                    p.colorMixPaintMode = mode; p.useColorMixSelfMixedColor = 1u;
                    p.colorMixingQ15 = 14746u;
                    StrokeCompositeTileInput in{};
                    in.strokeKey = job.key; in.subW = kW; in.subH = kH;
                    in.hasBase = true;
                    in.baseKey = pf.key; in.baseHost = pf.host;
                    in.destAlphaData = dA.data(); in.destAlphaPitch = int32_t(kW);
                    in.destColorData = reinterpret_cast<uint8_t*>(outC.data()); in.destColorPitch = int32_t(kW * 4u);
                    in.destPagedBlock = dstTag;
                    return dev.SubmitStrokeToLayerComposite(p, {in}, {}, false, nullptr);
                };

                // Pass 1: [16..96] at 0.125 D (step = 2 px)
                for (int32_t cx = 16; cx <= 96; cx += 2) stampAt(cx);
                std::vector<uint32_t> p1Out;
                if (!compositeCanvas(p1Out, baseImg + 0x2000u)) {
                    std::printf("[FAIL] GPU bristle-carry Pass1 composite failed\n");
                    return false;
                }
                const uint32_t p1Mid = p1Out[16u * kW + 56u];
                const uint32_t p1R = (p1Mid >> 16) & 255u, p1G = (p1Mid >> 8) & 255u, p1B = p1Mid & 255u;

                // Passes 2..6: continuous back-and-forth hatching over [16..96]
                for (int pass = 2; pass <= 6; ++pass) {
                    if ((pass & 1) == 0) {
                        for (int32_t cx = 96; cx >= 16; cx -= 2) stampAt(cx);
                    } else {
                        for (int32_t cx = 16; cx <= 96; cx += 2) stampAt(cx);
                    }
                }
                // 3D Post-overlap exit onto fresh canvas [96..160]
                for (int32_t cx = 98; cx <= 160; cx += 2) stampAt(cx);

                std::vector<uint32_t> endOut;
                if (!compositeCanvas(endOut, baseImg + 0x3000u)) {
                    std::printf("[FAIL] GPU bristle-carry End composite failed\n");
                    return false;
                }
                dev.FlushAllDirtyAndEvict();

                const uint32_t ovMid   = endOut[16u * kW + 56u];
                const uint32_t exNear  = endOut[16u * kW + 104u]; // +0.5 D past overlap!
                const uint32_t exFar   = endOut[16u * kW + 148u]; // +3.25 D past overlap!
                const uint32_t ovG     = (ovMid >> 8) & 255u;
                const uint32_t exNearG = (exNear >> 8) & 255u;
                const uint32_t exFarG  = (exFar >> 8) & 255u;
                int maxGrad = 0;
                for (uint32_t x = 90u; x < 154u; ++x) {
                    const int g0 = int((endOut[16u * kW + x] >> 8) & 255u);
                    const int g1 = int((endOut[16u * kW + x + 1u] >> 8) & 255u);
                    maxGrad = (std::max)(maxGrad, AbsDiff(g0, g1));
                }

                if (!isWhite) {
                    blankOvG[mode - 1u] = ovG;
                    // Real bristle-carry model Brush (0x10, softOpaqueCap=0) on Blank: Pass 1 gently self-mixes
                    // trailing tail (100..119), Pass 6 deepens smoothly (< 102), post-overlap exit (+0.5D & +3.25D)
                    // KEEPS the carried mixed color smoothly along blank exit, with velvety gradient maxGrad <= 3 LSB/px!
                    if (p1G < 100u || p1G > 119u ||
                        ovG >= 102u || exNearG >= p1G - 10u || exFarG >= p1G - 8u || maxGrad > 3) {
                        std::printf("[FAIL] GPU Solid bristle-carry Blank mode=%u: P1=(%u,%u,%u) ovG=%u exNearG=%u exFarG=%u maxGrad=%d\n",
                            mode, p1R, p1G, p1B, ovG, exNearG, exFarG, maxGrad);
                        return false;
                    }
                    std::printf("[PASS] GPU Solid bristle-carry Blank mode=%u: P1=(%u,%u,%u) -> 6passG=%u -> +0.5D=%u -> +3.25D=%u (maxGrad=%d LSB/px)\n",
                        mode, p1R, p1G, p1B, ovG, exNearG, exFarG, maxGrad);
                } else {
                    whiteOvG[mode - 1u] = ovG;
                    // On opaque White (Brush 0x10 full kLoad): Pass 1 soft pastel, Pass 6 rich mix, exit carries
                    // across +0.5D and smoothly lightens back toward fresh White by +3.25D!
                    if (p1G < 170u || ovG >= p1G - 35u || exNearG >= p1G - 20u || exFarG <= exNearG + 8u || maxGrad > 3) {
                        std::printf("[FAIL] GPU Solid bristle-carry White mode=%u: P1G=%u ovG=%u exNearG=%u exFarG=%u maxGrad=%d\n",
                            mode, p1G, ovG, exNearG, exFarG, maxGrad);
                        return false;
                    }
                    std::printf("[PASS] GPU Solid bristle-carry White mode=%u: P1G=%u -> 6passG=%u -> +0.5D=%u -> +3.25D=%u (maxGrad=%d LSB/px)\n",
                        mode, p1G, ovG, exNearG, exFarG, maxGrad);
                }
            }
        }
        if (blankOvG[0] <= blankOvG[1] || whiteOvG[0] <= whiteOvG[1]) {
            std::printf("[FAIL] GPU Solid bristle-carry Vivid must be brighter than Deep: blank=(%u,%u) white=(%u,%u)\n",
                blankOvG[0], blankOvG[1], whiteOvG[0], whiteOvG[1]);
            return false;
        }
    }

    // 2. MultiDab2D & DabRows 0-LSB parity with Dab2D using GPU colorMixTipState!
    {
        constexpr uint32_t kW = 16u, kH = 16u, kN = kW * kH;
        const uint32_t redBgr = 255u << 16;
        const uint32_t colorMixFlagsVivid = 1u | 4u | 8u;
        std::vector<uint8_t> whiteA(kN, 255u);
        std::vector<uint32_t> whiteC(kN, 0x00FFFFFFu);
        const uintptr_t baseImg = 0xC2009999ULL;

        auto primeTipOverWhite = [&](const TileKey& key) {
            dev.ResetColorMixTipState(true);
            dev.SetActiveStrokeBaseImg(baseImg);
            ColorMixPrefetchBaseTile pf{};
            pf.key = {baseImg, 0, 0, kW, kH};
            pf.host.alphaData = whiteA.data(); pf.host.alphaPitch = int32_t(kW);
            pf.host.colorData = reinterpret_cast<uint8_t*>(whiteC.data()); pf.host.colorPitch = int32_t(kW * 4u);
            pf.host.colorStep = 4; pf.host.pagedBlock = baseImg; pf.host.gen = 1u;
            dev.PrefetchColorMixBaseTiles({pf});
            SingleTileDab2D ref{};
            ref.key = key;
            ref.desc.width = kW; ref.desc.height = kH;
            ColorMixTipUpdateJob tj{};
            tj.width = kW; tj.height = kH; tj.mode = 1u; tj.fgColorBgr = redBgr; tj.resetState = 1u;
            dev.DispatchColorMixTipUpdate(tj, {ref});
        };

        std::vector<uint16_t> aSeq(kN, 0u), aMulti(kN, 0u), aRow(kN, 0u);
        std::vector<uint32_t> cSeq(kN, 0u), cMulti(kN, 0u), cRow(kN, 0u);
        SingleTileDab2D job{};
        job.key = {0xC1500001ULL, 0xC1500002ULL, 0, 0, kW, kH};
        job.host.alphaData = reinterpret_cast<uint8_t*>(aSeq.data());
        job.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
        job.host.colorData = reinterpret_cast<uint8_t*>(cSeq.data());
        job.host.colorPitch = int32_t(kW * sizeof(uint32_t));
        job.host.alphaBlock = 0xC1501001ULL; job.host.colorBlock = 0xC1501002ULL;
        job.desc.width = kW; job.desc.height = kH; job.desc.tipW = 1; job.desc.tipH = 1;
        job.desc.inkDensity = 16384u; job.desc.targetAlpha = 32768u;
        job.desc.color0 = redBgr; job.desc.tipMode = 1u;
        job.desc.colorMixFlags = colorMixFlagsVivid; job.desc.colorMixFgColorBgr = redBgr;

        primeTipOverWhite(job.key);
        for (int i = 0; i < 3; ++i) dev.SubmitDab2DTiles({job}, false);
        dev.FlushAllDirtyAndEvict();

        SingleTileDab2D mJob = job;
        mJob.key = {0xC2000001ULL, 0xC2000002ULL, 0, 0, kW, kH};
        mJob.host.alphaData = reinterpret_cast<uint8_t*>(aMulti.data());
        mJob.host.colorData = reinterpret_cast<uint8_t*>(cMulti.data());
        mJob.host.alphaBlock = 0xC2001001ULL; mJob.host.colorBlock = 0xC2001002ULL;
        primeTipOverWhite(mJob.key);
        std::vector<SingleTileDab2D> d1 = {mJob}, d2 = {mJob}, d3 = {mJob};
        std::vector<const std::vector<SingleTileDab2D>*> lists = {&d1, &d2, &d3};
        dev.SubmitMultiDab2D(lists, false);
        dev.FlushAllDirtyAndEvict();
        if (aMulti != aSeq || cMulti != cSeq || (cMulti[0] & 0xC0000000u) != 0xC0000000u) {
            std::printf("[FAIL] MultiDab2D diverged from Dab2D! got=%08X exp=%08X\n", cMulti[0], cSeq[0]);
            return false;
        }

        std::vector<TileRowSubmission> rows;
        for (uint32_t y = 0; y < kH; ++y) {
            TileRowSubmission s{};
            s.key = {0xC3000001ULL, 0xC3000002ULL, 0, 0, kW, kH};
            s.host.alphaData = reinterpret_cast<uint8_t*>(aRow.data());
            s.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
            s.host.colorData = reinterpret_cast<uint8_t*>(cRow.data());
            s.host.colorPitch = int32_t(kW * sizeof(uint32_t));
            s.host.alphaBlock = 0xC3001001ULL; s.host.colorBlock = 0xC3001002ULL;
            s.localX = 0; s.localY = int32_t(y);
            s.row.geometry[1] = kW; s.row.geometry[2] = 1u; s.row.geometry[3] = 1u;
            s.row.flags[0] = 1u; s.row.flags[1] = 1u; s.row.flags[2] = 1u;
            s.row.ink[0] = 16384u; s.row.ink[1] = 32768u;
            s.row.colors[0] = redBgr;
            rows.push_back(s);
        }
        dev.ResetColorMixTipState(true);
        dev.SetActiveStrokeBaseImg(baseImg);
        ColorMixPrefetchBaseTile pfRow{};
        pfRow.key = {baseImg, 0, 0, kW, kH};
        pfRow.host.alphaData = whiteA.data(); pfRow.host.alphaPitch = int32_t(kW);
        pfRow.host.colorData = reinterpret_cast<uint8_t*>(whiteC.data()); pfRow.host.colorPitch = int32_t(kW * 4u);
        pfRow.host.colorStep = 4; pfRow.host.pagedBlock = baseImg; pfRow.host.gen = 1u;
        dev.PrefetchColorMixBaseTiles({pfRow});
        ColorMixTipUpdateJob tjRow{};
        tjRow.width = kW; tjRow.height = kH; tjRow.mode = 1u; tjRow.fgColorBgr = redBgr; tjRow.resetState = 1u;
        dev.DispatchColorMixTipUpdateRows(tjRow, rows);
        for (int i = 0; i < 3; ++i) dev.SubmitDabRows(rows, nullptr, 1u | 4u | 8u, redBgr, 32768u, 0u);
        dev.FlushAllDirtyAndEvict();
        if (aRow != aSeq || cRow != cSeq) {
            std::printf("[FAIL] DabRows diverged from Dab2D! got=(%08X,%u) exp=(%08X,%u)\n",
                cRow[0], aRow[0], cSeq[0], aSeq[0]);
            return false;
        }

        // 3. maxMode = 1 ("比较浓度"): preserves exact alpha cap (16384) while smoothly blending color!
        std::vector<uint16_t> aMax(kN, 0u);
        std::vector<uint32_t> cMax(kN, 0u);
        SingleTileDab2D maxJob = job;
        maxJob.key = {0xC4000001ULL, 0xC4000002ULL, 0, 0, kW, kH};
        maxJob.host.alphaData = reinterpret_cast<uint8_t*>(aMax.data());
        maxJob.host.colorData = reinterpret_cast<uint8_t*>(cMax.data());
        maxJob.host.alphaBlock = 0xC4001001ULL; maxJob.host.colorBlock = 0xC4001002ULL;
        maxJob.desc.maxMode = 1u;
        // Dab 0: Red tip state
        dev.ResetColorMixTipState(true);
        maxJob.desc.color0 = redBgr; maxJob.desc.colorMixFgColorBgr = redBgr;
        dev.SubmitDab2DTiles({maxJob}, false);
        // Dab 1: Blue tip state (blends smoothly with Red while keeping alpha capped at 16384!)
        const uint32_t blueBgr = 255u;
        maxJob.desc.color0 = blueBgr; maxJob.desc.colorMixFgColorBgr = blueBgr;
        dev.SubmitDab2DTiles({maxJob}, false);
        dev.FlushAllDirtyAndEvict();
        const uint32_t maxR = (cMax[0] >> 16) & 255u, maxB = cMax[0] & 255u;
        if (aMax[0] != 16384u || (cMax[0] & 0x80000000u) == 0u || maxR < 60u || maxR > 195u || maxB < 60u || maxB > 195u) {
            std::printf("[FAIL] Dab2D maxMode smooth blend failed: a=%u RGB=(%u,%u,%u)\n",
                aMax[0], maxR, (cMax[0] >> 8) & 255u, maxB);
            return false;
        }

        // 4. Dab2DMip + MultiDab2DMip with colorMixTipState
        std::vector<uint32_t> tip8(64, 0x000000FFu);
        dev.BindTip(0xCC0009ULL, 8u, 8u, tip8);
        std::vector<uint16_t> aMip(kN, 0u);
        std::vector<uint32_t> cMip(kN, 0u);
        SingleTileDab2D mipJob = job;
        mipJob.key = {0xC5000001ULL, 0xC5000002ULL, 0, 0, kW, kH};
        mipJob.host.alphaData = reinterpret_cast<uint8_t*>(aMip.data());
        mipJob.host.colorData = reinterpret_cast<uint8_t*>(cMip.data());
        mipJob.host.alphaBlock = 0xC5001001ULL; mipJob.host.colorBlock = 0xC5001002ULL;
        mipJob.desc.tipW = 8u; mipJob.desc.tipH = 8u;
        mipJob.desc.stepX0 = 32768; mipJob.desc.stepX2 = 32768;
        mipJob.desc.rowStepY0 = 32768; mipJob.desc.rowStepY2 = 32768;
        primeTipOverWhite(mipJob.key);
        dev.SetMipmapEnabled(true);
        dev.SubmitDab2DTiles({mipJob}, true);
        std::vector<SingleTileDab2D> m1 = {mipJob}, m2 = {mipJob};
        std::vector<const std::vector<SingleTileDab2D>*> mLists = {&m1, &m2};
        dev.SubmitMultiDab2D(mLists, true);
        dev.FlushAllDirtyAndEvict();
        dev.SetMipmapEnabled(false);
        if ((cMip[0] & 0xC0000000u) != 0xC0000000u) {
            std::printf("[FAIL] Dab2DMip/MultiDab2DMip colorMixTipState failed: c=%08X\n", cMip[0]);
            return false;
        }

        // 5. Dab-0 Fallback (bit30 == 0 on non-blank layer before BaseLayer upload) matches ComputeColorMixDab0Color8!
        dev.BindTip(0xCC0001ULL, 1u, 1u, tip1);
        for (uint32_t mode : {1u, 2u}) {
            std::vector<uint16_t> aD0(kN, 0u);
            std::vector<uint32_t> cD0(kN, 0u);
            SingleTileDab2D d0Job = job;
            d0Job.key = {0xC7000000ULL + mode * 2u, 0xC7000001ULL + mode * 2u, 0, 0, kW, kH};
            d0Job.host.alphaData = reinterpret_cast<uint8_t*>(aD0.data());
            d0Job.host.colorData = reinterpret_cast<uint8_t*>(cD0.data());
            d0Job.host.alphaBlock = d0Job.key.alphaImage + 0x1000u;
            d0Job.host.colorBlock = d0Job.key.colorImage + 0x1000u;
            d0Job.desc.inkDensity = 32768u; d0Job.desc.color0 = ochreBgr;
            d0Job.desc.colorMixFlags = (mode & 3u) | 4u | 8u; d0Job.desc.colorMixFgColorBgr = ochreBgr;
            dev.ResetColorMixTipState(true); // activeStrokeBaseImg_ == 0 -> bit30 stays 0!
            ColorMixTipUpdateJob tj{};
            tj.width = kW; tj.height = kH; tj.mode = mode; tj.fgColorBgr = ochreBgr; tj.resetState = 1u;
            dev.DispatchColorMixTipUpdate(tj, {d0Job});
            dev.SubmitDab2DTiles({d0Job}, false);

            std::vector<uint8_t> dA = whiteA;
            std::vector<uint32_t> dC = whiteC;
            StrokeCompositeParams p{};
            p.blendMode = 0u; p.opacity = 32768u; p.alphaWriteEnabled = 1u;
            p.constR = 180u; p.constG = 120u; p.constB = 80u;
            p.colorMixPaintMode = mode; p.useColorMixSelfMixedColor = 1u; p.colorMixingQ15 = 14746u;
            StrokeCompositeTileInput in{};
            in.strokeKey = d0Job.key; in.subW = kW; in.subH = kH;
            in.hasBase = true;
            in.baseKey = {0xC7100000ULL + mode, 0, 0, kW, kH};
            in.baseHost.alphaData = whiteA.data(); in.baseHost.alphaPitch = int32_t(kW);
            in.baseHost.colorData = reinterpret_cast<uint8_t*>(whiteC.data()); in.baseHost.colorPitch = int32_t(kW * 4u);
            in.baseHost.colorStep = 4; in.baseHost.pagedBlock = in.baseKey.image; in.baseHost.gen = 1u;
            in.destAlphaData = dA.data(); in.destAlphaPitch = int32_t(kW);
            in.destColorData = reinterpret_cast<uint8_t*>(dC.data()); in.destColorPitch = int32_t(kW * 4u);
            in.destPagedBlock = in.baseKey.image + 0x100u;
            if (!dev.SubmitStrokeToLayerComposite(p, {in}, {}, false, nullptr)) {
                std::printf("[FAIL] Dab-0 Fallback StrokeComposite failed\n");
                return false;
            }
            dev.FlushAllDirtyAndEvict();
            uint8_t expR = 0, expG = 0, expB = 0;
            ColorMix::ComputeColorMixDab0Color8(180u, 120u, 80u, 255u, 255u, 255u, 255u,
                static_cast<ColorMix::PaintMode>(mode), 0.45f, expR, expG, expB);
            const uint32_t gotR = (dC[0] >> 16) & 255u, gotG = (dC[0] >> 8) & 255u, gotB = dC[0] & 255u;
            if ((cD0[0] & 0xC0000000u) != 0x80000000u ||
                AbsDiff(int(gotR), int(expR)) > 1 || AbsDiff(int(gotG), int(expG)) > 1 || AbsDiff(int(gotB), int(expB)) > 1) {
                std::printf("[FAIL] GPU Dab-0 Fallback mode=%u: cD0=%08X got=(%u,%u,%u) exp=(%u,%u,%u)\n",
                    mode, cD0[0], gotR, gotG, gotB, expR, expG, expB);
                return false;
            }
        }
    }

    std::printf("[PASS] GPU Solid-Brush ColorMix bristle-carry Bristle Engine (all 5 shaders + UpdateColorMixTipCS + Dab0 fallback + maxMode smooth blend)\n");
    return true;
}

bool TestWetM3ColorMix(VramDabDevice& dev) {
    constexpr uint32_t kW = 16, kH = 16, kN = kW * kH;
    // Solid 1x1 tip with alpha=255 so every pixel gets exact coverage = (255*4 * inkDensity) / 1020 = inkDensity
    std::vector<uint32_t> tip(1, 0x000000FFu);
    dev.BindTip(0xAA0001ULL, 1u, 1u, tip);
    std::vector<uint32_t> paper(1, 128u);
    dev.BindPaper(0xAA0002ULL, 1u, 1u, paper);

    const uint16_t brushR = 52000u, brushG = 14000u, brushB = 9000u;
    const uint32_t inkDensity = 16384u; // 50%
    const uint32_t paintAlpha = 65535u;
    int maxErr = 0;
    uint32_t diffCount = 0;

    for (uint32_t mode : {0u, 1u, 2u}) {
        std::vector<uint16_t> wetA(kN, 0u);
        std::vector<uint16_t> wetC(kN * 4u, 0u);
        uint32_t rng = 0x51A2BEEFu + mode * 17u;
        auto nextRng = [&]() noexcept -> uint32_t {
            rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
            return rng;
        };
        for (uint32_t i = 0; i < kN; ++i) {
            wetA[i] = (i % 6u == 0u) ? 0u : static_cast<uint16_t>((nextRng() & 0xFFFEu) | 1u);
            wetC[i * 4u + 0u] = static_cast<uint16_t>(nextRng() & 0xFFFFu); // B
            wetC[i * 4u + 1u] = static_cast<uint16_t>(nextRng() & 0xFFFFu); // G
            wetC[i * 4u + 2u] = static_cast<uint16_t>(nextRng() & 0xFFFFu); // R
            wetC[i * 4u + 3u] = 0x4321u;                                     // X
        }
        std::vector<uint16_t> origA = wetA;
        std::vector<uint16_t> origC = wetC;

        SingleTileWetM3 job{};
        job.key = {0xE0010000ULL + mode, 0ULL, 0, 0, kW, kH};
        job.host.alphaData = reinterpret_cast<uint8_t*>(wetA.data());
        job.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
        job.host.colorData = reinterpret_cast<uint8_t*>(wetC.data());
        job.host.colorPitch = int32_t(kW * 4u * sizeof(uint16_t));
        job.host.wetBlock = 0xE0020000ULL + mode;
        job.desc.clipX = 0; job.desc.clipY = 0;
        job.desc.width = kW; job.desc.height = kH;
        job.desc.tipW = 1; job.desc.tipH = 1;
        job.desc.clampX = 1; job.desc.clampY = 1;
        job.desc.inkDensity = inkDensity;
        job.desc.paintAlpha = paintAlpha;
        job.desc.brushR = brushR; job.desc.brushG = brushG; job.desc.brushB = brushB;
        job.desc.colorMixPaintMode = mode;

        dev.SubmitWetM3Tiles({job}, nullptr);
        dev.FlushAllDirtyAndEvict();

        const int tol = (mode == 0u) ? 0 : 2;
        for (uint32_t i = 0; i < kN; ++i) {
            const uint32_t dstA = origA[i];
            const uint32_t dstB = origC[i * 4u + 0u];
            const uint32_t dstG = origC[i * 4u + 1u];
            const uint32_t dstR = origC[i * 4u + 2u];
            const uint32_t cov = inkDensity;
            const uint32_t covPaint = cov * paintAlpha;
            const uint32_t expA = (covPaint + (32768u - cov) * dstA + 16384u) >> 15;
            uint16_t effR = brushR, effG = brushG, effB = brushB;
            if (mode != 0u && dstA != 0u) {
                ColorMix::ModulateColorMixColor16(
                    brushR, brushG, brushB,
                    static_cast<uint16_t>(dstR), static_cast<uint16_t>(dstG), static_cast<uint16_t>(dstB),
                    static_cast<uint16_t>(dstA), static_cast<ColorMix::PaintMode>(mode),
                    effR, effG, effB);
            }
            uint32_t expR = effR, expG = effG, expB = effB;
            uint32_t normR = brushR, normG = brushG, normB = brushB;
            if (dstA != 0u) {
                const uint32_t denom = (covPaint >> 15) + dstA;
                const uint32_t wDst = (dstA << 15) / denom;
                const uint32_t wSrc = 32768u - wDst;
                expR = (dstR * wDst + effR * wSrc + 16384u) >> 15;
                expG = (dstG * wDst + effG * wSrc + 16384u) >> 15;
                expB = (dstB * wDst + effB * wSrc + 16384u) >> 15;
                normR = (dstR * wDst + brushR * wSrc + 16384u) >> 15;
                normG = (dstG * wDst + brushG * wSrc + 16384u) >> 15;
                normB = (dstB * wDst + brushB * wSrc + 16384u) >> 15;
            }
            const int eA = AbsDiff(wetA[i], int(expA));
            const int eB = AbsDiff(wetC[i * 4u + 0u], int(expB));
            const int eG = AbsDiff(wetC[i * 4u + 1u], int(expG));
            const int eR = AbsDiff(wetC[i * 4u + 2u], int(expR));
            const int em = (std::max)({eA, eB, eG, eR});
            if (em > maxErr) maxErr = em;
            if (em > tol) {
                std::printf("[FAIL] WetM3 mode=%u px=%u got=(%u,%u,%u,%u) exp=(%u,%u,%u,%u) err=%d\n",
                    mode, i, wetC[i*4+2], wetC[i*4+1], wetC[i*4+0], wetA[i], expR, expG, expB, expA, em);
                return false;
            }
            if (mode != 0u && (wetC[i*4+2] != normR || wetC[i*4+1] != normG || wetC[i*4+0] != normB)) {
                ++diffCount;
            }
        }
    }
    std::printf("[PASS] GPU WetM3 ColorMix parity: compiled+ran on D3D11, maxErr=%d/65535, diffPixels=%u\n", maxErr, diffCount);
    return diffCount > 50u;
}

bool TestWetM2ColorMix(VramDabDevice& dev) {
    constexpr uint32_t kW = 16, kH = 16, kN = kW * kH;
    std::vector<uint32_t> tip(1, 0x000000FFu);
    dev.BindTip(0xBB0001ULL, 1u, 1u, tip);
    std::vector<uint32_t> paper(1, 128u);
    dev.BindPaper(0xBB0002ULL, 1u, 1u, paper);

    const uint8_t mainR = 40u, mainG = 190u, mainB = 220u;
    const uint32_t inkDensity = 24576u; // 75%
    const uint32_t targetAlpha = 32768u;
    int maxErr = 0;
    uint32_t diffCount = 0;

    for (uint32_t mode : {0u, 1u, 2u}) {
        std::vector<uint16_t> stA(kN, 0u);
        std::vector<uint16_t> stC(kN * 4u, 0u);
        std::vector<uint8_t> uA(kN, 0u);
        std::vector<uint32_t> uC(kN, 0u);
        uint32_t rng = 0x778899AAu + mode * 31u;
        auto nextRng = [&]() noexcept -> uint32_t {
            rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
            return rng;
        };
        for (uint32_t i = 0; i < kN; ++i) {
            // Mix blank stroke + non-blank underlay (tests samplerEnabled==0 underlay read!)
            stA[i] = (i % 2u == 0u) ? 0u : static_cast<uint16_t>((nextRng() & 0x7FFFu) | 1u);
            stC[i * 4u + 0u] = static_cast<uint16_t>(nextRng() & 0xFFFFu);
            stC[i * 4u + 1u] = static_cast<uint16_t>(nextRng() & 0xFFFFu);
            stC[i * 4u + 2u] = static_cast<uint16_t>(nextRng() & 0xFFFFu);
            stC[i * 4u + 3u] = 0u;
            uA[i] = (i % 7u == 0u) ? 0u : static_cast<uint8_t>((nextRng() & 0xFFu) | 1u);
            uC[i] = (nextRng() & 0x00FFFFFFu);
        }
        std::vector<uint16_t> origStA = stA;
        std::vector<uint16_t> origStC = stC;

        SingleTileWetM2 job{};
        job.key = {0xF0010000ULL + mode, 0xF0020000ULL + mode, 0, 0, kW, kH};
        job.host.alphaData = reinterpret_cast<uint8_t*>(stA.data());
        job.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
        job.host.colorData = reinterpret_cast<uint8_t*>(stC.data());
        job.host.colorPitch = int32_t(kW * 4u * sizeof(uint16_t));
        job.host.wetBlock = 0xF0030000ULL + mode;
        job.host.alphaBlock = 0xF0040000ULL + mode;
        job.hasUnderlay = true;
        job.underlayKey = {0xF0050000ULL + mode, 0, 0, kW, kH};
        job.underlayHost.alphaData = uA.data();
        job.underlayHost.alphaPitch = int32_t(kW);
        job.underlayHost.colorData = reinterpret_cast<uint8_t*>(uC.data());
        job.underlayHost.colorPitch = int32_t(kW * sizeof(uint32_t));
        job.underlayHost.colorStep = 4;
        job.underlayHost.pagedBlock = 0xF0060000ULL + mode;

        job.desc.clipX = 0; job.desc.clipY = 0;
        job.desc.width = kW; job.desc.height = kH;
        job.desc.tipW = 1; job.desc.tipH = 1;
        job.desc.clampX = 1; job.desc.clampY = 1;
        job.desc.inkDensity = inkDensity;
        job.desc.targetAlpha = targetAlpha;
        job.desc.tipMode = 1u; // pure alpha
        job.desc.mainR8 = mainR; job.desc.mainG8 = mainG; job.desc.mainB8 = mainB;
        job.desc.usePrecomputedPureColor = 1u;
        job.desc.prePureR16 = mainR * 257u;
        job.desc.prePureG16 = mainG * 257u;
        job.desc.prePureB16 = mainB * 257u;
        job.desc.paintAmt = 32768u;
        job.desc.samplerEnabled = 0u; // explicitly test underlay read when samplerEnabled == 0!
        job.desc.colorMixPaintMode = mode;

        dev.SubmitWetM2Tiles({job}, nullptr);
        dev.FlushAllDirtyAndEvict();

        const int tol = (mode == 0u) ? 0 : 2;
        for (uint32_t i = 0; i < kN; ++i) {
            const uint32_t sA = origStA[i];
            const uint32_t sB = origStC[i * 4u + 0u];
            const uint32_t sG = origStC[i * 4u + 1u];
            const uint32_t sR = origStC[i * 4u + 2u];
            const uint32_t ub = uC[i] & 0xFFu;
            const uint32_t ug = (uC[i] >> 8) & 0xFFu;
            const uint32_t ur = (uC[i] >> 16) & 0xFFu;
            const uint32_t ua = uA[i];

            uint16_t srcR = static_cast<uint16_t>(mainR * 257u);
            uint16_t srcG = static_cast<uint16_t>(mainG * 257u);
            uint16_t srcB = static_cast<uint16_t>(mainB * 257u);
            if (mode != 0u) {
                uint32_t cA16 = 0u, cR16 = 0u, cG16 = 0u, cB16 = 0u;
                if (sA == 0u) {
                    cA16 = ua * 257u;
                    cR16 = ur * 257u; cG16 = ug * 257u; cB16 = ub * 257u;
                } else if (sA >= 32768u || ua == 0u) {
                    cA16 = (sA * 65535u) >> 15;
                    cR16 = sR; cG16 = sG; cB16 = sB;
                } else {
                    const uint32_t wS = (sA * 65535u) >> 15;
                    const uint32_t wU = ((0x808000u - sA * 257u) * ua) >> 15;
                    const uint32_t totW = wS + wU;
                    cA16 = (std::min)(65535u, totW);
                    if (totW > 0u) {
                        cR16 = (sR * wS + (ur * 257u) * wU) / totW;
                        cG16 = (sG * wS + (ug * 257u) * wU) / totW;
                        cB16 = (sB * wS + (ub * 257u) * wU) / totW;
                    }
                }
                if (cA16 != 0u) {
                    const uint16_t pR = srcR, pG = srcG, pB = srcB;
                    ColorMix::ModulateColorMixColor16(
                        pR, pG, pB,
                        static_cast<uint16_t>(cR16), static_cast<uint16_t>(cG16), static_cast<uint16_t>(cB16),
                        static_cast<uint16_t>(cA16), static_cast<ColorMix::PaintMode>(mode),
                        srcR, srcG, srcB);
                }
            }
            const uint32_t scaled = (std::min)(targetAlpha * inkDensity, 0x40000000u);
            const uint32_t alpha = scaled >> 15;
            uint32_t expA = alpha, expR = srcR, expG = srcG, expB = srcB;
            uint32_t normR = mainR * 257u, normG = mainG * 257u, normB = mainB * 257u;
            if (sA != 0u && alpha != 32768u) {
                uint32_t newA = sA;
                if (newA < targetAlpha) newA += ((targetAlpha - newA) * inkDensity) >> 15;
                expA = newA;
                if (newA != alpha) {
                    const uint32_t wSrc = scaled / newA;
                    const uint32_t wDst = 32768u - wSrc;
                    expR = (sR * wDst + srcR * wSrc + 16384u) >> 15;
                    expG = (sG * wDst + srcG * wSrc + 16384u) >> 15;
                    expB = (sB * wDst + srcB * wSrc + 16384u) >> 15;
                    normR = (sR * wDst + (mainR * 257u) * wSrc + 16384u) >> 15;
                    normG = (sG * wDst + (mainG * 257u) * wSrc + 16384u) >> 15;
                    normB = (sB * wDst + (mainB * 257u) * wSrc + 16384u) >> 15;
                }
            }
            const int eA = AbsDiff(stA[i], int(expA));
            const int eB = AbsDiff(stC[i * 4u + 0u], int(expB));
            const int eG = AbsDiff(stC[i * 4u + 1u], int(expG));
            const int eR = AbsDiff(stC[i * 4u + 2u], int(expR));
            const int em = (std::max)({eA, eB, eG, eR});
            if (em > maxErr) maxErr = em;
            if (em > tol) {
                std::printf("[FAIL] WetM2 mode=%u px=%u got=(%u,%u,%u,%u) exp=(%u,%u,%u,%u) err=%d\n",
                    mode, i, stC[i*4+2], stC[i*4+1], stC[i*4+0], stA[i], expR, expG, expB, expA, em);
                return false;
            }
            if (mode != 0u && (stC[i*4+2] != normR || stC[i*4+1] != normG || stC[i*4+0] != normB)) {
                ++diffCount;
            }
        }
    }
    std::printf("[PASS] GPU WetM2 ColorMix parity (incl. samplerEnabled=0 underlay): compiled+ran on D3D11, maxErr=%d/65535, diffPixels=%u\n",
        maxErr, diffCount);
    if (diffCount <= 50u) return false;

    // P0 GPU WarmYellow (255, 220, 0) [51.8 deg] 40-dab stability test + maxMode un-stall + NormTrans on WetM2 & WetM3!
    auto hueDeg = [](float r, float g, float b) -> float {
        const float mx = (std::max)(r, (std::max)(g, b));
        const float mn = (std::min)(r, (std::min)(g, b));
        const float d = mx - mn;
        if (d <= 1e-6f) return 0.0f;
        float h = (mx == r) ? std::fmod((g - b) / d + 6.0f, 6.0f)
                : ((mx == g) ? ((b - r) / d + 2.0f) : ((r - g) / d + 4.0f));
        return h * 60.0f;
    };

    // A. WetM2 40-dab WarmYellow with paintAmt=40% + usePrecomputedPureColor=1 (verifies shader ignores pre-mixed shortcut!)
    {
        std::vector<uint16_t> stA(kN, 32768u);
        std::vector<uint16_t> stC(kN * 4u, 0u);
        std::vector<uint8_t> uA(kN, 255u);
        std::vector<uint32_t> uC(kN, (0u) | (220u << 8) | (255u << 16));
        for (uint32_t i = 0; i < kN; ++i) {
            stC[i * 4 + 0] = 0u;
            stC[i * 4 + 1] = 220u * 257u;
            stC[i * 4 + 2] = 255u * 257u;
            if (i == 0) { uA[i] = 0u; stA[i] = 0u; } // pixel 0 tests NormTrans blank underlay!
        }
        ColorMix::ColorMixBrushCarryState carry{};
        uint16_t liveSampR = 255u * 257u, liveSampG = 220u * 257u, liveSampB = 0u;
        for (int dab = 0; dab < 40; ++dab) {
            SingleTileWetM2 job{};
            job.key = {0xF9010000ULL, 0xF9020000ULL, 0, 0, kW, kH};
            job.host.alphaData = reinterpret_cast<uint8_t*>(stA.data());
            job.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
            job.host.colorData = reinterpret_cast<uint8_t*>(stC.data());
            job.host.colorPitch = int32_t(kW * 4u * sizeof(uint16_t));
            job.host.wetBlock = 0xF9030000ULL;
            job.host.alphaBlock = 0xF9040000ULL;
            job.hasUnderlay = true;
            job.underlayKey = {0xF9050000ULL, 0, 0, kW, kH};
            job.underlayHost.alphaData = uA.data(); job.underlayHost.alphaPitch = int32_t(kW);
            job.underlayHost.colorData = reinterpret_cast<uint8_t*>(uC.data());
            job.underlayHost.colorPitch = int32_t(kW * sizeof(uint32_t));
            job.underlayHost.colorStep = 4; job.underlayHost.pagedBlock = 0xF9060000ULL;
            job.desc.width = kW; job.desc.height = kH; job.desc.tipW = 1; job.desc.tipH = 1;
            job.desc.inkDensity = 16384u; job.desc.targetAlpha = 32768u; job.desc.maxMode = 1u;
            job.desc.tipMode = 1u;
            job.desc.mainR8 = 255u; job.desc.mainG8 = 220u; job.desc.mainB8 = 0u;
            job.desc.usePrecomputedPureColor = 1u;
            job.desc.prePureR16 = 65535u; job.desc.prePureG16 = 1000u; job.desc.prePureB16 = 0u; // poisoned red shortcut!
            job.desc.paintAmt = 13107u; // 40%
            job.desc.sampA = 65535u; job.desc.sampW = 19661u;
            job.desc.sampR16 = liveSampR; job.desc.sampG16 = liveSampG; job.desc.sampB16 = liveSampB;
            job.desc.samplerEnabled = 1u;
            job.desc.colorMixPaintMode = 1u; // Vivid
            job.desc.colorMixExtraFlags = 1u | 2u; // normTrans | selfMixUnstall
            if (carry.valid) {
                job.desc.colorMixCarryRG = uint32_t(carry.carryR16) | (uint32_t(carry.carryG16) << 16);
                job.desc.colorMixCarryBW = uint32_t(carry.carryB16) | (11469u << 16);
            }
            SamplerAccumDelta delta{};
            dev.SubmitWetM2Tiles({job}, &delta);
            if (delta.count > 0 && delta.sumA > 0) {
                liveSampR = static_cast<uint16_t>((std::min)(uint64_t(65535u), delta.sumR / delta.sumA));
                liveSampG = static_cast<uint16_t>((std::min)(uint64_t(65535u), delta.sumG / delta.sumA));
                liveSampB = static_cast<uint16_t>((std::min)(uint64_t(65535u), delta.sumB / delta.sumA));
                carry.AdvanceDab(255u * 257u, 220u * 257u, 0u, liveSampR, liveSampG, liveSampB,
                                 static_cast<uint16_t>((std::min)(uint64_t(65535u), delta.sumA / delta.count)),
                                 ColorMix::PaintMode::Vivid, 14746u);
            }
        }
        dev.FlushAllDirtyAndEvict();
        const float h = hueDeg(stC[4 + 2] / 65535.0f, stC[4 + 1] / 65535.0f, stC[4 + 0] / 65535.0f);
        // Pixel 1 (u8A=255, maxMode=1): alpha capped at 32768, color evolved gently, hue > 40 deg (no yellow->red collapse!)
        if (stA[1] != 32768u || stC[4 + 1] >= 220u * 257u || h < 40.0f) {
            std::printf("[FAIL] GPU WetM2 WarmYellow/maxMode check failed: stA=%u RGB=(%u,%u,%u) hue=%.1fdeg\n",
                stA[1], stC[4 + 2] / 257, stC[4 + 1] / 257, stC[4 + 0] / 257, h);
            return false;
        }
        std::printf("[PASS] GPU WetM2 40-dab WarmYellow+maxMode+Carry+NormTrans: RGB=(%u,%u,%u) hue=%.1fdeg (>40deg, zero red collapse!)\n",
            stC[4 + 2] / 257, stC[4 + 1] / 257, stC[4 + 0] / 257, h);
    }

    // A2. WetM2 (0x0438=2 叠色) exact bristle-carry precomputed Brush-curve self-mix on Blank layer (Vivid vs Deep):
    //     Verifies blank layer reaches full alpha (32768) and produces strong, unmistakable Vivid/Deep shifts
    //     with perceptualMode bypassed (= 0) and isWatercolorTool = false!
    {
        uint32_t outRgb8[3][3] = {};
        for (uint32_t m : {0u, 1u, 2u}) {
            std::vector<uint16_t> stA(kN, 0u);
            std::vector<uint16_t> stC(kN * 4u, 0u);
            std::vector<uint8_t> uA(kN, 0u);
            std::vector<uint32_t> uC(kN, 0u);
            ColorMix::ColorMixBristleCarryState exact{};
            ColorMix::ColorMixTipStepConfig cfg{};
            cfg.softOpaqueCap = false; // WetM2 0x0438=2 primary ColorMix Brush curve!
            cfg.useColorMixBatchPers = true;
            for (int dab = 0; dab < 12; ++dab) {
                SingleTileWetM2 job{};
                job.key = {0xF9210000ULL + m, 0xF9220000ULL + m, 0, 0, kW, kH};
                job.host.alphaData = reinterpret_cast<uint8_t*>(stA.data());
                job.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
                job.host.colorData = reinterpret_cast<uint8_t*>(stC.data());
                job.host.colorPitch = int32_t(kW * 4u * sizeof(uint16_t));
                job.host.wetBlock = 0xF9230000ULL + m;
                job.host.alphaBlock = 0xF9240000ULL + m;
                job.hasUnderlay = true;
                job.underlayKey = {0xF9250000ULL + m, 0, 0, kW, kH};
                job.underlayHost.alphaData = uA.data(); job.underlayHost.alphaPitch = int32_t(kW);
                job.underlayHost.colorData = reinterpret_cast<uint8_t*>(uC.data());
                job.underlayHost.colorPitch = int32_t(kW * sizeof(uint32_t));
                job.underlayHost.colorStep = 4; job.underlayHost.pagedBlock = 0xF9260000ULL + m;
                job.desc.width = kW; job.desc.height = kH; job.desc.tipW = 1; job.desc.tipH = 1;
                job.desc.inkDensity = 32768u; job.desc.targetAlpha = 32768u;
                job.desc.tipMode = 1u;
                job.desc.mainR8 = 200u; job.desc.mainG8 = 100u; job.desc.mainB8 = 50u;
                job.desc.paintAmt = 22938u; // 70% MixColor -> Blending = 30%
                job.desc.perceptualMode = 0u; // Bypassed for ColorMix Vivid/Deep!
                job.desc.samplerEnabled = 1u;
                job.desc.colorMixPaintMode = m;
                if (m != 0u && exact.valid) {
                    job.desc.colorMixCarryRG = uint32_t(exact.paintR16) | (uint32_t(exact.paintG16) << 16);
                    job.desc.colorMixCarryBW = uint32_t(exact.paintB16);
                    job.desc.colorMixPad = uint32_t(exact.paintAlpha15);
                    job.desc.colorMixExtraFlags = 2u | 4u; // selfMix + precomputed exact bristle-carry
                }
                SamplerAccumDelta delta{};
                dev.SubmitWetM2Tiles({job}, &delta);
                if (m != 0u) {
                    exact.AdvanceFromSamplerDelta16(
                        200u * 257u, 100u * 257u, 50u * 257u,
                        delta.sumA, delta.sumR, delta.sumG, delta.sumB, delta.count,
                        static_cast<ColorMix::PaintMode>(m), 0.30f, 0.0f, 0.24f, 1.0f, cfg);
                }
            }
            dev.FlushAllDirtyAndEvict();
            if (stA[0] != 32768u) {
                std::printf("[FAIL] WetM2 blank self-mix mode=%u did not reach full alpha: stA=%u\n", m, stA[0]);
                return false;
            }
            outRgb8[m][0] = (stC[2] + 128u) / 257u;
            outRgb8[m][1] = (stC[1] + 128u) / 257u;
            outRgb8[m][2] = (stC[0] + 128u) / 257u;
        }
        // Native stays (200,100,50); in 12 dabs from blank, Vivid keeps R=200 & saturates G/B strongly (<=80, <=38);
        // Deep darkens R (<=185, >=15 below Vivid R) & saturates G/B (<=76)!
        if (outRgb8[0][0] != 200u || outRgb8[0][1] != 100u || outRgb8[0][2] != 50u ||
            outRgb8[1][0] != 200u || outRgb8[1][1] > 80u || outRgb8[1][2] > 38u ||
            outRgb8[2][0] > 185u || outRgb8[2][1] > 76u || outRgb8[2][0] + 15u > outRgb8[1][0]) {
            std::printf("[FAIL] WetM2 0x0438=2 blank Vivid/Deep curve weak: Native=(%u,%u,%u) Vivid=(%u,%u,%u) Deep=(%u,%u,%u)\n",
                outRgb8[0][0], outRgb8[0][1], outRgb8[0][2],
                outRgb8[1][0], outRgb8[1][1], outRgb8[1][2],
                outRgb8[2][0], outRgb8[2][1], outRgb8[2][2]);
            return false;
        }
        std::printf("[PASS] GPU WetM2 (0x0438=2 叠色) blank 12-dab Brush curve: Native=(%u,%u,%u) Vivid=(%u,%u,%u) Deep=(%u,%u,%u)\n",
            outRgb8[0][0], outRgb8[0][1], outRgb8[0][2],
            outRgb8[1][0], outRgb8[1][1], outRgb8[1][2],
            outRgb8[2][0], outRgb8[2][1], outRgb8[2][2]);
    }

    // B. WetM3 40-dab WarmYellow with Color Stretch (brushRGB stretched toward canvas) + pure fg + Carry!
    {
        std::vector<uint16_t> wetA(kN, 65535u);
        std::vector<uint16_t> wetC(kN * 4u, 0u);
        for (uint32_t i = 0; i < kN; ++i) {
            wetC[i * 4 + 0] = 0u;
            wetC[i * 4 + 1] = 220u * 257u;
            wetC[i * 4 + 2] = 255u * 257u;
        }
        ColorMix::ColorMixBrushCarryState carry{};
        uint16_t liveSampR = 255u * 257u, liveSampG = 220u * 257u, liveSampB = 0u;
        for (int dab = 0; dab < 40; ++dab) {
            SingleTileWetM3 job{};
            job.key = {0xFA010000ULL, 0ULL, 0, 0, kW, kH};
            job.host.alphaData = reinterpret_cast<uint8_t*>(wetA.data());
            job.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
            job.host.colorData = reinterpret_cast<uint8_t*>(wetC.data());
            job.host.colorPitch = int32_t(kW * 4u * sizeof(uint16_t));
            job.host.wetBlock = 0xFA020000ULL;
            job.desc.width = kW; job.desc.height = kH; job.desc.tipW = 1; job.desc.tipH = 1;
            job.desc.inkDensity = 16384u;
            job.desc.paintAlpha = 26214u; // 40%
            // Simulate live CSP Color Stretch: brushRGB pulled 60% toward live canvas
            job.desc.brushR = (255u * 257u * 40u + uint32_t(liveSampR) * 60u) / 100u;
            job.desc.brushG = (220u * 257u * 40u + uint32_t(liveSampG) * 60u) / 100u;
            job.desc.brushB = (0u * 40u + uint32_t(liveSampB) * 60u) / 100u;
            job.desc.samplerEnabled = 1u;
            job.desc.colorMixPaintMode = 2u; // Deep
            job.desc.colorMixFgColorBgr = (0u) | (220u << 8) | (255u << 16);
            job.desc.colorMixExtraFlags = 2u; // hasFg
            if (carry.valid) {
                job.desc.colorMixCarryRG = uint32_t(carry.carryR16) | (uint32_t(carry.carryG16) << 16);
                job.desc.colorMixCarryBW = uint32_t(carry.carryB16) | (11469u << 16);
            }
            SamplerAccumDelta delta{};
            dev.SubmitWetM3Tiles({job}, &delta);
            if (delta.count > 0 && delta.sumA > 0) {
                liveSampR = static_cast<uint16_t>((std::min)(uint64_t(65535u), delta.sumR / delta.sumA));
                liveSampG = static_cast<uint16_t>((std::min)(uint64_t(65535u), delta.sumG / delta.sumA));
                liveSampB = static_cast<uint16_t>((std::min)(uint64_t(65535u), delta.sumB / delta.sumA));
                carry.AdvanceDab(255u * 257u, 220u * 257u, 0u, liveSampR, liveSampG, liveSampB,
                                 static_cast<uint16_t>((std::min)(uint64_t(65535u), delta.sumA / delta.count)),
                                 ColorMix::PaintMode::Deep, 14746u);
            }
        }
        dev.FlushAllDirtyAndEvict();
        const float h = hueDeg(wetC[2] / 65535.0f, wetC[1] / 65535.0f, wetC[0] / 65535.0f);
        if (h < 40.0f) {
            std::printf("[FAIL] GPU WetM3 WarmYellow hue collapsed: RGB=(%u,%u,%u) hue=%.1fdeg\n",
                wetC[2] / 257, wetC[1] / 257, wetC[0] / 257, h);
            return false;
        }
        std::printf("[PASS] GPU WetM3 40-dab WarmYellow+ColorStretch+Carry: RGB=(%u,%u,%u) hue=%.1fdeg (>40deg, zero red collapse!)\n",
            wetC[2] / 257, wetC[1] / 257, wetC[0] / 257, h);
    }

    // C. WetM2 maxMode=1 Red on White 15-dab self-mix check: MUST build vivid red (NOT wash out lighter!)
    {
        std::vector<uint16_t> stA(kN, 0u);
        std::vector<uint16_t> stC(kN * 4u, 0u);
        std::vector<uint8_t> uA(kN, 255u);
        std::vector<uint32_t> uC(kN, 0x00FFFFFFu);
        uint16_t liveSampR = 65535u, liveSampG = 65535u, liveSampB = 65535u;
        for (int dab = 0; dab < 15; ++dab) {
            SingleTileWetM2 job{};
            job.key = {0xFB010000ULL, 0xFB020000ULL, 0, 0, kW, kH};
            job.host.alphaData = reinterpret_cast<uint8_t*>(stA.data());
            job.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
            job.host.colorData = reinterpret_cast<uint8_t*>(stC.data());
            job.host.colorPitch = int32_t(kW * 4u * sizeof(uint16_t));
            job.host.wetBlock = 0xFB030000ULL; job.host.alphaBlock = 0xFB040000ULL;
            job.hasUnderlay = true;
            job.underlayKey = {0xFB050000ULL, 0, 0, kW, kH};
            job.underlayHost.alphaData = uA.data(); job.underlayHost.alphaPitch = int32_t(kW);
            job.underlayHost.colorData = reinterpret_cast<uint8_t*>(uC.data()); job.underlayHost.colorPitch = int32_t(kW * 4u);
            job.underlayHost.colorStep = 4; job.underlayHost.pagedBlock = 0xFB060000ULL;
            job.desc.width = kW; job.desc.height = kH; job.desc.tipW = 1; job.desc.tipH = 1;
            job.desc.inkDensity = 9830u; // 30%
            job.desc.targetAlpha = 32768u;
            job.desc.maxMode = 1u; // "比较浓度" — previously froze stA at 30% and washed out!
            job.desc.tipMode = 1u;
            job.desc.mainR8 = 255u; job.desc.mainG8 = 0u; job.desc.mainB8 = 0u;
            job.desc.paintAmt = 16384u; // 50%
            job.desc.sampA = 65535u; job.desc.sampW = 16384u;
            job.desc.sampR16 = liveSampR; job.desc.sampG16 = liveSampG; job.desc.sampB16 = liveSampB;
            job.desc.samplerEnabled = 1u;
            job.desc.colorMixPaintMode = 1u; // Vivid
            job.desc.colorMixExtraFlags = 2u; // selfMixUnstall
            SamplerAccumDelta delta{};
            dev.SubmitWetM2Tiles({job}, &delta);
            if (delta.count > 0 && delta.sumA > 0) {
                liveSampR = static_cast<uint16_t>((std::min)(uint64_t(65535u), delta.sumR / delta.sumA));
                liveSampG = static_cast<uint16_t>((std::min)(uint64_t(65535u), delta.sumG / delta.sumA));
                liveSampB = static_cast<uint16_t>((std::min)(uint64_t(65535u), delta.sumB / delta.sumA));
            }
        }
        dev.FlushAllDirtyAndEvict();
        const uint32_t outG = stC[1] / 257u;
        // At 30% maxMode alpha cap (9830) over White with 50% paintAmt, Dab 0 lands at G=223 and
        // un-stalled color blending evolves cleanly to the exact 30%-opacity fixed point G=211!
        if (stA[0] != 9830u || outG >= 218u) {
            std::printf("[FAIL] GPU WetM2 maxMode=1 Red-on-White check failed: stA=%u (exp=9830) RGB=(%u,%u,%u)\n",
                stA[0], stC[2] / 257u, outG, stC[0] / 257u);
            return false;
        }
        std::printf("[PASS] GPU WetM2 maxMode=1 Red-on-White 15-dab alpha-cap+un-stalled: stA=%u RGB=(%u,%u,%u)\n",
            stA[0], stC[2] / 257u, outG, stC[0] / 257u);
    }

    // D. Exact bristle-carry Bristle Engine (colorMixExtraFlags |= 4u) on GPU WetM3 & WetM2:
    //    6-Pass Continuous Hatching [16..96] + 3D Post-Overlap Exit [96..160] on Blank (Vivid & Deep)!
    {
        constexpr uint32_t kHW = 192u, kHH = 32u, kHN = kHW * kHH;
        constexpr int32_t kD = 16;
        uint32_t m3OvG[2] = {}, m2OvG[2] = {};
        for (uint32_t mode : {1u, 2u}) {
            // D1. WetM3 continuous 6-pass hatching + 3D post-overlap color carry
            std::vector<uint16_t> wetA(kHN, 0u);
            std::vector<uint16_t> wetC(kHN * 4u, 0u);
            SingleTileWetM3 job{};
            job.key = {0xFC010000ULL + mode * 4u, 0ULL, 0, 0, kHW, kHH};
            job.host.alphaData = reinterpret_cast<uint8_t*>(wetA.data());
            job.host.alphaPitch = int32_t(kHW * sizeof(uint16_t));
            job.host.colorData = reinterpret_cast<uint8_t*>(wetC.data());
            job.host.colorPitch = int32_t(kHW * 4u * sizeof(uint16_t));
            job.host.wetBlock = 0xFC020000ULL + mode * 4u;
            job.desc.tipW = 1; job.desc.tipH = 1;
            job.desc.inkDensity = 16384u; // 50%
            job.desc.paintAlpha = 65535u;
            job.desc.samplerEnabled = 1u;
            job.desc.colorMixPaintMode = mode;
            job.desc.colorMixFgColorBgr = 80u | (120u << 8) | (180u << 16);
            job.desc.colorMixExtraFlags = 2u | 4u; // hasFg | colorMixPrecomputed

            ColorMix::ColorMixBristleCarryState m3Tip{};
            uint16_t curR = 180u * 257u, curG = 120u * 257u, curB = 80u * 257u;
            auto stampM3 = [&](int32_t cx) {
                job.desc.clipX = cx - kD / 2; job.desc.clipY = 16 - kD / 2;
                job.desc.width = uint32_t(kD); job.desc.height = uint32_t(kD);
                job.desc.brushR = curR; job.desc.brushG = curG; job.desc.brushB = curB;
                SamplerAccumDelta delta{};
                dev.SubmitWetM3Tiles({job}, &delta);
                m3Tip.AdvanceFromSamplerDelta16(180u * 257u, 120u * 257u, 80u * 257u,
                    delta.sumA, delta.sumR, delta.sumG, delta.sumB, delta.count,
                    static_cast<ColorMix::PaintMode>(mode), 0.45f, 0.0f, 0.55f, 1.0f);
                curR = m3Tip.paintR16; curG = m3Tip.paintG16; curB = m3Tip.paintB16;
            };
            for (int32_t cx = 16; cx <= 96; cx += 2) stampM3(cx);
            for (int pass = 2; pass <= 6; ++pass) {
                if ((pass & 1) == 0) { for (int32_t cx = 96; cx >= 16; cx -= 2) stampM3(cx); }
                else                 { for (int32_t cx = 16; cx <= 96; cx += 2) stampM3(cx); }
            }
            for (int32_t cx = 98; cx <= 160; cx += 2) stampM3(cx);
            dev.FlushAllDirtyAndEvict();

            const uint32_t ovG     = (wetC[(16u * kHW + 56u) * 4u + 1u] + 128u) / 257u;
            const uint32_t exNearG = (wetC[(16u * kHW + 104u) * 4u + 1u] + 128u) / 257u;
            const uint32_t exFarG  = (wetC[(16u * kHW + 148u) * 4u + 1u] + 128u) / 257u;
            int maxGrad = 0;
            for (uint32_t x = 90u; x < 154u; ++x) {
                const int g0 = int((wetC[(16u * kHW + x) * 4u + 1u] + 128u) / 257u);
                const int g1 = int((wetC[(16u * kHW + x + 1u) * 4u + 1u] + 128u) / 257u);
                maxGrad = (std::max)(maxGrad, AbsDiff(g0, g1));
            }
            m3OvG[mode - 1u] = ovG;
            if (ovG >= 102u || exNearG >= 104u || exFarG >= 106u || maxGrad > 3) {
                std::printf("[FAIL] GPU WetM3 bristle-carry mode=%u: ovG=%u exNearG=%u exFarG=%u maxGrad=%d\n",
                    mode, ovG, exNearG, exFarG, maxGrad);
                return false;
            }
            std::printf("[PASS] GPU WetM3 bristle-carry mode=%u: 6passG=%u -> +0.5D=%u -> +3.25D=%u (maxGrad=%d LSB/px)\n",
                mode, ovG, exNearG, exFarG, maxGrad);

            // D2. WetM2 continuous 6-pass hatching + 3D post-overlap color carry
            std::vector<uint16_t> stA(kHN, 0u);
            std::vector<uint16_t> stC(kHN * 4u, 0u);
            std::vector<uint8_t> uA(kHN, 0u);
            std::vector<uint32_t> uC(kHN, 0u);
            SingleTileWetM2 m2{};
            m2.key = {0xFC110000ULL + mode * 4u, 0xFC120000ULL + mode * 4u, 0, 0, kHW, kHH};
            m2.host.alphaData = reinterpret_cast<uint8_t*>(stA.data());
            m2.host.alphaPitch = int32_t(kHW * sizeof(uint16_t));
            m2.host.colorData = reinterpret_cast<uint8_t*>(stC.data());
            m2.host.colorPitch = int32_t(kHW * 4u * sizeof(uint16_t));
            m2.host.wetBlock = 0xFC130000ULL + mode * 4u;
            m2.host.alphaBlock = 0xFC140000ULL + mode * 4u;
            m2.hasUnderlay = true;
            m2.underlayKey = {0xFC150000ULL + mode * 4u, 0, 0, kHW, kHH};
            m2.underlayHost.alphaData = uA.data(); m2.underlayHost.alphaPitch = int32_t(kHW);
            m2.underlayHost.colorData = reinterpret_cast<uint8_t*>(uC.data()); m2.underlayHost.colorPitch = int32_t(kHW * 4u);
            m2.underlayHost.colorStep = 4; m2.underlayHost.pagedBlock = 0xFC160000ULL + mode * 4u;
            m2.desc.tipW = 1; m2.desc.tipH = 1;
            m2.desc.inkDensity = 16384u; m2.desc.targetAlpha = 32768u;
            m2.desc.tipMode = 1u;
            m2.desc.mainR8 = 180u; m2.desc.mainG8 = 120u; m2.desc.mainB8 = 80u;
            m2.desc.paintAmt = 32768u;
            m2.desc.samplerEnabled = 1u;
            m2.desc.colorMixPaintMode = mode;
            m2.desc.colorMixExtraFlags = 2u | 4u; // unstall | colorMixPrecomputed

            ColorMix::ColorMixBristleCarryState m2Tip{};
            uint16_t m2R = 180u * 257u, m2G = 120u * 257u, m2B = 80u * 257u;
            auto stampM2 = [&](int32_t cx) {
                m2.desc.clipX = cx - kD / 2; m2.desc.clipY = 16 - kD / 2;
                m2.desc.width = uint32_t(kD); m2.desc.height = uint32_t(kD);
                m2.desc.colorMixCarryRG = uint32_t(m2R) | (uint32_t(m2G) << 16);
                m2.desc.colorMixCarryBW = uint32_t(m2B);
                m2.desc.colorMixPad = m2Tip.valid ? uint32_t(m2Tip.paintAlpha15) : 32768u;
                SamplerAccumDelta delta{};
                dev.SubmitWetM2Tiles({m2}, &delta);
                m2Tip.AdvanceFromSamplerDelta16(180u * 257u, 120u * 257u, 80u * 257u,
                    delta.sumA, delta.sumR, delta.sumG, delta.sumB, delta.count,
                    static_cast<ColorMix::PaintMode>(mode), 0.45f, 0.0f, 0.55f, 1.0f);
                m2R = m2Tip.paintR16; m2G = m2Tip.paintG16; m2B = m2Tip.paintB16;
            };
            for (int32_t cx = 16; cx <= 96; cx += 2) stampM2(cx);
            for (int pass = 2; pass <= 6; ++pass) {
                if ((pass & 1) == 0) { for (int32_t cx = 96; cx >= 16; cx -= 2) stampM2(cx); }
                else                 { for (int32_t cx = 16; cx <= 96; cx += 2) stampM2(cx); }
            }
            for (int32_t cx = 98; cx <= 160; cx += 2) stampM2(cx);
            dev.FlushAllDirtyAndEvict();

            const uint32_t m2OvG_   = (stC[(16u * kHW + 56u) * 4u + 1u] + 128u) / 257u;
            const uint32_t m2NearG  = (stC[(16u * kHW + 104u) * 4u + 1u] + 128u) / 257u;
            const uint32_t m2FarG   = (stC[(16u * kHW + 148u) * 4u + 1u] + 128u) / 257u;
            int m2Grad = 0;
            for (uint32_t x = 90u; x < 154u; ++x) {
                const int g0 = int((stC[(16u * kHW + x) * 4u + 1u] + 128u) / 257u);
                const int g1 = int((stC[(16u * kHW + x + 1u) * 4u + 1u] + 128u) / 257u);
                m2Grad = (std::max)(m2Grad, AbsDiff(g0, g1));
            }
            m2OvG[mode - 1u] = m2OvG_;
            if (m2OvG_ >= 102u || m2NearG >= 104u || m2FarG >= 106u || m2Grad > 3) {
                std::printf("[FAIL] GPU WetM2 bristle-carry mode=%u: ovG=%u exNearG=%u exFarG=%u maxGrad=%d\n",
                    mode, m2OvG_, m2NearG, m2FarG, m2Grad);
                return false;
            }
            std::printf("[PASS] GPU WetM2 bristle-carry mode=%u: 6passG=%u -> +0.5D=%u -> +3.25D=%u (maxGrad=%d LSB/px)\n",
                mode, m2OvG_, m2NearG, m2FarG, m2Grad);
        }
        if (m3OvG[0] <= m3OvG[1] || m2OvG[0] <= m2OvG[1]) {
            std::printf("[FAIL] GPU Wet bristle-carry Vivid must be brighter than Deep: M3=(%u,%u) M2=(%u,%u)\n",
                m3OvG[0], m3OvG[1], m2OvG[0], m2OvG[1]);
            return false;
        }
    }

    // E. WetM2 Longitudinal Color Cross-Fade (colorMixCarryBW[31:16] = colorMixColorFlow15):
    //    Verify on real D3D11 GPU:
    //      1) stA == 0 lands 100% exact Dab-0 color + full alpha (crisp outer contour!)
    //      2) stA == 32768 (hard round brush alpha==32768) blends smoothly by colorMixColorFlow15 (NO 100% coin snap!)
    //      3) Diluted stA == 16384 (effTargetAlpha==16384) ALSO blends smoothly by colorMixColorFlow15!
    //      4) Low-density coverage (6554 < 9283) is NOT slowed down (min(wSrc, effFlow15) == 6554)!
    {
        constexpr uint32_t kFW = 32, kFH = 32, kFN = kFW * kFH;
        std::vector<uint16_t> fA(kFN, 0u), fC(kFN * 4u, 0u);
        std::vector<uint8_t> fuA(kFN, 0u);
        std::vector<uint32_t> fuC(kFN, 0u);
        auto makeJob = [&](uint16_t r16, uint16_t g16, uint16_t b16, uint32_t flow15, uint32_t outA15, uint32_t inkDens) {
            SingleTileWetM2 j{};
            j.key = {0xFD110000ULL, 0xFD120000ULL, 0, 0, kFW, kFH};
            j.host.alphaData = reinterpret_cast<uint8_t*>(fA.data());
            j.host.alphaPitch = int32_t(kFW * sizeof(uint16_t));
            j.host.colorData = reinterpret_cast<uint8_t*>(fC.data());
            j.host.colorPitch = int32_t(kFW * 4u * sizeof(uint16_t));
            j.host.wetBlock = 0xFD130000ULL; j.host.alphaBlock = 0xFD140000ULL;
            j.hasUnderlay = true;
            j.underlayKey = {0xFD150000ULL, 0, 0, kFW, kFH};
            j.underlayHost.alphaData = fuA.data(); j.underlayHost.alphaPitch = int32_t(kFW);
            j.underlayHost.colorData = reinterpret_cast<uint8_t*>(fuC.data()); j.underlayHost.colorPitch = int32_t(kFW * 4u);
            j.underlayHost.colorStep = 4; j.underlayHost.pagedBlock = 0xFD160000ULL;
            j.desc.width = kFW; j.desc.height = kFH; j.desc.tipW = 1; j.desc.tipH = 1;
            j.desc.inkDensity = inkDens; j.desc.targetAlpha = 32768u; j.desc.tipMode = 1u;
            j.desc.mainR8 = 255u; j.desc.mainG8 = 0u; j.desc.mainB8 = 0u;
            j.desc.colorMixPaintMode = 1u;
            j.desc.colorMixExtraFlags = 2u | 4u;
            j.desc.colorMixCarryRG = uint32_t(r16) | (uint32_t(g16) << 16);
            j.desc.colorMixCarryBW = uint32_t(b16) | (flow15 << 16);
            j.desc.colorMixPad = outA15;
            return j;
        };
        const uint32_t flow10 = ColorMix::ComputeColorMixColorFlowQ15(0.10); // ~9283 (~28.3%)
        // Step 1: Dab 0 on blank (stA==0) with Red(65535,0,0) -> MUST land exact BGRA=(0,0,65535) & A=32768!
        dev.SubmitWetM2Tiles({makeJob(65535u, 0u, 0u, flow10, 32768u, 32768u)}, nullptr);
        dev.FlushAllDirtyAndEvict();
        if (fA[0] != 32768u || fC[2] != 65535u || fC[0] != 0u) {
            std::printf("[FAIL] GPU WetM2 ColorFlow Dab0 blank: A=%u BGR=(%u,%u,%u)\n", fA[0], fC[0], fC[1], fC[2]);
            return false;
        }
        // Step 2: Dab 1 on stA==32768 with Blue(0,0,65535), hard density=32768 -> MUST cross-fade (~28.3% Blue, A=32768)!
        dev.SubmitWetM2Tiles({makeJob(0u, 0u, 65535u, flow10, 32768u, 32768u)}, nullptr);
        dev.FlushAllDirtyAndEvict();
        const uint32_t expB = (65535u * flow10 + 16384u) >> 15;
        if (fA[0] != 32768u || AbsDiff(int(fC[0]), int(expB)) > 2) {
            std::printf("[FAIL] GPU WetM2 ColorFlow hard cross-fade: A=%u gotB=%u expB=%u\n", fA[0], fC[0], expB);
            return false;
        }
        // Step 3: Low-density dab (inkDensity=6554 < flow10=9283) with Green(0,65535,0) -> MUST use 6554, NOT slowed!
        dev.SubmitWetM2Tiles({makeJob(0u, 65535u, 0u, flow10, 32768u, 6554u)}, nullptr);
        dev.FlushAllDirtyAndEvict();
        const uint32_t expG = (65535u * 6554u + 16384u) >> 15;
        if (fA[0] != 32768u || AbsDiff(int(fC[1]), int(expG)) > 2) {
            std::printf("[FAIL] GPU WetM2 ColorFlow low-density pass-through: gotG=%u expG=%u\n", fC[1], expG);
            return false;
        }
        // Step 4: Diluted stroke (outA15=16384, stA==16384) -> MUST cross-fade cleanly without snapping!
        std::fill(fA.begin(), fA.end(), 16384u);
        for (uint32_t i = 0; i < kFN; ++i) { fC[i*4+0] = 0u; fC[i*4+1] = 0u; fC[i*4+2] = 65535u; fC[i*4+3] = 0u; }
        dev.SubmitWetM2Tiles({makeJob(0u, 0u, 65535u, flow10, 16384u, 32768u)}, nullptr);
        dev.FlushAllDirtyAndEvict();
        if (fA[0] != 16384u || AbsDiff(int(fC[0]), int(expB)) > 2) {
            std::printf("[FAIL] GPU WetM2 ColorFlow diluted cross-fade: A=%u gotB=%u expB=%u\n", fA[0], fC[0], expB);
            return false;
        }
        std::printf("[PASS] GPU WetM2 Longitudinal Color Cross-Fade (colorMixColorFlow15=%u): Dab0=exact, hardFade=%u/65535, lowDens=%u/65535, diluted=%u/65535\n",
            flow10, fC[0], expG, expB);
    }
    return true;
}

bool TestWetM1ColorMix(VramDabDevice& dev) {
    constexpr uint32_t kW = 16, kH = 16, kN = kW * kH;
    std::vector<uint32_t> tip(1, 0x000000FFu);
    dev.BindTip(0xDD0001ULL, 1u, 1u, tip);
    std::vector<uint32_t> paper(1, 128u);
    dev.BindPaper(0xDD0002ULL, 1u, 1u, paper);

    std::vector<uint64_t> blurPx(kN, 0ULL);
    // White opaque blur buffer: B=65535, G=65535, R=65535, A=65535 packed as 4x uint16
    for (uint32_t i = 0; i < kN; ++i) blurPx[i] = 0xFFFFFFFFFFFFFFFFULL;

    auto runMode = [&](uint32_t mode, uint32_t extraFlags, uint16_t bR, uint16_t bG, uint16_t bB, uint32_t& outG16) -> bool {
        std::vector<uint16_t> wetA(kN, 65535u);
        std::vector<uint16_t> wetC(kN * 4u, 65535u); // White canvas
        SingleTileWetM1 job{};
        job.key = {0xFD010000ULL + mode + extraFlags * 16u, 0ULL, 0, 0, kW, kH};
        job.host.alphaData = reinterpret_cast<uint8_t*>(wetA.data());
        job.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
        job.host.colorData = reinterpret_cast<uint8_t*>(wetC.data());
        job.host.colorPitch = int32_t(kW * 4u * sizeof(uint16_t));
        job.host.wetBlock = 0xFD020000ULL + mode + extraFlags * 16u;
        job.desc.width = kW; job.desc.height = kH; job.desc.tipW = 1; job.desc.tipH = 1;
        job.desc.inkDensity = 32768u;
        job.desc.paintAlpha = 65535u;
        job.desc.paintAmt = 32768u;
        job.desc.alphaAmt = 32768u;
        job.desc.brushR = bR; job.desc.brushG = bG; job.desc.brushB = bB;
        job.desc.blurOriginX = 0; job.desc.blurOriginY = 0; job.desc.blurDim = int32_t(kW);
        job.desc.blurSubX = 0; job.desc.blurSubY = 0; job.desc.blurSubW = kW; job.desc.blurSubH = kH;
        job.desc.colorMixPaintMode = mode;
        job.desc.colorMixFgColorBgr = 255u << 16;
        job.desc.colorMixExtraFlags = extraFlags;
        dev.SubmitWetM1Tiles({job}, blurPx, false);
        dev.FlushAllDirtyAndEvict();
        outG16 = wetC[1];
        return true;
    };
    uint32_t gNorm = 0, gVivid = 0, gDeep = 0, gPre = 0;
    runMode(0u, 2u, 65535u, 0u, 0u, gNorm);
    runMode(1u, 2u, 65535u, 0u, 0u, gVivid);
    runMode(2u, 2u, 65535u, 0u, 0u, gDeep);
    // Precomputed bristle-carry bristle color (bit 2 = 4u): uses brushRGB verbatim without double modulation!
    runMode(1u, 2u | 4u, 65535u, 32768u, 32768u, gPre);
    if (gVivid <= gNorm + 10000u || gDeep <= gNorm + 10000u || AbsDiff(int(gPre), 49152) > 4) {
        std::printf("[FAIL] GPU WetM1 ColorMix check failed: gNorm=%u gVivid=%u gDeep=%u gPre=%u\n", gNorm, gVivid, gDeep, gPre);
        return false;
    }
    std::printf("[PASS] GPU WetM1 ColorMix compiled+ran on D3D11: gNorm=%u gVivid=%u gDeep=%u gPre=%u\n", gNorm, gVivid, gDeep, gPre);
    return true;
}

bool TestGpuTipMaskAndBristleCarryParity(VramDabDevice& dev) {
    constexpr uint32_t kW = 32u, kH = 32u, kN = kW * kH;
    std::vector<uint32_t> paper1(1, 128u);
    dev.BindPaper(0xEE0002ULL, 1u, 1u, paper1);

    // 1. Exact 1-bit Tip Pattern Mask (t3 gTipTex): left-half opaque tip over split Red/Blue canvas!
    //    Left 16 cols of canvas = Red (255,0,0), Right 16 cols = Blue (0,0,255).
    //    Left 16 cols of tip = opaque (0xFF), Right 16 cols = transparent (0x00).
    //    Tip-masked sampler MUST see 100% Red (B == 0), NEVER mixed Purple!
    {
        std::vector<uint32_t> halfTip(kN, 0u);
        for (uint32_t y = 0; y < kH; ++y) {
            for (uint32_t x = 0; x < kW / 2u; ++x) {
                halfTip[y * kW + x] = 0x000000FFu;
            }
        }
        dev.BindTip(0xEE0010ULL, kW, kH, halfTip);

        std::vector<uint8_t> bA(kN, 255u);
        std::vector<uint32_t> bC(kN, 0u);
        for (uint32_t y = 0; y < kH; ++y) {
            for (uint32_t x = 0; x < kW; ++x) {
                bC[y * kW + x] = (x < kW / 2u) ? (255u << 16) : 255u; // Left=Red, Right=Blue
            }
        }
        const uintptr_t baseImg = 0xEE100001ULL;
        dev.ResetColorMixTipState(true);
        dev.SetActiveStrokeBaseImg(baseImg);
        ColorMixPrefetchBaseTile pf{};
        pf.key = {baseImg, 0, 0, kW, kH};
        pf.host.alphaData = bA.data(); pf.host.alphaPitch = int32_t(kW);
        pf.host.colorData = reinterpret_cast<uint8_t*>(bC.data()); pf.host.colorPitch = int32_t(kW * 4u);
        pf.host.colorStep = 4; pf.host.pagedBlock = baseImg; pf.host.gen = 1u;
        dev.PrefetchColorMixBaseTiles({pf});

        std::vector<uint16_t> sA(kN, 0u);
        std::vector<uint32_t> sC(kN, 0u);
        SingleTileDab2D job{};
        job.key = {0xEE110001ULL, 0xEE110002ULL, 0, 0, kW, kH};
        job.host.alphaData = reinterpret_cast<uint8_t*>(sA.data());
        job.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
        job.host.colorData = reinterpret_cast<uint8_t*>(sC.data());
        job.host.colorPitch = int32_t(kW * sizeof(uint32_t));
        job.host.alphaBlock = 0xEE111001ULL;
        job.host.colorBlock = 0xEE111002ULL;
        job.desc.clipX = 0; job.desc.clipY = 0; job.desc.width = kW; job.desc.height = kH;
        job.desc.tipW = kW; job.desc.tipH = kH;
        job.desc.clampX = 0; job.desc.clampY = 0;
        job.desc.nonHq = 1u;
        job.desc.stepX0 = 32768; job.desc.stepY0 = 0;
        job.desc.rowStepX0 = 0;  job.desc.rowStepY0 = 32768;
        job.desc.inkDensity = 32768u; job.desc.targetAlpha = 32768u;
        job.desc.tipMode = 1u;
        job.desc.color0 = 0u | (255u << 8) | (0u << 16); // Pure Green FG
        job.desc.colorMixFlags = 1u | 4u | 8u;
        job.desc.colorMixFgColorBgr = job.desc.color0;

        ColorMixTipUpdateJob tj{};
        tj.clipX = 0; tj.clipY = 0; tj.width = kW; tj.height = kH;
        tj.mode = 1u; tj.fgColorBgr = job.desc.color0; tj.resetState = 1u;
        tj.blending = 0.80f; tj.dilution = 0.0f; tj.persistence = 0.55f; tj.steps = 1.0f;
        tj.epochTag = 701u;
        dev.DispatchColorMixTipUpdate(tj, {job});
        dev.SubmitDab2DTiles({job}, false);
        dev.FlushAllDirtyAndEvict();

        const uint32_t pxLeft = sC[16u * kW + 4u];
        const uint32_t rGot = (pxLeft >> 16) & 255u;
        const uint32_t bGot = pxLeft & 255u;
        if (rGot < 180u || bGot > 4u) {
            std::printf("[FAIL] GPU TipMask sampling leaked blue half! rGot=%u bGot=%u\n", rGot, bGot);
            return false;
        }
        std::printf("[PASS] GPU UpdateColorMixTipCS exact 1-bit TipMask (t3 gTipTex): left-half Red picked cleanly (R=%u, B=%u)\n", rGot, bGot);
    }

    // 2. Brush (softOpaqueCap=0) vs Watercolor (softOpaqueCap=1), Live Pressure (pressure modulation),
    //    Dilution > 0 (outA15 scaling in Dab2D), & PaintMode::Multiply (3) on real D3D11 GPU!
    {
        std::vector<uint32_t> solidTip(1, 0x000000FFu);
        dev.BindTip(0xEE0020ULL, 1u, 1u, solidTip);

        auto runSingleGpuTipDab = [&](uint32_t mode, uint32_t tipFlags, float blending, float dilution,
                                      float pressure, float maxAlpha, bool whiteBase,
                                      uint32_t& outColorBgr, uint16_t& outAlpha15, uint32_t tag) {
            std::vector<uint8_t> bA(kN, whiteBase ? 255u : 0u);
            std::vector<uint32_t> bC(kN, whiteBase ? 0x00FFFFFFu : 0u);
            const uintptr_t baseImg = 0xEE200000ULL + tag;
            dev.ResetColorMixTipState(true);
            dev.SetActiveStrokeBaseImg(baseImg);
            ColorMixPrefetchBaseTile pf{};
            pf.key = {baseImg, 0, 0, kW, kH};
            pf.host.alphaData = bA.data(); pf.host.alphaPitch = int32_t(kW);
            pf.host.colorData = reinterpret_cast<uint8_t*>(bC.data()); pf.host.colorPitch = int32_t(kW * 4u);
            pf.host.colorStep = 4; pf.host.pagedBlock = baseImg; pf.host.gen = 1u;
            dev.PrefetchColorMixBaseTiles({pf});

            std::vector<uint16_t> sA(kN, 0u);
            std::vector<uint32_t> sC(kN, 0u);
            SingleTileDab2D job{};
            job.key = {0xEE300000ULL + tag * 2u, 0xEE300001ULL + tag * 2u, 0, 0, kW, kH};
            job.host.alphaData = reinterpret_cast<uint8_t*>(sA.data());
            job.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
            job.host.colorData = reinterpret_cast<uint8_t*>(sC.data());
            job.host.colorPitch = int32_t(kW * sizeof(uint32_t));
            job.host.alphaBlock = 0xEE400000ULL + tag * 2u;
            job.host.colorBlock = 0xEE400001ULL + tag * 2u;
            job.desc.width = kW; job.desc.height = kH; job.desc.tipW = 1; job.desc.tipH = 1;
            job.desc.inkDensity = 32768u; job.desc.targetAlpha = 32768u;
            job.desc.tipMode = 1u;
            job.desc.color0 = (0u) | (0u << 8) | (255u << 16); // Pure Red FG
            job.desc.colorMixFlags = (mode & 3u) | 4u | 8u;
            job.desc.colorMixFgColorBgr = job.desc.color0;

            ColorMixTipUpdateJob tj{};
            tj.width = kW; tj.height = kH;
            tj.mode = mode; tj.fgColorBgr = job.desc.color0; tj.resetState = 1u;
            tj.blending = blending; tj.dilution = dilution; tj.persistence = 0.55f; tj.steps = 1.0f;
            tj.tipFlags = tipFlags; tj.pressure = pressure; tj.maxAlpha = maxAlpha;
            tj.epochTag = 800u + tag;
            dev.DispatchColorMixTipUpdate(tj, {job});
            dev.SubmitDab2DTiles({job}, false);
            dev.FlushAllDirtyAndEvict();
            outColorBgr = sC[16u * kW + 16u] & 0x00FFFFFFu;
            outAlpha15  = sA[16u * kW + 16u];
        };

        uint32_t cBrush = 0, cWc = 0, cLightP = 0, cHeavyP = 0, cDil = 0, cDeep = 0;
        uint16_t aBrush = 0, aWc = 0, aLightP = 0, aHeavyP = 0, aDil = 0, aDeep = 0;
        runSingleGpuTipDab(1u, 0u,  0.50f, 0.0f, 1.0f,  1.0f, true,  cBrush,  aBrush,  1u);
        runSingleGpuTipDab(1u, 1u,  0.50f, 0.0f, 1.0f,  1.0f, true,  cWc,     aWc,     2u);
        runSingleGpuTipDab(1u, 32u, 0.45f, 0.0f, 0.25f, 1.0f, true,  cLightP, aLightP, 3u);
        runSingleGpuTipDab(1u, 32u, 0.45f, 0.0f, 1.00f, 1.0f, true,  cHeavyP, aHeavyP, 4u);
        runSingleGpuTipDab(1u, 0u,  0.45f, 0.50f, 1.0f, 1.0f, false, cDil,    aDil,    5u);
        runSingleGpuTipDab(2u, 0u,  0.50f, 0.0f, 1.0f,  1.0f, true,  cDeep,   aDeep,   6u);

        const uint32_t gBrush = (cBrush >> 8) & 255u;
        const uint32_t gWc    = (cWc    >> 8) & 255u;
        const uint32_t gLight = (cLightP >> 8) & 255u;
        const uint32_t gHeavy = (cHeavyP >> 8) & 255u;
        const uint32_t gDeep  = (cDeep  >> 8) & 255u;
        if (gBrush + 8u >= gWc) {
            std::printf("[FAIL] GPU Brush vs WC stroke-end/opacity control failed: gBrush=%u gWc=%u\n", gBrush, gWc);
            return false;
        }
        if (gLight <= gHeavy + 10u) {
            std::printf("[FAIL] GPU live pressure pressure modulation failed (inverted?): gLight=%u gHeavy=%u\n", gLight, gHeavy);
            return false;
        }
        // Dilution 0.50 on blank -> outA = 0.5^1.6 = 0.3299 -> aDil ~ 10810
        if (AbsDiff(int(aDil), 10810) > 64) {
            std::printf("[FAIL] GPU Dilution outA15 scaling failed: aDil=%u (expected ~10810)\n", aDil);
            return false;
        }
        // Deep (2) over White equals Vivid (1) over White (vc==1.0 -> denom==1.0)
        if (AbsDiff(int(gDeep), int(gBrush)) > 1) {
            std::printf("[FAIL] GPU Deep vs Vivid over White mismatch: gDeep=%u gBrush=%u\n", gDeep, gBrush);
            return false;
        }
        std::printf("[PASS] GPU UpdateColorMixTipCS+Dab2D parity: BrushG=%u < WcG=%u, LightPG=%u > HeavyPG=%u, DilA15=%u (~10810), DeepG=%u\n",
            gBrush, gWc, gLight, gHeavy, aDil, gDeep);
    }
    return true;
}

bool TestGpuExtraNormTransAndNonTs(VramDabDevice& dev) {
    constexpr uint32_t kW = 32u, kH = 32u, kN = kW * kH;
    std::vector<uint32_t> tip1(1, 0u);
    dev.BindTip(0xEF0001ULL, 1u, 1u, tip1);
    std::vector<uint32_t> paper1(1, 128u);
    dev.BindPaper(0xEF0002ULL, 1u, 1u, paper1);

    std::vector<uint16_t> sA(kN, 20000u);
    std::vector<uint32_t> sC(kN, 0u);
    std::vector<uint8_t>  bA(kN, 0u);
    std::vector<uint32_t> bC(kN, 0u);
    uint32_t rng = 0x13579BDFu;
    auto nextRng = [&]() noexcept -> uint32_t { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; };
    for (uint32_t i = 0; i < kN; ++i) {
        if ((i % 3u) == 0u) bA[i] = 0u;
        else if ((i % 3u) == 1u) bA[i] = 128u;
        else bA[i] = 255u;
        bC[i] = nextRng() & 0x00FFFFFFu;
    }

    SingleTileDab2D sj{};
    sj.key = {0xEF100001ULL, 0xEF100002ULL, 0, 0, kW, kH};
    sj.host.alphaData = reinterpret_cast<uint8_t*>(sA.data());
    sj.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
    sj.host.colorData = reinterpret_cast<uint8_t*>(sC.data());
    sj.host.colorPitch = int32_t(kW * sizeof(uint32_t));
    sj.host.alphaBlock = 0xEF110001ULL;
    sj.host.colorBlock = 0xEF110002ULL;
    sj.desc.width = kW; sj.desc.height = kH; sj.desc.tipW = 1; sj.desc.tipH = 1; sj.desc.inkDensity = 0;
    dev.SubmitDab2DTiles({sj}, false);

    const uint32_t opacity = 24576u;
    const uint32_t a15 = (20000u * opacity) >> 15;
    const uint8_t srcR = 210u, srcG = 135u, srcB = 65u;

    // 1. ALL 11 extra GPU NormTrans UnmattedExact modes (4, 5, 16, 17, 18, 19, 20, 21, 22, 26, 36) -> 0-LSB exact!
    int maxErrTs = 0;
    for (uint32_t bm : {4u, 5u, 16u, 17u, 18u, 19u, 20u, 21u, 22u, 26u, 36u}) {
        std::vector<uint8_t> dA = bA;
        std::vector<uint32_t> dC = bC;
        StrokeCompositeParams p{};
        p.blendMode = bm; p.opacity = opacity; p.alphaWriteEnabled = 1u;
        p.constR = srcR; p.constG = srcG; p.constB = srcB;
        p.normalizeTransparent = 1u; p.normTransNonTs = 0u;

        StrokeCompositeTileInput in{};
        in.strokeKey = sj.key; in.subW = kW; in.subH = kH;
        in.hasBase = true;
        in.baseKey = {0xEF200000ULL + bm, 0, 0, kW, kH};
        in.baseHost.alphaData = bA.data(); in.baseHost.alphaPitch = int32_t(kW);
        in.baseHost.colorData = reinterpret_cast<uint8_t*>(bC.data());
        in.baseHost.colorPitch = int32_t(kW * 4u); in.baseHost.colorStep = 4;
        in.baseHost.pagedBlock = in.baseKey.image; in.baseHost.gen = 1u;
        in.destAlphaData = dA.data(); in.destAlphaPitch = int32_t(kW);
        in.destColorData = reinterpret_cast<uint8_t*>(dC.data()); in.destColorPitch = int32_t(kW * 4u);
        in.destPagedBlock = 0xEF300000ULL + bm;

        if (!dev.SubmitStrokeToLayerComposite(p, {in}, {}, false, nullptr)) {
            std::printf("[FAIL] GPU extra NormTrans mode=%u rejected!\n", bm);
            return false;
        }
        for (uint32_t i = 0; i < kN; ++i) {
            const uint8_t br = static_cast<uint8_t>((bC[i] >> 16) & 255u);
            const uint8_t bg = static_cast<uint8_t>((bC[i] >> 8) & 255u);
            const uint8_t bb = static_cast<uint8_t>(bC[i] & 255u);
            const uint32_t csp = (bA[i] == 0u) ? 0u : ColorMix::ComputeUnmattedBlendOpaquePixel(int32_t(bm), br, bg, bb, srcR, srcG, srcB, a15);
            const uint32_t exp = ColorMix::ComputePorterDuffNormTransPixel(bA[i], csp, srcR, srcG, srcB, a15);
            const int eR = AbsDiff(int((dC[i] >> 16) & 255u), int((exp >> 16) & 255u));
            const int eG = AbsDiff(int((dC[i] >> 8) & 255u),  int((exp >> 8) & 255u));
            const int eB = AbsDiff(int(dC[i] & 255u),         int(exp & 255u));
            const int eA = AbsDiff(int(dA[i]),                int(exp >> 24));
            const int em = (std::max)({eR, eG, eB, eA});
            if (em > maxErrTs) maxErrTs = em;
            if (em > 0) {
                std::printf("[FAIL] GPU extra NormTrans bm=%u px=%u bA=%u got=(%u,%u,%u,%u) exp=(%u,%u,%u,%u)\n",
                    bm, i, bA[i], (dC[i] >> 16) & 255u, (dC[i] >> 8) & 255u, dC[i] & 255u, dA[i],
                    (exp >> 16) & 255u, (exp >> 8) & 255u, exp & 255u, exp >> 24);
                return false;
            }
        }
    }

    // 2. ColorMix non-[TS] mode on GPU for all 6 GPU special modes (4, 11, 17, 18, 20, 21) -> <= 1 LSB vs C++ oracle!
    int maxErrNonTs = 0;
    for (uint32_t bm : {4u, 11u, 17u, 18u, 20u, 21u}) {
        std::vector<uint8_t> dA = bA;
        std::vector<uint32_t> dC = bC;
        StrokeCompositeParams p{};
        p.blendMode = bm; p.opacity = opacity; p.alphaWriteEnabled = 1u;
        p.constR = srcR; p.constG = srcG; p.constB = srcB;
        p.normalizeTransparent = 1u; p.normTransNonTs = 1u;

        StrokeCompositeTileInput in{};
        in.strokeKey = sj.key; in.subW = kW; in.subH = kH;
        in.hasBase = true;
        in.baseKey = {0xEF400000ULL + bm, 0, 0, kW, kH};
        in.baseHost.alphaData = bA.data(); in.baseHost.alphaPitch = int32_t(kW);
        in.baseHost.colorData = reinterpret_cast<uint8_t*>(bC.data());
        in.baseHost.colorPitch = int32_t(kW * 4u); in.baseHost.colorStep = 4;
        in.baseHost.pagedBlock = in.baseKey.image; in.baseHost.gen = 1u;
        in.destAlphaData = dA.data(); in.destAlphaPitch = int32_t(kW);
        in.destColorData = reinterpret_cast<uint8_t*>(dC.data()); in.destColorPitch = int32_t(kW * 4u);
        in.destPagedBlock = 0xEF500000ULL + bm;

        if (!dev.SubmitStrokeToLayerComposite(p, {in}, {}, false, nullptr)) {
            std::printf("[FAIL] GPU non-[TS] mode=%u rejected!\n", bm);
            return false;
        }
        for (uint32_t i = 0; i < kN; ++i) {
            const uint8_t br = static_cast<uint8_t>((bC[i] >> 16) & 255u);
            const uint8_t bg = static_cast<uint8_t>((bC[i] >> 8) & 255u);
            const uint8_t bb = static_cast<uint8_t>(bC[i] & 255u);
            const uint32_t exp = ColorMix::ComputeNonTsNormTransPixel(int32_t(bm), br, bg, bb, bA[i], srcR, srcG, srcB, a15);
            const int eR = AbsDiff(int((dC[i] >> 16) & 255u), int((exp >> 16) & 255u));
            const int eG = AbsDiff(int((dC[i] >> 8) & 255u),  int((exp >> 8) & 255u));
            const int eB = AbsDiff(int(dC[i] & 255u),         int(exp & 255u));
            const int eA = AbsDiff(int(dA[i]),                int(exp >> 24));
            const int em = (std::max)({eR, eG, eB, eA});
            if (em > maxErrNonTs) maxErrNonTs = em;
            if (em > 1) {
                std::printf("[FAIL] GPU non-[TS] bm=%u px=%u bA=%u got=(%u,%u,%u,%u) exp=(%u,%u,%u,%u)\n",
                    bm, i, bA[i], (dC[i] >> 16) & 255u, (dC[i] >> 8) & 255u, dC[i] & 255u, dA[i],
                    (exp >> 16) & 255u, (exp >> 8) & 255u, exp & 255u, exp >> 24);
                return false;
            }
        }
    }
    dev.FlushAllDirtyAndEvict();
    std::printf("[PASS] GPU Extra NormTrans (all 11 modes: maxErr=%d LSB) & ColorMix non-[TS] (6 GPU modes: maxErr=%d LSB)\n",
        maxErrTs, maxErrNonTs);
    return true;
}

// Regression test for stroke-end gray rectangle artifact:
// Single-color Solid Brush (usePerPixelStrokeColor=0) painting muted gray-purple FG (126,126,141)
// in Vivid mode develops rich purple (R=G < 95, B=141) in VRAM tilePool.y across 12 dabs.
// Compositing the final deferred pending rect BEFORE FlushAllDirtyAndEvict MUST match the purple
// interior (zero gray (126,126,141) cutout), whereas compositing AFTER eviction rejects GPU!
bool TestStrokeEndDeferredCompositeNoGrayRect(VramDabDevice& dev) {
    constexpr uint32_t kW = 64u, kH = 64u, kN = kW * kH;
    std::vector<uint32_t> tip1(1, 0x000000FFu);
    dev.BindTip(0xF10001ULL, 1u, 1u, tip1);
    std::vector<uint32_t> paper1(1, 255u);
    dev.BindPaper(0xF10002ULL, 1u, 1u, paper1);

    dev.ResetColorMixTipState(true);
    dev.SetActiveStrokeBaseImg(0u);

    std::vector<uint16_t> sA(kN, 0u);
    std::vector<uint32_t> sC(kN, 0u);
    std::vector<uint8_t>  dA(kN, 0u);
    std::vector<uint32_t> dC(kN, 0u);

    const uint32_t fgBgr = (141u) | (126u << 8) | (126u << 16); // Exact user screenshot FG (126,126,141)
    SingleTileDab2D job{};
    job.key = {0xF1100001ULL, 0xF1100002ULL, 0, 0, kW, kH};
    job.host.alphaData = reinterpret_cast<uint8_t*>(sA.data());
    job.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
    job.host.colorData = reinterpret_cast<uint8_t*>(sC.data());
    job.host.colorPitch = int32_t(kW * sizeof(uint32_t));
    job.host.alphaBlock = 0xF1200001ULL;
    job.host.colorBlock = 0xF1200002ULL;
    job.desc.width = kW; job.desc.height = kH; job.desc.tipW = 1; job.desc.tipH = 1;
    job.desc.inkDensity = 32768u;
    job.desc.targetAlpha = 32768u;
    job.desc.tipMode = 1u;
    job.desc.color0 = fgBgr;
    job.desc.colorMixFlags = 1u | 4u | 8u; // Vivid + selfMix + pureAlpha
    job.desc.colorMixFgColorBgr = fgBgr;
    job.desc.colorMixSelfMixGainQ15 = 32768u;

    for (uint32_t d = 0; d < 40u; ++d) {
        ColorMixTipUpdateJob tj{};
        tj.width = kW; tj.height = kH;
        tj.mode = 1u; tj.fgColorBgr = fgBgr; tj.resetState = (d == 0u) ? 1u : 0u;
        tj.blending = 0.25f; tj.dilution = 0.0f; tj.persistence = 0.25f; tj.steps = 1.0f;
        tj.tipFlags = 0u; tj.pressure = 1.0f; tj.maxAlpha = 1.0f;
        tj.epochTag = 901u;
        dev.DispatchColorMixTipUpdate(tj, {job});
        dev.SubmitDab2DTiles({job}, false);
    }

    StrokeCompositeParams cp{};
    cp.blendMode = 0u; cp.opacity = 32768u; cp.alphaWriteEnabled = 1u;
    cp.constR = 126u; cp.constG = 126u; cp.constB = 141u;
    cp.usePerPixelStrokeColor = 0u; // Single-color Solid Brush (comp+0x168 == nullptr!)
    cp.colorMixPaintMode = 1u;
    cp.useColorMixSelfMixedColor = 1u;
    cp.colorMixingQ15 = 14746u;

    // 1. Mid-stroke composite covers [0..32, 0..64)
    StrokeCompositeTileInput inMid{};
    inMid.strokeKey = job.key; inMid.subX0 = 0; inMid.subY0 = 0; inMid.subW = 32u; inMid.subH = kH;
    inMid.destAlphaData = dA.data(); inMid.destAlphaPitch = int32_t(kW);
    inMid.destColorData = reinterpret_cast<uint8_t*>(dC.data()); inMid.destColorPitch = int32_t(kW * 4u);
    inMid.destPagedBlock = 0xF1300001ULL;
    if (!dev.SubmitStrokeToLayerComposite(cp, {inMid}, {}, false, nullptr)) {
        std::printf("[FAIL] StrokeEnd regression: mid-stroke GPU composite rejected!\n");
        return false;
    }

    // 2. Final deferred pending rect [32..64, 0..64) composites BEFORE HandleStrokeEnd() evicts VramTilePool!
    StrokeCompositeTileInput inEnd{};
    inEnd.strokeKey = job.key; inEnd.subX0 = 32; inEnd.subY0 = 0; inEnd.subW = 32u; inEnd.subH = kH;
    inEnd.destAlphaData = dA.data() + 32; inEnd.destAlphaPitch = int32_t(kW);
    inEnd.destColorData = reinterpret_cast<uint8_t*>(dC.data() + 32); inEnd.destColorPitch = int32_t(kW * 4u);
    inEnd.destPagedBlock = 0xF1300001ULL;
    if (!dev.SubmitStrokeToLayerComposite(cp, {inEnd}, {}, false, nullptr)) {
        std::printf("[FAIL] StrokeEnd regression: deferred end-rect GPU composite rejected!\n");
        return false;
    }

    const uint32_t midPx = dC[32u * kW + 16u];
    const uint32_t endPx = dC[32u * kW + 48u];
    const uint32_t midR = (midPx >> 16) & 255u, midG = (midPx >> 8) & 255u, midB = midPx & 255u;
    const uint32_t endR = (endPx >> 16) & 255u, endG = (endPx >> 8) & 255u, endB = endPx & 255u;
    if (midR > 95u || midG > 95u || midB != 141u) {
        std::printf("[FAIL] StrokeEnd regression: Vivid self-mix did not saturate purple: mid=(%u,%u,%u)\n", midR, midG, midB);
        return false;
    }
    if (endR != midR || endG != midG || endB != midB) {
        std::printf("[FAIL] StrokeEnd regression: gray rectangle mismatch! mid=(%u,%u,%u) end=(%u,%u,%u)\n",
            midR, midG, midB, endR, endG, endB);
        return false;
    }

    // 3. Evict AFTER final composite (HandleStrokeEnd), and confirm post-evict composite would reject (catching old order)
    dev.FlushAllDirtyAndEvict();
    dev.ResetColorMixTipState(true);
    if (dev.SubmitStrokeToLayerComposite(cp, {inEnd}, {}, false, nullptr)) {
        std::printf("[FAIL] StrokeEnd regression: expected GPU composite reject after eviction!\n");
        return false;
    }
    std::printf("[PASS] StrokeEnd deferred-rect regression: mid=(%u,%u,%u) == end=(%u,%u,%u) (zero gray rect!)\n",
        midR, midG, midB, endR, endG, endB);
    return true;
}

// STEP 8: Regression test for single-straight-line zero-drift (colorMixUnderlayOnly + ColorMixSelfOverlapTracker)
//         AND rect-scoped FlushDirtyInRect (only flushes dirty tiles overlapping rect!).
bool TestWetM2SingleStraightLineAndRectFlush(VramDabDevice& dev) {
    using namespace ColorMixMath;
    // 1. Verify geometric ColorMixSelfOverlapTracker: 0 false positives on straight/L-turn/S-curve,
    //    immediate overlap detection on back-and-forth reverse pass!
    const double D = 50.0;
    {
        ColorMixSelfOverlapTracker ov{};
        int straightHits = 0;
        for (int i = 0; i < 400; ++i) {
            if (ov.UpdateAndCheckOverlap(i * 0.02 * D, 100.0, D)) ++straightHits;
        }
        if (straightHits != 0) {
            std::printf("[FAIL] SelfOverlapTracker false positive on straight line: %d\n", straightHits);
            return false;
        }
        ov.Reset();
        int lTurnHits = 0;
        for (int i = 0; i < 200; ++i) if (ov.UpdateAndCheckOverlap(i * 0.02 * D, 100.0, D)) ++lTurnHits;
        for (int i = 1; i < 200; ++i) if (ov.UpdateAndCheckOverlap(200 * 0.02 * D, 100.0 + i * 0.02 * D, D)) ++lTurnHits;
        if (lTurnHits != 0) {
            std::printf("[FAIL] SelfOverlapTracker false positive on 90-deg L-turn: %d\n", lTurnHits);
            return false;
        }
        ov.Reset();
        int pass1Hits = 0, pass2Hits = 0;
        float midW = 0.0f, maxW = 0.0f;
        for (int i = 0; i < 150; ++i) if (ov.UpdateAndCheckOverlap(i * 0.02 * D, 100.0, D)) ++pass1Hits;
        for (int i = 1; i < 150; ++i) {
            const float w = ov.UpdateOverlapWeight(150 * 0.02 * D - i * 0.02 * D, 100.0, D);
            if (w > 0.01f) ++pass2Hits;
            if (w > 0.15f && w < 0.85f) midW = w;
            if (w > maxW) maxW = w;
        }
        if (pass1Hits != 0 || pass2Hits < 100 || midW <= 0.15f || maxW < 0.99f) {
            std::printf("[FAIL] SelfOverlapTracker smooth back-and-forth mismatch: pass1=%d pass2=%d midW=%.3f maxW=%.3f\n",
                pass1Hits, pass2Hits, midW, maxW);
            return false;
        }
    }

    // 2. Verify GPU WetM2 HLSL colorMixUnderlayOnly (colorMixExtraFlags |= 8u):
    //    On a blank underlay with dense overlapping stroke tiles, 16-dab straight-line sample
    //    MUST report sumA==0 -> 0-LSB pure foreground (#7E7E8D) with ZERO darkening drift!
    //    Then flipping colorMixUnderlayOnly OFF (inSelfOverlap=true) MUST sample stroke color and darken Deep!
    constexpr uint32_t kW = 64, kH = 64, kN = kW * kH;
    std::vector<uint32_t> solidTip(1, 255u);
    std::vector<uint32_t> paper(1, 128u);
    dev.BindTip(0xF8000001ULL, 1, 1, solidTip);
    dev.BindPaper(0xF8000002ULL, 1, 1, paper);

    std::vector<uint16_t> stA(kN, 0u), stC(kN * 4u, 0u);
    std::vector<uint8_t> uA(kN, 0u);
    std::vector<uint32_t> uC(kN, 0u);
    ColorMixBristleCarryState exact{};
    const uint16_t fgR16 = 0x7Eu * 257u, fgG16 = 0x7Eu * 257u, fgB16 = 0x8Du * 257u;

    // 2A: 10 dense dabs with colorMixUnderlayOnly=1 (bit 3 = 8u) on blank canvas -> MUST stay #7E7E8D!
    for (int d = 0; d < 10; ++d) {
        SingleTileWetM2 job{};
        job.key = {0xF8100000ULL, 0xF8200000ULL, 0, 0, kW, kH};
        job.host.alphaData = reinterpret_cast<uint8_t*>(stA.data());
        job.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
        job.host.colorData = reinterpret_cast<uint8_t*>(stC.data());
        job.host.colorPitch = int32_t(kW * 4u * sizeof(uint16_t));
        job.host.wetBlock = 0xF8300000ULL; job.host.alphaBlock = 0xF8400000ULL;
        job.hasUnderlay = true;
        job.underlayKey = {0xF8500000ULL, 0, 0, kW, kH};
        job.underlayHost.alphaData = uA.data(); job.underlayHost.alphaPitch = int32_t(kW);
        job.underlayHost.colorData = reinterpret_cast<uint8_t*>(uC.data()); job.underlayHost.colorPitch = int32_t(kW * 4u);
        job.underlayHost.colorStep = 4; job.underlayHost.pagedBlock = 0xF8600000ULL;
        job.desc.width = kW; job.desc.height = kH; job.desc.tipW = 1; job.desc.tipH = 1;
        job.desc.inkDensity = 32768u; job.desc.targetAlpha = 32768u; job.desc.tipMode = 1u;
        job.desc.mainR8 = 0x7Eu; job.desc.mainG8 = 0x7Eu; job.desc.mainB8 = 0x8Du;
        job.desc.samplerEnabled = 1u;
        job.desc.colorMixPaintMode = 2u; // Deep
        job.desc.colorMixExtraFlags = 2u | 8u | (exact.valid ? 4u : 0u); // colorMixUnderlayOnly!
        if (exact.valid) {
            job.desc.colorMixCarryRG = uint32_t(exact.paintR16) | (uint32_t(exact.paintG16) << 16);
            job.desc.colorMixCarryBW = uint32_t(exact.paintB16);
            job.desc.colorMixPad = uint32_t(exact.paintAlpha15);
        }
        SamplerAccumDelta delta{};
        dev.SubmitWetM2Tiles({job}, &delta);
        if (delta.sumA != 0u) {
            std::printf("[FAIL] WetM2 colorMixUnderlayOnly leaked stroke alpha into sampler: sumA=%llu\n",
                static_cast<unsigned long long>(delta.sumA));
            return false;
        }
        exact.AdvanceFromSamplerDelta16(fgR16, fgG16, fgB16, delta.sumA, delta.sumR, delta.sumG, delta.sumB, delta.count,
                                        PaintMode::Deep, 0.25f, 0.0f, 0.25f, 1.0f);
    }
    const uint32_t straightR = (exact.paintR16 + 128u) / 257u;
    const uint32_t straightG = (exact.paintG16 + 128u) / 257u;
    const uint32_t straightB = (exact.paintB16 + 128u) / 257u;
    if (straightR != 0x7Eu || straightG != 0x7Eu || straightB != 0x8Du) {
        std::printf("[FAIL] WetM2 straight line drifted from (126,126,141): got (%u,%u,%u)\n",
            straightR, straightG, straightB);
        return false;
    }

    // 2B: Verify smooth C1 mid-overlap weight (stW15=16384 -> ~50% sumA) followed by full overlap (stW15=32768)!
    uint64_t halfSumA = 0u, fullSumA = 0u;
    for (int d = 0; d < 5; ++d) {
        const uint32_t stW15 = (d == 0) ? 16384u : 32768u;
        SingleTileWetM2 job{};
        job.key = {0xF8100000ULL, 0xF8200000ULL, 0, 0, kW, kH};
        job.host.alphaData = reinterpret_cast<uint8_t*>(stA.data());
        job.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
        job.host.colorData = reinterpret_cast<uint8_t*>(stC.data());
        job.host.colorPitch = int32_t(kW * 4u * sizeof(uint16_t));
        job.host.wetBlock = 0xF8300000ULL; job.host.alphaBlock = 0xF8400000ULL;
        job.hasUnderlay = true;
        job.underlayKey = {0xF8500000ULL, 0, 0, kW, kH};
        job.underlayHost.alphaData = uA.data(); job.underlayHost.alphaPitch = int32_t(kW);
        job.underlayHost.colorData = reinterpret_cast<uint8_t*>(uC.data()); job.underlayHost.colorPitch = int32_t(kW * 4u);
        job.underlayHost.colorStep = 4; job.underlayHost.pagedBlock = 0xF8600000ULL;
        job.desc.width = kW; job.desc.height = kH; job.desc.tipW = 1; job.desc.tipH = 1;
        job.desc.inkDensity = 32768u; job.desc.targetAlpha = 32768u; job.desc.tipMode = 1u;
        job.desc.mainR8 = 0x7Eu; job.desc.mainG8 = 0x7Eu; job.desc.mainB8 = 0x8Du;
        job.desc.samplerEnabled = 1u;
        job.desc.colorMixPaintMode = 2u; // Deep
        job.desc.colorMixExtraFlags = 2u | 4u | 8u; // C1-weighted self-overlap active via colorMixPad[31:16]!
        job.desc.colorMixCarryRG = uint32_t(exact.paintR16) | (uint32_t(exact.paintG16) << 16);
        job.desc.colorMixCarryBW = uint32_t(exact.paintB16);
        job.desc.colorMixPad = (stW15 << 16) | (uint32_t(exact.paintAlpha15) & 0xFFFFu);
        SamplerAccumDelta delta{};
        dev.SubmitWetM2Tiles({job}, &delta);
        if (d == 0) halfSumA = delta.sumA;
        if (d == 1) fullSumA = delta.sumA;
        exact.AdvanceFromSamplerDelta16(fgR16, fgG16, fgB16, delta.sumA, delta.sumR, delta.sumG, delta.sumB, delta.count,
                                        PaintMode::Deep, 0.25f, 0.0f, 0.25f, 1.0f);
    }
    const uint32_t ovR = (exact.paintR16 + 128u) / 257u;
    const uint32_t ovB = (exact.paintB16 + 128u) / 257u;
    if (halfSumA == 0u || fullSumA == 0u || halfSumA * 10u < fullSumA * 4u || halfSumA * 10u > fullSumA * 6u) {
        std::printf("[FAIL] WetM2 C1 half-weight sampler mismatch: halfSumA=%llu fullSumA=%llu\n",
            static_cast<unsigned long long>(halfSumA), static_cast<unsigned long long>(fullSumA));
        return false;
    }
    if (ovR >= 115u || ovB >= 130u) {
        std::printf("[FAIL] WetM2 self-overlap did not darken Deep: got (%u,%u)\n", ovR, ovB);
        return false;
    }

    // 3. Verify FlushDirtyInRect only flushes intersecting tile, leaving far tile dirty in VRAM!
    std::vector<uint16_t> stA2(kN, 0u), stC2(kN * 4u, 0u);
    SingleTileWetM2 farJob{};
    farJob.key = {0xF8100000ULL, 0xF8200000ULL, 512, 0, kW, kH};
    farJob.host.alphaData = reinterpret_cast<uint8_t*>(stA2.data());
    farJob.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
    farJob.host.colorData = reinterpret_cast<uint8_t*>(stC2.data());
    farJob.host.colorPitch = int32_t(kW * 4u * sizeof(uint16_t));
    farJob.host.wetBlock = 0xF8300001ULL; farJob.host.alphaBlock = 0xF8400001ULL;
    farJob.desc.clipX = 512; farJob.desc.clipY = 0; farJob.desc.width = kW; farJob.desc.height = kH;
    farJob.desc.tipW = 1; farJob.desc.tipH = 1; farJob.desc.inkDensity = 32768u;
    farJob.desc.targetAlpha = 32768u; farJob.desc.tipMode = 1u;
    farJob.desc.mainR8 = 0x7Eu; farJob.desc.mainG8 = 0x7Eu; farJob.desc.mainB8 = 0x8Du;
    dev.SubmitWetM2Tiles({farJob}, nullptr);
    const uint32_t flushed0 = dev.FlushDirtyInRect(0, 0, 64, 64);
    const uint32_t flushedAgain = dev.FlushDirtyInRect(0, 0, 64, 64);
    const uint32_t dirtyRemaining = dev.TotalDirtyCount();
    const uint32_t flushedFar = dev.FlushDirtyInRect(512, 0, 576, 64);
    dev.FlushAllDirtyAndEvict();
    if (flushed0 != 1u || flushedAgain != 0u || dirtyRemaining != 1u || flushedFar != 1u) {
        std::printf("[FAIL] FlushDirtyInRect mismatch: f0=%u fAgain=%u rem=%u fFar=%u\n",
            flushed0, flushedAgain, dirtyRemaining, flushedFar);
        return false;
    }

    std::printf("[PASS] WetM2 Single-Straight-Line (0-LSB drift #%02X%02X%02X -> overlap Deep R=%u B=%u) + FlushDirtyInRect (1/0/rem=1/1)\n",
        straightR, straightG, straightB, ovR, ovB);
    return true;
}

// =============================================================================
// STEP 9: GPU WetM2 Transparent-Pixel Boundary Transition + Jittered Material Brush
//   - Half-painted underlay tile (x < 32 opaque RED, x >= 32 empty TRANSPARENT):
//     dragging FG BLUE across x=0..48 with Blending=75%, Persistence=0% via real GPU
//     SubmitWetM2Tiles sampler deltas must transition smoothly with ZERO 1/128 hard cliff!
// =============================================================================
bool TestWetM2TransparentExitAndJitteredMaterial(VramDabDevice& dev) {
    using namespace ColorMixMath;
    constexpr uint32_t kTileW = 64, kTileH = 64, kN = kTileW * kTileH;
    std::vector<uint32_t> tip(1, 0x000000FFu);
    std::vector<uint32_t> paper(1, 0x00000000u);
    dev.BindTip(0xF9000001ULL, 1, 1, tip);
    dev.BindPaper(0xF9000002ULL, 1, 1, paper);

    std::vector<uint16_t> stA(kN, 0u), stC(kN * 4u, 0u);
    std::vector<uint8_t>  uA(kN, 0u),  uC(kN * 4u, 0u);
    for (uint32_t y = 0; y < kTileH; ++y) {
        for (uint32_t x = 0; x < 32u; ++x) {
            const size_t i = size_t(y) * kTileW + x;
            uA[i] = 255u;
            uC[i * 4u + 0u] = 0u;   // B
            uC[i * 4u + 1u] = 0u;   // G
            uC[i * 4u + 2u] = 255u; // R (opaque RED on left half, transparent on right half!)
            uC[i * 4u + 3u] = 0u;
        }
    }

    ColorMixBristleCarryState exact{};
    int prevR = -1;
    int maxStepR = 0;
    const uint16_t fgR16 = 0u, fgG16 = 0u, fgB16 = 65535u; // BLUE
    // Slide 16x16 brush from x=8 (100% RED) -> x=44 (100% transparent) in 2px steps
    for (int32_t cx = 8; cx <= 44; cx += 2) {
        SingleTileWetM2 job{};
        job.key = {0xF9100000ULL, 0xF9200000ULL, 0, 0, kTileW, kTileH};
        job.host.alphaData = reinterpret_cast<uint8_t*>(stA.data());
        job.host.alphaPitch = int32_t(kTileW * sizeof(uint16_t));
        job.host.colorData = reinterpret_cast<uint8_t*>(stC.data());
        job.host.colorPitch = int32_t(kTileW * 4u * sizeof(uint16_t));
        job.host.wetBlock = 0xF9300000ULL; job.host.alphaBlock = 0xF9400000ULL;
        job.hasUnderlay = true;
        job.underlayKey = {0xF9500000ULL, 0, 0, kTileW, kTileH};
        job.underlayHost.alphaData = uA.data(); job.underlayHost.alphaPitch = int32_t(kTileW);
        job.underlayHost.colorData = uC.data(); job.underlayHost.colorPitch = int32_t(kTileW * 4u);
        job.underlayHost.colorStep = 4; job.underlayHost.pagedBlock = 0xF9600000ULL;
        job.desc.clipX = cx - 8; job.desc.clipY = 24;
        job.desc.width = 16u; job.desc.height = 16u;
        job.desc.tipW = 1; job.desc.tipH = 1;
        job.desc.inkDensity = 32768u; job.desc.targetAlpha = 32768u; job.desc.tipMode = 1u;
        job.desc.mainR8 = 0u; job.desc.mainG8 = 0u; job.desc.mainB8 = 255u;
        job.desc.samplerEnabled = 1u;
        job.desc.colorMixPaintMode = 1u; // Vivid
        job.desc.colorMixExtraFlags = 2u | 8u | (exact.valid ? 4u : 0u); // Underlay-only straight line (stW15=0)
        job.desc.colorMixCarryRG = exact.valid ? (uint32_t(exact.paintR16) | (uint32_t(exact.paintG16) << 16)) : 0u;
        job.desc.colorMixCarryBW = exact.valid ? uint32_t(exact.paintB16) : 0u;
        job.desc.colorMixPad = exact.valid ? (uint32_t(exact.paintAlpha15) & 0xFFFFu) : 0u;
        SamplerAccumDelta delta{};
        dev.SubmitWetM2Tiles({job}, &delta);
        exact.AdvanceFromSamplerDelta16(fgR16, fgG16, fgB16, delta.sumA, delta.sumR, delta.sumG, delta.sumB, delta.count,
                                        PaintMode::Vivid, 0.75f, 0.0f, 0.0f, 1.0f);
        const int curR = int((exact.paintR16 + 128u) / 257u);
        if (prevR >= 0) {
            const int diff = std::abs(curR - prevR);
            if (diff > maxStepR) maxStepR = diff;
        }
        prevR = curR;
    }
    dev.FlushAllDirtyAndEvict();
    const int endR = int((exact.paintR16 + 128u) / 257u);
    if (maxStepR > 35 || endR >= 220) {
        std::printf("[FAIL] GPU WetM2 transparent exit cliff/stall: maxStepR=%d endR=%d\n", maxStepR, endR);
        return false;
    }
    std::printf("[PASS] GPU WetM2 Transparent-Boundary Exit (smooth maxStepR=%d, endR=%d, ZERO 1/128 cliff!)\n",
        maxStepR, endR);
    return true;
}

// ============================================================================
// Step 10: Scheme 1 Hybrid Per-Pixel Vivid/Deep + Along-Stroke Spatial Gradient
//          + 16->8 bit IGN Dithering GPU HLSL verification!
// ============================================================================
bool TestWetM2HybridPerPixelSpatialGradAndIgnDither(VramDabDevice& dev) {
    constexpr uint32_t kW = 64u, kH = 32u;
    std::vector<uint32_t> solidTip(1, 255u);
    dev.BindTip(0xFACE0101ULL, 1u, 1u, solidTip);

    // Part A: Along-Stroke Spatial Gradient (colorMixExtraFlags |= 16u)
    {
        std::vector<uint16_t> aBuf(size_t(kW) * kH, 0u);
        std::vector<uint16_t> cBuf(size_t(kW) * kH * 4u, 0u);
        std::vector<uint8_t>  uA(size_t(kW) * kH, 0u);
        std::vector<uint8_t>  uC(size_t(kW) * kH * 4u, 0u);
        SingleTileWetM2 job{};
        job.key = {0x91000001ULL, 0x91000011ULL, 0, 0, kW, kH};
        job.host.alphaData = reinterpret_cast<uint8_t*>(aBuf.data());
        job.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
        job.host.colorData = reinterpret_cast<uint8_t*>(cBuf.data());
        job.host.colorPitch = int32_t(kW * 4u * sizeof(uint16_t));
        job.host.alphaBlock = 0x91001000ULL;
        job.host.wetBlock = 0x91002000ULL;
        job.hasUnderlay = true;
        job.underlayKey = {0x91000002ULL, 0, 0, kW, kH};
        job.underlayHost.alphaData = uA.data(); job.underlayHost.alphaPitch = int32_t(kW);
        job.underlayHost.colorData = uC.data(); job.underlayHost.colorPitch = int32_t(kW * 4u);
        job.underlayHost.colorStep = 4; job.underlayHost.pagedBlock = 0x91003000ULL;
        job.desc.clipX = 0; job.desc.clipY = 0; job.desc.width = kW; job.desc.height = kH;
        job.desc.tipW = 1; job.desc.tipH = 1;
        job.desc.inkDensity = 32768u; job.desc.targetAlpha = 32768u; job.desc.tipMode = 1u;
        job.desc.mainR8 = 200u; job.desc.mainG8 = 100u; job.desc.mainB8 = 50u;
        job.desc.colorMixPaintMode = 1u; // Vivid
        job.desc.colorMixExtraFlags = 2u | 4u | 8u | 16u; // precomputed + spatial gradient
        // Tail = (10000, 20000, 50000), Cur = (50000, 20000, 10000), center=(32,16), diam=64 along +X
        job.desc.colorMixCarryRG = 50000u | (20000u << 16);
        job.desc.colorMixCarryBW = 10000u | (32768u << 16);
        job.desc.colorMixPad = 32768u;
        job.desc.colorMixTailRG = 10000u | (20000u << 16);
        job.desc.colorMixTailBK = 50000u | (32768u << 16);
        job.desc.colorMixGradOriginX = 32.0f;
        job.desc.colorMixGradOriginY = 16.0f;
        job.desc.colorMixGradDirX = 1.0f / 64.0f;
        job.desc.colorMixGradDirY = 0.0f;
        job.desc.colorMixHybridLocalW15 = 0u;
        dev.SubmitWetM2Tiles({job}, nullptr);
        dev.FlushAllDirtyAndEvict();
        const uint16_t r0  = cBuf[(16u * kW + 0u) * 4u + 2u];
        const uint16_t r32 = cBuf[(16u * kW + 32u) * 4u + 2u];
        const uint16_t r63 = cBuf[(16u * kW + 63u) * 4u + 2u];
        if (std::abs(int(r0) - 10000) > 2 || std::abs(int(r32) - 30000) > 4 || std::abs(int(r63) - 50000) > 120) {
            std::printf("[FAIL] GPU WetM2 SpatialGrad mismatch: r0=%u r32=%u r63=%u\n", r0, r32, r63);
            return false;
        }
        std::printf("[PASS] GPU WetM2 Along-Stroke Spatial Gradient (rBack=%u, rMid=%u, rFwd=%u)\n", r0, r32, r63);
    }

    // Part B: Hybrid Per-Pixel Vivid/Deep across 4-zone underlay (Blue | Red | Semi-Trans | Blank) in ONE dab!
    {
        std::vector<uint16_t> aBuf(size_t(kW) * kH, 0u);
        std::vector<uint16_t> cBuf(size_t(kW) * kH * 4u, 0u);
        std::vector<uint8_t>  uA(size_t(kW) * kH, 0u);
        std::vector<uint8_t>  uC(size_t(kW) * kH * 4u, 0u);
        for (uint32_t y = 0u; y < kH; ++y) {
            for (uint32_t x = 0u; x < kW; ++x) {
                const size_t i = size_t(y) * kW + x;
                if (x < 16u) { // Zone 0: Opaque Blue (30, 80, 230)
                    uA[i] = 255u; uC[i * 4 + 0] = 230u; uC[i * 4 + 1] = 80u; uC[i * 4 + 2] = 30u;
                } else if (x < 32u) { // Zone 1: Opaque Red (230, 50, 40)
                    uA[i] = 255u; uC[i * 4 + 0] = 40u; uC[i * 4 + 1] = 50u; uC[i * 4 + 2] = 230u;
                } else if (x < 48u) { // Zone 2: Semi-transparent Red (a=128)
                    uA[i] = 128u; uC[i * 4 + 0] = 40u; uC[i * 4 + 1] = 50u; uC[i * 4 + 2] = 230u;
                } else { // Zone 3: Blank transparent (a=0)
                    uA[i] = 0u;
                }
            }
        }
        SingleTileWetM2 job{};
        job.key = {0x92000001ULL, 0x92000011ULL, 0, 0, kW, kH};
        job.host.alphaData = reinterpret_cast<uint8_t*>(aBuf.data());
        job.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
        job.host.colorData = reinterpret_cast<uint8_t*>(cBuf.data());
        job.host.colorPitch = int32_t(kW * 4u * sizeof(uint16_t));
        job.host.alphaBlock = 0x92001000ULL;
        job.host.wetBlock = 0x92002000ULL;
        job.hasUnderlay = true;
        job.underlayKey = {0x92000002ULL, 0, 0, kW, kH};
        job.underlayHost.alphaData = uA.data(); job.underlayHost.alphaPitch = int32_t(kW);
        job.underlayHost.colorData = uC.data(); job.underlayHost.colorPitch = int32_t(kW * 4u);
        job.underlayHost.colorStep = 4; job.underlayHost.pagedBlock = 0x92003000ULL;
        job.desc.clipX = 0; job.desc.clipY = 0; job.desc.width = kW; job.desc.height = kH;
        job.desc.tipW = 1; job.desc.tipH = 1;
        job.desc.inkDensity = 32768u; job.desc.targetAlpha = 32768u; job.desc.tipMode = 1u;
        job.desc.mainR8 = 200u; job.desc.mainG8 = 200u; job.desc.mainB8 = 60u; // Warm yellow FG
        job.desc.colorMixPaintMode = 1u; // Vivid
        job.desc.colorMixExtraFlags = 2u | 4u | 8u;
        const uint16_t carryR = 32000u, carryG = 32000u, carryB = 32000u;
        job.desc.colorMixCarryRG = uint32_t(carryR) | (uint32_t(carryG) << 16);
        job.desc.colorMixCarryBW = uint32_t(carryB) | (32768u << 16);
        job.desc.colorMixPad = 32768u; // stW15=0 (straight pass), outA15=32768
        job.desc.colorMixTailBK = (16384u << 16); // localKLoad15 = 0.5
        job.desc.colorMixHybridLocalW15 = 24576u; // 75% per-pixel local anchoring
        dev.SubmitWetM2Tiles({job}, nullptr);
        dev.FlushAllDirtyAndEvict();
        const uint16_t blueZ_R = cBuf[(16u * kW + 8u) * 4u + 2u];
        const uint16_t blueZ_B = cBuf[(16u * kW + 8u) * 4u + 0u];
        const uint16_t redZ_R  = cBuf[(16u * kW + 24u) * 4u + 2u];
        const uint16_t redZ_B  = cBuf[(16u * kW + 24u) * 4u + 0u];
        const uint16_t semiZ_R = cBuf[(16u * kW + 40u) * 4u + 2u];
        const uint16_t blank_R = cBuf[(16u * kW + 56u) * 4u + 2u];
        const uint16_t blank_B = cBuf[(16u * kW + 56u) * 4u + 0u];
        // Blue zone must be much bluer than Red zone within the SAME single dab!
        // Blank zone must equal pure carryRGB (zero transparent-edge halo), Semi-trans smoothly between!
        if (!(blueZ_B > redZ_B + 12000u && redZ_R > blueZ_R + 12000u &&
              blank_R == carryR && blank_B == carryB &&
              semiZ_R > carryR && semiZ_R < redZ_R)) {
            std::printf("[FAIL] GPU WetM2 HybridPerPixel: blue=(R%u,B%u) red=(R%u,B%u) semiR=%u blank=(R%u,B%u)\n",
                        blueZ_R, blueZ_B, redZ_R, redZ_B, semiZ_R, blank_R, blank_B);
            return false;
        }
        std::printf("[PASS] GPU WetM2 Hybrid Per-Pixel Vivid (BlueZone R=%u/B=%u vs RedZone R=%u/B=%u, SemiR=%u, Blank=%u exact!)\n",
                    blueZ_R, blueZ_B, redZ_R, redZ_B, semiZ_R, blank_R);
    }

    // Part C: GPU StrokeComposite 16->8 IGN Dithering (enableWetM2Dither=1 vs 0)
    {
        constexpr uint32_t kD = 32u;
        std::vector<uint16_t> wetA(size_t(kD) * kD, 32768u);
        std::vector<uint16_t> wetC(size_t(kD) * kD * 4u, 0u);
        // Left half (x < 16): exact flat 8-bit 100*257 (MUST have 0 noise even with dither=1!)
        // Right half (x >= 16): fractional mid-step 40*257 + 128 (~40.5 -> dithered 40/41 vs truncated flat 40!)
        for (uint32_t y = 0u; y < kD; ++y) {
            for (uint32_t x = 0u; x < kD; ++x) {
                const uint16_t v = (x < 16u) ? static_cast<uint16_t>(100u * 257u)
                                             : static_cast<uint16_t>(40u * 257u + 128u);
                const size_t ci = (size_t(y) * kD + x) * 4u;
                wetC[ci + 0u] = v; wetC[ci + 1u] = v; wetC[ci + 2u] = v; wetC[ci + 3u] = 0u;
            }
        }
        // Upload wet tile into wetPool_ via a zero-write WetM2 pickup pass
        SingleTileWetM2 uploadJob{};
        uploadJob.key = {0x93000001ULL, 0x93000011ULL, 0, 0, kD, kD};
        uploadJob.host.alphaData = reinterpret_cast<uint8_t*>(wetA.data());
        uploadJob.host.alphaPitch = int32_t(kD * sizeof(uint16_t));
        uploadJob.host.colorData = reinterpret_cast<uint8_t*>(wetC.data());
        uploadJob.host.colorPitch = int32_t(kD * 4u * sizeof(uint16_t));
        uploadJob.host.alphaBlock = 0x93001000ULL;
        uploadJob.host.wetBlock = 0x93002000ULL;
        uploadJob.desc.clipX = 0; uploadJob.desc.clipY = 0; uploadJob.desc.width = 1u; uploadJob.desc.height = 1u;
        uploadJob.desc.tipW = 1; uploadJob.desc.tipH = 1;
        uploadJob.desc.inkDensity = 32768u; uploadJob.desc.targetAlpha = 32768u; uploadJob.desc.tipMode = 1u;
        uploadJob.desc.colorPickupOnly = 1u;
        dev.SubmitWetM2Tiles({uploadJob}, nullptr);

        std::vector<uint8_t> dstA0(size_t(kD) * kD, 0u), dstC0(size_t(kD) * kD * 4u, 0u);
        std::vector<uint8_t> dstA1(size_t(kD) * kD, 0u), dstC1(size_t(kD) * kD * 4u, 0u);
        std::vector<uint8_t> emptyMask;
        auto runComp = [&](uint32_t enableDither, std::vector<uint8_t>& outA, std::vector<uint8_t>& outC) -> bool {
            StrokeCompositeParams p{};
            p.blendMode = 0u; p.opacity = 32768u; p.alphaWriteEnabled = 1u;
            p.usePerPixelStrokeColor = 1u;
            p.useWetPoolM2Stroke = 1u;
            p.enableWetM2Dither = enableDither;
            StrokeCompositeTileInput in{};
            in.wetStrokeKey = uploadJob.key;
            in.subX0 = 0; in.subY0 = 0; in.subW = kD; in.subH = kD;
            in.destAlphaData = outA.data(); in.destAlphaPitch = int32_t(kD);
            in.destColorData = outC.data(); in.destColorPitch = int32_t(kD * 4u);
            return dev.SubmitStrokeToLayerComposite(p, {in}, emptyMask, false, nullptr);
        };
        if (!runComp(0u, dstA0, dstC0) || !runComp(1u, dstA1, dstC1)) {
            std::printf("[FAIL] GPU StrokeComposite IGN dither dispatch refused\n");
            return false;
        }
        dev.FlushAllDirtyAndEvict();

        uint32_t flatErr = 0u, truncNon40 = 0u, dith40 = 0u, dith41 = 0u, dithBad = 0u;
        for (uint32_t y = 0u; y < kD; ++y) {
            for (uint32_t x = 0u; x < kD; ++x) {
                const size_t ci = (size_t(y) * kD + x) * 4u;
                const uint8_t rNoDith = dstC0[ci + 2u];
                const uint8_t rDith   = dstC1[ci + 2u];
                if (x < 16u) {
                    if (rDith != 100u || rNoDith != 100u) ++flatErr;
                } else {
                    if (rNoDith != 40u) ++truncNon40;
                    if (rDith == 40u) ++dith40;
                    else if (rDith == 41u) ++dith41;
                    else ++dithBad;
                }
            }
        }
        if (flatErr != 0u || truncNon40 != 0u || dithBad != 0u || dith40 < 200u || dith41 < 200u) {
            std::printf("[FAIL] GPU IGN Dither check: flatErr=%u truncNon40=%u dith40=%u dith41=%u dithBad=%u\n",
                        flatErr, truncNon40, dith40, dith41, dithBad);
            return false;
        }
        std::printf("[PASS] GPU StrokeComposite IGN 16->8 Dither (flatNoise=0, midStep40.5 -> %u x 40 + %u x 41, native0LSB=exact!)\n",
                    dith40, dith41);
    }
    return true;
}

bool TestWetM2ColorMixReservoir2DAdvection(VramDabDevice& dev) {
    // 1. Dual-color multi-bristle advection: Top=Blue / Bottom=Red dragged rightward onto Neutral Gray
    //    with ZERO 36-byte GPU->CPU sampler readbacks!
    {
        constexpr uint32_t kW = 128u, kH = 64u;
        constexpr uint32_t kDiam = 48u;
        std::vector<uint32_t> tip(kDiam * kDiam, 0x000000FFu); // Pure-Alpha solid square tip
        dev.BindTip(0x52E52D01ULL, kDiam, kDiam, tip);
        std::vector<uint32_t> paper(1, 0u);
        dev.BindPaper(0x52E52D02ULL, 1, 1, paper);

        std::vector<uint16_t> stA(kW * kH, 0u);
        std::vector<uint16_t> stC(kW * kH * 4u, 0u);
        std::vector<uint8_t>  uA(kW * kH, 255u);
        std::vector<uint8_t>  uC(kW * kH * 4u, 0u);
        for (uint32_t y = 0; y < kH; ++y) {
            for (uint32_t x = 0; x < kW; ++x) {
                const size_t i = (size_t(y) * kW + x) * 4u;
                if (x < 64u) {
                    if (y < 32u) { // Top-Left: Blue
                        uC[i + 0u] = 230u; uC[i + 1u] = 40u; uC[i + 2u] = 20u; uC[i + 3u] = 255u;
                    } else {       // Bottom-Left: Red
                        uC[i + 0u] = 20u;  uC[i + 1u] = 40u; uC[i + 2u] = 230u; uC[i + 3u] = 255u;
                    }
                } else {           // Right half: Neutral Light Gray
                    uC[i + 0u] = 200u; uC[i + 1u] = 200u; uC[i + 2u] = 200u; uC[i + 3u] = 255u;
                }
            }
        }

        dev.ResetStats();
        dev.ResetColorMixReservoir();
        const float halfSpan = ColorMixMath::ComputeColorMixReservoirHalfSpanPx(double(kDiam));
        const double stepD = 10.0 / double(kDiam);
        const float diffRate = ColorMixMath::ComputeColorMixReservoirDiffusionRate(-1.0f, 0.25f);
        const float diffW = ColorMixMath::ComputeColorMixReservoirDiffusionWeight(stepD, diffRate);
        const float kPers1 = std::pow(1.0f - 0.72f, 2.4f);
        const float kPersB = ColorMixMath::ComputeColorMixBatchPersistence(kPers1, ColorMixMath::kColorMixRefBatchCount);
        const float kpRgb = ColorMixMath::ComputeColorMixSubstepPersistence(kPersB, 1.0f, static_cast<float>(stepD / ColorMixMath::kColorMixRefBatchSpanD));

        for (int step = 0; step < 6; ++step) {
            const int32_t cx = 32 + step * 10; // 32 -> 82 (crosses x=64 onto Neutral Gray!)
            const int32_t cy = 32;
            const int32_t x0 = cx - int32_t(kDiam / 2u);
            const int32_t y0 = cy - int32_t(kDiam / 2u);
            SingleTileWetM2 job{};
            job.key = {0x99A001ULL, 0x99A002ULL, 0, 0, kW, kH};
            job.host.alphaData = reinterpret_cast<uint8_t*>(stA.data());
            job.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
            job.host.colorData = reinterpret_cast<uint8_t*>(stC.data());
            job.host.colorPitch = int32_t(kW * 4u * sizeof(uint16_t));
            job.hasUnderlay = true;
            job.underlayKey = {0x99A003ULL, 0, 0, kW, kH};
            job.underlayHost.alphaData = uA.data();
            job.underlayHost.alphaPitch = int32_t(kW);
            job.underlayHost.colorData = uC.data();
            job.underlayHost.colorPitch = int32_t(kW * 4u);
            job.underlayHost.colorStep = 4;
            job.underlayHost.gen = 1u;
            auto& d = job.desc;
            d.clipX = x0; d.clipY = y0; d.width = kDiam; d.height = kDiam;
            d.tipW = kDiam; d.tipH = kDiam; d.clampX = 1u; d.clampY = 1u;
            d.stepX0 = 16384; d.stepX2 = 16384; d.rowStepY0 = 32768; d.rowStepY2 = 32768;
            d.origin0X = 0; d.origin0Y = 0; d.origin2X = 0; d.origin2Y = 16384;
            d.inkDensity = 32768u; d.targetAlpha = 32768u; d.tipMode = 1u;
            d.mainR8 = 220u; d.mainG8 = 220u; d.mainB8 = 180u;
            d.samplerEnabled = 0u; // ZERO 36-byte GPU->CPU readback!
            d.colorMixPaintMode = 1u;  // Vivid
            d.colorMixExtraFlags = 2u | 8u; // selfMixUnstall + weighted stA
            d.colorMixPad = 0u | 32768u;    // stW15 = 0 (straight line -> pure underlay!)
            d.colorMixGradOriginX = float(cx);
            d.colorMixGradOriginY = float(cy);
            d.colorMixHybridFlags = 1u | ((step == 0) ? 2u : 0u);
            d.colorMixResHalfSpan = halfSpan;
            d.colorMixResKpRgb = (step == 0) ? 1.0f : kpRgb;
            d.colorMixResKpA   = (step == 0) ? 1.0f : kpRgb;
            d.colorMixResDiffW = (step == 0) ? 0.0f : diffW;
            d.colorMixResKLoad = std::pow(1.0f - 0.70f, 1.6f); // blending=0.70 -> rich color pickup
            d.colorMixResKDilute = 1.0f;
            d.colorMixResBlending = 0.70f;
            d.colorMixResMaxAlpha = 1.0f;
            dev.SubmitWetM2Tiles({job}, nullptr);
        }
        dev.FlushAllDirtyAndEvict();
        const auto stats = dev.Stats();
        if (stats.colorMixReservoirDispatches != 6u || stats.wetM2SamplerBytesRead != 0u || stats.runtimeShaderCompiles != 0u) {
            std::printf("[FAIL] GPU Reservoir2D stats: dispatches=%llu readBytes=%llu rtCompile=%llu\n",
                        (unsigned long long)stats.colorMixReservoirDispatches,
                        (unsigned long long)stats.wetM2SamplerBytesRead,
                        (unsigned long long)stats.runtimeShaderCompiles);
            return false;
        }
        // Sample dragged region strictly inside Neutral Gray (x=82, upper y=20 vs lower y=44)
        const size_t iTop = (size_t(20) * kW + 82u) * 4u;
        const size_t iBot = (size_t(44) * kW + 82u) * 4u;
        const uint16_t topB = stC[iTop + 0u], topR = stC[iTop + 2u];
        const uint16_t botB = stC[iBot + 0u], botR = stC[iBot + 2u];
        if (!(topB > topR + 6000u && botR > botB + 6000u)) {
            std::printf("[FAIL] GPU Reservoir2D Dual-Color Drag: top(R=%u,B=%u) bot(R=%u,B=%u)\n",
                        topR, topB, botR, botB);
            return false;
        }
        std::printf("[PASS] GPU Reservoir2D Dual-Color Drag (top R=%u/B=%u, bot R=%u/B=%u, 0B readback, 0 rtCompile)\n",
                    topR, topB, botR, botB);
    }

    // 2. Straight-line Deep anti-runaway (stW15=0 -> constant color) + self-overlap Deep darkening (stW15=32768)
    {
        constexpr uint32_t kW = 128u, kH = 64u, kDiam = 32u;
        std::vector<uint32_t> tip(kDiam * kDiam, 0x000000FFu);
        dev.BindTip(0x52E52D11ULL, kDiam, kDiam, tip);
        std::vector<uint16_t> stA(kW * kH, 0u);
        std::vector<uint16_t> stC(kW * kH * 4u, 0u);
        std::vector<uint8_t>  uA(kW * kH, 255u);
        std::vector<uint8_t>  uC(kW * kH * 4u, 0u);
        for (uint32_t i = 0; i < kW * kH; ++i) {
            uC[i * 4u + 0u] = 140u; uC[i * 4u + 1u] = 140u; uC[i * 4u + 2u] = 140u; uC[i * 4u + 3u] = 255u;
        }
        dev.ResetColorMixReservoir();
        const float halfSpan = ColorMixMath::ComputeColorMixReservoirHalfSpanPx(double(kDiam));
        auto submitAt = [&](int32_t cx, uint32_t stW15, bool isFirst) {
            SingleTileWetM2 job{};
            job.key = {0x99B001ULL, 0x99B002ULL, 0, 0, kW, kH};
            job.host.alphaData = reinterpret_cast<uint8_t*>(stA.data());
            job.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
            job.host.colorData = reinterpret_cast<uint8_t*>(stC.data());
            job.host.colorPitch = int32_t(kW * 4u * sizeof(uint16_t));
            job.hasUnderlay = true;
            job.underlayKey = {0x99B003ULL, 0, 0, kW, kH};
            job.underlayHost.alphaData = uA.data();
            job.underlayHost.alphaPitch = int32_t(kW);
            job.underlayHost.colorData = uC.data();
            job.underlayHost.colorPitch = int32_t(kW * 4u);
            job.underlayHost.colorStep = 4;
            job.underlayHost.gen = 1u;
            auto& d = job.desc;
            d.clipX = cx - int32_t(kDiam / 2u); d.clipY = 32 - int32_t(kDiam / 2u);
            d.width = kDiam; d.height = kDiam;
            d.tipW = kDiam; d.tipH = kDiam; d.clampX = 1u; d.clampY = 1u;
            d.stepX0 = 16384; d.stepX2 = 16384; d.rowStepY0 = 32768; d.rowStepY2 = 32768;
            d.origin0X = 0; d.origin0Y = 0; d.origin2X = 0; d.origin2Y = 16384;
            d.inkDensity = 32768u; d.targetAlpha = 32768u; d.tipMode = 1u;
            d.mainR8 = 80u; d.mainG8 = 120u; d.mainB8 = 100u;
            d.samplerEnabled = 0u;
            d.colorMixPaintMode = 2u; // Deep
            d.colorMixExtraFlags = 2u | 8u;
            d.colorMixPad = (stW15 << 16) | 32768u;
            d.colorMixGradOriginX = float(cx); d.colorMixGradOriginY = 32.0f;
            d.colorMixHybridFlags = 1u | (isFirst ? 2u : 0u);
            d.colorMixResHalfSpan = halfSpan;
            d.colorMixResKpRgb = isFirst ? 1.0f : 0.45f;
            d.colorMixResKpA   = isFirst ? 1.0f : 0.45f;
            d.colorMixResDiffW = isFirst ? 0.0f : 0.20f;
            d.colorMixResKLoad = 0.65f;
            d.colorMixResKDilute = 1.0f;
            d.colorMixResBlending = 0.25f;
            d.colorMixResMaxAlpha = 1.0f;
            dev.SubmitWetM2Tiles({job}, nullptr);
        };
        for (int s = 0; s < 8; ++s) {
            submitAt(24 + s * 6, 0u, s == 0);
        }
        dev.FlushAllDirty();
        const uint16_t startR = stC[(size_t(32) * kW + 24u) * 4u + 2u];
        const uint16_t endR   = stC[(size_t(32) * kW + 66u) * 4u + 2u];
        if (std::abs(int(endR) - int(startR)) > 256) {
            std::printf("[FAIL] GPU Reservoir2D Deep straight-line drift: startR=%u endR=%u\n", startR, endR);
            dev.FlushAllDirtyAndEvict();
            return false;
        }
        // Now scrub back over x=66 with stW15 = 32768 -> Deep self-overlap must darken smoothly!
        submitAt(66, 32768u, false);
        submitAt(66, 32768u, false);
        dev.FlushAllDirtyAndEvict();
        const uint16_t overlapR = stC[(size_t(32) * kW + 66u) * 4u + 2u];
        if (!(overlapR + 1200u < endR)) {
            std::printf("[FAIL] GPU Reservoir2D Deep self-overlap did not deepen: endR=%u overlapR=%u\n", endR, overlapR);
            return false;
        }
        std::printf("[PASS] GPU Reservoir2D Deep Straight-Line Anti-Runaway (startR=%u, endR=%u, overlapR=%u)\n",
                    startR, endR, overlapR);
    }

    // 3. Per-bristle transparent-edge feathering inside ONE single dab!
    {
        constexpr uint32_t kD = 64u;
        std::vector<uint32_t> tip(kD * kD, 0x000000FFu);
        dev.BindTip(0x52E52D21ULL, kD, kD, tip);
        std::vector<uint16_t> stA(kD * kD, 0u);
        std::vector<uint16_t> stC(kD * kD * 4u, 0u);
        std::vector<uint8_t>  uA(kD * kD, 0u);
        std::vector<uint8_t>  uC(kD * kD * 4u, 0u);
        for (uint32_t y = 0; y < kD; ++y) {
            for (uint32_t x = 0; x < 32u; ++x) {
                uA[size_t(y) * kD + x] = 255u;
                const size_t ci = (size_t(y) * kD + x) * 4u;
                uC[ci + 0u] = 220u; uC[ci + 1u] = 60u; uC[ci + 2u] = 30u; uC[ci + 3u] = 255u;
            }
        }
        dev.ResetColorMixReservoir();
        SingleTileWetM2 job{};
        job.key = {0x99C001ULL, 0x99C002ULL, 0, 0, kD, kD};
        job.host.alphaData = reinterpret_cast<uint8_t*>(stA.data());
        job.host.alphaPitch = int32_t(kD * sizeof(uint16_t));
        job.host.colorData = reinterpret_cast<uint8_t*>(stC.data());
        job.host.colorPitch = int32_t(kD * 4u * sizeof(uint16_t));
        job.hasUnderlay = true;
        job.underlayKey = {0x99C003ULL, 0, 0, kD, kD};
        job.underlayHost.alphaData = uA.data();
        job.underlayHost.alphaPitch = int32_t(kD);
        job.underlayHost.colorData = uC.data();
        job.underlayHost.colorPitch = int32_t(kD * 4u);
        job.underlayHost.colorStep = 4;
        job.underlayHost.gen = 1u;
        auto& d = job.desc;
        d.clipX = 0; d.clipY = 0; d.width = kD; d.height = kD;
        d.tipW = kD; d.tipH = kD; d.clampX = 1u; d.clampY = 1u;
        d.stepX0 = 16384; d.stepX2 = 16384; d.rowStepY0 = 32768; d.rowStepY2 = 32768;
        d.origin0X = 0; d.origin0Y = 0; d.origin2X = 0; d.origin2Y = 16384;
        d.inkDensity = 32768u; d.targetAlpha = 32768u; d.tipMode = 1u;
        d.mainR8 = 230u; d.mainG8 = 180u; d.mainB8 = 40u;
        d.samplerEnabled = 0u;
        d.colorMixPaintMode = 1u;
        d.colorMixExtraFlags = 2u | 8u;
        d.colorMixPad = 32768u;
        d.colorMixGradOriginX = 32.0f; d.colorMixGradOriginY = 32.0f;
        d.colorMixHybridFlags = 1u | 2u;
        d.colorMixResHalfSpan = ColorMixMath::ComputeColorMixReservoirHalfSpanPx(double(kD));
        d.colorMixResKpRgb = 1.0f; d.colorMixResKpA = 1.0f; d.colorMixResDiffW = 0.0f;
        d.colorMixResKLoad = 0.5f; d.colorMixResKDilute = 0.25f; d.colorMixResBlending = 0.35f; d.colorMixResMaxAlpha = 1.0f;
        dev.SubmitWetM2Tiles({job}, nullptr);
        dev.FlushAllDirtyAndEvict();

        const uint16_t aOpaque = stA[size_t(32) * kD + 12u];
        const uint16_t aBlank  = stA[size_t(32) * kD + 52u];
        if (!(aOpaque >= 31000u && aBlank >= 7000u && aBlank <= 9500u)) {
            std::printf("[FAIL] GPU Reservoir2D Per-Bristle Transparent Alpha: aOpaque=%u aBlank=%u\n", aOpaque, aBlank);
            return false;
        }
        std::printf("[PASS] GPU Reservoir2D Per-Bristle Transparent Alpha (opaque=%u, blank=%u)\n", aOpaque, aBlank);
    }
    return true;
}

bool TestPhase1ChannelAReviewChecks(VramDabDevice& dev) {
    // 12a (P0-2): Shifted/Short Underlay (underlayH = 32 < cellH = 64) over poisoned Red VRAM slot:
    //   1) Prime slot 0 of underlayPool with 64x64 bright Red (250, 0, 0, a=255), then evict so
    //      rows 32..63 of slot 0 remain poisoned with Red in GPU memory.
    //   2) Upload a 64x32 bright Green (0, 240, 0, a=255) underlay tile (underlayH=32 < cellH=64).
    //   3) Verify BOTH VramUpdateColorMixReservoir (Scheme 2) AND direct VramAccWetM2 never read OOB
    //      rows 32..63 from slot 0!
    {
        constexpr uint32_t kW = 64u, kH = 64u, kShortH = 32u;
        std::vector<uint32_t> tip(kW * kH, 0x000000FFu);
        dev.BindTip(0x52E5A001ULL, kW, kH, tip);
        std::vector<uint32_t> paper(1, 0u);
        dev.BindPaper(0x52E5A002ULL, 1, 1, paper);

        // Step 1: Poison slot 0 rows 0..63 with opaque bright Red (250, 0, 0, a=255).
        std::vector<uint16_t> pStA(kW * kH, 0u);
        std::vector<uint16_t> pStC(kW * kH * 4u, 0u);
        std::vector<uint8_t>  pUA(kW * kH, 255u);
        std::vector<uint8_t>  pUC(kW * kH * 4u, 0u);
        for (uint32_t i = 0; i < kW * kH; ++i) {
            pUC[i * 4u + 0u] = 0u; pUC[i * 4u + 1u] = 0u; pUC[i * 4u + 2u] = 250u; pUC[i * 4u + 3u] = 255u;
        }
        dev.FlushAllDirtyAndEvict();
        {
            SingleTileWetM2 poisonJob{};
            poisonJob.key = {0xAA10001ULL, 0xAA10002ULL, 0, 0, kW, kH};
            poisonJob.host.alphaData = reinterpret_cast<uint8_t*>(pStA.data());
            poisonJob.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
            poisonJob.host.colorData = reinterpret_cast<uint8_t*>(pStC.data());
            poisonJob.host.colorPitch = int32_t(kW * 4u * sizeof(uint16_t));
            poisonJob.hasUnderlay = true;
            poisonJob.underlayKey = {0xAA10003ULL, 0, 0, kW, kH};
            poisonJob.underlayHost.alphaData = pUA.data();
            poisonJob.underlayHost.alphaPitch = int32_t(kW);
            poisonJob.underlayHost.colorData = pUC.data();
            poisonJob.underlayHost.colorPitch = int32_t(kW * 4u);
            poisonJob.underlayHost.colorStep = 4;
            poisonJob.underlayHost.gen = 1u;
            poisonJob.desc.width = 1u; poisonJob.desc.height = 1u;
            poisonJob.desc.tipW = kW; poisonJob.desc.tipH = kH;
            poisonJob.desc.inkDensity = 32768u; poisonJob.desc.targetAlpha = 32768u;
            poisonJob.desc.tipMode = 1u; poisonJob.desc.colorPickupOnly = 1u;
            dev.SubmitWetM2Tiles({poisonJob}, nullptr);
        }
        dev.FlushAllDirtyAndEvict(); // Evicts metadata; VRAM slot 0 still holds Red in rows 32..63!

        // Step 2: Upload 64x32 Green underlay into slot 0 (rows 0..31 Green, rows 32..63 stale Red in VRAM).
        std::vector<uint8_t> uAShort(kW * kShortH, 255u);
        std::vector<uint8_t> uCShort(kW * kShortH * 4u, 0u);
        for (uint32_t i = 0; i < kW * kShortH; ++i) {
            uCShort[i * 4u + 0u] = 0u; uCShort[i * 4u + 1u] = 240u; uCShort[i * 4u + 2u] = 0u; uCShort[i * 4u + 3u] = 255u;
        }

        // Sub-test A: Scheme 2 VramUpdateColorMixReservoir + VramAccWetM2
        {
            std::vector<uint16_t> stA(kW * kH, 0u);
            std::vector<uint16_t> stC(kW * kH * 4u, 0u);
            dev.ResetColorMixReservoir();
            SingleTileWetM2 job{};
            job.key = {0xAA20001ULL, 0xAA20002ULL, 0, 0, kW, kH};
            job.host.alphaData = reinterpret_cast<uint8_t*>(stA.data());
            job.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
            job.host.colorData = reinterpret_cast<uint8_t*>(stC.data());
            job.host.colorPitch = int32_t(kW * 4u * sizeof(uint16_t));
            job.hasUnderlay = true;
            job.underlayKey = {0xAA20003ULL, 0, 0, kW, kShortH};
            job.underlayHost.alphaData = uAShort.data();
            job.underlayHost.alphaPitch = int32_t(kW);
            job.underlayHost.colorData = uCShort.data();
            job.underlayHost.colorPitch = int32_t(kW * 4u);
            job.underlayHost.colorStep = 4;
            job.underlayHost.gen = 1u;
            auto& d = job.desc;
            d.clipX = 0; d.clipY = 0; d.width = kW; d.height = kH;
            d.tipW = kW; d.tipH = kH; d.clampX = 1u; d.clampY = 1u;
            d.stepX0 = 16384; d.stepX2 = 16384; d.rowStepY0 = 32768; d.rowStepY2 = 32768;
            d.origin0X = 0; d.origin0Y = 0; d.origin2X = 0; d.origin2Y = 16384;
            d.inkDensity = 32768u; d.targetAlpha = 32768u; d.tipMode = 1u;
            d.mainR8 = 20u; d.mainG8 = 40u; d.mainB8 = 230u; // FG = Blue
            d.samplerEnabled = 0u;
            d.colorMixPaintMode = 1u;
            d.colorMixExtraFlags = 2u | 8u;
            d.colorMixPad = 32768u;
            d.colorMixGradOriginX = 32.0f; d.colorMixGradOriginY = 32.0f;
            d.colorMixHybridFlags = 1u | 2u;
            d.colorMixResHalfSpan = 32.0f; d.colorMixResHalfH = 32.0f;
            d.colorMixResBasisUx = 1.0f; d.colorMixResBasisUy = 0.0f;
            d.colorMixResKpRgb = 1.0f; d.colorMixResKpA = 1.0f; d.colorMixResDiffW = 0.0f;
            d.colorMixResKLoad = 0.5f; d.colorMixResKDilute = 0.25f; d.colorMixResBlending = 0.55f; d.colorMixResMaxAlpha = 1.0f;
            dev.SubmitWetM2Tiles({job}, nullptr);
            dev.FlushAllDirtyAndEvict();

            const size_t iTop = (size_t(12) * kW + 32u) * 4u;
            const size_t iBot = (size_t(50) * kW + 32u) * 4u;
            const uint16_t topA = stA[size_t(12) * kW + 32u];
            const uint16_t botA = stA[size_t(50) * kW + 32u];
            const uint16_t topG = stC[iTop + 1u], topR = stC[iTop + 2u];
            const uint16_t botB = stC[iBot + 0u], botG = stC[iBot + 1u], botR = stC[iBot + 2u];
            if (!(topA >= 31000u && topG > topR + 10000u &&
                  botA >= 7000u && botA <= 10000u &&
                  botR < 8000u && botB > botR + 30000u)) {
                std::printf("[FAIL] P0-2 ShortUnderlay(Res2D): top(A=%u R=%u G=%u) bot(A=%u R=%u G=%u B=%u)\n",
                            topA, topR, topG, botA, botR, botG, botB);
                return false;
            }
            std::printf("[PASS] P0-2 ShortUnderlay(Res2D h=32<64 over Red poison): top(A=%u G=%u) bot(A=%u R=%u B=%u, 0 OOB leak!)\n",
                        topA, topG, botA, botR, botB);
        }

        // Sub-test B: Direct VramAccWetM2 underlay path (non-Res2D) over the exact same poisoned slot 0
        {
            // Re-poison slot 0 then upload 64x32 Green
            dev.FlushAllDirtyAndEvict();
            SingleTileWetM2 poisonJob{};
            poisonJob.key = {0xAA30001ULL, 0xAA30002ULL, 0, 0, kW, kH};
            poisonJob.host.alphaData = reinterpret_cast<uint8_t*>(pStA.data());
            poisonJob.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
            poisonJob.host.colorData = reinterpret_cast<uint8_t*>(pStC.data());
            poisonJob.host.colorPitch = int32_t(kW * 4u * sizeof(uint16_t));
            poisonJob.hasUnderlay = true;
            poisonJob.underlayKey = {0xAA30003ULL, 0, 0, kW, kH};
            poisonJob.underlayHost.alphaData = pUA.data(); poisonJob.underlayHost.alphaPitch = int32_t(kW);
            poisonJob.underlayHost.colorData = pUC.data(); poisonJob.underlayHost.colorPitch = int32_t(kW * 4u);
            poisonJob.underlayHost.colorStep = 4; poisonJob.underlayHost.gen = 1u;
            poisonJob.desc.width = 1u; poisonJob.desc.height = 1u;
            poisonJob.desc.tipW = kW; poisonJob.desc.tipH = kH;
            poisonJob.desc.inkDensity = 32768u; poisonJob.desc.targetAlpha = 32768u;
            poisonJob.desc.tipMode = 1u; poisonJob.desc.colorPickupOnly = 1u;
            dev.SubmitWetM2Tiles({poisonJob}, nullptr);
            dev.FlushAllDirtyAndEvict();

            std::vector<uint16_t> stA(kW * kH, 0u);
            std::vector<uint16_t> stC(kW * kH * 4u, 0u);
            SingleTileWetM2 job{};
            job.key = {0xAA40001ULL, 0xAA40002ULL, 0, 0, kW, kH};
            job.host.alphaData = reinterpret_cast<uint8_t*>(stA.data());
            job.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
            job.host.colorData = reinterpret_cast<uint8_t*>(stC.data());
            job.host.colorPitch = int32_t(kW * 4u * sizeof(uint16_t));
            job.hasUnderlay = true;
            job.underlayKey = {0xAA40003ULL, 0, 0, kW, kShortH};
            job.underlayHost.alphaData = uAShort.data(); job.underlayHost.alphaPitch = int32_t(kW);
            job.underlayHost.colorData = uCShort.data(); job.underlayHost.colorPitch = int32_t(kW * 4u);
            job.underlayHost.colorStep = 4; job.underlayHost.gen = 1u;
            auto& d = job.desc;
            d.clipX = 0; d.clipY = 0; d.width = kW; d.height = kH;
            d.tipW = kW; d.tipH = kH; d.clampX = 1u; d.clampY = 1u;
            d.stepX0 = 16384; d.stepX2 = 16384; d.rowStepY0 = 32768; d.rowStepY2 = 32768;
            d.origin0X = 0; d.origin0Y = 0; d.origin2X = 0; d.origin2Y = 16384;
            d.inkDensity = 32768u; d.targetAlpha = 32768u; d.tipMode = 1u;
            d.mainR8 = 20u; d.mainG8 = 40u; d.mainB8 = 230u; // Pure Blue FG
            d.paintAmt = 32768u; d.samplerEnabled = 0u;
            d.colorMixPaintMode = 1u; // Vivid modulation on underlay when u8A > 0
            dev.SubmitWetM2Tiles({job}, nullptr);
            dev.FlushAllDirtyAndEvict();

            const size_t iBot = (size_t(50) * kW + 32u) * 4u;
            const uint16_t botB = stC[iBot + 0u], botG = stC[iBot + 1u], botR = stC[iBot + 2u];
            if (!(botR == 20u * 257u && botG == 40u * 257u && botB == 230u * 257u)) {
                std::printf("[FAIL] P0-2 ShortUnderlay(DirectWetM2): bot=(%u,%u,%u) exp=(%u,%u,%u)\n",
                            botR, botG, botB, 20u * 257u, 40u * 257u, 230u * 257u);
                return false;
            }
            std::printf("[PASS] P0-2 ShortUnderlay(DirectWetM2): bot exact pure FG=(%u,%u,%u), 0 OOB leak!\n",
                        botR, botG, botB);
        }
    }

    // 12b (P1-1): Quad2D 90-degree rotated 4:1 flat brush local orthogonal basis:
    //   Dab 0: Horizontal 80x20 (halfW=40, halfH=10, basisU=(1,0)) over Left=Blue / Right=Red.
    //   Dab 1: Rotated 90 deg CW (basisU=(0,1), halfW=40, halfH=10) at (120,80) over Neutral Gray.
    //   Expected: -basisU (Top, y=52) paints Blue; +basisU (Bottom, y=108) paints Red!
    {
        constexpr uint32_t kW = 160u, kH = 160u;
        std::vector<uint32_t> tip(1, 0x000000FFu);
        dev.BindTip(0x52E5B001ULL, 1u, 1u, tip);
        std::vector<uint16_t> stA(kW * kH, 0u);
        std::vector<uint16_t> stC(kW * kH * 4u, 0u);
        std::vector<uint8_t>  uA(kW * kH, 255u);
        std::vector<uint8_t>  uC(kW * kH * 4u, 0u);
        for (uint32_t y = 0; y < kH; ++y) {
            for (uint32_t x = 0; x < kW; ++x) {
                const size_t i = (size_t(y) * kW + x) * 4u;
                if (x < 80u) {
                    if (x < 40u) { // Left: Blue
                        uC[i + 0u] = 235u; uC[i + 1u] = 35u; uC[i + 2u] = 20u; uC[i + 3u] = 255u;
                    } else {       // Right: Red
                        uC[i + 0u] = 20u;  uC[i + 1u] = 35u; uC[i + 2u] = 235u; uC[i + 3u] = 255u;
                    }
                } else {           // Right zone: Neutral Gray
                    uC[i + 0u] = 200u; uC[i + 1u] = 200u; uC[i + 2u] = 200u; uC[i + 3u] = 255u;
                }
            }
        }
        dev.ResetColorMixReservoir();
        auto makeFlatJob = [&](int32_t clipX, int32_t clipY, uint32_t w, uint32_t h,
                               float cx, float cy, float bux, float buy, bool isFirst) {
            SingleTileWetM2 job{};
            job.key = {0xAB10001ULL, 0xAB10002ULL, 0, 0, kW, kH};
            job.host.alphaData = reinterpret_cast<uint8_t*>(stA.data());
            job.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
            job.host.colorData = reinterpret_cast<uint8_t*>(stC.data());
            job.host.colorPitch = int32_t(kW * 4u * sizeof(uint16_t));
            job.hasUnderlay = true;
            job.underlayKey = {0xAB10003ULL, 0, 0, kW, kH};
            job.underlayHost.alphaData = uA.data(); job.underlayHost.alphaPitch = int32_t(kW);
            job.underlayHost.colorData = uC.data(); job.underlayHost.colorPitch = int32_t(kW * 4u);
            job.underlayHost.colorStep = 4; job.underlayHost.gen = 1u;
            auto& d = job.desc;
            d.clipX = clipX; d.clipY = clipY; d.width = w; d.height = h;
            d.tipW = 1u; d.tipH = 1u; d.clampX = 1u; d.clampY = 1u;
            d.inkDensity = 32768u; d.targetAlpha = 32768u; d.tipMode = 1u;
            d.mainR8 = 200u; d.mainG8 = 200u; d.mainB8 = 200u;
            d.samplerEnabled = 0u;
            d.colorMixPaintMode = 1u;
            d.colorMixExtraFlags = 2u | 8u;
            d.colorMixPad = 32768u;
            d.colorMixGradOriginX = cx; d.colorMixGradOriginY = cy;
            d.colorMixHybridFlags = 1u | (isFirst ? 2u : 0u);
            d.colorMixResHalfSpan = 40.0f; // halfW = 40 (4:1 aspect ratio)
            d.colorMixResHalfH = 10.0f;    // halfH = 10
            d.colorMixResBasisUx = bux;
            d.colorMixResBasisUy = buy;
            d.colorMixResKpRgb = isFirst ? 1.0f : 0.12f; // 12% new canvas, 88% rotated bristle carry!
            d.colorMixResKpA   = isFirst ? 1.0f : 0.12f;
            d.colorMixResDiffW = isFirst ? 0.0f : 0.04f;
            d.colorMixResKLoad = 0.15f;
            d.colorMixResKDilute = 1.0f;
            d.colorMixResBlending = 0.78f;
            d.colorMixResMaxAlpha = 1.0f;
            return job;
        };
        // Dab 0: Horizontal 80x20 centered at (40,40) -> Left(-U)=Blue, Right(+U)=Red
        dev.SubmitWetM2Tiles({makeFlatJob(0, 30, 80u, 20u, 40.0f, 40.0f, 1.0f, 0.0f, true)}, nullptr);
        // Dab 1: Rotated 90 deg CW -> Vertical 20x80 centered at (120,80) over Neutral Gray
        dev.SubmitWetM2Tiles({makeFlatJob(110, 40, 20u, 80u, 120.0f, 80.0f, 0.0f, 1.0f, false)}, nullptr);
        dev.FlushAllDirtyAndEvict();

        const size_t iTop = (size_t(52) * kW + 120u) * 4u;  // -basisU (y=52) -> Blue!
        const size_t iBot = (size_t(108) * kW + 120u) * 4u; // +basisU (y=108) -> Red!
        const uint16_t topB = stC[iTop + 0u], topR = stC[iTop + 2u];
        const uint16_t botB = stC[iBot + 0u], botR = stC[iBot + 2u];
        if (!(topB > topR + 10000u && botR > botB + 10000u)) {
            std::printf("[FAIL] P1-1 Quad2D 90deg 4:1 FlatBrush: top(R=%u,B=%u) bot(R=%u,B=%u)\n",
                        topR, topB, botR, botB);
            return false;
        }
        std::printf("[PASS] P1-1 Quad2D 90deg 4:1 FlatBrush Local Basis: top(R=%u,B=%u) bot(R=%u,B=%u)\n",
                    topR, topB, botR, botB);
    }

    // 12c (P1-2): Unmerged 2-Pass Multi-Tile Seam Continuity (forceUnmergedForTest=true vs merged):
    //   Continuous smooth Blue->Red horizontal gradient across Tile 0 (tileL=0, 64x64) and
    //   Tile 1 (tileL=64, 64x64), with bright Yellow FG (250,240,20) so any pre-update FG-seed
    //   bilinear leak across x=63|64 spikes Green immediately on Dab 0..2!
    {
        constexpr uint32_t kTW = 64u, kTH = 64u;
        std::vector<uint32_t> tip(1, 0x000000FFu);
        dev.BindTip(0x52E5C001ULL, 1u, 1u, tip);

        std::vector<uint8_t> uA0(kTW * kTH, 255u), uA1(kTW * kTH, 255u);
        std::vector<uint8_t> uC0(kTW * kTH * 4u, 0u), uC1(kTW * kTH * 4u, 0u);
        for (uint32_t y = 0; y < kTH; ++y) {
            for (uint32_t x = 0; x < kTW; ++x) {
                const size_t i = (size_t(y) * kTW + x) * 4u;
                // Smooth continuous gradient across global gx in [0..127]: Blue(20,45,230) -> Red(230,45,20)
                const uint32_t gx0 = x;
                const uint32_t gx1 = 64u + x;
                uC0[i + 0u] = uint8_t(230u - (210u * gx0) / 127u);
                uC0[i + 1u] = 45u;
                uC0[i + 2u] = uint8_t(20u + (210u * gx0) / 127u);
                uC0[i + 3u] = 255u;
                uC1[i + 0u] = uint8_t(230u - (210u * gx1) / 127u);
                uC1[i + 1u] = 45u;
                uC1[i + 2u] = uint8_t(20u + (210u * gx1) / 127u);
                uC1[i + 3u] = 255u;
            }
        }
        auto runSeam = [&](bool forceUnmerged, uint64_t idBase,
                           std::vector<uint16_t>& outC0, std::vector<uint16_t>& outC1) {
            std::vector<uint16_t> stA0(kTW * kTH, 0u), stA1(kTW * kTH, 0u);
            outC0.assign(kTW * kTH * 4u, 0u);
            outC1.assign(kTW * kTH * 4u, 0u);
            dev.FlushAllDirtyAndEvict();
            dev.ResetColorMixReservoir();
            for (int step = 0; step < 3; ++step) {
                const int32_t cx = 62 + step * 2; // 62, 64, 66
                const int32_t dabL = cx - 32;     // 30, 32, 34
                const int32_t dabR = cx + 32;     // 94, 96, 98
                auto makeHalf = [&](int32_t tileL, uint64_t kOff,
                                    std::vector<uint16_t>& stA, std::vector<uint16_t>& stC,
                                    std::vector<uint8_t>& uA, std::vector<uint8_t>& uC,
                                    int32_t clipX, uint32_t w) {
                    SingleTileWetM2 job{};
                    job.key = {idBase + kOff, idBase + kOff + 1ULL, tileL, 0, kTW, kTH};
                    job.host.alphaData = reinterpret_cast<uint8_t*>(stA.data());
                    job.host.alphaPitch = int32_t(kTW * sizeof(uint16_t));
                    job.host.colorData = reinterpret_cast<uint8_t*>(stC.data());
                    job.host.colorPitch = int32_t(kTW * 4u * sizeof(uint16_t));
                    job.hasUnderlay = true;
                    job.underlayKey = {idBase + kOff + 2ULL, tileL, 0, kTW, kTH};
                    job.underlayHost.alphaData = uA.data(); job.underlayHost.alphaPitch = int32_t(kTW);
                    job.underlayHost.colorData = uC.data(); job.underlayHost.colorPitch = int32_t(kTW * 4u);
                    job.underlayHost.colorStep = 4; job.underlayHost.gen = 1u;
                    auto& d = job.desc;
                    d.clipX = clipX; d.clipY = 0; d.width = w; d.height = kTH;
                    d.tipW = 1u; d.tipH = 1u; d.clampX = 1u; d.clampY = 1u;
                    d.inkDensity = 32768u; d.targetAlpha = 32768u; d.tipMode = 1u;
                    d.mainR8 = 250u; d.mainG8 = 240u; d.mainB8 = 20u; // Bright Yellow FG (catches any FG leak!)
                    d.samplerEnabled = 0u;
                    d.colorMixPaintMode = 1u;
                    d.colorMixExtraFlags = 2u | 8u;
                    d.colorMixPad = 32768u;
                    d.colorMixGradOriginX = float(cx); d.colorMixGradOriginY = 32.0f;
                    d.colorMixHybridFlags = 1u | ((step == 0) ? 2u : 0u);
                    d.colorMixResHalfSpan = 32.0f; d.colorMixResHalfH = 32.0f;
                    d.colorMixResBasisUx = 1.0f; d.colorMixResBasisUy = 0.0f;
                    d.colorMixResKpRgb = (step == 0) ? 1.0f : 0.65f;
                    d.colorMixResKpA   = (step == 0) ? 1.0f : 0.65f;
                    d.colorMixResDiffW = (step == 0) ? 0.0f : 0.35f;
                    d.colorMixResKLoad = 0.08f; // low FG load so any erroneous FG seed stands out hugely!
                    d.colorMixResKDilute = 1.0f;
                    d.colorMixResBlending = 0.85f;
                    d.colorMixResMaxAlpha = 1.0f;
                    return job;
                };
                SingleTileWetM2 j0 = makeHalf(0, 10ULL, stA0, outC0, uA0, uC0, dabL, uint32_t(64 - dabL));
                SingleTileWetM2 j1 = makeHalf(64, 20ULL, stA1, outC1, uA1, uC1, 64, uint32_t(dabR - 64));
                dev.SubmitWetM2Tiles({j0, j1}, nullptr, forceUnmerged);
            }
            dev.FlushAllDirtyAndEvict();
        };

        std::vector<uint16_t> mergedC0, mergedC1, unmergedC0, unmergedC1;
        runSeam(false, 0xAC10000ULL, mergedC0, mergedC1);
        runSeam(true,  0xAC20000ULL, unmergedC0, unmergedC1);

        // Compare seam pixels (Tile0 x=63, y=32) and (Tile1 x=0, y=32), plus max error across seam strip x in [56..63] / [0..7]
        const size_t iLeft  = (size_t(32) * kTW + 63u) * 4u;
        const size_t iRight = (size_t(32) * kTW + 0u) * 4u;
        int maxParityErr = 0;
        for (uint32_t x = 56u; x < 64u; ++x) {
            const size_t idx = (size_t(32) * kTW + x) * 4u;
            for (int c = 0; c < 3; ++c) maxParityErr = (std::max)(maxParityErr, AbsDiff(mergedC0[idx + c], unmergedC0[idx + c]));
        }
        for (uint32_t x = 0u; x < 8u; ++x) {
            const size_t idx = (size_t(32) * kTW + x) * 4u;
            for (int c = 0; c < 3; ++c) maxParityErr = (std::max)(maxParityErr, AbsDiff(mergedC1[idx + c], unmergedC1[idx + c]));
        }
        const int seamJumpG = AbsDiff(unmergedC0[iLeft + 1u], unmergedC1[iRight + 1u]);
        const int seamJumpR = AbsDiff(unmergedC0[iLeft + 2u], unmergedC1[iRight + 2u]);
        const uint16_t leftG = unmergedC0[iLeft + 1u], rightG = unmergedC1[iRight + 1u];
        if (!(maxParityErr <= 256 && seamJumpG <= 200 && seamJumpR <= 1200 && leftG < 20000u && rightG < 20000u)) {
            std::printf("[FAIL] P1-2 Unmerged 2-Pass Seam: maxParityErr=%d seamJump(R=%d,G=%d) G=(%u,%u)\n",
                        maxParityErr, seamJumpR, seamJumpG, leftG, rightG);
            return false;
        }
        std::printf("[PASS] P1-2 Unmerged 2-Pass Multi-Tile Seam (vs merged maxErr=%d/65535, seamJump R=%d G=%d, G=%u/%u)\n",
                    maxParityErr, seamJumpR, seamJumpG, leftG, rightG);
    }

    // 12d (P1-3): Sub-Texel Reservoir Coalescing (colorMixResFlags bit0):
    //   Dab 0 updates reservoir (dispatches=1, skips=0); 3 sub-texel dabs skip reservoir update
    //   (dispatches=1, skips=3); Dab 4 moves onto Red with resFlags=0 -> dispatches=2 & paints Red!
    {
        constexpr uint32_t kW = 128u, kH = 64u;
        std::vector<uint32_t> tip(1, 0x000000FFu);
        dev.BindTip(0x52E5D001ULL, 1u, 1u, tip);
        std::vector<uint16_t> stA(kW * kH, 0u);
        std::vector<uint16_t> stC(kW * kH * 4u, 0u);
        std::vector<uint8_t>  uA(kW * kH, 255u);
        std::vector<uint8_t>  uC(kW * kH * 4u, 0u);
        for (uint32_t y = 0; y < kH; ++y) {
            for (uint32_t x = 0; x < kW; ++x) {
                const size_t i = (size_t(y) * kW + x) * 4u;
                if (x < 64u) { // Left: Blue
                    uC[i + 0u] = 230u; uC[i + 1u] = 40u; uC[i + 2u] = 20u; uC[i + 3u] = 255u;
                } else {       // Right: Red
                    uC[i + 0u] = 20u;  uC[i + 1u] = 40u; uC[i + 2u] = 230u; uC[i + 3u] = 255u;
                }
            }
        }
        dev.ResetStats();
        dev.ResetColorMixReservoir();
        auto submitCoal = [&](int32_t clipX, float cx, uint8_t fgR, uint8_t fgB, bool isFirst, uint32_t resFlags) {
            SingleTileWetM2 job{};
            job.key = {0xAD10001ULL, 0xAD10002ULL, 0, 0, kW, kH};
            job.host.alphaData = reinterpret_cast<uint8_t*>(stA.data());
            job.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
            job.host.colorData = reinterpret_cast<uint8_t*>(stC.data());
            job.host.colorPitch = int32_t(kW * 4u * sizeof(uint16_t));
            job.hasUnderlay = true;
            job.underlayKey = {0xAD10003ULL, 0, 0, kW, kH};
            job.underlayHost.alphaData = uA.data(); job.underlayHost.alphaPitch = int32_t(kW);
            job.underlayHost.colorData = uC.data(); job.underlayHost.colorPitch = int32_t(kW * 4u);
            job.underlayHost.colorStep = 4; job.underlayHost.gen = 1u;
            auto& d = job.desc;
            d.clipX = clipX; d.clipY = 16; d.width = 32u; d.height = 32u;
            d.tipW = 1u; d.tipH = 1u; d.clampX = 1u; d.clampY = 1u;
            d.inkDensity = 16384u; d.targetAlpha = 32768u; d.tipMode = 1u;
            d.mainR8 = fgR; d.mainG8 = 40u; d.mainB8 = fgB;
            d.samplerEnabled = 0u;
            d.colorMixPaintMode = 1u;
            d.colorMixExtraFlags = 2u | 8u;
            d.colorMixPad = 32768u;
            d.colorMixGradOriginX = cx; d.colorMixGradOriginY = 32.0f;
            d.colorMixHybridFlags = 1u | (isFirst ? 2u : 0u);
            d.colorMixResHalfSpan = 16.0f; d.colorMixResHalfH = 16.0f;
            d.colorMixResBasisUx = 1.0f; d.colorMixResBasisUy = 0.0f;
            d.colorMixResFlags = resFlags;
            d.colorMixResKpRgb = isFirst ? 1.0f : 0.85f; // large 2.0D move refreshes 85% of reservoir
            d.colorMixResKpA   = isFirst ? 1.0f : 0.85f;
            d.colorMixResDiffW = isFirst ? 0.0f : 0.10f;
            d.colorMixResKLoad = 0.50f; d.colorMixResKDilute = 1.0f; d.colorMixResBlending = 0.50f; d.colorMixResMaxAlpha = 1.0f;
            dev.SubmitWetM2Tiles({job}, nullptr);
        };
        submitCoal(16, 32.0f, 20u, 230u, true,  0u); // Dab 0: full reservoir init on Blue
        submitCoal(16, 32.2f, 20u, 230u, false, 1u); // Dab 1: sub-texel coalesced skip #1
        submitCoal(16, 32.4f, 20u, 230u, false, 1u); // Dab 2: sub-texel coalesced skip #2
        submitCoal(16, 32.5f, 20u, 230u, false, 1u); // Dab 3: sub-texel coalesced skip #3
        const auto midStats = dev.Stats();
        // Dab 4: Large move onto Red zone + FG switched to Red -> refresh reservoir!
        submitCoal(80, 96.0f, 235u, 20u, false, 0u);
        dev.FlushAllDirtyAndEvict();
        const auto endStats = dev.Stats();

        const size_t iBlue = (size_t(32) * kW + 32u) * 4u;
        const size_t iRed  = (size_t(32) * kW + 96u) * 4u;
        if (!(midStats.colorMixReservoirDispatches == 1u && midStats.colorMixReservoirCoalescedSkips == 3u &&
              endStats.colorMixReservoirDispatches == 2u && endStats.colorMixReservoirCoalescedSkips == 3u &&
              stA[size_t(32) * kW + 32u] > 28000u &&
              stC[iBlue + 0u] > stC[iBlue + 2u] + 20000u &&
              stC[iRed + 2u] > stC[iRed + 0u] + 15000u)) {
            std::printf("[FAIL] P1-3 SubTexelCoalescing: mid(d=%llu,s=%llu) end(d=%llu,s=%llu) blue=(R%u,B%u,A%u) red=(R%u,B%u)\n",
                        (unsigned long long)midStats.colorMixReservoirDispatches,
                        (unsigned long long)midStats.colorMixReservoirCoalescedSkips,
                        (unsigned long long)endStats.colorMixReservoirDispatches,
                        (unsigned long long)endStats.colorMixReservoirCoalescedSkips,
                        stC[iBlue + 2u], stC[iBlue + 0u], stA[size_t(32) * kW + 32u],
                        stC[iRed + 2u], stC[iRed + 0u]);
            return false;
        }
        std::printf("[PASS] P1-3 SubTexelCoalescing (dispatches 1->2, coalescedSkips=3, blueB=%u -> refresh redR=%u)\n",
                    stC[iBlue + 0u], stC[iRed + 2u]);
    }

    // 12e (P2-1): Global-Coordinate IGN 16->8 Dither Phase Continuity Across Adjacent Tiles:
    //   Two 32x32 tiles at tileL=0 and tileL=32 with identical uniform mid-step 40*257+128 must
    //   NOT produce repeating identical 32x32 dither tiles!
    {
        constexpr uint32_t kD = 32u;
        std::vector<uint16_t> wetA(size_t(kD) * kD, 32768u);
        std::vector<uint16_t> wetC(size_t(kD) * kD * 4u, 0u);
        const uint16_t midV = static_cast<uint16_t>(40u * 257u + 128u);
        for (uint32_t i = 0; i < kD * kD; ++i) {
            wetC[i * 4u + 0u] = midV; wetC[i * 4u + 1u] = midV; wetC[i * 4u + 2u] = midV;
        }
        std::vector<uint32_t> tip(1, 0x000000FFu);
        dev.BindTip(0x52E5E001ULL, 1u, 1u, tip);
        auto uploadWet = [&](int32_t tileL, uint64_t idBase) -> TileKey {
            SingleTileWetM2 u{};
            u.key = {idBase, idBase + 1ULL, tileL, 0, kD, kD};
            u.host.alphaData = reinterpret_cast<uint8_t*>(wetA.data());
            u.host.alphaPitch = int32_t(kD * sizeof(uint16_t));
            u.host.colorData = reinterpret_cast<uint8_t*>(wetC.data());
            u.host.colorPitch = int32_t(kD * 4u * sizeof(uint16_t));
            u.desc.width = 1u; u.desc.height = 1u; u.desc.tipW = 1u; u.desc.tipH = 1u;
            u.desc.inkDensity = 32768u; u.desc.targetAlpha = 32768u; u.desc.tipMode = 1u;
            u.desc.colorPickupOnly = 1u;
            dev.SubmitWetM2Tiles({u}, nullptr);
            return u.key;
        };
        const TileKey k0 = uploadWet(0,  0xAE10000ULL);
        const TileKey k1 = uploadWet(32, 0xAE20000ULL);

        std::vector<uint8_t> dA0(kD * kD, 0u), dC0(kD * kD * 4u, 0u);
        std::vector<uint8_t> dA1(kD * kD, 0u), dC1(kD * kD * 4u, 0u);
        std::vector<uint8_t> emptyMask;
        StrokeCompositeParams p{};
        p.blendMode = 0u; p.opacity = 32768u; p.alphaWriteEnabled = 1u;
        p.usePerPixelStrokeColor = 1u; p.useWetPoolM2Stroke = 1u; p.enableWetM2Dither = 1u;
        StrokeCompositeTileInput in0{}, in1{};
        in0.wetStrokeKey = k0; in0.subW = kD; in0.subH = kD;
        in0.destAlphaData = dA0.data(); in0.destAlphaPitch = int32_t(kD);
        in0.destColorData = dC0.data(); in0.destColorPitch = int32_t(kD * 4u);
        in1.wetStrokeKey = k1; in1.subW = kD; in1.subH = kD;
        in1.destAlphaData = dA1.data(); in1.destAlphaPitch = int32_t(kD);
        in1.destColorData = dC1.data(); in1.destColorPitch = int32_t(kD * 4u);
        if (!dev.SubmitStrokeToLayerComposite(p, {in0, in1}, emptyMask, false, nullptr)) {
            std::printf("[FAIL] P2-1 GlobalIGN composite refused\n");
            return false;
        }
        dev.FlushAllDirtyAndEvict();

        uint32_t diffPixels = 0u;
        for (uint32_t i = 0; i < kD * kD; ++i) {
            if (dC0[i * 4u + 2u] != dC1[i * 4u + 2u]) ++diffPixels;
        }
        if (diffPixels < 300u) {
            std::printf("[FAIL] P2-1 GlobalIGN tile phase reset! diffPixels=%u/1024\n", diffPixels);
            return false;
        }
        std::printf("[PASS] P2-1 Global-Coord IGN Dither Phase Continuous Across Tiles (diffPixels=%u/1024)\n", diffPixels);
    }
    return true;
}

// =============================================================================
// STEP 13: Phase 2 (Channel A) Analytic Circle / Rotated Ellipse (tipMode == 3)
//          + 1D Radial Softness/Defocus LUT + Scheme 2 2D Pigment Reservoir
// =============================================================================
bool TestPhase2AnalyticCircleAndEllipseRes2D(VramDabDevice& dev) {
    // 13a: Hard circle, Analytic AA circle, and 1D Radial Defocus LUT (FillColorMixSoftCircleLut16)
    {
        constexpr uint32_t kW = 64u, kH = 64u;
        std::vector<uint32_t> dummyTip(1, 255u);
        dev.BindTip(0xC1EC1E0000000010ULL, 1u, 1u, dummyTip);

        auto runCircleCoverage = [&](float aaWidth, bool useLut, uint32_t defocusPct,
                                     std::vector<uint16_t>& outA, uint64_t idBase) {
            outA.assign(size_t(kW) * kH, 0u);
            std::vector<uint16_t> outC(size_t(kW) * kH * 4u, 0u);
            uint32_t tipW = 1u;
            if (useLut) {
                constexpr int32_t kDim = 256;
                std::vector<uint16_t> quadLut(size_t(kDim) * kDim, 0u);
                ColorMixMath::FillColorMixSoftCircleLut16(quadLut.data(), kDim, defocusPct);
                std::vector<uint32_t> lut1d(size_t(kDim) + 1u, 0u);
                for (int32_t i = 0; i < kDim; ++i) lut1d[size_t(i)] = quadLut[size_t(i)];
                lut1d[size_t(kDim)] = 0u;
                dev.BindTip(0xC1EC1E0000000020ULL + defocusPct, uint32_t(kDim + 1), 1u, lut1d);
                tipW = uint32_t(kDim + 1);
            } else {
                dev.BindTip(0xC1EC1E0000000010ULL, 1u, 1u, dummyTip);
            }
            SingleTileWetM2 job{};
            job.key = {idBase, idBase + 1ULL, 0, 0, kW, kH};
            job.host.alphaData = reinterpret_cast<uint8_t*>(outA.data());
            job.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
            job.host.colorData = reinterpret_cast<uint8_t*>(outC.data());
            job.host.colorPitch = int32_t(kW * 4u * sizeof(uint16_t));
            auto& d = job.desc;
            d.clipX = 0; d.clipY = 0; d.width = kW; d.height = kH;
            d.tipW = tipW; d.tipH = 1u; d.clampX = 1u; d.clampY = 1u;
            d.inkDensity = 32768u; d.targetAlpha = 32768u;
            d.tipMode = 3u;
            d.mainR8 = 220u; d.mainG8 = 60u; d.mainB8 = 40u;
            d.circleCx = 31.5f; d.circleCy = 31.5f;
            d.circleRx = 20.0f; d.circleRy = 20.0f;
            d.circleCosA = 1.0f; d.circleSinA = 0.0f;
            d.circleAaWidth = aaWidth;
            d.circleFlags = useLut ? 1u : 0u;
            dev.SubmitWetM2Tiles({job}, nullptr);
            dev.FlushAllDirtyAndEvict();
        };

        std::vector<uint16_t> hardA, aaA, softA;
        runCircleCoverage(0.0f, false, 0u,  hardA, 0xC100000ULL);
        runCircleCoverage(2.0f, false, 0u,  aaA,   0xC110000ULL);
        runCircleCoverage(1.5f, true,  50u, softA, 0xC120000ULL);

        // Center (32, 32): r=0.707 -> full 32768 for all three!
        // Outside (55, 32): r=23.5 -> 0 for all three!
        // Near edge (50, 32): dist=18.507, R-dist=1.493 -> Hard=32768, AA(w=2.0) ~= 24464!
        // Soft defocus 50% mid-radius (46, 32): dist=14.509 (rNorm=0.725) -> strictly 0 < softA < 32768!
        const uint16_t cHard = hardA[32u * kW + 32u];
        const uint16_t oHard = hardA[32u * kW + 55u];
        const uint16_t eHard = hardA[32u * kW + 50u];
        const uint16_t eAa   = aaA[32u * kW + 50u];
        const uint16_t cSoft = softA[32u * kW + 32u];
        const uint16_t mSoft = softA[32u * kW + 46u];
        const uint16_t oSoft = softA[32u * kW + 55u];
        if (!(cHard == 32768u && oHard == 0u && eHard == 32768u &&
              eAa > 20000u && eAa < 28000u &&
              cSoft == 32768u && mSoft > 2000u && mSoft < 30000u && oSoft == 0u)) {
            std::printf("[FAIL] 13a Analytic Circle/LUT: hard(c=%u,e=%u,o=%u) aa(e=%u) soft(c=%u,m=%u,o=%u)\n",
                        cHard, eHard, oHard, eAa, cSoft, mSoft, oSoft);
            return false;
        }
        std::printf("[PASS] 13a Analytic Circle Hard/AA/RadialLUT (hard=%u, aaEdge=%u, defocus50Mid=%u, outside=%u)\n",
                    eHard, eAa, mSoft, oHard);
    }

    // 13b: Analytic Circle & 45-deg Rotated 4:1 Ellipse on Scheme 2 2D Bristle Pigment Reservoir!
    {
        constexpr uint32_t kW = 128u, kH = 128u;
        std::vector<uint32_t> dummyTip(1, 255u);
        dev.BindTip(0xC1EC1E0000000030ULL, 1u, 1u, dummyTip);
        std::vector<uint16_t> stA(size_t(kW) * kH, 0u);
        std::vector<uint16_t> stC(size_t(kW) * kH * 4u, 0u);
        std::vector<uint8_t>  uA(size_t(kW) * kH, 255u);
        std::vector<uint8_t>  uC(size_t(kW) * kH * 4u, 0u);
        for (uint32_t y = 0; y < kH; ++y) {
            for (uint32_t x = 0; x < kW; ++x) {
                const size_t i = (size_t(y) * kW + x) * 4u;
                if (x < 48u) {
                    if (y < 64u) { // Top-left: Pure Red
                        uC[i + 0u] = 15u; uC[i + 1u] = 20u; uC[i + 2u] = 240u; uC[i + 3u] = 255u;
                    } else {       // Bottom-left: Pure Blue
                        uC[i + 0u] = 240u; uC[i + 1u] = 20u; uC[i + 2u] = 15u; uC[i + 3u] = 255u;
                    }
                } else {           // Right: White
                    uC[i + 0u] = 250u; uC[i + 1u] = 250u; uC[i + 2u] = 250u; uC[i + 3u] = 255u;
                }
            }
        }
        dev.ResetStats();
        dev.ResetColorMixReservoir();
        for (int step = 0; step < 8; ++step) {
            const float cx = 28.0f + float(step) * 8.0f;
            const float cy = 63.5f;
            SingleTileWetM2 job{};
            job.key = {0xC130001ULL, 0xC130002ULL, 0, 0, kW, kH};
            job.host.alphaData = reinterpret_cast<uint8_t*>(stA.data());
            job.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
            job.host.colorData = reinterpret_cast<uint8_t*>(stC.data());
            job.host.colorPitch = int32_t(kW * 4u * sizeof(uint16_t));
            job.hasUnderlay = true;
            job.underlayKey = {0xC130003ULL, 0, 0, kW, kH};
            job.underlayHost.alphaData = uA.data(); job.underlayHost.alphaPitch = int32_t(kW);
            job.underlayHost.colorData = uC.data(); job.underlayHost.colorPitch = int32_t(kW * 4u);
            job.underlayHost.colorStep = 4; job.underlayHost.gen = 1u;
            auto& d = job.desc;
            d.clipX = 0; d.clipY = 0; d.width = kW; d.height = kH;
            d.tipW = 1u; d.tipH = 1u; d.clampX = 1u; d.clampY = 1u;
            d.inkDensity = 32768u; d.targetAlpha = 32768u; d.tipMode = 3u;
            d.mainR8 = 240u; d.mainG8 = 240u; d.mainB8 = 240u;
            d.samplerEnabled = 0u;
            d.colorMixPaintMode = 1u;
            d.colorMixExtraFlags = 2u | 8u;
            d.colorMixPad = 32768u;
            d.colorMixGradOriginX = cx; d.colorMixGradOriginY = cy;
            d.colorMixHybridFlags = 1u | ((step == 0) ? 2u : 0u);
            d.colorMixResHalfSpan = 24.0f; d.colorMixResHalfH = 24.0f;
            d.colorMixResBasisUx = 1.0f; d.colorMixResBasisUy = 0.0f;
            d.colorMixResKpRgb = (step == 0) ? 1.0f : 0.12f;
            d.colorMixResKpA   = (step == 0) ? 1.0f : 0.12f;
            d.colorMixResDiffW = 0.0f;
            d.colorMixResKLoad = 0.10f; d.colorMixResKDilute = 1.0f; d.colorMixResBlending = 0.85f; d.colorMixResMaxAlpha = 1.0f;
            d.circleCx = cx; d.circleCy = cy;
            d.circleRx = 24.0f; d.circleRy = 24.0f;
            d.circleCosA = 1.0f; d.circleSinA = 0.0f;
            d.circleAaWidth = 1.5f;
            d.circleFlags = 0u;
            dev.SubmitWetM2Tiles({job}, nullptr);
        }
        dev.FlushAllDirtyAndEvict();
        const auto stats = dev.Stats();
        // At x=80 (over White zone!), top bristle (y=50) must carry Red streak while bottom bristle (y=77) carries Blue!
        const size_t iTop = (size_t(50) * kW + 80u) * 4u;
        const size_t iBot = (size_t(77) * kW + 80u) * 4u;
        const uint16_t topR = stC[iTop + 2u], topB = stC[iTop + 0u];
        const uint16_t botR = stC[iBot + 2u], botB = stC[iBot + 0u];
        if (!(stats.wetM2SamplerBytesRead == 0u && stats.runtimeShaderCompiles == 0u &&
              topR > topB + 15000u && botB > botR + 15000u)) {
            std::printf("[FAIL] 13b Circle Res2D Dual-Streak: top(R=%u,B=%u) bot(R=%u,B=%u) sampB=%llu rtC=%llu\n",
                        topR, topB, botR, botB,
                        (unsigned long long)stats.wetM2SamplerBytesRead,
                        (unsigned long long)stats.runtimeShaderCompiles);
            return false;
        }

        // 45-deg rotated 4:1 flat ellipse (rx=8 along (+cos,+sin), ry=32 along (-sin,+cos))
        std::vector<uint16_t> eA(size_t(kW) * kH, 0u);
        std::vector<uint16_t> eC(size_t(kW) * kH * 4u, 0u);
        SingleTileWetM2 ej{};
        ej.key = {0xC140001ULL, 0xC140002ULL, 0, 0, kW, kH};
        ej.host.alphaData = reinterpret_cast<uint8_t*>(eA.data());
        ej.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
        ej.host.colorData = reinterpret_cast<uint8_t*>(eC.data());
        ej.host.colorPitch = int32_t(kW * 4u * sizeof(uint16_t));
        auto& ed = ej.desc;
        ed.clipX = 0; ed.clipY = 0; ed.width = kW; ed.height = kH;
        ed.tipW = 1u; ed.tipH = 1u; ed.clampX = 1u; ed.clampY = 1u;
        ed.inkDensity = 32768u; ed.targetAlpha = 32768u; ed.tipMode = 3u;
        ed.mainR8 = 200u; ed.mainG8 = 100u; ed.mainB8 = 50u;
        ed.circleCx = 64.0f; ed.circleCy = 64.0f;
        ed.circleRx = 8.0f;  ed.circleRy = 32.0f;
        ed.circleCosA = 0.70710678f; ed.circleSinA = 0.70710678f;
        ed.circleAaWidth = 1.5f;
        dev.SubmitWetM2Tiles({ej}, nullptr);
        dev.FlushAllDirtyAndEvict();
        // Major axis (-sin, +cos) = (-0.707, +0.707) -> point (64-18, 64+18) = (46, 82) MUST be solid 32768!
        // Minor axis (+cos, +sin) = (+0.707, +0.707) -> point (64+18, 64+18) = (82, 82) is 25.5px > rx=8 -> MUST be 0!
        const uint16_t majA = eA[82u * kW + 46u];
        const uint16_t minA = eA[82u * kW + 82u];
        if (!(majA == 32768u && minA == 0u)) {
            std::printf("[FAIL] 13b Rotated 4:1 Ellipse: major(46,82)=%u minor(82,82)=%u\n", majA, minA);
            return false;
        }
        std::printf("[PASS] 13b Circle+RotatedEllipse Res2D (topRed R=%u/B=%u, botBlue R=%u/B=%u, 45deg4:1 maj=%u/min=%u, 0B readback, 0 rtCompile)\n",
                    topR, topB, botR, botB, majA, minA);
    }
    return true;
}

bool TestPhase21SharedUnderlayAndLut32Parity(VramDabDevice& dev) {
    // 14a: P0-1 Shared BaseLayer gen=1u across SubmitWetM2 -> CompositeStrokeToLayer -> Async SubmitWetM2!
    {
        constexpr uint32_t kW = 64u, kH = 64u;
        std::vector<uint32_t> tip1(1, 255u);
        dev.BindTip(0x14A00001ULL, 1u, 1u, tip1);
        std::vector<uint32_t> paper1(1, 128u);
        dev.BindPaper(0x14A00002ULL, 1u, 1u, paper1);

        std::vector<uint16_t> stA(size_t(kW) * kH, 0u);
        std::vector<uint16_t> stC(size_t(kW) * kH * 4u, 0u);
        std::vector<uint8_t>  bA(size_t(kW) * kH, 255u);
        std::vector<uint8_t>  bC(size_t(kW) * kH * 4u, 0u);
        std::vector<uint8_t>  dA(size_t(kW) * kH, 255u);
        std::vector<uint8_t>  dC(size_t(kW) * kH * 4u, 0u);
        for (size_t i = 0; i < size_t(kW) * kH; ++i) {
            bC[i * 4u + 0u] = 240u; bC[i * 4u + 1u] = 20u; bC[i * 4u + 2u] = 15u; bC[i * 4u + 3u] = 255u; // Pure Blue
            dC[i * 4u + 0u] = 240u; dC[i * 4u + 1u] = 20u; dC[i * 4u + 2u] = 15u; dC[i * 4u + 3u] = 255u;
        }

        dev.ResetStats();
        dev.ResetColorMixReservoir();
        auto makeWetJob = [&](int step, bool asyncClearHost) {
            SingleTileWetM2 j{};
            j.key = {0x14A10001ULL, 0x14A10002ULL, 0, 0, kW, kH};
            j.host.alphaData = reinterpret_cast<uint8_t*>(stA.data());
            j.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
            j.host.colorData = reinterpret_cast<uint8_t*>(stC.data());
            j.host.colorPitch = int32_t(kW * 4u * sizeof(uint16_t));
            j.host.wetBlock = 0x14A10003ULL; j.host.alphaBlock = 0x14A10004ULL;
            j.hasUnderlay = true;
            j.underlayKey = {0x14A10005ULL, 0, 0, kW, kH};
            j.underlayHost.alphaData = asyncClearHost ? nullptr : bA.data();
            j.underlayHost.alphaPitch = int32_t(kW);
            j.underlayHost.colorData = asyncClearHost ? nullptr : bC.data();
            j.underlayHost.colorPitch = int32_t(kW * 4u);
            j.underlayHost.colorStep = 4;
            j.underlayHost.pagedBlock = 0x14A10006ULL;
            j.underlayHost.gen = 1u;
            auto& d = j.desc;
            d.clipX = 0; d.clipY = 0; d.width = kW; d.height = kH;
            d.tipW = 1u; d.tipH = 1u; d.clampX = 1u; d.clampY = 1u;
            d.inkDensity = 32768u; d.targetAlpha = 32768u; d.tipMode = 3u;
            d.mainR8 = 240u; d.mainG8 = 20u; d.mainB8 = 15u; // Pure Red FG
            d.colorMixPaintMode = 1u; d.colorMixExtraFlags = 2u | 8u; d.colorMixPad = 32768u;
            const float cx = 20.0f + float(step) * 8.0f;
            d.colorMixGradOriginX = cx; d.colorMixGradOriginY = 32.0f;
            d.colorMixHybridFlags = 1u | ((step == 0) ? 2u : 0u);
            d.colorMixResHalfSpan = 16.0f; d.colorMixResHalfH = 16.0f;
            d.colorMixResBasisUx = 1.0f; d.colorMixResBasisUy = 0.0f;
            d.colorMixResKpRgb = (step == 0) ? 1.0f : 0.20f;
            d.colorMixResKpA   = (step == 0) ? 1.0f : 0.20f;
            d.colorMixResKLoad = 0.15f; d.colorMixResKDilute = 1.0f; d.colorMixResBlending = 0.80f; d.colorMixResMaxAlpha = 1.0f;
            d.circleCx = cx; d.circleCy = 32.0f; d.circleRx = 16.0f; d.circleRy = 16.0f;
            d.circleCosA = 1.0f; d.circleSinA = 0.0f; d.circleAaWidth = 1.5f;
            return j;
        };

        // 1. Sync Dab 0 uploads BaseLayer (gen=1u)
        dev.SubmitWetM2Tiles({makeWetJob(0, false)}, nullptr);
        // 2. GPU StrokeToLayer reuses exact BaseLayer slot (gen=1u -> 0 base upload!)
        StrokeCompositeParams cp{};
        cp.blendMode = 0u; cp.opacity = 32768u; cp.alphaWriteEnabled = 1u;
        cp.usePerPixelStrokeColor = 1u; cp.useWetPoolM2Stroke = 1u;
        StrokeCompositeTileInput ci{};
        ci.wetStrokeKey = {0x14A10001ULL, 0x14A10002ULL, 0, 0, kW, kH};
        ci.subX0 = 0; ci.subY0 = 0; ci.subW = kW; ci.subH = kH;
        ci.hasBase = true;
        ci.baseKey = {0x14A10005ULL, 0, 0, kW, kH};
        ci.baseHost.alphaData = bA.data(); ci.baseHost.alphaPitch = int32_t(kW);
        ci.baseHost.colorData = bC.data(); ci.baseHost.colorPitch = int32_t(kW * 4u);
        ci.baseHost.colorStep = 4; ci.baseHost.pagedBlock = 0x14A10006ULL; ci.baseHost.gen = 1u;
        ci.destAlphaData = dA.data(); ci.destAlphaPitch = int32_t(kW);
        ci.destColorData = dC.data(); ci.destColorPitch = int32_t(kW * 4u);
        ci.destPagedBlock = 0x14A10007ULL;
        if (!dev.SubmitStrokeToLayerComposite(cp, {ci}, {}, false, nullptr)) {
            std::printf("[FAIL] 14a SubmitStrokeToLayerComposite failed!\n");
            return false;
        }
        // 3. Async Dabs 1..3 (host underlay ptrs nullptr!) MUST hit gen=1u slot with 0 misses and pick up Blue!
        for (int s = 1; s <= 3; ++s) {
            dev.SubmitWetM2Tiles({makeWetJob(s, true)}, nullptr);
        }
        dev.FlushAllDirtyAndEvict();
        const auto st = dev.Stats();
        const uint16_t pickedB = stC[(32u * kW + 44u) * 4u + 0u];
        if (!(st.wetM2UnderlayUploads == 1u &&
              st.strokeCompositeBaseUploads == 0u &&
              st.strokeCompositeBaseHits >= 1u &&
              st.wetM2UnderlayHits >= 3u &&
              st.wetM2AsyncUnderlayMisses == 0u &&
              pickedB > 15000u)) {
            std::printf("[FAIL] 14a Shared Underlay Gen=1u: ulUp=%llu baseUp=%llu baseHit=%llu ulHit=%llu asyncMiss=%llu pickedB=%u\n",
                        (unsigned long long)st.wetM2UnderlayUploads,
                        (unsigned long long)st.strokeCompositeBaseUploads,
                        (unsigned long long)st.strokeCompositeBaseHits,
                        (unsigned long long)st.wetM2UnderlayHits,
                        (unsigned long long)st.wetM2AsyncUnderlayMisses,
                        pickedB);
            return false;
        }
        std::printf("[PASS] 14a Shared BaseLayer Gen=1u (ulUp=1, baseUp=0, baseHit=%llu, ulHit=%llu, asyncMiss=0, asyncPickedB=%u)\n",
                    (unsigned long long)st.strokeCompositeBaseHits,
                    (unsigned long long)st.wetM2UnderlayHits, pickedB);
    }

    // 14b: tipMode=3 raw lut32 parity (CSP native mode!=0 >32768 bell-curve clipping + [0..32768] defocus LUT32 == LUT16 0-LSB)
    {
        constexpr uint32_t kW = 64u, kH = 64u, kDim = 64u;
        std::vector<uint32_t> lutCspNative(kDim + 1u, 0u);
        const double tHard = 0.6; // hardness ~ 0.69 -> scale = 32768 / 0.4 = 81920
        const double scale = 32768.0 / (1.0 - tHard);
        for (uint32_t i = 0; i < kDim; ++i) {
            const double r = double(i) / double(kDim);
            const double fBell = (r < 0.5) ? (1.0 - 2.0 * r * r) : (2.0 * (1.0 - r) * (1.0 - r));
            lutCspNative[i] = static_cast<uint32_t>(fBell * scale);
        }
        std::vector<uint16_t> lut16Buf(size_t(kDim) * kDim, 0u);
        ColorMix::FillColorMixSoftCircleLut16(lut16Buf.data(), int32_t(kDim), 50u);
        std::vector<uint32_t> lutDefocus16(kDim + 1u, 0u);
        std::vector<uint32_t> lutDefocus32Fixed(kDim + 1u, 0u);
        for (uint32_t i = 0; i < kDim; ++i) {
            lutDefocus16[i] = lut16Buf[i];
            lutDefocus32Fixed[i] = ColorMix::ComputeColorMixDefocusQ15(double(i) / double(kDim), 50u);
        }

        auto runLut = [&](uint64_t tipId, const std::vector<uint32_t>& lut, std::vector<uint16_t>& outA) {
            outA.assign(size_t(kW) * kH, 0u);
            std::vector<uint16_t> outC(size_t(kW) * kH * 4u, 0u);
            dev.BindTip(tipId, uint32_t(lut.size()), 1u, lut);
            SingleTileWetM2 j{};
            j.key = {tipId, tipId + 1u, 0, 0, kW, kH};
            j.host.alphaData = reinterpret_cast<uint8_t*>(outA.data());
            j.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
            j.host.colorData = reinterpret_cast<uint8_t*>(outC.data());
            j.host.colorPitch = int32_t(kW * 4u * sizeof(uint16_t));
            auto& d = j.desc;
            d.clipX = 0; d.clipY = 0; d.width = kW; d.height = kH;
            d.tipW = uint32_t(lut.size()); d.tipH = 1u; d.clampX = 1u; d.clampY = 1u;
            d.inkDensity = 32768u; d.targetAlpha = 32768u; d.tipMode = 3u;
            d.mainR8 = 255u; d.circleCx = 32.0f; d.circleCy = 32.0f;
            d.circleRx = 20.0f; d.circleRy = 20.0f; d.circleCosA = 1.0f; d.circleSinA = 0.0f;
            d.circleAaWidth = 0.0f; d.circleFlags = 1u;
            dev.SubmitWetM2Tiles({j}, nullptr);
            dev.FlushAllDirtyAndEvict();
        };

        std::vector<uint16_t> nativeA, def16A, def32A;
        runLut(0x14B00001ULL, lutCspNative, nativeA);
        runLut(0x14B00011ULL, lutDefocus16, def16A);
        runLut(0x14B00021ULL, lutDefocus32Fixed, def32A);
        // Native CSP mode!=0 with tHard=0.6: at r=0.5 (x=42, fBell=0.5, lut=40960>32768) MUST saturate to 32768;
        // at r=0.8 (x=48, fBell=0.08, lut=6553) MUST stay soft (~6553)!
        const uint16_t natCore = nativeA[32u * kW + 42u];
        const uint16_t natRim  = nativeA[32u * kW + 48u];
        if (!(natCore == 32768u && natRim > 5000u && natRim < 8500u && def16A == def32A)) {
            std::printf("[FAIL] 14b LUT32 parity: natCore=%u natRim=%u defMatch=%d\n",
                        natCore, natRim, int(def16A == def32A));
            return false;
        }
        std::printf("[PASS] 14b Raw LUT32 Native CSP mode!=0 HardCore=%u/Rim=%u + Fixed [0..32768] Defocus 0-LSB Match\n",
                    natCore, natRim);
    }

    // 14c: Whole-Footprint GPU 0-Readback bristle-carry (colorMixResFlags |= 4u | (wWake15 << 16), Dispatch(1,1,1))
    //      Zero underlay silhouette X-ray on straddling dab + smooth wWake exit carry onto blank!
    {
        constexpr uint32_t kW = 128u, kH = 64u;
        std::vector<uint32_t> dummyTip(1, 255u);
        dev.BindTip(0x14C00001ULL, 1u, 1u, dummyTip);
        std::vector<uint16_t> stA(size_t(kW) * kH, 0u);
        std::vector<uint16_t> stC(size_t(kW) * kH * 4u, 0u);
        std::vector<uint8_t>  uA(size_t(kW) * kH, 0u);
        std::vector<uint8_t>  uC(size_t(kW) * kH * 4u, 0u);
        // x < 64: opaque dark reddish-brown #291616; x >= 64: transparent blank
        for (uint32_t y = 0; y < kH; ++y) {
            for (uint32_t x = 0; x < 64u; ++x) {
                const size_t i = size_t(y) * kW + x;
                uA[i] = 255u;
                uC[i * 4u + 0u] = 0x16u; uC[i * 4u + 1u] = 0x16u; uC[i * 4u + 2u] = 0x29u; uC[i * 4u + 3u] = 255u;
            }
        }

        dev.ResetStats();
        dev.ResetColorMixReservoir();
        auto makeWfJob = [&](float cx, bool first, uint32_t wake15, float kp) {
            SingleTileWetM2 j{};
            j.key = {0x14C10001ULL, 0x14C10002ULL, 0, 0, kW, kH};
            j.host.alphaData = reinterpret_cast<uint8_t*>(stA.data());
            j.host.alphaPitch = int32_t(kW * sizeof(uint16_t));
            j.host.colorData = reinterpret_cast<uint8_t*>(stC.data());
            j.host.colorPitch = int32_t(kW * 4u * sizeof(uint16_t));
            j.hasUnderlay = true;
            j.underlayKey = {0x14C10003ULL, 0, 0, kW, kH};
            j.underlayHost.alphaData = uA.data(); j.underlayHost.alphaPitch = int32_t(kW);
            j.underlayHost.colorData = uC.data(); j.underlayHost.colorPitch = int32_t(kW * 4u);
            j.underlayHost.colorStep = 4; j.underlayHost.gen = 1u;
            auto& d = j.desc;
            d.clipX = 0; d.clipY = 0; d.width = kW; d.height = kH;
            d.tipW = 1u; d.tipH = 1u; d.clampX = 1u; d.clampY = 1u;
            d.inkDensity = 32768u; d.targetAlpha = 32768u; d.tipMode = 3u;
            d.mainR8 = 0x91u; d.mainG8 = 0xA1u; d.mainB8 = 0x71u;
            d.colorMixPaintMode = 1u; // Vivid
            d.colorMixExtraFlags = 2u | 8u;
            d.colorMixPad = 32768u; // stW15=0 (straight stroke), outA=32768
            d.colorMixGradOriginX = cx; d.colorMixGradOriginY = 32.0f;
            d.colorMixHybridFlags = 1u | (first ? 2u : 0u);
            d.colorMixResHalfSpan = 20.0f; d.colorMixResHalfH = 20.0f;
            d.colorMixResBasisUx = 1.0f; d.colorMixResBasisUy = 0.0f;
            d.colorMixResKpRgb = kp; d.colorMixResKpA = kp;
            d.colorMixResKLoad = 0.33f; d.colorMixResKDilute = 1.0f; d.colorMixResBlending = 0.50f; d.colorMixResMaxAlpha = 1.0f;
            d.colorMixResFlags = 4u | ((wake15 & 0xFFFFu) << 16); // wholeFootprint + wWake15!
            d.circleCx = cx; d.circleCy = 32.0f; d.circleRx = 20.0f; d.circleRy = 20.0f;
            d.circleCosA = 1.0f; d.circleSinA = 0.0f; d.circleAaWidth = 1.5f;
            return j;
        };

        // Dab 0 straddling x=64 (brown/blank edge), Dab 1 fully on blank at x=104 with wWake=0.675
        dev.SubmitWetM2Tiles({makeWfJob(64.0f, true, 0u, 1.0f)}, nullptr);
        dev.SubmitWetM2Tiles({makeWfJob(104.0f, false, 22118u, 0.55f)}, nullptr);
        dev.FlushAllDirtyAndEvict();
        const auto st = dev.Stats();

        const size_t iLeft  = (32u * kW + 56u) * 4u; // over brown inside Dab 0
        const size_t iRight = (32u * kW + 72u) * 4u; // over blank inside Dab 0
        const size_t iBlank = (32u * kW + 104u) * 4u; // Dab 1 fully over blank
        const uint32_t gL = (stC[iLeft + 1u] + 128u) / 257u;
        const uint32_t gR = (stC[iRight + 1u] + 128u) / 257u;
        const uint32_t rL = (stC[iLeft + 2u] + 128u) / 257u;
        const uint32_t rR = (stC[iRight + 2u] + 128u) / 257u;
        const uint32_t gBlank = (stC[iBlank + 1u] + 128u) / 257u;
        if (!(st.runtimeShaderCompiles == 0u && st.wetM2SamplerBytesRead == 0u &&
              rL == rR && gL == gR && gL < 0x80u && gBlank < 0x88u && gBlank > gL)) {
            std::printf("[FAIL] 14c WholeFootprint Anti-Xray: L=(%u,%u) R=(%u,%u) blankG=%u rtC=%llu sampB=%llu\n",
                        rL, gL, rR, gR, gBlank,
                        (unsigned long long)st.runtimeShaderCompiles,
                        (unsigned long long)st.wetM2SamplerBytesRead);
            return false;
        }
        std::printf("[PASS] 14c WholeFootprint GPU 0-Readback Anti-Xray (straddle L=R=(%u,%u) 0-LSB uniform, wWake blankG=%u, rtCompile=0, 0B readback)\n",
                    rL, gL, gBlank);
    }
    return true;
}

} // namespace

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    setvbuf(stderr, nullptr, _IONBF, 0);
    try {
        std::printf("[STEP 0] Creating VramDabDevice...\n");
        VramDabDevice dev;
        std::printf("[STEP 1] Running TestStrokeCompositeColorMix...\n");
        if (!TestStrokeCompositeColorMix(dev)) return 1;
        std::printf("[STEP 1B] Running TestNormalBrushSelfMixShaders (all 5 shaders)...\n");
        if (!TestNormalBrushSelfMixShaders(dev)) return 4;
        std::printf("[STEP 2] Running TestWetM3ColorMix...\n");
        if (!TestWetM3ColorMix(dev)) return 2;
        std::printf("[STEP 3] Running TestWetM2ColorMix (+ P0 WarmYellow + maxMode un-stall GPU checks)...\n");
        if (!TestWetM2ColorMix(dev)) return 3;
        std::printf("[STEP 4] Running TestWetM1ColorMix...\n");
        if (!TestWetM1ColorMix(dev)) return 5;
        std::printf("[STEP 5] Running TestGpuTipMaskAndBristleCarryParity...\n");
        if (!TestGpuTipMaskAndBristleCarryParity(dev)) return 6;
        std::printf("[STEP 6] Running TestGpuExtraNormTransAndNonTs...\n");
        if (!TestGpuExtraNormTransAndNonTs(dev)) return 7;
        std::printf("[STEP 7] Running TestStrokeEndDeferredCompositeNoGrayRect...\n");
        if (!TestStrokeEndDeferredCompositeNoGrayRect(dev)) return 8;
        std::printf("[STEP 8] Running TestWetM2SingleStraightLineAndRectFlush...\n");
        if (!TestWetM2SingleStraightLineAndRectFlush(dev)) return 9;
        std::printf("[STEP 9] Running TestWetM2TransparentExitAndJitteredMaterial...\n");
        if (!TestWetM2TransparentExitAndJitteredMaterial(dev)) return 12;
        std::printf("[STEP 10] Running TestWetM2HybridPerPixelSpatialGradAndIgnDither...\n");
        if (!TestWetM2HybridPerPixelSpatialGradAndIgnDither(dev)) return 13;
        std::printf("[STEP 11] Running TestWetM2ColorMixReservoir2DAdvection...\n");
        if (!TestWetM2ColorMixReservoir2DAdvection(dev)) return 14;
        std::printf("[STEP 12] Running TestPhase1ChannelAReviewChecks (P0-2/P1-1/P1-2/P1-3/P2-1)...\n");
        if (!TestPhase1ChannelAReviewChecks(dev)) return 15;
        std::printf("[STEP 13] Running TestPhase2AnalyticCircleAndEllipseRes2D...\n");
        if (!TestPhase2AnalyticCircleAndEllipseRes2D(dev)) return 16;
        std::printf("[STEP 14] Running TestPhase21SharedUnderlayAndLut32Parity...\n");
        if (!TestPhase21SharedUnderlayAndLut32Parity(dev)) return 17;
        std::printf("ALL 29 GPU HLSL ColorMix v3 + PHASE 2.1 SHARED UNDERLAY, LUT32 & WHOLE-FOOTPRINT ANTI-XRAY TESTS PASSED!\n");
        return 0;
    } catch (HRESULT hr) {
        std::printf("[FAIL] D3D11/HLSL HRESULT=0x%08X\n", static_cast<unsigned>(hr));
        return 10;
    } catch (const std::exception& ex) {
        std::printf("[FAIL] std::exception: %s\n", ex.what());
        return 11;
    } catch (...) {
        std::printf("[FAIL] unknown exception\n");
        return 12;
    }
}
