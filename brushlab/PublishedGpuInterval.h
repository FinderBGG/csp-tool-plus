#pragma once
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstddef>

namespace BrushLabPublicationTime {
struct Totals {
    uint64_t batches=0,pixels=0,nanoseconds=0;
    int64_t lastEnd=0;
    bool invalid=false;
    void Write(FILE* f) const noexcept {
        std::fprintf(f,",\"published_gpu_owner\":{\"batches\":%llu,\"pixels\":%llu,\"ns\":%llu,\"invalid\":%s}",
                     batches,pixels,nanoseconds,invalid?"true":"false");
    }
};

// Both markers already exist on the synchronous submitter. Nested move scopes temporarily mute
// the parent. No worker thread, timer read, input point or deferred publication is added here.
class Scope {
    using Clock=std::chrono::steady_clock;
    inline static thread_local Totals* current_=nullptr;
    Totals* previous_=nullptr;
    bool linked_=false;
public:
    Scope()=default;
    Scope(const Scope&)=delete;
    Scope& operator=(const Scope&)=delete;
    void Bind(Totals* totals) noexcept {previous_=current_;current_=totals;linked_=true;}
    void Close() noexcept {if(linked_){current_=previous_;linked_=false;}}
    ~Scope(){Close();}
    static void Published(Clock::time_point began,Clock::time_point checked,size_t pixels) noexcept {
        auto* v=current_;if(!v)return;
        const auto start=std::chrono::duration_cast<std::chrono::nanoseconds>(began.time_since_epoch()).count();
        const auto finish=std::chrono::duration_cast<std::chrono::nanoseconds>(checked.time_since_epoch()).count();
        if(start<0 || finish<start || (v->batches && start<v->lastEnd)){v->invalid=true;return;}
        v->lastEnd=finish;++v->batches;v->pixels+=pixels;v->nanoseconds+=uint64_t(finish-start);
    }
};
}
