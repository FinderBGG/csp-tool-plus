#pragma once
#include "RegionTail.h"
#include <atomic>

namespace BrushLabRegionTail {

// Each attempted row contributes to exactly one outcome. A partial or exceptional
// row can report different tail and native counts. Keep those contributions separate.
class TailTotals {
    std::atomic<uint64_t> admitted_{0}, refused_{0}, rowPixels_{0};
    std::atomic<uint64_t> matchedPixels_{0}, unmatchedTail_{0}, unmatchedSamples_{0}, exceptions_{0};

public:
    void Record(bool admitted, uint32_t rowPixels, uint32_t tailPixels,
                uint32_t nativeSamples, bool exception) noexcept {
        constexpr auto order = std::memory_order_relaxed;
        if (admitted) {
            admitted_.fetch_add(1, order);
            rowPixels_.fetch_add(rowPixels, order);
        } else {
            refused_.fetch_add(1, order);
            tailPixels = 0;
        }
        if (tailPixels == nativeSamples) {
            if (tailPixels) matchedPixels_.fetch_add(tailPixels, order);
        } else {
            if (tailPixels) unmatchedTail_.fetch_add(tailPixels, order);
            if (nativeSamples) unmatchedSamples_.fetch_add(nativeSamples, order);
        }
        if (exception) exceptions_.fetch_add(1, order);
    }

    void ReadInto(Status& output) const noexcept {
        constexpr auto order = std::memory_order_relaxed;
        output.tailAdmitted = admitted_.load(order);
        output.tailRefused = refused_.load(order);
        output.tailAttempts = output.tailAdmitted + output.tailRefused;
        output.admittedRowPixels = rowPixels_.load(order);
        const auto matched = matchedPixels_.load(order);
        output.tailPixels = matched + unmatchedTail_.load(order);
        output.nativeTailSamples = matched + unmatchedSamples_.load(order);
        output.nativeExceptions = exceptions_.load(order);
    }
};
}
