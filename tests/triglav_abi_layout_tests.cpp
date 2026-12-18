/*
 * triglav_abi_layout_tests.cpp — Compile-time & runtime x64 Windows ABI contract
 * verification for TriglavAbi.h, CspPlusExports.h, and CspPlusCoreApi.h.
 *
 * Built strictly with /I cspplus-clean/include only (zero legacy or SDK paths).
 */

#include "TriglavAbi.h"
#include "CspPlusExports.h"
#include "CspPlusCoreApi.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

/* ============================================================================
 * 1. Scalar & Geometry ABI static_assert checks
 * ============================================================================ */

static_assert(sizeof(void*) == 8, "Must compile as Windows x64");

static_assert(sizeof(TriglavPlugInInt) == 4 && alignof(TriglavPlugInInt) == 4, "TriglavPlugInInt");
static_assert(sizeof(TriglavPlugInBool) == 1 && alignof(TriglavPlugInBool) == 1, "TriglavPlugInBool");
static_assert(sizeof(TriglavPlugInDouble) == 8 && alignof(TriglavPlugInDouble) == 8, "TriglavPlugInDouble");
static_assert(sizeof(TriglavPlugInUInt8) == 1 && alignof(TriglavPlugInUInt8) == 1, "TriglavPlugInUInt8");
static_assert(sizeof(TriglavPlugInUniChar) == 2 && alignof(TriglavPlugInUniChar) == 2, "TriglavPlugInUniChar");
static_assert(sizeof(TriglavPlugInPtr) == 8 && alignof(TriglavPlugInPtr) == 8, "TriglavPlugInPtr");

static_assert(sizeof(TriglavPlugInPoint) == 0x08 && alignof(TriglavPlugInPoint) == 1, "TriglavPlugInPoint size/align");
static_assert(offsetof(TriglavPlugInPoint, x) == 0x00, "Point.x");
static_assert(offsetof(TriglavPlugInPoint, y) == 0x04, "Point.y");

static_assert(sizeof(TriglavPlugInRect) == 0x10 && alignof(TriglavPlugInRect) == 1, "TriglavPlugInRect size/align");
static_assert(offsetof(TriglavPlugInRect, left) == 0x00, "Rect.left");
static_assert(offsetof(TriglavPlugInRect, top) == 0x04, "Rect.top");
static_assert(offsetof(TriglavPlugInRect, right) == 0x08, "Rect.right");
static_assert(offsetof(TriglavPlugInRect, bottom) == 0x0C, "Rect.bottom");

static_assert(sizeof(TriglavPlugInRGBColor) == 0x03 && alignof(TriglavPlugInRGBColor) == 1, "RGBColor size/align");
static_assert(offsetof(TriglavPlugInRGBColor, red) == 0x00, "RGBColor.red");
static_assert(offsetof(TriglavPlugInRGBColor, green) == 0x01, "RGBColor.green");
static_assert(offsetof(TriglavPlugInRGBColor, blue) == 0x02, "RGBColor.blue");

/* ============================================================================
 * 2. Server, RecordSuite & ServiceSuite Layout (server+0x0000 / +0x0800 / +0x1000)
 * ============================================================================ */

static_assert(sizeof(TriglavPlugInRecordSuite) == 0x800 && alignof(TriglavPlugInRecordSuite) == 1, "RecordSuite size");
static_assert(offsetof(TriglavPlugInRecordSuite, moduleInitializeRecord) == 0x0000, "RecordSuite.moduleInitializeRecord");
static_assert(offsetof(TriglavPlugInRecordSuite, filterInitializeRecord) == 0x0028, "RecordSuite.filterInitializeRecord");
static_assert(offsetof(TriglavPlugInRecordSuite, filterRunRecord) == 0x0030, "RecordSuite.filterRunRecord");

static_assert(sizeof(TriglavPlugInServiceSuite) == 0x800 && alignof(TriglavPlugInServiceSuite) == 1, "ServiceSuite size");
static_assert(offsetof(TriglavPlugInServiceSuite, stringService) == 0x0000, "ServiceSuite.stringService");
static_assert(offsetof(TriglavPlugInServiceSuite, bitmapService) == 0x0008, "ServiceSuite.bitmapService");
static_assert(offsetof(TriglavPlugInServiceSuite, offscreenService) == 0x0010, "ServiceSuite.offscreenService");
static_assert(offsetof(TriglavPlugInServiceSuite, propertyService) == 0x0020, "ServiceSuite.propertyService");
static_assert(offsetof(TriglavPlugInServiceSuite, offscreenService2) == 0x0040, "ServiceSuite.offscreenService2");
static_assert(offsetof(TriglavPlugInServiceSuite, propertyService2) == 0x0048, "ServiceSuite.propertyService2");

