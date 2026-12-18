#pragma once
#include "BrushSamplingKernel.h"
#include <atomic>
#include <cstddef>
#include <initializer_list>

// Read-only, capture-scoped metadata observation. No pixels or coordinates
// are persisted. These are necessary batching conditions, not permission to
// defer native writes or proof of source lifetime / logical non-aliasing.
namespace BrushRegionObservation {
using BrushSampling::Load;
using BrushSampling::CtxLoad;
enum Counter : unsigned {
    QuadRegions,AxisRegions,OutsideRows,Rows,Pixels,SupportedFormat,
    SourceResident,SourceStable,OutputPresent,AddressOverlap,Eligible,
    NoPaper,UnitPaper,AffinePaper,OtherPaper,SourceChanged,OutputChanged,
    Batches,BatchOne,Batch2To7,Batch8To31,Batch32Plus,BatchedPixels,
    MaxBatchRows,MaxBatchPixels,
    Width16,Width32,Width64,Width128,Width256,Width512,Width1024,Width4096,WidthOther,Count
};
inline constexpr const char* names[]={
    "quad_regions","axis_regions","rows_outside_region","rows","pixels","supported_format",
    "source_resident_before","source_unchanged_after","output_present","address_overlap","eligible_rows",
    "paper_none","paper_unit_axes","paper_affine","paper_other","source_changes_between_rows","output_changes_between_rows",
    "candidate_batches","batch_rows_1","batch_rows_2_7","batch_rows_8_31","batch_rows_32_plus","candidate_pixels",
    "maximum_batch_rows","maximum_batch_pixels",
    "width_le16","width_le32","width_le64","width_le128","width_le256","width_le512","width_le1024","width_le4096","width_other"
};
static_assert(sizeof(names)/sizeof(*names)==Count);
struct Range {uintptr_t first=0,last=0;};
inline Range Span(const void* p,uint64_t length){
    const auto first=reinterpret_cast<uintptr_t>(p);
    if(!first||!length||length>UINTPTR_MAX-first)return {};
    return {first,first+static_cast<uintptr_t>(length)};
}
inline bool Overlap(Range a,Range b){return a.first&&b.first&&a.first<b.last&&b.first<a.last;}
struct Tile {
    const void* data=nullptr;
    int32_t left=0,top=0,right=0,bottom=0,aStep=0,aPitch=0,gStep=0,gPitch=0,gPlane=0;
    Range span{};
    bool operator==(const Tile& b)const {
        return data==b.data&&left==b.left&&top==b.top&&right==b.right&&bottom==b.bottom&&
            aStep==b.aStep&&aPitch==b.aPitch&&gStep==b.gStep&&gPitch==b.gPitch&&gPlane==b.gPlane;
    }
};
inline Tile Source(void* context){
    Tile t;const auto r=Load<const uint8_t*>(context,0xb8);if(!r)return t;
    const auto c=r+0x38;t.data=Load<const void*>(c,0x18);
    t.left=Load<int32_t>(c,0x38);t.top=Load<int32_t>(c,0x3c);t.right=Load<int32_t>(c,0x40);t.bottom=Load<int32_t>(c,0x44);
    t.aStep=Load<int32_t>(c,0x64);t.aPitch=Load<int32_t>(c,0x68);t.gStep=Load<int32_t>(c,0x5c);t.gPitch=Load<int32_t>(c,0x60);t.gPlane=Load<int32_t>(c,0x58);
    const int64_t w=int64_t(t.right)-t.left,h=int64_t(t.bottom)-t.top;
    if(w<=0||h<=0||w>4096||h>4096||t.aStep<=0||t.aStep>16||t.gStep<=0||t.gStep>16||
        t.aPitch<w*t.aStep||t.gPitch<w*t.gStep||t.aPitch>65536||t.gPitch>65536||t.gPlane<0||t.gPlane>64*1024*1024)return t;
    const auto a=uint64_t(h)*t.aPitch,g=uint64_t(t.gPlane)+uint64_t(h)*t.gPitch;
    t.span=Span(t.data,a>g?a:g);return t;
}
inline bool Resident(void* c,const Tile& t,uint32_t length){
    if(!t.span.first||!length)return false;
    const int32_t extent[]={CtxLoad<int32_t>(c,0x1fc),CtxLoad<int32_t>(c,0x200)};
    const bool clamp[]={CtxLoad<int32_t>(c,0x230)!=0,CtxLoad<int32_t>(c,0x234)!=0};
    const int32_t lo[]={t.left,t.top},hi[]={t.right,t.bottom};
    for(unsigned pair=0;pair<2;++pair)for(unsigned xy=0;xy<2;++xy){
        const size_t base=0x20c+pair*16+xy*4;
        const int64_t first=CtxLoad<int32_t>(c,base),step=CtxLoad<int32_t>(c,base+8);
        const int64_t last=first+step*(int64_t(length)*2-1);
        if(last<INT32_MIN||last>INT32_MAX|| (clamp[xy]&&extent[xy]<=0))return false;
        for(auto raw:{first,last}){
            int64_t p=raw>>15;
            if(clamp[xy]){if(p<0)p=0;if(p>=extent[xy])p=int64_t(extent[xy])-1;}
            if(p<lo[xy]||p>=hi[xy])return false;
        }
    }
    return true;
}
struct Row {
    Tile source;Range paper{};uint32_t length=0;bool format=false,resident=false;
    unsigned paperKind=OtherPaper;
    Row(void* c,int32_t first,int32_t last){
        const int64_t n=int64_t(last)-first+1;if(!c||n<=0||n>4096)return;
        length=static_cast<uint32_t>(n);
        const auto flags=CtxLoad<uint32_t>(c,0x22c);
        format=CtxLoad<int32_t>(c,0x1d0)&& (flags&0x10)&&!(flags&0x20)&&!Load<int32_t>(c,0x90)&&
            CtxLoad<uint32_t>(c,0x1e4)<=32768&&CtxLoad<uint32_t>(c,0x1e0)<=32768&&!CtxLoad<int32_t>(c,0x2a0)&&
            !Load<void*>(c,0x158)&&!CtxLoad<int32_t>(c,0x268);
        for(size_t p:{0x24cu,0x250u,0x254u,0x25cu,0x260u,0x264u})if(CtxLoad<uint32_t>(c,p)>255)format=false;
        // Other native variants need not initialize this sampler/texture ABI.
        // Inspect their flags only, never follow their unused reader pointers.
        if(!format)return;
        source=Source(c);resident=Resident(c,source,length);
        if(!CtxLoad<int32_t>(c,0x1e8)){paperKind=NoPaper;return;}
        const auto t=Load<const void*>(c,0x38);if(!t)return;
        const int32_t w=Load<int32_t>(t,0x70),h=Load<int32_t>(t,0x74),pitch=Load<int32_t>(t,0x78);
        if(Load<int32_t>(t,0x7c)||Load<int32_t>(t,0x28)||Load<int32_t>(t,0x48)!=4||Load<int32_t>(t,0x80)||Load<int32_t>(t,0x88)||
            w<=0||h<=0||w>65536||h>65536||pitch<w||pitch>65536||int64_t(pitch)*h>0x7fffffff)return;
        const int64_t x0=int64_t(first)+Load<int32_t>(t,0x68),x1=int64_t(last)+Load<int32_t>(t,0x68);
        if(x0<INT32_MIN||x1>INT32_MAX)return;
        paper=Span(Load<const void*>(t,0x40),uint64_t(pitch)*h);if(!paper.first)return;
        paperKind=Load<uint64_t>(t,0x60)==(uint64_t(1)<<32)&&!Load<uint64_t>(t,0x58)?UnitPaper:AffinePaper;
    }
};
struct Local {
    uint64_t n[Count]{};uint64_t runRows=0,runPixels=0;
    const void* lastContext=nullptr;Tile lastSource;
    const void *lastAlphaTile=nullptr,*lastColorTile=nullptr;
    Range lastAlpha{},lastColor{};int32_t lastY=0;bool hadPrevious=false;
    void FinishRun(){
        if(!runRows)return;
        ++n[Batches];++n[runRows==1?BatchOne:runRows<8?Batch2To7:runRows<32?Batch8To31:Batch32Plus];
        n[BatchedPixels]+=runPixels;
        if(runRows>n[MaxBatchRows])n[MaxBatchRows]=runRows;
        if(runPixels>n[MaxBatchPixels])n[MaxBatchPixels]=runPixels;
        runRows=runPixels=0;
    }
    void After(void* c,int32_t y,const Row& row){
        ++n[Rows];n[Pixels]+=row.length;
        unsigned bucket=WidthOther;
        if(row.length){uint32_t cap=16;for(unsigned k=Width16;k<=Width4096;++k,cap*=2)if(row.length<=(k==Width4096?4096:cap)){bucket=k;break;}}
        ++n[bucket];
        if(!row.format){FinishRun();hadPrevious=false;return;}
        ++n[SupportedFormat];if(row.resident)++n[SourceResident];++n[row.paperKind];
        const auto now=Source(c);const bool stable=now==row.source;if(stable)++n[SourceStable];
        const auto a=Load<const void*>(c,0x148),g=Load<const void*>(c,0x150);
        const auto at=a?Load<const void*>(a,0x50):nullptr,gt=g?Load<const void*>(g,0x50):nullptr;
        const auto ar=Span(a?Load<const void*>(a,0x58):nullptr,uint64_t(row.length)*2);
        const auto gr=Span(g?Load<const void*>(g,0x60):nullptr,uint64_t(row.length)*4);
        const bool output=at&&gt&&ar.first&&gr.first;if(output)++n[OutputPresent];
        const bool overlap=Overlap(ar,gr)||Overlap(ar,row.source.span)||Overlap(gr,row.source.span)||Overlap(ar,row.paper)||Overlap(gr,row.paper);
        if(overlap)++n[AddressOverlap];
        const bool eligible=row.length&&row.format&&row.resident&&stable&&output&&!overlap&&row.paperKind!=OtherPaper;
        if(eligible)++n[Eligible];
        const bool sameSource=lastSource==now,sameOutput=at==lastAlphaTile&&gt==lastColorTile;
        if(hadPrevious){if(!sameSource)++n[SourceChanged];if(!sameOutput)++n[OutputChanged];}
        const bool consecutive=hadPrevious&&lastContext==c&&int64_t(lastY)+1==y&&sameSource&&sameOutput&&
            lastAlpha.last<=ar.first&&lastColor.last<=gr.first;
        if(!eligible||!consecutive)FinishRun();
        if(eligible){++runRows;runPixels+=row.length;}
        lastContext=c;lastSource=now;lastAlphaTile=at;lastColorTile=gt;lastAlpha=ar;lastColor=gr;lastY=y;hadPrevious=true;
    }
};
struct Totals {
    std::atomic<uint64_t> n[Count]{};
    void Reset(){for(auto& x:n)x.store(0,std::memory_order_relaxed);}
    void Merge(Local& local){
        local.FinishRun();
        for(unsigned i=0;i<Count;++i){
            if(i==MaxBatchRows||i==MaxBatchPixels){auto value=n[i].load(std::memory_order_relaxed);while(value<local.n[i]&&!n[i].compare_exchange_weak(value,local.n[i],std::memory_order_relaxed)){} }
            else n[i].fetch_add(local.n[i],std::memory_order_relaxed);
        }
    }
};
}
