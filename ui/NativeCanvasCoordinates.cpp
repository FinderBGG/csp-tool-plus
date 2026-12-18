/*
 * NativeCanvasCoordinates.cpp — Clean-room migration to CspPlusCoreApi.h
 */

#include "NativeCanvasCoordinates.h"
#include "CspPlusCoreApi.h"

#include <atomic>

namespace NativeCanvasCoordinates {
namespace {

using Converter = int64_t (*)(double*, void*, double*);
Converter gOriginalConvert = nullptr;
std::atomic<bool> gInstalled{false};
thread_local Observer gCanvasObserver = nullptr;
std::atomic<Observer> gFilterObserver{nullptr};

int64_t ObserveAndConvert(double* output, void* view, double* position) {
    if (gCanvasObserver) {
        gCanvasObserver(view, position);
    }
    if (const auto observer = gFilterObserver.load(std::memory_order_acquire)) {
        observer(view, position);
    }
    return gOriginalConvert(output, view, position);
}

} // namespace

bool Init() {
    if (gInstalled.load(std::memory_order_acquire)) {
        return true;
    }
    void* address = CspPlus::CspPlusAddresses::GetCoreAddress("CSPCustomFilter_WindowPosToCanvasPos_Func");
    if (!address) {
        return false;
    }
    if (!CspPlus::CspPlusHooks::Hook(
            address,
            reinterpret_cast<void*>(ObserveAndConvert),
            reinterpret_cast<void**>(&gOriginalConvert),
            CspPlus::HookReg::R11)) {
        return false;
    }
    gInstalled.store(true, std::memory_order_release);
    return true;
}

bool SetObserver(Observer observer) {
    if (!gInstalled.load(std::memory_order_acquire) || !gOriginalConvert) {
        return false;
    }
    gCanvasObserver = observer;
    return true;
}

void SetFilterObserver(Observer observer) {
    if (!observer || (gInstalled.load(std::memory_order_acquire) && gOriginalConvert)) {
        gFilterObserver.store(observer, std::memory_order_release);
    }
}

void Convert(double* output, void* retainedView, double* position) {
    if (gOriginalConvert) {
        gOriginalConvert(output, retainedView, position);
    }
}

} // namespace NativeCanvasCoordinates
