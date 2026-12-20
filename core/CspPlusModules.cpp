/*
 * CspPlusModules.cpp — In-Process Module Lifecycle, Feature Bits & Service Bus
 *
 * Implements CspPlus::CspPlusModules from the frozen Wave 0 contract
 * (CspPlusCoreApi.h), providing direct in-process module dispatch.
 */

#include "CspPlusCoreApi.h"
#include "CspPlusInternal.h"
#include <HostProfileV2.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace CspPlus {
namespace {

struct RegisteredModule {
    std::string name;
    ModuleDescriptor desc{};
    bool initialized = false;
};

struct ModuleBusState {
    std::mutex mutex;
    std::vector<RegisteredModule> modules;
    bool initializedAll = false;
    bool featureMaskLoaded = false;
    uint32_t persistedCoreMask = FeatureBits::AllCore & ~FeatureBits::SmoothBrush;

    EffectsBatchProvider effectsProvider{};
    CustomAdjustmentProvider customAdjProvider{};
    BrushBridgeProvider brushBridgeProvider{};
    AboutDialogProvider aboutProvider{};
};

ModuleBusState& Bus() noexcept {
    static ModuleBusState s;
    return s;
}

std::atomic<uint64_t> gSmoothFiltersMask{0u};

uint32_t LoadPersistedCoreMaskLocked(ModuleBusState& s) noexcept {
    if (s.featureMaskLoaded) return s.persistedCoreMask;
    const uint32_t defaultMask = FeatureBits::AllCore & ~FeatureBits::SmoothBrush;
    uint32_t mask = defaultMask;
    try {
        const std::wstring ini = CspPlusHost::GetConfigIniPathString();
        if (!ini.empty()) {
            const UINT raw = GetPrivateProfileIntW(L"CoreFeatures", L"EnabledMask", static_cast<INT>(defaultMask), ini.c_str());
            mask = static_cast<uint32_t>(raw) & FeatureBits::AllCore;
        }
    } catch (...) {
        mask = defaultMask;
    }
    s.persistedCoreMask = mask;
    s.featureMaskLoaded = true;
    return mask;
}

bool SavePersistedCoreMaskLocked(ModuleBusState& s, uint32_t mask) noexcept {
    mask &= FeatureBits::AllCore;
    s.persistedCoreMask = mask;
    s.featureMaskLoaded = true;
    try {
        const std::wstring ini = CspPlusHost::GetConfigIniPathString();
        if (ini.empty()) return false;
        wchar_t buf[32]{};
        swprintf_s(buf, L"%u", mask);
        return WritePrivateProfileStringW(L"CoreFeatures", L"EnabledMask", buf, ini.c_str()) != FALSE;
    } catch (...) {
        return false;
    }
}

uint64_t FilterNameToBit(const char* name) noexcept {
    if (!name || !*name) return 0u;
    // Blur (0..4 existing + 15..17 extended)
    if (std::strcmp(name, "SmoothFilter_GaussBlur") == 0)           return 1ULL << 0;
    if (std::strcmp(name, "SmoothFilter_MotionBlur") == 0)          return 1ULL << 1;
    if (std::strcmp(name, "SmoothFilter_RadialBlur") == 0)          return 1ULL << 2;
    if (std::strcmp(name, "SmoothFilter_RotationBlur") == 0)        return 1ULL << 3;
    if (std::strcmp(name, "SmoothFilter_LensBlur") == 0)            return 1ULL << 4;
    // Transform / Distort (5..14)
    if (std::strcmp(name, "SmoothFilter_FishEyeCorrect") == 0)      return 1ULL << 5;
    if (std::strcmp(name, "SmoothFilter_Panorama") == 0)            return 1ULL << 6;
    if (std::strcmp(name, "SmoothFilter_FishEyeLens") == 0)         return 1ULL << 7;
    if (std::strcmp(name, "SmoothFilter_Pinch") == 0)               return 1ULL << 8;
    if (std::strcmp(name, "SmoothFilter_PolarCoord") == 0)          return 1ULL << 9;
    if (std::strcmp(name, "SmoothFilter_SimpleWave") == 0)          return 1ULL << 10;
    if (std::strcmp(name, "SmoothFilter_CurvedSurface") == 0)       return 1ULL << 11;
    if (std::strcmp(name, "SmoothFilter_Twirl") == 0)               return 1ULL << 12;
    if (std::strcmp(name, "SmoothFilter_Wave") == 0)                return 1ULL << 13;
    if (std::strcmp(name, "SmoothFilter_Ripple") == 0)              return 1ULL << 14;
    // Extended Blur (dialogless: 15..17)
    if (std::strcmp(name, "SmoothFilter_Blur") == 0)                return 1ULL << 15;
    if (std::strcmp(name, "SmoothFilter_BlurStrong") == 0)          return 1ULL << 16;
    if (std::strcmp(name, "SmoothFilter_Smoothing") == 0)           return 1ULL << 17;
    // CorrectLine (18..19)
    if (std::strcmp(name, "SmoothFilter_AdjustLineWidth") == 0)     return 1ULL << 18;
    if (std::strcmp(name, "SmoothFilter_RemoveDust") == 0)          return 1ULL << 19;
    // Sharpen (20..22)
    if (std::strcmp(name, "SmoothFilter_Sharpen") == 0)             return 1ULL << 20;
    if (std::strcmp(name, "SmoothFilter_SharpenStrong") == 0)       return 1ULL << 21;
    if (std::strcmp(name, "SmoothFilter_UnsharpMask") == 0)         return 1ULL << 22;
    // Effect (23..29)
    if (std::strcmp(name, "SmoothFilter_Artistic") == 0)            return 1ULL << 23;
    if (std::strcmp(name, "SmoothFilter_PencilDrawing") == 0)       return 1ULL << 24;
    if (std::strcmp(name, "SmoothFilter_Mosaic") == 0)              return 1ULL << 25;
    if (std::strcmp(name, "SmoothFilter_Noise") == 0)               return 1ULL << 26;
    if (std::strcmp(name, "SmoothFilter_ChromaticAberration") == 0) return 1ULL << 27;
    if (std::strcmp(name, "SmoothFilter_RetroFilm") == 0)           return 1ULL << 28;
    if (std::strcmp(name, "SmoothFilter_NormalMap") == 0)           return 1ULL << 29;
    // Render (30)
    if (std::strcmp(name, "SmoothFilter_PerlinNoise") == 0)         return 1ULL << 30;
    return 0u;
}

} // namespace

