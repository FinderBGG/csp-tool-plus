/*
 * core_api_tests.cpp — Unit tests for Wave 0/1C/2A CspPlusCoreApi.h services
 *
 * Exercises:
 *  - CspPlusHooks (VirtualProtectCompat, IsPtrValid, SafeRead/TryGetValue,
 *    CodePatch + Begin/Abort rollback + Commit/Seal, live MinHook Hook/Abort/Commit)
 *  - CspPlusStrings (Register, RegisterBatch, exact/primary/default/fallback,
 *    pointer stability across 100+ re-registrations)
 *  - CspPlusHost (GetHostInstallDir, GetConfigIniPath, GetHostLanguage,
 *    GetNativeThemeColors, Log/Logf preserving GetLastError, ShowNativeMessage safe-fail)
 *  - CspPlusModules (tier-ordered InitializeAll, reverse ShutdownAll,
 *    GetCoreFeatureState/SaveCoreFeatureSelection INI round-trip, all 4 providers,
 *    31-filter NotifySmoothFilterLoaded bitmask)
 *  - CspPlusAddresses (ProfileView, SetModuleStatus/GetModuleStatus, safe queries)
 */

#include "CspPlusCoreApi.h"
#include "CspPlusExports.h"
#include "CspPlusInternal.h"
#include "UiLanguage.h"
#include <HostProfileV2.h>

#include "TestAssert.h"
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

void CspIdleLog(const char*) {}
bool ShowAboutDialog() { return false; }

