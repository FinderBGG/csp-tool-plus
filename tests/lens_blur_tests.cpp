#include "LensProperties.h"
#include "LensKernel.h"
#include "LensBlur.h"
#include "Graphic/LensBlurContext.h"
#include "Graphic/D3D11Graphic.h"
#include <dxgi.h>
#include <wrl/client.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

static void require(bool ok, const char* msg) {
    if (!ok) {
        std::printf("FAIL: %s\n", msg);
        std::exit(1);
    }
}

// ============================================================================
// 1. SDK Property Registration & Ownership Tests
// ============================================================================
struct MockHostState {
    int liveStrings = 0;
    int liveProps = 0;
    int failAtCall = -1;
    int callIndex = 0;
    bool setPropCalled = false;
    bool setCbCalled = false;
    bool canPreview = false;
    int itemsAdded = 0;
    int enumItemsAdded = 0;
    int storeTrueCount = 0;
    int shapeDefault = -1;
    double radiusMin = 0, radiusMax = 0, radiusDef = 0;
    double roundMin = 0, roundMax = 0, roundDef = 0;
    int angleMin = 0, angleMax = 0, angleDef = 0;
    double brightMin = 0, brightMax = 0, brightDef = 0;

    TriglavPlugInInt Step() {
        return (++callIndex == failAtCall) ? kTriglavPlugInAPIResultFailed : kTriglavPlugInAPIResultSuccess;
    }
};
static MockHostState* gMock = nullptr;

