#include "../pch.h"
#include "D3D11Graphic.h"
#include "LensBlurContext.h"
#include "LensBlurPrepCS.h"
#include "LensBlurSumCS.h"
#include "LensBlurGatherCS.h"
#include <algorithm>
#include <cmath>
#include <cstring>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

static bool CreateDynamicCB(ID3D11Device* device, UINT byteWidth, ID3D11Buffer** out) {
    D3D11_BUFFER_DESC d{};
    d.ByteWidth = byteWidth;
    d.Usage = D3D11_USAGE_DYNAMIC;
    d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    return SUCCEEDED(device->CreateBuffer(&d, nullptr, out));
}

static void ClearComputeBindings(ID3D11DeviceContext* context) {
    ID3D11ShaderResourceView* nullSrvs[9]{};
    ID3D11UnorderedAccessView* nullUav = nullptr;
    context->CSSetShaderResources(0, 9, nullSrvs);
    context->CSSetUnorderedAccessViews(0, 1, &nullUav, nullptr);
}

bool LensBlurContext::CreateContext() {
    auto pdevice = D3D11Graphic::GetDevice();
    auto pcontext = D3D11Graphic::GetContext();
    if (!pdevice || !pcontext) return false;

    if (FAILED(pdevice->CreateComputeShader(LensBlurPrepCS, sizeof(LensBlurPrepCS), nullptr, &prepCS)) ||
        FAILED(pdevice->CreateComputeShader(LensBlurSumCS, sizeof(LensBlurSumCS), nullptr, &sumCS)) ||
        FAILED(pdevice->CreateComputeShader(LensBlurGatherCS, sizeof(LensBlurGatherCS), nullptr, &gatherCS))) {
        return false;
    }

    if (!CreateDynamicCB(pdevice, static_cast<UINT>(sizeof(LensPrepUniform)), &cbPrep) ||
        !CreateDynamicCB(pdevice, static_cast<UINT>(sizeof(LensSumUniform)), &cbSum) ||
        !CreateDynamicCB(pdevice, static_cast<UINT>(sizeof(LensGatherUniform)), &cbGather)) {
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

bool LensBlurContext::EnsurePyramidLevel(ID3D11Device* device, int level, int w, int h) {
    if (level < 0 || level >= 6 || w <= 0 || h <= 0) return false;
    if (pyramidW != w || pyramidH != h) {
        for (auto& lvl : pyramid) {
            lvl.tex.Reset();
            lvl.srv.Reset();
            lvl.uav.Reset();
        }
        pyramidW = w;
        pyramidH = h;
        pyramidBuiltLevel = -1;
        c4Built = false;
    }
    if (pyramid[level].tex && pyramid[level].srv && pyramid[level].uav) {
        return true;
    }

    D3D11_TEXTURE2D_DESC d{};
    d.Width = static_cast<UINT>(w);
    d.Height = static_cast<UINT>(h);
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;

    Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
    Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> uav;
    if (FAILED(device->CreateTexture2D(&d, nullptr, &tex)) ||
        FAILED(device->CreateShaderResourceView(tex.Get(), nullptr, &srv)) ||
        FAILED(device->CreateUnorderedAccessView(tex.Get(), nullptr, &uav))) {
        return false;
    }
    pyramid[level].tex = tex;
    pyramid[level].srv = srv;
    pyramid[level].uav = uav;
    return true;
}

bool LensBlurContext::UploadTaps(
    ID3D11Device* device,
    ID3D11DeviceContext* context,
    const std::vector<lens_kernel::TapOffset>& taps)
{
    const uint32_t count = static_cast<uint32_t>((std::max<size_t>)(1u, taps.size()));
    if (!tapBuffer || !tapSrv || tapCapacity < count) {
        tapBuffer.Reset();
        tapSrv.Reset();
        tapCapacity = 0;

        const uint32_t allocCount = (std::max)(count, 1024u);
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = allocCount * static_cast<UINT>(sizeof(lens_kernel::TapOffset));
        bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        bd.StructureByteStride = static_cast<UINT>(sizeof(lens_kernel::TapOffset));
        if (FAILED(device->CreateBuffer(&bd, nullptr, &tapBuffer))) {
            return false;
        }
        D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
        sd.Format = DXGI_FORMAT_UNKNOWN;
        sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        sd.Buffer.FirstElement = 0;
        sd.Buffer.NumElements = allocCount;
        if (FAILED(device->CreateShaderResourceView(tapBuffer.Get(), &sd, &tapSrv))) {
            tapBuffer.Reset();
            return false;
        }
        tapCapacity = allocCount;
    }

    D3D11_MAPPED_SUBRESOURCE msr{};
    if (FAILED(context->Map(tapBuffer.Get(), 0u, D3D11_MAP_WRITE_DISCARD, 0u, &msr))) {
        return false;
    }
    if (!taps.empty()) {
        std::memcpy(msr.pData, taps.data(), taps.size() * sizeof(lens_kernel::TapOffset));
    } else {
        lens_kernel::TapOffset zero{ 0, 0 };
        std::memcpy(msr.pData, &zero, sizeof(zero));
    }
    context->Unmap(tapBuffer.Get(), 0u);
    return true;
}

bool LensBlurContext::DispatchSumPass(
    ID3D11DeviceContext* context,
    int w, int h, int stepX, int stepY,
    ID3D11ShaderResourceView* srcSrv,
    ID3D11UnorderedAccessView* dstUav)
{
    LensSumUniform u{ w, h, stepX, stepY };
    D3D11_MAPPED_SUBRESOURCE msr{};
    if (FAILED(context->Map(cbSum.Get(), 0u, D3D11_MAP_WRITE_DISCARD, 0u, &msr))) {
        return false;
    }
    std::memcpy(msr.pData, &u, sizeof(u));
    context->Unmap(cbSum.Get(), 0u);

    ClearComputeBindings(context);
    ID3D11Buffer* cb = cbSum.Get();
    context->CSSetShader(sumCS.Get(), nullptr, 0);
    context->CSSetShaderResources(0, 1, &srcSrv);
    context->CSSetUnorderedAccessViews(0, 1, &dstUav, nullptr);
    context->CSSetConstantBuffers(0, 1, &cb);
    context->Dispatch(static_cast<UINT>((w + 15) / 16), static_cast<UINT>((h + 15) / 16), 1);
    ClearComputeBindings(context);
    return true;
}

bool LensBlurContext::BindAndDraw(
    RenderTexture* renderTarget,
    Texture* origTexture,
    Texture* selectAreaTexture,
    uint64_t sourceGeneration,
    int sides,
    double radius,
    double roundness,
    int angleDeg,
    double brightness,
    int inputOriginX,
    int inputOriginY,
    int outOriginX,
    int outOriginY)
{
    if (!renderTarget || !origTexture || !selectAreaTexture ||
        !origTexture->GetSizeW() || !origTexture->GetSizeH() ||
        !renderTarget->GetSizeW() || !renderTarget->GetSizeH() ||
        sides < 3 || sides > 8 ||
        !std::isfinite(radius) || radius < 0.0 || radius > 100.0 ||
        !std::isfinite(roundness) || roundness < 0.0 || roundness > 100.0 ||
        angleDeg < -180 || angleDeg > 180 ||
        !std::isfinite(brightness) || brightness < 0.0 || brightness > 100.0) {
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

    // Rebuild kernel plan and upload taps only when aperture geometry changes.
    if (!cachedKernelValid ||
        cachedSides != sides ||
        cachedRadius != radius ||
        cachedRoundness != roundness ||
        cachedAngle != angleDeg) {
        cachedPlan = lens_kernel::BuildLensKernelPlan(radius, sides, roundness, angleDeg);
        if (!UploadTaps(device, context, cachedPlan.taps)) {
            cachedKernelValid = false;
            return false;
        }
        cachedSides = sides;
        cachedRadius = radius;
        cachedRoundness = roundness;
        cachedAngle = angleDeg;
        cachedKernelValid = true;
    }

    // Determine highest pyramid level required by current aperture decomposition.
    int neededLevel = 0;
    if (cachedPlan.count16x16 > 0) neededLevel = 4;
    else if (cachedPlan.count16x4 > 0) neededLevel = 3;
    else if (cachedPlan.count4x4 > 0) neededLevel = 2;
    else if (cachedPlan.count4x1 > 0) neededLevel = 1;

    const double gamma = lens_kernel::ComputeGamma(brightness);
    const double scaleK = lens_kernel::ComputeScaleK(gamma);

    const bool sourceChanged =
        (cachedOrigSrv != origTexture->GetTex()) ||
        (cachedOrigGen != sourceGeneration) ||
        (pyramidW != inW) ||
        (pyramidH != inH) ||
        (cachedGamma != gamma);

    if (sourceChanged) {
        pyramidBuiltLevel = -1;
        c4Built = false;
    }

    // Allocate & populate only the missing pyramid levels (cached across Radius/Shape/Angle/Roundness drags!).
    for (int lvl = 0; lvl <= neededLevel; ++lvl) {
        if (!EnsurePyramidLevel(device, lvl, inW, inH)) {
            return false;
        }
    }
    const bool needC4 = (cachedPlan.count1x4 > 0);
    if (needC4 && !EnsurePyramidLevel(device, 5, inW, inH)) {
        return false;
    }

    if (pyramidBuiltLevel < 0) {
        LensPrepUniform pu{};
        pu.inputW = inW;
        pu.inputH = inH;
        pu.gamma = static_cast<float>(gamma);
        pu.scaleK = static_cast<float>(scaleK);
        D3D11_MAPPED_SUBRESOURCE msr{};
        if (FAILED(context->Map(cbPrep.Get(), 0u, D3D11_MAP_WRITE_DISCARD, 0u, &msr))) {
            return false;
        }
        std::memcpy(msr.pData, &pu, sizeof(pu));
        context->Unmap(cbPrep.Get(), 0u);

        ClearComputeBindings(context);
        ID3D11ShaderResourceView* origSrv = origTexture->GetTex();
        ID3D11UnorderedAccessView* l0Uav = pyramid[0].uav.Get();
        ID3D11Buffer* cb = cbPrep.Get();
        context->CSSetShader(prepCS.Get(), nullptr, 0);
        context->CSSetShaderResources(0, 1, &origSrv);
        context->CSSetUnorderedAccessViews(0, 1, &l0Uav, nullptr);
        context->CSSetConstantBuffers(0, 1, &cb);
        context->Dispatch(static_cast<UINT>((inW + 15) / 16), static_cast<UINT>((inH + 15) / 16), 1);
        ClearComputeBindings(context);
        pyramidBuiltLevel = 0;
    }

    if (neededLevel >= 1 && pyramidBuiltLevel < 1) {
        if (!DispatchSumPass(context, inW, inH, 1, 0, pyramid[0].srv.Get(), pyramid[1].uav.Get())) return false;
        pyramidBuiltLevel = 1;
    }
    if (neededLevel >= 2 && pyramidBuiltLevel < 2) {
        if (!DispatchSumPass(context, inW, inH, 0, 1, pyramid[1].srv.Get(), pyramid[2].uav.Get())) return false;
        pyramidBuiltLevel = 2;
    }
    if (neededLevel >= 3 && pyramidBuiltLevel < 3) {
        if (!DispatchSumPass(context, inW, inH, 4, 0, pyramid[2].srv.Get(), pyramid[3].uav.Get())) return false;
        pyramidBuiltLevel = 3;
    }
    if (neededLevel >= 4 && pyramidBuiltLevel < 4) {
        if (!DispatchSumPass(context, inW, inH, 0, 4, pyramid[3].srv.Get(), pyramid[4].uav.Get())) return false;
        pyramidBuiltLevel = 4;
    }
    if (needC4 && !c4Built) {
        if (!DispatchSumPass(context, inW, inH, 0, 1, pyramid[0].srv.Get(), pyramid[5].uav.Get())) return false;
        c4Built = true;
    }

    cachedOrigSrv = origTexture->GetTex();
    cachedOrigGen = sourceGeneration;
    cachedGamma = gamma;

    // Gather pass
    const uint32_t off16x16 = 0u;
    const uint32_t end16x16 = off16x16 + cachedPlan.count16x16;
    const uint32_t off16x4  = end16x16;
    const uint32_t end16x4  = off16x4 + cachedPlan.count16x4;
    const uint32_t off4x4   = end16x4;
    const uint32_t end4x4   = off4x4 + cachedPlan.count4x4;
    const uint32_t off4x1   = end4x4;
    const uint32_t end4x1   = off4x1 + cachedPlan.count4x1;
    const uint32_t off1x4   = end4x1;
    const uint32_t end1x4   = off1x4 + cachedPlan.count1x4;
    const uint32_t off1x1   = end1x4;
    const uint32_t end1x1   = off1x1 + cachedPlan.count1x1;

    LensGatherUniform gu{};
    gu.inputOriginX    = inputOriginX;
    gu.inputOriginY    = inputOriginY;
    gu.outOriginX      = outOriginX;
    gu.outOriginY      = outOriginY;
    gu.inputW          = inW;
    gu.inputH          = inH;
    gu.outW            = outW;
    gu.outH            = outH;
    gu.intRadius       = cachedPlan.intRadius;
    gu.totalMaskPixels = cachedPlan.totalPixels;
    gu.invGamma        = static_cast<float>(1.0 / gamma);
    gu.invScaleK       = static_cast<float>(1.0 / scaleK);
    gu.off16x16        = off16x16;
    gu.end16x16        = end16x16;
    gu.off16x4         = off16x4;
    gu.end16x4         = end16x4;
    gu.off4x4          = off4x4;
    gu.end4x4          = end4x4;
    gu.off4x1          = off4x1;
    gu.end4x1          = end4x1;
    gu.off1x4          = off1x4;
    gu.end1x4          = end1x4;
    gu.off1x1          = off1x1;
    gu.end1x1          = end1x1;
    gu.invOutW         = 1.0f / static_cast<float>(outW);
    gu.invOutH         = 1.0f / static_cast<float>(outH);

    D3D11_MAPPED_SUBRESOURCE msr{};
    if (FAILED(context->Map(cbGather.Get(), 0u, D3D11_MAP_WRITE_DISCARD, 0u, &msr))) {
        return false;
    }
    std::memcpy(msr.pData, &gu, sizeof(gu));
    context->Unmap(cbGather.Get(), 0u);

    ID3D11ShaderResourceView* srvs[9] = {
        origTexture->GetTex(),
        selectAreaTexture->GetTex(),
        pyramid[0].srv.Get(),
        pyramid[1].srv.Get(),
        pyramid[2].srv.Get(),
        pyramid[3].srv.Get(),
        pyramid[4].srv.Get(),
        pyramid[5].srv.Get(),
        tapSrv.Get()
    };
    ID3D11UnorderedAccessView* uav = renderTarget->GetRT();
    ID3D11SamplerState* smp = pSampler.Get();
    ID3D11Buffer* cb = cbGather.Get();

    context->CSSetShader(gatherCS.Get(), nullptr, 0);
    context->CSSetShaderResources(0, 9, srvs);
    context->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
    context->CSSetSamplers(0, 1, &smp);
    context->CSSetConstantBuffers(0, 1, &cb);
    context->Dispatch(static_cast<UINT>((outW + 15) / 16), static_cast<UINT>((outH + 15) / 16), 1);

    ClearComputeBindings(context);
    context->Flush();
    return SUCCEEDED(device->GetDeviceRemovedReason());
}
