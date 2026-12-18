#include "TonalHooks.h"

#include "CspPlusCoreApi.h"
#include "TonalPatchSlot.h"

#include <atomic>
#include <cstdint>
#include <cstring>

namespace TonalHooks::ToneCurve
{
namespace
{
using CspPlus::CspPlusAddresses;
using CspPlus::CspPlusHooks;
using CspPlus::CspPlusHost;
using CspPlus::CspPlusModules;

constexpr char kProfileMod[] = "channelA.core";
constexpr char kStageName[]  = "channelC.tonalToneCurve";
constexpr ULONGLONG kFramePaceMs = 16ULL;

using Dialog6Fn     = int64_t(*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);
using EventWorkFn   = int64_t(*)(void* work, void* event);
using ParamChangeFn = int64_t(*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t);

std::atomic<bool> gAvailable{false};
std::atomic<bool> gEnabled{true};
std::atomic<bool> gShuttingDown{false};
std::atomic<bool> gHooksInstalled{false};
std::atomic<uint32_t> gObservedTimerEventType{0};

Dialog6Fn     gOrigDialog = nullptr;
Dialog6Fn     gOrigLayerDialog = nullptr;
EventWorkFn   gOrigBeforeDraw = nullptr;
EventWorkFn   gOrigUpdatFunc = nullptr;
ParamChangeFn gOrigOnParamChange = nullptr;

ReversibleBytePatch    gLayerDelayPatch{};
ReversibleBytePatch    gDialogTimerPatch{};
ReversibleDataU32Patch gDirectDelayDataPatch{};

struct ThreadSessionState
{
    int       directDepth = 0;
    int       layerDepth = 0;
    void*     directWork = nullptr;
    void*     layerWork = nullptr;
    bool      rendering = false;
    bool      hasFrame = false;
    ULONGLONG lastFrameMs = 0;
};

thread_local ThreadSessionState tlSession{};

struct DirectScopeGuard
{
    DirectScopeGuard() noexcept { ++tlSession.directDepth; }
    ~DirectScopeGuard() noexcept
    {
        if (--tlSession.directDepth <= 0)
        {
            tlSession.directDepth = 0;
            tlSession.directWork = nullptr;
            if (tlSession.layerDepth == 0)
                tlSession.hasFrame = false;
        }
    }
};

struct LayerScopeGuard
{
    LayerScopeGuard() noexcept { ++tlSession.layerDepth; }
    ~LayerScopeGuard() noexcept
    {
        if (--tlSession.layerDepth <= 0)
        {
            tlSession.layerDepth = 0;
            tlSession.layerWork = nullptr;
            if (tlSession.directDepth == 0)
                tlSession.hasFrame = false;
        }
    }
};

void* ResolveAddr(const char* key) noexcept
{
    if (void* p = CspPlusAddresses::GetModuleAddress(kProfileMod, key))
        return p;
    return CspPlusAddresses::GetCoreAddress(key);
}

int64_t HookDialog(uintptr_t a1, uintptr_t a2, uintptr_t a3, uintptr_t a4, uintptr_t a5, uintptr_t a6)
{
    if (!gOrigDialog) return 0;
    const DirectScopeGuard guard;
    return gOrigDialog(a1, a2, a3, a4, a5, a6);
}

int64_t HookLayerDialog(uintptr_t a1, uintptr_t a2, uintptr_t a3, uintptr_t a4, uintptr_t a5, uintptr_t a6)
{
    if (!gOrigLayerDialog) return 0;
    const LayerScopeGuard guard;
    return gOrigLayerDialog(a1, a2, a3, a4, a5, a6);
}

void TryLearnTimerEvent(void* event) noexcept
{
    if (!event || gObservedTimerEventType.load(std::memory_order_relaxed) != 0u)
        return;
    uint32_t evType = 0;
    if (CspPlusHooks::SafeRead(reinterpret_cast<uintptr_t>(event) + 8u, &evType, sizeof(evType)) && evType != 0u)
        gObservedTimerEventType.store(evType, std::memory_order_release);
}

int64_t HookBeforeDraw(void* work, void* event)
{
    if (!gOrigBeforeDraw) return 0;
    if (tlSession.directDepth > 0 && work)
        tlSession.directWork = work;

    const bool active = gEnabled.load(std::memory_order_acquire) && !gShuttingDown.load(std::memory_order_acquire);
    if (!active || tlSession.rendering)
        return gOrigBeforeDraw(work, event);

    int32_t dirtyBefore = 0;
    if (work)
        CspPlusHooks::SafeRead(reinterpret_cast<uintptr_t>(work) + 0xAF0u, &dirtyBefore, sizeof(dirtyBefore));

    tlSession.rendering = true;
    const int64_t res = gOrigBeforeDraw(work, event);
    tlSession.rendering = false;

    int32_t dirtyAfter = 0;
    if (work)
        CspPlusHooks::SafeRead(reinterpret_cast<uintptr_t>(work) + 0xAF0u, &dirtyAfter, sizeof(dirtyAfter));

    // When ToneCurve_BeforeDraw consumes a timer tick on dirty work, dirty transitions 1 -> 0.
    if (dirtyBefore != 0 && dirtyAfter == 0)
    {
        tlSession.hasFrame = true;
        tlSession.lastFrameMs = ::GetTickCount64();
        TryLearnTimerEvent(event);
    }
    return res;
}

int64_t HookUpdatFunc(void* work, void* event)
{
    if (!gOrigUpdatFunc) return 0;
    if (tlSession.layerDepth > 0 && work)
        tlSession.layerWork = work;

    const bool active = gEnabled.load(std::memory_order_acquire) && !gShuttingDown.load(std::memory_order_acquire);
    if (!active || tlSession.rendering)
        return gOrigUpdatFunc(work, event);

    tlSession.rendering = true;
    const int64_t res = gOrigUpdatFunc(work, event);
    tlSession.rendering = false;

    if (res != 0)
    {
        tlSession.hasFrame = true;
        tlSession.lastFrameMs = ::GetTickCount64();
        TryLearnTimerEvent(event);
    }
    return res;
}

int64_t HookOnParamChange(uintptr_t a1, uintptr_t a2, uintptr_t a3, uintptr_t a4)
{
    if (!gOrigOnParamChange) return 0;
    const int64_t res = gOrigOnParamChange(a1, a2, a3, a4);

    if (!gEnabled.load(std::memory_order_acquire) || gShuttingDown.load(std::memory_order_acquire) || tlSession.rendering)
        return res;

    const uint32_t timerEv = gObservedTimerEventType.load(std::memory_order_acquire);
    if (timerEv == 0u)
        return res;

    const ULONGLONG now = ::GetTickCount64();
    if (tlSession.hasFrame && (now - tlSession.lastFrameMs) < kFramePaceMs)
        return res;

    if (tlSession.directDepth > 0 && tlSession.directWork && gOrigBeforeDraw)
    {
        const uintptr_t wb = reinterpret_cast<uintptr_t>(tlSession.directWork);
        int32_t previewOn = 0;
        void* handler = nullptr;
        int32_t dirty = 0;
        if (CspPlusHooks::SafeRead(wb + 0x00u, &previewOn, sizeof(previewOn)) &&
            CspPlusHooks::SafeRead(wb + 0x30u, &handler, sizeof(handler)) &&
            CspPlusHooks::SafeRead(wb + 0xAF0u, &dirty, sizeof(dirty)) &&
            previewOn != 0 && handler != nullptr && dirty != 0)
        {
            // Zero last-input tick at +0x20 so elapsed check always passes immediately.
            const int64_t zeroTick = 0;
            std::memcpy(static_cast<uint8_t*>(tlSession.directWork) + 0x20u, &zeroTick, sizeof(zeroTick));
            SyntheticTimerEvent tick{0, timerEv};
            tlSession.rendering = true;
            tlSession.hasFrame = true;
            tlSession.lastFrameMs = now;
            gOrigBeforeDraw(tlSession.directWork, &tick);
            tlSession.rendering = false;
        }
    }
    else if (tlSession.layerDepth > 0 && tlSession.layerWork && gOrigUpdatFunc)
    {
        SyntheticTimerEvent tick{0, timerEv};
        tlSession.rendering = true;
        tlSession.hasFrame = true;
        tlSession.lastFrameMs = now;
        gOrigUpdatFunc(tlSession.layerWork, &tick);
        tlSession.rendering = false;
    }
    return res;
}

bool VerifyToneCurveGuards() noexcept
{
    auto checkPrefix = [](const char* key, uint8_t b0, uint8_t b1, bool checkB1) -> bool {
        void* p = ResolveAddr(key);
        if (!p) return true; // Optional on minimal/mock profiles
        uint8_t raw[2]{};
        if (!CspPlusHooks::SafeRead(reinterpret_cast<uintptr_t>(p), raw, sizeof(raw)))
            return false;
        return raw[0] == b0 && (!checkB1 || raw[1] == b1);
    };
    return checkPrefix("ToneCurve_PatchAddr1", 0xBFu, 0x01u, true) &&
        checkPrefix("ToneCurve_PatchAddr2", 0x74u, 0x00u, false) &&
        checkPrefix("ToneCurve_PatchAddr3", 0x0Fu, 0x84u, true) &&
        checkPrefix("ToneCurve_PatchAddr4", 0x0Fu, 0x84u, true);
}

bool ApplyPatches(bool enable) noexcept
{
    bool ok = true;
    if (gLayerDelayPatch.prepared)
        ok = gLayerDelayPatch.Apply(enable) && ok;
    if (gDialogTimerPatch.prepared)
        ok = gDialogTimerPatch.Apply(enable) && ok;
    if (gDirectDelayDataPatch.prepared)
        ok = gDirectDelayDataPatch.Apply(enable) && ok;
    return ok;
}
} // namespace

bool Initialize() noexcept
{
    gShuttingDown.store(false, std::memory_order_release);
    gAvailable.store(false, std::memory_order_release);
    gLayerDelayPatch.Reset();
    gDialogTimerPatch.Reset();
    gDirectDelayDataPatch.Reset();

    if (CspPlusAddresses::IsStageBlocked(kStageName, 2u))
    {
        CspPlusHost::Log("tonal_hooks", "ToneCurve skipped: blocked by SafeMode.");
        return false;
    }
    if (!CspPlusAddresses::HasVerifiedModule(kProfileMod))
    {
        CspPlusHost::Log("tonal_hooks", "ToneCurve skipped: channelA.core not verified.");
        return false;
    }
    CspPlusAddresses::EnterStage(kStageName);

    if (!VerifyToneCurveGuards())
    {
        CspPlusHost::Log("tonal_hooks", "ToneCurve skipped: runtime opcode guard mismatch.");
        return false;
    }

    int readyCount = 0;

    void* fnDialog      = ResolveAddr("ToneCurve_Dialog_Func");
    void* fnLayerDialog = ResolveAddr("ToneCurveLayer_Dialog_Func");
    void* fnBeforeDraw  = ResolveAddr("ToneCurve_BeforeDraw_Func");
    void* fnUpdat       = ResolveAddr("ToneCurve_UpdatFunc");
    void* fnParamChange = ResolveAddr("ToneCurve_OnParamChange_Func");

    // 1. Guarded 200ms adjustment-layer delay patch (explicit key, canonical 0x10e0997, or unique scan inside UpdatFunc)
    void* delayAddr = ResolveAddr("ToneCurve_DelayPatch");
    if (!delayAddr)
        delayAddr = CspPlusAddresses::GetCoreAddress("0x10e0997");
    if (!delayAddr && fnUpdat)
        delayAddr = FindUnique200msDelayInWindow(fnUpdat, 0x200u);
    if (delayAddr && PrepareMovEdx1msPatch(gLayerDelayPatch, delayAddr))
        ++readyCount;

    // 2. Guarded 50ms dialog debounce timer patch (explicit key or unique anchor match near LayerDialog)
    void* timerAddr = ResolveAddr("ToneCurve_TimerAddr");
    if (!timerAddr && fnLayerDialog)
        timerAddr = FindUnique50msTimerNearAnchor(fnLayerDialog, 0x300u);
    if (timerAddr && PrepareMovEdx1msPatch(gDialogTimerPatch, timerAddr))
        ++readyCount;

    // 3. Reversible writable .data 200ms direct-filter delay global decoded from PatchAddr3 context
    if (void* patch3 = ResolveAddr("ToneCurve_PatchAddr3"))
    {
        if (uint32_t* delayGlobal = FindRipMovEcxU32Target(static_cast<const uint8_t*>(patch3) + 6, 32))
        {
            if (gDirectDelayDataPatch.Prepare(delayGlobal, 200u, 0u))
                ++readyCount;
        }
    }

    // 4. Guarded live-preview hooks

    if (!gHooksInstalled.load(std::memory_order_acquire) && fnBeforeDraw && fnParamChange)
    {
        bool hooksOk = true;
        if (fnDialog)
            hooksOk = CspPlusHooks::Hook(fnDialog, reinterpret_cast<void*>(HookDialog),
                reinterpret_cast<void**>(&gOrigDialog), CspPlus::HookReg::R11) && hooksOk;
        if (fnLayerDialog)
            hooksOk = CspPlusHooks::Hook(fnLayerDialog, reinterpret_cast<void*>(HookLayerDialog),
                reinterpret_cast<void**>(&gOrigLayerDialog), CspPlus::HookReg::R11) && hooksOk;
        hooksOk = CspPlusHooks::Hook(fnBeforeDraw, reinterpret_cast<void*>(HookBeforeDraw),
            reinterpret_cast<void**>(&gOrigBeforeDraw), CspPlus::HookReg::R11) && hooksOk;
        if (fnUpdat)
            hooksOk = CspPlusHooks::Hook(fnUpdat, reinterpret_cast<void*>(HookUpdatFunc),
                reinterpret_cast<void**>(&gOrigUpdatFunc), CspPlus::HookReg::R11) && hooksOk;
        hooksOk = CspPlusHooks::Hook(fnParamChange, reinterpret_cast<void*>(HookOnParamChange),
            reinterpret_cast<void**>(&gOrigOnParamChange), CspPlus::HookReg::R11) && hooksOk;
        if (hooksOk)
            gHooksInstalled.store(true, std::memory_order_release);
    }
    if (gHooksInstalled.load(std::memory_order_acquire))
        ++readyCount;

    if (readyCount == 0)
    {
        CspPlusHost::Log("tonal_hooks", "ToneCurve unavailable: no verified targets.");
        return false;
    }

    gAvailable.store(true, std::memory_order_release);
    if (gEnabled.load(std::memory_order_acquire))
    {
        if (!ApplyPatches(true))
        {
            ApplyPatches(false);
            gAvailable.store(false, std::memory_order_release);
            return false;
        }
    }

    CspPlusHost::Logf("tonal_hooks",
        "ToneCurve live-preview ready (delay1ms=%d, timer1ms=%d, dataDelay0=%d, hooks=%d, enabled=%d).",
        gLayerDelayPatch.prepared ? 1 : 0,
        gDialogTimerPatch.prepared ? 1 : 0,
        gDirectDelayDataPatch.prepared ? 1 : 0,
        gHooksInstalled.load(std::memory_order_acquire) ? 1 : 0,
        gEnabled.load(std::memory_order_acquire) ? 1 : 0);
    return true;
}

void Shutdown() noexcept
{
    gShuttingDown.store(true, std::memory_order_release);
    ApplyPatches(false);
    gLayerDelayPatch.Reset();
    gDialogTimerPatch.Reset();
    gDirectDelayDataPatch.Reset();
    gObservedTimerEventType.store(0u, std::memory_order_release);
    tlSession = {};
    gAvailable.store(false, std::memory_order_release);
}

bool Available() noexcept
{
    return gAvailable.load(std::memory_order_acquire);
}

bool Active() noexcept
{
    return gAvailable.load(std::memory_order_acquire) && gEnabled.load(std::memory_order_acquire);
}

bool SetEnabled(bool enabled) noexcept
{
    const bool prev = gEnabled.load(std::memory_order_acquire);
    if (!gAvailable.load(std::memory_order_acquire) || gShuttingDown.load(std::memory_order_acquire))
    {
        gEnabled.store(enabled, std::memory_order_release);
        return true;
    }
    if (!ApplyPatches(enabled))
    {
        ApplyPatches(prev);
        return false;
    }
    gEnabled.store(enabled, std::memory_order_release);
    return true;
}

bool RegisterModule() noexcept
{
    CspPlus::ModuleDescriptor desc{};
    desc.name = kStageName;
    desc.tier = 2u;
    desc.featureBit = CspPlus::FeatureBits::ToneCurve;
    desc.initFn = Initialize;
    desc.shutdownFn = Shutdown;
    desc.isAvailableFn = Available;
    desc.isActiveFn = Active;
    desc.setEnabledFn = SetEnabled;
    return CspPlusModules::RegisterModule(desc);
}

} // namespace TonalHooks::ToneCurve
