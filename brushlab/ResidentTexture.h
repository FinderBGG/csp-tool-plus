#pragma once
#include "OwnedBrushCommand.h"
#include "GpuBatchStages.h"
#include "AdjacentSampledFields.h"
#include "ReadbackSubmission.h"
#include "CoverageFormats.h"
#include <algorithm>
#include <array>

namespace BrushLabSharedGpu {
enum class TexturePlane { Tip, Paper };

struct TextureStats {
    uint64_t uploads = 0;
    uint64_t identityReuses = 0;
    uint64_t identityBytes = 0;
    uint64_t contentChecks = 0;
    uint64_t equalContentReuses = 0;

    void AddDifference(const TextureStats& before, const TextureStats& after) noexcept {
        uploads += after.uploads - before.uploads;
        identityReuses += after.identityReuses - before.identityReuses;
        identityBytes += after.identityBytes - before.identityBytes;
        contentChecks += after.contentChecks - before.contentChecks;
        equalContentReuses += after.equalContentReuses - before.equalContentReuses;
    }
};

// Only successful worker results describe the input and readback operations they used.
struct PixelTransfer {
    bool known=false,zeroInput=false,alignedReadback=false,mappedInput=false;
    uint32_t mappedRowCount=0;
    bool narrowDispatch=false,sampledField=false;
    uint32_t existingUploadedBytes=0,readbackBytes=0;
    FieldFormat fieldFormat=FieldFormat::None;
    uint32_t rowUploadBytes=0;
    bool sharedBlend=false;
};

struct PixelTransferCounts {
    FieldFormatTotals fieldFormats;
    uint64_t classifiedBatches=0,classifiedPixels=0;
    uint64_t zeroInputBatches=0,zeroInputPixels=0;
    uint64_t alignedBatches=0,alignedPixels=0;
    uint64_t mappedBatches=0,mappedPixels=0;
    uint64_t rowTableBatches=0,rowTableRows=0,rowTablePixels=0;
    uint64_t rowUploadBatches=0,rowUploadRows=0,rowUploadBytes=0,compactRowBatches=0,compactRowCount=0;
    uint64_t narrowBatches=0,narrowRows=0,narrowPixels=0;
    uint64_t sharedBlendBatches=0,sharedBlendRows=0,sharedBlendPixels=0;
    uint64_t fieldBatches=0,fieldRows=0,fieldPixels=0,fieldInputBytes=0,fieldReadBytes=0;

    void Record(PixelTransfer transfer,size_t pixels) noexcept {
        if (!transfer.known) return;
        ++classifiedBatches; classifiedPixels+=pixels;
        if (transfer.zeroInput) {++zeroInputBatches;zeroInputPixels+=pixels;}
        if (transfer.alignedReadback) {++alignedBatches;alignedPixels+=pixels;}
        if (transfer.mappedInput) {++mappedBatches;mappedPixels+=pixels;}
        if (transfer.rowUploadBytes) {
            ++rowUploadBatches;
            rowUploadRows+=transfer.mappedRowCount;
            rowUploadBytes+=transfer.rowUploadBytes;
            if (transfer.rowUploadBytes<transfer.mappedRowCount*sizeof(BrushGpuCompute::Row)) {
                ++compactRowBatches;
                compactRowCount+=transfer.mappedRowCount;
            }
        }
        if(transfer.sampledField) {
            if(transfer.sharedBlend) {
                ++sharedBlendBatches;
                sharedBlendRows+=transfer.mappedRowCount;
                sharedBlendPixels+=pixels;
            }
            fieldFormats.Record(transfer.fieldFormat,transfer.mappedRowCount,pixels,transfer.readbackBytes);
            ++fieldBatches;fieldRows+=transfer.mappedRowCount;fieldPixels+=pixels;
            fieldInputBytes+=transfer.existingUploadedBytes;fieldReadBytes+=transfer.readbackBytes;
        }
        if (transfer.mappedRowCount && transfer.mappedInput) {
            ++rowTableBatches;rowTableRows+=transfer.mappedRowCount;rowTablePixels+=pixels;
            if(transfer.narrowDispatch){++narrowBatches;narrowRows+=transfer.mappedRowCount;narrowPixels+=pixels;}
        }
    }
};

struct TexturePairStats {
    TextureStats tip;
    TextureStats paper;
    uint64_t fixedPaperDispatches = 0;
    ReadbackPath lastReadback = ReadbackPath::Unreported;
    PixelTransfer lastTransfer{};
    bool lastFixedPaper = false;
};

struct PaperProgramCounts {
    uint64_t fixedBatches = 0, fixedPixels = 0;
    uint64_t genericBatches = 0, genericPixels = 0;

    void Record(bool fixed, size_t pixels) noexcept {
        if (fixed) {
            ++fixedBatches;
            fixedPixels += pixels;
        } else {
            ++genericBatches;
            genericPixels += pixels;
        }
    }
};

struct CompletedTextureWork {
    struct OwnerDeadlineCounts {
        uint64_t beforeQueue=0,stillQueued=0,workerClaimed=0,doneByLock=0,beforePublication=0;
    } deadlines;
    uint64_t completed = 0;
    TexturePairStats planes;
    PaperProgramCounts calculatedPrograms;
    PaperProgramCounts publishedPrograms;
    GpuStageTotals phases;
    AdjacentFieldStats adjacent;
    ReadbackCounts calculatedReadbacks,publishedReadbacks;
    PixelTransferCounts calculatedTransfers,publishedTransfers;
};

// One worker and one D3D input slot own each instance. Holding the Resources
// keeps the previous immutable vector alive, including during address comparison.
class ResidentTexture {
    using Owner = std::shared_ptr<const BrushLabOwned::Resources>;
    TexturePlane plane_;
    Owner uploaded_;
    TextureStats stats_;

