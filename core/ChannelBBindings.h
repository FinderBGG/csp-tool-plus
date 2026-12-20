#pragma once
// Channel B (CSPPlusCore.dll) Typed Bindings for T2/T3 & Companion Modules.
// Kept strictly outside read-only HostProfileV2.h
// so Channel A and Channel B preserve binary ABI compatibility with zero merge conflicts.

#include "HostProfileV2Loader.h"

namespace CspProfileV2 {

// ============================================================================
// Batch 1A: channelB.colorPreviewDebounce
// ============================================================================
struct ColorPreviewDebounceBinding {
    bool      present = false;
    uint32_t  rvaRefreshPreview = 0;
    uint32_t  rvaNativeWindowHandleGlobal = 0;
    GuardSpec guardRefreshPreview{};
    bool      hasGuardNativeWindowHandle = false;
    GuardSpec guardNativeWindowHandle{};
    std::vector<GuardSpec> extraGuards;
};

inline bool ExtractColorPreviewDebounceBinding(
    const HostProfileV2& profile,
    ColorPreviewDebounceBinding& out)
{
    out = ColorPreviewDebounceBinding{};
    const auto* mod = profile.Module("channelB.colorPreviewDebounce");
    if (!mod || !mod->verified) return false;
    out.rvaRefreshPreview = mod->Rva("refreshPreview");
    if (const auto* dr = profile.DataRef("nativeWindowHandleGlobal")) {
        out.rvaNativeWindowHandleGlobal = dr->dataRva;
        if (dr->guard.len > 0) {
            out.hasGuardNativeWindowHandle = true;
            out.guardNativeWindowHandle = dr->guard;
        }
    }
    if (!out.rvaNativeWindowHandleGlobal) {
        out.rvaNativeWindowHandleGlobal = mod->Rva("nativeWindowHandleGlobal");
    }
    if (!out.rvaRefreshPreview || !out.rvaNativeWindowHandleGlobal) return false;

    const auto* gRefresh = FindGuardForRva(*mod, out.rvaRefreshPreview);
    if (!gRefresh || gRefresh->len < 12) return false;
    out.guardRefreshPreview = *gRefresh;
    for (const auto& g : mod->guards) {
        if (g.rva != out.rvaRefreshPreview) out.extraGuards.push_back(g);
    }
    out.present = true;
    return true;
}

// ============================================================================
// Batch 1B: channelB.history
// ============================================================================
struct HistoryBinding {
    bool      present = false;
    uint32_t  rvaEditRotateFlipCanvas = 0;
    uint32_t  rvaUndoModelNotifyChanged = 0;
    uint32_t  rvaUndoModelUndo = 0;
    uint32_t  rvaUndoModelUndoN = 0;
    uint32_t  rvaUndoModelRedo = 0;
    uint32_t  rvaUndoModelRedoN = 0;
    uint32_t  rvaUndoModelCanUndo = 0;
    uint32_t  rvaUndoModelCanRedo = 0;
    uint32_t  rvaUndoStackPush = 0;
    uint32_t  rvaUndoStackEraseRange = 0;
    uint32_t  rvaUndoStackGetUndoAt = 0;
    uint32_t  rvaUndoStackGetRedoAt = 0;
    uint32_t  rvaUndoModelGetCurrentStack = 0;

    GuardSpec guardEditRotateFlipCanvas{};
    GuardSpec guardUndoModelNotifyChanged{};
    GuardSpec guardUndoModelUndo{};
    GuardSpec guardUndoModelUndoN{};
    GuardSpec guardUndoModelRedo{};
    GuardSpec guardUndoModelRedoN{};
    GuardSpec guardUndoModelCanUndo{};
    GuardSpec guardUndoModelCanRedo{};
    GuardSpec guardUndoStackPush{};
    GuardSpec guardUndoStackEraseRange{};
    GuardSpec guardUndoStackGetUndoAt{};
    GuardSpec guardUndoStackGetRedoAt{};
    GuardSpec guardUndoModelGetCurrentStack{};
    std::vector<GuardSpec> extraGuards;
};

inline bool ExtractHistoryBinding(
    const HostProfileV2& profile,
    HistoryBinding& out)
{
    out = HistoryBinding{};
    const auto* mod = profile.Module("channelB.history");
    if (!mod || !mod->verified) return false;

    out.rvaEditRotateFlipCanvas     = mod->Rva("editRotateFlipCanvas");
    out.rvaUndoModelNotifyChanged   = mod->Rva("undoModelNotifyChanged");
    out.rvaUndoModelUndo            = mod->Rva("undoModelUndo");
    out.rvaUndoModelUndoN           = mod->Rva("undoModelUndoN");
    out.rvaUndoModelRedo            = mod->Rva("undoModelRedo");
    out.rvaUndoModelRedoN           = mod->Rva("undoModelRedoN");
    out.rvaUndoModelCanUndo         = mod->Rva("undoModelCanUndo");
    out.rvaUndoModelCanRedo         = mod->Rva("undoModelCanRedo");
    out.rvaUndoStackPush            = mod->Rva("undoStackPush");
    out.rvaUndoStackEraseRange      = mod->Rva("undoStackEraseRange");
    out.rvaUndoStackGetUndoAt       = mod->Rva("undoStackGetUndoAt");
    out.rvaUndoStackGetRedoAt       = mod->Rva("undoStackGetRedoAt");
    out.rvaUndoModelGetCurrentStack = mod->Rva("undoModelGetCurrentStack");

    if (!out.rvaEditRotateFlipCanvas || !out.rvaUndoModelNotifyChanged ||
        !out.rvaUndoModelUndo || !out.rvaUndoModelUndoN ||
        !out.rvaUndoModelRedo || !out.rvaUndoModelRedoN ||
        !out.rvaUndoModelCanUndo || !out.rvaUndoModelCanRedo ||
        !out.rvaUndoStackPush || !out.rvaUndoStackEraseRange ||
        !out.rvaUndoStackGetUndoAt || !out.rvaUndoStackGetRedoAt ||
        !out.rvaUndoModelGetCurrentStack) {
        return false;
    }

    auto needGuard = [&](uint32_t rva, GuardSpec& dst) -> bool {
        const auto* g = FindGuardForRva(*mod, rva);
        if (!g || g->len < 12) return false;
        dst = *g;
        return true;
    };

    if (!needGuard(out.rvaEditRotateFlipCanvas, out.guardEditRotateFlipCanvas) ||
        !needGuard(out.rvaUndoModelNotifyChanged, out.guardUndoModelNotifyChanged) ||
        !needGuard(out.rvaUndoModelUndo, out.guardUndoModelUndo) ||
        !needGuard(out.rvaUndoModelUndoN, out.guardUndoModelUndoN) ||
        !needGuard(out.rvaUndoModelRedo, out.guardUndoModelRedo) ||
        !needGuard(out.rvaUndoModelRedoN, out.guardUndoModelRedoN) ||
        !needGuard(out.rvaUndoModelCanUndo, out.guardUndoModelCanUndo) ||
        !needGuard(out.rvaUndoModelCanRedo, out.guardUndoModelCanRedo) ||
        !needGuard(out.rvaUndoStackPush, out.guardUndoStackPush) ||
        !needGuard(out.rvaUndoStackEraseRange, out.guardUndoStackEraseRange) ||
        !needGuard(out.rvaUndoStackGetUndoAt, out.guardUndoStackGetUndoAt) ||
        !needGuard(out.rvaUndoStackGetRedoAt, out.guardUndoStackGetRedoAt) ||
        !needGuard(out.rvaUndoModelGetCurrentStack, out.guardUndoModelGetCurrentStack)) {
        return false;
    }

    for (const auto& g : mod->guards) {
        if (g.rva != out.rvaEditRotateFlipCanvas &&
            g.rva != out.rvaUndoModelNotifyChanged &&
            g.rva != out.rvaUndoModelUndo &&
            g.rva != out.rvaUndoModelUndoN &&
            g.rva != out.rvaUndoModelRedo &&
            g.rva != out.rvaUndoModelRedoN &&
            g.rva != out.rvaUndoModelCanUndo &&
            g.rva != out.rvaUndoModelCanRedo &&
            g.rva != out.rvaUndoStackPush &&
            g.rva != out.rvaUndoStackEraseRange &&
            g.rva != out.rvaUndoStackGetUndoAt &&
            g.rva != out.rvaUndoStackGetRedoAt &&
            g.rva != out.rvaUndoModelGetCurrentStack) {
            out.extraGuards.push_back(g);
        }
    }

    out.present = true;
    return true;
}

// ============================================================================
// Batch 1C: channelB.layerLabel
// ============================================================================
struct LayerLabelBinding {
    bool      present = false;
    uint32_t  rvaDrawItem = 0;
    uint32_t  rvaGetFont = 0;
    uint32_t  rvaDrawStatusIcons = 0;
    uint32_t  rvaDrawBadgeIcon = 0;
    uint32_t  rvaMeasureText = 0;
    uint32_t  rvaGetBlendName = 0;
    uint32_t  rvaViewGetScale = 0;
    uint32_t  rvaViewInvalidate = 0;
    uint32_t  rvaIconGetSize = 0;
    uint32_t  rvaGetThemeTone = 0;
    uint32_t  rvaPwStrCtor = 0;
    uint32_t  rvaPwStrDtor = 0;
    uint32_t  rvaPwStrResize = 0;
    uint32_t  rvaColorSetRgb = 0;
    uint32_t  rvaBadgeIconGlobal = 0;
    uint32_t  rvaLayerViewVtable = 0;

    uint16_t  offPwStringHeapPtr = 0x08;
    uint16_t  offPwStringLen = 0x18;
    uint16_t  offPwStringInlineBuf = 0x20;

    GuardSpec guardDrawItem{};
    bool      hasGuardBadgeIconGlobal = false;
    GuardSpec guardBadgeIconGlobal{};
    std::vector<GuardSpec> helperGuards;
};

inline bool ExtractLayerLabelBinding(
    const HostProfileV2& profile,
    LayerLabelBinding& out)
{
    out = LayerLabelBinding{};
    const auto* mod = profile.Module("channelB.layerLabel");
    if (!mod || !mod->verified) return false;

    out.rvaDrawItem        = mod->Rva("drawItem");
    out.rvaGetFont         = mod->Rva("getFont");
    out.rvaDrawStatusIcons = mod->Rva("drawStatusIcons");
    out.rvaDrawBadgeIcon   = mod->Rva("drawBadgeIcon");
    out.rvaMeasureText     = mod->Rva("measureText");
    out.rvaGetBlendName    = mod->Rva("getBlendName");
    out.rvaViewGetScale    = mod->Rva("viewGetScale");
    out.rvaViewInvalidate  = mod->Rva("viewInvalidate");
    out.rvaIconGetSize     = mod->Rva("iconGetSize");
    out.rvaGetThemeTone    = mod->Rva("getThemeTone");
    out.rvaPwStrCtor       = mod->Rva("pwStrCtor");
    out.rvaPwStrDtor       = mod->Rva("pwStrDtor");
    out.rvaPwStrResize     = mod->Rva("pwStrResize");
    out.rvaColorSetRgb     = mod->Rva("colorSetRgb");
    out.rvaLayerViewVtable = profile.Vtable("URLayerListView");

    if (const auto* dr = profile.DataRef("badgeIconGlobal")) {
        out.rvaBadgeIconGlobal = dr->dataRva;
        if (dr->guard.len > 0) {
            out.hasGuardBadgeIconGlobal = true;
            out.guardBadgeIconGlobal = dr->guard;
        }
    }
    if (!out.rvaBadgeIconGlobal) {
        out.rvaBadgeIconGlobal = mod->Rva("badgeIconGlobal");
    }

    if (!out.rvaDrawItem || !out.rvaGetFont || !out.rvaDrawStatusIcons ||
        !out.rvaDrawBadgeIcon || !out.rvaMeasureText || !out.rvaGetBlendName ||
        !out.rvaViewGetScale || !out.rvaViewInvalidate || !out.rvaIconGetSize ||
        !out.rvaGetThemeTone || !out.rvaPwStrCtor || !out.rvaPwStrDtor ||
        !out.rvaPwStrResize || !out.rvaColorSetRgb ||
        !out.rvaBadgeIconGlobal || !out.rvaLayerViewVtable) {
        return false;
    }

    out.offPwStringHeapPtr   = static_cast<uint16_t>(profile.Offset("PWString.heapPtr", 0x08));
    out.offPwStringLen       = static_cast<uint16_t>(profile.Offset("PWString.len", 0x18));
    out.offPwStringInlineBuf = static_cast<uint16_t>(profile.Offset("PWString.inlineBuf", 0x20));

    const auto* gDraw = FindGuardForRva(*mod, out.rvaDrawItem);
    if (!gDraw || gDraw->len < 12) return false;
    out.guardDrawItem = *gDraw;
    for (const auto& g : mod->guards) {
        if (g.rva != out.rvaDrawItem) out.helperGuards.push_back(g);
    }
    out.present = true;
    return true;
}

// ============================================================================
// Batch 2A: channelB.scrollbarHide
// ============================================================================
struct ScrollbarHideBinding {
    bool     present = false;
    // 9 hook targets
    uint32_t rvaBoothOnMenuButtonEvent = 0;
    uint32_t rvaPwsvRelayoutScrollbars = 0;
    uint32_t rvaPwsvGetBarFlags = 0;
    uint32_t rvaPwsvOnDraw = 0;
    uint32_t rvaPwsvDtor = 0;
    uint32_t rvaUxsvUpdateBarVisibility = 0;
    uint32_t rvaUxsvMeasure = 0;
    uint32_t rvaUxsvDtor = 0;
    uint32_t rvaSendMinMaxEvent = 0;

    // 28 native helpers in channelB.scrollbarHide
    uint32_t rvaBoothUpdateMinMax = 0;
    uint32_t rvaViewGetDpiMetric = 0;
    uint32_t rvaViewGetScale = 0;
    uint32_t rvaPwRationalCtor = 0;
    uint32_t rvaGetScrollbarWidth = 0;
    uint32_t rvaPwsvUpdatePageSize = 0;
    uint32_t rvaPwsvSyncContent = 0;
    uint32_t rvaViewInvalidate = 0;
    uint32_t rvaUxViewSetVisible = 0;
    uint32_t rvaUxViewInvalidateLayout = 0;
    uint32_t rvaMenuMakeItem = 0;
    uint32_t rvaMenuMakeSeparator = 0;
    uint32_t rvaMenuAddItem = 0;
    uint32_t rvaMenuGetCount = 0;
    uint32_t rvaMenuGetItem = 0;
    uint32_t rvaMenuItemGetCmdId = 0;
    uint32_t rvaMenuQParamCtor = 0;
    uint32_t rvaMenuQParamDtor = 0;
    uint32_t rvaMenuQParamUnpack = 0;
    uint32_t rvaMenuQParamGetMenu = 0;
    uint32_t rvaGetAtomId = 0;
    uint32_t rvaEventGetType = 0;
    uint32_t rvaIsCommandEvent = 0;
    uint32_t rvaCmdUnpackParam = 0;
    uint32_t rvaCmdDtorParam = 0;
    uint32_t rvaCmdPackParam = 0;
    uint32_t rvaCmdSetEnabled = 0;
    uint32_t rvaCmdSetChecked = 0;

    // 8 shared helpers pulled from channelB.menu / channelB.workTimeDisplay
    uint32_t rvaRegisterCommand = 0;
    uint32_t rvaPwStringInit = 0;
    uint32_t rvaPwStringResize = 0;
    uint32_t rvaPwStringDestroy = 0;
    uint32_t rvaOperatorNew = 0;
    uint32_t rvaMenuInit = 0;
    uint32_t rvaSharedCreateControl = 0;
    uint32_t rvaMenuItemSetSubmenu = 0;

    // 3 PWAtom globals (DataRefs)
    uint32_t rvaAtomQueryMenu = 0;
    uint32_t rvaAtomCmdExecute = 0;
    uint32_t rvaAtomCmdQuery = 0;

    // 6 RTTI vtables
    uint32_t rvaVtPWBooth = 0;
    uint32_t rvaVtPWScrollView = 0;
    uint32_t rvaVtPWUXViewAdaptor = 0;
    uint32_t rvaVtUXRootView = 0;
    uint32_t rvaVtUXRootViewOwnerAdaptor = 0;
    uint32_t rvaVtUXScrollView = 0;

    // Struct offsets
    uint16_t offPwsvBarFlags = 0x280;
    uint16_t offPwStringHeapPtr = 0x08;
    uint16_t offPwStringLen = 0x18;
    uint16_t offPwStringInlineBuf = 0x20;
    uint16_t offUxViewVisible = 0x108;
    uint16_t offUxRootOwnerPx = 0x1a8;
    uint16_t offUxRootOwnerPn = 0x1b0;
    uint16_t offUxsvVbar = 0x1b8;
    uint16_t offUxsvHbar = 0x1c8;
    uint16_t offUxsvAxis = 0x1d8;
    uint16_t offUxsvShowBar = 0x1e4;

