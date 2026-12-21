#pragma once
#include "UiLanguage.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <vector>

// Pure logic, math, layout, configuration, and state-machine header for the
// Quick-Access Brush-Size Modifier HUD (channelB.brushSizeHud).
// Zero Win32 HWND or host-memory dependencies so every algorithm can be
// exhaustively verified in standalone unit tests.
namespace BrushSizeHudMath {

enum class ItemId : uint8_t {
    BrushSize     = 0,  // 0x03e8 (fallback 0x2080) SLength: px 0.2..600 / mm 0.2..100
    Opacity       = 1,  // 0x000a int:    1..100 (%)
    Flow          = 2,  // 0x03fc int:    1..100 (%)
    Hardness      = 3,  // 0x0406 int:    1..100 (%)
    Stabilization = 4,  // 0x047f int:    0..100 (+ 0x047e uint enable)
    AntiAlias     = 5,  // 0x0014 int:    0..3 (None / Weak / Middle / Strong)
    Thickness     = 6,  // 0x041a int:    1..1000 (100 = 1:1 center)
    Rotation      = 7,  // 0x0424 double: 0..360 deg
    MixColor      = 8,  // 0x0439 int:    0..100 (%) [gated on 0x043e BrushUseWaterColor]
    MixAlpha      = 9,  // 0x043b int:    0..100 (%) [gated on 0x043e BrushUseWaterColor]
    ColorStretch  = 10, // 0x043d int:    0..100 (%) [gated on 0x043e BrushUseWaterColor]
    Count         = 11
};

inline constexpr size_t kItemCount = static_cast<size_t>(ItemId::Count);

inline constexpr uint32_t ItemBit(ItemId id) noexcept {
    return 1u << static_cast<uint32_t>(id);
}

inline constexpr uint32_t kAllItemsMask = (1u << kItemCount) - 1u;

// Default high-frequency 5-item set (core drawing trio + hardness + stabilization).
inline constexpr uint32_t kDefaultItemMask =
    ItemBit(ItemId::BrushSize) |
    ItemBit(ItemId::Opacity) |
    ItemBit(ItemId::Flow) |
    ItemBit(ItemId::Hardness) |
    ItemBit(ItemId::Stabilization);

// Native CSP SubTool property IDs (stable serialization IDs across CSP 5.1.0 / 5.1.5 / 5.2.0 / UDM 4.0.5).
inline constexpr int32_t kPropOpacity            = 0x000a; // 10   int
inline constexpr int32_t kPropAntiAlias          = 0x0014; // 20   int (0..3)
inline constexpr int32_t kPropBrushSize          = 0x03e8; // 1000 SLength
inline constexpr int32_t kPropBrushSizeAlt       = 0x2080; // 8320 SLength (Liquify / special)
inline constexpr int32_t kPropBrushFlow          = 0x03fc; // 1020 int
inline constexpr int32_t kPropBrushHardness      = 0x0406; // 1030 int
inline constexpr int32_t kPropBrushThickness     = 0x041a; // 1050 int
inline constexpr int32_t kPropBrushRotation      = 0x0424; // 1060 double
inline constexpr int32_t kPropBrushMixColor      = 0x0439; // 1081 int
inline constexpr int32_t kPropBrushMixAlpha      = 0x043b; // 1083 int
inline constexpr int32_t kPropBrushColorStretch  = 0x043d; // 1085 int
inline constexpr int32_t kPropBrushUseWaterColor = 0x043e; // 1086 uint
inline constexpr int32_t kPropBrushUseRevision   = 0x047e; // 1150 uint
inline constexpr int32_t kPropBrushRevision      = 0x047f; // 1151 int

enum class ValueKind : uint8_t {
    SLength = 0,
    Int     = 1,
    Double  = 2,
    Enum4   = 3,
};

struct ItemSpec {
    ItemId         id;
    int32_t        propId;
    int32_t        altPropId;
    ValueKind      kind;
    double         minVal;
    double         maxVal;
    double         wheelStep;
    bool           requireWaterColor;
    const wchar_t* label;
    const wchar_t* desc;
    const wchar_t* labelEn;
    const wchar_t* descEn;
};

inline constexpr ItemSpec kItemSpecs[kItemCount] = {
    { ItemId::BrushSize,     kPropBrushSize,         kPropBrushSizeAlt, ValueKind::SLength, 0.2,  600.0,  1.0,  false,
      L"画笔尺寸",   L"显示当前画笔尺寸并支持滑块微调；在浮窗外拖动仍走原生调尺寸并实时同步数值。",
      L"Brush Size", L"Shows current brush size with fine slider adjustment; dragging outside still resizes natively in sync." },
    { ItemId::Opacity,       kPropOpacity,           0,                 ValueKind::Int,     1.0,  100.0,  5.0,  false,
      L"不透明度",   L"实时调整当前子工具的不透明度（1%–100%），不产生历史记录。",
      L"Opacity",    L"Adjusts the active sub tool opacity (1%–100%) in real time without adding undo entries." },
    { ItemId::Flow,          kPropBrushFlow,         0,                 ValueKind::Int,     1.0,  100.0,  5.0,  false,
      L"画笔浓度",   L"实时调整当前笔刷的画笔浓度 / 流量（1%–100%）。",
      L"Density",    L"Adjusts brush density / flow (1%–100%) in real time." },
    { ItemId::Hardness,      kPropBrushHardness,     0,                 ValueKind::Int,     1.0,  100.0,  5.0,  false,
      L"硬度",       L"实时调整圆形笔尖的边缘硬度（1%–100%）；不支持硬度的笔刷自动隐藏。",
      L"Hardness",   L"Adjusts round tip edge hardness (1%–100%); hidden automatically for brushes without hardness." },
    { ItemId::Stabilization, kPropBrushRevision,     0,                 ValueKind::Int,     0.0,  100.0,  2.0,  false,
      L"抖动修正",   L"实时调整防抖强度（0–100）；调至大于 0 时自动开启抖动修正。",
      L"Stabilize",  L"Adjusts stroke stabilization (0–100); automatically enables stabilization above 0." },
    { ItemId::AntiAlias,     kPropAntiAlias,         0,                 ValueKind::Enum4,   0.0,  3.0,    1.0,  false,
      L"抗锯齿",     L"四档切换当前工具的抗锯齿级别（无 / 弱 / 中 / 强）。",
      L"Anti-Alias", L"Switches the tool anti-aliasing level across 4 steps (None / Weak / Mid / Strong)." },
    { ItemId::Thickness,     kPropBrushThickness,    0,                 ValueKind::Int,     1.0,  1000.0, 5.0,  false,
      L"笔尖厚度",   L"实时调整笔尖扁平厚度（1–1000，滑块中点为标准 100）。",
      L"Thickness",  L"Adjusts brush tip thickness (1–1000; slider center is neutral 100)." },
    { ItemId::Rotation,      kPropBrushRotation,     0,                 ValueKind::Double,  0.0,  360.0,  5.0,  false,
      L"笔尖角度",   L"实时调整笔尖方向角度（0°–360°）。",
      L"Tip Angle",  L"Adjusts brush tip rotation angle (0°–360°)." },
    { ItemId::MixColor,      kPropBrushMixColor,     0,                 ValueKind::Int,     0.0,  100.0,  5.0,  true,
      L"墨水量",     L"混色笔刷的墨水量（0%–100%）；仅在开启“混色”的子工具下显示。",
      L"Paint Amt",  L"Amount of paint for color-mixing brushes (0%–100%); shown only when Color Mixing is on." },
    { ItemId::MixAlpha,      kPropBrushMixAlpha,     0,                 ValueKind::Int,     0.0,  100.0,  5.0,  true,
      L"颜料浓度",   L"混色笔刷的颜料浓度（0%–100%）；仅在开启“混色”的子工具下显示。",
      L"Paint Den",  L"Density of paint for color-mixing brushes (0%–100%); shown only when Color Mixing is on." },
    { ItemId::ColorStretch,  kPropBrushColorStretch, 0,                 ValueKind::Int,     0.0,  100.0,  5.0,  true,
      L"色彩延伸",   L"混色笔刷的色彩延伸（0%–100%）；仅在开启“混色”的子工具下显示。",
      L"Stretch",    L"Color stretch for color-mixing brushes (0%–100%); shown only when Color Mixing is on." },
};

inline constexpr const ItemSpec& SpecOf(ItemId id) noexcept {
    const size_t idx = static_cast<size_t>(id);
    return kItemSpecs[idx < kItemCount ? idx : 0];
}

inline const wchar_t* ItemLabel(ItemId id) noexcept {
    const auto& spec = SpecOf(id);
    return CspPlus::UiLanguage::IsEnglish() ? spec.labelEn : spec.label;
}

inline const wchar_t* ItemDesc(ItemId id) noexcept {
    const auto& spec = SpecOf(id);
    return CspPlus::UiLanguage::IsEnglish() ? spec.descEn : spec.desc;
}

inline constexpr int kDefaultOffsetX = 28;
inline constexpr int kDefaultOffsetY = 28;
inline constexpr int kMinOffsetPx    = -240;
inline constexpr int kMaxOffsetPx    = 240;

// Configurable modifier keys for automatic hold-to-show HUD triggering.
// 0 = modifier-key trigger disabled (shortcut / menu toggle only).
inline constexpr uint32_t kModNone            = 0u;
inline constexpr uint32_t kModCtrl            = 1u << 0;
inline constexpr uint32_t kModAlt             = 1u << 1;
inline constexpr uint32_t kModShift           = 1u << 2;
inline constexpr uint32_t kAllTriggerModsMask = kModCtrl | kModAlt | kModShift;
inline constexpr uint32_t kDefaultTriggerMods = kModCtrl | kModAlt;

inline constexpr uint32_t PackModifierBits(bool ctrlDown, bool altDown, bool shiftDown) noexcept {
    return (ctrlDown ? kModCtrl : 0u) |
           (altDown ? kModAlt : 0u) |
           (shiftDown ? kModShift : 0u);
}

// Exact match required to OPEN the HUD via modifier hold so unrelated combos
// (e.g. Ctrl+Alt when configured=Alt) never misfire. Mask 0 disables modifier trigger.
inline constexpr bool MatchesTriggerModifiers(
    uint32_t configuredMask, bool ctrlDown, bool altDown, bool shiftDown) noexcept
{
    const uint32_t req = configuredMask & kAllTriggerModsMask;
    if (req == 0u) return false;
    return PackModifierBits(ctrlDown, altDown, shiftDown) == req;
}

// Superset check to KEEP an already-open modifier HUD visible while all required
// modifiers remain held (so pressing Shift while holding Ctrl+Alt still allows
// fine wheel stepping and magnetic snap bypass).
inline constexpr bool AreTriggerModifiersHeld(
    uint32_t configuredMask, bool ctrlDown, bool altDown, bool shiftDown) noexcept
{
    const uint32_t req = configuredMask & kAllTriggerModsMask;
    if (req == 0u) return false;
    return (PackModifierBits(ctrlDown, altDown, shiftDown) & req) == req;
}

// Shift acts as fine-wheel / snap-bypass modifier only when Shift is NOT currently
// required to keep a modifier-triggered HUD open.
inline constexpr bool CanUseShiftForFineAdjust(
    bool stickySession, uint32_t configuredMask, bool shiftDown) noexcept
{
    if (!shiftDown) return false;
    if (stickySession) return true;
    return (configuredMask & kModShift) == 0u;
}

// 3x3 reference anchor grid around cursor (matching CSP "更改画布尺寸" 9-grid convention).
enum class AnchorPos : uint8_t {
    TopLeft      = 0,
    TopCenter    = 1,
    TopRight     = 2, // default
    MiddleLeft   = 3,
    Center       = 4,
    MiddleRight  = 5,
    BottomLeft   = 6,
    BottomCenter = 7,
    BottomRight  = 8,
    Count        = 9
};

inline constexpr AnchorPos kDefaultAnchor = AnchorPos::TopRight;

inline constexpr int AnchorCol(AnchorPos a) noexcept {
    const uint8_t v = static_cast<uint8_t>(a);
    return (v < static_cast<uint8_t>(AnchorPos::Count)) ? static_cast<int>(v % 3u) : 2;
}

inline constexpr int AnchorRow(AnchorPos a) noexcept {
    const uint8_t v = static_cast<uint8_t>(a);
    return (v < static_cast<uint8_t>(AnchorPos::Count)) ? static_cast<int>(v / 3u) : 0;
}

inline constexpr bool AnchorUsesOffsetX(AnchorPos a) noexcept {
    return AnchorCol(a) != 1;
}

inline constexpr bool AnchorUsesOffsetY(AnchorPos a) noexcept {
    return AnchorRow(a) != 1;
}

inline constexpr const wchar_t* kAnchorShortLabels[9] = {
    L"左上", L"正上", L"右上",
    L"正左", L"居中", L"正右",
    L"左下", L"正下", L"右下",
};

inline constexpr const wchar_t* kAnchorShortLabelsEn[9] = {
    L"TL", L"Top", L"TR",
    L"Left", L"Mid", L"Right",
    L"BL", L"Bot", L"BR",
};

inline constexpr const wchar_t* kAnchorDetailLabels[9] = {
    L"光标左上方", L"光标正上方", L"光标右上方",
    L"光标正左侧", L"光标居中",   L"光标正右侧",
    L"光标左下方", L"光标正下方", L"光标右下方",
};

inline constexpr const wchar_t* kAnchorDetailLabelsEn[9] = {
    L"Top-Left of Cursor",    L"Above Cursor",     L"Top-Right of Cursor",
    L"Left of Cursor",        L"Centered",         L"Right of Cursor",
    L"Bottom-Left of Cursor", L"Below Cursor",     L"Bottom-Right of Cursor",
};

inline constexpr const wchar_t* AnchorShortLabelForLang(AnchorPos a, bool english) noexcept {
    const uint8_t v = static_cast<uint8_t>(a);
    const auto* arr = english ? kAnchorShortLabelsEn : kAnchorShortLabels;
    return v < 9u ? arr[v] : arr[2];
}

inline constexpr const wchar_t* AnchorDetailLabelForLang(AnchorPos a, bool english) noexcept {
    const uint8_t v = static_cast<uint8_t>(a);
    const auto* arr = english ? kAnchorDetailLabelsEn : kAnchorDetailLabels;
    return v < 9u ? arr[v] : arr[2];
}

inline constexpr const wchar_t* AnchorOffsetXLabelForLang(AnchorPos a, bool english) noexcept {
    const int c = AnchorCol(a);
    if (english) return (c == 0) ? L"Left" : ((c == 2) ? L"Right" : L"Horiz");
    return (c == 0) ? L"向左" : ((c == 2) ? L"向右" : L"水平");
}

inline constexpr const wchar_t* AnchorOffsetYLabelForLang(AnchorPos a, bool english) noexcept {
    const int r = AnchorRow(a);
    if (english) return (r == 0) ? L"Up" : ((r == 2) ? L"Down" : L"Vert");
    return (r == 0) ? L"向上" : ((r == 2) ? L"向下" : L"垂直");
}

inline const wchar_t* AnchorShortLabel(AnchorPos a) noexcept {
    return AnchorShortLabelForLang(a, CspPlus::UiLanguage::IsEnglish());
}

inline const wchar_t* AnchorDetailLabel(AnchorPos a) noexcept {
    return AnchorDetailLabelForLang(a, CspPlus::UiLanguage::IsEnglish());
}

inline const wchar_t* AnchorOffsetXLabel(AnchorPos a) noexcept {
    return AnchorOffsetXLabelForLang(a, CspPlus::UiLanguage::IsEnglish());
}

inline const wchar_t* AnchorOffsetYLabel(AnchorPos a) noexcept {
    return AnchorOffsetYLabelForLang(a, CspPlus::UiLanguage::IsEnglish());
}

inline const wchar_t* AntiAliasLabel(int idx) noexcept {
    static constexpr const wchar_t* kZh[4] = { L"无", L"弱", L"中", L"强" };
    static constexpr const wchar_t* kEn[4] = { L"Off", L"Weak", L"Mid", L"High" };
    const int clamped = std::clamp(idx, 0, 3);
    return CspPlus::UiLanguage::IsEnglish() ? kEn[clamped] : kZh[clamped];
}

inline bool ParseOffsetPxText(const wchar_t* text, int& outPx) noexcept {
    if (!text) return false;
    const wchar_t* p = text;
    while (*p == L' ' || *p == L'\t') ++p;
    if (!*p) return false;
    int sign = 1;
    if (*p == L'-') {
        sign = -1;
        ++p;
    } else if (*p == L'+') {
        ++p;
    }
    if (*p < L'0' || *p > L'9') return false;
    int val = 0;
    while (*p >= L'0' && *p <= L'9') {
        const int digit = static_cast<int>(*p - L'0');
        if (val > 10000) return false;
        val = val * 10 + digit;
        ++p;
    }
    while (*p == L' ' || *p == L'\t') ++p;
    if (*p != L'\0') return false;
    const int signedVal = sign * val;
    if (signedVal < kMinOffsetPx || signedVal > kMaxOffsetPx) return false;
    outPx = signedVal;
    return true;
}

// Signed INI integer parser for OffsetX/OffsetY (avoids Win32 GetPrivateProfileIntW
// unsigned quirks on negative numbers; clamps valid out-of-range integers to [kMinOffsetPx, kMaxOffsetPx]).
inline int ParseIniOffsetPx(const wchar_t* text, int fallback) noexcept {
    if (!text) return fallback;
    const wchar_t* p = text;
    while (*p == L' ' || *p == L'\t') ++p;
    if (!*p) return fallback;
    int sign = 1;
    if (*p == L'-') {
        sign = -1;
        ++p;
    } else if (*p == L'+') {
        ++p;
    }
    if (*p < L'0' || *p > L'9') return fallback;
    int val = 0;
    while (*p >= L'0' && *p <= L'9') {
        const int digit = static_cast<int>(*p - L'0');
        if (val < 100000) {
            val = val * 10 + digit;
        }
        ++p;
    }
    while (*p == L' ' || *p == L'\t') ++p;
    if (*p != L'\0') return fallback;
    return std::clamp(sign * val, kMinOffsetPx, kMaxOffsetPx);
}

struct Config {
    bool      enabled         = true;
    uint32_t  itemMask        = kDefaultItemMask;
    AnchorPos anchor          = kDefaultAnchor;
    int       offsetX         = kDefaultOffsetX;
    int       offsetY         = kDefaultOffsetY;
    uint32_t  triggerMods     = kDefaultTriggerMods;
    bool      tipColorPreview = false; // Experimental: live drawing-color brush tip fill on modifier HUD

