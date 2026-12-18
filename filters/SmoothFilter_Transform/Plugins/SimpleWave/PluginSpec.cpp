#include "pch.h"
#include "TransformPluginEntry.h"

namespace SmoothTransform {

static const PropItemSpec kProps[] = {
    { 1, PropKind::Decimal, ParamSlot::P0, 110, 'a',  0.0, 0.0, 180.0, nullptr, 0 },
    { 2, PropKind::Decimal, ParamSlot::P1, 111, 'h', 10.0, 0.0, 200.0, nullptr, 0 },
    { 3, PropKind::Decimal, ParamSlot::P2, 112, 'n',  5.0, 1.0,  20.0, nullptr, 0 },
};

static const TransformPluginSpec kSpec = {
    "FB06D297-8EB5-41CD-D075-A2508FC16206",
    "SmoothFilter_SimpleWave",
    TransformKind::SimpleWave,
    101, 102, 't', 'z',
    kProps, static_cast<int32_t>(sizeof(kProps) / sizeof(kProps[0])),
    0, 0, 0,
    0, 0
};

const TransformPluginSpec& GetTransformPluginSpec() noexcept { return kSpec; }

} // namespace SmoothTransform