    // Hook guards + helper/DataRef guards
    GuardSpec guardBoothOnMenuButtonEvent{};
    GuardSpec guardPwsvRelayoutScrollbars{};
    GuardSpec guardPwsvGetBarFlags{};
    GuardSpec guardPwsvOnDraw{};
    GuardSpec guardPwsvDtor{};
    GuardSpec guardUxsvUpdateBarVisibility{};
    GuardSpec guardUxsvMeasure{};
    GuardSpec guardUxsvDtor{};
    GuardSpec guardSendMinMaxEvent{};
    std::vector<GuardSpec> helperGuards;
    std::vector<GuardSpec> dataRefGuards;
};

inline bool ExtractScrollbarHideBinding(
    const HostProfileV2& profile,
    ScrollbarHideBinding& out)
{
    out = ScrollbarHideBinding{};
    const auto* mod = profile.Module("channelB.scrollbarHide");
    if (!mod || !mod->verified) return false;

    out.rvaBoothOnMenuButtonEvent  = mod->Rva("boothOnMenuButtonEvent");
    out.rvaPwsvRelayoutScrollbars  = mod->Rva("pwsvRelayoutScrollbars");
    out.rvaPwsvGetBarFlags         = mod->Rva("pwsvGetBarFlags");
    out.rvaPwsvOnDraw              = mod->Rva("pwsvOnDraw");
    out.rvaPwsvDtor                = mod->Rva("pwsvDtor");
    out.rvaUxsvUpdateBarVisibility = mod->Rva("uxsvUpdateBarVisibility");
    out.rvaUxsvMeasure             = mod->Rva("uxsvMeasure");
    out.rvaUxsvDtor                = mod->Rva("uxsvDtor");
    out.rvaSendMinMaxEvent         = mod->Rva("sendMinMaxEvent");

    out.rvaBoothUpdateMinMax       = mod->Rva("boothUpdateMinMax");
    out.rvaViewGetDpiMetric        = mod->Rva("viewGetDpiMetric");
    out.rvaViewGetScale            = mod->Rva("viewGetScale");
    out.rvaPwRationalCtor          = mod->Rva("pwRationalCtor");
    out.rvaGetScrollbarWidth       = mod->Rva("getScrollbarWidth");
    out.rvaPwsvUpdatePageSize      = mod->Rva("pwsvUpdatePageSize");
    out.rvaPwsvSyncContent         = mod->Rva("pwsvSyncContent");
    out.rvaViewInvalidate          = mod->Rva("viewInvalidate");
    out.rvaUxViewSetVisible        = mod->Rva("uxViewSetVisible");
    out.rvaUxViewInvalidateLayout  = mod->Rva("uxViewInvalidateLayout");
    out.rvaMenuMakeItem            = mod->Rva("menuMakeItem");
    out.rvaMenuMakeSeparator       = mod->Rva("menuMakeSeparator");
    out.rvaMenuAddItem             = mod->Rva("menuAddItem");
    out.rvaMenuGetCount            = mod->Rva("menuGetCount");
    out.rvaMenuGetItem             = mod->Rva("menuGetItem");
    out.rvaMenuItemGetCmdId        = mod->Rva("menuItemGetCmdId");
    out.rvaMenuQParamCtor          = mod->Rva("menuQParamCtor");
    out.rvaMenuQParamDtor          = mod->Rva("menuQParamDtor");
    out.rvaMenuQParamUnpack        = mod->Rva("menuQParamUnpack");
    out.rvaMenuQParamGetMenu       = mod->Rva("menuQParamGetMenu");
    out.rvaGetAtomId               = mod->Rva("getAtomId");
    out.rvaEventGetType            = mod->Rva("eventGetType");
    out.rvaIsCommandEvent          = mod->Rva("isCommandEvent");
    out.rvaCmdUnpackParam          = mod->Rva("cmdUnpackParam");
    out.rvaCmdDtorParam            = mod->Rva("cmdDtorParam");
    out.rvaCmdPackParam            = mod->Rva("cmdPackParam");
    out.rvaCmdSetEnabled           = mod->Rva("cmdSetEnabled");
    out.rvaCmdSetChecked           = mod->Rva("cmdSetChecked");

    // Pull registerCommand, PWString, and native submenu helpers from channelB.menu (or mod itself if duplicated)
    const auto* menuMod = profile.Module("channelB.menu");
    out.rvaRegisterCommand     = mod->Rva("registerCommand",     menuMod ? menuMod->Rva("registerCommand") : 0);
    out.rvaPwStringInit        = mod->Rva("pwStringInit",        menuMod ? menuMod->Rva("pwStringInit") : 0);
    out.rvaPwStringResize      = mod->Rva("pwStringResize",      menuMod ? menuMod->Rva("pwStringResize") : 0);
    out.rvaPwStringDestroy     = mod->Rva("pwStringDestroy",     menuMod ? menuMod->Rva("pwStringDestroy") : 0);
    out.rvaOperatorNew         = mod->Rva("operatorNew",         menuMod ? menuMod->Rva("operatorNew") : 0);
    out.rvaMenuInit            = mod->Rva("menuInit",            menuMod ? menuMod->Rva("menuInit") : 0);
    out.rvaSharedCreateControl = mod->Rva("sharedCreateControl", menuMod ? menuMod->Rva("sharedCreateControl") : 0);
    out.rvaMenuItemSetSubmenu  = mod->Rva("menuItemSetSubmenu",  menuMod ? menuMod->Rva("menuItemSetSubmenu") : 0);

    auto pullDataRef = [&](const char* drName, const char* modKey, uint32_t& dst) {
        if (const auto* dr = profile.DataRef(drName)) {
            dst = dr->dataRva;
            if (dr->guard.len > 0) out.dataRefGuards.push_back(dr->guard);
        }
        if (!dst) dst = mod->Rva(modKey);
    };
    pullDataRef("atomQueryMenu",           "atomQueryMenu",  out.rvaAtomQueryMenu);
    pullDataRef("atomCmdExecute",          "atomCmdExecute", out.rvaAtomCmdExecute);
    pullDataRef("commandQueryEventGlobal", "atomCmdQuery",   out.rvaAtomCmdQuery);

    out.rvaVtPWBooth                = profile.Vtable("PWBooth");
    out.rvaVtPWScrollView           = profile.Vtable("PWScrollView");
    out.rvaVtPWUXViewAdaptor        = profile.Vtable("PWUXViewAdaptor");
    out.rvaVtUXRootView             = profile.Vtable("UXRootView");
    out.rvaVtUXRootViewOwnerAdaptor = profile.Vtable("UXRootViewOwnerAdaptor");
    out.rvaVtUXScrollView           = profile.Vtable("UXScrollView");

    if (!out.rvaBoothOnMenuButtonEvent || !out.rvaPwsvRelayoutScrollbars || !out.rvaPwsvGetBarFlags ||
        !out.rvaPwsvOnDraw || !out.rvaPwsvDtor || !out.rvaUxsvUpdateBarVisibility ||
        !out.rvaUxsvMeasure || !out.rvaUxsvDtor || !out.rvaSendMinMaxEvent ||
        !out.rvaBoothUpdateMinMax || !out.rvaViewGetDpiMetric || !out.rvaViewGetScale ||
        !out.rvaPwRationalCtor || !out.rvaGetScrollbarWidth || !out.rvaPwsvUpdatePageSize ||
        !out.rvaPwsvSyncContent || !out.rvaViewInvalidate || !out.rvaUxViewSetVisible ||
        !out.rvaUxViewInvalidateLayout || !out.rvaMenuMakeItem || !out.rvaMenuMakeSeparator ||
        !out.rvaMenuAddItem || !out.rvaMenuGetCount || !out.rvaMenuGetItem ||
        !out.rvaMenuItemGetCmdId || !out.rvaMenuQParamCtor || !out.rvaMenuQParamDtor ||
        !out.rvaMenuQParamUnpack || !out.rvaMenuQParamGetMenu || !out.rvaGetAtomId ||
        !out.rvaEventGetType || !out.rvaIsCommandEvent || !out.rvaCmdUnpackParam ||
        !out.rvaCmdDtorParam || !out.rvaCmdPackParam || !out.rvaCmdSetEnabled ||
        !out.rvaCmdSetChecked || !out.rvaRegisterCommand || !out.rvaPwStringInit ||
        !out.rvaPwStringResize || !out.rvaPwStringDestroy || !out.rvaAtomQueryMenu ||
        !out.rvaAtomCmdExecute || !out.rvaAtomCmdQuery || !out.rvaVtPWBooth ||
        !out.rvaVtPWScrollView || !out.rvaVtPWUXViewAdaptor || !out.rvaVtUXRootView ||
        !out.rvaVtUXRootViewOwnerAdaptor || !out.rvaVtUXScrollView) {
        return false;
    }

    out.offPwsvBarFlags      = static_cast<uint16_t>(profile.Offset("PWScrollView.barFlags", 0x280));
    out.offPwStringHeapPtr   = static_cast<uint16_t>(profile.Offset("PWString.heapPtr", 0x08));
    out.offPwStringLen       = static_cast<uint16_t>(profile.Offset("PWString.len", 0x18));
    out.offPwStringInlineBuf = static_cast<uint16_t>(profile.Offset("PWString.inlineBuf", 0x20));
    auto optConst16 = [&](const char* key, uint16_t& dst) {
        if (auto it = mod->intConstants.find(key); it != mod->intConstants.end() && it->second > 0 && it->second <= 0xFFFF) {
            dst = static_cast<uint16_t>(it->second);
        }
    };
    optConst16("offUxViewVisible", out.offUxViewVisible);
    optConst16("offUxRootOwnerPx", out.offUxRootOwnerPx);
    optConst16("offUxRootOwnerPn", out.offUxRootOwnerPn);
    optConst16("offUxsvVbar",      out.offUxsvVbar);
    optConst16("offUxsvHbar",      out.offUxsvHbar);
    optConst16("offUxsvAxis",      out.offUxsvAxis);
    optConst16("offUxsvShowBar",   out.offUxsvShowBar);

    auto needHookGuard = [&](uint32_t rva, GuardSpec& dst) -> bool {
        const auto* g = FindGuardForRva(*mod, rva);
        if (!g || g->len < 12) return false;
        dst = *g;
        return true;
    };
    if (!needHookGuard(out.rvaBoothOnMenuButtonEvent, out.guardBoothOnMenuButtonEvent) ||
        !needHookGuard(out.rvaPwsvRelayoutScrollbars, out.guardPwsvRelayoutScrollbars) ||
        !needHookGuard(out.rvaPwsvGetBarFlags, out.guardPwsvGetBarFlags) ||
        !needHookGuard(out.rvaPwsvOnDraw, out.guardPwsvOnDraw) ||
        !needHookGuard(out.rvaPwsvDtor, out.guardPwsvDtor) ||
        !needHookGuard(out.rvaUxsvUpdateBarVisibility, out.guardUxsvUpdateBarVisibility) ||
        !needHookGuard(out.rvaUxsvMeasure, out.guardUxsvMeasure) ||
        !needHookGuard(out.rvaUxsvDtor, out.guardUxsvDtor) ||
        !needHookGuard(out.rvaSendMinMaxEvent, out.guardSendMinMaxEvent)) {
        return false;
    }

    for (const auto& g : mod->guards) {
        if (g.rva != out.rvaBoothOnMenuButtonEvent &&
            g.rva != out.rvaPwsvRelayoutScrollbars &&
            g.rva != out.rvaPwsvGetBarFlags &&
            g.rva != out.rvaPwsvOnDraw &&
            g.rva != out.rvaPwsvDtor &&
            g.rva != out.rvaUxsvUpdateBarVisibility &&
            g.rva != out.rvaUxsvMeasure &&
            g.rva != out.rvaUxsvDtor &&
            g.rva != out.rvaSendMinMaxEvent) {
            out.helperGuards.push_back(g);
        }
    }
    out.present = true;
    return true;
}

// ============================================================================
// Batch 2B: channelB.canvasFlip
// ============================================================================
struct CanvasFlipBinding {
    bool     present = false;
    // 10 hook targets
    uint32_t rvaSetReverseHorz = 0;
    uint32_t rvaSetReverseVert = 0;
    uint32_t rvaGetViewportCenterCanvas = 0;
    uint32_t rvaOnWholeCanvasTransformed = 0;
    uint32_t rvaApplyViewInfo = 0;
    uint32_t rvaPreTranslateKeyMsg = 0;
    uint32_t rvaCanvasViewSetTransform = 0;
    uint32_t rvaCanvasViewDtor = 0;
    uint32_t rvaMipmapInvalidateRect = 0;
    uint32_t rvaCacheEnsureRect = 0;

    // 17 auxiliary helpers
    uint32_t rvaPwViewGetRect = 0;
    uint32_t rvaGetCanvasObj = 0;
    uint32_t rvaGetCanvasWidth = 0;
    uint32_t rvaGetCanvasHeight = 0;
    uint32_t rvaCanvasPosToWindowPos = 0;
    uint32_t rvaDocGetViewContainer = 0;
    uint32_t rvaViewLookupByProp = 0;
    uint32_t rvaViewGetCanvasView = 0;
    uint32_t rvaGetPropId = 0;
    uint32_t rvaSetIntProp = 0;
    uint32_t rvaPwViewToShared = 0;
    uint32_t rvaSetScrollOffset = 0;
    uint32_t rvaWindowPosToCanvasPos = 0;
    uint32_t rvaViewConvertRectToScreen = 0;
    uint32_t rvaViewConvertPtFromScreen = 0;
    uint32_t rvaViewGetWindow = 0;
    uint32_t rvaViewGetDpiScale = 0;

    // 3 property descriptor globals (DataRefs)
    uint32_t rvaPropMainView = 0;
    uint32_t rvaPropSecView = 0;
    uint32_t rvaPropResetScroll = 0;

    // Offsets
    uint16_t offCanvasViewScroll = 0xf8;
    uint16_t offCanvasViewDisplayOpt = 0x108;
    uint16_t offPwWindowOsWin = 0x20;
    uint16_t offPwOsWindowHwnd = 0xd0;

    // 10 hook guards + auxiliary & DataRef guards
    GuardSpec guardSetReverseHorz{};
    GuardSpec guardSetReverseVert{};
    GuardSpec guardGetViewportCenterCanvas{};
    GuardSpec guardOnWholeCanvasTransformed{};
    GuardSpec guardApplyViewInfo{};
    GuardSpec guardPreTranslateKeyMsg{};
    GuardSpec guardCanvasViewSetTransform{};
    GuardSpec guardCanvasViewDtor{};
    GuardSpec guardMipmapInvalidateRect{};
    GuardSpec guardCacheEnsureRect{};
    std::vector<GuardSpec> helperGuards;
    std::vector<GuardSpec> dataRefGuards;
};

inline bool ExtractCanvasFlipBinding(
    const HostProfileV2& profile,
    CanvasFlipBinding& out)
{
    out = CanvasFlipBinding{};
    const auto* mod = profile.Module("channelB.canvasFlip");
    if (!mod || !mod->verified) return false;

    out.rvaSetReverseHorz           = mod->Rva("setReverseHorz");
    out.rvaSetReverseVert           = mod->Rva("setReverseVert");
    out.rvaGetViewportCenterCanvas  = mod->Rva("getViewportCenterCanvas");
    out.rvaOnWholeCanvasTransformed = mod->Rva("onWholeCanvasTransformed");
    out.rvaApplyViewInfo            = mod->Rva("applyViewInfo");
    out.rvaPreTranslateKeyMsg       = mod->Rva("preTranslateKeyMsg");
    out.rvaCanvasViewSetTransform   = mod->Rva("canvasViewSetTransform");
    out.rvaCanvasViewDtor           = mod->Rva("canvasViewDtor");
    out.rvaMipmapInvalidateRect     = mod->Rva("mipmapInvalidateRect");
    out.rvaCacheEnsureRect          = mod->Rva("cacheEnsureRect");

    out.rvaPwViewGetRect            = mod->Rva("pwViewGetRect");
    out.rvaGetCanvasObj             = mod->Rva("getCanvasObj");
    out.rvaGetCanvasWidth           = mod->Rva("getCanvasWidth");
    out.rvaGetCanvasHeight          = mod->Rva("getCanvasHeight");
    out.rvaCanvasPosToWindowPos     = mod->Rva("canvasPosToWindowPos");
    out.rvaDocGetViewContainer      = mod->Rva("docGetViewContainer");
    out.rvaViewLookupByProp         = mod->Rva("viewLookupByProp");
    out.rvaViewGetCanvasView        = mod->Rva("viewGetCanvasView");
    out.rvaGetPropId                = mod->Rva("getPropId");
    out.rvaSetIntProp               = mod->Rva("setIntProp");
    out.rvaPwViewToShared           = mod->Rva("pwViewToShared");
    out.rvaSetScrollOffset          = mod->Rva("setScrollOffset");
    out.rvaWindowPosToCanvasPos     = mod->Rva("windowPosToCanvasPos");
    out.rvaViewConvertRectToScreen  = mod->Rva("viewConvertRectToScreen");
    out.rvaViewConvertPtFromScreen  = mod->Rva("viewConvertPtFromScreen");
    out.rvaViewGetWindow            = mod->Rva("viewGetWindow");
    out.rvaViewGetDpiScale          = mod->Rva("viewGetDpiScale");

    auto pullDataRef = [&](const char* drName, uint32_t& dst) {
        if (const auto* dr = profile.DataRef(drName)) {
            dst = dr->dataRva;
            if (dr->guard.len > 0) out.dataRefGuards.push_back(dr->guard);
        }
        if (!dst) dst = mod->Rva(drName);
    };
    pullDataRef("propMainView",    out.rvaPropMainView);
    pullDataRef("propSecView",     out.rvaPropSecView);
    pullDataRef("propResetScroll", out.rvaPropResetScroll);

    if (!out.rvaSetReverseHorz || !out.rvaSetReverseVert || !out.rvaGetViewportCenterCanvas ||
        !out.rvaOnWholeCanvasTransformed || !out.rvaApplyViewInfo || !out.rvaPreTranslateKeyMsg ||
        !out.rvaCanvasViewSetTransform || !out.rvaCanvasViewDtor || !out.rvaMipmapInvalidateRect ||
        !out.rvaCacheEnsureRect || !out.rvaPwViewGetRect || !out.rvaGetCanvasObj ||
        !out.rvaGetCanvasWidth || !out.rvaGetCanvasHeight || !out.rvaCanvasPosToWindowPos ||
        !out.rvaDocGetViewContainer || !out.rvaViewLookupByProp || !out.rvaViewGetCanvasView ||
        !out.rvaGetPropId || !out.rvaSetIntProp || !out.rvaPwViewToShared ||
        !out.rvaSetScrollOffset || !out.rvaWindowPosToCanvasPos || !out.rvaViewConvertRectToScreen ||
        !out.rvaViewConvertPtFromScreen || !out.rvaViewGetWindow || !out.rvaViewGetDpiScale ||
        !out.rvaPropMainView || !out.rvaPropSecView || !out.rvaPropResetScroll) {
        return false;
    }

    out.offCanvasViewScroll     = static_cast<uint16_t>(profile.Offset("PWCanvasView.scroll", 0xf8));
    out.offCanvasViewDisplayOpt = static_cast<uint16_t>(profile.Offset("PWCanvasView.displayHash", 0x108));
    out.offPwWindowOsWin        = static_cast<uint16_t>(profile.Offset("PWWindow.osWin", 0x20));
    out.offPwOsWindowHwnd       = static_cast<uint16_t>(profile.Offset("PWOSWindow.hwnd", 0xd0));

    auto needHookGuard = [&](uint32_t rva, GuardSpec& dst) -> bool {
        const auto* g = FindGuardForRva(*mod, rva);
        if (!g || g->len < 12) return false;
        dst = *g;
        return true;
    };
    if (!needHookGuard(out.rvaSetReverseHorz, out.guardSetReverseHorz) ||
        !needHookGuard(out.rvaSetReverseVert, out.guardSetReverseVert) ||
        !needHookGuard(out.rvaGetViewportCenterCanvas, out.guardGetViewportCenterCanvas) ||
        !needHookGuard(out.rvaOnWholeCanvasTransformed, out.guardOnWholeCanvasTransformed) ||
        !needHookGuard(out.rvaApplyViewInfo, out.guardApplyViewInfo) ||
        !needHookGuard(out.rvaPreTranslateKeyMsg, out.guardPreTranslateKeyMsg) ||
        !needHookGuard(out.rvaCanvasViewSetTransform, out.guardCanvasViewSetTransform) ||
        !needHookGuard(out.rvaCanvasViewDtor, out.guardCanvasViewDtor) ||
        !needHookGuard(out.rvaMipmapInvalidateRect, out.guardMipmapInvalidateRect) ||
        !needHookGuard(out.rvaCacheEnsureRect, out.guardCacheEnsureRect)) {
        return false;
    }

    for (const auto& g : mod->guards) {
        if (g.rva != out.rvaSetReverseHorz &&
            g.rva != out.rvaSetReverseVert &&
            g.rva != out.rvaGetViewportCenterCanvas &&
            g.rva != out.rvaOnWholeCanvasTransformed &&
            g.rva != out.rvaApplyViewInfo &&
            g.rva != out.rvaPreTranslateKeyMsg &&
            g.rva != out.rvaCanvasViewSetTransform &&
            g.rva != out.rvaCanvasViewDtor &&
            g.rva != out.rvaMipmapInvalidateRect &&
            g.rva != out.rvaCacheEnsureRect) {
            out.helperGuards.push_back(g);
        }
    }
    out.present = true;
    return true;
}

// ============================================================================
// Batch 2C: channelB.mixPalette
// ============================================================================
struct MixPaletteBinding {
    bool     present = false;
    // 2 hook targets
    uint32_t rvaCtrlCreate = 0;
    uint32_t rvaCtrlDtor = 0;

