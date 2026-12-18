#include "BlurInputPlan.h"
#include "RadialProperties.h"
#include "RadialBlur.h"
#include "Graphic/RadialBlurContext.h"
#include "Graphic/D3D11Graphic.h"
#include <algorithm>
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
// 1. BlurInputPlan tests
// ============================================================================
static void TestInputPlan() {
    BlurInputPlan plan;
    // Full canvas fits easily (2048x2048 with small selection)
    require(plan.Build(2048, 2048, { 400, 300, 800, 700 }, true), "2k selection plan");
    require(plan.inputRect.left == 0 && plan.inputRect.top == 0 &&
            plan.inputRect.right == 2048 && plan.inputRect.bottom == 2048, "full canvas uploaded");
    require(plan.outputRect.left == 400 && plan.outputRect.right == 800, "output sized to selection");
    require(plan.estimatedWorkingBytes <= smooth_blur_limits::WorkingSetBudget, "under 512MiB");

    // Ultra-large 14000x14000 canvas with small selection falls back to generous padded region <= 512MiB
    require(plan.Build(14000, 14000, { 6500, 6500, 7500, 7500 }, true), "14k padded fallback");
    require(plan.inputRect.left < 6500 && plan.inputRect.right > 7500, "padded around selection");
    require(plan.estimatedWorkingBytes <= smooth_blur_limits::WorkingSetBudget, "fallback under budget");

    // Invalid rects rejected
    require(!plan.Build(0, 100, { 0, 0, 10, 10 }, false), "zero width rejected");
    require(!plan.Build(100, 100, { 50, 50, 50, 60 }, false), "empty selection rejected");
    require(!plan.Build(100, 100, { -1, 0, 10, 10 }, false), "negative left rejected");
    require(!plan.Build(20000, 20000, { 0, 0, 20000, 20000 }, false), "oversized output rejected");
}

