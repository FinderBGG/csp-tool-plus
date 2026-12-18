#pragma once
#include <atomic>
#include <cstdint>

// Capture-only timing accounting. These are inclusive wall times, not CPU
// samples. A group is owned by its Windows thread; readers wait for all writers.
namespace BrushRouteAggregate {
constexpr unsigned Seconds=45, Slots=512, Kinds=8, SamplesPerSecond=1024;
struct Key {
    uint64_t window=0;
    uint32_t thread=0,kind=0,event=0,parentKind=0,parentEvent=0,callerRva=0;
    bool operator==(const Key& r)const noexcept {
        return window==r.window&&thread==r.thread&&kind==r.kind&&event==r.event&&
            parentKind==r.parentKind&&parentEvent==r.parentEvent&&callerRva==r.callerRva;
    }
};
struct Bin {
    uint64_t count=0,ticks=0,maxTicks=0;
};
struct Group {
    std::atomic<unsigned> state{0}; // empty / publishing / ready
    Key key{};
    Bin bins[Seconds]{};
};
struct AtomicBin {
    std::atomic<uint64_t> count{0},ticks{0},maxTicks{0};
    void Reset()noexcept {count=0;ticks=0;maxTicks=0;}
    void Add(uint64_t elapsed)noexcept {
        count.fetch_add(1,std::memory_order_relaxed);ticks.fetch_add(elapsed,std::memory_order_relaxed);
        auto old=maxTicks.load(std::memory_order_relaxed);
        while(old<elapsed&&!maxTicks.compare_exchange_weak(old,elapsed,std::memory_order_relaxed)){}
    }
};
struct Totals {
    Group groups[Slots];
    AtomicBin all[Seconds][Kinds];
    std::atomic<uint32_t> sampleRequests[Seconds]{};
    std::atomic<uint64_t> ungrouped{0},outside{0};
    int64_t start=0,frequency=0;
    void Reset(int64_t qpc,int64_t hz)noexcept {
        start=qpc;frequency=hz;ungrouped=0;outside=0;
        for(auto& g:groups){g.state=0;g.key={};for(auto& b:g.bins)b={};}
        for(auto& row:all)for(auto& b:row)b.Reset();
        for(auto& n:sampleRequests)n=0;
    }
    unsigned Second(int64_t begin)const noexcept {
        if(frequency<=0||begin<start)return Seconds;
        const auto second=static_cast<uint64_t>(begin-start)/static_cast<uint64_t>(frequency);
        return second<Seconds?static_cast<unsigned>(second):Seconds;
    }
    bool Sample(unsigned second)noexcept {
        return second<Seconds&&sampleRequests[second].fetch_add(1,std::memory_order_relaxed)<SamplesPerSecond;
    }
    static uint32_t Hash(const Key& k)noexcept {
        uint64_t h=k.window^(uint64_t(k.thread)<<32)^k.event;
        h^=uint64_t(k.kind)*0x9e3779b1u;h^=uint64_t(k.parentKind)<<11;
        h^=uint64_t(k.parentEvent)*0x85ebca6bu;h^=uint64_t(k.callerRva)*0xc2b2ae35u;
        h^=h>>33;h*=0xff51afd7ed558ccdull;h^=h>>33;
        return static_cast<uint32_t>(h);
    }
    Group* Find(const Key& key)noexcept {
        const auto at=Hash(key)%Slots;
        for(unsigned offset=0;offset<Slots;++offset){
            auto& g=groups[(at+offset)%Slots];auto state=g.state.load(std::memory_order_acquire);
            if(state==2&&g.key==key)return &g;
            if(state==0&&g.state.compare_exchange_strong(state,1,std::memory_order_acq_rel)){
                g.key=key;g.state.store(2,std::memory_order_release);return &g;
            }
        }
        return nullptr;
    }
    void Add(const Key& key,int64_t begin,int64_t end)noexcept {
        const auto second=Second(begin);
        if(second>=Seconds){outside.fetch_add(1,std::memory_order_relaxed);return;}
        const uint64_t elapsed=end>=begin?static_cast<uint64_t>(end-begin):0;
        all[second][key.kind<Kinds?key.kind:0].Add(elapsed);
        auto* group=Find(key);
        if(!group){ungrouped.fetch_add(1,std::memory_order_relaxed);return;}
        // The thread id is part of the key; no two live threads write this bin.
        auto& b=group->bins[second];++b.count;b.ticks+=elapsed;if(elapsed>b.maxTicks)b.maxTicks=elapsed;
    }
};
}