static_assert(sizeof(TriglavPlugInServer) == 0x1008 && alignof(TriglavPlugInServer) == 1, "Server size");
static_assert(offsetof(TriglavPlugInServer, recordSuite) == 0x0000, "Server.recordSuite (+0x0000)");
static_assert(offsetof(TriglavPlugInServer, serviceSuite) == 0x0800, "Server.serviceSuite (+0x0800)");
static_assert(offsetof(TriglavPlugInServer, hostObject) == 0x1000, "Server.hostObject (+0x1000)");

/* ============================================================================
 * 3. Record Function Table Offsets
 * ============================================================================ */

static_assert(sizeof(TriglavPlugInModuleInitializeRecord) == 0x18 && alignof(TriglavPlugInModuleInitializeRecord) == 1, "ModInit size");
static_assert(offsetof(TriglavPlugInModuleInitializeRecord, getHostVersionProc) == 0x0000, "ModInit.getHostVersion");
static_assert(offsetof(TriglavPlugInModuleInitializeRecord, setModuleIDProc) == 0x0008, "ModInit.setModuleID");
static_assert(offsetof(TriglavPlugInModuleInitializeRecord, setModuleKindProc) == 0x0010, "ModInit.setModuleKind");

static_assert(sizeof(TriglavPlugInFilterInitializeRecord) == 0x38 && alignof(TriglavPlugInFilterInitializeRecord) == 1, "FltInit size");
static_assert(offsetof(TriglavPlugInFilterInitializeRecord, setFilterCategoryNameProc) == 0x0000, "FltInit.setCategory");
static_assert(offsetof(TriglavPlugInFilterInitializeRecord, setFilterNameProc) == 0x0008, "FltInit.setName");
static_assert(offsetof(TriglavPlugInFilterInitializeRecord, setCanPreviewProc) == 0x0010, "FltInit.setCanPreview");
static_assert(offsetof(TriglavPlugInFilterInitializeRecord, setUseBlankImageProc) == 0x0018, "FltInit.setUseBlankImage");
static_assert(offsetof(TriglavPlugInFilterInitializeRecord, setTargetKindsProc) == 0x0020, "FltInit.setTargetKinds");
static_assert(offsetof(TriglavPlugInFilterInitializeRecord, setPropertyProc) == 0x0028, "FltInit.setProperty");
static_assert(offsetof(TriglavPlugInFilterInitializeRecord, setPropertyCallBackProc) == 0x0030, "FltInit.setPropertyCB");

static_assert(sizeof(TriglavPlugInFilterRunRecord) == 0x98 && alignof(TriglavPlugInFilterRunRecord) == 1, "FltRun size");
static_assert(offsetof(TriglavPlugInFilterRunRecord, getPropertyProc) == 0x0000, "FltRun.getProperty");
static_assert(offsetof(TriglavPlugInFilterRunRecord, getCanvasWidthProc) == 0x0008, "FltRun.getCanvasWidth");
static_assert(offsetof(TriglavPlugInFilterRunRecord, getCanvasHeightProc) == 0x0010, "FltRun.getCanvasHeight");
static_assert(offsetof(TriglavPlugInFilterRunRecord, getCanvasResolutionProc) == 0x0018, "FltRun.getCanvasResolution");
static_assert(offsetof(TriglavPlugInFilterRunRecord, getLayerOriginProc) == 0x0020, "FltRun.getLayerOrigin");
static_assert(offsetof(TriglavPlugInFilterRunRecord, isAlphaLockedProc) == 0x0030, "FltRun.isAlphaLocked");
static_assert(offsetof(TriglavPlugInFilterRunRecord, getSourceOffscreenProc) == 0x0038, "FltRun.getSourceOffscreen");
static_assert(offsetof(TriglavPlugInFilterRunRecord, getDestinationOffscreenProc) == 0x0040, "FltRun.getDestOffscreen");
static_assert(offsetof(TriglavPlugInFilterRunRecord, getSelectAreaRectProc) == 0x0048, "FltRun.getSelectAreaRect");
static_assert(offsetof(TriglavPlugInFilterRunRecord, hasSelectAreaOffscreenProc) == 0x0050, "FltRun.hasSelectAreaOffscreen");
static_assert(offsetof(TriglavPlugInFilterRunRecord, getSelectAreaOffscreenProc) == 0x0058, "FltRun.getSelectAreaOffscreen");
static_assert(offsetof(TriglavPlugInFilterRunRecord, updateDestinationOffscreenRectProc) == 0x0060, "FltRun.updateDestRect");
static_assert(offsetof(TriglavPlugInFilterRunRecord, getMainColorProc) == 0x0068, "FltRun.getMainColor");
static_assert(offsetof(TriglavPlugInFilterRunRecord, getDrawColorProc) == 0x0078, "FltRun.getDrawColor");
static_assert(offsetof(TriglavPlugInFilterRunRecord, processProc) == 0x0080, "FltRun.process");

