#pragma once
#include <cstdint>
#include <deque>
#include <iterator>

// A display consumer owns one instance per stroke. Input capture and document pixels live elsewhere.
namespace BrushLabPendingPreview {
struct StrokeKey {
    std::uint64_t root, sdkObservation, viewGeneration, stroke;
    bool operator==(const StrokeKey& other) const noexcept {
        return root == other.root && sdkObservation == other.sdkObservation &&
               viewGeneration == other.viewGeneration && stroke == other.stroke;
    }
};
inline constexpr std::uint8_t kPointFlagPen = 1u;
inline constexpr std::uint8_t kPointFlagEraser = 2u;

struct Point {
    std::uint64_t sequence = 0;
    std::int32_t x = 0, y = 0;
    std::uint16_t pressure = 0; // 0 = uniform mouse/unknown, 1..1024 = Tablet PC pen pressure
    std::uint8_t flags = 0;     // kPointFlagPen | kPointFlagEraser
};

class PendingStroke {
    enum class Phase { Drawing, Released, Finished };
    StrokeKey key_;
    std::deque<Point> points_;
    Phase phase_ = Phase::Drawing;
    bool firstPresented_ = false;

    void Finish() noexcept {
        points_.clear();
        phase_ = Phase::Finished;
    }

public:
    PendingStroke(StrokeKey key, Point down) : key_(key), points_{down} {}
    PendingStroke(const PendingStroke&) = delete;
    PendingStroke& operator=(const PendingStroke&) = delete;

    bool Move(const StrokeKey& key, Point point) {
        if (!(key_ == key) || phase_ != Phase::Drawing || point.sequence <= points_.back().sequence)
            return false;
        points_.push_back(point);
        return true;
    }

    bool Release(const StrokeKey& key, Point up) {
        if (!Move(key, up)) return false;
        phase_ = Phase::Released;
        return true;
    }

    // Only the frame presenter may certify that native ink is visible through this point.
    // A worker completion, native input return or release event is insufficient.
    bool PresentedThrough(const StrokeKey& key, std::uint64_t sequence) {
        if (!(key_ == key) || phase_ == Phase::Finished ||
            sequence < points_.front().sequence || sequence > points_.back().sequence)
            return false;
        auto it = points_.cbegin();
        while (it->sequence < sequence) ++it;
        if (it->sequence != sequence) return false;
        points_.erase(points_.cbegin(), it);
        firstPresented_ = true;
        if (phase_ == Phase::Released && points_.size() == 1) Finish();
        return true;
    }

    bool Cancel(const StrokeKey& key) noexcept {
        if (!(key_ == key) || phase_ == Phase::Finished) return false;
        Finish();
        return true;
    }

    bool Finished() const noexcept { return phase_ == Phase::Finished; }

    // The last presented point anchors the first remaining segment, even while still drawing.
    template<class Dot, class Segment>
    void DrawPending(Dot dot, Segment segment) const {
        if (points_.empty()) return;
        if (!firstPresented_) dot(points_.front());
        for (auto it = std::next(points_.cbegin()); it != points_.cend(); ++it)
            segment(*std::prev(it), *it);
    }
};
}

