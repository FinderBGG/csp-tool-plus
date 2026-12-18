#pragma once
#include <array>
#include <cstdint>
#include <type_traits>

// Only copied scalar geometry. These records grant no row/GPU admission and
// never retain context, callback, pixel, reader/cache or native-object pointers.
namespace BrushTailGeometry {
constexpr uint32_t Schema = 1;
constexpr uint32_t MaxSamplesPerMove = 8;
constexpr uint32_t MaxObservedMoves = 128;
struct Geometry {
    std::array<int32_t,4> origin{}, step{};
    int32_t width{}, height{}, clampX{}, clampY{};
    uint32_t format268{};
};
enum class Status : uint32_t { Ready=1, FormatExcluded=2, ReadFault=3 };
enum Flag : uint32_t {
    Returned=1, Accepted=2, Tainted=4, Stopped=8, CountsValid=16, Abnormal=32
};
// The owner adapter preserves LastError and catches faults only in its added
// scalar-copy operation. It must not catch/wrap the original row calculation.
using ReadFunction = Status(*)(const void*,Geometry&) noexcept;
struct Record {
    Geometry geometry{};
    uint64_t moveSequence{};
    uint32_t moveOrdinal{}, rowOrdinal{}, length{};
    int32_t first{}, last{}, y{};
    Status status{Status::ReadFault};
    uint32_t flags{};
};
struct Samples {
    std::array<Record,MaxSamplesPerMove> records{};
    uint32_t attempts{}, count{};
    bool limit{}, deadlineReached{};
};
static_assert(std::is_trivially_copyable_v<Geometry> && std::is_trivially_copyable_v<Record>);
}
