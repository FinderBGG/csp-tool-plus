#pragma once
#include "LayerDigest.h"
#include "LayerPath.h"
#include "SdkAdapter.h"
#include <bcrypt.h>
#include <cstdint>
#include <cstring>
#include <vector>
#pragma comment(lib, "bcrypt.lib")

namespace BrushLabLayerDigest {
struct Result {
    LONG left{}, top{}, width{}, height{}, alpha{};
    ULONG visible{};
    BYTE sha[32]{};
    AlphaWindow samples[MaxSites]{};
    SegmentAlpha segments[MaxSites - 1]{};
};

// Hash CSP's normal four-byte bitmap in row order. Ignore padding and RGB
// behind zero alpha. Dimensions, origin and alpha layout accompany the hash.
inline bool HashRows(const BYTE* base, LONG stride, Result& result) {
    const auto width = result.width, height = result.height, alpha = result.alpha;
    if (!base || width <= 0 || height <= 0 || width > 16384 || height > 16384 ||
        int64_t(width) * height > 4 * 1024 * 1024 || alpha < 0 || alpha > 3 ||
        stride < int64_t(width) * 4 || int64_t(stride) * height > 64 * 1024 * 1024) return false;
    std::vector<BYTE> packed(size_t(width) * height * 4);
    ULONG visible = 0;
    for (LONG y = 0; y < height; ++y) {
        const BYTE* src = base + size_t(y) * stride;
        BYTE* dst = packed.data() + size_t(y) * width * 4;
        for (LONG x = 0; x < width; ++x, src += 4, dst += 4) {
            if (src[alpha]) { std::memcpy(dst, src, 4); ++visible; }
        }
    }
    BCRYPT_ALG_HANDLE algorithm{};
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) return false;
    const auto code = BCryptHash(algorithm, nullptr, 0, packed.data(), ULONG(packed.size()), result.sha, sizeof(result.sha));
    BCryptCloseAlgorithmProvider(algorithm, 0);
    result.visible = visible;
    return code >= 0;
}

