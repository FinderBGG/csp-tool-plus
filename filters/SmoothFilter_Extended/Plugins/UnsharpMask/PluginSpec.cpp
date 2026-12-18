#include "pch.h"
#include "ExtParams.h"

namespace SmoothExt {
const ExtPluginSpec& GetExtPluginSpec() noexcept {
    static const PropItemSpec kProps[] = {
        { 1, PropKind::Integer, ParamSlot::I0, 103, 'r', 0.0, 255.0, 0.0, true, nullptr, 0 },
        { 2, PropKind::Integer, ParamSlot::I1, 104, 's', 0.0, 255.0, 0.0, true, nullptr, 0 },
        { 3, PropKind::Integer, ParamSlot::I2, 105, 't', 0.0, 255.0, 0.0, true, nullptr, 0 },
    };
    static const ExtPluginSpec kSpec = {
        "E7B101A6-5C4F-4E2A-9B06-8D6C3F10A006",
        "SmoothFilter_UnsharpMask",
        ExtKind::UnsharpMask,
        101, 102, 's', 'u',
        true, false, false, 0,
        kProps, 3
    };
    return kSpec;
}
}