    // 24 auxiliary helpers
    uint32_t rvaGetAtomId = 0;
    uint32_t rvaCmdBlock1 = 0;
    uint32_t rvaCmdBlock2 = 0;
    uint32_t rvaCtrlLockModel = 0;
    uint32_t rvaModelGetDoc = 0;
    uint32_t rvaModelCanUndo = 0;
    uint32_t rvaModelUndo = 0;
    uint32_t rvaModelCanRedo = 0;
    uint32_t rvaModelRedo = 0;
    uint32_t rvaModelCanClear = 0;
    uint32_t rvaModelClear = 0;
    uint32_t rvaDocCanFill = 0;
    uint32_t rvaDocFill = 0;
    uint32_t rvaViewCanZoomIn = 0;
    uint32_t rvaViewZoomIn = 0;
    uint32_t rvaViewCanZoomOut = 0;
    uint32_t rvaViewZoomOut = 0;
    uint32_t rvaViewCanDefaultSize = 0;
    uint32_t rvaViewDefaultSize = 0;
    uint32_t rvaPwViewIsVisible = 0;
    uint32_t rvaPwViewGetRect = 0;
    uint32_t rvaPwViewConvertPtFromSc = 0;
    uint32_t rvaPwViewConvertRectToSc = 0;
    uint32_t rvaPwViewGetWindow = 0;

    // 13 DataRefs (singleton global + 12 command atoms)
    uint32_t rvaMainMixCtrlGlobal = 0;
    uint32_t rvaAtomUndo = 0;
    uint32_t rvaAtomRedo = 0;
    uint32_t rvaAtomClear = 0;
    uint32_t rvaAtomEditPaint = 0;
    uint32_t rvaAtomViewZoomIn = 0;
    uint32_t rvaAtomViewZoomIn2 = 0;
    uint32_t rvaAtomViewZoomOut = 0;
    uint32_t rvaAtomViewZoomOut2 = 0;
    uint32_t rvaAtomViewReset = 0;
    uint32_t rvaAtomViewWholeSize = 0;
    uint32_t rvaAtomViewPixelSize = 0;
    uint32_t rvaAtomViewFitting = 0;

    // Offsets
    uint16_t offMixModelDocPx = 0xd8;
    uint16_t offPwWindowOsWin = 0x20;
    uint16_t offPwOsWindowHwnd = 0xd0;

    GuardSpec guardCtrlCreate{};
    GuardSpec guardCtrlDtor{};
    std::vector<GuardSpec> helperGuards;
    std::vector<GuardSpec> dataRefGuards;
};

inline bool ExtractMixPaletteBinding(
    const HostProfileV2& profile,
    MixPaletteBinding& out)
{
    out = MixPaletteBinding{};
    const auto* mod = profile.Module("channelB.mixPalette");
    if (!mod || !mod->verified) return false;

    out.rvaCtrlCreate            = mod->Rva("ctrlCreate");
    out.rvaCtrlDtor              = mod->Rva("ctrlDtor");
    out.rvaGetAtomId             = mod->Rva("getAtomId");
    out.rvaCmdBlock1             = mod->Rva("cmdBlock1");
    out.rvaCmdBlock2             = mod->Rva("cmdBlock2");
    out.rvaCtrlLockModel         = mod->Rva("ctrlLockModel");
    out.rvaModelGetDoc           = mod->Rva("modelGetDoc");
    out.rvaModelCanUndo          = mod->Rva("modelCanUndo");
    out.rvaModelUndo             = mod->Rva("modelUndo");
    out.rvaModelCanRedo          = mod->Rva("modelCanRedo");
    out.rvaModelRedo             = mod->Rva("modelRedo");
    out.rvaModelCanClear         = mod->Rva("modelCanClear");
    out.rvaModelClear            = mod->Rva("modelClear");
    out.rvaDocCanFill            = mod->Rva("docCanFill");
    out.rvaDocFill               = mod->Rva("docFill");
    out.rvaViewCanZoomIn         = mod->Rva("viewCanZoomIn");
    out.rvaViewZoomIn            = mod->Rva("viewZoomIn");
    out.rvaViewCanZoomOut        = mod->Rva("viewCanZoomOut");
    out.rvaViewZoomOut           = mod->Rva("viewZoomOut");
    out.rvaViewCanDefaultSize    = mod->Rva("viewCanDefaultSize");
    out.rvaViewDefaultSize       = mod->Rva("viewDefaultSize");
    out.rvaPwViewIsVisible       = mod->Rva("pwViewIsVisible");
    out.rvaPwViewGetRect         = mod->Rva("pwViewGetRect");
    out.rvaPwViewConvertPtFromSc = mod->Rva("pwViewConvertPtFromSc");
    out.rvaPwViewConvertRectToSc = mod->Rva("pwViewConvertRectToSc");
    out.rvaPwViewGetWindow       = mod->Rva("pwViewGetWindow");

    auto pullDataRef = [&](const char* drName, uint32_t& dst) {
        if (const auto* dr = profile.DataRef(drName)) {
            dst = dr->dataRva;
            if (dr->guard.len > 0) out.dataRefGuards.push_back(dr->guard);
        }
        if (!dst) dst = mod->Rva(drName);
    };
    pullDataRef("mainMixCtrlGlobal", out.rvaMainMixCtrlGlobal);
    pullDataRef("atomUndo",          out.rvaAtomUndo);
    pullDataRef("atomRedo",          out.rvaAtomRedo);
    pullDataRef("atomClear",         out.rvaAtomClear);
    pullDataRef("atomEditPaint",     out.rvaAtomEditPaint);
    pullDataRef("atomViewZoomIn",    out.rvaAtomViewZoomIn);
    pullDataRef("atomViewZoomIn2",   out.rvaAtomViewZoomIn2);
    pullDataRef("atomViewZoomOut",   out.rvaAtomViewZoomOut);
    pullDataRef("atomViewZoomOut2",  out.rvaAtomViewZoomOut2);
    pullDataRef("atomViewReset",     out.rvaAtomViewReset);
    pullDataRef("atomViewWholeSize", out.rvaAtomViewWholeSize);
    pullDataRef("atomViewPixelSize", out.rvaAtomViewPixelSize);
    pullDataRef("atomViewFitting",   out.rvaAtomViewFitting);

    if (!out.rvaCtrlCreate || !out.rvaCtrlDtor || !out.rvaGetAtomId ||
        !out.rvaCmdBlock1 || !out.rvaCmdBlock2 || !out.rvaCtrlLockModel ||
        !out.rvaModelGetDoc || !out.rvaModelCanUndo || !out.rvaModelUndo ||
        !out.rvaModelCanRedo || !out.rvaModelRedo || !out.rvaModelCanClear ||
        !out.rvaModelClear || !out.rvaDocCanFill || !out.rvaDocFill ||
        !out.rvaViewCanZoomIn || !out.rvaViewZoomIn || !out.rvaViewCanZoomOut ||
        !out.rvaViewZoomOut || !out.rvaViewCanDefaultSize || !out.rvaViewDefaultSize ||
        !out.rvaPwViewIsVisible || !out.rvaPwViewGetRect || !out.rvaPwViewConvertPtFromSc ||
        !out.rvaPwViewConvertRectToSc || !out.rvaPwViewGetWindow ||
        !out.rvaMainMixCtrlGlobal || !out.rvaAtomUndo || !out.rvaAtomRedo ||
        !out.rvaAtomClear || !out.rvaAtomEditPaint || !out.rvaAtomViewZoomIn ||
        !out.rvaAtomViewZoomIn2 || !out.rvaAtomViewZoomOut || !out.rvaAtomViewZoomOut2 ||
        !out.rvaAtomViewReset || !out.rvaAtomViewWholeSize || !out.rvaAtomViewPixelSize ||
        !out.rvaAtomViewFitting) {
        return false;
    }

    out.offMixModelDocPx  = static_cast<uint16_t>(profile.Offset("PWMixModel.docPx", 0xd8));
    out.offPwWindowOsWin  = static_cast<uint16_t>(profile.Offset("PWWindow.osWin", 0x20));
    out.offPwOsWindowHwnd = static_cast<uint16_t>(profile.Offset("PWOSWindow.hwnd", 0xd0));

    const auto* gCreate = FindGuardForRva(*mod, out.rvaCtrlCreate);
    const auto* gDtor   = FindGuardForRva(*mod, out.rvaCtrlDtor);
    if (!gCreate || gCreate->len < 12 || !gDtor || gDtor->len < 12) return false;
    out.guardCtrlCreate = *gCreate;
    out.guardCtrlDtor   = *gDtor;

    for (const auto& g : mod->guards) {
        if (g.rva != out.rvaCtrlCreate && g.rva != out.rvaCtrlDtor) {
            out.helperGuards.push_back(g);
        }
    }
    out.present = true;
    return true;
}

// ============================================================================
// Batch 2D: channelB.nativePrefHost + nativePrefPopup + nativePrefEditBox
// ============================================================================
struct NativePrefBinding {
    bool     present = false;
    // Required shell (channelB.nativePrefHost)
    uint32_t rvaReleaseControl = 0;
    uint32_t rvaStringCtor = 0;
    uint32_t rvaStringDtor = 0;
    uint32_t rvaStringResize = 0;
    uint32_t rvaGetPrefResource = 0;
    uint32_t rvaViewFactory = 0;
    uint32_t rvaWindowCreate = 0;
    uint32_t rvaWindowSetContentView = 0;
    uint32_t rvaViewFindChild = 0;
    uint32_t rvaViewGetRect = 0;
    uint32_t rvaViewConvertRectToWindow = 0;
    uint32_t rvaViewSetVisible = 0;
    uint32_t rvaViewSetEnabled = 0;
    uint32_t rvaWindowSetTitle = 0;
    uint32_t rvaWindowCenter = 0;
    uint32_t rvaWindowShow = 0;
    uint32_t rvaWindowRunModal = 0;
    uint32_t rvaWindowClose = 0;
    uint32_t rvaOsWindowRunModal = 0;
    uint32_t rvaGetPropId = 0;
    uint32_t rvaOkPropGlobal = 0;
    uint32_t rvaListBoxSetItems = 0;
    uint32_t rvaListBoxSetSelected = 0;
    uint32_t rvaListBoxConfigure = 0;
    uint32_t rvaListBoxGetSelected = 0;

    uint32_t prefDialogResId = 0x00be0001u;
    uint32_t prefPopupBtnResId = 0x00be0003u;
    uint16_t offPwWindowOsWin = 0x20;
    uint16_t offPwOsWindowHwnd = 0xd0;
    uint16_t offPwStringHeapPtr = 0x08;
    uint16_t offPwStringLen = 0x18;
    uint16_t offPwStringInlineBuf = 0x20;

    bool      hasGuardOkPropGlobal = false;
    GuardSpec guardOkPropGlobal{};
    std::vector<GuardSpec> shellGuards;

    // Optional native PWPopupButton overlay (channelB.nativePrefPopup)
    bool     hasPopup = false;
    uint32_t rvaViewRemoveFromSuperView = 0;
    uint32_t rvaViewAddSubView = 0;
    uint32_t rvaPopupButtonSetRect = 0;
    uint32_t rvaPopupButtonSetItems = 0;
    uint32_t rvaPopupButtonSetSelected = 0;
    uint32_t rvaPopupButtonGetSelected = 0;
    uint32_t rvaVtPopupButton = 0;
    std::vector<GuardSpec> popupGuards;

