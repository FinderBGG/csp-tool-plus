#pragma once
#include <windows.h>
#include "Pacing.h"

namespace BrushLabRegionBuilder {
struct Operations {
    decltype(&::SetRectRgn) setRectangle=&::SetRectRgn;
    decltype(&::CombineRgn) combine=&::CombineRgn;
};

// The caller owns two distinct reusable regions and publishes only on success.
// A failed operation may leave destination/scratch partial; the queue stays
// intact, and every retry starts by replacing destination with the first RECT.
inline bool Build(HRGN destination,HRGN scratch,const BrushLabPacing::Queue& queue,
                  const Operations& operations=Operations{}) noexcept {
    if(!destination||!scratch||destination==scratch||!queue.count||
       queue.count>BrushLabPacing::Queue::Capacity||
       !operations.setRectangle||!operations.combine)return false;
    const auto& first=queue.entries[0].rectangle;
    if(!operations.setRectangle(destination,first.left,first.top,first.right,first.bottom))return false;
    for(unsigned n=1;n<queue.count;++n){
        const auto& rectangle=queue.entries[n].rectangle;
        if(!operations.setRectangle(scratch,rectangle.left,rectangle.top,rectangle.right,rectangle.bottom)||
           operations.combine(destination,destination,scratch,RGN_OR)==ERROR)return false;
    }
    return true;
}
}
