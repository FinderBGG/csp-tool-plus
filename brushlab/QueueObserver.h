#pragma once
#include <windows.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include "BrushHostProfileV2.h"

// Capture-only event accounting. All counts survive dictionary contention or
// capacity exhaustion; no manager/request addresses or input points are saved.
namespace BrushLabQueueObserver {
constexpr unsigned Seconds=45,Slots=4096,Probes=32;
enum Metric:unsigned {Enqueue,StartCall,NativeStart,Cancel,Sync,DeferredStart,Flush,
    EligibleEnqueue,RefusedEnqueue,FlushDispatch,FlushConsumer,FlushPump,
    FlushUnknown,FlushManager,FlushMode,StartException,RetainRefused,
    RefuseModeChanged,RefuseNoDispatch,RefuseAllowsIneligible,RefuseAllowsDepth,RefuseAllowsBarrier,RefuseAllowsBusy,RefuseAllowsEpoch,RefuseAllowsScope,
    RefuseGeneratorAbsent,RefuseGeneratorEntryBlocked,RefuseGeneratorUnknown,RefuseCaller,RefuseOwner,RefuseHolder,RefuseManagerControl,
    RefuseStateUnknown,RefuseActiveTask,RefuseActiveRequest,RefuseListCapacity,RefuseManagerObject,RefuseForeignQueuedPair,RefuseRequestUnknown,RefuseRequestControl,RefuseRequestCapacity,
    StartCallerEnqueue,StartCallerContinuation,StartCallerAlternate,StartCallerOtherHost,StartCallerUnknown,StartScopeOutside,StartScopeOuter,StartScopeNested,JointBegin,Metrics=JointBegin+10*26};
// Static return provenance only. These do not expand the native admission gate.
constexpr auto& EnqueueReturns=BrushHostProfile::Queue::EnqueueReturns;
constexpr unsigned EnqueueSources=10,EnqueueOutcomes=26;
inline Metric EnqueueJoint(uint32_t caller,unsigned mode,bool eligible,Metric refusal)noexcept{
    if(mode&&!eligible&&(refusal<RefuseModeChanged||refusal>RefuseRequestCapacity))return Metrics;
    const auto& returns=BrushLabProfileV2::Active().queue.EnqueueReturns;
    unsigned source=caller?8:9;for(unsigned n=0;n<returns.size();++n)if(caller==returns[n]){source=n;break;}
    const unsigned outcome=!mode?0:eligible?1:2+unsigned(refusal-RefuseModeChanged);
    return outcome<EnqueueOutcomes?Metric(JointBegin+source*EnqueueOutcomes+outcome):Metrics;
}
#define BRUSHLAB_QUEUE_JOINT_NAMES(s) \
    "enqueue_" s "__mode_off","enqueue_" s "__eligible", \
    "enqueue_" s "__refuse_mode_changed","enqueue_" s "__refuse_no_dispatch", \
    "enqueue_" s "__refuse_allows_ineligible","enqueue_" s "__refuse_allows_depth","enqueue_" s "__refuse_allows_barrier","enqueue_" s "__refuse_allows_busy","enqueue_" s "__refuse_allows_epoch","enqueue_" s "__refuse_allows_scope", \
    "enqueue_" s "__refuse_generator_absent","enqueue_" s "__refuse_generator_entry_blocked","enqueue_" s "__refuse_generator_unknown","enqueue_" s "__refuse_caller","enqueue_" s "__refuse_owner","enqueue_" s "__refuse_holder","enqueue_" s "__refuse_manager_control", \
    "enqueue_" s "__refuse_state_unknown","enqueue_" s "__refuse_active_task","enqueue_" s "__refuse_active_request","enqueue_" s "__refuse_list_capacity","enqueue_" s "__refuse_manager_object","enqueue_" s "__refuse_foreign_queued_pair","enqueue_" s "__refuse_request_unknown","enqueue_" s "__refuse_request_control","enqueue_" s "__refuse_request_capacity"
constexpr const char* Names[]={"enqueue","start_calls","native_starts","cancel","sync",
    "deferred_starts","flushes","eligible_enqueue","refused_enqueue","flush_dispatch",
    "flush_consumer","flush_pump","flush_unknown","flush_manager","flush_mode","start_exception","retain_refused",
    "refuse_mode_changed","refuse_no_dispatch","refuse_allows_ineligible","refuse_allows_depth","refuse_allows_barrier","refuse_allows_busy","refuse_allows_epoch","refuse_allows_scope",
    "refuse_generator_absent","refuse_generator_entry_blocked","refuse_generator_unknown","refuse_caller","refuse_owner","refuse_holder","refuse_manager_control",
    "refuse_state_unknown","refuse_active_task","refuse_active_request","refuse_list_capacity","refuse_manager_object","refuse_foreign_queued_pair","refuse_request_unknown","refuse_request_control","refuse_request_capacity",
    "start_caller_enqueue_2b145a7","start_caller_continuation_2b14052","start_caller_continuation_2b1436e","start_caller_other_host","start_caller_unknown","start_scope_outside","start_scope_outer","start_scope_nested",
    BRUSHLAB_QUEUE_JOINT_NAMES("ra_244e7f"),BRUSHLAB_QUEUE_JOINT_NAMES("ra_247229"),BRUSHLAB_QUEUE_JOINT_NAMES("ra_459b0d"),BRUSHLAB_QUEUE_JOINT_NAMES("ra_106c976"),BRUSHLAB_QUEUE_JOINT_NAMES("ra_1162d98"),BRUSHLAB_QUEUE_JOINT_NAMES("ra_118f371"),BRUSHLAB_QUEUE_JOINT_NAMES("ra_1552f44"),BRUSHLAB_QUEUE_JOINT_NAMES("ra_15b0e9b"),BRUSHLAB_QUEUE_JOINT_NAMES("other_host"),BRUSHLAB_QUEUE_JOINT_NAMES("unknown")};
#undef BRUSHLAB_QUEUE_JOINT_NAMES
static_assert(_countof(Names)==Metrics,"Every counter needs an exact CSV column");
static_assert(RefuseRequestCapacity-RefuseModeChanged+3==EnqueueOutcomes,"Joint outcomes cover all first refusal reasons");
struct Key {
    uint64_t dispatch=0,parent=0;uint32_t second=0,thread=0,depth=0,mode=0;
    bool operator==(const Key& b)const noexcept{return dispatch==b.dispatch&&parent==b.parent&&second==b.second&&thread==b.thread&&depth==b.depth&&mode==b.mode;}
};
struct Group {bool used=false;Key key{};uint64_t values[Metrics]{};};
struct Totals {
    std::atomic<uint64_t> all[Seconds][Metrics]{},lockOverflow[Seconds][Metrics]{},groupOverflow[Seconds][Metrics]{};
    Group groups[Slots]{};SRWLOCK lock=SRWLOCK_INIT;unsigned groupCount=0;int64_t start=0,frequency=0;std::atomic<uint64_t> jointErrors{0};
    void Reset(int64_t begin,int64_t hz)noexcept{start=begin;frequency=hz;groupCount=0;jointErrors=0;
        for(unsigned s=0;s<Seconds;++s)for(unsigned n=0;n<Metrics;++n){all[s][n]=0;lockOverflow[s][n]=0;groupOverflow[s][n]=0;}
        for(auto& g:groups)g={};}
    // A logical hook event and its partitions share one timestamp/key/lock.
    void Add(Key key,int64_t now,Metric metric,uint64_t count=1,Metric extra=Metrics,Metric third=Metrics,Metric fourth=Metrics)noexcept{
        const auto error=GetLastError();if(frequency<=0||now<start||metric>=Metrics){SetLastError(error);return;}
        const auto second=uint64_t(now-start)/uint64_t(frequency);if(second>=Seconds){SetLastError(error);return;}key.second=unsigned(second);
        if(metric==Enqueue){
            const bool fieldsValid=!key.mode?(extra==Metrics&&third==Metrics):(extra==EligibleEnqueue?third==Metrics:extra==RefusedEnqueue&&third>=RefuseModeChanged&&third<=RefuseRequestCapacity);
            const unsigned outcome=!key.mode?0:extra==EligibleEnqueue?1:2+unsigned(third-RefuseModeChanged);
            if(!fieldsValid||fourth<JointBegin||fourth>=Metrics||unsigned(fourth-JointBegin)%EnqueueOutcomes!=outcome){
                // Explicit diagnostic loss: validators reject this capture. Never
                // publish only one side of a logically compound event.
                jointErrors.fetch_add(count,std::memory_order_relaxed);SetLastError(error);return;
            }
        }
        const Metric fields[]={metric,extra,third,fourth};
        for(auto n:fields)if(n<Metrics)all[second][n].fetch_add(count,std::memory_order_relaxed);
        if(!TryAcquireSRWLockExclusive(&lock)){for(auto n:fields)if(n<Metrics)lockOverflow[second][n].fetch_add(count,std::memory_order_relaxed);SetLastError(error);return;}
        uint64_t hash=key.dispatch^(key.parent*1099511628211ull)^(uint64_t(key.thread)<<23)^(uint64_t(key.mode)<<11)^second;
        Group* found=nullptr;for(unsigned n=0;n<Probes;++n){auto& g=groups[(hash+n)%Slots];if(g.used&&g.key==key){found=&g;break;}if(!g.used){g.used=true;g.key=key;++groupCount;found=&g;break;}}
        for(auto n:fields)if(n<Metrics){if(found)found->values[n]+=count;else groupOverflow[second][n].fetch_add(count,std::memory_order_relaxed);}
        ReleaseSRWLockExclusive(&lock);SetLastError(error);
    }
    bool WriteCsv(FILE* f)const noexcept{
        if(!f)return false;
        fprintf(f,"# preview_queue_accounting=actual_hook_entries_and_original_start_calls_not_completed_pixels\n# preview_queue_partition=all_equals_groups_plus_lock_overflow_plus_group_overflow\n# preview_queue_dispatch_zero=outside_observed_DispatchMessageW\n# preview_queue_group_slots=%u\n# preview_queue_probe_limit=%u\n# preview_queue_group_count=%u\n",Slots,Probes,groupCount);
        fprintf(f,"# preview_queue_rejection_policy=first_failed_existing_guard_no_additional_object_reads\n# preview_queue_refusal_partition=refused_enqueue_equals_sum_refuse_columns\n# preview_queue_start_caller_policy=exact_guarded_returns_else_host_text_or_unknown\n# preview_queue_start_caller_returns=enqueue:0x2b145a7;continuation:0x2b14052;continuation:0x2b1436e\n# preview_queue_start_scope_policy=observed_dispatch_TLS_at_hook_entry_outside_outer_nested\n# preview_queue_start_partitions=caller_sum_equals_start_calls_and_scope_sum_equals_start_calls\n# preview_queue_compound_accounting=same_epoch_qpc_key_mode_and_single_try_lock\n");
        fprintf(f,"# preview_queue_enqueue_caller_policy=static_classification_only_admission_requires_separate_native_frame_proof\n# preview_queue_real_route_policy=configure_to_enqueue_same_frame_strong_pairs_and_enqueue_return_fence\n# preview_queue_enqueue_caller_returns=0x244e7f;0x247229;0x459b0d;0x106c976;0x1162d98;0x118f371;0x1552f44;0x15b0e9b\n# preview_queue_enqueue_joint_policy=ten_callers_times_mode_off_eligible_or_first_refusal_same_compound_event\n# preview_queue_enqueue_joint_partition=joint_sum_equals_enqueue_and_each_on_outcome_projects_to_existing_metric\n# preview_queue_enqueue_joint_columns=260\n");
        fprintf(f,"# preview_queue_enqueue_joint_errors=%llu\n",jointErrors.load());
        fprintf(f,"row_type,second,dispatch_id,parent_dispatch_id,thread,depth,mode");for(auto* n:Names)fprintf(f,",%s",n);fprintf(f,"\n");
        auto total=[&](const char* type,unsigned s,const std::atomic<uint64_t>* values){fprintf(f,"%s,%u,0,0,0,0,0",type,s);for(unsigned n=0;n<Metrics;++n)fprintf(f,",%llu",values[n].load());fprintf(f,"\n");};
        for(unsigned s=0;s<Seconds;++s){total("all",s,all[s]);total("lock_overflow",s,lockOverflow[s]);total("group_overflow",s,groupOverflow[s]);}
        for(const auto& g:groups)if(g.used){const auto& k=g.key;fprintf(f,"group,%u,%llu,%llu,%u,%u,%u",k.second,k.dispatch,k.parent,k.thread,k.depth,k.mode);for(auto v:g.values)fprintf(f,",%llu",v);fprintf(f,"\n");}
        return ferror(f)==0;
    }
};
}