// ============================================================================
// 2. SDK Property Registration & Ownership Tests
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
    int pointDefaultKind = 0;
    int pointMinMaxKind = 0;
    double decMin = 0, decMax = 0, decDef = 0;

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
static TriglavPlugInInt TRIGLAV_PLUGIN_API mAddItem(TriglavPlugInPropertyObject, const TriglavPlugInInt key, const TriglavPlugInInt vt, const TriglavPlugInInt vk, const TriglavPlugInInt ik, TriglavPlugInStringObject, const TriglavPlugInChar) {
    if (gMock->Step() != kTriglavPlugInAPIResultSuccess) return kTriglavPlugInAPIResultFailed;
    if (key == radial_limits::KeyCenter) {
        require(vt == kTriglavPlugInPropertyValueTypePoint, "center is Point");
        require(ik == kTriglavPlugInPropertyInputKindCanvas, "center uses Canvas crosshair");
    }
    if (key == radial_limits::KeyAmount) {
        require(vt == kTriglavPlugInPropertyValueTypeDecimal && vk == kTriglavPlugInPropertyValueKindPixel, "amount is Decimal Pixel");
    }
    ++gMock->itemsAdded;
    return kTriglavPlugInAPIResultSuccess;
}
static TriglavPlugInInt TRIGLAV_PLUGIN_API mDecMin(TriglavPlugInPropertyObject, const TriglavPlugInInt, const TriglavPlugInDouble v) {
    if (gMock->Step() != kTriglavPlugInAPIResultSuccess) return kTriglavPlugInAPIResultFailed;
    gMock->decMin = v;
    return kTriglavPlugInAPIResultSuccess;
}
static TriglavPlugInInt TRIGLAV_PLUGIN_API mDecMax(TriglavPlugInPropertyObject, const TriglavPlugInInt, const TriglavPlugInDouble v) {
    if (gMock->Step() != kTriglavPlugInAPIResultSuccess) return kTriglavPlugInAPIResultFailed;
    gMock->decMax = v;
    return kTriglavPlugInAPIResultSuccess;
}
static TriglavPlugInInt TRIGLAV_PLUGIN_API mDecDef(TriglavPlugInPropertyObject, const TriglavPlugInInt, const TriglavPlugInDouble v) {
    if (gMock->Step() != kTriglavPlugInAPIResultSuccess) return kTriglavPlugInAPIResultFailed;
    gMock->decDef = v;
    return kTriglavPlugInAPIResultSuccess;
}
static TriglavPlugInInt TRIGLAV_PLUGIN_API mDecSet(TriglavPlugInPropertyObject, const TriglavPlugInInt, const TriglavPlugInDouble) { return gMock->Step(); }
static TriglavPlugInInt TRIGLAV_PLUGIN_API mDecGet(TriglavPlugInDouble*, TriglavPlugInPropertyObject, const TriglavPlugInInt) { return kTriglavPlugInAPIResultSuccess; }
static TriglavPlugInInt TRIGLAV_PLUGIN_API mStore(TriglavPlugInPropertyObject, const TriglavPlugInInt, const TriglavPlugInBool b) {
    if (gMock->Step() != kTriglavPlugInAPIResultSuccess) return kTriglavPlugInAPIResultFailed;
    if (b) ++gMock->storeTrueCount;
    return kTriglavPlugInAPIResultSuccess;
}
static TriglavPlugInInt TRIGLAV_PLUGIN_API mEnumAdd(TriglavPlugInPropertyObject, const TriglavPlugInInt, const TriglavPlugInInt, TriglavPlugInStringObject, const TriglavPlugInChar) {
    if (gMock->Step() != kTriglavPlugInAPIResultSuccess) return kTriglavPlugInAPIResultFailed;
    ++gMock->enumItemsAdded;
    return kTriglavPlugInAPIResultSuccess;
}
static TriglavPlugInInt TRIGLAV_PLUGIN_API mEnumDef(TriglavPlugInPropertyObject, const TriglavPlugInInt, const TriglavPlugInInt) { return gMock->Step(); }
static TriglavPlugInInt TRIGLAV_PLUGIN_API mEnumSet(TriglavPlugInPropertyObject, const TriglavPlugInInt, const TriglavPlugInInt) { return gMock->Step(); }
static TriglavPlugInInt TRIGLAV_PLUGIN_API mEnumGet(TriglavPlugInInt*, TriglavPlugInPropertyObject, const TriglavPlugInInt) { return kTriglavPlugInAPIResultSuccess; }
static TriglavPlugInInt TRIGLAV_PLUGIN_API mPtDefKind(TriglavPlugInPropertyObject, const TriglavPlugInInt, const TriglavPlugInInt k) {
    if (gMock->Step() != kTriglavPlugInAPIResultSuccess) return kTriglavPlugInAPIResultFailed;
    gMock->pointDefaultKind = k;
    return kTriglavPlugInAPIResultSuccess;
}
static TriglavPlugInInt TRIGLAV_PLUGIN_API mPtMinMaxKind(TriglavPlugInPropertyObject, const TriglavPlugInInt, const TriglavPlugInInt k) {
    if (gMock->Step() != kTriglavPlugInAPIResultSuccess) return kTriglavPlugInAPIResultFailed;
    gMock->pointMinMaxKind = k;
    return kTriglavPlugInAPIResultSuccess;
}
static TriglavPlugInInt TRIGLAV_PLUGIN_API mPtGet(TriglavPlugInPoint*, TriglavPlugInPropertyObject, const TriglavPlugInInt) { return kTriglavPlugInAPIResultSuccess; }
static TriglavPlugInInt TRIGLAV_PLUGIN_API mSetCat(TriglavPlugInHostObject, TriglavPlugInStringObject, const TriglavPlugInChar) { return gMock->Step(); }
static TriglavPlugInInt TRIGLAV_PLUGIN_API mSetName(TriglavPlugInHostObject, TriglavPlugInStringObject, const TriglavPlugInChar) { return gMock->Step(); }
static TriglavPlugInInt TRIGLAV_PLUGIN_API mSetPrev(TriglavPlugInHostObject, const TriglavPlugInBool p) {
    if (gMock->Step() != kTriglavPlugInAPIResultSuccess) return kTriglavPlugInAPIResultFailed;
    gMock->canPreview = (p != 0);
    return kTriglavPlugInAPIResultSuccess;
}
static TriglavPlugInInt TRIGLAV_PLUGIN_API mSetTargets(TriglavPlugInHostObject, const TriglavPlugInInt*, const TriglavPlugInInt) { return gMock->Step(); }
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

