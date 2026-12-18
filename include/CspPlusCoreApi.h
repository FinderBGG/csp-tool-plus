#pragma once
/*
 * CspPlusCoreApi.h — Frozen Wave 0 Internal C++ Core API for CSPPlusCore.dll
 *
 * Ownership: Integrator / Release Gate (read-only after Wave 0 freeze;
 *            any modification requires cross-channel broadcast & sync).
 *
 * Purpose:
 *  Clean-room in-process contract replacing legacy core/address/host/string
 *  headers and eliminating all cross-DLL command/settings lookups inside
 *  CSPPlusCore.dll. Consumed by:
 *    - Channel B: cspplus-clean/core/ & cspplus-clean/ui/
 *    - Channel A: cspplus-clean/modules/{brush_bridge,transform,color_preview,
 *                 timelapse,effects_batch}/
 *    - Channel C: cspplus-clean/modules/{custom_adj,tonal_hooks}/ & Sai2Blend
 */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "CspPlusExports.h"

namespace CspProfileV2 {
enum class HostFamily : uint8_t;
enum class ModuleTier : uint8_t;
enum class ModuleStatus : uint8_t;
struct GuardSpec;
struct DataRefSpec;
struct ModuleProfile;
struct HostProfileV2;
struct HostProfileV2View;
} // namespace CspProfileV2

namespace CspPlus {

inline constexpr uint32_t kCoreApiVersion = 1u;

/* ============================================================================
 * 1. CspPlusHooks — Transactional Inline Hooks, Code Patches & Safe Memory IO
 *    (Supports packed hosts via OpenProcess + VirtualProtectEx fallback)
 * ============================================================================ */

enum class HookReg : uint32_t {
    Rax = 0,
    Rbx,
    Rcx,
    Rdx,
    Rsi,
    Rdi,
    R8,
    R9,
    R10,
    R11,
    R12,
    R13,
    R14,
    R15,
    Count
};

class CspPlusHooks {
public:
    static uintptr_t GetBaseAddr() noexcept;
    static HMODULE   GetCoreModule() noexcept;

    // Packed-host-safe memory protection helper (tries VirtualProtect first,
    // falls back to OpenProcess(PROCESS_VM_OPERATION) + VirtualProtectEx).
    static bool VirtualProtectCompat(void* address, size_t size, DWORD newProtect, DWORD* oldProtect) noexcept;

    // Transactional hook installation (wraps SafeHooks / MinHook transaction).
    static void Begin() noexcept;
    static bool Hook(void* targetFuncAddr, void* detourFunc, void** outOriginal, HookReg reg = HookReg::Rax) noexcept;
    static bool HookRva(uint32_t targetRva, void* detourFunc, void** outOriginal, HookReg reg = HookReg::Rax) noexcept;
    static bool Commit() noexcept;
    static void Abort() noexcept;
    static bool Seal() noexcept;

    // Transactional code patching with rollback tracking.
    static bool CodePatch(void* targetAddr, const void* data, size_t dataSize) noexcept;
    static bool CodePatchRva(uint32_t targetRva, const void* data, size_t dataSize) noexcept;
    static bool PatchStateHealthy() noexcept;

    // Safe non-crashing pointer validation and memory reads.
    static bool IsPtrValid(uintptr_t address, size_t size = 8) noexcept;
    static bool IsPtrValid(const void* ptr, size_t size = 8) noexcept {
        return IsPtrValid(reinterpret_cast<uintptr_t>(ptr), size);
    }
    static bool SafeRead(uintptr_t address, void* outBuffer, size_t size) noexcept;

    template <typename T>
    static bool TryGetValue(uintptr_t address, T* valueOut) noexcept {
        return valueOut != nullptr && SafeRead(address, valueOut, sizeof(T));
    }

    template <typename T>
    static bool TryGetValue(const void* ptr, T* valueOut) noexcept {
        return TryGetValue<T>(reinterpret_cast<uintptr_t>(ptr), valueOut);
    }

    // Runtime Profile v2 byte-guard & RIP-relative data-ref verification.
    static bool VerifyGuard(const CspProfileV2::GuardSpec& guard) noexcept;
    static bool VerifyGuards(const CspProfileV2::GuardSpec* guards, size_t count) noexcept;
    static bool ResolveDataRef(const CspProfileV2::DataRefSpec& ref, void** outAddress) noexcept;
};

/* ============================================================================
 * 2. CspPlusAddresses — Unified Channel A + B HostProfileV2 Address Query
 * ============================================================================ */

class CspPlusAddresses {
public:
    static const CspProfileV2::HostProfileV2*     Profile() noexcept;
    static const CspProfileV2::HostProfileV2View* ProfileView() noexcept;

    static bool HasProfile() noexcept;
    static bool IsStageBValid() noexcept;
    static bool IsPackedHost() noexcept;

    static CspProfileV2::HostFamily Family() noexcept;
    static std::string_view ProductVersion() noexcept;
    static std::string_view DisplayName() noexcept;
    static std::string_view ExeSha256() noexcept;

