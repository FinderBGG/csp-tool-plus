#include "TonalHooks.h"

#include "CspPlusCoreApi.h"
#include "TonalPatchSlot.h"

#include <atomic>

namespace TonalHooks::Hsv
{
namespace
{
using CspPlus::CspPlusAddresses;
using CspPlus::CspPlusHooks;
using CspPlus::CspPlusHost;
using CspPlus::CspPlusModules;

constexpr char kProfileMod[] = "channelA.core";
constexpr char kStageName[]  = "channelC.tonalHsv";

std::atomic<bool> gAvailable{false};
std::atomic<bool> gEnabled{true};
std::atomic<bool> gShuttingDown{false};

ReversibleBytePatch gSkipTimerPatch{};
ReversibleBytePatch gDebounceTimerPatch{};

void* ResolveTimerSite(const void* skipTimerAddr) noexcept
{
    if (void* explicitAddr = CspPlusAddresses::GetModuleAddress(kProfileMod, "HSV_TimerAddr"))
        return explicitAddr;
    if (void* coreTimer = CspPlusAddresses::GetCoreAddress("HSV_TimerAddr"))
        return coreTimer;
    return FindUnique50msTimerNearAnchor(skipTimerAddr, 0x900u);
}

bool ApplyPatches(bool enable) noexcept
{
    bool ok = true;
    if (gSkipTimerPatch.prepared)
        ok = gSkipTimerPatch.Apply(enable) && ok;
    if (gDebounceTimerPatch.prepared)
        ok = gDebounceTimerPatch.Apply(enable) && ok;
    return ok;
}
} // namespace

bool Initialize() noexcept
{
    gShuttingDown.store(false, std::memory_order_release);
    gAvailable.store(false, std::memory_order_release);
    gSkipTimerPatch.Reset();
    gDebounceTimerPatch.Reset();

    if (CspPlusAddresses::IsStageBlocked(kStageName, 2u))
    {
        CspPlusHost::Log("tonal_hooks", "HSV skipped: blocked by SafeMode.");
        return false;
    }
    if (!CspPlusAddresses::HasVerifiedModule(kProfileMod))
    {
        CspPlusHost::Log("tonal_hooks", "HSV skipped: channelA.core not verified.");
        return false;
    }
    CspPlusAddresses::EnterStage(kStageName);

    void* skipTimerAddr = CspPlusAddresses::GetModuleAddress(kProfileMod, "HSV_SkipTimer");
    if (!skipTimerAddr)
        skipTimerAddr = CspPlusAddresses::GetCoreAddress("HSV_SkipTimer");

    bool anyReady = false;
    if (skipTimerAddr)
    {
        if (!gSkipTimerPatch.Prepare(skipTimerAddr, kJgeRel32Prefix, sizeof(kJgeRel32Prefix), kNop6, sizeof(kNop6)))
        {
            CspPlusHost::Log("tonal_hooks", "HSV skipped: HSV_SkipTimer opcode guard mismatch.");
            return false;
        }
        anyReady = true;
    }

    if (void* timerAddr = ResolveTimerSite(skipTimerAddr))
    {
        if (PrepareMovEdx1msPatch(gDebounceTimerPatch, timerAddr))
            anyReady = true;
    }

    if (!anyReady)
    {
        CspPlusHost::Log("tonal_hooks", "HSV unavailable: no verified patch sites matched opcode guards.");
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

    CspPlusHost::Logf("tonal_hooks", "HSV live-preview ready (skipGate=%d, timer1ms=%d, enabled=%d).",
        gSkipTimerPatch.prepared ? 1 : 0,
        gDebounceTimerPatch.prepared ? 1 : 0,
        gEnabled.load(std::memory_order_acquire) ? 1 : 0);
    return true;
}

void Shutdown() noexcept
{
    gShuttingDown.store(true, std::memory_order_release);
    ApplyPatches(false);
    gSkipTimerPatch.Reset();
    gDebounceTimerPatch.Reset();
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
    desc.featureBit = CspPlus::FeatureBits::HSV;
    desc.initFn = Initialize;
    desc.shutdownFn = Shutdown;
    desc.isAvailableFn = Available;
    desc.isActiveFn = Active;
    desc.setEnabledFn = SetEnabled;
    return CspPlusModules::RegisterModule(desc);
}

} // namespace TonalHooks::Hsv
