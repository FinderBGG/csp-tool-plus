#include "CspPlusCoreApi.h"
#include "CspModBrushBridgeInternal.h"
#include "BrushPerformance.h"
#include "BrushGpuShadow.h"
#include "BrushGpuBatch.h"
#include "BrushRouteDiagnostics.h"
#include <windows.h>

namespace CspModBrushBridgeImpl {

std::atomic<CspModRowTryHookFn> gRowTryHook{nullptr};
std::atomic<CspModWorkerTryHookFn> gWorkerTryHook{nullptr};
std::atomic<CspModNativeReferenceHookFn> gNativeReferenceHook{nullptr};
std::atomic<CspModRegionTryRowHookFn> gRegionTryRowHook{nullptr};
std::atomic<CspModEventHookFn> gEventHook{nullptr};
std::atomic<CspModStageRowHookFn> gStageRowHook{nullptr};
std::atomic<CspModStageBeforeHookFn> gStageBeforeHook{nullptr};
std::atomic<CspModStageInitHookFn> gStageInitHook{nullptr};
std::atomic<CspModStageExitHookFn> gStageExitHook{nullptr};

namespace {

SRWLOCK gStageLock = SRWLOCK_INIT;

bool PinCodePointer(const void* fn) noexcept {
    if (!fn) return false;
    HMODULE mod = nullptr;
    return GetModuleHandleExW(
        GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
        reinterpret_cast<LPCWSTR>(fn),
        &mod) != FALSE && mod != nullptr;
}

template <class Fn>
bool RegisterSingleSlot(std::atomic<Fn>& slot, Fn hook) noexcept {
    if (!hook || !PinCodePointer(reinterpret_cast<const void*>(hook))) return false;
    Fn expected = nullptr;
    if (slot.compare_exchange_strong(expected, hook, std::memory_order_acq_rel, std::memory_order_acquire)) {
        return true;
    }
    return expected == hook;
}

bool RegisterRowTryHook(CspModRowTryHookFn hook) noexcept {
    return RegisterSingleSlot(gRowTryHook, hook);
}

bool RegisterWorkerTryHook(CspModWorkerTryHookFn hook) noexcept {
    const bool ok = RegisterSingleSlot(gWorkerTryHook, hook);
    if (ok && gRegionTryRowHook.load(std::memory_order_acquire) != nullptr) {
        BrushGpuBatch::RetireLegacyWorkerForBridge();
    }
    return ok;
}

bool RegisterNativeReferenceHook(CspModNativeReferenceHookFn hook) noexcept {
    return RegisterSingleSlot(gNativeReferenceHook, hook);
}

bool RegisterRegionTryRowHook(CspModRegionTryRowHookFn hook) noexcept {
    const bool ok = RegisterSingleSlot(gRegionTryRowHook, hook);
    if (ok && gWorkerTryHook.load(std::memory_order_acquire) != nullptr) {
        BrushGpuBatch::RetireLegacyWorkerForBridge();
    }
    return ok;
}

bool RegisterEventHook(CspModEventHookFn hook) noexcept {
    return RegisterSingleSlot(gEventHook, hook);
}

bool RegisterStageHooks(const CspModBrushStageHooksV1* hooks) noexcept {
    if (!hooks || hooks->structSize != sizeof(CspModBrushStageHooksV1) || hooks->reserved != 0) return false;
    if (!hooks->onOwnedRow || !hooks->onBeforeRow || !hooks->onSourceInit || !hooks->onRegionExit) return false;
    if (!PinCodePointer(reinterpret_cast<const void*>(hooks->onOwnedRow)) ||
        !PinCodePointer(reinterpret_cast<const void*>(hooks->onBeforeRow)) ||
        !PinCodePointer(reinterpret_cast<const void*>(hooks->onSourceInit)) ||
        !PinCodePointer(reinterpret_cast<const void*>(hooks->onRegionExit))) {
        return false;
    }
    AcquireSRWLockExclusive(&gStageLock);
    const auto curRow = gStageRowHook.load(std::memory_order_acquire);
    const auto curBefore = gStageBeforeHook.load(std::memory_order_acquire);
    const auto curInit = gStageInitHook.load(std::memory_order_acquire);
    const auto curExit = gStageExitHook.load(std::memory_order_acquire);
    bool ok = false;
    if (!curRow && !curBefore && !curInit && !curExit) {
        gStageRowHook.store(hooks->onOwnedRow, std::memory_order_release);
        gStageBeforeHook.store(hooks->onBeforeRow, std::memory_order_release);
        gStageInitHook.store(hooks->onSourceInit, std::memory_order_release);
        gStageExitHook.store(hooks->onRegionExit, std::memory_order_release);
        ok = true;
    } else if (curRow == hooks->onOwnedRow && curBefore == hooks->onBeforeRow &&
               curInit == hooks->onSourceInit && curExit == hooks->onRegionExit) {
        ok = true;
    }
    ReleaseSRWLockExclusive(&gStageLock);
    return ok;
}

bool IsHookOwned(uint32_t slot, const void* expectedFn) noexcept {
    if (!expectedFn) return false;
    switch (slot) {
        case CSPMOD_BRUSH_SLOT_ROW_TRY:
            return reinterpret_cast<const void*>(gRowTryHook.load(std::memory_order_acquire)) == expectedFn;
        case CSPMOD_BRUSH_SLOT_WORKER_TRY:
            return reinterpret_cast<const void*>(gWorkerTryHook.load(std::memory_order_acquire)) == expectedFn;
        case CSPMOD_BRUSH_SLOT_NATIVE_REFERENCE:
            return reinterpret_cast<const void*>(gNativeReferenceHook.load(std::memory_order_acquire)) == expectedFn;
        case CSPMOD_BRUSH_SLOT_REGION_TRY_ROW:
            return reinterpret_cast<const void*>(gRegionTryRowHook.load(std::memory_order_acquire)) == expectedFn;
        case CSPMOD_BRUSH_SLOT_EVENT:
            return reinterpret_cast<const void*>(gEventHook.load(std::memory_order_acquire)) == expectedFn;
        case CSPMOD_BRUSH_SLOT_STAGE_ROW:
            return reinterpret_cast<const void*>(gStageRowHook.load(std::memory_order_acquire)) == expectedFn;
        case CSPMOD_BRUSH_SLOT_STAGE_BEFORE:
            return reinterpret_cast<const void*>(gStageBeforeHook.load(std::memory_order_acquire)) == expectedFn;
        case CSPMOD_BRUSH_SLOT_STAGE_INIT:
            return reinterpret_cast<const void*>(gStageInitHook.load(std::memory_order_acquire)) == expectedFn;
        case CSPMOD_BRUSH_SLOT_STAGE_EXIT:
            return reinterpret_cast<const void*>(gStageExitHook.load(std::memory_order_acquire)) == expectedFn;
        default:
            return false;
    }
}

} // namespace

bool FillBridgeV1(CspModBrushBridgeV1* out, bool coreInitialized) noexcept {
    if (!out || out->structSize != sizeof(CspModBrushBridgeV1)) return false;
    CspModBrushBridgeV1 b{};
    b.structSize = sizeof(CspModBrushBridgeV1);
    b.abiVersion = CSPMOD_BRUSH_BRIDGE_ABI_V1;
    b.msvcMajor = CspModBrushBridgeMsvcMajor();
    b.crtFlags = CspModBrushBridgeCrtFlags();
    FillLayoutMetrics(b);
    b.flags = (coreInitialized ? CSPMOD_BRUSH_FLAG_CORE_INITIALIZED : 0u)
        | (BrushPerformance::Available() ? CSPMOD_BRUSH_FLAG_PERF_AVAILABLE : 0u)
        | (BrushGpuBatch::Available() ? CSPMOD_BRUSH_FLAG_GPU_BATCH_AVAILABLE : 0u)
        | (BrushRouteDiagnostics::Available() ? CSPMOD_BRUSH_FLAG_ROUTE_AVAILABLE : 0u);
    b.defaultRowTry = &DefaultRowTry;
    b.defaultWorkerTry = &DefaultWorkerTry;
    b.scalarComputePixel = &ScalarComputePixel;
    b.getPublishedWorker = &GetPublishedWorker;
    b.regionFinish = &RegionFinish;
    b.registerRowTryHook = &RegisterRowTryHook;
    b.registerWorkerTryHook = &RegisterWorkerTryHook;
    b.registerNativeReferenceHook = &RegisterNativeReferenceHook;
    b.registerRegionTryRowHook = &RegisterRegionTryRowHook;
    b.registerEventHook = &RegisterEventHook;
    b.registerStageHooks = &RegisterStageHooks;
    b.isHookOwned = &IsHookOwned;
    *out = b;
    return true;
}

} // namespace CspModBrushBridgeImpl

