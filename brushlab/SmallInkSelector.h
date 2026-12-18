#pragma once
#include "OwnedBridgeAbi.h"
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace BrushLabSmallInk {

enum class State { Off, Armed, Matched, BatchLimit, PixelLimit, TimeLimit };
enum class Result { Inactive, WrongSize, Incomplete, OutOfBudget, NoInk, Selected };
struct Ticket {
    std::uint64_t session = 0;
    std::uint64_t generation = 0;
};
// ink counts visible differences with positive resulting alpha, including a
// decrease to a still-positive value. Drawing-tool identity is external.
struct Counts {
    std::uint32_t compared = 0, changed = 0, ink = 0, eraseToZero = 0;
    std::uint32_t rgbWordChanged = 0, transparentRgb24Changed = 0, highByteChanged = 0;
};
struct Status {
    State state = State::Off;
    Ticket ticket{};
    std::uint32_t batches = 0, compared = 0;
};
struct Decision {
    Result result;
    Counts pixels{};
};

// The owner must serialize Arm, Reset, GetStatus and Observe (including any
// immediate copy into its separate one-shot slot) under the same lock. Only
// pass a complete validated owned job and its returned reference output.
// No pointer is retained and this type does not write either input or any slot.
class Selector {
public:
    static constexpr std::size_t MaxJobPixels = 4095;
    static constexpr std::uint32_t MaxBatches = 128, MaxCompared = 32768;
    using Clock = std::chrono::steady_clock;
    using ReadClock = Clock::time_point (*)() noexcept;
    static constexpr std::chrono::seconds MaxWindow{45};
    explicit Selector(ReadClock clock = &Clock::now) noexcept : clock_(clock ? clock : &Clock::now) {}
    Selector(const Selector&) = delete;
    Selector& operator=(const Selector&) = delete;

    Ticket Arm(std::uint64_t session) noexcept {
        Reset();
        if (!session || next_ == (std::numeric_limits<std::uint64_t>::max)()) return {};
        armedAt_ = clock_();
        status_.state = State::Armed;
        status_.ticket = {session, ++next_};
        return status_.ticket;
    }
    void Reset() noexcept { status_ = {}; }
    Status GetStatus() noexcept { Expire(); return status_; }

    Decision Observe(Ticket ticket, const BrushGpuCompute::Job& job,
                     const std::vector<BrushGpuCompute::Pixel>& reference) noexcept {
        if (status_.state != State::Armed || status_.ticket.session != ticket.session ||
            status_.ticket.generation != ticket.generation) return {Result::Inactive};
        Expire();
        if (status_.state != State::Armed) return {Result::Inactive};
        ++status_.batches;
        const auto n = job.before.size();
        if (!n || n > MaxJobPixels) return Finish(Result::WrongSize);
        if (reference.size() != n || job.rows.empty() || job.rows.size() > n)
            return Finish(Result::Incomplete);
        if (n > MaxCompared - status_.compared) {
            status_.state = State::PixelLimit;
            return {Result::OutOfBudget};
        }
        // The owned packed format appends positive contiguous row spans.
        // Reject a hole, overlap, invalid range or incomplete final span.
        std::size_t covered = 0;
        for (const auto& row : job.rows) {
            const auto count = row.geometry[1];
            if (row.geometry[0] != covered || !count || count > n-covered)
                return Finish(Result::Incomplete);
            covered += count;
        }
        if (covered != n) return Finish(Result::Incomplete);

        Counts out{};
        for (std::size_t i=0; i<n; ++i) {
            const auto& a = job.before[i];
            const auto& b = reference[i];
            const auto rgbDelta = a.rgb ^ b.rgb;
            const bool channelChange = (rgbDelta & 0x00ffffffu) != 0;
            out.changed += a.alpha != b.alpha || rgbDelta != 0;
            out.rgbWordChanged += rgbDelta != 0;
            out.highByteChanged += (rgbDelta >> 24) != 0;
            out.transparentRgb24Changed += !a.alpha && !b.alpha && channelChange;
            out.eraseToZero += a.alpha && !b.alpha;
            out.ink += b.alpha && (a.alpha != b.alpha || channelChange);
        }
        out.compared = static_cast<std::uint32_t>(n);
        status_.compared += out.compared;
        if (out.ink) {
            status_.state = State::Matched;
            return {Result::Selected,out};
        }
        return Finish(Result::NoInk,out);
    }

private:
    void Expire() noexcept {
        if (status_.state == State::Armed && clock_()-armedAt_ >= MaxWindow)
            status_.state = State::TimeLimit;
    }
    Decision Finish(Result result, Counts pixels={}) noexcept {
        if (status_.compared == MaxCompared) status_.state = State::PixelLimit;
        else if (status_.batches == MaxBatches) status_.state = State::BatchLimit;
        return {result,pixels};
    }
    std::uint64_t next_ = 0;
    Status status_{};
    ReadClock clock_;
    Clock::time_point armedAt_{};
};
}
