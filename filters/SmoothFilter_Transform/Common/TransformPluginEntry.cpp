#include "pch.h"
#include "TransformPluginEntry.h"
#include "TransformFilterCore.h"
#include "FilterSession.h"
#include "LivePreview.h"
#include "CspPlusFilterClient.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace SmoothTransform {

namespace {

struct TransformFilterInfo {
    LivePreview live;
    TransformParams params{};
    bool hasValues = false;
    uint32_t regenRngState = 1u;
    TriglavPlugInPropertyService* pService1 = nullptr;
    TriglavPlugInPropertyService2* pService2 = nullptr;
};

void NotifyCompanionFilterLoaded(const char* name) noexcept {
    CspPlusFilter::NotifySmoothFilterLoaded(name);
}

void AssignDoubleSlot(TransformParams& tp, ParamSlot slot, double v) noexcept {
    switch (slot) {
    case ParamSlot::P0: tp.p0 = v; break;
    case ParamSlot::P1: tp.p1 = v; break;
    case ParamSlot::P2: tp.p2 = v; break;
    case ParamSlot::P3: tp.p3 = v; break;
    case ParamSlot::P4: tp.p4 = v; break;
    case ParamSlot::P5: tp.p5 = v; break;
    case ParamSlot::P6: tp.p6 = v; break;
    default: break;
    }
}

void AssignIntSlot(TransformParams& tp, ParamSlot slot, int32_t v) noexcept {
    switch (slot) {
    case ParamSlot::I0: tp.i0 = v; break;
    case ParamSlot::I1: tp.i1 = v; break;
    case ParamSlot::I2: tp.i2 = v; break;
    case ParamSlot::I3: tp.i3 = v; break;
    default: break;
    }
}

void ResetParamsToDefaults(const TransformPluginSpec& spec, TransformParams& tp, TriglavPlugInPoint defCenter, bool hasSel) noexcept {
    tp = {};
    tp.kind = spec.transformKind;
    tp.centerX = defCenter.x;
    tp.centerY = defCenter.y;
    tp.hasSelection = hasSel;
    for (int32_t i = 0; i < spec.propCount; ++i) {
        const auto& p = spec.props[i];
        switch (p.kind) {
        case PropKind::Decimal:
            AssignDoubleSlot(tp, p.slot, p.defVal);
            break;
        case PropKind::Integer:
        case PropKind::Enum:
        case PropKind::HideInt:
            AssignIntSlot(tp, p.slot, static_cast<int32_t>(p.defVal));
            break;
        case PropKind::Point:
        case PropKind::PushButton:
            break;
        }
    }
}

bool ValidateEnumValue(const PropItemSpec& p, int32_t v) noexcept {
    if (!p.enumChoices || p.enumChoiceCount <= 0) return false;
    for (int32_t i = 0; i < p.enumChoiceCount; ++i) {
        if (p.enumChoices[i].value == v) return true;
    }
    return false;
}

bool ReadParamsFromObject(
    const TransformPluginSpec& spec,
    TriglavPlugInPropertyService* p1,
    TriglavPlugInPropertyService2* p2,
    TriglavPlugInPropertyObject obj,
    TransformParams& outParams,
    bool strictAll) noexcept
{
    if (!p1 || !p2 || !obj) return false;
    TransformParams next = outParams;
    next.kind = spec.transformKind;

    for (int32_t i = 0; i < spec.propCount; ++i) {
        const auto& p = spec.props[i];
        switch (p.kind) {
        case PropKind::Decimal: {
            if (!p1->getDecimalValueProc) { if (strictAll) return false; break; }
            double v = p.defVal;
            if (p1->getDecimalValueProc(&v, obj, p.key) == kTriglavPlugInAPIResultSuccess &&
                std::isfinite(v) && v >= p.minVal && v <= p.maxVal) {
                AssignDoubleSlot(next, p.slot, v);
            } else if (strictAll) {
                return false;
            }
            break;
        }
        case PropKind::Integer:
        case PropKind::HideInt: {
            if (!p1->getIntegerValueProc) { if (strictAll) return false; break; }
            TriglavPlugInInt v = static_cast<TriglavPlugInInt>(p.defVal);
            if (p1->getIntegerValueProc(&v, obj, p.key) == kTriglavPlugInAPIResultSuccess &&
                v >= static_cast<TriglavPlugInInt>(p.minVal) &&
                v <= static_cast<TriglavPlugInInt>(p.maxVal)) {
                AssignIntSlot(next, p.slot, v);
            } else if (strictAll) {
                return false;
            }
            break;
        }
        case PropKind::Enum: {
            if (!p2->getEnumerationValueProc) { if (strictAll) return false; break; }
            TriglavPlugInInt v = static_cast<TriglavPlugInInt>(p.defVal);
            if (p2->getEnumerationValueProc(&v, obj, p.key) == kTriglavPlugInAPIResultSuccess &&
                ValidateEnumValue(p, v)) {
                AssignIntSlot(next, p.slot, v);
            } else if (strictAll) {
                return false;
            }
            break;
        }
        case PropKind::Point: {
            if (!p2->getPointValueProc) { if (strictAll) return false; break; }
            TriglavPlugInPoint pt{ next.centerX, next.centerY };
            if (p2->getPointValueProc(&pt, obj, p.key) == kTriglavPlugInAPIResultSuccess) {
                next.centerX = pt.x;
                next.centerY = pt.y;
            } else if (strictAll) {
                return false;
            }
            break;
        }
        case PropKind::PushButton:
            break;
        }
    }

    outParams = next;
    return true;
}

bool InitializeTransformProperties(
    const TransformPluginSpec& spec,
    TriglavPlugInServer* server,
    void* data,
    TriglavPlugInPropertyCallBackProc callback)
{
    if (!server) return false;
    auto strings = server->serviceSuite.stringService;
    auto properties = server->serviceSuite.propertyService;
    auto extended = server->serviceSuite.propertyService2;
    auto records = &server->recordSuite;
    auto record = TriglavPlugInGetFilterInitializeRecord(records);
    if (!strings || !properties || !extended || !record ||
        !strings->releaseProc || !strings->createWithStringIDProc ||
        !properties->createProc || !properties->releaseProc || !properties->addItemProc ||
        !extended->setItemStoreValueProc ||
        !record->setFilterCategoryNameProc || !record->setFilterNameProc || !record->setCanPreviewProc ||
        !record->setTargetKindsProc || !record->setPropertyProc || !record->setPropertyCallBackProc) {
        return false;
    }

    struct Resources {
        TriglavPlugInStringService* strings;
        TriglavPlugInPropertyService* properties;
        std::vector<TriglavPlugInStringObject> ownedStrings;
        TriglavPlugInPropertyObject object = nullptr;
        ~Resources() {
            if (object) properties->releaseProc(object);
            for (auto s : ownedStrings) {
                if (s) strings->releaseProc(s);
            }
        }
        TriglavPlugInStringObject LoadStr(TriglavPlugInHostObject host, int32_t strId) {
            TriglavPlugInStringObject s = nullptr;
            if (strings->createWithStringIDProc(&s, strId, host) != kTriglavPlugInAPIResultSuccess || !s) {
                return nullptr;
            }
            ownedStrings.push_back(s);
            return s;
        }
    } res{ strings, properties };

    auto host = server->hostObject;
    auto catStr = res.LoadStr(host, spec.categoryStringId);
    auto nameStr = res.LoadStr(host, spec.filterNameStringId);
    if (!catStr || !nameStr) return false;

    if (TriglavPlugInFilterInitializeSetFilterCategoryName(records, host, catStr, spec.categoryAccessKey) != kTriglavPlugInAPIResultSuccess) return false;
    if (TriglavPlugInFilterInitializeSetFilterName(records, host, nameStr, spec.filterAccessKey) != kTriglavPlugInAPIResultSuccess) return false;
    if (TriglavPlugInFilterInitializeSetCanPreview(records, host, true) != kTriglavPlugInAPIResultSuccess) return false;
    TriglavPlugInInt target = kTriglavPlugInFilterTargetKindRasterLayerRGBAlpha;
    if (TriglavPlugInFilterInitializeSetTargetKinds(records, host, &target, 1) != kTriglavPlugInAPIResultSuccess) return false;

    if (properties->createProc(&res.object) != kTriglavPlugInAPIResultSuccess || !res.object) return false;
    auto obj = res.object;

    for (int32_t i = 0; i < spec.propCount; ++i) {
        const auto& p = spec.props[i];
        auto cap = res.LoadStr(host, p.captionStringId);
        if (!cap) return false;

        switch (p.kind) {
        case PropKind::Decimal: {
            if (!properties->setDecimalMinValueProc || !properties->setDecimalMaxValueProc ||
                !properties->setDecimalDefaultValueProc || !properties->setDecimalValueProc) return false;
            if (properties->addItemProc(obj, p.key,
                    kTriglavPlugInPropertyValueTypeDecimal,
                    kTriglavPlugInPropertyValueKindDefault,
                    kTriglavPlugInPropertyInputKindDefault,
                    cap, p.accessKey) != kTriglavPlugInAPIResultSuccess) return false;
            if (properties->setDecimalMinValueProc(obj, p.key, p.minVal) != kTriglavPlugInAPIResultSuccess) return false;
            if (properties->setDecimalMaxValueProc(obj, p.key, p.maxVal) != kTriglavPlugInAPIResultSuccess) return false;
            if (properties->setDecimalDefaultValueProc(obj, p.key, p.defVal) != kTriglavPlugInAPIResultSuccess) return false;
            if (properties->setDecimalValueProc(obj, p.key, p.defVal) != kTriglavPlugInAPIResultSuccess) return false;
            if (extended->setItemStoreValueProc(obj, p.key, kTriglavPlugInBoolTrue) != kTriglavPlugInAPIResultSuccess) return false;
            break;
        }
        case PropKind::Integer: {
            if (!properties->setIntegerMinValueProc || !properties->setIntegerMaxValueProc ||
                !properties->setIntegerDefaultValueProc || !properties->setIntegerValueProc) return false;
            if (properties->addItemProc(obj, p.key,
                    kTriglavPlugInPropertyValueTypeInteger,
                    kTriglavPlugInPropertyValueKindDefault,
                    kTriglavPlugInPropertyInputKindDefault,
                    cap, p.accessKey) != kTriglavPlugInAPIResultSuccess) return false;
            if (properties->setIntegerMinValueProc(obj, p.key, static_cast<TriglavPlugInInt>(p.minVal)) != kTriglavPlugInAPIResultSuccess) return false;
            if (properties->setIntegerMaxValueProc(obj, p.key, static_cast<TriglavPlugInInt>(p.maxVal)) != kTriglavPlugInAPIResultSuccess) return false;
            if (properties->setIntegerDefaultValueProc(obj, p.key, static_cast<TriglavPlugInInt>(p.defVal)) != kTriglavPlugInAPIResultSuccess) return false;
            if (properties->setIntegerValueProc(obj, p.key, static_cast<TriglavPlugInInt>(p.defVal)) != kTriglavPlugInAPIResultSuccess) return false;
            if (extended->setItemStoreValueProc(obj, p.key, kTriglavPlugInBoolTrue) != kTriglavPlugInAPIResultSuccess) return false;
            break;
        }
        case PropKind::Enum: {
            if (!extended->addEnumerationItemProc || !extended->setEnumerationDefaultValueProc ||
                !extended->setEnumerationValueProc) return false;
            if (properties->addItemProc(obj, p.key,
                    kTriglavPlugInPropertyValueTypeEnumeration,
                    kTriglavPlugInPropertyValueKindDefault,
                    kTriglavPlugInPropertyInputKindDefault,
                    cap, p.accessKey) != kTriglavPlugInAPIResultSuccess) return false;
            for (int32_t j = 0; j < p.enumChoiceCount; ++j) {
                auto itemCap = res.LoadStr(host, p.enumChoices[j].stringId);
                if (!itemCap) return false;
                if (extended->addEnumerationItemProc(
                        obj, p.key, p.enumChoices[j].value, itemCap, p.enumChoices[j].accessKey) != kTriglavPlugInAPIResultSuccess) {
                    return false;
                }
            }
            if (extended->setEnumerationDefaultValueProc(obj, p.key, static_cast<TriglavPlugInInt>(p.defVal)) != kTriglavPlugInAPIResultSuccess) return false;
            if (extended->setEnumerationValueProc(obj, p.key, static_cast<TriglavPlugInInt>(p.defVal)) != kTriglavPlugInAPIResultSuccess) return false;
            if (extended->setItemStoreValueProc(obj, p.key, kTriglavPlugInBoolTrue) != kTriglavPlugInAPIResultSuccess) return false;
            break;
        }
        case PropKind::Point: {
            if (!extended->setPointDefaultValueKindProc || !extended->setPointMinMaxValueKindProc) return false;
            if (properties->addItemProc(obj, p.key,
                    kTriglavPlugInPropertyValueTypePoint,
                    kTriglavPlugInPropertyValueKindDefault,
                    kTriglavPlugInPropertyInputKindCanvas,
                    cap, p.accessKey) != kTriglavPlugInAPIResultSuccess) return false;
            if (extended->setPointDefaultValueKindProc(obj, p.key, kTriglavPlugInPropertyPointDefaultValueKindSelectAreaCenter) != kTriglavPlugInAPIResultSuccess) return false;
            if (extended->setPointMinMaxValueKindProc(obj, p.key, kTriglavPlugInPropertyPointMinMaxValueKindNo) != kTriglavPlugInAPIResultSuccess) return false;
            break;
        }
        case PropKind::PushButton: {
            if (!properties->setDecimalMinValueProc || !properties->setDecimalMaxValueProc ||
                !properties->setDecimalDefaultValueProc || !properties->setDecimalValueProc) return false;
            if (properties->addItemProc(obj, p.key,
                    kTriglavPlugInPropertyValueTypeDecimal,
                    kTriglavPlugInPropertyValueKindPixel,
                    kTriglavPlugInPropertyInputKindPushButton,
                    cap, p.accessKey) != kTriglavPlugInAPIResultSuccess) return false;
            if (properties->setDecimalMinValueProc(obj, p.key, 0.0) != kTriglavPlugInAPIResultSuccess) return false;
            if (properties->setDecimalMaxValueProc(obj, p.key, 0.0) != kTriglavPlugInAPIResultSuccess) return false;
            if (properties->setDecimalDefaultValueProc(obj, p.key, 0.0) != kTriglavPlugInAPIResultSuccess) return false;
            if (properties->setDecimalValueProc(obj, p.key, 0.0) != kTriglavPlugInAPIResultSuccess) return false;
            if (extended->setItemStoreValueProc(obj, p.key, kTriglavPlugInBoolTrue) != kTriglavPlugInAPIResultSuccess) return false;
            break;
        }
        case PropKind::HideInt: {
            if (!properties->setIntegerMinValueProc || !properties->setIntegerMaxValueProc ||
                !properties->setIntegerDefaultValueProc || !properties->setIntegerValueProc) return false;
            if (properties->addItemProc(obj, p.key,
                    kTriglavPlugInPropertyValueTypeInteger,
                    kTriglavPlugInPropertyValueKindDefault,
                    kTriglavPlugInPropertyInputKindHide,
                    cap, p.accessKey) != kTriglavPlugInAPIResultSuccess) return false;
            if (properties->setIntegerMinValueProc(obj, p.key, static_cast<TriglavPlugInInt>(p.minVal)) != kTriglavPlugInAPIResultSuccess) return false;
            if (properties->setIntegerMaxValueProc(obj, p.key, static_cast<TriglavPlugInInt>(p.maxVal)) != kTriglavPlugInAPIResultSuccess) return false;
            if (properties->setIntegerDefaultValueProc(obj, p.key, static_cast<TriglavPlugInInt>(p.defVal)) != kTriglavPlugInAPIResultSuccess) return false;
            if (properties->setIntegerValueProc(obj, p.key, static_cast<TriglavPlugInInt>(p.defVal)) != kTriglavPlugInAPIResultSuccess) return false;
            if (extended->setItemStoreValueProc(obj, p.key, kTriglavPlugInBoolTrue) != kTriglavPlugInAPIResultSuccess) return false;
            break;
        }
        }
    }

    if (TriglavPlugInFilterInitializeSetProperty(records, host, obj) != kTriglavPlugInAPIResultSuccess) return false;
    if (TriglavPlugInFilterInitializeSetPropertyCallBack(records, host, callback, data) != kTriglavPlugInAPIResultSuccess) return false;
    return true;
}

void TRIGLAV_PLUGIN_CALLBACK TransformPropertyCallBack(
    TriglavPlugInInt* result,
    TriglavPlugInPropertyObject object,
    const TriglavPlugInInt itemKey,
    const TriglavPlugInInt notify,
    TriglavPlugInPtr data)
{
    if (!result) return;
    *result = kTriglavPlugInPropertyCallBackResultNoModify;
    auto info = static_cast<TransformFilterInfo*>(data);
    if (!info || !info->pService1 || !info->pService2) return;

    const auto& spec = GetTransformPluginSpec();

    if (notify == kTriglavPlugInPropertyCallBackNotifyButtonPushed) {
        if (spec.regenSeedKey != 0 && (itemKey == spec.regenButtonKey || spec.regenButtonKey == 0)) {
            info->regenRngState = info->regenRngState * 214013u + 2531011u;
            int32_t newSeed = static_cast<int32_t>((info->regenRngState >> 16) & 0x7FFFu);
            if (newSeed == info->params.i3) {
                newSeed = (newSeed + 1) & 0x7FFF;
            }
            if (info->pService1->setIntegerValueProc) {
                info->pService1->setIntegerValueProc(object, spec.regenSeedKey, newSeed);
            }
            info->params.i3 = newSeed;
            info->hasValues = true;
            *result = info->live.HandlePropertyCallback(true, [] { return GetTickCount64(); }, [info] {
                auto& filter = TransformFilterCore::GetIns();
                filter.OnParamChanged(info->params);
                return filter.Succeeded();
            });
        }
        return;
    }

    if (notify != kTriglavPlugInPropertyCallBackNotifyValueChanged) {
        return;
    }

    // Match official CSP callback optimization: when Area == 0 ("Entire selection"),
    // changes to Radius / Shape have no visual effect.
    if (spec.areaKey != 0 && (itemKey == spec.radiusKey || itemKey == spec.shapeKey)) {
        TriglavPlugInInt areaVal = 0;
        if (info->pService2->getEnumerationValueProc &&
            info->pService2->getEnumerationValueProc(&areaVal, object, spec.areaKey) == kTriglavPlugInAPIResultSuccess &&
            areaVal == 0) {
            return;
        }
    }

    TransformParams next = info->params;
    if (!ReadParamsFromObject(spec, info->pService1, info->pService2, object, next, true)) {
        return;
    }

    const bool changed = !info->hasValues || (info->params != next);
    info->params = next;
    info->hasValues = true;

    *result = info->live.HandlePropertyCallback(changed, [] { return GetTickCount64(); }, [info] {
        auto& filter = TransformFilterCore::GetIns();
        filter.OnParamChanged(info->params);
        return filter.Succeeded();
    });
}

} // namespace

} // namespace SmoothTransform

