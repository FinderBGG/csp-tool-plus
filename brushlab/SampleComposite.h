#pragma once
#include "OwnedBrushMath.h"
#include "CapturedFieldRows.h"
#include "MixedGray24.h"
#include <type_traits>
#include "GpuBatchStages.h"
#include <stdexcept>
#include <emmintrin.h>

namespace BrushLabSampled {
using Pixel=BrushGpuCompute::Pixel;
using Row=BrushGpuCompute::Row;
class InvalidSampleWord final: public std::runtime_error {
public:
    InvalidSampleWord():std::runtime_error("invalid sampled brush field") {}
};

inline Pixel ComposeLane(uint32_t s,const Row& row,const BrushRow::ColorPair& colors,Pixel pixel) {
    if(!s)return pixel;
    const uint32_t coverage=s&65535u,gray=s>>16;
    if(!coverage || coverage>32768 || gray>255)throw InvalidSampleWord();
    const uint32_t source=gray ? colors.Apply((gray*257+1)>>1) : (row.colors[0]&0x00ffffffu);
    if(row.ink[1]==32768 && !row.ink[2] && (pixel.rgb&0xffffffu)==source) {
        if(coverage==32768)pixel.alpha=32768;
        else if(pixel.alpha<32768)pixel.alpha+=((32768-pixel.alpha)*coverage)>>15;
        return pixel;
    }
    uint16_t alpha=uint16_t(pixel.alpha);
    BrushRow::BlendPacked(&alpha,reinterpret_cast<uint8_t*>(&pixel.rgb),coverage,row.ink[1],row.ink[2]!=0,source);
    pixel.alpha=alpha;return pixel;
}

inline __m128i Select(__m128i mask,__m128i yes,__m128i no) noexcept {
    return _mm_or_si128(_mm_and_si128(mask,yes),_mm_andnot_si128(mask,no));
}

struct VectorColorPair {
    __m128i first,second,pairB,pairG,pairR;
    bool uniform;
    VectorColorPair(uint32_t c0,uint32_t c1) noexcept {
        c0&=0x00ffffffu;
        c1&=0x00ffffffu;
        uniform=(c0==c1);
        first=_mm_set1_epi32(BrushRow::Signed(c0));
        second=_mm_set1_epi32(BrushRow::Signed(c1));
        pairB=_mm_set1_epi32(BrushRow::Signed(((c1&255u)<<16)|(c0&255u)));
        pairG=_mm_set1_epi32(BrushRow::Signed((((c1>>8)&255u)<<16)|((c0>>8)&255u)));
        pairR=_mm_set1_epi32(BrushRow::Signed((((c1>>16)&255u)<<16)|((c0>>16)&255u)));
    }
    __m128i Apply(__m128i gray,__m128i firstGray) const noexcept {
        if(uniform || _mm_movemask_epi8(firstGray)==0xffff)return first;
        const auto one=_mm_set1_epi32(1);
        const auto full=_mm_set1_epi32(32768);
        const auto w=_mm_srli_epi32(_mm_add_epi32(_mm_add_epi32(_mm_slli_epi32(gray,8),gray),one),1);
        const auto invW=_mm_sub_epi32(full,w);
        const auto weights=_mm_or_si128(invW,_mm_slli_epi32(w,16));
        const auto half15=_mm_set1_epi32(16384);
        const auto chB=_mm_srli_epi32(_mm_add_epi32(_mm_madd_epi16(weights,pairB),half15),15);
        const auto chG=_mm_srli_epi32(_mm_add_epi32(_mm_madd_epi16(weights,pairG),half15),15);
        const auto chR=_mm_srli_epi32(_mm_add_epi32(_mm_madd_epi16(weights,pairR),half15),15);
        const auto blended=_mm_or_si128(chB,_mm_or_si128(_mm_slli_epi32(chG,8),_mm_slli_epi32(chR,16)));
        const auto maxGray=_mm_cmpeq_epi32(gray,_mm_set1_epi32(255));
        return Select(firstGray,first,Select(maxGray,second,blended));
    }
};

// For full target, a pixel needs scalar interpolation only if the old RGB
// differs from the resolved source color and its contribution survives.
template<bool Count=false, bool CoverageOnly=false>
inline int FourWordsPair(__m128i words,const Pixel* before,Pixel* out,const VectorColorPair& vcolors,uint32_t* zeroGroupCount=nullptr) {
    const auto zero=_mm_setzero_si128(),full=_mm_set1_epi32(32768);

    // A zero word includes both coverage and gray. Every source byte must be zero
    // before all four destination pixels (including their unused high byte) can be copied.
    if(_mm_movemask_epi8(_mm_cmpeq_epi8(words,zero))==0xffff) {
        if constexpr(Count)++*zeroGroupCount;
        std::memcpy(out,before,4*sizeof(Pixel));
        return 0;
    }
    // The typed field is zero-extended by the reader. Its only payload is coverage.
    const auto cv = CoverageOnly ? words : _mm_and_si128(words,_mm_set1_epi32(65535));
    const auto empty = _mm_cmpeq_epi32(cv,zero);
    __m128i gray = zero;
    __m128i firstGray = _mm_cmpeq_epi32(zero,zero);
    auto invalid = _mm_cmpgt_epi32(cv,full);
    if constexpr (!CoverageOnly) {
        gray = _mm_srli_epi32(words,16);
        firstGray = _mm_cmpeq_epi32(gray,zero);
        invalid = _mm_or_si128(invalid,_mm_or_si128(_mm_cmpgt_epi32(gray,_mm_set1_epi32(255)),_mm_andnot_si128(firstGray,empty)));
    }
    if(_mm_movemask_epi8(invalid))throw InvalidSampleWord();
    const auto source = CoverageOnly ? vcolors.first : vcolors.Apply(gray,firstGray);
    auto lo=_mm_loadu_si128(reinterpret_cast<const __m128i*>(before));
    auto hi=_mm_loadu_si128(reinterpret_cast<const __m128i*>(before+2));
    auto a=_mm_castps_si128(_mm_shuffle_ps(_mm_castsi128_ps(lo),_mm_castsi128_ps(hi),_MM_SHUFFLE(2,0,2,0)));
    auto rgb=_mm_castps_si128(_mm_shuffle_ps(_mm_castsi128_ps(lo),_mm_castsi128_ps(hi),_MM_SHUFFLE(3,1,3,1)));
    // Defense-in-depth: mask remain to 0 when before.alpha >= 65536 (nonzero high 16 bits).
    auto validLowAlpha=_mm_cmpeq_epi32(_mm_srli_epi32(a,16),zero);
    auto remain=_mm_and_si128(validLowAlpha,_mm_subs_epu16(full,a));
    auto upper=_mm_mulhi_epu16(remain,cv),lower=_mm_mullo_epi16(remain,cv);
    auto gain=_mm_or_si128(_mm_slli_epi32(upper,1),_mm_srli_epi32(lower,15));
    auto opaque=_mm_cmpeq_epi32(cv,full);
    auto next=Select(opaque,full,_mm_add_epi32(a,gain));
    auto sameRGB=_mm_cmpeq_epi32(_mm_and_si128(rgb,_mm_set1_epi32(0xffffff)),source);
    auto simple=_mm_or_si128(sameRGB,_mm_or_si128(opaque,_mm_or_si128(_mm_cmpeq_epi32(a,zero),_mm_cmpeq_epi32(next,cv))));
    const auto fast=_mm_or_si128(empty,simple);
    const int slow=15^_mm_movemask_ps(_mm_castsi128_ps(fast));
    if(slow!=15) {
        auto packed=Select(empty,rgb,_mm_or_si128(_mm_and_si128(rgb,_mm_set1_epi32(-16777216)),source));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(out),_mm_unpacklo_epi32(next,packed));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(out+2),_mm_unpackhi_epi32(next,packed));
    }
    return slow;
}