static void TestPropertyRegistration() {
    TriglavPlugInStringService strSvc{};
    strSvc.createWithUnicodeStringProc = mStrUni;
    strSvc.createWithStringIDProc = mStrId;
    strSvc.releaseProc = mStrRel;

    TriglavPlugInPropertyService prop1{};
    prop1.createProc = mPropCreate;
    prop1.releaseProc = mPropRel;
    prop1.addItemProc = mAddItem;
    prop1.setDecimalMinValueProc = mDecMin;
    prop1.setDecimalMaxValueProc = mDecMax;
    prop1.setDecimalDefaultValueProc = mDecDef;
    prop1.setDecimalValueProc = mDecSet;
    prop1.getDecimalValueProc = mDecGet;

    TriglavPlugInPropertyService2 prop2{};
    prop2.setItemStoreValueProc = mStore;
    prop2.addEnumerationItemProc = mEnumAdd;
    prop2.setEnumerationDefaultValueProc = mEnumDef;
    prop2.setEnumerationValueProc = mEnumSet;
    prop2.getEnumerationValueProc = mEnumGet;
    prop2.setPointDefaultValueKindProc = mPtDefKind;
    prop2.setPointMinMaxValueKindProc = mPtMinMaxKind;
    prop2.getPointValueProc = mPtGet;

    TriglavPlugInFilterInitializeRecord initRec{};
    initRec.setFilterCategoryNameProc = mSetCat;
    initRec.setFilterNameProc = mSetName;
    initRec.setCanPreviewProc = mSetPrev;
    initRec.setTargetKindsProc = mSetTargets;
    initRec.setPropertyProc = mSetProp;
    initRec.setPropertyCallBackProc = mSetCb;

    TriglavPlugInServer srv{};
    srv.serviceSuite.stringService = &strSvc;
    srv.serviceSuite.propertyService = &prop1;
    srv.serviceSuite.propertyService2 = &prop2;
    srv.recordSuite.filterInitializeRecord = &initRec;

    MockHostState okState{};
    gMock = &okState;
    const bool ok = InitializeRadialProperties(
        &srv, nullptr, nullptr,
        [](wchar_t*, unsigned, const wchar_t*, unsigned*) { return false; },
        [](const char*, int) {});
    require(ok, "radial property registration succeeds");
    require(okState.liveStrings == 0 && okState.liveProps == 0, "zero leaked SDK objects");
    require(okState.canPreview && okState.setPropCalled && okState.setCbCalled, "preview/prop/cb wired");
    require(okState.itemsAdded == 4 && okState.enumItemsAdded == 5 && okState.storeTrueCount == 3, "exact property counts");
    require(okState.decMin == 1.0 && okState.decMax == 20.0 && okState.decDef == 5.0, "amount 1..20 default 5");
    require(okState.pointDefaultKind == kTriglavPlugInPropertyPointDefaultValueKindSelectAreaCenter, "center defaults to SelectAreaCenter");
    require(okState.pointMinMaxKind == kTriglavPlugInPropertyPointMinMaxValueKindNo, "center unrestricted outside canvas");

    // Exhaustive failure injection across every SDK call: zero leaks guaranteed!
    const int totalCalls = okState.callIndex;
    for (int f = 1; f <= totalCalls; ++f) {
        MockHostState failState{};
        failState.failAtCall = f;
        gMock = &failState;
        const bool r = InitializeRadialProperties(
            &srv, nullptr, nullptr,
            [](wchar_t*, unsigned, const wchar_t*, unsigned*) { return false; },
            [](const char*, int) {});
        require(!r, "injected failure propagates");
        require(failState.liveStrings == 0 && failState.liveProps == 0, "zero leaks on failure injection");
    }
}

