/*
 * CspPlusAssemblyBootstrap.cpp — Wave 3 Full Core Module Registration Glue
 *
 * Compiled into the assembled CSPPlusCore.dll by the Integrator channel to
 * wire all Channel A (16) and Channel C (5) clean-room modules into
 * CspPlus::CspPlusModules before AA_CSPPlusLoader.dll invokes CSPPlus_Initialize().
 *
 * Every registration call performed here only records function pointers into
 * CspPlusModules's in-memory Meyer singleton (zero I/O, zero LoadLibrary,
 * zero host patching under DllMain loader lock).
 */

#include "CspPlusCoreApi.h"

namespace CspPlusBrushBridge {
void RegisterWithCore() noexcept;
}
namespace CspPlusColorPreview {
void RegisterWithCore() noexcept;
}
namespace CspPlusTransform {
void RegisterWithCore() noexcept;
}
namespace CspPlusTimeLapse {
void RegisterWithCore() noexcept;
}
namespace CspPlusEffectsBatch {
void RegisterWithCore() noexcept;
}
namespace CustomAdjustmentLayer {
bool RegisterModule() noexcept;
}
namespace TonalHooks {
bool RegisterAll() noexcept;
}

namespace DelayColorPreview {
bool Available();
void Enable();
void Disable();
bool IsEnabled();
}
namespace ExtraColorPreview {
bool Available();
void Enable();
void Disable();
bool IsEnabled();
}

namespace {

bool ColorPreviewToggleInit() noexcept {
    return DelayColorPreview::Available() || ExtraColorPreview::Available();
}

void ColorPreviewToggleShutdown() noexcept {
    DelayColorPreview::Disable();
    ExtraColorPreview::Disable();
}

bool ColorPreviewToggleAvailable() noexcept {
    return DelayColorPreview::Available() || ExtraColorPreview::Available();
}

bool ColorPreviewToggleActive() noexcept {
    return DelayColorPreview::IsEnabled() || ExtraColorPreview::IsEnabled();
}

bool ColorPreviewToggleSetEnabled(bool on) noexcept {
    if (on) {
        DelayColorPreview::Enable();
        ExtraColorPreview::Enable();
    } else {
        DelayColorPreview::Disable();
        ExtraColorPreview::Disable();
    }
    return true;
}

struct FullCoreModuleBootstrap {
    FullCoreModuleBootstrap() noexcept {
        // Channel A modules (16 modules across 5 clean directories)
        CspPlusColorPreview::RegisterWithCore();
        {
            // Synchronize DelayColorPreview & ExtraColorPreview with the unified tonal smooth toggle.
            CspPlus::ModuleDescriptor desc{};
            desc.name = "channelA.colorPreview.toggle";
            desc.tier = 2u;
            desc.featureBit = CspPlus::FeatureBits::HSV;
            desc.initFn = &ColorPreviewToggleInit;
            desc.shutdownFn = &ColorPreviewToggleShutdown;
            desc.isAvailableFn = &ColorPreviewToggleAvailable;
            desc.isActiveFn = &ColorPreviewToggleActive;
            desc.setEnabledFn = &ColorPreviewToggleSetEnabled;
            CspPlus::CspPlusModules::RegisterModule(desc);
        }
        CspPlusBrushBridge::RegisterWithCore();
        CspPlusTransform::RegisterWithCore();
        CspPlusTimeLapse::RegisterWithCore();
        CspPlusEffectsBatch::RegisterWithCore();

        // Channel C modules (CustomAdjustmentLayer + OklabAdjustments + 3 TonalHooks)
        (void)CustomAdjustmentLayer::RegisterModule();
        (void)TonalHooks::RegisterAll();
    }
};

FullCoreModuleBootstrap gFullCoreModuleBootstrap;

} // namespace
