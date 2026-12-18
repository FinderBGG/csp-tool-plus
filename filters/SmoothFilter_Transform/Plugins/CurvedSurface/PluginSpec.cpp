#include "pch.h"
#include "TransformPluginEntry.h"

namespace SmoothTransform {

static const EnumChoiceSpec kMethodChoices[] = {
    { 0, 120, 'p' },
    { 1, 121, 'y' },
};

static const EnumChoiceSpec kAreaChoices[] = {
    { 0, 122, 'e' },
    { 1, 123, 's' },
};

static const PropItemSpec kProps[] = {
    { 1, PropKind::Decimal, ParamSlot::P0,     110, 's', 50.0, -100.0, 100.0, nullptr, 0 },
    { 2, PropKind::Enum,    ParamSlot::I0,     111, 'm',  0.0,    0.0,   1.0, kMethodChoices, 2 },
    { 3, PropKind::Decimal, ParamSlot::P1,     112, 'a',  0.0, -180.0, 180.0, nullptr, 0 },
    { 5, PropKind::Enum,    ParamSlot::I1,     114, 'e',  0.0,    0.0,   1.0, kAreaChoices, 2 },
    { 6, PropKind::Decimal, ParamSlot::P2,     115, 'r', 50.0,    0.1, 100.0, nullptr, 0 },
    { 7, PropKind::Decimal, ParamSlot::P3,     116, 'h',  0.0,   -0.9,   0.9, nullptr, 0 },
    { 4, PropKind::Point,   ParamSlot::Center, 113, 'c',  0.0,    0.0,   0.0, nullptr, 0 },
};

static const TransformPluginSpec kSpec = {
    "0C17E3A8-9FC6-42DE-E186-B36190D27307",
    "SmoothFilter_CurvedSurface",
    TransformKind::CurvedSurface,
    101, 102, 't', 'c',
    kProps, static_cast<int32_t>(sizeof(kProps) / sizeof(kProps[0])),
    5, 6, 7,
    0, 0
};

const TransformPluginSpec& GetTransformPluginSpec() noexcept { return kSpec; }

} // namespace SmoothTransform