extern "C" __declspec(dllexport) void TRIGLAV_PLUGIN_API TriglavPluginCall(
    TriglavPlugInInt* result,
    TriglavPlugInPtr* data,
    const TriglavPlugInInt selector,
    TriglavPlugInServer* pluginServer,
    TriglavPlugInPtr)
{
    using namespace SmoothTransform;

    if (!result || !data) return;
    *result = kTriglavPlugInCallResultFailed;
    if (!pluginServer) return;

    const auto& spec = GetTransformPluginSpec();

    if (selector == kTriglavPlugInSelectorModuleInitialize) {
        NotifyCompanionFilterLoaded(spec.notifyName);

        auto pModInit = pluginServer->recordSuite.moduleInitializeRecord;
        auto pStringService = pluginServer->serviceSuite.stringService;
        if (pModInit && pStringService) {
            TriglavPlugInInt hostVersion = 0;
            pModInit->getHostVersionProc(&hostVersion, pluginServer->hostObject);
            if (hostVersion >= kTriglavPlugInNeedHostVersion) {
                TriglavPlugInStringObject moduleID = nullptr;
                pStringService->createWithAsciiStringProc(
                    &moduleID, spec.uuid, static_cast<TriglavPlugInInt>(std::strlen(spec.uuid)));
                pModInit->setModuleIDProc(pluginServer->hostObject, moduleID);
                pModInit->setModuleKindProc(pluginServer->hostObject, kTriglavPlugInModuleSwitchKindFilter);
                pStringService->releaseProc(moduleID);

                auto* info = new TransformFilterInfo{};
                info->regenRngState = static_cast<uint32_t>(GetTickCount64() ^ 0x5A3C9617u);
                *data = info;
                *result = kTriglavPlugInCallResultSuccess;
            }
        }
    } else if (selector == kTriglavPlugInSelectorModuleTerminate) {
        auto info = static_cast<TransformFilterInfo*>(*data);
        delete info;
        *data = nullptr;
        *result = kTriglavPlugInCallResultSuccess;
        TransformFilterCore::PluginModuleCleanUp();
    } else if (selector == kTriglavPlugInSelectorFilterInitialize) {
        const bool ok = InitializeTransformProperties(spec, pluginServer, *data, TransformPropertyCallBack);
        *result = ok ? kTriglavPlugInCallResultSuccess : kTriglavPlugInCallResultFailed;
    } else if (selector == kTriglavPlugInSelectorFilterTerminate) {
        *result = kTriglavPlugInCallResultSuccess;
    } else if (selector == kTriglavPlugInSelectorFilterRun) {
        auto pRecordSuite = &pluginServer->recordSuite;
        auto pOffscreenService = pluginServer->serviceSuite.offscreenService;
        auto pProp1 = pluginServer->serviceSuite.propertyService;
        auto pProp2 = pluginServer->serviceSuite.propertyService2;
        auto hostObject = pluginServer->hostObject;

        auto& customFilter = TransformFilterCore::GetIns();
        if (TriglavPlugInGetFilterRunRecord(pRecordSuite) && pOffscreenService && pProp1 && pProp2) {
            if (!customFilter.Init(pluginServer)) {
                customFilter.ShutDown();
                return;
            }

            auto info = static_cast<TransformFilterInfo*>(*data);
            if (!info) {
                customFilter.ShutDown();
                return;
            }
            info->pService1 = pProp1;
            info->pService2 = pProp2;
            ResetParamsToDefaults(spec, info->params, customFilter.DefaultCenter(), customFilter.HasSelection());
            info->hasValues = false;

            auto syncHostProperties = [&]() {
                auto* runRecord = TriglavPlugInGetFilterRunRecord(pRecordSuite);
                if (!runRecord || !runRecord->getPropertyProc) return;
                TriglavPlugInPropertyObject propertyObject = nullptr;
                if (TriglavPlugInFilterRunGetProperty(pRecordSuite, &propertyObject, hostObject) != kTriglavPlugInAPIResultSuccess || !propertyObject) {
                    return;
                }
                ReadParamsFromObject(spec, info->pService1, info->pService2, propertyObject, info->params, false);
                info->params.hasSelection = customFilter.HasSelection();
                info->hasValues = true;
            };

            syncHostProperties();
            info->live.Reset();
            auto renderFinal = [&] {
                syncHostProperties();
                return info->live.Frame(true, [] { return GetTickCount64(); }, [&] {
                    customFilter.OnParamChanged(info->params);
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
            CspPlusFilter::ReportPreviewSession(spec.notifyName, info->live.liveFrames, info->live.forcedFrames, ok);
            *result = ok ? kTriglavPlugInCallResultSuccess : kTriglavPlugInCallResultFailed;
        }
        customFilter.ShutDown();
    }
}
