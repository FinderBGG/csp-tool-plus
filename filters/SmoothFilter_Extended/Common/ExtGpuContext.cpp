#include "pch.h"
#include "D3D11Graphic.h"
#include "ExtGpuContext.h"
#include "ExtCS_BlurBox.h"
#include "ExtCS_Sharpen.h"
#include "ExtCS_UsmBlurH.h"
#include "ExtCS_UsmBlurV.h"
#include "ExtCS_MlaaDetect.h"
#include "ExtCS_MlaaBlendH.h"
#include "ExtCS_MlaaBlendV.h"
#include "ExtCS_PerlinNoise.h"
#include "ExtCS_MosaicPassH.h"
#include "ExtCS_MosaicPassV.h"
#include "ExtCS_MosaicApply.h"
#include "ExtCS_AddNoise.h"
#include "ExtCS_ChromaticAberration.h"
#include "ExtCS_RetroFilm.h"
#include "ExtCS_NormalMap.h"
#include "ExtCS_GaussBlurH.h"
#include "ExtCS_GaussBlurV.h"
#include "ExtCS_MotionBlur.h"
#ifdef SMOOTHEXT_ENABLE_BATCH2
#include "ExtCS_LineWidth.h"
#include "ExtCS_LineWidthThin.h"
#include "ExtCS_DustMask.h"
#include "ExtCS_DustCclStep.h"
#include "ExtCS_DustBBoxAccum.h"
#include "ExtCS_DustApply.h"
#include "ExtCS_PencilEdge.h"
#include "ExtCS_PencilHatch.h"
#include "ExtCS_ArtTensor.h"
#include "ExtCS_ArtBlurH.h"
#include "ExtCS_ArtBlurV.h"
#include "ExtCS_ArtBilateral.h"
#include "ExtCS_ArtFDoGPerp.h"
#include "ExtCS_ArtFDoGTang.h"
#include "ExtCS_ArtComposite.h"
#endif
#include <algorithm>
#include <cmath>
#include <cstring>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

