#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include "Texture.h"
#include "ExtParams.h"

namespace SmoothExt {

class ExtGpuContext {
public:
    static ExtGpuContext& GetIns() {
        static ExtGpuContext ins;
        return ins;
    }

    static void ShutDown() {
        auto& ins = GetIns();
        ins.ReleaseShaders();
        ins.ReleaseScratch();
        ins.cb.Reset();
        ins.linearSampler.Reset();
        ins.deviceOwner.Reset();
        ins.needInit = true;
    }

    bool BindAndDraw(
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
        int canvasH);

private:
    bool CreateContext();
    void ReleaseShaders();
    void ReleaseScratch();
    bool UploadUniform(ID3D11DeviceContext* ctx, const ExtUniform& u);
    bool EnsureFloatScratch(RenderTexture& rt, unsigned w, unsigned h);
    bool EnsureUIntScratch(RenderTexture& rt, unsigned w, unsigned h);
    bool EnsureDustBBoxBuffers(ID3D11Device* device, unsigned count);

    bool needInit = true;
    Microsoft::WRL::ComPtr<ID3D11Device> deviceOwner;
    Microsoft::WRL::ComPtr<ID3D11Buffer> cb;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> linearSampler;

    // Batch 1 Compute Shaders (ExtCoreCS.hlsl)
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> csBlurBox;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> csSharpen;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> csUsmBlurH;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> csUsmBlurV;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> csMlaaDetect;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> csMlaaBlendH;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> csMlaaBlendV;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> csPerlinNoise;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> csMosaicPassH;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> csMosaicPassV;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> csMosaicApply;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> csAddNoise;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> csChromaticAberration;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> csRetroFilm;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> csNormalMap;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> csGaussBlurH;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> csGaussBlurV;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> csMotionBlur;

    // Batch 2 Compute Shaders (compiled in Step 4; optional via compile flag)
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> csLineWidth;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> csLineWidthThin;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> csDustMask;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> csDustCclStep;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> csDustBBoxAccum;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> csDustApply;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> csPencilEdge;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> csPencilHatch;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> csArtTensor;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> csArtBlurH;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> csArtBlurV;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> csArtBilateral;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> csArtFDoGPerp;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> csArtFDoGTang;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> csArtComposite;

    // Reusable multi-pass scratch textures
    RenderTexture scratchF0{ Texture::RGBA32F };
    RenderTexture scratchF1{ Texture::RGBA32F };
    RenderTexture scratchF2{ Texture::RGBA32F };
    RenderTexture scratchF3{ Texture::RGBA32F };
    RenderTexture scratchU0{ Texture::R32UInt };
    RenderTexture scratchU1{ Texture::R32UInt };

    // Dust bounding-box structured buffer (minX, minY, maxX, maxY per label)
    Microsoft::WRL::ComPtr<ID3D11Buffer> dustBBoxBuf;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> dustBBoxSrv;
    Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> dustBBoxUav;
    unsigned dustBBoxCapacity = 0;
};

} // namespace SmoothExt