static TriglavPlugInInt TRIGLAV_PLUGIN_API mStrUni(TriglavPlugInStringObject* out, const TriglavPlugInUniChar*, const TriglavPlugInInt) {
    if (gMock->Step() != kTriglavPlugInAPIResultSuccess) return kTriglavPlugInAPIResultFailed;
    *out = reinterpret_cast<TriglavPlugInStringObject>(new int(1));
    ++gMock->liveStrings;
    return kTriglavPlugInAPIResultSuccess;
}
static TriglavPlugInInt TRIGLAV_PLUGIN_API mStrId(TriglavPlugInStringObject* out, const TriglavPlugInInt, TriglavPlugInHostObject) {
    if (gMock->Step() != kTriglavPlugInAPIResultSuccess) return kTriglavPlugInAPIResultFailed;
    *out = reinterpret_cast<TriglavPlugInStringObject>(new int(1));
    ++gMock->liveStrings;
    return kTriglavPlugInAPIResultSuccess;
}
static TriglavPlugInInt TRIGLAV_PLUGIN_API mStrRel(TriglavPlugInStringObject s) {
    if (s) { delete reinterpret_cast<int*>(s); --gMock->liveStrings; }
    return kTriglavPlugInAPIResultSuccess;
}
static TriglavPlugInInt TRIGLAV_PLUGIN_API mPropCreate(TriglavPlugInPropertyObject* out) {
    if (gMock->Step() != kTriglavPlugInAPIResultSuccess) return kTriglavPlugInAPIResultFailed;
    *out = reinterpret_cast<TriglavPlugInPropertyObject>(new int(2));
    ++gMock->liveProps;
    return kTriglavPlugInAPIResultSuccess;
}
static TriglavPlugInInt TRIGLAV_PLUGIN_API mPropRel(TriglavPlugInPropertyObject p) {
    if (p) { delete reinterpret_cast<int*>(p); --gMock->liveProps; }
    return kTriglavPlugInAPIResultSuccess;
}
static TriglavPlugInInt TRIGLAV_PLUGIN_API mAddItem(TriglavPlugInPropertyObject, const TriglavPlugInInt key, const TriglavPlugInInt vt, const TriglavPlugInInt, const TriglavPlugInInt, TriglavPlugInStringObject, const TriglavPlugInChar) {
    if (gMock->Step() != kTriglavPlugInAPIResultSuccess) return kTriglavPlugInAPIResultFailed;
    if (key == lens_limits::KeyShape) require(vt == kTriglavPlugInPropertyValueTypeEnumeration, "shape enum");
    if (key == lens_limits::KeyAngle) require(vt == kTriglavPlugInPropertyValueTypeInteger, "angle integer");
    ++gMock->itemsAdded;
    return kTriglavPlugInAPIResultSuccess;
}
static TriglavPlugInInt TRIGLAV_PLUGIN_API mDecMin(TriglavPlugInPropertyObject, const TriglavPlugInInt key, const TriglavPlugInDouble v) {
    if (gMock->Step() != kTriglavPlugInAPIResultSuccess) return kTriglavPlugInAPIResultFailed;
    if (key == lens_limits::KeyRadius) gMock->radiusMin = v;
    if (key == lens_limits::KeyRoundness) gMock->roundMin = v;
    if (key == lens_limits::KeyBrightness) gMock->brightMin = v;
    return kTriglavPlugInAPIResultSuccess;
}
static TriglavPlugInInt TRIGLAV_PLUGIN_API mDecMax(TriglavPlugInPropertyObject, const TriglavPlugInInt key, const TriglavPlugInDouble v) {
    if (gMock->Step() != kTriglavPlugInAPIResultSuccess) return kTriglavPlugInAPIResultFailed;
    if (key == lens_limits::KeyRadius) gMock->radiusMax = v;
    if (key == lens_limits::KeyRoundness) gMock->roundMax = v;
    if (key == lens_limits::KeyBrightness) gMock->brightMax = v;
    return kTriglavPlugInAPIResultSuccess;
}
static TriglavPlugInInt TRIGLAV_PLUGIN_API mDecDef(TriglavPlugInPropertyObject, const TriglavPlugInInt key, const TriglavPlugInDouble v) {
    if (gMock->Step() != kTriglavPlugInAPIResultSuccess) return kTriglavPlugInAPIResultFailed;
    if (key == lens_limits::KeyRadius) gMock->radiusDef = v;
    if (key == lens_limits::KeyRoundness) gMock->roundDef = v;
    if (key == lens_limits::KeyBrightness) gMock->brightDef = v;
    return kTriglavPlugInAPIResultSuccess;
}
static TriglavPlugInInt TRIGLAV_PLUGIN_API mDecSet(TriglavPlugInPropertyObject, const TriglavPlugInInt, const TriglavPlugInDouble) {
    return gMock->Step();
}
static TriglavPlugInInt TRIGLAV_PLUGIN_API mDecGet(TriglavPlugInDouble*, TriglavPlugInPropertyObject, const TriglavPlugInInt) {
    return kTriglavPlugInAPIResultSuccess;
}
static TriglavPlugInInt TRIGLAV_PLUGIN_API mIntMin(TriglavPlugInPropertyObject, const TriglavPlugInInt key, const TriglavPlugInInt v) {
    if (gMock->Step() != kTriglavPlugInAPIResultSuccess) return kTriglavPlugInAPIResultFailed;
    if (key == lens_limits::KeyAngle) gMock->angleMin = v;
    return kTriglavPlugInAPIResultSuccess;
}
static TriglavPlugInInt TRIGLAV_PLUGIN_API mIntMax(TriglavPlugInPropertyObject, const TriglavPlugInInt key, const TriglavPlugInInt v) {
    if (gMock->Step() != kTriglavPlugInAPIResultSuccess) return kTriglavPlugInAPIResultFailed;
    if (key == lens_limits::KeyAngle) gMock->angleMax = v;
    return kTriglavPlugInAPIResultSuccess;
}
static TriglavPlugInInt TRIGLAV_PLUGIN_API mIntDef(TriglavPlugInPropertyObject, const TriglavPlugInInt key, const TriglavPlugInInt v) {
    if (gMock->Step() != kTriglavPlugInAPIResultSuccess) return kTriglavPlugInAPIResultFailed;
    if (key == lens_limits::KeyAngle) gMock->angleDef = v;
    return kTriglavPlugInAPIResultSuccess;
}
static TriglavPlugInInt TRIGLAV_PLUGIN_API mIntSet(TriglavPlugInPropertyObject, const TriglavPlugInInt, const TriglavPlugInInt) {
    return gMock->Step();
}
static TriglavPlugInInt TRIGLAV_PLUGIN_API mIntGet(TriglavPlugInInt*, TriglavPlugInPropertyObject, const TriglavPlugInInt) {
    return kTriglavPlugInAPIResultSuccess;
}
static TriglavPlugInInt TRIGLAV_PLUGIN_API mSetStore(TriglavPlugInPropertyObject, const TriglavPlugInInt, const TriglavPlugInBool v) {
    if (gMock->Step() != kTriglavPlugInAPIResultSuccess) return kTriglavPlugInAPIResultFailed;
    if (v == kTriglavPlugInBoolTrue) ++gMock->storeTrueCount;
    return kTriglavPlugInAPIResultSuccess;
}
static TriglavPlugInInt TRIGLAV_PLUGIN_API mAddEnum(TriglavPlugInPropertyObject, const TriglavPlugInInt, const TriglavPlugInInt, TriglavPlugInStringObject, const TriglavPlugInChar) {
    if (gMock->Step() != kTriglavPlugInAPIResultSuccess) return kTriglavPlugInAPIResultFailed;
    ++gMock->enumItemsAdded;
    return kTriglavPlugInAPIResultSuccess;
}
static TriglavPlugInInt TRIGLAV_PLUGIN_API mEnumDef(TriglavPlugInPropertyObject, const TriglavPlugInInt key, const TriglavPlugInInt v) {
    if (gMock->Step() != kTriglavPlugInAPIResultSuccess) return kTriglavPlugInAPIResultFailed;
    if (key == lens_limits::KeyShape) gMock->shapeDefault = v;
    return kTriglavPlugInAPIResultSuccess;
}
static TriglavPlugInInt TRIGLAV_PLUGIN_API mEnumSet(TriglavPlugInPropertyObject, const TriglavPlugInInt, const TriglavPlugInInt) {
    return gMock->Step();
}
static TriglavPlugInInt TRIGLAV_PLUGIN_API mEnumGet(TriglavPlugInInt*, TriglavPlugInPropertyObject, const TriglavPlugInInt) {
    return kTriglavPlugInAPIResultSuccess;
}
static TriglavPlugInInt TRIGLAV_PLUGIN_API mSetCat(TriglavPlugInHostObject, TriglavPlugInStringObject, const TriglavPlugInChar) { return gMock->Step(); }
static TriglavPlugInInt TRIGLAV_PLUGIN_API mSetName(TriglavPlugInHostObject, TriglavPlugInStringObject, const TriglavPlugInChar) { return gMock->Step(); }
static TriglavPlugInInt TRIGLAV_PLUGIN_API mSetPreview(TriglavPlugInHostObject, const TriglavPlugInBool v) {
    if (gMock->Step() != kTriglavPlugInAPIResultSuccess) return kTriglavPlugInAPIResultFailed;
    gMock->canPreview = (v == kTriglavPlugInBoolTrue);
    return kTriglavPlugInAPIResultSuccess;
}
static TriglavPlugInInt TRIGLAV_PLUGIN_API mSetTarget(TriglavPlugInHostObject, const TriglavPlugInInt*, const TriglavPlugInInt) { return gMock->Step(); }
static TriglavPlugInInt TRIGLAV_PLUGIN_API mSetProp(TriglavPlugInHostObject, TriglavPlugInPropertyObject) {
    if (gMock->Step() != kTriglavPlugInAPIResultSuccess) return kTriglavPlugInAPIResultFailed;
    gMock->setPropCalled = true;
    return kTriglavPlugInAPIResultSuccess;
}
static TriglavPlugInInt TRIGLAV_PLUGIN_API mSetCb(TriglavPlugInHostObject, TriglavPlugInPropertyCallBackProc, TriglavPlugInPtr) {
    if (gMock->Step() != kTriglavPlugInAPIResultSuccess) return kTriglavPlugInAPIResultFailed;
    gMock->setCbCalled = true;
    return kTriglavPlugInAPIResultSuccess;
}

