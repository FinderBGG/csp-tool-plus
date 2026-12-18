#pragma once
#include "bridge/csp_record.h"
#include "bridge/csp_hsv.h"
#include <optional>

namespace vhsv::csp_515_6a80 {
enum class DrawingTarget : std::int32_t { Transparent=-1, Main=0, Sub=1 };
struct CachedColor {
    std::uint32_t source_model, valid_caches, opacity_raw;
    // Raw caches are retained losslessly. A missing cache is never resolved by
    // calling host code from the diagnostic process or by using stale bytes.
    std::optional<std::array<std::uint32_t,3>> rgb, hsv;
    std::optional<std::array<std::uint8_t,3>> rgb8;
};
struct CachedSelection {
    DrawingTarget active;
    std::int32_t previous;
    std::array<CachedColor,2> colors;
};
enum class RgbResolution { ValidRgbCache, NativeHsvComputation };
struct ResolvedRgb {
    RawChannels rgb;
    RgbResolution method;
};
// Computes into our own memory only. Never relabels a derived value as a valid
// host RGB cache, and does not guess CMYK/HLS/Lab or profile transformations.
std::optional<ResolvedRgb> resolve_rgb(const CachedColor&);
// Does not take ownership of the copied profile pointers, dereference them,
// or call the host's record destructor. The caller must verify host identity.
std::optional<CachedSelection> decode_snapshot(const SelectionSnapshot&, std::uintptr_t host_base);
}
