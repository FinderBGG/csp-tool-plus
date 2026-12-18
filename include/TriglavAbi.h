#pragma once
/*
 * TriglavAbi.h — Frozen Wave 0 Clean-Room x64 Windows Host Plugin ABI Header
 *
 * Ownership: Integrator / Release Gate (read-only after Wave 0 freeze).
 *
 * Independent pure C11 / C++17+ binary-interface declaration describing the
 * host-to-plugin call table, record/service slot offsets, and selector/property
 * numeric constants used by Windows x64 paint hosts (CSP 5.x / UDM 4.x).
 *
 * Verified at compile time by tests/triglav_abi_layout_tests.cpp.
 */

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
#define TRIGLAV_PLUGIN_API      __cdecl
#define TRIGLAV_PLUGIN_CALLBACK __cdecl
#else
#define TRIGLAV_PLUGIN_API
#define TRIGLAV_PLUGIN_CALLBACK
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * 1. Fundamental Scalar & Opaque Handle Types (Windows x64 ABI)
 * ============================================================================ */

typedef long           TriglavPlugInInt;
typedef unsigned char  TriglavPlugInBool;
typedef double         TriglavPlugInDouble;
typedef unsigned char  TriglavPlugInUInt8;
typedef unsigned short TriglavPlugInUniChar;
typedef void*          TriglavPlugInPtr;

typedef struct TriglavHostHandle*      TriglavPlugInHostObject;
typedef struct TriglavStringHandle*    TriglavPlugInStringObject;
typedef struct TriglavPropertyHandle*  TriglavPlugInPropertyObject;
typedef struct TriglavBitmapHandle*    TriglavPlugInBitmapObject;
typedef struct TriglavOffscreenHandle* TriglavPlugInOffscreenObject;

/* ============================================================================
 * 2. Numeric Protocol Constants
 * ============================================================================ */

enum {
    kTriglavPlugInNeedHostVersion = 1,

    kTriglavPlugInBoolFalse = 0,
    kTriglavPlugInBoolTrue  = 1,

    kTriglavPlugInAPIResultSuccess  = 0,
    kTriglavPlugInAPIResultFailed   = -1,
    kTriglavPlugInCallResultSuccess = 0,
    kTriglavPlugInCallResultFailed  = -1,

    /* Plugin entrypoint selectors */
    kTriglavPlugInSelectorModuleInitialize = 0x101,
    kTriglavPlugInSelectorModuleTerminate  = 0x102,
    kTriglavPlugInSelectorFilterInitialize = 0x201,
    kTriglavPlugInSelectorFilterRun        = 0x202,
    kTriglavPlugInSelectorFilterTerminate  = 0x203,

    /* Module & filter target kinds */
    kTriglavPlugInModuleSwitchKindFilter             = 0x4380,
    kTriglavPlugInFilterTargetKindRasterLayerRGBAlpha = 0x102,

    /* Filter run process states & return dispositions */
    kTriglavPlugInFilterRunProcessStateStart = 0x101,
    kTriglavPlugInFilterRunProcessStateEnd   = 0x103,
    kTriglavPlugInFilterRunProcessStateAbort = 0x104,

    kTriglavPlugInFilterRunProcessResultContinue = 0x101,
    kTriglavPlugInFilterRunProcessResultRestart  = 0x102,
    kTriglavPlugInFilterRunProcessResultExit     = 0x103,

    /* Bitmap & offscreen format constants */
    kTriglavPlugInBitmapScanlineHorizontalLeftTop = 0x10,
    kTriglavPlugInOffscreenChannelOrderRGBAlpha   = 0x3,
    kTriglavPlugInOffscreenCopyModeNormal         = 0x1,

