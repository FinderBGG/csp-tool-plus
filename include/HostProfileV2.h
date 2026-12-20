#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace CspProfileV2 {

inline constexpr uint32_t kPluginAbiVersion = 2;
inline constexpr uint32_t kSchemaVersion = 2;

enum class HostFamily : uint8_t {
    Unknown = 0,
    CspPro  = 1,
    CspEx   = 2,
    UdmPro  = 3,
    UdmEx   = 4
};

enum class ProfileSource : uint8_t {
    None        = 0,
    Builtin     = 1,
    InstallJson = 2,
    AppDataJson = 3,
    ScanCache   = 4
};

enum class ModuleTier : uint8_t {
    T0 = 0,
    T1 = 1,
    T2 = 2,
    T3 = 3
};

enum class ModuleStatus : uint8_t {
    Uninitialized   = 0,
    Ready           = 1,
    DisabledByUser  = 2,
    ProfileMissing  = 3,
    GuardMismatch   = 4,
    OffsetMismatch  = 5,
    VtableMismatch  = 6,
    HookCollision   = 7,
    SafeModeBlocked = 8,
    InitFailed      = 9
};

enum class GuardKind : uint8_t {
    Prologue   = 0, // Function entry masked byte prefix
    PatchSite  = 1, // Inline patch site exact/masked instruction bytes
    OffsetInsn = 2, // Instruction encoding a struct member displacement
    CallSite   = 3, // e8 rel32 call site: masked bytes + decoded target RVA check
    DataRef    = 4  // .text RIP-relative reference to .data/.bss global RVA
};

struct GuardSpec {
    uint32_t  rva = 0;
    GuardKind kind = GuardKind::Prologue;
    uint8_t   len = 0;
    uint8_t   dispOffset = 0;       // Byte offset of disp8/disp32/rel32 inside pattern
    uint8_t   dispSize = 4;         // 1 or 4 (default 4)
    uint8_t   insnLen = 0;          // 0 => dispOffset + dispSize (exact for e8 rel32 & lea/mov [rip+disp32])
    uint8_t   bytes[32]{};
    uint8_t   mask[32]{};           // 0xFF exact match, 0x00 wildcard
    int32_t   expectedDisp = 0;     // OffsetInsn expected signed displacement
    uint32_t  expectedTargetRva = 0;// CallSite callee RVA / DataRef global RVA
};

struct DataRefSpec {
    uint32_t  dataRva = 0;
    GuardSpec guard{}; // kind == DataRef, expectedTargetRva == dataRva
};

struct HostMeta {
    std::string sha256;
    std::string codeSectionHash;
    HostFamily  family = HostFamily::Unknown;
    std::string productVersion;
    std::string displayName;
    uint32_t    profileRevision = 0;
    bool        isPackedHost = false;
};

struct ModuleProfile {
    std::string name;
    ModuleTier  tier = ModuleTier::T2;
    bool        verified = false;
    std::unordered_map<std::string, uint32_t> rvas;
    std::unordered_map<std::string, std::vector<uint32_t>> rvaArrays;
    std::vector<GuardSpec> guards;
    std::unordered_map<std::string, int64_t> intConstants;
    std::unordered_map<std::string, std::string> stringConstants;
    std::unordered_map<std::string, std::vector<int64_t>> intArrayConstants;
    std::unordered_map<std::string, std::vector<std::string>> stringArrayConstants;

    uint32_t Rva(const char* key, uint32_t fallback = 0) const noexcept {
        if (!key) return fallback;
        const auto it = rvas.find(key);
        return it != rvas.end() ? it->second : fallback;
    }

    int64_t IntConst(const char* key, int64_t fallback = 0) const noexcept {
        if (!key) return fallback;
        const auto it = intConstants.find(key);
        return it != intConstants.end() ? it->second : fallback;
    }

    const std::string* StrConst(const char* key) const noexcept {
        if (!key) return nullptr;
        const auto it = stringConstants.find(key);
        return it != stringConstants.end() ? &it->second : nullptr;
    }
};

struct HostProfileV2 {
    uint32_t      schemaVersion = 0;
    uint32_t      profileRevision = 0;
    uint32_t      minPluginAbi = 0;
    uint32_t      maxPluginAbi = 0;
    bool          forceOverride = false;
    ProfileSource source = ProfileSource::None;
    std::string   generatedAt;
    std::string   profilePathUtf8;
    std::string   rawJsonUtf8;
    HostMeta      host;
    std::unordered_map<std::string, uint64_t> resources;
    std::unordered_map<std::string, uint32_t> vtables;
    std::unordered_map<std::string, DataRefSpec> dataRefs;
    std::unordered_map<std::string, uint32_t> offsets;
    std::unordered_map<std::string, ModuleProfile> modules;

