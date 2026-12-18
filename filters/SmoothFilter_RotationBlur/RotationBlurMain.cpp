#include "RotationProperties.h"
#include "RotationBlur.h"
#include "FilterSession.h"
#include "LivePreview.h"
#include "CspPlusFilterClient.h"
#include "TriglavAbi.h"
#include <cmath>
#include <cstdio>
#include <cstring>

static const char* kUuidRotationBlur = "C4D91E73-5A28-4B61-9F04-2E8A73D5C1B6";

struct RotationFilterInfo {
    LivePreview live;
    double amount = rotation_limits::DefaultAmount;
    TriglavPlugInInt direction = 0;
    double aspectRatio = rotation_limits::DefaultAspect;
    double tiltAngle = rotation_limits::DefaultTilt;
    TriglavPlugInPoint center{ 0, 0 };
    bool hasCenter = false;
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
    auto info = static_cast<RotationFilterInfo*>(data);
    if (!info || !info->pService1 || !info->pService2 ||
        notify != kTriglavPlugInPropertyCallBackNotifyValueChanged) {
        return;
    }

    double amount = info->amount;
    TriglavPlugInInt direction = info->direction;
    double aspectRatio = info->aspectRatio;
    double tiltAngle = info->tiltAngle;
    TriglavPlugInPoint center = info->center;

    if (info->pService1->getDecimalValueProc(&amount, object, rotation_limits::KeyAmount) != kTriglavPlugInAPIResultSuccess ||
        info->pService2->getEnumerationValueProc(&direction, object, rotation_limits::KeyDirection) != kTriglavPlugInAPIResultSuccess ||
        info->pService1->getDecimalValueProc(&aspectRatio, object, rotation_limits::KeyAspectRatio) != kTriglavPlugInAPIResultSuccess ||
        info->pService1->getDecimalValueProc(&tiltAngle, object, rotation_limits::KeyTiltAngle) != kTriglavPlugInAPIResultSuccess ||
        info->pService2->getPointValueProc(&center, object, rotation_limits::KeyCenter) != kTriglavPlugInAPIResultSuccess ||
        !std::isfinite(amount) || amount < rotation_limits::MinAmount || amount > rotation_limits::MaxAmount ||
        direction < 0 || direction > 2 ||
        !std::isfinite(aspectRatio) || aspectRatio < rotation_limits::MinAspect || aspectRatio > rotation_limits::MaxAspect ||
        !std::isfinite(tiltAngle) || tiltAngle < rotation_limits::MinTilt || tiltAngle > rotation_limits::MaxTilt) {
        return;
    }

    const bool changed = !info->hasCenter ||
        info->amount != amount ||
        info->direction != direction ||
        info->aspectRatio != aspectRatio ||
        info->tiltAngle != tiltAngle ||
        info->center.x != center.x ||
        info->center.y != center.y;

    info->amount = amount;
    info->direction = direction;
    info->aspectRatio = aspectRatio;
    info->tiltAngle = tiltAngle;
    info->center = center;
    info->hasCenter = true;

