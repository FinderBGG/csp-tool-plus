#pragma once
#include <windows.h>
#include <cwchar>
#include "LayerSites.h"

namespace BrushLabLayerDigest {
constexpr size_t DigestHeaderChars = 256;
constexpr size_t DigestSampleChars = 96;
constexpr size_t DigestSegmentChars = 144;
// The filter and its panel both run on the owner's UI thread. Only this
// diagnostic state survives a callback. No SDK object or pixel address does.
struct Request {
    HWND owner{};
    ULONGLONG expires{};
    ULONGLONG armedAt{};
    unsigned ordinal{};
    wchar_t status[DigestHeaderChars + MaxSites * DigestSegmentChars]{};
    Sites sites{};
};
inline thread_local Request request{};

inline bool Arm(HWND owner, ULONGLONG now, const Sites& sites = {}) noexcept {
    if (!owner || sites.count > MaxSites || GetWindowThreadProcessId(owner, nullptr) != GetCurrentThreadId()) return false;
    request.sites = sites;
    request.owner = owner;
    request.armedAt = now;
    request.expires = now + 60000;
    wcscpy_s(request.status, L"等待下一次打开滤镜，60 秒内有效。");
    return true;
}
inline bool Take(HWND owner, ULONGLONG now) noexcept {
    if (!request.owner) return false;
    const bool valid = owner == request.owner && now < request.expires;
    request.owner = nullptr;
    if (valid) ++request.ordinal;
    else {
        request.sites = {};
        wcscpy_s(request.status, L"校验请求已过期或窗口已切换。");
    }
    return valid;
}
}
