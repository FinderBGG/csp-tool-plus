#pragma once
#include <windows.h>
#include <cstdint>

namespace BrushMoveWork {
struct WinClock {
    static uint64_t Now() noexcept {
        const auto error=GetLastError();
        LARGE_INTEGER ticks{};
        QueryPerformanceCounter(&ticks);
        SetLastError(error);
        return uint64_t(ticks.QuadPart);
    }
    static uintptr_t Thread() noexcept {
        const auto error=GetLastError();
        const auto id=GetCurrentThreadId();
        SetLastError(error);
        return id;
    }
};
}
