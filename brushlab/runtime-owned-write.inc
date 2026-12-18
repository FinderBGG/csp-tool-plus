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
    fprintf(f,"\"owned_data\":{\"tip_copied_bytes\":%llu,\"paper_copied_bytes\":%llu,\"tip_plane_reuses\":%llu,\"paper_plane_reuses\":%llu,\"command_copied_bytes\":%llu,\"owner_output_swaps\":%llu,\"includes_bounded_snapshot_copies\":true},",
        c.tipCopiedBytes.load(),c.paperCopiedBytes.load(),c.tipPlaneReuses.load(),c.paperPlaneReuses.load(),c.commandCopiedBytes.load(),c.outputSwaps.load());
    const auto cost=c.ReferenceCost();
    fprintf(f,"\"native_reference_cost\":{\"calls\":%llu,\"pixels\":%llu,\"original_ticks\":%llu,\"errors\":%llu,\"includes_fallback_and_reference_validation\":true,\"pixel_bucket_upper_exclusive\":[256,1024,4096,8192,16384,null],\"bucket_calls\":[",
        cost.calls,cost.pixels,cost.ticks,cost.errors);
    for(unsigned i=0;i<6;++i)fprintf(f,"%s%llu",i?",":"",cost.bucketCalls[i]);fprintf(f,"],\"bucket_ticks\":[");
    for(unsigned i=0;i<6;++i)fprintf(f,"%s%llu",i?",":"",cost.bucketTicks[i]);fprintf(f,"]},");
}