    // Optional native PWEditBox overlay (channelB.nativePrefEditBox)
    bool     hasEditBox = false;
    uint32_t rvaEditViewAddSubView = 0;
    uint32_t rvaViewSetRect = 0;
    uint32_t rvaViewInvalidate = 0;
    uint32_t rvaEditBoxCreate = 0;
    uint32_t rvaEditBoxSetText = 0;
    uint32_t rvaEditBoxGetLiveText = 0;
    uint32_t rvaEditBoxSetLiveText = 0;
    uint32_t rvaEditBoxSetMaxLen = 0;
    uint32_t rvaVtEditBox = 0;
    std::vector<GuardSpec> editGuards;
};

inline bool ExtractNativePrefBinding(
    const HostProfileV2& profile,
    NativePrefBinding& out)
{
    out = NativePrefBinding{};
    const auto* mod = profile.Module("channelB.nativePrefHost");
    if (!mod || !mod->verified) return false;

    out.rvaReleaseControl          = mod->Rva("releaseControl");
    out.rvaStringCtor              = mod->Rva("stringCtor");
    out.rvaStringDtor              = mod->Rva("stringDtor");
    out.rvaStringResize            = mod->Rva("stringResize");
    out.rvaGetPrefResource         = mod->Rva("getPrefResource");
    out.rvaViewFactory             = mod->Rva("viewFactory");
    out.rvaWindowCreate            = mod->Rva("windowCreate");
    out.rvaWindowSetContentView    = mod->Rva("windowSetContentView");
    out.rvaViewFindChild           = mod->Rva("viewFindChild");
    out.rvaViewGetRect             = mod->Rva("viewGetRect");
    out.rvaViewConvertRectToWindow = mod->Rva("viewConvertRectToWindow");
    out.rvaViewSetVisible          = mod->Rva("viewSetVisible");
    out.rvaViewSetEnabled          = mod->Rva("viewSetEnabled");
    out.rvaWindowSetTitle          = mod->Rva("windowSetTitle");
    out.rvaWindowCenter            = mod->Rva("windowCenter");
    out.rvaWindowShow              = mod->Rva("windowShow");
    out.rvaWindowRunModal          = mod->Rva("windowRunModal");
    out.rvaWindowClose             = mod->Rva("windowClose");
    out.rvaOsWindowRunModal        = mod->Rva("osWindowRunModal");
    out.rvaGetPropId               = mod->Rva("getPropId");
    out.rvaListBoxSetItems         = mod->Rva("listBoxSetItems");
    out.rvaListBoxSetSelected      = mod->Rva("listBoxSetSelected");
    out.rvaListBoxConfigure        = mod->Rva("listBoxConfigure");
    out.rvaListBoxGetSelected      = mod->Rva("listBoxGetSelected");

    if (const auto* dr = profile.DataRef("prefOkPropGlobal")) {
        out.rvaOkPropGlobal = dr->dataRva;
        if (dr->guard.len > 0) {
            out.hasGuardOkPropGlobal = true;
            out.guardOkPropGlobal = dr->guard;
        }
    }
    if (!out.rvaOkPropGlobal) out.rvaOkPropGlobal = mod->Rva("okPropGlobal");

    if (!out.rvaReleaseControl || !out.rvaStringCtor || !out.rvaStringDtor || !out.rvaStringResize ||
        !out.rvaGetPrefResource || !out.rvaViewFactory || !out.rvaWindowCreate ||
        !out.rvaWindowSetContentView || !out.rvaViewFindChild || !out.rvaViewGetRect ||
        !out.rvaViewConvertRectToWindow || !out.rvaViewSetVisible || !out.rvaViewSetEnabled ||
        !out.rvaWindowSetTitle || !out.rvaWindowCenter || !out.rvaWindowShow ||
        !out.rvaWindowRunModal || !out.rvaWindowClose || !out.rvaOsWindowRunModal ||
        !out.rvaGetPropId || !out.rvaOkPropGlobal || !out.rvaListBoxSetItems ||
        !out.rvaListBoxSetSelected || !out.rvaListBoxConfigure || !out.rvaListBoxGetSelected) {
        return false;
    }

    out.prefDialogResId      = static_cast<uint32_t>(profile.Resource("prefDialogResId", 0x00be0001u));
    out.prefPopupBtnResId    = static_cast<uint32_t>(profile.Resource("prefPopupBtnResId", out.prefDialogResId + 2u));
    out.offPwWindowOsWin     = static_cast<uint16_t>(profile.Offset("PWWindow.osWin", 0x20));
    out.offPwOsWindowHwnd    = static_cast<uint16_t>(profile.Offset("PWOSWindow.hwnd", 0xd0));
    out.offPwStringHeapPtr   = static_cast<uint16_t>(profile.Offset("PWString.heapPtr", 0x08));
    out.offPwStringLen       = static_cast<uint16_t>(profile.Offset("PWString.len", 0x18));
    out.offPwStringInlineBuf = static_cast<uint16_t>(profile.Offset("PWString.inlineBuf", 0x20));
    out.shellGuards = mod->guards;

    if (const auto* pop = profile.Module("channelB.nativePrefPopup"); pop && pop->verified) {
        const uint32_t rRem = pop->Rva("viewRemoveFromSuperView");
        const uint32_t rAdd = pop->Rva("viewAddSubView");
        const uint32_t rRct = pop->Rva("popupButtonSetRect");
        const uint32_t rItm = pop->Rva("popupButtonSetItems");
        const uint32_t rSet = pop->Rva("popupButtonSetSelected");
        const uint32_t rGet = pop->Rva("popupButtonGetSelected");
        const uint32_t rVt  = profile.Vtable("PWPopupButton");
        if (rRem && rAdd && rRct && rItm && rSet && rGet && rVt) {
            out.hasPopup = true;
            out.rvaViewRemoveFromSuperView = rRem;
            out.rvaViewAddSubView          = rAdd;
            out.rvaPopupButtonSetRect      = rRct;
            out.rvaPopupButtonSetItems     = rItm;
            out.rvaPopupButtonSetSelected  = rSet;
            out.rvaPopupButtonGetSelected  = rGet;
            out.rvaVtPopupButton           = rVt;
            out.popupGuards = pop->guards;
        }
    }

    if (const auto* ed = profile.Module("channelB.nativePrefEditBox"); ed && ed->verified) {
        const uint32_t rAdd = ed->Rva("viewAddSubView");
        const uint32_t rRct = ed->Rva("viewSetRect");
        const uint32_t rInv = ed->Rva("viewInvalidate");
        const uint32_t rCrt = ed->Rva("editBoxCreate");
        const uint32_t rSet = ed->Rva("editBoxSetText");
        const uint32_t rGL  = ed->Rva("editBoxGetLiveText");
        const uint32_t rSL  = ed->Rva("editBoxSetLiveText");
        const uint32_t rMax = ed->Rva("editBoxSetMaxLen");
        const uint32_t rVt  = profile.Vtable("PWEditBox");
        if (rAdd && rRct && rInv && rCrt && rSet && rGL && rSL && rMax && rVt) {
            out.hasEditBox = true;
            out.rvaEditViewAddSubView = rAdd;
            out.rvaViewSetRect        = rRct;
            out.rvaViewInvalidate     = rInv;
            out.rvaEditBoxCreate      = rCrt;
            out.rvaEditBoxSetText     = rSet;
            out.rvaEditBoxGetLiveText = rGL;
            out.rvaEditBoxSetLiveText = rSL;
            out.rvaEditBoxSetMaxLen   = rMax;
            out.rvaVtEditBox          = rVt;
            out.editGuards = ed->guards;
        }
    }

    out.present = true;
    return true;
}

// ============================================================================
// Batch 2E: channelB.nativeAboutHost
// ============================================================================
struct NativeAboutBinding {
    bool     present = false;
    uint32_t rvaReleaseControl = 0;
    uint32_t rvaStringCtor = 0;
    uint32_t rvaStringDtor = 0;
    uint32_t rvaStringResize = 0;
    uint32_t rvaResourceCtor = 0;
    uint32_t rvaWindowFactory = 0;
    uint32_t rvaWindowFindChild = 0;
    uint32_t rvaStaticText = 0;
    uint32_t rvaFontSize = 0;
    uint32_t rvaEditable = 0;
    uint32_t rvaScrollText = 0;
    uint32_t rvaViewSetVisible = 0;
    uint32_t rvaViewSetEnabled = 0;
    uint32_t rvaWindowSetTitle = 0;
    uint32_t rvaWindowCenter = 0;
    uint32_t rvaWindowShow = 0;
    uint32_t rvaWindowRunModal = 0;
    uint32_t rvaWindowClose = 0;
    uint32_t aboutDialogResId = 0x000c0001u;
    std::string hostDisplayName;
    std::vector<GuardSpec> guards;
};

inline bool ExtractNativeAboutBinding(
    const HostProfileV2& profile,
    NativeAboutBinding& out)
{
    out = NativeAboutBinding{};
    const auto* mod = profile.Module("channelB.nativeAboutHost");
    if (!mod || !mod->verified) return false;

    out.rvaReleaseControl  = mod->Rva("releaseControl");
    out.rvaStringCtor      = mod->Rva("stringCtor");
    out.rvaStringDtor      = mod->Rva("stringDtor");
    out.rvaStringResize    = mod->Rva("stringResize");
    out.rvaResourceCtor    = mod->Rva("resourceCtor");
    out.rvaWindowFactory   = mod->Rva("windowFactory");
    out.rvaWindowFindChild = mod->Rva("windowFindChild");
    out.rvaStaticText      = mod->Rva("staticText");
    out.rvaFontSize        = mod->Rva("fontSize");
    out.rvaEditable        = mod->Rva("editable");
    out.rvaScrollText      = mod->Rva("scrollText");
    out.rvaViewSetVisible  = mod->Rva("viewSetVisible");
    out.rvaViewSetEnabled  = mod->Rva("viewSetEnabled");
    out.rvaWindowSetTitle  = mod->Rva("windowSetTitle");
    out.rvaWindowCenter    = mod->Rva("windowCenter");
    out.rvaWindowShow      = mod->Rva("windowShow");
    out.rvaWindowRunModal  = mod->Rva("windowRunModal");
    out.rvaWindowClose     = mod->Rva("windowClose");

    if (!out.rvaReleaseControl || !out.rvaStringCtor || !out.rvaStringDtor || !out.rvaStringResize ||
        !out.rvaResourceCtor || !out.rvaWindowFactory || !out.rvaWindowFindChild ||
        !out.rvaStaticText || !out.rvaFontSize || !out.rvaEditable || !out.rvaScrollText ||
        !out.rvaViewSetVisible || !out.rvaViewSetEnabled || !out.rvaWindowSetTitle ||
        !out.rvaWindowCenter || !out.rvaWindowShow || !out.rvaWindowRunModal ||
        !out.rvaWindowClose) {
        return false;
    }

    out.aboutDialogResId = static_cast<uint32_t>(profile.Resource("aboutDialogResId", 0x000c0001u));
    out.hostDisplayName  = profile.host.displayName;
    out.guards           = mod->guards;
    out.present = true;
    return true;
}

// ============================================================================
// Batch 3: channelB.vhsv
// ============================================================================
struct VhsvBinding {
    bool     present = false;

    // 19 data globals
    uint32_t rvaColorSingleton = 0;
    uint32_t rvaColorDialogSingleton = 0;
    uint32_t rvaAtomMouseEnter = 0;
    uint32_t rvaAtomMouseMove = 0;
    uint32_t rvaAtomMouseLeave = 0;
    uint32_t rvaAtomMouseDown = 0;
    uint32_t rvaAtomMouseDblClick = 0;
    uint32_t rvaAtomMouseUp = 0;
    uint32_t rvaAtomPenDown = 0;
    uint32_t rvaAtomPenMove = 0;
    uint32_t rvaAtomPenUp = 0;
    uint32_t rvaAtomFocusGain = 0;
    uint32_t rvaAtomFocusLoss = 0;
    uint32_t colorEventKeys[6]{};

    // 3 .rdata row config tables & 4 dialog resource IDs
    uint32_t rowConfigTables[3]{};
    uint32_t dialogHsvEditIds[3] = {0x60019u, 0x6001eu, 0x60023u};
    uint32_t dialogSatLabelId = 0x6001cu;

    // 13 RTTI vtables & 9 vtable slot offsets
    uint32_t vtPWView = 0;
    uint32_t vtPWStaticText = 0;
    uint32_t vtPWEditBox = 0;
    uint32_t vtPWColorSaver = 0;
    uint32_t vtPWColorSelectionModel = 0;
    uint32_t vtPWColorSlider = 0;
    uint32_t vtPWSpinButton = 0;
    uint32_t vtPWColorSelectionView = 0;
    uint32_t vtPWColorSlidersView = 0;
    uint32_t vtPWColorSliderSet = 0;
    uint32_t vtPWColorPickerCtrl = 0;
    uint32_t vtPWColorPickerImpl = 0;
    uint32_t vtPWColorCircleView = 0;

    uint32_t slotPickerRender = 0xb0u;
    uint32_t slotPickerMouse = 0x180u;
    uint32_t slotPickerPen = 0x1f8u;
    uint32_t slotPickerMouseMove = 0x178u;
    uint32_t slotSliderDraw = 0x3c8u;
    uint32_t slotEditFocus = 0x1d0u;
    uint32_t slotEditMouse = 0x180u;
    uint32_t slotEditKey = 0x1c8u;
    uint32_t slotStaticPaint = 0x168u;

    // Struct offsets & ColorRecord layout size (CSP 5.x defaults; overridable for 4.x/UDM)
    uint32_t offSelectionViewModel = 0x2d8u;
    uint32_t offSelectionViewSliders = 0x348u;
    uint32_t offSlidersViewColor = 0x240u;
    uint32_t offSlidersViewVec = 0x280u;
    uint32_t offSlidersViewFlags = 0x298u;
    uint32_t offDialogHsv = 0x98u;
    uint32_t offDialogHls = 0xc8u;
    uint32_t offDialogLch = 0x128u;
    uint32_t offDialogMode = 0x19cu;
    uint32_t offDialogGuard = 0x1e8u;
    uint32_t offDialogRoot = 0x1f0u;
    uint32_t offColorSingletonMarker = 0x1e0u;
    uint32_t colorRecordSize = 0x60u;

    // 18 stack return PCs
    uint32_t mainDialogReturnPcs[4]{};
    uint32_t dialogCommitReturnPcs[10]{};
    uint32_t eyedropperReturnPcs[2]{};
    uint32_t ownWriteReturnPcs[2]{};

    // 23 redirect sites
    uint32_t wheelRedirects[4]{};
    uint32_t sliderRedirects[3]{};
    uint32_t decRedirects[16]{};

    // Runtime functions
    uint32_t fnGetAtomId = 0;
    uint32_t fnEventGetType = 0;
    uint32_t fnViewInvalidate = 0;
    uint32_t fnViewGetScale = 0;
    uint32_t fnViewGetDpiMetric = 0;
    uint32_t fnViewGetRect = 0;
    uint32_t fnViewFindChild = 0;
    uint32_t fnMeasureText = 0;
    uint32_t fnStaticSetText = 0;
    uint32_t fnPwStringInit = 0;
    uint32_t fnPwStringDestroy = 0;
    uint32_t fnPwStringResize = 0;
    uint32_t fnPwStringFromAscii = 0;
    uint32_t fnPwStringCopy = 0;
    uint32_t fnPwStringCharAt = 0;
    uint32_t fnPwRationalCtor = 0;
    uint32_t fnPwRationalAssign = 0;
    uint32_t fnPwRationalParse = 0;
    uint32_t fnEditBoxSetMaxLen = 0;
    uint32_t fnEditBoxSetText = 0;

    uint32_t fnReadColorG = 0;
    uint32_t fnReadColorC = 0;
    uint32_t fnReadColorD = 0;
    uint32_t fnColorEventConnect = 0;
    uint32_t fnClearConnections = 0;

    uint32_t fnWheelModeDispatch = 0;
    uint32_t fnWheelPaintRing = 0;
    uint32_t fnWheelPaintSquare = 0;
    uint32_t fnWheelPaintTriangle = 0;
    uint32_t fnWheelHitTest = 0;
    uint32_t fnWheelUpdateFromPoint = 0;
    uint32_t fnWheelOnDraw = 0;
    uint32_t fnWheelCalcMetrics = 0;
    uint32_t fnWheelCalcRadius = 0;
    uint32_t fnWheelCalcInnerRadius = 0;
    uint32_t fnColorModelSetHsv = 0;
    uint32_t fnColorModelApplyA = 0;
    uint32_t fnColorModelApplyB = 0;
    uint32_t fnColorModelGetRgb = 0;
    uint32_t fnColorModelNotify = 0;
    uint32_t fnColorModelSelectTarget = 0;
    uint32_t fnImageSurfaceCtor = 0;
    uint32_t fnImageSurfaceDtor = 0;
    uint32_t fnImageSurfaceDraw = 0;
    uint32_t fnImageSurfaceAlloc = 0;
    uint32_t fnImageSurfacePixels = 0;
    uint32_t fnColorCommit = 0;
    uint32_t fnThemeGetPalette = 0;
    uint32_t fnMouseEventUnpack = 0;
    uint32_t fnViewGetFlags = 0;
    uint32_t fnMouseEventPos = 0;
    uint32_t fnMouseEventDtor = 0;
    uint32_t fnPenEventUnpack = 0;
    uint32_t fnPenEventPos = 0;
    uint32_t fnPenEventDtor = 0;
    uint32_t fnViewSetTooltip = 0;
    uint32_t fnViewClearTooltip = 0;
    uint32_t fnSliderOnDraw = 0;
    uint32_t fnSliderPaintBar = 0;
    uint32_t fnSliderViewDraw = 0;
    uint32_t fnSliderHelper1 = 0;
    uint32_t fnSliderColorSync = 0;
    uint32_t fnSliderGetValue = 0;
    uint32_t fnSliderSetLayout = 0;

    uint32_t fnDecSliderGetRange = 0;
    uint32_t fnDecSliderSetRange = 0;
    uint32_t fnDecSliderSetFormat = 0;
    uint32_t fnDecSliderGetVal = 0;
    uint32_t fnDecSliderSetVal = 0;
    uint32_t fnDecSliderSetScale = 0;
    uint32_t fnDecSliderSetStep = 0;
    uint32_t fnDecSliderPaint = 0;
    uint32_t fnDecSliderOnChange = 0;
    uint32_t fnDecSliderSync = 0;
    uint32_t fnDecRowUpdate = 0;
    uint32_t fnDecRowSync = 0;
    uint32_t fnDecRowSetLabel = 0;
    uint32_t fnDecRowSetControl = 0;
    uint32_t fnDecDialogUpdate = 0;
    uint32_t fnDecDialogInit = 0;
    uint32_t fnDecDialogSync = 0;
    uint32_t fnDecDialogPaintH = 0;
    uint32_t fnDecDialogPaintS = 0;
    uint32_t fnDecDialogPaintV = 0;
    uint32_t fnDecDialogOnEdit = 0;
    uint32_t fnDecDialogColorSet = 0;
    uint32_t fnDecSpinGetText = 0;
    uint32_t fnDecSpinSetText = 0;
    uint32_t fnDecSpinSetRange = 0;
    uint32_t fnDecSpinFormat = 0;
    uint32_t fnDecEditFocusA = 0;
    uint32_t fnDecEditFocusB = 0;
    uint32_t fnDecEditFocusC = 0;
    uint32_t fnDecNumericPaintA = 0;
    uint32_t fnDecNumericPaintB = 0;
    uint32_t fnDecNumericPaintC = 0;
    uint32_t fnDecViewDispatch = 0;
    uint32_t fnDecStaticPaint = 0;
    uint32_t fnDecStaticGetFont = 0;
    uint32_t fnDecPainterInit = 0;
    uint32_t fnDecPainterDtor = 0;
    uint32_t fnDecPainterGetColor = 0;
    uint32_t fnDecColorInit = 0;
    uint32_t fnDecViewCheckFlag = 0;
    uint32_t fnSenderToShared = 0;
    uint32_t fnKeyEventIsKey = 0;
    uint32_t fnKeyEventUnpack = 0;
    uint32_t fnKeyEventIsCommit = 0;
    uint32_t fnKeyEventDtor = 0;

