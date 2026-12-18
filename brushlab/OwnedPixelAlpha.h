#pragma once
#include <cstddef>
#include <emmintrin.h>

namespace BrushLabPixelAlpha {
template<class Pixel>
inline bool Valid(const Pixel* pixels, size_t count) noexcept {
    static_assert(sizeof(Pixel) == 8 && offsetof(Pixel, alpha) == 0 && offsetof(Pixel, rgb) == 4,
                  "alpha validation requires the exact owned Pixel layout");
    const auto highAlpha = _mm_set_epi32(0, -65536, 0, -65536);
    const auto zero = _mm_setzero_si128();
    const auto hasInvalidAlpha = [&](const __m128i values) noexcept {
        const auto masked = _mm_and_si128(values, highAlpha);
        return _mm_movemask_epi8(_mm_cmpeq_epi32(masked, zero)) != 0xffff;
    };

    // A high alpha bit survives OR across pixels occupying the same lane.
    // RGB has separate lanes, including its unused high byte.
    while (count >= 16) {
        const auto* p = reinterpret_cast<const __m128i*>(pixels);
        const auto a = _mm_or_si128(_mm_loadu_si128(p), _mm_loadu_si128(p + 1));
        const auto b = _mm_or_si128(_mm_loadu_si128(p + 2), _mm_loadu_si128(p + 3));
        const auto c = _mm_or_si128(_mm_loadu_si128(p + 4), _mm_loadu_si128(p + 5));
        const auto d = _mm_or_si128(_mm_loadu_si128(p + 6), _mm_loadu_si128(p + 7));
        if (hasInvalidAlpha(_mm_or_si128(_mm_or_si128(a, b), _mm_or_si128(c, d)))) return false;
        pixels += 16;
        count -= 16;
    }
    while (count >= 4) {
        const auto* p = reinterpret_cast<const __m128i*>(pixels);
        if (hasInvalidAlpha(_mm_or_si128(_mm_loadu_si128(p), _mm_loadu_si128(p + 1)))) return false;
        pixels += 4;
        count -= 4;
    }
    for (size_t i = 0; i < count; ++i)
        if (pixels[i].alpha > 65535) return false;
    return true;
}
}
