#pragma once
#include <optional>

namespace vhsv {
// V-HSV color model reference ABI only. These are NOT host native color layouts.
struct VHsv { float v, s, h6, a; };
struct Bgra { float b, g, r, a; };
enum class Model { SaiVhsv, Hsv };
static_assert(sizeof(VHsv)==16 && sizeof(Bgra)==16);

// Finite-input APIs; non-finite values return nullopt.
// float32 boundary, float64 intermediates, no premultiplication or ICC transform.
std::optional<Bgra> forward(VHsv input, Model model=Model::SaiVhsv);
std::optional<VHsv> inverse(Bgra input, Model model=Model::SaiVhsv);
std::optional<VHsv> from_ui(double degrees, double saturation_percent,
                           double value_percent, double alpha=1.0);
VHsv preserve_neutral_hue(VHsv converted, Bgra actual, float previous_h6);
bool finite(VHsv x);
bool finite(Bgra x);
bool same(Bgra x, Bgra y);
double unclipped_s_limit(double v);
}