namespace CspPlusBrushBridge {
namespace {
std::atomic<bool> gCoreInitialized{false};

bool InitBrushBridgeModule() noexcept {
    BrushPerformance::Init();
    BrushRouteDiagnostics::Init();
    BrushRouteDiagnostics::Start();
    BrushGpuBatch::Start();
    gCoreInitialized.store(true, std::memory_order_release);
    return BrushPerformance::Available() || BrushRouteDiagnostics::Available() || BrushGpuBatch::Available();
}

void ShutdownBrushBridgeModule() noexcept {
    BrushPerformance::Disable();
    BrushGpuShadow::Stop();
    BrushGpuBatch::Stop();
    gCoreInitialized.store(false, std::memory_order_release);
}

bool IsBrushBridgeAvailable() noexcept {
    return BrushPerformance::Available() || BrushGpuBatch::Available() || BrushRouteDiagnostics::Available();
}

bool IsBrushBridgeActive() noexcept {
    return BrushPerformance::IsEnabled();
}

bool SetBrushBridgeEnabled(bool enabled) noexcept {
    if (enabled) BrushPerformance::Enable();
    else BrushPerformance::Disable();
    return true;
}

bool ProvideBridgeV1(CspModBrushBridgeV1* out) noexcept {
    return CspModBrushBridgeImpl::FillBridgeV1(out, gCoreInitialized.load(std::memory_order_acquire));
}
} // namespace

void RegisterWithCore() noexcept {
    CspPlus::BrushBridgeProvider provider{};
    provider.getBridgeV1 = &ProvideBridgeV1;
    CspPlus::CspPlusModules::RegisterBrushBridgeProvider(provider);

    CspPlus::ModuleDescriptor desc{};
    desc.name = "channelA.brushBridge";
    desc.tier = 2u;
    desc.featureBit = CspPlus::FeatureBits::SmoothBrush;
    desc.initFn = &InitBrushBridgeModule;
    desc.shutdownFn = &ShutdownBrushBridgeModule;
    desc.isAvailableFn = &IsBrushBridgeAvailable;
    desc.isActiveFn = &IsBrushBridgeActive;
    desc.setEnabledFn = &SetBrushBridgeEnabled;
    CspPlus::CspPlusModules::RegisterModule(desc);
}
} // namespace CspPlusBrushBridge
