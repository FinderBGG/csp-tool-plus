#pragma once
#include "DrawingKernel.h"
#include "CostConnection.h"
#include "region_tail_legacy/BrushRowKernel.h"

namespace BrushLabActiveRow {
struct Outcome {
    BrushRow::Refusal result;
    BrushRow::Stats before;
    bool candidate;
};

// Only the already selected short row uses this instrumented build of the
// shipped scalar fallback. The normal sample and blend each execute once.
inline BrushRow::Refusal ObserveShort(BrushShortEdge::Record& r, void* c, int first, int last, int y,
                                      BrushRow::Sample sample, BrushRow::Stats& stats) {
    bool returned=false;
    BrushLabR67Row::Refusal result{};
    __try {
        result=BrushLabR67Row::Calculate(c,first,last,y,sample,stats,r,BrushCostNext::Session::Admission::MatchShortOutput);
        returned=true;
    } __finally {
        const DWORD error=GetLastError();
        BrushCostNext::Session::Admission::FinishShort(r,returned,unsigned(result));
        SetLastError(error);
    }
    return static_cast<BrushRow::Refusal>(result);
}

// Reached only after the hook has checked the mode and the original caller.
// All scratch data lives on this stack, including for nested sampling calls.
inline Outcome Run(BrushLabDrawing::Function original, void* c, int32_t first,
                   int32_t last, int32_t y, BrushRow::Sample sample, BrushRow::Stats& stats) {
    if (BrushCostNext::withinMove) {
        if (auto* r=BrushCostNext::Session::Admission::TakeShort(c,first,last,y))
            return {ObserveShort(*r,c,first,last,y,sample,stats),{},false};
    }
    BrushLabLookup::CheckedRow row;
    if (BrushLabLookup::CheckRow(c, first, last, sample, 16, row) != BrushRow::Refusal::None)
        return {original(c, first, last, y, sample, stats), {}, false};

    const auto before = stats;
    const auto calculate = [&row](void* ctx, int32_t x, int32_t end, int32_t line,
                                  BrushRow::Sample native, BrushRow::Stats& output) {
        return BrushLabLookup::RunChecked(ctx, x, end, line, native, output, row);
    };
    const auto result = BrushCostNext::withinMove
        ? BrushCostNext::CountOwned(calculate, c, first, last, y, sample, before, stats)
        : calculate(c, first, last, y, sample, stats);
    return {result, before, true};
}
}