namespace SmoothExt {

namespace {

constexpr double kPi = 3.14159265358979323846;

void ClearBindings(ID3D11DeviceContext* ctx) {
    ID3D11ShaderResourceView* nullSrvs[5] = {};
    ID3D11UnorderedAccessView* nullUavs[2] = {};
    ctx->CSSetShaderResources(0, 5, nullSrvs);
    ctx->CSSetUnorderedAccessViews(0, 2, nullUavs, nullptr);
}

float ComputeMaxCornerDist(int selL, int selT, int selR, int selB, float cx, float cy) {
    const float dxL = static_cast<float>(selL) - cx;
    const float dxR = static_cast<float>(selR - 1) - cx;
    const float dyT = static_cast<float>(selT) - cy;
    const float dyB = static_cast<float>(selB - 1) - cy;
    const float d0 = std::hypot(dxL, dyT);
    const float d1 = std::hypot(dxR, dyT);
    const float d2 = std::hypot(dxL, dyB);
    const float d3 = std::hypot(dxR, dyB);
    return (std::max)((std::max)(d0, d1), (std::max)(d2, d3));
}

} // namespace

void ExtGpuContext::ReleaseShaders() {
    csBlurBox.Reset();
    csSharpen.Reset();
    csUsmBlurH.Reset();
    csUsmBlurV.Reset();
    csMlaaDetect.Reset();
    csMlaaBlendH.Reset();
    csMlaaBlendV.Reset();
    csPerlinNoise.Reset();
    csMosaicPassH.Reset();
    csMosaicPassV.Reset();
    csMosaicApply.Reset();
    csAddNoise.Reset();
    csChromaticAberration.Reset();
    csRetroFilm.Reset();
    csNormalMap.Reset();
    csGaussBlurH.Reset();
    csGaussBlurV.Reset();
    csMotionBlur.Reset();
    csLineWidth.Reset();
    csLineWidthThin.Reset();
    csDustMask.Reset();
    csDustCclStep.Reset();
    csDustBBoxAccum.Reset();
    csDustApply.Reset();
    csPencilEdge.Reset();
    csPencilHatch.Reset();
    csArtTensor.Reset();
    csArtBlurH.Reset();
    csArtBlurV.Reset();
    csArtBilateral.Reset();
    csArtFDoGPerp.Reset();
    csArtFDoGTang.Reset();
    csArtComposite.Reset();
}

void ExtGpuContext::ReleaseScratch() {
    scratchF0.Reset();
    scratchF1.Reset();
    scratchF2.Reset();
    scratchF3.Reset();
    scratchU0.Reset();
    scratchU1.Reset();
    dustBBoxBuf.Reset();
    dustBBoxSrv.Reset();
    dustBBoxUav.Reset();
    dustBBoxCapacity = 0;
}

bool ExtGpuContext::CreateContext() {
    auto device = D3D11Graphic::GetDevice();
    auto context = D3D11Graphic::GetContext();
    if (!device || !context) return false;

    auto mk = [&](const void* bytes, size_t len, Microsoft::WRL::ComPtr<ID3D11ComputeShader>& out) {
        return SUCCEEDED(device->CreateComputeShader(bytes, len, nullptr, &out));
    };

    if (!mk(ExtCS_BlurBox, sizeof(ExtCS_BlurBox), csBlurBox)) return false;
    if (!mk(ExtCS_Sharpen, sizeof(ExtCS_Sharpen), csSharpen)) return false;
    if (!mk(ExtCS_UsmBlurH, sizeof(ExtCS_UsmBlurH), csUsmBlurH)) return false;
    if (!mk(ExtCS_UsmBlurV, sizeof(ExtCS_UsmBlurV), csUsmBlurV)) return false;
    if (!mk(ExtCS_MlaaDetect, sizeof(ExtCS_MlaaDetect), csMlaaDetect)) return false;
    if (!mk(ExtCS_MlaaBlendH, sizeof(ExtCS_MlaaBlendH), csMlaaBlendH)) return false;
    if (!mk(ExtCS_MlaaBlendV, sizeof(ExtCS_MlaaBlendV), csMlaaBlendV)) return false;
    if (!mk(ExtCS_PerlinNoise, sizeof(ExtCS_PerlinNoise), csPerlinNoise)) return false;
    if (!mk(ExtCS_MosaicPassH, sizeof(ExtCS_MosaicPassH), csMosaicPassH)) return false;
    if (!mk(ExtCS_MosaicPassV, sizeof(ExtCS_MosaicPassV), csMosaicPassV)) return false;
    if (!mk(ExtCS_MosaicApply, sizeof(ExtCS_MosaicApply), csMosaicApply)) return false;
    if (!mk(ExtCS_AddNoise, sizeof(ExtCS_AddNoise), csAddNoise)) return false;
    if (!mk(ExtCS_ChromaticAberration, sizeof(ExtCS_ChromaticAberration), csChromaticAberration)) return false;
    if (!mk(ExtCS_RetroFilm, sizeof(ExtCS_RetroFilm), csRetroFilm)) return false;
    if (!mk(ExtCS_NormalMap, sizeof(ExtCS_NormalMap), csNormalMap)) return false;
    if (!mk(ExtCS_GaussBlurH, sizeof(ExtCS_GaussBlurH), csGaussBlurH)) return false;
    if (!mk(ExtCS_GaussBlurV, sizeof(ExtCS_GaussBlurV), csGaussBlurV)) return false;
    if (!mk(ExtCS_MotionBlur, sizeof(ExtCS_MotionBlur), csMotionBlur)) return false;

#ifdef SMOOTHEXT_ENABLE_BATCH2
    if (!mk(ExtCS_LineWidth, sizeof(ExtCS_LineWidth), csLineWidth)) return false;
    if (!mk(ExtCS_LineWidthThin, sizeof(ExtCS_LineWidthThin), csLineWidthThin)) return false;
    if (!mk(ExtCS_DustMask, sizeof(ExtCS_DustMask), csDustMask)) return false;
    if (!mk(ExtCS_DustCclStep, sizeof(ExtCS_DustCclStep), csDustCclStep)) return false;
    if (!mk(ExtCS_DustBBoxAccum, sizeof(ExtCS_DustBBoxAccum), csDustBBoxAccum)) return false;
    if (!mk(ExtCS_DustApply, sizeof(ExtCS_DustApply), csDustApply)) return false;
    if (!mk(ExtCS_PencilEdge, sizeof(ExtCS_PencilEdge), csPencilEdge)) return false;
    if (!mk(ExtCS_PencilHatch, sizeof(ExtCS_PencilHatch), csPencilHatch)) return false;
    if (!mk(ExtCS_ArtTensor, sizeof(ExtCS_ArtTensor), csArtTensor)) return false;
    if (!mk(ExtCS_ArtBlurH, sizeof(ExtCS_ArtBlurH), csArtBlurH)) return false;
    if (!mk(ExtCS_ArtBlurV, sizeof(ExtCS_ArtBlurV), csArtBlurV)) return false;
    if (!mk(ExtCS_ArtBilateral, sizeof(ExtCS_ArtBilateral), csArtBilateral)) return false;
    if (!mk(ExtCS_ArtFDoGPerp, sizeof(ExtCS_ArtFDoGPerp), csArtFDoGPerp)) return false;
    if (!mk(ExtCS_ArtFDoGTang, sizeof(ExtCS_ArtFDoGTang), csArtFDoGTang)) return false;
    if (!mk(ExtCS_ArtComposite, sizeof(ExtCS_ArtComposite), csArtComposite)) return false;
#endif

    D3D11_BUFFER_DESC cbDesc{};
    cbDesc.ByteWidth = static_cast<UINT>(sizeof(ExtUniform));
    cbDesc.Usage = D3D11_USAGE_DYNAMIC;
    cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(device->CreateBuffer(&cbDesc, nullptr, &cb))) return false;

    D3D11_SAMPLER_DESC sd = CD3D11_SAMPLER_DESC{ CD3D11_DEFAULT{} };
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    if (FAILED(device->CreateSamplerState(&sd, &linearSampler))) return false;

    return true;
}

