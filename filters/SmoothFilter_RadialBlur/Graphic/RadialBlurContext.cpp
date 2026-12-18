#include "../pch.h"
#include "D3D11Graphic.h"
#include "RadialBlurContext.h"
#include "RadialBlurCS.h"
#include <cmath>
#include <cstring>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

bool RadialBlurContext::CreateContext() {
    auto pdevice = D3D11Graphic::GetDevice();
    auto pcontext = D3D11Graphic::GetContext();
    if (!pdevice || !pcontext) return false;

    if (FAILED(pdevice->CreateComputeShader(RadialBlurCS, sizeof(RadialBlurCS), nullptr, &radialCS))) {
        return false;
    }

    D3D11_BUFFER_DESC cbDesc{};
    cbDesc.ByteWidth = static_cast<UINT>(sizeof(RadialBlurUniform));
    cbDesc.Usage = D3D11_USAGE_DYNAMIC;
    cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(pdevice->CreateBuffer(&cbDesc, nullptr, &pUniformBuffer))) {
        return false;
    }

    D3D11_SAMPLER_DESC samplerDesc = CD3D11_SAMPLER_DESC{ CD3D11_DEFAULT{} };
    samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    samplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    if (FAILED(pdevice->CreateSamplerState(&samplerDesc, &pSampler))) {
        return false;
    }
    return true;
}

bool RadialBlurContext::BindAndDraw(
    RenderTexture* renderTarget,
    Texture* origTexture,
    Texture* selectAreaTexture,
    float amount,
    kRadialBlurDirection direction,
    kRadialBlurMethod method,
    float centerX,
    float centerY,
    int inputOriginX,
    int inputOriginY,
    int outOriginX,
    int outOriginY,
    int canvasW,
    int canvasH)
{
    if (!renderTarget || !origTexture || !selectAreaTexture ||
        !origTexture->GetSizeW() || !origTexture->GetSizeH() ||
        !renderTarget->GetSizeW() || !renderTarget->GetSizeH() ||
        !std::isfinite(amount) || amount < 0.0f || amount > 100.0f ||
        !std::isfinite(centerX) || !std::isfinite(centerY) ||
        int(direction) < 0 || int(direction) > 2 ||
        int(method) < 0 || int(method) > 1 ||
        canvasW <= 0 || canvasH <= 0) {
        return false;
    }

    const int inW = static_cast<int>(origTexture->GetSizeW());
    const int inH = static_cast<int>(origTexture->GetSizeH());
    const int outW = static_cast<int>(renderTarget->GetSizeW());
    const int outH = static_cast<int>(renderTarget->GetSizeH());
    if (outOriginX < inputOriginX || outOriginY < inputOriginY ||
        outOriginX + outW > inputOriginX + inW ||
        outOriginY + outH > inputOriginY + inH) {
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

    // Identity fast-path when amount == 0 and input/output dimensions match
    if (amount == 0.0f && outW == inW && outH == inH && outOriginX == inputOriginX && outOriginY == inputOriginY) {
        return origTexture->CopyTo(*renderTarget);
    }

    RadialBlurUniform u{};
    u.centerX = centerX;
    u.centerY = centerY;
    u.amount = amount;
    u.direction = static_cast<int32_t>(direction);
    u.method = static_cast<int32_t>(method);
    u.inputOriginX = inputOriginX;
    u.inputOriginY = inputOriginY;
    u.outOriginX = outOriginX;
    u.outOriginY = outOriginY;
    u.inputW = inW;
    u.inputH = inH;
    u.outW = outW;
    u.outH = outH;
    u.canvasW = canvasW;
    u.canvasH = canvasH;
    u.invInputW = 1.0f / static_cast<float>(inW);
    u.invInputH = 1.0f / static_cast<float>(inH);
    u.invOutW = 1.0f / static_cast<float>(outW);
    u.invOutH = 1.0f / static_cast<float>(outH);
    u.pad0 = 0.0f;

    D3D11_MAPPED_SUBRESOURCE msr{};
    if (FAILED(context->Map(pUniformBuffer.Get(), 0u, D3D11_MAP_WRITE_DISCARD, 0u, &msr))) {
        return false;
    }
    std::memcpy(msr.pData, &u, sizeof(u));
    context->Unmap(pUniformBuffer.Get(), 0u);

    ID3D11ShaderResourceView* srvs[2] = { origTexture->GetTex(), selectAreaTexture->GetTex() };
    ID3D11UnorderedAccessView* uav = renderTarget->GetRT();
    ID3D11SamplerState* smp = pSampler.Get();
    ID3D11Buffer* cb = pUniformBuffer.Get();

    context->CSSetShader(radialCS.Get(), nullptr, 0);
    context->CSSetShaderResources(0, 2, srvs);
    context->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
    context->CSSetSamplers(0, 1, &smp);
    context->CSSetConstantBuffers(0, 1, &cb);

    const UINT gx = static_cast<UINT>((outW + 15) / 16);
    const UINT gy = static_cast<UINT>((outH + 15) / 16);
    context->Dispatch(gx, gy, 1);

    ID3D11ShaderResourceView* nullSrvs[2] = { nullptr, nullptr };
    ID3D11UnorderedAccessView* nullUav = nullptr;
    context->CSSetShaderResources(0, 2, nullSrvs);
    context->CSSetUnorderedAccessViews(0, 1, &nullUav, nullptr);
    context->Flush();
    return SUCCEEDED(device->GetDeviceRemovedReason());
}
