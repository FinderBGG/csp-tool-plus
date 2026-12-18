// Included after exact host identity helpers, inside the private runtime namespace.
namespace OwnedBridge {
BrushLabBridge::WorkerFunction workerOriginal=nullptr;
using ReferenceFunction=void(*)(void*,const BrushLabBridge::Job&,std::vector<BrushLabBridge::Pixel>&);
ReferenceFunction referenceOriginal=nullptr;
CspModDefaultWorkerTryFn bridgeDefaultWorkerTry=nullptr;
CspModScalarComputePixelFn bridgeScalarFn=nullptr;
bool (*bridgeIsOwned)(uint32_t,const void*) noexcept = nullptr;
bool bridgeMode=false;
std::atomic<BrushLabBridge::State*> state{nullptr};
uintptr_t base=0;bool attempted=false;std::atomic<bool> installed{false};
bool CallBridgeWorkerTry(void* worker,const BrushLabBridge::Job& job,std::vector<BrushLabBridge::Pixel>& output,unsigned budget){
    return bridgeDefaultWorkerTry(worker,&job,&output,budget);
}
BrushLabBridge::Pixel CallBridgeScalar(const BrushLabBridge::Job& job,const BrushGpuCompute::Row& row,size_t x,BrushLabBridge::Pixel before){
    const auto p=bridgeScalarFn(&job,&row,x,CspModBrushPixelV1{before.alpha,before.rgb});
    return BrushLabBridge::Pixel{p.alpha,p.rgb};
}
__declspec(noinline) bool WorkerHook(void* worker,const BrushLabBridge::Job& job,std::vector<BrushLabBridge::Pixel>& output,unsigned budget){
    auto* service=state.load(std::memory_order_acquire);
    if(!service||!service->active.load(std::memory_order_acquire))return workerOriginal(worker,job,output,budget);
    return service->Dispatch(workerOriginal,reinterpret_cast<BrushLabBridge::ScalarFunction>(base+BrushLabOwnedProfile::Scalar),
        reinterpret_cast<uintptr_t>(_ReturnAddress())==base+BrushLabOwnedProfile::CallerReturn,worker,job,output,budget);
}
__declspec(noinline) bool BridgeWorkerHook(CspModDefaultWorkerTryFn next,void* worker,const void* jobPtr,void* outputPtr,unsigned budget){
    auto* service=state.load(std::memory_order_acquire);
    if(!service||!service->active.load(std::memory_order_acquire))return next(worker,jobPtr,outputPtr,budget);
    return service->Dispatch(&CallBridgeWorkerTry,&CallBridgeScalar,true,worker,
        *static_cast<const BrushLabBridge::Job*>(jobPtr),
        *static_cast<std::vector<BrushLabBridge::Pixel>*>(outputPtr),budget);
}
__declspec(noinline) void ReferenceHook(void* owner,const BrushLabBridge::Job& job,std::vector<BrushLabBridge::Pixel>& output){
    auto* service=state.load(std::memory_order_acquire);
    if(!service||!service->active.load(std::memory_order_acquire)){referenceOriginal(owner,job,output);return;}
    const DWORD entryError=GetLastError();LARGE_INTEGER begin{},end{};QueryPerformanceCounter(&begin);SetLastError(entryError);
    try{referenceOriginal(owner,job,output);}
    catch(...){const DWORD error=GetLastError();QueryPerformanceCounter(&end);service->RecordReference(job,end.QuadPart-begin.QuadPart,false);SetLastError(error);throw;}
    const DWORD error=GetLastError();QueryPerformanceCounter(&end);service->RecordReference(job,end.QuadPart-begin.QuadPart,true);
    service->CaptureReference(job,output);SetLastError(error);
}
__declspec(noinline) void BridgeReferenceHook(CspModDefaultNativeReferenceFn next,void* owner,const void* jobPtr,void* outputPtr){
    auto* service=state.load(std::memory_order_acquire);
    if(!service||!service->active.load(std::memory_order_acquire)){next(owner,jobPtr,outputPtr);return;}
    const auto& job=*static_cast<const BrushLabBridge::Job*>(jobPtr);
    auto& output=*static_cast<std::vector<BrushLabBridge::Pixel>*>(outputPtr);
    const DWORD entryError=GetLastError();LARGE_INTEGER begin{},end{};QueryPerformanceCounter(&begin);SetLastError(entryError);
    try{next(owner,jobPtr,outputPtr);}
    catch(...){const DWORD error=GetLastError();QueryPerformanceCounter(&end);service->RecordReference(job,end.QuadPart-begin.QuadPart,false);SetLastError(error);throw;}
    const DWORD error=GetLastError();QueryPerformanceCounter(&end);service->RecordReference(job,end.QuadPart-begin.QuadPart,true);
    service->CaptureReference(job,output);SetLastError(error);
}
bool Owned()noexcept{
    if(bridgeMode){
        return installed.load()&&base&&bridgeIsOwned&&
            bridgeIsOwned(CSPMOD_BRUSH_SLOT_WORKER_TRY,reinterpret_cast<const void*>(&BridgeWorkerHook))&&
            bridgeIsOwned(CSPMOD_BRUSH_SLOT_NATIVE_REFERENCE,reinterpret_cast<const void*>(&BridgeReferenceHook));
    }
    if(!installed.load()||!base)return false;
    __try{
        for(const auto& g:BrushLabOwnedProfile::Guards){
            const size_t skip=g.rva==BrushLabOwnedProfile::WorkerTry||g.rva==BrushLabOwnedProfile::NativeReference?5:0;
            if(memcmp(reinterpret_cast<const void*>(base+g.rva+skip),g.bytes+skip,g.size-skip))return false;
        }
        for(auto rva:{BrushLabOwnedProfile::WorkerTry,BrushLabOwnedProfile::NativeReference}){
            auto p=reinterpret_cast<const uint8_t*>(base+rva);if(p[0]!=0xe9)return false;
            int32_t delta;memcpy(&delta,p+1,4);auto relay=p+5+delta;
            constexpr uint8_t indirect[]={0xff,0x25,0,0,0,0};uintptr_t target=0;memcpy(&target,relay+6,8);
            if(memcmp(relay,indirect,sizeof indirect)||target!=(rva==BrushLabOwnedProfile::WorkerTry?reinterpret_cast<uintptr_t>(WorkerHook):reinterpret_cast<uintptr_t>(ReferenceHook)))return false;
        }
        return true;
    }__except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool InstallWithBridge(uintptr_t verifiedMain,const CspModBrushBridgeV1& bridge)noexcept{
    if(installed)return bridgeMode&&verifiedMain==base&&Owned();if(attempted)return false;attempted=true;
    if(!verifiedMain||!bridge.defaultWorkerTry||!bridge.scalarComputePixel||
       !bridge.registerWorkerTryHook||!bridge.registerNativeReferenceHook||!bridge.isHookOwned)return false;
    try{
        auto serviceOwner=std::make_unique<BrushLabBridge::State>();
        base=verifiedMain;bridgeDefaultWorkerTry=bridge.defaultWorkerTry;bridgeScalarFn=bridge.scalarComputePixel;
        bridgeIsOwned=bridge.isHookOwned;workerOriginal=&CallBridgeWorkerTry;bridgeMode=true;
        auto* rawState=serviceOwner.release();
        state.store(rawState,std::memory_order_release);
        if(!bridge.registerWorkerTryHook(&BridgeWorkerHook)||!bridge.registerNativeReferenceHook(&BridgeReferenceHook))return false;
        installed=true;return Owned();
    }catch(...){return false;}
}
bool Install(uintptr_t verifiedMain)noexcept{
    if(installed)return verifiedMain==base&&Owned();if(attempted)return false;attempted=true;
    if(!BrushLabOwnedProfile::Verify(verifiedMain))return false;
    try{
        auto serviceOwner=std::make_unique<BrushLabBridge::State>();base=verifiedMain;
        auto w=reinterpret_cast<void*>(base+BrushLabOwnedProfile::WorkerTry),r=reinterpret_cast<void*>(base+BrushLabOwnedProfile::NativeReference);
        if(MH_CreateHook(w,reinterpret_cast<void*>(WorkerHook),reinterpret_cast<void**>(&workerOriginal))!=MH_OK)return false;
        if(MH_CreateHook(r,reinterpret_cast<void*>(ReferenceHook),reinterpret_cast<void**>(&referenceOriginal))!=MH_OK)return false;
        if(MH_EnableHook(w)!=MH_OK){MH_DisableHook(w);return false;}
        if(MH_EnableHook(r)!=MH_OK){MH_DisableHook(r);MH_DisableHook(w);return false;}
        // Module is pinned. Idle workers and service have process lifetime;
        // no worker join or native callback teardown occurs in DllMain.
        state.store(serviceOwner.release(),std::memory_order_release);installed=true;return true;
    }catch(...){return false;}
}
void Write(FILE* f)noexcept{
    auto s=state.load();if(!s){fprintf(f,"\"owned_cpu\":{\"installed\":false},");return;}
    auto& c=s->counts;
    const auto padded=s->PaddedStats();
    s->smallWorkerDeclines.Write(f);
    fprintf(f,"\"owned_padded_cpu\":{\"tip_builds\":%llu,\"chunk_cache_hits\":%llu,\"busy_fallback_chunks\":%llu,\"prepare_failures\":%llu,\"computed_rows\":%llu,\"retry_attempts\":%llu,\"retry_hits\":%llu,\"retry_recovered_pixels\":%llu,\"scope\":\"worker computation including uncommitted tickets\"},",
        padded.builds,padded.hits,padded.busy,padded.failed,padded.rows,padded.retries,padded.retryHits,padded.recoveredPixels);
    fprintf(f,"\"owned_cpu\":{\"installed\":true,\"enabled\":%s,\"worker_calls\":%llu,\"gpu_success_preserved\":%llu,\"gpu_refused\":%llu,\"gpu_cooldown_skipped\":%llu,\"eligible\":%llu,\"cpu_success\":%llu,\"cpu_pixels\":%llu,\"declined\":%llu,\"cpu_timeouts\":%llu,\"mismatch\":%llu,\"errors\":%llu,\"resource_copies\":%llu,\"resource_hits\":%llu,\"reference_calls\":%llu,\"snapshot_refused\":%llu,\"snapshots\":%zu,\"cpu_success_ticks\":%llu,\"original_worker_ticks\":%llu,\"host_publication\":\"original_synchronous_owner\",\"main_gpu_counter_includes_cpu_service_success\":true},",
        s->active.load()?"true":"false",c.calls.load(),c.gpuSucceeded.load(),c.gpuRefused.load(),c.gpuCooldownSkipped.load(),c.eligible.load(),c.cpuSucceeded.load(),c.cpuPixels.load(),c.declined.load(),c.timeouts.load(),c.mismatches.load(),c.errors.load(),c.resourceCopies.load(),c.resourceHits.load(),c.referenceCalls.load(),c.captureRefused.load(),s->Captured(),c.cpuTicks.load(),c.originalTicks.load());
    fprintf(f,"\"owned_cpu_cost\":{\"attempts\":%llu,\"all_attempt_ticks\":%llu,\"max_attempt_ticks\":%llu,\"resource_ticks\":%llu,\"command_ticks\":%llu,\"submit_ticks\":%llu,\"wait_ticks\":%llu,\"check_ticks\":%llu,\"publish_ticks\":%llu,\"includes_refused_and_timeout_attempts\":true},",
        c.cpuAttempts.load(),c.allCpuTicks.load(),c.maxCpuTicks.load(),c.resourceTicks.load(),c.commandTicks.load(),c.submitTicks.load(),c.waitTicks.load(),c.checkTicks.load(),c.publishTicks.load());
    fprintf(f,"\"owned_data\":{\"tip_copied_bytes\":%llu,\"paper_copied_bytes\":%llu,\"tip_plane_reuses\":%llu,\"paper_plane_reuses\":%llu,\"command_copied_bytes\":%llu,\"owner_output_swaps\":%llu,\"inplace_result_pixels\":%llu,\"inplace_donated_batches\":%llu,\"includes_bounded_snapshot_copies\":true},",
        c.tipCopiedBytes.load(),c.paperCopiedBytes.load(),c.tipPlaneReuses.load(),c.paperPlaneReuses.load(),c.commandCopiedBytes.load(),c.outputSwaps.load(),
        c.inPlacePixels.load(),c.inPlaceDonations.load());
    const auto& gpu=s->SharedGpuStats();
    fprintf(f,"\"shared_gpu\":{\"captured\":%llu,\"submitted\":%llu,\"published\":%llu,\"published_pixels\":%llu,",
        gpu.captured.load(),gpu.submitted.load(),gpu.published.load(),gpu.publishedPixels.load());
    fprintf(f,"\"texture_input_bytes\":%llu,\"tip_copied_bytes\":%llu,\"paper_copied_bytes\":%llu,\"tip_reuses\":%llu,\"paper_reuses\":%llu,\"row_pixel_copied_bytes\":%llu,",
        gpu.textureInputBytes.load(),gpu.tipCopiedBytes.load(),gpu.paperCopiedBytes.load(),gpu.tipReuses.load(),gpu.paperReuses.load(),gpu.rowPixelCopiedBytes.load());
    fprintf(f,"\"timeouts\":%llu,\"busy_bypass\":%llu,\"unready_bypass\":%llu,\"cooldown_bypass\":%llu,\"capture_refused\":%llu,\"stale\":%llu,",
        gpu.timeouts.load(),gpu.busyBypass.load(),gpu.unreadyBypass.load(),gpu.cooldownBypass.load(),gpu.captureRefused.load(),gpu.stale.load());
    fprintf(f,"\"device_errors\":%llu,\"mismatches\":%llu,\"first_checks\":%llu,\"late_discarded\":%llu,\"cpu_from_shared\":%llu,\"cpu_from_shared_pixels\":%llu},",
        gpu.deviceErrors.load(),gpu.mismatches.load(),gpu.firstChecks.load(),gpu.lateDiscarded.load(),gpu.cpuFromShared.load(),gpu.cpuFromSharedPixels.load());
    const auto textureWork=s->ResidentTextureWork();
    fprintf(f,"\"gpu_snapshot_capture\":{\"rows\":%llu,\"pixels\":%llu,\"reused_prefix_pixels\":%llu,\"skipped_zero_pixels\":%llu},",
        gpu.snapshotRows.load(),gpu.snapshotPixels.load(),gpu.snapshotReusedPixels.load(),gpu.snapshotSkippedPixels.load());
    fprintf(f,"\"gpu_owner_field\":{\"captured\":%llu,\"calculated\":%llu,\"published\":%llu,\"pixels\":%llu,"
        "\"payload_bytes\":%llu,\"declined_after_worker\":%llu,\"fallback_copies\":%llu,\"fallback_pixels\":%llu,"
        "\"miss_zero_before\":%llu,\"miss_not_fixed_paper\":%llu,\"miss_paperless\":%llu,"
        "\"miss_not_full_normal\":%llu,\"miss_width_gt_128\":%llu,\"miss_invalid_alpha\":%llu},",
        gpu.fieldCaptured.load(),gpu.fieldCalculated.load(),gpu.fieldPublished.load(),gpu.fieldPublishedPixels.load(),
        gpu.fieldPayloadBytes.load(),gpu.fieldDeclined.load(),gpu.fieldCopyOnFallback.load(),gpu.fieldFallbackPixels.load(),
        gpu.fieldMissZeroBefore.load(),gpu.fieldMissNotFixedPaper.load(),gpu.fieldMissPaperless.load(),
        gpu.fieldMissNotFullNormal.load(),gpu.fieldMissWidthGt128.load(),gpu.fieldMissInvalidAlpha.load());
    fprintf(f,"\"gpu_owner_preparation\":{\"published_samples\":%llu,\"finished_before_worker_return\":%llu,"
        "\"overlapped_worker\":%llu,\"overlapped_dispatch_to_map\":%llu},",
        gpu.preparationSamples.load(),gpu.preparedBeforeWorkerEnd.load(),gpu.preparationOverlappedWorker.load(),
        gpu.preparationOverlappedReadback.load());
    fprintf(f,"\"gpu_owner_compact_rows\":{\"captured_batches\":%llu,\"captured_rows\":%llu},",
        gpu.fieldCompactCaptures.load(),gpu.fieldCompactRows.load());
    const auto& deadlines=textureWork.deadlines;
    fprintf(f,"\"gpu_owner_deadlines\":{\"before_queue\":%llu,\"still_queued\":%llu,\"worker_claimed\":%llu,"
              "\"done_by_lock\":%llu,\"before_publication\":%llu},",
            deadlines.beforeQueue,deadlines.stillQueued,deadlines.workerClaimed,deadlines.doneByLock,deadlines.beforePublication);
    auto writeTexture=[f](const BrushLabSharedGpu::TextureStats& p){
        fprintf(f,"{\"uploads\":%llu,\"identity_reuses\":%llu,\"identity_bytes\":%llu,\"content_checks\":%llu,\"equal_content_reuses\":%llu}",
                p.uploads,p.identityReuses,p.identityBytes,p.contentChecks,p.equalContentReuses);
    };
    fprintf(f,"\"gpu_resident_textures\":{\"completed\":%llu,\"tip\":",textureWork.completed);
    writeTexture(textureWork.planes.tip);fputs(",\"paper\":",f);
    writeTexture(textureWork.planes.paper);fputs("},",f);
    auto writePrograms=[f](const BrushLabSharedGpu::PaperProgramCounts& counts) {
        fprintf(f,"{\"fixed_batches\":%llu,\"fixed_pixels\":%llu,\"generic_batches\":%llu,\"generic_pixels\":%llu}",
                counts.fixedBatches,counts.fixedPixels,counts.genericBatches,counts.genericPixels);
    };
    fputs("\"gpu_paper_programs\":{\"calculated\":",f);
    writePrograms(textureWork.calculatedPrograms);
    fputs(",\"published\":",f);
    writePrograms(textureWork.publishedPrograms);
    fputs("},",f);
    const auto& phases=textureWork.phases;
    textureWork.adjacent.Write(f);
    phases.WriteEightGroups(f);
    std::fprintf(f,"\"gpu_sampled_zero_groups\":{\"published_samples\":%llu,\"groups\":%llu,\"all_zero\":%llu},",
        phases.fieldSamples,phases.fourGroups,phases.zeroGroups);
    fprintf(f,"\"shared_gpu_phases\":{\"stride\":%llu,\"selected\":%llu,\"measured\":%llu,\"incomplete\":%llu,\"pixels\":%llu,\"nanoseconds\":{",
            phases.Stride,phases.selected,phases.measured,phases.incomplete,phases.pixels);
    for(size_t i=0;i<phases.nanoseconds.size();++i)
        fprintf(f,"%s\"%s\":%llu",i?",":"",phases.Labels[i],phases.nanoseconds[i]);
    fputs("}},",f);
    auto writeReadback=[f](const BrushLabSharedGpu::ReadbackCounts& c) {
        fprintf(f,"{\"immediate\":%llu,\"ready_without_flush\":%llu,\"flush_after_grace\":%llu,\"unreported\":%llu}",
                c.immediate,c.readyWithoutFlush,c.flushAfterGrace,c.unreported);
    };
    fputs("\"gpu_readback_submission\":{\"calculated\":",f);
    writeReadback(textureWork.calculatedReadbacks);
    fputs(",\"published\":",f);
    writeReadback(textureWork.publishedReadbacks);
    fputs("},",f);
    fprintf(f,"\"gpu_readback_owner_deadline\":{\"calculated_immediate\":%llu,\"published_immediate\":%llu},",
            textureWork.calculatedReadbacks.immediateForDeadline,textureWork.publishedReadbacks.immediateForDeadline);
    auto writeTransfers=[f](const BrushLabSharedGpu::PixelTransferCounts& c) {
        fprintf(f,"{\"classified_batches\":%llu,\"classified_pixels\":%llu,\"zero_input_batches\":%llu,"
                "\"zero_input_pixels\":%llu,\"aligned_readback_batches\":%llu,\"aligned_readback_pixels\":%llu}",
                c.classifiedBatches,c.classifiedPixels,c.zeroInputBatches,c.zeroInputPixels,c.alignedBatches,c.alignedPixels);
    };
    fputs("\"gpu_pixel_transfers\":{\"calculated\":",f);
    writeTransfers(textureWork.calculatedTransfers);
    fputs(",\"published\":",f);
    writeTransfers(textureWork.publishedTransfers);
    fputs("},",f);

    auto writeMappedInput=[f](const BrushLabSharedGpu::PixelTransferCounts& c) {
        fprintf(f,"{\"batches\":%llu,\"pixels\":%llu}",c.mappedBatches,c.mappedPixels);
    };
    fputs("\"gpu_mapped_input\":{\"calculated\":",f);
    writeMappedInput(textureWork.calculatedTransfers);
    fputs(",\"published\":",f);
    writeMappedInput(textureWork.publishedTransfers);
    fputs("},",f);

    const auto writeField=[f](const BrushLabSharedGpu::PixelTransferCounts& c) {
        fprintf(f,"{\"batches\":%llu,\"rows\":%llu,\"pixels\":%llu,\"existing_uploaded_bytes\":%llu,\"readback_bytes\":%llu}",
                c.fieldBatches,c.fieldRows,c.fieldPixels,c.fieldInputBytes,c.fieldReadBytes);
    };
    fputs("\"gpu_sampled_field\":{\"calculated\":",f);
    writeField(textureWork.calculatedTransfers);
    fputs(",\"published\":",f);
    writeField(textureWork.publishedTransfers);
    fputs("},",f);
    fputs("\"gpu_field_formats\":{\"calculated\":",f);
    textureWork.calculatedTransfers.fieldFormats.Write(f);
    fputs(",\"published\":",f);
    textureWork.publishedTransfers.fieldFormats.Write(f);
    fputs("},",f);
    const auto writeSharedBlend=[f](const BrushLabSharedGpu::PixelTransferCounts& counts) {
        fprintf(f,"{\"batches\":%llu,\"rows\":%llu,\"pixels\":%llu}",counts.sharedBlendBatches,counts.sharedBlendRows,counts.sharedBlendPixels);
    };
    fputs("\"gpu_shared_blend\":{\"calculated\":",f);
    writeSharedBlend(textureWork.calculatedTransfers);
    fputs(",\"published\":",f);
    writeSharedBlend(textureWork.publishedTransfers);
    fputs("},",f);
    const auto writeNarrowDispatch=[f](const BrushLabSharedGpu::PixelTransferCounts& c) {
        fprintf(f,"{\"batches\":%llu,\"rows\":%llu,\"pixels\":%llu}",c.narrowBatches,c.narrowRows,c.narrowPixels);
    };
    fputs("\"gpu_narrow_dispatch\":{\"calculated\":",f);
    writeNarrowDispatch(textureWork.calculatedTransfers);
    fputs(",\"published\":",f);
    writeNarrowDispatch(textureWork.publishedTransfers);
    fputs("},",f);
    auto writeMappedRows=[f](const BrushLabSharedGpu::PixelTransferCounts& c) {
        fprintf(f,"{\"batches\":%llu,\"rows\":%llu,\"pixels\":%llu}",c.rowTableBatches,c.rowTableRows,c.rowTablePixels);
    };
    fputs("\"gpu_mapped_rows\":{\"calculated\":",f);
    writeMappedRows(textureWork.calculatedTransfers);
    fputs(",\"published\":",f);
    writeMappedRows(textureWork.publishedTransfers);
    fputs("},",f);
    const auto writeRowUploads=[f](const BrushLabSharedGpu::PixelTransferCounts& counts) {
        fprintf(f,"{\"batches\":%llu,\"rows\":%llu,\"written_bytes\":%llu,\"compact_batches\":%llu,\"compact_rows\":%llu}",
                counts.rowUploadBatches,counts.rowUploadRows,counts.rowUploadBytes,counts.compactRowBatches,counts.compactRowCount);
    };
    fputs("\"gpu_row_table_upload\":{\"calculated\":",f);
    writeRowUploads(textureWork.calculatedTransfers);
    fputs(",\"published\":",f);
    writeRowUploads(textureWork.publishedTransfers);
    fputs("},",f);

    const auto paper=s->RegionPapers();
    fprintf(f,"\"region_paper_snapshot\":{\"content_checks\":%llu,\"matches\":%llu,\"size_changes\":%llu,\"reused_bytes\":%llu,\"copied_bytes\":%llu},",
            paper.contentChecks,paper.matches,paper.sizeChanges,paper.reusedBytes,paper.copiedBytes);
    fprintf(f,"\"producer_paper_proof\":{\"first\":%llu,\"owner\":%llu,\"compact\":%llu,\"wide\":%llu,\"mixed\":%llu,"
            "\"different_size\":%llu,\"owner_word_bytes\":%llu,\"compact_input_bytes\":%llu,"
            "\"wide_input_bytes\":%llu,\"mixed_input_bytes\":%llu},",
            paper.first,paper.owner,paper.compact,paper.wide,paper.mixed,paper.differentSize,
            paper.ownerBytes,paper.compactBytes,paper.wideBytes,paper.mixedBytes);
    const auto cost=c.ReferenceCost();
    fprintf(f,"\"native_reference_cost\":{\"calls\":%llu,\"pixels\":%llu,\"original_ticks\":%llu,\"errors\":%llu,\"includes_fallback_and_reference_validation\":true,\"pixel_bucket_upper_exclusive\":[256,1024,4096,8192,16384,null],\"bucket_calls\":[",
        cost.calls,cost.pixels,cost.ticks,cost.errors);
    for(unsigned i=0;i<6;++i)fprintf(f,"%s%llu",i?",":"",cost.bucketCalls[i]);fprintf(f,"],\"bucket_ticks\":[");
    for(unsigned i=0;i<6;++i)fprintf(f,"%s%llu",i?",":"",cost.bucketTicks[i]);fprintf(f,"]},");
}
}
