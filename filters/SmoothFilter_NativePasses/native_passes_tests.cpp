#include "NativeFilterPassApi.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond, msg) do { \
    if (cond) { ++g_pass; } \
    else { ++g_fail; std::printf("[FAIL] %s (line %d)\n", msg, __LINE__); } \
} while (0)

static std::vector<uint8_t> MakeTestImage(int w, int h) {
    std::vector<uint8_t> img(static_cast<size_t>(w) * h * 4u, 0u);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            uint8_t* p = img.data() + (static_cast<size_t>(y) * w + x) * 4u;
            if (x >= 8 && x < w - 8 && y >= 8 && y < h - 8) {
                p[0] = static_cast<uint8_t>((x * 255) / w);
                p[1] = static_cast<uint8_t>((y * 255) / h);
                p[2] = static_cast<uint8_t>(((x + y) * 127) / (w + h));
                p[3] = (x < w / 2) ? 255u : 180u;
            }
        }
    }
    return img;
}

int main() {
    const int W = 64, H = 64;
    auto src = MakeTestImage(W, H);
    std::vector<uint8_t> dst(src.size(), 0u);

    // 1. ColorFilter LUT (invert R, identity G/B, strength=1.0)
    {
        NativeColorOpDesc op{};
        op.type = COLOR_OP_LUT;
        op.strength = 1.0f;
        for (int i = 0; i < 256; ++i) {
            op.lutR[i] = static_cast<uint8_t>(255 - i);
            op.lutG[i] = static_cast<uint8_t>(i);
            op.lutB[i] = static_cast<uint8_t>(i);
            op.lutGray[i] = static_cast<uint8_t>(i);
        }
        CHECK(NativePasses_TestColorFilter(src.data(), dst.data(), nullptr, W, H, &op, 1) == 1, "ColorFilter LUT exec");
        const size_t idx = (static_cast<size_t>(20) * W + 20) * 4u;
        CHECK(dst[idx + 0] == static_cast<uint8_t>(255 - src[idx + 0]), "ColorFilter LUT R inverted");
        CHECK(dst[idx + 1] == src[idx + 1] && dst[idx + 2] == src[idx + 2], "ColorFilter LUT G/B preserved");
        CHECK(dst[0] == 0 && dst[3] == 0, "ColorFilter transparent pixel untouched");
    }

    // 2. ColorFilter LUT grayscale-first + 50% strength + selection mask
    {
        NativeColorOpDesc op{};
        op.type = COLOR_OP_LUT;
        op.flags = 1u; // grayFirst
        op.strength = 0.5f;
        for (int i = 0; i < 256; ++i) {
            op.lutR[i] = static_cast<uint8_t>(i);
            op.lutG[i] = static_cast<uint8_t>(i);
            op.lutB[i] = static_cast<uint8_t>(i);
            op.lutGray[i] = static_cast<uint8_t>(i);
        }
        std::vector<uint8_t> mask(static_cast<size_t>(W) * H, 0u);
        for (int y = 16; y < 48; ++y)
            for (int x = 16; x < 48; ++x)
                mask[static_cast<size_t>(y) * W + x] = 255u;
        CHECK(NativePasses_TestColorFilter(src.data(), dst.data(), mask.data(), W, H, &op, 1) == 1, "ColorFilter gray+mask exec");
        const size_t outIdx = (static_cast<size_t>(10) * W + 10) * 4u;
        CHECK(std::memcmp(&src[outIdx], &dst[outIdx], 4) == 0, "ColorFilter outside selection untouched");
    }

    // 3. ColorFilter HSV (hueShift = 0x10000 = +120 deg -> pure red becomes pure green!)
    {
        std::vector<uint8_t> red(static_cast<size_t>(W) * H * 4u, 0u);
        for (size_t i = 0; i < static_cast<size_t>(W) * H; ++i) {
            red[i * 4 + 0] = 220; red[i * 4 + 1] = 20; red[i * 4 + 2] = 20; red[i * 4 + 3] = 255;
        }
        NativeColorOpDesc op{};
        op.type = COLOR_OP_HSV;
        op.iParams[0] = 0x10000; // +120 deg
        op.iParams[1] = 0;
        op.iParams[2] = 0;
        CHECK(NativePasses_TestColorFilter(red.data(), dst.data(), nullptr, W, H, &op, 1) == 1, "ColorFilter HSV exec");
        CHECK(dst[1] > 200 && dst[0] < 30 && dst[2] < 30, "ColorFilter HSV +120deg shifts red->green");
    }

    // 4. ColorFilter Sepia (strength=1.0)
    {
        NativeColorOpDesc op{};
        op.type = COLOR_OP_SEPIA;
        op.strength = 1.0f;
        CHECK(NativePasses_TestColorFilter(src.data(), dst.data(), nullptr, W, H, &op, 1) == 1, "ColorFilter Sepia exec");
        const size_t idx = (static_cast<size_t>(32) * W + 32) * 4u;
        CHECK(dst[idx + 0] >= dst[idx + 1] && dst[idx + 1] >= dst[idx + 2], "ColorFilter Sepia warm R>=G>=B");
    }

    // 5. ColorFilter CAT (identity 3x3 XYZ matrix preserves RGB within +-1)
    {
        NativeColorOpDesc op{};
        op.type = COLOR_OP_CAT;
        op.mat[0] = 1.0f; op.mat[4] = 1.0f; op.mat[8] = 1.0f;
        CHECK(NativePasses_TestColorFilter(src.data(), dst.data(), nullptr, W, H, &op, 1) == 1, "ColorFilter CAT identity exec");
        int maxErr = 0;
        for (size_t i = 0; i < src.size(); ++i) {
            maxErr = std::max(maxErr, std::abs(static_cast<int>(src[i]) - static_cast<int>(dst[i])));
        }
        CHECK(maxErr <= 1, "ColorFilter CAT identity roundtrip <= 1");
    }

    // 6. GaussianBlur (spreads alpha into transparent border + respects alphaLocked)
    {
        CHECK(NativePasses_TestGaussianBlur(src.data(), dst.data(), nullptr, W, H, 6.0, 0) == 1, "GaussianBlur exec");
        const size_t borderIdx = (static_cast<size_t>(7) * W + 32) * 4u;
        CHECK(dst[borderIdx + 3] > 0, "GaussianBlur spreads alpha outside edge");
        CHECK(NativePasses_TestGaussianBlur(src.data(), dst.data(), nullptr, W, H, 6.0, 1) == 1, "GaussianBlur alphaLocked exec");
        CHECK(dst[borderIdx + 3] == 0, "GaussianBlur alphaLocked preserves transparent border");
    }

    // 7. UnsharpMask
    {
        std::vector<uint8_t> stepImg(static_cast<size_t>(W) * H * 4u, 255u);
        for (int y = 0; y < H; ++y) {
            for (int x = 0; x < W; ++x) {
                uint8_t* p = stepImg.data() + (static_cast<size_t>(y) * W + x) * 4u;
                const uint8_t v = (x < W / 2) ? 60u : 180u;
                p[0] = v; p[1] = v; p[2] = v; p[3] = 255u;
            }
        }
        CHECK(NativePasses_TestUnsharpMask(stepImg.data(), dst.data(), nullptr, W, H, 4, 150, 0, 0) == 1, "UnsharpMask exec");
        const size_t brightEdge = (static_cast<size_t>(32) * W + (W / 2)) * 4u;
        const size_t darkEdge   = (static_cast<size_t>(32) * W + (W / 2 - 1)) * 4u;
        CHECK(dst[brightEdge + 0] > 180 && dst[darkEdge + 0] < 60, "UnsharpMask boosts bright/dark edge contrast");
    }

    // 8. MotionBlur, RadialBlur, LensBlur, ChromAb, RetroFilm, Noise, Artistic
    {
        CHECK(NativePasses_TestMotionBlur(src.data(), dst.data(), nullptr, W, H, 12.0, 0, 0, 1, 0) == 1, "MotionBlur exec");
        CHECK(NativePasses_TestRadialBlur(src.data(), dst.data(), nullptr, W, H, 30.0, 32, 32, 0, 1, 0) == 1, "RadialBlur exec");
        CHECK(NativePasses_TestLensBlur(src.data(), dst.data(), nullptr, W, H, 8.0, 6, 2.2, 0.0, 0, 0) == 1, "LensBlur exec");
        CHECK(NativePasses_TestChromaticAberration(src.data(), dst.data(), nullptr, W, H, 0, 6.0, 0.0, 32, 32, 0) == 1, "ChromaticAberration exec");
        CHECK(NativePasses_TestFilmCameraStyle(src.data(), dst.data(), nullptr, W, H, 4, 1.0, 0.4, 4.0, 25.0, 32, 32, 12345u, 0) == 1, "FilmCameraStyle exec");
        CHECK(NativePasses_TestNoise(src.data(), dst.data(), nullptr, W, H, 0, 0.25f, 777u, 0) == 1, "Noise exec");
        const int32_t artP[9] = { 10, 20, 40, 80, 50, 30, 30, 8, 100 };
        CHECK(NativePasses_TestFlowBasedAbstraction(src.data(), dst.data(), nullptr, W, H, 0, artP, 0) == 1, "FlowBasedAbstraction exec");
    }

    // 9. Phase-2 GPU tests: DrawingExtraction, Crystalize, DropShadow, GlowEffect, Inflate
    {
        // DrawingExtraction: dark line on white bg -> pure black line (R=G=B=0, A>120), flat white -> A==0
        std::vector<uint8_t> sketch(static_cast<size_t>(W) * H * 4u, 255u);
        for (int y = 10; y < 54; ++y) {
            uint8_t* p = sketch.data() + (static_cast<size_t>(y) * W + 32) * 4u;
            p[0] = 20; p[1] = 20; p[2] = 20; p[3] = 255;
        }
        CHECK(NativePasses_TestDrawingExtraction(sketch.data(), dst.data(), nullptr, W, H, 4, 0) == 1, "DrawingExtraction exec");
        const size_t lineIdx = (static_cast<size_t>(32) * W + 32) * 4u;
        const size_t flatIdx = (static_cast<size_t>(32) * W + 10) * 4u;
        CHECK(dst[lineIdx + 0] == 0 && dst[lineIdx + 3] > 120, "DrawingExtraction extracts black line");
        CHECK(dst[flatIdx + 3] == 0, "DrawingExtraction clears flat white region");

        // Crystalize
        CHECK(NativePasses_TestCrystalize(src.data(), dst.data(), nullptr, W, H, 10.0, 80, 0, 0, 0) == 1, "Crystalize exec");

        // DropShadow: centered opaque square casts colored shadow onto shifted transparent border
        std::vector<uint8_t> sq(static_cast<size_t>(W) * H * 4u, 0u);
        for (int y = 20; y < 44; ++y)
            for (int x = 20; x < 44; ++x) {
                uint8_t* p = sq.data() + (static_cast<size_t>(y) * W + x) * 4u;
                p[0] = 240; p[1] = 200; p[2] = 60; p[3] = 255;
            }
        // angle=135 deg (+180 = 315 deg -> +x, -y) or angle=225 (+180 = 45 deg -> +x, +y)
        CHECK(NativePasses_TestDropShadow(sq.data(), dst.data(), nullptr, W, H, 4.0, 225.0, 8.0, 20, 40, 180, 90.0, 0) == 1, "DropShadow exec");
        const size_t shIdx = (static_cast<size_t>(47) * W + 47) * 4u;
        CHECK(dst[shIdx + 3] > 30 && dst[shIdx + 2] > dst[shIdx + 0], "DropShadow casts blue-tinted shadow onto transparent area");
        const size_t fgIdx = (static_cast<size_t>(32) * W + 32) * 4u;
        CHECK(dst[fgIdx + 0] == 240 && dst[fgIdx + 3] == 255, "DropShadow preserves opaque foreground");

        // GlowEffect: bright square emits luminous halo onto dark background
        std::vector<uint8_t> glowIn(static_cast<size_t>(W) * H * 4u, 0u);
        for (size_t i = 0; i < static_cast<size_t>(W) * H; ++i) {
            glowIn[i * 4 + 0] = 10; glowIn[i * 4 + 1] = 10; glowIn[i * 4 + 2] = 15; glowIn[i * 4 + 3] = 255;
        }
        for (int y = 26; y < 38; ++y)
            for (int x = 26; x < 38; ++x) {
                uint8_t* p = glowIn.data() + (static_cast<size_t>(y) * W + x) * 4u;
                p[0] = 255; p[1] = 250; p[2] = 240; p[3] = 255;
            }
        CHECK(NativePasses_TestGlowEffect(glowIn.data(), dst.data(), nullptr, W, H, 8, 100, 60, 0) == 1, "GlowEffect exec");
        const size_t haloIdx = (static_cast<size_t>(32) * W + 40) * 4u;
        CHECK(dst[haloIdx + 0] > 30, "GlowEffect emits halo around bright core");

        // Inflate: opaque disk gets directional 3D dome shading (lit side brighter than shadow side!)
        std::vector<uint8_t> disk(static_cast<size_t>(W) * H * 4u, 0u);
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                const int dx = x - 32, dy = y - 32;
                if (dx * dx + dy * dy <= 20 * 20) {
                    uint8_t* p = disk.data() + (static_cast<size_t>(y) * W + x) * 4u;
                    p[0] = 160; p[1] = 160; p[2] = 160; p[3] = 255;
                }
            }
        const double ldir[3] = { -0.577, -0.577, 0.577 };
        CHECK(NativePasses_TestInflate(disk.data(), dst.data(), nullptr, W, H, 20.0, 0.8, 0.25, 1.0, 1.0, ldir, 0) == 1, "Inflate exec");
        const size_t litIdx = (static_cast<size_t>(22) * W + 22) * 4u;
        const size_t darkSideIdx = (static_cast<size_t>(42) * W + 42) * 4u;
        CHECK(dst[litIdx + 0] > dst[darkSideIdx + 0] + 20, "Inflate shades lit dome side brighter than shadow side");
        CHECK(dst[0] == 0 && dst[3] == 0, "Inflate keeps exterior transparent");
    }

    NativePasses_Shutdown();
    std::printf("native_passes_tests: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
