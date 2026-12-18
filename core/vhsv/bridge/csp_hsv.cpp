#include "bridge/csp_hsv.h"
#include <cmath>
namespace vhsv::csp_515_6a80 {
RawChannels csp_hsv_to_rgb(const RawChannels& hsv) {
    // Constant bytes 17 80 16 80 16 80 76 3f at RVA 0x4594930.
    double hue=static_cast<double>(hsv[0]>>16)*0x1.6801680168017p-8;
    const double saturation=static_cast<double>(hsv[1]>>16)/65535.0;
    const double value=static_cast<double>(hsv[2]>>16)/65535.0;
    // The native endpoint is explicitly 359 degrees, not a wrap to zero.
    if(hue>=360.0)hue=359.0;
    double sector_integer=0.0;
    const double fraction=std::modf(std::fmod(hue,360.0)/60.0,&sector_integer);
    const double p=(1.0-saturation)*value;
    const double q=(1.0-fraction*saturation)*value;
    const double t=(1.0-(1.0-fraction)*saturation)*value;
    std::array<double,3> rgb{};
    switch(static_cast<unsigned>(sector_integer)) {
    case 0:rgb={value,t,p};break;
    case 1:rgb={q,value,p};break;
    case 2:rgb={p,value,t};break;
    case 3:rgb={p,q,value};break;
    case 4:rgb={t,p,value};break;
    case 5:rgb={value,p,q};break;
    }
    RawChannels output{};
    for(unsigned i=0;i<3;++i)
        output[i]=static_cast<std::uint32_t>(rgb[i]*65535.0)*0x00010001u;
    return output;
}
}