// ============================================================================
// 3. Independent CPU Bilinear Reference & Hardware D3D11 GPU Verification
// ============================================================================
struct RgbaF { float b, g, r, a; };

static RgbaF SamplePremulBilinearBGRA(const std::vector<uint8_t>& img, int w, int h, float x, float y) {
    const float cx = std::clamp(x, 0.0f, float(w - 1));
    const float cy = std::clamp(y, 0.0f, float(h - 1));
    const int x0 = static_cast<int>(std::floor(cx));
    const int y0 = static_cast<int>(std::floor(cy));
    const int x1 = (std::min)(x0 + 1, w - 1);
    const int y1 = (std::min)(y0 + 1, h - 1);
    const float fx = cx - float(x0);
    const float fy = cy - float(y0);
    auto at = [&](int ix, int iy) -> RgbaF {
        const size_t idx = (size_t(iy) * size_t(w) + size_t(ix)) * 4;
        const float a = img[idx + 3] / 255.0f;
        return { (img[idx] / 255.0f) * a, (img[idx + 1] / 255.0f) * a, (img[idx + 2] / 255.0f) * a, a };
    };
    const RgbaF p00 = at(x0, y0), p10 = at(x1, y0), p01 = at(x0, y1), p11 = at(x1, y1);
    auto lerp4 = [](RgbaF a, RgbaF b, float t) -> RgbaF {
        return { a.b + (b.b - a.b) * t, a.g + (b.g - a.g) * t, a.r + (b.r - a.r) * t, a.a + (b.a - a.a) * t };
    };
    return lerp4(lerp4(p00, p10, fx), lerp4(p01, p11, fx), fy);
}

static std::vector<uint8_t> CpuRadialBlurReference(
    const std::vector<uint8_t>& src, int w, int h,
    float amount, kRadialBlurDirection dir, kRadialBlurMethod method,
    float centerX, float centerY)
{
    std::vector<uint8_t> out(src.size(), 0);
    const float scale = amount * 0.018f;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const size_t idx = (size_t(y) * size_t(w) + size_t(x)) * 4;
            const float dx = float(x) - centerX;
            const float dy = float(y) - centerY;
            const float spanPx = (std::max)(std::fabs(dx), std::fabs(dy)) * scale;
            if (spanPx < 0.5f || amount <= 0.0f) {
                std::memcpy(&out[idx], &src[idx], 4);
                continue;
            }
            float uStart = 0.0f, uEnd = 0.0f;
            int steps = 1, zeroIdx = 0;
            float maxStepDist = 1.0f;
            if (dir == kRadialDirectionBoth) {
                const int halfSteps = std::clamp(int(std::floor(0.5f * spanPx + 0.5f)), 1, 80);
                steps = halfSteps * 2;
                zeroIdx = halfSteps;
                maxStepDist = float(halfSteps);
                uStart = -0.5f * scale;
                uEnd = 0.5f * scale;
            } else if (dir == kRadialDirectionOutward) {
                steps = std::clamp(int(std::floor(spanPx + 0.5f)), 1, 160);
                zeroIdx = steps;
                maxStepDist = float(steps);
                uStart = -scale;
                uEnd = 0.0f;
            } else {
                steps = std::clamp(int(std::floor(spanPx + 0.5f)), 1, 160);
                zeroIdx = 0;
                maxStepDist = float(steps);
                uStart = 0.0f;
                uEnd = scale;
            }
            const float du = (uEnd - uStart) / float(steps);
            double sumB = 0, sumG = 0, sumR = 0, sumA = 0, sumW = 0;
            for (int i = 0; i <= steps; ++i) {
                const float u = uStart + du * float(i);
                const float cx = float(x) + u * dx;
                const float cy = float(y) + u * dy;
                if (cx < -0.5f || cx >= float(w) - 0.5f || cy < -0.5f || cy >= float(h) - 0.5f) continue;
                const double wt = (method == kRadialMethodSmooth)
                    ? ((double(maxStepDist) + 1.0) - std::fabs(double(i - zeroIdx)))
                    : 1.0;
                const RgbaF p = SamplePremulBilinearBGRA(src, w, h, cx, cy);
                sumB += p.b * wt;
                sumG += p.g * wt;
                sumR += p.r * wt;
                sumA += p.a * wt;
                sumW += wt;
            }
            if (sumW <= 0.0) {
                std::memcpy(&out[idx], &src[idx], 4);
                continue;
            }
            const double outA = sumA / sumW;
            auto toU8 = [](double v) -> uint8_t {
                return static_cast<uint8_t>(std::clamp(int(std::lround(v * 255.0)), 0, 255));
            };
            if (outA > 1e-6) {
                out[idx + 0] = toU8((sumB / sumW) / outA);
                out[idx + 1] = toU8((sumG / sumW) / outA);
                out[idx + 2] = toU8((sumR / sumW) / outA);
                out[idx + 3] = toU8(outA);
            }
        }
    }
    return out;
}

