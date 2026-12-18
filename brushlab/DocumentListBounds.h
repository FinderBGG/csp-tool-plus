#pragma once
#include <cstddef>
#include <cstdint>

namespace BrushLabNativeDocuments {
enum class DocumentListStatus { Unseen, WithinLimit, BoundedSpare, EmptyLayout, Order, Alignment,
                                TooManyDocuments, ExcessReservation, WindowCount };
enum class DocumentListKind { Records, Tabs };

struct DocumentListSize {
    DocumentListStatus status{DocumentListStatus::Unseen};
    std::size_t used{}, reserved{};
    bool Accepted() const noexcept {
        return status==DocumentListStatus::WithinLimit || status==DocumentListStatus::BoundedSpare;
    }
};

inline DocumentListSize CheckDocumentList(std::uintptr_t first, std::uintptr_t last, std::uintptr_t end,
                                          std::size_t stride, std::size_t maxDocuments,
                                          std::size_t observedWindows) noexcept {
    if (!stride) return {DocumentListStatus::Alignment};
    if (!first) return {!last && !end ? DocumentListStatus::WithinLimit : DocumentListStatus::EmptyLayout};
    if (last<first || end<last) return {DocumentListStatus::Order};
    const auto usedBytes=last-first, reservedBytes=end-first;
    if (usedBytes%stride || reservedBytes%stride) return {DocumentListStatus::Alignment};
    const auto used=usedBytes/stride, reserved=reservedBytes/stride;
    if (used>maxDocuments) return {DocumentListStatus::TooManyDocuments,used,reserved};
    if (reserved<=maxDocuments) return {DocumentListStatus::WithinLimit,used,reserved};
    // Only the initialized prefix can be enumerated. For an over-reserved list,
    // corroborate its live count and apply an absolute reservation cap so
    // non-shrinking vectors remain accepted after closing documents.
    if (used>observedWindows) return {DocumentListStatus::WindowCount,used,reserved};
    const std::size_t maxReserved=maxDocuments<=(std::size_t(-1)/4)?(maxDocuments*4>256?maxDocuments*4:256):256;
    if (reserved>maxReserved) return {DocumentListStatus::ExcessReservation,used,reserved};
    return {DocumentListStatus::BoundedSpare,used,reserved};
}

struct DocumentListObservation {
    std::size_t inspected{}, acceptedWithSpare{};
    DocumentListSize last{};
    void Observe(DocumentListSize size) noexcept {
        ++inspected;
        if (size.status==DocumentListStatus::BoundedSpare) ++acceptedWithSpare;
        last=size;
    }
};
struct DocumentListObservations {
    DocumentListObservation records{}, tabs{};
};
}
