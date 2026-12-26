#include "WorkTimeSettings.cpp"
#include "TestAssert.h"
#include "ToolPlusAboutContent.h"
#include <cstdio>
void CspIdleLog(const char*){}
bool InitializeCspPlusMenu(void*){return true;}
static std::vector<SmoothFilterCategoryStatus> gTestLoadedFilterCategories;
std::vector<SmoothFilterCategoryStatus> GetLoadedSmoothFilterCategories(){return gTestLoadedFilterCategories;}
static bool gTestDualFilterMenu=false;
bool IsDualFilterMenuEnabled() noexcept {return gTestDualFilterMenu;}
LayerLabel::Style GetLayerLabelStyle(){return LayerLabel::DefaultStyle(false);}
bool SaveLayerLabelStyle(const LayerLabel::Style&){return true;}
const wchar_t* EnsureLayerLabelSlotEditorClass(HMODULE){return L"STATIC";}
void DrawLayerLabelPreview(const DRAWITEMSTRUCT*,const LayerLabelUiBridge*){}
namespace VhsvModule {
void Prepare(const wchar_t*,bool) noexcept {}
bool Available() noexcept {return false;}
bool Requested() noexcept {return false;}
bool Active() noexcept {return false;}
const wchar_t* LastError() noexcept {return L"";}
bool SetEnabled(bool value) noexcept {return !value;}
void CommitPreference(bool) noexcept {}
}
namespace CanvasFlipModule {
static bool cfAvailable=true,cfRequested=true,cfActive=true;
static PivotMode cfRequestedPivot=PivotMode::SmartCenter,cfActivePivot=PivotMode::SmartCenter;
static uint32_t cfRequestedHoldMs=kDefaultHoldIntervalMs,cfActiveHoldMs=kDefaultHoldIntervalMs;
void Prepare(const wchar_t* ini,bool) noexcept {
    cfRequested=(!ini||!*ini)?true:(GetPrivateProfileIntW(L"CanvasFlip",L"Enabled",1,ini)!=0);
    PivotMode mode=PivotMode::SmartCenter;
    if(ini&&*ini){
        const int explicitMode=static_cast<int>(GetPrivateProfileIntW(L"CanvasFlip",L"PivotMode",-1,ini));
        if(explicitMode==static_cast<int>(PivotMode::BrushCursor))mode=PivotMode::BrushCursor;
        else if(explicitMode==static_cast<int>(PivotMode::WindowCenter))mode=PivotMode::WindowCenter;
        else if(explicitMode==static_cast<int>(PivotMode::SmartCenter))mode=PivotMode::SmartCenter;
        else mode=(GetPrivateProfileIntW(L"CanvasFlip",L"FlipAroundBrush",0,ini)!=0)?PivotMode::BrushCursor:PivotMode::SmartCenter;
    }
    cfRequestedPivot=mode;
    uint32_t holdMs=kDefaultHoldIntervalMs;
    if(ini&&*ini){
        wchar_t buf[32]{};
        if(GetPrivateProfileStringW(L"CanvasFlip",L"HoldIntervalMs",L"",buf,_countof(buf),ini)>0){
            uint32_t parsed=0;
            if(ParseFlipHoldIntervalMs(buf,parsed))holdMs=parsed;
        }
    }
    cfRequestedHoldMs=holdMs;
    cfActive=cfAvailable&&cfRequested;
    cfActivePivot=cfRequestedPivot;
    cfActiveHoldMs=cfRequestedHoldMs;
}
bool InitializeHooks(void*) noexcept {return false;}
bool Available() noexcept {return cfAvailable;}
bool Requested() noexcept {return cfRequested;}
bool Active() noexcept {return cfAvailable&&cfActive;}
Settings GetSettings() noexcept {return Settings{cfRequested,cfRequestedPivot,cfRequestedHoldMs};}
PivotMode GetPivotMode() noexcept {return cfRequestedPivot;}
uint32_t GetHoldIntervalMs() noexcept {return cfRequestedHoldMs;}
bool SetEnabled(bool value) noexcept {if(!cfAvailable)return !value;cfActive=value;return true;}
bool SetPivotMode(PivotMode mode) noexcept {if(!cfAvailable)return mode==PivotMode::SmartCenter;cfActivePivot=mode;return true;}
bool SetHoldIntervalMs(uint32_t ms) noexcept {if(!cfAvailable)return ms==kDefaultHoldIntervalMs;cfActiveHoldMs=(ms>kMaxHoldIntervalMs)?kMaxHoldIntervalMs:ms;return true;}
void CommitPreference(bool value) noexcept {cfRequested=value;}
void CommitPivotMode(PivotMode mode) noexcept {cfRequestedPivot=mode;}
void CommitHoldIntervalMs(uint32_t ms) noexcept {cfRequestedHoldMs=(ms>kMaxHoldIntervalMs)?kMaxHoldIntervalMs:ms;}
void BeginEditRotateFlip(int) noexcept {}
void EndEditRotateFlip(bool) noexcept {}
void CancelPendingEditRotateFlip() noexcept {}
bool AllowShortcutFlip() noexcept {return true;}
void Shutdown() noexcept {cfActive=false;}
}
namespace HistoryModule {
static bool stubAvailable=true,stubRequested=false,stubActive=false;
void Prepare(const wchar_t* ini,bool) noexcept {
    stubRequested=(ini&&*ini)?(GetPrivateProfileIntW(L"History",L"SkipCanvasRotateFlip",0,ini)!=0):false;
    stubActive=stubAvailable&&stubRequested;
}
bool InitializeHooks(void*) noexcept {return false;}
bool Available() noexcept {return stubAvailable;}
Settings GetSettings() noexcept {return Settings{stubRequested};}
bool SetSkipCanvasRotateFlip(bool enabled) noexcept {
    if(!stubAvailable)return !enabled;
    stubActive=enabled;
    return true;
}
void CommitPreference(bool enabled) noexcept {stubRequested=enabled;}
void Shutdown() noexcept {stubActive=false;}
}
namespace ScrollbarHideModule {
static bool shAvailable=true,shRequested=true,shActive=true;
static std::wstring shHiddenRaw;
void Prepare(const wchar_t* ini,bool) noexcept {
    shRequested=(!ini||!*ini)?true:(GetPrivateProfileIntW(L"ScrollbarHide",L"Enabled",1,ini)!=0);
    wchar_t buf[1024]{};
    if(ini&&*ini)GetPrivateProfileStringW(L"ScrollbarHide",L"HiddenPalettes",L"",buf,1024,ini);
    shHiddenRaw=buf;
    shActive=shAvailable&&shRequested;
}
bool InitializeHooks(void*) noexcept {return false;}
bool Available() noexcept {return shAvailable;}
bool Requested() noexcept {return shRequested;}
bool Active() noexcept {return shAvailable&&shActive;}
bool SetEnabled(bool value) noexcept {if(!shAvailable)return !value;shActive=value;return true;}
void CommitPreference(bool value) noexcept {shRequested=value;}
void Shutdown() noexcept {shActive=false;}
}
namespace MixPaletteModule {
static bool mpAvailable=true,mpRequested=true,mpActive=true;
void Prepare(const wchar_t* ini,bool) noexcept {
    mpRequested=(!ini||!*ini)?true:(GetPrivateProfileIntW(L"MixPalette",L"Enabled",1,ini)!=0);
    mpActive=mpAvailable&&mpRequested;
}
bool InitializeHooks(void*) noexcept {return false;}
bool Available() noexcept {return mpAvailable;}
bool Requested() noexcept {return mpRequested;}
bool Active() noexcept {return mpAvailable&&mpActive;}
bool SetEnabled(bool value) noexcept {if(!mpAvailable)return !value;mpActive=value;return true;}
void CommitPreference(bool value) noexcept {mpRequested=value;}
bool TryHandleExecute(std::uint32_t) noexcept {return false;}
bool TryHandleDispatch(std::uint32_t,bool,bool*) noexcept {return false;}
void Shutdown() noexcept {mpActive=false;}
}
namespace BlendModePreviewModule {
static bool bmAvailable=true,bmRequested=true,bmActive=true;
void Prepare(const wchar_t* ini,bool) noexcept {
    bmRequested=(!ini||!*ini)?true:(GetPrivateProfileIntW(L"BlendModePreview",L"Enabled",1,ini)!=0);
    bmActive=bmAvailable&&bmRequested;
}
bool InitializeHooks(void*) noexcept {return false;}
bool Available() noexcept {return bmAvailable;}
bool Requested() noexcept {return bmRequested;}
bool Active() noexcept {return bmAvailable&&bmActive;}
bool SetEnabled(bool value) noexcept {if(!bmAvailable)return !value;bmActive=value;return true;}
void CommitPreference(bool value) noexcept {bmRequested=value;}
void Shutdown() noexcept {bmActive=false;}
}
namespace BrushSizeHudModule {
static bool hudAvailable=true;
static BrushSizeHudMath::Config hudCfg=BrushSizeHudMath::DefaultConfig();
void Prepare(const wchar_t* ini,bool) noexcept {
    BrushSizeHudMath::Config c=BrushSizeHudMath::DefaultConfig();
    if(ini&&*ini){
        c.enabled=GetPrivateProfileIntW(L"BrushSizeHud",L"Enabled",1,ini)!=0;
        c.itemMask=static_cast<uint32_t>(GetPrivateProfileIntW(L"BrushSizeHud",L"ItemsMask",static_cast<INT>(BrushSizeHudMath::kDefaultItemMask),ini));
        c.anchor=static_cast<BrushSizeHudMath::AnchorPos>(GetPrivateProfileIntW(L"BrushSizeHud",L"Anchor",static_cast<INT>(BrushSizeHudMath::kDefaultAnchor),ini));
        wchar_t oxBuf[32]{},oyBuf[32]{};
        GetPrivateProfileStringW(L"BrushSizeHud",L"OffsetX",L"",oxBuf,_countof(oxBuf),ini);
        GetPrivateProfileStringW(L"BrushSizeHud",L"OffsetY",L"",oyBuf,_countof(oyBuf),ini);
        c.offsetX=BrushSizeHudMath::ParseIniOffsetPx(oxBuf,BrushSizeHudMath::kDefaultOffsetX);
        c.offsetY=BrushSizeHudMath::ParseIniOffsetPx(oyBuf,BrushSizeHudMath::kDefaultOffsetY);
        c.triggerMods=static_cast<uint32_t>(GetPrivateProfileIntW(L"BrushSizeHud",L"TriggerMods",static_cast<INT>(BrushSizeHudMath::kDefaultTriggerMods),ini));
        c.tipColorPreview=GetPrivateProfileIntW(L"BrushSizeHud",L"TipColorPreview",0,ini)!=0;
    }
    hudCfg=BrushSizeHudMath::SanitizeConfig(c);
}
bool InitializeHooks(void*,const CspProfileV2::BrushSizeHudBinding*) noexcept {return false;}
bool Available() noexcept {return hudAvailable;}
bool ToggleFromShortcut() noexcept {return hudAvailable;}
BrushSizeHudMath::Config GetConfig() noexcept {return hudCfg;}
bool SetConfig(const BrushSizeHudMath::Config& cfg,bool) noexcept {if(!hudAvailable)return false;hudCfg=BrushSizeHudMath::SanitizeConfig(cfg);return true;}
bool SaveConfigToIni(const BrushSizeHudMath::Config&) noexcept {return true;}
void Shutdown() noexcept {}
}
namespace NavigatorPreviewModule {
static bool npAvailable=true,npRequested=true,npActive=true;
static NavigatorPreviewMath::Config npCfg=NavigatorPreviewMath::DefaultConfig();
void Prepare(const wchar_t* ini,bool) noexcept {
    npRequested=(!ini||!*ini)?true:(GetPrivateProfileIntW(L"NavigatorPreview",L"Enabled",1,ini)!=0);
    npActive=npAvailable&&npRequested;
    npCfg.enabled=npRequested;
}
bool InitializeHooks(unsigned char*,const CspProfileV2::NavigatorPreviewBinding*) noexcept {return false;}
bool Available() noexcept {return npAvailable;}
bool Requested() noexcept {return npRequested;}
bool Active() noexcept {return npAvailable&&npActive;}
bool Supported() noexcept {return npAvailable;}
bool Enabled() noexcept {return npRequested;}
NavigatorPreviewMath::Config GetConfig() noexcept {return npCfg;}
bool SetEnabled(bool value) noexcept {if(!npAvailable)return !value;npActive=value;npCfg.enabled=value;return true;}
void CommitPreference(bool value) noexcept {npRequested=value;npCfg.enabled=value;}
void SetGrayscalePreview(bool on) noexcept {npCfg.grayscalePreview=on;}
void SetColorProfilePreview(bool on) noexcept {npCfg.colorProfilePreview=on;}
void ReloadFromIni() noexcept {}
void SaveToIni(const NavigatorPreviewMath::Config&) noexcept {}
void Shutdown() noexcept {npActive=false;}
}
namespace SearchBoxPopupModule {
static bool sbAvailable=true,sbRequested=true,sbActive=true;
static SearchBoxPopupMath::Config sbCfg=SearchBoxPopupMath::DefaultConfig();
void Prepare(const wchar_t* ini,bool) noexcept {
    sbRequested=(!ini||!*ini)?true:(GetPrivateProfileIntW(L"SearchBoxPopup",L"Enabled",1,ini)!=0);
    sbActive=sbAvailable&&sbRequested;
    sbCfg.enabled=sbRequested;
}
bool InitializeHooks(unsigned char*,const CspProfileV2::SearchBoxPopupBinding*) noexcept {return false;}
bool Available() noexcept {return sbAvailable;}
bool Requested() noexcept {return sbRequested;}
bool Active() noexcept {return sbAvailable&&sbActive;}
bool Supported() noexcept {return sbAvailable;}
bool Enabled() noexcept {return sbRequested;}
SearchBoxPopupMath::Config GetConfig() noexcept {return sbCfg;}
bool SetEnabled(bool value) noexcept {if(!sbAvailable)return !value;sbActive=value;sbCfg.enabled=value;return true;}
void CommitPreference(bool value) noexcept {sbRequested=value;sbCfg.enabled=value;}
void SetConfig(const SearchBoxPopupMath::Config& c) noexcept {sbCfg=c;}
void ReloadFromIni() noexcept {}
void SaveToIni(const SearchBoxPopupMath::Config&) noexcept {}
void Shutdown() noexcept {sbActive=false;}
}
namespace ColorMixModule {
static bool s2Available=true,s2Requested=true,s2Active=true;
void Prepare(const wchar_t* ini,bool) noexcept {
    s2Requested=(!ini||!*ini)?true:(GetPrivateProfileIntW(L"ColorMix",L"Enabled",1,ini)!=0);
    s2Active=s2Available&&s2Requested;
}
bool InitializeHooks(unsigned char*,const CspProfileV2::ColorMixBinding*) noexcept {return false;}
bool Available() noexcept {return s2Available;}
bool Requested() noexcept {return s2Requested;}
bool Active() noexcept {return s2Available&&s2Active;}
bool Supported() noexcept {return s2Available;}
bool Enabled() noexcept {return s2Requested;}
bool SetEnabled(bool value) noexcept {if(!s2Available)return !value;s2Active=value;return true;}
void CommitPreference(bool value) noexcept {s2Requested=value;}
uint32_t GetActivePaintMode() noexcept {return 0;}
void SetBrushLabGpuActive(bool) noexcept {}
void Shutdown() noexcept {s2Active=false;}
}
namespace TonalSmoothModule {
static bool tsAvailable=true,tsRequested=true,tsActive=true;
bool ResolveHostTargets(const uint8_t*,ResolvedTargets&) noexcept {return false;}
bool Initialize(unsigned char*,const wchar_t*) noexcept {return false;}
void Shutdown() noexcept {tsActive=false;}
bool Available() noexcept {return tsAvailable;}
bool Requested() noexcept {return tsRequested;}
bool Active() noexcept {return tsAvailable&&tsActive;}
bool Enabled() noexcept {return tsActive;}
bool SetEnabled(bool value) noexcept {if(!tsAvailable)return !value;tsActive=value;return true;}
void CommitPreference(bool value) noexcept {tsRequested=value;}
void ReloadFromIni() noexcept {}
}
namespace NativeFilterPassModule {
static bool nfpActive=false;
bool Initialize(HMODULE,unsigned char*,const wchar_t*){return false;}
void Shutdown() noexcept {nfpActive=false;}
bool IsActive() noexcept {return nfpActive;}
int InstalledHookCount() noexcept {return nfpActive?12:0;}
}
static void CheckFunctionControls(const char* hostHash){
    CspPlus::UiLanguage::SetMode(CspPlus::UiLanguage::Mode::ZhCN);
    { const bool _csp_ok = static_cast<bool>(CspHost::Select(hostHash)); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspHost::Select(hostHash)"); }auto layout=GetFunctionLayout();
    CSPPLUS_REQUIRE(layout.count==12&&layout.groupCount==4&&layout.windowHeight<=490);
    uint32_t shown=0;unsigned autoActionCount=0;
    for(size_t i=0;i<layout.count;++i){
        const auto& c=layout.controls[i];CSPPLUS_REQUIRE(!(shown&c.bit));shown|=c.bit;
        CSPPLUS_REQUIRE(c.x>=38&&c.x+c.width<=446);
        for(size_t j=0;j<i;++j){const auto& other=layout.controls[j];CSPPLUS_REQUIRE(c.id!=other.id);
            CSPPLUS_REQUIRE(c.x+c.width<=other.x||other.x+other.width<=c.x||c.y+layout.rowHeight<=other.y||other.y+layout.rowHeight<=c.y);
        }
        unsigned contained=0;
        for(size_t j=0;j<layout.groupCount;++j){const auto& g=layout.groups[j];
            if(c.y>=g.y+19&&c.y+layout.rowHeight<=g.y+g.height){++contained;
                if(std::wstring(g.title)==L"自动动作"){CSPPLUS_REQUIRE(c.bit==CspFeatures::ApplyEffects);++autoActionCount;}
            }
        }
        CSPPLUS_REQUIRE(contained==1);
    }
    constexpr uint32_t kAllDisplayed=(CspFeatures::All&~CspFeatures::SmoothBrush)|VhsvModule::Feature|CanvasFlipModule::Feature|ScrollbarHideModule::Feature|MixPaletteModule::Feature|BlendModePreviewModule::Feature|NavigatorPreviewModule::Feature|SearchBoxPopupModule::Feature|ColorMixModule::Feature|TonalSmoothModule::Feature;
    CSPPLUS_REQUIRE(shown==kAllDisplayed&&autoActionCount==1);
    CSPPLUS_REQUIRE((shown&CspFeatures::SmoothBrush)==0);
    CSPPLUS_REQUIRE(std::wstring(layout.controls[0].label)==L"色调调整流畅化");
    CSPPLUS_REQUIRE(layout.controls[0].bit==kTonalSmoothUnifiedMask);
    CSPPLUS_REQUIRE(std::wstring(layout.groups[0].title)==L"视觉优化");
    CSPPLUS_REQUIRE(std::wstring(layout.groups[2].title)==L"更好的...");
    CSPPLUS_REQUIRE(std::wstring(layout.groups[3].title)==L"性能优化");
    for(size_t g=1;g<layout.groupCount;++g){
        CSPPLUS_REQUIRE(layout.groups[g].y>=layout.groups[g-1].y+layout.groups[g-1].height+4);
    }
    for(const auto& control:cspFunctionControls)if(control.bit==ScrollbarHideModule::Feature){
        CSPPLUS_REQUIRE(control.y>=layout.groups[0].y+19&&control.y+layout.rowHeight<=layout.groups[0].y+layout.groups[0].height);
        CSPPLUS_REQUIRE(std::wstring(control.label)==L"隐藏面板滚动条");
    }
    for(const auto& control:cspFunctionControls)if(control.bit==BlendModePreviewModule::Feature){
        CSPPLUS_REQUIRE(control.y>=layout.groups[0].y+19&&control.y+layout.rowHeight<=layout.groups[0].y+layout.groups[0].height);
        CSPPLUS_REQUIRE(std::wstring(control.label)==L"混合模式悬停预览");
    }
    for(const auto& control:cspFunctionControls)if(control.bit==VhsvModule::Feature||control.bit==CanvasFlipModule::Feature||control.bit==MixPaletteModule::Feature||control.bit==NavigatorPreviewModule::Feature||control.bit==SearchBoxPopupModule::Feature||control.bit==ColorMixModule::Feature)
        CSPPLUS_REQUIRE(control.y>=layout.groups[2].y+19&&control.y+layout.rowHeight<=layout.groups[2].y+layout.groups[2].height);
    for(const auto& control:cspFunctionControls)if(control.bit==CanvasFlipModule::Feature)
        CSPPLUS_REQUIRE(std::wstring(control.label)==L"智能翻转");
    for(const auto& control:cspFunctionControls)if(control.bit==MixPaletteModule::Feature)
        CSPPLUS_REQUIRE(std::wstring(control.label)==L"混色操作统一");
    for(const auto& control:cspFunctionControls)if(control.bit==NavigatorPreviewModule::Feature)
        CSPPLUS_REQUIRE(std::wstring(control.label)==L"导航器增强");
    for(const auto& control:cspFunctionControls)if(control.bit==SearchBoxPopupModule::Feature)
        CSPPLUS_REQUIRE(std::wstring(control.label)==L"窄搜索框浮窗展开");
    for(const auto& control:cspFunctionControls)if(control.bit==ColorMixModule::Feature)
        CSPPLUS_REQUIRE(std::wstring(control.label)==L"混合模式增强");
    // 性能优化 group: >=19px header clearance (never squeezes title), 1 single consolidated 流畅滤镜 status row & >=4px gap above 功能说明!
    const auto& gPerf=layout.groups[layout.groupCount-1];
    CSPPLUS_REQUIRE(layout.filterY>=gPerf.y+19&&layout.filterY+20<=gPerf.y+gPerf.height);
    CSPPLUS_REQUIRE(layout.tipGroupY>=gPerf.y+gPerf.height+4);
    CSPPLUS_REQUIRE(layout.tipY>=layout.tipGroupY+19&&layout.tipY+layout.tipH<=layout.tipGroupY+layout.tipGroupH-3);
    CSPPLUS_REQUIRE(layout.errorY>=layout.tipGroupY+layout.tipGroupH+2);
    CSPPLUS_REQUIRE(layout.errorY+30<=layout.bodyHeight&&layout.bodyHeight+34<=layout.windowHeight);
    // Measure using the same system message font as production, at common DPI
    // scales. No font or checkbox shrinking is used to make two columns fit.
    auto dc=CreateCompatibleDC(nullptr);CSPPLUS_REQUIRE(dc);
    for(unsigned dpi:{96u,120u,144u,192u}){
        NONCLIENTMETRICSW metrics{sizeof(metrics)};{ const bool _csp_ok = static_cast<bool>(SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS,sizeof(metrics),&metrics,0,dpi)); CSPPLUS_REQUIRE_MSG(_csp_ok, "SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS,sizeof(metrics),&metrics,0,dpi)"); }
        auto font=CreateFontIndirectW(&metrics.lfMessageFont);CSPPLUS_REQUIRE(font);auto old=SelectObject(dc,font);
        for(size_t i=0;i<layout.count;++i){const auto& c=layout.controls[i];SIZE text{};
            { const bool _csp_ok = static_cast<bool>(GetTextExtentPoint32W(dc,c.label,lstrlenW(c.label),&text)); CSPPLUS_REQUIRE_MSG(_csp_ok, "GetTextExtentPoint32W(dc,c.label,lstrlenW(c.label),&text)"); }
            CSPPLUS_REQUIRE(text.cx+MulDiv(20,dpi,96)<=MulDiv(c.width,dpi,96)&&text.cy<=MulDiv(layout.rowHeight,dpi,96));
        }
        // Verify 100% of multi-line feature descriptions across Pages 0/2/3/4/5 fit completely inside
        // their tip boxes even at the narrowest 440px native pane width without any vertical clipping!
        DialogState narrowDs{};
        narrowDs.nativeHosted=true;
        narrowDs.dpi=static_cast<int>(dpi);
        narrowDs.pageMetrics=ComputePageBodyMetrics(440,440,0,0,true);
        const int leadPx=(std::max)(1,narrowDs.Scale(2));
        auto verifyTipFits=[&](int tipId,const wchar_t* text){
            RECT tr{};{ const bool _csp_ok = static_cast<bool>(ComputePageControlRect(&narrowDs,tipId,tr)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ComputePageControlRect(&narrowDs,tipId,tr)"); }
            const int wPx=narrowDs.Scale(tr.right-tr.left-2);
            const int hPx=narrowDs.Scale(tr.bottom-tr.top);
            // Measure with comfortable leading (fallback to 0-lead compression like PaintTipStatic)
            const int need0=MeasureWrappedTipHeightPx(dc,text,wPx,0);
            CSPPLUS_REQUIRE(need0<=hPx);
            (void)leadPx;
        };
        const int toolsTipIds[]={
            0,FEATURE_FIRST,FEATURE_FIRST+3,FEATURE_FIRST+4,
            FEATURE_FIRST+6,FEATURE_FIRST+7,FEATURE_FIRST+9,FEATURE_FIRST+10,FEATURE_FIRST+11,
            FEATURE_FIRST+12,FEATURE_FIRST+13,FEATURE_FIRST+14,FEATURE_FIRST+15,
            STATIC_FLIP_HOLD_LABEL_ID,ID_UI_LANG_LABEL,ID_UI_LANG_COMBO,STATIC_FILTER1_ID,STATIC_FILTER2_ID,STATIC_FILTER3_ID,STATIC_FILTER4_ID,STATIC_FILTER5_ID,STATIC_FILTER6_ID
        };
        for(int tid:toolsTipIds){
            verifyTipFits(STATIC_TOOLS_TIP_ID,ToolsOptionDescription(tid));
            std::wstring withStatus=std::wstring(ToolsOptionDescription(tid))+L"\r\n当前状态：安全模式已熔断该模块（连续崩溃保护）";
            verifyTipFits(STATIC_TOOLS_TIP_ID,withStatus.c_str());
        }
        // Verify ALL English labels & multi-line tooltips also fit cleanly with zero clipping at 96/120/144/192 DPI!
        {
            CspPlus::UiLanguage::SetMode(CspPlus::UiLanguage::Mode::EnUS);
            for(size_t i=0;i<layout.count;++i){
                const auto& c=layout.controls[i];
                const wchar_t* enLbl=FunctionControlLabel(c);
                SIZE enSz{};
                { const bool _csp_ok = static_cast<bool>(GetTextExtentPoint32W(dc,enLbl,lstrlenW(enLbl),&enSz)); CSPPLUS_REQUIRE_MSG(_csp_ok, "GetTextExtentPoint32W(dc,enLbl,...)"); }
                CSPPLUS_REQUIRE(enSz.cx+MulDiv(20,dpi,96)<=MulDiv(c.width,dpi,96)&&enSz.cy<=MulDiv(layout.rowHeight,dpi,96));
            }
            for(int tid:toolsTipIds){
                verifyTipFits(STATIC_TOOLS_TIP_ID,ToolsOptionDescription(tid));
                std::wstring withStatus=std::wstring(ToolsOptionDescription(tid))+L"\r\nStatus: Disabled by Safe Mode (crash protection)";
                verifyTipFits(STATIC_TOOLS_TIP_ID,withStatus.c_str());
            }
            verifyTipFits(STATIC_WT_HELP_ID,L"H total hours, m minutes, s seconds; double to zero-pad.\r\nh 24h hours, d days. Wrap literal letters in single quotes.");
            verifyTipFits(ID_HIST_TIP,L"When enabled, Edit → Rotate/Flip Canvas actions are omitted from History while preserving canvas & pixel consistency across undo/redo. Applies on OK.");
            for(int bid=ID_BRUSH_MASTER;bid<=ID_BRUSH_PREVIEW_QUEUE;++bid)verifyTipFits(ID_BRUSH_TIP,BrushOptionDescription(bid));
            verifyTipFits(ID_BRUSH_TIP,BrushOptionDescription(ID_BRUSH_VRAM_MIPMAP));
            verifyTipFits(ID_BRUSH_TIP,BrushOptionDescription(ID_BRUSH_VRAM_MIPMAP_MODE));
            verifyTipFits(ID_BRUSH_TIP,BrushOptionDescription(ID_BRUSH_PREDICTIVE));
            verifyTipFits(ID_BRUSH_TIP,BrushOptionDescription(ID_BRUSH_NATURAL_MEDIA));
            verifyTipFits(ID_BRUSH_TIP,BrushOptionDescription(ID_BRUSH_NATURAL_MEDIA_MODE));
            verifyTipFits(ID_BRUSH_TIP,BrushOptionDescription(0));
            verifyTipFits(ID_HUD_TIP,HudOptionDescription(0));
            verifyTipFits(ID_HUD_TIP,HudOptionDescription(ID_HUD_ENABLE));
            verifyTipFits(ID_HUD_TIP,HudOptionDescription(ID_BRUSH_TIP_COLOR));
            verifyTipFits(ID_HUD_TIP,HudOptionDescription(ID_HUD_MOD_LABEL));
            verifyTipFits(ID_HUD_TIP,HudOptionDescription(ID_HUD_MOD_CTRL));
            verifyTipFits(ID_HUD_TIP,HudOptionDescription(ID_HUD_MOD_HINT));
            verifyTipFits(ID_HUD_TIP,HudOptionDescription(ID_HUD_RESET));
            verifyTipFits(ID_HUD_TIP,HudOptionDescription(ID_HUD_ANCHOR_GRID));
            verifyTipFits(ID_HUD_TIP,HudOptionDescription(ID_HUD_OFFSET_X_EDIT));
            for(size_t i=0;i<BrushSizeHudMath::kItemCount;++i){
                verifyTipFits(ID_HUD_TIP,HudOptionDescription(ID_HUD_ITEM_FIRST+static_cast<int>(i)));
            }
            CspPlus::UiLanguage::SetMode(CspPlus::UiLanguage::Mode::ZhCN);
        }
        // Also verify dynamic consolidated 流畅滤镜 tooltip fits inside narrow 440px tip box!
        {
            gTestLoadedFilterCategories={
                {L"模糊",{L"高斯模糊",L"移动模糊",L"径向模糊",L"旋转模糊",L"镜头模糊"}},
                {L"变换",{L"失真修正",L"全景转换",L"鱼眼镜头",L"拉伸",L"极坐标转换",L"波",L"曲面投影",L"漩涡",L"波形",L"锯齿"}},
                {L"锐化",{L"锐化",L"锐化（强）",L"取消锐化蒙版"}},
                {L"效果",{L"插画风格",L"马赛克",L"铅笔画风格",L"杂色",L"色差（色偏）",L"胶片",L"法线映射",L"去除 Jpeg 杂色"}},
                {L"描画",{L"柏林噪声"}},
                {L"修正线条绘制",{L"清理杂点",L"修正线宽"}}
            };
            RefreshFilterCategorySlots(&narrowDs);
            CSPPLUS_REQUIRE(narrowDs.filterSlots.size()==1);
            const std::wstring tip=FormatToolsOptionTip(STATIC_FILTER1_ID,&narrowDs);
            verifyTipFits(STATIC_TOOLS_TIP_ID,tip.c_str());
            gTestLoadedFilterCategories.clear();
            narrowDs.filterSlots.clear();
        }
        verifyTipFits(STATIC_WT_HELP_ID,L"H 累计小时，m 分钟，s 秒；重复两次补零。\r\nh 一天内的小时，d 天。中文可以直接输入。");
        verifyTipFits(ID_HIST_TIP,L"开启后，“编辑 → 旋转/翻转画布”操作不会显示在历史记录中，也不会占用还原次数上限；还原或重做跨越翻转时会自动保持画布与像素一致。点击“确定”后立即生效。");
        for(int bid=ID_BRUSH_MASTER;bid<=ID_BRUSH_PREVIEW_QUEUE;++bid)verifyTipFits(ID_BRUSH_TIP,BrushOptionDescription(bid));
        verifyTipFits(ID_BRUSH_TIP,BrushOptionDescription(ID_BRUSH_VRAM_MIPMAP));
        verifyTipFits(ID_BRUSH_TIP,BrushOptionDescription(ID_BRUSH_VRAM_MIPMAP_MODE));
        verifyTipFits(ID_BRUSH_TIP,BrushOptionDescription(ID_BRUSH_PREDICTIVE));
        verifyTipFits(ID_BRUSH_TIP,BrushOptionDescription(ID_BRUSH_NATURAL_MEDIA));
        verifyTipFits(ID_BRUSH_TIP,BrushOptionDescription(ID_BRUSH_NATURAL_MEDIA_MODE));
        verifyTipFits(ID_BRUSH_TIP,BrushOptionDescription(0));
        verifyTipFits(ID_HUD_TIP,HudOptionDescription(0));
        verifyTipFits(ID_HUD_TIP,HudOptionDescription(ID_HUD_ENABLE));
        verifyTipFits(ID_HUD_TIP,HudOptionDescription(ID_BRUSH_TIP_COLOR));
        verifyTipFits(ID_HUD_TIP,HudOptionDescription(ID_HUD_MOD_LABEL));
        verifyTipFits(ID_HUD_TIP,HudOptionDescription(ID_HUD_MOD_CTRL));
        verifyTipFits(ID_HUD_TIP,HudOptionDescription(ID_HUD_MOD_HINT));
        verifyTipFits(ID_HUD_TIP,HudOptionDescription(ID_HUD_RESET));
        verifyTipFits(ID_HUD_TIP,HudOptionDescription(ID_HUD_ANCHOR_GRID));
        verifyTipFits(ID_HUD_TIP,HudOptionDescription(ID_HUD_OFFSET_X_EDIT));
        for(size_t i=0;i<BrushSizeHudMath::kItemCount;++i){
            verifyTipFits(ID_HUD_TIP,HudOptionDescription(ID_HUD_ITEM_FIRST+static_cast<int>(i)));
        }
        SelectObject(dc,old);DeleteObject(font);
    }
    DeleteDC(dc);
    for(LONG screenWidth:{1366L,1400L}){
        RECT work{0,0,screenWidth,728};LONG width=MulDiv(580,144,96),height=MulDiv(layout.windowHeight,144,96);
        for(POINT centered: {POINT{-900,-900},POINT{900,700}}){auto p=PlaceCspFunctionDialog(centered,width,height,work);
            CSPPLUS_REQUIRE(p.x>=work.left&&p.y>=work.top&&p.x+width<=work.right&&p.y+height<=work.bottom);
        }
    }
    RECT leftMonitor{-1366,-40,0,688};auto p=PlaceCspFunctionDialog({-200,-500},870,660,leftMonitor);
    CSPPLUS_REQUIRE(p.x>=leftMonitor.left&&p.x+870<=leftMonitor.right&&p.y>=leftMonitor.top&&p.y+660<=leftMonitor.bottom);
    RECT compactWork{0,0,640,480};p=PlaceCspFunctionDialog({-200,-200},870,660,compactWork);
    CSPPLUS_REQUIRE(p.y==0&&p.x+870==compactWork.right&&p.x+MulDiv(488,144,96)>=compactWork.left);
    CSPPLUS_REQUIRE(p.x+MulDiv(552,144,96)>=compactWork.left&&p.y+MulDiv(24,144,96)<=compactWork.bottom);
    // Hidden Win32 controls exercise the production ID-to-bit mapping without
    // loading CSP, native painters, or a visible settings dialog.
    HWND window=CreateWindowExW(0,L"STATIC",L"",WS_POPUP,0,0,580,layout.windowHeight,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);CSPPLUS_REQUIRE(window);
    for(size_t i=0;i<layout.count;++i){const auto& c=layout.controls[i];
        { const bool _csp_ok = static_cast<bool>(CreateWindowExW(0,L"BUTTON",c.label,WS_CHILD|BS_AUTOCHECKBOX,c.x,c.y,c.width,24,window,reinterpret_cast<HMENU>(static_cast<INT_PTR>(c.id)),GetModuleHandleW(nullptr),nullptr)); CSPPLUS_REQUIRE_MSG(_csp_ok, "CreateWindowExW(0,L\"BUTTON\",c.label,WS_CHILD|BS_AUTOCHECKBOX,c.x,c.y,c.width,24,window,reinterpret_cast<HMENU>(static_cast<INT_PTR>(c.id)),GetModuleHandleW(nullptr),nullptr)"); }
    }
    CSPPLUS_REQUIRE(!GetDlgItem(window,FEATURE_FIRST+1)&&!GetDlgItem(window,FEATURE_FIRST+2));
    CSPPLUS_REQUIRE(!GetDlgItem(window,FEATURE_FIRST+5)&&!GetDlgItem(window,FEATURE_FIRST+8));
    CSPPLUS_REQUIRE(GetDlgItem(window,FEATURE_FIRST)&&GetDlgItem(window,FEATURE_FIRST+6)&&GetDlgItem(window,FEATURE_FIRST+7)&&GetDlgItem(window,FEATURE_FIRST+9)&&GetDlgItem(window,FEATURE_FIRST+10)&&GetDlgItem(window,FEATURE_FIRST+11));
    for(uint32_t combo=0;combo<(1u<<layout.count);++combo)for(uint32_t available:{0u,static_cast<uint32_t>(CspFeatures::All&~CspFeatures::SmoothTransform),static_cast<uint32_t>(CspFeatures::All),static_cast<uint32_t>(CspFeatures::All|VhsvModule::Feature),kAllDisplayed}){
        uint32_t enabled=0;
        for(size_t i=0;i<layout.count;++i)if(combo&(1u<<i))enabled|=layout.controls[i].bit;
        CspFeatures::State state;state.enabled=enabled;state.available=available;
        for(size_t i=0;i<layout.count;++i){const auto& c=layout.controls[i];auto item=GetDlgItem(window,c.id);
            ApplyFunctionControlState(window,item,c,state);
            CSPPLUS_REQUIRE((IsWindowEnabled(item)!=FALSE)==((available&c.bit)!=0));
        }
        CSPPLUS_REQUIRE(ReadFunctionSelection(window,layout)==(enabled&kAllDisplayed));
    }
    { const bool _csp_ok = static_cast<bool>(DestroyWindow(window)); CSPPLUS_REQUIRE_MSG(_csp_ok, "DestroyWindow(window)"); }
    // Verify unified left-sidebar dialog geometry & sidebar label readability at 100/125/150/200% DPI.
    {
        const auto m=GetUnifiedDialogMetrics();
        CSPPLUS_REQUIRE(m.pageCount==5&&m.sidebarX==10&&m.sidebarW==136);
        CSPPLUS_REQUIRE(m.pageBodyX==m.sidebarX+m.sidebarW+8&&m.pageBodyW==464&&m.pageOffsetX==m.pageBodyX-10);
        CSPPLUS_REQUIRE(m.actionX>m.pageBodyX+m.pageBodyW&&m.actionX+m.actionW<m.windowW);
        CSPPLUS_REQUIRE(m.closeX+28==m.windowW&&m.pageBodyY+m.pageBodyH+34<=m.windowH);
        CSPPLUS_REQUIRE(std::wstring(kSidebarLabels[0])==L"全局开关"&&std::wstring(kSidebarLabels[1])==L"图层描述排列"&&std::wstring(kSidebarLabels[2])==L"工作时间格式"&&std::wstring(kSidebarLabels[3])==L"笔刷优化"&&std::wstring(kSidebarLabels[4])==L"画笔浮窗");
        CSPPLUS_REQUIRE(SidebarIndexForPage(SettingsPage::History)==-1);
        CSPPLUS_REQUIRE(SidebarIndexForPage(SettingsPage::BrushOptimize)==3&&PageForSidebarIndex(3)==SettingsPage::BrushOptimize);
        CSPPLUS_REQUIRE(SidebarIndexForPage(SettingsPage::BrushSizeHud)==4&&PageForSidebarIndex(4)==SettingsPage::BrushSizeHud);
        auto sdc=CreateCompatibleDC(nullptr);CSPPLUS_REQUIRE(sdc);
        for(unsigned dpi:{96u,120u,144u,192u}){
            NONCLIENTMETRICSW metrics{sizeof(metrics)};{ const bool _csp_ok = static_cast<bool>(SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS,sizeof(metrics),&metrics,0,dpi)); CSPPLUS_REQUIRE_MSG(_csp_ok, "SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS,sizeof(metrics),&metrics,0,dpi)"); }
            auto font=CreateFontIndirectW(&metrics.lfMessageFont);CSPPLUS_REQUIRE(font);auto old=SelectObject(sdc,font);
            for(int i=0;i<m.pageCount;++i){
                SIZE text{};{ const bool _csp_ok = static_cast<bool>(GetTextExtentPoint32W(sdc,kSidebarLabels[i],lstrlenW(kSidebarLabels[i]),&text)); CSPPLUS_REQUIRE_MSG(_csp_ok, "GetTextExtentPoint32W(sdc,kSidebarLabels[i],lstrlenW(kSidebarLabels[i]),&text)"); }
                CSPPLUS_REQUIRE(text.cx+MulDiv(20,dpi,96)<=MulDiv(m.sidebarW,dpi,96)&&text.cy<=MulDiv(28,dpi,96));
            }
            for(const wchar_t* lbl:{L"不记录“旋转/翻转画布”",L"开启笔刷优化",L"路径补画（鼠标/数位笔）",L"笔尖着色（修饰键预览）",L"湿混色风格增强（自然媒介）",L"1 帧预测笔帽与起笔防尖刺",L"笔尖跟随（保留原生轮廓）",L"GPU 显存加速",L"CPU 并行加速",L"大素材滤波采样（近似）"}){
                SIZE chk{};{ const bool _csp_ok = static_cast<bool>(GetTextExtentPoint32W(sdc,lbl,lstrlenW(lbl),&chk)); CSPPLUS_REQUIRE_MSG(_csp_ok, "GetTextExtentPoint32W(sdc,lbl,lstrlenW(lbl),&chk)"); }
                CSPPLUS_REQUIRE(chk.cx+MulDiv(20,dpi,96)<=MulDiv(236,dpi,96)&&chk.cy<=MulDiv(24,dpi,96));
            }
            for(const wchar_t* colLbl:{L"高品质绘制加速",L"行尾批次优化",L"合并悬停重绘",L"8 ms 展示节拍",L"调整笔刷大小去重",L"合并预览刷新"}){
                SIZE chk{};{ const bool _csp_ok = static_cast<bool>(GetTextExtentPoint32W(sdc,colLbl,lstrlenW(colLbl),&chk)); CSPPLUS_REQUIRE_MSG(_csp_ok, "GetTextExtentPoint32W(sdc,colLbl,lstrlenW(colLbl),&chk)"); }
                CSPPLUS_REQUIRE(chk.cx+MulDiv(20,dpi,96)<=MulDiv(178,dpi,96)&&chk.cy<=MulDiv(24,dpi,96));
            }
            for(const wchar_t* comboLbl:{L"显示预览路径",L"不显示路径"}){
                SIZE txt{};{ const bool _csp_ok = static_cast<bool>(GetTextExtentPoint32W(sdc,comboLbl,lstrlenW(comboLbl),&txt)); CSPPLUS_REQUIRE_MSG(_csp_ok, "GetTextExtentPoint32W(sdc,comboLbl,lstrlenW(comboLbl),&txt)"); }
                CSPPLUS_REQUIRE(txt.cx+MulDiv(34,dpi,96)<=MulDiv(142,dpi,96)&&txt.cy<=MulDiv(22,dpi,96));
            }
            for(const wchar_t* natComboLbl:{L"OKLab + 水彩效果",L"OKLab 光学混色",L"水彩湿边+纸谷沉淀"}){
                SIZE txt{};{ const bool _csp_ok = static_cast<bool>(GetTextExtentPoint32W(sdc,natComboLbl,lstrlenW(natComboLbl),&txt)); CSPPLUS_REQUIRE_MSG(_csp_ok, "GetTextExtentPoint32W(sdc,natComboLbl,lstrlenW(natComboLbl),&txt)"); }
                CSPPLUS_REQUIRE(txt.cx+MulDiv(34,dpi,96)<=MulDiv(154,dpi,96)&&txt.cy<=MulDiv(22,dpi,96));
            }
            {
                SIZE lblSz{},unitSz{};
                const wchar_t* holdLbl=L"长按间隔";
                const wchar_t* holdUnit=L"s（上限 1s，0 不限频）";
                { const bool _csp_ok = static_cast<bool>(GetTextExtentPoint32W(sdc,holdLbl,lstrlenW(holdLbl),&lblSz)); CSPPLUS_REQUIRE_MSG(_csp_ok, "GetTextExtentPoint32W(sdc,holdLbl,lstrlenW(holdLbl),&lblSz)"); }
                { const bool _csp_ok = static_cast<bool>(GetTextExtentPoint32W(sdc,holdUnit,lstrlenW(holdUnit),&unitSz)); CSPPLUS_REQUIRE_MSG(_csp_ok, "GetTextExtentPoint32W(sdc,holdUnit,lstrlenW(holdUnit),&unitSz)"); }
                CSPPLUS_REQUIRE(lblSz.cx<=MulDiv(54,dpi,96)&&lblSz.cy<=MulDiv(20,dpi,96));
                CSPPLUS_REQUIRE(unitSz.cx<=MulDiv(150,dpi,96)&&unitSz.cy<=MulDiv(20,dpi,96));
            }
            // Verify English sidebar tabs, BrushOptimize checkboxes/combos, hold labels, and language combo fit cleanly!
            {
                CspPlus::UiLanguage::SetMode(CspPlus::UiLanguage::Mode::EnUS);
                for(int i=0;i<m.pageCount;++i){
                    const wchar_t* enTab=SidebarTabLabel(i);
                    SIZE text{};{ const bool _csp_ok = static_cast<bool>(GetTextExtentPoint32W(sdc,enTab,lstrlenW(enTab),&text)); CSPPLUS_REQUIRE_MSG(_csp_ok, "GetTextExtentPoint32W(sdc,enTab,...)"); }
                    CSPPLUS_REQUIRE(text.cx+MulDiv(20,dpi,96)<=MulDiv(m.sidebarW,dpi,96)&&text.cy<=MulDiv(28,dpi,96));
                }
                for(int cid:{ID_BRUSH_CATCHUP,ID_BRUSH_VRAM_MIPMAP,ID_BRUSH_NATURAL_MEDIA}){
                    const wchar_t* lbl=TightControlLabelText(nullptr,cid);
                    SIZE chk{};{ const bool _csp_ok = static_cast<bool>(GetTextExtentPoint32W(sdc,lbl,lstrlenW(lbl),&chk)); CSPPLUS_REQUIRE_MSG(_csp_ok, "GetTextExtentPoint32W(sdc,lbl,...)"); }
                    CSPPLUS_REQUIRE(chk.cx+MulDiv(20,dpi,96)<=MulDiv(218,dpi,96)&&chk.cy<=MulDiv(24,dpi,96));
                }
                for(int cid:{ID_BRUSH_GPU_VRAM,ID_BRUSH_OWNED_CPU,ID_BRUSH_DRAWING_OPT,ID_BRUSH_REGION_TAIL,ID_BRUSH_HOVER_DEDUP,ID_BRUSH_PACING,ID_BRUSH_DRAG_OPT,ID_BRUSH_PREVIEW_QUEUE}){
                    const wchar_t* lbl=TightControlLabelText(nullptr,cid);
                    SIZE chk{};{ const bool _csp_ok = static_cast<bool>(GetTextExtentPoint32W(sdc,lbl,lstrlenW(lbl),&chk)); CSPPLUS_REQUIRE_MSG(_csp_ok, "GetTextExtentPoint32W(sdc,lbl,...)"); }
                    CSPPLUS_REQUIRE(chk.cx+MulDiv(20,dpi,96)<=MulDiv(186,dpi,96)&&chk.cy<=MulDiv(24,dpi,96));
                }
                for(int i=0;i<2;++i){
                    const wchar_t* c1=LocalizedCatchupComboItems()[i];
                    const wchar_t* c2=LocalizedMipmapComboItems()[i];
                    SIZE s1{},s2{};
                    CSPPLUS_REQUIRE(GetTextExtentPoint32W(sdc,c1,lstrlenW(c1),&s1)&&s1.cx+MulDiv(34,dpi,96)<=MulDiv(154,dpi,96));
                    CSPPLUS_REQUIRE(GetTextExtentPoint32W(sdc,c2,lstrlenW(c2),&s2)&&s2.cx+MulDiv(34,dpi,96)<=MulDiv(154,dpi,96));
                }
                for(int i=0;i<3;++i){
                    const wchar_t* c3=LocalizedNaturalComboItems()[i];
                    const wchar_t* c4=LocalizedUiLangComboItems()[i];
                    SIZE s3{},s4{};
                    CSPPLUS_REQUIRE(GetTextExtentPoint32W(sdc,c3,lstrlenW(c3),&s3)&&s3.cx+MulDiv(34,dpi,96)<=MulDiv(154,dpi,96));
                    CSPPLUS_REQUIRE(GetTextExtentPoint32W(sdc,c4,lstrlenW(c4),&s4)&&s4.cx+MulDiv(34,dpi,96)<=MulDiv(136,dpi,96));
                }
                SIZE enHoldLbl{},enHoldUnit{};
                const wchar_t* hl=TightControlLabelText(nullptr,STATIC_FLIP_HOLD_LABEL_ID);
                const wchar_t* hu=TightControlLabelText(nullptr,STATIC_FLIP_HOLD_UNIT_ID);
                CSPPLUS_REQUIRE(GetTextExtentPoint32W(sdc,hl,lstrlenW(hl),&enHoldLbl)&&enHoldLbl.cx<=MulDiv(54,dpi,96));
                CSPPLUS_REQUIRE(GetTextExtentPoint32W(sdc,hu,lstrlenW(hu),&enHoldUnit)&&enHoldUnit.cx<=MulDiv(150,dpi,96));
                CspPlus::UiLanguage::SetMode(CspPlus::UiLanguage::Mode::ZhCN);
            }
            SelectObject(sdc,old);DeleteObject(font);
        }
        DeleteDC(sdc);
        // Verify adaptive right-pane geometry for CSP 5.1.5 native 0xbe0004 host across pane sizes.
        for(const auto& sz : std::array<std::pair<int,int>,4>{{{440,440},{464,490},{520,470},{580,540}}}){
            DialogState ds{};
            ds.nativeHosted=true;
            ds.pageMetrics=ComputePageBodyMetrics(sz.first,sz.second,0,0,true);
            RECT rReset{},rEnable{},rSlot{},rPrev{},rStat{},rFmt{},rDef{},rErr{},rHistChk{},rHistTip{},rHistStat{};
            { const bool _csp_ok = static_cast<bool>(ComputePageControlRect(&ds,ID_LL_ENABLE,rEnable)&&ComputePageControlRect(&ds,ID_LL_RESET,rReset)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ComputePageControlRect(&ds,ID_LL_ENABLE,rEnable)&&ComputePageControlRect(&ds,ID_LL_RESET,rReset)"); }
            CSPPLUS_REQUIRE(rEnable.right<=rReset.left&&rReset.right<=sz.first);
            { const bool _csp_ok = static_cast<bool>(ComputePageControlRect(&ds,ID_LL_SLOT_EDITOR,rSlot)&&rSlot.right<=sz.first); CSPPLUS_REQUIRE_MSG(_csp_ok, "ComputePageControlRect(&ds,ID_LL_SLOT_EDITOR,rSlot)&&rSlot.right<=sz.first"); }
            { const bool _csp_ok = static_cast<bool>(ComputePageControlRect(&ds,ID_LL_PREVIEW,rPrev)&&ComputePageControlRect(&ds,ID_LL_STATUS,rStat)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ComputePageControlRect(&ds,ID_LL_PREVIEW,rPrev)&&ComputePageControlRect(&ds,ID_LL_STATUS,rStat)"); }
            CSPPLUS_REQUIRE(rPrev.bottom<rStat.top&&rStat.bottom<=sz.second);
            { const bool _csp_ok = static_cast<bool>(ComputePageControlRect(&ds,FORMAT_ID,rFmt)&&ComputePageControlRect(&ds,DEFAULT_ID,rDef)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ComputePageControlRect(&ds,FORMAT_ID,rFmt)&&ComputePageControlRect(&ds,DEFAULT_ID,rDef)"); }
            CSPPLUS_REQUIRE(rFmt.right<rDef.left&&rDef.right<=sz.first);
            { const bool _csp_ok = static_cast<bool>(ComputePageControlRect(&ds,ERROR_ID,rErr)&&rErr.bottom<=sz.second); CSPPLUS_REQUIRE_MSG(_csp_ok, "ComputePageControlRect(&ds,ERROR_ID,rErr)&&rErr.bottom<=sz.second"); }
            RECT rLangLbl{},rLangCombo{};
            CSPPLUS_REQUIRE(ComputePageControlRect(&ds,ID_UI_LANG_LABEL,rLangLbl)&&ComputePageControlRect(&ds,ID_UI_LANG_COMBO,rLangCombo));
            CSPPLUS_REQUIRE(rErr.right<rLangLbl.left&&rLangLbl.right<rLangCombo.left&&rLangCombo.right<=sz.first&&rLangCombo.bottom<=sz.second);
            { const bool _csp_ok = static_cast<bool>(ComputePageControlRect(&ds,ID_HIST_SKIP_ROTATE_FLIP,rHistChk)&&ComputePageControlRect(&ds,ID_HIST_TIP,rHistTip)&&ComputePageControlRect(&ds,ID_HIST_STATUS,rHistStat)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ComputePageControlRect(&ds,ID_HIST_SKIP_ROTATE_FLIP,rHistChk)&&ComputePageControlRect(&ds,ID_HIST_TIP,rHistTip)&&ComputePageControlRect(&ds,ID_HIST_STATUS,rHistStat)"); }
            CSPPLUS_REQUIRE(rHistChk.bottom<rHistTip.top&&rHistTip.bottom<rHistStat.top&&rHistStat.bottom<=sz.second&&rHistChk.right<=sz.first&&rHistTip.right<=sz.first);
            // Verify Page 4 (笔刷优化（实验性） — 方案 A) master switch, dependency-indented sub-options & ComboBoxes never overlap or overflow at any pane size.
            constexpr int brushIds[]={
                ID_BRUSH_MASTER,
                ID_BRUSH_TIP_CURSOR,ID_BRUSH_GPU_VRAM,ID_BRUSH_OWNED_CPU,
                ID_BRUSH_VRAM_MIPMAP,ID_BRUSH_VRAM_MIPMAP_MODE,
                ID_BRUSH_NATURAL_MEDIA,ID_BRUSH_NATURAL_MEDIA_MODE,
                ID_BRUSH_DRAWING_OPT,ID_BRUSH_REGION_TAIL,
                ID_BRUSH_HOVER_DEDUP,ID_BRUSH_PACING,
                ID_BRUSH_DRAG_OPT,ID_BRUSH_PREVIEW_QUEUE,
                ID_BRUSH_CATCHUP,ID_BRUSH_CATCHUP_GUIDE,
                ID_BRUSH_PREDICTIVE,
                ID_BRUSH_TIP,ID_BRUSH_STATUS
            };
            RECT brRects[_countof(brushIds)]{};
            for(size_t i=0;i<_countof(brushIds);++i){
                { const bool _csp_ok = static_cast<bool>(ComputePageControlRect(&ds,brushIds[i],brRects[i])); CSPPLUS_REQUIRE_MSG(_csp_ok, "ComputePageControlRect(&ds,brushIds[i],brRects[i])"); }
                CSPPLUS_REQUIRE(brRects[i].left>=0&&brRects[i].top>=0&&brRects[i].right<=sz.first&&brRects[i].bottom<=sz.second);
                for(size_t j=0;j<i;++j){
                    CSPPLUS_REQUIRE(brRects[i].right<=brRects[j].left||brRects[j].right<=brRects[i].left||
                           brRects[i].bottom<=brRects[j].top||brRects[j].bottom<=brRects[i].top);
                }
            }
            CSPPLUS_REQUIRE(brRects[0].bottom<brRects[1].top);
            // Group 1 (绘制与显存加速 y=31+bY, h=134): GPU VRAM (left) + CPU Parallel (right); Mipmap & NaturalMedia indented under GPU VRAM!
            const int bYNative=-4;
            CSPPLUS_REQUIRE(brRects[2].right<brRects[3].left&&brRects[2].top==brRects[3].top);
            CSPPLUS_REQUIRE(brRects[4].left>brRects[2].left&&brRects[6].left==brRects[4].left);
            CSPPLUS_REQUIRE(brRects[6].right<brRects[7].left&&brRects[6].top==brRects[7].top);
            CSPPLUS_REQUIRE(brRects[8].bottom<=31+134+bYNative&&brRects[9].bottom<=31+134+bYNative);
            // Group 3 (路径补画与低延迟引导 y=235+bY, h=68): Catchup + Guide Combo + indented Predictive Cap!
            CSPPLUS_REQUIRE(brRects[14].top>=235+18+bYNative&&brRects[14].right<brRects[15].left&&brRects[14].top==brRects[15].top);
            CSPPLUS_REQUIRE(brRects[16].top>brRects[14].bottom&&brRects[16].left>brRects[14].left&&brRects[16].bottom<=235+68+bYNative);
            CSPPLUS_REQUIRE(brRects[16].bottom<brRects[17].top&&brRects[17].bottom<brRects[18].top);
            // Verify Page 5 (画笔浮窗) master switch, trigger modifier row, tip color preview, 11 item checkboxes, 9-grid anchor, numeric X/Y edits, tip & status never overlap or overflow.
            std::vector<int> hudIds={
                ID_HUD_ENABLE,ID_HUD_RESET,
                ID_HUD_MOD_LABEL,ID_HUD_MOD_CTRL,ID_HUD_MOD_ALT,ID_HUD_MOD_SHIFT,ID_HUD_MOD_HINT,
                ID_BRUSH_TIP_COLOR,
                ID_HUD_ANCHOR_GRID,ID_HUD_ANCHOR_LABEL,
                ID_HUD_OFFSET_X_LABEL,ID_HUD_OFFSET_X_EDIT,ID_HUD_OFFSET_X_UNIT,
                ID_HUD_OFFSET_Y_LABEL,ID_HUD_OFFSET_Y_EDIT,ID_HUD_OFFSET_Y_UNIT,
                ID_HUD_OFFSET_HINT,ID_HUD_TIP,ID_HUD_STATUS
            };
            for(size_t i=0;i<BrushSizeHudMath::kItemCount;++i)hudIds.push_back(ID_HUD_ITEM_FIRST+static_cast<int>(i));
            std::vector<RECT> hudRects(hudIds.size());
            for(size_t i=0;i<hudIds.size();++i){
                { const bool _csp_ok = static_cast<bool>(ComputePageControlRect(&ds,hudIds[i],hudRects[i])); CSPPLUS_REQUIRE_MSG(_csp_ok, "ComputePageControlRect(&ds,hudIds[i],hudRects[i])"); }
                CSPPLUS_REQUIRE(hudRects[i].left>=0&&hudRects[i].top>=0&&hudRects[i].right<=sz.first&&hudRects[i].bottom<=sz.second);
                for(size_t j=0;j<i;++j){
                    CSPPLUS_REQUIRE(hudRects[i].right<=hudRects[j].left||hudRects[j].right<=hudRects[i].left||
                           hudRects[i].bottom<=hudRects[j].top||hudRects[j].bottom<=hudRects[i].top);
                }
            }
            CSPPLUS_REQUIRE(hudRects[0].right<=hudRects[1].left);
            // Verify Page 0 two-column checkboxes + inline flip hold interval + consolidated 流畅滤镜 性能优化 + 功能说明 never overlap!
            gTestLoadedFilterCategories={
                {L"模糊",{L"高斯模糊",L"移动模糊",L"径向模糊",L"旋转模糊",L"镜头模糊"}},
                {L"变换",{L"失真修正",L"鱼眼镜头"}},
                {L"锐化",{L"锐化",L"取消锐化蒙版"}},
                {L"效果",{L"马赛克",L"色差（色偏）"}},
                {L"描画",{L"柏林噪声"}},
                {L"修正线条绘制",{L"清理杂点",L"修正线宽"}}
            };
            RefreshFilterCategorySlots(&ds);
            CSPPLUS_REQUIRE(ds.filterSlots.size()==1);
            RECT rFlip{},rHoldLbl{},rHoldEdit{},rHoldUnit{},rFilt1{},rToolsTip{};
            { const bool _csp_ok = static_cast<bool>(ComputePageControlRect(&ds,FEATURE_FIRST+9,rFlip)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ComputePageControlRect(&ds,FEATURE_FIRST+9,rFlip)"); }
            { const bool _csp_ok = static_cast<bool>(ComputePageControlRect(&ds,STATIC_FLIP_HOLD_LABEL_ID,rHoldLbl)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ComputePageControlRect(&ds,STATIC_FLIP_HOLD_LABEL_ID,rHoldLbl)"); }
            { const bool _csp_ok = static_cast<bool>(ComputePageControlRect(&ds,ID_FLIP_HOLD_INTERVAL,rHoldEdit)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ComputePageControlRect(&ds,ID_FLIP_HOLD_INTERVAL,rHoldEdit)"); }
            { const bool _csp_ok = static_cast<bool>(ComputePageControlRect(&ds,STATIC_FLIP_HOLD_UNIT_ID,rHoldUnit)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ComputePageControlRect(&ds,STATIC_FLIP_HOLD_UNIT_ID,rHoldUnit)"); }
            { const bool _csp_ok = static_cast<bool>(ComputePageControlRect(&ds,STATIC_FILTER1_ID,rFilt1)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ComputePageControlRect(&ds,STATIC_FILTER1_ID,rFilt1)"); }
            { const bool _csp_ok = static_cast<bool>(ComputePageControlRect(&ds,STATIC_TOOLS_TIP_ID,rToolsTip)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ComputePageControlRect(&ds,STATIC_TOOLS_TIP_ID,rToolsTip)"); }
            CSPPLUS_REQUIRE(rFlip.top==rHoldEdit.top&&rFlip.right<rHoldLbl.left&&rHoldLbl.right<rHoldEdit.left);
            CSPPLUS_REQUIRE(rHoldEdit.right<rHoldUnit.left&&rHoldUnit.right<=ds.pageMetrics.innerX+ds.pageMetrics.innerW);
            const auto& gBetter=ds.functionLayout.groups[2];
            CSPPLUS_REQUIRE(rHoldEdit.top>=gBetter.y+19+ds.pageMetrics.yShift&&rHoldEdit.bottom<=gBetter.y+gBetter.height+ds.pageMetrics.yShift);
            const auto& gPerfPane=ds.functionLayout.groups[3];
            CSPPLUS_REQUIRE(rFilt1.top>=gPerfPane.y+19+ds.pageMetrics.yShift&&rFilt1.bottom<=gPerfPane.y+gPerfPane.height+ds.pageMetrics.yShift);
            CSPPLUS_REQUIRE(rFilt1.right<=ds.pageMetrics.innerX+ds.pageMetrics.innerW);
            for(int si=1;si<kMaxFilterCategorySlots;++si){
                RECT rf{};{ const bool _csp_ok = static_cast<bool>(ComputePageControlRect(&ds,kFilterSlotIds[si],rf)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ComputePageControlRect(&ds,kFilterSlotIds[si],rf)"); }
                CSPPLUS_REQUIRE(rf.right==rf.left);
            }
            gTestLoadedFilterCategories.clear();
            ds.filterSlots.clear();
            CSPPLUS_REQUIRE(rToolsTip.top>=ds.functionLayout.tipGroupY+19+ds.pageMetrics.yShift&&rToolsTip.bottom<=ds.functionLayout.tipGroupY+ds.functionLayout.tipGroupH+ds.pageMetrics.yShift);
            CSPPLUS_REQUIRE(rToolsTip.bottom<rErr.top&&rToolsTip.bottom<rLangCombo.top);
            for(size_t i=0;i<ds.functionLayout.count;++i){
                RECT ri{};{ const bool _csp_ok = static_cast<bool>(ComputePageControlRect(&ds,ds.functionLayout.controls[i].id,ri)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ComputePageControlRect(&ds,ds.functionLayout.controls[i].id,ri)"); }
                CSPPLUS_REQUIRE(ri.left>=ds.pageMetrics.innerX&&ri.right<=ds.pageMetrics.innerX+ds.pageMetrics.innerW);
                CSPPLUS_REQUIRE(ri.right<=rHoldLbl.left||rHoldLbl.right<=ri.left||ri.bottom<=rHoldLbl.top||rHoldLbl.bottom<=ri.top);
                CSPPLUS_REQUIRE(ri.right<=rHoldEdit.left||rHoldEdit.right<=ri.left||ri.bottom<=rHoldEdit.top||rHoldEdit.bottom<=ri.top);
                CSPPLUS_REQUIRE(ri.right<=rHoldUnit.left||rHoldUnit.right<=ri.left||ri.bottom<=rHoldUnit.top||rHoldUnit.bottom<=ri.top);
                for(size_t j=0;j<i;++j){
                    RECT rj{};{ const bool _csp_ok = static_cast<bool>(ComputePageControlRect(&ds,ds.functionLayout.controls[j].id,rj)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ComputePageControlRect(&ds,ds.functionLayout.controls[j].id,rj)"); }
                    CSPPLUS_REQUIRE(ri.right<=rj.left||rj.right<=ri.left||ri.bottom<=rj.top||rj.bottom<=ri.top);
                }
            }
        }
        static_assert(_countof(NativePrefHost::kGuards)==26,"Expected all 26 CSP 5.1.5 0xbe0001 guards");
        static_assert(_countof(NativePrefHost::kComboGuards)==6,"Expected all 6 CSP 5.1.5 PWPopupButton (0xbe0003) guards");
        static_assert(_countof(NativePrefHost::kEditGuards)==8,"Expected all 8 CSP 5.1.5 PWEditBox guards");
        static_assert(_countof(NativeAboutHost::kGuards)==18,"Expected all 18 CSP 5.1.5 0xc0001 About guards");
        // Verify native PWPopupButton & PWEditBox cutout math across 100/125/150/200% DPI and clipping edge cases.
        {
            for(int testDpi:{96,120,144,192}){
                DialogState ds{};
                ds.nativeHosted=true;
                ds.nativeBrushCombo=true;
                ds.nativeEditBoxes=true;
                ds.dpi=testDpi;
                ds.pageMetrics=ComputePageBodyMetrics(464,490,0,0,true);
                const RECT hostClient{0,0,ds.Scale(464),ds.Scale(490)};
                const RECT paneInWin{ds.Scale(160),ds.Scale(12),ds.Scale(160+464),ds.Scale(12+490)};
                for(int ctrlId:{ID_FLIP_HOLD_INTERVAL,FORMAT_ID,ID_BRUSH_CATCHUP_GUIDE}){
                    RECT logRc{};
                    { const bool _csp_ok = static_cast<bool>(ComputePageControlRect(&ds,ctrlId,logRc)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ComputePageControlRect(&ds,ctrlId,logRc)"); }
                    const RECT ctrlInWin{
                        paneInWin.left+ds.Scale(logRc.left),
                        paneInWin.top+ds.Scale(logRc.top),
                        paneInWin.left+ds.Scale(logRc.right),
                        paneInWin.top+ds.Scale(logRc.bottom)
                    };
                    RECT cutout{};
                    CSPPLUS_REQUIRE(NativePrefHost::ComputeNativeComboCutoutRect(hostClient,paneInWin,ctrlInWin,cutout));
                    CSPPLUS_REQUIRE(cutout.left==ds.Scale(logRc.left)&&cutout.top==ds.Scale(logRc.top));
                    CSPPLUS_REQUIRE(cutout.right==ds.Scale(logRc.right)&&cutout.bottom==ds.Scale(logRc.bottom));
                }
            }
            RECT clipped{};
            CSPPLUS_REQUIRE(NativePrefHost::ComputeNativeComboCutoutRect({0,0,400,400},{100,20,500,420},{450,50,550,80},clipped));
            CSPPLUS_REQUIRE(clipped.left==350&&clipped.top==30&&clipped.right==400&&clipped.bottom==60);
            CSPPLUS_REQUIRE(!NativePrefHost::ComputeNativeComboCutoutRect({0,0,400,400},{100,20,500,420},{600,50,700,80},clipped));
            CSPPLUS_REQUIRE(!NativePrefHost::ComputeNativeComboCutoutRect({0,0,400,400},{100,20,500,420},{120,50,120,80},clipped));
        }
        // Verify clean-room About content reflects single-source version (B08) & conditional quality claims (D03).
        {
            const std::wstring aboutBody(AboutContent::Text);
            const std::wstring aboutCredit(AboutContent::Credit);
            const std::wstring aboutVer(AboutContent::Version);
            const std::wstring aboutUrl(AboutContent::ProjectUrl);
            const std::wstring dlgBody(ToolPlusAboutContent::Text);
            const std::wstring dlgVer(ToolPlusAboutContent::Version);
            const std::wstring dlgUrl(ToolPlusAboutContent::ProjectUrl);
            CSPPLUS_REQUIRE(aboutCredit.find(L"独立洁净核心架构")!=std::wstring::npos);
            CSPPLUS_REQUIRE(aboutVer.find(CSPPLUS_PRODUCT_VERSION_W)!=std::wstring::npos);
            CSPPLUS_REQUIRE(dlgVer.find(CSPPLUS_PRODUCT_VERSION_W)!=std::wstring::npos);
            CSPPLUS_REQUIRE(aboutVer.find(L"26w50")==std::wstring::npos&&aboutVer.find(L"26w51")==std::wstring::npos);
            CSPPLUS_REQUIRE(dlgVer.find(L"26w50")==std::wstring::npos&&dlgVer.find(L"26w51")==std::wstring::npos);
            CSPPLUS_REQUIRE(aboutUrl==CSPPLUS_PROJECT_URL_W && !aboutUrl.empty());
            CSPPLUS_REQUIRE(dlgUrl==CSPPLUS_PROJECT_URL_W && !dlgUrl.empty());
            CSPPLUS_REQUIRE(dlgBody.find(L"全量支持 60 FPS")==std::wstring::npos);
            CSPPLUS_REQUIRE(dlgBody.find(L"精准一致")==std::wstring::npos);
            CSPPLUS_REQUIRE(aboutBody.find(L"默认 0.3 s")!=std::wstring::npos&&aboutBody.find(L"上限 1 s")!=std::wstring::npos);
            CSPPLUS_REQUIRE(aboutBody.find(L"图层描述排列")!=std::wstring::npos&&aboutBody.find(L"工作时间格式")!=std::wstring::npos);
            CSPPLUS_REQUIRE(aboutBody.find(L"笔刷优化")!=std::wstring::npos);
            // Regression guard: keep About & Settings tooltips aligned with published behavior.
            CSPPLUS_REQUIRE(aboutBody.find(L"支持创建 OKLab")==std::wstring::npos);
            CSPPLUS_REQUIRE(aboutBody.find(L"默认关闭")==std::wstring::npos);
            CSPPLUS_REQUIRE(dlgBody.find(L"实验功能默认关闭")==std::wstring::npos);
            CSPPLUS_REQUIRE(dlgBody.find(L"滤镜++")==std::wstring::npos);
            CSPPLUS_REQUIRE(std::wstring(ToolsOptionDescription(FEATURE_FIRST+6)).find(L"网格变形")==std::wstring::npos);
            CSPPLUS_REQUIRE(std::wstring(ToolsOptionDescription(FEATURE_FIRST+11)).find(L"吸色")==std::wstring::npos);
            CSPPLUS_REQUIRE(std::wstring(ToolsOptionDescription(STATIC_FILTER6_ID)).find(L"滤镜++")==std::wstring::npos);
            // Verify English About content switches cleanly and contains zero third-party app names
            CspPlus::UiLanguage::SetMode(CspPlus::UiLanguage::Mode::EnUS);
            const std::wstring aboutTitleEn(AboutContent::LocalizedTitle());
            const std::wstring aboutBodyEn(AboutContent::LocalizedText());
            const std::wstring dlgTitleEn(ToolPlusAboutContent::LocalizedTitle());
            const std::wstring dlgBodyEn(ToolPlusAboutContent::LocalizedText());
            CSPPLUS_REQUIRE(aboutTitleEn==L"About CSP Tool PLUS"&&dlgTitleEn==L"About CSP Tool PLUS");
            CSPPLUS_REQUIRE(aboutBodyEn.find(L"Disclaimer")!=std::wstring::npos&&dlgBodyEn.find(L"Key Features")!=std::wstring::npos);
            const std::wstring bannedApp1 = std::wstring(L"Photo") + L"shop";
            const std::wstring bannedApp2 = std::wstring(L"S") + L"AI";
            CSPPLUS_REQUIRE(aboutBodyEn.find(bannedApp1)==std::wstring::npos&&dlgBodyEn.find(bannedApp2)==std::wstring::npos);
            CspPlus::UiLanguage::SetMode(CspPlus::UiLanguage::Mode::ZhCN);
        }
    }
    printf("PASS native-style settings layout for %s: compact groups, left sidebar (全局开关/图层描述排列/工作时间格式/历史记录/笔刷优化（实验性）), 智能翻转 label, native BrushOptimize ComboBox geometry, adaptive 0xbe0004 pane geometry, 26 native Pref guards, readable fonts at 100/125/150/200%%, monitor bounds, isolated auto action, stable IDs, every feature mask round-trips\n",CspHost::Name());
}
int wmain(int argc,wchar_t** argv){
    CheckFunctionControls(CspHost::Csp510Hash);
    CheckFunctionControls(CspHost::Udm405Hash);
    { const bool _csp_ok = static_cast<bool>(CspHost::Select(CspHost::Csp510Hash)); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspHost::Select(CspHost::Csp510Hash)"); }
    for(unsigned old=0;old<=CspFeatures::All;++old)for(unsigned requested=0;requested<=CspFeatures::All;++requested)for(unsigned available=0;available<=CspFeatures::All;++available){
        if((old|requested|available)&~CspFeatures::All)continue;
        auto next=CspFeatures::Merge(old,requested,available);
        CSPPLUS_REQUIRE((next&available)==(requested&available));
        CSPPLUS_REQUIRE((next&~available)==(old&~available));
    }
    std::wstring formatted,formatError;
    CSPPLUS_REQUIRE(FormatDuration(DEFAULT_FORMAT,3723000,formatted,formatError)&&formatted==L"1 小时 02 分 03 秒");
    CSPPLUS_REQUIRE(FormatDuration(DEFAULT_FORMAT,0,formatted,formatError)&&formatted==L"0 小时 00 分 00 秒");
    puts("PASS feature settings masks: unavailable options preserved; new single-H default formats zero and elapsed hours");
    auto inset=[](unsigned index,COLORREF color,COLORREF delta){return NativeSkin::ToRGB(NativeSkin::InsetColor(index,NativeSkin::FromRGB(color),NativeSkin::FromRGB(delta)));};
    CSPPLUS_REQUIRE(inset(6,RGB(240,240,240),RGB(10,10,10))==RGB(230,230,230));
    CSPPLUS_REQUIRE(inset(6,RGB(191,191,191),RGB(10,10,10))==RGB(181,181,181));
    CSPPLUS_REQUIRE(inset(6,RGB(78,78,78),RGB(15,15,15))==RGB(63,63,63));
    CSPPLUS_REQUIRE(inset(6,RGB(60,60,60),RGB(15,15,15))==RGB(45,45,45));
    CSPPLUS_REQUIRE(inset(6,RGB(5,30,100),RGB(10,20,40))==RGB(0,10,60));
    CSPPLUS_REQUIRE(inset(16,RGB(94,103,123),RGB(15,15,15))==RGB(87,96,116));
    CSPPLUS_REQUIRE(inset(7,RGB(218,218,218),RGB(15,15,15))==RGB(218,218,218));
    CSPPLUS_REQUIRE(inset(51,RGB(114,114,114),RGB(15,15,15))==RGB(114,114,114));
    puts("PASS 8 native inset theme cases: light/dark intensity, RGB clamp, half delta and unchanged roles");
    CSPPLUS_REQUIRE(argc==2);auto ini=argv[1];
    // Isolate legacy sentinel directory for the entire test run so tests never read or clean up the user's real %LOCALAPPDATA%\CSPPlus files.
    const std::wstring isolatedSentinelDir=std::wstring(ini)+L".isolated_sentinels";
    ExperimentalSentinelBridge::dirOverride=isolatedSentinelDir;
    { const bool _csp_ok = static_cast<bool>(WritePrivateProfileStringW(L"BatchEffects",L"DetailedHistory",nullptr,ini)); CSPPLUS_REQUIRE_MSG(_csp_ok, "WritePrivateProfileStringW(L\"BatchEffects\",L\"DetailedHistory\",nullptr,ini)"); }
    { const bool _csp_ok = static_cast<bool>(WritePrivateProfileStringW(L"WorkTime",L"Enabled",L"1",ini)); CSPPLUS_REQUIRE_MSG(_csp_ok, "WritePrivateProfileStringW(L\"WorkTime\",L\"Enabled\",L\"1\",ini)"); }
    { const bool _csp_ok = static_cast<bool>(WritePrivateProfileStringW(L"Other",L"Keep",L"yes",ini)); CSPPLUS_REQUIRE_MSG(_csp_ok, "WritePrivateProfileStringW(L\"Other\",L\"Keep\",L\"yes\",ini)"); }
    InitializeCspPlus(GetModuleHandleW(nullptr),nullptr,ini);
    CSPPLUS_REQUIRE(!GetDetailedEffectsHistory());
    // Global UI language INI persistence round-trip
    CSPPLUS_REQUIRE(SaveUiLanguageMode(CspPlus::UiLanguage::Mode::EnUS));
    CspPlus::UiLanguage::ResetForTests();
    InitializeCspPlus(GetModuleHandleW(nullptr),nullptr,ini);
    CSPPLUS_REQUIRE(CspPlus::UiLanguage::GetMode()==CspPlus::UiLanguage::Mode::EnUS&&CspPlus::UiLanguage::IsEnglish());
    CSPPLUS_REQUIRE(SaveUiLanguageMode(CspPlus::UiLanguage::Mode::Auto));
    CspPlus::UiLanguage::ResetForTests();
    InitializeCspPlus(GetModuleHandleW(nullptr),nullptr,ini);
    CSPPLUS_REQUIRE(CspPlus::UiLanguage::GetMode()==CspPlus::UiLanguage::Mode::Auto);
    // Persist ZhCN in the test INI so subsequent InitializeCspPlus() reloads stay deterministic on non-zh OS locales.
    CSPPLUS_REQUIRE(SaveUiLanguageMode(CspPlus::UiLanguage::Mode::ZhCN));
    CspPlus::UiLanguage::ResetForTests();
    InitializeCspPlus(GetModuleHandleW(nullptr),nullptr,ini);
    CSPPLUS_REQUIRE(CspPlus::UiLanguage::GetMode()==CspPlus::UiLanguage::Mode::ZhCN&&!CspPlus::UiLanguage::IsEnglish());
    // Existing detailed mode, invalid values and missing keys must all use one
    // history record. Initialization must not rewrite unrelated preferences.
    for(const wchar_t* legacy:{L"0",L"1",L"invalid"}){
        { const bool _csp_ok = static_cast<bool>(WritePrivateProfileStringW(L"BatchEffects",L"DetailedHistory",legacy,ini)); CSPPLUS_REQUIRE_MSG(_csp_ok, "WritePrivateProfileStringW(L\"BatchEffects\",L\"DetailedHistory\",legacy,ini)"); }
        PublishEffectsHistory(true);
        InitializeCspPlus(GetModuleHandleW(nullptr),nullptr,ini);
        CSPPLUS_REQUIRE(!GetDetailedEffectsHistory());
        wchar_t stored[20]{};GetPrivateProfileStringW(L"BatchEffects",L"DetailedHistory",L"",stored,20,ini);
        CSPPLUS_REQUIRE(std::wstring(stored)==legacy);
    }
    const wchar_t* cases[]={L"HH 小时 mm 分 ss 秒",L"HH:mm:ss",L"H小时m分s秒",L"'Time: 'HH:mm:ss",L"'T 'H' hours'",L" H:mm:ss ",L"\"H\""};
    for(auto pattern:cases){
        auto generation=GetWorkTimeStyle().generation;
        { const bool _csp_ok = static_cast<bool>(SaveStyle(true,pattern)); CSPPLUS_REQUIRE_MSG(_csp_ok, "SaveStyle(true,pattern)"); }CSPPLUS_REQUIRE(GetWorkTimeStyle().generation==generation+1);
        InitializeCspPlus(GetModuleHandleW(nullptr),nullptr,ini);
        CSPPLUS_REQUIRE(GetWorkTimeStyle().enabled&&GetWorkTimeStyle().pattern==pattern);
        CSPPLUS_REQUIRE(!GetDetailedEffectsHistory());
        CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"WorkTime",L"Enabled",0,ini)==1);
        wchar_t keep[20];GetPrivateProfileStringW(L"Other",L"Keep",L"",keep,20,ini);CSPPLUS_REQUIRE(std::wstring(keep)==L"yes");
    }
    { const bool _csp_ok = static_cast<bool>(SaveStyle(false,L"H小时m分s秒")); CSPPLUS_REQUIRE_MSG(_csp_ok, "SaveStyle(false,L\"H小时m分s秒\")"); }InitializeCspPlus(GetModuleHandleW(nullptr),nullptr,ini);
    CSPPLUS_REQUIRE(!GetWorkTimeStyle().enabled&&GetWorkTimeStyle().pattern==L"H小时m分s秒");
    { const bool _csp_ok = static_cast<bool>(SaveStyle(false,L"HH 小时 mm 分 ss 秒")); CSPPLUS_REQUIRE_MSG(_csp_ok, "SaveStyle(false,L\"HH 小时 mm 分 ss 秒\")"); }InitializeCspPlus(GetModuleHandleW(nullptr),nullptr,ini);
    CSPPLUS_REQUIRE(!GetWorkTimeStyle().enabled&&GetWorkTimeStyle().pattern==DEFAULT_FORMAT);
    { const bool _csp_ok = static_cast<bool>(WritePrivateProfileStringW(L"Display",L"DurationFormat",nullptr,ini)); CSPPLUS_REQUIRE_MSG(_csp_ok, "WritePrivateProfileStringW(L\"Display\",L\"DurationFormat\",nullptr,ini)"); }
    InitializeCspPlus(GetModuleHandleW(nullptr),nullptr,ini);CSPPLUS_REQUIRE(GetWorkTimeStyle().pattern==L"H 小时 mm 分 ss 秒");
    { const bool _csp_ok = static_cast<bool>(SaveStyle(false,L"H:mm")); CSPPLUS_REQUIRE_MSG(_csp_ok, "SaveStyle(false,L\"H:mm\")"); }{ const bool _csp_ok = static_cast<bool>(WritePrivateProfileStringW(L"Display",L"DurationFormat",L"invalid",ini)); CSPPLUS_REQUIRE_MSG(_csp_ok, "WritePrivateProfileStringW(L\"Display\",L\"DurationFormat\",L\"invalid\",ini)"); }
    InitializeCspPlus(GetModuleHandleW(nullptr),nullptr,ini);CSPPLUS_REQUIRE(GetWorkTimeStyle().pattern==L"H 小时 mm 分 ss 秒");
    // History config round-trip & failed-save rollback atomicity.
    CSPPLUS_REQUIRE(!HistoryModule::GetSettings().skipCanvasRotateFlip);
    { const bool _csp_ok = static_cast<bool>(SaveHistorySettings({true})); CSPPLUS_REQUIRE_MSG(_csp_ok, "SaveHistorySettings({true})"); }
    CSPPLUS_REQUIRE(HistoryModule::GetSettings().skipCanvasRotateFlip&&HistoryModule::stubActive);
    CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"History",L"SkipCanvasRotateFlip",0,ini)==1);
    InitializeCspPlus(GetModuleHandleW(nullptr),nullptr,ini);
    CSPPLUS_REQUIRE(HistoryModule::GetSettings().skipCanvasRotateFlip&&HistoryModule::stubActive);
    { const bool _csp_ok = static_cast<bool>(SaveHistorySettings({false})); CSPPLUS_REQUIRE_MSG(_csp_ok, "SaveHistorySettings({false})"); }
    CSPPLUS_REQUIRE(!HistoryModule::GetSettings().skipCanvasRotateFlip&&!HistoryModule::stubActive);
    CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"History",L"SkipCanvasRotateFlip",1,ini)==0);
    // CanvasFlip pivot mode quick-switch round-trip (3-way SmartCenter/BrushCursor/WindowCenter + legacy INI migration).
    CSPPLUS_REQUIRE(CanvasFlipModule::GetSettings().enabled&&CanvasFlipModule::GetPivotMode()==CanvasFlipModule::PivotMode::SmartCenter);
    { const bool _csp_ok = static_cast<bool>(SaveCanvasFlipPivotMode(CanvasFlipModule::PivotMode::BrushCursor)); CSPPLUS_REQUIRE_MSG(_csp_ok, "SaveCanvasFlipPivotMode(CanvasFlipModule::PivotMode::BrushCursor)"); }
    CSPPLUS_REQUIRE(CanvasFlipModule::GetPivotMode()==CanvasFlipModule::PivotMode::BrushCursor&&CanvasFlipModule::cfActivePivot==CanvasFlipModule::PivotMode::BrushCursor);
    CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"CanvasFlip",L"PivotMode",-1,ini)==1);
    CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"CanvasFlip",L"FlipAroundBrush",0,ini)==1);
    InitializeCspPlus(GetModuleHandleW(nullptr),nullptr,ini);
    CSPPLUS_REQUIRE(CanvasFlipModule::GetSettings().enabled&&CanvasFlipModule::GetPivotMode()==CanvasFlipModule::PivotMode::BrushCursor);
    { const bool _csp_ok = static_cast<bool>(SaveCanvasFlipPivotMode(CanvasFlipModule::PivotMode::WindowCenter)); CSPPLUS_REQUIRE_MSG(_csp_ok, "SaveCanvasFlipPivotMode(CanvasFlipModule::PivotMode::WindowCenter)"); }
    CSPPLUS_REQUIRE(CanvasFlipModule::GetPivotMode()==CanvasFlipModule::PivotMode::WindowCenter&&CanvasFlipModule::cfActivePivot==CanvasFlipModule::PivotMode::WindowCenter);
    CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"CanvasFlip",L"PivotMode",-1,ini)==2);
    CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"CanvasFlip",L"FlipAroundBrush",1,ini)==0);
    InitializeCspPlus(GetModuleHandleW(nullptr),nullptr,ini);
    CSPPLUS_REQUIRE(CanvasFlipModule::GetSettings().enabled&&CanvasFlipModule::GetPivotMode()==CanvasFlipModule::PivotMode::WindowCenter);
    // Legacy INI migration: PivotMode absent + FlipAroundBrush=1 still restores BrushCursor cleanly.
    { const bool _csp_ok = static_cast<bool>(WritePrivateProfileStringW(L"CanvasFlip",L"PivotMode",nullptr,ini)); CSPPLUS_REQUIRE_MSG(_csp_ok, "WritePrivateProfileStringW(L\"CanvasFlip\",L\"PivotMode\",nullptr,ini)"); }
    { const bool _csp_ok = static_cast<bool>(WritePrivateProfileStringW(L"CanvasFlip",L"FlipAroundBrush",L"1",ini)); CSPPLUS_REQUIRE_MSG(_csp_ok, "WritePrivateProfileStringW(L\"CanvasFlip\",L\"FlipAroundBrush\",L\"1\",ini)"); }
    InitializeCspPlus(GetModuleHandleW(nullptr),nullptr,ini);
    CSPPLUS_REQUIRE(CanvasFlipModule::GetPivotMode()==CanvasFlipModule::PivotMode::BrushCursor);
    { const bool _csp_ok = static_cast<bool>(SaveCanvasFlipPivotMode(CanvasFlipModule::PivotMode::SmartCenter)); CSPPLUS_REQUIRE_MSG(_csp_ok, "SaveCanvasFlipPivotMode(CanvasFlipModule::PivotMode::SmartCenter)"); }
    CSPPLUS_REQUIRE(CanvasFlipModule::GetSettings().enabled&&CanvasFlipModule::GetPivotMode()==CanvasFlipModule::PivotMode::SmartCenter);
    CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"CanvasFlip",L"PivotMode",-1,ini)==0);
    CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"CanvasFlip",L"FlipAroundBrush",1,ini)==0);
    // BrushSizeHud TriggerMods INI persistence round-trip (default Ctrl+Alt, custom Ctrl+Shift, shortcut-only 0).
    {
        auto hud=BrushSizeHudMath::DefaultConfig();
        CSPPLUS_REQUIRE(hud.triggerMods==BrushSizeHudMath::kDefaultTriggerMods);
        hud.triggerMods=BrushSizeHudMath::kModCtrl|BrushSizeHudMath::kModShift;
        { const bool _csp_ok = static_cast<bool>(SaveBrushSizeHudSettings(hud)); CSPPLUS_REQUIRE_MSG(_csp_ok, "SaveBrushSizeHudSettings(hud)"); }
        CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"BrushSizeHud",L"TriggerMods",99,ini)==static_cast<INT>(BrushSizeHudMath::kModCtrl|BrushSizeHudMath::kModShift));
        InitializeCspPlus(GetModuleHandleW(nullptr),nullptr,ini);
        CSPPLUS_REQUIRE(BrushSizeHudModule::GetConfig().triggerMods==(BrushSizeHudMath::kModCtrl|BrushSizeHudMath::kModShift));
        hud.triggerMods=BrushSizeHudMath::kModNone;
        { const bool _csp_ok = static_cast<bool>(SaveBrushSizeHudSettings(hud)); CSPPLUS_REQUIRE_MSG(_csp_ok, "SaveBrushSizeHudSettings(hud)"); }
        InitializeCspPlus(GetModuleHandleW(nullptr),nullptr,ini);
        CSPPLUS_REQUIRE(BrushSizeHudModule::GetConfig().triggerMods==BrushSizeHudMath::kModNone);
        hud=BrushSizeHudMath::DefaultConfig();
        CSPPLUS_REQUIRE(!hud.tipColorPreview);
        hud.tipColorPreview=true;
        hud.offsetX=-45;
        hud.offsetY=-120;
        { const bool _csp_ok = static_cast<bool>(SaveBrushSizeHudSettings(hud)); CSPPLUS_REQUIRE_MSG(_csp_ok, "SaveBrushSizeHudSettings(hud)"); }
        CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"BrushSizeHud",L"TipColorPreview",0,ini)==1);
        InitializeCspPlus(GetModuleHandleW(nullptr),nullptr,ini);
        CSPPLUS_REQUIRE(BrushSizeHudModule::GetConfig().tipColorPreview);
        CSPPLUS_REQUIRE(BrushSizeHudModule::GetConfig().offsetX==-45&&BrushSizeHudModule::GetConfig().offsetY==-120);
        hud=BrushSizeHudMath::DefaultConfig();
        { const bool _csp_ok = static_cast<bool>(SaveBrushSizeHudSettings(hud)); CSPPLUS_REQUIRE_MSG(_csp_ok, "SaveBrushSizeHudSettings(hud)"); }
        InitializeCspPlus(GetModuleHandleW(nullptr),nullptr,ini);
        CSPPLUS_REQUIRE(BrushSizeHudModule::GetConfig().triggerMods==BrushSizeHudMath::kDefaultTriggerMods);
        CSPPLUS_REQUIRE(!BrushSizeHudModule::GetConfig().tipColorPreview);
        CSPPLUS_REQUIRE(BrushSizeHudModule::GetConfig().offsetX==BrushSizeHudMath::kDefaultOffsetX&&BrushSizeHudModule::GetConfig().offsetY==BrushSizeHudMath::kDefaultOffsetY);
    }
    // CanvasFlip hold interval validation (0~1 s, default 0.3 s), INI round-trip & failed-save rollback atomicity.
    {
        uint32_t v=9999;
        CSPPLUS_REQUIRE(CanvasFlipModule::kDefaultHoldIntervalMs==300&&CanvasFlipModule::kMaxHoldIntervalMs==1000);
        CSPPLUS_REQUIRE(ParseFlipHoldIntervalMs(L"0",v)&&v==0);
        CSPPLUS_REQUIRE(ParseFlipHoldIntervalMs(L" 350 ",v)&&v==350);
        CSPPLUS_REQUIRE(ParseFlipHoldIntervalMs(L"1000",v)&&v==1000);
        CSPPLUS_REQUIRE(!ParseFlipHoldIntervalMs(L"",v)&&!ParseFlipHoldIntervalMs(L"-1",v)&&!ParseFlipHoldIntervalMs(L"1001",v)&&!ParseFlipHoldIntervalMs(L"200ms",v));
        // Decimal seconds parser & formatter (0~1 s -> 0~1000 ms).
        CSPPLUS_REQUIRE(ParseFlipHoldIntervalSecondsToMs(L"0",v)&&v==0&&FormatFlipHoldIntervalSeconds(v)==L"0");
        CSPPLUS_REQUIRE(ParseFlipHoldIntervalSecondsToMs(L"0.3",v)&&v==300&&FormatFlipHoldIntervalSeconds(v)==L"0.3");
        CSPPLUS_REQUIRE(ParseFlipHoldIntervalSecondsToMs(L"0.25",v)&&v==250&&FormatFlipHoldIntervalSeconds(v)==L"0.25");
        CSPPLUS_REQUIRE(ParseFlipHoldIntervalSecondsToMs(L"0.125",v)&&v==125&&FormatFlipHoldIntervalSeconds(v)==L"0.125");
        CSPPLUS_REQUIRE(ParseFlipHoldIntervalSecondsToMs(L" .5 ",v)&&v==500&&FormatFlipHoldIntervalSeconds(v)==L"0.5");
        CSPPLUS_REQUIRE(ParseFlipHoldIntervalSecondsToMs(L"0.05",v)&&v==50&&FormatFlipHoldIntervalSeconds(v)==L"0.05");
        CSPPLUS_REQUIRE(ParseFlipHoldIntervalSecondsToMs(L"1",v)&&v==1000&&FormatFlipHoldIntervalSeconds(v)==L"1");
        CSPPLUS_REQUIRE(ParseFlipHoldIntervalSecondsToMs(L"1.000",v)&&v==1000&&FormatFlipHoldIntervalSeconds(v)==L"1");
        CSPPLUS_REQUIRE(ParseFlipHoldIntervalSecondsToMs(L"0.1256",v)&&v==126);
        CSPPLUS_REQUIRE(ParseFlipHoldIntervalSecondsToMs(L"0.0004",v)&&v==0);
        CSPPLUS_REQUIRE(!ParseFlipHoldIntervalSecondsToMs(L"",v)&&!ParseFlipHoldIntervalSecondsToMs(L".",v));
        CSPPLUS_REQUIRE(!ParseFlipHoldIntervalSecondsToMs(L"1.",v)&&!ParseFlipHoldIntervalSecondsToMs(L"-0.2",v));
        CSPPLUS_REQUIRE(!ParseFlipHoldIntervalSecondsToMs(L"1.001",v)&&!ParseFlipHoldIntervalSecondsToMs(L"1.0006",v));
        CSPPLUS_REQUIRE(!ParseFlipHoldIntervalSecondsToMs(L"1.5",v)&&!ParseFlipHoldIntervalSecondsToMs(L"5",v)&&!ParseFlipHoldIntervalSecondsToMs(L"1.2.3",v)&&!ParseFlipHoldIntervalSecondsToMs(L"0.3s",v));
        CSPPLUS_REQUIRE(CanvasFlipModule::GetHoldIntervalMs()==CanvasFlipModule::kDefaultHoldIntervalMs);
        { const bool _csp_ok = static_cast<bool>(SaveCanvasFlipHoldIntervalMs(350)); CSPPLUS_REQUIRE_MSG(_csp_ok, "SaveCanvasFlipHoldIntervalMs(350)"); }
        CSPPLUS_REQUIRE(CanvasFlipModule::GetHoldIntervalMs()==350&&CanvasFlipModule::cfActiveHoldMs==350);
        CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"CanvasFlip",L"HoldIntervalMs",0,ini)==350);
        InitializeCspPlus(GetModuleHandleW(nullptr),nullptr,ini);
        CSPPLUS_REQUIRE(CanvasFlipModule::GetHoldIntervalMs()==350&&CanvasFlipModule::cfActiveHoldMs==350);
        { const bool _csp_ok = static_cast<bool>(SaveCanvasFlipHoldIntervalMs(0)); CSPPLUS_REQUIRE_MSG(_csp_ok, "SaveCanvasFlipHoldIntervalMs(0)"); }
        InitializeCspPlus(GetModuleHandleW(nullptr),nullptr,ini);
        CSPPLUS_REQUIRE(CanvasFlipModule::GetHoldIntervalMs()==0&&CanvasFlipModule::cfActiveHoldMs==0);
        { const bool _csp_ok = static_cast<bool>(SaveCanvasFlipHoldIntervalMs(CanvasFlipModule::kDefaultHoldIntervalMs)); CSPPLUS_REQUIRE_MSG(_csp_ok, "SaveCanvasFlipHoldIntervalMs(CanvasFlipModule::kDefaultHoldIntervalMs)"); }
        InitializeCspPlus(GetModuleHandleW(nullptr),nullptr,ini);
        CSPPLUS_REQUIRE(CanvasFlipModule::GetHoldIntervalMs()==CanvasFlipModule::kDefaultHoldIntervalMs);
    }
    // ScrollbarHide per-palette INI persistence round-trip (preserving unrelated keys).
    { const bool _csp_ok = static_cast<bool>(SaveScrollbarHiddenPalettes(L"图层|工具属性|素材%5B所有素材%5D")); CSPPLUS_REQUIRE_MSG(_csp_ok, "SaveScrollbarHiddenPalettes(L\"图层|工具属性|素材%5B所有素材%5D\")"); }
    InitializeCspPlus(GetModuleHandleW(nullptr),nullptr,ini);
    CSPPLUS_REQUIRE(ScrollbarHideModule::shHiddenRaw==L"图层|工具属性|素材%5B所有素材%5D");
    { const bool _csp_ok = static_cast<bool>(SaveScrollbarHiddenPalettes(L"")); CSPPLUS_REQUIRE_MSG(_csp_ok, "SaveScrollbarHiddenPalettes(L\"\")"); }
    InitializeCspPlus(GetModuleHandleW(nullptr),nullptr,ini);
    CSPPLUS_REQUIRE(ScrollbarHideModule::shHiddenRaw.empty());
    // MixPalette default ON & INI persistence round-trip.
    CSPPLUS_REQUIRE(MixPaletteModule::Requested()&&MixPaletteModule::Active());
    { const bool _csp_ok = static_cast<bool>(WritePrivateProfileStringW(L"MixPalette",L"Enabled",L"0",ini)); CSPPLUS_REQUIRE_MSG(_csp_ok, "WritePrivateProfileStringW(L\"MixPalette\",L\"Enabled\",L\"0\",ini)"); }
    InitializeCspPlus(GetModuleHandleW(nullptr),nullptr,ini);
    CSPPLUS_REQUIRE(!MixPaletteModule::Requested()&&!MixPaletteModule::Active());
    { const bool _csp_ok = static_cast<bool>(WritePrivateProfileStringW(L"MixPalette",L"Enabled",L"1",ini)); CSPPLUS_REQUIRE_MSG(_csp_ok, "WritePrivateProfileStringW(L\"MixPalette\",L\"Enabled\",L\"1\",ini)"); }
    InitializeCspPlus(GetModuleHandleW(nullptr),nullptr,ini);
    CSPPLUS_REQUIRE(MixPaletteModule::Requested()&&MixPaletteModule::Active());

    // BrushOptimize (Page 4) native ComboBox, persistence round-trip, apply failure & INI rollback atomicity.
    {
        static BrushOptimizeConfig mockLive{};
        static bool mockAvailable=true;
        static bool mockFailApply=false;
        static int mockApplyCalls=0;
        mockLive={};mockAvailable=true;mockFailApply=false;mockApplyCalls=0;
        BrushOptimizeBridge::queryOverride=[](BrushOptimizeSettingsV1* out)->BOOL{
            if(!mockAvailable||!out||out->structSize!=sizeof(BrushOptimizeSettingsV1)||out->version!=1)return FALSE;
            *out=mockLive.ToAbi();
            out->runtimeStatus=1u;
            return TRUE;
        };
        BrushOptimizeBridge::applyOverride=[](HWND,const BrushOptimizeSettingsV1* desired)->BOOL{
            ++mockApplyCalls;
            if(!mockAvailable||mockFailApply||!desired||desired->structSize!=sizeof(BrushOptimizeSettingsV1)||desired->version!=1)return FALSE;
            mockLive=BrushOptimizeConfig::FromAbi(*desired);
            return TRUE;
        };
        { const bool _csp_ok = static_cast<bool>(CspHost::Select(Csp515::Hash)); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspHost::Select(Csp515::Hash)"); }
        InitializeCspPlus(GetModuleHandleW(nullptr),nullptr,ini);
        // Defaults: master OFF, all optimizations OFF, catchupShowPath ON.
        CSPPLUS_REQUIRE(!BrushOptimizeBridge::savedConfig.master&&!BrushOptimizeBridge::savedConfig.NeedsStartupApply());
        CSPPLUS_REQUIRE(!BrushOptimizeBridge::savedConfig.catchup&&BrushOptimizeBridge::savedConfig.catchupShowPath);
        CSPPLUS_REQUIRE(!BrushOptimizeBridge::savedConfig.tipCursor&&!BrushOptimizeBridge::savedConfig.ownedCpu&&!BrushOptimizeBridge::savedConfig.gpuVram);
        CSPPLUS_REQUIRE(!BrushOptimizeBridge::savedConfig.vramMipmap);
        CSPPLUS_REQUIRE(!BrushOptimizeBridge::savedConfig.drawingOpt&&!BrushOptimizeBridge::savedConfig.regionTail);
        CSPPLUS_REQUIRE(!BrushOptimizeBridge::savedConfig.hoverDedup&&!BrushOptimizeBridge::savedConfig.pacing);
        CSPPLUS_REQUIRE(!BrushOptimizeBridge::savedConfig.dragOpt&&!BrushOptimizeBridge::savedConfig.previewQueue);

        // Exercise real hidden Win32 page controls, master gating, native COMBOBOX & hover descriptions.
        HWND hostDlg=CreateWindowExW(0,L"STATIC",L"",WS_POPUP,0,0,500,500,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        CSPPLUS_REQUIRE(hostDlg);
        DialogState ds{};
        ds.nativeHosted=true;
        ds.dpi=96;
        ds.activePage=SettingsPage::BrushOptimize;
        ds.pageMetrics=ComputePageBodyMetrics(464,490,0,0,true);
        ds.brushAvailable=true;
        ds.brushBusy=false;
        ds.hudAvailable=true;
        ds.hudDraft=BrushSizeHudMath::DefaultConfig();
        ds.initialHud=ds.hudDraft;
        ds.brushDraft=BrushOptimizeBridge::savedConfig;
        ds.initialBrush=ds.brushDraft;
        PopulateAllSettingsPages(hostDlg,&ds);
        RefreshBrushOptimizeControls(hostDlg,&ds);
        HWND holdEdit=GetDlgItem(hostDlg,ID_FLIP_HOLD_INTERVAL);
        CSPPLUS_REQUIRE(holdEdit&&(GetWindowLongPtrW(holdEdit,GWL_STYLE)&ES_NUMBER)==0);
        wchar_t holdInitText[16]{};
        GetWindowTextW(holdEdit,holdInitText,_countof(holdInitText));
        CSPPLUS_REQUIRE(std::wstring(holdInitText)==L"0.3");
        // Verify Page 0 (全局开关) hover hit-test & dynamic bottom description across all switches, hold interval & filters.
        {
            ds.activePage=SettingsPage::Tools;
            wchar_t tBuf[512]{};
            GetDlgItemTextW(hostDlg,STATIC_TOOLS_TIP_ID,tBuf,_countof(tBuf));
            CSPPLUS_REQUIRE(std::wstring(tBuf)==ToolsOptionDescription(0));
            constexpr int toolsHoverIds[]={
                FEATURE_FIRST,FEATURE_FIRST+3,FEATURE_FIRST+4,
                FEATURE_FIRST+6,FEATURE_FIRST+7,FEATURE_FIRST+9,FEATURE_FIRST+10,FEATURE_FIRST+11,
                STATIC_FLIP_HOLD_LABEL_ID,ID_FLIP_HOLD_INTERVAL,STATIC_FLIP_HOLD_UNIT_ID,
                STATIC_FILTER1_ID
            };
            for(int hid:toolsHoverIds){
                RECT hr{};{ const bool _csp_ok = static_cast<bool>(ComputePageControlRect(&ds,hid,hr)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ComputePageControlRect(&ds,hid,hr)"); }
                POINT mid{(hr.left+hr.right)/2,(hr.top+hr.bottom)/2};
                CSPPLUS_REQUIRE(HitTestToolsOption(&ds,mid)==hid);
                SetToolsHoverId(hostDlg,&ds,hid);
                GetDlgItemTextW(hostDlg,STATIC_TOOLS_TIP_ID,tBuf,_countof(tBuf));
                CSPPLUS_REQUIRE(std::wstring(tBuf)==FormatToolsOptionTip(hid,&ds));
                CSPPLUS_REQUIRE(std::wstring(tBuf)!=ToolsOptionDescription(0));
            }
            // 性能优化 always displays ONLY 1 consolidated slot (流畅滤镜：已加载 / 未加载); slots 1..5 MUST stay hidden!
            CSPPLUS_REQUIRE(ds.filterSlots.size()==1);
            CSPPLUS_REQUIRE(std::wstring(TightControlLabelText(&ds,STATIC_FILTER1_ID))==L"流畅滤镜：未加载");
            for(int si=1;si<kMaxFilterCategorySlots;++si){
                CSPPLUS_REQUIRE(std::wstring(TightControlLabelText(&ds,kFilterSlotIds[si])).empty());
                CSPPLUS_REQUIRE(!IsWindowVisible(GetDlgItem(hostDlg,kFilterSlotIds[si])));
            }
            // Verify runtime smooth filter notifications & single consolidated 流畅滤镜 status!
            {
                gTestLoadedFilterCategories.clear();
                companionSmoothFiltersMask.store(0,std::memory_order_release);
                NativeFilterPassModule::nfpActive=false;
                DialogState fds{};
                ReadFunctionSettings(fds.features);
                RefreshFilterCategorySlots(&fds);
                CSPPLUS_REQUIRE((fds.features.filters&28u)==0);
                CSPPLUS_REQUIRE(fds.filterSlots.size()==1);
                CSPPLUS_REQUIRE(std::wstring(TightControlLabelText(&fds,STATIC_FILTER1_ID))==L"流畅滤镜：未加载");
                CSPPLUS_REQUIRE(std::wstring(TightControlLabelText(&fds,STATIC_FILTER2_ID)).empty());
                CSPPlus_NotifySmoothFilterLoaded("SmoothFilter_RadialBlur");
                CSPPlus_NotifySmoothFilterLoaded("SmoothFilter_RotationBlur");
                CSPPlus_NotifySmoothFilterLoaded("SmoothFilter_LensBlur");
                CSPPlus_NotifySmoothFilterLoaded("UnknownFilter");
                CSPPlus_NotifySmoothFilterLoaded(nullptr);
                ReadFunctionSettings(fds.features);
                RefreshFilterCategorySlots(&fds);
                CSPPLUS_REQUIRE((fds.features.filters&4u)!=0&&(fds.features.filters&8u)!=0&&(fds.features.filters&16u)!=0);
                // Even with multiple blur plugins loaded, Settings shows ONLY consolidated "流畅滤镜：已加载"!
                CSPPLUS_REQUIRE(fds.filterSlots.size()==1);
                CSPPLUS_REQUIRE(std::wstring(TightControlLabelText(&fds,STATIC_FILTER1_ID))==L"流畅滤镜：已加载");
                CSPPLUS_REQUIRE(std::wstring(TightControlLabelText(&fds,STATIC_FILTER2_ID)).empty());
                CSPPLUS_REQUIRE(FormatToolsOptionTip(STATIC_FILTER1_ID,&fds).find(L"模糊")!=std::wstring::npos);

                // Even when live menu reports multiple native parent categories, ONLY 1 consolidated "流畅滤镜：已加载" slot is shown!
                gTestLoadedFilterCategories={
                    {L"模糊",{L"高斯模糊",L"移动模糊",L"径向模糊",L"旋转模糊",L"镜头模糊"}},
                    {L"变换",{L"失真修正",L"鱼眼镜头"}},
                    {L"效果",{L"马赛克",L"色差（色偏）"}},
                    {L"修正线条绘制",{L"清理杂点",L"修正线宽"}}
                };
                RefreshFilterCategorySlots(&fds);
                CSPPLUS_REQUIRE(fds.filterSlots.size()==1);
                CSPPLUS_REQUIRE(std::wstring(TightControlLabelText(&fds,STATIC_FILTER1_ID))==L"流畅滤镜：已加载");
                for(int si=1;si<kMaxFilterCategorySlots;++si){
                    CSPPLUS_REQUIRE(std::wstring(TightControlLabelText(&fds,kFilterSlotIds[si])).empty());
                }
                CSPPLUS_REQUIRE(FormatToolsOptionTip(STATIC_FILTER1_ID,&fds).find(L"模糊")!=std::wstring::npos);
                CSPPLUS_REQUIRE(FormatToolsOptionTip(STATIC_FILTER1_ID,&fds).find(L"变换")!=std::wstring::npos);
                // NativeFilterPassModule alone also flips status to "流畅滤镜：已加载"
                gTestLoadedFilterCategories.clear();
                companionSmoothFiltersMask.store(0,std::memory_order_release);
                NativeFilterPassModule::nfpActive=true;
                ReadFunctionSettings(fds.features);
                RefreshFilterCategorySlots(&fds);
                CSPPLUS_REQUIRE(fds.filterSlots.size()==1);
                CSPPLUS_REQUIRE(std::wstring(TightControlLabelText(&fds,STATIC_FILTER1_ID))==L"流畅滤镜：已加载");
                NativeFilterPassModule::nfpActive=false;
            }
            // Once hovered, leaving onto empty space retains the last hovered description (never reverts to initial prompt).
            CSPPLUS_REQUIRE(HitTestToolsOption(&ds,{2,2})==0);
            // Trailing empty space to the right of tightened options must NOT trigger hover!
            constexpr int trimmedToolsIds[]={FEATURE_FIRST+4,FEATURE_FIRST+6,FEATURE_FIRST+10,FEATURE_FIRST+11,STATIC_FLIP_HOLD_UNIT_ID,STATIC_FILTER1_ID};
            for(int trimmedId:trimmedToolsIds){
                RECT tr{};{ const bool _csp_ok = static_cast<bool>(ComputePageControlRect(&ds,trimmedId,tr)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ComputePageControlRect(&ds,trimmedId,tr)"); }
                const int w=tr.right-tr.left;
                CSPPLUS_REQUIRE(w<220);
                CSPPLUS_REQUIRE(HitTestToolsOption(&ds,{tr.right+12,(tr.top+tr.bottom)/2})==0);
            }
            // Verify tightened widths never clip text at 100/125/150/200% DPI (including all 6 parent categories & long 修正线条绘制).
            {
                gTestLoadedFilterCategories={
                    {L"模糊",{L"高斯模糊"}},
                    {L"变换",{L"鱼眼镜头"}},
                    {L"锐化",{L"锐化"}},
                    {L"效果",{L"马赛克"}},
                    {L"描画",{L"柏林噪声"}},
                    {L"修正线条绘制",{L"修正线宽"}}
                };
                auto mdc=CreateCompatibleDC(nullptr);CSPPLUS_REQUIRE(mdc);
                for(int testDpi:{96,120,144,192}){
                    DialogState dds{};
                    dds.nativeHosted=true;
                    dds.dpi=testDpi;
                    dds.pageMetrics=ComputePageBodyMetrics(440,490,0,0,true);
                    RefreshFilterCategorySlots(&dds);
                    NONCLIENTMETRICSW nm{sizeof(nm)};{ const bool _csp_ok = static_cast<bool>(SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS,sizeof(nm),&nm,0,testDpi)); CSPPLUS_REQUIRE_MSG(_csp_ok, "SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS,sizeof(nm),&nm,0,testDpi)"); }
                    HFONT f=CreateFontIndirectW(&nm.lfMessageFont);CSPPLUS_REQUIRE(f);
                    dds.font=f;
                    HGDIOBJ oldF=SelectObject(mdc,f);
                    auto checkNoClip=[&](int cid,bool isChk,int maxExpectedLogW){
                        RECT cr{};{ const bool _csp_ok = static_cast<bool>(ComputePageControlRect(&dds,cid,cr)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ComputePageControlRect(&dds,cid,cr)"); }
                        const wchar_t* lbl=TightControlLabelText(&dds,cid);CSPPLUS_REQUIRE(lbl&&*lbl);
                        SIZE ex{};{ const bool _csp_ok = static_cast<bool>(GetTextExtentPoint32W(mdc,lbl,lstrlenW(lbl),&ex)); CSPPLUS_REQUIRE_MSG(_csp_ok, "GetTextExtentPoint32W(mdc,lbl,lstrlenW(lbl),&ex)"); }
                        const int minPx=(isChk?(dds.Scale(16)+dds.Scale(4)):0)+static_cast<int>(ex.cx);
                        const int actualPx=dds.Scale(cr.right-cr.left);
                        CSPPLUS_REQUIRE(actualPx>=minPx);
                        CSPPLUS_REQUIRE((cr.right-cr.left)<=maxExpectedLogW);
                    };
                    checkNoClip(FEATURE_FIRST+4,true,160);
                    checkNoClip(FEATURE_FIRST+9,true,88);
                    checkNoClip(STATIC_FLIP_HOLD_UNIT_ID,false,200);
                    checkNoClip(STATIC_FILTER1_ID,false,180);
                    checkNoClip(ID_BRUSH_MASTER,true,240);
                    checkNoClip(ID_BRUSH_CATCHUP,true,240);
                    checkNoClip(ID_BRUSH_TIP_COLOR,true,240);
                    checkNoClip(ID_BRUSH_PREDICTIVE,true,240);
                    checkNoClip(ID_BRUSH_NATURAL_MEDIA,true,240);
                    checkNoClip(ID_BRUSH_TIP_CURSOR,true,240);
                    checkNoClip(ID_BRUSH_GPU_VRAM,true,240);
                    checkNoClip(ID_BRUSH_OWNED_CPU,true,240);
                    checkNoClip(ID_BRUSH_VRAM_MIPMAP,true,240);
                    SelectObject(mdc,oldF);DeleteObject(f);
                }
                DeleteDC(mdc);
                gTestLoadedFilterCategories.clear();
            }
            SetToolsHoverId(hostDlg,&ds,0);
            GetDlgItemTextW(hostDlg,STATIC_TOOLS_TIP_ID,tBuf,_countof(tBuf));
            CSPPLUS_REQUIRE(std::wstring(tBuf)==FormatToolsOptionTip(STATIC_FILTER1_ID,&ds));
            ds.activePage=SettingsPage::BrushOptimize;
        }
        HWND combo=GetDlgItem(hostDlg,ID_BRUSH_CATCHUP_GUIDE);
        CSPPLUS_REQUIRE(IsWindowEnabled(GetDlgItem(hostDlg,ID_BRUSH_MASTER)));
        CSPPLUS_REQUIRE(!IsWindowEnabled(GetDlgItem(hostDlg,ID_BRUSH_CATCHUP)));
        CSPPLUS_REQUIRE(!IsWindowEnabled(GetDlgItem(hostDlg,ID_BRUSH_PACING)));
        CSPPLUS_REQUIRE(IsWindowEnabled(GetDlgItem(hostDlg,ID_BRUSH_TIP_COLOR))); // independent of BrushOptimize master when HUD is available
        CheckDlgButton(hostDlg,ID_BRUSH_TIP_COLOR,BST_CHECKED);
        { const bool _csp_ok = static_cast<bool>(HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_TIP_COLOR,BN_CLICKED))); CSPPLUS_REQUIRE_MSG(_csp_ok, "HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_TIP_COLOR,BN_CLICKED))"); }
        CSPPLUS_REQUIRE(ds.hudDraft.tipColorPreview);
        // Clicking Reset on Page 5 (画笔浮窗) preserves 笔尖着色 preference configured on Page 4.
        { const bool _csp_ok = static_cast<bool>(HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_HUD_RESET,BN_CLICKED))); CSPPLUS_REQUIRE_MSG(_csp_ok, "HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_HUD_RESET,BN_CLICKED))"); }
        CSPPLUS_REQUIRE(ds.hudDraft.tipColorPreview);
        // Verify Page 5 offset edits allow negative values (no ES_NUMBER) & reject out-of-range <-240.
        {
            HWND oxEd=GetDlgItem(hostDlg,ID_HUD_OFFSET_X_EDIT);
            HWND oyEd=GetDlgItem(hostDlg,ID_HUD_OFFSET_Y_EDIT);
            CSPPLUS_REQUIRE(oxEd&&oyEd);
            CSPPLUS_REQUIRE((GetWindowLongPtrW(oxEd,GWL_STYLE)&ES_NUMBER)==0);
            CSPPLUS_REQUIRE((GetWindowLongPtrW(oyEd,GWL_STYLE)&ES_NUMBER)==0);
            SetDlgItemTextW(hostDlg,ID_HUD_OFFSET_X_EDIT,L"-45");
            { const bool _csp_ok = static_cast<bool>(HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_HUD_OFFSET_X_EDIT,EN_CHANGE))); CSPPLUS_REQUIRE_MSG(_csp_ok, "HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_HUD_OFFSET_X_EDIT,EN_CHANGE))"); }
            SetDlgItemTextW(hostDlg,ID_HUD_OFFSET_Y_EDIT,L"-120");
            { const bool _csp_ok = static_cast<bool>(HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_HUD_OFFSET_Y_EDIT,EN_CHANGE))); CSPPLUS_REQUIRE_MSG(_csp_ok, "HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_HUD_OFFSET_Y_EDIT,EN_CHANGE))"); }
            CSPPLUS_REQUIRE(ds.hudDraft.offsetX==-45&&ds.hudDraft.offsetY==-120);
            SetDlgItemTextW(hostDlg,ID_HUD_OFFSET_X_EDIT,L"-241");
            { const bool _csp_ok = static_cast<bool>(HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_HUD_OFFSET_X_EDIT,EN_CHANGE))); CSPPLUS_REQUIRE_MSG(_csp_ok, "HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_HUD_OFFSET_X_EDIT,EN_CHANGE))"); }
            CSPPLUS_REQUIRE(ds.hudDraft.offsetX==-45); // invalid value does not clobber draft
            { const bool _csp_ok = static_cast<bool>(HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_HUD_RESET,BN_CLICKED))); CSPPLUS_REQUIRE_MSG(_csp_ok, "HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_HUD_RESET,BN_CLICKED))"); }
            CSPPLUS_REQUIRE(ds.hudDraft.offsetX==BrushSizeHudMath::kDefaultOffsetX&&ds.hudDraft.offsetY==BrushSizeHudMath::kDefaultOffsetY);
        }
        CheckDlgButton(hostDlg,ID_BRUSH_TIP_COLOR,BST_UNCHECKED);
        { const bool _csp_ok = static_cast<bool>(HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_TIP_COLOR,BN_CLICKED))); CSPPLUS_REQUIRE_MSG(_csp_ok, "HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_TIP_COLOR,BN_CLICKED))"); }
        CSPPLUS_REQUIRE(!ds.hudDraft.tipColorPreview);
        { const bool _csp_ok = static_cast<bool>(combo&&SendMessageW(combo,CB_GETCOUNT,0,0)==2); CSPPLUS_REQUIRE_MSG(_csp_ok, "combo&&SendMessageW(combo,CB_GETCOUNT,0,0)==2"); }
        wchar_t opt0[64]{},opt1[64]{};
        SendMessageW(combo,CB_GETLBTEXT,0,reinterpret_cast<LPARAM>(opt0));
        SendMessageW(combo,CB_GETLBTEXT,1,reinterpret_cast<LPARAM>(opt1));
        CSPPLUS_REQUIRE(std::wstring(opt0)==L"显示预览路径"&&std::wstring(opt1)==L"不显示路径");
        { const bool _csp_ok = static_cast<bool>(SendMessageW(combo,CB_GETCURSEL,0,0)==0); CSPPLUS_REQUIRE_MSG(_csp_ok, "SendMessageW(combo,CB_GETCURSEL,0,0)==0"); }
        CSPPLUS_REQUIRE(!IsWindowEnabled(combo)); // disabled while master & catchup are OFF

        // Hover hit-test & dynamic bottom description work even while sub-options are disabled!
        {
            wchar_t tipBuf[512]{};
            GetDlgItemTextW(hostDlg,ID_BRUSH_TIP,tipBuf,_countof(tipBuf));
            CSPPLUS_REQUIRE(std::wstring(tipBuf)==BrushOptionDescription(0));
            constexpr int hoverIds[]={
                ID_BRUSH_MASTER,ID_BRUSH_TIP_CURSOR,
                ID_BRUSH_GPU_VRAM,ID_BRUSH_OWNED_CPU,ID_BRUSH_VRAM_MIPMAP,ID_BRUSH_NATURAL_MEDIA,ID_BRUSH_NATURAL_MEDIA_MODE,
                ID_BRUSH_DRAWING_OPT,ID_BRUSH_REGION_TAIL,
                ID_BRUSH_HOVER_DEDUP,ID_BRUSH_PACING,ID_BRUSH_DRAG_OPT,ID_BRUSH_CATCHUP,ID_BRUSH_CATCHUP_GUIDE,
                ID_BRUSH_PREDICTIVE,ID_BRUSH_PREVIEW_QUEUE
            };
            for(int hid:hoverIds){
                RECT hr{};{ const bool _csp_ok = static_cast<bool>(ComputePageControlRect(&ds,hid,hr)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ComputePageControlRect(&ds,hid,hr)"); }
                POINT mid{(hr.left+hr.right)/2,(hr.top+hr.bottom)/2};
                CSPPLUS_REQUIRE(HitTestBrushOption(&ds,mid)==hid);
                SetBrushHoverId(hostDlg,&ds,hid);
                GetDlgItemTextW(hostDlg,ID_BRUSH_TIP,tipBuf,_countof(tipBuf));
                CSPPLUS_REQUIRE(std::wstring(tipBuf)==BrushOptionDescription(hid)&&std::wstring(tipBuf)!=BrushOptionDescription(0));
            }
            // ID_BRUSH_TIP_COLOR now lives on Page 5 (画笔浮窗) and triggers HUD hover description!
            {
                ds.activePage=SettingsPage::BrushSizeHud;
                RECT tcRect{};{ const bool _csp_ok = static_cast<bool>(ComputePageControlRect(&ds,ID_BRUSH_TIP_COLOR,tcRect)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ComputePageControlRect(&ds,ID_BRUSH_TIP_COLOR,tcRect)"); }
                POINT tcMid{(tcRect.left+tcRect.right)/2,(tcRect.top+tcRect.bottom)/2};
                CSPPLUS_REQUIRE(HitTestHudOption(&ds,tcMid)==ID_BRUSH_TIP_COLOR);
                SetHudHoverId(hostDlg,&ds,ID_BRUSH_TIP_COLOR);
                GetDlgItemTextW(hostDlg,ID_HUD_TIP,tipBuf,_countof(tipBuf));
                CSPPLUS_REQUIRE(std::wstring(tipBuf)==HudOptionDescription(ID_BRUSH_TIP_COLOR));
                ds.activePage=SettingsPage::BrushOptimize;
            }
            // Trailing empty space to the right of tightened brush options must NOT trigger hover!
            constexpr int trimmedBrushIds[]={ID_BRUSH_MASTER,ID_BRUSH_CATCHUP,ID_BRUSH_PREDICTIVE,ID_BRUSH_NATURAL_MEDIA,
                               ID_BRUSH_TIP_CURSOR,ID_BRUSH_GPU_VRAM,ID_BRUSH_OWNED_CPU,
                               ID_BRUSH_VRAM_MIPMAP,ID_BRUSH_DRAWING_OPT,ID_BRUSH_REGION_TAIL,ID_BRUSH_HOVER_DEDUP,
                               ID_BRUSH_PACING,ID_BRUSH_DRAG_OPT,ID_BRUSH_PREVIEW_QUEUE};
            for(int trimmedId:trimmedBrushIds){
                RECT tr{};{ const bool _csp_ok = static_cast<bool>(ComputePageControlRect(&ds,trimmedId,tr)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ComputePageControlRect(&ds,trimmedId,tr)"); }
                const int w=tr.right-tr.left;
                CSPPLUS_REQUIRE(w<240);
                CSPPLUS_REQUIRE(HitTestBrushOption(&ds,{tr.right+12,(tr.top+tr.bottom)/2})==0);
            }
            // Leaving onto empty space retains the last hovered brush option description!
            CSPPLUS_REQUIRE(HitTestBrushOption(&ds,{2,2})==0);
            SetBrushHoverId(hostDlg,&ds,0);
            GetDlgItemTextW(hostDlg,ID_BRUSH_TIP,tipBuf,_countof(tipBuf));
            CSPPLUS_REQUIRE(std::wstring(tipBuf)==BrushOptionDescription(ID_BRUSH_PREVIEW_QUEUE));
            // Switching pages preserves both pages' last hovered descriptions.
            SwitchSettingsPage(hostDlg,&ds,SettingsPage::Tools);
            GetDlgItemTextW(hostDlg,STATIC_TOOLS_TIP_ID,tipBuf,_countof(tipBuf));
            CSPPLUS_REQUIRE(std::wstring(tipBuf)==FormatToolsOptionTip(STATIC_FILTER1_ID,&ds));
            SwitchSettingsPage(hostDlg,&ds,SettingsPage::BrushOptimize);
            GetDlgItemTextW(hostDlg,ID_BRUSH_TIP,tipBuf,_countof(tipBuf));
            CSPPLUS_REQUIRE(std::wstring(tipBuf)==BrushOptionDescription(ID_BRUSH_PREVIEW_QUEUE));
        }

        // Enable master switch -> sub-options become enabled; combo & vramMipmap stay disabled until their parents are checked.
        CheckDlgButton(hostDlg,ID_BRUSH_MASTER,BST_CHECKED);
        { const bool _csp_ok = static_cast<bool>(HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_MASTER,BN_CLICKED))); CSPPLUS_REQUIRE_MSG(_csp_ok, "HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_MASTER,BN_CLICKED))"); }
        CSPPLUS_REQUIRE(ds.brushDraft.master&&IsWindowEnabled(GetDlgItem(hostDlg,ID_BRUSH_CATCHUP))&&!IsWindowEnabled(combo));
        CSPPLUS_REQUIRE(!IsWindowEnabled(GetDlgItem(hostDlg,ID_BRUSH_VRAM_MIPMAP)));

        // Enable catchup -> dropdown becomes enabled; select index 1 ("不显示路径").
        CheckDlgButton(hostDlg,ID_BRUSH_CATCHUP,BST_CHECKED);
        { const bool _csp_ok = static_cast<bool>(HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_CATCHUP,BN_CLICKED))); CSPPLUS_REQUIRE_MSG(_csp_ok, "HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_CATCHUP,BN_CLICKED))"); }
        CSPPLUS_REQUIRE(ds.brushDraft.catchup&&IsWindowEnabled(combo));
        SendMessageW(combo,CB_SETCURSEL,1,0);
        { const bool _csp_ok = static_cast<bool>(HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_CATCHUP_GUIDE,CBN_SELCHANGE))); CSPPLUS_REQUIRE_MSG(_csp_ok, "HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_CATCHUP_GUIDE,CBN_SELCHANGE))"); }
        CSPPLUS_REQUIRE(!ds.brushDraft.catchupShowPath);
        // CPU Parallel alone does NOT enable GPU-dependent VramMipmap or NaturalMedia.
        CheckDlgButton(hostDlg,ID_BRUSH_OWNED_CPU,BST_CHECKED);
        { const bool _csp_ok = static_cast<bool>(HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_OWNED_CPU,BN_CLICKED))); CSPPLUS_REQUIRE_MSG(_csp_ok, "HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_OWNED_CPU,BN_CLICKED))"); }
        HWND mipCombo=GetDlgItem(hostDlg,ID_BRUSH_VRAM_MIPMAP_MODE);
        CSPPLUS_REQUIRE(mipCombo&&!IsWindowEnabled(GetDlgItem(hostDlg,ID_BRUSH_VRAM_MIPMAP))&&!IsWindowEnabled(mipCombo));
        CSPPLUS_REQUIRE(!IsWindowEnabled(GetDlgItem(hostDlg,ID_BRUSH_NATURAL_MEDIA)));
        // Enabling GPU VRAM enables VramMipmap independently of CPU Parallel.
        CheckDlgButton(hostDlg,ID_BRUSH_GPU_VRAM,BST_CHECKED);
        { const bool _csp_ok = static_cast<bool>(HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_GPU_VRAM,BN_CLICKED))); CSPPLUS_REQUIRE_MSG(_csp_ok, "HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_GPU_VRAM,BN_CLICKED))"); }
        CSPPLUS_REQUIRE(IsWindowEnabled(GetDlgItem(hostDlg,ID_BRUSH_VRAM_MIPMAP))&&!IsWindowEnabled(mipCombo));
        CheckDlgButton(hostDlg,ID_BRUSH_VRAM_MIPMAP,BST_CHECKED);
        { const bool _csp_ok = static_cast<bool>(HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_VRAM_MIPMAP,BN_CLICKED))); CSPPLUS_REQUIRE_MSG(_csp_ok, "HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_VRAM_MIPMAP,BN_CLICKED))"); }
        { const bool _csp_ok = static_cast<bool>(ds.brushDraft.vramMipmap==2u&&IsWindowEnabled(mipCombo)&&SendMessageW(mipCombo,CB_GETCURSEL,0,0)==0); CSPPLUS_REQUIRE_MSG(_csp_ok, "ds.brushDraft.vramMipmap==2u&&IsWindowEnabled(mipCombo)&&SendMessageW(mipCombo,CB_GETCURSEL,0,0)==0"); }
        // Switch mode combo to index 1 ("标准 Mipmap" = 1) and back to index 0 ("清晰采样（类 PS）" = 2).
        SendMessageW(mipCombo,CB_SETCURSEL,1,0);
        { const bool _csp_ok = static_cast<bool>(HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_VRAM_MIPMAP_MODE,CBN_SELCHANGE))); CSPPLUS_REQUIRE_MSG(_csp_ok, "HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_VRAM_MIPMAP_MODE,CBN_SELCHANGE))"); }
        CSPPLUS_REQUIRE(ds.brushDraft.vramMipmap==1u);
        SendMessageW(mipCombo,CB_SETCURSEL,0,0);
        { const bool _csp_ok = static_cast<bool>(HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_VRAM_MIPMAP_MODE,CBN_SELCHANGE))); CSPPLUS_REQUIRE_MSG(_csp_ok, "HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_VRAM_MIPMAP_MODE,CBN_SELCHANGE))"); }
        CSPPLUS_REQUIRE(ds.brushDraft.vramMipmap==2u);
        CheckDlgButton(hostDlg,ID_BRUSH_PACING,BST_CHECKED);
        { const bool _csp_ok = static_cast<bool>(HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_PACING,BN_CLICKED))); CSPPLUS_REQUIRE_MSG(_csp_ok, "HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_PACING,BN_CLICKED))"); }
        { const bool _csp_ok = static_cast<bool>(SaveBrushOptimizeSettings(ds.brushDraft)); CSPPLUS_REQUIRE_MSG(_csp_ok, "SaveBrushOptimizeSettings(ds.brushDraft)"); }
        CSPPLUS_REQUIRE(mockLive.catchup&&!mockLive.catchupShowPath&&mockLive.ownedCpu&&mockLive.gpuVram&&mockLive.vramMipmap==2u&&mockLive.pacing);
        CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"BrushOptimize",L"Enabled",0,ini)==1);
        CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"BrushOptimize",L"Catchup",0,ini)==1);
        CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"BrushOptimize",L"CatchupShowPath",1,ini)==0);
        CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"BrushOptimize",L"OwnedCpu",0,ini)==1);
        CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"BrushOptimize",L"GpuVram",0,ini)==1);
        CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"BrushOptimize",L"VramMipmap",0,ini)==2);
        CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"BrushOptimize",L"Pacing",0,ini)==1);

        // Reload from INI preserves master=ON and all values including OwnedCpu=1, GpuVram=1, CatchupShowPath=0 and VramMipmap=2.
        InitializeCspPlus(GetModuleHandleW(nullptr),nullptr,ini);
        CSPPLUS_REQUIRE(BrushOptimizeBridge::savedConfig.master&&BrushOptimizeBridge::savedConfig.NeedsStartupApply());
        CSPPLUS_REQUIRE(BrushOptimizeBridge::savedConfig.catchup&&!BrushOptimizeBridge::savedConfig.catchupShowPath);
        CSPPLUS_REQUIRE(BrushOptimizeBridge::savedConfig.ownedCpu&&BrushOptimizeBridge::savedConfig.gpuVram&&BrushOptimizeBridge::savedConfig.vramMipmap==2u&&BrushOptimizeBridge::savedConfig.pacing);

        // Legacy INI migration: missing GpuVram key inherits OwnedCpu=1 cleanly.
        WritePrivateProfileStringW(L"BrushOptimize",L"GpuVram",nullptr,ini);
        BrushOptimizeBridge::Prepare(ini,true);
        CSPPLUS_REQUIRE(BrushOptimizeBridge::savedConfig.ownedCpu&&BrushOptimizeBridge::savedConfig.gpuVram);
        { const bool _csp_ok = static_cast<bool>(SaveBrushOptimizeSettings(ds.brushDraft)); CSPPLUS_REQUIRE_MSG(_csp_ok, "SaveBrushOptimizeSettings(ds.brushDraft)"); }

        // Independent toggle: unchecking OwnedCpu keeps GpuVram & VramMipmap active live!
        CheckDlgButton(hostDlg,ID_BRUSH_OWNED_CPU,BST_UNCHECKED);
        { const bool _csp_ok = static_cast<bool>(HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_OWNED_CPU,BN_CLICKED))); CSPPLUS_REQUIRE_MSG(_csp_ok, "HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_OWNED_CPU,BN_CLICKED))"); }
        CSPPLUS_REQUIRE(IsWindowEnabled(GetDlgItem(hostDlg,ID_BRUSH_VRAM_MIPMAP))&&IsWindowEnabled(mipCombo));
        { const bool _csp_ok = static_cast<bool>(SaveBrushOptimizeSettings(ds.brushDraft)); CSPPLUS_REQUIRE_MSG(_csp_ok, "SaveBrushOptimizeSettings(ds.brushDraft)"); }
        CSPPLUS_REQUIRE(!mockLive.ownedCpu&&mockLive.gpuVram&&mockLive.vramMipmap==2u);
        CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"BrushOptimize",L"OwnedCpu",1,ini)==0);
        CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"BrushOptimize",L"GpuVram",0,ini)==1);
        CheckDlgButton(hostDlg,ID_BRUSH_OWNED_CPU,BST_CHECKED);
        { const bool _csp_ok = static_cast<bool>(HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_OWNED_CPU,BN_CLICKED))); CSPPLUS_REQUIRE_MSG(_csp_ok, "HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_OWNED_CPU,BN_CLICKED))"); }
        { const bool _csp_ok = static_cast<bool>(SaveBrushOptimizeSettings(ds.brushDraft)); CSPPLUS_REQUIRE_MSG(_csp_ok, "SaveBrushOptimizeSettings(ds.brushDraft)"); }
        CSPPLUS_REQUIRE(mockLive.ownedCpu&&mockLive.gpuVram&&mockLive.vramMipmap==2u);

        // Unchecking gpuVram disables vramMipmap in live ABI while keeping ownedCpu ON and remembering VramMipmap=2 in INI & ReadForDialog.
        CheckDlgButton(hostDlg,ID_BRUSH_GPU_VRAM,BST_UNCHECKED);
        { const bool _csp_ok = static_cast<bool>(HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_GPU_VRAM,BN_CLICKED))); CSPPLUS_REQUIRE_MSG(_csp_ok, "HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_GPU_VRAM,BN_CLICKED))"); }
        CSPPLUS_REQUIRE(!IsWindowEnabled(GetDlgItem(hostDlg,ID_BRUSH_VRAM_MIPMAP))&&!IsWindowEnabled(mipCombo));
        { const bool _csp_ok = static_cast<bool>(SaveBrushOptimizeSettings(ds.brushDraft)); CSPPLUS_REQUIRE_MSG(_csp_ok, "SaveBrushOptimizeSettings(ds.brushDraft)"); }
        CSPPLUS_REQUIRE(mockLive.ownedCpu&&!mockLive.gpuVram&&mockLive.vramMipmap==0u);
        CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"BrushOptimize",L"OwnedCpu",0,ini)==1);
        CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"BrushOptimize",L"GpuVram",1,ini)==0);
        CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"BrushOptimize",L"VramMipmap",0,ini)==2);
        {
            bool av=false,bz=false,mipCap=false,crispCap=false;
            const auto dlgRead=BrushOptimizeBridge::ReadForDialog(av,bz,&mipCap,&crispCap);
            CSPPLUS_REQUIRE(av&&!bz&&mipCap&&crispCap&&dlgRead.master&&dlgRead.ownedCpu&&!dlgRead.gpuVram&&dlgRead.vramMipmap==2u);
        }
        // Re-enable gpuVram -> vramMipmap mode 2 activates again cleanly.
        CheckDlgButton(hostDlg,ID_BRUSH_GPU_VRAM,BST_CHECKED);
        { const bool _csp_ok = static_cast<bool>(HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_GPU_VRAM,BN_CLICKED))); CSPPLUS_REQUIRE_MSG(_csp_ok, "HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_GPU_VRAM,BN_CLICKED))"); }
        { const bool _csp_ok = static_cast<bool>(SaveBrushOptimizeSettings(ds.brushDraft)); CSPPLUS_REQUIRE_MSG(_csp_ok, "SaveBrushOptimizeSettings(ds.brushDraft)"); }
        CSPPLUS_REQUIRE(mockLive.ownedCpu&&mockLive.gpuVram&&mockLive.vramMipmap==2u);

        // Phase 2.4 CSP_BrushLab.dll (flags=0x7ff: bit10 only, no bit11) clamps Apply 2->1 and disables crisp combo safely.
        {
            const auto savedQuery=BrushOptimizeBridge::queryOverride;
            BrushOptimizeBridge::queryOverride=[](BrushOptimizeSettingsV1* out)->BOOL{
                if(!out||out->structSize!=sizeof(BrushOptimizeSettingsV1)||out->version!=1)return FALSE;
                *out=mockLive.ToAbi(false);
                out->flags=0x7ffu;
                out->runtimeStatus=1u;
                return TRUE;
            };
            bool av=false,bz=false,mipCap=false,crispCap=true;
            const auto dlgRead=BrushOptimizeBridge::ReadForDialog(av,bz,&mipCap,&crispCap);
            CSPPLUS_REQUIRE(av&&!bz&&mipCap&&!crispCap&&dlgRead.vramMipmap==2u);
            ds.brushMipmapSupported=mipCap;
            ds.brushCrispSupported=crispCap;
            RefreshBrushOptimizeControls(hostDlg,&ds);
            CSPPLUS_REQUIRE(IsWindowEnabled(GetDlgItem(hostDlg,ID_BRUSH_VRAM_MIPMAP))&&!IsWindowEnabled(mipCombo));
            { const bool _csp_ok = static_cast<bool>(SaveBrushOptimizeSettings(ds.brushDraft)); CSPPLUS_REQUIRE_MSG(_csp_ok, "SaveBrushOptimizeSettings(ds.brushDraft)"); }
            CSPPLUS_REQUIRE(mockLive.vramMipmap==1u);
            ds.brushCrispSupported=true;
            BrushOptimizeBridge::queryOverride=savedQuery;
            { const bool _csp_ok = static_cast<bool>(SaveBrushOptimizeSettings(ds.brushDraft)); CSPPLUS_REQUIRE_MSG(_csp_ok, "SaveBrushOptimizeSettings(ds.brushDraft)"); }
            CSPPLUS_REQUIRE(mockLive.vramMipmap==2u);
            RefreshBrushOptimizeControls(hostDlg,&ds);
            CSPPLUS_REQUIRE(IsWindowEnabled(mipCombo));
        }

        // Legacy CSP_BrushLab.dll (flags=0x3ff without bit10) reports mipmapSupported=false and preserves remembered preference.
        {
            const auto savedQuery=BrushOptimizeBridge::queryOverride;
            BrushOptimizeBridge::queryOverride=[](BrushOptimizeSettingsV1* out)->BOOL{
                if(!out||out->structSize!=sizeof(BrushOptimizeSettingsV1)||out->version!=1)return FALSE;
                *out=mockLive.ToAbi();
                out->flags=0x3ffu;
                out->vramMipmap=0u;
                out->runtimeStatus=1u;
                return TRUE;
            };
            bool av=false,bz=false,mipCap=true,crispCap=true;
            const auto dlgRead=BrushOptimizeBridge::ReadForDialog(av,bz,&mipCap,&crispCap);
            CSPPLUS_REQUIRE(av&&!bz&&!mipCap&&!crispCap&&dlgRead.vramMipmap==2u);
            ds.brushMipmapSupported=mipCap;
            ds.brushCrispSupported=crispCap;
            RefreshBrushOptimizeControls(hostDlg,&ds);
            CSPPLUS_REQUIRE(!IsWindowEnabled(GetDlgItem(hostDlg,ID_BRUSH_VRAM_MIPMAP))&&!IsWindowEnabled(mipCombo));
            ds.brushMipmapSupported=true;
            ds.brushCrispSupported=true;
            BrushOptimizeBridge::queryOverride=savedQuery;
            RefreshBrushOptimizeControls(hostDlg,&ds);
            CSPPLUS_REQUIRE(IsWindowEnabled(GetDlgItem(hostDlg,ID_BRUSH_VRAM_MIPMAP))&&IsWindowEnabled(mipCombo));
        }

        // Turn master switch OFF -> disables all sub-options & live BrushLab immediately,
        // while preserving remembered sub-option checkboxes in INI and dialog reload!
        CheckDlgButton(hostDlg,ID_BRUSH_MASTER,BST_UNCHECKED);
        { const bool _csp_ok = static_cast<bool>(HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_MASTER,BN_CLICKED))); CSPPLUS_REQUIRE_MSG(_csp_ok, "HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_MASTER,BN_CLICKED))"); }
        CSPPLUS_REQUIRE(!ds.brushDraft.master&&!IsWindowEnabled(GetDlgItem(hostDlg,ID_BRUSH_CATCHUP))&&!IsWindowEnabled(combo)&&!IsWindowEnabled(GetDlgItem(hostDlg,ID_BRUSH_VRAM_MIPMAP))&&!IsWindowEnabled(mipCombo));
        { const bool _csp_ok = static_cast<bool>(SaveBrushOptimizeSettings(ds.brushDraft)); CSPPLUS_REQUIRE_MSG(_csp_ok, "SaveBrushOptimizeSettings(ds.brushDraft)"); }
        CSPPLUS_REQUIRE(!mockLive.catchup&&!mockLive.ownedCpu&&!mockLive.gpuVram&&mockLive.vramMipmap==0u&&!mockLive.pacing&&!mockLive.AnyToggleEnabled());
        CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"BrushOptimize",L"Enabled",1,ini)==0);
        CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"BrushOptimize",L"Catchup",0,ini)==1);
        CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"BrushOptimize",L"CatchupShowPath",1,ini)==0);
        CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"BrushOptimize",L"VramMipmap",0,ini)==2);
        InitializeCspPlus(GetModuleHandleW(nullptr),nullptr,ini);
        CSPPLUS_REQUIRE(!BrushOptimizeBridge::savedConfig.master&&!BrushOptimizeBridge::savedConfig.NeedsStartupApply());
        CSPPLUS_REQUIRE(BrushOptimizeBridge::savedConfig.catchup&&!BrushOptimizeBridge::savedConfig.catchupShowPath&&BrushOptimizeBridge::savedConfig.vramMipmap==2u);
        {
            bool av=false,bz=false,mipCap=false,crispCap=false;
            const auto dlgRead=BrushOptimizeBridge::ReadForDialog(av,bz,&mipCap,&crispCap);
            CSPPLUS_REQUIRE(av&&!bz&&mipCap&&crispCap&&!dlgRead.master&&dlgRead.catchup&&!dlgRead.catchupShowPath&&dlgRead.ownedCpu&&dlgRead.gpuVram&&dlgRead.vramMipmap==2u&&dlgRead.pacing);
        }

        // Turn master switch back ON -> remembered selections re-activate cleanly.
        CheckDlgButton(hostDlg,ID_BRUSH_MASTER,BST_CHECKED);
        { const bool _csp_ok = static_cast<bool>(HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_MASTER,BN_CLICKED))); CSPPLUS_REQUIRE_MSG(_csp_ok, "HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_MASTER,BN_CLICKED))"); }
        { const bool _csp_ok = static_cast<bool>(SaveBrushOptimizeSettings(ds.brushDraft)); CSPPLUS_REQUIRE_MSG(_csp_ok, "SaveBrushOptimizeSettings(ds.brushDraft)"); }
        CSPPLUS_REQUIRE(mockLive.catchup&&!mockLive.catchupShowPath&&mockLive.ownedCpu&&mockLive.gpuVram&&mockLive.vramMipmap==2u&&mockLive.pacing);

        // Failed live Apply leaves INI unchanged.
        mockFailApply=true;
        BrushOptimizeConfig nextCfg=ds.brushDraft;
        nextCfg.catchupShowPath=true;
        nextCfg.tipCursor=true;
        std::wstring errText;
        { const bool _csp_ok = static_cast<bool>(!SaveBrushOptimizeSettings(nextCfg,&errText)&&!errText.empty()); CSPPLUS_REQUIRE_MSG(_csp_ok, "!SaveBrushOptimizeSettings(nextCfg,&errText)&&!errText.empty()"); }
        CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"BrushOptimize",L"CatchupShowPath",1,ini)==0);
        CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"BrushOptimize",L"TipCursor",0,ini)==0);
        mockFailApply=false;

        // Failed INI save rolls back live BrushLab state atomically.
        const std::wstring savedIniPath=configPath;
        configPath+=L"\\missing.ini";
        { const bool _csp_ok = static_cast<bool>(!SaveBrushOptimizeSettings(nextCfg,&errText)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!SaveBrushOptimizeSettings(nextCfg,&errText)"); }
        CSPPLUS_REQUIRE(mockLive.catchup&&!mockLive.catchupShowPath&&!mockLive.tipCursor);
        configPath=savedIniPath;

        // Hot-apply Natural Media (dependent on OwnedCpu) & Predictive Cap (dependent on Catchup),
        // INI persistence, dependency gating, ABI 0x3fff live round-trip, and legacy sentinel migration/cleanup!
        {
            const std::wstring sentinelDir=std::wstring(ini)+L".cspplus_sentinels";
            const std::wstring predPath=sentinelDir+L"\\ENABLE_PREDICTIVE_STROKE";
            const std::wstring natPath=sentinelDir+L"\\ENABLE_NATURAL_MEDIA";
            DeleteFileW(predPath.c_str());
            DeleteFileW(natPath.c_str());
            RemoveDirectoryW(sentinelDir.c_str());
            ExperimentalSentinelBridge::dirOverride=sentinelDir;

            // Verify Natural Media ComboBox items and dependency-gated initial state (both parents ON currently).
            HWND natCombo=GetDlgItem(hostDlg,ID_BRUSH_NATURAL_MEDIA_MODE);
            { const bool _csp_ok = static_cast<bool>(natCombo&&SendMessageW(natCombo,CB_GETCOUNT,0,0)==3); CSPPLUS_REQUIRE_MSG(_csp_ok, "natCombo&&SendMessageW(natCombo,CB_GETCOUNT,0,0)==3"); }
            wchar_t n0[64]{},n1[64]{},n2[64]{};
            SendMessageW(natCombo,CB_GETLBTEXT,0,reinterpret_cast<LPARAM>(n0));
            SendMessageW(natCombo,CB_GETLBTEXT,1,reinterpret_cast<LPARAM>(n1));
            SendMessageW(natCombo,CB_GETLBTEXT,2,reinterpret_cast<LPARAM>(n2));
            CSPPLUS_REQUIRE(std::wstring(n0)==L"OKLab + 水彩效果"&&std::wstring(n1)==L"OKLab 光学混色"&&std::wstring(n2)==L"水彩湿边+纸谷沉淀");
            CSPPLUS_REQUIRE(ds.brushDraft.master&&ds.brushDraft.ownedCpu&&ds.brushDraft.gpuVram&&ds.brushDraft.catchup);
            CSPPLUS_REQUIRE(IsWindowEnabled(GetDlgItem(hostDlg,ID_BRUSH_PREDICTIVE)));
            CSPPLUS_REQUIRE(IsWindowEnabled(GetDlgItem(hostDlg,ID_BRUSH_NATURAL_MEDIA)));
            CSPPLUS_REQUIRE(!IsWindowEnabled(natCombo)); // disabled while natural media checkbox is OFF

            // Enable both via HandlePageCommand -> default natural media mode is 3 ("OKLab + 水彩效果"), hot-applies LIVE!
            CheckDlgButton(hostDlg,ID_BRUSH_PREDICTIVE,BST_CHECKED);
            { const bool _csp_ok = static_cast<bool>(HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_PREDICTIVE,BN_CLICKED))); CSPPLUS_REQUIRE_MSG(_csp_ok, "HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_PREDICTIVE,BN_CLICKED))"); }
            CheckDlgButton(hostDlg,ID_BRUSH_NATURAL_MEDIA,BST_CHECKED);
            { const bool _csp_ok = static_cast<bool>(HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_NATURAL_MEDIA,BN_CLICKED))); CSPPLUS_REQUIRE_MSG(_csp_ok, "HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_NATURAL_MEDIA,BN_CLICKED))"); }
            CSPPLUS_REQUIRE(ds.brushDraft.predictiveStroke&&ds.brushDraft.naturalMediaMode==3u);
            { const bool _csp_ok = static_cast<bool>(IsWindowEnabled(natCombo)&&SendMessageW(natCombo,CB_GETCURSEL,0,0)==0); CSPPLUS_REQUIRE_MSG(_csp_ok, "IsWindowEnabled(natCombo)&&SendMessageW(natCombo,CB_GETCURSEL,0,0)==0"); }

            // Plant stale legacy sentinel files -> SaveBrushOptimizeSettings hot-applies via ABI 0x3fff AND cleans them up!
            { const bool _csp_ok = static_cast<bool>(ExperimentalSentinelBridge::Save({true,2u},nullptr)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ExperimentalSentinelBridge::Save({true,2u},nullptr)"); }
            CSPPLUS_REQUIRE(GetFileAttributesW(predPath.c_str())!=INVALID_FILE_ATTRIBUTES);
            CSPPLUS_REQUIRE(GetFileAttributesW(natPath.c_str())!=INVALID_FILE_ATTRIBUTES);
            { const bool _csp_ok = static_cast<bool>(SaveBrushOptimizeSettings(ds.brushDraft)); CSPPLUS_REQUIRE_MSG(_csp_ok, "SaveBrushOptimizeSettings(ds.brushDraft)"); }
            CSPPLUS_REQUIRE(mockLive.predictiveStroke&&mockLive.naturalMediaMode==3u);
            CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"BrushOptimize",L"PredictiveStroke",0,ini)==1);
            CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"BrushOptimize",L"NaturalMediaMode",0,ini)==3);
            CSPPLUS_REQUIRE(GetFileAttributesW(predPath.c_str())==INVALID_FILE_ATTRIBUTES);
            CSPPLUS_REQUIRE(GetFileAttributesW(natPath.c_str())==INVALID_FILE_ATTRIBUTES);

            // Switch dropdown to 1 ("OKLab 光学混色") and 2 ("水彩湿边+纸谷沉淀") -> hot-applies immediately!
            SendMessageW(natCombo,CB_SETCURSEL,1,0);
            { const bool _csp_ok = static_cast<bool>(HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_NATURAL_MEDIA_MODE,CBN_SELCHANGE))); CSPPLUS_REQUIRE_MSG(_csp_ok, "HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_NATURAL_MEDIA_MODE,CBN_SELCHANGE))"); }
            { const bool _csp_ok = static_cast<bool>(ds.brushDraft.naturalMediaMode==1u&&SaveBrushOptimizeSettings(ds.brushDraft)&&mockLive.naturalMediaMode==1u); CSPPLUS_REQUIRE_MSG(_csp_ok, "ds.brushDraft.naturalMediaMode==1u&&SaveBrushOptimizeSettings(ds.brushDraft)&&mockLive.naturalMediaMode==1u"); }
            SendMessageW(natCombo,CB_SETCURSEL,2,0);
            { const bool _csp_ok = static_cast<bool>(HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_NATURAL_MEDIA_MODE,CBN_SELCHANGE))); CSPPLUS_REQUIRE_MSG(_csp_ok, "HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_NATURAL_MEDIA_MODE,CBN_SELCHANGE))"); }
            { const bool _csp_ok = static_cast<bool>(ds.brushDraft.naturalMediaMode==2u&&SaveBrushOptimizeSettings(ds.brushDraft)&&mockLive.naturalMediaMode==2u); CSPPLUS_REQUIRE_MSG(_csp_ok, "ds.brushDraft.naturalMediaMode==2u&&SaveBrushOptimizeSettings(ds.brushDraft)&&mockLive.naturalMediaMode==2u"); }

            // Dependency gating: unchecking GpuVram disables NaturalMedia & sends 0 live while remembering 2!
            CheckDlgButton(hostDlg,ID_BRUSH_GPU_VRAM,BST_UNCHECKED);
            { const bool _csp_ok = static_cast<bool>(HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_GPU_VRAM,BN_CLICKED))); CSPPLUS_REQUIRE_MSG(_csp_ok, "HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_GPU_VRAM,BN_CLICKED))"); }
            CSPPLUS_REQUIRE(!IsWindowEnabled(GetDlgItem(hostDlg,ID_BRUSH_NATURAL_MEDIA))&&!IsWindowEnabled(natCombo));
            CSPPLUS_REQUIRE(IsWindowEnabled(GetDlgItem(hostDlg,ID_BRUSH_PREDICTIVE))); // still enabled because catchup is ON
            { const bool _csp_ok = static_cast<bool>(SaveBrushOptimizeSettings(ds.brushDraft)); CSPPLUS_REQUIRE_MSG(_csp_ok, "SaveBrushOptimizeSettings(ds.brushDraft)"); }
            CSPPLUS_REQUIRE(mockLive.ownedCpu&&!mockLive.gpuVram&&mockLive.naturalMediaMode==0u&&mockLive.predictiveStroke);
            CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"BrushOptimize",L"NaturalMediaMode",0,ini)==2);

            // Dependency gating: unchecking Catchup disables Predictive Cap & sends false live while remembering true!
            CheckDlgButton(hostDlg,ID_BRUSH_CATCHUP,BST_UNCHECKED);
            { const bool _csp_ok = static_cast<bool>(HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_CATCHUP,BN_CLICKED))); CSPPLUS_REQUIRE_MSG(_csp_ok, "HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_CATCHUP,BN_CLICKED))"); }
            CSPPLUS_REQUIRE(!IsWindowEnabled(GetDlgItem(hostDlg,ID_BRUSH_PREDICTIVE)));
            { const bool _csp_ok = static_cast<bool>(SaveBrushOptimizeSettings(ds.brushDraft)); CSPPLUS_REQUIRE_MSG(_csp_ok, "SaveBrushOptimizeSettings(ds.brushDraft)"); }
            CSPPLUS_REQUIRE(!mockLive.predictiveStroke&&GetPrivateProfileIntW(L"BrushOptimize",L"PredictiveStroke",0,ini)==1);

            // Re-enable parents -> both remembered preferences reactivate live!
            CheckDlgButton(hostDlg,ID_BRUSH_GPU_VRAM,BST_CHECKED);
            { const bool _csp_ok = static_cast<bool>(HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_GPU_VRAM,BN_CLICKED))); CSPPLUS_REQUIRE_MSG(_csp_ok, "HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_GPU_VRAM,BN_CLICKED))"); }
            CheckDlgButton(hostDlg,ID_BRUSH_CATCHUP,BST_CHECKED);
            { const bool _csp_ok = static_cast<bool>(HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_CATCHUP,BN_CLICKED))); CSPPLUS_REQUIRE_MSG(_csp_ok, "HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_CATCHUP,BN_CLICKED))"); }
            CSPPLUS_REQUIRE(IsWindowEnabled(GetDlgItem(hostDlg,ID_BRUSH_NATURAL_MEDIA))&&IsWindowEnabled(natCombo));
            CSPPLUS_REQUIRE(IsWindowEnabled(GetDlgItem(hostDlg,ID_BRUSH_PREDICTIVE)));
            { const bool _csp_ok = static_cast<bool>(SaveBrushOptimizeSettings(ds.brushDraft)); CSPPLUS_REQUIRE_MSG(_csp_ok, "SaveBrushOptimizeSettings(ds.brushDraft)"); }
            CSPPLUS_REQUIRE(mockLive.ownedCpu&&mockLive.gpuVram&&mockLive.naturalMediaMode==2u&&mockLive.predictiveStroke);

            // Unchecking NaturalMedia remembers last active mode (2) and restores it when checked again.
            CheckDlgButton(hostDlg,ID_BRUSH_NATURAL_MEDIA,BST_UNCHECKED);
            { const bool _csp_ok = static_cast<bool>(HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_NATURAL_MEDIA,BN_CLICKED))); CSPPLUS_REQUIRE_MSG(_csp_ok, "HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_NATURAL_MEDIA,BN_CLICKED))"); }
            CSPPLUS_REQUIRE(ds.brushDraft.naturalMediaMode==0u&&!IsWindowEnabled(natCombo));
            { const bool _csp_ok = static_cast<bool>(SendMessageW(natCombo,CB_GETCURSEL,0,0)==2); CSPPLUS_REQUIRE_MSG(_csp_ok, "SendMessageW(natCombo,CB_GETCURSEL,0,0)==2"); }
            CheckDlgButton(hostDlg,ID_BRUSH_NATURAL_MEDIA,BST_CHECKED);
            { const bool _csp_ok = static_cast<bool>(HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_NATURAL_MEDIA,BN_CLICKED))); CSPPLUS_REQUIRE_MSG(_csp_ok, "HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_NATURAL_MEDIA,BN_CLICKED))"); }
            CSPPLUS_REQUIRE(ds.brushDraft.naturalMediaMode==2u&&IsWindowEnabled(natCombo));

            // Turning master switch OFF disables BOTH Predictive Cap and Natural Media controls & sends 0/false live!
            CheckDlgButton(hostDlg,ID_BRUSH_MASTER,BST_UNCHECKED);
            { const bool _csp_ok = static_cast<bool>(HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_MASTER,BN_CLICKED))); CSPPLUS_REQUIRE_MSG(_csp_ok, "HandlePageCommand(hostDlg,&ds,MAKEWPARAM(ID_BRUSH_MASTER,BN_CLICKED))"); }
            CSPPLUS_REQUIRE(!IsWindowEnabled(GetDlgItem(hostDlg,ID_BRUSH_PREDICTIVE)));
            CSPPLUS_REQUIRE(!IsWindowEnabled(GetDlgItem(hostDlg,ID_BRUSH_NATURAL_MEDIA)));
            CSPPLUS_REQUIRE(!IsWindowEnabled(natCombo));
            { const bool _csp_ok = static_cast<bool>(SaveBrushOptimizeSettings(ds.brushDraft)); CSPPLUS_REQUIRE_MSG(_csp_ok, "SaveBrushOptimizeSettings(ds.brushDraft)"); }
            CSPPLUS_REQUIRE(mockLive.naturalMediaMode==0u&&!mockLive.predictiveStroke);

            // Legacy sentinel one-time migration when INI keys are absent.
            WritePrivateProfileStringW(L"BrushOptimize",L"NaturalMediaMode",nullptr,ini);
            WritePrivateProfileStringW(L"BrushOptimize",L"PredictiveStroke",nullptr,ini);
            { const bool _csp_ok = static_cast<bool>(ExperimentalSentinelBridge::Save({true,1u},nullptr)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ExperimentalSentinelBridge::Save({true,1u},nullptr)"); }
            BrushOptimizeBridge::Prepare(ini,true);
            CSPPLUS_REQUIRE(BrushOptimizeBridge::savedConfig.predictiveStroke&&BrushOptimizeBridge::savedConfig.naturalMediaMode==1u);
            // Compatibility sentinel parsing: empty ENABLE_NATURAL_MEDIA => 3, "0" => 0, " 1\r\n" => 1.
            { const bool _csp_ok = static_cast<bool>(ExperimentalSentinelBridge::WriteFileBytes(natPath,"",0)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ExperimentalSentinelBridge::WriteFileBytes(natPath,\"\",0)"); }
            { const bool _csp_ok = static_cast<bool>(ExperimentalSentinelBridge::Read().naturalMediaMode==3u); CSPPLUS_REQUIRE_MSG(_csp_ok, "ExperimentalSentinelBridge::Read().naturalMediaMode==3u"); }
            { const bool _csp_ok = static_cast<bool>(ExperimentalSentinelBridge::WriteFileBytes(natPath,"0",1)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ExperimentalSentinelBridge::WriteFileBytes(natPath,\"0\",1)"); }
            { const bool _csp_ok = static_cast<bool>(ExperimentalSentinelBridge::Read().naturalMediaMode==0u); CSPPLUS_REQUIRE_MSG(_csp_ok, "ExperimentalSentinelBridge::Read().naturalMediaMode==0u"); }
            { const bool _csp_ok = static_cast<bool>(ExperimentalSentinelBridge::WriteFileBytes(natPath," 1\r\n",4)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ExperimentalSentinelBridge::WriteFileBytes(natPath,\" 1\\r\\n\",4)"); }
            { const bool _csp_ok = static_cast<bool>(ExperimentalSentinelBridge::Read().naturalMediaMode==1u); CSPPLUS_REQUIRE_MSG(_csp_ok, "ExperimentalSentinelBridge::Read().naturalMediaMode==1u"); }

            // Clean up temp sentinel directory and restore isolated test sentinel directory.
            { const bool _csp_ok = static_cast<bool>(ExperimentalSentinelBridge::Save(ExperimentalSentinelConfig{},nullptr)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ExperimentalSentinelBridge::Save(ExperimentalSentinelConfig{},nullptr)"); }
            RemoveDirectoryW(sentinelDir.c_str());
            ExperimentalSentinelBridge::dirOverride=isolatedSentinelDir;
        }

        // Reset back to clean defaults for remainder of test.
        BrushOptimizeConfig cleanCfg{};
        { const bool _csp_ok = static_cast<bool>(SaveBrushOptimizeSettings(cleanCfg)); CSPPLUS_REQUIRE_MSG(_csp_ok, "SaveBrushOptimizeSettings(cleanCfg)"); }
        CSPPLUS_REQUIRE(!mockLive.catchup&&mockLive.catchupShowPath&&!mockLive.ownedCpu&&!mockLive.gpuVram&&!mockLive.pacing);
        { const bool _csp_ok = static_cast<bool>(DestroyWindow(hostDlg)); CSPPLUS_REQUIRE_MSG(_csp_ok, "DestroyWindow(hostDlg)"); }

        // Verify native PWPopupButton & PWEditBox mode hides fallback Win32 controls, invokes sync callbacks
        // on page switch / toggle / reflow / Default button, and preserves hover hit-testing.
        {
            HWND nativeHostDlg=CreateWindowExW(0,L"STATIC",L"",WS_POPUP,0,0,500,500,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
            CSPPLUS_REQUIRE(nativeHostDlg);
            DialogState nds{};
            nds.nativeHosted=true;
            nds.nativeBrushCombo=true;
            nds.nativeEditBoxes=true;
            nds.dpi=120;
            nds.activePage=SettingsPage::BrushOptimize;
            nds.pageMetrics=ComputePageBodyMetrics(464,490,0,0,true);
            nds.brushAvailable=true;
            nds.brushBusy=false;
            nds.brushDraft=cleanCfg;
            nds.initialBrush=cleanCfg;
            nds.workTimeDraft={true,L"HH:mm:ss",1};
            int syncCalls=0,editSyncCalls=0,setTextId=0;
            std::wstring setTextVal;
            nds.onSyncNativeBrushCombo=[&](){++syncCalls;};
            nds.onSyncNativeEdits=[&](){++editSyncCalls;};
            nds.onSetNativeEditText=[&](int cid,const std::wstring& v){setTextId=cid;setTextVal=v;};
            PopulateAllSettingsPages(nativeHostDlg,&nds);
            HWND hiddenCombo=GetDlgItem(nativeHostDlg,ID_BRUSH_CATCHUP_GUIDE);
            HWND hiddenMipCombo=GetDlgItem(nativeHostDlg,ID_BRUSH_VRAM_MIPMAP_MODE);
            HWND hiddenNatCombo=GetDlgItem(nativeHostDlg,ID_BRUSH_NATURAL_MEDIA_MODE);
            HWND hiddenFlipEdit=GetDlgItem(nativeHostDlg,ID_FLIP_HOLD_INTERVAL);
            HWND hiddenFmtEdit=GetDlgItem(nativeHostDlg,FORMAT_ID);
            CSPPLUS_REQUIRE(hiddenCombo&&(GetWindowLongPtrW(hiddenCombo,GWL_STYLE)&WS_VISIBLE)==0);
            CSPPLUS_REQUIRE(hiddenMipCombo&&(GetWindowLongPtrW(hiddenMipCombo,GWL_STYLE)&WS_VISIBLE)==0);
            CSPPLUS_REQUIRE(hiddenNatCombo&&(GetWindowLongPtrW(hiddenNatCombo,GWL_STYLE)&WS_VISIBLE)==0);
            CSPPLUS_REQUIRE(hiddenFlipEdit&&(GetWindowLongPtrW(hiddenFlipEdit,GWL_STYLE)&WS_VISIBLE)==0);
            CSPPLUS_REQUIRE(hiddenFmtEdit&&(GetWindowLongPtrW(hiddenFmtEdit,GWL_STYLE)&WS_VISIBLE)==0);
            SwitchSettingsPage(nativeHostDlg,&nds,SettingsPage::BrushOptimize,false);
            CSPPLUS_REQUIRE((GetWindowLongPtrW(hiddenCombo,GWL_STYLE)&WS_VISIBLE)==0);
            CSPPLUS_REQUIRE((GetWindowLongPtrW(hiddenMipCombo,GWL_STYLE)&WS_VISIBLE)==0);
            CSPPLUS_REQUIRE((GetWindowLongPtrW(hiddenNatCombo,GWL_STYLE)&WS_VISIBLE)==0&&syncCalls>=1);
            const int beforeToggle=syncCalls;
            CheckDlgButton(nativeHostDlg,ID_BRUSH_MASTER,BST_CHECKED);
            { const bool _csp_ok = static_cast<bool>(HandlePageCommand(nativeHostDlg,&nds,MAKEWPARAM(ID_BRUSH_MASTER,BN_CLICKED))); CSPPLUS_REQUIRE_MSG(_csp_ok, "HandlePageCommand(nativeHostDlg,&nds,MAKEWPARAM(ID_BRUSH_MASTER,BN_CLICKED))"); }
            CSPPLUS_REQUIRE((GetWindowLongPtrW(hiddenCombo,GWL_STYLE)&WS_VISIBLE)==0);
            CSPPLUS_REQUIRE((GetWindowLongPtrW(hiddenMipCombo,GWL_STYLE)&WS_VISIBLE)==0);
            CSPPLUS_REQUIRE((GetWindowLongPtrW(hiddenNatCombo,GWL_STYLE)&WS_VISIBLE)==0&&syncCalls>beforeToggle);
            for(int cid:{ID_BRUSH_CATCHUP_GUIDE,ID_BRUSH_VRAM_MIPMAP_MODE,ID_BRUSH_NATURAL_MEDIA_MODE}){
                RECT comboLog{};{ const bool _csp_ok = static_cast<bool>(ComputePageControlRect(&nds,cid,comboLog)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ComputePageControlRect(&nds,cid,comboLog)"); }
                POINT comboMid{nds.Scale((comboLog.left+comboLog.right)/2),nds.Scale((comboLog.top+comboLog.bottom)/2)};
                CSPPLUS_REQUIRE(HitTestBrushOption(&nds,comboMid)==cid);
            }
            const int beforeReflow=syncCalls;
            ReflowDialogControls(&nds);
            CSPPLUS_REQUIRE(syncCalls>beforeReflow);
            // Switch to Page 0 (Tools): hidden combos & flipEdit stay hidden, hover hit-test still hits ID_FLIP_HOLD_INTERVAL!
            const int beforeTools=syncCalls;
            SwitchSettingsPage(nativeHostDlg,&nds,SettingsPage::Tools,false);
            CSPPLUS_REQUIRE(syncCalls>beforeTools&&(GetWindowLongPtrW(hiddenCombo,GWL_STYLE)&WS_VISIBLE)==0);
            CSPPLUS_REQUIRE((GetWindowLongPtrW(hiddenMipCombo,GWL_STYLE)&WS_VISIBLE)==0);
            CSPPLUS_REQUIRE((GetWindowLongPtrW(hiddenNatCombo,GWL_STYLE)&WS_VISIBLE)==0);
            CSPPLUS_REQUIRE((GetWindowLongPtrW(hiddenFlipEdit,GWL_STYLE)&WS_VISIBLE)==0);
            RECT flipLog{};{ const bool _csp_ok = static_cast<bool>(ComputePageControlRect(&nds,ID_FLIP_HOLD_INTERVAL,flipLog)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ComputePageControlRect(&nds,ID_FLIP_HOLD_INTERVAL,flipLog)"); }
            POINT flipMid{nds.Scale((flipLog.left+flipLog.right)/2),nds.Scale((flipLog.top+flipLog.bottom)/2)};
            CSPPLUS_REQUIRE(HitTestToolsOption(&nds,flipMid)==ID_FLIP_HOLD_INTERVAL);
            // Switch to Page 2 (WorkTime): hiddenFmtEdit stays hidden; DEFAULT_ID updates native edit text!
            const int beforeWt=editSyncCalls;
            SwitchSettingsPage(nativeHostDlg,&nds,SettingsPage::WorkTime,false);
            CSPPLUS_REQUIRE(editSyncCalls>beforeWt&&(GetWindowLongPtrW(hiddenFmtEdit,GWL_STYLE)&WS_VISIBLE)==0);
            { const bool _csp_ok = static_cast<bool>(HandlePageCommand(nativeHostDlg,&nds,MAKEWPARAM(DEFAULT_ID,BN_CLICKED))); CSPPLUS_REQUIRE_MSG(_csp_ok, "HandlePageCommand(nativeHostDlg,&nds,MAKEWPARAM(DEFAULT_ID,BN_CLICKED))"); }
            CSPPLUS_REQUIRE(setTextId==FORMAT_ID&&setTextVal==DEFAULT_FORMAT);
            { const bool _csp_ok = static_cast<bool>(DestroyWindow(nativeHostDlg)); CSPPLUS_REQUIRE_MSG(_csp_ok, "DestroyWindow(nativeHostDlg)"); }
        }

        // Phase 0.5 regression: degraded core (coreFeaturesLoaded==false) + strict INI preservation
        // for unavailable modules (VHSV, CanvasFlip, ScrollbarHide, MixPalette, History, BrushOptimize)
        // + safe fallback when host is unselected & nativeSkinReady==false.
        {
            { const bool _csp_ok = static_cast<bool>(WritePrivateProfileStringW(L"VHSV",L"Enabled",L"1",ini)); CSPPLUS_REQUIRE_MSG(_csp_ok, "WritePrivateProfileStringW(L\"VHSV\",L\"Enabled\",L\"1\",ini)"); }
            { const bool _csp_ok = static_cast<bool>(WritePrivateProfileStringW(L"CanvasFlip",L"Enabled",L"1",ini)); CSPPLUS_REQUIRE_MSG(_csp_ok, "WritePrivateProfileStringW(L\"CanvasFlip\",L\"Enabled\",L\"1\",ini)"); }
            { const bool _csp_ok = static_cast<bool>(WritePrivateProfileStringW(L"CanvasFlip",L"HoldIntervalMs",L"350",ini)); CSPPLUS_REQUIRE_MSG(_csp_ok, "WritePrivateProfileStringW(L\"CanvasFlip\",L\"HoldIntervalMs\",L\"350\",ini)"); }
            { const bool _csp_ok = static_cast<bool>(WritePrivateProfileStringW(L"ScrollbarHide",L"Enabled",L"1",ini)); CSPPLUS_REQUIRE_MSG(_csp_ok, "WritePrivateProfileStringW(L\"ScrollbarHide\",L\"Enabled\",L\"1\",ini)"); }
            { const bool _csp_ok = static_cast<bool>(WritePrivateProfileStringW(L"MixPalette",L"Enabled",L"1",ini)); CSPPLUS_REQUIRE_MSG(_csp_ok, "WritePrivateProfileStringW(L\"MixPalette\",L\"Enabled\",L\"1\",ini)"); }
            { const bool _csp_ok = static_cast<bool>(WritePrivateProfileStringW(L"BlendModePreview",L"Enabled",L"1",ini)); CSPPLUS_REQUIRE_MSG(_csp_ok, "WritePrivateProfileStringW(L\"BlendModePreview\",L\"Enabled\",L\"1\",ini)"); }
            { const bool _csp_ok = static_cast<bool>(WritePrivateProfileStringW(L"History",L"SkipCanvasRotateFlip",L"1",ini)); CSPPLUS_REQUIRE_MSG(_csp_ok, "WritePrivateProfileStringW(L\"History\",L\"SkipCanvasRotateFlip\",L\"1\",ini)"); }
            { const bool _csp_ok = static_cast<bool>(WritePrivateProfileStringW(L"BrushOptimize",L"Enabled",L"1",ini)); CSPPLUS_REQUIRE_MSG(_csp_ok, "WritePrivateProfileStringW(L\"BrushOptimize\",L\"Enabled\",L\"1\",ini)"); }
            { const bool _csp_ok = static_cast<bool>(WritePrivateProfileStringW(L"BrushOptimize",L"Catchup",L"1",ini)); CSPPLUS_REQUIRE_MSG(_csp_ok, "WritePrivateProfileStringW(L\"BrushOptimize\",L\"Catchup\",L\"1\",ini)"); }
            { const bool _csp_ok = static_cast<bool>(WritePrivateProfileStringW(L"Display",L"CustomFormatEnabled",L"0",ini)); CSPPLUS_REQUIRE_MSG(_csp_ok, "WritePrivateProfileStringW(L\"Display\",L\"CustomFormatEnabled\",L\"0\",ini)"); }

            // 1. All optional modules unavailable (simulating CSP 5.2.0 pre-port) + user edits Page 2 WorkTime.
            const bool prevCf=CanvasFlipModule::cfAvailable;
            const bool prevSh=ScrollbarHideModule::shAvailable;
            const bool prevMp=MixPaletteModule::mpAvailable;
            const bool prevBm=BlendModePreviewModule::bmAvailable;
            const bool prevNp=NavigatorPreviewModule::npAvailable;
            const bool prevSb=SearchBoxPopupModule::sbAvailable;
            const bool prevS2=ColorMixModule::s2Available;
            const bool prevTs=TonalSmoothModule::tsAvailable;
            const bool prevHist=HistoryModule::stubAvailable;
            CanvasFlipModule::cfAvailable=false;
            ScrollbarHideModule::shAvailable=false;
            MixPaletteModule::mpAvailable=false;
            BlendModePreviewModule::bmAvailable=false;
            NavigatorPreviewModule::npAvailable=false;
            SearchBoxPopupModule::sbAvailable=false;
            ColorMixModule::s2Available=false;
            TonalSmoothModule::tsAvailable=false;
            HistoryModule::stubAvailable=false;
            { const bool _csp_ok = static_cast<bool>(!CspHost::Select("4363ae9de259378f000000000000000000000000000000000000000000000000")); CSPPLUS_REQUIRE_MSG(_csp_ok, "!CspHost::Select(\"4363ae9de259378f000000000000000000000000000000000000000000000000\")"); }
            nativeSkinReady=false;
            CSPPLUS_REQUIRE(Owner()==nullptr); // Must not throw on unselected host!
            InitializeCspPlus(GetModuleHandleW(nullptr),nullptr,ini);

            HWND degDlg=CreateWindowExW(0,L"STATIC",L"",WS_POPUP,0,0,500,500,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
            CSPPLUS_REQUIRE(degDlg);
            DialogState dds{};
            dds.dpi=96;
            dds.pageMetrics=ComputePageBodyMetrics(464,490,0,0,true);
            InitDialogThemeColors(&dds);
            dds.featuresLoaded=ReadFunctionSettings(dds.features,&dds.coreFeaturesLoaded);
            CSPPLUS_REQUIRE(!dds.coreFeaturesLoaded&&dds.features.available==0);
            dds.initialFeatures=dds.features;
            dds.flipHoldDraftMs=CanvasFlipModule::GetHoldIntervalMs();
            dds.initialFlipHoldMs=dds.flipHoldDraftMs;
            dds.workTimeDraft=GetWorkTimeStyle();
            dds.initialWorkTime=dds.workTimeDraft;
            dds.historyDraft=HistoryModule::GetSettings();
            dds.initialHistory=dds.historyDraft;
            dds.brushAvailable=false;
            dds.brushBusy=false;
            PopulateAllSettingsPages(degDlg,&dds);
            // Degraded-core banner must be shown on Page 0 ERROR_ID; unavailable checkboxes disabled.
            wchar_t errBanner[256]{};
            GetDlgItemTextW(degDlg,ERROR_ID,errBanner,_countof(errBanner));
            CSPPLUS_REQUIRE(wcsstr(errBanner,L"核心调色/变形开关暂未适配当前版本")!=nullptr);
            CSPPLUS_REQUIRE(!IsWindowEnabled(GetDlgItem(degDlg,FEATURE_FIRST)));
            CSPPLUS_REQUIRE(!IsWindowEnabled(GetDlgItem(degDlg,FEATURE_FIRST+9)));
            CSPPLUS_REQUIRE(!IsWindowEnabled(GetDlgItem(degDlg,ID_FLIP_HOLD_INTERVAL)));
            // Edit Page 2 WorkTime format and commit -> MUST preserve all 6 unavailable modules' INI values!
            dds.workTimeDraft={true,L"HH:mm:ss",1};
            CheckDlgButton(degDlg,ENABLE_ID,BST_CHECKED);
            SetDlgItemTextW(degDlg,FORMAT_ID,L"HH:mm:ss");
            // Even if historyDraft were mutated programmatically, unavailable History MUST NOT write INI!
            dds.historyDraft.skipCanvasRotateFlip=false;
            { const bool _csp_ok = static_cast<bool>(CommitAllSettingsPages(degDlg,&dds)); CSPPLUS_REQUIRE_MSG(_csp_ok, "CommitAllSettingsPages(degDlg,&dds)"); }
            CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"Display",L"CustomFormatEnabled",0,ini)==1);
            CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"VHSV",L"Enabled",0,ini)==1);
            CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"CanvasFlip",L"Enabled",0,ini)==1);
            CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"CanvasFlip",L"HoldIntervalMs",0,ini)==350);
            CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"ScrollbarHide",L"Enabled",0,ini)==1);
            CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"MixPalette",L"Enabled",0,ini)==1);
            CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"BlendModePreview",L"Enabled",0,ini)==1);
            CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"History",L"SkipCanvasRotateFlip",0,ini)==1);
            CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"BrushOptimize",L"Enabled",0,ini)==1);
            CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"BrushOptimize",L"Catchup",0,ini)==1);
            DestroyDialogResources(&dds);
            { const bool _csp_ok = static_cast<bool>(DestroyWindow(degDlg)); CSPPLUS_REQUIRE_MSG(_csp_ok, "DestroyWindow(degDlg)"); }

            // 2. Partial host: coreFeaturesLoaded==false, CanvasFlip available, others unavailable.
            //    Toggling CanvasFlip off must succeed without CSPMOD.dll and preserve VHSV/ScrollbarHide/MixPalette=1!
            CanvasFlipModule::cfAvailable=true;
            CanvasFlipModule::Prepare(ini,true);
            HWND partialDlg=CreateWindowExW(0,L"STATIC",L"",WS_POPUP,0,0,500,500,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
            CSPPLUS_REQUIRE(partialDlg);
            DialogState pds{};
            pds.dpi=96;
            pds.pageMetrics=ComputePageBodyMetrics(464,490,0,0,true);
            pds.featuresLoaded=ReadFunctionSettings(pds.features,&pds.coreFeaturesLoaded);
            CSPPLUS_REQUIRE(pds.featuresLoaded&&!pds.coreFeaturesLoaded);
            CSPPLUS_REQUIRE((pds.features.available&CanvasFlipModule::Feature)!=0);
            CSPPLUS_REQUIRE((pds.features.available&ScrollbarHideModule::Feature)==0);
            pds.initialFeatures=pds.features;
            pds.flipHoldDraftMs=CanvasFlipModule::GetHoldIntervalMs();
            pds.initialFlipHoldMs=pds.flipHoldDraftMs;
            pds.workTimeDraft=GetWorkTimeStyle();
            pds.initialWorkTime=pds.workTimeDraft;
            pds.historyDraft=HistoryModule::GetSettings();
            pds.initialHistory=pds.historyDraft;
            PopulateAllSettingsPages(partialDlg,&pds);
            CSPPLUS_REQUIRE(IsWindowEnabled(GetDlgItem(partialDlg,FEATURE_FIRST+9)));
            CSPPLUS_REQUIRE(!IsWindowEnabled(GetDlgItem(partialDlg,FEATURE_FIRST)));
            CheckDlgButton(partialDlg,FEATURE_FIRST+9,BST_UNCHECKED);
            { const bool _csp_ok = static_cast<bool>(CommitAllSettingsPages(partialDlg,&pds)); CSPPLUS_REQUIRE_MSG(_csp_ok, "CommitAllSettingsPages(partialDlg,&pds)"); }
            CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"CanvasFlip",L"Enabled",1,ini)==0);
            CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"VHSV",L"Enabled",0,ini)==1);
            CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"ScrollbarHide",L"Enabled",0,ini)==1);
            CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"MixPalette",L"Enabled",0,ini)==1);
            CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"BlendModePreview",L"Enabled",0,ini)==1);
            CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"History",L"SkipCanvasRotateFlip",0,ini)==1);
            CSPPLUS_REQUIRE(GetPrivateProfileIntW(L"BrushOptimize",L"Enabled",0,ini)==1);
            { const bool _csp_ok = static_cast<bool>(DestroyWindow(partialDlg)); CSPPLUS_REQUIRE_MSG(_csp_ok, "DestroyWindow(partialDlg)"); }

            // Restore test fixture defaults.
            CanvasFlipModule::cfAvailable=prevCf;
            ScrollbarHideModule::shAvailable=prevSh;
            MixPaletteModule::mpAvailable=prevMp;
            BlendModePreviewModule::bmAvailable=prevBm;
            NavigatorPreviewModule::npAvailable=prevNp;
            SearchBoxPopupModule::sbAvailable=prevSb;
            ColorMixModule::s2Available=prevS2;
            TonalSmoothModule::tsAvailable=prevTs;
            HistoryModule::stubAvailable=prevHist;
            { const bool _csp_ok = static_cast<bool>(WritePrivateProfileStringW(L"Display",L"CustomFormatEnabled",L"0",ini)); CSPPLUS_REQUIRE_MSG(_csp_ok, "WritePrivateProfileStringW(L\"Display\",L\"CustomFormatEnabled\",L\"0\",ini)"); }
            { const bool _csp_ok = static_cast<bool>(WritePrivateProfileStringW(L"CanvasFlip",L"HoldIntervalMs",L"300",ini)); CSPPLUS_REQUIRE_MSG(_csp_ok, "WritePrivateProfileStringW(L\"CanvasFlip\",L\"HoldIntervalMs\",L\"300\",ini)"); }
            { const bool _csp_ok = static_cast<bool>(WritePrivateProfileStringW(L"History",L"SkipCanvasRotateFlip",L"0",ini)); CSPPLUS_REQUIRE_MSG(_csp_ok, "WritePrivateProfileStringW(L\"History\",L\"SkipCanvasRotateFlip\",L\"0\",ini)"); }

            // 3. CSP 5.2.0 non-5.1.5 host: SetBrushOptimizeSupported(ini, true) enables BrushOptimizeBridge
            //    even when CspHost::IsCsp515() == false, and ModuleStatus callback enriches disabled hover/page status!
            {
                { const bool _csp_ok = static_cast<bool>(!CspHost::Select("4363ae9de259378fd1618da93ac90a7da4fcdbf6867b2dc52ded73c321ca33c0")); CSPPLUS_REQUIRE_MSG(_csp_ok, "!CspHost::Select(\"4363ae9de259378fd1618da93ac90a7da4fcdbf6867b2dc52ded73c321ca33c0\")"); }
                CSPPLUS_REQUIRE(!CspHost::IsCsp515());
                SetBrushOptimizeSupported(ini,true);
                CSPPLUS_REQUIRE(BrushOptimizeBridge::hostSupported);
                bool av520=false,bz520=false;
                (void)BrushOptimizeBridge::ReadForDialog(av520,bz520);
                CSPPLUS_REQUIRE(av520&&!bz520);

                HWND dlg520=CreateWindowExW(0,L"STATIC",L"",WS_POPUP,0,0,500,500,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
                CSPPLUS_REQUIRE(dlg520);
                DialogState ds520{};
                ds520.dpi=96;
                ds520.activePage=SettingsPage::BrushOptimize;
                ds520.pageMetrics=ComputePageBodyMetrics(464,490,0,0,true);
                ds520.brushAvailable=av520;
                ds520.brushBusy=false;
                PopulateAllSettingsPages(dlg520,&ds520);
                RefreshBrushOptimizeControls(dlg520,&ds520);
                wchar_t stBuf[256]{};
                GetDlgItemTextW(dlg520,ID_BRUSH_STATUS,stBuf,_countof(stBuf));
                CSPPLUS_REQUIRE(std::wstring(stBuf).empty());
                CSPPLUS_REQUIRE(IsWindowEnabled(GetDlgItem(dlg520,ID_BRUSH_MASTER)));

                // Verify ModuleStatus diagnostics for disabled switches & pages (Section 7.2)
                SetModuleStatusQueryCallback([](const char* name) noexcept -> CspProfileV2::ModuleStatus {
                    if(std::strcmp(name,"vhsv")==0) return CspProfileV2::ModuleStatus::GuardMismatch;
                    if(std::strcmp(name,"flip")==0) return CspProfileV2::ModuleStatus::SafeModeBlocked;
                    if(std::strcmp(name,"history")==0) return CspProfileV2::ModuleStatus::OffsetMismatch;
                    if(std::strcmp(name,"brushlab")==0) return CspProfileV2::ModuleStatus::SafeModeBlocked;
                    return CspProfileV2::ModuleStatus::ProfileMissing;
                });
                ds520.features.available=0;
                const std::wstring tipVhsv=FormatToolsOptionTip(FEATURE_FIRST+7,&ds520);
                CSPPLUS_REQUIRE(tipVhsv.find(L"字节签名校验未通过")!=std::wstring::npos);
                const std::wstring tipFlip=FormatToolsOptionTip(FEATURE_FIRST+9,&ds520);
                CSPPLUS_REQUIRE(tipFlip.find(L"安全模式已熔断")!=std::wstring::npos);
                // When module IS available, original description is returned untouched.
                ds520.features.available=VhsvModule::Feature;
                CSPPLUS_REQUIRE(FormatToolsOptionTip(FEATURE_FIRST+7,&ds520)==ToolsOptionDescription(FEATURE_FIRST+7));

                SetBrushOptimizeSupported(ini,false);
                ds520.brushAvailable=false;
                RefreshBrushOptimizeControls(dlg520,&ds520);
                GetDlgItemTextW(dlg520,ID_BRUSH_STATUS,stBuf,_countof(stBuf));
                CSPPLUS_REQUIRE(std::wstring(stBuf).find(L"安全模式已熔断")!=std::wstring::npos);

                HistoryModule::stubAvailable=false;
                RefreshHistoryControls(dlg520,&ds520);
                GetDlgItemTextW(dlg520,ID_HIST_STATUS,stBuf,_countof(stBuf));
                CSPPLUS_REQUIRE(std::wstring(stBuf).find(L"结构体偏移变化")!=std::wstring::npos);

                HistoryModule::stubAvailable=prevHist;
                SetModuleStatusQueryCallback(nullptr);
                { const bool _csp_ok = static_cast<bool>(DestroyWindow(dlg520)); CSPPLUS_REQUIRE_MSG(_csp_ok, "DestroyWindow(dlg520)"); }

                // 4. prepareT2Defaults=false defers legacy IsCsp515() Prepare calls so CSP 5.2.0
                //    does not clobber Profile v2 hostSupported or emit spurious V-HSV unavailable logs.
                SetBrushOptimizeSupported(ini,true);
                CSPPLUS_REQUIRE(BrushOptimizeBridge::hostSupported);
                InitializeCspPlusSettings(GetModuleHandleW(nullptr),nullptr,ini,false);
                CSPPLUS_REQUIRE(BrushOptimizeBridge::hostSupported);

                // 5. Two-phase headless Phase-A early BrushLab startup sync (ABI bit 0x4000u):
                //    applies engine settings before main window is visible, and falls back cleanly on legacy 0x3fffu.
                {
                    static uint32_t syncMockFlags=0x7fffu;
                    static int syncApplyCalls=0;
                    static HWND syncLastOwner=reinterpret_cast<HWND>(static_cast<uintptr_t>(1));
                    static BrushOptimizeSettingsV1 syncLastAbi{};
                    BrushOptimizeBridge::queryOverride=[](BrushOptimizeSettingsV1* out)->BOOL{
                        if(!out||out->structSize!=sizeof(BrushOptimizeSettingsV1)||out->version!=1)return FALSE;
                        *out={};
                        out->structSize=sizeof(BrushOptimizeSettingsV1);
                        out->version=1;
                        out->flags=syncMockFlags;
                        out->runtimeStatus=1u;
                        return TRUE;
                    };
                    BrushOptimizeBridge::applyOverride=[](HWND owner,const BrushOptimizeSettingsV1* desired)->BOOL{
                        if(!desired)return FALSE;
                        ++syncApplyCalls;
                        syncLastOwner=owner;
                        syncLastAbi=*desired;
                        return TRUE;
                    };

                    // Case 5a: Mixed engine + UI toggles with 0xffffu (separate OwnedCpu=0, GpuVram=1) -> Phase-A fires with owner==nullptr, UI bits zeroed,
                    //          startupPhaseAApplied=true, startupApplied stays false waiting for Phase-B ownerReady.
                    { const bool _csp_ok = static_cast<bool>(WritePrivateProfileStringW(L"BrushOptimize",L"Enabled",L"1",ini)); CSPPLUS_REQUIRE_MSG(_csp_ok, "WritePrivateProfileStringW(L\"BrushOptimize\",L\"Enabled\",L\"1\",ini)"); }
                    { const bool _csp_ok = static_cast<bool>(WritePrivateProfileStringW(L"BrushOptimize",L"OwnedCpu",L"0",ini)); CSPPLUS_REQUIRE_MSG(_csp_ok, "WritePrivateProfileStringW(L\"BrushOptimize\",L\"OwnedCpu\",L\"0\",ini)"); }
                    { const bool _csp_ok = static_cast<bool>(WritePrivateProfileStringW(L"BrushOptimize",L"GpuVram",L"1",ini)); CSPPLUS_REQUIRE_MSG(_csp_ok, "WritePrivateProfileStringW(L\"BrushOptimize\",L\"GpuVram\",L\"1\",ini)"); }
                    { const bool _csp_ok = static_cast<bool>(WritePrivateProfileStringW(L"BrushOptimize",L"VramMipmap",L"2",ini)); CSPPLUS_REQUIRE_MSG(_csp_ok, "WritePrivateProfileStringW(L\"BrushOptimize\",L\"VramMipmap\",L\"2\",ini)"); }
                    { const bool _csp_ok = static_cast<bool>(WritePrivateProfileStringW(L"BrushOptimize",L"NaturalMediaMode",L"2",ini)); CSPPLUS_REQUIRE_MSG(_csp_ok, "WritePrivateProfileStringW(L\"BrushOptimize\",L\"NaturalMediaMode\",L\"2\",ini)"); }
                    { const bool _csp_ok = static_cast<bool>(WritePrivateProfileStringW(L"BrushOptimize",L"DrawingOpt",L"1",ini)); CSPPLUS_REQUIRE_MSG(_csp_ok, "WritePrivateProfileStringW(L\"BrushOptimize\",L\"DrawingOpt\",L\"1\",ini)"); }
                    { const bool _csp_ok = static_cast<bool>(WritePrivateProfileStringW(L"BrushOptimize",L"Catchup",L"1",ini)); CSPPLUS_REQUIRE_MSG(_csp_ok, "WritePrivateProfileStringW(L\"BrushOptimize\",L\"Catchup\",L\"1\",ini)"); }
                    { const bool _csp_ok = static_cast<bool>(WritePrivateProfileStringW(L"BrushOptimize",L"TipCursor",L"1",ini)); CSPPLUS_REQUIRE_MSG(_csp_ok, "WritePrivateProfileStringW(L\"BrushOptimize\",L\"TipCursor\",L\"1\",ini)"); }
                    { const bool _csp_ok = static_cast<bool>(WritePrivateProfileStringW(L"BrushOptimize",L"PredictiveStroke",L"1",ini)); CSPPLUS_REQUIRE_MSG(_csp_ok, "WritePrivateProfileStringW(L\"BrushOptimize\",L\"PredictiveStroke\",L\"1\",ini)"); }
                    syncMockFlags=0xffffu;
                    syncApplyCalls=0;
                    BrushOptimizeBridge::Prepare(ini,true);
                    CSPPLUS_REQUIRE(!BrushOptimizeBridge::startupApplied&&!BrushOptimizeBridge::startupPhaseAApplied);
                    ScheduleBrushOptimizeStartupSync();
                    CSPPLUS_REQUIRE(BrushOptimizeBridge::startupHost!=nullptr);
                    SendMessageW(BrushOptimizeBridge::startupHost,WM_TIMER,kBrushStartupSyncTimerId,0);
                    CSPPLUS_REQUIRE(syncApplyCalls==1&&syncLastOwner==nullptr);
                    CSPPLUS_REQUIRE((syncLastAbi.flags&0xc000u)==0xc000u);
                    CSPPLUS_REQUIRE(syncLastAbi.ownedCpu==0u&&syncLastAbi.gpuVram==1u&&syncLastAbi.vramMipmap==2u&&syncLastAbi.naturalMediaMode==2u&&syncLastAbi.drawingOpt==1u);
                    CSPPLUS_REQUIRE(syncLastAbi.catchup==0u&&syncLastAbi.tipCursor==0u&&syncLastAbi.predictiveStroke==0u);
                    CSPPLUS_REQUIRE(BrushOptimizeBridge::startupPhaseAApplied&&!BrushOptimizeBridge::startupApplied);
                    CSPPLUS_REQUIRE(BrushOptimizeBridge::startupHost!=nullptr); // still armed for Phase B
                    // Second tick before owner is ready does not re-apply Phase A.
                    SendMessageW(BrushOptimizeBridge::startupHost,WM_TIMER,kBrushStartupSyncTimerId,0);
                    CSPPLUS_REQUIRE(syncApplyCalls==1);
                    BrushOptimizeBridge::CancelStartupSync();

                    // Case 5b: Engine-only toggles (Catchup=0, TipCursor=0) -> Phase-A finishes startup sync completely!
                    { const bool _csp_ok = static_cast<bool>(WritePrivateProfileStringW(L"BrushOptimize",L"Catchup",L"0",ini)); CSPPLUS_REQUIRE_MSG(_csp_ok, "WritePrivateProfileStringW(L\"BrushOptimize\",L\"Catchup\",L\"0\",ini)"); }
                    { const bool _csp_ok = static_cast<bool>(WritePrivateProfileStringW(L"BrushOptimize",L"TipCursor",L"0",ini)); CSPPLUS_REQUIRE_MSG(_csp_ok, "WritePrivateProfileStringW(L\"BrushOptimize\",L\"TipCursor\",L\"0\",ini)"); }
                    syncApplyCalls=0;
                    BrushOptimizeBridge::Prepare(ini,true);
                    ScheduleBrushOptimizeStartupSync();
                    CSPPLUS_REQUIRE(BrushOptimizeBridge::startupHost!=nullptr);
                    SendMessageW(BrushOptimizeBridge::startupHost,WM_TIMER,kBrushStartupSyncTimerId,0);
                    CSPPLUS_REQUIRE(syncApplyCalls==1&&syncLastOwner==nullptr&&(syncLastAbi.flags&0x4000u)!=0u);
                    CSPPLUS_REQUIRE(BrushOptimizeBridge::startupPhaseAApplied&&BrushOptimizeBridge::startupApplied);
                    CSPPLUS_REQUIRE(BrushOptimizeBridge::startupHost==nullptr);

                    // Case 5c: Legacy BrushLab (0x3fffu, no 0x4000u bit) -> skips Phase-A safely.
                    syncMockFlags=0x3fffu;
                    syncApplyCalls=0;
                    BrushOptimizeBridge::Prepare(ini,true);
                    ScheduleBrushOptimizeStartupSync();
                    CSPPLUS_REQUIRE(BrushOptimizeBridge::startupHost!=nullptr);
                    SendMessageW(BrushOptimizeBridge::startupHost,WM_TIMER,kBrushStartupSyncTimerId,0);
                    CSPPLUS_REQUIRE(syncApplyCalls==0&&!BrushOptimizeBridge::startupPhaseAApplied&&!BrushOptimizeBridge::startupApplied);
                    BrushOptimizeBridge::CancelStartupSync();
                }
            }
        }

        BrushOptimizeBridge::queryOverride=nullptr;
        BrushOptimizeBridge::applyOverride=nullptr;
        { const bool _csp_ok = static_cast<bool>(CspHost::Select(CspHost::Csp510Hash)); CSPPLUS_REQUIRE_MSG(_csp_ok, "CspHost::Select(CspHost::Csp510Hash)"); }
        InitializeCspPlus(GetModuleHandleW(nullptr),nullptr,ini);
    }
    {
        wchar_t keep[20]{};GetPrivateProfileStringW(L"Other",L"Keep",L"",keep,20,ini);
        CSPPLUS_REQUIRE(std::wstring(keep)==L"yes");
    }
    auto previous=GetWorkTimeStyle();configPath+=L"\\missing.ini";{ const bool _csp_ok = static_cast<bool>(!SaveStyle(true,L"HH:mm:ss")); CSPPLUS_REQUIRE_MSG(_csp_ok, "!SaveStyle(true,L\"HH:mm:ss\")"); }
    { const bool _csp_ok = static_cast<bool>(!SaveScrollbarHiddenPalettes(L"图层")); CSPPLUS_REQUIRE_MSG(_csp_ok, "!SaveScrollbarHiddenPalettes(L\"图层\")"); }
    { const bool _csp_ok = static_cast<bool>(!SaveHistorySettings({true})); CSPPLUS_REQUIRE_MSG(_csp_ok, "!SaveHistorySettings({true})"); }
    CSPPLUS_REQUIRE(!HistoryModule::GetSettings().skipCanvasRotateFlip&&!HistoryModule::stubActive);
    { const bool _csp_ok = static_cast<bool>(!SaveCanvasFlipPivotMode(CanvasFlipModule::PivotMode::BrushCursor)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!SaveCanvasFlipPivotMode(CanvasFlipModule::PivotMode::BrushCursor)"); }
    CSPPLUS_REQUIRE(CanvasFlipModule::GetPivotMode()==CanvasFlipModule::PivotMode::SmartCenter&&CanvasFlipModule::cfActivePivot==CanvasFlipModule::PivotMode::SmartCenter);
    { const bool _csp_ok = static_cast<bool>(!SaveCanvasFlipHoldIntervalMs(777)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!SaveCanvasFlipHoldIntervalMs(777)"); }
    CSPPLUS_REQUIRE(CanvasFlipModule::GetHoldIntervalMs()==CanvasFlipModule::kDefaultHoldIntervalMs&&CanvasFlipModule::cfActiveHoldMs==CanvasFlipModule::kDefaultHoldIntervalMs);
    CSPPLUS_REQUIRE(!GetDetailedEffectsHistory());
    CSPPLUS_REQUIRE(GetWorkTimeStyle().generation==previous.generation&&!GetWorkTimeStyle().enabled);
    auto missing=configPath;PublishEffectsHistory(true);InitializeCspPlus(GetModuleHandleW(nullptr),nullptr,missing.c_str());
    CSPPLUS_REQUIRE(!GetDetailedEffectsHistory()&&GetFileAttributesW(missing.c_str())==INVALID_FILE_ATTRIBUTES);
    puts("PASS settings persistence: single history, History skip-rotate-flip & CanvasFlip brush-center round-trip & rollback, read-only initialization, reload, Unicode, unrelated keys and failed-save atomicity");
}
