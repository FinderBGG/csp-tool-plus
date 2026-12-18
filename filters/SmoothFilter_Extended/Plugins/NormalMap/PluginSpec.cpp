#include "pch.h"
#include "ExtParams.h"

namespace SmoothExt {
const ExtPluginSpec& GetExtPluginSpec() noexcept {
    static const EnumChoiceSpec kOrient[] = {
        { 301, 301, 'u' },
        { 302, 302, 'd' },
    };
    static const PropItemSpec kProps[] = {
        { 200, PropKind::Decimal, ParamSlot::P0, 200, 's', 1.0, 100.0,  10.0, true, nullptr, 0 },
        { 300, PropKind::Enum,    ParamSlot::I0, 300, 'y', 0.0,   0.0, 301.0, true, kOrient, 2 },
    };
    static const ExtPluginSpec kSpec = {
        "E7B101AC-5C4F-4E2A-9B0C-8D6C3F10A00C",
        "SmoothFilter_NormalMap",
        ExtKind::NormalMap,
        100, 101, 'e', 'o',
        true, false, false, 0,
        kProps, 2
    };
    return kSpec;
}
}