    bool operator==(const Config& o) const noexcept {
        return enabled == o.enabled &&
               itemMask == o.itemMask &&
               anchor == o.anchor &&
               offsetX == o.offsetX &&
               offsetY == o.offsetY &&
               triggerMods == o.triggerMods &&
               tipColorPreview == o.tipColorPreview;
    }
    bool operator!=(const Config& o) const noexcept { return !(*this == o); }
};

inline Config SanitizeConfig(Config cfg) noexcept {
    cfg.itemMask &= kAllItemsMask;
    if (static_cast<uint8_t>(cfg.anchor) >= static_cast<uint8_t>(AnchorPos::Count)) {
        cfg.anchor = kDefaultAnchor;
    }
    cfg.offsetX = std::clamp(cfg.offsetX, kMinOffsetPx, kMaxOffsetPx);
    cfg.offsetY = std::clamp(cfg.offsetY, kMinOffsetPx, kMaxOffsetPx);
    cfg.triggerMods &= kAllTriggerModsMask;
    return cfg;
}

inline Config DefaultConfig() noexcept {
    return Config{};
}

// ============================================================================
// 9-Grid Cursor Anchor Placement with Work-Area Flip & Clamp
// ============================================================================
struct RectI {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
    int Width() const noexcept { return right - left; }
    int Height() const noexcept { return bottom - top; }
};

// Positions the HUD at any of the 9 anchor positions around the cursor.
// Side anchors place the HUD at signed distance (offsetX, offsetY) along the anchor direction
// (positive = away from cursor, negative = inward toward/across cursor) and flip to the opposite
// side when overflowing the far work-area edge if flipping improves clearance.
// Center axis aligns the HUD midpoint directly with the cursor.
inline RectI ComputeAnchoredHudRect(
    int cursorX, int cursorY,
    int hudW, int hudH,
    AnchorPos anchor,
    int offsetX, int offsetY,
    const RectI& workArea,
    int margin = 8) noexcept
{
    const int safeW = (std::max)(1, hudW);
    const int safeH = (std::max)(1, hudH);
    const int safeMargin = (std::max)(0, margin);
    const int dx = offsetX;
    const int dy = offsetY;

    const int minX = workArea.left + safeMargin;
    const int maxX = (std::max)(minX, workArea.right - safeMargin - safeW);
    const int minY = workArea.top + safeMargin;
    const int maxY = (std::max)(minY, workArea.bottom - safeMargin - safeH);

    const int col = AnchorCol(anchor);
    const int row = AnchorRow(anchor);

    int x = cursorX - safeW / 2;
    if (col == 0) {
        x = cursorX - dx - safeW;
        if (x < workArea.left + safeMargin) {
            const int flipped = cursorX + dx;
            if (flipped > x) x = flipped;
        }
    } else if (col == 2) {
        x = cursorX + dx;
        if (x + safeW > workArea.right - safeMargin) {
            const int flipped = cursorX - dx - safeW;
            if (flipped < x) x = flipped;
        }
    }

    int y = cursorY - safeH / 2;
    if (row == 0) {
        y = cursorY - dy - safeH;
        if (y < workArea.top + safeMargin) {
            const int flipped = cursorY + dy;
            if (flipped > y) y = flipped;
        }
    } else if (row == 2) {
        y = cursorY + dy;
        if (y + safeH > workArea.bottom - safeMargin) {
            const int flipped = cursorY - dy - safeH;
            if (flipped < y) y = flipped;
        }
    }

    x = std::clamp(x, minX, maxX);
    y = std::clamp(y, minY, maxY);
    return RectI{ x, y, x + safeW, y + safeH };
}

inline RectI ComputeUpperRightHudRect(
    int cursorX, int cursorY,
    int hudW, int hudH,
    int offsetX, int offsetY,
    const RectI& workArea,
    int margin = 8) noexcept
{
    return ComputeAnchoredHudRect(
        cursorX, cursorY, hudW, hudH,
        AnchorPos::TopRight, offsetX, offsetY, workArea, margin);
}

// ============================================================================
// Value <-> Normalized Slider [0.0, 1.0] Mapping
// ============================================================================
inline double BrushSizeMinForUnit(int32_t unit, int32_t propId) noexcept {
    if (propId == kPropBrushSizeAlt) {
        return (unit == 2) ? 0.2 : 1.0;
    }
    return 0.2;
}

inline double BrushSizeMaxForUnit(int32_t unit, int32_t propId) noexcept {
    if (propId == kPropBrushSizeAlt) {
        return (unit == 2) ? 50.0 : 600.0;
    }
    return (unit == 2) ? 100.0 : 600.0;
}

inline double QuantizeBrushSize(double val, int32_t unit, int32_t propId) noexcept {
    const double lo = BrushSizeMinForUnit(unit, propId);
    const double hi = BrushSizeMaxForUnit(unit, propId);
    val = std::clamp(val, lo, hi);
    if (val < 1.0) {
        val = std::round(val * 5.0) / 5.0;
    } else {
        val = std::round(val);
    }
    return std::clamp(val, lo, hi);
}

inline double ValueToNormalized(ItemId id, double val, int32_t lengthUnit = 0, int32_t propId = 0) noexcept {
    switch (id) {
    case ItemId::BrushSize: {
        const double lo = BrushSizeMinForUnit(lengthUnit, propId);
        const double hi = BrushSizeMaxForUnit(lengthUnit, propId);
        const double clamped = std::clamp(val, lo, hi);
        const double logLo = std::log(lo);
        const double logHi = std::log(hi);
        if (logHi <= logLo) return 0.0;
        return std::clamp((std::log(clamped) - logLo) / (logHi - logLo), 0.0, 1.0);
    }
    case ItemId::Thickness: {
        // Piecewise curve: [1..100] -> [0.0..0.5], [100..1000] -> [0.5..1.0].
        const double clamped = std::clamp(val, 1.0, 1000.0);
        if (clamped <= 100.0) {
            return std::clamp((clamped - 1.0) / 99.0 * 0.5, 0.0, 0.5);
        }
        return std::clamp(0.5 + (clamped - 100.0) / 900.0 * 0.5, 0.5, 1.0);
    }
    case ItemId::AntiAlias: {
        return std::clamp(val / 3.0, 0.0, 1.0);
    }
    default: {
        const auto& spec = SpecOf(id);
        if (spec.maxVal <= spec.minVal) return 0.0;
        return std::clamp((val - spec.minVal) / (spec.maxVal - spec.minVal), 0.0, 1.0);
    }
    }
}

inline double NormalizedToValue(ItemId id, double t, int32_t lengthUnit = 0, int32_t propId = 0) noexcept {
    t = std::clamp(t, 0.0, 1.0);
    switch (id) {
    case ItemId::BrushSize: {
        const double lo = BrushSizeMinForUnit(lengthUnit, propId);
        const double hi = BrushSizeMaxForUnit(lengthUnit, propId);
        const double raw = std::exp(std::log(lo) + t * (std::log(hi) - std::log(lo)));
        return QuantizeBrushSize(raw, lengthUnit, propId);
    }
    case ItemId::Thickness: {
        if (t <= 0.5) {
            const double v = 1.0 + (t / 0.5) * 99.0;
            return std::clamp(std::round(v), 1.0, 100.0);
        }
        const double v = 100.0 + ((t - 0.5) / 0.5) * 900.0;
        return std::clamp(std::round(v), 100.0, 1000.0);
    }
    case ItemId::AntiAlias: {
        return std::clamp(std::round(t * 3.0), 0.0, 3.0);
    }
    case ItemId::Rotation: {
        return std::clamp(std::round(t * 360.0), 0.0, 360.0);
    }
    default: {
        const auto& spec = SpecOf(id);
        const double raw = spec.minVal + t * (spec.maxVal - spec.minVal);
        return std::clamp(std::round(raw), spec.minVal, spec.maxVal);
    }
    }
}

inline double StepValueByWheel(ItemId id, double curVal, int wheelSteps, bool fine, int32_t lengthUnit = 0, int32_t propId = 0) noexcept {
    if (wheelSteps == 0) return curVal;
    switch (id) {
    case ItemId::BrushSize: {
        const double lo = BrushSizeMinForUnit(lengthUnit, propId);
        const double hi = BrushSizeMaxForUnit(lengthUnit, propId);
        if (wheelSteps > 0 && curVal >= hi - 1e-6) return curVal;
        if (wheelSteps < 0 && curVal <= lo + 1e-6) return curVal;

        const int dir = (wheelSteps > 0) ? 1 : -1;
        const int steps = (std::min)(std::abs(wheelSteps), 32);
        const double factor = fine ? 1.03 : 1.10;
        double cur = curVal;
        for (int i = 0; i < steps; ++i) {
            const double next = cur * (dir > 0 ? factor : (1.0 / factor));
            double q = QuantizeBrushSize(next, lengthUnit, propId);
            if (dir > 0) {
                if (q <= cur + 1e-6) {
                    if (cur < 1.0 - 1e-6) {
                        const double stepUp = (std::floor(cur * 5.0 + 1e-6) + 1.0) * 0.2;
                        q = QuantizeBrushSize(stepUp, lengthUnit, propId);
                    } else {
                        const double stepUp = std::floor(cur + 1e-6) + 1.0;
                        q = QuantizeBrushSize(stepUp, lengthUnit, propId);
                    }
                }
            } else {
                if (q >= cur - 1e-6) {
                    if (cur <= 1.0 + 1e-6 && lo < 1.0) {
                        const double stepDn = (std::ceil(cur * 5.0 - 1e-6) - 1.0) * 0.2;
                        q = QuantizeBrushSize(stepDn, lengthUnit, propId);
                    } else {
                        const double stepDn = std::ceil(cur - 1e-6) - 1.0;
                        q = QuantizeBrushSize(stepDn, lengthUnit, propId);
                    }
                }
            }
            cur = q;
        }
        return cur;
    }
    case ItemId::AntiAlias: {
        return std::clamp(std::round(curVal) + static_cast<double>(wheelSteps > 0 ? 1 : -1), 0.0, 3.0);
    }
    case ItemId::Thickness: {
        const double step = fine ? 1.0 : (curVal >= 100.0 ? 10.0 : 5.0);
        return std::clamp(std::round(curVal + step * wheelSteps), 1.0, 1000.0);
    }
    case ItemId::Rotation: {
        const double step = fine ? 1.0 : 5.0;
        double v = std::fmod(std::round(curVal + step * wheelSteps), 360.0);
        if (v < 0.0) v += 360.0;
        return v;
    }
    default: {
        const auto& spec = SpecOf(id);
        const double step = fine ? 1.0 : spec.wheelStep;
        return std::clamp(std::round(curVal + step * wheelSteps), spec.minVal, spec.maxVal);
    }
    }
}

inline void FormatValueText(ItemId id, double val, int32_t lengthUnit, wchar_t* buf, size_t bufCount) noexcept {
    if (!buf || bufCount == 0) return;
    switch (id) {
    case ItemId::BrushSize: {
        const wchar_t* u = (lengthUnit == 2) ? L" mm" : L" px";
        if (val < 1.0 || std::fabs(val - std::round(val)) > 0.05) {
            swprintf_s(buf, bufCount, L"%.1f%s", val, u);
        } else {
            swprintf_s(buf, bufCount, L"%.0f%s", std::round(val), u);
        }
        break;
    }
    case ItemId::Rotation:
        swprintf_s(buf, bufCount, L"%.0f\u00B0", std::round(val));
        break;
    case ItemId::Stabilization:
    case ItemId::Thickness:
        swprintf_s(buf, bufCount, L"%.0f", std::round(val));
        break;
    case ItemId::AntiAlias: {
        const int idx = std::clamp(static_cast<int>(std::round(val)), 0, 3);
        swprintf_s(buf, bufCount, L"%s", AntiAliasLabel(idx));
        break;
    }
    default:
        swprintf_s(buf, bufCount, L"%.0f%%", std::round(val));
        break;
    }
}

// Signed distance field (in pixels) for an axis-aligned rounded rectangle [l, r] x [t, b]
// with corner radius `rad`: negative inside, 0 on boundary, positive outside.
inline float RoundedRectSdf(float px, float py, float l, float t, float r, float b, float rad) noexcept {
    const float halfW = 0.5f * (r - l);
    const float halfH = 0.5f * (b - t);
    const float clampedR = std::clamp(rad, 0.0f, (std::min)(halfW, halfH));
    const float cx = 0.5f * (l + r);
    const float cy = 0.5f * (t + b);
    const float qx = std::fabs(px - cx) - (halfW - clampedR);
    const float qy = std::fabs(py - cy) - (halfH - clampedR);
    const float ox = (qx > 0.0f) ? qx : 0.0f;
    const float oy = (qy > 0.0f) ? qy : 0.0f;
    const float outDist = std::sqrt(ox * ox + oy * oy);
    const float inDist = (std::min)((std::max)(qx, qy), 0.0f);
    return outDist + inDist - clampedR;
}

// ============================================================================
// Pen-Tip Live Brush Adjustment Preview (Real Tip Texture + Live Color + Exact CSP Geometry)
// ============================================================================
struct BrushPreviewParams {
    bool    valid               = false;
    double  brushSize           = 24.0;
    int32_t lengthUnit          = 0;     // 0 = px, 2 = mm
    double  canvasDpi           = 72.0;  // active document DPI (used when lengthUnit == 2)
    bool    fixedScreenPx       = false; // CSP BrushSpecifyByPixel (spec flags & 0x01)
    double  opacity             = 100.0; // 1..100
    double  flow                = 100.0; // 1..100
    double  hardness            = 100.0; // 1..100
    double  thickness           = 100.0; // 1..1000 (100 = 1:1)
    bool    thicknessVertical   = false; // CSP ThicknessDirection (spec flags & 0x20): false=X, true=Y
    double  rotationDeg         = 0.0;   // 0..360 (includes CSP V-flip +180 when active)
    bool    tipFlipH            = false; // CSP spec flags & 0x10 (horizontal flip of tip texture)
    int     tipMaskW            = 0;     // >0 when active SubTool uses material brush tip bitmap
    int     tipMaskH            = 0;
    uint8_t colorR              = 32;    // Live active drawing color (Main / Sub)
    uint8_t colorG              = 32;
    uint8_t colorB              = 32;
    bool    isTransparentColor  = false; // True when Transparent / Eraser color is active
    double  screenPxPerCanvasPx = 1.0;   // physical screen px per 1 canvas px
    double  axisXX              = 1.0;   // unit screen X of canvas +X
    double  axisXY              = 0.0;   // unit screen Y of canvas +X
    double  axisYX              = 0.0;   // unit screen X of canvas +Y
    double  axisYY              = 1.0;   // unit screen Y of canvas +Y
    bool    showAngleCue        = false; // subtle rim pointer when adjusting Rotation
};

struct PreviewEllipseGeometry {
    float   rx                 = 12.0f;
    float   ry                 = 12.0f;
    float   ux                 = 1.0f;
    float   uy                 = 0.0f;
    float   vx                 = 0.0f;
    float   vy                 = 1.0f;
    float   hardnessNorm       = 1.0f;
    float   fillPeakAlpha      = 0.88f;
    float   maxRadius          = 12.0f;
    int     bitmapSize         = 41;
    bool    capped             = false;
    bool    tipFlipH           = false;
    uint8_t colorR             = 32;
    uint8_t colorG             = 32;
    uint8_t colorB             = 32;
    bool    isTransparentColor = false;
};

inline PreviewEllipseGeometry ComputePreviewEllipseGeometry(
    const BrushPreviewParams& p,
    float maxScreenDiam,
    float dpiScale) noexcept
{
    PreviewEllipseGeometry g{};
    const float safeDpi = std::clamp(dpiScale, 0.75f, 4.0f);
    const double safeCanvasDpi = (std::isfinite(p.canvasDpi) && p.canvasDpi >= 1.0 && p.canvasDpi <= 24000.0)
        ? p.canvasDpi
        : 72.0;
    const double sizeCanvasPx = (p.lengthUnit == 2)
        ? (p.brushSize * (safeCanvasDpi / 25.4))
        : p.brushSize;
    const double safeSize = (std::isfinite(sizeCanvasPx) && sizeCanvasPx > 0.0) ? sizeCanvasPx : 24.0;
    const double safeScale = p.fixedScreenPx
        ? 1.0
        : ((std::isfinite(p.screenPxPerCanvasPx) && p.screenPxPerCanvasPx > 0.001)
               ? p.screenPxPerCanvasPx
               : 1.0);

    // Exact CSP Overlay::RebuildBitmap scaling:
    //   base diam = size * (fixedScreenPx ? 1.0 : zoomScale)
    //   ThicknessDirection==Horizontal (0): tipW = diam * (thickness/100), tipH = diam
    //   ThicknessDirection==Vertical   (1): tipW = diam, tipH = diam * (thickness/100)
    //   Material tip aspect preservation:   drawW = tipW * (imgW / max(imgW,imgH)), drawH = tipH * (imgH / max(imgW,imgH))
    const float rawDiam = static_cast<float>(safeSize * safeScale);
    const float thScale = std::clamp(static_cast<float>(p.thickness), 1.0f, 1000.0f) * 0.01f;
    float tipW = p.thicknessVertical ? rawDiam : (rawDiam * thScale);
    float tipH = p.thicknessVertical ? (rawDiam * thScale) : rawDiam;

    const bool hasTipMask = (p.tipMaskW > 0 && p.tipMaskH > 0);
    if (hasTipMask) {
        const float mw = static_cast<float>(p.tipMaskW);
        const float mh = static_cast<float>(p.tipMaskH);
        const float maxDim = (std::max)(mw, mh);
        tipW *= (mw / maxDim);
        tipH *= (mh / maxDim);
    }

    const float maxD = std::clamp(maxScreenDiam, 120.0f, 760.0f);
    const float maxSide = (std::max)(tipW, tipH);
    g.capped = (maxSide > maxD);
    if (maxSide > maxD && maxSide > 1e-4f) {
        const float s = maxD / maxSide;
        tipW *= s;
        tipH *= s;
    }

    g.rx = (std::max)(1.0f, 0.5f * tipW);
    g.ry = (std::max)(1.0f, 0.5f * tipH);
    // Rotated rectangular material tip corners reach hypot(rx, ry); circular ellipse reaches max(rx, ry).
    g.maxRadius = hasTipMask ? std::hypot(g.rx, g.ry) : (std::max)(g.rx, g.ry);

    // Combine brush tip rotation in canvas space with canvas-to-screen orthonormal basis
    constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;
    const float rad = static_cast<float>(p.rotationDeg) * kDegToRad;
    const float c = std::cos(rad);
    const float s = std::sin(rad);
    const float axX = std::isfinite(p.axisXX) ? static_cast<float>(p.axisXX) : 1.0f;
    const float axY = std::isfinite(p.axisXY) ? static_cast<float>(p.axisXY) : 0.0f;
    const float ayX = std::isfinite(p.axisYX) ? static_cast<float>(p.axisYX) : 0.0f;
    const float ayY = std::isfinite(p.axisYY) ? static_cast<float>(p.axisYY) : 1.0f;

    float ux = c * axX + s * ayX;
    float uy = c * axY + s * ayY;
    float vx = -s * axX + c * ayX;
    float vy = -s * axY + c * ayY;
    const float uLen = std::sqrt(ux * ux + uy * uy);
    const float vLen = std::sqrt(vx * vx + vy * vy);
    if (uLen > 1e-4f) { g.ux = ux / uLen; g.uy = uy / uLen; }
    if (vLen > 1e-4f) { g.vx = vx / vLen; g.vy = vy / vLen; }

    g.hardnessNorm = std::clamp(static_cast<float>(p.hardness) / 100.0f, 0.01f, 1.0f);
    const float op = std::clamp(static_cast<float>(p.opacity) / 100.0f, 0.01f, 1.0f);
    const float fl = std::clamp(static_cast<float>(p.flow) / 100.0f, 0.01f, 1.0f);
    g.fillPeakAlpha = 0.08f + 0.80f * (op * fl);

    g.tipFlipH = p.tipFlipH;
    g.colorR = p.colorR;
    g.colorG = p.colorG;
    g.colorB = p.colorB;
    g.isTransparentColor = p.isTransparentColor;

    const int pad = static_cast<int>(std::ceil(10.0f * safeDpi));
    const int minHalf = static_cast<int>(std::ceil(12.0f * safeDpi));
    const int halfSpan = (std::max)(static_cast<int>(std::ceil(g.maxRadius)) + pad, minHalf);
    g.bitmapSize = 2 * halfSpan + 1;
    return g;
}

inline constexpr float kPreviewStrokeExpandPx  = 2.0f;  // Outer stroke expanded +2px beyond preview contour
inline constexpr float kPreviewStrokeAlpha     = 0.94f; // Crisp visibility even at low brush opacity/flow
inline constexpr float kTipSilhouetteThreshold = 0.06f; // ~15/255 alpha threshold matching CSP outline contour

inline float EvaluatePreviewStrokeRingCoverage(float distFromContourPx, float dpiScale) noexcept {
    if (distFromContourPx <= 1.0f || distFromContourPx >= 3.25f) return 0.0f;
    const float safeDpi = std::clamp(dpiScale, 0.75f, 4.0f);
    const float halfW = std::clamp(0.45f + 0.08f * (safeDpi - 1.0f), 0.45f, 0.58f);
    const float aa = (std::min)(0.48f, 0.95f - halfW);
    const float dOff = std::fabs(distFromContourPx - kPreviewStrokeExpandPx);
    return std::clamp((halfW + aa - dOff) / (std::max)(0.25f, aa), 0.0f, 1.0f);
}

inline void EvaluatePreviewFillRgb(
    int relX,
    int relY,
    const PreviewEllipseGeometry& g,
    float dpiScale,
    float& outR,
    float& outG,
    float& outB,
    float& outAlphaScale) noexcept
{
    if (g.isTransparentColor) {
        const int cell = (std::max)(3, static_cast<int>(std::lround(4.0f * dpiScale)));
        const int cx = (relX >= 0) ? (relX / cell) : ((relX - cell + 1) / cell);
        const int cy = (relY >= 0) ? (relY / cell) : ((relY - cell + 1) / cell);
        const float lum = (((cx + cy) & 1) == 0) ? 236.0f : 168.0f;
        outR = lum;
        outG = lum;
        outB = lum;
        outAlphaScale = 0.65f;
    } else {
        outR = static_cast<float>(g.colorR);
        outG = static_cast<float>(g.colorG);
        outB = static_cast<float>(g.colorB);
        outAlphaScale = 1.0f;
    }
}

inline void EvaluatePreviewStrokeRgb(
    int relX,
    int relY,
    const PreviewEllipseGeometry& g,
    float dpiScale,
    float& outR,
    float& outG,
    float& outB) noexcept
{
    if (g.isTransparentColor) {
        const int cell = (std::max)(3, static_cast<int>(std::lround(4.0f * dpiScale)));
        const int cx = (relX >= 0) ? (relX / cell) : ((relX - cell + 1) / cell);
        const int cy = (relY >= 0) ? (relY / cell) : ((relY - cell + 1) / cell);
        const float lum = (((cx + cy) & 1) == 0) ? 236.0f : 136.0f;
        outR = lum;
        outG = lum;
        outB = lum;
    } else {
        outR = static_cast<float>(g.colorR);
        outG = static_cast<float>(g.colorG);
        outB = static_cast<float>(g.colorB);
    }
}

// Evaluates one pixel at offset (dx, dy) from preview center for circular brush tips
// and returns premultiplied 32bpp BGRA in the live active drawing color, plus an
// antialiased current-color outer stroke expanded +2px beyond the preview contour.
inline uint32_t EvaluatePreviewPixelPremulBgra(
    float dx,
    float dy,
    const PreviewEllipseGeometry& g,
    bool showAngleCue,
    float dpiScale) noexcept
{
    const float lx = dx * g.ux + dy * g.uy;
    const float ly = dx * g.vx + dy * g.vy;
    const float invRx = 1.0f / (std::max)(1.0f, g.rx);
    const float invRy = 1.0f / (std::max)(1.0f, g.ry);
    const float ex = lx * invRx;
    const float ey = ly * invRy;
    const float u = std::sqrt(ex * ex + ey * ey);

    float sdPx = 0.0f;
    if (u > 1e-4f) {
        const float gx = ex * invRx;
        const float gy = ey * invRy;
        const float gLen = std::sqrt(gx * gx + gy * gy);
        sdPx = (u - 1.0f) * u / (std::max)(1e-5f, gLen);
    } else {
        sdPx = -(std::min)(g.rx, g.ry);
    }

    const float strokeScale = (std::max)(1.0f, dpiScale * 0.9f);

    // Quick reject outside the +2px outer stroke (and optional rotation cue when adjusting Rotation)
    const float maxOuter = showAngleCue ? (9.5f * dpiScale) : 3.35f;
    if (sdPx > maxOuter) return 0u;

    // Premultiplied accumulator (r, g, b in 0..255 premultiplied, a in 0..1)
    float outR = 0.0f, outG = 0.0f, outB = 0.0f, outA = 0.0f;
    auto blendOver = [&](float sr, float sg, float sb, float sa) noexcept {
        if (sa <= 0.001f) return;
        const float inv = 1.0f - sa;
        outR = sr * sa + outR * inv;
        outG = sg * sa + outG * inv;
        outB = sb * sa + outB * inv;
        outA = sa + outA * inv;
    };

    const int relX = static_cast<int>(std::lround(dx));
    const int relY = static_cast<int>(std::lround(dy));

    // 1. Live-colored feathered brush dab interior (Size + Hardness + Opacity/Flow + Thickness + Rotation)
    const float insideAA = std::clamp(0.5f - sdPx, 0.0f, 1.0f);
    if (insideAA > 0.001f) {
        float feather = 1.0f;
        if (g.hardnessNorm < 0.995f) {
            const float coreU = g.hardnessNorm * g.hardnessNorm;
            if (u >= 1.0f) {
                feather = 0.0f;
            } else if (u > coreU) {
                const float t = (u - coreU) / (std::max)(1e-4f, 1.0f - coreU);
                const float bell = 0.5f * (1.0f + std::cos(3.14159265358979323846f * t));
                feather = std::pow(bell, 1.0f + 0.65f * (1.0f - g.hardnessNorm));
            }
        }
        float fr = 0.0f, fg = 0.0f, fb = 0.0f, aScale = 1.0f;
        EvaluatePreviewFillRgb(relX, relY, g, dpiScale, fr, fg, fb, aScale);
        blendOver(fr, fg, fb, insideAA * feather * g.fillPeakAlpha * aScale);
    }

    // 2. Self-owned live-color outer stroke expanded +2px beyond preview contour
    const float ringCov = EvaluatePreviewStrokeRingCoverage(sdPx, dpiScale);
    if (ringCov > 0.001f) {
        float sr = 0.0f, sg = 0.0f, sb = 0.0f;
        EvaluatePreviewStrokeRgb(relX, relY, g, dpiScale, sr, sg, sb);
        blendOver(sr, sg, sb, ringCov * kPreviewStrokeAlpha);
    }

    // 3. Optional subtle direction tick outside the +2px stroke only while hovering/dragging Rotation
    if (showAngleCue) {
        const float tickStart = g.rx + 3.8f * strokeScale;
        const float tickEnd = g.rx + 7.8f * dpiScale;
        const float clampedLx = std::clamp(lx, tickStart, tickEnd);
        const float tdx = lx - clampedLx;
        const float tDist = std::sqrt(tdx * tdx + ly * ly);
        const float tickHalo = std::clamp(1.6f * strokeScale + 0.5f - tDist, 0.0f, 1.0f);
        if (tickHalo > 0.001f) {
            blendOver(20.0f, 20.0f, 20.0f, tickHalo * 0.65f);
            const float tickCore = std::clamp(0.75f * strokeScale + 0.5f - tDist, 0.0f, 1.0f);
            blendOver(255.0f, 255.0f, 255.0f, tickCore * 0.94f);
        }
    }

    const uint32_t a8 = static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(outA * 255.0f)), 0, 255));
    if (a8 == 0u) return 0u;
    const uint32_t r8 = (std::min)(a8, static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(outR)), 0, 255)));
    const uint32_t g8 = (std::min)(a8, static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(outG)), 0, 255)));
    const uint32_t b8 = (std::min)(a8, static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(outB)), 0, 255)));
    return (a8 << 24) | (r8 << 16) | (g8 << 8) | b8;
}

