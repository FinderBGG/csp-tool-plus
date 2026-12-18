#pragma once
#include <windows.h>
#include <cstdint>
#include <vector>
#include <algorithm>
#include <cstring>

namespace BrushLabTip {
// Single-layer 1-bpp Monochrome XOR cursor architecture (zero second border, zero fallback lag up to 1024px):
//   All dimensions 1..1024 use 1-bpp Monochrome XOR (hbmColor = nullptr, double-height
//   hbmMask: top half AND = all 1s, bottom half XOR = exact 1-px outline).
//   Using 1-bpp Monochrome XOR uniformly (instead of 32-bpp alpha=0 Color XOR <= 256px)
//   guarantees visibility across ALL Windows 10/11 hardware and software DWM cursor paths:
//   DPI scaling (>100% on Win10 without SetThreadCursorCreationScaling), Indirect Display
//   Drivers (virtual/remote monitors), non-square/medium brush sizes exceeding hardware
//   MaskedColor cursor caps (e.g. 76x96, 128x168), stylus hover, and MPO — where DWM's
//   software AC_SRC_OVER compositor drops alpha=0 32-bpp Color XOR pixels to 100% invisible.
//   Preserves strictly single-layer 1-px real-time color inversion (dst ^ 0xFFFFFF) and
//   full R66 hover invalidation skipping across all brush shapes and zoom levels.
inline constexpr unsigned MaxColorXorDimension = 0;
inline constexpr unsigned MaxCursorDimension = 1024;
// Phase 9B + 18: DirectComposition GPU vector brush outline layer breaks BOTH the 1024px Win32
// HCURSOR cap AND CSP's 2500px (0x9c4) CPU outline kill switch (supports up to 262,144px / 6400% zoom)!
inline constexpr unsigned MaxGpuOutlineDimension = 262144;

struct Shape {
    unsigned width = 0, height = 0, hotspotX = 0, hotspotY = 0;
    unsigned sourceWidth = 0, sourceHeight = 0, padX = 0, padY = 0;
    uint32_t xorRgb = 0;
    uint64_t activePixels = 0;
    bool monochromeXor = false;
    std::vector<uint32_t> color; // used when !monochromeXor
    std::vector<uint8_t> monoMask; // double-height 1-bpp AND+XOR planes when monochromeXor
    static bool Make(unsigned w, unsigned h, unsigned hx, unsigned hy,
                     const uint8_t* alpha, size_t count, uint32_t nativeBgr, Shape& result) {
        if (!alpha || !w || !h || w > MaxCursorDimension || h > MaxCursorDimension ||
            hx >= w || hy >= h || count != size_t(w) * h) return false;
        Shape next;
        next.sourceWidth = w;
        next.sourceHeight = h;
        next.xorRgb = (~nativeBgr) & 0x00FFFFFFu;
        next.monochromeXor = (w > MaxColorXorDimension || h > MaxColorXorDimension);
        for (size_t i = 0; i < count; ++i) {
            if (alpha[i] != 0 && alpha[i] != 255) return false;
            next.activePixels += (alpha[i] != 0);
        }
        if (!next.activePixels || !next.xorRgb) return false;
        if (!next.monochromeXor) {
            next.width = w;
            next.height = h;
            next.hotspotX = hx;
            next.hotspotY = hy;
            next.color.resize(count);
            for (size_t i = 0; i < count; ++i) {
                next.color[i] = alpha[i] ? next.xorRgb : 0u;
            }
        } else {
            // Hardware monochrome cursor planes (WDDM/NVIDIA/IDD) expect DWORD-aligned (32px multiple)
            // scanlines and square power-of-2 hardware dimensions (64/128/256) with zero partial
            // trailing bits; unaligned widths with active pixels at x = w - 1 suffer right-edge
            // clipping at small/medium brush sizes until zooming pushes the cursor onto DWM software.
            // Center the exact w*h outline inside a transparent padded (cw*ch) canvas and shift the
            // hotspot by (+padX, +padY) so screen placement stays bit-exact with zero right-edge gap.
            constexpr unsigned kMargin = 2;
            const unsigned needW = (w + 2 * kMargin <= MaxCursorDimension) ? (w + 2 * kMargin) : w;
            const unsigned needH = (h + 2 * kMargin <= MaxCursorDimension) ? (h + 2 * kMargin) : h;
            const unsigned maxNeed = (std::max)(needW, needH);
            unsigned cw = 0, ch = 0;
            if (maxNeed <= 64u) {
                cw = ch = 64u;
            } else if (maxNeed <= 128u) {
                cw = ch = 128u;
            } else if (maxNeed <= 256u) {
                cw = ch = 256u;
            } else {
                cw = (std::min)(MaxCursorDimension, ((needW + 31u) / 32u) * 32u);
                ch = (std::min)(MaxCursorDimension, ((needH + 31u) / 32u) * 32u);
            }
            const unsigned padX = (cw - w) / 2u;
            const unsigned padY = (ch - h) / 2u;
            next.width = cw;
            next.height = ch;
            next.padX = padX;
            next.padY = padY;
            next.hotspotX = hx + padX;
            next.hotspotY = hy + padY;

            const size_t stride = ((cw + 15u) / 16u) * 2u; // exact cw/8, always a multiple of 4 bytes
            const size_t planeBytes = stride * ch;
            next.monoMask.assign(planeBytes * 2u, uint8_t(0));
            // Top half: AND mask = all 1s (preserve destination pixel everywhere).
            std::fill_n(next.monoMask.data(), planeBytes, uint8_t(0xFF));
            // Bottom half: XOR mask = 1 on exact outline pixels shifted by (+padX, +padY).
            uint8_t* xorPlane = next.monoMask.data() + planeBytes;
            for (unsigned y = 0; y < h; ++y) {
                const uint8_t* srcRow = alpha + size_t(y) * w;
                uint8_t* dstRow = xorPlane + size_t(y + padY) * stride;
                for (unsigned x = 0; x < w; ++x) {
                    if (srcRow[x]) {
                        const unsigned dx = x + padX;
                        dstRow[dx >> 3] |= static_cast<uint8_t>(0x80u >> (dx & 7));
                    }
                }
            }
        }
        result = std::move(next);
        return true;
    }
};

struct CursorScalingGuard {
    using SetScalingFn = UINT(WINAPI*)(UINT);
    SetScalingFn fn = nullptr;
    UINT previous = 0;
    bool active = false;
    CursorScalingGuard() noexcept {
        constexpr UINT kCursorCreationScalingNone = 1;
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        if (!user32) return;
        fn = reinterpret_cast<SetScalingFn>(GetProcAddress(user32, "SetThreadCursorCreationScaling"));
        if (!fn) return;
        previous = fn(kCursorCreationScalingNone);
        active = (previous != 0);
    }
    ~CursorScalingGuard() {
        if (active && fn) fn(previous);
    }
};

inline HCURSOR CreateShapeCursor(const Shape& shape) noexcept {
    if (!shape.width || !shape.height ||
        shape.width > MaxCursorDimension || shape.height > MaxCursorDimension) return nullptr;
    if (shape.monochromeXor) {
        const size_t stride = ((shape.width + 15) / 16) * 2;
        if (shape.monoMask.size() != stride * shape.height * 2) return nullptr;
        HBITMAP mono = CreateBitmap(static_cast<int>(shape.width), static_cast<int>(shape.height * 2), 1, 1, shape.monoMask.data());
        if (!mono) return nullptr;
        ICONINFO info{};
        info.fIcon = FALSE;
        info.xHotspot = shape.hotspotX;
        info.yHotspot = shape.hotspotY;
        info.hbmMask = mono;
        info.hbmColor = nullptr;
        HCURSOR cursor = nullptr;
        {
            CursorScalingGuard scalingGuard;
            cursor = static_cast<HCURSOR>(CreateIconIndirect(&info));
        }
        DeleteObject(mono);
        return cursor;
    }
    if (shape.color.size() != size_t(shape.width) * shape.height) return nullptr;
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = static_cast<LONG>(shape.width);
    bmi.bmiHeader.biHeight = -static_cast<LONG>(shape.height);
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP color = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!color || !bits) {
        if (color) DeleteObject(color);
        return nullptr;
    }
    // 1-bpp CreateBitmap rows are WORD aligned. All AND bits = 1 (0xFF),
    // combined with 32-bpp alpha=0 XOR color pixels -> dst = dst ^ xorRgb = ~(dst ^ nativeBgr).
    const size_t stride = ((shape.width + 15) / 16) * 2;
    std::vector<uint8_t> mask;
    try {
        mask.assign(stride * shape.height, uint8_t(0xFF));
    } catch (...) {
        DeleteObject(color);
        return nullptr;
    }
    HBITMAP andMask = CreateBitmap(static_cast<int>(shape.width), static_cast<int>(shape.height), 1, 1, mask.data());
    if (!andMask) {
        DeleteObject(color);
        return nullptr;
    }
    std::memcpy(bits, shape.color.data(), shape.color.size() * 4);
    GdiFlush();
    ICONINFO info{};
    info.fIcon = FALSE;
    info.xHotspot = shape.hotspotX;
    info.yHotspot = shape.hotspotY;
    info.hbmColor = color;
    info.hbmMask = andMask;
    HCURSOR cursor = nullptr;
    {
        CursorScalingGuard scalingGuard;
        cursor = static_cast<HCURSOR>(CreateIconIndirect(&info));
    }
    DeleteObject(andMask);
    DeleteObject(color);
    return cursor;
}
}
