#define NOMINMAX
#include <windows.h>
#include "GrayLookupRow.h"
#include <atomic>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>
using namespace BrushLabLookup;
static uint64_t assertions=0;
static void Check(bool ok,const char* why){++assertions;if(!ok)throw std::runtime_error(why);}
static void Pin(Cache& cache,unsigned depth,bool throwing){
    if(depth==Cache::Slots){
        auto refused=cache.Acquire(BrushRow::ColorPair(0x123456,0x654321),512);
        Check(!refused.Data()&&cache.pinnedRefusals==1,"active table replaced");
        if(throwing)throw 91;
        return;
    }
    BrushRow::ColorPair pair(0x112200+depth,0xeeee00+depth);
    {auto warm=cache.Acquire(pair,512);Check(!warm.Data(),"new pair built immediately");}
    auto pinned=cache.Acquire(pair,512);Check(pinned.Data()!=nullptr,"repeated pair not prepared");
    auto before=*pinned.Data();
    {auto nested=cache.Acquire(pair,512);Check(nested.Data()==pinned.Data()&&pinned.entry->pins==2,"same-key nested lease");}
    Pin(cache,depth+1,throwing);Check(*pinned.Data()==before&&pinned.entry->pins==1,"reentrant table changed");
}
static uint32_t randomState=0x515592;
static uint32_t Random(){randomState=randomState*1664525u+1013904223u;return randomState;}
struct Fixture {
    std::array<uint8_t,0x300> ctx{};std::array<uint8_t,0x140> reader{};std::array<uint8_t,0x80> ar{},cr{};std::array<uint8_t,0xa0> texture{};
    std::vector<uint8_t> source,paper,rgb;std::vector<uint16_t> alpha;
    Fixture(int n):source(2*65536),paper(16384),rgb(n*4),alpha(n){
        using BrushRow::Store;
        for(auto& p:source)p=uint8_t(Random()>>24);for(auto& p:paper)p=uint8_t(Random()>>24);
        for(auto& p:rgb)p=uint8_t(Random()>>24);for(auto& p:alpha)p=uint16_t(Random());
        Store<int32_t>(ctx.data(),0x1d0,1);Store<uint32_t>(ctx.data(),0x22c,0x10);
        for(auto offset:{0x1fc,0x200})Store<int32_t>(ctx.data(),offset,256);
        for(auto offset:{0x1e4,0x1e0})Store<uint32_t>(ctx.data(),offset,32768);
        for(auto offset:{0x20c,0x21c})Store<int32_t>(ctx.data(),offset,80<<15);
        Store<int32_t>(ctx.data(),0x210,100<<15);Store<int32_t>(ctx.data(),0x220,101<<15);
        for(auto offset:{0x214,0x224})Store<int32_t>(ctx.data(),offset,4096);
        for(auto offset:{0x24c,0x250,0x254,0x25c,0x260,0x264})Store<uint32_t>(ctx.data(),offset,Random()>>24);
        for(auto offset:{0x40,0x44,0x60,0x68})Store<int32_t>(reader.data()+0x38,offset,256);
        for(auto offset:{0x5c,0x64})Store<int32_t>(reader.data()+0x38,offset,1);
        Store<int32_t>(reader.data()+0x38,0x58,65536);
        Store<int32_t>(texture.data(),0x48,4);Store<int32_t>(texture.data(),0x4c,256);
        for(auto offset:{0x70,0x74,0x78})Store<int32_t>(texture.data(),offset,128);
        Store<uint64_t>(texture.data(),0x60,uint64_t(1)<<32);
    }
    void Wire(){using BrushRow::Store;
        Store<void*>(ctx.data(),0xb8,reader.data());Store<void*>(ctx.data(),0x148,ar.data());Store<void*>(ctx.data(),0x150,cr.data());Store<void*>(ctx.data(),0x38,texture.data());
        Store<void*>(ar.data(),0x58,alpha.data());Store<void*>(cr.data(),0x60,rgb.data());Store<void*>(reader.data(),0x50,source.data());Store<void*>(texture.data(),0x40,paper.data());
    }
    void Normalize(){using BrushRow::Load;using BrushRow::Store;
        for(auto off:{0x38,0xb8,0x148,0x150})Store<uint64_t>(ctx.data(),off,0);
        for(auto off:{0x50,0x58,0x60})Store<uint64_t>(reader.data(),off,Load<uint64_t>(reader.data(),off)-reinterpret_cast<uintptr_t>(source.data()));
    }
};
static void UnexpectedNative(void*,uint32_t*,uint32_t*){throw std::runtime_error("resident fixture delegated");}
int main(){try{
    for(uint32_t a=0;a<256;++a)for(uint32_t b=0;b<256;++b){
        Cache cache;const uint32_t ar=255-a,ag=(a*73)&255,br=(b*107)&255,bg=255-b;
        BrushRow::ColorPair pair(BrushRow::PackColor(ar,ag,a),BrushRow::PackColor(br,bg,b));
        {auto warm=cache.Acquire(pair,512);Check(!warm.Data(),"cold table");}
        auto lease=cache.Acquire(pair,512);Check(lease.Data()!=nullptr,"warm table");
        for(uint32_t g=0;g<256;++g){
            const uint32_t w=(g*257u+1u)>>1,iw=32768-w;
            const auto expected=BrushRow::PackColor((iw*ar+w*br+16384)>>15,(iw*ag+w*bg+16384)>>15,(iw*a+w*b+16384)>>15);
            Check(Color(lease.Data(),pair,g)==expected,"color lookup rounding differs");
        }
        for(uint32_t g:{256u,65535u,0xffffffffu})Check(Color(lease.Data(),pair,g)==pair.Apply((g*257u+1u)>>1),"out-of-range gray changed");
    }
    for(bool throwing:{false,true}){
        Cache cache;bool caught=false;try{Pin(cache,0,throwing);}catch(int n){caught=n==91;}
        Check(caught==throwing,"exception propagation");for(auto& e:cache.entries)Check(!e.pins,"lease leaked after return/exception");
    }
    {Cache cache;BrushRow::ColorPair a(1,2),b(1,3),c(3,2);
        {auto warm=cache.Acquire(a,256);Check(!warm.Data(),"cold");}
        auto held=cache.Acquire(a,256);Check(held.Data()!=nullptr,"warm pixels");
        for(const auto& pair:{b,c}){auto miss=cache.Acquire(pair,256);Check(!miss.Data(),"partial key collision");}
        Check(cache.builds==1&&cache.misses==3,"key accounting");
    }
    std::atomic<bool> good{true};std::array<uintptr_t,4> addresses{};std::vector<std::thread> threads;
    for(unsigned id=0;id<4;++id)threads.emplace_back([&,id]{
        auto& cache=Local();addresses[id]=reinterpret_cast<uintptr_t>(&cache);
        for(uint32_t i=0;i<1000;++i){BrushRow::ColorPair p(i+id*65536,0xffffff-id);{auto warm=cache.Acquire(p,512);}
            auto l=cache.Acquire(p,512);if(!l.Data()||l.Data()[127]!=p.Apply((127*257u+1)>>1))good=false;}
    });for(auto& thread:threads)thread.join();Check(good,"thread-local table result");
    for(unsigned a=0;a<4;++a)for(unsigned b=a+1;b<4;++b)Check(addresses[a]!=addresses[b],"table shared across active threads");
    for(unsigned i=0;i<800;++i){
        int length=1+int(Random()%256);Fixture original(length);using BrushRow::Store;
        Store<int32_t>(original.ctx.data(),0x1dc,i%2);Store<int32_t>(original.ctx.data(),0x1e8,(i/2)%2);
        Store<uint32_t>(original.ctx.data(),0x1e4,Random()%32769);Store<uint32_t>(original.ctx.data(),0x1e0,Random()%32769);
        for(auto off:{0x214,0x218,0x224,0x228})Store<int32_t>(original.ctx.data(),off,int(Random()%8193)-4096);
        if(i%7==0)for(auto pair:{std::pair<int,int>{0x24c,0x25c},{0x250,0x260},{0x254,0x264}})
            Store<uint32_t>(original.ctx.data(),pair.second,BrushRow::Load<uint32_t>(original.ctx.data(),pair.first));
        if(i%11==0)memset(original.source.data(),0,65536);
        // Repeat to exercise the warm path; each run starts with identical
        // unsaturated output and a fresh sampling cursor.
        for(unsigned repeat=0;repeat<4;++repeat){Fixture base=original,fast=original;base.Wire();fast.Wire();BrushRow::Stats bs,fs;
            Check(BrushRow::Try(base.ctx.data(),0,length-1,31,UnexpectedNative,bs)==BrushLabLookup::Try(fast.ctx.data(),0,length-1,31,UnexpectedNative,fs),"row refusal changed");
            Check(base.alpha==fast.alpha&&base.rgb==fast.rgb,"row pixels differ");
            Check(base.source==fast.source&&base.paper==fast.paper,"source changed");base.Normalize();fast.Normalize();
            Check(base.ctx==fast.ctx&&base.reader==fast.reader,"cursor differs");Check(!memcmp(&bs,&fs,sizeof bs),"stats differ");
        }
    }
    std::cout<<"{\"passed\":true,\"assertions\":"<<assertions<<",\"rows\":3200,\"color_values\":16777216,\"host_process_access\":false}";return 0;
}catch(const std::exception& e){std::cerr<<e.what();return 1;}}