// For full target, a first-color pixel needs interpolation only if the old RGB
// differs and its contribution survives. Other lanes use the scalar integer blend.
template<bool Count=false, bool CoverageOnly=false> inline int FourWords(__m128i words,const Pixel* before,Pixel* out,__m128i first,uint32_t* zeroGroupCount=nullptr) {
    const auto zero=_mm_setzero_si128(),full=_mm_set1_epi32(32768);
    first=_mm_and_si128(first,_mm_set1_epi32(0xffffff));

    // A zero word includes both coverage and gray. Every source byte must be zero
    // before all four destination pixels (including their unused high byte) can be copied.
    if(_mm_movemask_epi8(_mm_cmpeq_epi8(words,zero))==0xffff) {
        if constexpr(Count)++*zeroGroupCount;
        std::memcpy(out,before,4*sizeof(Pixel));
        return 0;
    }
    // The typed field is zero-extended by the reader. Its only payload is coverage.
    const auto cv = CoverageOnly ? words : _mm_and_si128(words,_mm_set1_epi32(65535));
    const auto empty = _mm_cmpeq_epi32(cv,zero);
    __m128i firstGray = _mm_cmpeq_epi32(zero,zero);
    auto invalid = _mm_cmpgt_epi32(cv,full);
    if constexpr (!CoverageOnly) {
        const auto gray = _mm_srli_epi32(words,16);
        firstGray = _mm_cmpeq_epi32(gray,zero);
        invalid = _mm_or_si128(invalid,_mm_or_si128(_mm_cmpgt_epi32(gray,_mm_set1_epi32(255)),_mm_andnot_si128(firstGray,empty)));
    }
    if(_mm_movemask_epi8(invalid))throw InvalidSampleWord();
    auto lo=_mm_loadu_si128(reinterpret_cast<const __m128i*>(before));
    auto hi=_mm_loadu_si128(reinterpret_cast<const __m128i*>(before+2));
    auto a=_mm_castps_si128(_mm_shuffle_ps(_mm_castsi128_ps(lo),_mm_castsi128_ps(hi),_MM_SHUFFLE(2,0,2,0)));
    auto rgb=_mm_castps_si128(_mm_shuffle_ps(_mm_castsi128_ps(lo),_mm_castsi128_ps(hi),_MM_SHUFFLE(3,1,3,1)));
    // Defense-in-depth: mask remain to 0 when before.alpha >= 65536 (nonzero high 16 bits).
    auto validLowAlpha=_mm_cmpeq_epi32(_mm_srli_epi32(a,16),zero);
    auto remain=_mm_and_si128(validLowAlpha,_mm_subs_epu16(full,a));
    auto upper=_mm_mulhi_epu16(remain,cv),lower=_mm_mullo_epi16(remain,cv);
    auto gain=_mm_or_si128(_mm_slli_epi32(upper,1),_mm_srli_epi32(lower,15));
    auto opaque=_mm_cmpeq_epi32(cv,full);
    auto next=Select(opaque,full,_mm_add_epi32(a,gain));
    auto sameRGB=_mm_cmpeq_epi32(_mm_and_si128(rgb,_mm_set1_epi32(0xffffff)),first);
    auto simple=_mm_or_si128(sameRGB,_mm_or_si128(opaque,_mm_or_si128(_mm_cmpeq_epi32(a,zero),_mm_cmpeq_epi32(next,cv))));
    const auto fast=_mm_or_si128(empty,CoverageOnly ? simple : _mm_and_si128(firstGray,simple));
    const int slow=15^_mm_movemask_ps(_mm_castsi128_ps(fast));
    if(slow!=15) {
        auto packed=Select(empty,rgb,_mm_or_si128(_mm_and_si128(rgb,_mm_set1_epi32(-16777216)),first));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(out),_mm_unpacklo_epi32(next,packed));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(out+2),_mm_unpackhi_epi32(next,packed));
    }
    return slow;
}

