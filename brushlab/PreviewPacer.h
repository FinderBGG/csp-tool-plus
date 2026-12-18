#pragma once
#include "QueueCoalescer.h"
#include <algorithm>
#include <cassert>
#include <cstdint>

namespace BrushLabPreviewPace {
using SharedPair = BrushLabQueue::SharedPair;
using Ops = BrushLabQueue::Ops;

inline constexpr int64_t DefaultCadenceMs = 50;
inline constexpr unsigned MinTimerMs = 10;
inline constexpr unsigned MaxTimerMs = 50;

enum class Reason : unsigned {
    Timer,
    Due,
    Release,
    Sync,
    Mode,
    Lifetime,
    OtherManager,
    NonAdmittedSame,
    RetainRefused,
    Exception,
    Count
};
inline constexpr unsigned ReasonCount = static_cast<unsigned>(Reason::Count);

struct Counters {
    uint64_t entries = 0;
    uint64_t leadingStarts = 0;
    uint64_t deferredStarts = 0;
    uint64_t flushes = 0;
    uint64_t originalStarts = 0;
    uint64_t retained = 0;
    uint64_t released = 0;
    uint64_t retainRefused = 0;
    uint64_t reasons[ReasonCount]{};
};

// UI-thread-only cross-dispatch burst pacer for verified PWToolPreviewManager
// routes (URToolOptionController 0x118f371 & URSubToolController 0x106c976).
// Each queued Request owns strong shared_ptrs to its Source/Bitmap/Renderer,
// so deferring Start(manager) for <=50ms allows native Cancel+Configure to
// supersede obsolete drag ticks before Prepare/Worker ever execute.
struct State {
    SharedPair pending{};
    Ops pendingOps{};
    int64_t lastStartQpc = 0;
    int64_t dueQpc = 0;
    uint64_t epoch = 0;
    unsigned busy = 0;
    Counters counters{};

    bool HasPending() const noexcept { return pending.object != nullptr; }

    int OnStart(void* manager, const SharedPair* borrowed, uint64_t curEpoch,
                int64_t nowQpc, int64_t qpcFreq, bool canDefer, const Ops& ops,
                bool& armTimer, unsigned& timerDelayMs, bool& cancelTimer) {
        armTimer = false;
        timerDelayMs = 0;
        cancelTimer = false;
        ++counters.entries;
        assert(ops.start);

        if (!canDefer || !curEpoch || !manager || !borrowed ||
            borrowed->object != manager || !borrowed->control ||
            !ops.retain || !ops.reset || qpcFreq <= 0 || busy) {
            if (HasPending() && pending.object == manager) {
                // Non-admitted Start (e.g. Complete continuation 0x2b14052 or
                // mode turned off) on the same manager: drop held ref and run
                // originalStart exactly once.
                SharedPair held = pending;
                const Ops heldOps = pendingOps;
                pending = {};
                pendingOps = {};
                dueQpc = 0;
                cancelTimer = true;
                ++counters.reasons[static_cast<unsigned>(Reason::NonAdmittedSame)];
                Drop(held, heldOps);
                return InvokeUnheld(manager, ops.start);
            }
            if (HasPending()) {
                Flush(Reason::OtherManager, nowQpc, cancelTimer);
            }
            return InvokeUnheld(manager, ops.start);
        }

        if (HasPending() && pending.object != manager) {
            Flush(Reason::OtherManager, nowQpc, cancelTimer);
        }

        const int64_t cadenceTicks = std::max<int64_t>(1, qpcFreq * DefaultCadenceMs / 1000);

        // Leading edge: cold start or elapsed >= cadence fires immediately (0ms lag).
        if (!HasPending() && (lastStartQpc == 0 || nowQpc < lastStartQpc ||
                              (nowQpc - lastStartQpc) >= cadenceTicks)) {
            ++counters.leadingStarts;
            lastStartQpc = nowQpc;
            return InvokeUnheld(manager, ops.start);
        }

        // Pending already reached its due QPC during drag: flush right now.
        if (HasPending() && nowQpc >= dueQpc) {
            return InvokeHeld(Reason::Due, nowQpc, cancelTimer);
        }

        // Inside the 50ms pacing window: retain strong manager ref and defer Start.
        if (!HasPending()) {
            SharedPair held{};
            if (!Acquire(held, borrowed, ops)) {
                ++counters.retainRefused;
                ++counters.reasons[static_cast<unsigned>(Reason::RetainRefused)];
                lastStartQpc = nowQpc;
                return InvokeUnheld(manager, ops.start);
            }
            ++counters.retained;
            pending = held;
            pendingOps = ops;
            epoch = curEpoch;
            dueQpc = lastStartQpc + cadenceTicks;
            const int64_t remTicks = std::max<int64_t>(0, dueQpc - nowQpc);
            const int64_t remMs = (remTicks * 1000 + qpcFreq - 1) / qpcFreq;
            timerDelayMs = static_cast<unsigned>(
                std::clamp<int64_t>(remMs, MinTimerMs, MaxTimerMs));
            armTimer = true;
        }
        ++counters.deferredStarts;
        return 0;
    }

