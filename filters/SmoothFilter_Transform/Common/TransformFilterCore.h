#pragma once
#include "TriglavAbi.h"
#include "Texture.h"
#include "TransformParams.h"
#include <cstdint>

namespace SmoothTransform {

class TransformFilterCore {
public:
    static TransformFilterCore& GetIns() {
        if (!pthis) pthis = new TransformFilterCore;
        return *pthis;
    }

    bool Init(TriglavPlugInServer* server);
    void OnParamChanged(const TransformParams& params);
    void ShutDown();
    bool Succeeded() const noexcept { return lastRenderOK; }
    static void PluginModuleCleanUp();

    TriglavPlugInPoint DefaultCenter() const noexcept {
        return {
            (selectAreaRect.left + selectAreaRect.right) / 2,
            (selectAreaRect.top + selectAreaRect.bottom) / 2
        };
    }

    bool HasSelection() const noexcept { return hasSelection; }
    int64_t GetLastCostTimeMS() const noexcept { return lastCostTime; }

private:
    bool Render(const TransformParams& params);

    static TransformFilterCore* pthis;

    bool inited = false;
    bool hasSelection = false;
    TriglavPlugInServer* runPluginServer = nullptr;
    TriglavPlugInBitmapObject renderBitmap = nullptr;
    TriglavPlugInRect selectAreaRect{};
    TriglavPlugInRect inputRect{};
    int canvasWidth = 0;
    int canvasHeight = 0;

    bool lastRenderOK = false;
    bool cacheValid = false;
    TransformParams lastParams{};

    Texture originTexture;
    Texture selectAreaTexture;
    RenderTexture renderTexture;

    int64_t lastCostTime = 0;
};

} // namespace SmoothTransform
