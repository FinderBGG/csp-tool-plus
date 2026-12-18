#pragma once
#include <windows.h>
#include <cstdint>
#include <cstring>
#include <vector>

namespace BrushLabTip {
using Copy=bool(*)(void*,const void*,size_t);
struct ReaderApi {
    void* (*construct)(void*,void*)=nullptr;
    int (*begin)(void*,int)=nullptr;
    int (*seek)(void*,int,int)=nullptr;
    void (*destroy)(void*)=nullptr;
};
template<class T>T Value(const uint8_t* bytes,size_t off)noexcept{T value{};std::memcpy(&value,bytes+off,sizeof value);return value;}
// Must run inside the original cursor owner callback. A read lock spans the
// copy, is released before return, and no borrowed pointer escapes this helper.
// Supports single-tile, multi-tile (up to 1024x1024), and sparse empty tiles.
inline bool LockedAlpha(const ReaderApi& api,void* image,unsigned width,unsigned height,
                        Copy copy,uint8_t* owned) {
    if(!image||!owned||!copy||!api.construct||!api.begin||!api.seek||!api.destroy||
       !width||!height||width>1024||height>1024)return false;
    std::memset(owned,0,size_t(width)*height);
    alignas(16) uint8_t reader[0x140]{};bool constructed=false,ok=false;
    __try {
        api.construct(reader,image);constructed=true;
        if(api.begin(reader,0)==1){
            const auto* cache=reader+0x38;
            ok=true;
            unsigned ty=0,tiles=0;
            while(ty<height&&ok){
                unsigned rowBottom=height,tx=0;
                while(tx<width&&ok){
                    if(++tiles>64){ok=false;break;}
                    const int sought=api.seek(reader,static_cast<int>(tx),static_cast<int>(ty));
                    const auto* data=Value<const uint8_t*>(cache,0x18);
                    const int left=Value<int>(cache,0x38),top=Value<int>(cache,0x3c);
                    const int right=Value<int>(cache,0x40),bottom=Value<int>(cache,0x44);
                    const int step=Value<int>(cache,0x64),pitch=Value<int>(cache,0x68);
                    if(left<0||top<0||left>static_cast<int>(tx)||top>static_cast<int>(ty)||
                       right<=static_cast<int>(tx)||bottom<=static_cast<int>(ty)||
                       right>static_cast<int>(width)||bottom>static_cast<int>(height)){
                        ok=false;break;
                    }
                    const unsigned spanEndX=static_cast<unsigned>(right);
                    const unsigned spanEndY=static_cast<unsigned>(bottom);
                    if(tx==0)rowBottom=spanEndY;
                    else if(spanEndY<rowBottom)rowBottom=spanEndY;
                    if(sought==1){
                        if(!data||step!=1||pitch<right-left||pitch>4096){ok=false;break;}
                        const unsigned copyW=spanEndX-tx;
                        const unsigned srcOffX=tx-static_cast<unsigned>(left);
                        for(unsigned y=ty;y<rowBottom;++y){
                            const unsigned srcOffY=y-static_cast<unsigned>(top);
                            if(!copy(owned+size_t(y)*width+tx,
                                     data+size_t(srcOffY)*static_cast<size_t>(pitch)+srcOffX,copyW)){
                                ok=false;break;
                            }
                        }
                    }else if(sought==0&&!data){
                        // Sparse unallocated empty tile in CSP (0x341cbf3 -> returns 0 with valid bounds):
                        // owned buffer is already zero-initialized.
                    }else{
                        ok=false;break;
                    }
                    tx=spanEndX;
                }
                if(!ok||rowBottom<=ty){ok=false;break;}
                ty=rowBottom;
            }
        }
    } __finally {if(constructed)api.destroy(reader);}
    return ok;
}
inline bool SafeLockedAlpha(const ReaderApi& api,void* image,unsigned width,unsigned height,Copy copy,uint8_t* owned)noexcept{
    __try{return LockedAlpha(api,image,width,height,copy,owned);}
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
// Phase 18: Streaming downsampled alpha reader for large outlines (up to 4096x4096) and
// arbitrary source brush tip bitmaps (1-byte alpha/gray, 2-byte GA, or 4-byte BGRA/RGBA).
// Max-pools directly into a compact <=maxDstDim grid so zero multi-MB scratch allocation occurs.
inline bool LockedAlphaDownsampled(const ReaderApi& api,void* image,unsigned srcW,unsigned srcH,
                                   unsigned dstW,unsigned dstH,Copy copy,uint8_t* owned) {
    if(!image||!owned||!copy||!api.construct||!api.begin||!api.seek||!api.destroy||
       !srcW||!srcH||srcW>4096||srcH>4096||!dstW||!dstH||dstW>512||dstH>512)return false;
    std::memset(owned,0,size_t(dstW)*dstH);
    alignas(16) uint8_t reader[0x140]{};bool constructed=false,ok=false;
    uint8_t rowBuf[4096 * 4]{};
    __try {
        api.construct(reader,image);constructed=true;
        if(api.begin(reader,0)==1){
            const auto* cache=reader+0x38;
            ok=true;
            unsigned ty=0,tiles=0;
            while(ty<srcH&&ok){
                unsigned rowBottom=srcH,tx=0;
                while(tx<srcW&&ok){
                    if(++tiles>512){ok=false;break;}
                    const int sought=api.seek(reader,static_cast<int>(tx),static_cast<int>(ty));
                    const auto* data=Value<const uint8_t*>(cache,0x18);
                    const int left=Value<int>(cache,0x38),top=Value<int>(cache,0x3c);
                    const int right=Value<int>(cache,0x40),bottom=Value<int>(cache,0x44);
                    const int step=Value<int>(cache,0x64),pitch=Value<int>(cache,0x68);
                    if(left<0||top<0||left>static_cast<int>(tx)||top>static_cast<int>(ty)||
                       right<=static_cast<int>(tx)||bottom<=static_cast<int>(ty)||
                       right>static_cast<int>(srcW)||bottom>static_cast<int>(srcH)){
                        ok=false;break;
                    }
                    const unsigned spanEndX=static_cast<unsigned>(right);
                    const unsigned spanEndY=static_cast<unsigned>(bottom);
                    if(tx==0)rowBottom=spanEndY;
                    else if(spanEndY<rowBottom)rowBottom=spanEndY;
                    if(sought==1){
                        const bool validStep=(step==1||step==2||step==4);
                        if(!data||!validStep||pitch<(right-left)*step||pitch>16384){ok=false;break;}
                        const unsigned copyW=spanEndX-tx;
                        const unsigned srcOffX=tx-static_cast<unsigned>(left);
                        const size_t rowBytes=size_t(copyW)*size_t(step);
                        if(rowBytes>sizeof(rowBuf)){ok=false;break;}
                        for(unsigned y=ty;y<rowBottom;++y){
                            const unsigned srcOffY=y-static_cast<unsigned>(top);
                            const uint8_t* srcRow=data+size_t(srcOffY)*static_cast<size_t>(pitch)+size_t(srcOffX)*size_t(step);
                            if(!copy(rowBuf,srcRow,rowBytes)){ok=false;break;}
                            const unsigned dy=static_cast<unsigned>((uint64_t(y)*dstH)/srcH);
                            uint8_t* dstRow=owned+size_t(dy)*dstW;
                            if(step==1){
                                for(unsigned x=0;x<copyW;++x){
                                    const uint8_t v=rowBuf[x];
                                    if(v){
                                        const unsigned dx=static_cast<unsigned>((uint64_t(tx+x)*dstW)/srcW);
                                        if(v>dstRow[dx])dstRow[dx]=v;
                                    }
                                }
                            }else if(step==2){
                                for(unsigned x=0;x<copyW;++x){
                                    const uint8_t v=rowBuf[size_t(x)*2u+1u];
                                    if(v){
                                        const unsigned dx=static_cast<unsigned>((uint64_t(tx+x)*dstW)/srcW);
                                        if(v>dstRow[dx])dstRow[dx]=v;
                                    }
                                }
                            }else{
                                for(unsigned x=0;x<copyW;++x){
                                    const uint8_t v=rowBuf[size_t(x)*4u+3u];
                                    if(v){
                                        const unsigned dx=static_cast<unsigned>((uint64_t(tx+x)*dstW)/srcW);
                                        if(v>dstRow[dx])dstRow[dx]=v;
                                    }
                                }
                            }
                        }
                    }else if(sought==0&&!data){
                        // Sparse unallocated empty tile.
                    }else{
                        ok=false;break;
                    }
                    tx=spanEndX;
                }
                if(!ok||rowBottom<=ty){ok=false;break;}
                ty=rowBottom;
            }
        }
    } __finally {if(constructed)api.destroy(reader);}
    return ok;
}
inline bool SafeLockedAlphaDownsampled(const ReaderApi& api,void* image,unsigned srcW,unsigned srcH,
                                       unsigned dstW,unsigned dstH,Copy copy,uint8_t* owned)noexcept{
    __try{return LockedAlphaDownsampled(api,image,srcW,srcH,dstW,dstH,copy,owned);}
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
}
