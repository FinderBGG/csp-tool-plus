#pragma once
#include <atomic>
#include <cstdint>
#include <cstdio>

namespace BrushLabBridge {

// Counts only completed worker service refusals in [4096,8192).
// A shape pass means State::Bounds passed. It does not validate individual rows.
class SmallWorkerDeclines {
    struct Reason {
        std::atomic<uint64_t> withinBounds{0}, outsideBounds{0};
    };
    Reason attempted_, cooling_;

    static void WriteReason(FILE* f, const Reason& reason) noexcept {
        const auto within = reason.withinBounds.load(std::memory_order_relaxed);
        const auto outside = reason.outsideBounds.load(std::memory_order_relaxed);
        std::fprintf(f, "{\"bounds_passed\":%llu,\"bounds_failed\":%llu}",
                     static_cast<unsigned long long>(within), static_cast<unsigned long long>(outside));
    }

public:
    void Record(bool cooled, bool withinBounds) noexcept {
        auto& reason = cooled ? cooling_ : attempted_;
        auto& counter = withinBounds ? reason.withinBounds : reason.outsideBounds;
        counter.fetch_add(1, std::memory_order_relaxed);
    }

    void Write(FILE* f) const noexcept {
        std::fputs("\"small_worker_declines\":{\"min_pixels\":4096,\"max_pixels_exclusive\":8192,"
                   "\"gpu_attempt_declined\":", f);
        WriteReason(f, attempted_);
        std::fputs(",\"gpu_cooldown_skipped\":", f);
        WriteReason(f, cooling_);
        std::fputs("},", f);
    }
};
}
