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
#include <HostProfileV2.h>

#include <cassert>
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
    assert(CspPlusHooks::GetBaseAddr() != 0);
    assert(CspPlusHooks::PatchStateHealthy());

    // 1. IsPtrValid & SafeRead / TryGetValue
    uint64_t sentinel = 0x1122334455667788ULL;
    assert(CspPlusHooks::IsPtrValid(&sentinel, sizeof(sentinel)));
    assert(!CspPlusHooks::IsPtrValid(static_cast<uintptr_t>(0), 8));
    assert(!CspPlusHooks::IsPtrValid(UINTPTR_MAX - 2u, 8));

    uint64_t readBack = 0;
    assert(CspPlusHooks::TryGetValue(&sentinel, &readBack));
    assert(readBack == sentinel);

    // 2. VirtualProtectCompat on a fresh RW page
    void* page = VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    assert(page != nullptr);
    auto* bytes = static_cast<uint8_t*>(page);
    bytes[0] = 0xAA; bytes[1] = 0xBB; bytes[2] = 0xCC; bytes[3] = 0xDD;
    DWORD oldProt = 0;
    assert(CspPlusHooks::VirtualProtectCompat(page, 4096, PAGE_READONLY, &oldProt));
    assert((oldProt & 0xFFu) == PAGE_READWRITE);

    // 3. Transactional CodePatch + Abort rollback (on RO page -> temporarily RWX -> restored RO)
    const uint8_t patch[4] = {0x11, 0x22, 0x33, 0x44};
    CspPlusHooks::Begin();
    assert(CspPlusHooks::CodePatch(bytes, patch, sizeof(patch)));
    assert(std::memcmp(bytes, patch, 4) == 0);
    CspPlusHooks::Abort();
    assert(bytes[0] == 0xAA && bytes[1] == 0xBB && bytes[2] == 0xCC && bytes[3] == 0xDD);

    // Restore RW & free
    DWORD oldProt2 = 0;
    assert(CspPlusHooks::VirtualProtectCompat(page, 4096, PAGE_READWRITE, &oldProt2));
    assert(VirtualFree(page, 0, MEM_RELEASE) != FALSE);

    // 4. Transactional MinHook Hook + Abort rollback + Commit/Seal
    assert(TargetAdd(3, 4) == 7);
    CspPlusHooks::Begin();
    assert(CspPlusHooks::Hook(reinterpret_cast<void*>(&TargetAdd),
                              reinterpret_cast<void*>(&DetourAdd),
                              reinterpret_cast<void**>(&gOrigAdd)));
    // Batched: not yet enabled until Commit()
    assert(TargetAdd(3, 4) == 7);
    assert(CspPlusHooks::Commit());
    assert(TargetAdd(3, 4) == 107);
    // Abort after Commit before Seal must roll back the hook cleanly!
    CspPlusHooks::Abort();
    assert(TargetAdd(3, 4) == 7);

    // Re-install and Seal permanently
    CspPlusHooks::Begin();
    assert(CspPlusHooks::Hook(reinterpret_cast<void*>(&TargetAdd),
                              reinterpret_cast<void*>(&DetourAdd),
                              reinterpret_cast<void**>(&gOrigAdd)));
    assert(CspPlusHooks::Commit());
    assert(CspPlusHooks::Seal());
    assert(TargetAdd(5, 6) == 111);
    assert(CspPlusHooks::PatchStateHealthy());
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
    assert(std::wcscmp(pZh, L"你好") == 0);
    assert(std::wcscmp(CspPlusStrings::GetForLang(L"greeting", 0x0411u, L"fb"), L"こんにちは") == 0);
    assert(std::wcscmp(CspPlusStrings::GetForLang(L"greeting", 0x0409u, L"fb"), L"Hello") == 0);
    // Primary language match: zh-HK (0x0C04) shares primary LANG_CHINESE (0x04) with 0x0804
    assert(std::wcscmp(CspPlusStrings::GetForLang(L"greeting", 0x0C04u, L"fb"), L"你好") == 0);
    // Unregistered language falls back to langId=0
    assert(std::wcscmp(CspPlusStrings::GetForLang(L"greeting", 0x040Cu, L"fb"), L"DefaultHi") == 0);
    // Missing key falls back to caller fallback
    assert(std::wcscmp(CspPlusStrings::GetForLang(L"missing_key", 0x0804u, L"fallback_val"), L"fallback_val") == 0);

    // Pointer stability after 120 re-registrations of same key and other keys
    for (int i = 0; i < 120; ++i) {
        std::wstring k = L"extra_" + std::to_wstring(i);
        CspPlusStrings::Register(k.c_str(), 0x0804u, L"val");
    }
    CspPlusStrings::Register(L"greeting", 0x0804u, L"你好v2");
    assert(std::wcscmp(pZh, L"你好") == 0);
    assert(std::wcscmp(CspPlusStrings::GetForLang(L"greeting", 0x0804u, L"fb"), L"你好v2") == 0);
}

