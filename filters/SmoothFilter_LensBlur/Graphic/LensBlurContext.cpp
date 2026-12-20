#include "../pch.h"
#include "D3D11Graphic.h"
#include "LensBlurContext.h"
#include "LensBlurPrepCS.h"
#include "LensBlurSumCS.h"
#include "LensBlurGatherCS.h"
#include "LensBlurDownsampleCS.h"
#include "LensBlurUpsampleCS.h"
#include <algorithm>
#include <chrono>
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
        FAILED(pdevice->CreateComputeShader(LensBlurGatherCS, sizeof(LensBlurGatherCS), nullptr, &gatherCS)) ||
        FAILED(pdevice->CreateComputeShader(LensBlurDownsampleCS, sizeof(LensBlurDownsampleCS), nullptr, &downsampleCS)) ||
        FAILED(pdevice->CreateComputeShader(LensBlurUpsampleCS, sizeof(LensBlurUpsampleCS), nullptr, &upsampleCS))) {
        return false;
    }

    if (!CreateDynamicCB(pdevice, static_cast<UINT>(sizeof(LensPrepUniform)), &cbPrep) ||
        !CreateDynamicCB(pdevice, static_cast<UINT>(sizeof(LensSumUniform)), &cbSum) ||
        !CreateDynamicCB(pdevice, static_cast<UINT>(sizeof(LensGatherUniform)), &cbGather) ||
        !CreateDynamicCB(pdevice, static_cast<UINT>(sizeof(LensDownsampleUniform)), &cbDownsample) ||
        !CreateDynamicCB(pdevice, static_cast<UINT>(sizeof(LensUpsampleUniform)), &cbUpsample)) {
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

    // 1x1 opaque white texture used as full-selection mask during low-res preview gather
    const uint32_t whitePx = 0xFFFFFFFFu;
    D3D11_TEXTURE2D_DESC wd{};
    wd.Width = 1;
    wd.Height = 1;
    wd.MipLevels = 1;
    wd.ArraySize = 1;
    wd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    wd.SampleDesc.Count = 1;
    wd.Usage = D3D11_USAGE_IMMUTABLE;
    wd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA winit{ &whitePx, 4u, 0u };
    if (FAILED(pdevice->CreateTexture2D(&wd, &winit, &white1x1Tex)) ||
        FAILED(pdevice->CreateShaderResourceView(white1x1Tex.Get(), nullptr, &white1x1Srv))) {
        return false;
    }

    // Optional GPU timestamp queries for P01 GPU/wait/readback timing breakdown
    D3D11_QUERY_DESC qd{};
    qd.Query = D3D11_QUERY_TIMESTAMP_DISJOINT;
    (void)pdevice->CreateQuery(&qd, &qDisjoint);
    qd.Query = D3D11_QUERY_TIMESTAMP;
    (void)pdevice->CreateQuery(&qd, &qTsStart);
    (void)pdevice->CreateQuery(&qd, &qTsPrep);
    (void)pdevice->CreateQuery(&qd, &qTsGather);
    (void)pdevice->CreateQuery(&qd, &qTsEnd);
    return true;
}

bool LensBlurContext::EnsureRgba8Surface(ID3D11Device* device, PyramidLevel& slot, int w, int h) {
    if (w <= 0 || h <= 0 || !device) return false;
    if (slot.tex && slot.srv && slot.uav && slot.w == w && slot.h == h) {
        return true;
    }
    slot.Reset();
    D3D11_TEXTURE2D_DESC d{};
    d.Width = static_cast<UINT>(w);
    d.Height = static_cast<UINT>(h);
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    if (FAILED(device->CreateTexture2D(&d, nullptr, &slot.tex)) ||
        FAILED(device->CreateShaderResourceView(slot.tex.Get(), nullptr, &slot.srv)) ||
        FAILED(device->CreateUnorderedAccessView(slot.tex.Get(), nullptr, &slot.uav))) {
        slot.Reset();
        return false;
    }
    slot.w = w;
    slot.h = h;
    return true;
}