template<bool Count=false> inline int Four(const void* src,const Pixel* before,Pixel* out,__m128i first,uint32_t* zeroGroupCount=nullptr) {
    return FourWords<Count>(_mm_loadu_si128(static_cast<const __m128i*>(src)),before,out,first,zeroGroupCount);
}

using GroupCounts=BrushLabSharedGpu::SampleGroupCounts;

// Only covered lanes need matching colors. Each untouched lane keeps its entire pixel.
template<bool Count> inline bool EightMatchingCoverage(__m128i coverage,const Pixel* before,Pixel* out,
                                                        __m128i first,GroupCounts& counts) {
    const auto zero=_mm_setzero_si128();
    const auto emptyWords=_mm_cmpeq_epi16(coverage,zero);
    const int emptyMask=_mm_movemask_epi8(emptyWords);
    if(emptyMask==0xffff) {
        std::memcpy(out,before,8*sizeof(Pixel));
        if constexpr(Count) {
            counts.zero+=2;
            ++counts.eightEmpty;
        }
        return true;
    }

    const auto p0=_mm_loadu_si128(reinterpret_cast<const __m128i*>(before));
    const auto p1=_mm_loadu_si128(reinterpret_cast<const __m128i*>(before+2));
    const auto p2=_mm_loadu_si128(reinterpret_cast<const __m128i*>(before+4));
    const auto p3=_mm_loadu_si128(reinterpret_cast<const __m128i*>(before+6));
    const auto a0=_mm_castps_si128(_mm_shuffle_ps(_mm_castsi128_ps(p0),_mm_castsi128_ps(p1),_MM_SHUFFLE(2,0,2,0)));
    const auto a1=_mm_castps_si128(_mm_shuffle_ps(_mm_castsi128_ps(p2),_mm_castsi128_ps(p3),_MM_SHUFFLE(2,0,2,0)));
    const auto rgb0=_mm_castps_si128(_mm_shuffle_ps(_mm_castsi128_ps(p0),_mm_castsi128_ps(p1),_MM_SHUFFLE(3,1,3,1)));
    const auto rgb1=_mm_castps_si128(_mm_shuffle_ps(_mm_castsi128_ps(p2),_mm_castsi128_ps(p3),_MM_SHUFFLE(3,1,3,1)));
    const auto empty0=_mm_unpacklo_epi16(emptyWords,emptyWords);
    const auto empty1=_mm_unpackhi_epi16(emptyWords,emptyWords);
    const auto limit=_mm_set1_epi16(-32768);
    // Blank canvas 8-pixel fast path: when all 8 prior alphas are 0, result alpha = coverage and rgb = first (preserving high byte).
    if(_mm_movemask_epi8(_mm_cmpeq_epi32(_mm_or_si128(a0,a1),zero))==0xffff) {
        const auto invalid=_mm_subs_epu16(coverage,limit);
        if(_mm_movemask_epi8(_mm_cmpeq_epi16(invalid,zero))!=0xffff)throw InvalidSampleWord();
        const auto hiMask=_mm_set1_epi32(-16777216);
        const auto outRgb0=Select(empty0,rgb0,_mm_or_si128(_mm_and_si128(rgb0,hiMask),first));
        const auto outRgb1=Select(empty1,rgb1,_mm_or_si128(_mm_and_si128(rgb1,hiMask),first));
        const auto alpha0=_mm_unpacklo_epi16(coverage,zero),alpha1=_mm_unpackhi_epi16(coverage,zero);
        _mm_storeu_si128(reinterpret_cast<__m128i*>(out),_mm_unpacklo_epi32(alpha0,outRgb0));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(out+2),_mm_unpackhi_epi32(alpha0,outRgb0));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(out+4),_mm_unpacklo_epi32(alpha1,outRgb1));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(out+6),_mm_unpackhi_epi32(alpha1,outRgb1));
        if constexpr(Count) {
            counts.zero+=((emptyMask & 255)==255)+((emptyMask >> 8)==255);
            ++counts.eightMatching;
        }
        return true;
    }
    const auto rgbMask=_mm_set1_epi32(0xffffff);
    const auto differing0=_mm_xor_si128(_mm_and_si128(rgb0,rgbMask),first);
    const auto differing1=_mm_xor_si128(_mm_and_si128(rgb1,rgbMask),first);
    const auto coveredDifferences=_mm_or_si128(
        _mm_andnot_si128(empty0,differing0),
        _mm_andnot_si128(empty1,differing1));
    if(_mm_movemask_epi8(_mm_cmpeq_epi32(coveredDifferences,zero))!=0xffff)return false;

    const auto invalid=_mm_subs_epu16(coverage,limit);
    if(_mm_movemask_epi8(_mm_cmpeq_epi16(invalid,zero))!=0xffff)throw InvalidSampleWord();

    // The producer already validates 0..65535. Retain the existing wide route
    // as well if an independent caller supplies pixels outside that contract.
    if(_mm_movemask_epi8(_mm_cmpeq_epi32(_mm_srli_epi32(_mm_or_si128(a0,a1),16),zero))!=0xffff)return false;
    const auto bias=_mm_set1_epi32(32768);
    const auto a=_mm_xor_si128(_mm_packs_epi32(_mm_sub_epi32(a0,bias),_mm_sub_epi32(a1,bias)),limit);
    const auto remain=_mm_subs_epu16(limit,a);
    const auto high=_mm_mulhi_epu16(remain,coverage);
    const auto low=_mm_mullo_epi16(remain,coverage);
    const auto gain=_mm_or_si128(_mm_slli_epi16(high,1),_mm_srli_epi16(low,15));
    const auto next=Select(_mm_cmpeq_epi16(coverage,limit),limit,_mm_add_epi16(a,gain));
    const auto alpha0=_mm_unpacklo_epi16(next,zero),alpha1=_mm_unpackhi_epi16(next,zero);
    _mm_storeu_si128(reinterpret_cast<__m128i*>(out),_mm_unpacklo_epi32(alpha0,rgb0));
    _mm_storeu_si128(reinterpret_cast<__m128i*>(out+2),_mm_unpackhi_epi32(alpha0,rgb0));
    _mm_storeu_si128(reinterpret_cast<__m128i*>(out+4),_mm_unpacklo_epi32(alpha1,rgb1));
    _mm_storeu_si128(reinterpret_cast<__m128i*>(out+6),_mm_unpackhi_epi32(alpha1,rgb1));
    if constexpr(Count) {
        counts.zero+=((emptyMask & 255)==255)+((emptyMask >> 8)==255);
        ++counts.eightMatching;
    }
    return true;
}

