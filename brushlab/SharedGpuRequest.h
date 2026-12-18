#pragma once
#include "OwnedBrushCommand.h"
#include "SharedGpuScope.h"
#include "OwnerField.h"
#include "ZeroInput.h"
#include <algorithm>
#include <array>
#include <utility>

namespace BrushLabSharedGpu {
using BrushLabOwned::Command;
using BrushLabOwned::Resources;
using BrushLabOwned::Version;
using BrushGpuCompute::Job;
using BrushGpuCompute::Pixel;
using BrushGpuCompute::Row;
using Snapshot = std::shared_ptr<const Command>;

enum class RegionPaperDecision { NotApplicable, SizeChanged, ContentChanged, EqualContent };
enum class FieldMissReason : uint8_t { None, ZeroBefore, NotFixedPaper, Paperless, NotFullNormal, WidthGt128, InvalidAlpha };

struct PreparedRequest {
    Snapshot command;
    Resources::CopyStats planeCopies;
    RegionPaperDecision regionPaper = RegionPaperDecision::NotApplicable;
    BrushLabOwned::GpuPixelCopyStats pixelCopies{};
    BrushLabOwnerField::Input field;
    FieldMissReason fieldMiss = FieldMissReason::None;
};

// One synchronous producer owns this cache. Only immutable Commands cross to
// the worker. A failed or incomplete capture leaves the previous entry intact.
class RequestCache {
    static constexpr size_t TipCacheSlots = 8;
    static constexpr size_t MaxCachedTipTexels = 4 * 1024 * 1024;
    struct TipSlot {
        std::shared_ptr<const std::vector<uint32_t>> plane;
        uint64_t lastUsed = 0;
        bool grayless = false;
    };
    std::shared_ptr<BrushLabOwned::GpuSnapshotPixelPool> pixelPool_;
    Version previousStamp_{};
    std::shared_ptr<const Resources> previous_;
    std::array<TipSlot, TipCacheSlots> tipCache_{};
    uint64_t tipUseCounter_ = 0;

    std::shared_ptr<const std::vector<uint32_t>> FindCachedTip(const std::vector<uint32_t>& tip) noexcept {
        size_t order[TipCacheSlots]{};
        size_t count = 0;
        for (size_t i = 0; i < TipCacheSlots; ++i) {
            if (tipCache_[i].plane && tipCache_[i].plane->size() == tip.size()) order[count++] = i;
        }
        std::sort(order, order + count, [&](size_t a, size_t b) {
            return tipCache_[a].lastUsed > tipCache_[b].lastUsed;
        });
        for (size_t k = 0; k < count; ++k) {
            auto& slot = tipCache_[order[k]];
            if (Resources::Equal(*slot.plane, tip)) {
                slot.lastUsed = ++tipUseCounter_;
                return slot.plane;
            }
        }
        return {};
    }

    void RememberTip(const std::shared_ptr<const std::vector<uint32_t>>& plane) noexcept {
        if (!plane) return;
        for (auto& slot : tipCache_) {
            if (slot.plane == plane) {
                slot.lastUsed = ++tipUseCounter_;
                return;
            }
        }
        size_t totalTexels = plane->size();
        for (const auto& slot : tipCache_) if (slot.plane) totalTexels += slot.plane->size();
        while (totalTexels > MaxCachedTipTexels) {
            size_t oldest = TipCacheSlots;
            for (size_t i = 0; i < TipCacheSlots; ++i) {
                if (tipCache_[i].plane &&
                    (oldest == TipCacheSlots || tipCache_[i].lastUsed < tipCache_[oldest].lastUsed)) {
                    oldest = i;
                }
            }
            if (oldest == TipCacheSlots) break;
            totalTexels -= tipCache_[oldest].plane->size();
            tipCache_[oldest] = {};
        }
        size_t victim = 0;
        for (size_t i = 0; i < TipCacheSlots; ++i) {
            if (!tipCache_[i].plane) { victim = i; break; }
            if (tipCache_[i].lastUsed < tipCache_[victim].lastUsed) victim = i;
        }
        const bool grayless = std::none_of(plane->begin(), plane->end(),
                                           [](uint32_t v) { return (v & 255u) && (v >> 8); });
        tipCache_[victim] = {plane, ++tipUseCounter_, grayless};
    }
public:
    void Reset() noexcept {
        previous_.reset();
        previousStamp_ = {};
        pixelPool_.reset();
        tipCache_ = {};
        tipUseCounter_ = 0;
    }

