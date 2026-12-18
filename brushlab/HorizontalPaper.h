#pragma once
#include "BrushRowKernel.h"

namespace BrushLabLookup {
// Local to a single validated warm-table row. Keep live reads of the paper,
// including when paper aliases output. No source sample/coverage is cached.
template<bool RowOwned> struct HorizontalPaperLoop {
    static constexpr uint64_t Step = uint64_t(5) << 31;
    static constexpr uint32_t Width = 200, Period = Width * 2;
    BrushRow::Texture& texture;
    uint32_t phase;
    uint32_t pixelReads=0;

    static bool Supports(const BrushRow::Texture& t,int64_t length) noexcept {
        if(length<1||length>4096||t.dv||t.du!=Step||t.width.divisor!=Width)return false;
        // Compare in int64. u is a 32.32 phase. Crossing from negative to
        // positive coordinates is allowed; wrapping from INT_MAX to INT_MIN
        // changes the modulo-200 result and must use the original routine.
        const int64_t first=BrushRow::Signed(uint32_t(t.u>>32));
        const int64_t advance=(length*5+int64_t(uint32_t(t.u)>>31))/2;
        return first+advance<=INT32_MAX;
    }
    explicit HorizontalPaperLoop(BrushRow::Texture& t) noexcept: texture(t),
        phase(2*t.width.Apply(BrushRow::Signed(uint32_t(t.u>>32)))+(uint32_t(t.u)>>31)) {}

    uint32_t Column() const noexcept {return phase>>1;}
    uint32_t Apply(uint32_t coverage) noexcept {
        ++pixelReads;
        return texture.ApplyAt(coverage,texture.fixedRowOffset+Column());
    }
    uint32_t ApplyInBatch(uint32_t coverage,unsigned lane) noexcept {
        const uint32_t raw=phase+5u*lane;
        const uint32_t col=(raw<Period?raw:raw-Period)>>1;
        ++pixelReads;
        return texture.ApplyAt(coverage,texture.fixedRowOffset+col);
    }
    void AdvanceBatch() noexcept {
        phase+=80;if(phase>=Period)phase-=Period;
    }
    void Next() noexcept {
        // floor(2*(u+2.5)) = floor(2*u)+5. 0 <= phase < 400, so one
        // subtraction gives an exact positive remainder for every accepted row.
        phase+=5;if(phase>=Period)phase-=Period;
        if constexpr(!RowOwned)texture.Next();
    }
};
using HorizontalPaper=HorizontalPaperLoop<false>;
}