template<class Word> inline uint32_t ReadLane(const unsigned char* src,unsigned k) noexcept {
    if constexpr(std::is_same_v<Word,BrushLabMixed24::Word>)return BrushLabMixed24::Read(src+3*k);
    else {Word value;std::memcpy(&value,src+sizeof(Word)*k,sizeof value);return value;}
}
template<bool Count,class Word=uint32_t> void CompositeInto(const void* bytes,BrushLabRowUpload::BlendRows rows,
        const std::vector<Pixel>& before,GroupCounts& counts,bool sharedBlend,std::vector<Pixel>& result) {
    static_assert(sizeof(Pixel)==8 && offsetof(Pixel,alpha)==0 && offsetof(Pixel,rgb)==4);
    result.resize(before.size());
    const auto* src=static_cast<const unsigned char*>(bytes);
    const bool shuffleEight=std::is_same_v<Word,BrushLabMixed24::Word> && BrushLabMixed24::CanShuffleEight();
    const auto blend=[&](const Row& r,unsigned at,unsigned end) {
        const BrushRow::ColorPair colors(r.colors[0]&0x00ffffffu,r.colors[1]&0x00ffffffu);
        if(r.ink[1]==32768 && !r.ink[2]) {
            const VectorColorPair vcolors(r.colors[0],r.colors[1]);
            const auto first=vcolors.first;
            if constexpr(Count)counts.groups+=(end-at)/4;
            auto finishFour=[&](unsigned pos,__m128i words) {
                const int slow=FourWordsPair<Count,sizeof(Word)==2>(words,before.data()+pos,result.data()+pos,vcolors,&counts.zero);
                if(slow) {
                    alignas(16) uint32_t laneWords[4];
                    _mm_store_si128(reinterpret_cast<__m128i*>(laneWords),words);
                    for(unsigned k=0;k<4;++k)if(slow & (1<<k)) {
                        result[pos+k]=ComposeLane(laneWords[k],r,colors,before[pos+k]);
                    }
                }
            };
            if constexpr(sizeof(Word)==2) {
                if constexpr(Count)counts.eightGroups+=(end-at)/8;
                for(;end-at>=8;at+=8) {
                    const auto pair=_mm_loadu_si128(reinterpret_cast<const __m128i*>(src+2*at));
                    if(EightMatchingCoverage<Count>(pair,before.data()+at,result.data()+at,first,counts))continue;
                    finishFour(at,_mm_unpacklo_epi16(pair,_mm_setzero_si128()));
                    finishFour(at+4,_mm_unpackhi_epi16(pair,_mm_setzero_si128()));
                }
            }
            if constexpr(std::is_same_v<Word,BrushLabMixed24::Word>) {
                if(shuffleEight) {
                    if constexpr(Count)counts.mixedEightGroups+=(end-at)/8;
                    for(;end-at>=8;at+=8) {
                        __m128i low,high;
                        if(!BrushLabMixed24::ReadEight(src+3*at,low,high)) {
                            std::memcpy(result.data()+at,before.data()+at,8*sizeof(Pixel));
                            if constexpr(Count){counts.zero+=2;++counts.mixedEightEmpty;}
                            continue;
                        }
                        finishFour(at,low);
                        finishFour(at+4,high);
                    }
                }
            }
            for(;end-at>=4;at+=4) {
                __m128i words;
                if constexpr(sizeof(Word)==2) {
                    const auto packed=_mm_loadl_epi64(reinterpret_cast<const __m128i*>(src+2*at));
                    words=_mm_unpacklo_epi16(packed,_mm_setzero_si128());
                } else if constexpr(std::is_same_v<Word,BrushLabMixed24::Word>)words=BrushLabMixed24::Four(src+3*at);
                else words=_mm_loadu_si128(reinterpret_cast<const __m128i*>(src+4*at));
                finishFour(at,words);
            }
        }
        for(;at<end;++at) {
            const uint32_t word=ReadLane<Word>(src,at);
            result[at]=ComposeLane(word,r,colors,before[at]);
        }
    };
    // Field words and original pixels share the same consecutive indices. Geometry
    // has already been sampled on the GPU. Only the color pair and blend mode
    // are consumed here, and the immutable row plan proves they all match.
    if(sharedBlend && !rows.empty()) {
        blend(rows.front(),0,static_cast<unsigned>(before.size()));
    } else {
        for(const auto& row:rows)blend(row,row.geometry[0],row.geometry[0]+row.geometry[1]);
    }
}

