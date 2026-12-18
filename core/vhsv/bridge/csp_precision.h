#pragma once
#include "bridge/csp_record.h"
#include "bridge/csp_hsv.h"
#include "color/vhsv.h"
#include <cmath>
#include <optional>

namespace vhsv::csp_515_6a80 {
// Explicit adapter policy, not a claim of 32-bit canvas precision. RGB setter
// takes uint32 channels. Round our float output to nearest uint32 (ties up).
// Keep the native readback separately from the requested V-HSV coordinates.
inline std::optional<RawChannels> encode_rgb(Bgra value)noexcept{
    if(!finite(value)||value.a!=1)return std::nullopt;
    RawChannels out{};const std::array<float,3> rgb{value.r,value.g,value.b};
    for(unsigned i=0;i<3;++i){
        if(rgb[i]<0||rgb[i]>1)return std::nullopt;
        out[i]=static_cast<std::uint32_t>(std::floor(static_cast<double>(rgb[i])*4294967295.0+0.5));
    }
    return out;
}
inline Bgra decode_rgb(const RawChannels& rgb)noexcept{
    return {static_cast<float>(double(rgb[2])/4294967295.0),static_cast<float>(double(rgb[1])/4294967295.0),
            static_cast<float>(double(rgb[0])/4294967295.0),1};
}
}