// Renders a true textured material brush-tip preview into `outPixels` (sz x sz premultiplied 32bpp BGRA):
//   - Bilinear sampling of `tipMask` (maskW x maskH 8-bit density) using exact CSP
//     Overlay::RebuildBitmap transform (aspect ratio, thickness direction, H-flip, rotation)
//   - Fills with live active drawing color (or translucent checkerboard for Transparent) modulated by Opacity*Flow
//   - Overlays an exact Euclidean +2px expanded live-color outer stroke around the exterior silhouette
//     (interior grain pinholes are excluded via exterior flood fill so grainy pencils stay razor-clean)
inline void RenderTexturedTipPreviewPremulBgra(
    uint32_t* outPixels,
    int sz,
    const PreviewEllipseGeometry& g,
    bool showAngleCue,
    const uint8_t* tipMask,
    int maskW,
    int maskH,
    float dpiScale) noexcept
{
    if (!outPixels || sz <= 0) return;
    if (!tipMask || maskW <= 0 || maskH <= 0) {
        const int half = sz / 2;
        for (int py = 0; py < sz; ++py) {
            const float dy = static_cast<float>(py - half);
            uint32_t* rowPtr = outPixels + static_cast<size_t>(py) * static_cast<size_t>(sz);
            for (int px = 0; px < sz; ++px) {
                rowPtr[px] = EvaluatePreviewPixelPremulBgra(
                    static_cast<float>(px - half), dy, g, showAngleCue, dpiScale);
            }
        }
        return;
    }

    const int half = sz / 2;
    const float invRx = 1.0f / (std::max)(1.0f, g.rx);
    const float invRy = 1.0f / (std::max)(1.0f, g.ry);
    const float fMaskW = static_cast<float>(maskW);
    const float fMaskH = static_cast<float>(maskH);
    const float flipSign = g.tipFlipH ? -1.0f : 1.0f;
    const float strokeScale = (std::max)(1.0f, dpiScale * 0.9f);

    auto sampleMaskZeroPad = [&](int x, int y) noexcept -> float {
        if (x < 0 || x >= maskW || y < 0 || y >= maskH) return 0.0f;
        return static_cast<float>(tipMask[static_cast<size_t>(y) * static_cast<size_t>(maskW) + static_cast<size_t>(x)]) * (1.0f / 255.0f);
    };

    const size_t totalPx = static_cast<size_t>(sz) * static_cast<size_t>(sz);
    std::vector<uint8_t> silMask(totalPx, 0u);
    int minSilX = sz, maxSilX = -1, minSilY = sz, maxSilY = -1;
    bool anySampled = false;

    for (int py = 0; py < sz; ++py) {
        const int relY = py - half;
        const float dy = static_cast<float>(relY);
        const size_t rowBase = static_cast<size_t>(py) * static_cast<size_t>(sz);
        uint32_t* outRow = outPixels + rowBase;
        uint8_t* silRow = silMask.data() + rowBase;
        for (int px = 0; px < sz; ++px) {
            const int relX = px - half;
            const float dx = static_cast<float>(relX);
            const float lx = dx * g.ux + dy * g.uy;
            const float ly = dx * g.vx + dy * g.vy;
            const float nx = lx * invRx * flipSign;
            const float ny = ly * invRy;

            float aTex = 0.0f;
            if (nx >= -1.05f && nx <= 1.05f && ny >= -1.05f && ny <= 1.05f) {
                const float tu = (nx + 1.0f) * 0.5f * fMaskW - 0.5f;
                const float tv = (ny + 1.0f) * 0.5f * fMaskH - 0.5f;
                const int x0 = static_cast<int>(std::floor(tu));
                const int y0 = static_cast<int>(std::floor(tv));
                const float fx = tu - static_cast<float>(x0);
                const float fy = tv - static_cast<float>(y0);
                const float a00 = sampleMaskZeroPad(x0,     y0);
                const float a10 = sampleMaskZeroPad(x0 + 1, y0);
                const float a01 = sampleMaskZeroPad(x0,     y0 + 1);
                const float a11 = sampleMaskZeroPad(x0 + 1, y0 + 1);
                const float top = a00 + (a10 - a00) * fx;
                const float bot = a01 + (a11 - a01) * fx;
                aTex = top + (bot - top) * fy;
                if (aTex > 0.002f) anySampled = true;
            }

            if (aTex >= kTipSilhouetteThreshold) {
                silRow[px] = 1u;
                if (px < minSilX) minSilX = px;
                if (px > maxSilX) maxSilX = px;
                if (py < minSilY) minSilY = py;
                if (py > maxSilY) maxSilY = py;
            }

            if (aTex <= 0.002f) {
                outRow[px] = 0u;
                continue;
            }

            float fr = 0.0f, fg = 0.0f, fb = 0.0f, aScale = 1.0f;
            EvaluatePreviewFillRgb(relX, relY, g, dpiScale, fr, fg, fb, aScale);
            const float outA = aTex * g.fillPeakAlpha * aScale;
            const uint32_t a8 = static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(outA * 255.0f)), 0, 255));
            if (a8 == 0u) {
                outRow[px] = 0u;
            } else {
                const uint32_t r8 = (std::min)(a8, static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(fr * outA)), 0, 255)));
                const uint32_t g8 = (std::min)(a8, static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(fg * outA)), 0, 255)));
                const uint32_t b8 = (std::min)(a8, static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(fb * outA)), 0, 255)));
                outRow[px] = (a8 << 24) | (r8 << 16) | (g8 << 8) | b8;
            }
        }
    }

    // Fallback to circular dab if a microscopic sparse tip sampled completely empty
    if (!anySampled) {
        for (int py = 0; py < sz; ++py) {
            const float dy = static_cast<float>(py - half);
            uint32_t* rowPtr = outPixels + static_cast<size_t>(py) * static_cast<size_t>(sz);
            for (int px = 0; px < sz; ++px) {
                rowPtr[px] = EvaluatePreviewPixelPremulBgra(
                    static_cast<float>(px - half), dy, g, showAngleCue, dpiScale);
            }
        }
        return;
    }

    // Overlay exact Euclidean +2px expanded live-color outer stroke around the exterior silhouette
    if (minSilX <= maxSilX && minSilY <= maxSilY) {
        constexpr int kStrokePad = 4;
        const int roiL = (std::max)(0, minSilX - kStrokePad);
        const int roiR = (std::min)(sz - 1, maxSilX + kStrokePad);
        const int roiT = (std::max)(0, minSilY - kStrokePad);
        const int roiB = (std::min)(sz - 1, maxSilY + kStrokePad);
        const int roiW = roiR - roiL + 1;
        const int roiH = roiB - roiT + 1;
        const size_t roiCount = static_cast<size_t>(roiW) * static_cast<size_t>(roiH);

        // 1. 4-neighbor exterior flood fill from ROI border so closed interior grain holes never get stray rings
        std::vector<uint8_t> exterior(roiCount, 0u);
        std::vector<int> bfs;
        bfs.reserve(roiCount / 2 + 64);
        auto pushExt = [&](int lx, int ly) {
            const size_t idx = static_cast<size_t>(ly) * static_cast<size_t>(roiW) + static_cast<size_t>(lx);
            if (exterior[idx] != 0u) return;
            if (silMask[static_cast<size_t>(roiT + ly) * static_cast<size_t>(sz) + static_cast<size_t>(roiL + lx)] != 0u) return;
            exterior[idx] = 1u;
            bfs.push_back(static_cast<int>(idx));
        };
        for (int lx = 0; lx < roiW; ++lx) {
            pushExt(lx, 0);
            pushExt(lx, roiH - 1);
        }
        for (int ly = 1; ly + 1 < roiH; ++ly) {
            pushExt(0, ly);
            pushExt(roiW - 1, ly);
        }
        for (size_t head = 0; head < bfs.size(); ++head) {
            const int cur = bfs[head];
            const int lx = cur % roiW;
            const int ly = cur / roiW;
            if (lx > 0)        pushExt(lx - 1, ly);
            if (lx + 1 < roiW) pushExt(lx + 1, ly);
            if (ly > 0)        pushExt(lx, ly - 1);
            if (ly + 1 < roiH) pushExt(lx, ly + 1);
        }

        // 2. Separable exact 1D horizontal distance to silhouette (capped at 255)
        std::vector<uint8_t> hDist(roiCount, 255u);
        for (int ly = 0; ly < roiH; ++ly) {
            const uint8_t* silRow = silMask.data() + static_cast<size_t>(roiT + ly) * static_cast<size_t>(sz) + roiL;
            uint8_t* hdRow = hDist.data() + static_cast<size_t>(ly) * static_cast<size_t>(roiW);
            int d = 255;
            for (int lx = 0; lx < roiW; ++lx) {
                d = (silRow[lx] != 0u) ? 0 : (d < 255 ? d + 1 : 255);
                hdRow[lx] = static_cast<uint8_t>(d);
            }
            d = 255;
            for (int lx = roiW - 1; lx >= 0; --lx) {
                d = (silRow[lx] != 0u) ? 0 : (d < 255 ? d + 1 : 255);
                if (d < static_cast<int>(hdRow[lx])) hdRow[lx] = static_cast<uint8_t>(d);
            }
        }

        // 3. Exact 2D Euclidean distance over vertical window [-3..+3] & premultiplied source-over blend
        for (int ly = 0; ly < roiH; ++ly) {
            const int py = roiT + ly;
            const int relY = py - half;
            const size_t extRowOff = static_cast<size_t>(ly) * static_cast<size_t>(roiW);
            uint32_t* outRow = outPixels + static_cast<size_t>(py) * static_cast<size_t>(sz);
            const int yMin = (std::max)(0, ly - 3);
            const int yMax = (std::min)(roiH - 1, ly + 3);
            for (int lx = 0; lx < roiW; ++lx) {
                if (exterior[extRowOff + static_cast<size_t>(lx)] == 0u) continue;
                int minD2 = 100;
                for (int ny = yMin; ny <= yMax; ++ny) {
                    const int dy = ny - ly;
                    const int hx = static_cast<int>(hDist[static_cast<size_t>(ny) * static_cast<size_t>(roiW) + static_cast<size_t>(lx)]);
                    if (hx <= 3) {
                        const int d2 = dy * dy + hx * hx;
                        if (d2 < minD2) minD2 = d2;
                    }
                }
                if (minD2 < 2 || minD2 > 10) continue;
                const float dist = std::sqrt(static_cast<float>(minD2));
                const float ringCov = EvaluatePreviewStrokeRingCoverage(dist, dpiScale);
                if (ringCov <= 0.001f) continue;

                const int px = roiL + lx;
                const int relX = px - half;
                float sr = 0.0f, sg = 0.0f, sb = 0.0f;
                EvaluatePreviewStrokeRgb(relX, relY, g, dpiScale, sr, sg, sb);
                const float sa = ringCov * kPreviewStrokeAlpha;

                const uint32_t dst = outRow[px];
                const float dstA = static_cast<float>((dst >> 24) & 0xFFu) * (1.0f / 255.0f);
                const float dstR = static_cast<float>((dst >> 16) & 0xFFu);
                const float dstG = static_cast<float>((dst >> 8) & 0xFFu);
                const float dstB = static_cast<float>(dst & 0xFFu);
                const float inv = 1.0f - sa;
                const float outA = sa + dstA * inv;
                const float outR = sr * sa + dstR * inv;
                const float outG = sg * sa + dstG * inv;
                const float outB = sb * sa + dstB * inv;
                const uint32_t a8 = static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(outA * 255.0f)), 0, 255));
                if (a8 != 0u) {
                    const uint32_t r8 = (std::min)(a8, static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(outR)), 0, 255)));
                    const uint32_t g8 = (std::min)(a8, static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(outG)), 0, 255)));
                    const uint32_t b8 = (std::min)(a8, static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(outB)), 0, 255)));
                    outRow[px] = (a8 << 24) | (r8 << 16) | (g8 << 8) | b8;
                }
            }
        }
    }

    // 4. Optional subtle direction tick outside the +2px stroke only while hovering/dragging Rotation
    if (showAngleCue) {
        const float tickStart = g.rx + 3.8f * strokeScale;
        const float tickEnd = g.rx + 7.8f * dpiScale;
        for (int py = 0; py < sz; ++py) {
            const float dy = static_cast<float>(py - half);
            uint32_t* outRow = outPixels + static_cast<size_t>(py) * static_cast<size_t>(sz);
            for (int px = 0; px < sz; ++px) {
                const float dx = static_cast<float>(px - half);
                const float lx = dx * g.ux + dy * g.uy;
                if (lx < tickStart - 3.0f * dpiScale || lx > tickEnd + 3.0f * dpiScale) continue;
                const float ly = dx * g.vx + dy * g.vy;
                const float clampedLx = std::clamp(lx, tickStart, tickEnd);
                const float tdx = lx - clampedLx;
                const float tDist = std::sqrt(tdx * tdx + ly * ly);
                const float tickHalo = std::clamp(1.6f * strokeScale + 0.5f - tDist, 0.0f, 1.0f);
                if (tickHalo <= 0.001f) continue;

                const uint32_t dst = outRow[px];
                float outA = static_cast<float>((dst >> 24) & 0xFFu) * (1.0f / 255.0f);
                float outR = static_cast<float>((dst >> 16) & 0xFFu);
                float outG = static_cast<float>((dst >> 8) & 0xFFu);
                float outB = static_cast<float>(dst & 0xFFu);
                auto blendOver = [&](float sr, float sg, float sb, float sa) noexcept {
                    if (sa <= 0.001f) return;
                    const float inv = 1.0f - sa;
                    outR = sr * sa + outR * inv;
                    outG = sg * sa + outG * inv;
                    outB = sb * sa + outB * inv;
                    outA = sa + outA * inv;
                };
                blendOver(20.0f, 20.0f, 20.0f, tickHalo * 0.65f);
                const float tickCore = std::clamp(0.75f * strokeScale + 0.5f - tDist, 0.0f, 1.0f);
                blendOver(255.0f, 255.0f, 255.0f, tickCore * 0.94f);
                const uint32_t a8 = static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(outA * 255.0f)), 0, 255));
                if (a8 != 0u) {
                    const uint32_t r8 = (std::min)(a8, static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(outR)), 0, 255)));
                    const uint32_t g8 = (std::min)(a8, static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(outG)), 0, 255)));
                    const uint32_t b8 = (std::min)(a8, static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(outB)), 0, 255)));
                    outRow[px] = (a8 << 24) | (r8 << 16) | (g8 << 8) | b8;
                }
            }
        }
    }
}

