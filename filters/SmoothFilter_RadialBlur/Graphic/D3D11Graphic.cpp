#include "../pch.h"
#include "D3D11Graphic.h"

bool D3D11Graphic::Init() {
    auto& ref = GetIns();
    if (ref.pdevice && SUCCEEDED(ref.pdevice->GetDeviceRemovedReason())) return true;
    ref.pcontext.Reset();
    ref.pdevice.Reset();

    UINT createDeviceFlags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    const D3D_DRIVER_TYPE drivers[] = { D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP };
    for (D3D_DRIVER_TYPE dt : drivers) {
        HRESULT hr = D3D11CreateDevice(
            nullptr, dt, nullptr,
            createDeviceFlags, nullptr, 0, D3D11_SDK_VERSION,
            &ref.pdevice, nullptr, &ref.pcontext);
        if (SUCCEEDED(hr) && ref.pdevice && ref.pcontext) {
            return true;
        }
        ref.pcontext.Reset();
        ref.pdevice.Reset();
    }
    return false;
}

bool D3D11Graphic::ShutDown() {
    GetIns().pcontext.Reset();
    GetIns().pdevice.Reset();
    return false;
}
