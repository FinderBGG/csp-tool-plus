#include "TonalHooks.h"

#include "CspPlusCoreApi.h"
#include "TonalPatchSlot.h"

#include <atomic>
#include <cstdint>
#include <cstring>

namespace TonalHooks::ColorBalance
{
namespace
{
using CspPlus::CspPlusAddresses;
using CspPlus::CspPlusHooks;
using CspPlus::CspPlusHost;
using CspPlus::CspPlusModules;

constexpr char kProfileMod[] = "channelA.core";
constexpr char kStageName[]  = "channelC.tonalColorBalance";
constexpr ULONGLONG kFramePaceMs = 16ULL;

using Dialog6Fn     = int64_t(*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);
using BeforeDrawFn  = int64_t(*)(void* work, void* event);
using ParamChangeFn = int64_t(*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t);

std::atomic<bool> gAvailable{false};
std::atomic<bool> gEnabled{true};
std::atomic<bool> gShuttingDown{false};
std::atomic<bool> gHooksInstalled{false};
std::atomic<uint32_t> gObservedTimerEventType{0};

Dialog6Fn     gOrigDialog = nullptr;
Dialog6Fn     gOrigLayerDialog = nullptr;
BeforeDrawFn  gOrigBeforeDraw = nullptr;
ParamChangeFn gOrigOnParamChange = nullptr;

ReversibleBytePatch gLayerDelayPatch{};
ReversibleBytePatch gDialogTimerPatch{};

struct ThreadSessionState
{
    int       dialogDepth = 0;
    void*     activeWork = nullptr;
    bool      rendering = false;
    bool      hasFrame = false;
    ULONGLONG lastFrameMs = 0;
};

thread_local ThreadSessionState tlSession{};

struct DialogScopeGuard
{
    DialogScopeGuard() noexcept
    {
        ++tlSession.dialogDepth;
    }
    ~DialogScopeGuard() noexcept
    {
        if (--tlSession.dialogDepth <= 0)
        {
            tlSession.dialogDepth = 0;
            tlSession.activeWork = nullptr;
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
    const DialogScopeGuard guard;
    return gOrigDialog(a1, a2, a3, a4, a5, a6);
}

int64_t HookLayerDialog(uintptr_t a1, uintptr_t a2, uintptr_t a3, uintptr_t a4, uintptr_t a5, uintptr_t a6)
{
    if (!gOrigLayerDialog) return 0;
    const DialogScopeGuard guard;
    return gOrigLayerDialog(a1, a2, a3, a4, a5, a6);
}

int64_t HookBeforeDraw(void* work, void* event)
{
    if (!gOrigBeforeDraw) return 0;
    if (tlSession.dialogDepth > 0 && work)
        tlSession.activeWork = work;

    const bool active = gEnabled.load(std::memory_order_acquire) && !gShuttingDown.load(std::memory_order_acquire);
    if (!active || tlSession.rendering)
        return gOrigBeforeDraw(work, event);

    tlSession.rendering = true;
    const int64_t result = gOrigBeforeDraw(work, event);
    tlSession.rendering = false;

    // ColorBalance_BeforeDraw returns 1 strictly when IsTimerEvent(event->type) was true.
    if (result != 0)
    {
        tlSession.hasFrame = true;
        tlSession.lastFrameMs = ::GetTickCount64();
        if (event && gObservedTimerEventType.load(std::memory_order_relaxed) == 0u)
        {
            uint32_t evType = 0;
            if (CspPlusHooks::SafeRead(reinterpret_cast<uintptr_t>(event) + 8u, &evType, sizeof(evType)) && evType != 0u)
                gObservedTimerEventType.store(evType, std::memory_order_release);
        }
    }
    return result;
}

int64_t HookOnParamChange(uintptr_t a1, uintptr_t a2, uintptr_t a3, uintptr_t a4)
{
    if (!gOrigOnParamChange) return 0;
    const int64_t result = gOrigOnParamChange(a1, a2, a3, a4);

    if (!gEnabled.load(std::memory_order_acquire) || gShuttingDown.load(std::memory_order_acquire))
        return result;

    if (tlSession.dialogDepth > 0 && tlSession.activeWork && !tlSession.rendering && gOrigBeforeDraw)
    {
        const uint32_t timerEv = gObservedTimerEventType.load(std::memory_order_acquire);
        if (timerEv != 0u)
        {
            const ULONGLONG now = ::GetTickCount64();
            if (!tlSession.hasFrame || (now - tlSession.lastFrameMs) >= kFramePaceMs)
            {
                SyntheticTimerEvent tick{0, timerEv};
                tlSession.rendering = true;
                tlSession.hasFrame = true;
                tlSession.lastFrameMs = now;
                gOrigBeforeDraw(tlSession.activeWork, &tick);
                tlSession.rendering = false;
            }
        }
    }
    return result;
}

bool ApplyPatches(bool enable) noexcept
{
    bool ok = true;
    if (gLayerDelayPatch.prepared)
        ok = gLayerDelayPatch.Apply(enable) && ok;
    if (gDialogTimerPatch.prepared)
        ok = gDialogTimerPatch.Apply(enable) && ok;
    return ok;
}
} // namespace

bool Initialize() noexcept
{
    gShuttingDown.store(false, std::memory_order_release);
    gAvailable.store(false, std::memory_order_release);
    gLayerDelayPatch.Reset();
    gDialogTimerPatch.Reset();

    if (CspPlusAddresses::IsStageBlocked(kStageName, 2u))
    {
        CspPlusHost::Log("tonal_hooks", "ColorBalance skipped: blocked by SafeMode.");
        return false;
    }
    if (!CspPlusAddresses::HasVerifiedModule(kProfileMod))
    {
        CspPlusHost::Log("tonal_hooks", "ColorBalance skipped: channelA.core not verified.");
        return false;
    }
    CspPlusAddresses::EnterStage(kStageName);

    int readyCount = 0;

    void* fnDialog      = ResolveAddr("ColorBalance_Dialog_Func");
    void* fnLayerDialog = ResolveAddr("ColorBalanceLayer_Dialog_Func");
    void* fnBeforeDraw  = ResolveAddr("ColorBalance_BeforeDraw_Func");
    void* fnParamChange = ResolveAddr("ColorBalance_OnParamChange_Func");
    void* skipTimer2    = ResolveAddr("ColorBalance_SkipTimer2");

    // 1. Guarded 200ms adjustment-layer delay patch (explicit key, canonical 0x72df4e, or unique scan before BeforeDraw)
    void* delayAddr = ResolveAddr("ColorBalance_DelayPatch");
    if (!delayAddr)
        delayAddr = CspPlusAddresses::GetCoreAddress("0x72df4e");
    if (!delayAddr && fnBeforeDraw && reinterpret_cast<uintptr_t>(fnBeforeDraw) > 0x200u)
        delayAddr = FindUnique200msDelayInWindow(static_cast<const uint8_t*>(fnBeforeDraw) - 0x200u, 0x200u);
    if (delayAddr && PrepareMovEdx1msPatch(gLayerDelayPatch, delayAddr))
        ++readyCount;

    // 2. Guarded 50ms dialog debounce timer patch (explicit key or unique anchor match near LayerDialog)
    void* timerAddr = ResolveAddr("ColorBalance_TimerAddr");
    if (!timerAddr && fnLayerDialog)
        timerAddr = FindUnique50msTimerNearAnchor(fnLayerDialog, 0x200u);
    if (timerAddr && PrepareMovEdx1msPatch(gDialogTimerPatch, timerAddr))
        ++readyCount;

    // 3. Guarded live-preview hooks (install once per process; hot-toggle gates execution cleanly)

    // Verify ColorBalance_SkipTimer2 opcode (`74 xx` je) as ABI sanity guard before hooking BeforeDraw
    bool skipGuardOk = (skipTimer2 == nullptr);
    if (skipTimer2)
    {
        uint8_t b = 0;
        skipGuardOk = CspPlusHooks::SafeRead(reinterpret_cast<uintptr_t>(skipTimer2), &b, 1) && (b == 0x74u);
    }

    if (!gHooksInstalled.load(std::memory_order_acquire) && skipGuardOk && fnBeforeDraw && fnParamChange)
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
        hooksOk = CspPlusHooks::Hook(fnParamChange, reinterpret_cast<void*>(HookOnParamChange),
            reinterpret_cast<void**>(&gOrigOnParamChange), CspPlus::HookReg::R11) && hooksOk;
        if (hooksOk)
            gHooksInstalled.store(true, std::memory_order_release);
    }
    if (gHooksInstalled.load(std::memory_order_acquire))
        ++readyCount;

    if (readyCount == 0)
    {
        CspPlusHost::Log("tonal_hooks", "ColorBalance unavailable: no verified targets.");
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

    CspPlusHost::Logf("tonal_hooks", "ColorBalance live-preview ready (delay1ms=%d, timer1ms=%d, hooks=%d, enabled=%d).",
        gLayerDelayPatch.prepared ? 1 : 0,
        gDialogTimerPatch.prepared ? 1 : 0,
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
    desc.featureBit = CspPlus::FeatureBits::ColorBalance;
    desc.initFn = Initialize;
    desc.shutdownFn = Shutdown;
    desc.isAvailableFn = Available;
    desc.isActiveFn = Active;
    desc.setEnabledFn = SetEnabled;
    return CspPlusModules::RegisterModule(desc);
}

} // namespace TonalHooks::ColorBalance