    std::vector<GuardSpec> guards;
    std::vector<GuardSpec> dataRefGuards;
};

inline bool ExtractVhsvBinding(
    const HostProfileV2& profile,
    VhsvBinding& out)
{
    out = VhsvBinding{};
    const auto* mod = profile.Module("channelB.vhsv");
    if (!mod || !mod->verified || mod->guards.empty()) return false;

    auto reqRva = [&](const char* key, uint32_t& dst) -> bool {
        dst = mod->Rva(key);
        return dst != 0;
    };
    auto reqVt = [&](const char* key, uint32_t& dst) -> bool {
        dst = profile.Vtable(key);
        return dst != 0;
    };
    auto reqDr = [&](const char* key, uint32_t& dst) -> bool {
        const auto* dr = profile.DataRef(key);
        if (!dr || !dr->dataRva) return false;
        dst = dr->dataRva;
        if (dr->guard.len > 0) out.dataRefGuards.push_back(dr->guard);
        return true;
    };
    auto reqArr = [&](const char* key, uint32_t* dst, size_t n) -> bool {
        auto it = mod->rvaArrays.find(key);
        if (it == mod->rvaArrays.end() || it->second.size() != n) return false;
        for (size_t i = 0; i < n; ++i) {
            if (!it->second[i]) return false;
            dst[i] = it->second[i];
        }
        return true;
    };
    auto reqArrRange = [&](const char* key, uint32_t* dst, size_t minN, size_t maxN) -> bool {
        auto it = mod->rvaArrays.find(key);
        if (it == mod->rvaArrays.end() || it->second.size() < minN || it->second.size() > maxN) return false;
        for (size_t i = 0; i < maxN; ++i) dst[i] = 0;
        for (size_t i = 0; i < it->second.size(); ++i) {
            if (!it->second[i]) return false;
            dst[i] = it->second[i];
        }
        return true;
    };

    if (!reqDr("colorSingletonGlobal", out.rvaColorSingleton) ||
        !reqDr("colorDialogSingletonGlobal", out.rvaColorDialogSingleton) ||
        !reqDr("vhsvAtomMouseEnter", out.rvaAtomMouseEnter) ||
        !reqDr("vhsvAtomMouseMove", out.rvaAtomMouseMove) ||
        !reqDr("vhsvAtomMouseLeave", out.rvaAtomMouseLeave) ||
        !reqDr("vhsvAtomMouseDown", out.rvaAtomMouseDown) ||
        !reqDr("vhsvAtomMouseDblClick", out.rvaAtomMouseDblClick) ||
        !reqDr("vhsvAtomMouseUp", out.rvaAtomMouseUp) ||
        !reqDr("vhsvAtomPenDown", out.rvaAtomPenDown) ||
        !reqDr("vhsvAtomPenMove", out.rvaAtomPenMove) ||
        !reqDr("vhsvAtomPenUp", out.rvaAtomPenUp) ||
        !reqDr("vhsvAtomFocusGain", out.rvaAtomFocusGain) ||
        !reqDr("vhsvAtomFocusLoss", out.rvaAtomFocusLoss) ||
        !reqDr("vhsvColorKey0", out.colorEventKeys[0]) ||
        !reqDr("vhsvColorKey1", out.colorEventKeys[1]) ||
        !reqDr("vhsvColorKey2", out.colorEventKeys[2]) ||
        !reqDr("vhsvColorKey3", out.colorEventKeys[3]) ||
        !reqDr("vhsvColorKey4", out.colorEventKeys[4]) ||
        !reqDr("vhsvColorKey5", out.colorEventKeys[5])) {
        return false;
    }

    if (!reqVt("PWView", out.vtPWView) ||
        !reqVt("PWStaticText", out.vtPWStaticText) ||
        !reqVt("PWEditBox", out.vtPWEditBox) ||
        !reqVt("PWColorSaver", out.vtPWColorSaver) ||
        !reqVt("PWColorSelectionModel", out.vtPWColorSelectionModel) ||
        !reqVt("PWColorSlider", out.vtPWColorSlider) ||
        !reqVt("PWSpinButton", out.vtPWSpinButton) ||
        !reqVt("PWColorSelectionView", out.vtPWColorSelectionView) ||
        !reqVt("PWColorSlidersView", out.vtPWColorSlidersView) ||
        !reqVt("PWColorSliderSet", out.vtPWColorSliderSet) ||
        !reqVt("PWColorPickerCtrl", out.vtPWColorPickerCtrl) ||
        !reqVt("PWColorPickerCircular1dAndRectangular2d", out.vtPWColorPickerImpl) ||
        !reqVt("PWColorCircleView", out.vtPWColorCircleView)) {
        return false;
    }

    if (!reqArr("rowConfigTables", out.rowConfigTables, 3) ||
        !reqArr("mainDialogReturnPcs", out.mainDialogReturnPcs, 4) ||
        !reqArrRange("dialogCommitReturnPcs", out.dialogCommitReturnPcs, 1, 10) ||
        !reqArr("eyedropperReturnPcs", out.eyedropperReturnPcs, 2) ||
        !reqArr("ownWriteReturnPcs", out.ownWriteReturnPcs, 2)) {
        return false;
    }

    if (!reqRva("wheelRedirect0", out.wheelRedirects[0]) ||
        !reqRva("wheelRedirect1", out.wheelRedirects[1]) ||
        !reqRva("wheelRedirect2", out.wheelRedirects[2]) ||
        !reqRva("wheelRedirect3", out.wheelRedirects[3]) ||
        !reqRva("sliderRedirect0", out.sliderRedirects[0]) ||
        !reqRva("sliderRedirect1", out.sliderRedirects[1]) ||
        !reqRva("sliderRedirect2", out.sliderRedirects[2]) ||
        !reqRva("decRedirect0", out.decRedirects[0]) ||
        !reqRva("decRedirect1", out.decRedirects[1]) ||
        !reqRva("decRedirect2", out.decRedirects[2]) ||
        !reqRva("decRedirect3", out.decRedirects[3]) ||
        !reqRva("decRedirect4", out.decRedirects[4]) ||
        !reqRva("decRedirect5", out.decRedirects[5]) ||
        !reqRva("decRedirect6", out.decRedirects[6]) ||
        !reqRva("decRedirect7", out.decRedirects[7]) ||
        !reqRva("decRedirect8", out.decRedirects[8]) ||
        !reqRva("decRedirect9", out.decRedirects[9]) ||
        !reqRva("decRedirect10", out.decRedirects[10]) ||
        !reqRva("decRedirect11", out.decRedirects[11]) ||
        !reqRva("decRedirect12", out.decRedirects[12]) ||
        !reqRva("decRedirect13", out.decRedirects[13]) ||
        !reqRva("decRedirect14", out.decRedirects[14]) ||
        !reqRva("decRedirect15", out.decRedirects[15])) {
        return false;
    }

    if (!reqRva("getAtomId", out.fnGetAtomId) ||
        !reqRva("eventGetType", out.fnEventGetType) ||
        !reqRva("viewInvalidate", out.fnViewInvalidate) ||
        !reqRva("viewGetScale", out.fnViewGetScale) ||
        !reqRva("viewGetDpiMetric", out.fnViewGetDpiMetric) ||
        !reqRva("viewGetRect", out.fnViewGetRect) ||
        !reqRva("viewFindChild", out.fnViewFindChild) ||
        !reqRva("measureText", out.fnMeasureText) ||
        !reqRva("staticSetText", out.fnStaticSetText) ||
        !reqRva("pwStringInit", out.fnPwStringInit) ||
        !reqRva("pwStringDestroy", out.fnPwStringDestroy) ||
        !reqRva("pwStringResize", out.fnPwStringResize) ||
        !reqRva("pwStringFromAscii", out.fnPwStringFromAscii) ||
        !reqRva("pwStringCopy", out.fnPwStringCopy) ||
        !reqRva("pwStringCharAt", out.fnPwStringCharAt) ||
        !reqRva("pwRationalCtor", out.fnPwRationalCtor) ||
        !reqRva("pwRationalAssign", out.fnPwRationalAssign) ||
        !reqRva("pwRationalParse", out.fnPwRationalParse) ||
        !reqRva("editBoxSetMaxLen", out.fnEditBoxSetMaxLen) ||
        !reqRva("editBoxSetText", out.fnEditBoxSetText) ||
        !reqRva("readColorG", out.fnReadColorG) ||
        !reqRva("readColorC", out.fnReadColorC) ||
        !reqRva("readColorD", out.fnReadColorD) ||
        !reqRva("colorEventConnect", out.fnColorEventConnect) ||
        !reqRva("clearConnections", out.fnClearConnections) ||
        !reqRva("wheelModeDispatch", out.fnWheelModeDispatch) ||
        !reqRva("wheelPaintRing", out.fnWheelPaintRing) ||
        !reqRva("wheelPaintSquare", out.fnWheelPaintSquare) ||
        !reqRva("wheelPaintTriangle", out.fnWheelPaintTriangle) ||
        !reqRva("wheelHitTest", out.fnWheelHitTest) ||
        !reqRva("wheelUpdateFromPoint", out.fnWheelUpdateFromPoint) ||
        !reqRva("wheelOnDraw", out.fnWheelOnDraw) ||
        !reqRva("wheelCalcMetrics", out.fnWheelCalcMetrics) ||
        !reqRva("wheelCalcRadius", out.fnWheelCalcRadius) ||
        !reqRva("wheelCalcInnerRadius", out.fnWheelCalcInnerRadius) ||
        !reqRva("colorModelSetHsv", out.fnColorModelSetHsv) ||
        !reqRva("colorModelApplyA", out.fnColorModelApplyA) ||
        !reqRva("colorModelApplyB", out.fnColorModelApplyB) ||
        !reqRva("colorModelGetRgb", out.fnColorModelGetRgb) ||
        !reqRva("colorModelNotify", out.fnColorModelNotify) ||
        !reqRva("colorModelSelectTarget", out.fnColorModelSelectTarget) ||
        !reqRva("imageSurfaceCtor", out.fnImageSurfaceCtor) ||
        !reqRva("imageSurfaceDtor", out.fnImageSurfaceDtor) ||
        !reqRva("imageSurfaceDraw", out.fnImageSurfaceDraw) ||
        !reqRva("imageSurfaceAlloc", out.fnImageSurfaceAlloc) ||
        !reqRva("imageSurfacePixels", out.fnImageSurfacePixels) ||
        !reqRva("themeGetPalette", out.fnThemeGetPalette) ||
        !reqRva("mouseEventUnpack", out.fnMouseEventUnpack) ||
        !reqRva("viewGetFlags", out.fnViewGetFlags) ||
        !reqRva("mouseEventPos", out.fnMouseEventPos) ||
        !reqRva("mouseEventDtor", out.fnMouseEventDtor) ||
        !reqRva("penEventUnpack", out.fnPenEventUnpack) ||
        !reqRva("penEventPos", out.fnPenEventPos) ||
        !reqRva("penEventDtor", out.fnPenEventDtor) ||
        !reqRva("viewSetTooltip", out.fnViewSetTooltip) ||
        !reqRva("viewClearTooltip", out.fnViewClearTooltip) ||
        !reqRva("sliderOnDraw", out.fnSliderOnDraw) ||
        !reqRva("sliderPaintBar", out.fnSliderPaintBar) ||
        !reqRva("sliderViewDraw", out.fnSliderViewDraw) ||
        !reqRva("sliderHelper1", out.fnSliderHelper1) ||
        !reqRva("sliderGetValue", out.fnSliderGetValue) ||
        !reqRva("sliderSetLayout", out.fnSliderSetLayout) ||
        !reqRva("decSliderGetRange", out.fnDecSliderGetRange) ||
        !reqRva("decSliderSetRange", out.fnDecSliderSetRange) ||
        !reqRva("decSliderSetFormat", out.fnDecSliderSetFormat) ||
        !reqRva("decSliderGetVal", out.fnDecSliderGetVal) ||
        !reqRva("decSliderSetVal", out.fnDecSliderSetVal) ||
        !reqRva("decSliderSetScale", out.fnDecSliderSetScale) ||
        !reqRva("decSliderSetStep", out.fnDecSliderSetStep) ||
        !reqRva("decSliderPaint", out.fnDecSliderPaint) ||
        !reqRva("decSliderOnChange", out.fnDecSliderOnChange) ||
        !reqRva("decSliderSync", out.fnDecSliderSync) ||
        !reqRva("decRowUpdate", out.fnDecRowUpdate) ||
        !reqRva("decRowSync", out.fnDecRowSync) ||
        !reqRva("decRowSetLabel", out.fnDecRowSetLabel) ||
        !reqRva("decRowSetControl", out.fnDecRowSetControl) ||
        !reqRva("decDialogUpdate", out.fnDecDialogUpdate) ||
        !reqRva("decDialogInit", out.fnDecDialogInit) ||
        !reqRva("decDialogSync", out.fnDecDialogSync) ||
        !reqRva("decDialogPaintH", out.fnDecDialogPaintH) ||
        !reqRva("decDialogPaintS", out.fnDecDialogPaintS) ||
        !reqRva("decDialogPaintV", out.fnDecDialogPaintV) ||
        !reqRva("decDialogOnEdit", out.fnDecDialogOnEdit) ||
        !reqRva("decDialogColorSet", out.fnDecDialogColorSet) ||
        !reqRva("decSpinGetText", out.fnDecSpinGetText) ||
        !reqRva("decSpinSetText", out.fnDecSpinSetText) ||
        !reqRva("decSpinSetRange", out.fnDecSpinSetRange) ||
        !reqRva("decSpinFormat", out.fnDecSpinFormat) ||
        !reqRva("decEditFocusA", out.fnDecEditFocusA) ||
        !reqRva("decEditFocusB", out.fnDecEditFocusB) ||
        !reqRva("decEditFocusC", out.fnDecEditFocusC) ||
        !reqRva("decNumericPaintA", out.fnDecNumericPaintA) ||
        !reqRva("decNumericPaintB", out.fnDecNumericPaintB) ||
        !reqRva("decNumericPaintC", out.fnDecNumericPaintC) ||
        !reqRva("decViewDispatch", out.fnDecViewDispatch) ||
        !reqRva("decStaticPaint", out.fnDecStaticPaint) ||
        !reqRva("decStaticGetFont", out.fnDecStaticGetFont) ||
        !reqRva("decPainterInit", out.fnDecPainterInit) ||
        !reqRva("decPainterDtor", out.fnDecPainterDtor) ||
        !reqRva("decPainterGetColor", out.fnDecPainterGetColor) ||
        !reqRva("decColorInit", out.fnDecColorInit) ||
        !reqRva("decViewCheckFlag", out.fnDecViewCheckFlag) ||
        !reqRva("senderToShared", out.fnSenderToShared) ||
        !reqRva("keyEventIsKey", out.fnKeyEventIsKey) ||
        !reqRva("keyEventUnpack", out.fnKeyEventUnpack) ||
        !reqRva("keyEventIsCommit", out.fnKeyEventIsCommit) ||
        !reqRva("keyEventDtor", out.fnKeyEventDtor)) {
        return false;
    }

    // Optional ICC display-profile helpers (0 on hosts without ICC display transform, e.g. UDM 4.0.5)
    out.fnColorCommit = mod->Rva("colorCommit");
    out.fnSliderColorSync = mod->Rva("sliderColorSync");

    if (auto it = mod->intArrayConstants.find("dialogHsvEditIds");
        it != mod->intArrayConstants.end() && it->second.size() == 3) {
        for (size_t i = 0; i < 3; ++i) out.dialogHsvEditIds[i] = static_cast<uint32_t>(it->second[i]);
    }
    if (auto it = mod->intConstants.find("dialogSatLabelId"); it != mod->intConstants.end()) {
        out.dialogSatLabelId = static_cast<uint32_t>(it->second);
    }
    auto optSlot = [&](const char* key, uint32_t& dst) {
        if (auto it = mod->intConstants.find(key); it != mod->intConstants.end()) {
            dst = static_cast<uint32_t>(it->second);
        }
    };
    optSlot("slotPickerRender", out.slotPickerRender);
    optSlot("slotPickerMouse", out.slotPickerMouse);
    optSlot("slotPickerPen", out.slotPickerPen);
    optSlot("slotPickerMouseMove", out.slotPickerMouseMove);
    optSlot("slotSliderDraw", out.slotSliderDraw);
    optSlot("slotEditFocus", out.slotEditFocus);
    optSlot("slotEditMouse", out.slotEditMouse);
    optSlot("slotEditKey", out.slotEditKey);
    optSlot("slotStaticPaint", out.slotStaticPaint);
    optSlot("offSelectionViewModel", out.offSelectionViewModel);
    optSlot("offSelectionViewSliders", out.offSelectionViewSliders);
    optSlot("offSlidersViewColor", out.offSlidersViewColor);
    optSlot("offSlidersViewVec", out.offSlidersViewVec);
    optSlot("offSlidersViewFlags", out.offSlidersViewFlags);
    optSlot("offDialogHsv", out.offDialogHsv);
    optSlot("offDialogHls", out.offDialogHls);
    optSlot("offDialogLch", out.offDialogLch);
    optSlot("offDialogMode", out.offDialogMode);
    optSlot("offDialogGuard", out.offDialogGuard);
    optSlot("offDialogRoot", out.offDialogRoot);
    optSlot("offColorSingletonMarker", out.offColorSingletonMarker);
    optSlot("colorRecordSize", out.colorRecordSize);
    if (out.colorRecordSize != 0x60u && out.colorRecordSize != 0x58u) return false;

    out.guards = mod->guards;
    out.present = true;
    return true;
}

// ============================================================================
// Batch 3: channelB.blendModeHoverPreview (CSP < 5.2.0 non-destructive preview)
// ============================================================================
struct BlendModePreviewBinding {
    bool     present = false;

