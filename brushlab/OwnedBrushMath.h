#pragma once
// R88 private owned-data prototype. Math retained from exact R67 owned fallback.
// No CSP context, reader, target pointer, D3D context or native calls.
#include "BrushRowKernel.h"
#include <vector>
#include <algorithm>
#include "OwnedBridgeAbi.h"
namespace BrushLabOwned {
// Shared POD definitions only: owned commands still COPY all host input.
// The identical /MD release vector type also permits owner-side output swap.
using Pixel=BrushGpuCompute::Pixel;
using Row=BrushGpuCompute::Row;
static_assert(sizeof(Row)==144);
struct KernelInput {
    const std::vector<uint32_t>& tip;
    const std::vector<uint32_t>& paper;
};
inline uint32_t Mix(uint32_t a,uint32_t b,uint32_t w){
    uint32_t out=0;for(unsigned shift:{0u,8u,16u})out|=(((((a>>shift)&255)*(32768-w)+((b>>shift)&255)*w+16384)>>15)&255)<<shift;
    return out;
}
inline uint32_t Advance(int32_t origin,int32_t step,uint32_t count){return uint32_t(origin)+uint32_t(step)*count;}
// Whole-batch CPU fallback uses only already-owned immutable input. No
// allocation, native callback, cached pointer or partially published GPU data.
inline Pixel ComputePixel(const KernelInput& job,const Row& r,size_t x,Pixel before) noexcept {
    uint32_t sum=0,gray=0,count=0;
    for(unsigned s=0;s<4;++s){unsigned p=s<2?0:2;
        int xx=BrushRow::Signed(Advance(r.origin[p],r.step[p],uint32_t(2*x+(s&1))))>>15;
        int yy=BrushRow::Signed(Advance(r.origin[p+1],r.step[p+1],uint32_t(2*x+(s&1))))>>15;
        if(r.flags[0])xx=(std::max)(0,(std::min)(int(r.geometry[2])-1,xx));
        if(r.flags[1])yy=(std::max)(0,(std::min)(int(r.geometry[3])-1,yy));
        if(xx>=0&&yy>=0&&uint32_t(xx)<r.geometry[2]&&uint32_t(yy)<r.geometry[3]){
            auto value=job.tip[size_t(yy)*r.geometry[2]+xx],a=value&255;
            if(a){sum+=a;gray+=(value>>8)&255;++count;}
        }
    }
    uint32_t coverage=(sum*r.ink[0])/1020;if(!coverage)return before;
    gray=count?gray/count:0;uint32_t color=Mix(r.colors[0],r.colors[1],(gray*257+1)>>1);
    if(r.ink[3]){
        const int32_t px=BrushRow::Signed(uint32_t(r.location[0])+uint32_t(x)+uint32_t(r.paper[2]));
        const int32_t py=BrushRow::Signed(uint32_t(r.location[1])+uint32_t(r.paper[3]));
        const uint64_t du=uint64_t(r.affine[0])|(uint64_t(r.affine[1])<<32),dv=uint64_t(r.affine[2])|(uint64_t(r.affine[3])<<32);
        const uint64_t u=du*uint64_t(int64_t(px))-dv*uint64_t(int64_t(py));
        const uint64_t v=dv*uint64_t(int64_t(px))+du*uint64_t(int64_t(py));
        int xx=BrushRow::Signed(uint32_t(u>>32))%r.paper[0],yy=BrushRow::Signed(uint32_t(v>>32))%r.paper[1];
        if(xx<0)xx+=r.paper[0];if(yy<0)yy+=r.paper[1];
        uint32_t pg=job.paper[size_t(yy)*r.paper[0]+xx];if(r.colors[3])pg=255-pg;
        uint32_t density=uint32_t(BrushRow::Signed((((pg*257)+1)>>1)*r.colors[2])>>10);
        int32_t c=BrushRow::Signed(uint32_t(BrushRow::Signed(coverage*(r.colors[2]+1024))>>10)-density);
        coverage=uint32_t((std::max)(0,(std::min)(32768,c)));
    }
    uint32_t prior=before.alpha,scaled=(std::min)(r.ink[1]*coverage,0x40000000u),alpha=scaled>>15;
    if(!alpha)return before;
    if(r.ink[2]){if(alpha<=prior)return before;prior=alpha;}
    else if(!prior||alpha==32768)prior=alpha;
    else {if(prior<r.ink[1])prior+=((r.ink[1]-prior)*coverage)>>15;if(prior!=alpha)color=Mix(before.rgb,color,scaled/prior);}
    return {prior,(before.rgb&0xff000000u)|(color&0xffffffu)};
}
}
