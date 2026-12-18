#pragma once
#include <cstdint>
#include <cmath>
#include <cstring>

namespace SmoothExt {

enum class ExtKind : int32_t {
    // Batch 1 (12 filters)
    Blur = 0,
    BlurStrong = 1,
    Smoothing = 2,
    Sharpen = 3,
    SharpenStrong = 4,
    UnsharpMask = 5,
    PerlinNoise = 6,
    Mosaic = 7,
    Noise = 8,
    ChromaticAberration = 9,
    RetroFilm = 10,
    NormalMap = 11,
    // Batch 2 (4 filters)
    AdjustLineWidth = 12,
    RemoveDust = 13,
    PencilDrawing = 14,
    Artistic = 15,
    // Clean-room integrated Blur plugins (2 filters)
    GaussianBlur = 16,
    MotionBlur = 17,
};

enum class PropKind : int32_t {
    Decimal,
    DecimalPixel,
    Integer,
    Boolean,
    Enum,
    Point,
    VoidPushButton,
};

enum class ParamSlot : int32_t {
    None = 0,
    P0, P1, P2, P3, P4, P5,
    I0, I1, I2, I3, I4, I5, I6, I7, I8,
    CenterPoint,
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
    double minVal;
    double maxVal;
    double defVal;
    bool storeValue;
    const EnumChoiceSpec* enumChoices;
    int32_t enumChoiceCount;
};

struct ExtPluginSpec {
    const char* uuid;
    const char* notifyName;
    ExtKind extKind;
    int32_t categoryStringId;
    int32_t filterNameStringId;
    char categoryAccessKey;
    char filterAccessKey;
    bool canPreview;
    bool useBlank;
    bool isRetroFilm;
    int32_t resetButtonKey;
    const PropItemSpec* props;
    int32_t propCount;
};

struct ExtParams {
    ExtKind kind = ExtKind::Blur;
    double p[6] = {};
    int32_t i[9] = {};
    int32_t centerX = 0;
    int32_t centerY = 0;
    uint32_t drawColorRGBA = 0xFF000000u; // R|(G<<8)|(B<<16)|(A<<24)
    uint32_t noiseSeed = 1u;
    bool hasSelection = false;
    bool alphaLocked = false;

    bool operator==(const ExtParams& o) const noexcept {
        if (kind != o.kind || centerX != o.centerX || centerY != o.centerY ||
            drawColorRGBA != o.drawColorRGBA || noiseSeed != o.noiseSeed ||
            hasSelection != o.hasSelection || alphaLocked != o.alphaLocked) {
            return false;
        }
        for (int k = 0; k < 6; ++k) if (p[k] != o.p[k]) return false;
        for (int k = 0; k < 9; ++k) if (i[k] != o.i[k]) return false;
        return true;
    }
    bool operator!=(const ExtParams& o) const noexcept { return !(*this == o); }
};

// Constant buffer layout shared by all Ext compute shaders (16-byte aligned, 160 bytes)
struct alignas(16) ExtUniform {
    int32_t  mode;         // filter sub-mode / pass selector
    int32_t  passIdx;      // multi-pass index / step size
    int32_t  inOriginX;    // input texture canvas-space X origin
    int32_t  inOriginY;    // input texture canvas-space Y origin

    int32_t  inW;          // input texture width
    int32_t  inH;          // input texture height
    int32_t  selL;         // selection rect left
    int32_t  selT;         // selection rect top

    int32_t  selR;         // selection rect right
    int32_t  selB;         // selection rect bottom
    int32_t  outW;         // output (dispatch) width
    int32_t  outH;         // output (dispatch) height

    int32_t  canvasW;
    int32_t  canvasH;
    int32_t  hasSelection; // 0/1
    int32_t  alphaLocked;  // 0/1

    float    f0;
    float    f1;
    float    f2;
    float    f3;

    float    f4;
    float    f5;
    float    f6;
    float    f7;

    float    f8;
    float    f9;
    float    f10;
    float    f11;

    int32_t  i0;
    int32_t  i1;
    int32_t  i2;
    int32_t  i3;

    int32_t  i4;
    int32_t  i5;
    int32_t  i6;
    int32_t  i7;

    uint32_t u0;
    uint32_t u1;
    uint32_t u2;
    uint32_t u3;
};
static_assert(sizeof(ExtUniform) == 160, "ExtUniform must be 160 bytes (10 float4s)");

const ExtPluginSpec& GetExtPluginSpec() noexcept;

} // namespace SmoothExt