template<bool Count,class Word=uint32_t> std::vector<Pixel> Composite(const void* bytes,const std::vector<Row>& rows,
        const std::vector<Pixel>& before,GroupCounts& counts,bool sharedBlend=false) {
    std::vector<Pixel> result;
    CompositeInto<Count,Word>(bytes,rows,before,counts,sharedBlend,result);
    return result;
}

template<class Word=uint32_t> inline void VectorCompositeInto(const void* bytes,BrushLabRowUpload::BlendRows rows,
        const std::vector<Pixel>& before,GroupCounts* observed,bool sharedBlend,std::vector<Pixel>& result) {
    GroupCounts counts{};
    if (observed) {
        CompositeInto<true,Word>(bytes,rows,before,counts,sharedBlend,result);
        *observed=counts;
    } else {
        CompositeInto<false,Word>(bytes,rows,before,counts,sharedBlend,result);
    }
}

template<class Word=uint32_t> inline std::vector<Pixel> VectorComposite(const void* bytes,const std::vector<Row>& rows,
                                          const std::vector<Pixel>& before,GroupCounts* observed,bool sharedBlend) {
    std::vector<Pixel> result;
    VectorCompositeInto<Word>(bytes,rows,before,observed,sharedBlend,result);
    return result;
}

template<class Word=uint32_t> inline std::vector<Pixel> VectorComposite(const void* bytes,const std::vector<Row>& rows,
                                          const std::vector<Pixel>& before,GroupCounts* observed=nullptr) {
    return VectorComposite<Word>(bytes,rows,before,observed,false);
}
}
