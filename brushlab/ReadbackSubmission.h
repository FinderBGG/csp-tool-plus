#pragma once
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <stdexcept>

namespace BrushLabSharedGpu {
enum class ReadbackPath { Unreported, Immediate, ReadyWithoutFlush, FlushAfterGrace, ImmediateForOwnerDeadline };

// Only the worker calculating this request can see its time limit. The owner
// still performs all publication, cancellation and timeout decisions.
class OwnerReadbackDeadline {
    using Clock=std::chrono::steady_clock;
    using Time=Clock::time_point;
    inline static thread_local Time limit_=Time::max();
    inline static thread_local const std::atomic<bool>* cancelled_=nullptr;
    Time previous_;
    const std::atomic<bool>* previousCancelled_;
public:
    explicit OwnerReadbackDeadline(Time limit, const std::atomic<bool>* cancelled = nullptr) noexcept
        : previous_(limit_), previousCancelled_(cancelled_) {
        limit_=limit;
        cancelled_=cancelled;
    }
    OwnerReadbackDeadline(const OwnerReadbackDeadline&)=delete;
    OwnerReadbackDeadline& operator=(const OwnerReadbackDeadline&)=delete;
    ~OwnerReadbackDeadline() {limit_=previous_; cancelled_=previousCancelled_;}
    static bool Cancelled() noexcept {
        return cancelled_ && cancelled_->load(std::memory_order_acquire);
    }
    static bool CanWaitUntil(Time now,Clock::duration grace) noexcept {
        return !Cancelled() && (limit_==Time::max() || (limit_>now && limit_-now>grace));
    }
    static bool CanWait(Clock::duration grace) noexcept {
        return !Cancelled() && (limit_==Time::max() || CanWaitUntil(Clock::now(),grace));
    }
};

struct ReadbackCounts {
    uint64_t immediate=0,readyWithoutFlush=0,flushAfterGrace=0,unreported=0,immediateForDeadline=0;
    void Record(ReadbackPath path) noexcept {
        switch(path) {
        case ReadbackPath::Immediate: ++immediate; break;
        case ReadbackPath::ImmediateForOwnerDeadline: ++immediate;++immediateForDeadline;break;
        case ReadbackPath::ReadyWithoutFlush: ++readyWithoutFlush; break;
        case ReadbackPath::FlushAfterGrace: ++flushAfterGrace; break;
        case ReadbackPath::Unreported: ++unreported; break;
        }
    }
};

// Owned exclusively by the private D3D worker and reset with its device.
class ReadbackSubmission {
    bool enabled_=false;
    unsigned misses_=0,immediateLeft_=0;
public:
    static constexpr std::chrono::microseconds Grace{20};
    static constexpr std::chrono::microseconds ImmediateDeadlineThreshold{300};
    static constexpr size_t ImmediatePixelThreshold = 16384;
    void Enable(bool enabled) noexcept {
        enabled_=enabled;misses_=0;immediateLeft_=0;
    }
    bool TryWithoutFlush(unsigned waitMode) noexcept {
        if(!enabled_ || waitMode!=0) return false;
        if(!immediateLeft_) return true;
        --immediateLeft_;
        return false;
    }
    static bool GraceElapsed(int64_t elapsed,int64_t frequency) noexcept {
        // 20 us, rounded upwards in the device worker's own QPC ticks.
        constexpr auto unitsPerSecond=1000000/Grace.count();
        return frequency>0 && elapsed>=frequency/unitsPerSecond+(frequency%unitsPerSecond!=0);
    }
    void Returned(ReadbackPath path) noexcept {
        if(path==ReadbackPath::ReadyWithoutFlush) {
            misses_=0;
        } else if(path==ReadbackPath::FlushAfterGrace && ++misses_==3) {
            misses_=0;immediateLeft_=64;
        }
    }
};

// Validate against a known full pixel buffer before letting live work use the new
// submission order. A damaged device or a broken original path still fails startup.
template<class Device,class Probe> void VerifyReadbackSubmission(Device& device,Probe&& exact) {
    device.AllowDeferredReadback(true);
    try { if(exact()) return; } catch(...) {}
    device.AllowDeferredReadback(false);
    if(!exact()) throw std::runtime_error("GPU readback startup pixel check");
}
}
