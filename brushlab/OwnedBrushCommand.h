#pragma once
#include "OwnedBrushMath.h"
#include "FixedPaperLayout.h"
#include "CapturedFieldRows.h"
#include <algorithm>
#include <memory>
#include <stdexcept>
#include <limits>
#include <cstddef>
#include "OwnedPixelAlpha.h"
#include "GpuSnapshotPixels.h"
#include "BrushPaperSource.h"

namespace BrushLabSharedGpu { class RequestCache; }
namespace BrushLabOwned {
struct Version {
    uint64_t document=0,layer=0,stroke=0,generation=0;
    bool operator==(const Version& b)const noexcept {
        return document==b.document&&layer==b.layer&&stroke==b.stroke&&generation==b.generation;
    }
};

// Copy once per proven resource revision. Private storage cannot retain aliases
// to caller-owned vectors. Native resource-version discovery is NOT implemented.
class Resources {
    friend class ::BrushLabSharedGpu::RequestCache;
    // A user-provided private key prevents external {} construction.
    class ConstructionKey { friend class Resources; ConstructionKey() noexcept {} };
    using Plane=std::shared_ptr<const std::vector<uint32_t>>;
    using PaperHandle=BrushPaperSource::Source::Handle;
    Plane tip_,paper_;
    PaperHandle paperSource_;
    std::weak_ptr<const std::vector<uint32_t>> differentTip_;
    uint64_t identity_,revision_;
    const Plane& TipPlane()const noexcept{return tip_;}
public:
    enum class PaperCheck { First, Owner, Compact, Wide, Mixed, DifferentSize };
    struct CopyStats {
        uint64_t tipBytes=0,paperBytes=0,tipReused=0,paperReused=0;
        PaperCheck paperCheck=PaperCheck::First;
        size_t comparisonBytes=0;
    };
    enum class ReuseScope { Resource, EqualPaperOnly, EqualPlanesForNewRegion };
    Resources(ConstructionKey,uint64_t id,uint64_t revision,Plane tip,Plane paper,PaperHandle source={},
              std::weak_ptr<const std::vector<uint32_t>> differentTip={})
        :tip_(std::move(tip)),paper_(std::move(paper)),paperSource_(std::move(source)),differentTip_(std::move(differentTip)),identity_(id),revision_(revision){}
    static bool Equal(const std::vector<uint32_t>& a,const std::vector<uint32_t>& b)noexcept {
        return a.size()==b.size()&&!std::memcmp(a.data(),b.data(),a.size()*sizeof(uint32_t));
    }
private:
    // The raw interface keeps full 32-bit validation. This private alternate view
    // is derived exclusively from the immutable checked 8-bit source.
    struct PaperInput {
        const std::vector<uint32_t>* words;
        const PaperHandle* source;
        size_t Size()const noexcept {return source ? (*source)->size() : words->size();}
        bool Same(const Resources& prior,CopyStats& stats)const noexcept {
            const size_t size=Size();
            if (prior.paper_->size()!=size) {stats.paperCheck=PaperCheck::DifferentSize;return false;}
            if (!source) {
                stats.paperCheck=PaperCheck::Wide;stats.comparisonBytes=size*sizeof(uint32_t);
                return Equal(*prior.paper_,*words);
            }
            if (*source==prior.paperSource_) {stats.paperCheck=PaperCheck::Owner;return true;}
            const auto* bytes=(*source)->data();
            if (prior.paperSource_) {
                stats.paperCheck=PaperCheck::Compact;stats.comparisonBytes=size;
                return std::memcmp(bytes,prior.paperSource_->data(),size)==0;
            }
            stats.paperCheck=PaperCheck::Mixed;stats.comparisonBytes=size;
            return std::equal(bytes,bytes+size,prior.paper_->begin());
        }
        Plane Materialize()const {
            if (source) {
                const auto* bytes=(*source)->data();
                return std::make_shared<const std::vector<uint32_t>>(bytes,bytes+Size());
            }
            for (auto value:*words) if (value>255) throw std::invalid_argument("paper gray format");
            return std::make_shared<const std::vector<uint32_t>>(*words);
        }
    };
    static std::shared_ptr<const Resources> RefreshInput(uint64_t id,uint64_t nextRevision,
        const std::vector<uint32_t>& tip,PaperInput paper,std::shared_ptr<const Resources> previous,
        CopyStats* statistics,ReuseScope scope,Plane reusedTip={}) {
        if(!id||!nextRevision||tip.empty()||!paper.Size()||tip.size()>4*1024*1024||paper.Size()>4*1024*1024)
            throw std::invalid_argument("resource bounds/version");
        CopyStats stats;
        const bool compareTip = previous && scope != ReuseScope::EqualPaperOnly;
        const bool matchedPriorTip = compareTip && (reusedTip ? (reusedTip == previous->tip_) : Equal(*previous->tip_,tip));
        const bool sameTip = matchedPriorTip || bool(reusedTip);
        const bool samePaper=previous&&paper.Same(*previous,stats);
        if(!sameTip)for(auto p:tip)if(p>65535)throw std::invalid_argument("tip alpha/gray format");
        stats.tipBytes=sameTip?0:tip.size()*4;stats.paperBytes=samePaper?0:paper.Size()*4;
        stats.tipReused=sameTip;stats.paperReused=samePaper;
        const bool sameResource=scope==ReuseScope::Resource && matchedPriorTip && samePaper && id==previous->identity_;
        if(sameResource && (!paper.source||*paper.source==previous->paperSource_)) {
            if(statistics)*statistics=stats;
            return previous;
        }
        auto tipCopy=matchedPriorTip?previous->tip_:(reusedTip?std::move(reusedTip):std::make_shared<const std::vector<uint32_t>>(tip));
        auto paperCopy=samePaper?previous->paper_:paper.Materialize();
        auto key=paper.source?*paper.source:(samePaper?previous->paperSource_:PaperHandle{});
        // Only the private, immutable plane actually compared can witness a difference.
        // A weak owner does not retain its data or refer to an application's brush memory.
        std::weak_ptr<const std::vector<uint32_t>> differentTip;
        if (scope == ReuseScope::EqualPlanesForNewRegion && compareTip && !matchedPriorTip &&
            previous->tip_->size() == tip.size())
            differentTip = previous->tip_;
        auto result=std::make_shared<const Resources>(ConstructionKey{},id,sameResource?previous->revision_:nextRevision,
                                                      std::move(tipCopy),std::move(paperCopy),std::move(key),std::move(differentTip));
        if(statistics)*statistics=stats;
        return result;
    }
    static std::shared_ptr<const Resources> RefreshWithTip(uint64_t id,uint64_t nextRevision,
        const std::vector<uint32_t>& tip,const std::vector<uint32_t>& paper,
        std::shared_ptr<const Resources> previous,CopyStats* statistics,ReuseScope scope,Plane reusedTip) {
        return RefreshInput(id,nextRevision,tip,{&paper,nullptr},std::move(previous),statistics,scope,std::move(reusedTip));
    }
    static std::shared_ptr<const Resources> RefreshCapturedWithTip(uint64_t id,uint64_t nextRevision,
        const std::vector<uint32_t>& tip,const PaperHandle& source,std::shared_ptr<const Resources> previous,
        CopyStats* statistics,ReuseScope scope,Plane reusedTip) {
        if(!source)throw std::invalid_argument("empty captured paper");
        return RefreshInput(id,nextRevision,tip,{nullptr,&source},std::move(previous),statistics,scope,std::move(reusedTip));
    }
public:
    static std::shared_ptr<const Resources> Refresh(uint64_t id,uint64_t nextRevision,
        const std::vector<uint32_t>& tip,const std::vector<uint32_t>& paper,
        std::shared_ptr<const Resources> previous={},CopyStats* statistics=nullptr,
        ReuseScope scope=ReuseScope::Resource) {
        return RefreshInput(id,nextRevision,tip,{&paper,nullptr},std::move(previous),statistics,scope);
    }
    static std::shared_ptr<const Resources> RefreshCaptured(uint64_t id,uint64_t nextRevision,
        const std::vector<uint32_t>& tip,const PaperHandle& source,std::shared_ptr<const Resources> previous,
        CopyStats* statistics,ReuseScope scope) {
        if(!source)throw std::invalid_argument("empty captured paper");
        return RefreshInput(id,nextRevision,tip,{nullptr,&source},std::move(previous),statistics,scope);
    }
    static std::shared_ptr<const Resources> Copy(uint64_t id,uint64_t revision,
        const std::vector<uint32_t>& tip,const std::vector<uint32_t>& paper){return Refresh(id,revision,tip,paper);}
    // Weak ownership tokens distinguish immutable planes even after their data has been released.
    struct PlaneOwners {std::weak_ptr<const std::vector<uint32_t>> tip,paper;};
    bool TipKnownDifferentFrom(const Resources& prior) const noexcept {
        return !differentTip_.owner_before(prior.tip_) && !prior.tip_.owner_before(differentTip_);
    }
    PlaneOwners Owners()const noexcept{return {tip_,paper_};}
    KernelInput Input()const noexcept{return {*tip_,*paper_};}
    uint64_t Identity()const noexcept{return identity_;}
    uint64_t Revision()const noexcept{return revision_;}
    size_t Bytes()const noexcept{return (tip_->size()+paper_->size())*sizeof(uint32_t);}
};

// Validation only: callers retain the complete readable Pixel range for this call.
// Reads may cover RGB storage, but only alpha high bits affect the result.
namespace CommandValidationDetail {
inline bool ValidBeforeAlpha(const Pixel* pixels,size_t count) noexcept {
    return BrushLabPixelAlpha::Valid(pixels,count);
}
}

// Only this pointwise subset is supported: each pixel reads immutable sources
// and its OWN before pixel. No neighborhood reads, live random/brush state or
// native reader may be represented as an independent command here.
class WorkCommand;
struct GpuRowPlan {
    // A validated nonempty batch always has a positive maximum width.
    uint32_t maxWidth = 0;
    bool fixedPaper = true;
    bool fullNormal = true;
    BrushLabRowUpload::Compact::Layout layout = BrushLabRowUpload::Compact::Layout::Unchecked;

