#define NOMINMAX
#include <windows.h>
#include "GrayLookupRow.h"
#include "OldLookup.h"
#include <array>
#include <cstdio>
#include <cstring>
#include <stdexcept>

static uint32_t randomState=0x8901acf2;
static uint32_t Next(){randomState=randomState*1664525u+1013904223u;return randomState;}
static unsigned long long checked;
static void Equal(uint32_t coverage,uint16_t prior,uint32_t input,unsigned offset){
    alignas(8) std::array<uint8_t,16> a{},b{};
    for(auto& value:a)value=uint8_t(Next()>>24);
    auto* alpha=reinterpret_cast<uint16_t*>(a.data()+4);
    std::memcpy(alpha,&prior,sizeof(prior));b=a;
    BrushRowOld::BlendPacked(alpha,a.data()+offset,coverage,32768,false,input);
    BrushRow::BlendPositivePaper(reinterpret_cast<uint16_t*>(b.data()+4),b.data()+offset,coverage,input);
    if(a!=b)throw std::runtime_error("color, alpha, padding, or overlapping byte differs");
    ++checked;
}
int main(){
    try{
        for(uint32_t coverage=1;coverage<=32768;++coverage){
            const uint32_t color=Next();
            for(uint16_t previous:{uint16_t(0),uint16_t(1),uint16_t(32767),uint16_t(32768),uint16_t(32769),uint16_t(65535)})
                for(unsigned offset:{0u,3u,4u,5u,8u})Equal(coverage,previous,color,offset);
        }
        for(int i=0;i<100000;++i){auto coverage=1u+Next()%32768u;auto prior=uint16_t(Next()>>8);auto color=Next();
            Equal(coverage,prior,color,Next()%10);}
        // Call the unchanged public blend with out-of-domain coverage, including
        // wrapping products, target limits and maximum mode. No fast helper here.
        for(uint32_t coverage:{0u,1u,32768u,32769u,131071u,131072u,0xffffffffu}){
            for(uint32_t target:{0u,1u,32768u,32769u,0xffffffffu})for(bool maximum:{false,true}){
                uint16_t a=32677,b=a;uint32_t x=0x45677821,y=x;
                BrushRowOld::BlendPacked(&a,reinterpret_cast<uint8_t*>(&x),coverage,target,maximum,0xff389ffa);
                BrushRow::BlendPacked(&b,reinterpret_cast<uint8_t*>(&y),coverage,target,maximum,0xff389ffa);
                if(a!=b||x!=y)throw std::runtime_error("fallback changed");
                ++checked;
            }
        }
        std::printf("{\"passed\":true,\"pixel_comparisons\":%llu}\n",checked);
    }catch(const std::exception& e){std::fprintf(stderr,"%s",e.what());return 1;}
}