    /* Property value types, value kinds, input kinds & callback notifications */
    kTriglavPlugInPropertyValueTypeVoid        = 0x00,
    kTriglavPlugInPropertyValueTypeBoolean     = 0x01,
    kTriglavPlugInPropertyValueTypeEnumeration = 0x02,
    kTriglavPlugInPropertyValueTypeInteger     = 0x11,
    kTriglavPlugInPropertyValueTypeDecimal     = 0x12,
    kTriglavPlugInPropertyValueTypePoint       = 0x21,

    kTriglavPlugInPropertyValueKindDefault = 0x11,
    kTriglavPlugInPropertyValueKindPixel   = 0x21,

    kTriglavPlugInPropertyInputKindHide       = 0x10,
    kTriglavPlugInPropertyInputKindDefault    = 0x11,
    kTriglavPlugInPropertyInputKindPushButton = 0x21,
    kTriglavPlugInPropertyInputKindCanvas     = 0x31,

    kTriglavPlugInPropertyPointDefaultValueKindSelectAreaCenter = 0x35,
    kTriglavPlugInPropertyPointMinMaxValueKindNo                = 0x22,

    kTriglavPlugInPropertyCallBackNotifyValueChanged = 0x11,
    kTriglavPlugInPropertyCallBackNotifyButtonPushed = 0x21,
    kTriglavPlugInPropertyCallBackResultNoModify     = 0x01,
    kTriglavPlugInPropertyCallBackResultModify       = 0x02
};

/* ============================================================================
 * 3. Packed Geometry, Color, Record Tables, Service Tables & Server Layout
 * ============================================================================ */

#pragma pack(push, 1)

typedef struct TriglavPlugInPoint {
    TriglavPlugInInt x;
    TriglavPlugInInt y;
} TriglavPlugInPoint;

typedef struct TriglavPlugInRect {
    TriglavPlugInInt left;
    TriglavPlugInInt top;
    TriglavPlugInInt right;
    TriglavPlugInInt bottom;
} TriglavPlugInRect;

typedef struct TriglavPlugInRGBColor {
    TriglavPlugInUInt8 red;
    TriglavPlugInUInt8 green;
    TriglavPlugInUInt8 blue;
} TriglavPlugInRGBColor;

typedef void (TRIGLAV_PLUGIN_CALLBACK *TriglavPlugInPropertyCallBackProc)(
    TriglavPlugInInt*           result,
    TriglavPlugInPropertyObject propertyObject,
    const TriglavPlugInInt      itemKey,
    const TriglavPlugInInt      notify,
    TriglavPlugInPtr            data);

/* --- Record Table: Module Initialize (size = 0x18) --- */
typedef struct TriglavPlugInModuleInitializeRecord {
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *getHostVersionProc)(
        TriglavPlugInInt* hostVersion,
        TriglavPlugInHostObject hostObject);
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *setModuleIDProc)(
        TriglavPlugInHostObject hostObject,
        TriglavPlugInStringObject moduleID);
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *setModuleKindProc)(
        TriglavPlugInHostObject hostObject,
        TriglavPlugInInt moduleKind);
} TriglavPlugInModuleInitializeRecord;

/* --- Record Table: Filter Initialize (size = 0x38) --- */
typedef struct TriglavPlugInFilterInitializeRecord {
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *setFilterCategoryNameProc)(
        TriglavPlugInHostObject hostObject,
        TriglavPlugInStringObject categoryName,
        char accessKey);
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *setFilterNameProc)(
        TriglavPlugInHostObject hostObject,
        TriglavPlugInStringObject filterName,
        char accessKey);
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *setCanPreviewProc)(
        TriglavPlugInHostObject hostObject,
        TriglavPlugInBool canPreview);
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *setUseBlankImageProc)(
        TriglavPlugInHostObject hostObject,
        TriglavPlugInBool useBlankImage);
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *setTargetKindsProc)(
        TriglavPlugInHostObject hostObject,
        const TriglavPlugInInt* targetKinds,
        TriglavPlugInInt targetKindCount);
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *setPropertyProc)(
        TriglavPlugInHostObject hostObject,
        TriglavPlugInPropertyObject propertyObject);
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *setPropertyCallBackProc)(
        TriglavPlugInHostObject hostObject,
        TriglavPlugInPropertyCallBackProc callBackProc,
        TriglavPlugInPtr data);
} TriglavPlugInFilterInitializeRecord;