bool ExtGpuContext::UploadUniform(ID3D11DeviceContext* ctx, const ExtUniform& u) {
    D3D11_MAPPED_SUBRESOURCE cmr{};
    if (FAILED(ctx->Map(cb.Get(), 0u, D3D11_MAP_WRITE_DISCARD, 0u, &cmr))) return false;
    std::memcpy(cmr.pData, &u, sizeof(u));
    ctx->Unmap(cb.Get(), 0u);
    ID3D11Buffer* cbuf = cb.Get();
    ctx->CSSetConstantBuffers(0, 1, &cbuf);
    return true;
}

bool ExtGpuContext::EnsureFloatScratch(RenderTexture& rt, unsigned w, unsigned h) {
    return rt.EnsureSize(w, h);
}

bool ExtGpuContext::EnsureUIntScratch(RenderTexture& rt, unsigned w, unsigned h) {
    return rt.EnsureSize(w, h);
}

bool ExtGpuContext::EnsureDustBBoxBuffers(ID3D11Device* device, unsigned count) {
    if (dustBBoxBuf && dustBBoxSrv && dustBBoxUav && dustBBoxCapacity >= count) return true;
    dustBBoxBuf.Reset();
    dustBBoxSrv.Reset();
    dustBBoxUav.Reset();
    dustBBoxCapacity = 0;

    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = count * 16u; // uint4 (minX, minY, maxX, maxY) per pixel label
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    bd.StructureByteStride = 16u;
    if (FAILED(device->CreateBuffer(&bd, nullptr, &dustBBoxBuf))) return false;

    D3D11_SHADER_RESOURCE_VIEW_DESC srvd{};
    srvd.Format = DXGI_FORMAT_UNKNOWN;
    srvd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    srvd.Buffer.FirstElement = 0;
    srvd.Buffer.NumElements = count;
    if (FAILED(device->CreateShaderResourceView(dustBBoxBuf.Get(), &srvd, &dustBBoxSrv))) return false;

    D3D11_UNORDERED_ACCESS_VIEW_DESC uavd{};
    uavd.Format = DXGI_FORMAT_UNKNOWN;
    uavd.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    uavd.Buffer.FirstElement = 0;
    uavd.Buffer.NumElements = count;
    if (FAILED(device->CreateUnorderedAccessView(dustBBoxBuf.Get(), &uavd, &dustBBoxUav))) return false;

    dustBBoxCapacity = count;
    return true;
}

