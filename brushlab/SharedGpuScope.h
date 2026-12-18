#pragma once
#include "BrushPaperSource.h"
#include <atomic>
#include <cstdint>

namespace BrushGpuCompute { struct Job; }
namespace BrushLabSmallOwned { struct OwnedCalculator; }
namespace BrushLabSharedGpu {
// Each initialized region owns a distinct calculator. Its number describes
// only that plugin-owned callback lifetime, never a CSP document or tile ID.
class RegionScope {
    inline static std::atomic<uint64_t> next_{1};
    inline static thread_local const RegionScope* current_=nullptr;
    const RegionScope* previous_;
    uint64_t id_;
    const BrushGpuCompute::Job* job_;
    const BrushPaperSource::Binding* binding_;
    const BrushOwnedBatch::Batch* owner_;
public:
    static uint64_t New() noexcept {
        auto id = next_.load(std::memory_order_relaxed);
        while (id != UINT64_MAX) {
            if (next_.compare_exchange_weak(id, id+1, std::memory_order_relaxed)) return id;
        }
        return 0;
    }
    static uint64_t Current() noexcept { return current_ ? current_->id_ : 0; }
    static const BrushPaperSource::Source::Handle* PaperFor(const BrushGpuCompute::Job& job,uint64_t id) noexcept {
        const auto* scope=current_;
        if (!scope || scope->id_!=id || scope->job_!=&job || !scope->binding_) return nullptr;
        return scope->binding_->For(scope->owner_);
    }
    // True only when the live Batch still holds its exact immutable SetProjectedSource
    // binding (no SetSource invalidation occurred between flushes in this Region).
    static bool SameBoundTip(const BrushGpuCompute::Job& job,uint64_t id) noexcept {
        const auto* scope=current_;
        return scope && scope->id_==id && scope->job_==&job && scope->owner_ &&
               scope->binding_ && scope->binding_->ActiveFor(scope->owner_);
    }
private:
    friend struct BrushLabSmallOwned::OwnedCalculator;
    RegionScope(uint64_t id,const BrushGpuCompute::Job* job,
                         const BrushPaperSource::Binding* binding,const BrushOwnedBatch::Batch* owner) noexcept
        : previous_(current_),id_(id),job_(job),binding_(binding),owner_(owner) { current_=this; }
public:
    explicit RegionScope(uint64_t id) noexcept : RegionScope(id,nullptr,nullptr,nullptr) {}
    ~RegionScope() { current_ = previous_; }
    RegionScope(const RegionScope&) = delete;
    RegionScope& operator=(const RegionScope&) = delete;
};
}
