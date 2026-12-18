#include "BrushPerformance.h"
#include "BrushHostAddressProfile.h"
#include "BrushSamplingKernel.h"
#include "BrushRowKernel.h"
#include "BrushNativeProfile.h"
#include "BrushGpuShadow.h"
#include "BrushGpuBatch.h"
#include "CspModBrushBridgeInternal.h"
#include "ChannelAProfileRuntime.h"
#include <atomic>
#include <cstring>
#include <mutex>

namespace BrushPerformance {
namespace {
using Sample=void(*)(void*,uint32_t*,uint32_t*);
using Row=void(*)(void*,int32_t,int32_t,int32_t);
Sample original=nullptr;
Row originalRow=nullptr;
bool available=false;
std::atomic<bool> enabled{false};
std::atomic<uint64_t> hitTotal{0},missTotal{0},disabledTotal{0};
std::atomic<uint64_t> batchPixelTotal{0};
constexpr unsigned refusalCount=static_cast<unsigned>(BrushRow::Refusal::Count);
std::atomic<uint64_t> rowHitTotal{0},rowDisabledTotal{0},rowRefusals[refusalCount]{};
struct Counts {
    uint32_t hit=0,miss=0,disabled=0,total=0,rowHit=0,rowDisabled=0,batchPixels=0;
    uint32_t refused[refusalCount]{};
};
thread_local Counts counts;
void Flush(){
    hitTotal.fetch_add(counts.hit,std::memory_order_relaxed);
    missTotal.fetch_add(counts.miss,std::memory_order_relaxed);
    disabledTotal.fetch_add(counts.disabled,std::memory_order_relaxed);
    rowHitTotal.fetch_add(counts.rowHit,std::memory_order_relaxed);
    rowDisabledTotal.fetch_add(counts.rowDisabled,std::memory_order_relaxed);
    batchPixelTotal.fetch_add(counts.batchPixels,std::memory_order_relaxed);
    for(unsigned i=1;i<refusalCount;++i)rowRefusals[i].fetch_add(counts.refused[i],std::memory_order_relaxed);
    counts={};
}
void HookSample(void* context,uint32_t* coverage,uint32_t* gray){
    if(enabled.load(std::memory_order_relaxed)){
        if(BrushSampling::TrySample(context,coverage,gray))++counts.hit;
        else {++counts.miss;original(context,coverage,gray);}
    } else {++counts.disabled;original(context,coverage,gray);}
    // No clocks, I/O, allocation or per-pixel shared atomic increments.
    if(++counts.total>=2048)Flush();
}
void RunRow(void* context,int32_t start,int32_t end,int32_t y){
    if(enabled.load(std::memory_order_relaxed)){
        BrushRow::Stats stats;
        const auto hook=CspModBrushBridgeImpl::GetRowTryHook();
        const auto reason=hook
            ? static_cast<BrushRow::Refusal>(hook(&CspModBrushBridgeImpl::DefaultRowTry,context,start,end,y,original,&stats))
            : BrushRow::Try(context,start,end,y,original,stats);
        if(reason==BrushRow::Refusal::None){
            ++counts.rowHit;counts.hit+=stats.resident;counts.miss+=stats.nativeSample;
            counts.batchPixels+=stats.batched;
            counts.total+=stats.resident+stats.nativeSample;
            if(counts.total>=2048)Flush();
            return;
        }
        ++counts.refused[static_cast<unsigned>(reason)];
    }else ++counts.rowDisabled;
    // Unsupported rows run intact. Their grayscale leaf can still use R51.
    originalRow(context,start,end,y);
}
void HookRow(void* context,int32_t start,int32_t end,int32_t y){
    if(BrushGpuBatch::participating&&BrushGpuBatch::TryRow(context,start,end,y,original))return;
    if(BrushGpuShadow::observing){
        BrushGpuShadow::Row shadow(context,start,end,y);
        RunRow(context,start,end,y);
    }else RunRow(context,start,end,y);
}
}
bool Available(){return available;}
bool IsEnabled(){return enabled.load(std::memory_order_relaxed);}
void Enable(){if(available)enabled.store(true,std::memory_order_relaxed);}
void Disable(){enabled.store(false,std::memory_order_relaxed);}
void Init(){
    available=false;enabled.store(false,std::memory_order_relaxed);
    const bool useProfileV2=!ChannelAClean::IsCsp515()&&ChannelAClean::ProfileCache::Instance().HasVerifiedBrushLab();
    if(!ChannelAClean::IsCsp515()&&!useProfileV2)return;
    BrushSampling::SetUdm405ContextLayout(ChannelAClean::IsUdm());
    const auto base=CspPlus::CspPlusHooks::GetBaseAddr();
    uintptr_t sampleTipRva=BrushHostProfile::Brush::SampleTip;
    uintptr_t fillRowRva=BrushHostProfile::Brush::FillRow;
    if(useProfileV2){
        auto& session=ChannelAClean::ProfileCache::Instance();
        if(!session.HasVerifiedBrushLab())return;
        sampleTipRva=session.LookupBrushLabRva("Brush.SampleTip");
        fillRowRva=session.LookupBrushLabRva("Brush.FillRow");
        if(!sampleTipRva||!fillRowRva){
            CspPlus::CspPlusHost::Logf("BrushPerf","Brush row optimization unavailable: Profile v2 missing Brush.SampleTip/FillRow; native path retained");
            return;
        }
    }else{
        for(const auto& guard:BrushNativeProfile::guards){
            uint8_t bytes[1024];
            if(guard.size>sizeof(bytes)||!ChannelAClean::SafeRead(base+guard.rva,bytes,guard.size)||
               std::memcmp(bytes,guard.bytes,guard.size)!=0){
                CspPlus::CspPlusHost::Logf("BrushPerf","Brush row optimization unavailable: native body differs at RVA %llx; native path retained",static_cast<unsigned long long>(guard.rva));
                return;
            }
        }
    }
    if(!CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(base+sampleTipRva),reinterpret_cast<void*>(HookSample),reinterpret_cast<void**>(&original)))return;
    if(!CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(base+fillRowRva),reinterpret_cast<void*>(HookRow),reinterpret_cast<void**>(&originalRow)))return;
    available=true;
    CspPlus::CspPlusHost::Logf("BrushPerf","Brush resident sampling initialized: %s four-sample grayscale path; native quality, coverage and stepping retained",ChannelAClean::HostDisplayName().c_str());
    CspPlus::CspPlusHost::Logf("BrushPerf","Brush fused row initialized: %s grayscale/color/texture-mode-4/blend; native fallback on excluded rows and tile transitions",ChannelAClean::HostDisplayName().c_str());
    CspPlus::CspPlusHost::Logf("BrushPerf","Brush SIMD row initialized: SSE2 four-point coordinates and RGB interpolation; fixed paper-row coordinates reused; integer output unchanged");
    CspPlus::CspPlusHost::Logf("BrushPerf","Brush 16-pixel batching initialized: shared resident bounds and SSE2 offsets; sequential fresh source reads and output commits; exact native fallback");
}
void Report(){
    BrushGpuBatch::Report();
    Flush();
    static std::mutex reportLock;
    std::lock_guard<std::mutex> guard(reportLock);
    const auto hit=hitTotal.load(std::memory_order_relaxed),miss=missTotal.load(std::memory_order_relaxed),off=disabledTotal.load(std::memory_order_relaxed);
    const auto rows=rowHitTotal.load(std::memory_order_relaxed),rowOff=rowDisabledTotal.load(std::memory_order_relaxed);
    uint64_t refused[refusalCount]{},allRefused=0;
    for(unsigned i=1;i<refusalCount;++i){refused[i]=rowRefusals[i].load(std::memory_order_relaxed);allRefused+=refused[i];}
    static uint64_t reportedHit=0,reportedMiss=0,reportedOff=0,reportedRows=0,reportedRowOff=0,reportedRefused=0;
    if(hit==reportedHit&&miss==reportedMiss&&off==reportedOff&&rows==reportedRows&&rowOff==reportedRowOff&&allRefused==reportedRefused)return;
    reportedHit=hit;reportedMiss=miss;reportedOff=off;
    reportedRows=rows;reportedRowOff=rowOff;reportedRefused=allRefused;
    CspPlus::CspPlusHost::Logf("BrushPerf","Brush resident sampling totals: fast=%llu native_fallback=%llu disabled_native=%llu enabled=%d; per-worker unflushed tail <=2047 calls",
        static_cast<unsigned long long>(hit),static_cast<unsigned long long>(miss),static_cast<unsigned long long>(off),IsEnabled());
    CspPlus::CspPlusHost::Logf("BrushPerf","Brush fused row totals: fast=%llu disabled=%llu native=%llu [args=%llu format=%llu prior=%llu mask=%llu special_color=%llu texture=%llu output=%llu]",
        static_cast<unsigned long long>(rows),static_cast<unsigned long long>(rowOff),static_cast<unsigned long long>(allRefused),
        static_cast<unsigned long long>(refused[1]),static_cast<unsigned long long>(refused[2]),static_cast<unsigned long long>(refused[3]),
        static_cast<unsigned long long>(refused[4]),static_cast<unsigned long long>(refused[5]),static_cast<unsigned long long>(refused[6]),static_cast<unsigned long long>(refused[7]));
    CspPlus::CspPlusHost::Logf("BrushPerf","Brush batch totals: pixels=%llu; subset of resident fast samples; coverage counter only",
        static_cast<unsigned long long>(batchPixelTotal.load(std::memory_order_relaxed)));
}
}
namespace CspModBrushBridgeImpl {
unsigned DefaultRowTry(void* context,int32_t start,int32_t end,int32_t y,CspModRowSampleFn sample,void* stats){
    return static_cast<unsigned>(BrushRow::Try(context,start,end,y,sample,*static_cast<BrushRow::Stats*>(stats)));
}
}
