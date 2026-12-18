#pragma once
#include "BrushSamplingKernel.h"
#include <algorithm>
#include <vector>

// All host reads finish on the calling native thread. The returned vector owns
// every byte; no cache/tile/reader/host pointer is exposed to a GPU worker.
namespace BrushOwnedSource {
using BrushLabR67Sampling::Load;
using Copy=bool(*)(void*,const void*,size_t);
struct Api {
    void* (*construct)(void*,void*)=nullptr;
    int (*begin)(void*,int)=nullptr;
    int (*seek)(void*,int,int)=nullptr;
    void (*destroy)(void*)=nullptr;
};
constexpr size_t maxPixels=16*1024*1024;
inline bool Snapshot(const Api& api,void* image,int width,int height,
                     std::vector<uint32_t>& result,Copy copy,const char** stage=nullptr) {
    const auto at=[&](const char* value){if(stage)*stage=value;};
    at("snapshot_arguments");
    if(!image||!copy||!api.construct||!api.begin||!api.seek||!api.destroy||
       width<=0||height<=0||width>8192||height>8192||uint64_t(width)*height>maxPixels)return false;
    struct Reader {
        alignas(16) uint8_t bytes[0x140]{};const Api& api;bool constructed=false;
        explicit Reader(const Api& a):api(a){}
        ~Reader(){if(constructed)api.destroy(bytes);}
    } reader(api);
    at("snapshot_construct");api.construct(reader.bytes,image);reader.constructed=true;
    at("snapshot_begin");
    if(api.begin(reader.bytes,0)!=1)return false;
    at("snapshot_allocation");
    std::vector<uint32_t> owned(size_t(width)*height,0);
    auto* cache=reader.bytes+0x38;
    // Copy each tile while its read lock is held. A seek can free/reuse its
    // backing storage. No pointer from one iteration survives the next seek.
    for(int y=0;y<height;){
        int bandBottom=height;
        for(int x=0;x<width;){
            at("snapshot_seek");const int found=api.seek(reader.bytes,x,y);
            const int l=Load<int>(cache,0x38),t=Load<int>(cache,0x3c);
            const int r=Load<int>(cache,0x40),b=Load<int>(cache,0x44);
            const int64_t tw=int64_t(r)-l,th=int64_t(b)-t;
            at("snapshot_tile_bounds");
            if(l<0||t<0||l>x||t>y||r<=x||b<=y||r>width||b>height||tw>4096||th>4096)return false;
            bandBottom=(std::min)(bandBottom,b);
            const auto* data=Load<const uint8_t*>(cache,0x18);
            // A native missing tile has a valid rectangle and all three null
            // pointers. It contributes zero alpha, as in native 0x26f6860.
            if(!data){
                at("snapshot_missing_tile");
                if(found!=0||Load<void*>(cache,0x20)||Load<void*>(cache,0x28))return false;
                x=r;continue;
            }
            at("snapshot_tile_result");if(found!=1)return false;
            const int ap=Load<int>(cache,0x64),ar=Load<int>(cache,0x68);
            const int gp=Load<int>(cache,0x5c),gr=Load<int>(cache,0x60),plane=Load<int>(cache,0x58);
            at("snapshot_tile_layout");
            if(ap<=0||gp<=0||ap>16||gp>16||ar<tw*ap||gr<tw*gp||
               ar>65536||gr>65536||plane<0||plane>64*1024*1024)return false;
            at("snapshot_row_allocation");std::vector<uint8_t> alpha(size_t(r-x-1)*ap+1),gray(size_t(r-x-1)*gp+1);
            // Irregular tile heights may cause a later band to recopy some
            // pixels. That is harmless; no source or original reader is changed.
            for(int yy=y;yy<b;++yy){
                const size_t ao=size_t(yy-t)*ar+size_t(x-l)*ap;
                const size_t go=size_t(plane)+size_t(yy-t)*gr+size_t(x-l)*gp;
                at("snapshot_row_copy");
                if(!copy(alpha.data(),data+ao,alpha.size())||!copy(gray.data(),data+go,gray.size()))return false;
                for(int xx=x;xx<r;++xx)owned[size_t(yy)*width+xx]=uint32_t(alpha[size_t(xx-x)*ap])|(uint32_t(gray[size_t(xx-x)*gp])<<8);
            }
            x=r;
        }
        at("snapshot_progress");if(bandBottom<=y)return false;
        y=bandBottom;
    }
    result.swap(owned);at("snapshot_complete");return true;
}
}
