#pragma once
#include "TriglavAbi.h"
#include <array>

namespace rotation_limits {
constexpr double MinAmount       = 1.0;
constexpr double MaxAmount       = 90.0;
constexpr double DefaultAmount   = 10.0;
constexpr double MinAspect       = 0.5;
constexpr double MaxAspect       = 2.0;
constexpr double DefaultAspect   = 1.0;
constexpr double MinTilt         = -90.0;
constexpr double MaxTilt         = 90.0;
constexpr double DefaultTilt     = 0.0;

constexpr int KeyAmount          = 1;
constexpr int KeyDirection       = 2;
constexpr int KeyAspectRatio     = 3;
constexpr int KeyTiltAngle       = 4;
constexpr int KeyCenter          = 5;
}

// Keep SDK property registration pure and decoupled from D3D11/CSP host state so
// every host API return code and cleanup path can be unit-tested in isolation.
template<class Lookup, class Log>
bool InitializeRotationProperties(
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
        std::array<TriglavPlugInStringObject, 10> captions{};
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
#define ROTATION_SDK(call) do { if (!check(#call, (call))) return false; } while (false)

    // String table IDs 101..110 match SmoothFilter_RotationBlur.rc.
    const wchar_t* ids[10] = {
        L"STRID_FILTERPLUGIN_CATEGORYNAME",
        L"STRID_FILTERPLUGIN_ROTATIONBLUR",
        L"STRID_FILTERPLUGIN_ROTATIONBLUR_AMOUNT",
        L"STRID_FILTERPLUGIN_ROTATIONBLUR_DIRECTION",
        L"STRID_FILTERPLUGIN_ROTATIONBLUR_ASPECT",
        L"STRID_FILTERPLUGIN_ROTATIONBLUR_TILT",
        L"STRID_FILTERPLUGIN_ROTATIONBLUR_CENTER",
        L"STRID_FILTERPLUGIN_ROTATIONBLUR_DIR_CW",
        L"STRID_FILTERPLUGIN_ROTATIONBLUR_DIR_CCW",
        L"STRID_FILTERPLUGIN_ROTATIONBLUR_DIR_BOTH",
    };
    for (int i = 0; i < 10; ++i) {
        wchar_t text[4096]{};
        unsigned count = 0;
        if (lookup(text, 4096, ids[i], &count) && count > 1 && count <= 4096) {
            ROTATION_SDK(strings->createWithUnicodeStringProc(
                &owned.captions[i],
                reinterpret_cast<const TriglavPlugInUniChar*>(text),
                static_cast<TriglavPlugInInt>(count - 1)));
        } else {
            ROTATION_SDK(strings->createWithStringIDProc(&owned.captions[i], 101 + i, server->hostObject));
        }
        if (!owned.captions[i]) {
            log("null caption", i);
            return false;
        }
    }

    auto host = server->hostObject;
    ROTATION_SDK(TriglavPlugInFilterInitializeSetFilterCategoryName(records, host, owned.captions[0], 'c'));
    ROTATION_SDK(TriglavPlugInFilterInitializeSetFilterName(records, host, owned.captions[1], 's'));
    ROTATION_SDK(TriglavPlugInFilterInitializeSetCanPreview(records, host, true));
    TriglavPlugInInt target = kTriglavPlugInFilterTargetKindRasterLayerRGBAlpha;
    ROTATION_SDK(TriglavPlugInFilterInitializeSetTargetKinds(records, host, &target, 1));

    ROTATION_SDK(properties->createProc(&owned.object));
    if (!owned.object) {
        log("null property object", -1);
        return false;
    }
    auto object = owned.object;

    // 1. Amount (1..90 deg, default 10) — exact match to official CSP TPPRotationBlur.dll
    ROTATION_SDK(properties->addItemProc(
        object, rotation_limits::KeyAmount,
        kTriglavPlugInPropertyValueTypeDecimal, kTriglavPlugInPropertyValueKindDefault,
        kTriglavPlugInPropertyInputKindDefault, owned.captions[2], 'a'));
    ROTATION_SDK(properties->setDecimalMinValueProc(object, rotation_limits::KeyAmount, rotation_limits::MinAmount));
    ROTATION_SDK(properties->setDecimalMaxValueProc(object, rotation_limits::KeyAmount, rotation_limits::MaxAmount));
    ROTATION_SDK(properties->setDecimalDefaultValueProc(object, rotation_limits::KeyAmount, rotation_limits::DefaultAmount));
    ROTATION_SDK(properties->setDecimalValueProc(object, rotation_limits::KeyAmount, rotation_limits::DefaultAmount));
    ROTATION_SDK(extended->setItemStoreValueProc(object, rotation_limits::KeyAmount, kTriglavPlugInBoolTrue));

    // 2. Direction (0=Clockwise, 1=Counterclockwise, 2=Both Directions)
    ROTATION_SDK(properties->addItemProc(
        object, rotation_limits::KeyDirection,
        kTriglavPlugInPropertyValueTypeEnumeration, kTriglavPlugInPropertyValueKindDefault,
        kTriglavPlugInPropertyInputKindDefault, owned.captions[3], 'd'));
    for (int v = 0; v < 3; ++v) {
        ROTATION_SDK(extended->addEnumerationItemProc(
            object, rotation_limits::KeyDirection, v, owned.captions[7 + v], 'd'));
    }
    ROTATION_SDK(extended->setEnumerationDefaultValueProc(object, rotation_limits::KeyDirection, 0));
    ROTATION_SDK(extended->setEnumerationValueProc(object, rotation_limits::KeyDirection, 0));
    ROTATION_SDK(extended->setItemStoreValueProc(object, rotation_limits::KeyDirection, kTriglavPlugInBoolTrue));

    // 3. Ellipse Aspect Ratio (0.5..2.0, default 1.0)
    ROTATION_SDK(properties->addItemProc(
        object, rotation_limits::KeyAspectRatio,
        kTriglavPlugInPropertyValueTypeDecimal, kTriglavPlugInPropertyValueKindDefault,
        kTriglavPlugInPropertyInputKindDefault, owned.captions[4], 'r'));
    ROTATION_SDK(properties->setDecimalMinValueProc(object, rotation_limits::KeyAspectRatio, rotation_limits::MinAspect));
    ROTATION_SDK(properties->setDecimalMaxValueProc(object, rotation_limits::KeyAspectRatio, rotation_limits::MaxAspect));
    ROTATION_SDK(properties->setDecimalDefaultValueProc(object, rotation_limits::KeyAspectRatio, rotation_limits::DefaultAspect));
    ROTATION_SDK(properties->setDecimalValueProc(object, rotation_limits::KeyAspectRatio, rotation_limits::DefaultAspect));
    ROTATION_SDK(extended->setItemStoreValueProc(object, rotation_limits::KeyAspectRatio, kTriglavPlugInBoolTrue));

    // 4. Ellipse Tilt Angle (-90..90 deg, default 0.0)
    ROTATION_SDK(properties->addItemProc(
        object, rotation_limits::KeyTiltAngle,
        kTriglavPlugInPropertyValueTypeDecimal, kTriglavPlugInPropertyValueKindDefault,
        kTriglavPlugInPropertyInputKindDefault, owned.captions[5], 't'));
    ROTATION_SDK(properties->setDecimalMinValueProc(object, rotation_limits::KeyTiltAngle, rotation_limits::MinTilt));
    ROTATION_SDK(properties->setDecimalMaxValueProc(object, rotation_limits::KeyTiltAngle, rotation_limits::MaxTilt));
    ROTATION_SDK(properties->setDecimalDefaultValueProc(object, rotation_limits::KeyTiltAngle, rotation_limits::DefaultTilt));
    ROTATION_SDK(properties->setDecimalValueProc(object, rotation_limits::KeyTiltAngle, rotation_limits::DefaultTilt));
    ROTATION_SDK(extended->setItemStoreValueProc(object, rotation_limits::KeyTiltAngle, kTriglavPlugInBoolTrue));

    // 5. Ellipse Center (on-canvas crosshair handle defaulting to selection/canvas center)
    ROTATION_SDK(properties->addItemProc(
        object, rotation_limits::KeyCenter,
        kTriglavPlugInPropertyValueTypePoint, kTriglavPlugInPropertyValueKindDefault,
        kTriglavPlugInPropertyInputKindCanvas, owned.captions[6], 'c'));
    ROTATION_SDK(extended->setPointDefaultValueKindProc(
        object, rotation_limits::KeyCenter, kTriglavPlugInPropertyPointDefaultValueKindSelectAreaCenter));
    ROTATION_SDK(extended->setPointMinMaxValueKindProc(
        object, rotation_limits::KeyCenter, kTriglavPlugInPropertyPointMinMaxValueKindNo));

    ROTATION_SDK(TriglavPlugInFilterInitializeSetProperty(records, host, object));
    ROTATION_SDK(TriglavPlugInFilterInitializeSetPropertyCallBack(records, host, callback, data));
#undef ROTATION_SDK
    log("registration complete: amount 1..90 default 10, direction enum, aspect 0.5..2.0, tilt -90..90, canvas center point", kTriglavPlugInAPIResultSuccess);
    return true;
}