    // 9 hook targets (all verified RIP-free >=12B, access="write")
    uint32_t rvaShowPopupMenu = 0;
    uint32_t rvaOnPopupWinEvent = 0;
    uint32_t rvaListBoxMouseMove = 0;
    uint32_t rvaListBoxMouseBtn = 0;
    uint32_t rvaListBoxKeyDown = 0;
    uint32_t rvaLayerGetCompositeMode = 0;
    uint32_t rvaLayerIsThroughMode = 0;
    uint32_t rvaSetActiveLayersCompositeMode = 0;
    uint32_t rvaLayerOrderCtrlOnDocEv = 0;

    // 15 call-only native helpers (access="call")
    uint32_t rvaGetPopupListBox = 0;
    uint32_t rvaGetAvailableModes = 0;
    uint32_t rvaGetSelectedLayers = 0;
    uint32_t rvaPwStlFree = 0;
    uint32_t rvaLayerIsFolder = 0;
    uint32_t rvaCheckThroughA = 0;
    uint32_t rvaCheckThroughB = 0;
    uint32_t rvaInvFolderTree = 0;
    uint32_t rvaRebuildRenderTree = 0;
    uint32_t rvaInvRenderCache = 0;
    uint32_t rvaNotifyPack = 0;
    uint32_t rvaDocDispatch = 0;
    uint32_t rvaGetAtomId = 0;
    uint32_t rvaEventInit = 0;
    uint32_t rvaEventDestroy = 0;

    // DataRefs
    uint32_t rvaAtomLayerRenderInvalidate = 0;
    uint32_t rvaNativeWindowHandleGlobal = 0;

    // RTTI Vtables
    uint32_t rvaVtPWPopupButton = 0;
    uint32_t rvaVtPWListBox = 0;
    uint32_t rvaVtURLayerOrderPropertyView = 0;

    // Exact compositor return-PC whitelist (matches 5.2.0 GetEffectiveCompositeMode scope)
    std::vector<uint32_t> compositorReturnPcs;

    // Verified struct offsets & enum constants
    uint16_t offPwViewParentPx = 0x28;
    uint16_t offLpCompositePopup = 0x2f0;
    uint16_t offLpActiveLayerWeak = 0x378;
    uint16_t offLocActiveDocWeak = 0x68;
    uint16_t offPbPopupWin = 0x240;
    uint16_t offLbHoverIndex = 0x26c;
    uint16_t offLbSelectedIndex = 0x274;
    uint16_t offLayerCompositeMode = 0x1a4;
    int32_t  modeThrough = 0x1e;

    // Hook prologue guards
    GuardSpec guardShowPopupMenu{};
    GuardSpec guardOnPopupWinEvent{};
    GuardSpec guardListBoxMouseMove{};
    GuardSpec guardListBoxMouseBtn{};
    GuardSpec guardListBoxKeyDown{};
    GuardSpec guardLayerGetCompositeMode{};
    GuardSpec guardLayerIsThroughMode{};
    GuardSpec guardSetActiveLayersCompositeMode{};
    GuardSpec guardLayerOrderCtrlOnDocEv{};

    std::vector<GuardSpec> helperGuards;
    std::vector<GuardSpec> dataRefGuards;
};

inline bool ExtractBlendModePreviewBinding(
    const HostProfileV2& profile,
    BlendModePreviewBinding& out)
{
    out = BlendModePreviewBinding{};
    const auto* mod = profile.Module("channelB.blendModeHoverPreview");
    if (!mod || !mod->verified) return false;

    auto reqRva = [&](const char* key, uint32_t& dst) -> bool {
        dst = mod->Rva(key);
        return dst != 0;
    };
    auto reqDataRef = [&](const char* key, const char* drName, uint32_t& dst) -> bool {
        if (const auto* dr = profile.DataRef(drName)) {
            dst = dr->dataRva;
            if (dr->guard.len > 0) out.dataRefGuards.push_back(dr->guard);
        }
        if (!dst) dst = mod->Rva(key);
        return dst != 0;
    };

    if (!reqRva("showPopupMenu", out.rvaShowPopupMenu) ||
        !reqRva("onPopupWinEvent", out.rvaOnPopupWinEvent) ||
        !reqRva("listBoxMouseMove", out.rvaListBoxMouseMove) ||
        !reqRva("listBoxMouseBtn", out.rvaListBoxMouseBtn) ||
        !reqRva("listBoxKeyDown", out.rvaListBoxKeyDown) ||
        !reqRva("layerGetCompositeMode", out.rvaLayerGetCompositeMode) ||
        !reqRva("layerIsThroughMode", out.rvaLayerIsThroughMode) ||
        !reqRva("setActiveLayersCompositeMode", out.rvaSetActiveLayersCompositeMode) ||
        !reqRva("layerOrderCtrlOnDocEv", out.rvaLayerOrderCtrlOnDocEv) ||
        !reqRva("getPopupListBox", out.rvaGetPopupListBox) ||
        !reqRva("getAvailableModes", out.rvaGetAvailableModes) ||
        !reqRva("getSelectedLayers", out.rvaGetSelectedLayers) ||
        !reqRva("pwStlFree", out.rvaPwStlFree) ||
        !reqRva("layerIsFolder", out.rvaLayerIsFolder) ||
        !reqRva("checkThroughA", out.rvaCheckThroughA) ||
        !reqRva("checkThroughB", out.rvaCheckThroughB) ||
        !reqRva("invFolderTree", out.rvaInvFolderTree) ||
        !reqRva("rebuildRenderTree", out.rvaRebuildRenderTree) ||
        !reqRva("invRenderCache", out.rvaInvRenderCache) ||
        !reqRva("notifyPack", out.rvaNotifyPack) ||
        !reqRva("docDispatch", out.rvaDocDispatch) ||
        !reqRva("getAtomId", out.rvaGetAtomId) ||
        !reqRva("eventInit", out.rvaEventInit) ||
        !reqRva("eventDestroy", out.rvaEventDestroy)) {
        return false;
    }

    if (!reqDataRef("atomLayerRenderInvalidate", "atomLayerRenderInvalidate", out.rvaAtomLayerRenderInvalidate) ||
        !reqDataRef("nativeWindowHandleGlobal", "nativeWindowHandleGlobal", out.rvaNativeWindowHandleGlobal)) {
        return false;
    }

    out.rvaVtPWPopupButton            = profile.Vtable("PWPopupButton");
    out.rvaVtPWListBox                = profile.Vtable("PWListBox");
    out.rvaVtURLayerOrderPropertyView = profile.Vtable("URLayerOrderPropertyView");
    if (!out.rvaVtPWPopupButton || !out.rvaVtPWListBox || !out.rvaVtURLayerOrderPropertyView) {
        return false;
    }

    if (auto it = mod->rvaArrays.find("compositorReturnPcs"); it != mod->rvaArrays.end() && !it->second.empty()) {
        out.compositorReturnPcs = it->second;
    } else {
        return false;
    }

    auto optU16 = [&](const char* key, uint16_t& dst) {
        if (auto it = mod->intConstants.find(key); it != mod->intConstants.end() && it->second >= 0 && it->second <= 0xFFFF) {
            dst = static_cast<uint16_t>(it->second);
        }
    };
    optU16("offPwViewParentPx", out.offPwViewParentPx);
    optU16("offLpCompositePopup", out.offLpCompositePopup);
    optU16("offLpActiveLayerWeak", out.offLpActiveLayerWeak);
    optU16("offLocActiveDocWeak", out.offLocActiveDocWeak);
    optU16("offPbPopupWin", out.offPbPopupWin);
    optU16("offLbHoverIndex", out.offLbHoverIndex);
    optU16("offLbSelectedIndex", out.offLbSelectedIndex);
    optU16("offLayerCompositeMode", out.offLayerCompositeMode);
    if (auto it = mod->intConstants.find("modeThrough"); it != mod->intConstants.end()) {
        out.modeThrough = static_cast<int32_t>(it->second);
    }

    auto needHookGuard = [&](uint32_t rva, GuardSpec& dst) -> bool {
        const auto* g = FindGuardForRva(*mod, rva);
        if (!g || g->len < 12) return false;
        dst = *g;
        return true;
    };

    if (!needHookGuard(out.rvaShowPopupMenu, out.guardShowPopupMenu) ||
        !needHookGuard(out.rvaOnPopupWinEvent, out.guardOnPopupWinEvent) ||
        !needHookGuard(out.rvaListBoxMouseMove, out.guardListBoxMouseMove) ||
        !needHookGuard(out.rvaListBoxMouseBtn, out.guardListBoxMouseBtn) ||
        !needHookGuard(out.rvaListBoxKeyDown, out.guardListBoxKeyDown) ||
        !needHookGuard(out.rvaLayerGetCompositeMode, out.guardLayerGetCompositeMode) ||
        !needHookGuard(out.rvaLayerIsThroughMode, out.guardLayerIsThroughMode) ||
        !needHookGuard(out.rvaSetActiveLayersCompositeMode, out.guardSetActiveLayersCompositeMode) ||
        !needHookGuard(out.rvaLayerOrderCtrlOnDocEv, out.guardLayerOrderCtrlOnDocEv)) {
        return false;
    }

    const uint32_t hookRvas[] = {
        out.rvaShowPopupMenu, out.rvaOnPopupWinEvent,
        out.rvaListBoxMouseMove, out.rvaListBoxMouseBtn, out.rvaListBoxKeyDown,
        out.rvaLayerGetCompositeMode, out.rvaLayerIsThroughMode,
        out.rvaSetActiveLayersCompositeMode, out.rvaLayerOrderCtrlOnDocEv,
    };
    for (const auto& g : mod->guards) {
        bool isHook = false;
        for (uint32_t hr : hookRvas) {
            if (g.rva == hr) { isHook = true; break; }
        }
        if (!isHook) out.helperGuards.push_back(g);
    }

    out.present = true;
    return true;
}

// ============================================================================
// Batch 3: channelB.brushSizeHud (Quick-Access Brush-Size Modifier HUD)
// ============================================================================
struct BrushSizeHudBinding {
    bool     present = false;

    // 2 core hook targets (+ optional Down hook & Overlay::Update outline suppression hook):
    uint32_t rvaToolMgrUpdateCursor = 0;
    uint32_t rvaBrushSizeChangeMove = 0;
    uint32_t rvaBrushSizeChangeDown = 0;
    uint32_t rvaOverlayUpdate       = 0;

    // 11 native PWToolManager / PWSubTool property helpers:
    uint32_t rvaToolMgrGetInstance = 0;
    uint32_t rvaToolMgrGetSubTool = 0;
    uint32_t rvaSubToolHasProperty = 0;
    uint32_t rvaToolMgrGetPropSLength = 0;
    uint32_t rvaToolMgrSetPropSLength = 0;
    uint32_t rvaToolMgrGetPropInt = 0;
    uint32_t rvaToolMgrSetPropInt = 0;
    uint32_t rvaToolMgrGetPropUInt = 0;
    uint32_t rvaToolMgrSetPropUInt = 0;
    uint32_t rvaToolMgrGetPropDouble = 0;
    uint32_t rvaToolMgrSetPropDouble = 0;

    // Optional native brush-tip texture helpers (for true textured brush-tip preview & contour):
    uint32_t rvaBuildBrushTipSpec = 0;
    uint32_t rvaPatternGetTipImage = 0;

    // DataRef: host main window HWND global (for UI-thread check & owner HWND)
    uint32_t rvaNativeWindowHandleGlobal = 0;

    // Struct offsets:
    // PWToolManager::m_isBrushSizeChangeActive (0x350 on 5.1.x / UDM, 0x358 on 5.2.0)
    uint16_t offBrushSizeActive = 0;
    // PWBrushSizeChange::m_center (0x68 on CSP 5.1.0/5.1.5/5.2.0, 0x60 on UDM 4.0.5)
    uint16_t offBrushSizeCenter = 0x68;
    // PWBrushCursorOverlay::m_mode (0xa0 on CSP 5.1.0/5.1.5/5.2.0, 0x98 on UDM 4.0.5)
    uint16_t offOverlayMode = 0xa0;

    // Guards:
    GuardSpec guardToolMgrUpdateCursor{};
    GuardSpec guardBrushSizeChangeMove{};
    bool      hasGuardBrushSizeChangeDown = false;
    GuardSpec guardBrushSizeChangeDown{};
    bool      hasGuardOverlayUpdate = false;
    GuardSpec guardOverlayUpdate{};
    std::vector<GuardSpec> helperGuards;
};

inline bool ExtractBrushSizeHudBinding(
    const HostProfileV2& profile,
    BrushSizeHudBinding& out)
{
    out = BrushSizeHudBinding{};
    const auto* mod = profile.Module("channelB.brushSizeHud");
    if (!mod || !mod->verified) return false;

    auto reqRva = [&](const char* key, uint32_t& dst) -> bool {
        dst = mod->Rva(key);
        return dst != 0;
    };

    if (!reqRva("toolMgrUpdateCursor", out.rvaToolMgrUpdateCursor) ||
        !reqRva("brushSizeChangeMove", out.rvaBrushSizeChangeMove) ||
        !reqRva("toolMgrGetInstance", out.rvaToolMgrGetInstance) ||
        !reqRva("toolMgrGetSubTool", out.rvaToolMgrGetSubTool) ||
        !reqRva("subToolHasProperty", out.rvaSubToolHasProperty) ||
        !reqRva("toolMgrGetPropSLength", out.rvaToolMgrGetPropSLength) ||
        !reqRva("toolMgrSetPropSLength", out.rvaToolMgrSetPropSLength) ||
        !reqRva("toolMgrGetPropInt", out.rvaToolMgrGetPropInt) ||
        !reqRva("toolMgrSetPropInt", out.rvaToolMgrSetPropInt) ||
        !reqRva("toolMgrGetPropUInt", out.rvaToolMgrGetPropUInt) ||
        !reqRva("toolMgrSetPropUInt", out.rvaToolMgrSetPropUInt) ||
        !reqRva("toolMgrGetPropDouble", out.rvaToolMgrGetPropDouble) ||
        !reqRva("toolMgrSetPropDouble", out.rvaToolMgrSetPropDouble)) {
        return false;
    }

    if (const auto* dr = profile.DataRef("nativeWindowHandleGlobal")) {
        out.rvaNativeWindowHandleGlobal = dr->dataRva;
        if (dr->guard.len > 0) out.helperGuards.push_back(dr->guard);
    }
    if (!out.rvaNativeWindowHandleGlobal) {
        out.rvaNativeWindowHandleGlobal = mod->Rva("nativeWindowHandleGlobal");
    }
    if (!out.rvaNativeWindowHandleGlobal) return false;

    int32_t offActive = profile.Offset("PWToolManager.brushSizeActive", 0);
    if (offActive <= 0) {
        if (auto it = mod->intConstants.find("brushSizeActiveOffset"); it != mod->intConstants.end()) {
            offActive = static_cast<int32_t>(it->second);
        }
    }
    if (offActive <= 0 || offActive > 0x2000) return false;
    out.offBrushSizeActive = static_cast<uint16_t>(offActive);

    if (auto it = mod->intConstants.find("offBrushSizeCenter");
        it != mod->intConstants.end() && it->second > 0 && it->second <= 0x2000) {
        out.offBrushSizeCenter = static_cast<uint16_t>(it->second);
    }

    // Optional real brush-tip preview & BrushSizeChange::Down bindings (all 4 updated profiles have these)
    out.rvaBrushSizeChangeDown = mod->Rva("brushSizeChangeDown");
    out.rvaBuildBrushTipSpec   = mod->Rva("buildBrushTipSpec");
    out.rvaPatternGetTipImage  = mod->Rva("patternGetTipImage");
    out.offOverlayMode = (profile.host.family == HostFamily::UdmPro || profile.host.family == HostFamily::UdmEx)
        ? static_cast<uint16_t>(0x98u)
        : static_cast<uint16_t>(0xa0u);

    // Optional PWBrushCursorOverlay::Update (zero-collision with Channel A's TipCursor hooks on Draw/Generate/Blit/InvalidateView).
    // Read from channelB.brushSizeHud.overlayUpdate if present, else reuse verified channelA.brushLab Tip.Update RVA.
    out.rvaOverlayUpdate = mod->Rva("overlayUpdate");
    if (!out.rvaOverlayUpdate) {
        if (const auto* blMod = profile.Module("channelA.brushLab"); blMod && blMod->verified) {
            out.rvaOverlayUpdate = blMod->Rva("Tip.Update");
        }
    }

    auto needHookGuard = [&](uint32_t rva, GuardSpec& dst) -> bool {
        const auto* g = FindGuardForRva(*mod, rva);
        if (!g || g->len < 12) return false;
        dst = *g;
        return true;
    };

    if (!needHookGuard(out.rvaToolMgrUpdateCursor, out.guardToolMgrUpdateCursor) ||
        !needHookGuard(out.rvaBrushSizeChangeMove, out.guardBrushSizeChangeMove)) {
        return false;
    }

    if (out.rvaBrushSizeChangeDown) {
        if (needHookGuard(out.rvaBrushSizeChangeDown, out.guardBrushSizeChangeDown)) {
            out.hasGuardBrushSizeChangeDown = true;
        } else {
            out.rvaBrushSizeChangeDown = 0;
        }
    }

    if (out.rvaOverlayUpdate) {
        if (needHookGuard(out.rvaOverlayUpdate, out.guardOverlayUpdate)) {
            out.hasGuardOverlayUpdate = true;
        } else {
            // Exact 16-byte RIP-free prologue verified across CSP 5.1.0, 5.1.5, 5.2.0 & UDM 4.0.5:
            // mov [rsp+20h], rbx; push rbp; push rsi; push rdi; push r12; push r13; push r14; push r15
            static constexpr uint8_t kOverlayUpdatePrologue[16] = {
                0x48, 0x89, 0x5c, 0x24, 0x20, 0x55, 0x56, 0x57,
                0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57
            };
            GuardSpec g{};
            g.rva = out.rvaOverlayUpdate;
            g.kind = GuardKind::Prologue;
            g.len = 16;
            for (size_t i = 0; i < 16; ++i) {
                g.bytes[i] = kOverlayUpdatePrologue[i];
                g.mask[i] = 0xFFu;
            }
            out.guardOverlayUpdate = g;
            out.hasGuardOverlayUpdate = true;
        }
    }

    for (const auto& g : mod->guards) {
        if (g.rva != out.rvaToolMgrUpdateCursor &&
            g.rva != out.rvaBrushSizeChangeMove &&
            (!out.hasGuardBrushSizeChangeDown || g.rva != out.rvaBrushSizeChangeDown) &&
            (!out.hasGuardOverlayUpdate || g.rva != out.rvaOverlayUpdate)) {
            out.helperGuards.push_back(g);
        }
    }

    out.present = true;
    return true;
}

// ============================================================================
// Batch 4A: channelB.navigatorPreview (Navigator-Only Grayscale + ICC Preview)
// ============================================================================
struct NavigatorPreviewBinding {
    bool     present = false;

