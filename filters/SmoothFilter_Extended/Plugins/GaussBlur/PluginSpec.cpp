#include "pch.h"
#include "ExtParams.h"

namespace SmoothExt {
const ExtPluginSpec& GetExtPluginSpec() noexcept {
    static const PropItemSpec kProps[] = {
        { 1, PropKind::Decimal, ParamSlot::P0, 103, 'b', 0.0, 255.0, 6.0, true, nullptr, 0 },
    };
    static const ExtPluginSpec kSpec = {
        "1E8B8396-201B-49D2-9AAC-33E5B76DA8AE",
        "SmoothFilter_GaussBlur",
        ExtKind::GaussianBlur,
        101, 102, 'c', 'g',
        true, false, false, 0,
        kProps, 1
    };
    return kSpec;
}
}
