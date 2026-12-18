#include "pch.h"
#include "TransformPluginEntry.h"

namespace SmoothTransform {

static const EnumChoiceSpec kAreaChoices[] = {
    { 0, 120, 'e' },
    { 1, 121, 's' },
};

static const PropItemSpec kProps[] = {
    { 1, PropKind::Decimal, ParamSlot::P0,     110, 't', 90.0, -900.0, 900.0, nullptr, 0 },
    { 2, PropKind::Decimal, ParamSlot::P1,     111, 'n',  2.0,    0.1,   4.0, nullptr, 0 },
    { 6, PropKind::Enum,    ParamSlot::I0,     115, 'a',  0.0,    0.0,   1.0, kAreaChoices, 2 },
    { 3, PropKind::Decimal, ParamSlot::P2,     112, 'r', 50.0,    0.0, 100.0, nullptr, 0 },
    { 4, PropKind::Decimal, ParamSlot::P3,     113, 'h',  0.0,   -0.9,   0.9, nullptr, 0 },
    { 5, PropKind::Point,   ParamSlot::Center, 114, 'c',  0.0,    0.0,   0.0, nullptr, 0 },
};

static const TransformPluginSpec kSpec = {
    "1D28F4B9-A0D7-43EF-F297-C472A1E38408",
    "SmoothFilter_Twirl",
    TransformKind::Twirl,
    101, 102, 't', 'w',
    kProps, static_cast<int32_t>(sizeof(kProps) / sizeof(kProps[0])),
    6, 3, 4,
    0, 0
};

const TransformPluginSpec& GetTransformPluginSpec() noexcept { return kSpec; }

} // namespace SmoothTransform
