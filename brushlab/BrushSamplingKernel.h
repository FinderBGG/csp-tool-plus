#pragma once
#include <atomic>
#include <cstdint>
#include <cstring>
#include <limits>

// Exact CSP 5.1.5 grayscale brush-tip four-sample path (native RVA 0x26f6860).
// This only fuses already-resident tile reads. It does not create a cache,
// change sampling coordinates/weights, skip dabs, or choose a quality level.
namespace BrushSampling {
inline std::atomic<bool> gUdm405ContextLayout{false};
inline void SetUdm405ContextLayout(bool enabled) noexcept {
    gUdm405ContextLayout.store(enabled, std::memory_order_relaxed);
}
// UDM PRO 4.0.5 BrushContext matches CSP 5.x for offsets < 0x178, then shifts
// by -0x18 for 0x190..0x1ec, -0x1c for 0x1f0..0x237, and -0x18 for >= 0x238 (8-byte aligned flatPtr at 0x220).
inline size_t CtxOff(size_t offset) noexcept {
    if (!gUdm405ContextLayout.load(std::memory_order_relaxed) || offset < 0x178u) return offset;
    if (offset >= 0x1f0u && offset < 0x238u) return offset - 0x1cu;
    return offset - 0x18u;
}
template<class T> inline T Load(const void* object, size_t offset) noexcept {
    T value;
    std::memcpy(&value, static_cast<const uint8_t*>(object)+offset, sizeof(value));
    return value;
}
template<class T> inline void Store(void* object, size_t offset, T value) noexcept {
    std::memcpy(static_cast<uint8_t*>(object)+offset, &value, sizeof(value));
}
template<class T> inline T CtxLoad(const void* context, size_t csp5xOffset) noexcept {
    return Load<T>(context, CtxOff(csp5xOffset));
}
template<class T> inline void CtxStore(void* context, size_t csp5xOffset, T value) noexcept {
    Store<T>(context, CtxOff(csp5xOffset), value);
}
inline int32_t Add32(int32_t a, int32_t b) noexcept {
    const uint32_t bits=static_cast<uint32_t>(a)+static_cast<uint32_t>(b);
    int32_t value;std::memcpy(&value,&bits,sizeof(value));return value;
}
inline int32_t ClampSample(int32_t value, int32_t extent, bool clamp) noexcept {
    value >>= 15; // MSVC/x64 arithmetic shift, as in the native kernel.
    if(clamp) {
        if(value<0)return 0;
        if(value>=extent)return extent-1;
    }
    return value;
}

// False means no memory was modified: the caller must execute the original
// native routine, including its tile acquisition/release and exceptional cases.
inline bool TrySample(void* context,uint32_t* coverage,uint32_t* gray) noexcept {
    if(!context||!coverage||!gray)return false;
    auto* reader=Load<uint8_t*>(context,0xb8);
    if(!reader)return false;
    auto* cache=reader+0x38;
    auto* data=Load<uint8_t*>(cache,0x18);
    if(!data)return false;

    const int32_t left=Load<int32_t>(cache,0x38),top=Load<int32_t>(cache,0x3c);
    const int32_t right=Load<int32_t>(cache,0x40),bottom=Load<int32_t>(cache,0x44);
    const int64_t width=int64_t(right)-left,height=int64_t(bottom)-top;
    // Conservative resident-tile subset. All other layouts retain native code.
    if(width<=0||height<=0||width>4096||height>4096)return false;
    const int32_t aPixel=Load<int32_t>(cache,0x64),aRow=Load<int32_t>(cache,0x68);
    const int32_t gPixel=Load<int32_t>(cache,0x5c),gRow=Load<int32_t>(cache,0x60);
    const int32_t gPlane=Load<int32_t>(cache,0x58);
    if(aPixel<=0||gPixel<=0||aPixel>16||gPixel>16||
       aRow<width*aPixel||gRow<width*gPixel||aRow>65536||gRow>65536||
       gPlane<0||gPlane>64*1024*1024)return false;

    const bool clampX=CtxLoad<int32_t>(context,0x230)!=0,clampY=CtxLoad<int32_t>(context,0x234)!=0;
    const int32_t imageWidth=CtxLoad<int32_t>(context,0x1fc),imageHeight=CtxLoad<int32_t>(context,0x200);
    if((clampX&&imageWidth<=0)||(clampY&&imageHeight<=0))return false;
    const int32_t x0=CtxLoad<int32_t>(context,0x20c),y0=CtxLoad<int32_t>(context,0x210);
    const int32_t dx0=CtxLoad<int32_t>(context,0x214),dy0=CtxLoad<int32_t>(context,0x218);
    const int32_t x1=CtxLoad<int32_t>(context,0x21c),y1=CtxLoad<int32_t>(context,0x220);
    const int32_t dx1=CtxLoad<int32_t>(context,0x224),dy1=CtxLoad<int32_t>(context,0x228);
    const int32_t fx[4]={x0,Add32(x0,dx0),x1,Add32(x1,dx1)};
    const int32_t fy[4]={y0,Add32(y0,dy0),y1,Add32(y1,dy1)};
    int32_t x[4],y[4];
    for(unsigned i=0;i<4;++i) {
        x[i]=ClampSample(fx[i],imageWidth,clampX);
        y[i]=ClampSample(fy[i],imageHeight,clampY);
        if(x[i]<left||x[i]>=right||y[i]<top||y[i]>=bottom)return false;
    }

    uint32_t alphaSum=0,graySum=0,opaqueCount=0;
    uint8_t* alphaPointer=nullptr;uint8_t* grayPointer=nullptr;
    for(unsigned i=0;i<4;++i) {
        const int64_t row=int64_t(y[i])-top,column=int64_t(x[i])-left;
        alphaPointer=data+row*aRow+column*aPixel;
        grayPointer=data+gPlane+row*gRow+column*gPixel;
        const auto alpha=*alphaPointer;
        if(alpha) {alphaSum+=alpha;graySum+=*grayPointer;++opaqueCount;}
    }
    // Match all observable native cursor/cache and stepping state, including
    // the final (fourth) clamped location and both output-plane pointers.
    Store<int32_t>(cache,0x8,x[3]);Store<int32_t>(cache,0xc,y[3]);
    Store<uint8_t*>(cache,0x20,alphaPointer);Store<uint8_t*>(cache,0x28,grayPointer);
    CtxStore<int32_t>(context,0x20c,Add32(Add32(x0,dx0),dx0));
    CtxStore<int32_t>(context,0x210,Add32(Add32(y0,dy0),dy0));
    CtxStore<int32_t>(context,0x21c,Add32(Add32(x1,dx1),dx1));
    CtxStore<int32_t>(context,0x220,Add32(Add32(y1,dy1),dy1));
    if(opaqueCount) {
        // Preserve the native 32-bit multiply and integer truncation exactly.
        const uint32_t product=alphaSum*(*coverage);
        const uint32_t value=graySum/opaqueCount;
        *coverage=product/1020u;
        *gray=value;
    } else {*coverage=0;*gray=0;}
    return true;
}
}