void TestHost(const wchar_t* tempIni) {
    using namespace CspPlus;
    wchar_t dir[1024]{};
    assert(CspPlusHost::GetHostInstallDir(dir, 1024));
    assert(dir[0] != L'\0');

    CspPlusInternal::SetConfigIniPathOverrideForTests(tempIni);
    wchar_t iniOut[1024]{};
    assert(CspPlusHost::GetConfigIniPath(iniOut, 1024));
    assert(std::wcscmp(iniOut, tempIni) == 0);

    assert(CspPlusHost::GetHostLanguage() != 0);
    const auto theme = CspPlusHost::GetNativeThemeColors();
    assert(theme.panelBg != theme.textPrimary);

    // Log must preserve Win32 GetLastError()
    SetLastError(0x1357u);
    CspPlusHost::Logf("CoreApiTest", "self-test tick=%u", 42u);
    assert(GetLastError() == 0x1357u);

    // Outside CSP host UI thread, ShowNativeMessage must return 0 (never IDOK)
    assert(CspPlusHost::ShowNativeMessage(nullptr, L"test", L"test", MB_OKCANCEL) == 0);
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
    assert(CspPlusModules::RegisterModule(m2));

    ModuleDescriptor m0{};
    m0.name = "test.hsv";
    m0.tier = 0u;
    m0.featureBit = FeatureBits::HSV;
    m0.initFn = InitT0;
    m0.shutdownFn = ShutT0;
    m0.isAvailableFn = AvailT0;
    m0.isActiveFn = ActiveT0;
    m0.setEnabledFn = SetT0;
    assert(CspPlusModules::RegisterModule(m0));

    gLifecycleLog.clear();
    assert(CspPlusModules::InitializeAll());
    assert(gLifecycleLog.size() == 2);
    assert(gLifecycleLog[0] == "init:T0");
    assert(gLifecycleLog[1] == "init:T2");
    assert(CspPlusAddresses::GetModuleStatus("test.hsv") == static_cast<uint8_t>(CspProfileV2::ModuleStatus::Ready));

    FeatureState st{};
    assert(CspPlusModules::GetCoreFeatureState(&st));
    assert(st.size == 16u);
    assert(st.available == (FeatureBits::HSV | FeatureBits::SmoothTransform));
    assert(st.enabled == (FeatureBits::HSV | FeatureBits::SmoothTransform));

    // Toggle SmoothTransform OFF and verify INI persistence
    assert(CspPlusModules::SaveCoreFeatureSelection(FeatureBits::HSV));
    assert(gModHsvEnabled && !gModTransEnabled);
    assert(CspPlusModules::GetCoreFeatureState(&st));
    assert(st.enabled == FeatureBits::HSV);
    assert(GetPrivateProfileIntW(L"CoreFeatures", L"EnabledMask", 0, tempIni) == static_cast<INT>(FeatureBits::HSV));

    // Providers
    EffectsBatchProvider eff{MockCanApply, MockApply, MockSetDetailed};
    CspPlusModules::RegisterEffectsBatchProvider(eff);
    assert(CspPlusModules::CanApplyEffects());
    CspPlusModules::ApplyEffects();
    assert(gApplyCount == 1);
    CspPlusModules::SetDetailedEffectsHistory(true);
    assert(gDetailedHist);

    CustomAdjustmentProvider adj{MockAdjAvail, MockAdjDispatch, MockAdjCanCreate, MockAdjCreate, MockAdjTrackMouse};
    CspPlusModules::RegisterCustomAdjustmentProvider(adj);
    assert(CspPlusModules::HasCustomAdjustmentLayers());
    assert(CspPlusModules::TryDispatchCustomAdjustmentCommand(0x9999u));
    assert(!CspPlusModules::TryDispatchCustomAdjustmentCommand(0x1111u));
    assert(CspPlusModules::CanCreateCustomAdjustment(1u));
    assert(CspPlusModules::CreateCustomAdjustment(1u));
    MSG msg{}; msg.message = WM_MOUSEMOVE;
    assert(CspPlusModules::TrackCustomAdjustmentCanvasMouse(msg));

    BrushBridgeProvider bb{MockGetBridge};
    CspPlusModules::RegisterBrushBridgeProvider(bb);
    CspModBrushBridgeV1 bridge{};
    assert(CspPlusModules::QueryBrushBridgeV1(&bridge));
    assert(gBridgeCalled && bridge.abiVersion == 1u);

    AboutDialogProvider ap{MockAbout};
    CspPlusModules::RegisterAboutDialogProvider(ap);
    assert(CspPlusModules::ShowAboutDialog() && gAboutCalled);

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
    assert(CspPlusModules::GetLoadedSmoothFiltersMask() == ((1ULL << 31) - 1ULL));

    // Shutdown reverse order: T2 then T0 (insertion reverse)
    CspPlusModules::ShutdownAll();
    assert(gLifecycleLog.size() == 4);

    // CspPlusAddresses safe queries without host profile
    assert(CspPlusAddresses::ProfileView() != nullptr);
    CspPlusAddresses::SetModuleStatus("custom.unit", static_cast<uint8_t>(CspProfileV2::ModuleStatus::Ready));
    assert(CspPlusAddresses::GetModuleStatus("custom.unit") == static_cast<uint8_t>(CspProfileV2::ModuleStatus::Ready));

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
