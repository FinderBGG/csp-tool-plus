#include "pch.h"
#include "ExtParams.h"

namespace SmoothExt {
const ExtPluginSpec& GetExtPluginSpec() noexcept {
    static const EnumChoiceSpec kModes[] = {
        { 201, 201, 'r' },
        { 202, 202, 'l' },
    };
    static const PropItemSpec kProps[] = {
        { 200, PropKind::Enum,    ParamSlot::I0,          200, 'm',    0.0,   0.0, 201.0, true,  kModes,  2 },
        { 300, PropKind::Integer, ParamSlot::I1,          300, 'i',    0.0, 100.0,  40.0, true,  nullptr, 0 },
        { 400, PropKind::Integer, ParamSlot::I2,          400, 'a', -180.0, 180.0,  90.0, true,  nullptr, 0 },
        { 500, PropKind::Point,   ParamSlot::CenterPoint, 500, 'c',    0.0,   0.0,   0.0, false, nullptr, 0 },
    };
    static const ExtPluginSpec kSpec = {
        "E7B101AA-5C4F-4E2A-9B0A-8D6C3F10A00A",
        "SmoothFilter_ChromaticAberration",
        ExtKind::ChromaticAberration,
        100, 101, 'e', 'c',
        true, false, false, 0,
        kProps, 4
    };
    return kSpec;
}
}
