#pragma once
#include "color/vhsv.h"
#include <cstdint>
#include <optional>
#include <string_view>

namespace vhsv::ui {
inline constexpr int width=320,height=490;
struct Point {double x,y;};
struct Rect {double left,top,right,bottom;};
inline constexpr Point center{160,153};
inline constexpr double outer_radius=124,inner_radius=107;
inline constexpr Rect sv_rect{85,78,235,228};
inline constexpr double slider_left=42,slider_right=222;
inline constexpr double row_y(int i){return 328+i*42;}
enum class Part {None,Ring,SV,H,S,V};
Part hit(Point p);
VHsv moved(VHsv value,Part part,Point p);
double component(VHsv value,int index);
std::optional<VHsv> with_component(VHsv value,int index,double number);
// Strict decimal input: rejects NaN, infinity, exponent notation and junk.
// Dot and a single comma are accepted as decimal separators, never grouping.
std::optional<double> decimal(std::wstring_view text,double maximum);
std::uint32_t pixel(Bgra value); // 0x00RRGGBB for a top-down 32-bit DIB.
std::uint32_t model_pixel(VHsv value);
}
