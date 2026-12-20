#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "VramPerceptualLut.h"

namespace BrushLabVram {

struct MaskDispatchParams {
    uint32_t enabled = 0;
    uint32_t strideWords = 0;
    int32_t  baseX = 0;
    int32_t  baseY = 0;
    uint32_t widthPx = 0;
    uint32_t heightPx = 0;
};

struct alignas(16) ClearTileCB {
    uint32_t slotBasePixel = 0;
    uint32_t pixelCount = 0;
    uint32_t pad0 = 0;
    uint32_t pad1 = 0;
};
static_assert(sizeof(ClearTileCB) == 16);

struct alignas(16) RowDispatchCB {
    uint32_t rowOffset = 0;
    uint32_t rowCount = 0;
    uint32_t maskEnabled = 0;
    uint32_t maskStrideWords = 0;

    int32_t  maskBaseX = 0;
    int32_t  maskBaseY = 0;
    uint32_t maskWidthPx = 0;
    uint32_t maskHeightPx = 0;

    uint32_t colorMixFlags = 0;
    uint32_t colorMixFgColorBgr = 0;
    uint32_t colorMixSelfMixGainQ15 = 32768u;
    uint32_t colorMixPad = 0;
};
static_assert(sizeof(RowDispatchCB) == 48);

struct alignas(16) MipBuildCB {
    uint32_t srcW = 0;
    uint32_t srcH = 0;
    uint32_t dstW = 0;
    uint32_t dstH = 0;

    uint32_t tipMode = 0;
    uint32_t wrapMode = 0;
    uint32_t pad1 = 0;
    uint32_t pad2 = 0;
};
static_assert(sizeof(MipBuildCB) == 32);

struct TileGridCell {
    int32_t  slot = -1;
    int32_t  subL = 0;
    int32_t  subT = 0;
    int32_t  useCellOrigin = 0;
    int32_t  origin0X = 0;
    int32_t  origin0Y = 0;
    int32_t  origin2X = 0;
    int32_t  origin2Y = 0;
    int32_t  subR = 0;
    int32_t  subB = 0;
    uint32_t cellW = 0;
    uint32_t cellH = 0;
};
static_assert(sizeof(TileGridCell) == 48);

struct alignas(16) Dab2DDesc {
    int32_t  clipX = 0;
    int32_t  clipY = 0;
    uint32_t width = 0;
    uint32_t height = 0;

    uint32_t tipW = 0;
    uint32_t tipH = 0;
    uint32_t clampX = 0;
    uint32_t clampY = 0;

    int32_t  origin0X = 0;
    int32_t  origin0Y = 0;
    int32_t  origin2X = 0;
    int32_t  origin2Y = 0;

    int32_t  stepX0 = 0;
    int32_t  stepY0 = 0;
    int32_t  stepX2 = 0;
    int32_t  stepY2 = 0;

    int32_t  rowStepX0 = 0;
    int32_t  rowStepY0 = 0;
    int32_t  rowStepX2 = 0;
    int32_t  rowStepY2 = 0;

    uint32_t rowStepFracX0 = 0;
    uint32_t rowStepFracY0 = 0;
    uint32_t rowStepFracX2 = 0;
    uint32_t rowStepFracY2 = 0;

    uint32_t inkDensity = 0;
    uint32_t targetAlpha = 0;
    uint32_t maxMode = 0;
    uint32_t textured = 0;

    uint32_t color0 = 0;
    uint32_t color1 = 0;
    uint32_t paperStrength = 0;
    uint32_t paperInvert = 0;

    int32_t  paperW = 0;
    int32_t  paperH = 0;
    int32_t  paperOffX = 0;
    int32_t  paperOffY = 0;

    uint32_t affineDuLo = 0;
    uint32_t affineDuHi = 0;
    uint32_t affineDvLo = 0;
    uint32_t affineDvHi = 0;

    int32_t  gridOriginX = 0;
    int32_t  gridOriginY = 0;
    uint32_t tileW = 0;
    uint32_t tileH = 0;

    uint32_t gridCols = 0;
    uint32_t gridRows = 0;
    uint32_t slotStridePixels = 0;
    uint32_t tileMapOffset = 0;

    uint32_t tipMode = 0;
    uint32_t nonHq = 0;
    uint32_t maskEnabled = 0;
    uint32_t maskStrideWords = 0;

    int32_t  maskBaseX = 0;
    int32_t  maskBaseY = 0;
    uint32_t maskWidthPx = 0;
    uint32_t maskHeightPx = 0;

    uint32_t colorMixFlags = 0;
    uint32_t colorMixFgColorBgr = 0;
    uint32_t colorMixSelfMixGainQ15 = 32768u;
    uint32_t colorMixPad = 0;

    uint32_t paperFlags = 4u;
    int32_t  paperParam50 = 0;
    int32_t  paperEmphMid = 0;
    int32_t  paperBcLo = 0;

    int32_t  paperBcHi = 0;
    int32_t  paperBcOutLo = 0;
    int32_t  paperBcOutHi = 0;
    int32_t  paperBcSlope = 0;
};
static_assert(sizeof(Dab2DDesc) == 272);
static_assert(sizeof(Dab2DDesc) % 16 == 0);

struct alignas(16) MultiDabCB {
    uint32_t tileCount = 0;
    uint32_t slotStridePixels = 0;
    uint32_t tileOffset = 0;
    uint32_t pairOffset = 0;

    uint32_t dabOffset = 0;
    uint32_t maxTileW = 0;
    uint32_t maxTileH = 0;
    uint32_t pad0 = 0;
};
static_assert(sizeof(MultiDabCB) == 32);

struct MultiDabTileHeader {
    int32_t  slot = -1;
    int32_t  tileL = 0;
    int32_t  tileT = 0;
    uint32_t packedDim = 0;
    uint32_t pairStart = 0;
    uint32_t pairCount = 0;
    uint32_t dirtyMinXY = 0;
    uint32_t dirtyMaxXY = 0;
};
static_assert(sizeof(MultiDabTileHeader) == 32);

struct MultiDabTilePair {
    uint32_t dabIdx = 0;
    int32_t  subL = 0;
    int32_t  subT = 0;
    int32_t  subR = 0;
    int32_t  subB = 0;
    int32_t  origin0X = 0;
    int32_t  origin0Y = 0;
    int32_t  origin2X = 0;
    int32_t  origin2Y = 0;
};
static_assert(sizeof(MultiDabTilePair) == 36);

struct BatchDabItem {
    uint32_t tipW = 0, tipH = 0, clampX = 0, clampY = 0;
    int32_t  stepX0 = 0, stepY0 = 0, stepX2 = 0, stepY2 = 0;
    int32_t  rowStepX0 = 0, rowStepY0 = 0, rowStepX2 = 0, rowStepY2 = 0;
    uint32_t rowStepFracX0 = 0, rowStepFracY0 = 0, rowStepFracX2 = 0, rowStepFracY2 = 0;
    uint32_t inkDensity = 0, targetAlpha = 0, maxMode = 0, textured = 0;
    uint32_t color0 = 0, color1 = 0, paperStrength = 0, paperInvert = 0;
    int32_t  paperW = 0, paperH = 0, paperOffX = 0, paperOffY = 0;
    uint32_t affineDuLo = 0, affineDuHi = 0, affineDvLo = 0, affineDvHi = 0;
    uint32_t tipMode = 0, nonHq = 0, maskEnabled = 0, maskStrideWords = 0;
    int32_t  maskBaseX = 0, maskBaseY = 0;
    uint32_t maskWidthPx = 0, maskHeightPx = 0;
    uint32_t colorMixFlags = 0, colorMixFgColorBgr = 0, colorMixSelfMixGainQ15 = 32768u, colorMixPad = 0;
    uint32_t paperFlags = 4u;
    int32_t  paperParam50 = 0, paperEmphMid = 0, paperBcLo = 0;
    int32_t  paperBcHi = 0, paperBcOutLo = 0, paperBcOutHi = 0, paperBcSlope = 0;
};
static_assert(sizeof(BatchDabItem) == 208);

struct alignas(16) ColorMixTipUpdateCB {
    int32_t  clipX = 0;
    int32_t  clipY = 0;
    uint32_t width = 0;
    uint32_t height = 0;

    uint32_t cellCount = 0;
    uint32_t slotStridePixels = 0;
    uint32_t underlayStridePixels = 0;
    uint32_t mode = 0;

    uint32_t fgColorBgr = 0;
    uint32_t resetState = 0;
    uint32_t hasBaseLayer = 0;
    uint32_t strokeOpacity15 = 32768u;

    float    blending = 0.45f;
    float    dilution = 0.0f;
    float    persistence = 0.55f;
    float    steps = 1.0f;

    uint32_t epochTag = 0;
    uint32_t tipFlags = 0;
    float    pressure = 1.0f;
    float    minPressure = 0.0f;

    float    maxAlpha = 1.0f;
    uint32_t tipW = 0;
    uint32_t tipH = 0;
    uint32_t tipClampBits = 0;

    int32_t  tipRefX = 0;
    int32_t  tipRefY = 0;
    int32_t  tipOrigin0X = 0;
    int32_t  tipOrigin0Y = 0;

    int32_t  tipStepX0 = 0;
    int32_t  tipStepY0 = 0;
    int32_t  tipRowStepX0 = 0;
    int32_t  tipRowStepY0 = 0;
};
static_assert(sizeof(ColorMixTipUpdateCB) == 128);

struct ColorMixSampleCell {
    int32_t  strokeSlot = -1;
    int32_t  strokeL = 0;
    int32_t  strokeT = 0;
    uint32_t strokeW = 0;

    uint32_t strokeH = 0;
    int32_t  underlaySlot = -1;
    int32_t  underlayL = 0;
    int32_t  underlayT = 0;

    uint32_t underlayW = 0;
    uint32_t underlayH = 0;
    uint32_t pad0 = 0;
    uint32_t pad1 = 0;
};
static_assert(sizeof(ColorMixSampleCell) == 48);

struct SamplerAccumDelta {
    uint64_t sumA = 0;
    uint64_t sumR = 0;
    uint64_t sumG = 0;
    uint64_t sumB = 0;
    uint32_t count = 0;
};

struct alignas(16) DabWetM3Desc {
    int32_t  clipX = 0;
    int32_t  clipY = 0;
    uint32_t width = 0;
    uint32_t height = 0;

    uint32_t tipW = 0;
    uint32_t tipH = 0;
    uint32_t clampX = 0;
    uint32_t clampY = 0;

    int32_t  origin0X = 0;
    int32_t  origin0Y = 0;
    int32_t  origin2X = 0;
    int32_t  origin2Y = 0;

    int32_t  stepX0 = 0;
    int32_t  stepY0 = 0;
    int32_t  stepX2 = 0;
    int32_t  stepY2 = 0;

    int32_t  rowStepX0 = 0;
    int32_t  rowStepY0 = 0;
    int32_t  rowStepX2 = 0;
    int32_t  rowStepY2 = 0;

    uint32_t rowStepFracX0 = 0;
    uint32_t rowStepFracY0 = 0;
    uint32_t rowStepFracX2 = 0;
    uint32_t rowStepFracY2 = 0;

    uint32_t inkDensity = 0;
    uint32_t paintAlpha = 0;
    uint32_t textured = 0;
    uint32_t paperStrength = 0;

    uint32_t brushR = 0;
    uint32_t brushG = 0;
    uint32_t brushB = 0;
    uint32_t paperInvert = 0;

    int32_t  paperW = 0;
    int32_t  paperH = 0;
    int32_t  paperOffX = 0;
    int32_t  paperOffY = 0;

    uint32_t affineDuLo = 0;
    uint32_t affineDuHi = 0;
    uint32_t affineDvLo = 0;
    uint32_t affineDvHi = 0;

    int32_t  gridOriginX = 0;
    int32_t  gridOriginY = 0;
    uint32_t tileW = 0;
    uint32_t tileH = 0;

    uint32_t gridCols = 0;
    uint32_t gridRows = 0;
    uint32_t slotStridePixels = 0;
    uint32_t tileMapOffset = 0;

    uint32_t nonHq = 0;
    uint32_t maskEnabled = 0;
    uint32_t maskStrideWords = 0;
    uint32_t perceptualMode = 0;

    int32_t  maskBaseX = 0;
    int32_t  maskBaseY = 0;
    uint32_t maskWidthPx = 0;
    uint32_t maskHeightPx = 0;

    uint32_t perceptualBrightness = 0;
    uint32_t samplerEnabled = 0;
    uint32_t samplerPerceptual = 0;
    uint32_t samplerBrightness = 0;

    uint32_t hasStrokeMask = 0;
    uint32_t strokeMaskAccum = 0;
    uint32_t brushPercep0 = 0;
    uint32_t brushPercep1 = 0;

    uint32_t brushPercep2 = 0;
    uint32_t pickupOnly = 0;
    uint32_t naturalMediaMode = 0;
    uint32_t colorMixPaintMode = 0;

    uint32_t colorMixFgColorBgr = 0;
    uint32_t colorMixCarryRG = 0;
    uint32_t colorMixCarryBW = 0;
    uint32_t colorMixExtraFlags = 0;

    uint32_t paperFlags = 4u;
    int32_t  paperParam50 = 0;
    int32_t  paperEmphMid = 0;
    int32_t  paperBcLo = 0;

    int32_t  paperBcHi = 0;
    int32_t  paperBcOutLo = 0;
    int32_t  paperBcOutHi = 0;
    int32_t  paperBcSlope = 0;
};
static_assert(sizeof(DabWetM3Desc) == 320);
static_assert(sizeof(DabWetM3Desc) % 16 == 0);

struct WetM2TileGridCell {
    int32_t  slot = -1;
    int32_t  subL = 0;
    int32_t  subT = 0;
    int32_t  useCellOrigin = 0;
    int32_t  origin0X = 0;
    int32_t  origin0Y = 0;
    int32_t  origin2X = 0;
    int32_t  origin2Y = 0;
    int32_t  underlaySlot = -1;
    int32_t  underlayL = 0;
    int32_t  underlayT = 0;
    uint32_t underlayW = 0; // low16 = underlayW, high16 = underlayH (P0-2 exact bounds)
    int32_t  subR = 0;
    int32_t  subB = 0;
    uint32_t cellW = 0;
    uint32_t cellH = 0;
};
static_assert(sizeof(WetM2TileGridCell) == 64);

struct alignas(16) DabWetM2Desc {
    int32_t  clipX = 0;
    int32_t  clipY = 0;
    uint32_t width = 0;
    uint32_t height = 0;

    uint32_t tipW = 0;
    uint32_t tipH = 0;
    uint32_t clampX = 0;
    uint32_t clampY = 0;

    int32_t  origin0X = 0;
    int32_t  origin0Y = 0;
    int32_t  origin2X = 0;
    int32_t  origin2Y = 0;

    int32_t  stepX0 = 0;
    int32_t  stepY0 = 0;
    int32_t  stepX2 = 0;
    int32_t  stepY2 = 0;

    int32_t  rowStepX0 = 0;
    int32_t  rowStepY0 = 0;
    int32_t  rowStepX2 = 0;
    int32_t  rowStepY2 = 0;

    uint32_t rowStepFracX0 = 0;
    uint32_t rowStepFracY0 = 0;
    uint32_t rowStepFracX2 = 0;
    uint32_t rowStepFracY2 = 0;

    uint32_t inkDensity = 0;
    uint32_t targetAlpha = 0;
    uint32_t maxMode = 0;
    uint32_t textured = 0;

    uint32_t paperStrength = 0;
    uint32_t paperInvert = 0;
    uint32_t tipMode = 0;
    uint32_t nonHq = 0;

    int32_t  paperW = 0;
    int32_t  paperH = 0;
    int32_t  paperOffX = 0;
    int32_t  paperOffY = 0;

    uint32_t affineDuLo = 0;
    uint32_t affineDuHi = 0;
    uint32_t affineDvLo = 0;
    uint32_t affineDvHi = 0;

    int32_t  gridOriginX = 0;
    int32_t  gridOriginY = 0;
    uint32_t tileW = 0;
    uint32_t tileH = 0;

    uint32_t gridCols = 0;
    uint32_t gridRows = 0;
    uint32_t slotStridePixels = 0;
    uint32_t underlayStridePixels = 0;

    uint32_t tileMapOffset = 0;
    uint32_t maskEnabled = 0;
    uint32_t maskStrideWords = 0;
    uint32_t colorPickupOnly = 0;

    int32_t  maskBaseX = 0;
    int32_t  maskBaseY = 0;
    uint32_t maskWidthPx = 0;
    uint32_t maskHeightPx = 0;

    uint32_t mainR8 = 0;
    uint32_t mainG8 = 0;
    uint32_t mainB8 = 0;
    uint32_t usePrecomputedPureColor = 0;

    uint32_t subR8 = 0;
    uint32_t subG8 = 0;
    uint32_t subB8 = 0;
    uint32_t tipPerceptual = 0;

    uint32_t prePureR16 = 0;
    uint32_t prePureG16 = 0;
    uint32_t prePureB16 = 0;
    uint32_t perceptualMode = 0;

    uint32_t paintAmt = 0;
    uint32_t sampA = 0;
    uint32_t sampW = 0;
    uint32_t perceptualBrightness = 0;

    uint32_t sampR16 = 0;
    uint32_t sampG16 = 0;
    uint32_t sampB16 = 0;
    uint32_t samplerEnabled = 0;

    uint32_t sampPercep0 = 0;
    uint32_t sampPercep1 = 0;
    uint32_t sampPercep2 = 0;
    uint32_t samplerPerceptual = 0;

    uint32_t mainPercep0 = 0;
    uint32_t mainPercep1 = 0;
    uint32_t mainPercep2 = 0;
    uint32_t samplerBrightness = 0;

    uint32_t subPercep0 = 0;
    uint32_t subPercep1 = 0;
    uint32_t subPercep2 = 0;
    uint32_t prePurePercep0 = 0;

    uint32_t prePurePercep1 = 0;
    uint32_t prePurePercep2 = 0;
    uint32_t naturalMediaMode = 0;
    uint32_t colorMixPaintMode = 0;

    uint32_t colorMixCarryRG = 0;
    uint32_t colorMixCarryBW = 0;
    uint32_t colorMixExtraFlags = 0;
    uint32_t colorMixPad = 0;

    uint32_t paperFlags = 4u;
    int32_t  paperParam50 = 0;
    int32_t  paperEmphMid = 0;
    int32_t  paperBcLo = 0;

    int32_t  paperBcHi = 0;
    int32_t  paperBcOutLo = 0;
    int32_t  paperBcOutHi = 0;
    int32_t  paperBcSlope = 0;

    uint32_t colorMixTailRG = 0;
    uint32_t colorMixTailBK = 0;
    float    colorMixGradOriginX = 0.0f;
    float    colorMixGradOriginY = 0.0f;

    float    colorMixGradDirX = 0.0f;
    float    colorMixGradDirY = 0.0f;
    uint32_t colorMixHybridLocalW15 = 0;
    uint32_t colorMixHybridFlags = 0;

    float    colorMixResHalfSpan = 0.0f;
    float    colorMixResKpRgb = 1.0f;
    float    colorMixResKpA = 1.0f;
    float    colorMixResDiffW = 0.0f;

    float    colorMixResKLoad = 1.0f;
    float    colorMixResKDilute = 1.0f;
    float    colorMixResBlending = 0.0f;
    float    colorMixResMaxAlpha = 1.0f;

    float    colorMixResHalfH = 0.0f;
    float    colorMixResBasisUx = 1.0f;
    float    colorMixResBasisUy = 0.0f;
    uint32_t colorMixResFlags = 0u;

    float    circleCx = 0.0f;
    float    circleCy = 0.0f;
    float    circleRx = 0.0f;
    float    circleRy = 0.0f;

    float    circleCosA = 1.0f;
    float    circleSinA = 0.0f;
    float    circleAaWidth = 0.0f;
    uint32_t circleFlags = 0u;
};
static_assert(sizeof(DabWetM2Desc) == 528);
static_assert(sizeof(DabWetM2Desc) % 16 == 0);

struct alignas(16) ColorMixReservoirUpdateCB {
    int32_t  clipX = 0;
    int32_t  clipY = 0;
    uint32_t width = 0;
    uint32_t height = 0;

    int32_t  gridOriginX = 0;
    int32_t  gridOriginY = 0;
    uint32_t tileW = 128;
    uint32_t tileH = 128;

    uint32_t gridCols = 1;
    uint32_t gridRows = 1;
    uint32_t slotStridePixels = 0;
    uint32_t underlayStridePixels = 0;

    uint32_t tileMapOffset = 0;
    uint32_t paintMode = 0;
    uint32_t stWeight15 = 0;  // low16=stWeight15 (0..32768), high16=virtualWakeWeight15 (0..32768, wholeFootprint)
    uint32_t flags = 0;       // bit0=firstDab, bit1=softOpaqueCap, bit2=preserveOpacity, bit3=transparentFg, bit4=partialTile, bit5=partialFirst, bit6=flipBasisV, bit7=strokeFirstDab, bit8=wholeFootprint

    float    dabCx = 0.0f;
    float    dabCy = 0.0f;
    float    halfSpan = 2.0f;
    float    diffW = 0.0f;

    float    fgR = 0.0f;
    float    fgG = 0.0f;
    float    fgB = 0.0f;
    float    maxAlpha = 1.0f;

    float    kLoadBase = 1.0f;
    float    kDilute = 1.0f;
    float    blending = 0.0f;
    float    kpRgb = 1.0f;

    float    kpA = 1.0f;
    float    halfH = 0.0f;
    float    basisUx = 1.0f;
    float    basisUy = 0.0f;
};
static_assert(sizeof(ColorMixReservoirUpdateCB) == 128);
static_assert(sizeof(ColorMixReservoirUpdateCB) % 16 == 0);

struct alignas(16) DabWetM1Desc {
    int32_t  clipX = 0;
    int32_t  clipY = 0;
    uint32_t width = 0;
    uint32_t height = 0;

    uint32_t tipW = 0;
    uint32_t tipH = 0;
    uint32_t clampX = 0;
    uint32_t clampY = 0;

    int32_t  origin0X = 0;
    int32_t  origin0Y = 0;
    int32_t  origin2X = 0;
    int32_t  origin2Y = 0;

    int32_t  stepX0 = 0;
    int32_t  stepY0 = 0;
    int32_t  stepX2 = 0;
    int32_t  stepY2 = 0;

    int32_t  rowStepX0 = 0;
    int32_t  rowStepY0 = 0;
    int32_t  rowStepX2 = 0;
    int32_t  rowStepY2 = 0;

    uint32_t rowStepFracX0 = 0;
    uint32_t rowStepFracY0 = 0;
    uint32_t rowStepFracX2 = 0;
    uint32_t rowStepFracY2 = 0;

    uint32_t inkDensity = 0;
    uint32_t paintAlpha = 0;
    uint32_t textured = 0;
    uint32_t paperStrength = 0;

    uint32_t brushR = 0;
    uint32_t brushG = 0;
    uint32_t brushB = 0;
    uint32_t paperInvert = 0;

    int32_t  paperW = 0;
    int32_t  paperH = 0;
    int32_t  paperOffX = 0;
    int32_t  paperOffY = 0;

    uint32_t affineDuLo = 0;
    uint32_t affineDuHi = 0;
    uint32_t affineDvLo = 0;
    uint32_t affineDvHi = 0;

    int32_t  gridOriginX = 0;
    int32_t  gridOriginY = 0;
    uint32_t tileW = 0;
    uint32_t tileH = 0;

    uint32_t gridCols = 0;
    uint32_t gridRows = 0;
    uint32_t slotStridePixels = 0;
    uint32_t tileMapOffset = 0;

    uint32_t nonHq = 0;
    uint32_t maskEnabled = 0;
    uint32_t maskStrideWords = 0;
    uint32_t perceptualMode = 0;

    int32_t  maskBaseX = 0;
    int32_t  maskBaseY = 0;
    uint32_t maskWidthPx = 0;
    uint32_t maskHeightPx = 0;

    uint32_t perceptualBrightness = 0;
    uint32_t hasStrokeMask = 0;
    uint32_t strokeMaskAccum = 0;
    uint32_t paintAmt = 0;

    uint32_t alphaAmt = 0;
    uint32_t brushPercep0 = 0;
    uint32_t brushPercep1 = 0;
    uint32_t brushPercep2 = 0;

    int32_t  blurOriginX = 0;
    int32_t  blurOriginY = 0;
    int32_t  blurDim = 0;
    int32_t  blurSubX = 0;

    int32_t  blurSubY = 0;
    uint32_t blurSubW = 0;
    uint32_t blurSubH = 0;
    uint32_t colorMixPaintMode = 0;

    uint32_t paperFlags = 4u;
    int32_t  paperParam50 = 0;
    int32_t  paperEmphMid = 0;
    int32_t  paperBcLo = 0;

    int32_t  paperBcHi = 0;
    int32_t  paperBcOutLo = 0;
    int32_t  paperBcOutHi = 0;
    int32_t  paperBcSlope = 0;

    uint32_t colorMixFgColorBgr = 0;
    uint32_t colorMixExtraFlags = 0;
    uint32_t colorMixPad0 = 0;
    uint32_t colorMixPad1 = 0;
};
static_assert(sizeof(DabWetM1Desc) == 336);
static_assert(sizeof(DabWetM1Desc) % 16 == 0);

struct alignas(16) StrokeCompositeCB {
    uint32_t tileCount = 0;
    uint32_t blendMode = 0;
    uint32_t opacity = 32768u;
    uint32_t alphaWriteEnabled = 1u;

    uint32_t constR = 0;
    uint32_t constG = 0;
    uint32_t constB = 0;
    uint32_t strokeSlotStridePixels = 0;

    uint32_t baseSlotStridePixels = 0;
    uint32_t maxSubW = 0;
    uint32_t maxSubH = 0;
    uint32_t flags = 0;
};
static_assert(sizeof(StrokeCompositeCB) == 48);

struct StrokeCompositeTileJob {
    int32_t  strokeSlot = -1;
    int32_t  baseSlot = -1;
    uint32_t strokeTileW = 0;
    uint32_t baseTileW = 0;

    uint32_t subX0 = 0;
    uint32_t subY0 = 0;
    uint32_t subW = 0;
    uint32_t subH = 0;

    uint32_t baseSubX0 = 0;
    uint32_t baseSubY0 = 0;
    uint32_t outOffsetPixels = 0;
    uint32_t maskOffsetBytes = 0;

    uint32_t hasMask = 0;
    uint32_t maskPitch = 0;
    uint32_t outStridePixels = 0;
    uint32_t canvasOriginXY = 0;

    int32_t  dualStrokeSlot = -1;
    uint32_t dualTileW = 0;
    uint32_t dualSubX0 = 0;
    uint32_t dualSubY0 = 0;
};
static_assert(sizeof(StrokeCompositeTileJob) == 80);

struct alignas(16) BlurGenCarryCB {
    int32_t  originX = 0, originY = 0, localX0 = 0, localY0 = 0;
    int32_t  localX1 = 0, localY1 = 0, prevX0 = 0, prevY0 = 0;
    int32_t  prevX1 = 0, prevY1 = 0, blurDim = 0, gridOriginX = 0;
    int32_t  gridOriginY = 0;
    uint32_t tileW = 0, tileH = 0, gridCols = 0;
    uint32_t gridRows = 0, slotStridePixels = 0, tileMapOffset = 0, stretch = 0;
    uint32_t wSrc = 0, overwriteFlag = 0, colorMode = 0, brightness = 0;
    uint32_t hasPrevRect = 0, pad0 = 0, pad1 = 0, pad2 = 0;
};
static_assert(sizeof(BlurGenCarryCB) == 112);

struct alignas(16) BlurGenSpatialCB {
    int32_t  originX = 0, originY = 0, localX0 = 0, localY0 = 0;
    int32_t  localX1 = 0, localY1 = 0, prevX0 = 0, prevY0 = 0;
    int32_t  prevX1 = 0, prevY1 = 0, blurDim = 0, gridOriginX = 0;
    int32_t  gridOriginY = 0;
    uint32_t tileW = 0, tileH = 0, gridCols = 0;
    uint32_t gridRows = 0, slotStridePixels = 0, tileMapOffset = 0, blurRadius = 0;
    uint32_t stretch = 0, wSrc = 0, overwriteFlag = 0, colorMode = 0;
    uint32_t brightness = 0, hasPrevRect = 0, blurMode = 0, passFlags = 0;
    uint32_t packedStride = 0, winMagic = 0, winShift = 0, cSize = 0;
    uint32_t cSizeMagic = 0, cSizeShift = 0, pad0 = 0, pad1 = 0;
};
static_assert(sizeof(BlurGenSpatialCB) == 144);

struct alignas(16) LiquifyWarpBilinearCB {
    uint32_t dstW = 0;
    uint32_t dstH = 0;
    uint32_t srcW = 0;
    uint32_t srcH = 0;
    int32_t  srcOriginX = 0;
    int32_t  srcOriginY = 0;
    int32_t  dstOriginX = 0;
    int32_t  dstOriginY = 0;
    uint32_t fillAlpha = 0;
    uint32_t numCh = 0;
    uint32_t pad0 = 0;
    uint32_t pad1 = 0;
};
static_assert(sizeof(LiquifyWarpBilinearCB) == 48);

inline bool IsSupportedGpuStrokeBlendMode(int32_t mode) noexcept {
    switch (mode) {
    case 0:  // Normal
    case 1:  // Darken
    case 2:  // Multiply
    case 7:  // Lighten
    case 8:  // Screen
    case 11: // Add
    case 14: // Overlay
    case 27: // Erase (0x1b)
        return true;
    default:
        return false;
    }
}

inline bool IsSupportedGpuStrokeBlendModeForNormTrans(int32_t mode, bool normTrans, bool alphaWriteEnabled) noexcept {
    if (IsSupportedGpuStrokeBlendMode(mode)) return true;
    if (!normTrans || !alphaWriteEnabled) return false;
    switch (mode) {
    case 4:  // Linear Burn
    case 5:  // Subtract
    case 16: // Hard Light
    case 17: // Vivid Light
    case 18: // Linear Light
    case 19: // Pin Light
    case 20: // Hard Mix
    case 21: // Difference
    case 22: // Exclusion
    case 26: // Luminosity
    case 36: // Divide
        return true;
    default:
        return false;
    }
}

namespace detail {

inline uint32_t PackBgra8(uint32_t r, uint32_t g, uint32_t b, uint32_t a) noexcept {
    return (b & 0xFFu) | ((g & 0xFFu) << 8) | ((r & 0xFFu) << 16) | ((a & 0xFFu) << 24);
}

inline uint32_t CombineDualBrushAlphaScalar(uint32_t a1, uint32_t a2, uint32_t op, uint32_t dualMode) noexcept {
    if (op == 0u) return 0u;
    const uint32_t halfOp = op >> 1;
    if (dualMode == 0u) {
        if (a2 == 0u) return a1;
        if (a1 == 0u) return a2;
        const uint32_t q = ((op - a2) * a1 + a2 * op + halfOp) / op;
        return (q < op) ? q : op;
    }
    if (dualMode == 1u) {
        const uint32_t q = (a1 * a2 + halfOp) / op;
        return (q < op) ? q : op;
    }
    if (dualMode == 2u) {
        return (a1 + a2 < op) ? (a1 + a2) : op;
    }
    if (dualMode == 3u) {
        return (a1 > a2) ? (a1 - a2) : 0u;
    }
    if (dualMode == 4u) {
        return (a1 < a2) ? a1 : a2;
    }
    if (dualMode == 5u) {
        return (a1 > a2) ? a1 : a2;
    }
    if (dualMode == 6u) {
        const int32_t r = int32_t(a1) - int32_t((a1 * a2 + halfOp) / op) + int32_t(a2);
        return static_cast<uint32_t>((std::max)(0, (std::min)(r, int32_t(op))));
    }
    if (dualMode == 7u) {
        int32_t r = 0;
        if (2u * a1 < op) {
            r = int32_t((halfOp + 2u * (a1 * a2)) / op);
        } else {
            const int32_t q = int32_t((halfOp + a1 * a2) / op);
            r = 2 * (int32_t(a2) - q + int32_t(a1)) - int32_t(op);
        }
        return static_cast<uint32_t>((std::max)(0, (std::min)(r, int32_t(op))));
    }
    if (dualMode == 8u) {
        if (a1 + a2 > op) return op;
        if (a2 >= op) return 0u;
        const uint32_t denom = op - a2;
        const uint32_t q = (a1 * op + (denom >> 1)) / denom;
        return (q < op) ? q : op;
    }
    if (dualMode == 9u) {
        if (a1 + a2 < op) return 0u;
        if (a2 == 0u || a1 >= op) return op;
        const uint32_t q = ((op - a1) * op + (a2 >> 1)) / a2;
        return (q >= op) ? 0u : (op - q);
    }
    if (dualMode == 10u) {
        const int32_t r = int32_t(a1) + int32_t(a2) - int32_t(op);
        return static_cast<uint32_t>((std::max)(0, (std::min)(r, int32_t(op))));
    }
    if (dualMode == 11u) {
        const int32_t r = int32_t(a1) * 2 + int32_t(a2) - int32_t(op);
        return static_cast<uint32_t>((std::max)(0, (std::min)(r, int32_t(op))));
    }
    if (dualMode == 12u) {
        const uint32_t c1 = (a1 < op) ? a1 : op;
        const uint32_t c2 = (a2 < op) ? a2 : op;
        if (2u * c1 < op) {
            return (halfOp + 2u * (op - c2) * c1) / op;
        }
        return op - (halfOp + 2u * (op - c1) * c2) / op;
    }
    return a1;
}

inline uint32_t MultiplyChannelSubOpScalar(uint32_t baseC, uint32_t srcC, uint32_t r9, uint32_t a, uint32_t outA) noexcept {
    const uint32_t c = 0x7f8000u - (255u - srcC) * a;
    const uint64_t p1 = uint64_t(srcC) * 0x7f8000ULL;
    const uint64_t p2 = uint64_t(c) * uint64_t(baseC);
    const uint64_t denom = uint64_t(outA) * 0x7f8000ULL;
    const uint64_t halfD = denom >> 1;
    const int64_t diff = int64_t(p1) - int64_t(p2);
    const int64_t num = diff * int64_t(r9) + int64_t(halfD);
    const int64_t signedQ = num / int64_t(denom);
    const int32_t outVal = int32_t(srcC) - int32_t(signedQ);
    return (outVal >= 255) ? 255u : ((outVal <= 0) ? 0u : static_cast<uint32_t>(outVal));
}

} // namespace detail

inline uint32_t ComputeStrokeToLayerPixelScalar(
    uint16_t strokeAlpha15, uint32_t baseBgra,
    uint32_t constR, uint32_t constG, uint32_t constB,
    uint32_t blendMode, uint32_t opacity, uint32_t alphaWriteEnabled,
    bool hasMask, uint8_t maskByte,
    bool dualActive = false, uint16_t dualAlpha15 = 0u, uint32_t dualMode = 0u) noexcept
{
    const uint32_t baseB = baseBgra & 0xFFu;
    const uint32_t baseG = (baseBgra >> 8) & 0xFFu;
    const uint32_t baseR = (baseBgra >> 16) & 0xFFu;
    const uint32_t baseA = (baseBgra >> 24) & 0xFFu;

    if (!dualActive && strokeAlpha15 == 0u) return baseBgra;
    if (dualActive && strokeAlpha15 == 0u && dualAlpha15 == 0u) return baseBgra;

    uint32_t a = (uint32_t(strokeAlpha15) * opacity) >> 15;
    if (dualActive) {
        const uint32_t a2 = (uint32_t(dualAlpha15) * opacity) >> 15;
        a = detail::CombineDualBrushAlphaScalar(a, a2, opacity, dualMode);
    }
    if (hasMask) {
        a = (a * uint32_t(maskByte)) / 255u;
    }
    if (a == 0u) return baseBgra;

    const uint32_t srcR = constR & 0xFFu;
    const uint32_t srcG = constG & 0xFFu;
    const uint32_t srcB = constB & 0xFFu;

    if (blendMode == 27u) {
        if (baseA == 0u) return baseBgra;
        const uint32_t outA = (baseA * (32768u - a) + 16384u) >> 15;
        return detail::PackBgra8(baseR, baseG, baseB, outA);
    }
    if (blendMode == 0u) {
        if (a >= 32768u) {
            return detail::PackBgra8(srcR, srcG, srcB, (alphaWriteEnabled != 0u) ? 255u : baseA);
        }
        if (baseA == 0u) {
            if (alphaWriteEnabled == 0u) return baseBgra;
            return detail::PackBgra8(srcR, srcG, srcB, (a - 1u) >> 7);
        }
        uint32_t outA = baseA;
        uint32_t w = a;
        if (alphaWriteEnabled != 0u) {
            if (baseA == 255u) {
                outA = 255u;
                w = a;
            } else {
                const uint32_t num = a * 255u;
                outA = (num + baseA * (32768u - a) + 16384u) >> 15;
                w = num / outA;
            }
        }
        const uint32_t invW = 32768u - w;
        const uint32_t outR = (srcR * w + baseR * invW + 16384u) >> 15;
        const uint32_t outG = (srcG * w + baseG * invW + 16384u) >> 15;
        const uint32_t outB = (srcB * w + baseB * invW + 16384u) >> 15;
        return detail::PackBgra8(outR, outG, outB, outA);
    }
    if (blendMode == 1u) {
        if (baseA == 0u) {
            if (alphaWriteEnabled == 0u) return baseBgra;
            return detail::PackBgra8(srcR, srcG, srcB, (a >= 32768u) ? 255u : ((a - 1u) >> 7));
        }
        const uint32_t r8 = (alphaWriteEnabled != 0u) ? baseA : 255u;
        uint32_t ebR = baseR, ebG = baseG, ebB = baseB;
        if (alphaWriteEnabled != 0u && r8 < 255u) {
            const uint32_t inv = 255u * (255u - r8) + 127u;
            ebR = (baseR * r8 + inv) / 255u;
            ebG = (baseG * r8 + inv) / 255u;
            ebB = (baseB * r8 + inv) / 255u;
        }
        const uint32_t blR = (ebR < srcR) ? ebR : srcR;
        const uint32_t blG = (ebG < srcG) ? ebG : srcG;
        const uint32_t blB = (ebB < srcB) ? ebB : srcB;
        if (a >= 32768u) {
            return detail::PackBgra8(blR, blG, blB, (alphaWriteEnabled != 0u) ? 255u : baseA);
        }
        const uint32_t num = a * 255u;
        const uint32_t outA = (num + r8 * (32768u - a) + 16384u) >> 15;
        const uint32_t w = num / outA;
        const uint32_t invW = 32768u - w;
        const uint32_t outR = (blR * w + baseR * invW + 16384u) >> 15;
        const uint32_t outG = (blG * w + baseG * invW + 16384u) >> 15;
        const uint32_t outB = (blB * w + baseB * invW + 16384u) >> 15;
        return detail::PackBgra8(outR, outG, outB, (alphaWriteEnabled != 0u) ? outA : baseA);
    }
    if (blendMode == 2u) {
        if (baseA == 0u) {
            if (alphaWriteEnabled == 0u) return baseBgra;
            return detail::PackBgra8(srcR, srcG, srcB, (a - 1u) >> 7);
        }
        const uint32_t r9 = (alphaWriteEnabled != 0u) ? baseA : 255u;
        if (a >= 32768u) {
            const uint32_t inv = 255u * (255u - r9);
            const uint32_t outR = ((baseR * r9 + inv) * srcR + 0x7f00u) / 65025u;
            const uint32_t outG = ((baseG * r9 + inv) * srcG + 0x7f00u) / 65025u;
            const uint32_t outB = ((baseB * r9 + inv) * srcB + 0x7f00u) / 65025u;
            return detail::PackBgra8(outR, outG, outB, (alphaWriteEnabled != 0u) ? 255u : baseA);
        }
        const uint32_t outA = r9 + (((255u - r9) * a + 16384u) >> 15);
        const uint32_t outR = detail::MultiplyChannelSubOpScalar(baseR, srcR, r9, a, outA);
        const uint32_t outG = detail::MultiplyChannelSubOpScalar(baseG, srcG, r9, a, outA);
        const uint32_t outB = detail::MultiplyChannelSubOpScalar(baseB, srcB, r9, a, outA);
        return detail::PackBgra8(outR, outG, outB, (alphaWriteEnabled != 0u) ? outA : baseA);
    }
    if (baseA == 0u) return baseBgra;
    if (blendMode == 7u) {
        const uint32_t invA = 32768u - a;
        const uint32_t outR = (srcR > baseR) ? ((a >= 32768u) ? srcR : ((srcR * a + baseR * invA + 16384u) >> 15)) : baseR;
        const uint32_t outG = (srcG > baseG) ? ((a >= 32768u) ? srcG : ((srcG * a + baseG * invA + 16384u) >> 15)) : baseG;
        const uint32_t outB = (srcB > baseB) ? ((a >= 32768u) ? srcB : ((srcB * a + baseB * invA + 16384u) >> 15)) : baseB;
        return detail::PackBgra8(outR, outG, outB, baseA);
    }
    if (blendMode == 8u) {
        uint32_t outR, outG, outB;
        if (a >= 32768u) {
            outR = (baseR - (baseR * srcR + 127u) / 255u + srcR) & 0xFFu;
            outG = (baseG - (baseG * srcG + 127u) / 255u + srcG) & 0xFFu;
            outB = (baseB - (baseB * srcB + 127u) / 255u + srcB) & 0xFFu;
        } else {
            outR = (baseR + ((255u - baseR) * srcR * a + 0x3fc000u) / 8355840u) & 0xFFu;
            outG = (baseG + ((255u - baseG) * srcG * a + 0x3fc000u) / 8355840u) & 0xFFu;
            outB = (baseB + ((255u - baseB) * srcB * a + 0x3fc000u) / 8355840u) & 0xFFu;
        }
        return detail::PackBgra8(outR, outG, outB, baseA);
    }
    if (blendMode == 11u) {
        const uint32_t blR = (baseR + srcR < 255u) ? (baseR + srcR) : 255u;
        const uint32_t blG = (baseG + srcG < 255u) ? (baseG + srcG) : 255u;
        const uint32_t blB = (baseB + srcB < 255u) ? (baseB + srcB) : 255u;
        const uint32_t invA = 32768u - a;
        const uint32_t outR = (a >= 32768u) ? blR : ((blR * a + baseR * invA + 16384u) >> 15);
        const uint32_t outG = (a >= 32768u) ? blG : ((blG * a + baseG * invA + 16384u) >> 15);
        const uint32_t outB = (a >= 32768u) ? blB : ((blB * a + baseB * invA + 16384u) >> 15);
        return detail::PackBgra8(outR, outG, outB, baseA);
    }
    if (blendMode == 14u) {
        const uint32_t blR = (baseR < 128u) ? ((2u * baseR * srcR + 127u) / 255u) : (2u * (baseR + srcR - (baseR * srcR + 127u) / 255u) - 255u);
        const uint32_t blG = (baseG < 128u) ? ((2u * baseG * srcG + 127u) / 255u) : (2u * (baseG + srcG - (baseG * srcG + 127u) / 255u) - 255u);
        const uint32_t blB = (baseB < 128u) ? ((2u * baseB * srcB + 127u) / 255u) : (2u * (baseB + srcB - (baseB * srcB + 127u) / 255u) - 255u);
        const uint32_t invA = 32768u - a;
        const uint32_t outR = (a >= 32768u) ? blR : ((blR * a + baseR * invA + 16384u) >> 15);
        const uint32_t outG = (a >= 32768u) ? blG : ((blG * a + baseG * invA + 16384u) >> 15);
        const uint32_t outB = (a >= 32768u) ? blB : ((blB * a + baseB * invA + 16384u) >> 15);
        return detail::PackBgra8(outR, outG, outB, baseA);
    }
    return baseBgra;
}

inline void ComputeBlurExactDivMagic(uint32_t d, uint32_t& outMagic, uint32_t& outShift) noexcept {
    if (d <= 1u) {
        outMagic = 0u;
        outShift = 0u;
        return;
    }
    uint32_t s = 0u;
    do {
        ++s;
    } while ((1u << (s + 1u)) <= d);
    const uint64_t m = ((1ULL << (32u + s)) + uint64_t(d - 1u)) / uint64_t(d);
    if (m >= 0x100000000ULL) {
        outMagic = 0u;
        outShift = 0u;
        return;
    }
    outMagic = static_cast<uint32_t>(m);
    outShift = s;
}

inline void ComputeBoxBlurRadii3(int32_t radius, uint32_t outRadii[3]) noexcept {
    outRadii[0] = 0u;
    outRadii[1] = 0u;
    outRadii[2] = 0u;
    if (radius <= 0) return;
    const double rD = static_cast<double>(radius);
    if (rD <= 1e-8) return;
    const double sigma = rD / std::sqrt(2.0 * std::log(255.0));
    const double s2_12 = 12.0 * sigma * sigma;
    int32_t wl = static_cast<int32_t>(std::sqrt(s2_12 / 3.0 + 1.0));
    if ((wl & 1) == 0) --wl;
    const double mIdeal = -(s2_12 - static_cast<double>(3LL * wl * wl) - 12.0 * static_cast<double>(wl) - 9.0)
                          / (static_cast<double>(wl) + 1.0) * 0.25;
    const int32_t m = static_cast<int32_t>(mIdeal + ((mIdeal < 0.0) ? -0.50000001 : 0.50000001));
    const uint32_t rLo = static_cast<uint32_t>((wl - 1) / 2);
    const uint32_t rHi = static_cast<uint32_t>((wl + 1) / 2);
    outRadii[0] = (m > 0) ? rLo : rHi;
    outRadii[1] = (m > 1) ? rLo : rHi;
    outRadii[2] = (m > 2) ? rLo : rHi;
}

inline uint64_t ComputeBlurGenCarryPixelScalar(
    uint64_t src64, uint64_t prev64, bool inPrev, bool hasPrevRect,
    uint32_t stretch, uint32_t overwriteFlag, uint32_t colorMode, uint32_t brightness) noexcept
{
    if (stretch == 0u || !hasPrevRect) return src64;
    if (!inPrev) return (overwriteFlag != 0u) ? src64 : prev64;

    const uint32_t srcB = static_cast<uint32_t>(src64 & 0xFFFFu);
    const uint32_t srcG = static_cast<uint32_t>((src64 >> 16) & 0xFFFFu);
    const uint32_t srcR = static_cast<uint32_t>((src64 >> 32) & 0xFFFFu);
    const uint32_t srcA = static_cast<uint32_t>((src64 >> 48) & 0xFFFFu);

    uint32_t dstB = static_cast<uint32_t>(prev64 & 0xFFFFu);
    uint32_t dstG = static_cast<uint32_t>((prev64 >> 16) & 0xFFFFu);
    uint32_t dstR = static_cast<uint32_t>((prev64 >> 32) & 0xFFFFu);
    const uint32_t dstA = static_cast<uint32_t>((prev64 >> 48) & 0xFFFFu);

    const uint32_t wSrc = 32768u - stretch;
    const uint32_t termSrc = srcA * wSrc;
    const uint32_t newA = (dstA * stretch + termSrc) >> 15;
    if (srcA == 0u) {
        // Keep dst RGB untouched.
    } else if (dstA == 0u) {
        dstR = srcR; dstG = srcG; dstB = srcB;
    } else {
        const uint32_t denomA = (newA != 0u) ? newA : 1u;
        const uint32_t tSrc = termSrc / denomA;
        const uint32_t tPrev = 32768u - tSrc;
        if (colorMode == 1u) {
            const uint32_t pSrc = (tSrc < 32768u) ? tSrc : 32768u;
            const uint32_t pPrev = 32768u - pSrc;
            PerceptualMixScalar(GetPerceptualLutTable(), srcR, srcG, srcB, dstR, dstG, dstB, pSrc, pPrev, brightness, dstR, dstG, dstB);
            dstR &= 0xFFFFu; dstG &= 0xFFFFu; dstB &= 0xFFFFu;
        } else {
            dstR = ((srcR * tSrc + dstR * tPrev) >> 15) & 0xFFFFu;
            dstG = ((srcG * tSrc + dstG * tPrev) >> 15) & 0xFFFFu;
            dstB = ((srcB * tSrc + dstB * tPrev) >> 15) & 0xFFFFu;
        }
    }
    return uint64_t(dstB & 0xFFFFu) | (uint64_t(dstG & 0xFFFFu) << 16) |
           (uint64_t(dstR & 0xFFFFu) << 32) | (uint64_t(newA & 0xFFFFu) << 48);
}

inline void ComputeBlurGenSpatialScalar(
    const std::vector<uint64_t>& src64, int32_t blurDim,
    int32_t localX0, int32_t localY0, int32_t localX1, int32_t localY1,
    int32_t prevX0, int32_t prevY0, int32_t prevX1, int32_t prevY1,
    uint32_t blurRadius, uint32_t stretch, uint32_t overwriteFlag,
    uint32_t colorMode, uint32_t brightness, bool hasPrevRect,
    std::vector<uint64_t>& carryBuf, uint32_t blurMode = 0u)
{
    if (blurDim <= 0 || localX0 < 0 || localY0 < 0 || localX1 > blurDim || localY1 > blurDim ||
        localX0 >= localX1 || localY0 >= localY1 || blurRadius == 0u) {
        return;
    }
    const uint32_t w = static_cast<uint32_t>(localX1 - localX0);
    const uint32_t h = static_cast<uint32_t>(localY1 - localY0);
    uint32_t radii[3] = {blurRadius, 0u, 0u};
    uint32_t numPasses = 1u;
    if (blurMode == 1u) {
        ComputeBoxBlurRadii3(static_cast<int32_t>(blurRadius), radii);
        numPasses = 3u;
    }

    const auto& lut = GetPerceptualLutTable();
    std::vector<uint64_t> cur(size_t(w) * size_t(h), 0ULL);
    std::vector<uint64_t> tmp(size_t(w) * size_t(h), 0ULL);

    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            uint64_t px = src64[size_t(localY0 + int32_t(y)) * size_t(blurDim) + size_t(localX0 + int32_t(x))];
            if (colorMode == 1u) {
                const uint32_t a = static_cast<uint32_t>((px >> 48) & 0xFFFFu);
                if (a != 0u) {
                    uint32_t r = static_cast<uint32_t>((px >> 32) & 0xFFFFu);
                    uint32_t g = static_cast<uint32_t>((px >> 16) & 0xFFFFu);
                    uint32_t b = static_cast<uint32_t>(px & 0xFFFFu);
                    uint32_t p0 = 0, p1 = 0, p2 = 0;
                    PerceptualFwdScalar(lut, r, g, b, brightness, p0, p1, p2);
                    px = uint64_t(p2 & 0xFFFFu) | (uint64_t(p1 & 0xFFFFu) << 16) |
                         (uint64_t(p0 & 0xFFFFu) << 32) | (uint64_t(a) << 48);
                }
            }
            cur[size_t(y) * w + x] = px;
        }
    }

    for (uint32_t pass = 0u; pass < numPasses; ++pass) {
        const int32_t r = static_cast<int32_t>(radii[pass]);
        const uint32_t win = radii[pass] * 2u + 1u;
        const uint32_t maxSumARaw = win * 65535u;
        const uint64_t maxSumA = uint64_t(win) * 0xfeff01ULL;
        const bool isFinal = (pass + 1u == numPasses);

        // Pass H
        for (uint32_t y = 0; y < h; ++y) {
            for (uint32_t x = 0; x < w; ++x) {
                const int32_t x0 = (std::max)(0, int32_t(x) - r);
                const int32_t x1 = (std::min)(int32_t(w) - 1, int32_t(x) + r);
                const uint32_t cnt = static_cast<uint32_t>(x1 - x0 + 1);
                uint32_t sumA = 0u;
                uint64_t sumR = 0ULL, sumG = 0ULL, sumB = 0ULL;
                for (int32_t sx = x0; sx <= x1; ++sx) {
                    const uint64_t p = cur[size_t(y) * w + size_t(sx)];
                    const uint32_t a = static_cast<uint32_t>((p >> 48) & 0xFFFFu);
                    sumA += a;
                    sumR += uint64_t((p >> 32) & 0xFFFFu) * a;
                    sumG += uint64_t((p >> 16) & 0xFFFFu) * a;
                    sumB += uint64_t(p & 0xFFFFu) * a;
                }
                uint32_t outR = 65535u, outG = 65535u, outB = 65535u, outA = 0u;
                if (sumA != 0u) {
                    outA = (sumA >= maxSumARaw) ? 65535u : ((sumA + (cnt >> 1)) / cnt);
                    outR = static_cast<uint32_t>((sumR + (sumA >> 1)) / sumA);
                    outG = static_cast<uint32_t>((sumG + (sumA >> 1)) / sumA);
                    outB = static_cast<uint32_t>((sumB + (sumA >> 1)) / sumA);
                }
                tmp[size_t(y) * w + x] = uint64_t(outB & 0xFFFFu) | (uint64_t(outG & 0xFFFFu) << 16) |
                                         (uint64_t(outR & 0xFFFFu) << 32) | (uint64_t(outA & 0xFFFFu) << 48);
            }
        }

        // Pass V
        for (uint32_t x = 0; x < w; ++x) {
            const int32_t lx = localX0 + int32_t(x);
            const uint32_t countH = static_cast<uint32_t>((std::min)(localX1 - 1, lx + r) - (std::max)(localX0, lx - r) + 1);
            const uint32_t m = (radii[pass] + countH * 255u) / win;
            for (uint32_t y = 0; y < h; ++y) {
                uint32_t outR = 65535u, outG = 65535u, outB = 65535u, outA = 0u;
                if (m != 0u) {
                    const int32_t y0 = (std::max)(0, int32_t(y) - r);
                    const int32_t y1 = (std::min)(int32_t(h) - 1, int32_t(y) + r);
                    const uint32_t cnt = static_cast<uint32_t>(y1 - y0 + 1);
                    uint32_t sumA = 0u;
                    uint64_t sumR = 0ULL, sumG = 0ULL, sumB = 0ULL;
                    for (int32_t sy = y0; sy <= y1; ++sy) {
                        const uint64_t p = tmp[size_t(sy) * w + x];
                        const uint32_t a = static_cast<uint32_t>((p >> 48) & 0xFFFFu);
                        sumA += a;
                        sumR += uint64_t((p >> 32) & 0xFFFFu) * a;
                        sumG += uint64_t((p >> 16) & 0xFFFFu) * a;
                        sumB += uint64_t(p & 0xFFFFu) * a;
                    }
                    if (sumA != 0u) {
                        outA = (uint64_t(m) * uint64_t(sumA) >= maxSumA) ? 65535u : ((sumA + (cnt >> 1)) / cnt);
                        outR = static_cast<uint32_t>((sumR + (sumA >> 1)) / sumA);
                        outG = static_cast<uint32_t>((sumG + (sumA >> 1)) / sumA);
                        outB = static_cast<uint32_t>((sumB + (sumA >> 1)) / sumA);
                        if (isFinal && colorMode == 1u) {
                            PerceptualInvScalar(lut, outR, outG, outB, brightness, outR, outG, outB);
                        }
                    }
                }
                const uint64_t px = uint64_t(outB & 0xFFFFu) | (uint64_t(outG & 0xFFFFu) << 16) |
                                    (uint64_t(outR & 0xFFFFu) << 32) | (uint64_t(outA & 0xFFFFu) << 48);
                if (isFinal) {
                    const int32_t ly = localY0 + int32_t(y);
                    const size_t outIdx = size_t(ly) * size_t(blurDim) + size_t(lx);
                    const bool inPrev = (lx >= prevX0 && lx < prevX1 && ly >= prevY0 && ly < prevY1);
                    carryBuf[outIdx] = ComputeBlurGenCarryPixelScalar(
                        px, carryBuf[outIdx], inPrev, hasPrevRect, stretch, overwriteFlag, colorMode, brightness);
                } else {
                    cur[size_t(y) * w + x] = px;
                }
            }
        }
    }
}

inline constexpr char clearTileShaderText[] =
R"HLSL(
cbuffer ClearCB : register(b0) {
    uint slotBasePixel;
    uint pixelCount;
    uint pad0;
    uint pad1;
};
RWStructuredBuffer<uint2> tilePool : register(u0);

[numthreads(256, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= pixelCount) return;
    tilePool[slotBasePixel + tid.x] = uint2(0u, 0u);
}
)HLSL";

inline constexpr char colorMixSelfMixHlslHelper[] =
R"HLSL(
float3 applyColorMixPaintModeF(float3 p, float3 c, float ac, uint mode, float maxAlpha) {
    if ((mode != 1u && mode != 2u) || ac <= 0.0f) return p;
    float mA = saturate(maxAlpha);
    float vc = max(c.x, max(c.y, c.z));
    float pMax = p.x;
    float cDom = c.x;
    if (p.y > pMax) { pMax = p.y; cDom = c.y; }
    if (p.z > pMax) { cDom = c.z; }
    float cHatDom = (vc > 0.0f) ? (cDom / vc) : 1.0f;
    float d = saturate(1.0f - cHatDom);
    float t = saturate(d + (mA - ac));
    float denom = (mode == 1u) ? max(vc, 1.0f / 16384.0f) : 1.0f;
    float3 m = 0.75f * c + (c * p) * (0.25f / denom);
    return saturate(m + t * (p - m));
}
uint3 applyColorMixPaintMode8(uint3 paintRgb8, uint3 canvasRgb8, uint canvasA8, uint mode) {
    if (mode == 0u || canvasA8 == 0u) return paintRgb8;
    float3 p = saturate(float3(paintRgb8) * (1.0f / 255.0f));
    float3 c = saturate(float3(canvasRgb8) * (1.0f / 255.0f));
    float ac = saturate(float(canvasA8) * (1.0f / 255.0f));
    float3 res = applyColorMixPaintModeF(p, c, ac, mode, 1.0f);
    return uint3(clamp(round(res * 255.0f), 0.0f, 255.0f));
}
uint mixColorColorMix(uint prevBgr, uint dabBgr, uint w) {
    if (w == 0u) return prevBgr & 0x00FFFFFFu;
    if (w >= 32768u) return dabBgr & 0x00FFFFFFu;
    int3 ca = int3(int(prevBgr & 255u), int((prevBgr >> 8) & 255u), int((prevBgr >> 16) & 255u));
    int3 cb = int3(int(dabBgr  & 255u), int((dabBgr  >> 8) & 255u), int((dabBgr  >> 16) & 255u));
    int3 diff = cb - ca;
    int3 prod = diff * int(w);
    int3 delta = int3(
        (prod.x >= 0) ? ((prod.x + 16384) >> 15) : -(((-prod.x) + 16384) >> 15),
        (prod.y >= 0) ? ((prod.y + 16384) >> 15) : -(((-prod.y) + 16384) >> 15),
        (prod.z >= 0) ? ((prod.z + 16384) >> 15) : -(((-prod.z) + 16384) >> 15));
    // Exact bristle-carry model 1-LSB anti-stall nudge for gentle multi-pass glazing
    if (w >= 128u) {
        if (delta.x == 0 && diff.x != 0) delta.x = (diff.x > 0) ? 1 : -1;
        if (delta.y == 0 && diff.y != 0) delta.y = (diff.y > 0) ? 1 : -1;
        if (delta.z == 0 && diff.z != 0) delta.z = (diff.z > 0) ? 1 : -1;
    }
    uint3 c = uint3(clamp(ca + delta, int3(0, 0, 0), int3(255, 255, 255)));
    return c.x | (c.y << 8) | (c.z << 16);
}
uint applyColorMixTipTint8(uint dabBgr24, uint fgBgr24, uint paintBgr24, bool isPureAlpha) {
    if (isPureAlpha || ((dabBgr24 & 0x00FFFFFFu) == (fgBgr24 & 0x00FFFFFFu))) {
        return paintBgr24 & 0x00FFFFFFu;
    }
    int3 dabRgb   = int3((dabBgr24   >> 16) & 255u, (dabBgr24   >> 8) & 255u, dabBgr24   & 255u);
    int3 fgRgb    = int3((fgBgr24    >> 16) & 255u, (fgBgr24    >> 8) & 255u, fgBgr24    & 255u);
    int3 paintRgb = int3((paintBgr24 >> 16) & 255u, (paintBgr24 >> 8) & 255u, paintBgr24 & 255u);
    int3 outRgb   = clamp(dabRgb + (paintRgb - fgRgb), int3(0, 0, 0), int3(255, 255, 255));
    return uint(outRgb.z) | (uint(outRgb.y) << 8) | (uint(outRgb.x) << 16);
}
uint3 applyColorMixDab0Fallback8(uint3 srcRgb, uint3 baseRgb, uint baseA, uint mode, float blending, bool softOpaqueCap, bool preserveOpacity) {
    if (mode == 0u || baseA == 0u) return srcRgb;
    float3 p = saturate(float3(srcRgb) * (1.0f / 255.0f));
    float3 b = saturate(float3(baseRgb) * (1.0f / 255.0f));
    float ba = preserveOpacity ? 1.0f : saturate(float(baseA) * (1.0f / 255.0f));
    float3 modRgb = applyColorMixPaintModeF(p, b, ba, mode, 1.0f);
    float bl = saturate(blending);
    float softCap = softOpaqueCap ? min(ba * bl, 0.5f) : 0.0f;
    float kLoad = pow(max(0.0f, 1.0f - bl), 1.6f) * (1.0f - softCap);
    float3 res = saturate(b + kLoad * (modRgb - b));
    return uint3(clamp(round(res * 255.0f), 0.0f, 255.0f));
}
uint applyPorterDuffNormTrans8(uint baseA, uint3 cspRgb, uint3 srcRgb, uint a15) {
    if (a15 == 0u) return (cspRgb.z & 255u) | ((cspRgb.y & 255u) << 8) | ((cspRgb.x & 255u) << 16) | ((baseA & 255u) << 24);
    if (baseA == 0u) {
        uint outA = (a15 >= 32768u) ? 255u : ((a15 - 1u) >> 7);
        return (srcRgb.z & 255u) | ((srcRgb.y & 255u) << 8) | ((srcRgb.x & 255u) << 16) | ((outA & 255u) << 24);
    }
    if (baseA == 255u) {
        return (cspRgb.z & 255u) | ((cspRgb.y & 255u) << 8) | ((cspRgb.x & 255u) << 16) | 0xFF000000u;
    }
    uint outA = (a15 >= 32768u) ? 255u : ((a15 * 255u + baseA * (32768u - a15) + 16384u) >> 15);
    uint wCsp = baseA * 32768u;
    uint wSrc = (255u - baseA) * a15;
    uint den  = wCsp + wSrc;
    if (den == 0u) return (srcRgb.z & 255u) | ((srcRgb.y & 255u) << 8) | ((srcRgb.x & 255u) << 16) | ((outA & 255u) << 24);
    uint halfD = den >> 1;
    uint3 outRgb = (cspRgb * wCsp + srcRgb * wSrc + halfD) / den;
    return (outRgb.z & 255u) | ((outRgb.y & 255u) << 8) | ((outRgb.x & 255u) << 16) | ((outA & 255u) << 24);
}
)HLSL";

inline constexpr char strokeCompositeNormTransHlslHelper[] =
R"HLSL(
uint blendUnmattedExtraCh8(uint blendMode, uint c, uint s) {
    if (blendMode == 4u)  return (c + s > 255u) ? (c + s - 255u) : 0u;
    if (blendMode == 5u)  return (c > s) ? (c - s) : 0u;
    if (blendMode == 16u) {
        if (s < 128u) return (2u * c * s + 127u) / 255u;
        int v = 2 * (int(c) + int(s) - int((c * s + 127u) / 255u)) - 255;
        return uint(clamp(v, 0, 255));
    }
    if (blendMode == 17u) {
        if (s == 0u || s == 255u) return s;
        int s2 = 2 * int(s);
        if (s2 < 255) {
            if (c == 255u) return 255u;
            int num = (int(c) - 255 + s2) * 255 + (s2 >> 1);
            return (num <= 0) ? 0u : uint(min(255, num / s2));
        }
        if (c == 0u) return 0u;
        int d = 510 - s2;
        return (d <= 0) ? 255u : uint(min(255, (int(c) * 255 + (d >> 1)) / d));
    }
    if (blendMode == 18u) return uint(clamp(int(c) + 2 * int(s) - 255, 0, 255));
    if (blendMode == 19u) {
        int s2 = 2 * int(s);
        return (s2 < 255) ? uint(min(int(c), s2)) : uint(max(int(c), s2 - 255));
    }
    if (blendMode == 20u) return ((int(c) + int(s) + ((2 * int(c) >= 255) ? 0 : -1)) >= 255) ? 255u : 0u;
    if (blendMode == 21u) return (c >= s) ? (c - s) : (s - c);
    if (blendMode == 22u) {
        int num = (255 - 2 * int(s)) * int(c) + 255 * int(s) + 127;
        return uint(clamp((num <= 0) ? 0 : (num / 255), 0, 255));
    }
    if (blendMode == 36u) {
        if (c == 0u) return 0u;
        if (s == 0u) return 255u;
        return min(255u, (c * 255u + (s >> 1)) / s);
    }
    return s;
}
int scaleLumRound(int l, int v, int mul, int den) {
    int num = (v - l) * mul;
    int halfD = den >> 1;
    return (num >= 0) ? (l + (num + halfD) / den) : (l - ((-num) + halfD) / den);
}
uint3 computeUnmattedOpaqueExtra8(uint blendMode, uint3 baseRgb, uint3 srcRgb, uint a15) {
    if (a15 == 0u) return baseRgb;
    uint3 bl;
    if (blendMode == 26u) {
        int srcLum  = int((0x4ccdu * srcRgb.x  + 0x970au * srcRgb.y  + 0x1c29u * srcRgb.z  + 0x8000u) >> 16);
        int baseLum = int((0x4ccdu * baseRgb.x + 0x970au * baseRgb.y + 0x1c29u * baseRgb.z + 0x8000u) >> 16);
        int dl = srcLum - baseLum;
        int r = int(baseRgb.x) + dl;
        int g = int(baseRgb.y) + dl;
        int b = int(baseRgb.z) + dl;
        int mn = min(r, min(g, b));
        int mx = max(r, max(g, b));
        if (mn < 0 && srcLum > mn) {
            int den = srcLum - mn;
            r = scaleLumRound(srcLum, r, srcLum, den);
            g = scaleLumRound(srcLum, g, srcLum, den);
            b = scaleLumRound(srcLum, b, srcLum, den);
        } else if (mx > 255 && mx > srcLum) {
            int den = mx - srcLum;
            int span = 255 - srcLum;
            r = scaleLumRound(srcLum, r, span, den);
            g = scaleLumRound(srcLum, g, span, den);
            b = scaleLumRound(srcLum, b, span, den);
        }
        bl = uint3(uint(clamp(r, 0, 255)), uint(clamp(g, 0, 255)), uint(clamp(b, 0, 255)));
    } else {
        bl = uint3(
            blendUnmattedExtraCh8(blendMode, baseRgb.x, srcRgb.x),
            blendUnmattedExtraCh8(blendMode, baseRgb.y, srcRgb.y),
            blendUnmattedExtraCh8(blendMode, baseRgb.z, srcRgb.z));
    }
    if (a15 >= 32768u) return bl;
    uint invA = 32768u - a15;
    return (bl * a15 + baseRgb * invA + 16384u) >> 15;
}
uint blendNonTsCh8(uint blendMode, uint c8, uint s8, float a) {
    float c = float(c8) * (1.0f / 255.0f);
    float s = float(s8) * (1.0f / 255.0f);
    float outF = c;
    if (blendMode == 4u) {
        outF = saturate(c + a * (s - 1.0f));
    } else if (blendMode == 11u) {
        outF = saturate(c + a * s);
    } else if (blendMode == 17u) {
        float se = 0.5f + a * (s - 0.5f);
        if (se <= 0.5f) {
            float se2 = 2.0f * se;
            if (c >= 1.0f - 1e-6f) outF = 1.0f;
            else if (se2 <= 1e-6f) outF = 0.0f;
            else                   outF = 1.0f - saturate((1.0f - c) / se2);
        } else {
            float d = 2.0f * (1.0f - se);
            if (c <= 1e-6f)      outF = 0.0f;
            else if (d <= 1e-6f) outF = 1.0f;
            else                 outF = saturate(c / d);
        }
    } else if (blendMode == 18u) {
        outF = saturate(c + a * (2.0f * s - 1.0f));
    } else if (blendMode == 20u) {
        if (a >= 1.0f - 1e-6f) {
            outF = ((int(c8) + int(s8) + ((2 * int(c8) >= 255) ? 0 : -1)) >= 255) ? 1.0f : 0.0f;
        } else {
            outF = saturate((c + a * s - a) / (1.0f - a));
        }
    } else if (blendMode == 21u) {
        outF = abs(c - a * s);
    }
    return uint(clamp(round(outF * 255.0f), 0.0f, 255.0f));
}
uint3 computeNonTsOpaque8(uint blendMode, uint3 baseRgb, uint3 srcRgb, uint a15) {
    if (a15 == 0u) return baseRgb;
    float a = saturate(float(a15) * (1.0f / 32768.0f));
    return uint3(
        blendNonTsCh8(blendMode, baseRgb.x, srcRgb.x, a),
        blendNonTsCh8(blendMode, baseRgb.y, srcRgb.y, a),
        blendNonTsCh8(blendMode, baseRgb.z, srcRgb.z, a));
}
)HLSL";

inline constexpr char updateColorMixTipShaderText[] =
R"HLSL(
cbuffer ColorMixTipCB : register(b0) {
    int  clipX, clipY;
    uint width, height;

    uint cellCount, slotStridePixels, underlayStridePixels, mode;

    uint fgColorBgr, resetState, hasBaseLayer, strokeOpacity15;

    float blending, dilution, persistence, steps;

    uint epochTag, tipFlags;
    float pressure, minPressure;

    float maxAlpha;
    uint tipW, tipH, tipClampBits;

    int tipRefX, tipRefY, tipOrigin0X, tipOrigin0Y;
    int tipStepX0, tipStepY0, tipRowStepX0, tipRowStepY0;
};

struct ColorMixSampleCell {
    int  strokeSlot;
    int  strokeL;
    int  strokeT;
    uint strokeW;

    uint strokeH;
    int  underlaySlot;
    int  underlayL;
    int  underlayT;

    uint underlayW;
    uint underlayH;
    uint pad0;
    uint pad1;
};

StructuredBuffer<uint2>          gTilePool     : register(t0);
StructuredBuffer<uint>           gUnderlayPool : register(t1);
StructuredBuffer<ColorMixSampleCell> gSampleCells  : register(t2);
Texture2D<uint>                  gTipTex       : register(t3);
RWStructuredBuffer<uint4>        gTipState     : register(u0);

groupshared float4 gsSumPreA[256];
groupshared uint2  gsCounts[256]; // x = total samples, y = baseKnown samples

[numthreads(16, 16, 1)]
void main(uint3 gtid : SV_GroupThreadID, uint gi : SV_GroupIndex) {
    uint4 prevS0 = gTipState[0];
    uint4 prevS1 = gTipState[1];
    uint4 prevS2 = gTipState[2];
    bool hasPrev = (resetState == 0u) && (prevS1.y != 0u) && (prevS1.w == epochTag);
    float3 prevOutC = float3(asfloat(prevS0.x), asfloat(prevS0.y), asfloat(prevS0.z));
    float  prevOutA = asfloat(prevS0.w);
    float3 prevCPre = float3(
        float(prevS2.z & 0xFFFFu) * (1.0f / 65535.0f),
        float(prevS2.z >> 16)     * (1.0f / 65535.0f),
        float(prevS2.w & 0xFFFFu) * (1.0f / 65535.0f));
    float prevAAvg = float(prevS2.w >> 16) * (1.0f / 65535.0f);

    bool keepOpacity = (tipFlags & 4u) != 0u;
    bool wcD0Fill    = (tipFlags & 8u) != 0u;
    bool hasTipMask  = ((tipFlags & 256u) != 0u) && (tipW > 0u) && (tipH > 0u);

    // Exact bristle-carry model per-pixel alpha threshold & replacement
    float  threshA = 1.0f / 128.0f;
    float3 subC    = float3(0.0f, 0.0f, 0.0f);
    float  subA    = 0.0f;
    if (keepOpacity && hasPrev) {
        threshA = 0.75f * prevAAvg;
        subC    = prevCPre;
        subA    = prevAAvg;
    } else if (wcD0Fill && hasPrev && dilution <= 1e-4f) {
        threshA = 1.0f / 128.0f;
        subC    = prevOutC;
        subA    = prevOutA;
    }

    float4 localPreA = float4(0.0f, 0.0f, 0.0f, 0.0f);
    uint localCnt = 0u;
    uint localKnown = 0u;

    if (width > 0u && height > 0u) {
        float opF = saturate(float(strokeOpacity15) * (1.0f / 32768.0f));
        // Stratified 32x32 footprint sampling (2x2 per thread = 4 taps/thread)
        [unroll] for (uint sy = 0u; sy < 2u; ++sy) {
            [unroll] for (uint sx = 0u; sx < 2u; ++sx) {
                float fx = (float(gtid.x * 2u + sx) + 0.5f) * (1.0f / 32.0f);
                float fy = (float(gtid.y * 2u + sy) + 0.5f) * (1.0f / 32.0f);
                int px = clipX + int(min(width  - 1u, uint(fx * float(width))));
                int py = clipY + int(min(height - 1u, uint(fy * float(height))));

                if (hasTipMask) {
                    float fdx = float(px - tipRefX);
                    float fdy = float(py - tipRefY);
                    int tx = int(floor((float(tipOrigin0X) + float(tipStepX0) * fdx + float(tipRowStepX0) * fdy) * (1.0f / 32768.0f)));
                    int ty = int(floor((float(tipOrigin0Y) + float(tipStepY0) * fdx + float(tipRowStepY0) * fdy) * (1.0f / 32768.0f)));
                    if ((tipClampBits & 1u) != 0u) tx = clamp(tx, 0, int(tipW) - 1);
                    if ((tipClampBits & 2u) != 0u) ty = clamp(ty, 0, int(tipH) - 1);
                    if (tx < 0 || ty < 0 || tx >= int(tipW) || ty >= int(tipH)) continue;
                    uint tipVal = gTipTex.Load(int3(tx, ty, 0));
                    if ((tipVal & 255u) == 0u) continue;
                } else {
                    float nx = 2.0f * fx - 1.0f;
                    float ny = 2.0f * fy - 1.0f;
                    if (nx * nx + ny * ny > 1.0f) continue;
                }

                float sA = 0.0f;
                float3 sRgb = float3(0.0f, 0.0f, 0.0f);
                float bA = 0.0f;
                float3 bRgb = float3(0.0f, 0.0f, 0.0f);
                bool cellBaseKnown = (hasBaseLayer == 0u);

                [loop] for (uint ci = 0u; ci < cellCount; ++ci) {
                    ColorMixSampleCell c = gSampleCells[ci];
                    if (c.strokeSlot >= 0 &&
                        px >= c.strokeL && py >= c.strokeT &&
                        px < c.strokeL + int(c.strokeW) && py < c.strokeT + int(c.strokeH)) {
                        uint lx = uint(px - c.strokeL);
                        uint ly = uint(py - c.strokeT);
                        uint2 stPx = gTilePool[uint(c.strokeSlot) * slotStridePixels + ly * c.strokeW + lx];
                        uint a15 = stPx.x & 0xFFFFu;
                        if (a15 != 0u) {
                            sA = saturate(float(a15) * (1.0f / 32768.0f)) * opF;
                            sRgb = float3(
                                float((stPx.y >> 16) & 255u) * (1.0f / 255.0f),
                                float((stPx.y >> 8)  & 255u) * (1.0f / 255.0f),
                                float( stPx.y        & 255u) * (1.0f / 255.0f));
                        }
                    }
                    if (c.underlaySlot >= 0 &&
                        px >= c.underlayL && py >= c.underlayT &&
                        px < c.underlayL + int(c.underlayW) && py < c.underlayT + int(c.underlayH)) {
                        uint ulx = uint(px - c.underlayL);
                        uint uly = uint(py - c.underlayT);
                        uint uPx = gUnderlayPool[uint(c.underlaySlot) * underlayStridePixels + uly * c.underlayW + ulx];
                        bA = float(uPx & 255u) * (1.0f / 255.0f);
                        bRgb = float3(
                            float((uPx >> 24) & 255u) * (1.0f / 255.0f),
                            float((uPx >> 16) & 255u) * (1.0f / 255.0f),
                            float((uPx >> 8)  & 255u) * (1.0f / 255.0f));
                        cellBaseKnown = true;
                    } else if (c.underlaySlot == -2) {
                        cellBaseKnown = true;
                    }
                }

                float cA = sA + bA * (1.0f - sA);
                float3 cPre = sRgb * sA + bRgb * (bA * (1.0f - sA));
                if (cA <= threshA) {
                    cPre = subC;
                    cA   = subA;
                }
                localPreA += float4(cPre, cA);
                localCnt += 1u;
                if (cellBaseKnown) localKnown += 1u;
            }
        }
    }

    gsSumPreA[gi] = localPreA;
    gsCounts[gi]  = uint2(localCnt, localKnown);
    GroupMemoryBarrierWithGroupSync();

    [unroll] for (uint stride = 128u; stride > 0u; stride >>= 1u) {
        if (gi < stride) {
            gsSumPreA[gi] += gsSumPreA[gi + stride];
            gsCounts[gi]  += gsCounts[gi + stride];
        }
        GroupMemoryBarrierWithGroupSync();
    }

    if (gi == 0u) {
        float3 p = float3(
            float((fgColorBgr >> 16) & 255u) * (1.0f / 255.0f),
            float((fgColorBgr >> 8)  & 255u) * (1.0f / 255.0f),
            float( fgColorBgr        & 255u) * (1.0f / 255.0f));

        uint totalCnt = gsCounts[0].x;
        uint knownCnt = gsCounts[0].y;
        uint baseKnownFlag = (hasBaseLayer != 0u && totalCnt > 0u && knownCnt * 2u >= totalCnt) ? 1u : 0u;

        // If on a non-blank layer and this tile isn't prefetched yet mid-stroke, keep carrying prevOut smoothly.
        if (hasBaseLayer != 0u && baseKnownFlag == 0u && hasPrev) {
            gTipState[1] = uint4(prevS1.x, 1u, 1u, epochTag);
            return;
        }

        bool softOpaqueCap   = (tipFlags & 1u)   != 0u;
        bool preserveOpacity = (tipFlags & 2u)   != 0u;
        bool strokeEndFlush  = (tipFlags & 16u)  != 0u;
        bool pressureBlend   = (tipFlags & 32u)  != 0u;
        bool pressureDilute  = (tipFlags & 64u)  != 0u;
        bool transparentFg   = (tipFlags & 128u) != 0u;

        float invCnt = (totalCnt > 0u) ? (1.0f / float(totalCnt)) : 0.0f;
        float  aAvg = saturate(gsSumPreA[0].w * invCnt);
        float3 cPre = saturate(gsSumPreA[0].xyz * invCnt);
        float3 cStr = (aAvg >= (1.0f / 128.0f)) ? saturate(cPre / aAvg) : p;

        // Exact bristle-carry model: Preserve Opacity (+0x3b0)
        if (preserveOpacity && aAvg >= (1.0f / 128.0f)) {
            aAvg = 1.0f;
            cPre = cStr;
        }
        // Exact bristle-carry model: stroke-end flush (+0xcad == 1)
        if (strokeEndFlush && hasPrev) {
            cPre *= prevAAvg;
            aAvg *= prevAAvg;
            cStr = (aAvg >= (1.0f / 128.0f)) ? saturate(cPre / aAvg) : p;
        }

        float3 pMod = transparentFg ? p : applyColorMixPaintModeF(p, cStr, aAvg, mode, maxAlpha);

        float bl = saturate(blending);
        float dl = saturate(dilution);
        float ps = saturate(persistence);
        float st = clamp(steps, 1.0f, 21.0f);

        float pCur = saturate(pressure);
        float pMin = saturate(minPressure);
        float pEff = (pMin >= 1.0f - 1e-6f || pCur <= pMin) ? 0.0f : saturate((pCur - pMin) / (1.0f - pMin));

        float softCap = softOpaqueCap ? min(aAvg * bl, 0.5f) : 0.0f;
        float kLoad   = pow(max(0.0f, 1.0f - bl), 1.6f) * (pressureBlend ? pEff : 1.0f) * (1.0f - softCap);
        bool  usePDil = pressureDilute || (transparentFg && pressureBlend);
        float kDilute = preserveOpacity ? 1.0f : (pow(max(0.0f, 1.0f - dl), 1.6f) * (usePDil ? pEff : 1.0f));
        float kPers1  = pow(max(0.0f, 1.0f - ps), 2.4f);
        float kPers   = kPers1;
        if (st > 1.001f) {
            float u = saturate((st - 1.0f) * 0.05f);
            float kQuarter = (kPers1 > 0.0f) ? pow(kPers1, 0.25f) : 0.0f;
            kPers = saturate(kPers1 + (kQuarter - kPers1) * sqrt(u));
        }

        float3 dabNewC;
        float  dabNewA;
        if (transparentFg) {
            float invD = 1.0f - kDilute;
            dabNewC = cPre * invD;
            dabNewA = aAvg * invD;
        } else {
            float3 cMix = cPre + kDilute * (cStr - cPre);
            float  aMix = aAvg + kDilute * (1.0f - aAvg);
            dabNewC = cMix + kLoad * (aMix * pMod - cMix);
            dabNewA = aMix;
        }

        float3 outC = dabNewC;
        float  outA = dabNewA;
        if (hasPrev) {
            outC = prevOutC + kPers * (dabNewC - prevOutC);
            outA = prevOutA + kPers * (dabNewA - prevOutA);
        }

        float3 paintC = (outA > 1e-6f) ? saturate(outC / outA) : p;
        uint3 p8  = uint3(clamp(round(paintC * 255.0f),   0.0f, 255.0f));
        uint3 p16 = uint3(clamp(round(paintC * 65535.0f), 0.0f, 65535.0f));
        uint outA15 = uint(clamp(round(saturate(outA) * 32768.0f), 0.0f, 32768.0f));
        uint3 prevCPre16 = uint3(clamp(round(saturate(cPre) * 65535.0f), 0.0f, 65535.0f));
        uint  prevAAvg16 = uint(clamp(round(saturate(aAvg) * 65535.0f), 0.0f, 65535.0f));
        uint paintBgr = (p8.z & 255u) | ((p8.y & 255u) << 8) | ((p8.x & 255u) << 16);

        gTipState[0] = uint4(asuint(outC.x), asuint(outC.y), asuint(outC.z), asuint(outA));
        gTipState[1] = uint4(paintBgr, 1u, baseKnownFlag, epochTag);
        gTipState[2] = uint4(
            (p16.x & 0xFFFFu) | ((p16.y & 0xFFFFu) << 16),
            (p16.z & 0xFFFFu) | ((outA15 & 0xFFFFu) << 16),
            (prevCPre16.x & 0xFFFFu) | ((prevCPre16.y & 0xFFFFu) << 16),
            (prevCPre16.z & 0xFFFFu) | ((prevAAvg16 & 0xFFFFu) << 16));
    }
}
)HLSL";

inline constexpr char paperTexHlslHelper[] =
R"HLSL(
int ptWrap(int v, int n) {
    int r = v % n;
    return r < 0 ? r + n : r;
}
uint ptMulHi(uint a, uint b) {
    uint p0 = (a & 65535u) * (b & 65535u);
    uint p1 = (a >> 16) * (b & 65535u);
    uint p2 = (a & 65535u) * (b >> 16);
    uint p3 = (a >> 16) * (b >> 16);
    uint mid = (p0 >> 16) + (p1 & 65535u) + (p2 & 65535u);
    return p3 + (p1 >> 16) + (p2 >> 16) + (mid >> 16);
}
uint2 ptMulSigned(uint2 a, int b) {
    uint bits = asuint(b);
    return uint2(a.x * bits, ptMulHi(a.x, bits) + a.y * bits - (b < 0 ? a.x : 0u));
}
uint2 ptAddWide(uint2 a, uint2 b) {
    uint lo = a.x + b.x;
    return uint2(lo, a.y + b.y + (lo < a.x ? 1u : 0u));
}
uint2 ptSubWide(uint2 a, uint2 b) {
    return uint2(a.x - b.x, a.y - b.y - (a.x < b.x ? 1u : 0u));
}
int ptImul64Sar(int a, int b, uint sh) {
    bool neg = ((a < 0) != (b < 0));
    uint ua = (a < 0) ? (0u - asuint(a)) : asuint(a);
    uint ub = (b < 0) ? (0u - asuint(b)) : asuint(b);
    uint lo = ua * ub;
    uint hi = ptMulHi(ua, ub);
    if (neg && (hi != 0u || lo != 0u)) {
        lo = ~lo + 1u;
        hi = ~hi + (lo == 0u ? 1u : 0u);
    }
    return asint((hi << (32u - sh)) | (lo >> sh));
}
int ptImul64SUSar(int a, uint ub, uint sh) {
    bool neg = (a < 0);
    uint ua = neg ? (0u - asuint(a)) : asuint(a);
    uint lo = ua * ub;
    uint hi = ptMulHi(ua, ub);
    if (neg && (hi != 0u || lo != 0u)) {
        lo = ~lo + 1u;
        hi = ~hi + (lo == 0u ? 1u : 0u);
    }
    return asint((hi << (32u - sh)) | (lo >> sh));
}
uint ptSamplePaperAt(Texture2D<uint> tex, uint2 pos, int offX, int offY, uint4 affine, int w, int h, uint flags) {
    int px = asint(pos.x + asuint(offX));
    int py = asint(pos.y + asuint(offY));
    uint2 du = affine.xy;
    uint2 dv = affine.zw;
    uint2 u = ptSubWide(ptMulSigned(du, px), ptMulSigned(dv, py));
    uint2 v = ptAddWide(ptMulSigned(dv, px), ptMulSigned(du, py));
    int x0 = ptWrap(asint(u.y), w);
    int y0 = ptWrap(asint(v.y), h);
    if ((flags & 16u) == 0u) {
        return tex.Load(int3(x0, y0, 0));
    }
    uint fx = u.x >> 24;
    uint fy = v.x >> 24;
    uint invFx = 256u - fx;
    uint invFy = 256u - fy;
    int x1 = (x0 + 1 < w) ? (x0 + 1) : 0;
    int y1 = (y0 + 1 < h) ? (y0 + 1) : 0;
    uint p00 = tex.Load(int3(x0, y0, 0));
    uint p10 = tex.Load(int3(x1, y0, 0));
    uint p01 = tex.Load(int3(x0, y1, 0));
    uint p11 = tex.Load(int3(x1, y1, 0));
    return ((p00 * invFy + p01 * fy) * invFx + (p10 * invFy + p11 * fy) * fx) >> 16;
}
int ptComputeDensity(uint pg, uint invert, uint strength, uint flags, int emphMid,
                     int bcLo, int bcHi, int bcOutLo, int bcOutHi, int bcSlope) {
    uint raw = (invert != 0u) ? (255u - pg) : pg;
    int d = asint((raw * 257u + 1u) >> 1);
    if ((flags & 64u) != 0u) {
        if (d <= bcLo) {
            d = bcOutLo;
        } else if (d >= bcHi) {
            d = bcOutHi;
        } else {
            d = (((d - bcLo) * bcSlope) >> 15) + bcOutLo;
            if (d > bcOutHi) d = bcOutHi;
        }
    }
    uint mode = flags & 15u;
    if (mode != 9u) {
        if ((flags & 32u) != 0u) {
            d = (((d - emphMid) * asint(strength)) >> 10) + emphMid;
            d = clamp(d, 0, 32768);
        } else {
            d = (d * asint(strength)) >> 10;
        }
    }
    return d;
}
uint ptApplyMode(uint coverage, int d, uint strength, uint flags, int param50, int emphMid) {
    uint mode = flags & 15u;
    bool emph = ((flags & 32u) != 0u);
    int cv = int(coverage);
    if (mode == 4u) {
        if (emph) {
            cv = ptImul64Sar(cv - 16384, asint(strength), 10u) + 16384 - ptImul64Sar(d, param50, 15u);
        } else {
            cv = asint(asuint(asint(coverage * (strength + 1024u)) >> 10) - asuint(d));
        }
    } else if (mode == 1u) {
        cv = ptImul64SUSar(cv, asuint(32768 - d), 15u);
    } else if (mode == 0u) {
        int base = emph ? emphMid : 16384;
        cv = ptImul64SUSar(cv, asuint(base - d + 32768), 15u);
    } else if (mode == 2u) {
        int dd = emph ? ptImul64Sar(d, param50, 15u) : d;
        cv = cv - dd;
    } else if (mode == 3u) {
        int a = 32768 - d;
        if (emph) a = ptImul64Sar(a, param50, 15u);
        if (a < cv) cv = a;
    } else if (mode == 5u) {
        uint invD = asuint(32768 - d);
        uint lo = coverage * invD;
        uint hi = ptMulHi(coverage, invD);
        if (coverage < 16384u) {
            uint lo2 = lo << 1;
            uint carry = lo >> 31;
            uint loSum = lo2 + 16384u;
            if (loSum < lo2) carry += 1u;
            uint hi2 = (hi << 1) + carry;
            cv = asint((hi2 << 17) | (loSum >> 15));
        } else {
            uint loSum = lo + 16384u;
            uint hiSum = hi + (loSum < lo ? 1u : 0u);
            int term = asint((hiSum << 17) | (loSum >> 15));
            cv = ((int(coverage) - term + asint(invD)) * 2) - 32768;
        }
    } else if (mode == 6u) {
        if (cv > d) {
            cv = 32768;
        } else if (d <= 0) {
            cv = 0;
        } else {
            cv = int((coverage << 15) / uint(d));
        }
    } else if (mode == 7u) {
        uint invD = asuint(32768 - d);
        if (invD + coverage < 32768u) {
            cv = 0;
        } else if (invD == 0u || coverage >= 32768u) {
            cv = 32768;
        } else {
            cv = 32768 - (int((32768u - coverage) << 15) / asint(invD));
        }
    } else if (mode == 8u) {
        cv = cv * 2 - d;
    } else if (mode == 9u) {
        int t1 = ptImul64Sar(asint(strength), cv, 10u);
        int t2 = ptImul64SUSar(param50, asuint(32768 - d), 15u);
        int diff = t1 - t2;
        cv = (diff <= param50) ? diff : param50;
    }
    return uint(clamp(cv, 0, 32768));
}
)HLSL";

inline constexpr char accumulateRowsShaderText[] =
R"HLSL(
cbuffer RowDispatch : register(b0) {
    uint rowOffset;
    uint rowCount;
    uint maskEnabled;
    uint maskStrideWords;
    int maskBaseX;
    int maskBaseY;
    uint maskWidthPx;
    uint maskHeightPx;
    uint colorMixFlags;
    uint colorMixFgColorBgr;
    uint colorMixSelfMixGainQ15;
    uint colorMixPad;
};
struct GpuRow {
    uint4 geometry, flags;
    int4 origin, step;
    uint4 ink, colors;
    int4 paperInfo;
    uint4 paperAffine;
    int4 location;
};
Texture2D<uint> tip : register(t0);
Texture2D<uint> paper : register(t1);
StructuredBuffer<GpuRow> rows : register(t2);
StructuredBuffer<uint> maskBuf : register(t3);
StructuredBuffer<uint4> colorMixTipState : register(t14);
RWStructuredBuffer<uint2> tilePool : register(u0);

uint mixColor(uint a, uint b, uint w) {
    uint3 ca = uint3(a & 255u, (a >> 8) & 255u, (a >> 16) & 255u);
    uint3 cb = uint3(b & 255u, (b >> 8) & 255u, (b >> 16) & 255u);
    uint3 c = (ca * (32768u - w) + cb * w + 16384u) >> 15;
    return c.x | (c.y << 8) | (c.z << 16);
}
int wrap(int n, int d) { int r = n % d; return r < 0 ? r + d : r; }
uint multiplyHigh(uint a, uint b) {
    uint p0 = (a & 65535u) * (b & 65535u);
    uint p1 = (a >> 16) * (b & 65535u);
    uint p2 = (a & 65535u) * (b >> 16);
    uint p3 = (a >> 16) * (b >> 16);
    uint middle = (p0 >> 16) + (p1 & 65535u) + (p2 & 65535u);
    return p3 + (p1 >> 16) + (p2 >> 16) + (middle >> 16);
}
uint2 multiplySigned(uint2 a, int b) {
    uint bits = asuint(b);
    return uint2(a.x * bits, multiplyHigh(a.x, bits) + a.y * bits - (b < 0 ? a.x : 0u));
}
uint2 addWide(uint2 a, uint2 b) {
    uint lo = a.x + b.x;
    return uint2(lo, a.y + b.y + (lo < a.x ? 1u : 0u));
}
uint2 subtractWide(uint2 a, uint2 b) {
    return uint2(a.x - b.x, a.y - b.y - (a.x < b.x ? 1u : 0u));
}
int2 paperCoordinate(uint2 pos, int4 paperInfo, uint4 paperAffine) {
    int x = asint(pos.x + asuint(paperInfo.z));
    int y = asint(pos.y + asuint(paperInfo.w));
    uint2 du = paperAffine.xy, dv = paperAffine.zw;
    uint2 u = subtractWide(multiplySigned(du, x), multiplySigned(dv, y));
    uint2 v = addWide(multiplySigned(dv, x), multiplySigned(du, y));
    return int2(wrap(asint(u.y), paperInfo.x), wrap(asint(v.y), paperInfo.y));
}

[numthreads(64, 1, 1)]
void main(uint3 pos : SV_DispatchThreadID) {
    if (pos.y >= rowCount) return;
    GpuRow row = rows[rowOffset + pos.y];
    if (pos.x >= row.geometry.y) return;

    if (maskEnabled != 0u && row.flags.w != 0u) {
        int rmx = (row.location.x + int(pos.x)) - maskBaseX;
        int rmy = row.location.y - maskBaseY;
        if (rmx < 0 || rmy < 0 || uint(rmx) >= maskWidthPx || uint(rmy) >= maskHeightPx) return;
        uint byteIdx = uint(rmx) >> 3;
        uint word = maskBuf[uint(rmy) * maskStrideWords + (byteIdx >> 2)];
        uint maskByte = (word >> ((byteIdx & 3u) * 8u)) & 255u;
        if ((maskByte & (0x80u >> (uint(rmx) & 7u))) == 0u) return;
    }

    uint4 ink = row.ink, colors = row.colors;
    uint tipMode = row.flags.z & 3u;
    uint nonHq = (row.flags.z >> 4) & 1u;
    uint4 start = asuint(row.origin);

    uint coverage = 0u;
    uint color = colors.x & 0x00ffffffu;
    if (nonHq != 0u) {
        int2 xy = asint(start.xy + asuint(row.step.xy) * pos.x) >> 15;
        if (row.flags.x) xy.x = clamp(xy.x, 0, int(row.geometry.z) - 1);
        if (row.flags.y) xy.y = clamp(xy.y, 0, int(row.geometry.w) - 1);
        uint value = 0u;
        if (xy.x >= 0 && xy.y >= 0 && xy.x < int(row.geometry.z) && xy.y < int(row.geometry.w))
            value = tip.Load(int3(xy.x, xy.y, 0));
        uint a = value & 255u;
        if (!a) return;
        coverage = (a * ink.x) / 255u;
        if (!coverage) return;
        if (tipMode == 0u) {
            uint g = (value >> 8) & 255u;
            color = mixColor(colors.x, colors.y, (g * 257u + 1u) >> 1);
        } else if (tipMode == 2u) {
            color = (value >> 8) & 0x00ffffffu;
        }
    } else {
        uint sum = 0u, count = 0u;
        uint acc0 = 0u, acc1 = 0u, acc2 = 0u;
        [unroll] for (uint j = 0u; j < 4u; ++j) {
            uint2 base = j < 2u ? start.xy : start.zw;
            uint2 delta = j < 2u ? asuint(row.step.xy) : asuint(row.step.zw);
            int2 xy = asint(base + delta * (2u * pos.x + (j & 1u))) >> 15;
            if (row.flags.x) xy.x = clamp(xy.x, 0, int(row.geometry.z) - 1);
            if (row.flags.y) xy.y = clamp(xy.y, 0, int(row.geometry.w) - 1);
            uint value = 0u;
            if (xy.x >= 0 && xy.y >= 0 && xy.x < int(row.geometry.z) && xy.y < int(row.geometry.w))
                value = tip.Load(int3(xy.x, xy.y, 0));
            uint a = value & 255u;
            if (a) {
                sum += a;
                ++count;
                if (tipMode == 0u) {
                    acc0 += (value >> 8) & 255u;
                } else if (tipMode == 2u) {
                    acc0 += (value >> 8) & 255u;
                    acc1 += (value >> 16) & 255u;
                    acc2 += (value >> 24) & 255u;
                }
            }
        }
        coverage = (sum * ink.x) / 1020u;
        if (!coverage) return;
        if (tipMode == 0u) {
            uint gray = count ? acc0 / count : 0u;
            color = mixColor(colors.x, colors.y, (gray * 257u + 1u) >> 1);
        } else if (tipMode == 2u) {
            uint cb = count ? acc0 / count : 0u;
            uint cg = count ? acc1 / count : 0u;
            uint cr = count ? acc2 / count : 0u;
            color = cb | (cg << 8) | (cr << 16);
        }
    }

    if (ink.w) {
        int2 xy = paperCoordinate(asuint(row.location.xy) + uint2(pos.x, 0u), row.paperInfo, row.paperAffine);
        uint pg = paper.Load(int3(xy.x, xy.y, 0));
        if (colors.w) pg = 255u - pg;
        uint density = asuint(asint((((pg * 257u) + 1u) >> 1) * colors.z) >> 10);
        int cv = asint(asuint(asint(coverage * (colors.z + 1024u)) >> 10) - density);
        coverage = uint(clamp(cv, 0, 32768));
    }
    uint scaled = min(ink.y * coverage, 0x40000000u);
    uint alpha = scaled >> 15;
    if (!alpha) return;
    uint index = row.geometry.x + pos.x;
    uint2 previous = tilePool[index];
    uint prior = previous.x & 0xFFFFu;
    uint colorMixMode = colorMixFlags & 3u;
    bool colorMixSelfMix = (colorMixMode != 0u) && ((colorMixFlags & 4u) != 0u);
    if (!colorMixSelfMix) {
        if (ink.z) {
            if (alpha <= prior) return;
            prior = alpha;
        } else if (!prior || alpha == 32768u) {
            prior = alpha;
        } else {
            if (prior < ink.y) prior += ((ink.y - prior) * coverage) >> 15;
            if (prior != alpha) color = mixColor(previous.y, color, scaled / prior);
        }
        tilePool[index] = uint2(prior, (previous.y & 0xff000000u) | (color & 0x00ffffffu));
    } else {
        uint4 tipInfo  = colorMixTipState[1];
        uint4 tipExtra = colorMixTipState[2];
        uint paintBgr  = (tipInfo.y != 0u) ? (tipInfo.x & 0x00FFFFFFu) : (colorMixFgColorBgr & 0x00FFFFFFu);
        uint tipOutA15 = (tipInfo.y != 0u) ? ((tipExtra.y >> 16) & 0xFFFFu) : 32768u;
        uint effCoverage = coverage;
        if (tipOutA15 < 32768u) {
            effCoverage = (coverage * tipOutA15 + 16384u) >> 15;
            scaled = min(ink.y * effCoverage, 0x40000000u);
            alpha  = scaled >> 15;
            if (alpha == 0u) return;
        }
        uint baseKnownBit = (tipInfo.z != 0u) ? 0x40000000u : 0u;
        uint dabBgr = applyColorMixTipTint8(color, colorMixFgColorBgr, paintBgr, (colorMixFlags & 8u) != 0u);
        uint oldPrior = prior;
        uint newPrior = oldPrior;
        uint outColor = dabBgr;
        if (ink.z) {
            newPrior = max(oldPrior, alpha);
            if (oldPrior != 0u) {
                uint effPrior = oldPrior;
                if (effPrior < ink.y) effPrior += ((ink.y - effPrior) * effCoverage) >> 15;
                uint w = min(32768u, scaled / max(effPrior, 1u));
                outColor = mixColorColorMix(previous.y, dabBgr, w);
            }
        } else if (oldPrior == 0u || alpha == 32768u) {
            newPrior = max(oldPrior, alpha);
        } else {
            if (newPrior < ink.y) newPrior += ((ink.y - newPrior) * effCoverage) >> 15;
            if (newPrior != alpha) outColor = mixColorColorMix(previous.y, dabBgr, scaled / newPrior);
        }
        tilePool[index] = uint2(newPrior & 0xFFFFu, 0x80000000u | baseKnownBit | (outColor & 0x00FFFFFFu));
    }
}
)HLSL";

inline constexpr char accumulateDab2DShaderText[] =
R"HLSL(
cbuffer DabCB : register(b0) {
    int clipX, clipY;
    uint width, height;

    uint tipW, tipH, clampX, clampY;

    int origin0X, origin0Y, origin2X, origin2Y;
    int stepX0, stepY0, stepX2, stepY2;
    int rowStepX0, rowStepY0, rowStepX2, rowStepY2;
    uint rowStepFracX0, rowStepFracY0, rowStepFracX2, rowStepFracY2;

    uint inkDensity, targetAlpha, maxMode, textured;
    uint color0, color1, paperStrength, paperInvert;

    int paperW, paperH, paperOffX, paperOffY;
    uint affineDuLo, affineDuHi, affineDvLo, affineDvHi;

    int gridOriginX, gridOriginY;
    uint tileW, tileH;
    uint gridCols, gridRows, slotStridePixels, tileMapOffset;

    uint tipMode, nonHq, maskEnabled, maskStrideWords;
    int maskBaseX, maskBaseY;
    uint maskWidthPx, maskHeightPx;
    uint colorMixFlags, colorMixFgColorBgr, colorMixSelfMixGainQ15, colorMixPad;
    uint paperFlags;
    int paperParam50, paperEmphMid, paperBcLo;
    int paperBcHi, paperBcOutLo, paperBcOutHi, paperBcSlope;
};
struct TileGridCell {
    int slot;
    int subL;
    int subT;
    int useCellOrigin;
    int origin0X;
    int origin0Y;
    int origin2X;
    int origin2Y;
    int subR;
    int subB;
    uint cellW;
    uint cellH;
};
Texture2D<uint> tip : register(t0);
Texture2D<uint> paper : register(t1);
StructuredBuffer<TileGridCell> tileMap : register(t2);
StructuredBuffer<uint> maskBuf : register(t3);
StructuredBuffer<uint4> colorMixTipState : register(t14);
RWStructuredBuffer<uint2> tilePool : register(u0);

uint mixColor(uint a, uint b, uint w) {
    uint3 ca = uint3(a & 255u, (a >> 8) & 255u, (a >> 16) & 255u);
    uint3 cb = uint3(b & 255u, (b >> 8) & 255u, (b >> 16) & 255u);
    uint3 c = (ca * (32768u - w) + cb * w + 16384u) >> 15;
    return c.x | (c.y << 8) | (c.z << 16);
}
int wrap(int n, int d) { int r = n % d; return r < 0 ? r + d : r; }
uint multiplyHigh(uint a, uint b) {
    uint p0 = (a & 65535u) * (b & 65535u);
    uint p1 = (a >> 16) * (b & 65535u);
    uint p2 = (a & 65535u) * (b >> 16);
    uint p3 = (a >> 16) * (b >> 16);
    uint middle = (p0 >> 16) + (p1 & 65535u) + (p2 & 65535u);
    return p3 + (p1 >> 16) + (p2 >> 16) + (middle >> 16);
}
uint2 multiplySigned(uint2 a, int b) {
    uint bits = asuint(b);
    return uint2(a.x * bits, multiplyHigh(a.x, bits) + a.y * bits - (b < 0 ? a.x : 0u));
}
uint2 addWide(uint2 a, uint2 b) {
    uint lo = a.x + b.x;
    return uint2(lo, a.y + b.y + (lo < a.x ? 1u : 0u));
}
uint2 subtractWide(uint2 a, uint2 b) {
    return uint2(a.x - b.x, a.y - b.y - (a.x < b.x ? 1u : 0u));
}
int2 paperCoordinate(uint2 pos) {
    int x = asint(pos.x + asuint(paperOffX));
    int y = asint(pos.y + asuint(paperOffY));
    uint2 du = uint2(affineDuLo, affineDuHi);
    uint2 dv = uint2(affineDvLo, affineDvHi);
    uint2 u = subtractWide(multiplySigned(du, x), multiplySigned(dv, y));
    uint2 v = addWide(multiplySigned(dv, x), multiplySigned(du, y));
    return int2(wrap(asint(u.y), paperW), wrap(asint(v.y), paperH));
}

[numthreads(8, 8, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= width || tid.y >= height) return;

    // Resolve destination VRAM tile slot before spending work if clipped out.
    int cx = clipX + int(tid.x);
    int cy = clipY + int(tid.y);
    if (maskEnabled != 0u) {
        int rmx = cx - maskBaseX;
        int rmy = cy - maskBaseY;
        if (rmx < 0 || rmy < 0 || uint(rmx) >= maskWidthPx || uint(rmy) >= maskHeightPx) return;
        uint byteIdx = uint(rmx) >> 3;
        uint word = maskBuf[uint(rmy) * maskStrideWords + (byteIdx >> 2)];
        uint maskByte = (word >> ((byteIdx & 3u) * 8u)) & 255u;
        if ((maskByte & (0x80u >> (uint(rmx) & 7u))) == 0u) return;
    }

    uint relX = uint(cx - gridOriginX);
    uint relY = uint(cy - gridOriginY);
    uint gx = relX / tileW;
    uint gy = relY / tileH;
    if (gx >= gridCols || gy >= gridRows) return;
    TileGridCell cell = tileMap[tileMapOffset + gy * gridCols + gx];
    if (cell.slot < 0) return;
    if (cell.useCellOrigin != 0 && (cx < cell.subL || cy < cell.subT || (cell.subR > cell.subL && (cx >= cell.subR || cy >= cell.subB)))) return;
    uint cW = cell.cellW != 0u ? cell.cellW : tileW;
    uint cH = cell.cellH != 0u ? cell.cellH : tileH;
    uint localX = relX - gx * tileW;
    uint localY = relY - gy * tileH;
    if (localX >= cW || localY >= cH) return;
    int slot = cell.slot;

    uint localTidX = cell.useCellOrigin != 0 ? uint(cx - cell.subL) : tid.x;
    uint localTidY = cell.useCellOrigin != 0 ? uint(cy - cell.subT) : tid.y;
    int2 o0 = cell.useCellOrigin != 0 ? int2(cell.origin0X, cell.origin0Y) : int2(origin0X, origin0Y);
    int2 o2 = cell.useCellOrigin != 0 ? int2(cell.origin2X, cell.origin2Y) : int2(origin2X, origin2Y);

    uint2 base0 = asuint(o0) + asuint(int2(rowStepX0, rowStepY0)) * localTidY +
                  uint2(multiplyHigh(rowStepFracX0, localTidY), multiplyHigh(rowStepFracY0, localTidY));
    uint2 base2 = asuint(o2) + asuint(int2(rowStepX2, rowStepY2)) * localTidY +
                  uint2(multiplyHigh(rowStepFracX2, localTidY), multiplyHigh(rowStepFracY2, localTidY));
    uint2 delta0 = asuint(int2(stepX0, stepY0));
    uint2 delta2 = asuint(int2(stepX2, stepY2));

    uint coverage = 0u;
    uint color = color0 & 0x00ffffffu;
    if (nonHq != 0u) {
        int2 xy = asint(base0 + delta0 * localTidX) >> 15;
        if (clampX) xy.x = clamp(xy.x, 0, int(tipW) - 1);
        if (clampY) xy.y = clamp(xy.y, 0, int(tipH) - 1);
        uint value = 0u;
        if (xy.x >= 0 && xy.y >= 0 && xy.x < int(tipW) && xy.y < int(tipH))
            value = tip.Load(int3(xy.x, xy.y, 0));
        uint a = value & 255u;
        if (!a) return;
        coverage = (a * inkDensity) / 255u;
        if (!coverage) return;
        if (tipMode == 0u) {
            uint g = (value >> 8) & 255u;
            color = mixColor(color0, color1, (g * 257u + 1u) >> 1);
        } else if (tipMode == 2u) {
            color = (value >> 8) & 0x00ffffffu;
        }
    } else {
        uint sum = 0u, count = 0u;
        uint acc0 = 0u, acc1 = 0u, acc2 = 0u;
        [unroll] for (uint j = 0u; j < 4u; ++j) {
            uint2 b = j < 2u ? base0 : base2;
            uint2 d = j < 2u ? delta0 : delta2;
            int2 xy = asint(b + d * (2u * localTidX + (j & 1u))) >> 15;
            if (clampX) xy.x = clamp(xy.x, 0, int(tipW) - 1);
            if (clampY) xy.y = clamp(xy.y, 0, int(tipH) - 1);
            uint value = 0u;
            if (xy.x >= 0 && xy.y >= 0 && xy.x < int(tipW) && xy.y < int(tipH))
                value = tip.Load(int3(xy.x, xy.y, 0));
            uint a = value & 255u;
            if (a) {
                sum += a;
                ++count;
                if (tipMode == 0u) {
                    acc0 += (value >> 8) & 255u;
                } else if (tipMode == 2u) {
                    acc0 += (value >> 8) & 255u;
                    acc1 += (value >> 16) & 255u;
                    acc2 += (value >> 24) & 255u;
                }
            }
        }
        coverage = (sum * inkDensity) / 1020u;
        if (!coverage) return;
        if (tipMode == 0u) {
            uint gray = count ? acc0 / count : 0u;
            color = mixColor(color0, color1, (gray * 257u + 1u) >> 1);
        } else if (tipMode == 2u) {
            uint cb = count ? acc0 / count : 0u;
            uint cg = count ? acc1 / count : 0u;
            uint cr = count ? acc2 / count : 0u;
            color = cb | (cg << 8) | (cr << 16);
        }
    }

    if (textured) {
        uint pg = ptSamplePaperAt(paper, uint2(asuint(cx), asuint(cy)), paperOffX, paperOffY,
                                  uint4(affineDuLo, affineDuHi, affineDvLo, affineDvHi), paperW, paperH, paperFlags);
        int pDens = ptComputeDensity(pg, paperInvert, paperStrength, paperFlags, paperEmphMid,
                                     paperBcLo, paperBcHi, paperBcOutLo, paperBcOutHi, paperBcSlope);
        coverage = ptApplyMode(coverage, pDens, paperStrength, paperFlags, paperParam50, paperEmphMid);
    }
    uint scaled = min(targetAlpha * coverage, 0x40000000u);
    uint alpha = scaled >> 15;
    if (!alpha) return;

    uint index = uint(slot) * slotStridePixels + localY * cW + localX;
    uint2 previous = tilePool[index];
    uint prior = previous.x & 0xFFFFu;
    uint colorMixMode = colorMixFlags & 3u;
    bool colorMixSelfMix = (colorMixMode != 0u) && ((colorMixFlags & 4u) != 0u);
    if (!colorMixSelfMix) {
        if (maxMode) {
            if (alpha <= prior) return;
            prior = alpha;
        } else if (!prior || alpha == 32768u) {
            prior = alpha;
        } else {
            if (prior < targetAlpha) prior += ((targetAlpha - prior) * coverage) >> 15;
            if (prior != alpha) color = mixColor(previous.y, color, scaled / prior);
        }
        tilePool[index] = uint2(prior, (previous.y & 0xff000000u) | (color & 0x00ffffffu));
    } else {
        uint4 tipInfo  = colorMixTipState[1];
        uint4 tipExtra = colorMixTipState[2];
        uint paintBgr  = (tipInfo.y != 0u) ? (tipInfo.x & 0x00FFFFFFu) : (colorMixFgColorBgr & 0x00FFFFFFu);
        uint tipOutA15 = (tipInfo.y != 0u) ? ((tipExtra.y >> 16) & 0xFFFFu) : 32768u;
        uint effCoverage = coverage;
        if (tipOutA15 < 32768u) {
            effCoverage = (coverage * tipOutA15 + 16384u) >> 15;
            scaled = min(targetAlpha * effCoverage, 0x40000000u);
            alpha  = scaled >> 15;
            if (alpha == 0u) return;
        }
        uint baseKnownBit = (tipInfo.z != 0u) ? 0x40000000u : 0u;
        uint dabBgr = applyColorMixTipTint8(color, colorMixFgColorBgr, paintBgr, (colorMixFlags & 8u) != 0u);
        uint oldPrior = prior;
        uint newPrior = oldPrior;
        uint outColor = dabBgr;
        if (maxMode) {
            newPrior = max(oldPrior, alpha);
            if (oldPrior != 0u) {
                uint effPrior = oldPrior;
                if (effPrior < targetAlpha) effPrior += ((targetAlpha - effPrior) * effCoverage) >> 15;
                uint w = min(32768u, scaled / max(effPrior, 1u));
                outColor = mixColorColorMix(previous.y, dabBgr, w);
            }
        } else if (oldPrior == 0u || alpha == 32768u) {
            newPrior = max(oldPrior, alpha);
        } else {
            if (newPrior < targetAlpha) newPrior += ((targetAlpha - newPrior) * effCoverage) >> 15;
            if (newPrior != alpha) outColor = mixColorColorMix(previous.y, dabBgr, scaled / newPrior);
        }
        tilePool[index] = uint2(newPrior & 0xFFFFu, 0x80000000u | baseKnownBit | (outColor & 0x00FFFFFFu));
    }
}
)HLSL";

inline constexpr char buildTipMip0ShaderText[] =
R"HLSL(
cbuffer MipCB : register(b0) {
    uint srcW, srcH, dstW, dstH;
    uint tipMode, pad0, pad1, pad2;
};
Texture2D<uint> srcTip : register(t0);
RWTexture2D<unorm float4> dstMip0 : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= dstW || tid.y >= dstH) return;
    uint val = srcTip.Load(int3(tid.x, tid.y, 0));
    float a = float(val & 255u) * (1.0 / 255.0);
    if (tipMode == 1u) {
        dstMip0[tid.xy] = float4(0.0, 0.0, 0.0, a);
    } else if (tipMode == 0u) {
        float g = float((val >> 8) & 255u) * (1.0 / 255.0);
        dstMip0[tid.xy] = float4(g * a, 0.0, 0.0, a);
    } else {
        float b = float((val >> 8) & 255u) * (1.0 / 255.0);
        float g = float((val >> 16) & 255u) * (1.0 / 255.0);
        float r = float((val >> 24) & 255u) * (1.0 / 255.0);
        dstMip0[tid.xy] = float4(b * a, g * a, r * a, a);
    }
}
)HLSL";

inline constexpr char downsampleTipMipHShaderText[] =
R"HLSL(
cbuffer MipCB : register(b0) {
    uint srcW, srcH, dstW, dstH;
    uint tipMode, wrapMode, pad1, pad2;
};
Texture2D<float4> srcMip : register(t0);
RWTexture2D<float4> dstMip : register(u0);

float lanczos3(float x) {
    float ax = abs(x);
    if (ax < 1e-5) return 1.0;
    if (ax >= 3.0) return 0.0;
    float pix = 3.14159265358979323846 * ax;
    float pix3 = pix * (1.0 / 3.0);
    return (sin(pix) / pix) * (sin(pix3) / pix3);
}

[numthreads(8, 8, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= dstW || tid.y >= dstH) return;
    float ratio = max(1.0, float(srcW) / float(dstW));
    float invRatio = 1.0 / ratio;
    float center = (float(tid.x) + 0.5) * ratio - 0.5;
    float radius = 3.0 * ratio;
    int xMin = int(floor(center - radius));
    int xMax = int(ceil(center + radius));
    int iSrcW = int(srcW);
    int maxX = iSrcW - 1;
    int sy = int(tid.y);
    float4 acc = float4(0.0, 0.0, 0.0, 0.0);
    float wSum = 0.0;
    for (int sx = xMin; sx <= xMax; ++sx) {
        float w = lanczos3((float(sx) - center) * invRatio);
        if (w != 0.0) {
            int cx = (wrapMode != 0u) ? ((sx % iSrcW + iSrcW) % iSrcW) : clamp(sx, 0, maxX);
            acc += srcMip.Load(int3(cx, sy, 0)) * w;
            wSum += w;
        }
    }
    dstMip[tid.xy] = (abs(wSum) > 1e-6) ? (acc / wSum) : float4(0.0, 0.0, 0.0, 0.0);
}
)HLSL";

inline constexpr char downsampleTipMipVShaderText[] =
R"HLSL(
cbuffer MipCB : register(b0) {
    uint srcW, srcH, dstW, dstH;
    uint tipMode, wrapMode, pad1, pad2;
};
Texture2D<float4> srcMip : register(t0);
RWTexture2D<unorm float4> dstMip : register(u0);

float lanczos3(float x) {
    float ax = abs(x);
    if (ax < 1e-5) return 1.0;
    if (ax >= 3.0) return 0.0;
    float pix = 3.14159265358979323846 * ax;
    float pix3 = pix * (1.0 / 3.0);
    return (sin(pix) / pix) * (sin(pix3) / pix3);
}

[numthreads(8, 8, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= dstW || tid.y >= dstH) return;
    float ratio = max(1.0, float(srcH) / float(dstH));
    float invRatio = 1.0 / ratio;
    float center = (float(tid.y) + 0.5) * ratio - 0.5;
    float radius = 3.0 * ratio;
    int yMin = int(floor(center - radius));
    int yMax = int(ceil(center + radius));
    int iSrcH = int(srcH);
    int maxY = iSrcH - 1;
    int sx = int(tid.x);
    float4 acc = float4(0.0, 0.0, 0.0, 0.0);
    float wSum = 0.0;
    for (int sy = yMin; sy <= yMax; ++sy) {
        float w = lanczos3((float(sy) - center) * invRatio);
        if (w != 0.0) {
            int cy = (wrapMode != 0u) ? ((sy % iSrcH + iSrcH) % iSrcH) : clamp(sy, 0, maxY);
            acc += srcMip.Load(int3(sx, cy, 0)) * w;
            wSum += w;
        }
    }
    float4 outVal = (abs(wSum) > 1e-6) ? (acc / wSum) : float4(0.0, 0.0, 0.0, 0.0);
    if (outVal.a > 1.0) {
        outVal *= (1.0 / outVal.a);
    }
    float a = saturate(outVal.a);
    float3 rgb = clamp(outVal.rgb, 0.0, a);
    dstMip[tid.xy] = float4(rgb, a);
}
)HLSL";

inline constexpr char accumulateDab2DMipShaderText[] =
R"HLSL(
cbuffer DabCB : register(b0) {
    int clipX, clipY;
    uint width, height;

    uint tipW, tipH, clampX, clampY;

    int origin0X, origin0Y, origin2X, origin2Y;
    int stepX0, stepY0, stepX2, stepY2;
    int rowStepX0, rowStepY0, rowStepX2, rowStepY2;
    uint rowStepFracX0, rowStepFracY0, rowStepFracX2, rowStepFracY2;

    uint inkDensity, targetAlpha, maxMode, textured;
    uint color0, color1, paperStrength, paperInvert;

    int paperW, paperH, paperOffX, paperOffY;
    uint affineDuLo, affineDuHi, affineDvLo, affineDvHi;

    int gridOriginX, gridOriginY;
    uint tileW, tileH;
    uint gridCols, gridRows, slotStridePixels, tileMapOffset;

    uint tipMode, nonHq, maskEnabled, maskStrideWords;
    int maskBaseX, maskBaseY;
    uint maskWidthPx, maskHeightPx;
    uint colorMixFlags, colorMixFgColorBgr, colorMixSelfMixGainQ15, colorMixPad;
    uint paperFlags;
    int paperParam50, paperEmphMid, paperBcLo;
    int paperBcHi, paperBcOutLo, paperBcOutHi, paperBcSlope;
};
struct TileGridCell {
    int slot;
    int subL;
    int subT;
    int useCellOrigin;
    int origin0X;
    int origin0Y;
    int origin2X;
    int origin2Y;
    int subR;
    int subB;
    uint cellW;
    uint cellH;
};
Texture2D<float4> tipMip : register(t0);
Texture2D<uint> paper : register(t1);
StructuredBuffer<TileGridCell> tileMap : register(t2);
StructuredBuffer<uint> maskBuf : register(t3);
Texture2D<float4> paperMip : register(t6);
StructuredBuffer<uint4> colorMixTipState : register(t14);
SamplerState linearClamp : register(s0);
SamplerState linearWrap : register(s1);
RWStructuredBuffer<uint2> tilePool : register(u0);

uint mixColor(uint a, uint b, uint w) {
    uint3 ca = uint3(a & 255u, (a >> 8) & 255u, (a >> 16) & 255u);
    uint3 cb = uint3(b & 255u, (b >> 8) & 255u, (b >> 16) & 255u);
    uint3 c = (ca * (32768u - w) + cb * w + 16384u) >> 15;
    return c.x | (c.y << 8) | (c.z << 16);
}
int wrap(int n, int d) { int r = n % d; return r < 0 ? r + d : r; }
uint multiplyHigh(uint a, uint b) {
    uint p0 = (a & 65535u) * (b & 65535u);
    uint p1 = (a >> 16) * (b & 65535u);
    uint p2 = (a & 65535u) * (b >> 16);
    uint p3 = (a >> 16) * (b >> 16);
    uint middle = (p0 >> 16) + (p1 & 65535u) + (p2 & 65535u);
    return p3 + (p1 >> 16) + (p2 >> 16) + (middle >> 16);
}
uint2 multiplySigned(uint2 a, int b) {
    uint bits = asuint(b);
    return uint2(a.x * bits, multiplyHigh(a.x, bits) + a.y * bits - (b < 0 ? a.x : 0u));
}
uint2 addWide(uint2 a, uint2 b) {
    uint lo = a.x + b.x;
    return uint2(lo, a.y + b.y + (lo < a.x ? 1u : 0u));
}
uint2 subtractWide(uint2 a, uint2 b) {
    return uint2(a.x - b.x, a.y - b.y - (a.x < b.x ? 1u : 0u));
}
int2 paperCoordinate(uint2 pos) {
    int x = asint(pos.x + asuint(paperOffX));
    int y = asint(pos.y + asuint(paperOffY));
    uint2 du = uint2(affineDuLo, affineDuHi);
    uint2 dv = uint2(affineDvLo, affineDvHi);
    uint2 u = subtractWide(multiplySigned(du, x), multiplySigned(dv, y));
    uint2 v = addWide(multiplySigned(dv, x), multiplySigned(du, y));
    return int2(wrap(asint(u.y), paperW), wrap(asint(v.y), paperH));
}
float4 sampleCatmullRom5(float2 tc, float2 invSize) {
    float2 pos = tc - 0.5;
    float2 tc1 = floor(pos);
    float2 f = pos - tc1;
    float2 f2 = f * f;
    float2 f3 = f2 * f;

    float2 w0 = f2 - 0.5 * (f3 + f);
    float2 w1 = 1.5 * f3 - 2.5 * f2 + 1.0;
    float2 w3 = 0.5 * (f3 - f2);
    float2 w2 = 1.0 - w0 - w1 - w3;

    float2 w12 = w1 + w2;
    float2 uv0 = (tc1 - 0.5) * invSize;
    float2 uv3 = (tc1 + 2.5) * invSize;
    float2 uv12 = (tc1 + 0.5 + w2 / w12) * invSize;

    float4 acc = float4(0.0, 0.0, 0.0, 0.0);
    acc += tipMip.SampleLevel(linearClamp, float2(uv12.x, uv0.y),  0.0) * (w12.x * w0.y);
    acc += tipMip.SampleLevel(linearClamp, float2(uv0.x,  uv12.y), 0.0) * (w0.x  * w12.y);
    acc += tipMip.SampleLevel(linearClamp, float2(uv12.x, uv12.y), 0.0) * (w12.x * w12.y);
    acc += tipMip.SampleLevel(linearClamp, float2(uv3.x,  uv12.y), 0.0) * (w3.x  * w12.y);
    acc += tipMip.SampleLevel(linearClamp, float2(uv12.x, uv3.y),  0.0) * (w12.x * w3.y);

    float wSum = w12.x * w12.y + (w0.x + w3.x) * w12.y + w12.x * (w0.y + w3.y);
    float4 res = acc / wSum;
    if (res.a > 1.0) {
        res *= (1.0 / res.a);
    }
    res.a = saturate(res.a);
    res.rgb = clamp(res.rgb, 0.0, res.a);
    return res;
}

[numthreads(8, 8, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= width || tid.y >= height) return;

    int cx = clipX + int(tid.x);
    int cy = clipY + int(tid.y);
    if (maskEnabled != 0u) {
        int rmx = cx - maskBaseX;
        int rmy = cy - maskBaseY;
        if (rmx < 0 || rmy < 0 || uint(rmx) >= maskWidthPx || uint(rmy) >= maskHeightPx) return;
        uint byteIdx = uint(rmx) >> 3;
        uint word = maskBuf[uint(rmy) * maskStrideWords + (byteIdx >> 2)];
        uint maskByte = (word >> ((byteIdx & 3u) * 8u)) & 255u;
        if ((maskByte & (0x80u >> (uint(rmx) & 7u))) == 0u) return;
    }

    uint relX = uint(cx - gridOriginX);
    uint relY = uint(cy - gridOriginY);
    uint gx = relX / tileW;
    uint gy = relY / tileH;
    if (gx >= gridCols || gy >= gridRows) return;
    TileGridCell cell = tileMap[tileMapOffset + gy * gridCols + gx];
    if (cell.slot < 0) return;
    if (cell.useCellOrigin != 0 && (cx < cell.subL || cy < cell.subT || (cell.subR > cell.subL && (cx >= cell.subR || cy >= cell.subB)))) return;
    uint cW = cell.cellW != 0u ? cell.cellW : tileW;
    uint cH = cell.cellH != 0u ? cell.cellH : tileH;
    uint localX = relX - gx * tileW;
    uint localY = relY - gy * tileH;
    if (localX >= cW || localY >= cH) return;
    int slot = cell.slot;

    uint localTidX = cell.useCellOrigin != 0 ? uint(cx - cell.subL) : tid.x;
    uint localTidY = cell.useCellOrigin != 0 ? uint(cy - cell.subT) : tid.y;
    int2 o0 = cell.useCellOrigin != 0 ? int2(cell.origin0X, cell.origin0Y) : int2(origin0X, origin0Y);
    int2 o2 = cell.useCellOrigin != 0 ? int2(cell.origin2X, cell.origin2Y) : int2(origin2X, origin2Y);

    uint2 base0 = asuint(o0) + asuint(int2(rowStepX0, rowStepY0)) * localTidY +
                  uint2(multiplyHigh(rowStepFracX0, localTidY), multiplyHigh(rowStepFracY0, localTidY));
    uint2 base2 = asuint(o2) + asuint(int2(rowStepX2, rowStepY2)) * localTidY +
                  uint2(multiplyHigh(rowStepFracX2, localTidY), multiplyHigh(rowStepFracY2, localTidY));
    uint2 delta0 = asuint(int2(stepX0, stepY0));
    uint2 delta2 = asuint(int2(stepX2, stepY2));

    float2 p0 = float2(asint(base0 + delta0 * (2u * localTidX)));
    float2 p1 = float2(asint(base0 + delta0 * (2u * localTidX + 1u)));
    float2 p2 = float2(asint(base2 + delta2 * (2u * localTidX)));
    float2 p3 = float2(asint(base2 + delta2 * (2u * localTidX + 1u)));

    float2 stepPxX = float2(float(stepX0) * 2.0, float(stepY0) * 2.0) * (1.0 / 32768.0);
    float2 stepPxY = float2(float(rowStepX0), float(rowStepY0)) * (1.0 / 32768.0);
    // Align to exact output pixel center in tip texel coordinates (texel k center == k + 0.5).
    float2 texCoord = (p0 + p1 + p2 + p3) * (0.25 / 32768.0) + 0.25 * (stepPxX + stepPxY);

    if ((!clampX && (texCoord.x < 0.0 || texCoord.x >= float(tipW))) ||
        (!clampY && (texCoord.y < 0.0 || texCoord.y >= float(tipH)))) {
        return;
    }

    uint mode = tipMode & 3u;
    bool crisp = (tipMode & 0x100u) != 0u;
    float rho = max(length(stepPxX), length(stepPxY));
    float2 invTipSize = float2(1.0 / float(tipW), 1.0 / float(tipH));
    float4 m;
    if (crisp && rho <= 1.25) {
        m = sampleCatmullRom5(texCoord, invTipSize);
    } else {
        float lod = crisp ? max(0.0, log2(max(rho, 1.0)) - 0.30)
                          : max(0.0, log2(max(rho, 1.0)));
        m = tipMip.SampleLevel(linearClamp, texCoord * invTipSize, lod);
    }
    if (m.a <= 1e-4) return;

    uint coverage = min(32768u, uint(m.a * float(inkDensity) + 0.5));
    if (!coverage) return;

    uint color = color0 & 0x00ffffffu;
    if (mode == 0u) {
        float gNorm = saturate(m.r / max(m.a, 1e-5));
        uint gray = uint(gNorm * 255.0 + 0.5);
        color = mixColor(color0, color1, (gray * 257u + 1u) >> 1);
    } else if (mode == 2u) {
        float invA = 1.0 / max(m.a, 1e-5);
        uint cb = uint(saturate(m.r * invA) * 255.0 + 0.5);
        uint cg = uint(saturate(m.g * invA) * 255.0 + 0.5);
        uint cr = uint(saturate(m.b * invA) * 255.0 + 0.5);
        color = cb | (cg << 8) | (cr << 16);
    }

    if (textured) {
        uint pg = 0u;
        if ((tipMode & 0x200u) != 0u) {
            int px = asint(asuint(cx) + asuint(paperOffX));
            int py = asint(asuint(cy) + asuint(paperOffY));
            uint2 du = uint2(affineDuLo, affineDuHi);
            uint2 dv = uint2(affineDvLo, affineDvHi);
            uint2 uu = subtractWide(multiplySigned(du, px), multiplySigned(dv, py));
            uint2 vv = addWide(multiplySigned(dv, px), multiplySigned(du, py));
            float uTex = float(wrap(asint(uu.y), paperW)) + float(uu.x) * (1.0 / 4294967296.0) + 0.5;
            float vTex = float(wrap(asint(vv.y), paperH)) + float(vv.x) * (1.0 / 4294967296.0) + 0.5;
            float duF = float(asint(affineDuHi)) + float(affineDuLo) * (1.0 / 4294967296.0);
            float dvF = float(asint(affineDvHi)) + float(affineDvLo) * (1.0 / 4294967296.0);
            float paperRho = length(float2(duF, dvF));
            float paperLod = max(0.0, log2(max(paperRho, 1.0)) - 0.25);
            float pVal = paperMip.SampleLevel(linearWrap, float2(uTex / float(paperW), vTex / float(paperH)), paperLod).a;
            pg = uint(saturate(pVal) * 255.0 + 0.5);
        } else {
            pg = ptSamplePaperAt(paper, uint2(asuint(cx), asuint(cy)), paperOffX, paperOffY,
                                 uint4(affineDuLo, affineDuHi, affineDvLo, affineDvHi), paperW, paperH, paperFlags);
        }
        int pDens = ptComputeDensity(pg, paperInvert, paperStrength, paperFlags, paperEmphMid,
                                     paperBcLo, paperBcHi, paperBcOutLo, paperBcOutHi, paperBcSlope);
        coverage = ptApplyMode(coverage, pDens, paperStrength, paperFlags, paperParam50, paperEmphMid);
    }
    uint scaled = min(targetAlpha * coverage, 0x40000000u);
    uint alpha = scaled >> 15;
    if (!alpha) return;

    uint index = uint(slot) * slotStridePixels + localY * cW + localX;
    uint2 previous = tilePool[index];
    uint prior = previous.x & 0xFFFFu;
    uint colorMixMode = colorMixFlags & 3u;
    bool colorMixSelfMix = (colorMixMode != 0u) && ((colorMixFlags & 4u) != 0u);
    if (!colorMixSelfMix) {
        if (maxMode) {
            if (alpha <= prior) return;
            prior = alpha;
        } else if (!prior || alpha == 32768u) {
            prior = alpha;
        } else {
            if (prior < targetAlpha) prior += ((targetAlpha - prior) * coverage) >> 15;
            if (prior != alpha) color = mixColor(previous.y, color, scaled / prior);
        }
        tilePool[index] = uint2(prior, (previous.y & 0xff000000u) | (color & 0x00ffffffu));
    } else {
        uint4 tipInfo  = colorMixTipState[1];
        uint4 tipExtra = colorMixTipState[2];
        uint paintBgr  = (tipInfo.y != 0u) ? (tipInfo.x & 0x00FFFFFFu) : (colorMixFgColorBgr & 0x00FFFFFFu);
        uint tipOutA15 = (tipInfo.y != 0u) ? ((tipExtra.y >> 16) & 0xFFFFu) : 32768u;
        uint effCoverage = coverage;
        if (tipOutA15 < 32768u) {
            effCoverage = (coverage * tipOutA15 + 16384u) >> 15;
            scaled = min(targetAlpha * effCoverage, 0x40000000u);
            alpha  = scaled >> 15;
            if (alpha == 0u) return;
        }
        uint baseKnownBit = (tipInfo.z != 0u) ? 0x40000000u : 0u;
        uint dabBgr = applyColorMixTipTint8(color, colorMixFgColorBgr, paintBgr, (colorMixFlags & 8u) != 0u);
        uint oldPrior = prior;
        uint newPrior = oldPrior;
        uint outColor = dabBgr;
        if (maxMode) {
            newPrior = max(oldPrior, alpha);
            if (oldPrior != 0u) {
                uint effPrior = oldPrior;
)HLSL"
R"HLSL(                if (effPrior < targetAlpha) effPrior += ((targetAlpha - effPrior) * effCoverage) >> 15;
                uint w = min(32768u, scaled / max(effPrior, 1u));
                outColor = mixColorColorMix(previous.y, dabBgr, w);
            }
        } else if (oldPrior == 0u || alpha == 32768u) {
            newPrior = max(oldPrior, alpha);
        } else {
            if (newPrior < targetAlpha) newPrior += ((targetAlpha - newPrior) * effCoverage) >> 15;
            if (newPrior != alpha) outColor = mixColorColorMix(previous.y, dabBgr, scaled / newPrior);
        }
        tilePool[index] = uint2(newPrior & 0xFFFFu, 0x80000000u | baseKnownBit | (outColor & 0x00FFFFFFu));
    }
}
)HLSL";

inline constexpr char clearWetTileShaderText[] =
R"HLSL(
cbuffer ClearCB : register(b0) {
    uint slotBasePixel;
    uint pixelCount;
    uint pad0;
    uint pad1;
};
RWStructuredBuffer<uint3> wetTilePool : register(u0);

[numthreads(256, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= pixelCount) return;
    wetTilePool[slotBasePixel + tid.x] = uint3(0u, 0u, 0u);
}
)HLSL";

inline constexpr char naturalMediaHlslHelpers[] =
R"HLSL(
float3 nmSrgbToLin(float3 c) {
    c = saturate(c);
    float3 lo = c / 12.92f;
    float3 hi = pow(max((c + 0.055f) / 1.055f, 1e-6f), 2.4f);
    return (c <= 0.04045f) ? lo : hi;
}
float3 nmLinToSrgb(float3 c) {
    c = saturate(c);
    float3 lo = c * 12.92f;
    float3 hi = 1.055f * pow(max(c, 1e-7f), 1.0f / 2.4f) - 0.055f;
    return (c <= 0.0031308f) ? lo : hi;
}
float3 nmLinRgbToOklab(float3 rgb) {
    float l = max(0.4122214708f * rgb.x + 0.5363325363f * rgb.y + 0.0514459929f * rgb.z, 0.0f);
    float m = max(0.2119034982f * rgb.x + 0.6806995451f * rgb.y + 0.1073969566f * rgb.z, 0.0f);
    float s = max(0.0883024619f * rgb.x + 0.2817188376f * rgb.y + 0.6299787005f * rgb.z, 0.0f);
    float l_ = (l > 1e-12f) ? pow(max(l, 1e-12f), 1.0f / 3.0f) : 0.0f;
    float m_ = (m > 1e-12f) ? pow(max(m, 1e-12f), 1.0f / 3.0f) : 0.0f;
    float s_ = (s > 1e-12f) ? pow(max(s, 1e-12f), 1.0f / 3.0f) : 0.0f;
    return float3(
        0.2104542553f * l_ + 0.7936177850f * m_ - 0.0040720468f * s_,
        1.9779984951f * l_ - 2.4285922050f * m_ + 0.4505937099f * s_,
        0.0259040371f * l_ + 0.7827717662f * m_ - 0.8086757660f * s_);
}
float3 nmOklabToLinRgb(float3 lab) {
    float l_ = lab.x + 0.3963377774f * lab.y + 0.2158037573f * lab.z;
    float m_ = lab.x - 0.1055613458f * lab.y - 0.0638541728f * lab.z;
    float s_ = lab.x - 0.0894841775f * lab.y - 1.2914855480f * lab.z;
    float l = l_ * l_ * l_;
    float m = m_ * m_ * m_;
    float s = s_ * s_ * s_;
    return float3(
         4.0767416621f * l - 3.3077115913f * m + 0.2309699292f * s,
        -1.2684380046f * l + 2.6097574011f * m - 0.3413193965f * s,
        -0.0041960863f * l - 0.7034186147f * m + 1.7076147010f * s);
}
float3 nmOklabOpticalMixLin(uint3 rgbA, uint3 rgbB, uint wA, uint wB) {
    if (all(rgbA == rgbB) || wB == 0u) return nmSrgbToLin(float3(rgbA) * (1.0f / 65535.0f));
    if (wA == 0u) return nmSrgbToLin(float3(rgbB) * (1.0f / 65535.0f));
    float denom = max(float(wA) + float(wB), 1.0f);
    float t = saturate(float(wB) / denom);
    float3 labA = nmLinRgbToOklab(nmSrgbToLin(float3(rgbA) * (1.0f / 65535.0f)));
    float3 labB = nmLinRgbToOklab(nmSrgbToLin(float3(rgbB) * (1.0f / 65535.0f)));
    float3 labMix = lerp(labA, labB, t);
    float midW = 4.0f * t * (1.0f - t);
    float yelA = max(0.0f, labA.z) * saturate((0.06f - labA.y) * 8.0f);
    float bluA = max(0.0f, -labA.z) * saturate((0.12f - labA.y) * 5.0f);
    float yelB = max(0.0f, labB.z) * saturate((0.06f - labB.y) * 8.0f);
    float bluB = max(0.0f, -labB.z) * saturate((0.12f - labB.y) * 5.0f);
    float byOpp = saturate((yelA * bluB + bluA * yelB) * 18.0f);
    labMix.y -= 0.135f * midW * byOpp;
    labMix.z += 0.115f * midW * byOpp;
    return nmOklabToLinRgb(labMix);
}
uint3 nmLinToRgb16(float3 lin) {
    return uint3(clamp(round(saturate(nmLinToSrgb(lin)) * 65535.0f), 0.0f, 65535.0f));
}
uint3 nmOklabOpticalMix16(uint3 rgbA, uint3 rgbB, uint wA, uint wB) {
    if (all(rgbA == rgbB) || wB == 0u) return rgbA;
    if (wA == 0u) return rgbB;
    return nmLinToRgb16(nmOklabOpticalMixLin(rgbA, rgbB, wA, wB));
}
uint3 nmApplyWetEdgeAndGranulationLin(float3 lin, uint rawCoverage, uint textured, uint paperPg255) {
    float covN = saturate(float(rawCoverage) * (1.0f / 32768.0f));
    float edgePool = 4.0f * covN * (1.0f - covN);
    float edgeDarken = 1.0f - 0.18f * edgePool;
    float valley = saturate(float(paperPg255) * (1.0f / 255.0f));
    float granFactor = (textured != 0u) ? (1.06f - 0.24f * valley) : 1.0f;
    return nmLinToRgb16(lin * (edgeDarken * granFactor));
}
uint3 nmApplyWetEdgeAndGranulation(uint3 rgb16, uint rawCoverage, uint textured, uint paperPg255) {
    return nmApplyWetEdgeAndGranulationLin(nmSrgbToLin(float3(rgb16) * (1.0f / 65535.0f)), rawCoverage, textured, paperPg255);
}
// Exact ColorMix pigment modulation Vivid (1) & Deep (2) ink modulation in normalized sRGB [0, 1].
// Bypassed strictly when mode != 1u && mode != 2u (0-LSB bit-exact native path preserved).
uint3 nmApplyColorMixPaintMode16(uint3 paintRgb16, uint3 canvasRgb16, uint canvasA16, uint mode) {
    if ((mode != 1u && mode != 2u) || canvasA16 == 0u) return paintRgb16;
    float3 p = saturate(float3(paintRgb16) * (1.0f / 65535.0f));
    float3 c = saturate(float3(canvasRgb16) * (1.0f / 65535.0f));
    float ac = saturate(float(canvasA16) * (1.0f / 65535.0f));
    float vc = max(c.x, max(c.y, c.z));
    float pMax = p.x;
    float cDom = c.x;
    if (p.y > pMax) { pMax = p.y; cDom = c.y; }
    if (p.z > pMax) { cDom = c.z; }
    float cHatDom = (vc > 0.0f) ? (cDom / vc) : 1.0f;
    float d = saturate(1.0f - cHatDom);
    float t = saturate(d + (1.0f - ac));
    float denom = (mode == 1u) ? max(vc, 1.0f / 16384.0f) : 1.0f;
    float3 m = 0.75f * c + (c * p) * (0.25f / denom);
    float3 res = saturate(m + t * (p - m));
    return uint3(clamp(round(res * 65535.0f), 0.0f, 65535.0f));
}
)HLSL";

inline constexpr char accumulateWetM3ShaderPart1[] =
R"HLSL(
cbuffer WetM3CB : register(b0) {
    int clipX, clipY;
    uint width, height;

    uint tipW, tipH, clampX, clampY;

    int origin0X, origin0Y, origin2X, origin2Y;
    int stepX0, stepY0, stepX2, stepY2;
    int rowStepX0, rowStepY0, rowStepX2, rowStepY2;
    uint rowStepFracX0, rowStepFracY0, rowStepFracX2, rowStepFracY2;

    uint inkDensity, paintAlpha, textured, paperStrength;
    uint brushR, brushG, brushB, paperInvert;

    int paperW, paperH, paperOffX, paperOffY;
    uint affineDuLo, affineDuHi, affineDvLo, affineDvHi;

    int gridOriginX, gridOriginY;
    uint tileW, tileH;
    uint gridCols, gridRows, slotStridePixels, tileMapOffset;

    uint nonHq, maskEnabled, maskStrideWords, perceptualMode;
    int maskBaseX, maskBaseY;
    uint maskWidthPx, maskHeightPx;

    uint perceptualBrightness, samplerEnabled, samplerPerceptual, samplerBrightness;
    uint hasStrokeMask, strokeMaskAccum, brushPercep0, brushPercep1;
    uint brushPercep2, pickupOnly, naturalMediaMode, colorMixPaintMode;
    uint colorMixFgColorBgr, colorMixCarryRG, colorMixCarryBW, colorMixExtraFlags;
    uint paperFlags;
    int paperParam50, paperEmphMid, paperBcLo;
    int paperBcHi, paperBcOutLo, paperBcOutHi, paperBcSlope;
};
struct TileGridCell {
    int slot;
    int subL;
    int subT;
    int useCellOrigin;
    int origin0X;
    int origin0Y;
    int origin2X;
    int origin2Y;
    int subR;
    int subB;
    uint cellW;
    uint cellH;
};
Texture2D<uint> tip : register(t0);
Texture2D<uint> paper : register(t1);
StructuredBuffer<TileGridCell> tileMap : register(t2);
StructuredBuffer<uint> maskBuf : register(t3);
StructuredBuffer<uint> perceptualLut : register(t4);
RWStructuredBuffer<uint3> wetTilePool : register(u0);
RWStructuredBuffer<uint> samplerAccum : register(u1);

groupshared uint gsA[64];
groupshared uint gsCnt[64];
groupshared uint2 gsR[64];
groupshared uint2 gsG[64];
groupshared uint2 gsB[64];

int wrap(int n, int d) { int r = n % d; return r < 0 ? r + d : r; }
uint multiplyHigh(uint a, uint b) {
    uint p0 = (a & 65535u) * (b & 65535u);
    uint p1 = (a >> 16) * (b & 65535u);
    uint p2 = (a & 65535u) * (b >> 16);
    uint p3 = (a >> 16) * (b >> 16);
    uint middle = (p0 >> 16) + (p1 & 65535u) + (p2 & 65535u);
    return p3 + (p1 >> 16) + (p2 >> 16) + (middle >> 16);
}
uint2 multiplySigned(uint2 a, int b) {
    uint bits = asuint(b);
    return uint2(a.x * bits, multiplyHigh(a.x, bits) + a.y * bits - (b < 0 ? a.x : 0u));
}
uint2 addWide(uint2 a, uint2 b) {
    uint lo = a.x + b.x;
    return uint2(lo, a.y + b.y + (lo < a.x ? 1u : 0u));
}
uint2 subtractWide(uint2 a, uint2 b) {
    return uint2(a.x - b.x, a.y - b.y - (a.x < b.x ? 1u : 0u));
}
int2 paperCoordinate(uint2 pos) {
    int x = asint(pos.x + asuint(paperOffX));
    int y = asint(pos.y + asuint(paperOffY));
    uint2 du = uint2(affineDuLo, affineDuHi);
    uint2 dv = uint2(affineDvLo, affineDvHi);
    uint2 u = subtractWide(multiplySigned(du, x), multiplySigned(dv, y));
    uint2 v = addWide(multiplySigned(dv, x), multiplySigned(du, y));
    return int2(wrap(asint(u.y), paperW), wrap(asint(v.y), paperH));
}

uint readPerceptualLut(uint tableIdx, uint entryIdx) {
    uint w = perceptualLut[tableIdx * 16385u + (entryIdx >> 1)];
    return (entryIdx & 1u) != 0u ? (w >> 16) : (w & 0xFFFFu);
}

uint3 perceptualFwd(uint r16, uint g16, uint b16, uint brightness) {
    uint bi = min(brightness, 4u);
    uint t0 = readPerceptualLut(bi, (r16 + (r16 & 1u)) >> 1);
    uint t1 = readPerceptualLut(bi, (g16 + (g16 & 1u)) >> 1);
    uint t2 = readPerceptualLut(bi, (b16 + (b16 & 1u)) >> 1);

    // fwdMat entries are all positive [581..28605]; max sum <= 32773*32768 + 16384 < 2^31.
    uint c0 = min((10287u * t0 + 20957u * t1 +  1525u * t2 + 16384u) >> 15, 32768u);
    uint c1 = min(( 5089u * t0 + 24837u * t1 +  2842u * t2 + 16384u) >> 15, 32768u);
    uint c2 = min((  581u * t0 +  3587u * t1 + 28605u * t2 + 16384u) >> 15, 32768u);

    uint o0 = (readPerceptualLut(5u, c0) * 65535u + 16384u) >> 15;
    uint o1 = (readPerceptualLut(5u, c1) * 65535u + 16384u) >> 15;
    uint o2 = (readPerceptualLut(5u, c2) * 65535u + 16384u) >> 15;
    return uint3(o0, o1, o2);
}

// Exact overflow-free 64-bit Q15 row multiply + div-trunc-32768 + clamp [0, 32768]
// using exact Euclidean split M = hi*32768 + lo (0 <= lo <= 32767).
uint invMatRowClamp(int hi0, int hi1, int hi2, uint lo0, uint lo1, uint lo2, uint t0, uint t1, uint t2) {
    int sumHi = hi0 * int(t0) + hi1 * int(t1) + hi2 * int(t2);
    uint sumLo = lo0 * t0 + lo1 * t1 + lo2 * t2 + 16384u;
    int q = sumHi + int(sumLo >> 15);
    return uint(clamp(q, 0, 32768));
}

uint3 perceptualInv(uint c0, uint c1, uint c2, uint brightness) {
    uint bi = min(brightness, 4u);
    uint t0 = readPerceptualLut(6u, (c0 + (c0 & 1u)) >> 1);
    uint t1 = readPerceptualLut(6u, (c1 + (c1 & 1u)) >> 1);
    uint t2 = readPerceptualLut(6u, (c2 + (c2 & 1u)) >> 1);

    // invMat col-major: {179316, -36854, 981, -152104, 75122, -6332, 5555, -5499, 38114}
    uint k0 = invMatRowClamp( 5, -5,  0, 15476u, 11736u,  5555u, t0, t1, t2);
    uint k1 = invMatRowClamp(-2,  2, -1, 28682u,  9586u, 27269u, t0, t1, t2);
    uint k2 = invMatRowClamp( 0, -1,  1,   981u, 26436u,  5346u, t0, t1, t2);

    uint tbl = 7u + bi;
    uint oR = (readPerceptualLut(tbl, k0) * 65535u + 16384u) >> 15;
    uint oG = (readPerceptualLut(tbl, k1) * 65535u + 16384u) >> 15;
    uint oB = (readPerceptualLut(tbl, k2) * 65535u + 16384u) >> 15;
    return uint3(oR, oG, oB);
}

void atomicAdd64(uint idxLo, uint idxHi, uint2 val) {
    if (val.x == 0u && val.y == 0u) return;
    uint prev = 0u;
    if (val.x != 0u) {
        InterlockedAdd(samplerAccum[idxLo], val.x, prev);
    }
    uint carry = (val.x != 0u && (prev + val.x) < prev) ? 1u : 0u;
    uint hiAdd = val.y + carry;
    if (hiAdd != 0u) {
        InterlockedAdd(samplerAccum[idxHi], hiAdd);
    }
}

[numthreads(8, 8, 1)]
void main(uint3 tid : SV_DispatchThreadID, uint gi : SV_GroupIndex) {
    uint myCnt = 0u;
    uint myA = 0u;
    uint myR = 0u;
    uint myG = 0u;
    uint myB = 0u;

    bool active = (tid.x < width && tid.y < height);
    int cx = clipX + int(tid.x);
    int cy = clipY + int(tid.y);

    if (active && maskEnabled != 0u) {
        int rmx = cx - maskBaseX;
        int rmy = cy - maskBaseY;
        if (rmx < 0 || rmy < 0 || uint(rmx) >= maskWidthPx || uint(rmy) >= maskHeightPx) {
            active = false;
        } else {
            uint byteIdx = uint(rmx) >> 3;
            uint word = maskBuf[uint(rmy) * maskStrideWords + (byteIdx >> 2)];
            uint maskByte = (word >> ((byteIdx & 3u) * 8u)) & 255u;
            if ((maskByte & (0x80u >> (uint(rmx) & 7u))) == 0u) {
                active = false;
            }
        }
    }

    uint relX = 0u, relY = 0u, gx = 0u, gy = 0u;
    TileGridCell cell = (TileGridCell)0;
    if (active) {
        relX = uint(cx - gridOriginX);
        relY = uint(cy - gridOriginY);
        gx = relX / tileW;
        gy = relY / tileH;
        if (gx >= gridCols || gy >= gridRows) {
            active = false;
        } else {
            cell = tileMap[tileMapOffset + gy * gridCols + gx];
            uint cW = cell.cellW != 0u ? cell.cellW : tileW;
            uint cH = cell.cellH != 0u ? cell.cellH : tileH;
            uint lX = relX - gx * tileW;
            uint lY = relY - gy * tileH;
            if (cell.slot < 0 || lX >= cW || lY >= cH ||
                (cell.useCellOrigin != 0 && (cx < cell.subL || cy < cell.subT || (cell.subR > cell.subL && (cx >= cell.subR || cy >= cell.subB))))) {
                active = false;
            }
        }
    }

    if (active) {
        uint localTidX = cell.useCellOrigin != 0 ? uint(cx - cell.subL) : tid.x;
        uint localTidY = cell.useCellOrigin != 0 ? uint(cy - cell.subT) : tid.y;
        int2 o0 = cell.useCellOrigin != 0 ? int2(cell.origin0X, cell.origin0Y) : int2(origin0X, origin0Y);
        int2 o2 = cell.useCellOrigin != 0 ? int2(cell.origin2X, cell.origin2Y) : int2(origin2X, origin2Y);

        uint2 base0 = asuint(o0) + asuint(int2(rowStepX0, rowStepY0)) * localTidY +
                      uint2(multiplyHigh(rowStepFracX0, localTidY), multiplyHigh(rowStepFracY0, localTidY));
        uint2 base2 = asuint(o2) + asuint(int2(rowStepX2, rowStepY2)) * localTidY +
                      uint2(multiplyHigh(rowStepFracX2, localTidY), multiplyHigh(rowStepFracY2, localTidY));
        uint2 delta0 = asuint(int2(stepX0, stepY0));
        uint2 delta2 = asuint(int2(stepX2, stepY2));

        uint coverage = 0u;
        if (nonHq != 0u) {
            int2 xy = asint(base0 + delta0 * localTidX) >> 15;
            if (clampX) xy.x = clamp(xy.x, 0, int(tipW) - 1);
            if (clampY) xy.y = clamp(xy.y, 0, int(tipH) - 1);
            uint a = 0u;
            if (xy.x >= 0 && xy.y >= 0 && xy.x < int(tipW) && xy.y < int(tipH))
                a = tip.Load(int3(xy.x, xy.y, 0)) & 255u;
            if (a != 0u) coverage = (a * inkDensity) / 255u;
        } else {
            uint sum = 0u;
            [unroll] for (uint j = 0u; j < 4u; ++j) {
                uint2 b = j < 2u ? base0 : base2;
                uint2 d = j < 2u ? delta0 : delta2;
                int2 xy = asint(b + d * (2u * localTidX + (j & 1u))) >> 15;
                if (clampX) xy.x = clamp(xy.x, 0, int(tipW) - 1);
                if (clampY) xy.y = clamp(xy.y, 0, int(tipH) - 1);
                if (xy.x >= 0 && xy.y >= 0 && xy.x < int(tipW) && xy.y < int(tipH))
                    sum += tip.Load(int3(xy.x, xy.y, 0)) & 255u;
            }
            coverage = (sum * inkDensity) / 1020u;
        }

        uint rawCoverage = coverage;
        uint paperPg255 = 128u;
        if (coverage != 0u && textured != 0u && pickupOnly == 0u) {
            uint pg = ptSamplePaperAt(paper, uint2(asuint(cx), asuint(cy)), paperOffX, paperOffY,
                                      uint4(affineDuLo, affineDuHi, affineDvLo, affineDvHi), paperW, paperH, paperFlags);
            paperPg255 = (paperInvert != 0u) ? (255u - pg) : pg;
            int pDens = ptComputeDensity(pg, paperInvert, paperStrength, paperFlags, paperEmphMid,
                                         paperBcLo, paperBcHi, paperBcOutLo, paperBcOutHi, paperBcSlope);
            coverage = ptApplyMode(coverage, pDens, paperStrength, paperFlags, paperParam50, paperEmphMid);
        }
)HLSL";

inline constexpr char accumulateWetM3ShaderPart2[] =
R"HLSL(
        if (coverage != 0u) {
            uint cW = cell.cellW != 0u ? cell.cellW : tileW;
            uint localX = relX - gx * tileW;
            uint localY = relY - gy * tileH;
            uint index = uint(cell.slot) * slotStridePixels + localY * cW + localX;
            uint3 prev = wetTilePool[index];
            uint dstA = prev.x & 0xFFFFu;
            uint dstMask = prev.x >> 16;
            uint dstB = prev.y & 0xFFFFu;
            uint dstG = prev.y >> 16;
            uint dstR = prev.z & 0xFFFFu;
            uint dstX = prev.z >> 16;

            // 1. Pre-blend sampler accumulation (matches SamplerAccum_16b 0x26ccf70).
            uint3 pDstSamp = uint3(0u, 0u, 0u);
            bool hasPDstSamp = false;
            if (samplerEnabled != 0u) {
                myCnt = 1u;
                if (dstA != 0u) {
                    myA = dstA;
                    if (samplerPerceptual == 1u) {
                        pDstSamp = perceptualFwd(dstR, dstG, dstB, samplerBrightness);
                        hasPDstSamp = true;
                        myR = pDstSamp.x * dstA;
                        myG = pDstSamp.y * dstA;
                        myB = pDstSamp.z * dstA;
                    } else {
                        myR = dstR * dstA;
                        myG = dstG * dstA;
                        myB = dstB * dstA;
                    }
                }
            }

            // 2. Mode M3 16-bit alpha + color blend (matches MixMode3_RGBA 0x26f56f0).
            //    When pickupOnly != 0 (ctx+0x26c != 0, Ctx26c_Handler 0x27b7cc0 / 0x201b090),
            //    only accumulate live 16-bit canvas pixels into ctx+0x20 without writing wetTilePool.
            if (pickupOnly == 0u) {
            uint covPaint = coverage * paintAlpha;
            uint newA = (covPaint + (32768u - coverage) * dstA + 16384u) >> 15;
            uint effBrushR = brushR;
            uint effBrushG = brushG;
            uint effBrushB = brushB;
            bool colorMixPrecomputed = (colorMixPaintMode != 0u) && ((colorMixExtraFlags & 4u) != 0u);
            if (colorMixPaintMode != 0u && !colorMixPrecomputed && dstA != 0u) {
                bool hasFg = (colorMixExtraFlags & 2u) != 0u;
                uint3 pureFg = hasFg
                    ? uint3(((colorMixFgColorBgr >> 16) & 255u) * 257u,
                            ((colorMixFgColorBgr >> 8) & 255u) * 257u,
                            (colorMixFgColorBgr & 255u) * 257u)
                    : uint3(brushR, brushG, brushB);
                uint3 mRgb = nmApplyColorMixPaintMode16(pureFg, uint3(dstR, dstG, dstB), dstA, colorMixPaintMode);
                effBrushR = mRgb.x; effBrushG = mRgb.y; effBrushB = mRgb.z;
            }
            uint newR = effBrushR;
            uint newG = effBrushG;
            uint newB = effBrushB;
            bool hasNmLin = false;
            float3 nmLin = float3(0.0f, 0.0f, 0.0f);
            if (dstA != 0u) {
                uint denom = (covPaint >> 15) + dstA;
                uint wDst = (dstA << 15) / denom;
                uint wSrc = 32768u - wDst;
                if ((naturalMediaMode & 1u) != 0u) {
                    if ((naturalMediaMode & 2u) != 0u) {
                        nmLin = nmOklabOpticalMixLin(uint3(dstR, dstG, dstB), uint3(effBrushR, effBrushG, effBrushB), wDst, wSrc);
                        hasNmLin = true;
                    } else {
                        uint3 outRGB = nmOklabOpticalMix16(uint3(dstR, dstG, dstB), uint3(effBrushR, effBrushG, effBrushB), wDst, wSrc);
                        newR = outRGB.x; newG = outRGB.y; newB = outRGB.z;
                    }
                } else if (perceptualMode == 1u) {
                    if ((dstR == effBrushR && dstG == effBrushG && dstB == effBrushB) || wSrc == 0u) {
                        newR = dstR; newG = dstG; newB = dstB;
                    } else if (wDst == 0u) {
                        newR = effBrushR; newG = effBrushG; newB = effBrushB;
                    } else {
                        uint3 pDst = (hasPDstSamp && samplerBrightness == perceptualBrightness)
                            ? pDstSamp
                            : perceptualFwd(dstR, dstG, dstB, perceptualBrightness);
                        uint3 pBrush = (colorMixPaintMode != 0u && !colorMixPrecomputed)
                            ? perceptualFwd(effBrushR, effBrushG, effBrushB, perceptualBrightness)
                            : uint3(brushPercep0, brushPercep1, brushPercep2);
                        uint3 pMix = pDst;
                        if (any(pDst != pBrush)) {
                            uint denomM = wDst + wSrc;
                            uint halfM = denomM >> 1;
                            pMix = (pDst * wDst + pBrush * wSrc + halfM) / denomM;
                        }
                        uint3 outRGB = perceptualInv(pMix.x, pMix.y, pMix.z, perceptualBrightness);
                        newR = outRGB.x;
                        newG = outRGB.y;
                        newB = outRGB.z;
                    }
                } else {
                    newR = (dstR * wDst + effBrushR * wSrc + 16384u) >> 15;
                    newG = (dstG * wDst + effBrushG * wSrc + 16384u) >> 15;
                    newB = (dstB * wDst + effBrushB * wSrc + 16384u) >> 15;
                }
            }

            // 3. Optional ctx+0x148 stroke coverage mask update.
            uint newMask = dstMask;
            if (hasStrokeMask != 0u) {
                if (strokeMaskAccum != 0u) {
                    if (newMask < 32768u) {
                        newMask += ((32768u - newMask) * coverage) >> 15;
                    }
                } else {
                    uint cand = (newA * coverage) >> 16;
                    if (cand > newMask) newMask = cand;
                }
            }

            if ((naturalMediaMode & 2u) != 0u) {
                uint3 nat = hasNmLin
                    ? nmApplyWetEdgeAndGranulationLin(nmLin, rawCoverage, textured, paperPg255)
                    : nmApplyWetEdgeAndGranulation(uint3(newR, newG, newB), rawCoverage, textured, paperPg255);
                newR = nat.x; newG = nat.y; newB = nat.z;
            }
            wetTilePool[index] = uint3(newA | (newMask << 16), newB | (newG << 16), newR | (dstX << 16));
            }
        }
    }

    // Uniform workgroup reduction into 36-byte SamplerAccum UAV.
    if (samplerEnabled != 0u) {
        gsA[gi] = myA;
        gsCnt[gi] = myCnt;
        gsR[gi] = uint2(myR, 0u);
        gsG[gi] = uint2(myG, 0u);
        gsB[gi] = uint2(myB, 0u);
        GroupMemoryBarrierWithGroupSync();

        [unroll] for (uint s = 32u; s > 0u; s >>= 1) {
            if (gi < s) {
                gsA[gi] += gsA[gi + s];
                gsCnt[gi] += gsCnt[gi + s];
                gsR[gi] = addWide(gsR[gi], gsR[gi + s]);
                gsG[gi] = addWide(gsG[gi], gsG[gi + s]);
                gsB[gi] = addWide(gsB[gi], gsB[gi + s]);
            }
            GroupMemoryBarrierWithGroupSync();
        }

        if (gi == 0u && gsCnt[0] != 0u) {
            InterlockedAdd(samplerAccum[8], gsCnt[0]);
            if (gsA[0] != 0u) {
                atomicAdd64(0u, 1u, uint2(gsA[0], 0u));
                atomicAdd64(2u, 3u, gsR[0]);
                atomicAdd64(4u, 5u, gsG[0]);
                atomicAdd64(6u, 7u, gsB[0]);
            }
        }
    }
}
)HLSL";

inline constexpr char accumulateWetM2ShaderPart1[] =
R"HLSL(
cbuffer WetM2CB : register(b0) {
    int clipX, clipY;
    uint width, height;

    uint tipW, tipH, clampX, clampY;

    int origin0X, origin0Y, origin2X, origin2Y;
    int stepX0, stepY0, stepX2, stepY2;
    int rowStepX0, rowStepY0, rowStepX2, rowStepY2;
    uint rowStepFracX0, rowStepFracY0, rowStepFracX2, rowStepFracY2;

    uint inkDensity, targetAlpha, maxMode, textured;
    uint paperStrength, paperInvert, tipMode, nonHq;

    int paperW, paperH, paperOffX, paperOffY;
    uint affineDuLo, affineDuHi, affineDvLo, affineDvHi;

    int gridOriginX, gridOriginY;
    uint tileW, tileH;
    uint gridCols, gridRows, slotStridePixels, underlayStridePixels;
    uint tileMapOffset, maskEnabled, maskStrideWords, colorPickupOnly;

    int maskBaseX, maskBaseY;
    uint maskWidthPx, maskHeightPx;

    uint mainR8, mainG8, mainB8, usePrecomputedPureColor;
    uint subR8, subG8, subB8, tipPerceptual;
    uint prePureR16, prePureG16, prePureB16, perceptualMode;
    uint paintAmt, sampA, sampW, perceptualBrightness;
    uint sampR16, sampG16, sampB16, samplerEnabled;
    uint sampPercep0, sampPercep1, sampPercep2, samplerPerceptual;
    uint mainPercep0, mainPercep1, mainPercep2, samplerBrightness;
    uint subPercep0, subPercep1, subPercep2, prePurePercep0;
    uint prePurePercep1, prePurePercep2, naturalMediaMode, colorMixPaintMode;
    uint colorMixCarryRG, colorMixCarryBW, colorMixExtraFlags, colorMixPad;
    uint paperFlags;
    int paperParam50, paperEmphMid, paperBcLo;
    int paperBcHi, paperBcOutLo, paperBcOutHi, paperBcSlope;
    uint colorMixTailRG, colorMixTailBK;
    float colorMixGradOriginX, colorMixGradOriginY;
    float colorMixGradDirX, colorMixGradDirY;
    uint colorMixHybridLocalW15, colorMixHybridFlags;
    float colorMixResHalfSpan, colorMixResKpRgb, colorMixResKpA, colorMixResDiffW;
    float colorMixResKLoad, colorMixResKDilute, colorMixResBlending, colorMixResMaxAlpha;
    float colorMixResHalfH, colorMixResBasisUx, colorMixResBasisUy;
    uint colorMixResFlags;
    float circleCx, circleCy, circleRx, circleRy;
    float circleCosA, circleSinA, circleAaWidth;
    uint circleFlags;
};
struct WetM2TileGridCell {
    int slot;
    int subL;
    int subT;
    int useCellOrigin;
    int origin0X;
    int origin0Y;
    int origin2X;
    int origin2Y;
    int underlaySlot;
    int underlayL;
    int underlayT;
    uint underlayW;
    int subR;
    int subB;
    uint cellW;
    uint cellH;
};
Texture2D<uint> tip : register(t0);
Texture2D<uint> paper : register(t1);
StructuredBuffer<WetM2TileGridCell> tileMap : register(t2);
StructuredBuffer<uint> maskBuf : register(t3);
Buffer<uint> perceptualLut16 : register(t4);
StructuredBuffer<uint> underlayPool : register(t5);
Texture2D<float4> colorMixReservoir : register(t6);
SamplerState linearClampSampler : register(s0);
RWStructuredBuffer<uint3> wetTilePool : register(u0);
RWStructuredBuffer<uint> samplerAccum : register(u1);

groupshared uint gsA[64];
groupshared uint gsCnt[64];
groupshared uint2 gsR[64];
groupshared uint2 gsG[64];
groupshared uint2 gsB[64];

int wrap(int n, int d) { int r = n % d; return r < 0 ? r + d : r; }
uint multiplyHigh(uint a, uint b) {
    uint p0 = (a & 65535u) * (b & 65535u);
    uint p1 = (a >> 16) * (b & 65535u);
    uint p2 = (a & 65535u) * (b >> 16);
    uint p3 = (a >> 16) * (b >> 16);
    uint middle = (p0 >> 16) + (p1 & 65535u) + (p2 & 65535u);
    return p3 + (p1 >> 16) + (p2 >> 16) + (middle >> 16);
}
uint2 multiplySigned(uint2 a, int b) {
    uint bits = asuint(b);
    return uint2(a.x * bits, multiplyHigh(a.x, bits) + a.y * bits - (b < 0 ? a.x : 0u));
}
uint2 addWide(uint2 a, uint2 b) {
    uint lo = a.x + b.x;
    return uint2(lo, a.y + b.y + (lo < a.x ? 1u : 0u));
}
uint2 subtractWide(uint2 a, uint2 b) {
    return uint2(a.x - b.x, a.y - b.y - (a.x < b.x ? 1u : 0u));
}
int2 paperCoordinate(uint2 pos) {
    int x = asint(pos.x + asuint(paperOffX));
    int y = asint(pos.y + asuint(paperOffY));
    uint2 du = uint2(affineDuLo, affineDuHi);
    uint2 dv = uint2(affineDvLo, affineDvHi);
    uint2 u = subtractWide(multiplySigned(du, x), multiplySigned(dv, y));
    uint2 v = addWide(multiplySigned(dv, x), multiplySigned(du, y));
    return int2(wrap(asint(u.y), paperW), wrap(asint(v.y), paperH));
}

uint3 perceptualFwd(uint r16, uint g16, uint b16, uint brightness) {
    uint bi = min(brightness, 4u) * 32769u;
    uint t0 = perceptualLut16[bi + ((r16 + (r16 & 1u)) >> 1)];
    uint t1 = perceptualLut16[bi + ((g16 + (g16 & 1u)) >> 1)];
    uint t2 = perceptualLut16[bi + ((b16 + (b16 & 1u)) >> 1)];

    uint c0 = min((10287u * t0 + 20957u * t1 +  1525u * t2 + 16384u) >> 15, 32768u);
    uint c1 = min(( 5089u * t0 + 24837u * t1 +  2842u * t2 + 16384u) >> 15, 32768u);
    uint c2 = min((  581u * t0 +  3587u * t1 + 28605u * t2 + 16384u) >> 15, 32768u);

    uint o0 = (perceptualLut16[5u * 32769u + c0] * 65535u + 16384u) >> 15;
    uint o1 = (perceptualLut16[5u * 32769u + c1] * 65535u + 16384u) >> 15;
    uint o2 = (perceptualLut16[5u * 32769u + c2] * 65535u + 16384u) >> 15;
    return uint3(o0, o1, o2);
}

uint invMatRowClamp(int hi0, int hi1, int hi2, uint lo0, uint lo1, uint lo2, uint t0, uint t1, uint t2) {
    int sumHi = hi0 * int(t0) + hi1 * int(t1) + hi2 * int(t2);
    uint sumLo = lo0 * t0 + lo1 * t1 + lo2 * t2 + 16384u;
    int q = sumHi + int(sumLo >> 15);
    return uint(clamp(q, 0, 32768));
}

uint3 perceptualInv(uint c0, uint c1, uint c2, uint brightness) {
    uint bi = min(brightness, 4u);
    uint t0 = perceptualLut16[6u * 32769u + ((c0 + (c0 & 1u)) >> 1)];
    uint t1 = perceptualLut16[6u * 32769u + ((c1 + (c1 & 1u)) >> 1)];
    uint t2 = perceptualLut16[6u * 32769u + ((c2 + (c2 & 1u)) >> 1)];

    uint k0 = invMatRowClamp( 5, -5,  0, 15476u, 11736u,  5555u, t0, t1, t2);
    uint k1 = invMatRowClamp(-2,  2, -1, 28682u,  9586u, 27269u, t0, t1, t2);
    uint k2 = invMatRowClamp( 0, -1,  1,   981u, 26436u,  5346u, t0, t1, t2);

    uint tbl = (7u + bi) * 32769u;
    uint oR = (perceptualLut16[tbl + k0] * 65535u + 16384u) >> 15;
    uint oG = (perceptualLut16[tbl + k1] * 65535u + 16384u) >> 15;
    uint oB = (perceptualLut16[tbl + k2] * 65535u + 16384u) >> 15;
    return uint3(oR, oG, oB);
}

uint3 perceptualMixPre(uint3 rgbA, uint3 pA, uint3 rgbB, uint3 pB, uint wA, uint wB, uint brightness) {
    if (all(rgbA == rgbB) || wB == 0u) return rgbA;
    if (wA == 0u) return rgbB;
    uint3 pMix = pA;
    if (any(pA != pB)) {
        uint denom = wA + wB;
        if (denom == 32768u) {
            pMix = (pA * wA + pB * wB + 16384u) >> 15;
        } else {
            uint half = denom >> 1;
            pMix = (pA * wA + pB * wB + half) / denom;
        }
    }
    return perceptualInv(pMix.x, pMix.y, pMix.z, brightness);
}

void atomicAdd64(uint idxLo, uint idxHi, uint2 val) {
    if (val.x == 0u && val.y == 0u) return;
    uint prev = 0u;
    if (val.x != 0u) {
        InterlockedAdd(samplerAccum[idxLo], val.x, prev);
    }
    uint carry = (val.x != 0u && (prev + val.x) < prev) ? 1u : 0u;
    uint hiAdd = val.y + carry;
    if (hiAdd != 0u) {
        InterlockedAdd(samplerAccum[idxHi], hiAdd);
    }
}
)HLSL";

inline constexpr char accumulateWetM2ShaderPart2[] =
R"HLSL(
[numthreads(8, 8, 1)]
void main(uint3 tid : SV_DispatchThreadID, uint gi : SV_GroupIndex) {
    uint myCnt = 0u;
    uint myA = 0u;
    uint myR = 0u;
    uint myG = 0u;
    uint myB = 0u;

    bool active = (tid.x < width && tid.y < height);
    int cx = clipX + int(tid.x);
    int cy = clipY + int(tid.y);

    if (active && maskEnabled != 0u) {
        int rmx = cx - maskBaseX;
        int rmy = cy - maskBaseY;
        if (rmx < 0 || rmy < 0 || uint(rmx) >= maskWidthPx || uint(rmy) >= maskHeightPx) {
            active = false;
        } else {
            uint byteIdx = uint(rmx) >> 3;
            uint word = maskBuf[uint(rmy) * maskStrideWords + (byteIdx >> 2)];
            uint maskByte = (word >> ((byteIdx & 3u) * 8u)) & 255u;
            if ((maskByte & (0x80u >> (uint(rmx) & 7u))) == 0u) {
                active = false;
            }
        }
    }

    uint relX = 0u, relY = 0u, gx = 0u, gy = 0u;
    WetM2TileGridCell cell = (WetM2TileGridCell)0;
    if (active) {
        relX = uint(cx - gridOriginX);
        relY = uint(cy - gridOriginY);
        gx = relX / tileW;
        gy = relY / tileH;
        if (gx >= gridCols || gy >= gridRows) {
            active = false;
        } else {
            cell = tileMap[tileMapOffset + gy * gridCols + gx];
            uint cW = cell.cellW != 0u ? cell.cellW : tileW;
            uint cH = cell.cellH != 0u ? cell.cellH : tileH;
            uint lX = relX - gx * tileW;
            uint lY = relY - gy * tileH;
            if (cell.slot < 0 || lX >= cW || lY >= cH ||
                (cell.useCellOrigin != 0 && (cx < cell.subL || cy < cell.subT || (cell.subR > cell.subL && (cx >= cell.subR || cy >= cell.subB))))) {
                active = false;
            }
        }
    }

    if (active) {
        uint localTidX = cell.useCellOrigin != 0 ? uint(cx - cell.subL) : tid.x;
        uint localTidY = cell.useCellOrigin != 0 ? uint(cy - cell.subT) : tid.y;
        int2 o0 = cell.useCellOrigin != 0 ? int2(cell.origin0X, cell.origin0Y) : int2(origin0X, origin0Y);
        int2 o2 = cell.useCellOrigin != 0 ? int2(cell.origin2X, cell.origin2Y) : int2(origin2X, origin2Y);

        uint2 base0 = asuint(o0) + asuint(int2(rowStepX0, rowStepY0)) * localTidY +
                      uint2(multiplyHigh(rowStepFracX0, localTidY), multiplyHigh(rowStepFracY0, localTidY));
        uint2 base2 = asuint(o2) + asuint(int2(rowStepX2, rowStepY2)) * localTidY +
                      uint2(multiplyHigh(rowStepFracX2, localTidY), multiplyHigh(rowStepFracY2, localTidY));
        uint2 delta0 = asuint(int2(stepX0, stepY0));
        uint2 delta2 = asuint(int2(stepX2, stepY2));

        // 1. Sample tip (Pure-Alpha=1, Gray+Alpha=0, Full RGBA=2, Analytic Circle/Ellipse=3; HQ 2x2 or Non-HQ 1x1).
        uint coverage = 0u;
        uint r8 = mainR8, g8 = mainG8, b8 = mainB8;
        if (tipMode == 3u) {
            float dx = float(cx) - circleCx;
            float dy = float(cy) - circleCy;
            float uLocal =  dx * circleCosA + dy * circleSinA;
            float vLocal = -dx * circleSinA + dy * circleCosA;
            float rx = max(circleRx, 1e-4f);
            float ry = max(circleRy, 1e-4f);
            float uN = uLocal / rx;
            float vN = vLocal / ry;
            float rNorm = sqrt(uN * uN + vN * vN);
            uint spanA = 0u;
            if (rNorm < 1.0f) {
                if (circleAaWidth > 1e-5f) {
                    float edgeDist;
                    if (rNorm <= 1e-6f) {
                        edgeDist = min(rx, ry);
                    } else {
                        float gx = uN / rx;
                        float gy = vN / ry;
                        float gradLen = sqrt(gx * gx + gy * gy) / rNorm;
                        edgeDist = (1.0f - rNorm) / max(gradLen, 1e-6f);
                    }
                    float aaFrac = saturate(edgeDist / circleAaWidth);
                    spanA = (aaFrac >= 1.0f) ? 32768u : min(32768u, uint(aaFrac * 32768.0f));
                } else {
                    spanA = 32768u;
                }
            }
            if (spanA != 0u) {
                uint cov = (spanA * inkDensity) >> 15;
                if (cov != 0u && (circleFlags & 1u) != 0u && tipW > 1u) {
                    float fIdx = saturate(rNorm) * float(tipW - 1u);
                    uint i0 = min(uint(floor(fIdx)), tipW - 1u);
                    uint i1 = min(i0 + 1u, tipW - 1u);
                    float frac = fIdx - float(i0);
                    uint l0 = tip.Load(int3(int(i0), 0, 0));
                    uint l1 = tip.Load(int3(int(i1), 0, 0));
                    float lutF = float(l0) + (float(l1) - float(l0)) * frac;
                    cov = min(32768u, uint(max(0.0f, floor((float(cov) * lutF) * (1.0f / 32768.0f)))));
                }
                coverage = cov;
            }
        } else if (nonHq != 0u) {
            int2 xy = asint(base0 + delta0 * localTidX) >> 15;
            if (clampX) xy.x = clamp(xy.x, 0, int(tipW) - 1);
            if (clampY) xy.y = clamp(xy.y, 0, int(tipH) - 1);
            if (xy.x >= 0 && xy.y >= 0 && xy.x < int(tipW) && xy.y < int(tipH)) {
                uint px = tip.Load(int3(xy.x, xy.y, 0));
                uint a = px & 255u;
                if (a != 0u) {
                    coverage = (a * inkDensity) / 255u;
                    if (tipMode == 2u) {
                        b8 = (px >> 8) & 255u;
                        g8 = (px >> 16) & 255u;
                        r8 = (px >> 24) & 255u;
                    } else if (tipMode == 0u) {
                        uint gray = (px >> 8) & 255u;
                        uint wSub = ((gray * 257u) + 1u) >> 1;
                        uint wMain = 32768u - wSub;
                        if (tipPerceptual != 0u) {
                            uint3 m16 = uint3(mainR8, mainG8, mainB8) * 257u;
                            uint3 s16 = uint3(subR8, subG8, subB8) * 257u;
                            uint3 mix16 = perceptualMixPre(m16, uint3(mainPercep0, mainPercep1, mainPercep2),
                                                           s16, uint3(subPercep0, subPercep1, subPercep2),
                                                           wMain, wSub, perceptualBrightness);
                            r8 = mix16.x >> 8; g8 = mix16.y >> 8; b8 = mix16.z >> 8;
                        } else {
                            r8 = (mainR8 * wMain + subR8 * wSub + 16384u) >> 15;
                            g8 = (mainG8 * wMain + subG8 * wSub + 16384u) >> 15;
                            b8 = (mainB8 * wMain + subB8 * wSub + 16384u) >> 15;
                        }
                    }
                }
            }
        } else {
            if (tipMode == 1u) {
                uint sumA = 0u;
                [unroll] for (uint j = 0u; j < 4u; ++j) {
                    uint2 b = j < 2u ? base0 : base2;
                    uint2 d = j < 2u ? delta0 : delta2;
                    int2 xy = asint(b + d * (2u * localTidX + (j & 1u))) >> 15;
                    if (clampX) xy.x = clamp(xy.x, 0, int(tipW) - 1);
                    if (clampY) xy.y = clamp(xy.y, 0, int(tipH) - 1);
                    if (xy.x >= 0 && xy.y >= 0 && xy.x < int(tipW) && xy.y < int(tipH))
                        sumA += tip.Load(int3(xy.x, xy.y, 0)) & 255u;
                }
                coverage = (sumA * inkDensity) / 1020u;
            } else if (tipMode == 0u) {
                uint sumA = 0u, sumG = 0u, cnt = 0u;
                [unroll] for (uint j = 0u; j < 4u; ++j) {
                    uint2 b = j < 2u ? base0 : base2;
                    uint2 d = j < 2u ? delta0 : delta2;
                    int2 xy = asint(b + d * (2u * localTidX + (j & 1u))) >> 15;
                    if (clampX) xy.x = clamp(xy.x, 0, int(tipW) - 1);
                    if (clampY) xy.y = clamp(xy.y, 0, int(tipH) - 1);
                    if (xy.x >= 0 && xy.y >= 0 && xy.x < int(tipW) && xy.y < int(tipH)) {
                        uint px = tip.Load(int3(xy.x, xy.y, 0));
                        uint a = px & 255u;
                        if (a != 0u) {
                            sumA += a;
                            sumG += (px >> 8) & 255u;
                            ++cnt;
                        }
                    }
                }
                if (cnt != 0u) {
                    coverage = (sumA * inkDensity) / 1020u;
                    if (coverage != 0u) {
                        uint gray = (cnt == 4u) ? (sumG >> 2) : (sumG / cnt);
                        uint wSub = ((gray * 257u) + 1u) >> 1;
                        uint wMain = 32768u - wSub;
                        if (tipPerceptual != 0u) {
                            uint3 m16 = uint3(mainR8, mainG8, mainB8) * 257u;
                            uint3 s16 = uint3(subR8, subG8, subB8) * 257u;
                            uint3 mix16 = perceptualMixPre(m16, uint3(mainPercep0, mainPercep1, mainPercep2),
                                                           s16, uint3(subPercep0, subPercep1, subPercep2),
                                                           wMain, wSub, perceptualBrightness);
                            r8 = mix16.x >> 8; g8 = mix16.y >> 8; b8 = mix16.z >> 8;
                        } else {
                            r8 = (mainR8 * wMain + subR8 * wSub + 16384u) >> 15;
                            g8 = (mainG8 * wMain + subG8 * wSub + 16384u) >> 15;
                            b8 = (mainB8 * wMain + subB8 * wSub + 16384u) >> 15;
                        }
                    }
                }
            } else {
                uint sumA = 0u, sumR = 0u, sumG = 0u, sumB = 0u, cnt = 0u;
                [unroll] for (uint j = 0u; j < 4u; ++j) {
                    uint2 b = j < 2u ? base0 : base2;
                    uint2 d = j < 2u ? delta0 : delta2;
                    int2 xy = asint(b + d * (2u * localTidX + (j & 1u))) >> 15;
                    if (clampX) xy.x = clamp(xy.x, 0, int(tipW) - 1);
                    if (clampY) xy.y = clamp(xy.y, 0, int(tipH) - 1);
                    if (xy.x >= 0 && xy.y >= 0 && xy.x < int(tipW) && xy.y < int(tipH)) {
                        uint px = tip.Load(int3(xy.x, xy.y, 0));
                        uint a = px & 255u;
                        if (a != 0u) {
                            sumA += a;
                            sumB += (px >> 8) & 255u;
                            sumG += (px >> 16) & 255u;
                            sumR += (px >> 24) & 255u;
                            ++cnt;
                        }
                    }
                }
                if (cnt != 0u) {
                    coverage = (sumA * inkDensity) / 1020u;
                    if (cnt == 4u) {
                        r8 = sumR >> 2; g8 = sumG >> 2; b8 = sumB >> 2;
                    } else {
                        r8 = sumR / cnt; g8 = sumG / cnt; b8 = sumB / cnt;
                    }
                }
            }
        }

        // 2. Paper texture modulation.
        uint rawCoverage = coverage;
        uint paperPg255 = 128u;
        if (coverage != 0u && textured != 0u) {
            uint pg = ptSamplePaperAt(paper, uint2(asuint(cx), asuint(cy)), paperOffX, paperOffY,
                                      uint4(affineDuLo, affineDuHi, affineDvLo, affineDvHi), paperW, paperH, paperFlags);
            paperPg255 = (paperInvert != 0u) ? (255u - pg) : pg;
            int pDens = ptComputeDensity(pg, paperInvert, paperStrength, paperFlags, paperEmphMid,
                                         paperBcLo, paperBcHi, paperBcOutLo, paperBcOutHi, paperBcSlope);
            coverage = ptApplyMode(coverage, pDens, paperStrength, paperFlags, paperParam50, paperEmphMid);
        }

        if (coverage != 0u) {
            uint cW = cell.cellW != 0u ? cell.cellW : tileW;
            uint localX = relX - gx * tileW;
            uint localY = relY - gy * tileH;
            uint index = uint(cell.slot) * slotStridePixels + localY * cW + localX;
)HLSL"
R"HLSL(            uint3 prev = wetTilePool[index];
            uint stA = prev.x & 0xFFFFu;
            uint stM = prev.x >> 16;
            uint stB = prev.y & 0xFFFFu;
            uint stG = prev.y >> 16;
            uint stR = prev.z & 0xFFFFu;
            uint stX = prev.z >> 16;

            // 3. Pre-blend 8b+16b composite sampler accumulation (matches SamplerAccum_8b16b 0x26ccc30).
            uint3 pStSamp = uint3(0u, 0u, 0u);
            bool hasPStSamp = false;
            uint u8A = 0u, u8B = 0u, u8G = 0u, u8R = 0u;
            if ((samplerEnabled != 0u || colorMixPaintMode != 0u) && cell.underlaySlot >= 0) {
                uint uW = cell.underlayW & 0xFFFFu;
                uint uH = cell.underlayW >> 16;
                int uLocalX = cx - cell.underlayL;
                int uLocalY = cy - cell.underlayT;
                if (uLocalX >= 0 && uLocalY >= 0 && uint(uLocalX) < uW && (uH == 0u || uint(uLocalY) < uH)) {
                    uint uPx = underlayPool[uint(cell.underlaySlot) * underlayStridePixels + uint(uLocalY) * uW + uint(uLocalX)];
                    u8A = uPx & 255u;
                    u8B = (uPx >> 8) & 255u;
                    u8G = (uPx >> 16) & 255u;
                    u8R = (uPx >> 24) & 255u;
                }
            }
)HLSL";

inline constexpr char accumulateWetM2ShaderPart3[] =
R"HLSL(
            if (samplerEnabled != 0u) {
                myCnt = 1u;
                bool colorMixWeighted = (colorMixPaintMode != 0u) && ((colorMixExtraFlags & 8u) != 0u);
                uint effStA = colorMixWeighted ? ((stA * (colorMixPad >> 16) + 16384u) >> 15) : stA;
                if (effStA == 0u) {
                    if (u8A != 0u) {
                        uint wU = u8A * 257u;
                        myA = wU;
                        if (samplerPerceptual == 1u) {
                            uint3 pU = perceptualFwd(u8R * 257u, u8G * 257u, u8B * 257u, samplerBrightness);
                            myR = pU.x * wU;
                            myG = pU.y * wU;
                            myB = pU.z * wU;
                        } else {
                            uint cW = wU * 257u;
                            myR = u8R * cW;
                            myG = u8G * cW;
                            myB = u8B * cW;
                        }
                    }
                } else if (effStA >= 32768u || u8A == 0u) {
                    uint wS = (effStA * 65535u) >> 15;
                    myA = wS;
                    if (samplerPerceptual == 1u) {
                        pStSamp = perceptualFwd(stR, stG, stB, samplerBrightness);
                        hasPStSamp = true;
                        myR = pStSamp.x * wS;
                        myG = pStSamp.y * wS;
                        myB = pStSamp.z * wS;
                    } else {
                        myR = stR * wS;
                        myG = stG * wS;
                        myB = stB * wS;
                    }
                } else {
                    uint wS = (effStA * 65535u) >> 15;
                    uint wU = ((0x808000u - effStA * 257u) * u8A) >> 15;
                    myA = wS + wU;
                    if (samplerPerceptual == 1u) {
                        pStSamp = perceptualFwd(stR, stG, stB, samplerBrightness);
                        hasPStSamp = true;
                        uint3 pU = perceptualFwd(u8R * 257u, u8G * 257u, u8B * 257u, samplerBrightness);
                        myR = pStSamp.x * wS + pU.x * wU;
                        myG = pStSamp.y * wS + pU.y * wU;
                        myB = pStSamp.z * wS + pU.z * wU;
                    } else {
                        uint cWU = wU * 257u;
                        myR = stR * wS + u8R * cWU;
                        myG = stG * wS + u8G * cWU;
                        myB = stB * wS + u8B * cWU;
                    }
                }
            }

            // 4. Running-color MixSetup + 16-bit stroke canvas blend (skipped if colorPickupOnly != 0).
            if (colorPickupOnly == 0u) {
                bool colorMixUnstall     = (colorMixExtraFlags & 2u) != 0u;
                bool colorMixUseRes2D    = (colorMixPaintMode != 0u) && ((colorMixHybridFlags & 1u) != 0u);
                bool colorMixPrecomputed = (colorMixPaintMode != 0u) && ((colorMixExtraFlags & 4u) != 0u) && !colorMixUseRes2D;
                bool colorMixAllowHere   = (colorMixPaintMode != 0u);
                uint colorMixResOutA15   = 32768u;
                uint srcR, srcG, srcB;
                if (colorMixUseRes2D) {
                    float hw = max(colorMixResHalfSpan, 2.0f);
                    float hh = (colorMixResHalfH > 0.0f) ? max(colorMixResHalfH, 2.0f) : hw;
                    float2 rawU = float2(colorMixResBasisUx, colorMixResBasisUy);
                    float bLen = length(rawU);
                    float2 bu = (bLen > 1e-5f) ? (rawU / bLen) : float2(1.0f, 0.0f);
                    bool flipV = (colorMixResFlags & 2u) != 0u;
                    float2 bv = flipV ? float2(bu.y, -bu.x) : float2(-bu.y, bu.x);
                    float2 rel = float2(float(cx) - colorMixGradOriginX, float(cy) - colorMixGradOriginY);
                    float2 resUv = float2(
                        0.5f + dot(rel, bu) * (0.5f / hw),
                        0.5f + dot(rel, bv) * (0.5f / hh)
                    );
                    float4 resPx = colorMixReservoir.SampleLevel(linearClampSampler, resUv, 0.0f);
                    float resA = saturate(resPx.a);
                    float3 resRgb = (resA > 1e-5f)
                        ? saturate(resPx.rgb / resA)
                        : (float3(float(mainR8), float(mainG8), float(mainB8)) * (1.0f / 255.0f));
                    uint3 paint16 = uint3(
                        min(65535u, uint(resRgb.x * 65535.0f + 0.5f)),
                        min(65535u, uint(resRgb.y * 65535.0f + 0.5f)),
                        min(65535u, uint(resRgb.z * 65535.0f + 0.5f)));
                    colorMixResOutA15 = min(32768u, uint(resA * 32768.0f + 0.5f));
                    if (tipMode == 1u || tipMode == 3u) {
                        srcR = paint16.x; srcG = paint16.y; srcB = paint16.z;
                    } else {
                        int3 base16 = int3(r8 * 257u, g8 * 257u, b8 * 257u);
                        int3 main16 = int3(mainR8 * 257u, mainG8 * 257u, mainB8 * 257u);
                        int3 tinted = clamp(base16 + (int3(paint16) - main16), int3(0, 0, 0), int3(65535, 65535, 65535));
                        srcR = uint(tinted.x); srcG = uint(tinted.y); srcB = uint(tinted.z);
                    }
                } else if (colorMixPrecomputed) {
                    uint3 curCarry16 = uint3(colorMixCarryRG & 0xFFFFu, colorMixCarryRG >> 16, colorMixCarryBW & 0xFFFFu);
                    uint3 paint16 = curCarry16;
                    if ((colorMixExtraFlags & 16u) != 0u) {
                        uint3 tailCarry16 = uint3(colorMixTailRG & 0xFFFFu, colorMixTailRG >> 16, colorMixTailBK & 0xFFFFu);
                        float proj = 0.5f + (float(cx) - colorMixGradOriginX) * colorMixGradDirX
                                          + (float(cy) - colorMixGradOriginY) * colorMixGradDirY;
                        float s = saturate(proj);
                        float sw = s * s * (3.0f - 2.0f * s);
                        uint sw15 = min(32768u, uint(sw * 32768.0f + 0.5f));
                        uint invSw = 32768u - sw15;
                        paint16 = (tailCarry16 * invSw + curCarry16 * sw15 + 16384u) >> 15;
                    }
                    uint hybridLocalW15 = min(32768u, colorMixHybridLocalW15 & 0xFFFFu);
                    if (hybridLocalW15 != 0u) {
                        bool colorMixWeighted = ((colorMixExtraFlags & 8u) != 0u);
                        uint effStA = colorMixWeighted ? ((stA * (colorMixPad >> 16) + 16384u) >> 15) : stA;
                        uint cA16 = 0u;
                        uint3 cRgb16 = uint3(0u, 0u, 0u);
                        if (effStA == 0u) {
                            cA16 = u8A * 257u;
                            cRgb16 = uint3(u8R, u8G, u8B) * 257u;
                        } else if (effStA >= 32768u || u8A == 0u) {
                            cA16 = (effStA * 65535u) >> 15;
                            cRgb16 = uint3(stR, stG, stB);
                        } else {
                            uint wS = (effStA * 65535u) >> 15;
                            uint wU = ((0x808000u - effStA * 257u) * u8A) >> 15;
                            uint totW = wS + wU;
                            cA16 = min(65535u, totW);
                            if (totW > 0u) {
                                cRgb16 = (uint3(stR, stG, stB) * wS + (uint3(u8R, u8G, u8B) * 257u) * wU) / totW;
                            }
                        }
                        if (cA16 != 0u) {
                            uint3 fg16 = uint3(mainR8, mainG8, mainB8) * 257u;
                            uint3 modLocal = nmApplyColorMixPaintMode16(fg16, cRgb16, cA16, colorMixPaintMode);
                            uint kLoad15 = min(32768u, colorMixTailBK >> 16);
                            uint3 localRgb16 = (kLoad15 >= 32768u)
                                ? modLocal
                                : ((kLoad15 == 0u) ? cRgb16 : ((cRgb16 * (32768u - kLoad15) + modLocal * kLoad15 + 16384u) >> 15));
                            uint effLocalW15 = min(32768u, (hybridLocalW15 * cA16 + 32767u) / 65535u);
                            uint invLoc = 32768u - effLocalW15;
                            paint16 = (paint16 * invLoc + localRgb16 * effLocalW15 + 16384u) >> 15;
                        }
                    }
                    if (tipMode == 1u || tipMode == 3u) {
                        srcR = paint16.x; srcG = paint16.y; srcB = paint16.z;
                    } else {
                        int3 base16 = int3(r8 * 257u, g8 * 257u, b8 * 257u);
                        int3 main16 = int3(mainR8 * 257u, mainG8 * 257u, mainB8 * 257u);
                        int3 tinted = clamp(base16 + (int3(paint16) - main16), int3(0, 0, 0), int3(65535, 65535, 65535));
                        srcR = uint(tinted.x); srcG = uint(tinted.y); srcB = uint(tinted.z);
                    }
                } else if (usePrecomputedPureColor != 0u && ((naturalMediaMode & 1u) == 0u || sampA == 0u) && !colorMixAllowHere) {
                    srcR = prePureR16;
                    srcG = prePureG16;
                    srcB = prePureB16;
                } else {
                    srcR = r8 * 257u;
                    srcG = g8 * 257u;
                    srcB = b8 * 257u;
                    if (colorMixAllowHere) {
                        bool colorMixWeighted = ((colorMixExtraFlags & 8u) != 0u);
                        uint effStA = colorMixWeighted ? ((stA * (colorMixPad >> 16) + 16384u) >> 15) : stA;
                        uint cA16 = 0u;
                        uint3 cRgb16 = uint3(0u, 0u, 0u);
                        if (effStA == 0u) {
                            cA16 = u8A * 257u;
                            cRgb16 = uint3(u8R, u8G, u8B) * 257u;
                        } else if (effStA >= 32768u || u8A == 0u) {
                            cA16 = (effStA * 65535u) >> 15;
                            cRgb16 = uint3(stR, stG, stB);
                        } else {
                            uint wS = (effStA * 65535u) >> 15;
                            uint wU = ((0x808000u - effStA * 257u) * u8A) >> 15;
                            uint totW = wS + wU;
                            cA16 = min(65535u, totW);
                            if (totW > 0u) {
                                cRgb16 = (uint3(stR, stG, stB) * wS + (uint3(u8R, u8G, u8B) * 257u) * wU) / totW;
                            }
                        }
                        if (cA16 != 0u) {
                            uint3 mSrc = nmApplyColorMixPaintMode16(uint3(srcR, srcG, srcB), cRgb16, cA16, colorMixPaintMode);
                            uint kLoad15 = colorMixCarryBW & 0xFFFFu;
                            if (sampA == 0u && kLoad15 > 0u && kLoad15 < 32768u) {
                                uint invL = 32768u - kLoad15;
                                mSrc = (cRgb16 * invL + mSrc * kLoad15 + 16384u) >> 15;
                            }
                            srcR = mSrc.x; srcG = mSrc.y; srcB = mSrc.z;
                        }
                    }
                    if (sampA != 0u) {
                        if (paintAmt == 0u) {
                            srcR = sampR16; srcG = sampG16; srcB = sampB16;
                        } else if ((naturalMediaMode & 1u) != 0u) {
                            uint3 outMix = nmOklabOpticalMix16(uint3(srcR, srcG, srcB), uint3(sampR16, sampG16, sampB16), paintAmt, sampW);
                            srcR = outMix.x; srcG = outMix.y; srcB = outMix.z;
                        } else if (perceptualMode == 1u) {
                            uint3 srcRGB = uint3(srcR, srcG, srcB);
                            uint3 sampRGB = uint3(sampR16, sampG16, sampB16);
                            if (!all(srcRGB == sampRGB) && sampW != 0u) {
                                uint3 pSrc = perceptualFwd(srcR, srcG, srcB, perceptualBrightness);
                                uint3 outMix = perceptualMixPre(srcRGB, pSrc, sampRGB,
                                                                uint3(sampPercep0, sampPercep1, sampPercep2),
)HLSL"
R"HLSL(                                                                paintAmt, sampW, perceptualBrightness);
                                srcR = outMix.x; srcG = outMix.y; srcB = outMix.z;
                            }
                        } else {
                            uint denom = paintAmt + sampW;
                            srcR = (srcR * paintAmt + sampR16 * sampW) / denom;
                            srcG = (srcG * paintAmt + sampG16 * sampW) / denom;
                            srcB = (srcB * paintAmt + sampB16 * sampW) / denom;
                        }
                    }
                }

                uint effTargetAlpha = targetAlpha;
                uint colorMixColorFlow15 = 0u;
                uint colorMixMicroGlaze15 = 32768u;
                if (colorMixPaintMode != 0u) {
                    uint colorMixOutA15 = colorMixUseRes2D ? colorMixResOutA15 : (colorMixPad & 0xFFFFu);
                    if (((colorMixExtraFlags & 12u) != 0u || colorMixUseRes2D || colorMixOutA15 != 0u) && colorMixOutA15 < 32768u) {
                        effTargetAlpha = (targetAlpha * colorMixOutA15 + 16384u) >> 15;
                    }
                    uint mg = colorMixExtraFlags >> 16;
                    if (mg != 0u && mg < 32768u) {
                        colorMixMicroGlaze15 = mg;
                    }
                    if (colorMixPrecomputed) {
                        colorMixColorFlow15 = colorMixCarryBW >> 16;
                    }
                }
                bool colorMixHasColorFlow = (colorMixColorFlow15 != 0u && colorMixColorFlow15 < 32768u);
                bool colorMixHasMicroGlaze = (colorMixMicroGlaze15 < 32768u);
                uint dabCov = colorMixHasMicroGlaze
                    ? max(1u, (coverage * colorMixMicroGlaze15 + 16384u) >> 15)
                    : coverage;
                uint scaled = min(effTargetAlpha * dabCov, 0x40000000u);
                uint alpha = scaled >> 15;
                bool writeOut = false;
                uint outA = stA, outR = stR, outG = stG, outB = stB;
                bool hasNmLin = false;
                float3 nmLin = float3(0.0f, 0.0f, 0.0f);
                if (maxMode != 0u && !(colorMixAllowHere && colorMixUnstall)) {
                    if (alpha > stA) {
                        outA = alpha; outR = srcR; outG = srcG; outB = srcB;
                        writeOut = true;
                    }
                } else {
                    writeOut = true;
                    if (stA == 0u) {
                        outA = alpha; outR = srcR; outG = srcG; outB = srcB;
                    } else if (alpha == 32768u && maxMode == 0u && !colorMixHasColorFlow) {
                        outA = alpha; outR = srcR; outG = srcG; outB = srcB;
                    } else {
                        uint newA = stA;
                        uint effA = stA;
                        if (effA < effTargetAlpha) {
                            effA += ((effTargetAlpha - effA) * dabCov) >> 15;
                        }
                        if (maxMode != 0u && !colorMixHasMicroGlaze) {
                            newA = max(stA, alpha);
                        } else if (alpha == 32768u) {
                            newA = 32768u;
                        } else {
                            newA = effA;
                        }
                        outA = newA;
                        if (newA == alpha && maxMode == 0u && !colorMixHasColorFlow) {
                            outR = srcR; outG = srcG; outB = srcB;
                        } else {
                            uint wSrc = (alpha == 32768u && maxMode == 0u)
                                ? 32768u
                                : min(32768u, scaled / max(effA, 1u));
                            if (colorMixHasColorFlow) {
                                uint oldFrac15 = min(32768u, (stA << 15) / max(newA, 1u));
                                uint effFlow15 = 32768u - (((32768u - colorMixColorFlow15) * oldFrac15 + 16384u) >> 15);
                                wSrc = min(wSrc, effFlow15);
                            }
                            uint wDst = 32768u - wSrc;
                            if ((naturalMediaMode & 1u) != 0u) {
                                if ((naturalMediaMode & 2u) != 0u) {
                                    nmLin = nmOklabOpticalMixLin(uint3(stR, stG, stB), uint3(srcR, srcG, srcB), wDst, wSrc);
                                    hasNmLin = true;
                                } else {
                                    uint3 res = nmOklabOpticalMix16(uint3(stR, stG, stB), uint3(srcR, srcG, srcB), wDst, wSrc);
                                    outR = res.x; outG = res.y; outB = res.z;
                                }
                            } else if (perceptualMode == 1u) {
                                uint3 dstRGB = uint3(stR, stG, stB);
                                uint3 srcRGB = uint3(srcR, srcG, srcB);
                                if (all(dstRGB == srcRGB) || wSrc == 0u) {
                                    outR = stR; outG = stG; outB = stB;
                                } else if (wDst == 0u) {
                                    outR = srcR; outG = srcG; outB = srcB;
                                } else {
                                    uint3 pDst = (hasPStSamp && samplerBrightness == perceptualBrightness)
                                        ? pStSamp
                                        : perceptualFwd(stR, stG, stB, perceptualBrightness);
                                    uint3 pSrc = (usePrecomputedPureColor != 0u && colorMixPaintMode == 0u)
                                        ? uint3(prePurePercep0, prePurePercep1, prePurePercep2)
                                        : perceptualFwd(srcR, srcG, srcB, perceptualBrightness);
                                    uint3 res = perceptualMixPre(dstRGB, pDst, srcRGB, pSrc, wDst, wSrc, perceptualBrightness);
                                    outR = res.x; outG = res.y; outB = res.z;
                                }
                            } else {
                                outR = (stR * wDst + srcR * wSrc + 16384u) >> 15;
                                outG = (stG * wDst + srcG * wSrc + 16384u) >> 15;
                                outB = (stB * wDst + srcB * wSrc + 16384u) >> 15;
                            }
                        }
                    }
                }

                if (writeOut) {
                    if ((naturalMediaMode & 2u) != 0u) {
                        uint3 nat = hasNmLin
                            ? nmApplyWetEdgeAndGranulationLin(nmLin, rawCoverage, textured, paperPg255)
                            : nmApplyWetEdgeAndGranulation(uint3(outR, outG, outB), rawCoverage, textured, paperPg255);
                        outR = nat.x; outG = nat.y; outB = nat.z;
                    }
                    wetTilePool[index] = uint3(outA | (stM << 16), outB | (outG << 16), outR | (stX << 16));
                }
            }
        }
    }

    // Uniform workgroup reduction into 36-byte SamplerAccum UAV.
    if (samplerEnabled != 0u) {
        gsA[gi] = myA;
        gsCnt[gi] = myCnt;
        gsR[gi] = uint2(myR, 0u);
        gsG[gi] = uint2(myG, 0u);
        gsB[gi] = uint2(myB, 0u);
        GroupMemoryBarrierWithGroupSync();

        [unroll] for (uint s = 32u; s > 0u; s >>= 1) {
            if (gi < s) {
                gsA[gi] += gsA[gi + s];
                gsCnt[gi] += gsCnt[gi + s];
                gsR[gi] = addWide(gsR[gi], gsR[gi + s]);
                gsG[gi] = addWide(gsG[gi], gsG[gi + s]);
                gsB[gi] = addWide(gsB[gi], gsB[gi + s]);
            }
            GroupMemoryBarrierWithGroupSync();
        }

        if (gi == 0u && gsCnt[0] != 0u) {
            InterlockedAdd(samplerAccum[8], gsCnt[0]);
            if (gsA[0] != 0u) {
                atomicAdd64(0u, 1u, uint2(gsA[0], 0u));
                atomicAdd64(2u, 3u, gsR[0]);
                atomicAdd64(4u, 5u, gsG[0]);
                atomicAdd64(6u, 7u, gsB[0]);
            }
        }
    }
}
)HLSL";

inline constexpr char updateColorMixReservoirShaderText[] =
R"HLSL(
cbuffer ColorMixResCB : register(b0) {
    int clipX, clipY;
    uint width, height;
    int gridOriginX, gridOriginY;
    uint tileW, tileH;
    uint gridCols, gridRows, slotStridePixels, underlayStridePixels;
    uint tileMapOffset, paintMode, stWeight15, flags;
    float dabCx, dabCy, halfSpan, diffW;
    float fgR, fgG, fgB, maxAlpha;
    float kLoadBase, kDilute, blending, kpRgb;
    float kpA, halfH, basisUx, basisUy;
};
struct WetM2TileGridCell {
    int slot;
    int subL;
    int subT;
    int useCellOrigin;
    int origin0X;
    int origin0Y;
    int origin2X;
    int origin2Y;
    int underlaySlot;
    int underlayL;
    int underlayT;
    uint underlayW;
    int subR;
    int subB;
    uint cellW;
    uint cellH;
};
StructuredBuffer<WetM2TileGridCell> tileMap : register(t0);
StructuredBuffer<uint> underlayPool : register(t1);
StructuredBuffer<uint3> wetTilePool : register(t2);
Texture2D<float4> prevReservoir : register(t3);
SamplerState linearClampSampler : register(s0);
RWTexture2D<float4> dstReservoir : register(u0);

bool sampleCanvasTap(int sx, int sy, out float tapA, out float3 tapPre) {
    tapA = 0.0f;
    tapPre = float3(0.0f, 0.0f, 0.0f);
    int rx = sx - gridOriginX;
    int ry = sy - gridOriginY;
    if (rx < 0 || ry < 0) return false;
    uint gx = uint(rx) / tileW;
    uint gy = uint(ry) / tileH;
    if (gx >= gridCols || gy >= gridRows) return false;
    WetM2TileGridCell cell = tileMap[tileMapOffset + gy * gridCols + gx];
    if (cell.slot < 0) return false;
    uint cW = (cell.cellW != 0u) ? cell.cellW : tileW;
    uint cH = (cell.cellH != 0u) ? cell.cellH : tileH;
    uint lx = uint(rx) - gx * tileW;
    uint ly = uint(ry) - gy * tileH;
    if (lx >= cW || ly >= cH) return false;

    uint stA = 0u, stR = 0u, stG = 0u, stB = 0u;
    uint stW15 = stWeight15 & 0xFFFFu;
    if (stW15 != 0u) {
        uint idx = uint(cell.slot) * slotStridePixels + ly * cW + lx;
        uint3 prev = wetTilePool[idx];
        uint rawStA = prev.x & 0xFFFFu;
        stA = (rawStA * stW15 + 16384u) >> 15;
        stB = prev.y & 0xFFFFu;
        stG = prev.y >> 16;
        stR = prev.z & 0xFFFFu;
    }

    uint u8A = 0u, u8R = 0u, u8G = 0u, u8B = 0u;
    if (cell.underlaySlot >= 0) {
        uint uW = cell.underlayW & 0xFFFFu;
        uint uH = cell.underlayW >> 16;
        uint effUH = (uH != 0u) ? uH : cH;
        int ulx = sx - cell.underlayL;
        int uly = sy - cell.underlayT;
        if (ulx >= 0 && uly >= 0 && uint(ulx) < uW && uint(uly) < effUH) {
            uint uPx = underlayPool[uint(cell.underlaySlot) * underlayStridePixels + uint(uly) * uW + uint(ulx)];
            u8A = uPx & 255u;
            u8B = (uPx >> 8) & 255u;
            u8G = (uPx >> 16) & 255u;
            u8R = (uPx >> 24) & 255u;
        }
    }

    float aS = saturate(float(stA) * (1.0f / 32768.0f));
    float3 cS = float3(float(stR), float(stG), float(stB)) * (1.0f / 65535.0f);
    float aU = float(u8A) * (1.0f / 255.0f);
    float3 cU = float3(float(u8R), float(u8G), float(u8B)) * (1.0f / 255.0f);
    float wU = (1.0f - aS) * aU;
    tapA = saturate(aS + wU);
    tapPre = saturate(cS * aS + cU * wU);
    return true;
}

groupshared float  gsWfSumA[64];
groupshared float3 gsWfSumPre[64];
groupshared uint   gsWfValid[64];
groupshared float4 gsWfOut;

[numthreads(8, 8, 1)]
void main(uint3 tid : SV_DispatchThreadID, uint3 gtid : SV_GroupThreadID) {
    bool isFirstDab      = (flags & 1u) != 0u;
    bool softOpaqueCap   = (flags & 2u) != 0u;
    bool preserveOpacity = (flags & 4u) != 0u;
    bool transparentFg   = (flags & 8u) != 0u;
    bool partialTile     = (flags & 16u) != 0u;
    bool partialFirst    = (flags & 32u) != 0u;
    bool flipBasisV      = (flags & 64u) != 0u;
    bool strokeFirstDab  = isFirstDab || ((flags & 128u) != 0u);
    bool wholeFootprint  = (flags & 256u) != 0u;

    float hw = max(halfSpan, 2.0f);
    float hh = (halfH > 0.0f) ? max(halfH, 2.0f) : hw;
    float2 rawU = float2(basisUx, basisUy);
    float bLen = length(rawU);
    float2 bu = (bLen > 1e-5f) ? (rawU / bLen) : float2(1.0f, 0.0f);
    float2 bv = flipBasisV ? float2(bu.y, -bu.x) : float2(-bu.y, bu.x);
    int maxCx = clipX + int(max(width, 1u)) - 1;
    int maxCy = clipY + int(max(height, 1u)) - 1;

    // Whole-Footprint GPU 0-readback bristle-carry mode (Dispatch(1,1,1) = 64 threads):
    // Averages the full inscribed brush ellipse (16x16 = 208 taps) in tip-local basis,
    // fuses virtual wake wWake (high16 of stWeight15) to match CPU/ColorMix whole-brush opaque
    // mixing 1:1 with zero underlay silhouette X-ray, and fills dstReservoir[64x64] uniformly.
    if (wholeFootprint) {
        uint gidx = gtid.y * 8u + gtid.x;
        float locSumA = 0.0f;
        float3 locSumPre = float3(0.0f, 0.0f, 0.0f);
        uint locValid = 0u;
        [unroll] for (uint syi = 0u; syi < 2u; ++syi) {
            [unroll] for (uint sxi = 0u; sxi < 2u; ++sxi) {
                float nx = (float(gtid.x * 2u + sxi) + 0.5f) * (2.0f / 16.0f) - 1.0f;
                float ny = (float(gtid.y * 2u + syi) + 0.5f) * (2.0f / 16.0f) - 1.0f;
                if (nx * nx + ny * ny <= 1.0f) {
                    float2 tpPos = float2(dabCx, dabCy) + bu * (nx * hw) + bv * (ny * hh);
                    int sx = int(floor(tpPos.x + 0.5f));
                    int sy = int(floor(tpPos.y + 0.5f));
                    if (sx >= clipX && sx <= maxCx && sy >= clipY && sy <= maxCy) {
                        float ta;
                        float3 tp;
                        if (sampleCanvasTap(sx, sy, ta, tp)) {
                            locSumA += ta;
                            locSumPre += tp;
                            ++locValid;
                        }
                    }
                }
            }
        }
        gsWfSumA[gidx] = locSumA;
        gsWfSumPre[gidx] = locSumPre;
        gsWfValid[gidx] = locValid;
        GroupMemoryBarrierWithGroupSync();

        [unroll] for (uint stride = 32u; stride > 0u; stride >>= 1u) {
            if (gidx < stride) {
                gsWfSumA[gidx] += gsWfSumA[gidx + stride];
                gsWfSumPre[gidx] += gsWfSumPre[gidx + stride];
                gsWfValid[gidx] += gsWfValid[gidx + stride];
            }
            GroupMemoryBarrierWithGroupSync();
        }

        if (gidx == 0u) {
            float4 prevOut = isFirstDab ? float4(0.0f, 0.0f, 0.0f, 0.0f) : prevReservoir.Load(int3(0, 0, 0));
            float3 fg = saturate(float3(fgR, fgG, fgB));
            float effDil = preserveOpacity ? 1.0f : saturate(kDilute);
            float totA = gsWfSumA[0];
            float3 totPre = gsWfSumPre[0];
            uint totV = gsWfValid[0];
            if (totV == 0u) {
                int csx = clamp(int(floor(dabCx + 0.5f)), clipX, maxCx);
                int csy = clamp(int(floor(dabCy + 0.5f)), clipY, maxCy);
                float ta;
                float3 tp;
                if (sampleCanvasTap(csx, csy, ta, tp)) {
                    totA = ta;
                    totPre = tp;
                    totV = 1u;
                }
            }
            if (totV == 0u) {
                gsWfOut = isFirstDab
                    ? float4(transparentFg ? float3(0.0f, 0.0f, 0.0f) : (fg * effDil), transparentFg ? 0.0f : effDil)
                    : prevOut;
            } else {
                float invT = 1.0f / float(totV);
                float aAvg = saturate(totA * invT);
                float3 cPre = saturate(totPre * invT);
                bool hasCanvas = (aAvg >= (1.0f / 128.0f));
                float3 cStr = fg;
                if (hasCanvas) {
                    cStr = saturate(cPre / aAvg);
                } else if (!strokeFirstDab && prevOut.a > 1e-4f) {
                    cStr = saturate(prevOut.rgb / prevOut.a);
                }
                if (preserveOpacity && hasCanvas) {
                    aAvg = 1.0f;
                    cPre = cStr;
                }
                float wWake = saturate(float(stWeight15 >> 16) * (1.0f / 32768.0f));
                float mixAAvg = aAvg;
                float3 mixCPre = cPre;
                float3 mixCStr = cStr;
                if (!strokeFirstDab && wWake > 0.0f) {
                    float invW = 1.0f - wWake;
                    mixAAvg = saturate(wWake * prevOut.a + invW * aAvg);
                    mixCPre = saturate(wWake * prevOut.rgb + invW * cPre);
                    if (mixAAvg >= (1.0f / 128.0f)) {
                        mixCStr = saturate(mixCPre / mixAAvg);
                    } else if (prevOut.a > 1e-4f) {
                        mixCStr = saturate(prevOut.rgb / prevOut.a);
                    } else {
                        mixCStr = fg;
                    }
                }
                float3 modRgb = fg;
                if (!transparentFg && mixAAvg >= (1.0f / 128.0f) && (paintMode == 1u || paintMode == 2u)) {
                    modRgb = applyColorMixPaintModeF(fg, mixCStr, mixAAvg, paintMode, maxAlpha);
                }
                float softCap = softOpaqueCap ? min(mixAAvg * saturate(blending), 0.5f) : 0.0f;
                float effKLoad = saturate(kLoadBase * (1.0f - softCap));
                float3 dabRgb;
                float dabA;
                if (transparentFg) {
                    float invD = 1.0f - effDil;
                    dabRgb = mixCPre * invD;
                    dabA = mixAAvg * invD;
                } else {
                    dabA = mixAAvg + (1.0f - mixAAvg) * effDil;
                    float3 cDil = mixCPre + (mixCStr - mixCPre) * effDil;
                    dabRgb = cDil + (dabA * modRgb - cDil) * effKLoad;
                }
                if (strokeFirstDab) {
                    gsWfOut = float4(saturate(dabRgb), saturate(dabA));
                } else {
                    gsWfOut = float4(
                        saturate(prevOut.rgb + saturate(kpRgb) * (dabRgb - prevOut.rgb)),
                        saturate(prevOut.a   + saturate(kpA)   * (dabA   - prevOut.a)));
                }
            }
        }
        GroupMemoryBarrierWithGroupSync();

        float4 outUniform = gsWfOut;
        uint bx = gtid.x * 8u;
        uint by = gtid.y * 8u;
        [unroll] for (uint dy = 0u; dy < 8u; ++dy) {
            [unroll] for (uint dx = 0u; dx < 8u; ++dx) {
                dstReservoir[uint2(bx + dx, by + dy)] = outUniform;
            }
        }
        return;
    }

    if (tid.x >= 64u || tid.y >= 64u) return;
)HLSL"
R"HLSL(
    float2 uv = (float2(tid.xy) + 0.5f) * (1.0f / 64.0f);
    float2 wPos = float2(dabCx, dabCy) + bu * ((2.0f * uv.x - 1.0f) * hw) + bv * ((2.0f * uv.y - 1.0f) * hh);
    float wx = wPos.x;
    float wy = wPos.y;

    // 1. Previous bristle state with spacing-invariant 9-tap Gaussian lateral diffusion.
    float4 prevOut = float4(0.0f, 0.0f, 0.0f, 0.0f);
    if (!isFirstDab) {
        float4 c0 = prevReservoir.SampleLevel(linearClampSampler, uv, 0.0f);
        float effDiffW = (!partialTile || partialFirst) ? diffW : 0.0f;
        if (effDiffW > 1e-5f) {
            const float o = 1.0f / 64.0f;
            float4 blur = c0 * 4.0f;
            blur += prevReservoir.SampleLevel(linearClampSampler, uv + float2(-o,  0.0f), 0.0f) * 2.0f;
            blur += prevReservoir.SampleLevel(linearClampSampler, uv + float2( o,  0.0f), 0.0f) * 2.0f;
            blur += prevReservoir.SampleLevel(linearClampSampler, uv + float2( 0.0f, -o), 0.0f) * 2.0f;
            blur += prevReservoir.SampleLevel(linearClampSampler, uv + float2( 0.0f,  o), 0.0f) * 2.0f;
            blur += prevReservoir.SampleLevel(linearClampSampler, uv + float2(-o, -o), 0.0f);
            blur += prevReservoir.SampleLevel(linearClampSampler, uv + float2( o, -o), 0.0f);
            blur += prevReservoir.SampleLevel(linearClampSampler, uv + float2(-o,  o), 0.0f);
            blur += prevReservoir.SampleLevel(linearClampSampler, uv + float2( o,  o), 0.0f);
            prevOut = lerp(c0, blur * (1.0f / 16.0f), effDiffW);
        } else {
            prevOut = c0;
        }
    }

    if (partialTile) {
        int iwx = int(floor(wx + 0.5f));
        int iwy = int(floor(wy + 0.5f));
        if (iwx < clipX || iwx > maxCx || iwy < clipY || iwy > maxCy) {
            float effDil0 = preserveOpacity ? 1.0f : saturate(kDilute);
            dstReservoir[tid.xy] = isFirstDab
                ? float4(transparentFg ? float3(0.0f, 0.0f, 0.0f) : (float3(fgR, fgG, fgB) * effDil0), transparentFg ? 0.0f : effDil0)
                : prevOut;
            return;
        }
    }

    // 2. Anisotropic local 4-tap anti-aliased canvas footprint sample around wPos.
    float tapOffU = max(0.25f, 0.35f * (2.0f * hw / 64.0f));
    float tapOffV = max(0.25f, 0.35f * (2.0f * hh / 64.0f));
    float sumA = 0.0f;
    float3 sumPre = float3(0.0f, 0.0f, 0.0f);
    uint validTaps = 0u;
    [unroll] for (uint t = 0u; t < 4u; ++t) {
        float ou = ((t & 1u) != 0u) ? tapOffU : -tapOffU;
        float ov = ((t & 2u) != 0u) ? tapOffV : -tapOffV;
        float2 tpPos = wPos + bu * ou + bv * ov;
        int sx = clamp(int(floor(tpPos.x + 0.5f)), clipX, maxCx);
        int sy = clamp(int(floor(tpPos.y + 0.5f)), clipY, maxCy);
        float ta;
        float3 tp;
        if (sampleCanvasTap(sx, sy, ta, tp)) {
            sumA += ta;
            sumPre += tp;
            ++validTaps;
        }
    }

    float3 fg = saturate(float3(fgR, fgG, fgB));
    float effDil = preserveOpacity ? 1.0f : saturate(kDilute);
    if (validTaps == 0u) {
        dstReservoir[tid.xy] = isFirstDab
            ? float4(transparentFg ? float3(0.0f, 0.0f, 0.0f) : (fg * effDil), transparentFg ? 0.0f : effDil)
            : prevOut;
        return;
    }

    float invTaps = 1.0f / float(validTaps);
    float aAvg = saturate(sumA * invTaps);
    float3 cPre = saturate(sumPre * invTaps);

    // 3. Exact bristle-carry model premultiplied bristle mixing step per bristle.
    bool hasCanvas = (aAvg >= (1.0f / 128.0f));
    float3 cStr = fg;
    if (hasCanvas) {
        cStr = saturate(cPre / aAvg);
    } else if (!strokeFirstDab && prevOut.a > 1e-4f) {
        cStr = saturate(prevOut.rgb / prevOut.a);
    }

    if (preserveOpacity && hasCanvas) {
        aAvg = 1.0f;
        cPre = cStr;
    }

    float3 modRgb = fg;
    if (!transparentFg && hasCanvas && (paintMode == 1u || paintMode == 2u)) {
        modRgb = applyColorMixPaintModeF(fg, cStr, aAvg, paintMode, maxAlpha);
    }

    float softCap = softOpaqueCap ? min(aAvg * saturate(blending), 0.5f) : 0.0f;
    float effKLoad = saturate(kLoadBase * (1.0f - softCap));

    float3 dabRgb;
    float dabA;
    if (transparentFg) {
        float invD = 1.0f - effDil;
        dabRgb = cPre * invD;
        dabA = aAvg * invD;
    } else {
        dabA = aAvg + (1.0f - aAvg) * effDil;
        float3 cDil = cPre + (cStr - cPre) * effDil;
        dabRgb = cDil + (dabA * modRgb - cDil) * effKLoad;
    }

    float4 outVal;
    if (strokeFirstDab) {
        outVal = float4(saturate(dabRgb), saturate(dabA));
    } else {
        outVal = float4(
            saturate(prevOut.rgb + saturate(kpRgb) * (dabRgb - prevOut.rgb)),
            saturate(prevOut.a   + saturate(kpA)   * (dabA   - prevOut.a)));
    }
    dstReservoir[tid.xy] = outVal;
}
)HLSL";

inline constexpr char accumulateMultiDab2DShaderText[] =
R"HLSL(
cbuffer MultiDabCB : register(b0) {
    uint tileCount, slotStridePixels, tileOffset, pairOffset;
    uint dabOffset, maxTileW, maxTileH, batchFlags;
};
struct MultiDabTileHeader {
    int slot;
    int tileL;
    int tileT;
    uint packedDim;
    uint pairStart;
    uint pairCount;
    uint dirtyMinXY;
    uint dirtyMaxXY;
};
struct MultiDabTilePair {
    uint dabIdx;
    int subL;
    int subT;
    int subR;
    int subB;
    int origin0X;
    int origin0Y;
    int origin2X;
    int origin2Y;
};
struct BatchDabItem {
    uint tipW, tipH, clampX, clampY;
    int stepX0, stepY0, stepX2, stepY2;
    int rowStepX0, rowStepY0, rowStepX2, rowStepY2;
    uint rowStepFracX0, rowStepFracY0, rowStepFracX2, rowStepFracY2;
    uint inkDensity, targetAlpha, maxMode, textured;
    uint color0, color1, paperStrength, paperInvert;
    int paperW, paperH, paperOffX, paperOffY;
    uint affineDuLo, affineDuHi, affineDvLo, affineDvHi;
    uint tipMode, nonHq, maskEnabled, maskStrideWords;
    int maskBaseX, maskBaseY;
    uint maskWidthPx, maskHeightPx;
    uint colorMixFlags, colorMixFgColorBgr, colorMixSelfMixGainQ15, colorMixPad;
    uint paperFlags;
    int paperParam50, paperEmphMid, paperBcLo;
    int paperBcHi, paperBcOutLo, paperBcOutHi, paperBcSlope;
};
Texture2D<uint> tip0 : register(t0);
Texture2D<uint> paper : register(t1);
StructuredBuffer<MultiDabTileHeader> tileHeaders : register(t2);
StructuredBuffer<uint> maskBuf : register(t3);
StructuredBuffer<MultiDabTilePair> tilePairs : register(t4);
StructuredBuffer<BatchDabItem> batchDabs : register(t5);
Texture2D<uint> tip1 : register(t7);
Texture2D<uint> tip2 : register(t8);
Texture2D<uint> tip3 : register(t9);
Texture2D<uint> tip4 : register(t10);
Texture2D<uint> tip5 : register(t11);
Texture2D<uint> tip6 : register(t12);
Texture2D<uint> tip7 : register(t13);
StructuredBuffer<uint4> colorMixTipState : register(t14);
RWStructuredBuffer<uint2> tilePool : register(u0);

uint loadTipSlot(uint slot, int3 coord) {
    switch (slot) {
        case 1u: return tip1.Load(coord);
        case 2u: return tip2.Load(coord);
        case 3u: return tip3.Load(coord);
        case 4u: return tip4.Load(coord);
        case 5u: return tip5.Load(coord);
        case 6u: return tip6.Load(coord);
        case 7u: return tip7.Load(coord);
        default: return tip0.Load(coord);
    }
}

uint mixColor(uint a, uint b, uint w) {
    uint3 ca = uint3(a & 255u, (a >> 8) & 255u, (a >> 16) & 255u);
    uint3 cb = uint3(b & 255u, (b >> 8) & 255u, (b >> 16) & 255u);
    uint3 c = (ca * (32768u - w) + cb * w + 16384u) >> 15;
    return c.x | (c.y << 8) | (c.z << 16);
}
int wrap(int n, int d) { int r = n % d; return r < 0 ? r + d : r; }
uint multiplyHigh(uint a, uint b) {
    uint p0 = (a & 65535u) * (b & 65535u);
    uint p1 = (a >> 16) * (b & 65535u);
    uint p2 = (a & 65535u) * (b >> 16);
    uint p3 = (a >> 16) * (b >> 16);
    uint middle = (p0 >> 16) + (p1 & 65535u) + (p2 & 65535u);
    return p3 + (p1 >> 16) + (p2 >> 16) + (middle >> 16);
}
uint2 multiplySigned(uint2 a, int b) {
    uint bits = asuint(b);
    return uint2(a.x * bits, multiplyHigh(a.x, bits) + a.y * bits - (b < 0 ? a.x : 0u));
}
uint2 addWide(uint2 a, uint2 b) {
    uint lo = a.x + b.x;
    return uint2(lo, a.y + b.y + (lo < a.x ? 1u : 0u));
}
uint2 subtractWide(uint2 a, uint2 b) {
    return uint2(a.x - b.x, a.y - b.y - (a.x < b.x ? 1u : 0u));
}
int2 paperCoordinateBatch(uint2 pos, BatchDabItem d) {
    int x = asint(pos.x + asuint(d.paperOffX));
    int y = asint(pos.y + asuint(d.paperOffY));
    uint2 du = uint2(d.affineDuLo, d.affineDuHi);
    uint2 dv = uint2(d.affineDvLo, d.affineDvHi);
    uint2 u = subtractWide(multiplySigned(du, x), multiplySigned(dv, y));
    uint2 v = addWide(multiplySigned(dv, x), multiplySigned(du, y));
    return int2(wrap(asint(u.y), d.paperW), wrap(asint(v.y), d.paperH));
}

[numthreads(8, 8, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    if (tid.z >= tileCount) return;
    MultiDabTileHeader th = tileHeaders[tileOffset + tid.z];
    if (th.slot < 0 || th.pairCount == 0u) return;

    uint cW = th.packedDim & 0xFFFFu;
    uint cH = (th.packedDim >> 16) & 0xFFFFu;
    uint dX0 = th.dirtyMinXY & 0xFFFFu;
    uint dY0 = (th.dirtyMinXY >> 16) & 0xFFFFu;
    uint dX1 = th.dirtyMaxXY & 0xFFFFu;
    uint dY1 = (th.dirtyMaxXY >> 16) & 0xFFFFu;
    uint localX = dX0 + tid.x;
    uint localY = dY0 + tid.y;
    if (localX >= dX1 || localY >= dY1 || localX >= cW || localY >= cH) return;

    int cx = th.tileL + int(localX);
    int cy = th.tileT + int(localY);
    uint index = uint(th.slot) * slotStridePixels + localY * cW + localX;

    uint2 acc = uint2(0u, 0u);
    bool loaded = false;
    bool modified = false;
    const bool uniformPaper = (batchFlags & 1u) != 0u;
    const bool uniformMask = (batchFlags & 2u) != 0u;
    if (uniformMask) {
        BatchDabItem d0 = batchDabs[dabOffset];
        if (d0.maskEnabled != 0u) {
            int rmx = cx - d0.maskBaseX;
            int rmy = cy - d0.maskBaseY;
            if (rmx < 0 || rmy < 0 || uint(rmx) >= d0.maskWidthPx || uint(rmy) >= d0.maskHeightPx) return;
            uint byteIdx = uint(rmx) >> 3;
            uint word = maskBuf[uint(rmy) * d0.maskStrideWords + (byteIdx >> 2)];
            uint maskByte = (word >> ((byteIdx & 3u) * 8u)) & 255u;
            if ((maskByte & (0x80u >> (uint(rmx) & 7u))) == 0u) return;
        }
    }
    bool cachedPaperValid = false;
    int cachedPaperDensity = 0;

    for (uint p = 0u; p < th.pairCount; ++p) {
        MultiDabTilePair pair = tilePairs[pairOffset + th.pairStart + p];
        if (cx < pair.subL || cy < pair.subT || cx >= pair.subR || cy >= pair.subB) continue;

        BatchDabItem d = batchDabs[dabOffset + pair.dabIdx];
        if (!uniformMask && d.maskEnabled != 0u) {
            int rmx = cx - d.maskBaseX;
            int rmy = cy - d.maskBaseY;
            if (rmx < 0 || rmy < 0 || uint(rmx) >= d.maskWidthPx || uint(rmy) >= d.maskHeightPx) continue;
            uint byteIdx = uint(rmx) >> 3;
            uint word = maskBuf[uint(rmy) * d.maskStrideWords + (byteIdx >> 2)];
            uint maskByte = (word >> ((byteIdx & 3u) * 8u)) & 255u;
            if ((maskByte & (0x80u >> (uint(rmx) & 7u))) == 0u) continue;
        }

        uint localTidX = uint(cx - pair.subL);
        uint localTidY = uint(cy - pair.subT);
        uint2 base0 = asuint(int2(pair.origin0X, pair.origin0Y)) + asuint(int2(d.rowStepX0, d.rowStepY0)) * localTidY +
                      uint2(multiplyHigh(d.rowStepFracX0, localTidY), multiplyHigh(d.rowStepFracY0, localTidY));
        uint2 base2 = asuint(int2(pair.origin2X, pair.origin2Y)) + asuint(int2(d.rowStepX2, d.rowStepY2)) * localTidY +
                      uint2(multiplyHigh(d.rowStepFracX2, localTidY), multiplyHigh(d.rowStepFracY2, localTidY));
        uint2 delta0 = asuint(int2(d.stepX0, d.stepY0));
        uint2 delta2 = asuint(int2(d.stepX2, d.stepY2));

        uint tMode = d.tipMode & 3u;
        uint tipSlot = (d.tipMode >> 12) & 7u;
        uint coverage = 0u;
        uint color = d.color0 & 0x00ffffffu;
        if (d.nonHq != 0u) {
            int2 xy = asint(base0 + delta0 * localTidX) >> 15;
            if (d.clampX != 0u) xy.x = clamp(xy.x, 0, int(d.tipW) - 1);
            if (d.clampY != 0u) xy.y = clamp(xy.y, 0, int(d.tipH) - 1);
            uint value = 0u;
            if (xy.x >= 0 && xy.y >= 0 && xy.x < int(d.tipW) && xy.y < int(d.tipH))
                value = loadTipSlot(tipSlot, int3(xy.x, xy.y, 0));
            uint a = value & 255u;
            if (a == 0u) continue;
            coverage = (a * d.inkDensity) / 255u;
            if (coverage == 0u) continue;
            if (tMode == 0u) {
                uint g = (value >> 8) & 255u;
                color = mixColor(d.color0, d.color1, (g * 257u + 1u) >> 1);
            } else if (tMode == 2u) {
                color = (value >> 8) & 0x00ffffffu;
            }
        } else {
            uint sum = 0u, count = 0u;
            uint acc0 = 0u, acc1 = 0u, acc2 = 0u;
            [unroll] for (uint j = 0u; j < 4u; ++j) {
                uint2 b = j < 2u ? base0 : base2;
                uint2 dlt = j < 2u ? delta0 : delta2;
                int2 xy = asint(b + dlt * (2u * localTidX + (j & 1u))) >> 15;
                if (d.clampX != 0u) xy.x = clamp(xy.x, 0, int(d.tipW) - 1);
                if (d.clampY != 0u) xy.y = clamp(xy.y, 0, int(d.tipH) - 1);
                uint value = 0u;
                if (xy.x >= 0 && xy.y >= 0 && xy.x < int(d.tipW) && xy.y < int(d.tipH))
                    value = loadTipSlot(tipSlot, int3(xy.x, xy.y, 0));
                uint a = value & 255u;
                if (a != 0u) {
                    sum += a;
                    ++count;
                    if (tMode == 0u) {
                        acc0 += (value >> 8) & 255u;
                    } else if (tMode == 2u) {
                        acc0 += (value >> 8) & 255u;
                        acc1 += (value >> 16) & 255u;
                        acc2 += (value >> 24) & 255u;
                    }
                }
            }
            coverage = (sum * d.inkDensity) / 1020u;
            if (coverage == 0u) continue;
            if (tMode == 0u) {
                uint gray = count != 0u ? acc0 / count : 0u;
                color = mixColor(d.color0, d.color1, (gray * 257u + 1u) >> 1);
            } else if (tMode == 2u) {
                uint cb = count != 0u ? acc0 / count : 0u;
                uint cg = count != 0u ? acc1 / count : 0u;
                uint cr = count != 0u ? acc2 / count : 0u;
                color = cb | (cg << 8) | (cr << 16);
            }
        }

        if (d.textured != 0u) {
            int pDens = 0;
            if (uniformPaper && cachedPaperValid) {
                pDens = cachedPaperDensity;
            } else {
                uint pg = ptSamplePaperAt(paper, uint2(asuint(cx), asuint(cy)), d.paperOffX, d.paperOffY,
                                          uint4(d.affineDuLo, d.affineDuHi, d.affineDvLo, d.affineDvHi),
                                          d.paperW, d.paperH, d.paperFlags);
                pDens = ptComputeDensity(pg, d.paperInvert, d.paperStrength, d.paperFlags, d.paperEmphMid,
                                         d.paperBcLo, d.paperBcHi, d.paperBcOutLo, d.paperBcOutHi, d.paperBcSlope);
                if (uniformPaper) {
                    cachedPaperDensity = pDens;
                    cachedPaperValid = true;
                }
            }
            coverage = ptApplyMode(coverage, pDens, d.paperStrength, d.paperFlags, d.paperParam50, d.paperEmphMid);
        }
        uint scaled = min(d.targetAlpha * coverage, 0x40000000u);
        uint alpha = scaled >> 15;
        if (alpha == 0u) continue;

        if (!loaded) {
            acc = tilePool[index];
            loaded = true;
        }
        uint prior = acc.x & 0xFFFFu;
        uint colorMixMode = d.colorMixFlags & 3u;
        bool colorMixSelfMix = (colorMixMode != 0u) && ((d.colorMixFlags & 4u) != 0u);
        if (!colorMixSelfMix) {
            if (d.maxMode != 0u) {
                if (alpha <= prior) continue;
                prior = alpha;
            } else if (prior == 0u || alpha == 32768u) {
                prior = alpha;
            } else {
                if (prior < d.targetAlpha) prior += ((d.targetAlpha - prior) * coverage) >> 15;
                if (prior != alpha) color = mixColor(acc.y, color, scaled / prior);
            }
            acc = uint2(prior, (acc.y & 0xff000000u) | (color & 0x00ffffffu));
        } else {
            uint4 tipInfo  = colorMixTipState[1];
            uint4 tipExtra = colorMixTipState[2];
            uint paintBgr  = (tipInfo.y != 0u) ? (tipInfo.x & 0x00FFFFFFu) : (d.colorMixFgColorBgr & 0x00FFFFFFu);
            uint tipOutA15 = (tipInfo.y != 0u) ? ((tipExtra.y >> 16) & 0xFFFFu) : 32768u;
            uint effCoverage = coverage;
            if (tipOutA15 < 32768u) {
                effCoverage = (coverage * tipOutA15 + 16384u) >> 15;
)HLSL"
R"HLSL(                scaled = min(d.targetAlpha * effCoverage, 0x40000000u);
                alpha  = scaled >> 15;
                if (alpha == 0u) continue;
            }
            uint baseKnownBit = (tipInfo.z != 0u) ? 0x40000000u : 0u;
            uint dabBgr = applyColorMixTipTint8(color, d.colorMixFgColorBgr, paintBgr, (d.colorMixFlags & 8u) != 0u);
            uint oldPrior = prior;
            uint newPrior = oldPrior;
            uint outColor = dabBgr;
            if (d.maxMode != 0u) {
                newPrior = max(oldPrior, alpha);
                if (oldPrior != 0u) {
                    uint effPrior = oldPrior;
                    if (effPrior < d.targetAlpha) effPrior += ((d.targetAlpha - effPrior) * effCoverage) >> 15;
                    uint w = min(32768u, scaled / max(effPrior, 1u));
                    outColor = mixColorColorMix(acc.y, dabBgr, w);
                }
            } else if (oldPrior == 0u || alpha == 32768u) {
                newPrior = max(oldPrior, alpha);
            } else {
                if (newPrior < d.targetAlpha) newPrior += ((d.targetAlpha - newPrior) * effCoverage) >> 15;
                if (newPrior != alpha) outColor = mixColorColorMix(acc.y, dabBgr, scaled / newPrior);
            }
            acc = uint2(newPrior & 0xFFFFu, 0x80000000u | baseKnownBit | (outColor & 0x00FFFFFFu));
        }
        modified = true;
    }

    if (modified) {
        tilePool[index] = acc;
    }
}
)HLSL";

inline constexpr char accumulateMultiDab2DMipShaderText[] =
R"HLSL(
cbuffer MultiDabCB : register(b0) {
    uint tileCount, slotStridePixels, tileOffset, pairOffset;
    uint dabOffset, maxTileW, maxTileH, batchFlags;
};
struct MultiDabTileHeader {
    int slot;
    int tileL;
    int tileT;
    uint packedDim;
    uint pairStart;
    uint pairCount;
    uint dirtyMinXY;
    uint dirtyMaxXY;
};
struct MultiDabTilePair {
    uint dabIdx;
    int subL;
    int subT;
    int subR;
    int subB;
    int origin0X;
    int origin0Y;
    int origin2X;
    int origin2Y;
};
struct BatchDabItem {
    uint tipW, tipH, clampX, clampY;
    int stepX0, stepY0, stepX2, stepY2;
    int rowStepX0, rowStepY0, rowStepX2, rowStepY2;
    uint rowStepFracX0, rowStepFracY0, rowStepFracX2, rowStepFracY2;
    uint inkDensity, targetAlpha, maxMode, textured;
    uint color0, color1, paperStrength, paperInvert;
    int paperW, paperH, paperOffX, paperOffY;
    uint affineDuLo, affineDuHi, affineDvLo, affineDvHi;
    uint tipMode, nonHq, maskEnabled, maskStrideWords;
    int maskBaseX, maskBaseY;
    uint maskWidthPx, maskHeightPx;
    uint colorMixFlags, colorMixFgColorBgr, colorMixSelfMixGainQ15, colorMixPad;
    uint paperFlags;
    int paperParam50, paperEmphMid, paperBcLo;
    int paperBcHi, paperBcOutLo, paperBcOutHi, paperBcSlope;
};
Texture2D<float4> tipMip0 : register(t0);
Texture2D<uint> paper : register(t1);
StructuredBuffer<MultiDabTileHeader> tileHeaders : register(t2);
StructuredBuffer<uint> maskBuf : register(t3);
StructuredBuffer<MultiDabTilePair> tilePairs : register(t4);
StructuredBuffer<BatchDabItem> batchDabs : register(t5);
Texture2D<float4> paperMip : register(t6);
Texture2D<float4> tipMip1 : register(t7);
Texture2D<float4> tipMip2 : register(t8);
Texture2D<float4> tipMip3 : register(t9);
Texture2D<float4> tipMip4 : register(t10);
Texture2D<float4> tipMip5 : register(t11);
Texture2D<float4> tipMip6 : register(t12);
Texture2D<float4> tipMip7 : register(t13);
StructuredBuffer<uint4> colorMixTipState : register(t14);
SamplerState linearClamp : register(s0);
SamplerState linearWrap : register(s1);
RWStructuredBuffer<uint2> tilePool : register(u0);

float4 sampleTipMipSlot(uint slot, float2 uv, float lod) {
    switch (slot) {
        case 1u: return tipMip1.SampleLevel(linearClamp, uv, lod);
        case 2u: return tipMip2.SampleLevel(linearClamp, uv, lod);
        case 3u: return tipMip3.SampleLevel(linearClamp, uv, lod);
        case 4u: return tipMip4.SampleLevel(linearClamp, uv, lod);
        case 5u: return tipMip5.SampleLevel(linearClamp, uv, lod);
        case 6u: return tipMip6.SampleLevel(linearClamp, uv, lod);
        case 7u: return tipMip7.SampleLevel(linearClamp, uv, lod);
        default: return tipMip0.SampleLevel(linearClamp, uv, lod);
    }
}

uint mixColor(uint a, uint b, uint w) {
    uint3 ca = uint3(a & 255u, (a >> 8) & 255u, (a >> 16) & 255u);
    uint3 cb = uint3(b & 255u, (b >> 8) & 255u, (b >> 16) & 255u);
    uint3 c = (ca * (32768u - w) + cb * w + 16384u) >> 15;
    return c.x | (c.y << 8) | (c.z << 16);
}
int wrap(int n, int d) { int r = n % d; return r < 0 ? r + d : r; }
uint multiplyHigh(uint a, uint b) {
    uint p0 = (a & 65535u) * (b & 65535u);
    uint p1 = (a >> 16) * (b & 65535u);
    uint p2 = (a & 65535u) * (b >> 16);
    uint p3 = (a >> 16) * (b >> 16);
    uint middle = (p0 >> 16) + (p1 & 65535u) + (p2 & 65535u);
    return p3 + (p1 >> 16) + (p2 >> 16) + (middle >> 16);
}
uint2 multiplySigned(uint2 a, int b) {
    uint bits = asuint(b);
    return uint2(a.x * bits, multiplyHigh(a.x, bits) + a.y * bits - (b < 0 ? a.x : 0u));
}
uint2 addWide(uint2 a, uint2 b) {
    uint lo = a.x + b.x;
    return uint2(lo, a.y + b.y + (lo < a.x ? 1u : 0u));
}
uint2 subtractWide(uint2 a, uint2 b) {
    return uint2(a.x - b.x, a.y - b.y - (a.x < b.x ? 1u : 0u));
}
int2 paperCoordinateBatch(uint2 pos, BatchDabItem d) {
    int x = asint(pos.x + asuint(d.paperOffX));
    int y = asint(pos.y + asuint(d.paperOffY));
    uint2 du = uint2(d.affineDuLo, d.affineDuHi);
    uint2 dv = uint2(d.affineDvLo, d.affineDvHi);
    uint2 u = subtractWide(multiplySigned(du, x), multiplySigned(dv, y));
    uint2 v = addWide(multiplySigned(dv, x), multiplySigned(du, y));
    return int2(wrap(asint(u.y), d.paperW), wrap(asint(v.y), d.paperH));
}
float4 sampleCatmullRom5(uint tipSlot, float2 tc, float2 invSize) {
    float2 pos = tc - 0.5;
    float2 tc1 = floor(pos);
    float2 f = pos - tc1;
    float2 f2 = f * f;
    float2 f3 = f2 * f;

    float2 w0 = f2 - 0.5 * (f3 + f);
    float2 w1 = 1.5 * f3 - 2.5 * f2 + 1.0;
    float2 w3 = 0.5 * (f3 - f2);
    float2 w2 = 1.0 - w0 - w1 - w3;

    float2 w12 = w1 + w2;
    float2 uv0 = (tc1 - 0.5) * invSize;
    float2 uv3 = (tc1 + 2.5) * invSize;
    float2 uv12 = (tc1 + 0.5 + w2 / w12) * invSize;

    float4 acc = float4(0.0, 0.0, 0.0, 0.0);
    acc += sampleTipMipSlot(tipSlot, float2(uv12.x, uv0.y),  0.0) * (w12.x * w0.y);
    acc += sampleTipMipSlot(tipSlot, float2(uv0.x,  uv12.y), 0.0) * (w0.x  * w12.y);
    acc += sampleTipMipSlot(tipSlot, float2(uv12.x, uv12.y), 0.0) * (w12.x * w12.y);
    acc += sampleTipMipSlot(tipSlot, float2(uv3.x,  uv12.y), 0.0) * (w3.x  * w12.y);
    acc += sampleTipMipSlot(tipSlot, float2(uv12.x, uv3.y),  0.0) * (w12.x * w3.y);

    float wSum = w12.x * w12.y + (w0.x + w3.x) * w12.y + w12.x * (w0.y + w3.y);
    float4 res = acc / wSum;
    if (res.a > 1.0) {
        res *= (1.0 / res.a);
    }
    res.a = saturate(res.a);
    res.rgb = clamp(res.rgb, 0.0, res.a);
    return res;
}

[numthreads(8, 8, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    if (tid.z >= tileCount) return;
    MultiDabTileHeader th = tileHeaders[tileOffset + tid.z];
    if (th.slot < 0 || th.pairCount == 0u) return;

    uint cW = th.packedDim & 0xFFFFu;
    uint cH = (th.packedDim >> 16) & 0xFFFFu;
    uint dX0 = th.dirtyMinXY & 0xFFFFu;
    uint dY0 = (th.dirtyMinXY >> 16) & 0xFFFFu;
    uint dX1 = th.dirtyMaxXY & 0xFFFFu;
    uint dY1 = (th.dirtyMaxXY >> 16) & 0xFFFFu;
    uint localX = dX0 + tid.x;
    uint localY = dY0 + tid.y;
    if (localX >= dX1 || localY >= dY1 || localX >= cW || localY >= cH) return;

    int cx = th.tileL + int(localX);
    int cy = th.tileT + int(localY);
    uint index = uint(th.slot) * slotStridePixels + localY * cW + localX;

    uint2 acc = uint2(0u, 0u);
    bool loaded = false;
    bool modified = false;
    const bool uniformPaper = (batchFlags & 1u) != 0u;
    const bool uniformMask = (batchFlags & 2u) != 0u;
    if (uniformMask) {
        BatchDabItem d0 = batchDabs[dabOffset];
        if (d0.maskEnabled != 0u) {
            int rmx = cx - d0.maskBaseX;
            int rmy = cy - d0.maskBaseY;
            if (rmx < 0 || rmy < 0 || uint(rmx) >= d0.maskWidthPx || uint(rmy) >= d0.maskHeightPx) return;
            uint byteIdx = uint(rmx) >> 3;
            uint word = maskBuf[uint(rmy) * d0.maskStrideWords + (byteIdx >> 2)];
            uint maskByte = (word >> ((byteIdx & 3u) * 8u)) & 255u;
            if ((maskByte & (0x80u >> (uint(rmx) & 7u))) == 0u) return;
        }
    }
    bool cachedPaperValid = false;
    int cachedPaperDensity = 0;

    for (uint p = 0u; p < th.pairCount; ++p) {
        MultiDabTilePair pair = tilePairs[pairOffset + th.pairStart + p];
        if (cx < pair.subL || cy < pair.subT || cx >= pair.subR || cy >= pair.subB) continue;

        BatchDabItem d = batchDabs[dabOffset + pair.dabIdx];
        if (!uniformMask && d.maskEnabled != 0u) {
            int rmx = cx - d.maskBaseX;
            int rmy = cy - d.maskBaseY;
            if (rmx < 0 || rmy < 0 || uint(rmx) >= d.maskWidthPx || uint(rmy) >= d.maskHeightPx) continue;
            uint byteIdx = uint(rmx) >> 3;
            uint word = maskBuf[uint(rmy) * d.maskStrideWords + (byteIdx >> 2)];
            uint maskByte = (word >> ((byteIdx & 3u) * 8u)) & 255u;
            if ((maskByte & (0x80u >> (uint(rmx) & 7u))) == 0u) continue;
        }

        uint localTidX = uint(cx - pair.subL);
        uint localTidY = uint(cy - pair.subT);
        uint2 base0 = asuint(int2(pair.origin0X, pair.origin0Y)) + asuint(int2(d.rowStepX0, d.rowStepY0)) * localTidY +
                      uint2(multiplyHigh(d.rowStepFracX0, localTidY), multiplyHigh(d.rowStepFracY0, localTidY));
        uint2 base2 = asuint(int2(pair.origin2X, pair.origin2Y)) + asuint(int2(d.rowStepX2, d.rowStepY2)) * localTidY +
                      uint2(multiplyHigh(d.rowStepFracX2, localTidY), multiplyHigh(d.rowStepFracY2, localTidY));
        uint2 delta0 = asuint(int2(d.stepX0, d.stepY0));
        uint2 delta2 = asuint(int2(d.stepX2, d.stepY2));

        float2 p0 = float2(asint(base0 + delta0 * (2u * localTidX)));
        float2 p1 = float2(asint(base0 + delta0 * (2u * localTidX + 1u)));
        float2 p2 = float2(asint(base2 + delta2 * (2u * localTidX)));
        float2 p3 = float2(asint(base2 + delta2 * (2u * localTidX + 1u)));

        float2 stepPxX = float2(float(d.stepX0) * 2.0, float(d.stepY0) * 2.0) * (1.0 / 32768.0);
        float2 stepPxY = float2(float(d.rowStepX0), float(d.rowStepY0)) * (1.0 / 32768.0);
        float2 texCoord = (p0 + p1 + p2 + p3) * (0.25 / 32768.0) + 0.25 * (stepPxX + stepPxY);

        if ((!d.clampX && (texCoord.x < 0.0 || texCoord.x >= float(d.tipW))) ||
            (!d.clampY && (texCoord.y < 0.0 || texCoord.y >= float(d.tipH)))) {
            continue;
        }

        uint mode = d.tipMode & 3u;
        uint tipSlot = (d.tipMode >> 12) & 7u;
        bool crisp = (d.tipMode & 0x100u) != 0u;
        float rho = max(length(stepPxX), length(stepPxY));
        float2 invTipSize = float2(1.0 / float(d.tipW), 1.0 / float(d.tipH));
        float4 m;
        if (crisp && rho <= 1.25) {
            m = sampleCatmullRom5(tipSlot, texCoord, invTipSize);
        } else {
            float lod = crisp ? max(0.0, log2(max(rho, 1.0)) - 0.30)
                              : max(0.0, log2(max(rho, 1.0)));
            m = sampleTipMipSlot(tipSlot, texCoord * invTipSize, lod);
        }
        if (m.a <= 1e-4) continue;

        uint coverage = min(32768u, uint(m.a * float(d.inkDensity) + 0.5));
        if (coverage == 0u) continue;

        uint color = d.color0 & 0x00ffffffu;
        if (mode == 0u) {
            float gNorm = saturate(m.r / max(m.a, 1e-5));
            uint gray = uint(gNorm * 255.0 + 0.5);
            color = mixColor(d.color0, d.color1, (gray * 257u + 1u) >> 1);
        } else if (mode == 2u) {
            float invA = 1.0 / max(m.a, 1e-5);
            uint cb = uint(saturate(m.r * invA) * 255.0 + 0.5);
            uint cg = uint(saturate(m.g * invA) * 255.0 + 0.5);
            uint cr = uint(saturate(m.b * invA) * 255.0 + 0.5);
            color = cb | (cg << 8) | (cr << 16);
        }

        if (d.textured != 0u) {
            int pDens = 0;
            if (uniformPaper && cachedPaperValid) {
                pDens = cachedPaperDensity;
            } else {
                uint pg = 0u;
                if ((d.tipMode & 0x200u) != 0u) {
                    int px = asint(asuint(cx) + asuint(d.paperOffX));
                    int py = asint(asuint(cy) + asuint(d.paperOffY));
                    uint2 du = uint2(d.affineDuLo, d.affineDuHi);
                    uint2 dv = uint2(d.affineDvLo, d.affineDvHi);
                    uint2 uu = subtractWide(multiplySigned(du, px), multiplySigned(dv, py));
                    uint2 vv = addWide(multiplySigned(dv, px), multiplySigned(du, py));
                    float uTex = float(wrap(asint(uu.y), d.paperW)) + float(uu.x) * (1.0 / 4294967296.0) + 0.5;
                    float vTex = float(wrap(asint(vv.y), d.paperH)) + float(vv.x) * (1.0 / 4294967296.0) + 0.5;
                    float duF = float(asint(d.affineDuHi)) + float(d.affineDuLo) * (1.0 / 4294967296.0);
                    float dvF = float(asint(d.affineDvHi)) + float(d.affineDvLo) * (1.0 / 4294967296.0);
                    float paperRho = length(float2(duF, dvF));
                    float paperLod = max(0.0, log2(max(paperRho, 1.0)) - 0.25);
)HLSL"
R"HLSL(                    float pVal = paperMip.SampleLevel(linearWrap, float2(uTex / float(d.paperW), vTex / float(d.paperH)), paperLod).a;
                    pg = uint(saturate(pVal) * 255.0 + 0.5);
                } else {
                    pg = ptSamplePaperAt(paper, uint2(asuint(cx), asuint(cy)), d.paperOffX, d.paperOffY,
                                         uint4(d.affineDuLo, d.affineDuHi, d.affineDvLo, d.affineDvHi),
                                         d.paperW, d.paperH, d.paperFlags);
                }
                pDens = ptComputeDensity(pg, d.paperInvert, d.paperStrength, d.paperFlags, d.paperEmphMid,
                                         d.paperBcLo, d.paperBcHi, d.paperBcOutLo, d.paperBcOutHi, d.paperBcSlope);
                if (uniformPaper) {
                    cachedPaperDensity = pDens;
                    cachedPaperValid = true;
                }
            }
            coverage = ptApplyMode(coverage, pDens, d.paperStrength, d.paperFlags, d.paperParam50, d.paperEmphMid);
        }
        uint scaled = min(d.targetAlpha * coverage, 0x40000000u);
        uint alpha = scaled >> 15;
        if (alpha == 0u) continue;

        if (!loaded) {
            acc = tilePool[index];
            loaded = true;
        }
        uint prior = acc.x & 0xFFFFu;
        uint colorMixMode = d.colorMixFlags & 3u;
        bool colorMixSelfMix = (colorMixMode != 0u) && ((d.colorMixFlags & 4u) != 0u);
        if (!colorMixSelfMix) {
            if (d.maxMode != 0u) {
                if (alpha <= prior) continue;
                prior = alpha;
            } else if (prior == 0u || alpha == 32768u) {
                prior = alpha;
            } else {
                if (prior < d.targetAlpha) prior += ((d.targetAlpha - prior) * coverage) >> 15;
                if (prior != alpha) color = mixColor(acc.y, color, scaled / prior);
            }
            acc = uint2(prior, (acc.y & 0xff000000u) | (color & 0x00ffffffu));
        } else {
            uint4 tipInfo  = colorMixTipState[1];
            uint4 tipExtra = colorMixTipState[2];
            uint paintBgr  = (tipInfo.y != 0u) ? (tipInfo.x & 0x00FFFFFFu) : (d.colorMixFgColorBgr & 0x00FFFFFFu);
            uint tipOutA15 = (tipInfo.y != 0u) ? ((tipExtra.y >> 16) & 0xFFFFu) : 32768u;
            uint effCoverage = coverage;
            if (tipOutA15 < 32768u) {
                effCoverage = (coverage * tipOutA15 + 16384u) >> 15;
                scaled = min(d.targetAlpha * effCoverage, 0x40000000u);
                alpha  = scaled >> 15;
                if (alpha == 0u) continue;
            }
            uint baseKnownBit = (tipInfo.z != 0u) ? 0x40000000u : 0u;
            uint dabBgr = applyColorMixTipTint8(color, d.colorMixFgColorBgr, paintBgr, (d.colorMixFlags & 8u) != 0u);
            uint oldPrior = prior;
            uint newPrior = oldPrior;
            uint outColor = dabBgr;
            if (d.maxMode != 0u) {
                newPrior = max(oldPrior, alpha);
                if (oldPrior != 0u) {
                    uint effPrior = oldPrior;
                    if (effPrior < d.targetAlpha) effPrior += ((d.targetAlpha - effPrior) * effCoverage) >> 15;
                    uint w = min(32768u, scaled / max(effPrior, 1u));
                    outColor = mixColorColorMix(acc.y, dabBgr, w);
                }
            } else if (oldPrior == 0u || alpha == 32768u) {
                newPrior = max(oldPrior, alpha);
            } else {
                if (newPrior < d.targetAlpha) newPrior += ((d.targetAlpha - newPrior) * effCoverage) >> 15;
                if (newPrior != alpha) outColor = mixColorColorMix(acc.y, dabBgr, scaled / newPrior);
            }
            acc = uint2(newPrior & 0xFFFFu, 0x80000000u | baseKnownBit | (outColor & 0x00FFFFFFu));
        }
        modified = true;
    }

    if (modified) {
        tilePool[index] = acc;
    }
}
)HLSL";

inline constexpr char accumulateWetM1ShaderText[] =
R"HLSL(
cbuffer DabWetM1CB : register(b0) {
    int clipX, clipY;
    uint width, height;

    uint tipW, tipH, clampX, clampY;

    int origin0X, origin0Y, origin2X, origin2Y;
    int stepX0, stepY0, stepX2, stepY2;
    int rowStepX0, rowStepY0, rowStepX2, rowStepY2;
    uint rowStepFracX0, rowStepFracY0, rowStepFracX2, rowStepFracY2;

    uint inkDensity, paintAlpha, textured, paperStrength;
    uint brushR, brushG, brushB, paperInvert;

    int paperW, paperH, paperOffX, paperOffY;
    uint affineDuLo, affineDuHi, affineDvLo, affineDvHi;

    int gridOriginX, gridOriginY;
    uint tileW, tileH;

    uint gridCols, gridRows, slotStridePixels, tileMapOffset;

    uint nonHq, maskEnabled, maskStrideWords, perceptualMode;

    int maskBaseX, maskBaseY;
    uint maskWidthPx, maskHeightPx;

    uint perceptualBrightness, hasStrokeMask, strokeMaskAccum, paintAmt;
    uint alphaAmt, brushPercep0, brushPercep1, brushPercep2;

    int blurOriginX, blurOriginY, blurDim, blurSubX;
    int blurSubY;
    uint blurSubW, blurSubH, colorMixPaintMode;
    uint paperFlags;
    int paperParam50, paperEmphMid, paperBcLo;
    int paperBcHi, paperBcOutLo, paperBcOutHi, paperBcSlope;
    uint colorMixFgColorBgr, colorMixExtraFlags, colorMixPad0, colorMixPad1;
};

struct TileGridCell {
    int slot;
    int subL;
    int subT;
    int useCellOrigin;
    int origin0X;
    int origin0Y;
    int origin2X;
    int origin2Y;
    int subR;
    int subB;
    uint cellW;
    uint cellH;
};

Texture2D<uint> tip : register(t0);
Texture2D<uint> paper : register(t1);
StructuredBuffer<TileGridCell> tileMap : register(t2);
StructuredBuffer<uint> maskBuf : register(t3);
Buffer<uint> perceptualLut16 : register(t4);
StructuredBuffer<uint2> blurBuf : register(t5);
RWStructuredBuffer<uint3> wetTilePool : register(u0);

int wrap(int n, int d) { int r = n % d; return r < 0 ? r + d : r; }
uint multiplyHigh(uint a, uint b) {
    uint p0 = (a & 65535u) * (b & 65535u);
    uint p1 = (a >> 16) * (b & 65535u);
    uint p2 = (a & 65535u) * (b >> 16);
    uint p3 = (a >> 16) * (b >> 16);
    uint middle = (p0 >> 16) + (p1 & 65535u) + (p2 & 65535u);
    return p3 + (p1 >> 16) + (p2 >> 16) + (middle >> 16);
}
uint2 multiplySigned(uint2 a, int b) {
    uint bits = asuint(b);
    return uint2(a.x * bits, multiplyHigh(a.x, bits) + a.y * bits - (b < 0 ? a.x : 0u));
}
uint2 addWide(uint2 a, uint2 b) {
    uint lo = a.x + b.x;
    return uint2(lo, a.y + b.y + (lo < a.x ? 1u : 0u));
}
uint2 subtractWide(uint2 a, uint2 b) {
    return uint2(a.x - b.x, a.y - b.y - (a.x < b.x ? 1u : 0u));
}
int2 paperCoordinate(uint2 pos) {
    int x = asint(pos.x + asuint(paperOffX));
    int y = asint(pos.y + asuint(paperOffY));
    uint2 du = uint2(affineDuLo, affineDuHi);
    uint2 dv = uint2(affineDvLo, affineDvHi);
    uint2 u = subtractWide(multiplySigned(du, x), multiplySigned(dv, y));
    uint2 v = addWide(multiplySigned(dv, x), multiplySigned(du, y));
    return int2(wrap(asint(u.y), paperW), wrap(asint(v.y), paperH));
}

uint3 perceptualFwd(uint r16, uint g16, uint b16, uint brightness) {
    uint bi = min(brightness, 4u) * 32769u;
    uint t0 = perceptualLut16[bi + ((r16 + (r16 & 1u)) >> 1)];
    uint t1 = perceptualLut16[bi + ((g16 + (g16 & 1u)) >> 1)];
    uint t2 = perceptualLut16[bi + ((b16 + (b16 & 1u)) >> 1)];

    uint c0 = min((10287u * t0 + 20957u * t1 +  1525u * t2 + 16384u) >> 15, 32768u);
    uint c1 = min(( 5089u * t0 + 24837u * t1 +  2842u * t2 + 16384u) >> 15, 32768u);
    uint c2 = min((  581u * t0 +  3587u * t1 + 28605u * t2 + 16384u) >> 15, 32768u);

    uint o0 = (perceptualLut16[5u * 32769u + c0] * 65535u + 16384u) >> 15;
    uint o1 = (perceptualLut16[5u * 32769u + c1] * 65535u + 16384u) >> 15;
    uint o2 = (perceptualLut16[5u * 32769u + c2] * 65535u + 16384u) >> 15;
    return uint3(o0, o1, o2);
}

uint invMatRowClamp(int hi0, int hi1, int hi2, uint lo0, uint lo1, uint lo2, uint t0, uint t1, uint t2) {
    int sumHi = hi0 * int(t0) + hi1 * int(t1) + hi2 * int(t2);
    uint sumLo = lo0 * t0 + lo1 * t1 + lo2 * t2 + 16384u;
    int q = sumHi + int(sumLo >> 15);
    return uint(clamp(q, 0, 32768));
}

uint3 perceptualInv(uint c0, uint c1, uint c2, uint brightness) {
    uint bi = min(brightness, 4u);
    uint t0 = perceptualLut16[6u * 32769u + ((c0 + (c0 & 1u)) >> 1)];
    uint t1 = perceptualLut16[6u * 32769u + ((c1 + (c1 & 1u)) >> 1)];
    uint t2 = perceptualLut16[6u * 32769u + ((c2 + (c2 & 1u)) >> 1)];

    uint k0 = invMatRowClamp( 5, -5,  0, 15476u, 11736u,  5555u, t0, t1, t2);
    uint k1 = invMatRowClamp(-2,  2, -1, 28682u,  9586u, 27269u, t0, t1, t2);
    uint k2 = invMatRowClamp( 0, -1,  1,   981u, 26436u,  5346u, t0, t1, t2);

    uint tbl = (7u + bi) * 32769u;
    uint oR = (perceptualLut16[tbl + k0] * 65535u + 16384u) >> 15;
    uint oG = (perceptualLut16[tbl + k1] * 65535u + 16384u) >> 15;
    uint oB = (perceptualLut16[tbl + k2] * 65535u + 16384u) >> 15;
    return uint3(oR, oG, oB);
}

uint3 perceptualMixPre(uint3 rgbA, uint3 pA, uint3 rgbB, uint3 pB, uint wA, uint wB, uint brightness) {
    if (all(rgbA == rgbB) || wB == 0u) return rgbA;
    if (wA == 0u) return rgbB;
    uint3 pMix = pA;
    if (any(pA != pB)) {
        uint denom = wA + wB;
        if (denom == 32768u) {
            pMix = (pA * wA + pB * wB + 16384u) >> 15;
        } else {
            uint half = denom >> 1;
            pMix = (pA * wA + pB * wB + half) / denom;
        }
    }
    return perceptualInv(pMix.x, pMix.y, pMix.z, brightness);
}

[numthreads(8, 8, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= width || tid.y >= height) return;
    int cx = clipX + int(tid.x);
    int cy = clipY + int(tid.y);

    if (maskEnabled != 0u) {
        int rmx = cx - maskBaseX;
        int rmy = cy - maskBaseY;
        if (rmx < 0 || rmy < 0 || uint(rmx) >= maskWidthPx || uint(rmy) >= maskHeightPx) return;
        uint byteIdx = uint(rmx) >> 3;
        uint word = maskBuf[uint(rmy) * maskStrideWords + (byteIdx >> 2)];
        uint maskByte = (word >> ((byteIdx & 3u) * 8u)) & 255u;
        if ((maskByte & (0x80u >> (uint(rmx) & 7u))) == 0u) return;
    }

    uint relX = uint(cx - gridOriginX);
    uint relY = uint(cy - gridOriginY);
    uint gx = (tileW == 256u) ? (relX >> 8) : (relX / tileW);
    uint gy = (tileH == 256u) ? (relY >> 8) : (relY / tileH);
    if (gx >= gridCols || gy >= gridRows) return;
    TileGridCell cell = tileMap[tileMapOffset + gy * gridCols + gx];
    uint cW = cell.cellW != 0u ? cell.cellW : tileW;
    uint cH = cell.cellH != 0u ? cell.cellH : tileH;
    uint localX = (tileW == 256u) ? (relX & 255u) : (relX - gx * tileW);
    uint localY = (tileH == 256u) ? (relY & 255u) : (relY - gy * tileH);
    if (cell.slot < 0 || localX >= cW || localY >= cH) return;
    if (cell.useCellOrigin != 0 &&
        (cx < cell.subL || cy < cell.subT || (cell.subR > cell.subL && (cx >= cell.subR || cy >= cell.subB)))) {
        return;
    }

    uint localTidX = cell.useCellOrigin != 0 ? uint(cx - cell.subL) : tid.x;
    uint localTidY = cell.useCellOrigin != 0 ? uint(cy - cell.subT) : tid.y;
    int2 o0 = cell.useCellOrigin != 0 ? int2(cell.origin0X, cell.origin0Y) : int2(origin0X, origin0Y);
    int2 o2 = cell.useCellOrigin != 0 ? int2(cell.origin2X, cell.origin2Y) : int2(origin2X, origin2Y);

    uint2 base0 = asuint(o0) + asuint(int2(rowStepX0, rowStepY0)) * localTidY +
                  uint2(multiplyHigh(rowStepFracX0, localTidY), multiplyHigh(rowStepFracY0, localTidY));
    uint2 base2 = asuint(o2) + asuint(int2(rowStepX2, rowStepY2)) * localTidY +
                  uint2(multiplyHigh(rowStepFracX2, localTidY), multiplyHigh(rowStepFracY2, localTidY));
    uint2 delta0 = asuint(int2(stepX0, stepY0));
    uint2 delta2 = asuint(int2(stepX2, stepY2));

    uint coverage = 0u;
    if (nonHq != 0u) {
        int2 xy = asint(base0 + delta0 * localTidX) >> 15;
        if (clampX != 0u) xy.x = clamp(xy.x, 0, int(tipW) - 1);
        if (clampY != 0u) xy.y = clamp(xy.y, 0, int(tipH) - 1);
        if (xy.x >= 0 && xy.y >= 0 && xy.x < int(tipW) && xy.y < int(tipH)) {
            uint a = tip.Load(int3(xy.x, xy.y, 0)) & 255u;
            if (a != 0u) coverage = (a * inkDensity) / 255u;
        }
    } else {
        uint sumA = 0u;
        [unroll] for (uint j = 0u; j < 4u; ++j) {
            uint2 b = j < 2u ? base0 : base2;
            uint2 d = j < 2u ? delta0 : delta2;
            int2 xy = asint(b + d * (2u * localTidX + (j & 1u))) >> 15;
            if (clampX != 0u) xy.x = clamp(xy.x, 0, int(tipW) - 1);
            if (clampY != 0u) xy.y = clamp(xy.y, 0, int(tipH) - 1);
            if (xy.x >= 0 && xy.y >= 0 && xy.x < int(tipW) && xy.y < int(tipH)) {
                sumA += tip.Load(int3(xy.x, xy.y, 0)) & 255u;
            }
        }
        coverage = (sumA * inkDensity) / 1020u;
    }
    if (coverage == 0u) return;

    if (textured != 0u) {
        uint pg = ptSamplePaperAt(paper, uint2(asuint(cx), asuint(cy)), paperOffX, paperOffY,
                                  uint4(affineDuLo, affineDuHi, affineDvLo, affineDvHi), paperW, paperH, paperFlags);
        int pDens = ptComputeDensity(pg, paperInvert, paperStrength, paperFlags, paperEmphMid,
                                     paperBcLo, paperBcHi, paperBcOutLo, paperBcOutHi, paperBcSlope);
        coverage = ptApplyMode(coverage, pDens, paperStrength, paperFlags, paperParam50, paperEmphMid);
        if (coverage == 0u) return;
    }

    int bx = clamp(cx - blurOriginX, 0, blurDim - 1) - blurSubX;
    int by = clamp(cy - blurOriginY, 0, blurDim - 1) - blurSubY;
    uint2 bpx = blurBuf[uint(by) * blurSubW + uint(bx)];
    uint blurB = bpx.x & 0xFFFFu;
    uint blurG = bpx.x >> 16;
    uint blurR = bpx.y & 0xFFFFu;
    uint blurA = bpx.y >> 16;

    uint index = uint(cell.slot) * slotStridePixels + localY * cW + localX;
    uint3 prev = wetTilePool[index];
    uint dstA = prev.x & 0xFFFFu;
    uint dstMask = prev.x >> 16;
    uint dstB = prev.y & 0xFFFFu;
    uint dstG = prev.y >> 16;
    uint dstR = prev.z & 0xFFFFu;
    uint dstX = prev.z >> 16;

    uint srcR = blurR;
    uint srcG = blurG;
    uint srcB = blurB;
    uint srcA = blurA;
    bool hasPaint = (paintAlpha != 0u && paintAmt != 0u);
    if (hasPaint) {
        uint effBrushR = brushR;
        uint effBrushG = brushG;
        uint effBrushB = brushB;
        bool colorMixModApplied = false;
        bool colorMixPrecomputed = (colorMixPaintMode != 0u) && ((colorMixExtraFlags & 4u) != 0u);
        if (colorMixPaintMode != 0u && !colorMixPrecomputed) {
            bool hasFg = (colorMixExtraFlags & 2u) != 0u;
            uint3 pureFg16 = hasFg
                ? uint3(((colorMixFgColorBgr >> 16) & 255u) * 257u,
                        ((colorMixFgColorBgr >> 8) & 255u) * 257u,
                        (colorMixFgColorBgr & 255u) * 257u)
                : uint3(brushR, brushG, brushB);
            uint cA16 = (dstA != 0u) ? dstA : blurA;
            uint3 cRgb16 = (dstA != 0u) ? uint3(dstR, dstG, dstB) : uint3(blurR, blurG, blurB);
            if (cA16 != 0u) {
                uint3 mod16 = nmApplyColorMixPaintMode16(pureFg16, cRgb16, cA16, colorMixPaintMode);
                effBrushR = mod16.x; effBrushG = mod16.y; effBrushB = mod16.z;
                colorMixModApplied = true;
            }
        }
        if (blurA == 0u || paintAmt >= 32768u) {
            srcR = effBrushR; srcG = effBrushG; srcB = effBrushB;
        } else if (perceptualMode == 1u) {
            uint3 bRGB = uint3(blurR, blurG, blurB);
            uint3 brRGB = uint3(effBrushR, effBrushG, effBrushB);
            if (!all(bRGB == brRGB)) {
                uint3 pBlur = perceptualFwd(blurR, blurG, blurB, perceptualBrightness);
                uint3 pBr = colorMixModApplied
                    ? perceptualFwd(effBrushR, effBrushG, effBrushB, perceptualBrightness)
                    : uint3(brushPercep0, brushPercep1, brushPercep2);
                uint3 pMix = perceptualMixPre(bRGB, pBlur, brRGB, pBr,
                                              32768u - paintAmt, paintAmt, perceptualBrightness);
)HLSL"
R"HLSL(                srcR = pMix.x; srcG = pMix.y; srcB = pMix.z;
            }
        } else {
            uint wBlur = 32768u - paintAmt;
            srcR = (blurR * wBlur + effBrushR * paintAmt) >> 15;
            srcG = (blurG * wBlur + effBrushG * paintAmt) >> 15;
            srcB = (blurB * wBlur + effBrushB * paintAmt) >> 15;
        }
    }
    if (blurA != 0u || hasPaint) {
        srcA = (blurA * (32768u - alphaAmt) + paintAlpha * alphaAmt) >> 15;
    } else {
        srcA = 0u;
    }

    uint newA = (srcA * coverage + (32768u - coverage) * dstA + 16384u) >> 15;
    uint newR = srcR;
    uint newG = srcG;
    uint newB = srcB;
    if (dstA != 0u) {
        uint denom = ((coverage * paintAlpha) >> 15) + dstA;
        uint wDst = (dstA << 15) / denom;
        uint wSrc = 32768u - wDst;
        if (perceptualMode == 1u) {
            uint3 dRGB = uint3(dstR, dstG, dstB);
            uint3 sRGB = uint3(srcR, srcG, srcB);
            if (all(dRGB == sRGB) || wSrc == 0u) {
                newR = dstR; newG = dstG; newB = dstB;
            } else if (wDst == 0u) {
                newR = srcR; newG = srcG; newB = srcB;
            } else {
                uint3 pDst = perceptualFwd(dstR, dstG, dstB, perceptualBrightness);
                uint3 pSrc = perceptualFwd(srcR, srcG, srcB, perceptualBrightness);
                uint3 pMix = perceptualMixPre(dRGB, pDst, sRGB, pSrc, wDst, wSrc, perceptualBrightness);
                newR = pMix.x; newG = pMix.y; newB = pMix.z;
            }
        } else {
            newR = (dstR * wDst + srcR * wSrc + 16384u) >> 15;
            newG = (dstG * wDst + srcG * wSrc + 16384u) >> 15;
            newB = (dstB * wDst + srcB * wSrc + 16384u) >> 15;
        }
    }

    uint newMask = dstMask;
    if (hasStrokeMask != 0u) {
        if (strokeMaskAccum != 0u) {
            if (newMask < 32768u) {
                newMask += ((32768u - newMask) * coverage) >> 15;
            }
        } else {
            uint cand = (newA * coverage) >> 16;
            if (cand > newMask) newMask = cand;
        }
    }

    wetTilePool[index] = uint3(newA | (newMask << 16), newB | (newG << 16), newR | (dstX << 16));
}
)HLSL";

inline constexpr char strokeCompositeShaderText[] =
R"HLSL(
cbuffer StrokeCompositeCB : register(b0) {
    uint tileCount;
    uint blendMode;
    uint opacity;
    uint alphaWriteEnabled;

    uint constR;
    uint constG;
    uint constB;
    uint strokeSlotStridePixels;

    uint baseSlotStridePixels;
    uint maxSubW;
    uint maxSubH;
    uint flags;
};

struct StrokeCompositeTileJob {
    int  strokeSlot;
    int  baseSlot;
    uint strokeTileW;
    uint baseTileW;

    uint subX0;
    uint subY0;
    uint subW;
    uint subH;

    uint baseSubX0;
    uint baseSubY0;
    uint outOffsetPixels;
    uint maskOffsetBytes;

    uint hasMask;
    uint maskPitch;
    uint outStridePixels;
    uint canvasOriginXY;

    int  dualStrokeSlot;
    uint dualTileW;
    uint dualSubX0;
    uint dualSubY0;
};

StructuredBuffer<uint2>                  gStrokePool : register(t0);
StructuredBuffer<uint>                   gBasePool   : register(t1);
StructuredBuffer<StrokeCompositeTileJob> gJobs       : register(t2);
StructuredBuffer<uint>                   gMaskWords  : register(t3);
StructuredBuffer<uint3>                  gWetPool    : register(t4);
RWStructuredBuffer<uint>                 gOutBgra    : register(u0);

uint div255Exact(uint x) {
    return x / 255u;
}

uint div65025Exact(uint x) {
    return x / 65025u;
}

uint div255x32768Exact(uint x) {
    return x / 8355840u;
}

uint multiplyChannelSubOp(uint baseC, uint srcC, uint r9, uint a, uint outA) {
    uint c = 0x7f8000u - (255u - srcC) * a;
    uint p1 = srcC * 0x7f8000u;
    uint p2 = c * baseC;
    uint denom = outA * 0x7f8000u;
    uint halfD = denom >> 1;

    bool neg = (p1 < p2);
    uint absDelta = neg ? (p2 - p1) : (p1 - p2);
    // Exact 32x8 -> 64-bit unsigned product (r9 <= 255, zero overflow in intermediate terms!)
    uint lo = absDelta * r9;
    uint hi = ((absDelta >> 16) * r9 + (((absDelta & 0xFFFFu) * r9) >> 16)) >> 16;

    bool resNeg = false;
    if (!neg) {
        uint lo2 = lo + halfD;
        uint carry = (lo2 < lo) ? 1u : 0u;
        lo = lo2;
        hi += carry;
        resNeg = false;
    } else {
        if (hi == 0u && lo <= halfD) {
            lo = halfD - lo;
            hi = 0u;
            resNeg = false;
        } else {
            uint borrow = (lo < halfD) ? 1u : 0u;
            lo = lo - halfD;
            hi = hi - borrow;
            resNeg = true;
        }
    }

    uint q = 0u;
    [unroll]
    for (int b = 7; b >= 0; --b) {
        uint dHi = (b > 0) ? (denom >> (32 - b)) : 0u;
        uint dLo = (denom << b);
        if (hi > dHi || (hi == dHi && lo >= dLo)) {
            uint borrow = (lo < dLo) ? 1u : 0u;
            lo = lo - dLo;
            hi = hi - dHi - borrow;
            q |= (1u << b);
        }
    }

    int signedQ = resNeg ? -int(q) : int(q);
    int outVal = int(srcC) - signedQ;
    return (outVal >= 255) ? 255u : uint(outVal);
}

uint packBgra(uint r, uint g, uint b, uint a) {
    return (b & 0xFFu) | ((g & 0xFFu) << 8) | ((r & 0xFFu) << 16) | ((a & 0xFFu) << 24);
}

// Phase 24A: Exact 0-LSB Dual Brush Alpha-Mask fusion (CSP 5.2.0 0x27b9300, modes 0..12).
uint combineDualBrushAlpha(uint a1, uint a2, uint op, uint dualMode) {
    if (op == 0u) return 0u;
    uint halfOp = op >> 1;
    if (dualMode == 0u) {
        if (a2 == 0u) return a1;
        if (a1 == 0u) return a2;
        uint q = ((op - a2) * a1 + a2 * op + halfOp) / op;
        return min(q, op);
    }
    if (dualMode == 1u) {
        return min((a1 * a2 + halfOp) / op, op);
    }
    if (dualMode == 2u) {
        return min(a1 + a2, op);
    }
    if (dualMode == 3u) {
        return (a1 > a2) ? (a1 - a2) : 0u;
    }
    if (dualMode == 4u) {
        return min(a1, a2);
    }
    if (dualMode == 5u) {
        return max(a1, a2);
    }
    if (dualMode == 6u) {
        int r = int(a1) - int((a1 * a2 + halfOp) / op) + int(a2);
        return uint(clamp(r, 0, int(op)));
    }
    if (dualMode == 7u) {
        int r;
        if (2u * a1 < op) {
            r = int((halfOp + 2u * (a1 * a2)) / op);
        } else {
            int q = int((halfOp + a1 * a2) / op);
            r = 2 * (int(a2) - q + int(a1)) - int(op);
        }
        return uint(clamp(r, 0, int(op)));
    }
    if (dualMode == 8u) {
        if (a1 + a2 > op) return op;
        if (a2 >= op) return 0u;
        uint denom = op - a2;
        return min((a1 * op + (denom >> 1)) / denom, op);
    }
    if (dualMode == 9u) {
        if (a1 + a2 < op) return 0u;
        if (a2 == 0u || a1 >= op) return op;
        uint q = ((op - a1) * op + (a2 >> 1)) / a2;
        return (q >= op) ? 0u : (op - q);
    }
    if (dualMode == 10u) {
        int r = int(a1) + int(a2) - int(op);
        return uint(clamp(r, 0, int(op)));
    }
    if (dualMode == 11u) {
        int r = int(a1) * 2 + int(a2) - int(op);
        return uint(clamp(r, 0, int(op)));
    }
    if (dualMode == 12u) {
        uint c1 = min(a1, op);
        uint c2 = min(a2, op);
        if (2u * c1 < op) {
            return (halfOp + 2u * (op - c2) * c1) / op;
        }
        return op - (halfOp + 2u * (op - c1) * c2) / op;
    }
    return a1;
}

[numthreads(16, 16, 1)]
void main(uint3 gid : SV_DispatchThreadID) {
    uint tileIdx = gid.z;
    if (tileIdx >= tileCount) return;

    StrokeCompositeTileJob job = gJobs[tileIdx];
    uint dx = gid.x;
    uint dy = gid.y;
    if (dx >= job.subW || dy >= job.subH) return;

    uint baseB = 0u, baseG = 0u, baseR = 0u, baseA = 0u;
    uint baseBgra = 0u;
    if (job.baseSlot >= 0) {
        uint baseIdx = uint(job.baseSlot) * baseSlotStridePixels
                     + (job.baseSubY0 + dy) * job.baseTileW
                     + (job.baseSubX0 + dx);
        // VramUnderlayPool stores ABGR: A(0..7), B(8..15), G(16..23), R(24..31).
        uint uPx = gBasePool[baseIdx];
        baseA = uPx & 0xFFu;
        baseB = (uPx >> 8) & 0xFFu;
        baseG = (uPx >> 16) & 0xFFu;
        baseR = (uPx >> 24) & 0xFFu;
        baseBgra = packBgra(baseR, baseG, baseB, baseA);
    }

    uint outStride = (job.outStridePixels != 0u) ? job.outStridePixels : job.subW;
    uint outIdx = job.outOffsetPixels + dy * outStride + dx;

    // Wet16 Direct Compositor (CSP 0x27d5d20 / 0x27d6ef0 & UDM 0x2039380: WetM3 混色 & WetM1 渗化).
    // Strictly 0-LSB integer exact on DestLayer VRAM residency (gOutBgra == destPoolUav_).
    if ((flags & 0x04000000u) != 0u) {
        uint w15 = opacity;
        if (job.hasMask != 0u) {
            uint bytePos = job.maskOffsetBytes + dy * job.maskPitch + dx;
            uint maskByte = (gMaskWords[bytePos >> 2] >> ((bytePos & 3u) * 8u)) & 0xFFu;
            w15 = div255Exact(w15 * maskByte);
        }
        if (w15 == 0u) {
            return;
        }
        uint3 wp = uint3(0u, 0u, 0u);
        if (job.strokeSlot >= 0) {
            uint wIdx = uint(job.strokeSlot) * strokeSlotStridePixels
                      + (job.subY0 + dy) * job.strokeTileW
                      + (job.subX0 + dx);
            wp = gWetPool[wIdx];
        }
        uint a16  = wp.x & 0xFFFFu;
        uint wB16 = wp.y & 0xFFFFu;
        uint wG16 = wp.y >> 16;
        uint wR16 = wp.z & 0xFFFFu;
        uint curOut = gOutBgra[outIdx];
        if (w15 >= 32768u) {
            uint outA = (alphaWriteEnabled != 0u) ? (a16 >> 8) : (curOut >> 24);
            if (a16 != 0u) {
                gOutBgra[outIdx] = packBgra((wR16 >> 8) & 0xFFu, (wG16 >> 8) & 0xFFu, (wB16 >> 8) & 0xFFu, outA);
            } else if (alphaWriteEnabled != 0u) {
                gOutBgra[outIdx] = (curOut & 0x00FFFFFFu) | (outA << 24);
            }
            return;
        }
        uint wetScaled = a16 * w15;
        uint baseScaled = baseA * (32768u - w15);
        uint outA = (alphaWriteEnabled != 0u) ? (((wetScaled >> 8) + baseScaled) >> 15) : (curOut >> 24);
        uint wNum = wetScaled / 65535u;
        uint bNum = baseScaled / 255u;
        if (wNum == 0u) {
            if (bNum != 0u) {
                gOutBgra[outIdx] = packBgra(baseR, baseG, baseB, outA);
            } else if (alphaWriteEnabled != 0u) {
                gOutBgra[outIdx] = (curOut & 0x00FFFFFFu) | (outA << 24);
            }
            return;
        }
        uint t = (wNum << 15) / (wNum + bNum);
        uint invT = 32768u - t;
        uint outR = (((t * wR16) >> 8) + invT * baseR) >> 15;
        uint outG = (((t * wG16) >> 8) + invT * baseG) >> 15;
        uint outB = (((t * wB16) >> 8) + invT * baseB) >> 15;
        gOutBgra[outIdx] = packBgra(outR, outG, outB, outA);
        return;
    }

    uint2 strokePx = uint2(0u, 0u);
    uint strokeAlpha15 = 0u;
    uint ditherRound32k = 16384u;
    if (job.strokeSlot >= 0) {
        uint strokeIdx = uint(job.strokeSlot) * strokeSlotStridePixels
                       + (job.subY0 + dy) * job.strokeTileW
                       + (job.subX0 + dx);
        if ((flags & 0x02000000u) != 0u) {
            // WetM2 / ColorMix 16-bit stroke tiles resident in gWetPool.
            uint3 wp = gWetPool[strokeIdx];
            strokeAlpha15 = wp.x & 0xFFFFu;
            strokePx.x = strokeAlpha15;
            if ((flags & 0x08000000u) != 0u) {
                // Exact integer IGN 16->8 dither using global canvas coords (eliminates 256px tile seam; 0 noise on flat k*257!).
                uint gx = (job.canvasOriginXY & 0xFFFFu) + dx;
                uint gy = (job.canvasOriginXY >> 16) + dy;
                float ign = frac(52.9829189f * frac(0.06711056f * float(gx) + 0.00583715f * float(gy)));
                uint d257 = min(256u, uint(ign * 257.0f));
                ditherRound32k = min(32767u, uint(ign * 32768.0f));
                uint b8 = min(255u, ((wp.y & 0xFFFFu) + d257) / 257u);
                uint g8 = min(255u, ((wp.y >> 16) + d257) / 257u);
                uint r8 = min(255u, ((wp.z & 0xFFFFu) + d257) / 257u);
                strokePx.y = b8 | (g8 << 8) | (r8 << 16);
            } else {
                strokePx.y = ((wp.y >> 8) & 0xFFu) | (((wp.y >> 24) & 0xFFu) << 8) | (((wp.z >> 8) & 0xFFu) << 16);
            }
        } else {
            strokePx = gStrokePool[strokeIdx];
            strokeAlpha15 = strokePx.x & 0xFFFFu;
        }
    }

    bool dualActive = (flags & 8u) != 0u;
    uint dualAlpha15 = 0u;
    if (dualActive && job.dualStrokeSlot >= 0) {
        uint dualIdx = uint(job.dualStrokeSlot) * strokeSlotStridePixels
                     + (job.dualSubY0 + dy) * job.dualTileW
                     + (job.dualSubX0 + dx);
        dualAlpha15 = gStrokePool[dualIdx].x & 0xFFFFu;
    }

    if (!dualActive && strokeAlpha15 == 0u) {
        gOutBgra[outIdx] = baseBgra;
        return;
    }
    if (dualActive && strokeAlpha15 == 0u && dualAlpha15 == 0u) {
        gOutBgra[outIdx] = baseBgra;
        return;
    }

    uint a = (strokeAlpha15 * opacity) >> 15;
    if (dualActive) {
        uint a2 = (dualAlpha15 * opacity) >> 15;
        uint dualMode = (flags >> 4) & 0xFu;
        a = combineDualBrushAlpha(a, a2, opacity, dualMode);
    }
    uint maskByte = 255u;
    if (job.hasMask != 0u) {
        uint bytePos = job.maskOffsetBytes + dy * job.maskPitch + dx;
        maskByte = (gMaskWords[bytePos >> 2] >> ((bytePos & 3u) * 8u)) & 0xFFu;
        a = div255Exact(a * maskByte);
    }
    if (a == 0u) {
        gOutBgra[outIdx] = baseBgra;
        return;
    }

    uint srcR = constR;
    uint srcG = constG;
    uint srcB = constB;
    bool hasHostColor = (flags & 4u) != 0u;
    bool normTrans = (flags & 2048u) != 0u;
    bool doNormTrans = normTrans && (alphaWriteEnabled != 0u);
    // Phase 22B: Per-pixel StrokeColor from resident gStrokePool[strokeIdx].y (BGRX, 0-LSB!).
    if (hasHostColor && strokeAlpha15 != 0u) {
        srcB = strokePx.y & 0xFFu;
        srcG = (strokePx.y >> 8) & 0xFFu;
        srcR = (strokePx.y >> 16) & 0xFFu;
    }

    if (blendMode == 27u) {
        if (baseA == 0u) {
            gOutBgra[outIdx] = baseBgra;
            return;
        }
        uint outA = (baseA * (32768u - a) + 16384u) >> 15;
        gOutBgra[outIdx] = packBgra(baseR, baseG, baseB, outA);
        return;
)HLSL"
R"HLSL(    }

    if (blendMode == 0u) {
        uint colorMixMode = (flags >> 8) & 3u;
        bool useColorMixSelfMix = ((flags & 1024u) != 0u) && (colorMixMode != 0u);
        bool hasColorMixTipColor = useColorMixSelfMix && (strokeAlpha15 != 0u) && ((strokePx.y & 0x80000000u) != 0u);
        if (hasColorMixTipColor) {
            // Exact bristle-carry model bristle-carried color already blended in tilePool.y!
            srcB = strokePx.y & 0xFFu;
            srcG = (strokePx.y >> 8) & 0xFFu;
            srcR = (strokePx.y >> 16) & 0xFFu;
            // Dab-0 fallback ONLY if BaseLayer was not yet resident in underlayPool when painted.
            if (((strokePx.y & 0x40000000u) == 0u) && (baseA != 0u)) {
                uint blendByte = (flags >> 16) & 0xFFu;
                float blF = ((flags & 0x01000000u) != 0u) ? (float(blendByte) * (1.0f / 255.0f)) : 0.45f;
                bool softCap = (flags & 8192u) != 0u;
                bool presOp  = (alphaWriteEnabled == 0u);
                uint3 dab0 = applyColorMixDab0Fallback8(uint3(srcR, srcG, srcB), uint3(baseR, baseG, baseB), baseA, colorMixMode, blF, softCap, presOp);
                srcR = dab0.x; srcG = dab0.y; srcB = dab0.z;
            }
        } else if (colorMixMode != 0u && baseA != 0u) {
            uint3 mod8 = applyColorMixPaintMode8(uint3(srcR, srcG, srcB), uint3(baseR, baseG, baseB), baseA, colorMixMode);
            srcR = mod8.x; srcG = mod8.y; srcB = mod8.z;
        }
        if (a >= 32768u) {
            gOutBgra[outIdx] = packBgra(srcR, srcG, srcB, (alphaWriteEnabled != 0u) ? 255u : baseA);
            return;
        }
        if (baseA == 0u) {
            if (alphaWriteEnabled == 0u) {
                gOutBgra[outIdx] = baseBgra;
                return;
            }
            gOutBgra[outIdx] = packBgra(srcR, srcG, srcB, (a - 1u) >> 7);
            return;
        }
        uint outA = baseA;
        uint w = a;
        if (alphaWriteEnabled != 0u) {
            if (baseA == 255u) {
                outA = 255u;
                w = a;
            } else {
                uint num = a * 255u;
                outA = (num + baseA * (32768u - a) + 16384u) >> 15;
                w = num / outA;
            }
        }
        uint invW = 32768u - w;
        uint outR = (srcR * w + baseR * invW + ditherRound32k) >> 15;
        uint outG = (srcG * w + baseG * invW + ditherRound32k) >> 15;
        uint outB = (srcB * w + baseB * invW + ditherRound32k) >> 15;
        gOutBgra[outIdx] = packBgra(outR, outG, outB, outA);
        return;
    }

    if (blendMode == 1u) {
        if (baseA == 0u) {
            if (alphaWriteEnabled == 0u) {
                gOutBgra[outIdx] = baseBgra;
                return;
            }
            gOutBgra[outIdx] = packBgra(srcR, srcG, srcB, (a >= 32768u) ? 255u : ((a - 1u) >> 7));
            return;
        }
        if (doNormTrans && baseA < 255u) {
            uint blR = min(baseR, srcR);
            uint blG = min(baseG, srcG);
            uint blB = min(baseB, srcB);
            uint invA = 32768u - a;
            uint cspR = (a >= 32768u) ? blR : ((blR * a + baseR * invA + 16384u) >> 15);
            uint cspG = (a >= 32768u) ? blG : ((blG * a + baseG * invA + 16384u) >> 15);
            uint cspB = (a >= 32768u) ? blB : ((blB * a + baseB * invA + 16384u) >> 15);
            gOutBgra[outIdx] = applyPorterDuffNormTrans8(baseA, uint3(cspR, cspG, cspB), uint3(srcR, srcG, srcB), a);
            return;
        }

        uint r8 = (alphaWriteEnabled != 0u) ? baseA : 255u;
        uint ebR = baseR, ebG = baseG, ebB = baseB;
        if (alphaWriteEnabled != 0u && r8 < 255u) {
            uint inv = 255u * (255u - r8) + 127u;
            ebR = div255Exact(baseR * r8 + inv);
            ebG = div255Exact(baseG * r8 + inv);
            ebB = div255Exact(baseB * r8 + inv);
        }
        uint blR = min(ebR, srcR);
        uint blG = min(ebG, srcG);
        uint blB = min(ebB, srcB);
        if (a >= 32768u) {
            gOutBgra[outIdx] = packBgra(blR, blG, blB, (alphaWriteEnabled != 0u) ? 255u : baseA);
            return;
        }
        uint num = a * 255u;
        uint outA = (num + r8 * (32768u - a) + 16384u) >> 15;
        uint w = num / outA;
        uint invW = 32768u - w;
        uint outR = (blR * w + baseR * invW + 16384u) >> 15;
        uint outG = (blG * w + baseG * invW + 16384u) >> 15;
        uint outB = (blB * w + baseB * invW + 16384u) >> 15;
        gOutBgra[outIdx] = packBgra(outR, outG, outB, (alphaWriteEnabled != 0u) ? outA : baseA);
        return;
    }

    if (blendMode == 2u) {
        if (baseA == 0u) {
            if (alphaWriteEnabled == 0u) {
                gOutBgra[outIdx] = baseBgra;
                return;
            }
            gOutBgra[outIdx] = packBgra(srcR, srcG, srcB, (a - 1u) >> 7);
            return;
        }
        uint r9 = (alphaWriteEnabled != 0u) ? baseA : 255u;
        if (a >= 32768u) {
            uint inv = 255u * (255u - r9);
            uint outR = div65025Exact((baseR * r9 + inv) * srcR + 0x7f00u);
            uint outG = div65025Exact((baseG * r9 + inv) * srcG + 0x7f00u);
            uint outB = div65025Exact((baseB * r9 + inv) * srcB + 0x7f00u);
            gOutBgra[outIdx] = packBgra(outR, outG, outB, (alphaWriteEnabled != 0u) ? 255u : baseA);
            return;
        }
        uint outA = r9 + (((255u - r9) * a + 16384u) >> 15);
        uint outR = multiplyChannelSubOp(baseR, srcR, r9, a, outA);
        uint outG = multiplyChannelSubOp(baseG, srcG, r9, a, outA);
        uint outB = multiplyChannelSubOp(baseB, srcB, r9, a, outA);
        gOutBgra[outIdx] = packBgra(outR, outG, outB, (alphaWriteEnabled != 0u) ? outA : baseA);
        return;
    }

    if (baseA == 0u) {
        if (doNormTrans) {
            gOutBgra[outIdx] = packBgra(srcR, srcG, srcB, (a >= 32768u) ? 255u : ((a - 1u) >> 7));
        } else {
            gOutBgra[outIdx] = baseBgra;
        }
        return;
    }

    if (blendMode == 7u) {
        uint invA = 32768u - a;
        uint outR = (srcR > baseR) ? ((a >= 32768u) ? srcR : ((srcR * a + baseR * invA + 16384u) >> 15)) : baseR;
        uint outG = (srcG > baseG) ? ((a >= 32768u) ? srcG : ((srcG * a + baseG * invA + 16384u) >> 15)) : baseG;
        uint outB = (srcB > baseB) ? ((a >= 32768u) ? srcB : ((srcB * a + baseB * invA + 16384u) >> 15)) : baseB;
        gOutBgra[outIdx] = (doNormTrans && baseA < 255u)
            ? applyPorterDuffNormTrans8(baseA, uint3(outR, outG, outB), uint3(srcR, srcG, srcB), a)
            : packBgra(outR, outG, outB, baseA);
        return;
    }

    if (blendMode == 8u) {
        uint outR, outG, outB;
        if (a >= 32768u) {
            outR = (baseR - div255Exact(baseR * srcR + 127u) + srcR) & 0xFFu;
            outG = (baseG - div255Exact(baseG * srcG + 127u) + srcG) & 0xFFu;
            outB = (baseB - div255Exact(baseB * srcB + 127u) + srcB) & 0xFFu;
        } else {
            outR = (baseR + div255x32768Exact((255u - baseR) * srcR * a + 0x3fc000u)) & 0xFFu;
            outG = (baseG + div255x32768Exact((255u - baseG) * srcG * a + 0x3fc000u)) & 0xFFu;
            outB = (baseB + div255x32768Exact((255u - baseB) * srcB * a + 0x3fc000u)) & 0xFFu;
        }
        gOutBgra[outIdx] = (doNormTrans && baseA < 255u)
            ? applyPorterDuffNormTrans8(baseA, uint3(outR, outG, outB), uint3(srcR, srcG, srcB), a)
            : packBgra(outR, outG, outB, baseA);
        return;
    }

    if (blendMode == 11u) {
        if (doNormTrans && ((flags & 4096u) != 0u)) {
            uint3 nonTsRgb = computeNonTsOpaque8(11u, uint3(baseR, baseG, baseB), uint3(srcR, srcG, srcB), a);
            gOutBgra[outIdx] = applyPorterDuffNormTrans8(baseA, nonTsRgb, uint3(srcR, srcG, srcB), a);
            return;
        }
        uint blR = min(baseR + srcR, 255u);
        uint blG = min(baseG + srcG, 255u);
        uint blB = min(baseB + srcB, 255u);
        uint invA = 32768u - a;
        uint outR = (a >= 32768u) ? blR : ((blR * a + baseR * invA + 16384u) >> 15);
        uint outG = (a >= 32768u) ? blG : ((blG * a + baseG * invA + 16384u) >> 15);
        uint outB = (a >= 32768u) ? blB : ((blB * a + baseB * invA + 16384u) >> 15);
        gOutBgra[outIdx] = (doNormTrans && baseA < 255u)
            ? applyPorterDuffNormTrans8(baseA, uint3(outR, outG, outB), uint3(srcR, srcG, srcB), a)
            : packBgra(outR, outG, outB, baseA);
        return;
    }

    if (blendMode == 14u) {
        uint blR = (baseR < 128u) ? div255Exact(2u * baseR * srcR + 127u) : (2u * (baseR + srcR - div255Exact(baseR * srcR + 127u)) - 255u);
        uint blG = (baseG < 128u) ? div255Exact(2u * baseG * srcG + 127u) : (2u * (baseG + srcG - div255Exact(baseG * srcG + 127u)) - 255u);
        uint blB = (baseB < 128u) ? div255Exact(2u * baseB * srcB + 127u) : (2u * (baseB + srcB - div255Exact(baseB * srcB + 127u)) - 255u);
        uint invA = 32768u - a;
        uint outR = (a >= 32768u) ? blR : ((blR * a + baseR * invA + 16384u) >> 15);
        uint outG = (a >= 32768u) ? blG : ((blG * a + baseG * invA + 16384u) >> 15);
        uint outB = (a >= 32768u) ? blB : ((blB * a + baseB * invA + 16384u) >> 15);
        gOutBgra[outIdx] = (doNormTrans && baseA < 255u)
            ? applyPorterDuffNormTrans8(baseA, uint3(outR, outG, outB), uint3(srcR, srcG, srcB), a)
            : packBgra(outR, outG, outB, baseA);
        return;
    }

    if (doNormTrans) {
        bool nonTs = ((flags & 4096u) != 0u) &&
            (blendMode == 4u || blendMode == 17u || blendMode == 18u || blendMode == 20u || blendMode == 21u);
        uint3 blRgb = nonTs
            ? computeNonTsOpaque8(blendMode, uint3(baseR, baseG, baseB), uint3(srcR, srcG, srcB), a)
            : computeUnmattedOpaqueExtra8(blendMode, uint3(baseR, baseG, baseB), uint3(srcR, srcG, srcB), a);
        gOutBgra[outIdx] = applyPorterDuffNormTrans8(baseA, blRgb, uint3(srcR, srcG, srcB), a);
        return;
    }

    gOutBgra[outIdx] = baseBgra;
}
)HLSL";

inline constexpr char blurGenCarryShaderText[] =
R"HLSL(
cbuffer BlurGenCarryCB : register(b0) {
    int originX, originY, localX0, localY0;
    int localX1, localY1, prevX0, prevY0;
    int prevX1, prevY1, blurDim, gridOriginX;
    int gridOriginY;
    uint tileW, tileH, gridCols;
    uint gridRows, slotStridePixels, tileMapOffset, stretch;
    uint wSrc, overwriteFlag, colorMode, brightness;
    uint hasPrevRect, pad0, pad1, pad2;
};

struct BlurTileGridCell {
    int slot;
    int subL;
    int subT;
    int useCellOrigin;
    int origin0X;
    int origin0Y;
    int origin2X;
    int origin2Y;
    int subR;
    int subB;
    uint cellW;
    uint cellH;
};

StructuredBuffer<uint3> wetTilePool : register(t0);
StructuredBuffer<BlurTileGridCell> tileMap : register(t1);
StructuredBuffer<uint> perceptualLut : register(t2);
RWStructuredBuffer<uint2> carryBuf : register(u0);

uint readPercepLut(uint tableIdx, uint entryIdx) {
    uint w = perceptualLut[tableIdx * 16385u + (entryIdx >> 1)];
    return (entryIdx & 1u) != 0u ? (w >> 16) : (w & 0xFFFFu);
}

uint3 percepFwd(uint r16, uint g16, uint b16, uint bLevel) {
    uint bi = min(bLevel, 4u);
    uint t0 = readPercepLut(bi, (r16 + (r16 & 1u)) >> 1);
    uint t1 = readPercepLut(bi, (g16 + (g16 & 1u)) >> 1);
    uint t2 = readPercepLut(bi, (b16 + (b16 & 1u)) >> 1);
    uint c0 = min((10287u * t0 + 20957u * t1 +  1525u * t2 + 16384u) >> 15, 32768u);
    uint c1 = min(( 5089u * t0 + 24837u * t1 +  2842u * t2 + 16384u) >> 15, 32768u);
    uint c2 = min((  581u * t0 +  3587u * t1 + 28605u * t2 + 16384u) >> 15, 32768u);
    uint o0 = (readPercepLut(5u, c0) * 65535u + 16384u) >> 15;
    uint o1 = (readPercepLut(5u, c1) * 65535u + 16384u) >> 15;
    uint o2 = (readPercepLut(5u, c2) * 65535u + 16384u) >> 15;
    return uint3(o0, o1, o2);
}

uint invRowClamp(int hi0, int hi1, int hi2, uint lo0, uint lo1, uint lo2, uint t0, uint t1, uint t2) {
    int sumHi = hi0 * int(t0) + hi1 * int(t1) + hi2 * int(t2);
    uint sumLo = lo0 * t0 + lo1 * t1 + lo2 * t2 + 16384u;
    int q = sumHi + int(sumLo >> 15);
    return uint(clamp(q, 0, 32768));
}

uint3 percepInv(uint c0, uint c1, uint c2, uint bLevel) {
    uint bi = min(bLevel, 4u);
    uint t0 = readPercepLut(6u, (c0 + (c0 & 1u)) >> 1);
    uint t1 = readPercepLut(6u, (c1 + (c1 & 1u)) >> 1);
    uint t2 = readPercepLut(6u, (c2 + (c2 & 1u)) >> 1);
    uint k0 = invRowClamp( 5, -5,  0, 15476u, 11736u,  5555u, t0, t1, t2);
    uint k1 = invRowClamp(-2,  2, -1, 28682u,  9586u, 27269u, t0, t1, t2);
    uint k2 = invRowClamp( 0, -1,  1,   981u, 26436u,  5346u, t0, t1, t2);
    uint tbl = 7u + bi;
    uint oR = (readPercepLut(tbl, k0) * 65535u + 16384u) >> 15;
    uint oG = (readPercepLut(tbl, k1) * 65535u + 16384u) >> 15;
    uint oB = (readPercepLut(tbl, k2) * 65535u + 16384u) >> 15;
    return uint3(oR, oG, oB);
}

uint3 percepMix(uint3 rgbA, uint3 rgbB, uint wA, uint wB, uint bLevel) {
    if (all(rgbA == rgbB) || wB == 0u) return rgbA;
    if (wA == 0u) return rgbB;
    uint3 pA = percepFwd(rgbA.x, rgbA.y, rgbA.z, bLevel);
    uint3 pB = percepFwd(rgbB.x, rgbB.y, rgbB.z, bLevel);
    uint3 pM = pA;
    if (any(pA != pB)) {
        uint denom = wA + wB;
        uint halfD = denom >> 1;
        pM = (pA * wA + pB * wB + halfD) / denom;
    }
    return percepInv(pM.x, pM.y, pM.z, bLevel);
}

[numthreads(8, 8, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    int lx = localX0 + int(tid.x);
    int ly = localY0 + int(tid.y);
    if (lx >= localX1 || ly >= localY1 || lx < 0 || ly < 0 || lx >= blurDim || ly >= blurDim) return;

    int cx = originX + lx;
    int cy = originY + ly;
    uint srcB = 0u, srcG = 0u, srcR = 0u, srcA = 0u;
    if (cx >= gridOriginX && cy >= gridOriginY) {
        uint relX = uint(cx - gridOriginX);
        uint relY = uint(cy - gridOriginY);
        uint gx = relX / tileW;
        uint gy = relY / tileH;
        if (gx < gridCols && gy < gridRows) {
            BlurTileGridCell cell = tileMap[tileMapOffset + gy * gridCols + gx];
            uint cW = cell.cellW != 0u ? cell.cellW : tileW;
            uint cH = cell.cellH != 0u ? cell.cellH : tileH;
            uint ltx = relX - gx * tileW;
            uint lty = relY - gy * tileH;
            if (cell.slot >= 0 && ltx < cW && lty < cH) {
                uint3 p = wetTilePool[uint(cell.slot) * slotStridePixels + lty * cW + ltx];
                srcA = p.x & 0xFFFFu;
                srcB = p.y & 0xFFFFu;
                srcG = p.y >> 16;
                srcR = p.z & 0xFFFFu;
            }
        }
    }

    uint outIdx = uint(ly) * uint(blurDim) + uint(lx);
    uint2 srcPacked = uint2(srcB | (srcG << 16), srcR | (srcA << 16));
    if (stretch == 0u || hasPrevRect == 0u) {
        carryBuf[outIdx] = srcPacked;
        return;
    }

    bool inPrev = (lx >= prevX0 && lx < prevX1 && ly >= prevY0 && ly < prevY1);
    if (!inPrev) {
        if (overwriteFlag != 0u) carryBuf[outIdx] = srcPacked;
        return;
    }

    uint2 dstPacked = carryBuf[outIdx];
    uint dstB = dstPacked.x & 0xFFFFu;
    uint dstG = dstPacked.x >> 16;
    uint dstR = dstPacked.y & 0xFFFFu;
    uint dstA = dstPacked.y >> 16;

    uint termSrc = srcA * wSrc;
    uint newA = (dstA * stretch + termSrc) >> 15;
    if (srcA == 0u) {
        // Keep dst RGB untouched.
    } else if (dstA == 0u) {
        dstR = srcR;
        dstG = srcG;
        dstB = srcB;
    } else {
        uint denomA = (newA != 0u) ? newA : 1u;
        uint tSrc = termSrc / denomA;
        uint tPrev = 32768u - tSrc;
        if (colorMode == 1u) {
            uint pSrc = min(tSrc, 32768u);
            uint pPrev = 32768u - pSrc;
            uint3 mixRgb = percepMix(uint3(srcR, srcG, srcB), uint3(dstR, dstG, dstB), pSrc, pPrev, brightness);
            dstR = mixRgb.x & 0xFFFFu;
            dstG = mixRgb.y & 0xFFFFu;
            dstB = mixRgb.z & 0xFFFFu;
        } else {
            dstR = ((srcR * tSrc + dstR * tPrev) >> 15) & 0xFFFFu;
            dstG = ((srcG * tSrc + dstG * tPrev) >> 15) & 0xFFFFu;
            dstB = ((srcB * tSrc + dstB * tPrev) >> 15) & 0xFFFFu;
        }
    }
    carryBuf[outIdx] = uint2((dstB & 0xFFFFu) | ((dstG & 0xFFFFu) << 16),
                             (dstR & 0xFFFFu) | ((newA & 0xFFFFu) << 16));
}
)HLSL";

inline constexpr char blurGenSpatialHShaderText[] =
R"HLSL(
#ifndef BLUR_H_MAX
#define BLUR_H_MAX 512
#endif
#ifndef TG_N
#define TG_N 128
#endif
#ifndef SCAN_STEPS
#define SCAN_STEPS 7
#endif
cbuffer BlurSpatialCB : register(b0) {
    int originX, originY, localX0, localY0;
    int localX1, localY1, prevX0, prevY0;
    int prevX1, prevY1, blurDim, gridOriginX;
    int gridOriginY;
    uint tileW, tileH, gridCols;
    uint gridRows, slotStridePixels, tileMapOffset, blurRadius;
    uint stretch, wSrc, overwriteFlag, colorMode;
    uint brightness, hasPrevRect, blurMode, passFlags;
    uint packedStride, winMagic, winShift, cSize;
    uint cSizeMagic, cSizeShift, pad0, pad1;
};
struct BlurTileGridCell {
    int slot, subL, subT, useCellOrigin;
    int origin0X, origin0Y, origin2X, origin2Y;
    int subR, subB;
    uint cellW, cellH;
};
StructuredBuffer<uint3> wetTilePool : register(t0);
StructuredBuffer<BlurTileGridCell> tileMap : register(t1);
Buffer<uint> percepLut16 : register(t2);
StructuredBuffer<uint2> pingRgba : register(t3);
RWStructuredBuffer<uint2> tmpRgba : register(u0);

uint3 percepFwd(uint r16, uint g16, uint b16, uint bLevel) {
    uint bi = min(bLevel, 4u) * 32769u;
    uint t0 = percepLut16[bi + ((r16 + (r16 & 1u)) >> 1)];
    uint t1 = percepLut16[bi + ((g16 + (g16 & 1u)) >> 1)];
    uint t2 = percepLut16[bi + ((b16 + (b16 & 1u)) >> 1)];
    uint c0 = min((10287u * t0 + 20957u * t1 +  1525u * t2 + 16384u) >> 15, 32768u);
    uint c1 = min(( 5089u * t0 + 24837u * t1 +  2842u * t2 + 16384u) >> 15, 32768u);
    uint c2 = min((  581u * t0 +  3587u * t1 + 28605u * t2 + 16384u) >> 15, 32768u);
    return uint3((percepLut16[5u * 32769u + c0] * 65535u + 16384u) >> 15,
                 (percepLut16[5u * 32769u + c1] * 65535u + 16384u) >> 15,
                 (percepLut16[5u * 32769u + c2] * 65535u + 16384u) >> 15);
}
uint mulHi32(uint a, uint b) {
    uint p0 = (a & 65535u) * (b & 65535u);
    uint p1 = (a >> 16) * (b & 65535u);
    uint p2 = (a & 65535u) * (b >> 16);
    uint p3 = (a >> 16) * (b >> 16);
    uint mid = (p0 >> 16) + (p1 & 65535u) + (p2 & 65535u);
    return p3 + (p1 >> 16) + (p2 >> 16) + (mid >> 16);
}
uint2 add64(uint2 a, uint2 b) { uint lo = a.x + b.x; return uint2(lo, a.y + b.y + (lo < a.x ? 1u : 0u)); }
uint2 add64u32(uint2 a, uint b) { uint lo = a.x + b; return uint2(lo, a.y + (lo < a.x ? 1u : 0u)); }
uint2 sub64(uint2 a, uint2 b) { return uint2(a.x - b.x, a.y - b.y - (a.x < b.x ? 1u : 0u)); }
uint2 sub64u32(uint2 a, uint b) { return uint2(a.x - b, a.y - (a.x < b ? 1u : 0u)); }
bool gt64(uint2 a, uint2 b) { return (a.y > b.y) || (a.y == b.y && a.x > b.x); }
uint2 mul16x32to64(uint q16, uint den) {
    uint lo32 = q16 * den;
    uint hi32 = (q16 * (den >> 16) + ((q16 * (den & 65535u)) >> 16)) >> 16;
    return uint2(lo32, hi32);
}
uint fastDiv64by32_16_inv(uint2 num, uint den, float invDen) {
    float fNum = float(num.y) * 4294967296.0 + float(num.x);
    uint q = uint(clamp(fNum * invDen, 0.0, 65535.0));
    uint2 prod = mul16x32to64(q, den);
    if (q > 0u && gt64(prod, num)) {
        q -= 1u;
        prod = sub64u32(prod, den);
        if (q > 0u && gt64(prod, num)) q -= 1u;
    } else {
        uint2 rem = sub64(num, prod);
        if (rem.y != 0u || rem.x >= den) {
            q += 1u;
            rem = sub64u32(rem, den);
            if (rem.y != 0u || rem.x >= den) q += 1u;
        }
    }
    return q;
}
uint divByCSize(uint n) {
    return (cSizeMagic != 0u) ? (mulHi32(n, cSizeMagic) >> cSizeShift) : (n >> cSizeShift);
}

// Compact LDS chunk-prefix sliding window:
//   BLUR_H_MAX=512  (TG_N=128): 9.1 KB LDS (5 groups/SM!)
//   BLUR_H_MAX=1024 (TG_N=128): 13.1 KB LDS (3 groups/SM!)
//   BLUR_H_MAX=2048 (TG_N=128): 23.6 KB LDS (unpacked uint2 high bits, 2 groups/SM!)
groupshared uint2 gsPx[BLUR_H_MAX];
groupshared uint  gsCA[TG_N * 2 + 1];
#if BLUR_H_MAX <= 1024
groupshared uint  gsCRLo[TG_N * 2 + 1];
groupshared uint  gsCGLo[TG_N * 2 + 1];
groupshared uint  gsCBLo[TG_N * 2 + 1];
groupshared uint  gsCHi[TG_N * 2 + 1];
#else
groupshared uint2 gsCR[TG_N * 2 + 1];
groupshared uint2 gsCG[TG_N * 2 + 1];
groupshared uint2 gsCB[TG_N * 2 + 1];
#endif

[numthreads(TG_N, 1, 1)]
void mainFast(uint3 gid : SV_GroupID, uint3 gtid : SV_GroupThreadID) {
    int ly = localY0 + int(gid.x);
    if (ly >= localY1 || ly < 0 || ly >= blurDim) return;
    if (localX0 < 0 || localX1 > blurDim || localX0 >= localX1) return;

    uint w = uint(localX1 - localX0);
    uint rowBase = uint(gid.x) * packedStride;
    uint t = gtid.x;

    bool fromPing = (passFlags & 1u) != 0u;
    bool doPercep = ((passFlags & 2u) != 0u && colorMode == 1u);
    int cy = originY + ly;
    bool cyValid = (cy >= gridOriginY);
    uint relY = uint(cy - gridOriginY);
    uint gy = (tileH == 256u) ? (relY >> 8) : (relY / tileH);
    uint lty = (tileH == 256u) ? (relY & 255u) : (relY - gy * tileH);
    cyValid = cyValid && (gy < gridRows);

    for (uint pos = t; pos < w; pos += TG_N) {
        uint2 px = uint2(0u, 0u);
        if (fromPing) {
            px = pingRgba[rowBase + pos];
        } else if (cyValid) {
            int cx = originX + localX0 + int(pos);
            if (cx >= gridOriginX) {
                uint relX = uint(cx - gridOriginX);
                uint gx = (tileW == 256u) ? (relX >> 8) : (relX / tileW);
                if (gx < gridCols) {
                    BlurTileGridCell cell = tileMap[tileMapOffset + gy * gridCols + gx];
                    uint cW = cell.cellW != 0u ? cell.cellW : tileW;
                    uint cH = cell.cellH != 0u ? cell.cellH : tileH;
                    uint ltx = (tileW == 256u) ? (relX & 255u) : (relX - gx * tileW);
                    if (cell.slot >= 0 && ltx < cW && lty < cH) {
                        uint3 p = wetTilePool[uint(cell.slot) * slotStridePixels + lty * cW + ltx];
                        uint a = p.x & 0xFFFFu;
                        uint b = p.y & 0xFFFFu;
                        uint g = p.y >> 16;
                        uint r = p.z & 0xFFFFu;
                        if (doPercep && a != 0u) {
                            uint3 pp = percepFwd(r, g, b, brightness);
                            r = pp.x; g = pp.y; b = pp.z;
                        }
                        px = uint2(b | (g << 16), r | (a << 16));
                    }
                }
            }
        }
        gsPx[pos] = px;
    }
    GroupMemoryBarrierWithGroupSync();

    uint x0 = t * cSize;
    uint x1 = min(w, x0 + cSize);
    uint cA = 0u;
    uint2 cR = uint2(0u, 0u), cG = uint2(0u, 0u), cB = uint2(0u, 0u);
    for (uint pos = x0; pos < x1; ++pos) {
        uint2 p = gsPx[pos];
        uint a = p.y >> 16;
        cA += a;
        cR = add64u32(cR, (p.y & 0xFFFFu) * a);
        cG = add64u32(cG, (p.x >> 16) * a);
        cB = add64u32(cB, (p.x & 0xFFFFu) * a);
    }
    gsCA[t + 1u] = cA;
#if BLUR_H_MAX <= 1024
    gsCRLo[t + 1u] = cR.x; gsCGLo[t + 1u] = cG.x; gsCBLo[t + 1u] = cB.x;
    gsCHi[t + 1u] = (cR.y & 1023u) | ((cG.y & 1023u) << 10) | ((cB.y & 1023u) << 20);
    if (t == 0u) { gsCA[0] = 0u; gsCRLo[0] = 0u; gsCGLo[0] = 0u; gsCBLo[0] = 0u; gsCHi[0] = 0u; }
#else
    gsCR[t + 1u] = cR; gsCG[t + 1u] = cG; gsCB[t + 1u] = cB;
    if (t == 0u) { gsCA[0] = 0u; gsCR[0] = 0u; gsCG[0] = 0u; gsCB[0] = 0u; }
#endif
    GroupMemoryBarrierWithGroupSync();

    [unroll] for (uint s = 0u; s < SCAN_STEPS; ++s) {
        uint d = 1u << s;
        uint srcOff = ((s & 1u) != 0u) ? (TG_N + 1u) : 1u;
        uint dstOff = ((s & 1u) != 0u) ? 1u : (TG_N + 1u);
        uint vA = gsCA[srcOff + t];
#if BLUR_H_MAX <= 1024
        uint h0 = gsCHi[srcOff + t];
        uint2 vR = uint2(gsCRLo[srcOff + t], h0 & 1023u);
        uint2 vG = uint2(gsCGLo[srcOff + t], (h0 >> 10) & 1023u);
        uint2 vB = uint2(gsCBLo[srcOff + t], (h0 >> 20) & 1023u);
        if (t >= d) {
            vA += gsCA[srcOff + t - d];
            uint h1 = gsCHi[srcOff + t - d];
            vR = add64(vR, uint2(gsCRLo[srcOff + t - d], h1 & 1023u));
            vG = add64(vG, uint2(gsCGLo[srcOff + t - d], (h1 >> 10) & 1023u));
            vB = add64(vB, uint2(gsCBLo[srcOff + t - d], (h1 >> 20) & 1023u));
        }
        gsCA[dstOff + t] = vA;
        gsCRLo[dstOff + t] = vR.x; gsCGLo[dstOff + t] = vG.x; gsCBLo[dstOff + t] = vB.x;
        gsCHi[dstOff + t] = (vR.y & 1023u) | ((vG.y & 1023u) << 10) | ((vB.y & 1023u) << 20);
#else
        uint2 vR = gsCR[srcOff + t], vG = gsCG[srcOff + t], vB = gsCB[srcOff + t];
        if (t >= d) {
            vA += gsCA[srcOff + t - d];
            vR = add64(vR, gsCR[srcOff + t - d]);
            vG = add64(vG, gsCG[srcOff + t - d]);
            vB = add64(vB, gsCB[srcOff + t - d]);
        }
        gsCA[dstOff + t] = vA;
        gsCR[dstOff + t] = vR; gsCG[dstOff + t] = vG; gsCB[dstOff + t] = vB;
#endif
        GroupMemoryBarrierWithGroupSync();
    }
    uint resBase = ((SCAN_STEPS & 1u) != 0u) ? TG_N : 0u;
    if (t == 0u && resBase != 0u) {
        gsCA[TG_N] = 0u;
#if BLUR_H_MAX <= 1024
        gsCRLo[TG_N] = 0u; gsCGLo[TG_N] = 0u; gsCBLo[TG_N] = 0u; gsCHi[TG_N] = 0u;
#else
        gsCR[TG_N] = 0u; gsCG[TG_N] = 0u; gsCB[TG_N] = 0u;
#endif
    }
    GroupMemoryBarrierWithGroupSync();

    int r = int(blurRadius);
    uint win = blurRadius * 2u + 1u;
    uint maxSumARaw = win * 65535u;
    if (x0 < x1) {
        int i0 = max(0, int(x0) - r);
        int i1 = min(int(w) - 1, int(x0) + r - 1);
        uint cnt = (i1 >= i0) ? uint(i1 - i0 + 1) : 0u;
        uint sumA = 0u;
        uint2 sumR = uint2(0u, 0u), sumG = uint2(0u, 0u), sumB = uint2(0u, 0u);
        if (i1 >= i0) {
            uint kStart = divByCSize(uint(i0) + cSize - 1u);
            uint kEnd   = divByCSize(uint(i1) + 1u);
            if (kEnd > kStart) {
                sumA = gsCA[resBase + kEnd] - gsCA[resBase + kStart];
#if BLUR_H_MAX <= 1024
                uint hs = gsCHi[resBase + kStart];
                uint he = gsCHi[resBase + kEnd];
                sumR = sub64(uint2(gsCRLo[resBase + kEnd], he & 1023u), uint2(gsCRLo[resBase + kStart], hs & 1023u));
                sumG = sub64(uint2(gsCGLo[resBase + kEnd], (he >> 10) & 1023u), uint2(gsCGLo[resBase + kStart], (hs >> 10) & 1023u));
                sumB = sub64(uint2(gsCBLo[resBase + kEnd], (he >> 20) & 1023u), uint2(gsCBLo[resBase + kStart], (hs >> 20) & 1023u));
#else
                sumR = sub64(gsCR[resBase + kEnd], gsCR[resBase + kStart]);
                sumG = sub64(gsCG[resBase + kEnd], gsCG[resBase + kStart]);
                sumB = sub64(gsCB[resBase + kEnd], gsCB[resBase + kStart]);
#endif
                uint leftEnd = kStart * cSize;
                for (uint sx = uint(i0); sx < leftEnd; ++sx) {
                    uint2 p = gsPx[sx]; uint a = p.y >> 16; sumA += a;
                    sumR = add64u32(sumR, (p.y & 0xFFFFu) * a);
                    sumG = add64u32(sumG, (p.x >> 16) * a);
                    sumB = add64u32(sumB, (p.x & 0xFFFFu) * a);
                }
                uint rightStart = kEnd * cSize;
                for (uint sx = rightStart; sx <= uint(i1); ++sx) {
                    uint2 p = gsPx[sx]; uint a = p.y >> 16; sumA += a;
                    sumR = add64u32(sumR, (p.y & 0xFFFFu) * a);
                    sumG = add64u32(sumG, (p.x >> 16) * a);
                    sumB = add64u32(sumB, (p.x & 0xFFFFu) * a);
                }
            } else {
                for (uint sx = uint(i0); sx <= uint(i1); ++sx) {
                    uint2 p = gsPx[sx]; uint a = p.y >> 16; sumA += a;
                    sumR = add64u32(sumR, (p.y & 0xFFFFu) * a);
                    sumG = add64u32(sumG, (p.x >> 16) * a);
                    sumB = add64u32(sumB, (p.x & 0xFFFFu) * a);
                }
            }
        }
        for (uint pos = x0; pos < x1; ++pos) {
            int xIn = int(pos) + r;
            if (xIn < int(w)) {
                uint2 p = gsPx[uint(xIn)]; uint a = p.y >> 16;
                cnt += 1u; sumA += a;
                sumR = add64u32(sumR, (p.y & 0xFFFFu) * a);
                sumG = add64u32(sumG, (p.x >> 16) * a);
)HLSL"
R"HLSL(                sumB = add64u32(sumB, (p.x & 0xFFFFu) * a);
            }
            int xOut = int(pos) - r - 1;
            if (xOut >= i0) {
                uint2 p = gsPx[uint(xOut)]; uint a = p.y >> 16;
                cnt -= 1u; sumA -= a;
                sumR = sub64u32(sumR, (p.y & 0xFFFFu) * a);
                sumG = sub64u32(sumG, (p.x >> 16) * a);
                sumB = sub64u32(sumB, (p.x & 0xFFFFu) * a);
            }
            uint outR = 65535u, outG = 65535u, outB = 65535u, outA = 0u;
            if (sumA != 0u) {
                uint numA = sumA + (cnt >> 1);
                outA = (sumA >= maxSumARaw) ? 65535u
                     : ((cnt == win && winMagic != 0u) ? (mulHi32(numA, winMagic) >> winShift) : (numA / cnt));
                uint2 halfA = uint2(sumA >> 1, 0u);
                float invDen = 1.0 / float(sumA);
                outR = fastDiv64by32_16_inv(add64(sumR, halfA), sumA, invDen);
                outG = fastDiv64by32_16_inv(add64(sumG, halfA), sumA, invDen);
                outB = fastDiv64by32_16_inv(add64(sumB, halfA), sumA, invDen);
            }
            tmpRgba[rowBase + pos] = uint2((outB & 0xFFFFu) | ((outG & 0xFFFFu) << 16),
                                           (outR & 0xFFFFu) | ((outA & 0xFFFFu) << 16));
        }
    }
}
)HLSL";

inline constexpr char blurGenSpatialVChunkSumShaderText[] =
R"HLSL(
cbuffer BlurSpatialCB : register(b0) {
    int originX, originY, localX0, localY0;
    int localX1, localY1, prevX0, prevY0;
    int prevX1, prevY1, blurDim, gridOriginX;
    int gridOriginY;
    uint tileW, tileH, gridCols;
    uint gridRows, slotStridePixels, tileMapOffset, blurRadius;
    uint stretch, wSrc, overwriteFlag, colorMode;
    uint brightness, hasPrevRect, blurMode, passFlags;
    uint packedStride, winMagic, winShift, cSize;
    uint cSizeMagic, cSizeShift, pad0, pad1;
};
StructuredBuffer<uint2> tmpRgba : register(t0);
RWStructuredBuffer<uint4> chunkSums : register(u0);

uint2 add64u32(uint2 a, uint b) { uint lo = a.x + b; return uint2(lo, a.y + (lo < a.x ? 1u : 0u)); }

// 100% coalesced 16-row vertical chunk sums packed into single uint4 (16B LDG/STG.128):
//   .x = sumA[19:0] | (rHi[3:0]<<20) | (gHi[3:0]<<24) | (bHi[3:0]<<28), .y = rLo, .z = gLo, .w = bLo
[numthreads(32, 1, 1)]
void mainVChunkSum16(uint3 gid : SV_GroupID, uint3 gtid : SV_GroupThreadID) {
    uint w = uint(localX1 - localX0);
    uint h = uint(localY1 - localY0);
    uint col = gid.x * 32u + gtid.x;
    if (col >= w) return;
    uint y0 = gid.y << 4;
    uint y1 = min(h, y0 + 16u);
    uint sA = 0u;
    uint2 sR = uint2(0u, 0u), sG = uint2(0u, 0u), sB = uint2(0u, 0u);
    for (uint y = y0; y < y1; ++y) {
        uint2 p = tmpRgba[y * packedStride + col];
        uint a = p.y >> 16;
        sA += a;
        sR = add64u32(sR, (p.y & 0xFFFFu) * a);
        sG = add64u32(sG, (p.x >> 16) * a);
        sB = add64u32(sB, (p.x & 0xFFFFu) * a);
    }
    uint hdr = (sA & 0xFFFFFu) | ((sR.y & 15u) << 20) | ((sG.y & 15u) << 24) | ((sB.y & 15u) << 28);
    chunkSums[gid.y * packedStride + col] = uint4(hdr, sR.x, sG.x, sB.x);
}
)HLSL";

inline constexpr char blurGenSpatialVShaderText[] =
R"HLSL(
cbuffer BlurSpatialCB : register(b0) {
    int originX, originY, localX0, localY0;
    int localX1, localY1, prevX0, prevY0;
    int prevX1, prevY1, blurDim, gridOriginX;
    int gridOriginY;
    uint tileW, tileH, gridCols;
    uint gridRows, slotStridePixels, tileMapOffset, blurRadius;
    uint stretch, wSrc, overwriteFlag, colorMode;
    uint brightness, hasPrevRect, blurMode, passFlags;
    uint packedStride, winMagic, winShift, cSize;
    uint cSizeMagic, cSizeShift, pad0, pad1;
};
StructuredBuffer<uint2> tmpRgba : register(t0);
Buffer<uint> percepLut16 : register(t1);
StructuredBuffer<uint4> chunkSums : register(t2);
RWStructuredBuffer<uint2> carryBuf : register(u0);

uint3 percepFwd(uint r16, uint g16, uint b16, uint bLevel) {
    uint bi = min(bLevel, 4u) * 32769u;
    uint t0 = percepLut16[bi + ((r16 + (r16 & 1u)) >> 1)];
    uint t1 = percepLut16[bi + ((g16 + (g16 & 1u)) >> 1)];
    uint t2 = percepLut16[bi + ((b16 + (b16 & 1u)) >> 1)];
    uint c0 = min((10287u * t0 + 20957u * t1 +  1525u * t2 + 16384u) >> 15, 32768u);
    uint c1 = min(( 5089u * t0 + 24837u * t1 +  2842u * t2 + 16384u) >> 15, 32768u);
    uint c2 = min((  581u * t0 +  3587u * t1 + 28605u * t2 + 16384u) >> 15, 32768u);
    return uint3((percepLut16[5u * 32769u + c0] * 65535u + 16384u) >> 15,
                 (percepLut16[5u * 32769u + c1] * 65535u + 16384u) >> 15,
                 (percepLut16[5u * 32769u + c2] * 65535u + 16384u) >> 15);
}
uint invRowClamp(int hi0, int hi1, int hi2, uint lo0, uint lo1, uint lo2, uint t0, uint t1, uint t2) {
    int sumHi = hi0 * int(t0) + hi1 * int(t1) + hi2 * int(t2);
    uint sumLo = lo0 * t0 + lo1 * t1 + lo2 * t2 + 16384u;
    return uint(clamp(sumHi + int(sumLo >> 15), 0, 32768));
}
uint3 percepInv(uint c0, uint c1, uint c2, uint bLevel) {
    uint bi = min(bLevel, 4u);
    uint t0 = percepLut16[6u * 32769u + ((c0 + (c0 & 1u)) >> 1)];
    uint t1 = percepLut16[6u * 32769u + ((c1 + (c1 & 1u)) >> 1)];
    uint t2 = percepLut16[6u * 32769u + ((c2 + (c2 & 1u)) >> 1)];
    uint k0 = invRowClamp( 5, -5,  0, 15476u, 11736u,  5555u, t0, t1, t2);
    uint k1 = invRowClamp(-2,  2, -1, 28682u,  9586u, 27269u, t0, t1, t2);
    uint k2 = invRowClamp( 0, -1,  1,   981u, 26436u,  5346u, t0, t1, t2);
    uint tbl = (7u + bi) * 32769u;
    return uint3((percepLut16[tbl + k0] * 65535u + 16384u) >> 15,
                 (percepLut16[tbl + k1] * 65535u + 16384u) >> 15,
                 (percepLut16[tbl + k2] * 65535u + 16384u) >> 15);
}
uint mulHi32(uint a, uint b) {
    uint p0 = (a & 65535u) * (b & 65535u);
    uint p1 = (a >> 16) * (b & 65535u);
    uint p2 = (a & 65535u) * (b >> 16);
    uint p3 = (a >> 16) * (b >> 16);
    uint mid = (p0 >> 16) + (p1 & 65535u) + (p2 & 65535u);
    return p3 + (p1 >> 16) + (p2 >> 16) + (mid >> 16);
}
uint2 add64(uint2 a, uint2 b) { uint lo = a.x + b.x; return uint2(lo, a.y + b.y + (lo < a.x ? 1u : 0u)); }
uint2 add64u32(uint2 a, uint b) { uint lo = a.x + b; return uint2(lo, a.y + (lo < a.x ? 1u : 0u)); }
uint2 sub64(uint2 a, uint2 b) { return uint2(a.x - b.x, a.y - b.y - (a.x < b.x ? 1u : 0u)); }
uint2 sub64u32(uint2 a, uint b) { return uint2(a.x - b, a.y - (a.x < b ? 1u : 0u)); }
bool gt64(uint2 a, uint2 b) { return (a.y > b.y) || (a.y == b.y && a.x > b.x); }
bool ge64(uint2 a, uint2 b) { return (a.y > b.y) || (a.y == b.y && a.x >= b.x); }
uint2 mul32to64(uint a, uint b) { return uint2(a * b, mulHi32(a, b)); }
uint2 mul16x32to64(uint q16, uint den) {
    uint lo32 = q16 * den;
    uint hi32 = (q16 * (den >> 16) + ((q16 * (den & 65535u)) >> 16)) >> 16;
    return uint2(lo32, hi32);
}
uint fastDiv64by32_16_inv(uint2 num, uint den, float invDen) {
    float fNum = float(num.y) * 4294967296.0 + float(num.x);
    uint q = uint(clamp(fNum * invDen, 0.0, 65535.0));
    uint2 prod = mul16x32to64(q, den);
    if (q > 0u && gt64(prod, num)) {
        q -= 1u;
        prod = sub64u32(prod, den);
        if (q > 0u && gt64(prod, num)) q -= 1u;
    } else {
        uint2 rem = sub64(num, prod);
        if (rem.y != 0u || rem.x >= den) {
            q += 1u;
            rem = sub64u32(rem, den);
            if (rem.y != 0u || rem.x >= den) q += 1u;
        }
    }
    return q;
}
uint fastDivTerm(uint num, uint den) {
    uint q = uint(float(num) / float(den));
    uint prod = q * den;
    if (prod > num) { q -= 1u; }
    else if (num - prod >= den) { q += 1u; }
    return q;
}

void writeCarryPixel(uint outIdx, int lx, int ly, uint srcR, uint srcG, uint srcB, uint srcA, bool isFinal) {
    uint2 srcPacked = uint2((srcB & 0xFFFFu) | ((srcG & 0xFFFFu) << 16),
                            (srcR & 0xFFFFu) | ((srcA & 0xFFFFu) << 16));
    if (!isFinal || stretch == 0u || hasPrevRect == 0u) {
        carryBuf[outIdx] = srcPacked;
    } else {
        bool inPrev = (lx >= prevX0 && lx < prevX1 && ly >= prevY0 && ly < prevY1);
        if (!inPrev) {
            if (overwriteFlag != 0u) {
                carryBuf[outIdx] = srcPacked;
            }
        } else {
            uint2 dstPacked = carryBuf[outIdx];
            uint dstB = dstPacked.x & 0xFFFFu;
            uint dstG = dstPacked.x >> 16;
            uint dstR = dstPacked.y & 0xFFFFu;
            uint dstA = dstPacked.y >> 16;

            uint termSrc = srcA * wSrc;
            uint newA = (dstA * stretch + termSrc) >> 15;
            if (srcA == 0u) {
                // Keep dst RGB untouched.
            } else if (dstA == 0u) {
                dstR = srcR; dstG = srcG; dstB = srcB;
            } else {
                uint denomA = (newA != 0u) ? newA : 1u;
                uint tSrc = fastDivTerm(termSrc, denomA);
                uint tPrev = 32768u - tSrc;
                if (colorMode == 1u) {
                    uint pSrc = min(tSrc, 32768u);
                    uint pPrev = 32768u - pSrc;
                    if (any(uint3(srcR, srcG, srcB) != uint3(dstR, dstG, dstB)) && pPrev != 0u) {
                        if (pSrc != 0u) {
                            uint3 pA = percepFwd(srcR, srcG, srcB, brightness);
                            uint3 pB = percepFwd(dstR, dstG, dstB, brightness);
                            uint3 pM = pA;
                            if (any(pA != pB)) {
                                pM = (pA * pSrc + pB * pPrev + 16384u) >> 15;
                            }
                            uint3 rgb = percepInv(pM.x, pM.y, pM.z, brightness);
                            dstR = rgb.x; dstG = rgb.y; dstB = rgb.z;
                        }
                    } else {
                        dstR = srcR; dstG = srcG; dstB = srcB;
                    }
                } else {
                    dstR = ((srcR * tSrc + dstR * tPrev) >> 15) & 0xFFFFu;
                    dstG = ((srcG * tSrc + dstG * tPrev) >> 15) & 0xFFFFu;
                    dstB = ((srcB * tSrc + dstB * tPrev) >> 15) & 0xFFFFu;
                }
            }
            carryBuf[outIdx] = uint2((dstB & 0xFFFFu) | ((dstG & 0xFFFFu) << 16),
                                     (dstR & 0xFFFFu) | ((newA & 0xFFFFu) << 16));
        }
    }
}

// 100% coalesced 32-column vertical strips for ALL heights 1..2048 (0 LDS, 0 barriers, 100% coalesced RMW!)
// Uses 16-row pre-summed uint4 chunks when (passFlags & 8u) != 0u for flat O(1) cost up to R=512!
[numthreads(32, 1, 1)]
void mainVChunkBox(uint3 gid : SV_GroupID, uint3 gtid : SV_GroupThreadID) {
    if (localX0 < 0 || localX1 > blurDim || localX0 >= localX1) return;
    if (localY0 < 0 || localY1 > blurDim || localY0 >= localY1) return;

    uint w = uint(localX1 - localX0);
    uint h = uint(localY1 - localY0);
    uint col = gid.x * 32u + gtid.x;
    if (col >= w) return;
    int lx = localX0 + int(col);

    uint stripH = passFlags >> 16;
    if (stripH == 0u) stripH = 32u;
    uint y0 = gid.y * stripH;
    if (y0 >= h) return;
    uint y1 = min(h, y0 + stripH);

    int r = int(blurRadius);
    uint win = blurRadius * 2u + 1u;
    uint countH = uint(min(localX1 - 1, lx + r) - max(localX0, lx - r) + 1);
    uint m = (blurRadius + countH * 255u) / win;
    uint2 maxSumA = mul32to64(win, 0xfeff01u);
    bool isFinal = (passFlags & 4u) != 0u;
    bool useChunks = (passFlags & 8u) != 0u;
    uint outStride = isFinal ? uint(blurDim) : packedStride;

    int i0 = max(0, int(y0) - r);
    int i1 = min(int(h) - 1, int(y0) + r - 1);
    uint cnt = (m != 0u && i1 >= i0) ? uint(i1 - i0 + 1) : 0u;
    uint sumA = 0u;
    uint2 sumR = uint2(0u, 0u), sumG = uint2(0u, 0u), sumB = uint2(0u, 0u);

    if (m != 0u && i1 >= i0) {
        uint kStart = (uint(i0) + 15u) >> 4;
        uint kEnd   = (uint(i1) + 1u) >> 4;
        if (useChunks && kEnd > kStart) {
            for (uint k = kStart; k < kEnd; ++k) {
                uint4 cs = chunkSums[k * packedStride + col];
                sumA += (cs.x & 0xFFFFFu);
                sumR = add64(sumR, uint2(cs.y, (cs.x >> 20) & 15u));
                sumG = add64(sumG, uint2(cs.z, (cs.x >> 24) & 15u));
                sumB = add64(sumB, uint2(cs.w, (cs.x >> 28) & 15u));
            }
            uint leftEnd = kStart << 4;
            for (uint sy = uint(i0); sy < leftEnd; ++sy) {
                uint2 p = tmpRgba[sy * packedStride + col]; uint a = p.y >> 16;
                sumA += a;
                sumR = add64u32(sumR, (p.y & 0xFFFFu) * a);
                sumG = add64u32(sumG, (p.x >> 16) * a);
                sumB = add64u32(sumB, (p.x & 0xFFFFu) * a);
            }
            uint rightStart = kEnd << 4;
            for (uint sy = rightStart; sy <= uint(i1); ++sy) {
                uint2 p = tmpRgba[sy * packedStride + col]; uint a = p.y >> 16;
                sumA += a;
                sumR = add64u32(sumR, (p.y & 0xFFFFu) * a);
                sumG = add64u32(sumG, (p.x >> 16) * a);
                sumB = add64u32(sumB, (p.x & 0xFFFFu) * a);
            }
        } else {
            for (uint sy = uint(i0); sy <= uint(i1); ++sy) {
                uint2 p = tmpRgba[sy * packedStride + col]; uint a = p.y >> 16;
                sumA += a;
                sumR = add64u32(sumR, (p.y & 0xFFFFu) * a);
                sumG = add64u32(sumG, (p.x >> 16) * a);
                sumB = add64u32(sumB, (p.x & 0xFFFFu) * a);
            }
        }
    }

    for (uint pos = y0; pos < y1; ++pos) {
        uint srcR = 65535u, srcG = 65535u, srcB = 65535u, srcA = 0u;
        if (m != 0u) {
            int yIn = int(pos) + r;
            if (yIn < int(h)) {
                uint2 p = tmpRgba[uint(yIn) * packedStride + col]; uint a = p.y >> 16;
                cnt += 1u; sumA += a;
                sumR = add64u32(sumR, (p.y & 0xFFFFu) * a);
                sumG = add64u32(sumG, (p.x >> 16) * a);
                sumB = add64u32(sumB, (p.x & 0xFFFFu) * a);
            }
            int yOut = int(pos) - r - 1;
            if (yOut >= i0) {
                uint2 p = tmpRgba[uint(yOut) * packedStride + col]; uint a = p.y >> 16;
                cnt -= 1u; sumA -= a;
                sumR = sub64u32(sumR, (p.y & 0xFFFFu) * a);
                sumG = sub64u32(sumG, (p.x >> 16) * a);
                sumB = sub64u32(sumB, (p.x & 0xFFFFu) * a);
            }
            if (sumA != 0u) {
                uint numA = sumA + (cnt >> 1);
                srcA = ge64(mul16x32to64(m, sumA), maxSumA) ? 65535u
                     : ((cnt == win && winMagic != 0u) ? (mulHi32(numA, winMagic) >> winShift) : (numA / cnt));
                uint2 halfA = uint2(sumA >> 1, 0u);
                float invDen = 1.0 / float(sumA);
                srcR = fastDiv64by32_16_inv(add64(sumR, halfA), sumA, invDen);
                srcG = fastDiv64by32_16_inv(add64(sumG, halfA), sumA, invDen);
                srcB = fastDiv64by32_16_inv(add64(sumB, halfA), sumA, invDen);
                if (isFinal && colorMode == 1u) {
                    uint3 rgb = percepInv(srcR, srcG, srcB, brightness);
                    srcR = rgb.x; srcG = rgb.y; srcB = rgb.z;
                }
            }
        }
        int ly = localY0 + int(pos);
)HLSL"
R"HLSL(        uint outIdx = isFinal ? (uint(ly) * outStride + uint(lx)) : (pos * outStride + col);
        writeCarryPixel(outIdx, lx, ly, srcR, srcG, srcB, srcA, isFinal);
    }
}
)HLSL";

inline constexpr char liquifyWarpBilinearShaderText[] =
R"HLSL(
cbuffer LiquifyWarpBilinearCB : register(b0) {
    uint dstW;
    uint dstH;
    uint srcW;
    uint srcH;
    int srcOriginX;
    int srcOriginY;
    int dstOriginX;
    int dstOriginY;
    uint fillAlpha;
    uint numCh;
    uint pad0;
    uint pad1;
};

// Packed pixel layout: B(0..7) | G(8..15) | R(16..23) | A(24..31).
// For 1-channel Gray, byte 0..7 holds Luma and byte 24..31 holds Alpha.
StructuredBuffer<uint> gSrcPixels : register(t0);
StructuredBuffer<int2> gDisp : register(t1);
RWStructuredBuffer<uint> gDstPixels : register(u0);

void sampleSrc(int cx, int cy, out uint a, out uint c0, out uint c1, out uint c2) {
    int lx = cx - srcOriginX;
    int ly = cy - srcOriginY;
    if (lx < 0 || ly < 0 || uint(lx) >= srcW || uint(ly) >= srcH) {
        a = fillAlpha & 0xFFu;
        c0 = 0u;
        c1 = 0u;
        c2 = 0u;
        return;
    }
    uint px = gSrcPixels[uint(ly) * srcW + uint(lx)];
    c0 = px & 0xFFu;
    c1 = (px >> 8) & 0xFFu;
    c2 = (px >> 16) & 0xFFu;
    a = (px >> 24) & 0xFFu;
}

[numthreads(8, 8, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= dstW || tid.y >= dstH) return;
    uint idx = tid.y * dstW + tid.x;
    int2 d = gDisp[idx];

    // Exact arithmetic floor division by 256 (two's complement shift right).
    int ix = d.x >> 8;
    int iy = d.y >> 8;
    uint fx = uint(d.x) & 255u;
    uint fy = uint(d.y) & 255u;
    uint invFx = 256u - fx;
    uint invFy = 256u - fy;

    int sx = dstOriginX + int(tid.x) + ix;
    int sy = dstOriginY + int(tid.y) + iy;

    uint a00, b00, g00, r00;
    uint a01, b01, g01, r01;
    uint a10, b10, g10, r10;
    uint a11, b11, g11, r11;
    sampleSrc(sx,     sy,     a00, b00, g00, r00);
    sampleSrc(sx + 1, sy,     a01, b01, g01, r01);
    sampleSrc(sx,     sy + 1, a10, b10, g10, r10);
    sampleSrc(sx + 1, sy + 1, a11, b11, g11, r11);

    uint w00 = a00 * invFy * invFx;
    uint w01 = a01 * invFy * fx;
    uint w10 = a10 * fy * invFx;
    uint w11 = a11 * fy * fx;
    uint wSum = w00 + w01 + w10 + w11;

    if (wSum == 0u) {
        // Exact CSP/UDM contract: *dstAlpha = 0, memset(dstColor, 0xFF, numCh)!
        gDstPixels[idx] = 0x00FFFFFFu;
        return;
    }

    uint outA = (wSum >> 16) & 0xFFu;
    uint out0 = 0u;
    uint out1 = 0u;
    uint out2 = 0u;
    if (numCh >= 1u) {
        out0 = (b00 * w00 + b01 * w01 + b10 * w10 + b11 * w11) / wSum;
    }
    if (numCh >= 3u) {
        out1 = (g00 * w00 + g01 * w01 + g10 * w10 + g11 * w11) / wSum;
        out2 = (r00 * w00 + r01 * w01 + r10 * w10 + r11 * w11) / wSum;
    }
    gDstPixels[idx] = (out0 & 0xFFu) | ((out1 & 0xFFu) << 8) | ((out2 & 0xFFu) << 16) | (outA << 24);
}
)HLSL";

} // namespace BrushLabVram