    int Flush(Reason reason, int64_t nowQpc, bool& cancelTimer) {
        cancelTimer = false;
        if (!HasPending() || busy) return 0;
        return InvokeHeld(reason, nowQpc, cancelTimer);
    }

private:
    bool Acquire(SharedPair& held, const SharedPair* borrowed, const Ops& ops) {
        ++busy;
        bool result = false;
#ifdef _WIN32
        __try { result = ops.retain(&held, borrowed); }
        __finally { --busy; }
#else
        try { result = ops.retain(&held, borrowed); } catch (...) { --busy; throw; }
        --busy;
#endif
        return result;
    }

    void Drop(SharedPair& held, const Ops& ops) {
        ++busy;
#ifdef _WIN32
        __try { ops.reset(&held); ++counters.released; }
        __finally { --busy; }
#else
        try { ops.reset(&held); ++counters.released; } catch (...) { --busy; throw; }
        --busy;
#endif
    }

    int InvokeUnheld(void* manager, int (*original)(void*)) {
        ++busy;
        ++counters.originalStarts;
        int result = 0;
#ifdef _WIN32
        __try { result = original(manager); }
        __finally { --busy; }
#else
        try { result = original(manager); } catch (...) { --busy; throw; }
        --busy;
#endif
        return result;
    }

    int InvokeHeld(Reason reason, int64_t nowQpc, bool& cancelTimer) {
        SharedPair held = pending;
        const Ops ops = pendingOps;
        pending = {};
        pendingOps = {};
        dueQpc = 0;
        cancelTimer = true;
        if (reason == Reason::Timer || reason == Reason::Due) {
            lastStartQpc = nowQpc;
        } else {
            // Release / Sync / Mode / Lifetime resets cadence so next interaction
            // gets an immediate 0ms leading-edge start.
            lastStartQpc = 0;
        }
        ++counters.flushes;
        ++counters.reasons[static_cast<unsigned>(reason)];
        ++busy;
        ++counters.originalStarts;
        int result = 0;
        bool completed = false;
#ifdef _WIN32
        __try {
            result = ops.start(held.object);
            completed = true;
        } __finally {
            if (!completed) ++counters.reasons[static_cast<unsigned>(Reason::Exception)];
            __try { Drop(held, ops); }
            __finally { --busy; }
        }
#else
        try {
            result = ops.start(held.object);
            completed = true;
        } catch (...) {
            ++counters.reasons[static_cast<unsigned>(Reason::Exception)];
            try { Drop(held, ops); } catch (...) { --busy; throw; }
            --busy;
            throw;
        }
        try { Drop(held, ops); } catch (...) { --busy; throw; }
        --busy;
#endif
        return result;
    }
};
} // namespace BrushLabPreviewPace
