#define NOMINMAX
#include <windows.h>
#include "GrayLookupRow.h"
extern "C" __declspec(dllexport) unsigned TryRow(void* c,int32_t start,int32_t end,int32_t y,BrushRow::Sample fn,uint64_t* stats){
    BrushRow::Stats s;auto result=BrushLabLookup::Try(c,start,end,y,fn,s);
    if(stats){stats[0]=s.resident;stats[1]=s.nativeSample;stats[2]=s.batched;}
    return static_cast<unsigned>(result);
}
extern "C" __declspec(dllexport) int Reset(){
    auto& cache=BrushLabLookup::Local();for(const auto& e:cache.entries)if(e.pins)return 0;
    cache=BrushLabLookup::Cache{};return 1;
}
extern "C" __declspec(dllexport) void Counts(uint64_t* out){
    const auto& c=BrushLabLookup::Local();out[0]=c.hits;out[1]=c.misses;out[2]=c.builds;out[3]=c.pinnedRefusals;
}
extern "C" __declspec(dllexport) uint64_t Bench(void* c,int32_t length,BrushRow::Sample sample,int mode,int count,int churn){
    using namespace BrushRow;if(length<1||length>4096)return UINT64_MAX;
    uint8_t stepping[0x24];memcpy(stepping,static_cast<uint8_t*>(c)+0x20c,sizeof stepping);
    auto* ap=Load<uint16_t*>(Load<void*>(c,0x148),0x58);auto* cp=Load<uint8_t*>(Load<void*>(c,0x150),0x60);
    uint16_t beforeAlpha[4096];uint8_t beforeRgb[4096*4];memcpy(beforeAlpha,ap,length*2);memcpy(beforeRgb,cp,length*4);
    const auto red=Load<uint32_t>(c,0x24c);uint64_t check=0;
    for(int i=0;i<count;++i){
        memcpy(static_cast<uint8_t*>(c)+0x20c,stepping,sizeof stepping);memcpy(ap,beforeAlpha,length*2);memcpy(cp,beforeRgb,length*4);
        if(churn)Store<uint32_t>(c,0x24c,(red+unsigned(i)%unsigned(churn))&255);
        Stats stats;
        auto result=mode?BrushLabLookup::Try(c,0,length-1,31,sample,stats):BrushRow::Try(c,0,length-1,31,sample,stats);
        if(result!=Refusal::None)return UINT64_MAX;check+=ap[i%length]+cp[(i%length)*4];
    }
    Store<uint32_t>(c,0x24c,red);return check;
}
