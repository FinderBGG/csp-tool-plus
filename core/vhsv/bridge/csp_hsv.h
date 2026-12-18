#pragma once
#include <array>
#include <cstdint>
namespace vhsv::csp_515_6a80 {
using RawChannels=std::array<std::uint32_t,3>;
// CSP's native HSV record conversion, not SAI V-HSV. Domain: three uint32s.
// Uses high 16 bits and expands truncated uint16 RGB back to repeated words.
RawChannels csp_hsv_to_rgb(const RawChannels& hsv);
}
