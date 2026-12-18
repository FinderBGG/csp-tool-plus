#include "pch.h"
#include "ExtParams.h"

namespace SmoothExt {
const ExtPluginSpec& GetExtPluginSpec() noexcept {
    static const EnumChoiceSpec kModes[] = {
        { 0, 110, 'm' },
        { 1, 111, 'm' },
        { 2, 112, 'm' },
        { 3, 113, 'm' },
    };
    static const PropItemSpec kProps[] = {
        { 1, PropKind::DecimalPixel, ParamSlot::P0, 103, 's', 1.0, 50.0, 4.0, true, nullptr, 0 },
        { 2, PropKind::Enum,         ParamSlot::I0, 104, 'm', 0.0,  0.0, 0.0, true, kModes,  4 },
    };
    static const ExtPluginSpec kSpec = {
        "E7B101AE-5C4F-4E2A-9B0E-8D6C3F10A00E",
        "SmoothFilter_RemoveDust",
        ExtKind::RemoveDust,
        101, 102, 'l', 'd',
        true, false, false, 0,
        kProps, 2
    };
    return kSpec;
}
}