// ============================================================================
// Per-Slider Snap / Calibration Points (Detents)
// ============================================================================
inline constexpr size_t kMaxSnapPointsPerSlot = 16;
inline constexpr size_t kSnapSlotCount        = kItemCount + 1; // Slot kItemCount = BrushSize (mm)

struct SnapList {
    double values[kMaxSnapPointsPerSlot]{};
    size_t count = 0;
};

struct SnapStore {
    SnapList slots[kSnapSlotCount]{};
};

enum class SnapToggleResult : uint8_t {
    Invalid = 0,
    Added   = 1,
    Removed = 2,
    Full    = 3,
};

inline constexpr size_t SnapSlotIndex(ItemId id, int32_t lengthUnit) noexcept {
    if (id == ItemId::BrushSize && lengthUnit == 2) {
        return kItemCount;
    }
    const size_t idx = static_cast<size_t>(id);
    return idx < kItemCount ? idx : 0;
}

inline constexpr ItemId SnapItemForSlot(size_t slot) noexcept {
    return (slot == kItemCount) ? ItemId::BrushSize
                                : static_cast<ItemId>(slot < kItemCount ? slot : 0);
}

inline constexpr int32_t SnapUnitForSlot(size_t slot) noexcept {
    return (slot == kItemCount) ? 2 : 0;
}

