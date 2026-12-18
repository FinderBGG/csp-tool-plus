#pragma once
#include "TriglavAbi.h"

// Restart may reset the host destination offscreen. Re-publish cached pixels
// even when parameters are unchanged.
inline bool PublishFilterBitmap(
    TriglavPlugInServer* server,
    TriglavPlugInBitmapObject bitmap,
    const TriglavPlugInRect& rect)
{
    if (!server || !bitmap || !server->serviceSuite.offscreenService ||
        !server->serviceSuite.offscreenService->setBitmapProc) {
        return false;
    }
    auto records = &server->recordSuite;
    auto host = server->hostObject;
    TriglavPlugInOffscreenObject destination = nullptr;
    if (TriglavPlugInFilterRunGetDestinationOffscreen(records, &destination, host) != kTriglavPlugInAPIResultSuccess || !destination) {
        return false;
    }
    TriglavPlugInPoint target{ rect.left, rect.top }, source{ 0, 0 };
    if (server->serviceSuite.offscreenService->setBitmapProc(
            destination, &target, bitmap, &source,
            rect.right - rect.left, rect.bottom - rect.top,
            kTriglavPlugInOffscreenCopyModeNormal) != kTriglavPlugInAPIResultSuccess) {
        return false;
    }
    return TriglavPlugInFilterRunUpdateDestinationOffscreenRect(records, host, &rect) == kTriglavPlugInAPIResultSuccess;
}
