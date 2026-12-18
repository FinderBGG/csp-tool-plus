#pragma once
#include "TailPlan.h"
#include "BrushRowKernel.h"
#include "../RegionTailTelemetry.h"
#include <array>

// Local-only planning state: never part of the R67 Region object ABI.
namespace BrushTailAdvance {
struct Snapshot {
    // Preserve raw clamp integers too, rather than comparing normalized bools.
    std::array<int32_t,12> values{};
    static Snapshot Read(const void* context) noexcept {
        Snapshot result;
        for(unsigned i=0;i<4;++i){
            const size_t offset=(i<2?0x20c:0x21c)+(i&1)*4;
            result.values[i]=BrushLabR67Sampling::CtxLoad<int32_t>(context,offset);
            result.values[4+i]=BrushLabR67Sampling::CtxLoad<int32_t>(context,offset+8);
        }
        result.values[8]=BrushLabR67Sampling::CtxLoad<int32_t>(context,0x1fc);
        result.values[9]=BrushLabR67Sampling::CtxLoad<int32_t>(context,0x200);
        result.values[10]=BrushLabR67Sampling::CtxLoad<int32_t>(context,0x230);
        result.values[11]=BrushLabR67Sampling::CtxLoad<int32_t>(context,0x234);
        return result;
    }
    BrushTailPlan::Geometry Geometry()const noexcept {
        BrushTailPlan::Geometry result;
        for(unsigned i=0;i<4;++i){result.origin[i]=values[i];result.step[i]=values[4+i];}
        result.width=values[8];result.height=values[9];
        result.clampX=values[10]!=0;result.clampY=values[11]!=0;
        return result;
    }
    bool Matches(const void* context)const noexcept{return values==Read(context).values;}
};

// Continue from the actual endpoint left by the strict anchor native call.
// Do not seek/reset the reader, skip transparent taps, or carry coverage/gray
// from the previous sample. Exceptions propagate through the accepted row path.
inline void Continue(void* context,uint32_t tail,BrushLabR67Row::Sample native){
    for(uint32_t i=0;i<tail;++i){
        uint32_t coverage=BrushLabR67Sampling::CtxLoad<uint32_t>(context,0x1e4),gray=0;
        BrushLabRegionTailDetail::NativeTail();
        native(context,&coverage,&gray);
    }
}
}
