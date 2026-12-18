#include "BlurInputPlan.h"
#include "PublishFilterBitmap.h"
#include "FilterInput.h"
#include "RotationBlur.h"
#include "RotationProperties.h"
#include "Graphic/RotationBlurContext.h"
#include "Graphic/D3D11Graphic.h"
#include <algorithm>
#include <chrono>
#include <cmath>

RotationBlur* RotationBlur::pthis = nullptr;

bool RotationBlur::Init(TriglavPlugInServer* server) {
    ShutDown();
    if (!server || !server->serviceSuite.bitmapService || !server->serviceSuite.offscreenService ||
        !TriglavPlugInGetFilterRunRecord(&server->recordSuite)) {
        return false;
    }
    runPluginServer = server;
    auto bit = server->serviceSuite.bitmapService;
    auto off = server->serviceSuite.offscreenService;
    auto records = &server->recordSuite;
    auto host = server->hostObject;

    FilterInput input;
    if (!input.Read(records, host)) return false;
    canvasWidth = input.width;
    canvasHeight = input.height;
    selectAreaRect = input.rectangle;

    BlurInputPlan plan;
    if (!plan.Build(canvasWidth, canvasHeight, selectAreaRect, input.selection != nullptr)) {
        return false;
    }
    inputRect = plan.inputRect;

    const int outW = selectAreaRect.right - selectAreaRect.left;
    const int outH = selectAreaRect.bottom - selectAreaRect.top;

    auto uploadRect = [&](TriglavPlugInOffscreenObject image, const TriglavPlugInRect& rc, Texture& texture) -> bool {
        const int rw = rc.right - rc.left;
        const int rh = rc.bottom - rc.top;
        TriglavPlugInBitmapObject bitmap = nullptr;
        bit->createProc(&bitmap, rw, rh, 4, kTriglavPlugInBitmapScanlineHorizontalLeftTop);
        if (!bitmap) return false;
        struct Release {
            TriglavPlugInBitmapService* service;
            TriglavPlugInBitmapObject bitmap;
            ~Release() { service->releaseProc(bitmap); }
        } release{ bit, bitmap };
        TriglavPlugInPoint zero{ 0, 0 };
        TriglavPlugInPoint corner{ rc.left, rc.top };
        if (off->getBitmapProc(bitmap, &zero, image, &corner, rw, rh, kTriglavPlugInOffscreenCopyModeNormal) != kTriglavPlugInAPIResultSuccess) {
            return false;
        }
        TriglavPlugInPtr pixels = nullptr;
        TriglavPlugInInt stride = 0, pixelBytes = 0;
        if (bit->getAddressProc(&pixels, bitmap, &zero) != kTriglavPlugInAPIResultSuccess ||
            bit->getRowBytesProc(&stride, bitmap) != kTriglavPlugInAPIResultSuccess ||
            bit->getPixelBytesProc(&pixelBytes, bitmap) != kTriglavPlugInAPIResultSuccess) {
            return false;
        }
        if (!pixels || pixelBytes != 4 || stride < int64_t(rw) * 4) return false;
        return texture.Resize(static_cast<unsigned>(rw), static_cast<unsigned>(rh), pixels, static_cast<unsigned>(stride));
    };

    if (!uploadRect(input.source, inputRect, originTexture)) return false;
    if (input.selection) {
        if (!uploadRect(input.selection, selectAreaRect, selectAreaTexture)) return false;
    } else {
        uint32_t white = 0xffffffffu;
        if (!selectAreaTexture.Resize(1, 1, &white)) return false;
    }
    if (!renderTexture.Resize(static_cast<unsigned>(outW), static_cast<unsigned>(outH))) return false;
    bit->createProc(&renderBitmap, outW, outH, 4, kTriglavPlugInBitmapScanlineHorizontalLeftTop);
    if (!renderBitmap) return false;

    inited = true;
    return true;
}

