#pragma once
#include "DestinationDecision.h"
#include <array>
#include <cstdint>
#include <cstdio>

namespace BrushRowAdmission {
constexpr uint32_t SessionCapacity=8192, MoveCapacity=256, FinishCapacity=4;
struct FinishRecord {
    uint64_t begin{},end{},ticks{};
    uint32_t reason{},depth{};
    bool returned{},cutAtStop{},badClock{};
};
struct Record {
    uint64_t begin{},end{},ticks{};
    uint32_t rowOrdinal{},caller{},finishCount{};
    int32_t first{},last{},y{};
    bool returned{},accepted{},cutAtStop{},badClock{},nestedRow{},nestedMove{},nestedFinish{},finishLimit{};
    std::array<FinishRecord,FinishCapacity> finishes{};
    BrushDestinationBounds::DecisionSample destinations{};
};
struct MoveIndex {
    uint32_t rows{},selected{},firstRecord{},count{},nestedRows{};
    bool rowLimit{},moveLimit{},sessionLimit{},deadlineReached{},stopped{};
};
inline void Append(FILE* file,const MoveIndex& index,const Record* records) noexcept {
    std::fprintf(file,",\"row_admission_cost\":{\"schema\":1,"
        "\"row_scope\":\"private_r67_tryrow_exact_caller_in_verified_owner_consume\","
        "\"before_row_tile_change_measured\":false,\"inclusive_intervals_not_additive\":true,"
        "\"stride\":256,\"session_capacity\":8192,\"move_capacity\":256,\"finish_capacity\":4,"
        "\"rows\":%u,\"selected\":%u,\"count\":%u,\"nested_rows\":%u,"
        "\"row_limit\":%s,\"move_limit\":%s,\"session_limit\":%s,\"deadline_reached\":%s,\"stopped\":%s,\"records\":[",
        index.rows,index.selected,index.count,index.nestedRows,index.rowLimit?"true":"false",
        index.moveLimit?"true":"false",index.sessionLimit?"true":"false",index.deadlineReached?"true":"false",index.stopped?"true":"false");
    for(uint32_t i=0;i<index.count;++i){const auto& r=records[i];
        std::fprintf(file,"%s{\"row_ordinal\":%u,\"caller\":%u,\"first\":%d,\"last\":%d,\"y\":%d,"
            "\"begin\":%llu,\"end\":%llu,\"inclusive_ticks\":%llu,\"returned\":%s,\"accepted\":%s,"
            "\"cut_at_stop\":%s,\"bad_clock\":%s,\"nested_row\":%s,\"nested_move\":%s,\"nested_finish\":%s,\"finish_limit\":%s,\"finishes\":[",
            i?",":"",r.rowOrdinal,r.caller,r.first,r.last,r.y,r.begin,r.end,r.ticks,r.returned?"true":"false",r.accepted?"true":"false",
            r.cutAtStop?"true":"false",r.badClock?"true":"false",r.nestedRow?"true":"false",r.nestedMove?"true":"false",r.nestedFinish?"true":"false",r.finishLimit?"true":"false");
        for(uint32_t k=0;k<r.finishCount;++k){const auto& f=r.finishes[k];
            std::fprintf(file,"%s{\"reason\":%u,\"depth\":%u,\"begin\":%llu,\"end\":%llu,\"inclusive_ticks\":%llu,\"returned\":%s,\"cut_at_stop\":%s,\"bad_clock\":%s}",
                k?",":"",f.reason,f.depth,f.begin,f.end,f.ticks,f.returned?"true":"false",f.cutAtStop?"true":"false",f.badClock?"true":"false");}
        std::fputc(']',file);
        r.destinations.Append(file);
        std::fputc('}',file);
    }
    std::fputs("]}",file);
}
}