bool CspPlusModules::RegisterModule(const ModuleDescriptor& desc) noexcept {
    if (!desc.name || !*desc.name) return false;
    try {
        auto& bus = Bus();
        std::lock_guard<std::mutex> lock(bus.mutex);
        for (auto& existing : bus.modules) {
            if (existing.name == desc.name) {
                existing.desc = desc;
                existing.desc.name = existing.name.c_str();
                return true;
            }
        }
        RegisteredModule entry;
        entry.name = desc.name;
        entry.desc = desc;
        entry.desc.name = entry.name.c_str();
        bus.modules.push_back(std::move(entry));
        // Re-pin name pointers in case vector reallocated.
        for (auto& m : bus.modules) {
            m.desc.name = m.name.c_str();
        }
        return true;
    } catch (...) {
        return false;
    }
}

bool CspPlusModules::InitializeAll() noexcept {
    CspPlusInternal::ModuleInitReport rep{};
    const bool requiredOk = CspPlusInternal::InitializeModulesWithReport(&rep);
    if (!requiredOk) return false;
    if (rep.requiredTotal == 0u && rep.optionalTotal > 0u) {
        return rep.anySucceeded;
    }
    return true;
}

} // namespace CspPlus

namespace CspPlusInternal {

bool InitializeModulesWithReport(ModuleInitReport* outReport) noexcept {
    using namespace CspPlus;
    ModuleInitReport rep{};
    try {
        std::vector<size_t> order;
        uint32_t persistedMask = 0;
        {
            auto& bus = Bus();
            std::lock_guard<std::mutex> lock(bus.mutex);
            persistedMask = LoadPersistedCoreMaskLocked(bus);
            order.resize(bus.modules.size());
            for (size_t i = 0; i < order.size(); ++i) order[i] = i;
            std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
                return bus.modules[a].desc.tier < bus.modules[b].desc.tier;
            });
            bus.initializedAll = true;
        }

