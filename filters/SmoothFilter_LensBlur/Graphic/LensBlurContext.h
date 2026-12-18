#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <cstdint>
#include <vector>
#include "../LensKernel.h"
#include "Texture.h"

class LensBlurContext {
public:
    static LensBlurContext& GetIns() {
        static LensBlurContext ref;
        return ref;
    }

    static void ShutDown() {
        auto& ins = GetIns();
        ins.ReleaseScratch();
        ins.deviceOwner.Reset();
        ins.prepCS.Reset();
        ins.sumCS.Reset();
        ins.gatherCS.Reset();
        ins.cbPrep.Reset();
        ins.cbSum.Reset();
        ins.cbGather.Reset();
        ins.tapBuffer.Reset();
        ins.tapSrv.Reset();
        ins.tapCapacity = 0;
        ins.pSampler.Reset();
        ins.needInit = true;
    }

    void ReleaseScratch() noexcept {
        for (auto& lvl : pyramid) {
            lvl.tex.Reset();
            lvl.srv.Reset();
            lvl.uav.Reset();
        }
        pyramidW = 0;
        pyramidH = 0;
        pyramidBuiltLevel = -1;
        c4Built = false;
        cachedOrigSrv = nullptr;
        cachedOrigGen = 0;
        cachedGamma = -1.0;
        cachedKernelValid = false;
    }

    bool CreateContext();

    bool BindAndDraw(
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
        int outOriginY);

private:
    struct PyramidLevel {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
        Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> uav;
    };

    struct LensPrepUniform {
        int32_t inputW;
        int32_t inputH;
        float   gamma;
        float   scaleK;
    };
    static_assert(sizeof(LensPrepUniform) == 16, "LensPrepUniform must be 16 bytes");

    struct LensSumUniform {
        int32_t inputW;
        int32_t inputH;
        int32_t stepX;
        int32_t stepY;
    };
    static_assert(sizeof(LensSumUniform) == 16, "LensSumUniform must be 16 bytes");

    struct LensGatherUniform {
        int32_t  inputOriginX;
        int32_t  inputOriginY;
        int32_t  outOriginX;
        int32_t  outOriginY;

        int32_t  inputW;
        int32_t  inputH;
        int32_t  outW;
        int32_t  outH;

        int32_t  intRadius;
        int32_t  totalMaskPixels;
        float    invGamma;
        float    invScaleK;

        uint32_t off16x16;
        uint32_t end16x16;
        uint32_t off16x4;
        uint32_t end16x4;

        uint32_t off4x4;
        uint32_t end4x4;
        uint32_t off4x1;
        uint32_t end4x1;

        uint32_t off1x4;
        uint32_t end1x4;
        uint32_t off1x1;
        uint32_t end1x1;

        float    invOutW;
        float    invOutH;
        float    pad0;
        float    pad1;
    };
    static_assert(sizeof(LensGatherUniform) % 16 == 0, "LensGatherUniform must be 16-byte aligned");

    bool EnsurePyramidLevel(ID3D11Device* device, int level, int w, int h);
    bool UploadTaps(ID3D11Device* device, ID3D11DeviceContext* context, const std::vector<lens_kernel::TapOffset>& taps);
    bool DispatchSumPass(ID3D11DeviceContext* context, int w, int h, int stepX, int stepY,
                         ID3D11ShaderResourceView* srcSrv, ID3D11UnorderedAccessView* dstUav);

    bool needInit = true;
    Microsoft::WRL::ComPtr<ID3D11Device> deviceOwner;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> prepCS;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> sumCS;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> gatherCS;
    Microsoft::WRL::ComPtr<ID3D11Buffer> cbPrep;
    Microsoft::WRL::ComPtr<ID3D11Buffer> cbSum;
    Microsoft::WRL::ComPtr<ID3D11Buffer> cbGather;
    Microsoft::WRL::ComPtr<ID3D11Buffer> tapBuffer;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> tapSrv;
    uint32_t tapCapacity = 0;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> pSampler;

    // 0 = L0 (1x1), 1 = R4 (4x1), 2 = B4 (4x4), 3 = H16 (16x4), 4 = B16 (16x16), 5 = C4 (1x4)
    std::array<PyramidLevel, 6> pyramid{};
    int pyramidW = 0;
    int pyramidH = 0;
    int pyramidBuiltLevel = -1;
    bool c4Built = false;
    ID3D11ShaderResourceView* cachedOrigSrv = nullptr;
    uint64_t cachedOrigGen = 0;
    double cachedGamma = -1.0;

    bool cachedKernelValid = false;
    int cachedSides = 0;
    double cachedRadius = -1.0;
    double cachedRoundness = -1.0;
    int cachedAngle = 0;
    lens_kernel::LensKernelPlan cachedPlan{};
};
