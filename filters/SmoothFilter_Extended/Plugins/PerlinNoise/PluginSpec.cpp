#include "pch.h"
#include "ExtParams.h"

namespace SmoothExt {
const ExtPluginSpec& GetExtPluginSpec() noexcept {
    static const PropItemSpec kProps[] = {
        { 1, PropKind::Decimal, ParamSlot::P0, 103, 's',     1.0,  500.0, 50.0, true, nullptr, 0 },
        { 2, PropKind::Decimal, ParamSlot::P1, 104, 'a',     0.0,    2.0,  1.0, true, nullptr, 0 },
        { 3, PropKind::Decimal, ParamSlot::P2, 105, 't',     0.0,    1.0,  0.4, true, nullptr, 0 },
        { 4, PropKind::Integer, ParamSlot::I0, 106, 'r',     1.0,    8.0,  4.0, true, nullptr, 0 },
        { 5, PropKind::Decimal, ParamSlot::P3, 107, 'x', -1000.0, 1000.0,  0.0, true, nullptr, 0 },
        { 6, PropKind::Decimal, ParamSlot::P4, 108, 'y', -1000.0, 1000.0,  0.0, true, nullptr, 0 },
    };
    static const ExtPluginSpec kSpec = {
        "E7B101A7-5C4F-4E2A-9B07-8D6C3F10A007",
        "SmoothFilter_PerlinNoise",
        ExtKind::PerlinNoise,
        101, 102, 'r', 'p',
        true, true, false, 0,
        kProps, 6
    };
    return kSpec;
}
}