static void DummyCb(TriglavPlugInInt*, TriglavPlugInPropertyObject, const TriglavPlugInInt, const TriglavPlugInInt, TriglavPlugInPtr) {}

static void TestPropertyRegistration() {
    TriglavPlugInStringService strSvc{};
    strSvc.createWithUnicodeStringProc = mStrUni;
    strSvc.createWithStringIDProc = mStrId;
    strSvc.releaseProc = mStrRel;

    TriglavPlugInPropertyService propSvc{};
    propSvc.createProc = mPropCreate;
    propSvc.releaseProc = mPropRel;
    propSvc.addItemProc = mAddItem;
    propSvc.setDecimalMinValueProc = mDecMin;
    propSvc.setDecimalMaxValueProc = mDecMax;
    propSvc.setDecimalDefaultValueProc = mDecDef;
    propSvc.setDecimalValueProc = mDecSet;
    propSvc.getDecimalValueProc = mDecGet;
    propSvc.setIntegerMinValueProc = mIntMin;
    propSvc.setIntegerMaxValueProc = mIntMax;
    propSvc.setIntegerDefaultValueProc = mIntDef;
    propSvc.setIntegerValueProc = mIntSet;
    propSvc.getIntegerValueProc = mIntGet;

    TriglavPlugInPropertyService2 propSvc2{};
    propSvc2.setItemStoreValueProc = mSetStore;
    propSvc2.addEnumerationItemProc = mAddEnum;
    propSvc2.setEnumerationDefaultValueProc = mEnumDef;
    propSvc2.setEnumerationValueProc = mEnumSet;
    propSvc2.getEnumerationValueProc = mEnumGet;

    TriglavPlugInFilterInitializeRecord initRec{};
    initRec.setFilterCategoryNameProc = mSetCat;
    initRec.setFilterNameProc = mSetName;
    initRec.setCanPreviewProc = mSetPreview;
    initRec.setTargetKindsProc = mSetTarget;
    initRec.setPropertyProc = mSetProp;
    initRec.setPropertyCallBackProc = mSetCb;

    TriglavPlugInServer server{};
    server.serviceSuite.stringService = &strSvc;
    server.serviceSuite.propertyService = &propSvc;
    server.serviceSuite.propertyService2 = &propSvc2;
    server.recordSuite.filterInitializeRecord = &initRec;

    MockHostState state{};
    gMock = &state;
    const bool ok = InitializeLensProperties(
        &server, nullptr, DummyCb,
        [](wchar_t*, unsigned, const wchar_t*, unsigned*) { return false; },
        [](const char*, int) {});
    require(ok, "lens properties registration succeeds");
    require(state.liveStrings == 0 && state.liveProps == 0, "no leaked strings or property objects");
    require(state.canPreview && state.setPropCalled && state.setCbCalled, "preview/prop/cb wired");
    require(state.itemsAdded == 5, "all 5 lens blur properties registered");
    require(state.enumItemsAdded == 6, "all 6 aperture polygon shapes (3..8)");
    require(state.storeTrueCount == 5, "all 5 properties stored");
    require(state.shapeDefault == 6, "default shape is hexagon (6)");
    require(state.radiusMin == 1.0 && state.radiusMax == 100.0 && state.radiusDef == 20.0, "radius 1..100 def 20");
    require(state.roundMin == 0.0 && state.roundMax == 100.0 && state.roundDef == 0.0, "roundness 0..100 def 0");
    require(state.angleMin == -180 && state.angleMax == 180 && state.angleDef == 0, "angle -180..180 def 0");
    require(state.brightMin == 0.0 && state.brightMax == 100.0 && state.brightDef == 20.0, "brightness 0..100 def 20");

    // Verify failure injection releases all resources cleanly at every single SDK step.
    const int totalCalls = state.callIndex;
    for (int failAt = 1; failAt <= totalCalls; ++failAt) {
        MockHostState failState{};
        failState.failAtCall = failAt;
        gMock = &failState;
        const bool okFail = InitializeLensProperties(
            &server, nullptr, DummyCb,
            [](wchar_t*, unsigned, const wchar_t*, unsigned*) { return false; },
            [](const char*, int) {});
        require(!okFail, "failure injected must return false");
        require(failState.liveStrings == 0 && failState.liveProps == 0, "cleanup on failure leaks nothing");
    }
    std::printf("[PASS] LensProperties registration & cleanup (%d failure points)\n", totalCalls);
}

