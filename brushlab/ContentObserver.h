#pragma once
#include <windows.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include "BrushHostProfileV2.h"
#include "Summary.h"

// Metadata only. Caller owns an admitted capture writer for Read/Add and waits
// for every writer before Reset/WriteCsv. No native callbacks are invoked.
namespace BrushLabContent {
constexpr unsigned ReceiverSlots=256,GroupSlots=2048,GroupProbes=64,Seconds=45;
constexpr uintptr_t RdataBegin=BrushHostProfile::RdataBegin,RdataEnd=BrushHostProfile::RdataEnd,TextBegin=BrushHostProfile::TextBegin,TextEnd=BrushHostProfile::TextVirtualEnd;
constexpr uintptr_t StrokePreviewVtable=BrushHostProfile::Paint::StrokePreviewVtable;
struct Metadata {
    uintptr_t receiver=0; // Private dictionary input, never serialized as an address.
    uint32_t eventKey=0,eventKnown=0,vtableRva=0,vtableKnown=0,fallbackRva=0,fallbackKnown=0;
};
inline bool EventKey(const void* event,uint32_t& value) noexcept {
    const auto p=reinterpret_cast<uintptr_t>(event);
    if(p<0x10000||p>UINTPTR_MAX-12)return false;
    __try {value=*reinterpret_cast<const uint32_t*>(p+8);return true;}
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
inline bool Vtable(const void* self,uintptr_t& value) noexcept {
    const auto p=reinterpret_cast<uintptr_t>(self);
    if(p<0x10000||p>UINTPTR_MAX-sizeof(uintptr_t))return false;
    __try {value=*reinterpret_cast<const uintptr_t*>(p);return true;}
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
inline bool Slot(uintptr_t address,uintptr_t& value) noexcept {
    __try {value=*reinterpret_cast<const uintptr_t*>(address);return true;}
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
inline Metadata Read(const void* self,const void* event,uintptr_t base) noexcept {
    const DWORD error=GetLastError();Metadata m{};m.receiver=reinterpret_cast<uintptr_t>(self);
    uint32_t key=0;if(EventKey(event,key)){m.eventKnown=1;m.eventKey=key;}
    const auto& prof=BrushLabProfileV2::Active();
    uintptr_t table=0;
    if(base&&base<=UINTPTR_MAX-prof.rdataEnd&&Vtable(self,table)&&table>=base+prof.rdataBegin&&table<base+prof.rdataEnd&&!(table&7)){
        m.vtableKnown=1;m.vtableRva=uint32_t(table-base);
        // Only this exact static table has independently proven >=45 entries.
        // Other/short tables remain unknown: never read across a neighboring table.
        // This is a fallback slot snapshot, NOT proof that native code called it.
        if(m.vtableRva==prof.paint.StrokePreviewVtable){uintptr_t target=0;
            if(Slot(table+0x160,target)&&target>=base+prof.textBegin&&target<base+prof.textVirtualEnd){m.fallbackKnown=1;m.fallbackRva=uint32_t(target-base);}}
    }
    SetLastError(error);return m;
}
struct Key {
    uint64_t receiverToken=0,window=0;uint32_t thread=0,caller=0,windowSource=0;
    uint32_t eventKey=0,eventKnown=0,vtableRva=0,vtableKnown=0,fallbackRva=0,fallbackKnown=0;
    bool operator==(const Key& b)const noexcept{return receiverToken==b.receiverToken&&window==b.window&&thread==b.thread&&caller==b.caller&&windowSource==b.windowSource&&eventKey==b.eventKey&&eventKnown==b.eventKnown&&vtableRva==b.vtableRva&&vtableKnown==b.vtableKnown&&fallbackRva==b.fallbackRva&&fallbackKnown==b.fallbackKnown;}
};
struct Receiver {uintptr_t address=0;};
struct Group {bool used=false;Key key{};BrushLabSummary::Bin bins[Seconds]{};};
struct Totals {
    SRWLOCK lock=SRWLOCK_INIT;
    Receiver receivers[ReceiverSlots]{};Group groups[GroupSlots]{};
    BrushLabSummary::AtomicBin all[Seconds],lockOverflow[Seconds],receiverOverflow[Seconds],groupOverflow[Seconds];
    unsigned receiverCount=0,groupCount=0;int64_t start=0,frequency=0;
    // Reset only after original admitted writers drain. Does not reinitialize a held lock.
    void Reset(int64_t qpc,int64_t hz)noexcept{
        start=qpc;frequency=hz;receiverCount=groupCount=0;
        for(auto& r:receivers)r={};for(auto& g:groups){g.used=false;g.key={};for(auto& b:g.bins)b={};}
        for(unsigned n=0;n<Seconds;++n){all[n].Reset();lockOverflow[n].Reset();receiverOverflow[n].Reset();groupOverflow[n].Reset();}
    }
    static uint64_t Hash(const Key& k)noexcept{
        uint64_t h=k.receiverToken^(k.window<<1)^(uint64_t(k.thread)<<32)^k.caller;
        h^=uint64_t(k.eventKey)*0x9e3779b1u;h^=uint64_t(k.vtableRva)<<13;h^=uint64_t(k.fallbackRva)<<21;
        h^=uint64_t(k.eventKnown)<<3;h^=uint64_t(k.windowSource)<<6;h^=h>>33;h*=0xff51afd7ed558ccdull;return h^(h>>33);
    }
    void Add(const Metadata& m,uint64_t window,uint32_t thread,uint32_t caller,uint32_t windowSource,int64_t begin,int64_t end)noexcept{
        const DWORD error=GetLastError();
        if(frequency<=0||begin<start){SetLastError(error);return;}
        const auto n=uint64_t(begin-start)/uint64_t(frequency);if(n>=Seconds){SetLastError(error);return;}
        const uint64_t ticks=end>=begin?uint64_t(end-begin):0;all[n].Add(ticks);
        // A failed one-shot try-lock loses only grouping, never totals. No waits,
        // spins, allocations, pointer dereferences or callbacks under this lock.
        if(!TryAcquireSRWLockExclusive(&lock)){lockOverflow[n].Add(ticks);SetLastError(error);return;}
        uint64_t token=0;
        if(m.receiver){
            const auto at=(m.receiver>>3)%ReceiverSlots;
            for(unsigned probe=0;probe<ReceiverSlots;++probe){const auto index=(at+probe)%ReceiverSlots;auto& r=receivers[index];
                if(r.address==m.receiver){token=index+1;break;}
                if(!r.address){r.address=m.receiver;token=index+1;++receiverCount;break;}}
            if(!token){receiverOverflow[n].Add(ticks);ReleaseSRWLockExclusive(&lock);SetLastError(error);return;}
        }
        Key key{token,window,thread,caller,windowSource,m.eventKey,m.eventKnown,m.vtableRva,m.vtableKnown,m.fallbackRva,m.fallbackKnown};
        const auto at=Hash(key)%GroupSlots;Group* found=nullptr;
        for(unsigned probe=0;probe<GroupProbes;++probe){auto& g=groups[(at+probe)%GroupSlots];
            if(g.used&&g.key==key){found=&g;break;}if(!g.used){g.used=true;g.key=key;++groupCount;found=&g;break;}}
        if(found){auto& b=found->bins[n];++b.count;b.ticks+=ticks;if(ticks>b.maxTicks)b.maxTicks=ticks;}
        else groupOverflow[n].Add(ticks);
        ReleaseSRWLockExclusive(&lock);SetLastError(error);
    }
    bool WriteCsv(FILE* f)const noexcept{
        if(!f)return false;
        fprintf(f,"# receiver_tokens=capture_local_pointer_equality_only_address_reuse_not_lifetime\n# receiver_slots=%u\n# receiver_group_slots=%u\n# receiver_group_probe_limit=%u\n# receiver_dictionary_count=%u\n# receiver_group_count=%u\n",ReceiverSlots,GroupSlots,GroupProbes,receiverCount,groupCount);
        fprintf(f,"# receiver_metadata_reads=admitted_content_scope_only_SEH_and_LastError_preserved\n# receiver_event_key=raw_uint32_at_event_plus_8_no_semantic_label\n# receiver_vtable_range=host_rdata_0x43ec000_0x51903f8\n# fallback_callback_policy=only_proven_vtable_0x45a41d8_slot_0x160_snapshot_not_execution\n# fallback_callback_range=host_text_0x1000_0x43eb2bc\n# receiver_aggregation=all_admitted_kind2_independent_of_detail_quota\n# receiver_overflow_partition=all_equals_group_plus_lock_overflow_plus_receiver_overflow_plus_group_overflow\n# receiver_rows=all;group;lock_overflow;receiver_overflow;group_overflow\n");
        fprintf(f,"row_type,second,receiver_token,actual_hwnd,thread,caller_rva,window_source,event_key,event_known,vtable_rva,vtable_known,fallback_callback_rva,fallback_callback_known,count,inclusive_ticks,max_ticks\n");
        const auto total=[&](const char* type,unsigned n,const BrushLabSummary::AtomicBin& b){fprintf(f,"%s,%u,0,0,0,0,0,0,0,0,0,0,0,%llu,%llu,%llu\n",type,n,b.count.load(),b.ticks.load(),b.maxTicks.load());};
        for(unsigned n=0;n<Seconds;++n){total("all",n,all[n]);total("lock_overflow",n,lockOverflow[n]);total("receiver_overflow",n,receiverOverflow[n]);total("group_overflow",n,groupOverflow[n]);}
        for(const auto& g:groups)if(g.used)for(unsigned n=0;n<Seconds;++n){const auto& b=g.bins[n];if(!b.count)continue;const auto& k=g.key;
            fprintf(f,"group,%u,%llu,%llu,%u,%u,%u,%u,%u,%u,%u,%u,%u,%llu,%llu,%llu\n",n,k.receiverToken,k.window,k.thread,k.caller,k.windowSource,k.eventKey,k.eventKnown,k.vtableRva,k.vtableKnown,k.fallbackRva,k.fallbackKnown,b.count,b.ticks,b.maxTicks);}
        return ferror(f)==0;
    }
};
}