    // Module-scoped RVA / pointer / constant lookup (Profile v2 native).
    static const CspProfileV2::ModuleProfile* Module(const char* moduleName) noexcept;
    static bool     HasVerifiedModule(const char* moduleName) noexcept;
    static uint32_t GetModuleRva(const char* moduleName, const char* key, uint32_t fallback = 0) noexcept;
    static void*    GetModuleAddress(const char* moduleName, const char* key) noexcept;
    static int64_t  GetModuleIntConst(const char* moduleName, const char* key, int64_t fallback = 0) noexcept;

    // Canonical core RVA lookup (replaces legacy AddressTable::GetAddress via channelA.core).
    static void*    GetCoreAddress(const char* canonicalName) noexcept;
    static uint32_t GetCoreRva(const char* canonicalName, uint32_t fallback = 0) noexcept;

    // Profile-wide tables (resources, vtables, struct offsets, RIP-relative globals).
    static uint64_t GetResourceId(const char* key, uint64_t fallback = 0) noexcept;
    static uint32_t GetVtableRva(const char* key, uint32_t fallback = 0) noexcept;
    static uint32_t GetOffset(const char* key, uint32_t fallback = 0) noexcept;
    static void*    ResolveDataRef(const char* key) noexcept;

    // Crash-guard SafeMode & per-module runtime status reporting.
    static bool IsStageBlocked(const char* stageName, uint32_t tier = 2u) noexcept;
    static void EnterStage(const char* stageName) noexcept;
    static void SetModuleStatus(const char* moduleName, uint8_t status) noexcept;
    static uint8_t GetModuleStatus(const char* moduleName) noexcept;
};

/* ============================================================================
 * 3. CspPlusHost — Host Window, Canvas, Language, Theme, Config & Diagnostics
 * ============================================================================ */

struct NativeThemeColors {
    bool     isDark        = true;
    COLORREF windowBg      = RGB(0x38, 0x38, 0x38);
    COLORREF panelBg       = RGB(0x42, 0x42, 0x42);
    COLORREF controlBg     = RGB(0x52, 0x52, 0x52);
    COLORREF textPrimary   = RGB(0xE8, 0xE8, 0xE8);
    COLORREF textMuted     = RGB(0xA8, 0xA8, 0xA8);
    COLORREF border        = RGB(0x64, 0x64, 0x64);
    COLORREF accent        = RGB(0x21, 0x96, 0xF3);
};

class CspPlusHost {
public:
    static HWND GetNativeWindowHandle() noexcept;
    static bool EnsureMainWindowSubclass() noexcept;
    static bool GetCurrentProjCanvasSize(uint32_t* outWidth, uint32_t* outHeight) noexcept;
    static LANGID GetHostLanguage() noexcept;
    static bool IsDarkTheme() noexcept;
    static NativeThemeColors GetNativeThemeColors() noexcept;

    // Config & installation paths (%LOCALAPPDATA%\CSPPlus\CSPMOD-Idle.ini & host dir).
    static bool GetConfigIniPath(wchar_t* outPath, size_t capacityChars) noexcept;
    static std::wstring GetConfigIniPathString();
    static bool GetHostInstallDir(wchar_t* outDir, size_t capacityChars) noexcept;
    static std::wstring GetHostInstallDirString();

    // Unified bounded diagnostic logging (writes to %LOCALAPPDATA%\CSPPlus\logs\).
    static void Log(const char* category, const char* message) noexcept;
    static void Logf(const char* category, const char* fmt, ...) noexcept;

    // Native themed message box (replaces legacy cross-DLL native message helper).
    static int ShowNativeMessage(HWND owner, const wchar_t* text, const wchar_t* title, UINT flags) noexcept;
};

/* ============================================================================
 * 4. CspPlusStrings — Native UTF-16 Localized String Registry
 *    (Zero-dependency replacement for legacy UI string tables)
 * ============================================================================ */

struct LocalizedStringEntry {
    const wchar_t* id;
    LANGID         langId; // 0 = default fallback, 0x0804 = zh-CN, 0x0404 = zh-TW, 0x0411 = ja-JP, 0x0409 = en-US
    const wchar_t* value;
};

class CspPlusStrings {
public:
    static const wchar_t* Get(const wchar_t* stringId, const wchar_t* fallback = L"") noexcept;
    static const wchar_t* GetForLang(const wchar_t* stringId, LANGID langId, const wchar_t* fallback = L"") noexcept;
    static std::wstring   GetString(const wchar_t* stringId, const wchar_t* fallback = L"");