/* --- Record Table: Filter Run (size = 0x98) --- */
typedef struct TriglavPlugInFilterRunRecord {
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *getPropertyProc)(
        TriglavPlugInPropertyObject* propertyObject,
        TriglavPlugInHostObject hostObject);
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *getCanvasWidthProc)(
        TriglavPlugInInt* width,
        TriglavPlugInHostObject hostObject);
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *getCanvasHeightProc)(
        TriglavPlugInInt* height,
        TriglavPlugInHostObject hostObject);
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *getCanvasResolutionProc)(
        TriglavPlugInDouble* resolution,
        TriglavPlugInHostObject hostObject);
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *getLayerOriginProc)(
        TriglavPlugInPoint* origin,
        TriglavPlugInHostObject hostObject);
    void* reservedSlot05;
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *isAlphaLockedProc)(
        TriglavPlugInBool* alphaLocked,
        TriglavPlugInHostObject hostObject);
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *getSourceOffscreenProc)(
        TriglavPlugInOffscreenObject* offscreen,
        TriglavPlugInHostObject hostObject);
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *getDestinationOffscreenProc)(
        TriglavPlugInOffscreenObject* offscreen,
        TriglavPlugInHostObject hostObject);
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *getSelectAreaRectProc)(
        TriglavPlugInRect* rect,
        TriglavPlugInHostObject hostObject);
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *hasSelectAreaOffscreenProc)(
        TriglavPlugInBool* hasSelectArea,
        TriglavPlugInHostObject hostObject);
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *getSelectAreaOffscreenProc)(
        TriglavPlugInOffscreenObject* offscreen,
        TriglavPlugInHostObject hostObject);
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *updateDestinationOffscreenRectProc)(
        TriglavPlugInHostObject hostObject,
        const TriglavPlugInRect* rect);
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *getMainColorProc)(
        TriglavPlugInRGBColor* color,
        TriglavPlugInUInt8* alpha,
        TriglavPlugInHostObject hostObject);
    void* reservedSlot14;
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *getDrawColorProc)(
        TriglavPlugInRGBColor* color,
        TriglavPlugInUInt8* alpha,
        TriglavPlugInHostObject hostObject);
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *processProc)(
        TriglavPlugInInt* result,
        TriglavPlugInHostObject hostObject,
        TriglavPlugInInt state);
    void* reservedTail[2];
} TriglavPlugInFilterRunRecord;

/* --- Service Table: String (size = 0x50) --- */
typedef struct TriglavPlugInStringService {
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *createWithAsciiStringProc)(
        TriglavPlugInStringObject* stringObject,
        const char* asciiString,
        TriglavPlugInInt length);
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *createWithUnicodeStringProc)(
        TriglavPlugInStringObject* stringObject,
        const TriglavPlugInUniChar* unicodeString,
        TriglavPlugInInt length);
    void* reservedSlot02;
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *createWithStringIDProc)(
        TriglavPlugInStringObject* stringObject,
        TriglavPlugInInt stringID,
        TriglavPlugInHostObject hostObject);
    void* reservedSlot04;
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *releaseProc)(
        TriglavPlugInStringObject stringObject);
    void* reservedTail[4];
} TriglavPlugInStringService;

