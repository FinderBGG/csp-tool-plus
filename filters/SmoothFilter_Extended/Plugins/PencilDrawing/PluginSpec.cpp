#include "pch.h"
#include "ExtParams.h"

namespace SmoothExt {
const ExtPluginSpec& GetExtPluginSpec() noexcept {
    static const PropItemSpec kProps[] = {
        {  1, PropKind::Boolean, ParamSlot::I0, 201, 'o', 0.0,   1.0,   1.0, true, nullptr, 0 },
        { 11, PropKind::Boolean, ParamSlot::I1, 301, 'h', 0.0,   1.0,   1.0, true, nullptr, 0 },
        { 12, PropKind::Integer, ParamSlot::I2, 302, 's', 1.0,  10.0,   1.0, true, nullptr, 0 },
        { 13, PropKind::Integer, ParamSlot::I3, 303, 'r', 1.0,   5.0,   3.0, true, nullptr, 0 },
        { 14, PropKind::Integer, ParamSlot::I4, 304, 'a', 0.0, 180.0, 150.0, true, nullptr, 0 },
        { 15, PropKind::Boolean, ParamSlot::I5, 305, 'g', 0.0,   1.0,   0.0, true, nullptr, 0 },
    };
    static const ExtPluginSpec kSpec = {
        "E7B101AF-5C4F-4E2A-9B0F-8D6C3F10A00F",
        "SmoothFilter_PencilDrawing",
        ExtKind::PencilDrawing,
        101, 102, 'e', 'p',
        true, false, false, 0,
        kProps, 6
    };
    return kSpec;
}
}
