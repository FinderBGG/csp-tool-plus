#pragma once
#include "TailGeometry.h"
#include <windows.h>
#include <cstring>
#include <cstdio>
#include <limits>

namespace BrushTailGeometry {
// Called only for an admitted, sampled regular row. This copies scalar fields
// already belonging to that context; it never follows a reader/resource pointer.
// The exception handler covers only this extra observation, not the calculation.
__declspec(noinline) inline Status ReadCheckedGeometry(const void* context,Geometry& output) noexcept {
    const DWORD error=GetLastError();
    const auto base=reinterpret_cast<uintptr_t>(context);
    Status result=Status::ReadFault;
    if (base && base<=std::numeric_limits<uintptr_t>::max()-0x26b) {
        Geometry copied{};
        __try {
            for (unsigned i=0;i<4;++i) {
                const uintptr_t offset=0x20c+(i/2)*16+(i%2)*4;
                std::memcpy(&copied.origin[i],reinterpret_cast<const void*>(base+offset),4);
                std::memcpy(&copied.step[i],reinterpret_cast<const void*>(base+offset+8),4);
            }
            std::memcpy(&copied.width,reinterpret_cast<const void*>(base+0x1fc),4);
            std::memcpy(&copied.height,reinterpret_cast<const void*>(base+0x200),4);
            std::memcpy(&copied.clampX,reinterpret_cast<const void*>(base+0x230),4);
            std::memcpy(&copied.clampY,reinterpret_cast<const void*>(base+0x234),4);
            std::memcpy(&copied.format268,reinterpret_cast<const void*>(base+0x268),4);
            output=copied;
            result=copied.format268?Status::FormatExcluded:Status::Ready;
        } __except(EXCEPTION_EXECUTE_HANDLER) { }
    }
    SetLastError(error);
    return result;
}

// Saved only after the existing Survey Ready gate has drained its writer.
// These bounded samples do not identify actual GPU refusal or full-row coverage.
inline void Append(FILE* file,const Samples& samples) noexcept {
    const DWORD error=GetLastError();
    std::fprintf(file,",\"tail_geometry\":{\"schema\":1,"
        "\"stage\":\"post_gpu_fallback_regular_row\","
        "\"selection\":\"synchronous_114_eligible_sampled_256\","
        "\"attempt_limit\":8,\"stride\":256,\"attempts\":%u,"
        "\"overflow\":%s,\"deadline_reached\":%s,\"records\":[",
        samples.attempts,samples.limit?"true":"false",samples.deadlineReached?"true":"false");
    for (uint32_t i=0;i<samples.count;++i) {
        const auto& r=samples.records[i];const auto& g=r.geometry;
        std::fprintf(file,"%s{\"move_sequence\":%llu,\"move_ordinal\":%u,"
            "\"row_ordinal\":%u,\"length\":%u,\"first\":%d,\"last\":%d,\"y\":%d,"
            "\"status\":%u,\"flags\":%u,\"origin\":[%d,%d,%d,%d],"
            "\"step\":[%d,%d,%d,%d],\"width\":%d,\"height\":%d,"
            "\"clamp_x\":%d,\"clamp_y\":%d,\"format268\":%u}",
            i?",":"",r.moveSequence,r.moveOrdinal,r.rowOrdinal,r.length,r.first,r.last,r.y,
            unsigned(r.status),r.flags,g.origin[0],g.origin[1],g.origin[2],g.origin[3],
            g.step[0],g.step[1],g.step[2],g.step[3],g.width,g.height,g.clampX,g.clampY,g.format268);
    }
    std::fputs("]}",file);
    SetLastError(error);
}
}
