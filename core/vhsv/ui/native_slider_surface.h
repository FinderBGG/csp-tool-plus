#pragma once
#include "ui/native_picker_coordinates.h"

namespace vhsv::native_ui {
// RGB cannot encode a selection in the clipped portion of the V-HSV square.
// Share the last explicit request across the wheel and sliders until a native
// external selection (including same-color eyedropper completion) replaces it.
inline std::optional<Coordinates> selection_coordinates(csp_515_6a80::RawChannels rgb,
    bool remembered, Coordinates requested, csp_515_6a80::RawChannels selected, float neutral_h) noexcept {
    if(remembered && rgb==selected && valid(requested))return requested;
    return from_rgb(rgb,neutral_h);
}
inline std::optional<Coordinates> slider_sample(Coordinates selected,unsigned component,int index,int count) noexcept {
    if(!valid(selected)||component>2||count<=0||index<0||index>=count)return {};
    // Native gradients sample the left/top endpoint and divide by the number
    // of pixels, not count-1. The hue bar keeps CSP's full-color hue convention.
    const float t=static_cast<float>(double(index)/count);
    if(component==0)return Coordinates{t,1,1};
    if(component==1)selected.s=t;else selected.v=t;
    return selected;
}
}
