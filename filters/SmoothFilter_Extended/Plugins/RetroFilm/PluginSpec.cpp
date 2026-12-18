#include "pch.h"
#include "ExtParams.h"

namespace SmoothExt {
const ExtPluginSpec& GetExtPluginSpec() noexcept {
    static const EnumChoiceSpec kPresets[] = {
        { 801, 801, 'v' },
        { 802, 802, 'm' },
        { 803, 803, 'w' },
        { 804, 804, 'n' },
    };
    static const EnumChoiceSpec kEffects[] = {
        { 701, 701, 'n' },
        { 702, 702, 's' },
        { 703, 703, 'l' },
        { 704, 704, 'a' },
        { 705, 705, 'b' },
        { 706, 706, 'c' },
    };
    static const PropItemSpec kProps[] = {
        { 800, PropKind::Enum,    ParamSlot::I0,          800, 'p', 0.0,   0.0, 801.0, true,  kPresets, 4 },
        { 700, PropKind::Enum,    ParamSlot::I1,          700, 'e', 0.0,   0.0, 706.0, true,  kEffects, 6 },
        { 300, PropKind::Integer, ParamSlot::I2,          300, 'i', 0.0, 100.0,  20.0, true,  nullptr,  0 },
        { 500, PropKind::Point,   ParamSlot::CenterPoint, 500, 'c', 0.0,   0.0,   0.0, false, nullptr,  0 },
        { 600, PropKind::Decimal, ParamSlot::P0,          600, 'n', 0.0, 400.0,  30.0, true,  nullptr,  0 },
    };
    static const ExtPluginSpec kSpec = {
        "E7B101AB-5C4F-4E2A-9B0B-8D6C3F10A00B",
        "SmoothFilter_RetroFilm",
        ExtKind::RetroFilm,
        100, 101, 'e', 'f',
        true, false, true, 0,
        kProps, 5
    };
    return kSpec;
}
}
