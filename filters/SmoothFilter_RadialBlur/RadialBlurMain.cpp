#include "RadialProperties.h"
#include "RadialBlur.h"
#include "FilterSession.h"
#include "LivePreview.h"
#include "CspPlusFilterClient.h"
#include "TriglavAbi.h"
#include <cmath>
#include <cstdio>
#include <cstring>

static const char* kUuidRadialBlur = "8F6E2B41-7C39-4D9A-A512-6E4C91B0F3D8";

struct RadialFilterInfo {
    LivePreview live;
    double amount = radial_limits::DefaultAmount;
    TriglavPlugInInt direction = 0;
    TriglavPlugInInt method = 0;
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
    auto info = static_cast<RadialFilterInfo*>(data);
    if (!info || !info->pService1 || !info->pService2 ||
        notify != kTriglavPlugInPropertyCallBackNotifyValueChanged) {
        return;
    }

    double amount = info->amount;
    TriglavPlugInInt direction = info->direction;
    TriglavPlugInInt method = info->method;
    TriglavPlugInPoint center = info->center;

    if (info->pService1->getDecimalValueProc(&amount, object, radial_limits::KeyAmount) != kTriglavPlugInAPIResultSuccess ||
        info->pService2->getEnumerationValueProc(&direction, object, radial_limits::KeyDirection) != kTriglavPlugInAPIResultSuccess ||
        info->pService2->getEnumerationValueProc(&method, object, radial_limits::KeyMethod) != kTriglavPlugInAPIResultSuccess ||
        info->pService2->getPointValueProc(&center, object, radial_limits::KeyCenter) != kTriglavPlugInAPIResultSuccess ||
        !std::isfinite(amount) || amount < radial_limits::MinAmount || amount > radial_limits::MaxAmount ||
        direction < 0 || direction > 2 || method < 0 || method > 1) {
        return;
    }

    const bool changed = !info->hasCenter ||
        info->amount != amount ||
        info->direction != direction ||
        info->method != method ||
        info->center.x != center.x ||
        info->center.y != center.y;

    info->amount = amount;
    info->direction = direction;
    info->method = method;
    info->center = center;
    info->hasCenter = true;

    *result = info->live.HandlePropertyCallback(changed, [] { return GetTickCount64(); }, [info] {
        auto& filter = RadialBlur::GetIns();
        filter.OnParamChanged(
            info->amount,
            static_cast<kRadialBlurDirection>(info->direction),
            static_cast<kRadialBlurMethod>(info->method),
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
        NotifyCompanionFilterLoaded("SmoothFilter_RadialBlur");

        auto pModInit = pluginServer->recordSuite.moduleInitializeRecord;
        auto pStringService = pluginServer->serviceSuite.stringService;
        if (pModInit && pStringService) {
            TriglavPlugInInt hostVersion = 0;
            pModInit->getHostVersionProc(&hostVersion, pluginServer->hostObject);
            if (hostVersion >= kTriglavPlugInNeedHostVersion) {
                TriglavPlugInStringObject moduleID = nullptr;
                pStringService->createWithAsciiStringProc(
                    &moduleID, kUuidRadialBlur, static_cast<TriglavPlugInInt>(std::strlen(kUuidRadialBlur)));
                pModInit->setModuleIDProc(pluginServer->hostObject, moduleID);
                pModInit->setModuleKindProc(pluginServer->hostObject, kTriglavPlugInModuleSwitchKindFilter);
                pStringService->releaseProc(moduleID);

                *data = new RadialFilterInfo{};
                *result = kTriglavPlugInCallResultSuccess;
            }
        }
    } else if (selector == kTriglavPlugInSelectorModuleTerminate) {
        auto info = static_cast<RadialFilterInfo*>(*data);
        delete info;
        *data = nullptr;
        *result = kTriglavPlugInCallResultSuccess;
        RadialBlur::PluginModuleCleanUp();
    } else if (selector == kTriglavPlugInSelectorFilterInitialize) {
        const bool ok = InitializeRadialProperties(
            pluginServer,
            *data,
            TriglavPlugInFilterPropertyCallBack,
            [](wchar_t*, unsigned, const wchar_t*, unsigned*) { return false; },
            [](const char* step, int code) {
                char message[512];
                sprintf_s(message, "RadialBlur properties: %s => %d", step, code);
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

        auto& customFilter = RadialBlur::GetIns();
        if (TriglavPlugInGetFilterRunRecord(pRecordSuite) && pOffscreenService && pProp1 && pProp2) {
            if (!customFilter.Init(pluginServer)) {
                customFilter.ShutDown();
                return;
            }

            auto info = static_cast<RadialFilterInfo*>(*data);
            if (!info) {
                customFilter.ShutDown();
                return;
            }
            info->pService1 = pProp1;
            info->pService2 = pProp2;
            info->amount = radial_limits::DefaultAmount;
            info->direction = 0;
            info->method = 0;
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
                TriglavPlugInInt method = info->method;
                TriglavPlugInPoint center = info->center;
                if (info->pService1->getDecimalValueProc(&amount, propertyObject, radial_limits::KeyAmount) == kTriglavPlugInAPIResultSuccess &&
                    std::isfinite(amount) && amount >= radial_limits::MinAmount && amount <= radial_limits::MaxAmount) {
                    info->amount = amount;
                }
                if (info->pService2->getEnumerationValueProc(&direction, propertyObject, radial_limits::KeyDirection) == kTriglavPlugInAPIResultSuccess &&
                    direction >= 0 && direction <= 2) {
                    info->direction = direction;
                }
                if (info->pService2->getEnumerationValueProc(&method, propertyObject, radial_limits::KeyMethod) == kTriglavPlugInAPIResultSuccess &&
                    method >= 0 && method <= 1) {
                    info->method = method;
                }
                if (info->pService2->getPointValueProc(&center, propertyObject, radial_limits::KeyCenter) == kTriglavPlugInAPIResultSuccess) {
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
                        static_cast<kRadialBlurDirection>(info->direction),
                        static_cast<kRadialBlurMethod>(info->method),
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
            CspPlusFilter::ReportPreviewSession("RadialBlur", info->live.liveFrames, info->live.forcedFrames, ok);
            *result = ok ? kTriglavPlugInCallResultSuccess : kTriglavPlugInCallResultFailed;
        }
        customFilter.ShutDown();
    }
}