void RotationBlur::ShutDown() {
    lastRenderOK = false;
    cacheValid = false;
    originTexture.Reset();
    selectAreaTexture.Reset();
    renderTexture.Reset();
    inited = false;
    if (runPluginServer && renderBitmap) {
        runPluginServer->serviceSuite.bitmapService->releaseProc(renderBitmap);
    }
    renderBitmap = nullptr;
    runPluginServer = nullptr;
    canvasWidth = 0;
    canvasHeight = 0;
}

void RotationBlur::PluginModuleCleanUp() {
    if (pthis) {
        pthis->ShutDown();
        delete pthis;
        pthis = nullptr;
    }
    D3D11Graphic::ShutDown();
    RotationBlurContext::ShutDown();
}

void RotationBlur::OnParamChanged(
    double amountDeg,
    kRotationBlurDirection direction,
    double aspectRatio,
    double tiltDeg,
    int centerX,
    int centerY)
{
    if (!inited ||
        !std::isfinite(amountDeg) || amountDeg < 0.0 || amountDeg > rotation_limits::MaxAmount ||
        int(direction) < 0 || int(direction) > 2 ||
        !std::isfinite(aspectRatio) || aspectRatio < rotation_limits::MinAspect || aspectRatio > rotation_limits::MaxAspect ||
        !std::isfinite(tiltDeg) || tiltDeg < rotation_limits::MinTilt || tiltDeg > rotation_limits::MaxTilt) {
        lastRenderOK = false;
        return;
    }
    if (cacheValid &&
        lastAmount == amountDeg &&
        lastDirection == int(direction) &&
        lastAspect == aspectRatio &&
        lastTilt == tiltDeg &&
        lastCenterX == centerX &&
        lastCenterY == centerY) {
        lastRenderOK = PublishFilterBitmap(runPluginServer, renderBitmap, selectAreaRect);
        return;
    }

    auto start = std::chrono::steady_clock::now();
    lastRenderOK = Render(
        static_cast<float>(amountDeg),
        direction,
        static_cast<float>(aspectRatio),
        static_cast<float>(tiltDeg),
        static_cast<float>(centerX),
        static_cast<float>(centerY));
    if (lastRenderOK) {
        cacheValid = true;
        lastAmount = amountDeg;
        lastDirection = int(direction);
        lastAspect = aspectRatio;
        lastTilt = tiltDeg;
        lastCenterX = centerX;
        lastCenterY = centerY;
    }
    auto end = std::chrono::steady_clock::now();
    lastCostTime = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();
}

bool RotationBlur::Render(
    float amountDeg,
    kRotationBlurDirection direction,
    float aspectRatio,
    float tiltDeg,
    float centerX,
    float centerY)
{
    cacheValid = false;
    if (!inited || !runPluginServer || !renderBitmap) return false;

    uint8_t* data = nullptr;
    TriglavPlugInPoint zero{ 0, 0 };
    if (runPluginServer->serviceSuite.bitmapService->getAddressProc(reinterpret_cast<void**>(&data), renderBitmap, &zero) != kTriglavPlugInAPIResultSuccess || !data) {
        return false;
    }
    TriglavPlugInInt rowBytesCount = 0;
    if (runPluginServer->serviceSuite.bitmapService->getRowBytesProc(&rowBytesCount, renderBitmap) != kTriglavPlugInAPIResultSuccess || rowBytesCount <= 0) {
        return false;
    }

    if (!RotationBlurContext::GetIns().BindAndDraw(
            &renderTexture,
            &originTexture,
            &selectAreaTexture,
            amountDeg,
            direction,
            aspectRatio,
            tiltDeg,
            centerX,
            centerY,
            inputRect.left,
            inputRect.top,
            selectAreaRect.left,
            selectAreaRect.top,
            canvasWidth,
            canvasHeight)) {
        return false;
    }

    if (!renderTexture.CopyToMem(data, true, static_cast<unsigned>(rowBytesCount))) {
        return false;
    }
    return PublishFilterBitmap(runPluginServer, renderBitmap, selectAreaRect);
}
