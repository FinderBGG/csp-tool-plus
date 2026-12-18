#include "pch.h"
#include "TransformPluginEntry.h"

namespace SmoothTransform {

static const PropItemSpec kProps[] = {
    { 1, PropKind::Decimal, ParamSlot::P0,     110, 'd',  50.0,   0.0, 100.0, nullptr, 0 },
    { 4, PropKind::Integer, ParamSlot::I1,     112, 'a',   0.0, -90.0,  90.0, nullptr, 0 },
    { 3, PropKind::Point,   ParamSlot::Center, 111, 'c',   0.0,   0.0,   0.0, nullptr, 0 },
    { 5, PropKind::Integer, ParamSlot::I0,     113, 's', 150.0,  10.0, 500.0, nullptr, 0 },
};

static const TransformPluginSpec kSpec = {
    "B7C29E53-4A71-4D8F-9C31-6E1C4B8D2E02",
    "SmoothFilter_Panorama",
    TransformKind::Panorama,
    101, 102, 't', 'p',
    kProps, static_cast<int32_t>(sizeof(kProps) / sizeof(kProps[0])),
    0, 0, 0,
    0, 0
};

const TransformPluginSpec& GetTransformPluginSpec() noexcept { return kSpec; }

} // namespace SmoothTransform
