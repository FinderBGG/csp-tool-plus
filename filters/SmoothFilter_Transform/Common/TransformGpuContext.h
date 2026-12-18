#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include "Texture.h"
#include "TransformParams.h"

namespace SmoothTransform {

class TransformGpuContext {
public:
    static TransformGpuContext& GetIns() {
        static TransformGpuContext ref;
        return ref;
    }
    static void ShutDown() {
        auto& r = GetIns();
        r.cs.Reset();
        r.cb.Reset();
        r.lutTex.Reset();
        r.lutSrv.Reset();
        r.lutSampler.Reset();
        r.deviceOwner.Reset();
        r.needInit = true;
    }

    bool BindAndDraw(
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
        int canvasH);

private:
    bool CreateContext();

    bool needInit = true;
    Microsoft::WRL::ComPtr<ID3D11Device> deviceOwner;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> cs;
    Microsoft::WRL::ComPtr<ID3D11Buffer> cb;
    Microsoft::WRL::ComPtr<ID3D11Texture1D> lutTex;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> lutSrv;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> lutSampler;
};

} // namespace SmoothTransform
