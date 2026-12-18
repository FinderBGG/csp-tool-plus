#include "pch.h"
#include "ExtParams.h"

namespace SmoothExt {
const ExtPluginSpec& GetExtPluginSpec() noexcept {
    static const EnumChoiceSpec kModes[] = {
        { 0, 110, 'o' },
        { 1, 111, 'o' },
    };
    static const PropItemSpec kProps[] = {
        { 1, PropKind::Enum,         ParamSlot::I0, 103, 'o', 0.0,  0.0, 0.0, true, kModes,  2 },
        { 2, PropKind::DecimalPixel, ParamSlot::P0, 104, 'v', 1.0, 20.0, 2.0, true, nullptr, 0 },
        { 3, PropKind::Boolean,      ParamSlot::I1, 105, 'r', 0.0,  1.0, 0.0, true, nullptr, 0 },
    };
    static const ExtPluginSpec kSpec = {
        "E7B101AD-5C4F-4E2A-9B0D-8D6C3F10A00D",
        "SmoothFilter_AdjustLineWidth",
        ExtKind::AdjustLineWidth,
        101, 102, 'l', 'w',
        true, false, false, 0,
        kProps, 3
    };
    return kSpec;
}
}