inline constexpr const wchar_t* kSnapIniKeys[kSnapSlotCount] = {
    L"Snaps_BrushSize",
    L"Snaps_Opacity",
    L"Snaps_Flow",
    L"Snaps_Hardness",
    L"Snaps_Stabilization",
    L"Snaps_AntiAlias",
    L"Snaps_Thickness",
    L"Snaps_Rotation",
    L"Snaps_MixColor",
    L"Snaps_MixAlpha",
    L"Snaps_ColorStretch",
    L"Snaps_BrushSizeMm",
};

inline constexpr const wchar_t* SnapIniKeyForSlot(size_t slot) noexcept {
    return slot < kSnapSlotCount ? kSnapIniKeys[slot] : L"Snaps_BrushSize";
}

inline constexpr double SnapMatchEpsilon(ItemId id) noexcept {
    return (id == ItemId::BrushSize) ? 0.051 : 0.49;
}

inline double CanonicalizeSnapValue(ItemId id, double val, int32_t lengthUnit = 0, int32_t propId = 0) noexcept {
    if (!std::isfinite(val)) return SpecOf(id).minVal;
    if (id == ItemId::BrushSize) {
        const double lo = BrushSizeMinForUnit(lengthUnit, propId);
        const double hi = BrushSizeMaxForUnit(lengthUnit, propId);
        const double clamped = std::clamp(val, lo, hi);
        const double rounded = std::round(clamped * 10.0) / 10.0;
        return std::clamp(rounded, lo, hi);
    }
    const auto& spec = SpecOf(id);
    return std::clamp(std::round(val), spec.minVal, spec.maxVal);
}

