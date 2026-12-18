#include "NativeCanvasCoordinates.h"

#include "CspPlusCoreApi.h"

#include <atomic>

namespace CustomAdjCanvasCoords
{
namespace
{
using Converter = int64_t (*)(double*, void*, double*);
Converter originalConvert = nullptr;
std::atomic<bool> installed{false};
thread_local Observer canvasObserver = nullptr;
std::atomic<Observer> filterObserver{nullptr};

int64_t ObserveAndConvert(double* output, void* view, double* position)
{
    if (canvasObserver)
        canvasObserver(view, position);
    if (const auto observer = filterObserver.load(std::memory_order_acquire))
        observer(view, position);
    return originalConvert(output, view, position);
}
} // namespace

bool Init()
{
    if (installed.load(std::memory_order_acquire))
        return true;
    void* address = CspPlus::CspPlusAddresses::GetModuleAddress(
        "channelA.oklab", "CSPCustomFilter_WindowPosToCanvasPos_Func");
    if (!address)
        address = CspPlus::CspPlusAddresses::GetCoreAddress("CSPCustomFilter_WindowPosToCanvasPos_Func");
    if (!address)
        address = CspPlus::CspPlusAddresses::GetModuleAddress("channelB.canvasFlip", "windowPosToCanvasPos");
    if (!address)
        return false;
    if (!CspPlus::CspPlusHooks::Hook(address, reinterpret_cast<void*>(ObserveAndConvert),
            reinterpret_cast<void**>(&originalConvert), CspPlus::HookReg::R11))
        return false;
    installed.store(true, std::memory_order_release);
    return true;
}

bool SetObserver(Observer observer)
{
    if (!installed.load(std::memory_order_acquire) || !originalConvert)
        return false;
    canvasObserver = observer;
    return true;
}

void SetFilterObserver(Observer observer)
{
    if (!observer || (installed.load(std::memory_order_acquire) && originalConvert))
        filterObserver.store(observer, std::memory_order_release);
}

void Convert(double* output, void* retainedView, double* position)
{
    if (originalConvert)
        originalConvert(output, retainedView, position);
}
} // namespace CustomAdjCanvasCoords
