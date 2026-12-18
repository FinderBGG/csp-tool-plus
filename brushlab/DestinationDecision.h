#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace BrushDestinationBounds {

// Only an already selected admission owns a record. Add may run again once
// after Finish. This diagnostic stores counts only, never pixel addresses.
struct DecisionSample {
    enum class Route : uint8_t { Empty, Certified, FullScan, NoOwner };
    struct Attempt { Route route{}; uint8_t prior{}; };
    std::array<Attempt, 2> attempts{};
    uint8_t size{};
    bool overflow{};

    void Observe(size_t prior, bool hasOwner, bool disjoint) noexcept {
        if (size == attempts.size() || prior >= 256) { overflow = true; return; }
        const Route route = prior == 0 ? Route::Empty : disjoint ? Route::Certified
                                     : hasOwner ? Route::FullScan : Route::NoOwner;
        attempts[size++] = {route, static_cast<uint8_t>(prior)};
    }
    void Append(FILE* file) const noexcept {
        std::fprintf(file, ",\"destination_decisions\":{\"schema\":1,\"overflow\":%s,\"attempts\":[",
                     overflow ? "true" : "false");
        for (unsigned i = 0; i < size; ++i)
            std::fprintf(file, "%s[%u,%u]", i ? "," : "", unsigned(attempts[i].route), unsigned(attempts[i].prior));
        std::fputs("]}", file);
    }
};
static_assert(sizeof(DecisionSample) <= 8);
}