// ============================================================================
// 2. LensKernel Disjoint Exact Box Decomposition Tests
// ============================================================================
static void VerifyKernelPlanExact(double radius, int sides, double roundness, int angleDeg) {
    const auto plan = lens_kernel::BuildLensKernelPlan(radius, sides, roundness, angleDeg);
    const int iR = plan.intRadius;
    const int side = 2 * iR + 1;
    require(plan.totalPixels >= 1, "kernel has >= 1 pixel");

    std::vector<int> cover(static_cast<size_t>(side) * side, 0);
    auto stamp = [&](uint32_t begin, uint32_t count, int bw, int bh) {
        for (uint32_t k = 0; k < count; ++k) {
            const auto t = plan.taps[begin + k];
            for (int j = 0; j < bh; ++j) {
                for (int i = 0; i < bw; ++i) {
                    const int x = t.dx + i + iR;
                    const int y = t.dy + j + iR;
                    require(x >= 0 && x < side && y >= 0 && y < side, "tap inside kernel bounds");
                    cover[static_cast<size_t>(y) * side + x] += 1;
                }
            }
        }
    };
    uint32_t off = 0;
    stamp(off, plan.count16x16, 16, 16); off += plan.count16x16;
    stamp(off, plan.count16x4,  16,  4); off += plan.count16x4;
    stamp(off, plan.count4x4,    4,  4); off += plan.count4x4;
    stamp(off, plan.count4x1,    4,  1); off += plan.count4x1;
    stamp(off, plan.count1x4,    1,  4); off += plan.count1x4;
    stamp(off, plan.count1x1,    1,  1); off += plan.count1x1;
    require(off == plan.taps.size(), "tap offsets sum to taps.size()");

    int coveredTotal = 0;
    for (size_t idx = 0; idx < cover.size(); ++idx) {
        require(cover[idx] == static_cast<int>(plan.mask[idx]), "disjoint exact coverage matches mask 1:1");
        coveredTotal += cover[idx];
    }
    require(coveredTotal == plan.totalPixels, "covered total matches totalPixels");
}

static void TestKernelDecomposer() {
    for (int sides = 3; sides <= 8; ++sides) {
        for (double r : { 1.0, 5.0, 17.5, 40.0, 100.0 }) {
            for (double round : { 0.0, 50.0, 100.0 }) {
                for (int ang : { -180, -45, 0, 30, 137 }) {
                    VerifyKernelPlanExact(r, sides, round, ang);
                }
            }
        }
    }
    // Check worst-case tap count at R=100, roundness=100 (full disk: 31,416 pixels).
    const auto worst = lens_kernel::BuildLensKernelPlan(100.0, 6, 100.0, 0);
    std::printf("[PASS] LensKernel disjoint exact coverage (R=100 disk: %d px -> %zu taps: 16x16=%u, 16x4=%u, 4x4=%u, 4x1=%u, 1x4=%u, 1x1=%u)\n",
        worst.totalPixels, worst.taps.size(),
        worst.count16x16, worst.count16x4, worst.count4x4, worst.count4x1, worst.count1x4, worst.count1x1);
    require(worst.taps.size() <= 1200, "R=100 disk decomposes into <= 1200 taps");
}

