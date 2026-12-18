#pragma once
#include <windows.h>
#include <array>
#include <atomic>
#include <cstdint>

namespace BrushLabPassivePen {

// Strictly read-only, lock-free passive Tablet PC pen telemetry observer.
// Never installs hooks, never mutates messages, never allocates on the hot path,
// and restores GetLastError() on every exit path.
struct Snapshot {
    uint64_t contactPackets = 0;
    uint64_t hoverUpdates = 0;
    uint64_t downs = 0;
    uint64_t contactUpdates = 0;
    uint64_t ups = 0;
    uint64_t historySamples = 0;
    uint64_t eraserPackets = 0;
    uint64_t errors = 0;
    uint64_t nonPenIgnored = 0;
    uint64_t pressureSamples = 0;
    uint64_t pressureNonZero = 0;
    uint64_t pressureSum = 0;
    std::array<uint64_t, 4> pressureBuckets{}; // [0..255], [256..511], [512..767], [768..1024+]
    uint64_t tiltSamples = 0;
    uint64_t rotationSamples = 0;
    uint32_t lastStrokePressureMin = 0;
    uint32_t lastStrokePressureMax = 0;
    uint32_t lastStrokeMaxAbsTilt = 0;
};

class Observer {
public:
    using TypeReader = decltype(&GetPointerType);
    using PenReader = decltype(&GetPointerPenInfo);

    static bool IsPointerMessage(UINT message) noexcept {
        return message == WM_POINTERDOWN || message == WM_POINTERUPDATE || message == WM_POINTERUP;
    }

