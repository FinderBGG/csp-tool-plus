#define NOMINMAX
#include <windows.h>
#include "DrawingKernel.h"
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <new>
#include <stdexcept>
#include <thread>

namespace {
using namespace BrushRow;
void Require(bool ok) { if(!ok)throw std::runtime_error("row admission behavior changed"); }
struct Image {
    alignas(16) std::array<uint8_t,0x300> c{};
    alignas(16) std::array<uint8_t,0x140> reader{};
    alignas(16) std::array<uint8_t,0x80> ar{},cr{};
    std::array<uint16_t,16> alpha{};
    std::array<uint32_t,16> color{};
    std::array<uint8_t,512> tip{};
    void Wire(){
        auto* ctx=c.data();auto* tile=reader.data()+0x38;
        for(auto offset:{0x1d0,0x1dc})Store<uint32_t>(ctx,offset,1);
        Store<uint32_t>(ctx,0x22c,0x10);
        for(auto offset:{0x1e4,0x1e0})Store<uint32_t>(ctx,offset,32768);
        for(auto offset:{0x1fc,0x200})Store<int32_t>(ctx,offset,16);
        for(auto offset:{0x24c,0x250,0x254})Store<uint32_t>(ctx,offset,42);
        for(auto offset:{0x25c,0x260,0x264})Store<uint32_t>(ctx,offset,246);
        for(auto offset:{0x40,0x44})Store<int32_t>(tile,offset,16);
        for(auto offset:{0x5c,0x64})Store<int32_t>(tile,offset,2);
        for(auto offset:{0x60,0x68})Store<int32_t>(tile,offset,32);
        Store<int32_t>(tile,0x58,1);Store<void*>(tile,0x18,tip.data());
        Store<void*>(ctx,0xb8,reader.data());Store<void*>(ctx,0x148,ar.data());
        Store<void*>(ctx,0x150,cr.data());Store<void*>(ar.data(),0x58,alpha.data());
        Store<void*>(cr.data(),0x60,color.data());
        for(size_t i=0;i<tip.size();i+=2){tip[i]=255;tip[i+1]=1;}
    }
    bool Same(const Image& b) const {
        return c==b.c&&reader==b.reader&&ar==b.ar&&cr==b.cr&&alpha==b.alpha&&color==b.color&&tip==b.tip;
    }
};
struct Calls {
    unsigned forwarded=0,sampled=0,nested=0;
    bool legacy=false;
    void* context=nullptr;
};
thread_local Calls seen;
Refusal Forward(void* c,int32_t first,int32_t end,int32_t y,Sample sample,Stats& stats){
    Require(seen.context==c&&first==0&&end==15&&y==3&&sample);
    ++seen.forwarded;
    Store<uint8_t>(c,0x2d0,0xab);stats.nativeSample+=9;
    return Refusal::SpecialColor;
}
Refusal Route(bool legacy,void* c,Sample sample,Stats& stats,bool& admitted){
    if(!legacy)return BrushLabDrawing::Dispatch(Forward,true,true,c,0,15,3,sample,stats,admitted);
    // Exact original order, including both observable writes to the flag.
    admitted=false;
    if(!BrushLabDrawing::Eligible(c,0,15,sample))return Forward(c,0,15,3,sample,stats);
    admitted=true;
    return BrushLabLookup::Try(c,0,15,3,sample,stats);
}
void NeverSample(void*,uint32_t*,uint32_t*) {Require(false);}
void SampleAndNest(void* c,uint32_t* coverage,uint32_t* gray){
    ++seen.sampled;
    if(seen.sampled==1){
        // Writes to the outer endpoints after its native sample starts must
        // not alter the color pair for the already-running row.
        Store<uint32_t>(c,0x24c,199);Store<uint32_t>(c,0x25c,14);
        Image inner{};inner.Wire();Store<uint32_t>(inner.c.data(),0x24c,182);
        bool admitted=false;Stats sub{};
        Require(Route(seen.legacy,inner.c.data(),NeverSample,sub,admitted)==Refusal::None&&admitted);
        Require(sub.resident==16&&sub.nativeSample==0);++seen.nested;
    }
    *coverage=32768;*gray=47;
}
enum class Case { FlagPrior,FlagFormat,FlagColor,AlphaEndpoints,ColorEndpoints,AlphaDescriptor,
    ColorDescriptor,PriorFallback,MaskFallback,FormatFallback,OutputRefusal,TextureRefusal,Nested,Count };
void CheckCase(Case id,bool warm){
    Image f{};f.Wire();
    const auto initial=f;
    Image previous{};Stats previousStats{};Calls previousCalls{};Refusal previousResult{};bool previousFlag=false;
    for(bool legacy:{true,false}){
        f=initial;
        auto* c=f.c.data();
        BrushLabLookup::Local()={};BrushLabLookup::telemetry={};
        if(warm){
            BrushRow::ColorPair key(0x2a2a2a,0xf6f6f6);
            { auto cold=BrushLabLookup::Local().Acquire(key,512);Require(!cold.Data()); }
            { auto hot=BrushLabLookup::Local().Acquire(key,512);Require(hot.Data()!=nullptr); }
        }
        bool separate=false;bool* flag=&separate;auto sampler=NeverSample;
        switch(id){
        case Case::FlagPrior:flag=::new(c+0x2a0)bool(false);break;
        case Case::FlagFormat:flag=::new(c+0x24d)bool(false);break;
        case Case::FlagColor:flag=::new(c+0x24c)bool(false);break;
        case Case::AlphaEndpoints:Store<void*>(f.ar.data(),0x58,c+0x24c);break;
        case Case::ColorEndpoints:Store<void*>(f.cr.data(),0x60,c+0x24c);break;
        case Case::AlphaDescriptor:Store<void*>(f.ar.data(),0x58,f.ar.data()+0x50);break;
        case Case::ColorDescriptor:Store<void*>(f.cr.data(),0x60,f.cr.data()+0x40);break;
        case Case::PriorFallback:Store<uint32_t>(c,0x2a0,1);break;
        case Case::MaskFallback:Store<void*>(c,0x158,c);break;
        case Case::FormatFallback:Store<uint32_t>(c,0x22c,0x30);break;
        case Case::OutputRefusal:Store<void*>(c,0x148,nullptr);break;
        case Case::TextureRefusal:Store<uint32_t>(c,0x1e8,1);break;
        case Case::Nested:sampler=SampleAndNest;Store<void*>(f.reader.data(),0x50,nullptr);break;
        default:Require(false);
        }
        Stats stats{3,4,5};seen={};seen.context=c;seen.legacy=legacy;
        auto result=Route(legacy,c,sampler,stats,*flag);
        if(id==Case::PriorFallback||id==Case::MaskFallback||id==Case::FormatFallback){
            Require(!*flag&&seen.forwarded==1&&seen.sampled==0&&result==Refusal::SpecialColor&&
                Load<uint8_t>(c,0x2d0)==0xab&&stats.nativeSample==13);
        }else{
            Require(*flag&&seen.forwarded==0);
            Refusal expected=Refusal::None;
            if(id==Case::FlagPrior)expected=Refusal::Prior;
            if(id==Case::FlagFormat)expected=Refusal::Format;
            if(id==Case::OutputRefusal)expected=Refusal::Output;
            if(id==Case::TextureRefusal)expected=Refusal::Texture;
            if(result!=expected){
                std::fprintf(stderr,"%s unexpected_refusal actual=%u expected=%u\n",
                    id==Case::FlagPrior?"flag_prior":"other",unsigned(result),unsigned(expected));
                Require(false);
            }
            if(id==Case::Nested)Require(seen.sampled==16&&seen.nested==1&&stats.nativeSample==20);
            else Require(seen.sampled==0);
        }
        if(legacy){previous=f;previousResult=result;previousFlag=*flag;previousStats=stats;previousCalls=seen;}
        else Require(f.Same(previous)&&result==previousResult&&*flag==previousFlag&&
            stats.resident==previousStats.resident&&stats.nativeSample==previousStats.nativeSample&&
            stats.batched==previousStats.batched&&seen.sampled==previousCalls.sampled&&
            seen.nested==previousCalls.nested&&seen.forwarded==previousCalls.forwarded);
    }
}
}
int main(){
    std::atomic<unsigned> passed{},failed{};std::array<std::thread,2> workers;
    for(auto& w:workers)w=std::thread([&]{
        try{
            for(unsigned i=0;i<unsigned(Case::Count);++i)for(bool warm:{false,true}){CheckCase(Case(i),warm);++passed;}
        }catch(const std::exception& err){std::fprintf(stderr,"%s\n",err.what());++failed;}
    });
    for(auto& w:workers)w.join();
    if(failed)return 1;
    std::printf("{\"passed\":%u,\"cases\":%u,\"threads\":2,\"cache_states\":2}\n",passed.load(),unsigned(Case::Count));
}
