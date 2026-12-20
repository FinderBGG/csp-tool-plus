#include "LensProperties.h"
#include "LensBlur.h"
#include "FilterSession.h"
#include "LivePreview.h"
#include "CspPlusFilterClient.h"
#include "TriglavAbi.h"
#include <cmath>
#include <cstdio>
#include <cstring>

static const char* kUuidLensBlur = "C4A7E92D-3F81-4B6E-91D5-7A20E6C84F1B";

struct LensFilterInfo {
    LivePreview live;
    TriglavPlugInInt shape = lens_limits::DefaultShape;
    double radius = lens_limits::DefaultRadius;
    double roundness = lens_limits::DefaultRoundness;
    TriglavPlugInInt angle = lens_limits::DefaultAngle;
    double brightness = lens_limits::DefaultBrightness;
    bool hasValues = false;
    TriglavPlugInPropertyService* pService1 = nullptr;
    TriglavPlugInPropertyService2* pService2 = nullptr;
};

static void NotifyCompanionFilterLoaded(const char* name) noexcept {
    CspPlusFilter::NotifySmoothFilterLoaded(name);
}

static void TRIGLAV_PLUGIN_CALLBACK TriglavPlugInFilterPropertyCallBack(
    TriglavPlugInInt* result,
    TriglavPlugInPropertyObject object,
    const TriglavPlugInInt,
    const TriglavPlugInInt notify,
    TriglavPlugInPtr data)
{
    if (!result) return;
    *result = kTriglavPlugInPropertyCallBackResultNoModify;
    auto info = static_cast<LensFilterInfo*>(data);
    if (!info || !info->pService1 || !info->pService2 ||
        notify != kTriglavPlugInPropertyCallBackNotifyValueChanged) {
        return;
    }

    TriglavPlugInInt shape = info->shape;
    double radius = info->radius;
    double roundness = info->roundness;
    TriglavPlugInInt angle = info->angle;
    double brightness = info->brightness;

    if (info->pService2->getEnumerationValueProc(&shape, object, lens_limits::KeyShape) != kTriglavPlugInAPIResultSuccess ||
        info->pService1->getDecimalValueProc(&radius, object, lens_limits::KeyRadius) != kTriglavPlugInAPIResultSuccess ||
        info->pService1->getDecimalValueProc(&roundness, object, lens_limits::KeyRoundness) != kTriglavPlugInAPIResultSuccess ||
        info->pService1->getIntegerValueProc(&angle, object, lens_limits::KeyAngle) != kTriglavPlugInAPIResultSuccess ||
        info->pService1->getDecimalValueProc(&brightness, object, lens_limits::KeyBrightness) != kTriglavPlugInAPIResultSuccess ||
        shape < lens_limits::MinShape || shape > lens_limits::MaxShape ||
        !std::isfinite(radius) || radius < lens_limits::MinRadius || radius > lens_limits::MaxRadius ||
        !std::isfinite(roundness) || roundness < lens_limits::MinRoundness || roundness > lens_limits::MaxRoundness ||
        angle < lens_limits::MinAngle || angle > lens_limits::MaxAngle ||
        !std::isfinite(brightness) || brightness < lens_limits::MinBrightness || brightness > lens_limits::MaxBrightness) {
        return;
    }

    const bool changed = !info->hasValues ||
        info->shape != shape ||
        info->radius != radius ||
        info->roundness != roundness ||
        info->angle != angle ||
        info->brightness != brightness;

    info->shape = shape;
    info->radius = radius;
    info->roundness = roundness;
    info->angle = angle;
    info->brightness = brightness;
    info->hasValues = true;

    *result = info->live.HandlePropertyCallback(changed, [] { return GetTickCount64(); }, [info] {
        auto& filter = LensBlur::GetIns();
        // P01: Use adaptive frame-budget preview during live slider drag; full exact quality runs on final commit.
        filter.OnParamChanged(info->shape, info->radius, info->roundness, info->angle, info->brightness, true);
        return filter.Succeeded();
    });
}

