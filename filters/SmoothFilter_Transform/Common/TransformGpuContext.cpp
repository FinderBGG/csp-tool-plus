#include "pch.h"
#include "D3D11Graphic.h"
#include "TransformGpuContext.h"
#include "TransformCS.h"
#include <array>
#include <cstring>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

namespace SmoothTransform {

bool TransformGpuContext::CreateContext() {
    auto device = D3D11Graphic::GetDevice();
    auto context = D3D11Graphic::GetContext();
    if (!device || !context) return false;

    if (FAILED(device->CreateComputeShader(TransformCS, sizeof(TransformCS), nullptr, &cs))) {
        return false;
    }

    D3D11_BUFFER_DESC cbDesc{};
    cbDesc.ByteWidth = static_cast<UINT>(sizeof(TransformUniform));
    cbDesc.Usage = D3D11_USAGE_DYNAMIC;
    cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(device->CreateBuffer(&cbDesc, nullptr, &cb))) {
        return false;
    }

    D3D11_TEXTURE1D_DESC td{};
    td.Width = kLutSize;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R32_FLOAT;
    td.Usage = D3D11_USAGE_DYNAMIC;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(device->CreateTexture1D(&td, nullptr, &lutTex)) ||
        FAILED(device->CreateShaderResourceView(lutTex.Get(), nullptr, &lutSrv))) {
        return false;
    }

    D3D11_SAMPLER_DESC sd = CD3D11_SAMPLER_DESC{ CD3D11_DEFAULT{} };
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    if (FAILED(device->CreateSamplerState(&sd, &lutSampler))) {
        return false;
    }
    return true;
}

bool TransformGpuContext::BindAndDraw(
    RenderTexture* renderTarget,
    Texture* origTexture,
    Texture* selectAreaTexture,
    const TransformParams& params,
    int inputOriginX,
    int inputOriginY,
    int selL,
    int selT,
    int selR,
    int selB,
    int canvasW,
    int canvasH)
{
    if (!renderTarget || !origTexture || !selectAreaTexture ||
        !origTexture->GetSizeW() || !origTexture->GetSizeH() ||
        !renderTarget->GetSizeW() || !renderTarget->GetSizeH() ||
        selR <= selL || selB <= selT || canvasW <= 0 || canvasH <= 0) {
        return false;
    }

    const int inW = static_cast<int>(origTexture->GetSizeW());
    const int inH = static_cast<int>(origTexture->GetSizeH());
    const int outW = static_cast<int>(renderTarget->GetSizeW());
    const int outH = static_cast<int>(renderTarget->GetSizeH());
    if (outW != selR - selL || outH != selB - selT) return false;
    if (selL < inputOriginX || selT < inputOriginY ||
        selR > inputOriginX + inW || selB > inputOriginY + inH) {
        return false;
    }

    auto device = D3D11Graphic::GetDevice();
    auto context = D3D11Graphic::GetContext();
    if (!device || !context) return false;
    if (deviceOwner.Get() != device) ShutDown();
    if (needInit) {
        ShutDown();
        if (!CreateContext()) return false;
        needInit = false;
        deviceOwner = device;
    }

    if (!renderTarget->GetRT() || !origTexture->GetTex() || !selectAreaTexture->GetTex()) return false;
    if (!origTexture->BelongsTo(device) || !selectAreaTexture->BelongsTo(device) || !renderTarget->BelongsTo(device)) {
        return false;
    }

    TransformUniform u{};
    std::array<float, kLutSize> lut{};
    bool lutUsed = false;
    PackTransformUniform(
        params,
        inputOriginX, inputOriginY, inW, inH,
        selL, selT, selR, selB,
        canvasW, canvasH,
        u, lut, lutUsed);

    if (lutUsed) {
        D3D11_MAPPED_SUBRESOURCE lmr{};
        if (FAILED(context->Map(lutTex.Get(), 0u, D3D11_MAP_WRITE_DISCARD, 0u, &lmr))) {
            return false;
        }
        std::memcpy(lmr.pData, lut.data(), sizeof(float) * kLutSize);
        context->Unmap(lutTex.Get(), 0u);
    }

    D3D11_MAPPED_SUBRESOURCE cmr{};
    if (FAILED(context->Map(cb.Get(), 0u, D3D11_MAP_WRITE_DISCARD, 0u, &cmr))) {
        return false;
    }
    std::memcpy(cmr.pData, &u, sizeof(u));
    context->Unmap(cb.Get(), 0u);

    ID3D11ShaderResourceView* srvs[3] = { origTexture->GetTex(), selectAreaTexture->GetTex(), lutSrv.Get() };
    ID3D11UnorderedAccessView* uav = renderTarget->GetRT();
    ID3D11SamplerState* smp = lutSampler.Get();
    ID3D11Buffer* cbuf = cb.Get();

    context->CSSetShader(cs.Get(), nullptr, 0);
    context->CSSetShaderResources(0, 3, srvs);
    context->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
    context->CSSetSamplers(0, 1, &smp);
    context->CSSetConstantBuffers(0, 1, &cbuf);

    const UINT gx = static_cast<UINT>((outW + 15) / 16);
    const UINT gy = static_cast<UINT>((outH + 15) / 16);
    context->Dispatch(gx, gy, 1);

    ID3D11ShaderResourceView* nullSrvs[3] = { nullptr, nullptr, nullptr };
    ID3D11UnorderedAccessView* nullUav = nullptr;
    context->CSSetShaderResources(0, 3, nullSrvs);
    context->CSSetUnorderedAccessViews(0, 1, &nullUav, nullptr);
    context->Flush();
    return SUCCEEDED(device->GetDeviceRemovedReason());
}

} // namespace SmoothTransform
