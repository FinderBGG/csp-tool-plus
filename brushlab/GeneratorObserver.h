#pragma once
#include <windows.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include "Summary.h"

// Single bounded capture dictionary. Raw object/bitmap addresses never leave it.
// Add owns an admitted writer; Reset/WriteCsv require every writer drained.
namespace BrushLabGeneratorObserver {
constexpr unsigned Seconds=45,Kinds=3,Slots=2048,Probes=64,Tokens=256,Fields=19;
enum Field:unsigned {Kind,ReceiverToken,BitmapToken,Window,WindowSource,Thread,Caller,Depth,
    EventKey,EventKnown,Vtable,VtableKnown,LayoutWidth,LayoutHeight,LayoutKnown,BitmapWidth,BitmapHeight,BitmapKnown,Reserved};
struct Observation {uintptr_t receiver=0,bitmap=0;uint64_t fields[Fields]{};};
struct Key {uint64_t fields[Fields]{};bool operator==(const Key& other)const noexcept{for(unsigned n=0;n<Fields;++n)if(fields[n]!=other.fields[n])return false;return true;}};
struct AtomicBin {BrushLabSummary::AtomicBin time;std::atomic<uint64_t> abnormal{0};
    void Reset()noexcept{time.Reset();abnormal=0;}void Add(uint64_t ticks,bool exception)noexcept{time.Add(ticks);if(exception)++abnormal;}};
struct Bin {uint64_t count=0,ticks=0,maxTicks=0,abnormal=0;void Add(uint64_t elapsed,bool exception)noexcept{++count;ticks+=elapsed;if(elapsed>maxTicks)maxTicks=elapsed;if(exception)++abnormal;}};
struct Group {bool used=false;Key key{};Bin bins[Seconds]{};};
struct Totals {
    SRWLOCK lock=SRWLOCK_INIT;
    uintptr_t receivers[Tokens]{},bitmaps[Tokens]{};Group groups[Slots]{};
    AtomicBin all[Seconds][Kinds],lockOverflow[Seconds][Kinds],receiverOverflow[Seconds][Kinds],bitmapOverflow[Seconds][Kinds],groupOverflow[Seconds][Kinds];
    unsigned receiverCount=0,bitmapCount=0,groupCount=0;int64_t start=0,frequency=0;
    void Reset(int64_t begin,int64_t hz)noexcept{
        start=begin;frequency=hz;receiverCount=bitmapCount=groupCount=0;
        for(auto& value:receivers)value=0;for(auto& value:bitmaps)value=0;
        for(auto& group:groups){group.used=false;group.key={};for(auto& bin:group.bins)bin={};}
        for(unsigned s=0;s<Seconds;++s)for(unsigned k=0;k<Kinds;++k){all[s][k].Reset();lockOverflow[s][k].Reset();receiverOverflow[s][k].Reset();bitmapOverflow[s][k].Reset();groupOverflow[s][k].Reset();}
    }
    static uint64_t Token(uintptr_t pointer,uintptr_t (&dictionary)[Tokens],unsigned& used)noexcept{
        if(!pointer)return 0;const auto at=(pointer>>3)%Tokens;
        for(unsigned n=0;n<Tokens;++n){const auto slot=(at+n)%Tokens;if(dictionary[slot]==pointer)return slot+1;
            if(!dictionary[slot]){dictionary[slot]=pointer;++used;return slot+1;}}
        return 0;
    }
    void Add(const Observation& input,int64_t begin,int64_t end,bool exceptional)noexcept{
        const DWORD error=GetLastError();const auto kind=input.fields[Kind];
        if(frequency<=0||begin<start||kind<1||kind>Kinds){SetLastError(error);return;}
        const auto second=uint64_t(begin-start)/uint64_t(frequency);if(second>=Seconds){SetLastError(error);return;}
        const auto k=unsigned(kind-1);const auto elapsed=end>=begin?uint64_t(end-begin):0;all[second][k].Add(elapsed,exceptional);
        if(!TryAcquireSRWLockExclusive(&lock)){lockOverflow[second][k].Add(elapsed,exceptional);SetLastError(error);return;}
        Key key;for(unsigned n=0;n<Fields;++n)key.fields[n]=input.fields[n];
        key.fields[ReceiverToken]=Token(input.receiver,receivers,receiverCount);
        if(input.receiver&&!key.fields[ReceiverToken]){receiverOverflow[second][k].Add(elapsed,exceptional);ReleaseSRWLockExclusive(&lock);SetLastError(error);return;}
        key.fields[BitmapToken]=Token(input.bitmap,bitmaps,bitmapCount);
        if(input.bitmap&&!key.fields[BitmapToken]){bitmapOverflow[second][k].Add(elapsed,exceptional);ReleaseSRWLockExclusive(&lock);SetLastError(error);return;}
        uint64_t hash=1469598103934665603ull;for(auto value:key.fields){hash^=value;hash*=1099511628211ull;}
        Group* found=nullptr;for(unsigned n=0;n<Probes;++n){auto& group=groups[(hash+n)%Slots];
            if(group.used&&group.key==key){found=&group;break;}if(!group.used){group.used=true;group.key=key;++groupCount;found=&group;break;}}
        if(found)found->bins[second].Add(elapsed,exceptional);else groupOverflow[second][k].Add(elapsed,exceptional);
        ReleaseSRWLockExclusive(&lock);SetLastError(error);
    }
    bool WriteCsv(FILE* file)const noexcept{
        if(!file)return false;
        fprintf(file,"# generator_kinds=1:preview_method;2:nested_generation;3:scale_negotiation\n# generator_tokens=capture_local_pointer_equality_not_lifetime_or_content_identity\n# generator_admission=independent_preview_entry_45s_then_same_thread_TLS_same_self_exact_nested_caller\n# generator_layout_unit=native_layout_units_not_assumed_device_pixels\n# generator_bitmap_dimensions=exact_generation_return_frame_S_plus_0x70_bitmap_plus_0x60_0x64\n# generator_partition=all_equals_group_plus_lock_overflow_plus_receiver_overflow_plus_bitmap_overflow_plus_group_overflow\n# generator_metadata=read_only_SEH_LastError_preserved_no_native_getter_calls\n# generator_entry_rva=0x1be4c90\n# generator_generation_return_rva=0x1be5351\n# generator_scale_return_rva=0x1be4f3e\n# generator_slots=%u\n# generator_probe_limit=%u\n# generator_receiver_slots=%u\n# generator_bitmap_slots=%u\n# generator_receiver_count=%u\n# generator_bitmap_count=%u\n# generator_group_count=%u\n",Slots,Probes,Tokens,Tokens,receiverCount,bitmapCount,groupCount);
        fprintf(file,"row_type,second,kind,receiver_token,bitmap_token,actual_hwnd,window_source,thread,caller_rva,depth,event_key,event_known,vtable_rva,vtable_known,layout_width,layout_height,layout_known,bitmap_width,bitmap_height,bitmap_known,count,inclusive_ticks,max_ticks,exceptional_exits\n");
        const auto total=[&](const char* type,unsigned second,unsigned k,const AtomicBin& bin){fprintf(file,"%s,%u,%u,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,%llu,%llu,%llu,%llu\n",type,second,k+1,bin.time.count.load(),bin.time.ticks.load(),bin.time.maxTicks.load(),bin.abnormal.load());};
        for(unsigned s=0;s<Seconds;++s)for(unsigned k=0;k<Kinds;++k){total("all",s,k,all[s][k]);total("lock_overflow",s,k,lockOverflow[s][k]);total("receiver_overflow",s,k,receiverOverflow[s][k]);total("bitmap_overflow",s,k,bitmapOverflow[s][k]);total("group_overflow",s,k,groupOverflow[s][k]);}
        for(const auto& group:groups)if(group.used)for(unsigned s=0;s<Seconds;++s){const auto& bin=group.bins[s];if(!bin.count)continue;const auto* f=group.key.fields;
            fprintf(file,"group,%u",s);for(unsigned n=0;n<Reserved;++n){if(n==LayoutWidth||n==LayoutHeight||n==BitmapWidth||n==BitmapHeight)fprintf(file,",%lld",int64_t(f[n]));else fprintf(file,",%llu",f[n]);}
            fprintf(file,",%llu,%llu,%llu,%llu\n",bin.count,bin.ticks,bin.maxTicks,bin.abnormal);}
        return ferror(file)==0;
    }
};
}
