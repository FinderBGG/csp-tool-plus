#include "pch.h"
#include "ExtParams.h"

namespace SmoothExt {
const ExtPluginSpec& GetExtPluginSpec() noexcept {
    static const EnumChoiceSpec kModes[] = {
        { 0, 201, 'l' },
        { 1, 202, 'n' },
        { 2, 203, 'o' },
    };
    static const PropItemSpec kProps[] = {
        {  1, PropKind::Enum,           ParamSlot::I0,   103, 'm', 0.0,   0.0,  0.0, true, kModes,  3 },
        {  2, PropKind::Integer,        ParamSlot::I1,   104, 'c', 1.0, 100.0, 15.0, true, nullptr, 0 },
        {  3, PropKind::Integer,        ParamSlot::I2,   105, 'm', 1.0, 100.0, 40.0, true, nullptr, 0 },
        {  4, PropKind::Integer,        ParamSlot::I3,   106, 't', 1.0, 100.0, 30.0, true, nullptr, 0 },
        {  5, PropKind::Integer,        ParamSlot::I4,   107, 'o', 0.0, 100.0, 70.0, true, nullptr, 0 },
        {  6, PropKind::Integer,        ParamSlot::I5,   108, 'a', 1.0, 100.0, 50.0, true, nullptr, 0 },
        {  7, PropKind::Integer,        ParamSlot::I6,   109, 'e', 1.0, 100.0, 40.0, true, nullptr, 0 },
        {  8, PropKind::Integer,        ParamSlot::I7,   110, 'f', 1.0, 100.0, 20.0, true, nullptr, 0 },
        {  9, PropKind::Integer,        ParamSlot::I8,   111, 'n', 2.0,  64.0, 10.0, true, nullptr, 0 },
        { 10, PropKind::VoidPushButton, ParamSlot::None, 112, 'r', 0.0,   0.0,  0.0, true, nullptr, 0 },
    };
    static const ExtPluginSpec kSpec = {
        "E7B101B0-5C4F-4E2A-9B10-8D6C3F10A010",
        "SmoothFilter_Artistic",
        ExtKind::Artistic,
        101, 102, 'e', 'i',
        true, false, false, 10,
        kProps, 10
    };
    return kSpec;
}
}
