#pragma once
#include "ui/native_slider_surface.h"

namespace vhsv::native_ui {
struct Selection { Coordinates coordinates{}; csp_515_6a80::RawChannels rgb{}; };
// A modal draft is separate from the drawing color. RGB changes made through
// another native color model invalidate its retained (possibly clipped) S.
class DialogSelection {
    std::optional<Selection> retained_;
public:
    void reset(std::optional<Selection> seed={}) noexcept {retained_=seed;}
    std::optional<Selection> read(csp_515_6a80::RawChannels rgb,float hue) noexcept {
        if(retained_&&retained_->rgb==rgb)return retained_;
        const auto c=from_rgb(rgb,hue);
        retained_=c?std::optional(Selection{*c,rgb}):std::nullopt;
        return retained_;
    }
    std::optional<Selection> edit(Selection current,unsigned component,double input) noexcept {
        if(component>2||!std::isfinite(input)||input<0||input>(component?100:360))return {};
        auto c=current.coordinates;
        const auto value=static_cast<float>(input/(component?100.:360.));
        if(component==0)c.h=value;else if(component==1)c.s=value;else c.v=value;
        const auto rgb=to_rgb(c);if(!rgb)return {};
        retained_=Selection{c,*rgb};return retained_;
    }
};
// UI-thread-only bridge. It carries coordinates, never native modal pointers.
struct DialogColorLink {
    virtual bool vhsv_enabled()const noexcept=0;
    virtual std::optional<Selection> begin_color_dialog()=0;
    virtual void preview_color_dialog(Selection selection)=0;
    virtual void end_color_dialog(std::optional<Selection> selection)=0;
protected:
    ~DialogColorLink()=default;
};
}
