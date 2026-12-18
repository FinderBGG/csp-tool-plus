#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <cstdint>
#include "../RadialBlur.h"
#include "Texture.h"

class RadialBlurContext {
public:
    static RadialBlurContext& GetIns() {
        static RadialBlurContext ref;
        return ref;
    }

    static void ShutDown() {
        auto& ins = GetIns();
        ins.deviceOwner.Reset();
        ins.radialCS.Reset();
        ins.pUniformBuffer.Reset();
        ins.pSampler.Reset();
        ins.needInit = true;
    }

    bool CreateContext();

    bool BindAndDraw(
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
        int canvasH);

private:
    struct RadialBlurUniform {
        float centerX;
        float centerY;
        float amount;
        int32_t direction;

        int32_t method;
        int32_t inputOriginX;
        int32_t inputOriginY;
        int32_t outOriginX;

        int32_t outOriginY;
        int32_t inputW;
        int32_t inputH;
        int32_t outW;

        int32_t outH;
        int32_t canvasW;
        int32_t canvasH;
        float invInputW;

        float invInputH;
        float invOutW;
        float invOutH;
        float pad0;
    };
    static_assert(sizeof(RadialBlurUniform) % 16 == 0, "RadialBlurUniform must be 16-byte aligned");

    bool needInit = true;
    Microsoft::WRL::ComPtr<ID3D11Device> deviceOwner;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> radialCS;
    Microsoft::WRL::ComPtr<ID3D11Buffer> pUniformBuffer;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> pSampler;
};
