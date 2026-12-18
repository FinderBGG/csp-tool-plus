#include "pch.h"
#include "TransformPluginEntry.h"

namespace SmoothTransform {

static const EnumChoiceSpec kAreaChoices[] = {
    { 0, 120, 'e' },
    { 1, 121, 's' },
};

static const PropItemSpec kProps[] = {
    { 1, PropKind::Decimal, ParamSlot::P0,     110, 'o',  5.0,  0.0, 180.0, nullptr, 0 },
    { 2, PropKind::Decimal, ParamSlot::P1,     111, 'n',  5.0,  0.1,  30.0, nullptr, 0 },
    { 4, PropKind::Enum,    ParamSlot::I0,     113, 'a',  0.0,  0.0,   1.0, kAreaChoices, 2 },
    { 5, PropKind::Decimal, ParamSlot::P2,     114, 'r', 50.0,  0.1, 100.0, nullptr, 0 },
    { 6, PropKind::Decimal, ParamSlot::P3,     115, 'h',  0.0, -0.9,   0.9, nullptr, 0 },
    { 3, PropKind::Point,   ParamSlot::Center, 112, 'c',  0.0,  0.0,   0.0, nullptr, 0 },
};

static const TransformPluginSpec kSpec = {
    "3F4A16DB-C2F9-4501-94B9-E694C305A60A",
    "SmoothFilter_Ripple",
    TransformKind::Ripple,
    101, 102, 't', 'r',
    kProps, static_cast<int32_t>(sizeof(kProps) / sizeof(kProps[0])),
    4, 5, 6,
    0, 0
};

const TransformPluginSpec& GetTransformPluginSpec() noexcept { return kSpec; }

} // namespace SmoothTransform
