#pragma once
/*
 * TestAssert.h — Unconditional Runtime Assertions for CSP Tool PLUS Tests (B03)
 *
 * Unlike standard <cassert>, CSPPLUS_REQUIRE / CSPPLUS_REQUIRE_MSG are immune
 * to NDEBUG, enforce a compile-time guard against /DNDEBUG in test translation
 * units, count every executed assertion at runtime, and exit with a non-zero
 * status immediately on failure without blocking on interactive CRT dialogs.
 */

#ifdef NDEBUG
#error "B03 violation: test translation units must not be compiled with NDEBUG."
#endif

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace CspPlusTestAssert {

inline std::atomic<uint64_t>& ExecutedCounter() noexcept {
    static std::atomic<uint64_t> count{0u};
    return count;
}

inline std::atomic<uint64_t>& FailedCounter() noexcept {
    static std::atomic<uint64_t> count{0u};
    return count;
}

inline void PrintSummaryAtExit() noexcept {
    const unsigned long long execCount = ExecutedCounter().load(std::memory_order_relaxed);
    const unsigned long long failCount = FailedCounter().load(std::memory_order_relaxed);
    std::fprintf(stdout, "[ASSERTIONS] executed=%llu failed=%llu\n", execCount, failCount);
    std::fflush(stdout);
}

inline void RegisterSummaryOnce() noexcept {
    static std::atomic<bool> registered{false};
    if (!registered.exchange(true, std::memory_order_acq_rel)) {
        std::atexit(&PrintSummaryAtExit);
    }
}

inline void Check(bool cond, const char* expr, const char* file, int line, const char* msg = nullptr) noexcept {
    RegisterSummaryOnce();
    ExecutedCounter().fetch_add(1u, std::memory_order_relaxed);
    if (!cond) {
        FailedCounter().fetch_add(1u, std::memory_order_relaxed);
        std::fflush(stdout);
        if (msg && *msg) {
            std::fprintf(stderr, "[FAIL] %s:%d: %s (%s)\n", file, line, expr, msg);
        } else {
            std::fprintf(stderr, "[FAIL] %s:%d: %s\n", file, line, expr);
        }
        std::fprintf(stderr, "[ASSERTIONS] executed=%llu failed=%llu\n",
                     static_cast<unsigned long long>(ExecutedCounter().load(std::memory_order_relaxed)),
                     static_cast<unsigned long long>(FailedCounter().load(std::memory_order_relaxed)));
        std::fflush(stderr);
        std::_Exit(1);
    }
}

} // namespace CspPlusTestAssert

#define CSPPLUS_REQUIRE(expr) \
    ::CspPlusTestAssert::Check(static_cast<bool>(expr), #expr, __FILE__, __LINE__)

#define CSPPLUS_REQUIRE_MSG(expr, msg) \
    ::CspPlusTestAssert::Check(static_cast<bool>(expr), #expr, __FILE__, __LINE__, (msg))