    uint64_t Resource(const char* key, uint64_t fallback = 0) const noexcept {
        if (!key) return fallback;
        const auto it = resources.find(key);
        return it != resources.end() ? it->second : fallback;
    }

    uint32_t Vtable(const char* key, uint32_t fallback = 0) const noexcept {
        if (!key) return fallback;
        const auto it = vtables.find(key);
        return it != vtables.end() ? it->second : fallback;
    }

    uint32_t Offset(const char* key, uint32_t fallback = 0) const noexcept {
        if (!key) return fallback;
        const auto it = offsets.find(key);
        return it != offsets.end() ? it->second : fallback;
    }

    const DataRefSpec* DataRef(const char* key) const noexcept {
        if (!key) return nullptr;
        const auto it = dataRefs.find(key);
        return it != dataRefs.end() ? &it->second : nullptr;
    }

    const ModuleProfile* Module(const char* key) const noexcept {
        if (!key) return nullptr;
        const auto it = modules.find(key);
        return it != modules.end() ? &it->second : nullptr;
    }
};

// ============================================================================
// Typed Channel B T1 Bindings (zero IsCsp515/IsUdm405 in business logic)
// ============================================================================

struct IdleGateBinding {
    bool      present = false;
    uint32_t  rvaResetTimer = 0;
    uint32_t  rvaIdleCompare = 0;
    GuardSpec guardReset{};
    GuardSpec guardCompare{};
    std::vector<GuardSpec> extraGuards;
};

struct WorkTimeDisplayBinding {
    bool      present = false;
    uint32_t  rvaFormatWorkTime = 0;
    uint32_t  rvaFindChild = 0;
    uint32_t  rvaStaticSetText = 0;
    uint32_t  rvaPwStringInit = 0;
    uint32_t  rvaPwStringResize = 0;
    uint32_t  rvaPwStringDestroy = 0;
    uint32_t  rvaSharedRelease = 0;
    uint32_t  durationItemId = 0;
    GuardSpec guardFormat{};
    std::vector<GuardSpec> extraGuards;
};

struct MenuBinding {
    bool      present = false;
    // Hooked functions
    uint32_t  rvaLoadMenu = 0;
    uint32_t  rvaDispatch = 0;
    uint32_t  rvaExecute = 0;
    uint32_t  rvaBuildShortcutCatalog = 0;
    // Required helper functions
    uint32_t  rvaShortcutTraverse = 0;
    uint32_t  rvaShortcutAppendRoot = 0;
    uint32_t  rvaOperatorNew = 0;
    uint32_t  rvaMenuInit = 0;
    uint32_t  rvaSharedCreateControl = 0;
    uint32_t  rvaSharedRelease = 0;
    uint32_t  rvaMenuItemCreate = 0;
    uint32_t  rvaMenuItemSetSubmenu = 0;
    uint32_t  rvaMenuInsertItem = 0;
    uint32_t  rvaRegisterCommand = 0;
    uint32_t  rvaPwStringInit = 0;
    uint32_t  rvaPwStringResize = 0;
    uint32_t  rvaPwStringDestroy = 0;
    uint32_t  rvaEventGetType = 0;
    uint32_t  rvaIsCommandEventType = 0;
    uint32_t  rvaCmdParamUnpack = 0;
    uint32_t  rvaCmdParamDestroy = 0;
    uint32_t  rvaCmdParamPack = 0;
    uint32_t  rvaCmdParamSetEnabled = 0;
    uint32_t  rvaGetAtomId = 0;
    uint32_t  rvaCommandQueryEventGlobal = 0;
    // Optional helpers (gracefully degraded if 0 or guard fails)
    uint32_t  rvaMakeSeparator = 0;
    uint32_t  rvaSetChecked = 0;
    uint32_t  rvaLegacyGettingStarted = 0;
    // Resources & struct offsets
    uint32_t  helpItemId = 0;
    uint16_t  offItemId = 0x08;
    uint16_t  offItemTitle = 0x10;
    uint16_t  offItemMnemonic = 0x40;
    uint16_t  offItemEllipsis = 0x78;
    uint16_t  offItemSubmenu = 0xb0;
    uint16_t  offMenuBegin = 0x08;
    uint16_t  offMenuEnd = 0x10;
    uint16_t  offCmdParamId = 0x08;
    uint16_t  offPwStringHeapPtr = 0x08;
    uint16_t  offPwStringLen = 0x18;
    uint16_t  offPwStringInlineBuf = 0x20;
    // Capabilities (replaces CspHost::IsCsp515() checks)
    bool      capOklabCommands = false;
    bool      capLayerLabelCommand = false;
    bool      capFlipPivotCommands = false;
    bool      capLegacyGettingStartedRepair = false;
    // Guards
    GuardSpec guardLoadMenu{};
    GuardSpec guardDispatch{};
    GuardSpec guardExecute{};
    GuardSpec guardShortcutCatalog{};
    GuardSpec guardShortcutTraverse{};
    bool      hasGuardMakeSeparator = false;
    GuardSpec guardMakeSeparator{};
    bool      hasGuardSetChecked = false;
    GuardSpec guardSetChecked{};
    bool      hasGuardQueryEventGlobal = false;
    GuardSpec guardQueryEventGlobal{};
    std::vector<GuardSpec> extraGuards;
};