extern "C" __declspec(dllexport) void TRIGLAV_PLUGIN_API TriglavPluginCall(
    TriglavPlugInInt* result,
    TriglavPlugInPtr* data,
    TriglavPlugInInt selector,
    TriglavPlugInServer* pluginServer,
    TriglavPlugInPtr)
{
    if (!result || !data) return;
    *result = kTriglavPlugInCallResultFailed;
    if (!pluginServer) return;

    if (selector == kTriglavPlugInSelectorModuleInitialize) {
        NotifyCompanionFilterLoaded("SmoothFilter_LensBlur");

        auto pModInit = pluginServer->recordSuite.moduleInitializeRecord;
        auto pStringService = pluginServer->serviceSuite.stringService;
        if (pModInit && pStringService) {
            TriglavPlugInInt hostVersion = 0;
            pModInit->getHostVersionProc(&hostVersion, pluginServer->hostObject);
            if (hostVersion >= kTriglavPlugInNeedHostVersion) {
                TriglavPlugInStringObject moduleID = nullptr;
                pStringService->createWithAsciiStringProc(
                    &moduleID, kUuidLensBlur, static_cast<TriglavPlugInInt>(std::strlen(kUuidLensBlur)));
                pModInit->setModuleIDProc(pluginServer->hostObject, moduleID);
                pModInit->setModuleKindProc(pluginServer->hostObject, kTriglavPlugInModuleSwitchKindFilter);
                pStringService->releaseProc(moduleID);

                *data = new LensFilterInfo{};
                *result = kTriglavPlugInCallResultSuccess;
            }
        }
    } else if (selector == kTriglavPlugInSelectorModuleTerminate) {
        auto info = static_cast<LensFilterInfo*>(*data);
        delete info;
        *data = nullptr;
        *result = kTriglavPlugInCallResultSuccess;
        LensBlur::PluginModuleCleanUp();
    } else if (selector == kTriglavPlugInSelectorFilterInitialize) {
        const bool ok = InitializeLensProperties(
            pluginServer,
            *data,
            TriglavPlugInFilterPropertyCallBack,
            [](wchar_t*, unsigned, const wchar_t*, unsigned*) { return false; },
            [](const char* step, int code) {
                char message[512];
                sprintf_s(message, "LensBlur properties: %s => %d", step, code);
                CspPlusFilter::LogDiagnostic(message);
            });
        *result = ok ? kTriglavPlugInCallResultSuccess : kTriglavPlugInCallResultFailed;
    } else if (selector == kTriglavPlugInSelectorFilterTerminate) {
        *result = kTriglavPlugInCallResultSuccess;
    } else if (selector == kTriglavPlugInSelectorFilterRun) {
        auto pRecordSuite = &pluginServer->recordSuite;
        auto pOffscreenService = pluginServer->serviceSuite.offscreenService;
        auto pProp1 = pluginServer->serviceSuite.propertyService;
        auto pProp2 = pluginServer->serviceSuite.propertyService2;
        auto hostObject = pluginServer->hostObject;

        auto& customFilter = LensBlur::GetIns();
        if (TriglavPlugInGetFilterRunRecord(pRecordSuite) && pOffscreenService && pProp1 && pProp2) {
            if (!customFilter.Init(pluginServer)) {
                customFilter.ShutDown();
                return;
            }

            auto info = static_cast<LensFilterInfo*>(*data);
            if (!info) {
                customFilter.ShutDown();
                return;
            }
            info->pService1 = pProp1;
            info->pService2 = pProp2;
            info->shape = lens_limits::DefaultShape;
            info->radius = lens_limits::DefaultRadius;
            info->roundness = lens_limits::DefaultRoundness;
            info->angle = lens_limits::DefaultAngle;
            info->brightness = lens_limits::DefaultBrightness;
            info->hasValues = false;

            auto syncHostProperties = [&]() {
                auto* runRecord = TriglavPlugInGetFilterRunRecord(pRecordSuite);
                if (!runRecord || !runRecord->getPropertyProc ||
                    !info->pService1->getDecimalValueProc ||
                    !info->pService1->getIntegerValueProc ||
                    !info->pService2->getEnumerationValueProc) {
                    return;
                }
                TriglavPlugInPropertyObject propertyObject = nullptr;
                if (TriglavPlugInFilterRunGetProperty(pRecordSuite, &propertyObject, hostObject) != kTriglavPlugInAPIResultSuccess || !propertyObject) {
                    return;
                }
                TriglavPlugInInt shape = info->shape;
                double radius = info->radius;
                double roundness = info->roundness;
                TriglavPlugInInt angle = info->angle;
                double brightness = info->brightness;

                if (info->pService2->getEnumerationValueProc(&shape, propertyObject, lens_limits::KeyShape) == kTriglavPlugInAPIResultSuccess &&
                    shape >= lens_limits::MinShape && shape <= lens_limits::MaxShape) {
                    info->shape = shape;
                }
                if (info->pService1->getDecimalValueProc(&radius, propertyObject, lens_limits::KeyRadius) == kTriglavPlugInAPIResultSuccess &&
                    std::isfinite(radius) && radius >= lens_limits::MinRadius && radius <= lens_limits::MaxRadius) {
                    info->radius = radius;
                }
                if (info->pService1->getDecimalValueProc(&roundness, propertyObject, lens_limits::KeyRoundness) == kTriglavPlugInAPIResultSuccess &&
                    std::isfinite(roundness) && roundness >= lens_limits::MinRoundness && roundness <= lens_limits::MaxRoundness) {
                    info->roundness = roundness;
                }
                if (info->pService1->getIntegerValueProc(&angle, propertyObject, lens_limits::KeyAngle) == kTriglavPlugInAPIResultSuccess &&
                    angle >= lens_limits::MinAngle && angle <= lens_limits::MaxAngle) {
                    info->angle = angle;
                }
                if (info->pService1->getDecimalValueProc(&brightness, propertyObject, lens_limits::KeyBrightness) == kTriglavPlugInAPIResultSuccess &&
                    std::isfinite(brightness) && brightness >= lens_limits::MinBrightness && brightness <= lens_limits::MaxBrightness) {
                    info->brightness = brightness;
                }
                info->hasValues = true;
            };

            syncHostProperties();
            info->live.Reset();
            auto renderFinal = [&] {
                syncHostProperties();
                return info->live.Frame(true, [] { return GetTickCount64(); }, [&] {
                    // P01: Release / OK commit ALWAYS renders full exact quality (<= 1 LSB vs reference).
                    customFilter.OnParamChanged(
                        info->shape,
                        info->radius,
                        info->roundness,
                        info->angle,
                        info->brightness,
                        false);
                    return customFilter.Succeeded();
                });
            };
            bool ok = RunFilterSession(
                [&](TriglavPlugInInt* next, TriglavPlugInInt state) {
                    info->live.callbacksAllowed = (state == kTriglavPlugInFilterRunProcessStateEnd);
                    const auto response = TriglavPlugInFilterRunProcess(pRecordSuite, next, hostObject, state);
                    info->live.callbacksAllowed = false;
                    info->live.CancelDeferred();
                    return response;
                },
                renderFinal);
            info->live.callbacksAllowed = false;
            info->live.CancelDeferred();
            if (ok && (info->live.hasPending || customFilter.LastRenderWasPreview())) ok = renderFinal();
            ok = ok && !info->live.failed;
            CspPlusFilter::ReportPreviewSession("LensBlur", info->live.liveFrames, info->live.forcedFrames, ok);
            *result = ok ? kTriglavPlugInCallResultSuccess : kTriglavPlugInCallResultFailed;
        }
        customFilter.ShutDown();
    }
}
