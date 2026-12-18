#include "D3D11Graphic.h"
#include "Texture.h"
#include "ExtGpuContext.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <vector>

using namespace SmoothExt;

static void check(bool ok, const char* msg) {
    if (!ok) {
        std::printf("FAIL: %s\n", msg);
        std::exit(1);
    }
}

static int mirrorCoord(int x, int size) {
    int n = x % (2 * size);
    if (n < 0) n += 2 * size;
    return n < size ? n : 2 * size - n - 1;
}

int main() {
    check(D3D11Graphic::Init(), "D3D11 device init");
    int cases = 0;

    // 1. Gaussian Blur constant-field preservation & invalid-input rejection
    for (auto shape : { std::pair<int, int>{ 1, 1 }, { 7, 13 }, { 257, 5 }, { 5, 257 } }) {
        const int w = shape.first, h = shape.second;
        std::vector<uint8_t> src(w * h * 4, 128), mask(w * h * 4, 255), out(w * h * 4);
        Texture tSrc(Texture::B8G8R8A8, w, h, src.data());
        Texture tSel(Texture::B8G8R8A8, w, h, mask.data());
        RenderTexture dst;
        check(dst.Resize(w, h), "gauss dst resize");

        for (double r : { 0.0, 1e-8, 0.25, 1.0, 2.5, 25.0, 255.0 }) {
            ExtParams p{};
            p.kind = ExtKind::GaussianBlur;
            p.p[0] = r;
            check(ExtGpuContext::GetIns().BindAndDraw(&dst, &tSrc, &tSel, p, 0, 0, 0, 0, w, h, w, h), "gauss constant dispatch");
            check(dst.CopyToMem(out.data(), true, w * 4), "gauss readback");
            for (auto v : out) check(std::abs(int(v) - 128) <= 1, "gauss constant preserved");
            ++cases;
        }
        ExtParams bad{};
        bad.kind = ExtKind::GaussianBlur;
        bad.p[0] = std::numeric_limits<double>::quiet_NaN();
        check(!ExtGpuContext::GetIns().BindAndDraw(&dst, &tSrc, &tSel, bad, 0, 0, 0, 0, w, h, w, h), "gauss rejects NaN");
        bad.p[0] = -1.0;
        check(!ExtGpuContext::GetIns().BindAndDraw(&dst, &tSrc, &tSel, bad, 0, 0, 0, 0, w, h, w, h), "gauss rejects negative");
    }

    // 2. Gaussian Blur independent double-precision separable CPU reference (nonconstant color + alpha)
    {
        const int w = 29, h = 21;
        std::vector<uint8_t> src(w * h * 4), mask(w * h * 4, 255), actual(w * h * 4);
        for (size_t i = 0; i < src.size(); ++i) src[i] = static_cast<uint8_t>((i * 37 + 19) % 256);
        Texture tSrc(Texture::B8G8R8A8, w, h, src.data());
        Texture tSel(Texture::B8G8R8A8, w, h, mask.data());
        RenderTexture dst;
        check(dst.Resize(w, h), "gauss ref dst");

        for (double radius : { 1.0, 2.5, 6.0, 12.0 }) {
            int k = static_cast<int>(std::ceil(radius));
            double sigma = radius / 3.0;
            std::vector<double> wt(2 * k + 1);
            double wsum = 0.0;
            for (int j = -k; j <= k; ++j) {
                wt[j + k] = std::exp(-double(j * j) / (2.0 * sigma * sigma));
                wsum += wt[j + k];
            }
            for (auto& v : wt) v /= wsum;

            std::vector<double> mid(w * h * 4, 0.0), expOut(w * h * 4, 0.0);
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    double ch[4]{};
                    for (int j = -k; j <= k; ++j) {
                        int sx = mirrorCoord(x + j, w);
                        size_t idx = (size_t(y) * w + sx) * 4;
                        double a = src[idx + 3] / 255.0;
                        for (int c = 0; c < 3; ++c) ch[c] += (src[idx + c] / 255.0) * a * wt[j + k];
                        ch[3] += a * wt[j + k];
                    }
                    size_t o = (size_t(y) * w + x) * 4;
                    for (int c = 0; c < 3; ++c) mid[o + c] = ch[3] > 1e-6 ? ch[c] / ch[3] : 0.0;
                    mid[o + 3] = ch[3];
                }
            }
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    double ch[4]{};
                    for (int j = -k; j <= k; ++j) {
                        int sy = mirrorCoord(y + j, h);
                        size_t idx = (size_t(sy) * w + x) * 4;
                        double a = mid[idx + 3];
                        for (int c = 0; c < 3; ++c) ch[c] += mid[idx + c] * a * wt[j + k];
                        ch[3] += a * wt[j + k];
                    }
                    size_t o = (size_t(y) * w + x) * 4;
                    for (int c = 0; c < 3; ++c) expOut[o + c] = (ch[3] > 1e-6 ? ch[c] / ch[3] : 0.0) * 255.0;
                    expOut[o + 3] = ch[3] * 255.0;
                }
            }

            ExtParams p{};
            p.kind = ExtKind::GaussianBlur;
            p.p[0] = radius;
            check(ExtGpuContext::GetIns().BindAndDraw(&dst, &tSrc, &tSel, p, 0, 0, 0, 0, w, h, w, h), "gauss ref dispatch");
            check(dst.CopyToMem(actual.data(), true, w * 4), "gauss ref readback");
            int maxDiff = 0;
            for (size_t i = 0; i < actual.size(); ++i) {
                int d = std::abs(int(actual[i]) - static_cast<int>(std::lround(expOut[i])));
                if (d > maxDiff) maxDiff = d;
            }
            if (maxDiff > 1) {
                std::printf("FAIL gauss ref radius=%g maxDiff=%d\n", radius, maxDiff);
                return 2;
            }
            ++cases;
        }

        // Zero selection mask -> bit-exact source preservation
        std::fill(mask.begin(), mask.end(), 0);
        check(tSel.Resize(w, h, mask.data()), "gauss zero sel");
        ExtParams p{};
        p.kind = ExtKind::GaussianBlur;
        p.p[0] = 6.0;
        p.hasSelection = true;
        check(ExtGpuContext::GetIns().BindAndDraw(&dst, &tSrc, &tSel, p, 0, 0, 0, 0, w, h, w, h), "gauss zero sel dispatch");
        check(dst.CopyToMem(actual.data(), true, w * 4), "gauss zero sel readback");
        check(actual == src, "gauss unselected pixels bit-exact");
        ++cases;
    }

    // 3. Motion Blur identity, constant fields, box CPU reference, NaN/negative rejection
    {
        const int w = 129, h = 15;
        std::vector<uint8_t> src(w * h * 4, 128), mask(w * h * 4, 255), actual(w * h * 4);
        Texture tSrc(Texture::B8G8R8A8, w, h, src.data());
        Texture tSel(Texture::B8G8R8A8, w, h, mask.data());
        RenderTexture dst;
        check(dst.Resize(w, h), "motion dst");

        for (double dist : { 0.0, 1.0, 10.0, 100.0 }) {
            for (int ang : { -180, -45, 0, 30, 90, 180 }) {
                for (int dir = 0; dir <= 2; ++dir) {
                    for (int m = 0; m <= 1; ++m) {
                        ExtParams p{};
                        p.kind = ExtKind::MotionBlur;
                        p.p[0] = dist;
                        p.i[0] = ang;
                        p.i[1] = dir;
                        p.i[2] = m;
                        check(ExtGpuContext::GetIns().BindAndDraw(&dst, &tSrc, &tSel, p, 0, 0, 0, 0, w, h, w, h), "motion const dispatch");
                        check(dst.CopyToMem(actual.data(), true, w * 4), "motion const readback");
                        for (auto v : actual) check(std::abs(int(v) - 128) <= 1, "motion constant preserved");
                        ++cases;
                    }
                }
            }
        }

        // Non-constant horizontal box reference (dist=10, angle=0, Both, Box -> 11 taps -5..+5)
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                size_t i = (size_t(y) * w + x) * 4;
                src[i] = src[i + 1] = src[i + 2] = static_cast<uint8_t>((x * 37) % 256);
                src[i + 3] = 255;
            }
        }
        check(tSrc.Resize(w, h, src.data()), "motion ref upload");
        ExtParams p{};
        p.kind = ExtKind::MotionBlur;
        p.p[0] = 10.0;
        p.i[0] = 0;
        p.i[1] = 0;
        p.i[2] = 0;
        check(ExtGpuContext::GetIns().BindAndDraw(&dst, &tSrc, &tSel, p, 0, 0, 0, 0, w, h, w, h), "motion ref dispatch");
        check(dst.CopyToMem(actual.data(), true, w * 4), "motion ref readback");
        for (int y = 0; y < h; ++y) {
            for (int x = 5; x < w - 5; ++x) {
                double expected = 0.0;
                for (int j = -5; j <= 5; ++j) expected += src[(size_t(y) * w + x + j) * 4] / 11.0;
                check(std::abs(actual[(size_t(y) * w + x) * 4] - expected) <= 1.01, "motion CPU box reference");
            }
        }
        ++cases;

        // Zero distance identity
        p.p[0] = 0.0;
        check(ExtGpuContext::GetIns().BindAndDraw(&dst, &tSrc, &tSel, p, 0, 0, 0, 0, w, h, w, h), "motion zero dispatch");
        check(dst.CopyToMem(actual.data(), true, w * 4), "motion zero readback");
        check(actual == src, "motion zero bit-exact identity");
        ++cases;

        // NaN / negative rejected
        p.p[0] = std::numeric_limits<double>::quiet_NaN();
        check(!ExtGpuContext::GetIns().BindAndDraw(&dst, &tSrc, &tSel, p, 0, 0, 0, 0, w, h, w, h), "motion rejects NaN");
        p.p[0] = -2.0;
        check(!ExtGpuContext::GetIns().BindAndDraw(&dst, &tSrc, &tSel, p, 0, 0, 0, 0, w, h, w, h), "motion rejects negative");
        ++cases;
    }

    // Reinitialization after ShutDown
    ExtGpuContext::ShutDown();
    D3D11Graphic::ShutDown();
    check(D3D11Graphic::Init(), "reinit device");
    std::printf("PASS tests_gauss_motion_gpu: %d clean-room Gaussian + Motion GPU/CPU-ref/boundary/selection cases passed\n", cases);
    return 0;
}
