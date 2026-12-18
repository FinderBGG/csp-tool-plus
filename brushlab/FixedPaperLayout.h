#pragma once

namespace BrushLabFixedPaper {
template<class Row> constexpr bool Matches(const Row& row) noexcept {
    return row.ink[3]==1 && row.paper[0]==200 && row.paper[1]==200 &&
           row.affine[0]==0x80000000u && row.affine[1]==2 && row.affine[2]==0 && row.affine[3]==0;
}
}