    // 9 hook targets (all verified >= 15B branch-free, RIP-free prologues):
    uint32_t rvaNavViewLayoutChildren                   = 0;
    uint32_t rvaNavViewSyncMain                         = 0;
    uint32_t rvaNavViewDtor                             = 0;
    uint32_t rvaNavToolBarDtor                          = 0;
    uint32_t rvaColorTransPrepare                       = 0;
    uint32_t rvaColorTransTranslateRgb                  = 0;
    uint32_t rvaDisplayInvalidateCanvasRect             = 0;
    uint32_t rvaDisplayInvalidateCanvasRectDelayed      = 0;
    uint32_t rvaDisplayInvalidateCanvasRectDelayedDefault = 0;

    // 9 native helpers:
    uint32_t rvaGetCanvasDisplay              = 0;
    uint32_t rvaGetPWCanvasView               = 0;
    uint32_t rvaDisplayGetColorProfilePreview = 0;
    uint32_t rvaDisplaySetColorProfilePreview = 0;
    uint32_t rvaCanvasViewFlushRenderCache    = 0;
    uint32_t rvaViewGetRect                   = 0;
    uint32_t rvaViewIsVisible                 = 0;
    uint32_t rvaViewGetWindow                 = 0;
    uint32_t rvaViewConvertRectToScreen       = 0;
    uint32_t rvaViewInvalidate                = 0;

    // DataRef: host main window HWND global
    uint32_t rvaNativeWindowHandleGlobal = 0;

    // Struct offsets (with gold 5.1.5 defaults, overridden via Profile v2 offsets/intConstants):
    uint16_t offNavInnerView       = 0x240;
    uint16_t offNavToolBar         = 0x250;
    uint16_t offTbRow1             = 0x240;
    uint16_t offTbRow2             = 0x250;
    uint16_t offCanvasColorTrans   = 0x68;
    uint16_t offCanvasColorDirty   = 0x78;
    uint16_t offCanvasColorEnabled = 0x138;
    uint16_t offColorTransPrepared = 0xa8;
    uint16_t offPwWindowOsWin      = 0x20;
    uint16_t offPwOsWindowHwnd     = 0xd0;

    // Guards:
    GuardSpec guardNavViewLayoutChildren{};
    GuardSpec guardNavViewSyncMain{};
    GuardSpec guardNavViewDtor{};
    GuardSpec guardNavToolBarDtor{};
    GuardSpec guardColorTransPrepare{};
    GuardSpec guardColorTransTranslateRgb{};
    GuardSpec guardDisplayInvalidateCanvasRect{};
    GuardSpec guardDisplayInvalidateCanvasRectDelayed{};
    GuardSpec guardDisplayInvalidateCanvasRectDelayedDefault{};
    std::vector<GuardSpec> helperGuards;
};

inline bool ExtractNavigatorPreviewBinding(
    const HostProfileV2& profile,
    NavigatorPreviewBinding& out)
{
    out = NavigatorPreviewBinding{};
    const auto* mod = profile.Module("channelB.navigatorPreview");
    if (!mod || !mod->verified) return false;

    auto reqRva = [&](const char* key, uint32_t& dst) -> bool {
        dst = mod->Rva(key);
        return dst != 0;
    };

    if (!reqRva("navViewLayoutChildren", out.rvaNavViewLayoutChildren) ||
        !reqRva("navViewSyncMain", out.rvaNavViewSyncMain) ||
        !reqRva("navViewDtor", out.rvaNavViewDtor) ||
        !reqRva("navToolBarDtor", out.rvaNavToolBarDtor) ||
        !reqRva("colorTransPrepare", out.rvaColorTransPrepare) ||
        !reqRva("colorTransTranslateRgb", out.rvaColorTransTranslateRgb) ||
        !reqRva("displayInvalidateCanvasRect", out.rvaDisplayInvalidateCanvasRect) ||
        !reqRva("displayInvalidateCanvasRectDelayed", out.rvaDisplayInvalidateCanvasRectDelayed) ||
        !reqRva("displayInvalidateCanvasRectDelayedDefault", out.rvaDisplayInvalidateCanvasRectDelayedDefault) ||
        !reqRva("getCanvasDisplay", out.rvaGetCanvasDisplay) ||
        !reqRva("getPWCanvasView", out.rvaGetPWCanvasView) ||
        !reqRva("displayGetColorProfilePreview", out.rvaDisplayGetColorProfilePreview) ||
        !reqRva("displaySetColorProfilePreview", out.rvaDisplaySetColorProfilePreview) ||
        !reqRva("canvasViewFlushRenderCache", out.rvaCanvasViewFlushRenderCache) ||
        !reqRva("viewGetRect", out.rvaViewGetRect) ||
        !reqRva("viewIsVisible", out.rvaViewIsVisible) ||
        !reqRva("viewGetWindow", out.rvaViewGetWindow) ||
        !reqRva("viewConvertRectToScreen", out.rvaViewConvertRectToScreen) ||
        !reqRva("viewInvalidate", out.rvaViewInvalidate)) {
        return false;
    }

    if (const auto* dr = profile.DataRef("nativeWindowHandleGlobal")) {
        out.rvaNativeWindowHandleGlobal = dr->dataRva;
        if (dr->guard.len > 0) out.helperGuards.push_back(dr->guard);
    }
    if (!out.rvaNativeWindowHandleGlobal) {
        out.rvaNativeWindowHandleGlobal = mod->Rva("nativeWindowHandleGlobal");
    }
    if (!out.rvaNativeWindowHandleGlobal) return false;

    auto optU16 = [&](const char* key, uint16_t& dst) {
        if (auto it = mod->intConstants.find(key); it != mod->intConstants.end() && it->second >= 0 && it->second <= 0xFFFF) {
            dst = static_cast<uint16_t>(it->second);
        }
    };
    optU16("offNavInnerView", out.offNavInnerView);
    optU16("offNavToolBar", out.offNavToolBar);
    optU16("offTbRow1", out.offTbRow1);
    optU16("offTbRow2", out.offTbRow2);
    optU16("offCanvasColorTrans", out.offCanvasColorTrans);
    optU16("offCanvasColorDirty", out.offCanvasColorDirty);
    optU16("offCanvasColorEnabled", out.offCanvasColorEnabled);
    optU16("offColorTransPrepared", out.offColorTransPrepared);
    out.offPwWindowOsWin  = static_cast<uint16_t>(profile.Offset("PWWindow.osWin", 0x20));
    out.offPwOsWindowHwnd = static_cast<uint16_t>(profile.Offset("PWOSWindow.hwnd", 0xd0));

    auto needHookGuard = [&](uint32_t rva, GuardSpec& dst) -> bool {
        const auto* g = FindGuardForRva(*mod, rva);
        if (!g || g->len < 12) return false;
        dst = *g;
        return true;
    };

    if (!needHookGuard(out.rvaNavViewLayoutChildren, out.guardNavViewLayoutChildren) ||
        !needHookGuard(out.rvaNavViewSyncMain, out.guardNavViewSyncMain) ||
        !needHookGuard(out.rvaNavViewDtor, out.guardNavViewDtor) ||
        !needHookGuard(out.rvaNavToolBarDtor, out.guardNavToolBarDtor) ||
        !needHookGuard(out.rvaColorTransPrepare, out.guardColorTransPrepare) ||
        !needHookGuard(out.rvaColorTransTranslateRgb, out.guardColorTransTranslateRgb) ||
        !needHookGuard(out.rvaDisplayInvalidateCanvasRect, out.guardDisplayInvalidateCanvasRect) ||
        !needHookGuard(out.rvaDisplayInvalidateCanvasRectDelayed, out.guardDisplayInvalidateCanvasRectDelayed) ||
        !needHookGuard(out.rvaDisplayInvalidateCanvasRectDelayedDefault, out.guardDisplayInvalidateCanvasRectDelayedDefault)) {
        return false;
    }

    const uint32_t hookRvas[] = {
        out.rvaNavViewLayoutChildren, out.rvaNavViewSyncMain,
        out.rvaNavViewDtor, out.rvaNavToolBarDtor,
        out.rvaColorTransPrepare, out.rvaColorTransTranslateRgb,
        out.rvaDisplayInvalidateCanvasRect,
        out.rvaDisplayInvalidateCanvasRectDelayed,
        out.rvaDisplayInvalidateCanvasRectDelayedDefault,
    };
    for (const auto& g : mod->guards) {
        bool isHook = false;
        for (uint32_t hr : hookRvas) {
            if (g.rva == hr) { isHook = true; break; }
        }
        if (!isHook) out.helperGuards.push_back(g);
    }

    out.present = true;
    return true;
}

// ============================================================================
// Batch 4B: channelB.searchBoxPopup (Narrow Search Box Floating Input Popup)
// ============================================================================
struct SearchBoxPopupBinding {
    bool     present = false;

    // 4 hook targets (all verified >= 12B branch-free, RIP-free prologues; zero NativePrefHost overlap!):
    uint32_t rvaLayerKeywordFieldCtor   = 0;
    uint32_t rvaLayerKeywordFieldDtor   = 0;
    uint32_t rvaLayerKeywordFieldOnDraw = 0;
    uint32_t rvaRunInlineEdit           = 0;

    // Native helpers (NOT hooked by SearchBoxPopup):
    uint32_t rvaClearableBeginInlineEdit      = 0;
    uint32_t rvaLayerKeywordFieldClearHistory = 0; // URLayerKeywordField::ClearHistory (native confirmation + clear)
    uint32_t rvaLayerKeywordFieldSyncPopup    = 0; // URLayerKeywordField::SyncPopupSelection
    uint32_t rvaPopupEditCreate               = 0; // PWPopupEditBox::Create
    uint32_t rvaPopupEditGetEditBox           = 0; // PWPopupEditBox::GetEditBox
    uint32_t rvaPopupEditExecuteModal         = 0; // PWPopupEditBox::ExecuteModal
    uint32_t rvaEditBoxGetLiveText            = 0; // PWEditBox::GetLiveText
    uint32_t rvaEditBoxSetLiveText            = 0; // PWEditBox::SetLiveText
    uint32_t rvaEditBoxSetText                = 0; // PWEditBox::SetText (emits live-changed notification)
    uint32_t rvaPopupBtnShowMenu              = 0; // PWPopupButton::ShowPopupMenu (search history dropdown!)
    uint32_t rvaWindowClose                   = 0; // PWWindow::Close
    uint32_t rvaViewInvalidate                = 0; // PWView::Invalidate
    uint32_t rvaViewGetRect                   = 0;
    uint32_t rvaViewIsVisible                 = 0;
    uint32_t rvaViewConvertRectToScreen       = 0;
    uint32_t rvaViewGetWindow                 = 0;
    uint32_t rvaPwStrCtor                     = 0;
    uint32_t rvaPwStrDtor                     = 0;
    uint32_t rvaPwStrResize                   = 0;

    // DataRef: host main window HWND global
    uint32_t rvaNativeWindowHandleGlobal = 0;

    // RTTI vtables for safe container validation:
    uint32_t rvaVtURLayerKeywordField = 0;
    uint32_t rvaVtURClearableEditBox  = 0;

    // Struct offsets:
    uint16_t offKeywordCurrentText       = 0x240; // PWString m_currentKeyword
    uint16_t offKeywordHistoryVec        = 0x2a0; // std::vector<shared_ptr<PWString>> m_history (begin=+0x2a0, end=+0x2a8)
    uint16_t offKeywordPopupBtn          = 0x2b8; // URCompositePopupButton* (magnifying glass button!)
    uint16_t offKeywordClearable         = 0x2c8; // URClearableEditBox*
    uint16_t offKeywordClearHistoryLabel = 0x2d8; // PWString m_clearHistoryLabel (CSP localized "Clear history")
    uint16_t offPopupBtnHasMenu          = 0x2a4; // URCompositePopupButton::m_allowCycle
    uint16_t offClearableStaticText      = 0x240; // PWStaticText*
    uint16_t offClearableClearBtn        = 0x250; // PWPushButton*
    uint16_t offClearableText            = 0x260; // PWString
    uint16_t offInlineEditRect           = 0x30;  // PWInlineEditOptions::screenRect
    uint16_t offInlineEditFlags          = 0x48;  // PWInlineEditOptions::flags
    uint16_t offPwStringHeapPtr          = 0x08;
    uint16_t offPwStringLen              = 0x18;
    uint16_t offPwStringInlineBuf        = 0x20;
    uint16_t offPwWindowOsWin            = 0x20;
    uint16_t offPwOsWindowHwnd           = 0xd0;

    // Guards:
    GuardSpec guardLayerKeywordFieldCtor{};
    GuardSpec guardLayerKeywordFieldDtor{};
    GuardSpec guardLayerKeywordFieldOnDraw{};
    GuardSpec guardRunInlineEdit{};
    std::vector<GuardSpec> helperGuards;
};

inline bool ExtractSearchBoxPopupBinding(
    const HostProfileV2& profile,
    SearchBoxPopupBinding& out)
{
    out = SearchBoxPopupBinding{};
    const auto* mod = profile.Module("channelB.searchBoxPopup");
    if (!mod || !mod->verified) return false;

    auto reqRva = [&](const char* key, uint32_t& dst) -> bool {
        dst = mod->Rva(key);
        return dst != 0;
    };

    if (!reqRva("layerKeywordFieldCtor", out.rvaLayerKeywordFieldCtor) ||
        !reqRva("layerKeywordFieldDtor", out.rvaLayerKeywordFieldDtor) ||
        !reqRva("layerKeywordFieldOnDraw", out.rvaLayerKeywordFieldOnDraw) ||
        !reqRva("runInlineEdit", out.rvaRunInlineEdit) ||
        !reqRva("clearableBeginInlineEdit", out.rvaClearableBeginInlineEdit) ||
        !reqRva("layerKeywordFieldClearHistory", out.rvaLayerKeywordFieldClearHistory) ||
        !reqRva("layerKeywordFieldSyncPopup", out.rvaLayerKeywordFieldSyncPopup) ||
        !reqRva("popupEditCreate", out.rvaPopupEditCreate) ||
        !reqRva("popupEditGetEditBox", out.rvaPopupEditGetEditBox) ||
        !reqRva("popupEditExecuteModal", out.rvaPopupEditExecuteModal) ||
        !reqRva("editBoxGetLiveText", out.rvaEditBoxGetLiveText) ||
        !reqRva("editBoxSetLiveText", out.rvaEditBoxSetLiveText) ||
        !reqRva("editBoxSetText", out.rvaEditBoxSetText) ||
        !reqRva("popupBtnShowMenu", out.rvaPopupBtnShowMenu) ||
        !reqRva("windowClose", out.rvaWindowClose) ||
        !reqRva("viewInvalidate", out.rvaViewInvalidate) ||
        !reqRva("viewGetRect", out.rvaViewGetRect) ||
        !reqRva("viewIsVisible", out.rvaViewIsVisible) ||
        !reqRva("viewConvertRectToScreen", out.rvaViewConvertRectToScreen) ||
        !reqRva("viewGetWindow", out.rvaViewGetWindow) ||
        !reqRva("pwStrCtor", out.rvaPwStrCtor) ||
        !reqRva("pwStrDtor", out.rvaPwStrDtor) ||
        !reqRva("pwStrResize", out.rvaPwStrResize)) {
        return false;
    }

    if (const auto* dr = profile.DataRef("nativeWindowHandleGlobal")) {
        out.rvaNativeWindowHandleGlobal = dr->dataRva;
        if (dr->guard.len > 0) out.helperGuards.push_back(dr->guard);
    }
    if (!out.rvaNativeWindowHandleGlobal) {
        out.rvaNativeWindowHandleGlobal = mod->Rva("nativeWindowHandleGlobal");
    }
    if (!out.rvaNativeWindowHandleGlobal) return false;

    out.rvaVtURLayerKeywordField = profile.Vtable("URLayerKeywordField");
    out.rvaVtURClearableEditBox  = profile.Vtable("URClearableEditBox");
    if (!out.rvaVtURLayerKeywordField || !out.rvaVtURClearableEditBox) {
        return false;
    }

    auto optU16 = [&](const char* key, uint16_t& dst) {
        if (auto it = mod->intConstants.find(key); it != mod->intConstants.end() && it->second >= 0 && it->second <= 0xFFFF) {
            dst = static_cast<uint16_t>(it->second);
        }
    };
    optU16("offKeywordCurrentText", out.offKeywordCurrentText);
    optU16("offKeywordHistoryVec", out.offKeywordHistoryVec);
    optU16("offKeywordPopupBtn", out.offKeywordPopupBtn);
    optU16("offKeywordClearable", out.offKeywordClearable);
    optU16("offKeywordClearHistoryLabel", out.offKeywordClearHistoryLabel);
    optU16("offPopupBtnHasMenu", out.offPopupBtnHasMenu);
    optU16("offClearableStaticText", out.offClearableStaticText);
    optU16("offClearableClearBtn", out.offClearableClearBtn);
    optU16("offClearableText", out.offClearableText);
    optU16("offInlineEditRect", out.offInlineEditRect);
    optU16("offInlineEditFlags", out.offInlineEditFlags);
    out.offPwStringHeapPtr   = static_cast<uint16_t>(profile.Offset("PWString.heapPtr", 0x08));
    out.offPwStringLen       = static_cast<uint16_t>(profile.Offset("PWString.len", 0x18));
    out.offPwStringInlineBuf = static_cast<uint16_t>(profile.Offset("PWString.inlineBuf", 0x20));
    out.offPwWindowOsWin     = static_cast<uint16_t>(profile.Offset("PWWindow.osWin", 0x20));
    out.offPwOsWindowHwnd    = static_cast<uint16_t>(profile.Offset("PWOSWindow.hwnd", 0xd0));

    auto needHookGuard = [&](uint32_t rva, GuardSpec& dst) -> bool {
        const auto* g = FindGuardForRva(*mod, rva);
        if (!g || g->len < 12) return false;
        dst = *g;
        return true;
    };

    if (!needHookGuard(out.rvaLayerKeywordFieldCtor, out.guardLayerKeywordFieldCtor) ||
        !needHookGuard(out.rvaLayerKeywordFieldDtor, out.guardLayerKeywordFieldDtor) ||
        !needHookGuard(out.rvaLayerKeywordFieldOnDraw, out.guardLayerKeywordFieldOnDraw) ||
        !needHookGuard(out.rvaRunInlineEdit, out.guardRunInlineEdit)) {
        return false;
    }

    const uint32_t hookRvas[] = {
        out.rvaLayerKeywordFieldCtor,
        out.rvaLayerKeywordFieldDtor,
        out.rvaLayerKeywordFieldOnDraw,
        out.rvaRunInlineEdit,
    };
    for (const auto& g : mod->guards) {
        bool isHook = false;
        for (uint32_t hr : hookRvas) {
            if (g.rva == hr) { isHook = true; break; }
        }
        // Never guard popupBtnShowMenu in SearchBoxPopup (BlendModePreview hooks it on <5.2.0)
        if (!isHook && g.rva != out.rvaPopupBtnShowMenu) {
            out.helperGuards.push_back(g);
        }
    }

    out.present = true;
    return true;
}

// ============================================================================
// Batch 5A: channelB.colorMix (Enhanced Vivid & Deep Brush Color Mixing Modes)
// ============================================================================
struct ColorMixBinding {
    bool     present = false;
    bool     isUdmHost = false;

