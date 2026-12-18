#define NOMINMAX
#include <windows.h>
#include <atomic>
#include <intrin.h>
#include <cstdio>
#include "StageCost.h"
#include "DrawingKernel.h"
#include "DrawingProfile.h"
#include <MinHook.h>
namespace Private {
#include "DrawingRuntime.inc"
}
extern "C" __declspec(dllexport) int InstallDrawing(uintptr_t base){
    if(MH_Initialize()!=MH_OK)return 0;return Private::Drawing::Install(base)?1:0;
}
extern "C" __declspec(dllexport) void DrawingMode(int on){Private::Drawing::mode.store(on!=0,std::memory_order_release);Private::Drawing::Flush();}
extern "C" __declspec(dllexport) void DrawingCounts(uint64_t* values){
    auto& d=Private::Drawing::local;(void)d;Private::Drawing::Flush();
    values[0]=Private::Drawing::calls.load();values[1]=Private::Drawing::candidates.load();values[2]=Private::Drawing::accepted.load();
    values[3]=Private::Drawing::resident.load();values[4]=Private::Drawing::native.load();values[5]=Private::Drawing::batched.load();
}
extern "C" __declspec(dllexport) int VerifyDrawing(uintptr_t base){return BrushLabDrawingProfile::Verify(base)?1:0;}
extern "C" __declspec(dllexport) int VerifyOwned(){return Private::Drawing::Owned()?1:0;}
extern "C" __declspec(dllexport) unsigned DirectDispatch(BrushLabDrawing::Function original,int mode,int caller,void* c,int32_t x,int32_t end,int32_t y,BrushRow::Sample sample,BrushRow::Stats* stats,int* selected){
    bool used=false;const auto r=BrushLabDrawing::Dispatch(original,mode!=0,caller!=0,c,x,end,y,sample,*stats,used);*selected=used?1:0;return static_cast<unsigned>(r);
}
static uint64_t gpuCalls=0,shadowBegins=0,shadowEnds=0;
extern "C" __declspec(dllexport) bool GpuHandled(void*,int32_t,int32_t,int32_t,BrushRow::Sample){++gpuCalls;return true;}
extern "C" __declspec(dllexport) void ShadowBegin(void*,void*,int32_t,int32_t,int32_t){++shadowBegins;}
extern "C" __declspec(dllexport) void ShadowEnd(void*){++shadowEnds;}
extern "C" __declspec(dllexport) void BranchCounts(uint64_t* values){values[0]=gpuCalls;values[1]=shadowBegins;values[2]=shadowEnds;}
using Row=void(*)(void*,int32_t,int32_t,int32_t);
extern "C" __declspec(dllexport) uint64_t BenchMain(Row row,void* ctx,int32_t length,int repetitions){
    if(length<1||length>4096)return UINT64_MAX;
    uint8_t stepping[0x24];memcpy(stepping,static_cast<uint8_t*>(ctx)+0x20c,sizeof stepping);
    auto* ar=BrushRow::Load<void*>(ctx,0x148);auto* cr=BrushRow::Load<void*>(ctx,0x150);
    auto* ap=BrushRow::Load<uint16_t*>(ar,0x58);auto* cp=BrushRow::Load<uint8_t*>(cr,0x60);
    uint16_t beforeAlpha[4096];uint8_t beforeRgb[4096*4];memcpy(beforeAlpha,ap,length*2);memcpy(beforeRgb,cp,length*4);
    uint64_t check=0;
    for(int i=0;i<repetitions;++i){
        memcpy(static_cast<uint8_t*>(ctx)+0x20c,stepping,sizeof stepping);
        memcpy(ap,beforeAlpha,length*2);memcpy(cp,beforeRgb,length*4);
        row(ctx,0,length-1,31);check+=ap[i%length];
    }
    return check;
}

extern "C" __declspec(dllexport) void LookupCounts(uint64_t* out){
    Private::Drawing::Flush();out[0]=Private::Drawing::lookupRows.load();out[1]=Private::Drawing::lookupSpanPixels.load();
    out[2]=Private::Drawing::constantRows.load();out[3]=Private::Drawing::coldRows.load();out[4]=Private::Drawing::cacheBuilds.load();
}
extern "C" __declspec(dllexport) int WriteDrawing(const wchar_t* path){
    FILE* f=nullptr;if(_wfopen_s(&f,path,L"wx")||!f)return 0;Private::Drawing::Flush();fprintf(f,"{");Private::Drawing::Write(f);fprintf(f,"\"complete\":true}");return fclose(f)==0;
}
