#pragma once
#include <cstdint>
namespace BrushLabCoalescer {
// Thread-local, fixed capacity, no allocation, no clock, no deferred requests.
// All new rectangles reach the OS immediately. Only exact successful duplicates
// in one non-reentrant mouse Dispatch may be suppressed.
struct Rect {int32_t left=0,top=0,right=0,bottom=0;
    bool Valid()const noexcept{return left<right&&top<bottom;}
    bool operator==(const Rect& r)const noexcept{return left==r.left&&top==r.top&&right==r.right&&bottom==r.bottom;}};
struct State {
    static constexpr unsigned Capacity=8;
    struct Entry {Rect rectangle{};int32_t result=0;};
    Entry entries[Capacity]{};unsigned count=0,depth=0,barriers=0;
    uint64_t epoch=0,window=0,revision=0;bool eligible=false;
    void Boundary() noexcept {count=0;++revision;}
    void Enter(uint64_t e,uint64_t w,bool allow) noexcept {
        Boundary();++depth;
        if(depth==1){epoch=e;window=w;eligible=e&&w&&allow;}
        else eligible=false; // No restoration of an outer pre-reentry cache.
    }
    void Leave() noexcept {Boundary();if(depth)--depth;if(!depth){eligible=false;window=0;epoch=0;}}
    bool Allows(uint64_t e,uint64_t w) noexcept {
        if(!e||epoch!=e){Boundary();eligible=false;return false;}
        return eligible&&depth==1&&!barriers&&window==w;
    }
    int32_t Find(const Rect& r)const noexcept {for(unsigned i=0;i<count;++i)if(entries[i].rectangle==r)return entries[i].result;return 0;}
    void Remember(const Rect& r,int32_t result,uint64_t e,uint64_t version) noexcept {
        // A native call can synchronously reenter or consume the region. Never
        // seed its pre-call rectangle into the cache after such a boundary.
        if(result&&e==epoch&&version==revision&&eligible&&depth==1&&!barriers&&count<Capacity)entries[count++]={r,result};
    }
};
}
