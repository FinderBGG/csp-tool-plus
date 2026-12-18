#pragma once
#include <windows.h>
#include <cstddef>
#include <cstdint>
#include <cwchar>

namespace BrushLabLayerDigest {
constexpr size_t MaxSites = 64;
constexpr int MaxSiteText = int(MaxSites) * 48;
struct Site {
    LONG x{}, y{};
};
struct Sites {
    Site points[MaxSites]{};
    size_t count{};
    bool connected{};
};
struct AlphaWindow {
    int center{-1};
    unsigned valid{}, ink{}, peak{};
};

inline bool ParseSiteCoordinate(const wchar_t*& p, LONG& value) noexcept {
    while (*p == L' ' || *p == L'\t') ++p;
    const bool negative = *p == L'-';
    if (negative || *p == L'+') ++p;
    if (*p < L'0' || *p > L'9') return false;
    const int64_t limit = negative ? 2147483648LL : 2147483647LL;
    int64_t number = 0;
    while (*p >= L'0' && *p <= L'9') {
        number = number * 10 + (*p++ - L'0');
        if (number > limit) return false;
    }
    value = static_cast<LONG>(negative ? -number : number);
    while (*p == L' ' || *p == L'\t') ++p;
    return true;
}
inline bool ParseSites(const wchar_t* p, Sites& out) noexcept {
    Sites parsed{};
    out = {};
    if (!p) return false;
    if (!std::wcsncmp(p,L"轨迹",2) && (p[2] == L'\r' || p[2] == L'\n')) {
        parsed.connected = true;
        p += 2;
    }
    for (;;) {
        while (*p == L' ' || *p == L'\t' || *p == L'\r' || *p == L'\n') ++p;
        if (!*p) break;
        if (parsed.count == MaxSites) return false;
        Site& site = parsed.points[parsed.count];
        if (!ParseSiteCoordinate(p, site.x) || *p != L',') return false;
        ++p;
        if (!ParseSiteCoordinate(p, site.y) || (*p && *p != L'\r' && *p != L'\n')) return false;
        ++parsed.count;
    }
    if (parsed.count < (parsed.connected ? 2u : 1u)) return false;
    out = parsed;
    return true;
}

// Layout is validated by the existing digest before calling here.
inline AlphaWindow SampleAlpha(const BYTE* base, LONG stride, LONG alpha, LONG left,
                               LONG top, LONG width, LONG height, Site site) noexcept {
    AlphaWindow result{};
    const int64_t cx = int64_t(site.x) - left, cy = int64_t(site.y) - top;
    for (int dy = -1; dy <= 1; ++dy) {
        const int64_t y = cy + dy;
        if (y < 0 || y >= height) continue;
        for (int dx = -1; dx <= 1; ++dx) {
            const int64_t x = cx + dx;
            if (x < 0 || x >= width) continue;
            const BYTE a = base[size_t(y) * stride + size_t(x) * 4 + alpha];
            if (!dx && !dy) result.center = a;
            ++result.valid;
            if (a) ++result.ink;
            if (a > result.peak) result.peak = a;
        }
    }
    return result;
}
}
