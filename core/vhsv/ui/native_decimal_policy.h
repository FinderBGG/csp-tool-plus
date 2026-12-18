#pragma once
#include <cmath>
#include <cstdint>
#include <optional>

namespace vhsv::ui {
// 20 unsigned bits fit the signed native slider range, and resolve all three
// displayed decimal places of a 360-degree hue. This is UI transport precision.
inline constexpr int native_decimal_bits=20;
inline constexpr int native_decimal_max=(1<<native_decimal_bits)-1;
inline constexpr double native_decimal_scale=.001;
inline std::optional<int> decimal_display_value(int position,int bits,int extent) noexcept {
    if(bits<1||bits>30||extent<1||extent>360000)return {};
    const auto maximum=(std::uint32_t{1}<<bits)-1;
    if(position<0||static_cast<unsigned>(position)>maximum)return {};
    return static_cast<int>(std::floor(double(position)*extent/maximum+.5));
}
}
