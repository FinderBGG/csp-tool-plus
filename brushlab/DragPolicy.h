#pragma once
#include "Coalescer.h"

namespace BrushLabDrag {
// A physical input combination, not proof of CSP's active native command.
// Queries, exception handling and LastError preservation belong to the caller.
struct Input {
    uint64_t window=0,wParam=0;
    uint32_t message=0,ownerPid=0,ownerThread=0,currentPid=0,currentThread=0;
    bool altDown=false;
};
constexpr uint32_t MouseMove=0x0200;
constexpr uint64_t ControlLeft=0x0009;
constexpr bool Matches(const Input& input) noexcept {
    return input.window!=0 && input.message==MouseMove && input.wParam==ControlLeft && input.altDown &&
        input.currentPid!=0 && input.currentThread!=0 &&
        input.ownerPid==input.currentPid && input.ownerThread==input.currentThread;
}

// Runtime owns a separate thread-local instance; no sharing with hover pacing.
// Enter/Leave and all existing consumer/reentry boundaries remain mandatory.
using State=BrushLabCoalescer::State;
}
