#pragma once
#include "BrushGpuPinnedSource.h"
#ifdef CSPMOD_EXPORTS
#include "CspModBrushBridgeInternal.h"
#endif
#include <array>

// Native-layout adapter for the production guarded GPU batch path.
// Caller obligations: exact host/body guards; region lifetime inside the parent
// reader owner; BeforeRow before any native output seek; Finish before releasing
// any output reader. Native functions are invoked only by the original thread.
namespace BrushNativeBatch {
using BrushSampling::Load;using BrushSampling::Store;
using BrushSampling::CtxLoad;using BrushSampling::CtxStore;
using BrushOwnedBatch::Range;using BrushOwnedBatch::Span;
enum class FlushReason {RegionEnd,Suspend,ContextChange,FormatChange,OutputTileChange,SourceReaderChange,
    RowRefused,SourceChanged,SourceAlias,PaperChanged,CapacityRows,CapacityPixels,RowOverlap,AddRejected,Exception,Count};
enum class RefusalReason {Format,Bounds,LastSampleOutside,Texture,AlphaOutput,ColorOutput,SourceInit,
    SourceChanged,SourceAlias,PaperChanged,AddRejected,Exception,Count};
inline constexpr const char* FlushReasonNames[]={"region_end","suspend","context_change","format_change","output_tile_change","source_reader_change",
    "row_refused","source_changed","source_alias","paper_changed","capacity_rows","capacity_pixels","row_overlap","add_rejected","exception"};
inline constexpr const char* RefusalReasonNames[]={"format","bounds","last_sample_outside","texture","alpha_output","color_output","source_init",
    "source_changed","source_alias","paper_changed","add_rejected","exception"};
static_assert(sizeof(FlushReasonNames)/sizeof(*FlushReasonNames)==size_t(FlushReason::Count));
static_assert(sizeof(RefusalReasonNames)/sizeof(*RefusalReasonNames)==size_t(RefusalReason::Count));
struct Output {
    void* reader=nullptr;void* image=nullptr;const void* data=nullptr;
    int l=0,t=0,r=0,b=0,step=0,pitch=0,plane=0;Range span{};
    void* row=nullptr;bool colorPlane=false;
    bool Read(void* pointer,bool color,int x,int end,int y){
        if(!pointer)return false;colorPlane=color;reader=pointer;auto p=static_cast<const uint8_t*>(pointer);image=Load<void*>(p,8);
        if(!image||Load<int>(p,0x10)!=1||Load<int>(p,0x14)!=1)return false;
        auto cache=p+0x38;data=Load<void*>(cache,0x18);
        l=Load<int>(cache,0x38);t=Load<int>(cache,0x3c);r=Load<int>(cache,0x40);b=Load<int>(cache,0x44);
        step=Load<int>(cache,color?0x5c:0x64);pitch=Load<int>(cache,color?0x60:0x68);plane=color?Load<int>(cache,0x58):0;
        if(!data||int64_t(r)-l<=0||int64_t(b)-t<=0||int64_t(r)-l>4096||int64_t(b)-t>4096||
           step!=(color?4:2)||pitch<int64_t(r-l)*step||pitch>65536||plane<0||plane>64*1024*1024||
           x<l||end>=r||end<x||y<t||y>=b)return false;
        const auto raw=Span(data,size_t(plane)+size_t(b-t)*pitch);if(!raw.first)return false;
        span={raw.first+size_t(plane),raw.last};
        const auto expected=span.first+size_t(y-t)*pitch+size_t(x-l)*step;
        row=Load<void*>(p,color?0x60:0x58);
        return reinterpret_cast<uintptr_t>(row)==expected;
    }
    // The next dispatcher has not called seek yet, so row is intentionally not
    // inspected here. Matching buffer/bounds/strides prove the pending addresses
    // still reside in the original live writer tile before that native seek.
    bool CoversNext(void* pointer,int x,int end,int y)const noexcept {
        if(pointer!=reader||!pointer||x<l||end>=r||end<x||y<t||y>=b)return false;
        auto p=static_cast<const uint8_t*>(pointer),cache=p+0x38;
        return Load<void*>(p,8)==image&&Load<int>(p,0x10)==1&&Load<int>(p,0x14)==1&&
            Load<void*>(cache,0x18)==data&&Load<int>(cache,0x38)==l&&Load<int>(cache,0x3c)==t&&
            Load<int>(cache,0x40)==r&&Load<int>(cache,0x44)==b&&
            Load<int>(cache,colorPlane?0x5c:0x64)==step&&Load<int>(cache,colorPlane?0x60:0x68)==pitch&&
            (!colorPlane||Load<int>(cache,0x58)==plane);
    }
};
inline bool Format(void* context)noexcept{
    if(!context)return false;auto f=CtxLoad<uint32_t>(context,0x22c);
    if(!CtxLoad<int>(context,0x1d0)||!(f&0x10)||(f&0x20)||Load<int>(context,0x90)||
       CtxLoad<int>(context,0x268)||CtxLoad<int>(context,0x2a0)||Load<void*>(context,0x158)||
       CtxLoad<uint32_t>(context,0x1e4)>32768||CtxLoad<uint32_t>(context,0x1e0)>32768)return false;
    for(size_t off:{0x24cu,0x250u,0x254u,0x25cu,0x260u,0x264u})if(CtxLoad<uint32_t>(context,off)>255)return false;
    return true;
}
inline bool LastSampleInside(void* context,uint32_t n)noexcept{
    if(!n)return false;
    for(unsigned p=0;p<2;++p)for(unsigned xy=0;xy<2;++xy){
        auto base=0x20c+p*16+xy*4;auto extent=CtxLoad<int>(context,xy?0x200:0x1fc);if(extent<=0)return false;
        for(unsigned s=0;s<2;++s){auto bits=BrushOwnedBatch::Advance(CtxLoad<int>(context,base),CtxLoad<int>(context,base+8),2*(n-1)+s);
            auto coordinate=BrushSampling::ClampSample(BrushRow::Signed(bits),extent,CtxLoad<int>(context,xy?0x234:0x230)!=0);
            if(coordinate<0||coordinate>=extent)return false;
        }
    }
    return true;
}
inline void AdvanceLastSample(void* context,uint32_t count,BrushRow::Sample native){
    for(size_t off:{0x20cu,0x210u,0x21cu,0x220u})CtxStore<uint32_t>(context,off,
        BrushOwnedBatch::Advance(CtxLoad<int>(context,off),CtxLoad<int>(context,off+8),2*(count-1)));
    uint32_t coverage=CtxLoad<uint32_t>(context,0x1e4),gray=0;native(context,&coverage,&gray);
}
class Region {
    void* context;void* sourceReader=nullptr;void* sourceImage=nullptr;
    const BrushOwnedSource::Api& api;BrushOwnedSource::Copy copy;
    BrushPinnedSource::Snapshot pins;BrushOwnedBatch::Batch batch;
    Output lastAlpha,lastColor;
    const void* paperData=nullptr;int pw=0,ph=0,pitch=0,sourceWidth=0,sourceHeight=0;
    bool initialized=false,disabled=false;
    bool (*readable)(const void*,size_t)=nullptr;
    bool referenceCheck=false;
    struct ReferenceContext {
        alignas(16) std::array<uint8_t,0x2a8> bytes;std::array<uint8_t,0x90> texture;
        // Saved bytes are fully copied before use; untextured rows never read
        // texture. Avoid zeroing the same context immediately before memcpy.
        ReferenceContext()noexcept{}
    };
    std::vector<ReferenceContext> referenceRows;BrushRow::Sample referenceSample=nullptr;
    std::vector<BrushGpuCompute::Pixel> referenceScratch;
    std::function<void(bool,bool)> reportReference;
    std::function<bool(const BrushGpuCompute::Job&,std::vector<BrushGpuCompute::Pixel>&)> compute;
    bool InitSource(void* c,const void* texture,const Output& alpha,const Output& color){
        sourceReader=Load<void*>(c,0xb8);
        if(!sourceReader||Load<int>(sourceReader,0x10)!=0||Load<int>(sourceReader,0x14)!=1)return false;
        sourceImage=Load<void*>(sourceReader,8);sourceWidth=CtxLoad<int>(c,0x1fc);sourceHeight=CtxLoad<int>(c,0x200);
        if(!sourceImage||sourceImage==alpha.image||sourceImage==color.image)return false;
        if(!pins.Read(api,sourceImage,sourceWidth,sourceHeight,copy,alpha.span,color.span,readable))return false;
        pw=texture?Load<int>(texture,0x70):1;ph=texture?Load<int>(texture,0x74):1;pitch=texture?Load<int>(texture,0x78):1;
        paperData=texture?Load<void*>(texture,0x40):nullptr;
        if(pw<=0||ph<=0||pitch<pw||pitch>65536||uint64_t(pw)*ph>BrushOwnedSource::maxPixels)return false;
        std::vector<uint32_t> paper(size_t(pw)*ph,0);
        if(texture){auto paperSpan=Span(paperData,size_t(ph)*pitch);
            if(!paperSpan.first||BrushOwnedBatch::Overlap(alpha.span,paperSpan)||BrushOwnedBatch::Overlap(color.span,paperSpan))return false;
            if(readable&&!readable(paperData,size_t(ph)*pitch))return false;
            std::vector<uint8_t> buffer(pw);for(int y=0;y<ph;++y){if(!copy(buffer.data(),static_cast<const uint8_t*>(paperData)+size_t(y)*pitch,buffer.size()))return false;
                for(int x=0;x<pw;++x)paper[size_t(y)*pw+x]=buffer[x];}
        }
        batch.SetSource(pins.Pixels(),std::move(paper));initialized=true;return true;
    }
    void NativeReference(const BrushGpuCompute::Job& job,std::vector<BrushGpuCompute::Pixel>& result){
        if(referenceRows.size()!=job.rows.size()||!referenceSample)throw std::logic_error("reference scope");
        result.resize(job.before.size());
        // Bounded scratch is reused for each row; native source reads still run
        // on the original caller while all read-only pins and owners are alive.
        std::array<uint16_t,4096> aa;std::array<uint32_t,4096> cc;
        // Each saved context is consumed once, then referenceRows is cleared.
        // Output scratch is initialized for the exact row range before Try.
        for(size_t k=0;k<job.rows.size();++k){auto& refCtx=referenceRows[k];const auto& row=job.rows[k];auto n=row.geometry[1];
            uint8_t ar[0x80]{},cr[0x80]{};Store<void*>(ar,0x58,aa.data());Store<void*>(cr,0x60,cc.data());
            Store<void*>(refCtx.bytes.data(),0x148,ar);Store<void*>(refCtx.bytes.data(),0x150,cr);
            if(row.ink[3])Store<void*>(refCtx.bytes.data(),0x38,refCtx.texture.data());
            for(size_t i=0;i<n;++i){aa[i]=uint16_t(job.before[row.geometry[0]+i].alpha);cc[i]=job.before[row.geometry[0]+i].rgb;}
            BrushRow::Stats stats;auto reason=BrushRow::Try(refCtx.bytes.data(),row.location[0],
                int(int64_t(row.location[0])+n-1),row.location[1],referenceSample,stats);
            if(reason!=BrushRow::Refusal::None)throw std::logic_error("reference refused");
            for(size_t i=0;i<n;++i)result[row.geometry[0]+i]={aa[i],cc[i]};
        }
    }
    bool Refuse(RefusalReason reason,FlushReason flush=FlushReason::RowRefused,bool stop=false)noexcept{
        Finish(flush);if(stop)disabled=true;++refusedRows;++refusalReasons[size_t(reason)];return false;
    }
    static FlushReason AddFlush(BrushOwnedBatch::AddReason reason)noexcept{
        using A=BrushOwnedBatch::AddReason;
        switch(reason){case A::CapacityRows:return FlushReason::CapacityRows;case A::CapacityPixels:return FlushReason::CapacityPixels;
        case A::OutputTile:return FlushReason::OutputTileChange;case A::RowOverlap:return FlushReason::RowOverlap;
        default:return FlushReason::AddRejected;}
    }
public:
    uint64_t acceptedRows=0,acceptedPixels=0,refusedRows=0,flushes=0,verifiedPixels=0;
    // These overlap: rebased batches necessarily use the scalar fallback.
    // Reference failures are separate from a normal worker timeout/CPU choice.
    uint64_t rebasedBatches=0,scalarFallbackBatches=0,referenceFailures=0;
    std::array<uint64_t,size_t(FlushReason::Count)> flushReasons{};
    std::array<uint64_t,size_t(RefusalReason::Count)> refusalReasons{};
    Region(void* c,const BrushOwnedSource::Api& readerApi,BrushOwnedSource::Copy copyBytes,
           std::function<bool(const BrushGpuCompute::Job&,std::vector<BrushGpuCompute::Pixel>&)> calculator,
           bool (*sourceReadable)(const void*,size_t)=nullptr,bool validate=false,
           std::function<void(bool,bool)> report={})
        :context(c),api(readerApi),copy(copyBytes),readable(sourceReadable),referenceCheck(validate),reportReference(std::move(report)),compute(std::move(calculator)){
            referenceRows.reserve(256);
        }
    ~Region(){Finish();}
    void RunNativeReference(const BrushGpuCompute::Job& job,std::vector<BrushGpuCompute::Pixel>& result){
        NativeReference(job,result);
    }
    bool RunInitSource(void* c,const void* texture,const Output& alpha,const Output& color){
        return InitSource(c,texture,alpha,color);
    }
    static void DefaultNativeReferenceAdapter(void* region,const void* job,void* output){
        static_cast<Region*>(region)->RunNativeReference(
            *static_cast<const BrushGpuCompute::Job*>(job),
            *static_cast<std::vector<BrushGpuCompute::Pixel>*>(output));
    }
    static bool DefaultStageInitAdapter(void* region,void* c,const void* texture,const void* alpha,const void* color){
        return static_cast<Region*>(region)->RunInitSource(
            c,texture,*static_cast<const Output*>(alpha),*static_cast<const Output*>(color));
    }
    void Finish(FlushReason reason=FlushReason::RegionEnd)noexcept{
        if(!batch.Empty()){
            const auto beforeRebased=batch.changedDestinations,beforeScalar=batch.cpuBatches;
            batch.Flush([&](const BrushGpuCompute::Job& job,std::vector<BrushGpuCompute::Pixel>& result){
                bool calculated=false;try{calculated=compute(job,result);}catch(...){calculated=false;}
                if(calculated&&!referenceCheck)return true;
                if(!referenceCheck&&referenceRows.empty())return false;
                try{
                    auto& refOut=calculated?referenceScratch:result;
#ifdef CSPMOD_EXPORTS
                    if(const auto refHook=CspModBrushBridgeImpl::GetNativeReferenceHook()){
                        refHook(&DefaultNativeReferenceAdapter,this,&job,&refOut);
                    }else
#endif
                    NativeReference(job,refOut);
                }catch(...){++referenceFailures;disabled=true;if(reportReference)reportReference(false,false);return false;}
                if(!calculated)return true;
                bool equal=result.size()==referenceScratch.size();
                if(equal)for(size_t i=0;i<result.size();++i)if(result[i].alpha!=referenceScratch[i].alpha||result[i].rgb!=referenceScratch[i].rgb){equal=false;break;}
                if(reportReference)reportReference(calculated,equal);
                if(!equal){result.swap(referenceScratch);disabled=true;}
                else verifiedPixels+=result.size();
                return true;
            });++flushes;++flushReasons[size_t(reason)];
            rebasedBatches+=batch.changedDestinations-beforeRebased;
            scalarFallbackBatches+=batch.cpuBatches-beforeScalar;
        }
        referenceRows.clear();
    }
    void Suspend()noexcept{Finish(FlushReason::Suspend);disabled=true;}
    bool Disabled()const noexcept{return disabled;}
    void BeforeRow(void* c,int x,int end,int y)noexcept{
        if(batch.Empty())return;
        if(c!=context)Finish(FlushReason::ContextChange);
        else if(!Format(c))Finish(FlushReason::FormatChange);
        else if(!lastAlpha.CoversNext(Load<void*>(c,0x148),x,end,y)||!lastColor.CoversNext(Load<void*>(c,0x150),x,end,y))Finish(FlushReason::OutputTileChange);
        else if(Load<void*>(c,0xb8)!=sourceReader)Finish(FlushReason::SourceReaderChange);
    }
    bool TryRow(void* c,int first,int end,int y,BrushRow::Sample native){
        if(disabled||!c||c!=context||!native)return false;
        try{
            const auto n=int64_t(end)-first+1;Output a,g;BrushRow::Texture texture;
            const bool textured=CtxLoad<int>(c,0x1e8)!=0;auto t=textured?Load<void*>(c,0x38):nullptr;
            if(!Format(c))return Refuse(RefusalReason::Format);
            if(n<=0||n>4096)return Refuse(RefusalReason::Bounds);
            if(!LastSampleInside(c,uint32_t(n)))return Refuse(RefusalReason::LastSampleOutside);
            if(textured&&!texture.Init(t,first,end,y))return Refuse(RefusalReason::Texture);
            if(!a.Read(Load<void*>(c,0x148),false,first,end,y))return Refuse(RefusalReason::AlphaOutput);
            if(!g.Read(Load<void*>(c,0x150),true,first,end,y))return Refuse(RefusalReason::ColorOutput);
            if(!initialized){
#ifdef CSPMOD_EXPORTS
                const auto initHook=CspModBrushBridgeImpl::GetStageInitHook();
                const bool initOk=initHook?initHook(&DefaultStageInitAdapter,this,c,t,&a,&g):InitSource(c,t,a,g);
#else
                const bool initOk=InitSource(c,t,a,g);
#endif
                if(!initOk)return Refuse(RefusalReason::SourceInit,FlushReason::RowRefused,true);
            }
            if(Load<void*>(c,0xb8)!=sourceReader||Load<void*>(sourceReader,8)!=sourceImage||
               CtxLoad<int>(c,0x1fc)!=sourceWidth||CtxLoad<int>(c,0x200)!=sourceHeight)
                return Refuse(RefusalReason::SourceChanged,FlushReason::SourceChanged,true);
            if(pins.Aliases(a.span)||pins.Aliases(g.span))return Refuse(RefusalReason::SourceAlias,FlushReason::SourceAlias,true);
            if((textured&&(paperData!=Load<void*>(t,0x40)||pw!=Load<int>(t,0x70)||ph!=Load<int>(t,0x74)||pitch!=Load<int>(t,0x78)))||(!textured&&paperData))
                return Refuse(RefusalReason::PaperChanged,FlushReason::PaperChanged,true);
            if(paperData&&(BrushOwnedBatch::Overlap(a.span,Span(paperData,size_t(ph)*pitch))||BrushOwnedBatch::Overlap(g.span,Span(paperData,size_t(ph)*pitch))))
                return Refuse(RefusalReason::SourceAlias,FlushReason::SourceAlias,true);
            BrushGpuCompute::Row row{};row.geometry[1]=uint32_t(n);row.geometry[2]=sourceWidth;row.geometry[3]=sourceHeight;
            row.flags[0]=CtxLoad<int>(c,0x230)!=0;row.flags[1]=CtxLoad<int>(c,0x234)!=0;
            for(unsigned i=0;i<4;++i){size_t b=(i<2?0x20c:0x21c)+(i&1)*4;row.origin[i]=CtxLoad<int>(c,b);row.step[i]=CtxLoad<int>(c,b+8);}
            row.ink[0]=CtxLoad<uint32_t>(c,0x1e4);row.ink[1]=CtxLoad<uint32_t>(c,0x1e0);row.ink[2]=CtxLoad<int>(c,0x1dc)!=0;row.ink[3]=textured;
            for(unsigned i=0;i<2;++i)row.colors[i]=BrushRow::PackColor(CtxLoad<uint32_t>(c,0x24c+16*i),CtxLoad<uint32_t>(c,0x250+16*i),CtxLoad<uint32_t>(c,0x254+16*i));
            row.colors[2]=textured?Load<uint32_t>(t,0x4c):0;row.colors[3]=textured&&Load<int>(t,0x54)==0;
            row.paper[0]=pw;row.paper[1]=ph;if(textured){row.paper[2]=Load<int>(t,0x68);row.paper[3]=Load<int>(t,0x6c);
                auto du=Load<uint64_t>(t,0x60),dv=Load<uint64_t>(t,0x58);row.affine[0]=uint32_t(du);row.affine[1]=uint32_t(du>>32);row.affine[2]=uint32_t(dv);row.affine[3]=uint32_t(dv>>32);}
            row.location[0]=first;row.location[1]=y;
            BrushOwnedBatch::Destination dst{static_cast<uint16_t*>(a.row),static_cast<uint32_t*>(g.row),size_t(n)};
            if(!batch.Add(row,dst,a.span,g.span)){Finish(AddFlush(batch.LastAddReason()));
                if(disabled||!batch.Add(row,dst,a.span,g.span))return Refuse(RefusalReason::AddRejected);}
            if(referenceCheck){referenceRows.emplace_back();auto& saved=referenceRows.back();std::memcpy(saved.bytes.data(),c,saved.bytes.size());
                if(textured)std::memcpy(saved.texture.data(),t,saved.texture.size());referenceSample=native;}
            lastAlpha=a;lastColor=g;++acceptedRows;acceptedPixels+=n;
        }catch(...){return Refuse(RefusalReason::Exception,FlushReason::Exception,true);}
        // After acceptance, this native read cannot be caught and replayed as
        // an entire row: the batch already owns that row's output operation.
        // No pixel output is written until Finish; only the exact final sample
        // and 32-bit coordinate advancement are performed here.
        AdvanceLastSample(c,uint32_t(int64_t(end)-first+1),native);return true;
    }
};
}
