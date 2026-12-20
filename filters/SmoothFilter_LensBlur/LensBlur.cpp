#include "PublishFilterBitmap.h"
#include "FilterInput.h"
#include "LensBlur.h"
#include "LensProperties.h"
#include "Graphic/LensBlurContext.h"
#include "Graphic/D3D11Graphic.h"
#include <algorithm>
#include <chrono>
#include <cmath>

LensBlur* LensBlur::pthis = nullptr;

bool LensBlur::Init(TriglavPlugInServer* server) {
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

    const int outW = selectAreaRect.right - selectAreaRect.left;
    const int outH = selectAreaRect.bottom - selectAreaRect.top;
    if (outW <= 0 || outH <= 0 || canvasWidth <= 0 || canvasHeight <= 0) {
        return false;
    }

    // Pad input strictly by MaxRadius (100 px) clamped to canvas bounds.
    constexpr int kMaxPad = static_cast<int>(lens_limits::MaxRadius);
    inputRect.left   = (std::max<TriglavPlugInInt>)(0, selectAreaRect.left - kMaxPad);
    inputRect.top    = (std::max<TriglavPlugInInt>)(0, selectAreaRect.top - kMaxPad);
    inputRect.right  = static_cast<TriglavPlugInInt>((std::min<int64_t>)(canvasWidth, int64_t(selectAreaRect.right) + kMaxPad));
    inputRect.bottom = static_cast<TriglavPlugInInt>((std::min<int64_t>)(canvasHeight, int64_t(selectAreaRect.bottom) + kMaxPad));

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

    ++sourceGeneration;
    inited = true;
    return true;
}

void LensBlur::ShutDown() {
    lastRenderOK = false;
    cacheValid = false;
    lastWasPreview = false;
    LensBlurContext::GetIns().ReleaseScratch();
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

void LensBlur::PluginModuleCleanUp() {
    if (pthis) {
        pthis->ShutDown();
        delete pthis;
        pthis = nullptr;
    }
    LensBlurContext::ShutDown();
    D3D11Graphic::ShutDown();
}

void LensBlur::OnParamChanged(
    int shape,
    double radius,
    double roundness,
    int angle,
    double brightness,
    bool interactivePreview)
{
    if (!inited ||
        shape < lens_limits::MinShape || shape > lens_limits::MaxShape ||
        !std::isfinite(radius) || radius < 0.0 || radius > lens_limits::MaxRadius ||
        !std::isfinite(roundness) || roundness < lens_limits::MinRoundness || roundness > lens_limits::MaxRoundness ||
        angle < lens_limits::MinAngle || angle > lens_limits::MaxAngle ||
        !std::isfinite(brightness) || brightness < lens_limits::MinBrightness || brightness > lens_limits::MaxBrightness) {
        lastRenderOK = false;
        return;
    }

    // P01: Never satisfy a full-quality final commit from a downsampled interactive preview cache!
    const bool cacheSatisfiesQuality = (!lastWasPreview || interactivePreview);
    if (cacheValid && cacheSatisfiesQuality &&
        lastShape == shape &&
        lastRadius == radius &&
        lastRoundness == roundness &&
        lastAngle == angle &&
        lastBrightness == brightness) {
        lastRenderOK = PublishFilterBitmap(runPluginServer, renderBitmap, selectAreaRect);
        return;
    }

    auto start = std::chrono::steady_clock::now();
    lastRenderOK = Render(shape, radius, roundness, angle, brightness, interactivePreview);
    if (lastRenderOK) {
        cacheValid = true;
        lastWasPreview = interactivePreview;
        lastShape = shape;
        lastRadius = radius;
        lastRoundness = roundness;
        lastAngle = angle;
        lastBrightness = brightness;
    }
    auto end = std::chrono::steady_clock::now();
    lastCostTime = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();
}

bool LensBlur::Render(
    int shape,
    double radius,
    double roundness,
    int angle,
    double brightness,
    bool interactivePreview)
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

    const LensRenderQuality quality = interactivePreview
        ? LensRenderQuality::InteractivePreview
        : LensRenderQuality::Full;

    if (!LensBlurContext::GetIns().BindAndDraw(
            &renderTexture,
            &originTexture,
            &selectAreaTexture,
            sourceGeneration,
            shape,
            radius,
            roundness,
            angle,
            brightness,
            inputRect.left,
            inputRect.top,
            selectAreaRect.left,
            selectAreaRect.top,
            quality)) {
        return false;
    }

    if (!renderTexture.CopyToMem(data, true, static_cast<unsigned>(rowBytesCount))) {
        return false;
    }
    return PublishFilterBitmap(runPluginServer, renderBitmap, selectAreaRect);
}
