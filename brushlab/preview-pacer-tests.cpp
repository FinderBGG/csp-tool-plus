#include "PreviewPacer.h"
#include <windows.h>
#include <cassert>
#include <cstdio>
#include <stdexcept>

namespace {
unsigned checks = 0;
void Check(bool ok) {
    ++checks;
    if (!ok) {
        std::printf("FAILED preview-pacer check %u\n", checks);
        std::fflush(stdout);
        std::abort();
    }
}

struct FakeControl {
    int strong = 1;
};

struct FakeManager {
    int id = 0;
    int starts = 0;
    bool throwOnStart = false;
};

bool gRefuseRetain = false;
int gLastStartedId = 0;

bool FakeRetain(BrushLabPreviewPace::SharedPair* dst, const BrushLabPreviewPace::SharedPair* src) {
    if (gRefuseRetain) return false;
    auto* ctrl = static_cast<FakeControl*>(src->control);
    ++ctrl->strong;
    *dst = *src;
    return true;
}

void FakeReset(BrushLabPreviewPace::SharedPair* owned) {
    if (owned->control) {
        auto* ctrl = static_cast<FakeControl*>(owned->control);
        Check(ctrl->strong > 0);
        --ctrl->strong;
    }
    *owned = {};
}

int FakeStart(void* mgr) {
    auto* m = static_cast<FakeManager*>(mgr);
    ++m->starts;
    gLastStartedId = m->id;
    if (m->throwOnStart) RaiseException(0xe0505256, 0, 0, nullptr);
    return 1;
}

const BrushLabPreviewPace::Ops kOps{FakeRetain, FakeReset, FakeStart};
constexpr int64_t kFreq = 10'000'000; // 10 MHz QPC
int64_t Ms(int64_t ms) { return ms * (kFreq / 1000); }

bool CallStartExpectSeh(BrushLabPreviewPace::State& s, BrushLabPreviewPace::Reason reason, int64_t now, bool& cancelTimer) {
    __try {
        s.Flush(reason, now, cancelTimer);
        return false;
    } __except (GetExceptionCode() == 0xe0505256 ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
        return true;
    }
}
} // namespace

