#pragma once
#include "TriglavAbi.h"
#include "Graphic/Texture.h"
#include <cstdint>

class LensBlur {
public:
    static LensBlur& GetIns() {
        if (!pthis) pthis = new LensBlur;
        return *pthis;
    }

    bool Init(TriglavPlugInServer* server);
    void OnParamChanged(
        int shape,
        double radius,
        double roundness,
        int angle,
        double brightness,
        bool interactivePreview = false);
    void ShutDown();
    bool Succeeded() const { return lastRenderOK; }
    bool LastRenderWasPreview() const noexcept { return lastWasPreview; }
    static void PluginModuleCleanUp();

    int64_t GetLastCostTimeMS() const noexcept { return lastCostTime; }

private:
    bool Render(int shape, double radius, double roundness, int angle, double brightness, bool interactivePreview);

    static LensBlur* pthis;

    bool inited = false;
    TriglavPlugInServer* runPluginServer = nullptr;
    TriglavPlugInBitmapObject renderBitmap = nullptr;
    TriglavPlugInRect selectAreaRect{};
    TriglavPlugInRect inputRect{};
    int canvasWidth = 0;
    int canvasHeight = 0;
    uint64_t sourceGeneration = 0;

    bool lastRenderOK = false;
    bool cacheValid = false;
    bool lastWasPreview = false;
    int lastShape = -1;
    double lastRadius = -1.0;
    double lastRoundness = -1.0;
    int lastAngle = 0;
    double lastBrightness = -1.0;

    Texture originTexture;
    Texture selectAreaTexture;
    RenderTexture renderTexture;

    int64_t lastCostTime = 0;
};
