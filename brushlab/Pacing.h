#pragma once
#include "Coalescer.h"
#include <cstdint>
namespace BrushLabPacing {
// Exact rectangle set: no bounding-box enlargement and no input/state storage.
struct Queue {
    static constexpr unsigned Capacity=64;
    struct Entry {BrushLabCoalescer::Rect rectangle{};uint64_t requests=0;int64_t first=0;};
    Entry entries[Capacity]{};unsigned count=0;uint64_t requests=0;
    bool Add(const BrushLabCoalescer::Rect& r,int64_t now)noexcept{
        for(unsigned n=0;n<count;++n)if(entries[n].rectangle==r){++entries[n].requests;++requests;return true;}
        if(count==Capacity)return false;entries[count++]={r,1,now};++requests;return true;
    }
    Entry Pop()noexcept{const auto e=entries[0];for(unsigned n=1;n<count;++n)entries[n-1]=entries[n];--count;requests-=e.requests;return e;}
    bool PushFront(const Entry& e)noexcept{if(count==Capacity)return false;for(unsigned n=count;n;--n)entries[n]=entries[n-1];entries[0]=e;++count;requests+=e.requests;return true;}
    int64_t Oldest()const noexcept{return count?entries[0].first:0;}
};
}