/* ============================================================================
 * 4. Service Function Table Offsets
 * ============================================================================ */

static_assert(sizeof(TriglavPlugInStringService) == 0x50 && alignof(TriglavPlugInStringService) == 1, "StringSvc size");
static_assert(offsetof(TriglavPlugInStringService, createWithAsciiStringProc) == 0x0000, "StringSvc.ascii");
static_assert(offsetof(TriglavPlugInStringService, createWithUnicodeStringProc) == 0x0008, "StringSvc.unicode");
static_assert(offsetof(TriglavPlugInStringService, createWithStringIDProc) == 0x0018, "StringSvc.stringID");
static_assert(offsetof(TriglavPlugInStringService, releaseProc) == 0x0028, "StringSvc.release");

static_assert(sizeof(TriglavPlugInBitmapService) == 0x50 && alignof(TriglavPlugInBitmapService) == 1, "BitmapSvc size");
static_assert(offsetof(TriglavPlugInBitmapService, createProc) == 0x0000, "BitmapSvc.create");
static_assert(offsetof(TriglavPlugInBitmapService, releaseProc) == 0x0010, "BitmapSvc.release");
static_assert(offsetof(TriglavPlugInBitmapService, getAddressProc) == 0x0038, "BitmapSvc.getAddress");
static_assert(offsetof(TriglavPlugInBitmapService, getRowBytesProc) == 0x0040, "BitmapSvc.getRowBytes");
static_assert(offsetof(TriglavPlugInBitmapService, getPixelBytesProc) == 0x0048, "BitmapSvc.getPixelBytes");

static_assert(sizeof(TriglavPlugInOffscreenService) == 0xA0 && alignof(TriglavPlugInOffscreenService) == 1, "OffscreenSvc size");
static_assert(offsetof(TriglavPlugInOffscreenService, getRectProc) == 0x0028, "OffscreenSvc.getRect");
static_assert(offsetof(TriglavPlugInOffscreenService, getChannelOrderProc) == 0x0038, "OffscreenSvc.getChannelOrder");
static_assert(offsetof(TriglavPlugInOffscreenService, getBitmapProc) == 0x0090, "OffscreenSvc.getBitmap");
static_assert(offsetof(TriglavPlugInOffscreenService, setBitmapProc) == 0x0098, "OffscreenSvc.setBitmap");

static_assert(sizeof(TriglavPlugInOffscreenService2) == 0x08 && alignof(TriglavPlugInOffscreenService2) == 1, "OffscreenSvc2 size");
static_assert(offsetof(TriglavPlugInOffscreenService2, getBitmapNormalAlphaChannelIndexProc) == 0x0000, "OffscreenSvc2.alphaIdx");

