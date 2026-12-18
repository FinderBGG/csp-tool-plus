#pragma once
#include "TriglavAbi.h"
#include <array>

namespace lens_limits {
constexpr int    MinShape          = 3;
constexpr int    MaxShape          = 8;
constexpr int    DefaultShape      = 6; // Hexagon

constexpr double MinRadius         = 1.0;
constexpr double MaxRadius         = 100.0;
constexpr double DefaultRadius     = 20.0;

constexpr double MinRoundness      = 0.0;
constexpr double MaxRoundness      = 100.0;
constexpr double DefaultRoundness  = 0.0;

constexpr int    MinAngle          = -180;
constexpr int    MaxAngle          = 180;
constexpr int    DefaultAngle      = 0;

constexpr double MinBrightness     = 0.0;
constexpr double MaxBrightness     = 100.0;
constexpr double DefaultBrightness = 20.0;

// Order and keys match native CSP URLensBlurFilterDialogBox (1..5).
constexpr int    KeyShape          = 1;
constexpr int    KeyRadius         = 2;
constexpr int    KeyRoundness      = 3;
constexpr int    KeyAngle          = 4;
constexpr int    KeyBrightness     = 5;
}

// Pure SDK property registration decoupled from D3D11/CSP host state so every
// return code and cleanup path can be unit-tested in isolation.
template<class Lookup, class Log>
bool InitializeLensProperties(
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
        !properties->setIntegerMinValueProc || !properties->setIntegerMaxValueProc ||
        !properties->setIntegerDefaultValueProc || !properties->setIntegerValueProc || !properties->getIntegerValueProc ||
        !extended->setItemStoreValueProc ||
        !extended->addEnumerationItemProc || !extended->setEnumerationDefaultValueProc ||
        !extended->setEnumerationValueProc || !extended->getEnumerationValueProc ||
        !record->setFilterCategoryNameProc || !record->setFilterNameProc || !record->setCanPreviewProc ||
        !record->setTargetKindsProc || !record->setPropertyProc || !record->setPropertyCallBackProc) {
        log("required SDK service", -1);
        return false;
    }

    struct Resources {
        TriglavPlugInStringService* strings;
        TriglavPlugInPropertyService* properties;
        std::array<TriglavPlugInStringObject, 13> captions{};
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
#define LENS_SDK(call) do { if (!check(#call, (call))) return false; } while (false)

    // String table IDs 101..113 match SmoothFilter_LensBlur.rc.
    const wchar_t* ids[13] = {
        L"STRID_FILTERPLUGIN_CATEGORYNAME",
        L"STRID_FILTERPLUGIN_LENSBLUR",
        L"STRID_FILTERPLUGIN_LENSBLUR_SHAPE",
        L"STRID_FILTERPLUGIN_LENSBLUR_RADIUS",
        L"STRID_FILTERPLUGIN_LENSBLUR_ROUNDNESS",
        L"STRID_FILTERPLUGIN_LENSBLUR_ANGLE",
        L"STRID_FILTERPLUGIN_LENSBLUR_BRIGHTNESS",
        L"STRID_FILTERPLUGIN_LENSBLUR_SHAPE_3",
        L"STRID_FILTERPLUGIN_LENSBLUR_SHAPE_4",
        L"STRID_FILTERPLUGIN_LENSBLUR_SHAPE_5",
        L"STRID_FILTERPLUGIN_LENSBLUR_SHAPE_6",
        L"STRID_FILTERPLUGIN_LENSBLUR_SHAPE_7",
        L"STRID_FILTERPLUGIN_LENSBLUR_SHAPE_8",
    };
    for (int i = 0; i < 13; ++i) {
        wchar_t text[4096]{};
        unsigned count = 0;
        if (lookup(text, 4096, ids[i], &count) && count > 1 && count <= 4096) {
            LENS_SDK(strings->createWithUnicodeStringProc(
                &owned.captions[i],
                reinterpret_cast<const TriglavPlugInUniChar*>(text),
                static_cast<TriglavPlugInInt>(count - 1)));
        } else {
            LENS_SDK(strings->createWithStringIDProc(&owned.captions[i], 101 + i, server->hostObject));
        }
        if (!owned.captions[i]) {
            log("null caption", i);
            return false;
        }
    }

    auto host = server->hostObject;
    LENS_SDK(TriglavPlugInFilterInitializeSetFilterCategoryName(records, host, owned.captions[0], 'c'));
    LENS_SDK(TriglavPlugInFilterInitializeSetFilterName(records, host, owned.captions[1], 'l'));
    LENS_SDK(TriglavPlugInFilterInitializeSetCanPreview(records, host, true));
    TriglavPlugInInt target = kTriglavPlugInFilterTargetKindRasterLayerRGBAlpha;
    LENS_SDK(TriglavPlugInFilterInitializeSetTargetKinds(records, host, &target, 1));

    LENS_SDK(properties->createProc(&owned.object));
    if (!owned.object) {
        log("null property object", -1);
        return false;
    }
    auto object = owned.object;

    // 1. Highlight Shape (3..8, default 6 = Hexagon)
    LENS_SDK(properties->addItemProc(
        object, lens_limits::KeyShape,
        kTriglavPlugInPropertyValueTypeEnumeration, kTriglavPlugInPropertyValueKindDefault,
        kTriglavPlugInPropertyInputKindDefault, owned.captions[2], 's'));
    const char shapeMnemonics[6] = { 't', 'q', 'p', 'x', 'h', 'o' };
    for (int sides = lens_limits::MinShape; sides <= lens_limits::MaxShape; ++sides) {
        const int idx = sides - lens_limits::MinShape;
        LENS_SDK(extended->addEnumerationItemProc(
            object, lens_limits::KeyShape, sides, owned.captions[7 + idx], shapeMnemonics[idx]));
    }
    LENS_SDK(extended->setEnumerationDefaultValueProc(object, lens_limits::KeyShape, lens_limits::DefaultShape));
    LENS_SDK(extended->setEnumerationValueProc(object, lens_limits::KeyShape, lens_limits::DefaultShape));
    LENS_SDK(extended->setItemStoreValueProc(object, lens_limits::KeyShape, kTriglavPlugInBoolTrue));

    // 2. Strength / Radius (1.0..100.0, default 20.0)
    LENS_SDK(properties->addItemProc(
        object, lens_limits::KeyRadius,
        kTriglavPlugInPropertyValueTypeDecimal, kTriglavPlugInPropertyValueKindPixel,
        kTriglavPlugInPropertyInputKindDefault, owned.captions[3], 'r'));
    LENS_SDK(properties->setDecimalMinValueProc(object, lens_limits::KeyRadius, lens_limits::MinRadius));
    LENS_SDK(properties->setDecimalMaxValueProc(object, lens_limits::KeyRadius, lens_limits::MaxRadius));
    LENS_SDK(properties->setDecimalDefaultValueProc(object, lens_limits::KeyRadius, lens_limits::DefaultRadius));
    LENS_SDK(properties->setDecimalValueProc(object, lens_limits::KeyRadius, lens_limits::DefaultRadius));
    LENS_SDK(extended->setItemStoreValueProc(object, lens_limits::KeyRadius, kTriglavPlugInBoolTrue));

    // 3. Highlight Roundness (0.0..100.0, default 0.0)
    LENS_SDK(properties->addItemProc(
        object, lens_limits::KeyRoundness,
        kTriglavPlugInPropertyValueTypeDecimal, kTriglavPlugInPropertyValueKindDefault,
        kTriglavPlugInPropertyInputKindDefault, owned.captions[4], 'o'));
    LENS_SDK(properties->setDecimalMinValueProc(object, lens_limits::KeyRoundness, lens_limits::MinRoundness));
    LENS_SDK(properties->setDecimalMaxValueProc(object, lens_limits::KeyRoundness, lens_limits::MaxRoundness));
    LENS_SDK(properties->setDecimalDefaultValueProc(object, lens_limits::KeyRoundness, lens_limits::DefaultRoundness));
    LENS_SDK(properties->setDecimalValueProc(object, lens_limits::KeyRoundness, lens_limits::DefaultRoundness));
    LENS_SDK(extended->setItemStoreValueProc(object, lens_limits::KeyRoundness, kTriglavPlugInBoolTrue));

    // 4. Highlight Angle (-180..180 deg, default 0)
    LENS_SDK(properties->addItemProc(
        object, lens_limits::KeyAngle,
        kTriglavPlugInPropertyValueTypeInteger, kTriglavPlugInPropertyValueKindDefault,
        kTriglavPlugInPropertyInputKindDefault, owned.captions[5], 'a'));
    LENS_SDK(properties->setIntegerMinValueProc(object, lens_limits::KeyAngle, lens_limits::MinAngle));
    LENS_SDK(properties->setIntegerMaxValueProc(object, lens_limits::KeyAngle, lens_limits::MaxAngle));
    LENS_SDK(properties->setIntegerDefaultValueProc(object, lens_limits::KeyAngle, lens_limits::DefaultAngle));
    LENS_SDK(properties->setIntegerValueProc(object, lens_limits::KeyAngle, lens_limits::DefaultAngle));
    LENS_SDK(extended->setItemStoreValueProc(object, lens_limits::KeyAngle, kTriglavPlugInBoolTrue));

    // 5. Highlight Intensity / Brightness (0.0..100.0, default 20.0)
    LENS_SDK(properties->addItemProc(
        object, lens_limits::KeyBrightness,
        kTriglavPlugInPropertyValueTypeDecimal, kTriglavPlugInPropertyValueKindDefault,
        kTriglavPlugInPropertyInputKindDefault, owned.captions[6], 'b'));
    LENS_SDK(properties->setDecimalMinValueProc(object, lens_limits::KeyBrightness, lens_limits::MinBrightness));
    LENS_SDK(properties->setDecimalMaxValueProc(object, lens_limits::KeyBrightness, lens_limits::MaxBrightness));
    LENS_SDK(properties->setDecimalDefaultValueProc(object, lens_limits::KeyBrightness, lens_limits::DefaultBrightness));
    LENS_SDK(properties->setDecimalValueProc(object, lens_limits::KeyBrightness, lens_limits::DefaultBrightness));
    LENS_SDK(extended->setItemStoreValueProc(object, lens_limits::KeyBrightness, kTriglavPlugInBoolTrue));

    LENS_SDK(TriglavPlugInFilterInitializeSetProperty(records, host, object));
    LENS_SDK(TriglavPlugInFilterInitializeSetPropertyCallBack(records, host, callback, data));
#undef LENS_SDK
    log("registration complete: shape 3..8 default 6, radius 1..100 default 20, roundness 0..100, angle -180..180, brightness 0..100 default 20", kTriglavPlugInAPIResultSuccess);
    return true;
}
