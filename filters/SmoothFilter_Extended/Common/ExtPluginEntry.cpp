#include "pch.h"
#include "ExtPluginEntry.h"
#include "ExtFilterCore.h"
#include "FilterSession.h"
#include "LivePreview.h"
#include "CspPlusFilterClient.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace SmoothExt {

namespace {

struct ExtFilterInfo {
    LivePreview live;
    ExtParams params{};
    bool hasValues = false;
    uint32_t rngState = 1u;
    bool updatingPreset = false;
    TriglavPlugInPropertyService* pService1 = nullptr;
    TriglavPlugInPropertyService2* pService2 = nullptr;
};

void NotifyCompanionFilterLoaded(const char* name) noexcept {
    CspPlusFilter::NotifySmoothFilterLoaded(name);
}

void AssignDoubleSlot(ExtParams& ep, ParamSlot slot, double v) noexcept {
    switch (slot) {
    case ParamSlot::P0: ep.p[0] = v; break;
    case ParamSlot::P1: ep.p[1] = v; break;
    case ParamSlot::P2: ep.p[2] = v; break;
    case ParamSlot::P3: ep.p[3] = v; break;
    case ParamSlot::P4: ep.p[4] = v; break;
    case ParamSlot::P5: ep.p[5] = v; break;
    default: break;
    }
}

void AssignIntSlot(ExtParams& ep, ParamSlot slot, int32_t v) noexcept {
    switch (slot) {
    case ParamSlot::I0: ep.i[0] = v; break;
    case ParamSlot::I1: ep.i[1] = v; break;
    case ParamSlot::I2: ep.i[2] = v; break;
    case ParamSlot::I3: ep.i[3] = v; break;
    case ParamSlot::I4: ep.i[4] = v; break;
    case ParamSlot::I5: ep.i[5] = v; break;
    case ParamSlot::I6: ep.i[6] = v; break;
    case ParamSlot::I7: ep.i[7] = v; break;
    case ParamSlot::I8: ep.i[8] = v; break;
    default: break;
    }
}

void ResetParamsToDefaults(
    const ExtPluginSpec& spec,
    ExtParams& ep,
    TriglavPlugInPoint defCenter,
    bool hasSel,
    bool alphaLocked,
    uint32_t drawColorRGBA,
    uint32_t seed) noexcept
{
    ep = {};
    ep.kind = spec.extKind;
    ep.centerX = defCenter.x;
    ep.centerY = defCenter.y;
    ep.hasSelection = hasSel;
    ep.alphaLocked = alphaLocked;
    ep.drawColorRGBA = drawColorRGBA;
    ep.noiseSeed = seed;
    for (int32_t k = 0; k < spec.propCount; ++k) {
        const auto& p = spec.props[k];
        switch (p.kind) {
        case PropKind::Decimal:
        case PropKind::DecimalPixel:
            AssignDoubleSlot(ep, p.slot, p.defVal);
            break;
        case PropKind::Integer:
        case PropKind::Boolean:
        case PropKind::Enum:
            AssignIntSlot(ep, p.slot, static_cast<int32_t>(p.defVal));
            break;
        case PropKind::Point:
        case PropKind::VoidPushButton:
            break;
        }
    }
}

bool ValidateEnumValue(const PropItemSpec& p, int32_t v) noexcept {
    if (!p.enumChoices || p.enumChoiceCount <= 0) return false;
    for (int32_t j = 0; j < p.enumChoiceCount; ++j) {
        if (p.enumChoices[j].value == v) return true;
    }
    return false;
}

bool ReadParamsFromObject(
    const ExtPluginSpec& spec,
    TriglavPlugInPropertyService* p1,
    TriglavPlugInPropertyService2* p2,
    TriglavPlugInPropertyObject obj,
    ExtParams& outParams,
    bool strictAll) noexcept
{
    if (!p1 || !p2 || !obj) return false;
    ExtParams next = outParams;
    next.kind = spec.extKind;

    for (int32_t k = 0; k < spec.propCount; ++k) {
        const auto& p = spec.props[k];
        switch (p.kind) {
        case PropKind::Decimal:
        case PropKind::DecimalPixel: {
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
        case PropKind::Integer: {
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
        case PropKind::Boolean: {
            if (!p1->getBooleanValueProc) { if (strictAll) return false; break; }
            TriglavPlugInBool v = (p.defVal != 0.0) ? 1 : 0;
            if (p1->getBooleanValueProc(&v, obj, p.key) == kTriglavPlugInAPIResultSuccess) {
                AssignIntSlot(next, p.slot, v ? 1 : 0);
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
        case PropKind::VoidPushButton:
            break;
        }
    }

    outParams = next;
    return true;
}

bool InitializeExtProperties(
    const ExtPluginSpec& spec,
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
    if (!strings || !record ||
        !strings->releaseProc || !strings->createWithStringIDProc ||
        !record->setFilterCategoryNameProc || !record->setFilterNameProc ||
        !record->setCanPreviewProc || !record->setTargetKindsProc) {
        return false;
    }

    struct Resources {
        TriglavPlugInStringService* strings;
        TriglavPlugInPropertyService* properties;
        std::vector<TriglavPlugInStringObject> ownedStrings;
        TriglavPlugInPropertyObject object = nullptr;
        ~Resources() {
            if (object && properties && properties->releaseProc) properties->releaseProc(object);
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
    if (TriglavPlugInFilterInitializeSetCanPreview(records, host, spec.canPreview ? kTriglavPlugInBoolTrue : kTriglavPlugInBoolFalse) != kTriglavPlugInAPIResultSuccess) return false;
    if (spec.useBlank && record->setUseBlankImageProc) {
        if (TriglavPlugInFilterInitializeSetUseBlankImage(records, host, kTriglavPlugInBoolTrue) != kTriglavPlugInAPIResultSuccess) return false;
    }
    TriglavPlugInInt target = kTriglavPlugInFilterTargetKindRasterLayerRGBAlpha;
    if (TriglavPlugInFilterInitializeSetTargetKinds(records, host, &target, 1) != kTriglavPlugInAPIResultSuccess) return false;

    // Dialogless one-click filters (e.g. Blur, BlurStrong, Smoothing, Sharpen, SharpenStrong)
    // do NOT register a property object or property callback -> CSP executes them immediately!
    if (spec.propCount <= 0 || !spec.props) {
        return true;
    }

    if (!properties || !extended ||
        !properties->createProc || !properties->releaseProc || !properties->addItemProc ||
        !extended->setItemStoreValueProc ||
        !record->setPropertyProc || !record->setPropertyCallBackProc) {
        return false;
    }

    if (properties->createProc(&res.object) != kTriglavPlugInAPIResultSuccess || !res.object) return false;
    auto obj = res.object;

    for (int32_t k = 0; k < spec.propCount; ++k) {
        const auto& p = spec.props[k];
        auto cap = res.LoadStr(host, p.captionStringId);
        if (!cap) return false;

        switch (p.kind) {
        case PropKind::Decimal:
        case PropKind::DecimalPixel: {
            if (!properties->setDecimalMinValueProc || !properties->setDecimalMaxValueProc ||
                !properties->setDecimalDefaultValueProc || !properties->setDecimalValueProc) return false;
            const TriglavPlugInInt vkind = (p.kind == PropKind::DecimalPixel)
                ? kTriglavPlugInPropertyValueKindPixel
                : kTriglavPlugInPropertyValueKindDefault;
            if (properties->addItemProc(obj, p.key,
                    kTriglavPlugInPropertyValueTypeDecimal,
                    vkind,
                    kTriglavPlugInPropertyInputKindDefault,
                    cap, p.accessKey) != kTriglavPlugInAPIResultSuccess) return false;
            if (properties->setDecimalMinValueProc(obj, p.key, p.minVal) != kTriglavPlugInAPIResultSuccess) return false;
            if (properties->setDecimalMaxValueProc(obj, p.key, p.maxVal) != kTriglavPlugInAPIResultSuccess) return false;
            if (properties->setDecimalDefaultValueProc(obj, p.key, p.defVal) != kTriglavPlugInAPIResultSuccess) return false;
            if (properties->setDecimalValueProc(obj, p.key, p.defVal) != kTriglavPlugInAPIResultSuccess) return false;
            if (extended->setItemStoreValueProc(obj, p.key, p.storeValue ? kTriglavPlugInBoolTrue : kTriglavPlugInBoolFalse) != kTriglavPlugInAPIResultSuccess) return false;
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
            if (extended->setItemStoreValueProc(obj, p.key, p.storeValue ? kTriglavPlugInBoolTrue : kTriglavPlugInBoolFalse) != kTriglavPlugInAPIResultSuccess) return false;
            break;
        }
        case PropKind::Boolean: {
            if (!properties->setBooleanDefaultValueProc || !properties->setBooleanValueProc) return false;
            if (properties->addItemProc(obj, p.key,
                    kTriglavPlugInPropertyValueTypeBoolean,
                    kTriglavPlugInPropertyValueKindDefault,
                    kTriglavPlugInPropertyInputKindDefault,
                    cap, p.accessKey) != kTriglavPlugInAPIResultSuccess) return false;
            const TriglavPlugInBool bv = (p.defVal != 0.0) ? kTriglavPlugInBoolTrue : kTriglavPlugInBoolFalse;
            if (properties->setBooleanDefaultValueProc(obj, p.key, bv) != kTriglavPlugInAPIResultSuccess) return false;
            if (properties->setBooleanValueProc(obj, p.key, bv) != kTriglavPlugInAPIResultSuccess) return false;
            if (extended->setItemStoreValueProc(obj, p.key, p.storeValue ? kTriglavPlugInBoolTrue : kTriglavPlugInBoolFalse) != kTriglavPlugInAPIResultSuccess) return false;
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
            if (extended->setItemStoreValueProc(obj, p.key, p.storeValue ? kTriglavPlugInBoolTrue : kTriglavPlugInBoolFalse) != kTriglavPlugInAPIResultSuccess) return false;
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
            if (extended->setItemStoreValueProc(obj, p.key, p.storeValue ? kTriglavPlugInBoolTrue : kTriglavPlugInBoolFalse) != kTriglavPlugInAPIResultSuccess) return false;
            break;
        }
        case PropKind::VoidPushButton: {
            if (properties->addItemProc(obj, p.key,
                    kTriglavPlugInPropertyValueTypeVoid,
                    kTriglavPlugInPropertyValueKindDefault,
                    kTriglavPlugInPropertyInputKindPushButton,
                    cap, p.accessKey) != kTriglavPlugInAPIResultSuccess) return false;
            if (extended->setItemStoreValueProc(obj, p.key, kTriglavPlugInBoolTrue) != kTriglavPlugInAPIResultSuccess) return false;
            break;
        }
        }
    }

    if (TriglavPlugInFilterInitializeSetProperty(records, host, obj) != kTriglavPlugInAPIResultSuccess) return false;
    if (TriglavPlugInFilterInitializeSetPropertyCallBack(records, host, callback, data) != kTriglavPlugInAPIResultSuccess) return false;
    return true;
}

void TRIGLAV_PLUGIN_CALLBACK ExtPropertyCallBack(
    TriglavPlugInInt* result,
    TriglavPlugInPropertyObject object,
    const TriglavPlugInInt itemKey,
    const TriglavPlugInInt notify,
    TriglavPlugInPtr data)
{
    if (!result) return;
    *result = kTriglavPlugInPropertyCallBackResultNoModify;
    auto info = static_cast<ExtFilterInfo*>(data);
    if (!info || !info->pService1 || !info->pService2) return;

    const auto& spec = GetExtPluginSpec();

    if (notify == kTriglavPlugInPropertyCallBackNotifyButtonPushed) {
        if (spec.resetButtonKey != 0 && itemKey == spec.resetButtonKey) {
            for (int32_t k = 0; k < spec.propCount; ++k) {
                const auto& p = spec.props[k];
                switch (p.kind) {
                case PropKind::Decimal:
                case PropKind::DecimalPixel:
                    if (info->pService1->setDecimalValueProc) info->pService1->setDecimalValueProc(object, p.key, p.defVal);
                    AssignDoubleSlot(info->params, p.slot, p.defVal);
                    break;
                case PropKind::Integer:
                    if (info->pService1->setIntegerValueProc) info->pService1->setIntegerValueProc(object, p.key, static_cast<TriglavPlugInInt>(p.defVal));
                    AssignIntSlot(info->params, p.slot, static_cast<int32_t>(p.defVal));
                    break;
                case PropKind::Boolean:
                    if (info->pService1->setBooleanValueProc) info->pService1->setBooleanValueProc(object, p.key, (p.defVal != 0.0) ? 1 : 0);
                    AssignIntSlot(info->params, p.slot, (p.defVal != 0.0) ? 1 : 0);
                    break;
                case PropKind::Enum:
                    if (info->pService2->setEnumerationValueProc) info->pService2->setEnumerationValueProc(object, p.key, static_cast<TriglavPlugInInt>(p.defVal));
                    AssignIntSlot(info->params, p.slot, static_cast<int32_t>(p.defVal));
                    break;
                default:
                    break;
                }
            }
            info->hasValues = true;
            *result = info->live.HandlePropertyCallback(true, [] { return GetTickCount64(); }, [info] {
                auto& filter = ExtFilterCore::GetIns();
                filter.OnParamChanged(info->params);
                return filter.Succeeded();
            });
        }
        return;
    }

    if (notify != kTriglavPlugInPropertyCallBackNotifyValueChanged) {
        return;
    }

    // RetroFilm bidirectional preset synchronization (exact match to official TPPFilmCameraStyle.dll)
    if (spec.isRetroFilm && !info->updatingPreset) {
        if (itemKey == 800) {
            TriglavPlugInInt presetVal = 804;
            if (info->pService2->getEnumerationValueProc &&
                info->pService2->getEnumerationValueProc(&presetVal, object, 800) == kTriglavPlugInAPIResultSuccess) {
                int eff = 0, ca = 0;
                double noise = 0.0;
                bool applyPreset = false;
                if (presetVal == 801) { eff = 706; ca = 20; noise = 30.0; applyPreset = true; }
                else if (presetVal == 802) { eff = 703; ca = 40; noise = 10.0; applyPreset = true; }
                else if (presetVal == 803) { eff = 705; ca = 0;  noise = 0.0;  applyPreset = true; }
                if (applyPreset) {
                    info->updatingPreset = true;
                    if (info->pService2->setEnumerationValueProc) info->pService2->setEnumerationValueProc(object, 700, eff);
                    if (info->pService1->setIntegerValueProc)     info->pService1->setIntegerValueProc(object, 300, ca);
                    if (info->pService1->setDecimalValueProc)     info->pService1->setDecimalValueProc(object, 600, noise);
                    info->updatingPreset = false;
                }
            }
        } else if (itemKey == 700 || itemKey == 300 || itemKey == 600) {
            if (info->pService2->setEnumerationValueProc) {
                info->updatingPreset = true;
                info->pService2->setEnumerationValueProc(object, 800, 804);
                info->updatingPreset = false;
            }
        }
    }

    // PencilDrawing mutual non-empty checkbox guard (exact match to official PencilArtFilter.dll)
    if (spec.extKind == ExtKind::PencilDrawing && !info->updatingPreset &&
        (itemKey == 1 || itemKey == 11) &&
        info->pService1->getBooleanValueProc && info->pService1->setBooleanValueProc) {
        TriglavPlugInBool outl = 1, hatch = 1;
        info->pService1->getBooleanValueProc(&outl, object, 1);
        info->pService1->getBooleanValueProc(&hatch, object, 11);
        if (!outl && !hatch) {
            info->updatingPreset = true;
            if (itemKey == 1) info->pService1->setBooleanValueProc(object, 11, kTriglavPlugInBoolTrue);
            else              info->pService1->setBooleanValueProc(object, 1,  kTriglavPlugInBoolTrue);
            info->updatingPreset = false;
        }
    }

    ExtParams next = info->params;
    if (!ReadParamsFromObject(spec, info->pService1, info->pService2, object, next, true)) {
        return;
    }

    const bool changed = !info->hasValues || (info->params != next);
    if (changed && (spec.extKind == ExtKind::Noise || spec.extKind == ExtKind::RetroFilm)) {
        info->rngState = info->rngState * 1664525u + 1013904223u;
        next.noiseSeed = info->rngState;
    }
    info->params = next;
    info->hasValues = true;

    *result = info->live.HandlePropertyCallback(changed, [] { return GetTickCount64(); }, [info] {
        auto& filter = ExtFilterCore::GetIns();
        filter.OnParamChanged(info->params);
        return filter.Succeeded();
    });
}

} // namespace

} // namespace SmoothExt

void TRIGLAV_PLUGIN_API TriglavPluginCall(
    TriglavPlugInInt* result,
    TriglavPlugInPtr* data,
    const TriglavPlugInInt selector,
    TriglavPlugInServer* pluginServer,
    TriglavPlugInPtr)
{
    using namespace SmoothExt;

    if (!result || !data) return;
    *result = kTriglavPlugInCallResultFailed;
    if (!pluginServer) return;

    const auto& spec = GetExtPluginSpec();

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

                auto* info = new ExtFilterInfo{};
                info->rngState = static_cast<uint32_t>(GetTickCount64() ^ 0x9E3779B9u);
                *data = info;
                *result = kTriglavPlugInCallResultSuccess;
            }
        }
    } else if (selector == kTriglavPlugInSelectorModuleTerminate) {
        auto info = static_cast<ExtFilterInfo*>(*data);
        delete info;
        *data = nullptr;
        *result = kTriglavPlugInCallResultSuccess;
        ExtFilterCore::PluginModuleCleanUp();
    } else if (selector == kTriglavPlugInSelectorFilterInitialize) {
        const bool ok = InitializeExtProperties(spec, pluginServer, *data, ExtPropertyCallBack);
        *result = ok ? kTriglavPlugInCallResultSuccess : kTriglavPlugInCallResultFailed;
    } else if (selector == kTriglavPlugInSelectorFilterTerminate) {
        *result = kTriglavPlugInCallResultSuccess;
    } else if (selector == kTriglavPlugInSelectorFilterRun) {
        auto pRecordSuite = &pluginServer->recordSuite;
        auto pOffscreenService = pluginServer->serviceSuite.offscreenService;
        auto pProp1 = pluginServer->serviceSuite.propertyService;
        auto pProp2 = pluginServer->serviceSuite.propertyService2;
        auto hostObject = pluginServer->hostObject;

        auto& customFilter = ExtFilterCore::GetIns();
        const bool needProps = (spec.propCount > 0);
        if (TriglavPlugInGetFilterRunRecord(pRecordSuite) && pOffscreenService &&
            (!needProps || (pProp1 && pProp2))) {
            if (!customFilter.Init(pluginServer, spec.extKind)) {
                customFilter.ShutDown();
                return;
            }

            auto info = static_cast<ExtFilterInfo*>(*data);
            if (!info) {
                customFilter.ShutDown();
                return;
            }
            info->pService1 = pProp1;
            info->pService2 = pProp2;
            info->rngState = info->rngState * 1664525u + 1013904223u;
            ResetParamsToDefaults(
                spec,
                info->params,
                customFilter.DefaultCenter(),
                customFilter.HasSelection(),
                customFilter.AlphaLocked(),
                customFilter.DrawColorRGBA(),
                info->rngState);
            info->hasValues = false;

            auto syncHostProperties = [&]() {
                if (!needProps) {
                    info->hasValues = true;
                    return;
                }
                auto* runRecord = TriglavPlugInGetFilterRunRecord(pRecordSuite);
                if (!runRecord || !runRecord->getPropertyProc) return;
                TriglavPlugInPropertyObject propertyObject = nullptr;
                if (TriglavPlugInFilterRunGetProperty(pRecordSuite, &propertyObject, hostObject) != kTriglavPlugInAPIResultSuccess || !propertyObject) {
                    return;
                }
                ReadParamsFromObject(spec, info->pService1, info->pService2, propertyObject, info->params, false);
                info->params.hasSelection = customFilter.HasSelection();
                info->params.alphaLocked = customFilter.AlphaLocked();
                info->params.drawColorRGBA = customFilter.DrawColorRGBA();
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
                    info->live.callbacksAllowed = (needProps && state == kTriglavPlugInFilterRunProcessStateEnd);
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
