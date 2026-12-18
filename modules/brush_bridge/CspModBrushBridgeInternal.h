#pragma once
#include "CspPlusExports.h"

inline constexpr uint32_t CspModBrushBridgeCrtFlags() noexcept {
    uint32_t f = 0;
#ifdef _MT
    f |= 1u;
#endif
#ifdef _DLL
    f |= 2u;
#endif
#if !defined(_DEBUG) && (!defined(_ITERATOR_DEBUG_LEVEL) || _ITERATOR_DEBUG_LEVEL == 0)
    f |= 4u;
#endif
    return f;
}

inline constexpr uint32_t CspModBrushBridgeMsvcMajor() noexcept {
#ifdef _MSC_VER
    return static_cast<uint32_t>(_MSC_VER / 100);
#else
    return 0u;
#endif
}
#include <atomic>

namespace CspModBrushBridgeImpl {

extern std::atomic<CspModRowTryHookFn> gRowTryHook;
extern std::atomic<CspModWorkerTryHookFn> gWorkerTryHook;
extern std::atomic<CspModNativeReferenceHookFn> gNativeReferenceHook;
extern std::atomic<CspModRegionTryRowHookFn> gRegionTryRowHook;
extern std::atomic<CspModEventHookFn> gEventHook;
extern std::atomic<CspModStageRowHookFn> gStageRowHook;
extern std::atomic<CspModStageBeforeHookFn> gStageBeforeHook;
extern std::atomic<CspModStageInitHookFn> gStageInitHook;
extern std::atomic<CspModStageExitHookFn> gStageExitHook;

inline CspModRowTryHookFn GetRowTryHook() noexcept {
    return gRowTryHook.load(std::memory_order_acquire);
}
inline CspModWorkerTryHookFn GetWorkerTryHook() noexcept {
    return gWorkerTryHook.load(std::memory_order_acquire);
}
inline CspModNativeReferenceHookFn GetNativeReferenceHook() noexcept {
    return gNativeReferenceHook.load(std::memory_order_acquire);
}
inline CspModRegionTryRowHookFn GetRegionTryRowHook() noexcept {
    return gRegionTryRowHook.load(std::memory_order_acquire);
}
inline CspModEventHookFn GetEventHook() noexcept {
    return gEventHook.load(std::memory_order_acquire);
}
inline CspModStageRowHookFn GetStageRowHook() noexcept {
    return gStageRowHook.load(std::memory_order_acquire);
}
inline CspModStageBeforeHookFn GetStageBeforeHook() noexcept {
    return gStageBeforeHook.load(std::memory_order_acquire);
}
inline CspModStageInitHookFn GetStageInitHook() noexcept {
    return gStageInitHook.load(std::memory_order_acquire);
}
inline CspModStageExitHookFn GetStageExitHook() noexcept {
    return gStageExitHook.load(std::memory_order_acquire);
}

// Default implementations provided by CSPPlusCore brush_bridge TUs.
unsigned DefaultRowTry(void* context, int32_t start, int32_t end, int32_t y, CspModRowSampleFn sample, void* stats);
bool DefaultWorkerTry(void* worker, const void* job, void* outputPixelVector, unsigned budgetUs);
CspModBrushPixelV1 ScalarComputePixel(const void* job, const void* row, size_t x, CspModBrushPixelV1 before) noexcept;
void* GetPublishedWorker() noexcept;
void RegionFinish(void* region, int flushReason) noexcept;
void FillLayoutMetrics(CspModBrushBridgeV1& out) noexcept;

bool FillBridgeV1(CspModBrushBridgeV1* out, bool coreInitialized) noexcept;

}

namespace CspPlusBrushBridge {
// Registers SmoothBrush module descriptor & BrushBridgeProvider with CspPlusModules.
void RegisterWithCore() noexcept;
} // namespace CspPlusBrushBridge
