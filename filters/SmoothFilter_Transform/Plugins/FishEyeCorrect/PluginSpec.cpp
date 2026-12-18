#include "pch.h"
#include "TransformPluginEntry.h"

namespace SmoothTransform {

static const PropItemSpec kProps[] = {
    { 1, PropKind::Decimal, ParamSlot::P0,     110, 'd',   0.5,  -1.0,   1.0, nullptr, 0 },
    { 2, PropKind::Point,   ParamSlot::Center, 111, 'c',   0.0,   0.0,   0.0, nullptr, 0 },
    { 3, PropKind::Integer, ParamSlot::I0,     112, 's', 200.0,  10.0, 500.0, nullptr, 0 },
};

static const TransformPluginSpec kSpec = {
    "A3E18F42-9B64-4C1D-8E72-5F0B3A9C1D01",
    "SmoothFilter_FishEyeCorrect",
    TransformKind::FishEyeCorrect,
    101, 102, 't', 'g',
    kProps, static_cast<int32_t>(sizeof(kProps) / sizeof(kProps[0])),
    0, 0, 0,
    0, 0
};

const TransformPluginSpec& GetTransformPluginSpec() noexcept { return kSpec; }

} // namespace SmoothTransform
