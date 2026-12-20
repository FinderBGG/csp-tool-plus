#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <cstdint>
#include <vector>
#include "../LensKernel.h"
#include "Texture.h"

enum class LensRenderQuality : uint8_t {
    Full = 0,               // Exact full-resolution aperture gather (<= 1 LSB vs CPU reference)
    InteractivePreview = 1, // Frame-budget adaptive preview downscale during live slider drag
};

struct LensBlurFrameTiming {
    double prepMs = 0.0;            // GPU prep + pyramid (+ downsample if preview) time
    double gatherMs = 0.0;          // GPU aperture gather time
    double upsampleMs = 0.0;        // GPU bilinear upsample + full-res selection composite time
    double totalGpuMs = 0.0;        // Hardware GPU timestamp total (if valid)
    double cpuSubmitMs = 0.0;       // CPU-side BindAndDraw wall time
    int    previewScale = 1;        // 1 = full resolution, 2 = 1/2x, 4 = 1/4x
    bool   usedPreviewPath = false;
    bool   gpuTimestampValid = false;
};

class LensBlurContext {
public:
    static LensBlurContext& GetIns() {
        static LensBlurContext ref;
        return ref;
    }

    static int ComputeAdaptivePreviewScale(int outW, int outH, double radius, LensRenderQuality quality) noexcept {
        if (quality != LensRenderQuality::InteractivePreview) return 1;
        const int64_t area = int64_t(outW) * int64_t(outH);
        if (area < 512LL * 512LL || radius <= 20.0) return 1;
        if (radius > 44.0 && outW >= 960 && outH >= 540) return 4;
        return 2;
    }

    static void ShutDown() {
        auto& ins = GetIns();
        ins.ReleaseScratch();
        ins.deviceOwner.Reset();
        ins.prepCS.Reset();
        ins.sumCS.Reset();
        ins.gatherCS.Reset();
        ins.downsampleCS.Reset();
        ins.upsampleCS.Reset();
        ins.cbPrep.Reset();
        ins.cbSum.Reset();
        ins.cbGather.Reset();
        ins.cbDownsample.Reset();
        ins.cbUpsample.Reset();
        ins.tapBuffer.Reset();
        ins.tapSrv.Reset();
        ins.tapCapacity = 0;
        ins.white1x1Tex.Reset();
        ins.white1x1Srv.Reset();
        ins.qDisjoint.Reset();
        ins.qTsStart.Reset();
        ins.qTsPrep.Reset();
        ins.qTsGather.Reset();
        ins.qTsEnd.Reset();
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

        previewOrig.Reset();
        previewRt.Reset();
        for (auto& lvl : previewPyramid) {
            lvl.tex.Reset();
            lvl.srv.Reset();
            lvl.uav.Reset();
        }
        previewScaleCached = 0;
        previewOrigSrv = nullptr;
        previewOrigGen = 0;
        previewInW = 0;
        previewInH = 0;
        previewPyrW = 0;
        previewPyrH = 0;
        previewBuiltLevel = -1;
        previewC4Built = false;
        previewGamma = -1.0;
        previewKernelValid = false;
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
        int outOriginY,
        LensRenderQuality quality = LensRenderQuality::Full,
        LensBlurFrameTiming* outTiming = nullptr);

    // Resolves the D3D11 hardware GPU timestamp queries issued by the previous BindAndDraw(..., &timing).
    // Intended to be called AFTER CopyToMem() so query-retirement latency does not pollute frame wall-clock.
    bool ResolveLastGpuTiming(LensBlurFrameTiming& outTiming);

private:
    struct PyramidLevel {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
        Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> uav;
        int w = 0;
        int h = 0;
        void Reset() noexcept { tex.Reset(); srv.Reset(); uav.Reset(); w = 0; h = 0; }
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

    struct LensDownsampleUniform {
        int32_t srcW;
        int32_t srcH;
        int32_t dstW;
        int32_t dstH;
        int32_t scale;
        int32_t pad0;
        int32_t pad1;
        int32_t pad2;
    };
    static_assert(sizeof(LensDownsampleUniform) == 32, "LensDownsampleUniform must be 32 bytes");

    struct LensUpsampleUniform {
        int32_t outW;
        int32_t outH;
        int32_t srcOffsetX;
        int32_t srcOffsetY;
        float   invOutW;
        float   invOutH;
        float   uvScaleX;
        float   uvScaleY;
        float   uvBiasX;
        float   uvBiasY;
        float   pad0;
        float   pad1;
    };
    static_assert(sizeof(LensUpsampleUniform) == 48, "LensUpsampleUniform must be 48 bytes");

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