inline const wchar_t* Read(TriglavPlugInServer& server, Result& result, const Sites& sites = {}) {
    if (sites.count > MaxSites) return L"取样点数量超出范围";
    auto run = server.recordSuite.filterRunRecord;
    auto off = server.serviceSuite.offscreenService;
    auto off2 = server.serviceSuite.offscreenService2;
    auto bit = server.serviceSuite.bitmapService;
    if (!server.hostObject || !run || !run->getSourceOffscreenProc || !off || !bit ||
        !off->getRectProc || !off->getChannelOrderProc || !off->getBitmapProc ||
        !off2 || !off2->getBitmapNormalAlphaChannelIndexProc || !bit->createProc || !bit->releaseProc ||
        !bit->getAddressProc || !bit->getRowBytesProc || !bit->getPixelBytesProc) return L"源图层读取服务不可用";
    TriglavPlugInOffscreenObject source{};
    TriglavPlugInRect rect{};
    TriglavPlugInInt order{};
    if (run->getSourceOffscreenProc(&source, server.hostObject) || !source ||
        off->getRectProc(&rect, source) || off->getChannelOrderProc(&order, source) ||
        order != kTriglavPlugInOffscreenChannelOrderRGBAlpha ||
        off2->getBitmapNormalAlphaChannelIndexProc(&result.alpha, source) ||
        result.alpha < 0 || result.alpha > 3) return L"无法读取 RGB 透明图层范围或通道";
    const int64_t width = int64_t(rect.right) - rect.left, height = int64_t(rect.bottom) - rect.top;
    if (width <= 0 || height <= 0 || width > 16384 || height > 16384 ||
        width * height > 4 * 1024 * 1024) return L"图层超过单次短测范围或为空";
    result.left = rect.left; result.top = rect.top; result.width = LONG(width); result.height = LONG(height);
    if (sites.connected && !FitsPath(sites, rect.left, rect.top, result.width, result.height))
        return L"轨迹越出图层、点数不足或超过单次取样范围";
    struct Bitmap {
        TriglavPlugInBitmapService* service;
        TriglavPlugInBitmapObject object{};
        ~Bitmap() { if (object) service->releaseProc(object); }
    } bitmap{bit};
    if (bit->createProc(&bitmap.object, result.width, result.height, 4,
        kTriglavPlugInBitmapScanlineHorizontalLeftTop) || !bitmap.object) return L"无法创建校验用位图";
    TriglavPlugInPoint zero{}, origin{rect.left, rect.top};
    if (off->getBitmapProc(bitmap.object, &zero, source, &origin, result.width, result.height,
        kTriglavPlugInOffscreenCopyModeNormal)) return L"源像素复制失败";
    TriglavPlugInPtr address{};
    TriglavPlugInInt stride{}, pixelSize{};
    if (bit->getAddressProc(&address, bitmap.object, &zero) || bit->getRowBytesProc(&stride, bitmap.object) ||
        bit->getPixelBytesProc(&pixelSize, bitmap.object) || pixelSize != 4 ||
        !HashRows(static_cast<const BYTE*>(address), stride, result)) return L"位图布局或摘要计算失败";
    if (sites.connected) {
        for (size_t i = 1; i < sites.count; ++i)
            result.segments[i-1] = ReadSegment(static_cast<const BYTE*>(address), stride, result.alpha,
                result.left, result.top, result.width, result.height, sites.points[i-1], sites.points[i]);
    } else for (size_t i = 0; i < sites.count; ++i) {
        result.samples[i] = SampleAlpha(static_cast<const BYTE*>(address), stride, result.alpha,
            result.left, result.top, result.width, result.height, sites.points[i]);
    }
    return nullptr;
}
inline void Capture(TriglavPlugInServer& server, Result* captured = nullptr, bool* succeeded = nullptr) noexcept {
    Result result{};
    const Sites sites = request.sites;
    request.sites = {};
    const wchar_t* error = L"内存分配失败";
    try { error = Read(server, result, sites); } catch (...) {}
    if (captured) *captured = result;
    if (succeeded) *succeeded = !error;
    if (error) {
        swprintf_s(request.status, L"校验 %u 失败：%s", request.ordinal, error);
        return;
    }
    wchar_t hex[65]{};
    constexpr wchar_t alphabet[] = L"0123456789abcdef";
    for (size_t i = 0; i < sizeof(result.sha); ++i) {
        hex[i*2] = alphabet[result.sha[i] >> 4]; hex[i*2+1] = alphabet[result.sha[i] & 15];
    }
    const int header = swprintf_s(request.status, DigestHeaderChars,
        L"校验 %u  范围 (%ld,%ld) %ld×%ld  非透明像素 %lu  A%ld\r\nSHA-256 %s",
        request.ordinal, result.left, result.top, result.width, result.height, result.visible, result.alpha, hex);
    if (header < 0) { wcscpy_s(request.status,L"图层摘要格式化失败"); return; }
    size_t used = size_t(header);
    if (sites.connected) {
        for (size_t i = 1; i < sites.count; ++i) {
            const auto& a = sites.points[i-1];
            const auto& b = sites.points[i];
            const auto& s = result.segments[i-1];
            const int n = swprintf_s(request.status + used, DigestSegmentChars,
                L"\r\n段%zu (%ld,%ld)至(%ld,%ld) 共%u 中心有墨%u 邻域全空%u 最长连续空%u 边缘%u",
                i, a.x, a.y, b.x, b.y, s.count, s.centerInk, s.empty, s.longestEmpty, s.clipped);
            if (n < 0) { wcscpy_s(request.status,L"轨迹取样结果格式化失败"); return; }
            used += size_t(n);
        }
        return;
    }
    for (size_t i = 0; i < sites.count; ++i) {
        const auto& a = result.samples[i];
        wchar_t center[16]{};
        if (a.center < 0) wcscpy_s(center, L"范围外");
        else swprintf_s(center, L"%d", a.center);
        const int written = swprintf_s(request.status + used, DigestSampleChars,
            L"\r\n(%ld,%ld) 中心A %s  3×3有墨/有效 %u/%u  最高A %u",
            sites.points[i].x, sites.points[i].y, center, a.ink, a.valid, a.peak);
        if (written < 0) { wcscpy_s(request.status,L"图层取样结果格式化失败"); return; }
        used += size_t(written);
    }
}
}
