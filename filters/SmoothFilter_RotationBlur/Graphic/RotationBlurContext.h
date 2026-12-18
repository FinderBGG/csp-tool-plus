#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <cstdint>
#include "../RotationBlur.h"
#include "Texture.h"

class RotationBlurContext {
public:
    static RotationBlurContext& GetIns() {
        static RotationBlurContext ref;
        return ref;
    }

    static void ShutDown() {
        auto& ins = GetIns();
        ins.deviceOwner.Reset();
        ins.rotationCS.Reset();
        ins.pUniformBuffer.Reset();
        ins.pSampler.Reset();
        ins.needInit = true;
    }

    bool CreateContext();

    bool BindAndDraw(
        RenderTexture* renderTarget,
        Texture* origTexture,
        Texture* selectAreaTexture,
        float amountDeg,
        kRotationBlurDirection direction,
        float aspectRatio,
        float tiltDeg,
        float centerX,
        float centerY,
        int inputOriginX,
        int inputOriginY,
        int outOriginX,
        int outOriginY,
        int canvasW,
        int canvasH);

private:
    struct RotationBlurUniform {
        float centerX;
        float centerY;
        float amountRad;
        int32_t direction;

        float aspect;
        float invAspect;
        float cosTilt;
        float sinTilt;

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
        float pad1;
    };
    static_assert(sizeof(RotationBlurUniform) % 16 == 0, "RotationBlurUniform must be 16-byte aligned");

    bool needInit = true;
    Microsoft::WRL::ComPtr<ID3D11Device> deviceOwner;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> rotationCS;
    Microsoft::WRL::ComPtr<ID3D11Buffer> pUniformBuffer;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> pSampler;
};