inline int FindSnapMatch(const SnapList& list, ItemId id, double curVal) noexcept {
    if (!std::isfinite(curVal) || list.count == 0) return -1;
    const double eps = SnapMatchEpsilon(id);
    int bestIdx = -1;
    double bestDiff = eps + 1.0;
    const size_t n = (std::min)(list.count, kMaxSnapPointsPerSlot);
    for (size_t i = 0; i < n; ++i) {
        const double diff = std::fabs(list.values[i] - curVal);
        if (diff <= eps && diff < bestDiff) {
            bestDiff = diff;
            bestIdx = static_cast<int>(i);
        }
    }
    return bestIdx;
}

inline SnapToggleResult ToggleSnapPoint(
    SnapList& list,
    ItemId id,
    double curVal,
    int32_t lengthUnit = 0,
    int32_t propId = 0) noexcept
{
    if (SpecOf(id).kind == ValueKind::Enum4 || !std::isfinite(curVal)) {
        return SnapToggleResult::Invalid;
    }
    if (list.count > kMaxSnapPointsPerSlot) {
        list.count = kMaxSnapPointsPerSlot;
    }

    int idx = FindSnapMatch(list, id, curVal);
    const double canon = CanonicalizeSnapValue(id, curVal, lengthUnit, propId);
    if (idx < 0) {
        idx = FindSnapMatch(list, id, canon);
    }
    if (idx >= 0) {
        for (size_t i = static_cast<size_t>(idx); i + 1 < list.count; ++i) {
            list.values[i] = list.values[i + 1];
        }
        --list.count;
        list.values[list.count] = 0.0;
        return SnapToggleResult::Removed;
    }

    if (list.count >= kMaxSnapPointsPerSlot) {
        return SnapToggleResult::Full;
    }

    size_t pos = 0;
    while (pos < list.count && list.values[pos] < canon) {
        ++pos;
    }
    for (size_t i = list.count; i > pos; --i) {
        list.values[i] = list.values[i - 1];
    }
    list.values[pos] = canon;
    ++list.count;
    return SnapToggleResult::Added;
}

