#pragma once
#include "bridge/csp_precision.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

namespace vhsv::native_ui {
// PWColorPickerCtrl mode 1 coordinates. H is one turn, not degrees or h6.
// Pure adapter only: this does not enable hooks or change any host control.
struct Coordinates {float h,s,v;};
inline bool valid(Coordinates x)noexcept{
    return std::isfinite(x.h)&&std::isfinite(x.s)&&std::isfinite(x.v)
        &&x.h>=0&&x.h<=1&&x.s>=0&&x.s<=1&&x.v>=0&&x.v<=1;
}
inline std::optional<csp_515_6a80::RawChannels> encode_coordinates(Coordinates x)noexcept{
    if(!valid(x))return std::nullopt;
    csp_515_6a80::RawChannels out{};
    const std::array<float,3> in{x.h,x.s,x.v};
    for(unsigned i=0;i<3;++i)
        out[i]=static_cast<std::uint32_t>(std::floor(double(in[i])*4294967295.0+0.5));
    return out;
}
inline Coordinates decode_coordinates(csp_515_6a80::RawChannels x)noexcept{
    // Match native uint32 -> float -> multiply, including float roundoff.
    constexpr float scale=static_cast<float>(1.0/4294967295.0);
    return {static_cast<float>(x[0])*scale,static_cast<float>(x[1])*scale,
            static_cast<float>(x[2])*scale};
}
inline std::optional<VHsv> to_request(Coordinates x)noexcept{
    if(!valid(x))return std::nullopt;
    return VHsv{x.v,x.s,static_cast<float>(double(x.h)*6.0),1};
}
inline std::optional<Coordinates> from_request(VHsv x)noexcept{
    if(!finite(x)||x.h6<0||x.h6>6||x.s<0||x.s>1||x.v<0||x.v>1||x.a!=1)
        return std::nullopt;
    return Coordinates{static_cast<float>(double(x.h6)/6.0),x.s,x.v};
}
inline std::optional<csp_515_6a80::RawChannels> to_rgb(Coordinates x)noexcept{
    const auto request=to_request(x);if(!request)return std::nullopt;
    const auto rgb=forward(*request,Model::SaiVhsv);
    return rgb?csp_515_6a80::encode_rgb(*rgb):std::nullopt;
}
inline std::optional<Coordinates> from_rgb(csp_515_6a80::RawChannels x,float neutral_h=0)noexcept{
    const auto rgb=csp_515_6a80::decode_rgb(x);
    auto request=inverse(rgb,Model::SaiVhsv);if(!request)return std::nullopt;
    // Native selection can remember hue at neutral/near-neutral colors without changing RGB,
    // aligned with inverse()'s c <= 1e-6 neutral chroma threshold.
    const double r=rgb.r<=0.0?0.0:(rgb.r>=1.0?1.0:double(rgb.r));
    const double g=rgb.g<=0.0?0.0:(rgb.g>=1.0?1.0:double(rgb.g));
    const double b=rgb.b<=0.0?0.0:(rgb.b>=1.0?1.0:double(rgb.b));
    const double c=(std::max)({r,g,b})-(std::min)({r,g,b});
    if(c<=1e-6&&std::isfinite(neutral_h)&&neutral_h>=0&&neutral_h<=1)
        request->h6=static_cast<float>(double(neutral_h)*6.0);
    return from_request(*request);
}
}
