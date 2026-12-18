#pragma once
#include "TriglavAbi.h"
#include "TransformParams.h"
#include <cstdint>

namespace SmoothTransform {

enum class PropKind : int32_t {
    Decimal    = 0,
    Integer    = 1,
    Enum       = 2,
    Point      = 3,
    PushButton = 4, // Waveform Regenerate button (Decimal, ValueKind=Pixel, InputKind=PushButton)
    HideInt    = 5, // Waveform hidden PRNG seed (Integer, InputKind=Hide)
};

enum class ParamSlot : int32_t {
    None = 0,
    P0, P1, P2, P3, P4, P5, P6,
    I0, I1, I2, I3,
    Center,
};

struct EnumChoiceSpec {
    int32_t value;
    int32_t stringId;
    char accessKey;
};

struct PropItemSpec {
    int32_t key;
    PropKind kind;
    ParamSlot slot;
    int32_t captionStringId;
    char accessKey;
    double defVal;
    double minVal;
    double maxVal;
    const EnumChoiceSpec* enumChoices;
    int32_t enumChoiceCount;
};

struct TransformPluginSpec {
    const char* uuid;
    const char* notifyName;      // e.g. "SmoothFilter_Pinch"
    TransformKind transformKind;
    int32_t categoryStringId;    // 101 ("流畅变换")
    int32_t filterNameStringId;  // 102
    char categoryAccessKey;
    char filterAccessKey;
    const PropItemSpec* props;
    int32_t propCount;
    // Optional optimization: when areaKey != 0 and area == 0, changes to radiusKey/shapeKey are no-ops.
    int32_t areaKey;
    int32_t radiusKey;
    int32_t shapeKey;
    // Optional Waveform Regenerate button -> hidden seed key
    int32_t regenButtonKey;
    int32_t regenSeedKey;
};

// Implemented by each per-filter PluginSpec.cpp
const TransformPluginSpec& GetTransformPluginSpec() noexcept;

} // namespace SmoothTransform
