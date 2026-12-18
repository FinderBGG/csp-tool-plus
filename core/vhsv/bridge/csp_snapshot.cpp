#include "bridge/csp_snapshot.h"
#include "bridge/csp_host_table.h"
#include <limits>

namespace vhsv::csp_515_6a80 {
std::optional<ResolvedRgb> resolve_rgb(const CachedColor& color) {
    if((color.valid_caches&1u)&&color.rgb)
        return ResolvedRgb{*color.rgb,RgbResolution::ValidRgbCache};
    if(color.source_model==3&&(color.valid_caches&4u)&&color.hsv)
        return ResolvedRgb{csp_hsv_to_rgb(*color.hsv),RgbResolution::NativeHsvComputation};
    return {};
}
std::optional<CachedSelection> decode_snapshot(const SelectionSnapshot& raw, std::uintptr_t base) {
    const auto vtable_rva = vhsv::host_table().vt_pw_color_saver;
    if (!base || base > std::numeric_limits<std::uintptr_t>::max()-vtable_rva
        || raw.active < -1 || raw.active > 1 || raw.previous < 0 || raw.previous > 1)
        return {};
    CachedSelection result{static_cast<DrawingTarget>(raw.active),raw.previous,{}};
    for (unsigned i=0;i<2;++i) {
        const auto& input=raw.colors[i];
        if (input.vtable!=base+vtable_rva) return {};
        auto& output=result.colors[i];
        output.source_model=input.source_model;
        output.valid_caches=input.valid_caches;
        output.opacity_raw=raw.opacity[i];
        if (input.valid_caches&1u) {
            output.rgb=input.rgb;
            output.rgb8=std::array<std::uint8_t,3>{
                static_cast<std::uint8_t>(input.rgb[0]>>24),
                static_cast<std::uint8_t>(input.rgb[1]>>24),
                static_cast<std::uint8_t>(input.rgb[2]>>24)};
        }
        if (input.valid_caches&4u) output.hsv=input.hsv;
    }
    return result;
}
}
