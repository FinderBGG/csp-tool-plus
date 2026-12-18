#pragma once
#include "SharedGpuRequest.h"
#include "GpuBatchStages.h"
#include "FixedPaperCoordinates.h"
#include <array>
#include <cstdio>

namespace BrushLabSharedGpu {

struct AdjacentFieldStats {
    uint64_t anchors=0, sequenceGaps=0, changedScope=0, otherProgram=0, ended=0;
    uint64_t compared=0, sameLayout=0, sameTipPlane=0, samePaperPlane=0;
    uint64_t sameGeometry=0, sameTip=0, sameField=0, pixels=0, sameFieldPixels=0;
    uint64_t disjointDestinations=0;

    void Write(FILE* f) const noexcept {
        std::fprintf(f,"\"gpu_adjacent_fields\":{\"stride\":%llu,\"anchors\":%llu,\"sequence_gaps\":%llu,"
            "\"changed_scope\":%llu,\"other_program\":%llu,\"ended\":%llu,\"compared\":%llu,"
            "\"same_layout\":%llu,\"same_tip_plane\":%llu,\"same_paper_plane\":%llu,\"same_geometry\":%llu,"
            "\"same_tip\":%llu,\"same_field\":%llu,\"pixels\":%llu,\"same_field_pixels\":%llu,"
            "\"disjoint_destinations\":%llu},",GpuStageTotals::Stride,anchors,sequenceGaps,changedScope,otherProgram,
            ended,compared,sameLayout,sameTipPlane,samePaperPlane,sameGeometry,sameTip,sameField,pixels,
            sameFieldPixels,disjointDestinations);
    }
};

// Only the private GPU worker calls this observer. Store row parameters and weak plane identities
// for one selected command. Neither the canvas pixels nor the texture data live longer as a result.
class AdjacentSampledFields {
    static constexpr size_t MaxRows=256;
    using PlaneOwners=BrushLabOwned::Resources::PlaneOwners;
    std::array<Row,MaxRows> rows_;
    size_t length_=0;
    PlaneOwners planes_;
    Version stamp_{};
    uint64_t sequence_=0;
    AdjacentFieldStats stats_;

    struct Bounds {
        int64_t left=INT64_MAX, top=INT64_MAX, right=INT64_MIN, bottom=INT64_MIN;
        void Add(const Row& r) noexcept {
            const int64_t x=r.location[0], y=r.location[1];
            left=(std::min)(left,x);right=(std::max)(right,x+r.geometry[1]);
            top=(std::min)(top,y);bottom=(std::max)(bottom,y+1);
        }
        bool Disjoint(const Bounds& b) const noexcept {
            return right<=b.left || b.right<=left || bottom<=b.top || b.bottom<=top;
        }
    };

    template<class Owner> static bool SameOwner(const Owner& a,const Owner& b) noexcept {
        return !a.owner_before(b) && !b.owner_before(a);
    }
    static bool SameTipGeometry(const Row& a,const Row& b) noexcept {
        return a.geometry[2]==b.geometry[2] && a.geometry[3]==b.geometry[3] &&
               a.flags[0]==b.flags[0] && a.flags[1]==b.flags[1] &&
               std::memcmp(a.origin,b.origin,sizeof a.origin)==0 && std::memcmp(a.step,b.step,sizeof a.step)==0;
    }
    static uint32_t PaperStart(const Row& r,unsigned axis) noexcept {
        return uint32_t(r.location[axis])+uint32_t(r.paper[axis+2]);
    }
    static int PaperIndex(uint32_t position) noexcept {
        // Same unsigned wrap and signed arithmetic shift as the fixed-paper shader.
        const uint32_t half=(position>>1)|(position&0x80000000u);
        int i=BrushRow::Signed((position<<1)+half)%200;
        return i<0 ? i+200 : i;
    }
    static bool SamePaper(const Row& a,const Row& b) noexcept {
        if(!BrushLabFixedPaper::Matches(a) || !BrushLabFixedPaper::Matches(b) ||
           a.ink[0]!=b.ink[0] || a.colors[2]!=b.colors[2] || a.colors[3]!=b.colors[3] ||
           PaperIndex(PaperStart(a,1))!=PaperIndex(PaperStart(b,1)))return false;
        const uint32_t ax=PaperStart(a,0),bx=PaperStart(b,0);
        if(ax==bx)return true;
        // Translated rows can have identical paper phases. Check all samples, including signed wrap.
        for(uint32_t x=0;x<a.geometry[1];++x)
            if(PaperIndex(ax+x)!=PaperIndex(bx+x))return false;
        return true;
    }
    template<class Geometry> void Compare(const Geometry& right) noexcept {
        const auto& next=right.Rows();
        const auto owners=right.Source()->Owners();
        const bool tip=SameOwner(planes_.tip,owners.tip),paper=SameOwner(planes_.paper,owners.paper);
        ++stats_.compared;stats_.pixels+=right.Pixels();
        stats_.sameTipPlane+=tip;stats_.samePaperPlane+=paper;
        Bounds lhs,rhs;
        for(size_t i=0;i<length_;++i)lhs.Add(rows_[i]);
        for(size_t i=0;i<next.size();++i)rhs.Add(next[i]);
        stats_.disjointDestinations+=lhs.Disjoint(rhs);
        if(next.size()!=length_)return;
        bool geometry=true,field=paper;
        for(size_t i=0;i<length_;++i) {
            const Row& a=rows_[i];const Row& b=next[i];
            if(a.geometry[0]!=b.geometry[0] || a.geometry[1]!=b.geometry[1])return;
            geometry=geometry && SameTipGeometry(a,b);
            field=field && tip && geometry && SamePaper(a,b);
        }
        ++stats_.sameLayout;
        stats_.sameGeometry+=geometry;
        stats_.sameTip+=geometry && tip;
        if(field){++stats_.sameField;stats_.sameFieldPixels+=right.Pixels();}
    }
    void Clear() noexcept { length_=0;planes_={}; }
public:
    bool Pending() const noexcept {return length_!=0;}
    const AdjacentFieldStats& Totals() const noexcept { return stats_; }
    bool End() noexcept {
        if(!length_)return false;
        Clear();++stats_.ended;return true;
    }
    template<class Geometry> bool Observe(const Geometry& command,bool sampledField) noexcept {
        bool dirty=false;
        if(length_) {
            if(command.Sequence()!=sequence_+1)++stats_.sequenceGaps;
            else if(!(command.Stamp()==stamp_))++stats_.changedScope;
            else if(!sampledField)++stats_.otherProgram;
            else Compare(command);
            Clear();dirty=true;
        }
        const auto& table=command.Rows();
        if(sampledField && GpuStageTotals::Select(command.Sequence()) &&
           table.size()>0 && table.size()<=MaxRows) {
            length_=table.size();
            for(size_t i=0;i<length_;++i) rows_[i]=table[i];
            planes_=command.Source()->Owners();
            stamp_=command.Stamp();sequence_=command.Sequence();++stats_.anchors;dirty=true;
        }
        return dirty;
    }
};
}