static_assert(sizeof(TriglavPlugInPropertyService) == 0xC0 && alignof(TriglavPlugInPropertyService) == 1, "PropSvc size");
static_assert(offsetof(TriglavPlugInPropertyService, createProc) == 0x0000, "PropSvc.create");
static_assert(offsetof(TriglavPlugInPropertyService, releaseProc) == 0x0010, "PropSvc.release");
static_assert(offsetof(TriglavPlugInPropertyService, addItemProc) == 0x0018, "PropSvc.addItem");
static_assert(offsetof(TriglavPlugInPropertyService, setBooleanValueProc) == 0x0020, "PropSvc.setBool");
static_assert(offsetof(TriglavPlugInPropertyService, getBooleanValueProc) == 0x0028, "PropSvc.getBool");
static_assert(offsetof(TriglavPlugInPropertyService, setBooleanDefaultValueProc) == 0x0030, "PropSvc.setBoolDef");
static_assert(offsetof(TriglavPlugInPropertyService, setIntegerValueProc) == 0x0040, "PropSvc.setInt");
static_assert(offsetof(TriglavPlugInPropertyService, getIntegerValueProc) == 0x0048, "PropSvc.getInt");
static_assert(offsetof(TriglavPlugInPropertyService, setIntegerDefaultValueProc) == 0x0050, "PropSvc.setIntDef");
static_assert(offsetof(TriglavPlugInPropertyService, setIntegerMinValueProc) == 0x0060, "PropSvc.setIntMin");
static_assert(offsetof(TriglavPlugInPropertyService, setIntegerMaxValueProc) == 0x0070, "PropSvc.setIntMax");
static_assert(offsetof(TriglavPlugInPropertyService, setDecimalValueProc) == 0x0080, "PropSvc.setDec");
static_assert(offsetof(TriglavPlugInPropertyService, getDecimalValueProc) == 0x0088, "PropSvc.getDec");
static_assert(offsetof(TriglavPlugInPropertyService, setDecimalDefaultValueProc) == 0x0090, "PropSvc.setDecDef");
static_assert(offsetof(TriglavPlugInPropertyService, setDecimalMinValueProc) == 0x00A0, "PropSvc.setDecMin");
static_assert(offsetof(TriglavPlugInPropertyService, setDecimalMaxValueProc) == 0x00B0, "PropSvc.setDecMax");

static_assert(sizeof(TriglavPlugInPropertyService2) == 0xC0 && alignof(TriglavPlugInPropertyService2) == 1, "PropSvc2 size");
static_assert(offsetof(TriglavPlugInPropertyService2, setItemStoreValueProc) == 0x0000, "PropSvc2.setStore");
static_assert(offsetof(TriglavPlugInPropertyService2, getPointValueProc) == 0x0010, "PropSvc2.getPoint");
static_assert(offsetof(TriglavPlugInPropertyService2, setPointDefaultValueKindProc) == 0x0018, "PropSvc2.setPtDefKind");
static_assert(offsetof(TriglavPlugInPropertyService2, setPointMinMaxValueKindProc) == 0x0038, "PropSvc2.setPtMinMaxKind");
static_assert(offsetof(TriglavPlugInPropertyService2, setEnumerationValueProc) == 0x0068, "PropSvc2.setEnum");
static_assert(offsetof(TriglavPlugInPropertyService2, getEnumerationValueProc) == 0x0070, "PropSvc2.getEnum");
static_assert(offsetof(TriglavPlugInPropertyService2, setEnumerationDefaultValueProc) == 0x0078, "PropSvc2.setEnumDef");
static_assert(offsetof(TriglavPlugInPropertyService2, addEnumerationItemProc) == 0x0088, "PropSvc2.addEnumItem");

/* ============================================================================
 * 5. Protocol Selector & Constant Value Checks
 * ============================================================================ */

static_assert(kTriglavPlugInNeedHostVersion == 1, "NeedHostVersion");
static_assert(kTriglavPlugInBoolFalse == 0 && kTriglavPlugInBoolTrue == 1, "Bool constants");
static_assert(kTriglavPlugInAPIResultSuccess == 0, "APIResultSuccess");
static_assert(kTriglavPlugInCallResultSuccess == 0 && kTriglavPlugInCallResultFailed == -1, "CallResult");

static_assert(kTriglavPlugInSelectorModuleInitialize == 0x101, "SelectorModuleInitialize");
static_assert(kTriglavPlugInSelectorModuleTerminate == 0x102, "SelectorModuleTerminate");
static_assert(kTriglavPlugInSelectorFilterInitialize == 0x201, "SelectorFilterInitialize");
static_assert(kTriglavPlugInSelectorFilterRun == 0x202, "SelectorFilterRun");
static_assert(kTriglavPlugInSelectorFilterTerminate == 0x203, "SelectorFilterTerminate");

static_assert(kTriglavPlugInModuleSwitchKindFilter == 0x4380, "ModuleSwitchKindFilter");
static_assert(kTriglavPlugInFilterTargetKindRasterLayerRGBAlpha == 0x102, "TargetKindRasterRGBAlpha");