bool LensBlurContext::EnsurePyramidLevelIn(
    ID3D11Device* device,
    std::array<PyramidLevel, 6>& pyr,
    int& pyrW, int& pyrH, int& builtLvl, bool& c4Flag,
    int level, int w, int h)
{
    if (level < 0 || level >= 6 || w <= 0 || h <= 0) return false;
    if (pyrW != w || pyrH != h) {
        for (auto& lvl : pyr) lvl.Reset();
        pyrW = w;
        pyrH = h;
        builtLvl = -1;
        c4Flag = false;
    }
    if (pyr[level].tex && pyr[level].srv && pyr[level].uav) {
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
    pyr[level].tex = tex;
    pyr[level].srv = srv;
    pyr[level].uav = uav;
    pyr[level].w = w;
    pyr[level].h = h;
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

bool LensBlurContext::BuildPyramidIfNeeded(
    ID3D11Device* device,
    ID3D11DeviceContext* context,
    ID3D11ShaderResourceView* srcSrv,
    int w, int h,
    double gamma, double scaleK,
    const lens_kernel::LensKernelPlan& plan,
    std::array<PyramidLevel, 6>& pyr,
    int& pyrW, int& pyrH, int& builtLvl, bool& c4Flag)
{
    int neededLevel = 0;
    if (plan.count16x16 > 0) neededLevel = 4;
    else if (plan.count16x4 > 0) neededLevel = 3;
    else if (plan.count4x4 > 0) neededLevel = 2;
    else if (plan.count4x1 > 0) neededLevel = 1;

    for (int lvl = 0; lvl <= neededLevel; ++lvl) {
        if (!EnsurePyramidLevelIn(device, pyr, pyrW, pyrH, builtLvl, c4Flag, lvl, w, h)) {
            return false;
        }
    }
    const bool needC4 = (plan.count1x4 > 0);
    if (needC4 && !EnsurePyramidLevelIn(device, pyr, pyrW, pyrH, builtLvl, c4Flag, 5, w, h)) {
        return false;
    }

    if (builtLvl < 0) {
        LensPrepUniform pu{};
        pu.inputW = w;
        pu.inputH = h;
        pu.gamma = static_cast<float>(gamma);
        pu.scaleK = static_cast<float>(scaleK);
        D3D11_MAPPED_SUBRESOURCE msr{};
        if (FAILED(context->Map(cbPrep.Get(), 0u, D3D11_MAP_WRITE_DISCARD, 0u, &msr))) {
            return false;
        }
        std::memcpy(msr.pData, &pu, sizeof(pu));
        context->Unmap(cbPrep.Get(), 0u);

        ClearComputeBindings(context);
        ID3D11UnorderedAccessView* l0Uav = pyr[0].uav.Get();
        ID3D11Buffer* cb = cbPrep.Get();
        context->CSSetShader(prepCS.Get(), nullptr, 0);
        context->CSSetShaderResources(0, 1, &srcSrv);
        context->CSSetUnorderedAccessViews(0, 1, &l0Uav, nullptr);
        context->CSSetConstantBuffers(0, 1, &cb);
        context->Dispatch(static_cast<UINT>((w + 15) / 16), static_cast<UINT>((h + 15) / 16), 1);
        ClearComputeBindings(context);
        builtLvl = 0;
    }

    if (neededLevel >= 1 && builtLvl < 1) {
        if (!DispatchSumPass(context, w, h, 1, 0, pyr[0].srv.Get(), pyr[1].uav.Get())) return false;
        builtLvl = 1;
    }
    if (neededLevel >= 2 && builtLvl < 2) {
        if (!DispatchSumPass(context, w, h, 0, 1, pyr[1].srv.Get(), pyr[2].uav.Get())) return false;
        builtLvl = 2;
    }
    if (neededLevel >= 3 && builtLvl < 3) {
        if (!DispatchSumPass(context, w, h, 4, 0, pyr[2].srv.Get(), pyr[3].uav.Get())) return false;
        builtLvl = 3;
    }
    if (neededLevel >= 4 && builtLvl < 4) {
        if (!DispatchSumPass(context, w, h, 0, 4, pyr[3].srv.Get(), pyr[4].uav.Get())) return false;
        builtLvl = 4;
    }
    if (needC4 && !c4Flag) {
        if (!DispatchSumPass(context, w, h, 0, 1, pyr[0].srv.Get(), pyr[5].uav.Get())) return false;
        c4Flag = true;
    }
    return true;
}

bool LensBlurContext::DispatchGatherPass(
    ID3D11DeviceContext* context,
    ID3D11ShaderResourceView* origSrv,
    ID3D11ShaderResourceView* selSrv,
    ID3D11UnorderedAccessView* dstUav,
    const std::array<PyramidLevel, 6>& pyr,
    const lens_kernel::LensKernelPlan& plan,
    double gamma, double scaleK,
    int inputOriginX, int inputOriginY, int inW, int inH,
    int outOriginX, int outOriginY, int outW, int outH)
{
    const uint32_t off16x16 = 0u;
    const uint32_t end16x16 = off16x16 + plan.count16x16;
    const uint32_t off16x4  = end16x16;
    const uint32_t end16x4  = off16x4 + plan.count16x4;
    const uint32_t off4x4   = end16x4;
    const uint32_t end4x4   = off4x4 + plan.count4x4;
    const uint32_t off4x1   = end4x4;
    const uint32_t end4x1   = off4x1 + plan.count4x1;
    const uint32_t off1x4   = end4x1;
    const uint32_t end1x4   = off1x4 + plan.count1x4;
    const uint32_t off1x1   = end1x4;
    const uint32_t end1x1   = off1x1 + plan.count1x1;

    LensGatherUniform gu{};
    gu.inputOriginX    = inputOriginX;
    gu.inputOriginY    = inputOriginY;
    gu.outOriginX      = outOriginX;
    gu.outOriginY      = outOriginY;
    gu.inputW          = inW;
    gu.inputH          = inH;
    gu.outW            = outW;
    gu.outH            = outH;
    gu.intRadius       = plan.intRadius;
    gu.totalMaskPixels = plan.totalPixels;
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
        origSrv,
        selSrv,
        pyr[0].srv.Get(),
        pyr[1].srv.Get(),
        pyr[2].srv.Get(),
        pyr[3].srv.Get(),
        pyr[4].srv.Get(),
        pyr[5].srv.Get(),
        tapSrv.Get()
    };
    ID3D11SamplerState* smp = pSampler.Get();
    ID3D11Buffer* cb = cbGather.Get();

    context->CSSetShader(gatherCS.Get(), nullptr, 0);
    context->CSSetShaderResources(0, 9, srvs);
    context->CSSetUnorderedAccessViews(0, 1, &dstUav, nullptr);
    context->CSSetSamplers(0, 1, &smp);
    context->CSSetConstantBuffers(0, 1, &cb);
    context->Dispatch(static_cast<UINT>((outW + 15) / 16), static_cast<UINT>((outH + 15) / 16), 1);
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
    int outOriginY,
    LensRenderQuality quality,
    LensBlurFrameTiming* outTiming)
{
    const auto cpuT0 = std::chrono::steady_clock::now();
    if (outTiming) *outTiming = {};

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

    const int scale = ComputeAdaptivePreviewScale(outW, outH, radius, quality);
    const bool usePreview = (scale > 1);
    const double gamma = lens_kernel::ComputeGamma(brightness);
    const double scaleK = lens_kernel::ComputeScaleK(gamma);

    const bool doTimestamps = (outTiming != nullptr && qDisjoint && qTsStart && qTsPrep && qTsGather && qTsEnd);
    if (doTimestamps) {
        context->Begin(qDisjoint.Get());
        context->End(qTsStart.Get());
    }

    if (!usePreview) {
        // Full-resolution exact aperture path (<= 1 LSB vs CPU reference)
        if (!cachedKernelValid ||
            cachedSides != sides ||
            cachedRadius != radius ||
            cachedRoundness != roundness ||
            cachedAngle != angleDeg) {
            cachedPlan = lens_kernel::BuildLensKernelPlan(radius, sides, roundness, angleDeg);
            cachedSides = sides;
            cachedRadius = radius;
            cachedRoundness = roundness;
            cachedAngle = angleDeg;
            cachedKernelValid = true;
        }
        if (!UploadTaps(device, context, cachedPlan.taps)) {
            return false;
        }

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

        if (!BuildPyramidIfNeeded(device, context, origTexture->GetTex(), inW, inH,
                                  gamma, scaleK, cachedPlan,
                                  pyramid, pyramidW, pyramidH, pyramidBuiltLevel, c4Built)) {
            return false;
        }
        cachedOrigSrv = origTexture->GetTex();
        cachedOrigGen = sourceGeneration;
        cachedGamma = gamma;

        if (doTimestamps) context->End(qTsPrep.Get());

        if (!DispatchGatherPass(context,
                                origTexture->GetTex(),
                                selectAreaTexture->GetTex(),
                                renderTarget->GetRT(),
                                pyramid, cachedPlan, gamma, scaleK,
                                inputOriginX, inputOriginY, inW, inH,
                                outOriginX, outOriginY, outW, outH)) {
            return false;
        }

        if (doTimestamps) {
            context->End(qTsGather.Get());
            context->End(qTsEnd.Get());
            context->End(qDisjoint.Get());
        }
    } else {
        // P01 Interactive Preview path: cached 1/scale downsample + scaled aperture gather + full-res composite upsample!
        const int pInW = (std::max)(1, (inW + scale - 1) / scale);
        const int pInH = (std::max)(1, (inH + scale - 1) / scale);
        const int relX = outOriginX - inputOriginX;
        const int relY = outOriginY - inputOriginY;
        const int pSubX = relX / scale;
        const int pSubY = relY / scale;
        const int pSubEndX = (std::min)(pInW, (relX + outW + scale - 1) / scale + 1);
        const int pSubEndY = (std::min)(pInH, (relY + outH + scale - 1) / scale + 1);
        const int pOutW = (std::max)(1, pSubEndX - pSubX);
        const int pOutH = (std::max)(1, pSubEndY - pSubY);

        const bool downSrcChanged =
            (previewOrigSrv != origTexture->GetTex()) ||
            (previewOrigGen != sourceGeneration) ||
            (previewScaleCached != scale) ||
            (previewInW != pInW) ||
            (previewInH != pInH) ||
            !previewOrig.tex;

        if (downSrcChanged) {
            if (!EnsureRgba8Surface(device, previewOrig, pInW, pInH)) return false;
            LensDownsampleUniform du{ inW, inH, pInW, pInH, scale, 0, 0, 0 };
            D3D11_MAPPED_SUBRESOURCE msr{};
            if (FAILED(context->Map(cbDownsample.Get(), 0u, D3D11_MAP_WRITE_DISCARD, 0u, &msr))) return false;
            std::memcpy(msr.pData, &du, sizeof(du));
            context->Unmap(cbDownsample.Get(), 0u);

            ClearComputeBindings(context);
            ID3D11ShaderResourceView* s0 = origTexture->GetTex();
            ID3D11UnorderedAccessView* u0 = previewOrig.uav.Get();
            ID3D11Buffer* cb = cbDownsample.Get();
            context->CSSetShader(downsampleCS.Get(), nullptr, 0);
            context->CSSetShaderResources(0, 1, &s0);
            context->CSSetUnorderedAccessViews(0, 1, &u0, nullptr);
            context->CSSetConstantBuffers(0, 1, &cb);
            context->Dispatch(static_cast<UINT>((pInW + 15) / 16), static_cast<UINT>((pInH + 15) / 16), 1);
            ClearComputeBindings(context);

            previewOrigSrv = origTexture->GetTex();
            previewOrigGen = sourceGeneration;
            previewScaleCached = scale;
            previewInW = pInW;
            previewInH = pInH;
            previewBuiltLevel = -1;
            previewC4Built = false;
        }

        if (!EnsureRgba8Surface(device, previewRt, pOutW, pOutH)) return false;

        const double scaledRadius = (std::max)(1.0, radius / static_cast<double>(scale));
        if (!previewKernelValid ||
            previewSides != sides ||
            previewRadius != scaledRadius ||
            previewRoundness != roundness ||
            previewAngle != angleDeg) {
            previewPlan = lens_kernel::BuildLensKernelPlan(scaledRadius, sides, roundness, angleDeg);
            previewSides = sides;
            previewRadius = scaledRadius;
            previewRoundness = roundness;
            previewAngle = angleDeg;
            previewKernelValid = true;
        }
        if (!UploadTaps(device, context, previewPlan.taps)) {
            return false;
        }

        if (previewPyrW != pInW || previewPyrH != pInH || previewGamma != gamma) {
            previewBuiltLevel = -1;
            previewC4Built = false;
        }
        if (!BuildPyramidIfNeeded(device, context, previewOrig.srv.Get(), pInW, pInH,
                                  gamma, scaleK, previewPlan,
                                  previewPyramid, previewPyrW, previewPyrH, previewBuiltLevel, previewC4Built)) {
            return false;
        }
        previewGamma = gamma;

        if (doTimestamps) context->End(qTsPrep.Get());

        if (!DispatchGatherPass(context,
                                previewOrig.srv.Get(),
                                white1x1Srv.Get(),
                                previewRt.uav.Get(),
                                previewPyramid, previewPlan, gamma, scaleK,
                                0, 0, pInW, pInH,
                                pSubX, pSubY, pOutW, pOutH)) {
            return false;
        }

        if (doTimestamps) context->End(qTsGather.Get());

        // Bilinearly upsample previewRt & composite with full-res origTex + selectAreaTex
        LensUpsampleUniform uu{};
        uu.outW = outW;
        uu.outH = outH;
        uu.srcOffsetX = relX;
        uu.srcOffsetY = relY;
        uu.invOutW = 1.0f / static_cast<float>(outW);
        uu.invOutH = 1.0f / static_cast<float>(outH);
        const float invScale = 1.0f / static_cast<float>(scale);
        uu.uvScaleX = invScale / static_cast<float>(pOutW);
        uu.uvScaleY = invScale / static_cast<float>(pOutH);
        uu.uvBiasX  = (static_cast<float>(relX) * invScale - static_cast<float>(pSubX)) / static_cast<float>(pOutW);
        uu.uvBiasY  = (static_cast<float>(relY) * invScale - static_cast<float>(pSubY)) / static_cast<float>(pOutH);

        D3D11_MAPPED_SUBRESOURCE msr{};
        if (FAILED(context->Map(cbUpsample.Get(), 0u, D3D11_MAP_WRITE_DISCARD, 0u, &msr))) return false;
        std::memcpy(msr.pData, &uu, sizeof(uu));
        context->Unmap(cbUpsample.Get(), 0u);

        ClearComputeBindings(context);
        ID3D11ShaderResourceView* usrvs[3] = {
            origTexture->GetTex(),
            selectAreaTexture->GetTex(),
            previewRt.srv.Get()
        };
        ID3D11UnorderedAccessView* u0 = renderTarget->GetRT();
        ID3D11SamplerState* smp = pSampler.Get();
        ID3D11Buffer* cb = cbUpsample.Get();
        context->CSSetShader(upsampleCS.Get(), nullptr, 0);
        context->CSSetShaderResources(0, 3, usrvs);
        context->CSSetUnorderedAccessViews(0, 1, &u0, nullptr);
        context->CSSetSamplers(0, 1, &smp);
        context->CSSetConstantBuffers(0, 1, &cb);
        context->Dispatch(static_cast<UINT>((outW + 15) / 16), static_cast<UINT>((outH + 15) / 16), 1);
        ClearComputeBindings(context);

        if (doTimestamps) {
            context->End(qTsEnd.Get());
            context->End(qDisjoint.Get());
        }
    }

    context->Flush();
    const auto cpuT1 = std::chrono::steady_clock::now();

    if (outTiming) {
        outTiming->cpuSubmitMs = std::chrono::duration<double, std::milli>(cpuT1 - cpuT0).count();
        outTiming->previewScale = scale;
        outTiming->usedPreviewPath = usePreview;
    }

    return SUCCEEDED(device->GetDeviceRemovedReason());
}

bool LensBlurContext::ResolveLastGpuTiming(LensBlurFrameTiming& outTiming) {
    auto context = D3D11Graphic::GetContext();
    if (!context || !qDisjoint || !qTsStart || !qTsPrep || !qTsGather || !qTsEnd) {
        return false;
    }
    auto waitQuery = [context](ID3D11Query* q, void* dst, UINT sz) -> bool {
        const auto waitStart = std::chrono::steady_clock::now();
        const auto deadline = waitStart + std::chrono::milliseconds(5000);
        for (;;) {
            const HRESULT qhr = context->GetData(q, dst, sz, 0);
            if (qhr == S_OK) return true;
            if (qhr != S_FALSE) return false;
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline) return false;
            const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - waitStart).count();
            if (elapsedMs < 2) {
                YieldProcessor();
            } else if (elapsedMs < 50) {
                Sleep(0);
            } else {
                Sleep(1);
            }
        }
    };
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disj{};
    UINT64 t0 = 0, tPrep = 0, tGather = 0, tEnd = 0;
    if (waitQuery(qDisjoint.Get(), &disj, sizeof(disj)) &&
        !disj.Disjoint && disj.Frequency > 0 &&
        waitQuery(qTsStart.Get(), &t0, sizeof(t0)) &&
        waitQuery(qTsPrep.Get(), &tPrep, sizeof(tPrep)) &&
        waitQuery(qTsGather.Get(), &tGather, sizeof(tGather)) &&
        waitQuery(qTsEnd.Get(), &tEnd, sizeof(tEnd))) {
        const double toMs = 1000.0 / static_cast<double>(disj.Frequency);
        outTiming.prepMs = (tPrep >= t0) ? static_cast<double>(tPrep - t0) * toMs : 0.0;
        outTiming.gatherMs = (tGather >= tPrep) ? static_cast<double>(tGather - tPrep) * toMs : 0.0;
        outTiming.upsampleMs = (tEnd >= tGather) ? static_cast<double>(tEnd - tGather) * toMs : 0.0;
        outTiming.totalGpuMs = (tEnd >= t0) ? static_cast<double>(tEnd - t0) * toMs : 0.0;
        outTiming.gpuTimestampValid = true;
        return true;
    }
    return false;
}