struct NativeSkinBinding {
    bool      present = false;
    uint32_t  rvaUiColorTable = 0;
    uint32_t  rvaVImageCreate = 0;
    uint32_t  rvaVImageAlloc = 0;
    uint32_t  rvaContextInit = 0;
    uint32_t  rvaContextDestroy = 0;
    uint32_t  rvaContextSetClip = 0;
    uint32_t  rvaContextAttachImage = 0;
    uint32_t  rvaContextFill = 0;
    uint32_t  rvaTileLock = 0;
    uint32_t  rvaTileUnlock = 0;
    uint32_t  rvaPwStringInit = 0;
    uint32_t  rvaPwStringDestroy = 0;
    uint32_t  rvaDrawCheckBox = 0;
    uint32_t  rvaCreateFrame = 0;
    uint32_t  rvaFrameDraw = 0;
    uint32_t  rvaGetAtomId = 0;
    uint32_t  rvaFrameEventGlobal = 0;
    uint32_t  rvaParamInit = 0;
    uint32_t  rvaParamDestroy = 0;
    uint32_t  rvaParamPack = 0;
    uint32_t  rvaEventInit = 0;
    uint32_t  rvaEventDestroy = 0;
    // Constants
    uint32_t  palettePanelIdx = 6;
    uint32_t  paletteTextIdx = 7;
    uint32_t  paletteControlIdx = 20;
    int32_t   infoIconRect[4] = {60, 40, 92, 72};
    int32_t   checkIconRect[4] = {0, 180, 15, 195};
    std::vector<GuardSpec> guards;
};

// ============================================================================
// Cross-DLL Read-Only C ABI Snapshot (exported by CSPPlusCore.dll)
// ============================================================================
enum class ProfileTrustState : uint32_t {
    Untrusted       = 0,
    VerifiedInstall = 1, // <installDir>\profiles\<sha>.json matched index.json (size + fileSha256)
    CompiledBuiltin = 2, // Built-in compiled host profile table
    DevOverride     = 3, // Explicit developer override (env var or sentinel)
    ScanCacheT1Only = 4  // T1-only runtime scan cache (restricted strictly to T1 fallback modules)
};

enum class ProfilePurpose : uint32_t {
    None               = 0,
    ProductionOfficial = 1,
    DevOverride        = 2,
    RuntimeScanT1Only  = 3
};

enum class ProfileCodeHashState : uint32_t {
    NotConfigured = 0,
    Verified      = 1,
    Mismatch      = 2,
    ReadFailed    = 3
};

inline constexpr uint32_t kProfileScopeNone         = 0u;
inline constexpr uint32_t kProfileScopeChannelACore = 1u << 0;
inline constexpr uint32_t kProfileScopeBrushLab     = 1u << 1;
inline constexpr uint32_t kProfileScopeChannelBAll  = 1u << 2;
inline constexpr uint32_t kProfileScopeChannelBT1   = 1u << 3;
inline constexpr uint32_t kProfileScopeAllOfficial  =
    kProfileScopeChannelACore | kProfileScopeBrushLab | kProfileScopeChannelBAll | kProfileScopeChannelBT1;

