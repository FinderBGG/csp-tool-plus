#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <utility>
#include <vector>

namespace BrushOwnedBatch { class Batch; }
namespace BrushPaperRaster { struct CaptureWork; }

namespace BrushPaperSource {

// This storage contains only the active 8-bit pixels from checked reads. No native
// buffer is retained. The reader hands off its private allocation exactly once.
class Source final {
    std::unique_ptr<const uint8_t[]> pixels_;
    size_t size_;
    Source(std::unique_ptr<uint8_t[]> pixels, size_t size) noexcept
        : pixels_(std::move(pixels)), size_(size) {}
public:
    using Handle = std::shared_ptr<const Source>;
    const uint8_t* data() const noexcept { return pixels_.get(); }
    size_t size() const noexcept { return size_; }

    static Handle Retain(std::unique_ptr<uint8_t[]> pixels, size_t size) noexcept {
        if (!pixels || !size) return {};
        try { return Handle(new Source(std::move(pixels),size)); }
        catch (const std::bad_alloc&) { return {}; }
    }
};

// A projection can only be filled by one checked read or the ordinary untextured
// default. Callers cannot replace its compatibility words independently of its bytes.
class Projection {
    friend class ::BrushOwnedBatch::Batch;
    std::vector<uint32_t> words_;
    Source::Handle source_;
public:
    Projection()=default;
    Projection(const Projection&)=delete;
    Projection& operator=(const Projection&)=delete;
    bool Read(const uint8_t* input,int width,int height,int pitch,size_t limit,
              bool (*copy)(void*,const void*,size_t),BrushPaperRaster::CaptureWork& work);
    void Untextured() { words_.assign(1,0u); source_.reset(); }
};

// Only the Batch installing both halves can issue a binding. Replacing any
// private source revokes the last binding, including copies of its calculator.
// Unrelated or interleaved producers then take the ordinary full comparison.
class Binding {
    friend class ::BrushOwnedBatch::Batch;
    inline static std::atomic<uint64_t> next_{1};
    inline static thread_local uint64_t current_{0};
    const BrushOwnedBatch::Batch* owner_=nullptr;
    Source::Handle source_;
    uint64_t serial_=0;
    static void Invalidate() noexcept { current_=0; }
    Binding(const BrushOwnedBatch::Batch* owner,Source::Handle source) noexcept
        : owner_(owner),source_(std::move(source)) {
        if (!owner_) return;
        auto serial=next_.load(std::memory_order_relaxed);
        while (serial!=UINT64_MAX) {
            if (next_.compare_exchange_weak(serial,serial+1,std::memory_order_relaxed)) {
                serial_=serial;
                current_=serial;
                break;
            }
        }
    }
public:
    Binding()=default;
    bool ActiveFor(const BrushOwnedBatch::Batch* owner) const noexcept {
        return owner && owner==owner_ && serial_ && current_==serial_;
    }
    const Source::Handle* For(const BrushOwnedBatch::Batch* owner) const noexcept {
        return ActiveFor(owner) && source_ ? &source_ : nullptr;
    }
};
}
