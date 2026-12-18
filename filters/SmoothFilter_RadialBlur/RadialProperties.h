#pragma once
#include "TriglavAbi.h"
#include <array>

namespace radial_limits {
constexpr double MinAmount     = 1.0;
constexpr double MaxAmount     = 20.0;
constexpr double DefaultAmount = 5.0;
constexpr int    KeyAmount     = 1;
constexpr int    KeyDirection  = 2;
constexpr int    KeyMethod     = 3;
constexpr int    KeyCenter     = 4;
}

// Keep SDK property registration pure and decoupled from D3D11/CSP host state so
// every host API return code and cleanup path can be unit-tested in isolation.
template<class Lookup, class Log>
bool InitializeRadialProperties(
    TriglavPlugInServer* server,
    void* data,
    TriglavPlugInPropertyCallBackProc callback,
    Lookup lookup,
    Log log)
{
    if (!server) {
        log("null server", -1);
        return false;
    }
    auto strings = server->serviceSuite.stringService;
    auto properties = server->serviceSuite.propertyService;
    auto extended = server->serviceSuite.propertyService2;
    auto records = &server->recordSuite;
    auto record = TriglavPlugInGetFilterInitializeRecord(records);
    if (!strings || !properties || !extended || !record ||
        !strings->releaseProc || !strings->createWithUnicodeStringProc || !strings->createWithStringIDProc ||
        !properties->createProc || !properties->releaseProc || !properties->addItemProc ||
        !properties->setDecimalMinValueProc || !properties->setDecimalMaxValueProc ||
        !properties->setDecimalDefaultValueProc || !properties->setDecimalValueProc || !properties->getDecimalValueProc ||
        !extended->setItemStoreValueProc ||
        !extended->addEnumerationItemProc || !extended->setEnumerationDefaultValueProc ||
        !extended->setEnumerationValueProc || !extended->getEnumerationValueProc ||
        !extended->setPointDefaultValueKindProc || !extended->setPointMinMaxValueKindProc ||
        !extended->getPointValueProc ||
        !record->setFilterCategoryNameProc || !record->setFilterNameProc || !record->setCanPreviewProc ||
        !record->setTargetKindsProc || !record->setPropertyProc || !record->setPropertyCallBackProc) {
        log("required SDK service", -1);
        return false;
    }

    struct Resources {
        TriglavPlugInStringService* strings;
        TriglavPlugInPropertyService* properties;
        std::array<TriglavPlugInStringObject, 11> captions{};
        TriglavPlugInPropertyObject object = nullptr;
        ~Resources() {
            if (object) properties->releaseProc(object);
            for (auto s : captions) {
                if (s) strings->releaseProc(s);
            }
        }
    } owned{ strings, properties };

    auto check = [&](const char* step, TriglavPlugInInt value) {
        if (value != kTriglavPlugInAPIResultSuccess) log(step, value);
        return value == kTriglavPlugInAPIResultSuccess;
    };
#define RADIAL_SDK(call) do { if (!check(#call, (call))) return false; } while (false)

    // String table IDs 101..111 match SmoothFilter_RadialBlur.rc.
    const wchar_t* ids[11] = {
        L"STRID_FILTERPLUGIN_CATEGORYNAME",
        L"STRID_FILTERPLUGIN_RADIALBLUR",
        L"STRID_FILTERPLUGIN_RADIALBLUR_AMOUNT",
        L"STRID_FILTERPLUGIN_RADIALBLUR_DIRECTION",
        L"STRID_FILTERPLUGIN_RADIALBLUR_METHOD",
        L"STRID_FILTERPLUGIN_RADIALBLUR_CENTER",
        L"STRID_FILTERPLUGIN_RADIALBLUR_DIR_BOTH",
        L"STRID_FILTERPLUGIN_RADIALBLUR_DIR_OUTWARD",
        L"STRID_FILTERPLUGIN_RADIALBLUR_DIR_INWARD",
        L"STRID_FILTERPLUGIN_RADIALBLUR_METHOD_BOX",
        L"STRID_FILTERPLUGIN_RADIALBLUR_METHOD_SMOOTH",
    };
    for (int i = 0; i < 11; ++i) {
        wchar_t text[4096]{};
        unsigned count = 0;
        if (lookup(text, 4096, ids[i], &count) && count > 1 && count <= 4096) {
            RADIAL_SDK(strings->createWithUnicodeStringProc(
                &owned.captions[i],
                reinterpret_cast<const TriglavPlugInUniChar*>(text),
                static_cast<TriglavPlugInInt>(count - 1)));
        } else {
            RADIAL_SDK(strings->createWithStringIDProc(&owned.captions[i], 101 + i, server->hostObject));
        }
        if (!owned.captions[i]) {
            log("null caption", i);
            return false;
        }
    }

    auto host = server->hostObject;
    RADIAL_SDK(TriglavPlugInFilterInitializeSetFilterCategoryName(records, host, owned.captions[0], 'c'));
    RADIAL_SDK(TriglavPlugInFilterInitializeSetFilterName(records, host, owned.captions[1], 'r'));
    RADIAL_SDK(TriglavPlugInFilterInitializeSetCanPreview(records, host, true));
    TriglavPlugInInt target = kTriglavPlugInFilterTargetKindRasterLayerRGBAlpha;
    RADIAL_SDK(TriglavPlugInFilterInitializeSetTargetKinds(records, host, &target, 1));

    RADIAL_SDK(properties->createProc(&owned.object));
    if (!owned.object) {
        log("null property object", -1);
        return false;
    }
    auto object = owned.object;

    // 1. Amount (1..20 px, default 5.0) — exact match to official CSP RadialBlur.dll
    RADIAL_SDK(properties->addItemProc(
        object, radial_limits::KeyAmount,
        kTriglavPlugInPropertyValueTypeDecimal, kTriglavPlugInPropertyValueKindPixel,
        kTriglavPlugInPropertyInputKindDefault, owned.captions[2], 'g'));
    RADIAL_SDK(properties->setDecimalMinValueProc(object, radial_limits::KeyAmount, radial_limits::MinAmount));
    RADIAL_SDK(properties->setDecimalMaxValueProc(object, radial_limits::KeyAmount, radial_limits::MaxAmount));
    RADIAL_SDK(properties->setDecimalDefaultValueProc(object, radial_limits::KeyAmount, radial_limits::DefaultAmount));
    RADIAL_SDK(properties->setDecimalValueProc(object, radial_limits::KeyAmount, radial_limits::DefaultAmount));
    RADIAL_SDK(extended->setItemStoreValueProc(object, radial_limits::KeyAmount, kTriglavPlugInBoolTrue));

    // 2. Direction (0=Both, 1=Outward, 2=Inward)
    RADIAL_SDK(properties->addItemProc(
        object, radial_limits::KeyDirection,
        kTriglavPlugInPropertyValueTypeEnumeration, kTriglavPlugInPropertyValueKindDefault,
        kTriglavPlugInPropertyInputKindDefault, owned.captions[3], 'o'));
    for (int v = 0; v < 3; ++v) {
        RADIAL_SDK(extended->addEnumerationItemProc(
            object, radial_limits::KeyDirection, v, owned.captions[6 + v], 'o'));
    }
    RADIAL_SDK(extended->setEnumerationDefaultValueProc(object, radial_limits::KeyDirection, 0));
    RADIAL_SDK(extended->setEnumerationValueProc(object, radial_limits::KeyDirection, 0));
    RADIAL_SDK(extended->setItemStoreValueProc(object, radial_limits::KeyDirection, kTriglavPlugInBoolTrue));

    // 3. Method (0=Box, 1=Smooth)
    RADIAL_SDK(properties->addItemProc(
        object, radial_limits::KeyMethod,
        kTriglavPlugInPropertyValueTypeEnumeration, kTriglavPlugInPropertyValueKindDefault,
        kTriglavPlugInPropertyInputKindDefault, owned.captions[4], 'h'));
    for (int v = 0; v < 2; ++v) {
        RADIAL_SDK(extended->addEnumerationItemProc(
            object, radial_limits::KeyMethod, v, owned.captions[9 + v], 'h'));
    }
    RADIAL_SDK(extended->setEnumerationDefaultValueProc(object, radial_limits::KeyMethod, 0));
    RADIAL_SDK(extended->setEnumerationValueProc(object, radial_limits::KeyMethod, 0));
    RADIAL_SDK(extended->setItemStoreValueProc(object, radial_limits::KeyMethod, kTriglavPlugInBoolTrue));

    // 4. Center point (on-canvas crosshair handle, defaulting to selection/canvas center)
    RADIAL_SDK(properties->addItemProc(
        object, radial_limits::KeyCenter,
        kTriglavPlugInPropertyValueTypePoint, kTriglavPlugInPropertyValueKindDefault,
        kTriglavPlugInPropertyInputKindCanvas, owned.captions[5], 'c'));
    RADIAL_SDK(extended->setPointDefaultValueKindProc(
        object, radial_limits::KeyCenter, kTriglavPlugInPropertyPointDefaultValueKindSelectAreaCenter));
    RADIAL_SDK(extended->setPointMinMaxValueKindProc(
        object, radial_limits::KeyCenter, kTriglavPlugInPropertyPointMinMaxValueKindNo));

    RADIAL_SDK(TriglavPlugInFilterInitializeSetProperty(records, host, object));
    RADIAL_SDK(TriglavPlugInFilterInitializeSetPropertyCallBack(records, host, callback, data));
#undef RADIAL_SDK
    log("registration complete: amount 1..20 default 5, direction/method enums, canvas center point", kTriglavPlugInAPIResultSuccess);
    return true;
}
