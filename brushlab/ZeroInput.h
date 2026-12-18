#pragma once
#include <cstdint>
#include <emmintrin.h>
#include <type_traits>
#include <vector>

namespace BrushLabZeroInput {
// All eight bytes matter, including hidden RGB and its high byte.
template<class Pixel>
bool EntirelyZero(const std::vector<Pixel>& values) noexcept {
    static_assert(std::is_trivially_copyable_v<Pixel> && sizeof(Pixel)==8);
    const size_t n=values.size();
    if (!n) return false;
    const auto nonzero=[](const Pixel& p){return (p.alpha|p.rgb)!=0;};
    if (nonzero(values.front()) || nonzero(values[n/2]) || nonzero(values.back())) return false;
    const __m128i zero=_mm_setzero_si128();
    size_t i=0;
    for (;n-i>=8;i+=8) {
        const auto* p=reinterpret_cast<const __m128i*>(values.data()+i);
        const auto a=_mm_or_si128(_mm_loadu_si128(p),_mm_loadu_si128(p+1));
        const auto b=_mm_or_si128(_mm_loadu_si128(p+2),_mm_loadu_si128(p+3));
        if (_mm_movemask_epi8(_mm_cmpeq_epi8(_mm_or_si128(a,b),zero))!=0xffff) return false;
    }
    for (;i<n;++i) if (nonzero(values[i])) return false;
    return true;
}
}
