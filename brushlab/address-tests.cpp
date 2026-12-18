// Paired synthetic tile buffers. Exercise both row APIs and their published state.
#define main ExistingLookupTests
#include "lookup-tests.cpp"
#undef main
#include "OldLookup.h"
#include <algorithm>
#include <array>
#include <tuple>

struct Shape {
    int left,top,width,height,alphaPitch,grayPitch,pixel,grayPixel,plane;
    bool clamp;
};
struct Route {
    unsigned batches=0,refused=0,singles=0,missing=0;
};
using Result=std::vector<std::array<uint32_t,4>>;
static uint32_t Fixed(int origin,int within,unsigned fraction){
    return (uint32_t(origin)+uint32_t(within))*32768u+fraction;
}
static void Setup(Fixture& f,const Shape& t,bool reverse,unsigned seed){
    using BrushSampling::Store;
    auto* c=f.ctx.data();auto* k=f.reader.data()+0x38;
    const size_t aBytes=size_t(t.height-1)*t.alphaPitch+size_t(t.width-1)*t.pixel+1;
    const size_t gBytes=size_t(t.plane)+size_t(t.height-1)*t.grayPitch+size_t(t.width-1)*t.grayPixel+1;
    f.source.resize((std::max)(aBytes,gBytes));
    for(size_t i=0;i<f.source.size();++i)f.source[i]=uint8_t(((i*13+seed)%7)?(i*31+seed)%256:0);
    f.Wire();
    Store<int>(k,0x38,t.left);Store<int>(k,0x3c,t.top);Store<int>(k,0x40,t.left+t.width);Store<int>(k,0x44,t.top+t.height);
    Store<int>(k,0x64,t.pixel);Store<int>(k,0x5c,t.grayPixel);Store<int>(k,0x68,t.alphaPitch);Store<int>(k,0x60,t.grayPitch);
    Store<int>(k,0x58,t.plane);Store<uint8_t*>(k,0x20,f.source.data());Store<uint8_t*>(k,0x28,f.source.data()+t.plane);
    Store<int>(c,0x230,t.clamp);Store<int>(c,0x234,t.clamp);Store<int>(c,0x1fc,t.width);Store<int>(c,0x200,t.height);
    const int d=reverse?-1:1;
    int sx=d*int(seed%7681),sy=d*int(seed%3541);
    if(seed%8==0)sx=0;
    if(seed%9==0)sy=0;
    if(seed%13==1)sx=d*17000;
    if(seed%17==1)sx=INT32_MAX;
    if(seed%19==1)sy=INT32_MIN;
    for(unsigned lane=0;lane<2;++lane){
        unsigned b=lane?0x21c:0x20c;
        const int cx=seed%7==3?int(t.width)-1:(seed%7==4?0:t.width/2);
        const int cy=seed%5==3?int(t.height)-1:(seed%5==4?0:t.height/2);
        Store<uint32_t>(c,b,Fixed(t.left,cx,((seed+lane)*413)%32768));
        Store<uint32_t>(c,b+4,Fixed(t.top,cy,((seed+lane)*1009)%32768));
        Store<uint32_t>(c,b+8,uint32_t(sx)+lane*(seed%3));
        Store<uint32_t>(c,b+12,uint32_t(sy)-lane*(seed%2));
    }
}
template<class Sampler,bool Gray>
static Result Sample(Fixture& f,const Shape& t,unsigned seed,bool prepare,Route& routes){
    using BrushSampling::Load;
    Sampler s;s.Read(f.ctx.data(),prepare);
    Result result;
    auto write=[&](unsigned id,uint32_t a,uint32_t g){
        // Write through the same bytes used as upcoming samples. The paired
        // runs must also agree on these intermediate reads and not just the sum.
        const size_t target=(uint64_t(id)*13+seed) % f.source.size();
        const auto prior=f.source[target];f.source[target]=uint8_t(a^g^id);
        result.push_back({id,a,g,prior});
    };
    for(unsigned block=0;block<3;++block){
        const uint32_t initial=(seed*313+block)%32769;
        if(s.template Batch<Gray>(initial,[&](unsigned j,uint32_t a,uint32_t g){write(block*16+j,a,g);})){
            ++routes.batches;
        }else{
            ++routes.refused;
            for(unsigned j=0;j<16;++j){
                uint32_t a=initial,g=71;
                if(s.template Next<Gray>(a,g)){++routes.singles;write(block*16+j,a,g);}
                else{++routes.missing;result.push_back({0xffffffffu,block,j,a});}
            }
        }
        // Single at an otherwise batchable coordinate, including after a
        // successful sixteen-pixel run. Publish/reload exercises cursor handoff.
        uint32_t a=initial,g=0;
        if(s.template Next<Gray>(a,g)){++routes.singles;write(64+block,a,g);}
        else ++routes.missing;
        s.Publish();
        const auto* c=f.ctx.data();const auto* k=f.reader.data()+0x38;
        result.push_back({Load<uint32_t>(c,0x20c),Load<uint32_t>(c,0x210),Load<uint32_t>(c,0x21c),Load<uint32_t>(c,0x220)});
        result.push_back({Load<uint32_t>(k,8),Load<uint32_t>(k,12),
            uint32_t(Load<uint8_t*>(k,0x20)-f.source.data()),uint32_t(Load<uint8_t*>(k,0x28)-f.source.data())});
        s.Read(f.ctx.data(),prepare);
    }
    return result;
}
int main(){try{
    const Shape shapes[]={
        {0,0,37,23,74,74,2,2,1,false},{-95,-115,71,41,284,284,4,4,3,false},
        {-65540,-65538,13,9,33,33,2,2,1,false},{65527,65522,10,18,32,32,2,2,1,false},
        {-2048,-1,4096,3,32767,32767,4,4,13,false},{0,0,32,21,128,192,2,4,6144,false},
        {-7,-5,40,31,112,112,2,2,7,true},{0,0,4,3,32768,32768,2,2,1,false}};
    unsigned cases=0;Route sum{};
    for(const auto& shape:shapes)for(unsigned seed=0;seed<96;++seed)
    for(bool reverse:{false,true})for(bool prepare:{false,true})for(bool gray:{false,true}){
        Fixture old(64);Setup(old,shape,reverse,seed);Fixture now=old;now.Wire();
        auto* k=now.reader.data()+0x38;
        BrushSampling::Store<uint8_t*>(k,0x20,now.source.data());BrushSampling::Store<uint8_t*>(k,0x28,now.source.data()+shape.plane);
        Route a{},b{};
        const auto first=gray?Sample<BrushRowOld::Sampler,true>(old,shape,seed,prepare,a):Sample<BrushRowOld::Sampler,false>(old,shape,seed,prepare,a);
        const auto second=gray?Sample<BrushRow::Sampler,true>(now,shape,seed,prepare,b):Sample<BrushRow::Sampler,false>(now,shape,seed,prepare,b);
        Check(first==second && old.source==now.source,"tap output, published state or aliased data changed");
        Check(std::tie(a.batches,a.refused,a.singles,a.missing)==std::tie(b.batches,b.refused,b.singles,b.missing),"route changed");
        sum.batches+=a.batches;sum.refused+=a.refused;sum.singles+=a.singles;sum.missing+=a.missing;++cases;
    }
    Check(sum.batches && sum.refused && sum.singles && sum.missing,"missing route coverage");
    std::cout<<"{\"passed\":true,\"cases\":"<<cases<<",\"batches\":"<<sum.batches<<",\"refused\":"<<sum.refused
             <<",\"singles\":"<<sum.singles<<",\"missing\":"<<sum.missing<<"}";return 0;
}catch(const std::exception& e){std::cerr<<e.what();return 1;}}
