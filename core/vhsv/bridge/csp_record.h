#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
namespace vhsv::csp_515_6a80 {
// Only for read-only diagnostics for the exact executable hash. These records
// contain cache flags and shared ownership. NEVER memcpy this struct into CSP.
struct ColorRecord {
    std::uint64_t vtable;
    std::uint32_t source_model,valid_caches;
    std::array<std::uint32_t,3> rgb;
    std::array<std::uint32_t,4> cmyk;
    std::array<std::uint32_t,3> hsv,hls,lab;
    std::uint64_t profile_object,profile_control;
};
static_assert(sizeof(ColorRecord)==0x60);
static_assert(offsetof(ColorRecord,rgb)==0x10&&offsetof(ColorRecord,hsv)==0x2c);
struct SelectionSnapshot {
    std::uint64_t vtable;
    std::int32_t active,previous;
    std::array<ColorRecord,2> colors;
    std::array<std::uint32_t,2> opacity;
};
static_assert(sizeof(SelectionSnapshot)==0xd8);
inline constexpr std::uint32_t singleton_rva=0x5576348;
inline constexpr std::uint32_t color_record_vtable_rva=0x45a5530;
inline constexpr std::uint32_t host_image_size=0x5cc5000;
inline constexpr char host_hash[]="6a80a8ff77f1b58cfbab73af6b7b3319706e0a6cbbbc44e87f09845ff5a31946";
}
