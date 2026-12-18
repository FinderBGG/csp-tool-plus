#include "pch.h"
#include "ExtParams.h"

namespace SmoothExt {
const ExtPluginSpec& GetExtPluginSpec() noexcept {
    static const PropItemSpec kProps[] = {
        { 100, PropKind::Decimal, ParamSlot::P0, 103, 's', 0.2, 280.0, 14.1, true, nullptr, 0 },
    };
    static const ExtPluginSpec kSpec = {
        "E7B101A8-5C4F-4E2A-9B08-8D6C3F10A008",
        "SmoothFilter_Mosaic",
        ExtKind::Mosaic,
        101, 102, 'e', 'm',
        true, true, false, 0,
        kProps, 1
    };
    return kSpec;
}
}