    static void Register(const wchar_t* stringId, LANGID langId, const wchar_t* value);
    static void RegisterBatch(const LocalizedStringEntry* entries, size_t count);
};

/* ============================================================================
 * 5. CspPlusModules — In-Process Module Lifecycle, Feature Bits & Service Bus
 *    (Direct C++ wiring inside CSPPlusCore.dll; eliminates cross-DLL calls)
 * ============================================================================ */

namespace FeatureBits {
inline constexpr uint32_t HSV             = 1u << 0;  // 1
inline constexpr uint32_t ColorBalance    = 1u << 1;  // 2
inline constexpr uint32_t ToneCurve       = 1u << 2;  // 4
inline constexpr uint32_t TimeLapse       = 1u << 3;  // 8
inline constexpr uint32_t ApplyEffects    = 1u << 4;  // 16
// Bit 5 (32) intentionally retired.
inline constexpr uint32_t SmoothTransform = 1u << 6;  // 64
inline constexpr uint32_t SmoothBrush     = 1u << 8;  // 256
inline constexpr uint32_t AllCore         = HSV | ColorBalance | ToneCurve | TimeLapse |
                                            ApplyEffects | SmoothTransform | SmoothBrush;
} // namespace FeatureBits

// Binary-identical to legacy CspFeatures::State for seamless WorkTimeSettings migration.
struct FeatureState {
    uint32_t size      = sizeof(FeatureState);
    uint32_t available = 0u;
    uint32_t enabled   = 0u;
    uint32_t filters   = 0u;
};
static_assert(sizeof(FeatureState) == 16, "FeatureState layout must remain 16 bytes");

struct ModuleDescriptor {
    const char* name          = nullptr; // e.g. "channelA.freeTransform", "channelC.customAdj"
    uint32_t    tier          = 2u;      // 0=T0, 1=T1, 2=T2, 3=T3
    uint32_t    featureBit    = 0u;      // 0 or one of FeatureBits::*
    bool (*initFn)() noexcept                   = nullptr;
    void (*shutdownFn)() noexcept               = nullptr;
    bool (*isAvailableFn)() noexcept            = nullptr;
    bool (*isActiveFn)() noexcept               = nullptr;
    bool (*setEnabledFn)(bool enabled) noexcept = nullptr;
};

struct EffectsBatchProvider {
    bool (*canApply)() noexcept                 = nullptr;
    void (*apply)() noexcept                    = nullptr;
    void (*setDetailedHistory)(bool on) noexcept = nullptr;
};

struct CustomAdjustmentProvider {
    bool (*available)() noexcept                        = nullptr;
    bool (*tryDispatchCommand)(uint32_t cmdId) noexcept = nullptr;
    bool (*canCreateByType)(uint32_t typeId) noexcept   = nullptr;
    bool (*createByType)(uint32_t typeId) noexcept      = nullptr;
    bool (*trackCanvasMouse)(const MSG* msg) noexcept   = nullptr;
};

struct BrushBridgeProvider {
    bool (*getBridgeV1)(CspModBrushBridgeV1* out) noexcept = nullptr;
};

struct AboutDialogProvider {
    bool (*showAbout)() noexcept = nullptr;
};

class CspPlusModules {
public:
    // Generic module lifecycle registration (called by A/B/C modules before core init).
    static bool RegisterModule(const ModuleDescriptor& desc) noexcept;
    static bool InitializeAll() noexcept;
    static void ShutdownAll() noexcept;

    // Unified core feature settings (replaces legacy Get/SaveFunctionSettings exports).
    static bool GetCoreFeatureState(FeatureState* outState) noexcept;
    static bool SaveCoreFeatureSelection(uint32_t requestedMask) noexcept;

    // Channel A -> Channel B (Effects Batch & History).
    static void RegisterEffectsBatchProvider(const EffectsBatchProvider& provider) noexcept;
    static bool CanApplyEffects() noexcept;
    static void ApplyEffects() noexcept;
    static void SetDetailedEffectsHistory(bool enabled) noexcept;

    // Channel C -> Channel B (Custom Adjustment Layers & OKLab).
    static void RegisterCustomAdjustmentProvider(const CustomAdjustmentProvider& provider) noexcept;
    static bool HasCustomAdjustmentLayers() noexcept;
    static bool TryDispatchCustomAdjustmentCommand(uint32_t commandId) noexcept;
    static bool CanCreateCustomAdjustment(uint32_t typeId) noexcept;
    static bool CreateCustomAdjustment(uint32_t typeId) noexcept;
    static bool TrackCustomAdjustmentCanvasMouse(const MSG& msg) noexcept;

    // Channel A -> Core Export (Brush Bridge V1).
    static void RegisterBrushBridgeProvider(const BrushBridgeProvider& provider) noexcept;
    static bool QueryBrushBridgeV1(CspModBrushBridgeV1* out) noexcept;

    // Channel B Native UI (About Dialog).
    static void RegisterAboutDialogProvider(const AboutDialogProvider& provider) noexcept;
    static bool ShowAboutDialog() noexcept;

    // Smooth filter presence tracking (31-bit mask across SmoothFilter_*.dll).
    static void     NotifySmoothFilterLoaded(const char* filterName) noexcept;
    static uint64_t GetLoadedSmoothFiltersMask() noexcept;
};

} // namespace CspPlus