    void Include(const Row& row) noexcept {
        maxWidth = (std::max)(maxWidth, row.geometry[1]);
        fixedPaper = fixedPaper && BrushLabFixedPaper::Matches(row);
        fullNormal = fullNormal && row.ink[1] == 32768 && !row.ink[2];
    }
};

class Command {
    friend class ::BrushLabSharedGpu::RequestCache;
    class RecycledGpu;
    friend class WorkCommand;
    friend class CpuPool;
    // User-provided private key construction prevents external {} bypass.
    class ConstructionKey { friend class Command; ConstructionKey() noexcept {} };
    std::shared_ptr<const Resources> resources_;
    std::vector<Row> rows_;
    std::vector<Pixel> before_;
    GpuRowPlan gpuRows_{};
    Version version_;
    uint64_t sequence_;
public:
    Command(ConstructionKey,std::shared_ptr<const Resources> resources,std::vector<Row> rows,
            const std::vector<Pixel>& before,Version version,uint64_t sequence)
        :resources_(std::move(resources)),rows_(std::move(rows)),before_(before),version_(version),sequence_(sequence){}
public:
    static constexpr size_t MaxPixels=1024*1024,MaxRows=4096;
private:
    static void ValidateBounds(const std::shared_ptr<const Resources>& resources,
        const std::vector<Row>& rows,const std::vector<Pixel>& before,Version version,uint64_t sequence) {
        if(!resources||!version.document||!version.layer||!version.stroke||!version.generation||
           sequence==UINT64_MAX||rows.empty()||rows.size()>MaxRows||before.empty()||before.size()>MaxPixels)
            throw std::invalid_argument("command bounds/version");
    }
    static constexpr uint32_t MaxRowWidth = 4096;
    static void AdvanceRow(size_t& offset,size_t pixels,uint32_t start,uint32_t width) {
        if(start!=offset || !width || width>MaxRowWidth || width>pixels-offset)
            throw std::invalid_argument("row contract");
        offset+=width;
    }
    static void ValidateParameters(const KernelInput& input,const Row& r) {
        if(!r.geometry[2]||!r.geometry[3]||r.geometry[2]>8192||r.geometry[3]>8192||
           uint64_t(r.geometry[2])*r.geometry[3]!=input.tip.size()||
           r.paper[0]<=0||r.paper[1]<=0||r.paper[0]>65536||r.paper[1]>65536||
           uint64_t(r.paper[0])*uint32_t(r.paper[1])!=input.paper.size()||
           r.ink[0]>32768||r.ink[1]>32768||r.ink[2]>1||r.ink[3]>1||
           r.flags[0]>1||r.flags[1]>1||r.colors[3]>1||
           (r.colors[0]&0xff000000u)||(r.colors[1]&0xff000000u))
            throw std::invalid_argument("row contract");
    }
    template<bool PrepareGpu>
    static GpuRowPlan ValidateRows(const std::shared_ptr<const Resources>& resources,
        const std::vector<Row>& rows,size_t pixelCount) {
        namespace Compact = BrushLabRowUpload::Compact;
        GpuRowPlan plan{};
        if constexpr (PrepareGpu) {
            plan.layout = Compact::EligibleCount(rows.size()) ? Compact::Layout::Shared : Compact::Layout::Full;
        }
        const auto input=resources->Input();
        size_t offset=0;
        for(const auto& r:rows){
            const auto n=r.geometry[1];
            AdvanceRow(offset,pixelCount,r.geometry[0],n);
            if constexpr (PrepareGpu) {
                if (plan.layout == Compact::Layout::Shared && &r != rows.data()) {
                    // The first row already passed every common parameter guard.
                    if (Compact::SameParameters(rows.front(),r)) {
                        plan.maxWidth = (std::max)(plan.maxWidth,n);
                        continue;
                    }
                    plan.layout = Compact::Layout::Full;
                }
            }
            ValidateParameters(input,r);
            if constexpr (PrepareGpu) plan.Include(r);
        }
        if(offset!=pixelCount)throw std::invalid_argument("uncovered output");
        return plan;
    }
    template<bool PrepareGpu>
    static GpuRowPlan ValidateRows(const std::shared_ptr<const Resources>& materials,
            const BrushLabRowUpload::CapturedFieldRows& rows,size_t pixelCount) {
        static_assert(PrepareGpu);
        if (!rows.Shared()) return ValidateRows<true>(materials,rows.Full(),pixelCount);
        // The common row and all ranges below are part of the private capture.
        ValidateParameters(materials->Input(),rows.front());
        GpuRowPlan plan{};
        plan.layout = BrushLabRowUpload::Compact::Layout::Shared;
        plan.Include(rows.front());
        plan.maxWidth = rows.CheckedSharedWidth(pixelCount,MaxRowWidth);
        return plan;
    }
    template<bool PrepareGpu>
    static GpuRowPlan ValidatePayload(const std::shared_ptr<const Resources>& resources,
        const std::vector<Row>& rows,const std::vector<Pixel>& before) {
        auto plan = ValidateRows<PrepareGpu>(resources,rows,before.size());
        if (!CommandValidationDetail::ValidBeforeAlpha(before.data(),before.size()))
            throw std::invalid_argument("before alpha");
        return plan;
    }
    static void Validate(const std::shared_ptr<const Resources>& resources,
        const std::vector<Row>& rows,const std::vector<Pixel>& before,Version version,uint64_t sequence) {
        ValidateBounds(resources,rows,before,version,sequence);
        ValidatePayload<false>(resources,rows,before);
    }
public:
    template<class Rows>
    static GpuRowPlan PlanFieldGeometry(const std::shared_ptr<const Resources>& materials,
        const Rows& rows,size_t count,Version v,uint64_t seq) {
        if (!materials || rows.size()==0 || rows.size()>256 || count<4096 || count>65536 ||
            !v.document || !v.layer || !v.stroke || !v.generation || seq==UINT64_MAX)
            throw std::invalid_argument("field geometry bounds");
        return ValidateRows<true>(materials,rows,count);
    }
    static std::shared_ptr<const Command> Copy(std::shared_ptr<const Resources> resources,
        const std::vector<Row>& rows,const std::vector<Pixel>& before,Version version,uint64_t sequence) {
        Validate(resources,rows,before,version,sequence);
        return std::make_shared<const Command>(ConstructionKey{},std::move(resources),rows,before,version,sequence);
    }
    static std::shared_ptr<const Command> CopyForGpu(std::shared_ptr<const Resources> resources,
        const std::vector<Row>& rows,const std::vector<Pixel>& before,Version version,uint64_t sequence) {
        ValidateBounds(resources,rows,before,version,sequence);
        auto command = std::make_shared<Command>(ConstructionKey{},std::move(resources),rows,before,version,sequence);
        // Derive the plan from the exact private buffers the worker will consume.
        command->gpuRows_ = ValidatePayload<true>(command->resources_,command->rows_,command->before_);
        return command;
    }
    static std::shared_ptr<const Command> CopyFieldForCpu(std::shared_ptr<const Resources> resources,
            const BrushLabRowUpload::CapturedFieldRows& rows,const std::vector<Pixel>& before,Version version,uint64_t sequence) {
        if (!rows.Shared()) return Copy(std::move(resources),rows.Full(),before,version,sequence);
        auto restored=rows.RestoreShared();
        Validate(resources,restored,before,version,sequence);
        return std::make_shared<const Command>(ConstructionKey{},std::move(resources),std::move(restored),before,version,sequence);
    }
private:
    static std::shared_ptr<const Command> CaptureGpuPixels(std::shared_ptr<const Resources> resources,
        const std::vector<Row>& rows,const std::vector<Pixel>& before,Version version,uint64_t sequence,
        const std::shared_ptr<GpuSnapshotPixelPool>& pool,GpuPixelCopyStats& work);
public:
    static WorkCommand CopyForWorker(std::shared_ptr<const Resources> resources,
        const std::vector<Row>& rows,const std::vector<Pixel>& before,Version version,uint64_t sequence,
        std::vector<Pixel>* emptyStorage);
    const std::vector<Row>& Rows()const noexcept{return rows_;}
    const GpuRowPlan& GpuRows()const noexcept{return gpuRows_;}
    const std::vector<Pixel>& Before()const noexcept{return before_;}
    const std::shared_ptr<const Resources>& Source()const noexcept{return resources_;}
    Version Stamp()const noexcept{return version_;}
    uint64_t Sequence()const noexcept{return sequence_;}
    size_t Pixels()const noexcept{return before_.size();}
    size_t SnapshotBytes()const noexcept{return rows_.size()*sizeof(Row)+before_.size()*sizeof(Pixel);}
};

// The shared control block owns the derived type and invokes this destructor only
// after the device, CPU fallback, and every other reader has released this snapshot.
class Command::RecycledGpu final : public Command {
    std::shared_ptr<GpuSnapshotPixelPool> pool_;
    std::unique_ptr<GpuSnapshotPixels> storage_;
public:
    RecycledGpu(ConstructionKey key,std::shared_ptr<const Resources> resources,const std::vector<Row>& rows,
                Version version,uint64_t sequence,std::shared_ptr<GpuSnapshotPixelPool> pool,
                std::unique_ptr<GpuSnapshotPixels> storage)
        : Command(key,std::move(resources),rows,{},version,sequence),
          pool_(std::move(pool)),storage_(std::move(storage)) {
        before_.swap(storage_->pixels);
    }
    ~RecycledGpu() {
        before_.swap(storage_->pixels);
        pool_->Return(std::move(storage_));
    }
};

inline std::shared_ptr<const Command> Command::CaptureGpuPixels(std::shared_ptr<const Resources> resources,
    const std::vector<Row>& rows,const std::vector<Pixel>& before,Version version,uint64_t sequence,
    const std::shared_ptr<GpuSnapshotPixelPool>& pool,GpuPixelCopyStats& work) {
    ValidateBounds(resources,rows,before,version,sequence);
    auto storage=pool->Take();
    const auto copied=storage->Capture(before);
    auto command=std::make_shared<RecycledGpu>(ConstructionKey{},std::move(resources),rows,
                                                version,sequence,pool,std::move(storage));
    command->gpuRows_=ValidateRows<true>(command->resources_,command->rows_,command->before_.size());
    work=copied;
    return command;
}

// Synchronous, move-only handoff. A donated vector is exclusively borrowed
// until submission or destruction. A refused submission restores its capacity. Workers only
// receive the Command and its privately owned pixels, never this handle.
class WorkCommand {
    friend class Command;
    friend class CpuPool;
    std::shared_ptr<Command> command_;
    std::vector<Pixel>* donor_;
    WorkCommand(std::shared_ptr<Command> command,std::vector<Pixel>* donor) noexcept
        :command_(std::move(command)),donor_(donor) {}
public:
    WorkCommand(WorkCommand&&) noexcept = default;
    WorkCommand& operator=(WorkCommand&&) = delete;
    ~WorkCommand() {
        if (command_ && donor_) {
            command_->before_.clear();
            command_->before_.swap(*donor_);
        }
    }
    Version Stamp() const noexcept { return command_->Stamp(); }
    uint64_t Sequence() const noexcept { return command_->Sequence(); }
    bool UsedDonor() const noexcept { return donor_ != nullptr; }
};

inline WorkCommand Command::CopyForWorker(std::shared_ptr<const Resources> resources,
    const std::vector<Row>& rows,const std::vector<Pixel>& before,Version version,uint64_t sequence,
    std::vector<Pixel>* emptyStorage) {
    Validate(resources,rows,before,version,sequence);
    // Complete all metadata allocation before touching a donated buffer.
    auto command = std::make_shared<Command>(ConstructionKey{},std::move(resources),rows,
                                             std::vector<Pixel>{},version,sequence);
    auto* donor = emptyStorage && emptyStorage->empty() && emptyStorage->capacity() >= before.size()
        ? emptyStorage : nullptr;
    if (donor) command->before_.swap(*donor);
    WorkCommand pending(std::move(command),donor);
    pending.command_->before_.assign(before.begin(),before.end());
    return pending;
}

inline void ComputeRows(const Command& c,size_t first,size_t end,std::vector<Pixel>& output)noexcept {
    const auto input=c.Source()->Input();
    for(size_t k=first;k<end;++k){const auto& r=c.Rows()[k];
        for(size_t x=0;x<r.geometry[1];++x){const size_t at=r.geometry[0]+x;
            output[at]=ComputePixel(input,r,x,c.Before()[at]);
        }
    }
}
inline std::vector<Pixel> Serial(const Command& c){
    std::vector<Pixel> output(c.Pixels());ComputeRows(c,0,c.Rows().size(),output);return output;
}
}
