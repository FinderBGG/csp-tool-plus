#include "pch.h"
#include "ExtParams.h"

namespace SmoothExt {
const ExtPluginSpec& GetExtPluginSpec() noexcept {
    static const EnumChoiceSpec kDirChoices[] = {
        { 0, 106, 'o' },
        { 1, 107, 'o' },
        { 2, 108, 'o' },
    };
    static const EnumChoiceSpec kMethodChoices[] = {
        { 0, 110, 'h' },
        { 1, 109, 'h' },
    };
    static const PropItemSpec kProps[] = {
        { 1, PropKind::DecimalPixel, ParamSlot::P0, 111, 'g', 1.0, 100.0, 10.0, true, nullptr, 0 },
        { 2, PropKind::Integer,      ParamSlot::I0, 112, 'd', -180.0, 180.0, 0.0, true, nullptr, 0 },
        { 3, PropKind::Enum,         ParamSlot::I1, 104, 'o', 0.0, 2.0, 0.0, true, kDirChoices, 3 },
        { 4, PropKind::Enum,         ParamSlot::I2, 105, 'h', 0.0, 1.0, 0.0, true, kMethodChoices, 2 },
    };
    static const ExtPluginSpec kSpec = {
        "4034B383-D830-4D9B-9982-4DB2A006EBC4",
        "SmoothFilter_MotionBlur",
        ExtKind::MotionBlur,
        101, 102, 'c', 'm',
        true, false, false, 0,
        kProps, 4
    };
    return kSpec;
}
}
