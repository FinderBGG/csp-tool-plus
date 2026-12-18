#pragma once
#include <windows.h>
#include <cstdint>

namespace BrushLabGuide {
// A value copied from this filter's last completed SDK read. No SDK pointer or
// document identity crosses FilterRun. InputTrace independently scopes the canvas.
struct Observation { HWND root{}; uint64_t ordinal{}, tick{}; };
inline thread_local Observation lastBlank{};
inline void ObserveBlank(HWND root, uint64_t ordinal, uint64_t tick, bool blank) noexcept {
    lastBlank = blank ? Observation{root, ordinal, tick} : Observation{};
}
inline Observation TakeBlank(HWND root, uint64_t now) noexcept {
    const auto found = lastBlank;
    lastBlank = {};
    if (!root || found.root != root || !found.ordinal || now < found.tick || now-found.tick > 180000)
        return {};
    return found;
}
}