bool ExtGpuContext::BindAndDraw(
    RenderTexture* renderTarget,
    Texture* origTexture,
    Texture* selectAreaTexture,
    const ExtParams& params,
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
    auto ctx = D3D11Graphic::GetContext();
    if (!device || !ctx) return false;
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

    ExtUniform u{};
    u.inOriginX = inputOriginX;
    u.inOriginY = inputOriginY;
    u.inW = inW;
    u.inH = inH;
    u.selL = selL;
    u.selT = selT;
    u.selR = selR;
    u.selB = selB;
    u.outW = outW;
    u.outH = outH;
    u.canvasW = canvasW;
    u.canvasH = canvasH;
    u.hasSelection = params.hasSelection ? 1 : 0;
    u.alphaLocked = params.alphaLocked ? 1 : 0;
    u.u0 = params.noiseSeed;
    u.u1 = params.drawColorRGBA;

    auto dispatch = [&](ID3D11ComputeShader* cs, int dw, int dh,
                        ID3D11ShaderResourceView* s0,
                        ID3D11ShaderResourceView* s1,
                        ID3D11ShaderResourceView* s2,
                        ID3D11ShaderResourceView* s3,
                        ID3D11UnorderedAccessView* u0,
                        ID3D11ShaderResourceView* s4 = nullptr,
                        ID3D11UnorderedAccessView* u1 = nullptr) -> bool {
        if (!cs || !UploadUniform(ctx, u)) return false;
        ClearBindings(ctx);
        ID3D11ShaderResourceView* srvs[5] = { s0, s1, s2, s3, s4 };
        ID3D11UnorderedAccessView* uavs[2] = { u0, u1 };
        ID3D11SamplerState* smp = linearSampler.Get();
        ctx->CSSetShader(cs, nullptr, 0);
        ctx->CSSetShaderResources(0, 5, srvs);
        ctx->CSSetUnorderedAccessViews(0, u1 ? 2u : 1u, uavs, nullptr);
        ctx->CSSetSamplers(0, 1, &smp);
        ctx->Dispatch(static_cast<UINT>((dw + 15) / 16), static_cast<UINT>((dh + 15) / 16), 1u);
        ClearBindings(ctx);
        return true;
    };

    auto* srcSrv = origTexture->GetTex();
    auto* selSrv = selectAreaTexture->GetTex();
    auto* dstUav = renderTarget->GetRT();

    bool ok = false;
    switch (params.kind) {
    case ExtKind::Blur:
    case ExtKind::BlurStrong:
        u.mode = (params.kind == ExtKind::BlurStrong) ? 1 : 0;
        ok = dispatch(csBlurBox.Get(), outW, outH, srcSrv, selSrv, nullptr, nullptr, dstUav);
        break;

    case ExtKind::Sharpen:
    case ExtKind::SharpenStrong:
        u.f0 = (params.kind == ExtKind::SharpenStrong) ? -0.8f : -0.25f;
        ok = dispatch(csSharpen.Get(), outW, outH, srcSrv, selSrv, nullptr, nullptr, dstUav);
        break;

    case ExtKind::UnsharpMask: {
        const int radius = std::clamp(params.i[0], 0, 255);
        const int strength = std::clamp(params.i[1], 0, 255);
        const int threshold = std::clamp(params.i[2], 0, 255);
        const int tempTop = (std::max)(inputOriginY, selT - radius);
        const int tempBot = (std::min)(inputOriginY + inH, selB + radius);
        const int tempH = (std::max)(1, tempBot - tempTop);
        u.i0 = radius;
        u.i1 = tempTop;
        u.i2 = tempH;
        u.f0 = static_cast<float>(strength);
        u.f1 = static_cast<float>(threshold);
        u.f2 = (radius > 0) ? static_cast<float>(5.541263545158426 / (double(radius) * double(radius))) : 0.0f;

        if (!EnsureFloatScratch(scratchF0, static_cast<unsigned>(outW), static_cast<unsigned>(tempH))) return false;
        ok = dispatch(csUsmBlurH.Get(), outW, tempH, srcSrv, selSrv, nullptr, nullptr, scratchF0.GetRT()) &&
             dispatch(csUsmBlurV.Get(), outW, outH, srcSrv, selSrv, scratchF0.GetTex(), nullptr, dstUav);
        break;
    }

    case ExtKind::Smoothing: {
        if (!EnsureFloatScratch(scratchF0, static_cast<unsigned>(outW), static_cast<unsigned>(outH)) ||
            !EnsureFloatScratch(scratchF1, static_cast<unsigned>(outW), static_cast<unsigned>(outH))) {
            return false;
        }
        ok = dispatch(csMlaaDetect.Get(), outW, outH, srcSrv, selSrv, nullptr, nullptr, scratchF0.GetRT()) &&
             dispatch(csMlaaBlendH.Get(), outW, outH, srcSrv, selSrv, scratchF0.GetTex(), nullptr, scratchF1.GetRT()) &&
             dispatch(csMlaaBlendV.Get(), outW, outH, srcSrv, selSrv, scratchF0.GetTex(), scratchF1.GetTex(), dstUav);
        break;
    }

    case ExtKind::PerlinNoise:
        u.f0 = static_cast<float>(params.p[0]); // scale 1..500
        u.f1 = static_cast<float>(params.p[1]); // amp 0..2
        u.f2 = static_cast<float>(params.p[2]); // atten 0..1
        u.f3 = static_cast<float>(params.p[3]); // offsetX -1000..1000
        u.f4 = static_cast<float>(params.p[4]); // offsetY -1000..1000
        u.i0 = std::clamp(params.i[0], 1, 8);   // octaves 1..8
        ok = dispatch(csPerlinNoise.Get(), outW, outH, srcSrv, selSrv, nullptr, nullptr, dstUav);
        break;

    case ExtKind::Mosaic: {
        const int bs = (std::max)(1, static_cast<int>(params.p[0]));
        const int tx0 = selL / bs;
        const int tx1 = (selR - 1) / bs;
        const int ty0 = selT / bs;
        const int ty1 = (selB - 1) / bs;
        const int tilesX = tx1 - tx0 + 1;
        const int tilesY = ty1 - ty0 + 1;
        const int rowStart = ty0 * bs;
        const int rowEnd = (std::min)(canvasH, (ty1 + 1) * bs);
        const int rowH = (std::max)(1, rowEnd - rowStart);
        u.i0 = bs;
        u.i1 = tilesX;
        u.i2 = tilesY;
        u.i3 = tx0;
        u.f0 = static_cast<float>(ty0);
        u.f1 = static_cast<float>(rowStart);
        u.f2 = static_cast<float>(rowH);
        if (!EnsureFloatScratch(scratchF0, static_cast<unsigned>(tilesX), static_cast<unsigned>(rowH)) ||
            !EnsureFloatScratch(scratchF1, static_cast<unsigned>(tilesX), static_cast<unsigned>(tilesY))) {
            return false;
        }
        ok = dispatch(csMosaicPassH.Get(), tilesX, rowH, srcSrv, selSrv, nullptr, nullptr, scratchF0.GetRT()) &&
             dispatch(csMosaicPassV.Get(), tilesX, tilesY, srcSrv, selSrv, scratchF0.GetTex(), nullptr, scratchF1.GetRT()) &&
             dispatch(csMosaicApply.Get(), outW, outH, srcSrv, selSrv, scratchF0.GetTex(), scratchF1.GetTex(), dstUav);
        break;
    }

    case ExtKind::Noise:
        u.i0 = params.i[0]; // 201=Color, 202=Gray
        u.f0 = static_cast<float>(params.p[0]); // strength 0..400
        ok = dispatch(csAddNoise.Get(), outW, outH, srcSrv, selSrv, nullptr, nullptr, dstUav);
        break;

    case ExtKind::ChromaticAberration: {
        const float cx = static_cast<float>(params.centerX);
        const float cy = static_cast<float>(params.centerY);
        u.i0 = params.i[0]; // 201=Radial, 202=Lateral
        u.f0 = static_cast<float>(params.i[1]) * 0.5f; // intensity * 0.5
        u.f1 = static_cast<float>((static_cast<double>(params.i[2]) + 270.0) * kPi / 180.0);
        u.f2 = cx;
        u.f3 = cy;
        u.f4 = ComputeMaxCornerDist(selL, selT, selR, selB, cx, cy);
        ok = dispatch(csChromaticAberration.Get(), outW, outH, srcSrv, selSrv, nullptr, nullptr, dstUav);
        break;
    }

    case ExtKind::RetroFilm: {
        const float cx = static_cast<float>(params.centerX);
        const float cy = static_cast<float>(params.centerY);
        u.i0 = params.i[1]; // effectType 701..706 (i0=preset 800, i1=effectType 700, i2=caIntensity 300)
        u.f0 = static_cast<float>(params.i[2]) * 0.5f;
        u.f2 = cx;
        u.f3 = cy;
        u.f4 = ComputeMaxCornerDist(selL, selT, selR, selB, cx, cy);
        u.f5 = static_cast<float>(params.p[0]); // noise strength 0..400
        ok = dispatch(csRetroFilm.Get(), outW, outH, srcSrv, selSrv, nullptr, nullptr, dstUav);
        break;
    }

    case ExtKind::NormalMap:
        u.f0 = static_cast<float>(params.p[0]); // strength 1..100
        u.i0 = params.i[0];                     // 301=Y Up, 302=Y Down
        ok = dispatch(csNormalMap.Get(), outW, outH, srcSrv, selSrv, nullptr, nullptr, dstUav);
        break;

#ifdef SMOOTHEXT_ENABLE_BATCH2
    case ExtKind::AdjustLineWidth: {
        // i[0]=mode (0=Thicken, 1=Narrow), p[0]=scale (1..20), i[1]=keep1px (bool)
        const int lwMode = params.i[0];
        const int R = std::clamp(static_cast<int>(params.p[0] * 0.5 + 0.5), 1, 10);
        const bool keep1px = (lwMode == 1 && params.i[1] != 0);
        if (!keep1px) {
            u.i0 = lwMode;
            u.i1 = R;
            ok = dispatch(csLineWidth.Get(), outW, outH, srcSrv, selSrv, nullptr, nullptr, dstUav);
        } else {
            const int pad = R + 1;
            const int workOriginX = selL - pad;
            const int workOriginY = selT - pad;
            const int workW = outW + 2 * pad;
            const int workH = outH + 2 * pad;
            u.i1 = pad;
            u.i2 = workW;
            u.i3 = workH;
            u.i4 = workOriginX;
            u.i5 = workOriginY;
            if (!EnsureFloatScratch(scratchF0, static_cast<unsigned>(workW), static_cast<unsigned>(workH)) ||
                !EnsureFloatScratch(scratchF1, static_cast<unsigned>(workW), static_cast<unsigned>(workH))) {
                return false;
            }
            // Init padded alpha+locked buffer in scratchF0
            u.passIdx = -1;
            ok = dispatch(csLineWidthThin.Get(), workW, workH, srcSrv, selSrv, nullptr, nullptr, scratchF0.GetRT());
            RenderTexture* cur = &scratchF0;
            RenderTexture* nxt = &scratchF1;
            for (int iter = 0; ok && iter < R; ++iter) {
                for (int dir = 0; ok && dir < 4; ++dir) {
                    u.passIdx = dir;
                    ok = dispatch(csLineWidthThin.Get(), workW, workH, srcSrv, selSrv, cur->GetTex(), nullptr, nxt->GetRT());
                    std::swap(cur, nxt);
                }
            }
            if (ok) {
                u.passIdx = 4;
                ok = dispatch(csLineWidthThin.Get(), outW, outH, srcSrv, selSrv, cur->GetTex(), nullptr, dstUav);
            }
        }
        break;
    }

    case ExtKind::RemoveDust: {
        // p[0]=dustSize (1..50), i[0]=mode (0..3)
        const int dustSize = std::clamp(static_cast<int>(params.p[0] + 0.5), 1, 50);
        const int dustMode = std::clamp(params.i[0], 0, 3);
        const uint64_t totalLabels = static_cast<uint64_t>(outW) * static_cast<uint64_t>(outH) + 1ULL;
        if (totalLabels > 0x0FFFFFFFULL) return false;
        if (!EnsureUIntScratch(scratchU0, static_cast<unsigned>(outW), static_cast<unsigned>(outH)) ||
            !EnsureUIntScratch(scratchU1, static_cast<unsigned>(outW), static_cast<unsigned>(outH)) ||
            !EnsureDustBBoxBuffers(device, static_cast<unsigned>(totalLabels))) {
            return false;
        }
        u.i0 = dustMode;
        u.i1 = dustSize;
        // Pass 1: Build initial label map (0=border/outsideSel sentinel, 0xFFFFFFFF=bg, 1..N=dust)
        ok = dispatch(csDustMask.Get(), outW, outH, srcSrv, selSrv, nullptr, nullptr, scratchU0.GetRT());

        // Pass 2: Iterative 4-connected min-label propagation with double pointer-jumping
        const int cclPasses = std::clamp(dustSize + 10, 14, 36);
        RenderTexture* cur = &scratchU0;
        RenderTexture* nxt = &scratchU1;
        for (int p = 0; ok && p < cclPasses; ++p) {
            ok = dispatch(csDustCclStep.Get(), outW, outH, srcSrv, selSrv, cur->GetTex(), nullptr, nxt->GetRT());
            std::swap(cur, nxt);
        }

        // Pass 3: Clear bbox buffer to 0 and atomically accumulate component bounding boxes
        if (ok) {
            const UINT zeros[4] = { 0u, 0u, 0u, 0u };
            ctx->ClearUnorderedAccessViewUint(dustBBoxUav.Get(), zeros);
            ok = dispatch(csDustBBoxAccum.Get(), outW, outH, srcSrv, selSrv, cur->GetTex(), nullptr, dustBBoxUav.Get());
        }

        // Pass 4: Apply qualifying dust removals / hole fills
        if (ok) {
            ok = dispatch(csDustApply.Get(), outW, outH, srcSrv, selSrv, cur->GetTex(), dustBBoxSrv.Get(), dstUav);
        }
        break;
    }

    case ExtKind::PencilDrawing: {
        // i[0]=showOutline, i[1]=showHatching, i[2]=size(1..10), i[3]=roughness(1..5), i[4]=angle(0..180), i[5]=grayscale
        if (!EnsureFloatScratch(scratchF0, static_cast<unsigned>(outW), static_cast<unsigned>(outH))) {
            return false;
        }
        u.i0 = params.i[0];
        u.i1 = params.i[1];
        u.i2 = std::clamp(params.i[2], 1, 10);
        u.i3 = std::clamp(params.i[3], 1, 5);
        u.i4 = std::clamp(params.i[4], 0, 180);
        u.i5 = params.i[5];
        u.f0 = static_cast<float>(static_cast<double>(u.i4) * kPi / 180.0);
        ok = dispatch(csPencilEdge.Get(), outW, outH, srcSrv, selSrv, nullptr, nullptr, scratchF0.GetRT()) &&
             dispatch(csPencilHatch.Get(), outW, outH, srcSrv, selSrv, scratchF0.GetTex(), nullptr, dstUav);
        break;
    }

    case ExtKind::Artistic: {
        // Exact native FlowBasedAbstraction.dll parameter formulas (0xad20)
        // i[0]=mode(0=both,1=color,2=lines), i[1]=lineThick(1..100), i[2]=lineSimp(1..100),
        // i[3]=lineDens(1..100), i[4]=lineOp(0..100), i[5]=lineAA(1..100),
        // i[6]=colorBlend(1..100), i[7]=colorBlur(1..100), i[8]=numColors(2..64)
        const int procMode   = std::clamp(params.i[0], 0, 2);
        const int lineThick  = std::clamp(params.i[1], 1, 100);
        const int lineSimp   = std::clamp(params.i[2], 1, 100);
        const int lineDens   = std::clamp(params.i[3], 1, 100);
        const int lineOp     = std::clamp(params.i[4], 0, 100);
        const int lineAA     = std::clamp(params.i[5], 1, 100);
        const int colorBlend = std::clamp(params.i[6], 1, 100);
        const int colorBlur  = std::clamp(params.i[7], 1, 100);
        const int numColors  = std::clamp(params.i[8], 2, 64);

        constexpr double kSqrt2 = 1.4142135623730950488;

        const double sigmaDTang = static_cast<double>(colorBlend) / 20.0 + static_cast<double>(colorBlur) / 40.0;
        const int    rTang      = static_cast<int>(2.0 * sigmaDTang + 0.5);
        const double sigmaRTang = static_cast<double>(colorBlur);
        const double sigmaDNorm = 0.25 * sigmaDTang;
        const int    rNorm      = static_cast<int>(2.0 * sigmaDNorm + 0.5);
        const int    rNormDiag  = static_cast<int>(static_cast<double>(rNorm) / kSqrt2);
        const double sigmaRNorm = 0.5 * static_cast<double>(colorBlur);

        const double sigmaE     = static_cast<double>(lineThick) / 20.0;
        const double sigmaR     = 1.6 * sigmaE;
        const int    rE         = static_cast<int>(2.0 * sigmaR + 0.5);
        const int    rEDiag     = static_cast<int>(static_cast<double>(rE) / kSqrt2);
        const double sigmaM     = static_cast<double>(lineSimp) / 20.0;
        const int    rM         = static_cast<int>(2.0 * sigmaM + 0.5);
        const double tau        = static_cast<double>(lineDens) * 0.01;

        const double sigmaAA    = static_cast<double>(lineAA) / 60.0;
        const int    rAA        = (std::max)(1, static_cast<int>(2.0 * sigmaAA + 0.5));

        // Expand working rect around selection using real surrounding canvas pixels inside inputRect
        const int haloBilat = (procMode != 2) ? (5 * (rTang + rNorm)) : 0;
        const int haloFDoG  = (procMode != 1) ? (3 * (rM + rE) + rAA) : 0;
        const int pad       = params.hasSelection ? (1 + 16 + (std::max)(haloBilat, haloFDoG)) : 0;
        const int workL     = (std::max)(inputOriginX, selL - pad);
        const int workT     = (std::max)(inputOriginY, selT - pad);
        const int workR     = (std::min)(inputOriginX + inW, selR + pad);
        const int workB     = (std::min)(inputOriginY + inH, selB + pad);
        const int workW     = workR - workL;
        const int workH     = workB - workT;

        if (!EnsureFloatScratch(scratchF0, static_cast<unsigned>(workW), static_cast<unsigned>(workH)) ||
            !EnsureFloatScratch(scratchF1, static_cast<unsigned>(workW), static_cast<unsigned>(workH)) ||
            !EnsureFloatScratch(scratchF2, static_cast<unsigned>(workW), static_cast<unsigned>(workH)) ||
            !EnsureFloatScratch(scratchF3, static_cast<unsigned>(workW), static_cast<unsigned>(workH)) ||
            !EnsureUIntScratch(scratchU0, 1u, 1u)) {
            return false;
        }

        u.i4 = workL;
        u.i5 = workT;
        u.i6 = workW;
        u.i7 = workH;

        // Stage 1A: 3x3 2D Gaussian pre-blur (r=1, sigma=0.5) -> scratchF0 (blurRGBA 0..255)
        u.passIdx = 0;
        ok = dispatch(csArtTensor.Get(), workW, workH, srcSrv, selSrv, nullptr, nullptr, scratchF0.GetRT());

        // Stage 1B: Gray-on-white + 3x3 Sobel + Rotate90 + global maxMag -> scratchF1 & scratchU0[0,0]
        if (ok) {
            const UINT zeroClear[4] = { 0u, 0u, 0u, 0u };
            ctx->ClearUnorderedAccessViewUint(scratchU0.GetRT(), zeroClear);
            u.passIdx = 1;
            ok = dispatch(csArtTensor.Get(), workW, workH, srcSrv, selSrv, scratchF0.GetTex(), nullptr,
                          scratchF1.GetRT(), nullptr, scratchU0.GetRT());
        }

        // Stage 2: 3 iterations of separable Kang 2007 ETF (r=5, H then V) -> final ETF+origGray in scratchF1
        for (int it = 0; ok && it < 3; ++it) {
            u.passIdx = it; // it==0 normalizes mag using scratchU0[0,0]
            ok = dispatch(csArtBlurH.Get(), workW, workH, srcSrv, selSrv, scratchF1.GetTex(), nullptr,
                          scratchF2.GetRT(), (it == 0) ? scratchU0.GetTex() : nullptr);
            if (ok) {
                ok = dispatch(csArtBlurV.Get(), workW, workH, srcSrv, selSrv, scratchF2.GetTex(), nullptr,
                              scratchF1.GetRT());
            }
        }

        // Stage 3 (mode != 2): 5 iterations of Flow Bilateral (Tangent -> 4-axis Normal) -> final RGB in scratchF3
        if (ok && procMode != 2) {
            u.i0 = rTang;
            u.i1 = rNorm;
            u.i2 = rNormDiag;
            u.f0 = static_cast<float>(0.5 / (sigmaDTang * sigmaDTang));
            u.f1 = static_cast<float>(0.5 / (sigmaRTang * sigmaRTang));
            u.f2 = static_cast<float>(0.5 / (sigmaDNorm * sigmaDNorm));
            u.f3 = static_cast<float>(0.5 / (sigmaRNorm * sigmaRNorm));

            for (int it = 0; ok && it < 5; ++it) {
                ID3D11ShaderResourceView* colorIn = (it == 0) ? scratchF0.GetTex() : scratchF3.GetTex();
                u.passIdx = 0; // Tangent streamline -> scratchF2
                ok = dispatch(csArtBilateral.Get(), workW, workH, srcSrv, selSrv, scratchF1.GetTex(), colorIn,
                              scratchF2.GetRT());
                if (ok) {
                    u.passIdx = 1; // 4-axis Normal -> scratchF3
                    ok = dispatch(csArtBilateral.Get(), workW, workH, srcSrv, selSrv, scratchF1.GetTex(), scratchF2.GetTex(),
                                  scratchF3.GetRT());
                }
            }
        }

        // Stage 4 (mode != 1): 3 iterations of FDoG (Normal DoG -> Tangent streamline -> binary threshold)
        // Mode 0: preserve bilatColor in scratchF3, ping-pong scratchF2 (dog) & scratchF0 (lineMap)
        // Mode 2: preserve blurRGBA in scratchF0 (for blurA), ping-pong scratchF2 (dog) & scratchF3 (lineMap)
        RenderTexture* lineTex = (procMode == 0) ? &scratchF0 : &scratchF3;
        if (ok && procMode != 1) {
            auto gauss1DSum = [](int radius, double sigma) -> double {
                const double inv2s2 = 0.5 / (sigma * sigma);
                double s = 1.0;
                for (int k = 1; k <= radius; ++k) {
                    s += 2.0 * std::exp(-static_cast<double>(k * k) * inv2s2);
                }
                return s;
            };
            const double sumE     = gauss1DSum(rE, sigmaE);
            const double sumR     = gauss1DSum(rE, sigmaR);
            const double sumEDiag = gauss1DSum(rEDiag, sigmaE / kSqrt2);
            const double sumRDiag = gauss1DSum(rEDiag, sigmaR / kSqrt2);

            u.i0 = rE;
            u.i1 = rEDiag;
            u.i2 = rM;
            u.f0 = static_cast<float>(0.5 / (sigmaE * sigmaE));
            u.f1 = static_cast<float>(0.5 / (sigmaR * sigmaR));
            u.f2 = static_cast<float>(0.5 / (sigmaM * sigmaM));
            u.f3 = static_cast<float>(tau);
            u.f4 = static_cast<float>(1.0 / sumE);
            u.f5 = static_cast<float>(1.0 / sumR);
            u.f6 = static_cast<float>(1.0 / sumEDiag);
            u.f7 = static_cast<float>(1.0 / sumRDiag);

            for (int it = 0; ok && it < 3; ++it) {
                u.passIdx = it; // it > 0 blends previous binary lineMap onto origGray inline
                ok = dispatch(csArtFDoGPerp.Get(), workW, workH, srcSrv, selSrv,
                              scratchF1.GetTex(), (it > 0) ? lineTex->GetTex() : nullptr,
                              scratchF2.GetRT());
                if (ok) {
                    ok = dispatch(csArtFDoGTang.Get(), workW, workH, srcSrv, selSrv,
                                  scratchF1.GetTex(), scratchF2.GetTex(),
                                  lineTex->GetRT());
                }
            }
        }

        // Stage 5: 2D Gaussian AA + Hard Quantization + Mode 0/1/2 Composite -> dstUav
        if (ok) {
            u.i0 = procMode;
            u.i1 = numColors;
            u.i2 = rAA;
            u.f0 = static_cast<float>(0.5 / (sigmaAA * sigmaAA));
            u.f6 = static_cast<float>(lineOp) / 100.0f;
            ID3D11ShaderResourceView* aux0 = (procMode == 2) ? scratchF0.GetTex() : scratchF3.GetTex();
            ID3D11ShaderResourceView* aux1 = (procMode != 1) ? lineTex->GetTex() : nullptr;
            ok = dispatch(csArtComposite.Get(), outW, outH, srcSrv, selSrv, aux0, aux1, dstUav);
        }
        break;
    }
#endif

    case ExtKind::GaussianBlur: {
        const double radius = params.p[0];
        if (!std::isfinite(radius) || radius < 0.0) return false;
        const double clampedR = (std::min)(radius, 255.0);
        const int kRad = (clampedR > 1e-4) ? std::clamp(static_cast<int>(std::ceil(clampedR)), 1, 255) : 0;
        const int tempTop = (std::max)(inputOriginY, selT - kRad);
        const int tempBot = (std::min)(inputOriginY + inH, selB + kRad);
        const int tempH = (std::max)(1, tempBot - tempTop);
        const double sigma = clampedR / 3.0;
        u.i0 = kRad;
        u.i1 = tempTop;
        u.i2 = tempH;
        u.f0 = (kRad > 0 && sigma > 1e-6) ? static_cast<float>(0.5 / (sigma * sigma)) : 0.0f;
        if (!EnsureFloatScratch(scratchF0, static_cast<unsigned>(outW), static_cast<unsigned>(tempH))) return false;
        ok = dispatch(csGaussBlurH.Get(), outW, tempH, srcSrv, selSrv, nullptr, nullptr, scratchF0.GetRT()) &&
             dispatch(csGaussBlurV.Get(), outW, outH, srcSrv, selSrv, scratchF0.GetTex(), nullptr, dstUav);
        break;
    }

    case ExtKind::MotionBlur: {
        const double dist = params.p[0];
        if (!std::isfinite(dist) || dist < 0.0) return false;
        const double clampedDist = (std::min)(dist, 512.0);
        const double radians = static_cast<double>(params.i[0]) * kPi / 180.0;
        u.f0 = static_cast<float>(clampedDist);
        u.f1 = static_cast<float>(std::cos(radians));
        u.f2 = static_cast<float>(-std::sin(radians));
        u.i0 = std::clamp(params.i[1], 0, 2); // 0=Both, 1=Forward, 2=Backward
        u.i1 = std::clamp(params.i[2], 0, 1); // 0=Box, 1=Smooth
        ok = dispatch(csMotionBlur.Get(), outW, outH, srcSrv, selSrv, nullptr, nullptr, dstUav);
        break;
    }

    default:
        ok = false;
        break;
    }

    ctx->Flush();
    return ok && SUCCEEDED(device->GetDeviceRemovedReason());
}

} // namespace SmoothExt