inline int FindHoveredSnapIndex(
    const SnapList& list,
    ItemId id,
    double pointerT,
    double hoverTolT,
    int32_t lengthUnit = 0,
    int32_t propId = 0) noexcept
{
    if (hoverTolT <= 0.0 || list.count == 0 || SpecOf(id).kind == ValueKind::Enum4) return -1;
    pointerT = std::clamp(pointerT, 0.0, 1.0);
    const double lo = (id == ItemId::BrushSize) ? BrushSizeMinForUnit(lengthUnit, propId) : SpecOf(id).minVal;
    const double hi = (id == ItemId::BrushSize) ? BrushSizeMaxForUnit(lengthUnit, propId) : SpecOf(id).maxVal;
    int bestIdx = -1;
    double bestDist = hoverTolT + 1.0;
    const size_t n = (std::min)(list.count, kMaxSnapPointsPerSlot);
    for (size_t i = 0; i < n; ++i) {
        const double sv = list.values[i];
        if (sv < lo - 1e-6 || sv > hi + 1e-6) continue;
        const double st = ValueToNormalized(id, sv, lengthUnit, propId);
        const double dist = std::fabs(pointerT - st);
        if (dist <= hoverTolT && dist < bestDist) {
            bestDist = dist;
            bestIdx = static_cast<int>(i);
        }
    }
    return bestIdx;
}