static_assert(kTriglavPlugInFilterRunProcessStateStart == 0x101, "StateStart");
static_assert(kTriglavPlugInFilterRunProcessStateEnd == 0x103, "StateEnd");
static_assert(kTriglavPlugInFilterRunProcessStateAbort == 0x104, "StateAbort");
static_assert(kTriglavPlugInFilterRunProcessResultContinue == 0x101, "ResultContinue");
static_assert(kTriglavPlugInFilterRunProcessResultRestart == 0x102, "ResultRestart");
static_assert(kTriglavPlugInFilterRunProcessResultExit == 0x103, "ResultExit");

static_assert(kTriglavPlugInBitmapScanlineHorizontalLeftTop == 0x10, "ScanlineHLT");
static_assert(kTriglavPlugInOffscreenChannelOrderRGBAlpha == 0x3, "ChannelOrderRGBAlpha");
static_assert(kTriglavPlugInOffscreenCopyModeNormal == 0x1, "CopyModeNormal");

static_assert(kTriglavPlugInPropertyValueTypeVoid == 0x00, "PropTypeVoid");
static_assert(kTriglavPlugInPropertyValueTypeBoolean == 0x01, "PropTypeBool");
static_assert(kTriglavPlugInPropertyValueTypeEnumeration == 0x02, "PropTypeEnum");
static_assert(kTriglavPlugInPropertyValueTypeInteger == 0x11, "PropTypeInt");
static_assert(kTriglavPlugInPropertyValueTypeDecimal == 0x12, "PropTypeDec");
static_assert(kTriglavPlugInPropertyValueTypePoint == 0x21, "PropTypePoint");
static_assert(kTriglavPlugInPropertyValueKindDefault == 0x11, "ValKindDefault");
static_assert(kTriglavPlugInPropertyValueKindPixel == 0x21, "ValKindPixel");
static_assert(kTriglavPlugInPropertyInputKindHide == 0x10, "InputKindHide");
static_assert(kTriglavPlugInPropertyInputKindDefault == 0x11, "InputKindDefault");
static_assert(kTriglavPlugInPropertyInputKindPushButton == 0x21, "InputKindPushButton");
static_assert(kTriglavPlugInPropertyInputKindCanvas == 0x31, "InputKindCanvas");
static_assert(kTriglavPlugInPropertyPointDefaultValueKindSelectAreaCenter == 0x35, "PtDefSelectCenter");
static_assert(kTriglavPlugInPropertyPointMinMaxValueKindNo == 0x22, "PtMinMaxNo");
static_assert(kTriglavPlugInPropertyCallBackNotifyValueChanged == 0x11, "CBValueChanged");
static_assert(kTriglavPlugInPropertyCallBackNotifyButtonPushed == 0x21, "CBButtonPushed");
static_assert(kTriglavPlugInPropertyCallBackResultNoModify == 0x01, "CBNoModify");
static_assert(kTriglavPlugInPropertyCallBackResultModify == 0x02, "CBModify");

/* ============================================================================
 * 6. CspPlusExports.h & CspPlusCoreApi.h Contract Checks
 * ============================================================================ */

static_assert(sizeof(CspModBrushPixelV1) == 8, "BrushPixelV1");
static_assert(sizeof(CspModBrushStageHooksV1) == 40, "BrushStageHooksV1");
static_assert(sizeof(CspModBrushBridgeV1) == 144, "BrushBridgeV1");
static_assert(offsetof(CspModBrushBridgeV1, defaultRowTry) == 48, "BrushBridgeV1.defaultRowTry");
static_assert(offsetof(CspModBrushBridgeV1, registerRowTryHook) == 88, "BrushBridgeV1.registerRowTryHook");
static_assert(offsetof(CspModBrushBridgeV1, isHookOwned) == 136, "BrushBridgeV1.isHookOwned");
static_assert(sizeof(CspPlus::FeatureState) == 16, "FeatureState");
static_assert(CspPlus::FeatureBits::AllCore == (1u | 2u | 4u | 8u | 16u | 64u | 256u), "FeatureBits::AllCore");

/* ============================================================================
 * 7. Runtime Wrapper Dispatch Verification
 * ============================================================================ */