/* --- Service Table: Bitmap (size = 0x50) --- */
typedef struct TriglavPlugInBitmapService {
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *createProc)(
        TriglavPlugInBitmapObject* bitmapObject,
        TriglavPlugInInt width,
        TriglavPlugInInt height,
        TriglavPlugInInt depth,
        TriglavPlugInInt scanline);
    void* reservedSlot01;
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *releaseProc)(
        TriglavPlugInBitmapObject bitmapObject);
    void* reservedMid[4];
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *getAddressProc)(
        TriglavPlugInPtr* address,
        TriglavPlugInBitmapObject bitmapObject,
        const TriglavPlugInPoint* pos);
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *getRowBytesProc)(
        TriglavPlugInInt* rowBytes,
        TriglavPlugInBitmapObject bitmapObject);
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *getPixelBytesProc)(
        TriglavPlugInInt* pixelBytes,
        TriglavPlugInBitmapObject bitmapObject);
} TriglavPlugInBitmapService;

/* --- Service Table: Offscreen (size = 0xA0) --- */
typedef struct TriglavPlugInOffscreenService {
    void* reservedHead[5];
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *getRectProc)(
        TriglavPlugInRect* rect,
        TriglavPlugInOffscreenObject offscreenObject);
    void* reservedSlot06;
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *getChannelOrderProc)(
        TriglavPlugInInt* channelOrder,
        TriglavPlugInOffscreenObject offscreenObject);
    void* reservedMid[10];
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *getBitmapProc)(
        TriglavPlugInBitmapObject bitmapObject,
        const TriglavPlugInPoint* bitmapPos,
        TriglavPlugInOffscreenObject offscreenObject,
        const TriglavPlugInPoint* offscreenPos,
        TriglavPlugInInt width,
        TriglavPlugInInt height,
        TriglavPlugInInt copyMode);
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *setBitmapProc)(
        TriglavPlugInOffscreenObject offscreenObject,
        const TriglavPlugInPoint* offscreenPos,
        TriglavPlugInBitmapObject bitmapObject,
        const TriglavPlugInPoint* bitmapPos,
        TriglavPlugInInt width,
        TriglavPlugInInt height,
        TriglavPlugInInt copyMode);
} TriglavPlugInOffscreenService;

/* --- Service Table: Offscreen2 (size = 0x08) --- */
typedef struct TriglavPlugInOffscreenService2 {
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *getBitmapNormalAlphaChannelIndexProc)(
        TriglavPlugInInt* alphaIndex,
        TriglavPlugInOffscreenObject offscreenObject);
} TriglavPlugInOffscreenService2;

/* --- Service Table: Property (size = 0xC0) --- */
typedef struct TriglavPlugInPropertyService {
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *createProc)(
        TriglavPlugInPropertyObject* propertyObject);
    void* reservedSlot01;
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *releaseProc)(
        TriglavPlugInPropertyObject propertyObject);
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *addItemProc)(
        TriglavPlugInPropertyObject propertyObject,
        TriglavPlugInInt itemKey,
        TriglavPlugInInt valueType,
        TriglavPlugInInt valueKind,
        TriglavPlugInInt inputKind,
        TriglavPlugInStringObject caption,
        char accessKey);
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *setBooleanValueProc)(
        TriglavPlugInPropertyObject propertyObject,
        TriglavPlugInInt itemKey,
        TriglavPlugInBool value);
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *getBooleanValueProc)(
        TriglavPlugInBool* value,
        TriglavPlugInPropertyObject propertyObject,
        TriglavPlugInInt itemKey);
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *setBooleanDefaultValueProc)(
        TriglavPlugInPropertyObject propertyObject,
        TriglavPlugInInt itemKey,
        TriglavPlugInBool defaultValue);
    void* reservedSlot07;
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *setIntegerValueProc)(
        TriglavPlugInPropertyObject propertyObject,
        TriglavPlugInInt itemKey,
        TriglavPlugInInt value);
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *getIntegerValueProc)(
        TriglavPlugInInt* value,
        TriglavPlugInPropertyObject propertyObject,
        TriglavPlugInInt itemKey);
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *setIntegerDefaultValueProc)(
        TriglavPlugInPropertyObject propertyObject,
        TriglavPlugInInt itemKey,
        TriglavPlugInInt defaultValue);
    void* reservedSlot11;
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *setIntegerMinValueProc)(
        TriglavPlugInPropertyObject propertyObject,
        TriglavPlugInInt itemKey,
        TriglavPlugInInt minValue);
    void* reservedSlot13;
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *setIntegerMaxValueProc)(
        TriglavPlugInPropertyObject propertyObject,
        TriglavPlugInInt itemKey,
        TriglavPlugInInt maxValue);
    void* reservedSlot15;
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *setDecimalValueProc)(
        TriglavPlugInPropertyObject propertyObject,
        TriglavPlugInInt itemKey,
        TriglavPlugInDouble value);
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *getDecimalValueProc)(
        TriglavPlugInDouble* value,
        TriglavPlugInPropertyObject propertyObject,
        TriglavPlugInInt itemKey);
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *setDecimalDefaultValueProc)(
        TriglavPlugInPropertyObject propertyObject,
        TriglavPlugInInt itemKey,
        TriglavPlugInDouble defaultValue);
    void* reservedSlot19;
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *setDecimalMinValueProc)(
        TriglavPlugInPropertyObject propertyObject,
        TriglavPlugInInt itemKey,
        TriglavPlugInDouble minValue);
    void* reservedSlot21;
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *setDecimalMaxValueProc)(
        TriglavPlugInPropertyObject propertyObject,
        TriglavPlugInInt itemKey,
        TriglavPlugInDouble maxValue);
    void* reservedSlot23;
} TriglavPlugInPropertyService;

