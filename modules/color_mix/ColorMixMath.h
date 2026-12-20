#pragma once
// Pure zero-Win32 math, pixel blending, and SubTool side-table logic for
// channelB.colorMix (ColorMix Vivid / Deep brush blending modes).
//
// Perceptual pigment mixing formulas (Vivid / Deep luminance-preserving carry & modulation):
//   Given foreground sRGB P = (Pr, Pg, Pb) in [0,1], canvas sRGB C = (Cr, Cg, Cb) in [0,1],
//   canvas alpha ac in [0,1]:
//     1. NormalizeChroma(X): v = max(Xr, Xg, Xb); if v <= 0 return (1,1,1), else X / v.
//     2. Dominant channel k = argmax_i P_i (tie-break: R first, then G if >, then B if >).
//     3. Chroma distance d = |P_hat[k] - C_hat[k]| = clamp(1 - C_hat[k], 0, 1).
//     4. Backoff factor t = clamp(d + (1 - ac), 0, 1).
//     5. Mode denominator:
//          Vivid (mode=1): denom = max(Cr, Cg, Cb, 2^-14)
//          Deep  (mode=2): denom = 1.0
//     6. Modulated base: M_i = 0.75 * C_i + 0.25 * (C_i * P_i / denom)
//     7. Effective ink:  P'_i = clamp(M_i + t * (P_i - M_i), 0, 1)

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>