int main() {
    using namespace BrushLabPreviewPace;
    FakeControl c1{}, c2{};
    FakeManager m1{1}, m2{2};
    SharedPair p1{&m1, &c1}, p2{&m2, &c2};

    State st{};
    bool arm = false, cancel = false;
    unsigned delayMs = 0;

    // 1. Cold leading edge starts immediately (0ms delay), does not retain or arm timer.
    Check(st.OnStart(&m1, &p1, 1, Ms(1000), kFreq, true, kOps, arm, delayMs, cancel) == 1);
    Check(m1.starts == 1 && !st.HasPending() && !arm && !cancel && c1.strong == 1);
    Check(st.counters.leadingStarts == 1 && st.counters.deferredStarts == 0);

    // 2. Rapid 100Hz burst over 400ms (40 ticks at 10ms intervals):
    //    t=1010..1040 deferred; t=1050 flushes (due); t=1060..1090 deferred; t=1100 flushes; etc.
    for (int i = 1; i <= 40; ++i) {
        const int64_t t = Ms(1000 + i * 10);
        const int r = st.OnStart(&m1, &p1, 1, t, kFreq, true, kOps, arm, delayMs, cancel);
        if (i % 5 == 0) {
            // Due reached every 50ms -> flushed!
            Check(r == 1 && !st.HasPending() && cancel && !arm && c1.strong == 1);
        } else {
            Check(r == 0 && st.HasPending() && c1.strong == 2);
            if (i % 5 == 1) {
                Check(arm && delayMs >= MinTimerMs && delayMs <= MaxTimerMs);
            } else {
                Check(!arm);
            }
        }
    }
    // Total 41 ticks (1 leading + 40 rapid) -> only 1 + 8 = 9 starts executed (~78% reduction!).
    Check(m1.starts == 9 && st.counters.deferredStarts == 32 && st.counters.flushes == 8);
    Check(st.counters.retained == st.counters.released && c1.strong == 1);

    // 3. Defer at t=1410, then flush via WM_TIMER at t=1450.
    Check(st.OnStart(&m1, &p1, 1, Ms(1410), kFreq, true, kOps, arm, delayMs, cancel) == 0);
    Check(st.HasPending() && arm && delayMs == 40 && c1.strong == 2);
    Check(st.Flush(Reason::Timer, Ms(1450), cancel) == 1);
    Check(!st.HasPending() && cancel && m1.starts == 10 && c1.strong == 1);

    // 4. Defer at t=1460, then user releases mouse button (Reason::Release) at t=1465:
    //    flushes immediately AND resets cadence so next click at t=1470 is instant leading edge!
    Check(st.OnStart(&m1, &p1, 1, Ms(1460), kFreq, true, kOps, arm, delayMs, cancel) == 0);
    Check(st.HasPending() && c1.strong == 2);
    Check(st.Flush(Reason::Release, Ms(1465), cancel) == 1);
    Check(!st.HasPending() && cancel && m1.starts == 11 && c1.strong == 1);
    Check(st.OnStart(&m1, &p1, 1, Ms(1470), kFreq, true, kOps, arm, delayMs, cancel) == 1);
    Check(!st.HasPending() && m1.starts == 12 && st.counters.leadingStarts == 2);

    // 5. Non-admitted Start on SAME manager (e.g. Complete continuation 0x2b14052):
    //    drops held ref cleanly and calls FakeStart ONCE (not twice!).
    Check(st.OnStart(&m1, &p1, 1, Ms(1480), kFreq, true, kOps, arm, delayMs, cancel) == 0);
    Check(st.HasPending() && c1.strong == 2);
    const int startsBeforeCont = m1.starts;
    Check(st.OnStart(&m1, nullptr, 0, Ms(1485), kFreq, false, kOps, arm, delayMs, cancel) == 1);
    Check(!st.HasPending() && cancel && m1.starts == startsBeforeCont + 1 && c1.strong == 1);

    // 6. Switching to a DIFFERENT manager flushes the previous manager first.
    Check(st.OnStart(&m1, &p1, 1, Ms(1490), kFreq, true, kOps, arm, delayMs, cancel) == 0);
    Check(st.HasPending() && c1.strong == 2);
    const int m1Before = m1.starts;
    Check(st.OnStart(&m2, &p2, 1, Ms(1495), kFreq, true, kOps, arm, delayMs, cancel) == 1);
    Check(m1.starts == m1Before + 1 && m2.starts == 1 && !st.HasPending() && c1.strong == 1 && c2.strong == 1);

    // 7. Retain failure falls back to immediate unheld start with zero leak.
    gRefuseRetain = true;
    const int m2Before = m2.starts;
    Check(st.OnStart(&m2, &p2, 1, Ms(1505), kFreq, true, kOps, arm, delayMs, cancel) == 1);
    Check(m2.starts == m2Before + 1 && !st.HasPending() && c2.strong == 1 && st.counters.retainRefused == 1);
    gRefuseRetain = false;

    // 8. Native exception inside Flush still releases strong ref and clears busy.
    Check(st.OnStart(&m2, &p2, 1, Ms(1515), kFreq, true, kOps, arm, delayMs, cancel) == 0);
    Check(st.HasPending() && c2.strong == 2);
    m2.throwOnStart = true;
    Check(CallStartExpectSeh(st, Reason::Sync, Ms(1520), cancel));
    m2.throwOnStart = false;
    Check(!st.HasPending() && st.busy == 0 && c2.strong == 1);
    Check(st.counters.retained == st.counters.released);
    Check(st.counters.reasons[static_cast<unsigned>(Reason::Exception)] == 1);

    std::printf("{\"passed\":true,\"checks\":%u,\"leading\":%llu,\"deferred\":%llu,\"flushes\":%llu,\"retained\":%llu,\"released\":%llu}\n",
                checks, st.counters.leadingStarts, st.counters.deferredStarts, st.counters.flushes,
                st.counters.retained, st.counters.released);
    return 0;
}