/* --- Service Table: Property2 (size = 0xC0) --- */
typedef struct TriglavPlugInPropertyService2 {
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *setItemStoreValueProc)(
        TriglavPlugInPropertyObject propertyObject,
        TriglavPlugInInt itemKey,
        TriglavPlugInBool storeValue);
    void* reservedSlot01;
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *getPointValueProc)(
        TriglavPlugInPoint* value,
        TriglavPlugInPropertyObject propertyObject,
        TriglavPlugInInt itemKey);
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *setPointDefaultValueKindProc)(
        TriglavPlugInPropertyObject propertyObject,
        TriglavPlugInInt itemKey,
        TriglavPlugInInt defaultValueKind);
    void* reservedMidA[3];
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *setPointMinMaxValueKindProc)(
        TriglavPlugInPropertyObject propertyObject,
        TriglavPlugInInt itemKey,
        TriglavPlugInInt minMaxValueKind);
    void* reservedMidB[5];
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *setEnumerationValueProc)(
        TriglavPlugInPropertyObject propertyObject,
        TriglavPlugInInt itemKey,
        TriglavPlugInInt value);
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *getEnumerationValueProc)(
        TriglavPlugInInt* value,
        TriglavPlugInPropertyObject propertyObject,
        TriglavPlugInInt itemKey);
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *setEnumerationDefaultValueProc)(
        TriglavPlugInPropertyObject propertyObject,
        TriglavPlugInInt itemKey,
        TriglavPlugInInt defaultValue);
    void* reservedSlot16;
    TriglavPlugInInt (TRIGLAV_PLUGIN_CALLBACK *addEnumerationItemProc)(
        TriglavPlugInPropertyObject propertyObject,
        TriglavPlugInInt itemKey,
        TriglavPlugInInt enumValue,
        TriglavPlugInStringObject caption,
        char accessKey);
    void* reservedTail[6];
} TriglavPlugInPropertyService2;

/* --- Record Suite Container (size = 0x800, 256 pointer slots) --- */
typedef struct TriglavPlugInRecordSuite {
    TriglavPlugInModuleInitializeRecord* moduleInitializeRecord; /* +0x0000 */
    void* reservedHead[4];                                       /* +0x0008..+0x0020 */
    TriglavPlugInFilterInitializeRecord* filterInitializeRecord; /* +0x0028 */
    TriglavPlugInFilterRunRecord*        filterRunRecord;        /* +0x0030 */
    void* reservedTail[249];                                     /* +0x0038..+0x07F8 */
} TriglavPlugInRecordSuite;

