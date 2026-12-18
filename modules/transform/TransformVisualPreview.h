#pragma once
#include <cstdint>

// Pure policy only: no host calls, patches, object dereferences, or hook setup.
// Native glue must bracket the synchronous 246c9b0 batch and every 246cda0
// worker, and must invalidate affected display caches before final rendering.
namespace TransformVisualPreview {
struct Counters {
    uint64_t frames=0, renderers=0, workers=0, eligibleWorkers=0;
    uint64_t softenedSamplers=0, slotOverflow=0, registryErrors=0;
};
void SetEnabled(bool enabled) noexcept;
bool IsEnabled() noexcept;
void Reset() noexcept; // invalidate old work; does not clear counters or live leases
uint64_t Generation() noexcept;
Counters Snapshot() noexcept;
bool CanOpenRendererFrame() noexcept;
uintptr_t CurrentFrameViewIdentity() noexcept; // valid only within caller's borrowed FrameScope

class FrameScope {
public:
    // Construct even when disallowed: nested views/final paths must not inherit.
    FrameScope(uintptr_t borrowedViewIdentity, bool allowedPreviewFrame) noexcept;
    ~FrameScope();
    bool WasModified() const noexcept { return modified_; }
    FrameScope(const FrameScope&)=delete;
    FrameScope& operator=(const FrameScope&)=delete;
private:
    friend class RendererScope;
    friend int SelectSamplerMode(int,double) noexcept;
    friend bool CanOpenRendererFrame() noexcept;
    friend uintptr_t CurrentFrameViewIdentity() noexcept;
    FrameScope* previous_;
    uintptr_t view_;
    uint64_t generation_;
    bool allowed_, modified_=false;
};

class RendererScope {
public:
    // Parent native batch must join its workers before returning. A denied
    // renderer scope is still published as a barrier for the same identity.
    explicit RendererScope(uintptr_t borrowedRendererIdentity) noexcept;
    ~RendererScope();
    bool WasModified() const noexcept;
    bool IsAllowed() const noexcept;
    RendererScope(const RendererScope&)=delete;
    RendererScope& operator=(const RendererScope&)=delete;
private:
    FrameScope* frame_=nullptr;
    uint64_t serial_=0;
    unsigned slot_=8;
    bool overflowBarrier_=false;
};

class WorkerScope {
public:
    // Always bracket the exact native worker, including unknown renderers.
    explicit WorkerScope(uintptr_t borrowedRendererIdentity) noexcept;
    ~WorkerScope();
    WorkerScope(const WorkerScope&)=delete;
    WorkerScope& operator=(const WorkerScope&)=delete;
private:
    friend int SelectSamplerMode(int,double) noexcept;
    WorkerScope* previous_;
    uintptr_t view_=0;
    uint64_t serial_=0, generation_=0;
    unsigned slot_=8;
    bool allowed_=false;
};

class BlockScope {
public:
    // Global temporary barrier for release/restoration, including worker calls.
    BlockScope() noexcept;
    ~BlockScope();
    BlockScope(const BlockScope&)=delete;
    BlockScope& operator=(const BlockScope&)=delete;
};

// Hook glue forwards all other sampler arguments and the original result.
// Native mode 3 becomes verified native alpha-aware mode 1 only when magnified.
int SelectSamplerMode(int nativeMode, double displayScale) noexcept;
}