    *result = info->live.HandlePropertyCallback(changed, [] { return GetTickCount64(); }, [info] {
        auto& filter = RotationBlur::GetIns();
        filter.OnParamChanged(
            info->amount,
            static_cast<kRotationBlurDirection>(info->direction),
            info->aspectRatio,
            info->tiltAngle,
            info->center.x,
            info->center.y);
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
        NotifyCompanionFilterLoaded("SmoothFilter_RotationBlur");

        auto pModInit = pluginServer->recordSuite.moduleInitializeRecord;
        auto pStringService = pluginServer->serviceSuite.stringService;
        if (pModInit && pStringService) {
            TriglavPlugInInt hostVersion = 0;
            pModInit->getHostVersionProc(&hostVersion, pluginServer->hostObject);
            if (hostVersion >= kTriglavPlugInNeedHostVersion) {
                TriglavPlugInStringObject moduleID = nullptr;
                pStringService->createWithAsciiStringProc(
                    &moduleID, kUuidRotationBlur, static_cast<TriglavPlugInInt>(std::strlen(kUuidRotationBlur)));
                pModInit->setModuleIDProc(pluginServer->hostObject, moduleID);
                pModInit->setModuleKindProc(pluginServer->hostObject, kTriglavPlugInModuleSwitchKindFilter);
                pStringService->releaseProc(moduleID);

                *data = new RotationFilterInfo{};
                *result = kTriglavPlugInCallResultSuccess;
            }
        }
    } else if (selector == kTriglavPlugInSelectorModuleTerminate) {
        auto info = static_cast<RotationFilterInfo*>(*data);
        delete info;
        *data = nullptr;
        *result = kTriglavPlugInCallResultSuccess;
        RotationBlur::PluginModuleCleanUp();
    } else if (selector == kTriglavPlugInSelectorFilterInitialize) {
        const bool ok = InitializeRotationProperties(
            pluginServer,
            *data,
            TriglavPlugInFilterPropertyCallBack,
            [](wchar_t*, unsigned, const wchar_t*, unsigned*) { return false; },
            [](const char* step, int code) {
                char message[512];
                sprintf_s(message, "RotationBlur properties: %s => %d", step, code);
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

        auto& customFilter = RotationBlur::GetIns();
        if (TriglavPlugInGetFilterRunRecord(pRecordSuite) && pOffscreenService && pProp1 && pProp2) {
            if (!customFilter.Init(pluginServer)) {
                customFilter.ShutDown();
                return;
            }

            auto info = static_cast<RotationFilterInfo*>(*data);
            if (!info) {
                customFilter.ShutDown();
                return;
            }
            info->pService1 = pProp1;
            info->pService2 = pProp2;
            info->amount = rotation_limits::DefaultAmount;
            info->direction = 0;
            info->aspectRatio = rotation_limits::DefaultAspect;
            info->tiltAngle = rotation_limits::DefaultTilt;
            info->center = customFilter.DefaultCenter();
            info->hasCenter = false;

            auto syncHostProperties = [&]() {
                auto* runRecord = TriglavPlugInGetFilterRunRecord(pRecordSuite);
                if (!runRecord || !runRecord->getPropertyProc ||
                    !info->pService1->getDecimalValueProc ||
                    !info->pService2->getEnumerationValueProc ||
                    !info->pService2->getPointValueProc) {
                    return;
                }
                TriglavPlugInPropertyObject propertyObject = nullptr;
                if (TriglavPlugInFilterRunGetProperty(pRecordSuite, &propertyObject, hostObject) != kTriglavPlugInAPIResultSuccess || !propertyObject) {
                    return;
                }
                double amount = info->amount;
                TriglavPlugInInt direction = info->direction;
                double aspectRatio = info->aspectRatio;
                double tiltAngle = info->tiltAngle;
                TriglavPlugInPoint center = info->center;
                if (info->pService1->getDecimalValueProc(&amount, propertyObject, rotation_limits::KeyAmount) == kTriglavPlugInAPIResultSuccess &&
                    std::isfinite(amount) && amount >= rotation_limits::MinAmount && amount <= rotation_limits::MaxAmount) {
                    info->amount = amount;
                }
                if (info->pService2->getEnumerationValueProc(&direction, propertyObject, rotation_limits::KeyDirection) == kTriglavPlugInAPIResultSuccess &&
                    direction >= 0 && direction <= 2) {
                    info->direction = direction;
                }
                if (info->pService1->getDecimalValueProc(&aspectRatio, propertyObject, rotation_limits::KeyAspectRatio) == kTriglavPlugInAPIResultSuccess &&
                    std::isfinite(aspectRatio) && aspectRatio >= rotation_limits::MinAspect && aspectRatio <= rotation_limits::MaxAspect) {
                    info->aspectRatio = aspectRatio;
                }
                if (info->pService1->getDecimalValueProc(&tiltAngle, propertyObject, rotation_limits::KeyTiltAngle) == kTriglavPlugInAPIResultSuccess &&
                    std::isfinite(tiltAngle) && tiltAngle >= rotation_limits::MinTilt && tiltAngle <= rotation_limits::MaxTilt) {
                    info->tiltAngle = tiltAngle;
                }
                if (info->pService2->getPointValueProc(&center, propertyObject, rotation_limits::KeyCenter) == kTriglavPlugInAPIResultSuccess) {
                    info->center = center;
                    info->hasCenter = true;
                }
            };

            syncHostProperties();
            info->live.Reset();
            auto renderFinal = [&] {
                syncHostProperties();
                return info->live.Frame(true, [] { return GetTickCount64(); }, [&] {
                    customFilter.OnParamChanged(
                        info->amount,
                        static_cast<kRotationBlurDirection>(info->direction),
                        info->aspectRatio,
                        info->tiltAngle,
                        info->center.x,
                        info->center.y);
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
            if (ok && info->live.hasPending) ok = renderFinal();
            ok = ok && !info->live.failed;
            CspPlusFilter::ReportPreviewSession("RotationBlur", info->live.liveFrames, info->live.forcedFrames, ok);
            *result = ok ? kTriglavPlugInCallResultSuccess : kTriglavPlugInCallResultFailed;
        }
        customFilter.ShutDown();
    }
}
