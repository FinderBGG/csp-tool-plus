#pragma once
#include "TriglavAbi.h"
#include "Graphic/Texture.h"
#include <cstdint>

enum kRadialBlurDirection : int {
    kRadialDirectionBoth    = 0,
    kRadialDirectionOutward = 1,
    kRadialDirectionInward  = 2,
};

enum kRadialBlurMethod : int {
    kRadialMethodBox    = 0,
    kRadialMethodSmooth = 1,
};

class RadialBlur {
public:
    static RadialBlur& GetIns() {
        if (!pthis) pthis = new RadialBlur;
        return *pthis;
    }

    bool Init(TriglavPlugInServer* server);
    void OnParamChanged(
        double amount,
        kRadialBlurDirection direction,
        kRadialBlurMethod method,
        int centerX,
        int centerY);
    void ShutDown();
    bool Succeeded() const { return lastRenderOK; }
    static void PluginModuleCleanUp();

    TriglavPlugInPoint DefaultCenter() const noexcept {
        return {
            (selectAreaRect.left + selectAreaRect.right) / 2,
            (selectAreaRect.top + selectAreaRect.bottom) / 2
        };
    }

    int64_t GetLastCostTimeMS() const noexcept { return lastCostTime; }

private:
    bool Render(float amount, kRadialBlurDirection direction, kRadialBlurMethod method, float centerX, float centerY);

    static RadialBlur* pthis;

    bool inited = false;
    TriglavPlugInServer* runPluginServer = nullptr;
    TriglavPlugInBitmapObject renderBitmap = nullptr;
    TriglavPlugInRect selectAreaRect{};
    TriglavPlugInRect inputRect{};
    int canvasWidth = 0;
    int canvasHeight = 0;

    bool lastRenderOK = false;
    bool cacheValid = false;
    double lastAmount = -1.0;
    int lastDirection = -1;
    int lastMethod = -1;
    int lastCenterX = 0;
    int lastCenterY = 0;

    Texture originTexture;
    Texture selectAreaTexture;
    RenderTexture renderTexture;

    int64_t lastCostTime = 0;
};