    PreparedRequest Capture(const Job& job, Version stamp, uint64_t sequence, bool allowField=false) {
        if (job.before.size() < 4096 || job.before.size() > 65536 || !job.after.empty() ||
            job.rows.empty() || job.rows.size() > 256 || job.tip.empty() || job.paper.empty() ||
            job.tip.size() > 1024*1024 || job.paper.size() > 1024*1024 - job.tip.size())
            throw std::invalid_argument("GPU batch bounds");
        const bool sameStamp = previous_ && previousStamp_ == stamp;
        if (sameStamp && previous_->Revision() == UINT64_MAX)
            throw std::overflow_error("GPU resource revision");
        // Exact content can share immutable planes across regions in this session.
        // A new region still gets a new Resources object, stamp, rows and pixel snapshot.
        const bool sameSession = previousStamp_.document == stamp.document &&
                                 previousStamp_.layer == stamp.layer &&
                                 previousStamp_.generation == stamp.generation;
        Resources::CopyStats copies{};
        const auto revision=sameStamp ? previous_->Revision()+1 : 1;
        const auto scope=sameStamp ? Resources::ReuseScope::Resource : Resources::ReuseScope::EqualPlanesForNewRegion;
        auto prior=sameSession ? previous_ : nullptr;
        std::shared_ptr<const std::vector<uint32_t>> cachedTip;
        if (sameStamp && prior && RegionScope::SameBoundTip(job, stamp.stroke) &&
            prior->TipPlane() && prior->TipPlane()->size() == job.tip.size()) {
            // Within the same immutable Region binding, job.tip cannot mutate between flushes.
            cachedTip = prior->TipPlane();
        } else if (sameSession) {
            cachedTip = FindCachedTip(job.tip);
        }
        const auto* source=RegionScope::PaperFor(job,stamp.stroke);
        auto resource=source && (*source)->size()==job.paper.size()
            ? Resources::RefreshCapturedWithTip(1,revision,job.tip,*source,std::move(prior),&copies,scope,std::move(cachedTip))
            : Resources::RefreshWithTip(1,revision,job.tip,job.paper,std::move(prior),&copies,scope,std::move(cachedTip));
        auto pool = sameSession ? pixelPool_ : nullptr;
        BrushLabOwned::GpuPixelCopyStats pixelCopies{};
        Snapshot snapshot;
        BrushLabOwnerField::Input field;
        FieldMissReason fieldMiss = FieldMissReason::None;
        // Adaptive OwnerField routing (Tier 1 RTX 3050 proven):
        // - Blank, same-color layering, or sparse (<25% diff-color translucent) batches win heavily
        //   via OwnerField (0 B/px upload, 2 B/px readback, pure SSE2 0-div blend).
        // - Dense different-color translucent overpainting (>=25% diff-color) routes to GPU Direct
        //   Blend (MappedPixelInput + MappedRowInput), avoiding 86-98us CPU scalar division.
        auto needsHeavyColorBlend = [](const Job& j) noexcept -> bool {
            const size_t n = j.before.size();
            if (!n || j.rows.empty()) return false;
            const uint32_t c0 = j.rows.front().colors[0] & 0x00ffffffu;
            // Odd stride avoids aliasing with power-of-two row widths or periodic pixel patterns.
            const size_t step = (n >= 64 ? (n >> 6) : 1) | 1u;
            size_t diff = 0, samples = 0;
            for (size_t i = 0; i < n && samples < 64; i += step, ++samples) {
                const auto p = j.before[i];
                if (p.alpha > 0 && p.alpha < 32768u && (p.rgb & 0x00ffffffu) != c0) ++diff;
            }
            return diff * 5 >= samples; // >=20% diff-color translucent pixels -> GPU Direct Blend wins
        };
        if (allowField) {
            if (needsHeavyColorBlend(job)) {
                fieldMiss = FieldMissReason::None; // Intentionally routed to faster GPU Direct Blend
            } else {
                auto geometry = std::make_shared<const BrushLabOwnerField::Geometry>(
                    resource,job.rows,job.before.size(),stamp,sequence);
                if (geometry->Eligible()) {
                    if (!BrushLabPixelAlpha::Valid(job.before.data(),job.before.size())) {
                        fieldMiss = FieldMissReason::InvalidAlpha;
                        throw std::invalid_argument("before alpha");
                    }
                    field = std::move(geometry);
                } else {
                    const auto& pl = geometry->Plan();
                    if (!pl.fullNormal) fieldMiss = FieldMissReason::NotFullNormal;
                    else if (pl.maxWidth > 4096) fieldMiss = FieldMissReason::WidthGt128;
                    else if (!job.rows.empty() && job.rows.front().ink[3] == 0) fieldMiss = FieldMissReason::Paperless;
                    else if (!pl.fixedPaper) fieldMiss = FieldMissReason::NotFixedPaper;
                }
            }
        }
        if (!field) {
            if (!pool) pool = std::make_shared<BrushLabOwned::GpuSnapshotPixelPool>();
            snapshot = Command::CaptureGpuPixels(resource,job.rows,job.before,stamp,sequence,pool,pixelCopies);
        }
        auto decision = RegionPaperDecision::NotApplicable;
        if (previous_ && sameSession && !sameStamp) {
            if (copies.paperReused) decision = RegionPaperDecision::EqualContent;
            else if (previous_->Input().paper.size() == job.paper.size()) decision = RegionPaperDecision::ContentChanged;
            else decision = RegionPaperDecision::SizeChanged;
        }
        if (!sameSession) { tipCache_ = {}; tipUseCounter_ = 0; }
        RememberTip(resource->TipPlane());
        pixelPool_ = std::move(pool);
        previous_ = std::move(resource);
        previousStamp_ = stamp;
        return {std::move(snapshot), copies, decision, pixelCopies, std::move(field), fieldMiss};
    }
};

// Views exist only during the device call. Even if the producer moves on or
// cancels this request, the local command owns both textures, rows and input.
struct CommandView final {
    explicit CommandView(const Command& command) noexcept
        :tip(command.Source()->Input().tip),paper(command.Source()->Input().paper),
         rows(command.Rows()),before(command.Before()),resources(command.Source()),rowPlan(command.GpuRows()) {}
    CommandView(const Command&&) = delete;

    const std::vector<uint32_t>& tip;
    const std::vector<uint32_t>& paper;
    const std::vector<Row>& rows;
    const std::vector<Pixel>& before;
    const std::shared_ptr<const Resources>& resources;
    const BrushLabOwned::GpuRowPlan& rowPlan;
};

template<class Device,class... Extra>
std::vector<Pixel> Run(Device& device, Snapshot command,Extra&&... extra) {
    if (!command) throw std::invalid_argument("empty GPU request");
    return device.Run(CommandView(*command),std::forward<Extra>(extra)...);
}
}