static void TestGpuRadialBlur() {
    require(D3D11Graphic::Init(), "D3D11 hardware device");
    int cases = 0;

    // 1. Identity & invalid parameter rejection across odd sizes
    for (auto sz : { std::pair<unsigned, unsigned>{1, 1}, {7, 13}, {129, 97} }) {
        const unsigned w = sz.first, h = sz.second;
        std::vector<uint8_t> pixels(w * h * 4), mask(w * h * 4, 255), actual(w * h * 4);
        for (size_t i = 0; i < pixels.size(); ++i) pixels[i] = static_cast<uint8_t>((i * 41 + 17) & 0xFF);
        Texture src(Texture::B8G8R8A8, w, h, pixels.data());
        Texture sel(Texture::B8G8R8A8, w, h, mask.data());
        RenderTexture dst;
        require(dst.Resize(w, h), "resize dst");
        for (int d = 0; d <= 2; ++d) {
            for (int m = 0; m <= 1; ++m) {
                require(RadialBlurContext::GetIns().BindAndDraw(
                    &dst, &src, &sel, 0.0f, static_cast<kRadialBlurDirection>(d), static_cast<kRadialBlurMethod>(m),
                    w * 0.5f, h * 0.5f, 0, 0, 0, 0, int(w), int(h)), "zero identity");
                require(dst.CopyToMem(actual.data(), true, w * 4) && actual == pixels, "bit-exact identity");
                ++cases;
            }
        }
        require(!RadialBlurContext::GetIns().BindAndDraw(
            &dst, &src, &sel, std::numeric_limits<float>::quiet_NaN(), kRadialDirectionBoth, kRadialMethodBox,
            0.0f, 0.0f, 0, 0, 0, 0, int(w), int(h)), "reject NaN amount");
        require(!RadialBlurContext::GetIns().BindAndDraw(
            &dst, &src, &sel, -1.0f, kRadialDirectionBoth, kRadialMethodBox,
            0.0f, 0.0f, 0, 0, 0, 0, int(w), int(h)), "reject negative amount");
    }

    // 2. Constant RGBA preservation (including semi-transparent & off-canvas centers)
    {
        const unsigned w = 131, h = 99;
        std::vector<uint8_t> pixels(w * h * 4), mask(w * h * 4, 255), actual(w * h * 4);
        for (size_t i = 0; i < pixels.size(); i += 4) {
            pixels[i + 0] = 64; pixels[i + 1] = 140; pixels[i + 2] = 210; pixels[i + 3] = 128;
        }
        Texture src(Texture::B8G8R8A8, w, h, pixels.data());
        Texture sel(Texture::B8G8R8A8, w, h, mask.data());
        RenderTexture dst;
        require(dst.Resize(w, h), "resize constant dst");
        for (auto ctr : { std::pair<float, float>{65.0f, 49.0f}, {-80.0f, -60.0f}, {300.0f, 220.0f} }) {
            for (int d = 0; d <= 2; ++d) {
                for (int m = 0; m <= 1; ++m) {
                    require(RadialBlurContext::GetIns().BindAndDraw(
                        &dst, &src, &sel, 18.0f, static_cast<kRadialBlurDirection>(d), static_cast<kRadialBlurMethod>(m),
                        ctr.first, ctr.second, 0, 0, 0, 0, int(w), int(h)), "constant dispatch");
                    require(dst.CopyToMem(actual.data(), true, w * 4), "copy constant");
                    for (size_t i = 0; i < actual.size(); ++i) {
                        require(std::abs(int(actual[i]) - int(pixels[i])) <= 1, "constant field preserved");
                    }
                    ++cases;
                }
            }
        }
    }

    // 3. Independent CPU reference comparison across all 3 directions x 2 methods (Box & Smooth)
    {
        const int w = 128, h = 128;
        std::vector<uint8_t> pixels(w * h * 4, 0), mask(w * h * 4, 255), actual(w * h * 4);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const size_t i = (size_t(y) * size_t(w) + size_t(x)) * 4;
                const float r = std::hypot(float(x - 64), float(y - 64));
                const bool ring = (r >= 28.0f && r <= 34.0f);
                pixels[i + 0] = ring ? 240 : 20;
                pixels[i + 1] = ring ? 180 : 30;
                pixels[i + 2] = ring ? 60  : 40;
                pixels[i + 3] = 255;
            }
        }
        Texture src(Texture::B8G8R8A8, w, h, pixels.data());
        Texture sel(Texture::B8G8R8A8, w, h, mask.data());
        RenderTexture dst;
        require(dst.Resize(w, h), "resize ref dst");
        for (int d = 0; d <= 2; ++d) {
            for (int m = 0; m <= 1; ++m) {
                const auto dir = static_cast<kRadialBlurDirection>(d);
                const auto method = static_cast<kRadialBlurMethod>(m);
                require(RadialBlurContext::GetIns().BindAndDraw(
                    &dst, &src, &sel, 16.0f, dir, method,
                    64.0f, 64.0f, 0, 0, 0, 0, w, h), "ref dispatch");
                require(dst.CopyToMem(actual.data(), true, w * 4), "ref copy");
                const auto expected = CpuRadialBlurReference(pixels, w, h, 16.0f, dir, method, 64.0f, 64.0f);
                int maxDiff = 0;
                for (size_t i = 0; i < actual.size(); ++i) {
                    maxDiff = (std::max)(maxDiff, std::abs(int(actual[i]) - int(expected[i])));
                }
                if (maxDiff > 2) {
                    std::printf("FAIL radial CPU ref mismatch dir=%d method=%d maxDiff=%d\n", d, m, maxDiff);
                    std::exit(2);
                }
                // Verify directional streak semantics on the ring (r=28..34) with amount=16 (half-span=0.144*r):
                // - Outward (d=1) streaks pixels OUTSIDE ring (r=35) bright while keeping r=27 unblurred!
                // - Inward  (d=2) streaks pixels INSIDE  ring (r=27) bright while keeping r=35 unblurred!
                // - Both    (d=0) reaches ~3..4px across both edges so both r=27 and r=35 brighten!
                const size_t idxOut = (size_t(64) * size_t(w) + size_t(64 + 35)) * 4;
                const size_t idxIn  = (size_t(64) * size_t(w) + size_t(64 + 27)) * 4;
                if (dir == kRadialDirectionOutward) {
                    require(actual[idxOut] > 60 && actual[idxIn] == 20, "outward streaks outward only");
                } else if (dir == kRadialDirectionInward) {
                    require(actual[idxIn] > 60 && actual[idxOut] == 20, "inward streaks inward only");
                } else {
                    require(actual[idxOut] > 40 && actual[idxIn] > 40, "both streaks inward and outward");
                }
                ++cases;
            }
        }
    }

    // 4. Premultiplied alpha: colored spot on fully transparent background has ZERO dark halo!
    {
        const int w = 96, h = 96;
        std::vector<uint8_t> pixels(w * h * 4, 0), mask(w * h * 4, 255), actual(w * h * 4);
        for (int y = 40; y < 56; ++y) {
            for (int x = 60; x < 76; ++x) {
                const size_t i = (size_t(y) * size_t(w) + size_t(x)) * 4;
                pixels[i + 0] = 50; pixels[i + 1] = 200; pixels[i + 2] = 255; pixels[i + 3] = 255;
            }
        }
        Texture src(Texture::B8G8R8A8, w, h, pixels.data());
        Texture sel(Texture::B8G8R8A8, w, h, mask.data());
        RenderTexture dst;
        require(dst.Resize(w, h), "resize alpha dst");
        require(RadialBlurContext::GetIns().BindAndDraw(
            &dst, &src, &sel, 15.0f, kRadialDirectionOutward, kRadialMethodSmooth,
            20.0f, 48.0f, 0, 0, 0, 0, w, h), "alpha halo dispatch");
        require(dst.CopyToMem(actual.data(), true, w * 4), "alpha copy");
        int blurredTransparentCount = 0;
        for (size_t i = 0; i < actual.size(); i += 4) {
            if (actual[i + 3] > 10 && actual[i + 3] < 245) {
                ++blurredTransparentCount;
                require(std::abs(int(actual[i + 0]) - 50) <= 2 &&
                        std::abs(int(actual[i + 1]) - 200) <= 2 &&
                        std::abs(int(actual[i + 2]) - 255) <= 2, "zero dark halo in premultiplied alpha");
            }
        }
        require(blurredTransparentCount > 20, "produced feathered alpha streak");
        ++cases;
    }

    // 5. Sub-selection output & zero mask & shutdown/reinit
    {
        const int w = 128, h = 128;
        const int sx = 32, sy = 32, sw = 64, sh = 64;
        std::vector<uint8_t> pixels(w * h * 4, 200), zeroMask(sw * sh * 4, 0), outSub(sw * sh * 4);
        for (size_t i = 0; i < pixels.size(); i += 4) {
            pixels[i + 0] = static_cast<uint8_t>((i / 4) & 0xFF);
            pixels[i + 1] = 90; pixels[i + 2] = 170; pixels[i + 3] = 255;
        }
        Texture src(Texture::B8G8R8A8, w, h, pixels.data());
        Texture sel(Texture::B8G8R8A8, sw, sh, zeroMask.data());
        RenderTexture dst;
        require(dst.Resize(sw, sh), "resize sub dst");
        require(RadialBlurContext::GetIns().BindAndDraw(
            &dst, &src, &sel, 16.0f, kRadialDirectionBoth, kRadialMethodBox,
            64.0f, 64.0f, 0, 0, sx, sy, w, h), "zero selection sub-rect");
        require(dst.CopyToMem(outSub.data(), true, sw * 4), "sub copy");
        for (int y = 0; y < sh; ++y) {
            require(std::memcmp(&outSub[size_t(y) * sw * 4], &pixels[(size_t(sy + y) * w + sx) * 4], sw * 4) == 0,
                    "zero mask preserves exact sub-rect");
        }
        RadialBlurContext::ShutDown();
        require(RadialBlurContext::GetIns().BindAndDraw(
            &dst, &src, &sel, 8.0f, kRadialDirectionBoth, kRadialMethodSmooth,
            64.0f, 64.0f, 0, 0, sx, sy, w, h), "context reinit after shutdown");
        ++cases;
    }

    RadialBlurContext::ShutDown();
    D3D11Graphic::ShutDown();
    std::printf("PASS radial_blur_tests: %d GPU + CPU-reference + SDK property cases passed\n", cases);
}

int main() {
    TestInputPlan();
    TestPropertyRegistration();
    TestGpuRadialBlur();
    return 0;
}