    // Returns true if this message is an active PT_PEN contact packet (DOWN, INCONTACT UPDATE, or UP),
    // so callers can pulse PassiveTelemetry::NotifyActivity() without waking on hover or non-pen input.
    bool ObserveMessage(UINT message, WPARAM wParam,
                        TypeReader typeReader = &GetPointerType,
                        PenReader penReader = &GetPointerPenInfo) noexcept {
        if (!IsPointerMessage(message)) return false;
        const DWORD savedError = GetLastError();
        struct RestoreError {
            DWORD value;
            ~RestoreError() { SetLastError(value); }
        } restore{savedError};

        const UINT32 pointerId = GET_POINTERID_WPARAM(wParam);
        POINTER_INPUT_TYPE pointerType = PT_POINTER;
        if (!typeReader || !typeReader(pointerId, &pointerType)) {
            errors_.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
        if (pointerType != PT_PEN) {
            nonPenIgnored_.fetch_add(1, std::memory_order_relaxed);
            return false;
        }

        POINTER_PEN_INFO info{};
        if (!penReader || !penReader(pointerId, &info) ||
            info.pointerInfo.pointerType != PT_PEN ||
            info.pointerInfo.pointerId != pointerId) {
            errors_.fetch_add(1, std::memory_order_relaxed);
            return false;
        }

        const bool inContact = (info.pointerInfo.pointerFlags & POINTER_FLAG_INCONTACT) != 0;
        if (message == WM_POINTERUPDATE && !inContact) {
            hoverUpdates_.fetch_add(1, std::memory_order_relaxed);
            return false;
        }

        contactPackets_.fetch_add(1, std::memory_order_relaxed);
        const uint32_t historyCount = info.pointerInfo.historyCount ? info.pointerInfo.historyCount : 1u;
        historySamples_.fetch_add(historyCount, std::memory_order_relaxed);

        if ((info.penFlags & PEN_FLAG_ERASER) != 0) {
            eraserPackets_.fetch_add(1, std::memory_order_relaxed);
        }

        if (message == WM_POINTERDOWN) {
            downs_.fetch_add(1, std::memory_order_relaxed);
            strokePressureMin_.store(UINT32_MAX, std::memory_order_relaxed);
            strokePressureMax_.store(0, std::memory_order_relaxed);
            strokeMaxAbsTilt_.store(0, std::memory_order_relaxed);
        } else if (message == WM_POINTERUP) {
            ups_.fetch_add(1, std::memory_order_relaxed);
        } else {
            contactUpdates_.fetch_add(1, std::memory_order_relaxed);
        }

        if ((info.penMask & PEN_MASK_PRESSURE) != 0) {
            const uint32_t p = info.pressure;
            pressureSamples_.fetch_add(1, std::memory_order_relaxed);
            pressureSum_.fetch_add(p, std::memory_order_relaxed);
            if (p > 0) {
                pressureNonZero_.fetch_add(1, std::memory_order_relaxed);
                AtomicMin(strokePressureMin_, p);
            }
            AtomicMax(strokePressureMax_, p);
            const size_t bucket = p < 256u ? 0u : (p < 512u ? 1u : (p < 768u ? 2u : 3u));
            pressureBuckets_[bucket].fetch_add(1, std::memory_order_relaxed);
        }

        if ((info.penMask & (PEN_MASK_TILT_X | PEN_MASK_TILT_Y)) != 0) {
            const int64_t tx = (info.penMask & PEN_MASK_TILT_X) ? static_cast<int64_t>(info.tiltX) : 0;
            const int64_t ty = (info.penMask & PEN_MASK_TILT_Y) ? static_cast<int64_t>(info.tiltY) : 0;
            const uint64_t ax = static_cast<uint64_t>(tx < 0 ? -tx : tx);
            const uint64_t ay = static_cast<uint64_t>(ty < 0 ? -ty : ty);
            const uint64_t maxAbs = ax > ay ? ax : ay;
            if (maxAbs > 0) {
                tiltSamples_.fetch_add(1, std::memory_order_relaxed);
                const uint32_t clamped = maxAbs > 360u ? 360u : static_cast<uint32_t>(maxAbs);
                AtomicMax(strokeMaxAbsTilt_, clamped);
            }
        }

        if ((info.penMask & PEN_MASK_ROTATION) != 0 && info.rotation != 0) {
            rotationSamples_.fetch_add(1, std::memory_order_relaxed);
        }

        return true;
    }

    bool ObserveMsgPtr(const MSG* msg,
                       TypeReader typeReader = &GetPointerType,
                       PenReader penReader = &GetPointerPenInfo) noexcept {
        if (!msg) return false;
        UINT message = 0;
        WPARAM wp = 0;
        if (!ReadMsgFields(msg, message, wp)) return false;
        if (!IsPointerMessage(message)) return false;
        return ObserveMessage(message, wp, typeReader, penReader);
    }

    Snapshot ReadSnapshot() const noexcept {
        Snapshot out{};
        out.contactPackets = contactPackets_.load(std::memory_order_relaxed);
        out.hoverUpdates = hoverUpdates_.load(std::memory_order_relaxed);
        out.downs = downs_.load(std::memory_order_relaxed);
        out.contactUpdates = contactUpdates_.load(std::memory_order_relaxed);
        out.ups = ups_.load(std::memory_order_relaxed);
        out.historySamples = historySamples_.load(std::memory_order_relaxed);
        out.eraserPackets = eraserPackets_.load(std::memory_order_relaxed);
        out.errors = errors_.load(std::memory_order_relaxed);
        out.nonPenIgnored = nonPenIgnored_.load(std::memory_order_relaxed);
        out.pressureSamples = pressureSamples_.load(std::memory_order_relaxed);
        out.pressureNonZero = pressureNonZero_.load(std::memory_order_relaxed);
        out.pressureSum = pressureSum_.load(std::memory_order_relaxed);
        for (size_t i = 0; i < 4; ++i) {
            out.pressureBuckets[i] = pressureBuckets_[i].load(std::memory_order_relaxed);
        }
        out.tiltSamples = tiltSamples_.load(std::memory_order_relaxed);
        out.rotationSamples = rotationSamples_.load(std::memory_order_relaxed);
        const uint32_t minP = strokePressureMin_.load(std::memory_order_relaxed);
        out.lastStrokePressureMin = (minP == UINT32_MAX) ? 0u : minP;
        out.lastStrokePressureMax = strokePressureMax_.load(std::memory_order_relaxed);
        out.lastStrokeMaxAbsTilt = strokeMaxAbsTilt_.load(std::memory_order_relaxed);
        return out;
    }

private:
    static bool ReadMsgFields(const MSG* msg, UINT& message, WPARAM& wp) noexcept {
        __try {
            message = msg->message;
            wp = msg->wParam;
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    static void AtomicMin(std::atomic<uint32_t>& target, uint32_t candidate) noexcept {
        uint32_t cur = target.load(std::memory_order_relaxed);
        while (candidate < cur && !target.compare_exchange_weak(cur, candidate, std::memory_order_relaxed)) {}
    }

    static void AtomicMax(std::atomic<uint32_t>& target, uint32_t candidate) noexcept {
        uint32_t cur = target.load(std::memory_order_relaxed);
        while (candidate > cur && !target.compare_exchange_weak(cur, candidate, std::memory_order_relaxed)) {}
    }

    std::atomic<uint64_t> contactPackets_{0};
    std::atomic<uint64_t> hoverUpdates_{0};
    std::atomic<uint64_t> downs_{0};
    std::atomic<uint64_t> contactUpdates_{0};
    std::atomic<uint64_t> ups_{0};
    std::atomic<uint64_t> historySamples_{0};
    std::atomic<uint64_t> eraserPackets_{0};
    std::atomic<uint64_t> errors_{0};
    std::atomic<uint64_t> nonPenIgnored_{0};
    std::atomic<uint64_t> pressureSamples_{0};
    std::atomic<uint64_t> pressureNonZero_{0};
    std::atomic<uint64_t> pressureSum_{0};
    std::atomic<uint64_t> pressureBuckets_[4]{};
    std::atomic<uint64_t> tiltSamples_{0};
    std::atomic<uint64_t> rotationSamples_{0};
    std::atomic<uint32_t> strokePressureMin_{UINT32_MAX};
    std::atomic<uint32_t> strokePressureMax_{0};
    std::atomic<uint32_t> strokeMaxAbsTilt_{0};
};

} // namespace BrushLabPassivePen
