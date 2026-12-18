#pragma once
#include "ui/native_picker_coordinates.h"
#include <algorithm>
#include <array>
#include <cmath>
namespace vhsv::native_ui {
struct ButtonRect {int x,y,size;bool contains(float px,float py)const noexcept{
    return px>=x&&py>=y&&px<x+size&&py<y+size;
}};
inline ButtonRect wheel_button(double scale,int width,int height)noexcept{
    if(!std::isfinite(scale)||scale<=0||width<48||height<48)return {};
    const int min_dim=(std::min)(width,height);
    // 10% smaller than the 26px box (23.4*scale hitbox, scaled by DPI) with no
    // background box, clamped to stay clear of the hue ring.
    const int max_size=(std::max)(8,(min_dim*17)/100);
    const int size=std::clamp(int(std::lround(23.4*scale)),8,max_size);
    const int max_margin=(std::max)(1,(min_dim*18)/100-size);
    const int margin=std::clamp(int(std::lround(3*scale)),1,max_margin);
    return {margin,margin,size};
}
inline int wheel_button_icon_padding(int box_size,double scale)noexcept{
    if(box_size<10)return 0;
    const int target=std::isfinite(scale)&&scale>0?int(std::lround(1*scale)):1;
    const int max_pad=(box_size-8)/2;
    return std::clamp(target,1,(std::max)(1,max_pad));
}
inline std::array<int,4> wheel_button_logical_rect(const std::array<int,4>& wheel_rect,ButtonRect button,double scale)noexcept{
    if(!button.size||!std::isfinite(scale)||scale<=0)return {};
    const int left=wheel_rect[0]+int(std::floor(double(button.x)/scale));
    const int top=wheel_rect[1]+int(std::floor(double(button.y)/scale));
    const int right=wheel_rect[0]+int(std::ceil(double(button.x+button.size)/scale));
    const int bottom=wheel_rect[1]+int(std::ceil(double(button.y+button.size)/scale));
    if(right<=left||bottom<=top)return {};
    return {left,top,right,bottom};
}
// Anti-aliased rounded-square icon matching assets/vhsv-mode.svg (vertical
// dithered gradient) and assets/hsv-mode.svg (diagonal dithered gradient).
// Normalized geometry keeps the icon crisp across CSP DPI scales while
// preserving top/top-left-bright orientation in both dark and light themes.
struct IconRgb { unsigned char r, g, b; };
enum class ButtonState : unsigned char { Normal = 0, Hovered = 1, Pressed = 2 };
struct ButtonTheme {
    IconRgb accent{60, 160, 255};
    bool dark = true;
};
inline IconRgb lerp_rgb(IconRgb a, IconRgb b, float t) noexcept {
    const float u = std::clamp(t, 0.f, 1.f);
    auto mix = [&](unsigned char ca, unsigned char cb) -> unsigned char {
        const float v = static_cast<float>(ca) * (1.f - u) + static_cast<float>(cb) * u;
        return static_cast<unsigned char>(std::clamp(static_cast<int>(std::lround(v)), 0, 255));
    };
    return {mix(a.r, b.r), mix(a.g, b.g), mix(a.b, b.b)};
}
inline IconRgb normalize_accent(IconRgb accent) noexcept {
    const int peak = (std::max)({int(accent.r), int(accent.g), int(accent.b)});
    if (peak <= 0) return {60, 160, 255};
    if (peak >= 220) return accent;
    const float gain = 235.f / static_cast<float>(peak);
    auto boost = [&](unsigned char c) -> unsigned char {
        return static_cast<unsigned char>(std::clamp(static_cast<int>(std::lround(static_cast<float>(c) * gain)), 0, 255));
    };
    return {boost(accent.r), boost(accent.g), boost(accent.b)};
}
inline float wheel_icon_sdf(float px, float py, float half, float radius) noexcept {
    const float qx = std::abs(px) - (half - radius);
    const float qy = std::abs(py) - (half - radius);
    const float out = std::hypot((std::max)(qx, 0.f), (std::max)(qy, 0.f));
    const float inn = (std::min)((std::max)(qx, qy), 0.f);
    return out + inn - radius;
}
inline float wheel_icon_bayer(int bx, int by) noexcept {
    static constexpr unsigned char kBayer4[4][4] = {
        { 0,  8,  2, 10},
        {12,  4, 14,  6},
        { 3, 11,  1,  9},
        {15,  7, 13,  5}
    };
    return (static_cast<float>(kBayer4[by & 3][bx & 3]) + 0.5f) / 16.f;
}
inline bool wheel_icon_pixel_styled(int x, int y, int size, bool vhsv,
    IconRgb border_col, IconRgb bright_col, IconRgb dark_col,
    unsigned char bg_r, unsigned char bg_g, unsigned char bg_b, IconRgb& out) noexcept {
    if (size < 8 || x < 0 || y < 0 || x >= size || y >= size) return false;
    const float s = static_cast<float>(size);
    const float half = s * 0.465f;
    const float radius = s * 0.195f;
    const float stroke = (std::max)(1.05f, s * 0.060f);
    int outside = 0, border = 0, inside = 0;
    for (int sy = 0; sy < 4; ++sy) {
        const float fy = (static_cast<float>(y) + (static_cast<float>(sy) + 0.5f) * 0.25f) - s * 0.5f;
        for (int sx = 0; sx < 4; ++sx) {
            const float fx = (static_cast<float>(x) + (static_cast<float>(sx) + 0.5f) * 0.25f) - s * 0.5f;
            const float d = wheel_icon_sdf(fx, fy, half, radius);
            if (d > 0.f) ++outside;
            else if (d > -stroke) ++border;
            else ++inside;
        }
    }
    if (outside == 16) return false;
    const float inner_half = (std::max)(1.f, half - stroke);
    const float nx = std::clamp(((static_cast<float>(x) + 0.5f) - (s * 0.5f - inner_half)) / (2.f * inner_half), 0.f, 1.f);
    const float ny = std::clamp(((static_cast<float>(y) + 0.5f) - (s * 0.5f - inner_half)) / (2.f * inner_half), 0.f, 1.f);
    // V-HSV = vertical gradient (top bright -> bottom dark, uniform luminance rows);
    // HSV = diagonal gradient (top-left bright -> bottom-right dark).
    const float raw_t = vhsv ? ny : (0.5f * nx + 0.5f * ny);
    const float t = std::clamp(raw_t * 1.08f - 0.04f, 0.f, 1.f);
    const int cell = size < 27 ? 1 : 2;
    const float b = wheel_icon_bayer(x / cell, y / cell);
    constexpr float kLevels = 3.f;
    const float q = std::clamp(std::floor(t * kLevels + b) / kLevels, 0.f, 1.f);
    const float shade = 0.78f * q + 0.22f * t;

    const float w_out = static_cast<float>(outside) * (1.f / 16.f);
    const float w_brd = static_cast<float>(border) * (1.f / 16.f);
    const float w_in = static_cast<float>(inside) * (1.f / 16.f);
    auto mix = [&](unsigned char bg, unsigned char brd, unsigned char brt, unsigned char drk) -> unsigned char {
        const float fill = static_cast<float>(brt) * (1.f - shade) + static_cast<float>(drk) * shade;
        const float v = static_cast<float>(bg) * w_out + static_cast<float>(brd) * w_brd + fill * w_in;
        return static_cast<unsigned char>(std::clamp(static_cast<int>(std::lround(v)), 0, 255));
    };
    out = {
        mix(bg_r, border_col.r, bright_col.r, dark_col.r),
        mix(bg_g, border_col.g, bright_col.g, dark_col.g),
        mix(bg_b, border_col.b, bright_col.b, dark_col.b)
    };
    return true;
}
inline bool wheel_icon_pixel(int x, int y, int size, bool vhsv, bool dark,
    unsigned char bg_r, unsigned char bg_g, unsigned char bg_b, IconRgb& out) noexcept {
    const unsigned char br = dark ? 236 : 250;
    return wheel_icon_pixel_styled(x, y, size, vhsv, {0, 0, 0}, {br, br, br}, {22, 22, 22},
        bg_r, bg_g, bg_b, out);
}
// Renders the color-space icon directly with transparent background in all states.
// The outer border stays crisp black while hover and press highlight the icon
// interior using CSP's native UI accent color instead of a background box.
inline bool wheel_button_pixel(int x, int y, int box_size, double scale, bool vhsv,
    ButtonState state, const ButtonTheme& theme,
    unsigned char bg_r, unsigned char bg_g, unsigned char bg_b, IconRgb& out) noexcept {
    if (box_size < 8 || x < 0 || y < 0 || x >= box_size || y >= box_size) return false;
    const int pad = wheel_button_icon_padding(box_size, scale);
    const int icon_size = box_size - 2 * pad;
    if (icon_size < 8) return false;
    if (state == ButtonState::Normal) {
        return wheel_icon_pixel(x - pad, y - pad, icon_size, vhsv, theme.dark, bg_r, bg_g, bg_b, out);
    }
    const IconRgb accent = normalize_accent(theme.accent);
    const IconRgb border_col{0, 0, 0};
    IconRgb bright_col{}, dark_col{};
    if (state == ButtonState::Hovered) {
        if (theme.dark) {
            bright_col = lerp_rgb(accent, {255, 255, 255}, 0.58f);
            dark_col   = lerp_rgb({14, 26, 44}, accent, 0.45f);
        } else {
            bright_col = lerp_rgb(accent, {255, 255, 255}, 0.72f);
            dark_col   = lerp_rgb({14, 54, 118}, accent, 0.46f);
        }
    } else {
        if (theme.dark) {
            bright_col = lerp_rgb(accent, {255, 255, 255}, 0.30f);
            dark_col   = lerp_rgb({10, 26, 52}, accent, 0.28f);
        } else {
            bright_col = lerp_rgb(accent, {255, 255, 255}, 0.50f);
            dark_col   = lerp_rgb({8, 36, 86}, accent, 0.25f);
        }
    }
    return wheel_icon_pixel_styled(x - pad, y - pad, icon_size, vhsv,
        border_col, bright_col, dark_col, bg_r, bg_g, bg_b, out);
}
inline int wheel_icon(float x, float y, bool vhsv) noexcept {
    const float d = wheel_icon_sdf(x - 0.5f, y - 0.5f, 0.465f, 0.195f);
    if (d > 0.f) return 0;
    if (d > -0.060f) return 1;
    const float nx = std::clamp((x - 0.095f) / 0.81f, 0.f, 1.f);
    const float ny = std::clamp((y - 0.095f) / 0.81f, 0.f, 1.f);
    const float t = vhsv ? ny : (0.5f * nx + 0.5f * ny);
    return t >= 0.5f ? 2 : 3;
}
struct Square {float cx,cy,half,border;float sample_x=.5f,sample_y=.5f;};
inline float native_sample_phase(int extent,float half,float border)noexcept{
    const double start=float(extent)-((half+border)+(half+border));
    const int first=int(start+(start>=0?1e-8:-.99999999))+1;
    return (first&1)*.5f;
}
inline std::optional<Coordinates> square_color(Square q,int x,int y,float hue)noexcept{
    if(!std::isfinite(q.half)||q.half<=0||!std::isfinite(q.border))return {};
    const float dx=float(x)+q.sample_x-q.cx,dy=float(y)+q.sample_y-q.cy;
    // Leave CSP's border and antialiasing pixels intact. Only its fully covered
    // color interior is replaced; the native hue ring and handles are retained.
    if(q.half-std::max(std::abs(dx),std::abs(dy))<std::max(1.f,q.border))return {};
    Coordinates c{hue,(dx+q.half)/(2*q.half),(q.half-dy)/(2*q.half)};
    return valid(c)?std::optional(c):std::nullopt;
}
}