namespace ColorMixMath {

enum class PaintMode : uint32_t {
    Normal   = 0,
    Vivid    = 1,
    Deep     = 2,
};

inline constexpr int32_t  kPropBrushCompositeMode     = 0x001e;     // Ink -> Blending mode (anchors 通常化透明像素; NEVER Dual Brush 0xc36e)
inline constexpr int32_t  kPropBrushHardness          = 0x0406;     // Brush tip -> Hardness (硬度, 1..100, anchors 轮廓散焦)
inline constexpr int32_t  kPropBrushUsePatternImage   = 0x0431;     // Brush tip -> Tip shape (0=圆形, 1=素材)
inline constexpr int32_t  kPropBrushWaterColorType    = 0x0438;     // Color Mixing -> 基色混合 (0=混色/WetM3, 1=渗化/WetM1, 2=叠色/WetM2)
inline constexpr int32_t  kColorMixNativeWaterColorType   = 2;          // Underlying native 0x0438 mode for 鲜艳/深沉（ColorMix）: 2=叠色/WetM2 (keeps 合成模式 0x001e ENABLED!)
inline constexpr int32_t  kPropBrushMixColor          = 0x0439;     // Color Mixing -> Amount of paint (颜料量, 0..100 -> Blending = 100 - val)
inline constexpr int32_t  kPropBrushMixAlpha          = 0x043b;     // Color Mixing -> Density of paint (颜料浓度, 0..100)
inline constexpr int32_t  kPropBrushMixAlphaEffector  = 0x043c;     // Color Mixing -> Density of paint dynamics (颜料浓度 笔压/速度/随机)
inline constexpr int32_t  kPropBrushMixColorExtension = 0x043d;     // Color Mixing -> Color stretch (色彩延伸, 0..100 -> Persistence = min(95, val))
inline constexpr int32_t  kPropBrushUseWaterColor     = 0x043e;     // Color Mixing -> ON/OFF toggle (bool)
inline constexpr int32_t  kPropBrushColorMixingMode   = 0x043f;     // Color Mixing -> Mixing mode (混色模式: 0=标准, 1=感官混合)
inline constexpr int32_t  kPropColorMixNormTrans          = 0x005a1201; // Positive 31-bit synthetic propId ("通常化透明像素"); MUST be >= 0 so CSP click dispatcher (test esi,esi; js) accepts clicks!
inline constexpr int32_t  kPropColorMixDefocus            = 0x005a1202; // Positive 31-bit synthetic propId ("轮廓散焦", wt=0 slider/indicator, 1..100)
inline constexpr int32_t  kPropColorMixDefocusMaterial    = 0x005a1203; // Positive 31-bit synthetic propId ("应用到素材笔尖", wt=3 checkbox)
inline constexpr int32_t  kPropColorMixDefocusEnable      = 0x005a1204; // Leading CheckBox propId for "轮廓散焦" (mutually exclusive with 硬度)
inline constexpr int32_t  kPropColorMixHardnessEnable     = 0x005a1205; // Leading CheckBox propId for native "硬度" (0x0406)
inline constexpr int32_t  kSynthValueVivid        = 0x101;
inline constexpr int32_t  kSynthValueDeep         = 0x102;
inline constexpr wchar_t  kLabelVivid[]           = L"\u9c9c\u8273";                         // 鲜艳
inline constexpr wchar_t  kLabelDeep[]            = L"\u6df1\u6c89";                         // 深沉
inline constexpr wchar_t  kLabelNormTrans[]       = L"\u901a\u5e38\u5316\u900f\u660e\u50cf\u7d20"; // 通常化透明像素
inline constexpr wchar_t  kLabelDefocus[]         = L"\u8f6e\u5ed3\u6563\u7126";             // 轮廓散焦
inline constexpr wchar_t  kLabelDefocusMaterial[] = L"\u5e94\u7528\u5230\u7d20\u6750\u7b14\u5c16"; // 应用到素材笔尖
inline constexpr wchar_t  kTipNormTrans[]         =
    L"\u5728\u900f\u660e\u6216\u534a\u900f\u660e\u50cf\u7d20\u4e0a\u4f7f\u7528\u6df7\u5408\u6a21\u5f0f\u7ed8\u5236\u65f6\u6309\u901a\u5e38\u65b9\u5f0f\u89c4\u8303\u8fb9\u7f18\u6df7\u5408\uff0c\u4f7f\u6df7\u5408\u6a21\u5f0f\u5411\u900f\u660e\u533a\u57df\u8fc7\u6e21\u66f4\u81ea\u7136\u5e73\u987a\uff0c\u51cf\u5c11\u6697\u8fb9\u3001\u5f02\u5e38\u8272\u504f\u6216\u751f\u786c\u5206\u754c\uff08\u9002\u7528\u4e8e\u666e\u901a\u7b14\u5237\u53ca\u53e0\u8272/\u9c9c\u8273/\u6df1\u6c89\uff0c\u4e0d\u4f5c\u7528\u4e8e\u539f\u751f\u201c\u6df7\u8272\u201d\u4e0e\u201c\u6e17\u5316\u201d\uff09\u3002";
inline constexpr wchar_t  kTipDefocus[]           =
    L"\u52fe\u9009\u540e\u542f\u7528\u5e76\u66ff\u4ee3\u201c\u786c\u5ea6\u201d\u751f\u6548\uff0c\u8bbe\u7f6e\u753b\u7b14\u524d\u7aef\u8f6e\u5ed3\u7684\u5f84\u5411\u6563\u7126\u7a0b\u5ea6\u3002\u6570\u503c\u8d8a\u5927\u8fb9\u7f18\u67d4\u5316\u8fc7\u6e21\u8303\u56f4\u8d8a\u5bbd\uff1b\u53f3\u952e\u53ef\u5207\u6362\u6ed1\u5757\u6216\u6307\u793a\u5668\u5e76\u81ea\u5b9a\u4e49\u6863\u4f4d\u3002";
inline constexpr wchar_t  kTipDefocusMaterial[]   =
    L"\u52fe\u9009\u540e\uff0c\u5c06\u201c\u8f6e\u5ed3\u6563\u7126\u201d\u7684\u8f6e\u5ed3\u8fb9\u7f18\u5f84\u5411\u67d4\u5316\u6548\u679c\u540c\u6837\u5e94\u7528\u5230\u4f7f\u7528\u7d20\u6750\u56fe\u50cf\u4f5c\u4e3a\u7b14\u5c16\u5f62\u72b6\u7684\u753b\u7b14\u3002";
inline constexpr wchar_t  kTipWaterColorExtra[]   =
    L"\r\n\u30fb\u6df7\u8272\uff1a\u7efc\u5408\u6df7\u5408\u7b14\u5c16\u8303\u56f4\u5185\u7684\u5168\u90e8\u57fa\u5e95\u50cf\u7d20\u3002\r\n\u30fb\u6e17\u5316\uff1a\u5c06\u57fa\u5e95\u5404\u50cf\u7d20\u5411\u5468\u56f4\u6563\u5f00\u5e76\u67d4\u548c\u5ef6\u5c55\u3002\r\n\u30fb\u53e0\u8272\uff1a\u4fdd\u7559\u5e95\u8272\u5c42\u6b21\u7684\u540c\u65f6\u53e0\u52a0\u63cf\u753b\u8272\u5e76\u9002\u5ea6\u6df7\u8272\u3002\r\n\u30fb\u9c9c\u8273\uff1a\u5728\u53e0\u8272\u6df7\u8272\u65f6\u4fdd\u6301\u9ad8\u9971\u548c\u4e0e\u660e\u5feb\u9c9c\u4eae\u7684\u8272\u5f69\u8fc7\u6e21\u3002\r\n\u30fb\u6df1\u6c89\uff1a\u5728\u53e0\u8272\u6df7\u8272\u65f6\u5448\u73b0\u6d53\u90c1\u6c89\u7a33\u3001\u5c42\u6b21\u6e10\u6df1\u7684\u878d\u5408\u6548\u679c\u3002\r\n\u6ce8\uff1a\u201c\u9c9c\u8273\u201d\u4e0e\u201c\u6df1\u6c89\u201d\u5728\u5f00\u542f GPU \u663e\u5b58\u52a0\u901f\u65f6\u542f\u7528 2D \u989c\u6599\u50a8\u69fd\u5e73\u6d41\uff0c\u5173\u95ed\u52a0\u901f\u65f6\u81ea\u52a8\u56de\u9000\u4e3a CPU \u5355\u8272\u5e73\u6ed1\u6df7\u5408\u3002";
inline constexpr wchar_t  kHelpTitleNormTrans[]   =
    L"\u5173\u4e8e\u201c\u901a\u5e38\u5316\u900f\u660e\u50cf\u7d20\u201d";
inline constexpr wchar_t  kHelpBodyNormTrans[]    =
    L"\u5728\u900f\u660e\u6216\u534a\u900f\u660e\u50cf\u7d20\u4e0a\u4f7f\u7528\u6df7\u5408\u6a21\u5f0f\u7ed8\u5236\u65f6\uff0c\u5c06\u900f\u660e\u533a\u57df\u6309\u901a\u5e38\u5408\u6210\u65b9\u5f0f\u89c4\u8303\u5904\u7406\u3002\r\n\u5f00\u542f\u540e\u53ef\u4f7f\u7279\u6b8a\u6df7\u5408\u6a21\u5f0f\u5411\u900f\u660e\u8fb9\u7f18\u8fc7\u6e21\u66f4\u81ea\u7136\u5e73\u987a\uff0c\u51cf\u5c11\u6697\u8fb9\u3001\u5f02\u5e38\u8272\u504f\u6216\u751f\u786c\u5206\u754c\u3002\r\n\u9002\u7528\u4e8e\u666e\u901a\u7b14\u5237\u53ca\u201c\u53e0\u8272/\u9c9c\u8273/\u6df1\u6c89\u201d\uff0c\u4e0d\u4f5c\u7528\u4e8e\u539f\u751f\u201c\u6df7\u8272\u201d\u4e0e\u201c\u6e17\u5316\u201d\u6a21\u5f0f\u3002";
inline constexpr wchar_t  kHelpTitleDefocus[]     =
    L"\u5173\u4e8e\u201c\u8f6e\u5ed3\u6563\u7126\u201d";
inline constexpr wchar_t  kHelpBodyDefocus[]      =
    L"\u52fe\u9009\u540e\u542f\u7528\u5e76\u66ff\u4ee3\u201c\u786c\u5ea6\u201d\u751f\u6548\uff0c\u7528\u4e8e\u8bbe\u7f6e\u753b\u7b14\u524d\u7aef\u8f6e\u5ed3\u7684\u5f84\u5411\u6563\u7126\u67d4\u5316\u7a0b\u5ea6\u3002\r\n\u6570\u503c\u8d8a\u5927\uff0c\u8fb9\u7f18\u67d4\u5316\u8fc7\u6e21\u8303\u56f4\u8d8a\u5bbd\uff0c\u5728\u201c\u9c9c\u8273\u201d\u4e0e\u201c\u6df1\u6c89\u201d\u7b49\u6df7\u8272\u6a21\u5f0f\u4e0b\u7684\u8272\u9636\u8fc7\u6e21\u4e5f\u8d8a\u5e73\u7f13\u7ec6\u817b\uff1b\u53f3\u952e\u53ef\u5207\u6362\u6ed1\u5757\u6216\u6307\u793a\u5668\u5e76\u81ea\u5b9a\u4e49\u6863\u4f4d\u3002";
inline constexpr wchar_t  kHelpTitleDefocusMaterial[] =
    L"\u5173\u4e8e\u201c\u5e94\u7528\u5230\u7d20\u6750\u7b14\u5c16\u201d";
inline constexpr wchar_t  kHelpBodyDefocusMaterial[]  =
    L"\u52fe\u9009\u540e\uff0c\u5c06\u201c\u8f6e\u5ed3\u6563\u7126\u201d\u7684\u8f6e\u5ed3\u5f84\u5411\u67d4\u5316\u6548\u679c\u540c\u6837\u5e94\u7528\u5230\u4f7f\u7528\u7d20\u6750\u56fe\u50cf\u4f5c\u4e3a\u7b14\u5c16\u5f62\u72b6\u7684\u753b\u7b14\u3002\r\n\u672a\u52fe\u9009\u65f6\uff0c\u8f6e\u5ed3\u6563\u7126\u4ec5\u4f5c\u7528\u4e8e\u5706\u5f62\u7b14\u5c16\u3002";
inline constexpr wchar_t  kHelpBodyWaterColor[]   =
    L"\u30fb\u6df7\u8272\uff1a\u7efc\u5408\u6df7\u5408\u7b14\u5c16\u8303\u56f4\u5185\u7684\u5168\u90e8\u57fa\u5e95\u50cf\u7d20\u8fdb\u884c\u63cf\u753b\u3002\r\n\u30fb\u6e17\u5316\uff1a\u5c06\u57fa\u5e95\u5404\u50cf\u7d20\u5411\u5468\u56f4\u6563\u5f00\u5e76\u67d4\u548c\u5ef6\u5c55\u8fdb\u884c\u63cf\u753b\u3002\r\n\u30fb\u53e0\u8272\uff1a\u4fdd\u7559\u5e95\u8272\u5c42\u6b21\u7684\u540c\u65f6\u53e0\u52a0\u63cf\u753b\u8272\u5e76\u9002\u5ea6\u6df7\u8272\u3002\r\n\u30fb\u9c9c\u8273\uff1a\u53e0\u8272\u6df7\u8272\u65f6\u4fdd\u6301\u9ad8\u9971\u548c\u4e0e\u660e\u5feb\u9c9c\u4eae\u7684\u8272\u5f69\u8fc7\u6e21\u3002\r\n\u30fb\u6df1\u6c89\uff1a\u53e0\u8272\u6df7\u8272\u65f6\u5448\u73b0\u6d53\u90c1\u6c89\u7a33\u3001\u5c42\u6b21\u6e10\u6df1\u7684\u878d\u5408\u6548\u679c\u3002\r\n\u6ce8\uff1a\u201c\u9c9c\u8273\u201d\u4e0e\u201c\u6df1\u6c89\u201d\u5728\u5f00\u542f GPU \u663e\u5b58\u52a0\u901f\u65f6\u542f\u7528 2D \u989c\u6599\u50a8\u69fd\u5e73\u6d41\uff0c\u5173\u95ed\u52a0\u901f\u65f6\u81ea\u52a8\u56de\u9000\u4e3a CPU \u5355\u8272\u5e73\u6ed1\u6df7\u5408\u3002";

// Sub Tool Detail bottom HelpBox lookup (returns true when custom title and/or body should be applied).
// Normalizes Dual Brush propIds [0xc350..0x1869f] while preserving 0x005a120x synthetic propIds.
inline bool LookupColorMixPropHelpText(int32_t propId, const wchar_t*& outTitle, const wchar_t*& outBody) noexcept {
    outTitle = nullptr;
    outBody  = nullptr;
    int32_t normId = propId;
    if (normId >= 0xc350 && normId <= 0x1869f) {
        normId -= 0xc350;
    }
    switch (normId) {
        case kPropColorMixNormTrans:
            outTitle = kHelpTitleNormTrans;
            outBody  = kHelpBodyNormTrans;
            return true;
        case kPropColorMixDefocus:
        case kPropColorMixDefocusEnable:
            outTitle = kHelpTitleDefocus;
            outBody  = kHelpBodyDefocus;
            return true;
        case kPropColorMixDefocusMaterial:
            outTitle = kHelpTitleDefocusMaterial;
            outBody  = kHelpBodyDefocusMaterial;
            return true;
        case kPropBrushWaterColorType:
            outTitle = nullptr; // Preserve host's native localized title ("关于“基色混合”")
            outBody  = kHelpBodyWaterColor;
            return true;
        default:
            return false;
    }
}
inline constexpr uint8_t  kDefocusMinPct          = 1u;
inline constexpr uint8_t  kDefocusMaxPct          = 100u;
inline constexpr double   kColorMixDefocusIndicatorStops[5] = { 1.0, 8.0, 25.0, 50.0, 100.0 };  // 5-stop indicator defaults (min=1 aligned with native 硬度 1..100)
inline constexpr size_t   kMaxStoredModes         = 2048;

inline constexpr uint32_t kStateFlagSelfMix       = 1u << 0;  // Active same-stroke self-mix for Vivid/Deep
inline constexpr uint32_t kStateFlagCarry         = 1u << 1;  // Active ColorMix bristle-carry dab-average pigment carry
inline constexpr uint32_t kStateFlagNormTrans     = 1u << 2;  // 通常化透明像素 (native CSP blend modes + ColorMix)
inline constexpr uint32_t kStateFlagTransparentFg = 1u << 3;  // Foreground is transparent ('C' eraser)
inline constexpr uint32_t kStateFlagHasFg         = 1u << 4;  // fgColorBgr populated from live color model
inline constexpr uint32_t kStateFlagSoftOpaqueCap = 1u << 5;  // bristle-carry model: explicit Watercolor/Blur stroke-end/opacity control opaque softening ON
inline constexpr uint32_t kStateFlagPressureBlend = 1u << 6;  // bristle-carry model: kLoad *= p_eff
inline constexpr uint32_t kStateFlagPressureDilute= 1u << 7;  // bristle-carry model: kDilute *= p_eff
inline constexpr uint32_t kStateFlagKeepOpacity   = 1u << 8;  // bristle-carry model: sampler 3/4*prevAAvg threshold + prevCPre replacement
inline constexpr uint32_t kStateFlagNormTransNonTs= 1u << 9;  // ColorMix non-[TS] mode for the 8 special blend modes
inline constexpr uint32_t kStateFlagLinkCspSliders= 1u << 10; // Auto-link CSP Wet paintAmt/alphaAmt to Blending/Persistence
inline constexpr uint32_t kStateFlagSoftOpaqueAuto= 1u << 11; // Auto-gate stroke-end/opacity control: OFF for Brush/WetM3, ON for Watercolor/WetM2/WetM1
inline constexpr uint32_t kStateFlagHasSubToolOvr = 1u << 12; // Current subtool has an explicit per-subtool SubToolParamStore entry

inline constexpr uint32_t kExtFlagDiamCadence     = 1u << 0;  // Use bristle-carry model diameter-adaptive spacing cadence
inline constexpr uint32_t kExtFlagWcD0Fill        = 1u << 1;  // bristle-carry model: Water Color Dilution==0% empty pixel fill with prevOut
inline constexpr uint32_t kExtFlagStrokeEndFlush  = 1u << 2;  // bristle-carry model==1 (stroke-end/opacity control): stroke-end flush attenuation by prevAAvg
inline constexpr uint32_t kExtFlagLiveAlphaAmt    = 1u << 4;  // ctx+CtxOff(0x280)[15:0] carries live per-dab CSP 0x043b+0x043c effector alphaAmt15
inline constexpr uint32_t kExtFlagLivePaintAmt    = 1u << 5;  // ctx+CtxOff(0x280)[31:16] carries (live linear CSP 0x0439+0x043a paintAmt15 + 1)
inline constexpr uint32_t kExtFlagReservoir2D     = 1u << 6;  // Scheme 2: GPU 0-readback whole-footprint bristle-carry reservoir (default; matches CPU/ColorMix)
inline constexpr uint32_t kExtFlagReservoirLocal  = 1u << 7;  // Scheme 2 opt-in (Reservoir2D=2): 64x64 per-bristle 2D local advection (PS Mixer Brush style)

// Exact inverse of CSP 5.2.1 0x27b78a0 / UDM 4.0.5 0x201b620 WetM2 pow(paintAmt, 2.5) * 32768 curve:
// restores linear 颜料量 in [0, 1] so ColorMix's pow(p, 1.6) is applied once (not p^(2.5*1.6) = p^4.0).
inline float LinearizeCspWetM2PaintAmt01(uint32_t cspCurvedPaintAmt15) noexcept {
    if (cspCurvedPaintAmt15 == 0u) return 0.0f;
    if (cspCurvedPaintAmt15 >= 32768u) return 1.0f;
    const double x = double(cspCurvedPaintAmt15) * (1.0 / 32768.0);
    const float v = static_cast<float>(std::pow(x, 0.4));
    return (v < 0.0f) ? 0.0f : ((v > 1.0f) ? 1.0f : v);
}

inline uint32_t LinearizeCspWetM2PaintAmt15(uint32_t cspCurvedPaintAmt15) noexcept {
    const float v = LinearizeCspWetM2PaintAmt01(cspCurvedPaintAmt15);
    const int q = static_cast<int>(v * 32768.0f + 0.5f);
    return (q <= 0) ? 0u : ((q >= 32768) ? 32768u : static_cast<uint32_t>(q));
}

// WetM2 ctx+CtxOff(0x280) 32-bit sideband packing (100% unused by native CSP WetM2):
//   [15:0]  = live linear alphaAmt15 (0..32768, or 0xFFFFu if absent)
//   [31:16] = live linear paintAmt15 + 1 (1..32769, or 0 if absent -> falls back to pow(ctx+0x27c, 0.4))
inline uint32_t PackWetM2LiveParams280(uint32_t alphaAmt15, uint32_t linearPaintAmt15) noexcept {
    const uint32_t lo = (alphaAmt15 <= 32768u) ? alphaAmt15 : 0xFFFFu;
    const uint32_t hi = (linearPaintAmt15 <= 32768u) ? (linearPaintAmt15 + 1u) : 0u;
    return lo | (hi << 16);
}

inline uint32_t UnpackWetM2AlphaAmt15(uint32_t packed280) noexcept {
    const uint32_t lo = packed280 & 0xFFFFu;
    return (lo <= 32768u) ? lo : 0xFFFFFFFFu;
}

inline uint32_t UnpackWetM2LinearPaintAmt15(
    uint32_t packed280, bool hasLivePaintFlag, uint32_t cspCurvedPaintAmt15) noexcept
{
    if (hasLivePaintFlag) {
        const uint32_t hi = (packed280 >> 16) & 0xFFFFu;
        if (hi >= 1u && hi <= 32769u) {
            return hi - 1u;
        }
    }
    if (cspCurvedPaintAmt15 <= 32768u) {
        return LinearizeCspWetM2PaintAmt15(cspCurvedPaintAmt15);
    }
    return 0xFFFFFFFFu;
}

// Sub Tool Detail category slice remapping (for SetCategorySliceRange):
// CSP packs { int32_t startIdx; int32_t count; } into uint64_t based on the UN-INJECTED
// OrderedPropList. Injecting synthetic rows right after blendOrigIdx (+1) and defAnchorOrigIdx
// (+defInjectCount) shifts subsequent category starts and expands the owning category's count so
// tail items (e.g. 笔刷浓度 0x0424 & 随间隙调整笔刷浓度 0x0425 in 笔刷笔尖) are never clipped.
struct CategorySliceRange {
    int32_t start = 0;
    int32_t count = 0;
};

inline uint64_t PackCategorySliceRange(int32_t start, int32_t count) noexcept {
    return static_cast<uint64_t>(static_cast<uint32_t>(start)) |
           (static_cast<uint64_t>(static_cast<uint32_t>(count)) << 32);
}

inline CategorySliceRange UnpackCategorySliceRange(uint64_t packed) noexcept {
    CategorySliceRange r{};
    r.start = static_cast<int32_t>(packed & 0xFFFFFFFFull);
    r.count = static_cast<int32_t>((packed >> 32) & 0xFFFFFFFFull);
    return r;
}

inline CategorySliceRange RemapCategorySliceRange(
    int32_t origStart, int32_t origCount,
    ptrdiff_t blendOrigIdx, ptrdiff_t defAnchorOrigIdx, int32_t defInjectCount) noexcept
{
    CategorySliceRange out{origStart, origCount};
    if (origStart < 0 || origCount <= 0) return out;
    const int64_t origEnd = static_cast<int64_t>(origStart) + static_cast<int64_t>(origCount);
    auto applyInjection = [&](ptrdiff_t anchorOrigIdx, int32_t addCount) noexcept {
        if (anchorOrigIdx < 0 || addCount <= 0) return;
        const int64_t idx = static_cast<int64_t>(anchorOrigIdx);
        if (idx < static_cast<int64_t>(origStart)) {
            out.start += addCount;
        } else if (idx < origEnd) {
            out.count += addCount;
        }
    };
    applyInjection(blendOrigIdx, 1);
    applyInjection(defAnchorOrigIdx, defInjectCount);
    return out;
}

// MixAlpha (颜料浓度 0x043b) row disable policy:
// Whenever Vivid/Deep is NOT active (either switched back to native 叠色, or 色彩混合 0x043e
// is unchecked, or the module is disabled in Settings), force-disable MixAlpha + its 0x043c
// effector button if native mode is 叠色 OR Color Mixing (0x043e) is turned OFF.
inline bool ShouldDisableMixAlphaRow(
    bool colorMixModeActive,
    int32_t nativeWaterColorType,
    bool hasUseWaterColor,
    int32_t useWaterColor) noexcept
{
    if (colorMixModeActive) return false;
    if (nativeWaterColorType == kColorMixNativeWaterColorType) return true;
    if (hasUseWaterColor && useWaterColor == 0) return true;
    return false;
}

// Panel tracking policy for HookGetPropDescMap (both enabled & disabled states):
// Tool Property panels often pin 颜料浓度 (0x043b) / 基色混合 (0x0438) / 色彩混合 (0x043e)
// WITHOUT pinning 混合模式 (0x001e), 硬度 (0x0406), or 笔尖形状 (0x0431). Tracking any panel
// containing these Color Mixing descriptors guarantees RowSetEnabled1/2 & SyncAllTracked...
// unlock 0x043b + its 0x043c dynamics button in Tool Property as well as Sub Tool Detail!
inline bool ShouldTrackToolPropPanelForPropDescMap(
    bool hasBlend,
    bool hasHard,
    bool hasPat,
    bool hasMixAlpha,
    bool hasWaterColor,
    bool hasUseWaterColor) noexcept
{
    return hasBlend || hasHard || hasPat || hasMixAlpha || hasWaterColor || hasUseWaterColor;
}

// Multi-dab batch carry engine constants (calibrated cadence & overlap parameters,
// 0x31a51, 0x4d2a0, 0x4cbb5, 0x208800):
//   - ColorMix Brush (0x10) / WaterColor (0x11) execute bristle-carry ONCE per batch of N={3,7,11,16,20} dabs
//     spanning ~0.50 D (7 * 0.0729 = 0.510 D, 11 * 0.0469 = 0.516 D, 16 * 0.03125 = 0.500 D),
//     NOT once per single 0.125 D dab!
//   - Each batch's combined two-pass mask M_k = B_{k-1} U A_k produces a steady-state prior-batch
//     footprint overlap of ~0.675 (0.67..0.69 across all hardness presets r9=0..3) at 100% density.
inline constexpr double kColorMixRefBatchSpanD    = 0.50;
inline constexpr float  kColorMixRefBatchCount    = 7.0f;
inline constexpr float  kColorMixRefBatchWakeBase = 0.675f;

// Longitudinal color cross-fade cap (mimics bristle-carry model A/B two-batch cross-fade window)
// for already-painted stroke pixels (stA > 0) in WetM2 ColorMix mode:
//   - stepD >= 0.75 D (first dab / wide jump): 32768 (100% full color, zero lag)
//   - Dense/normal spacing (0.01..0.25 D): 1 - exp(-max(0.025, stepD) / 0.30)
//     (5% spacing -> ~15.4%/dab, 10% spacing -> ~28.3%/dab -> ~81% cross-fade per 0.50D ColorMix batch!)
//   - Applied ONLY as wSrc = min(wSrc, effFlow15) on stA > 0; leaves outer alpha contour,
//     Dab-0 color, low-density soft brushes, and non-ColorMix brushes 100% untouched!
inline constexpr double kColorMixColorFlowTauD = 0.30;

inline uint32_t ComputeColorMixColorFlowQ15(double stepD) noexcept {
    if (stepD >= 0.75) return 32768u;
    const double effStep = (stepD < 0.025) ? 0.025 : stepD;
    const double flow = 1.0 - std::exp(-effStep / kColorMixColorFlowTauD);
    const int q = static_cast<int>(flow * 32768.0 + 0.5);
    return (q <= 1) ? 1u : ((q >= 32768) ? 32768u : static_cast<uint32_t>(q));
}

// Effective two-batch mask prior-stroke wake fraction for a moving round brush under per-dab
// brush density d in [0, 1] (d=1 -> 0.675 exact 2D bristle-carry model batch overlap; lower density reduces
// wake fraction identically to bristle-carry model!).
inline float ComputeColorMixDiskWakeBase(float effectiveDensity) noexcept {
    if (effectiveDensity <= 0.0f) return 0.0f;
    if (effectiveDensity >= 1.0f) return kColorMixRefBatchWakeBase;
    return kColorMixRefBatchWakeBase * (effectiveDensity / (effectiveDensity + 0.165f * (1.0f - effectiveDensity)));
}

// Calibrated bristle-carry model 5-tier defocus coupling (bristle-carry model, defocus-LUT, 0x501c4..0x501f4,
// 0x4cbb5..0x4cc4f, 0x200264):
//   s = 0.00 (hardest, r9=4): N=20, minStepD=0.0234375, batchSpan=0.46875 D, 2D prior-batch wake=0.4973
//   s = 0.08 (hard,    r9=3): N=16, minStepD=0.0312500, batchSpan=0.50000 D, 2D prior-batch wake=0.4358
//   s = 0.25 (medium,  r9=2): N=11, minStepD=0.0468750, batchSpan=0.51563 D, 2D prior-batch wake=0.3617
//   s = 0.50 (soft,    r9=1): N= 7, minStepD=0.0729167, batchSpan=0.51042 D, 2D prior-batch wake=0.2857
//   s = 1.00 (softest, r9=0): N= 3, minStepD=0.1250000, batchSpan=0.37500 D, 2D prior-batch wake=0.2264
inline float InterpColorMixDefocusStops5(float s, const float (&vals)[5]) noexcept {
    static constexpr float kStops[5] = { 0.00f, 0.08f, 0.25f, 0.50f, 1.00f };
    if (s <= kStops[0]) return vals[0];
    if (s >= kStops[4]) return vals[4];
    for (int i = 0; i < 4; ++i) {
        if (s <= kStops[i + 1]) {
            const float t = (s - kStops[i]) / (kStops[i + 1] - kStops[i]);
            return vals[i] + (vals[i + 1] - vals[i]) * t;
        }
    }
    return vals[4];
}

inline float ComputeColorMixDefocusBatchCount(float defocusSoftness01) noexcept {
    static constexpr float kCounts[5] = { 20.0f, 16.0f, 11.0f, 7.0f, 3.0f };
    return InterpColorMixDefocusStops5(defocusSoftness01, kCounts);
}

inline double ComputeColorMixDefocusBatchSpanD(float defocusSoftness01) noexcept {
    static constexpr float kSpans[5] = { 0.46875f, 0.50000f, 0.515625f, 0.510417f, 0.37500f };
    return static_cast<double>(InterpColorMixDefocusStops5(defocusSoftness01, kSpans));
}

inline float ComputeColorMixDefocusWakeBase(float effectiveDensity, float defocusSoftness01) noexcept {
    if (effectiveDensity <= 0.0f) return 0.0f;
    static constexpr float kWakes[5] = { 0.4973f, 0.4358f, 0.3617f, 0.2857f, 0.2264f };
    const float base = InterpColorMixDefocusStops5(defocusSoftness01, kWakes);
    if (effectiveDensity >= 1.0f) return base;
    return base * (effectiveDensity / (effectiveDensity + 0.165f * (1.0f - effectiveDensity)));
}

// Exact binary classification of all 37 CSP StrokeToLayer (comp+0x19c) blend modes for "通常化透明像素":
//   - None:            Normal (0), Multiply (2 - already exact Porter-Duff Normal on blank & semi-trans!),
//                      Erase (27), Behind (29), ReplaceAlpha (31), Burn/DodgeTone (32/33),
//                      CompareDensity (34), EraseCompare (35), and unused slots (28/30).
//   - NativePostBlend: Non-alpha-writing, non-white-matting modes (3, 6..15, 23..25).
//                      origStrokeToLayer skips baseA==0 and writes exact un-matted lerp(base, B(base,src), a15)
//                      from immutable baseReader on 0<baseA<255.
//   - UnmattedExact:   White-matting or wrong-blank modes (1, 4, 5, 16..22, 26, 36).
//                      origStrokeToLayer white-mattes base over 255 and/or writes wrong blank color + dstA>0;
//                      post-pass unconditionally lands Normal on baseA==0 and computes exact un-matted
//                      Porter-Duff Source-Over-with-Blend from immutable baseReader on 0<baseA<255.
enum class NormTransBlendKind : uint8_t {
    None            = 0,
    NativePostBlend = 1,
    UnmattedExact   = 2,
};

inline constexpr NormTransBlendKind ClassifyNormTransBlendMode(int32_t blendMode) noexcept {
    switch (blendMode) {
        case 3:  // Color Burn
        case 6:  // Darker Color
        case 7:  // Lighten
        case 8:  // Screen
        case 9:  // Color Dodge
        case 10: // Glow Dodge
        case 11: // Add
        case 12: // Add (Glow)
        case 13: // Lighter Color
        case 14: // Overlay
        case 15: // Soft Light
        case 23: // Hue
        case 24: // Saturation
        case 25: // Color
            return NormTransBlendKind::NativePostBlend;
        case 1:  // Darken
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
            return NormTransBlendKind::UnmattedExact;
        default:
            return NormTransBlendKind::None;
    }
}

inline constexpr bool IsNormTransCandidateNativeBlendMode(int32_t blendMode) noexcept {
    return ClassifyNormTransBlendMode(blendMode) != NormTransBlendKind::None;
}

// Extra UnmattedExact blend modes accelerated directly on GPU StrokeComposite when NormTrans is active
// (mode 1 Darken is already natively supported on GPU; these 11 complete all 12 UnmattedExact modes!).
inline constexpr bool IsGpuNormTransExtraBlendMode(int32_t blendMode) noexcept {
    switch (blendMode) {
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

// ColorMix "8 Special Blending Modes" (bristle-carry model .rdata @ 0x3b45a0) that distinguish non-[TS] (applies srcA prior to
// clamping while still landing Normal on dstA==0) vs [TS] (strict Porter-Duff).
inline constexpr bool IsColorMixSpecialNonTsBlendMode(int32_t blendMode) noexcept {
    switch (blendMode) {
        case 3:  // Color Burn
        case 4:  // Linear Burn / Shade
        case 9:  // Color Dodge
        case 10: // Glow Dodge
        case 11: // Add / Shine
        case 12: // Add (Glow)
        case 17: // Vivid Light
        case 18: // Linear Light
        case 20: // Hard Mix
        case 21: // Difference
            return true;
        default:
            return false;
    }
}

// Cross-DLL ABI state snapshot (CSPMODVP.dll -> CSP_BrushLab.dll via GetProcAddress).
struct ColorMixBrushStateV2 {
    uint32_t structSize       = 32u;
    uint32_t paintMode        = 0u;     // 0=Normal, 1=Vivid, 2=Deep, 3=Multiply
    uint32_t flags            = 0u;     // kStateFlag*
    uint32_t fgColorBgr       = 0u;     // Live foreground color B | (G<<8) | (R<<16)
    uint32_t selfMixGainQ15   = 32768u; // Legacy gain (32768 = 1.0x)
    uint32_t carryPersistQ15  = 18022u; // ColorMix bristle-carry Persistence in Q15 (default 0.55)
    uint32_t strokeResetEpoch = 0u;     // Increments on tool/mode/setting change
    uint32_t reserved         = 14746u; // ColorMix bristle-carry Blending in Q15 (default 0.45; 0 -> fallback 0.45)
};
static_assert(sizeof(ColorMixBrushStateV2) == 32u, "ColorMixBrushStateV2 ABI size mismatch");

// Purely additive extended cross-DLL ABI snapshot (optional CSPPlus_QueryColorMixBrushStateV3 export).
struct ColorMixBrushStateExtV3 {
    uint32_t structSize       = 64u;
    uint32_t version          = 3u;
    uint32_t dilutionQ15      = 0u;      // ColorMix Dilution in Q15 [0..32768]
    uint32_t minPressureQ15   = 0u;      // ColorMix Min Pressure in Q15 [0..32768]
    uint32_t cadenceDQ15      = 4096u;   // Base spacing cadence in Q15 of D (4096 = 0.125 D)
    uint32_t minCadenceDQ15   = 4096u;   // Min diameter-adaptive cadence in Q15 of D (bristle-carry model)
    uint32_t subToolOpacity15 = 0u;      // Live subtool opacity in Q15 (0 = unknown)
    uint32_t extFlags         = 0u;      // kExtFlag*
    uint32_t reserved[8]      = {};
};
static_assert(sizeof(ColorMixBrushStateExtV3) == 64u, "ColorMixBrushStateExtV3 ABI size mismatch");

inline constexpr float kDefaultColorMixing    = 0.45f;
inline constexpr float kDefaultColorMixPersistence = 0.55f;
inline constexpr float kDefaultColorMixCadenceD    = 0.125f;

inline float GetColorMixing01(const ColorMixBrushStateV2& st) noexcept {
    if (st.reserved == 0u) return kDefaultColorMixing;
    // Allow explicit 0% via sentinel 0x80000000u, otherwise Q15 in [1..32768] -> [0..1]
    if (st.reserved == 0x80000000u) return 0.0f;
    const uint32_t q15 = (st.reserved > 32768u) ? 32768u : st.reserved;
    return float(q15) * (1.0f / 32768.0f);
}

inline float GetColorMixPersistence01(const ColorMixBrushStateV2& st) noexcept {
    if (st.carryPersistQ15 == 0x80000000u) return 0.0f;
    const uint32_t q15 = (st.carryPersistQ15 > 32768u) ? 32768u : st.carryPersistQ15;
    return float(q15) * (1.0f / 32768.0f);
}

inline float GetColorMixDilution01(const ColorMixBrushStateExtV3& ext) noexcept {
    const uint32_t q15 = (ext.dilutionQ15 > 32768u) ? 32768u : ext.dilutionQ15;
    return float(q15) * (1.0f / 32768.0f);
}

inline float GetColorMixMinPressure01(const ColorMixBrushStateExtV3& ext) noexcept {
    const uint32_t q15 = (ext.minPressureQ15 > 32768u) ? 32768u : ext.minPressureQ15;
    return float(q15) * (1.0f / 32768.0f);
}

inline double GetColorMixCadenceD(const ColorMixBrushStateExtV3& ext) noexcept {
    if (ext.cadenceDQ15 == 0u) return double(kDefaultColorMixCadenceD);
    const uint32_t q15 = (ext.cadenceDQ15 < 754u) ? 754u : ((ext.cadenceDQ15 > 8192u) ? 8192u : ext.cadenceDQ15);
    return double(q15) * (1.0 / 32768.0);
}

inline constexpr float kDefaultColorMixReservoirDiffusion = 0.35f;

inline float GetColorMixReservoirDiffusion01(const ColorMixBrushStateExtV3& ext) noexcept {
    if (ext.reserved[0] == 0u) return kDefaultColorMixReservoirDiffusion;
    if (ext.reserved[0] == 0x80000000u) return 0.0f;
    const uint32_t q15 = (ext.reserved[0] > 32768u) ? 32768u : ext.reserved[0];
    return float(q15) * (1.0f / 32768.0f);
}

inline bool ResolveSoftOpaqueCap(const ColorMixBrushStateV2& st, bool isWatercolorTool) noexcept {
    if ((st.flags & kStateFlagSoftOpaqueAuto) != 0u) {
        return isWatercolorTool;
    }
    return (st.flags & kStateFlagSoftOpaqueCap) != 0u;
}

inline constexpr bool IsSyntheticValue(int32_t value) noexcept {
    return value == kSynthValueVivid || value == kSynthValueDeep;
}

inline constexpr PaintMode PaintModeFromSynthValue(int32_t value) noexcept {
    if (value == kSynthValueVivid) return PaintMode::Vivid;
    if (value == kSynthValueDeep)  return PaintMode::Deep;
    return PaintMode::Normal;
}

inline constexpr int32_t SynthValueFromPaintMode(PaintMode mode) noexcept {
    if (mode == PaintMode::Vivid) return kSynthValueVivid;
    if (mode == PaintMode::Deep)  return kSynthValueDeep;
    return 0;
}

inline constexpr PaintMode SanitizePaintMode(uint32_t raw) noexcept {
    if (raw == static_cast<uint32_t>(PaintMode::Vivid)) return PaintMode::Vivid;
    if (raw == static_cast<uint32_t>(PaintMode::Deep))  return PaintMode::Deep;
    return PaintMode::Normal;
}

inline float Clamp01(float v) noexcept {
    return (v < 0.0f) ? 0.0f : ((v > 1.0f) ? 1.0f : v);
}

// Exact bristle-carry model effective pressure with Min Pressure floor.
inline float ComputeColorMixPressureEff(float pressure, float minPressure) noexcept {
    pressure    = Clamp01(pressure);
    minPressure = Clamp01(minPressure);
    if (minPressure >= 1.0f - 1e-6f || pressure <= minPressure) return 0.0f;
    return Clamp01((pressure - minPressure) / (1.0f - minPressure));
}

// Exact bristle-carry model batch persistence compensation:
//   u = clamp(steps - 1, 0, 20) * 0.05
//   kPers = kPers1 + (pow(kPers1, 0.25) - kPers1) * sqrt(u)
inline float ComputeColorMixBatchPersistence(float kPers1, float steps) noexcept {
    kPers1 = Clamp01(kPers1);
    if (steps <= 1.001f) return kPers1;
    float u = (steps - 1.0f) * 0.05f;
    if (u < 0.0f) u = 0.0f;
    if (u > 1.0f) u = 1.0f;
    const float kQuarter = (kPers1 > 0.0f) ? std::pow(kPers1, 0.25f) : 0.0f;
    return Clamp01(kPers1 + (kQuarter - kPers1) * std::sqrt(u));
}

// Exact discrete-to-continuous eigenvalue match from 1 ColorMix batch step (span = 0.50 D) to a
// finer sub-step of normalized length dt = (steps * cadenceD) / 0.50 D:
//   1-batch contraction factor r = 1 - kPersBatch * alphaEff
//   sub-step contraction factor 1 - kSub * alphaEff = r^dt  =>  kSub = (1 - r^dt) / alphaEff
// Preserves BOTH the exact 1-batch ColorMix fixed point AND the exact spatial mixing/carry speed
// across all CadenceD (0.05..0.25 D), Blending (0..100%), Dilution (0..100%), Persistence (0..100%).
inline float ComputeColorMixSubstepPersistence(float kPersBatch, float alphaEff, float dt) noexcept {
    kPersBatch = Clamp01(kPersBatch);
    if (kPersBatch <= 0.0f || dt <= 0.0f) return 0.0f;
    if (std::fabs(dt - 1.0f) <= 1e-4f) return kPersBatch;
    alphaEff = Clamp01(alphaEff);
    if (alphaEff < 1e-4f) return Clamp01(kPersBatch * dt);
    const float r = 1.0f - kPersBatch * alphaEff;
    if (r <= 1e-6f) {
        // Smooth 1-batch convergence (95% in 1 batch span = 0.50 D) when r == 0 (Pers=0% & Blend=0%)
        return Clamp01((1.0f - std::pow(0.05f, dt)) / alphaEff);
    }
    return Clamp01((1.0f - std::pow(r, dt)) / alphaEff);
}

// Continuous-time ODE persistence step for self-compounding wetTilePool feedback (selfOverlapW -> 1):
// In 1 discrete ColorMix batch (dt = 1), live-canvas modulation advances by kPersBatch. Across N = 1/dt
// sub-steps feeding back into wetTilePool, N * (1 - exp(-dt * kPersBatch)) ~= kPersBatch, staying
// spacing-invariant and eliminating the 3.0x runaway of (1 - 0.05^dt) when Persistence == 0%.
inline float ComputeColorMixFeedbackSubstepPersistence(float kPersBatch, float dt) noexcept {
    kPersBatch = Clamp01(kPersBatch);
    if (kPersBatch <= 0.0f || dt <= 0.0f) return 0.0f;
    return Clamp01(1.0f - std::exp(-dt * kPersBatch));
}

// Normalizes live self-overlap feedback rate by brush density & Contour Defocus wake fraction so
// higher defocus and lower brush density slow self-overlap mixing monotonically (1:1 with ColorMix).
inline float ComputeColorMixFeedbackRateScale(float fEff, float defocusSoftness) noexcept {
    if (fEff <= 0.0f) return 0.0f;
    const float fRef = (defocusSoftness >= 0.0f)
        ? ComputeColorMixDefocusWakeBase(1.0f, 0.0f)
        : kColorMixRefBatchWakeBase;
    float scale = Clamp01(fEff / ((fRef > 1e-4f) ? fRef : 1.0f));
    if (defocusSoftness >= 0.0f) {
        const double spanD = ComputeColorMixDefocusBatchSpanD(defocusSoftness);
        if (spanD < kColorMixRefBatchSpanD) {
            scale *= static_cast<float>(spanD / kColorMixRefBatchSpanD);
        }
    }
    return Clamp01(scale);
}

// Smoothly blends straight-stroke fixed-target persistence (selfOverlapW == 0) with live-canvas
// self-overlap feedback persistence (selfOverlapW == 1) across CPU, GPU Scheme 1, and GPU Scheme 2.
inline float ComputeColorMixedSubstepPersistence(
    float kPersBatch, float alphaEff, float dt,
    float selfOverlapW, float feedbackDtScale = 1.0f) noexcept
{
    const float kpFixed = ComputeColorMixSubstepPersistence(kPersBatch, alphaEff, dt);
    const float ov = Clamp01(selfOverlapW);
    if (ov <= 1e-4f) return kpFixed;
    const float sc = Clamp01(feedbackDtScale);
    const float kpFb = ComputeColorMixFeedbackSubstepPersistence(kPersBatch, dt * sc);
    return Clamp01(kpFixed + ov * (kpFb - kpFixed));
}

// Exact bristle-carry model diameter-adaptive spacing cadence:
//   diamPx >= 31: minStepD
//   diamPx <  31: linearly interpolates toward maxStepD (default 0.125 D) as diameter shrinks to 1px.
inline double ComputeColorMixStepD(
    double diamPx, double minStepD,
    double maxStepD = double(kDefaultColorMixCadenceD)) noexcept
{
    if (minStepD <= 0.0) minStepD = maxStepD;
    if (minStepD >= maxStepD) return maxStepD;
    if (diamPx >= 31.0) return minStepD;
    const double d = (diamPx < 1.0) ? 1.0 : diamPx;
    const double t = (31.0 - d) / 30.0;
    return minStepD + (maxStepD - minStepD) * t;
}

// Exact ColorMix pigment modulation ink color modulation in normalized sRGB [0, 1]
// (supports Normal=0, Vivid=1, Deep=2, plus Marker maxAlpha @ 0x3281e).
inline void ModulateColorMixColorF(
    float pr, float pg, float pb,
    float cr, float cg, float cb,
    float ac,
    PaintMode mode,
    float& outR, float& outG, float& outB,
    float maxAlpha = 1.0f) noexcept
{
    pr = Clamp01(pr);
    pg = Clamp01(pg);
    pb = Clamp01(pb);
    if (mode != PaintMode::Vivid && mode != PaintMode::Deep) {
        outR = pr; outG = pg; outB = pb;
        return;
    }
    ac = Clamp01(ac);
    if (ac <= 0.0f) {
        outR = pr; outG = pg; outB = pb;
        return;
    }
    maxAlpha = Clamp01(maxAlpha);
    cr = Clamp01(cr);
    cg = Clamp01(cg);
    cb = Clamp01(cb);

    // Dominant channel of foreground paint P (exact tie-break of bristle-carry model: R, then G if >, then B if >).
    int dom = 0;
    float pMax = pr;
    if (pg > pMax) { pMax = pg; dom = 1; }
    if (pb > pMax) { pMax = pb; dom = 2; }

    const float vc = (std::max)(cr, (std::max)(cg, cb));
    float cHatDom = 1.0f;
    if (vc > 0.0f) {
        const float cDom = (dom == 0) ? cr : ((dom == 1) ? cg : cb);
        cHatDom = cDom / vc;
    }
    // Since P_hat[dom] is always 1.0 (both when pMax > 0 and when P == 0 where NormalizeChroma returns (1,1,1)):
    const float d = Clamp01(1.0f - cHatDom);
    const float t = Clamp01(d + (maxAlpha - ac));

    const float denom = (mode == PaintMode::Vivid)
        ? ((vc > (1.0f / 16384.0f)) ? vc : (1.0f / 16384.0f))
        : 1.0f;
    const float invDenom = 0.25f / denom;

    const float mr = 0.75f * cr + (cr * pr) * invDenom;
    const float mg = 0.75f * cg + (cg * pg) * invDenom;
    const float mb = 0.75f * cb + (cb * pb) * invDenom;

    outR = Clamp01(mr + t * (pr - mr));
    outG = Clamp01(mg + t * (pg - mg));
    outB = Clamp01(mb + t * (pb - mb));
}

inline uint8_t FloatToU8(float v) noexcept {
    const float scaled = Clamp01(v) * 255.0f + 0.5f;
    const int iv = static_cast<int>(scaled);
    return static_cast<uint8_t>((iv < 0) ? 0 : ((iv > 255) ? 255 : iv));
}

inline uint16_t FloatToU15(float v) noexcept {
    const float scaled = Clamp01(v) * 32768.0f + 0.5f;
    const int iv = static_cast<int>(scaled);
    return static_cast<uint16_t>((iv < 0) ? 0 : ((iv > 32768) ? 32768 : iv));
}

inline uint16_t FloatToU16(float v) noexcept {
    const float scaled = Clamp01(v) * 65535.0f + 0.5f;
    const int iv = static_cast<int>(scaled);
    return static_cast<uint16_t>((iv < 0) ? 0 : ((iv > 65535) ? 65535 : iv));
}

// Exact bristle-carry model 1-LSB anti-stall nudge for gentle multi-pass glazing.
inline uint32_t MixChannelColorMixU8(uint32_t prev, uint32_t target, uint32_t w15) noexcept {
    if (w15 == 0u || prev == target) return prev;
    if (w15 >= 32768u) return target;
    const int32_t diff = int32_t(target) - int32_t(prev);
    const int32_t prod = diff * int32_t(w15);
    int32_t delta = (prod >= 0) ? ((prod + 16384) >> 15) : -(((-prod) + 16384) >> 15);
    if (delta == 0 && w15 >= 128u) {
        delta = (diff > 0) ? 1 : -1;
    }
    const int32_t res = int32_t(prev) + delta;
    return static_cast<uint32_t>((res < 0) ? 0 : ((res > 255) ? 255 : res));
}

inline void ModulateColorMixColor8(
    uint8_t pr, uint8_t pg, uint8_t pb,
    uint8_t cr, uint8_t cg, uint8_t cb,
    uint8_t ca,
    PaintMode mode,
    uint8_t& outR, uint8_t& outG, uint8_t& outB,
    float maxAlpha = 1.0f) noexcept
{
    if (mode == PaintMode::Normal || ca == 0u) {
        outR = pr; outG = pg; outB = pb;
        return;
    }
    constexpr float kInv255 = 1.0f / 255.0f;
    float fr = 0.0f, fg = 0.0f, fb = 0.0f;
    ModulateColorMixColorF(
        float(pr) * kInv255, float(pg) * kInv255, float(pb) * kInv255,
        float(cr) * kInv255, float(cg) * kInv255, float(cb) * kInv255,
        float(ca) * kInv255,
        mode, fr, fg, fb, maxAlpha);
    outR = FloatToU8(fr);
    outG = FloatToU8(fg);
    outB = FloatToU8(fb);
}

inline void ModulateColorMixColor16(
    uint16_t pr, uint16_t pg, uint16_t pb,
    uint16_t cr, uint16_t cg, uint16_t cb,
    uint16_t ca,
    PaintMode mode,
    uint16_t& outR, uint16_t& outG, uint16_t& outB,
    float maxAlpha = 1.0f) noexcept
{
    if (mode == PaintMode::Normal || ca == 0u) {
        outR = pr; outG = pg; outB = pb;
        return;
    }
    constexpr float kInv65535 = 1.0f / 65535.0f;
    float fr = 0.0f, fg = 0.0f, fb = 0.0f;
    ModulateColorMixColorF(
        float(pr) * kInv65535, float(pg) * kInv65535, float(pb) * kInv65535,
        float(cr) * kInv65535, float(cg) * kInv65535, float(cb) * kInv65535,
        float(ca) * kInv65535,
        mode, fr, fg, fb, maxAlpha);
    outR = FloatToU16(fr);
    outG = FloatToU16(fg);
    outB = FloatToU16(fb);
}

// Exact CSP Dual Brush alpha-mask combination (modes 0..12, matching CSP 5.2.0 0x27b9300).
inline uint32_t CombineDualBrushAlpha(uint32_t a1, uint32_t a2, uint32_t op, uint32_t dualMode) noexcept {
    if (op == 0u) return 0u;
    const uint32_t halfOp = op >> 1;
    switch (dualMode) {
    case 0u: {
        if (a2 == 0u) return a1;
        if (a1 == 0u) return a2;
        const int64_t num = int64_t(op - a2) * int64_t(a1) + int64_t(a2) * int64_t(op) + int64_t(halfOp);
        const int64_t q = num / int64_t(op);
        return q <= 0 ? 0u : (q >= int64_t(op) ? op : static_cast<uint32_t>(q));
    }
    case 1u: {
        const uint32_t q = (a1 * a2 + halfOp) / op;
        return q > op ? op : q;
    }
    case 2u: return (a1 + a2 > op) ? op : (a1 + a2);
    case 3u: return (a1 > a2) ? (a1 - a2) : 0u;
    case 4u: return (a2 < a1) ? a2 : a1;
    case 5u: return (a2 > a1) ? a2 : a1;
    case 6u: {
        const int64_t prod = (int64_t(a1) * int64_t(a2) + int64_t(halfOp)) / int64_t(op);
        const int64_t r = int64_t(a1) - prod + int64_t(a2);
        return r <= 0 ? 0u : (r >= int64_t(op) ? op : static_cast<uint32_t>(r));
    }
    case 7u: {
        int64_t r = 0;
        const int64_t p = int64_t(a1) * int64_t(a2);
        if (2u * a1 < op) {
            r = (int64_t(halfOp) + p * 2) / int64_t(op);
        } else {
            const int64_t q = (int64_t(halfOp) + p) / int64_t(op);
            r = 2 * (int64_t(a2) - q + int64_t(a1)) - int64_t(op);
        }
        return r <= 0 ? 0u : (r >= int64_t(op) ? op : static_cast<uint32_t>(r));
    }
    case 8u: {
        if (a1 + a2 > op) return op;
        if (a2 >= op) return 0u;
        const int64_t denom = int64_t(op) - int64_t(a2);
        const int64_t q = (int64_t(a1) * int64_t(op) + (denom >> 1)) / denom;
        return q > int64_t(op) ? op : static_cast<uint32_t>(q);
    }
    case 9u: {
        if (a1 + a2 < op) return 0u;
        if (a2 == 0u || a1 >= op) return op;
        const int64_t q = (int64_t(op - a1) * int64_t(op) + int64_t(a2 >> 1)) / int64_t(a2);
        const int64_t r = int64_t(op) - q;
        return r <= 0 ? 0u : (r >= int64_t(op) ? op : static_cast<uint32_t>(r));
    }
    case 10u: {
        const int32_t r = int32_t(a1) + int32_t(a2) - int32_t(op);
        return r <= 0 ? 0u : (r >= int32_t(op) ? op : static_cast<uint32_t>(r));
    }
    case 11u: {
        const int32_t r = int32_t(a1) * 2 + int32_t(a2) - int32_t(op);
        return r <= 0 ? 0u : (r >= int32_t(op) ? op : static_cast<uint32_t>(r));
    }
    case 12u: {
        const uint32_t c1 = (a1 > op) ? op : a1;
        const uint32_t c2 = (a2 > op) ? op : a2;
        if (2u * c1 < op) return (halfOp + 2u * (op - c2) * c1) / op;
        return op - (halfOp + 2u * (op - c1) * c2) / op;
    }
    default:
        return a1;
    }
}

// Per-pixel CPU StrokeToLayer compositor for Normal alpha-over with ColorMix Vivid / Deep modulation.
// Supports opaque/semi-transparent base, blank base, Lock Transparent Pixels (alphaWriteEnabled == 0),
// opacity (1..32768), selection mask, per-pixel stroke color, and Dual Brush (modes 0..12).
// Packed pixel layout: B | (G << 8) | (R << 16) | (A << 24).
inline uint32_t ComputeColorMixStrokeToLayerPixel(
    uint16_t strokeAlpha15, uint32_t baseBgra,
    uint8_t srcR, uint8_t srcG, uint8_t srcB,
    PaintMode mode,
    uint32_t opacity, uint32_t alphaWriteEnabled,
    bool hasMask, uint8_t maskByte,
    bool dualActive = false, uint16_t dualAlpha15 = 0u, uint32_t dualMode = 0u) noexcept
{
    if (!dualActive && strokeAlpha15 == 0u) return baseBgra;
    if (dualActive && strokeAlpha15 == 0u && dualAlpha15 == 0u) return baseBgra;

    uint32_t a = (uint32_t(strokeAlpha15) * opacity) >> 15;
    if (dualActive) {
        const uint32_t a2 = (uint32_t(dualAlpha15) * opacity) >> 15;
        a = CombineDualBrushAlpha(a, a2, opacity, dualMode);
    }
    if (hasMask) {
        a = static_cast<uint32_t>((uint64_t(a * uint32_t(maskByte)) * 0x80808081ULL) >> 39);
    }
    if (a == 0u) return baseBgra;

    const uint8_t baseB = static_cast<uint8_t>(baseBgra & 0xFFu);
    const uint8_t baseG = static_cast<uint8_t>((baseBgra >> 8) & 0xFFu);
    const uint8_t baseR = static_cast<uint8_t>((baseBgra >> 16) & 0xFFu);
    const uint8_t baseA = static_cast<uint8_t>((baseBgra >> 24) & 0xFFu);

    auto pack = [](uint32_t r, uint32_t g, uint32_t b, uint32_t al) noexcept -> uint32_t {
        return (b & 0xFFu) | ((g & 0xFFu) << 8) | ((r & 0xFFu) << 16) | ((al & 0xFFu) << 24);
    };

    if (baseA == 0u) {
        if (!alphaWriteEnabled) return baseBgra;
        const uint32_t outA = (a >= 32768u) ? 255u : ((a - 1u) >> 7);
        return pack(srcR, srcG, srcB, outA);
    }

    uint8_t modR = srcR, modG = srcG, modB = srcB;
    if (mode != PaintMode::Normal) {
        ModulateColorMixColor8(srcR, srcG, srcB, baseR, baseG, baseB, baseA, mode, modR, modG, modB);
    }

    if (a >= 32768u) {
        return pack(modR, modG, modB, alphaWriteEnabled ? 255u : uint32_t(baseA));
    }

    uint32_t outA = baseA;
    uint32_t w = a;
    if (alphaWriteEnabled) {
        if (baseA == 255u) {
            outA = 255u;
            w = a;
        } else {
            const uint32_t num = a * 255u;
            outA = (num + uint32_t(baseA) * (32768u - a) + 16384u) >> 15;
            w = (outA > 0u) ? (num / outA) : 32768u;
            if (w > 32768u) w = 32768u;
        }
    }
    const uint32_t invW = 32768u - w;
    const uint32_t outR = (uint32_t(modR) * w + uint32_t(baseR) * invW + 16384u) >> 15;
    const uint32_t outG = (uint32_t(modG) * w + uint32_t(baseG) * invW + 16384u) >> 15;
    const uint32_t outB = (uint32_t(modB) * w + uint32_t(baseB) * invW + 16384u) >> 15;
    return pack(outR, outG, outB, outA);
}

// Per-dab ColorMix pigment carry state (strictly aligns with bristle-carry model).
// Always modulates unmodified foreground fgRGB against the dab's canvas average (preventing
// quadratic C*C hue collapse), then applies Persistence inertia across consecutive dabs.
struct ColorMixBrushCarryState {
    uint16_t carryR16 = 0u;
    uint16_t carryG16 = 0u;
    uint16_t carryB16 = 0u;
    bool     valid    = false;
    uint32_t dabCount = 0u;

    void Reset() noexcept {
        carryR16 = 0u;
        carryG16 = 0u;
        carryB16 = 0u;
        valid    = false;
        dabCount = 0u;
    }

    void AdvanceDab(
        uint16_t fgR16, uint16_t fgG16, uint16_t fgB16,
        uint16_t avgR16, uint16_t avgG16, uint16_t avgB16, uint16_t avgA16,
        PaintMode mode, uint32_t persistQ15) noexcept
    {
        if (mode == PaintMode::Normal) {
            Reset();
            return;
        }
        uint16_t modR = fgR16, modG = fgG16, modB = fgB16;
        if (avgA16 != 0u) {
            ModulateColorMixColor16(fgR16, fgG16, fgB16, avgR16, avgG16, avgB16, avgA16, mode, modR, modG, modB);
        }
        const uint32_t p = (persistQ15 > 27852u) ? 27852u : persistQ15; // cap <= 0.85
        if (!valid) {
            carryR16 = modR;
            carryG16 = modG;
            carryB16 = modB;
            valid    = true;
        } else {
            const uint32_t invP = 32768u - p;
            carryR16 = static_cast<uint16_t>((uint32_t(carryR16) * p + uint32_t(modR) * invP + 16384u) >> 15);
            carryG16 = static_cast<uint16_t>((uint32_t(carryG16) * p + uint32_t(modG) * invP + 16384u) >> 15);
            carryB16 = static_cast<uint16_t>((uint32_t(carryB16) * p + uint32_t(modB) * invP + 16384u) >> 15);
        }
        ++dabCount;
    }

    void BlendWithLocal16(
        uint16_t localR, uint16_t localG, uint16_t localB,
        uint32_t carryWeightQ15,
        uint16_t& outR, uint16_t& outG, uint16_t& outB) const noexcept
    {
        if (!valid || carryWeightQ15 == 0u) {
            outR = localR; outG = localG; outB = localB;
            return;
        }
        const uint32_t w = (carryWeightQ15 > 32768u) ? 32768u : carryWeightQ15;
        const uint32_t invW = 32768u - w;
        outR = static_cast<uint16_t>((uint32_t(localR) * invW + uint32_t(carryR16) * w + 16384u) >> 15);
        outG = static_cast<uint16_t>((uint32_t(localG) * invW + uint32_t(carryG16) * w + 16384u) >> 15);
        outB = static_cast<uint16_t>((uint32_t(localB) * invW + uint32_t(carryB16) * w + 16384u) >> 15);
    }
};

// Jitter-immune chord-length cadence tracker (in units of brush diameter D) so dense CSP
// brushes (50..400 dabs/D, including multi-tip / random-rotation material brushes) sample and
// step the ColorMix bristle-carry bristle engine at ColorMix's exact spacing cadence without jitter inflation.
struct ColorMixCadenceTracker {
    double   arcAccumD  = 0.0;
    double   lastCx     = 0.0;
    double   lastCy     = 0.0;
    bool     hasPos     = false;
    uint32_t lastEpoch  = 0u;
    uint32_t lastMode   = 0u;

    void Reset() noexcept {
        arcAccumD = 0.0;
        lastCx    = 0.0;
        lastCy    = 0.0;
        hasPos    = false;
    }

    // Normalized [0, 1] progress through the current cadence interval (for smooth sub-cadence color ramp).
    float ProgressFraction(
        double cx, double cy, double diamPx,
        double cadenceD = double(kDefaultColorMixCadenceD)) const noexcept
    {
        if (!hasPos || cadenceD <= 1e-6) return 1.0f;
        const double d = (diamPx >= 4.0) ? diamPx : 4.0;
        const double threshPx = cadenceD * d;
        if (threshPx <= 1e-6) return 1.0f;
        const double distPx = std::hypot(cx - lastCx, cy - lastCy);
        return Clamp01(static_cast<float>(distPx / threshPx));
    }

    // Unclamped chord distance (in brush diameters D) from the last cadence anchor.
    // Returns 0.0 before Dab 0 is anchored so Dab 0 always evaluates at exact distD == 0.
    double UnclampedDistanceD(double cx, double cy, double diamPx) const noexcept {
        if (!hasPos) return 0.0;
        const double d = (diamPx >= 4.0) ? diamPx : 4.0;
        return std::hypot(cx - lastCx, cy - lastCy) / d;
    }

    // Side-effect-free peek matching CheckDab() bit-for-bit (used before GPU dispatch to skip
    // synchronous 36-byte sampler Map(READ) stalls on non-cadence WetM2 dabs!).
    bool PeekDab(
        uint32_t paintMode, uint32_t resetEpoch,
        double cx, double cy, double diamPx,
        double cadenceD = double(kDefaultColorMixCadenceD)) const noexcept
    {
        if (paintMode == 0u) return false;
        if (resetEpoch != lastEpoch || paintMode != lastMode || !hasPos) {
            return true;
        }
        const double d = (diamPx >= 4.0) ? diamPx : 4.0;
        const double threshPx = cadenceD * d;
        const double distPx = std::hypot(cx - lastCx, cy - lastCy);
        return (threshPx > 0.0) && (distPx >= threshPx);
    }

    // Evaluates one dab at center (cx, cy) and diameter diamPx.
    // Uses net chord displacement from the last cadence anchor with exact remainder carry,
    // staying spacing-invariant across 0.5%..12.5% AND 100% immune to per-dab tip/rotation jitter.
    bool CheckDab(
        uint32_t paintMode, uint32_t resetEpoch,
        double cx, double cy, double diamPx,
        bool& outReset, float& outSteps,
        double cadenceD = double(kDefaultColorMixCadenceD),
        bool forceStep = false) noexcept
    {
        outReset = false;
        outSteps = 1.0f;
        if (paintMode == 0u) return false;
        if (resetEpoch != lastEpoch || paintMode != lastMode) {
            Reset();
            lastEpoch = resetEpoch;
            lastMode  = paintMode;
        }
        const double d = (diamPx >= 4.0) ? diamPx : 4.0;
        if (!hasPos) {
            lastCx    = cx;
            lastCy    = cy;
            arcAccumD = 0.0;
            hasPos    = true;
            outReset  = true;
            outSteps  = 1.0f;
            return true;
        }
        const double dx = cx - lastCx;
        const double dy = cy - lastCy;
        const double distPx = std::hypot(dx, dy);
        const double threshPx = cadenceD * d;
        if (threshPx > 0.0 && distPx >= threshPx) {
            const double rawSteps = std::floor(distPx / threshPx);
            const double steps = (rawSteps < 1.0) ? 1.0 : ((rawSteps > 21.0) ? 21.0 : rawSteps);
            const double advFrac = (rawSteps * threshPx) / distPx;
            lastCx += dx * advFrac;
            lastCy += dy * advFrac;
            arcAccumD = (distPx - rawSteps * threshPx) / d;
            if (arcAccumD < 0.0) arcAccumD = 0.0;
            outSteps = static_cast<float>(steps);
            return true;
        }
        if (forceStep) {
            lastCx    = cx;
            lastCy    = cy;
            arcAccumD = 0.0;
            outSteps  = 1.0f;
            return true;
        }
        arcAccumD = (threshPx > 0.0) ? (distPx / d) : 0.0;
        return false;
    }
};

// Geometric same-stroke self-overlap detector (zero heap allocation, 512-node ring buffer).
// Uses polyline node chord decimation (nodes committed only on true travel >= max(2px, 0.15 D))
// so multi-tip / random-rotation / high-density material brushes NEVER inflate totalArc or
// falsely trigger self-overlap along straight lines, while transitioning C1-continuously
// (zero hard seam!) on genuine crossings, U-turns, and back-and-forth scrubbing.
struct ColorMixSelfOverlapTracker {
    static constexpr uint32_t kMaxNodes = 512u;
    struct Node {
        float x      = 0.0f;
        float y      = 0.0f;
        float r      = 2.0f;
        float arc    = 0.0f;
        float dirX   = 0.0f;
        float dirY   = 0.0f;
        bool  hasDir = false;
    };

    Node     nodes[kMaxNodes]{};
    uint32_t count         = 0u;
    uint32_t head          = 0u;
    double   totalArc      = 0.0;
    double   lastX         = 0.0; // Anchor X of most recently committed node
    double   lastY         = 0.0; // Anchor Y of most recently committed node
    double   lastDirX      = 0.0;
    double   lastDirY      = 0.0;
    bool     hasLastDir    = false;
    double   lastNodeArc   = -1e9;
    bool     hasPos        = false;
    bool     inOverlap     = false;
    float    overlapWeight = 0.0f;

    void Reset() noexcept {
        count         = 0u;
        head          = 0u;
        totalArc      = 0.0;
        lastX         = 0.0;
        lastY         = 0.0;
        lastDirX      = 0.0;
        lastDirY      = 0.0;
        hasLastDir    = false;
        lastNodeArc   = -1e9;
        hasPos        = false;
        inOverlap     = false;
        overlapWeight = 0.0f;
    }

    static double SmoothStep01(double u) noexcept {
        if (u <= 0.0) return 0.0;
        if (u >= 1.0) return 1.0;
        return u * u * (3.0 - 2.0 * u);
    }

    bool ResolveCurDir(double cx, double cy, double d, double& outDirX, double& outDirY) const noexcept {
        const double ddx = cx - lastX;
        const double ddy = cy - lastY;
        const double chord = std::hypot(ddx, ddy);
        const double minDirStep = (0.12 * d > 2.0) ? (0.12 * d) : 2.0;
        if (chord >= minDirStep) {
            outDirX = ddx / chord;
            outDirY = ddy / chord;
            return true;
        }
        if (hasLastDir) {
            outDirX = lastDirX;
            outDirY = lastDirY;
            return true;
        }
        return false;
    }

    float ComputeWeightAt(
        double cx, double cy, double r, double curArc,
        bool hasCurDir, double curDirX, double curDirY) const noexcept
    {
        double best = 0.0;
        for (uint32_t i = 0u; i < count; ++i) {
            const Node& n = nodes[i];
            const double sumR = r + double(n.r);
            const double arcGap = curArc - double(n.arc);
            // 1. Standard crossing / large loop path: arcGap > 1.42 * sumR guarantees 0.0 on
            //    straight lines and sharp 90-deg L-turns (where dist >= arcGap / sqrt(2) > sumR).
            const bool loopEligible = (arcGap > 1.42 * sumR);
            // 2. Short back-and-forth scrubbing / 180-deg hairpin reversal path (like ColorMix live-layer
            //    blending): engages smoothly at arcGap > 0.35 * sumR ONLY when current travel reverses
            //    against the earlier node's tangent (dot < -0.25, i.e., > 104.5 deg -> strictly 0.0 on
            //    straight lines, jitter, and 90-deg L-turns!).
            const bool revEligible  = hasCurDir && n.hasDir && (arcGap > 0.35 * sumR);
            if (!loopEligible && !revEligible) continue;
            const double dx = cx - double(n.x);
            const double dy = cy - double(n.y);
            const double distSq = dx * dx + dy * dy;
            if (distSq >= sumR * sumR) continue;
            const double dist = std::sqrt(distSq);
            const double spatialW = SmoothStep01((sumR - dist) / (0.75 * sumR));
            double w = 0.0;
            if (loopEligible) {
                const double arcW = SmoothStep01((arcGap - 1.42 * sumR) / (0.50 * sumR));
                w = spatialW * arcW;
            }
            if (revEligible) {
                const double dot = curDirX * double(n.dirX) + curDirY * double(n.dirY);
                if (dot < -0.25) {
                    const double revDirW = SmoothStep01((-dot - 0.25) / 0.50);
                    const double revArcW = SmoothStep01((arcGap - 0.35 * sumR) / (0.35 * sumR));
                    const double wRev = spatialW * revDirW * revArcW;
                    if (wRev > w) w = wRev;
                }
            }
            if (w > best) {
                best = w;
                if (best >= 0.9999) return 1.0f;
            }
        }
        return static_cast<float>(best);
    }

    // Side-effect-free peek for GPU FillCommonWetM2Desc before commit (bit-identical to UpdateOverlapWeight).
    float PeekOverlapWeight(double cx, double cy, double diamPx) const noexcept {
        if (!hasPos) return 0.0f;
        const double d = (diamPx >= 4.0) ? diamPx : 4.0;
        const double r = 0.5 * d;
        const double chord = std::hypot(cx - lastX, cy - lastY);
        const double clampedChord = (chord > 8.0 * d) ? (8.0 * d) : chord;
        double curDirX = 0.0, curDirY = 0.0;
        const bool hasCurDir = ResolveCurDir(cx, cy, d, curDirX, curDirY);
        return ComputeWeightAt(cx, cy, r, totalArc + clampedChord, hasCurDir, curDirX, curDirY);
    }

    bool PeekOverlap(double cx, double cy, double diamPx) const noexcept {
        return PeekOverlapWeight(cx, cy, diamPx) > 0.01f;
    }

    float UpdateOverlapWeight(double cx, double cy, double diamPx) noexcept {
        const double d = (diamPx >= 4.0) ? diamPx : 4.0;
        const double r = 0.5 * d;
        if (!hasPos) {
            lastX         = cx;
            lastY         = cy;
            lastDirX      = 0.0;
            lastDirY      = 0.0;
            hasLastDir    = false;
            totalArc      = 0.0;
            lastNodeArc   = 0.0;
            hasPos        = true;
            overlapWeight = 0.0f;
            inOverlap     = false;
            nodes[0]      = {static_cast<float>(cx), static_cast<float>(cy), static_cast<float>(r), 0.0f, 0.0f, 0.0f, false};
            count         = 1u;
            head          = 1u;
            return 0.0f;
        }
        const double ddx = cx - lastX;
        const double ddy = cy - lastY;
        const double chord = std::hypot(ddx, ddy);
        const double clampedChord = (chord > 8.0 * d) ? (8.0 * d) : chord;
        const double curArc = totalArc + clampedChord;
        double curDirX = 0.0, curDirY = 0.0;
        const bool hasCurDir = ResolveCurDir(cx, cy, d, curDirX, curDirY);
        overlapWeight = ComputeWeightAt(cx, cy, r, curArc, hasCurDir, curDirX, curDirY);
        inOverlap     = (overlapWeight > 0.01f);
        const double minNodeStep = (0.15 * d > 2.0) ? (0.15 * d) : 2.0;
        if (chord >= minNodeStep) {
            const double dirX = ddx / chord;
            const double dirY = ddy / chord;
            if (count == 1u && !nodes[0].hasDir) {
                nodes[0].dirX = static_cast<float>(dirX);
                nodes[0].dirY = static_cast<float>(dirY);
                nodes[0].hasDir = true;
            }
            totalArc   = curArc;
            lastX      = cx;
            lastY      = cy;
            lastDirX   = dirX;
            lastDirY   = dirY;
            hasLastDir = true;
            nodes[head] = {
                static_cast<float>(cx), static_cast<float>(cy), static_cast<float>(r),
                static_cast<float>(totalArc), static_cast<float>(dirX), static_cast<float>(dirY), true
            };
            head = (head + 1u) % kMaxNodes;
            if (count < kMaxNodes) ++count;
            lastNodeArc = totalArc;
        }
        return overlapWeight;
    }

    bool UpdateAndCheckOverlap(double cx, double cy, double diamPx) noexcept {
        return UpdateOverlapWeight(cx, cy, diamPx) > 0.01f;
    }

    uint32_t StrokeSampleWeightQ15() const noexcept {
        return FloatToU15(overlapWeight);
    }

    // Current cumulative stroke travel distance in brush diameters D (0.0 on Dab 0).
    double TotalArcD(double cx, double cy, double diamPx) const noexcept {
        if (!hasPos) return 0.0;
        const double d = (diamPx >= 4.0) ? diamPx : 4.0;
        const double chord = std::hypot(cx - lastX, cy - lastY);
        const double clampedChord = (chord > 8.0 * d) ? (8.0 * d) : chord;
        return (totalArc + clampedChord) / d;
    }
};

// C1 smoothstep start-of-stroke wake ramp over the first 0.50 D of travel so Dab 0 -> Dab 1..K
// builds self-wake gradually from 0 up to steady-state f0 instead of jumping abruptly on Dab 1.
inline float ComputeColorMixStrokeStartWakeRamp(double travelD) noexcept {
    if (travelD <= 0.0) return 0.0f;
    if (travelD >= 0.50) return 1.0f;
    const double t = travelD * 2.0;
    return static_cast<float>(t * t * (3.0 - 2.0 * t));
}

// Adaptive per-dab CSP paintAmt (ctx+0x27c) integrator & random-jitter filter.
// - Fixed slider or smooth pen pressure (low dab-to-dab delta): passes exact interval mean (0 lag, 1:1).
// - Random effector (BrushMixColorEffector 0x80 on textured/pencil brushes with 0% Color Stretch):
//   smoothly converges to multi-dab EMA to eliminate sample-and-hold brush-tip banding!
struct ColorMixPaintAmtFilter {
    double   intervalSum = 0.0;
    uint32_t intervalCnt = 0u;
    float    lastRaw     = 0.5f;
    float    jitterEma   = 0.0f;
    float    slowEma     = 0.5f;
    bool     hasObs      = false;

    void Reset() noexcept {
        intervalSum = 0.0;
        intervalCnt = 0u;
        lastRaw     = 0.5f;
        jitterEma   = 0.0f;
        slowEma     = 0.5f;
        hasObs      = false;
    }

    void Observe(uint32_t cspPaintAmt15) noexcept {
        if (cspPaintAmt15 > 32768u) return;
        const float pa = Clamp01(float(cspPaintAmt15) * (1.0f / 32768.0f));
        intervalSum += double(pa);
        ++intervalCnt;
        if (!hasObs) {
            lastRaw   = pa;
            slowEma   = pa;
            jitterEma = 0.0f;
            hasObs    = true;
        } else {
            const float diff = std::fabs(pa - lastRaw);
            jitterEma = 0.85f * jitterEma + 0.15f * diff;
            slowEma   = 0.92f * slowEma   + 0.08f * pa;
            lastRaw   = pa;
        }
    }

    float Consume(uint32_t fallbackPaintAmt15) noexcept {
        if (intervalCnt == 0u && fallbackPaintAmt15 <= 32768u) {
            Observe(fallbackPaintAmt15);
        }
        if (!hasObs) return 0.5f;
        const float mean = (intervalCnt > 0u)
            ? Clamp01(static_cast<float>(intervalSum / double(intervalCnt)))
            : lastRaw;
        intervalSum = 0.0;
        intervalCnt = 0u;
        const float jitterW = Clamp01((jitterEma - 0.03f) * 10.0f);
        return Clamp01(mean + jitterW * (slowEma - mean));
    }
};

// Zero-extra-sync sub-cadence color smoother for dense & normal-spacing CSP brushes.
// - Dab 0 & genuinely sparse brushes (0 sub-cadence dabs across consecutive intervals): snaps immediately (0 lag).
// - Any brush with >= 1 sub-cadence dab/interval (including 5%..12.5% round brushes, with 1-interval
//   hysteresis so alternating 1/0 intervals never flicker off): linearly interpolates across the interval!
struct ColorMixSubCadenceColorSmoother {
    uint16_t prevR16 = 0u, prevG16 = 0u, prevB16 = 0u, prevA15 = 32768u;
    uint16_t curR16  = 0u, curG16  = 0u, curB16  = 0u, curA15  = 32768u;
    uint16_t dispR16 = 0u, dispG16 = 0u, dispB16 = 0u, dispA15 = 32768u;
    uint32_t dabsInInterval     = 0u;
    uint32_t prevDabsInInterval = 0u;
    bool     useRamp            = false;
    bool     valid              = false;

    void Reset() noexcept {
        prevR16 = prevG16 = prevB16 = 0u; prevA15 = 32768u;
        curR16  = curG16  = curB16  = 0u; curA15  = 32768u;
        dispR16 = dispG16 = dispB16 = 0u; dispA15 = 32768u;
        dabsInInterval     = 0u;
        prevDabsInInterval = 0u;
        useRamp            = false;
        valid              = false;
    }

    void OnCadenceCommit(uint16_t r16, uint16_t g16, uint16_t b16, uint16_t a15, bool isReset) noexcept {
        if (!valid || isReset) {
            prevR16 = curR16 = dispR16 = r16;
            prevG16 = curG16 = dispG16 = g16;
            prevB16 = curB16 = dispB16 = b16;
            prevA15 = curA15 = dispA15 = a15;
            dabsInInterval     = 0u;
            prevDabsInInterval = 0u;
            useRamp            = false;
            valid              = true;
            return;
        }
        useRamp = (dabsInInterval >= 1u) || (prevDabsInInterval >= 1u);
        if (useRamp) {
            prevR16 = dispR16;
            prevG16 = dispG16;
            prevB16 = dispB16;
            prevA15 = dispA15;
        } else {
            prevR16 = dispR16 = r16;
            prevG16 = dispG16 = g16;
            prevB16 = dispB16 = b16;
            prevA15 = dispA15 = a15;
        }
        curR16 = r16;
        curG16 = g16;
        curB16 = b16;
        curA15 = a15;
        prevDabsInInterval = dabsInInterval;
        dabsInInterval     = 0u;
    }

    void EvalForDab(float progress01, bool isCadenceDab, bool countSubDab,
                    uint16_t& outR16, uint16_t& outG16, uint16_t& outB16, uint16_t& outA15) noexcept {
        if (!valid) {
            outR16 = outG16 = outB16 = 0u; outA15 = 32768u;
            return;
        }
        if (!isCadenceDab && countSubDab) {
            ++dabsInInterval;
        }
        if (!useRamp) {
            dispR16 = curR16; dispG16 = curG16; dispB16 = curB16; dispA15 = curA15;
        } else {
            const uint32_t u15 = isCadenceDab ? 32768u : FloatToU15(progress01);
            const uint32_t inv = 32768u - u15;
            dispR16 = static_cast<uint16_t>((uint32_t(prevR16) * inv + uint32_t(curR16) * u15 + 16384u) >> 15);
            dispG16 = static_cast<uint16_t>((uint32_t(prevG16) * inv + uint32_t(curG16) * u15 + 16384u) >> 15);
            dispB16 = static_cast<uint16_t>((uint32_t(prevB16) * inv + uint32_t(curB16) * u15 + 16384u) >> 15);
            dispA15 = static_cast<uint16_t>((uint32_t(prevA15) * inv + uint32_t(curA15) * u15 + 16384u) >> 15);
        }
        outR16 = dispR16;
        outG16 = dispG16;
        outB16 = dispB16;
        outA15 = dispA15;
    }

    // Zero-lag C0-continuous predictive cadence commit:
    //   - On reset / Dab 0: anchors interval start at exact authoritative `curAnchor*` (0-LSB Dab 0).
    //   - On subsequent cadence ticks: anchors interval start at the preceding dab's actual displayed
    //     color (`disp*`) and ramps smoothly toward the new 1-step-ahead prediction `nextPred*`,
    //     eliminating cadence-boundary color snaps when crossing sharp canvas color edges!
    void OnPredictiveCommit(
        uint16_t curAnchorR16, uint16_t curAnchorG16, uint16_t curAnchorB16, uint16_t curAnchorA15,
        uint16_t nextPredR16,  uint16_t nextPredG16,  uint16_t nextPredB16,  uint16_t nextPredA15,
        bool isReset) noexcept
    {
        if (!valid || isReset) {
            prevR16 = curAnchorR16;
            prevG16 = curAnchorG16;
            prevB16 = curAnchorB16;
            prevA15 = curAnchorA15;
            dispR16 = curAnchorR16;
            dispG16 = curAnchorG16;
            dispB16 = curAnchorB16;
            dispA15 = curAnchorA15;
        } else {
            prevR16 = dispR16;
            prevG16 = dispG16;
            prevB16 = dispB16;
            prevA15 = dispA15;
        }
        curR16  = nextPredR16;
        curG16  = nextPredG16;
        curB16  = nextPredB16;
        curA15  = nextPredA15;
        dabsInInterval     = 0u;
        prevDabsInInterval = 0u;
        useRamp            = true;
        valid              = true;
    }
};

// Diameter-aware effective cadence spacing (in brush diameters D):
// Caps large-brush sampling blind span to ~10 px (with 0.04 D floor) so 150..400 px material
// brushes track color boundaries responsively without 20..50 px stair-stepping.
inline double ComputeColorMixEffectiveCadenceD(
    const ColorMixBrushStateExtV3& ext, double diamPx) noexcept
{
    const double baseCadenceD = GetColorMixCadenceD(ext);
    double cadenceD = baseCadenceD;
    if ((ext.extFlags & kExtFlagDiamCadence) != 0u && ext.minCadenceDQ15 > 0u) {
        cadenceD = ComputeColorMixStepD(
            diamPx, double(ext.minCadenceDQ15) * (1.0 / 32768.0), baseCadenceD);
    }
    const double d = (diamPx >= 4.0) ? diamPx : 4.0;
    const double maxBlindD = (10.0 / d > 0.04) ? (10.0 / d) : 0.04;
    return (cadenceD > maxBlindD) ? maxBlindD : cadenceD;
}

// Hybrid Per-Pixel Vivid/Deep local canvas anchoring weight (Q15: 0..32768):
//   - High on straight strokes (selfOverlapW == 0) when 色彩延伸 (Persistence) is low so textured
//     material tips lock pixel-accurately onto underlay boundaries with zero flat-stamp blocks.
//   - Tapers strongly as 色彩延伸 rises ((1-p)^1.25) so long Color Stretch genuinely carries pigment.
//   - Tapers smoothly to 0 as selfOverlapW -> 1 ((1-ovW)^2) so VramAccWetM2 NEVER re-modulates
//     wetTilePool per dab during overlapping/scrubbing strokes (eliminates 3-5x GPU runaway snowball!).
inline uint32_t ComputeColorMixHybridLocalWeightQ15(
    float blending01, float persistence01, bool hasSoftDefocusGlaze = false,
    float selfOverlapW = 0.0f) noexcept
{
    const float b = Clamp01(blending01);
    const float p = Clamp01(persistence01);
    const float invOv = 1.0f - Clamp01(selfOverlapW);
    if (invOv <= 1e-4f) return 0u;
    const float persFactor = std::pow(1.0f - p, 1.25f);
    const float base = hasSoftDefocusGlaze
        ? (0.65f - 0.30f * b)
        : (0.82f - 0.38f * b);
    const float w = base * persFactor * (invOv * invOv);
    return FloatToU15(Clamp01(w));
}

// Along-stroke spatial dab gradient tracker (trailing edge = distance-lagged trail color,
// leading edge = live bristle color) so consecutive overlapping textured dabs agree on a smooth
// world-space color field instead of stamping monochrome ridges along hard tip silhouettes.
inline constexpr double kColorMixSpatialTrailTauD = 0.35;

struct ColorMixSpatialTrailTracker {
    double   lastCx  = 0.0;
    double   lastCy  = 0.0;
    double   dirX    = 0.0;
    double   dirY    = 0.0;
    float    tailR   = 0.0f;
    float    tailG   = 0.0f;
    float    tailB   = 0.0f;
    uint16_t tailR16 = 0u;
    uint16_t tailG16 = 0u;
    uint16_t tailB16 = 0u;
    bool     hasPos  = false;
    bool     hasDir  = false;

    void Reset() noexcept {
        lastCx = lastCy = 0.0;
        dirX   = dirY   = 0.0;
        tailR  = tailG  = tailB = 0.0f;
        tailR16 = tailG16 = tailB16 = 0u;
        hasPos = false;
        hasDir = false;
    }

    void Update(double cx, double cy, double diamPx,
                uint16_t curR16, uint16_t curG16, uint16_t curB16) noexcept
    {
        if (!hasPos) {
            lastCx  = cx;
            lastCy  = cy;
            dirX    = 0.0;
            dirY    = 0.0;
            tailR   = float(curR16);
            tailG   = float(curG16);
            tailB   = float(curB16);
            tailR16 = curR16;
            tailG16 = curG16;
            tailB16 = curB16;
            hasPos  = true;
            hasDir  = false;
            return;
        }
        const double dx = cx - lastCx;
        const double dy = cy - lastCy;
        const double distPx = std::hypot(dx, dy);
        const double d = (diamPx >= 4.0) ? diamPx : 4.0;
        const double stepD = distPx / d;
        lastCx = cx;
        lastCy = cy;

        if (stepD >= 0.75) {
            // Wide jump / discontinuous leap: snap trail cleanly so no stale tail drags across jump.
            tailR   = float(curR16);
            tailG   = float(curG16);
            tailB   = float(curB16);
            tailR16 = curR16;
            tailG16 = curG16;
            tailB16 = curB16;
            hasDir  = false;
            return;
        }
        if (distPx >= 0.25) {
            const double ux = dx / distPx;
            const double uy = dy / distPx;
            bool reversed = false;
            if (!hasDir) {
                dirX   = ux;
                dirY   = uy;
                hasDir = true;
            } else {
                const double dot = dirX * ux + dirY * uy;
                if (dot < -0.5) {
                    dirX     = ux;
                    dirY     = uy;
                    reversed = true;
                } else {
                    const double wDir = (stepD / 0.12 < 0.15) ? 0.15 : ((stepD / 0.12 > 0.85) ? 0.85 : (stepD / 0.12));
                    const double nx = dirX + wDir * (ux - dirX);
                    const double ny = dirY + wDir * (uy - dirY);
                    const double nLen = std::hypot(nx, ny);
                    if (nLen > 1e-6) {
                        dirX = nx / nLen;
                        dirY = ny / nLen;
                    } else {
                        dirX = ux;
                        dirY = uy;
                    }
                }
            }
            const float decay = reversed
                ? 0.65f
                : Clamp01(static_cast<float>(1.0 - std::exp(-stepD / kColorMixSpatialTrailTauD)));
            tailR += decay * (float(curR16) - tailR);
            tailG += decay * (float(curG16) - tailG);
            tailB += decay * (float(curB16) - tailB);
            auto toU16 = [](float v) noexcept -> uint16_t {
                if (v <= 0.0f) return 0u;
                if (v >= 65535.0f) return 65535u;
                return static_cast<uint16_t>(v + 0.5f);
            };
            tailR16 = toU16(tailR);
            tailG16 = toU16(tailG);
            tailB16 = toU16(tailB);
        }
    }

    bool HasGradient(uint16_t curR16, uint16_t curG16, uint16_t curB16) const noexcept {
        return hasDir && (tailR16 != curR16 || tailG16 != curG16 || tailB16 != curB16);
    }

    float GradDirX(double diamPx) const noexcept {
        const double d = (diamPx >= 4.0) ? diamPx : 4.0;
        return static_cast<float>(dirX / d);
    }

    float GradDirY(double diamPx) const noexcept {
        const double d = (diamPx >= 4.0) ? diamPx : 4.0;
        return static_cast<float>(dirY / d);
    }
};

// Exact scalar mirror of GPU WetM2 along-stroke smoothstep spatial gradient.
inline void EvalColorMixSpatialGradient16(
    float px, float py,
    float originX, float originY, float gradDirX, float gradDirY,
    uint16_t tailR16, uint16_t tailG16, uint16_t tailB16,
    uint16_t curR16,  uint16_t curG16,  uint16_t curB16,
    uint16_t& outR16, uint16_t& outG16, uint16_t& outB16) noexcept
{
    const float proj = 0.5f + (px - originX) * gradDirX + (py - originY) * gradDirY;
    const float s = Clamp01(proj);
    const float sw = s * s * (3.0f - 2.0f * s);
    const uint32_t sw15 = FloatToU15(sw);
    const uint32_t invSw = 32768u - sw15;
    outR16 = static_cast<uint16_t>((uint32_t(tailR16) * invSw + uint32_t(curR16) * sw15 + 16384u) >> 15);
    outG16 = static_cast<uint16_t>((uint32_t(tailG16) * invSw + uint32_t(curG16) * sw15 + 16384u) >> 15);
    outB16 = static_cast<uint16_t>((uint32_t(tailB16) * invSw + uint32_t(curB16) * sw15 + 16384u) >> 15);
}

// Exact scalar mirror of GPU StrokeComposite Interleaved Gradient Noise (IGN) 16->8 bit dithering.
// Guarantees 0 noise on all 256 exact 8-bit flat colors (k * 257) while eliminating 1-LSB Mach bands
// on smooth dark/semi-transparent Vivid & Deep gradients.
inline float ComputeColorMixIgn01(uint32_t x, uint32_t y) noexcept {
    const float inner = 0.06711056f * float(x) + 0.00583715f * float(y);
    const float f1 = inner - std::floor(inner);
    const float outer = 52.9829189f * f1;
    return outer - std::floor(outer);
}

inline uint8_t QuantizeColorMixU16ToU8Dithered(uint16_t c16, uint32_t x, uint32_t y) noexcept {
    const float ign = ComputeColorMixIgn01(x, y);
    uint32_t d257 = static_cast<uint32_t>(ign * 257.0f);
    if (d257 > 256u) d257 = 256u;
    const uint32_t q = (uint32_t(c16) + d257) / 257u;
    return static_cast<uint8_t>((q > 255u) ? 255u : q);
}

// =============================================================================
// Scheme 2: GPU 64x64 2D Bristle Pigment Reservoir Advection Math Helpers
//   - Pure Lagrangian canvas-aligned bristle grid (zero tip-rotation confetti,
//     zero stamp-silhouette banding across sharp vertical/diagonal color edges)
//   - Spacing-invariant lateral 3x3 Gaussian diffusion + bristle-carry premultiplied
//     per-bristle Vivid/Deep carry with zero GPU->CPU readback stalls!
// =============================================================================
inline constexpr uint32_t kColorMixReservoirSize = 64u;

inline float ComputeColorMixReservoirHalfSpanPx(double diamPx) noexcept {
    const double d = (diamPx >= 4.0) ? diamPx : 4.0;
    // 0.72 * D > (sqrt(2)/2) * D = 0.7071 * D so any 0..360 deg rotated square tip fits inside [0,1]^2.
    const double halfSpan = 0.72 * d;
    return static_cast<float>((halfSpan >= 2.0) ? halfSpan : 2.0);
}

// Spacing-invariant lateral diffusion rate (per brush diameter D traveled):
//   - userDiff01 = 0.0 -> 1.5 (razor-crisp PS Mixer Brush multi-color bristle streaks)
//   - userDiff01 = 0.35 (default) -> ~6.4 (creamy oil/gouache blend with lush multi-color streaks)
//   - Contour Defocus ON (mixSoftness in [0, 1]) smoothly adds watercolor wash diffusion up to ~24.0.
inline float ComputeColorMixReservoirDiffusionRate(float mixSoftness, float userDiff01) noexcept {
    const float u = Clamp01(userDiff01);
    float rate = 1.5f + u * 14.0f;
    if (mixSoftness >= 0.0f) {
        const float s = Clamp01(mixSoftness);
        rate += s * s * 10.5f;
    }
    return rate;
}

// Converts physical displacement stepD = distPx / D into spacing-invariant per-dab 3x3 blur blend weight:
//   variance per step = 0.5 * diffW -> cumulative variance over distance L = 0.5 * L * diffRate (independent of spacing!).
inline float ComputeColorMixReservoirDiffusionWeight(double stepD, float diffRate) noexcept {
    if (stepD <= 1e-6 || diffRate <= 1e-6f) return 0.0f;
    const double d = (stepD > 2.0) ? 2.0 : stepD;
    const float w = 1.0f - static_cast<float>(std::exp(-d * double(diffRate)));
    return (w < 0.0f) ? 0.0f : ((w > 0.75f) ? 0.75f : w);
}

// Exact scalar mirror of GPU VramUpdateColorMixReservoir per-bristle bristle-carry premultiplied update.
struct ColorMixReservoirTexelF {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 0.0f;
};

inline ColorMixReservoirTexelF StepColorMixReservoirTexelScalar(
    float fgR, float fgG, float fgB,
    float aAvg, float cPreR, float cPreG, float cPreB,
    const ColorMixReservoirTexelF& prevDiffused,
    bool isFirstDab,
    PaintMode mode,
    float kLoadBase, float kDilute, float blending, float maxAlpha,
    float kpRgb, float kpA,
    bool softOpaqueCap = false,
    bool preserveOpacity = false,
    bool transparentFg = false) noexcept
{
    fgR = Clamp01(fgR); fgG = Clamp01(fgG); fgB = Clamp01(fgB);
    aAvg = Clamp01(aAvg);
    cPreR = Clamp01(cPreR); cPreG = Clamp01(cPreG); cPreB = Clamp01(cPreB);
    kLoadBase = Clamp01(kLoadBase);
    kDilute = Clamp01(kDilute);
    blending = Clamp01(blending);
    kpRgb = Clamp01(kpRgb);
    kpA = Clamp01(kpA);

    float cStrR = fgR, cStrG = fgG, cStrB = fgB;
    const bool hasCanvas = (aAvg >= (1.0f / 128.0f));
    if (hasCanvas) {
        cStrR = Clamp01(cPreR / aAvg);
        cStrG = Clamp01(cPreG / aAvg);
        cStrB = Clamp01(cPreB / aAvg);
    } else if (!isFirstDab && prevDiffused.a > 1e-4f) {
        cStrR = Clamp01(prevDiffused.r / prevDiffused.a);
        cStrG = Clamp01(prevDiffused.g / prevDiffused.a);
        cStrB = Clamp01(prevDiffused.b / prevDiffused.a);
    }

    if (preserveOpacity && hasCanvas) {
        aAvg = 1.0f;
        cPreR = cStrR; cPreG = cStrG; cPreB = cStrB;
    }

    float modR = fgR, modG = fgG, modB = fgB;
    if (!transparentFg && hasCanvas && (mode == PaintMode::Vivid || mode == PaintMode::Deep)) {
        ModulateColorMixColorF(fgR, fgG, fgB, cStrR, cStrG, cStrB, aAvg, mode, modR, modG, modB, maxAlpha);
    }

    const float softCap = softOpaqueCap ? ((aAvg * blending > 0.5f) ? 0.5f : (aAvg * blending)) : 0.0f;
    const float kLoad = Clamp01(kLoadBase * (1.0f - softCap));
    const float effDil = preserveOpacity ? 1.0f : kDilute;

    float dabR = 0.0f, dabG = 0.0f, dabB = 0.0f, dabA = 0.0f;
    if (transparentFg) {
        const float invD = 1.0f - effDil;
        dabR = cPreR * invD;
        dabG = cPreG * invD;
        dabB = cPreB * invD;
        dabA = aAvg * invD;
    } else {
        const float aMix = aAvg + (1.0f - aAvg) * effDil;
        const float cDilR = cPreR + (cStrR - cPreR) * effDil;
        const float cDilG = cPreG + (cStrG - cPreG) * effDil;
        const float cDilB = cPreB + (cStrB - cPreB) * effDil;
        dabR = cDilR + (aMix * modR - cDilR) * kLoad;
        dabG = cDilG + (aMix * modG - cDilG) * kLoad;
        dabB = cDilB + (aMix * modB - cDilB) * kLoad;
        dabA = aMix;
    }

    ColorMixReservoirTexelF out{};
    if (isFirstDab) {
        out.r = Clamp01(dabR);
        out.g = Clamp01(dabG);
        out.b = Clamp01(dabB);
        out.a = Clamp01(dabA);
    } else {
        out.r = Clamp01(prevDiffused.r + kpRgb * (dabR - prevDiffused.r));
        out.g = Clamp01(prevDiffused.g + kpRgb * (dabG - prevDiffused.g));
        out.b = Clamp01(prevDiffused.b + kpRgb * (dabB - prevDiffused.b));
        out.a = Clamp01(prevDiffused.a + kpA   * (dabA - prevDiffused.a));
    }
    return out;
}

// Full configuration for exact bristle-carry model + 0x49f2d..0x4cc4f bristle mixing step.
struct ColorMixTipStepConfig {
    bool  softOpaqueCap    = false; // bristle-carry model brushCtx+0x3b1: FALSE for Brush/Marker, TRUE for Watercolor/Blur
    float pressure         = 1.0f;  // Live dab pressure in [0, 1]
    float minPressure      = 0.0f;  // bristle-carry model Min Pressure floor in [0, 1)
    bool  pressureBlend    = false; // bristle-carry model: kLoad *= p_eff
    bool  pressureDilute   = false; // bristle-carry model: kDilute *= p_eff
    bool  preserveOpacity  = false; // bristle-carry model: Lock Transparent Pixels -> aAvg=1, cPre=cStr, kDilute=1
    bool  keepOpacity      = false; // bristle-carry model: sampler 3/4*prevAAvg threshold + prevCPre replacement
    bool  wcD0Fill         = false; // bristle-carry model: Water Color Dilution==0% empty pixel fill with prevOut
    bool  transparentFg    = false; // bristle-carry model: transparent FG ('C' key) mixes toward transparent
    bool  strokeEndFlush   = false; // bristle-carry model==1 (stroke-end/opacity control): stroke-end flush attenuation by prevAAvg
    float maxAlpha          = 1.0f;  // bristle-carry model: Marker maxAlpha (1.0 for Brush/WC)
    bool  useColorMixBatchPers  = true;  // bristle-carry model: kPers1 + (kPers1^0.25 - kPers1)*sqrt(u)
    bool  useBatchSubstep   = false; // Continuous-time sub-step matching ColorMix's 0.50D N(s) batch engine
    float virtualWakeWeight = 0.0f;  // Underlay-only straight-stroke batch wake: (1 - ovW) * f0(density, s)
    float batchWakeBase     = 0.0f;  // Full batch wake f0(density, s) for C-inf eigenvalue match across ovW=0..1
    float refStepRatio      = 1.0f;  // Actual step distance / batchSpanD(s)
    float defocusSoftness   = -1.0f; // <0: legacy fixed N=7/span=0.50; >=0: effective softness s in [0,1]
    float selfOverlapW      = 0.0f;  // 0: straight underlay-only (fixed target); 1: live stroke self-overlap (feedback ODE)
};

// Snapshot of the most recent cadence step's parameters used for non-mutating continuous-time lookahead.
struct ColorMixLookaheadParams {
    float             pr          = 0.0f;
    float             pg          = 0.0f;
    float             pb          = 0.0f;
    PaintMode         mode        = PaintMode::Normal;
    float             blending    = kDefaultColorMixing;
    float             dilution    = 0.0f;
    float             persistence = kDefaultColorMixPersistence;
    ColorMixTipStepConfig cfg{};
    bool              valid       = false;

    void Reset() noexcept { *this = ColorMixLookaheadParams{}; }
};

// Exact 1:1 implementation of bristle-carry model + 0x49f2d..0x4cc4f + stroke-end/opacity control:
//   - Per-dab footprint premultiplied canvas average -> (A_avg, C_pre, C_str)
//   - Preserve Opacity (0x3b0) & Stroke-end flush (stroke-end/opacity control)
//   - Vivid / Deep / Multiply ink modulation P' = ModulateColorMixColorF(P, C_str, A_avg, mode, maxAlpha)
//   - Power-curve Dilution & Blending + pressure modulation (0x4caf0) + tool-gated stroke-end/opacity control softening
//   - Transparent FG (0x32b69) & Persistence bristle carry (0x4cbb5 batch curve)
//   - Outputs smooth straight dab paint color (paintR/G/B) + effective premultiplied outA (paintAlpha15)!
struct ColorMixBristleCarryState {
    float    prevOutR     = 0.0f;
    float    prevOutG     = 0.0f;
    float    prevOutB     = 0.0f;
    float    prevOutA     = 0.0f;
    float    prevCPreR    = 0.0f;
    float    prevCPreG    = 0.0f;
    float    prevCPreB    = 0.0f;
    float    prevAAvg     = 0.0f;
    bool     hasPrev      = false;
    bool     valid        = false;
    uint32_t paintBgr     = 0u;
    uint16_t paintR16     = 0u;
    uint16_t paintG16     = 0u;
    uint16_t paintB16     = 0u;
    uint16_t paintAlpha15 = 32768u;
    float    paintAlphaF  = 1.0f;

    void Reset() noexcept {
        prevOutR = prevOutG = prevOutB = prevOutA = 0.0f;
        prevCPreR = prevCPreG = prevCPreB = prevAAvg = 0.0f;
        hasPrev      = false;
        valid        = false;
        paintBgr     = 0u;
        paintR16     = paintG16 = paintB16 = 0u;
        paintAlpha15 = 32768u;
        paintAlphaF  = 1.0f;
    }

    // Advance from normalized premultiplied canvas average (sumPreR/G/B, sumA over count pixels).
    void AdvanceFromAverage(
        float pr, float pg, float pb,
        float aAvg, float cPreR, float cPreG, float cPreB,
        PaintMode mode,
        float blending, float dilution, float persistence,
        float steps = 1.0f,
        const ColorMixTipStepConfig& cfg = {}) noexcept
    {
        pr = Clamp01(pr);
        pg = Clamp01(pg);
        pb = Clamp01(pb);
        aAvg = Clamp01(aAvg);
        cPreR = Clamp01(cPreR);
        cPreG = Clamp01(cPreG);
        cPreB = Clamp01(cPreB);
        blending    = Clamp01(blending);
        dilution    = Clamp01(dilution);
        persistence = Clamp01(persistence);
        if (steps < 1.0f) steps = 1.0f;
        if (steps > 21.0f) steps = 21.0f;

        if (mode == PaintMode::Normal) {
            prevOutR = pr; prevOutG = pg; prevOutB = pb; prevOutA = 1.0f;
            prevCPreR = cPreR; prevCPreG = cPreG; prevCPreB = cPreB; prevAAvg = aAvg;
            hasPrev = true;
            StorePaint(pr, pg, pb, 1.0f);
            return;
        }

        // Exact bristle-carry model straight canvas color threshold (1/128)
        float cStrR = pr, cStrG = pg, cStrB = pb;
        if (aAvg >= (1.0f / 128.0f)) {
            cStrR = Clamp01(cPreR / aAvg);
            cStrG = Clamp01(cPreG / aAvg);
            cStrB = Clamp01(cPreB / aAvg);
        }

        // Exact bristle-carry model: Preserve Opacity (+0x3b0) treats non-empty canvas as full alpha
        if (cfg.preserveOpacity && aAvg >= (1.0f / 128.0f)) {
            aAvg  = 1.0f;
            cPreR = cStrR;
            cPreG = cStrG;
            cPreB = cStrB;
        }

        // Exact bristle-carry model: stroke-end flush (+0xcad == 1) with dabIdx >= 1
        if (cfg.strokeEndFlush && hasPrev) {
            cPreR *= prevAAvg;
            cPreG *= prevAAvg;
            cPreB *= prevAAvg;
            aAvg  *= prevAAvg;
            if (aAvg >= (1.0f / 128.0f)) {
                cStrR = Clamp01(cPreR / aAvg);
                cStrG = Clamp01(cPreG / aAvg);
                cStrB = Clamp01(cPreB / aAvg);
            } else {
                cStrR = pr; cStrG = pg; cStrB = pb;
            }
        }

        // Exact bristle-carry model Vivid / Deep modulation (+ Marker maxAlpha @ 0x3281e)
        // combined with continuous-time sub-step batch matching (bristle-carry model 0.50D N=7 batch engine).
        // When useBatchSubstep is active (WetM2 GPU/CPU trackers):
        //   - Straight strokes (ovW < 1): fuses exact two-batch wake wWake = (1 - ovW) * f0(density)
        //     into (mixAAvg, mixCPre, mixCStr) for BOTH modulation AND 0x32ab9 Dilution+Blending,
        //     transitioning C1-smoothly to live stroke sampling as ovW -> 1.
        //   - Uses UNMODIFIED 1-batch kLoad/kDilute (exact 0-LSB ColorMix steady-state fixed point!) and
        //     eigenvalue-matched sub-step persistence ComputeColorMixSubstepPersistence(kPersBatch, alpha, dt)
        //     so mixing speed & carry length match real bristle-carry model 1:1 across all CadenceD (0.05..0.25 D)!
        const bool  useBatch = cfg.useBatchSubstep;
        const bool  useWake  = useBatch && (cfg.virtualWakeWeight > 0.0f) && hasPrev;
        const float wWake    = useWake ? Clamp01(cfg.virtualWakeWeight) : 0.0f;
        const float dt       = (cfg.refStepRatio > 0.0f)
            ? ((cfg.refStepRatio < 0.001f) ? 0.001f : ((cfg.refStepRatio > 21.0f) ? 21.0f : cfg.refStepRatio))
            : 1.0f;

        float mixAAvg  = aAvg;
        float mixCPreR = cPreR;
        float mixCPreG = cPreG;
        float mixCPreB = cPreB;
        float mixCStrR = cStrR;
        float mixCStrG = cStrG;
        float mixCStrB = cStrB;
        if (useWake) {
            const float invW = 1.0f - wWake;
            mixAAvg  = Clamp01(wWake * prevOutA + invW * aAvg);
            mixCPreR = Clamp01(wWake * prevOutR + invW * cPreR);
            mixCPreG = Clamp01(wWake * prevOutG + invW * cPreG);
            mixCPreB = Clamp01(wWake * prevOutB + invW * cPreB);
            if (mixAAvg >= (1.0f / 128.0f)) {
                mixCStrR = Clamp01(mixCPreR / mixAAvg);
                mixCStrG = Clamp01(mixCPreG / mixAAvg);
                mixCStrB = Clamp01(mixCPreB / mixAAvg);
            } else if (prevOutA > 1e-4f) {
                mixCStrR = Clamp01(prevOutR / prevOutA);
                mixCStrG = Clamp01(prevOutG / prevOutA);
                mixCStrB = Clamp01(prevOutB / prevOutA);
            } else {
                mixCStrR = pr;
                mixCStrG = pg;
                mixCStrB = pb;
            }
        }
        float modR = pr, modG = pg, modB = pb;
        if (!cfg.transparentFg) {
            ModulateColorMixColorF(pr, pg, pb, mixCStrR, mixCStrG, mixCStrB, mixAAvg, mode, modR, modG, modB, cfg.maxAlpha);
        }

        // Exact bristle-carry model power curves, pressure modulation, & tool-gated stroke-end/opacity control softening
        const float pEff      = ComputeColorMixPressureEff(cfg.pressure, cfg.minPressure);
        const float kLoadBase = std::pow(1.0f - blending, 1.6f) * (cfg.pressureBlend ? pEff : 1.0f);
        const float softCap   = cfg.softOpaqueCap ? ((mixAAvg * blending > 0.5f) ? 0.5f : (mixAAvg * blending)) : 0.0f;
        const float kLoad     = Clamp01(kLoadBase * (1.0f - softCap));

        const float kDiluteBase = std::pow(1.0f - dilution, 1.6f);
        const bool  usePDilute  = cfg.pressureDilute || (cfg.transparentFg && cfg.pressureBlend);
        const float kDilute     = cfg.preserveOpacity
            ? 1.0f
            : Clamp01(kDiluteBase * (usePDilute ? pEff : 1.0f));

        const float kPers1 = std::pow(1.0f - persistence, 2.4f);
        float kpRgb = kPers1;
        float kpA   = kPers1;
        if (useBatch) {
            const float refBatchCount = (cfg.defocusSoftness >= 0.0f)
                ? ComputeColorMixDefocusBatchCount(cfg.defocusSoftness)
                : kColorMixRefBatchCount;
            const float kPersBatch = ComputeColorMixBatchPersistence(kPers1, refBatchCount);
            const float fEff = (cfg.batchWakeBase > 0.0f) ? Clamp01(cfg.batchWakeBase) : wWake;
            const float alphaRgb = cfg.transparentFg
                ? Clamp01(1.0f - fEff * (1.0f - kDilute))
                : Clamp01(1.0f - fEff * (1.0f - kLoad));
            const float alphaA   = Clamp01(1.0f - fEff * (1.0f - kDilute));
            const float fbScale  = ComputeColorMixFeedbackRateScale(fEff, cfg.defocusSoftness);
            kpRgb = ComputeColorMixedSubstepPersistence(kPersBatch, alphaRgb, dt, cfg.selfOverlapW, fbScale);
            kpA   = ComputeColorMixedSubstepPersistence(kPersBatch, alphaA,   dt, cfg.selfOverlapW, fbScale);
        } else if (steps > 1.001f) {
            const float kPersBatch = cfg.useColorMixBatchPers
                ? ComputeColorMixBatchPersistence(kPers1, steps)
                : (1.0f - std::pow(1.0f - kPers1, steps));
            kpRgb = kPersBatch;
            kpA   = kPersBatch;
        }

        float dabNewR = 0.0f, dabNewG = 0.0f, dabNewB = 0.0f, dabNewA = 0.0f;
        if (cfg.transparentFg) {
            // Exact bristle-carry model: fgA == 0 -> lerp premultiplied canvas toward (0,0,0,0) by kDilute
            const float invD = 1.0f - kDilute;
            dabNewR = mixCPreR * invD;
            dabNewG = mixCPreG * invD;
            dabNewB = mixCPreB * invD;
            dabNewA = mixAAvg  * invD;
        } else if (useBatch) {
            // Exact bristle-carry model 1-batch target (with two-batch wake already fused when ovW < 1)
            const float aMix  = mixAAvg + (1.0f - mixAAvg) * kDilute;
            const float cDilR = mixCPreR + (mixCStrR - mixCPreR) * kDilute;
            const float cDilG = mixCPreG + (mixCStrG - mixCPreG) * kDilute;
            const float cDilB = mixCPreB + (mixCStrB - mixCPreB) * kDilute;
            dabNewR = cDilR + (aMix * modR - cDilR) * kLoad;
            dabNewG = cDilG + (aMix * modG - cDilG) * kLoad;
            dabNewB = cDilB + (aMix * modB - cDilB) * kLoad;
            dabNewA = aMix;
        } else {
            // Exact bristle-carry model Dilution + Blending (raw single-step bristle-carry path)
            const float emptyAlpha = kDilute * (1.0f - aAvg);
            const float aMix       = aAvg + emptyAlpha;
            float fillR = modR, fillG = modG, fillB = modB;
            if (hasPrev && prevOutA > 1e-4f) {
                fillR = Clamp01(prevOutR / prevOutA);
                fillG = Clamp01(prevOutG / prevOutA);
                fillB = Clamp01(prevOutB / prevOutA);
            }
            const float kLoadEmpty = (steps > 1.001f && kLoad > 0.0f && kLoad < 1.0f)
                ? (1.0f - std::pow(1.0f - kLoad, steps))
                : kLoad;

            dabNewR = (cPreR + kLoad * (aAvg * modR - cPreR)) + emptyAlpha * (fillR + kLoadEmpty * (modR - fillR));
            dabNewG = (cPreG + kLoad * (aAvg * modG - cPreG)) + emptyAlpha * (fillG + kLoadEmpty * (modG - fillG));
            dabNewB = (cPreB + kLoad * (aAvg * modB - cPreB)) + emptyAlpha * (fillB + kLoadEmpty * (modB - fillB));
            dabNewA = aMix;
        }

        // Exact bristle-carry model Persistence bristle color carry
        float outR = dabNewR, outG = dabNewG, outB = dabNewB, outA = dabNewA;
        if (hasPrev) {
            outR = prevOutR + kpRgb * (dabNewR - prevOutR);
            outG = prevOutG + kpRgb * (dabNewG - prevOutG);
            outB = prevOutB + kpRgb * (dabNewB - prevOutB);
            outA = prevOutA + kpA   * (dabNewA - prevOutA);
        }
        prevOutR  = outR;
        prevOutG  = outG;
        prevOutB  = outB;
        prevOutA  = outA;
        prevCPreR = cPreR;
        prevCPreG = cPreG;
        prevCPreB = cPreB;
        prevAAvg  = aAvg;
        hasPrev   = true;

        float paintR = pr, paintG = pg, paintB = pb;
        if (outA > 1e-6f) {
            paintR = Clamp01(outR / outA);
            paintG = Clamp01(outG / outA);
            paintB = Clamp01(outB / outA);
        }
        StorePaint(paintR, paintG, paintB, Clamp01(outA));
    }

    // Convenience wrapper for CSP 16-bit SamplerAccumDelta:
    //   sumA = sum(a16), sumR/G/B = sum(c16 * a16), count = sampled pixels in dab footprint.
    void AdvanceFromSamplerDelta16(
        uint16_t fgR16, uint16_t fgG16, uint16_t fgB16,
        uint64_t sumA, uint64_t sumR, uint64_t sumG, uint64_t sumB, uint32_t count,
        PaintMode mode,
        float blending, float dilution, float persistence,
        float steps = 1.0f,
        const ColorMixTipStepConfig& cfg = {}) noexcept
    {
        constexpr float kInv65535 = 1.0f / 65535.0f;
        const float pr = float(fgR16) * kInv65535;
        const float pg = float(fgG16) * kInv65535;
        const float pb = float(fgB16) * kInv65535;
        float aAvg = 0.0f, cPreR = 0.0f, cPreG = 0.0f, cPreB = 0.0f;
        if (count > 0u && sumA > 0u) {
            const double invDenA = 1.0 / (double(count) * 65535.0);
            const double invDenC = 1.0 / (double(count) * 65535.0 * 65535.0);
            aAvg  = Clamp01(static_cast<float>(double(sumA) * invDenA));
            cPreR = Clamp01(static_cast<float>(double(sumR) * invDenC));
            cPreG = Clamp01(static_cast<float>(double(sumG) * invDenC));
            cPreB = Clamp01(static_cast<float>(double(sumB) * invDenC));
        }
        AdvanceFromAverage(pr, pg, pb, aAvg, cPreR, cPreG, cPreB, mode, blending, dilution, persistence, steps, cfg);
    }

    // Non-mutating continuous-time forward prediction at distance `distD` (in brush diameters D)
    // ahead of the most recent cadence anchor, reusing the anchor's observed canvas underlay.
    void PredictAhead(
        double distD,
        const ColorMixLookaheadParams& lp,
        uint16_t& outR16, uint16_t& outG16, uint16_t& outB16, uint16_t& outA15) const noexcept
    {
        if (!valid) {
            outR16 = outG16 = outB16 = 0u;
            outA15 = 32768u;
            return;
        }
        if (!lp.valid || lp.mode == PaintMode::Normal || distD <= 1e-5) {
            outR16 = paintR16;
            outG16 = paintG16;
            outB16 = paintB16;
            outA15 = paintAlpha15;
            return;
        }
        ColorMixBristleCarryState probe = *this;
        ColorMixTipStepConfig pcfg = lp.cfg;
        if (pcfg.useBatchSubstep) {
            const double spanD = (pcfg.defocusSoftness >= 0.0f)
                ? ComputeColorMixDefocusBatchSpanD(pcfg.defocusSoftness)
                : kColorMixRefBatchSpanD;
            const float dt = static_cast<float>(distD / spanD);
            pcfg.refStepRatio = (dt < 0.001f) ? 0.001f : ((dt > 21.0f) ? 21.0f : dt);
        }
        probe.AdvanceFromAverage(
            lp.pr, lp.pg, lp.pb,
            prevAAvg, prevCPreR, prevCPreG, prevCPreB,
            lp.mode, lp.blending, lp.dilution, lp.persistence,
            1.0f, pcfg);
        outR16 = probe.paintR16;
        outG16 = probe.paintG16;
        outB16 = probe.paintB16;
        outA15 = probe.paintAlpha15;
    }

private:
    void StorePaint(float r, float g, float b, float outA) noexcept {
        paintR16     = FloatToU16(r);
        paintG16     = FloatToU16(g);
        paintB16     = FloatToU16(b);
        paintAlphaF  = Clamp01(outA);
        paintAlpha15 = FloatToU15(paintAlphaF);
        const uint32_t r8 = FloatToU8(r);
        const uint32_t g8 = FloatToU8(g);
        const uint32_t b8 = FloatToU8(b);
        paintBgr = (b8 & 0xFFu) | ((g8 & 0xFFu) << 8) | ((r8 & 0xFFu) << 16);
        valid    = true;
    }
};

// Evaluates zero-lag display color for any dab at chord distance `distD` ahead of the last cadence anchor:
//   - distD <= 0          : exact anchor color (0-LSB exact Dab 0!)
//   - 0 < distD <= cadD   : fast Q15 linear interpolation between anchor and 1-step lookahead
//   - distD > cadD        : exact continuous-time bristle-carry PredictAhead(distD) (zero lag on sparse/fast strokes!)
inline void EvalColorMixPredictiveColor(
    ColorMixSubCadenceColorSmoother& smoother,
    double distD, double cadenceD,
    const ColorMixBristleCarryState& exact,
    const ColorMixLookaheadParams& lp,
    uint16_t& outR16, uint16_t& outG16, uint16_t& outB16, uint16_t& outA15) noexcept
{
    if (!smoother.valid) {
        if (exact.valid) {
            outR16 = exact.paintR16;
            outG16 = exact.paintG16;
            outB16 = exact.paintB16;
            outA15 = exact.paintAlpha15;
        } else {
            outR16 = outG16 = outB16 = 0u;
            outA15 = 32768u;
        }
        return;
    }
    if (distD <= 1e-6 || cadenceD <= 1e-6) {
        smoother.dispR16 = smoother.prevR16;
        smoother.dispG16 = smoother.prevG16;
        smoother.dispB16 = smoother.prevB16;
        smoother.dispA15 = smoother.prevA15;
    } else if (distD <= cadenceD) {
        const uint32_t u15 = FloatToU15(static_cast<float>(distD / cadenceD));
        const uint32_t inv = 32768u - u15;
        smoother.dispR16 = static_cast<uint16_t>((uint32_t(smoother.prevR16) * inv + uint32_t(smoother.curR16) * u15 + 16384u) >> 15);
        smoother.dispG16 = static_cast<uint16_t>((uint32_t(smoother.prevG16) * inv + uint32_t(smoother.curG16) * u15 + 16384u) >> 15);
        smoother.dispB16 = static_cast<uint16_t>((uint32_t(smoother.prevB16) * inv + uint32_t(smoother.curB16) * u15 + 16384u) >> 15);
        smoother.dispA15 = static_cast<uint16_t>((uint32_t(smoother.prevA15) * inv + uint32_t(smoother.curA15) * u15 + 16384u) >> 15);
    } else if (exact.valid && lp.valid) {
        exact.PredictAhead(distD, lp, smoother.dispR16, smoother.dispG16, smoother.dispB16, smoother.dispA15);
    } else {
        smoother.dispR16 = smoother.curR16;
        smoother.dispG16 = smoother.curG16;
        smoother.dispB16 = smoother.curB16;
        smoother.dispA15 = smoother.curA15;
    }
    outR16 = smoother.dispR16;
    outG16 = smoother.dispG16;
    outB16 = smoother.dispB16;
    outA15 = smoother.dispA15;
}

// Exact Dab-0 bristle-carry fallback color (used ONLY for rare Dab 0 pixels painted on a
// non-blank layer before StrokeToLayer has uploaded BaseLayer into underlayPool_).
inline void ComputeColorMixDab0Color8(
    uint8_t pr, uint8_t pg, uint8_t pb,
    uint8_t br, uint8_t bg, uint8_t bb, uint8_t ba,
    PaintMode mode, float blending,
    uint8_t& outR, uint8_t& outG, uint8_t& outB,
    bool softOpaqueCap = false,
    float dilution = 0.0f,
    float maxAlpha = 1.0f,
    bool preserveOpacity = false,
    float pressure = 1.0f,
    float minPressure = 0.0f,
    bool pressureBlend = false,
    bool pressureDilute = false,
    uint32_t* outAlpha15 = nullptr) noexcept
{
    if (mode == PaintMode::Normal) {
        outR = pr; outG = pg; outB = pb;
        if (outAlpha15) *outAlpha15 = 32768u;
        return;
    }
    const float pEff = ComputeColorMixPressureEff(pressure, minPressure);
    const float d = Clamp01(dilution);
    const float kDilute = preserveOpacity
        ? 1.0f
        : (std::pow(1.0f - d, 1.6f) * (pressureDilute ? pEff : 1.0f));
    if (ba == 0u) {
        outR = pr; outG = pg; outB = pb;
        if (outAlpha15) *outAlpha15 = FloatToU15(kDilute);
        return;
    }
    constexpr float kInv255 = 1.0f / 255.0f;
    const float fPr = float(pr) * kInv255, fPg = float(pg) * kInv255, fPb = float(pb) * kInv255;
    const float fBr = float(br) * kInv255, fBg = float(bg) * kInv255, fBb = float(bb) * kInv255;
    const float fBa = preserveOpacity ? 1.0f : (float(ba) * kInv255);
    float mr = fPr, mg = fPg, mb = fPb;
    ModulateColorMixColorF(fPr, fPg, fPb, fBr, fBg, fBb, fBa, mode, mr, mg, mb, maxAlpha);
    const float b = Clamp01(blending);
    const float softCap = softOpaqueCap ? ((fBa * b > 0.5f) ? 0.5f : (fBa * b)) : 0.0f;
    const float kLoad = std::pow(1.0f - b, 1.6f) * (pressureBlend ? pEff : 1.0f) * (1.0f - softCap);
    outR = FloatToU8(fBr + kLoad * (mr - fBr));
    outG = FloatToU8(fBg + kLoad * (mg - fBg));
    outB = FloatToU8(fBb + kLoad * (mb - fBb));
    if (outAlpha15) {
        const float aMix = fBa + kDilute * (1.0f - fBa);
        *outAlpha15 = FloatToU15(aMix);
    }
}

// Quantizes one dab's effective exposure into Q4 units (16 = 1.0 full-opacity dab, min 1 when alpha > 0).
inline uint32_t ComputeColorMixExposureDeltaQ4(uint32_t dabAlpha15, uint32_t gainQ15) noexcept {
    if (dabAlpha15 == 0u || gainQ15 == 0u) return 0u;
    const uint64_t scaled = (uint64_t(dabAlpha15) * uint64_t(gainQ15) + 16384ULL) >> 15;
    uint32_t q4 = static_cast<uint32_t>((scaled * 16ULL + 16384ULL) >> 15);
    if (q4 == 0u) q4 = 1u;
    if (q4 > 32u) q4 = 32u;
    return q4;
}

// 7-bit logarithmic exposure mirror (1..127 -> ~0.0625..191.7 full dabs) stored in BGRX byte 3
// alongside the exact 16-bit Q4 counter in VRAM tilePool.x[31:16], so RAM readbacks and CPU
// fallbacks inherit full overlapping exposure without saturating at 8 dabs.
inline uint32_t EncodeColorMixLogExp7(uint32_t expQ4) noexcept {
    if (expQ4 == 0u) return 0u;
    const float v = 12.0f * std::log2(1.0f + float(expQ4) * 0.5f);
    int c = static_cast<int>(v + 0.5f);
    if (c < 1) c = 1;
    if (c > 127) c = 127;
    return static_cast<uint32_t>(c);
}

inline uint32_t DecodeColorMixLogExp7(uint32_t code7) noexcept {
    if (code7 == 0u) return 0u;
    const uint32_t c = (code7 > 127u) ? 127u : code7;
    const float q4 = 2.0f * (std::exp2(float(c) * (1.0f / 12.0f)) - 1.0f);
    int v = static_cast<int>(q4 + 0.5f);
    if (v < 1) v = 1;
    if (v > 65535) v = 65535;
    return static_cast<uint32_t>(v);
}

// Geometric arc-length pass-counting state machine (100% spacing-invariant across 5..40,000+ dabs/stroke;
// matches HLSL advanceColorMixSolidPass bit-for-bit!).
//   - curArcQ2: cumulative stroke arc-length quantized to 1/4 brush-diameter units in [1..255] (wraps 63.75 D);
//               0 = legacy/untracked (keeps existing passCount >= 1).
//   - Same pass dwell <= 1.0 D (gap <= 1, span <= 4); crossing/re-entry has gap >= 3 (0.75 D) or span >= 6 (1.5 D).
inline void AdvanceColorMixPassState8(
    uint8_t curArcQ2, bool isBlankPixel,
    uint8_t& lastTouch, uint8_t& lastPass, uint8_t& passCount) noexcept
{
    if (isBlankPixel) {
        passCount = 1u;
        lastTouch = curArcQ2;
        lastPass  = curArcQ2;
        return;
    }
    if (passCount == 0u) passCount = 1u;
    if (curArcQ2 == 0u) return;
    if (lastTouch == 0u) {
        // Re-uploaded from RAM after VRAM eviction: preserve passCount without false increment.
        lastTouch = curArcQ2;
        lastPass  = curArcQ2;
        return;
    }
    if (lastPass == 0u) lastPass = lastTouch;
    const uint32_t gap  = (curArcQ2 >= lastTouch)
        ? uint32_t(curArcQ2 - lastTouch)
        : (255u + uint32_t(curArcQ2) - uint32_t(lastTouch));
    const uint32_t span = (curArcQ2 >= lastPass)
        ? uint32_t(curArcQ2 - lastPass)
        : (255u + uint32_t(curArcQ2) - uint32_t(lastPass));
    if ((gap >= 3u && gap < 200u) || (span >= 6u && span < 200u)) {
        if (passCount < 127u) ++passCount;
        lastPass = curArcQ2;
    }
    lastTouch = curArcQ2;
}

// Direct-ColorMix geometric pass-count compositor for Solid Brushes (matches GPU StrokeComposite HLSL!).
// Replays discrete geometric overlap passes `passCount` (1..127) over pre-stroke canvas (baseBgra):
//   - Pass 1 (passCount == 1) on Blank: 100% pure fg (0-LSB, regardless of brush dab density 5..40,000!).
//   - Pass 1 (passCount == 1) on White/Existing: exact 1-stroke ColorMix Vivid/Deep.
//   - Pass 2+ (CROSS / back-and-forth shading): exact multi-stroke ColorMix Vivid/Deep overlap!
inline uint32_t ComputeColorMixExposureStrokeToLayerPixel(
    uint16_t strokeAlpha15, uint32_t baseBgra,
    uint8_t fgR, uint8_t fgG, uint8_t fgB,
    PaintMode mode, uint32_t passCount,
    uint32_t opacity, uint32_t alphaWriteEnabled,
    bool hasMask, uint8_t maskByte,
    bool dualActive = false, uint16_t dualAlpha15 = 0u, uint32_t dualMode = 0u) noexcept
{
    if (mode == PaintMode::Normal || passCount == 0u) {
        return ComputeColorMixStrokeToLayerPixel(
            strokeAlpha15, baseBgra, fgR, fgG, fgB, mode,
            opacity, alphaWriteEnabled, hasMask, maskByte, dualActive, dualAlpha15, dualMode);
    }
    if (!dualActive && strokeAlpha15 == 0u) return baseBgra;
    if (dualActive && strokeAlpha15 == 0u && dualAlpha15 == 0u) return baseBgra;

    uint32_t a = (uint32_t(strokeAlpha15) * opacity) >> 15;
    if (dualActive) {
        const uint32_t a2 = (uint32_t(dualAlpha15) * opacity) >> 15;
        a = CombineDualBrushAlpha(a, a2, opacity, dualMode);
    }
    if (hasMask) {
        a = static_cast<uint32_t>((uint64_t(a * uint32_t(maskByte)) * 0x80808081ULL) >> 39);
    }
    if (a == 0u) return baseBgra;

    const uint32_t baseB = baseBgra & 0xFFu;
    const uint32_t baseG = (baseBgra >> 8) & 0xFFu;
    const uint32_t baseR = (baseBgra >> 16) & 0xFFu;
    const uint32_t baseA = (baseBgra >> 24) & 0xFFu;

    auto pack = [](uint32_t r, uint32_t g, uint32_t b, uint32_t al) noexcept -> uint32_t {
        return (b & 0xFFu) | ((g & 0xFFu) << 8) | ((r & 0xFFu) << 16) | ((al & 0xFFu) << 24);
    };

    if (baseA == 0u && !alphaWriteEnabled) return baseBgra;

    // Exact CSP output alpha (preserves opacity, AlphaLock, SelMask, DualBrush, maxMode!)
    uint32_t outA = baseA;
    if (alphaWriteEnabled) {
        if (a >= 32768u) {
            outA = 255u;
        } else if (baseA == 0u) {
            outA = (a - 1u) >> 7;
        } else if (baseA == 255u) {
            outA = 255u;
        } else {
            outA = (a * 255u + baseA * (32768u - a) + 16384u) >> 15;
        }
    }

    const int steps = (passCount > 24u) ? 24 : static_cast<int>(passCount);
    const float stepA = Clamp01(float(a) * (1.0f / 32768.0f));

    constexpr float kInv255 = 1.0f / 255.0f;
    const float pr = float(fgR) * kInv255;
    const float pg = float(fgG) * kInv255;
    const float pb = float(fgB) * kInv255;
    float curR = float(baseR) * kInv255;
    float curG = float(baseG) * kInv255;
    float curB = float(baseB) * kInv255;
    float curA = float(baseA) * kInv255;

    for (int s = 0; s < steps; ++s) {
        float mr = pr, mg = pg, mb = pb;
        if (curA > 0.0f) {
            ModulateColorMixColorF(pr, pg, pb, curR, curG, curB, curA, mode, mr, mg, mb);
        }
        const float nextA = stepA + curA * (1.0f - stepA);
        float w = stepA;
        if (alphaWriteEnabled && nextA > 1e-6f) {
            w = stepA / nextA;
            if (w > 1.0f) w = 1.0f;
        }
        curR = curR + w * (mr - curR);
        curG = curG + w * (mg - curG);
        curB = curB + w * (mb - curB);
        if (alphaWriteEnabled) curA = nextA;
    }

    return pack(FloatToU8(curR), FloatToU8(curG), FloatToU8(curB), outA);
}

// 8-bit per-dab same-stroke self-mixing step (kept for backwards-compatible unit tests).
// Packed BGR24 layout: B | (G << 8) | (R << 16).
inline uint32_t ComputeSelfMixStep8(
    uint32_t prevBgr24, uint32_t priorAlpha15,
    uint32_t dabBgr24, uint32_t dabAlpha15,
    PaintMode mode, uint32_t gainQ15) noexcept
{
    if (mode == PaintMode::Normal || priorAlpha15 == 0u || dabAlpha15 == 0u) {
        return dabBgr24 & 0x00FFFFFFu;
    }
    const uint8_t prevB = static_cast<uint8_t>(prevBgr24 & 0xFFu);
    const uint8_t prevG = static_cast<uint8_t>((prevBgr24 >> 8) & 0xFFu);
    const uint8_t prevR = static_cast<uint8_t>((prevBgr24 >> 16) & 0xFFu);
    const uint8_t dabB  = static_cast<uint8_t>(dabBgr24 & 0xFFu);
    const uint8_t dabG  = static_cast<uint8_t>((dabBgr24 >> 8) & 0xFFu);
    const uint8_t dabR  = static_cast<uint8_t>((dabBgr24 >> 16) & 0xFFu);

    uint32_t prevA8 = (priorAlpha15 * 255u + 16384u) >> 15;
    if (prevA8 == 0u) prevA8 = 1u;
    if (prevA8 > 255u) prevA8 = 255u;

    uint8_t modR = dabR, modG = dabG, modB = dabB;
    ModulateColorMixColor8(dabR, dabG, dabB, prevR, prevG, prevB, static_cast<uint8_t>(prevA8), mode, modR, modG, modB);

    uint32_t wSelf = static_cast<uint32_t>((uint64_t(dabAlpha15) * uint64_t(gainQ15) + 16384ULL) >> 15);
    if (wSelf > 32768u) wSelf = 32768u;
    const uint32_t invW = 32768u - wSelf;
    const uint32_t outR = (uint32_t(prevR) * invW + uint32_t(modR) * wSelf + 16384u) >> 15;
    const uint32_t outG = (uint32_t(prevG) * invW + uint32_t(modG) * wSelf + 16384u) >> 15;
    const uint32_t outB = (uint32_t(prevB) * invW + uint32_t(modB) * wSelf + 16384u) >> 15;
    return (outB & 0xFFu) | ((outG & 0xFFu) << 8) | ((outR & 0xFFu) << 16);
}

// Exact Porter-Duff Source-Over-with-Blend upgrade for "通常化透明像素" on ANY native CSP
// non-alpha-writing blend mode (Overlay, Screen, Add, Add(Glow), Color Dodge, Soft/Hard Light, etc.).
// Given CSP's native post-blend pixel cspBgr = lerp(base, Blend(base, src), a15) and original baseA:
//   - baseA == 0:   Normal landing (srcRGB, outA = a)
//   - baseA == 255: unchanged cspBgr, outA = 255 (0-LSB native match)
//   - 0 < baseA < 255: exact seamless Porter-Duff Source-Over-with-Blend (zero anti-aliasing halo)
inline uint32_t ComputePorterDuffNormTransPixel(
    uint8_t baseA, uint32_t cspBgr24,
    uint8_t srcR, uint8_t srcG, uint8_t srcB,
    uint32_t a15) noexcept
{
    auto pack = [](uint32_t r, uint32_t g, uint32_t b, uint32_t al) noexcept -> uint32_t {
        return (b & 0xFFu) | ((g & 0xFFu) << 8) | ((r & 0xFFu) << 16) | ((al & 0xFFu) << 24);
    };
    if (a15 == 0u) return (cspBgr24 & 0x00FFFFFFu) | (uint32_t(baseA) << 24);
    if (baseA == 0u) {
        const uint32_t outA = (a15 >= 32768u) ? 255u : ((a15 - 1u) >> 7);
        return pack(srcR, srcG, srcB, outA);
    }
    if (baseA == 255u) {
        return (cspBgr24 & 0x00FFFFFFu) | 0xFF000000u;
    }
    const uint32_t outA = (a15 >= 32768u)
        ? 255u
        : ((a15 * 255u + uint32_t(baseA) * (32768u - a15) + 16384u) >> 15);
    const uint32_t cspB = cspBgr24 & 0xFFu;
    const uint32_t cspG = (cspBgr24 >> 8) & 0xFFu;
    const uint32_t cspR = (cspBgr24 >> 16) & 0xFFu;
    const uint32_t wCsp = uint32_t(baseA) * 32768u;
    const uint32_t wSrc = (255u - uint32_t(baseA)) * a15;
    const uint32_t den  = wCsp + wSrc;
    if (den == 0u) return pack(srcR, srcG, srcB, outA);
    const uint32_t half = den >> 1;
    const uint32_t outR = (cspR * wCsp + uint32_t(srcR) * wSrc + half) / den;
    const uint32_t outG = (cspG * wCsp + uint32_t(srcG) * wSrc + half) / den;
    const uint32_t outB = (cspB * wCsp + uint32_t(srcB) * wSrc + half) / den;
    return pack(outR, outG, outB, outA);
}

// Exact un-matted opaque blend pixel lerp(baseRGB, B(baseRGB, srcRGB), a15) for all 12
// CSP white-matting / wrong-blank blend modes (NormTransBlendKind::UnmattedExact:
// 1 Darken, 4 LinearBurn, 5 Subtract, 16 HardLight, 17 VividLight, 18 LinearLight,
// 19 PinLight, 20 HardMix, 21 Difference, 22 Exclusion, 26 Luminosity, 36 Divide).
// All formulas match CSP 5.2.1's own opaque channel functions (0x34d2760..0x34d2dc0).
// Returns packed BGR24 for direct input into ComputePorterDuffNormTransPixel on 0 < baseA < 255.
inline uint32_t ComputeUnmattedBlendOpaquePixel(
    int32_t blendMode,
    uint8_t baseR, uint8_t baseG, uint8_t baseB,
    uint8_t srcR, uint8_t srcG, uint8_t srcB,
    uint32_t a15) noexcept
{
    auto packBgr24 = [](uint32_t r, uint32_t g, uint32_t b) noexcept -> uint32_t {
        return (b & 0xFFu) | ((g & 0xFFu) << 8) | ((r & 0xFFu) << 16);
    };
    if (a15 == 0u) return packBgr24(baseR, baseG, baseB);

    auto blendCh = [blendMode](uint32_t c, uint32_t s) noexcept -> uint32_t {
        switch (blendMode) {
            case 1: // Darken
                return (c < s) ? c : s;
            case 4: // Linear Burn
                return (c + s > 255u) ? (c + s - 255u) : 0u;
            case 5: // Subtract
                return (c > s) ? (c - s) : 0u;
            case 16: { // Hard Light
                if (s < 128u) {
                    return (2u * c * s + 127u) / 255u;
                }
                const int32_t v = 2 * (int32_t(c) + int32_t(s) - int32_t((c * s + 127u) / 255u)) - 255;
                return static_cast<uint32_t>((std::max)(0, (std::min)(255, v)));
            }
            case 17: { // Vivid Light (CSP 0x34d2dc0)
                if (s == 0u || s == 255u) return s;
                const int32_t s2 = 2 * int32_t(s);
                if (s2 < 255) {
                    if (c == 255u) return 255u;
                    const int32_t num = (int32_t(c) - 255 + s2) * 255 + (s2 >> 1);
                    if (num <= 0) return 0u;
                    return static_cast<uint32_t>((std::min)(255, num / s2));
                }
                if (c == 0u) return 0u;
                const int32_t d = 510 - s2;
                if (d <= 0) return 255u;
                return static_cast<uint32_t>((std::min)(255, (int32_t(c) * 255 + (d >> 1)) / d));
            }
            case 18: { // Linear Light (CSP 0x34d2bf0)
                const int32_t v = int32_t(c) + 2 * int32_t(s) - 255;
                return static_cast<uint32_t>((std::max)(0, (std::min)(255, v)));
            }
            case 19: { // Pin Light (CSP 0x34d2cf0)
                const int32_t s2 = 2 * int32_t(s);
                if (s2 < 255) return static_cast<uint32_t>((std::min)(int32_t(c), s2));
                return static_cast<uint32_t>((std::max)(int32_t(c), s2 - 255));
            }
            case 20: // Hard Mix (CSP 0x34d2a50)
                return ((int32_t(c) + int32_t(s) + ((2 * int32_t(c) >= 255) ? 0 : -1)) >= 255) ? 255u : 0u;
            case 21: // Difference
                return (c >= s) ? (c - s) : (s - c);
            case 22: { // Exclusion (CSP 0x34d27a0)
                const int32_t num = (255 - 2 * int32_t(s)) * int32_t(c) + 255 * int32_t(s) + 127;
                const int32_t v = (num <= 0) ? 0 : (num / 255);
                return static_cast<uint32_t>((std::max)(0, (std::min)(255, v)));
            }
            case 36: // Divide (CSP 0x34d2760)
                if (c == 0u) return 0u;
                if (s == 0u) return 255u;
                return (std::min)(255u, (c * 255u + (s >> 1)) / s);
            default:
                return s;
        }
    };

    uint32_t blR = 0u, blG = 0u, blB = 0u;
    if (blendMode == 26) { // Luminosity (CSP 0x34d2c10 + 0x34d2800)
        const int32_t srcLum  = int32_t((0x4ccdu * uint32_t(srcR)  + 0x970au * uint32_t(srcG)  + 0x1c29u * uint32_t(srcB)  + 0x8000u) >> 16);
        const int32_t baseLum = int32_t((0x4ccdu * uint32_t(baseR) + 0x970au * uint32_t(baseG) + 0x1c29u * uint32_t(baseB) + 0x8000u) >> 16);
        const int32_t dl = srcLum - baseLum;
        int32_t r = int32_t(baseR) + dl;
        int32_t g = int32_t(baseG) + dl;
        int32_t b = int32_t(baseB) + dl;
        const int32_t mn = (std::min)(r, (std::min)(g, b));
        const int32_t mx = (std::max)(r, (std::max)(g, b));
        auto scaleRound = [](int32_t l, int32_t v, int32_t mul, int32_t den) noexcept -> int32_t {
            const int32_t num = (v - l) * mul;
            const int32_t half = den >> 1;
            return (num >= 0) ? (l + (num + half) / den) : (l - ((-num) + half) / den);
        };
        if (mn < 0 && srcLum > mn) {
            const int32_t den = srcLum - mn;
            r = scaleRound(srcLum, r, srcLum, den);
            g = scaleRound(srcLum, g, srcLum, den);
            b = scaleRound(srcLum, b, srcLum, den);
        } else if (mx > 255 && mx > srcLum) {
            const int32_t den = mx - srcLum;
            const int32_t span = 255 - srcLum;
            r = scaleRound(srcLum, r, span, den);
            g = scaleRound(srcLum, g, span, den);
            b = scaleRound(srcLum, b, span, den);
        }
        blR = static_cast<uint32_t>((std::max)(0, (std::min)(255, r)));
        blG = static_cast<uint32_t>((std::max)(0, (std::min)(255, g)));
        blB = static_cast<uint32_t>((std::max)(0, (std::min)(255, b)));
    } else {
        blR = blendCh(baseR, srcR);
        blG = blendCh(baseG, srcG);
        blB = blendCh(baseB, srcB);
    }

    if (a15 >= 32768u) return packBgr24(blR, blG, blB);
    const uint32_t invA = 32768u - a15;
    const uint32_t outR = (blR * a15 + uint32_t(baseR) * invA + 16384u) >> 15;
    const uint32_t outG = (blG * a15 + uint32_t(baseG) * invA + 16384u) >> 15;
    const uint32_t outB = (blB * a15 + uint32_t(baseB) * invA + 16384u) >> 15;
    return packBgr24(outR, outG, outB);
}

// Exact ColorMix non-[TS] opaque blended color B_nonTS(base, src, a) for the 8 Special Blending Modes
// (bristle-carry model, .rdata @ 0x3b45a0): applies srcA BEFORE clamping, unlike [TS]
// which clamps B(base, src) first and then lerps with srcA.
// Returns packed BGR24 for direct input into ComputePorterDuffNormTransPixel on 0 <= baseA <= 255.
inline uint32_t ComputeNonTsOpaquePixel(
    int32_t blendMode,
    uint8_t baseR, uint8_t baseG, uint8_t baseB,
    uint8_t srcR, uint8_t srcG, uint8_t srcB,
    uint32_t a15) noexcept
{
    auto packBgr24 = [](uint32_t r, uint32_t g, uint32_t b) noexcept -> uint32_t {
        return (b & 0xFFu) | ((g & 0xFFu) << 8) | ((r & 0xFFu) << 16);
    };
    if (a15 == 0u) return packBgr24(baseR, baseG, baseB);
    const float a = Clamp01(float(a15) * (1.0f / 32768.0f));

    auto blendNonTsCh = [blendMode, a](uint8_t c8, uint8_t s8) noexcept -> uint32_t {
        constexpr float kInv255 = 1.0f / 255.0f;
        const float c = float(c8) * kInv255;
        const float s = float(s8) * kInv255;
        float out = c;
        switch (blendMode) {
            case 3: { // Color Burn: s_eff = 1 - a + a*s
                const float se = 1.0f - a + a * s;
                if (c >= 1.0f - 1e-6f) out = 1.0f;
                else if (se <= 1e-6f)  out = 0.0f;
                else                   out = 1.0f - Clamp01((1.0f - c) / se);
                break;
            }
            case 4: // Linear Burn / Shade (bristle-carry model): clamp(c + a*(s - 1), 0, 1)
                out = Clamp01(c + a * (s - 1.0f));
                break;
            case 9:  // Color Dodge: s_eff = a*s
            case 10: { // Glow Dodge
                const float se = a * s;
                if (c <= 1e-6f)        out = 0.0f;
                else if (se >= 1.0f - 1e-6f) out = 1.0f;
                else                   out = Clamp01(c / (1.0f - se));
                break;
            }
            case 11: // Add / Shine (bristle-carry model): clamp(c + a*s, 0, 1)
            case 12: // Add (Glow)
                out = Clamp01(c + a * s);
                break;
            case 17: { // Vivid Light: s_eff = 0.5 + a*(s - 0.5)
                const float se = 0.5f + a * (s - 0.5f);
                if (se <= 0.5f) {
                    const float se2 = 2.0f * se;
                    if (c >= 1.0f - 1e-6f) out = 1.0f;
                    else if (se2 <= 1e-6f) out = 0.0f;
                    else                   out = 1.0f - Clamp01((1.0f - c) / se2);
                } else {
                    const float d = 2.0f * (1.0f - se);
                    if (c <= 1e-6f)      out = 0.0f;
                    else if (d <= 1e-6f) out = 1.0f;
                    else                 out = Clamp01(c / d);
                }
                break;
            }
            case 18: // Linear Light (bristle-carry model): clamp(c + a*(2*s - 1), 0, 1)
                out = Clamp01(c + a * (2.0f * s - 1.0f));
                break;
            case 20: { // Hard Mix (bristle-carry model): clamp((c + a*s - a)/(1 - a), 0, 1)
                if (a >= 1.0f - 1e-6f) {
                    out = ((int32_t(c8) + int32_t(s8) + ((2 * int32_t(c8) >= 255) ? 0 : -1)) >= 255) ? 1.0f : 0.0f;
                } else {
                    out = Clamp01((c + a * s - a) / (1.0f - a));
                }
                break;
            }
            case 21: // Difference (non-[TS]): abs(c - a*s)
                out = std::fabs(c - a * s);
                break;
            default:
                out = c + a * (s - c);
                break;
        }
        return FloatToU8(out);
    };

    return packBgr24(
        blendNonTsCh(baseR, srcR),
        blendNonTsCh(baseG, srcG),
        blendNonTsCh(baseB, srcB));
}

// Complete ColorMix non-[TS] NormTrans pixel (matches bristle-carry model: Normal on baseA==0,
// non-[TS] opaque blend on baseA==255, and exact un-matted Porter-Duff blend on 0<baseA<255).
inline uint32_t ComputeNonTsNormTransPixel(
    int32_t blendMode,
    uint8_t baseR, uint8_t baseG, uint8_t baseB, uint8_t baseA,
    uint8_t srcR, uint8_t srcG, uint8_t srcB,
    uint32_t a15) noexcept
{
    if (baseA == 0u || a15 == 0u) {
        return ComputePorterDuffNormTransPixel(baseA,
            (uint32_t(baseB) | (uint32_t(baseG) << 8) | (uint32_t(baseR) << 16)),
            srcR, srcG, srcB, a15);
    }
    const uint32_t opaqueBgr = ComputeNonTsOpaquePixel(blendMode, baseR, baseG, baseB, srcR, srcG, srcB, a15);
    return ComputePorterDuffNormTransPixel(baseA, opaqueBgr, srcR, srcG, srcB, a15);
}

// Formats a 16-byte PWUuid into a lowercase 32-char hex string. Returns empty if all zeros.
inline std::wstring FormatUuidKey(const uint8_t uuid[16]) {
    if (!uuid) return {};
    bool anyNonZero = false;
    for (int i = 0; i < 16; ++i) {
        if (uuid[i] != 0u) { anyNonZero = true; break; }
    }
    if (!anyNonZero) return {};
    static constexpr wchar_t kHex[] = L"0123456789abcdef";
    std::wstring out;
    out.resize(32);
    for (int i = 0; i < 16; ++i) {
        out[size_t(i) * 2u]      = kHex[(uuid[i] >> 4) & 0xFu];
        out[size_t(i) * 2u + 1u] = kHex[uuid[i] & 0xFu];
    }
    return out;
}

inline bool IsValidSubToolKey(const std::wstring& key) noexcept {
    if (key.empty() || key.size() > 96) return false;
    for (wchar_t c : key) {
        if (c == L',' || c == L':' || c == L'=' || c == L';' || c == L'\r' || c == L'\n' || c == L'\0') {
            return false;
        }
    }
    return true;
}

// Persistent SubTool-UUID -> PaintMode side-table (never mutates native .sut blending mode).
struct ModeStore {
    std::map<std::wstring, PaintMode> entries;

    PaintMode Get(const std::wstring& key) const {
        if (key.empty()) return PaintMode::Normal;
        auto it = entries.find(key);
        return (it != entries.end()) ? it->second : PaintMode::Normal;
    }

    bool Set(const std::wstring& key, PaintMode mode) {
        if (!IsValidSubToolKey(key)) return false;
        if (mode == PaintMode::Normal) {
            return entries.erase(key) > 0;
        }
        auto it = entries.find(key);
        if (it != entries.end()) {
            if (it->second == mode) return false;
            it->second = mode;
            return true;
        }
        if (entries.size() >= kMaxStoredModes) {
            entries.erase(entries.begin());
        }
        entries.emplace(key, mode);
        return true;
    }

    bool Empty() const noexcept { return entries.empty(); }
    void Clear() noexcept { entries.clear(); }

    // Format: "uuid1:1,uuid2:2"
    std::wstring Serialize() const {
        std::wstring out;
        bool first = true;
        for (const auto& kv : entries) {
            if (kv.second == PaintMode::Normal || !IsValidSubToolKey(kv.first)) continue;
            if (!first) out.push_back(L',');
            first = false;
            out.append(kv.first);
            out.push_back(L':');
            out.push_back(kv.second == PaintMode::Deep ? L'2' : L'1');
        }
        return out;
    }

    void Deserialize(const std::wstring& text) {
        entries.clear();
        size_t pos = 0;
        while (pos < text.size() && entries.size() < kMaxStoredModes) {
            size_t comma = text.find(L',', pos);
            if (comma == std::wstring::npos) comma = text.size();
            const size_t colon = text.find(L':', pos);
            if (colon != std::wstring::npos && colon > pos && colon + 1 < comma) {
                std::wstring key = text.substr(pos, colon - pos);
                wchar_t code = text[colon + 1];
                PaintMode m = PaintMode::Normal;
                if (code == L'1') m = PaintMode::Vivid;
                else if (code == L'2') m = PaintMode::Deep;
                if (m != PaintMode::Normal && IsValidSubToolKey(key)) {
                    entries[key] = m;
                }
            }
            pos = (comma < text.size()) ? (comma + 1) : text.size();
        }
    }
};

// Per-SubTool ColorMix bristle-carry parameter overrides (-1 = inherit global INI default; zero .sut mutation).
struct SubToolParams {
    int16_t blendingPct    = -1; // -1 = inherit, 0..100
    int16_t dilutionPct    = -1; // -1 = inherit, 0..95
    int16_t persistencePct = -1; // -1 = inherit, 0..95
    int16_t minPressurePct = -1; // -1 = inherit, 0..95
    int8_t  softOpaqueCap  = -1; // -1 = inherit/auto, 0 = Brush, 1 = Watercolor
    int8_t  keepOpacity    = -1; // -1 = inherit, 0 = off, 1 = on
    int8_t  pressureBlend  = -1; // -1 = inherit, 0 = off, 1 = on
    int8_t  pressureDilute = -1; // -1 = inherit, 0 = off, 1 = on

    bool IsAllDefault() const noexcept {
        return blendingPct < 0 && dilutionPct < 0 && persistencePct < 0 &&
               minPressurePct < 0 && softOpaqueCap < 0 && keepOpacity < 0 &&
               pressureBlend < 0 && pressureDilute < 0;
    }

    void ClampValid() noexcept {
        if (blendingPct    > 100) blendingPct    = 100;
        if (dilutionPct    > 95)  dilutionPct    = 95;
        if (persistencePct > 95)  persistencePct = 95;
        if (minPressurePct > 95)  minPressurePct = 95;
        if (blendingPct    < -1)  blendingPct    = -1;
        if (dilutionPct    < -1)  dilutionPct    = -1;
        if (persistencePct < -1)  persistencePct = -1;
        if (minPressurePct < -1)  minPressurePct = -1;
        auto clampTri = [](int8_t& v) noexcept { if (v < -1) v = -1; else if (v > 1) v = 1; };
        clampTri(softOpaqueCap);
        clampTri(keepOpacity);
        clampTri(pressureBlend);
        clampTri(pressureDilute);
    }
};

// Persistent SubTool-UUID -> SubToolParams side-table (zero .sut mutation).
// Format: "uuid1:B:D:P[:MinP[:SoftCap[:KeepOp[:PBlend[:PDilute]]]]]"
struct SubToolParamStore {
    std::map<std::wstring, SubToolParams> entries;

    bool TryGet(const std::wstring& key, SubToolParams& out) const {
        if (key.empty()) return false;
        auto it = entries.find(key);
        if (it == entries.end()) return false;
        out = it->second;
        return true;
    }

    bool Set(const std::wstring& key, SubToolParams p) {
        if (!IsValidSubToolKey(key)) return false;
        p.ClampValid();
        if (p.IsAllDefault()) {
            return entries.erase(key) > 0;
        }
        auto it = entries.find(key);
        if (it != entries.end()) {
            it->second = p;
            return true;
        }
        if (entries.size() >= kMaxStoredModes) {
            entries.erase(entries.begin());
        }
        entries.emplace(key, p);
        return true;
    }

    bool Empty() const noexcept { return entries.empty(); }
    void Clear() noexcept { entries.clear(); }

    std::wstring Serialize() const {
        std::wstring out;
        bool first = true;
        for (const auto& kv : entries) {
            if (kv.second.IsAllDefault() || !IsValidSubToolKey(kv.first)) continue;
            if (!first) out.push_back(L',');
            first = false;
            const auto& p = kv.second;
            out.append(kv.first);
            out.push_back(L':'); out.append(std::to_wstring(int(p.blendingPct)));
            out.push_back(L':'); out.append(std::to_wstring(int(p.dilutionPct)));
            out.push_back(L':'); out.append(std::to_wstring(int(p.persistencePct)));
            out.push_back(L':'); out.append(std::to_wstring(int(p.minPressurePct)));
            out.push_back(L':'); out.append(std::to_wstring(int(p.softOpaqueCap)));
            out.push_back(L':'); out.append(std::to_wstring(int(p.keepOpacity)));
            out.push_back(L':'); out.append(std::to_wstring(int(p.pressureBlend)));
            out.push_back(L':'); out.append(std::to_wstring(int(p.pressureDilute)));
        }
        return out;
    }

    void Deserialize(const std::wstring& text) {
        entries.clear();
        auto parseInt = [](const std::wstring& s, int fallback) noexcept -> int {
            if (s.empty()) return fallback;
            int sign = 1;
            size_t i = 0;
            if (s[0] == L'-') { sign = -1; i = 1; }
            else if (s[0] == L'+') { i = 1; }
            if (i >= s.size()) return fallback;
            int val = 0;
            for (; i < s.size(); ++i) {
                if (s[i] < L'0' || s[i] > L'9') return fallback;
                val = val * 10 + int(s[i] - L'0');
                if (val > 1000) return fallback;
            }
            return sign * val;
        };
        size_t pos = 0;
        while (pos < text.size() && entries.size() < kMaxStoredModes) {
            size_t comma = text.find(L',', pos);
            if (comma == std::wstring::npos) comma = text.size();
            const std::wstring item = text.substr(pos, comma - pos);
            pos = (comma < text.size()) ? (comma + 1) : text.size();
            const size_t c0 = item.find(L':');
            if (c0 == std::wstring::npos || c0 == 0) continue;
            const std::wstring key = item.substr(0, c0);
            if (!IsValidSubToolKey(key)) continue;
            int vals[8] = {-1, -1, -1, -1, -1, -1, -1, -1};
            size_t cur = c0 + 1;
            int idx = 0;
            while (cur <= item.size() && idx < 8) {
                size_t next = item.find(L':', cur);
                if (next == std::wstring::npos) next = item.size();
                vals[idx++] = parseInt(item.substr(cur, next - cur), -1);
                if (next >= item.size()) break;
                cur = next + 1;
            }
            SubToolParams p{};
            p.blendingPct    = static_cast<int16_t>(vals[0]);
            p.dilutionPct    = static_cast<int16_t>(vals[1]);
            p.persistencePct = static_cast<int16_t>(vals[2]);
            p.minPressurePct = static_cast<int16_t>(vals[3]);
            p.softOpaqueCap  = static_cast<int8_t>(vals[4]);
            p.keepOpacity    = static_cast<int8_t>(vals[5]);
            p.pressureBlend  = static_cast<int8_t>(vals[6]);
            p.pressureDilute = static_cast<int8_t>(vals[7]);
            p.ClampValid();
            if (!p.IsAllDefault()) {
                entries[key] = p;
            }
        }
    }
};

// Persistent SubTool-UUID -> bool side-table for "通常化透明像素" (zero .sut mutation).
struct BoolStore {
    std::map<std::wstring, bool> entries;

    bool Get(const std::wstring& key) const {
        if (key.empty()) return false;
        auto it = entries.find(key);
        return (it != entries.end()) && it->second;
    }

    bool Set(const std::wstring& key, bool on) {
        if (!IsValidSubToolKey(key)) return false;
        if (!on) {
            return entries.erase(key) > 0;
        }
        auto it = entries.find(key);
        if (it != entries.end()) {
            if (it->second) return false;
            it->second = true;
            return true;
        }
        if (entries.size() >= kMaxStoredModes) {
            entries.erase(entries.begin());
        }
        entries.emplace(key, true);
        return true;
    }

    bool Empty() const noexcept { return entries.empty(); }
    void Clear() noexcept { entries.clear(); }

    // Format: "uuid1,uuid2"
    std::wstring Serialize() const {
        std::wstring out;
        bool first = true;
        for (const auto& kv : entries) {
            if (!kv.second || !IsValidSubToolKey(kv.first)) continue;
            if (!first) out.push_back(L',');
            first = false;
            out.append(kv.first);
        }
        return out;
    }

    void Deserialize(const std::wstring& text) {
        entries.clear();
        size_t pos = 0;
        while (pos < text.size() && entries.size() < kMaxStoredModes) {
            size_t comma = text.find(L',', pos);
            if (comma == std::wstring::npos) comma = text.size();
            if (comma > pos) {
                std::wstring key = text.substr(pos, comma - pos);
                if (IsValidSubToolKey(key)) {
                    entries[key] = true;
                }
            }
            pos = (comma < text.size()) ? (comma + 1) : text.size();
        }
    }
};

// ============================================================================
// ColorMix Contour Defocus ("轮廓散焦") exact radial falloff math, persistence & ABI
// Radial defocus & spacing curve parameters (piecewise-cubic falloff LUT).
// ============================================================================
inline constexpr uint32_t kDefocusFlagEnabled           = 1u << 0; // Active subtool has "轮廓散焦" checked (overriding CSP 硬度)
inline constexpr uint32_t kDefocusFlagApplyToMaterial   = 1u << 1; // Active subtool has "应用到素材笔尖" checked
inline constexpr uint32_t kDefocusFlagIsMaterialTip     = 1u << 2; // Active subtool uses BrushUsePatternImage (0x0431) != 0
inline constexpr uint32_t kDefocusFlagHasNativeHardness = 1u << 3; // Bits [15:8] carry native CSP softness (100 - 硬度) in 0..100
inline constexpr uint32_t kDefocusNativeSoftShift       = 8u;
inline constexpr uint32_t kDefocusNativeSoftMask        = 0xFF00u;
inline constexpr uint32_t kDefocusSpacingQ15Shift       = 16u;     // Bits [31:16] optionally carry effective stroke spacing in Q15 (0 = unset)
inline constexpr uint32_t kDefocusSpacingQ15Mask        = 0xFFFF0000u;

struct ColorMixDefocusStateV1 {
    uint32_t structSize  = sizeof(ColorMixDefocusStateV1);
    uint32_t version     = 1u;
    uint32_t flags       = 0u; // kDefocusFlag* | [15:8]=nativeSoftness | [31:16]=effectiveSpacingQ15 (0 = unset)
    uint32_t defocusPct  = 0u; // 0..100 (exact ColorMix stops: 0, 8, 25, 50, 100; non-zero only when Enabled)
};
static_assert(sizeof(ColorMixDefocusStateV1) == 16u, "ColorMixDefocusStateV1 ABI size");

inline uint32_t PackColorMixNativeSoftnessFlags(
    uint32_t baseFlags, bool hasNativeHardness, int32_t nativeHardnessPct) noexcept
{
    uint32_t out = baseFlags & ~(kDefocusFlagHasNativeHardness | kDefocusNativeSoftMask);
    if (!hasNativeHardness) return out;
    const int32_t clampedH = (nativeHardnessPct < 0) ? 0 : ((nativeHardnessPct > 100) ? 100 : nativeHardnessPct);
    const uint32_t softPct = static_cast<uint32_t>(100 - clampedH);
    return out | kDefocusFlagHasNativeHardness | ((softPct & 0xFFu) << kDefocusNativeSoftShift);
}

inline uint32_t PackColorMixDefocusSpacingFlags(uint32_t baseFlags, double effectiveSpacingD) noexcept {
    uint32_t out = baseFlags & ~kDefocusSpacingQ15Mask;
    if (!(effectiveSpacingD > 0.0) || !std::isfinite(effectiveSpacingD)) return out;
    const double clamped = (effectiveSpacingD > 1.0) ? 1.0 : effectiveSpacingD;
    uint32_t q15 = static_cast<uint32_t>(clamped * 32768.0 + 0.5);
    if (q15 == 0u) q15 = 1u;
    if (q15 > 32768u) q15 = 32768u;
    return out | ((q15 & 0xFFFFu) << kDefocusSpacingQ15Shift);
}

inline double ExtractColorMixDefocusSpacingD(const ColorMixDefocusStateV1& ds) noexcept {
    const uint32_t q15 = (ds.flags & kDefocusSpacingQ15Mask) >> kDefocusSpacingQ15Shift;
    if (q15 == 0u) return 0.0;
    return static_cast<double>((q15 > 32768u) ? 32768u : q15) * (1.0 / 32768.0);
}

// Extracts effective Contour Defocus mixing softness s in [0, 1] STRICTLY when "轮廓散焦" is checked:
//   - Contour Defocus OFF (native CSP 硬度 active):      -1.0 (native 硬度 stays 100% untouched!)
//   - Contour Defocus ON + Circle tip:                   defocusPct / 100
//   - Contour Defocus ON + Material tip + ApplyMat ON:   defocusPct / 100
//   - Contour Defocus ON + Material tip + ApplyMat OFF:  -1.0 (material tip not defocused -> untouched!)
inline float ExtractColorMixMixSoftness01(const ColorMixDefocusStateV1& ds) noexcept {
    if ((ds.flags & kDefocusFlagEnabled) == 0u) return -1.0f;
    const bool isMatTip = (ds.flags & kDefocusFlagIsMaterialTip) != 0u;
    const bool applyMat = (ds.flags & kDefocusFlagApplyToMaterial) != 0u;
    if (isMatTip && !applyMat) return -1.0f;
    const uint32_t pct = (ds.defocusPct > 100u) ? 100u : ds.defocusPct;
    return Clamp01(static_cast<float>(pct) * 0.01f);
}

// Micro-Glaze per-dab alpha normalization eligibility (STRICTLY gated on "轮廓散焦" checked!):
//   - Contour Defocus OFF (native CSP 硬度):       ALWAYS false (native 硬度 100% untouched!).
//   - Contour Defocus ON + Circle / Elliptical tip: true.
//   - Contour Defocus ON + Material tip:            true ONLY when "应用到素材笔尖" is checked & defocusPct > 0.
inline bool ShouldApplyColorMixMicroGlaze(const ColorMixDefocusStateV1& ds) noexcept {
    if ((ds.flags & kDefocusFlagEnabled) == 0u) return false;
    const bool isMatTip = (ds.flags & kDefocusFlagIsMaterialTip) != 0u;
    if (!isMatTip) return true;
    const bool applyMat = (ds.flags & kDefocusFlagApplyToMaterial) != 0u;
    return applyMat && (ds.defocusPct > 0u);
}

// Auto-densified ColorMix spacing eligibility (identical strict gating as Micro-Glaze so dense spacing
// and per-dab Micro-Glaze normalization are always mathematically paired!).
inline bool ShouldApplyColorMixDefocusSpacing(const ColorMixDefocusStateV1& ds) noexcept {
    return ShouldApplyColorMixMicroGlaze(ds);
}

// Exact bristle-carry model 5-stop brush dab spacing (fraction of brush diameter D) by defocus softness s in [0, 1]:
//   s=0.00 -> 3/128 (2.34375% D), s=0.08 -> 4/128 (3.125% D), s=0.25 -> 6/128 (4.6875% D),
//   s=0.50 -> 7/96  (7.29167% D), s=1.00 -> 16/128 (12.5% D).
inline double ComputeColorMixDefocusSpacingD(float defocusSoftness01) noexcept {
    static constexpr double kStopsS[5]  = { 0.00, 0.08, 0.25, 0.50, 1.00 };
    static constexpr double kStopsSp[5] = {
        3.0 / 128.0, 4.0 / 128.0, 6.0 / 128.0, 7.0 / 96.0, 16.0 / 128.0
    };
    const double s = static_cast<double>(Clamp01(defocusSoftness01));
    if (s <= kStopsS[0]) return kStopsSp[0];
    if (s >= kStopsS[4]) return kStopsSp[4];
    for (int i = 0; i < 4; ++i) {
        if (s <= kStopsS[i + 1]) {
            const double t = (s - kStopsS[i]) / (kStopsS[i + 1] - kStopsS[i]);
            return kStopsSp[i] + t * (kStopsSp[i + 1] - kStopsSp[i]);
        }
    }
    return kStopsSp[4];
}

// Exact CSP 5.2.1 @ 0x0241f080 Auto spacing fraction for BrushIntervalType (1=Wide, 2=Normal, 3=Narrow).
inline double ComputeCspAutoSpacingD(int32_t intervalType, double hardness01) noexcept {
    const double base = (intervalType == 1) ? 0.12 : ((intervalType == 3) ? 0.04 : 0.08);
    const double hClamped = (hardness01 < 0.2) ? 0.2 : ((hardness01 > 1.0) ? 1.0 : hardness01);
    return base * (3.5 - 2.5 * hClamped);
}

// Evaluates effective stroke dab spacing (fraction of D) when Contour Defocus is active in Vivid/Deep mode:
//   - Returns effective spacing D (used to seed Dab-0 Micro-Glaze accurately with zero start-circle cliff!).
//   - Sets outOverrideToFixed=true and outNewFrac=colorMixSp ONLY when ShouldApplyColorMixDefocusSpacing(ds) is true,
//     intervalType is Fixed(0) or Auto Wide/Normal/Narrow(1..3), and colorMixSp < userSpacingD (never coarsens!).
inline double ComputeColorMixEffectiveStrokeSpacingD(
    int32_t intervalType, double intervalFrac, double hardness01,
    const ColorMixDefocusStateV1& ds,
    bool& outOverrideToFixed, double& outNewFrac) noexcept
{
    outOverrideToFixed = false;
    outNewFrac = intervalFrac;
    double userSp = 0.0;
    if (intervalType == 0) {
        if (std::isfinite(intervalFrac) && intervalFrac > 0.0) {
            userSp = intervalFrac;
        }
    } else if (intervalType == 1 || intervalType == 2 || intervalType == 3) {
        userSp = ComputeCspAutoSpacingD(intervalType, hardness01);
    } else {
        // Special spray/dot interval modes (4, 5, etc.): never override!
        return 0.0;
    }
    if (!ShouldApplyColorMixDefocusSpacing(ds)) {
        return userSp;
    }
    const float mixSoft = ExtractColorMixMixSoftness01(ds);
    if (mixSoft < 0.0f) return userSp;
    const double colorMixSp = ComputeColorMixDefocusSpacingD(mixSoft);
    if (userSp <= 0.0 || colorMixSp < userSp) {
        outOverrideToFixed = true;
        outNewFrac = colorMixSp;
        return colorMixSp;
    }
    return userSp;
}

// Exact ColorMix inner-core ratio r_in / r_out = (1 - s) / (1 + 0.5*s) matching bristle-carry model:
//   s=0.00 -> 1.0000, s=0.08 -> 0.8846, s=0.25 -> 0.6667, s=0.50 -> 0.4000, s=1.00 -> 0.0000.
inline double ComputeColorMixDefocusInnerRatio(double s) noexcept {
    if (s <= 0.0) return 1.0;
    if (s >= 1.0) return 0.0;
    return (1.0 - s) / (1.0 + 0.5 * s);
}

// Exact ColorMix defocus row 10 cubicA LUT for full-density brush (11 entries over s in [0, 1]).
inline double ComputeColorMixDefocusCubicA(double s) noexcept {
    static constexpr double kLut[11] = {
        0.810, 0.832, 0.850, 0.862, 0.871, 0.880, 0.891, 0.900, 0.904, 0.903, 0.900
    };
    const double sc = (s <= 0.0) ? 0.0 : ((s >= 1.0) ? 1.0 : s);
    const double x = sc * 10.0;
    const int i0 = static_cast<int>(x);
    if (i0 >= 10) return kLut[10];
    const double frac = x - double(i0);
    return kLut[i0] + (kLut[i0 + 1] - kLut[i0]) * frac;
}

// Exact ColorMix radial defocus alpha in [0, 1] for normalized radius rNorm in [0, +inf) and defocusPct in [0..100]:
//   u = clamp(1 - (rNorm - r_in) / (1 - r_in), 0, 1)
//   f(u) = lerp(u + a*(u^3 - u), (u^2*(3 - 2*u))^2, w)
// Guarantees peak center alpha = 1.0 at rNorm = 0 for all defocusPct (unlike CSP H=1 which drops to 0.901!).
inline double ComputeColorMixDefocusAlpha(double rNorm, uint32_t defocusPct) noexcept {
    if (rNorm >= 1.0) return 0.0;
    if (defocusPct == 0u) return 1.0;
    const double s = (defocusPct >= 100u) ? 1.0 : (double(defocusPct) * 0.01);
    const double rIn = ComputeColorMixDefocusInnerRatio(s);
    if (rNorm <= rIn) return 1.0;
    const double span = 1.0 - rIn;
    if (span <= 1e-9) return 0.0;
    double u = 1.0 - (rNorm - rIn) / span;
    if (u <= 0.0) return 0.0;
    if (u >= 1.0) return 1.0;
    const double a = ComputeColorMixDefocusCubicA(s);
    const double fCubic = u + a * (u * u * u - u);
    const double sm = u * u * (3.0 - 2.0 * u);
    const double fSmooth2 = sm * sm;
    const double w = (s >= 0.12) ? 1.0 : (s / 0.12);
    const double out = fCubic + (fSmooth2 - fCubic) * w;
    return (out <= 0.0) ? 0.0 : ((out >= 1.0) ? 1.0 : out);
}

inline uint32_t ComputeColorMixDefocusQ15(double rNorm, uint32_t defocusPct) noexcept {
    const double a = ComputeColorMixDefocusAlpha(rNorm, defocusPct);
    const int q = static_cast<int>(a * 32768.0 + 0.5);
    return (q <= 0) ? 0u : ((q >= 32768) ? 32768u : static_cast<uint32_t>(q));
}

// Exact bristle-carry model centerline per-dab alpha normalization solver:
// Solves 1 - prod_{|2*k*stepD| < 1} (1 - a_dab * profile(2*|k|*stepD, s)) = 0.995
// so dense continuous strokes smoothly reach 99.5% along the centerline while each individual
// dab deposits thin glazing layers (eliminating coin rings & soft-rim alpha bloating!).
// Returns 1.0 for sparse steps / single dots (stepD >= 0.50 D).
inline float ComputeColorMixMicroGlazeAlpha(float defocusSoftness01, double stepD) noexcept {
    if (stepD >= 0.50) return 1.0f;
    const double h = (stepD < 0.015) ? 0.015 : stepD;
    const int maxK = static_cast<int>(std::floor(0.499999 / h));
    if (maxK <= 0) return 1.0f;
    const double s = static_cast<double>(Clamp01(defocusSoftness01));
    double w[34]{};
    int nW = 0;
    for (int k = 1; k <= maxK && nW < 34; ++k) {
        const double rNorm = 2.0 * double(k) * h;
        double p = 1.0;
        if (s > 0.0) {
            const double rIn = ComputeColorMixDefocusInnerRatio(s);
            if (rNorm > rIn) {
                const double span = 1.0 - rIn;
                const double u = (span > 1e-9) ? (1.0 - (rNorm - rIn) / span) : 0.0;
                if (u <= 0.0) {
                    p = 0.0;
                } else if (u < 1.0) {
                    const double a = ComputeColorMixDefocusCubicA(s);
                    const double fCubic = u + a * (u * u * u - u);
                    const double sm = u * u * (3.0 - 2.0 * u);
                    const double fSm2 = sm * sm;
                    const double blendW = (s >= 0.12) ? 1.0 : (s / 0.12);
                    p = fCubic + (fSm2 - fCubic) * blendW;
                    if (p < 0.0) p = 0.0;
                    if (p > 1.0) p = 1.0;
                }
            }
        }
        if (p > 1e-4) w[nW++] = p;
    }
    if (nW == 0) return 1.0f;
    constexpr double kTarget = 0.995;
    double lo = 0.0, hi = 1.0;
    for (int iter = 0; iter < 18; ++iter) {
        const double mid = 0.5 * (lo + hi);
        double surv = 1.0 - mid;
        for (int i = 0; i < nW; ++i) {
            const double f = 1.0 - mid * w[i];
            surv *= (f * f);
        }
        if ((1.0 - surv) < kTarget) lo = mid;
        else hi = mid;
    }
    return Clamp01(static_cast<float>(0.5 * (lo + hi)));
}

// Non-destructive Q15 per-dab coverage multiplier for CSP WetM2 (respects low 笔刷浓度 inkF):
//   - inkDensity01 == 1.0: exact ColorMix micro-glaze a_dab in Q15.
//   - inkDensity01 <= a_dab (low-flow glazing/airbrush): returns 32768u (1.0, zero dimming!).
//   - Floor at 2048u (~6.25%) to prevent Q15 integer rounding stalls on extreme spacing.
inline uint32_t ComputeColorMixMicroGlazeScaleQ15(
    float defocusSoftness01, double stepD, float inkDensity01) noexcept
{
    if (stepD >= 0.50 || inkDensity01 <= 1e-4f) return 32768u;
    const float aSol = ComputeColorMixMicroGlazeAlpha(defocusSoftness01, stepD);
    if (aSol >= inkDensity01) return 32768u;
    const float scale = Clamp01(aSol / inkDensity01);
    const uint32_t q15 = FloatToU15(scale);
    if (q15 < 2048u) return 2048u;
    return (q15 > 32768u) ? 32768u : q15;
}

// Synthetic hardness scalar passed to CSP's SetStrokeConfig / SoftCircleBuild when 轮廓散焦 is enabled:
//   - defocusPct == 0 -> 1.0 (forces crisp 1px AA hard circle matching ColorMix tier 5 s=0.0, overriding native 硬度!)
//   - defocusPct 1..100 -> strictly in (0, 1) and disjoint from all native CSP 0.01*k steps so SoftCircleBuild's
//     1e-8 cache check ALWAYS rebuilds on every slider change or 硬度<->轮廓散焦 switch!
inline double EncodeColorMixSyntheticHardness(uint32_t defocusPct) noexcept {
    if (defocusPct == 0u) return 1.0;
    const uint32_t clamped = (defocusPct > 100u) ? 100u : defocusPct;
    return double(100u - clamped) * 0.01 + 0.0037;
}

// Exact drop-in fill for CSP SoftCircleMask's 16-bit Q15 quadrant LUT (modeFlag == 0, maskObj + 0x08).
inline void FillColorMixSoftCircleLut16(uint16_t* lut, int32_t dim, uint32_t defocusPct) noexcept {
    if (!lut || dim <= 0) return;
    const double invDim2 = 1.0 / (double(dim) * double(dim));
    for (int32_t y = 0; y < dim; ++y) {
        const double y2 = double(y) * double(y);
        uint16_t* row = lut + size_t(y) * size_t(dim);
        for (int32_t x = 0; x < dim; ++x) {
            const double r2 = (double(x) * double(x) + y2) * invDim2;
            if (r2 >= 1.0) {
                row[x] = 0u;
            } else {
                const double r = std::sqrt(r2);
                row[x] = static_cast<uint16_t>(ComputeColorMixDefocusQ15(r, defocusPct));
            }
        }
    }
}

// Exact drop-in fill for CSP SoftCircleMask's 32-bit quadrant LUT (modeFlag != 0, maskObj + 0x28).
// Binary-verified on CSP 5.2.1 SoftCircleBuild (0x27d821c..0x27d830b) & all 9/9 LookupLut32 (0x27d7f70)
// callers (including WetM2 soft-circle row kernel 0x27adae0) + GPU VramAccWetM2 tipMode=3: callers compute
// (lut32 * cov) >> 15 and clamp to 32768 without normalizing by lut32[0]. Because ComputeColorMixDefocusQ15
// already embeds the [0, rIn] solid core plateau and smooth [rIn, 1] falloff in [0..32768], write it directly
// (never multiply by 1/(1 - rIn), which double-amplified edges up to 100x and risked 16-bit newA overflow).
inline void FillColorMixSoftCircleLut32(uint32_t* lut, int32_t dim, uint32_t defocusPct) noexcept {
    if (!lut || dim <= 0) return;
    const double invDim2 = 1.0 / (double(dim) * double(dim));
    for (int32_t y = 0; y < dim; ++y) {
        const double y2 = double(y) * double(y);
        uint32_t* row = lut + size_t(y) * size_t(dim);
        for (int32_t x = 0; x < dim; ++x) {
            const double r2 = (double(x) * double(x) + y2) * invDim2;
            if (r2 >= 1.0) {
                row[x] = 0u;
            } else {
                const double r = std::sqrt(r2);
                row[x] = ComputeColorMixDefocusQ15(r, defocusPct);
            }
        }
    }
}

// Radial ColorMix defocus envelope for BrushLab packed Material tip pixels (all 3 formats store straight alpha in bits [7:0]).
inline void ApplyColorMixRadialDefocusToTipPixels(
    uint32_t* pixels, int32_t w, int32_t h, uint32_t defocusPct) noexcept
{
    if (!pixels || w <= 0 || h <= 0 || defocusPct == 0u) return;
    const uint32_t pct = (defocusPct > 100u) ? 100u : defocusPct;
    const double invHalfW = 2.0 / double(w);
    const double invHalfH = 2.0 / double(h);
    for (int32_t y = 0; y < h; ++y) {
        const double ny = (double(y) + 0.5) * invHalfH - 1.0;
        const double ny2 = ny * ny;
        uint32_t* row = pixels + size_t(y) * size_t(w);
        for (int32_t x = 0; x < w; ++x) {
            const uint32_t px = row[x];
            const uint32_t a = px & 0xFFu;
            if (a == 0u) continue;
            const double nx = (double(x) + 0.5) * invHalfW - 1.0;
            const double r2 = nx * nx + ny2;
            if (r2 >= 1.0) {
                row[x] = px & ~0xFFu;
            } else {
                const uint32_t w15 = ComputeColorMixDefocusQ15(std::sqrt(r2), pct);
                const uint32_t newA = (a * w15 + 16384u) >> 15;
                row[x] = (px & ~0xFFu) | (newA & 0xFFu);
            }
        }
    }
}

// Per-SubTool persistent "轮廓散焦" side-table config (zero .sut mutation).
struct DefocusConfig {
    bool    enabled         = false; // Leading CheckBox on "轮廓散焦" (false = native CSP 硬度 active)
    uint8_t defocusPct      = 25u;   // 1..100 (default 25 = medium-soft; min=1 matches native 硬度 1..100)
    bool    applyToMaterial = false; // "应用到素材笔尖" checkbox
    bool    indicatorMode   = false; // false = CSP native slider, true = 5-stop indicator (right-click toggle)
    uint8_t stops[5]        = { 1u, 8u, 25u, 50u, 100u }; // 5-stop indicator presets (editable via native "指示器设置...")

    bool HasDefaultStops() const noexcept {
        return stops[0] == 1u && stops[1] == 8u && stops[2] == 25u && stops[3] == 50u && stops[4] == 100u;
    }
    void ResetDefaultStops() noexcept {
        stops[0] = 1u; stops[1] = 8u; stops[2] = 25u; stops[3] = 50u; stops[4] = 100u;
    }
    bool IsAllDefault() const noexcept {
        return !enabled && defocusPct == 25u && !applyToMaterial && !indicatorMode && HasDefaultStops();
    }
    void ClampValid() noexcept {
        if (defocusPct < kDefocusMinPct) defocusPct = kDefocusMinPct;
        if (defocusPct > kDefocusMaxPct) defocusPct = kDefocusMaxPct;
        for (int i = 0; i < 5; ++i) {
            if (stops[i] < kDefocusMinPct) stops[i] = kDefocusMinPct;
            if (stops[i] > kDefocusMaxPct) stops[i] = kDefocusMaxPct;
        }
    }
};

struct DefocusStore {
    std::map<std::wstring, DefocusConfig> entries;

    DefocusConfig Get(const std::wstring& key) const {
        if (key.empty()) return DefocusConfig{};
        auto it = entries.find(key);
        return (it != entries.end()) ? it->second : DefocusConfig{};
    }

    bool Set(const std::wstring& key, DefocusConfig cfg) {
        if (!IsValidSubToolKey(key)) return false;
        cfg.ClampValid();
        if (cfg.IsAllDefault()) {
            return entries.erase(key) > 0;
        }
        auto it = entries.find(key);
        if (it != entries.end()) {
            it->second = cfg;
            return true;
        }
        if (entries.size() >= kMaxStoredModes) {
            entries.erase(entries.begin());
        }
        entries.emplace(key, cfg);
        return true;
    }

    bool Empty() const noexcept { return entries.empty(); }
    void Clear() noexcept { entries.clear(); }

    // Format: "uuid:en:pct:mat:ind" (or "uuid:en:pct:mat:ind:s0-s1-s2-s3-s4" when custom stops differ from ColorMix default)
    std::wstring Serialize() const {
        std::wstring out;
        bool first = true;
        for (const auto& kv : entries) {
            if (kv.second.IsAllDefault() || !IsValidSubToolKey(kv.first)) continue;
            if (!first) out.push_back(L',');
            first = false;
            const auto& c = kv.second;
            out.append(kv.first);
            out.push_back(L':'); out.push_back(c.enabled ? L'1' : L'0');
            out.push_back(L':'); out.append(std::to_wstring(unsigned(c.defocusPct)));
            out.push_back(L':'); out.push_back(c.applyToMaterial ? L'1' : L'0');
            out.push_back(L':'); out.push_back(c.indicatorMode ? L'1' : L'0');
            if (!c.HasDefaultStops()) {
                out.push_back(L':');
                for (int i = 0; i < 5; ++i) {
                    if (i > 0) out.push_back(L'-');
                    out.append(std::to_wstring(unsigned(c.stops[i])));
                }
            }
        }
        return out;
    }

    void Deserialize(const std::wstring& text) {
        entries.clear();
        auto parseUint = [](const std::wstring& s, uint32_t fallback) noexcept -> uint32_t {
            if (s.empty()) return fallback;
            uint32_t v = 0u;
            for (wchar_t ch : s) {
                if (ch < L'0' || ch > L'9') return fallback;
                v = v * 10u + uint32_t(ch - L'0');
                if (v > 1000u) return fallback;
            }
            return v;
        };
        size_t pos = 0;
        while (pos < text.size() && entries.size() < kMaxStoredModes) {
            size_t comma = text.find(L',', pos);
            if (comma == std::wstring::npos) comma = text.size();
            const std::wstring item = text.substr(pos, comma - pos);
            pos = (comma < text.size()) ? (comma + 1) : text.size();
            const size_t c0 = item.find(L':');
            if (c0 == std::wstring::npos || c0 == 0) continue;
            const std::wstring key = item.substr(0, c0);
            if (!IsValidSubToolKey(key)) continue;
            uint32_t vals[4] = { 0u, 25u, 0u, 0u };
            std::wstring stopsToken;
            size_t cur = c0 + 1;
            int idx = 0;
            while (cur <= item.size() && idx < 5) {
                size_t next = item.find(L':', cur);
                if (next == std::wstring::npos) next = item.size();
                const std::wstring tok = item.substr(cur, next - cur);
                if (idx < 4) vals[idx] = parseUint(tok, vals[idx]);
                else stopsToken = tok;
                ++idx;
                if (next >= item.size()) break;
                cur = next + 1;
            }
            DefocusConfig c{};
            c.enabled         = (vals[0] != 0u);
            c.defocusPct      = static_cast<uint8_t>((vals[1] > 100u) ? 100u : vals[1]);
            c.applyToMaterial = (vals[2] != 0u);
            c.indicatorMode   = (vals[3] != 0u);
            if (!stopsToken.empty()) {
                size_t sp = 0;
                int si = 0;
                while (sp <= stopsToken.size() && si < 5) {
                    size_t dash = stopsToken.find(L'-', sp);
                    if (dash == std::wstring::npos) dash = stopsToken.size();
                    const uint32_t sv = parseUint(stopsToken.substr(sp, dash - sp), c.stops[si]);
                    c.stops[si] = static_cast<uint8_t>((sv > 100u) ? 100u : sv);
                    ++si;
                    if (dash >= stopsToken.size()) break;
                    sp = dash + 1;
                }
            }
            c.ClampValid();
            if (!c.IsAllDefault()) {
                entries[key] = c;
            }
        }
    }
};

} // namespace ColorMixMath
