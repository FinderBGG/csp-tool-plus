#include "pch.h"
#include "ExtParams.h"

namespace SmoothExt {
const ExtPluginSpec& GetExtPluginSpec() noexcept {
    static const EnumChoiceSpec kColorMode[] = {
        { 201, 201, 'c' },
        { 202, 202, 'g' },
    };
    static const PropItemSpec kProps[] = {
        { 200, PropKind::Enum,    ParamSlot::I0, 200, 'm', 0.0,   0.0, 201.0, true, kColorMode, 2 },
        { 300, PropKind::Decimal, ParamSlot::P0, 300, 's', 0.0, 400.0,  30.0, true, nullptr,    0 },
    };
    static const ExtPluginSpec kSpec = {
        "E7B101A9-5C4F-4E2A-9B09-8D6C3F10A009",
        "SmoothFilter_Noise",
        ExtKind::Noise,
        100, 101, 'e', 'n',
        true, false, false, 0,
        kProps, 2
    };
    return kSpec;
}
}
