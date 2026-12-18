#pragma once

#include <cstdint>

namespace BrushLabTabTarget {

struct Host {
    std::uint64_t pid{}, creation{}, main{};
};

// Half-open rectangles in one screen coordinate system.
struct Rect {
    std::int32_t left{}, top{}, right{}, bottom{};
};

struct View {
    std::uint64_t canvas{};
    // Enrollment ID from a separately witnessed document creation/activation.
    // Two windows or two labels by themselves do not establish two documents.
    std::uint64_t document{};
    Rect tab{}, body{};
};

struct Snapshot {
    Host host{};
    std::uint64_t qpc{}, foreground{}, activeCanvas{};
    std::uint32_t canvasCount{}, documentTabCount{};
    // Both inventories must be complete, including any overflow. Enrollment
    // must still bind each document to exactly this live canvas in this host.
    bool inventoryComplete{};
    // Both bodies are positively identified text-only click regions. Exclude
    // close, overflow, pin, borders and other non-activation controls.
    bool bodiesVerified{};
    View active{}, inactive{};
};

struct Press {
    Host host{};
    std::uint64_t qpc{}, hit{};
    std::int32_t x{}, y{};
    std::uint32_t message{};
    // Use zero only when sampled as clear on the real left-button down.
    std::uint32_t modifiers{UINT32_MAX}, otherButtons{UINT32_MAX};
};

enum class Outcome : std::uint32_t { Unknown = 0, TargetKnown = 1, AlreadyActive = 2 };
struct Result {
    Outcome outcome{};
    std::uint64_t canvas{};
};

namespace detail {
inline bool SameHost(const Host& a, const Host& b) noexcept {
    return a.pid != 0 && a.pid <= UINT32_MAX && a.creation != 0 && a.main != 0 &&
           a.pid == b.pid && a.creation == b.creation && a.main == b.main;
}
inline bool SameRect(const Rect& a, const Rect& b) noexcept {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}
inline bool Contains(const Rect& a, std::int32_t x, std::int32_t y) noexcept {
    return a.left <= x && x < a.right && a.top <= y && y < a.bottom;
}
inline bool ValidView(const View& v, std::uint64_t main) noexcept {
    return v.canvas != 0 && v.canvas != main && v.document != 0 &&
           v.tab.left < v.body.left && v.body.left < v.body.right && v.body.right < v.tab.right &&
           v.tab.top < v.body.top && v.body.top < v.body.bottom && v.body.bottom < v.tab.bottom;
}
inline bool ValidSnapshot(const Snapshot& s) noexcept {
    const auto& a = s.active;
    const auto& b = s.inactive;
    return s.qpc != 0 && s.foreground == s.host.main && s.activeCanvas == a.canvas &&
           s.inventoryComplete && s.bodiesVerified && s.canvasCount == 2 && s.documentTabCount == 2 &&
           ValidView(a, s.host.main) && ValidView(b, s.host.main) &&
           a.canvas != b.canvas && a.document != b.document &&
           a.tab.top < b.tab.bottom && b.tab.top < a.tab.bottom &&
           (a.tab.right <= b.tab.left || b.tab.right <= a.tab.left);
}
inline bool SameBinding(const View& a, const View& b) noexcept {
    return a.canvas == b.canvas && a.document == b.document;
}
inline bool Unchanged(const View& a, const View& b) noexcept {
    return SameBinding(a, b) && SameRect(a.tab, b.tab) && SameRect(a.body, b.body);
}
} // namespace detail

// Supply adjacent fresh snapshots around one actual press. Invalidate enrollment
// after a document/view closes, even if its handle is subsequently recycled.
inline Result Classify(const Snapshot& before, const Press& down, const Snapshot& after) noexcept {
    using namespace detail;
    if (!SameHost(before.host, down.host) || !SameHost(before.host, after.host) ||
        !ValidSnapshot(before) || !ValidSnapshot(after) || before.qpc >= after.qpc ||
        down.qpc < before.qpc || down.qpc > after.qpc || down.hit != before.host.main ||
        down.message != 0x0201u || down.modifiers != 0 || down.otherButtons != 0 ||
        !Contains(before.inactive.body, down.x, down.y)) {
        return {};
    }
    if (Unchanged(before.active, after.active) && Unchanged(before.inactive, after.inactive)) {
        return {Outcome::TargetKnown, before.inactive.canvas};
    }
    // Native activation may change tab widths. Require the precise enrolled pair
    // to exchange active roles while preserving their physical left/right order.
    // This outcome reports the observed active view and must never trigger a retry.
    if (SameBinding(before.inactive, after.active) && SameBinding(before.active, after.inactive) &&
        (before.active.tab.left < before.inactive.tab.left) == (after.inactive.tab.left < after.active.tab.left)) {
        return {Outcome::AlreadyActive, after.active.canvas};
    }
    return {};
}

inline std::uint64_t Resolve(const Snapshot& before, const Press& down, const Snapshot& after) noexcept {
    const auto result = Classify(before, down, after);
    return result.outcome == Outcome::TargetKnown ? result.canvas : 0;
}

} // namespace BrushLabTabTarget