#pragma pack(push, 8)
struct HostProfileV2View {
    uint32_t    structSize;             // sizeof(HostProfileV2View)
    uint32_t    abiVersion;             // kPluginAbiVersion (2)
    uint32_t    stageAReady;            // 1 once Stage A (disk SHA-256 + JSON select) finished
    uint32_t    stageBReady;            // 1 once Stage B (runtime .text check) finished
    uint32_t    profileRevision;        // winning profileRevision (0 if unsupported)
    uint32_t    source;                 // static_cast<uint32_t>(ProfileSource)
    uint32_t    family;                 // static_cast<uint32_t>(HostFamily)
    uint32_t    isPackedHost;           // 1 if packed host
    uint32_t    safeModeActive;         // 1 if global crash-guard safe mode is active
    uint32_t    hasProfile;             // 1 if a matching profile was selected
    const char* exeSha256;              // 64-char lowercase hex (empty string if unavailable)
    const char* codeSectionHash;        // optional runtime/profile .text hash
    const char* productVersion;         // e.g. "5.2.0.0"
    const char* displayName;            // e.g. "CLIP STUDIO PAINT 5.2.0"
    const char* profilePathUtf8;        // winning JSON file path (empty for builtin)
    const char* rawJsonUtf8;            // winning JSON UTF-8 content (nullptr/empty for builtin)
    uint32_t    rawJsonLength;          // byte length of rawJsonUtf8
    uint32_t    trustState;             // static_cast<uint32_t>(ProfileTrustState)
    uint32_t    purpose;                // static_cast<uint32_t>(ProfilePurpose)
    uint32_t    codeHashState;          // static_cast<uint32_t>(ProfileCodeHashState)
    uint32_t    allowedModuleScopeMask; // bitmask of kProfileScope*
    uint32_t    reserved[3];
};
#pragma pack(pop)

static_assert(sizeof(HostProfileV2View) == 120, "HostProfileV2View ABI size mismatch");

inline const char* ProfileTrustStateName(ProfileTrustState t) noexcept {
    switch (t) {
    case ProfileTrustState::VerifiedInstall: return "verified-install";
    case ProfileTrustState::CompiledBuiltin: return "compiled-builtin";
    case ProfileTrustState::DevOverride:     return "dev-override";
    case ProfileTrustState::ScanCacheT1Only: return "scan-cache-t1-only";
    default:                                 return "untrusted";
    }
}

inline const char* ProfilePurposeName(ProfilePurpose p) noexcept {
    switch (p) {
    case ProfilePurpose::ProductionOfficial: return "production-official";
    case ProfilePurpose::DevOverride:        return "dev-override";
    case ProfilePurpose::RuntimeScanT1Only:  return "runtime-scan-t1-only";
    default:                                 return "none";
    }
}

inline bool HostProfileViewAllowsScope(const HostProfileV2View* view, uint32_t requiredScopeMask) noexcept {
    if (!view) return false;
    if (view->structSize < sizeof(HostProfileV2View) || view->abiVersion != kPluginAbiVersion) return false;
    if (!view->hasProfile) return false;
    if (view->trustState == static_cast<uint32_t>(ProfileTrustState::Untrusted)) return false;
    if (view->codeHashState == static_cast<uint32_t>(ProfileCodeHashState::Mismatch) ||
        view->codeHashState == static_cast<uint32_t>(ProfileCodeHashState::ReadFailed)) {
        return false;
    }
    return (view->allowedModuleScopeMask & requiredScopeMask) == requiredScopeMask;
}

inline const char* HostFamilyName(HostFamily f) noexcept {
    switch (f) {
    case HostFamily::CspPro: return "csp_pro";
    case HostFamily::CspEx:  return "csp_ex";
    case HostFamily::UdmPro: return "udm_pro";
    case HostFamily::UdmEx:  return "udm_ex";
    default:                 return "unknown";
    }
}

inline const char* ProfileSourceName(ProfileSource s) noexcept {
    switch (s) {
    case ProfileSource::Builtin:     return "builtin";
    case ProfileSource::InstallJson: return "install-json";
    case ProfileSource::AppDataJson: return "appdata-json";
    case ProfileSource::ScanCache:   return "scan-cache";
    default:                         return "none";
    }
}

inline const char* ModuleStatusName(ModuleStatus s) noexcept {
    switch (s) {
    case ModuleStatus::Ready:           return "OK";
    case ModuleStatus::DisabledByUser:  return "DISABLED";
    case ModuleStatus::ProfileMissing:  return "MISSING";
    case ModuleStatus::GuardMismatch:   return "GUARD_FAIL";
    case ModuleStatus::OffsetMismatch:  return "OFFSET_FAIL";
    case ModuleStatus::VtableMismatch:  return "VTABLE_FAIL";
    case ModuleStatus::HookCollision:   return "COLLISION";
    case ModuleStatus::SafeModeBlocked: return "SAFEMODE";
    case ModuleStatus::InitFailed:      return "INIT_FAIL";
    default:                            return "UNINIT";
    }
}

} // namespace CspProfileV2
