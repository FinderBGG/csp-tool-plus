#include "BlurInputPlan.h"
#include "RotationProperties.h"
#include "RotationBlur.h"
#include "Graphic/RotationBlurContext.h"
#include "Graphic/D3D11Graphic.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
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
    int pointDefaultKind = 0;
    int pointMinMaxKind = 0;
    double amtMin = 0, amtMax = 0, amtDef = 0;
    double aspMin = 0, aspMax = 0, aspDef = 0;
    double tiltMin = 0, tiltMax = 0, tiltDef = 0;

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
static TriglavPlugInInt TRIGLAV_PLUGIN_API mAddItem(TriglavPlugInPropertyObject, const TriglavPlugInInt key, const TriglavPlugInInt vt, const TriglavPlugInInt, const TriglavPlugInInt ik, TriglavPlugInStringObject, const TriglavPlugInChar) {
    if (gMock->Step() != kTriglavPlugInAPIResultSuccess) return kTriglavPlugInAPIResultFailed;
    if (key == rotation_limits::KeyCenter) {
        require(vt == kTriglavPlugInPropertyValueTypePoint, "center is Point");
        require(ik == kTriglavPlugInPropertyInputKindCanvas, "center uses Canvas crosshair");
    }
    ++gMock->itemsAdded;
    return kTriglavPlugInAPIResultSuccess;
}
static TriglavPlugInInt TRIGLAV_PLUGIN_API mDecMin(TriglavPlugInPropertyObject, const TriglavPlugInInt key, const TriglavPlugInDouble v) {
    if (gMock->Step() != kTriglavPlugInAPIResultSuccess) return kTriglavPlugInAPIResultFailed;
    if (key == rotation_limits::KeyAmount) gMock->amtMin = v;
    else if (key == rotation_limits::KeyAspectRatio) gMock->aspMin = v;
    else if (key == rotation_limits::KeyTiltAngle) gMock->tiltMin = v;
    return kTriglavPlugInAPIResultSuccess;
}
static TriglavPlugInInt TRIGLAV_PLUGIN_API mDecMax(TriglavPlugInPropertyObject, const TriglavPlugInInt key, const TriglavPlugInDouble v) {
    if (gMock->Step() != kTriglavPlugInAPIResultSuccess) return kTriglavPlugInAPIResultFailed;
    if (key == rotation_limits::KeyAmount) gMock->amtMax = v;
    else if (key == rotation_limits::KeyAspectRatio) gMock->aspMax = v;
    else if (key == rotation_limits::KeyTiltAngle) gMock->tiltMax = v;
    return kTriglavPlugInAPIResultSuccess;
}
static TriglavPlugInInt TRIGLAV_PLUGIN_API mDecDef(TriglavPlugInPropertyObject, const TriglavPlugInInt key, const TriglavPlugInDouble v) {
    if (gMock->Step() != kTriglavPlugInAPIResultSuccess) return kTriglavPlugInAPIResultFailed;
    if (key == rotation_limits::KeyAmount) gMock->amtDef = v;
    else if (key == rotation_limits::KeyAspectRatio) gMock->aspDef = v;
    else if (key == rotation_limits::KeyTiltAngle) gMock->tiltDef = v;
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
    const bool ok = InitializeRotationProperties(
        &srv, nullptr, nullptr,
        [](wchar_t*, unsigned, const wchar_t*, unsigned*) { return false; },
        [](const char*, int) {});
    require(ok, "rotation property registration succeeds");
    require(okState.liveStrings == 0 && okState.liveProps == 0, "zero leaked SDK objects");
    require(okState.canPreview && okState.setPropCalled && okState.setCbCalled, "preview/prop/cb wired");
    require(okState.itemsAdded == 5 && okState.enumItemsAdded == 3 && okState.storeTrueCount == 4, "exact property counts");
    require(okState.amtMin == 1.0 && okState.amtMax == 90.0 && okState.amtDef == 10.0, "amount 1..90 default 10");
    require(okState.aspMin == 0.5 && okState.aspMax == 2.0 && okState.aspDef == 1.0, "aspect 0.5..2.0 default 1.0");
    require(okState.tiltMin == -90.0 && okState.tiltMax == 90.0 && okState.tiltDef == 0.0, "tilt -90..90 default 0");
    require(okState.pointDefaultKind == kTriglavPlugInPropertyPointDefaultValueKindSelectAreaCenter, "center defaults to SelectAreaCenter");
    require(okState.pointMinMaxKind == kTriglavPlugInPropertyPointMinMaxValueKindNo, "center unrestricted");

    const int totalCalls = okState.callIndex;
    for (int f = 1; f <= totalCalls; ++f) {
        MockHostState failState{};
        failState.failAtCall = f;
        gMock = &failState;
        const bool r = InitializeRotationProperties(
            &srv, nullptr, nullptr,
            [](wchar_t*, unsigned, const wchar_t*, unsigned*) { return false; },
            [](const char*, int) {});
        require(!r, "injected failure propagates");
        require(failState.liveStrings == 0 && failState.liveProps == 0, "zero leaks on failure injection");
    }
}