namespace {
int g_calls = 0;

TriglavPlugInInt TRIGLAV_PLUGIN_CALLBACK StubGetCanvasWidth(TriglavPlugInInt* w, TriglavPlugInHostObject) {
    ++g_calls;
    if (w) *w = 1920;
    return kTriglavPlugInAPIResultSuccess;
}

TriglavPlugInInt TRIGLAV_PLUGIN_CALLBACK StubProcess(TriglavPlugInInt* res, TriglavPlugInHostObject, TriglavPlugInInt state) {
    ++g_calls;
    if (res) *res = (state == kTriglavPlugInFilterRunProcessStateEnd)
        ? kTriglavPlugInFilterRunProcessResultExit
        : kTriglavPlugInFilterRunProcessResultContinue;
    return kTriglavPlugInAPIResultSuccess;
}

TriglavPlugInInt TRIGLAV_PLUGIN_CALLBACK StubSetCanPreview(TriglavPlugInHostObject, TriglavPlugInBool v) {
    ++g_calls;
    return v == kTriglavPlugInBoolTrue ? kTriglavPlugInAPIResultSuccess : kTriglavPlugInAPIResultFailed;
}
} // namespace

int main() {
    TriglavPlugInServer server{};
    TriglavPlugInFilterInitializeRecord fltInit{};
    TriglavPlugInFilterRunRecord fltRun{};
    fltInit.setCanPreviewProc = &StubSetCanPreview;
    fltRun.getCanvasWidthProc = &StubGetCanvasWidth;
    fltRun.processProc = &StubProcess;

    server.recordSuite.filterInitializeRecord = &fltInit;
    server.recordSuite.filterRunRecord = &fltRun;
    server.hostObject = reinterpret_cast<TriglavPlugInHostObject>(static_cast<uintptr_t>(0x12345678ULL));

    // Verify raw pointer arithmetic against server+0x0000, +0x0800, +0x1000
    const auto base = reinterpret_cast<uintptr_t>(&server);
    if (reinterpret_cast<uintptr_t>(&server.recordSuite) - base != 0x0000 ||
        reinterpret_cast<uintptr_t>(&server.serviceSuite) - base != 0x0800 ||
        reinterpret_cast<uintptr_t>(&server.hostObject) - base != 0x1000) {
        std::fprintf(stderr, "FAIL: TriglavPlugInServer runtime offset mismatch\n");
        return 1;
    }

    // Verify inline wrappers succeed and safely reject null suite/proc
    TriglavPlugInInt width = 0;
    TriglavPlugInInt disp = 0;
    if (TriglavPlugInFilterInitializeSetCanPreview(&server.recordSuite, server.hostObject, kTriglavPlugInBoolTrue) != kTriglavPlugInAPIResultSuccess ||
        TriglavPlugInFilterRunGetCanvasWidth(&server.recordSuite, &width, server.hostObject) != kTriglavPlugInAPIResultSuccess ||
        width != 1920 ||
        TriglavPlugInFilterRunProcess(&server.recordSuite, &disp, server.hostObject, kTriglavPlugInFilterRunProcessStateEnd) != kTriglavPlugInAPIResultSuccess ||
        disp != kTriglavPlugInFilterRunProcessResultExit ||
        TriglavPlugInFilterRunGetCanvasHeight(&server.recordSuite, &width, server.hostObject) != kTriglavPlugInAPIResultFailed ||
        TriglavPlugInFilterRunGetCanvasWidth(nullptr, &width, server.hostObject) != kTriglavPlugInAPIResultFailed) {
        std::fprintf(stderr, "FAIL: Inline wrapper dispatch test failed\n");
        return 2;
    }

    if (g_calls != 3) {
        std::fprintf(stderr, "FAIL: Expected 3 stub calls, got %d\n", g_calls);
        return 3;
    }

    std::printf(
        "PASS: triglav_abi_layout_tests (server=0x%zx, recordSuite=0x%zx, serviceSuite=0x%zx, hostObject=+0x%zx, "
        "brushBridgeV1=%zu, featureState=%zu, wrapperCalls=%d)\n",
        sizeof(TriglavPlugInServer),
        sizeof(TriglavPlugInRecordSuite),
        sizeof(TriglavPlugInServiceSuite),
        offsetof(TriglavPlugInServer, hostObject),
        sizeof(CspModBrushBridgeV1),
        sizeof(CspPlus::FeatureState),
        g_calls);
    return 0;
}
