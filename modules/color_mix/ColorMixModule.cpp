#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "ColorMixModule.h"
#include "ColorMixMath.h"
#include "ColorMixIcons.h"
#include "ChannelBBindings.h"
#include "CspPlus.h"
#include "NativeBridge.h"
#include "NativeSkin.h"
#include "VhsvModule.h"
#if defined(CSPPLUS_CORE_EXPORTS)
#include "CspPlusExports.h"
#define COLOR_MIX_C_EXPORT CSPPLUS_EXPORT
#else
#define COLOR_MIX_C_EXPORT __declspec(dllexport)
#endif
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <intrin.h>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace ColorMixModule {
namespace {

using namespace ColorMixMath;

// Native CSP OptionItem48 layout (48 bytes / 0x30) inside propDesc->enumOptions (propDesc + 0x98):
struct OptionItem48 {
    int32_t      value     = 0;
    int32_t      pad0      = 0;
    NativeShared label{};
    int32_t      iconResId = 0;
    int32_t      pad1      = 0;
    NativeShared icon{};
};
static_assert(sizeof(OptionItem48) == 0x30, "OptionItem48 must be 48 bytes");

struct NativeOptionVector {
    OptionItem48* begin = nullptr;
    OptionItem48* end   = nullptr;
    OptionItem48* cap   = nullptr;
};

// Native CSP Tool Property ordered list entry (32 bytes / 0x20, returned by getOrderedPropList):
struct NativePropListEntry32 {
    uint32_t flags   = 0; // bit 0 = 1: property entry; 0x10/0x20: separator/group
    int32_t  propId  = 0;
    uint64_t raw[3]{};
};
static_assert(sizeof(NativePropListEntry32) == 0x20, "NativePropListEntry32 must be 32 bytes");

struct NativePropListVector {
    NativePropListEntry32* begin = nullptr;
    NativePropListEntry32* end   = nullptr;
    NativePropListEntry32* cap   = nullptr;
};

// Native MSVC std::map<int32_t, NativeShared> RB-tree layout (verified across CSP 5.2.0 / 5.1.5 / UDM 4.0.5):
struct NativePropMapNode {
    NativePropMapNode* left   = nullptr; // +0x00
    NativePropMapNode* parent = nullptr; // +0x08
    NativePropMapNode* right  = nullptr; // +0x10
    uint8_t            color  = 1;       // +0x18 (0=Red, 1=Black)
    uint8_t            isnil  = 0;       // +0x19 (1=sentinel)
    uint8_t            pad[6]{};
    int32_t            key    = 0;       // +0x20
    int32_t            padKey = 0;       // +0x24
    NativeShared       val{};            // +0x28 / +0x30
};
static_assert(sizeof(NativePropMapNode) == 0x38, "NativePropMapNode must be 56 bytes");

struct NativePropMapHeader {
    NativePropMapNode* head = nullptr; // +0x00
    size_t             size = 0;       // +0x08
};
static_assert(sizeof(NativePropMapHeader) == 0x10, "NativePropMapHeader must be 16 bytes");

struct NativeWeak {
    void* object  = nullptr;
    void* control = nullptr;
};

// Native CSP scaled bitmap entry (32 bytes / 0x20) passed to PWPieceFactoryMultiscale / CreateIconHandle:
struct NativeScaledBitmapEntry32 {
    NativeShared surface{}; // +0x00 (PWVOffscreen*)
    int32_t      left   = 0;
    int32_t      top    = 0;
    int32_t      right  = 0;
    int32_t      bottom = 0;
};
static_assert(sizeof(NativeScaledBitmapEntry32) == 0x20, "NativeScaledBitmapEntry32 must be 32 bytes");

struct NativeScaledBitmapVec {
    NativeScaledBitmapEntry32* begin = nullptr;
    NativeScaledBitmapEntry32* end   = nullptr;
    NativeScaledBitmapEntry32* cap   = nullptr;
};

// Private positive synthetic iconResId tokens for Base Color Mixing C1 icons (Vivid / Deep).
// Strictly positive in both signed int32_t and uint32_t; intercepted by HookLoadIcon.
constexpr uint32_t kSynthIconResVivid = 0x7FFF5A01u;
constexpr uint32_t kSynthIconResDeep  = 0x7FFF5A02u;

// Native function signatures (strictly Profile v2 bound, zero hardcoded RVAs)
using ToolPropPopupSetItemsFn    = void (*)(NativeShared* popupBtnSp, NativeShared* propDescSp);
using ToolPropPopupSetSelectedFn = void (*)(NativeShared* popupBtnSp, NativeShared* propDescSp, void* boxedAny);
using ToolPropPopupGetSelectedFn = void (*)(void* panelCtrl, NativeShared* popupBtnSp, NativeShared* propDescSp);
using OptionItem48ReallocFn      = OptionItem48* (*)(NativeOptionVector* vec, OptionItem48* where, OptionItem48* item);
using PopupBtnGetSelectedFn      = int32_t (*)(NativeShared* popupBtnSp);
using PopupBtnSetSelectedFn      = void (*)(NativeShared* popupBtnSp, int32_t index);
using LoadIconFn                 = NativeShared* (*)(NativeShared* outIconSp, uint32_t iconResId, NativeShared* resMgrSp);
using CreateIconHandleFn         = NativeShared* (*)(NativeShared* outIconSp, int32_t baseW, int32_t baseH,
                                                     const NativeScaledBitmapVec* entries);

// Native CheckBox ("通常化透明像素") & Defocus ("轮廓散焦") UI Hooks & Helpers (100% universal across 5.2.1 / UDM 4.0.5)
using GetOrderedPropListFn        = NativeShared* (*)(NativeShared* outVecSp, NativeShared* panelSp);
using GetPropDescMapFn            = NativeShared* (*)(NativeShared* outMapSp, NativeShared* panelSp);
using GetIndicatorMapFn           = NativeShared* (*)(NativeShared* outMapSp, NativeShared* panelSp);
using ToolPropCheckBoxOnChangedFn = void (*)(void* panelCtrl, NativeShared* cbSp, int32_t propId);
using ToolPropSliderOnChangedFn   = void (*)(void* panelCtrl, NativeShared* ctrlSp, NativeShared* propDescSp, int32_t isCommit);
using OnSliderRowContextMenuFn    = void (*)(void* panelCtrl, NativeShared* panelSp, int32_t propId, NativeShared* propDescSp, NativeShared* indicatorMapSp);
using CopyVisibilityFn            = void (*)(void* self, int32_t cmdAtom, int32_t propId);
using CopyValueFn                 = void (*)(int32_t cmdAtom, int32_t propId);
using AtomGetIdFn                 = int32_t (*)(void* atomDesc);
using CheckBoxSetCheckedFn        = void (*)(NativeShared* cbSp, int32_t checked);
using CheckBoxGetCheckedFn        = int32_t (*)(NativeShared* cbSp);
using SliderGetValueFn            = int32_t (*)(NativeShared* ctrlSp);
using SliderSetValueFn            = void (*)(NativeShared* ctrlSp, int32_t value);
using ToolPropRowMapGetFn           = NativeShared* (*)(NativeShared* outMapSp, NativeShared* panelSp);
using ToolPropRowGetCtrlFn          = NativeShared* (*)(NativeShared* outCtrlSp, NativeShared* rowSp);
using ToolPropRowGetCheckBoxFn      = NativeShared* (*)(NativeShared* outCbSp, NativeShared* rowSp);
using ToolPropRowGetEffectorBtnFn   = NativeShared* (*)(NativeShared* outBtnSp, NativeShared* rowSp);
using ToolPropRowSetEnabledFn       = void (*)(NativeShared* rowSp, int32_t enabled);
using UpdateEyeButtonFn             = void (*)(NativeShared* panelSp, int32_t propId, int32_t visible);
using FindEyeCopyEntryFn            = NativeShared* (*)(NativeShared* outEntrySp, NativeShared* panelSp, NativeShared* widgetSp, int32_t isEye);
using RebuildPanelWidgetsFn         = void (*)(NativeShared* panelSp, int32_t arg2, int32_t arg3, int32_t arg4, int32_t isSubToolDetail);
using SetCategorySliceRangeFn       = void (*)(NativeShared* panelSp, uint64_t packedRange);
using ComputeCategoryPageSlicesFn   = void (*)(NativeShared* panelViewSp, NativeShared* propVecSp, NativeShared* propMapSp, int32_t availHeight, void* outPageCounts);
using BuildPropHelpWidgetsFn        = void (*)(void* helpBoxSelf, int32_t propId);
using SetLabelTextFn                = void (*)(NativeShared* labelSpByVal, const void* pwStrObj);
using GetPanelModelFn               = NativeShared* (*)(NativeShared* outModelSp, NativeShared* viewSp);
using NotifyToolPropLayoutChangedFn = void (*)(void* toolMgr, NativeShared* optSubToolSp);
using SetDabParamsFn                = uint64_t (*)(void* runner, uint64_t a2, uint64_t a3, uint64_t a4,
                                                   uint64_t a5, uint64_t a6, uint64_t a7, uint64_t a8,
                                                   uint64_t a9, uint64_t a10, uint64_t a11, uint64_t a12);
using SetStrokeConfigFn             = void (*)(void* ctx, double hardness, int32_t a3, int32_t a4,
                                               uint64_t a5, uint64_t a6, uint64_t a7, uint64_t a8,
                                               uint64_t a9, uint64_t a10, uint64_t a11, uint64_t a12);
using FlatCircleSetHardnessFn       = void (*)(void* ctx, double hardness, int32_t a3, int32_t a4);
using BuildBrushPropFn              = void (*)(NativeShared* outBrushPropSp, NativeShared* propMapSp,
                                               NativeShared* subToolSp, double a4,
                                               uint64_t a5, uint64_t a6, uint64_t a7, uint64_t a8,
                                               uint64_t a9, uint64_t a10);

using ToolMgrGetInstanceFn       = NativeShared* (*)(NativeShared* out);
using ToolMgrGetSubToolFn        = NativeShared* (*)(void* toolMgr, NativeShared* out, int32_t mode);
using SubToolHasPropertyFn       = int (*)(void* subTool, int32_t propId);
using ToolMgrGetPropIntFn        = int (*)(void* toolMgr, int32_t propId, int32_t mode, int32_t* out);
using ToolMgrGetPropUIntFn       = int (*)(void* toolMgr, int32_t propId, int32_t mode, uint32_t* out);

using PwStrInitFn                = void* (*)(void* s);
using PwStrResizeFn              = wchar_t* (*)(void* s, int len);
using PwStrDestroyFn             = void* (*)(void* s);

using MixModeRowFn               = void (*)(void* ctx, int32_t x, int32_t len, int32_t y);
using CircleRowDispatchFn        = void (*)(void* ctx, int32_t x0, int32_t x1, int32_t y, uint32_t spanAlpha);
using PrepareWetMixFn            = void (*)(void* ctx);
using StrokeToLayerFn            = void (*)(void* comp, const int32_t* rect);
using AccessorMoveToFn           = void (*)(void* accessor, int32_t x, int32_t y);

constexpr int32_t kSubToolMode = 1;
constexpr int32_t kColorMixNormTransGroupId   = kPropColorMixNormTrans; // Shared non-zero +0xe0 groupId pairing 混合模式 (0x1e) & 通常化透明像素
constexpr int32_t kColorMixDefocusGroupId     = kPropColorMixDefocus;   // Shared non-zero +0xe0 groupId pairing 硬度 (0x406) & 轮廓散焦 & 应用到素材笔尖
constexpr wchar_t kIniSection[]           = L"ColorMix";
constexpr wchar_t kIniEnabledKey[]        = L"Enabled";
constexpr wchar_t kIniModesKey[]          = L"Modes";
constexpr wchar_t kIniNormTransKey[]      = L"NormTrans";
constexpr wchar_t kIniNormTransHiddenKey[]= L"NormTransHidden";
constexpr wchar_t kIniDefocusKey[]        = L"Defocus";
constexpr wchar_t kIniDefocusHiddenKey[]  = L"DefocusHidden";
constexpr wchar_t kIniDefocusMatHiddenKey[]= L"DefocusMatHidden";
constexpr wchar_t kIniSubToolParamsKey[]  = L"SubToolParams";
constexpr wchar_t kIniSelfMixKey[]        = L"SelfMixEnabled";
constexpr wchar_t kIniCarryKey[]          = L"CarryEnabled";
constexpr wchar_t kIniSelfMixGainKey[]    = L"SelfMixGain";
constexpr wchar_t kIniCarryPersistKey[]   = L"CarryPersistence";

// Global module state
unsigned char*                 gHost = nullptr;
CspProfileV2::ColorMixBinding gBinding{};
std::wstring                   gIniPath;

SRWLOCK           gStoreLock = SRWLOCK_INIT;
ModeStore         gStore{};
BoolStore         gNormTransStore{};
BoolStore         gNormTransHiddenStore{}; // SubTool keys where Eye ("在工具属性中显示") is toggled OFF (default visible)
DefocusStore      gDefocusStore{};
BoolStore         gDefocusHiddenStore{};    // Eye hidden keys for "轮廓散焦" (default visible in Tool Property? default hidden or visible -> default visible matches NormTrans!)
BoolStore         gDefocusMatHiddenStore{}; // Eye hidden keys for "应用到素材笔尖"
SubToolParamStore gSubToolParamStore{};

std::atomic<bool>     gSupported{false};
std::atomic<bool>     gHooksInstalled{false};
std::atomic<bool>     gRequested{false};
std::atomic<bool>     gEnabled{false};
std::atomic<bool>     gShuttingDown{false};
std::atomic<bool>     gStoreNonEmpty{false};
std::atomic<bool>     gNormTransNonEmpty{false};
std::atomic<bool>     gDefocusNonEmpty{false};
std::atomic<bool>     gBrushLabGpuActive{false};
std::atomic<uint32_t> gActiveMode{0};
std::atomic<bool>     gActiveNormTrans{false};
std::atomic<bool>     gActiveDefocusEnabled{false};
std::atomic<uint32_t> gActiveDefocusPct{25u};
std::atomic<bool>     gActiveDefocusApplyMat{false};
std::atomic<bool>     gActiveIsMaterialTip{false};
std::atomic<bool>     gActiveHasNativeHardness{false};
std::atomic<uint32_t> gActiveNativeHardnessPct{100u};
std::atomic<uint32_t> gActiveEffectiveSpacingQ15{0u}; // Q15 effective stroke spacing captured by HookBuildBrushProp (0 = unset)
std::atomic<bool>     gActiveHasMixColor{false};
std::atomic<bool>     gActiveHasMixAlpha{false};
std::atomic<uint32_t> gStrokeResetEpoch{1};
std::atomic<DWORD>    gUiThreadId{0};

// Global tuning knobs (loaded from [ColorMix] INI)
std::atomic<bool>     gSelfMixEnabled{true};
std::atomic<bool>     gCarryEnabled{true};
std::atomic<uint32_t> gSelfMixGainQ15{32768u};
std::atomic<uint32_t> gCarryPersistQ15{18022u}; // Default ColorMix bristle-carry Persistence = 55%
std::atomic<uint32_t> gBlendingQ15{14746u};     // Default ColorMix bristle-carry Blending    = 45%
std::atomic<uint32_t> gDilutionQ15{0u};         // Default ColorMix bristle-carry Dilution    = 0%
std::atomic<uint32_t> gMinPressureQ15{0u};      // Default ColorMix 0x2c660 MinPressure = 0%
std::atomic<int32_t>  gSoftOpaqueCapMode{-1};   // -1=auto (Brush OFF / WC ON), 0=OFF, 1=ON
std::atomic<bool>     gPressureBlend{false};    // Default OFF (opt-in via INI PressureBlend=1; CSP native Amount-of-paint effector handles pressure)
std::atomic<bool>     gPressureDilute{false};   // Default ColorMix pressure-dilution pressure->Dilution OFF
std::atomic<bool>     gKeepOpacity{false};      // Default ColorMix 0x3b5 Keep Opacity OFF
std::atomic<bool>     gNormTransNonTs{false};   // Default strict Porter-Duff [TS] (1 = ColorMix non-[TS] 8 special modes)
std::atomic<bool>     gLinkCspSliders{true};    // Default ON: 1:1 map CSP Color Mixing sliders (颜料量->100-Blending, 色彩延伸->Persistence)
std::atomic<uint32_t> gCadenceDQ15{4096u};      // Base spacing cadence (4096 = 0.125 D)
std::atomic<uint32_t> gMinCadenceDQ15{4096u};   // Soft-brush min cadence for adaptive cadence
std::atomic<uint32_t> gExtFlags{kExtFlagReservoir2D}; // kExtFlag* (default Scheme 2 GPU 2D Reservoir ON)
std::atomic<uint32_t> gReservoirDiffQ15{11469u}; // Scheme 2 lateral diffusion (default 35%)

// Resolved active-subtool lock-free parameters (updated on UI thread when active subtool or sliders change)
std::atomic<uint32_t> gActiveBlendingQ15{14746u};
std::atomic<uint32_t> gActivePersistQ15{18022u};
std::atomic<uint32_t> gActiveDilutionQ15{0u};
std::atomic<uint32_t> gActiveMinPressQ15{0u};
std::atomic<uint32_t> gActiveParamFlags{kStateFlagSoftOpaqueAuto | kStateFlagLinkCspSliders};

// UI-thread SubTool lookup cache
void*        gCachedSubToolObj         = nullptr;
std::wstring gCachedSubToolKey;
PaintMode    gCachedStoredMode         = PaintMode::Normal;
bool         gCachedNormTrans          = false;
DefocusConfig gCachedDefocus{};
bool         gCachedIsMaterialTip      = false;
int32_t      gLastNativeWaterColorType = -1;
bool         gLastHasUseWaterColor     = false;
int32_t      gLastUseWaterColor        = 1;
ULONGLONG    gLastUiRefreshTick        = 0;

uint32_t PctToQ15ZeroSentinel(int pct) noexcept {
    if (pct <= 0) return 0x80000000u;
    if (pct >= 100) return 32768u;
    return static_cast<uint32_t>((uint64_t(pct) * 32768ULL + 50ULL) / 100ULL);
}

uint32_t PctToQ15Plain(int pct) noexcept {
    if (pct <= 0) return 0u;
    if (pct >= 100) return 32768u;
    return static_cast<uint32_t>((uint64_t(pct) * 32768ULL + 50ULL) / 100ULL);
}

void PublishResolvedSubToolParams(
    const std::wstring& key,
    bool hasCspMixColor = false, int32_t cspMixColor = 55,
    bool hasCspColorExt = false, int32_t cspColorExt = 55,
    bool hasCspMixAlpha = false, int32_t cspMixAlpha = 100,
    bool hasMixAlphaPressure = false, int32_t mixAlphaPressMinPct = 0) noexcept
{
    SubToolParams ovr{};
    bool hasOvr = false;
    if (!key.empty()) {
        AcquireSRWLockShared(&gStoreLock);
        hasOvr = gSubToolParamStore.TryGet(key, ovr);
        ReleaseSRWLockShared(&gStoreLock);
    }
    const bool linkSliders = gLinkCspSliders.load(std::memory_order_acquire);
    uint32_t blQ15 = gBlendingQ15.load(std::memory_order_acquire);
    if (hasOvr && ovr.blendingPct >= 0) {
        blQ15 = PctToQ15ZeroSentinel(ovr.blendingPct);
    } else if (linkSliders && hasCspMixColor) {
        // Direct 1:1 inverse CSP Color Mixing slider mapping: 颜料量 (0..100) -> Blending = 100 - 颜料量
        const int pct = (std::max)(0, (std::min)(100, 100 - static_cast<int>(cspMixColor)));
        blQ15 = PctToQ15ZeroSentinel(pct);
    }
    uint32_t psQ15 = gCarryPersistQ15.load(std::memory_order_acquire);
    if (hasOvr && ovr.persistencePct >= 0) {
        psQ15 = PctToQ15ZeroSentinel(ovr.persistencePct);
    } else if (linkSliders && hasCspColorExt) {
        // Direct 1:1 CSP Color Mixing slider mapping: 色彩延伸 (0..100) -> Persistence (full 0..100% like ColorMix!)
        const int pct = (std::max)(0, (std::min)(100, static_cast<int>(cspColorExt)));
        psQ15 = PctToQ15ZeroSentinel(pct);
    }
    uint32_t dlQ15 = gDilutionQ15.load(std::memory_order_acquire);
    if (hasOvr && ovr.dilutionPct >= 0) {
        dlQ15 = PctToQ15Plain(ovr.dilutionPct);
    } else if (linkSliders && hasCspMixAlpha) {
        // Direct 1:1 inverse CSP Color Mixing slider mapping: 颜料浓度 (0..100) -> Dilution = 100 - 颜料浓度
        const int pct = (std::max)(0, (std::min)(100, 100 - static_cast<int>(cspMixAlpha)));
        dlQ15 = PctToQ15Plain(pct);
    }
    uint32_t mpQ15 = (hasOvr && ovr.minPressurePct >= 0)
        ? PctToQ15Plain(ovr.minPressurePct)
        : gMinPressureQ15.load(std::memory_order_acquire);

    const int32_t softMode = (hasOvr && ovr.softOpaqueCap >= 0)
        ? int32_t(ovr.softOpaqueCap)
        : gSoftOpaqueCapMode.load(std::memory_order_acquire);
    const bool pBlend = (hasOvr && ovr.pressureBlend >= 0)
        ? (ovr.pressureBlend != 0)
        : gPressureBlend.load(std::memory_order_acquire);
    bool pDilute = (hasOvr && ovr.pressureDilute >= 0)
        ? (ovr.pressureDilute != 0)
        : gPressureDilute.load(std::memory_order_acquire);
    if (linkSliders && (!hasOvr || ovr.pressureDilute < 0) && hasMixAlphaPressure) {
        pDilute = true;
        if ((!hasOvr || ovr.minPressurePct < 0) && mpQ15 == 0u && mixAlphaPressMinPct > 0) {
            mpQ15 = PctToQ15Plain((std::max)(0, (std::min)(95, static_cast<int>(mixAlphaPressMinPct))));
        }
    }
    const bool keepOp = (hasOvr && ovr.keepOpacity >= 0)
        ? (ovr.keepOpacity != 0)
        : gKeepOpacity.load(std::memory_order_acquire);

    uint32_t pFlags = 0u;
    if (softMode < 0)      pFlags |= kStateFlagSoftOpaqueAuto;
    else if (softMode > 0) pFlags |= kStateFlagSoftOpaqueCap;
    if (pBlend)  pFlags |= kStateFlagPressureBlend;
    if (pDilute) pFlags |= kStateFlagPressureDilute;
    if (keepOp)  pFlags |= kStateFlagKeepOpacity;
    if (gNormTransNonTs.load(std::memory_order_acquire)) pFlags |= kStateFlagNormTransNonTs;
    if (linkSliders) pFlags |= kStateFlagLinkCspSliders;
    if (hasOvr)  pFlags |= kStateFlagHasSubToolOvr;

    gActiveBlendingQ15.store(blQ15, std::memory_order_release);
    gActivePersistQ15.store(psQ15, std::memory_order_release);
    gActiveDilutionQ15.store(dlQ15, std::memory_order_release);
    gActiveMinPressQ15.store(mpQ15, std::memory_order_release);
    gActiveParamFlags.store(pFlags, std::memory_order_release);
}

// Hook originals
ToolPropPopupSetItemsFn     gOrigSetItems           = nullptr;
ToolPropPopupSetItemsFn     gOrigSetItemsAlt        = nullptr;
ToolPropPopupSetSelectedFn  gOrigSetSelected        = nullptr;
ToolPropPopupGetSelectedFn  gOrigGetSelected        = nullptr;
LoadIconFn                  gOrigLoadIcon           = nullptr;
CreateIconHandleFn          gCreateIconHandleFn     = nullptr;
std::atomic<bool>           gCustomIconsReady{false};
std::atomic<uint32_t>       gFallbackIconResId{0u};
std::mutex                  gCustomIconMutex;
NativeShared                gCachedVividIcon{};
NativeShared                gCachedDeepIcon{};
GetOrderedPropListFn          gOrigGetOrderedPropList       = nullptr;
GetPropDescMapFn              gOrigGetPropDescMap           = nullptr;
GetPropDescMapFn              gOrigGetPropDescMapWrap       = nullptr;
GetIndicatorMapFn             gOrigGetIndicatorMap          = nullptr;
ToolPropCheckBoxOnChangedFn   gOrigCheckBoxOnChanged        = nullptr;
ToolPropSliderOnChangedFn     gOrigSliderOnChanged          = nullptr;
OnSliderRowContextMenuFn      gOrigOnSliderRowContextMenu   = nullptr;
CopyVisibilityFn              gOrigCopyVisibility           = nullptr;
CopyValueFn                   gOrigCopyValue                = nullptr;
AtomGetIdFn                   gAtomGetIdFn                  = nullptr;
ToolPropRowMapGetFn           gResolvedRowMapGetFn          = nullptr;
uintptr_t                     gSliderCtxMenuRva             = 0u;
uintptr_t                     gWrapRetCopyVisRva            = 0u;
uintptr_t                     gWrapRetCopyValDetRva         = 0u;
uintptr_t                     gWrapRetCopyValPropRva        = 0u;
void*                         gAtomCopyVisGroupDesc         = nullptr;
void*                         gAtomCopyVisAllDesc           = nullptr;
void*                         gAtomCopyValGroupDesc         = nullptr;
void*                         gAtomCopyValAllDesc           = nullptr;
SliderGetValueFn              gSliderGetValueFn             = nullptr;
SliderSetValueFn              gSliderSetValueFn             = nullptr;
ToolPropRowGetCheckBoxFn      gGetRowCheckBoxFn             = nullptr;
ToolPropRowSetEnabledFn       gOrigRowSetEnabled1           = nullptr;
ToolPropRowSetEnabledFn       gOrigRowSetEnabled2           = nullptr;
ToolPropRowGetEffectorBtnFn   gGetEffectorBtnFn             = nullptr;
UpdateEyeButtonFn             gOrigUpdateEyeButton          = nullptr;
FindEyeCopyEntryFn            gOrigFindEyeCopyEntry         = nullptr;
RebuildPanelWidgetsFn         gOrigRebuildPanelWidgets      = nullptr;
SetCategorySliceRangeFn       gOrigSetCategorySliceRange    = nullptr;
ComputeCategoryPageSlicesFn   gOrigComputeCategoryPageSlices = nullptr;
BuildPropHelpWidgetsFn        gOrigBuildPropHelpWidgets     = nullptr;
SetLabelTextFn                gSetLabelTextFn               = nullptr;
GetPanelModelFn               gGetPanelModelFn              = nullptr;
bool                          gComputePageSlicesHookReady   = false;
bool                          gHelpBoxHookReady             = false;
NotifyToolPropLayoutChangedFn gNotifyToolPropLayoutChangedFn = nullptr;
SetDabParamsFn                gOrigSetDabParams             = nullptr;
SetStrokeConfigFn             gOrigSetStrokeConfig          = nullptr;
FlatCircleSetHardnessFn       gOrigFlatCircleSetHardness    = nullptr;
BuildBrushPropFn              gOrigBuildBrushProp           = nullptr;
uint32_t                      gBrushPropHardnessOff         = 0u;
uint32_t                      gBrushPropIntervalFracOff     = 0u;
uint32_t                      gBrushPropIntervalEffOff      = 0u;
uint32_t                      gBrushPropIntervalTypeOff     = 0u;
bool                          gDefocusUiReady               = false;
uint32_t                      gExecDabWetM1Off              = 0u;
uint32_t                      gExecDabWetM2Off              = 0u;
MixModeRowFn                  gOrigMixMode2                 = nullptr;
MixModeRowFn                  gOrigMixMode3                 = nullptr;
CircleRowDispatchFn           gOrigCircleRowDispatch        = nullptr;
PrepareWetMixFn               gOrigPrepareWetMix            = nullptr;
StrokeToLayerFn               gOrigStrokeToLayer            = nullptr;
AccessorMoveToFn              gAccessorMoveTo               = nullptr;
uint32_t                      gStlFlagOff                   = 0;
uint32_t                      gStlColorROff                 = 0;

HWND                        gUiSyncTimerHwnd        = nullptr;
constexpr UINT_PTR          kUiSyncTimerId          = 0x5A12u;
constexpr UINT              kUiSyncTimerMs          = 80u;
constexpr UINT_PTR          kIniSaveTimerId         = 0x5A13u;
constexpr UINT              kIniSaveDebounceMs      = 300u;

std::mutex                  gIniWriteMutex;
std::atomic<uint32_t>       gIniDirtyMask{0u};      // bit0=modes, bit1=normTrans, bit2=normTransHidden, bit3=defocus, bit4=defocusHidden, bit5=defocusMatHidden
std::atomic<bool>           gIniFlushInFlight{false};

thread_local bool gInSetItemsHook       = false;
thread_local bool gInStrokeToLayer      = false;
thread_local bool gInSyncPopups         = false;
thread_local bool gInSyncCheckBoxes     = false;
thread_local bool gInGetOrderedPropList = false;
thread_local bool gInGetPropDescMap       = false;
thread_local bool gInComputePageSlices    = false;
thread_local bool gAllowPropDescWrapInject = false;
thread_local bool gInGetIndicatorMap      = false;
thread_local bool gInRowSetEnabledHook  = false;
thread_local bool gInEyeCopyHook        = false;
thread_local bool gInSliderContextMenu  = false;
thread_local int  gCurRebuildDetailMode = -1; // -1 = outside RebuildPanelWidgets, 0 = Tool Property, 1 = Sub Tool Detail

// UI-thread caches of native row objects representing 混合模式 (0x1e), 通常化透明像素, 颜料浓度 (0x043b),
// and 硬度 (0x0406) / 轮廓散焦 / 应用到素材笔尖
struct PanelRowTriple {
    void* panelObj         = nullptr;
    void* compositeRowObj  = nullptr;
    void* normTransRowObj  = nullptr;
    void* mixAlphaRowObj   = nullptr;
    void* hardnessRowObj   = nullptr;
    void* defocusRowObj    = nullptr;
    void* defocusMatRowObj = nullptr;
};
std::vector<PanelRowTriple>     gTrackedPanelRows;
std::vector<void*>              gHardnessRowObjs;
std::vector<void*>              gDefocusRowObjs;
std::vector<void*>              gDefocusMatRowObjs;
std::unordered_map<void*, bool> gPanelHardnessNativeEnabled;
bool                            gLastHardnessNativeEnabled = true;

struct PatchedHardnessDescEntry {
    NativeWeak weak{};
    int32_t    origCheckPropId = 0;
    int32_t    origGroupId     = 0;
};
std::vector<PatchedHardnessDescEntry> gPatchedHardnessDescs;
struct PatchedWaterColorTipEntry {
    NativeWeak   weak{};
    NativeShared origTip{};
    void*        patchedTipObj = nullptr;
};
std::vector<PatchedWaterColorTipEntry> gPatchedWaterColorTips;
std::vector<void*>              gCompositeModeRowObjs;
std::vector<void*>              gNormTransRowObjs;
std::vector<void*>              gMixAlphaRowObjs;
std::unordered_map<void*, bool> gPanelCompositeEnabled;
bool                            gLastCompositeModeEnabled = true;
std::unordered_map<void*, bool> gPanelIsSubToolDetail;
std::vector<NativeWeak>         gPatchedBlendDescs;
bool                            gNormTransRowsDirty = true;

struct TrackedPopup {
    NativeWeak popupBtn{};
    NativeWeak propDesc{};
    bool       useAltSetItems = false;
};
std::mutex                gPopupMutex;
std::vector<TrackedPopup> gTrackedPopups;

std::mutex              gPanelMutex;
std::vector<NativeWeak> gTrackedPanels;

inline unsigned char* Bytes(void* p) noexcept {
    return static_cast<unsigned char*>(p);
}

inline const unsigned char* CBytes(const void* p) noexcept {
    return static_cast<const unsigned char*>(p);
}

template <class T>
inline T RawFn(uint32_t rva) noexcept {
    return reinterpret_cast<T>(gHost + rva);
}

// UDM PRO 4.0.5 BrushContext offset mapping (matches BrushSamplingKernel.h CtxOff)
inline size_t CtxOff(size_t offset) noexcept {
    if (!gBinding.isUdmHost || offset < 0x178u) return offset;
    if (offset >= 0x1f0u && offset < 0x238u) return offset - 0x1cu;
    return offset - 0x18u;
}

bool SafeCopyBytes(void* dst, const void* src, size_t n) noexcept {
    if (!dst || !src || n == 0) return false;
    __try {
        std::memcpy(dst, src, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

template <class T>
bool SafeRead(const void* base, size_t off, T& out) noexcept {
    if (!base) return false;
    return SafeCopyBytes(&out, CBytes(base) + off, sizeof(T));
}

template <class T>
T SafeLoadOr(const void* base, size_t off, T fallback = T{}) noexcept {
    T v = fallback;
    SafeRead(base, off, v);
    return v;
}

template <class T>
bool SafeWrite(void* base, size_t off, const T& val) noexcept {
    if (!base) return false;
    __try {
        std::memcpy(Bytes(base) + off, &val, sizeof(T));
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// ============================================================================
// MSVC std::shared_ptr / std::weak_ptr compatible refcount helpers
// ============================================================================
inline void ReleaseNative(NativeShared& sp) noexcept {
    void* ctrl = sp.control;
    sp.object = nullptr;
    sp.control = nullptr;
    if (!ctrl || !NativeReadable(ctrl, 0x10)) return;
    auto* uses = reinterpret_cast<volatile LONG*>(Bytes(ctrl) + 8);
    if (InterlockedDecrement(uses) == 0) {
        auto** vtbl = *reinterpret_cast<void(***)(void*)>(ctrl);
        if (vtbl && NativeReadable(vtbl, 0x18) && vtbl[1]) vtbl[1](ctrl);
        auto* weaks = reinterpret_cast<volatile LONG*>(Bytes(ctrl) + 12);
        if (InterlockedDecrement(weaks) == 0) {
            if (vtbl && NativeReadable(vtbl, 0x18) && vtbl[2]) vtbl[2](ctrl);
        }
    }
}

inline NativeWeak RetainWeak(const NativeShared& sp) noexcept {
    NativeWeak w{};
    if (!sp.object || !sp.control || !NativeReadable(sp.control, 0x10)) return w;
    InterlockedIncrement(reinterpret_cast<volatile LONG*>(Bytes(sp.control) + 12));
    w.object = sp.object;
    w.control = sp.control;
    return w;
}

inline void ReleaseWeak(NativeWeak& w) noexcept {
    void* ctrl = w.control;
    w.object = nullptr;
    w.control = nullptr;
    if (!ctrl || !NativeReadable(ctrl, 0x10)) return;
    auto* weaks = reinterpret_cast<volatile LONG*>(Bytes(ctrl) + 12);
    if (InterlockedDecrement(weaks) == 0) {
        auto** vtbl = *reinterpret_cast<void(***)(void*)>(ctrl);
        if (vtbl && NativeReadable(vtbl, 0x18) && vtbl[2]) vtbl[2](ctrl);
    }
}

inline NativeShared LockWeak(const NativeWeak& w) noexcept {
    NativeShared sp{};
    if (!w.object || !w.control || !NativeReadable(w.control, 0x10)) return sp;
    auto* uses = reinterpret_cast<volatile LONG*>(Bytes(w.control) + 8);
    for (;;) {
        LONG cur = *uses;
        if (cur <= 0) return sp;
        if (InterlockedCompareExchange(uses, cur + 1, cur) == cur) {
            sp.object = w.object;
            sp.control = w.control;
            return sp;
        }
    }
}

// ============================================================================
// Custom MSVC _Ref_count_base-compatible control blocks (100% matching CRT!)
// ============================================================================
// 1. PWString wrapper block (PWString destroyed by CSP, block freed by CSPPlusCore).
struct CustomPwStrBlock {
    void* const*  vtable = nullptr;
    volatile LONG uses   = 1;
    volatile LONG weaks  = 1;
    alignas(16) uint8_t pwStrBuf[0x60]{};
};

void* CustomPwStrScalarDtor(void* self, uint32_t flags) noexcept {
    if ((flags & 1u) != 0u && self) delete static_cast<CustomPwStrBlock*>(self);
    return self;
}
void CustomPwStrDestroyObj(void* self) noexcept {
    auto* blk = static_cast<CustomPwStrBlock*>(self);
    if (!blk || !gHost || !gBinding.rvaPwStringDestroy) return;
    __try { RawFn<PwStrDestroyFn>(gBinding.rvaPwStringDestroy)(blk->pwStrBuf); }
    __except (EXCEPTION_EXECUTE_HANDLER) {}
}
void CustomPwStrDeleteThis(void* self) noexcept { delete static_cast<CustomPwStrBlock*>(self); }
void* CustomBlockGetDeleter(void*, const void*) noexcept { return nullptr; }

void* const kCustomPwStrVtable[4] = {
    reinterpret_cast<void*>(&CustomPwStrScalarDtor),
    reinterpret_cast<void*>(&CustomPwStrDestroyObj),
    reinterpret_cast<void*>(&CustomPwStrDeleteThis),
    reinterpret_cast<void*>(&CustomBlockGetDeleter),
};

NativeShared MakeNativePwStringShared(const wchar_t* text) noexcept {
    NativeShared sp{};
    if (!gHost || !gBinding.rvaPwStringInit || !gBinding.rvaPwStringResize || !text) return sp;
    auto* blk = new (std::nothrow) CustomPwStrBlock{};
    if (!blk) return sp;
    blk->vtable = kCustomPwStrVtable;
    blk->uses = 1;
    blk->weaks = 1;
    bool ok = false;
    __try {
        RawFn<PwStrInitFn>(gBinding.rvaPwStringInit)(blk->pwStrBuf);
        const int len = static_cast<int>(wcslen(text));
        if (len > 0) {
            wchar_t* dst = RawFn<PwStrResizeFn>(gBinding.rvaPwStringResize)(blk->pwStrBuf, len);
            if (dst) {
                std::memcpy(dst, text, static_cast<size_t>(len) * sizeof(wchar_t));
                ok = true;
            }
        } else {
            ok = true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
    }
    if (!ok) {
        delete blk;
        return sp;
    }
    sp.object = blk->pwStrBuf;
    sp.control = blk;
    return sp;
}

// 2. Synthetic PropDesc control block for native CheckBox & Slider/Indicator rows.
struct CustomSynthPropDescBlock {
    void* const*  vtable = nullptr;
    volatile LONG uses   = 1;
    volatile LONG weaks  = 1;
    alignas(16) uint8_t descBytes[0x200]{};
    NativeShared  labelSp{};
    NativeShared  tipSp{};
    int32_t       eyePropId = kPropColorMixNormTrans;
};

void* CustomSynthPropDescScalarDtor(void* self, uint32_t flags) noexcept {
    if ((flags & 1u) != 0u && self) delete static_cast<CustomSynthPropDescBlock*>(self);
    return self;
}
void CustomSynthPropDescDestroyObj(void* self) noexcept {
    auto* blk = static_cast<CustomSynthPropDescBlock*>(self);
    if (!blk) return;
    ReleaseNative(blk->labelSp);
    ReleaseNative(blk->tipSp);
    std::memset(blk->descBytes + 0x18u, 0, sizeof(NativeShared));
    std::memset(blk->descBytes + 0x28u, 0, sizeof(NativeShared));
    std::memset(blk->descBytes + 0x80u, 0, sizeof(void*) * 3u);
}
void CustomSynthPropDescDeleteThis(void* self) noexcept { delete static_cast<CustomSynthPropDescBlock*>(self); }

void* const kCustomSynthPropDescVtable[4] = {
    reinterpret_cast<void*>(&CustomSynthPropDescScalarDtor),
    reinterpret_cast<void*>(&CustomSynthPropDescDestroyObj),
    reinterpret_cast<void*>(&CustomSynthPropDescDeleteThis),
    reinterpret_cast<void*>(&CustomBlockGetDeleter),
};

NativeShared MakeSynthNormTransPropDesc(const void* blendModePropDesc, int32_t sharedGroupId) noexcept {
    NativeShared sp{};
    NativeShared lbl = MakeNativePwStringShared(kLabelNormTrans);
    if (!lbl.object) return sp;
    NativeShared tip = MakeNativePwStringShared(kTipNormTrans);
    auto* blk = new (std::nothrow) CustomSynthPropDescBlock{};
    if (!blk) {
        ReleaseNative(lbl);
        ReleaseNative(tip);
        return sp;
    }
    blk->vtable    = kCustomSynthPropDescVtable;
    blk->uses      = 1;
    blk->weaks     = 1;
    blk->eyePropId = kPropColorMixNormTrans;
    std::memset(blk->descBytes, 0, sizeof(blk->descBytes));

    // Verified PropDesc layout across CSP 5.2.1 / 5.2.0 / 5.1.5 / UDM 4.0.5:
    //   +0x00: int32_t propId      = kPropColorMixNormTrans (0x005a1201, positive!)
    //   +0x04: int32_t widgetType  = 3 (PWCheckBox)
    //   +0x08: uint32_t flags0     = 0
    //   +0x0c: uint32_t flags1     = copied from 0x1e with bits 0..1 cleared (enables native Eye + CopyVal + CopyVis!)
    //   +0x18: NativeShared label  = PWString* L"通常化透明像素"
    //   +0x28: NativeShared tip    = PWString* bottom description bar text in Sub Tool Detail
    //   +0x80: std::vector<int32_t> eyeCopyPropIds = { kPropColorMixNormTrans } (creates native Eye + Copy buttons!)
    //   +0xe0: int32_t groupId     = sharedGroupId (matches 0x1e so NO horizontal divider sits above 通常化透明像素!)
    //   +0xf0: int32_t subGroupId  = copied from 0x1e
    //   +0xf4: int32_t categoryId  = copied from 0x1e (places checkbox inside Ink category!)
    const int32_t propId     = kPropColorMixNormTrans;
    const int32_t widgetType = 3;
    uint32_t flags1     = 0u;
    int32_t  subGroupId = 0;
    int32_t  categoryId = 0;
    if (blendModePropDesc && NativeReadable(blendModePropDesc, 0x100u)) {
        SafeRead(blendModePropDesc, 0x0cu, flags1);
        SafeRead(blendModePropDesc, 0xf0u, subGroupId);
        SafeRead(blendModePropDesc, 0xf4u, categoryId);
    }
    flags1 &= ~3u; // Clear bit 0 (Eye/CopyVis) & bit 1 (CopyVal) so native Copy submenu is enabled!
    int32_t* eyeVec[3] = { &blk->eyePropId, &blk->eyePropId + 1, &blk->eyePropId + 1 };
    std::memcpy(blk->descBytes + 0x00u, &propId, sizeof(propId));
    std::memcpy(blk->descBytes + 0x04u, &widgetType, sizeof(widgetType));
    std::memcpy(blk->descBytes + 0x0cu, &flags1, sizeof(flags1));
    std::memcpy(blk->descBytes + 0x18u, &lbl, sizeof(lbl));
    if (tip.object) std::memcpy(blk->descBytes + 0x28u, &tip, sizeof(tip));
    std::memcpy(blk->descBytes + 0x80u, eyeVec, sizeof(eyeVec));
    std::memcpy(blk->descBytes + 0xe0u, &sharedGroupId, sizeof(sharedGroupId));
    std::memcpy(blk->descBytes + 0xf0u, &subGroupId, sizeof(subGroupId));
    std::memcpy(blk->descBytes + 0xf4u, &categoryId, sizeof(categoryId));
    blk->labelSp = lbl; // owned by blk, released in DestroyObj
    blk->tipSp   = tip;

    sp.object = blk->descBytes;
    sp.control = blk;
    return sp;
}

NativeShared MakeSynthDefocusPropDesc(const void* hardnessPropDesc, int32_t sharedGroupId) noexcept {
    NativeShared sp{};
    NativeShared lbl = MakeNativePwStringShared(kLabelDefocus);
    if (!lbl.object) return sp;
    NativeShared tip = MakeNativePwStringShared(kTipDefocus);
    auto* blk = new (std::nothrow) CustomSynthPropDescBlock{};
    if (!blk) {
        ReleaseNative(lbl);
        ReleaseNative(tip);
        return sp;
    }
    blk->vtable    = kCustomSynthPropDescVtable;
    blk->uses      = 1;
    blk->weaks     = 1;
    blk->eyePropId = kPropColorMixDefocus;
    std::memset(blk->descBytes, 0, sizeof(blk->descBytes));

    // Verified wt=0 (Slider / 5-Stop Indicator) PropDesc layout across CSP 5.2.1 & UDM 4.0.5:
    //   +0x00: int32_t propId       = kPropColorMixDefocus (0x005a1202)
    //   +0x04: int32_t widgetType   = 0 (PWSlider with native right-click Indicator<->Slider toggle)
    //   +0x08: uint32_t flags0      = copied from BrushHardness (0x0406), keeping native slider/input flags
    //   +0x0c: uint32_t flags1      = copied from 0x0406 with bits 0..1 cleared (enables native Eye + CopyVal + CopyVis)
    //   +0x10: int32_t checkPropId  = kPropColorMixDefocusEnable (0x005a1204 -> creates native leading CheckBox!)
    //   +0x14: int32_t effectorId   = 0
    //   +0x18: NativeShared label   = PWString* L"轮廓散焦"
    //   +0x28: NativeShared tip     = PWString* bottom description bar text in Sub Tool Detail
    //   +0x50: double minVal        = 1.0 (matches native BrushHardness 0x0406 min=1..100)
    //   +0x58: double maxVal        = 100.0
    //   +0x60: int32_t decimals     = 0 (copied from 0x0406)
    //   +0x80: std::vector<int32_t> eyeCopyPropIds = { kPropColorMixDefocus }
    //   +0xe0: int32_t groupId      = sharedGroupId (same group as 硬度 & 应用到素材笔尖 -> no divider line!)
    //   +0xf0: int32_t subGroupId   = copied from 0x0406
    //   +0xf4: int32_t categoryId   = copied from 0x0406 (Brush tip category)
    const int32_t propId      = kPropColorMixDefocus;
    const int32_t widgetType  = 0;
    const int32_t checkPropId = kPropColorMixDefocusEnable;
    uint32_t flags0     = 0u;
    uint32_t flags1     = 0u;
    int32_t  decimals   = 0;
    int32_t  subGroupId = 0;
    int32_t  categoryId = 0;
    if (hardnessPropDesc && NativeReadable(hardnessPropDesc, 0x100u)) {
        SafeRead(hardnessPropDesc, 0x08u, flags0);
        SafeRead(hardnessPropDesc, 0x0cu, flags1);
        SafeRead(hardnessPropDesc, 0x60u, decimals);
        SafeRead(hardnessPropDesc, 0xf0u, subGroupId);
        SafeRead(hardnessPropDesc, 0xf4u, categoryId);
    }
    flags0 &= ~(0x40000u | 0x700u | 0x4u); // Standard 2-state leading checkbox + pure integer 1..100 scale (no mm/px unit)
    flags0 |= 0x4000u;                     // Native horizontal slider bar with right-click Indicator support
    flags1 &= ~3u;                         // Clear bit 0 (Eye/CopyVis) & bit 1 (CopyVal) so native Copy submenu is enabled!
    decimals = 0;
    const double minVal = double(kDefocusMinPct);
    const double maxVal = double(kDefocusMaxPct);
    int32_t* eyeVec[3] = { &blk->eyePropId, &blk->eyePropId + 1, &blk->eyePropId + 1 };
    std::memcpy(blk->descBytes + 0x00u, &propId, sizeof(propId));
    std::memcpy(blk->descBytes + 0x04u, &widgetType, sizeof(widgetType));
    std::memcpy(blk->descBytes + 0x08u, &flags0, sizeof(flags0));
    std::memcpy(blk->descBytes + 0x0cu, &flags1, sizeof(flags1));
    std::memcpy(blk->descBytes + 0x10u, &checkPropId, sizeof(checkPropId));
    std::memcpy(blk->descBytes + 0x18u, &lbl, sizeof(lbl));
    if (tip.object) std::memcpy(blk->descBytes + 0x28u, &tip, sizeof(tip));
    std::memcpy(blk->descBytes + 0x50u, &minVal, sizeof(minVal));
    std::memcpy(blk->descBytes + 0x58u, &maxVal, sizeof(maxVal));
    std::memcpy(blk->descBytes + 0x60u, &decimals, sizeof(decimals));
    std::memcpy(blk->descBytes + 0x80u, eyeVec, sizeof(eyeVec));
    std::memcpy(blk->descBytes + 0xe0u, &sharedGroupId, sizeof(sharedGroupId));
    std::memcpy(blk->descBytes + 0xf0u, &subGroupId, sizeof(subGroupId));
    std::memcpy(blk->descBytes + 0xf4u, &categoryId, sizeof(categoryId));
    blk->labelSp = lbl;
    blk->tipSp   = tip;

    sp.object  = blk->descBytes;
    sp.control = blk;
    return sp;
}

NativeShared MakeSynthDefocusMaterialPropDesc(const void* hardnessPropDesc, int32_t sharedGroupId) noexcept {
    NativeShared sp{};
    NativeShared lbl = MakeNativePwStringShared(kLabelDefocusMaterial);
    if (!lbl.object) return sp;
    NativeShared tip = MakeNativePwStringShared(kTipDefocusMaterial);
    auto* blk = new (std::nothrow) CustomSynthPropDescBlock{};
    if (!blk) {
        ReleaseNative(lbl);
        ReleaseNative(tip);
        return sp;
    }
    blk->vtable    = kCustomSynthPropDescVtable;
    blk->uses      = 1;
    blk->weaks     = 1;
    blk->eyePropId = kPropColorMixDefocusMaterial;
    std::memset(blk->descBytes, 0, sizeof(blk->descBytes));

    const int32_t propId     = kPropColorMixDefocusMaterial;
    const int32_t widgetType = 3; // PWCheckBox
    uint32_t flags1     = 0u;
    int32_t  subGroupId = 0;
    int32_t  categoryId = 0;
    if (hardnessPropDesc && NativeReadable(hardnessPropDesc, 0x100u)) {
        SafeRead(hardnessPropDesc, 0x0cu, flags1);
        SafeRead(hardnessPropDesc, 0xf0u, subGroupId);
        SafeRead(hardnessPropDesc, 0xf4u, categoryId);
    }
    flags1 &= ~3u;
    int32_t* eyeVec[3] = { &blk->eyePropId, &blk->eyePropId + 1, &blk->eyePropId + 1 };
    std::memcpy(blk->descBytes + 0x00u, &propId, sizeof(propId));
    std::memcpy(blk->descBytes + 0x04u, &widgetType, sizeof(widgetType));
    std::memcpy(blk->descBytes + 0x0cu, &flags1, sizeof(flags1));
    std::memcpy(blk->descBytes + 0x18u, &lbl, sizeof(lbl));
    if (tip.object) std::memcpy(blk->descBytes + 0x28u, &tip, sizeof(tip));
    std::memcpy(blk->descBytes + 0x80u, eyeVec, sizeof(eyeVec));
    std::memcpy(blk->descBytes + 0xe0u, &sharedGroupId, sizeof(sharedGroupId));
    std::memcpy(blk->descBytes + 0xf0u, &subGroupId, sizeof(subGroupId));
    std::memcpy(blk->descBytes + 0xf4u, &categoryId, sizeof(categoryId));
    blk->labelSp = lbl;
    blk->tipSp   = tip;

    sp.object  = blk->descBytes;
    sp.control = blk;
    return sp;
}

void TrackPatchedHardnessDescOnUiThread(
    const NativeShared& hardnessDesc, int32_t origCheckPropId, int32_t origGroupId) noexcept
{
    if (!hardnessDesc.object || !hardnessDesc.control) return;
    size_t write = 0;
    bool found = false;
    for (size_t i = 0; i < gPatchedHardnessDescs.size(); ++i) {
        NativeShared alive = LockWeak(gPatchedHardnessDescs[i].weak);
        if (alive.object) {
            if (alive.object == hardnessDesc.object) found = true;
            if (write != i) gPatchedHardnessDescs[write] = gPatchedHardnessDescs[i];
            ++write;
            ReleaseNative(alive);
        } else {
            ReleaseWeak(gPatchedHardnessDescs[i].weak);
        }
    }
    gPatchedHardnessDescs.resize(write);
    if (!found && gPatchedHardnessDescs.size() < 32) {
        PatchedHardnessDescEntry e{};
        e.weak            = RetainWeak(hardnessDesc);
        e.origCheckPropId = origCheckPropId;
        e.origGroupId     = origGroupId;
        gPatchedHardnessDescs.push_back(e);
    }
}

void RestorePatchedHardnessDescsOnUiThread() noexcept {
    for (auto& e : gPatchedHardnessDescs) {
        NativeShared alive = LockWeak(e.weak);
        if (alive.object && NativeReadable(alive.object, 0xe8u)) {
            int32_t curCheck = 0;
            if (SafeRead(alive.object, 0x10u, curCheck) && curCheck == kPropColorMixHardnessEnable) {
                SafeWrite<int32_t>(alive.object, 0x10u, e.origCheckPropId);
            }
            int32_t curGroup = 0;
            if (SafeRead(alive.object, 0xe0u, curGroup) && curGroup == kColorMixDefocusGroupId) {
                SafeWrite<int32_t>(alive.object, 0xe0u, e.origGroupId);
            }
        }
        ReleaseNative(alive);
        ReleaseWeak(e.weak);
    }
    gPatchedHardnessDescs.clear();
}

void TrackPatchedBlendDescOnUiThread(const NativeShared& blendDesc) noexcept {
    if (!blendDesc.object || !blendDesc.control) return;
    size_t write = 0;
    bool found = false;
    for (size_t i = 0; i < gPatchedBlendDescs.size(); ++i) {
        NativeShared alive = LockWeak(gPatchedBlendDescs[i]);
        if (alive.object) {
            if (alive.object == blendDesc.object) found = true;
            if (write != i) gPatchedBlendDescs[write] = gPatchedBlendDescs[i];
            ++write;
            ReleaseNative(alive);
        } else {
            ReleaseWeak(gPatchedBlendDescs[i]);
        }
    }
    gPatchedBlendDescs.resize(write);
    if (!found && gPatchedBlendDescs.size() < 32) {
        gPatchedBlendDescs.push_back(RetainWeak(blendDesc));
    }
}

void RestorePatchedBlendDescsOnUiThread() noexcept {
    for (auto& w : gPatchedBlendDescs) {
        NativeShared alive = LockWeak(w);
        if (alive.object && NativeReadable(alive.object, 0xe8u)) {
            int32_t curGroup = 0;
            if (SafeRead(alive.object, 0xe0u, curGroup) && curGroup == kColorMixNormTransGroupId) {
                SafeWrite<int32_t>(alive.object, 0xe0u, 0);
            }
        }
        ReleaseNative(alive);
        ReleaseWeak(w);
    }
    gPatchedBlendDescs.clear();
}

void TrackPatchedWaterColorTipOnUiThread(
    const NativeShared& wcDesc, NativeShared origTipOwnershipTransfer, void* patchedTipObj) noexcept
{
    if (!wcDesc.object || !wcDesc.control) {
        ReleaseNative(origTipOwnershipTransfer);
        return;
    }
    size_t write = 0;
    bool found = false;
    for (size_t i = 0; i < gPatchedWaterColorTips.size(); ++i) {
        NativeShared alive = LockWeak(gPatchedWaterColorTips[i].weak);
        if (alive.object) {
            if (alive.object == wcDesc.object) found = true;
            if (write != i) gPatchedWaterColorTips[write] = gPatchedWaterColorTips[i];
            ++write;
            ReleaseNative(alive);
        } else {
            ReleaseNative(gPatchedWaterColorTips[i].origTip);
            ReleaseWeak(gPatchedWaterColorTips[i].weak);
        }
    }
    gPatchedWaterColorTips.resize(write);
    if (!found && gPatchedWaterColorTips.size() < 32) {
        PatchedWaterColorTipEntry e{};
        e.weak          = RetainWeak(wcDesc);
        e.origTip       = origTipOwnershipTransfer;
        e.patchedTipObj = patchedTipObj;
        gPatchedWaterColorTips.push_back(e);
    } else {
        ReleaseNative(origTipOwnershipTransfer);
    }
}

void RestorePatchedWaterColorTipsOnUiThread() noexcept {
    for (auto& e : gPatchedWaterColorTips) {
        NativeShared alive = LockWeak(e.weak);
        bool restored = false;
        if (alive.object && NativeReadable(alive.object, 0x38u)) {
            NativeShared curTip{};
            if (SafeRead(alive.object, 0x28u, curTip) && curTip.object == e.patchedTipObj) {
                if (SafeWrite(alive.object, 0x28u, e.origTip)) {
                    e.origTip = {};
                    ReleaseNative(curTip);
                    restored = true;
                }
            }
        }
        if (!restored) ReleaseNative(e.origTip);
        ReleaseNative(alive);
        ReleaseWeak(e.weak);
    }
    gPatchedWaterColorTips.clear();
}

// 3. Cloned read-only std::vector<Entry32> control block (holds original vector ref alive!).
struct CustomEntryVecBlock {
    void* const*  vtable = nullptr;
    volatile LONG uses   = 1;
    volatile LONG weaks  = 1;
    NativePropListVector               vecHeader{};
    std::vector<NativePropListEntry32> entries;
    NativeShared                       origVecSp{};
};

void* CustomEntryVecScalarDtor(void* self, uint32_t flags) noexcept {
    if ((flags & 1u) != 0u && self) delete static_cast<CustomEntryVecBlock*>(self);
    return self;
}
void CustomEntryVecDestroyObj(void* self) noexcept {
    auto* blk = static_cast<CustomEntryVecBlock*>(self);
    if (!blk) return;
    blk->entries.clear();
    blk->vecHeader = {};
    ReleaseNative(blk->origVecSp);
}
void CustomEntryVecDeleteThis(void* self) noexcept { delete static_cast<CustomEntryVecBlock*>(self); }

void* const kCustomEntryVecVtable[4] = {
    reinterpret_cast<void*>(&CustomEntryVecScalarDtor),
    reinterpret_cast<void*>(&CustomEntryVecDestroyObj),
    reinterpret_cast<void*>(&CustomEntryVecDeleteThis),
    reinterpret_cast<void*>(&CustomBlockGetDeleter),
};

// 4. Cloned read-only MSVC std::map<int32_t, NativeShared> control block (holds origMapSp + synthPropDescs!).
struct CustomPropMapBlock {
    void* const*  vtable = nullptr;
    volatile LONG uses   = 1;
    volatile LONG weaks  = 1;
    NativePropMapHeader            mapHeader{};
    NativePropMapNode              head{};
    std::vector<NativePropMapNode> nodes;
    NativeShared                   origMapSp{};
    std::vector<NativeShared>      synthDescs;
};

void* CustomPropMapScalarDtor(void* self, uint32_t flags) noexcept {
    if ((flags & 1u) != 0u && self) delete static_cast<CustomPropMapBlock*>(self);
    return self;
}
void CustomPropMapDestroyObj(void* self) noexcept {
    auto* blk = static_cast<CustomPropMapBlock*>(self);
    if (!blk) return;
    blk->nodes.clear();
    blk->mapHeader = {};
    for (auto& sp : blk->synthDescs) ReleaseNative(sp);
    blk->synthDescs.clear();
    ReleaseNative(blk->origMapSp);
}
void CustomPropMapDeleteThis(void* self) noexcept { delete static_cast<CustomPropMapBlock*>(self); }

void* const kCustomPropMapVtable[4] = {
    reinterpret_cast<void*>(&CustomPropMapScalarDtor),
    reinterpret_cast<void*>(&CustomPropMapDestroyObj),
    reinterpret_cast<void*>(&CustomPropMapDeleteThis),
    reinterpret_cast<void*>(&CustomBlockGetDeleter),
};

// 5. Cloned read-only MSVC std::map<int32_t, IndicatorConfig48> control block for GetIndicatorMap
//    (verified node layout on CSP 5.2.1 @ 0x11ae9e1/0x11c16f0 & UDM 4.0.5 @ 0xf1e1b9/0xf2e001: size = 0x58).
struct NativeIndicatorConfig48 {
    double  stops[5]{ 1.0, 8.0, 25.0, 50.0, 100.0 }; // +0x00..+0x27
    int32_t displayAsIndicator = 0;                   // +0x28 (0=Slider, 1=5-stop Indicator)
    int32_t padTail            = 0;                   // +0x2c
};
static_assert(sizeof(NativeIndicatorConfig48) == 0x30, "NativeIndicatorConfig48 must be 48 bytes");

struct NativeIndicatorNode {
    NativeIndicatorNode*    left   = nullptr; // +0x00
    NativeIndicatorNode*    parent = nullptr; // +0x08
    NativeIndicatorNode*    right  = nullptr; // +0x10
    uint8_t                 color  = 1;       // +0x18
    uint8_t                 isnil  = 0;       // +0x19
    uint8_t                 pad[6]{};         // +0x1a..+0x1f
    int32_t                 key    = 0;       // +0x20
    int32_t                 padKey = 0;       // +0x24
    NativeIndicatorConfig48 val{};            // +0x28..+0x57
};
static_assert(sizeof(NativeIndicatorNode) == 0x58, "NativeIndicatorNode must be 88 bytes");

struct NativeIndicatorMapHeader {
    NativeIndicatorNode* head = nullptr; // +0x00
    size_t               size = 0;       // +0x08
};
static_assert(sizeof(NativeIndicatorMapHeader) == 0x10, "NativeIndicatorMapHeader must be 16 bytes");

struct CustomIndicatorMapBlock {
    void* const*  vtable = nullptr;
    volatile LONG uses   = 1;
    volatile LONG weaks  = 1;
    NativeIndicatorMapHeader         mapHeader{};
    NativeIndicatorNode              head{};
    std::vector<NativeIndicatorNode> nodes;
    NativeShared                     origMapSp{};
};

void* CustomIndicatorMapScalarDtor(void* self, uint32_t flags) noexcept {
    if ((flags & 1u) != 0u && self) delete static_cast<CustomIndicatorMapBlock*>(self);
    return self;
}
void CustomIndicatorMapDestroyObj(void* self) noexcept {
    auto* blk = static_cast<CustomIndicatorMapBlock*>(self);
    if (!blk) return;
    blk->nodes.clear();
    blk->mapHeader = {};
    ReleaseNative(blk->origMapSp);
}
void CustomIndicatorMapDeleteThis(void* self) noexcept { delete static_cast<CustomIndicatorMapBlock*>(self); }

void* const kCustomIndicatorMapVtable[4] = {
    reinterpret_cast<void*>(&CustomIndicatorMapScalarDtor),
    reinterpret_cast<void*>(&CustomIndicatorMapDestroyObj),
    reinterpret_cast<void*>(&CustomIndicatorMapDeleteThis),
    reinterpret_cast<void*>(&CustomBlockGetDeleter),
};

NativeIndicatorNode* BuildBalancedIndicatorMapRec(
    std::vector<NativeIndicatorNode>& nodes,
    NativeIndicatorNode* head,
    const std::vector<std::pair<int32_t, NativeIndicatorConfig48>>& sorted,
    int lo, int hi, NativeIndicatorNode* parent) noexcept
{
    if (lo > hi) return head;
    const int mid = lo + ((hi - lo) >> 1);
    NativeIndicatorNode* n = &nodes[size_t(mid)];
    n->parent = parent;
    n->color  = 1;
    n->isnil  = 0;
    n->key    = sorted[size_t(mid)].first;
    n->padKey = 0;
    n->val    = sorted[size_t(mid)].second;
    n->left   = BuildBalancedIndicatorMapRec(nodes, head, sorted, lo, mid - 1, n);
    n->right  = BuildBalancedIndicatorMapRec(nodes, head, sorted, mid + 1, hi, n);
    return n;
}

bool SafeCollectIndicatorMapEntries(
    const void* mapObj,
    std::vector<std::pair<int32_t, NativeIndicatorConfig48>>& outEntries) noexcept
{
    outEntries.clear();
    if (!mapObj) return true;
    __try {
        NativeIndicatorMapHeader hdr{};
        if (!SafeCopyBytes(&hdr, mapObj, sizeof(hdr)) || !hdr.head || hdr.size > 4096 ||
            !NativeReadable(hdr.head, sizeof(NativeIndicatorNode))) {
            return false;
        }
        if (hdr.size == 0) return true;
        outEntries.reserve(hdr.size + 1u);
        const NativeIndicatorNode* cur = hdr.head->left;
        size_t visited = 0;
        while (cur && cur != hdr.head && visited < hdr.size) {
            if (!NativeReadable(cur, sizeof(NativeIndicatorNode)) || cur->isnil) return false;
            outEntries.emplace_back(cur->key, cur->val);
            ++visited;
            if (cur->right && NativeReadable(cur->right, sizeof(NativeIndicatorNode)) && !cur->right->isnil) {
                cur = cur->right;
                for (int d = 0; d < 64 && cur->left && NativeReadable(cur->left, sizeof(NativeIndicatorNode)) && !cur->left->isnil; ++d) {
                    cur = cur->left;
                }
            } else {
                const NativeIndicatorNode* p = cur->parent;
                for (int d = 0; d < 64 && p && NativeReadable(p, sizeof(NativeIndicatorNode)) && !p->isnil && cur == p->right; ++d) {
                    cur = p;
                    p = p->parent;
                }
                cur = p;
            }
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        outEntries.clear();
        return false;
    }
}

// Safe read-only lookup in a native MSVC std::map<int32_t, NativeShared>
bool LookupNativePropMap(const void* mapObj, int32_t key, NativeShared& outVal, bool retainOut) noexcept {
    outVal = {};
    if (!mapObj || !NativeReadable(mapObj, sizeof(NativePropMapHeader))) return false;
    NativePropMapHeader hdr{};
    if (!SafeCopyBytes(&hdr, mapObj, sizeof(hdr))) return false;
    if (!hdr.head || hdr.size == 0 || hdr.size > 4096 || !NativeReadable(hdr.head, sizeof(NativePropMapNode))) {
        return false;
    }
    const NativePropMapNode* cur = nullptr;
    if (!SafeRead(hdr.head, offsetof(NativePropMapNode, parent), cur)) return false;
    const NativePropMapNode* cand = hdr.head;
    for (int depth = 0; depth < 64 && cur && NativeReadable(cur, sizeof(NativePropMapNode)); ++depth) {
        if (cur->isnil) break;
        if (cur->key < key) {
            cur = cur->right;
        } else {
            cand = cur;
            cur = cur->left;
        }
    }
    if (!cand || cand == hdr.head || !NativeReadable(cand, sizeof(NativePropMapNode))) return false;
    if (cand->isnil || cand->key != key) return false;
    outVal = retainOut ? RetainNative(cand->val) : cand->val;
    return outVal.object != nullptr;
}

// Build balanced binary search tree in blk->nodes (pre-sized to sorted.size()).
NativePropMapNode* BuildBalancedPropMapRec(
    std::vector<NativePropMapNode>& nodes,
    NativePropMapNode* head,
    const std::vector<std::pair<int32_t, NativeShared>>& sorted,
    int lo, int hi, NativePropMapNode* parent) noexcept
{
    if (lo > hi) return head;
    const int mid = lo + ((hi - lo) >> 1);
    NativePropMapNode* n = &nodes[size_t(mid)];
    n->parent = parent;
    n->color  = 1;
    n->isnil  = 0;
    n->key    = sorted[size_t(mid)].first;
    n->padKey = 0;
    n->val    = sorted[size_t(mid)].second;
    n->left   = BuildBalancedPropMapRec(nodes, head, sorted, lo, mid - 1, n);
    n->right  = BuildBalancedPropMapRec(nodes, head, sorted, mid + 1, hi, n);
    return n;
}

std::wstring ReadNativePwString(const void* pwStr) {
    if (!pwStr || !NativeReadable(pwStr, 0x30)) return {};
    uint32_t len = 0;
    if (!SafeRead(pwStr, gBinding.offPwStringLen, len) || len == 0 || len > 4096) return {};
    const wchar_t* src = nullptr;
    void* heapPtr = nullptr;
    SafeRead(pwStr, gBinding.offPwStringHeapPtr, heapPtr);
    if (heapPtr && NativeReadable(heapPtr, size_t(len) * sizeof(wchar_t))) {
        src = static_cast<const wchar_t*>(heapPtr);
    } else if (len <= 16) {
        src = reinterpret_cast<const wchar_t*>(CBytes(pwStr) + gBinding.offPwStringInlineBuf);
    }
    if (!src) return {};
    std::wstring out;
    out.resize(len);
    if (!SafeCopyBytes(&out[0], src, size_t(len) * sizeof(wchar_t))) return {};
    return out;
}

HWND GetHostMainHwnd() noexcept {
    if (gHost && gBinding.present && gBinding.rvaNativeWindowHandleGlobal &&
        NativeReadable(gHost + gBinding.rvaNativeWindowHandleGlobal, sizeof(HWND))) {
        HWND h = *reinterpret_cast<HWND*>(gHost + gBinding.rvaNativeWindowHandleGlobal);
        if (h && IsWindow(h)) return h;
    }
    return nullptr;
}

DWORD EnsureUiThreadId() noexcept {
    DWORD tid = gUiThreadId.load(std::memory_order_acquire);
    if (tid != 0) return tid;
    if (HWND h = GetHostMainHwnd()) {
        tid = GetWindowThreadProcessId(h, nullptr);
        if (tid != 0) gUiThreadId.store(tid, std::memory_order_release);
    }
    return tid;
}

// ============================================================================
// INI persistence for SubTool -> PaintMode & SubTool -> NormTrans side-tables
// ============================================================================
void LoadStoresFromIni() {
    if (gIniPath.empty()) return;
    std::vector<wchar_t> buf(32768, L'\0');
    const DWORD nModes = GetPrivateProfileStringW(
        kIniSection, kIniModesKey, L"", buf.data(), static_cast<DWORD>(buf.size()), gIniPath.c_str());

    std::vector<wchar_t> bufNt(32768, L'\0');
    const DWORD nNt = GetPrivateProfileStringW(
        kIniSection, kIniNormTransKey, L"", bufNt.data(), static_cast<DWORD>(bufNt.size()), gIniPath.c_str());

    std::vector<wchar_t> bufNtHid(32768, L'\0');
    const DWORD nNtHid = GetPrivateProfileStringW(
        kIniSection, kIniNormTransHiddenKey, L"", bufNtHid.data(), static_cast<DWORD>(bufNtHid.size()), gIniPath.c_str());

    std::vector<wchar_t> bufDefocus(32768, L'\0');
    const DWORD nDefocus = GetPrivateProfileStringW(
        kIniSection, kIniDefocusKey, L"", bufDefocus.data(), static_cast<DWORD>(bufDefocus.size()), gIniPath.c_str());

    std::vector<wchar_t> bufDefHid(32768, L'\0');
    const DWORD nDefHid = GetPrivateProfileStringW(
        kIniSection, kIniDefocusHiddenKey, L"", bufDefHid.data(), static_cast<DWORD>(bufDefHid.size()), gIniPath.c_str());

    std::vector<wchar_t> bufDefMatHid(32768, L'\0');
    const DWORD nDefMatHid = GetPrivateProfileStringW(
        kIniSection, kIniDefocusMatHiddenKey, L"", bufDefMatHid.data(), static_cast<DWORD>(bufDefMatHid.size()), gIniPath.c_str());

    std::vector<wchar_t> bufParams(32768, L'\0');
    const DWORD nParams = GetPrivateProfileStringW(
        kIniSection, kIniSubToolParamsKey, L"", bufParams.data(), static_cast<DWORD>(bufParams.size()), gIniPath.c_str());

    AcquireSRWLockExclusive(&gStoreLock);
    if (nModes > 0) gStore.Deserialize(std::wstring(buf.data(), nModes));
    else gStore.Clear();
    if (nNt > 0) gNormTransStore.Deserialize(std::wstring(bufNt.data(), nNt));
    else gNormTransStore.Clear();
    if (nNtHid > 0) gNormTransHiddenStore.Deserialize(std::wstring(bufNtHid.data(), nNtHid));
    else gNormTransHiddenStore.Clear();
    if (nDefocus > 0) gDefocusStore.Deserialize(std::wstring(bufDefocus.data(), nDefocus));
    else gDefocusStore.Clear();
    if (nDefHid > 0) gDefocusHiddenStore.Deserialize(std::wstring(bufDefHid.data(), nDefHid));
    else gDefocusHiddenStore.Clear();
    if (nDefMatHid > 0) gDefocusMatHiddenStore.Deserialize(std::wstring(bufDefMatHid.data(), nDefMatHid));
    else gDefocusMatHiddenStore.Clear();
    if (nParams > 0) gSubToolParamStore.Deserialize(std::wstring(bufParams.data(), nParams));
    else gSubToolParamStore.Clear();
    gStoreNonEmpty.store(!gStore.Empty(), std::memory_order_release);
    gNormTransNonEmpty.store(!gNormTransStore.Empty(), std::memory_order_release);
    gDefocusNonEmpty.store(!gDefocusStore.Empty(), std::memory_order_release);
    ReleaseSRWLockExclusive(&gStoreLock);
    PublishResolvedSubToolParams(gCachedSubToolKey);
}

void FlushDirtyIniMaskSync() noexcept {
    if (gIniPath.empty()) {
        gIniDirtyMask.store(0u, std::memory_order_release);
        return;
    }
    std::lock_guard<std::mutex> wlk(gIniWriteMutex);
    for (;;) {
        const uint32_t mask = gIniDirtyMask.exchange(0u, std::memory_order_acq_rel);
        if (mask == 0u) break;
        std::wstring serModes, serNt, serNtHid, serDef, serDefHid, serDefMatHid;
        {
            AcquireSRWLockShared(&gStoreLock);
            if (mask & 1u) {
                serModes = gStore.Serialize();
                gStoreNonEmpty.store(!gStore.Empty(), std::memory_order_release);
            }
            if (mask & 2u) {
                serNt = gNormTransStore.Serialize();
                gNormTransNonEmpty.store(!gNormTransStore.Empty(), std::memory_order_release);
            }
            if (mask & 4u) {
                serNtHid = gNormTransHiddenStore.Serialize();
            }
            if (mask & 8u) {
                serDef = gDefocusStore.Serialize();
                gDefocusNonEmpty.store(!gDefocusStore.Empty(), std::memory_order_release);
            }
            if (mask & 16u) {
                serDefHid = gDefocusHiddenStore.Serialize();
            }
            if (mask & 32u) {
                serDefMatHid = gDefocusMatHiddenStore.Serialize();
            }
            ReleaseSRWLockShared(&gStoreLock);
        }
        if (mask & 1u)  WritePrivateProfileStringW(kIniSection, kIniModesKey, serModes.c_str(), gIniPath.c_str());
        if (mask & 2u)  WritePrivateProfileStringW(kIniSection, kIniNormTransKey, serNt.c_str(), gIniPath.c_str());
        if (mask & 4u)  WritePrivateProfileStringW(kIniSection, kIniNormTransHiddenKey, serNtHid.c_str(), gIniPath.c_str());
        if (mask & 8u)  WritePrivateProfileStringW(kIniSection, kIniDefocusKey, serDef.c_str(), gIniPath.c_str());
        if (mask & 16u) WritePrivateProfileStringW(kIniSection, kIniDefocusHiddenKey, serDefHid.c_str(), gIniPath.c_str());
        if (mask & 32u) WritePrivateProfileStringW(kIniSection, kIniDefocusMatHiddenKey, serDefMatHid.c_str(), gIniPath.c_str());
    }
}

DWORD WINAPI AsyncIniFlushWorkItem(LPVOID) noexcept {
    FlushDirtyIniMaskSync();
    gIniFlushInFlight.store(false, std::memory_order_release);
    if (!gShuttingDown.load(std::memory_order_acquire) &&
        gIniDirtyMask.load(std::memory_order_acquire) != 0u &&
        !gIniFlushInFlight.exchange(true, std::memory_order_acq_rel)) {
        if (!QueueUserWorkItem(&AsyncIniFlushWorkItem, nullptr, WT_EXECUTEDEFAULT)) {
            gIniFlushInFlight.store(false, std::memory_order_release);
        }
    }
    return 0;
}

void QueueAsyncIniFlush() noexcept {
    if (gIniPath.empty() || gIniDirtyMask.load(std::memory_order_acquire) == 0u) return;
    if (gShuttingDown.load(std::memory_order_acquire)) {
        FlushDirtyIniMaskSync();
        return;
    }
    if (!gIniFlushInFlight.exchange(true, std::memory_order_acq_rel)) {
        if (!QueueUserWorkItem(&AsyncIniFlushWorkItem, nullptr, WT_EXECUTEDEFAULT)) {
            gIniFlushInFlight.store(false, std::memory_order_release);
            FlushDirtyIniMaskSync();
        }
    }
}

void ScheduleIniSaveBit(uint32_t bit) noexcept {
    if (gIniPath.empty()) return;
    gIniDirtyMask.fetch_or(bit, std::memory_order_acq_rel);
    if (gShuttingDown.load(std::memory_order_acquire)) {
        FlushDirtyIniMaskSync();
        return;
    }
    const DWORD uiTid = gUiThreadId.load(std::memory_order_acquire);
    if (gUiSyncTimerHwnd && (uiTid == 0 || GetCurrentThreadId() == uiTid) && IsWindow(gUiSyncTimerHwnd)) {
        SetTimer(gUiSyncTimerHwnd, kIniSaveTimerId, kIniSaveDebounceMs, nullptr);
        return;
    }
    QueueAsyncIniFlush();
}

void SaveModesToIni() {
    ScheduleIniSaveBit(1u);
}

void SaveNormTransToIni() {
    ScheduleIniSaveBit(2u);
}

void SaveNormTransHiddenToIni() {
    ScheduleIniSaveBit(4u);
}

void SaveDefocusToIni() {
    ScheduleIniSaveBit(8u);
}

void SaveDefocusHiddenToIni() {
    ScheduleIniSaveBit(16u);
}

void SaveDefocusMatHiddenToIni() {
    ScheduleIniSaveBit(32u);
}

DefocusConfig LookupStoredDefocus(const std::wstring& key) {
    if (key.empty()) return DefocusConfig{};
    AcquireSRWLockShared(&gStoreLock);
    const DefocusConfig cfg = gDefocusStore.Get(key);
    ReleaseSRWLockShared(&gStoreLock);
    return cfg;
}

bool UpdateStoredDefocus(const std::wstring& key, const DefocusConfig& cfg) {
    if (key.empty()) return false;
    AcquireSRWLockExclusive(&gStoreLock);
    const bool changed = gDefocusStore.Set(key, cfg);
    gDefocusNonEmpty.store(!gDefocusStore.Empty(), std::memory_order_release);
    ReleaseSRWLockExclusive(&gStoreLock);
    if (changed) {
        gStrokeResetEpoch.fetch_add(1u, std::memory_order_acq_rel);
        SaveDefocusToIni();
    }
    return changed;
}

bool LookupStoredDefocusVisible(const std::wstring& key) {
    if (key.empty()) return true;
    AcquireSRWLockShared(&gStoreLock);
    const bool hidden = gDefocusHiddenStore.Get(key);
    ReleaseSRWLockShared(&gStoreLock);
    return !hidden;
}

bool UpdateStoredDefocusVisible(const std::wstring& key, bool visible) {
    if (key.empty()) return false;
    AcquireSRWLockExclusive(&gStoreLock);
    const bool changed = gDefocusHiddenStore.Set(key, !visible);
    ReleaseSRWLockExclusive(&gStoreLock);
    if (changed) SaveDefocusHiddenToIni();
    return changed;
}

bool LookupStoredDefocusMatVisible(const std::wstring& key) {
    if (key.empty()) return true;
    AcquireSRWLockShared(&gStoreLock);
    const bool hidden = gDefocusMatHiddenStore.Get(key);
    ReleaseSRWLockShared(&gStoreLock);
    return !hidden;
}

bool UpdateStoredDefocusMatVisible(const std::wstring& key, bool visible) {
    if (key.empty()) return false;
    AcquireSRWLockExclusive(&gStoreLock);
    const bool changed = gDefocusMatHiddenStore.Set(key, !visible);
    ReleaseSRWLockExclusive(&gStoreLock);
    if (changed) SaveDefocusMatHiddenToIni();
    return changed;
}

PaintMode LookupStoredMode(const std::wstring& key) {
    if (key.empty()) return PaintMode::Normal;
    AcquireSRWLockShared(&gStoreLock);
    const PaintMode m = gStore.Get(key);
    ReleaseSRWLockShared(&gStoreLock);
    return m;
}

bool LookupStoredNormTrans(const std::wstring& key) {
    if (key.empty()) return false;
    AcquireSRWLockShared(&gStoreLock);
    const bool on = gNormTransStore.Get(key);
    ReleaseSRWLockShared(&gStoreLock);
    return on;
}

bool LookupStoredNormTransVisible(const std::wstring& key) {
    if (key.empty()) return true;
    AcquireSRWLockShared(&gStoreLock);
    const bool hidden = gNormTransHiddenStore.Get(key);
    ReleaseSRWLockShared(&gStoreLock);
    return !hidden;
}

bool UpdateStoredNormTransVisible(const std::wstring& key, bool visible) {
    if (key.empty()) return false;
    AcquireSRWLockExclusive(&gStoreLock);
    const bool changed = gNormTransHiddenStore.Set(key, !visible);
    ReleaseSRWLockExclusive(&gStoreLock);
    if (changed) {
        SaveNormTransHiddenToIni();
    }
    return changed;
}

bool UpdateStoredMode(const std::wstring& key, PaintMode mode) {
    if (key.empty()) return false;
    AcquireSRWLockExclusive(&gStoreLock);
    const bool changed = gStore.Set(key, mode);
    gStoreNonEmpty.store(!gStore.Empty(), std::memory_order_release);
    ReleaseSRWLockExclusive(&gStoreLock);
    if (changed) {
        gStrokeResetEpoch.fetch_add(1u, std::memory_order_acq_rel);
        SaveModesToIni();
    }
    return changed;
}

bool UpdateStoredNormTrans(const std::wstring& key, bool on) {
    if (key.empty()) return false;
    AcquireSRWLockExclusive(&gStoreLock);
    const bool changed = gNormTransStore.Set(key, on);
    gNormTransNonEmpty.store(!gNormTransStore.Empty(), std::memory_order_release);
    ReleaseSRWLockExclusive(&gStoreLock);
    if (changed) {
        gStrokeResetEpoch.fetch_add(1u, std::memory_order_acq_rel);
        SaveNormTransToIni();
    }
    return changed;
}

// ============================================================================
// Active SubTool UUID & Native Base Color Mixing (基色混合 0x0438) resolution (UI thread only!)
// ============================================================================
struct ActiveSubToolInfo {
    void*        subToolObj = nullptr;
    std::wstring key;
    int32_t      nativeWaterColorType = 0;  // propId 0x0438 (0=混色/Blend, 1=渗化/Running color, 2=叠色/Smear)
    bool         hasNativeWaterColorType = false;
    int32_t      useWaterColor = 1;         // propId 0x043e (色彩混合 ON/OFF)
    bool         hasUseWaterColor = false;
    int32_t      cspMixColor = 55;          // propId 0x0439 (颜料量, 0..100)
    bool         hasCspMixColor = false;
    int32_t      cspMixAlpha = 100;         // propId 0x043b (颜料浓度, 0..100 -> Dilution = 100 - 颜料浓度)
    bool         hasCspMixAlpha = false;
    int32_t      cspColorExt = 55;          // propId 0x043d (色彩延伸, 0..100)
    bool         hasCspColorExt = false;
    PaintMode    storedMode = PaintMode::Normal;
    PaintMode    effectiveMode = PaintMode::Normal;
    bool         storedNormTrans = false;
    DefocusConfig storedDefocus{};
    bool         hasUsePatternImage = false;
    bool         isMaterialTip = false;
    bool         hasNativeHardness = false;
    int32_t      nativeHardness = 100;      // propId 0x0406 (硬度, 1..100)
};

bool ExtractSubToolKeyFromObject(void* subToolObj, std::wstring& outKey) {
    outKey.clear();
    if (!subToolObj || !NativeReadable(subToolObj, size_t(gBinding.offSubToolNodeWeak) + 0x10)) {
        return false;
    }
    NativeWeak nodeWeak{};
    SafeRead(subToolObj, gBinding.offSubToolNodeWeak, nodeWeak.object);
    SafeRead(subToolObj, size_t(gBinding.offSubToolNodeWeak) + 8u, nodeWeak.control);
    NativeShared nodeSp = LockWeak(nodeWeak);
    if (!nodeSp.object) return false;

    uint8_t uuid[16]{};
    if (SafeCopyBytes(uuid, CBytes(nodeSp.object) + gBinding.offNodeUuid, sizeof(uuid))) {
        outKey = FormatUuidKey(uuid);
    }
    if (outKey.empty()) {
        std::wstring nm = ReadNativePwString(CBytes(nodeSp.object) + gBinding.offNodeName);
        if (!nm.empty()) {
            std::wstring clean = L"n_";
            for (wchar_t c : nm) {
                if (c != L',' && c != L':' && c != L'=' && c != L';' && c != L'\r' && c != L'\n') {
                    clean.push_back(c);
                }
            }
            if (clean.size() > 2 && clean.size() <= 96) outKey = std::move(clean);
        }
    }
    ReleaseNative(nodeSp);
    return !outKey.empty();
}

// Read-only SEH-guarded peek of SubTool::propMap (st+0x08) for 0x043c (BrushMixAlphaEffector).
// Verified byte-identical on CSP 5.2.1 (0x4a1b20 + 0x2e575a0) & UDM 4.0.5 (0x3d8b80 + 0x23ba190):
//   node->key == 0x043c -> holder = *(void**)(node+0x28) -> effObj = *(void**)(holder+0x08)
//   effObj+0x08 (maskA) & effObj+0x0c (maskB) & 0x10 == Pen Pressure enabled; +0x14 == minPct (0..100).
void PeekSubToolMixAlphaPressureSafe(void* subToolObj, bool& outEnabled, int32_t& outMinPct) noexcept {
    outEnabled = false;
    outMinPct  = 0;
    if (!subToolObj) return;
    __try {
        NativePropMapHeader hdr{};
        if (!SafeCopyBytes(&hdr, CBytes(subToolObj) + 0x08u, sizeof(hdr)) ||
            !hdr.head || hdr.size == 0 || hdr.size > 4096u ||
            !NativeReadable(hdr.head, sizeof(NativePropMapNode))) {
            return;
        }
        const NativePropMapNode* cur = hdr.head->parent;
        for (int depth = 0; depth < 64 && cur && NativeReadable(cur, sizeof(NativePropMapNode)) && !cur->isnil; ++depth) {
            if (cur->key == kPropBrushMixAlphaEffector) {
                void* holder = cur->val.object;
                if (holder && NativeReadable(holder, 0x18u)) {
                    void* effObj = nullptr;
                    if (SafeRead(holder, 0x08u, effObj) && effObj && NativeReadable(effObj, 0x28u)) {
                        uint32_t maskA = 0u, maskB = 0u;
                        int32_t minPct = 0;
                        if (SafeRead(effObj, 0x08u, maskA) && SafeRead(effObj, 0x0cu, maskB) &&
                            SafeRead(effObj, 0x14u, minPct) &&
                            (maskA & 0xFFFF0000u) == 0u && (maskB & 0xFFFF0000u) == 0u &&
                            minPct >= 0 && minPct <= 100) {
                            if ((maskA & maskB & 0x10u) != 0u) {
                                outEnabled = true;
                                outMinPct  = minPct;
                            }
                        }
                    }
                }
                return;
            }
            cur = (kPropBrushMixAlphaEffector < cur->key) ? cur->left : cur->right;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        outEnabled = false;
        outMinPct  = 0;
    }
}

bool QueryToolMgrRawSafe(
    NativeShared& tmSp, NativeShared& stSp,
    bool& hasNativeWaterColorType, int32_t& nativeWaterColorType,
    bool& hasUseWaterColor, int32_t& useWaterColor,
    bool& hasMixColor, int32_t& mixColor,
    bool& hasMixAlpha, int32_t& mixAlpha,
    bool& hasMixAlphaPressure, int32_t& mixAlphaPressMinPct,
    bool& hasColorExt, int32_t& colorExt,
    bool& hasUsePatternImage, int32_t& usePatternImage,
    bool& hasNativeHardness, int32_t& nativeHardness) noexcept
{
    hasNativeWaterColorType = false; nativeWaterColorType = 0;
    hasUseWaterColor        = false; useWaterColor        = 1;
    hasMixColor             = false; mixColor             = 55;
    hasMixAlpha             = false; mixAlpha             = 100;
    hasMixAlphaPressure     = false; mixAlphaPressMinPct  = 0;
    hasColorExt             = false; colorExt             = 55;
    hasUsePatternImage      = false; usePatternImage      = 0;
    hasNativeHardness       = false; nativeHardness       = 100;
    __try {
        RawFn<ToolMgrGetInstanceFn>(gBinding.rvaToolMgrGetInstance)(&tmSp);
        if (tmSp.object) {
            RawFn<ToolMgrGetSubToolFn>(gBinding.rvaToolMgrGetSubTool)(tmSp.object, &stSp, kSubToolMode);
            if (stSp.object) {
                if (gBinding.rvaToolMgrGetPropInt) {
                    auto getInt = RawFn<ToolMgrGetPropIntFn>(gBinding.rvaToolMgrGetPropInt);
                    if (getInt(tmSp.object, kPropBrushWaterColorType, kSubToolMode, &nativeWaterColorType) != 0) {
                        hasNativeWaterColorType = true;
                    }
                    if (getInt(tmSp.object, kPropBrushMixColor, kSubToolMode, &mixColor) != 0 &&
                        mixColor >= 0 && mixColor <= 100) {
                        hasMixColor = true;
                    }
                    if (getInt(tmSp.object, kPropBrushMixAlpha, kSubToolMode, &mixAlpha) != 0 &&
                        mixAlpha >= 0 && mixAlpha <= 100) {
                        hasMixAlpha = true;
                    }
                    if (getInt(tmSp.object, kPropBrushMixColorExtension, kSubToolMode, &colorExt) != 0 &&
                        colorExt >= 0 && colorExt <= 100) {
                        hasColorExt = true;
                    }
                    if (getInt(tmSp.object, kPropBrushUsePatternImage, kSubToolMode, &usePatternImage) != 0) {
                        hasUsePatternImage = true;
                    }
                    if (getInt(tmSp.object, kPropBrushHardness, kSubToolMode, &nativeHardness) != 0 &&
                        nativeHardness >= 0 && nativeHardness <= 100) {
                        hasNativeHardness = true;
                    }
                }
                // Query 0x043e (色彩混合) & 0x0431 (素材笔尖) DIRECTLY via ToolMgrGetPropUInt (matching CSP
                // 0x2d2426a / UDM 0xed14f0). NEVER gate behind SubToolHasProperty (st+0x18), which only
                // checks Tool Property visibility entries and falsely returns 0 when 0x043e is unpinned!
                if (gBinding.rvaToolMgrGetPropUInt) {
                    auto getUInt = RawFn<ToolMgrGetPropUIntFn>(gBinding.rvaToolMgrGetPropUInt);
                    uint32_t wc = 0u;
                    if (getUInt(tmSp.object, kPropBrushUseWaterColor, kSubToolMode, &wc) != 0) {
                        useWaterColor = (wc != 0u) ? 1 : 0;
                        hasUseWaterColor = true;
                    }
                    if (!hasUsePatternImage) {
                        uint32_t pat = 0u;
                        if (getUInt(tmSp.object, kPropBrushUsePatternImage, kSubToolMode, &pat) != 0) {
                            usePatternImage = (pat != 0u) ? 1 : 0;
                            hasUsePatternImage = true;
                        }
                    }
                }
                if (!hasUseWaterColor && gBinding.rvaToolMgrGetPropInt) {
                    int32_t wcInt = 0;
                    if (RawFn<ToolMgrGetPropIntFn>(gBinding.rvaToolMgrGetPropInt)(
                            tmSp.object, kPropBrushUseWaterColor, kSubToolMode, &wcInt) != 0) {
                        useWaterColor = (wcInt != 0) ? 1 : 0;
                        hasUseWaterColor = true;
                    }
                }
                PeekSubToolMixAlphaPressureSafe(stSp.object, hasMixAlphaPressure, mixAlphaPressMinPct);
                return true;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return false;
}

bool QueryActiveSubToolOnUiThread(ActiveSubToolInfo& out, bool forceKeyRefresh) {
    out = {};
    if (!gHost || !gBinding.present || !gBinding.rvaToolMgrGetInstance || !gBinding.rvaToolMgrGetSubTool) {
        return false;
    }
    NativeShared tmSp{};
    NativeShared stSp{};
    bool hasNativeWaterColorType = false, hasUseWaterColor = false, hasMixColor = false, hasMixAlpha = false, hasColorExt = false;
    bool hasMixAlphaPressure = false, hasUsePatternImage = false, hasNativeHardness = false;
    int32_t nativeWaterColorType = 0, useWaterColor = 1, mixColor = 55, mixAlpha = 100, mixAlphaPressMinPct = 0, colorExt = 55, usePatternImage = 0, nativeHardness = 100;
    const bool ok = QueryToolMgrRawSafe(
        tmSp, stSp, hasNativeWaterColorType, nativeWaterColorType, hasUseWaterColor, useWaterColor,
        hasMixColor, mixColor, hasMixAlpha, mixAlpha, hasMixAlphaPressure, mixAlphaPressMinPct,
        hasColorExt, colorExt, hasUsePatternImage, usePatternImage, hasNativeHardness, nativeHardness);
    if (ok && stSp.object) {
        out.subToolObj = stSp.object;
        out.hasNativeWaterColorType = hasNativeWaterColorType;
        out.nativeWaterColorType = nativeWaterColorType;
        out.hasUseWaterColor = hasUseWaterColor;
        out.useWaterColor = useWaterColor;
        out.hasCspMixColor = hasMixColor;
        out.cspMixColor = mixColor;
        out.hasCspMixAlpha = hasMixAlpha;
        out.cspMixAlpha = mixAlpha;
        out.hasCspColorExt = hasColorExt;
        out.cspColorExt = colorExt;
        out.hasUsePatternImage = hasUsePatternImage;
        out.isMaterialTip = hasUsePatternImage && (usePatternImage != 0);
        out.hasNativeHardness = hasNativeHardness;
        out.nativeHardness = nativeHardness;
        gLastNativeWaterColorType = hasNativeWaterColorType ? nativeWaterColorType : -1;
        gLastHasUseWaterColor     = hasUseWaterColor;
        gLastUseWaterColor        = hasUseWaterColor ? useWaterColor : 1;
        gCachedIsMaterialTip      = out.isMaterialTip;
        gActiveHasMixColor.store(hasMixColor, std::memory_order_release);
        gActiveHasMixAlpha.store(hasMixAlpha, std::memory_order_release);
        const bool toolChanged = (stSp.object != gCachedSubToolObj);
        if (!forceKeyRefresh && !toolChanged && !gCachedSubToolKey.empty()) {
            out.key = gCachedSubToolKey;
            out.storedMode = gCachedStoredMode;
            out.storedNormTrans = gCachedNormTrans;
            out.storedDefocus = gCachedDefocus;
        } else {
            ExtractSubToolKeyFromObject(stSp.object, out.key);
            out.storedMode = LookupStoredMode(out.key);
            out.storedNormTrans = LookupStoredNormTrans(out.key);
            out.storedDefocus = LookupStoredDefocus(out.key);
            if (toolChanged) {
                gStrokeResetEpoch.fetch_add(1u, std::memory_order_acq_rel);
            }
            gCachedSubToolObj = stSp.object;
            gCachedSubToolKey = out.key;
            gCachedStoredMode = out.storedMode;
            gCachedNormTrans  = out.storedNormTrans;
            gCachedDefocus    = out.storedDefocus;
        }
        // Always refresh live CSP Color Mixing slider linkage (颜料量 / 颜料浓度 / 色彩延伸) on every UI refresh!
        PublishResolvedSubToolParams(
            out.key, hasMixColor, mixColor, hasColorExt, colorExt, hasMixAlpha, mixAlpha,
            hasMixAlphaPressure, mixAlphaPressMinPct);
        const bool enabled = gEnabled.load(std::memory_order_acquire);
        const bool waterColorOn = (!out.hasUseWaterColor || out.useWaterColor != 0);
        const bool nativeIsColorMixBase = (!out.hasNativeWaterColorType || out.nativeWaterColorType == kColorMixNativeWaterColorType);
        out.effectiveMode = (enabled && waterColorOn && nativeIsColorMixBase) ? out.storedMode : PaintMode::Normal;
        gActiveMode.store(static_cast<uint32_t>(out.effectiveMode), std::memory_order_release);
        gActiveNormTrans.store(enabled && out.storedNormTrans, std::memory_order_release);
        const bool prevDefOn = gActiveDefocusEnabled.exchange(enabled && out.storedDefocus.enabled, std::memory_order_acq_rel);
        const uint32_t prevDefPct = gActiveDefocusPct.exchange(out.storedDefocus.defocusPct, std::memory_order_acq_rel);
        const bool prevIsMat = gActiveIsMaterialTip.exchange(out.isMaterialTip, std::memory_order_acq_rel);
        gActiveDefocusApplyMat.store(enabled && out.storedDefocus.enabled && out.storedDefocus.applyToMaterial,
                                     std::memory_order_release);
        if (prevDefOn != (enabled && out.storedDefocus.enabled) ||
            prevDefPct != out.storedDefocus.defocusPct ||
            prevIsMat != out.isMaterialTip) {
            gActiveEffectiveSpacingQ15.store(0u, std::memory_order_release);
        }
        gActiveHasNativeHardness.store(out.hasNativeHardness, std::memory_order_release);
        gActiveNativeHardnessPct.store(
            static_cast<uint32_t>((std::max)(0, (std::min)(100, out.nativeHardness))),
            std::memory_order_release);
        gLastUiRefreshTick = GetTickCount64();
    }
    ReleaseNative(stSp);
    ReleaseNative(tmSp);
    return ok;
}

void SyncAllTrackedNormTransCheckboxesOnUiThread(void* skipCtrlObj);
void SyncAllTrackedDefocusRowsOnUiThread(void* skipCtrlObj);

// Lightweight 80ms UI-thread timer so dragging CSP Color Mixing sliders (颜料量 / 颜料浓度 / 色彩延伸)
// or switching subtools via hotkeys (even when 基色混合 is hidden in Tool Property) immediately
// updates gActiveMode / gActiveDefocus* / gActiveBlendingQ15 for background brush threads!
LRESULT CALLBACK ColorMixUiSyncTimerProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_TIMER && wParam == kIniSaveTimerId) {
        KillTimer(hwnd, kIniSaveTimerId);
        QueueAsyncIniFlush();
        return 0;
    }
    if (msg == WM_TIMER && wParam == kUiSyncTimerId) {
        if (!gShuttingDown.load(std::memory_order_acquire) &&
            gEnabled.load(std::memory_order_acquire) &&
            (gStoreNonEmpty.load(std::memory_order_acquire) ||
             gNormTransNonEmpty.load(std::memory_order_acquire) ||
             gDefocusNonEmpty.load(std::memory_order_acquire))) {
            const ULONGLONG now = GetTickCount64();
            if (now - gLastUiRefreshTick >= 60ull) {
                const void*    prevSubToolObj = gCachedSubToolObj;
                const uint32_t prevMode     = gActiveMode.load(std::memory_order_acquire);
                const bool     prevHasUseWc = gLastHasUseWaterColor;
                const int32_t  prevUseWc    = gLastUseWaterColor;
                const bool     prevMat      = gActiveIsMaterialTip.load(std::memory_order_acquire);
                const bool     prevDef      = gActiveDefocusEnabled.load(std::memory_order_acquire);
                ActiveSubToolInfo info{};
                if (QueryActiveSubToolOnUiThread(info, false)) {
                    const uint32_t curMode = gActiveMode.load(std::memory_order_acquire);
                    const bool     curMat  = gActiveIsMaterialTip.load(std::memory_order_acquire);
                    const bool     curDef  = gActiveDefocusEnabled.load(std::memory_order_acquire);
                    if (prevSubToolObj != info.subToolObj ||
                        (prevMode != 0u) != (curMode != 0u) ||
                        prevHasUseWc != gLastHasUseWaterColor ||
                        prevUseWc != gLastUseWaterColor) {
                        SyncAllTrackedNormTransCheckboxesOnUiThread(nullptr);
                    }
                    if (prevMat != curMat || prevDef != curDef) {
                        SyncAllTrackedDefocusRowsOnUiThread(nullptr);
                    }
                }
            }
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void EnsureUiSyncTimerOnUiThread() noexcept {
    if (gShuttingDown.load(std::memory_order_acquire)) return;
    if (gUiSyncTimerHwnd && IsWindow(gUiSyncTimerHwnd)) return;
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&ColorMixUiSyncTimerProc), &self)) {
        return;
    }
    WNDCLASSW cls{};
    cls.lpfnWndProc   = ColorMixUiSyncTimerProc;
    cls.hInstance     = self;
    cls.lpszClassName = L"CSPToolPLUS.ColorMixUiSyncTimer.1";
    if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return;
    }
    HWND h = CreateWindowExW(0, cls.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, self, nullptr);
    if (h) {
        gUiSyncTimerHwnd = h;
        SetTimer(h, kUiSyncTimerId, kUiSyncTimerMs, nullptr);
    }
}

// ============================================================================
// Native CheckBox ("通常化透明像素") Panel Tracking & Sync Helpers
// ============================================================================
void TrackToolPropPanel(const NativeShared& panelSp) {
    if (!panelSp.object || !panelSp.control) return;
    std::lock_guard<std::mutex> lk(gPanelMutex);
    size_t write = 0;
    bool found = false;
    for (size_t i = 0; i < gTrackedPanels.size(); ++i) {
        NativeShared alive = LockWeak(gTrackedPanels[i]);
        if (alive.object) {
            if (alive.object == panelSp.object) found = true;
            if (write != i) gTrackedPanels[write] = gTrackedPanels[i];
            ++write;
            ReleaseNative(alive);
        } else {
            ReleaseWeak(gTrackedPanels[i]);
        }
    }
    gTrackedPanels.resize(write);
    if (!found && gTrackedPanels.size() < 32) {
        gTrackedPanels.push_back(RetainWeak(panelSp));
        gNormTransRowsDirty = true;
    }
}

void ClearTrackedPanels() {
    std::lock_guard<std::mutex> lk(gPanelMutex);
    for (auto& w : gTrackedPanels) ReleaseWeak(w);
    gTrackedPanels.clear();
    gTrackedPanelRows.clear();
    gCompositeModeRowObjs.clear();
    gNormTransRowObjs.clear();
    gMixAlphaRowObjs.clear();
    gHardnessRowObjs.clear();
    gDefocusRowObjs.clear();
    gDefocusMatRowObjs.clear();
    gPanelCompositeEnabled.clear();
    gPanelHardnessNativeEnabled.clear();
    gPanelIsSubToolDetail.clear();
    gLastCompositeModeEnabled = true;
    gLastHardnessNativeEnabled = true;
    gNormTransRowsDirty = true;
}

int32_t CallCheckBoxGetChecked(const NativeShared& cbSp) noexcept {
    if (!cbSp.object || !gHost || !gBinding.rvaCheckBoxGetChecked) return 0;
    NativeShared arg = RetainNative(cbSp);
    int32_t val = 0;
    __try {
        val = RawFn<CheckBoxGetCheckedFn>(gBinding.rvaCheckBoxGetChecked)(&arg);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ReleaseNative(arg);
        return 0;
    }
    return val;
}

void CallCheckBoxSetChecked(const NativeShared& cbSp, int32_t checked) noexcept {
    if (!cbSp.object || !gHost || !gBinding.rvaCheckBoxSetChecked) return;
    NativeShared arg = RetainNative(cbSp);
    __try {
        RawFn<CheckBoxSetCheckedFn>(gBinding.rvaCheckBoxSetChecked)(&arg, checked ? 1 : 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ReleaseNative(arg);
    }
}

void CallRowSetEnabledBoth(const NativeShared& rowSp, int32_t enabled) noexcept {
    if (!rowSp.object || !gHost) return;
    ToolPropRowSetEnabledFn fn1 = gOrigRowSetEnabled1
        ? gOrigRowSetEnabled1
        : (gBinding.rvaToolPropRowSetEnabled1 ? RawFn<ToolPropRowSetEnabledFn>(gBinding.rvaToolPropRowSetEnabled1) : nullptr);
    ToolPropRowSetEnabledFn fn2 = gOrigRowSetEnabled2
        ? gOrigRowSetEnabled2
        : (gBinding.rvaToolPropRowSetEnabled2 ? RawFn<ToolPropRowSetEnabledFn>(gBinding.rvaToolPropRowSetEnabled2) : nullptr);
    if (fn1) {
        NativeShared arg1 = RetainNative(rowSp);
        __try {
            fn1(&arg1, enabled ? 1 : 0);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            ReleaseNative(arg1);
        }
    }
    if (fn2) {
        NativeShared arg2 = RetainNative(rowSp);
        __try {
            fn2(&arg2, enabled ? 1 : 0);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            ReleaseNative(arg2);
        }
    }
}

void CallToolPropRowSetEffectorEnabled(const NativeShared& rowSp, int32_t enabled) noexcept {
    if (!rowSp.object || !gGetEffectorBtnFn) return;
    NativeShared btnSp{};
    NativeShared argRow = RetainNative(rowSp);
    __try {
        gGetEffectorBtnFn(&btnSp, &argRow);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ReleaseNative(argRow);
        ReleaseNative(btnSp);
        return;
    }
    if (btnSp.object && NativeReadable(btnSp.object, sizeof(void*))) {
        using CtrlSetEnabledFn = void (*)(void*, int32_t);
        __try {
            auto** vtbl = *reinterpret_cast<void***>(btnSp.object);
            // PWControl::SetEnabled(int32_t) at vtable +0x68 (index 13), verified on CSP 5.2.1 & UDM 4.0.5
            if (vtbl && NativeReadable(vtbl, 0x70u) && vtbl[13]) {
                reinterpret_cast<CtrlSetEnabledFn>(vtbl[13])(btnSp.object, enabled ? 1 : 0);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    ReleaseNative(btnSp);
}

void CallNotifyToolPropLayoutChanged() noexcept {
    if (!gNotifyToolPropLayoutChangedFn || !gHost || !gBinding.rvaToolMgrGetInstance) return;
    NativeShared tmSp{};
    __try {
        RawFn<ToolMgrGetInstanceFn>(gBinding.rvaToolMgrGetInstance)(&tmSp);
        if (tmSp.object) {
            NativeShared emptySp{};
            gNotifyToolPropLayoutChangedFn(tmSp.object, &emptySp);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    ReleaseNative(tmSp);
}

NativeShared CallToolPropRowMapGet(const NativeShared& panelSp) noexcept {
    NativeShared outMap{};
    ToolPropRowMapGetFn fn = gResolvedRowMapGetFn;
    if (!fn && gHost && gBinding.rvaToolPropRowMapGet) {
        fn = RawFn<ToolPropRowMapGetFn>(gBinding.rvaToolPropRowMapGet);
    }
    if (!panelSp.object || !fn) return outMap;
    NativeShared arg = RetainNative(panelSp);
    __try {
        fn(&outMap, &arg);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ReleaseNative(arg);
        ReleaseNative(outMap);
    }
    return outMap;
}

NativeShared CallToolPropRowGetCtrl(const NativeShared& rowSp) noexcept {
    NativeShared outCtrl{};
    if (!rowSp.object || !gHost || !gBinding.rvaToolPropRowGetCtrl) return outCtrl;
    NativeShared arg = RetainNative(rowSp);
    __try {
        RawFn<ToolPropRowGetCtrlFn>(gBinding.rvaToolPropRowGetCtrl)(&outCtrl, &arg);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ReleaseNative(arg);
        ReleaseNative(outCtrl);
    }
    return outCtrl;
}

NativeShared CallToolPropRowGetCheckBox(const NativeShared& rowSp) noexcept {
    NativeShared outCb{};
    if (!rowSp.object || !gGetRowCheckBoxFn) return outCb;
    NativeShared arg = RetainNative(rowSp);
    __try {
        gGetRowCheckBoxFn(&outCb, &arg);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ReleaseNative(arg);
        ReleaseNative(outCb);
    }
    return outCb;
}

void CallPwControlSetEnabled(void* ctrlObj, int32_t enabled) noexcept {
    if (!ctrlObj || !NativeReadable(ctrlObj, sizeof(void*))) return;
    using CtrlSetEnabledFn = void (*)(void*, int32_t);
    __try {
        auto** vtbl = *reinterpret_cast<void***>(ctrlObj);
        if (vtbl && NativeReadable(vtbl, 0x70u) && vtbl[13]) {
            reinterpret_cast<CtrlSetEnabledFn>(vtbl[13])(ctrlObj, enabled ? 1 : 0);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

void CallLeadingCheckBoxSync(const NativeShared& rowSp, bool enabled, bool checked, void* skipCtrlObj = nullptr) noexcept {
    NativeShared cbSp = CallToolPropRowGetCheckBox(rowSp);
    if (cbSp.object) {
        CallPwControlSetEnabled(cbSp.object, enabled ? 1 : 0);
        if (cbSp.object != skipCtrlObj) {
            CallCheckBoxSetChecked(cbSp, checked ? 1 : 0);
        }
        ReleaseNative(cbSp);
    }
}

int32_t CallSliderGetValue(const NativeShared& ctrlSp) noexcept {
    if (!ctrlSp.object || !gSliderGetValueFn) return 0;
    NativeShared arg = RetainNative(ctrlSp);
    int32_t val = 0;
    __try {
        val = gSliderGetValueFn(&arg);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ReleaseNative(arg);
        return 0;
    }
    return val;
}

void CallSliderSetValue(const NativeShared& ctrlSp, int32_t value) noexcept {
    if (!ctrlSp.object || !gSliderSetValueFn) return;
    NativeShared arg = RetainNative(ctrlSp);
    __try {
        gSliderSetValueFn(&arg, value);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ReleaseNative(arg);
    }
}

void SyncAllTrackedDefocusRowsOnUiThread(void* skipCtrlObj) {
    if (!gDefocusUiReady || gInSyncCheckBoxes || gShuttingDown.load(std::memory_order_acquire)) return;
    gInSyncCheckBoxes = true;
    const bool prevInRow = gInRowSetEnabledHook;
    gInRowSetEnabledHook = true;

    std::vector<NativeShared> panels;
    {
        std::lock_guard<std::mutex> lk(gPanelMutex);
        size_t write = 0;
        for (size_t i = 0; i < gTrackedPanels.size(); ++i) {
            NativeShared p = LockWeak(gTrackedPanels[i]);
            if (p.object) {
                panels.push_back(p);
                if (write != i) gTrackedPanels[write] = gTrackedPanels[i];
                ++write;
            } else {
                ReleaseWeak(gTrackedPanels[i]);
            }
        }
        gTrackedPanels.resize(write);
    }

    const bool modOn       = gEnabled.load(std::memory_order_acquire);
    const bool defEnabled  = modOn && gActiveDefocusEnabled.load(std::memory_order_acquire);
    const int32_t defPct   = static_cast<int32_t>((std::max)(uint32_t(kDefocusMinPct), (std::min)(uint32_t(kDefocusMaxPct), gActiveDefocusPct.load(std::memory_order_acquire))));
    const bool applyMat    = modOn && gCachedDefocus.applyToMaterial;
    const bool isMatTip    = gActiveIsMaterialTip.load(std::memory_order_acquire);

    for (auto& panelSp : panels) {
        NativeShared rowMapSp = CallToolPropRowMapGet(panelSp);
        NativeShared hardRowSp{}, defRowSp{}, defMatRowSp{};
        if (rowMapSp.object) {
            LookupNativePropMap(rowMapSp.object, kPropBrushHardness, hardRowSp, true);
            LookupNativePropMap(rowMapSp.object, kPropColorMixDefocus, defRowSp, true);
            LookupNativePropMap(rowMapSp.object, kPropColorMixDefocusMaterial, defMatRowSp, true);
        }
        ReleaseNative(rowMapSp);

        bool hardNativeEn = !isMatTip;
        if (hardRowSp.object) {
            auto it = gPanelHardnessNativeEnabled.find(hardRowSp.object);
            if (it != gPanelHardnessNativeEnabled.end()) hardNativeEn = it->second;
            if (isMatTip) hardNativeEn = false;

            const bool hardSliderEn = modOn ? (hardNativeEn && !defEnabled) : hardNativeEn;
            CallRowSetEnabledBoth(hardRowSp, hardSliderEn ? 1 : 0);
            if (modOn) {
                const bool hardCbEn  = hardNativeEn;
                const bool hardCbChk = hardNativeEn && !defEnabled;
                CallLeadingCheckBoxSync(hardRowSp, hardCbEn, hardCbChk, skipCtrlObj);
            }
            ReleaseNative(hardRowSp);
        }
        if (defRowSp.object) {
            CallRowSetEnabledBoth(defRowSp, defEnabled ? 1 : 0);
            CallLeadingCheckBoxSync(defRowSp, modOn, defEnabled, skipCtrlObj);
            NativeShared ctrlSp = CallToolPropRowGetCtrl(defRowSp);
            if (ctrlSp.object && ctrlSp.object != skipCtrlObj) {
                CallSliderSetValue(ctrlSp, defPct);
            }
            ReleaseNative(ctrlSp);
            ReleaseNative(defRowSp);
        }
        if (defMatRowSp.object) {
            CallRowSetEnabledBoth(defMatRowSp, defEnabled ? 1 : 0);
            NativeShared ctrlSp = CallToolPropRowGetCtrl(defMatRowSp);
            if (ctrlSp.object && ctrlSp.object != skipCtrlObj) {
                CallCheckBoxSetChecked(ctrlSp, applyMat ? 1 : 0);
            }
            ReleaseNative(ctrlSp);
            ReleaseNative(defMatRowSp);
        }
        ReleaseNative(panelSp);
    }

    gInRowSetEnabledHook = prevInRow;
    gInSyncCheckBoxes = false;
}

void SyncAllTrackedNormTransCheckboxesOnUiThread(void* skipCtrlObj) {
    if (!gBinding.hasNativeCheckBoxUi || gInSyncCheckBoxes || gShuttingDown.load(std::memory_order_acquire)) return;
    gInSyncCheckBoxes = true;
    const bool prevInRow = gInRowSetEnabledHook;
    gInRowSetEnabledHook = true;
    std::vector<NativeShared> panels;
    {
        std::lock_guard<std::mutex> lk(gPanelMutex);
        size_t write = 0;
        for (size_t i = 0; i < gTrackedPanels.size(); ++i) {
            NativeShared p = LockWeak(gTrackedPanels[i]);
            if (p.object) {
                panels.push_back(p);
                if (write != i) gTrackedPanels[write] = gTrackedPanels[i];
                ++write;
            } else {
                ReleaseWeak(gTrackedPanels[i]);
            }
        }
        gTrackedPanels.resize(write);
    }

    const bool wantEnabled = gEnabled.load(std::memory_order_acquire);
    const bool wantChecked = wantEnabled && gActiveNormTrans.load(std::memory_order_acquire);
    const bool colorMixModeActive = wantEnabled && (gActiveMode.load(std::memory_order_acquire) != 0u);
    const bool mixAlphaShouldDisable = ShouldDisableMixAlphaRow(
        colorMixModeActive, gLastNativeWaterColorType, gLastHasUseWaterColor, gLastUseWaterColor);
    const bool compositeDisabledByMix =
        (gLastHasUseWaterColor && gLastUseWaterColor != 0) &&
        (gLastNativeWaterColorType == 0 || gLastNativeWaterColorType == 1);

    for (auto& panelSp : panels) {
        NativeShared rowMapSp = CallToolPropRowMapGet(panelSp);
        NativeShared compRowSp{};
        NativeShared rowSp{};
        NativeShared mixAlphaRowSp{};
        if (rowMapSp.object) {
            LookupNativePropMap(rowMapSp.object, kPropBrushCompositeMode, compRowSp, false);
            LookupNativePropMap(rowMapSp.object, kPropColorMixNormTrans, rowSp, true);
            LookupNativePropMap(rowMapSp.object, kPropBrushMixAlpha, mixAlphaRowSp, true);
        }
        ReleaseNative(rowMapSp);
        if (rowSp.object) {
            bool compEn = gLastCompositeModeEnabled;
            if (compRowSp.object) {
                auto it = gPanelCompositeEnabled.find(compRowSp.object);
                if (it != gPanelCompositeEnabled.end()) compEn = it->second;
            }
            if (compositeDisabledByMix) compEn = false;
            CallRowSetEnabledBoth(rowSp, (wantEnabled && compEn) ? 1 : 0);
            NativeShared ctrlSp = CallToolPropRowGetCtrl(rowSp);
            if (ctrlSp.object && ctrlSp.object != skipCtrlObj) {
                CallCheckBoxSetChecked(ctrlSp, wantChecked ? 1 : 0);
            }
            ReleaseNative(ctrlSp);
            ReleaseNative(rowSp);
        }
        if (mixAlphaRowSp.object) {
            if (std::find(gMixAlphaRowObjs.begin(), gMixAlphaRowObjs.end(), mixAlphaRowSp.object) == gMixAlphaRowObjs.end()) {
                gMixAlphaRowObjs.push_back(mixAlphaRowSp.object);
            }
            if (colorMixModeActive) {
                CallRowSetEnabledBoth(mixAlphaRowSp, 1);
                CallToolPropRowSetEffectorEnabled(mixAlphaRowSp, 1);
            } else if (mixAlphaShouldDisable) {
                CallRowSetEnabledBoth(mixAlphaRowSp, 0);
                CallToolPropRowSetEffectorEnabled(mixAlphaRowSp, 0);
            }
            ReleaseNative(mixAlphaRowSp);
        }
        ReleaseNative(panelSp);
    }
    gInRowSetEnabledHook = prevInRow;
    gInSyncCheckBoxes = false;
}

void RefreshTrackedNormTransRowsOnUiThread() {
    gTrackedPanelRows.clear();
    gCompositeModeRowObjs.clear();
    gNormTransRowObjs.clear();
    gMixAlphaRowObjs.clear();
    gHardnessRowObjs.clear();
    gDefocusRowObjs.clear();
    gDefocusMatRowObjs.clear();
    gNormTransRowsDirty = false;
    std::vector<NativeShared> panels;
    {
        std::lock_guard<std::mutex> lk(gPanelMutex);
        size_t write = 0;
        for (size_t i = 0; i < gTrackedPanels.size(); ++i) {
            NativeShared p = LockWeak(gTrackedPanels[i]);
            if (p.object) {
                panels.push_back(p);
                if (write != i) gTrackedPanels[write] = gTrackedPanels[i];
                ++write;
            } else {
                ReleaseWeak(gTrackedPanels[i]);
            }
        }
        gTrackedPanels.resize(write);
    }
    for (auto& panelSp : panels) {
        NativeShared rowMapSp = CallToolPropRowMapGet(panelSp);
        if (rowMapSp.object) {
            PanelRowTriple triple{};
            triple.panelObj = panelSp.object;
            NativeShared compRowSp{};
            if (LookupNativePropMap(rowMapSp.object, kPropBrushCompositeMode, compRowSp, false) && compRowSp.object) {
                triple.compositeRowObj = compRowSp.object;
                if (std::find(gCompositeModeRowObjs.begin(), gCompositeModeRowObjs.end(), compRowSp.object) == gCompositeModeRowObjs.end()) {
                    gCompositeModeRowObjs.push_back(compRowSp.object);
                }
            }
            NativeShared rowSp{};
            if (LookupNativePropMap(rowMapSp.object, kPropColorMixNormTrans, rowSp, false) && rowSp.object) {
                triple.normTransRowObj = rowSp.object;
                if (std::find(gNormTransRowObjs.begin(), gNormTransRowObjs.end(), rowSp.object) == gNormTransRowObjs.end()) {
                    gNormTransRowObjs.push_back(rowSp.object);
                }
            }
            NativeShared mixAlphaRowSp{};
            if (LookupNativePropMap(rowMapSp.object, kPropBrushMixAlpha, mixAlphaRowSp, false) && mixAlphaRowSp.object) {
                triple.mixAlphaRowObj = mixAlphaRowSp.object;
                if (std::find(gMixAlphaRowObjs.begin(), gMixAlphaRowObjs.end(), mixAlphaRowSp.object) == gMixAlphaRowObjs.end()) {
                    gMixAlphaRowObjs.push_back(mixAlphaRowSp.object);
                }
            }
            NativeShared hardRowSp{};
            if (LookupNativePropMap(rowMapSp.object, kPropBrushHardness, hardRowSp, false) && hardRowSp.object) {
                triple.hardnessRowObj = hardRowSp.object;
                if (std::find(gHardnessRowObjs.begin(), gHardnessRowObjs.end(), hardRowSp.object) == gHardnessRowObjs.end()) {
                    gHardnessRowObjs.push_back(hardRowSp.object);
                }
            }
            NativeShared defRowSp{};
            if (LookupNativePropMap(rowMapSp.object, kPropColorMixDefocus, defRowSp, false) && defRowSp.object) {
                triple.defocusRowObj = defRowSp.object;
                if (std::find(gDefocusRowObjs.begin(), gDefocusRowObjs.end(), defRowSp.object) == gDefocusRowObjs.end()) {
                    gDefocusRowObjs.push_back(defRowSp.object);
                }
            }
            NativeShared defMatRowSp{};
            if (LookupNativePropMap(rowMapSp.object, kPropColorMixDefocusMaterial, defMatRowSp, false) && defMatRowSp.object) {
                triple.defocusMatRowObj = defMatRowSp.object;
                if (std::find(gDefocusMatRowObjs.begin(), gDefocusMatRowObjs.end(), defMatRowSp.object) == gDefocusMatRowObjs.end()) {
                    gDefocusMatRowObjs.push_back(defMatRowSp.object);
                }
            }
            if (triple.compositeRowObj || triple.normTransRowObj || triple.mixAlphaRowObj ||
                triple.hardnessRowObj || triple.defocusRowObj || triple.defocusMatRowObj) {
                gTrackedPanelRows.push_back(triple);
            }
        }
        ReleaseNative(rowMapSp);
        ReleaseNative(panelSp);
    }
    // Prune stale caches if they grow large
    if (gPanelCompositeEnabled.size() > 64u) {
        std::unordered_map<void*, bool> pruned;
        for (void* cr : gCompositeModeRowObjs) {
            auto it = gPanelCompositeEnabled.find(cr);
            if (it != gPanelCompositeEnabled.end()) pruned[cr] = it->second;
        }
        gPanelCompositeEnabled.swap(pruned);
    }
    if (gPanelHardnessNativeEnabled.size() > 64u) {
        std::unordered_map<void*, bool> pruned;
        for (void* hr : gHardnessRowObjs) {
            auto it = gPanelHardnessNativeEnabled.find(hr);
            if (it != gPanelHardnessNativeEnabled.end()) pruned[hr] = it->second;
        }
        gPanelHardnessNativeEnabled.swap(pruned);
    }
}

bool IsRowInListOnUiThread(std::vector<void*>& list, void* rowObj, bool allowRefresh) {
    if (!rowObj) return false;
    for (void* p : list) {
        if (p == rowObj) return true;
    }
    if (!allowRefresh && !gNormTransRowsDirty) return false;
    RefreshTrackedNormTransRowsOnUiThread();
    for (void* p : list) {
        if (p == rowObj) return true;
    }
    return false;
}

bool IsTrackedHardnessRowOnUiThread(void* rowObj, bool allowRefresh) {
    return IsRowInListOnUiThread(gHardnessRowObjs, rowObj, allowRefresh);
}
bool IsTrackedDefocusRowOnUiThread(void* rowObj, bool allowRefresh) {
    return IsRowInListOnUiThread(gDefocusRowObjs, rowObj, allowRefresh);
}
bool IsTrackedDefocusMatRowOnUiThread(void* rowObj, bool allowRefresh) {
    return IsRowInListOnUiThread(gDefocusMatRowObjs, rowObj, allowRefresh);
}

bool IsTrackedCompositeModeRowOnUiThread(void* rowObj, bool allowRefresh) {
    if (!rowObj) return false;
    for (void* p : gCompositeModeRowObjs) {
        if (p == rowObj) return true;
    }
    if (!allowRefresh && !gNormTransRowsDirty) return false;
    RefreshTrackedNormTransRowsOnUiThread();
    for (void* p : gCompositeModeRowObjs) {
        if (p == rowObj) return true;
    }
    return false;
}

bool IsTrackedNormTransRowOnUiThread(void* rowObj, bool allowRefresh) {
    if (!rowObj) return false;
    for (void* p : gNormTransRowObjs) {
        if (p == rowObj) return true;
    }
    if (!allowRefresh && !gNormTransRowsDirty) return false;
    RefreshTrackedNormTransRowsOnUiThread();
    for (void* p : gNormTransRowObjs) {
        if (p == rowObj) return true;
    }
    return false;
}

bool IsTrackedMixAlphaRowOnUiThread(void* rowObj, bool allowRefresh) {
    if (!rowObj) return false;
    for (void* p : gMixAlphaRowObjs) {
        if (p == rowObj) return true;
    }
    if (!allowRefresh && !gNormTransRowsDirty) return false;
    RefreshTrackedNormTransRowsOnUiThread();
    for (void* p : gMixAlphaRowObjs) {
        if (p == rowObj) return true;
    }
    return false;
}

bool IsCompositeModeEnabledForNormTransRowOnUiThread(void* ntRowObj) noexcept {
    for (const auto& t : gTrackedPanelRows) {
        if (t.normTransRowObj == ntRowObj && t.compositeRowObj != nullptr) {
            auto it = gPanelCompositeEnabled.find(t.compositeRowObj);
            if (it != gPanelCompositeEnabled.end()) return it->second;
        }
    }
    if (gLastUseWaterColor != 0 && (gLastNativeWaterColorType == 0 || gLastNativeWaterColorType == 1)) {
        return false;
    }
    return gLastCompositeModeEnabled;
}

void MirrorCompositeEnabledToPairedNormTransOnUiThread(void* compRowObj, bool compEn) {
    void* targetPanelObj = nullptr;
    for (const auto& t : gTrackedPanelRows) {
        if (t.compositeRowObj == compRowObj && t.normTransRowObj != nullptr) {
            targetPanelObj = t.panelObj;
            break;
        }
    }
    if (!targetPanelObj) return;
    NativeShared panelSp{};
    {
        std::lock_guard<std::mutex> lk(gPanelMutex);
        for (const auto& w : gTrackedPanels) {
            NativeShared p = LockWeak(w);
            if (p.object == targetPanelObj) {
                panelSp = p;
                break;
            }
            ReleaseNative(p);
        }
    }
    if (!panelSp.object) return;
    NativeShared rowMapSp = CallToolPropRowMapGet(panelSp);
    NativeShared ntRowSp{};
    if (rowMapSp.object) {
        LookupNativePropMap(rowMapSp.object, kPropColorMixNormTrans, ntRowSp, true);
    }
    ReleaseNative(rowMapSp);
    ReleaseNative(panelSp);
    if (ntRowSp.object) {
        const bool prev = gInRowSetEnabledHook;
        gInRowSetEnabledHook = true;
        const bool wantEn = gEnabled.load(std::memory_order_acquire) && compEn;
        CallRowSetEnabledBoth(ntRowSp, wantEn ? 1 : 0);
        gInRowSetEnabledHook = prev;
        ReleaseNative(ntRowSp);
    }
}

void HookToolPropRowSetEnabled1(NativeShared* rowSp, int32_t enabled) {
    if (!gOrigRowSetEnabled1) return;
    NativeShared mixAlphaSnap{};
    NativeShared leadingCbRowSnap{};
    bool leadingCbWantEn  = false;
    bool leadingCbWantChk = false;
    int  mixAlphaEffAction = -1; // -1 = none, 0 = disable effector btn, 1 = enable effector btn
    if (!gInRowSetEnabledHook && !gShuttingDown.load(std::memory_order_acquire) &&
        gBinding.hasNativeCheckBoxUi && rowSp && rowSp->object) {
        gInRowSetEnabledHook = true;
        if (IsTrackedCompositeModeRowOnUiThread(rowSp->object, gNormTransRowsDirty)) {
            const bool compEn = (enabled != 0);
            gPanelCompositeEnabled[rowSp->object] = compEn;
            gLastCompositeModeEnabled = compEn;
        } else if (IsTrackedNormTransRowOnUiThread(rowSp->object, enabled == 0)) {
            gUiThreadId.store(GetCurrentThreadId(), std::memory_order_release);
            EnsureUiSyncTimerOnUiThread();
            const ULONGLONG now = GetTickCount64();
            if (now - gLastUiRefreshTick >= 16ull) {
                ActiveSubToolInfo info{};
                QueryActiveSubToolOnUiThread(info, false);
            }
            const bool compEn = IsCompositeModeEnabledForNormTransRowOnUiThread(rowSp->object);
            enabled = (gEnabled.load(std::memory_order_acquire) && compEn) ? 1 : 0;
        } else if (enabled == 0 && IsTrackedMixAlphaRowOnUiThread(rowSp->object, true)) {
            gUiThreadId.store(GetCurrentThreadId(), std::memory_order_release);
            EnsureUiSyncTimerOnUiThread();
            ActiveSubToolInfo info{};
            const bool unlock = gEnabled.load(std::memory_order_acquire) &&
                                QueryActiveSubToolOnUiThread(info, false) &&
                                info.effectiveMode != PaintMode::Normal;
            if (unlock) {
                enabled = 1;
                mixAlphaSnap = RetainNative(*rowSp);
                mixAlphaEffAction = 1;
            } else {
                mixAlphaSnap = RetainNative(*rowSp);
                mixAlphaEffAction = 0;
            }
        } else if (gDefocusUiReady && IsTrackedHardnessRowOnUiThread(rowSp->object, gNormTransRowsDirty)) {
            gUiThreadId.store(GetCurrentThreadId(), std::memory_order_release);
            EnsureUiSyncTimerOnUiThread();
            const ULONGLONG now = GetTickCount64();
            if (now - gLastUiRefreshTick >= 16ull) {
                ActiveSubToolInfo info{};
                QueryActiveSubToolOnUiThread(info, false);
            }
            const bool hardNativeEn = (enabled != 0);
            gPanelHardnessNativeEnabled[rowSp->object] = hardNativeEn;
            gLastHardnessNativeEnabled = hardNativeEn;
            const bool modOn = gEnabled.load(std::memory_order_acquire);
            const bool defOn = modOn && gActiveDefocusEnabled.load(std::memory_order_acquire);
            if (defOn) {
                enabled = 0;
            }
            if (modOn) {
                leadingCbRowSnap = RetainNative(*rowSp);
                leadingCbWantEn  = hardNativeEn;
                leadingCbWantChk = hardNativeEn && !defOn;
            }
        } else if (gDefocusUiReady && IsTrackedDefocusRowOnUiThread(rowSp->object, enabled == 0)) {
            gUiThreadId.store(GetCurrentThreadId(), std::memory_order_release);
            EnsureUiSyncTimerOnUiThread();
            const ULONGLONG now = GetTickCount64();
            if (now - gLastUiRefreshTick >= 16ull) {
                ActiveSubToolInfo info{};
                QueryActiveSubToolOnUiThread(info, false);
            }
            const bool modOn = gEnabled.load(std::memory_order_acquire);
            const bool defOn = modOn && gActiveDefocusEnabled.load(std::memory_order_acquire);
            enabled = defOn ? 1 : 0;
            leadingCbRowSnap = RetainNative(*rowSp);
            leadingCbWantEn  = modOn;
            leadingCbWantChk = defOn;
        } else if (gDefocusUiReady && IsTrackedDefocusMatRowOnUiThread(rowSp->object, enabled == 0)) {
            gUiThreadId.store(GetCurrentThreadId(), std::memory_order_release);
            EnsureUiSyncTimerOnUiThread();
            const ULONGLONG now = GetTickCount64();
            if (now - gLastUiRefreshTick >= 16ull) {
                ActiveSubToolInfo info{};
                QueryActiveSubToolOnUiThread(info, false);
            }
            enabled = (gEnabled.load(std::memory_order_acquire) && gActiveDefocusEnabled.load(std::memory_order_acquire)) ? 1 : 0;
        }
        gInRowSetEnabledHook = false;
    }
    gOrigRowSetEnabled1(rowSp, enabled);
    if (mixAlphaEffAction >= 0 && mixAlphaSnap.object) {
        CallToolPropRowSetEffectorEnabled(mixAlphaSnap, mixAlphaEffAction);
        ReleaseNative(mixAlphaSnap);
    }
    if (leadingCbRowSnap.object && !gInSyncCheckBoxes && !gShuttingDown.load(std::memory_order_acquire)) {
        CallLeadingCheckBoxSync(leadingCbRowSnap, leadingCbWantEn, leadingCbWantChk);
    }
    ReleaseNative(leadingCbRowSnap);
}

void HookToolPropRowSetEnabled2(NativeShared* rowSp, int32_t enabled) {
    if (!gOrigRowSetEnabled2) return;
    NativeShared rowSnap{};
    NativeShared mixAlphaSnap{};
    enum class TrackedKind { None, Comp, NormTrans, Hardness, Defocus, DefocusMat };
    TrackedKind kind = TrackedKind::None;
    bool compEnVal = true;
    bool hardNativeEnVal = true;
    void* compRowObj = nullptr;
    int  mixAlphaEffAction = -1; // -1 = none, 0 = disable effector btn, 1 = enable effector btn
    if (!gInRowSetEnabledHook && !gShuttingDown.load(std::memory_order_acquire) &&
        gBinding.hasNativeCheckBoxUi && rowSp && rowSp->object) {
        gInRowSetEnabledHook = true;
        if (IsTrackedCompositeModeRowOnUiThread(rowSp->object, gNormTransRowsDirty)) {
            kind = TrackedKind::Comp;
            compRowObj = rowSp->object;
            compEnVal = (enabled != 0);
            gPanelCompositeEnabled[compRowObj] = compEnVal;
            gLastCompositeModeEnabled = compEnVal;
        } else if (IsTrackedNormTransRowOnUiThread(rowSp->object, enabled == 0)) {
            kind = TrackedKind::NormTrans;
            gUiThreadId.store(GetCurrentThreadId(), std::memory_order_release);
            rowSnap = RetainNative(*rowSp);
            const bool compEn = IsCompositeModeEnabledForNormTransRowOnUiThread(rowSp->object);
            enabled = (gEnabled.load(std::memory_order_acquire) && compEn) ? 1 : 0;
        } else if (enabled == 0 && IsTrackedMixAlphaRowOnUiThread(rowSp->object, true)) {
            gUiThreadId.store(GetCurrentThreadId(), std::memory_order_release);
            ActiveSubToolInfo info{};
            const bool unlock = gEnabled.load(std::memory_order_acquire) &&
                                QueryActiveSubToolOnUiThread(info, false) &&
                                info.effectiveMode != PaintMode::Normal;
            if (unlock) {
                enabled = 1;
                mixAlphaSnap = RetainNative(*rowSp);
                mixAlphaEffAction = 1;
            } else {
                mixAlphaSnap = RetainNative(*rowSp);
                mixAlphaEffAction = 0;
            }
        } else if (gDefocusUiReady && IsTrackedHardnessRowOnUiThread(rowSp->object, gNormTransRowsDirty)) {
            kind = TrackedKind::Hardness;
            gUiThreadId.store(GetCurrentThreadId(), std::memory_order_release);
            rowSnap = RetainNative(*rowSp);
            hardNativeEnVal = (enabled != 0);
            gPanelHardnessNativeEnabled[rowSp->object] = hardNativeEnVal;
            gLastHardnessNativeEnabled = hardNativeEnVal;
            if (gEnabled.load(std::memory_order_acquire) && gActiveDefocusEnabled.load(std::memory_order_acquire)) {
                enabled = 0;
            }
        } else if (gDefocusUiReady && IsTrackedDefocusRowOnUiThread(rowSp->object, enabled == 0)) {
            kind = TrackedKind::Defocus;
            gUiThreadId.store(GetCurrentThreadId(), std::memory_order_release);
            rowSnap = RetainNative(*rowSp);
            enabled = (gEnabled.load(std::memory_order_acquire) && gActiveDefocusEnabled.load(std::memory_order_acquire)) ? 1 : 0;
        } else if (gDefocusUiReady && IsTrackedDefocusMatRowOnUiThread(rowSp->object, enabled == 0)) {
            kind = TrackedKind::DefocusMat;
            gUiThreadId.store(GetCurrentThreadId(), std::memory_order_release);
            rowSnap = RetainNative(*rowSp);
            enabled = (gEnabled.load(std::memory_order_acquire) && gActiveDefocusEnabled.load(std::memory_order_acquire)) ? 1 : 0;
        }
        gInRowSetEnabledHook = false;
    }
    gOrigRowSetEnabled2(rowSp, enabled);
    if (kind == TrackedKind::Comp && compRowObj && !gInSyncCheckBoxes && !gShuttingDown.load(std::memory_order_acquire)) {
        MirrorCompositeEnabledToPairedNormTransOnUiThread(compRowObj, compEnVal);
    }
    if (mixAlphaEffAction >= 0 && mixAlphaSnap.object) {
        CallToolPropRowSetEffectorEnabled(mixAlphaSnap, mixAlphaEffAction);
        ReleaseNative(mixAlphaSnap);
    }
    if (rowSnap.object && !gInSyncCheckBoxes && !gShuttingDown.load(std::memory_order_acquire)) {
        if (kind == TrackedKind::NormTrans) {
            ActiveSubToolInfo info{};
            QueryActiveSubToolOnUiThread(info, false);
            const bool wantChecked =
                gEnabled.load(std::memory_order_acquire) &&
                gActiveNormTrans.load(std::memory_order_acquire);
            NativeShared ctrlSp = CallToolPropRowGetCtrl(rowSnap);
            if (ctrlSp.object) {
                CallCheckBoxSetChecked(ctrlSp, wantChecked ? 1 : 0);
                ReleaseNative(ctrlSp);
            }
        } else if (kind == TrackedKind::Hardness) {
            const ULONGLONG now = GetTickCount64();
            if (now - gLastUiRefreshTick >= 16ull) {
                ActiveSubToolInfo info{};
                QueryActiveSubToolOnUiThread(info, false);
            }
            const bool modOn = gEnabled.load(std::memory_order_acquire);
            const bool defOn = modOn && gActiveDefocusEnabled.load(std::memory_order_acquire);
            if (modOn) {
                CallLeadingCheckBoxSync(rowSnap, hardNativeEnVal, hardNativeEnVal && !defOn);
            }
        } else if (kind == TrackedKind::Defocus) {
            const ULONGLONG now = GetTickCount64();
            if (now - gLastUiRefreshTick >= 16ull) {
                ActiveSubToolInfo info{};
                QueryActiveSubToolOnUiThread(info, false);
            }
            const bool modOn = gEnabled.load(std::memory_order_acquire);
            const bool defOn = modOn && gActiveDefocusEnabled.load(std::memory_order_acquire);
            CallLeadingCheckBoxSync(rowSnap, modOn, defOn);
            NativeShared ctrlSp = CallToolPropRowGetCtrl(rowSnap);
            if (ctrlSp.object) {
                const uint32_t clampedPct = (std::max)(uint32_t(kDefocusMinPct), (std::min)(uint32_t(kDefocusMaxPct), gActiveDefocusPct.load(std::memory_order_acquire)));
                CallSliderSetValue(ctrlSp, static_cast<int32_t>(clampedPct));
                ReleaseNative(ctrlSp);
            }
        } else if (kind == TrackedKind::DefocusMat) {
            const ULONGLONG now = GetTickCount64();
            if (now - gLastUiRefreshTick >= 16ull) {
                ActiveSubToolInfo info{};
                QueryActiveSubToolOnUiThread(info, false);
            }
            const bool modOn = gEnabled.load(std::memory_order_acquire);
            const bool applyMat = modOn && gCachedDefocus.applyToMaterial;
            NativeShared ctrlSp = CallToolPropRowGetCtrl(rowSnap);
            if (ctrlSp.object) {
                CallCheckBoxSetChecked(ctrlSp, applyMat ? 1 : 0);
                ReleaseNative(ctrlSp);
            }
        }
    }
    ReleaseNative(rowSnap);
}

void HookRebuildPanelWidgets(NativeShared* panelSp, int32_t arg2, int32_t arg3, int32_t arg4, int32_t isSubToolDetail) {
    if (!gOrigRebuildPanelWidgets) return;
    NativeShared panelSnap{};
    if (!gShuttingDown.load(std::memory_order_acquire) && panelSp && panelSp->object) {
        if (gPanelIsSubToolDetail.size() > 64u) gPanelIsSubToolDetail.clear();
        gPanelIsSubToolDetail[panelSp->object] = (isSubToolDetail != 0);
        panelSnap = RetainNative(*panelSp);
        TrackToolPropPanel(panelSnap);
        gNormTransRowsDirty = true;
    }
    const int prevMode = gCurRebuildDetailMode;
    gCurRebuildDetailMode = (isSubToolDetail != 0) ? 1 : 0;
    gOrigRebuildPanelWidgets(panelSp, arg2, arg3, arg4, isSubToolDetail);
    gCurRebuildDetailMode = prevMode;
    if (panelSnap.object) {
        gNormTransRowsDirty = true;
        ReleaseNative(panelSnap);
    }
}

void HookUpdateEyeButton(NativeShared* panelSp, int32_t propId, int32_t visible) {
    if (!gOrigUpdateEyeButton) return;
    if (!gShuttingDown.load(std::memory_order_acquire)) {
        if (panelSp && panelSp->object) {
            if (gPanelIsSubToolDetail.size() > 64u) gPanelIsSubToolDetail.clear();
            gPanelIsSubToolDetail[panelSp->object] = true;
        }
        if (propId == kPropColorMixNormTrans || propId == kPropColorMixDefocus || propId == kPropColorMixDefocusMaterial) {
            gUiThreadId.store(GetCurrentThreadId(), std::memory_order_release);
            const ULONGLONG now = GetTickCount64();
            if (gCachedSubToolKey.empty() || now - gLastUiRefreshTick >= 16ull) {
                ActiveSubToolInfo info{};
                QueryActiveSubToolOnUiThread(info, false);
            }
            if (propId == kPropColorMixNormTrans) {
                visible = LookupStoredNormTransVisible(gCachedSubToolKey) ? 1 : 0;
            } else if (propId == kPropColorMixDefocus) {
                visible = LookupStoredDefocusVisible(gCachedSubToolKey) ? 1 : 0;
            } else {
                visible = LookupStoredDefocusMatVisible(gCachedSubToolKey) ? 1 : 0;
            }
        }
    }
    gOrigUpdateEyeButton(panelSp, propId, visible);
}

int32_t EntryFindSynthPropId(const void* entryObj) noexcept {
    if (!entryObj || !NativeReadable(entryObj, 0x40u)) return 0;
    const int32_t* pBegin = nullptr;
    const int32_t* pEnd   = nullptr;
    if (!SafeRead(entryObj, 0x30u, pBegin) || !SafeRead(entryObj, 0x38u, pEnd)) return 0;
    if (!pBegin || !pEnd || pEnd <= pBegin) return 0;
    const ptrdiff_t n = pEnd - pBegin;
    if (n <= 0 || n > 8) return 0;
    if (!NativeReadable(pBegin, size_t(n) * sizeof(int32_t))) return 0;
    for (ptrdiff_t i = 0; i < n; ++i) {
        int32_t id = 0;
        if (SafeCopyBytes(&id, pBegin + i, sizeof(id)) &&
            (id == kPropColorMixNormTrans || id == kPropColorMixDefocus || id == kPropColorMixDefocusMaterial)) {
            return id;
        }
    }
    return 0;
}

void SafeCallUpdateEyeButtonForProp(const NativeShared& panelSnap, int32_t propId, bool newVis) noexcept {
    if (!panelSnap.object || !gOrigUpdateEyeButton) return;
    NativeShared pArg = RetainNative(panelSnap);
    __try {
        gOrigUpdateEyeButton(&pArg, propId, newVis ? 1 : 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ReleaseNative(pArg);
    }
}

void SafeCallUpdateEyeButton(const NativeShared& panelSnap, bool newVis) noexcept {
    SafeCallUpdateEyeButtonForProp(panelSnap, kPropColorMixNormTrans, newVis);
}

bool ExtractNodeKeyFromNodeObj(const void* nodeObj, std::wstring& outKey) {
    outKey.clear();
    if (!nodeObj || !NativeReadable(nodeObj, size_t(gBinding.offNodeName) + 0x30u)) return false;
    uint8_t uuid[16]{};
    if (SafeCopyBytes(uuid, CBytes(nodeObj) + gBinding.offNodeUuid, sizeof(uuid))) {
        outKey = FormatUuidKey(uuid);
    }
    if (outKey.empty()) {
        std::wstring nm = ReadNativePwString(CBytes(nodeObj) + gBinding.offNodeName);
        if (!nm.empty()) {
            std::wstring clean = L"n_";
            for (wchar_t c : nm) {
                if (c != L',' && c != L':' && c != L'=' && c != L';' && c != L'\r' && c != L'\n') {
                    clean.push_back(c);
                }
            }
            if (clean.size() > 2 && clean.size() <= 96) outKey = std::move(clean);
        }
    }
    return !outKey.empty();
}

// Walk CSP/UDM ToolNode hierarchy (verified identical on CSP 5.2.1 & UDM 4.0.5):
//   +0x08..+0x10: std::vector<NativeShared> children (stride 16 bytes)
//   +0x20:        NativeShared subTool (non-null => leaf SubTool node)
//   +0x50..+0x58: NativeWeak parent
void CollectLeafSubToolKeysRec(const void* nodeObj, int depth, std::vector<std::wstring>& outKeys) {
    if (!nodeObj || depth > 8 || outKeys.size() >= kMaxStoredModes || !NativeReadable(nodeObj, 0x60u)) {
        return;
    }
    void* subToolObj = nullptr;
    if (SafeRead(nodeObj, 0x20u, subToolObj) && subToolObj != nullptr) {
        std::wstring k;
        if (ExtractNodeKeyFromNodeObj(nodeObj, k)) {
            outKeys.push_back(std::move(k));
        }
    }
    const NativeShared* chBeg = nullptr;
    const NativeShared* chEnd = nullptr;
    if (!SafeRead(nodeObj, 0x08u, chBeg) || !SafeRead(nodeObj, 0x10u, chEnd)) return;
    if (!chBeg || !chEnd || chEnd <= chBeg) return;
    const ptrdiff_t n = chEnd - chBeg;
    if (n <= 0 || n > 512) return;
    if (!NativeReadable(chBeg, size_t(n) * sizeof(NativeShared))) return;
    for (ptrdiff_t i = 0; i < n && outKeys.size() < kMaxStoredModes; ++i) {
        NativeShared ch{};
        if (SafeCopyBytes(&ch, chBeg + i, sizeof(ch)) && ch.object) {
            CollectLeafSubToolKeysRec(ch.object, depth + 1, outKeys);
        }
    }
}

bool CollectSubToolKeysForCopyScopeOnUiThread(int levelsUp, std::vector<std::wstring>& outKeys) {
    outKeys.clear();
    if (!gHost || !gBinding.present || !gBinding.rvaToolMgrGetInstance || !gBinding.rvaToolMgrGetSubTool) {
        return false;
    }
    NativeShared tmSp{};
    NativeShared stSp{};
    __try {
        RawFn<ToolMgrGetInstanceFn>(gBinding.rvaToolMgrGetInstance)(&tmSp);
        if (tmSp.object) {
            RawFn<ToolMgrGetSubToolFn>(gBinding.rvaToolMgrGetSubTool)(tmSp.object, &stSp, kSubToolMode);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}

    if (stSp.object && NativeReadable(stSp.object, size_t(gBinding.offSubToolNodeWeak) + 0x10u)) {
        NativeWeak leafWeak{};
        SafeRead(stSp.object, gBinding.offSubToolNodeWeak, leafWeak.object);
        SafeRead(stSp.object, size_t(gBinding.offSubToolNodeWeak) + 8u, leafWeak.control);
        NativeShared curSp = LockWeak(leafWeak);
        if (curSp.object) {
            const int clampedLevels = (std::max)(1, (std::min)(3, levelsUp));
            for (int up = 0; up < clampedLevels; ++up) {
                if (!NativeReadable(curSp.object, 0x60u)) break;
                NativeWeak pWeak{};
                SafeRead(curSp.object, 0x50u, pWeak.object);
                SafeRead(curSp.object, 0x58u, pWeak.control);
                NativeShared parentSp = LockWeak(pWeak);
                if (!parentSp.object) break;
                ReleaseNative(curSp);
                curSp = parentSp;
            }
            CollectLeafSubToolKeysRec(curSp.object, 0, outKeys);
            ReleaseNative(curSp);
        }
    }
    ReleaseNative(stSp);
    ReleaseNative(tmSp);

    if (!outKeys.empty()) {
        std::sort(outKeys.begin(), outKeys.end());
        outKeys.erase(std::unique(outKeys.begin(), outKeys.end()), outKeys.end());
    }
    return !outKeys.empty();
}

int32_t SafeAtomGetId(void* atomDesc) noexcept {
    if (!atomDesc || !gAtomGetIdFn) return 0;
    __try {
        return gAtomGetIdFn(atomDesc);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

int ResolveCopyScopeLevels(int32_t cmdAtom, void* groupDesc, void* allDesc) noexcept {
    const int32_t idGroup = SafeAtomGetId(groupDesc);
    const int32_t idAll   = SafeAtomGetId(allDesc);
    if (idGroup != 0 && cmdAtom == idGroup) return 1; // Same sub tool group
    if (idAll   != 0 && cmdAtom == idAll)   return 3; // All sub tools
    return 2;                                          // Same tool
}

void HookCopyVisibility(void* self, int32_t cmdAtom, int32_t propId) {
    if (!gOrigCopyVisibility) return;
    const bool isSynth =
        !gShuttingDown.load(std::memory_order_acquire) &&
        gEnabled.load(std::memory_order_acquire) &&
        (propId == kPropColorMixNormTrans || propId == kPropColorMixDefocus || propId == kPropColorMixDefocusMaterial);
    if (!isSynth) {
        gOrigCopyVisibility(self, cmdAtom, propId);
        return;
    }
    gUiThreadId.store(GetCurrentThreadId(), std::memory_order_release);
    ActiveSubToolInfo info{};
    QueryActiveSubToolOnUiThread(info, true);
    const int levelsUp = ResolveCopyScopeLevels(cmdAtom, gAtomCopyVisGroupDesc, gAtomCopyVisAllDesc);

    std::vector<std::wstring> keys;
    CollectSubToolKeysForCopyScopeOnUiThread(levelsUp, keys);
    if (!info.key.empty() && std::find(keys.begin(), keys.end(), info.key) == keys.end()) {
        keys.push_back(info.key);
    }

    bool curVis = true;
    if (propId == kPropColorMixNormTrans) {
        curVis = LookupStoredNormTransVisible(info.key);
    } else if (propId == kPropColorMixDefocus) {
        curVis = LookupStoredDefocusVisible(info.key);
    } else {
        curVis = LookupStoredDefocusMatVisible(info.key);
    }

    bool anyChanged = false;
    AcquireSRWLockExclusive(&gStoreLock);
    if (keys.size() <= 1u) {
        // Fallback if hierarchy walk returned only active tool: also include already-known side-table keys
        for (const auto& kv : gStore.entries) keys.push_back(kv.first);
        for (const auto& kv : gNormTransStore.entries) keys.push_back(kv.first);
        for (const auto& kv : gDefocusStore.entries) keys.push_back(kv.first);
        std::sort(keys.begin(), keys.end());
        keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
    }
    for (const auto& k : keys) {
        if (k.empty()) continue;
        if (propId == kPropColorMixNormTrans) {
            if (gNormTransHiddenStore.Set(k, !curVis)) anyChanged = true;
        } else if (propId == kPropColorMixDefocus) {
            if (gDefocusHiddenStore.Set(k, !curVis)) anyChanged = true;
        } else {
            if (gDefocusMatHiddenStore.Set(k, !curVis)) anyChanged = true;
        }
    }
    ReleaseSRWLockExclusive(&gStoreLock);
    if (anyChanged) {
        if (propId == kPropColorMixNormTrans) SaveNormTransHiddenToIni();
        else if (propId == kPropColorMixDefocus) SaveDefocusHiddenToIni();
        else SaveDefocusMatHiddenToIni();
    }
    // Caller immediately invokes NotifyToolPropLayoutChanged after CopyVisibility returns!
    // Never call gOrigCopyVisibility for synthetic propIds (zero .sut mutation!).
}

void HookCopyValue(int32_t cmdAtom, int32_t propId) {
    if (!gOrigCopyValue) return;
    const bool isSynth =
        !gShuttingDown.load(std::memory_order_acquire) &&
        gEnabled.load(std::memory_order_acquire) &&
        (propId == kPropColorMixNormTrans || propId == kPropColorMixDefocus || propId == kPropColorMixDefocusMaterial);
    if (!isSynth) {
        gOrigCopyValue(cmdAtom, propId);
        return;
    }
    gUiThreadId.store(GetCurrentThreadId(), std::memory_order_release);
    ActiveSubToolInfo info{};
    QueryActiveSubToolOnUiThread(info, true);
    const int levelsUp = ResolveCopyScopeLevels(cmdAtom, gAtomCopyValGroupDesc, gAtomCopyValAllDesc);

    std::vector<std::wstring> keys;
    CollectSubToolKeysForCopyScopeOnUiThread(levelsUp, keys);
    if (!info.key.empty() && std::find(keys.begin(), keys.end(), info.key) == keys.end()) {
        keys.push_back(info.key);
    }

    const bool curNormTrans = LookupStoredNormTrans(info.key);
    const DefocusConfig curDef = LookupStoredDefocus(info.key);

    bool anyChanged = false;
    AcquireSRWLockExclusive(&gStoreLock);
    if (keys.size() <= 1u) {
        for (const auto& kv : gStore.entries) keys.push_back(kv.first);
        for (const auto& kv : gNormTransStore.entries) keys.push_back(kv.first);
        for (const auto& kv : gDefocusStore.entries) keys.push_back(kv.first);
        std::sort(keys.begin(), keys.end());
        keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
    }
    for (const auto& k : keys) {
        if (k.empty()) continue;
        if (propId == kPropColorMixNormTrans) {
            if (gNormTransStore.Set(k, curNormTrans)) anyChanged = true;
        } else {
            DefocusConfig dst = gDefocusStore.Get(k);
            if (propId == kPropColorMixDefocusMaterial) {
                dst.applyToMaterial = curDef.applyToMaterial;
            } else {
                dst.enabled       = curDef.enabled;
                dst.defocusPct    = curDef.defocusPct;
                dst.indicatorMode = curDef.indicatorMode;
                for (int si = 0; si < 5; ++si) dst.stops[si] = curDef.stops[si];
            }
            dst.ClampValid();
            if (gDefocusStore.Set(k, dst)) anyChanged = true;
        }
    }
    gNormTransNonEmpty.store(!gNormTransStore.Empty(), std::memory_order_release);
    gDefocusNonEmpty.store(!gDefocusStore.Empty(), std::memory_order_release);
    ReleaseSRWLockExclusive(&gStoreLock);

    if (anyChanged) {
        gStrokeResetEpoch.fetch_add(1u, std::memory_order_acq_rel);
        if (propId == kPropColorMixNormTrans) SaveNormTransToIni();
        else SaveDefocusToIni();
    }
    if (propId == kPropColorMixNormTrans) {
        SyncAllTrackedNormTransCheckboxesOnUiThread(nullptr);
    } else {
        SyncAllTrackedDefocusRowsOnUiThread(nullptr);
    }
    // Never call gOrigCopyValue for synthetic propIds (zero .sut mutation!).
}

NativeShared* HookFindEyeCopyEntry(
    NativeShared* outEntrySp, NativeShared* panelSp, NativeShared* widgetSp, int32_t isEye)
{
    if (!gOrigFindEyeCopyEntry) return outEntrySp;
    NativeShared panelSnap = (!gShuttingDown.load(std::memory_order_acquire) && panelSp && panelSp->object)
        ? RetainNative(*panelSp) : NativeShared{};
    NativeShared* res = gOrigFindEyeCopyEntry(outEntrySp, panelSp, widgetSp, isEye);
    const int32_t synthId = (!gInEyeCopyHook && !gShuttingDown.load(std::memory_order_acquire) &&
                             isEye != 0 && outEntrySp && outEntrySp->object)
        ? EntryFindSynthPropId(outEntrySp->object) : 0;
    if (synthId != 0) {
        // Intercept ONLY Eye clicks (isEye != 0) so CSP never mutates native .sut visibility.
        // Right-side menu button clicks (isEye == 0) pass straight through so CSP opens its
        // exact native dark popup menu (same menu as right-clicking the row!), with Copy /
        // Indicator actions safely handled by HookCopyVisibility, HookCopyValue & HookOnSliderRowContextMenu!
        ReleaseNative(*outEntrySp);
        gInEyeCopyHook = true;
        gUiThreadId.store(GetCurrentThreadId(), std::memory_order_release);
        ActiveSubToolInfo info{};
        QueryActiveSubToolOnUiThread(info, true);
        bool newVis = true;
        if (synthId == kPropColorMixNormTrans) {
            newVis = !LookupStoredNormTransVisible(info.key);
            if (!info.key.empty()) UpdateStoredNormTransVisible(info.key, newVis);
        } else if (synthId == kPropColorMixDefocus) {
            newVis = !LookupStoredDefocusVisible(info.key);
            if (!info.key.empty()) UpdateStoredDefocusVisible(info.key, newVis);
        } else if (synthId == kPropColorMixDefocusMaterial) {
            newVis = !LookupStoredDefocusMatVisible(info.key);
            if (!info.key.empty()) UpdateStoredDefocusMatVisible(info.key, newVis);
        }
        SafeCallUpdateEyeButtonForProp(panelSnap, synthId, newVis);
        CallNotifyToolPropLayoutChanged();
        gInEyeCopyHook = false;
    }
    ReleaseNative(panelSnap);
    return res;
}

// ============================================================================
// Universal Native CheckBox Hooks (GetOrderedPropList / GetPropDescMap / CheckBoxOnChanged)
// ============================================================================
bool SafeCopyPropListEntries(
    const void* vecObj,
    NativePropListEntry32* dstBuf,
    size_t maxCount,
    size_t& outCount) noexcept
{
    outCount = 0;
    if (!vecObj || !dstBuf || maxCount == 0) return false;
    __try {
        NativePropListVector vec{};
        if (!SafeCopyBytes(&vec, vecObj, sizeof(vec)) || !vec.begin || !vec.end || vec.end <= vec.begin) {
            return false;
        }
        const ptrdiff_t count = vec.end - vec.begin;
        if (count <= 0 || size_t(count) > maxCount) return false;
        if (!NativeReadable(vec.begin, size_t(count) * sizeof(NativePropListEntry32))) return false;
        std::memcpy(dstBuf, vec.begin, size_t(count) * sizeof(NativePropListEntry32));
        outCount = size_t(count);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        outCount = 0;
        return false;
    }
}

struct PropMapKv {
    int32_t      key = 0;
    NativeShared val{};
};

bool SafeCollectPropMapEntries(
    const void* mapObj,
    PropMapKv* dstBuf,
    size_t maxCount,
    size_t& outCount) noexcept
{
    outCount = 0;
    if (!mapObj || !dstBuf || maxCount == 0) return false;
    __try {
        NativePropMapHeader hdr{};
        if (!SafeCopyBytes(&hdr, mapObj, sizeof(hdr)) ||
            !hdr.head || hdr.size == 0 || hdr.size > maxCount ||
            !NativeReadable(hdr.head, sizeof(NativePropMapNode))) {
            return false;
        }
        const NativePropMapNode* cur = hdr.head->left;
        size_t visited = 0;
        while (cur && cur != hdr.head && visited < hdr.size) {
            if (!NativeReadable(cur, sizeof(NativePropMapNode)) || cur->isnil) return false;
            dstBuf[visited].key = cur->key;
            dstBuf[visited].val = cur->val;
            ++visited;
            if (cur->right && NativeReadable(cur->right, sizeof(NativePropMapNode)) && !cur->right->isnil) {
                cur = cur->right;
                for (int d = 0; d < 64 && cur->left && NativeReadable(cur->left, sizeof(NativePropMapNode)) && !cur->left->isnil; ++d) {
                    cur = cur->left;
                }
            } else {
                const NativePropMapNode* p = cur->parent;
                for (int d = 0; d < 64 && p && NativeReadable(p, sizeof(NativePropMapNode)) && !p->isnil && cur == p->right; ++d) {
                    cur = p;
                    p = p->parent;
                }
                cur = p;
            }
        }
        if (visited == 0) return false;
        outCount = visited;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        outCount = 0;
        return false;
    }
}

bool IsMutatingOrderedPropListCaller(uintptr_t retAddr) noexcept {
    if (!retAddr) return false;
    // Fast 4-entry thread-local cache (there are only 3 static callers in CSP/UDM).
    struct RetCacheEntry { uintptr_t addr; int8_t mutating; };
    static thread_local RetCacheEntry sCache[4] = {};
    for (const auto& e : sCache) {
        if (e.addr == retAddr) return e.mutating > 0;
    }

    // Detect RebuildOrderedPropList's std::vector::clear() writeback (`mov rax, [reg]; mov [reg+8], rax`)
    // within [retAddr .. retAddr + 0x180]. Verified 1-of-3 exact match on both CSP 5.2.1 (+0x10d) and UDM 4.0.5 (+0xfb).
    uint8_t code[0x180]{};
    bool isMutating = false;
    if (SafeCopyBytes(code, reinterpret_cast<const void*>(retAddr), sizeof(code))) {
        for (size_t i = 0; i + 7u <= sizeof(code); ++i) {
            if (code[i] == 0x48 && code[i + 1] == 0x8B &&
                code[i + 3] == 0x48 && code[i + 4] == 0x89 && code[i + 6] == 0x08) {
                const uint8_t r1 = code[i + 2];
                const uint8_t r2 = code[i + 5];
                if ((r1 == 0x00 || r1 == 0x01 || r1 == 0x02 || r1 == 0x03 || r1 == 0x06 || r1 == 0x07) &&
                    r2 == static_cast<uint8_t>(0x40u | r1)) {
                    isMutating = true;
                    break;
                }
            }
        }
    }
    for (auto& e : sCache) {
        if (e.addr == 0u) {
            e.addr = retAddr;
            e.mutating = isMutating ? 1 : -1;
            break;
        }
    }
    return isMutating;
}

NativeShared* HookGetOrderedPropList(NativeShared* outVecSp, NativeShared* panelSp) {
    if (!gOrigGetOrderedPropList) return outVecSp;
    void* panelObj = (panelSp && panelSp->object) ? panelSp->object : nullptr;
    NativeShared* res = gOrigGetOrderedPropList(outVecSp, panelSp);

    // CRITICAL: Never substitute a cloned vector for CSP's mutating RebuildOrderedPropList caller!
    // When switching from a Brush (whose old list still has propId==0x1e) to Lasso/Eyedropper/etc.,
    // CSP clears & repopulates the returned vector; returning a throwaway clone discards the new
    // tool's properties and blanks out its Tool Property panel.
    const uintptr_t retAddr = reinterpret_cast<uintptr_t>(_ReturnAddress());
    if (IsMutatingOrderedPropListCaller(retAddr) || gInGetOrderedPropList ||
        gShuttingDown.load(std::memory_order_acquire) ||
        !gEnabled.load(std::memory_order_acquire) || !outVecSp || !outVecSp->object) {
        return res;
    }
    gInGetOrderedPropList = true;
    try {
        std::vector<NativePropListEntry32> copy(1024);
        size_t count = 0;
        if (SafeCopyPropListEntries(outVecSp->object, copy.data(), copy.size(), count) && count > 0) {
            ptrdiff_t blendIdx = -1;
            ptrdiff_t hardIdx  = -1;
            ptrdiff_t patIdx   = -1;
            bool alreadyHasNormTrans  = false;
            bool alreadyHasDefocus    = false;
            bool alreadyHasDefocusMat = false;
            for (size_t i = 0; i < count; ++i) {
                const auto& e = copy[i];
                if ((e.flags & 1u) != 0u) {
                    if (e.propId == kPropBrushCompositeMode && blendIdx < 0) blendIdx = static_cast<ptrdiff_t>(i);
                    if (e.propId == kPropBrushHardness && hardIdx < 0)       hardIdx  = static_cast<ptrdiff_t>(i);
                    if (e.propId == kPropBrushUsePatternImage && patIdx < 0) patIdx   = static_cast<ptrdiff_t>(i);
                    if (e.propId == kPropColorMixNormTrans)       alreadyHasNormTrans  = true;
                    if (e.propId == kPropColorMixDefocus)         alreadyHasDefocus    = true;
                    if (e.propId == kPropColorMixDefocusMaterial) alreadyHasDefocusMat = true;
                }
            }
            const ptrdiff_t defAnchorIdx = (hardIdx >= 0) ? hardIdx : patIdx;
            if (blendIdx >= 0 || (gDefocusUiReady && defAnchorIdx >= 0)) {
                gUiThreadId.store(GetCurrentThreadId(), std::memory_order_release);
                const ULONGLONG now = GetTickCount64();
                if (gCachedSubToolKey.empty() || now - gLastUiRefreshTick >= 16ull) {
                    ActiveSubToolInfo info{};
                    QueryActiveSubToolOnUiThread(info, false);
                }
                // Sub Tool Detail ALWAYS shows synthetic properties (with native Eye + Copy buttons);
                // Tool Property shows each synthetic property ONLY when its Eye visibility is ON!
                bool isDetailPanel = true;
                if (gCurRebuildDetailMode >= 0) {
                    isDetailPanel = (gCurRebuildDetailMode != 0);
                } else if (panelObj) {
                    auto it = gPanelIsSubToolDetail.find(panelObj);
                    if (it != gPanelIsSubToolDetail.end()) isDetailPanel = it->second;
                }
                const bool injectNormTrans =
                    (blendIdx >= 0 && !alreadyHasNormTrans &&
                     (isDetailPanel || LookupStoredNormTransVisible(gCachedSubToolKey)));
                const bool injectDefocus =
                    (gDefocusUiReady && defAnchorIdx >= 0 && !alreadyHasDefocus &&
                     (isDetailPanel || LookupStoredDefocusVisible(gCachedSubToolKey)));
                const bool injectDefocusMat =
                    (gDefocusUiReady && defAnchorIdx >= 0 && !alreadyHasDefocusMat &&
                     (isDetailPanel || LookupStoredDefocusMatVisible(gCachedSubToolKey)));
                if (injectNormTrans || injectDefocus || injectDefocusMat) {
                    auto* blk = new (std::nothrow) CustomEntryVecBlock{};
                    if (blk) {
                        blk->vtable = kCustomEntryVecVtable;
                        blk->uses   = 1;
                        blk->weaks  = 1;
                        blk->entries.reserve(count + 3u);
                        for (size_t i = 0; i < count; ++i) {
                            blk->entries.push_back(copy[i]);
                            if (injectNormTrans && static_cast<ptrdiff_t>(i) == blendIdx) {
                                NativePropListEntry32 synth{};
                                synth.flags  = copy[i].flags;
                                synth.propId = kPropColorMixNormTrans;
                                blk->entries.push_back(synth);
                            }
                            if (static_cast<ptrdiff_t>(i) == defAnchorIdx) {
                                if (injectDefocus) {
                                    NativePropListEntry32 synthDef{};
                                    synthDef.flags  = copy[i].flags;
                                    synthDef.propId = kPropColorMixDefocus;
                                    blk->entries.push_back(synthDef);
                                }
                                if (injectDefocusMat) {
                                    NativePropListEntry32 synthMat{};
                                    synthMat.flags  = copy[i].flags;
                                    synthMat.propId = kPropColorMixDefocusMaterial;
                                    blk->entries.push_back(synthMat);
                                }
                            }
                        }
                        blk->vecHeader.begin = blk->entries.data();
                        blk->vecHeader.end   = blk->entries.data() + blk->entries.size();
                        blk->vecHeader.cap   = blk->vecHeader.end;
                        blk->origVecSp       = *outVecSp;
                        outVecSp->object     = &blk->vecHeader;
                        outVecSp->control    = blk;
                    }
                }
                gNormTransRowsDirty = true;
            }
        }
    } catch (...) {}
    gInGetOrderedPropList = false;
    return res;
}

bool SafeCallGetPanelModel(const NativeShared& viewSp, NativeShared& outModelSp) noexcept {
    outModelSp = {};
    if (!viewSp.object || !gGetPanelModelFn) return false;
    NativeShared viewArg = RetainNative(viewSp);
    __try {
        gGetPanelModelFn(&outModelSp, &viewArg);
        return outModelSp.object != nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ReleaseNative(viewArg);
        ReleaseNative(outModelSp);
        return false;
    }
}

bool SafeCallOrigGetOrderedPropList(const NativeShared& modelSp, NativeShared& outVecSp) noexcept {
    outVecSp = {};
    if (!modelSp.object || !gOrigGetOrderedPropList) return false;
    NativeShared modelArg = RetainNative(modelSp);
    __try {
        gOrigGetOrderedPropList(&outVecSp, &modelArg);
        return outVecSp.object != nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ReleaseNative(modelArg);
        ReleaseNative(outVecSp);
        return false;
    }
}

void HookSetCategorySliceRange(NativeShared* panelSp, uint64_t packedRange) {
    if (!gOrigSetCategorySliceRange) return;
    // When HookComputeCategoryPageSlices is active, CSP has already measured our synthetic rows' exact
    // heights and paginated outPageCounts natively — pass packedRange straight through without double-counting!
    if (!gComputePageSlicesHookReady &&
        !gShuttingDown.load(std::memory_order_acquire) &&
        gEnabled.load(std::memory_order_acquire) &&
        panelSp && panelSp->object && gGetPanelModelFn && gOrigGetOrderedPropList && !gInGetOrderedPropList) {
        const CategorySliceRange orig = UnpackCategorySliceRange(packedRange);
        if (orig.start >= 0 && orig.count > 0) {
            NativeShared modelSp{};
            if (SafeCallGetPanelModel(*panelSp, modelSp)) {
                gInGetOrderedPropList = true;
                NativeShared vecSp{};
                const bool gotList = SafeCallOrigGetOrderedPropList(modelSp, vecSp);
                gInGetOrderedPropList = false;
                if (gotList && vecSp.object) {
                    std::vector<NativePropListEntry32> copy(1024);
                    size_t count = 0;
                    if (SafeCopyPropListEntries(vecSp.object, copy.data(), copy.size(), count) && count > 0) {
                        ptrdiff_t blendIdx = -1;
                        ptrdiff_t hardIdx  = -1;
                        ptrdiff_t patIdx   = -1;
                        bool alreadyHasNormTrans  = false;
                        bool alreadyHasDefocus    = false;
                        bool alreadyHasDefocusMat = false;
                        for (size_t i = 0; i < count; ++i) {
                            const auto& e = copy[i];
                            if ((e.flags & 1u) != 0u) {
                                if (e.propId == kPropBrushCompositeMode && blendIdx < 0) blendIdx = static_cast<ptrdiff_t>(i);
                                if (e.propId == kPropBrushHardness && hardIdx < 0)       hardIdx  = static_cast<ptrdiff_t>(i);
                                if (e.propId == kPropBrushUsePatternImage && patIdx < 0) patIdx   = static_cast<ptrdiff_t>(i);
                                if (e.propId == kPropColorMixNormTrans)       alreadyHasNormTrans  = true;
                                if (e.propId == kPropColorMixDefocus)         alreadyHasDefocus    = true;
                                if (e.propId == kPropColorMixDefocusMaterial) alreadyHasDefocusMat = true;
                            }
                        }
                        const ptrdiff_t effBlendIdx  = alreadyHasNormTrans ? -1 : blendIdx;
                        const ptrdiff_t defAnchorIdx = (hardIdx >= 0) ? hardIdx : patIdx;
                        int32_t defAdd = 0;
                        if (gDefocusUiReady && defAnchorIdx >= 0) {
                            if (!alreadyHasDefocus)    ++defAdd;
                            if (!alreadyHasDefocusMat) ++defAdd;
                        }
                        const CategorySliceRange remapped = RemapCategorySliceRange(
                            orig.start, orig.count, effBlendIdx, defAnchorIdx, defAdd);
                        packedRange = PackCategorySliceRange(remapped.start, remapped.count);
                    }
                }
                ReleaseNative(vecSp);
            }
            ReleaseNative(modelSp);
        }
    }
    gOrigSetCategorySliceRange(panelSp, packedRange);
}

// Native Sub Tool Detail category pagination hook (ComputeCategoryPageSlices):
// Injects our synthetic rows into the per-category temporary propVec & propMap BEFORE CSP measures
// each row's pixel height and splits pages. Prevents tail items (e.g. 笔刷浓度 0x0424 & 根据间距调整笔刷浓度
// 0x0425 in 笔刷笔尖) from being pushed past the fixed-height viewport clip boundary without Page 2!
void HookComputeCategoryPageSlices(
    NativeShared* panelViewSp,
    NativeShared* propVecSp,
    NativeShared* propMapSp,
    int32_t availHeight,
    void* outPageCounts)
{
    if (!gOrigComputeCategoryPageSlices) return;
    bool didInject = false;
    size_t origCount = 0;
    size_t injCount  = 0;
    if (!gInComputePageSlices &&
        !gShuttingDown.load(std::memory_order_acquire) &&
        gEnabled.load(std::memory_order_acquire) &&
        propVecSp && propVecSp->object && propMapSp && propMapSp->object) {
        gInComputePageSlices = true;
        try {
            std::vector<NativePropListEntry32> copy(1024);
            size_t count = 0;
            if (SafeCopyPropListEntries(propVecSp->object, copy.data(), copy.size(), count) && count > 0) {
                origCount = count;
                ptrdiff_t blendIdx = -1;
                ptrdiff_t hardIdx  = -1;
                ptrdiff_t patIdx   = -1;
                bool alreadyHasNormTrans  = false;
                bool alreadyHasDefocus    = false;
                bool alreadyHasDefocusMat = false;
                for (size_t i = 0; i < count; ++i) {
                    const auto& e = copy[i];
                    if ((e.flags & 1u) != 0u) {
                        if (e.propId == kPropBrushCompositeMode && blendIdx < 0) blendIdx = static_cast<ptrdiff_t>(i);
                        if (e.propId == kPropBrushHardness && hardIdx < 0)       hardIdx  = static_cast<ptrdiff_t>(i);
                        if (e.propId == kPropBrushUsePatternImage && patIdx < 0) patIdx   = static_cast<ptrdiff_t>(i);
                        if (e.propId == kPropColorMixNormTrans)       alreadyHasNormTrans  = true;
                        if (e.propId == kPropColorMixDefocus)         alreadyHasDefocus    = true;
                        if (e.propId == kPropColorMixDefocusMaterial) alreadyHasDefocusMat = true;
                    }
                }
                const ptrdiff_t defAnchorIdx = (hardIdx >= 0) ? hardIdx : patIdx;
                const bool wantNormTrans  = (blendIdx >= 0 && !alreadyHasNormTrans);
                const bool wantDefocus    = (gDefocusUiReady && defAnchorIdx >= 0 && !alreadyHasDefocus);
                const bool wantDefocusMat = (gDefocusUiReady && defAnchorIdx >= 0 && !alreadyHasDefocusMat);
                if (wantNormTrans || wantDefocus || wantDefocusMat) {
                    NativeShared blendDesc{};
                    NativeShared defTplDesc{};
                    const bool hasBlend = wantNormTrans &&
                        LookupNativePropMap(propMapSp->object, kPropBrushCompositeMode, blendDesc, true);
                    bool hasDefTpl = false;
                    if (wantDefocus || wantDefocusMat) {
                        if (hardIdx >= 0) {
                            hasDefTpl = LookupNativePropMap(propMapSp->object, kPropBrushHardness, defTplDesc, true);
                        }
                        if (!hasDefTpl && patIdx >= 0) {
                            hasDefTpl = LookupNativePropMap(propMapSp->object, kPropBrushUsePatternImage, defTplDesc, true);
                        }
                    }

                    std::vector<std::pair<int32_t, NativeShared>> synthToInsert;
                    synthToInsert.reserve(3u);
                    bool mapHasNormTrans  = alreadyHasNormTrans;
                    bool mapHasDefocus    = alreadyHasDefocus;
                    bool mapHasDefocusMat = alreadyHasDefocusMat;

                    if (hasBlend) {
                        int32_t grp = 0;
                        SafeRead(blendDesc.object, 0xe0u, grp);
                        if (grp == 0) grp = kColorMixNormTransGroupId;
                        NativeShared ex{};
                        if (LookupNativePropMap(propMapSp->object, kPropColorMixNormTrans, ex, false)) {
                            mapHasNormTrans = true;
                        } else {
                            NativeShared sp = MakeSynthNormTransPropDesc(blendDesc.object, grp);
                            if (sp.object) {
                                synthToInsert.emplace_back(kPropColorMixNormTrans, sp);
                                mapHasNormTrans = true;
                            }
                        }
                    }
                    if (hasDefTpl) {
                        int32_t grp = 0;
                        SafeRead(defTplDesc.object, 0xe0u, grp);
                        if (grp == 0) grp = kColorMixDefocusGroupId;
                        if (wantDefocus) {
                            NativeShared ex{};
                            if (LookupNativePropMap(propMapSp->object, kPropColorMixDefocus, ex, false)) {
                                mapHasDefocus = true;
                            } else {
                                NativeShared sp = MakeSynthDefocusPropDesc(defTplDesc.object, grp);
                                if (sp.object) {
                                    synthToInsert.emplace_back(kPropColorMixDefocus, sp);
                                    mapHasDefocus = true;
                                }
                            }
                        }
                        if (wantDefocusMat) {
                            NativeShared ex{};
                            if (LookupNativePropMap(propMapSp->object, kPropColorMixDefocusMaterial, ex, false)) {
                                mapHasDefocusMat = true;
                            } else {
                                NativeShared sp = MakeSynthDefocusMaterialPropDesc(defTplDesc.object, grp);
                                if (sp.object) {
                                    synthToInsert.emplace_back(kPropColorMixDefocusMaterial, sp);
                                    mapHasDefocusMat = true;
                                }
                            }
                        }
                    }

                    // Clone propMap first; only clone propVec if cloned map succeeded (guarantees zero null-deref!)
                    bool mapReady = synthToInsert.empty();
                    if (!synthToInsert.empty()) {
                        std::vector<PropMapKv> rawEntries(2048);
                        size_t mapCount = 0;
                        if (SafeCollectPropMapEntries(propMapSp->object, rawEntries.data(), rawEntries.size(), mapCount) &&
                            mapCount > 0) {
                            auto* mapBlk = new (std::nothrow) CustomPropMapBlock{};
                            if (mapBlk) {
                                mapBlk->vtable    = kCustomPropMapVtable;
                                mapBlk->uses      = 1;
                                mapBlk->weaks     = 1;
                                mapBlk->origMapSp = *propMapSp; // Transfer ownership; gOrig releases *propMapSp on exit
                                mapBlk->synthDescs.reserve(synthToInsert.size());

                                std::vector<std::pair<int32_t, NativeShared>> sorted;
                                sorted.reserve(mapCount + synthToInsert.size());
                                for (size_t i = 0; i < mapCount; ++i) {
                                    sorted.emplace_back(rawEntries[i].key, rawEntries[i].val);
                                }
                                for (auto& kv : synthToInsert) {
                                    mapBlk->synthDescs.push_back(kv.second);
                                    auto pos = std::lower_bound(
                                        sorted.begin(), sorted.end(), kv.first,
                                        [](const std::pair<int32_t, NativeShared>& entry, int32_t k) {
                                            return entry.first < k;
                                        });
                                    sorted.insert(pos, kv);
                                }
                                mapBlk->nodes.resize(sorted.size());
                                mapBlk->head.color  = 1;
                                mapBlk->head.isnil  = 1;
                                mapBlk->head.key    = 0;
                                mapBlk->head.val    = {};
                                NativePropMapNode* root = BuildBalancedPropMapRec(
                                    mapBlk->nodes, &mapBlk->head, sorted, 0, int(sorted.size()) - 1, &mapBlk->head);
                                mapBlk->head.parent    = root;
                                mapBlk->head.left      = &mapBlk->nodes.front();
                                mapBlk->head.right     = &mapBlk->nodes.back();
                                mapBlk->mapHeader.head = &mapBlk->head;
                                mapBlk->mapHeader.size = sorted.size();

                                propMapSp->object  = &mapBlk->mapHeader;
                                propMapSp->control = mapBlk;
                                mapReady = true;
                            }
                        }
                        if (!mapReady) {
                            for (auto& kv : synthToInsert) ReleaseNative(kv.second);
                        }
                    }

                    const bool doNormTrans  = mapReady && wantNormTrans && mapHasNormTrans;
                    const bool doDefocus    = mapReady && wantDefocus && mapHasDefocus;
                    const bool doDefocusMat = mapReady && wantDefocusMat && mapHasDefocusMat;
                    if (doNormTrans || doDefocus || doDefocusMat) {
                        auto* vecBlk = new (std::nothrow) CustomEntryVecBlock{};
                        if (vecBlk) {
                            vecBlk->vtable = kCustomEntryVecVtable;
                            vecBlk->uses   = 1;
                            vecBlk->weaks  = 1;
                            vecBlk->entries.reserve(count + 3u);
                            for (size_t i = 0; i < count; ++i) {
                                vecBlk->entries.push_back(copy[i]);
                                if (doNormTrans && static_cast<ptrdiff_t>(i) == blendIdx) {
                                    NativePropListEntry32 synth{};
                                    synth.flags  = copy[i].flags;
                                    synth.propId = kPropColorMixNormTrans;
                                    vecBlk->entries.push_back(synth);
                                }
                                if (static_cast<ptrdiff_t>(i) == defAnchorIdx) {
                                    if (doDefocus) {
                                        NativePropListEntry32 synthDef{};
                                        synthDef.flags  = copy[i].flags;
                                        synthDef.propId = kPropColorMixDefocus;
                                        vecBlk->entries.push_back(synthDef);
                                    }
                                    if (doDefocusMat) {
                                        NativePropListEntry32 synthMat{};
                                        synthMat.flags  = copy[i].flags;
                                        synthMat.propId = kPropColorMixDefocusMaterial;
                                        vecBlk->entries.push_back(synthMat);
                                    }
                                }
                            }
                            vecBlk->vecHeader.begin = vecBlk->entries.data();
                            vecBlk->vecHeader.end   = vecBlk->entries.data() + vecBlk->entries.size();
                            vecBlk->vecHeader.cap   = vecBlk->vecHeader.end;
                            vecBlk->origVecSp       = *propVecSp; // Transfer ownership; gOrig releases *propVecSp on exit
                            propVecSp->object       = &vecBlk->vecHeader;
                            propVecSp->control      = vecBlk;
                            didInject = true;
                            injCount  = vecBlk->entries.size();
                        }
                    }
                    ReleaseNative(blendDesc);
                    ReleaseNative(defTplDesc);
                }
            }
        } catch (...) {}
        gInComputePageSlices = false;
    }

    gOrigComputeCategoryPageSlices(panelViewSp, propVecSp, propMapSp, availHeight, outPageCounts);

    if (didInject && outPageCounts && NativeReadable(outPageCounts, sizeof(void*) * 2u)) {
        const int32_t* pBeg = nullptr;
        const int32_t* pEnd = nullptr;
        const bool ptrValid = SafeRead(outPageCounts, 0u, pBeg) &&
                              SafeRead(outPageCounts, sizeof(void*), pEnd) &&
                              pBeg && pEnd >= pBeg && size_t(pEnd - pBeg) <= 32u;
        const size_t nPages = ptrValid ? size_t(pEnd - pBeg) : 0u;
        const bool isAnomaly = (!ptrValid || nPages == 0u);
        static std::atomic<bool> sLoggedFirstPageSlices{false};
        static std::atomic<uint32_t> sAnomalyLogCount{0u};
        const bool shouldLog =
            (!isAnomaly && !sLoggedFirstPageSlices.exchange(true, std::memory_order_relaxed)) ||
            (isAnomaly && sAnomalyLogCount.fetch_add(1u, std::memory_order_relaxed) < 4u);
        if (shouldLog) {
            int32_t p0 = 0, p1 = 0;
            if (ptrValid && nPages >= 1u && NativeReadable(pBeg, sizeof(int32_t))) p0 = pBeg[0];
            if (ptrValid && nPages >= 2u && NativeReadable(pBeg + 1, sizeof(int32_t))) p1 = pBeg[1];
            char msg[200]{};
            sprintf_s(msg, "ColorMix v2: pageSlices injected%s (%zu->%zu, availH=%d, pages=%zu [%d,%d]).",
                      isAnomaly ? " [ANOMALY]" : "", origCount, injCount, availHeight, nPages, p0, p1);
            CspIdleLog(msg);
        }
    }
}

bool SafeCallSetLabelText(const NativeShared& labelSp, const void* pwStrObj) noexcept {
    if (!labelSp.object || !pwStrObj || !gSetLabelTextFn) return false;
    NativeShared lblArg = RetainNative(labelSp);
    __try {
        gSetLabelTextFn(&lblArg, pwStrObj);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ReleaseNative(lblArg);
        return false;
    }
}

// Sub Tool Detail bottom HelpBox hook (HelpBox::BuildPropHelpWidgets):
// Supplies localized bottom-bar hover title & body descriptions for 通常化透明像素, 轮廓散焦,
// 应用到素材笔尖, and newline-separated mode descriptions for 基色混合 (0x0438).
void HookBuildPropHelpWidgets(void* helpBoxSelf, int32_t propId) {
    if (!gOrigBuildPropHelpWidgets) return;
    gOrigBuildPropHelpWidgets(helpBoxSelf, propId);

    if (gShuttingDown.load(std::memory_order_acquire) ||
        !gEnabled.load(std::memory_order_acquire) ||
        !gSetLabelTextFn || !helpBoxSelf || !NativeReadable(helpBoxSelf, 0x270u)) {
        return;
    }

    const wchar_t* customTitle = nullptr;
    const wchar_t* customBody  = nullptr;
    if (!LookupColorMixPropHelpText(propId, customTitle, customBody)) {
        return;
    }

    if (customTitle) {
        NativeShared titleSp{};
        if (SafeRead(helpBoxSelf, 0x250u, titleSp) && titleSp.object) {
            NativeShared pwTitle = MakeNativePwStringShared(customTitle);
            if (pwTitle.object) {
                SafeCallSetLabelText(titleSp, pwTitle.object);
                ReleaseNative(pwTitle);
            }
        }
    }
    if (customBody) {
        NativeShared bodySp{};
        if (SafeRead(helpBoxSelf, 0x260u, bodySp) && bodySp.object) {
            NativeShared pwBody = MakeNativePwStringShared(customBody);
            if (pwBody.object) {
                SafeCallSetLabelText(bodySp, pwBody.object);
                ReleaseNative(pwBody);
            }
        }
    }
}

NativeShared* HookGetPropDescMap(NativeShared* outMapSp, NativeShared* panelSp) {
    if (!gOrigGetPropDescMap) return outMapSp;
    NativeShared panelSnap = (!gShuttingDown.load(std::memory_order_acquire) && panelSp && panelSp->object)
        ? RetainNative(*panelSp) : NativeShared{};
    NativeShared* res = gOrigGetPropDescMap(outMapSp, panelSp);

    // Bypass mutating getPropDescMapWrap callers (RebuildPropDescMap -> std::map::clear()) so native
    // std::map rebuilds never touch our cloned map, while allowing explicitly whitelisted read-only
    // right-click slider menu callers (Tool Property & Sub Tool Detail menu selector + OnSliderRowContextMenu)!
    const uintptr_t retAddr  = reinterpret_cast<uintptr_t>(_ReturnAddress());
    const uintptr_t gpdmAddr = reinterpret_cast<uintptr_t>(gHost) + gBinding.rvaGetPropDescMap;
    const bool isMutatingWrap = !gAllowPropDescWrapInject && (retAddr < gpdmAddr && (gpdmAddr - retAddr) < 0x100u);

    if (isMutatingWrap || gInGetPropDescMap || gShuttingDown.load(std::memory_order_acquire) ||
        !outMapSp || !outMapSp->object) {
        ReleaseNative(panelSnap);
        return res;
    }

    // Track Tool Property / Sub Tool Detail panels even when currently disabled so
    // hot-enabling "混合模式" in Settings immediately unlocks 颜料浓度 (0x043b/0x043c) & 轮廓散焦 on open panels!
    const bool enabled = gEnabled.load(std::memory_order_acquire);
    if (!enabled) {
        gInGetPropDescMap = true;
        try {
            NativeShared probeDesc{};
            const bool shouldTrack = panelSnap.object && ShouldTrackToolPropPanelForPropDescMap(
                LookupNativePropMap(outMapSp->object, kPropBrushCompositeMode, probeDesc, false),
                LookupNativePropMap(outMapSp->object, kPropBrushHardness, probeDesc, false),
                LookupNativePropMap(outMapSp->object, kPropBrushUsePatternImage, probeDesc, false),
                LookupNativePropMap(outMapSp->object, kPropBrushMixAlpha, probeDesc, false),
                LookupNativePropMap(outMapSp->object, kPropBrushWaterColorType, probeDesc, false),
                LookupNativePropMap(outMapSp->object, kPropBrushUseWaterColor, probeDesc, false));
            if (shouldTrack) {
                TrackToolPropPanel(panelSnap);
                gNormTransRowsDirty = true;
            }
        } catch (...) {}
        gInGetPropDescMap = false;
        ReleaseNative(panelSnap);
        return res;
    }

    gInGetPropDescMap = true;
    try {
        NativeShared blendDesc{};
        NativeShared hardnessDesc{};
        NativeShared patDesc{};
        NativeShared waterColorDesc{};
        NativeShared probeDesc{};
        const bool hasBlend         = LookupNativePropMap(outMapSp->object, kPropBrushCompositeMode, blendDesc, true);
        const bool hasHard          = gDefocusUiReady && LookupNativePropMap(outMapSp->object, kPropBrushHardness, hardnessDesc, true);
        const bool hasPat           = gDefocusUiReady && !hasHard && LookupNativePropMap(outMapSp->object, kPropBrushUsePatternImage, patDesc, true);
        const bool hasWaterColor    = LookupNativePropMap(outMapSp->object, kPropBrushWaterColorType, waterColorDesc, true);
        const bool hasMixAlpha      = LookupNativePropMap(outMapSp->object, kPropBrushMixAlpha, probeDesc, false);
        const bool hasUseWaterColor = LookupNativePropMap(outMapSp->object, kPropBrushUseWaterColor, probeDesc, false);

        if (hasWaterColor && waterColorDesc.object && NativeReadable(waterColorDesc.object, 0x38u)) {
            NativeShared origTip{};
            if (SafeRead(waterColorDesc.object, 0x28u, origTip) && origTip.object) {
                const std::wstring curStr = ReadNativePwString(origTip.object);
                if (!curStr.empty() && curStr.find(kLabelVivid) == std::wstring::npos) {
                    const std::wstring patched = curStr + kTipWaterColorExtra;
                    NativeShared newTip = MakeNativePwStringShared(patched.c_str());
                    if (newTip.object) {
                        if (SafeWrite(waterColorDesc.object, 0x28u, newTip)) {
                            TrackPatchedWaterColorTipOnUiThread(waterColorDesc, origTip, newTip.object);
                        } else {
                            ReleaseNative(newTip);
                        }
                    }
                }
            }
        }
        ReleaseNative(waterColorDesc);

        if (panelSnap.object && ShouldTrackToolPropPanelForPropDescMap(
                hasBlend, hasHard, hasPat, hasMixAlpha, hasWaterColor, hasUseWaterColor)) {
            TrackToolPropPanel(panelSnap);
            gNormTransRowsDirty = true;
        }

        if (hasBlend || hasHard || hasPat) {

            std::vector<std::pair<int32_t, NativeShared>> synthToInsert;
            synthToInsert.reserve(3u);

            if (hasBlend) {
                // Share a non-zero +0xe0 groupId between 混合模式 (0x1e) and 通常化透明像素 so CSP's
                // ComputeRowLayoutAndDivider places them directly in the SAME group with NO divider line above!
                int32_t blendGroupId = 0;
                SafeRead(blendDesc.object, 0xe0u, blendGroupId);
                int32_t sharedGroupId = blendGroupId;
                if (sharedGroupId == 0) {
                    if (SafeWrite<int32_t>(blendDesc.object, 0xe0u, kColorMixNormTransGroupId)) {
                        TrackPatchedBlendDescOnUiThread(blendDesc);
                        sharedGroupId = kColorMixNormTransGroupId;
                    }
                }
                NativeShared existingSynth{};
                if (!LookupNativePropMap(outMapSp->object, kPropColorMixNormTrans, existingSynth, false)) {
                    NativeShared sp = MakeSynthNormTransPropDesc(blendDesc.object, sharedGroupId);
                    if (sp.object) synthToInsert.emplace_back(kPropColorMixNormTrans, sp);
                }
            }

            if (hasHard || hasPat) {
                // Keep PropDescMap strictly in sync with HookGetOrderedPropList (which anchors on 0x0406 or
                // falls back to 0x0431) so RebuildPanelWidgets never dereferences a null PropDesc!
                const void* defTemplateObj = hasHard ? hardnessDesc.object : patDesc.object;
                int32_t origGroup = 0;
                SafeRead(defTemplateObj, 0xe0u, origGroup);
                int32_t sharedDefGroupId = (origGroup != 0) ? origGroup : kColorMixDefocusGroupId;
                if (hasHard) {
                    // Patch native 硬度 (0x0406) with a mutually-exclusive leading CheckBox (+0x10) and shared
                    // non-zero +0xe0 groupId so 硬度, 轮廓散焦, and 应用到素材笔尖 form ONE cohesive group!
                    int32_t origCheck = 0;
                    SafeRead(hardnessDesc.object, 0x10u, origCheck);
                    const bool needCheckPatch = (origCheck == 0);
                    const bool needGroupPatch = (origGroup == 0);
                    if (needCheckPatch || needGroupPatch) {
                        TrackPatchedHardnessDescOnUiThread(hardnessDesc, origCheck, origGroup);
                        if (needCheckPatch) {
                            SafeWrite<int32_t>(hardnessDesc.object, 0x10u, kPropColorMixHardnessEnable);
                        }
                        if (needGroupPatch) {
                            if (!SafeWrite<int32_t>(hardnessDesc.object, 0xe0u, kColorMixDefocusGroupId)) {
                                sharedDefGroupId = origGroup;
                            }
                        }
                    }
                }
                NativeShared existingDef{};
                if (!LookupNativePropMap(outMapSp->object, kPropColorMixDefocus, existingDef, false)) {
                    NativeShared sp = MakeSynthDefocusPropDesc(defTemplateObj, sharedDefGroupId);
                    if (sp.object) synthToInsert.emplace_back(kPropColorMixDefocus, sp);
                }
                NativeShared existingMat{};
                if (!LookupNativePropMap(outMapSp->object, kPropColorMixDefocusMaterial, existingMat, false)) {
                    NativeShared sp = MakeSynthDefocusMaterialPropDesc(defTemplateObj, sharedDefGroupId);
                    if (sp.object) synthToInsert.emplace_back(kPropColorMixDefocusMaterial, sp);
                }
            }

            if (!synthToInsert.empty()) {
                std::vector<PropMapKv> rawEntries(2048);
                size_t count = 0;
                bool inserted = false;
                if (SafeCollectPropMapEntries(outMapSp->object, rawEntries.data(), rawEntries.size(), count) && count > 0) {
                    auto* blk = new (std::nothrow) CustomPropMapBlock{};
                    if (blk) {
                        blk->vtable    = kCustomPropMapVtable;
                        blk->uses      = 1;
                        blk->weaks     = 1;
                        blk->origMapSp = *outMapSp;
                        blk->synthDescs.reserve(synthToInsert.size());

                        std::vector<std::pair<int32_t, NativeShared>> sorted;
                        sorted.reserve(count + synthToInsert.size());
                        for (size_t i = 0; i < count; ++i) {
                            sorted.emplace_back(rawEntries[i].key, rawEntries[i].val);
                        }
                        for (auto& kv : synthToInsert) {
                            blk->synthDescs.push_back(kv.second);
                            auto pos = std::lower_bound(
                                sorted.begin(), sorted.end(), kv.first,
                                [](const std::pair<int32_t, NativeShared>& entry, int32_t k) {
                                    return entry.first < k;
                                });
                            sorted.insert(pos, kv);
                        }

                        blk->nodes.resize(sorted.size());
                        blk->head.color  = 1;
                        blk->head.isnil  = 1;
                        blk->head.key    = 0;
                        blk->head.val    = {};
                        NativePropMapNode* root = BuildBalancedPropMapRec(
                            blk->nodes, &blk->head, sorted, 0, int(sorted.size()) - 1, &blk->head);
                        blk->head.parent    = root;
                        blk->head.left      = &blk->nodes.front();
                        blk->head.right     = &blk->nodes.back();
                        blk->mapHeader.head = &blk->head;
                        blk->mapHeader.size = sorted.size();

                        outMapSp->object    = &blk->mapHeader;
                        outMapSp->control   = blk;
                        inserted = true;
                    }
                }
                if (!inserted) {
                    for (auto& kv : synthToInsert) ReleaseNative(kv.second);
                }
            }
        }
        ReleaseNative(blendDesc);
        ReleaseNative(hardnessDesc);
        ReleaseNative(patDesc);
    } catch (...) {}
    gInGetPropDescMap = false;
    ReleaseNative(panelSnap);
    return res;
}

// ============================================================================
// ColorMix Contour Defocus Indicator Map, Right-Click Toggle & Slider Hooks
// ============================================================================
thread_local NativeIndicatorNode* gLiveContextMenuDefocusNode = nullptr;

// Strictly whitelist ONLY the 2 right-click row popup menu selectors (Tool Property & Sub Tool Detail)
// that call getPropDescMapWrap to check `propDesc->widgetType == 0` and choose the Slider popup menu
// (with "显示为滑块", "显示为指示器", "指示器设置...")!
// Verified exact 2-of-16 on CSP 5.2.1 and 2-of-14 on UDM 4.0.5 (never matches RebuildPropDescMap or .sut mutators).
bool IsRightClickSliderMenuSelectorCaller(uintptr_t retAddr) noexcept {
    if (!retAddr) return false;
    struct WrapRetCache { uintptr_t addr; int8_t match; };
    static thread_local WrapRetCache sCache[16] = {};
    for (const auto& e : sCache) {
        if (e.addr == retAddr) return e.match > 0;
    }
    uint8_t code[0x110]{};
    bool isMatch = false;
    if (SafeCopyBytes(code, reinterpret_cast<const void*>(retAddr), sizeof(code))) {
        bool hasCmp4Zero = false, has80 = false, has88 = false;
        for (size_t i = 0; i + 4u <= sizeof(code); ++i) {
            if (code[i] == 0x83u && (code[i + 1] & 0xf8u) == 0x78u &&
                code[i + 2] == 0x04u && code[i + 3] == 0x00u) {
                hasCmp4Zero = true;
            }
            if (code[i] == 0x80u && code[i + 1] == 0x00u && code[i + 2] == 0x00u && code[i + 3] == 0x00u) has80 = true;
            if (code[i] == 0x88u && code[i + 1] == 0x00u && code[i + 2] == 0x00u && code[i + 3] == 0x00u) has88 = true;
        }
        isMatch = hasCmp4Zero && has80 && has88;
    }
    for (auto& e : sCache) {
        if (e.addr == 0u) {
            e.addr = retAddr;
            e.match = isMatch ? 1 : -1;
            break;
        }
    }
    return isMatch;
}

bool IsSafeReadOnlyPropDescWrapCaller(uintptr_t wrapRet) noexcept {
    if (!wrapRet || !gHost) return false;
    const uintptr_t base = reinterpret_cast<uintptr_t>(gHost);
    if (gSliderCtxMenuRva != 0u &&
        wrapRet >= base + gSliderCtxMenuRva && wrapRet < base + gSliderCtxMenuRva + 0x200u) {
        return true;
    }
    if ((gWrapRetCopyVisRva != 0u && wrapRet == base + gWrapRetCopyVisRva) ||
        (gWrapRetCopyValDetRva != 0u && wrapRet == base + gWrapRetCopyValDetRva) ||
        (gWrapRetCopyValPropRva != 0u && wrapRet == base + gWrapRetCopyValPropRva)) {
        return true;
    }
    return IsRightClickSliderMenuSelectorCaller(wrapRet);
}

NativeShared* HookGetPropDescMapWrap(NativeShared* outMapSp, NativeShared* panelSp) {
    if (!gOrigGetPropDescMapWrap) return outMapSp;
    const uintptr_t wrapRet = reinterpret_cast<uintptr_t>(_ReturnAddress());
    const bool prevAllow = gAllowPropDescWrapInject;
    // CRITICAL: NEVER key on gInSliderContextMenu! Inside OnSliderRowContextMenu, CSP synchronously
    // invokes NotifyToolPropLayoutChanged -> RebuildPropDescMap -> getPropDescMapWrap -> std::map::clear(),
    // which frees map nodes via ucrtbase!free and causes 0xC0000374 if given a vector-backed clone!
    // Allowing ONLY the 6 verified read-only callers guarantees zero heap corruption on Slider<->Indicator toggle.
    gAllowPropDescWrapInject =
        (gDefocusUiReady || gBinding.hasNativeCheckBoxUi) &&
        !gShuttingDown.load(std::memory_order_acquire) &&
        gEnabled.load(std::memory_order_acquire) &&
        IsSafeReadOnlyPropDescWrapCaller(wrapRet);
    NativeShared* res = gOrigGetPropDescMapWrap(outMapSp, panelSp);
    gAllowPropDescWrapInject = prevAllow;
    return res;
}

// Strictly distinguish CSP's 3 read-only UI IndicatorMap callers (RowHeight / WidgetBuilder / ValueSync,
// ALL of which immediately execute `cmp reg, 0xc34f`) from the 2 .sut serializer/deserializer callers!
// Guarantees ZERO .sut / .clip pollution on both CSP 5.2.1 & UDM 4.0.5.
bool IsReadOnlyIndicatorMapCaller(uintptr_t retAddr) noexcept {
    if (!retAddr) return false;
    struct IndRetCache { uintptr_t addr; int8_t ro; };
    static thread_local IndRetCache sCache[8] = {};
    for (const auto& e : sCache) {
        if (e.addr == retAddr) return e.ro > 0;
    }
    uint8_t code[0x40]{};
    bool isRo = false;
    if (SafeCopyBytes(code, reinterpret_cast<const void*>(retAddr), sizeof(code))) {
        for (size_t i = 0; i + 4u <= sizeof(code); ++i) {
            if (code[i] == 0x4fu && code[i + 1] == 0xc3u && code[i + 2] == 0x00u && code[i + 3] == 0x00u) {
                isRo = true;
                break;
            }
        }
    }
    for (auto& e : sCache) {
        if (e.addr == 0u) {
            e.addr = retAddr;
            e.ro = isRo ? 1 : -1;
            break;
        }
    }
    return isRo;
}

NativeShared CloneIndicatorMapWithDefocus(
    const NativeShared& srcMapSp,
    const double (&stops)[5],
    bool indicatorMode,
    bool retainSrc,
    NativeIndicatorNode** outDefocusNode = nullptr) noexcept
{
    if (outDefocusNode) *outDefocusNode = nullptr;
    if (!srcMapSp.object) return {};
    std::vector<std::pair<int32_t, NativeIndicatorConfig48>> sorted;
    if (!SafeCollectIndicatorMapEntries(srcMapSp.object, sorted)) return {};

    NativeIndicatorConfig48 defCfg{};
    for (int i = 0; i < 5; ++i) defCfg.stops[i] = stops[i];
    defCfg.displayAsIndicator = indicatorMode ? 1 : 0;
    defCfg.padTail = 0;

    auto pos = std::lower_bound(
        sorted.begin(), sorted.end(), kPropColorMixDefocus,
        [](const std::pair<int32_t, NativeIndicatorConfig48>& kv, int32_t k) {
            return kv.first < k;
        });
    if (pos != sorted.end() && pos->first == kPropColorMixDefocus) {
        pos->second = defCfg;
    } else {
        sorted.insert(pos, std::make_pair(kPropColorMixDefocus, defCfg));
    }

    auto* blk = new (std::nothrow) CustomIndicatorMapBlock{};
    if (!blk) return {};
    blk->vtable    = kCustomIndicatorMapVtable;
    blk->uses      = 1;
    blk->weaks     = 1;
    blk->origMapSp = retainSrc ? RetainNative(srcMapSp) : srcMapSp;
    blk->nodes.resize(sorted.size());
    blk->head.color = 1;
    blk->head.isnil = 1;
    blk->head.key   = 0;
    NativeIndicatorNode* root = BuildBalancedIndicatorMapRec(
        blk->nodes, &blk->head, sorted, 0, int(sorted.size()) - 1, &blk->head);
    blk->head.parent    = root;
    blk->head.left      = &blk->nodes.front();
    blk->head.right     = &blk->nodes.back();
    blk->mapHeader.head = &blk->head;
    blk->mapHeader.size = sorted.size();

    if (outDefocusNode) {
        for (auto& node : blk->nodes) {
            if (node.key == kPropColorMixDefocus) {
                *outDefocusNode = &node;
                break;
            }
        }
    }
    NativeShared out{};
    out.object  = &blk->mapHeader;
    out.control = blk;
    return out;
}

NativeShared* HookGetIndicatorMap(NativeShared* outMapSp, NativeShared* panelSp) {
    if (!gOrigGetIndicatorMap) return outMapSp;
    NativeShared* res = gOrigGetIndicatorMap(outMapSp, panelSp);
    const uintptr_t retAddr = reinterpret_cast<uintptr_t>(_ReturnAddress());
    if (!gDefocusUiReady || gInGetIndicatorMap ||
        gShuttingDown.load(std::memory_order_acquire) ||
        !gEnabled.load(std::memory_order_acquire) ||
        !outMapSp || !outMapSp->object ||
        !IsReadOnlyIndicatorMapCaller(retAddr)) {
        return res;
    }
    gInGetIndicatorMap = true;
    try {
        gUiThreadId.store(GetCurrentThreadId(), std::memory_order_release);
        if (gCachedSubToolKey.empty()) {
            ActiveSubToolInfo info{};
            QueryActiveSubToolOnUiThread(info, false);
        }
        double curStops[5]{};
        bool indMode = false;
        if (gLiveContextMenuDefocusNode) {
            for (int i = 0; i < 5; ++i) curStops[i] = gLiveContextMenuDefocusNode->val.stops[i];
            indMode = (gLiveContextMenuDefocusNode->val.displayAsIndicator != 0);
        } else {
            for (int i = 0; i < 5; ++i) curStops[i] = double(gCachedDefocus.stops[i]);
            indMode = gCachedDefocus.indicatorMode;
        }
        NativeShared cloned = CloneIndicatorMapWithDefocus(*outMapSp, curStops, indMode, /*retainSrc=*/false);
        if (cloned.object) {
            *outMapSp = cloned;
        }
    } catch (...) {}
    gInGetIndicatorMap = false;
    return res;
}

void HookOnSliderRowContextMenu(
    void* cmdEvent, NativeShared* panelSp, int32_t propId,
    NativeShared* subToolSp, NativeShared* indicatorMapSp)
{
    if (!gOrigOnSliderRowContextMenu) return;
    const bool isDefocusRow =
        gDefocusUiReady && !gInSliderContextMenu &&
        !gShuttingDown.load(std::memory_order_acquire) &&
        gEnabled.load(std::memory_order_acquire) &&
        indicatorMapSp && indicatorMapSp->object &&
        propId == kPropColorMixDefocus;
    if (!isDefocusRow) {
        gOrigOnSliderRowContextMenu(cmdEvent, panelSp, propId, subToolSp, indicatorMapSp);
        return;
    }
    gInSliderContextMenu = true;
    gUiThreadId.store(GetCurrentThreadId(), std::memory_order_release);
    ActiveSubToolInfo info{};
    QueryActiveSubToolOnUiThread(info, false);
    const DefocusConfig oldCfg = LookupStoredDefocus(info.key);
    double initStops[5]{};
    for (int i = 0; i < 5; ++i) initStops[i] = double(oldCfg.stops[i]);
    NativeIndicatorNode* defNode = nullptr;
    NativeShared clonedMap = CloneIndicatorMapWithDefocus(*indicatorMapSp, initStops, oldCfg.indicatorMode, /*retainSrc=*/true, &defNode);
    if (clonedMap.object && defNode) {
        // Hold extra ref so defNode remains valid after gOrigOnSliderRowContextMenu releases its arg!
        NativeShared keepMap = RetainNative(clonedMap);
        ReleaseNative(*indicatorMapSp);
        *indicatorMapSp = clonedMap;
        gLiveContextMenuDefocusNode = defNode;
        gOrigOnSliderRowContextMenu(cmdEvent, panelSp, propId, subToolSp, indicatorMapSp);
        gLiveContextMenuDefocusNode = nullptr;
        const bool newInd = (defNode->val.displayAsIndicator != 0);
        uint8_t newStops[5]{};
        bool stopsChanged = false;
        for (int i = 0; i < 5; ++i) {
            double v = defNode->val.stops[i];
            if (!std::isfinite(v) || v < double(kDefocusMinPct)) v = double(kDefocusMinPct);
            if (v > double(kDefocusMaxPct)) v = double(kDefocusMaxPct);
            newStops[i] = static_cast<uint8_t>(v + 0.5);
            if (newStops[i] != oldCfg.stops[i]) stopsChanged = true;
        }
        ReleaseNative(keepMap);
        if ((newInd != oldCfg.indicatorMode || stopsChanged) && !info.key.empty()) {
            DefocusConfig next = oldCfg;
            next.indicatorMode = newInd;
            for (int i = 0; i < 5; ++i) next.stops[i] = newStops[i];
            next.ClampValid();
            UpdateStoredDefocus(info.key, next);
            gCachedSubToolObj = info.subToolObj;
            gCachedSubToolKey = info.key;
            gCachedDefocus    = next;
            CallNotifyToolPropLayoutChanged();
        }
        gInSliderContextMenu = false;
        return;
    }
    gInSliderContextMenu = false;
    gOrigOnSliderRowContextMenu(cmdEvent, panelSp, propId, subToolSp, indicatorMapSp);
}

void HookToolPropSliderOnChanged(
    void* panelCtrl, NativeShared* ctrlSp, NativeShared* propDescSp, int32_t isCommit)
{
    if (!gOrigSliderOnChanged) return;
    const int32_t changedPropId =
        (!gShuttingDown.load(std::memory_order_acquire) && propDescSp && propDescSp->object)
            ? SafeLoadOr<int32_t>(propDescSp->object, 0u, 0)
            : 0;
    const bool isDefocus = gDefocusUiReady && (changedPropId == kPropColorMixDefocus);
    if (isDefocus) {
        gUiThreadId.store(GetCurrentThreadId(), std::memory_order_release);
        void* movedCtrlObj = ctrlSp ? ctrlSp->object : nullptr;
        const int32_t rawVal = (ctrlSp && ctrlSp->object) ? CallSliderGetValue(*ctrlSp) : 25;
        const uint8_t pct = static_cast<uint8_t>((std::max)(int32_t(kDefocusMinPct), (std::min)(int32_t(kDefocusMaxPct), rawVal)));

        ActiveSubToolInfo info{};
        QueryActiveSubToolOnUiThread(info, gCachedSubToolKey.empty());
        if (!info.key.empty()) {
            DefocusConfig next = LookupStoredDefocus(info.key);
            next.defocusPct = pct;
            UpdateStoredDefocus(info.key, next);
            gCachedSubToolObj = info.subToolObj;
            gCachedSubToolKey = info.key;
            gCachedDefocus    = next;
        }
        gActiveDefocusPct.store(pct, std::memory_order_release);
        gActiveEffectiveSpacingQ15.store(0u, std::memory_order_release);
        SyncAllTrackedDefocusRowsOnUiThread(movedCtrlObj);

        // Native ToolPropSliderOnChanged takes BOTH ctrlSp and propDescSp by value (callee releases them!).
        if (ctrlSp) ReleaseNative(*ctrlSp);
        if (propDescSp) ReleaseNative(*propDescSp);
        return;
    }
    gOrigSliderOnChanged(panelCtrl, ctrlSp, propDescSp, isCommit);
    if (!gShuttingDown.load(std::memory_order_acquire) &&
        gEnabled.load(std::memory_order_acquire) &&
        (changedPropId == kPropBrushMixColor ||
         changedPropId == kPropBrushMixAlpha ||
         changedPropId == kPropBrushMixColorExtension ||
         changedPropId == kPropBrushHardness)) {
        gUiThreadId.store(GetCurrentThreadId(), std::memory_order_release);
        ActiveSubToolInfo info{};
        QueryActiveSubToolOnUiThread(info, false);
    }
}

void HookToolPropCheckBoxOnChanged(void* panelCtrl, NativeShared* cbSp, int32_t propId) {
    if (!gOrigCheckBoxOnChanged) return;
    if (!gShuttingDown.load(std::memory_order_acquire) && propId == kPropColorMixNormTrans) {
        gUiThreadId.store(GetCurrentThreadId(), std::memory_order_release);
        void* clickedCtrlObj = cbSp ? cbSp->object : nullptr;
        const bool isChecked = (cbSp && cbSp->object) ? (CallCheckBoxGetChecked(*cbSp) != 0) : false;

        ActiveSubToolInfo info{};
        QueryActiveSubToolOnUiThread(info, true);
        if (!info.key.empty()) {
            UpdateStoredNormTrans(info.key, isChecked);
            gCachedSubToolObj = info.subToolObj;
            gCachedSubToolKey = info.key;
            gCachedNormTrans  = isChecked;
        }
        gActiveNormTrans.store(gEnabled.load(std::memory_order_acquire) && isChecked, std::memory_order_release);
        SyncAllTrackedNormTransCheckboxesOnUiThread(clickedCtrlObj);

        // Native toolPropCheckBoxOnChanged takes cbSp by value (callee releases it).
        if (cbSp) ReleaseNative(*cbSp);
        return;
    }
    if (!gShuttingDown.load(std::memory_order_acquire) && gDefocusUiReady &&
        (propId == kPropColorMixDefocusEnable || propId == kPropColorMixHardnessEnable || propId == kPropColorMixDefocusMaterial)) {
        gUiThreadId.store(GetCurrentThreadId(), std::memory_order_release);
        void* clickedCtrlObj = cbSp ? cbSp->object : nullptr;
        const bool isChecked = (cbSp && cbSp->object) ? (CallCheckBoxGetChecked(*cbSp) != 0) : false;

        ActiveSubToolInfo info{};
        QueryActiveSubToolOnUiThread(info, true);
        DefocusConfig next = LookupStoredDefocus(info.key);
        if (propId == kPropColorMixDefocusEnable) {
            next.enabled = isChecked;
        } else if (propId == kPropColorMixHardnessEnable) {
            // Mutually exclusive 2-choose-1 with 轮廓散焦: checking 硬度 turns OFF 轮廓散焦!
            next.enabled = !isChecked;
        } else {
            next.applyToMaterial = isChecked;
        }
        if (!info.key.empty()) {
            UpdateStoredDefocus(info.key, next);
            gCachedSubToolObj = info.subToolObj;
            gCachedSubToolKey = info.key;
            gCachedDefocus    = next;
        }
        const bool modOn = gEnabled.load(std::memory_order_acquire);
        gActiveDefocusEnabled.store(modOn && next.enabled, std::memory_order_release);
        gActiveDefocusPct.store(next.defocusPct, std::memory_order_release);
        gActiveDefocusApplyMat.store(modOn && next.enabled && next.applyToMaterial, std::memory_order_release);
        gActiveEffectiveSpacingQ15.store(0u, std::memory_order_release);
        SyncAllTrackedDefocusRowsOnUiThread(clickedCtrlObj);

        // Native toolPropCheckBoxOnChanged takes cbSp by value (callee releases it).
        if (cbSp) ReleaseNative(*cbSp);
        return;
    }
    gOrigCheckBoxOnChanged(panelCtrl, cbSp, propId);
    if (!gShuttingDown.load(std::memory_order_acquire) &&
        (propId == kPropBrushUseWaterColor || propId == kPropBrushWaterColorType)) {
        gUiThreadId.store(GetCurrentThreadId(), std::memory_order_release);
        ActiveSubToolInfo info{};
        QueryActiveSubToolOnUiThread(info, false);
        SyncAllTrackedNormTransCheckboxesOnUiThread(nullptr);
    }
}

// ============================================================================
// OptionItem48 vector injection / stripping for Base Color Mixing (基色混合, propId == 0x0438)
// ============================================================================
bool IsBrushWaterColorTypePropDesc(const void* propDesc) noexcept {
    if (!propDesc || !NativeReadable(propDesc, size_t(gBinding.offPropDescOptionsVec) + sizeof(NativeOptionVector))) {
        return false;
    }
    int32_t propId = -1;
    if (!SafeRead(propDesc, gBinding.offPropDescId, propId)) return false;
    if (propId != kPropBrushWaterColorType) return false;
    // Extra safety guard: verify this is the 基色混合 dropdown (0=混色, 1=渗化, 2=叠色; 3..8 entries).
    const auto* vec = reinterpret_cast<const NativeOptionVector*>(CBytes(propDesc) + gBinding.offPropDescOptionsVec);
    if (!vec->begin || !vec->end || vec->end <= vec->begin) return false;
    const ptrdiff_t count = vec->end - vec->begin;
    if (count < 3 || count > 8) return false;
    bool hasBlend = false, hasRunning = false, hasSmear = false;
    for (const OptionItem48* it = vec->begin; it < vec->end; ++it) {
        if (it->value == 0) hasBlend = true;
        else if (it->value == 1) hasRunning = true;
        else if (it->value == 2) hasSmear = true;
    }
    return hasBlend && hasRunning && hasSmear;
}

bool IsBrushCompositePropDesc(const void* propDesc) noexcept {
    if (!propDesc || !NativeReadable(propDesc, size_t(gBinding.offPropDescId) + sizeof(int32_t))) {
        return false;
    }
    int32_t propId = -1;
    if (!SafeRead(propDesc, gBinding.offPropDescId, propId)) return false;
    return propId == kPropBrushCompositeMode;
}

bool AppendOptionItem48(NativeOptionVector* vec, int32_t value, const wchar_t* labelText,
                        uint32_t iconResId = 0u, const NativeShared* iconSrc = nullptr) noexcept {
    if (!vec || !gHost || !gBinding.rvaOptionItem48Realloc) return false;
    OptionItem48 item{};
    item.value = value;
    item.label = MakeNativePwStringShared(labelText);
    if (!item.label.object) return false;
    if (iconResId != 0u && iconSrc && iconSrc->object && iconSrc->control) {
        item.iconResId = iconResId;
        item.icon      = RetainNative(*iconSrc);
    }

    bool ok = false;
    __try {
        if (vec->end < vec->cap) {
            OptionItem48* dst = vec->end;
            dst->value     = item.value;
            dst->pad0      = 0;
            dst->label     = item.label;
            dst->iconResId = item.iconResId;
            dst->pad1      = 0;
            dst->icon      = item.icon;
            item.label     = {};
            item.icon      = {};
            vec->end       = dst + 1;
            ok = true;
        } else {
            RawFn<OptionItem48ReallocFn>(gBinding.rvaOptionItem48Realloc)(vec, vec->end, &item);
            ok = true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
    }
    ReleaseNative(item.label);
    ReleaseNative(item.icon);
    return ok;
}

// ============================================================================
// Native Multi-DPI C1 Monochrome Icon Builder (PWVOffscreen + PWPieceFactoryMultiscale)
// ============================================================================
NativeShared BuildMonoIconSurface(int32_t w, int32_t h, const uint8_t* alpha) noexcept {
    NativeShared surf{};
    if (!gHost || !alpha || w <= 0 || h <= 0 || w > 256 || h > 256) return surf;
    const auto& sb = NativeSkin::skinBinding;
    if (!sb.present || !sb.rvaVImageCreate || !sb.rvaVImageAlloc || !sb.rvaTileLock || !sb.rvaTileUnlock) {
        return surf;
    }
    using VImageCreateFn = void (*)(NativeShared*);
    using VImageAllocFn  = void (*)(void*, int32_t, int32_t, int32_t);
    using TileLockFn     = unsigned char* (*)(void*, int32_t*);
    using TileUnlockFn   = void (*)(void*);

    auto createFn = reinterpret_cast<VImageCreateFn>(gHost + sb.rvaVImageCreate);
    auto allocFn  = reinterpret_cast<VImageAllocFn>(gHost + sb.rvaVImageAlloc);
    auto lockFn   = reinterpret_cast<TileLockFn>(gHost + sb.rvaTileLock);
    auto unlockFn = reinterpret_cast<TileUnlockFn>(gHost + sb.rvaTileUnlock);

    bool ok = false;
    void* lockedTile = nullptr;
    __try {
        createFn(&surf);
        if (surf.object) {
            allocFn(surf.object, w, h, 1);
            auto* bytes = static_cast<unsigned char*>(surf.object);
            const int32_t cols        = *reinterpret_cast<const int32_t*>(bytes + 0x90);
            const int32_t rows        = *reinterpret_cast<const int32_t*>(bytes + 0x94);
            const int32_t colorOff    = *reinterpret_cast<const int32_t*>(bytes + 0xa8);
            const int32_t colorStride = *reinterpret_cast<const int32_t*>(bytes + 0xb0);
            const int32_t alphaStride = *reinterpret_cast<const int32_t*>(bytes + 0xb8);
            auto* tiles               = *reinterpret_cast<unsigned char* const*>(bytes + 0x100);
            if (cols == 1 && rows == 1 && tiles &&
                alphaStride == 256 && colorStride == 1024 && colorOff == 65536) {
                int32_t changed = 0;
                unsigned char* raw = lockFn(tiles, &changed);
                if (raw) {
                    lockedTile = tiles;
                    std::memset(raw, 0, static_cast<size_t>(colorOff) + 256u * static_cast<size_t>(colorStride));
                    for (int32_t y = 0; y < h; ++y) {
                        unsigned char* aRow = raw + static_cast<size_t>(y) * static_cast<size_t>(alphaStride);
                        unsigned char* cRow = raw + static_cast<size_t>(colorOff) +
                                              static_cast<size_t>(y) * static_cast<size_t>(colorStride);
                        const uint8_t* srcRow = alpha + static_cast<size_t>(y) * static_cast<size_t>(w);
                        for (int32_t x = 0; x < w; ++x) {
                            const uint8_t a = srcRow[x];
                            aRow[x] = a;
                            if (a > 0u) {
                                const size_t ci = static_cast<size_t>(x) * 4u;
                                cRow[ci + 0u] = ColorMixIcons::kMonoIconRgb; // B
                                cRow[ci + 1u] = ColorMixIcons::kMonoIconRgb; // G
                                cRow[ci + 2u] = ColorMixIcons::kMonoIconRgb; // R
                                cRow[ci + 3u] = 0u;
                            }
                        }
                    }
                    unlockFn(tiles);
                    lockedTile = nullptr;
                    ok = true;
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
    }
    if (lockedTile) {
        __try { unlockFn(lockedTile); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    if (!ok) {
        ReleaseNative(surf);
    }
    return surf;
}

NativeShared CreateCustomC1IconHandleNoLock(const ColorMixIcons::IconMipRef (&mips)[3]) noexcept {
    NativeShared outIcon{};
    if (!gCreateIconHandleFn) return outIcon;
    NativeScaledBitmapEntry32 entries[3]{};
    bool allBuilt = true;
    for (int i = 0; i < 3; ++i) {
        entries[i].surface = BuildMonoIconSurface(mips[i].dim, mips[i].dim, mips[i].alpha);
        if (!entries[i].surface.object || !entries[i].surface.control) {
            allBuilt = false;
            break;
        }
        entries[i].left   = 0;
        entries[i].top    = 0;
        entries[i].right  = mips[i].dim;
        entries[i].bottom = mips[i].dim;
    }
    if (allBuilt) {
        NativeScaledBitmapVec vec{entries, entries + 3, entries + 3};
        __try {
            gCreateIconHandleFn(&outIcon, mips[0].dim, mips[0].dim, &vec);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            outIcon = {};
        }
    }
    for (int i = 0; i < 3; ++i) {
        ReleaseNative(entries[i].surface);
    }
    return outIcon;
}

void ClearCachedCustomIcons() noexcept {
    NativeShared vivid{}, deep{};
    {
        std::lock_guard<std::mutex> lk(gCustomIconMutex);
        vivid = gCachedVividIcon;
        deep  = gCachedDeepIcon;
        gCachedVividIcon = {};
        gCachedDeepIcon  = {};
    }
    ReleaseNative(vivid);
    ReleaseNative(deep);
}

NativeShared* HookLoadIcon(NativeShared* outIconSp, uint32_t iconResId, NativeShared* resMgrSp) {
    if (!gOrigLoadIcon) return outIconSp;
    if (iconResId != kSynthIconResVivid && iconResId != kSynthIconResDeep) {
        return gOrigLoadIcon(outIconSp, iconResId, resMgrSp);
    }
    if (outIconSp && !gShuttingDown.load(std::memory_order_acquire) &&
        gCustomIconsReady.load(std::memory_order_acquire)) {
        NativeShared resolved{};
        {
            std::lock_guard<std::mutex> lk(gCustomIconMutex);
            NativeShared& slot = (iconResId == kSynthIconResVivid) ? gCachedVividIcon : gCachedDeepIcon;
            if (!slot.object || !slot.control) {
                slot = CreateCustomC1IconHandleNoLock(
                    iconResId == kSynthIconResVivid ? ColorMixIcons::kVividMips : ColorMixIcons::kDeepMips);
            }
            if (slot.object && slot.control) {
                resolved = RetainNative(slot);
            }
        }
        if (resolved.object && resolved.control) {
            *outIconSp = resolved;
            // Native LoadIcon takes resMgrSp by value and releases it before returning.
            if (resMgrSp) ReleaseNative(*resMgrSp);
            return outIconSp;
        }
    }
    const uint32_t fallbackId = gFallbackIconResId.load(std::memory_order_acquire);
    if (fallbackId != 0u && fallbackId != kSynthIconResVivid && fallbackId != kSynthIconResDeep) {
        return gOrigLoadIcon(outIconSp, fallbackId, resMgrSp);
    }
    if (outIconSp) *outIconSp = {};
    if (resMgrSp) ReleaseNative(*resMgrSp);
    return outIconSp;
}

bool SyncSyntheticOptions(void* propDesc, bool wantInject) noexcept {
    if (!IsBrushWaterColorTypePropDesc(propDesc)) return false;
    auto* vec = reinterpret_cast<NativeOptionVector*>(Bytes(propDesc) + gBinding.offPropDescOptionsVec);
    if (!vec->begin || !vec->end || vec->end < vec->begin || vec->cap < vec->end) return false;
    const ptrdiff_t count = vec->end - vec->begin;
    if (count < 0 || count > 128) return false;

    bool hasVivid = false;
    bool hasDeep  = false;
    uint32_t baseIconResId = 0u;
    NativeShared baseIconSp{};
    uint32_t fallbackIconResId = 0u;
    NativeShared fallbackIconSp{};
    for (OptionItem48* it = vec->begin; it < vec->end; ++it) {
        if (it->value == kColorMixNativeWaterColorType && baseIconResId == 0u &&
            it->iconResId != 0u && it->icon.object && it->icon.control) {
            // Retain a local copy of option 2 ("叠色") icon BEFORE any possible vector reallocation!
            baseIconResId = it->iconResId;
            baseIconSp = RetainNative(it->icon);
        } else if (it->value == 0 && fallbackIconResId == 0u &&
                   it->iconResId != 0u && it->icon.object && it->icon.control) {
            fallbackIconResId = it->iconResId;
            fallbackIconSp = RetainNative(it->icon);
        }
        if (it->value == kSynthValueVivid) hasVivid = true;
        else if (it->value == kSynthValueDeep) hasDeep = true;
    }

    const uint32_t useIconResId = (baseIconResId != 0u) ? baseIconResId : fallbackIconResId;
    if (useIconResId != 0u) {
        gFallbackIconResId.store(useIconResId, std::memory_order_release);
    }
    const NativeShared* useIconPtr = baseIconSp.object ? &baseIconSp : (fallbackIconSp.object ? &fallbackIconSp : nullptr);
    const bool useCustomC1 = gCustomIconsReady.load(std::memory_order_acquire) && (useIconPtr != nullptr);
    const uint32_t vividIconResId = useCustomC1 ? kSynthIconResVivid : useIconResId;
    const uint32_t deepIconResId  = useCustomC1 ? kSynthIconResDeep  : useIconResId;

    bool changed = false;
    if (wantInject) {
        if (!hasVivid && AppendOptionItem48(vec, kSynthValueVivid, kLabelVivid, vividIconResId, useIconPtr)) changed = true;
        if (!hasDeep  && AppendOptionItem48(vec, kSynthValueDeep,  kLabelDeep,  deepIconResId,  useIconPtr)) changed = true;
    } else if (hasVivid || hasDeep) {
        OptionItem48* write = vec->begin;
        for (OptionItem48* read = vec->begin; read < vec->end; ++read) {
            if (IsSyntheticValue(read->value)) {
                ReleaseNative(read->label);
                ReleaseNative(read->icon);
                changed = true;
            } else {
                if (write != read) {
                    *write = *read;
                    read->label = {};
                    read->icon  = {};
                }
                ++write;
            }
        }
        vec->end = write;
    }
    ReleaseNative(baseIconSp);
    ReleaseNative(fallbackIconSp);
    return changed;
}

int32_t FindOptionIndexByValue(const void* propDesc, int32_t targetValue) noexcept {
    if (!IsBrushWaterColorTypePropDesc(propDesc)) return -1;
    const auto* vec = reinterpret_cast<const NativeOptionVector*>(CBytes(propDesc) + gBinding.offPropDescOptionsVec);
    if (!vec->begin || !vec->end || vec->end < vec->begin) return -1;
    const ptrdiff_t count = vec->end - vec->begin;
    if (count <= 0 || count > 128) return -1;
    for (ptrdiff_t i = 0; i < count; ++i) {
        if (vec->begin[i].value == targetValue) return static_cast<int32_t>(i);
    }
    return -1;
}

bool GetOptionValueAtIndex(const void* propDesc, int32_t index, int32_t& outValue) noexcept {
    if (index < 0 || !IsBrushWaterColorTypePropDesc(propDesc)) return false;
    const auto* vec = reinterpret_cast<const NativeOptionVector*>(CBytes(propDesc) + gBinding.offPropDescOptionsVec);
    if (!vec->begin || !vec->end || vec->end <= vec->begin) return false;
    const ptrdiff_t count = vec->end - vec->begin;
    if (index >= count || count > 128) return false;
    outValue = vec->begin[index].value;
    return true;
}

void CallPopupButtonSetSelected(const NativeShared& popupSp, int32_t index) noexcept {
    if (!popupSp.object || index < 0 || !gHost || !gBinding.rvaPopupButtonSetSelected) return;
    NativeShared arg = RetainNative(popupSp);
    __try {
        RawFn<PopupBtnSetSelectedFn>(gBinding.rvaPopupButtonSetSelected)(&arg, index);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ReleaseNative(arg);
    }
}

int32_t CallPopupButtonGetSelected(const NativeShared& popupSp) noexcept {
    if (!popupSp.object || !gHost || !gBinding.rvaPopupButtonGetSelected) return -1;
    NativeShared arg = RetainNative(popupSp);
    int32_t idx = -1;
    __try {
        idx = RawFn<PopupBtnGetSelectedFn>(gBinding.rvaPopupButtonGetSelected)(&arg);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ReleaseNative(arg);
        return -1;
    }
    return idx;
}

void TrackPopupBinding(const NativeShared& popupSp, const NativeShared& propDescSp, bool useAlt) {
    if (!popupSp.object || !popupSp.control || !propDescSp.object || !propDescSp.control) return;
    std::lock_guard<std::mutex> lk(gPopupMutex);
    size_t write = 0;
    bool found = false;
    for (size_t i = 0; i < gTrackedPopups.size(); ++i) {
        NativeShared aliveBtn = LockWeak(gTrackedPopups[i].popupBtn);
        NativeShared aliveDesc = LockWeak(gTrackedPopups[i].propDesc);
        const bool alive = (aliveBtn.object != nullptr && aliveDesc.object != nullptr);
        if (alive && aliveBtn.object == popupSp.object) {
            found = true;
            if (aliveDesc.object != propDescSp.object) {
                ReleaseWeak(gTrackedPopups[i].propDesc);
                gTrackedPopups[i].propDesc = RetainWeak(propDescSp);
            }
            if (useAlt) gTrackedPopups[i].useAltSetItems = true;
        }
        ReleaseNative(aliveBtn);
        ReleaseNative(aliveDesc);
        if (alive) {
            if (write != i) gTrackedPopups[write] = gTrackedPopups[i];
            ++write;
        } else {
            ReleaseWeak(gTrackedPopups[i].popupBtn);
            ReleaseWeak(gTrackedPopups[i].propDesc);
        }
    }
    gTrackedPopups.resize(write);
    if (!found && gTrackedPopups.size() < 16) {
        TrackedPopup tp{};
        tp.popupBtn = RetainWeak(popupSp);
        tp.propDesc = RetainWeak(propDescSp);
        tp.useAltSetItems = useAlt;
        gTrackedPopups.push_back(tp);
    }
}

void ClearTrackedPopups() {
    std::lock_guard<std::mutex> lk(gPopupMutex);
    for (auto& tp : gTrackedPopups) {
        ReleaseWeak(tp.popupBtn);
        ReleaseWeak(tp.propDesc);
    }
    gTrackedPopups.clear();
}

void CallSetItemsDirectSafe(ToolPropPopupSetItemsFn fn, const NativeShared& btn, const NativeShared& desc) noexcept {
    if (!fn) return;
    NativeShared bCopy = RetainNative(btn);
    NativeShared dCopy = RetainNative(desc);
    const bool prev = gInSetItemsHook;
    gInSetItemsHook = true;
    __try {
        fn(&bCopy, &dCopy);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ReleaseNative(bCopy);
        ReleaseNative(dCopy);
    }
    gInSetItemsHook = prev;
}

void SyncAllTrackedPopupsOnUiThread(void* skipPopupObj, bool rebuildItems, int32_t selectTargetValue) {
    if (gInSyncPopups) return;
    gInSyncPopups = true;
    struct LiveItem {
        NativeShared btn;
        NativeShared desc;
        bool         useAlt;
    };
    std::vector<LiveItem> live;
    {
        std::lock_guard<std::mutex> lk(gPopupMutex);
        size_t write = 0;
        for (size_t i = 0; i < gTrackedPopups.size(); ++i) {
            NativeShared btn = LockWeak(gTrackedPopups[i].popupBtn);
            NativeShared desc = LockWeak(gTrackedPopups[i].propDesc);
            if (btn.object && desc.object) {
                if (btn.object != skipPopupObj) {
                    live.push_back({RetainNative(btn), RetainNative(desc), gTrackedPopups[i].useAltSetItems});
                }
                if (write != i) gTrackedPopups[write] = gTrackedPopups[i];
                ++write;
            } else {
                ReleaseWeak(gTrackedPopups[i].popupBtn);
                ReleaseWeak(gTrackedPopups[i].propDesc);
            }
            ReleaseNative(btn);
            ReleaseNative(desc);
        }
        gTrackedPopups.resize(write);
    }
    const bool wantInject = gEnabled.load(std::memory_order_acquire);
    for (auto& item : live) {
        if (IsBrushWaterColorTypePropDesc(item.desc.object)) {
            const bool changed = SyncSyntheticOptions(item.desc.object, wantInject);
            if (rebuildItems || changed) {
                ToolPropPopupSetItemsFn fn = (item.useAlt && gOrigSetItemsAlt) ? gOrigSetItemsAlt : gOrigSetItems;
                CallSetItemsDirectSafe(fn, item.btn, item.desc);
            }
            if (selectTargetValue >= 0) {
                const int32_t idx = FindOptionIndexByValue(item.desc.object, selectTargetValue);
                if (idx >= 0) CallPopupButtonSetSelected(item.btn, idx);
            }
        }
        ReleaseNative(item.btn);
        ReleaseNative(item.desc);
    }
    gInSyncPopups = false;
}

// ============================================================================
// UI Dropdown Hooks (Tool Property + Sub Tool Detail: Base Color Mixing 基色混合 0x0438)
// ============================================================================
void HandleSetItemsCommon(NativeShared* popupBtnSp, NativeShared* propDescSp,
                          ToolPropPopupSetItemsFn origFn, bool useAlt) noexcept {
    if (!origFn) return;
    if (!gShuttingDown.load(std::memory_order_acquire) && !gInSetItemsHook &&
        popupBtnSp && propDescSp && propDescSp->object && IsBrushWaterColorTypePropDesc(propDescSp->object)) {
        gUiThreadId.store(GetCurrentThreadId(), std::memory_order_release);
        EnsureUiSyncTimerOnUiThread();
        TrackPopupBinding(*popupBtnSp, *propDescSp, useAlt);
        SyncSyntheticOptions(propDescSp->object, gEnabled.load(std::memory_order_acquire));
    }
    origFn(popupBtnSp, propDescSp);
}

void HookToolPropPopupSetItems(NativeShared* popupBtnSp, NativeShared* propDescSp) {
    HandleSetItemsCommon(popupBtnSp, propDescSp, gOrigSetItems, false);
}

void HookToolPropPopupSetItemsAlt(NativeShared* popupBtnSp, NativeShared* propDescSp) {
    HandleSetItemsCommon(popupBtnSp, propDescSp, gOrigSetItemsAlt, true);
}

void HookToolPropPopupSetSelected(NativeShared* popupBtnSp, NativeShared* propDescSp, void* boxedAny) {
    if (!gOrigSetSelected) return;
    const bool isBaseMixType = !gShuttingDown.load(std::memory_order_acquire) &&
                               popupBtnSp && propDescSp && propDescSp->object &&
                               IsBrushWaterColorTypePropDesc(propDescSp->object);
    if (!isBaseMixType) {
        const bool isBlendMode = !gShuttingDown.load(std::memory_order_acquire) &&
                                 propDescSp && propDescSp->object &&
                                 IsBrushCompositePropDesc(propDescSp->object);
        if (!gShuttingDown.load(std::memory_order_acquire) && gEnabled.load(std::memory_order_acquire)) {
            gUiThreadId.store(GetCurrentThreadId(), std::memory_order_release);
            EnsureUiSyncTimerOnUiThread();
            const ULONGLONG now = GetTickCount64();
            if (isBlendMode || now - gLastUiRefreshTick >= 16ull) {
                ActiveSubToolInfo info{};
                QueryActiveSubToolOnUiThread(info, false);
            }
        }
        gOrigSetSelected(popupBtnSp, propDescSp, boxedAny);
        if (isBlendMode) {
            SyncAllTrackedNormTransCheckboxesOnUiThread(nullptr);
            SyncAllTrackedDefocusRowsOnUiThread(nullptr);
        }
        return;
    }

    gUiThreadId.store(GetCurrentThreadId(), std::memory_order_release);
    EnsureUiSyncTimerOnUiThread();
    const bool useAlt = (gOrigSetItemsAlt != nullptr);
    TrackPopupBinding(*popupBtnSp, *propDescSp, useAlt);

    const bool enabled = gEnabled.load(std::memory_order_acquire);
    const bool itemsChanged = SyncSyntheticOptions(propDescSp->object, enabled);
    if (itemsChanged) {
        ToolPropPopupSetItemsFn fn = useAlt ? gOrigSetItemsAlt : gOrigSetItems;
        if (fn) CallSetItemsDirectSafe(fn, *popupBtnSp, *propDescSp);
    }

    ActiveSubToolInfo info{};
    QueryActiveSubToolOnUiThread(info, true);

    void* holder = nullptr;
    bool patchedBox = false;
    int32_t origBoxVal = 0;
    if (enabled && info.storedMode != PaintMode::Normal && boxedAny && NativeReadable(boxedAny, sizeof(void*))) {
        SafeRead(boxedAny, 0, holder);
        if (holder && NativeReadable(holder, 12)) {
            if (SafeRead(holder, 8, origBoxVal) && origBoxVal == kColorMixNativeWaterColorType) {
                const int32_t synthVal = SynthValueFromPaintMode(info.storedMode);
                if (FindOptionIndexByValue(propDescSp->object, synthVal) >= 0) {
                    if (SafeWrite(holder, 8, synthVal)) {
                        patchedBox = true;
                    }
                }
            }
        }
    }

    gOrigSetSelected(popupBtnSp, propDescSp, boxedAny);

    if (patchedBox && holder) {
        SafeWrite(holder, 8, origBoxVal);
    }

    SyncAllTrackedNormTransCheckboxesOnUiThread(nullptr);
    SyncAllTrackedDefocusRowsOnUiThread(nullptr);
}

void HookToolPropPopupGetSelected(void* panelCtrl, NativeShared* popupBtnSp, NativeShared* propDescSp) {
    if (!gOrigGetSelected) return;
    if (gShuttingDown.load(std::memory_order_acquire) ||
        !popupBtnSp || !propDescSp || !propDescSp->object || !IsBrushWaterColorTypePropDesc(propDescSp->object)) {
        gOrigGetSelected(panelCtrl, popupBtnSp, propDescSp);
        return;
    }

    gUiThreadId.store(GetCurrentThreadId(), std::memory_order_release);
    TrackPopupBinding(*popupBtnSp, *propDescSp, gOrigSetItemsAlt != nullptr);

    const int32_t selectedIdx = CallPopupButtonGetSelected(*popupBtnSp);
    int32_t selectedVal = -1;
    const bool haveVal = GetOptionValueAtIndex(propDescSp->object, selectedIdx, selectedVal);

    ActiveSubToolInfo info{};
    QueryActiveSubToolOnUiThread(info, true);

    if (gEnabled.load(std::memory_order_acquire) && haveVal && IsSyntheticValue(selectedVal)) {
        const PaintMode chosen = PaintModeFromSynthValue(selectedVal);
        const bool waterColorOn = (!info.hasUseWaterColor || info.useWaterColor != 0);
        if (!info.key.empty()) {
            UpdateStoredMode(info.key, chosen);
            gCachedSubToolObj = info.subToolObj;
            gCachedSubToolKey = info.key;
            gCachedStoredMode = chosen;
            gLastNativeWaterColorType = kColorMixNativeWaterColorType;
        }
        // Suppress in-flight WetM3/WetM1/prior-mode previews while gOrigGetSelected switches 0x0438 -> 2!
        gActiveMode.store(0u, std::memory_order_release);
        gStrokeResetEpoch.fetch_add(1u, std::memory_order_acq_rel);

        // Underlying native 0x0438 = 2 (叠色 / WetM2) so 合成模式 (0x001e) stays 100% ENABLED,
        // 不透明度 (0x001d) replaces 颜料浓度 (0x043b) cap, and all 3 tip formats work on GPU!
        NativeShared savedPopup = RetainNative(*popupBtnSp);
        const int32_t smearIdx = FindOptionIndexByValue(propDescSp->object, kColorMixNativeWaterColorType);
        if (smearIdx >= 0) {
            CallPopupButtonSetSelected(savedPopup, smearIdx);
        }

        gOrigGetSelected(panelCtrl, popupBtnSp, propDescSp);

        // Publish the new mode + fresh reset epoch strictly AFTER 0x0438 has transitioned to WetM2!
        if (!info.key.empty()) {
            gStrokeResetEpoch.fetch_add(1u, std::memory_order_acq_rel);
            gActiveMode.store(waterColorOn ? static_cast<uint32_t>(chosen) : 0u, std::memory_order_release);
        }

        CallPopupButtonSetSelected(savedPopup, selectedIdx);
        SyncAllTrackedPopupsOnUiThread(savedPopup.object, false, selectedVal);
        SyncAllTrackedNormTransCheckboxesOnUiThread(nullptr);
        ReleaseNative(savedPopup);
        return;
    }

    const bool hadCustom = (info.storedMode != PaintMode::Normal);
    if (!info.key.empty() && hadCustom) {
        UpdateStoredMode(info.key, PaintMode::Normal);
        gCachedStoredMode = PaintMode::Normal;
    }
    if (haveVal) {
        gLastNativeWaterColorType = selectedVal;
    }
    gActiveMode.store(0u, std::memory_order_release);
    if (hadCustom) {
        gStrokeResetEpoch.fetch_add(1u, std::memory_order_acq_rel);
    }

    NativeShared savedPopup = (haveVal && selectedVal == kColorMixNativeWaterColorType && hadCustom)
        ? RetainNative(*popupBtnSp)
        : NativeShared{};

    gOrigGetSelected(panelCtrl, popupBtnSp, propDescSp);

    if (savedPopup.object) {
        SyncAllTrackedPopupsOnUiThread(savedPopup.object, false, kColorMixNativeWaterColorType);
        ReleaseNative(savedPopup);
    }
    SyncAllTrackedNormTransCheckboxesOnUiThread(nullptr);
    SyncAllTrackedDefocusRowsOnUiThread(nullptr);
}

// ============================================================================
// CPU Wet-Mix Row Hooks (MixMode2 & MixMode3 — Exact bristle-carry model Bristle Engine)
// ============================================================================
std::atomic<uint32_t> gCpuWetStrokeSeq{1u};

struct CpuColorMixExactDabTracker {
    void*     lastCtx   = nullptr;
    void*     lastAlphaImg = nullptr;
    void*     lastColorImg = nullptr;
    void*     lastUnderlayImg = nullptr;
    int32_t   lastY     = -999999;
    int32_t   lastX1    = -999999;
    int32_t   lastSampledY = -999999;
    int32_t   prevDabH  = 0;
    double    prevDabDiam = 4.0;
    uint32_t  lastEpoch = 0u;
    uint32_t  lastSeq   = 0u;
    PaintMode lastMode  = PaintMode::Normal;
    int32_t   dabMinX   = 0, dabMaxX = 0, dabMinY = 0, dabMaxY = 0;
    bool      dabHasBox = false;
    bool      dabHasExactCenter = false;
    double    dabExactCx = 0.0, dabExactCy = 0.0;
    bool      dabHasExactDiam = false;
    double    dabExactDiam = 4.0;
    bool      dab0Partial = false;
    bool      lastIsPickupOnly = false;
    bool      lastIsWcTool = false;
    bool      pickupAdvancedThisDab = false;
    bool      pendingPickupValid = false;
    int32_t   pendingPickupMinX = 0, pendingPickupMaxX = 0, pendingPickupMinY = 0, pendingPickupMaxY = 0;
    bool      pendingPickupHasExactCenter = false;
    double    pendingPickupCx = 0.0, pendingPickupCy = 0.0;
    bool      pendingPickupHasExactDiam = false;
    double    pendingPickupDiam = 4.0;
    uint64_t  pendingPickupSumA = 0u, pendingPickupSumR = 0u, pendingPickupSumG = 0u, pendingPickupSumB = 0u;
    uint32_t  pendingPickupCount = 0u;
    bool      useSelfOverlapGating = false;
    uint64_t  dabSumA   = 0u, dabSumR = 0u, dabSumG = 0u, dabSumB = 0u;
    uint32_t  dabCount  = 0u;
    uint16_t  lastFgR16 = 0u, lastFgG16 = 0u, lastFgB16 = 0u;
    float     lastPressure = 1.0f;
    float     lastMaxAlpha = 1.0f;
    uint32_t  lastPaintAmt15 = 0xFFFFFFFFu;
    uint32_t  lastAlphaAmt15 = 0xFFFFFFFFu;
    uint16_t  dabDispR16 = 0u, dabDispG16 = 0u, dabDispB16 = 0u, dabDispA15 = 32768u;
    bool      dabDispLocked = false;
    double    prevPaintCx = 0.0, prevPaintCy = 0.0;
    bool      hasPrevPaintPos = false;
    double    emaStepD = 0.10;
    bool      hasEmaStepD = false;
    uint32_t  dabMicroGlaze15 = 32768u;
    ColorMixBrushStateV2            lastSt{};
    ColorMixBrushStateExtV3         lastExt{};
    ColorMixCadenceTracker          cadence{};
    ColorMixSelfOverlapTracker      overlap{};
    ColorMixPaintAmtFilter          paintAmtFilter{};
    ColorMixPaintAmtFilter          alphaAmtFilter{};
    ColorMixSubCadenceColorSmoother smoother{};
    ColorMixLookaheadParams         lookahead{};
    ColorMixBristleCarryState       exact{};

    uint16_t DisplayR16() const noexcept { return dabDispLocked ? dabDispR16 : (smoother.valid ? smoother.dispR16 : exact.paintR16); }
    uint16_t DisplayG16() const noexcept { return dabDispLocked ? dabDispG16 : (smoother.valid ? smoother.dispG16 : exact.paintG16); }
    uint16_t DisplayB16() const noexcept { return dabDispLocked ? dabDispB16 : (smoother.valid ? smoother.dispB16 : exact.paintB16); }
    uint16_t DisplayA15() const noexcept { return dabDispLocked ? dabDispA15 : (smoother.valid ? smoother.dispA15 : exact.paintAlpha15); }
    uint32_t DisplayMicroGlaze15() const noexcept { return dabMicroGlaze15; }

    uint32_t StrokeSampleWeightQ15() const noexcept {
        return useSelfOverlapGating ? overlap.StrokeSampleWeightQ15() : 32768u;
    }

    bool WantRowSample(int32_t y, int32_t spanLen, uint32_t spanAlpha) const noexcept {
        if (dabCount == 0u) return true;
        if (spanLen <= 2 && spanAlpha < 16384u) return false;
        if (y == lastSampledY) return true; // Keep multi-tile chunks of the same sampled row intact
        const int32_t stride = (prevDabH >= 32) ? (prevDabH / 8) : ((prevDabH >= 12) ? 2 : 1);
        if (stride <= 1) return true;
        const int32_t dy = (y >= lastSampledY) ? (y - lastSampledY) : (lastSampledY - y);
        return dy >= stride;
    }

    static float ResolveBlending01(const ColorMixBrushStateV2& st, uint32_t cspPaintAmt15) noexcept {
        float blending = GetColorMixing01(st);
        if ((st.flags & kStateFlagLinkCspSliders) != 0u &&
            (st.flags & kStateFlagHasSubToolOvr) == 0u &&
            cspPaintAmt15 <= 32768u) {
            blending = Clamp01(1.0f - Clamp01(float(cspPaintAmt15) * (1.0f / 32768.0f)));
        }
        return blending;
    }

    static float ResolveDilution01(const ColorMixBrushStateV2& st, const ColorMixBrushStateExtV3& ext, uint32_t cspAlphaAmt15) noexcept {
        float dilution = GetColorMixDilution01(ext);
        if ((ext.extFlags & kExtFlagLiveAlphaAmt) != 0u &&
            (st.flags & kStateFlagLinkCspSliders) != 0u &&
            (st.flags & kStateFlagHasSubToolOvr) == 0u &&
            cspAlphaAmt15 <= 32768u) {
            dilution = Clamp01(1.0f - Clamp01(float(cspAlphaAmt15) * (1.0f / 32768.0f)));
        }
        return dilution;
    }

    static float GetActiveMixSoftness01Fast(bool* outApplyMicroGlaze = nullptr, double* outInitSpacingD = nullptr) noexcept {
        if (outApplyMicroGlaze) *outApplyMicroGlaze = false;
        if (outInitSpacingD)    *outInitSpacingD    = 0.0;
        if (!gEnabled.load(std::memory_order_acquire)) return -1.0f;
        ColorMixDefocusStateV1 ds{};
        const bool defOn    = gDefocusNonEmpty.load(std::memory_order_acquire) &&
                              gActiveDefocusEnabled.load(std::memory_order_acquire);
        const bool applyMat = defOn && gActiveDefocusApplyMat.load(std::memory_order_acquire);
        const bool isMatTip = gActiveIsMaterialTip.load(std::memory_order_acquire);
        const bool hasHard  = gActiveHasNativeHardness.load(std::memory_order_acquire);
        const int32_t hardPct = static_cast<int32_t>(gActiveNativeHardnessPct.load(std::memory_order_acquire));
        uint32_t flags = 0u;
        if (defOn)    flags |= kDefocusFlagEnabled;
        if (applyMat) flags |= kDefocusFlagApplyToMaterial;
        if (isMatTip) flags |= kDefocusFlagIsMaterialTip;
        flags = PackColorMixNativeSoftnessFlags(flags, hasHard, hardPct);
        const uint32_t spQ15 = gActiveEffectiveSpacingQ15.load(std::memory_order_acquire);
        if (spQ15 > 0u && spQ15 <= 32768u) {
            flags = (flags & ~kDefocusSpacingQ15Mask) | ((spQ15 & 0xFFFFu) << kDefocusSpacingQ15Shift);
        }
        ds.flags      = flags;
        ds.defocusPct = defOn ? (std::min)(100u, gActiveDefocusPct.load(std::memory_order_acquire)) : 0u;
        if (outApplyMicroGlaze) *outApplyMicroGlaze = ShouldApplyColorMixMicroGlaze(ds);
        if (outInitSpacingD)    *outInitSpacingD    = ExtractColorMixDefocusSpacingD(ds);
        return ExtractColorMixMixSoftness01(ds);
    }

    static ColorMixTipStepConfig MakeStepCfg(
        const ColorMixBrushStateV2& st, const ColorMixBrushStateExtV3& ext,
        bool isWatercolorTool, float pressure, float maxAlpha) noexcept
    {
        ColorMixTipStepConfig cfg{};
        cfg.softOpaqueCap    = ResolveSoftOpaqueCap(st, isWatercolorTool);
        cfg.pressure         = Clamp01(pressure);
        cfg.minPressure      = GetColorMixMinPressure01(ext);
        cfg.pressureBlend    = (st.flags & kStateFlagPressureBlend) != 0u;
        cfg.pressureDilute   = (st.flags & kStateFlagPressureDilute) != 0u;
        cfg.keepOpacity      = (st.flags & kStateFlagKeepOpacity) != 0u;
        cfg.wcD0Fill         = (ext.extFlags & kExtFlagWcD0Fill) != 0u;
        cfg.transparentFg    = (st.flags & kStateFlagTransparentFg) != 0u;
        cfg.maxAlpha         = Clamp01(maxAlpha);
        cfg.useColorMixBatchPers = true;
        return cfg;
    }

    static double ResolveCadenceD(const ColorMixBrushStateExtV3& ext, double diamPx, float overlapW = 0.0f) noexcept {
        (void)overlapW;
        return ComputeColorMixEffectiveCadenceD(ext, diamPx);
    }

    void AdvanceTrackedDab(
        int32_t minX, int32_t maxX, int32_t minY, int32_t maxY,
        bool hasExactCenter, double exactCx, double exactCy,
        bool hasExactDiam, double exactDiam,
        uint64_t sumA, uint64_t sumR, uint64_t sumG, uint64_t sumB, uint32_t cnt,
        const ColorMixBrushStateV2& st, const ColorMixBrushStateExtV3& ext,
        bool isWcTool, PaintMode mode,
        uint16_t fgR16, uint16_t fgG16, uint16_t fgB16,
        float pressure, float maxAlpha, uint32_t paintAmt15, uint32_t alphaAmt15,
        bool isPickupConsumption) noexcept
    {
        (void)isPickupConsumption;
        if (cnt == 0u) return;
        const double cx = hasExactCenter ? exactCx : (0.5 * (double(minX) + double(maxX + 1)));
        const double cy = hasExactCenter ? exactCy : (0.5 * (double(minY) + double(maxY + 1)));
        const double boxDiam = (std::max)(4.0, 0.5 * (double(maxX - minX + 1) + double(maxY - minY + 1)));
        const double diam = hasExactDiam ? (std::max)(4.0, exactDiam) : boxDiam;
        prevDabDiam = diam;
        if (paintAmt15 <= 32768u) {
            if (!cadence.hasPos || st.strokeResetEpoch != cadence.lastEpoch || static_cast<uint32_t>(mode) != cadence.lastMode) {
                paintAmtFilter.Reset();
            }
            paintAmtFilter.Observe(paintAmt15);
        }
        if (alphaAmt15 <= 32768u) {
            if (!cadence.hasPos || st.strokeResetEpoch != cadence.lastEpoch || static_cast<uint32_t>(mode) != cadence.lastMode) {
                alphaAmtFilter.Reset();
            }
            alphaAmtFilter.Observe(alphaAmt15);
        }
        float ovW = 0.0f;
        if (useSelfOverlapGating) {
            ovW = overlap.UpdateOverlapWeight(cx, cy, diam);
        }
        const double cadenceD = ResolveCadenceD(ext, diam, ovW);
        bool doReset = false;
        float steps = 1.0f;
        const bool forceStep = useSelfOverlapGating && !exact.valid;
        if (cadence.CheckDab(static_cast<uint32_t>(mode), st.strokeResetEpoch, cx, cy, diam, doReset, steps, cadenceD, forceStep)) {
            if (doReset || dab0Partial) exact.Reset();
            float blending = GetColorMixing01(st);
            if ((st.flags & kStateFlagLinkCspSliders) != 0u &&
                (st.flags & kStateFlagHasSubToolOvr) == 0u &&
                paintAmt15 <= 32768u) {
                blending = Clamp01(1.0f - paintAmtFilter.Consume(paintAmt15));
            }
            float dilution = GetColorMixDilution01(ext);
            if ((ext.extFlags & kExtFlagLiveAlphaAmt) != 0u &&
                (st.flags & kStateFlagLinkCspSliders) != 0u &&
                (st.flags & kStateFlagHasSubToolOvr) == 0u &&
                alphaAmt15 <= 32768u) {
                dilution = Clamp01(1.0f - alphaAmtFilter.Consume(alphaAmt15));
            }
            const float persistence = GetColorMixPersistence01(st);
            const float mixSoftness = GetActiveMixSoftness01Fast();
            ColorMixTipStepConfig cfg = MakeStepCfg(st, ext, isWcTool, pressure, maxAlpha);
            cfg.defocusSoftness = mixSoftness;
            const double travelD = useSelfOverlapGating ? overlap.TotalArcD(cx, cy, diam) : 1.0;
            float wakeLookaheadWeight = 0.0f;
            if (useSelfOverlapGating) {
                const float  f0    = (mixSoftness >= 0.0f)
                    ? ComputeColorMixDefocusWakeBase(cfg.pressure, mixSoftness)
                    : ComputeColorMixDiskWakeBase(cfg.pressure);
                const double spanD = (mixSoftness >= 0.0f)
                    ? ComputeColorMixDefocusBatchSpanD(mixSoftness)
                    : kColorMixRefBatchSpanD;
                const float  dt    = (std::max)(0.05f, (std::min)(21.0f, static_cast<float>((double(steps) * cadenceD) / spanD)));
                const float  invOv = 1.0f - Clamp01(ovW);
                const float  startRamp = (mixSoftness >= 0.0f) ? ComputeColorMixStrokeStartWakeRamp(travelD) : 1.0f;
                const float  nextRamp  = (mixSoftness >= 0.0f) ? ComputeColorMixStrokeStartWakeRamp(travelD + cadenceD) : 1.0f;
                cfg.useBatchSubstep   = true;
                cfg.batchWakeBase     = f0;
                cfg.refStepRatio      = dt;
                cfg.selfOverlapW      = Clamp01(ovW);
                cfg.virtualWakeWeight = invOv * f0 * startRamp;
                wakeLookaheadWeight   = invOv * f0 * nextRamp;
            }
            exact.AdvanceFromSamplerDelta16(
                fgR16, fgG16, fgB16,
                sumA, sumR, sumG, sumB, cnt,
                mode, blending, dilution, persistence, steps, cfg);
            constexpr float kInv65535 = 1.0f / 65535.0f;
            lookahead.pr          = float(fgR16) * kInv65535;
            lookahead.pg          = float(fgG16) * kInv65535;
            lookahead.pb          = float(fgB16) * kInv65535;
            lookahead.mode        = mode;
            lookahead.blending    = blending;
            lookahead.dilution    = dilution;
            lookahead.persistence = persistence;
            lookahead.cfg         = cfg;
            if (useSelfOverlapGating) {
                lookahead.cfg.virtualWakeWeight = wakeLookaheadWeight;
            }
            lookahead.valid       = true;
            uint16_t nextR = exact.paintR16, nextG = exact.paintG16, nextB = exact.paintB16, nextA = exact.paintAlpha15;
            exact.PredictAhead(cadenceD, lookahead, nextR, nextG, nextB, nextA);
            smoother.OnPredictiveCommit(
                exact.paintR16, exact.paintG16, exact.paintB16, exact.paintAlpha15,
                nextR, nextG, nextB, nextA,
                doReset || dab0Partial);
            dab0Partial = false;
        }
    }

    void CommitPendingDab() noexcept {
        if (!lastIsPickupOnly && pickupAdvancedThisDab) {
            // Pass B already consumed Pass A's deferred canvas sample at BeginRow.
            if (dabHasBox) {
                prevDabH = (std::max)(1, dabMaxY - dabMinY + 1);
                prevDabDiam = dabHasExactDiam
                    ? (std::max)(4.0, dabExactDiam)
                    : (std::max)(4.0, 0.5 * (double(dabMaxX - dabMinX + 1) + double(dabMaxY - dabMinY + 1)));
            }
            pickupAdvancedThisDab = false;
        } else if (dabHasBox && dabCount > 0u) {
            prevDabH = (std::max)(1, dabMaxY - dabMinY + 1);
            prevDabDiam = dabHasExactDiam
                ? (std::max)(4.0, dabExactDiam)
                : (std::max)(4.0, 0.5 * (double(dabMaxX - dabMinX + 1) + double(dabMaxY - dabMinY + 1)));
            if (lastIsPickupOnly) {
                // Pass A (colorPickupOnly==1): CSP SetDabColor (0x27b78e0) skips writing
                // ctx+0x24c/250/254! Stash ONLY the canvas sample; Pass B immediately consumes
                // it in BeginRow once CSP has written the fresh FG color into ctx+0x24c/250/254.
                pendingPickupValid          = true;
                pendingPickupMinX           = dabMinX;
                pendingPickupMaxX           = dabMaxX;
                pendingPickupMinY           = dabMinY;
                pendingPickupMaxY           = dabMaxY;
                pendingPickupHasExactCenter = dabHasExactCenter;
                pendingPickupCx             = dabExactCx;
                pendingPickupCy             = dabExactCy;
                pendingPickupHasExactDiam   = dabHasExactDiam;
                pendingPickupDiam           = dabExactDiam;
                pendingPickupSumA           = dabSumA;
                pendingPickupSumR           = dabSumR;
                pendingPickupSumG           = dabSumG;
                pendingPickupSumB           = dabSumB;
                pendingPickupCount          = dabCount;
            } else {
                AdvanceTrackedDab(
                    dabMinX, dabMaxX, dabMinY, dabMaxY,
                    dabHasExactCenter, dabExactCx, dabExactCy,
                    dabHasExactDiam, dabExactDiam,
                    dabSumA, dabSumR, dabSumG, dabSumB, dabCount,
                    lastSt, lastExt, lastIsWcTool, lastMode,
                    lastFgR16, lastFgG16, lastFgB16,
                    lastPressure, lastMaxAlpha, lastPaintAmt15, lastAlphaAmt15,
                    /*isPickupConsumption=*/false);
            }
        }
        dabHasBox = false;
        dabHasExactCenter = false;
        dabHasExactDiam = false;
        dabDispLocked = false;
        dabSumA = dabSumR = dabSumG = dabSumB = 0u;
        dabCount = 0u;
        lastSampledY = -999999;
    }

    // Called ONCE per dab from HookPrepareWetMix BEFORE CSP's TileIter splits the dab
    // across 256x256 tile boundaries — guarantees 100% tile-seam-free uniform dab color!
    void OnPrepareWetMix(void* ctx) noexcept {
        if (!ctx || ctx != lastCtx) return;
        CommitPendingDab();
    }

    void BeginRow(void* ctx, int32_t x0, int32_t x1, int32_t y,
                  const ColorMixBrushStateV2& st, const ColorMixBrushStateExtV3& ext,
                  bool isWatercolorTool, uint32_t strokeSeq, PaintMode mode,
                  uint16_t fgR16, uint16_t fgG16, uint16_t fgB16,
                  float pressure, float maxAlpha, uint32_t paintAmt15 = 0xFFFFFFFFu,
                  bool isPickupOnly = false, bool hasExplicitDabHook = false,
                  bool selfOverlapGating = false, uint32_t alphaAmt15 = 0xFFFFFFFFu,
                  void* alphaImg = nullptr, void* colorImg = nullptr, void* underlayImg = nullptr,
                  bool hasExactCenter = false, double exactCx = 0.0, double exactCy = 0.0,
                  bool hasExactDiam = false, double exactDiam = 4.0,
                  float inkDensity01 = 1.0f) noexcept {
        if (ctx != lastCtx || st.strokeResetEpoch != lastEpoch || strokeSeq != lastSeq || mode != lastMode ||
            alphaImg != lastAlphaImg || colorImg != lastColorImg || underlayImg != lastUnderlayImg) {
            lastCtx   = ctx;
            lastAlphaImg = alphaImg;
            lastColorImg = colorImg;
            lastUnderlayImg = underlayImg;
            lastEpoch = st.strokeResetEpoch;
            lastSeq   = strokeSeq;
            lastMode  = mode;
            dabHasBox = false;
            dabHasExactCenter = false;
            dabHasExactDiam = false;
            dabDispLocked = false;
            hasPrevPaintPos = false;
            hasEmaStepD = false;
            dabMicroGlaze15 = 32768u;
            dab0Partial = false;
            lastIsPickupOnly = false;
            pickupAdvancedThisDab = false;
            pendingPickupValid = false;
            pendingPickupHasExactCenter = false;
            pendingPickupHasExactDiam = false;
            pendingPickupSumA = pendingPickupSumR = pendingPickupSumG = pendingPickupSumB = 0u;
            pendingPickupCount = 0u;
            prevDabH = 0;
            prevDabDiam = 4.0;
            lastSampledY = -999999;
            dabSumA = dabSumR = dabSumG = dabSumB = 0u;
            dabCount = 0u;
            cadence.Reset();
            overlap.Reset();
            paintAmtFilter.Reset();
            alphaAmtFilter.Reset();
            smoother.Reset();
            lookahead.Reset();
            exact.Reset();
        } else if (!hasExplicitDabHook) {
            // Legacy fallback only when HookPrepareWetMix is unavailable:
            const bool sameDabRow = (y == lastY + 1) || (y == lastY && x0 > lastX1);
            if (!sameDabRow) {
                CommitPendingDab();
            }
        } else if (dabHasBox && isPickupOnly != lastIsPickupOnly) {
            CommitPendingDab();
        }
        useSelfOverlapGating = selfOverlapGating;
        if (!isPickupOnly && pendingPickupValid) {
            pendingPickupValid = false;
            AdvanceTrackedDab(
                pendingPickupMinX, pendingPickupMaxX, pendingPickupMinY, pendingPickupMaxY,
                pendingPickupHasExactCenter, pendingPickupCx, pendingPickupCy,
                pendingPickupHasExactDiam, pendingPickupDiam,
                pendingPickupSumA, pendingPickupSumR, pendingPickupSumG, pendingPickupSumB, pendingPickupCount,
                st, ext, isWatercolorTool, mode,
                fgR16, fgG16, fgB16,
                pressure, maxAlpha, paintAmt15, alphaAmt15,
                /*isPickupConsumption=*/true);
            pickupAdvancedThisDab = true;
        }
        if (!dabHasBox) {
            dabMinX = x0; dabMaxX = x1;
            dabMinY = y;  dabMaxY = y;
            dabHasBox = true;
            dabHasExactCenter = hasExactCenter;
            dabExactCx = exactCx;
            dabExactCy = exactCy;
            dabHasExactDiam = hasExactDiam;
            dabExactDiam = exactDiam;
            // Lock zero-lag predictive display color & Micro-Glaze per-dab alpha ONCE on Row 0 of this dab
            // so every row and 256px tile chunk shares identical RGB/A/coverage with zero tile seams!
            dabMicroGlaze15 = 32768u;
            if (!isPickupOnly) {
                const double curDiam = hasExactDiam
                    ? (std::max)(4.0, exactDiam)
                    : (std::max)(4.0, prevDabDiam);
                const double curCx = hasExactCenter ? exactCx : (0.5 * (double(x0) + double(x1 + 1)));
                const double curCy = hasExactCenter ? exactCy : (double(y) + 0.5 * double(prevDabH > 0 ? prevDabH : 4));
                bool applyMg = false;
                double initSpD = 0.0;
                const float mixSoft = GetActiveMixSoftness01Fast(&applyMg, &initSpD);
                if (applyMg && mixSoft >= 0.0f) {
                    if (hasPrevPaintPos) {
                        const double stepD = std::hypot(curCx - prevPaintCx, curCy - prevPaintCy) / curDiam;
                        const double effStepD = (stepD >= 0.45)
                            ? stepD
                            : (hasEmaStepD ? (0.5 * emaStepD + 0.5 * stepD) : stepD);
                        emaStepD = effStepD;
                        hasEmaStepD = (stepD < 0.45);
                        dabMicroGlaze15 = ComputeColorMixMicroGlazeScaleQ15(mixSoft, effStepD, inkDensity01);
                    } else {
                        // Seed Dab 0 directly with the stroke's effective spacing Micro-Glaze alpha
                        // (matches bristle-carry model; eliminates the 1.0 -> a_sol solid start-circle cliff!).
                        const double stepD0 = (initSpD > 1e-4) ? initSpD : ComputeColorMixDefocusSpacingD(mixSoft);
                        emaStepD = stepD0;
                        hasEmaStepD = (stepD0 < 0.45);
                        dabMicroGlaze15 = ComputeColorMixMicroGlazeScaleQ15(mixSoft, stepD0, inkDensity01);
                    }
                } else {
                    hasEmaStepD = false;
                }
                prevPaintCx = curCx;
                prevPaintCy = curCy;
                hasPrevPaintPos = true;

                if (exact.valid) {
                    if (pickupAdvancedThisDab) {
                        dabDispR16 = exact.paintR16;
                        dabDispG16 = exact.paintG16;
                        dabDispB16 = exact.paintB16;
                        dabDispA15 = exact.paintAlpha15;
                    } else {
                        const float curOvW = useSelfOverlapGating
                            ? overlap.PeekOverlapWeight(curCx, curCy, curDiam)
                            : 0.0f;
                        const double curCadD = ResolveCadenceD(ext, curDiam, curOvW);
                        const double distD = cadence.UnclampedDistanceD(curCx, curCy, curDiam);
                        EvalColorMixPredictiveColor(
                            smoother, distD, curCadD, exact, lookahead,
                            dabDispR16, dabDispG16, dabDispB16, dabDispA15);
                    }
                    dabDispLocked = true;
                } else {
                    dabDispLocked = false;
                }
            } else {
                dabDispLocked = false;
            }
        } else {
            if (x0 < dabMinX) dabMinX = x0;
            if (x1 > dabMaxX) dabMaxX = x1;
            if (y  < dabMinY) dabMinY = y;
            if (y  > dabMaxY) dabMaxY = y;
        }
        lastFgR16 = fgR16; lastFgG16 = fgG16; lastFgB16 = fgB16;
        lastPressure = pressure;
        lastMaxAlpha = maxAlpha;
        lastPaintAmt15 = paintAmt15;
        lastAlphaAmt15 = alphaAmt15;
        lastIsPickupOnly = isPickupOnly;
        lastIsWcTool = isWatercolorTool;
        lastSt = st;
        lastExt = ext;
        lastY = y;
        lastX1 = x1;
    }

    void AccumRowSample(int32_t y, uint64_t rowSumA, uint64_t rowSumR, uint64_t rowSumG, uint64_t rowSumB, uint32_t rowCnt,
                        const ColorMixBrushStateV2& st, const ColorMixBrushStateExtV3& ext,
                        bool isWatercolorTool, PaintMode mode,
                        uint16_t fgR16, uint16_t fgG16, uint16_t fgB16,
                        float pressure, float maxAlpha, uint32_t paintAmt15 = 0xFFFFFFFFu,
                        bool allowProgressiveDab0 = true, uint32_t alphaAmt15 = 0xFFFFFFFFu) noexcept {
        if (rowCnt > 0u) lastSampledY = y;
        dabSumA  += rowSumA;
        dabSumR  += rowSumR;
        dabSumG  += rowSumG;
        dabSumB  += rowSumB;
        dabCount += rowCnt;
        // Only run row-by-row progressive Dab-0 preview when explicit dab-boundary hook is absent;
        // with HookPrepareWetMix active, NEVER mutate paintRGB mid-dab across 256px tile seams!
        if (allowProgressiveDab0 && (!exact.valid || dab0Partial) && dabCount > 0u) {
            exact.Reset();
            const ColorMixTipStepConfig cfg = MakeStepCfg(st, ext, isWatercolorTool, pressure, maxAlpha);
            exact.AdvanceFromSamplerDelta16(
                fgR16, fgG16, fgB16,
                dabSumA, dabSumR, dabSumG, dabSumB, dabCount,
                mode, ResolveBlending01(st, paintAmt15), ResolveDilution01(st, ext, alphaAmt15), GetColorMixPersistence01(st), 1.0f, cfg);
            dab0Partial = true;
        }
    }

    // Immediate Dab-0 underlay seeding when CSP skips Pass A (colorPickupOnly) before Dab 0
    // (e.g. Color Stretch == 0% or Amount of Paint == 100%). Runs ONCE on Row 0 of Dab 0 BEFORE
    // painting a single pixel so Dab 0 immediately renders exact modulated bristle-carry paint color
    // uniformly across every row & 256px tile — zero bright pure-FG circular start cap!
    void SeedDab0FromUnderlay(
        int32_t minX, int32_t maxX, int32_t minY, int32_t maxY,
        bool hasExactCenter, double cx, double cy, bool hasExactDiam, double diam,
        uint64_t sumA, uint64_t sumR, uint64_t sumG, uint64_t sumB, uint32_t cnt,
        const ColorMixBrushStateV2& st, const ColorMixBrushStateExtV3& ext,
        bool isWatercolorTool, PaintMode mode,
        uint16_t fgR16, uint16_t fgG16, uint16_t fgB16,
        float pressure, float maxAlpha, uint32_t paintAmt15, uint32_t alphaAmt15) noexcept
    {
        if (exact.valid || cnt == 0u) return;
        AdvanceTrackedDab(
            minX, maxX, minY, maxY,
            hasExactCenter, cx, cy, hasExactDiam, diam,
            sumA, sumR, sumG, sumB, cnt,
            st, ext, isWatercolorTool, mode,
            fgR16, fgG16, fgB16,
            pressure, maxAlpha, paintAmt15, alphaAmt15,
            /*isPickupConsumption=*/true);
        if (exact.valid) {
            dabDispR16 = exact.paintR16;
            dabDispG16 = exact.paintG16;
            dabDispB16 = exact.paintB16;
            dabDispA15 = exact.paintAlpha15;
            dabDispLocked = true;
            pickupAdvancedThisDab = true;
        }
    }
};

struct DabColorMixStateCache {
    void*               ctx = nullptr;
    ColorMixBrushStateV2    st{};
    ColorMixBrushStateExtV3 ext{};
};

thread_local CpuColorMixExactDabTracker gCpuM2Tracker{};
thread_local CpuColorMixExactDabTracker gCpuCircleM2Tracker{};
thread_local DabColorMixStateCache      gDabStateCache{};

// ============================================================================
// ColorMix Contour Defocus Circle-Tip Hooks (SetStrokeConfig & FlatCircleSetHardness)
// ============================================================================
void ApplyColorMixDefocusToMaskObj(void* maskObj, uint32_t defocusPct) noexcept {
    if (!maskObj || defocusPct == 0u) return;
    int32_t dim = 0;
    int32_t mode = 0;
    if (!SafeRead(maskObj, 0x10u, dim) || dim <= 0 || dim > 4096) return;
    if (!SafeRead(maskObj, 0x20u, mode)) return;
    __try {
        if (mode == 0) {
            uint16_t* lut16 = SafeLoadOr<uint16_t*>(maskObj, 0x08u, nullptr);
            if (lut16 && NativeReadable(lut16, size_t(dim) * size_t(dim) * sizeof(uint16_t))) {
                FillColorMixSoftCircleLut16(lut16, dim, defocusPct);
            }
        } else {
            uint32_t* lut32 = SafeLoadOr<uint32_t*>(maskObj, 0x28u, nullptr);
            if (lut32 && NativeReadable(lut32, size_t(dim) * size_t(dim) * sizeof(uint32_t))) {
                FillColorMixSoftCircleLut32(lut32, dim, defocusPct);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

void HookSetStrokeConfig(
    void* ctx, double hardness, int32_t a3, int32_t a4,
    uint64_t a5, uint64_t a6, uint64_t a7, uint64_t a8,
    uint64_t a9, uint64_t a10, uint64_t a11, uint64_t a12)
{
    if (!gOrigSetStrokeConfig) return;
    if (!gEnabled.load(std::memory_order_relaxed) ||
        !gActiveDefocusEnabled.load(std::memory_order_acquire) || !ctx) {
        gOrigSetStrokeConfig(ctx, hardness, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12);
        return;
    }
    const uint32_t pct = (std::min)(100u, gActiveDefocusPct.load(std::memory_order_acquire));
    const double synthH = EncodeColorMixSyntheticHardness(pct);
    void* maskObj = SafeLoadOr<void*>(ctx, 0x08u, nullptr);
    double prevH = -1.0;
    int32_t prevMode = -1;
    if (maskObj) {
        SafeRead(maskObj, 0x18u, prevH);
        SafeRead(maskObj, 0x20u, prevMode);
    }
    gOrigSetStrokeConfig(ctx, synthH, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12);
    if (pct > 0u) {
        maskObj = SafeLoadOr<void*>(ctx, 0x08u, nullptr);
        if (maskObj) {
            const int32_t curMode = SafeLoadOr<int32_t>(maskObj, 0x20u, 0);
            if (std::fabs(prevH - synthH) > 1e-8 || prevMode != curMode) {
                ApplyColorMixDefocusToMaskObj(maskObj, pct);
            }
        }
    }
}

void HookFlatCircleSetHardness(void* ctx, double hardness, int32_t a3, int32_t a4) {
    if (!gOrigFlatCircleSetHardness) return;
    if (!gEnabled.load(std::memory_order_relaxed) ||
        !gActiveDefocusEnabled.load(std::memory_order_acquire) || !ctx) {
        gOrigFlatCircleSetHardness(ctx, hardness, a3, a4);
        return;
    }
    const uint32_t pct = (std::min)(100u, gActiveDefocusPct.load(std::memory_order_acquire));
    const double synthH = EncodeColorMixSyntheticHardness(pct);
    void* maskObj = SafeLoadOr<void*>(ctx, 0x08u, nullptr);
    double prevH = -1.0;
    int32_t prevMode = -1;
    if (maskObj) {
        SafeRead(maskObj, 0x18u, prevH);
        SafeRead(maskObj, 0x20u, prevMode);
    }
    gOrigFlatCircleSetHardness(ctx, synthH, a3, a4);
    if (pct > 0u) {
        maskObj = SafeLoadOr<void*>(ctx, 0x08u, nullptr);
        if (maskObj) {
            const int32_t curMode = SafeLoadOr<int32_t>(maskObj, 0x20u, 0);
            if (std::fabs(prevH - synthH) > 1e-8 || prevMode != curMode) {
                ApplyColorMixDefocusToMaskObj(maskObj, pct);
            }
        }
    }
}

// Auto-densified Contour Defocus spacing hook on BuildBrushProp (dynamically resolved 1-of-1, 0 hardcoded RVAs).
// Strictly gated on: Vivid/Deep active (gActiveMode != 0) AND "轮廓散焦" checked (kDefocusFlagEnabled)
// AND (!isMaterialTip || applyToMaterial), primary tip only ((a6 & 0x10000000) == 0).
// Native 硬度 (轮廓散焦 unchecked) and Normal mode pass through 100% untouched; never mutates .sut!
void HookBuildBrushProp(
    NativeShared* outBrushPropSp, NativeShared* propMapSp, NativeShared* subToolSp, double a4,
    uint64_t a5, uint64_t a6, uint64_t a7, uint64_t a8, uint64_t a9, uint64_t a10)
{
    if (!gOrigBuildBrushProp) return;
    gOrigBuildBrushProp(outBrushPropSp, propMapSp, subToolSp, a4, a5, a6, a7, a8, a9, a10);
    if (!gEnabled.load(std::memory_order_relaxed) ||
        !outBrushPropSp || !outBrushPropSp->object ||
        !gBrushPropIntervalFracOff || !gBrushPropIntervalTypeOff) {
        return;
    }
    // Skip Dual Brush secondary tip calls (bit 28 = 0x10000000 adds 0xc350 to property IDs)
    if ((static_cast<uint32_t>(a6) & 0x10000000u) != 0u) {
        return;
    }
    void* prop = outBrushPropSp->object;
    int32_t intervalType = -1;
    double  intervalFrac = 0.0;
    double  hardness01   = 1.0;
    if (!SafeRead(prop, gBrushPropIntervalTypeOff, intervalType) ||
        !SafeRead(prop, gBrushPropIntervalFracOff, intervalFrac)) {
        return;
    }
    if (gBrushPropHardnessOff) {
        double h = 1.0;
        if (SafeRead(prop, gBrushPropHardnessOff, h) && std::isfinite(h) && h >= 0.0 && h <= 1.0) {
            hardness01 = h;
        }
    }
    const bool defOn    = gDefocusNonEmpty.load(std::memory_order_acquire) &&
                          gActiveDefocusEnabled.load(std::memory_order_acquire);
    const bool applyMat = defOn && gActiveDefocusApplyMat.load(std::memory_order_acquire);
    const bool isMatTip = gActiveIsMaterialTip.load(std::memory_order_acquire);
    ColorMixDefocusStateV1 ds{};
    if (defOn)    ds.flags |= kDefocusFlagEnabled;
    if (applyMat) ds.flags |= kDefocusFlagApplyToMaterial;
    if (isMatTip) ds.flags |= kDefocusFlagIsMaterialTip;
    ds.defocusPct = defOn ? (std::min)(100u, gActiveDefocusPct.load(std::memory_order_acquire)) : 0u;

    const bool vividOrDeep = (gActiveMode.load(std::memory_order_acquire) != 0u);
    ColorMixDefocusStateV1 evalDs = vividOrDeep ? ds : ColorMixDefocusStateV1{};
    bool wantOverride = false;
    double newFrac = intervalFrac;
    const double effSpD = ComputeColorMixEffectiveStrokeSpacingD(
        intervalType, intervalFrac, hardness01, evalDs, wantOverride, newFrac);
    if (effSpD > 1e-4 && effSpD <= 1.0) {
        uint32_t q15 = static_cast<uint32_t>(effSpD * 32768.0 + 0.5);
        if (q15 < 1u) q15 = 1u;
        if (q15 > 32768u) q15 = 32768u;
        gActiveEffectiveSpacingQ15.store(q15, std::memory_order_release);
    }
    if (vividOrDeep && wantOverride && newFrac > 1e-4 && newFrac <= 1.0) {
        SafeWrite<int32_t>(prop, gBrushPropIntervalTypeOff, 0); // Fixed interval mode
        SafeWrite<double>(prop, gBrushPropIntervalFracOff, newFrac);
        // When switching from Auto (Wide/Normal/Narrow -> 1..3) to Fixed(0), CSP skipped 0x0411
        // effector init; set [effector + 8] = 1 so CSP's stroke interpolator takes its identity fast-path!
        if (intervalType != 0 && gBrushPropIntervalEffOff) {
            SafeWrite<uint32_t>(prop, gBrushPropIntervalEffOff + 8u, 1u);
        }
    }
}

uint64_t HookSetDabParams(
    void* runner, uint64_t a2, uint64_t a3, uint64_t a4,
    uint64_t a5, uint64_t a6, uint64_t a7, uint64_t a8,
    uint64_t a9, uint64_t a10, uint64_t a11, uint64_t a12)
{
    if (!gOrigSetDabParams) return 0u;
    const uint64_t ret = gOrigSetDabParams(runner, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12);
    // 1-ns fast path when inactive or on native 叠色 — zero overhead on regular brushes!
    if (gEnabled.load(std::memory_order_relaxed) &&
        gActiveMode.load(std::memory_order_acquire) != 0u &&
        runner && gExecDabWetM1Off && gExecDabWetM2Off) {
        if (SafeLoadOr<int32_t>(runner, gExecDabWetM1Off, 1) == 0 &&
            SafeLoadOr<int32_t>(runner, gExecDabWetM2Off, 0) != 0) {
            const bool useDual = (SafeLoadOr<int32_t>(runner, 0x220u, 0) != 0);
            void* ctx = SafeLoadOr<void*>(runner, useDual ? 0x18u : 0x08u, nullptr);
            if (ctx) {
                // NOTE: On WetM2 (0x0438 == 2 叠色), CSP/UDM BuildBrushProp skips loading 0x043b/0x043c
                // (CSP 0x2d4131d / UDM 0x228695d), leaving runner+0x1c0 hardcoded to 1.0! Always keep
                // alphaAmt15 = 0xFFFFFFFFu so GPU & CPU use the real 0x043b Dilution from QueryBrushStateV3.
                constexpr uint32_t alphaAmt15 = 0xFFFFFFFFu;
                uint32_t linearPaintAmt15 = 0xFFFFFFFFu;
                if (gActiveHasMixColor.load(std::memory_order_relaxed)) {
                    double paint01 = -1.0;
                    if (SafeRead(runner, 0x1b8u, paint01) && std::isfinite(paint01) &&
                        paint01 >= 0.0 && paint01 <= 1.001) {
                        linearPaintAmt15 = static_cast<uint32_t>(
                            Clamp01(static_cast<float>(paint01)) * 32768.0f + 0.5f);
                    }
                }
                SafeWrite<uint32_t>(ctx, CtxOff(0x280), PackWetM2LiveParams280(alphaAmt15, linearPaintAmt15));
            }
        }
    }
    return ret;
}

void HookPrepareWetMix(void* ctx) {
    if (!gOrigPrepareWetMix) return;
    gOrigPrepareWetMix(ctx);
    // 1-ns fast exit on native 叠色 (gActiveMode == 0) — ZERO overhead!
    if (!gEnabled.load(std::memory_order_relaxed) ||
        gActiveMode.load(std::memory_order_acquire) == 0u || !ctx) {
        gDabStateCache.ctx = nullptr;
        return;
    }
    // Only track WetM2 (0x0438 = 2 叠色) RGBA canvas strokes; skip WetM3/WetM1 & monochrome preview strips!
    if (SafeLoadOr<int32_t>(ctx, CtxOff(0x268), 0) == 0 ||
        SafeLoadOr<int32_t>(ctx, CtxOff(0x274), 1) != 0 ||
        SafeLoadOr<int32_t>(ctx, CtxOff(0x270), 0) == 0) {
        gDabStateCache.ctx = nullptr;
        return;
    }
    void* underlayReader = SafeLoadOr<void*>(ctx, 0x140u, nullptr);
    if (!underlayReader || (SafeLoadOr<int32_t>(underlayReader, 0x80u, 0) & 0x20) == 0) {
        gDabStateCache.ctx = nullptr;
        return;
    }
    gCpuCircleM2Tracker.OnPrepareWetMix(ctx);
    gCpuM2Tracker.OnPrepareWetMix(ctx);
    ColorMixBrushStateV2 st{};
    if (QueryBrushStateV2(&st) && st.paintMode != 0u) {
        gDabStateCache.ctx = ctx;
        gDabStateCache.st  = st;
        gDabStateCache.ext = ColorMixBrushStateExtV3{};
        QueryBrushStateV3(&gDabStateCache.ext);
    } else {
        gDabStateCache.ctx = nullptr;
    }
}

// Safe multi-tile WetM2 canvas sampler shared by CPU HookMixMode2 (image-tip fallback)
// and HookCircleRowDispatch (ALL circle/ellipse brushes!).
//   - seekStAlphaAtX0=true  for HookCircleRowDispatch (CircleRowDispatch has NOT sought 0x148 yet!)
//   - seekStAlphaAtX0=false for HookMixMode2 (caller already positioned 0x148 at x0,y)
//   - strokeSampleW15=0..32768: C1-smooth geometric overlap weight (0 = underlayOnly fast-path,
//     skips stAlpha/stColor AccessorMoveTo calls; 1..32767 = smooth transition; 32768 = full self-overlap!)
//   - Uses exact Riemann area weight w per sampled pixel so 1px AA fringe spans never
//     outweigh 200px solid core spans on soft circle brushes!
void SampleWetM2RowSafe(
    void* ctx, int32_t x0, int32_t x1, int32_t y,
    bool seekStAlphaAtX0, bool restoreCallerReaders, uint32_t strokeSampleW15,
    uint64_t& rowSumA, uint64_t& rowSumR, uint64_t& rowSumG, uint64_t& rowSumB, uint32_t& rowCnt) noexcept
{
    rowSumA = rowSumR = rowSumG = rowSumB = 0u;
    rowCnt = 0u;
    const int32_t spanLen = x1 - x0 + 1;
    if (!ctx || spanLen <= 0) return;

    const bool underlayOnly = (strokeSampleW15 == 0u);
    void* underlayReader   = SafeLoadOr<void*>(ctx, 0x140u, nullptr);
    void* stAlphaReader    = underlayOnly ? nullptr : SafeLoadOr<void*>(ctx, 0x148u, nullptr);
    void* stColorReader    = underlayOnly ? nullptr : SafeLoadOr<void*>(ctx, 0x150u, nullptr);
    const bool priorCopy   = !underlayOnly && (SafeLoadOr<int32_t>(ctx, CtxOff(0x2a0), 0) != 0);
    void* priorAlphaReader = priorCopy ? SafeLoadOr<void*>(ctx, 0xf0u, nullptr)  : nullptr;
    void* priorColorReader = priorCopy ? SafeLoadOr<void*>(ctx, 0x120u, nullptr) : nullptr;
    const bool hasRgbaUnderlay = underlayReader && ((SafeLoadOr<int32_t>(underlayReader, 0x80u, 0) & 0x20) != 0);

    bool movedStAlpha    = false;
    bool movedPriorAlpha = false;
    const int32_t step = (spanLen > 16) ? (spanLen / 16) : 1;

    __try {
        int32_t curX = x0;
        for (int iter = 0; curX <= x1 && iter < 64; ++iter) {
            if (gAccessorMoveTo) {
                if (hasRgbaUnderlay) gAccessorMoveTo(underlayReader, curX, y);
                if (stAlphaReader && (seekStAlphaAtX0 || curX != x0)) {
                    gAccessorMoveTo(stAlphaReader, curX, y);
                    movedStAlpha = true;
                }
                if (stColorReader) gAccessorMoveTo(stColorReader, curX, y);
                if (priorAlphaReader && (seekStAlphaAtX0 || curX != x0)) {
                    gAccessorMoveTo(priorAlphaReader, curX, y);
                    movedPriorAlpha = true;
                }
                if (priorColorReader) gAccessorMoveTo(priorColorReader, curX, y);
            }

            int32_t chunkEnd = x1 + 1;

            const uint8_t* uAPtr = nullptr;
            const uint8_t* uCPtr = nullptr;
            if (hasRgbaUnderlay) {
                const auto* up = CBytes(underlayReader);
                const auto* uc = up + 0x38u;
                const int32_t uL = SafeLoadOr<int32_t>(uc, 0x38u, 0);
                const int32_t uR = SafeLoadOr<int32_t>(uc, 0x40u, 0);
                const int32_t uAS = SafeLoadOr<int32_t>(uc, 0x64u, 0);
                const int32_t uCS = SafeLoadOr<int32_t>(uc, 0x5cu, 0);
                if (curX >= uL && uR > curX) {
                    chunkEnd = (std::min)(chunkEnd, uR);
                    if (uAS == 1 && uCS == 4) {
                        uAPtr = SafeLoadOr<const uint8_t*>(up, 0x58u, nullptr);
                        uCPtr = SafeLoadOr<const uint8_t*>(up, 0x60u, nullptr);
                    }
                }
            }

            const uint16_t* stAPtr = nullptr;
            const uint16_t* stCPtr = nullptr;
            if (stAlphaReader && stColorReader) {
                const auto* ap = CBytes(stAlphaReader);
                const auto* ac = ap + 0x38u;
                const auto* cp = CBytes(stColorReader);
                const auto* cc = cp + 0x38u;
                const int32_t aL = SafeLoadOr<int32_t>(ac, 0x38u, 0);
                const int32_t aR = SafeLoadOr<int32_t>(ac, 0x40u, 0);
                const int32_t cL = SafeLoadOr<int32_t>(cc, 0x38u, 0);
                const int32_t cR = SafeLoadOr<int32_t>(cc, 0x40u, 0);
                if (curX >= aL && aR > curX) chunkEnd = (std::min)(chunkEnd, aR);
                if (curX >= cL && cR > curX) chunkEnd = (std::min)(chunkEnd, cR);
                if (SafeLoadOr<int32_t>(ac, 0x64u, 0) == 2 && SafeLoadOr<int32_t>(cc, 0x5cu, 0) == 8 &&
                    curX >= aL && aR > curX && curX >= cL && cR > curX) {
                    stAPtr = SafeLoadOr<const uint16_t*>(ap, 0x58u, nullptr);
                    stCPtr = SafeLoadOr<const uint16_t*>(cp, 0x60u, nullptr);
                }
            }

            const uint16_t* prAPtr = nullptr;
            const uint16_t* prCPtr = nullptr;
            if (priorAlphaReader && priorColorReader) {
                const auto* pap = CBytes(priorAlphaReader);
                const auto* pac = pap + 0x38u;
                const auto* pcp = CBytes(priorColorReader);
                const auto* pcc = pcp + 0x38u;
                const int32_t paL = SafeLoadOr<int32_t>(pac, 0x38u, 0);
                const int32_t paR = SafeLoadOr<int32_t>(pac, 0x40u, 0);
                const int32_t pcL = SafeLoadOr<int32_t>(pcc, 0x38u, 0);
                const int32_t pcR = SafeLoadOr<int32_t>(pcc, 0x40u, 0);
                if (curX >= paL && paR > curX) chunkEnd = (std::min)(chunkEnd, paR);
                if (curX >= pcL && pcR > curX) chunkEnd = (std::min)(chunkEnd, pcR);
                if (SafeLoadOr<int32_t>(pac, 0x64u, 0) == 2 && SafeLoadOr<int32_t>(pcc, 0x5cu, 0) == 8 &&
                    curX >= paL && paR > curX && curX >= pcL && pcR > curX) {
                    prAPtr = SafeLoadOr<const uint16_t*>(pap, 0x58u, nullptr);
                    prCPtr = SafeLoadOr<const uint16_t*>(pcp, 0x60u, nullptr);
                }
            }

            const int32_t chunkLen = chunkEnd - curX;
            if (chunkLen <= 0) break;

            if (uAPtr || stAPtr || prAPtr) {
                for (int32_t i = 0; i < chunkLen; i += step) {
                    const uint32_t w = static_cast<uint32_t>((i + step <= chunkLen) ? step : (chunkLen - i));
                    uint32_t stA = stAPtr ? stAPtr[i] : 0u;
                    const uint16_t* activeCPtr = stCPtr;
                    if (stA == 0u && prAPtr && prCPtr) {
                        stA = prAPtr[i];
                        activeCPtr = prCPtr;
                    }
                    if (stA != 0u && strokeSampleW15 < 32768u) {
                        stA = (stA * strokeSampleW15 + 16384u) >> 15;
                    }
                    const uint32_t u8A = uAPtr ? uAPtr[i] : 0u;
                    uint32_t cA = 0u, cR = 0u, cG = 0u, cB = 0u;
                    if (stA == 0u) {
                        if (u8A != 0u && uCPtr) {
                            cA = u8A * 257u;
                            const size_t ui = size_t(i) * 4u;
                            cB = uint32_t(uCPtr[ui + 0u]) * 257u;
                            cG = uint32_t(uCPtr[ui + 1u]) * 257u;
                            cR = uint32_t(uCPtr[ui + 2u]) * 257u;
                        }
                    } else if (stA >= 32768u || u8A == 0u || !uCPtr) {
                        cA = (std::min)(65535u, (stA * 65535u) >> 15);
                        if (activeCPtr) {
                            const size_t si = size_t(i) * 4u;
                            cB = activeCPtr[si + 0u];
                            cG = activeCPtr[si + 1u];
                            cR = activeCPtr[si + 2u];
                        }
                    } else if (activeCPtr) {
                        const uint32_t wS = (stA * 65535u) >> 15;
                        const uint32_t wU = ((32768u * 257u - stA * 257u) * u8A) >> 15;
                        const uint32_t tot = wS + wU;
                        cA = (std::min)(65535u, tot);
                        if (tot > 0u) {
                            const size_t si = size_t(i) * 4u;
                            const size_t ui = size_t(i) * 4u;
                            cB = static_cast<uint32_t>((uint64_t(activeCPtr[si + 0u]) * wS + uint64_t(uCPtr[ui + 0u]) * 257u * wU) / tot);
                            cG = static_cast<uint32_t>((uint64_t(activeCPtr[si + 1u]) * wS + uint64_t(uCPtr[ui + 1u]) * 257u * wU) / tot);
                            cR = static_cast<uint32_t>((uint64_t(activeCPtr[si + 2u]) * wS + uint64_t(uCPtr[ui + 2u]) * 257u * wU) / tot);
                        }
                    }
                    rowCnt += w;
                    if (cA != 0u) {
                        const uint64_t aW = uint64_t(cA) * uint64_t(w);
                        rowSumA += aW;
                        rowSumR += uint64_t(cR) * aW;
                        rowSumG += uint64_t(cG) * aW;
                        rowSumB += uint64_t(cB) * aW;
                    }
                }
            } else {
                // Blank unallocated tile (e.g. underlayOnly on empty canvas): still count span pixels
                // with cA==0 so CommitPendingDab registers pure aAvg==0 cleanly!
                rowCnt += static_cast<uint32_t>(chunkLen);
            }

            if (!gAccessorMoveTo) break;
            curX = chunkEnd;
        }
        if (gAccessorMoveTo && restoreCallerReaders) {
            if (movedStAlpha && stAlphaReader)       gAccessorMoveTo(stAlphaReader, x0, y);
            if (movedPriorAlpha && priorAlphaReader) gAccessorMoveTo(priorAlphaReader, x0, y);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        rowCnt = 0u;
    }
}

// Fast 7-chord underlay-only disk pre-sampler invoked ONCE on Row 0 of Dab 0 when CSP skips
// Pass A (colorPickupOnly). Touches ONLY underlayReader (strokeSampleW15==0) and restores
// underlayReader to (restoreX0, restoreY) afterward so caller reader state stays 100% intact.
void PreSampleDab0UnderlaySafe(
    void* ctx, double cx, double cy, double rad, int32_t restoreX0, int32_t restoreY,
    uint64_t& sumA, uint64_t& sumR, uint64_t& sumG, uint64_t& sumB, uint32_t& totalCnt) noexcept
{
    sumA = sumR = sumG = sumB = 0u;
    totalCnt = 0u;
    if (!ctx || !gAccessorMoveTo || !std::isfinite(cx) || !std::isfinite(cy) || !std::isfinite(rad)) return;
    const double r = (std::max)(1.0, (std::min)(4096.0, rad));
    static constexpr double kOffsets[7] = { -0.82, -0.55, -0.27, 0.0, 0.27, 0.55, 0.82 };
    int32_t lastSy = -9999999;
    for (double f : kOffsets) {
        const int32_t sy = static_cast<int32_t>(std::lround(cy + f * r));
        if (sy == lastSy) continue;
        lastSy = sy;
        const double hw = r * std::sqrt((std::max)(0.0, 1.0 - f * f));
        const int32_t sx0 = static_cast<int32_t>(std::floor(cx - hw));
        const int32_t sx1 = static_cast<int32_t>(std::ceil(cx + hw));
        if (sx1 < sx0) continue;
        uint64_t rA = 0u, rR = 0u, rG = 0u, rB = 0u;
        uint32_t rC = 0u;
        SampleWetM2RowSafe(ctx, sx0, sx1, sy, /*seekStAlphaAtX0=*/false, /*restoreCallerReaders=*/false,
                           /*strokeSampleW15=*/0u, rA, rR, rG, rB, rC);
        sumA += rA; sumR += rR; sumG += rG; sumB += rB; totalCnt += rC;
    }
    void* underlayReader = SafeLoadOr<void*>(ctx, 0x140u, nullptr);
    if (underlayReader) {
        __try {
            gAccessorMoveTo(underlayReader, restoreX0, restoreY);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
}

void HookMixMode2(void* ctx, int32_t x0, int32_t x1, int32_t y) {
    if (!gOrigMixMode2) return;
    const int32_t spanLen = x1 - x0 + 1;
    // 1-ns fast exit on native 叠色 (gActiveMode == 0) — ZERO overhead!
    if (!gEnabled.load(std::memory_order_relaxed) ||
        gActiveMode.load(std::memory_order_acquire) == 0u || !ctx || spanLen <= 0) {
        gOrigMixMode2(ctx, x0, x1, y);
        return;
    }
    // Skip non-RGBA preview strips (e.g. monochrome Sub Tool / Tool Property preview canvas)
    void* underlayReader = SafeLoadOr<void*>(ctx, 0x140u, nullptr);
    if (!underlayReader || (SafeLoadOr<int32_t>(underlayReader, 0x80u, 0) & 0x20) == 0) {
        gOrigMixMode2(ctx, x0, x1, y);
        return;
    }
    void* alphaReader = SafeLoadOr<void*>(ctx, 0x148u, nullptr);
    void* colorReader = SafeLoadOr<void*>(ctx, 0x150u, nullptr);
    void* alphaImg    = alphaReader ? SafeLoadOr<void*>(alphaReader, 8u, nullptr) : nullptr;
    void* colorImg    = colorReader ? SafeLoadOr<void*>(colorReader, 8u, nullptr) : nullptr;
    void* underlayImg = SafeLoadOr<void*>(underlayReader, 8u, nullptr);
    ColorMixBrushStateV2 st{};
    ColorMixBrushStateExtV3 ext{};
    if (gDabStateCache.ctx == ctx && gDabStateCache.st.paintMode != 0u) {
        st  = gDabStateCache.st;
        ext = gDabStateCache.ext;
    } else {
        if (!QueryBrushStateV2(&st) || st.paintMode == 0u) {
            gOrigMixMode2(ctx, x0, x1, y);
            return;
        }
        QueryBrushStateV3(&ext);
    }
    const PaintMode mode = SanitizePaintMode(st.paintMode);
    const bool isPickupOnly = (SafeLoadOr<int32_t>(ctx, CtxOff(0x26c), 0) != 0);

    const size_t offR8 = CtxOff(0x24c);
    const size_t offG8 = CtxOff(0x250);
    const size_t offB8 = CtxOff(0x254);
    uint32_t origR8 = 0u, origG8 = 0u, origB8 = 0u;
    if (!isPickupOnly) {
        origR8 = SafeLoadOr<uint32_t>(ctx, offR8, 256u);
        origG8 = SafeLoadOr<uint32_t>(ctx, offG8, 256u);
        origB8 = SafeLoadOr<uint32_t>(ctx, offB8, 256u);
        if (origR8 > 255u || origG8 > 255u || origB8 > 255u) {
            gOrigMixMode2(ctx, x0, x1, y);
            return;
        }
    }

    const uint32_t inkDens15   = SafeLoadOr<uint32_t>(ctx, CtxOff(0x1e4), 32768u);
    const uint32_t targetA15   = SafeLoadOr<uint32_t>(ctx, CtxOff(0x1e0), 32768u);
    const bool     isMaxMode   = SafeLoadOr<uint32_t>(ctx, CtxOff(0x1dc), 0u) != 0u;
    const float    inkF        = Clamp01(float(inkDens15) * (1.0f / 32768.0f));
    const float    taF         = Clamp01(float(targetA15) * (1.0f / 32768.0f));
    const float    livePress   = isMaxMode ? inkF : Clamp01(inkF * taF);
    const float    maxAlpha    = isMaxMode ? taF : 1.0f;

    const uint16_t pureR16 = static_cast<uint16_t>(origR8 * 257u);
    const uint16_t pureG16 = static_cast<uint16_t>(origG8 * 257u);
    const uint16_t pureB16 = static_cast<uint16_t>(origB8 * 257u);
    const uint32_t curvedPaintAmt15 = (std::min)(32768u, SafeLoadOr<uint32_t>(ctx, CtxOff(0x27c), 32768u));
    const uint32_t raw280           = SafeLoadOr<uint32_t>(ctx, CtxOff(0x280), 0xFFFFu);
    const uint32_t paintAmt15       = UnpackWetM2LinearPaintAmt15(
        raw280, (ext.extFlags & kExtFlagLivePaintAmt) != 0u, curvedPaintAmt15);
    const uint32_t alphaAmt15       = ((ext.extFlags & kExtFlagLiveAlphaAmt) != 0u)
        ? UnpackWetM2AlphaAmt15(raw280)
        : 0xFFFFFFFFu;
    const bool hasDabHook = (gOrigPrepareWetMix != nullptr);

    // Exact dab center from RenderDabImage (ctx+CtxOff(0x1b0/0x1b8), binary-verified on CSP 5.2.1 & UDM 4.0.5)
    double ctxCx = 0.0, ctxCy = 0.0;
    const bool hasExactCenter =
        SafeRead(ctx, CtxOff(0x1b0), ctxCx) && SafeRead(ctx, CtxOff(0x1b8), ctxCy) &&
        std::isfinite(ctxCx) && std::isfinite(ctxCy) &&
        std::fabs(ctxCx) < 1e7 && std::fabs(ctxCy) < 1e7 &&
        std::fabs(ctxCx - 0.5 * (double(x0) + double(x1 + 1))) <= 8192.0 &&
        std::fabs(ctxCy - double(y)) <= 8192.0;

    // MixMode2 (0x0438 = 2 叠色) is our primary ColorMix Vivid/Deep Brush engine -> isWatercolorTool = false (bristle-carry model=0)
    gCpuM2Tracker.BeginRow(ctx, x0, x1, y, st, ext, /*isWatercolorTool=*/false,
                           gCpuWetStrokeSeq.load(std::memory_order_acquire), mode,
                           pureR16, pureG16, pureB16, livePress, maxAlpha, paintAmt15,
                           isPickupOnly, hasDabHook, /*selfOverlapGating=*/true, alphaAmt15,
                           alphaImg, colorImg, underlayImg,
                           hasExactCenter, ctxCx, ctxCy, /*hasExactDiam=*/false, 4.0, inkF);

    if (!isPickupOnly && !gCpuM2Tracker.exact.valid) {
        const double estCx = hasExactCenter ? ctxCx : (0.5 * (double(x0) + double(x1 + 1)));
        const double estCy = hasExactCenter ? ctxCy : double(y);
        const double estR  = (std::max)(2.0, (std::max)(std::fabs(estCy - double(y)), 0.5 * double(spanLen)));
        uint64_t pA = 0u, pR = 0u, pG = 0u, pB = 0u;
        uint32_t pCnt = 0u;
        PreSampleDab0UnderlaySafe(ctx, estCx, estCy, estR, x0, y, pA, pR, pG, pB, pCnt);
        if (pCnt > 0u) {
            gCpuM2Tracker.SeedDab0FromUnderlay(
                x0, x1, y, y, hasExactCenter, estCx, estCy, /*hasExactDiam=*/true, 2.0 * estR,
                pA, pR, pG, pB, pCnt, st, ext, /*isWatercolorTool=*/false, mode,
                pureR16, pureG16, pureB16, livePress, maxAlpha, paintAmt15, alphaAmt15);
        }
    }

    if ((isPickupOnly || !gCpuM2Tracker.pickupAdvancedThisDab) &&
        gCpuM2Tracker.WantRowSample(y, spanLen, 32768u)) {
        uint64_t rowSumA = 0u, rowSumR = 0u, rowSumG = 0u, rowSumB = 0u;
        uint32_t rowCnt = 0u;
        SampleWetM2RowSafe(ctx, x0, x1, y, /*seekStAlphaAtX0=*/false, /*restoreCallerReaders=*/true,
                           /*strokeSampleW15=*/gCpuM2Tracker.StrokeSampleWeightQ15(),
                           rowSumA, rowSumR, rowSumG, rowSumB, rowCnt);

        gCpuM2Tracker.AccumRowSample(y, rowSumA, rowSumR, rowSumG, rowSumB, rowCnt,
                                     st, ext, /*isWatercolorTool=*/false, mode,
                                     pureR16, pureG16, pureB16, livePress, maxAlpha, paintAmt15,
                                     /*allowProgressiveDab0=*/!hasDabHook && !isPickupOnly, alphaAmt15);
    }
    if (isPickupOnly) {
        gOrigMixMode2(ctx, x0, x1, y);
        return;
    }

    const uint16_t paintR16 = gCpuM2Tracker.exact.valid ? gCpuM2Tracker.DisplayR16() : pureR16;
    const uint16_t paintG16 = gCpuM2Tracker.exact.valid ? gCpuM2Tracker.DisplayG16() : pureG16;
    const uint16_t paintB16 = gCpuM2Tracker.exact.valid ? gCpuM2Tracker.DisplayB16() : pureB16;
    const uint32_t newR8 = (uint32_t(paintR16) + 128u) / 257u;
    const uint32_t newG8 = (uint32_t(paintG16) + 128u) / 257u;
    const uint32_t newB8 = (uint32_t(paintB16) + 128u) / 257u;

    const bool hasPrePure = (SafeLoadOr<uint32_t>(ctx, CtxOff(0x22c), 0u) == 1u);
    const size_t offPreR = CtxOff(0x294);
    const size_t offPreG = CtxOff(0x298);
    const size_t offPreB = CtxOff(0x29c);
    uint32_t origPreR = 0, origPreG = 0, origPreB = 0;
    bool patchedPre = false;
    if (hasPrePure) {
        origPreR = SafeLoadOr<uint32_t>(ctx, offPreR, 70000u);
        origPreG = SafeLoadOr<uint32_t>(ctx, offPreG, 70000u);
        origPreB = SafeLoadOr<uint32_t>(ctx, offPreB, 70000u);
        if (origPreR <= 65535u && origPreG <= 65535u && origPreB <= 65535u) {
            SafeWrite<uint32_t>(ctx, offPreR, paintR16);
            SafeWrite<uint32_t>(ctx, offPreG, paintG16);
            SafeWrite<uint32_t>(ctx, offPreB, paintB16);
            patchedPre = true;
        }
    }

    // Bypass CSP Perceptual LMS (0x043f) and native sampA double-blend so pure ColorMix bristle-carry bristle paint deposits cleanly!
    const size_t offPercep = CtxOff(0x1f4);
    int32_t origPercep = 0;
    bool patchedPercep = false;
    if (SafeRead(ctx, offPercep, origPercep) && origPercep == 1) {
        SafeWrite<int32_t>(ctx, offPercep, 0);
        patchedPercep = true;
    }

    const size_t offSampA = CtxOff(0x290);
    uint32_t origSampA = 0u;
    bool patchedSampA = false;
    if (SafeRead(ctx, offSampA, origSampA) && origSampA != 0u && origSampA <= 65535u) {
        SafeWrite<uint32_t>(ctx, offSampA, 0u);
        patchedSampA = true;
    }

    const size_t offMaxMode = CtxOff(0x1dc);
    uint32_t origMaxMode = 0u;
    bool patchedMaxMode = false;
    if ((st.flags & kStateFlagSelfMix) != 0u) {
        origMaxMode = SafeLoadOr<uint32_t>(ctx, offMaxMode, 0u);
        if (origMaxMode != 0u) {
            SafeWrite<uint32_t>(ctx, offMaxMode, 0u);
            patchedMaxMode = true;
        }
    }

    const uint16_t paintA15 = gCpuM2Tracker.exact.valid
        ? gCpuM2Tracker.DisplayA15()
        : FloatToU15(std::pow(1.0f - CpuColorMixExactDabTracker::ResolveDilution01(st, ext, alphaAmt15), 1.6f));
    const size_t offTargetA = CtxOff(0x1e0);
    bool patchedTargetA = false;
    if (paintA15 < 32768u && targetA15 <= 32768u) {
        const uint32_t effTA = (targetA15 * uint32_t(paintA15) + 16384u) >> 15;
        SafeWrite<uint32_t>(ctx, offTargetA, effTA);
        patchedTargetA = true;
    }

    const uint32_t microGlaze15 = gCpuM2Tracker.DisplayMicroGlaze15();
    const size_t offInkDens = CtxOff(0x1e4);
    bool patchedInkDens = false;
    if (microGlaze15 < 32768u && inkDens15 > 0u && inkDens15 <= 32768u) {
        const uint32_t effInk = (std::max)(1u, (inkDens15 * microGlaze15 + 16384u) >> 15);
        SafeWrite<uint32_t>(ctx, offInkDens, effInk);
        patchedInkDens = true;
    }

    SafeWrite<uint32_t>(ctx, offR8, newR8);
    SafeWrite<uint32_t>(ctx, offG8, newG8);
    SafeWrite<uint32_t>(ctx, offB8, newB8);

    gOrigMixMode2(ctx, x0, x1, y);

    SafeWrite<uint32_t>(ctx, offR8, origR8);
    SafeWrite<uint32_t>(ctx, offG8, origG8);
    SafeWrite<uint32_t>(ctx, offB8, origB8);
    if (patchedInkDens) {
        SafeWrite<uint32_t>(ctx, offInkDens, inkDens15);
    }
    if (patchedTargetA) {
        SafeWrite<uint32_t>(ctx, offTargetA, targetA15);
    }
    if (patchedMaxMode) {
        SafeWrite<uint32_t>(ctx, offMaxMode, origMaxMode);
    }
    if (patchedSampA) {
        SafeWrite<uint32_t>(ctx, offSampA, origSampA);
    }
    if (patchedPercep) {
        SafeWrite<int32_t>(ctx, offPercep, origPercep);
    }
    if (patchedPre) {
        SafeWrite<uint32_t>(ctx, offPreR, origPreR);
        SafeWrite<uint32_t>(ctx, offPreG, origPreG);
        SafeWrite<uint32_t>(ctx, offPreB, origPreB);
    }
}

// Circle / Ellipse tip row dispatcher hook (CSP 5.2.1 0x27ae790 / UDM 4.0.5 0x2012610, dynamically resolved!).
// Handles ALL BrushUsePatternImage==0 round/elliptical brushes (水彩笔, 画笔, 镝笔, 水彩圆笔, 混色, etc.)
// which bypass GPU Dab2D and image-tip MixMode2 completely!
void HookCircleRowDispatch(void* ctx, int32_t x0, int32_t x1, int32_t y, uint32_t spanAlpha) {
    if (!gOrigCircleRowDispatch) return;
    // 1-ns fast exit on native 叠色 (gActiveMode == 0) — ZERO overhead on ALL round/ellipse brushes!
    if (!gEnabled.load(std::memory_order_relaxed) ||
        gActiveMode.load(std::memory_order_acquire) == 0u ||
        !ctx || x1 < x0 || spanAlpha == 0u) {
        gOrigCircleRowDispatch(ctx, x0, x1, y, spanAlpha);
        return;
    }
    // Fast gate: only intercept WetM2 (0x0438 = 2 叠色) rows (0x268!=0, 0x274==0, 0x270!=0)
    if (SafeLoadOr<int32_t>(ctx, CtxOff(0x268), 0) == 0 ||
        SafeLoadOr<int32_t>(ctx, CtxOff(0x274), 1) != 0 ||
        SafeLoadOr<int32_t>(ctx, CtxOff(0x270), 0) == 0) {
        gOrigCircleRowDispatch(ctx, x0, x1, y, spanAlpha);
        return;
    }
    ColorMixBrushStateV2 st{};
    ColorMixBrushStateExtV3 ext{};
    if (gDabStateCache.ctx == ctx && gDabStateCache.st.paintMode != 0u) {
        st  = gDabStateCache.st;
        ext = gDabStateCache.ext;
    } else {
        if (!QueryBrushStateV2(&st) || st.paintMode == 0u) {
            gOrigCircleRowDispatch(ctx, x0, x1, y, spanAlpha);
            return;
        }
        QueryBrushStateV3(&ext);
    }
    // Skip non-RGBA preview strips (e.g. monochrome Sub Tool preview canvas)
    void* underlayReader = SafeLoadOr<void*>(ctx, 0x140u, nullptr);
    if (!underlayReader || (SafeLoadOr<int32_t>(underlayReader, 0x80u, 0) & 0x20) == 0) {
        gOrigCircleRowDispatch(ctx, x0, x1, y, spanAlpha);
        return;
    }
    const PaintMode mode = SanitizePaintMode(st.paintMode);
    const bool isPickupOnly = (SafeLoadOr<int32_t>(ctx, CtxOff(0x26c), 0) != 0);

    uint32_t origR8 = 0u, origG8 = 0u, origB8 = 0u;
    if (!isPickupOnly) {
        origR8 = SafeLoadOr<uint32_t>(ctx, CtxOff(0x24c), 256u);
        origG8 = SafeLoadOr<uint32_t>(ctx, CtxOff(0x250), 256u);
        origB8 = SafeLoadOr<uint32_t>(ctx, CtxOff(0x254), 256u);
        if (origR8 > 255u || origG8 > 255u || origB8 > 255u) {
            gOrigCircleRowDispatch(ctx, x0, x1, y, spanAlpha);
            return;
        }
    }

    const uint32_t inkDens15  = SafeLoadOr<uint32_t>(ctx, CtxOff(0x1e4), 32768u);
    const uint32_t targetA15  = SafeLoadOr<uint32_t>(ctx, CtxOff(0x1e0), 32768u);
    const bool     isMaxMode  = SafeLoadOr<uint32_t>(ctx, CtxOff(0x1dc), 0u) != 0u;
    const float    inkF       = Clamp01(float(inkDens15) * (1.0f / 32768.0f));
    const float    taF        = Clamp01(float(targetA15) * (1.0f / 32768.0f));
    const float    livePress  = isMaxMode ? inkF : Clamp01(inkF * taF);
    const float    maxAlpha   = isMaxMode ? taF : 1.0f;

    const uint16_t pureR16    = static_cast<uint16_t>(origR8 * 257u);
    const uint16_t pureG16    = static_cast<uint16_t>(origG8 * 257u);
    const uint16_t pureB16    = static_cast<uint16_t>(origB8 * 257u);
    const uint32_t curvedPaintAmt15 = (std::min)(32768u, SafeLoadOr<uint32_t>(ctx, CtxOff(0x27c), 32768u));
    const uint32_t raw280           = SafeLoadOr<uint32_t>(ctx, CtxOff(0x280), 0xFFFFu);
    const uint32_t paintAmt15       = UnpackWetM2LinearPaintAmt15(
        raw280, (ext.extFlags & kExtFlagLivePaintAmt) != 0u, curvedPaintAmt15);
    const uint32_t alphaAmt15       = ((ext.extFlags & kExtFlagLiveAlphaAmt) != 0u)
        ? UnpackWetM2AlphaAmt15(raw280)
        : 0xFFFFFFFFu;
    const bool hasDabHook           = (gOrigPrepareWetMix != nullptr);

    void* alphaReader = SafeLoadOr<void*>(ctx, 0x148u, nullptr);
    void* colorReader = SafeLoadOr<void*>(ctx, 0x150u, nullptr);
    void* alphaImg    = alphaReader ? SafeLoadOr<void*>(alphaReader, 8u, nullptr) : nullptr;
    void* colorImg    = colorReader ? SafeLoadOr<void*>(colorReader, 8u, nullptr) : nullptr;
    void* underlayImg = SafeLoadOr<void*>(underlayReader, 8u, nullptr);

    // Exact dab center & radius from RenderDabCircle (ctx+CtxOff(0x1b0/0x1b8/0x1c0), verified on CSP 5.2.1 & UDM 4.0.5)
    double ctxCx = 0.0, ctxCy = 0.0, ctxRad = 0.0;
    const bool hasExactCenter =
        SafeRead(ctx, CtxOff(0x1b0), ctxCx) && SafeRead(ctx, CtxOff(0x1b8), ctxCy) &&
        std::isfinite(ctxCx) && std::isfinite(ctxCy) &&
        std::fabs(ctxCx) < 1e7 && std::fabs(ctxCy) < 1e7 &&
        std::fabs(ctxCx - 0.5 * (double(x0) + double(x1 + 1))) <= 8192.0 &&
        std::fabs(ctxCy - double(y)) <= 8192.0;
    const bool hasExactDiam =
        SafeRead(ctx, CtxOff(0x1c0), ctxRad) &&
        std::isfinite(ctxRad) && ctxRad >= 0.5 && ctxRad <= 4096.0;

    gCpuCircleM2Tracker.BeginRow(ctx, x0, x1, y, st, ext, /*isWatercolorTool=*/false,
                                 gCpuWetStrokeSeq.load(std::memory_order_acquire), mode,
                                 pureR16, pureG16, pureB16, livePress, maxAlpha, paintAmt15,
                                 isPickupOnly, hasDabHook, /*selfOverlapGating=*/true, alphaAmt15,
                                 alphaImg, colorImg, underlayImg,
                                 hasExactCenter, ctxCx, ctxCy, hasExactDiam, 2.0 * ctxRad, inkF);

    const int32_t spanLen = x1 - x0 + 1;
    if (!isPickupOnly && !gCpuCircleM2Tracker.exact.valid) {
        const double estCx = hasExactCenter ? ctxCx : (0.5 * (double(x0) + double(x1 + 1)));
        const double estCy = hasExactCenter ? ctxCy : double(y);
        const double estR  = hasExactDiam
            ? (std::max)(2.0, ctxRad)
            : (std::max)(2.0, (std::max)(std::fabs(estCy - double(y)), 0.5 * double(spanLen)));
        uint64_t pA = 0u, pR = 0u, pG = 0u, pB = 0u;
        uint32_t pCnt = 0u;
        PreSampleDab0UnderlaySafe(ctx, estCx, estCy, estR, x0, y, pA, pR, pG, pB, pCnt);
        if (pCnt > 0u) {
            gCpuCircleM2Tracker.SeedDab0FromUnderlay(
                x0, x1, y, y, hasExactCenter, estCx, estCy, /*hasExactDiam=*/true, 2.0 * estR,
                pA, pR, pG, pB, pCnt, st, ext, /*isWatercolorTool=*/false, mode,
                pureR16, pureG16, pureB16, livePress, maxAlpha, paintAmt15, alphaAmt15);
        }
    }

    if ((isPickupOnly || !gCpuCircleM2Tracker.pickupAdvancedThisDab) &&
        gCpuCircleM2Tracker.WantRowSample(y, spanLen, spanAlpha)) {
        uint64_t rowSumA = 0u, rowSumR = 0u, rowSumG = 0u, rowSumB = 0u;
        uint32_t rowCnt = 0u;
        // CRITICAL: CircleRowDispatch has NOT called AccessorMoveTo(0x148, x0, y) yet on entry!
        // When !underlayOnly, always seek stAlphaReader at x0 so 256px tile transitions NEVER
        // read stale [aL..aR) bounds; when underlayOnly, skip stAlpha/stColor completely!
        SampleWetM2RowSafe(ctx, x0, x1, y, /*seekStAlphaAtX0=*/true, /*restoreCallerReaders=*/true,
                           /*strokeSampleW15=*/gCpuCircleM2Tracker.StrokeSampleWeightQ15(),
                           rowSumA, rowSumR, rowSumG, rowSumB, rowCnt);

        gCpuCircleM2Tracker.AccumRowSample(y, rowSumA, rowSumR, rowSumG, rowSumB, rowCnt,
                                           st, ext, /*isWatercolorTool=*/false, mode,
                                           pureR16, pureG16, pureB16, livePress, maxAlpha, paintAmt15,
                                           /*allowProgressiveDab0=*/!hasDabHook && !isPickupOnly, alphaAmt15);
    }
    if (isPickupOnly) {
        gOrigCircleRowDispatch(ctx, x0, x1, y, spanAlpha);
        return;
    }

    // Even on Dab 0 before exact.valid (if no colorPickupOnly pre-pass ran), paint uniformly
    // with pure foreground across ALL tiles (zero 256px tile seam!) and bypass CSP LMS/sampA!
    const uint16_t paintR16 = gCpuCircleM2Tracker.exact.valid ? gCpuCircleM2Tracker.DisplayR16() : pureR16;
    const uint16_t paintG16 = gCpuCircleM2Tracker.exact.valid ? gCpuCircleM2Tracker.DisplayG16() : pureG16;
    const uint16_t paintB16 = gCpuCircleM2Tracker.exact.valid ? gCpuCircleM2Tracker.DisplayB16() : pureB16;
    const uint16_t paintA15 = gCpuCircleM2Tracker.exact.valid
        ? gCpuCircleM2Tracker.DisplayA15()
        : FloatToU15(std::pow(1.0f - CpuColorMixExactDabTracker::ResolveDilution01(st, ext, alphaAmt15), 1.6f));

    const size_t offPreR = CtxOff(0x294);
    const size_t offPreG = CtxOff(0x298);
    const size_t offPreB = CtxOff(0x29c);
    const uint32_t origPreR = SafeLoadOr<uint32_t>(ctx, offPreR, 70000u);
    const uint32_t origPreG = SafeLoadOr<uint32_t>(ctx, offPreG, 70000u);
    const uint32_t origPreB = SafeLoadOr<uint32_t>(ctx, offPreB, 70000u);
    bool patchedPre = false;
    if (origPreR <= 65535u && origPreG <= 65535u && origPreB <= 65535u) {
        SafeWrite<uint32_t>(ctx, offPreR, uint32_t(paintR16));
        SafeWrite<uint32_t>(ctx, offPreG, uint32_t(paintG16));
        SafeWrite<uint32_t>(ctx, offPreB, uint32_t(paintB16));
        patchedPre = true;
    }

    const size_t offPercep = CtxOff(0x1f4);
    int32_t origPercep = 0;
    bool patchedPercep = false;
    if (SafeRead(ctx, offPercep, origPercep) && origPercep == 1) {
        SafeWrite<int32_t>(ctx, offPercep, 0);
        patchedPercep = true;
    }

    const size_t offMaxMode = CtxOff(0x1dc);
    uint32_t origMaxMode = 0u;
    bool patchedMaxMode = false;
    if ((st.flags & kStateFlagSelfMix) != 0u) {
        origMaxMode = SafeLoadOr<uint32_t>(ctx, offMaxMode, 0u);
        if (origMaxMode != 0u) {
            SafeWrite<uint32_t>(ctx, offMaxMode, 0u);
            patchedMaxMode = true;
        }
    }

    const size_t offTargetA = CtxOff(0x1e0);
    bool patchedTargetA = false;
    if (paintA15 < 32768u && targetA15 <= 32768u) {
        const uint32_t effTA = (targetA15 * uint32_t(paintA15) + 16384u) >> 15;
        SafeWrite<uint32_t>(ctx, offTargetA, effTA);
        patchedTargetA = true;
    }

    const uint32_t microGlaze15 = gCpuCircleM2Tracker.DisplayMicroGlaze15();
    const uint32_t effSpanAlpha = (microGlaze15 < 32768u)
        ? (std::max)(1u, (spanAlpha * microGlaze15 + 16384u) >> 15)
        : spanAlpha;
    gOrigCircleRowDispatch(ctx, x0, x1, y, effSpanAlpha);

    if (patchedTargetA) {
        SafeWrite<uint32_t>(ctx, offTargetA, targetA15);
    }

    if (patchedMaxMode) {
        SafeWrite<uint32_t>(ctx, offMaxMode, origMaxMode);
    }
    if (patchedPercep) {
        SafeWrite<int32_t>(ctx, offPercep, origPercep);
    }
    if (patchedPre) {
        SafeWrite<uint32_t>(ctx, offPreR, origPreR);
        SafeWrite<uint32_t>(ctx, offPreG, origPreG);
        SafeWrite<uint32_t>(ctx, offPreB, origPreB);
    }
}

void HookMixMode3(void* ctx, int32_t x0, int32_t x1, int32_t y) {
    if (!gOrigMixMode3) return;
    // Vivid/Deep now live exclusively under 基色混合 (0x0438 -> native 2 = 叠色 / WetM2).
    // Never intercept native 混色 (MixMode3, 0x0438 == 0) — eliminates mode-switch & subtool-switch
    // cross-contamination where in-flight WetM3 previews/strokes compounded ColorMix bristle state!
    gOrigMixMode3(ctx, x0, x1, y);
}

// ============================================================================
// Dynamic 1-of-1 StrokeToLayer + AccessorMoveTo Resolver (zero hardcoded RVAs)
// ============================================================================
struct ResolvedStrokeToLayer {
    uintptr_t strokeToLayerRva  = 0;
    uintptr_t accessorMoveToRva = 0;
    uint32_t  flagOff           = 0;
    uint32_t  colorROff         = 0;
};

bool GetHostTextRange(uintptr_t hostBase, uintptr_t& outBegin, uintptr_t& outEnd) noexcept {
    outBegin = 0; outEnd = 0;
    if (!hostBase) return false;
    IMAGE_DOS_HEADER dos{};
    if (!SafeCopyBytes(&dos, reinterpret_cast<const void*>(hostBase), sizeof(dos)) ||
        dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew <= 0 || dos.e_lfanew >= 0x1000) {
        return false;
    }
    IMAGE_NT_HEADERS64 nt{};
    if (!SafeCopyBytes(&nt, reinterpret_cast<const void*>(hostBase + size_t(dos.e_lfanew)), sizeof(nt)) ||
        nt.Signature != IMAGE_NT_SIGNATURE) {
        return false;
    }
    const uintptr_t secBase = hostBase + size_t(dos.e_lfanew) + FIELD_OFFSET(IMAGE_NT_HEADERS64, OptionalHeader) +
                              nt.FileHeader.SizeOfOptionalHeader;
    for (WORD i = 0; i < nt.FileHeader.NumberOfSections; ++i) {
        IMAGE_SECTION_HEADER sh{};
        if (!SafeCopyBytes(&sh, reinterpret_cast<const void*>(secBase + size_t(i) * sizeof(sh)), sizeof(sh))) break;
        if (std::memcmp(sh.Name, ".text", 5) == 0) {
            const uint32_t sz = (std::max)(sh.Misc.VirtualSize, sh.SizeOfRawData);
            outBegin = sh.VirtualAddress;
            outEnd = sh.VirtualAddress + sz;
            return outEnd > outBegin;
        }
    }
    return false;
}

ResolvedStrokeToLayer ResolveStrokeToLayerDynamic(uintptr_t hostBase, uintptr_t strokeFlushFinishRva) noexcept {
    ResolvedStrokeToLayer out{};
    uintptr_t textBegin = 0, textEnd = 0;
    if (!hostBase || !strokeFlushFinishRva || !GetHostTextRange(hostBase, textBegin, textEnd)) return out;
    if (strokeFlushFinishRva <= 0x3000u || strokeFlushFinishRva < textBegin || strokeFlushFinishRva >= textEnd) return out;

    auto readWin = [&](uintptr_t rva, size_t len, std::vector<uint8_t>& buf) noexcept -> bool {
        if (rva < textBegin || rva + len > textEnd) return false;
        try { buf.resize(len); } catch (...) { return false; }
        return SafeCopyBytes(buf.data(), reinterpret_cast<const void*>(hostBase + rva), len);
    };

    const uintptr_t winStart = (std::max)(textBegin + 1u, strokeFlushFinishRva - 0x3000u);
    const uintptr_t winEnd = (std::min)(textEnd > 0x120u ? textEnd - 0x120u : textBegin, strokeFlushFinishRva);
    if (winEnd <= winStart) return out;
    std::vector<uint8_t> buf;
    if (!readWin(winStart - 1u, size_t(winEnd - winStart) + 0x120u, buf)) return out;

    auto hasRdxDisp = [](const uint8_t* p, size_t len, uint8_t disp) noexcept -> bool {
        for (size_t i = 0; i + 2u < len; ++i) {
            if ((p[i] == 0x8bu || p[i] == 0x3bu || p[i] == 0x39u) &&
                ((p[i + 1] & 0xc7u) == 0x42u) && p[i + 2] == disp) return true;
        }
        return false;
    };
    auto hasBytes = [](const uint8_t* p, size_t len, const uint8_t* pat, size_t patLen) noexcept -> bool {
        if (patLen > len) return false;
        for (size_t i = 0; i + patLen <= len; ++i) {
            if (std::memcmp(p + i, pat, patLen) == 0) return true;
        }
        return false;
    };
    static constexpr uint8_t kXorR8[3]  = {0x45, 0x33, 0xc0};
    static constexpr uint8_t kMtCspA[7] = {0x83, 0xbb, 0x60, 0x01, 0x00, 0x00, 0x00};
    static constexpr uint8_t kMtCspB[7] = {0x83, 0xb9, 0x60, 0x01, 0x00, 0x00, 0x00};
    static constexpr uint8_t kMtUdmA[7] = {0x83, 0xb9, 0x48, 0x01, 0x00, 0x00, 0x00};
    static constexpr uint8_t kMtUdmB[7] = {0x83, 0xbb, 0x48, 0x01, 0x00, 0x00, 0x00};

    uintptr_t cdrRva = 0;
    uint32_t cdrMatches = 0;
    const size_t scanLen = size_t(winEnd - winStart);
    for (size_t i = 0; i < scanLen; ++i) {
        const uint8_t prev = buf[i];
        if (prev != 0xccu && prev != 0x90u && prev != 0xc3u) continue;
        const uint8_t* body = buf.data() + i + 1u;
        if (body[0] != 0x40u || body[1] != 0x53u || body[2] != 0x48u || body[3] != 0x83u || body[4] != 0xecu) continue;
        if (!hasRdxDisp(body, 64u, 0x08u) || !hasRdxDisp(body, 64u, 0x04u) || !hasRdxDisp(body, 64u, 0x0cu)) continue;
        if (!hasBytes(body, 0xe0u, kXorR8, sizeof(kXorR8))) continue;
        if (!hasBytes(body, 0x120u, kMtCspA, sizeof(kMtCspA)) &&
            !hasBytes(body, 0x120u, kMtCspB, sizeof(kMtCspB)) &&
            !hasBytes(body, 0x120u, kMtUdmA, sizeof(kMtUdmA)) &&
            !hasBytes(body, 0x120u, kMtUdmB, sizeof(kMtUdmB))) continue;
        cdrRva = winStart + i;
        if (++cdrMatches > 1u) return out;
    }
    if (cdrMatches != 1u || !cdrRva) return out;

    if (!readWin(cdrRva, 0x120u, buf)) return out;
    uintptr_t syncRva = 0;
    for (size_t i = 0; i + 17u <= buf.size(); ++i) {
        if (buf[i] == 0x48u && buf[i + 1] == 0x8bu && buf[i + 2] == 0x8bu &&
            ((buf[i + 3] == 0x40u && buf[i + 4] == 0x01u) || (buf[i + 3] == 0x28u && buf[i + 4] == 0x01u)) &&
            buf[i + 5] == 0x00u && buf[i + 6] == 0x00u) {
            if (buf[i + 7] == 0xe8u) {
                int32_t rel = 0; std::memcpy(&rel, buf.data() + i + 8u, sizeof(rel));
                const int64_t cand = int64_t(cdrRva + i + 12u) + int64_t(rel);
                if (cand >= int64_t(textBegin) && cand + 0x100 <= int64_t(textEnd)) { syncRva = uintptr_t(cand); break; }
            } else if (buf[i + 7] == 0x48u && buf[i + 8] == 0x83u && buf[i + 9] == 0xc4u &&
                       buf[i + 11] == 0x5bu && buf[i + 12] == 0xe9u) {
                int32_t rel = 0; std::memcpy(&rel, buf.data() + i + 13u, sizeof(rel));
                const int64_t cand = int64_t(cdrRva + i + 17u) + int64_t(rel);
                if (cand >= int64_t(textBegin) && cand + 0x100 <= int64_t(textEnd)) { syncRva = uintptr_t(cand); break; }
            }
        }
    }
    if (!syncRva) return out;

    if (!readWin(syncRva, 0x100u, buf)) return out;
    uintptr_t compRectRva = 0;
    uint32_t rectHits = 0;
    for (size_t i = 0; i + 9u <= buf.size(); ++i) {
        if (buf[i] == 0x48u && buf[i + 1] == 0x8bu &&
            (buf[i + 2] == 0x49u || buf[i + 2] == 0x4bu || buf[i + 2] == 0x4eu || buf[i + 2] == 0x4fu) &&
            buf[i + 3] == 0x28u && buf[i + 4] == 0xe8u) {
            int32_t rel = 0; std::memcpy(&rel, buf.data() + i + 5u, sizeof(rel));
            const int64_t cand = int64_t(syncRva + i + 9u) + int64_t(rel);
            if (cand >= int64_t(textBegin) && cand + 0x760 <= int64_t(textEnd)) {
                const uintptr_t target = uintptr_t(cand);
                if (rectHits == 0u) compRectRva = target;
                else if (compRectRva != target) return out;
                ++rectHits;
            }
        }
    }
    if (rectHits != 2u || !compRectRva) return out;

    if (!readWin(compRectRva, 0x760u, buf)) return out;
    uintptr_t stlRva = 0;
    uint32_t stlHits = 0;
    for (size_t i = 0; i + 21u <= buf.size(); ++i) {
        if (buf[i] == 0x83u && buf[i + 1] == 0xbfu &&
            buf[i + 2] == 0xa8u && buf[i + 3] == 0x01u && buf[i + 4] == 0x00u && buf[i + 5] == 0x00u && buf[i + 6] == 0x00u &&
            buf[i + 7] == 0x74u && buf[i + 8] == 0x07u &&
            buf[i + 9] == 0xe8u && buf[i + 14] == 0xebu && buf[i + 16] == 0xe8u) {
            int32_t rel = 0; std::memcpy(&rel, buf.data() + i + 17u, sizeof(rel));
            const int64_t cand = int64_t(compRectRva + i + 21u) + int64_t(rel);
            if (cand >= int64_t(textBegin) && cand + 0x460 <= int64_t(textEnd)) {
                const uintptr_t target = uintptr_t(cand);
                if (stlHits == 0u) stlRva = target;
                else if (stlRva != target) return out;
                ++stlHits;
            }
        }
    }
    if (stlHits != 2u || !stlRva) return out;

    if (!readWin(stlRva, 0x460u, buf)) return out;
    uint32_t flagOff = 0, colorROff = 0;
    uintptr_t moveToRva = 0;
    for (size_t i = 0x10u; i + 7u <= 0x100u && i + 7u <= buf.size(); ++i) {
        if (buf[i] == 0x83u && (buf[i + 1] == 0xb9u || buf[i + 1] == 0xbbu) && buf[i + 6] == 0x00u) {
            uint32_t disp = 0; std::memcpy(&disp, buf.data() + i + 2u, sizeof(disp));
            if (disp >= 0x1c0u && disp <= 0x200u) { flagOff = disp; break; }
        }
    }
    for (size_t i = 0x80u; i + 9u <= 0x280u && i + 9u <= buf.size(); ++i) {
        if (buf[i] == 0x48u && buf[i + 1] == 0x8bu && buf[i + 2] == 0x4bu && buf[i + 3] == 0x60u && buf[i + 4] == 0xe8u) {
            int32_t rel = 0; std::memcpy(&rel, buf.data() + i + 5u, sizeof(rel));
            const int64_t cand = int64_t(stlRva + i + 9u) + int64_t(rel);
            if (cand >= int64_t(textBegin) && cand < int64_t(textEnd)) { moveToRva = uintptr_t(cand); break; }
        }
    }
    for (size_t i = 0x280u; i + 24u <= 0x440u && i + 24u <= buf.size(); ++i) {
        if (buf[i] == 0x44u && buf[i + 1] == 0x0fu && buf[i + 2] == 0xb6u && (buf[i + 3] & 0xc7u) == 0x83u &&
            buf[i + 8] == 0x44u && buf[i + 9] == 0x0fu && buf[i + 10] == 0xb6u && (buf[i + 11] & 0xc7u) == 0x83u &&
            buf[i + 16] == 0x44u && buf[i + 17] == 0x0fu && buf[i + 18] == 0xb6u && (buf[i + 19] & 0xc7u) == 0x83u) {
            uint32_t d0 = 0, d1 = 0, d2 = 0;
            std::memcpy(&d0, buf.data() + i + 4u, sizeof(d0));
            std::memcpy(&d1, buf.data() + i + 12u, sizeof(d1));
            std::memcpy(&d2, buf.data() + i + 20u, sizeof(d2));
            if (d0 >= 0x1c0u && d0 <= 0x1dcu && d1 == d0 + 4u && d2 == d0 + 8u) { colorROff = d0; break; }
        }
    }
    if (!flagOff || !moveToRva || !colorROff) return out;
    out.strokeToLayerRva = stlRva;
    out.accessorMoveToRva = moveToRva;
    out.flagOff = flagOff;
    out.colorROff = colorROff;
    return out;
}

// Dynamic 1-of-1 resolver for type-4 ToolPropPopupSetItemsAlt (used by 0x0438 基色混合 & 0x043f 混色模式)
// when Profile v2 only carries type-5 toolPropPopupSetItems (e.g. UDM 4.0.5 / CSP 5.1.5). Zero hardcoded RVAs!
uintptr_t ResolveSetItemsAltDynamic(uintptr_t hostBase, uintptr_t setItemsRva) noexcept {
    uintptr_t textBegin = 0, textEnd = 0;
    if (!hostBase || !setItemsRva || !GetHostTextRange(hostBase, textBegin, textEnd)) return 0;
    if (setItemsRva < textBegin || setItemsRva + 0x100u >= textEnd) return 0;
    const uintptr_t winStart = setItemsRva + 0x100u;
    const uintptr_t winEnd   = (std::min)(textEnd > 0x80u ? textEnd - 0x80u : textBegin, setItemsRva + 0x10000u);
    if (winEnd <= winStart) return 0;
    const size_t totalBytes = size_t(winEnd - winStart) + 0x80u;
    std::vector<uint8_t> buf;
    try { buf.resize(totalBytes); } catch (...) { return 0; }
    if (!SafeCopyBytes(buf.data(), reinterpret_cast<const void*>(hostBase + winStart), totalBytes)) return 0;

    static constexpr uint8_t kPrologue16[16] = {
        0x48, 0x89, 0x5c, 0x24, 0x18, 0x55, 0x56, 0x57,
        0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57
    };
    static constexpr uint8_t kDiv48Magic[10] = {
        0x48, 0xb8, 0xab, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0x2a
    };
    static constexpr uint8_t kOff98[4] = {0x98, 0x00, 0x00, 0x00};

    auto contains = [](const uint8_t* p, size_t len, const uint8_t* pat, size_t patLen) noexcept -> bool {
        if (patLen > len) return false;
        for (size_t i = 0; i + patLen <= len; ++i) {
            if (std::memcmp(p + i, pat, patLen) == 0) return true;
        }
        return false;
    };

    uintptr_t found = 0;
    uint32_t matches = 0;
    const size_t scanLen = size_t(winEnd - winStart);
    for (size_t i = 0; i < scanLen; ++i) {
        if (std::memcmp(buf.data() + i, kPrologue16, sizeof(kPrologue16)) != 0) continue;
        const uint8_t* body = buf.data() + i;
        if (contains(body, 0x70u, kDiv48Magic, sizeof(kDiv48Magic)) &&
            contains(body, 0x70u, kOff98, sizeof(kOff98))) {
            found = winStart + i;
            if (++matches > 1u) return 0;
        }
    }
    return (matches == 1u) ? found : 0;
}

// Dynamic 1-of-1 resolver for CSP's native UI icon pipeline:
//   toolPropPopupSetItems -> LoadIcon -> LoadIconImpl -> IconAtlas::GetIcon -> CreateIconHandleFromScaledBitmaps
// Anchored strictly to Profile v2 guardToolPropPopupSetItems.rva (zero hardcoded RVAs; verified on CSP 5.2.1 & UDM 4.0.5).
struct LoadIconPipelineTargets {
    uintptr_t loadIconRva         = 0;
    uintptr_t createIconHandleRva = 0;
    size_t    loadIconPrologueLen = 0;
    uint8_t   loadIconPrologue[24]{};
};

LoadIconPipelineTargets ResolveLoadIconPipelineDynamic(uintptr_t hostBase, uintptr_t setItemsRva) noexcept {
    LoadIconPipelineTargets out{};
    uintptr_t textBegin = 0, textEnd = 0;
    if (!hostBase || !setItemsRva || !GetHostTextRange(hostBase, textBegin, textEnd)) return out;
    if (setItemsRva < textBegin || setItemsRva + 0x240u >= textEnd) return out;

    auto readRelCall = [&](uintptr_t callSiteRva, const uint8_t* callBytes) noexcept -> uintptr_t {
        if (callBytes[0] != 0xe8) return 0;
        int32_t rel = 0;
        std::memcpy(&rel, callBytes + 1, sizeof(rel));
        const int64_t dst = static_cast<int64_t>(callSiteRva) + 5 + static_cast<int64_t>(rel);
        if (dst <= 0) return 0;
        const uintptr_t rva = static_cast<uintptr_t>(dst);
        return (rva >= textBegin && rva + 0x40u < textEnd) ? rva : 0;
    };

    // Step 1: toolPropPopupSetItems -> LoadIcon (preceded by mov edx, [rXX + rdi + 0x18])
    uint8_t setItemsBuf[0x240]{};
    if (!SafeCopyBytes(setItemsBuf, reinterpret_cast<const void*>(hostBase + setItemsRva), sizeof(setItemsBuf))) {
        return out;
    }
    uintptr_t loadIconRva = 0;
    for (size_t i = 0x40u; i + 0x14u < sizeof(setItemsBuf); ++i) {
        if (setItemsBuf[i] == 0x8b && setItemsBuf[i + 1] == 0x54 &&
            (setItemsBuf[i + 2] == 0x38 || setItemsBuf[i + 2] == 0x39 ||
             setItemsBuf[i + 2] == 0x3a || setItemsBuf[i + 2] == 0x3b) &&
            setItemsBuf[i + 3] == 0x18) {
            for (size_t j = i + 4u; j <= i + 12u && j + 5u <= sizeof(setItemsBuf); ++j) {
                if (setItemsBuf[j] == 0xe8) {
                    const uintptr_t cand = readRelCall(setItemsRva + j, setItemsBuf + j);
                    if (cand) {
                        loadIconRva = cand;
                        break;
                    }
                }
            }
            if (loadIconRva) break;
        }
    }
    if (!loadIconRva) return out;

    // Verify LoadIcon 19-byte RIP-free prologue:
    //   40 55 53 56 57 41 56  48 8d 6c 24 ??  48 81 ec ?? ?? 00 00
    uint8_t loadIconBuf[0x160]{};
    if (!SafeCopyBytes(loadIconBuf, reinterpret_cast<const void*>(hostBase + loadIconRva), sizeof(loadIconBuf))) {
        return out;
    }
    static constexpr uint8_t kLoadIconHead[11] = {
        0x40, 0x55, 0x53, 0x56, 0x57, 0x41, 0x56, 0x48, 0x8d, 0x6c, 0x24
    };
    if (std::memcmp(loadIconBuf, kLoadIconHead, sizeof(kLoadIconHead)) != 0 ||
        loadIconBuf[12] != 0x48 || loadIconBuf[13] != 0x81 || loadIconBuf[14] != 0xec ||
        loadIconBuf[17] != 0x00 || loadIconBuf[18] != 0x00) {
        return out;
    }

    // Step 2: LoadIcon -> LoadIconImpl (49 8b d6 e8 rel32 90 48 8b 5c 24 38)
    uintptr_t loadIconImplRva = 0;
    for (size_t i = 0x40u; i + 14u < sizeof(loadIconBuf); ++i) {
        if (loadIconBuf[i] == 0x49 && loadIconBuf[i + 1] == 0x8b && loadIconBuf[i + 2] == 0xd6 &&
            loadIconBuf[i + 3] == 0xe8 && loadIconBuf[i + 8] == 0x90 &&
            loadIconBuf[i + 9] == 0x48 && loadIconBuf[i + 10] == 0x8b &&
            loadIconBuf[i + 11] == 0x5c && loadIconBuf[i + 12] == 0x24) {
            loadIconImplRva = readRelCall(loadIconRva + i + 3u, loadIconBuf + i + 3u);
            if (loadIconImplRva) break;
        }
    }
    if (!loadIconImplRva) return out;

    // Step 3: LoadIconImpl -> IconAtlas::GetIcon (44 0f b7 cf ... e8 rel32)
    uint8_t implBuf[0x160]{};
    if (!SafeCopyBytes(implBuf, reinterpret_cast<const void*>(hostBase + loadIconImplRva), sizeof(implBuf))) {
        return out;
    }
    uintptr_t getIconRva = 0;
    for (size_t i = 0x20u; i + 0x28u < sizeof(implBuf); ++i) {
        if (implBuf[i] == 0x44 && implBuf[i + 1] == 0x0f &&
            implBuf[i + 2] == 0xb7 && implBuf[i + 3] == 0xcf) {
            for (size_t j = i + 4u; j <= i + 0x28u && j + 5u <= sizeof(implBuf); ++j) {
                if (implBuf[j] == 0xe8) {
                    const uintptr_t cand = readRelCall(loadIconImplRva + j, implBuf + j);
                    if (cand) {
                        getIconRva = cand;
                        break;
                    }
                }
            }
            if (getIconRva) break;
        }
    }
    if (!getIconRva) return out;

    // Step 4: IconAtlas::GetIcon -> CreateIconHandleFromScaledBitmaps
    // Pattern: 4c 8d 4c 24 ?? ... e8 rel32  48 8b 08  48 8b 50 08
    const size_t scanCap = static_cast<size_t>((std::min)(uintptr_t(0x1200u), textEnd - getIconRva));
    if (scanCap < 0x100u) return out;
    std::vector<uint8_t> getIconBuf;
    try { getIconBuf.resize(scanCap); } catch (...) { return out; }
    if (!SafeCopyBytes(getIconBuf.data(), reinterpret_cast<const void*>(hostBase + getIconRva), scanCap)) {
        return out;
    }
    uintptr_t createIconRva = 0;
    uint32_t createMatches = 0;
    for (size_t i = 0x40u; i + 0x28u < scanCap; ++i) {
        if (getIconBuf[i] == 0x4c && getIconBuf[i + 1] == 0x8d &&
            getIconBuf[i + 2] == 0x4c && getIconBuf[i + 3] == 0x24) {
            for (size_t j = i + 5u; j <= i + 0x20u && j + 12u <= scanCap; ++j) {
                if (getIconBuf[j] == 0xe8 &&
                    getIconBuf[j + 5] == 0x48 && getIconBuf[j + 6] == 0x8b && getIconBuf[j + 7] == 0x08 &&
                    getIconBuf[j + 8] == 0x48 && getIconBuf[j + 9] == 0x8b &&
                    getIconBuf[j + 10] == 0x50 && getIconBuf[j + 11] == 0x08) {
                    const uintptr_t cand = readRelCall(getIconRva + j, getIconBuf.data() + j);
                    if (cand) {
                        createIconRva = cand;
                        ++createMatches;
                        break;
                    }
                }
            }
        }
    }
    if (createMatches != 1u || !createIconRva) return out;

    out.loadIconRva         = loadIconRva;
    out.createIconHandleRva = createIconRva;
    out.loadIconPrologueLen = 19u;
    std::memcpy(out.loadIconPrologue, loadIconBuf, 19u);
    return out;
}

// Dynamic 1-of-1 resolver for CircleRowDispatch (handles ALL BrushUsePatternImage==0 round/ellipse brushes!)
// Anchored strictly to Profile v2 guardMixMode2.rva (zero hardcoded RVAs; verified on CSP 5.2.1 & UDM 4.0.5).
struct CircleRowDispatchTarget {
    uintptr_t rva = 0;
    size_t    prologueLen = 0;
    uint8_t   prologue[20]{};
};

CircleRowDispatchTarget ResolveCircleRowDispatchDynamic(uintptr_t hostBase, uintptr_t mixMode2Rva) noexcept {
    CircleRowDispatchTarget out{};
    uintptr_t textBegin = 0, textEnd = 0;
    if (!hostBase || !mixMode2Rva || !GetHostTextRange(hostBase, textBegin, textEnd)) return out;
    if (mixMode2Rva < textBegin || mixMode2Rva + 0x300u >= textEnd) return out;
    const uintptr_t winStart = mixMode2Rva + 0x300u;
    const uintptr_t winEnd   = (std::min)(textEnd > 0x60u ? textEnd - 0x60u : textBegin, mixMode2Rva + 0x900u);
    if (winEnd <= winStart) return out;
    const size_t totalBytes = size_t(winEnd - winStart) + 0x60u;
    std::vector<uint8_t> buf;
    try { buf.resize(totalBytes); } catch (...) { return out; }
    if (!SafeCopyBytes(buf.data(), reinterpret_cast<const void*>(hostBase + winStart), totalBytes)) return out;

    static constexpr uint8_t kCspPrologue16[16] = {
        0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c,
        0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20, 0x57
    };
    static constexpr uint8_t kUdmPrologue18[18] = {
        0x48, 0x89, 0x5c, 0x24, 0x18, 0x48, 0x89, 0x6c,
        0x24, 0x20, 0x56, 0x57, 0x41, 0x56, 0x48, 0x83, 0xec, 0x30
    };
    static constexpr uint8_t kLoadSpanAlpha[5] = {0x44, 0x8b, 0x74, 0x24, 0x70};

    uint8_t patImulInk[8] = {0x44, 0x0f, 0xaf, 0xb1, 0, 0, 0, 0};
    const uint32_t offInk = static_cast<uint32_t>(CtxOff(0x1e4));
    std::memcpy(patImulInk + 4, &offInk, sizeof(offInk));

    uint8_t patCmpWet[7] = {0x83, 0xb9, 0, 0, 0, 0, 0x00};
    const uint32_t offWet = static_cast<uint32_t>(CtxOff(0x268));
    std::memcpy(patCmpWet + 2, &offWet, sizeof(offWet));

    auto contains = [](const uint8_t* p, size_t len, const uint8_t* pat, size_t patLen) noexcept -> bool {
        if (patLen > len) return false;
        for (size_t i = 0; i + patLen <= len; ++i) {
            if (std::memcmp(p + i, pat, patLen) == 0) return true;
        }
        return false;
    };

    uint32_t matches = 0;
    const size_t scanLen = size_t(winEnd - winStart);
    for (size_t i = 0; i < scanLen; ++i) {
        size_t plen = 0;
        if (std::memcmp(buf.data() + i, kCspPrologue16, sizeof(kCspPrologue16)) == 0) {
            plen = sizeof(kCspPrologue16);
        } else if (std::memcmp(buf.data() + i, kUdmPrologue18, sizeof(kUdmPrologue18)) == 0) {
            plen = sizeof(kUdmPrologue18);
        } else {
            continue;
        }
        const uint8_t* body = buf.data() + i;
        if (contains(body, 0x50u, kLoadSpanAlpha, sizeof(kLoadSpanAlpha)) &&
            contains(body, 0x50u, patImulInk, sizeof(patImulInk)) &&
            contains(body, 0x50u, patCmpWet, sizeof(patCmpWet))) {
            out.rva = winStart + i;
            out.prologueLen = plen;
            std::memcpy(out.prologue, body, plen);
            if (++matches > 1u) return CircleRowDispatchTarget{};
        }
    }
    return (matches == 1u) ? out : CircleRowDispatchTarget{};
}

// Dynamic 1-of-1 resolver for PrepareWetMix (called ONCE per dab in RenderDabCircle, RenderDabImage,
// and RenderDabRibbon strictly BEFORE TileIter splits the dab across 256x256 tile boundaries!).
// Anchored strictly to Profile v2 guardMixMode2.rva (zero hardcoded RVAs; verified on CSP 5.2.1 & UDM 4.0.5).
struct PrepareWetMixTarget {
    uintptr_t rva = 0;
    size_t    prologueLen = 0;
    uint8_t   prologue[20]{};
};

PrepareWetMixTarget ResolvePrepareWetMixDynamic(uintptr_t hostBase, uintptr_t mixMode2Rva) noexcept {
    PrepareWetMixTarget out{};
    uintptr_t textBegin = 0, textEnd = 0;
    if (!hostBase || !mixMode2Rva || !GetHostTextRange(hostBase, textBegin, textEnd)) return out;
    if (mixMode2Rva < textBegin || mixMode2Rva + 0x420u >= textEnd) return out;

    // 1. Resolve MixSetup directly from the call right after 3x `imul eax, [rbp-..], 0x101` inside mixMode2.
    std::vector<uint8_t> m2Buf(0x420u);
    if (!SafeCopyBytes(m2Buf.data(), reinterpret_cast<const void*>(hostBase + mixMode2Rva), m2Buf.size())) return out;
    uintptr_t mixSetupRva = 0;
    uint32_t seen101 = 0;
    for (size_t i = 0; i + 7u <= m2Buf.size(); ++i) {
        if (m2Buf[i] == 0x69u && m2Buf[i + 1] == 0x45u &&
            m2Buf[i + 3] == 0x01u && m2Buf[i + 4] == 0x01u && m2Buf[i + 5] == 0x00u && m2Buf[i + 6] == 0x00u) {
            ++seen101;
            i += 6u;
            continue;
        }
        if (seen101 >= 3u && m2Buf[i] == 0xe8u && i + 5u <= m2Buf.size()) {
            int32_t rel = 0;
            std::memcpy(&rel, m2Buf.data() + i + 1u, sizeof(rel));
            const int64_t cand = int64_t(mixMode2Rva + i + 5u) + int64_t(rel);
            if (cand >= int64_t(textBegin) && cand + 0x40 <= int64_t(textEnd)) {
                mixSetupRva = uintptr_t(cand);
                break;
            }
        }
    }
    if (!mixSetupRva) return out;

    // 2. Scan nearby renderers for `call PrepareWetMix` immediately preceding `call MixSetup`,
    //    verifying the exact 17-byte zero-RIP prologue + `mov [rbx + CtxOff(0x284)], eax`.
    static constexpr uint8_t kPrepPrologue17[17] = {
        0x40, 0x53, 0x48, 0x83, 0xec, 0x30, 0x33, 0xc0,
        0x4c, 0x8d, 0x4c, 0x24, 0x48, 0x89, 0x44, 0x24, 0x40
    };
    uint8_t patStoreSampR[6] = {0x89, 0x83, 0, 0, 0, 0};
    const uint32_t offSampR = static_cast<uint32_t>(CtxOff(0x284));
    std::memcpy(patStoreSampR + 2, &offSampR, sizeof(offSampR));

    const uintptr_t winStart = (mixMode2Rva > textBegin + 0x8000u) ? (mixMode2Rva - 0x8000u) : textBegin;
    const uintptr_t winEnd   = (std::min)(textEnd > 0x40u ? textEnd - 0x40u : textBegin, mixMode2Rva + 0x10000u);
    if (winEnd <= winStart + 0x40u) return out;
    std::vector<uint8_t> winBuf;
    try { winBuf.resize(size_t(winEnd - winStart)); } catch (...) { return out; }
    if (!SafeCopyBytes(winBuf.data(), reinterpret_cast<const void*>(hostBase + winStart), winBuf.size())) return out;

    uintptr_t uniqueTarget = 0;
    for (size_t i = 0x28u; i + 5u <= winBuf.size(); ++i) {
        if (winBuf[i] != 0xe8u) continue;
        int32_t rel = 0;
        std::memcpy(&rel, winBuf.data() + i + 1u, sizeof(rel));
        const int64_t callDst = int64_t(winStart + i + 5u) + int64_t(rel);
        if (callDst != int64_t(mixSetupRva)) continue;
        // Look back 5..40 bytes for `call PrepareWetMix`
        for (size_t back = 5u; back <= 40u && back <= i; ++back) {
            const size_t pos = i - back;
            if (winBuf[pos] != 0xe8u) continue;
            int32_t prel = 0;
            std::memcpy(&prel, winBuf.data() + pos + 1u, sizeof(prel));
            const int64_t pCand = int64_t(winStart + pos + 5u) + int64_t(prel);
            if (pCand < int64_t(textBegin) || pCand + 0x70 > int64_t(textEnd)) continue;
            uint8_t fnBytes[0x70]{};
            if (!SafeCopyBytes(fnBytes, reinterpret_cast<const void*>(hostBase + uintptr_t(pCand)), sizeof(fnBytes))) continue;
            if (std::memcmp(fnBytes, kPrepPrologue17, sizeof(kPrepPrologue17)) != 0) continue;
            bool hasStoreSampR = false;
            for (size_t j = sizeof(kPrepPrologue17); j + sizeof(patStoreSampR) <= sizeof(fnBytes); ++j) {
                if (std::memcmp(fnBytes + j, patStoreSampR, sizeof(patStoreSampR)) == 0) {
                    hasStoreSampR = true;
                    break;
                }
            }
            if (!hasStoreSampR) continue;
            if (uniqueTarget == 0u) {
                uniqueTarget = uintptr_t(pCand);
            } else if (uniqueTarget != uintptr_t(pCand)) {
                return PrepareWetMixTarget{};
            }
        }
    }
    if (!uniqueTarget) return out;
    out.rva = uniqueTarget;
    out.prologueLen = sizeof(kPrepPrologue17);
    std::memcpy(out.prologue, kPrepPrologue17, sizeof(kPrepPrologue17));
    return out;
}

// Dynamic 1-of-1 resolver for UpdateRows UI helpers:
//   - ToolPropRow::GetEffectorButton (unlocks 颜料浓度 0x043c dynamics button)
//   - UpdateEyeButton (controls "在工具属性中显示" Eye icon on 通常化透明像素)
// Anchored strictly to Profile v2 getOrderedPropList / rowGetCtrl / rowSetEnabled1 / rowSetEnabled2 (zero hardcoded RVAs).
struct UpdateRowsHelpersTarget {
    uintptr_t rowMapGetRva         = 0;
    uintptr_t getEffectorBtnRva    = 0;
    uintptr_t updateEyeBtnRva      = 0;
    size_t    updateEyePrologueLen = 0;
    uint8_t   updateEyePrologue[16]{};
};

UpdateRowsHelpersTarget ResolveUpdateRowsHelpersDynamic(
    uintptr_t hostBase, uintptr_t getOrdRva, uintptr_t gpdmRva, uintptr_t getCtrlRva,
    uintptr_t setEn1Rva, uintptr_t setEn2Rva) noexcept
{
    UpdateRowsHelpersTarget out{};
    uintptr_t textBegin = 0, textEnd = 0;
    if (!hostBase || !getOrdRva || !getCtrlRva || !setEn1Rva || !setEn2Rva ||
        !GetHostTextRange(hostBase, textBegin, textEnd)) return out;
    if (getOrdRva < textBegin || getOrdRva >= textEnd || getCtrlRva <= 0x600u) return out;

    const uintptr_t winStart = getOrdRva;
    const uintptr_t winEnd   = (std::min)(textEnd > 0x80u ? textEnd - 0x80u : textBegin, getOrdRva + 0x20000u);
    if (winEnd <= winStart + 0x80u) return out;
    std::vector<uint8_t> buf;
    try { buf.resize(size_t(winEnd - winStart)); } catch (...) { return out; }
    if (!SafeCopyBytes(buf.data(), reinterpret_cast<const void*>(hostBase + winStart), buf.size())) return out;

    auto readRelTarget = [&](uintptr_t callRva, const uint8_t* p) noexcept -> uintptr_t {
        if (p[0] != 0xe8u) return 0;
        int32_t rel = 0;
        std::memcpy(&rel, p + 1, sizeof(rel));
        const int64_t dst = int64_t(callRva) + 5 + int64_t(rel);
        if (dst <= 0) return 0;
        const uintptr_t rva = uintptr_t(dst);
        return (rva >= textBegin && rva + 0x20u < textEnd) ? rva : 0;
    };

    uintptr_t site1 = 0, site2 = 0;
    uint32_t pairHits = 0;
    for (size_t i = 0; i + 0x45u <= buf.size(); ++i) {
        if (buf[i] != 0xe8u) continue;
        if (readRelTarget(winStart + i, buf.data() + i) != setEn1Rva) continue;
        for (size_t j = 5u; j <= 0x40u && i + j + 5u <= buf.size(); ++j) {
            if (buf[i + j] == 0xe8u && readRelTarget(winStart + i + j, buf.data() + i + j) == setEn2Rva) {
                site1 = winStart + i;
                site2 = winStart + i + j;
                ++pairHits;
                break;
            }
        }
    }
    if (pairHits != 1u || !site1 || !site2) return out;

    // 0. Backward scan [site1 - 0x900 .. site1) for call gpdmRva followed within +5..+0x55 by ToolPropRowMapGet
    //    (fixes UDM 4.0.5 profile mismatch where static toolPropRowMapGet pointed to a different getter).
    if (gpdmRva >= textBegin && gpdmRva < textEnd) {
        const size_t s1Off   = size_t(site1 - winStart);
        const size_t scanBeg = (s1Off > 0x900u) ? (s1Off - 0x900u) : 0u;
        uintptr_t uniqueRm = 0;
        bool rmAmbiguous = false;
        for (size_t i = scanBeg; i + 5u <= s1Off; ++i) {
            if (buf[i] != 0xe8u || readRelTarget(winStart + i, buf.data() + i) != gpdmRva) continue;
            for (size_t j = 5u; j <= 0x55u && i + j + 5u <= s1Off; ++j) {
                if (buf[i + j] != 0xe8u) continue;
                const uintptr_t dst = readRelTarget(winStart + i + j, buf.data() + i + j);
                if (dst > gpdmRva && dst < gpdmRva + 0x2000u) {
                    if (uniqueRm == 0u) uniqueRm = dst;
                    else if (uniqueRm != dst) rmAmbiguous = true;
                    break;
                }
            }
        }
        if (!rmAmbiguous && uniqueRm) out.rowMapGetRva = uniqueRm;
    }

    // 1. Backward scan [site1 - 0x200 .. site1] for ToolPropRow::GetEffectorButton
    if (site1 > winStart + 0x200u) {
        const size_t s1Off = size_t(site1 - winStart);
        uintptr_t uniqueEff = 0;
        bool effAmbiguous = false;
        for (size_t i = s1Off - 0x200u; i + 5u <= s1Off; ++i) {
            if (buf[i] != 0xe8u) continue;
            const uintptr_t dst = readRelTarget(winStart + i, buf.data() + i);
            if (dst >= getCtrlRva - 0x600u && dst <= getCtrlRva - 0x200u) {
                if (uniqueEff == 0u) uniqueEff = dst;
                else if (uniqueEff != dst) effAmbiguous = true;
            }
        }
        if (!effAmbiguous && uniqueEff) out.getEffectorBtnRva = uniqueEff;
    }

    // 2. Forward scan [site2 + 5 .. site2 + 0x60] for UpdateEyeButton (verified 15-byte RIP-free prologue)
    static constexpr uint8_t kCspEyePro15[15] = {
        0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x10, 0x44, 0x89, 0x40, 0x18, 0x48, 0x89, 0x48, 0x08
    };
    static constexpr uint8_t kUdmEyePro15[15] = {
        0x48, 0x89, 0x5c, 0x24, 0x10, 0x44, 0x89, 0x44, 0x24, 0x18, 0x48, 0x89, 0x4c, 0x24, 0x08
    };
    const size_t s2Off = size_t(site2 - winStart);
    uintptr_t uniqueEye = 0;
    uint8_t eyePro[15]{};
    bool eyeAmbiguous = false;
    for (size_t i = s2Off + 5u; i + 5u <= s2Off + 0x65u && i + 5u <= buf.size(); ++i) {
        if (buf[i] != 0xe8u) continue;
        const uintptr_t dst = readRelTarget(winStart + i, buf.data() + i);
        if (dst >= getOrdRva && dst <= getOrdRva + 0x25000u) {
            uint8_t pro[15]{};
            if (!SafeCopyBytes(pro, reinterpret_cast<const void*>(hostBase + dst), sizeof(pro))) continue;
            if (std::memcmp(pro, kCspEyePro15, sizeof(pro)) == 0 ||
                std::memcmp(pro, kUdmEyePro15, sizeof(pro)) == 0) {
                if (uniqueEye == 0u) {
                    uniqueEye = dst;
                    std::memcpy(eyePro, pro, sizeof(pro));
                } else if (uniqueEye != dst) {
                    eyeAmbiguous = true;
                }
            }
        }
    }
    if (!eyeAmbiguous && uniqueEye) {
        out.updateEyeBtnRva = uniqueEye;
        out.updateEyePrologueLen = 15u;
        std::memcpy(out.updateEyePrologue, eyePro, 15u);
    }
    return out;
}

// Dynamic 1-of-1 resolver for FindEyeCopyEntry (intercepts Eye & Copy clicks on 通常化透明像素 so CSP
// never mutates native .sut data). Anchored strictly to Profile v2 getOrderedPropList & toolPropCheckBoxOnChanged.
struct FindEyeCopyEntryTarget {
    uintptr_t rva         = 0;
    size_t    prologueLen = 0;
    uint8_t   prologue[20]{};
};

FindEyeCopyEntryTarget ResolveFindEyeCopyEntryDynamic(
    uintptr_t hostBase, uintptr_t getOrdRva, uintptr_t cbOnChangedRva) noexcept
{
    FindEyeCopyEntryTarget out{};
    uintptr_t textBegin = 0, textEnd = 0;
    if (!hostBase || !getOrdRva || !cbOnChangedRva || !GetHostTextRange(hostBase, textBegin, textEnd)) return out;
    if (getOrdRva <= textBegin + 0x3000u || getOrdRva >= textEnd) return out;

    const uintptr_t winStart = getOrdRva;
    const uintptr_t winEnd   = (std::min)(textEnd > 0x20u ? textEnd - 0x20u : textBegin, getOrdRva + 0x20000u);
    if (winEnd <= winStart + 0x40u) return out;
    std::vector<uint8_t> buf;
    try { buf.resize(size_t(winEnd - winStart)); } catch (...) { return out; }
    if (!SafeCopyBytes(buf.data(), reinterpret_cast<const void*>(hostBase + winStart), buf.size())) return out;

    auto readRelTarget = [&](uintptr_t callRva, const uint8_t* p) noexcept -> uintptr_t {
        if (p[0] != 0xe8u) return 0;
        int32_t rel = 0;
        std::memcpy(&rel, p + 1, sizeof(rel));
        const int64_t dst = int64_t(callRva) + 5 + int64_t(rel);
        if (dst <= 0) return 0;
        const uintptr_t rva = uintptr_t(dst);
        return (rva >= textBegin && rva + 0x20u < textEnd) ? rva : 0;
    };

    uintptr_t firstCbCaller = 0;
    for (size_t i = 0; i + 5u <= buf.size(); ++i) {
        if (buf[i] == 0xe8u && readRelTarget(winStart + i, buf.data() + i) == cbOnChangedRva) {
            firstCbCaller = winStart + i;
            break;
        }
    }
    if (!firstCbCaller || firstCbCaller < winStart + 0x3000u) return out;

    // Identical 20-byte RIP-free prologue on both CSP 5.2.1 & UDM 4.0.5
    static constexpr uint8_t kFindEyePro20[20] = {
        0x48, 0x89, 0x5c, 0x24, 0x08, 0x44, 0x89, 0x4c, 0x24, 0x20,
        0x4c, 0x89, 0x44, 0x24, 0x18, 0x48, 0x89, 0x54, 0x24, 0x10
    };
    const size_t scanBeg = size_t(firstCbCaller - 0x3000u - winStart);
    const size_t scanEnd = (std::min)(buf.size(), size_t(firstCbCaller + 0x1000u - winStart));
    uintptr_t uniqueTarget = 0;
    for (size_t i = scanBeg; i + 5u <= scanEnd; ++i) {
        if (buf[i] != 0xe8u) continue;
        const uintptr_t dst = readRelTarget(winStart + i, buf.data() + i);
        if (dst >= getOrdRva - 0x3000u && dst < getOrdRva) {
            uint8_t pro[20]{};
            if (SafeCopyBytes(pro, reinterpret_cast<const void*>(hostBase + dst), sizeof(pro)) &&
                std::memcmp(pro, kFindEyePro20, sizeof(pro)) == 0) {
                if (uniqueTarget == 0u) uniqueTarget = dst;
                else if (uniqueTarget != dst) return FindEyeCopyEntryTarget{};
            }
        }
    }
    if (!uniqueTarget) return out;
    out.rva = uniqueTarget;
    out.prologueLen = sizeof(kFindEyePro20);
    std::memcpy(out.prologue, kFindEyePro20, sizeof(kFindEyePro20));
    return out;
}

// Dynamic 1-of-1 resolver for RebuildPanelWidgets (captures exact arg5 isSubToolDetail flag on first open).
// Anchored strictly to Profile v2 getOrderedPropList.
struct RebuildPanelWidgetsTarget {
    uintptr_t rva         = 0;
    size_t    prologueLen = 0;
    uint8_t   prologue[16]{};
};

RebuildPanelWidgetsTarget ResolveRebuildPanelWidgetsDynamic(uintptr_t hostBase, uintptr_t getOrdRva) noexcept {
    RebuildPanelWidgetsTarget out{};
    uintptr_t textBegin = 0, textEnd = 0;
    if (!hostBase || !getOrdRva || !GetHostTextRange(hostBase, textBegin, textEnd)) return out;
    if (getOrdRva < textBegin || getOrdRva + 0x100u >= textEnd) return out;

    const uintptr_t winStart = getOrdRva;
    const uintptr_t winEnd   = (std::min)(textEnd > 0x20u ? textEnd - 0x20u : textBegin, getOrdRva + 0x10000u);
    if (winEnd <= winStart + 0x100u) return out;
    std::vector<uint8_t> buf;
    try { buf.resize(size_t(winEnd - winStart)); } catch (...) { return out; }
    if (!SafeCopyBytes(buf.data(), reinterpret_cast<const void*>(hostBase + winStart), buf.size())) return out;

    uintptr_t firstCaller = 0;
    for (size_t i = 0x40u; i + 5u <= buf.size(); ++i) {
        if (buf[i] != 0xe8u) continue;
        int32_t rel = 0;
        std::memcpy(&rel, buf.data() + i + 1u, sizeof(rel));
        if (int64_t(winStart + i + 5u) + int64_t(rel) == int64_t(getOrdRva)) {
            firstCaller = winStart + i;
            break;
        }
    }
    if (!firstCaller || firstCaller <= winStart + 0x100u) return out;

    static constexpr uint8_t kCspSig22[22] = {
        0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x20, 0x48, 0x89, 0x48, 0x08,
        0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57
    };
    static constexpr uint8_t kUdmSig20[20] = {
        0x48, 0x89, 0x5c, 0x24, 0x20, 0x55, 0x56, 0x57, 0x41, 0x54,
        0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8d, 0xac, 0x24
    };
    const size_t callerOff = size_t(firstCaller - winStart);
    const size_t backBeg   = (callerOff > 0x1000u) ? (callerOff - 0x1000u) : 0u;
    uint32_t matches = 0;
    for (size_t i = backBeg; i + 22u <= callerOff; ++i) {
        if (std::memcmp(buf.data() + i, kCspSig22, sizeof(kCspSig22)) == 0 ||
            std::memcmp(buf.data() + i, kUdmSig20, sizeof(kUdmSig20)) == 0) {
            out.rva = winStart + i;
            out.prologueLen = 16u;
            std::memcpy(out.prologue, buf.data() + i, 16u);
            if (++matches > 1u) return RebuildPanelWidgetsTarget{};
        }
    }
    return (matches == 1u) ? out : RebuildPanelWidgetsTarget{};
}

// Dynamic 1-of-1 resolver for SetCategorySliceRange (Sub Tool Detail category slice writer)
// and its GetPanelModel helper. Verified exact 1-of-1 on both CSP 5.2.1 (0x11c3c30 / 0x1a4c7e0)
// and UDM 4.0.5 (0xf33820 / 0x18c03c0), anchored strictly to Profile v2 getOrderedPropList.
struct CategorySliceRangeTarget {
    uintptr_t setRangeRva      = 0;
    uintptr_t getPanelModelRva = 0;
    size_t    prologueLen      = 0;
    uint8_t   prologue[20]{};
};

CategorySliceRangeTarget ResolveSetCategorySliceRangeDynamic(uintptr_t hostBase, uintptr_t getOrdRva) noexcept {
    CategorySliceRangeTarget out{};
    uintptr_t textBegin = 0, textEnd = 0;
    if (!hostBase || !getOrdRva || !GetHostTextRange(hostBase, textBegin, textEnd)) return out;
    if (getOrdRva < textBegin || getOrdRva + 0x100u >= textEnd) return out;

    const uintptr_t winStart = getOrdRva;
    const uintptr_t winEnd   = (std::min)(textEnd > 0x20u ? textEnd - 0x20u : textBegin, getOrdRva + 0x28000u);
    if (winEnd <= winStart + 0x200u) return out;
    std::vector<uint8_t> buf;
    try { buf.resize(size_t(winEnd - winStart)); } catch (...) { return out; }
    if (!SafeCopyBytes(buf.data(), reinterpret_cast<const void*>(hostBase + winStart), buf.size())) return out;

    // 1. Find RebuildPanelWidgets's call to getOrderedPropList (first caller in [getOrdRva + 0x40 .. +0x10000))
    uintptr_t firstCaller = 0;
    const size_t firstLimit = (std::min)(buf.size(), size_t(0x10000u));
    for (size_t i = 0x40u; i + 5u <= firstLimit; ++i) {
        if (buf[i] != 0xe8u) continue;
        int32_t rel = 0;
        std::memcpy(&rel, buf.data() + i + 1u, sizeof(rel));
        if (int64_t(winStart + i + 5u) + int64_t(rel) == int64_t(getOrdRva)) {
            firstCaller = winStart + i;
            break;
        }
    }
    if (!firstCaller) return out;

    // 2. Extract the unique category-slice atom global RVA from [firstCaller + 0x80 .. +0x160):
    //    `48 8d 0d <disp32> e8 <rel32>` (lea rcx, [rip + catAtom]; call AtomGetId)
    const size_t fcOff = size_t(firstCaller - winStart);
    uintptr_t catAtomRva = 0;
    size_t catAtomSiteOff = 0;
    uint32_t atomMatches = 0;
    for (size_t i = fcOff + 0x80u; i + 12u <= buf.size() && i < fcOff + 0x160u; ++i) {
        if (buf[i] == 0x48u && buf[i + 1] == 0x8du && buf[i + 2] == 0x0du && buf[i + 7] == 0xe8u) {
            int32_t disp = 0;
            std::memcpy(&disp, buf.data() + i + 3u, sizeof(disp));
            const int64_t target = int64_t(winStart + i + 7u) + int64_t(disp);
            if (target > 0) {
                catAtomRva = uintptr_t(target);
                catAtomSiteOff = i;
                ++atomMatches;
            }
        }
    }
    if (atomMatches != 1u || !catAtomRva) return out;

    // 3. Find the unique second `lea rcx, [rip + catAtom]` inside SetCategorySliceRange and match
    //    its identical 20-byte RIP-free prologue on both CSP 5.2.1 & UDM 4.0.5!
    static constexpr uint8_t kSetRangePro20[20] = {
        0x48, 0x89, 0x54, 0x24, 0x10, 0x48, 0x89, 0x4c, 0x24, 0x08,
        0x53, 0x56, 0x57, 0x48, 0x83, 0xec, 0x50, 0x48, 0x8b, 0xf1
    };
    uintptr_t uniqueSetRange = 0;
    uintptr_t uniqueGetModel = 0;
    uint32_t writerMatches = 0;
    for (size_t i = 0; i + 7u <= buf.size(); ++i) {
        if (i == catAtomSiteOff) continue;
        if (buf[i] != 0x48u || buf[i + 1] != 0x8du || buf[i + 2] != 0x0du) continue;
        int32_t disp = 0;
        std::memcpy(&disp, buf.data() + i + 3u, sizeof(disp));
        if (int64_t(winStart + i + 7u) + int64_t(disp) != int64_t(catAtomRva)) continue;
        const size_t backBeg = (i > 0x90u) ? (i - 0x90u) : 0u;
        size_t fnOff = SIZE_MAX;
        for (size_t k = i; k > backBeg + sizeof(kSetRangePro20); --k) {
            const size_t p = k - sizeof(kSetRangePro20);
            if (std::memcmp(buf.data() + p, kSetRangePro20, sizeof(kSetRangePro20)) == 0) {
                fnOff = p;
                break;
            }
        }
        if (fnOff == SIZE_MAX) continue;
        // First `call rel32` between fnOff + 20 and `lea rcx, [rip+catAtom]` is GetPanelModel(outModelSp, viewSp)
        uintptr_t getModelRva = 0;
        for (size_t k = fnOff + sizeof(kSetRangePro20); k + 5u <= i; ++k) {
            if (buf[k] != 0xe8u) continue;
            int32_t rel = 0;
            std::memcpy(&rel, buf.data() + k + 1u, sizeof(rel));
            const int64_t dst = int64_t(winStart + k + 5u) + int64_t(rel);
            if (dst > 0 && uintptr_t(dst) >= textBegin && uintptr_t(dst) + 0x20u < textEnd) {
                getModelRva = uintptr_t(dst);
                break;
            }
        }
        if (!getModelRva) continue;
        uniqueSetRange = winStart + fnOff;
        uniqueGetModel = getModelRva;
        ++writerMatches;
    }
    if (writerMatches != 1u || !uniqueSetRange || !uniqueGetModel) return out;

    out.setRangeRva      = uniqueSetRange;
    out.getPanelModelRva = uniqueGetModel;
    out.prologueLen      = sizeof(kSetRangePro20);
    std::memcpy(out.prologue, kSetRangePro20, sizeof(kSetRangePro20));
    return out;
}

// Dynamic 1-of-1 resolver for Sub Tool Detail's ComputeCategoryPageSlices (native category pagination)
// and HelpBox::BuildPropHelpWidgets + SetLabelText (bottom hover description bar).
// Anchored strictly to SetCategorySliceRange & GetPanelModel (zero hardcoded RVAs; verified 1-of-1 on both hosts).
struct CategoryPageAndHelpBoxTargets {
    uintptr_t pageSlicesRva       = 0;
    size_t    pageSlicesProLen    = 0;
    uint8_t   pageSlicesPro[16]{};
    uintptr_t buildHelpRva        = 0;
    size_t    buildHelpProLen     = 0;
    uint8_t   buildHelpPro[16]{};
    uintptr_t setLabelTextRva     = 0;
};

CategoryPageAndHelpBoxTargets ResolveCategoryPageAndHelpBoxDynamic(
    uintptr_t hostBase, uintptr_t setRangeRva, uintptr_t getPanelModelRva) noexcept
{
    CategoryPageAndHelpBoxTargets out{};
    uintptr_t textBegin = 0, textEnd = 0;
    if (!hostBase || !setRangeRva || !getPanelModelRva || !GetHostTextRange(hostBase, textBegin, textEnd)) return out;
    if (setRangeRva <= textBegin + 0x100u || setRangeRva >= textEnd) return out;

    // 1. Locate the unique Sub Tool Detail caller of SetCategorySliceRange within [-0x60000 .. 0)
    const uintptr_t callerWinStart = (setRangeRva > textBegin + 0x60000u) ? (setRangeRva - 0x60000u) : textBegin;
    const uintptr_t callerWinEnd   = setRangeRva;
    std::vector<uint8_t> callerBuf;
    try { callerBuf.resize(size_t(callerWinEnd - callerWinStart)); } catch (...) { return out; }
    if (!SafeCopyBytes(callerBuf.data(), reinterpret_cast<const void*>(hostBase + callerWinStart), callerBuf.size())) return out;

    uintptr_t setRangeCallerRva = 0;
    uint32_t callerMatches = 0;
    for (size_t i = 0; i + 5u <= callerBuf.size(); ++i) {
        if (callerBuf[i] != 0xe8u) continue;
        int32_t rel = 0;
        std::memcpy(&rel, callerBuf.data() + i + 1u, sizeof(rel));
        if (int64_t(callerWinStart + i + 5u) + int64_t(rel) == int64_t(setRangeRva)) {
            setRangeCallerRva = callerWinStart + i;
            ++callerMatches;
        }
    }
    if (callerMatches != 1u || !setRangeCallerRva) return out;

    // 2. Resolve ComputeCategoryPageSlices from calls inside [setRangeCallerRva - 0x3000 .. setRangeCallerRva)
    static constexpr uint8_t kPageSlicesPro27[27] = {
        0x4c, 0x89, 0x44, 0x24, 0x18, 0x48, 0x89, 0x54, 0x24, 0x10,
        0x48, 0x89, 0x4c, 0x24, 0x08, 0x55, 0x53, 0x56, 0x57, 0x41,
        0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57
    };
    const uintptr_t pageScanBeg = (setRangeCallerRva > callerWinStart + 0x3000u)
        ? (setRangeCallerRva - 0x3000u) : callerWinStart;
    uintptr_t uniquePageSlices = 0;
    uint32_t pageSlicesMatches = 0;
    for (uintptr_t rva = pageScanBeg; rva + 5u <= setRangeCallerRva; ++rva) {
        const size_t off = size_t(rva - callerWinStart);
        if (callerBuf[off] != 0xe8u) continue;
        int32_t rel = 0;
        std::memcpy(&rel, callerBuf.data() + off + 1u, sizeof(rel));
        const int64_t dst = int64_t(rva + 5u) + int64_t(rel);
        if (dst < int64_t(setRangeRva > 0x30000u ? setRangeRva - 0x30000u : textBegin) ||
            dst >= int64_t(setRangeRva)) {
            continue;
        }
        const uintptr_t cand = uintptr_t(dst);
        if (cand < textBegin || cand + 0x90u >= textEnd) continue;
        uint8_t candBytes[0x90]{};
        if (!SafeCopyBytes(candBytes, reinterpret_cast<const void*>(hostBase + cand), sizeof(candBytes))) continue;
        if (std::memcmp(candBytes, kPageSlicesPro27, sizeof(kPageSlicesPro27)) != 0) continue;
        bool callsGetModel = false;
        for (size_t k = 0x30u; k + 5u <= 0x80u; ++k) {
            if (candBytes[k] != 0xe8u) continue;
            int32_t r2 = 0;
            std::memcpy(&r2, candBytes + k + 1u, sizeof(r2));
            if (int64_t(cand + k + 5u) + int64_t(r2) == int64_t(getPanelModelRva)) {
                callsGetModel = true;
                break;
            }
        }
        if (!callsGetModel) continue;
        if (uniquePageSlices == 0u) {
            uniquePageSlices = cand;
            pageSlicesMatches = 1u;
        } else if (uniquePageSlices != cand) {
            pageSlicesMatches = 2u;
        }
    }
    if (pageSlicesMatches == 1u && uniquePageSlices != 0u) {
        out.pageSlicesRva    = uniquePageSlices;
        out.pageSlicesProLen = 15u; // First 3 instructions: mov [rsp+18],r8; mov [rsp+10],rdx; mov [rsp+8],rcx
        std::memcpy(out.pageSlicesPro, kPageSlicesPro27, 15u);
    }

    // 3. Resolve HelpBox::BuildPropHelpWidgets + SetLabelText from unique dual-brush normalize 0xc34f near setRangeCallerRva
    const uintptr_t hWinStart = (setRangeCallerRva > textBegin + 0x4000u) ? (setRangeCallerRva - 0x4000u) : textBegin;
    const uintptr_t hWinEnd   = (std::min)(textEnd > 0x20u ? textEnd - 0x20u : textBegin, setRangeCallerRva + 0x2000u);
    if (hWinEnd > hWinStart + 0x100u) {
        std::vector<uint8_t> hBuf;
        try { hBuf.resize(size_t(hWinEnd - hWinStart)); } catch (...) { return out; }
        if (SafeCopyBytes(hBuf.data(), reinterpret_cast<const void*>(hostBase + hWinStart), hBuf.size())) {
            uintptr_t c34fRva = 0;
            uint32_t c34fHits = 0;
            for (size_t i = 0; i + 4u <= hBuf.size(); ++i) {
                if (hBuf[i] == 0x4fu && hBuf[i + 1] == 0xc3u && hBuf[i + 2] == 0x00u && hBuf[i + 3] == 0x00u) {
                    c34fRva = hWinStart + i;
                    ++c34fHits;
                }
            }
            if (c34fHits == 1u && c34fRva) {
                // 2nd direct call within [c34fRva .. c34fRva + 0x70) is HelpBox::SetPropId
                uintptr_t setPropIdRva = 0;
                uint32_t callIdx = 0;
                const size_t hitOff = size_t(c34fRva - hWinStart);
                for (size_t k = hitOff; k + 5u <= hBuf.size() && k < hitOff + 0x70u; ++k) {
                    if (hBuf[k] != 0xe8u) continue;
                    int32_t rel = 0;
                    std::memcpy(&rel, hBuf.data() + k + 1u, sizeof(rel));
                    const int64_t dst = int64_t(hWinStart + k + 5u) + int64_t(rel);
                    if (dst > 0 && uintptr_t(dst) >= textBegin && uintptr_t(dst) + 0x30u < textEnd) {
                        ++callIdx;
                        if (callIdx == 2u) {
                            setPropIdRva = uintptr_t(dst);
                            break;
                        }
                    }
                }
                if (setPropIdRva) {
                    uint8_t spBytes[0x30]{};
                    if (SafeCopyBytes(spBytes, reinterpret_cast<const void*>(hostBase + setPropIdRva), sizeof(spBytes))) {
                        uintptr_t buildHelpRva = 0;
                        uint32_t leaHits = 0;
                        for (size_t k = 0x10u; k + 7u <= 0x28u; ++k) {
                            if (spBytes[k] == 0x48u && spBytes[k + 1] == 0x8du && spBytes[k + 2] == 0x05u) {
                                int32_t disp = 0;
                                std::memcpy(&disp, spBytes + k + 3u, sizeof(disp));
                                const int64_t tgt = int64_t(setPropIdRva + k + 7u) + int64_t(disp);
                                if (tgt > 0 && uintptr_t(tgt) >= textBegin && uintptr_t(tgt) + 0x650u < textEnd) {
                                    buildHelpRva = uintptr_t(tgt);
                                    ++leaHits;
                                }
                            }
                        }
                        static constexpr uint8_t kHelpPro16[16] = {
                            0x48, 0x89, 0x5c, 0x24, 0x18, 0x55, 0x56, 0x57,
                            0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57
                        };
                        static constexpr uint8_t kSetLblPro18[18] = {
                            0x48, 0x89, 0x4c, 0x24, 0x08, 0x53, 0x56, 0x57,
                            0x48, 0x83, 0xec, 0x40, 0x48, 0x8b, 0xda, 0x48, 0x8b, 0xf1
                        };
                        if (leaHits == 1u && buildHelpRva) {
                            uint8_t hbBytes[0x650]{};
                            if (SafeCopyBytes(hbBytes, reinterpret_cast<const void*>(hostBase + buildHelpRva), sizeof(hbBytes)) &&
                                std::memcmp(hbBytes, kHelpPro16, sizeof(kHelpPro16)) == 0) {
                                bool has250 = false, has260 = false;
                                for (size_t k = 0; k + 4u <= sizeof(hbBytes); ++k) {
                                    if (hbBytes[k] == 0x50u && hbBytes[k + 1] == 0x02u && hbBytes[k + 2] == 0x00u && hbBytes[k + 3] == 0x00u) has250 = true;
                                    if (hbBytes[k] == 0x60u && hbBytes[k + 1] == 0x02u && hbBytes[k + 2] == 0x00u && hbBytes[k + 3] == 0x00u) has260 = true;
                                }
                                uintptr_t uniqueSetLbl = 0;
                                uint32_t setLblMatches = 0;
                                for (size_t k = 0x200u; k + 5u <= sizeof(hbBytes); ++k) {
                                    if (hbBytes[k] != 0xe8u) continue;
                                    int32_t rel = 0;
                                    std::memcpy(&rel, hbBytes + k + 1u, sizeof(rel));
                                    const int64_t tgt = int64_t(buildHelpRva + k + 5u) + int64_t(rel);
                                    if (tgt <= 0 || uintptr_t(tgt) < textBegin || uintptr_t(tgt) + sizeof(kSetLblPro18) >= textEnd) continue;
                                    uint8_t slPro[18]{};
                                    if (SafeCopyBytes(slPro, reinterpret_cast<const void*>(hostBase + uintptr_t(tgt)), sizeof(slPro)) &&
                                        std::memcmp(slPro, kSetLblPro18, sizeof(kSetLblPro18)) == 0) {
                                        if (uniqueSetLbl == 0u) {
                                            uniqueSetLbl = uintptr_t(tgt);
                                            setLblMatches = 1u;
                                        } else if (uniqueSetLbl != uintptr_t(tgt)) {
                                            setLblMatches = 2u;
                                        }
                                    }
                                }
                                if (has250 && has260 && setLblMatches == 1u && uniqueSetLbl != 0u) {
                                    out.buildHelpRva    = buildHelpRva;
                                    out.buildHelpProLen = sizeof(kHelpPro16);
                                    std::memcpy(out.buildHelpPro, kHelpPro16, sizeof(kHelpPro16));
                                    out.setLabelTextRva = uniqueSetLbl;
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    return out;
}

// Dynamic 1-of-1 resolver for ToolMgr::NotifyToolPropLayoutChanged (rebuilds Tool Property immediately on Eye toggle).
// Anchored strictly to Profile v2 getOrderedPropList & toolMgrGetInstance.
uintptr_t ResolveNotifyToolPropLayoutChangedDynamic(
    uintptr_t hostBase, uintptr_t getOrdRva, uintptr_t toolMgrGetInstRva) noexcept
{
    uintptr_t textBegin = 0, textEnd = 0;
    if (!hostBase || !getOrdRva || !toolMgrGetInstRva || !GetHostTextRange(hostBase, textBegin, textEnd)) return 0;
    if (getOrdRva <= textBegin + 0x60000u || getOrdRva >= textEnd) return 0;

    const uintptr_t winStart = getOrdRva - 0x60000u;
    const uintptr_t winEnd   = getOrdRva;
    std::vector<uint8_t> buf;
    try { buf.resize(size_t(winEnd - winStart)); } catch (...) { return 0; }
    if (!SafeCopyBytes(buf.data(), reinterpret_cast<const void*>(hostBase + winStart), buf.size())) return 0;

    static constexpr uint8_t kZeroEmptySp[6] = {0x0f, 0x57, 0xc0, 0xf3, 0x0f, 0x7f};
    static constexpr uint8_t kNotifyPro15[15] = {
        0x48, 0x89, 0x54, 0x24, 0x10, 0x53, 0x56, 0x57, 0x48, 0x83, 0xec, 0x50, 0x48, 0x8b, 0xda
    };

    uintptr_t uniqueTarget = 0;
    for (size_t i = 0; i + 0x38u <= buf.size(); ++i) {
        if (buf[i] != 0xe8u) continue;
        int32_t rel = 0;
        std::memcpy(&rel, buf.data() + i + 1u, sizeof(rel));
        if (int64_t(winStart + i + 5u) + int64_t(rel) != int64_t(toolMgrGetInstRva)) continue;
        size_t zPos = 0;
        for (size_t k = 5u; k <= 20u && i + k + sizeof(kZeroEmptySp) <= buf.size(); ++k) {
            if (std::memcmp(buf.data() + i + k, kZeroEmptySp, sizeof(kZeroEmptySp)) == 0) {
                zPos = k;
                break;
            }
        }
        if (zPos == 0u) continue;
        for (size_t j = zPos + 6u; j <= zPos + 28u && i + j + 5u <= buf.size(); ++j) {
            if (buf[i + j] != 0xe8u) continue;
            int32_t nrel = 0;
            std::memcpy(&nrel, buf.data() + i + j + 1u, sizeof(nrel));
            const int64_t dst = int64_t(winStart + i + j + 5u) + int64_t(nrel);
            if (dst < int64_t(toolMgrGetInstRva + 0x5000u) || dst > int64_t(toolMgrGetInstRva + 0x18000u)) continue;
            const uintptr_t cand = uintptr_t(dst);
            if (cand < textBegin || cand + sizeof(kNotifyPro15) >= textEnd) continue;
            uint8_t pro[15]{};
            if (SafeCopyBytes(pro, reinterpret_cast<const void*>(hostBase + cand), sizeof(pro)) &&
                std::memcmp(pro, kNotifyPro15, sizeof(pro)) == 0) {
                if (uniqueTarget == 0u) uniqueTarget = cand;
                else if (uniqueTarget != cand) return 0;
            }
        }
    }
    return uniqueTarget;
}

// Dynamic 1-of-1 resolver for BrushRunner::SetDabParams (zero collision with BrushLab Route.HookDab!).
// Forwards CSP's natively evaluated 0x043b+0x043c per-dab effector value [runner+0x1c0] into ctx+CtxOff(0x280)
// on WetM2 so unlocked 颜料浓度 dynamics drive live dilution on BOTH GPU and CPU!
// Anchored strictly to Profile v2 guardMixMode2.rva (zero hardcoded RVAs; verified on CSP 5.2.1 & UDM 4.0.5).
struct SetDabParamsTarget {
    uintptr_t rva         = 0;
    size_t    prologueLen = 0;
    uint8_t   prologue[24]{};
    uint32_t  wetM1Off    = 0;
    uint32_t  wetM2Off    = 0;
};

SetDabParamsTarget ResolveSetDabParamsDynamic(uintptr_t hostBase, uintptr_t mixMode2Rva) noexcept {
    SetDabParamsTarget out{};
    uintptr_t textBegin = 0, textEnd = 0;
    if (!hostBase || !mixMode2Rva || !GetHostTextRange(hostBase, textBegin, textEnd)) return out;
    if (mixMode2Rva <= textBegin + 0x40000u || mixMode2Rva >= textEnd) return out;

    const uintptr_t winStart = mixMode2Rva - 0x40000u;
    const uintptr_t winEnd   = mixMode2Rva;
    std::vector<uint8_t> buf;
    try { buf.resize(size_t(winEnd - winStart)); } catch (...) { return out; }
    if (!SafeCopyBytes(buf.data(), reinterpret_cast<const void*>(hostBase + winStart), buf.size())) return out;

    // 1. Locate ExecuteDab body signature `movsd xmm3, [rbx+0x1c0]; movsd xmm2, [rbx+0x1b8]` to extract wetM1Off/wetM2Off
    static constexpr uint8_t kSig16[16] = {
        0xf2, 0x0f, 0x10, 0x9b, 0xc0, 0x01, 0x00, 0x00,
        0xf2, 0x0f, 0x10, 0x93, 0xb8, 0x01, 0x00, 0x00
    };
    static constexpr uint8_t kWetM2Tail[10] = {
        0x74, 0x10, 0xf2, 0x0f, 0x10, 0x8b, 0xb8, 0x01, 0x00, 0x00
    };
    static constexpr uint8_t kCmpDual220[7] = {0x83, 0xbb, 0x20, 0x02, 0x00, 0x00, 0x00};

    size_t sigOff = 0;
    uint32_t sigHits = 0;
    for (size_t i = 0x180u; i + 0x60u <= buf.size(); ++i) {
        if (std::memcmp(buf.data() + i, kSig16, sizeof(kSig16)) == 0) {
            sigOff = i;
            if (++sigHits > 1u) return SetDabParamsTarget{};
        }
    }
    if (sigHits != 1u) return out;

    uint32_t wetM2Off = 0;
    for (size_t i = sigOff + 0x18u; i + 17u <= sigOff + 0x50u && i + 17u <= buf.size(); ++i) {
        if (buf[i] == 0x83u && buf[i + 1] == 0xbbu && buf[i + 6] == 0x00u &&
            std::memcmp(buf.data() + i + 7u, kWetM2Tail, sizeof(kWetM2Tail)) == 0) {
            std::memcpy(&wetM2Off, buf.data() + i + 2u, sizeof(wetM2Off));
            break;
        }
    }
    if (wetM2Off < 0x240u || wetM2Off > 0x300u) return out;

    uint32_t wetM1Off = 0;
    for (size_t i = sigOff - 0x80u; i + 16u <= sigOff; ++i) {
        if (buf[i] == 0x83u && buf[i + 1] == 0xbbu && buf[i + 6] == 0x00u &&
            buf[i + 7] == 0x74u &&
            std::memcmp(buf.data() + i + 9u, kCmpDual220, sizeof(kCmpDual220)) == 0) {
            uint32_t disp = 0;
            std::memcpy(&disp, buf.data() + i + 2u, sizeof(disp));
            if (disp >= 0x240u && disp < wetM2Off) {
                wetM1Off = disp;
                break;
            }
        }
    }
    if (!wetM1Off) return out;

    // 2. Scan [sigOff .. sigOff + 0x3000] for BrushRunner::SetDabParams (zero collision with CSPPlusCore/BrushLab!)
    static constexpr uint8_t kCspPro22[22] = {
        0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c, 0x24, 0x18,
        0x56, 0x57, 0x41, 0x54, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xec, 0x60
    };
    static constexpr uint8_t kUdmPro24[24] = {
        0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c, 0x24, 0x10,
        0x48, 0x89, 0x74, 0x24, 0x18, 0x57, 0x41, 0x56, 0x41, 0x57,
        0x48, 0x83, 0xec, 0x30
    };
    static constexpr uint8_t kCspLeaC8[7] = {0x48, 0x8d, 0x99, 0xc8, 0x00, 0x00, 0x00};
    static constexpr uint8_t kUdmLeaC8[7] = {0x48, 0x8d, 0x81, 0xc8, 0x00, 0x00, 0x00};

    auto hasBytes = [](const uint8_t* p, size_t len, const uint8_t* pat, size_t patLen) noexcept -> bool {
        if (patLen > len) return false;
        for (size_t k = 0; k + patLen <= len; ++k) {
            if (std::memcmp(p + k, pat, patLen) == 0) return true;
        }
        return false;
    };

    const size_t scanEnd = (std::min)(buf.size(), sigOff + 0x3000u);
    uint32_t proHits = 0;
    for (size_t i = sigOff; i + 0x30u <= scanEnd; ++i) {
        if (std::memcmp(buf.data() + i, kCspPro22, sizeof(kCspPro22)) == 0 &&
            hasBytes(buf.data() + i + 22u, 26u, kCspLeaC8, sizeof(kCspLeaC8))) {
            out.rva = winStart + i;
            out.prologueLen = sizeof(kCspPro22);
            std::memcpy(out.prologue, kCspPro22, sizeof(kCspPro22));
            ++proHits;
        } else if (std::memcmp(buf.data() + i, kUdmPro24, sizeof(kUdmPro24)) == 0 &&
                   hasBytes(buf.data() + i + 24u, 24u, kUdmLeaC8, sizeof(kUdmLeaC8))) {
            out.rva = winStart + i;
            out.prologueLen = sizeof(kUdmPro24);
            std::memcpy(out.prologue, kUdmPro24, sizeof(kUdmPro24));
            ++proHits;
        }
    }
    if (proHits != 1u) return SetDabParamsTarget{};
    out.wetM1Off = wetM1Off;
    out.wetM2Off = wetM2Off;
    return out;
}

// Dynamic 1-of-1 resolver for ColorMix Contour Defocus ("轮廓散焦") native UI targets:
//   - GetIndicatorMap (5-stop indicator config map; read-only callers gated on 0xc34f -> zero .sut pollution)
//   - ToolPropSliderOnChanged + SliderGetValue + SliderSetValue
//   - ToolPropRowGetCheckBox (leading checkbox on 硬度 / 轮廓散焦 rows)
//   - OnSliderRowContextMenu (native right-click toggle between Slider & 5-stop ColorMix Indicator)
// Anchored strictly to Profile v2 rvaGetPropDescMap / rvaToolPropPopupGetSelected / rvaToolPropRowGetCtrl (0 hardcoded RVAs).
struct DefocusUiTargets {
    uintptr_t getPropDescMapWrapRva  = 0;
    size_t    wrapPrologueLen        = 0;
    uint8_t   wrapPrologue[20]{};
    uintptr_t getIndicatorMapRva     = 0;
    size_t    indMapPrologueLen      = 0;
    uint8_t   indMapPrologue[24]{};
    uintptr_t sliderOnChangedRva     = 0;
    size_t    sliderChgPrologueLen   = 0;
    uint8_t   sliderChgPrologue[24]{};
    uintptr_t sliderGetValueRva      = 0;
    uintptr_t sliderSetValueRva      = 0;
    uintptr_t rowGetCheckBoxRva      = 0;
    uintptr_t sliderCtxMenuRva       = 0;
    size_t    ctxMenuPrologueLen     = 0;
    uint8_t   ctxMenuPrologue[24]{};
    uintptr_t wrapRetCopyVisRva      = 0;
    uintptr_t wrapRetCopyValDetRva   = 0;
    uintptr_t wrapRetCopyValPropRva  = 0;
    uintptr_t copyVisibilityRva      = 0;
    size_t    copyVisPrologueLen     = 0;
    uint8_t   copyVisPrologue[24]{};
    uintptr_t copyValueRva           = 0;
    size_t    copyValPrologueLen     = 0;
    uint8_t   copyValPrologue[24]{};
    uintptr_t atomGetIdRva           = 0;
    uintptr_t atomCopyVisGroupRva    = 0;
    uintptr_t atomCopyVisAllRva      = 0;
    uintptr_t atomCopyValGroupRva    = 0;
    uintptr_t atomCopyValAllRva      = 0;
};

DefocusUiTargets ResolveDefocusUiTargetsDynamic(
    uintptr_t hostBase, uintptr_t gpdmRva, uintptr_t getSelRva, uintptr_t getCtrlRva) noexcept
{
    DefocusUiTargets out{};
    uintptr_t textBegin = 0, textEnd = 0;
    if (!hostBase || !gpdmRva || !getSelRva || !getCtrlRva ||
        !GetHostTextRange(hostBase, textBegin, textEnd)) {
        return out;
    }
    if (gpdmRva <= textBegin + 0x20000u || gpdmRva + 0x1c000u >= textEnd ||
        getSelRva + 0x1100u >= textEnd || getCtrlRva <= textBegin + 0x300u || getCtrlRva + 0x20u >= textEnd) {
        return out;
    }

    auto readRelTarget = [&](uintptr_t callRva, const uint8_t* p) noexcept -> uintptr_t {
        if (p[0] != 0xe8u) return 0;
        int32_t rel = 0;
        std::memcpy(&rel, p + 1, sizeof(rel));
        const int64_t dst = int64_t(callRva) + 5 + int64_t(rel);
        if (dst <= 0) return 0;
        const uintptr_t rva = uintptr_t(dst);
        return (rva >= textBegin && rva + 0x20u < textEnd) ? rva : 0;
    };
    auto hasC34f = [](const uint8_t* p, size_t len) noexcept -> bool {
        for (size_t i = 0; i + 4u <= len; ++i) {
            if (p[i] == 0x4fu && p[i + 1] == 0xc3u && p[i + 2] == 0x00u && p[i + 3] == 0x00u) return true;
        }
        return false;
    };

    // 0. getPropDescMapWrap: unique 16-byte getter immediately before gpdmRva calling gpdmRva
    static constexpr uint8_t kWrapPro16[16] = {
        0x48, 0x89, 0x5c, 0x24, 0x18, 0x48, 0x89, 0x74,
        0x24, 0x20, 0x48, 0x89, 0x54, 0x24, 0x10, 0x57
    };
    uint8_t preGpdm[0x100]{};
    if (SafeCopyBytes(preGpdm, reinterpret_cast<const void*>(hostBase + gpdmRva - 0x100u), sizeof(preGpdm))) {
        uint32_t wrapHits = 0;
        for (size_t i = 0; i + 0x50u <= sizeof(preGpdm); ++i) {
            if (std::memcmp(preGpdm + i, kWrapPro16, sizeof(kWrapPro16)) != 0) continue;
            bool callsGpdm = false;
            for (size_t j = 0x20u; j + 5u <= 0x70u && i + j + 5u <= sizeof(preGpdm); ++j) {
                if (preGpdm[i + j] == 0xe8u && readRelTarget(gpdmRva - 0x100u + i + j, preGpdm + i + j) == gpdmRva) {
                    callsGpdm = true;
                    break;
                }
            }
            if (callsGpdm) {
                out.getPropDescMapWrapRva = gpdmRva - 0x100u + i;
                out.wrapPrologueLen       = sizeof(kWrapPro16);
                std::memcpy(out.wrapPrologue, kWrapPro16, sizeof(kWrapPro16));
                ++wrapHits;
            }
        }
        if (wrapHits != 1u) {
            out.getPropDescMapWrapRva = 0;
            out.wrapPrologueLen       = 0;
        }
    }

    // 1. GetIndicatorMap: unique 20-byte getter in [gpdm+0x200 .. +0x1000) whose callers carry 0xc34f
    static constexpr uint8_t kIndPro20[20] = {
        0x4c, 0x8b, 0xdc, 0x49, 0x89, 0x53, 0x10, 0x49, 0x89, 0x4b,
        0x08, 0x53, 0x56, 0x57, 0x41, 0x56, 0x48, 0x83, 0xec, 0x58
    };
    std::vector<uint8_t> getterWin(0xe00u);
    if (!SafeCopyBytes(getterWin.data(), reinterpret_cast<const void*>(hostBase + gpdmRva + 0x200u), getterWin.size())) {
        return out;
    }
    std::vector<uintptr_t> indCands;
    for (size_t i = 0; i + sizeof(kIndPro20) <= getterWin.size(); ++i) {
        if (std::memcmp(getterWin.data() + i, kIndPro20, sizeof(kIndPro20)) == 0) {
            indCands.push_back(gpdmRva + 0x200u + i);
        }
    }
    const uintptr_t uiBase = gpdmRva - 0x4000u;
    std::vector<uint8_t> uiWin;
    try { uiWin.resize(0x20000u); } catch (...) { return out; }
    if (!SafeCopyBytes(uiWin.data(), reinterpret_cast<const void*>(hostBase + uiBase), uiWin.size())) {
        return out;
    }
    uintptr_t indMapRva = 0;
    uintptr_t lastRoCaller = 0;
    uint32_t indMatches = 0;
    for (uintptr_t cand : indCands) {
        uintptr_t candLastRo = 0;
        for (size_t i = 0; i + 0x40u <= uiWin.size(); ++i) {
            if (uiWin[i] == 0xe8u && readRelTarget(uiBase + i, uiWin.data() + i) == cand &&
                hasC34f(uiWin.data() + i + 5u, 0x3bu)) {
                candLastRo = uiBase + i;
            }
        }
        if (candLastRo != 0u) {
            indMapRva = cand;
            lastRoCaller = candLastRo;
            ++indMatches;
        }
    }
    if (indMatches != 1u || !indMapRva || !lastRoCaller) return out;
    out.getIndicatorMapRva = indMapRva;
    out.indMapPrologueLen  = sizeof(kIndPro20);
    std::memcpy(out.indMapPrologue, kIndPro20, sizeof(kIndPro20));

    // 2. ToolPropSliderOnChanged: unique 18-byte prologue in [getSel+0x100 .. +0x1000)
    static constexpr uint8_t kSlChgCsp18[18] = {
        0x48, 0x89, 0x5c, 0x24, 0x08, 0x4c, 0x89, 0x44, 0x24,
        0x18, 0x48, 0x89, 0x54, 0x24, 0x10, 0x55, 0x56, 0x57
    };
    static constexpr uint8_t kSlChgUdm18[18] = {
        0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x08, 0x4c, 0x89,
        0x40, 0x18, 0x48, 0x89, 0x50, 0x10, 0x55, 0x56, 0x57
    };
    std::vector<uint8_t> slWin(0xf00u);
    if (!SafeCopyBytes(slWin.data(), reinterpret_cast<const void*>(hostBase + getSelRva + 0x100u), slWin.size())) {
        return DefocusUiTargets{};
    }
    uint32_t slChgHits = 0;
    for (size_t i = 0; i + 18u <= slWin.size(); ++i) {
        if (std::memcmp(slWin.data() + i, kSlChgCsp18, 18u) == 0 ||
            std::memcmp(slWin.data() + i, kSlChgUdm18, 18u) == 0) {
            out.sliderOnChangedRva   = getSelRva + 0x100u + i;
            out.sliderChgPrologueLen = 18u;
            std::memcpy(out.sliderChgPrologue, slWin.data() + i, 18u);
            ++slChgHits;
        }
    }
    if (slChgHits != 1u || !out.sliderOnChangedRva) return DefocusUiTargets{};

    // 3. SliderGetValue: first relative CALL inside ToolPropSliderOnChanged (+0x18..+0x90)
    uint8_t slBody[0x90]{};
    if (!SafeCopyBytes(slBody, reinterpret_cast<const void*>(hostBase + out.sliderOnChangedRva), sizeof(slBody))) {
        return DefocusUiTargets{};
    }
    for (size_t i = 0x18u; i + 5u <= sizeof(slBody); ++i) {
        if (slBody[i] == 0xe8u) {
            const uintptr_t dst = readRelTarget(out.sliderOnChangedRva + i, slBody + i);
            if (dst) {
                out.sliderGetValueRva = dst;
                break;
            }
        }
    }
    if (!out.sliderGetValueRva) return DefocusUiTargets{};

    // 4. SliderSetValue: unique call in [lastRoCaller .. lastRoCaller + 0x2000) targeting [slGet+0x1000..+0x6000]
    static constexpr uint8_t kSlSetPro18[18] = {
        0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24,
        0x20, 0x48, 0x89, 0x4c, 0x24, 0x08, 0x57, 0x48, 0x83
    };
    if (lastRoCaller + 0x2000u < textEnd) {
        std::vector<uint8_t> vsWin(0x2000u);
        if (SafeCopyBytes(vsWin.data(), reinterpret_cast<const void*>(hostBase + lastRoCaller), vsWin.size())) {
            uintptr_t uniqueSet = 0;
            bool setAmbiguous = false;
            for (size_t i = 0; i + 5u <= vsWin.size(); ++i) {
                if (vsWin[i] != 0xe8u) continue;
                const uintptr_t dst = readRelTarget(lastRoCaller + i, vsWin.data() + i);
                if (dst >= out.sliderGetValueRva + 0x1000u && dst <= out.sliderGetValueRva + 0x6000u) {
                    uint8_t pro[18]{};
                    if (SafeCopyBytes(pro, reinterpret_cast<const void*>(hostBase + dst), sizeof(pro)) &&
                        std::memcmp(pro, kSlSetPro18, sizeof(kSlSetPro18)) == 0) {
                        if (uniqueSet == 0u) uniqueSet = dst;
                        else if (uniqueSet != dst) setAmbiguous = true;
                    }
                }
            }
            if (!setAmbiguous) out.sliderSetValueRva = uniqueSet;
        }
    }
    if (!out.sliderSetValueRva) return DefocusUiTargets{};

    // 5. ToolPropRowGetCheckBox: unique immediately preceding getter in [getCtrl-0x300 .. getCtrl-0x80)
    //    matching getCtrl's exact 16-byte prologue!
    uint8_t ctrlPro16[16]{};
    std::vector<uint8_t> cbWin(0x280u);
    if (SafeCopyBytes(ctrlPro16, reinterpret_cast<const void*>(hostBase + getCtrlRva), sizeof(ctrlPro16)) &&
        SafeCopyBytes(cbWin.data(), reinterpret_cast<const void*>(hostBase + getCtrlRva - 0x300u), cbWin.size())) {
        uint32_t cbHits = 0;
        for (size_t i = 0; i + 16u <= cbWin.size(); ++i) {
            if (std::memcmp(cbWin.data() + i, ctrlPro16, sizeof(ctrlPro16)) == 0) {
                out.rowGetCheckBoxRva = getCtrlRva - 0x300u + i;
                ++cbHits;
            }
        }
        if (cbHits != 1u) out.rowGetCheckBoxRva = 0;
    }
    if (!out.rowGetCheckBoxRva) return DefocusUiTargets{};

    // 6. OnSliderRowContextMenu: 2x 0xc34f in [gpdm-0x20000 .. gpdm-0x8000), walk back <=0x900 for CSP/UDM prologue
    static constexpr uint8_t kCtxCsp16[16] = {
        0x4c, 0x89, 0x4c, 0x24, 0x20, 0x48, 0x89, 0x54,
        0x24, 0x10, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54
    };
    static constexpr uint8_t kCtxUdm21[21] = {
        0x40, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56,
        0x41, 0x57, 0x48, 0x8d, 0xac, 0x24, 0x38, 0xff, 0xff, 0xff
    };
    const uintptr_t ctxScanBase = gpdmRva - 0x20000u;
    std::vector<uint8_t> ctxWin;
    try { ctxWin.resize(0x18000u); } catch (...) { return out; }
    if (SafeCopyBytes(ctxWin.data(), reinterpret_cast<const void*>(hostBase + ctxScanBase), ctxWin.size())) {
        uintptr_t firstC34f = 0;
        uint32_t c34fCount = 0;
        for (size_t i = 0; i + 4u <= ctxWin.size(); ++i) {
            if (ctxWin[i] == 0x4fu && ctxWin[i + 1] == 0xc3u && ctxWin[i + 2] == 0x00u && ctxWin[i + 3] == 0x00u) {
                if (firstC34f == 0u) firstC34f = ctxScanBase + i;
                ++c34fCount;
            }
        }
        if (c34fCount >= 2u && firstC34f > ctxScanBase + 0x900u) {
            const size_t backBeg = size_t(firstC34f - 0x900u - ctxScanBase);
            const size_t backEnd = size_t(firstC34f - ctxScanBase);
            uintptr_t lastHit = 0;
            size_t lastLen = 0;
            for (size_t i = backBeg; i + 16u <= backEnd; ++i) {
                if (std::memcmp(ctxWin.data() + i, kCtxCsp16, sizeof(kCtxCsp16)) == 0) {
                    lastHit = ctxScanBase + i;
                    lastLen = sizeof(kCtxCsp16);
                } else if (i + sizeof(kCtxUdm21) <= backEnd &&
                           std::memcmp(ctxWin.data() + i, kCtxUdm21, sizeof(kCtxUdm21)) == 0) {
                    lastHit = ctxScanBase + i;
                    lastLen = sizeof(kCtxUdm21);
                }
            }
            if (lastHit != 0u && lastLen >= 16u) {
                out.sliderCtxMenuRva   = lastHit;
                out.ctxMenuPrologueLen = lastLen;
                std::memcpy(out.ctxMenuPrologue, ctxWin.data() + size_t(lastHit - ctxScanBase), lastLen);
            }
        }
    }

    // 7. Native Copy submenu read-only wrap return sites + CopyVisibility / CopyValue handlers + scope atoms
    //    (anchored strictly to sliderCtxMenuRva & getPropDescMapWrapRva; verified 1-of-1 on CSP 5.2.1 & UDM 4.0.5)
    if (out.sliderCtxMenuRva && out.getPropDescMapWrapRva &&
        gpdmRva > textBegin + 0x50000u && gpdmRva + 0x20000u < textEnd) {
        static constexpr uint8_t kCopyVisPro21[21] = {
            0x48, 0x89, 0x5c, 0x24, 0x08, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55,
            0x41, 0x56, 0x41, 0x57, 0x48, 0x8d, 0x6c, 0x24, 0xd9
        };
        static constexpr uint8_t kCopyValPro20[20] = {
            0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10,
            0x48, 0x89, 0x7c, 0x24, 0x20, 0x55, 0x41, 0x56, 0x41, 0x57
        };
        const uintptr_t wBase = gpdmRva - 0x50000u;
        std::vector<uint8_t> wBuf;
        try { wBuf.resize(0x70000u); } catch (...) { return out; }
        if (SafeCopyBytes(wBuf.data(), reinterpret_cast<const void*>(hostBase + wBase), wBuf.size())) {
            std::vector<uintptr_t> ctxCallers;
            for (size_t i = 0; i + 5u <= wBuf.size(); ++i) {
                if (wBuf[i] == 0xe8u && readRelTarget(wBase + i, wBuf.data() + i) == out.sliderCtxMenuRva) {
                    ctxCallers.push_back(wBase + i);
                }
            }
            for (uintptr_t cc : ctxCallers) {
                const size_t cOff = size_t(cc - wBase);
                const size_t cEnd = (std::min)(wBuf.size(), cOff + 0x480u);
                std::vector<uintptr_t> ccWraps;
                for (size_t i = cOff + 5u; i + 5u <= cEnd; ++i) {
                    if (wBuf[i] != 0xe8u) continue;
                    const uintptr_t dst = readRelTarget(wBase + i, wBuf.data() + i);
                    if (dst == out.getPropDescMapWrapRva) {
                        ccWraps.push_back(wBase + i + 5u);
                    } else if (dst >= (wBase > 0x20000u ? wBase - 0x20000u : textBegin) && dst < gpdmRva) {
                        uint8_t pro[21]{};
                        if (SafeCopyBytes(pro, reinterpret_cast<const void*>(hostBase + dst), sizeof(pro))) {
                            if (std::memcmp(pro, kCopyVisPro21, sizeof(kCopyVisPro21)) == 0) {
                                out.copyVisibilityRva  = dst;
                                out.copyVisPrologueLen = sizeof(kCopyVisPro21);
                                std::memcpy(out.copyVisPrologue, pro, sizeof(kCopyVisPro21));
                            } else if (std::memcmp(pro, kCopyValPro20, sizeof(kCopyValPro20)) == 0) {
                                out.copyValueRva       = dst;
                                out.copyValPrologueLen = sizeof(kCopyValPro20);
                                std::memcpy(out.copyValPrologue, pro, sizeof(kCopyValPro20));
                            }
                        }
                    }
                }
                if (ccWraps.size() == 2u) {
                    out.wrapRetCopyVisRva    = ccWraps[0];
                    out.wrapRetCopyValDetRva = ccWraps[1];
                } else if (ccWraps.size() == 1u) {
                    out.wrapRetCopyValPropRva = ccWraps[0];
                }
            }

            auto extractScopeAtoms = [&](uintptr_t fnRva, uintptr_t& outGroupRva, uintptr_t& outAllRva) noexcept {
                if (!fnRva || fnRva < textBegin || fnRva + 0x260u >= textEnd) return;
                uint8_t fnBuf[0x260]{};
                if (!SafeCopyBytes(fnBuf, reinterpret_cast<const void*>(hostBase + fnRva), sizeof(fnBuf))) return;
                uintptr_t foundAtoms[4]{};
                uintptr_t foundGetId = 0;
                int nFound = 0;
                for (size_t i = 0; i + 12u <= sizeof(fnBuf) && nFound < 4; ++i) {
                    if (fnBuf[i] == 0x48u && fnBuf[i + 1] == 0x8du && fnBuf[i + 2] == 0x0du && fnBuf[i + 7] == 0xe8u) {
                        int32_t disp = 0;
                        std::memcpy(&disp, fnBuf + i + 3u, sizeof(disp));
                        const int64_t atomDst = int64_t(fnRva + i + 7u) + int64_t(disp);
                        const uintptr_t getIdDst = readRelTarget(fnRva + i + 7u, fnBuf + i + 7u);
                        if (atomDst > 0 && getIdDst != 0u) {
                            foundAtoms[nFound++] = uintptr_t(atomDst);
                            if (foundGetId == 0u) foundGetId = getIdDst;
                        }
                    }
                }
                if (nFound >= 2 && foundGetId != 0u) {
                    outGroupRva = foundAtoms[0];
                    outAllRva   = foundAtoms[1];
                    if (out.atomGetIdRva == 0u) out.atomGetIdRva = foundGetId;
                }
            };
            extractScopeAtoms(out.copyVisibilityRva, out.atomCopyVisGroupRva, out.atomCopyVisAllRva);
            extractScopeAtoms(out.copyValueRva, out.atomCopyValGroupRva, out.atomCopyValAllRva);
        }
    }
    return out;
}

// Dynamic 1-of-1 resolver for SoftCircleBuild's ONLY 2 callers: SetStrokeConfig & FlatCircleSetHardness.
// Both callers share an identical 15-byte RIP-free prologue on CSP 5.2.1 & UDM 4.0.5 (never hooks
// SoftCircleBuild directly because SoftCircleBuild loads __security_cookie via RIP-rel at +0x09!).
// Anchored strictly to Profile v2 guardMixMode2.rva (zero hardcoded RVAs).
struct SoftCircleCallersTarget {
    uintptr_t setStrokeConfigRva       = 0;
    uintptr_t flatCircleSetHardnessRva = 0;
    size_t    prologueLen              = 0;
    uint8_t   prologue[16]{};
};

SoftCircleCallersTarget ResolveSoftCircleTargetsDynamic(uintptr_t hostBase, uintptr_t mixMode2Rva) noexcept {
    SoftCircleCallersTarget out{};
    uintptr_t textBegin = 0, textEnd = 0;
    if (!hostBase || !mixMode2Rva || !GetHostTextRange(hostBase, textBegin, textEnd)) return out;
    if (mixMode2Rva < textBegin || mixMode2Rva + 0x40000u >= textEnd) return out;

    // 1. Locate SoftCircleBuild (1-of-1 in [mixMode2 .. mixMode2 + 0x40000))
    static constexpr uint8_t kSoftPro12[12] = {
        0x40, 0x53, 0x48, 0x81, 0xec, 0x90, 0x01, 0x00, 0x00, 0x48, 0x8b, 0x05
    };
    std::vector<uint8_t> softWin;
    try { softWin.resize(0x40000u); } catch (...) { return out; }
    if (!SafeCopyBytes(softWin.data(), reinterpret_cast<const void*>(hostBase + mixMode2Rva), softWin.size())) {
        return out;
    }
    uintptr_t softBuildRva = 0;
    uint32_t softHits = 0;
    for (size_t i = 0; i + 0x400u <= softWin.size(); ++i) {
        if (std::memcmp(softWin.data() + i, kSoftPro12, sizeof(kSoftPro12)) != 0) continue;
        uint32_t sqrtCnt = 0;
        bool has8000 = false;
        const uint8_t* body = softWin.data() + i;
        for (size_t j = 0x100u; j + 4u <= 0x400u; ++j) {
            if (body[j] == 0x66u && body[j + 1] == 0x0fu && body[j + 2] == 0x51u) ++sqrtCnt;
            if (body[j] == 0x00u && body[j + 1] == 0x80u && body[j + 2] == 0x00u && body[j + 3] == 0x00u) has8000 = true;
        }
        if (sqrtCnt >= 2u && has8000) {
            softBuildRva = mixMode2Rva + i;
            if (++softHits > 1u) return SoftCircleCallersTarget{};
        }
    }
    if (softHits != 1u || !softBuildRva) return out;

    // 2. Scan .text in 1 MiB chunks for ALL e8 callers of SoftCircleBuild, walking back to kCallerPro15
    static constexpr uint8_t kCallerPro15[15] = {
        0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74,
        0x24, 0x10, 0x57, 0x48, 0x83, 0xec, 0x20
    };
    constexpr size_t kChunkSize = 1024u * 1024u;
    std::vector<uint8_t> chunk;
    try { chunk.resize(kChunkSize + 16u); } catch (...) { return out; }

    uintptr_t strokeCfg = 0, flatCircle = 0;
    uint32_t strokeHits = 0, flatHits = 0;
    for (uintptr_t cur = textBegin; cur + 5u < textEnd; cur += kChunkSize) {
        const size_t avail = static_cast<size_t>((std::min)(uintptr_t(kChunkSize + 5u), textEnd - cur));
        if (avail < 5u) break;
        if (!SafeCopyBytes(chunk.data(), reinterpret_cast<const void*>(hostBase + cur), avail)) continue;
        const size_t scanLimit = (avail > kChunkSize) ? kChunkSize : (avail - 4u);
        for (size_t i = 0; i < scanLimit; ++i) {
            if (chunk[i] != 0xe8u) continue;
            int32_t rel = 0;
            std::memcpy(&rel, chunk.data() + i + 1u, sizeof(rel));
            if (int64_t(cur + i + 5u) + int64_t(rel) != int64_t(softBuildRva)) continue;
            const uintptr_t callRva = cur + i;
            if (callRva <= textBegin + 0x200u) continue;
            uint8_t back[0x200]{};
            if (!SafeCopyBytes(back, reinterpret_cast<const void*>(hostBase + callRva - 0x200u), sizeof(back))) continue;
            uintptr_t fnRva = 0;
            for (size_t b = sizeof(back) - sizeof(kCallerPro15); ; --b) {
                if (std::memcmp(back + b, kCallerPro15, sizeof(kCallerPro15)) == 0) {
                    fnRva = callRva - 0x200u + b;
                    break;
                }
                if (b == 0u) break;
            }
            if (!fnRva) continue;
            if (fnRva >= mixMode2Rva && fnRva < mixMode2Rva + 0x30000u) {
                if (strokeCfg != fnRva) { strokeCfg = fnRva; ++strokeHits; }
            } else {
                if (flatCircle != fnRva) { flatCircle = fnRva; ++flatHits; }
            }
        }
    }
    if (strokeHits == 1u) out.setStrokeConfigRva = strokeCfg;
    if (flatHits == 1u)   out.flatCircleSetHardnessRva = flatCircle;
    if (out.setStrokeConfigRva || out.flatCircleSetHardnessRva) {
        out.prologueLen = sizeof(kCallerPro15);
        std::memcpy(out.prologue, kCallerPro15, sizeof(kCallerPro15));
    }
    return out;
}

// Dynamic 1-of-1 resolver for BuildBrushProp (populates BrushProp hardness / intervalType / intervalFrac / intervalEffector).
// Verified 1-of-1 unique across entire .text on CSP 5.2.1 & UDM 4.0.5 with zero hardcoded RVAs and dynamically
// extracted struct offsets (zero hardcoded offsets, zero collision with CSPPlusCore / BrushSizeHud / BrushLab!).
struct BuildBrushPropTarget {
    uintptr_t rva             = 0;
    size_t    prologueLen     = 0;
    uint8_t   prologue[32]{};
    uint32_t  hardnessOff     = 0;
    uint32_t  intervalFracOff = 0;
    uint32_t  intervalEffOff  = 0;
    uint32_t  intervalTypeOff = 0;
};

BuildBrushPropTarget ResolveBuildBrushPropDynamic(uintptr_t hostBase) noexcept {
    BuildBrushPropTarget out{};
    uintptr_t textBegin = 0, textEnd = 0;
    if (!hostBase || !GetHostTextRange(hostBase, textBegin, textEnd)) return out;

    static constexpr uint8_t kPro15[15] = {
        0x48, 0x8b, 0xc4, 0x55, 0x53, 0x56, 0x57,
        0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57
    };
    static constexpr uint8_t kC350[4] = { 0x50, 0xc3, 0x00, 0x00 };
    static constexpr uint8_t kP406[4] = { 0x06, 0x04, 0x00, 0x00 };
    static constexpr uint8_t kP412[4] = { 0x12, 0x04, 0x00, 0x00 };
    static constexpr uint8_t kP410[4] = { 0x10, 0x04, 0x00, 0x00 };

    auto find4 = [](const uint8_t* p, size_t lo, size_t hi, const uint8_t pat[4]) noexcept -> size_t {
        if (lo + 4u > hi) return size_t(-1);
        for (size_t k = lo; k + 4u <= hi; ++k) {
            if (std::memcmp(p + k, pat, 4u) == 0) return k;
        }
        return size_t(-1);
    };
    auto findMovsdStoreOff = [](const uint8_t* p, size_t lo, size_t hi) noexcept -> uint32_t {
        if (lo + 8u > hi) return 0u;
        for (size_t k = lo; k + 8u <= hi; ++k) {
            if (p[k] == 0xf2u && p[k + 1] == 0x0fu && p[k + 2] == 0x11u && (p[k + 3] & 0xF8u) == 0x80u) {
                uint32_t disp = 0u;
                std::memcpy(&disp, p + k + 4u, sizeof(disp));
                return disp;
            }
        }
        return 0u;
    };

    constexpr size_t kChunkSize = 1024u * 1024u;
    constexpr size_t kBodyLen   = 0xB00u;
    std::vector<uint8_t> chunk;
    try { chunk.resize(kChunkSize + kBodyLen); } catch (...) { return out; }

    uint32_t hits = 0u;
    for (uintptr_t cur = textBegin; cur + 32u < textEnd; cur += kChunkSize) {
        const size_t avail = static_cast<size_t>((std::min)(uintptr_t(kChunkSize + kBodyLen), textEnd - cur));
        if (avail < kBodyLen) break;
        if (!SafeCopyBytes(chunk.data(), reinterpret_cast<const void*>(hostBase + cur), avail)) continue;
        const size_t scanLimit = (avail > kChunkSize) ? kChunkSize : (avail - kBodyLen);
        for (size_t i = 0; i < scanLimit; ++i) {
            if (chunk[i] != 0x48u || chunk[i + 1] != 0x8bu || chunk[i + 2] != 0xc4u) continue;
            if (std::memcmp(chunk.data() + i, kPro15, sizeof(kPro15)) != 0) continue;
            // Require RIP-free 29-byte prologue: kPro15 + `lea rbp, [rax - disp32]` (48 8d a8) + `sub rsp, imm32` (48 81 ec)
            if (chunk[i + 15] != 0x48u || chunk[i + 16] != 0x8du || chunk[i + 17] != 0xa8u ||
                chunk[i + 22] != 0x48u || chunk[i + 23] != 0x81u || chunk[i + 24] != 0xecu) {
                continue;
            }
            const uint8_t* body = chunk.data() + i;
            if (find4(body, 0x20u, 0x120u, kC350) == size_t(-1)) continue;
            const size_t p406 = find4(body, 0x400u, 0xA00u, kP406);
            if (p406 == size_t(-1)) continue;
            const size_t p412 = find4(body, p406 + 4u, (std::min)(size_t(0xA80u), p406 + 0x200u), kP412);
            if (p412 == size_t(-1)) continue;
            const size_t p410 = find4(body, p412 + 4u, (std::min)(size_t(0xAC0u), p412 + 0x100u), kP410);
            if (p410 == size_t(-1)) continue;

            const uint32_t hardOff = findMovsdStoreOff(body, p406, p412);
            const uint32_t fracOff = findMovsdStoreOff(body, p410, (std::min)(kBodyLen, p410 + 0x90u));
            if (hardOff == 0u || fracOff != hardOff + 8u) continue;

            uint32_t typeOff = 0u;
            const size_t tStart = (p412 >= 24u) ? (p412 - 24u) : 0u;
            for (size_t k = tStart; k + 7u <= p412; ++k) {
                if (body[k] == 0x48u && body[k + 1] == 0x8du && (body[k + 2] & 0xC0u) == 0x80u) {
                    uint32_t disp = 0u;
                    std::memcpy(&disp, body + k + 3u, sizeof(disp));
                    if (disp > fracOff && disp < fracOff + 0x100u) {
                        typeOff = disp;
                        break;
                    }
                }
            }
            if (!typeOff) continue;

            out.rva             = cur + i;
            out.prologueLen     = 29u;
            std::memcpy(out.prologue, body, 29u);
            out.hardnessOff     = hardOff;
            out.intervalFracOff = fracOff;
            out.intervalEffOff  = fracOff + 8u;
            out.intervalTypeOff = typeOff;
            if (++hits > 1u) return BuildBrushPropTarget{};
        }
    }
    return (hits == 1u) ? out : BuildBrushPropTarget{};
}

bool IsExtraCompositeEffectActive(const void* ep, bool isUdm) noexcept {
    if (!ep) return false;
    const int32_t mode164 = SafeLoadOr<int32_t>(ep, 0x164u, 0);
    if (!isUdm && mode164 == 1) {
        const uintptr_t sub = SafeLoadOr<uintptr_t>(ep, 0x168u, 0u);
        if (sub != 0) {
            const bool f24 = SafeLoadOr<int32_t>(reinterpret_cast<const void*>(sub), 0x24u, 0) != 0;
            const bool f08 = SafeLoadOr<int32_t>(reinterpret_cast<const void*>(sub), 0x08u, 0) > 0;
            return f24 && f08;
        }
    }
    return SafeLoadOr<int32_t>(ep, 0x18u, 0) != 0;
}

// ============================================================================
// Lightweight CPU Solid Brush Exact bristle-carry Bristle Shadow Cache
// Active for ALL CPU-fallback, Pure-Alpha, Ribbon, and BrushOptimize=OFF strokes!
// ============================================================================
struct CpuSelfMixShadowCache {
    static constexpr int32_t kTileShift = 8; // 256x256 tiles
    static constexpr int32_t kTileSize  = 1 << kTileShift;
    static constexpr size_t  kMaxTiles  = 64;

    struct Tile {
        std::vector<uint16_t> prevAlpha; // 65536 entries
        std::vector<uint32_t> colorBgr;  // 65536 entries: bit31=valid, [23:0]=B|(G<<8)|(R<<16)
        uint64_t lruSeq = 0;
    };

    std::mutex mutex;
    void*      lastComp      = nullptr;
    void*      lastBase      = nullptr;
    void*      lastStrokeA   = nullptr;
    uint32_t   lastEpoch     = 0;
    PaintMode  lastMode      = PaintMode::Normal;
    uint64_t   seq           = 0;
    ColorMixCadenceTracker    cadence{};
    ColorMixBristleCarryState exact{};
    std::unordered_map<uint64_t, Tile> tiles;

    void ClearLocked() {
        tiles.clear();
        lastComp    = nullptr;
        lastBase    = nullptr;
        lastStrokeA = nullptr;
        cadence.Reset();
        exact.Reset();
    }

    void SyncStrokeLocked(void* comp, void* baseReader, void* strokeAlphaReader,
                          uint32_t epoch, PaintMode mode) {
        if (comp != lastComp || baseReader != lastBase || strokeAlphaReader != lastStrokeA ||
            epoch != lastEpoch || mode != lastMode) {
            tiles.clear();
            lastComp    = comp;
            lastBase    = baseReader;
            lastStrokeA = strokeAlphaReader;
            lastEpoch   = epoch;
            lastMode    = mode;
            cadence.Reset();
            exact.Reset();
        }
    }

    static uint64_t MakeKey(int32_t tx, int32_t ty) noexcept {
        return (uint64_t(static_cast<uint32_t>(tx)) << 32) | uint64_t(static_cast<uint32_t>(ty));
    }

    Tile* TouchTileLocked(void* comp, void* baseReader, void* strokeAlphaReader,
                          uint32_t epoch, PaintMode mode, int32_t tx, int32_t ty) {
        SyncStrokeLocked(comp, baseReader, strokeAlphaReader, epoch, mode);
        const uint64_t key = MakeKey(tx, ty);
        auto it = tiles.find(key);
        if (it != tiles.end()) {
            it->second.lruSeq = ++seq;
            return &it->second;
        }
        if (tiles.size() >= kMaxTiles) {
            auto victim = tiles.begin();
            for (auto p = tiles.begin(); p != tiles.end(); ++p) {
                if (p->second.lruSeq < victim->second.lruSeq) victim = p;
            }
            tiles.erase(victim);
        }
        Tile t{};
        try {
            t.prevAlpha.assign(size_t(kTileSize) * size_t(kTileSize), 0u);
            t.colorBgr.assign(size_t(kTileSize) * size_t(kTileSize), 0u);
        } catch (...) {
            return nullptr;
        }
        t.lruSeq = ++seq;
        auto ins = tiles.emplace(key, std::move(t));
        return &ins.first->second;
    }
};

CpuSelfMixShadowCache gCpuShadowCache{};

// ============================================================================
// CPU Solid Brush StrokeToLayer Vivid/Deep Compositor (with Same-Stroke Self-Mix + NormTrans)
// ============================================================================
bool TryCpuColorMixStrokeToLayerImpl(void* comp, const int32_t* rect) noexcept {
    if (!comp || !rect || !gAccessorMoveTo || !gStlColorROff) return false;
    if (!gEnabled.load(std::memory_order_acquire) || !gStoreNonEmpty.load(std::memory_order_acquire)) return false;

    ColorMixBrushStateV2 st{};
    if (!QueryBrushStateV2(&st) || st.paintMode == 0u) return false;
    const PaintMode mode = SanitizePaintMode(st.paintMode);

    const int32_t rx0 = rect[0], ry0 = rect[1], rx1 = rect[2], ry1 = rect[3];
    if (rx0 >= rx1 || ry0 >= ry1) return true;

    void* destReader        = SafeLoadOr<void*>(comp, 0x60u, nullptr);
    void* baseReader        = SafeLoadOr<void*>(comp, 0x78u, nullptr);
    void* strokeAlphaReader = SafeLoadOr<void*>(comp, 0x160u, nullptr);
    if (!destReader || !strokeAlphaReader) return false;

    if (SafeLoadOr<int32_t>(comp, 0x180u, 1) != 0 ||
        SafeLoadOr<int32_t>(comp, 0x190u, 1) != 0 ||
        SafeLoadOr<int32_t>(comp, 0x194u, 1) != 0 ||
        SafeLoadOr<int32_t>(comp, 0x1a8u, 1) != 0 ||
        SafeLoadOr<int32_t>(comp, 0x1acu, 1) != 0 ||
        SafeLoadOr<int32_t>(comp, 0x1b8u, 1) != 0) {
        return false;
    }
    const void* extraObj = SafeLoadOr<const void*>(comp, 0x38u, nullptr);
    if (extraObj && IsExtraCompositeEffectActive(extraObj, gBinding.isUdmHost)) return false;

    const uint32_t fmtFlags = SafeLoadOr<uint32_t>(comp, 0x198u, 0u);
    if ((fmtFlags & 0x20u) == 0u) return false;
    const int32_t blendMode = SafeLoadOr<int32_t>(comp, 0x19cu, -1);
    if (blendMode != 0) return false;
    const int32_t opacity = SafeLoadOr<int32_t>(comp, 0x1a4u, 0);
    if (opacity <= 0 || opacity > 32768) return false;
    const uint32_t alphaWriteEnabled = (SafeLoadOr<int32_t>(comp, 0x1a0u, 0) != 0) ? 1u : 0u;

    const uint8_t constR = static_cast<uint8_t>(SafeLoadOr<uint32_t>(comp, gStlColorROff + 0u, 0u) & 0xFFu);
    const uint8_t constG = static_cast<uint8_t>(SafeLoadOr<uint32_t>(comp, gStlColorROff + 4u, 0u) & 0xFFu);
    const uint8_t constB = static_cast<uint8_t>(SafeLoadOr<uint32_t>(comp, gStlColorROff + 8u, 0u) & 0xFFu);

    void* strokeColorReader = SafeLoadOr<void*>(comp, 0x168u, nullptr);
    void* dualAlphaReader   = SafeLoadOr<void*>(comp, 0x170u, nullptr);
    void* acc178            = SafeLoadOr<void*>(comp, 0x178u, nullptr);
    const bool dualFlag       = (SafeLoadOr<int32_t>(comp, 0x184u, 0) != 0);
    const bool dualColorBlend = (SafeLoadOr<int32_t>(comp, 0x18cu, 0) != 0);
    const uint32_t dualMode   = SafeLoadOr<uint32_t>(comp, 0x188u, 0u);
    if (acc178 != nullptr) return false;
    bool dualActive = false;
    if (dualFlag || dualAlphaReader != nullptr) {
        if (!dualFlag || !dualAlphaReader || dualColorBlend || dualMode > 12u) return false;
        dualActive = true;
    }

    void* selMaskImg    = SafeLoadOr<void*>(comp, 0x140u, nullptr);
    void* selMaskReader = (selMaskImg != nullptr) ? SafeLoadOr<void*>(comp, 0x150u, nullptr) : nullptr;
    const int32_t maskOffX = SafeLoadOr<int32_t>(comp, 0x158u, 0);
    const int32_t maskOffY = SafeLoadOr<int32_t>(comp, 0x15cu, 0);

    const bool selfMixWanted = (st.flags & kStateFlagSelfMix) != 0u;
    const bool useShadow     = selfMixWanted;
    const int32_t rw = rx1 - rx0;
    const int32_t rh = ry1 - ry0;
    const bool rectEllipseGate = (rw > 0 && rh > 0 && rw <= 512 && rh <= 512);
    const float rectCx = 0.5f * float(rx0 + rx1);
    const float rectCy = 0.5f * float(ry0 + ry1);
    const float invHrx = rectEllipseGate ? (2.0f / float(rw)) : 0.0f;
    const float invHry = rectEllipseGate ? (2.0f / float(rh)) : 0.0f;
    ColorMixBrushStateExtV3 ext{};
    QueryBrushStateV3(&ext);
    const float colorMixing = GetColorMixing01(st);
    const float colorMixDilution = GetColorMixDilution01(ext);
    const float colorMixPersist  = GetColorMixPersistence01(st);
    const bool  colorMixSoftCap  = ResolveSoftOpaqueCap(st, /*isWatercolorTool=*/false);
    const bool  colorMixPresOp   = (alphaWriteEnabled == 0u);
    const bool  colorMixKeepOp   = (st.flags & kStateFlagKeepOpacity) != 0u;
    const bool  colorMixWcD0     = (ext.extFlags & kExtFlagWcD0Fill) != 0u;
    const float colorMixMinPress = GetColorMixMinPressure01(ext);
    const bool  colorMixPBlend   = (st.flags & kStateFlagPressureBlend) != 0u;
    const bool  colorMixPDilute  = (st.flags & kStateFlagPressureDilute) != 0u;
    const float colorMixPress    = Clamp01(float(opacity) * (1.0f / 32768.0f));
    bool cpuCadenceDue = false;
    bool cpuCadenceReset = false;
    float cpuCadenceSteps = 1.0f;
    double cpuSumPreR = 0.0, cpuSumPreG = 0.0, cpuSumPreB = 0.0, cpuSumA = 0.0;
    uint32_t cpuSampleCnt = 0u;
    uint8_t cpuFgR = constR, cpuFgG = constG, cpuFgB = constB;
    if ((st.flags & kStateFlagHasFg) != 0u) {
        cpuFgR = static_cast<uint8_t>((st.fgColorBgr >> 16) & 0xFFu);
        cpuFgG = static_cast<uint8_t>((st.fgColorBgr >> 8) & 0xFFu);
        cpuFgB = static_cast<uint8_t>(st.fgColorBgr & 0xFFu);
    }
    if (useShadow) {
        gCpuShadowCache.mutex.lock();
        gCpuShadowCache.SyncStrokeLocked(comp, baseReader, strokeAlphaReader, st.strokeResetEpoch, mode);
        const double diam = (std::max)(4.0, 0.5 * (double(rw) + double(rh)));
        const double cadenceD = CpuColorMixExactDabTracker::ResolveCadenceD(ext, diam);
        cpuCadenceDue = gCpuShadowCache.cadence.CheckDab(
            static_cast<uint32_t>(mode), st.strokeResetEpoch,
            double(rectCx), double(rectCy), diam, cpuCadenceReset, cpuCadenceSteps, cadenceD);
        if (cpuCadenceReset) {
            gCpuShadowCache.exact.Reset();
        }
    }

    bool ok = true;
    __try {
        for (int32_t curY = ry0; curY < ry1 && ok; ) {
            int32_t bandBottom = ry1;
            for (int32_t curX = rx0; curX < rx1 && ok; ) {
                gAccessorMoveTo(destReader, curX, curY);
                const auto* dp = CBytes(destReader);
                const auto* dCache = dp + 0x38u;
                auto* dAPtr = SafeLoadOr<uint8_t*>(dp, 0x58u, nullptr);
                auto* dCPtr = SafeLoadOr<uint8_t*>(dp, 0x60u, nullptr);
                const int32_t dL = SafeLoadOr<int32_t>(dCache, 0x38u, 0);
                const int32_t dT = SafeLoadOr<int32_t>(dCache, 0x3cu, 0);
                const int32_t dR = SafeLoadOr<int32_t>(dCache, 0x40u, 0);
                const int32_t dB = SafeLoadOr<int32_t>(dCache, 0x44u, 0);
                const int32_t dAStep = SafeLoadOr<int32_t>(dCache, 0x64u, 0);
                const int32_t dCStep = SafeLoadOr<int32_t>(dCache, 0x5cu, 0);
                const int32_t dAPitch = SafeLoadOr<int32_t>(dp, 0xa0u, 0);
                const int32_t dCPitch = SafeLoadOr<int32_t>(dp, 0x98u, 0);
                if (!dAPtr || !dCPtr || dAStep != 1 || dCStep != 4 ||
                    curX < dL || curY < dT || dR <= curX || dB <= curY) {
                    ok = false; break;
                }
                int32_t chunkX1 = (std::min)(rx1, dR);
                int32_t chunkY1 = (std::min)(ry1, dB);

                gAccessorMoveTo(strokeAlphaReader, curX, curY);
                const auto* sap = CBytes(strokeAlphaReader);
                const auto* saCache = sap + 0x38u;
                const auto* saPtr = SafeLoadOr<const uint8_t*>(sap, 0x58u, nullptr);
                const int32_t saL = SafeLoadOr<int32_t>(saCache, 0x38u, 0);
                const int32_t saT = SafeLoadOr<int32_t>(saCache, 0x3cu, 0);
                const int32_t saR = SafeLoadOr<int32_t>(saCache, 0x40u, 0);
                const int32_t saB = SafeLoadOr<int32_t>(saCache, 0x44u, 0);
                const int32_t saPitch = SafeLoadOr<int32_t>(sap, 0xa0u, 0);
                if (saPtr) {
                    const int32_t saStep = SafeLoadOr<int32_t>(saCache, 0x64u, 0);
                    if (saStep != 2 || curX < saL || curY < saT || saR <= curX || saB <= curY) {
                        ok = false; break;
                    }
                    chunkX1 = (std::min)(chunkX1, saR);
                    chunkY1 = (std::min)(chunkY1, saB);
                } else if (saR > curX && saB > curY) {
                    chunkX1 = (std::min)(chunkX1, saR);
                    chunkY1 = (std::min)(chunkY1, saB);
                }

                const uint8_t* scPtr = nullptr;
                int32_t scPitch = 0;
                if (strokeColorReader && saPtr) {
                    gAccessorMoveTo(strokeColorReader, curX, curY);
                    const auto* scp = CBytes(strokeColorReader);
                    const auto* scCache = scp + 0x38u;
                    scPtr = SafeLoadOr<const uint8_t*>(scp, 0x60u, nullptr);
                    const int32_t scL = SafeLoadOr<int32_t>(scCache, 0x38u, 0);
                    const int32_t scT = SafeLoadOr<int32_t>(scCache, 0x3cu, 0);
                    const int32_t scR = SafeLoadOr<int32_t>(scCache, 0x40u, 0);
                    const int32_t scB = SafeLoadOr<int32_t>(scCache, 0x44u, 0);
                    scPitch = SafeLoadOr<int32_t>(scp, 0x98u, 0);
                    if (scPtr) {
                        const int32_t scStep = SafeLoadOr<int32_t>(scCache, 0x5cu, 0);
                        if (scStep != 4 || curX < scL || curY < scT || scR <= curX || scB <= curY) {
                            ok = false; break;
                        }
                        chunkX1 = (std::min)(chunkX1, scR);
                        chunkY1 = (std::min)(chunkY1, scB);
                    } else if (scR > curX && scB > curY) {
                        chunkX1 = (std::min)(chunkX1, scR);
                        chunkY1 = (std::min)(chunkY1, scB);
                    }
                }

                const uint8_t* daPtr = nullptr;
                int32_t daPitch = 0;
                if (dualActive) {
                    gAccessorMoveTo(dualAlphaReader, curX, curY);
                    const auto* dap = CBytes(dualAlphaReader);
                    const auto* daCache = dap + 0x38u;
                    daPtr = SafeLoadOr<const uint8_t*>(dap, 0x58u, nullptr);
                    const int32_t daL = SafeLoadOr<int32_t>(daCache, 0x38u, 0);
                    const int32_t daT = SafeLoadOr<int32_t>(daCache, 0x3cu, 0);
                    const int32_t daR = SafeLoadOr<int32_t>(daCache, 0x40u, 0);
                    const int32_t daB = SafeLoadOr<int32_t>(daCache, 0x44u, 0);
                    daPitch = SafeLoadOr<int32_t>(dap, 0xa0u, 0);
                    if (daPtr) {
                        const int32_t daStep = SafeLoadOr<int32_t>(daCache, 0x64u, 0);
                        if (daStep != 2 || curX < daL || curY < daT || daR <= curX || daB <= curY) {
                            ok = false; break;
                        }
                        chunkX1 = (std::min)(chunkX1, daR);
                        chunkY1 = (std::min)(chunkY1, daB);
                    } else if (daR > curX && daB > curY) {
                        chunkX1 = (std::min)(chunkX1, daR);
                        chunkY1 = (std::min)(chunkY1, daB);
                    }
                }

                const uint8_t* mPtr = nullptr;
                int32_t mPitch = 0;
                bool maskFullyOutside = false;
                if (selMaskReader) {
                    const int32_t mx0 = curX - maskOffX;
                    const int32_t my0 = curY - maskOffY;
                    gAccessorMoveTo(selMaskReader, mx0, my0);
                    const auto* mp = CBytes(selMaskReader);
                    const auto* mCache = mp + 0x38u;
                    mPtr = SafeLoadOr<const uint8_t*>(mp, 0x58u, nullptr);
                    const int32_t mL = SafeLoadOr<int32_t>(mCache, 0x38u, 0);
                    const int32_t mT = SafeLoadOr<int32_t>(mCache, 0x3cu, 0);
                    const int32_t mR = SafeLoadOr<int32_t>(mCache, 0x40u, 0);
                    const int32_t mB = SafeLoadOr<int32_t>(mCache, 0x44u, 0);
                    if (!mPtr) {
                        if (mR > mx0 && mB > my0) {
                            chunkX1 = (std::min)(chunkX1, mR + maskOffX);
                            chunkY1 = (std::min)(chunkY1, mB + maskOffY);
                        }
                        maskFullyOutside = true;
                    } else {
                        const int32_t mStep = SafeLoadOr<int32_t>(mCache, 0x64u, 0);
                        mPitch = SafeLoadOr<int32_t>(mp, 0xa0u, 0);
                        if (mStep != 1 || mx0 < mL || my0 < mT || mR <= mx0 || mB <= my0) {
                            ok = false; break;
                        }
                        chunkX1 = (std::min)(chunkX1, mR + maskOffX);
                        chunkY1 = (std::min)(chunkY1, mB + maskOffY);
                    }
                }

                const uint8_t* bAPtr = nullptr;
                const uint8_t* bCPtr = nullptr;
                int32_t bAPitch = 0, bCPitch = 0;
                if (baseReader) {
                    gAccessorMoveTo(baseReader, curX, curY);
                    const auto* bp = CBytes(baseReader);
                    const auto* bCache = bp + 0x38u;
                    bAPtr = SafeLoadOr<const uint8_t*>(bp, 0x58u, nullptr);
                    bCPtr = SafeLoadOr<const uint8_t*>(bp, 0x60u, nullptr);
                    const int32_t bL = SafeLoadOr<int32_t>(bCache, 0x38u, 0);
                    const int32_t bT = SafeLoadOr<int32_t>(bCache, 0x3cu, 0);
                    const int32_t bR = SafeLoadOr<int32_t>(bCache, 0x40u, 0);
                    const int32_t bB = SafeLoadOr<int32_t>(bCache, 0x44u, 0);
                    if (bAPtr && bCPtr) {
                        const int32_t bAStep = SafeLoadOr<int32_t>(bCache, 0x64u, 0);
                        const int32_t bCStep = SafeLoadOr<int32_t>(bCache, 0x5cu, 0);
                        bAPitch = SafeLoadOr<int32_t>(bp, 0xa0u, 0);
                        bCPitch = SafeLoadOr<int32_t>(bp, 0x98u, 0);
                        if (bAStep != 1 || bCStep != 4 || curX < bL || curY < bT || bR <= curX || bB <= curY) {
                            ok = false; break;
                        }
                        chunkX1 = (std::min)(chunkX1, bR);
                        chunkY1 = (std::min)(chunkY1, bB);
                    } else if (bR > curX && bB > curY) {
                        chunkX1 = (std::min)(chunkX1, bR);
                        chunkY1 = (std::min)(chunkY1, bB);
                    }
                }

                // Clip chunk to 256x256 shadow tile boundary when CPU self-mix shadow is active
                CpuSelfMixShadowCache::Tile* shadowTile = nullptr;
                int32_t shadowBaseX = 0, shadowBaseY = 0;
                if (useShadow) {
                    const int32_t tx = curX >> CpuSelfMixShadowCache::kTileShift;
                    const int32_t ty = curY >> CpuSelfMixShadowCache::kTileShift;
                    shadowBaseX = tx << CpuSelfMixShadowCache::kTileShift;
                    shadowBaseY = ty << CpuSelfMixShadowCache::kTileShift;
                    chunkX1 = (std::min)(chunkX1, shadowBaseX + CpuSelfMixShadowCache::kTileSize);
                    chunkY1 = (std::min)(chunkY1, shadowBaseY + CpuSelfMixShadowCache::kTileSize);
                    shadowTile = gCpuShadowCache.TouchTileLocked(comp, baseReader, strokeAlphaReader, st.strokeResetEpoch, mode, tx, ty);
                }

                if (chunkX1 <= curX || chunkY1 <= curY) { ok = false; break; }
                bandBottom = (std::min)(bandBottom, chunkY1);

                const uint32_t subW = static_cast<uint32_t>(chunkX1 - curX);
                const uint32_t subH = static_cast<uint32_t>(chunkY1 - curY);
                const bool emptyStroke = maskFullyOutside || (!dualActive && !saPtr) || (dualActive && !saPtr && !daPtr);

                for (uint32_t dy = 0; dy < subH; ++dy) {
                    uint8_t* dstA = dAPtr + size_t(dy) * size_t(dAPitch);
                    uint8_t* dstC = dCPtr + size_t(dy) * size_t(dCPitch);
                    const uint8_t* baseA = bAPtr ? (bAPtr + size_t(dy) * size_t(bAPitch)) : nullptr;
                    const uint8_t* baseC = bCPtr ? (bCPtr + size_t(dy) * size_t(bCPitch)) : nullptr;
                    if (emptyStroke) {
                        if (baseA && baseC) {
                            if (dstA != baseA) std::memcpy(dstA, baseA, subW);
                            if (dstC != baseC) std::memcpy(dstC, baseC, size_t(subW) * 4u);
                        } else {
                            std::memset(dstA, 0, subW);
                            std::memset(dstC, 0, size_t(subW) * 4u);
                        }
                        continue;
                    }

                    const uint16_t* saRow = saPtr
                        ? reinterpret_cast<const uint16_t*>(saPtr + size_t(dy) * size_t(saPitch))
                        : nullptr;
                    const uint8_t* scRow = scPtr ? (scPtr + size_t(dy) * size_t(scPitch)) : nullptr;
                    const uint16_t* daRow = daPtr
                        ? reinterpret_cast<const uint16_t*>(daPtr + size_t(dy) * size_t(daPitch))
                        : nullptr;
                    const uint8_t* mRow = mPtr ? (mPtr + size_t(dy) * size_t(mPitch)) : nullptr;
                    const size_t shRowBase = shadowTile
                        ? size_t(curY + int32_t(dy) - shadowBaseY) * size_t(CpuSelfMixShadowCache::kTileSize) + size_t(curX - shadowBaseX)
                        : 0u;

                    for (uint32_t dx = 0; dx < subW; ++dx) {
                        const uint16_t sa15 = saRow ? saRow[dx] : 0u;
                        const uint16_t da15 = daRow ? daRow[dx] : 0u;
                        uint32_t baseBgra = 0u;
                        if (baseA && baseC) {
                            const size_t bi = size_t(dx) * 4u;
                            baseBgra = uint32_t(baseC[bi + 0u])
                                     | (uint32_t(baseC[bi + 1u]) << 8)
                                     | (uint32_t(baseC[bi + 2u]) << 16)
                                     | (uint32_t(baseA[dx]) << 24);
                        }
                        if ((!dualActive && sa15 == 0u) || (dualActive && sa15 == 0u && da15 == 0u)) {
                            if (shadowTile) {
                                shadowTile->prevAlpha[shRowBase + dx] = 0u;
                                shadowTile->colorBgr[shRowBase + dx]  = 0u;
                            }
                            const size_t di = size_t(dx) * 4u;
                            dstA[dx] = static_cast<uint8_t>(baseBgra >> 24);
                            dstC[di + 0u] = static_cast<uint8_t>(baseBgra & 0xFFu);
                            dstC[di + 1u] = static_cast<uint8_t>((baseBgra >> 8) & 0xFFu);
                            dstC[di + 2u] = static_cast<uint8_t>((baseBgra >> 16) & 0xFFu);
                            continue;
                        }
                        uint8_t rawR = constR, rawG = constG, rawB = constB;
                        bool hasGpuTipColor = false;
                        bool gpuBaseKnown = true;
                        if (scRow && sa15 != 0u) {
                            const size_t si = size_t(dx) * 4u;
                            rawB = scRow[si + 0u];
                            rawG = scRow[si + 1u];
                            rawR = scRow[si + 2u];
                            if (selfMixWanted && (scRow[si + 3u] & 0x80u) != 0u) {
                                hasGpuTipColor = true;
                                gpuBaseKnown = (scRow[si + 3u] & 0x40u) != 0u;
                            }
                        }

                        uint8_t paintR = rawR, paintG = rawG, paintB = rawB;
                        PaintMode effCompositeMode = mode;
                        if (hasGpuTipColor) {
                            // GPU already executed exact bristle-carry model bristle mixing into tilePool.y!
                            effCompositeMode = PaintMode::Normal;
                            const uint8_t bA8 = static_cast<uint8_t>(baseBgra >> 24);
                            if (!gpuBaseKnown && bA8 != 0u) {
                                ComputeColorMixDab0Color8(
                                    paintR, paintG, paintB,
                                    static_cast<uint8_t>((baseBgra >> 16) & 0xFFu),
                                    static_cast<uint8_t>((baseBgra >> 8) & 0xFFu),
                                    static_cast<uint8_t>(baseBgra & 0xFFu),
                                    bA8, mode, colorMixing, paintR, paintG, paintB,
                                    colorMixSoftCap, colorMixDilution, 1.0f, colorMixPresOp);
                            }
                        } else if (selfMixWanted && shadowTile && sa15 != 0u) {
                            // CPU-only Solid Brush fallback: exact bristle-carry model bristle carry!
                            const size_t shIdx = shRowBase + dx;
                            const uint16_t prevA = shadowTile->prevAlpha[shIdx];
                            const uint32_t prevCol = shadowTile->colorBgr[shIdx];
                            bool inside = true;
                            if (rectEllipseGate) {
                                const float ex = (float(curX + int32_t(dx)) + 0.5f - rectCx) * invHrx;
                                const float ey = (float(curY + int32_t(dy)) + 0.5f - rectCy) * invHry;
                                inside = (ex * ex + ey * ey) <= 1.0f;
                            }
                            // Sample pre-update over(shadow, base) into per-call bristle-carry footprint accumulator
                            if (inside && (((curX + int32_t(dx)) & 1) == 0) && (((curY + int32_t(dy)) & 1) == 0)) {
                                const float sAf = (float(prevA) * (1.0f / 32768.0f)) * (float(opacity) * (1.0f / 32768.0f));
                                const float sRf = ((prevCol & 0x80000000u) != 0u ? float((prevCol >> 16) & 0xFFu) : float(rawR)) * (1.0f / 255.0f);
                                const float sGf = ((prevCol & 0x80000000u) != 0u ? float((prevCol >> 8) & 0xFFu)  : float(rawG)) * (1.0f / 255.0f);
                                const float sBf = ((prevCol & 0x80000000u) != 0u ? float(prevCol & 0xFFu)          : float(rawB)) * (1.0f / 255.0f);
                                const float bAf = float(baseBgra >> 24) * (1.0f / 255.0f);
                                const float bRf = float((baseBgra >> 16) & 0xFFu) * (1.0f / 255.0f);
                                const float bGf = float((baseBgra >> 8) & 0xFFu) * (1.0f / 255.0f);
                                const float bBf = float(baseBgra & 0xFFu) * (1.0f / 255.0f);
                                float cA = sAf + bAf * (1.0f - sAf);
                                const float bW = bAf * (1.0f - sAf);
                                float cR = sRf * sAf + bRf * bW;
                                float cG = sGf * sAf + bGf * bW;
                                float cB = sBf * sAf + bBf * bW;
                                // Exact bristle-carry model threshold replacement
                                float threshA = 1.0f / 128.0f;
                                float subR = 0.0f, subG = 0.0f, subB = 0.0f, subA = 0.0f;
                                if (colorMixKeepOp && gCpuShadowCache.exact.hasPrev) {
                                    threshA = 0.75f * gCpuShadowCache.exact.prevAAvg;
                                    subR = gCpuShadowCache.exact.prevCPreR;
                                    subG = gCpuShadowCache.exact.prevCPreG;
                                    subB = gCpuShadowCache.exact.prevCPreB;
                                    subA = gCpuShadowCache.exact.prevAAvg;
                                } else if (colorMixWcD0 && gCpuShadowCache.exact.hasPrev && colorMixDilution <= 1e-4f) {
                                    subR = gCpuShadowCache.exact.prevOutR;
                                    subG = gCpuShadowCache.exact.prevOutG;
                                    subB = gCpuShadowCache.exact.prevOutB;
                                    subA = gCpuShadowCache.exact.prevOutA;
                                }
                                if (cA <= threshA) {
                                    cR = subR; cG = subG; cB = subB; cA = subA;
                                }
                                cpuSumA    += cA;
                                cpuSumPreR += cR;
                                cpuSumPreG += cG;
                                cpuSumPreB += cB;
                                ++cpuSampleCnt;
                            }
                            uint8_t curTipR = cpuFgR, curTipG = cpuFgG, curTipB = cpuFgB;
                            uint32_t tipOutA15 = 32768u;
                            if (gCpuShadowCache.exact.valid) {
                                curTipB = static_cast<uint8_t>(gCpuShadowCache.exact.paintBgr & 0xFFu);
                                curTipG = static_cast<uint8_t>((gCpuShadowCache.exact.paintBgr >> 8) & 0xFFu);
                                curTipR = static_cast<uint8_t>((gCpuShadowCache.exact.paintBgr >> 16) & 0xFFu);
                                tipOutA15 = gCpuShadowCache.exact.paintAlpha15;
                            } else {
                                const uint8_t bA8 = static_cast<uint8_t>(baseBgra >> 24);
                                ComputeColorMixDab0Color8(
                                    cpuFgR, cpuFgG, cpuFgB,
                                    static_cast<uint8_t>((baseBgra >> 16) & 0xFFu),
                                    static_cast<uint8_t>((baseBgra >> 8) & 0xFFu),
                                    static_cast<uint8_t>(baseBgra & 0xFFu),
                                    bA8, mode, colorMixing, curTipR, curTipG, curTipB,
                                    colorMixSoftCap, colorMixDilution, 1.0f, colorMixPresOp,
                                    colorMixPress, colorMixMinPress, colorMixPBlend, colorMixPDilute, &tipOutA15);
                            }
                            // Preserve tip dual-color / RGBA offset relative to fg
                            const int32_t tR = (std::max)(0, (std::min)(255, int32_t(rawR) + int32_t(curTipR) - int32_t(cpuFgR)));
                            const int32_t tG = (std::max)(0, (std::min)(255, int32_t(rawG) + int32_t(curTipG) - int32_t(cpuFgG)));
                            const int32_t tB = (std::max)(0, (std::min)(255, int32_t(rawB) + int32_t(curTipB) - int32_t(cpuFgB)));
                            if (prevA == 0u || (prevCol & 0x80000000u) == 0u || sa15 < prevA) {
                                paintR = static_cast<uint8_t>(tR);
                                paintG = static_cast<uint8_t>(tG);
                                paintB = static_cast<uint8_t>(tB);
                            } else {
                                const uint32_t oB = prevCol & 0xFFu;
                                const uint32_t oG = (prevCol >> 8) & 0xFFu;
                                const uint32_t oR = (prevCol >> 16) & 0xFFu;
                                uint32_t w = 0u;
                                if (sa15 > prevA) {
                                    w = (uint32_t(sa15 - prevA) * 32768u) / uint32_t(sa15);
                                } else if (inside && cpuCadenceDue) {
                                    w = 11468u; // ~0.35 smooth overlap blend per 0.125D cadence
                                }
                                paintR = static_cast<uint8_t>(MixChannelColorMixU8(oR, static_cast<uint32_t>(tR), w));
                                paintG = static_cast<uint8_t>(MixChannelColorMixU8(oG, static_cast<uint32_t>(tG), w));
                                paintB = static_cast<uint8_t>(MixChannelColorMixU8(oB, static_cast<uint32_t>(tB), w));
                            }
                            shadowTile->prevAlpha[shIdx] = sa15;
                            shadowTile->colorBgr[shIdx]  = 0x80000000u | uint32_t(paintB) | (uint32_t(paintG) << 8) | (uint32_t(paintR) << 16);
                            effCompositeMode = PaintMode::Normal;
                            if (tipOutA15 < 32768u) {
                                // Apply Dilution outA15 cleanly to stroke alpha
                                const uint16_t dilSa15 = static_cast<uint16_t>((uint32_t(sa15) * tipOutA15 + 16384u) >> 15);
                                const uint8_t mByte = mRow ? mRow[dx] : 255u;
                                const uint32_t outPx = ComputeColorMixStrokeToLayerPixel(
                                    dilSa15, baseBgra, paintR, paintG, paintB, effCompositeMode,
                                    static_cast<uint32_t>(opacity), alphaWriteEnabled,
                                    mRow != nullptr, mByte, dualActive, da15, dualMode);
                                const size_t di = size_t(dx) * 4u;
                                dstA[dx] = static_cast<uint8_t>(outPx >> 24);
                                dstC[di + 0u] = static_cast<uint8_t>(outPx & 0xFFu);
                                dstC[di + 1u] = static_cast<uint8_t>((outPx >> 8) & 0xFFu);
                                dstC[di + 2u] = static_cast<uint8_t>((outPx >> 16) & 0xFFu);
                                continue;
                            }
                        }

                        const uint8_t mByte = mRow ? mRow[dx] : 255u;
                        const uint32_t outPx = ComputeColorMixStrokeToLayerPixel(
                            sa15, baseBgra, paintR, paintG, paintB, effCompositeMode,
                            static_cast<uint32_t>(opacity), alphaWriteEnabled,
                            mRow != nullptr, mByte, dualActive, da15, dualMode);
                        const size_t di = size_t(dx) * 4u;
                        dstA[dx] = static_cast<uint8_t>(outPx >> 24);
                        dstC[di + 0u] = static_cast<uint8_t>(outPx & 0xFFu);
                        dstC[di + 1u] = static_cast<uint8_t>((outPx >> 8) & 0xFFu);
                        dstC[di + 2u] = static_cast<uint8_t>((outPx >> 16) & 0xFFu);
                    }
                }
                curX = chunkX1;
            }
            if (!ok || bandBottom <= curY) break;
            curY = bandBottom;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
    }
    if (useShadow) {
        if (ok && (cpuCadenceDue || !gCpuShadowCache.exact.valid) && cpuSampleCnt > 0u) {
            const float invC = 1.0f / float(cpuSampleCnt);
            ColorMixTipStepConfig cfg{};
            cfg.softOpaqueCap    = colorMixSoftCap;
            cfg.pressure         = colorMixPress;
            cfg.minPressure      = colorMixMinPress;
            cfg.pressureBlend    = colorMixPBlend;
            cfg.pressureDilute   = colorMixPDilute;
            cfg.preserveOpacity  = colorMixPresOp;
            cfg.keepOpacity      = colorMixKeepOp;
            cfg.wcD0Fill         = colorMixWcD0;
            cfg.maxAlpha         = 1.0f;
            cfg.useColorMixBatchPers = true;
            gCpuShadowCache.exact.AdvanceFromAverage(
                float(cpuFgR) * (1.0f / 255.0f), float(cpuFgG) * (1.0f / 255.0f), float(cpuFgB) * (1.0f / 255.0f),
                static_cast<float>(cpuSumA * invC),
                static_cast<float>(cpuSumPreR * invC),
                static_cast<float>(cpuSumPreG * invC),
                static_cast<float>(cpuSumPreB * invC),
                mode, colorMixing, colorMixDilution, colorMixPersist, cpuCadenceSteps, cfg);
        }
        gCpuShadowCache.mutex.unlock();
    }
    return ok;
}

// ============================================================================
// Universal CPU Post-Pass for "通常化透明像素" across ALL 26 Native CSP Blend Modes
// Runs strictly AFTER origStrokeToLayer(comp, rect).
// Uses exact binary-verified ClassifyNormTransBlendMode(blendMode) (NEVER the broken
// dstA > bA heuristic that froze anti-aliased dab rims into white-bordered circles and
// skipped all 10 white-matting / wrong-blank modes 5, 16..22, 26, 36!):
//   - baseA == 255: 0-LSB untouched native CSP output
//   - baseA == 0:   unconditional Normal landing (srcRGB, outA = a), 100% idempotent across dabs
//   - 0 < baseA < 255:
//       * NativePostBlend (3, 6..15, 23..25): exact Porter-Duff over origStrokeToLayer's un-matted dstC
//       * UnmattedExact (1, 4, 5, 16..22, 26, 36): exact un-matted B(baseC, srcC) -> Porter-Duff
// ============================================================================
bool PostApplyCpuNormTransImpl(void* comp, const int32_t* rect) noexcept {
    if (!comp || !rect || !gAccessorMoveTo || !gStlColorROff) return false;
    if (!gEnabled.load(std::memory_order_acquire) || !gNormTransNonEmpty.load(std::memory_order_acquire)) return false;

    ColorMixBrushStateV2 st{};
    if (!QueryBrushStateV2(&st) || (st.flags & kStateFlagNormTrans) == 0u ||
        (st.flags & kStateFlagTransparentFg) != 0u) {
        return false;
    }

    const int32_t rx0 = rect[0], ry0 = rect[1], rx1 = rect[2], ry1 = rect[3];
    if (rx0 >= rx1 || ry0 >= ry1) return true;

    const uint32_t fmtFlags = SafeLoadOr<uint32_t>(comp, 0x198u, 0u);
    if ((fmtFlags & 0x20u) == 0u) return false;
    const int32_t blendMode = SafeLoadOr<int32_t>(comp, 0x19cu, -1);
    const NormTransBlendKind kind = ClassifyNormTransBlendMode(blendMode);
    if (kind == NormTransBlendKind::None) return false;
    if (SafeLoadOr<int32_t>(comp, 0x1a0u, 0) == 0) return false; // Lock Transparent Pixels -> respect lock!
    const int32_t opacity = SafeLoadOr<int32_t>(comp, 0x1a4u, 0);
    if (opacity <= 0 || opacity > 32768) return false;

    void* destReader        = SafeLoadOr<void*>(comp, 0x60u, nullptr);
    void* baseReader        = SafeLoadOr<void*>(comp, 0x78u, nullptr);
    void* strokeAlphaReader = SafeLoadOr<void*>(comp, 0x160u, nullptr);
    if (!destReader || !strokeAlphaReader) return false;

    const uint8_t constR = static_cast<uint8_t>(SafeLoadOr<uint32_t>(comp, gStlColorROff + 0u, 0u) & 0xFFu);
    const uint8_t constG = static_cast<uint8_t>(SafeLoadOr<uint32_t>(comp, gStlColorROff + 4u, 0u) & 0xFFu);
    const uint8_t constB = static_cast<uint8_t>(SafeLoadOr<uint32_t>(comp, gStlColorROff + 8u, 0u) & 0xFFu);

    void* strokeColorReader = SafeLoadOr<void*>(comp, 0x168u, nullptr);
    void* dualAlphaReader   = SafeLoadOr<void*>(comp, 0x170u, nullptr);
    const bool dualFlag     = (SafeLoadOr<int32_t>(comp, 0x184u, 0) != 0);
    const bool dualColorBld = (SafeLoadOr<int32_t>(comp, 0x18cu, 0) != 0);
    const uint32_t dualMode = SafeLoadOr<uint32_t>(comp, 0x188u, 0u);
    const bool dualActive   = (dualFlag && dualAlphaReader != nullptr && !dualColorBld && dualMode <= 12u);

    void* selMaskImg    = SafeLoadOr<void*>(comp, 0x140u, nullptr);
    void* selMaskReader = (selMaskImg != nullptr) ? SafeLoadOr<void*>(comp, 0x150u, nullptr) : nullptr;
    const int32_t maskOffX = SafeLoadOr<int32_t>(comp, 0x158u, 0);
    const int32_t maskOffY = SafeLoadOr<int32_t>(comp, 0x15cu, 0);

    bool ok = true;
    __try {
        for (int32_t curY = ry0; curY < ry1 && ok; ) {
            int32_t bandBottom = ry1;
            for (int32_t curX = rx0; curX < rx1 && ok; ) {
                gAccessorMoveTo(destReader, curX, curY);
                const auto* dp = CBytes(destReader);
                const auto* dCache = dp + 0x38u;
                auto* dAPtr = SafeLoadOr<uint8_t*>(dp, 0x58u, nullptr);
                auto* dCPtr = SafeLoadOr<uint8_t*>(dp, 0x60u, nullptr);
                const int32_t dL = SafeLoadOr<int32_t>(dCache, 0x38u, 0);
                const int32_t dT = SafeLoadOr<int32_t>(dCache, 0x3cu, 0);
                const int32_t dR = SafeLoadOr<int32_t>(dCache, 0x40u, 0);
                const int32_t dB = SafeLoadOr<int32_t>(dCache, 0x44u, 0);
                const int32_t dAStep = SafeLoadOr<int32_t>(dCache, 0x64u, 0);
                const int32_t dCStep = SafeLoadOr<int32_t>(dCache, 0x5cu, 0);
                const int32_t dAPitch = SafeLoadOr<int32_t>(dp, 0xa0u, 0);
                const int32_t dCPitch = SafeLoadOr<int32_t>(dp, 0x98u, 0);
                if (!dAPtr || !dCPtr || dAStep != 1 || dCStep != 4 ||
                    curX < dL || curY < dT || dR <= curX || dB <= curY) {
                    ok = false; break;
                }
                int32_t chunkX1 = (std::min)(rx1, dR);
                int32_t chunkY1 = (std::min)(ry1, dB);

                gAccessorMoveTo(strokeAlphaReader, curX, curY);
                const auto* sap = CBytes(strokeAlphaReader);
                const auto* saCache = sap + 0x38u;
                const auto* saPtr = SafeLoadOr<const uint8_t*>(sap, 0x58u, nullptr);
                const int32_t saL = SafeLoadOr<int32_t>(saCache, 0x38u, 0);
                const int32_t saT = SafeLoadOr<int32_t>(saCache, 0x3cu, 0);
                const int32_t saR = SafeLoadOr<int32_t>(saCache, 0x40u, 0);
                const int32_t saB = SafeLoadOr<int32_t>(saCache, 0x44u, 0);
                const int32_t saPitch = SafeLoadOr<int32_t>(sap, 0xa0u, 0);
                if (saPtr) {
                    if (SafeLoadOr<int32_t>(saCache, 0x64u, 0) != 2 || curX < saL || curY < saT || saR <= curX || saB <= curY) {
                        ok = false; break;
                    }
                    chunkX1 = (std::min)(chunkX1, saR);
                    chunkY1 = (std::min)(chunkY1, saB);
                } else if (saR > curX && saB > curY) {
                    chunkX1 = (std::min)(chunkX1, saR);
                    chunkY1 = (std::min)(chunkY1, saB);
                }

                const uint8_t* scPtr = nullptr;
                int32_t scPitch = 0;
                int32_t scStep = 0;
                if (strokeColorReader && saPtr) {
                    gAccessorMoveTo(strokeColorReader, curX, curY);
                    const auto* scp = CBytes(strokeColorReader);
                    const auto* scCache = scp + 0x38u;
                    scPtr = SafeLoadOr<const uint8_t*>(scp, 0x60u, nullptr);
                    const int32_t scR = SafeLoadOr<int32_t>(scCache, 0x40u, 0);
                    const int32_t scB = SafeLoadOr<int32_t>(scCache, 0x44u, 0);
                    scPitch = SafeLoadOr<int32_t>(scp, 0x98u, 0);
                    const int32_t step = SafeLoadOr<int32_t>(scCache, 0x5cu, 0);
                    if (scPtr && (step == 4 || step == 8) && scR > curX && scB > curY) {
                        scStep = step;
                        chunkX1 = (std::min)(chunkX1, scR);
                        chunkY1 = (std::min)(chunkY1, scB);
                    } else {
                        scPtr = nullptr;
                    }
                }

                const uint8_t* daPtr = nullptr;
                int32_t daPitch = 0;
                if (dualActive) {
                    gAccessorMoveTo(dualAlphaReader, curX, curY);
                    const auto* dap = CBytes(dualAlphaReader);
                    const auto* daCache = dap + 0x38u;
                    daPtr = SafeLoadOr<const uint8_t*>(dap, 0x58u, nullptr);
                    const int32_t daR = SafeLoadOr<int32_t>(daCache, 0x40u, 0);
                    const int32_t daB = SafeLoadOr<int32_t>(daCache, 0x44u, 0);
                    daPitch = SafeLoadOr<int32_t>(dap, 0xa0u, 0);
                    if (daPtr && SafeLoadOr<int32_t>(daCache, 0x64u, 0) == 2 && daR > curX && daB > curY) {
                        chunkX1 = (std::min)(chunkX1, daR);
                        chunkY1 = (std::min)(chunkY1, daB);
                    } else {
                        daPtr = nullptr;
                    }
                }

                const uint8_t* mPtr = nullptr;
                int32_t mPitch = 0;
                bool maskFullyOutside = false;
                if (selMaskReader) {
                    const int32_t mx0 = curX - maskOffX;
                    const int32_t my0 = curY - maskOffY;
                    gAccessorMoveTo(selMaskReader, mx0, my0);
                    const auto* mp = CBytes(selMaskReader);
                    const auto* mCache = mp + 0x38u;
                    mPtr = SafeLoadOr<const uint8_t*>(mp, 0x58u, nullptr);
                    const int32_t mR = SafeLoadOr<int32_t>(mCache, 0x40u, 0);
                    const int32_t mB = SafeLoadOr<int32_t>(mCache, 0x44u, 0);
                    if (!mPtr) {
                        if (mR > mx0 && mB > my0) {
                            chunkX1 = (std::min)(chunkX1, mR + maskOffX);
                            chunkY1 = (std::min)(chunkY1, mB + maskOffY);
                        }
                        maskFullyOutside = true;
                    } else if (SafeLoadOr<int32_t>(mCache, 0x64u, 0) == 1 && mR > mx0 && mB > my0) {
                        mPitch = SafeLoadOr<int32_t>(mp, 0xa0u, 0);
                        chunkX1 = (std::min)(chunkX1, mR + maskOffX);
                        chunkY1 = (std::min)(chunkY1, mB + maskOffY);
                    } else {
                        ok = false; break;
                    }
                }

                const uint8_t* bAPtr = nullptr;
                const uint8_t* bCPtr = nullptr;
                int32_t bAPitch = 0, bCPitch = 0;
                if (baseReader) {
                    gAccessorMoveTo(baseReader, curX, curY);
                    const auto* bp = CBytes(baseReader);
                    const auto* bCache = bp + 0x38u;
                    bAPtr = SafeLoadOr<const uint8_t*>(bp, 0x58u, nullptr);
                    bCPtr = SafeLoadOr<const uint8_t*>(bp, 0x60u, nullptr);
                    const int32_t bR = SafeLoadOr<int32_t>(bCache, 0x40u, 0);
                    const int32_t bB = SafeLoadOr<int32_t>(bCache, 0x44u, 0);
                    if (bAPtr && SafeLoadOr<int32_t>(bCache, 0x64u, 0) == 1 && bR > curX && bB > curY) {
                        bAPitch = SafeLoadOr<int32_t>(bp, 0xa0u, 0);
                        if (bCPtr && SafeLoadOr<int32_t>(bCache, 0x5cu, 0) == 4) {
                            bCPitch = SafeLoadOr<int32_t>(bp, 0x98u, 0);
                        } else {
                            bCPtr = nullptr;
                        }
                        chunkX1 = (std::min)(chunkX1, bR);
                        chunkY1 = (std::min)(chunkY1, bB);
                    } else if (bR > curX && bB > curY) {
                        bAPtr = nullptr;
                        bCPtr = nullptr;
                        chunkX1 = (std::min)(chunkX1, bR);
                        chunkY1 = (std::min)(chunkY1, bB);
                    } else {
                        bAPtr = nullptr;
                        bCPtr = nullptr;
                    }
                }

                if (chunkX1 <= curX || chunkY1 <= curY) { ok = false; break; }
                bandBottom = (std::min)(bandBottom, chunkY1);

                const uint32_t subW = static_cast<uint32_t>(chunkX1 - curX);
                const uint32_t subH = static_cast<uint32_t>(chunkY1 - curY);
                const bool emptyStroke = maskFullyOutside || (!dualActive && !saPtr) || (dualActive && !saPtr && !daPtr);
                if (!emptyStroke) {
                    const bool useUnmattedExact = (kind == NormTransBlendKind::UnmattedExact);
                    const bool useNonTs = ((st.flags & kStateFlagNormTransNonTs) != 0u) &&
                                          IsColorMixSpecialNonTsBlendMode(blendMode);
                    for (uint32_t dy = 0; dy < subH; ++dy) {
                        uint8_t* dstA = dAPtr + size_t(dy) * size_t(dAPitch);
                        uint8_t* dstC = dCPtr + size_t(dy) * size_t(dCPitch);
                        const uint8_t* baseA = bAPtr ? (bAPtr + size_t(dy) * size_t(bAPitch)) : nullptr;
                        const uint8_t* baseC = bCPtr ? (bCPtr + size_t(dy) * size_t(bCPitch)) : nullptr;
                        const uint16_t* saRow = saPtr
                            ? reinterpret_cast<const uint16_t*>(saPtr + size_t(dy) * size_t(saPitch)) : nullptr;
                        const uint8_t* scRow = scPtr ? (scPtr + size_t(dy) * size_t(scPitch)) : nullptr;
                        const uint16_t* daRow = daPtr
                            ? reinterpret_cast<const uint16_t*>(daPtr + size_t(dy) * size_t(daPitch)) : nullptr;
                        const uint8_t* mRow = mPtr ? (mPtr + size_t(dy) * size_t(mPitch)) : nullptr;

                        for (uint32_t dx = 0; dx < subW; ++dx) {
                            const uint8_t bA = baseA ? baseA[dx] : 0u;
                            if (!useNonTs && bA == 255u) continue; // 0-LSB native CSP output preserved in [TS] mode!

                            const uint16_t sa15 = saRow ? saRow[dx] : 0u;
                            const uint16_t da15 = daRow ? daRow[dx] : 0u;
                            if ((!dualActive && sa15 == 0u) || (dualActive && sa15 == 0u && da15 == 0u)) continue;

                            uint32_t a15 = (uint32_t(sa15) * uint32_t(opacity)) >> 15;
                            if (dualActive) {
                                const uint32_t a2 = (uint32_t(da15) * uint32_t(opacity)) >> 15;
                                a15 = CombineDualBrushAlpha(a15, a2, uint32_t(opacity), dualMode);
                            }
                            if (mRow) {
                                a15 = static_cast<uint32_t>((uint64_t(a15 * uint32_t(mRow[dx])) * 0x80808081ULL) >> 39);
                            }
                            if (a15 == 0u) continue;

                            uint8_t sR = constR, sG = constG, sB = constB;
                            if (scRow && sa15 != 0u) {
                                if (scStep == 4) {
                                    const size_t si = size_t(dx) * 4u;
                                    sB = scRow[si + 0u];
                                    sG = scRow[si + 1u];
                                    sR = scRow[si + 2u];
                                } else if (scStep == 8) {
                                    const auto* sc16 = reinterpret_cast<const uint16_t*>(scRow) + size_t(dx) * 4u;
                                    sB = static_cast<uint8_t>((uint32_t(sc16[0]) + 128u) / 257u);
                                    sG = static_cast<uint8_t>((uint32_t(sc16[1]) + 128u) / 257u);
                                    sR = static_cast<uint8_t>((uint32_t(sc16[2]) + 128u) / 257u);
                                }
                            }
                            const size_t di = size_t(dx) * 4u;
                            uint32_t outPx = 0u;
                            if (bA == 0u) {
                                // Unconditional Normal landing on blank pixels (100% idempotent across dabs;
                                // overwrites both NOOP modes and wrong-blank white-matted modes cleanly!).
                                outPx = ComputePorterDuffNormTransPixel(0u, 0u, sR, sG, sB, a15);
                            } else if (useNonTs && baseC != nullptr) {
                                // Exact ColorMix non-[TS] mode (applies srcA prior to clamping on the 8 special blend modes).
                                outPx = ComputeNonTsNormTransPixel(
                                    blendMode,
                                    baseC[di + 2u], baseC[di + 1u], baseC[di + 0u], bA,
                                    sR, sG, sB, a15);
                            } else {
                                uint32_t cspBgr24 = 0u;
                                if (useUnmattedExact && baseC != nullptr) {
                                    cspBgr24 = ComputeUnmattedBlendOpaquePixel(
                                        blendMode,
                                        baseC[di + 2u], baseC[di + 1u], baseC[di + 0u],
                                        sR, sG, sB, a15);
                                } else {
                                    cspBgr24 = uint32_t(dstC[di + 0u])
                                             | (uint32_t(dstC[di + 1u]) << 8)
                                             | (uint32_t(dstC[di + 2u]) << 16);
                                }
                                outPx = ComputePorterDuffNormTransPixel(bA, cspBgr24, sR, sG, sB, a15);
                            }
                            dstA[dx] = static_cast<uint8_t>(outPx >> 24);
                            dstC[di + 0u] = static_cast<uint8_t>(outPx & 0xFFu);
                            dstC[di + 1u] = static_cast<uint8_t>((outPx >> 8) & 0xFFu);
                            dstC[di + 2u] = static_cast<uint8_t>((outPx >> 16) & 0xFFu);
                        }
                    }
                }
                curX = chunkX1;
            }
            if (!ok || bandBottom <= curY) break;
            curY = bandBottom;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
    }
    return ok;
}

void HookStrokeToLayer(void* comp, const int32_t* rect) {
    if (!gOrigStrokeToLayer) return;
    if (gInStrokeToLayer ||
        !gEnabled.load(std::memory_order_acquire) ||
        !gNormTransNonEmpty.load(std::memory_order_acquire) ||
        gBrushLabGpuActive.load(std::memory_order_acquire)) {
        gOrigStrokeToLayer(comp, rect);
        return;
    }
    gInStrokeToLayer = true;
    // Vivid/Deep live directly under Color Mixing -> 基色混合 (0x0438, underlying 2=叠色/WetM2) and run
    // on WetMix (WetM2/WetM3/WetM1 + HookMixMode2/HookMixMode3). StrokeToLayer only post-applies 通常化透明像素.
    gOrigStrokeToLayer(comp, rect);
    PostApplyCpuNormTransImpl(comp, rect);
    gInStrokeToLayer = false;
}

// ============================================================================
// Hook Installation Helpers
// ============================================================================
bool VerifyBindingGuards(unsigned char* hostBase, const CspProfileV2::ColorMixBinding& b) noexcept {
    auto verifyGuard = [&](const CspProfileV2::GuardSpec& g) -> bool {
        if (!g.rva || g.len < 12) return false;
        unsigned char actual[64]{};
        if (g.len > sizeof(actual) || !SafeCopyBytes(actual, hostBase + g.rva, g.len)) return false;
        for (size_t i = 0; i < g.len; ++i) {
            if ((actual[i] & g.mask[i]) != (g.bytes[i] & g.mask[i])) return false;
        }
        return true;
    };
    if (!verifyGuard(b.guardToolPropPopupSetItems) ||
        !verifyGuard(b.guardToolPropPopupSetSelected) ||
        !verifyGuard(b.guardToolPropPopupGetSelected)) {
        return false;
    }
    if (b.hasGuardToolPropPopupSetItemsAlt && !verifyGuard(b.guardToolPropPopupSetItemsAlt)) return false;
    if (b.hasGuardMixMode2 && !verifyGuard(b.guardMixMode2)) return false;
    if (b.hasGuardMixMode3 && !verifyGuard(b.guardMixMode3)) return false;
    if (b.hasNativeCheckBoxUi) {
        if (!verifyGuard(b.guardGetOrderedPropList) ||
            !verifyGuard(b.guardGetPropDescMap) ||
            !verifyGuard(b.guardToolPropCheckBoxOnChanged)) {
            return false;
        }
        if (b.hasGuardToolPropRowSetEnabled1 && !verifyGuard(b.guardToolPropRowSetEnabled1)) return false;
        if (b.hasGuardToolPropRowSetEnabled2 && !verifyGuard(b.guardToolPropRowSetEnabled2)) return false;
    }
    for (const auto& g : b.helperGuards) {
        if (g.rva && g.len >= 6) {
            if (g.kind == CspProfileV2::GuardKind::Prologue && !verifyGuard(g)) return false;
        }
    }
    return true;
}

template <class FnPtr>
bool InstallGuardedHook(unsigned char* hostBase, const CspProfileV2::GuardSpec& g, void* detour, FnPtr& outOrig) noexcept {
    if (!hostBase || !g.rva || g.len < 12 || g.len > 32) return false;
    for (size_t i = 0; i < g.len; ++i) {
        if (g.mask[i] != 0xFFu) return false;
    }
    void* tramp = InstallNativeHook(hostBase + g.rva, detour, g.bytes, g.len, &outOrig);
    return tramp != nullptr;
}

} // namespace

// ============================================================================
// Public Module Lifecycle API
// ============================================================================
void Prepare(const wchar_t* iniPath, bool hostSupported) noexcept {
    if (iniPath && *iniPath) {
        gIniPath = iniPath;
        const bool req = (GetPrivateProfileIntW(kIniSection, kIniEnabledKey, 1, iniPath) != 0);
        gRequested.store(req, std::memory_order_release);

        const bool sm = (GetPrivateProfileIntW(kIniSection, kIniSelfMixKey, 1, iniPath) != 0);
        const bool cy = (GetPrivateProfileIntW(kIniSection, kIniCarryKey, 1, iniPath) != 0);
        const int  sg = (std::max)(0, (std::min)(200, static_cast<int>(GetPrivateProfileIntW(kIniSection, kIniSelfMixGainKey, 100, iniPath))));
        const int  cp = (std::max)(0, (std::min)(100, static_cast<int>(GetPrivateProfileIntW(kIniSection, kIniCarryPersistKey, 55, iniPath))));
        const int  bl = (std::max)(0, (std::min)(100, static_cast<int>(GetPrivateProfileIntW(kIniSection, L"Blending", 45, iniPath))));
        const int  dl = (std::max)(0, (std::min)(100, static_cast<int>(GetPrivateProfileIntW(kIniSection, L"Dilution", 0, iniPath))));
        const int  mp = (std::max)(0, (std::min)(95,  static_cast<int>(GetPrivateProfileIntW(kIniSection, L"MinPressure", 0, iniPath))));
        const int  sc = (std::max)(-1, (std::min)(1,  static_cast<int>(GetPrivateProfileIntW(kIniSection, L"SoftOpaqueCap", -1, iniPath))));
        const bool pb = (GetPrivateProfileIntW(kIniSection, L"PressureBlend", 0, iniPath) != 0);
        const bool pd = (GetPrivateProfileIntW(kIniSection, L"PressureDilute", 0, iniPath) != 0);
        const bool ko = (GetPrivateProfileIntW(kIniSection, L"KeepOpacity", 0, iniPath) != 0);
        const bool nt = (GetPrivateProfileIntW(kIniSection, L"NormTransNonTs", 0, iniPath) != 0);
        const bool lk = (GetPrivateProfileIntW(kIniSection, L"LinkCspSliders", 1, iniPath) != 0);
        const int  cd = (std::max)(23, (std::min)(250, static_cast<int>(GetPrivateProfileIntW(kIniSection, L"CadenceD", 125, iniPath))));
        const int  mc = (std::max)(23, (std::min)(cd,  static_cast<int>(GetPrivateProfileIntW(kIniSection, L"MinCadenceD", cd, iniPath))));
        const bool dc = (GetPrivateProfileIntW(kIniSection, L"DiamCadence", 0, iniPath) != 0);
        const bool wd = (GetPrivateProfileIntW(kIniSection, L"WcD0Fill", 0, iniPath) != 0);
        const bool ef = (GetPrivateProfileIntW(kIniSection, L"StrokeEndFlush", 0, iniPath) != 0);
        const int  r2 = static_cast<int>(GetPrivateProfileIntW(kIniSection, L"Reservoir2D", 1, iniPath));
        const int  rd = (std::max)(0, (std::min)(100, static_cast<int>(GetPrivateProfileIntW(kIniSection, L"ReservoirDiffusion", 35, iniPath))));

        gSelfMixEnabled.store(sm, std::memory_order_release);
        gCarryEnabled.store(cy, std::memory_order_release);
        gSelfMixGainQ15.store(static_cast<uint32_t>((uint64_t(sg) * 32768ULL + 50ULL) / 100ULL), std::memory_order_release);
        gCarryPersistQ15.store(PctToQ15ZeroSentinel(cp), std::memory_order_release);
        gBlendingQ15.store(PctToQ15ZeroSentinel(bl), std::memory_order_release);
        gDilutionQ15.store(PctToQ15Plain(dl), std::memory_order_release);
        gMinPressureQ15.store(PctToQ15Plain(mp), std::memory_order_release);
        gSoftOpaqueCapMode.store(sc, std::memory_order_release);
        gPressureBlend.store(pb, std::memory_order_release);
        gPressureDilute.store(pd, std::memory_order_release);
        gKeepOpacity.store(ko, std::memory_order_release);
        gNormTransNonTs.store(nt, std::memory_order_release);
        gLinkCspSliders.store(lk, std::memory_order_release);
        gCadenceDQ15.store(static_cast<uint32_t>((uint64_t(cd) * 32768ULL + 500ULL) / 1000ULL), std::memory_order_release);
        gMinCadenceDQ15.store(static_cast<uint32_t>((uint64_t(mc) * 32768ULL + 500ULL) / 1000ULL), std::memory_order_release);
        uint32_t eFlags = 0u;
        if (dc) eFlags |= kExtFlagDiamCadence;
        if (wd) eFlags |= kExtFlagWcD0Fill;
        if (ef) eFlags |= kExtFlagStrokeEndFlush;
        if (r2 >= 1) eFlags |= kExtFlagReservoir2D;
        if (r2 >= 2) eFlags |= kExtFlagReservoirLocal;
        gExtFlags.store(eFlags, std::memory_order_release);
        gReservoirDiffQ15.store(PctToQ15ZeroSentinel(rd), std::memory_order_release);

        LoadStoresFromIni();
    } else {
        gRequested.store(true, std::memory_order_release);
        PublishResolvedSubToolParams(L"");
    }
    gSupported.store(hostSupported, std::memory_order_release);
    gEnabled.store(hostSupported && gRequested.load(std::memory_order_acquire), std::memory_order_release);
}

bool InitializeHooks(unsigned char* hostBase, const CspProfileV2::ColorMixBinding* binding) noexcept {
    if (gHooksInstalled.load(std::memory_order_acquire)) return true;
    if (!hostBase || !binding || !binding->present) {
        gSupported.store(false, std::memory_order_release);
        gEnabled.store(false, std::memory_order_release);
        return false;
    }
    if (!VerifyBindingGuards(hostBase, *binding)) {
        CspIdleLog("ColorMix: Profile v2 guard verification failed; module degraded.");
        gSupported.store(false, std::memory_order_release);
        gEnabled.store(false, std::memory_order_release);
        return false;
    }

    gHost = hostBase;
    gBinding = *binding;

    // 0. Resolve & install native multi-DPI C1 icon hook BEFORE patching toolPropPopupSetItems
    // (reads unmodified call sites inside toolPropPopupSetItems; gracefully skipped if unavailable).
    bool c1IconOk = false;
    gCustomIconsReady.store(false, std::memory_order_release);
    if (NativeSkin::skinBinding.present &&
        NativeSkin::skinBinding.rvaVImageCreate && NativeSkin::skinBinding.rvaVImageAlloc &&
        NativeSkin::skinBinding.rvaTileLock && NativeSkin::skinBinding.rvaTileUnlock &&
        gBinding.guardToolPropPopupSetItems.rva) {
        const auto iconTargets = ResolveLoadIconPipelineDynamic(
            reinterpret_cast<uintptr_t>(hostBase), gBinding.guardToolPropPopupSetItems.rva);
        if (iconTargets.loadIconRva && iconTargets.createIconHandleRva && iconTargets.loadIconPrologueLen == 19u) {
            gCreateIconHandleFn = reinterpret_cast<CreateIconHandleFn>(hostBase + iconTargets.createIconHandleRva);
            if (InstallNativeHook(hostBase + iconTargets.loadIconRva,
                                  reinterpret_cast<void*>(&HookLoadIcon),
                                  iconTargets.loadIconPrologue, iconTargets.loadIconPrologueLen,
                                  &gOrigLoadIcon) != nullptr) {
                gCustomIconsReady.store(true, std::memory_order_release);
                c1IconOk = true;
            } else {
                gCreateIconHandleFn = nullptr;
            }
        }
    }

    // 1. Install UI Dropdown hooks (required; type-4 SetItemsAlt dynamically resolved if absent from Profile v2)
    bool ok = InstallGuardedHook(hostBase, gBinding.guardToolPropPopupSetItems,
                                 reinterpret_cast<void*>(&HookToolPropPopupSetItems), gOrigSetItems);
    if (ok && gBinding.hasGuardToolPropPopupSetItemsAlt) {
        ok = InstallGuardedHook(hostBase, gBinding.guardToolPropPopupSetItemsAlt,
                                reinterpret_cast<void*>(&HookToolPropPopupSetItemsAlt), gOrigSetItemsAlt);
    } else if (ok && gBinding.guardToolPropPopupSetItems.rva) {
        const uintptr_t altRva = ResolveSetItemsAltDynamic(
            reinterpret_cast<uintptr_t>(hostBase), gBinding.guardToolPropPopupSetItems.rva);
        if (altRva) {
            static constexpr unsigned char kAltPrologue16[16] = {
                0x48, 0x89, 0x5c, 0x24, 0x18, 0x55, 0x56, 0x57,
                0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57
            };
            InstallNativeHook(hostBase + altRva,
                              reinterpret_cast<void*>(&HookToolPropPopupSetItemsAlt),
                              kAltPrologue16, sizeof(kAltPrologue16),
                              &gOrigSetItemsAlt);
        }
    }
    if (ok) {
        ok = InstallGuardedHook(hostBase, gBinding.guardToolPropPopupSetSelected,
                                reinterpret_cast<void*>(&HookToolPropPopupSetSelected), gOrigSetSelected);
    }
    if (ok) {
        ok = InstallGuardedHook(hostBase, gBinding.guardToolPropPopupGetSelected,
                                reinterpret_cast<void*>(&HookToolPropPopupGetSelected), gOrigGetSelected);
    }
    if (!ok) {
        CspIdleLog("ColorMix: failed to install UI dropdown hooks.");
        gSupported.store(false, std::memory_order_release);
        gEnabled.store(false, std::memory_order_release);
        return false;
    }

    // 2. Install universal native CheckBox ("通常化透明像素") + ColorMix Contour Defocus ("轮廓散焦") UI hooks
    bool cbUiOk = false;
    bool rowEn1Ok = false, rowEn2Ok = false, rowMapGetOk = false;
    bool effBtnOk = false, eyeUpdOk = false, eyeClickOk = false, rbPanelOk = false, catSliceOk = false, notifyLayoutOk = false;
    bool pageSlicesOk = false, helpBoxOk = false;
    bool defIndMapOk = false, defSliderChgOk = false, defCtxMenuOk = false, defWrapOk = false;
    bool copyVisOk = false, copyValOk = false;
    gDefocusUiReady = false;
    gComputePageSlicesHookReady = false;
    gHelpBoxHookReady = false;
    if (gBinding.hasNativeCheckBoxUi) {
        // Resolve all companion UI helpers strictly BEFORE installing detours on their anchor functions!
        const auto urHelpers = ResolveUpdateRowsHelpersDynamic(
            reinterpret_cast<uintptr_t>(hostBase),
            gBinding.rvaGetOrderedPropList, gBinding.rvaGetPropDescMap, gBinding.rvaToolPropRowGetCtrl,
            gBinding.rvaToolPropRowSetEnabled1, gBinding.rvaToolPropRowSetEnabled2);
        const auto findEye = ResolveFindEyeCopyEntryDynamic(
            reinterpret_cast<uintptr_t>(hostBase),
            gBinding.rvaGetOrderedPropList, gBinding.rvaToolPropCheckBoxOnChanged);
        const auto rbPanel = ResolveRebuildPanelWidgetsDynamic(
            reinterpret_cast<uintptr_t>(hostBase), gBinding.rvaGetOrderedPropList);
        const auto catSlice = ResolveSetCategorySliceRangeDynamic(
            reinterpret_cast<uintptr_t>(hostBase), gBinding.rvaGetOrderedPropList);
        const auto pageAndHelp = ResolveCategoryPageAndHelpBoxDynamic(
            reinterpret_cast<uintptr_t>(hostBase), catSlice.setRangeRva, catSlice.getPanelModelRva);
        const uintptr_t notifyLayoutRva = ResolveNotifyToolPropLayoutChangedDynamic(
            reinterpret_cast<uintptr_t>(hostBase),
            gBinding.rvaGetOrderedPropList, gBinding.rvaToolMgrGetInstance);
        const auto defUi = ResolveDefocusUiTargetsDynamic(
            reinterpret_cast<uintptr_t>(hostBase),
            gBinding.rvaGetPropDescMap, gBinding.rvaToolPropPopupGetSelected, gBinding.rvaToolPropRowGetCtrl);

        if (urHelpers.rowMapGetRva) {
            gResolvedRowMapGetFn = reinterpret_cast<ToolPropRowMapGetFn>(hostBase + urHelpers.rowMapGetRva);
            rowMapGetOk = true;
        }
        if (InstallGuardedHook(hostBase, gBinding.guardGetOrderedPropList,
                               reinterpret_cast<void*>(&HookGetOrderedPropList), gOrigGetOrderedPropList) &&
            InstallGuardedHook(hostBase, gBinding.guardGetPropDescMap,
                               reinterpret_cast<void*>(&HookGetPropDescMap), gOrigGetPropDescMap) &&
            InstallGuardedHook(hostBase, gBinding.guardToolPropCheckBoxOnChanged,
                               reinterpret_cast<void*>(&HookToolPropCheckBoxOnChanged), gOrigCheckBoxOnChanged)) {
            cbUiOk = true;
            if (gBinding.hasGuardToolPropRowSetEnabled1) {
                rowEn1Ok = InstallGuardedHook(hostBase, gBinding.guardToolPropRowSetEnabled1,
                                              reinterpret_cast<void*>(&HookToolPropRowSetEnabled1), gOrigRowSetEnabled1);
            }
            if (gBinding.hasGuardToolPropRowSetEnabled2) {
                rowEn2Ok = InstallGuardedHook(hostBase, gBinding.guardToolPropRowSetEnabled2,
                                              reinterpret_cast<void*>(&HookToolPropRowSetEnabled2), gOrigRowSetEnabled2);
            }
            if (urHelpers.getEffectorBtnRva) {
                gGetEffectorBtnFn = reinterpret_cast<ToolPropRowGetEffectorBtnFn>(hostBase + urHelpers.getEffectorBtnRva);
                effBtnOk = true;
            }
            if (urHelpers.updateEyeBtnRva && urHelpers.updateEyePrologueLen == 15u) {
                if (InstallNativeHook(hostBase + urHelpers.updateEyeBtnRva,
                                      reinterpret_cast<void*>(&HookUpdateEyeButton),
                                      urHelpers.updateEyePrologue, urHelpers.updateEyePrologueLen,
                                      &gOrigUpdateEyeButton) != nullptr) {
                    eyeUpdOk = true;
                }
            }
            if (findEye.rva && findEye.prologueLen == 20u) {
                if (InstallNativeHook(hostBase + findEye.rva,
                                      reinterpret_cast<void*>(&HookFindEyeCopyEntry),
                                      findEye.prologue, findEye.prologueLen,
                                      &gOrigFindEyeCopyEntry) != nullptr) {
                    eyeClickOk = true;
                }
            }
            if (rbPanel.rva && rbPanel.prologueLen == 16u) {
                if (InstallNativeHook(hostBase + rbPanel.rva,
                                      reinterpret_cast<void*>(&HookRebuildPanelWidgets),
                                      rbPanel.prologue, rbPanel.prologueLen,
                                      &gOrigRebuildPanelWidgets) != nullptr) {
                    rbPanelOk = true;
                }
            }
            if (catSlice.setRangeRva && catSlice.getPanelModelRva && catSlice.prologueLen == 20u) {
                gGetPanelModelFn = reinterpret_cast<GetPanelModelFn>(hostBase + catSlice.getPanelModelRva);
                if (InstallNativeHook(hostBase + catSlice.setRangeRva,
                                      reinterpret_cast<void*>(&HookSetCategorySliceRange),
                                      catSlice.prologue, catSlice.prologueLen,
                                      &gOrigSetCategorySliceRange) != nullptr) {
                    catSliceOk = true;
                } else {
                    gGetPanelModelFn = nullptr;
                }
            }
            if (pageAndHelp.pageSlicesRva && pageAndHelp.pageSlicesProLen == 15u) {
                if (InstallNativeHook(hostBase + pageAndHelp.pageSlicesRva,
                                      reinterpret_cast<void*>(&HookComputeCategoryPageSlices),
                                      pageAndHelp.pageSlicesPro, pageAndHelp.pageSlicesProLen,
                                      &gOrigComputeCategoryPageSlices) != nullptr) {
                    pageSlicesOk = true;
                    gComputePageSlicesHookReady = true;
                }
            }
            if (pageAndHelp.buildHelpRva && pageAndHelp.buildHelpProLen == 16u && pageAndHelp.setLabelTextRva) {
                gSetLabelTextFn = reinterpret_cast<SetLabelTextFn>(hostBase + pageAndHelp.setLabelTextRva);
                if (InstallNativeHook(hostBase + pageAndHelp.buildHelpRva,
                                      reinterpret_cast<void*>(&HookBuildPropHelpWidgets),
                                      pageAndHelp.buildHelpPro, pageAndHelp.buildHelpProLen,
                                      &gOrigBuildPropHelpWidgets) != nullptr) {
                    helpBoxOk = true;
                    gHelpBoxHookReady = true;
                } else {
                    gSetLabelTextFn = nullptr;
                }
            }
            if (notifyLayoutRva) {
                gNotifyToolPropLayoutChangedFn = reinterpret_cast<NotifyToolPropLayoutChangedFn>(hostBase + notifyLayoutRva);
                notifyLayoutOk = true;
            }
            if (defUi.getIndicatorMapRva && defUi.indMapPrologueLen == 20u &&
                defUi.sliderOnChangedRva && defUi.sliderChgPrologueLen == 18u &&
                defUi.sliderGetValueRva && defUi.sliderSetValueRva && defUi.rowGetCheckBoxRva) {
                gSliderGetValueFn = reinterpret_cast<SliderGetValueFn>(hostBase + defUi.sliderGetValueRva);
                gSliderSetValueFn = reinterpret_cast<SliderSetValueFn>(hostBase + defUi.sliderSetValueRva);
                gGetRowCheckBoxFn = reinterpret_cast<ToolPropRowGetCheckBoxFn>(hostBase + defUi.rowGetCheckBoxRva);
                gSliderCtxMenuRva      = defUi.sliderCtxMenuRva;
                gWrapRetCopyVisRva     = defUi.wrapRetCopyVisRva;
                gWrapRetCopyValDetRva  = defUi.wrapRetCopyValDetRva;
                gWrapRetCopyValPropRva = defUi.wrapRetCopyValPropRva;
                if (defUi.atomGetIdRva) {
                    gAtomGetIdFn = reinterpret_cast<AtomGetIdFn>(hostBase + defUi.atomGetIdRva);
                }
                if (defUi.atomCopyVisGroupRva) gAtomCopyVisGroupDesc = hostBase + defUi.atomCopyVisGroupRva;
                if (defUi.atomCopyVisAllRva)   gAtomCopyVisAllDesc   = hostBase + defUi.atomCopyVisAllRva;
                if (defUi.atomCopyValGroupRva) gAtomCopyValGroupDesc = hostBase + defUi.atomCopyValGroupRva;
                if (defUi.atomCopyValAllRva)   gAtomCopyValAllDesc   = hostBase + defUi.atomCopyValAllRva;

                if (InstallNativeHook(hostBase + defUi.getIndicatorMapRva,
                                      reinterpret_cast<void*>(&HookGetIndicatorMap),
                                      defUi.indMapPrologue, defUi.indMapPrologueLen,
                                      &gOrigGetIndicatorMap) != nullptr) {
                    defIndMapOk = true;
                }
                if (InstallNativeHook(hostBase + defUi.sliderOnChangedRva,
                                      reinterpret_cast<void*>(&HookToolPropSliderOnChanged),
                                      defUi.sliderChgPrologue, defUi.sliderChgPrologueLen,
                                      &gOrigSliderOnChanged) != nullptr) {
                    defSliderChgOk = true;
                }
                if (defUi.sliderCtxMenuRva && defUi.ctxMenuPrologueLen >= 16u) {
                    if (InstallNativeHook(hostBase + defUi.sliderCtxMenuRva,
                                          reinterpret_cast<void*>(&HookOnSliderRowContextMenu),
                                          defUi.ctxMenuPrologue, defUi.ctxMenuPrologueLen,
                                          &gOrigOnSliderRowContextMenu) != nullptr) {
                        defCtxMenuOk = true;
                    }
                }
                if (defUi.getPropDescMapWrapRva && defUi.wrapPrologueLen == 16u) {
                    if (InstallNativeHook(hostBase + defUi.getPropDescMapWrapRva,
                                          reinterpret_cast<void*>(&HookGetPropDescMapWrap),
                                          defUi.wrapPrologue, defUi.wrapPrologueLen,
                                          &gOrigGetPropDescMapWrap) != nullptr) {
                        defWrapOk = true;
                    }
                }
                if (defUi.copyVisibilityRva && defUi.copyVisPrologueLen == 21u) {
                    if (InstallNativeHook(hostBase + defUi.copyVisibilityRva,
                                          reinterpret_cast<void*>(&HookCopyVisibility),
                                          defUi.copyVisPrologue, defUi.copyVisPrologueLen,
                                          &gOrigCopyVisibility) != nullptr) {
                        copyVisOk = true;
                    }
                }
                if (defUi.copyValueRva && defUi.copyValPrologueLen == 20u) {
                    if (InstallNativeHook(hostBase + defUi.copyValueRva,
                                          reinterpret_cast<void*>(&HookCopyValue),
                                          defUi.copyValPrologue, defUi.copyValPrologueLen,
                                          &gOrigCopyValue) != nullptr) {
                        copyValOk = true;
                    }
                }
                if (defIndMapOk && defSliderChgOk) {
                    gDefocusUiReady = true;
                }
            }
        } else {
            gBinding.hasNativeCheckBoxUi = false;
        }
    }

    // 3. Install CPU Wet-Mix, Circle Defocus & Auto-Densified Spacing hooks (zero collision with CSPPlusCore/BrushLab!)
    bool wetM2Ok = false, circleM2Ok = false, prepWetOk = false, setDabOk = false, wetM3Ok = false;
    bool strokeCfgOk = false, flatCircleOk = false, spacingOk = false;
    if (gBinding.hasGuardMixMode2) {
        const auto sdpTarget = ResolveSetDabParamsDynamic(
            reinterpret_cast<uintptr_t>(hostBase), gBinding.guardMixMode2.rva);
        const auto scTargets = ResolveSoftCircleTargetsDynamic(
            reinterpret_cast<uintptr_t>(hostBase), gBinding.guardMixMode2.rva);
        const auto bbpTarget = ResolveBuildBrushPropDynamic(
            reinterpret_cast<uintptr_t>(hostBase));
        wetM2Ok = InstallGuardedHook(hostBase, gBinding.guardMixMode2,
                                     reinterpret_cast<void*>(&HookMixMode2), gOrigMixMode2);
        const auto crd = ResolveCircleRowDispatchDynamic(
            reinterpret_cast<uintptr_t>(hostBase), gBinding.guardMixMode2.rva);
        if (crd.rva && crd.prologueLen >= 14u) {
            if (InstallNativeHook(hostBase + crd.rva,
                                  reinterpret_cast<void*>(&HookCircleRowDispatch),
                                  crd.prologue, crd.prologueLen,
                                  &gOrigCircleRowDispatch) != nullptr) {
                circleM2Ok = true;
            }
        }
        const auto pwm = ResolvePrepareWetMixDynamic(
            reinterpret_cast<uintptr_t>(hostBase), gBinding.guardMixMode2.rva);
        if (pwm.rva && pwm.prologueLen >= 14u) {
            if (InstallNativeHook(hostBase + pwm.rva,
                                  reinterpret_cast<void*>(&HookPrepareWetMix),
                                  pwm.prologue, pwm.prologueLen,
                                  &gOrigPrepareWetMix) != nullptr) {
                prepWetOk = true;
            }
        }
        if (sdpTarget.rva && sdpTarget.prologueLen >= 22u) {
            gExecDabWetM1Off = sdpTarget.wetM1Off;
            gExecDabWetM2Off = sdpTarget.wetM2Off;
            if (InstallNativeHook(hostBase + sdpTarget.rva,
                                  reinterpret_cast<void*>(&HookSetDabParams),
                                  sdpTarget.prologue, sdpTarget.prologueLen,
                                  &gOrigSetDabParams) != nullptr) {
                setDabOk = true;
            } else {
                gExecDabWetM1Off = 0u;
                gExecDabWetM2Off = 0u;
            }
        }
        if (scTargets.setStrokeConfigRva && scTargets.prologueLen == 15u) {
            if (InstallNativeHook(hostBase + scTargets.setStrokeConfigRva,
                                  reinterpret_cast<void*>(&HookSetStrokeConfig),
                                  scTargets.prologue, scTargets.prologueLen,
                                  &gOrigSetStrokeConfig) != nullptr) {
                strokeCfgOk = true;
            }
        }
        if (scTargets.flatCircleSetHardnessRva && scTargets.prologueLen == 15u) {
            if (InstallNativeHook(hostBase + scTargets.flatCircleSetHardnessRva,
                                  reinterpret_cast<void*>(&HookFlatCircleSetHardness),
                                  scTargets.prologue, scTargets.prologueLen,
                                  &gOrigFlatCircleSetHardness) != nullptr) {
                flatCircleOk = true;
            }
        }
        if (bbpTarget.rva && bbpTarget.prologueLen == 29u &&
            bbpTarget.intervalFracOff && bbpTarget.intervalTypeOff) {
            gBrushPropHardnessOff     = bbpTarget.hardnessOff;
            gBrushPropIntervalFracOff = bbpTarget.intervalFracOff;
            gBrushPropIntervalEffOff  = bbpTarget.intervalEffOff;
            gBrushPropIntervalTypeOff = bbpTarget.intervalTypeOff;
            if (InstallNativeHook(hostBase + bbpTarget.rva,
                                  reinterpret_cast<void*>(&HookBuildBrushProp),
                                  bbpTarget.prologue, bbpTarget.prologueLen,
                                  &gOrigBuildBrushProp) != nullptr) {
                spacingOk = true;
            } else {
                gBrushPropHardnessOff     = 0u;
                gBrushPropIntervalFracOff = 0u;
                gBrushPropIntervalEffOff  = 0u;
                gBrushPropIntervalTypeOff = 0u;
            }
        }
    }
    if (gBinding.hasGuardMixMode3) {
        wetM3Ok = InstallGuardedHook(hostBase, gBinding.guardMixMode3,
                                     reinterpret_cast<void*>(&HookMixMode3), gOrigMixMode3);
    }

    // 4. Dynamically resolve & hook StrokeToLayer (for CPU solid brushes + native NormTrans post-pass)
    bool stlOk = false;
    if (gBinding.rvaStrokeFlushFinish) {
        const auto stl = ResolveStrokeToLayerDynamic(
            reinterpret_cast<uintptr_t>(hostBase), gBinding.rvaStrokeFlushFinish);
        if (stl.strokeToLayerRva && stl.accessorMoveToRva) {
            gAccessorMoveTo = reinterpret_cast<AccessorMoveToFn>(hostBase + stl.accessorMoveToRva);
            gStlFlagOff     = stl.flagOff;
            gStlColorROff   = stl.colorROff;
            static constexpr unsigned char kStlPrologue16[16] = {
                0x48, 0x89, 0x5c, 0x24, 0x18, 0x55, 0x56, 0x57,
                0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57
            };
            if (InstallNativeHook(hostBase + stl.strokeToLayerRva,
                                  reinterpret_cast<void*>(&HookStrokeToLayer),
                                  kStlPrologue16, sizeof(kStlPrologue16),
                                  &gOrigStrokeToLayer) != nullptr) {
                stlOk = true;
            }
        }
    }

    gHooksInstalled.store(true, std::memory_order_release);
    gSupported.store(true, std::memory_order_release);
    gEnabled.store(gRequested.load(std::memory_order_acquire), std::memory_order_release);

    char msg[512]{};
    sprintf_s(msg, "ColorMix v2: hooks ready (ui=1, alt=%d, c1Icon=%d, normTransCb=%d, rowEn=%d/%d, rowMapGet=%d, effBtn=%d, eye=%d/%d, rb=%d, catSlice=%d, pageSlices=%d, helpBox=%d, notify=%d, defocusUi=%d, wrap=%d, indMap=%d, sliderChg=%d, ctxMenu=%d, copyVis=%d, copyVal=%d, strokeCfg=%d, flatCircle=%d, spacing=%d, mixM2=%d, circleM2=%d, prepWet=%d, setDab=%d, mixM3=%d, stl=%d, linkSliders=%d, enabled=%d).",
              gOrigSetItemsAlt ? 1 : 0, c1IconOk ? 1 : 0, cbUiOk ? 1 : 0, rowEn1Ok ? 1 : 0, rowEn2Ok ? 1 : 0,
              rowMapGetOk ? 1 : 0, effBtnOk ? 1 : 0, eyeUpdOk ? 1 : 0, eyeClickOk ? 1 : 0, rbPanelOk ? 1 : 0, catSliceOk ? 1 : 0,
              pageSlicesOk ? 1 : 0, helpBoxOk ? 1 : 0, notifyLayoutOk ? 1 : 0,
              gDefocusUiReady ? 1 : 0, defWrapOk ? 1 : 0, defIndMapOk ? 1 : 0, defSliderChgOk ? 1 : 0, defCtxMenuOk ? 1 : 0,
              copyVisOk ? 1 : 0, copyValOk ? 1 : 0, strokeCfgOk ? 1 : 0, flatCircleOk ? 1 : 0, spacingOk ? 1 : 0,
              wetM2Ok ? 1 : 0, circleM2Ok ? 1 : 0, prepWetOk ? 1 : 0, setDabOk ? 1 : 0, wetM3Ok ? 1 : 0, stlOk ? 1 : 0,
              gLinkCspSliders.load(std::memory_order_relaxed) ? 1 : 0,
              gEnabled.load(std::memory_order_relaxed) ? 1 : 0);
    CspIdleLog(msg);
    return true;
}

void Shutdown() noexcept {
    gShuttingDown.store(true, std::memory_order_release);
    gEnabled.store(false, std::memory_order_release);
    gCustomIconsReady.store(false, std::memory_order_release);
    gActiveMode.store(0u, std::memory_order_release);
    gActiveNormTrans.store(false, std::memory_order_release);
    gActiveDefocusEnabled.store(false, std::memory_order_release);
    gActiveDefocusApplyMat.store(false, std::memory_order_release);
    if (gUiSyncTimerHwnd) {
        const DWORD uiTid = gUiThreadId.load(std::memory_order_acquire);
        if (uiTid == 0 || GetCurrentThreadId() == uiTid) {
            KillTimer(gUiSyncTimerHwnd, kUiSyncTimerId);
            KillTimer(gUiSyncTimerHwnd, kIniSaveTimerId);
            DestroyWindow(gUiSyncTimerHwnd);
        } else {
            PostMessageW(gUiSyncTimerHwnd, WM_CLOSE, 0, 0);
        }
        gUiSyncTimerHwnd = nullptr;
    }
    FlushDirtyIniMaskSync();
    for (int wait = 0; wait < 200 && gIniFlushInFlight.load(std::memory_order_acquire); ++wait) {
        Sleep(1);
    }
    RestorePatchedBlendDescsOnUiThread();
    RestorePatchedHardnessDescsOnUiThread();
    RestorePatchedWaterColorTipsOnUiThread();
    ClearCachedCustomIcons();
    ClearTrackedPopups();
    ClearTrackedPanels();
    {
        std::lock_guard<std::mutex> lk(gCpuShadowCache.mutex);
        gCpuShadowCache.ClearLocked();
    }
}

bool Available() noexcept { return gSupported.load(std::memory_order_acquire) && gHooksInstalled.load(std::memory_order_acquire); }
bool Requested() noexcept { return gRequested.load(std::memory_order_acquire); }
bool Active()    noexcept { return Available() && gEnabled.load(std::memory_order_acquire); }
bool Supported() noexcept { return gSupported.load(std::memory_order_acquire); }
bool Enabled()   noexcept { return Active(); }

bool SetEnabled(bool enabled) noexcept {
    if (!Available()) {
        gEnabled.store(false, std::memory_order_release);
        gActiveMode.store(0u, std::memory_order_release);
        gActiveNormTrans.store(false, std::memory_order_release);
        gActiveDefocusEnabled.store(false, std::memory_order_release);
        gActiveDefocusApplyMat.store(false, std::memory_order_release);
        return !enabled;
    }
    const bool prev = gEnabled.exchange(enabled, std::memory_order_acq_rel);
    gStrokeResetEpoch.fetch_add(1u, std::memory_order_acq_rel);
    if (!enabled) {
        gActiveMode.store(0u, std::memory_order_release);
        gActiveNormTrans.store(false, std::memory_order_release);
        gActiveDefocusEnabled.store(false, std::memory_order_release);
        gActiveDefocusApplyMat.store(false, std::memory_order_release);
        std::lock_guard<std::mutex> lk(gCpuShadowCache.mutex);
        gCpuShadowCache.ClearLocked();
    }
    const DWORD uiTid = EnsureUiThreadId();
    if (prev != enabled && (uiTid == 0 || GetCurrentThreadId() == uiTid)) {
        if (!enabled) {
            RestorePatchedBlendDescsOnUiThread();
            RestorePatchedHardnessDescsOnUiThread();
            RestorePatchedWaterColorTipsOnUiThread();
        }
        ActiveSubToolInfo info{};
        QueryActiveSubToolOnUiThread(info, true);
        int32_t targetVal = info.hasNativeWaterColorType ? info.nativeWaterColorType : kColorMixNativeWaterColorType;
        if (enabled && (!info.hasNativeWaterColorType || info.nativeWaterColorType == kColorMixNativeWaterColorType) &&
            info.storedMode != PaintMode::Normal) {
            targetVal = SynthValueFromPaintMode(info.storedMode);
        }
        SyncAllTrackedPopupsOnUiThread(nullptr, true, targetVal);
        SyncAllTrackedNormTransCheckboxesOnUiThread(nullptr);
        SyncAllTrackedDefocusRowsOnUiThread(nullptr);
        CallNotifyToolPropLayoutChanged();
    }
    return true;
}

void CommitPreference(bool enabled) noexcept {
    gRequested.store(enabled, std::memory_order_release);
}

uint32_t GetActivePaintMode() noexcept {
    if (!gEnabled.load(std::memory_order_acquire) || !gStoreNonEmpty.load(std::memory_order_acquire)) {
        return 0u;
    }
    const DWORD uiTid = EnsureUiThreadId();
    if (uiTid != 0 && GetCurrentThreadId() == uiTid) {
        const ULONGLONG now = GetTickCount64();
        if (now - gLastUiRefreshTick >= 16ull) {
            ActiveSubToolInfo info{};
            QueryActiveSubToolOnUiThread(info, false);
        }
    }
    uint8_t r = 0, g = 0, b = 0;
    bool isTrans = false;
    if (VhsvModule::QueryActiveDrawingColor(r, g, b, isTrans) && isTrans) {
        return 0u;
    }
    return gActiveMode.load(std::memory_order_acquire);
}

std::atomic<uint64_t> gCachedFgTick{0u};
std::atomic<uint32_t> gCachedFgEpoch{0u};
std::atomic<uint32_t> gCachedFgWord{0u}; // bits 0..23=BGR, bit24=hasFg, bit25=isTrans

bool QueryBrushStateV2(ColorMixBrushStateV2* out) noexcept {
    if (!out || out->structSize < sizeof(ColorMixBrushStateV2)) return false;
    const bool enabled = gEnabled.load(std::memory_order_acquire);
    const bool anyStored = gStoreNonEmpty.load(std::memory_order_acquire) ||
                           gNormTransNonEmpty.load(std::memory_order_acquire);
    if (!enabled || !anyStored) {
        *out = ColorMixBrushStateV2{};
        out->strokeResetEpoch = gStrokeResetEpoch.load(std::memory_order_acquire);
        return true;
    }

    const DWORD uiTid = EnsureUiThreadId();
    if (uiTid != 0 && GetCurrentThreadId() == uiTid) {
        const ULONGLONG now = GetTickCount64();
        if (now - gLastUiRefreshTick >= 16ull) {
            ActiveSubToolInfo info{};
            QueryActiveSubToolOnUiThread(info, false);
        }
    }

    uint32_t mode  = gActiveMode.load(std::memory_order_acquire);
    bool normTrans = gActiveNormTrans.load(std::memory_order_acquire);
    const uint32_t epoch = gStrokeResetEpoch.load(std::memory_order_acquire);
    // Ultra-fast native path (e.g. native 叠色 without NormTrans): skip VhsvModule snapshot reads!
    if (mode == 0u && !normTrans) {
        *out = ColorMixBrushStateV2{};
        out->structSize       = sizeof(ColorMixBrushStateV2);
        out->strokeResetEpoch = epoch;
        return true;
    }

    uint8_t r = 0, g = 0, b = 0;
    bool isTrans = false;
    bool hasFg = false;
    const uint64_t nowTick = GetTickCount64();
    const uint64_t prevTick = gCachedFgTick.load(std::memory_order_acquire);
    if (prevTick != 0u && (nowTick - prevTick) < 16ull &&
        gCachedFgEpoch.load(std::memory_order_relaxed) == epoch) {
        const uint32_t w = gCachedFgWord.load(std::memory_order_relaxed);
        b       = static_cast<uint8_t>(w & 0xFFu);
        g       = static_cast<uint8_t>((w >> 8) & 0xFFu);
        r       = static_cast<uint8_t>((w >> 16) & 0xFFu);
        hasFg   = (w & (1u << 24)) != 0u;
        isTrans = (w & (1u << 25)) != 0u;
    } else {
        hasFg = VhsvModule::QueryActiveDrawingColor(r, g, b, isTrans);
        const uint32_t w = uint32_t(b) | (uint32_t(g) << 8) | (uint32_t(r) << 16) |
                           (hasFg ? (1u << 24) : 0u) | (isTrans ? (1u << 25) : 0u);
        gCachedFgWord.store(w, std::memory_order_relaxed);
        gCachedFgEpoch.store(epoch, std::memory_order_relaxed);
        gCachedFgTick.store(nowTick, std::memory_order_release);
    }

    uint32_t flags = 0u;
    if (hasFg) flags |= kStateFlagHasFg;
    if (isTrans) {
        flags |= kStateFlagTransparentFg;
        mode = 0u;
        normTrans = false;
    }
    if (mode != 0u) {
        if (gSelfMixEnabled.load(std::memory_order_acquire)) flags |= kStateFlagSelfMix;
        if (gCarryEnabled.load(std::memory_order_acquire))   flags |= kStateFlagCarry;
    }
    if (normTrans) flags |= kStateFlagNormTrans;
    flags |= gActiveParamFlags.load(std::memory_order_acquire);

    out->structSize       = sizeof(ColorMixBrushStateV2);
    out->paintMode        = mode;
    out->flags            = flags;
    out->fgColorBgr       = uint32_t(b) | (uint32_t(g) << 8) | (uint32_t(r) << 16);
    out->selfMixGainQ15   = gSelfMixGainQ15.load(std::memory_order_acquire);
    out->carryPersistQ15  = gActivePersistQ15.load(std::memory_order_acquire);
    out->strokeResetEpoch = epoch;
    out->reserved         = gActiveBlendingQ15.load(std::memory_order_acquire);
    return true;
}

bool QueryBrushStateV3(ColorMixBrushStateExtV3* out) noexcept {
    if (!out || out->structSize < sizeof(ColorMixBrushStateExtV3)) return false;
    *out = ColorMixBrushStateExtV3{};
    if (!gEnabled.load(std::memory_order_acquire)) {
        return true;
    }
    out->structSize       = sizeof(ColorMixBrushStateExtV3);
    out->version          = 3u;
    out->dilutionQ15      = gActiveDilutionQ15.load(std::memory_order_acquire);
    out->minPressureQ15   = gActiveMinPressQ15.load(std::memory_order_acquire);
    out->cadenceDQ15      = gCadenceDQ15.load(std::memory_order_acquire);
    out->minCadenceDQ15   = gMinCadenceDQ15.load(std::memory_order_acquire);
    out->subToolOpacity15 = 0u;
    uint32_t eFlags = gExtFlags.load(std::memory_order_acquire);
    if (gOrigSetDabParams != nullptr) {
        // NOTE: Do NOT set kExtFlagLiveAlphaAmt on WetM2 (0x0438 == 2): CSP/UDM BuildBrushProp skips
        // loading 0x043b/0x043c on waterColorType==2, leaving runner+0x1c0 hardcoded to 1.0 which
        // would overwrite out->dilutionQ15 (real 100 - 颜料浓度) with 0.0!
        if (gActiveHasMixColor.load(std::memory_order_acquire)) eFlags |= kExtFlagLivePaintAmt;
    }
    out->extFlags         = eFlags;
    out->reserved[0]      = gReservoirDiffQ15.load(std::memory_order_acquire);
    return true;
}

bool QueryDefocusStateV1(ColorMixDefocusStateV1* out) noexcept {
    if (!out || out->structSize < sizeof(ColorMixDefocusStateV1)) return false;
    *out = ColorMixDefocusStateV1{};
    out->structSize = sizeof(ColorMixDefocusStateV1);
    out->version    = 1u;
    if (!gEnabled.load(std::memory_order_acquire)) {
        return true;
    }
    const DWORD uiTid = EnsureUiThreadId();
    if (uiTid != 0 && GetCurrentThreadId() == uiTid) {
        const ULONGLONG now = GetTickCount64();
        if (now - gLastUiRefreshTick >= 16ull) {
            ActiveSubToolInfo info{};
            QueryActiveSubToolOnUiThread(info, false);
        }
    }
    const bool defOn      = gDefocusNonEmpty.load(std::memory_order_acquire) &&
                            gActiveDefocusEnabled.load(std::memory_order_acquire);
    const bool applyMat   = defOn && gActiveDefocusApplyMat.load(std::memory_order_acquire);
    const bool isMatTip   = gActiveIsMaterialTip.load(std::memory_order_acquire);
    const bool hasHard    = gActiveHasNativeHardness.load(std::memory_order_acquire);
    const int32_t hardPct = static_cast<int32_t>(gActiveNativeHardnessPct.load(std::memory_order_acquire));
    uint32_t flags = 0u;
    if (defOn)    flags |= kDefocusFlagEnabled;
    if (applyMat) flags |= kDefocusFlagApplyToMaterial;
    if (isMatTip) flags |= kDefocusFlagIsMaterialTip;
    flags = PackColorMixNativeSoftnessFlags(flags, hasHard, hardPct);
    const uint32_t spQ15 = gActiveEffectiveSpacingQ15.load(std::memory_order_acquire);
    if (spQ15 > 0u && spQ15 <= 32768u) {
        flags = (flags & ~kDefocusSpacingQ15Mask) | ((spQ15 & 0xFFFFu) << kDefocusSpacingQ15Shift);
    }
    out->flags      = flags;
    out->defocusPct = defOn ? (std::min)(100u, gActiveDefocusPct.load(std::memory_order_acquire)) : 0u;
    return true;
}

void SetBrushLabGpuActive(bool active) noexcept {
    gBrushLabGpuActive.store(active, std::memory_order_release);
}

bool TryCpuColorMixStrokeToLayer(void* comp, const int32_t* rect) noexcept {
    return TryCpuColorMixStrokeToLayerImpl(comp, rect);
}

bool PostApplyCpuNormTrans(void* comp, const int32_t* rect) noexcept {
    return PostApplyCpuNormTransImpl(comp, rect);
}

void NotifyStrokeEnd() noexcept {
    gCpuWetStrokeSeq.fetch_add(1u, std::memory_order_acq_rel);
    gCachedFgTick.store(0u, std::memory_order_release);
    std::lock_guard<std::mutex> lock(gCpuShadowCache.mutex);
    gCpuShadowCache.ClearLocked();
}

} // namespace ColorMixModule

// ============================================================================
// Cross-DLL ABI Exports for Channel A (CSP_BrushLab.dll) — Frozen CspPlusExports.h Contract
// ============================================================================
extern "C" {

COLOR_MIX_C_EXPORT uint32_t CSPPlus_GetActiveColorMixPaintMode(void) {
    return ColorMixModule::GetActivePaintMode();
}

COLOR_MIX_C_EXPORT int32_t CSPPlus_QueryColorMixBrushStateV2(ColorMixMath::ColorMixBrushStateV2* out) {
    return ColorMixModule::QueryBrushStateV2(out) ? 1 : 0;
}

COLOR_MIX_C_EXPORT int32_t CSPPlus_QueryColorMixBrushStateV3(ColorMixMath::ColorMixBrushStateExtV3* out) {
    return ColorMixModule::QueryBrushStateV3(out) ? 1 : 0;
}

COLOR_MIX_C_EXPORT int32_t CSPPlus_QueryColorMixDefocusStateV1(ColorMixMath::ColorMixDefocusStateV1* out) {
    return ColorMixModule::QueryDefocusStateV1(out) ? 1 : 0;
}

COLOR_MIX_C_EXPORT void CSPPlus_SetBrushLabGpuActive(int32_t active) {
    ColorMixModule::SetBrushLabGpuActive(active != 0);
}

COLOR_MIX_C_EXPORT int32_t CSPPlus_TryCpuColorMixStrokeToLayer(void* comp, const int32_t* rect) {
    return ColorMixModule::TryCpuColorMixStrokeToLayer(comp, rect) ? 1 : 0;
}

COLOR_MIX_C_EXPORT int32_t CSPPlus_PostApplyCpuNormTrans(void* comp, const int32_t* rect) {
    return ColorMixModule::PostApplyCpuNormTrans(comp, rect) ? 1 : 0;
}

COLOR_MIX_C_EXPORT void CSPPlus_NotifyColorMixStrokeEnd(void) {
    ColorMixModule::NotifyStrokeEnd();
}

} // extern "C"
