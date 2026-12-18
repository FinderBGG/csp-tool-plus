#pragma once
#include "BrushSamplingKernel.h"
#include <emmintrin.h>

// CSP 5.1.5 native row 0x26f3fa0, color 0x26ef540, texture 0x271d480,
// blend 0x26f5b00. Exact integer arithmetic; no resampling or quality changes.
namespace BrushRow {
using BrushSampling::Load;
using BrushSampling::Store;
using BrushSampling::CtxLoad;
using BrushSampling::CtxStore;
using Sample=void(*)(void*,uint32_t*,uint32_t*);
enum class Refusal : unsigned { None, Arguments, Format, Prior, Mask, SpecialColor, Texture, Output, Count };
struct Stats {uint32_t resident=0,nativeSample=0,batched=0;};
inline int32_t Signed(uint32_t bits) noexcept {
    int32_t result;std::memcpy(&result,&bits,sizeof(result));return result;
}
// Exact positive remainder for an int32 coordinate and a positive divisor.
// The reciprocal may overestimate the unsigned quotient by one; correct it.
struct Modulo {
    uint32_t divisor=1;uint64_t reciprocal=uint64_t(1)<<32;
    void Init(uint32_t n) noexcept {divisor=n;reciprocal=((uint64_t(1)<<32)+n-1)/n;}
    uint32_t Apply(int32_t value) const noexcept {
        const uint32_t magnitude=value<0?0u-static_cast<uint32_t>(value):static_cast<uint32_t>(value);
        uint64_t product=((uint64_t(magnitude)*reciprocal)>>32)*divisor;
        if(product>magnitude)product-=divisor;
        const uint32_t remainder=magnitude-static_cast<uint32_t>(product);
        return value<0&&remainder?divisor-remainder:remainder;
    }
};
struct Texture {
    struct DensityCache {
        uint32_t strength = 0xFFFFFFFFu;
        uint8_t invert = 2u;
        uint32_t lut[256]{};
        const uint32_t* Get(uint32_t s, bool inv) noexcept {
            const uint8_t invB = inv ? 1u : 0u;
            if (strength != s || invert != invB) {
                strength = s;
                invert = invB;
                for (uint32_t raw = 0; raw < 256u; ++raw) {
                    const uint32_t gray = inv ? (255u - raw) : raw;
                    lut[raw] = static_cast<uint32_t>(Signed((((gray * 257u) + 1u) >> 1) * s) >> 10);
                }
            }
            return lut;
        }
    };
    const uint8_t* pixels=nullptr;
    const uint8_t* fixedRowPixels=nullptr;
    const uint32_t* densityLut=nullptr;
    uint64_t u=0,v=0,du=0,dv=0;
    Modulo width,height;
    uint32_t stride=0,strength=0,scaleFactor=1024u,fixedRowOffset=0,unitX=0;
    bool invert=false,unitStep=false;
    bool Init(const void* t,int32_t x,int32_t end,int32_t y) noexcept {
        if(!t||Load<int32_t>(t,0x7c)||Load<int32_t>(t,0x28)||
           Load<int32_t>(t,0x48)!=4||Load<int32_t>(t,0x80)||Load<int32_t>(t,0x88))return false;
        const int32_t w=Load<int32_t>(t,0x70),h=Load<int32_t>(t,0x74),pitch=Load<int32_t>(t,0x78);
        pixels=Load<const uint8_t*>(t,0x40);
        if(!pixels||w<=0||h<=0||w>65536||h>65536||pitch<w||pitch>65536||
           int64_t(pitch)*h>0x7fffffff)return false;
        const int64_t first=int64_t(x)+Load<int32_t>(t,0x68);
        const int64_t last=int64_t(end)+Load<int32_t>(t,0x68);
        // Native x+offset wraps in 32 bits. The affine increment is exact only
        // when that signed wrap cannot occur inside this row.
        if(first<INT32_MIN||last>INT32_MAX)return false;
        const int32_t yy=BrushSampling::Add32(y,Load<int32_t>(t,0x6c));
        du=Load<uint64_t>(t,0x60);dv=Load<uint64_t>(t,0x58);
        u=du*static_cast<uint64_t>(first)-dv*static_cast<uint64_t>(int64_t(yy));
        v=dv*static_cast<uint64_t>(first)+du*static_cast<uint64_t>(int64_t(yy));
        width.Init(static_cast<uint32_t>(w));height.Init(static_cast<uint32_t>(h));
        stride=static_cast<uint32_t>(pitch);strength=Load<uint32_t>(t,0x4c);
        scaleFactor=strength+1024u;
        invert=Load<int32_t>(t,0x54)==0;
        static thread_local DensityCache tlDensityCache;
        densityLut=tlDensityCache.Get(strength,invert);
        if(!dv){
            fixedRowOffset=height.Apply(Signed(static_cast<uint32_t>(v>>32)))*stride;
            fixedRowPixels=pixels+fixedRowOffset;
            unitStep=(du==(uint64_t(1)<<32));
            if(unitStep)unitX=width.Apply(Signed(static_cast<uint32_t>(u>>32)));
        }else{
            fixedRowOffset=0;
            fixedRowPixels=nullptr;
            unitStep=false;
            unitX=0;
        }
        return true;
    }
    __forceinline uint32_t Apply(uint32_t coverage) const noexcept {
        const uint8_t raw = unitStep
            ? fixedRowPixels[unitX]
            : (fixedRowPixels ? fixedRowPixels[width.Apply(Signed(static_cast<uint32_t>(u>>32)))]
                              : pixels[height.Apply(Signed(static_cast<uint32_t>(v>>32)))*stride +
                                       width.Apply(Signed(static_cast<uint32_t>(u>>32)))]);
        const int32_t output=Signed(static_cast<uint32_t>(Signed(coverage*scaleFactor)>>10)-densityLut[raw]);
        return output<0?0u:output>32768?32768u:static_cast<uint32_t>(output);
    }
    __forceinline uint32_t ApplyAt(uint32_t coverage,uint32_t offset) const noexcept {
        const int32_t output=Signed(static_cast<uint32_t>(Signed(coverage*scaleFactor)>>10)-densityLut[pixels[offset]]);
        return output<0?0u:output>32768?32768u:static_cast<uint32_t>(output);
    }
    __forceinline void Next() noexcept {
        if(unitStep){if(++unitX==width.divisor)unitX=0;}
        else{u+=du;v+=dv;}
    }
};
inline uint32_t PackColor(uint32_t red,uint32_t green,uint32_t blue) noexcept {
    return (red<<16)|(green<<8)|blue;
}
struct ColorPair {
    __m128i colors;
    uint32_t first,second;
    ColorPair(uint32_t a,uint32_t b) noexcept :first(a),second(b){
        const auto zero=_mm_setzero_si128();
        colors=_mm_unpacklo_epi16(_mm_unpacklo_epi8(_mm_cvtsi32_si128(Signed(a)),zero),
                                 _mm_unpacklo_epi8(_mm_cvtsi32_si128(Signed(b)),zero));
    }
    uint32_t Apply(uint32_t weight) const noexcept {
        // Weight is 0..32768. Handle both endpoints before PMADDWD so its
        // two signed 16-bit weights are always 1..32767. All channel sums
        // remain nonnegative and below 2^24; packing never changes a value.
        if(!weight)return first;if(weight==32768)return second;
        const auto weights=_mm_set1_epi32(Signed((weight<<16)|(32768u-weight)));
        const auto sum=_mm_add_epi32(_mm_madd_epi16(colors,weights),_mm_set1_epi32(16384));
        const auto value=_mm_srli_epi32(sum,15);
        const auto words=_mm_packs_epi32(value,_mm_setzero_si128());
        return static_cast<uint32_t>(_mm_cvtsi128_si32(_mm_packus_epi16(words,_mm_setzero_si128())));
    }
};
inline void BlendPacked(uint16_t* alpha,uint8_t* rgb,uint32_t coverage,
                        uint32_t target,bool maximum,uint32_t color) noexcept {
    uint32_t prior=Load<uint16_t>(alpha,0);
    const uint32_t product=target*coverage;
    const uint32_t scaled=product<0x40000000u?product:0x40000000u;
    const uint32_t a=scaled>>15;
    if(!a)return;
    if(maximum){if(a<=prior)return;Store<uint16_t>(alpha,0,static_cast<uint16_t>(a));}
    else if(!prior||a==32768u)Store<uint16_t>(alpha,0,static_cast<uint16_t>(a));
    else {
        if(prior<target)prior+=((target-prior)*coverage)>>15;
        Store<uint16_t>(alpha,0,static_cast<uint16_t>(prior));
        if(prior!=a){
            const uint32_t weight=scaled/prior;
            color=ColorPair(Load<uint32_t>(rgb,0),color).Apply(weight);
        }
    }
    rgb[2]=static_cast<uint8_t>(color>>16);rgb[1]=static_cast<uint8_t>(color>>8);rgb[0]=static_cast<uint8_t>(color);
}
inline void BlendPositivePaper(uint16_t* alpha,uint8_t* rgb,uint32_t coverage,
                        uint32_t color) noexcept {
    uint32_t prior=Load<uint16_t>(alpha,0);
    // Both callers have just applied a clamped paper sample and rejected zero.
    // For target 32768, coverage in 1..32768 gives a == coverage exactly.
    const uint32_t a=coverage;
    if(!prior||a==32768u)Store<uint16_t>(alpha,0,static_cast<uint16_t>(a));
    else {
        if(prior<32768u)prior+=((32768u-prior)*coverage)>>15;
        Store<uint16_t>(alpha,0,static_cast<uint16_t>(prior));
        if(prior!=a){
            const uint32_t weight=(coverage<<15)/prior;
            color=ColorPair(Load<uint32_t>(rgb,0),color).Apply(weight);
        }
    }
    rgb[2]=static_cast<uint8_t>(color>>16);rgb[1]=static_cast<uint8_t>(color>>8);rgb[0]=static_cast<uint8_t>(color);
}
inline void Blend(uint16_t* alpha,uint8_t* rgb,uint32_t coverage,
                  uint32_t target,bool maximum,uint32_t red,uint32_t green,uint32_t blue) noexcept {
    BlendPacked(alpha,rgb,coverage,target,maximum,PackColor(red,green,blue));
}

// SSE2 is part of the Windows x64 baseline; no AVX or optional ISA is used.
// Four int32 lanes retain the native wrapping add and arithmetic shift.
// Keep immutable tile geometry and stepping registers local to this row. Before
// a native cache miss (and on return), publish the exact native cursor/state.
// A cache miss reloads everything; no source pixels persist between samples.
struct Sampler {
    __m128i rawX{},rawY{},stepX{},stepY{},lowX{},lowY{},highX{},highY{},limitX{},limitY{};
    __m128i batchDeltaX{},batchDeltaY{},batchStride{};
    void* context=nullptr;uint8_t* cache=nullptr;uint8_t* data=nullptr;
    uint8_t* lastAlpha=nullptr;uint8_t* lastGray=nullptr;
    int32_t left=0,top=0,right=0,bottom=0,aPixel=0,aRow=0,gPixel=0,gRow=0,gPlane=0;
    int32_t width=0,height=0,x0=0,y0=0,dx0=0,dy0=0,x1=0,y1=0,dx1=0,dy1=0;
    int32_t lastX=0,lastY=0;
    bool clampX=false,clampY=false,valid=false,pending=false,batchLayout=false;
    void Read(void* c,bool prepareBatch=false) noexcept {
        context=c;pending=false;valid=false;batchLayout=false;
        x0=CtxLoad<int32_t>(c,0x20c);y0=CtxLoad<int32_t>(c,0x210);
        dx0=CtxLoad<int32_t>(c,0x214);dy0=CtxLoad<int32_t>(c,0x218);
        x1=CtxLoad<int32_t>(c,0x21c);y1=CtxLoad<int32_t>(c,0x220);
        dx1=CtxLoad<int32_t>(c,0x224);dy1=CtxLoad<int32_t>(c,0x228);
        using BrushSampling::Add32;
        rawX=_mm_set_epi32(Add32(x1,dx1),x1,Add32(x0,dx0),x0);
        rawY=_mm_set_epi32(Add32(y1,dy1),y1,Add32(y0,dy0),y0);
        stepX=_mm_set_epi32(Add32(dx1,dx1),Add32(dx1,dx1),Add32(dx0,dx0),Add32(dx0,dx0));
        stepY=_mm_set_epi32(Add32(dy1,dy1),Add32(dy1,dy1),Add32(dy0,dy0),Add32(dy0,dy0));
        width=CtxLoad<int32_t>(c,0x1fc);height=CtxLoad<int32_t>(c,0x200);
        clampX=CtxLoad<int32_t>(c,0x230)!=0;clampY=CtxLoad<int32_t>(c,0x234)!=0;
        if((clampX&&width<=0)||(clampY&&height<=0))return;
        limitX=_mm_set1_epi32(Add32(width,-1));limitY=_mm_set1_epi32(Add32(height,-1));
        auto* reader=Load<uint8_t*>(c,0xb8);if(!reader)return;
        cache=reader+0x38;data=Load<uint8_t*>(cache,0x18);if(!data)return;
        left=Load<int32_t>(cache,0x38);top=Load<int32_t>(cache,0x3c);
        right=Load<int32_t>(cache,0x40);bottom=Load<int32_t>(cache,0x44);
        const int64_t w=int64_t(right)-left,h=int64_t(bottom)-top;
        if(w<=0||h<=0||w>4096||h>4096)return;
        lowX=_mm_set1_epi32(left);lowY=_mm_set1_epi32(top);
        highX=_mm_set1_epi32(right-1);highY=_mm_set1_epi32(bottom-1);
        aPixel=Load<int32_t>(cache,0x64);aRow=Load<int32_t>(cache,0x68);
        gPixel=Load<int32_t>(cache,0x5c);gRow=Load<int32_t>(cache,0x60);
        gPlane=Load<int32_t>(cache,0x58);
        if(aPixel<=0||gPixel<=0||aPixel>16||gPixel>16||aRow<w*aPixel||gRow<w*gPixel||
           aRow>65536||gRow>65536||gPlane<0||gPlane>64*1024*1024)return;
        valid=true;
        if(!prepareBatch)return;
        // A 16-pixel run can share validation when its fixed-point endpoints
        // cannot wrap and its samples stay inside one resident rectangle.
        // PMADDWD computes exact offsets: coordinates are 0..4095 and both
        // positive strides fit signed 16 bits. Other layouts use Next().
        const int32_t sx0=Add32(dx0,dx0),sx1=Add32(dx1,dx1);
        const int32_t sy0=Add32(dy0,dy0),sy1=Add32(dy1,dy1);
        const auto deltaFits=[](int32_t s){return int64_t(s)*15>=INT32_MIN&&int64_t(s)*15<=INT32_MAX;};
        if(aPixel==gPixel&&aRow==gRow&&aRow<=32767&&
           deltaFits(sx0)&&deltaFits(sx1)&&deltaFits(sy0)&&deltaFits(sy1)){
            batchDeltaX=_mm_set_epi32(sx1*15,sx1*15,sx0*15,sx0*15);
            batchDeltaY=_mm_set_epi32(sy1*15,sy1*15,sy0*15,sy0*15);
            batchStride=_mm_set1_epi32(Signed((uint32_t(aRow)<<16)|uint32_t(aPixel)));
            batchLayout=true;
        }
    }
    void Publish() noexcept {
        if(!pending)return;
        Store<int32_t>(cache,8,lastX);Store<int32_t>(cache,12,lastY);
        Store<uint8_t*>(cache,0x20,lastAlpha);Store<uint8_t*>(cache,0x28,lastGray);
        CtxStore<int32_t>(context,0x20c,_mm_cvtsi128_si32(rawX));CtxStore<int32_t>(context,0x210,_mm_cvtsi128_si32(rawY));
        CtxStore<int32_t>(context,0x21c,_mm_cvtsi128_si32(_mm_srli_si128(rawX,8)));
        CtxStore<int32_t>(context,0x220,_mm_cvtsi128_si32(_mm_srli_si128(rawY,8)));
        pending=false;
    }
    template<bool NeedGray=true> __forceinline bool Next(uint32_t& coverage,uint32_t& gray) noexcept {
        if(!valid)return false;
        auto vx=_mm_srai_epi32(rawX,15),vy=_mm_srai_epi32(rawY,15);
        const auto clamp=[](__m128i value,__m128i limit){
            value=_mm_andnot_si128(_mm_srai_epi32(value,31),value);
            const auto above=_mm_cmpgt_epi32(value,limit);
            return _mm_or_si128(_mm_and_si128(above,limit),_mm_andnot_si128(above,value));
        };
        if(clampX)vx=clamp(vx,limitX);if(clampY)vy=clamp(vy,limitY);
        const auto badX=_mm_or_si128(_mm_cmpgt_epi32(lowX,vx),_mm_cmpgt_epi32(vx,highX));
        const auto badY=_mm_or_si128(_mm_cmpgt_epi32(lowY,vy),_mm_cmpgt_epi32(vy,highY));
        if(_mm_movemask_epi8(_mm_or_si128(badX,badY)))return false;
        uint32_t sum=0,graySum=0,count=0;
        if(batchLayout){
            // The existing layout proof covers the signed 16-bit strides.
            const auto cx=_mm_sub_epi32(vx,lowX),cy=_mm_sub_epi32(vy,lowY);
            const auto xy=_mm_or_si128(cx,_mm_slli_epi32(cy,16));
            alignas(16) int32_t offsets[4];
            _mm_store_si128(reinterpret_cast<__m128i*>(offsets),_mm_madd_epi16(xy,batchStride));
            for(unsigned j=0;j<4;++j){
                const uint32_t a=data[offsets[j]];sum+=a;
                if constexpr(NeedGray){if(a){graySum+=data[gPlane+offsets[j]];++count;}}
            }
            lastAlpha=data+offsets[3];lastGray=data+gPlane+offsets[3];
            lastX=_mm_cvtsi128_si32(_mm_srli_si128(vx,12));
            lastY=_mm_cvtsi128_si32(_mm_srli_si128(vy,12));
        }else{
            alignas(16) int32_t x[4],y[4];
            _mm_store_si128(reinterpret_cast<__m128i*>(x),vx);_mm_store_si128(reinterpret_cast<__m128i*>(y),vy);
            for(unsigned i=0;i<4;++i){
                // The validated resident rectangle is at most 4096x4096, with
                // strides <=65536. These nonnegative offsets fit signed int32.
                const int32_t row=y[i]-top,column=x[i]-left;
                lastAlpha=data+row*aRow+column*aPixel;
                lastGray=data+gPlane+row*gRow+column*gPixel;
                const uint32_t a=*lastAlpha;
                sum+=a;
                if constexpr(NeedGray){if(a){graySum+=*lastGray;++count;}}
            }
            lastX=x[3];lastY=y[3];
        }
        pending=true;
        rawX=_mm_add_epi32(rawX,stepX);rawY=_mm_add_epi32(rawY,stepY);
        if constexpr(!NeedGray){coverage=(sum*coverage)/1020u;gray=0;}
        else if(count){
            coverage=(sum*coverage)/1020u;
            // At most four nonzero samples. Constant divisions avoid the
            // per-pixel variable integer divider, with identical truncation.
            gray=count==4?graySum>>2:count==3?graySum/3u:count==2?graySum>>1:graySum;
        }
        else {coverage=0;gray=0;}
        return true;
    }
    template<bool NeedGray=true,class Emit> bool Batch(uint32_t initial,Emit&& emit) noexcept {
        if(!valid||!batchLayout)return false;
        const auto endX=_mm_add_epi32(rawX,batchDeltaX),endY=_mm_add_epi32(rawY,batchDeltaY);
        const auto overflowX=_mm_and_si128(_mm_xor_si128(rawX,endX),_mm_xor_si128(batchDeltaX,endX));
        const auto overflowY=_mm_and_si128(_mm_xor_si128(rawY,endY),_mm_xor_si128(batchDeltaY,endY));
        if(_mm_movemask_ps(_mm_castsi128_ps(_mm_or_si128(overflowX,overflowY))))return false;
        const auto firstX=_mm_srai_epi32(rawX,15),firstY=_mm_srai_epi32(rawY,15);
        const auto lastXs=_mm_srai_epi32(endX,15),lastYs=_mm_srai_epi32(endY,15);
        const auto outside=[](__m128i v,__m128i lo,__m128i hi){
            return _mm_or_si128(_mm_cmpgt_epi32(lo,v),_mm_cmpgt_epi32(v,hi));
        };
        auto bad=_mm_or_si128(_mm_or_si128(outside(firstX,lowX,highX),outside(lastXs,lowX,highX)),
                            _mm_or_si128(outside(firstY,lowY,highY),outside(lastYs,lowY,highY)));
        // This path performs no clipping. Refuse when native clamping would
        // change either endpoint; monotonicity proves the intervening points.
        if(clampX)bad=_mm_or_si128(bad,_mm_or_si128(outside(firstX,_mm_setzero_si128(),limitX),outside(lastXs,_mm_setzero_si128(),limitX)));
        if(clampY)bad=_mm_or_si128(bad,_mm_or_si128(outside(firstY,_mm_setzero_si128(),limitY),outside(lastYs,_mm_setzero_si128(),limitY)));
        if(_mm_movemask_epi8(bad))return false;
        // The checked endpoints place every tile-relative texel in 0..4095.
        // Subtraction in the fixed-point domain gives the same coordinate,
        // also for a negative tile origin at the signed-coordinate boundary.
        auto x=_mm_sub_epi32(rawX,_mm_slli_epi32(lowX,15));
        auto y=_mm_sub_epi32(rawY,_mm_slli_epi32(lowY,15));
        int32_t finalOffset=0;
        x=_mm_slli_epi32(x,1);y=_mm_slli_epi32(y,1);
        const auto dx=_mm_slli_epi32(stepX,1),dy=_mm_slli_epi32(stepY,1);
        const auto upper=_mm_set1_epi32(-65536);
        for(unsigned i=0;i<16;++i){
            const auto xy=_mm_or_si128(_mm_srli_epi32(x,16),_mm_and_si128(y,upper));
            alignas(16) int32_t offsets[4];
            _mm_store_si128(reinterpret_cast<__m128i*>(offsets),_mm_madd_epi16(xy,batchStride));
            uint32_t sum=0,graySum=0,count=0;
            // This base is recomputed for each output pixel, never across emit.
            // The existing bounds give gPlane + offsets[j] < INT32_MAX.
            const uint8_t* grayData=nullptr;
            if constexpr(NeedGray)grayData=data+gPlane;
            for(unsigned j=0;j<4;++j){
                const uint32_t a=data[offsets[j]];
                sum+=a;
                if constexpr(NeedGray){if(a){graySum+=grayData[offsets[j]];++count;}}
            }
            const uint32_t coverage=(sum*initial)/1020u;
            const uint32_t gray=NeedGray && graySum?(count==4?graySum>>2:count==3?graySum/3u:count==2?graySum>>1:graySum):0;
            // No source pixel is retained across this call. The current output
            // is committed before reading the next pixel, even if buffers alias.
            emit(i,coverage,gray);
            finalOffset=offsets[3];x=_mm_add_epi32(x,dx);y=_mm_add_epi32(y,dy);
        }
        rawX=_mm_add_epi32(rawX,_mm_slli_epi32(stepX,4));
        rawY=_mm_add_epi32(rawY,_mm_slli_epi32(stepY,4));pending=true;
        lastX=_mm_cvtsi128_si32(_mm_srli_si128(lastXs,12));
        lastY=_mm_cvtsi128_si32(_mm_srli_si128(lastYs,12));
        lastAlpha=data+finalOffset;lastGray=data+gPlane+finalOffset;
        return true;
    }
};

// Equal color endpoints make the sampled grayscale irrelevant to ink color.
// Coverage still uses all four alpha samples. Reader pointers and stepping are
// published exactly as before, and every pixel is committed before the next
// sample. No source data is cached, including when input/output buffers alias.
template<bool ConstantColor> inline void Run(void* c,int64_t length,Sample native,Stats& stats,
    Texture& texture,bool textured,uint16_t* alpha,uint8_t* rgb,uint32_t initial,uint32_t target,
    bool maximum,const ColorPair& colorPair) {
    Sampler sampler;sampler.Read(c,length>=16);
    for(int64_t i=0;i<length;){
        if(length-i>=16&&sampler.Batch<!ConstantColor>(initial,[&](unsigned j,uint32_t coverage,uint32_t gray){
            if(coverage){
                const uint32_t color=ConstantColor?colorPair.first:colorPair.Apply((gray*257u+1u)>>1);
                if(textured)coverage=texture.Apply(coverage);
                BlendPacked(alpha+i+j,rgb+4*(i+j),coverage,target,maximum,color);
            }
            if(textured)texture.Next();
        })){
            stats.resident+=16;stats.batched+=16;i+=16;continue;
        }
        int64_t stop=length-i<16?length:i+16;
        for(;i<stop;++i){
            uint32_t coverage=initial,gray=0;
            if(sampler.Next<!ConstantColor>(coverage,gray))++stats.resident;
            else {
                sampler.Publish();
                native(c,&coverage,&gray);
                const int64_t remaining=length-i-1;
                sampler.Read(c,remaining>=16);
                ++stats.nativeSample;
                // Sample one more pixel individually. Repeated misses extend
                // this loop; the first resident sample allows a checked group.
                if(sampler.batchLayout && remaining>16)stop=i+2;
            }
            if(coverage){
                const uint32_t color=ConstantColor?colorPair.first:colorPair.Apply((gray*257u+1u)>>1);
                if(textured)coverage=texture.Apply(coverage);
                BlendPacked(alpha+i,rgb+4*i,coverage,target,maximum,color);
            }
            if(textured)texture.Next();
        }
    }
    sampler.Publish();
}

// A refusal occurs before modifying context, readers, source or output pixels.
// Once accepted, native tile acquisition is delegated per sample as needed.
inline Refusal Try(void* c,int32_t start,int32_t end,int32_t y,Sample native,Stats& stats) {
    const int64_t length=int64_t(end)-start+1;
    if(!c||!native||length<=0||length>4096)return Refusal::Arguments;
    const uint32_t flags=CtxLoad<uint32_t>(c,0x22c);
    if(!CtxLoad<int32_t>(c,0x1d0)||!(flags&0x10)||(flags&0x20)||Load<int32_t>(c,0x90)||
       CtxLoad<uint32_t>(c,0x1e4)>32768||CtxLoad<uint32_t>(c,0x1e0)>32768)return Refusal::Format;
    if(CtxLoad<int32_t>(c,0x2a0))return Refusal::Prior;
    if(Load<void*>(c,0x158))return Refusal::Mask;
    if(!CtxLoad<int32_t>(c,0x26c)&&CtxLoad<int32_t>(c,0x268)&&CtxLoad<int32_t>(c,0x1f4))return Refusal::SpecialColor;
    const uint32_t r0=CtxLoad<uint32_t>(c,0x24c),g0=CtxLoad<uint32_t>(c,0x250),b0=CtxLoad<uint32_t>(c,0x254);
    const uint32_t r1=CtxLoad<uint32_t>(c,0x25c),g1=CtxLoad<uint32_t>(c,0x260),b1=CtxLoad<uint32_t>(c,0x264);
    if((r0|g0|b0|r1|g1|b1)>255)return Refusal::Format;
    Texture texture;const bool textured=CtxLoad<int32_t>(c,0x1e8)!=0;
    if(textured&&!texture.Init(Load<void*>(c,0x38),start,end,y))return Refusal::Texture;
    const auto* aReader=Load<void*>(c,0x148);const auto* cReader=Load<void*>(c,0x150);
    if(!aReader||!cReader||!Load<void*>(c,0xb8))return Refusal::Output;
    auto* alpha=Load<uint16_t*>(aReader,0x58);auto* rgb=Load<uint8_t*>(cReader,0x60);
    if(!alpha||!rgb)return Refusal::Output;
    const uint32_t initial=CtxLoad<uint32_t>(c,0x1e4),target=CtxLoad<uint32_t>(c,0x1e0);
    const bool maximum=CtxLoad<int32_t>(c,0x1dc)!=0;
    const ColorPair colorPair(PackColor(r0,g0,b0),PackColor(r1,g1,b1));
    if(colorPair.first==colorPair.second)
        Run<true>(c,length,native,stats,texture,textured,alpha,rgb,initial,target,maximum,colorPair);
    else
        Run<false>(c,length,native,stats,texture,textured,alpha,rgb,initial,target,maximum,colorPair);
    return Refusal::None;
}
}
