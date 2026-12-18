#pragma once
#include "OwnedBrushCommand.h"
#include "SampleComposite.h"
#include <array>
#include <chrono>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

namespace BrushLabSharedGpu { template<class Driver> class Service; }

namespace BrushLabOwnerField {
using namespace BrushLabOwned;
using Clock = std::chrono::steady_clock;

class WordPool {
    std::mutex mutex_;
    std::array<std::vector<uint8_t>, 2> slots_;
    size_t count_ = 0;
public:
    static constexpr size_t MaxBytes = 65536 * 4;
    std::vector<uint8_t> Take() noexcept {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!count_) return {};
        return std::move(slots_[--count_]);
    }
    void Return(std::vector<uint8_t>&& buffer) noexcept {
        if (buffer.capacity() == 0 || buffer.capacity() > MaxBytes) return;
        buffer.clear();
        std::lock_guard<std::mutex> lock(mutex_);
        if (count_ < slots_.size()) slots_[count_++] = std::move(buffer);
    }
};

class WordBufferScope {
    inline static thread_local std::vector<uint8_t>* current_ = nullptr;
    std::vector<uint8_t>* previous_;
public:
    explicit WordBufferScope(std::vector<uint8_t>* buffer) noexcept : previous_(current_) { current_ = buffer; }
    ~WordBufferScope() { current_ = previous_; }
    WordBufferScope(const WordBufferScope&) = delete;
    WordBufferScope& operator=(const WordBufferScope&) = delete;
    static std::vector<uint8_t> CopyFrom(const uint8_t* data, size_t bytes) {
        std::vector<uint8_t> words;
        if (current_) words.swap(*current_);
        words.assign(data, data + bytes);
        return words;
    }
};

class Geometry final {
    const std::shared_ptr<const Resources> resources_;
    const BrushLabRowUpload::CapturedFieldRows rows_;
    const size_t count_;
    const Version stamp_;
    const uint64_t sequence_;
    const GpuRowPlan plan_;
public:
    Geometry(std::shared_ptr<const Resources> resources, const std::vector<Row>& rows,
             size_t count, Version stamp, uint64_t sequence)
        : resources_(std::move(resources)), rows_(rows), count_(count), stamp_(stamp), sequence_(sequence),
          plan_(Command::PlanFieldGeometry(resources_,rows_,count_,stamp_,sequence_)) {}

    bool Eligible() const noexcept {
        return plan_.fullNormal && plan_.maxWidth >= 1 && plan_.maxWidth <= 4096;
    }
    const auto& Source() const noexcept { return resources_; }
    const auto& Rows() const noexcept { return rows_; }
    const auto& Plan() const noexcept { return plan_; }
    size_t Pixels() const noexcept { return count_; }
    Version Stamp() const noexcept { return stamp_; }
    uint64_t Sequence() const noexcept { return sequence_; }
};
using Input = std::shared_ptr<const Geometry>;

// This worker view can refer only to private geometry and brush textures.
struct View {
    const Input& geometry;
    const BrushLabRowUpload::CapturedFieldRows& rows;
    const std::shared_ptr<const Resources>& resources;
    const std::vector<uint32_t>& tip;
    explicit View(const Input& g)
        : geometry(g), rows(g->Rows()), resources(g->Source()), tip(resources->Input().tip) {}
};

enum class Format { Coverage16, Mixed24, Wide32 };
inline size_t Stride(Format format) noexcept {
    switch (format) {
    case Format::Coverage16: return 2;
    case Format::Mixed24: return 3;
    case Format::Wide32: return 4;
    }
    return 0;
}

enum class BlendStatus { Ready, Expired, BufferUnavailable, Invalid, BadSampleWord };
struct Reply {
    Input geometry;
    Format format;
    std::vector<uint8_t> words;

private:
    template<class Driver> friend class BrushLabSharedGpu::Service;

    // Lives only on the synchronous caller's stack. The worker receives Geometry only.
    struct OwnerBuffer {
        explicit OwnerBuffer(const std::vector<Pixel>& source, std::vector<Pixel>* donor = nullptr) noexcept
            : before(source), donor_(donor && donor->empty() ? donor : nullptr) {
            if (donor_) result.swap(*donor_);
        }
        ~OwnerBuffer() {
            if (donor_ && donor_->empty() && result.capacity() > donor_->capacity()) {
                result.clear();
                result.swap(*donor_);
            }
        }
        OwnerBuffer(const OwnerBuffer&)=delete;
        OwnerBuffer& operator=(const OwnerBuffer&)=delete;
        const std::vector<Pixel>& before;
        std::vector<Pixel> result;
        bool ready=false;
    private:
        std::vector<Pixel>* donor_=nullptr;
    public:
        // SharedGpuRequest already validated before alpha before submitting an OwnerField.
        void Prepare() noexcept {
            try { result.resize(before.size()); }
            catch (...) { return; }
            ready=true;
        }
    };

    bool Matches(const Input& expected, Version stamp, uint64_t sequence, size_t pixels) const noexcept {
        const size_t stride=Stride(format);
        return geometry && geometry==expected && geometry->Stamp()==stamp && geometry->Sequence()==sequence &&
               geometry->Pixels()==pixels && stride && pixels<=SIZE_MAX/4 && words.size()==pixels*stride;
    }

    BlendStatus BlendPrepared(const Input& expected, Version stamp, uint64_t sequence, Clock::time_point deadline,
                              OwnerBuffer& buffer, BrushLabSharedGpu::SampleGroupCounts* groups) const {
        if (Clock::now() >= deadline) return BlendStatus::Expired;
        if (!buffer.ready) return BlendStatus::BufferUnavailable;
        const auto& before=buffer.before;
        if (buffer.result.size()!=before.size() || !Matches(expected,stamp,sequence,before.size()))
            return BlendStatus::Invalid;
        const auto rows = geometry->Rows().ForBlend();
        const bool shared = geometry->Plan().layout == BrushLabRowUpload::Compact::Layout::Shared;
        try {
            switch (format) {
            case Format::Coverage16:
                BrushLabSampled::VectorCompositeInto<uint16_t>(words.data(),rows,before,groups,shared,buffer.result);
                break;
            case Format::Mixed24:
                BrushLabSampled::VectorCompositeInto<BrushLabMixed24::Word>(words.data(),rows,before,groups,shared,buffer.result);
                break;
            case Format::Wide32:
                BrushLabSampled::VectorCompositeInto<uint32_t>(words.data(),rows,before,groups,shared,buffer.result);
                break;
            }
        } catch (const BrushLabSampled::InvalidSampleWord&) {
            return BlendStatus::BadSampleWord;
        }
        if (Clock::now() >= deadline) return BlendStatus::Expired;
        return BlendStatus::Ready;
    }

public:
    BlendStatus Blend(const Input& expected, Version stamp, uint64_t sequence, Clock::time_point deadline,
                      const std::vector<Pixel>& before, std::vector<Pixel>& output,
                      BrushLabSharedGpu::SampleGroupCounts* groups=nullptr) const {
        if (Clock::now()>=deadline) return BlendStatus::Expired;
        if (!Matches(expected,stamp,sequence,before.size())) return BlendStatus::Invalid;
        if (!BrushLabPixelAlpha::Valid(before.data(),before.size())) return BlendStatus::Invalid;
        OwnerBuffer buffer(before, &output);
        buffer.Prepare();
        const auto status = BlendPrepared(expected,stamp,sequence,deadline,buffer,groups);
        if (status == BlendStatus::Ready) output.swap(buffer.result);
        return status;
    }
};
using Result = std::optional<Reply>;
}

