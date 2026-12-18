#pragma once
#include "TriglavAbi.h"

struct FilterInput {
    TriglavPlugInOffscreenObject source = nullptr;
    TriglavPlugInOffscreenObject selection = nullptr;
    TriglavPlugInInt width = 0;
    TriglavPlugInInt height = 0;
    TriglavPlugInRect rectangle{};

    bool Read(TriglavPlugInRecordSuite* records, TriglavPlugInHostObject host) {
        *this = {};
        TriglavPlugInBool hasSelection = 0;
        if (!records) return false;
        auto run = TriglavPlugInGetFilterRunRecord(records);
        if (!run || !run->getSourceOffscreenProc || !run->getCanvasWidthProc || !run->getCanvasHeightProc ||
            !run->hasSelectAreaOffscreenProc || !run->getSelectAreaOffscreenProc || !run->getSelectAreaRectProc) {
            return false;
        }
        if (TriglavPlugInFilterRunGetSourceOffscreen(records, &source, host) != kTriglavPlugInAPIResultSuccess || !source ||
            TriglavPlugInFilterRunGetCanvasWidth(records, &width, host) != kTriglavPlugInAPIResultSuccess ||
            TriglavPlugInFilterRunGetCanvasHeight(records, &height, host) != kTriglavPlugInAPIResultSuccess ||
            width <= 0 || height <= 0 ||
            TriglavPlugInFilterRunHasSelectAreaOffscreen(records, &hasSelection, host) != kTriglavPlugInAPIResultSuccess) {
            return false;
        }
        rectangle = { 0, 0, width, height };
        if (hasSelection &&
            (TriglavPlugInFilterRunGetSelectAreaOffscreen(records, &selection, host) != kTriglavPlugInAPIResultSuccess || !selection ||
             TriglavPlugInFilterRunGetSelectAreaRect(records, &rectangle, host) != kTriglavPlugInAPIResultSuccess)) {
            return false;
        }
        return rectangle.left >= 0 && rectangle.top >= 0 &&
               rectangle.right <= width && rectangle.bottom <= height &&
               rectangle.right > rectangle.left && rectangle.bottom > rectangle.top;
    }
};