inline double NormalizedToValueWithSnap(
    ItemId id,
    double t,
    double snapTolT,
    const SnapList& list,
    bool bypassSnap,
    int32_t lengthUnit = 0,
    int32_t propId = 0,
    bool* outSnapped = nullptr) noexcept
{
    if (outSnapped) *outSnapped = false;
    t = std::clamp(t, 0.0, 1.0);
    if (!bypassSnap && snapTolT > 0.0 && list.count > 0 && SpecOf(id).kind != ValueKind::Enum4) {
        const double lo = (id == ItemId::BrushSize) ? BrushSizeMinForUnit(lengthUnit, propId) : SpecOf(id).minVal;
        const double hi = (id == ItemId::BrushSize) ? BrushSizeMaxForUnit(lengthUnit, propId) : SpecOf(id).maxVal;
        int bestIdx = -1;
        double bestDist = snapTolT + 1.0;
        const size_t n = (std::min)(list.count, kMaxSnapPointsPerSlot);
        for (size_t i = 0; i < n; ++i) {
            const double sv = list.values[i];
            if (sv < lo - 1e-6 || sv > hi + 1e-6) continue;
            const double st = ValueToNormalized(id, sv, lengthUnit, propId);
            const double dist = std::fabs(t - st);
            if (dist <= snapTolT && dist < bestDist) {
                bestDist = dist;
                bestIdx = static_cast<int>(i);
            }
        }
        if (bestIdx >= 0) {
            if (outSnapped) *outSnapped = true;
            return list.values[bestIdx];
        }
    }
    return NormalizedToValue(id, t, lengthUnit, propId);
}

inline void FormatSnapListForIni(const SnapList& list, size_t slot, wchar_t* buf, size_t bufCount) noexcept {
    if (!buf || bufCount == 0) return;
    buf[0] = L'\0';
    const bool isBrush = (slot == 0 || slot == kItemCount);
    const size_t n = (std::min)(list.count, kMaxSnapPointsPerSlot);
    size_t pos = 0;
    for (size_t i = 0; i < n; ++i) {
        wchar_t token[32]{};
        const double v = list.values[i];
        if (isBrush && std::fabs(v - std::round(v)) >= 0.05) {
            swprintf_s(token, L"%.1f", v);
        } else {
            swprintf_s(token, L"%.0f", std::round(v));
        }
        const int written = swprintf_s(buf + pos, bufCount - pos, L"%s%s", (i > 0 ? L"," : L""), token);
        if (written <= 0) break;
        pos += static_cast<size_t>(written);
        if (pos + 1 >= bufCount) break;
    }
}

inline SnapList ParseSnapListFromIni(const wchar_t* text, size_t slot) noexcept {
    SnapList out{};
    if (!text || !*text || slot >= kSnapSlotCount) return out;
    const ItemId id = SnapItemForSlot(slot);
    if (SpecOf(id).kind == ValueKind::Enum4) return out;
    const int32_t unit = SnapUnitForSlot(slot);

    const wchar_t* p = text;
    while (*p && out.count < kMaxSnapPointsPerSlot) {
        while (*p == L' ' || *p == L'\t' || *p == L',' || *p == L';') ++p;
        if (!*p) break;
        wchar_t* end = nullptr;
        const double raw = wcstod(p, &end);
        if (end == p) {
            while (*p && *p != L',' && *p != L';') ++p;
            continue;
        }
        p = end;
        if (!std::isfinite(raw)) continue;
        const double canon = CanonicalizeSnapValue(id, raw, unit, 0);
        if (FindSnapMatch(out, id, canon) >= 0) continue;
        size_t ins = 0;
        while (ins < out.count && out.values[ins] < canon) ++ins;
        for (size_t i = out.count; i > ins; --i) {
            out.values[i] = out.values[i - 1];
        }
        out.values[ins] = canon;
        ++out.count;
    }
    return out;
}

// ============================================================================
// Lifecycle & Drag-Latch State Machine
// ============================================================================
enum class HudAction : uint8_t {
    None = 0,
    Show = 1,
    Hide = 2,
};

struct HudSessionState {
    bool modifierActive     = false;
    bool visible            = false;
    bool sticky             = false;
    int  draggingRow        = -1;
    bool pendingHide        = false;
    bool modifierSuppressed = false;

    HudAction OnModifierChanged(bool nowActive, bool canShow) noexcept {
        modifierActive = nowActive;
        if (!nowActive) {
            modifierSuppressed = false;
        }
        if (sticky) {
            return HudAction::None;
        }
        if (nowActive) {
            if (modifierSuppressed) {
                return HudAction::None;
            }
            pendingHide = false;
            if (!visible && canShow) {
                visible = true;
                return HudAction::Show;
            }
            return HudAction::None;
        }
        // Modifier released.
        if (!visible) {
            pendingHide = false;
            return HudAction::None;
        }
        if (draggingRow >= 0) {
            // Defer hiding while the user is actively dragging a slider inside the HUD.
            pendingHide = true;
            return HudAction::None;
        }
        visible = false;
        pendingHide = false;
        return HudAction::Hide;
    }

    HudAction OnShortcutToggle(bool canShow) noexcept {
        if (visible) {
            visible = false;
            sticky = false;
            draggingRow = -1;
            pendingHide = false;
            modifierSuppressed = modifierActive;
            return HudAction::Hide;
        }
        if (!canShow) {
            return HudAction::None;
        }
        visible = true;
        sticky = true;
        draggingRow = -1;
        pendingHide = false;
        modifierSuppressed = false;
        return HudAction::Show;
    }

    HudAction OnNonModifierKeyDown(bool isEscape) noexcept {
        if (isEscape && visible) {
            visible = false;
            sticky = false;
            draggingRow = -1;
            pendingHide = false;
            modifierSuppressed = modifierActive;
            return HudAction::Hide;
        }
        if (!sticky && (visible || modifierActive)) {
            modifierSuppressed = true;
            if (visible && draggingRow < 0) {
                visible = false;
                pendingHide = false;
                return HudAction::Hide;
            }
        }
        return HudAction::None;
    }

    HudAction OnOutsideClick() noexcept {
        if (visible && sticky && draggingRow < 0) {
            visible = false;
            sticky = false;
            pendingHide = false;
            return HudAction::Hide;
        }
        return HudAction::None;
    }

    void OnSliderDragStart(int row) noexcept {
        if (visible && row >= 0) {
            draggingRow = row;
        }
    }

    HudAction OnSliderDragEnd() noexcept {
        draggingRow = -1;
        if (visible && !sticky && (pendingHide || !modifierActive)) {
            visible = false;
            pendingHide = false;
            return HudAction::Hide;
        }
        return HudAction::None;
    }

    HudAction OnForceClose() noexcept {
        const bool wasVisible = visible;
        modifierActive = false;
        visible = false;
        sticky = false;
        draggingRow = -1;
        pendingHide = false;
        modifierSuppressed = false;
        return wasVisible ? HudAction::Hide : HudAction::None;
    }
};

} // namespace BrushSizeHudMath
