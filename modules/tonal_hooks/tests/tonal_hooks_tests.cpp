#include "../TonalHooks.h"
#include "../TonalPatchSlot.h"
#include "CspPlusCoreApi.h"

#include <Windows.h>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

// ============================================================================
// Self-contained Mock CspPlusCoreApi Harness for Standalone Tonal Hooks Tests
// ============================================================================
namespace CspPlus
{
namespace TestHarness
{
bool gCoreVerified = true;
std::set<std::string> gBlockedStages;
std::map<std::string, void*> gModuleAddrs;
std::map<std::string, void*> gCoreAddrs;
std::map<void*, void*> gDetours; // target -> detour
std::vector<ModuleDescriptor> gRegisteredModules;

void Reset()
{
    gCoreVerified = true;
    gBlockedStages.clear();
    gModuleAddrs.clear();
    gCoreAddrs.clear();
    gDetours.clear();
}
} // namespace TestHarness

uintptr_t CspPlusHooks::GetBaseAddr() noexcept { return 0; }
HMODULE CspPlusHooks::GetCoreModule() noexcept { return ::GetModuleHandleW(nullptr); }
bool CspPlusHooks::VirtualProtectCompat(void* a, size_t s, DWORD p, DWORD* oldP) noexcept
{
    return ::VirtualProtect(a, s, p, oldP) != FALSE;
}
void CspPlusHooks::Begin() noexcept {}
bool CspPlusHooks::Hook(void* target, void* detour, void** outOrig, HookReg) noexcept
{
    if (!target || !detour || !outOrig) return false;
    *outOrig = target;
    TestHarness::gDetours[target] = detour;
    return true;
}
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
bool CspPlusHooks::VerifyGuard(const CspProfileV2::GuardSpec&) noexcept { return true; }
bool CspPlusHooks::VerifyGuards(const CspProfileV2::GuardSpec*, size_t) noexcept { return true; }
bool CspPlusHooks::ResolveDataRef(const CspProfileV2::DataRefSpec&, void**) noexcept { return false; }

const CspProfileV2::HostProfileV2* CspPlusAddresses::Profile() noexcept { return nullptr; }
const CspProfileV2::HostProfileV2View* CspPlusAddresses::ProfileView() noexcept { return nullptr; }
bool CspPlusAddresses::HasProfile() noexcept { return true; }
bool CspPlusAddresses::IsStageBValid() noexcept { return true; }
bool CspPlusAddresses::IsPackedHost() noexcept { return false; }
CspProfileV2::HostFamily CspPlusAddresses::Family() noexcept { return static_cast<CspProfileV2::HostFamily>(0); }
std::string_view CspPlusAddresses::ProductVersion() noexcept { return "5.2.1.0"; }
std::string_view CspPlusAddresses::DisplayName() noexcept { return "MockHost"; }
std::string_view CspPlusAddresses::ExeSha256() noexcept { return {}; }
const CspProfileV2::ModuleProfile* CspPlusAddresses::Module(const char*) noexcept { return nullptr; }
bool CspPlusAddresses::HasVerifiedModule(const char* name) noexcept
{
    return name && std::strcmp(name, "channelA.core") == 0 && TestHarness::gCoreVerified;
}
uint32_t CspPlusAddresses::GetModuleRva(const char*, const char*, uint32_t fb) noexcept { return fb; }
void* CspPlusAddresses::GetModuleAddress(const char* mod, const char* key) noexcept
{
    if (!mod || !key || std::strcmp(mod, "channelA.core") != 0) return nullptr;
    const auto it = TestHarness::gModuleAddrs.find(key);
    return it != TestHarness::gModuleAddrs.end() ? it->second : nullptr;
}
int64_t CspPlusAddresses::GetModuleIntConst(const char*, const char*, int64_t fb) noexcept { return fb; }
void* CspPlusAddresses::GetCoreAddress(const char* key) noexcept
{
    if (!key) return nullptr;
    const auto it = TestHarness::gCoreAddrs.find(key);
    return it != TestHarness::gCoreAddrs.end() ? it->second : nullptr;
}
uint32_t CspPlusAddresses::GetCoreRva(const char*, uint32_t fb) noexcept { return fb; }
uint64_t CspPlusAddresses::GetResourceId(const char*, uint64_t fb) noexcept { return fb; }
uint32_t CspPlusAddresses::GetVtableRva(const char*, uint32_t fb) noexcept { return fb; }
uint32_t CspPlusAddresses::GetOffset(const char*, uint32_t fb) noexcept { return fb; }
void* CspPlusAddresses::ResolveDataRef(const char*) noexcept { return nullptr; }
bool CspPlusAddresses::IsStageBlocked(const char* stage, uint32_t) noexcept
{
    return stage && TestHarness::gBlockedStages.count(stage) != 0;
}
void CspPlusAddresses::EnterStage(const char*) noexcept {}
void CspPlusAddresses::SetModuleStatus(const char*, uint8_t) noexcept {}
uint8_t CspPlusAddresses::GetModuleStatus(const char*) noexcept { return 0; }

HWND CspPlusHost::GetNativeWindowHandle() noexcept { return nullptr; }
bool CspPlusHost::EnsureMainWindowSubclass() noexcept { return false; }
bool CspPlusHost::GetCurrentProjCanvasSize(uint32_t*, uint32_t*) noexcept { return false; }
LANGID CspPlusHost::GetHostLanguage() noexcept { return 0x0409u; }
bool CspPlusHost::IsDarkTheme() noexcept { return true; }
NativeThemeColors CspPlusHost::GetNativeThemeColors() noexcept { return {}; }
bool CspPlusHost::GetConfigIniPath(wchar_t*, size_t) noexcept { return false; }
std::wstring CspPlusHost::GetConfigIniPathString() { return {}; }
bool CspPlusHost::GetHostInstallDir(wchar_t*, size_t) noexcept { return false; }
std::wstring CspPlusHost::GetHostInstallDirString() { return {}; }
void CspPlusHost::Log(const char*, const char*) noexcept {}
void CspPlusHost::Logf(const char*, const char*, ...) noexcept {}
int CspPlusHost::ShowNativeMessage(HWND, const wchar_t*, const wchar_t*, UINT) noexcept { return IDOK; }

const wchar_t* CspPlusStrings::Get(const wchar_t*, const wchar_t* fb) noexcept { return fb; }
const wchar_t* CspPlusStrings::GetForLang(const wchar_t*, LANGID, const wchar_t* fb) noexcept { return fb; }
std::wstring CspPlusStrings::GetString(const wchar_t*, const wchar_t* fb) { return fb ? fb : L""; }
void CspPlusStrings::Register(const wchar_t*, LANGID, const wchar_t*) {}
void CspPlusStrings::RegisterBatch(const LocalizedStringEntry*, size_t) {}

bool CspPlusModules::RegisterModule(const ModuleDescriptor& d) noexcept
{
    TestHarness::gRegisteredModules.push_back(d);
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
void CspPlusModules::RegisterCustomAdjustmentProvider(const CustomAdjustmentProvider&) noexcept {}
bool CspPlusModules::HasCustomAdjustmentLayers() noexcept { return false; }
bool CspPlusModules::TryDispatchCustomAdjustmentCommand(uint32_t) noexcept { return false; }
bool CspPlusModules::CanCreateCustomAdjustment(uint32_t) noexcept { return false; }
bool CspPlusModules::CreateCustomAdjustment(uint32_t) noexcept { return false; }
bool CspPlusModules::TrackCustomAdjustmentCanvasMouse(const MSG&) noexcept { return false; }
void CspPlusModules::RegisterBrushBridgeProvider(const BrushBridgeProvider&) noexcept {}
bool CspPlusModules::QueryBrushBridgeV1(CspModBrushBridgeV1*) noexcept { return false; }
void CspPlusModules::RegisterAboutDialogProvider(const AboutDialogProvider&) noexcept {}
bool CspPlusModules::ShowAboutDialog() noexcept { return false; }
void CspPlusModules::NotifySmoothFilterLoaded(const char*) noexcept {}
uint64_t CspPlusModules::GetLoadedSmoothFiltersMask() noexcept { return 0; }
} // namespace CspPlus

namespace
{
int gFailures = 0;

void Check(bool cond, const char* expr, int line)
{
    if (!cond)
    {
        std::printf("[FAIL] line %d: %s\n", line, expr);
        ++gFailures;
    }
}

#define EXPECT(cond) Check((cond), #cond, __LINE__)

// Synthetic mock callbacks for ColorBalance & ToneCurve hook tests
using Dialog6Fn     = int64_t(*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);
using EventWorkFn   = int64_t(*)(void*, void*);
using ParamChangeFn = int64_t(*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t);

int gCbBeforeDrawCalls = 0;
int gCbTimerEventCalls = 0;
uint32_t gExpectedTimerEv = 0x55AA1234u;

int64_t MockCbBeforeDraw(void*, void* ev)
{
    ++gCbBeforeDrawCalls;
    uint32_t evType = 0;
    if (ev) std::memcpy(&evType, static_cast<const uint8_t*>(ev) + 8, sizeof(evType));
    if (evType == gExpectedTimerEv)
    {
        ++gCbTimerEventCalls;
        return 1;
    }
    return 0;
}

int64_t MockCbOnParamChange(uintptr_t, uintptr_t, uintptr_t, uintptr_t)
{
    return 1;
}

void WaitForTickElapsed(ULONGLONG minDeltaMs)
{
    const ULONGLONG t0 = ::GetTickCount64();
    while ((::GetTickCount64() - t0) < minDeltaMs)
        ::Sleep(1);
}

int64_t MockCbDialog(uintptr_t workPtr, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t)
{
    auto beforeDraw = reinterpret_cast<EventWorkFn>(
        CspPlus::TestHarness::gDetours[reinterpret_cast<void*>(MockCbBeforeDraw)]);
    auto paramChange = reinterpret_cast<ParamChangeFn>(
        CspPlus::TestHarness::gDetours[reinterpret_cast<void*>(MockCbOnParamChange)]);

    TonalHooks::SyntheticTimerEvent timerEv{0, gExpectedTimerEv};
    void* work = reinterpret_cast<void*>(workPtr);
    // 1. Real timer tick teaches timer event type & binds work
    beforeDraw(work, &timerEv);
    WaitForTickElapsed(20ULL);
    // 2. Slider param change triggers immediate live preview when enabled
    paramChange(0, 0, 0, 0);
    return 42;
}

// ToneCurve mock work & callbacks
struct MockTcDirectWork
{
    int32_t previewOn = 1;       // +0x00
    uint8_t pad1[0x1C]{};
    int64_t lastTick = 999999;   // +0x20
    uint8_t pad2[0x08]{};
    void*   handler = nullptr;   // +0x30
    uint8_t pad3[0xAB8]{};
    int32_t dirty = 1;           // +0xAF0
};
static_assert(offsetof(MockTcDirectWork, lastTick) == 0x20);
static_assert(offsetof(MockTcDirectWork, handler) == 0x30);
static_assert(offsetof(MockTcDirectWork, dirty) == 0xAF0);

int gTcBeforeDrawTimerHits = 0;
int gTcUpdatTimerHits = 0;

int64_t MockTcBeforeDraw(void* w, void* ev)
{
    uint32_t evType = 0;
    if (ev) std::memcpy(&evType, static_cast<const uint8_t*>(ev) + 8, sizeof(evType));
    if (evType == gExpectedTimerEv && w)
    {
        auto* work = static_cast<MockTcDirectWork*>(w);
        if (work->dirty != 0)
        {
            work->dirty = 0;
            ++gTcBeforeDrawTimerHits;
        }
        return 1;
    }
    return 0;
}

int64_t MockTcUpdat(void*, void* ev)
{
    uint32_t evType = 0;
    if (ev) std::memcpy(&evType, static_cast<const uint8_t*>(ev) + 8, sizeof(evType));
    if (evType == gExpectedTimerEv)
    {
        ++gTcUpdatTimerHits;
        return 1;
    }
    return 0;
}

int64_t MockTcOnParamChange(uintptr_t, uintptr_t, uintptr_t, uintptr_t) { return 1; }

int64_t MockTcDialog(uintptr_t workPtr, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t)
{
    auto beforeDraw = reinterpret_cast<EventWorkFn>(
        CspPlus::TestHarness::gDetours[reinterpret_cast<void*>(MockTcBeforeDraw)]);
    auto paramChange = reinterpret_cast<ParamChangeFn>(
        CspPlus::TestHarness::gDetours[reinterpret_cast<void*>(MockTcOnParamChange)]);
    auto* work = reinterpret_cast<MockTcDirectWork*>(workPtr);
    TonalHooks::SyntheticTimerEvent timerEv{0, gExpectedTimerEv};
    beforeDraw(work, &timerEv); // learns timerEv & clears initial dirty
    work->dirty = 1;
    work->lastTick = 987654;
    WaitForTickElapsed(20ULL);
    paramChange(0, 0, 0, 0);
    return 77;
}

int64_t MockTcLayerDialog(uintptr_t workPtr, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t)
{
    auto updat = reinterpret_cast<EventWorkFn>(
        CspPlus::TestHarness::gDetours[reinterpret_cast<void*>(MockTcUpdat)]);
    auto paramChange = reinterpret_cast<ParamChangeFn>(
        CspPlus::TestHarness::gDetours[reinterpret_cast<void*>(MockTcOnParamChange)]);
    void* work = reinterpret_cast<void*>(workPtr);
    TonalHooks::SyntheticTimerEvent timerEv{0, gExpectedTimerEv};
    updat(work, &timerEv);
    WaitForTickElapsed(20ULL);
    paramChange(0, 0, 0, 0);
    return 88;
}

void WriteRel32At(uint8_t* insn, size_t dispOff, size_t insnLen, const void* target)
{
    const int64_t diff = reinterpret_cast<intptr_t>(target) - reinterpret_cast<intptr_t>(insn + insnLen);
    const int32_t disp = static_cast<int32_t>(diff);
    std::memcpy(insn + dispOff, &disp, sizeof(disp));
}

void TestRegistration()
{
    EXPECT(TonalHooks::RegisterAll());
    EXPECT(CspPlus::TestHarness::gRegisteredModules.size() == 3u);
    uint32_t mask = 0;
    for (const auto& m : CspPlus::TestHarness::gRegisteredModules)
    {
        EXPECT(m.name != nullptr);
        EXPECT(m.tier == 2u);
        EXPECT(m.initFn != nullptr);
        EXPECT(m.shutdownFn != nullptr);
        EXPECT(m.isAvailableFn != nullptr);
        EXPECT(m.isActiveFn != nullptr);
        EXPECT(m.setEnabledFn != nullptr);
        mask |= m.featureBit;
    }
    EXPECT(mask == (CspPlus::FeatureBits::HSV | CspPlus::FeatureBits::ColorBalance | CspPlus::FeatureBits::ToneCurve));
}

void TestHsvLifecycleAndRollback()
{
    CspPlus::TestHarness::Reset();

    // Allocate RWX mock buffer for code + adjacent .data (RIP-relative within +-2GB)
    auto* region = static_cast<uint8_t*>(::VirtualAlloc(nullptr, 0x4000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    EXPECT(region != nullptr);
    std::memset(region, 0x90, 0x4000);

    uint32_t* data50 = reinterpret_cast<uint32_t*>(region + 0x2000);
    *data50 = 50u;

    uint8_t* timerInsn = region + 0x0400;
    const uint8_t timerTemplate[12] = {0x8B, 0x15, 0, 0, 0, 0, 0x48, 0x8D, 0x4C, 0x24, 0x20, 0xE8};
    std::memcpy(timerInsn, timerTemplate, sizeof(timerTemplate));
    WriteRel32At(timerInsn, 2, 6, data50);
    uint8_t origTimer[6]{};
    std::memcpy(origTimer, timerInsn, 6);

    uint8_t* skipInsn = region + 0x0A00; // within +0x900 of timerInsn
    const uint8_t origSkip[6] = {0x0F, 0x8D, 0x19, 0x01, 0x00, 0x00};
    std::memcpy(skipInsn, origSkip, 6);

    CspPlus::TestHarness::gModuleAddrs["HSV_SkipTimer"] = skipInsn;

    // 1. SafeMode blocked -> fail closed, bytes untouched
    CspPlus::TestHarness::gBlockedStages.insert("channelC.tonalHsv");
    EXPECT(!TonalHooks::Hsv::Initialize());
    EXPECT(!TonalHooks::Hsv::Available());
    EXPECT(std::memcmp(skipInsn, origSkip, 6) == 0);
    CspPlus::TestHarness::gBlockedStages.clear();

    // 2. Unverified module -> fail closed
    CspPlus::TestHarness::gCoreVerified = false;
    EXPECT(!TonalHooks::Hsv::Initialize());
    EXPECT(std::memcmp(skipInsn, origSkip, 6) == 0);
    CspPlus::TestHarness::gCoreVerified = true;

    // 3. Guard mismatch -> fail closed
    skipInsn[0] = 0x75; // wrong opcode
    EXPECT(!TonalHooks::Hsv::Initialize());
    std::memcpy(skipInsn, origSkip, 6);

    // 4. Verified init -> patches both HSV_SkipTimer (6x NOP) & nearby 50ms timer (mov edx, 1; nop)
    EXPECT(TonalHooks::Hsv::Initialize());
    EXPECT(TonalHooks::Hsv::Available());
    EXPECT(TonalHooks::Hsv::Active());
    EXPECT(std::memcmp(skipInsn, TonalHooks::kNop6, 6) == 0);
    EXPECT(std::memcmp(timerInsn, TonalHooks::kMovEdx1Nop6, 6) == 0);

    // 5. Hot-toggle OFF -> exact byte rollback
    EXPECT(TonalHooks::Hsv::SetEnabled(false));
    EXPECT(TonalHooks::Hsv::Available());
    EXPECT(!TonalHooks::Hsv::Active());
    EXPECT(std::memcmp(skipInsn, origSkip, 6) == 0);
    EXPECT(std::memcmp(timerInsn, origTimer, 6) == 0);

    // 6. Hot-toggle ON -> re-applies cleanly
    EXPECT(TonalHooks::Hsv::SetEnabled(true));
    EXPECT(TonalHooks::Hsv::Active());
    EXPECT(std::memcmp(skipInsn, TonalHooks::kNop6, 6) == 0);
    EXPECT(std::memcmp(timerInsn, TonalHooks::kMovEdx1Nop6, 6) == 0);

    // 7. Shutdown -> exact rollback & unavailable
    TonalHooks::Hsv::Shutdown();
    EXPECT(!TonalHooks::Hsv::Available());
    EXPECT(!TonalHooks::Hsv::Active());
    EXPECT(std::memcmp(skipInsn, origSkip, 6) == 0);
    EXPECT(std::memcmp(timerInsn, origTimer, 6) == 0);

    ::VirtualFree(region, 0, MEM_RELEASE);
}

void TestColorBalanceLifecycleAndLiveDispatch()
{
    CspPlus::TestHarness::Reset();
    gCbBeforeDrawCalls = 0;
    gCbTimerEventCalls = 0;

    auto* region = static_cast<uint8_t*>(::VirtualAlloc(nullptr, 0x4000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    EXPECT(region != nullptr);
    std::memset(region, 0x90, 0x4000);

    uint8_t* delayInsn = region + 0x0200;
    const uint8_t origDelay[6] = {0x8B, 0x15, 0x11, 0x22, 0x33, 0x00};
    std::memcpy(delayInsn, origDelay, 6);

    uint8_t* skipTimer2 = region + 0x0300;
    skipTimer2[0] = 0x74;
    skipTimer2[1] = 0x34;

    CspPlus::TestHarness::gCoreAddrs["0x72df4e"] = delayInsn;
    CspPlus::TestHarness::gModuleAddrs["ColorBalance_SkipTimer2"] = skipTimer2;
    CspPlus::TestHarness::gModuleAddrs["ColorBalance_Dialog_Func"] = reinterpret_cast<void*>(MockCbDialog);
    CspPlus::TestHarness::gModuleAddrs["ColorBalance_BeforeDraw_Func"] = reinterpret_cast<void*>(MockCbBeforeDraw);
    CspPlus::TestHarness::gModuleAddrs["ColorBalance_OnParamChange_Func"] = reinterpret_cast<void*>(MockCbOnParamChange);

    EXPECT(TonalHooks::ColorBalance::Initialize());
    EXPECT(TonalHooks::ColorBalance::Available());
    EXPECT(TonalHooks::ColorBalance::Active());
    EXPECT(std::memcmp(delayInsn, TonalHooks::kMovEdx1Nop6, 6) == 0);

    // Run hooked dialog -> 1 real timer tick + 1 synthetic param-change preview tick = 2 timer hits!
    auto hookedDialog = reinterpret_cast<Dialog6Fn>(
        CspPlus::TestHarness::gDetours[reinterpret_cast<void*>(MockCbDialog)]);
    EXPECT(hookedDialog != nullptr);
    int dummyWork = 123;
    EXPECT(hookedDialog(reinterpret_cast<uintptr_t>(&dummyWork), 0, 0, 0, 0, 0) == 42);
    EXPECT(gCbTimerEventCalls == 2);

    // Hot-toggle OFF -> byte rollback AND synthetic preview suppressed (only 1 real timer hit)
    EXPECT(TonalHooks::ColorBalance::SetEnabled(false));
    EXPECT(!TonalHooks::ColorBalance::Active());
    EXPECT(std::memcmp(delayInsn, origDelay, 6) == 0);
    gCbTimerEventCalls = 0;
    EXPECT(hookedDialog(reinterpret_cast<uintptr_t>(&dummyWork), 0, 0, 0, 0, 0) == 42);
    EXPECT(gCbTimerEventCalls == 1);

    // Re-enable -> patches restored & live preview resumes
    EXPECT(TonalHooks::ColorBalance::SetEnabled(true));
    EXPECT(std::memcmp(delayInsn, TonalHooks::kMovEdx1Nop6, 6) == 0);
    gCbTimerEventCalls = 0;
    EXPECT(hookedDialog(reinterpret_cast<uintptr_t>(&dummyWork), 0, 0, 0, 0, 0) == 42);
    EXPECT(gCbTimerEventCalls == 2);

    TonalHooks::ColorBalance::Shutdown();
    EXPECT(!TonalHooks::ColorBalance::Available());
    EXPECT(std::memcmp(delayInsn, origDelay, 6) == 0);

    ::VirtualFree(region, 0, MEM_RELEASE);
}

void TestToneCurveLifecycleAndLiveDispatch()
{
    CspPlus::TestHarness::Reset();
    gTcBeforeDrawTimerHits = 0;
    gTcUpdatTimerHits = 0;

    auto* region = static_cast<uint8_t*>(::VirtualAlloc(nullptr, 0x4000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    EXPECT(region != nullptr);
    std::memset(region, 0x90, 0x4000);

    uint32_t* directDelayGlobal = reinterpret_cast<uint32_t*>(region + 0x2100);
    *directDelayGlobal = 200u;

    uint8_t* layerDelayInsn = region + 0x0200;
    const uint8_t origLayerDelay[6] = {0x8B, 0x15, 0x5E, 0xC5, 0xA6, 0x04};
    std::memcpy(layerDelayInsn, origLayerDelay, 6);

    uint8_t* p1 = region + 0x0400; p1[0] = 0xBF; p1[1] = 0x01;
    uint8_t* p2 = region + 0x0440; p2[0] = 0x74; p2[1] = 0x1B;
    uint8_t* p3 = region + 0x040E; p3[0] = 0x0F; p3[1] = 0x84;
    // Place `8b 0d <rel32 to directDelayGlobal>` at p3 + 14 (matching real host layout!)
    uint8_t* movEcxInsn = p3 + 14;
    movEcxInsn[0] = 0x8B;
    movEcxInsn[1] = 0x0D;
    WriteRel32At(movEcxInsn, 2, 6, directDelayGlobal);
    uint8_t* p4 = region + 0x0500; p4[0] = 0x0F; p4[1] = 0x84;

    CspPlus::TestHarness::gCoreAddrs["0x10e0997"] = layerDelayInsn;
    CspPlus::TestHarness::gModuleAddrs["ToneCurve_PatchAddr1"] = p1;
    CspPlus::TestHarness::gModuleAddrs["ToneCurve_PatchAddr2"] = p2;
    CspPlus::TestHarness::gModuleAddrs["ToneCurve_PatchAddr3"] = p3;
    CspPlus::TestHarness::gModuleAddrs["ToneCurve_PatchAddr4"] = p4;
    CspPlus::TestHarness::gModuleAddrs["ToneCurve_Dialog_Func"] = reinterpret_cast<void*>(MockTcDialog);
    CspPlus::TestHarness::gModuleAddrs["ToneCurveLayer_Dialog_Func"] = reinterpret_cast<void*>(MockTcLayerDialog);
    CspPlus::TestHarness::gModuleAddrs["ToneCurve_BeforeDraw_Func"] = reinterpret_cast<void*>(MockTcBeforeDraw);
    CspPlus::TestHarness::gModuleAddrs["ToneCurve_UpdatFunc"] = reinterpret_cast<void*>(MockTcUpdat);
    CspPlus::TestHarness::gModuleAddrs["ToneCurve_OnParamChange_Func"] = reinterpret_cast<void*>(MockTcOnParamChange);

    // 1. Guard mismatch on PatchAddr1 -> fail closed
    p1[0] = 0xCC;
    EXPECT(!TonalHooks::ToneCurve::Initialize());
    EXPECT(*directDelayGlobal == 200u);
    EXPECT(std::memcmp(layerDelayInsn, origLayerDelay, 6) == 0);
    p1[0] = 0xBF;

    // 2. Valid init -> patches layer delay (.text) + direct delay (.data 200->0) + hooks
    EXPECT(TonalHooks::ToneCurve::Initialize());
    EXPECT(TonalHooks::ToneCurve::Available());
    EXPECT(TonalHooks::ToneCurve::Active());
    EXPECT(std::memcmp(layerDelayInsn, TonalHooks::kMovEdx1Nop6, 6) == 0);
    EXPECT(*directDelayGlobal == 0u);

    // 3. Direct ToneCurve dialog live preview
    auto hookedDirect = reinterpret_cast<Dialog6Fn>(
        CspPlus::TestHarness::gDetours[reinterpret_cast<void*>(MockTcDialog)]);
    auto hookedLayer = reinterpret_cast<Dialog6Fn>(
        CspPlus::TestHarness::gDetours[reinterpret_cast<void*>(MockTcLayerDialog)]);
    EXPECT(hookedDirect != nullptr && hookedLayer != nullptr);

    MockTcDirectWork directWork{};
    int dummyHandler = 1;
    directWork.handler = &dummyHandler;
    EXPECT(hookedDirect(reinterpret_cast<uintptr_t>(&directWork), 0, 0, 0, 0, 0) == 77);
    EXPECT(gTcBeforeDrawTimerHits == 2);
    EXPECT(directWork.lastTick == 0); // zeroed on immediate synthetic flush
    EXPECT(directWork.dirty == 0);

    // 4. Adjustment-layer ToneCurve dialog live preview
    int dummyLayerWork = 2;
    EXPECT(hookedLayer(reinterpret_cast<uintptr_t>(&dummyLayerWork), 0, 0, 0, 0, 0) == 88);
    EXPECT(gTcUpdatTimerHits == 2);

    // 5. Hot-toggle OFF -> both .text and .data delay rollback + synthetic preview suppressed
    EXPECT(TonalHooks::ToneCurve::SetEnabled(false));
    EXPECT(!TonalHooks::ToneCurve::Active());
    EXPECT(std::memcmp(layerDelayInsn, origLayerDelay, 6) == 0);
    EXPECT(*directDelayGlobal == 200u);

    gTcBeforeDrawTimerHits = 0;
    directWork.dirty = 1;
    directWork.lastTick = 55555;
    EXPECT(hookedDirect(reinterpret_cast<uintptr_t>(&directWork), 0, 0, 0, 0, 0) == 77);
    EXPECT(gTcBeforeDrawTimerHits == 1);
    EXPECT(directWork.dirty == 1); // synthetic param flush did not run while disabled

    // 6. Re-enable & Shutdown rollback
    EXPECT(TonalHooks::ToneCurve::SetEnabled(true));
    EXPECT(*directDelayGlobal == 0u);
    EXPECT(std::memcmp(layerDelayInsn, TonalHooks::kMovEdx1Nop6, 6) == 0);

    TonalHooks::ToneCurve::Shutdown();
    EXPECT(!TonalHooks::ToneCurve::Available());
    EXPECT(*directDelayGlobal == 200u);
    EXPECT(std::memcmp(layerDelayInsn, origLayerDelay, 6) == 0);

    ::VirtualFree(region, 0, MEM_RELEASE);
}

void TestUnique200msFallbackScanner()
{
    CspPlus::TestHarness::Reset();
    auto* region = static_cast<uint8_t*>(::VirtualAlloc(nullptr, 0x4000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    EXPECT(region != nullptr);
    std::memset(region, 0x90, 0x4000);

    uint32_t* val200 = reinterpret_cast<uint32_t*>(region + 0x2000);
    *val200 = 200u;

    // Single unique `8b 15 <disp32>` pointing to 200u -> exact match
    uint8_t* site1 = region + 0x0120;
    site1[0] = 0x8B;
    site1[1] = 0x15;
    WriteRel32At(site1, 2, 6, val200);
    EXPECT(TonalHooks::FindUnique200msDelayInWindow(region + 0x0100, 0x200u) == site1);

    // Second matching instruction in same window -> ambiguous -> fail closed (nullptr)
    uint8_t* site2 = region + 0x0180;
    site2[0] = 0x8B;
    site2[1] = 0x15;
    WriteRel32At(site2, 2, 6, val200);
    EXPECT(TonalHooks::FindUnique200msDelayInWindow(region + 0x0100, 0x200u) == nullptr);

    ::VirtualFree(region, 0, MEM_RELEASE);
}
} // namespace

int main()
{
    TestRegistration();
    TestHsvLifecycleAndRollback();
    TestColorBalanceLifecycleAndLiveDispatch();
    TestToneCurveLifecycleAndLiveDispatch();
    TestUnique200msFallbackScanner();

    if (gFailures == 0)
    {
        std::printf("[PASS] tonal_hooks_tests: all HSV / ColorBalance / ToneCurve lifecycle & rollback checks passed.\n");
        return 0;
    }
    std::printf("[FAIL] tonal_hooks_tests: %d failure(s).\n", gFailures);
    return 1;
}
