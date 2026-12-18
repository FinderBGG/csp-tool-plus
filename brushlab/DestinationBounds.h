#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace BrushDestinationBounds {

struct Range {
    uintptr_t first{}, last{};
    bool Valid() const noexcept { return first && first < last; }
};
struct Plane {
    uintptr_t low = UINTPTR_MAX, high = 0;
    void Include(Range r) noexcept {
        low = (std::min)(low, r.first);
        high = (std::max)(high, r.last);
    }
    bool Outside(Range r) const noexcept { return r.last <= low || high <= r.first; }
};

// An instance belongs to one stable batch owner. Both original producers only
// append destinations until that owner completes a nonempty flush. The caller
// supplies its actual flush count, including finishes that bypass computation.
class Bounds {
    uint64_t generation_{};
    size_t seen_{};
    Plane alpha_, color_;
    bool valid_{true};
    static Range Checked(uintptr_t address, size_t count, unsigned bytes) noexcept {
        if (!address || !count || count > 4096 || count > (UINTPTR_MAX - address)/bytes) return {};
        return {address,address + count*bytes};
    }
public:
    template<class Destinations>
    bool ProvesDisjoint(const Destinations& prior, uint64_t generation, Range alpha, Range color) noexcept {
        if (!alpha.Valid() || !color.Valid() || prior.size() > 256) return false;
        if (generation_ != generation || seen_ > prior.size() || prior.empty()) {
            generation_ = generation;
            seen_ = 0; alpha_ = {}; color_ = {}; valid_ = true;
        }
        if (!valid_) return false;
        for (; seen_ < prior.size(); ++seen_) {
            const auto& d = prior[seen_];
            const Range a = Checked(reinterpret_cast<uintptr_t>(d.alpha), d.count, 2);
            const Range c = Checked(reinterpret_cast<uintptr_t>(d.rgb), d.count, 4);
            if (!a.Valid() || !c.Valid()) { valid_ = false; return false; }
            alpha_.Include(a); color_.Include(c);
        }
        return prior.empty() || (alpha_.Outside(alpha) && color_.Outside(color));
    }
};
}