    // UI Dropdown Hooks (Tool Property + Sub Tool Detail):
    uint32_t rvaToolPropPopupSetItems    = 0;
    uint32_t rvaToolPropPopupSetItemsAlt = 0; // Optional secondary popup setter on CSP 5.2.0
    uint32_t rvaToolPropPopupSetSelected = 0;
    uint32_t rvaToolPropPopupGetSelected = 0;

    // UI Dropdown Helpers:
    uint32_t rvaOptionItem48Realloc      = 0;
    uint32_t rvaPopupButtonGetSelected   = 0;
    uint32_t rvaPopupButtonSetSelected   = 0;

    // Native CheckBox ("通常化透明像素") Hooks & Helpers (100% universal across 5.2.0 / 5.1.5 / UDM 4.0.5):
    uint32_t rvaGetOrderedPropList       = 0;
    uint32_t rvaGetPropDescMap           = 0;
    uint32_t rvaToolPropCheckBoxOnChanged = 0;
    uint32_t rvaCheckBoxSetChecked       = 0;
    uint32_t rvaCheckBoxGetChecked       = 0;
    uint32_t rvaToolPropRowMapGet        = 0;
    uint32_t rvaToolPropRowGetCtrl       = 0;
    uint32_t rvaToolPropRowSetEnabled1   = 0;
    uint32_t rvaToolPropRowSetEnabled2   = 0;

    // Reused from channelB.brushSizeHud:
    uint32_t rvaToolMgrGetInstance       = 0;
    uint32_t rvaToolMgrGetSubTool        = 0;
    uint32_t rvaSubToolHasProperty       = 0;
    uint32_t rvaToolMgrGetPropInt        = 0;
    uint32_t rvaToolMgrGetPropUInt       = 0;
    uint32_t rvaToolMgrSetPropInt        = 0;

    // Reused from channelB.menu:
    uint32_t rvaOperatorNew              = 0;
    uint32_t rvaSharedCreateControl      = 0;
    uint32_t rvaPwStringInit             = 0;
    uint32_t rvaPwStringResize           = 0;
    uint32_t rvaPwStringDestroy          = 0;

    // CPU Wet-Mix Row Hooks (zero collision with channelA.brushLab! Bypassed automatically when GPU WetM2/WetM3 runs):
    uint32_t rvaMixMode2                 = 0;
    uint32_t rvaMixMode3                 = 0;

    // Reused from channelA.brushLab (read-only anchor to dynamically resolve StrokeToLayer + AccessorMoveTo 1-of-1):
    uint32_t rvaStrokeFlushFinish        = 0;

    // DataRef: host main window HWND global
    uint32_t rvaNativeWindowHandleGlobal = 0;

    // Struct offsets:
    uint16_t offPropDescId               = 0x00;
    uint16_t offPropDescOptionsVec       = 0x98;
    uint16_t offSubToolNodeWeak          = 0x30;
    uint16_t offNodeUuid                 = 0x80;
    uint16_t offNodeName                 = 0x90;
    uint16_t offPwStringHeapPtr          = 0x08;
    uint16_t offPwStringLen              = 0x18;
    uint16_t offPwStringInlineBuf        = 0x20;

    // Guards:
    GuardSpec guardToolPropPopupSetItems{};
    bool      hasGuardToolPropPopupSetItemsAlt = false;
    GuardSpec guardToolPropPopupSetItemsAlt{};
    GuardSpec guardToolPropPopupSetSelected{};
    GuardSpec guardToolPropPopupGetSelected{};
    bool      hasGuardMixMode2 = false;
    GuardSpec guardMixMode2{};
    bool      hasGuardMixMode3 = false;
    GuardSpec guardMixMode3{};
    bool      hasNativeCheckBoxUi = false;
    GuardSpec guardGetOrderedPropList{};
    GuardSpec guardGetPropDescMap{};
    GuardSpec guardToolPropCheckBoxOnChanged{};
    bool      hasGuardToolPropRowSetEnabled1 = false;
    GuardSpec guardToolPropRowSetEnabled1{};
    bool      hasGuardToolPropRowSetEnabled2 = false;
    GuardSpec guardToolPropRowSetEnabled2{};
    std::vector<GuardSpec> helperGuards;
};

inline bool ExtractColorMixBinding(
    const HostProfileV2& profile,
    ColorMixBinding& out)
{
    out = ColorMixBinding{};
    const auto* mod = profile.Module("channelB.colorMix");
    if (!mod || !mod->verified) return false;
    const auto* bsh = profile.Module("channelB.brushSizeHud");
    const auto* menu = profile.Module("channelB.menu");
    if (!bsh || !bsh->verified || !menu || !menu->verified) return false;

    auto reqMod = [](const ModuleProfile* m, const char* key, uint32_t& dst) -> bool {
        dst = m->Rva(key);
        return dst != 0;
    };

    if (!reqMod(mod, "toolPropPopupSetItems", out.rvaToolPropPopupSetItems) ||
        !reqMod(mod, "toolPropPopupSetSelected", out.rvaToolPropPopupSetSelected) ||
        !reqMod(mod, "toolPropPopupGetSelected", out.rvaToolPropPopupGetSelected) ||
        !reqMod(mod, "optionItem48Realloc", out.rvaOptionItem48Realloc) ||
        !reqMod(mod, "popupButtonGetSelected", out.rvaPopupButtonGetSelected) ||
        !reqMod(mod, "popupButtonSetSelected", out.rvaPopupButtonSetSelected)) {
        return false;
    }
    out.rvaToolPropPopupSetItemsAlt = mod->Rva("toolPropPopupSetItemsAlt");
    out.rvaMixMode2 = mod->Rva("mixMode2");
    out.rvaMixMode3 = mod->Rva("mixMode3");

    out.rvaGetOrderedPropList        = mod->Rva("getOrderedPropList");
    out.rvaGetPropDescMap            = mod->Rva("getPropDescMap");
    out.rvaToolPropCheckBoxOnChanged = mod->Rva("toolPropCheckBoxOnChanged");
    out.rvaCheckBoxSetChecked        = mod->Rva("checkBoxSetChecked");
    out.rvaCheckBoxGetChecked        = mod->Rva("checkBoxGetChecked");
    out.rvaToolPropRowMapGet         = mod->Rva("toolPropRowMapGet");
    out.rvaToolPropRowGetCtrl        = mod->Rva("toolPropRowGetCtrl");
    out.rvaToolPropRowSetEnabled1    = mod->Rva("toolPropRowSetEnabled1");
    out.rvaToolPropRowSetEnabled2    = mod->Rva("toolPropRowSetEnabled2");

    if (!reqMod(bsh, "toolMgrGetInstance", out.rvaToolMgrGetInstance) ||
        !reqMod(bsh, "toolMgrGetSubTool", out.rvaToolMgrGetSubTool) ||
        !reqMod(bsh, "subToolHasProperty", out.rvaSubToolHasProperty) ||
        !reqMod(bsh, "toolMgrGetPropInt", out.rvaToolMgrGetPropInt) ||
        !reqMod(bsh, "toolMgrSetPropInt", out.rvaToolMgrSetPropInt)) {
        return false;
    }
    out.rvaToolMgrGetPropUInt = bsh->Rva("toolMgrGetPropUInt");

    if (!reqMod(menu, "operatorNew", out.rvaOperatorNew) ||
        !reqMod(menu, "sharedCreateControl", out.rvaSharedCreateControl) ||
        !reqMod(menu, "pwStringInit", out.rvaPwStringInit) ||
        !reqMod(menu, "pwStringResize", out.rvaPwStringResize) ||
        !reqMod(menu, "pwStringDestroy", out.rvaPwStringDestroy)) {
        return false;
    }

    if (const auto* blMod = profile.Module("channelA.brushLab"); blMod && blMod->verified) {
        out.rvaStrokeFlushFinish = blMod->Rva("Vram.StrokeFlushFinish");
    }

    if (const auto* dr = profile.DataRef("nativeWindowHandleGlobal")) {
        out.rvaNativeWindowHandleGlobal = dr->dataRva;
        if (dr->guard.len > 0) out.helperGuards.push_back(dr->guard);
    }
    if (!out.rvaNativeWindowHandleGlobal) {
        out.rvaNativeWindowHandleGlobal = bsh->Rva("nativeWindowHandleGlobal");
    }
    if (!out.rvaNativeWindowHandleGlobal) return false;

    out.isUdmHost = (profile.host.family == HostFamily::UdmPro ||
                     profile.host.family == HostFamily::UdmEx);

    auto optU16 = [&](const char* key, uint16_t& dst) {
        if (auto it = mod->intConstants.find(key);
            it != mod->intConstants.end() && it->second >= 0 && it->second <= 0xFFFF) {
            dst = static_cast<uint16_t>(it->second);
        }
    };
    optU16("offPropDescId", out.offPropDescId);
    optU16("offPropDescOptionsVec", out.offPropDescOptionsVec);
    optU16("offSubToolNodeWeak", out.offSubToolNodeWeak);
    optU16("offNodeUuid", out.offNodeUuid);
    optU16("offNodeName", out.offNodeName);
    out.offPwStringHeapPtr   = static_cast<uint16_t>(profile.Offset("PWString.heapPtr", 0x08));
    out.offPwStringLen       = static_cast<uint16_t>(profile.Offset("PWString.len", 0x18));
    out.offPwStringInlineBuf = static_cast<uint16_t>(profile.Offset("PWString.inlineBuf", 0x20));

    auto needHookGuard = [&](uint32_t rva, GuardSpec& dst) -> bool {
        const auto* g = FindGuardForRva(*mod, rva);
        if (!g || g->len < 12) return false;
        dst = *g;
        return true;
    };

    if (!needHookGuard(out.rvaToolPropPopupSetItems, out.guardToolPropPopupSetItems) ||
        !needHookGuard(out.rvaToolPropPopupSetSelected, out.guardToolPropPopupSetSelected) ||
        !needHookGuard(out.rvaToolPropPopupGetSelected, out.guardToolPropPopupGetSelected)) {
        return false;
    }
    if (out.rvaToolPropPopupSetItemsAlt) {
        if (needHookGuard(out.rvaToolPropPopupSetItemsAlt, out.guardToolPropPopupSetItemsAlt)) {
            out.hasGuardToolPropPopupSetItemsAlt = true;
        } else {
            out.rvaToolPropPopupSetItemsAlt = 0;
        }
    }
    if (out.rvaMixMode2) {
        if (needHookGuard(out.rvaMixMode2, out.guardMixMode2)) {
            out.hasGuardMixMode2 = true;
        } else {
            out.rvaMixMode2 = 0;
        }
    }
    if (out.rvaMixMode3) {
        if (needHookGuard(out.rvaMixMode3, out.guardMixMode3)) {
            out.hasGuardMixMode3 = true;
        } else {
            out.rvaMixMode3 = 0;
        }
    }

    if (out.rvaGetOrderedPropList && out.rvaGetPropDescMap && out.rvaToolPropCheckBoxOnChanged &&
        out.rvaCheckBoxSetChecked && out.rvaCheckBoxGetChecked &&
        out.rvaToolPropRowMapGet && out.rvaToolPropRowGetCtrl &&
        out.rvaToolPropRowSetEnabled1 && out.rvaToolPropRowSetEnabled2) {
        if (needHookGuard(out.rvaGetOrderedPropList, out.guardGetOrderedPropList) &&
            needHookGuard(out.rvaGetPropDescMap, out.guardGetPropDescMap) &&
            needHookGuard(out.rvaToolPropCheckBoxOnChanged, out.guardToolPropCheckBoxOnChanged)) {
            out.hasNativeCheckBoxUi = true;
            if (needHookGuard(out.rvaToolPropRowSetEnabled1, out.guardToolPropRowSetEnabled1)) {
                out.hasGuardToolPropRowSetEnabled1 = true;
            }
            if (needHookGuard(out.rvaToolPropRowSetEnabled2, out.guardToolPropRowSetEnabled2)) {
                out.hasGuardToolPropRowSetEnabled2 = true;
            }
        }
    }

    for (const auto& g : mod->guards) {
        if (g.rva != out.rvaToolPropPopupSetItems &&
            g.rva != out.rvaToolPropPopupSetSelected &&
            g.rva != out.rvaToolPropPopupGetSelected &&
            (!out.hasGuardToolPropPopupSetItemsAlt || g.rva != out.rvaToolPropPopupSetItemsAlt) &&
            (!out.hasGuardMixMode2 || g.rva != out.rvaMixMode2) &&
            (!out.hasGuardMixMode3 || g.rva != out.rvaMixMode3) &&
            (!out.hasNativeCheckBoxUi || (g.rva != out.rvaGetOrderedPropList &&
                                          g.rva != out.rvaGetPropDescMap &&
                                          g.rva != out.rvaToolPropCheckBoxOnChanged)) &&
            (!out.hasGuardToolPropRowSetEnabled1 || g.rva != out.rvaToolPropRowSetEnabled1) &&
            (!out.hasGuardToolPropRowSetEnabled2 || g.rva != out.rvaToolPropRowSetEnabled2)) {
            out.helperGuards.push_back(g);
        }
    }

    out.present = true;
    return true;
}

// ============================================================================
// Optional Extension of channelB.menu: Triglav filter plugin menu reorganization
// (moves 流畅调色 out of 滤镜 into top-level 滤镜++ right of 滤镜 with 模糊 submenu)
// Kept in ChannelBBindings.h so HostProfileV2.h ABI remains completely untouched.
// ============================================================================
struct FilterPluginMenuBinding {
    bool      present = false;
    uint32_t  rvaBuildFilterPluginMenu = 0;
    uint32_t  filterItemId = 0;
    GuardSpec guardBuildFilterPluginMenu{};
};

inline bool ExtractFilterPluginMenuBinding(
    const HostProfileV2& profile,
    FilterPluginMenuBinding& out)
{
    out = FilterPluginMenuBinding{};
    const auto* mod = profile.Module("channelB.menu");
    if (!mod || !mod->verified) return false;
    out.rvaBuildFilterPluginMenu = mod->Rva("buildFilterPluginMenu");
    if (!out.rvaBuildFilterPluginMenu) return false;
    const auto* g = FindGuardForRva(*mod, out.rvaBuildFilterPluginMenu);
    if (!g || g->len < 12) return false;
    out.guardBuildFilterPluginMenu = *g;
    out.filterItemId = static_cast<uint32_t>(profile.Resource("mainMenuFilterItemId", 0u));
    out.present = true;
    return true;
}

} // namespace CspProfileV2
