#include "TransformVisualPreview.h"
#include <array>
#include <atomic>
#include <cmath>
#include <mutex>

namespace TransformVisualPreview {
namespace {
constexpr unsigned capacity=8;
struct Lease {
    // The mutex protects publication, identity selection, and worker references.
    // Per-sampler reads use atomics; a worker reference pins its slot even if
    // cancellation destroys the parent scope before a delayed worker returns.
    std::atomic<uint64_t> serial{0}, generation{0};
    std::atomic<bool> active{false}, allowed{false}, modified{false};
    uintptr_t renderer=0, view=0;
    unsigned workers=0;
};
std::array<Lease,capacity> leases;
std::mutex registry;
std::atomic<uint32_t> activeLeases{0};
std::atomic<uint64_t> epoch{1}, serialSource{1};
std::atomic<bool> enabled{false};
std::atomic<unsigned> blocked{0};
std::atomic<uint64_t> frames{0},renderers{0},workers{0},eligibleWorkers{0},softened{0},overflows{0},errors{0};
thread_local FrameScope* currentFrame=nullptr;
thread_local WorkerScope* currentWorker=nullptr;
bool PolicyOpen() noexcept {
    return enabled.load(std::memory_order_acquire) && blocked.load(std::memory_order_acquire)==0;
}
void Retire(Lease& lease) noexcept {
    if(!lease.active.load(std::memory_order_relaxed) && lease.workers==0 &&
       lease.serial.load(std::memory_order_relaxed)!=0) {
        lease.renderer=0;
        lease.serial.store(0,std::memory_order_release);
        activeLeases.fetch_sub(1,std::memory_order_acq_rel);
    }
}
}
void SetEnabled(bool value) noexcept {
    enabled.store(value,std::memory_order_release);
    Reset();
}
bool IsEnabled() noexcept { return enabled.load(std::memory_order_acquire); }
void Reset() noexcept { epoch.fetch_add(1,std::memory_order_acq_rel); }
uint64_t Generation() noexcept { return epoch.load(std::memory_order_acquire); }
Counters Snapshot() noexcept {
    return {frames.load(),renderers.load(),workers.load(),eligibleWorkers.load(),
            softened.load(),overflows.load(),errors.load()};
}
FrameScope::FrameScope(uintptr_t view,bool allowed) noexcept
    :previous_(currentFrame),view_(view),generation_(Generation()),
     allowed_(allowed && view!=0 && PolicyOpen()) {
    currentFrame=this;
    frames.fetch_add(1,std::memory_order_relaxed);
}
FrameScope::~FrameScope() { currentFrame=previous_; }
bool CanOpenRendererFrame() noexcept {
    return currentFrame && currentFrame->allowed_ && currentFrame->view_ &&
        currentFrame->generation_==Generation() && PolicyOpen();
}
uintptr_t CurrentFrameViewIdentity() noexcept { return currentFrame?currentFrame->view_:0; }

RendererScope::RendererScope(uintptr_t renderer) noexcept :frame_(currentFrame) {
    renderers.fetch_add(1,std::memory_order_relaxed);
    if(!renderer) return;
    try {
        std::lock_guard<std::mutex> guard(registry);
        for(unsigned i=0;i<capacity;++i) if(leases[i].serial.load(std::memory_order_acquire)==0) {
            auto& lease=leases[i];
            const uint64_t generation=Generation();
            const bool allow=CanOpenRendererFrame();
            serial_=serialSource.fetch_add(1,std::memory_order_relaxed);
            if(serial_==0) serial_=serialSource.fetch_add(1,std::memory_order_relaxed);
            lease.renderer=renderer;
            lease.view=frame_?frame_->view_:0;
            lease.workers=0;
            lease.generation.store(generation,std::memory_order_relaxed);
            lease.allowed.store(allow,std::memory_order_relaxed);
            lease.modified.store(false,std::memory_order_relaxed);
            lease.active.store(true,std::memory_order_relaxed);
            lease.serial.store(serial_,std::memory_order_release);
            activeLeases.fetch_add(1,std::memory_order_acq_rel);
            slot_=i;
            return;
        }
        overflows.fetch_add(1,std::memory_order_relaxed);
    } catch(...) { errors.fetch_add(1,std::memory_order_relaxed); }
    // A missing denial lease must never expose an eligible outer renderer.
    blocked.fetch_add(1,std::memory_order_acq_rel);
    overflowBarrier_=true;
}
bool RendererScope::WasModified() const noexcept {
    return slot_<capacity && leases[slot_].serial.load(std::memory_order_acquire)==serial_ &&
        leases[slot_].modified.load(std::memory_order_acquire);
}
bool RendererScope::IsAllowed() const noexcept {
    if(slot_>=capacity || !PolicyOpen())return false;
    const auto& lease=leases[slot_];
    return lease.serial.load(std::memory_order_acquire)==serial_ &&
        lease.active.load(std::memory_order_acquire) && lease.allowed.load(std::memory_order_acquire) &&
        lease.generation.load(std::memory_order_acquire)==Generation();
}
RendererScope::~RendererScope() {
    if(slot_<capacity) {
        try {
            std::lock_guard<std::mutex> guard(registry);
            auto& lease=leases[slot_];
            if(lease.serial.load(std::memory_order_acquire)==serial_) {
                lease.active.store(false,std::memory_order_release);
                if(frame_ && lease.modified.load(std::memory_order_acquire)) frame_->modified_=true;
                Retire(lease);
            }
        } catch(...) {
            // Fail closed permanently for this slot; no host object is retained.
            leases[slot_].active.store(false,std::memory_order_release);
            errors.fetch_add(1,std::memory_order_relaxed);
        }
    }
    if(overflowBarrier_) blocked.fetch_sub(1,std::memory_order_acq_rel);
}

WorkerScope::WorkerScope(uintptr_t renderer) noexcept :previous_(currentWorker) {
    currentWorker=this;
    workers.fetch_add(1,std::memory_order_relaxed);
    if(!renderer || activeLeases.load(std::memory_order_acquire)==0) return;
    try {
        std::lock_guard<std::mutex> guard(registry);
        uint64_t newest=0;
        for(unsigned i=0;i<capacity;++i) {
            auto& lease=leases[i];const uint64_t serial=lease.serial.load(std::memory_order_acquire);
            if(serial>newest && lease.renderer==renderer && lease.active.load(std::memory_order_acquire)) {
                newest=serial;slot_=i;
            }
        }
        if(slot_==capacity) return;
        auto& lease=leases[slot_];
        ++lease.workers;
        serial_=newest;
        generation_=lease.generation.load(std::memory_order_acquire);
        view_=lease.view;
        allowed_=lease.allowed.load(std::memory_order_acquire) && generation_==Generation() && PolicyOpen();
        if(allowed_) eligibleWorkers.fetch_add(1,std::memory_order_relaxed);
    } catch(...) {slot_=capacity;errors.fetch_add(1,std::memory_order_relaxed);}
}
WorkerScope::~WorkerScope() {
    currentWorker=previous_;
    if(slot_<capacity) try {
        std::lock_guard<std::mutex> guard(registry);
        auto& lease=leases[slot_];
        if(lease.serial.load(std::memory_order_acquire)==serial_ && lease.workers) {
            --lease.workers;
            Retire(lease);
        }
    } catch(...) {errors.fetch_add(1,std::memory_order_relaxed);}
}
BlockScope::BlockScope() noexcept {blocked.fetch_add(1,std::memory_order_acq_rel);}
BlockScope::~BlockScope() {blocked.fetch_sub(1,std::memory_order_acq_rel);}
int SelectSamplerMode(int mode,double scale) noexcept {
    auto* worker=currentWorker;
    if(mode!=3 || !(scale>1.0) || !std::isfinite(scale) || !worker ||
       !worker->allowed_ || worker->slot_>=capacity || !PolicyOpen() ||
       worker->generation_!=Generation()) return mode;
    // A same-thread nested final/other-view frame also masks an outer worker.
    if(currentFrame && (!currentFrame->allowed_ || currentFrame->view_!=worker->view_ ||
       currentFrame->generation_!=worker->generation_)) return mode;
    auto& lease=leases[worker->slot_];
    if(lease.serial.load(std::memory_order_acquire)!=worker->serial_ ||
       !lease.active.load(std::memory_order_acquire) ||
       !lease.allowed.load(std::memory_order_acquire)) return mode;
    lease.modified.store(true,std::memory_order_release);
    softened.fetch_add(1,std::memory_order_relaxed);
    return 1;
}
}
