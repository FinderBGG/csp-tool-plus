#pragma once
#include "HorizontalPaper.h"
#include <array>
#include <type_traits>

// R92 independent candidate. Only the scalar two-endpoint -> RGB derivation is
// memoized. Native sources, output pixels and sampling state are never cached.
namespace BrushLabLookup {
struct Telemetry {uint64_t lookupRows=0,lookupSpanPixels=0,constantRows=0,coldRows=0;
    uint64_t paperStepRows=0,paperStepPixels=0,deferredZeroPixels=0;};
inline thread_local Telemetry telemetry;
struct Entry {
    std::array<uint32_t,256> values{};
    uint32_t first=0,second=0,pins=0,seenPixels=0;
    bool valid=false,ready=false;
};
struct Lease {
    Entry* entry=nullptr;
    explicit Lease(Entry* e=nullptr) noexcept:entry(e){if(entry)++entry->pins;}
    Lease(const Lease&)=delete;Lease& operator=(const Lease&)=delete;
    ~Lease(){if(entry)--entry->pins;}
    const uint32_t* Data()const noexcept{return entry?entry->values.data():nullptr;}
};
struct Cache {
    static constexpr unsigned Slots=8,WarmPixels=512;
    std::array<Entry,Slots> entries{};
    unsigned last=0,victim=0;
    uint64_t hits=0,misses=0,builds=0,pinnedRefusals=0;
    Lease Acquire(const BrushRow::ColorPair& pair,uint32_t length) noexcept {
        // A one-off pair never pays to construct 256 entries. This is a
        // derivation cache only: both full RGB endpoints form the exact key.
        Entry* entry=nullptr;
        for(unsigned i=0;i<Slots;++i){
            auto& e=entries[(last+i)%Slots];
            if(e.valid&&e.first==pair.first&&e.second==pair.second){entry=&e;last=(last+i)%Slots;break;}
        }
        if(entry){
            ++hits;
            if(!entry->ready){
                entry->seenPixels+=length<WarmPixels?length:WarmPixels;
                if(entry->seenPixels<WarmPixels)return Lease();
                for(uint32_t g=0;g<256;++g)entry->values[g]=pair.Apply((g*257u+1u)>>1);
                entry->ready=true;++builds;
            }
            return Lease(entry);
        }
        ++misses;
        for(unsigned i=0;i<Slots;++i){
            const unsigned index=(victim+i)%Slots;auto& e=entries[index];
            if(e.pins)continue;
            e.first=pair.first;e.second=pair.second;e.seenPixels=length<WarmPixels?length:WarmPixels;
            e.valid=true;e.ready=false;last=index;victim=(index+1)%Slots;
            return Lease();
        }
        ++pinnedRefusals;return Lease();
    }
};
inline Cache& Local()noexcept{thread_local Cache cache;return cache;}
inline uint32_t Color(const uint32_t* table,const BrushRow::ColorPair& pair,uint32_t gray)noexcept{
    // Resident gray is proven 0..255. Native delegation is kept defensive and
    // preserves its original expression even for an unexpected gray value.
    return gray<256?table[gray]:pair.Apply((gray*257u+1u)>>1);
}
template<bool FullOpacity,bool PositivePaper,class TextureType> inline void RunTextureImpl(void* c,int64_t length,BrushRow::Sample native,BrushRow::Stats& stats,
    TextureType& texture,bool textured,uint16_t* alpha,uint8_t* rgb,uint32_t initial,
    uint32_t target,bool maximum,const BrushRow::ColorPair& pair,const uint32_t* table){
    static_assert(!PositivePaper || (FullOpacity &&
        (std::is_same_v<TextureType,HorizontalPaperLoop<true>> || std::is_same_v<TextureType,HorizontalPaperLoop<false>>)));
    uint32_t deferredZero=0;
    BrushRow::Sampler sampler;sampler.Read(c,length>=16);
    for(int64_t i=0;i<length;){
        if(length-i>=16&&sampler.Batch<true>(initial,[&,dstAlpha=alpha+i,dstColor=rgb+4*i,table,target,maximum,textured](unsigned j,uint32_t coverage,uint32_t gray){
            if(coverage){
                if(textured){
                    if constexpr(std::is_same_v<TextureType,HorizontalPaperLoop<true>>)
                        coverage=texture.ApplyInBatch(coverage,j);
                    else coverage=texture.Apply(coverage);
                }
                if(coverage){
                    const uint32_t color=table[gray];
                    if constexpr(PositivePaper)BrushRow::BlendPositivePaper(dstAlpha+j,dstColor+4*j,coverage,color);
                    else BrushRow::BlendPacked(dstAlpha+j,dstColor+4*j,coverage,FullOpacity?32768u:target,FullOpacity?false:maximum,color);
                }else ++deferredZero;
            }
            if constexpr(!std::is_same_v<TextureType,HorizontalPaperLoop<true>>) if(textured)texture.Next();
        })){
            if constexpr(std::is_same_v<TextureType,HorizontalPaperLoop<true>>)if(textured)texture.AdvanceBatch();
            stats.resident+=16;stats.batched+=16;i+=16;continue;
        }
        int64_t stop=length-i<16?length:i+16;
        for(;i<stop;++i){
            uint32_t coverage=initial,gray=0;
            if(sampler.Next<true>(coverage,gray))++stats.resident;
            else{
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
                if(textured)coverage=texture.Apply(coverage);
                if(coverage){
                    const uint32_t color=Color(table,pair,gray);
                    if constexpr(PositivePaper)BrushRow::BlendPositivePaper(alpha+i,rgb+4*i,coverage,color);
                    else BrushRow::BlendPacked(alpha+i,rgb+4*i,coverage,FullOpacity?32768u:target,FullOpacity?false:maximum,color);
                }else ++deferredZero;
            }
            if(textured)texture.Next();
        }
    }
    sampler.Publish();
    telemetry.deferredZeroPixels+=deferredZero;
}
template<bool FullOpacity=false,class TextureType> inline void RunWithTexture(void* c,int64_t length,BrushRow::Sample native,BrushRow::Stats& stats,
    TextureType& texture,bool textured,uint16_t* alpha,uint8_t* rgb,uint32_t initial,
    uint32_t target,bool maximum,const BrushRow::ColorPair& pair,const uint32_t* table){

    RunTextureImpl<FullOpacity,false>(c,length,native,stats,texture,textured,alpha,rgb,initial,target,maximum,pair,table);
}
// Try owns its Texture on the stack. Its paper phase supplies every live pixel
// address. A caller supplying a Texture to Run can observe its per-pixel cursor.
template<bool RowOwned> inline void RunLocal(void* c,int64_t length,BrushRow::Sample native,BrushRow::Stats& stats,
    BrushRow::Texture& texture,bool textured,uint16_t* alpha,uint8_t* rgb,uint32_t initial,
    uint32_t target,bool maximum,const BrushRow::ColorPair& pair,const uint32_t* table){
    if(textured&&HorizontalPaper::Supports(texture,length)){
        HorizontalPaperLoop<RowOwned> paper(texture);
        if(target==32768 && !maximum)RunTextureImpl<true,true>(c,length,native,stats,paper,true,alpha,rgb,initial,target,maximum,pair,table);
        else RunWithTexture(c,length,native,stats,paper,true,alpha,rgb,initial,target,maximum,pair,table);
        if constexpr(RowOwned){
            texture.u+=uint64_t(length)*texture.du;
            texture.v+=uint64_t(length)*texture.dv;
        }
        if(paper.pixelReads){++telemetry.paperStepRows;telemetry.paperStepPixels+=paper.pixelReads;}
    }else RunWithTexture(c,length,native,stats,texture,textured,alpha,rgb,initial,target,maximum,pair,table);
}
inline void Run(void* c,int64_t length,BrushRow::Sample native,BrushRow::Stats& stats,
    BrushRow::Texture& texture,bool textured,uint16_t* alpha,uint8_t* rgb,uint32_t initial,
    uint32_t target,bool maximum,const BrushRow::ColorPair& pair,const uint32_t* table){
    RunLocal<false>(c,length,native,stats,texture,textured,alpha,rgb,initial,target,maximum,pair,table);
}
// Validation order and output ownership are inherited verbatim from R91.
// No refusal after mutation, no native pointer outlives the synchronous call.
struct CheckedRow { int64_t length; uint32_t first,second; };
inline BrushRow::Refusal CheckRow(void* c,int32_t start,int32_t end,BrushRow::Sample native,
                                     int32_t minimum,CheckedRow& checked){
    using namespace BrushRow;
    const int64_t length=int64_t(end)-start+1;
    if(!c||!native||length<minimum||length>4096)return Refusal::Arguments;
    const uint32_t flags=CtxLoad<uint32_t>(c,0x22c);
    if(!CtxLoad<int32_t>(c,0x1d0)||!(flags&0x10)||(flags&0x20)||Load<int32_t>(c,0x90)||
       CtxLoad<uint32_t>(c,0x1e4)>32768||CtxLoad<uint32_t>(c,0x1e0)>32768)return Refusal::Format;
    if(CtxLoad<int32_t>(c,0x2a0))return Refusal::Prior;
    if(Load<void*>(c,0x158))return Refusal::Mask;
    if(CtxLoad<int32_t>(c,0x268))return Refusal::SpecialColor;
    const uint32_t r0=CtxLoad<uint32_t>(c,0x24c),g0=CtxLoad<uint32_t>(c,0x250),b0=CtxLoad<uint32_t>(c,0x254);
    const uint32_t r1=CtxLoad<uint32_t>(c,0x25c),g1=CtxLoad<uint32_t>(c,0x260),b1=CtxLoad<uint32_t>(c,0x264);
    if((r0|g0|b0|r1|g1|b1)>255)return Refusal::Format;

    checked={length,PackColor(r0,g0,b0),PackColor(r1,g1,b1)};
    return Refusal::None;
}
inline BrushRow::Refusal RunChecked(void* c,int32_t start,int32_t end,int32_t y,BrushRow::Sample native,BrushRow::Stats& stats,const CheckedRow& checked){
    using namespace BrushRow;
    const auto length=checked.length;
    Texture texture;const bool textured=CtxLoad<int32_t>(c,0x1e8)!=0;
    if(textured&&!texture.Init(Load<void*>(c,0x38),start,end,y))return Refusal::Texture;
    const auto* aReader=Load<void*>(c,0x148);const auto* cReader=Load<void*>(c,0x150);
    if(!aReader||!cReader||!Load<void*>(c,0xb8))return Refusal::Output;
    auto* alpha=Load<uint16_t*>(aReader,0x58);auto* rgb=Load<uint8_t*>(cReader,0x60);
    if(!alpha||!rgb)return Refusal::Output;
    const uint32_t initial=CtxLoad<uint32_t>(c,0x1e4),target=CtxLoad<uint32_t>(c,0x1e0);
    const bool maximum=CtxLoad<int32_t>(c,0x1dc)!=0;
    const ColorPair pair(checked.first,checked.second);
    if(pair.first==pair.second){
        BrushRow::Run<true>(c,length,native,stats,texture,textured,alpha,rgb,initial,target,maximum,pair);
        ++telemetry.constantRows;
    }else if(length<16){
        BrushRow::Run<false>(c,length,native,stats,texture,textured,alpha,rgb,initial,target,maximum,pair);
    }else{
        // The immutable table is pinned until the native call returns, even
        // if tile acquisition re-enters on this same thread with other colors.
        auto lease=Local().Acquire(pair,static_cast<uint32_t>(length));
        if(lease.Data()){
            BrushLabLookup::RunLocal<true>(c,length,native,stats,texture,textured,alpha,rgb,initial,target,maximum,pair,lease.Data());
            ++telemetry.lookupRows;telemetry.lookupSpanPixels+=static_cast<uint64_t>(length);
        }else{
            BrushRow::Run<false>(c,length,native,stats,texture,textured,alpha,rgb,initial,target,maximum,pair);++telemetry.coldRows;
        }
    }
    return Refusal::None;
}
inline BrushRow::Refusal Try(void* c,int32_t start,int32_t end,int32_t y,BrushRow::Sample native,BrushRow::Stats& stats){
    CheckedRow checked;
    const auto valid=CheckRow(c,start,end,native,1,checked);
    if(valid!=BrushRow::Refusal::None)return valid;
    return RunChecked(c,start,end,y,native,stats,checked);
}
}
