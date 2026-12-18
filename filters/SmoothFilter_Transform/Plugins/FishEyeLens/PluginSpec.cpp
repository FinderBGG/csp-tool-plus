#include "pch.h"
#include "TransformPluginEntry.h"

namespace SmoothTransform {

static const EnumChoiceSpec kAreaChoices[] = {
    { 0, 120, 'e' },
    { 1, 121, 's' },
};

static const PropItemSpec kProps[] = {
    { 1, PropKind::Decimal, ParamSlot::P0,     110, 'd',  50.0,   0.0, 100.0, nullptr, 0 },
    { 5, PropKind::Enum,    ParamSlot::I0,     114, 'a',   0.0,   0.0,   1.0, kAreaChoices, 2 },
    { 2, PropKind::Decimal, ParamSlot::P1,     111, 'r',  50.0,   0.0, 100.0, nullptr, 0 },
    { 3, PropKind::Decimal, ParamSlot::P2,     112, 'h',   0.0,  -0.9,   0.9, nullptr, 0 },
    { 4, PropKind::Point,   ParamSlot::Center, 113, 'c',   0.0,   0.0,   0.0, nullptr, 0 },
};

static const TransformPluginSpec kSpec = {
    "C8D3AF64-5B82-4E9A-AD42-7F2D5C9E3F03",
    "SmoothFilter_FishEyeLens",
    TransformKind::FishEyeLens,
    101, 102, 't', 'f',
    kProps, static_cast<int32_t>(sizeof(kProps) / sizeof(kProps[0])),
    5, 2, 3,
    0, 0
};

const TransformPluginSpec& GetTransformPluginSpec() noexcept { return kSpec; }

} // namespace SmoothTransform
