#include "CspPlusCoreApi.h"

#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace CspPlus
{
namespace
{
struct StringKey
{
    std::wstring id;
    LANGID lang;
    bool operator<(const StringKey& o) const noexcept
    {
        return id != o.id ? id < o.id : lang < o.lang;
    }
};

std::map<StringKey, std::wstring>& StringStore()
{
    static std::map<StringKey, std::wstring> s;
    return s;
}

LANGID gHostLang = 0x0804u; // Default zh-CN for native visual self-test
NativeThemeColors gTheme{};
std::vector<ModuleDescriptor> gModules;
CustomAdjustmentProvider gCustomAdjProvider{};
} // namespace

// Hooks stubs (minimal in-process test harness)
uintptr_t CspPlusHooks::GetBaseAddr() noexcept { return 0; }
HMODULE CspPlusHooks::GetCoreModule() noexcept { return ::GetModuleHandleW(nullptr); }
bool CspPlusHooks::VirtualProtectCompat(void* a, size_t s, DWORD p, DWORD* oldP) noexcept
{
    return ::VirtualProtect(a, s, p, oldP) != FALSE;
}
void CspPlusHooks::Begin() noexcept {}
bool CspPlusHooks::Hook(void*, void*, void**, HookReg) noexcept { return false; }
bool CspPlusHooks::HookRva(uint32_t, void*, void**, HookReg) noexcept { return false; }
bool CspPlusHooks::Commit() noexcept { return true; }
void CspPlusHooks::Abort() noexcept {}
bool CspPlusHooks::Seal() noexcept { return true; }
bool CspPlusHooks::CodePatch(void*, const void*, size_t) noexcept { return false; }
bool CspPlusHooks::CodePatchRva(uint32_t, const void*, size_t) noexcept { return false; }
bool CspPlusHooks::PatchStateHealthy() noexcept { return true; }
bool CspPlusHooks::IsPtrValid(uintptr_t addr, size_t) noexcept { return addr != 0; }
bool CspPlusHooks::SafeRead(uintptr_t addr, void* outBuf, size_t sz) noexcept
{
    if (!addr || !outBuf || !sz) return false;
    std::memcpy(outBuf, reinterpret_cast<const void*>(addr), sz);
    return true;
}
bool CspPlusHooks::VerifyGuard(const CspProfileV2::GuardSpec&) noexcept { return false; }
bool CspPlusHooks::VerifyGuards(const CspProfileV2::GuardSpec*, size_t) noexcept { return false; }
bool CspPlusHooks::ResolveDataRef(const CspProfileV2::DataRefSpec&, void**) noexcept { return false; }

// Addresses stubs
const CspProfileV2::HostProfileV2* CspPlusAddresses::Profile() noexcept { return nullptr; }
const CspProfileV2::HostProfileV2View* CspPlusAddresses::ProfileView() noexcept { return nullptr; }
bool CspPlusAddresses::HasProfile() noexcept { return false; }
bool CspPlusAddresses::IsStageBValid() noexcept { return false; }
bool CspPlusAddresses::IsPackedHost() noexcept { return false; }
CspProfileV2::HostFamily CspPlusAddresses::Family() noexcept { return static_cast<CspProfileV2::HostFamily>(0); }
std::string_view CspPlusAddresses::ProductVersion() noexcept { return {}; }
std::string_view CspPlusAddresses::DisplayName() noexcept { return {}; }
std::string_view CspPlusAddresses::ExeSha256() noexcept { return {}; }
const CspProfileV2::ModuleProfile* CspPlusAddresses::Module(const char*) noexcept { return nullptr; }
bool CspPlusAddresses::HasVerifiedModule(const char*) noexcept { return false; }
uint32_t CspPlusAddresses::GetModuleRva(const char*, const char*, uint32_t fb) noexcept { return fb; }
void* CspPlusAddresses::GetModuleAddress(const char*, const char*) noexcept { return nullptr; }
int64_t CspPlusAddresses::GetModuleIntConst(const char*, const char*, int64_t fb) noexcept { return fb; }
void* CspPlusAddresses::GetCoreAddress(const char*) noexcept { return nullptr; }
uint32_t CspPlusAddresses::GetCoreRva(const char*, uint32_t fb) noexcept { return fb; }
uint64_t CspPlusAddresses::GetResourceId(const char*, uint64_t fb) noexcept { return fb; }
uint32_t CspPlusAddresses::GetVtableRva(const char*, uint32_t fb) noexcept { return fb; }
uint32_t CspPlusAddresses::GetOffset(const char*, uint32_t fb) noexcept { return fb; }
void* CspPlusAddresses::ResolveDataRef(const char*) noexcept { return nullptr; }
bool CspPlusAddresses::IsStageBlocked(const char*, uint32_t) noexcept { return false; }
void CspPlusAddresses::EnterStage(const char*) noexcept {}
void CspPlusAddresses::SetModuleStatus(const char*, uint8_t) noexcept {}
uint8_t CspPlusAddresses::GetModuleStatus(const char*) noexcept { return 0; }

// Host stubs
HWND CspPlusHost::GetNativeWindowHandle() noexcept { return nullptr; }
bool CspPlusHost::EnsureMainWindowSubclass() noexcept { return false; }
bool CspPlusHost::GetCurrentProjCanvasSize(uint32_t*, uint32_t*) noexcept { return false; }
LANGID CspPlusHost::GetHostLanguage() noexcept { return gHostLang; }
bool CspPlusHost::IsDarkTheme() noexcept { return gTheme.isDark; }
NativeThemeColors CspPlusHost::GetNativeThemeColors() noexcept { return gTheme; }
bool CspPlusHost::GetConfigIniPath(wchar_t*, size_t) noexcept { return false; }
std::wstring CspPlusHost::GetConfigIniPathString() { return {}; }
bool CspPlusHost::GetHostInstallDir(wchar_t*, size_t) noexcept { return false; }
std::wstring CspPlusHost::GetHostInstallDirString() { return {}; }
void CspPlusHost::Log(const char*, const char*) noexcept {}
void CspPlusHost::Logf(const char*, const char*, ...) noexcept {}
int CspPlusHost::ShowNativeMessage(HWND, const wchar_t*, const wchar_t*, UINT) noexcept { return IDOK; }

// Strings registry
const wchar_t* CspPlusStrings::Get(const wchar_t* stringId, const wchar_t* fallback) noexcept
{
    return GetForLang(stringId, gHostLang, fallback);
}

const wchar_t* CspPlusStrings::GetForLang(const wchar_t* stringId, LANGID langId, const wchar_t* fallback) noexcept
{
    if (!stringId) return fallback;
    const auto& store = StringStore();
    if (const auto it = store.find({stringId, langId}); it != store.end())
        return it->second.c_str();
    if (const auto it = store.find({stringId, 0u}); it != store.end())
        return it->second.c_str();
    return fallback;
}

std::wstring CspPlusStrings::GetString(const wchar_t* stringId, const wchar_t* fallback)
{
    const wchar_t* s = Get(stringId, fallback);
    return s ? std::wstring(s) : std::wstring();
}

void CspPlusStrings::Register(const wchar_t* stringId, LANGID langId, const wchar_t* value)
{
    if (stringId && value)
        StringStore()[{stringId, langId}] = value;
}

void CspPlusStrings::RegisterBatch(const LocalizedStringEntry* entries, size_t count)
{
    if (!entries) return;
    for (size_t i = 0; i < count; ++i)
        Register(entries[i].id, entries[i].langId, entries[i].value);
}

// Modules registry
bool CspPlusModules::RegisterModule(const ModuleDescriptor& desc) noexcept
{
    gModules.push_back(desc);
    return true;
}
bool CspPlusModules::InitializeAll() noexcept { return true; }
void CspPlusModules::ShutdownAll() noexcept {}
bool CspPlusModules::GetCoreFeatureState(FeatureState*) noexcept { return false; }
bool CspPlusModules::SaveCoreFeatureSelection(uint32_t) noexcept { return false; }
void CspPlusModules::RegisterEffectsBatchProvider(const EffectsBatchProvider&) noexcept {}
bool CspPlusModules::CanApplyEffects() noexcept { return false; }
void CspPlusModules::ApplyEffects() noexcept {}
void CspPlusModules::SetDetailedEffectsHistory(bool) noexcept {}
void CspPlusModules::RegisterCustomAdjustmentProvider(const CustomAdjustmentProvider& p) noexcept
{
    gCustomAdjProvider = p;
}
bool CspPlusModules::HasCustomAdjustmentLayers() noexcept
{
    return gCustomAdjProvider.available && gCustomAdjProvider.available();
}
bool CspPlusModules::TryDispatchCustomAdjustmentCommand(uint32_t cmdId) noexcept
{
    return gCustomAdjProvider.tryDispatchCommand && gCustomAdjProvider.tryDispatchCommand(cmdId);
}
bool CspPlusModules::CanCreateCustomAdjustment(uint32_t typeId) noexcept
{
    return gCustomAdjProvider.canCreateByType && gCustomAdjProvider.canCreateByType(typeId);
}
bool CspPlusModules::CreateCustomAdjustment(uint32_t typeId) noexcept
{
    return gCustomAdjProvider.createByType && gCustomAdjProvider.createByType(typeId);
}
bool CspPlusModules::TrackCustomAdjustmentCanvasMouse(const MSG& msg) noexcept
{
    return gCustomAdjProvider.trackCanvasMouse && gCustomAdjProvider.trackCanvasMouse(&msg);
}
void CspPlusModules::RegisterBrushBridgeProvider(const BrushBridgeProvider&) noexcept {}
bool CspPlusModules::QueryBrushBridgeV1(CspModBrushBridgeV1*) noexcept { return false; }
void CspPlusModules::RegisterAboutDialogProvider(const AboutDialogProvider&) noexcept {}
bool CspPlusModules::ShowAboutDialog() noexcept { return false; }
void CspPlusModules::NotifySmoothFilterLoaded(const char*) noexcept {}
uint64_t CspPlusModules::GetLoadedSmoothFiltersMask() noexcept { return 0; }

// Test helpers
namespace TestMock
{
void SetHostLang(LANGID lang) noexcept { gHostLang = lang; }
size_t RegisteredModuleCount() noexcept { return gModules.size(); }
const ModuleDescriptor* FindModule(const char* name) noexcept
{
    for (const auto& m : gModules)
        if (m.name && name && std::strcmp(m.name, name) == 0)
            return &m;
    return nullptr;
}
const CustomAdjustmentProvider& CurrentCustomAdjProvider() noexcept { return gCustomAdjProvider; }
} // namespace TestMock

} // namespace CspPlus
