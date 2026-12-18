// Included inside BrushLabRuntime's private namespace, after identity helpers.
namespace Drawing {
BrushLabDrawing::Function original=nullptr;
CspModDefaultRowTryFn bridgeDefaultRowTry=nullptr;
bool (*bridgeIsOwned)(uint32_t,const void*) noexcept = nullptr;
bool bridgeMode=false;
std::atomic<bool> mode{false};
uintptr_t base=0;
std::atomic<bool> installed{false};bool attempted=false;
BrushRow::Refusal CallBridgeDefaultRowTry(void* c,int32_t start,int32_t end,int32_t y,BrushRow::Sample sample,BrushRow::Stats& stats) {
    return static_cast<BrushRow::Refusal>(bridgeDefaultRowTry(c,start,end,y,sample,&stats));
}
struct Counts {uint64_t calls=0,candidates=0,accepted=0,resident=0,native=0,batched=0;};
thread_local Counts local;
std::atomic<uint64_t> calls{0},candidates{0},accepted{0},resident{0},native{0},batched{0};
std::atomic<uint64_t> lookupRows{0},lookupSpanPixels{0},constantRows{0},coldRows{0},cacheHits{0},cacheMisses{0},cacheBuilds{0},cacheBusy{0};
std::atomic<uint64_t> paperStepRows{0},paperStepPixels{0},deferredZeroPixels{0};
std::array<std::atomic<uint64_t>,static_cast<unsigned>(BrushRow::Refusal::Count)> refusals{};
thread_local std::array<uint64_t,static_cast<unsigned>(BrushRow::Refusal::Count)> localRefusals{};
void Flush()noexcept {
    if(!local.calls)return;
    calls.fetch_add(local.calls,std::memory_order_relaxed);candidates.fetch_add(local.candidates,std::memory_order_relaxed);
    accepted.fetch_add(local.accepted,std::memory_order_relaxed);resident.fetch_add(local.resident,std::memory_order_relaxed);
    native.fetch_add(local.native,std::memory_order_relaxed);batched.fetch_add(local.batched,std::memory_order_relaxed);local={};
    auto& usage=BrushLabLookup::telemetry;lookupRows.fetch_add(usage.lookupRows,std::memory_order_relaxed);lookupSpanPixels.fetch_add(usage.lookupSpanPixels,std::memory_order_relaxed);
    paperStepRows.fetch_add(usage.paperStepRows,std::memory_order_relaxed);
    paperStepPixels.fetch_add(usage.paperStepPixels,std::memory_order_relaxed);
    deferredZeroPixels.fetch_add(usage.deferredZeroPixels,std::memory_order_relaxed);
    constantRows.fetch_add(usage.constantRows,std::memory_order_relaxed);coldRows.fetch_add(usage.coldRows,std::memory_order_relaxed);usage={};
    auto& cache=BrushLabLookup::Local();cacheHits.fetch_add(cache.hits,std::memory_order_relaxed);cacheMisses.fetch_add(cache.misses,std::memory_order_relaxed);
    cacheBuilds.fetch_add(cache.builds,std::memory_order_relaxed);cacheBusy.fetch_add(cache.pinnedRefusals,std::memory_order_relaxed);
    cache.hits=cache.misses=cache.builds=cache.pinnedRefusals=0;
    for(unsigned i=1;i<localRefusals.size();++i){refusals[i].fetch_add(localRefusals[i],std::memory_order_relaxed);localRefusals[i]=0;}
}
__declspec(noinline) BrushRow::Refusal Hook(void* c,int32_t start,int32_t end,int32_t y,
    BrushRow::Sample sample,BrushRow::Stats& stats) {
    // OFF adds only the mode load and a tail call; it never reads native state.
    if(!mode.load(std::memory_order_acquire)&&!BrushLabStageCost::Active())return original(c,start,end,y,sample,stats);
    const bool caller=reinterpret_cast<uintptr_t>(_ReturnAddress())==base+BrushLabDrawingProfile::CallerReturn;
    if(!caller)return original(c,start,end,y,sample,stats);
    BrushLabStageCost::Scope timing(BrushLabStageCost::RowKernel,int64_t(end)-start+1);
    if(!mode.load(std::memory_order_acquire)){
        const auto result=original(c,start,end,y,sample,stats);timing.Returned(result==BrushRow::Refusal::None);return result;
    }
    const auto row = BrushLabActiveRow::Run(original, c, start, end, y, sample, stats);
    const bool candidate = row.candidate;
    const auto result = row.result;
    const auto before = row.before;
    ++local.calls;if(candidate){++local.candidates;if(result==BrushRow::Refusal::None){
        ++local.accepted;local.resident+=stats.resident-before.resident;local.native+=stats.nativeSample-before.nativeSample;
        local.batched+=stats.batched-before.batched;
    }else if(static_cast<unsigned>(result)<localRefusals.size())++localRefusals[static_cast<unsigned>(result)];}
    if(local.calls>=256)Flush();
    timing.Returned(result==BrushRow::Refusal::None);
    return result;
}
__declspec(noinline) unsigned BridgeHook(CspModDefaultRowTryFn next,void* c,int32_t start,int32_t end,int32_t y,
    CspModRowSampleFn sample,void* statsPtr) {
    if(!mode.load(std::memory_order_acquire)&&!BrushLabStageCost::Active())return next(c,start,end,y,sample,statsPtr);
    auto& stats=*static_cast<BrushRow::Stats*>(statsPtr);
    BrushLabStageCost::Scope timing(BrushLabStageCost::RowKernel,int64_t(end)-start+1);
    if(!mode.load(std::memory_order_acquire)){
        const auto result=static_cast<BrushRow::Refusal>(next(c,start,end,y,sample,statsPtr));
        timing.Returned(result==BrushRow::Refusal::None);
        return static_cast<unsigned>(result);
    }
    const auto row=BrushLabActiveRow::Run(&CallBridgeDefaultRowTry,c,start,end,y,sample,stats);
    const bool candidate=row.candidate;
    const auto result=row.result;
    const auto before=row.before;
    ++local.calls;if(candidate){++local.candidates;if(result==BrushRow::Refusal::None){
        ++local.accepted;local.resident+=stats.resident-before.resident;local.native+=stats.nativeSample-before.nativeSample;
        local.batched+=stats.batched-before.batched;
    }else if(static_cast<unsigned>(result)<localRefusals.size())++localRefusals[static_cast<unsigned>(result)];}
    if(local.calls>=256)Flush();
    timing.Returned(result==BrushRow::Refusal::None);
    return static_cast<unsigned>(result);
}
bool Owned()noexcept {
    if(bridgeMode)return installed.load()&&base&&bridgeIsOwned&&bridgeIsOwned(CSPMOD_BRUSH_SLOT_ROW_TRY,reinterpret_cast<const void*>(&BridgeHook));
    if(!installed.load()||!base)return false;
    __try {
        for(const auto& g:BrushLabDrawingProfile::Guards){
            const size_t skip=g.rva==BrushLabDrawingProfile::Try?5:0;
            if(memcmp(reinterpret_cast<const void*>(base+g.rva+skip),g.bytes+skip,g.size-skip))return false;
        }
        const auto* p=reinterpret_cast<const uint8_t*>(base+BrushLabDrawingProfile::Try);
        if(p[0]!=0xe9)return false;
        int32_t delta;memcpy(&delta,p+1,4);const auto* relay=p+5+delta;
        constexpr uint8_t indirect[]={0xff,0x25,0,0,0,0};
        uintptr_t target=0;memcpy(&target,relay+6,8);
        return !memcmp(relay,indirect,sizeof indirect)&&target==reinterpret_cast<uintptr_t>(Hook);
    }__except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool InstallWithBridge(uintptr_t verifiedMain,const CspModBrushBridgeV1& bridge)noexcept {
    if(installed)return bridgeMode&&verifiedMain==base&&Owned();if(attempted)return false;attempted=true;
    if(!verifiedMain||!bridge.defaultRowTry||!bridge.registerRowTryHook||!bridge.isHookOwned)return false;
    bridgeDefaultRowTry=bridge.defaultRowTry;bridgeIsOwned=bridge.isHookOwned;original=&CallBridgeDefaultRowTry;base=verifiedMain;bridgeMode=true;
    if(!bridge.registerRowTryHook(&BridgeHook))return false;
    installed=true;return Owned();
}
bool Install(uintptr_t verifiedMain)noexcept {
    if(installed)return verifiedMain==base&&Owned();if(attempted)return false;attempted=true;
    if(!BrushLabDrawingProfile::Verify(verifiedMain))return false;
    base=verifiedMain;
    auto* target=reinterpret_cast<void*>(base+BrushLabDrawingProfile::Try);
    // InstallOnce has already initialized this DLL's private MinHook instance.
    // This target is an untouched R67 internal row kernel, never the native
    // row/sample entry already owned by R67. No hooks are stacked there.
    if(MH_CreateHook(target,reinterpret_cast<void*>(Hook),reinterpret_cast<void**>(&original))!=MH_OK)return false;
    if(MH_EnableHook(target)!=MH_OK){MH_DisableHook(target);return false;}
    installed=true;return true;
}
void Write(FILE* f)noexcept {
    fprintf(f,"\"drawing\":{\"enabled\":%s,\"installed\":%s,\"calls_lower_bound\":%llu,\"candidate_rows_lower_bound\":%llu,\"accepted_rows_lower_bound\":%llu,\"resident_pixels_lower_bound\":%llu,\"native_samples_lower_bound\":%llu,\"batched_pixels_lower_bound\":%llu,\"unflushed_rows_per_worker_max\":255,",
        mode.load()?"true":"false",installed?"true":"false",calls.load(),candidates.load(),accepted.load(),resident.load(),native.load(),batched.load());
    fprintf(f,"\"paper_step_rows_lower_bound\":%llu,\"paper_step_pixels_lower_bound\":%llu,\"zero_coverage_color_skips_lower_bound\":%llu,",
        paperStepRows.load(),paperStepPixels.load(),deferredZeroPixels.load());
    fprintf(f,"\"kernel\":\"exact_gray_lookup_r120\",\"lookup_rows_lower_bound\":%llu,\"lookup_span_pixels_lower_bound\":%llu,\"constant_rows_lower_bound\":%llu,\"cold_rows_lower_bound\":%llu,\"cache_hits_lower_bound\":%llu,\"cache_misses_lower_bound\":%llu,\"cache_builds_lower_bound\":%llu,\"cache_busy_lower_bound\":%llu,\"candidate_refusals_by_enum\":[",
        lookupRows.load(),lookupSpanPixels.load(),constantRows.load(),coldRows.load(),cacheHits.load(),cacheMisses.load(),cacheBuilds.load(),cacheBusy.load());
    for(unsigned i=0;i<refusals.size();++i)fprintf(f,"%s%llu",i?",":"",refusals[i].load());fprintf(f,"]},");
}
}