/* --- Service Suite Container (size = 0x800, 256 pointer slots) --- */
typedef struct TriglavPlugInServiceSuite {
    TriglavPlugInStringService*     stringService;     /* +0x0000 */
    TriglavPlugInBitmapService*     bitmapService;     /* +0x0008 */
    TriglavPlugInOffscreenService*  offscreenService;  /* +0x0010 */
    void*                           reservedSlot03;    /* +0x0018 */
    TriglavPlugInPropertyService*   propertyService;   /* +0x0020 */
    void*                           reservedMid[3];    /* +0x0028..+0x0038 */
    TriglavPlugInOffscreenService2* offscreenService2; /* +0x0040 */
    TriglavPlugInPropertyService2*  propertyService2;  /* +0x0048 */
    void*                           reservedTail[246]; /* +0x0050..+0x07F8 */
} TriglavPlugInServiceSuite;

/* --- Host Plugin Server Root (size = 0x1008) --- */
typedef struct TriglavPlugInServer {
    TriglavPlugInRecordSuite  recordSuite;  /* +0x0000 */
    TriglavPlugInServiceSuite serviceSuite; /* +0x0800 */
    TriglavPlugInHostObject   hostObject;   /* +0x1000 */
} TriglavPlugInServer;

#pragma pack(pop)

/* ============================================================================
 * 4. Pure C Inline Record-Suite Accessor Wrappers
 * ============================================================================ */

static inline TriglavPlugInModuleInitializeRecord* TriglavPlugInGetModuleInitializeRecord(
    const TriglavPlugInRecordSuite* suite) {
    return suite ? suite->moduleInitializeRecord : NULL;
}

static inline TriglavPlugInFilterInitializeRecord* TriglavPlugInGetFilterInitializeRecord(
    const TriglavPlugInRecordSuite* suite) {
    return suite ? suite->filterInitializeRecord : NULL;
}

static inline TriglavPlugInFilterRunRecord* TriglavPlugInGetFilterRunRecord(
    const TriglavPlugInRecordSuite* suite) {
    return suite ? suite->filterRunRecord : NULL;
}

static inline TriglavPlugInInt TriglavPlugInFilterInitializeSetFilterCategoryName(
    const TriglavPlugInRecordSuite* suite,
    TriglavPlugInHostObject hostObject,
    TriglavPlugInStringObject categoryName,
    char accessKey) {
    TriglavPlugInFilterInitializeRecord* r = TriglavPlugInGetFilterInitializeRecord(suite);
    return (r && r->setFilterCategoryNameProc)
        ? r->setFilterCategoryNameProc(hostObject, categoryName, accessKey)
        : kTriglavPlugInAPIResultFailed;
}

static inline TriglavPlugInInt TriglavPlugInFilterInitializeSetFilterName(
    const TriglavPlugInRecordSuite* suite,
    TriglavPlugInHostObject hostObject,
    TriglavPlugInStringObject filterName,
    char accessKey) {
    TriglavPlugInFilterInitializeRecord* r = TriglavPlugInGetFilterInitializeRecord(suite);
    return (r && r->setFilterNameProc)
        ? r->setFilterNameProc(hostObject, filterName, accessKey)
        : kTriglavPlugInAPIResultFailed;
}

static inline TriglavPlugInInt TriglavPlugInFilterInitializeSetCanPreview(
    const TriglavPlugInRecordSuite* suite,
    TriglavPlugInHostObject hostObject,
    TriglavPlugInBool canPreview) {
    TriglavPlugInFilterInitializeRecord* r = TriglavPlugInGetFilterInitializeRecord(suite);
    return (r && r->setCanPreviewProc)
        ? r->setCanPreviewProc(hostObject, canPreview)
        : kTriglavPlugInAPIResultFailed;
}

