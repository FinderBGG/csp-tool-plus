#pragma once
#include "TriglavAbi.h"
#include "Graphic/Texture.h"
#include <cstdint>

enum kRotationBlurDirection : int {
    kRotationDirectionCW   = 0,
    kRotationDirectionCCW  = 1,
    kRotationDirectionBoth = 2,
};

class RotationBlur {
public:
    static RotationBlur& GetIns() {
        if (!pthis) pthis = new RotationBlur;
        return *pthis;
    }

    bool Init(TriglavPlugInServer* server);
    void OnParamChanged(
        double amountDeg,
        kRotationBlurDirection direction,
        double aspectRatio,
        double tiltDeg,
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
    bool Render(
        float amountDeg,
        kRotationBlurDirection direction,
        float aspectRatio,
        float tiltDeg,
        float centerX,
        float centerY);

    static RotationBlur* pthis;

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
    double lastAspect = -1.0;
    double lastTilt = 0.0;
    int lastCenterX = 0;
    int lastCenterY = 0;

    Texture originTexture;
    Texture selectAreaTexture;
    RenderTexture renderTexture;

    int64_t lastCostTime = 0;
};