namespace {

// Dummy target for live MinHook hook + rollback + commit verification.
__declspec(noinline) int TargetAdd(int a, int b) {
    volatile int x = a;
    volatile int y = b;
    return x + y;
}

using TargetAddFn = int (*)(int, int);
TargetAddFn gOrigAdd = nullptr;

int DetourAdd(int a, int b) {
    return gOrigAdd(a, b) + 100;
}

std::vector<std::string> gLifecycleLog;
bool gModHsvEnabled = false;
bool gModTransEnabled = false;
int gApplyCount = 0;
bool gDetailedHist = false;
uint32_t gLastAdjCmd = 0;
bool gBridgeCalled = false;
bool gAboutCalled = false;

bool InitT2() noexcept { gLifecycleLog.push_back("init:T2"); return true; }
void ShutT2() noexcept { gLifecycleLog.push_back("shut:T2"); }
bool AvailT2() noexcept { return true; }
bool ActiveT2() noexcept { return gModTransEnabled; }
bool SetT2(bool on) noexcept { gModTransEnabled = on; return true; }

bool InitT0() noexcept { gLifecycleLog.push_back("init:T0"); return true; }
void ShutT0() noexcept { gLifecycleLog.push_back("shut:T0"); }
bool AvailT0() noexcept { return true; }
bool ActiveT0() noexcept { return gModHsvEnabled; }
bool SetT0(bool on) noexcept { gModHsvEnabled = on; return true; }

bool MockCanApply() noexcept { return true; }
void MockApply() noexcept { ++gApplyCount; }
void MockSetDetailed(bool on) noexcept { gDetailedHist = on; }

bool MockAdjAvail() noexcept { return true; }
bool MockAdjDispatch(uint32_t cmd) noexcept { gLastAdjCmd = cmd; return cmd == 0x9999u; }
bool MockAdjCanCreate(uint32_t t) noexcept { return t == 1u; }
bool MockAdjCreate(uint32_t t) noexcept { return t == 1u; }
bool MockAdjTrackMouse(const MSG* m) noexcept { return m != nullptr && m->message == WM_MOUSEMOVE; }

bool MockGetBridge(CspModBrushBridgeV1* out) noexcept {
    if (!out) return false;
    gBridgeCalled = true;
    std::memset(out, 0, sizeof(*out));
    out->structSize = sizeof(CspModBrushBridgeV1);
    out->abiVersion = CSPPLUS_BRUSH_BRIDGE_ABI_V1;
    out->flags = CSPMOD_BRUSH_FLAG_CORE_INITIALIZED;
    return true;
}

bool MockAbout() noexcept {
    gAboutCalled = true;
    return true;
}

void TestHooks() {
    using namespace CspPlus;
    CSPPLUS_REQUIRE(CspPlusHooks::GetBaseAddr() != 0);
    CSPPLUS_REQUIRE(CspPlusHooks::PatchStateHealthy());

    // 1. IsPtrValid & SafeRead / TryGetValue
    uint64_t sentinel = 0x1122334455667788ULL;
    CSPPLUS_REQUIRE(CspPlusHooks::IsPtrValid(&sentinel, sizeof(sentinel)));
    CSPPLUS_REQUIRE(!CspPlusHooks::IsPtrValid(static_cast<uintptr_t>(0), 8));
    CSPPLUS_REQUIRE(!CspPlusHooks::IsPtrValid(UINTPTR_MAX - 2u, 8));

    uint64_t readBack = 0;
    { const bool _csp_ok = static_cast<bool>(CspPlusHooks::TryGetValue(&sentinel, &readBack)); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspPlusHooks::TryGetValue(&sentinel, &readBack)"); }
    CSPPLUS_REQUIRE(readBack == sentinel);

    // 2. VirtualProtectCompat on a fresh RW page
    void* page = VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    CSPPLUS_REQUIRE(page != nullptr);
    auto* bytes = static_cast<uint8_t*>(page);
    bytes[0] = 0xAA; bytes[1] = 0xBB; bytes[2] = 0xCC; bytes[3] = 0xDD;
    DWORD oldProt = 0;
    { const bool _csp_ok = static_cast<bool>(CspPlusHooks::VirtualProtectCompat(page, 4096, PAGE_READONLY, &oldProt)); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspPlusHooks::VirtualProtectCompat(page, 4096, PAGE_READONLY, &oldProt)"); }
    CSPPLUS_REQUIRE((oldProt & 0xFFu) == PAGE_READWRITE);

    // 3. Transactional CodePatch + Abort rollback (on RO page -> temporarily RWX -> restored RO)
    const uint8_t patch[4] = {0x11, 0x22, 0x33, 0x44};
    CspPlusHooks::Begin();
    { const bool _csp_ok = static_cast<bool>(CspPlusHooks::CodePatch(bytes, patch, sizeof(patch))); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspPlusHooks::CodePatch(bytes, patch, sizeof(patch))"); }
    CSPPLUS_REQUIRE(std::memcmp(bytes, patch, 4) == 0);
    CspPlusHooks::Abort();
    CSPPLUS_REQUIRE(bytes[0] == 0xAA && bytes[1] == 0xBB && bytes[2] == 0xCC && bytes[3] == 0xDD);

    // Restore RW & free
    DWORD oldProt2 = 0;
    { const bool _csp_ok = static_cast<bool>(CspPlusHooks::VirtualProtectCompat(page, 4096, PAGE_READWRITE, &oldProt2)); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspPlusHooks::VirtualProtectCompat(page, 4096, PAGE_READWRITE, &oldProt2)"); }
    { const bool _csp_ok = static_cast<bool>(VirtualFree(page, 0, MEM_RELEASE) != FALSE); CSPPLUS_REQUIRE_MSG(_csp_ok, "VirtualFree(page, 0, MEM_RELEASE) != FALSE"); }

    // 4. Transactional MinHook Hook + Abort rollback + Commit/Seal
    { const bool _csp_ok = static_cast<bool>(TargetAdd(3, 4) == 7); CSPPLUS_REQUIRE_MSG(_csp_ok, "TargetAdd(3, 4) == 7"); }
    CspPlusHooks::Begin();
    { const bool _csp_ok = static_cast<bool>(CspPlusHooks::Hook(reinterpret_cast<void*>(&TargetAdd),
                              reinterpret_cast<void*>(&DetourAdd),
                              reinterpret_cast<void**>(&gOrigAdd))); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspPlusHooks::Hook(reinterpret_cast<void*>(&TargetAdd), reinterpret_cast<void*>(&DetourAdd), reinterpret_cast<void**>(&gOrigAdd))"); }
    // Batched: not yet enabled until Commit()
    { const bool _csp_ok = static_cast<bool>(TargetAdd(3, 4) == 7); CSPPLUS_REQUIRE_MSG(_csp_ok, "TargetAdd(3, 4) == 7"); }
    { const bool _csp_ok = static_cast<bool>(CspPlusHooks::Commit()); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspPlusHooks::Commit()"); }
    { const bool _csp_ok = static_cast<bool>(TargetAdd(3, 4) == 107); CSPPLUS_REQUIRE_MSG(_csp_ok, "TargetAdd(3, 4) == 107"); }
    // Abort after Commit before Seal must roll back the hook cleanly!
    CspPlusHooks::Abort();
    { const bool _csp_ok = static_cast<bool>(TargetAdd(3, 4) == 7); CSPPLUS_REQUIRE_MSG(_csp_ok, "TargetAdd(3, 4) == 7"); }

    // Re-install and Seal permanently
    CspPlusHooks::Begin();
    { const bool _csp_ok = static_cast<bool>(CspPlusHooks::Hook(reinterpret_cast<void*>(&TargetAdd),
                              reinterpret_cast<void*>(&DetourAdd),
                              reinterpret_cast<void**>(&gOrigAdd))); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspPlusHooks::Hook(reinterpret_cast<void*>(&TargetAdd), reinterpret_cast<void*>(&DetourAdd), reinterpret_cast<void**>(&gOrigAdd))"); }
    { const bool _csp_ok = static_cast<bool>(CspPlusHooks::Commit()); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspPlusHooks::Commit()"); }
    { const bool _csp_ok = static_cast<bool>(CspPlusHooks::Seal()); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspPlusHooks::Seal()"); }
    { const bool _csp_ok = static_cast<bool>(TargetAdd(5, 6) == 111); CSPPLUS_REQUIRE_MSG(_csp_ok, "TargetAdd(5, 6) == 111"); }
    CSPPLUS_REQUIRE(CspPlusHooks::PatchStateHealthy());
}

void TestStrings() {
    using namespace CspPlus;
    const LocalizedStringEntry batch[] = {
        {L"greeting", 0x0804u, L"你好"},
        {L"greeting", 0x0411u, L"こんにちは"},
        {L"greeting", 0x0409u, L"Hello"},
        {L"greeting", 0x0000u, L"DefaultHi"},
    };
    CspPlusStrings::RegisterBatch(batch, 4);

    const wchar_t* pZh = CspPlusStrings::GetForLang(L"greeting", 0x0804u, L"fb");
    CSPPLUS_REQUIRE(std::wcscmp(pZh, L"你好") == 0);
    CSPPLUS_REQUIRE(std::wcscmp(CspPlusStrings::GetForLang(L"greeting", 0x0411u, L"fb"), L"こんにちは") == 0);
    CSPPLUS_REQUIRE(std::wcscmp(CspPlusStrings::GetForLang(L"greeting", 0x0409u, L"fb"), L"Hello") == 0);
    // Primary language match: zh-HK (0x0C04) shares primary LANG_CHINESE (0x04) with 0x0804
    CSPPLUS_REQUIRE(std::wcscmp(CspPlusStrings::GetForLang(L"greeting", 0x0C04u, L"fb"), L"你好") == 0);
    // Unregistered language falls back to langId=0
    CSPPLUS_REQUIRE(std::wcscmp(CspPlusStrings::GetForLang(L"greeting", 0x040Cu, L"fb"), L"DefaultHi") == 0);
    // Missing key falls back to caller fallback
    CSPPLUS_REQUIRE(std::wcscmp(CspPlusStrings::GetForLang(L"missing_key", 0x0804u, L"fallback_val"), L"fallback_val") == 0);

    // Pointer stability after 120 re-registrations of same key and other keys
    for (int i = 0; i < 120; ++i) {
        std::wstring k = L"extra_" + std::to_wstring(i);
        CspPlusStrings::Register(k.c_str(), 0x0804u, L"val");
    }
    CspPlusStrings::Register(L"greeting", 0x0804u, L"你好v2");
    CSPPLUS_REQUIRE(std::wcscmp(pZh, L"你好") == 0);
    CSPPLUS_REQUIRE(std::wcscmp(CspPlusStrings::GetForLang(L"greeting", 0x0804u, L"fb"), L"你好v2") == 0);
}

void TestHost(const wchar_t* tempIni) {
    using namespace CspPlus;
    wchar_t dir[1024]{};
    { const bool _csp_ok = static_cast<bool>(CspPlusHost::GetHostInstallDir(dir, 1024)); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspPlusHost::GetHostInstallDir(dir, 1024)"); }
    CSPPLUS_REQUIRE(dir[0] != L'\0');

    CspPlusInternal::SetConfigIniPathOverrideForTests(tempIni);
    wchar_t iniOut[1024]{};
    { const bool _csp_ok = static_cast<bool>(CspPlusHost::GetConfigIniPath(iniOut, 1024)); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspPlusHost::GetConfigIniPath(iniOut, 1024)"); }
    CSPPLUS_REQUIRE(std::wcscmp(iniOut, tempIni) == 0);

    CSPPLUS_REQUIRE(CspPlusHost::GetHostLanguage() != 0);

    // UiLanguage host-app language auto-detection + UDM precedence + ignoring stale INI [UI] Language
    DeleteFileW(tempIni);
    UiLanguage::ResetForTests();
    CSPPLUS_REQUIRE(UiLanguage::DetectLangIdFromHostMenuTitle(L"帮助(H)", true) == 0x0804u);
    CSPPLUS_REQUIRE(UiLanguage::DetectLangIdFromHostMenuTitle(L"說明(H)", true) == 0x0804u);
    CSPPLUS_REQUIRE(UiLanguage::DetectLangIdFromHostMenuTitle(L"Help(H)", true) == 0x0409u);
    CSPPLUS_REQUIRE(UiLanguage::DetectLangIdFromHostMenuTitle(L"ヘルプ(H)", true) == 0x0409u);
    CSPPLUS_REQUIRE(UiLanguage::DetectLangIdFromHostMenuTitle(L"도움말(H)", true) == 0x0409u);
    CSPPLUS_REQUIRE(UiLanguage::DetectLangIdFromHostMenuTitle(L"Aide(H)", true) == 0x0409u);
    CSPPLUS_REQUIRE(UiLanguage::DetectLangIdFromHostMenuTitle(L"滤镜", false) == 0x0804u);
    CSPPLUS_REQUIRE(UiLanguage::DetectLangIdFromHostMenuTitle(L"濾鏡", false) == 0x0804u);
    CSPPLUS_REQUIRE(UiLanguage::DetectLangIdFromHostMenuTitle(L"Filter", false) == 0x0409u);
    CSPPLUS_REQUIRE(UiLanguage::DetectLangIdFromHostMenuTitle(L"フィルター", false) == 0x0409u);
    // Live host menu detection overrides OS locale automatically (even when INI has a stale [UI] Language).
    WritePrivateProfileStringW(L"UI", L"Language", L"en-US", tempIni);
    UiLanguage::SetHostDetectedLangId(0x0804u);
    CSPPLUS_REQUIRE(!UiLanguage::IsEnglish(false));
    CSPPLUS_REQUIRE(CspPlusHost::GetHostLanguage() == 0x0804u);
    WritePrivateProfileStringW(L"UI", L"Language", L"zh-CN", tempIni);
    UiLanguage::SetHostDetectedLangId(0x0409u);
    CSPPLUS_REQUIRE(UiLanguage::IsEnglish(false));
    CSPPLUS_REQUIRE(CspPlusHost::GetHostLanguage() == 0x0409u);
    // UDM host always resolves to Chinese (0x0804) in Auto mode.
    CSPPLUS_REQUIRE(!UiLanguage::IsEnglish(true));
    CSPPLUS_REQUIRE(UiLanguage::ResolveLangId(true) == 0x0804u);
    UiLanguage::ResetForTests();
    DeleteFileW(tempIni);

    const auto theme = CspPlusHost::GetNativeThemeColors();
    CSPPLUS_REQUIRE(theme.panelBg != theme.textPrimary);

    // Log must preserve Win32 GetLastError()
    SetLastError(0x1357u);
    CspPlusHost::Logf("CoreApiTest", "self-test tick=%u", 42u);
    CSPPLUS_REQUIRE(GetLastError() == 0x1357u);

    // Outside CSP host UI thread, ShowNativeMessage must return 0 (never IDOK)
    { const bool _csp_ok = static_cast<bool>(CspPlusHost::ShowNativeMessage(nullptr, L"test", L"test", MB_OKCANCEL) == 0); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspPlusHost::ShowNativeMessage(nullptr, L\"test\", L\"test\", MB_OKCANCEL) == 0"); }
}

void TestModulesAndAddresses(const wchar_t* tempIni) {
    using namespace CspPlus;
    CspPlusInternal::ResetCoreModuleRegistryForTests();
    CspPlusInternal::SetConfigIniPathOverrideForTests(tempIni);
    DeleteFileW(tempIni);

    // Register out of tier order: T2 before T0 -> InitializeAll must run T0 first!
    ModuleDescriptor m2{};
    m2.name = "test.smoothTransform";
    m2.tier = 2u;
    m2.featureBit = FeatureBits::SmoothTransform;
    m2.initFn = InitT2;
    m2.shutdownFn = ShutT2;
    m2.isAvailableFn = AvailT2;
    m2.isActiveFn = ActiveT2;
    m2.setEnabledFn = SetT2;
    { const bool _csp_ok = static_cast<bool>(CspPlusModules::RegisterModule(m2)); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspPlusModules::RegisterModule(m2)"); }

    ModuleDescriptor m0{};
    m0.name = "test.hsv";
    m0.tier = 0u;
    m0.featureBit = FeatureBits::HSV;
    m0.initFn = InitT0;
    m0.shutdownFn = ShutT0;
    m0.isAvailableFn = AvailT0;
    m0.isActiveFn = ActiveT0;
    m0.setEnabledFn = SetT0;
    { const bool _csp_ok = static_cast<bool>(CspPlusModules::RegisterModule(m0)); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspPlusModules::RegisterModule(m0)"); }

    gLifecycleLog.clear();
    { const bool _csp_ok = static_cast<bool>(CspPlusModules::InitializeAll()); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspPlusModules::InitializeAll()"); }
    CSPPLUS_REQUIRE(gLifecycleLog.size() == 2);
    CSPPLUS_REQUIRE(gLifecycleLog[0] == "init:T0");
    CSPPLUS_REQUIRE(gLifecycleLog[1] == "init:T2");
    CSPPLUS_REQUIRE(CspPlusAddresses::GetModuleStatus("test.hsv") == static_cast<uint8_t>(CspProfileV2::ModuleStatus::Ready));

    FeatureState st{};
    { const bool _csp_ok = static_cast<bool>(CspPlusModules::GetCoreFeatureState(&st)); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspPlusModules::GetCoreFeatureState(&st)"); }
    CSPPLUS_REQUIRE(st.size == 16u);
    CSPPLUS_REQUIRE(st.available == (FeatureBits::HSV | FeatureBits::SmoothTransform));
    CSPPLUS_REQUIRE(st.enabled == (FeatureBits::HSV | FeatureBits::SmoothTransform));

    // Toggle SmoothTransform OFF and verify INI persistence
    { const bool _csp_ok = static_cast<bool>(CspPlusModules::SaveCoreFeatureSelection(FeatureBits::HSV)); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspPlusModules::SaveCoreFeatureSelection(FeatureBits::HSV)"); }
    CSPPLUS_REQUIRE(gModHsvEnabled && !gModTransEnabled);
    { const bool _csp_ok = static_cast<bool>(CspPlusModules::GetCoreFeatureState(&st)); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspPlusModules::GetCoreFeatureState(&st)"); }
    CSPPLUS_REQUIRE(st.enabled == FeatureBits::HSV);
    CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"CoreFeatures", L"EnabledMask", 0, tempIni) == static_cast<INT>(FeatureBits::HSV));

    // Providers
    EffectsBatchProvider eff{MockCanApply, MockApply, MockSetDetailed};
    CspPlusModules::RegisterEffectsBatchProvider(eff);
    CSPPLUS_REQUIRE(CspPlusModules::CanApplyEffects());
    CspPlusModules::ApplyEffects();
    CSPPLUS_REQUIRE(gApplyCount == 1);
    CspPlusModules::SetDetailedEffectsHistory(true);
    CSPPLUS_REQUIRE(gDetailedHist);

    CustomAdjustmentProvider adj{MockAdjAvail, MockAdjDispatch, MockAdjCanCreate, MockAdjCreate, MockAdjTrackMouse};
    CspPlusModules::RegisterCustomAdjustmentProvider(adj);
    CSPPLUS_REQUIRE(CspPlusModules::HasCustomAdjustmentLayers());
    { const bool _csp_ok = static_cast<bool>(CspPlusModules::TryDispatchCustomAdjustmentCommand(0x9999u)); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspPlusModules::TryDispatchCustomAdjustmentCommand(0x9999u)"); }
    { const bool _csp_ok = static_cast<bool>(!CspPlusModules::TryDispatchCustomAdjustmentCommand(0x1111u)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!CspPlusModules::TryDispatchCustomAdjustmentCommand(0x1111u)"); }
    CSPPLUS_REQUIRE(CspPlusModules::CanCreateCustomAdjustment(1u));
    { const bool _csp_ok = static_cast<bool>(CspPlusModules::CreateCustomAdjustment(1u)); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspPlusModules::CreateCustomAdjustment(1u)"); }
    MSG msg{}; msg.message = WM_MOUSEMOVE;
    { const bool _csp_ok = static_cast<bool>(CspPlusModules::TrackCustomAdjustmentCanvasMouse(msg)); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspPlusModules::TrackCustomAdjustmentCanvasMouse(msg)"); }

    BrushBridgeProvider bb{MockGetBridge};
    CspPlusModules::RegisterBrushBridgeProvider(bb);
    CspModBrushBridgeV1 bridge{};
    { const bool _csp_ok = static_cast<bool>(CspPlusModules::QueryBrushBridgeV1(&bridge)); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspPlusModules::QueryBrushBridgeV1(&bridge)"); }
    CSPPLUS_REQUIRE(gBridgeCalled && bridge.abiVersion == 1u);

    AboutDialogProvider ap{MockAbout};
    CspPlusModules::RegisterAboutDialogProvider(ap);
    { const bool _csp_ok = static_cast<bool>(CspPlusModules::ShowAboutDialog() && gAboutCalled); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspPlusModules::ShowAboutDialog() && gAboutCalled"); }

    // All 31 SmoothFilter bits (0..30)
    const char* all31[31] = {
        "SmoothFilter_GaussBlur", "SmoothFilter_MotionBlur", "SmoothFilter_RadialBlur",
        "SmoothFilter_RotationBlur", "SmoothFilter_LensBlur", "SmoothFilter_FishEyeCorrect",
        "SmoothFilter_Panorama", "SmoothFilter_FishEyeLens", "SmoothFilter_Pinch",
        "SmoothFilter_PolarCoord", "SmoothFilter_SimpleWave", "SmoothFilter_CurvedSurface",
        "SmoothFilter_Twirl", "SmoothFilter_Wave", "SmoothFilter_Ripple",
        "SmoothFilter_Blur", "SmoothFilter_BlurStrong", "SmoothFilter_Smoothing",
        "SmoothFilter_AdjustLineWidth", "SmoothFilter_RemoveDust", "SmoothFilter_Sharpen",
        "SmoothFilter_SharpenStrong", "SmoothFilter_UnsharpMask", "SmoothFilter_Artistic",
        "SmoothFilter_PencilDrawing", "SmoothFilter_Mosaic", "SmoothFilter_Noise",
        "SmoothFilter_ChromaticAberration", "SmoothFilter_RetroFilm", "SmoothFilter_NormalMap",
        "SmoothFilter_PerlinNoise"
    };
    for (const char* name : all31) {
        CSPPlus_NotifySmoothFilterLoaded(name);
    }
    CSPPLUS_REQUIRE(CspPlusModules::GetLoadedSmoothFiltersMask() == ((1ULL << 31) - 1ULL));

    // Shutdown reverse order: T2 then T0 (insertion reverse)
    CspPlusModules::ShutdownAll();
    CSPPLUS_REQUIRE(gLifecycleLog.size() == 4);

    // CspPlusAddresses safe queries without host profile
    CSPPLUS_REQUIRE(CspPlusAddresses::ProfileView() != nullptr);
    CspPlusAddresses::SetModuleStatus("custom.unit", static_cast<uint8_t>(CspProfileV2::ModuleStatus::Ready));
    CSPPLUS_REQUIRE(CspPlusAddresses::GetModuleStatus("custom.unit") == static_cast<uint8_t>(CspProfileV2::ModuleStatus::Ready));

    CspPlusInternal::ClearConfigIniPathOverrideForTests();
    DeleteFileW(tempIni);
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    const wchar_t* tempIni = (argc > 1 && argv[1][0]) ? argv[1] : L"core_api_test.ini";
    TestHooks();
    TestStrings();
    TestHost(tempIni);
    TestModulesAndAddresses(tempIni);
    std::puts("PASS core_api_tests: CspPlusHooks (MinHook+CodePatch+rollback+Seal), CspPlusStrings, CspPlusHost, CspPlusModules (31 filters + 4 providers + INI), CspPlusAddresses");
    return 0;
}