// ============================================================================
// 2. Independent CPU Elliptical Reference & Hardware D3D11 GPU Verification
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

static std::vector<uint8_t> CpuRotationBlurReference(
    const std::vector<uint8_t>& src, int w, int h,
    double amountDeg, kRotationBlurDirection dir, double aspect, double tiltDeg,
    double centerX, double centerY)
{
    std::vector<uint8_t> out(src.size(), 0);
    constexpr double kDegToRad = 3.14159265358979323846 / 180.0;
    const double amountRad = amountDeg * kDegToRad;
    const double tiltRad = tiltDeg * kDegToRad;
    const double cosT = std::cos(tiltRad);
    const double sinT = std::sin(tiltRad);

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const size_t idx = (size_t(y) * size_t(w) + size_t(x)) * 4;
            const double dx = double(x) - centerX;
            const double dy = double(y) - centerY;
            const double u = dx * cosT + dy * sinT;
            const double v = -dx * sinT + dy * cosT;
            const double vScaled = v / aspect;
            const double r = std::hypot(u, vScaled);
            if (r < 1.0 || amountRad <= 1e-6) {
                std::memcpy(&out[idx], &src[idx], 4);
                continue;
            }
            const double theta0 = std::atan2(vScaled, u);
            double tStart = theta0, tEnd = theta0;
            int steps = 1;
            const double arcLenPx = amountRad * r * (std::max)(1.0, aspect);
            if (dir == kRotationDirectionCW) {
                tStart = theta0 - amountRad;
                tEnd = theta0;
                steps = std::clamp(int(std::ceil(arcLenPx * 1.5)), 1, 180);
            } else if (dir == kRotationDirectionCCW) {
                tStart = theta0;
                tEnd = theta0 + amountRad;
                steps = std::clamp(int(std::ceil(arcLenPx * 1.5)), 1, 180);
            } else {
                tStart = theta0 - 0.5 * amountRad;
                tEnd = theta0 + 0.5 * amountRad;
                const int halfSteps = std::clamp(int(std::ceil(0.5 * arcLenPx * 1.5)), 1, 90);
                steps = halfSteps * 2;
            }
            double sumB = 0, sumG = 0, sumR = 0, sumA = 0, cnt = 0;
            for (int i = 0; i <= steps; ++i) {
                const double theta = tStart + (tEnd - tStart) * (double(i) / double(steps));
                const double xEll = r * std::cos(theta);
                const double yEll = r * aspect * std::sin(theta);
                const double cx = centerX + (xEll * cosT - yEll * sinT);
                const double cy = centerY + (xEll * sinT + yEll * cosT);
                if (cx < -0.5 || cx >= double(w) - 0.5 || cy < -0.5 || cy >= double(h) - 0.5) continue;
                const RgbaF p = SamplePremulBilinearBGRA(src, w, h, float(cx), float(cy));
                sumB += p.b;
                sumG += p.g;
                sumR += p.r;
                sumA += p.a;
                cnt += 1.0;
            }
            if (cnt <= 0.0) {
                std::memcpy(&out[idx], &src[idx], 4);
                continue;
            }
            const double outA = sumA / cnt;
            auto toU8 = [](double v) -> uint8_t {
                return static_cast<uint8_t>(std::clamp(int(std::lround(v * 255.0)), 0, 255));
            };
            if (outA > 1e-6) {
                out[idx + 0] = toU8((sumB / cnt) / outA);
                out[idx + 1] = toU8((sumG / cnt) / outA);
                out[idx + 2] = toU8((sumR / cnt) / outA);
                out[idx + 3] = toU8(outA);
            }
        }
    }
    return out;
}

