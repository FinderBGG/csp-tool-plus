#include "ColorPreviewDebounceMath.h"
#include "TestAssert.h"
#include <cstdio>
#include <random>
#include <vector>

struct FakeHandle {
    uintptr_t obj = 0;
    int* refcount = nullptr;
};

static FakeHandle AcquireHandle(uintptr_t obj, int& rc) {
    ++rc;
    return {obj, &rc};
}

static void ReleaseHandle(FakeHandle& h) {
    if (h.refcount) {
        --(*h.refcount);
        h.refcount = nullptr;
    }
    h.obj = 0;
}

int main() {
    using namespace ColorPreviewDebounceMath;

    // 1. Burst coalescing for a single Tool Property view (1000 drag steps -> 1 flush, 0 leaks)
    {
        PendingCoalescer<FakeHandle> c;
        int rc = 0;
        for (int i = 0; i < 1000; ++i) {
            auto h = AcquireHandle(0x1000, rc);
            auto res = c.Enqueue(h.obj, h, true, false);
            CSPPLUS_REQUIRE(res.action == Action::DeferAndArmTimer);
            if (res.replacedOld) ReleaseHandle(res.oldHandle);
            CSPPLUS_REQUIRE(rc == 1); // Always exactly 1 strong ref retained in pending slot
        }
        CSPPLUS_REQUIRE(c.PendingCount() == 1);
        CSPPLUS_REQUIRE(c.ScheduledCount() == 1);
        CSPPLUS_REQUIRE(c.CoalescedCount() == 999);

        FakeHandle out[kMaxPendingViews]{};
        const size_t n = c.Drain(out, kMaxPendingViews);
        CSPPLUS_REQUIRE(n == 1 && out[0].obj == 0x1000);
        ReleaseHandle(out[0]);
        CSPPLUS_REQUIRE(rc == 0 && c.PendingCount() == 0 && c.FlushedCount() == 1);
    }

    // 2. Multiple distinct views (Tool Property + Sub Tool Detail) preserve FIFO & isolate keys
    {
        PendingCoalescer<FakeHandle> c;
        int rc1 = 0, rc2 = 0;
        auto r1 = c.Enqueue(0x2000, AcquireHandle(0x2000, rc1), true, false);
        CSPPLUS_REQUIRE(r1.action == Action::DeferAndArmTimer && !r1.replacedOld);
        auto r2 = c.Enqueue(0x3000, AcquireHandle(0x3000, rc2), true, false);
        CSPPLUS_REQUIRE(r2.action == Action::DeferAndArmTimer && !r2.replacedOld);
        auto r3 = c.Enqueue(0x2000, AcquireHandle(0x2000, rc1), true, false);
        CSPPLUS_REQUIRE(r3.action == Action::DeferAndArmTimer && r3.replacedOld);
        ReleaseHandle(r3.oldHandle);
        CSPPLUS_REQUIRE(rc1 == 1 && rc2 == 1 && c.PendingCount() == 2);

        FakeHandle out[kMaxPendingViews]{};
        const size_t n = c.Drain(out, kMaxPendingViews);
        CSPPLUS_REQUIRE(n == 2 && out[0].obj == 0x2000 && out[1].obj == 0x3000);
        ReleaseHandle(out[0]);
        ReleaseHandle(out[1]);
        CSPPLUS_REQUIRE(rc1 == 0 && rc2 == 0);
    }

    // 3. PassThrough conditions: inactive, inFlush, null key, and capacity overflow
    {
        PendingCoalescer<FakeHandle> c;
        int rc = 0;
        {
            auto h = AcquireHandle(0x4000, rc);
            { const bool _csp_ok = static_cast<bool>(c.Enqueue(h.obj, h, false, false).action == Action::PassThrough); CSPPLUS_REQUIRE_MSG(_csp_ok, "c.Enqueue(h.obj, h, false, false).action == Action::PassThrough"); }
            ReleaseHandle(h);
            auto h2 = AcquireHandle(0x4000, rc);
            { const bool _csp_ok = static_cast<bool>(c.Enqueue(h2.obj, h2, true, true).action == Action::PassThrough); CSPPLUS_REQUIRE_MSG(_csp_ok, "c.Enqueue(h2.obj, h2, true, true).action == Action::PassThrough"); }
            ReleaseHandle(h2);
            auto h3 = AcquireHandle(0, rc);
            { const bool _csp_ok = static_cast<bool>(c.Enqueue(0, h3, true, false).action == Action::PassThrough); CSPPLUS_REQUIRE_MSG(_csp_ok, "c.Enqueue(0, h3, true, false).action == Action::PassThrough"); }
            ReleaseHandle(h3);
            CSPPLUS_REQUIRE(rc == 0 && c.PendingCount() == 0);
        }
        int rcs[kMaxPendingViews + 2]{};
        for (size_t i = 0; i < kMaxPendingViews; ++i) {
            auto r = c.Enqueue(0x5000 + i, AcquireHandle(0x5000 + i, rcs[i]), true, false);
            CSPPLUS_REQUIRE(r.action == Action::DeferAndArmTimer);
        }
        // Novel key when full -> PassThrough (never dropped!)
        auto hOver = AcquireHandle(0x9999, rcs[kMaxPendingViews]);
        { const bool _csp_ok = static_cast<bool>(c.Enqueue(hOver.obj, hOver, true, false).action == Action::PassThrough); CSPPLUS_REQUIRE_MSG(_csp_ok, "c.Enqueue(hOver.obj, hOver, true, false).action == Action::PassThrough"); }
        ReleaseHandle(hOver);
        // Existing key when full -> still coalesces!
        auto rDup = c.Enqueue(0x5000, AcquireHandle(0x5000, rcs[0]), true, false);
        CSPPLUS_REQUIRE(rDup.action == Action::DeferAndArmTimer && rDup.replacedOld);
        ReleaseHandle(rDup.oldHandle);

        FakeHandle out[kMaxPendingViews]{};
        const size_t n = c.Drain(out, kMaxPendingViews);
        CSPPLUS_REQUIRE(n == kMaxPendingViews);
        for (size_t i = 0; i < n; ++i) ReleaseHandle(out[i]);
        for (int v : rcs) CSPPLUS_REQUIRE(v == 0);
    }

    // 4. 5000-step randomized fuzz: verify 0 leaked refcounts under mixed bursts/flushes/overflows
    {
        PendingCoalescer<FakeHandle> c;
        constexpr size_t kNumKeys = 12;
        int rcs[kNumKeys]{};
        std::mt19937 rng(0xC0105123u);
        for (int step = 0; step < 5000; ++step) {
            if (rng() % 7 == 0) {
                FakeHandle out[kMaxPendingViews]{};
                const size_t n = c.Drain(out, kMaxPendingViews);
                for (size_t i = 0; i < n; ++i) ReleaseHandle(out[i]);
            } else {
                const size_t idx = rng() % kNumKeys;
                const bool active = (rng() % 10) != 0;
                const bool inFlush = (rng() % 15) == 0;
                auto h = AcquireHandle(0x8000 + idx, rcs[idx]);
                auto r = c.Enqueue(h.obj, h, active, inFlush);
                if (r.action == Action::PassThrough) {
                    ReleaseHandle(h);
                } else if (r.replacedOld) {
                    ReleaseHandle(r.oldHandle);
                }
            }
        }
        FakeHandle out[kMaxPendingViews]{};
        const size_t n = c.Drain(out, kMaxPendingViews);
        for (size_t i = 0; i < n; ++i) ReleaseHandle(out[i]);
        for (size_t i = 0; i < kNumKeys; ++i) CSPPLUS_REQUIRE(rcs[i] == 0);
    }

    std::printf("PASS color_preview_debounce_tests: burst coalescing, multi-view FIFO, overflow passthrough, 5000-step 0-leak fuzz\n");
    return 0;
}