        rep.anySucceeded = order.empty();
        for (size_t idx : order) {
            ModuleDescriptor desc{};
            bool alreadyInit = false;
            {
                auto& bus = Bus();
                std::lock_guard<std::mutex> lock(bus.mutex);
                if (idx >= bus.modules.size()) continue;
                desc = bus.modules[idx].desc;
                alreadyInit = bus.modules[idx].initialized;
            }
            if (!desc.name) continue;
            const bool isRequired = (desc.tier <= 1u);
            if (isRequired) {
                ++rep.requiredTotal;
            } else {
                ++rep.optionalTotal;
            }

            if (alreadyInit) {
                if (isRequired) ++rep.requiredSucceeded;
                else ++rep.optionalSucceeded;
                rep.anySucceeded = true;
                continue;
            }
            if (CspPlusAddresses::IsStageBlocked(desc.name, desc.tier)) {
                CspPlusAddresses::SetModuleStatus(desc.name, static_cast<uint8_t>(CspProfileV2::ModuleStatus::SafeModeBlocked));
                CspPlusHost::Logf("Modules", "Skipped %s module '%s' (SafeModeBlocked).",
                                  isRequired ? "required" : "optional", desc.name);
                continue;
            }

            CspPlusAddresses::EnterStage(desc.name);
            bool ok = true;
            if (desc.initFn) {
                ok = desc.initFn();
            }
            if (ok) {
                if (desc.featureBit != 0u && desc.setEnabledFn) {
                    const bool wantOn = (persistedMask & desc.featureBit) != 0u;
                    (void)desc.setEnabledFn(wantOn);
                }
                {
                    auto& bus = Bus();
                    std::lock_guard<std::mutex> lock(bus.mutex);
                    if (idx < bus.modules.size()) {
                        bus.modules[idx].initialized = true;
                    }
                }
                CspPlusAddresses::SetModuleStatus(desc.name, static_cast<uint8_t>(CspProfileV2::ModuleStatus::Ready));
                if (isRequired) ++rep.requiredSucceeded;
                else ++rep.optionalSucceeded;
                rep.anySucceeded = true;
            } else {
                CspPlusAddresses::SetModuleStatus(desc.name, static_cast<uint8_t>(CspProfileV2::ModuleStatus::InitFailed));
                CspPlusHost::Logf("Modules", "%s module '%s' init returned false.",
                                  isRequired ? "Required" : "Optional", desc.name);
            }
        }
        if (outReport) *outReport = rep;
        return rep.requiredSucceeded == rep.requiredTotal;
    } catch (...) {
        if (outReport) *outReport = rep;
        return false;
    }
}

} // namespace CspPlusInternal