// ============================================================================
// 3. Independent CPU Brute-Force Reference of CSP PWLensBlurFilterPass
// ============================================================================
static std::vector<uint8_t> CpuReferenceLensBlur(
    const std::vector<uint8_t>& bgra,
    int inW, int inH,
    int outOffX, int outOffY,
    int outW, int outH,
    const std::vector<uint8_t>& selBgra, // empty => full selection
    int sides, double radius, double roundness, int angleDeg, double brightness)
{
    const auto plan = lens_kernel::BuildLensKernelPlan(radius, sides, roundness, angleDeg);
    const int iR = plan.intRadius;
    const int side = 2 * iR + 1;
    const double gamma = lens_kernel::ComputeGamma(brightness);
    const double invGamma = 1.0 / gamma;

    std::vector<std::pair<int, int>> offsets;
    offsets.reserve(plan.totalPixels);
    for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) {
            if (plan.mask[static_cast<size_t>(y) * side + x]) {
                offsets.push_back({ x - iR, y - iR });
            }
        }
    }

    std::vector<uint8_t> out(static_cast<size_t>(outW) * outH * 4, 0);
    for (int ty = 0; ty < outH; ++ty) {
        for (int tx = 0; tx < outW; ++tx) {
            const int sx = outOffX + tx;
            const int sy = outOffY + ty;
            const size_t srcIdx = (static_cast<size_t>(sy) * inW + sx) * 4;
            const size_t dstIdx = (static_cast<size_t>(ty) * outW + tx) * 4;

            const double selA = selBgra.empty() ? 1.0 : (selBgra[dstIdx + 2] / 255.0);
            if (selA <= 0.0) {
                std::memcpy(&out[dstIdx], &bgra[srcIdx], 4);
                continue;
            }

            double sumB = 0.0, sumG = 0.0, sumR = 0.0, sumA = 0.0;
            int valid = 0;
            for (const auto& [dx, dy] : offsets) {
                const int nx = sx + dx;
                const int ny = sy + dy;
                if (nx < 0 || nx >= inW || ny < 0 || ny >= inH) continue;
                ++valid;
                const size_t nIdx = (static_cast<size_t>(ny) * inW + nx) * 4;
                const double a = bgra[nIdx + 3] / 255.0;
                if (a <= 0.0) continue;
                const double b = bgra[nIdx + 0] / 255.0;
                const double g = bgra[nIdx + 1] / 255.0;
                const double r = bgra[nIdx + 2] / 255.0;
                sumB += (b > 0.0 ? std::pow(b, gamma) : 0.0) * a;
                sumG += (g > 0.0 ? std::pow(g, gamma) : 0.0) * a;
                sumR += (r > 0.0 ? std::pow(r, gamma) : 0.0) * a;
                sumA += a;
            }

            double blurPB = 0.0, blurPG = 0.0, blurPR = 0.0, blurA = 0.0;
            if (valid > 0 && sumA > 1e-7) {
                blurA = std::clamp(sumA / valid, 0.0, 1.0);
                const double ob = sumB > 0.0 ? std::clamp(std::pow(sumB / sumA, invGamma), 0.0, 1.0) : 0.0;
                const double og = sumG > 0.0 ? std::clamp(std::pow(sumG / sumA, invGamma), 0.0, 1.0) : 0.0;
                const double orr = sumR > 0.0 ? std::clamp(std::pow(sumR / sumA, invGamma), 0.0, 1.0) : 0.0;
                blurPB = ob * blurA;
                blurPG = og * blurA;
                blurPR = orr * blurA;
            }

            const double origA = bgra[srcIdx + 3] / 255.0;
            const double origPB = (bgra[srcIdx + 0] / 255.0) * origA;
            const double origPG = (bgra[srcIdx + 1] / 255.0) * origA;
            const double origPR = (bgra[srcIdx + 2] / 255.0) * origA;

            const double outA = origA + (blurA - origA) * selA;
            const double outPB = origPB + (blurPB - origPB) * selA;
            const double outPG = origPG + (blurPG - origPG) * selA;
            const double outPR = origPR + (blurPR - origPR) * selA;

            if (outA > 1e-6) {
                out[dstIdx + 0] = static_cast<uint8_t>(std::clamp(outPB / outA, 0.0, 1.0) * 255.0 + 0.5);
                out[dstIdx + 1] = static_cast<uint8_t>(std::clamp(outPG / outA, 0.0, 1.0) * 255.0 + 0.5);
                out[dstIdx + 2] = static_cast<uint8_t>(std::clamp(outPR / outA, 0.0, 1.0) * 255.0 + 0.5);
                out[dstIdx + 3] = static_cast<uint8_t>(std::clamp(outA, 0.0, 1.0) * 255.0 + 0.5);
            }
        }
    }
    return out;
}