static inline TriglavPlugInInt TriglavPlugInFilterInitializeSetUseBlankImage(
    const TriglavPlugInRecordSuite* suite,
    TriglavPlugInHostObject hostObject,
    TriglavPlugInBool useBlankImage) {
    TriglavPlugInFilterInitializeRecord* r = TriglavPlugInGetFilterInitializeRecord(suite);
    return (r && r->setUseBlankImageProc)
        ? r->setUseBlankImageProc(hostObject, useBlankImage)
        : kTriglavPlugInAPIResultFailed;
}

static inline TriglavPlugInInt TriglavPlugInFilterInitializeSetTargetKinds(
    const TriglavPlugInRecordSuite* suite,
    TriglavPlugInHostObject hostObject,
    const TriglavPlugInInt* targetKinds,
    TriglavPlugInInt targetKindCount) {
    TriglavPlugInFilterInitializeRecord* r = TriglavPlugInGetFilterInitializeRecord(suite);
    return (r && r->setTargetKindsProc)
        ? r->setTargetKindsProc(hostObject, targetKinds, targetKindCount)
        : kTriglavPlugInAPIResultFailed;
}

static inline TriglavPlugInInt TriglavPlugInFilterInitializeSetProperty(
    const TriglavPlugInRecordSuite* suite,
    TriglavPlugInHostObject hostObject,
    TriglavPlugInPropertyObject propertyObject) {
    TriglavPlugInFilterInitializeRecord* r = TriglavPlugInGetFilterInitializeRecord(suite);
    return (r && r->setPropertyProc)
        ? r->setPropertyProc(hostObject, propertyObject)
        : kTriglavPlugInAPIResultFailed;
}

static inline TriglavPlugInInt TriglavPlugInFilterInitializeSetPropertyCallBack(
    const TriglavPlugInRecordSuite* suite,
    TriglavPlugInHostObject hostObject,
    TriglavPlugInPropertyCallBackProc callBackProc,
    TriglavPlugInPtr data) {
    TriglavPlugInFilterInitializeRecord* r = TriglavPlugInGetFilterInitializeRecord(suite);
    return (r && r->setPropertyCallBackProc)
        ? r->setPropertyCallBackProc(hostObject, callBackProc, data)
        : kTriglavPlugInAPIResultFailed;
}

static inline TriglavPlugInInt TriglavPlugInFilterRunGetProperty(
    const TriglavPlugInRecordSuite* suite,
    TriglavPlugInPropertyObject* propertyObject,
    TriglavPlugInHostObject hostObject) {
    TriglavPlugInFilterRunRecord* r = TriglavPlugInGetFilterRunRecord(suite);
    return (r && r->getPropertyProc)
        ? r->getPropertyProc(propertyObject, hostObject)
        : kTriglavPlugInAPIResultFailed;
}

static inline TriglavPlugInInt TriglavPlugInFilterRunGetCanvasWidth(
    const TriglavPlugInRecordSuite* suite,
    TriglavPlugInInt* width,
    TriglavPlugInHostObject hostObject) {
    TriglavPlugInFilterRunRecord* r = TriglavPlugInGetFilterRunRecord(suite);
    return (r && r->getCanvasWidthProc)
        ? r->getCanvasWidthProc(width, hostObject)
        : kTriglavPlugInAPIResultFailed;
}

static inline TriglavPlugInInt TriglavPlugInFilterRunGetCanvasHeight(
    const TriglavPlugInRecordSuite* suite,
    TriglavPlugInInt* height,
    TriglavPlugInHostObject hostObject) {
    TriglavPlugInFilterRunRecord* r = TriglavPlugInGetFilterRunRecord(suite);
    return (r && r->getCanvasHeightProc)
        ? r->getCanvasHeightProc(height, hostObject)
        : kTriglavPlugInAPIResultFailed;
}

