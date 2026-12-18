#pragma once
#include "TriglavAbi.h"
#include "Texture.h"
#include "ExtParams.h"

namespace SmoothExt {

class ExtFilterCore {
public:
    static ExtFilterCore& GetIns() {
        if (!pthis) pthis = new ExtFilterCore();
        return *pthis;
    }

    bool Init(TriglavPlugInServer* server, ExtKind kind = ExtKind::Blur);
    void ShutDown();
    static void PluginModuleCleanUp();

    void OnParamChanged(const ExtParams& params);
    bool Succeeded() const noexcept { return lastRenderOK; }
    int64_t LastCostMs() const noexcept { return lastCostTime; }

    TriglavPlugInPoint DefaultCenter() const noexcept {
        return {
            (selectAreaRect.left + selectAreaRect.right) / 2,
            (selectAreaRect.top + selectAreaRect.bottom) / 2
        };
    }
    bool HasSelection() const noexcept { return hasSelection; }
    bool AlphaLocked() const noexcept { return alphaLocked; }
    uint32_t DrawColorRGBA() const noexcept { return drawColorRGBA; }

private:
    bool Render(const ExtParams& params);

    static ExtFilterCore* pthis;
    bool inited = false;
    bool lastRenderOK = false;
    bool cacheValid = false;
    bool hasSelection = false;
    bool alphaLocked = false;
    uint32_t drawColorRGBA = 0xFF000000u;
    int64_t lastCostTime = 0;

    TriglavPlugInServer* runPluginServer = nullptr;
    int canvasWidth = 0;
    int canvasHeight = 0;
    TriglavPlugInRect selectAreaRect{};
    TriglavPlugInRect inputRect{};

    Texture originTexture{ Texture::B8G8R8A8 };
    Texture selectAreaTexture{ Texture::B8G8R8A8 };
    RenderTexture renderTexture{ Texture::B8G8R8A8 };
    TriglavPlugInBitmapObject renderBitmap = nullptr;

    ExtParams lastParams{};
};

} // namespace SmoothExt