static void TestGpuParityAndPerformance() {
    require(D3D11Graphic::Init(), "D3D11 hardware device init");

    // Test 1: Rich synthetic test image including dark regions next to 255 highlights (catastrophic cancellation test!),
    // transparent regions, semi-transparent gradients, and sharp canvas borders.
    const int W = 96, H = 80;
    std::vector<uint8_t> src(static_cast<size_t>(W) * H * 4, 0);
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            const size_t i = (static_cast<size_t>(y) * W + x) * 4;
            if (x < 12 && y < 12) {
                // Fully transparent corner
                src[i + 0] = 0; src[i + 1] = 0; src[i + 2] = 0; src[i + 3] = 0;
            } else if ((x == 48 && y == 40) || (x == 20 && y == 60)) {
                // Bright point highlight (bokeh emitter)
                src[i + 0] = 255; src[i + 1] = 240; src[i + 2] = 255; src[i + 3] = 255;
            } else {
                // Dark nuanced background + semi-transparent band
                src[i + 0] = static_cast<uint8_t>((x * 7 + y * 3) % 45 + 3);
                src[i + 1] = static_cast<uint8_t>((x * 5 + y * 11) % 60 + 2);
                src[i + 2] = static_cast<uint8_t>((x * 13 + y * 2) % 50 + 1);
                src[i + 3] = (y > 60) ? 128 : 255;
            }
        }
    }

    Texture origTex(Texture::B8G8R8A8);
    require(origTex.Resize(W, H, src.data()), "upload src");
    uint32_t white = 0xffffffffu;
    Texture fullSel(Texture::B8G8R8A8);
    require(fullSel.Resize(1, 1, &white), "upload full selection");
    RenderTexture rt;
    require(rt.Resize(W, H), "alloc rt");

    struct Case { int sides; double radius; double roundness; int angle; double brightness; };
    const Case cases[] = {
        { 6,  1.0,   0.0,   0,  20.0 },
        { 3,  8.0,   0.0, -45,   0.0 },
        { 5, 14.0,  40.0,  30,  20.0 },
        { 6, 22.0,   0.0,   0, 100.0 }, // Max gamma=22.2 right next to dark pixels: proves ZERO cancellation!
        { 7, 25.0,  25.0, 120,  65.0 },
        { 8, 30.0, 100.0, 180, 100.0 }, // Circle with 16x16 + 16x4 + 4x4 + 4x1 + 1x1 + border fallback
    };

    uint64_t gen = 1;
    for (const auto& c : cases) {
        require(LensBlurContext::GetIns().BindAndDraw(
            &rt, &origTex, &fullSel, gen,
            c.sides, c.radius, c.roundness, c.angle, c.brightness,
            0, 0, 0, 0), "GPU BindAndDraw");
        std::vector<uint8_t> gpuOut(static_cast<size_t>(W) * H * 4, 0);
        require(rt.CopyToMem(gpuOut.data(), true), "GPU readback");

        const auto cpuRef = CpuReferenceLensBlur(
            src, W, H, 0, 0, W, H, {},
            c.sides, c.radius, c.roundness, c.angle, c.brightness);

        int maxDiff = 0;
        for (size_t k = 0; k < gpuOut.size(); ++k) {
            const int d = std::abs(int(gpuOut[k]) - int(cpuRef[k]));
            if (d > maxDiff) maxDiff = d;
        }
        std::printf("[PASS] GPU vs CPU parity (sides=%d, R=%.1f, round=%.0f, ang=%d, bright=%.0f): maxDiff=%d LSB\n",
            c.sides, c.radius, c.roundness, c.angle, c.brightness, maxDiff);
        require(maxDiff <= 1, "GPU output matches CPU reference within <= 1 LSB everywhere (interior + borders + max gamma)");
    }

    // Test 2: Sub-rectangle selection with feathered mask
    const int subX = 16, subY = 14, subW = 48, subH = 40;
    std::vector<uint8_t> selMask(static_cast<size_t>(subW) * subH * 4, 0);
    for (int y = 0; y < subH; ++y) {
        for (int x = 0; x < subW; ++x) {
            const size_t i = (static_cast<size_t>(y) * subW + x) * 4;
            const uint8_t m = (x < 8) ? 0u : ((x < 24) ? 128u : 255u);
            selMask[i + 0] = m; selMask[i + 1] = m; selMask[i + 2] = m; selMask[i + 3] = 255u;
        }
    }
    Texture selTex(Texture::B8G8R8A8);
    require(selTex.Resize(subW, subH, selMask.data()), "upload partial mask");
    RenderTexture subRt;
    require(subRt.Resize(subW, subH), "alloc subRt");
    require(LensBlurContext::GetIns().BindAndDraw(
        &subRt, &origTex, &selTex, gen,
        6, 18.0, 15.0, 20, 40.0,
        0, 0, subX, subY), "GPU sub-rect selection draw");
    std::vector<uint8_t> subGpu(static_cast<size_t>(subW) * subH * 4, 0);
    require(subRt.CopyToMem(subGpu.data(), true), "subRt readback");
    const auto subRef = CpuReferenceLensBlur(
        src, W, H, subX, subY, subW, subH, selMask,
        6, 18.0, 15.0, 20, 40.0);
    int subMaxDiff = 0;
    for (size_t k = 0; k < subGpu.size(); ++k) {
        const int d = std::abs(int(subGpu[k]) - int(subRef[k]));
        if (d > subMaxDiff) subMaxDiff = d;
    }
    std::printf("[PASS] GPU sub-rect & feathered selection mask parity: maxDiff=%d LSB\n", subMaxDiff);
    require(subMaxDiff <= 1, "sub-rect selection matches CPU reference <= 1 LSB");

    // Test 3 (P01): Adapter/Driver + Cold Start + 100-frame P50/P95 Interactive Preview & Full Commit Parity
    {
        auto dev = D3D11Graphic::GetDevice();
        if (dev) {
            Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDev;
            Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
            if (SUCCEEDED(dev->QueryInterface(IID_PPV_ARGS(&dxgiDev))) &&
                SUCCEEDED(dxgiDev->GetAdapter(&adapter))) {
                DXGI_ADAPTER_DESC desc{};
                LARGE_INTEGER umdVer{};
                if (SUCCEEDED(adapter->GetDesc(&desc))) {
                    const bool hasVer = SUCCEEDED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &umdVer));
                    const uint64_t v = static_cast<uint64_t>(umdVer.QuadPart);
                    std::printf("[P01 ADAPTER] %ls | VRAM=%.0f MiB | UMD=%u.%u.%u.%u\n",
                        desc.Description,
                        static_cast<double>(desc.DedicatedVideoMemory) / (1024.0 * 1024.0),
                        hasVer ? static_cast<unsigned>((v >> 48) & 0xFFFFu) : 0u,
                        hasVer ? static_cast<unsigned>((v >> 32) & 0xFFFFu) : 0u,
                        hasVer ? static_cast<unsigned>((v >> 16) & 0xFFFFu) : 0u,
                        hasVer ? static_cast<unsigned>(v & 0xFFFFu) : 0u);
                }
            }
        }
    }

    const int BW = 1920, BH = 1080;
    std::vector<uint8_t> big(static_cast<size_t>(BW) * BH * 4, 128);
    for (int y = 0; y < BH; ++y) {
        for (int x = 0; x < BW; ++x) {
            const size_t i = (static_cast<size_t>(y) * BW + x) * 4;
            big[i + 0] = static_cast<uint8_t>((x * 255) / BW);
            big[i + 1] = static_cast<uint8_t>((y * 255) / BH);
            big[i + 2] = static_cast<uint8_t>(((x ^ y) & 0xFF));
            big[i + 3] = 255u;
        }
    }
    Texture bigTex(Texture::B8G8R8A8);
    RenderTexture bigRt;
    require(bigTex.Resize(BW, BH, big.data()), "upload 1080p");
    require(bigRt.Resize(BW, BH), "alloc 1080p rt");
    std::vector<uint8_t> bigOut(static_cast<size_t>(BW) * BH * 4, 0);

    auto measureSingleFrame = [&](double radius, double roundness, int angle, LensRenderQuality q,
                                  uint64_t frameGen, LensBlurFrameTiming& outT, double& outWaitPlusRbMs, double& outEstRbMs, double& outTotalMs) {
        const auto t0 = std::chrono::steady_clock::now();
        require(LensBlurContext::GetIns().BindAndDraw(
            &bigRt, &bigTex, &fullSel, frameGen,
            6, radius, roundness, angle, 20.0, 0, 0, 0, 0, q, &outT), "1080p BindAndDraw");
        const auto t1 = std::chrono::steady_clock::now();
        require(bigRt.CopyToMem(bigOut.data(), true), "1080p readback");
        const auto t2 = std::chrono::steady_clock::now();
        outWaitPlusRbMs = std::chrono::duration<double, std::milli>(t2 - t1).count();
        outTotalMs = std::chrono::duration<double, std::milli>(t2 - t0).count();
        // Resolve GPU hardware timestamps AFTER frame wall-clock so query-retirement latency does not inflate Total.
        LensBlurContext::GetIns().ResolveLastGpuTiming(outT);
        outEstRbMs = outT.gpuTimestampValid ? (std::max)(0.0, outWaitPlusRbMs - outT.totalGpuMs) : outWaitPlusRbMs;
    };

    // Cold-start report (separately for InteractivePreview vs Full exact)
    LensBlurFrameTiming coldPrevT{}, coldFullT{};
    double coldPrevWrb = 0.0, coldPrevRb = 0.0, coldPrevTot = 0.0;
    double coldFullWrb = 0.0, coldFullRb = 0.0, coldFullTot = 0.0;
    ++gen;
    measureSingleFrame(100.0, 0.0, 0, LensRenderQuality::InteractivePreview, gen, coldPrevT, coldPrevWrb, coldPrevRb, coldPrevTot);
    measureSingleFrame(100.0, 0.0, 0, LensRenderQuality::Full, gen, coldFullT, coldFullWrb, coldFullRb, coldFullTot);
    std::printf("[P01 COLD] 1920x1080 R=100 InteractivePreview(scale=%d): total=%.2f ms (submit=%.2f gpu=%.2f [prep=%.2f gather=%.2f up=%.2f] wait+rb=%.2f est_rb=%.2f)\n",
        coldPrevT.previewScale, coldPrevTot, coldPrevT.cpuSubmitMs, coldPrevT.totalGpuMs, coldPrevT.prepMs, coldPrevT.gatherMs, coldPrevT.upsampleMs, coldPrevWrb, coldPrevRb);
    std::printf("[P01 COLD] 1920x1080 R=100 FullExact(scale=%d):          total=%.2f ms (submit=%.2f gpu=%.2f [prep=%.2f gather=%.2f] wait+rb=%.2f est_rb=%.2f)\n",
        coldFullT.previewScale, coldFullTot, coldFullT.cpuSubmitMs, coldFullT.totalGpuMs, coldFullT.prepMs, coldFullT.gatherMs, coldFullWrb, coldFullRb);

    // 100-frame InteractivePreview benchmark across R=20, R=50, R=96, R=100
    const double testRadii[] = { 20.0, 50.0, 96.0, 100.0 };
    constexpr int kFrames = 100;
    for (double baseR : testRadii) {
        std::vector<double> totals, wrbs, gpus, preps, gathers, ups, rbs;
        totals.reserve(kFrames); wrbs.reserve(kFrames); gpus.reserve(kFrames); preps.reserve(kFrames);
        gathers.reserve(kFrames); ups.reserve(kFrames); rbs.reserve(kFrames);
        int usedScale = 1;
        for (int f = 0; f < kFrames; ++f) {
            const double r = std::clamp(baseR - static_cast<double>(f % 4), 1.0, 100.0);
            const double rnd = static_cast<double>((f * 7) % 40);
            const int ang = (f * 3) % 60;
            LensBlurFrameTiming ft{};
            double wrbMs = 0.0, rbMs = 0.0, totMs = 0.0;
            measureSingleFrame(r, rnd, ang, LensRenderQuality::InteractivePreview, gen, ft, wrbMs, rbMs, totMs);
            usedScale = ft.previewScale;
            totals.push_back(totMs);
            wrbs.push_back(wrbMs);
            if (ft.gpuTimestampValid) {
                gpus.push_back(ft.totalGpuMs);
                preps.push_back(ft.prepMs);
                gathers.push_back(ft.gatherMs);
                ups.push_back(ft.upsampleMs);
            }
            rbs.push_back(rbMs);
        }
        auto pct = [](std::vector<double>& v, double p) {
            if (v.empty()) return 0.0;
            std::sort(v.begin(), v.end());
            const size_t idx = std::min(v.size() - 1, static_cast<size_t>(std::floor(p * static_cast<double>(v.size() - 1))));
            return v[idx];
        };
        const double p50 = pct(totals, 0.50);
        const double p95 = pct(totals, 0.95);
        const double wrbP50 = pct(wrbs, 0.50);
        const double gpuP50 = pct(gpus, 0.50);
        const double prepP50 = pct(preps, 0.50);
        const double gatherP50 = pct(gathers, 0.50);
        const double upP50 = pct(ups, 0.50);
        const double rbP50 = pct(rbs, 0.50);
        std::printf("[P01 100F] 1920x1080 R=%.0f InteractivePreview(scale=%d): P50=%.2f ms P95=%.2f ms | GPU=%.2f ms (prep=%.2f gather=%.2f up=%.2f, valid=%zu/100) | Wait+RB=%.2f ms (estRB=%.2f ms)\n",
            baseR, usedScale, p50, p95, gpuP50, prepP50, gatherP50, upP50, gpus.size(), wrbP50, rbP50);
        require(!gpus.empty(), "P01 GPU timestamp queries produced valid samples");
        if (baseR >= 50.0) {
            require(usedScale >= 2, "P01 large radius interactive preview activates adaptive downscale");
            require(p50 < 16.67, "P01 large radius interactive preview P50 stays within 16.67ms (60 FPS) budget");
        }
    }

    // Comparable single-line [PERF] summary (InteractivePreview vs FullExact)
    LensBlurFrameTiming prev96T{}, prev20T{}, full96T{};
    double prev96W = 0.0, prev96Rb = 0.0, prev96Tot = 0.0;
    double prev20W = 0.0, prev20Rb = 0.0, prev20Tot = 0.0;
    double full96W = 0.0, full96Rb = 0.0, full96Tot = 0.0;
    measureSingleFrame(96.0, 20.0, 15, LensRenderQuality::InteractivePreview, gen, prev96T, prev96W, prev96Rb, prev96Tot);
    measureSingleFrame(20.0, 0.0, 0, LensRenderQuality::InteractivePreview, gen, prev20T, prev20W, prev20Rb, prev20Tot);
    measureSingleFrame(96.0, 20.0, 15, LensRenderQuality::Full, gen, full96T, full96W, full96Rb, full96Tot);
    std::printf("[PERF] 1920x1080 LensBlur InteractivePreview: R=100 cold=%.2f ms, R=96 warm=%.2f ms (Full=%.2f ms [gpu=%.2f wait+rb=%.2f]), R=20 warm=%.2f ms\n",
        coldPrevTot, prev96Tot, full96Tot, full96T.totalGpuMs, full96W, prev20Tot);

    // Final-frame exact commit parity check RIGHT AFTER interactive preview drag (proves zero preview cache contamination!)
    require(LensBlurContext::GetIns().BindAndDraw(
        &subRt, &origTex, &selTex, 1,
        6, 18.0, 15.0, 20, 40.0,
        0, 0, subX, subY, LensRenderQuality::InteractivePreview), "preview drag before final commit");
    require(LensBlurContext::GetIns().BindAndDraw(
        &subRt, &origTex, &selTex, 1,
        6, 18.0, 15.0, 20, 40.0,
        0, 0, subX, subY, LensRenderQuality::Full), "final commit exact draw after preview");
    std::vector<uint8_t> finalAfterPrev(static_cast<size_t>(subW) * subH * 4, 0);
    require(subRt.CopyToMem(finalAfterPrev.data(), true), "final commit readback");
    int finalMaxDiff = 0;
    for (size_t k = 0; k < finalAfterPrev.size(); ++k) {
        finalMaxDiff = std::max(finalMaxDiff, std::abs(int(finalAfterPrev[k]) - int(subRef[k])));
    }
    std::printf("[PASS] P01 final-frame commit after preview drag parity: maxDiff=%d LSB\n", finalMaxDiff);
    require(finalMaxDiff <= 1, "P01 final commit after interactive preview matches CPU reference <= 1 LSB");

    LensBlurContext::ShutDown();
    D3D11Graphic::ShutDown();
}

int main() {
    TestPropertyRegistration();
    TestKernelDecomposer();
    TestGpuParityAndPerformance();
    std::printf("ALL LENS BLUR TESTS PASSED.\n");
    return 0;
}
