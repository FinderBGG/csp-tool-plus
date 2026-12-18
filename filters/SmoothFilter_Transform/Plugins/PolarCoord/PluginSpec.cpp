#include "pch.h"
#include "TransformPluginEntry.h"

namespace SmoothTransform {

static const EnumChoiceSpec kMethodChoices[] = {
    { 0, 110, 'r' },
    { 1, 111, 'p' },
    { 2, 112, 's' },
};

static const PropItemSpec kProps[] = {
    { 1, PropKind::Enum, ParamSlot::I0, 103, 'm', 0.0, 0.0, 2.0, kMethodChoices, 3 },
};

static const TransformPluginSpec kSpec = {
    "EAF5C186-7DA4-40BC-CF64-914F7EB05105",
    "SmoothFilter_PolarCoord",
    TransformKind::PolarCoord,
    101, 102, 't', 'o',
    kProps, static_cast<int32_t>(sizeof(kProps) / sizeof(kProps[0])),
    0, 0, 0,
    0, 0
};

const TransformPluginSpec& GetTransformPluginSpec() noexcept { return kSpec; }

} // namespace SmoothTransform
