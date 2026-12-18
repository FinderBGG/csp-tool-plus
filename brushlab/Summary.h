#pragma once
#include <atomic>
#include <cstdint>

// Inclusive wall time, never CPU time. The entry second owns the entire scope,
// including any tail beyond stop/deadline. Detail sampling is first 1024 entries
// in each second, not uniform statistical sampling. Aggregates include all entries.
namespace BrushLabSummary {
constexpr unsigned Seconds=45, Slots=2048, ProbeLimit=32, Kinds=11, SamplesPerSecond=1024;
struct Key {
    uint64_t window=0,objectWindow=0; uint32_t thread=0,kind=0,parentKind=0,callerRva=0,message=0,messageKnown=0,windowSource=0,flags=0,suppressed=0,deferred=0;
    bool operator==(const Key& r) const noexcept {
        return window==r.window&&objectWindow==r.objectWindow&&thread==r.thread&&kind==r.kind&&parentKind==r.parentKind&&callerRva==r.callerRva&&message==r.message&&messageKnown==r.messageKnown&&windowSource==r.windowSource&&flags==r.flags&&suppressed==r.suppressed&&deferred==r.deferred;
    }
};
struct Bin {uint64_t count=0,ticks=0,maxTicks=0;};
struct Group {std::atomic<unsigned> state{0};Key key{};Bin bins[Seconds]{};};
struct AtomicBin {
    std::atomic<uint64_t> count{0},ticks{0},maxTicks{0};
    void Reset() noexcept {count=0;ticks=0;maxTicks=0;}
    void Add(uint64_t n) noexcept {
        count.fetch_add(1,std::memory_order_relaxed);ticks.fetch_add(n,std::memory_order_relaxed);
        auto old=maxTicks.load(std::memory_order_relaxed);
        while(old<n&&!maxTicks.compare_exchange_weak(old,n,std::memory_order_relaxed)){}
    }
};
struct Totals {
    Group groups[Slots];AtomicBin all[Seconds][Kinds];
    std::atomic<uint32_t> sampleRequests[Seconds]{};
    std::atomic<uint64_t> ungrouped{0},outside{0};int64_t start=0,frequency=0;
    void Reset(int64_t qpc,int64_t hz) noexcept {
        start=qpc;frequency=hz;ungrouped=0;outside=0;
        for(auto& g:groups){g.state=0;g.key={};for(auto& b:g.bins)b={};}
        for(auto& r:all)for(auto& b:r)b.Reset();for(auto& n:sampleRequests)n=0;
    }
    unsigned Second(int64_t begin) const noexcept {
        if(frequency<=0||begin<start)return Seconds;
        const auto n=uint64_t(begin-start)/uint64_t(frequency);return n<Seconds?unsigned(n):Seconds;
    }
    bool Sample(unsigned n) noexcept {return n<Seconds&&sampleRequests[n].fetch_add(1,std::memory_order_relaxed)<SamplesPerSecond;}
    static uint32_t Hash(const Key& k) noexcept {
        uint64_t h=k.window^k.objectWindow^(uint64_t(k.thread)<<32)^uint64_t(k.kind)*0x9e3779b1u;
        h^=uint64_t(k.parentKind)<<11;h^=uint64_t(k.callerRva)*0xc2b2ae35u;
        h^=uint64_t(k.suppressed)<<23;h^=uint64_t(k.deferred)<<25;h^=uint64_t(k.message)*0x85ebca6bu;h^=uint64_t(k.flags)<<17;h^=uint64_t(k.windowSource)<<9;
        h^=h>>33;h*=0xff51afd7ed558ccdull;h^=h>>33;return uint32_t(h);
    }
    Group* Find(const Key& key) noexcept {
        const auto at=Hash(key)%Slots;
        for(unsigned n=0;n<ProbeLimit;++n){auto& g=groups[(at+n)%Slots];auto s=g.state.load(std::memory_order_acquire);
            if(s==2&&g.key==key)return &g;
            if(s==0&&g.state.compare_exchange_strong(s,1,std::memory_order_acq_rel)){
                g.key=key;g.state.store(2,std::memory_order_release);return &g;}}
        return nullptr;
    }
    void Add(const Key& key,int64_t begin,int64_t end) noexcept {
        const auto n=Second(begin);if(n>=Seconds){++outside;return;}
        const auto ticks=end>=begin?uint64_t(end-begin):0;all[n][key.kind<Kinds?key.kind:0].Add(ticks);
        auto* g=Find(key);if(!g){++ungrouped;return;}
        // Thread is part of the key; readers only run after admitted writers drain.
        auto& b=g->bins[n];++b.count;b.ticks+=ticks;if(ticks>b.maxTicks)b.maxTicks=ticks;
    }
};
}
