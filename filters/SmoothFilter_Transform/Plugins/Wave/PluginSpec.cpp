#include "pch.h"
#include "TransformPluginEntry.h"

namespace SmoothTransform {

static const EnumChoiceSpec kShapeChoices[] = {
    { 0, 120, 'n' },
    { 1, 121, 't' },
    { 2, 122, 'r' },
};

static const EnumChoiceSpec kUndefChoices[] = {
    { 0, 123, 'w' },
    { 1, 124, 'e' },
};

static const PropItemSpec kProps[] = {
    {  1, PropKind::Enum,       ParamSlot::I0,   110, 's',   0.0, 0.0,     2.0, kShapeChoices, 3 },
    {  2, PropKind::Integer,    ParamSlot::I1,   111, 'n',   1.0, 1.0,    20.0, nullptr, 0 },
    {  3, PropKind::Decimal,    ParamSlot::P0,   112, 'l',  10.0, 0.1,   100.0, nullptr, 0 },
    {  4, PropKind::Decimal,    ParamSlot::P1,   113, 'x',  40.0, 0.1,   100.0, nullptr, 0 },
    {  5, PropKind::Decimal,    ParamSlot::P2,   114, 'a',  10.0, 0.1,   100.0, nullptr, 0 },
    {  6, PropKind::Decimal,    ParamSlot::P3,   115, 'm',  40.0, 0.1,   100.0, nullptr, 0 },
    {  7, PropKind::Decimal,    ParamSlot::P4,   116, 'h', 100.0, 0.0,   100.0, nullptr, 0 },
    {  8, PropKind::Decimal,    ParamSlot::P5,   117, 'v', 100.0, 0.0,   100.0, nullptr, 0 },
    {  9, PropKind::Enum,       ParamSlot::I2,   118, 'u',   0.0, 0.0,     1.0, kUndefChoices, 2 },
    { 10, PropKind::PushButton, ParamSlot::None, 119, 'g',   0.0, 0.0,     0.0, nullptr, 0 },
    { 11, PropKind::HideInt,    ParamSlot::I3,   119, '0',   0.0, 0.0, 32767.0, nullptr, 0 },
};

static const TransformPluginSpec kSpec = {
    "2E3905CA-B1E8-44F0-83A8-D583B2F49509",
    "SmoothFilter_Wave",
    TransformKind::Wave,
    101, 102, 't', 'v',
    kProps, static_cast<int32_t>(sizeof(kProps) / sizeof(kProps[0])),
    0, 0, 0,
    10, 11
};

const TransformPluginSpec& GetTransformPluginSpec() noexcept { return kSpec; }

} // namespace SmoothTransform
