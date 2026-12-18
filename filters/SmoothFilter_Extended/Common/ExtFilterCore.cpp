#include "pch.h"
#include "ExtFilterCore.h"
#include "ExtGpuContext.h"
#include "D3D11Graphic.h"
#include "BlurInputPlan.h"
#include "FilterInput.h"
#include "PublishFilterBitmap.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace SmoothExt {

namespace {
int GetOobHaloPad(ExtKind kind) noexcept {
    switch (kind) {
    case ExtKind::Blur:          return 1;
    case ExtKind::BlurStrong:    return 2;
    case ExtKind::Sharpen:       return 1;
    case ExtKind::SharpenStrong: return 1;
    default:                     return 0;
    }
}
} // namespace

ExtFilterCore* ExtFilterCore::pthis = nullptr;

bool ExtFilterCore::Init(TriglavPlugInServer* server, ExtKind kind) {
    ShutDown();
    if (!server || !server->serviceSuite.bitmapService || !server->serviceSuite.offscreenService ||
        !TriglavPlugInGetFilterRunRecord(&server->recordSuite)) {
        return false;
    }
    runPluginServer = server;
    auto bit = server->serviceSuite.bitmapService;
    auto off = server->serviceSuite.offscreenService;
    auto records = &server->recordSuite;
    auto run = TriglavPlugInGetFilterRunRecord(records);
    auto host = server->hostObject;

    FilterInput input;
    if (!input.Read(records, host)) return false;
    canvasWidth = input.width;
    canvasHeight = input.height;
    selectAreaRect = input.rectangle;
    hasSelection = (input.selection != nullptr);

    alphaLocked = false;
    if (run && run->isAlphaLockedProc) {
        TriglavPlugInBool locked = 0;
        if (run->isAlphaLockedProc(&locked, host) == kTriglavPlugInAPIResultSuccess) {
            alphaLocked = (locked != 0);
        }
    }

    drawColorRGBA = 0xFF000000u;
    if (run && run->getDrawColorProc) {
        TriglavPlugInRGBColor c{ 0, 0, 0 };
        TriglavPlugInUInt8 a = 255;
        if (run->getDrawColorProc(&c, &a, host) == kTriglavPlugInAPIResultSuccess) {
            drawColorRGBA = uint32_t(c.red) | (uint32_t(c.green) << 8) | (uint32_t(c.blue) << 16) | (uint32_t(a) << 24);
        }
    } else if (run && run->getMainColorProc) {
        TriglavPlugInRGBColor c{ 0, 0, 0 };
        TriglavPlugInUInt8 a = 255;
        if (run->getMainColorProc(&c, &a, host) == kTriglavPlugInAPIResultSuccess) {
            drawColorRGBA = uint32_t(c.red) | (uint32_t(c.green) << 8) | (uint32_t(c.blue) << 16) | (uint32_t(a) << 24);
        }
    }

    BlurInputPlan plan;
    if (!plan.Build(canvasWidth, canvasHeight, selectAreaRect, hasSelection)) {
        return false;
    }
    inputRect = plan.inputRect;
    const int oobPad = GetOobHaloPad(kind);
    if (oobPad > 0) {
        // Expand upload rect beyond canvas bounds so convolution kernels matching official
        // SharpOff/SharpOffStrong/Sharp/SharpStrong read real out-of-canvas layer pixels when present
        // and clean zero (0,0,0,0) outside the layer offscreen.
        const TriglavPlugInRect expanded{
            inputRect.left - oobPad,
            inputRect.top - oobPad,
            inputRect.right + oobPad,
            inputRect.bottom + oobPad
        };
        const unsigned ew = static_cast<unsigned>(expanded.right - expanded.left);
        const unsigned eh = static_cast<unsigned>(expanded.bottom - expanded.top);
        if (ew <= smooth_blur_limits::MaxTextureDim && eh <= smooth_blur_limits::MaxTextureDim) {
            inputRect = expanded;
        }
    }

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
        TriglavPlugInPtr pixels = nullptr;
        TriglavPlugInInt stride = 0, pixelBytes = 0;
        if (bit->getAddressProc(&pixels, bitmap, &zero) != kTriglavPlugInAPIResultSuccess ||
            bit->getRowBytesProc(&stride, bitmap) != kTriglavPlugInAPIResultSuccess ||
            bit->getPixelBytesProc(&pixelBytes, bitmap) != kTriglavPlugInAPIResultSuccess) {
            return false;
        }
        if (!pixels || pixelBytes != 4 || stride < int64_t(rw) * 4) return false;
        std::memset(pixels, 0, static_cast<size_t>(stride) * static_cast<size_t>(rh));

        TriglavPlugInPoint corner{ rc.left, rc.top };
        if (off->getBitmapProc(bitmap, &zero, image, &corner, rw, rh, kTriglavPlugInOffscreenCopyModeNormal) != kTriglavPlugInAPIResultSuccess) {
            // Fallback for strict hosts rejecting negative offPos: copy canvas-clamped intersection into interior.
            const int cl = (std::max<int>)(0, static_cast<int>(rc.left));
            const int ct = (std::max<int>)(0, static_cast<int>(rc.top));
            const int cr = (std::min<int>)(canvasWidth, static_cast<int>(rc.right));
            const int cb = (std::min<int>)(canvasHeight, static_cast<int>(rc.bottom));
            if (cr <= cl || cb <= ct) return false;
            TriglavPlugInPoint dstPt{ cl - rc.left, ct - rc.top };
            TriglavPlugInPoint srcPt{ cl, ct };
            if (off->getBitmapProc(bitmap, &dstPt, image, &srcPt, cr - cl, cb - ct, kTriglavPlugInOffscreenCopyModeNormal) != kTriglavPlugInAPIResultSuccess) {
                return false;
            }
        }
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

void ExtFilterCore::ShutDown() {
    lastRenderOK = false;
    cacheValid = false;
    hasSelection = false;
    alphaLocked = false;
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

void ExtFilterCore::PluginModuleCleanUp() {
    if (pthis) {
        pthis->ShutDown();
        delete pthis;
        pthis = nullptr;
    }
    ExtGpuContext::ShutDown();
    D3D11Graphic::ShutDown();
}

void ExtFilterCore::OnParamChanged(const ExtParams& params) {
    if (!inited) {
        lastRenderOK = false;
        return;
    }
    for (int k = 0; k < 6; ++k) {
        if (!std::isfinite(params.p[k])) {
            lastRenderOK = false;
            return;
        }
    }
    if (cacheValid && lastParams == params) {
        lastRenderOK = PublishFilterBitmap(runPluginServer, renderBitmap, selectAreaRect);
        return;
    }

    auto start = std::chrono::steady_clock::now();
    lastRenderOK = Render(params);
    if (lastRenderOK) {
        cacheValid = true;
        lastParams = params;
    }
    auto end = std::chrono::steady_clock::now();
    lastCostTime = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();
}

bool ExtFilterCore::Render(const ExtParams& params) {
    cacheValid = false;
    if (!inited || !runPluginServer || !renderBitmap) return false;

    uint8_t* data = nullptr;
    TriglavPlugInPoint zero{ 0, 0 };
    if (runPluginServer->serviceSuite.bitmapService->getAddressProc(
            reinterpret_cast<void**>(&data), renderBitmap, &zero) != kTriglavPlugInAPIResultSuccess || !data) {
        return false;
    }
    TriglavPlugInInt rowBytesCount = 0;
    if (runPluginServer->serviceSuite.bitmapService->getRowBytesProc(
            &rowBytesCount, renderBitmap) != kTriglavPlugInAPIResultSuccess || rowBytesCount <= 0) {
        return false;
    }

    if (!ExtGpuContext::GetIns().BindAndDraw(
            &renderTexture,
            &originTexture,
            &selectAreaTexture,
            params,
            inputRect.left,
            inputRect.top,
            selectAreaRect.left,
            selectAreaRect.top,
            selectAreaRect.right,
            selectAreaRect.bottom,
            canvasWidth,
            canvasHeight)) {
        return false;
    }

    if (!renderTexture.CopyToMem(data, true, static_cast<unsigned>(rowBytesCount))) {
        return false;
    }
    return PublishFilterBitmap(runPluginServer, renderBitmap, selectAreaRect);
}

} // namespace SmoothExt
