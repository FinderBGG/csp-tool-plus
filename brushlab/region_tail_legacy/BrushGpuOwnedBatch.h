#pragma once
#include "BrushGpuCompute.h"
#include "../BrushPaperSource.h"
#include "../DestinationBounds.h"
#include "../DestinationDecision.h"
#include "BrushRowKernel.h"
#include <functional>
#include <intrin.h>
#include <type_traits>
#include <limits>

// Owned batch used by the native adapter, which must flush before a tile can be
// released. This class has no native hooks, image readers, threads or HWNDs.
namespace BrushOwnedBatch {
using BrushGpuCompute::Pixel;using BrushGpuCompute::Row;using BrushGpuCompute::Job;
struct Range {uintptr_t first=0,last=0;};
inline Range Span(const void* p,size_t n){auto first=reinterpret_cast<uintptr_t>(p);
    return first&&n<=UINTPTR_MAX-first?Range{first,first+n}:Range{};}
inline bool Contains(Range a,Range b){return a.first&&b.first&&b.first>=a.first&&b.last<=a.last&&b.first<b.last;}
inline bool Overlap(Range a,Range b){return a.first&&b.first&&a.first<b.last&&b.first<a.last;}
struct Destination {uint16_t* alpha=nullptr;uint32_t* rgb=nullptr;size_t count=0;};
enum class AddReason {None,InvalidRow,CapacityRows,CapacityPixels,DestinationRange,PlaneAlias,OutputTile,RowOverlap};
inline uint32_t Mix(uint32_t a,uint32_t b,uint32_t w){
    uint32_t out=0;for(unsigned shift:{0u,8u,16u})out|=(((((a>>shift)&255)*(32768-w)+((b>>shift)&255)*w+16384)>>15)&255)<<shift;
    return out;
}
inline uint32_t Advance(int32_t origin,int32_t step,uint32_t count){return uint32_t(origin)+uint32_t(step)*count;}
// Whole-batch CPU fallback uses only already-owned immutable input. No
// allocation, native callback, cached pointer or partially published GPU data.
struct IgnoreSourceColor {
    void operator()(bool) const noexcept {}
};
struct NoPaper {
    uint32_t operator()(size_t) const noexcept { return 0u; }
};
// Exact unsigned reciprocals for all uint32_t x (255 * 0x80808081 == 2^39 + 127).
__forceinline uint32_t Div255(uint32_t x) noexcept {
    return static_cast<uint32_t>((uint64_t(x) * 0x80808081ull) >> 39);
}
__forceinline uint32_t Div1020(uint32_t x) noexcept {
    return static_cast<uint32_t>((uint64_t(x) * 0x80808081ull) >> 41);
}
template<class ReadPaper, class ObserveColor = IgnoreSourceColor>
__forceinline Pixel FinishCoveredPixelWithPaper(const Row& r,size_t x,Pixel before,
                                                uint32_t coverage,bool firstColor,uint32_t average,
                                                ReadPaper&& readPaper,ObserveColor&& observeColor=ObserveColor{}) noexcept {
    observeColor(firstColor);
    uint32_t color = r.colors[0] & 0x00ffffffu;
    if (!firstColor) {
        color = Mix(r.colors[0],r.colors[1],(average*257u+1u)>>1);
    }
    if constexpr (!std::is_same_v<std::decay_t<ReadPaper>, NoPaper>) {
        if(r.ink[3]){
            uint32_t pg=readPaper(x);if(r.colors[3])pg=255-pg;
            uint32_t density=uint32_t(BrushLabR67Row::Signed((((pg*257)+1)>>1)*r.colors[2])>>10);
            int32_t c=BrushLabR67Row::Signed(uint32_t(BrushLabR67Row::Signed(coverage*(r.colors[2]+1024))>>10)-density);
            coverage=uint32_t((std::max)(0,(std::min)(32768,c)));
        }
    } else {
        (void)x; (void)readPaper;
    }
    uint32_t prior=before.alpha,scaled=(std::min)(r.ink[1]*coverage,0x40000000u),alpha=scaled>>15;
    if(!alpha)return before;
    if(r.ink[2]){if(alpha<=prior)return before;prior=alpha;}
    else if(!prior||alpha==32768)prior=alpha;
    else {if(prior<r.ink[1])prior+=((r.ink[1]-prior)*coverage)>>15;if(prior!=alpha)color=Mix(before.rgb,color,scaled/prior);}
    return {prior,(before.rgb&0xff000000u)|(color&0xffffffu)};
}
template<class ReadPaper, class ObserveColor = IgnoreSourceColor>
__forceinline Pixel ComputePixelFromSumsWithPaper(const Row& r,size_t x,Pixel before,
                                                  uint32_t sum,uint32_t gray,uint32_t count,
                                                  ReadPaper&& readPaper,ObserveColor&& observeColor=ObserveColor{}) noexcept {
    const uint32_t coverage=Div1020(sum*r.ink[0]);
    if(!coverage)return before;
    // Positive coverage implies at least one contributing tap. When the integer
    // average is zero, its blend weight is zero for any pair of source colors.
    const bool firstColor = gray < count;
    const uint32_t average = firstColor ? 0u : (gray / count);
    return FinishCoveredPixelWithPaper(r,x,before,coverage,firstColor,average,readPaper,observeColor);
}
template<class ReadPaper, class ObserveColor = IgnoreSourceColor>
__forceinline Pixel ComputeSingleTexelWithPaper(const Row& r,size_t x,Pixel before,uint32_t value,
                                                ReadPaper&& readPaper,ObserveColor&& observeColor=ObserveColor{}) noexcept {
    const uint32_t a=value&255u;
    if(!a)return before;
    // All four taps read the same texel: sum = 4*a, gray = 4*g, count = 4.
    // Valid() bounds r.ink[0] <= 32768, so (4*a*r.ink[0])/1020 == (a*r.ink[0])/255.
    const uint32_t coverage=Div255(a*r.ink[0]);
    if(!coverage)return before;
    const uint32_t g=(value>>8)&255u;
    return FinishCoveredPixelWithPaper(r,x,before,coverage,g==0,g,readPaper,observeColor);
}
template<class ReadPaper, class ObserveColor = IgnoreSourceColor>
__forceinline Pixel ComputeTwoTexelsWithPaper(const Row& r,size_t x,Pixel before,
                                              uint32_t v0,uint32_t w0,uint32_t v1,uint32_t w1,
                                              ReadPaper&& readPaper,ObserveColor&& observeColor=ObserveColor{}) noexcept {
    const uint32_t a0=v0&255u,a1=v1&255u;
    if((a0|a1)==0)return before;
    if(a0 && a1){
        const uint32_t sum=a0*w0+a1*w1;
        const uint32_t coverage=Div1020(sum*r.ink[0]);
        if(!coverage)return before;
        // w0 + w1 == 4 when both distinct texels contribute.
        const uint32_t gray=((v0>>8)&255u)*w0+((v1>>8)&255u)*w1;
        return FinishCoveredPixelWithPaper(r,x,before,coverage,gray<4u,gray>>2,readPaper,observeColor);
    }
    const uint32_t v=a0?v0:v1;
    const uint32_t a=a0?a0:a1;
    const uint32_t w=a0?w0:w1;
    const uint32_t coverage=Div1020(a*w*r.ink[0]);
    if(!coverage)return before;
    const uint32_t g=(v>>8)&255u;
    return FinishCoveredPixelWithPaper(r,x,before,coverage,g==0,g,readPaper,observeColor);
}
template<bool Interior = false, class ReadPaper, class ObserveColor = IgnoreSourceColor>
inline Pixel ComputePixelWithPaper(const Job& job,const Row& r,size_t x,Pixel before,ReadPaper&& readPaper,ObserveColor&& observeColor=ObserveColor{}) noexcept {
    uint32_t sum=0,gray=0,count=0;
    for(unsigned s=0;s<4;++s){unsigned p=s<2?0:2;
        int xx=BrushLabR67Row::Signed(Advance(r.origin[p],r.step[p],uint32_t(2*x+(s&1))))>>15;
        int yy=BrushLabR67Row::Signed(Advance(r.origin[p+1],r.step[p+1],uint32_t(2*x+(s&1))))>>15;
        if constexpr (!Interior) {
            if(r.flags[0])xx=(std::max)(0,(std::min)(int(r.geometry[2])-1,xx));
            if(r.flags[1])yy=(std::max)(0,(std::min)(int(r.geometry[3])-1,yy));
            if(xx<0 || yy<0 || uint32_t(xx)>=r.geometry[2] || uint32_t(yy)>=r.geometry[3])continue;
        }
        const auto value=job.tip[size_t(yy)*r.geometry[2]+xx],a=value&255;
        if(a){sum+=a;gray+=(value>>8)&255;++count;}
    }
    return ComputePixelFromSumsWithPaper(r,x,before,sum,gray,count,readPaper,observeColor);
}
inline Pixel ComputePixel(const Job& job,const Row& r,size_t x,Pixel before) noexcept {
    return ComputePixelWithPaper(job,r,x,before,[&](size_t offset) noexcept {
        const int32_t px=BrushLabR67Row::Signed(uint32_t(r.location[0])+uint32_t(offset)+uint32_t(r.paper[2]));
        const int32_t py=BrushLabR67Row::Signed(uint32_t(r.location[1])+uint32_t(r.paper[3]));
        const uint64_t du=uint64_t(r.affine[0])|(uint64_t(r.affine[1])<<32),dv=uint64_t(r.affine[2])|(uint64_t(r.affine[3])<<32);
        const uint64_t u=du*uint64_t(int64_t(px))-dv*uint64_t(int64_t(py));
        const uint64_t v=dv*uint64_t(int64_t(px))+du*uint64_t(int64_t(py));
        int xx=BrushLabR67Row::Signed(uint32_t(u>>32))%r.paper[0],yy=BrushLabR67Row::Signed(uint32_t(v>>32))%r.paper[1];
        if(xx<0)xx+=r.paper[0];if(yy<0)yy+=r.paper[1];
        return job.paper[size_t(yy)*r.paper[0]+xx];
    });
}
inline bool Valid(const Job& j,const Row& r) noexcept {
    return r.geometry[1]&&r.geometry[1]<=4096&&r.geometry[2]&&r.geometry[3]&&
        uint64_t(r.geometry[2])*r.geometry[3]==j.tip.size()&&
        r.paper[0]>0&&r.paper[1]>0&&uint64_t(r.paper[0])*r.paper[1]==j.paper.size()&&
        r.ink[0]<=32768&&r.ink[1]<=32768;
}
// Windows x64 Pixel uses two little-endian 32-bit channels. Form one complete value
// after both source reads and append through the ordinary vector API.
__declspec(noinline) inline void AppendCapturedPixels(std::vector<Pixel>& before,const uint16_t* alphaPlane,const uint32_t* colorPlane,size_t count) {
    static_assert(sizeof(Pixel)==8 && offsetof(Pixel,alpha)==0 && offsetof(Pixel,rgb)==4 && std::is_trivially_copyable_v<Pixel>);
    for(size_t i=0;i<count;++i) {
        const auto alpha=alphaPlane[i];
        _ReadBarrier();
        const auto rgb=colorPlane[i];
        const uint64_t both=uint64_t(alpha)|(uint64_t(rgb)<<32);
        Pixel pixel;std::memcpy(&pixel,&both,sizeof(pixel));
        before.push_back(pixel);
    }
}

class Batch {
    Job job;std::vector<Destination> destinations;Range alphaTile{},rgbTile{};
    // Capacity survives a flush, but contents are cleared before every request.
    // Only this synchronous owner can access scratch; workers receive owned jobs.
    std::vector<Pixel> result;
    AddReason addReason=AddReason::None;
    static constexpr size_t maxRows=256,maxPixels=65536;
public:
    uint64_t gpuBatches=0,cpuBatches=0,changedDestinations=0;
    Batch(){job.rows.reserve(maxRows);job.before.reserve(maxPixels);destinations.reserve(maxRows);}
    // Only when empty. Source content is refreshed per region, not pointer-cached.
    void SetSource(std::vector<uint32_t> tip,std::vector<uint32_t> paper){
        if(!job.rows.empty())throw std::logic_error("pending batch");
        if(tip.empty()||paper.empty()||tip.size()>4*1024*1024||paper.size()>4*1024*1024)throw std::invalid_argument("source");
        BrushPaperSource::Binding::Invalidate();
        job.tip=std::move(tip);job.paper=std::move(paper);
    }
    BrushPaperSource::Binding SetProjectedSource(std::vector<uint32_t> tip,BrushPaperSource::Projection&& paper) {
        SetSource(std::move(tip),std::move(paper.words_));
        return BrushPaperSource::Binding(this,std::move(paper.source_));
    }
    template<class ShortEdge>
    void DescribePriorTip(ShortEdge& record, int width, int height) const noexcept {
        record.Describe(job.tip, width, height);
    }
    template<class ShortEdge,class Output>
    auto DescribePending(ShortEdge& r, size_t refs, const Output& a, const Output& c) const noexcept {
        return r.pending.Describe(job.rows,job.before.size(),destinations,refs,a,c,alphaTile,rgbTile,r.first,r.last,r.y);
    }
    template<class Saved, class Observer>
    void SurveySavedRows(const Saved& snapshots, Observer& observer) const noexcept {
        observer.Observe(snapshots, job.rows);
    }
    bool Owns(const Job& input)const noexcept{return &input==&job;}
    bool Empty()const noexcept{return job.rows.empty();}
    size_t Pixels()const noexcept{return job.before.size();}
    AddReason LastAddReason()const noexcept{return addReason;}
    bool Add(Row row, Destination out, Range aTile, Range cTile,
             BrushDestinationBounds::Bounds* bounds = nullptr, uint64_t generation = 0,
             BrushDestinationBounds::DecisionSample* sample = nullptr) noexcept {
        const size_t n=row.geometry[1];
        addReason=AddReason::None;
        if(!Valid(job,row)||out.count!=n){addReason=AddReason::InvalidRow;return false;}
        if(job.rows.size()==maxRows){addReason=AddReason::CapacityRows;return false;}
        if(job.before.size()+n>maxPixels){addReason=AddReason::CapacityPixels;return false;}
        const auto a=Span(out.alpha,n*sizeof(uint16_t)),c=Span(out.rgb,n*sizeof(uint32_t));
        if(!Contains(aTile,a)||!Contains(cTile,c)){addReason=AddReason::DestinationRange;return false;}
        if(Overlap(aTile,cTile)){addReason=AddReason::PlaneAlias;return false;}
        if(!Empty()&&(alphaTile.first!=aTile.first||alphaTile.last!=aTile.last||rgbTile.first!=cTile.first||rgbTile.last!=cTile.last)){addReason=AddReason::OutputTile;return false;}
        // Registered destinations passed the same full guards: count 1..4096,
        // nonzero pointers and nonwrapping uintptr_t ends. No member is changed
        // before Flush clears the private list. Keep new-row checks above intact.
        // The bounds cover only destinations already accepted by this batch.
        // An interior gap or either plane overlapping its envelope needs the full scan.
        const bool disjoint = !destinations.empty() && bounds &&
            bounds->ProvesDisjoint(destinations, generation, {a.first, a.last}, {c.first, c.last});
        if (sample) sample->Observe(destinations.size(), bounds != nullptr, disjoint);
        if (!disjoint) {
            for(const auto& d:destinations){
                const auto priorAlpha=reinterpret_cast<uintptr_t>(d.alpha);
                if((a.first<priorAlpha+d.count*2&&priorAlpha<a.last)||
                   (c.first<reinterpret_cast<uintptr_t>(d.rgb)+d.count*4&&reinterpret_cast<uintptr_t>(d.rgb)<c.last)){
                    addReason=AddReason::RowOverlap;return false;
                }
            }
        }
        alphaTile=aTile;rgbTile=cTile;row.geometry[0]=uint32_t(job.before.size());
        // Capacities are reserved before the first accepted row. Failure cannot
        // leave a partially registered row with missing destination metadata.
        AppendCapturedPixels(job.before,out.alpha,out.rgb,n);
        job.rows.push_back(row);destinations.push_back(out);return true;
    }
    template<class Compute> void Flush(Compute&& compute) noexcept {
        if(Empty())return;
        bool rebased=false;
        for(size_t k=0;k<destinations.size();++k){auto& d=destinations[k];auto start=job.rows[k].geometry[0];
            for(size_t i=0;i<d.count;++i){auto& p=job.before[start+i];if(p.alpha!=d.alpha[i]||p.rgb!=d.rgb[i]){p={d.alpha[i],d.rgb[i]};rebased=true;}}
        }
        result.clear();bool success=false;
        try {success=!rebased&&compute(job,result)&&result.size()==job.before.size();}catch(...){success=false;}
        if(success)for(const auto& p:result)if(p.alpha>65535){success=false;break;}
        // All validation and computation precede the first native pixel write.
        if(success)++gpuBatches;else ++cpuBatches;
        if(rebased)++changedDestinations;
        for(size_t k=0;k<destinations.size();++k){const auto& r=job.rows[k];const auto& d=destinations[k];
            for(size_t i=0;i<d.count;++i){const auto at=r.geometry[0]+i;
                const auto p=success?result[at]:ComputePixel(job,r,i,job.before[at]);
                d.alpha[i]=uint16_t(p.alpha);d.rgb[i]=p.rgb;
            }
        }
        job.rows.clear();job.before.clear();destinations.clear();alphaTile=rgbTile={};
    }
};
}