namespace CspPlus {

void CspPlusModules::ShutdownAll() noexcept {
    try {
        std::vector<void(*)() noexcept> shutdownFns;
        {
            auto& bus = Bus();
            std::lock_guard<std::mutex> lock(bus.mutex);
            for (auto it = bus.modules.rbegin(); it != bus.modules.rend(); ++it) {
                if (it->initialized && it->desc.shutdownFn) {
                    shutdownFns.push_back(it->desc.shutdownFn);
                }
                it->initialized = false;
            }
            bus.initializedAll = false;
        }
        for (auto fn : shutdownFns) {
            if (fn) fn();
        }
    } catch (...) {
    }
}

bool CspPlusModules::GetCoreFeatureState(FeatureState* outState) noexcept {
    if (!outState) return false;
    FeatureState st{};
    st.size = sizeof(FeatureState);
    st.filters = static_cast<uint32_t>(gSmoothFiltersMask.load(std::memory_order_acquire) & 0xFFFFFFFFULL);

    std::vector<ModuleDescriptor> snapshot;
    uint32_t persistedMask = 0;
    {
        auto& bus = Bus();
        std::lock_guard<std::mutex> lock(bus.mutex);
        persistedMask = LoadPersistedCoreMaskLocked(bus);
        snapshot.reserve(bus.modules.size());
        for (const auto& m : bus.modules) {
            if (m.desc.featureBit != 0u) {
                snapshot.push_back(m.desc);
            }
        }
    }

    for (const auto& m : snapshot) {
        const bool avail = m.isAvailableFn ? m.isAvailableFn() : true;
        if (avail) {
            st.available |= m.featureBit;
            const bool active = m.isActiveFn ? m.isActiveFn() : ((persistedMask & m.featureBit) != 0u);
            if (active) {
                st.enabled |= m.featureBit;
            }
        }
    }

    *outState = st;
    return true;
}

bool CspPlusModules::SaveCoreFeatureSelection(uint32_t requestedMask) noexcept {
    const uint32_t cleanMask = requestedMask & FeatureBits::AllCore;
    std::vector<ModuleDescriptor> snapshot;
    {
        auto& bus = Bus();
        std::lock_guard<std::mutex> lock(bus.mutex);
        snapshot.reserve(bus.modules.size());
        for (const auto& m : bus.modules) {
            if (m.desc.featureBit != 0u) {
                snapshot.push_back(m.desc);
            }
        }
    }

    bool allApplied = true;
    for (const auto& m : snapshot) {
        const bool avail = m.isAvailableFn ? m.isAvailableFn() : true;
        if (!avail) continue;
        if (m.setEnabledFn) {
            const bool wantOn = (cleanMask & m.featureBit) != 0u;
            if (!m.setEnabledFn(wantOn)) {
                allApplied = false;
            }
        }
    }

    bool persisted = false;
    {
        auto& bus = Bus();
        std::lock_guard<std::mutex> lock(bus.mutex);
        persisted = SavePersistedCoreMaskLocked(bus, cleanMask);
    }
    return allApplied && persisted;
}

void CspPlusModules::RegisterEffectsBatchProvider(const EffectsBatchProvider& provider) noexcept {
    auto& bus = Bus();
    std::lock_guard<std::mutex> lock(bus.mutex);
    bus.effectsProvider = provider;
}

bool CspPlusModules::CanApplyEffects() noexcept {
    EffectsBatchProvider p{};
    {
        auto& bus = Bus();
        std::lock_guard<std::mutex> lock(bus.mutex);
        p = bus.effectsProvider;
    }
    return p.canApply != nullptr && p.canApply();
}

void CspPlusModules::ApplyEffects() noexcept {
    EffectsBatchProvider p{};
    {
        auto& bus = Bus();
        std::lock_guard<std::mutex> lock(bus.mutex);
        p = bus.effectsProvider;
    }
    if (p.apply != nullptr) {
        p.apply();
    }
}

void CspPlusModules::SetDetailedEffectsHistory(bool enabled) noexcept {
    EffectsBatchProvider p{};
    {
        auto& bus = Bus();
        std::lock_guard<std::mutex> lock(bus.mutex);
        p = bus.effectsProvider;
    }
    if (p.setDetailedHistory != nullptr) {
        p.setDetailedHistory(enabled);
    }
}

void CspPlusModules::RegisterCustomAdjustmentProvider(const CustomAdjustmentProvider& provider) noexcept {
    auto& bus = Bus();
    std::lock_guard<std::mutex> lock(bus.mutex);
    bus.customAdjProvider = provider;
}

bool CspPlusModules::HasCustomAdjustmentLayers() noexcept {
    CustomAdjustmentProvider p{};
    {
        auto& bus = Bus();
        std::lock_guard<std::mutex> lock(bus.mutex);
        p = bus.customAdjProvider;
    }
    return p.available != nullptr && p.available();
}

bool CspPlusModules::TryDispatchCustomAdjustmentCommand(uint32_t commandId) noexcept {
    CustomAdjustmentProvider p{};
    {
        auto& bus = Bus();
        std::lock_guard<std::mutex> lock(bus.mutex);
        p = bus.customAdjProvider;
    }
    return p.tryDispatchCommand != nullptr && p.tryDispatchCommand(commandId);
}

bool CspPlusModules::CanCreateCustomAdjustment(uint32_t typeId) noexcept {
    CustomAdjustmentProvider p{};
    {
        auto& bus = Bus();
        std::lock_guard<std::mutex> lock(bus.mutex);
        p = bus.customAdjProvider;
    }
    return p.canCreateByType != nullptr && p.canCreateByType(typeId);
}

bool CspPlusModules::CreateCustomAdjustment(uint32_t typeId) noexcept {
    CustomAdjustmentProvider p{};
    {
        auto& bus = Bus();
        std::lock_guard<std::mutex> lock(bus.mutex);
        p = bus.customAdjProvider;
    }
    return p.createByType != nullptr && p.createByType(typeId);
}

bool CspPlusModules::TrackCustomAdjustmentCanvasMouse(const MSG& msg) noexcept {
    CustomAdjustmentProvider p{};
    {
        auto& bus = Bus();
        std::lock_guard<std::mutex> lock(bus.mutex);
        p = bus.customAdjProvider;
    }
    return p.trackCanvasMouse != nullptr && p.trackCanvasMouse(&msg);
}

void CspPlusModules::RegisterBrushBridgeProvider(const BrushBridgeProvider& provider) noexcept {
    auto& bus = Bus();
    std::lock_guard<std::mutex> lock(bus.mutex);
    bus.brushBridgeProvider = provider;
}

bool CspPlusModules::QueryBrushBridgeV1(CspModBrushBridgeV1* out) noexcept {
    if (!out) return false;
    BrushBridgeProvider p{};
    {
        auto& bus = Bus();
        std::lock_guard<std::mutex> lock(bus.mutex);
        p = bus.brushBridgeProvider;
    }
    return p.getBridgeV1 != nullptr && p.getBridgeV1(out);
}

void CspPlusModules::RegisterAboutDialogProvider(const AboutDialogProvider& provider) noexcept {
    auto& bus = Bus();
    std::lock_guard<std::mutex> lock(bus.mutex);
    bus.aboutProvider = provider;
}

bool CspPlusModules::ShowAboutDialog() noexcept {
    AboutDialogProvider p{};
    {
        auto& bus = Bus();
        std::lock_guard<std::mutex> lock(bus.mutex);
        p = bus.aboutProvider;
    }
    return p.showAbout != nullptr && p.showAbout();
}

void CspPlusModules::NotifySmoothFilterLoaded(const char* filterName) noexcept {
    const uint64_t bit = FilterNameToBit(filterName);
    if (bit != 0u) {
        gSmoothFiltersMask.fetch_or(bit, std::memory_order_acq_rel);
    }
}

uint64_t CspPlusModules::GetLoadedSmoothFiltersMask() noexcept {
    return gSmoothFiltersMask.load(std::memory_order_acquire);
}

} // namespace CspPlus