static void TestGpuRotationBlur() {
    require(D3D11Graphic::Init(), "D3D11 hardware device");
    int cases = 0;

    // 1. Identity & invalid parameter rejection across odd sizes
    for (auto sz : { std::pair<unsigned, unsigned>{1, 1}, {7, 13}, {129, 97} }) {
        const unsigned w = sz.first, h = sz.second;
        std::vector<uint8_t> pixels(w * h * 4), mask(w * h * 4, 255), actual(w * h * 4);
        for (size_t i = 0; i < pixels.size(); ++i) pixels[i] = static_cast<uint8_t>((i * 29 + 11) & 0xFF);
        Texture src(Texture::B8G8R8A8, w, h, pixels.data());
        Texture sel(Texture::B8G8R8A8, w, h, mask.data());
        RenderTexture dst;
        require(dst.Resize(w, h), "resize dst");
        for (int d = 0; d <= 2; ++d) {
            require(RotationBlurContext::GetIns().BindAndDraw(
                &dst, &src, &sel, 0.0f, static_cast<kRotationBlurDirection>(d),
                1.0f, 0.0f, w * 0.5f, h * 0.5f, 0, 0, 0, 0, int(w), int(h)), "zero identity");
            require(dst.CopyToMem(actual.data(), true, w * 4) && actual == pixels, "bit-exact identity");
            ++cases;
        }
        require(!RotationBlurContext::GetIns().BindAndDraw(
            &dst, &src, &sel, std::numeric_limits<float>::quiet_NaN(), kRotationDirectionCW,
            1.0f, 0.0f, 0.0f, 0.0f, 0, 0, 0, 0, int(w), int(h)), "reject NaN amount");
        require(!RotationBlurContext::GetIns().BindAndDraw(
            &dst, &src, &sel, 10.0f, kRotationDirectionCW,
            0.4f, 0.0f, 0.0f, 0.0f, 0, 0, 0, 0, int(w), int(h)), "reject aspect < 0.5");
        require(!RotationBlurContext::GetIns().BindAndDraw(
            &dst, &src, &sel, 10.0f, kRotationDirectionCW,
            2.1f, 0.0f, 0.0f, 0.0f, 0, 0, 0, 0, int(w), int(h)), "reject aspect > 2.0");
        require(!RotationBlurContext::GetIns().BindAndDraw(
            &dst, &src, &sel, 10.0f, kRotationDirectionCW,
            1.0f, 95.0f, 0.0f, 0.0f, 0, 0, 0, 0, int(w), int(h)), "reject tilt > 90");
    }

    // 2. Constant RGBA field preservation across directions, aspect ratios, tilts, off-canvas centers
    {
        const unsigned w = 131, h = 99;
        std::vector<uint8_t> pixels(w * h * 4), mask(w * h * 4, 255), actual(w * h * 4);
        for (size_t i = 0; i < pixels.size(); i += 4) {
            pixels[i + 0] = 80; pixels[i + 1] = 160; pixels[i + 2] = 220; pixels[i + 3] = 128;
        }
        Texture src(Texture::B8G8R8A8, w, h, pixels.data());
        Texture sel(Texture::B8G8R8A8, w, h, mask.data());
        RenderTexture dst;
        require(dst.Resize(w, h), "resize constant dst");
        for (float asp : { 0.5f, 1.0f, 2.0f }) {
            for (float tilt : { -45.0f, 0.0f, 45.0f, 90.0f }) {
                for (int d = 0; d <= 2; ++d) {
                    require(RotationBlurContext::GetIns().BindAndDraw(
                        &dst, &src, &sel, 45.0f, static_cast<kRotationBlurDirection>(d),
                        asp, tilt, 65.0f, 49.0f, 0, 0, 0, 0, int(w), int(h)), "constant dispatch");
                    require(dst.CopyToMem(actual.data(), true, w * 4), "copy constant");
                    for (size_t i = 0; i < actual.size(); ++i) {
                        require(std::abs(int(actual[i]) - int(pixels[i])) <= 1, "constant field preserved");
                    }
                    ++cases;
                }
            }
        }
    }

    // 3. Independent CPU reference verification: CW / CCW / Both, circular & tilted ellipse + center preservation
    {
        const int w = 128, h = 128;
        std::vector<uint8_t> pixels(w * h * 4, 0), mask(w * h * 4, 255), actual(w * h * 4);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const size_t i = (size_t(y) * size_t(w) + size_t(x)) * 4;
                // Bright spoke on positive X axis (y in 61..67, x in 80..115) + distinct center pixel (64,64)
                const bool spoke = (x >= 80 && x <= 115 && y >= 61 && y <= 67);
                pixels[i + 0] = spoke ? 250 : 15;
                pixels[i + 1] = spoke ? 190 : 25;
                pixels[i + 2] = spoke ? 40  : 35;
                pixels[i + 3] = 255;
            }
        }
        // Distinct center pixel to verify r < 1.0 identity
        const size_t cIdx = (size_t(64) * size_t(w) + size_t(64)) * 4;
        pixels[cIdx + 0] = 11; pixels[cIdx + 1] = 222; pixels[cIdx + 2] = 77; pixels[cIdx + 3] = 255;

        Texture src(Texture::B8G8R8A8, w, h, pixels.data());
        Texture sel(Texture::B8G8R8A8, w, h, mask.data());
        RenderTexture dst;
        require(dst.Resize(w, h), "resize ref dst");

        struct RefCase { float amt; kRotationBlurDirection dir; float asp; float tilt; };
        for (const auto& tc : {
            RefCase{ 30.0f, kRotationDirectionCW,   1.0f,  0.0f },
            RefCase{ 30.0f, kRotationDirectionCCW,  1.0f,  0.0f },
            RefCase{ 30.0f, kRotationDirectionBoth, 1.0f,  0.0f },
            RefCase{ 40.0f, kRotationDirectionCW,   0.65f, 35.0f },
            RefCase{ 40.0f, kRotationDirectionBoth, 1.6f, -40.0f },
        }) {
            require(RotationBlurContext::GetIns().BindAndDraw(
                &dst, &src, &sel, tc.amt, tc.dir, tc.asp, tc.tilt,
                64.0f, 64.0f, 0, 0, 0, 0, w, h), "ref dispatch");
            require(dst.CopyToMem(actual.data(), true, w * 4), "ref copy");
            // Center pixel must be bit-exact preserved!
            require(std::memcmp(&actual[cIdx], &pixels[cIdx], 4) == 0, "center pixel r<1 exact preserved");

            const auto expected = CpuRotationBlurReference(pixels, w, h, tc.amt, tc.dir, tc.asp, tc.tilt, 64.0, 64.0);
            int maxDiff = 0;
            for (size_t i = 0; i < actual.size(); ++i) {
                maxDiff = (std::max)(maxDiff, std::abs(int(actual[i]) - int(expected[i])));
            }
            if (maxDiff > 2) {
                std::printf("FAIL rotation CPU ref mismatch dir=%d asp=%g tilt=%g maxDiff=%d\n",
                    int(tc.dir), tc.asp, tc.tilt, maxDiff);
                std::exit(2);
            }
            // Verify CW vs CCW direction sign on circular horizontal spoke at theta=0 (+X, y=61..67):
            // Screen Y points DOWN -> CW increases Y (y=72, x=96, +14deg), CCW decreases Y (y=56, x=96, -14deg)!
            if (tc.asp == 1.0f && tc.tilt == 0.0f) {
                const size_t idxCw  = (size_t(72) * size_t(w) + size_t(96)) * 4;
                const size_t idxCcw = (size_t(56) * size_t(w) + size_t(96)) * 4;
                if (tc.dir == kRotationDirectionCW) {
                    require(actual[idxCw] > 50 && actual[idxCcw] == 15, "CW trails clockwise (+Y on +X)");
                } else if (tc.dir == kRotationDirectionCCW) {
                    require(actual[idxCcw] > 50 && actual[idxCw] == 15, "CCW trails counter-clockwise (-Y on +X)");
                } else {
                    require(actual[idxCw] > 50 && actual[idxCcw] > 50 &&
                            std::abs(int(actual[idxCw]) - int(actual[idxCcw])) <= 2,
                            "Both trails symmetrically");
                }
            }
            ++cases;
        }
    }

    // 4. Premultiplied alpha: colored spot on transparent canvas has ZERO dark halo!
    {
        const int w = 96, h = 96;
        std::vector<uint8_t> pixels(w * h * 4, 0), mask(w * h * 4, 255), actual(w * h * 4);
        for (int y = 42; y < 54; ++y) {
            for (int x = 66; x < 78; ++x) {
                const size_t i = (size_t(y) * size_t(w) + size_t(x)) * 4;
                pixels[i + 0] = 70; pixels[i + 1] = 210; pixels[i + 2] = 250; pixels[i + 3] = 255;
            }
        }
        Texture src(Texture::B8G8R8A8, w, h, pixels.data());
        Texture sel(Texture::B8G8R8A8, w, h, mask.data());
        RenderTexture dst;
        require(dst.Resize(w, h), "resize alpha dst");
        require(RotationBlurContext::GetIns().BindAndDraw(
            &dst, &src, &sel, 45.0f, kRotationDirectionBoth, 1.0f, 0.0f,
            48.0f, 48.0f, 0, 0, 0, 0, w, h), "alpha dispatch");
        require(dst.CopyToMem(actual.data(), true, w * 4), "alpha copy");
        int feathered = 0;
        for (size_t i = 0; i < actual.size(); i += 4) {
            if (actual[i + 3] > 10 && actual[i + 3] < 245) {
                ++feathered;
                require(std::abs(int(actual[i + 0]) - 70) <= 2 &&
                        std::abs(int(actual[i + 1]) - 210) <= 2 &&
                        std::abs(int(actual[i + 2]) - 250) <= 2, "zero dark halo in premultiplied alpha");
            }
        }
        require(feathered > 20, "produced smooth rotational alpha trail");
        ++cases;
    }

    // 5. Sub-selection zero mask + shutdown/reinit
    {
        const int w = 128, h = 128;
        const int sx = 32, sy = 32, sw = 64, sh = 64;
        std::vector<uint8_t> pixels(w * h * 4), zeroMask(sw * sh * 4, 0), outSub(sw * sh * 4);
        for (size_t i = 0; i < pixels.size(); i += 4) {
            pixels[i + 0] = static_cast<uint8_t>((i / 4) & 0xFF);
            pixels[i + 1] = 110; pixels[i + 2] = 180; pixels[i + 3] = 255;
        }
        Texture src(Texture::B8G8R8A8, w, h, pixels.data());
        Texture sel(Texture::B8G8R8A8, sw, sh, zeroMask.data());
        RenderTexture dst;
        require(dst.Resize(sw, sh), "resize sub dst");
        require(RotationBlurContext::GetIns().BindAndDraw(
            &dst, &src, &sel, 35.0f, kRotationDirectionBoth, 1.25f, 20.0f,
            64.0f, 64.0f, 0, 0, sx, sy, w, h), "zero selection sub-rect");
        require(dst.CopyToMem(outSub.data(), true, sw * 4), "sub copy");
        for (int y = 0; y < sh; ++y) {
            require(std::memcmp(&outSub[size_t(y) * sw * 4], &pixels[(size_t(sy + y) * w + sx) * 4], sw * 4) == 0,
                    "zero mask preserves exact sub-rect");
        }
        RotationBlurContext::ShutDown();
        require(RotationBlurContext::GetIns().BindAndDraw(
            &dst, &src, &sel, 15.0f, kRotationDirectionCW, 1.0f, 0.0f,
            64.0f, 64.0f, 0, 0, sx, sy, w, h), "context reinit after shutdown");
        ++cases;
    }

    RotationBlurContext::ShutDown();
    D3D11Graphic::ShutDown();
    std::printf("PASS rotation_blur_tests: %d GPU + CPU-reference + SDK property cases passed\n", cases);
}

int main() {
    TestPropertyRegistration();
    TestGpuRotationBlur();
    return 0;
}