    const std::vector<uint32_t>& Values(const Owner& owner) const noexcept {
        const auto input = owner->Input();
        return plane_ == TexturePlane::Tip ? input.tip : input.paper;
    }
public:
    explicit ResidentTexture(TexturePlane plane) noexcept : plane_(plane) {}
    const TextureStats& Stats() const noexcept { return stats_; }

    template<class Upload>
    bool Bind(const Owner& current, size_t capacity, Upload&& upload) {
        if (!current) throw std::invalid_argument("Missing owned texture");
        const auto& values = Values(current);
        if (values.empty()) throw std::invalid_argument("Empty owned texture");
        if (uploaded_ && capacity >= values.size()) {
            const auto& prior = Values(uploaded_);
            if (&prior == &values) {
                if (uploaded_ != current) uploaded_ = current;
                ++stats_.identityReuses;
                stats_.identityBytes += values.size() * sizeof(uint32_t);
                return true;
            }
            // A previous capture may have compared to a different plane than the
            // device currently holds (e.g. after cancellation). In that case compare here.
            if (prior.size() == values.size() &&
                !(plane_ == TexturePlane::Tip && current->TipKnownDifferentFrom(*uploaded_))) {
                ++stats_.contentChecks;
                if (BrushLabOwned::Resources::Equal(prior, values)) {
                    uploaded_ = current;
                    ++stats_.equalContentReuses;
                    return true;
                }
            }
        }
        // Upload may replace or partially update the slot before throwing.
        uploaded_.reset();
        upload(values);
        uploaded_ = current;
        ++stats_.uploads;
        return false;
    }
};

// 8-slot LRU resident cache for GPU tip planes, caching grayless classification per slot.
class ResidentTipCache {
public:
    static constexpr size_t Capacity = 8;
    struct Binding {
        size_t slot = 0;
        bool reused = false;
        bool grayless = false;
    };
private:
    using Owner = std::shared_ptr<const BrushLabOwned::Resources>;
    struct Entry {
        Owner uploaded;
        uint64_t lastUsed = 0;
        bool grayless = false;
    };
    std::array<Entry, Capacity> entries_{};
    uint64_t useCounter_ = 0;
    TextureStats stats_{};

    static const std::vector<uint32_t>& Values(const Owner& owner) noexcept {
        return owner->Input().tip;
    }
    static bool ComputeGrayless(const std::vector<uint32_t>& tip) noexcept {
        return std::none_of(tip.begin(), tip.end(), [](uint32_t v) { return (v & 255u) && (v >> 8); });
    }
public:
    const TextureStats& Stats() const noexcept { return stats_; }

    template<class CapacityOf, class Upload>
    Binding Bind(const Owner& current, CapacityOf&& slotCapacity, Upload&& upload) {
        if (!current) throw std::invalid_argument("Missing owned texture");
        const auto& values = Values(current);
        if (values.empty()) throw std::invalid_argument("Empty owned texture");

        for (size_t i = 0; i < Capacity; ++i) {
            auto& e = entries_[i];
            if (e.uploaded && slotCapacity(i) >= values.size()) {
                const auto& prior = Values(e.uploaded);
                if (&prior == &values) {
                    if (e.uploaded != current) e.uploaded = current;
                    e.lastUsed = ++useCounter_;
                    ++stats_.identityReuses;
                    stats_.identityBytes += values.size() * sizeof(uint32_t);
                    return {i, true, e.grayless};
                }
            }
        }

        size_t order[Capacity]{};
        size_t candidates = 0;
        for (size_t i = 0; i < Capacity; ++i) {
            if (entries_[i].uploaded && slotCapacity(i) >= values.size() &&
                Values(entries_[i].uploaded).size() == values.size() &&
                !current->TipKnownDifferentFrom(*entries_[i].uploaded)) {
                order[candidates++] = i;
            }
        }
        std::sort(order, order + candidates, [&](size_t a, size_t b) {
            return entries_[a].lastUsed > entries_[b].lastUsed;
        });
        for (size_t k = 0; k < candidates; ++k) {
            const size_t i = order[k];
            auto& e = entries_[i];
            ++stats_.contentChecks;
            if (BrushLabOwned::Resources::Equal(Values(e.uploaded), values)) {
                e.uploaded = current;
                e.lastUsed = ++useCounter_;
                ++stats_.equalContentReuses;
                return {i, true, e.grayless};
            }
        }

        size_t victim = 0;
        for (size_t i = 0; i < Capacity; ++i) {
            if (!entries_[i].uploaded) { victim = i; break; }
            if (entries_[i].lastUsed < entries_[victim].lastUsed) victim = i;
        }
        // Upload may replace or partially update the slot before throwing.
        entries_[victim].uploaded.reset();
        entries_[victim].lastUsed = 0;
        entries_[victim].grayless = false;
        upload(victim, values);
        const bool grayless = ComputeGrayless(values);
        entries_[victim].uploaded = current;
        entries_[victim].lastUsed = ++useCounter_;
        entries_[victim].grayless = grayless;
        ++stats_.uploads;
        return {victim, false, grayless};
    }
};
}