namespace CspPlusInternal {

std::atomic<uint64_t>& SmoothFiltersMaskAtom() noexcept {
    return CspPlus::gSmoothFiltersMask;
}

uint64_t GetLoadedSmoothFiltersMask() noexcept {
    return CspPlus::CspPlusModules::GetLoadedSmoothFiltersMask();
}

void NotifySmoothFilterLoaded(const char* name) noexcept {
    CspPlus::CspPlusModules::NotifySmoothFilterLoaded(name);
}

void ResetCoreModuleRegistryForTests() noexcept {
    auto& bus = CspPlus::Bus();
    std::lock_guard<std::mutex> lock(bus.mutex);
    bus.modules.clear();
    bus.initializedAll = false;
    bus.featureMaskLoaded = false;
    bus.persistedCoreMask = CspPlus::FeatureBits::AllCore & ~CspPlus::FeatureBits::SmoothBrush;
    bus.effectsProvider = {};
    bus.customAdjProvider = {};
    bus.brushBridgeProvider = {};
    bus.aboutProvider = {};
    CspPlus::gSmoothFiltersMask.store(0u, std::memory_order_release);
}

} // namespace CspPlusInternal

extern "C" CSPPLUS_EXPORT void CSPPlus_NotifySmoothFilterLoaded(const char* filterName) {
    CspPlus::CspPlusModules::NotifySmoothFilterLoaded(filterName);
}