static inline TriglavPlugInInt TriglavPlugInFilterRunGetSourceOffscreen(
    const TriglavPlugInRecordSuite* suite,
    TriglavPlugInOffscreenObject* offscreen,
    TriglavPlugInHostObject hostObject) {
    TriglavPlugInFilterRunRecord* r = TriglavPlugInGetFilterRunRecord(suite);
    return (r && r->getSourceOffscreenProc)
        ? r->getSourceOffscreenProc(offscreen, hostObject)
        : kTriglavPlugInAPIResultFailed;
}

static inline TriglavPlugInInt TriglavPlugInFilterRunGetDestinationOffscreen(
    const TriglavPlugInRecordSuite* suite,
    TriglavPlugInOffscreenObject* offscreen,
    TriglavPlugInHostObject hostObject) {
    TriglavPlugInFilterRunRecord* r = TriglavPlugInGetFilterRunRecord(suite);
    return (r && r->getDestinationOffscreenProc)
        ? r->getDestinationOffscreenProc(offscreen, hostObject)
        : kTriglavPlugInAPIResultFailed;
}

static inline TriglavPlugInInt TriglavPlugInFilterRunHasSelectAreaOffscreen(
    const TriglavPlugInRecordSuite* suite,
    TriglavPlugInBool* hasSelectArea,
    TriglavPlugInHostObject hostObject) {
    TriglavPlugInFilterRunRecord* r = TriglavPlugInGetFilterRunRecord(suite);
    return (r && r->hasSelectAreaOffscreenProc)
        ? r->hasSelectAreaOffscreenProc(hasSelectArea, hostObject)
        : kTriglavPlugInAPIResultFailed;
}

static inline TriglavPlugInInt TriglavPlugInFilterRunGetSelectAreaOffscreen(
    const TriglavPlugInRecordSuite* suite,
    TriglavPlugInOffscreenObject* offscreen,
    TriglavPlugInHostObject hostObject) {
    TriglavPlugInFilterRunRecord* r = TriglavPlugInGetFilterRunRecord(suite);
    return (r && r->getSelectAreaOffscreenProc)
        ? r->getSelectAreaOffscreenProc(offscreen, hostObject)
        : kTriglavPlugInAPIResultFailed;
}

static inline TriglavPlugInInt TriglavPlugInFilterRunGetSelectAreaRect(
    const TriglavPlugInRecordSuite* suite,
    TriglavPlugInRect* rect,
    TriglavPlugInHostObject hostObject) {
    TriglavPlugInFilterRunRecord* r = TriglavPlugInGetFilterRunRecord(suite);
    return (r && r->getSelectAreaRectProc)
        ? r->getSelectAreaRectProc(rect, hostObject)
        : kTriglavPlugInAPIResultFailed;
}

static inline TriglavPlugInInt TriglavPlugInFilterRunUpdateDestinationOffscreenRect(
    const TriglavPlugInRecordSuite* suite,
    TriglavPlugInHostObject hostObject,
    const TriglavPlugInRect* rect) {
    TriglavPlugInFilterRunRecord* r = TriglavPlugInGetFilterRunRecord(suite);
    return (r && r->updateDestinationOffscreenRectProc)
        ? r->updateDestinationOffscreenRectProc(hostObject, rect)
        : kTriglavPlugInAPIResultFailed;
}

static inline TriglavPlugInInt TriglavPlugInFilterRunProcess(
    const TriglavPlugInRecordSuite* suite,
    TriglavPlugInInt* result,
    TriglavPlugInHostObject hostObject,
    TriglavPlugInInt state) {
    TriglavPlugInFilterRunRecord* r = TriglavPlugInGetFilterRunRecord(suite);
    return (r && r->processProc)
        ? r->processProc(result, hostObject, state)
        : kTriglavPlugInAPIResultFailed;
}

#ifdef __cplusplus
} /* extern "C" */
#endif