    bool EnsureRgba8Surface(ID3D11Device* device, PyramidLevel& slot, int w, int h);
    bool EnsurePyramidLevelIn(ID3D11Device* device, std::array<PyramidLevel, 6>& pyr,
                              int& pyrW, int& pyrH, int& builtLvl, bool& c4Flag,
                              int level, int w, int h);
    bool UploadTaps(ID3D11Device* device, ID3D11DeviceContext* context, const std::vector<lens_kernel::TapOffset>& taps);
    bool DispatchSumPass(ID3D11DeviceContext* context, int w, int h, int stepX, int stepY,
                         ID3D11ShaderResourceView* srcSrv, ID3D11UnorderedAccessView* dstUav);
    bool BuildPyramidIfNeeded(ID3D11Device* device, ID3D11DeviceContext* context,
                              ID3D11ShaderResourceView* srcSrv, int w, int h,
                              double gamma, double scaleK,
                              const lens_kernel::LensKernelPlan& plan,
                              std::array<PyramidLevel, 6>& pyr,
                              int& pyrW, int& pyrH, int& builtLvl, bool& c4Flag);
    bool DispatchGatherPass(ID3D11DeviceContext* context,
                            ID3D11ShaderResourceView* origSrv,
                            ID3D11ShaderResourceView* selSrv,
                            ID3D11UnorderedAccessView* dstUav,
                            const std::array<PyramidLevel, 6>& pyr,
                            const lens_kernel::LensKernelPlan& plan,
                            double gamma, double scaleK,
                            int inputOriginX, int inputOriginY, int inW, int inH,
                            int outOriginX, int outOriginY, int outW, int outH);

    bool needInit = true;
    Microsoft::WRL::ComPtr<ID3D11Device> deviceOwner;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> prepCS;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> sumCS;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> gatherCS;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> downsampleCS;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> upsampleCS;
    Microsoft::WRL::ComPtr<ID3D11Buffer> cbPrep;
    Microsoft::WRL::ComPtr<ID3D11Buffer> cbSum;
    Microsoft::WRL::ComPtr<ID3D11Buffer> cbGather;
    Microsoft::WRL::ComPtr<ID3D11Buffer> cbDownsample;
    Microsoft::WRL::ComPtr<ID3D11Buffer> cbUpsample;
    Microsoft::WRL::ComPtr<ID3D11Buffer> tapBuffer;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> tapSrv;
    uint32_t tapCapacity = 0;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> white1x1Tex;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> white1x1Srv;
    Microsoft::WRL::ComPtr<ID3D11Query> qDisjoint;
    Microsoft::WRL::ComPtr<ID3D11Query> qTsStart;
    Microsoft::WRL::ComPtr<ID3D11Query> qTsPrep;
    Microsoft::WRL::ComPtr<ID3D11Query> qTsGather;
    Microsoft::WRL::ComPtr<ID3D11Query> qTsEnd;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> pSampler;

    // Full-resolution pyramid cache
    std::array<PyramidLevel, 6> pyramid{};
    int pyramidW = 0;
    int pyramidH = 0;
    int pyramidBuiltLevel = -1;
    bool c4Built = false;
    ID3D11ShaderResourceView* cachedOrigSrv = nullptr;
    uint64_t cachedOrigGen = 0;
    double cachedGamma = -1.0;

    bool cachedKernelValid = false;
    int cachedSides = -1;
    double cachedRadius = -1.0;
    double cachedRoundness = -1.0;
    int cachedAngle = 0;
    lens_kernel::LensKernelPlan cachedPlan{};

    // Interactive preview pyramid cache (independent from full-res cache)
    PyramidLevel previewOrig{};
    PyramidLevel previewRt{};
    std::array<PyramidLevel, 6> previewPyramid{};
    int previewScaleCached = 0;
    ID3D11ShaderResourceView* previewOrigSrv = nullptr;
    uint64_t previewOrigGen = 0;
    int previewInW = 0;
    int previewInH = 0;
    int previewPyrW = 0;
    int previewPyrH = 0;
    int previewBuiltLevel = -1;
    bool previewC4Built = false;
    double previewGamma = -1.0;

    bool previewKernelValid = false;
    int previewSides = -1;
    double previewRadius = -1.0;
    double previewRoundness = -1.0;
    int previewAngle = 0;
    lens_kernel::LensKernelPlan previewPlan{};
};
