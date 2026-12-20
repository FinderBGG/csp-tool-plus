#include "NativeFilterPassApi.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <thread>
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

    // ========================================================================
    // 10. R03 + P04 Mock-Host Offscreen Contract Tests (via NativePasses_Execute)
    // ========================================================================
    {
        struct MockSharedPtr { void* obj; void* ctrl; };
        struct MockFilterCtx {
            MockSharedPtr srcOffscreen;
            MockSharedPtr dstOffscreen;
            MockSharedPtr selOffscreen;
            NativeRect    selRect;
            int32_t       alphaLocked;
            NativePoint   selOrigin;
            NativePoint   dstOrigin;
            int32_t       canvasW;
            int32_t       canvasH;
        };
        struct MockProgress {
            int32_t    totalSteps;
            int32_t    doneSteps;
            NativeRect dirtyRect;
        };
        struct MockOffscreen {
            uint8_t pad[0x60]{};
            int32_t w = 0;
            int32_t h = 0;
            int32_t tileSize = 16;
            std::vector<uint8_t> bgr;   // w*h*3
            std::vector<uint8_t> alpha; // w*h
            int failWriteTileIdx = -1;  // -1=none, -2=all, >=0 specific tile index
            int nullColorTileIdx = -1;  // tile whose ColorPtr returns nullptr (sparse or alloc fail)
            int failReadTileIdx = -1;   // R03 Mode 4: hard read MoveTo failure
            int failWriteAfterMoveCount = -1; // R03 Mode 2 / Phase-2 continuous failure when moveCount >= N
            int failWriteOnlyOnMoveCount = -1; // R03 Phase-2 recoverable fail on exact moveCount == N
            int throwBadAllocOnWriteMoveCount = -1; // R03 Mode 3 / Phase-2 bad_alloc throw on moveCount == N
            int throwBadAllocOnWriteTileIdx = -1; // R03 Mode 3 exact counterexample
            int cancelOnWriteMoveCount = -1; // P04 mid-write cancel trigger
            std::atomic<bool>* cancelFlag = nullptr;
            void* resetPassObjOnWriteMove = nullptr; // P04 re-entrant NotifyPassReset trigger
            int writeLockCount = 0;
            int readLockCount = 0;
            int activeReadLocks = 0;
            int activeWriteLocks = 0;
            bool writeOverlappedRead = false;
        };
        struct MockAcc {
            MockOffscreen* off = nullptr;
            int writeMode = 0;
            int moveCount = 0;
        };
        struct alignas(64) MockLutCf {
            const void* vt = nullptr;
            uint8_t pad0[0xd8]{};
            int32_t grayFirst = 0;
            int32_t pad1 = 0;
            double  strength = 1.0;
        };
        struct MockColorPass {
            uint8_t pad[0x30]{};
            MockSharedPtr* begin = nullptr;
            MockSharedPtr* end = nullptr;
        };

        static uint8_t s_invLut[256];
        static uint8_t s_idLut[256];
        for (int i = 0; i < 256; ++i) {
            s_invLut[i] = static_cast<uint8_t>(255 - i);
            s_idLut[i]  = static_cast<uint8_t>(i);
        }
        static const void* s_vtLut = reinterpret_cast<const void*>(0x12345678ULL);

        NativeColorFilterVtables vts{};
        vts.vtLookupTable = s_vtLut;

        NativeOffscreenHostApi api{};
        api.structSize = sizeof(api);
        api.accessorCtor = [](void* accBuf, void* off) -> void* {
            auto* b = static_cast<uint8_t*>(accBuf);
            std::memset(b, 0, 0x180);
            auto* m = new MockAcc();
            m->off = static_cast<MockOffscreen*>(off);
            std::memcpy(b + 0x100, &m, sizeof(m));
            return accBuf;
        };
        api.accessorDtor = [](void* accBuf) {
            auto* b = static_cast<uint8_t*>(accBuf);
            MockAcc* m = nullptr;
            std::memcpy(&m, b + 0x100, sizeof(m));
            if (m && m->off) {
                if (m->writeMode) --m->off->activeWriteLocks;
                else --m->off->activeReadLocks;
            }
            delete m;
        };
        api.accessorLock = [](void* accBuf, int writeMode) -> int {
            auto* b = static_cast<uint8_t*>(accBuf);
            MockAcc* m = nullptr;
            std::memcpy(&m, b + 0x100, sizeof(m));
            if (!m || !m->off) return 0;
            m->writeMode = writeMode;
            if (writeMode) {
                ++m->off->writeLockCount;
                ++m->off->activeWriteLocks;
                if (m->off->activeReadLocks > 0) m->off->writeOverlappedRead = true;
            } else {
                ++m->off->readLockCount;
                ++m->off->activeReadLocks;
            }
            const uint32_t mask = 0x21u; // RGB + Alpha
            const uint32_t bpc = 1u;
            const int32_t cPix = 3, cRow = m->off->w * 3, aPix = 1, aRow = m->off->w;
            std::memcpy(b + 0x80, &mask, 4);
            std::memcpy(b + 0x84, &bpc, 4);
            std::memcpy(b + 0x94, &cPix, 4);
            std::memcpy(b + 0x98, &cRow, 4);
            std::memcpy(b + 0x9c, &aPix, 4);
            std::memcpy(b + 0xa0, &aRow, 4);
            return 1;
        };
        api.accessorLockRect = [](void* accBuf, int writeMode, const NativeRect*) -> int {
            return 1;
        };
        api.accessorMoveTo = [](void* accBuf, int x, int y) -> int {
            auto* b = static_cast<uint8_t*>(accBuf);
            MockAcc* m = nullptr;
            std::memcpy(&m, b + 0x100, sizeof(m));
            if (!m || !m->off) return 0;
            auto* off = m->off;
            if (x < 0 || y < 0 || x >= off->w || y >= off->h) return 0;
            const int ts = off->tileSize;
            const int tx = x / ts;
            const int ty = y / ts;
            const int tilesX = (off->w + ts - 1) / ts;
            const int tileIdx = ty * tilesX + tx;
            const NativeRect tr{ tx * ts, ty * ts, std::min(off->w, (tx + 1) * ts), std::min(off->h, (ty + 1) * ts) };
            std::memcpy(b + 0x70, &tr, sizeof(tr));
            if (m->writeMode) {
                ++m->moveCount;
                if (off->cancelOnWriteMoveCount > 0 && m->moveCount == off->cancelOnWriteMoveCount) {
                    if (off->cancelFlag) off->cancelFlag->store(true, std::memory_order_release);
                    if (off->resetPassObjOnWriteMove) NativePasses_NotifyPassReset(off->resetPassObjOnWriteMove, 0);
                }
                if (off->throwBadAllocOnWriteTileIdx == tileIdx ||
                    (off->throwBadAllocOnWriteMoveCount > 0 && m->moveCount == off->throwBadAllocOnWriteMoveCount)) {
                    throw std::bad_alloc();
                }
                if ((off->failWriteAfterMoveCount > 0 && m->moveCount >= off->failWriteAfterMoveCount) ||
                    (off->failWriteOnlyOnMoveCount > 0 && m->moveCount == off->failWriteOnlyOnMoveCount) ||
                    off->failWriteTileIdx == -2 || off->failWriteTileIdx == tileIdx) {
                    uint8_t* nullp = nullptr;
                    std::memcpy(b + 0x60, &nullp, sizeof(nullp));
                    std::memcpy(b + 0x58, &nullp, sizeof(nullp));
                    return 0;
                }
            } else {
                if (off->failReadTileIdx == -2 || off->failReadTileIdx == tileIdx) {
                    uint8_t* nullp = nullptr;
                    std::memcpy(b + 0x60, &nullp, sizeof(nullp));
                    std::memcpy(b + 0x58, &nullp, sizeof(nullp));
                    return 0;
                }
            }
            if (off->nullColorTileIdx == tileIdx) {
                uint8_t* nullp = nullptr;
                std::memcpy(b + 0x60, &nullp, sizeof(nullp));
                std::memcpy(b + 0x58, &nullp, sizeof(nullp));
                return 1;
            }
            uint8_t* cPtr = off->bgr.data() + (static_cast<size_t>(y) * off->w + x) * 3u;
            uint8_t* aPtr = off->alpha.data() + static_cast<size_t>(y) * off->w + x;
            std::memcpy(b + 0x60, &cPtr, sizeof(cPtr));
            std::memcpy(b + 0x58, &aPtr, sizeof(aPtr));
            return 1;
        };
        api.lutGetTable = [](void* lutObj) -> const uint8_t* {
            // MockLutCf is 64-byte aligned, so offset +0x20 (R LUT) has (addr & 0x3Fu) == 0x20u
            const uintptr_t addr = reinterpret_cast<uintptr_t>(lutObj);
            return ((addr & 0x3Fu) == 0x20u) ? s_invLut : s_idLut;
        };

        auto makeMockOff = [](int w, int h, bool sparseBottomRight) {
            MockOffscreen o{};
            o.w = w; o.h = h; o.tileSize = 16;
            o.bgr.resize(static_cast<size_t>(w) * h * 3u, 0u);
            o.alpha.resize(static_cast<size_t>(w) * h, 0u);
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    if (sparseBottomRight && x >= 16 && y >= 16) continue;
                    const size_t i = static_cast<size_t>(y) * w + x;
                    o.bgr[i * 3 + 0] = 30u;  // B
                    o.bgr[i * 3 + 1] = 80u;  // G
                    o.bgr[i * 3 + 2] = 200u; // R
                    o.alpha[i] = 255u;
                }
            }
            return o;
        };

        MockLutCf cf{};
        cf.vt = s_vtLut;
        cf.strength = 1.0;
        MockSharedPtr cfPtr{ &cf, nullptr };
        MockColorPass pass{};
        pass.begin = &cfPtr;
        pass.end = &cfPtr + 1;

        auto runColorFilterMock = [&](MockOffscreen& off, MockProgress& prog) -> int {
            MockFilterCtx ctx{};
            ctx.dstOffscreen.obj = &off;
            ctx.canvasW = off.w;
            ctx.canvasH = off.h;
            NativePassRequest req{};
            req.structSize = sizeof(req);
            req.passKind = NATIVE_PASS_COLOR_FILTER;
            req.passObj = &pass;
            req.progress = &prog;
            req.ctx = &ctx;
            req.hostApi = &api;
            req.colorFilterVts = &vts;
            return NativePasses_Execute(&req);
        };

        // R03 Case A: ALL tiles fail MoveTo -> MUST return 0 and NEVER report 1/1 done!
        {
            MockOffscreen off = makeMockOff(32, 32, false);
            const auto origBgr = off.bgr;
            off.failWriteTileIdx = -2;
            MockProgress prog{};
            const int rc = runColorFilterMock(off, prog);
            CHECK(rc == 0, "R03 all-tiles fail returns 0");
            CHECK(prog.doneSteps == 0 && prog.totalSteps == 0, "R03 all-tiles fail does not mark 1/1 done");
            CHECK(off.bgr == origBgr, "R03 all-tiles fail preserves original pixels");
        }

        // R03 Case B: First tile fails MoveTo -> returns 0, 0/0 progress, untouched
        {
            MockOffscreen off = makeMockOff(32, 32, false);
            const auto origBgr = off.bgr;
            off.failWriteTileIdx = 0;
            MockProgress prog{};
            const int rc = runColorFilterMock(off, prog);
            CHECK(rc == 0 && prog.doneSteps == 0 && off.bgr == origBgr, "R03 first-tile fail clean rollback");
        }

        // R03 Case C: Middle tile (tile 2 of 2x2) fails AFTER tiles 0 & 1 were written -> MUST restore tiles 0 & 1!
        {
            MockOffscreen off = makeMockOff(32, 32, false);
            const auto origBgr = off.bgr;
            off.failWriteTileIdx = 2;
            MockProgress prog{};
            const int rc = runColorFilterMock(off, prog);
            CHECK(rc == 0, "R03 mid-tile fail returns 0");
            CHECK(prog.doneSteps == 0, "R03 mid-tile fail leaves progress at 0");
            CHECK(off.bgr == origBgr, "R03 mid-tile fail restores already-written tiles 0 & 1 byte-for-byte");
        }

        // R03 Case D: Allocation failure (MoveTo returns 1 but cPtr==nullptr on NON-ZERO output tile) -> MUST fail & restore!
        {
            MockOffscreen off = makeMockOff(32, 32, false);
            // Tile 3 has non-zero pixels in source (read sees null -> 0? Wait: only simulate null during write!)
            // Use GaussianBlur from srcOff (non-zero everywhere) into dstOff where tile 3 has cPtr==nullptr!
            MockOffscreen srcO = makeMockOff(32, 32, false);
            MockOffscreen dstO = makeMockOff(32, 32, false);
            const auto origDst = dstO.bgr;
            dstO.nullColorTileIdx = 3; // tile (16..32, 16..32) fails to allocate writable buffer
            uint8_t gaussPass[0x940]{};
            const double rad = 2.0;
            std::memcpy(gaussPass + 0x928, &rad, sizeof(rad));
            MockFilterCtx ctx{};
            ctx.srcOffscreen.obj = &srcO;
            ctx.dstOffscreen.obj = &dstO;
            ctx.canvasW = 32; ctx.canvasH = 32;
            MockProgress prog{};
            NativePassRequest req{};
            req.structSize = sizeof(req);
            req.passKind = NATIVE_PASS_GAUSSIAN_BLUR;
            req.passObj = gaussPass;
            req.progress = &prog;
            req.ctx = &ctx;
            req.hostApi = &api;
            const int rc = NativePasses_Execute(&req);
            CHECK(rc == 0 && prog.doneSteps == 0 && dstO.bgr == origDst, "R03 null backing ptr on non-zero output fails & restores prior tiles");
        }

        // R03 Case E: Legitimate sparse transparent tile (tile 3 is all-zero in output) -> succeeds!
        // Also verifies P04: in-place ColorFilter releases read lock BEFORE acquiring write lock!
        {
            MockOffscreen off = makeMockOff(32, 32, true); // tile 3 is completely transparent/zero
            off.nullColorTileIdx = 3;
            MockProgress prog{};
            const int rc = runColorFilterMock(off, prog);
            CHECK(rc == 1 && prog.doneSteps == 1, "R03 legitimate sparse transparent tile succeeds");
            CHECK(off.bgr[2] == static_cast<uint8_t>(255 - 200), "R03 non-empty tile 0 written accurately");
            CHECK(off.readLockCount >= 1 && off.writeLockCount >= 1 && !off.writeOverlappedRead &&
                  off.activeReadLocks == 0 && off.activeWriteLocks == 0,
                  "P04 in-place ColorFilter releases read lock before GPU & acquires write lock only for writeback");
        }

        // R03 Round-2 Case F: Exact audit counterexample Mode 2 (continuous write failure starting at 2nd MoveTo)
        {
            MockOffscreen off = makeMockOff(32, 32, false);
            const auto origBgr = off.bgr;
            off.failWriteAfterMoveCount = 2;
            MockProgress prog{};
            const int rc = runColorFilterMock(off, prog);
            CHECK(rc == NATIVE_PASS_RC_FALLBACK_UNTOUCHED && prog.doneSteps == 0 && off.bgr == origBgr,
                  "R03 R2 Mode 2 continuous write fail aborts untouched with 0 changed pixels");
        }

        // R03 Round-2 Case G: Exact audit counterexample Mode 3 (tile 1 throws std::bad_alloc during MoveTo)
        {
            MockOffscreen off = makeMockOff(32, 32, false);
            const auto origBgr = off.bgr;
            off.throwBadAllocOnWriteTileIdx = 1;
            MockProgress prog{};
            const int rc = runColorFilterMock(off, prog);
            CHECK(rc == NATIVE_PASS_RC_FALLBACK_UNTOUCHED && prog.doneSteps == 0 && off.bgr == origBgr,
                  "R03 R2 Mode 3 bad_alloc on tile 1 aborts untouched with 0 changed pixels");
        }

        // R03 Round-2 Case H: Exact audit counterexample Mode 4 (first-tile READ MoveTo failure must NOT zero-fill!)
        {
            MockOffscreen off = makeMockOff(32, 32, false);
            const auto origBgr = off.bgr;
            off.failReadTileIdx = 0;
            MockProgress prog{};
            const int rc = runColorFilterMock(off, prog);
            CHECK(rc == NATIVE_PASS_RC_FALLBACK_UNTOUCHED && prog.doneSteps == 0 && off.bgr == origBgr,
                  "R03 R2 Mode 4 read MoveTo failure aborts cleanly without zero-filling target");
        }

        // R03 Round-2 Case I: Phase-2 recoverable write failure (all 4 Phase-1 snapshots pass, Phase-2 writes tile 0,
        //                     MoveTo #6 [tile 1 write] fails once, zero-alloc rollback restores tile 0 incl. Alpha!)
        {
            NativePasses_ResetPerfStats();
            MockOffscreen srcO = makeMockOff(32, 32, false);
            MockOffscreen dstO = makeMockOff(32, 32, false);
            for (size_t i = 0; i < dstO.alpha.size(); ++i) dstO.alpha[i] = static_cast<uint8_t>((i * 7 + 33) & 0xFF);
            const auto origDstBgr = dstO.bgr;
            const auto origDstAlpha = dstO.alpha;
            // 2x2 tiles: moves 1..4 = Phase-1 snapshots, move 5 = Phase-2 tile 0 write, move 6 = Phase-2 tile 1 fail, move 7 = restore tile 0!
            dstO.failWriteOnlyOnMoveCount = 6;
            uint8_t gaussPass[0x940]{};
            const double rad = 2.0;
            std::memcpy(gaussPass + 0x928, &rad, sizeof(rad));
            MockFilterCtx ctx{};
            ctx.srcOffscreen.obj = &srcO;
            ctx.dstOffscreen.obj = &dstO;
            ctx.alphaLocked = 0;
            ctx.canvasW = 32; ctx.canvasH = 32;
            MockProgress prog{};
            NativePassRequest req{};
            req.structSize = sizeof(req);
            req.passKind = NATIVE_PASS_GAUSSIAN_BLUR;
            req.passObj = gaussPass;
            req.progress = &prog;
            req.ctx = &ctx;
            req.hostApi = &api;
            const int rc = NativePasses_Execute(&req);
            NativePassPerfStats st{}; st.structSize = sizeof(st);
            CHECK(rc == NATIVE_PASS_RC_FALLBACK_RESTORED && prog.doneSteps == 0 &&
                  dstO.bgr == origDstBgr && dstO.alpha == origDstAlpha,
                  "R03 R2 Phase-2 recoverable fail returns FALLBACK_RESTORED (-1) & restores BGR+Alpha byte-for-byte");
            CHECK(NativePasses_GetPerfStats(&st) == 1 && st.rollbackRestores >= 1u && st.dirtyAborts == 0u,
                  "R03 R2 Phase-2 recoverable fail increments rollbackRestores without dirtyAborts");
        }

        // R03 Round-2 Case J: Phase-2 bad_alloc after tile 0 mutated -> zero-alloc rollback restores tile 0 cleanly!
        {
            MockOffscreen off = makeMockOff(32, 32, false);
            const auto origBgr = off.bgr;
            off.throwBadAllocOnWriteMoveCount = 6; // throws AFTER tile 0 written on move 5!
            MockProgress prog{};
            const int rc = runColorFilterMock(off, prog);
            CHECK(rc == NATIVE_PASS_RC_FALLBACK_RESTORED && prog.doneSteps == 0 && off.bgr == origBgr,
                  "R03 R2 Phase-2 bad_alloc after tile 0 write restores cleanly with zero allocations");
        }

        // R03 Round-2 Case K: Phase-2 UNRECOVERABLE restore failure (tile 0 written on move 5, move >= 6 all fail incl. restore)
        //                     -> MUST return NATIVE_PASS_RC_DIRTY_ABORT (-2) so host NEVER runs CPU fallback on dirty target!
        {
            NativePasses_ResetPerfStats();
            MockOffscreen off = makeMockOff(32, 32, false);
            off.failWriteAfterMoveCount = 6; // Phase-1 passes (1..4), tile 0 writes (5), tile 1 & restore both fail (6,7)!
            MockProgress prog{};
            const int rc = runColorFilterMock(off, prog);
            NativePassPerfStats st{}; st.structSize = sizeof(st);
            CHECK(rc == NATIVE_PASS_RC_DIRTY_ABORT && prog.doneSteps == 0,
                  "R03 R2 unrecoverable restore failure returns DIRTY_ABORT (-2) and leaves progress=0");
            CHECK(NativePasses_GetPerfStats(&st) == 1 && st.dirtyAborts >= 1u,
                  "R03 R2 unrecoverable restore failure increments dirtyAborts telemetry");
        }

        // P03 Round-2 Case L: 1024x1024 @ 512 KiB CPU budget (BGR undo = 3 MiB > 512 KiB) -> MUST reject BEFORE 1st write lock!
        {
            NativePasses_ResetPerfStats();
            NativePasses_TestSetMemoryBudgets(512ULL * 1024, 32ULL * 1024 * 1024, 256);
            MockOffscreen big = makeMockOff(1024, 1024, false);
            big.tileSize = 64;
            const auto origSample = std::vector<uint8_t>(big.bgr.begin(), big.bgr.begin() + 64);
            MockProgress prog{};
            const int rc = runColorFilterMock(big, prog);
            NativePassPerfStats st{}; st.structSize = sizeof(st);
            CHECK(rc == NATIVE_PASS_RC_FALLBACK_UNTOUCHED && big.writeLockCount == 0 && prog.doneSteps == 0,
                  "P03 R2 1024x1024 @ 512 KiB rejects BEFORE any write lock (cumulative 3 MiB undo accounted)");
            CHECK(NativePasses_GetPerfStats(&st) == 1 && st.peakCpuScratchBytes == 0 && st.budgetRejections >= 1u &&
                  st.activeCpuScratchBytes == 0,
                  "P03 R2 1024x1024 @ 512 KiB reports 0 peak CPU scratch and increments budgetRejections");
            CHECK(std::equal(origSample.begin(), origSample.end(), big.bgr.begin()),
                  "P03 R2 rejected 1024x1024 target pixels untouched");

            // Now with 8 MiB CPU budget: 1024x1024 succeeds AND reported peak accurately includes >= 3 MiB undo!
            NativePasses_ResetPerfStats();
            NativePasses_TestSetMemoryBudgets(8ULL * 1024 * 1024, 32ULL * 1024 * 1024, 256);
            MockProgress progOk{};
            const int rcOk = runColorFilterMock(big, progOk);
            CHECK(rcOk == NATIVE_PASS_RC_SUCCESS && big.writeLockCount >= 1 && progOk.doneSteps == 1,
                  "P03 R2 1024x1024 @ 8 MiB succeeds cleanly");
            CHECK(NativePasses_GetPerfStats(&st) == 1 &&
                  st.peakCpuScratchBytes >= 1024ULL * 1024 * 3 &&
                  st.peakCpuScratchBytes <= 8ULL * 1024 * 1024 &&
                  st.activeCpuScratchBytes == 0,
                  "P03 R2 1024x1024 @ 8 MiB reported peak honestly includes >= 3 MiB undo and <= 8 MiB cap");

            // Mid-write cancellation on 1024x1024 @ 8 MiB restores pixels & releases active CPU budget back to 0!
            MockOffscreen bigCancel = makeMockOff(1024, 1024, false);
            bigCancel.tileSize = 64;
            const auto origBigCancel = bigCancel.bgr;
            std::atomic<bool> cancelFlag{ false };
            bigCancel.cancelOnWriteMoveCount = 2; // cancel during Phase-1/2 of first tile
            bigCancel.cancelFlag = &cancelFlag;
            MockFilterCtx cctx{};
            cctx.dstOffscreen.obj = &bigCancel;
            cctx.canvasW = 1024; cctx.canvasH = 1024;
            MockProgress cprog{};
            NativePassRequest creq{};
            creq.structSize = sizeof(creq);
            creq.passKind = NATIVE_PASS_COLOR_FILTER;
            creq.passObj = &pass;
            creq.progress = &cprog;
            creq.ctx = &cctx;
            creq.hostApi = &api;
            creq.colorFilterVts = &vts;
            creq.prepareEpoch = 77u;
            creq.epochUserCtx = &cancelFlag;
            creq.isEpochCurrent = [](void* u, void*, uint64_t) -> int {
                return static_cast<std::atomic<bool>*>(u)->load(std::memory_order_acquire) ? 0 : 1;
            };
            const int rcCan = NativePasses_Execute(&creq);
            CHECK(rcCan == NATIVE_PASS_RC_CANCELLED && cprog.doneSteps == 0 && bigCancel.bgr == origBigCancel,
                  "P03/P04 R2 mid-write cancel on 1024x1024 returns CANCELLED (-3) and preserves original pixels");
            CHECK(NativePasses_GetPerfStats(&st) == 1 && st.activeCpuScratchBytes == 0 && st.supersededAborts >= 1u,
                  "P03/P04 R2 mid-write cancel releases active CPU budget to 0 and records supersededAborts");
            NativePasses_TestSetMemoryBudgets(0, 0, 0);
        }

        // P03 Round-2 Case M: 4K / 8K / 16K / 16384x32 unified memory budget estimates (with cumulative undo!)
        {
            NativePasses_TestSetMemoryBudgets(0, 0, 0); // default 128 MiB CPU / 256 MiB VRAM / 4096 max tile
            uint64_t cpuB = 0, vramB = 0;
            int tiles = 0;
            // 4K (3840x2160) RGBA GaussianBlur: ~32 MiB undo + tile scratch <= 128 MiB -> ACCEPTED!
            CHECK(NativePasses_EstimateMemoryBudget(3840, 2160, 16, 0, NATIVE_PASS_GAUSSIAN_BLUR, 0, 1, &cpuB, &vramB, &tiles) == 1 &&
                  cpuB >= 3840ULL * 2160 * 4 && cpuB <= 128ULL * 1024 * 1024 && tiles >= 1,
                  "P03 R2 4K RGBA GaussianBlur fits default 128 MiB budget including 31.6 MiB undo");
            // 8K UHD (7680x4320) RGBA GaussianBlur: 126.56 MiB undo + 0.37 MiB meta + tiny tile = 126.99 MiB <= 128 MiB,
            // and MUST be rejected under 120 MiB cap; DCI 8K (8192x4320) RGBA (135 MiB undo) MUST be rejected under 128 MiB!
            CHECK(NativePasses_EstimateMemoryBudget(7680, 4320, 16, 0, NATIVE_PASS_GAUSSIAN_BLUR, 0, 1, &cpuB, &vramB, &tiles) == 1 &&
                  cpuB >= 7680ULL * 4320 * 4 && cpuB <= 128ULL * 1024 * 1024 && tiles >= 1,
                  "P03 R2 8K UHD (7680x4320) RGBA fits 128 MiB only via strict micro-tiling (~127 MiB incl. undo)");
            NativePasses_TestSetMemoryBudgets(120ULL * 1024 * 1024, 256ULL * 1024 * 1024, 4096);
            CHECK(NativePasses_EstimateMemoryBudget(7680, 4320, 16, 0, NATIVE_PASS_GAUSSIAN_BLUR, 0, 1, &cpuB, &vramB, &tiles) == 0 &&
                  tiles == 0,
                  "P03 R2 8K UHD (7680x4320) RGBA rejected before allocation under 120 MiB budget");
            NativePasses_TestSetMemoryBudgets(0, 0, 0);
            CHECK(NativePasses_EstimateMemoryBudget(8192, 4320, 16, 0, NATIVE_PASS_GAUSSIAN_BLUR, 0, 1, &cpuB, &vramB, &tiles) == 0 &&
                  cpuB >= 8192ULL * 4320 * 4 && tiles == 0,
                  "P03 R2 8K DCI (8192x4320) RGBA rejected before allocation under default 128 MiB budget (135 MiB undo)");
            // 8K (7680x4320) BGR-only ColorFilter: 94.92 MiB undo + small tiles <= 128 MiB -> ACCEPTED under 128 MiB, REJECTED under 64 MiB!
            CHECK(NativePasses_EstimateMemoryBudget(7680, 4320, 0, 0, NATIVE_PASS_COLOR_FILTER, 0, 0, &cpuB, &vramB, &tiles) == 1 &&
                  cpuB >= 7680ULL * 4320 * 3 && cpuB <= 128ULL * 1024 * 1024 && tiles >= 1,
                  "P03 R2 8K BGR ColorFilter fits 128 MiB budget with tiled scratch");
            NativePasses_TestSetMemoryBudgets(64ULL * 1024 * 1024, 256ULL * 1024 * 1024, 4096);
            CHECK(NativePasses_EstimateMemoryBudget(7680, 4320, 0, 0, NATIVE_PASS_COLOR_FILTER, 0, 0, &cpuB, &vramB, &tiles) == 0 &&
                  tiles == 0,
                  "P03 R2 8K BGR ColorFilter rejected under 64 MiB budget");
            NativePasses_TestSetMemoryBudgets(0, 0, 0);
            // 16K (16384x16384) BGR (768 MiB) and RGBA (1 GiB): REJECTED before any allocation!
            CHECK(NativePasses_EstimateMemoryBudget(16384, 16384, 0, 0, NATIVE_PASS_COLOR_FILTER, 0, 0, &cpuB, &vramB, &tiles) == 0 &&
                  cpuB >= 768ULL * 1024 * 1024 && tiles == 0,
                  "P03 R2 16K BGR rejected before allocation (undo >= 768 MiB > 128 MiB)");
            CHECK(NativePasses_EstimateMemoryBudget(16384, 16384, 8, 0, NATIVE_PASS_GAUSSIAN_BLUR, 0, 1, &cpuB, &vramB, &tiles) == 0 &&
                  cpuB >= 1024ULL * 1024 * 1024 && tiles == 0,
                  "P03 R2 16K RGBA rejected before allocation (undo >= 1 GiB > 128 MiB)");
            // 16384x32 ultra-narrow strip RGBA (2 MiB undo): ACCEPTED with horizontal tiling!
            CHECK(NativePasses_EstimateMemoryBudget(16384, 32, 4, 0, NATIVE_PASS_GAUSSIAN_BLUR, 0, 1, &cpuB, &vramB, &tiles) == 1 &&
                  tiles >= 4 && cpuB <= 128ULL * 1024 * 1024,
                  "P03 R2 16384x32 ultra-narrow strip accepted with horizontal tiling inside 128 MiB");
            // Real 4K offscreen under 16 MiB tight cap -> rejects BEFORE first write lock!
            NativePasses_TestSetMemoryBudgets(16ULL * 1024 * 1024, 64ULL * 1024 * 1024, 1024);
            MockOffscreen off4k{};
            off4k.w = 3840; off4k.h = 2160; off4k.tileSize = 256; // geometry-only mock (probe Lock never derefs bgr!)
            MockProgress prog4k{};
            const int rc4kReject = runColorFilterMock(off4k, prog4k);
            CHECK(rc4kReject == NATIVE_PASS_RC_FALLBACK_UNTOUCHED && off4k.writeLockCount == 0 && prog4k.doneSteps == 0,
                  "P03 R2 real 4K ExecuteHostPass under 16 MiB budget rejects BEFORE any write lock or pixel read");
            NativePasses_TestSetMemoryBudgets(0, 0, 0);
        }

        // P04 Round-2 Case N: Re-entrant NotifyPassReset mid-write cancels & restores, pointer reuse succeeds,
        //                     and 2,000 keys reclaim to 0 both on Reset and on Shutdown!
        {
            MockOffscreen off = makeMockOff(32, 32, false);
            const auto origBgr = off.bgr;
            off.cancelOnWriteMoveCount = 6; // triggers AFTER tile 0 written on move 5!
            off.resetPassObjOnWriteMove = &pass;
            MockProgress prog{};
            const int rcCan = runColorFilterMock(off, prog);
            CHECK(rcCan == NATIVE_PASS_RC_CANCELLED && prog.doneSteps == 0 && off.bgr == origBgr,
                  "P04 R2 re-entrant NotifyPassReset after tile 0 write returns CANCELLED (-3) and restores tile 0");

            // Same passObj address reused immediately after reset -> succeeds cleanly!
            off.cancelOnWriteMoveCount = -1;
            off.resetPassObjOnWriteMove = nullptr;
            MockProgress prog2{};
            const int rcReused = runColorFilterMock(off, prog2);
            CHECK(rcReused == NATIVE_PASS_RC_SUCCESS && prog2.doneSteps == 1 && off.bgr[2] == static_cast<uint8_t>(255 - 200),
                  "P04 R2 same passObj pointer address reused after reset executes cleanly");

            // 2,000 distinct pass objects -> map reclaims to 0!
            int fakeKeys[2000]{};
            for (int i = 0; i < 2000; ++i) {
                NativePasses_NotifyPassReset(&fakeKeys[i], 0);
            }
            CHECK(NativePasses_TestGetGenerationMapSize() == 0u,
                  "P04 R2 generation map size is 0 after active runs finish & resets");
            NativePasses_Shutdown();
            CHECK(NativePasses_TestGetGenerationMapSize() == 0u,
                  "P04 R2 generation map size is 0 after Shutdown");
            NativePasses_TestProbeDeviceInit();
        }
    }

    // ========================================================================
    // 11. R05 Device Lifecycle (Transient Fail -> Backoff -> Recovery -> DeviceRemoved -> Unsupported)
    // ========================================================================
    {
        NativePasses_Shutdown();
        NativePasses_ResetPerfStats();

        // 11a. Transient create failure + backoff skip + recovery after backoff elapses
        NativePasses_TestInjectDeviceFault(1 /*FailNextCreateTransient*/, 500);
        CHECK(NativePasses_TestProbeDeviceInit() == 0, "R05 first transient create failure returns 0");
        NativePassPerfStats st{};
        st.structSize = sizeof(st);
        CHECK(NativePasses_GetPerfStats(&st) == 1 && st.initState == 2u, "R05 state transitions to TransientFailure");
        // Immediate retry within backoff must be skipped (not spammed)
        CHECK(NativePasses_TestProbeDeviceInit() == 0, "R05 immediate retry within backoff returns 0");
        CHECK(NativePasses_GetPerfStats(&st) == 1 && st.backoffSkips >= 1u, "R05 backoff skip counted");
        // Advance clock past backoff -> recovers to Available!
        NativePasses_TestAdvanceClockMs(600);
        CHECK(NativePasses_TestProbeDeviceInit() == 1, "R05 recovers cleanly after backoff elapses");
        CHECK(NativePasses_GetPerfStats(&st) == 1 && st.initState == 1u, "R05 state transitions to Available");

        // 11b. Live DXGI_ERROR_DEVICE_REMOVED -> releases resources, current call fails, backoff, then rebuilds!
        NativePasses_TestInjectDeviceFault(3 /*SimulateDeviceRemoved*/, 500);
        CHECK(NativePasses_TestGaussianBlur(src.data(), dst.data(), nullptr, W, H, 4.0, 0) == 0,
              "R05 simulated device removed fails current pass cleanly");
        CHECK(NativePasses_GetPerfStats(&st) == 1 && st.deviceRemovedResets >= 1u && st.initState == 2u,
              "R05 device removed counted and entered backoff");
        NativePasses_TestAdvanceClockMs(600);
        CHECK(NativePasses_TestGaussianBlur(src.data(), dst.data(), nullptr, W, H, 4.0, 0) == 1,
              "R05 rebuilds device after backoff and executes filter");

        // 11c. Permanent Unsupported stays Unsupported even after advancing clock
        NativePasses_Shutdown();
        NativePasses_TestInjectDeviceFault(2 /*FailCreateUnsupported*/, 500);
        CHECK(NativePasses_TestProbeDeviceInit() == 0, "R05 unsupported failure returns 0");
        NativePasses_TestAdvanceClockMs(10000);
        CHECK(NativePasses_TestProbeDeviceInit() == 0, "R05 unsupported does not retry");
        CHECK(NativePasses_GetPerfStats(&st) == 1 && st.initState == 3u, "R05 state remains Unsupported");

        // Restore clean state
        NativePasses_Shutdown();
        NativePasses_TestInjectDeviceFault(0, 0);
        CHECK(NativePasses_TestProbeDeviceInit() == 1, "R05 clean re-init succeeds");
    }

    // ========================================================================
    // 12. P03 Memory Budget, Seamless Halo Tiling (256x256, Ultra-Narrow 4096x32, 4K) & Early Fallback
    // ========================================================================
    {
        NativePasses_ResetPerfStats();
        // 12a. 256x256 with feathered selection & alpha: forced 4+ tiles vs single-shot reference -> 0 LSB seam diff!
        const int TW = 256, TH = 256;
        auto img256 = MakeTestImage(TW, TH);
        std::vector<uint8_t> sel256(static_cast<size_t>(TW) * TH, 0u);
        for (int y = 40; y < 220; ++y)
            for (int x = 40; x < 220; ++x)
                sel256[static_cast<size_t>(y) * TW + x] = (x < 80) ? 128u : 255u;
        std::vector<uint8_t> refOut(img256.size(), 0u);
        std::vector<uint8_t> tiledOut(img256.size(), 0u);

        NativePasses_TestSetMemoryBudgets(128ULL * 1024 * 1024, 256ULL * 1024 * 1024, 4096);
        CHECK(NativePasses_TestGaussianBlur(img256.data(), refOut.data(), sel256.data(), TW, TH, 8.0, 0) == 1,
              "P03 single-shot 256x256 reference");

        // Tight budget forces tiling into multiple tiles with halo overlap
        NativePasses_TestSetMemoryBudgets(512ULL * 1024, 4ULL * 1024 * 1024, 160);
        int tileCount = 0;
        CHECK(NativePasses_TestGaussianBlurTiled(img256.data(), tiledOut.data(), sel256.data(), TW, TH, 8.0, 0, &tileCount) == 1,
              "P03 tiled 256x256 exec");
        CHECK(tileCount >= 4, "P03 forced tiling split into >= 4 tiles");
        int maxSeamErr = 0;
        for (size_t i = 0; i < refOut.size(); ++i) {
            maxSeamErr = std::max(maxSeamErr, std::abs(static_cast<int>(refOut[i]) - static_cast<int>(tiledOut[i])));
        }
        CHECK(maxSeamErr == 0, "P03 tiled output matches single-shot with 0 LSB seam/selection/alpha error");

        // 12b. Ultra-narrow strip (4096x32) with tile cap 512 -> tiles horizontally with 0 LSB error
        const int NW = 4096, NH = 32;
        auto strip = MakeTestImage(NW, NH);
        std::vector<uint8_t> stripRef(strip.size(), 0u);
        std::vector<uint8_t> stripTiled(strip.size(), 0u);
        NativePasses_TestSetMemoryBudgets(128ULL * 1024 * 1024, 256ULL * 1024 * 1024, 4096);
        CHECK(NativePasses_TestGaussianBlur(strip.data(), stripRef.data(), nullptr, NW, NH, 4.0, 0) == 1,
              "P03 4096x32 single-shot reference");
        NativePasses_TestSetMemoryBudgets(2ULL * 1024 * 1024, 16ULL * 1024 * 1024, 512);
        int stripTiles = 0;
        CHECK(NativePasses_TestGaussianBlurTiled(strip.data(), stripTiled.data(), nullptr, NW, NH, 4.0, 0, &stripTiles) == 1,
              "P03 4096x32 narrow-strip tiled exec");
        CHECK(stripTiles >= 8, "P03 4096x32 split into >= 8 horizontal tiles");
        int stripErr = 0;
        for (size_t i = 0; i < stripRef.size(); ++i) {
            stripErr = std::max(stripErr, std::abs(static_cast<int>(stripRef[i]) - static_cast<int>(stripTiled[i])));
        }
        CHECK(stripErr == 0, "P03 4096x32 narrow strip 0 LSB seam error");

        // 12c. 4K (3840x2160) tiled strictly inside 32 MiB CPU / 64 MiB VRAM cap!
        NativePasses_ResetPerfStats();
        NativePasses_TestSetMemoryBudgets(32ULL * 1024 * 1024, 64ULL * 1024 * 1024, 1024);
        const int K4W = 3840, K4H = 2160;
        std::vector<uint8_t> img4k(static_cast<size_t>(K4W) * K4H * 4u, 140u);
        std::vector<uint8_t> out4k(img4k.size(), 0u);
        int k4Tiles = 0;
        CHECK(NativePasses_TestGaussianBlurTiled(img4k.data(), out4k.data(), nullptr, K4W, K4H, 6.0, 0, &k4Tiles) == 1,
              "P03 4K tiled execution under 32MiB CPU / 64MiB VRAM cap");
        CHECK(k4Tiles >= 12, "P03 4K tiled into >= 12 tiles");
        NativePassPerfStats k4St{};
        k4St.structSize = sizeof(k4St);
        CHECK(NativePasses_GetPerfStats(&k4St) == 1 &&
              k4St.peakCpuScratchBytes <= 32ULL * 1024 * 1024 &&
              k4St.peakVramPoolBytes <= 64ULL * 1024 * 1024,
              "P03 4K peak CPU scratch <= 32MiB and peak VRAM pool <= 64MiB");
        std::printf("[P03] 4K (3840x2160) tiled: tiles=%d peakCpu=%.2f MiB peakVram=%.2f MiB\n",
                    k4Tiles,
                    static_cast<double>(k4St.peakCpuScratchBytes) / (1024.0 * 1024.0),
                    static_cast<double>(k4St.peakVramPoolBytes) / (1024.0 * 1024.0));

        // 12d. Impossible budget (smaller than minimal 64x64 tile) -> early safe CPU fallback (returns 0, 0 tiles)!
        NativePasses_TestSetMemoryBudgets(16ULL * 1024, 16ULL * 1024, 256);
        int impossibleTiles = -1;
        CHECK(NativePasses_TestGaussianBlurTiled(img256.data(), tiledOut.data(), nullptr, TW, TH, 8.0, 0, &impossibleTiles) == 0 &&
              impossibleTiles == 0,
              "P03 budget exhaustion triggers early safe fallback before allocating buffers");

        // Restore default budgets
        NativePasses_TestSetMemoryBudgets(0, 0, 0);
    }

    // ========================================================================
    // 13. R09 + P04 Cross-Thread Multi-Document Concurrent Preview & Latency Stats
    // ========================================================================
    {
        NativePasses_ResetPerfStats();
        std::atomic<int> threadFailures{0};
        auto workerFn = [&](int seed) {
            std::vector<uint8_t> wSrc = MakeTestImage(256, 256);
            std::vector<uint8_t> wDst(wSrc.size(), 0u);
            for (int iter = 0; iter < 10; ++iter) {
                if (NativePasses_TestGaussianBlur(wSrc.data(), wDst.data(), nullptr, 256, 256, 4.0 + (seed + iter) % 3, 0) != 1) {
                    threadFailures.fetch_add(1);
                }
            }
        };
        std::thread t1(workerFn, 1);
        std::thread t2(workerFn, 2);
        t1.join();
        t2.join();
        CHECK(threadFailures.load() == 0, "R09/P04 two concurrent document threads succeed with thread-safe D3D11 device");
        NativePassPerfStats mtSt{};
        mtSt.structSize = sizeof(mtSt);
        CHECK(NativePasses_GetPerfStats(&mtSt) == 1 && mtSt.crossThreadCallCount >= 20u,
              "R09 cross-thread execution tracked cleanly without D3D11_CREATE_DEVICE_SINGLETHREADED");

        // Trigger full shutdown so R09 Debug Layer drains InfoQueue + runs ReportLiveDeviceObjects
        NativePasses_Shutdown();

        NativePassPerfStats postSt{};
        postSt.structSize = sizeof(postSt);
        CHECK(NativePasses_GetPerfStats(&postSt) == 1, "R09 post-shutdown stats query succeeds");
        CHECK(postSt.generationMapSize == 0u, "R09/P04 generation map reclaimed on shutdown");

        wchar_t dbgReqEnv[8]{};
        const bool debugRequested =
            GetEnvironmentVariableW(L"CSPPLUS_D3D11_DEBUG", dbgReqEnv, 8) > 0 && dbgReqEnv[0] == L'1';
        wchar_t dbgStrictEnv[8]{};
        const bool debugRequired =
            GetEnvironmentVariableW(L"CSPPLUS_D3D11_DEBUG_REQUIRED", dbgStrictEnv, 8) > 0 && dbgStrictEnv[0] == L'1';
        if (debugRequired) {
            CHECK(postSt.debugLayerActive == 1u, "R09 D3D11 Debug Layer MUST be active when CSPPLUS_D3D11_DEBUG_REQUIRED=1");
        }
        if (debugRequested && postSt.debugLayerActive == 1u) {
            CHECK(postSt.debugCorruptionCount == 0u, "R09 D3D11 Debug Layer reports 0 corruption messages");
            CHECK(postSt.debugErrorCount == 0u, "R09 D3D11 Debug Layer reports 0 error messages");
            CHECK(postSt.debugWarningCount == 0u, "R09 D3D11 Debug Layer reports 0 warning messages");
            CHECK(postSt.debugLiveObjectLeaks == 0u, "R09 D3D11 ReportLiveDeviceObjects reports 0 live child object leaks");
        }
        std::printf("[R09/P04] 2-doc concurrent (20 passes): createTid=%u lastTid=%u crossThreadCalls=%u debugLayer=%u corrupt=%u errors=%u warnings=%u liveChildLeaks=%u mapReadbackUs=%llu\n",
                    mtSt.createThreadId, mtSt.lastExecThreadId, mtSt.crossThreadCallCount,
                    postSt.debugLayerActive, postSt.debugCorruptionCount, postSt.debugErrorCount,
                    postSt.debugWarningCount, postSt.debugLiveObjectLeaks,
                    static_cast<unsigned long long>(mtSt.totalMapReadbackUs));
    }

    NativePasses_Shutdown();
    std::printf("native_passes_tests: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
