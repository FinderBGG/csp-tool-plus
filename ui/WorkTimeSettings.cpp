#include "CspPlus.h"
#include "DurationFormat.h"
#include "LayerLabelStyle.h"
#include "NativeSkin.h"
#include "ChannelBBindings.h"
#include "ToolPlusMessages.h"
#include "VhsvModule.h"
#include "CanvasFlipModule.h"
#include "HistoryModule.h"
#include "ScrollbarHideModule.h"
#include "MixPaletteModule.h"
#include "BlendModePreviewModule.h"
#include "BrushSizeHudModule.h"
#include "NavigatorPreviewModule.h"
#include "SearchBoxPopupModule.h"
#include "ColorMixModule.h"
#include "TonalSmoothModule.h"
#include "NativeFilterPassModule.h"
#include "UiLanguage.h"
#include "CspPlusCoreApi.h"
#include "CspPlusInternal.h"
#include <FeatureSettings.h>
#include <uxtheme.h>
#include <dwmapi.h>
#include <commctrl.h>
#include <windowsx.h>
#include <array>
#include <cstring>
#include <vector>
#include <functional>
#include <algorithm>
#pragma comment(lib,"gdi32.lib")
#pragma comment(lib,"uxtheme.lib")
#pragma comment(lib,"dwmapi.lib")
#pragma comment(lib,"comctl32.lib")
static HMODULE instance;
static unsigned char* host;
static std::wstring configPath;
static SRWLOCK settingsLock=SRWLOCK_INIT;
static constexpr wchar_t DEFAULT_FORMAT[]=L"H 小时 mm 分 ss 秒";
static WorkTimeStyle settings{false,DEFAULT_FORMAT,1};
static volatile LONG detailedEffectsHistory=0;
static bool GetDetailedEffectsHistory(){return InterlockedCompareExchange(&detailedEffectsHistory,0,0)!=0;}
static void PublishEffectsHistory(bool detailed){
    InterlockedExchange(&detailedEffectsHistory,detailed?1:0);
    CspPlus::CspPlusModules::SetDetailedEffectsHistory(detailed);
}
static volatile LONG64 latestWorkTime;
static HWND openDialog;
static bool nativeSkinReady;
// PWGroupBox::OnDraw (0x1dca190) and PWStaticText::OnDraw (0x1a1b25c)
// use palette 6 for their background and 7 for text. Their r14 register is -1:
// LEA edx,[r14+7] is index 6, not index 7. Keep these roles explicit.
static constexpr size_t PANEL_COLOR=6*12,TEXT_COLOR=7*12,CONTROL_COLOR=20*12;
static constexpr UINT WM_APP_SELECT_PAGE=WM_APP+1;
static constexpr UINT_PTR kNativeListSyncTimerId=0x5151;
static constexpr UINT_PTR kBrushStartupSyncTimerId=0x5152;
static constexpr wchar_t kSidebarClass[]=L"CSPToolPLUS.SettingsSidebar.1";
static constexpr wchar_t kNativePageHostClass[]=L"CSPToolPLUS.NativePrefPageHost.1";
static constexpr wchar_t kBrushStartupHostClass[]=L"CSPToolPLUS.BrushStartupSync.1";

#pragma pack(push, 4)
struct BrushOptimizeSettingsV1 {
    uint32_t structSize;
    uint32_t version;
    uint32_t flags;             // 0x3ff=base, 0x400=vramMipmap, 0x800=crisp3mode, 0x1000=naturalMediaMode, 0x2000=predictiveStroke, 0x4000=headless Phase-A, 0x8000=separate gpuVram
    uint8_t  catchup;
    uint8_t  catchupShowPath;
    uint8_t  tipCursor;
    uint8_t  ownedCpu;
    uint8_t  drawingOpt;
    uint8_t  regionTail;
    uint8_t  hoverDedup;
    uint8_t  pacing;
    uint8_t  dragOpt;
    uint8_t  previewQueue;
    uint8_t  vramMipmap;
    uint8_t  naturalMediaMode;  // bit12: 0=关, 1=OKLab光学混色, 2=水彩湿边+纸谷沉淀, 3=全部开启 (需 gpuVram)
    uint32_t runtimeStatus;
    uint8_t  predictiveStroke;  // bit13: 0=关, 1=1帧预测笔帽+起笔防尖刺 (需 catchup)
    uint8_t  gpuVram;           // bit15: 0=关, 1=GPU 显存加速
    uint8_t  reserved[2];
    uint32_t reserved2[4];
};
#pragma pack(pop)
static_assert(sizeof(BrushOptimizeSettingsV1)==48,"BrushOptimizeSettingsV1 ABI size");

struct ExperimentalSentinelConfig {
    bool predictiveStroke=false; // legacy %LOCALAPPDATA%\CSPPlus\ENABLE_PREDICTIVE_STROKE
    uint8_t naturalMediaMode=0;  // legacy %LOCALAPPDATA%\CSPPlus\ENABLE_NATURAL_MEDIA (0..3)
    bool operator==(const ExperimentalSentinelConfig& o)const{
        return predictiveStroke==o.predictiveStroke&&naturalMediaMode==o.naturalMediaMode;
    }
    bool operator!=(const ExperimentalSentinelConfig& o)const{return !(*this==o);}
};
namespace ExperimentalSentinelBridge {
static ExperimentalSentinelConfig Read();
static bool Save(const ExperimentalSentinelConfig& next,std::wstring* errorOut);
}

struct BrushOptimizeConfig {
    bool master=false;
    bool catchup=false;
    bool catchupShowPath=true;
    bool tipCursor=false;
    bool ownedCpu=false;
    bool gpuVram=false;
    uint8_t vramMipmap=0;        // 0=关闭(0-LSB), 1=标准 Mipmap(Lanczos-3), 2=清晰采样(类 PS: Lanczos-3 + Catmull-Rom)
    uint8_t naturalMediaMode=0;  // 0=关闭(0-LSB), 1=OKLab光学混色, 2=水彩湿边+纸谷沉淀, 3=全部开启 (依赖 gpuVram)
    bool predictiveStroke=false; // 1帧预测笔帽与起笔防尖刺 (依赖 catchup)
    bool drawingOpt=false;
    bool regionTail=false;
    bool hoverDedup=false;
    bool pacing=false;
    bool dragOpt=false;
    bool previewQueue=false;
    bool operator==(const BrushOptimizeConfig& o) const noexcept {
        return master==o.master&&catchup==o.catchup&&catchupShowPath==o.catchupShowPath&&
               tipCursor==o.tipCursor&&ownedCpu==o.ownedCpu&&gpuVram==o.gpuVram&&vramMipmap==o.vramMipmap&&
               naturalMediaMode==o.naturalMediaMode&&predictiveStroke==o.predictiveStroke&&
               drawingOpt==o.drawingOpt&&regionTail==o.regionTail&&hoverDedup==o.hoverDedup&&
               pacing==o.pacing&&dragOpt==o.dragOpt&&previewQueue==o.previewQueue;
    }
    bool operator!=(const BrushOptimizeConfig& o) const noexcept { return !(*this==o); }
    bool AnyToggleEnabled() const noexcept {
        return catchup||tipCursor||ownedCpu||gpuVram||drawingOpt||regionTail||
               hoverDedup||pacing||dragOpt||previewQueue;
    }
    bool HasNonUiToggleEnabled() const noexcept {
        return ownedCpu||gpuVram||drawingOpt||regionTail||hoverDedup||pacing||dragOpt||previewQueue;
    }
    bool NeedsUiOwner() const noexcept {
        return catchup||tipCursor;
    }
    bool NeedsStartupApply() const noexcept {
        return master&&AnyToggleEnabled();
    }
    BrushOptimizeConfig Effective() const noexcept {
        if(master){
            BrushOptimizeConfig e=*this;
            if(!e.gpuVram){
                e.vramMipmap=0u;
                e.naturalMediaMode=0u;
            }
            if(!e.catchup){
                e.predictiveStroke=false;
            }
            return e;
        }
        BrushOptimizeConfig off{};
        off.master=false;
        off.catchupShowPath=catchupShowPath;
        return off;
    }
    BrushOptimizeConfig NonUiPhaseA() const noexcept {
        BrushOptimizeConfig e=Effective();
        e.catchup=false;
        e.tipCursor=false;
        e.predictiveStroke=false;
        return e;
    }
    BrushOptimizeSettingsV1 ToAbi(bool crispSupported=true,bool naturalMediaSupported=true,bool predictiveSupported=true,bool gpuVramSupported=true) const noexcept {
        BrushOptimizeSettingsV1 v{};
        v.structSize=sizeof(BrushOptimizeSettingsV1);
        v.version=1;
        v.flags=0x7ffu|(crispSupported?0x800u:0u)|(naturalMediaSupported?0x1000u:0u)|(predictiveSupported?0x2000u:0u)|(gpuVramSupported?0x8000u:0u);
        v.catchup=catchup?1u:0u;
        v.catchupShowPath=catchupShowPath?1u:0u;
        v.tipCursor=tipCursor?1u:0u;
        const bool effectiveGpu=gpuVramSupported?gpuVram:(ownedCpu||gpuVram);
        v.ownedCpu=(gpuVramSupported?ownedCpu:effectiveGpu)?1u:0u;
        v.gpuVram=gpuVramSupported?(gpuVram?1u:0u):0u;
        v.drawingOpt=drawingOpt?1u:0u;
        v.regionTail=regionTail?1u:0u;
        v.hoverDedup=hoverDedup?1u:0u;
        v.pacing=pacing?1u:0u;
        v.dragOpt=dragOpt?1u:0u;
        v.previewQueue=previewQueue?1u:0u;
        if(effectiveGpu&&vramMipmap!=0u){
            v.vramMipmap=(vramMipmap>=2u&&crispSupported)?2u:1u;
        }else{
            v.vramMipmap=0u;
        }
        v.naturalMediaMode=(naturalMediaSupported&&effectiveGpu)?static_cast<uint8_t>(naturalMediaMode&3u):0u;
        v.predictiveStroke=(predictiveSupported&&catchup&&predictiveStroke)?1u:0u;
        return v;
    }
    static BrushOptimizeConfig FromAbi(const BrushOptimizeSettingsV1& v,bool masterEnabled=false) noexcept {
        BrushOptimizeConfig c{};
        c.master=masterEnabled;
        c.catchup=v.catchup!=0;
        c.catchupShowPath=v.catchupShowPath!=0;
        c.tipCursor=v.tipCursor!=0;
        c.ownedCpu=v.ownedCpu!=0;
        c.gpuVram=((v.flags&0x8000u)!=0u)?(v.gpuVram!=0u):c.ownedCpu;
        if((v.flags&0x400u)!=0u&&v.vramMipmap!=0u){
            c.vramMipmap=((v.flags&0x800u)!=0u&&v.vramMipmap>=2u)?2u:1u;
        }else{
            c.vramMipmap=0u;
        }
        c.naturalMediaMode=((v.flags&0x1000u)!=0u)?static_cast<uint8_t>(v.naturalMediaMode&3u):0u;
        c.predictiveStroke=((v.flags&0x2000u)!=0u)?(v.predictiveStroke!=0u):false;
        c.drawingOpt=v.drawingOpt!=0;
        c.regionTail=v.regionTail!=0;
        c.hoverDedup=v.hoverDedup!=0;
        c.pacing=v.pacing!=0;
        c.dragOpt=v.dragOpt!=0;
        c.previewQueue=v.previewQueue!=0;
        return c;
    }
};

namespace BrushOptimizeBridge {
using QueryFn=BOOL(WINAPI*)(BrushOptimizeSettingsV1*);
using ApplyFn=BOOL(WINAPI*)(HWND,const BrushOptimizeSettingsV1*);
static bool hostSupported=false;
static BrushOptimizeConfig savedConfig{};
static bool startupPhaseAApplied=false;
static bool startupApplied=false;
static unsigned startupAttempts=0;
static HWND startupHost=nullptr;
static QueryFn queryOverride=nullptr;
static ApplyFn applyOverride=nullptr;

static QueryFn ResolveQuery(){
    if(queryOverride)return queryOverride;
    auto mod=GetModuleHandleW(L"CSP_BrushLab.dll");
    return mod?reinterpret_cast<QueryFn>(GetProcAddress(mod,"CSPBrushLab_QueryOptimizationStateV1")):nullptr;
}
static ApplyFn ResolveApply(){
    if(applyOverride)return applyOverride;
    auto mod=GetModuleHandleW(L"CSP_BrushLab.dll");
    return mod?reinterpret_cast<ApplyFn>(GetProcAddress(mod,"CSPBrushLab_ApplyOptimizationSettingsV1")):nullptr;
}
static bool QueryLive(BrushOptimizeConfig& out,uint32_t* runtimeStatusOut=nullptr,uint32_t* flagsOut=nullptr){
    if(!hostSupported)return false;
    auto fn=ResolveQuery();
    if(!fn)return false;
    BrushOptimizeSettingsV1 raw{};
    raw.structSize=sizeof(BrushOptimizeSettingsV1);
    raw.version=1;
    if(!fn(&raw))return false;
    out=BrushOptimizeConfig::FromAbi(raw);
    if(runtimeStatusOut)*runtimeStatusOut=raw.runtimeStatus;
    if(flagsOut)*flagsOut=raw.flags;
    return true;
}
static bool Available(){
    BrushOptimizeConfig ignored{};
    return QueryLive(ignored);
}
static bool Apply(HWND owner,const BrushOptimizeConfig& cfg){
    if(!hostSupported)return false;
    auto fn=ResolveApply();
    if(!fn)return false;
    BrushOptimizeConfig ignored{};
    uint32_t liveFlags=0;
    const bool hasLive=QueryLive(ignored,nullptr,&liveFlags);
    const bool crispCap=hasLive?((liveFlags&0x800u)!=0u):true;
    const bool natCap=hasLive?((liveFlags&0x1000u)!=0u):true;
    const bool predCap=hasLive?((liveFlags&0x2000u)!=0u):true;
    const bool gpuVramCap=hasLive?((liveFlags&0x8000u)!=0u):true;
    const auto abi=cfg.ToAbi(crispCap,natCap,predCap,gpuVramCap);
    return fn(owner,&abi)!=FALSE;
}
static bool ApplyHeadlessPhaseA(const BrushOptimizeConfig& cfg){
    if(!hostSupported)return false;
    auto fn=ResolveApply();
    if(!fn)return false;
    BrushOptimizeConfig ignored{};
    uint32_t liveFlags=0;
    const bool hasLive=QueryLive(ignored,nullptr,&liveFlags);
    if(!hasLive||(liveFlags&0x4000u)==0u)return false;
    const bool crispCap=(liveFlags&0x800u)!=0u;
    const bool natCap=(liveFlags&0x1000u)!=0u;
    const bool gpuVramCap=(liveFlags&0x8000u)!=0u;
    auto abi=cfg.ToAbi(crispCap,natCap,false,gpuVramCap);
    abi.catchup=0u;
    abi.tipCursor=0u;
    abi.predictiveStroke=0u;
    abi.flags|=0x4000u;
    return fn(nullptr,&abi)!=FALSE;
}
static void CancelStartupSync(){
    if(startupHost){
        KillTimer(startupHost,kBrushStartupSyncTimerId);
        DestroyWindow(startupHost);
        startupHost=nullptr;
    }
}
static void Prepare(const wchar_t* ini,bool supported){
    CancelStartupSync();
    hostSupported=supported;
    startupPhaseAApplied=false;
    startupApplied=false;
    startupAttempts=0;
    BrushOptimizeConfig c{};
    if(ini&&*ini){
        c.catchup=GetPrivateProfileIntW(L"BrushOptimize",L"Catchup",0,ini)!=0;
        c.catchupShowPath=GetPrivateProfileIntW(L"BrushOptimize",L"CatchupShowPath",1,ini)!=0;
        c.tipCursor=GetPrivateProfileIntW(L"BrushOptimize",L"TipCursor",0,ini)!=0;
        c.ownedCpu=GetPrivateProfileIntW(L"BrushOptimize",L"OwnedCpu",0,ini)!=0;
        const int rawGpuVram=GetPrivateProfileIntW(L"BrushOptimize",L"GpuVram",-1,ini);
        c.gpuVram=(rawGpuVram<0)?c.ownedCpu:(rawGpuVram!=0);
        const int rawMip=GetPrivateProfileIntW(L"BrushOptimize",L"VramMipmap",0,ini);
        c.vramMipmap=(rawMip>=2)?2u:((rawMip==1)?1u:0u);
        const int rawNat=GetPrivateProfileIntW(L"BrushOptimize",L"NaturalMediaMode",-1,ini);
        const int rawPred=GetPrivateProfileIntW(L"BrushOptimize",L"PredictiveStroke",-1,ini);
        if(rawNat<0||rawPred<0){
            // One-time migration from legacy %LOCALAPPDATA%\CSPPlus\ENABLE_* sentinel files.
            const auto legacy=ExperimentalSentinelBridge::Read();
            c.naturalMediaMode=(rawNat<0)?legacy.naturalMediaMode:static_cast<uint8_t>((std::min)(3,(std::max)(0,rawNat)));
            c.predictiveStroke=(rawPred<0)?legacy.predictiveStroke:(rawPred!=0);
        }else{
            c.naturalMediaMode=static_cast<uint8_t>((std::min)(3,(std::max)(0,rawNat)));
            c.predictiveStroke=(rawPred!=0);
        }
        c.drawingOpt=GetPrivateProfileIntW(L"BrushOptimize",L"DrawingOpt",0,ini)!=0;
        c.regionTail=GetPrivateProfileIntW(L"BrushOptimize",L"RegionTail",0,ini)!=0;
        c.hoverDedup=GetPrivateProfileIntW(L"BrushOptimize",L"HoverDedup",0,ini)!=0;
        c.pacing=GetPrivateProfileIntW(L"BrushOptimize",L"Pacing",0,ini)!=0;
        c.dragOpt=GetPrivateProfileIntW(L"BrushOptimize",L"DragOpt",0,ini)!=0;
        c.previewQueue=GetPrivateProfileIntW(L"BrushOptimize",L"PreviewQueue",0,ini)!=0;
        const int explicitMaster=GetPrivateProfileIntW(L"BrushOptimize",L"Enabled",-1,ini);
        c.master=(explicitMaster<0)?c.AnyToggleEnabled():(explicitMaster!=0);
    }
    savedConfig=c;
    if(!savedConfig.NeedsStartupApply())startupApplied=true;
}
static BrushOptimizeConfig ReadForDialog(bool& availableOut,bool& busyOut,
                                         bool* mipmapSupportedOut=nullptr,bool* crispSupportedOut=nullptr,
                                         bool* naturalMediaSupportedOut=nullptr,bool* predictiveSupportedOut=nullptr){
    availableOut=false;
    busyOut=false;
    if(mipmapSupportedOut)*mipmapSupportedOut=false;
    if(crispSupportedOut)*crispSupportedOut=false;
    if(naturalMediaSupportedOut)*naturalMediaSupportedOut=false;
    if(predictiveSupportedOut)*predictiveSupportedOut=false;
    BrushOptimizeConfig live{};
    uint32_t rtStatus=0,liveFlags=0;
    if(QueryLive(live,&rtStatus,&liveFlags)){
        availableOut=true;
        busyOut=(rtStatus&2u)!=0;
        const bool mipCap=(liveFlags&0x400u)!=0u;
        const bool crispCap=mipCap&&((liveFlags&0x800u)!=0u);
        const bool natCap=(liveFlags&0x1000u)!=0u;
        const bool predCap=(liveFlags&0x2000u)!=0u;
        if(mipmapSupportedOut)*mipmapSupportedOut=mipCap;
        if(crispSupportedOut)*crispSupportedOut=crispCap;
        if(naturalMediaSupportedOut)*naturalMediaSupportedOut=natCap;
        if(predictiveSupportedOut)*predictiveSupportedOut=predCap;
        if(!startupApplied)return savedConfig;
        if(!savedConfig.master){
            // Preserve remembered sub-option selections when master switch is OFF,
            // unless the user manually enabled an option via the diagnostic filter panel.
            if(!live.AnyToggleEnabled())return savedConfig;
            live.master=true;
            if(!mipCap||!live.gpuVram)live.vramMipmap=savedConfig.vramMipmap;
            else if(!crispCap&&live.vramMipmap==1u&&savedConfig.vramMipmap==2u)live.vramMipmap=2u;
            if(!natCap||!live.gpuVram)live.naturalMediaMode=savedConfig.naturalMediaMode;
            if(!predCap||!live.catchup)live.predictiveStroke=savedConfig.predictiveStroke;
            return live;
        }
        live.master=true;
        if(!mipCap||!live.gpuVram)live.vramMipmap=savedConfig.vramMipmap;
        else if(!crispCap&&live.vramMipmap==1u&&savedConfig.vramMipmap==2u)live.vramMipmap=2u;
        if(!natCap||!live.gpuVram)live.naturalMediaMode=savedConfig.naturalMediaMode;
        if(!predCap||!live.catchup)live.predictiveStroke=savedConfig.predictiveStroke;
        if(!live.AnyToggleEnabled()&&!savedConfig.AnyToggleEnabled()){
            live.catchupShowPath=savedConfig.catchupShowPath;
        }
        return live;
    }
    return savedConfig;
}
static void Commit(const BrushOptimizeConfig& cfg){
    savedConfig=cfg;
    startupPhaseAApplied=true;
    startupApplied=true;
    CancelStartupSync();
}
}
static HWND Owner();
static LRESULT CALLBACK BrushStartupSyncProc(HWND w,UINT msg,WPARAM wp,LPARAM lp){
    if(msg==WM_TIMER&&wp==kBrushStartupSyncTimerId){
        if(BrushOptimizeBridge::startupApplied||!BrushOptimizeBridge::hostSupported||!BrushOptimizeBridge::savedConfig.NeedsStartupApply()){
            BrushOptimizeBridge::CancelStartupSync();
            return 0;
        }
        ++BrushOptimizeBridge::startupAttempts;
        HWND owner=Owner();
        DWORD pid=0;
        const bool ownerReady=owner&&IsWindow(owner)&&IsWindowVisible(owner)&&
            GetWindowThreadProcessId(owner,&pid)==GetCurrentThreadId()&&pid==GetCurrentProcessId();
        BrushOptimizeConfig liveIgnored{};
        uint32_t liveFlags=0;
        const bool available=BrushOptimizeBridge::QueryLive(liveIgnored,nullptr,&liveFlags);
        if(ownerReady&&available){
            const bool applied=BrushOptimizeBridge::Apply(owner,BrushOptimizeBridge::savedConfig.Effective());
            BrushOptimizeBridge::startupPhaseAApplied=true;
            BrushOptimizeBridge::startupApplied=true;
            BrushOptimizeBridge::CancelStartupSync();
            CspIdleLog(applied?"BrushOptimize: applied saved startup settings to CSP_BrushLab.dll.":"BrushOptimize: startup settings apply deferred/rejected by CSP_BrushLab.dll.");
            return 0;
        }
        if(!BrushOptimizeBridge::startupPhaseAApplied&&available&&((liveFlags&0x4000u)!=0u)){
            const auto eff=BrushOptimizeBridge::savedConfig.Effective();
            if(eff.HasNonUiToggleEnabled()){
                if(BrushOptimizeBridge::ApplyHeadlessPhaseA(eff.NonUiPhaseA())){
                    BrushOptimizeBridge::startupPhaseAApplied=true;
                    if(!eff.NeedsUiOwner()){
                        BrushOptimizeBridge::startupApplied=true;
                        BrushOptimizeBridge::CancelStartupSync();
                        CspIdleLog("BrushOptimize: applied early Phase-A startup settings to CSP_BrushLab.dll (no UI hooks needed).");
                    } else {
                        CspIdleLog("BrushOptimize: applied early Phase-A engine settings to CSP_BrushLab.dll; waiting for main window for Phase-B UI hooks.");
                    }
                    return 0;
                }
            } else {
                BrushOptimizeBridge::startupPhaseAApplied=true;
            }
        }
        if(BrushOptimizeBridge::startupAttempts>=300){
            BrushOptimizeBridge::CancelStartupSync();
            CspIdleLog(BrushOptimizeBridge::startupPhaseAApplied
                ?"BrushOptimize: Phase-B UI startup sync timed out waiting for visible main window (Phase-A engine settings active)."
                :"BrushOptimize: startup sync timed out waiting for CSP_BrushLab.dll.");
        }
        return 0;
    }
    return DefWindowProcW(w,msg,wp,lp);
}
void ScheduleBrushOptimizeStartupSync(){
    if(!BrushOptimizeBridge::hostSupported||BrushOptimizeBridge::startupApplied||
       !BrushOptimizeBridge::savedConfig.NeedsStartupApply()||BrushOptimizeBridge::startupHost)return;
    WNDCLASSW wc{};
    wc.lpfnWndProc=BrushStartupSyncProc;
    wc.hInstance=instance;
    wc.lpszClassName=kBrushStartupHostClass;
    RegisterClassW(&wc);
    BrushOptimizeBridge::startupHost=CreateWindowExW(0,kBrushStartupHostClass,L"",0,0,0,0,0,HWND_MESSAGE,nullptr,instance,nullptr);
    if(BrushOptimizeBridge::startupHost){
        SetTimer(BrushOptimizeBridge::startupHost,kBrushStartupSyncTimerId,50,nullptr);
    }
}

static uint32_t profileNativeWindowHandleRva=0;
static CspProfileV2::ModuleStatus(*gQueryModuleStatus)(const char*) = nullptr;
void SetModuleStatusQueryCallback(CspProfileV2::ModuleStatus(*cb)(const char* moduleName)) noexcept {
    gQueryModuleStatus = cb;
}
void SetBrushOptimizeSupported(const wchar_t* ini, bool supported) noexcept {
    BrushOptimizeBridge::Prepare(ini, supported);
}
static inline bool UiEn() noexcept { return CspPlus::UiLanguage::IsEnglish(); }
static inline const wchar_t* UiPick(const wchar_t* zh,const wchar_t* en) noexcept { return UiEn()?en:zh; }
static const wchar_t* DegradedModuleStatusReason(const char* modKey){
    if(!modKey || !gQueryModuleStatus) return nullptr;
    using CspProfileV2::ModuleStatus;
    switch(gQueryModuleStatus(modKey)){
    case ModuleStatus::ProfileMissing:  return UiPick(L"当前宿主版本未适配（缺少 Profile）", L"Not supported on this host build (missing profile)");
    case ModuleStatus::GuardMismatch:   return UiPick(L"字节签名校验未通过，已自动停用", L"Byte signature guard mismatch; disabled automatically");
    case ModuleStatus::OffsetMismatch:  return UiPick(L"结构体偏移变化，已自动停用", L"Struct offset mismatch; disabled automatically");
    case ModuleStatus::VtableMismatch:  return UiPick(L"虚表校验未通过，已自动停用", L"Vtable check mismatch; disabled automatically");
    case ModuleStatus::HookCollision:   return UiPick(L"检测到 Hook 冲突，已自动停用", L"Hook collision detected; disabled automatically");
    case ModuleStatus::SafeModeBlocked: return UiPick(L"安全模式已熔断该模块（连续崩溃保护）", L"Disabled by Safe Mode (crash protection)");
    case ModuleStatus::InitFailed:      return UiPick(L"模块初始化失败，已自动降级", L"Module initialization failed; degraded automatically");
    default: return nullptr;
    }
}
void SetNativeSkinBinding(const CspProfileV2::NativeSkinBinding* binding, uint32_t nativeWindowHandleRva){
    if(binding&&binding->present){
        NativeSkin::skinBinding=*binding;
    } else {
        NativeSkin::skinBinding={};
    }
    profileNativeWindowHandleRva=nativeWindowHandleRva;
}

void TestNativeSkin(){
    static bool tested=false;if(tested||!host)return;tested=true;NativeSkin::base=host;
    if(!NativeSkin::HasBinding()){
        CspIdleLog("Native skin: no profile binding; Win32 fallback retained.");
        ScheduleBrushOptimizeStartupSync();
        return;
    }
    CspIdleLog("Native skin: beginning isolated PWVImage / PWCheckBox render check.");
    // Rendering uses a private 16 x 16 image; no document, view or live CSP
    // control is changed by the probe. Keep the proven UI until it passes.
    auto run=[](){
        std::vector<unsigned> off,on,atlas,frame;unsigned w=0,h=0;
        bool a=NativeSkin::CheckboxPixels(16,true,false,false,false,RGB(61,61,61),off);
        bool b=NativeSkin::CheckboxPixels(16,true,true,false,false,RGB(61,61,61),on);
        bool c=NativeSkin::ResourceAtlas(atlas,w,h);
        char line[180];sprintf_s(line,"Native skin check: unchecked=%d checked=%d distinct=%d atlas=%d %ux%u first=%08x center=%08x",a,b,off!=on,c,w,h,off.empty()?0:off.front(),on.empty()?0:on[136]);CspIdleLog(line);
        bool d=NativeSkin::FramePixels(64,48,true,frame);
        sprintf_s(line,"Native skin frame: result=%d first=%08x center=%08x",d,frame.empty()?0:frame.front(),frame.empty()?0:frame[32+24*64]);CspIdleLog(line);
        NativeSkin::Surface solid(2,2);solid.Fill(NativeSkin::FromRGB(RGB(204,68,17)));std::vector<unsigned> sample;bool e=solid.Pixels(sample)&&sample[0]==0xffcc4411u;
        sprintf_s(line,"Native skin pixel format: valid=%d sample=%08x",e,sample.empty()?0:sample[0]);CspIdleLog(line);
        nativeSkinReady=a&&b&&off!=on&&c&&d&&e;
    };
    __try {run();}__except(EXCEPTION_EXECUTE_HANDLER){char line[100];sprintf_s(line,"Native skin check failed with exception %08lx; original UI retained.",GetExceptionCode());CspIdleLog(line);}
    ScheduleBrushOptimizeStartupSync();
}
enum {
    ENABLE_ID=100,FORMAT_ID,PREVIEW_ID,ERROR_ID,DEFAULT_ID,WORKTIME_ERROR_ID,SIDEBAR_ID,
    STATIC_FILTER1_ID=120,STATIC_FILTER2_ID=121,STATIC_TOOLS_TIP_ID=122,
    STATIC_SEP_LABEL_ID=123,STATIC_WT_FORMAT_LABEL_ID=124,STATIC_WT_HELP_ID=125,
    STATIC_FLIP_HOLD_LABEL_ID=126,ID_FLIP_HOLD_INTERVAL=127,STATIC_FLIP_HOLD_UNIT_ID=128,
    STATIC_FILTER3_ID=129,STATIC_FILTER4_ID=130,STATIC_FILTER5_ID=131,STATIC_FILTER6_ID=132,
    ID_UI_LANG_LABEL=133,ID_UI_LANG_COMBO=134,
    FEATURE_FIRST=200,
    ID_LL_ENABLE=300,ID_LL_SLOT_EDITOR=301,ID_LL_SELECTED_TEXT=302,
    ID_LL_MOVE_LEFT=303,ID_LL_MOVE_RIGHT=304,ID_LL_MOVE_UP=305,ID_LL_MOVE_DOWN=306,
    ID_LL_SEP_FIRST=310, // 310..314
    ID_LL_HIDE_OPACITY100=320,ID_LL_HIDE_NORMAL_BLEND=321,
    ID_LL_PREVIEW=322,ID_LL_STATUS=323,ID_LL_RESET=324,
    ID_HIST_SKIP_ROTATE_FLIP=340,ID_HIST_TIP=341,ID_HIST_STATUS=342,
    ID_BRUSH_MASTER=359,
    ID_BRUSH_CATCHUP=360,ID_BRUSH_CATCHUP_GUIDE=361,ID_BRUSH_TIP_CURSOR=362,
    ID_BRUSH_OWNED_CPU=363,ID_BRUSH_DRAWING_OPT=364,ID_BRUSH_REGION_TAIL=365,
    ID_BRUSH_HOVER_DEDUP=366,ID_BRUSH_PACING=367,ID_BRUSH_DRAG_OPT=368,
    ID_BRUSH_PREVIEW_QUEUE=369,ID_BRUSH_TIP=370,ID_BRUSH_STATUS=371,ID_BRUSH_VRAM_MIPMAP=372,ID_BRUSH_VRAM_MIPMAP_MODE=373,
    ID_BRUSH_TIP_COLOR=374,ID_BRUSH_PREDICTIVE=375,ID_BRUSH_NATURAL_MEDIA=376,ID_BRUSH_NATURAL_MEDIA_MODE=377,ID_BRUSH_GPU_VRAM=378,
    ID_HUD_ENABLE=380,ID_HUD_RESET=381,
    ID_HUD_ITEM_FIRST=390, // 390..400 (11 configurable high-frequency items)
    ID_HUD_ANCHOR_GRID=410,ID_HUD_ANCHOR_LABEL=411,
    ID_HUD_OFFSET_X_LABEL=412,ID_HUD_OFFSET_X_EDIT=413,ID_HUD_OFFSET_X_UNIT=414,
    ID_HUD_OFFSET_Y_LABEL=415,ID_HUD_OFFSET_Y_EDIT=416,ID_HUD_OFFSET_Y_UNIT=417,
    ID_HUD_OFFSET_HINT=418,ID_HUD_TIP=419,ID_HUD_STATUS=420,
    ID_HUD_MOD_LABEL=421,ID_HUD_MOD_CTRL=422,ID_HUD_MOD_ALT=423,ID_HUD_MOD_SHIFT=424,ID_HUD_MOD_HINT=425
};
// Control IDs and persisted feature bits are independent of the visual order.
// Keep the original IDs and native group layout intact on the Global Switches page.
struct FunctionControl {uint32_t bit;int id;const wchar_t* label;int y;int x=38,width=408;const wchar_t* labelEn=nullptr;};
struct FunctionGroup {const wchar_t* title;int y,height;const wchar_t* titleEn=nullptr;};
static constexpr uint32_t kTonalSmoothUnifiedMask=
    CspFeatures::HSV|CspFeatures::ColorBalance|CspFeatures::ToneCurve|TonalSmoothModule::Feature;
static constexpr FunctionControl cspFunctionControls[]={
    {kTonalSmoothUnifiedMask,FEATURE_FIRST,L"色调调整流畅化",29,38,212,L"Smooth Tonal Adjust"},
    {CspFeatures::SmoothTransform,FEATURE_FIRST+6,L"流畅变形",29,260,186,L"Smooth Transform"},
    {ScrollbarHideModule::Feature,FEATURE_FIRST+10,L"隐藏面板滚动条",50,38,212,L"Hide Panel Scrollbars"},
    {BlendModePreviewModule::Feature,FEATURE_FIRST+12,L"混合模式悬停预览",50,260,186,L"Blend Hover Preview"},
    {CspFeatures::ApplyEffects,FEATURE_FIRST+4,L"应用后期组",96,38,408,L"Apply Effects Group"},
    {CspFeatures::TimeLapse,FEATURE_FIRST+3,L"延时摄影导出优化",142,38,212,L"Timelapse Export+"},
    {VhsvModule::Feature,FEATURE_FIRST+7,L"V-HSV色彩空间",142,260,186,L"V-HSV Color Space"},
    {MixPaletteModule::Feature,FEATURE_FIRST+11,L"混色操作统一",163,38,212,L"Unified Mix Palette"},
    {SearchBoxPopupModule::Feature,FEATURE_FIRST+14,L"窄搜索框浮窗展开",163,260,186,L"Search Box Popup"},
    {CanvasFlipModule::Feature,FEATURE_FIRST+9,L"智能翻转",184,38,88,L"Smart Flip"},
    {NavigatorPreviewModule::Feature,FEATURE_FIRST+13,L"导航器增强",205,38,212,L"Navigator Plus"},
    {ColorMixModule::Feature,FEATURE_FIRST+15,L"混合模式增强",205,260,186,L"Enhanced Blending"}
};
static constexpr FunctionGroup cspFunctionGroups[]={
    {L"视觉优化",10,63,L"Visual"},
    {L"自动动作",77,42,L"Auto Actions"},
    {L"更好的...",123,105,L"Workflow..."},
    {L"性能优化",232,42,L"Performance"}
};
static inline const wchar_t* FunctionControlLabel(const FunctionControl& c) noexcept {
    return (UiEn()&&c.labelEn)?c.labelEn:c.label;
}
static inline const wchar_t* FunctionGroupTitle(const FunctionGroup& g) noexcept {
    return (UiEn()&&g.titleEn)?g.titleEn:g.title;
}
struct FunctionLayout {
    const FunctionControl* controls;size_t count;
    const FunctionGroup* groups;size_t groupCount;
    int windowHeight,bodyHeight,rowHeight,filterY,tipGroupY,tipGroupH,tipY,tipH,errorY;
};
static FunctionLayout GetFunctionLayout(){
    return {cspFunctionControls,_countof(cspFunctionControls),cspFunctionGroups,_countof(cspFunctionGroups),
            484,450,21,251,279,132,299,108,416};
}
struct SidebarTabEntry {
    SettingsPage page;
    const wchar_t* label;
    const wchar_t* labelEn;
};
// Temporarily hide the 历史记录 tab in the left sidebar while preserving HistoryModule & Page 3 code intact.
static constexpr SidebarTabEntry kVisibleSidebarTabs[]={
    {SettingsPage::Tools,        L"全局开关",          L"Global Switches"},
    {SettingsPage::LayerLabel,   L"图层描述排列",      L"Layer Labels"},
    {SettingsPage::WorkTime,     L"工作时间格式",      L"Work Time"},
    {SettingsPage::BrushOptimize,L"笔刷优化",L"Brush Optimization"},
    {SettingsPage::BrushSizeHud, L"画笔浮窗",          L"Brush Quick HUD"},
};
static constexpr int kVisibleSidebarTabCount=static_cast<int>(_countof(kVisibleSidebarTabs));
static inline const wchar_t* SidebarTabLabel(int idx) noexcept {
    if(idx<0||idx>=kVisibleSidebarTabCount)return L"";
    return UiEn()?kVisibleSidebarTabs[idx].labelEn:kVisibleSidebarTabs[idx].label;
}
static constexpr int SidebarIndexForPage(SettingsPage page) noexcept {
    for(int i=0;i<kVisibleSidebarTabCount;++i){
        if(kVisibleSidebarTabs[i].page==page)return i;
    }
    return -1;
}
static constexpr SettingsPage PageForSidebarIndex(int idx) noexcept {
    return (idx>=0&&idx<kVisibleSidebarTabCount)?kVisibleSidebarTabs[idx].page:SettingsPage::Tools;
}
struct UnifiedDialogMetrics {
    int sidebarX,sidebarY,sidebarW;
    int pageBodyX,pageBodyY,pageBodyW,pageBodyH;
    int pageOffsetX;
    int actionX,actionW;
    int closeX;
    int windowW,windowH;
    int pageCount;
};
static constexpr UnifiedDialogMetrics GetUnifiedDialogMetrics(){
    // Left category sidebar (CSP Preferences style) + unchanged 464px right page body + 80px action column.
    return {10,10,136, 154,10,464,490, 144, 632,80, 696, 724,534, kVisibleSidebarTabCount};
}
static constexpr const wchar_t* kSidebarLabels[kVisibleSidebarTabCount]={
    kVisibleSidebarTabs[0].label,
    kVisibleSidebarTabs[1].label,
    kVisibleSidebarTabs[2].label,
    kVisibleSidebarTabs[3].label,
    kVisibleSidebarTabs[4].label,
};

// Shared page-body geometry that works both inside CSP 5.1.5's real native 0xbe0001
// Preferences dialog (over 0xbe0004) and inside the standalone Win32 fallback dialog.
struct PageBodyMetrics {
    int originX=0,originY=0;
    int bodyW=464,bodyH=490;
    int groupX=14,groupW=436;
    int innerX=28,innerW=408;
    int col1W=212,col2X=250,col2W=186;
    int yShift=0;
    int llPreviewGroupY=316,llPreviewH=114,llPreviewGroupH=142,llStatusY=464;
};
static PageBodyMetrics ComputePageBodyMetrics(int bodyW,int bodyH,int originX,int originY,bool nativeHosted){
    PageBodyMetrics pm{};
    pm.originX=originX;
    pm.originY=originY;
    pm.bodyW=(std::max)(420,bodyW);
    pm.bodyH=(std::max)(430,bodyH);
    if(!nativeHosted){
        pm.groupX=14;pm.groupW=436;
        pm.innerX=28;pm.innerW=408;
        pm.col1W=212;pm.col2X=250;pm.col2W=186;
        pm.yShift=0;
    }else{
        const int padX=(pm.bodyW>=460)?12:6;
        pm.groupX=padX;
        pm.groupW=(std::max)(408,pm.bodyW-2*padX);
        pm.innerX=pm.groupX+14;
        pm.innerW=pm.groupW-28;
        const int extraW=(std::max)(0,pm.innerW-408);
        pm.col1W=212+extraW/2;
        pm.col2X=pm.innerX+pm.col1W+10;
        pm.col2W=pm.innerX+pm.innerW-pm.col2X;
        pm.yShift=-8;
    }
    pm.llPreviewGroupY=nativeHosted?306:316;
    pm.llPreviewH=std::clamp(pm.bodyH-(pm.llPreviewGroupY+52),78,114);
    pm.llPreviewGroupH=pm.llPreviewH+26;
    pm.llStatusY=pm.llPreviewGroupY+pm.llPreviewGroupH+4;
    return pm;
}

static POINT PlaceCspFunctionDialog(POINT centered,LONG width,LONG height,const RECT& work){
    if(IsRectEmpty(&work))return centered;
    // Normally keep the whole dialog on the owner's monitor. On an unusually
    // small work area, keep its caption and right-hand action buttons reachable.
    centered.x=width<=work.right-work.left?(std::max)(work.left,(std::min)(centered.x,work.right-width)):work.right-width;
    centered.y=height<=work.bottom-work.top?(std::max)(work.top,(std::min)(centered.y,work.bottom-height)):work.top;
    return centered;
}
static uint32_t ReadFunctionSelection(HWND h,const FunctionLayout& layout){
    uint32_t requested=0;
    for(size_t i=0;i<layout.count;++i)if(IsDlgButtonChecked(h,layout.controls[i].id)==BST_CHECKED)requested|=layout.controls[i].bit;
    return requested;
}
static void ApplyFunctionControlState(HWND h,HWND item,const FunctionControl& feature,const CspFeatures::State& state){
    CheckDlgButton(h,feature.id,(state.enabled&feature.bit)?BST_CHECKED:BST_UNCHECKED);
    EnableWindow(item,(state.available&feature.bit)!=0);
}
static constexpr uint32_t kCompanionFunctionMask=
    VhsvModule::Feature|CanvasFlipModule::Feature|ScrollbarHideModule::Feature|MixPaletteModule::Feature|BlendModePreviewModule::Feature|NavigatorPreviewModule::Feature|SearchBoxPopupModule::Feature|ColorMixModule::Feature|TonalSmoothModule::Feature;
static std::atomic<uint64_t>& companionSmoothFiltersMask=CspPlusInternal::SmoothFiltersMaskAtom();
static bool ReadCoreFunctionSettings(CspFeatures::State& state){
    CspPlus::FeatureState coreState{};
    if(!CspPlus::CspPlusModules::GetCoreFeatureState(&coreState))return false;
    state.size=coreState.size;
    state.available=coreState.available;
    state.enabled=coreState.enabled;
    state.filters=coreState.filters;
    return coreState.available!=0u;
}
static bool ReadFunctionSettings(CspFeatures::State& state,bool* coreLoadedOut=nullptr){
    state=CspFeatures::State{};
    const bool coreOk=ReadCoreFunctionSettings(state);
    if(coreLoadedOut)*coreLoadedOut=coreOk;
    state.filters|=static_cast<uint32_t>(CspPlus::CspPlusModules::GetLoadedSmoothFiltersMask()&0xFFFFFFFFULL);
    if(VhsvModule::Available())state.available|=VhsvModule::Feature;
    if(VhsvModule::Requested())state.enabled|=VhsvModule::Feature;
    if(CanvasFlipModule::Available())state.available|=CanvasFlipModule::Feature;
    if(CanvasFlipModule::Requested())state.enabled|=CanvasFlipModule::Feature;
    if(ScrollbarHideModule::Available())state.available|=ScrollbarHideModule::Feature;
    if(ScrollbarHideModule::Requested())state.enabled|=ScrollbarHideModule::Feature;
    if(MixPaletteModule::Available())state.available|=MixPaletteModule::Feature;
    if(MixPaletteModule::Requested())state.enabled|=MixPaletteModule::Feature;
    if(BlendModePreviewModule::Available())state.available|=BlendModePreviewModule::Feature;
    if(BlendModePreviewModule::Requested())state.enabled|=BlendModePreviewModule::Feature;
    if(NavigatorPreviewModule::Available())state.available|=NavigatorPreviewModule::Feature;
    if(NavigatorPreviewModule::Requested())state.enabled|=NavigatorPreviewModule::Feature;
    if(SearchBoxPopupModule::Available())state.available|=SearchBoxPopupModule::Feature;
    if(SearchBoxPopupModule::Requested())state.enabled|=SearchBoxPopupModule::Feature;
    if(ColorMixModule::Available())state.available|=ColorMixModule::Feature;
    if(ColorMixModule::Requested())state.enabled|=ColorMixModule::Feature;
    if(TonalSmoothModule::Available())state.available|=TonalSmoothModule::Feature;
    if(TonalSmoothModule::Requested())state.enabled|=TonalSmoothModule::Feature;
    return coreOk||(state.available!=0);
}
static bool SaveConfig(const std::function<bool(const wchar_t*)>& writeSettings);
static bool SaveFunctionSettings(uint32_t enabled,bool coreLoaded=true){
    CspFeatures::State previous{};
    bool liveCoreOk=false;
    ReadFunctionSettings(previous,&liveCoreOk);
    const bool saveCoreActive=coreLoaded&&liveCoreOk;
    const uint32_t coreMask=CspFeatures::All&~CspFeatures::SmoothBrush;
    // SmoothBrush is now managed on the dedicated Brush Optimization tab; preserve
    // its existing core bit untouched when saving Page 0 switches.
    const uint32_t coreEnabled=(enabled&coreMask)|(previous.enabled&CspFeatures::SmoothBrush);
    const bool coreChanged=saveCoreActive&&((coreEnabled&coreMask)!=(previous.enabled&coreMask));

    bool(*saveCore)(uint32_t) noexcept=nullptr;
    if(coreChanged){
        saveCore=&CspPlus::CspPlusModules::SaveCoreFeatureSelection;
    }

    const bool vhsvAvailable=VhsvModule::Available();
    const bool desired=(enabled&VhsvModule::Feature)!=0;
    const bool wasRequested=VhsvModule::Requested();
    const bool wasActive=VhsvModule::Active();
    const bool priorVhsv=wasActive||wasRequested;
    const bool flipAvailable=CanvasFlipModule::Available();
    const bool desiredFlip=(enabled&CanvasFlipModule::Feature)!=0;
    const bool wasFlipRequested=CanvasFlipModule::Requested();
    const bool priorFlip=CanvasFlipModule::Active()||wasFlipRequested;
    const bool scrollHideAvailable=ScrollbarHideModule::Available();
    const bool desiredScrollHide=(enabled&ScrollbarHideModule::Feature)!=0;
    const bool wasScrollHideRequested=ScrollbarHideModule::Requested();
    const bool priorScrollHide=ScrollbarHideModule::Active()||wasScrollHideRequested;
    const bool mixPaletteAvailable=MixPaletteModule::Available();
    const bool desiredMixPalette=(enabled&MixPaletteModule::Feature)!=0;
    const bool wasMixPaletteRequested=MixPaletteModule::Requested();
    const bool priorMixPalette=MixPaletteModule::Active()||wasMixPaletteRequested;
    const bool blendPreviewAvailable=BlendModePreviewModule::Available();
    const bool desiredBlendPreview=(enabled&BlendModePreviewModule::Feature)!=0;
    const bool wasBlendPreviewRequested=BlendModePreviewModule::Requested();
    const bool priorBlendPreview=BlendModePreviewModule::Active()||wasBlendPreviewRequested;
    const bool navPreviewAvailable=NavigatorPreviewModule::Available();
    const bool desiredNavPreview=(enabled&NavigatorPreviewModule::Feature)!=0;
    const bool wasNavPreviewRequested=NavigatorPreviewModule::Requested();
    const bool priorNavPreview=NavigatorPreviewModule::Active()||wasNavPreviewRequested;
    const bool searchPopupAvailable=SearchBoxPopupModule::Available();
    const bool desiredSearchPopup=(enabled&SearchBoxPopupModule::Feature)!=0;
    const bool wasSearchPopupRequested=SearchBoxPopupModule::Requested();
    const bool priorSearchPopup=SearchBoxPopupModule::Active()||wasSearchPopupRequested;
    const bool colorMixAvailable=ColorMixModule::Available();
    const bool desiredColorMix=(enabled&ColorMixModule::Feature)!=0;
    const bool wasColorMixRequested=ColorMixModule::Requested();
    const bool priorColorMix=ColorMixModule::Active()||wasColorMixRequested;
    const bool tonalSmoothAvailable=TonalSmoothModule::Available();
    const bool desiredTonalSmooth=(enabled&TonalSmoothModule::Feature)!=0;
    const bool wasTonalSmoothRequested=TonalSmoothModule::Requested();
    const bool priorTonalSmooth=TonalSmoothModule::Active()||wasTonalSmoothRequested;

    const bool anyCompanionChanged=
        (vhsvAvailable&&desired!=wasRequested)||
        (flipAvailable&&desiredFlip!=wasFlipRequested)||
        (scrollHideAvailable&&desiredScrollHide!=wasScrollHideRequested)||
        (mixPaletteAvailable&&desiredMixPalette!=wasMixPaletteRequested)||
        (blendPreviewAvailable&&desiredBlendPreview!=wasBlendPreviewRequested)||
        (navPreviewAvailable&&desiredNavPreview!=wasNavPreviewRequested)||
        (searchPopupAvailable&&desiredSearchPopup!=wasSearchPopupRequested)||
        (colorMixAvailable&&desiredColorMix!=wasColorMixRequested)||
        (tonalSmoothAvailable&&desiredTonalSmooth!=wasTonalSmoothRequested);
    if(!coreChanged&&!anyCompanionChanged)return true;

    auto rollbackAll=[&](){
        if(tonalSmoothAvailable){TonalSmoothModule::SetEnabled(priorTonalSmooth);TonalSmoothModule::CommitPreference(wasTonalSmoothRequested);}
        if(colorMixAvailable){ColorMixModule::SetEnabled(priorColorMix);ColorMixModule::CommitPreference(wasColorMixRequested);}
        if(searchPopupAvailable){SearchBoxPopupModule::SetEnabled(priorSearchPopup);SearchBoxPopupModule::CommitPreference(wasSearchPopupRequested);}
        if(navPreviewAvailable){NavigatorPreviewModule::SetEnabled(priorNavPreview);NavigatorPreviewModule::CommitPreference(wasNavPreviewRequested);}
        if(blendPreviewAvailable){BlendModePreviewModule::SetEnabled(priorBlendPreview);BlendModePreviewModule::CommitPreference(wasBlendPreviewRequested);}
        if(mixPaletteAvailable){MixPaletteModule::SetEnabled(priorMixPalette);MixPaletteModule::CommitPreference(wasMixPaletteRequested);}
        if(scrollHideAvailable){ScrollbarHideModule::SetEnabled(priorScrollHide);ScrollbarHideModule::CommitPreference(wasScrollHideRequested);}
        if(flipAvailable){CanvasFlipModule::SetEnabled(priorFlip);CanvasFlipModule::CommitPreference(wasFlipRequested);}
        if(vhsvAvailable){
            if(!VhsvModule::SetEnabled(priorVhsv))CspIdleLog("ERROR: V-HSV rollback failed after toggle failure.");
            VhsvModule::CommitPreference(wasRequested);
        }
    };

    if(vhsvAvailable&&!VhsvModule::SetEnabled(desired))return false;
    if(flipAvailable&&!CanvasFlipModule::SetEnabled(desiredFlip)){rollbackAll();return false;}
    if(scrollHideAvailable&&!ScrollbarHideModule::SetEnabled(desiredScrollHide)){rollbackAll();return false;}
    if(mixPaletteAvailable&&!MixPaletteModule::SetEnabled(desiredMixPalette)){rollbackAll();return false;}
    if(blendPreviewAvailable&&!BlendModePreviewModule::SetEnabled(desiredBlendPreview)){rollbackAll();return false;}
    if(navPreviewAvailable&&!NavigatorPreviewModule::SetEnabled(desiredNavPreview)){rollbackAll();return false;}
    if(searchPopupAvailable&&!SearchBoxPopupModule::SetEnabled(desiredSearchPopup)){rollbackAll();return false;}
    if(colorMixAvailable&&!ColorMixModule::SetEnabled(desiredColorMix)){rollbackAll();return false;}
    if(tonalSmoothAvailable&&!TonalSmoothModule::SetEnabled(desiredTonalSmooth)){rollbackAll();return false;}
    if(coreChanged&&!saveCore(coreEnabled)){rollbackAll();return false;}
    // Only write INI entries for modules that are actually available on this host;
    // unavailable modules MUST keep their existing INI preferences untouched.
    if(anyCompanionChanged&&!SaveConfig([&](const wchar_t* path){
        bool ok=!vhsvAvailable||WritePrivateProfileStringW(L"VHSV",L"Enabled",desired?L"1":L"0",path)!=FALSE;
        if(ok&&flipAvailable)ok=WritePrivateProfileStringW(L"CanvasFlip",L"Enabled",desiredFlip?L"1":L"0",path)!=FALSE;
        if(ok&&scrollHideAvailable)ok=WritePrivateProfileStringW(L"ScrollbarHide",L"Enabled",desiredScrollHide?L"1":L"0",path)!=FALSE;
        if(ok&&mixPaletteAvailable)ok=WritePrivateProfileStringW(L"MixPalette",L"Enabled",desiredMixPalette?L"1":L"0",path)!=FALSE;
        if(ok&&blendPreviewAvailable)ok=WritePrivateProfileStringW(L"BlendModePreview",L"Enabled",desiredBlendPreview?L"1":L"0",path)!=FALSE;
        if(ok&&navPreviewAvailable)ok=WritePrivateProfileStringW(L"NavigatorPreview",L"Enabled",desiredNavPreview?L"1":L"0",path)!=FALSE;
        if(ok&&searchPopupAvailable)ok=WritePrivateProfileStringW(L"SearchBoxPopup",L"Enabled",desiredSearchPopup?L"1":L"0",path)!=FALSE;
        if(ok&&colorMixAvailable)ok=WritePrivateProfileStringW(L"ColorMix",L"Enabled",desiredColorMix?L"1":L"0",path)!=FALSE;
        if(ok&&tonalSmoothAvailable)ok=WritePrivateProfileStringW(L"TonalSmooth",L"Enabled",desiredTonalSmooth?L"1":L"0",path)!=FALSE;
        return ok;
    })){
        const bool coreRestored=!coreChanged||saveCore(previous.enabled&CspFeatures::All);
        rollbackAll();
        if(!coreRestored)CspIdleLog("ERROR: Settings rollback incomplete after INI save failure.");
        return false;
    }
    if(vhsvAvailable)VhsvModule::CommitPreference(desired);
    if(flipAvailable)CanvasFlipModule::CommitPreference(desiredFlip);
    if(scrollHideAvailable)ScrollbarHideModule::CommitPreference(desiredScrollHide);
    if(mixPaletteAvailable)MixPaletteModule::CommitPreference(desiredMixPalette);
    if(blendPreviewAvailable)BlendModePreviewModule::CommitPreference(desiredBlendPreview);
    if(navPreviewAvailable)NavigatorPreviewModule::CommitPreference(desiredNavPreview);
    if(searchPopupAvailable)SearchBoxPopupModule::CommitPreference(desiredSearchPopup);
    if(colorMixAvailable)ColorMixModule::CommitPreference(desiredColorMix);
    if(tonalSmoothAvailable)TonalSmoothModule::CommitPreference(desiredTonalSmooth);
    return true;
}
WorkTimeStyle GetWorkTimeStyle(){AcquireSRWLockShared(&settingsLock);auto copy=settings;ReleaseSRWLockShared(&settingsLock);return copy;}
void PublishWorkTime(int64_t ms){InterlockedExchange64(&latestWorkTime,ms);}
static std::wstring EncodeDurationPatternForIni(const std::wstring& pattern){
    const bool needsEscape=pattern.find(L'"')!=std::wstring::npos||
        (!pattern.empty()&&(pattern.front()==L'\''||pattern.back()==L'\''));
    if(!needsEscape)return L"\""+pattern+L"\"";
    static constexpr wchar_t hex[]=L"0123456789ABCDEF";
    std::wstring out=L"enc:";
    for(wchar_t c:pattern){
        if(c==L'"'||c==L'\''||c==L'%'||c==L' '){
            out.push_back(L'%');
            out.push_back(hex[(static_cast<unsigned>(c)>>4)&0xf]);
            out.push_back(hex[static_cast<unsigned>(c)&0xf]);
        }else out.push_back(c);
    }
    return out;
}
static bool DecodeDurationPatternFromIni(const std::wstring& stored,std::wstring& out){
    if(stored.compare(0,4,L"enc:")!=0){out=stored;return true;}
    out.clear();
    auto fromHex=[](wchar_t c)->int{
        if(c>=L'0'&&c<=L'9')return c-L'0';
        if(c>=L'A'&&c<=L'F')return 10+(c-L'A');
        if(c>=L'a'&&c<=L'f')return 10+(c-L'a');
        return -1;
    };
    for(size_t i=4;i<stored.size();++i){
        if(stored[i]==L'%'){
            if(i+2>=stored.size())return false;
            int hi=fromHex(stored[i+1]),lo=fromHex(stored[i+2]);
            if(hi<0||lo<0)return false;
            out.push_back(static_cast<wchar_t>((hi<<4)|lo));
            i+=2;
        }else out.push_back(stored[i]);
    }
    return true;
}
static bool WriteStagedConfigToTarget(const std::wstring& sourcePath,const std::wstring& targetPath,const std::function<bool(const wchar_t*)>& writeSettings,DWORD* lastErrorOut){
    if(lastErrorOut)*lastErrorOut=ERROR_SUCCESS;
    auto staged=targetPath+L".cspplus.tmp";
    HANDLE f=CreateFileW(staged.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(f==INVALID_HANDLE_VALUE){if(lastErrorOut)*lastErrorOut=GetLastError();return false;}
    WORD bom=0xfeff;DWORD written=0;bool ok=WriteFile(f,&bom,2,&written,nullptr)&&written==2;CloseHandle(f);
    std::vector<wchar_t> names(16384,L'\0'),section(32768,L'\0');
    DWORD n=GetPrivateProfileSectionNamesW(names.data(),static_cast<DWORD>(names.size()),sourcePath.c_str());if(n>=names.size()-2)ok=false;
    for(const wchar_t* p=names.data();ok&&*p;p+=wcslen(p)+1){
        n=GetPrivateProfileSectionW(p,section.data(),static_cast<DWORD>(section.size()),sourcePath.c_str());
        ok=n<section.size()-2&&WritePrivateProfileSectionW(p,section.data(),staged.c_str());
    }
    ok=ok&&writeSettings(staged.c_str());
    WritePrivateProfileStringW(nullptr,nullptr,nullptr,staged.c_str());
    if(ok){
        if(!MoveFileExW(staged.c_str(),targetPath.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)){
            if(lastErrorOut)*lastErrorOut=GetLastError();
            ok=false;
        }
    }
    if(!ok){DeleteFileW(staged.c_str());return false;}
    WritePrivateProfileStringW(nullptr,nullptr,nullptr,targetPath.c_str());
    return true;
}
static std::wstring FallbackLocalAppDataConfigPath(){
    std::vector<wchar_t> localApp(32768,L'\0');
    DWORD n=GetEnvironmentVariableW(L"LOCALAPPDATA",localApp.data(),static_cast<DWORD>(localApp.size()));
    if(!n||n>=localApp.size()-64)return {};
    std::wstring dir(localApp.data(),n);
    dir+=L"\\CSPPlus";
    CreateDirectoryW(dir.c_str(),nullptr);
    return dir+L"\\CSPMOD-Idle.ini";
}
// Copy every INI section to a UTF-16 staging file before committing. This retains
// other component settings and preserves Chinese literals on every system locale.
static bool SaveConfig(const std::function<bool(const wchar_t*)>& writeSettings){
    DWORD err=ERROR_SUCCESS;
    if(WriteStagedConfigToTarget(configPath,configPath,writeSettings,&err))return true;
    if(err==ERROR_ACCESS_DENIED||err==ERROR_WRITE_PROTECT){
        auto fallback=FallbackLocalAppDataConfigPath();
        if(!fallback.empty()&&fallback!=configPath&&
           WriteStagedConfigToTarget(configPath,fallback,writeSettings,nullptr)){
            configPath=fallback;
            CspIdleLog("CSP+ install directory is not writable; saved settings to %LOCALAPPDATA%\\CSPPlus\\CSPMOD-Idle.ini.");
            return true;
        }
    }
    CspIdleLog("CSP+ settings save failed; live settings unchanged.");return false;
}
static bool SaveStyle(bool enabled,const std::wstring& pattern){
    if(!SaveConfig([&](const wchar_t* path){
        auto storedPattern=EncodeDurationPatternForIni(pattern);
        return WritePrivateProfileStringW(L"Display",L"CustomFormatEnabled",enabled?L"1":L"0",path)&&
            WritePrivateProfileStringW(L"Display",L"DurationFormat",storedPattern.c_str(),path)&&
            WritePrivateProfileStringW(L"Display",L"ShowSeconds",enabled?L"1":L"0",path);
    }))return false;
    AcquireSRWLockExclusive(&settingsLock);settings.enabled=enabled;settings.pattern=pattern;++settings.generation;ReleaseSRWLockExclusive(&settingsLock);
    CspIdleLog(enabled?"Saved work-time style: custom format enabled.":"Saved work-time style: original CSP format restored.");return true;
}
static bool SaveHistorySettings(const HistoryModule::Settings& next){
    const auto previous=HistoryModule::GetSettings();
    const bool available=HistoryModule::Available();
    if(available&&!HistoryModule::SetSkipCanvasRotateFlip(next.skipCanvasRotateFlip))return false;
    if(!SaveConfig([&](const wchar_t* path){
        return WritePrivateProfileStringW(L"History",L"SkipCanvasRotateFlip",next.skipCanvasRotateFlip?L"1":L"0",path)!=FALSE;
    })){
        if(available){
            HistoryModule::SetSkipCanvasRotateFlip(previous.skipCanvasRotateFlip);
            HistoryModule::CommitPreference(previous.skipCanvasRotateFlip);
        }
        return false;
    }
    HistoryModule::CommitPreference(next.skipCanvasRotateFlip);
    CspIdleLog(next.skipCanvasRotateFlip?"Saved history config: skip canvas rotate/flip enabled.":"Saved history config: skip canvas rotate/flip disabled.");
    return true;
}
bool SaveCanvasFlipPivotMode(CanvasFlipModule::PivotMode mode){
    const auto previous=CanvasFlipModule::GetPivotMode();
    const bool available=CanvasFlipModule::Available();
    if(available&&!CanvasFlipModule::SetPivotMode(mode))return false;
    const bool brushMode=(mode==CanvasFlipModule::PivotMode::BrushCursor);
    const wchar_t* modeStr=(mode==CanvasFlipModule::PivotMode::BrushCursor)?L"1"
                          :(mode==CanvasFlipModule::PivotMode::WindowCenter?L"2":L"0");
    if(!SaveConfig([&](const wchar_t* path){
        return WritePrivateProfileStringW(L"CanvasFlip",L"PivotMode",modeStr,path)!=FALSE&&
            WritePrivateProfileStringW(L"CanvasFlip",L"FlipAroundBrush",brushMode?L"1":L"0",path)!=FALSE;
    })){
        if(available){
            CanvasFlipModule::SetPivotMode(previous);
            CanvasFlipModule::CommitPivotMode(previous);
        }
        return false;
    }
    CanvasFlipModule::CommitPivotMode(mode);
    const char* logMsg=(mode==CanvasFlipModule::PivotMode::BrushCursor)
        ?"Saved canvas-flip pivot mode: brush-tip flip enabled."
        :(mode==CanvasFlipModule::PivotMode::WindowCenter
            ?"Saved canvas-flip pivot mode: native window-center flip enabled."
            :"Saved canvas-flip pivot mode: canvas-center flip enabled.");
    CspIdleLog(logMsg);
    return true;
}
static bool ParseFlipHoldIntervalMs(const wchar_t* text,uint32_t& outMs){
    if(!text)return false;
    const wchar_t* p=text;
    while(*p==L' '||*p==L'\t')++p;
    if(*p<L'0'||*p>L'9')return false;
    uint64_t value=0;
    while(*p>=L'0'&&*p<=L'9'){
        value=value*10+static_cast<uint64_t>(*p-L'0');
        if(value>CanvasFlipModule::kMaxHoldIntervalMs)return false;
        ++p;
    }
    while(*p==L' '||*p==L'\t')++p;
    if(*p!=L'\0')return false;
    outMs=static_cast<uint32_t>(value);
    return true;
}
static bool ParseFlipHoldIntervalSecondsToMs(const wchar_t* text,uint32_t& outMs){
    if(!text)return false;
    const wchar_t* p=text;
    while(*p==L' '||*p==L'\t')++p;
    if(*p==L'\0')return false;
    bool hasIntDigits=false;
    uint64_t intPart=0;
    while(*p>=L'0'&&*p<=L'9'){
        hasIntDigits=true;
        intPart=intPart*10+static_cast<uint64_t>(*p-L'0');
        if(intPart>CanvasFlipModule::kMaxHoldIntervalMs/1000u)return false;
        ++p;
    }
    bool hasFracDigits=false;
    uint64_t fracMs=0;
    uint64_t fracScale=100;
    bool roundUp=false;
    if(*p==L'.'){
        ++p;
        int fracIdx=0;
        while(*p>=L'0'&&*p<=L'9'){
            hasFracDigits=true;
            const uint64_t d=static_cast<uint64_t>(*p-L'0');
            if(fracIdx<3){
                fracMs+=d*fracScale;
                fracScale/=10;
            }else if(fracIdx==3&&d>=5){
                roundUp=true;
            }
            ++fracIdx;
            ++p;
        }
        if(!hasFracDigits)return false; // Reject trailing dot such as "1." or "."
    }
    if(!hasIntDigits&&!hasFracDigits)return false;
    while(*p==L' '||*p==L'\t')++p;
    if(*p!=L'\0')return false;
    const uint64_t totalMs=intPart*1000u+fracMs+(roundUp?1u:0u);
    if(totalMs>CanvasFlipModule::kMaxHoldIntervalMs)return false;
    outMs=static_cast<uint32_t>(totalMs);
    return true;
}
static std::wstring FormatFlipHoldIntervalSeconds(uint32_t intervalMs){
    const uint32_t clamped=(intervalMs>CanvasFlipModule::kMaxHoldIntervalMs)?CanvasFlipModule::kMaxHoldIntervalMs:intervalMs;
    const uint32_t sec=clamped/1000u;
    const uint32_t rem=clamped%1000u;
    wchar_t buf[16]{};
    if(rem==0){
        swprintf_s(buf,L"%u",static_cast<unsigned>(sec));
        return buf;
    }
    swprintf_s(buf,L"%u.%03u",static_cast<unsigned>(sec),static_cast<unsigned>(rem));
    std::wstring s(buf);
    while(!s.empty()&&s.back()==L'0')s.pop_back();
    if(!s.empty()&&s.back()==L'.')s.pop_back();
    return s;
}
static bool SaveCanvasFlipHoldIntervalMs(uint32_t intervalMs){
    if(intervalMs>CanvasFlipModule::kMaxHoldIntervalMs)return false;
    const uint32_t previous=CanvasFlipModule::GetHoldIntervalMs();
    const bool available=CanvasFlipModule::Available();
    if(available&&!CanvasFlipModule::SetHoldIntervalMs(intervalMs))return false;
    wchar_t numBuf[16]{};
    swprintf_s(numBuf,L"%u",static_cast<unsigned>(intervalMs));
    if(!SaveConfig([&](const wchar_t* path){
        return WritePrivateProfileStringW(L"CanvasFlip",L"HoldIntervalMs",numBuf,path)!=FALSE;
    })){
        if(available){
            CanvasFlipModule::SetHoldIntervalMs(previous);
            CanvasFlipModule::CommitHoldIntervalMs(previous);
        }
        return false;
    }
    CanvasFlipModule::CommitHoldIntervalMs(intervalMs);
    char line[96];
    sprintf_s(line,"Saved canvas-flip hold interval: %u ms.",static_cast<unsigned>(intervalMs));
    CspIdleLog(line);
    return true;
}
bool SaveScrollbarHiddenPalettes(const std::wstring& serialized){
    return SaveConfig([&](const wchar_t* path){
        return WritePrivateProfileStringW(L"ScrollbarHide",L"HiddenPalettes",serialized.c_str(),path)!=FALSE;
    });
}
static bool SaveBrushOptimizeSettings(const BrushOptimizeConfig& next,std::wstring* errorOut=nullptr){
    BrushOptimizeConfig previousLive=BrushOptimizeBridge::savedConfig.Effective();
    uint32_t liveFlags=0;
    const bool available=BrushOptimizeBridge::QueryLive(previousLive,nullptr,&liveFlags);
    const BrushOptimizeConfig effectiveNext=next.Effective();
    HWND owner=Owner();
    if(available&&!BrushOptimizeBridge::Apply(owner,effectiveNext)){
        if(errorOut)*errorOut=UiPick(L"笔刷优化未能立即生效（请确认未在进行 45 秒/15 秒诊断记录）。",
                                     L"Brush Optimization could not apply immediately (ensure no diagnostic capture is running).");
        return false;
    }
    wchar_t natBuf[4]{static_cast<wchar_t>(L'0'+(next.naturalMediaMode&3u)),0};
    if(!SaveConfig([&](const wchar_t* path){
        return WritePrivateProfileStringW(L"BrushOptimize",L"Enabled",next.master?L"1":L"0",path)!=FALSE&&
            WritePrivateProfileStringW(L"BrushOptimize",L"Catchup",next.catchup?L"1":L"0",path)!=FALSE&&
            WritePrivateProfileStringW(L"BrushOptimize",L"CatchupShowPath",next.catchupShowPath?L"1":L"0",path)!=FALSE&&
            WritePrivateProfileStringW(L"BrushOptimize",L"TipCursor",next.tipCursor?L"1":L"0",path)!=FALSE&&
            WritePrivateProfileStringW(L"BrushOptimize",L"OwnedCpu",next.ownedCpu?L"1":L"0",path)!=FALSE&&
            WritePrivateProfileStringW(L"BrushOptimize",L"GpuVram",next.gpuVram?L"1":L"0",path)!=FALSE&&
            WritePrivateProfileStringW(L"BrushOptimize",L"VramMipmap",next.vramMipmap>=2u?L"2":(next.vramMipmap==1u?L"1":L"0"),path)!=FALSE&&
            WritePrivateProfileStringW(L"BrushOptimize",L"NaturalMediaMode",natBuf,path)!=FALSE&&
            WritePrivateProfileStringW(L"BrushOptimize",L"PredictiveStroke",next.predictiveStroke?L"1":L"0",path)!=FALSE&&
            WritePrivateProfileStringW(L"BrushOptimize",L"DrawingOpt",next.drawingOpt?L"1":L"0",path)!=FALSE&&
            WritePrivateProfileStringW(L"BrushOptimize",L"RegionTail",next.regionTail?L"1":L"0",path)!=FALSE&&
            WritePrivateProfileStringW(L"BrushOptimize",L"HoverDedup",next.hoverDedup?L"1":L"0",path)!=FALSE&&
            WritePrivateProfileStringW(L"BrushOptimize",L"Pacing",next.pacing?L"1":L"0",path)!=FALSE&&
            WritePrivateProfileStringW(L"BrushOptimize",L"DragOpt",next.dragOpt?L"1":L"0",path)!=FALSE&&
            WritePrivateProfileStringW(L"BrushOptimize",L"PreviewQueue",next.previewQueue?L"1":L"0",path)!=FALSE;
    })){
        if(available){
            if(!BrushOptimizeBridge::Apply(owner,previousLive))CspIdleLog("ERROR: BrushOptimize rollback failed after INI save failure.");
        }
        if(errorOut)*errorOut=UiPick(L"无法保存笔刷优化配置，请检查安装目录的写入权限。",
                                     L"Failed to save Brush Optimization settings. Please check config write permissions.");
        return false;
    }
    // Modern CSP_BrushLab.dll (flags & 0x3000) hot-applies Natural Media & Predictive Cap via ABI
    // and persists brushlab_settings.ini; remove legacy sentinel files so they never override INI.
    if(available&&(liveFlags&0x3000u)==0x3000u){
        ExperimentalSentinelBridge::Save(ExperimentalSentinelConfig{},nullptr);
    }
    BrushOptimizeBridge::Commit(next);
    CspIdleLog(next.master?"Saved BrushOptimize config (master=ON).":"Saved BrushOptimize config (master=OFF).");
    return true;
}
namespace ExperimentalSentinelBridge {
static std::wstring dirOverride;
static std::wstring ResolveDir(){
    if(!dirOverride.empty())return dirOverride;
    wchar_t base[MAX_PATH]{};
    const DWORD len=GetEnvironmentVariableW(L"LOCALAPPDATA",base,_countof(base));
    if(len==0||len>=_countof(base))return {};
    std::wstring dir(base,len);
    while(!dir.empty()&&(dir.back()==L'\\'||dir.back()==L'/'))dir.pop_back();
    if(dir.empty())return {};
    dir+=L"\\CSPPlus";
    return dir;
}
static bool EnsureDirExists(const std::wstring& dir){
    if(dir.empty())return false;
    const DWORD attr=GetFileAttributesW(dir.c_str());
    if(attr!=INVALID_FILE_ATTRIBUTES)return (attr&FILE_ATTRIBUTE_DIRECTORY)!=0;
    size_t pos=0;
    if(dir.size()>=2&&dir[1]==L':')pos=2;
    while(pos<dir.size()){
        while(pos<dir.size()&&(dir[pos]==L'\\'||dir[pos]==L'/'))++pos;
        const size_t next=dir.find_first_of(L"\\/",pos);
        const std::wstring sub=(next==std::wstring::npos)?dir:dir.substr(0,next);
        if(!sub.empty()){
            const DWORD sa=GetFileAttributesW(sub.c_str());
            if(sa==INVALID_FILE_ATTRIBUTES){
                if(!CreateDirectoryW(sub.c_str(),nullptr)&&GetLastError()!=ERROR_ALREADY_EXISTS)return false;
            }else if((sa&FILE_ATTRIBUTE_DIRECTORY)==0){
                return false;
            }
        }
        if(next==std::wstring::npos)break;
        pos=next+1;
    }
    const DWORD finalAttr=GetFileAttributesW(dir.c_str());
    return finalAttr!=INVALID_FILE_ATTRIBUTES&&(finalAttr&FILE_ATTRIBUTE_DIRECTORY)!=0;
}
static bool FileExistsNonDir(const std::wstring& path){
    const DWORD attr=GetFileAttributesW(path.c_str());
    return attr!=INVALID_FILE_ATTRIBUTES&&(attr&FILE_ATTRIBUTE_DIRECTORY)==0;
}
static uint8_t ParseNaturalMediaFile(const std::wstring& path){
    if(!FileExistsNonDir(path))return 0u;
    HANDLE hf=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
        nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(hf==INVALID_HANDLE_VALUE)return 3u;
    char buf[8]{};
    DWORD read=0;
    const BOOL ok=ReadFile(hf,buf,7,&read,nullptr);
    CloseHandle(hf);
    if(ok&&read>0){
        for(DWORD i=0;i<read;++i){
            if(buf[i]=='3')return 3u;
            if(buf[i]=='2')return 2u;
            if(buf[i]=='1')return 1u;
            if(buf[i]=='0')return 0u;
        }
    }
    return 3u;
}
static ExperimentalSentinelConfig Read(){
    ExperimentalSentinelConfig out{};
    const std::wstring dir=ResolveDir();
    if(dir.empty())return out;
    out.predictiveStroke=FileExistsNonDir(dir+L"\\ENABLE_PREDICTIVE_STROKE");
    out.naturalMediaMode=ParseNaturalMediaFile(dir+L"\\ENABLE_NATURAL_MEDIA");
    return out;
}
static bool WriteFileBytes(const std::wstring& path,const char* data,DWORD len){
    HANDLE hf=CreateFileW(path.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(hf==INVALID_HANDLE_VALUE)return false;
    bool ok=true;
    if(len>0){
        DWORD written=0;
        ok=WriteFile(hf,data,len,&written,nullptr)!=FALSE&&written==len;
    }
    CloseHandle(hf);
    return ok;
}
static bool RemoveFileIfPresent(const std::wstring& path){
    if(DeleteFileW(path.c_str())!=FALSE)return true;
    const DWORD err=GetLastError();
    return err==ERROR_FILE_NOT_FOUND||err==ERROR_PATH_NOT_FOUND;
}
static bool Save(const ExperimentalSentinelConfig& next,std::wstring* errorOut=nullptr){
    const std::wstring dir=ResolveDir();
    if(dir.empty()){
        if(errorOut)*errorOut=UiPick(L"无法定位 %LOCALAPPDATA%\\CSPPlus 目录，请检查环境变量设置。",
                                     L"Cannot locate %LOCALAPPDATA%\\CSPPlus. Please check environment variables.");
        return false;
    }
    const uint8_t mode=(next.naturalMediaMode<=3u)?next.naturalMediaMode:3u;
    if((next.predictiveStroke||mode!=0u)&&!EnsureDirExists(dir)){
        if(errorOut)*errorOut=UiPick(L"无法创建 %LOCALAPPDATA%\\CSPPlus 目录，请检查写入权限。",
                                     L"Cannot create %LOCALAPPDATA%\\CSPPlus. Please check write permissions.");
        return false;
    }
    const std::wstring predPath=dir+L"\\ENABLE_PREDICTIVE_STROKE";
    const std::wstring natPath=dir+L"\\ENABLE_NATURAL_MEDIA";
    const bool prevPred=FileExistsNonDir(predPath);
    const bool predOk=next.predictiveStroke?WriteFileBytes(predPath,"",0):RemoveFileIfPresent(predPath);
    if(!predOk){
        if(errorOut)*errorOut=UiPick(L"无法写入 ENABLE_PREDICTIVE_STROKE 标记文件，请检查目录权限。",
                                     L"Failed to write ENABLE_PREDICTIVE_STROKE marker file. Check folder permissions.");
        return false;
    }
    bool natOk=false;
    if(mode!=0u){
        const char ch=static_cast<char>('0'+mode);
        natOk=WriteFileBytes(natPath,&ch,1);
    }else{
        natOk=RemoveFileIfPresent(natPath);
    }
    if(!natOk){
        if(prevPred)WriteFileBytes(predPath,"",0);
        else RemoveFileIfPresent(predPath);
        if(errorOut)*errorOut=UiPick(L"无法写入 ENABLE_NATURAL_MEDIA 标记文件，请检查目录权限。",
                                     L"Failed to write ENABLE_NATURAL_MEDIA marker file. Check folder permissions.");
        return false;
    }
    char line[128];
    sprintf_s(line,"Saved Channel A experimental sentinels (predictive=%d, naturalMedia=%u).",
        next.predictiveStroke?1:0,static_cast<unsigned>(mode));
    CspIdleLog(line);
    return true;
}
}
static int NaturalMediaModeToComboIndex(uint8_t mode){
    if(mode==1u)return 1;
    if(mode==2u)return 2;
    return 0;
}
static uint8_t ComboIndexToNaturalMediaMode(LRESULT idx){
    if(idx==1)return 1u;
    if(idx==2)return 2u;
    return 3u;
}
static bool SaveBrushSizeHudSettings(const BrushSizeHudMath::Config& rawNext){
    const auto next=BrushSizeHudMath::SanitizeConfig(rawNext);
    const auto previous=BrushSizeHudModule::GetConfig();
    const bool available=BrushSizeHudModule::Available();
    if(available&&!BrushSizeHudModule::SetConfig(next,false))return false;
    wchar_t maskBuf[32]{},anchorBuf[32]{},oxBuf[32]{},oyBuf[32]{},modsBuf[32]{};
    swprintf_s(maskBuf,L"%u",static_cast<unsigned>(next.itemMask));
    swprintf_s(anchorBuf,L"%u",static_cast<unsigned>(next.anchor));
    swprintf_s(oxBuf,L"%d",next.offsetX);
    swprintf_s(oyBuf,L"%d",next.offsetY);
    swprintf_s(modsBuf,L"%u",static_cast<unsigned>(next.triggerMods));
    if(!SaveConfig([&](const wchar_t* path){
        return WritePrivateProfileStringW(L"BrushSizeHud",L"Enabled",next.enabled?L"1":L"0",path)!=FALSE&&
            WritePrivateProfileStringW(L"BrushSizeHud",L"ItemsMask",maskBuf,path)!=FALSE&&
            WritePrivateProfileStringW(L"BrushSizeHud",L"Anchor",anchorBuf,path)!=FALSE&&
            WritePrivateProfileStringW(L"BrushSizeHud",L"OffsetX",oxBuf,path)!=FALSE&&
            WritePrivateProfileStringW(L"BrushSizeHud",L"OffsetY",oyBuf,path)!=FALSE&&
            WritePrivateProfileStringW(L"BrushSizeHud",L"TriggerMods",modsBuf,path)!=FALSE&&
            WritePrivateProfileStringW(L"BrushSizeHud",L"TipColorPreview",next.tipColorPreview?L"1":L"0",path)!=FALSE;
    })){
        if(available)BrushSizeHudModule::SetConfig(previous,false);
        return false;
    }
    char line[200];
    sprintf_s(line,"Saved BrushSizeHud config (enabled=%d, mask=0x%x, anchor=%u, offset=%d,%d, mods=0x%x, tipColor=%d).",
        next.enabled?1:0,static_cast<unsigned>(next.itemMask),static_cast<unsigned>(next.anchor),next.offsetX,next.offsetY,static_cast<unsigned>(next.triggerMods),next.tipColorPreview?1:0);
    CspIdleLog(line);
    return true;
}
static COLORREF BlendRgb(COLORREF a,COLORREF b,int num,int den){
    auto mix=[&](int va,int vb)->BYTE{return static_cast<BYTE>(std::clamp((va*(den-num)+vb*num+den/2)/den,0,255));};
    return RGB(mix(GetRValue(a),GetRValue(b)),mix(GetGValue(a),GetGValue(b)),mix(GetBValue(a),GetBValue(b)));
}
static COLORREF AccentTextColor(COLORREF accent){
    const int lum=GetRValue(accent)*299+GetGValue(accent)*587+GetBValue(accent)*114;
    return lum<160000?RGB(246,246,246):RGB(24,24,24);
}

struct FilterCategorySlot {
    std::wstring categoryName;
    std::wstring label;
    std::wstring tip;
    bool loaded=false;
};
static constexpr int kMaxFilterCategorySlots=6;
static constexpr int kFilterSlotIds[kMaxFilterCategorySlots]={
    STATIC_FILTER1_ID,STATIC_FILTER2_ID,STATIC_FILTER3_ID,
    STATIC_FILTER4_ID,STATIC_FILTER5_ID,STATIC_FILTER6_ID
};
static int FilterSlotIndexForControlId(int id) noexcept {
    for(int i=0;i<kMaxFilterCategorySlots;++i){
        if(kFilterSlotIds[i]==id)return i;
    }
    return -1;
}
static bool SaveUiLanguageMode(CspPlus::UiLanguage::Mode mode){
    const wchar_t* val=CspPlus::UiLanguage::ModeToIniValue(mode);
    if(!SaveConfig([&](const wchar_t* path){
        return WritePrivateProfileStringW(L"UI",L"Language",val,path)!=FALSE;
    }))return false;
    CspPlus::UiLanguage::SetMode(mode);
    return true;
}
static std::wstring JoinFilterItemPreview(const std::vector<std::wstring>& items){
    std::wstring joined;
    const bool isEn=UiEn();
    const size_t showCount=(std::min)(items.size(),static_cast<size_t>(5));
    for(size_t i=0;i<showCount;++i){
        if(i>0)joined+=isEn?L", ":L"、";
        joined+=items[i];
    }
    if(items.size()>showCount)joined+=isEn?L", ...":L" 等";
    return joined;
}
static std::vector<FilterCategorySlot> BuildFilterCategorySlots(const CspFeatures::State& features){
    std::vector<FilterCategorySlot> slots;
    const bool isEn=UiEn();
    const auto liveCats=GetLoadedSmoothFilterCategories();
    const uint64_t fmask=static_cast<uint64_t>(features.filters)|CspPlus::CspPlusModules::GetLoadedSmoothFiltersMask();
    const bool nativePassesActive=NativeFilterPassModule::IsActive();

    std::vector<std::wstring> catNames;
    size_t totalItems=0;
    if(!liveCats.empty()){
        for(const auto& cat:liveCats){
            if(!cat.categoryName.empty())catNames.push_back(cat.categoryName);
            totalItems+=cat.itemNames.size();
        }
    }else if(fmask!=0ULL){
        if(fmask&((1ULL<<0)|(1ULL<<1)|(1ULL<<2)|(1ULL<<3)|(1ULL<<4)|(1ULL<<15)|(1ULL<<16)|(1ULL<<17)))catNames.push_back(isEn?L"Blur":L"模糊");
        if(fmask&((1ULL<<18)|(1ULL<<19)))catNames.push_back(isEn?L"Correct line":L"修正线条绘制");
        if(fmask&((1ULL<<5)|(1ULL<<6)|(1ULL<<7)|(1ULL<<8)|(1ULL<<9)|(1ULL<<10)|(1ULL<<11)|(1ULL<<12)|(1ULL<<13)|(1ULL<<14)))catNames.push_back(isEn?L"Distort":L"变换");
        if(fmask&((1ULL<<20)|(1ULL<<21)|(1ULL<<22)))catNames.push_back(isEn?L"Sharpen":L"锐化");
        if(fmask&((1ULL<<23)|(1ULL<<24)|(1ULL<<25)|(1ULL<<26)|(1ULL<<27)|(1ULL<<28)|(1ULL<<29)))catNames.push_back(isEn?L"Effect":L"效果");
        if(fmask&(1ULL<<30))catNames.push_back(isEn?L"Render":L"描画");
    }

    const bool loaded=!liveCats.empty()||(fmask!=0ULL)||nativePassesActive;
    const bool dualMenu=IsDualFilterMenuEnabled();
    FilterCategorySlot slot{};
    slot.categoryName=isEn?L"Smooth Filters":L"流畅滤镜";
    slot.label=loaded?(isEn?L"Smooth Filters: Loaded":L"流畅滤镜：已加载")
                     :(isEn?L"Smooth Filters: Not Loaded":L"流畅滤镜：未加载");
    slot.loaded=loaded;
    if(loaded){
        if(isEn){
            const wchar_t* menuHint=dualMenu
                ? L", mounted in Filter++ with GPU live preview (dual-menu mode)."
                : L", integrated into Filter menu with GPU live preview.";
            if(!catNames.empty()){
                slot.tip=L"Smooth Filters: Loaded ("+JoinFilterItemPreview(catNames)+L")";
                if(totalItems>0)slot.tip+=L", "+std::to_wstring(totalItems)+L" items";
                slot.tip+=menuHint;
            }else{
                slot.tip=dualMenu
                    ? L"Smooth Filters: Loaded in Filter++ with GPU live preview (dual-menu mode)."
                    : L"Smooth Filters: Loaded in Filter menu with GPU live preview.";
            }
        }else{
            const wchar_t* menuHint=dualMenu
                ? L"，位于「滤镜++」菜单并支持 GPU 加速实时预览（双菜单对比模式）。"
                : L"，已无缝接入「滤镜」菜单并支持 GPU 加速实时预览。";
            if(!catNames.empty()){
                slot.tip=L"流畅滤镜：已加载（"+JoinFilterItemPreview(catNames)+L"）";
                if(totalItems>0){
                    slot.tip+=L"，共 "+std::to_wstring(totalItems)+L" 项";
                }
                slot.tip+=menuHint;
            }else{
                slot.tip=dualMenu
                    ? L"流畅滤镜：组件已加载，位于「滤镜++」菜单并支持 GPU 加速实时预览（双菜单对比模式）。"
                    : L"流畅滤镜：组件已加载，已无缝接入「滤镜」菜单并支持 GPU 加速实时预览。";
            }
        }
    }else{
        slot.tip=isEn
            ? L"Smooth Filters: Read-only status. Once installed, smooth filters integrate into the Filter menu with GPU live preview."
            : L"流畅滤镜：组件加载状态只读显示；安装流畅滤镜组件后，将自动接入「滤镜」菜单并支持 GPU 加速实时预览。";
    }
    slots.push_back(std::move(slot));
    return slots;
}

struct DialogState {
    struct ControlLayout {HWND window;int id;int x,y,width,height;bool preview;int page;};
    SettingsPage activePage=SettingsPage::Tools;
    bool nativeHosted=false;
    bool nativeBrushCombo=false;
    bool nativeEditBoxes=false;
    HWND nativeFrameHwnd=nullptr;
    bool okAllowed=true;
    std::function<void(bool)> onOkEnabledChanged;
    std::function<void(SettingsPage)> onPageSelectedByCode;
    std::function<void()> onPollNativeListBox;
    std::function<void()> onSyncNativeBrushCombo;
    std::function<void()> onSyncNativeEdits;
    std::function<void(int,const std::wstring&)> onSetNativeEditText;
    std::function<void()> onLanguageChanged;
    std::wstring lastCommitError;

    CspPlus::UiLanguage::Mode uiLangDraft=CspPlus::UiLanguage::Mode::Auto;
    CspPlus::UiLanguage::Mode initialUiLang=CspPlus::UiLanguage::Mode::Auto;
    bool featuresLoaded=false;
    bool coreFeaturesLoaded=false;
    CspFeatures::State features{};
    CspFeatures::State initialFeatures{};
    std::vector<FilterCategorySlot> filterSlots;
    uint32_t flipHoldDraftMs=CanvasFlipModule::kDefaultHoldIntervalMs;
    uint32_t initialFlipHoldMs=CanvasFlipModule::kDefaultHoldIntervalMs;
    FunctionLayout functionLayout=GetFunctionLayout();
    PageBodyMetrics pageMetrics{};

    LayerLabel::Style layerDraft=LayerLabel::DefaultStyle(false);
    LayerLabel::Style initialLayerStyle=LayerLabel::DefaultStyle(false);
    LayerLabel::Field selectedField=LayerLabel::Field::Name;
    std::wstring layerStatus=UiPick(L"拖拽标签可调整顺序或换行（支持 1~3 行），双击重命名仍编辑原图层名。",
                                    L"Drag chips to reorder or move across 1–3 lines; double-click still renames the layer.");
    LayerLabelUiBridge llBridge{};
    HWND slotEditor=nullptr;
    HWND sidebar=nullptr;
    int sidebarHot=-1;

    WorkTimeStyle workTimeDraft{};
    WorkTimeStyle initialWorkTime{};

    HistoryModule::Settings historyDraft{};
    HistoryModule::Settings initialHistory{};

    bool brushAvailable=false;
    bool brushBusy=false;
    bool brushMipmapSupported=true;
    bool brushCrispSupported=true;
    bool brushNaturalMediaSupported=true;
    bool brushPredictiveSupported=true;
    uint8_t brushMipmapLastActiveMode=2u;
    uint8_t brushNaturalMediaLastActiveMode=3u;
    int toolsHoverId=0;
    int brushHoverId=0;
    int hudHoverId=0;
    bool pageHoverTracked=false;
    bool editHoverTracked=false;
    BrushOptimizeConfig brushDraft{};
    BrushOptimizeConfig initialBrush{};

    bool hudAvailable=false;
    BrushSizeHudMath::Config hudDraft=BrushSizeHudMath::DefaultConfig();
    BrushSizeHudMath::Config initialHud=BrushSizeHudMath::DefaultConfig();
    int hudGridHoverCell=-1;

    HFONT font=nullptr,previewFont=nullptr,smallFont=nullptr,tinyFont=nullptr;
    HBRUSH bg=nullptr,input=nullptr,body=nullptr,inset=nullptr;
    COLORREF panel=RGB(78,78,78),content=RGB(61,61,61),pageBg=RGB(61,61,61),control=RGB(103,103,103),text=RGB(218,218,218),border=RGB(114,114,114),muted=RGB(161,161,161),accent=RGB(103,121,158);
    int dpi=96;bool initializing=true;HWND hotCheck=nullptr,hotCombo=nullptr;COLORREF caption=RGB(56,56,56);
    std::vector<unsigned> atlas,frame,checks[16];unsigned atlasWidth=0,atlasHeight=0;
    std::vector<ControlLayout> controls;
    unsigned paintReports=0;
    bool fontsReady=false;
    bool frameActive=true;
    int Scale(int x)const{return MulDiv(x,dpi,96);}
};
static COLORREF ThemeColor(size_t offset,COLORREF fallback){
    if(!nativeSkinReady)return fallback;
    NativeSkin::Color color;if(offset%12==0&&NativeSkin::Palette(static_cast<unsigned>(offset/12),color))return NativeSkin::ToRGB(color);return fallback;
}
static COLORREF InsetThemeColor(unsigned index,COLORREF fallback){
    if(!nativeSkinReady)return fallback;
    NativeSkin::Color color;if(NativeSkin::InsetPalette(index,color))return NativeSkin::ToRGB(color);return fallback;
}
static HWND Owner(){
    if(!host)return nullptr;
    uintptr_t rva=profileNativeWindowHandleRva;
    if(!rva){
        if(!CspHost::IsSelected())return nullptr;
        try { rva=CspHost::Rva(89543072); } catch(...) { return nullptr; }
    }
    if(!rva)return nullptr;
    HWND hwnd=nullptr;SIZE_T read=0;
    if(!ReadProcessMemory(GetCurrentProcess(),host+rva,&hwnd,sizeof(hwnd),&read)||read!=sizeof(hwnd))return nullptr;
    return hwnd;
}
static HWND ControlAt(HWND dialog,DialogState* s,int page,const wchar_t* cls,const wchar_t* text,DWORD style,int id,int absX,int absY,int w,int h,void* param=nullptr){
    HWND item=CreateWindowExW(0,cls,text,WS_CHILD|WS_VISIBLE|style,s->Scale(absX),s->Scale(absY),s->Scale(w),s->Scale(h),dialog,reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),instance,param);
    if(item){
        s->controls.push_back({item,id,absX,absY,w,h,id==PREVIEW_ID,page});
        SendMessageW(item,WM_SETFONT,reinterpret_cast<WPARAM>(s->font),TRUE);
    }
    return item;
}
static HWND PageControl(HWND dialog,DialogState* s,int page,const wchar_t* cls,const wchar_t* text,DWORD style,int id,int localX,int localY,int w,int h,void* param=nullptr){
    return ControlAt(dialog,s,page,cls,text,style,id,s->pageMetrics.originX+localX,s->pageMetrics.originY+localY,w,h,param);
}
static void SyncLayerLabelBridge(HWND h,DialogState* s);
static void DisableAutomaticDialogDpi(HWND dialog){
    using SetBehavior=BOOL(WINAPI*)(HWND,DWORD,DWORD);
    auto user=GetModuleHandleW(L"user32.dll");
    auto set=user?reinterpret_cast<SetBehavior>(GetProcAddress(user,"SetDialogDpiChangeBehavior")):nullptr;
    constexpr DWORD disableAll=1; // DDC_DISABLE_ALL
    if(set&&!set(dialog,disableAll,disableAll))CspIdleLog("Settings DPI: could not disable automatic dialog scaling; explicit layout remains active.");
}
static void InitDialogThemeColors(DialogState* s){
    s->panel=ThemeColor(PANEL_COLOR,s->panel);
    s->control=ThemeColor(CONTROL_COLOR,s->control);
    s->text=ThemeColor(TEXT_COLOR,s->text);
    s->border=ThemeColor(0x264,s->border);
    s->muted=ThemeColor(0x18,s->muted);
    s->content=InsetThemeColor(6,s->panel);
    s->control=InsetThemeColor(20,s->control);
    s->accent=ThemeColor(0x21c,s->control);
    s->caption=ThemeColor(0x24,s->caption);
    // Inside CSP's real 0xbe0001 Preferences dialog, 0xbe0004 sits directly on palette 6
    // (s->panel), while recessed tracks/previews use the darker inset shade (s->content).
    s->pageBg=s->nativeHosted?s->panel:s->content;
    if(nativeSkinReady)NativeSkin::ResourceAtlas(s->atlas,s->atlasWidth,s->atlasHeight);
    s->bg=CreateSolidBrush(s->panel);
    s->input=CreateSolidBrush(s->control);
    s->body=CreateSolidBrush(s->pageBg);
    s->inset=CreateSolidBrush(s->content);
}
static void DestroyDialogResources(DialogState* s){
    if(s->font){DeleteObject(s->font);s->font=nullptr;}
    if(s->previewFont){DeleteObject(s->previewFont);s->previewFont=nullptr;}
    if(s->smallFont){DeleteObject(s->smallFont);s->smallFont=nullptr;}
    if(s->tinyFont){DeleteObject(s->tinyFont);s->tinyFont=nullptr;}
    if(s->bg){DeleteObject(s->bg);s->bg=nullptr;}
    if(s->input){DeleteObject(s->input);s->input=nullptr;}
    if(s->body){DeleteObject(s->body);s->body=nullptr;}
    if(s->inset){DeleteObject(s->inset);s->inset=nullptr;}
}
static void RebuildDialogFonts(HWND dialog,DialogState* s){
    NONCLIENTMETRICSW metrics{sizeof(metrics)};
    if(!SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS,sizeof(metrics),&metrics,0,s->dpi)){
        GetObjectW(GetStockObject(DEFAULT_GUI_FONT),sizeof(metrics.lfMessageFont),&metrics.lfMessageFont);
        metrics.lfMessageFont.lfHeight=-s->Scale(12);
    }
    auto next=CreateFontIndirectW(&metrics.lfMessageFont);
    LOGFONTW prevLf=metrics.lfMessageFont;
    prevLf.lfHeight=-s->Scale(15);
    auto nextPreview=CreateFontIndirectW(&prevLf);
    LOGFONTW smallLf=metrics.lfMessageFont;
    smallLf.lfHeight=-s->Scale(11);
    auto nextSmall=CreateFontIndirectW(&smallLf);
    LOGFONTW tinyLf=metrics.lfMessageFont;
    tinyLf.lfHeight=-s->Scale(9);
    auto nextTiny=CreateFontIndirectW(&tinyLf);

    s->fontsReady=next&&nextPreview&&nextSmall&&nextTiny;
    auto old=s->font,oldPreview=s->previewFont,oldSmall=s->smallFont,oldTiny=s->tinyFont;
    if(next)s->font=next;
    if(nextPreview)s->previewFont=nextPreview;
    if(nextSmall)s->smallFont=nextSmall;
    if(nextTiny)s->tinyFont=nextTiny;
    SyncLayerLabelBridge(dialog,s);
    SendMessageW(dialog,WM_SETFONT,reinterpret_cast<WPARAM>(s->font),FALSE);
    for(const auto& control:s->controls)if(IsWindow(control.window))
        SendMessageW(control.window,WM_SETFONT,reinterpret_cast<WPARAM>(control.preview?s->previewFont:s->font),FALSE);
    if(next&&old)DeleteObject(old);
    if(nextPreview&&oldPreview)DeleteObject(oldPreview);
    if(nextSmall&&oldSmall)DeleteObject(oldSmall);
    if(nextTiny&&oldTiny)DeleteObject(oldTiny);
}
static void RefreshFilterCategorySlots(DialogState* s){
    if(!s)return;
    s->filterSlots=BuildFilterCategorySlots(s->features);
}
static const wchar_t* TightControlLabelText(const DialogState* s,int id){
    if(s){
        for(size_t i=0;i<s->functionLayout.count;++i){
            if(s->functionLayout.controls[i].id==id)return FunctionControlLabel(s->functionLayout.controls[i]);
        }
    }
    const int filterSlotIdx=FilterSlotIndexForControlId(id);
    if(filterSlotIdx>=0){
        if(s&&!s->filterSlots.empty()){
            return (static_cast<size_t>(filterSlotIdx)<s->filterSlots.size())
                ?s->filterSlots[static_cast<size_t>(filterSlotIdx)].label.c_str()
                :L"";
        }
        if(filterSlotIdx==0){
            return (s&&(s->features.filters||NativeFilterPassModule::IsActive()))
                ?UiPick(L"流畅滤镜：已加载",L"Smooth Filters: Loaded")
                :UiPick(L"流畅滤镜：未加载",L"Smooth Filters: Not Loaded");
        }
        return L"";
    }
    switch(id){
    case ID_UI_LANG_LABEL:return UiPick(L"界面语言",L"Language");
    case STATIC_FLIP_HOLD_LABEL_ID:return UiPick(L"长按间隔",L"Hold:");
    case STATIC_FLIP_HOLD_UNIT_ID:return UiPick(L"s（上限 1s，0 不限频）",L"s (max 1s, 0=off)");
    case ID_LL_ENABLE:return UiPick(L"开启自定义图层文字排列",L"Enable custom layer label layout");
    case ID_LL_HIDE_OPACITY100:return UiPick(L"不透明度为 100% 时省略",L"Omit 100% opacity");
    case ID_LL_HIDE_NORMAL_BLEND:return UiPick(L"混合模式为“正常”时省略",L"Omit Normal blend");
    case ENABLE_ID:return UiPick(L"开启自定义格式",L"Enable custom format");
    case ID_HIST_SKIP_ROTATE_FLIP:return UiPick(L"不记录“旋转/翻转画布”",L"Skip \"Rotate/Flip Canvas\" in History");
    case ID_BRUSH_MASTER:return UiPick(L"开启笔刷优化",L"Enable Brush Optimization");
    case ID_BRUSH_CATCHUP:return UiPick(L"路径补画（鼠标/数位笔）",L"Path Catch-up (Mouse / Pen)");
    case ID_BRUSH_TIP_CURSOR:return UiPick(L"笔尖跟随（保留原生轮廓）",L"Brush Tip Cursor Follow (Native Outline)");
    case ID_BRUSH_OWNED_CPU:return UiPick(L"CPU 并行加速",L"CPU Parallel Pool");
    case ID_BRUSH_GPU_VRAM:return UiPick(L"GPU 显存加速",L"GPU VRAM Acceleration");
    case ID_BRUSH_VRAM_MIPMAP:return UiPick(L"大素材滤波采样（近似）",L"Large Tip Filter (Approx)");
    case ID_BRUSH_DRAWING_OPT:return UiPick(L"高品质绘制加速",L"High-Quality Draw Opt");
    case ID_BRUSH_REGION_TAIL:return UiPick(L"行尾批次优化",L"Region Tail Batching");
    case ID_BRUSH_HOVER_DEDUP:return UiPick(L"合并悬停重绘",L"Dedup Hover Repaints");
    case ID_BRUSH_PACING:return UiPick(L"8 ms 展示节拍",L"8 ms Display Pacing");
    case ID_BRUSH_DRAG_OPT:return UiPick(L"调整笔刷大小去重",L"Dedup Size-Drag Repaint");
    case ID_BRUSH_PREVIEW_QUEUE:return UiPick(L"合并预览刷新",L"Coalesce Preview Queue");
    case ID_BRUSH_TIP_COLOR:return UiPick(L"笔尖着色（修饰键预览）",L"Live Tip Color Preview (Modifier HUD)");
    case ID_BRUSH_PREDICTIVE:return UiPick(L"1 帧预测笔帽与起笔防尖刺",L"1-Frame Predictive Cap & Spike Filter");
    case ID_BRUSH_NATURAL_MEDIA:return UiPick(L"湿混色风格增强（自然媒介）",L"Natural Media Wet Mix");
    case ID_HUD_ENABLE:return UiPick(L"按住修饰键时自动显示快捷浮窗",L"Show Quick HUD while holding modifiers");
    case ID_HUD_MOD_LABEL:return UiPick(L"触发修饰键：",L"Modifiers:");
    case ID_HUD_MOD_CTRL:return L"Ctrl";
    case ID_HUD_MOD_ALT:return L"Alt";
    case ID_HUD_MOD_SHIFT:return L"Shift";
    case ID_HUD_MOD_HINT:return UiPick(L"快捷键见「清漆层 → 画笔浮窗」",L"Shortcut: Tool PLUS → HUD");
    default:
        if(id>=ID_HUD_ITEM_FIRST&&id<ID_HUD_ITEM_FIRST+static_cast<int>(BrushSizeHudMath::kItemCount)){
            const auto itemId=static_cast<BrushSizeHudMath::ItemId>(id-ID_HUD_ITEM_FIRST);
            switch(itemId){
            case BrushSizeHudMath::ItemId::MixColor:     return UiPick(L"墨水量（混色）",L"Paint Amt (Mix)");
            case BrushSizeHudMath::ItemId::MixAlpha:     return UiPick(L"颜料浓度（混色）",L"Paint Den (Mix)");
            case BrushSizeHudMath::ItemId::ColorStretch: return UiPick(L"色彩延伸（混色）",L"Color Stretch (Mix)");
            default: return BrushSizeHudMath::ItemLabel(itemId);
            }
        }
        return nullptr;
    }
}
static int FitTightControlWidth(const DialogState* s,const wchar_t* text,int maxLogicalW,bool isCheckbox){
    if(!text||!*text||maxLogicalW<=0)return maxLogicalW;
    const int dpi=(s&&s->dpi>0)?s->dpi:96;
    HDC dc=CreateCompatibleDC(nullptr);
    if(!dc)return maxLogicalW;
    HFONT tempFont=nullptr;
    HFONT useFont=(s&&s->font)?s->font:nullptr;
    if(!useFont){
        NONCLIENTMETRICSW metrics{sizeof(metrics)};
        if(SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS,sizeof(metrics),&metrics,0,dpi)){
            tempFont=CreateFontIndirectW(&metrics.lfMessageFont);
            useFont=tempFont;
        }
    }
    if(!useFont)useFont=static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
    HGDIOBJ oldFont=SelectObject(dc,useFont);
    SIZE ext{};
    const int len=lstrlenW(text);
    const bool gotExt=GetTextExtentPoint32W(dc,text,len,&ext)!=FALSE;
    RECT calcRc{0,0,0,0};
    DrawTextW(dc,text,len,&calcRc,DT_CALCRECT|DT_SINGLELINE|DT_NOPREFIX);
    SelectObject(dc,oldFont);
    if(tempFont)DeleteObject(tempFont);
    DeleteDC(dc);
    const int textPx=(std::max)(gotExt?static_cast<int>(ext.cx):0,static_cast<int>(calcRc.right-calcRc.left));
    if(textPx<=0)return maxLogicalW;
    const int textLogW=(textPx*96+dpi-1)/dpi;
    // Checkbox: 16px box + 4px gap + text + 6px right margin (includes focus rect).
    // Static label: text + 6px right breathing margin, trimming trailing blank space.
    const int tightW=textLogW+(isCheckbox?26:6);
    const int minW=isCheckbox?26:16;
    return (std::min)(maxLogicalW,(std::max)(minW,tightW));
}
static bool ComputePageControlRect(const DialogState* s,int id,RECT& out){
    const auto& pm=s->pageMetrics;
    const auto& layout=s->functionLayout;
    const int ox=pm.originX,oy=pm.originY;
    auto set=[&](int lx,int ly,int w,int h){out={ox+lx,oy+ly,ox+lx+w,oy+ly+h};return true;};
    auto setTightCheck=[&](int lx,int ly,int maxW,int h){
        const int w=FitTightControlWidth(s,TightControlLabelText(s,id),maxW,true);
        return set(lx,ly,w,h);
    };
    auto setTightStatic=[&](int lx,int ly,int maxW,int h){
        const int w=FitTightControlWidth(s,TightControlLabelText(s,id),maxW,false);
        return set(lx,ly,w,h);
    };
    // Page 0: 全局开关 (4 non-overlapping groups + spacious 功能说明)
    for(size_t i=0;i<layout.count;++i){
        const auto& f=layout.controls[i];
        if(f.id!=id)continue;
        int lx=pm.innerX,w=pm.innerW;
        if(f.x==38&&f.width<150){lx=pm.innerX;w=f.width;}
        else if(f.x==38&&f.width<400){lx=pm.innerX;w=pm.col1W;}
        else if(f.x>100){lx=pm.col2X;w=pm.col2W;}
        return setTightCheck(lx,f.y+pm.yShift,w,layout.rowHeight);
    }
    if(id==STATIC_FLIP_HOLD_LABEL_ID)return setTightStatic(pm.innerX+94,185+pm.yShift,54,20);
    if(id==ID_FLIP_HOLD_INTERVAL)return set(pm.innerX+152,184+pm.yShift,50,21);
    if(id==STATIC_FLIP_HOLD_UNIT_ID)return setTightStatic(pm.innerX+208,185+pm.yShift,(std::max)(150,pm.innerW-208),20);
    const int filterSlotIdx=FilterSlotIndexForControlId(id);
    if(filterSlotIdx>=0){
        const int row=filterSlotIdx/3;
        const int col=filterSlotIdx%3;
        const int rowY=layout.filterY+row*20+pm.yShift;
        const int filterColStep=pm.innerW/3;
        const int filterColW=(std::max)(126,filterColStep-4);
        const int rowBase=row*3;
        int widths[3]={0,0,0};
        bool active[3]={false,false,false};
        int activeCount=0;
        int sumW=0;
        bool fitsGrid=true;
        for(int c=0;c<3;++c){
            const wchar_t* lbl=TightControlLabelText(s,kFilterSlotIds[rowBase+c]);
            if(lbl&&*lbl){
                active[c]=true;
                ++activeCount;
                widths[c]=FitTightControlWidth(s,lbl,pm.innerW,false);
                sumW+=widths[c];
                const int colLimit=(c==2)?(pm.innerW-filterColStep*2):filterColW;
                if(widths[c]>colLimit)fitsGrid=false;
            }
        }
        if(!active[col]){
            return set(pm.innerX+filterColStep*col,rowY,0,20);
        }
        if(fitsGrid){
            return set(pm.innerX+filterColStep*col,rowY,widths[col],20);
        }
        const int minGap=6;
        const int gapCount=(activeCount>1)?(activeCount-1):0;
        const int totalMin=sumW+gapCount*minGap;
        if(totalMin>pm.innerW&&sumW>0){
            const int avail=pm.innerW-gapCount*minGap;
            for(int c=0;c<3;++c){
                if(active[c])widths[c]=(std::max)(36,MulDiv(widths[c],avail,sumW));
            }
            sumW=0;
            for(int c=0;c<3;++c)if(active[c])sumW+=widths[c];
        }
        const int gap=(gapCount>0)?(std::max)(minGap,(pm.innerW-sumW)/gapCount):0;
        int lx=pm.innerX;
        for(int c=0;c<col;++c){
            if(active[c])lx+=widths[c]+gap;
        }
        const int clampedW=(std::min)(widths[col],(std::max)(16,pm.innerX+pm.innerW-lx));
        return set(lx,rowY,clampedW,20);
    }
    if(id==STATIC_TOOLS_TIP_ID)return set(pm.innerX+38,layout.tipY+pm.yShift,pm.innerW-38,layout.tipH);
    {
        const int errY=layout.errorY+pm.yShift;
        const int errH=s->nativeHosted?std::clamp(pm.bodyH-errY,26,36):36;
        const int langComboW=136;
        const int langLblW=FitTightControlWidth(s,TightControlLabelText(s,ID_UI_LANG_LABEL),84,false);
        const int langGap=6;
        const int langTotalW=langLblW+langGap+langComboW;
        if(id==ID_UI_LANG_COMBO)return set(pm.groupX+pm.groupW-langComboW,errY,langComboW,23);
        if(id==ID_UI_LANG_LABEL)return set(pm.groupX+pm.groupW-langTotalW,errY+3,langLblW,20);
        if(id==ERROR_ID)return set(pm.groupX,errY,(std::max)(120,pm.groupW-langTotalW-8),errH);
    }

    // Page 1: 文字样式
    const int llY=s->nativeHosted?-4:0;
    const int llG1H=s->nativeHosted?176:180;
    const int llG2Y=42+llY+llG1H+6;
    if(id==ID_LL_ENABLE)return setTightCheck(pm.groupX,16+llY,pm.groupW-88,22);
    if(id==ID_LL_RESET)return set(pm.groupX+pm.groupW-78,14+llY,78,24);
    if(id==ID_LL_SLOT_EDITOR)return set(pm.groupX+12,62+llY,pm.groupW-24,s->nativeHosted?116:120);
    const int toolY=62+llY+(s->nativeHosted?116:120)+8;
    const int btnRight=pm.groupX+pm.groupW-12;
    if(id==ID_LL_MOVE_DOWN)return set(btnRight-66,toolY,66,24);
    if(id==ID_LL_MOVE_UP)return set(btnRight-66-6-66,toolY,66,24);
    if(id==ID_LL_MOVE_RIGHT)return set(btnRight-66-6-66-6-62,toolY,62,24);
    if(id==ID_LL_MOVE_LEFT)return set(btnRight-66-6-66-6-62-6-62,toolY,62,24);
    if(id==ID_LL_SELECTED_TEXT)return set(pm.groupX+12,toolY+2,(std::max)(96,pm.groupW-24-280),20);
    if(id==STATIC_SEP_LABEL_ID)return set(pm.innerX,llG2Y+23,76,20);
    if(id>=ID_LL_SEP_FIRST&&id<ID_LL_SEP_FIRST+static_cast<int>(LayerLabel::kSeparatorCount)){
        const int idx=id-ID_LL_SEP_FIRST;
        const int sepStart=pm.innerX+80;
        const int avail=(std::max)(320,pm.innerX+pm.innerW-sepStart);
        const int gap=4;
        const int bw=std::clamp((avail-4*gap)/5,56,74);
        return set(sepStart+idx*(bw+gap),llG2Y+19,bw,24);
    }
    if(id==ID_LL_HIDE_OPACITY100)return setTightCheck(pm.innerX,llG2Y+52,pm.innerW/2-4,22);
    if(id==ID_LL_HIDE_NORMAL_BLEND)return setTightCheck(pm.innerX+pm.innerW/2+4,llG2Y+52,pm.innerW-pm.innerW/2-4,22);
    if(id==ID_LL_PREVIEW)return set(pm.groupX+12,pm.llPreviewGroupY+20,pm.groupW-24,pm.llPreviewH);
    if(id==ID_LL_STATUS)return set(pm.groupX,pm.llStatusY,pm.groupW,20);

    // Page 2: 工作时间
    const int wtY=s->nativeHosted?-4:0;
    if(id==ENABLE_ID)return setTightCheck(pm.groupX,18+wtY,pm.groupW,22);
    if(id==STATIC_WT_FORMAT_LABEL_ID)return set(pm.innerX,82+wtY,50,20);
    if(id==FORMAT_ID)return set(pm.innerX+56,78+wtY,(std::max)(180,pm.innerW-56-80),24);
    if(id==DEFAULT_ID)return set(pm.innerX+pm.innerW-72,78+wtY,72,24);
    if(id==STATIC_WT_HELP_ID)return set(pm.innerX+38,114+wtY,pm.innerW-38,46);
    if(id==PREVIEW_ID)return set(pm.innerX+2,204+wtY,pm.innerW-4,30);
    if(id==WORKTIME_ERROR_ID)return set(pm.groupX,260+wtY,pm.groupW,40);

    // Page 3: 历史记录
    const int hY=s->nativeHosted?-4:0;
    if(id==ID_HIST_SKIP_ROTATE_FLIP)return setTightCheck(pm.innerX,40+hY,pm.innerW,24);
    if(id==ID_HIST_TIP)return set(pm.innerX+38,74+hY,pm.innerW-38,76);
    if(id==ID_HIST_STATUS)return set(pm.groupX,168+hY,pm.groupW,38);

    // Page 4: 笔刷优化（实验性） — 方案 A：按依赖关系与属性分组
    const int bY=s->nativeHosted?-4:0;
    const int comboW=154;
    const int catchupW=(std::max)(180,pm.innerW-comboW-10);
    if(id==ID_BRUSH_MASTER)return setTightCheck(pm.groupX,8+bY,pm.groupW,20);
    // Group 1: 绘制与显存加速 (y=31+bY, h=134)
    if(id==ID_BRUSH_TIP_CURSOR)return setTightCheck(pm.innerX,49+bY,pm.innerW,20);
    if(id==ID_BRUSH_GPU_VRAM)return setTightCheck(pm.innerX,70+bY,pm.col1W,20);
    if(id==ID_BRUSH_OWNED_CPU)return setTightCheck(pm.col2X,70+bY,pm.col2W,20);
    if(id==ID_BRUSH_VRAM_MIPMAP)return setTightCheck(pm.innerX+18,91+bY,(std::max)(160,pm.innerW-18-comboW-10),23);
    if(id==ID_BRUSH_VRAM_MIPMAP_MODE)return set(pm.innerX+pm.innerW-comboW,91+bY,comboW,23);
    if(id==ID_BRUSH_NATURAL_MEDIA)return setTightCheck(pm.innerX+18,116+bY,(std::max)(160,pm.innerW-18-comboW-10),23);
    if(id==ID_BRUSH_NATURAL_MEDIA_MODE)return set(pm.innerX+pm.innerW-comboW,116+bY,comboW,23);
    if(id==ID_BRUSH_DRAWING_OPT)return setTightCheck(pm.innerX,141+bY,pm.col1W,20);
    if(id==ID_BRUSH_REGION_TAIL)return setTightCheck(pm.col2X,141+bY,pm.col2W,20);
    // Group 2: 悬停与预览优化 (y=169+bY, h=62)
    if(id==ID_BRUSH_HOVER_DEDUP)return setTightCheck(pm.innerX,187+bY,pm.col1W,20);
    if(id==ID_BRUSH_PACING)return setTightCheck(pm.col2X,187+bY,pm.col2W,20);
    if(id==ID_BRUSH_DRAG_OPT)return setTightCheck(pm.innerX,208+bY,pm.col1W,20);
    if(id==ID_BRUSH_PREVIEW_QUEUE)return setTightCheck(pm.col2X,208+bY,pm.col2W,20);
    // Group 3: 路径补画与低延迟引导 (y=235+bY, h=68)
    if(id==ID_BRUSH_CATCHUP)return setTightCheck(pm.innerX,253+bY,catchupW,23);
    if(id==ID_BRUSH_CATCHUP_GUIDE)return set(pm.innerX+pm.innerW-comboW,253+bY,comboW,23);
    if(id==ID_BRUSH_PREDICTIVE)return setTightCheck(pm.innerX+18,278+bY,pm.innerW-18,20);
    // Group 4: 功能说明 (y=307+bY, h=105)
    if(id==ID_BRUSH_TIP)return set(pm.innerX+38,326+bY,pm.innerW-38,82);
    if(id==ID_BRUSH_STATUS)return set(pm.groupX,416+bY,pm.groupW,24);

    // Page 5: 画笔浮窗（快捷参数浮窗：支持修饰键、笔尖着色预览与菜单快捷键触发）
    const int hudY=s->nativeHosted?-4:0;
    if(id==ID_HUD_ENABLE)return setTightCheck(pm.groupX,8+hudY,pm.groupW-88,20);
    if(id==ID_HUD_RESET)return set(pm.groupX+pm.groupW-78,6+hudY,78,22);
    {
        const int modRowY=31+hudY;
        const int modX0=pm.groupX+18;
        const int lblW=FitTightControlWidth(s,TightControlLabelText(s,ID_HUD_MOD_LABEL),84,false);
        const int ctrlX=modX0+lblW+4;
        const int ctrlW=FitTightControlWidth(s,TightControlLabelText(s,ID_HUD_MOD_CTRL),60,true);
        const int altX=ctrlX+ctrlW+6;
        const int altW=FitTightControlWidth(s,TightControlLabelText(s,ID_HUD_MOD_ALT),56,true);
        const int shiftX=altX+altW+6;
        const int shiftW=FitTightControlWidth(s,TightControlLabelText(s,ID_HUD_MOD_SHIFT),66,true);
        const int hintX=shiftX+shiftW+8;
        const int hintW=(std::max)(80,pm.groupX+pm.groupW-hintX);
        if(id==ID_HUD_MOD_LABEL)return set(modX0,modRowY,lblW,20);
        if(id==ID_HUD_MOD_CTRL) return set(ctrlX,modRowY,ctrlW,20);
        if(id==ID_HUD_MOD_ALT)  return set(altX,modRowY,altW,20);
        if(id==ID_HUD_MOD_SHIFT)return set(shiftX,modRowY,shiftW,20);
        if(id==ID_HUD_MOD_HINT) return set(hintX,modRowY,hintW,20);
    }
    if(id==ID_BRUSH_TIP_COLOR)return setTightCheck(pm.groupX+18,53+hudY,pm.groupW-18,20);
    if(id>=ID_HUD_ITEM_FIRST&&id<ID_HUD_ITEM_FIRST+static_cast<int>(BrushSizeHudMath::kItemCount)){
        const int idx=id-ID_HUD_ITEM_FIRST;
        const int row=idx/2;
        const int col=idx%2;
        const int lx=(col==0)?pm.innerX:pm.col2X;
        const int maxW=(col==0)?pm.col1W:pm.col2W;
        return setTightCheck(lx,94+hudY+row*19,maxW,19);
    }
    const int gridX=pm.innerX;
    const int gridY=236+hudY;
    const int x0=pm.innerX+76;
    const int rightW=(std::max)(120,pm.innerW-76);
    const int offRowY=258+hudY;
    if(id==ID_HUD_ANCHOR_GRID)   return set(gridX,gridY,64,64);
    if(id==ID_HUD_ANCHOR_LABEL)  return set(x0,gridY,rightW,20);
    if(id==ID_HUD_OFFSET_X_LABEL)return set(x0,offRowY,42,22);
    if(id==ID_HUD_OFFSET_X_EDIT) return set(x0+44,offRowY,54,22);
    if(id==ID_HUD_OFFSET_X_UNIT) return set(x0+102,offRowY,22,22);
    if(id==ID_HUD_OFFSET_Y_LABEL)return set(x0+136,offRowY,42,22);
    if(id==ID_HUD_OFFSET_Y_EDIT) return set(x0+180,offRowY,54,22);
    if(id==ID_HUD_OFFSET_Y_UNIT) return set(x0+238,offRowY,22,22);
    if(id==ID_HUD_OFFSET_HINT)   return set(x0,282+hudY,rightW,20);
    if(id==ID_HUD_TIP)           return set(pm.innerX+38,327+hudY,pm.innerW-38,73);
    if(id==ID_HUD_STATUS)        return set(pm.groupX,408+hudY,pm.groupW,32);
    return false;
}
static void SyncComboBoxMetrics(HWND combo,DialogState* s){
    if(!combo||!IsWindow(combo)||!s)return;
    const int listItemH=(std::max)(16,s->Scale(22));
    const int fieldH=(std::max)(14,s->Scale(24)-6);
    SendMessageW(combo,CB_SETITEMHEIGHT,static_cast<WPARAM>(-1),fieldH);
    SendMessageW(combo,CB_SETITEMHEIGHT,0,listItemH);
}
static void SyncPageControlPositions(DialogState* s){
    for(auto& c:s->controls){
        if(c.page<0)continue;
        RECT r{};
        if(ComputePageControlRect(s,c.id,r)){
            c.x=r.left;c.y=r.top;c.width=r.right-r.left;c.height=r.bottom-r.top;
        }
    }
}
static bool IsBrushComboBoxId(int id){
    return id==ID_BRUSH_CATCHUP_GUIDE||id==ID_BRUSH_VRAM_MIPMAP_MODE||id==ID_BRUSH_NATURAL_MEDIA_MODE;
}
static bool IsOwnerDrawComboBoxId(int id){
    return IsBrushComboBoxId(id)||id==ID_UI_LANG_COMBO;
}
static void ReflowDialogControls(DialogState* s){
    SyncPageControlPositions(s);
    auto scaledHeight=[&](const DialogState::ControlLayout& c){
        return s->Scale(IsOwnerDrawComboBoxId(c.id)?110:c.height);
    };
    auto positions=BeginDeferWindowPos(static_cast<int>(s->controls.size()));
    if(positions){
        for(const auto& control:s->controls){
            if(!IsWindow(control.window))continue;
            positions=DeferWindowPos(positions,control.window,nullptr,s->Scale(control.x),s->Scale(control.y),s->Scale(control.width),scaledHeight(control),SWP_NOZORDER|SWP_NOACTIVATE);
            if(!positions)break;
        }
        if(positions&&EndDeferWindowPos(positions)){
            for(const auto& control:s->controls)if(IsOwnerDrawComboBoxId(control.id))SyncComboBoxMetrics(control.window,s);
            if(s->nativeBrushCombo&&s->onSyncNativeBrushCombo)s->onSyncNativeBrushCombo();
            else if(s->nativeEditBoxes&&s->onSyncNativeEdits)s->onSyncNativeEdits();
            return;
        }
    }
    for(const auto& control:s->controls)if(IsWindow(control.window)){
        SetWindowPos(control.window,nullptr,s->Scale(control.x),s->Scale(control.y),s->Scale(control.width),scaledHeight(control),SWP_NOZORDER|SWP_NOACTIVATE);
        if(IsOwnerDrawComboBoxId(control.id))SyncComboBoxMetrics(control.window,s);
    }
    if(s->nativeBrushCombo&&s->onSyncNativeBrushCombo)s->onSyncNativeBrushCombo();
    else if(s->nativeEditBoxes&&s->onSyncNativeEdits)s->onSyncNativeEdits();
}
static void LogDialogDpi(HWND dialog,DialogState* s,const char* event,int previous){
    RECT client{};GetClientRect(dialog,&client);char line[200];
    sprintf_s(line,"Settings DPI: %s kind=%s page=%d dpi=%d previous=%d client=%ldx%ld controls=%zu fonts=%d",event,s->nativeHosted?"native-pref":"unified-fallback",static_cast<int>(s->activePage),s->dpi,previous,client.right-client.left,client.bottom-client.top,s->controls.size(),s->fontsReady);CspIdleLog(line);
}
static void RefreshWorkTimePreview(HWND h,DialogState* s){
    wchar_t text[97]{};GetDlgItemTextW(h,FORMAT_ID,text,97);s->workTimeDraft.pattern=text;
    s->workTimeDraft.enabled=IsDlgButtonChecked(h,ENABLE_ID)==BST_CHECKED;
    EnableWindow(GetDlgItem(h,FORMAT_ID),s->workTimeDraft.enabled);
    EnableWindow(GetDlgItem(h,DEFAULT_ID),s->workTimeDraft.enabled);
    std::wstring preview,error;
    bool valid=FormatDuration(s->workTimeDraft.pattern,3*3600000+25*60000+42000,preview,error);
    if(!s->workTimeDraft.enabled){preview=UiPick(L"使用 CSP 默认的作画时间显示",L"Using default host work-time display");error.clear();}
    SetDlgItemTextW(h,PREVIEW_ID,preview.c_str());SetDlgItemTextW(h,WORKTIME_ERROR_ID,error.c_str());
    InvalidateRect(GetDlgItem(h,PREVIEW_ID),nullptr,TRUE);
    const bool okValid=!s->workTimeDraft.enabled||valid;
    s->okAllowed=okValid;
    if(s->nativeHosted){
        if(s->onOkEnabledChanged)s->onOkEnabledChanged(okValid);
    }else{
        EnableWindow(GetDlgItem(h,IDOK),okValid);
    }
    if(s->nativeEditBoxes){
        if(HWND fmt=GetDlgItem(h,FORMAT_ID))ShowWindow(fmt,SW_HIDE);
        if(s->onSyncNativeEdits)s->onSyncNativeEdits();
    }
    InvalidateRect(GetDlgItem(h,ENABLE_ID),nullptr,TRUE);
}
static std::atomic<bool> gLayerLabelCap{false};
void SetLayerLabelSupported(bool supported) noexcept { gLayerLabelCap.store(supported, std::memory_order_release); }
static bool IsLayerLabelCapSupported() noexcept { return gLayerLabelCap.load(std::memory_order_acquire) || CspHost::IsCsp515(); }
static void RefreshLayerLabelControls(HWND h,DialogState* s){
    const bool supported=IsLayerLabelCapSupported();
    const bool en=supported&&s->layerDraft.enabled;
    CheckDlgButton(h,ID_LL_ENABLE,s->layerDraft.enabled?BST_CHECKED:BST_UNCHECKED);
    EnableWindow(GetDlgItem(h,ID_LL_ENABLE),supported);
    CheckDlgButton(h,ID_LL_HIDE_OPACITY100,s->layerDraft.hideOpacity100?BST_CHECKED:BST_UNCHECKED);
    CheckDlgButton(h,ID_LL_HIDE_NORMAL_BLEND,s->layerDraft.hideNormalBlend?BST_CHECKED:BST_UNCHECKED);

    EnableWindow(GetDlgItem(h,ID_LL_HIDE_OPACITY100),en);
    EnableWindow(GetDlgItem(h,ID_LL_HIDE_NORMAL_BLEND),en);
    for(int i=0;i<static_cast<int>(LayerLabel::kSeparatorCount);++i){
        HWND btn=GetDlgItem(h,ID_LL_SEP_FIRST+i);
        EnableWindow(btn,en);
        InvalidateRect(btn,nullptr,FALSE);
    }

    int row=-1;size_t idx=0;
    const bool found=s->layerDraft.FindField(s->selectedField,row,idx);
    const size_t rowSize=found?s->layerDraft.RowVec(row).size():0;

    std::wstring selLabel=UiPick(L"已选：",L"Sel: ");
    selLabel+=LayerLabel::FieldDisplayName(s->selectedField);
    if(!s->layerDraft.IsVisible(s->selectedField))selLabel+=UiPick(L"（已隐藏）",L" (Hidden)");
    SetDlgItemTextW(h,ID_LL_SELECTED_TEXT,selLabel.c_str());

    EnableWindow(GetDlgItem(h,ID_LL_MOVE_LEFT),en&&found&&idx>0);
    EnableWindow(GetDlgItem(h,ID_LL_MOVE_RIGHT),en&&found&&idx+1<rowSize);
    EnableWindow(GetDlgItem(h,ID_LL_MOVE_UP),en&&found&&row>0);
    EnableWindow(GetDlgItem(h,ID_LL_MOVE_DOWN),en&&found&&row<LayerLabel::kMaxRows-1);
    EnableWindow(GetDlgItem(h,ID_LL_RESET),en);

    if(supported){
        SetDlgItemTextW(h,ID_LL_STATUS,s->layerStatus.c_str());
    }else{
        std::wstring msg=UiPick(L"当前宿主版本暂未适配图层文字自定义排列。",L"Custom layer label layout is not supported on this host build.");
        if(const wchar_t* reason=DegradedModuleStatusReason("layerlabel")){
            msg=std::wstring(UiPick(L"图层文字自定义排列不可用：",L"Custom layer label unavailable: "))+reason+UiPick(L"。",L".");
        }
        SetDlgItemTextW(h,ID_LL_STATUS,msg.c_str());
    }
    if(s->slotEditor)InvalidateRect(s->slotEditor,nullptr,FALSE);
    InvalidateRect(GetDlgItem(h,ID_LL_PREVIEW),nullptr,FALSE);
    for(int id:{ID_LL_ENABLE,ID_LL_HIDE_OPACITY100,ID_LL_HIDE_NORMAL_BLEND,ID_LL_MOVE_LEFT,ID_LL_MOVE_RIGHT,ID_LL_MOVE_UP,ID_LL_MOVE_DOWN,ID_LL_RESET})
        InvalidateRect(GetDlgItem(h,id),nullptr,FALSE);
}
static void OnLayerSlotChanged(HWND h,void* userData){
    auto* s=reinterpret_cast<DialogState*>(userData);
    if(s)RefreshLayerLabelControls(h,s);
}
static void SyncLayerLabelBridge(HWND h,DialogState* s){
    s->llBridge.draft=&s->layerDraft;
    s->llBridge.selectedField=&s->selectedField;
    s->llBridge.statusText=&s->layerStatus;
    s->llBridge.hostDialog=h;
    s->llBridge.onChanged=OnLayerSlotChanged;
    s->llBridge.userData=s;
    s->llBridge.font=s->font;
    s->llBridge.smallFont=s->smallFont;
    s->llBridge.tinyFont=s->tinyFont;
    s->llBridge.bodyBrush=s->body;
    // Slot tracks and preview canvas use ui->panel; contrast against s->pageBg in both modes.
    s->llBridge.panel=s->nativeHosted?s->content:s->panel;
    s->llBridge.content=s->pageBg;
    s->llBridge.control=s->control;
    s->llBridge.text=s->text;
    s->llBridge.border=s->border;
    s->llBridge.muted=s->muted;
    s->llBridge.accent=s->accent;
    s->llBridge.dpi=s->dpi;
}
static void RefreshHistoryControls(HWND h,DialogState* s){
    const bool available=HistoryModule::Available();
    CheckDlgButton(h,ID_HIST_SKIP_ROTATE_FLIP,s->historyDraft.skipCanvasRotateFlip?BST_CHECKED:BST_UNCHECKED);
    EnableWindow(GetDlgItem(h,ID_HIST_SKIP_ROTATE_FLIP),available);
    if(available){
        SetDlgItemTextW(h,ID_HIST_STATUS,L"");
    }else{
        std::wstring msg=UiPick(L"当前宿主版本暂未适配历史记录操作过滤。",L"History action filtering is not supported on this host build.");
        if(const wchar_t* reason=DegradedModuleStatusReason("history")){
            msg=std::wstring(UiPick(L"历史记录操作过滤不可用：",L"History filtering unavailable: "))+reason+UiPick(L"。",L".");
        }
        SetDlgItemTextW(h,ID_HIST_STATUS,msg.c_str());
    }
    InvalidateRect(GetDlgItem(h,ID_HIST_SKIP_ROTATE_FLIP),nullptr,FALSE);
}
static bool IsToolsHoverableId(int id){
    switch(id){
    case FEATURE_FIRST:
    case FEATURE_FIRST+3:
    case FEATURE_FIRST+4:
    case FEATURE_FIRST+6:
    case FEATURE_FIRST+7:
    case FEATURE_FIRST+9:
    case FEATURE_FIRST+10:
    case FEATURE_FIRST+11:
    case FEATURE_FIRST+12:
    case FEATURE_FIRST+13:
    case FEATURE_FIRST+14:
    case FEATURE_FIRST+15:
    case STATIC_FLIP_HOLD_LABEL_ID:
    case ID_FLIP_HOLD_INTERVAL:
    case STATIC_FLIP_HOLD_UNIT_ID:
    case STATIC_FILTER1_ID:
    case STATIC_FILTER2_ID:
    case STATIC_FILTER3_ID:
    case STATIC_FILTER4_ID:
    case STATIC_FILTER5_ID:
    case STATIC_FILTER6_ID:
    case ID_UI_LANG_LABEL:
    case ID_UI_LANG_COMBO:
        return true;
    default:
        return false;
    }
}
static const wchar_t* ToolsOptionDescription(int id){
    switch(id){
    case FEATURE_FIRST:
        return UiPick(
            L"色调调整流畅化：统一加速全部色调校正项（亮度/对比度、色相/饱和度/明度、色调分离、色阶修正、色调曲线、色彩平衡、二值化、渐变映射、颜色参考）的直接调整与调整图层实时预览响应。",
            L"Smooth Tonal Adjust: Accelerates live previews for tonal corrections (Brightness/Contrast, HSL, Posterization, Level, Tone Curve, Color Balance, Binarization, Gradient Map, Color Match) and adjustment layers.");
    case FEATURE_FIRST+6:
        return UiPick(
            L"流畅变形：优化缩放/旋转与自由变换拖动时的预览刷新（GPU 透视预览仅限 CLIP STUDIO PAINT）；在支持的显示条件下提供更顺滑的拖动视觉效果，确认或取消后恢复原生渲染。",
            L"Smooth Transform: Accelerates live preview refresh while dragging Scale/Rotate and Free Transform (GPU perspective preview is CLIP STUDIO PAINT only), restoring native rendering upon commit or cancel.");
    case FEATURE_FIRST+10:
        return UiPick(
            L"隐藏面板滚动条：隐藏指定面板的冗余滚动条以节省画面空间，鼠标滚轮仍可正常滚动；可在面板右键菜单中按需切换各面板。",
            L"Hide Panel Scrollbars: Hides redundant palette scrollbars to save workspace while keeping mouse-wheel scrolling. Toggle per palette via the palette menu.");
    case FEATURE_FIRST+4:
        return UiPick(
            L"应用后期组：在「清漆层」菜单中将后期组效果批量应用到同父组下方的可处理图层，并合并为单条历史记录。",
            L"Apply Effects Group: Batch-applies an effects folder to eligible layers below it in the same parent group as a single undo step (from the CSP Tool PLUS menu).");
    case FEATURE_FIRST+3:
        return UiPick(
            L"延时摄影导出优化：为缩时摄影导出增加自定义时长、分辨率与更多比例选项，并实时同步显示导出宽高。",
            L"Timelapse Export+: Adds custom duration, resolution, and extra aspect ratio options to Timelapse Export with live output dimension display.");
    case FEATURE_FIRST+7:
        return UiPick(
            L"V-HSV 色彩空间（模块 0.1.25）：在原生色环与滑块上提供感官更均匀的 V-HSV 选色模式，可通过色环上的 V/H 按钮随时切回普通 HSV。",
            L"V-HSV Color Space (0.1.25): Provides perceptually uniform V-HSV picking on the native square wheel and HSV sliders. Toggle V/H on the wheel anytime.");
    case FEATURE_FIRST+11:
        return UiPick(
            L"混色操作统一：指针悬停在「混色」面板时，可直接使用撤销、重做、清除、填充与缩放视图等常用快捷键。",
            L"Unified Mix Palette: Hover over the Color Mixing palette to use undo, redo, clear, fill, and view zoom shortcuts directly.");
    case FEATURE_FIRST+12:
        return UiPick(
            L"混合模式悬停预览：在图层混合模式下拉菜单中鼠标悬停各选项时，画布实时预览对应混合模式效果，不污染撤销历史。",
            L"Blend Hover Preview: Live-previews layer blend modes on the canvas as you hover over items in the blending mode dropdown without creating undo steps.");
    case FEATURE_FIRST+13:
        return UiPick(
            L"导航器增强：包含实时显示（导航器菜单「≡ → 实时显示」，开启后默认 15 FPS）与左侧「黑白」「颜色配置」互斥预览按钮，开启一项自动关闭另一项。",
            L"Navigator Plus: Adds mid-stroke live refresh (Navigator ≡ → Live Refresh, default 15 FPS) and mutually exclusive Grayscale / Color Profile preview buttons.");
    case FEATURE_FIRST+14:
        return UiPick(
            L"窄搜索框浮窗展开：点击快速访问、图层搜索等窄面板搜索框任意位置时弹出完整输入浮窗，支持中文输入法与实时过滤同步。",
            L"Search Box Popup: Expands narrow palette search boxes (Quick Access, Layer Search, etc.) into a full floating input box with IME support and live filtering.");
    case FEATURE_FIRST+15:
        return UiPick(
            L"混合模式增强：在「基色混合」新增「鲜艳」「深沉」并解锁「颜料浓度」水分量联动，另增「轮廓散焦」与「通常化透明像素」；开启 GPU 显存加速时启用 2D 颜料储槽平流（推荐），关闭加速时自动回退为 CPU 单色平滑混合。支持热开关，不污染 .sut/.clip 文件。",
            L"Enhanced Blending: Adds Vivid/Deep mixing, Paint Density wetness link, Edge Blur, and Normalize Transparent. Uses GPU 2D pigment advection when GPU VRAM is on (CPU fallback otherwise). Hot-toggleable; .sut/.clip stay clean.");
    case FEATURE_FIRST+9:
        return UiPick(
            L"智能翻转：翻转画布视图或整张画布时保持画面原位不跳回居中，可在「清漆层」菜单切换“以画布中心翻转”、“以笔尖位置翻转”或“以窗口中心翻转”。",
            L"Smart Flip: Keeps your artwork anchored in place when flipping the view or canvas. Choose Canvas Center, Brush Tip, or Window Center in the plugin menu.");
    case STATIC_FLIP_HOLD_LABEL_ID:
    case ID_FLIP_HOLD_INTERVAL:
    case STATIC_FLIP_HOLD_UNIT_ID:
        return UiPick(
            L"长按间隔：限制长按视图翻转快捷键时的自动重复频率（0~1 s，允许小数，默认 0.3 s；填 0 为不限频），单次点按始终零延迟响应。",
            L"Hold Interval: Rate-limits key repeat when holding the flip shortcut (0–1 s, decimals allowed, default 0.3 s; 0 = unlimited). Single taps stay instant.");
    case ID_UI_LANG_LABEL:
    case ID_UI_LANG_COMBO:
        return UiPick(
            L"界面语言：全局切换工具设置、关于、检查更新与插件菜单的显示语言（跟随系统 / 简体中文 / English）。切换后当前窗口即时预览，点击“确定”保存；顶层菜单栏名称将在下次启动宿主后生效。",
            L"UI Language: Switches language across Settings, About, Check for Updates, and plugin menus (System / Chinese / English). Previews live here; click OK to save (top menu captions update on next host launch).");
    case STATIC_FILTER1_ID:
    case STATIC_FILTER2_ID:
    case STATIC_FILTER3_ID:
    case STATIC_FILTER4_ID:
    case STATIC_FILTER5_ID:
    case STATIC_FILTER6_ID:
        return UiPick(
            L"流畅滤镜：组件加载状态只读显示；安装流畅滤镜组件后，默认整合到原生「滤镜」菜单并支持 GPU 加速实时预览。",
            L"Smooth Filters: Read-only load status. When installed, GPU-accelerated smooth filters integrate into the Filter menu with real-time drag preview.");
    default:
        return UiPick(
            L"将鼠标悬停在上方任意选项上可查看对应功能说明。灰色选项表示当前组件不支持；点击“确定”保存全部页面，“取消”不生效。",
            L"Hover over any option above to read its description. Grayed items are unavailable on this host; click OK to save all pages or Cancel to discard.");
    }
}
static std::wstring FormatToolsOptionTip(int id,const DialogState* s){
    const int filterSlotIdx=FilterSlotIndexForControlId(id);
    if(filterSlotIdx>=0){
        if(s&&static_cast<size_t>(filterSlotIdx)<s->filterSlots.size()&&!s->filterSlots[static_cast<size_t>(filterSlotIdx)].tip.empty()){
            return s->filterSlots[static_cast<size_t>(filterSlotIdx)].tip;
        }
        return ToolsOptionDescription(id);
    }
    std::wstring text=ToolsOptionDescription(id);
    if(!s)return text;
    const char* modKey=nullptr;
    uint32_t bit=0;
    switch(id){
    case FEATURE_FIRST:    modKey="tonalsmooth";  bit=kTonalSmoothUnifiedMask; break;
    case FEATURE_FIRST+7:  modKey="vhsv";       bit=VhsvModule::Feature; break;
    case FEATURE_FIRST+9:  modKey="flip";       bit=CanvasFlipModule::Feature; break;
    case FEATURE_FIRST+10: modKey="scrollhide";   bit=ScrollbarHideModule::Feature; break;
    case FEATURE_FIRST+11: modKey="mix";          bit=MixPaletteModule::Feature; break;
    case FEATURE_FIRST+12: modKey="blendpreview"; bit=BlendModePreviewModule::Feature; break;
    case FEATURE_FIRST+13: modKey="navpreview";   bit=NavigatorPreviewModule::Feature; break;
    case FEATURE_FIRST+14: modKey="searchpopup";  bit=SearchBoxPopupModule::Feature; break;
    case FEATURE_FIRST+15: modKey="colormix";    bit=ColorMixModule::Feature; break;
    default: break;
    }
    if(modKey&&(s->features.available&bit)==0){
        if(const wchar_t* reason=DegradedModuleStatusReason(modKey)){
            text+=UiPick(L"\r\n当前状态：",L"\r\nStatus: ");
            text+=reason;
        }
    }
    return text;
}
static void SetToolsHoverId(HWND dialog,DialogState* s,int nextId){
    if(!dialog||!s||!IsToolsHoverableId(nextId))return;
    const int filterSlotIdx=FilterSlotIndexForControlId(nextId);
    if(filterSlotIdx>=0&&!s->filterSlots.empty()&&static_cast<size_t>(filterSlotIdx)>=s->filterSlots.size())return;
    if(s->toolsHoverId==nextId)return;
    s->toolsHoverId=nextId;
    if(HWND tip=GetDlgItem(dialog,STATIC_TOOLS_TIP_ID)){
        const std::wstring text=FormatToolsOptionTip(nextId,s);
        SetWindowTextW(tip,text.c_str());
    }
}
static int HitTestToolsOption(const DialogState* s,POINT clientPt){
    if(!s||s->activePage!=SettingsPage::Tools)return 0;
    for(const auto& c:s->controls){
        if(c.page!=static_cast<int>(SettingsPage::Tools)||!IsToolsHoverableId(c.id))continue;
        const int filterSlotIdx=FilterSlotIndexForControlId(c.id);
        if(filterSlotIdx>=0){
            if(c.width<=0)continue;
            if(!s->filterSlots.empty()&&static_cast<size_t>(filterSlotIdx)>=s->filterSlots.size())continue;
        }
        RECT r{s->Scale(c.x),s->Scale(c.y),s->Scale(c.x+c.width),s->Scale(c.y+c.height)};
        if(PtInRect(&r,clientPt))return c.id;
    }
    return 0;
}
static void RefreshToolsHoverFromCursor(HWND dialog,DialogState* s){
    if(!dialog||!s||s->activePage!=SettingsPage::Tools)return;
    POINT pt{};
    if(!GetCursorPos(&pt)||!ScreenToClient(dialog,&pt))return;
    RECT client{};
    if(!GetClientRect(dialog,&client)||!PtInRect(&client,pt))return;
    const int hit=HitTestToolsOption(s,pt);
    if(hit!=0)SetToolsHoverId(dialog,s,hit);
}
static bool IsBrushHoverableId(int id){
    return (id>=ID_BRUSH_MASTER&&id<=ID_BRUSH_PREVIEW_QUEUE)||
           id==ID_BRUSH_VRAM_MIPMAP||id==ID_BRUSH_VRAM_MIPMAP_MODE||
           id==ID_BRUSH_PREDICTIVE||id==ID_BRUSH_NATURAL_MEDIA||id==ID_BRUSH_NATURAL_MEDIA_MODE||
           id==ID_BRUSH_GPU_VRAM;
}
static const wchar_t* BrushOptionDescription(int id){
    switch(id){
    case ID_BRUSH_MASTER:
        return UiPick(
            L"笔刷优化总开关：开启后下方已勾选的加速与引导选项才会启用；关闭时立即停用全部选项，但保留勾选偏好以便下次一键恢复。",
            L"Master Switch: Enables all checked options below. Turning it off immediately disables them while remembering your selections.");
    case ID_BRUSH_CATCHUP:
        return UiPick(
            L"高负载绘制重笔刷时，完整保留鼠标、TabletPC 与 Wintab 数位笔的真实轨迹与高精度压感，松笔后按序补画；液化/套索等非笔刷工具自动停用。",
            L"Preserves full Mouse, TabletPC, and Wintab stylus trajectories & pressure under heavy brush load, catching up smoothly in order. Auto-pauses for non-brush tools.");
    case ID_BRUSH_CATCHUP_GUIDE:
        return UiPick(
            L"控制路径补画时是否通过叠加层实时显示待补画的预览轨迹线；选择“不显示路径”可隐藏预览线，仍完整保留真实轨迹与压感补画。",
            L"Controls whether an overlay previews pending catch-up stroke paths. Choosing \"Hide Guide Path\" hides the line while keeping full trajectory catch-up.");
    case ID_BRUSH_TIP_CURSOR:
        return UiPick(
            L"保留 CSP 原生笔尖轮廓并由硬件光标直接渲染，大幅减少悬停移动时的画布重绘开销，笔尖更跟手；不支持的轮廓自动回退原生显示。",
            L"Renders the native brush tip outline via hardware cursor to cut hover repaint overhead and improve responsiveness. Unsupported outlines fall back safely.");
    case ID_BRUSH_GPU_VRAM:
        return UiPick(
            L"启用显存常驻累加引擎（含普通、纸纹、油画厚涂、水彩湿混色与液化加速），将高频大笔刷留在显存内合成（默认 0-LSB 像素零误差）；支持与 CPU 并行独立开关。",
            L"Enables the VRAM-resident brush accumulator (normal, texture, thick paint, wet watercolor, liquify) with bit-exact 0-LSB default output. Independent of CPU Pool.");
    case ID_BRUSH_OWNED_CPU:
        return UiPick(
            L"启用多核 CPU 并行计算池接管符合条件的回退绘制任务，支持与 GPU 显存加速独立开关；与「行尾批次优化」同时开启时可复用 GPU 笔尖与纸纹。",
            L"Uses a multi-core CPU worker pool for eligible fallback strokes. Independent of GPU VRAM; pairs with Region Tail Batching to reuse uploaded GPU tips & textures.");
    case ID_BRUSH_VRAM_MIPMAP:
        return UiPick(
            L"依赖「GPU 显存加速」：开启 GPU 素材预滤波与清晰采样（近似模式，默认关闭以保持 0-LSB 精确）。可搭配右侧下拉选择“清晰采样（类 PS）”或“标准 Mipmap”。",
            L"Requires GPU VRAM: Enables GPU material pre-filtering & crisp sampling (approx mode; off by default for 0-LSB exactness). Pick Crisp Sampling or Standard Mipmap.");
    case ID_BRUSH_VRAM_MIPMAP_MODE:
        return UiPick(
            L"清晰采样（类 PS）：Lanczos-3 负偏置锐化金字塔 + 5-Tap Catmull-Rom 放大/旋转清晰采样；\r\n标准 Mipmap：仅对 ≥256 px 缩小笔尖启用 Lanczos-3 极速滤波。",
            L"Crisp Sampling: Negative-bias Lanczos-3 pyramid + 5-tap Catmull-Rom upscaling/rotation.\r\nStandard Mipmap: Fast Lanczos-3 filtering for downscaled ≥256 px tips.");
    case ID_BRUSH_DRAWING_OPT:
        return UiPick(
            L"针对高品质渲染路径启用查表加速、纸纹步进优化与零覆盖行快跳，在保持灰度、透明与纹理逐像素一致的前提下提升绘制吞吐。",
            L"Accelerates high-quality brush rendering via LUTs, texture stepping, and empty-row skipping while keeping pixel-identical output.");
    case ID_BRUSH_REGION_TAIL:
        return UiPick(
            L"优化每个渲染区域末尾的小批次行尾计算，并复用已上传的 GPU 笔尖与纸纹纹理；与“CPU 并行加速”同时开启时收益更明显。",
            L"Optimizes small tail batches at the end of each render region and reuses uploaded GPU tip/texture buffers; pairs best with CPU Parallel Pool.");
    case ID_BRUSH_HOVER_DEDUP:
        return UiPick(
            L"在单条悬停消息处理期间，精确去除完全重复的画布局部重绘请求（InvalidateRect），不改变任何输入事件与显示内容。",
            L"Deduplicates identical canvas InvalidateRect calls within a single hover message without altering input events or visual output.");
    case ID_BRUSH_PACING:
        return UiPick(
            L"仅在空移悬停（不落笔）时将高频光标移动触发的精确脏区按 8 ms 合并提交，降低 500–1000Hz 高回报率鼠标的空闲 CPU；落笔立即冲刷。",
            L"Coalesces hover-only dirty rects in 8 ms intervals to lower idle CPU on 500–1000 Hz mice; flushes immediately on pen/mouse down.");
    case ID_BRUSH_DRAG_OPT:
        return UiPick(
            L"使用 Ctrl+Alt+左键拖动实时调整笔刷大小时，精确省略同一消息内完全相同的重复重绘请求，使调笔刷尺寸更顺滑。",
            L"Removes duplicate repaint requests inside the same message during Ctrl+Alt+drag brush resizing for smoother live resize feedback.");
    case ID_BRUSH_PREVIEW_QUEUE:
        return UiPick(
            L"调整笔刷尺寸或参数时按 50 ms 节拍合并连续的笔刷预览刷新队列，减少中途无用预览重算，松手后立即刷新最终状态。",
            L"Batches rapid brush preview updates at 50 ms intervals while adjusting parameters, flushing the final preview immediately upon release.");
    case ID_BRUSH_PREDICTIVE:
        return UiPick(
            L"依赖「路径补画」：高速拖动重笔刷时，在预览笔尖前端叠加约 1 帧运动学预测线段以减轻视觉拖尾（纯预览，不改像素），并在落笔前 3 包过滤压感尖刺防爆点；点“确定”立即生效。",
            L"Requires Path Catch-up: Adds ~1-frame kinematic tip prediction (preview only, no pixel change) and filters initial pen-down pressure spikes. Applies on OK.");
    case ID_BRUSH_NATURAL_MEDIA:
        return UiPick(
            L"依赖「GPU 显存加速」，仅对开启混色的厚涂/油画/水彩笔刷生效（普通笔刷无变化）：改用 OKLab 光学混色减少蓝+黄变灰，并可叠加水彩湿边与纸谷沉淀；点“确定”立即生效。",
            L"Requires GPU VRAM (wet/mixing brushes only): Uses OKLab optical mixing to avoid muddy blends and optionally adds watercolor wet edges & granulation. Applies on OK.");
    case ID_BRUSH_NATURAL_MEDIA_MODE:
        return UiPick(
            L"OKLab + 水彩效果：同时开启光学混色与水彩边缘/纸纹沉淀；\r\nOKLab 光学混色：仅改用光学颜料混色，不叠加湿边；\r\n水彩湿边+纸谷沉淀：保留原生混色，仅叠加湿边与纸谷沉淀。",
            L"OKLab + Watercolor: Optical mixing plus wet edge & granulation.\r\nOKLab Optical Mix: Optical pigment mixing only.\r\nWatercolor Edge: Native mixing plus wet edge & granulation.");
    default:
        return UiPick(
            L"将鼠标悬停在上方任意选项上可查看对应功能说明。开启顶部总开关后勾选的功能才会生效；点击“确定”后立即生效并保存。",
            L"Hover over any option above to read its description. Checked options activate only when the master switch is on; click OK to apply and save.");
    }
}
static void SetBrushHoverId(HWND dialog,DialogState* s,int nextId){
    if(!dialog||!s||!IsBrushHoverableId(nextId))return;
    if(s->brushHoverId==nextId)return;
    s->brushHoverId=nextId;
    if(HWND tip=GetDlgItem(dialog,ID_BRUSH_TIP)){
        SetWindowTextW(tip,BrushOptionDescription(nextId));
    }
}
static int HitTestBrushOption(const DialogState* s,POINT clientPt){
    if(!s||s->activePage!=SettingsPage::BrushOptimize)return 0;
    for(const auto& c:s->controls){
        if(c.page!=static_cast<int>(SettingsPage::BrushOptimize)||!IsBrushHoverableId(c.id))continue;
        RECT r{s->Scale(c.x),s->Scale(c.y),s->Scale(c.x+c.width),s->Scale(c.y+c.height)};
        if(PtInRect(&r,clientPt))return c.id;
    }
    return 0;
}
static void RefreshBrushHoverFromCursor(HWND dialog,DialogState* s){
    if(!dialog||!s||s->activePage!=SettingsPage::BrushOptimize)return;
    if(!s->nativeBrushCombo){
        if(HWND combo=GetDlgItem(dialog,ID_BRUSH_CATCHUP_GUIDE)){
            if(SendMessageW(combo,CB_GETDROPPEDSTATE,0,0)!=0){
                SetBrushHoverId(dialog,s,ID_BRUSH_CATCHUP_GUIDE);
                return;
            }
        }
    }
    if(HWND mipCombo=GetDlgItem(dialog,ID_BRUSH_VRAM_MIPMAP_MODE)){
        if(SendMessageW(mipCombo,CB_GETDROPPEDSTATE,0,0)!=0){
            SetBrushHoverId(dialog,s,ID_BRUSH_VRAM_MIPMAP_MODE);
            return;
        }
    }
    if(HWND natCombo=GetDlgItem(dialog,ID_BRUSH_NATURAL_MEDIA_MODE)){
        if(SendMessageW(natCombo,CB_GETDROPPEDSTATE,0,0)!=0){
            SetBrushHoverId(dialog,s,ID_BRUSH_NATURAL_MEDIA_MODE);
            return;
        }
    }
    POINT pt{};
    if(!GetCursorPos(&pt)||!ScreenToClient(dialog,&pt))return;
    RECT client{};
    if(!GetClientRect(dialog,&client)||!PtInRect(&client,pt))return;
    const int hit=HitTestBrushOption(s,pt);
    if(hit!=0)SetBrushHoverId(dialog,s,hit);
}
static void RefreshBrushOptimizeControls(HWND h,DialogState* s){
    const bool en=s->brushAvailable&&!s->brushBusy;
    const bool subEn=en&&s->brushDraft.master;
    CheckDlgButton(h,ID_BRUSH_MASTER,s->brushDraft.master?BST_CHECKED:BST_UNCHECKED);
    if(HWND masterCtrl=GetDlgItem(h,ID_BRUSH_MASTER)){
        EnableWindow(masterCtrl,en);
        InvalidateRect(masterCtrl,nullptr,FALSE);
    }
    CheckDlgButton(h,ID_BRUSH_CATCHUP,s->brushDraft.catchup?BST_CHECKED:BST_UNCHECKED);
    CheckDlgButton(h,ID_BRUSH_TIP_CURSOR,s->brushDraft.tipCursor?BST_CHECKED:BST_UNCHECKED);
    CheckDlgButton(h,ID_BRUSH_GPU_VRAM,s->brushDraft.gpuVram?BST_CHECKED:BST_UNCHECKED);
    CheckDlgButton(h,ID_BRUSH_OWNED_CPU,s->brushDraft.ownedCpu?BST_CHECKED:BST_UNCHECKED);
    CheckDlgButton(h,ID_BRUSH_VRAM_MIPMAP,(s->brushDraft.vramMipmap!=0u)?BST_CHECKED:BST_UNCHECKED);
    CheckDlgButton(h,ID_BRUSH_DRAWING_OPT,s->brushDraft.drawingOpt?BST_CHECKED:BST_UNCHECKED);
    CheckDlgButton(h,ID_BRUSH_REGION_TAIL,s->brushDraft.regionTail?BST_CHECKED:BST_UNCHECKED);
    CheckDlgButton(h,ID_BRUSH_HOVER_DEDUP,s->brushDraft.hoverDedup?BST_CHECKED:BST_UNCHECKED);
    CheckDlgButton(h,ID_BRUSH_PACING,s->brushDraft.pacing?BST_CHECKED:BST_UNCHECKED);
    CheckDlgButton(h,ID_BRUSH_DRAG_OPT,s->brushDraft.dragOpt?BST_CHECKED:BST_UNCHECKED);
    CheckDlgButton(h,ID_BRUSH_PREVIEW_QUEUE,s->brushDraft.previewQueue?BST_CHECKED:BST_UNCHECKED);
    CheckDlgButton(h,ID_BRUSH_PREDICTIVE,s->brushDraft.predictiveStroke?BST_CHECKED:BST_UNCHECKED);
    CheckDlgButton(h,ID_BRUSH_NATURAL_MEDIA,(s->brushDraft.naturalMediaMode!=0u)?BST_CHECKED:BST_UNCHECKED);
    for(int id:{ID_BRUSH_CATCHUP,ID_BRUSH_TIP_CURSOR,ID_BRUSH_GPU_VRAM,ID_BRUSH_OWNED_CPU,ID_BRUSH_DRAWING_OPT,
                ID_BRUSH_REGION_TAIL,ID_BRUSH_HOVER_DEDUP,ID_BRUSH_PACING,ID_BRUSH_DRAG_OPT,ID_BRUSH_PREVIEW_QUEUE}){
        HWND ctrl=GetDlgItem(h,id);
        EnableWindow(ctrl,subEn);
        InvalidateRect(ctrl,nullptr,FALSE);
    }
    if(HWND predCtrl=GetDlgItem(h,ID_BRUSH_PREDICTIVE)){
        EnableWindow(predCtrl,subEn&&s->brushDraft.catchup&&s->brushPredictiveSupported);
        InvalidateRect(predCtrl,nullptr,FALSE);
    }
    if(HWND natCtrl=GetDlgItem(h,ID_BRUSH_NATURAL_MEDIA)){
        EnableWindow(natCtrl,subEn&&s->brushDraft.gpuVram&&s->brushNaturalMediaSupported);
        InvalidateRect(natCtrl,nullptr,FALSE);
    }
    if(HWND natCombo=GetDlgItem(h,ID_BRUSH_NATURAL_MEDIA_MODE)){
        const uint8_t showNat=(s->brushDraft.naturalMediaMode!=0u)?s->brushDraft.naturalMediaMode:s->brushNaturalMediaLastActiveMode;
        SendMessageW(natCombo,CB_SETCURSEL,NaturalMediaModeToComboIndex(showNat),0);
        EnableWindow(natCombo,subEn&&s->brushDraft.gpuVram&&(s->brushDraft.naturalMediaMode!=0u)&&s->brushNaturalMediaSupported);
        if(s->nativeBrushCombo)ShowWindow(natCombo,SW_HIDE);
        else InvalidateRect(natCombo,nullptr,FALSE);
    }
    if(HWND mipCtrl=GetDlgItem(h,ID_BRUSH_VRAM_MIPMAP)){
        EnableWindow(mipCtrl,subEn&&s->brushDraft.gpuVram&&s->brushMipmapSupported);
        InvalidateRect(mipCtrl,nullptr,FALSE);
    }
    if(HWND mipCombo=GetDlgItem(h,ID_BRUSH_VRAM_MIPMAP_MODE)){
        const uint8_t showMode=(s->brushDraft.vramMipmap!=0u)?s->brushDraft.vramMipmap:s->brushMipmapLastActiveMode;
        const int sel=(s->brushCrispSupported&&showMode>=2u)?0:1;
        SendMessageW(mipCombo,CB_SETCURSEL,sel,0);
        EnableWindow(mipCombo,subEn&&s->brushDraft.gpuVram&&(s->brushDraft.vramMipmap!=0u)&&s->brushMipmapSupported&&s->brushCrispSupported);
        if(s->nativeBrushCombo)ShowWindow(mipCombo,SW_HIDE);
        else InvalidateRect(mipCombo,nullptr,FALSE);
    }
    HWND combo=GetDlgItem(h,ID_BRUSH_CATCHUP_GUIDE);
    if(combo){
        SendMessageW(combo,CB_SETCURSEL,s->brushDraft.catchupShowPath?0:1,0);
        EnableWindow(combo,subEn&&s->brushDraft.catchup);
        if(s->nativeBrushCombo)ShowWindow(combo,SW_HIDE);
        else InvalidateRect(combo,nullptr,FALSE);
    }
    if(s->nativeBrushCombo&&s->onSyncNativeBrushCombo)s->onSyncNativeBrushCombo();
    std::wstring status;
    if(!BrushOptimizeBridge::hostSupported){
        if(const wchar_t* reason=DegradedModuleStatusReason("brushlab")){
            status=std::wstring(UiPick(L"实验性笔刷优化不可用：",L"Brush Optimization unavailable: "))+reason+UiPick(L"。",L".");
        }else{
            status=UiPick(L"当前宿主版本暂未适配实验性笔刷优化。",L"Brush Optimization is not supported on this host build.");
        }
    }
    else if(!s->brushAvailable)status=UiPick(L"未检测到笔刷优化组件（CSP_BrushLab.dll），选项暂不可用。",L"CSP_BrushLab.dll was not detected; options are unavailable.");
    else if(s->brushBusy)status=UiPick(L"当前正在执行诊断记录，请停止后再修改笔刷优化选项。",L"A diagnostic capture is running; stop it before changing options.");
    SetDlgItemTextW(h,ID_BRUSH_STATUS,status.c_str());
}
static bool IsHudHoverableId(int id){
    if(id==ID_HUD_ENABLE||id==ID_HUD_RESET||id==ID_BRUSH_TIP_COLOR)return true;
    if(id>=ID_HUD_MOD_LABEL&&id<=ID_HUD_MOD_HINT)return true;
    if(id>=ID_HUD_ITEM_FIRST&&id<ID_HUD_ITEM_FIRST+static_cast<int>(BrushSizeHudMath::kItemCount))return true;
    if(id>=ID_HUD_ANCHOR_GRID&&id<=ID_HUD_OFFSET_HINT)return true;
    return false;
}
static const wchar_t* HudOptionDescription(int id){
    if(id==ID_HUD_ENABLE){
        return UiPick(
            L"开启后，按住下方勾选的修饰键（默认 Ctrl+Alt）即在参照位置弹出快捷浮窗；关闭后仅通过「清漆层 → 画笔浮窗」菜单或自定义快捷键呼出。",
            L"When enabled, holding the checked modifiers (default Ctrl+Alt) pops up the HUD at the anchor. When off, open it via the menu or shortcut.");
    }
    if(id==ID_BRUSH_TIP_COLOR){
        return UiPick(
            L"按住修饰键唤出画笔浮窗时，隐藏原生与笔尖跟随轮廓，在笔尖原位以当前色填充笔尖纹理并叠加外扩 2px 当前色描边；默认关闭，点“确定”立即生效。",
            L"When opening HUD via modifier hold, previews the live tip texture filled in the active drawing color with a 2 px outline. Default off; applies on OK.");
    }
    if(id>=ID_HUD_MOD_LABEL&&id<=ID_HUD_MOD_SHIFT){
        return UiPick(
            L"勾选要组合触发浮窗的修饰键（支持单键或任意组合，默认 Ctrl+Alt）；全部取消勾选则不响应修饰键，仅用快捷键呼出。",
            L"Choose which modifier keys open the HUD when held (any combination; default Ctrl+Alt). Uncheck all to use shortcut/menu trigger only.");
    }
    if(id==ID_HUD_MOD_HINT){
        return UiPick(
            L"在 CSP「文件 → 快捷键设置 → 主菜单 → 清漆层 → 画笔浮窗」中绑定快捷键，可随时开关常驻浮窗（点画布外、按 Esc 或再次按快捷键关闭）。",
            L"Bind a shortcut under File → Shortcut Settings → Main Menu → CSP Tool PLUS → Brush Quick HUD to toggle a sticky HUD anytime.");
    }
    if(id==ID_HUD_RESET){
        return UiPick(
            L"将触发修饰键、高频调节项、九宫格参照位置与偏移距离恢复为推荐默认值（点击“确定”后生效）。",
            L"Restores trigger modifiers, sliders, 9-point anchor, and offsets to recommended defaults (takes effect on OK).");
    }
    if(id>=ID_HUD_ITEM_FIRST&&id<ID_HUD_ITEM_FIRST+static_cast<int>(BrushSizeHudMath::kItemCount)){
        const auto itemId=static_cast<BrushSizeHudMath::ItemId>(id-ID_HUD_ITEM_FIRST);
        return BrushSizeHudMath::ItemDesc(itemId);
    }
    if(id==ID_HUD_ANCHOR_GRID||id==ID_HUD_ANCHOR_LABEL){
        return UiPick(
            L"仿 CSP「更改画布尺寸」九宫格参照点：点击 9 个方位设置浮窗相对光标的弹出方向（默认右上）；贴近屏幕边缘时自动翻转并钳位在工作区内。",
            L"9-point anchor relative to the cursor (default Top-Right). Automatically flips and clamps inside the monitor work area near screen edges.");
    }
    if(id>=ID_HUD_OFFSET_X_LABEL&&id<=ID_HUD_OFFSET_HINT){
        return UiPick(
            L"直接填写浮窗相对光标的水平/垂直偏移距离（-240–240 px，负值向光标内侧偏移，按 DPI 自动缩放）；居中对齐的轴无需偏移会自动置灰。",
            L"Horizontal/vertical offset from cursor (-240 to 240 px, DPI-scaled; negative shifts inward). Centered axes are disabled automatically.");
    }
    return UiPick(
        L"按住已设修饰键（默认 Ctrl+Alt）或通过「清漆层 → 画笔浮窗」快捷键弹出参数浮窗。悬停上方各项可查看说明；不支持的属性会自动隐藏。",
        L"Hold your modifiers (default Ctrl+Alt) or use the menu shortcut to open the HUD. Hover any item above for details; unsupported props auto-hide.");
}
static void SetHudHoverId(HWND dialog,DialogState* s,int nextId){
    if(!dialog||!s||!IsHudHoverableId(nextId))return;
    if(s->hudHoverId==nextId)return;
    s->hudHoverId=nextId;
    if(HWND tip=GetDlgItem(dialog,ID_HUD_TIP)){
        SetWindowTextW(tip,HudOptionDescription(nextId));
    }
}
static int HitTestHudOption(const DialogState* s,POINT clientPt){
    if(!s||s->activePage!=SettingsPage::BrushSizeHud)return 0;
    for(const auto& c:s->controls){
        if(c.page!=static_cast<int>(SettingsPage::BrushSizeHud)||!IsHudHoverableId(c.id))continue;
        RECT r{s->Scale(c.x),s->Scale(c.y),s->Scale(c.x+c.width),s->Scale(c.y+c.height)};
        if(PtInRect(&r,clientPt))return c.id;
    }
    return 0;
}
static void RefreshHudHoverFromCursor(HWND dialog,DialogState* s){
    if(!dialog||!s||s->activePage!=SettingsPage::BrushSizeHud)return;
    POINT pt{};
    if(!GetCursorPos(&pt)||!ScreenToClient(dialog,&pt))return;
    RECT client{};
    if(!GetClientRect(dialog,&client)||!PtInRect(&client,pt))return;
    const int hit=HitTestHudOption(s,pt);
    if(hit!=0)SetHudHoverId(dialog,s,hit);
}
static void RefreshBrushSizeHudControls(HWND h,DialogState* s,bool syncEditText=false){
    const bool avail=s->hudAvailable;
    const bool modEn=avail&&s->hudDraft.enabled;
    const bool subEn=avail;
    const auto anchor=s->hudDraft.anchor;
    const bool useX=BrushSizeHudMath::AnchorUsesOffsetX(anchor);
    const bool useY=BrushSizeHudMath::AnchorUsesOffsetY(anchor);

    CheckDlgButton(h,ID_HUD_ENABLE,s->hudDraft.enabled?BST_CHECKED:BST_UNCHECKED);
    if(HWND enCtrl=GetDlgItem(h,ID_HUD_ENABLE)){
        EnableWindow(enCtrl,avail);
        InvalidateRect(enCtrl,nullptr,FALSE);
    }
    if(HWND rstCtrl=GetDlgItem(h,ID_HUD_RESET)){
        EnableWindow(rstCtrl,avail);
        InvalidateRect(rstCtrl,nullptr,FALSE);
    }
    if(HWND modLbl=GetDlgItem(h,ID_HUD_MOD_LABEL)){
        EnableWindow(modLbl,modEn);
        InvalidateRect(modLbl,nullptr,FALSE);
    }
    if(HWND modHint=GetDlgItem(h,ID_HUD_MOD_HINT)){
        EnableWindow(modHint,avail);
        InvalidateRect(modHint,nullptr,FALSE);
    }
    const struct { int id; uint32_t bit; } modChecks[3]={
        {ID_HUD_MOD_CTRL, BrushSizeHudMath::kModCtrl},
        {ID_HUD_MOD_ALT,  BrushSizeHudMath::kModAlt},
        {ID_HUD_MOD_SHIFT,BrushSizeHudMath::kModShift},
    };
    for(const auto& mc:modChecks){
        CheckDlgButton(h,mc.id,(s->hudDraft.triggerMods&mc.bit)!=0u?BST_CHECKED:BST_UNCHECKED);
        if(HWND ctrl=GetDlgItem(h,mc.id)){
            EnableWindow(ctrl,modEn);
            InvalidateRect(ctrl,nullptr,FALSE);
        }
    }
    CheckDlgButton(h,ID_BRUSH_TIP_COLOR,s->hudDraft.tipColorPreview?BST_CHECKED:BST_UNCHECKED);
    if(HWND tipColorCtrl=GetDlgItem(h,ID_BRUSH_TIP_COLOR)){
        EnableWindow(tipColorCtrl,avail);
        InvalidateRect(tipColorCtrl,nullptr,FALSE);
    }
    for(size_t i=0;i<BrushSizeHudMath::kItemCount;++i){
        const int id=ID_HUD_ITEM_FIRST+static_cast<int>(i);
        const bool checked=(s->hudDraft.itemMask&BrushSizeHudMath::ItemBit(static_cast<BrushSizeHudMath::ItemId>(i)))!=0;
        CheckDlgButton(h,id,checked?BST_CHECKED:BST_UNCHECKED);
        if(HWND ctrl=GetDlgItem(h,id)){
            EnableWindow(ctrl,subEn);
            InvalidateRect(ctrl,nullptr,FALSE);
        }
    }
    wchar_t anchorText[80]{};
    swprintf_s(anchorText,UiPick(L"参照位置：%s（%s）",L"Anchor: %s (%s)"),
        BrushSizeHudMath::AnchorShortLabel(anchor),
        BrushSizeHudMath::AnchorDetailLabel(anchor));
    SetDlgItemTextW(h,ID_HUD_ANCHOR_LABEL,anchorText);
    SetDlgItemTextW(h,ID_HUD_OFFSET_X_LABEL,BrushSizeHudMath::AnchorOffsetXLabel(anchor));
    SetDlgItemTextW(h,ID_HUD_OFFSET_Y_LABEL,BrushSizeHudMath::AnchorOffsetYLabel(anchor));

    if(syncEditText){
        wchar_t bufX[16]{},bufY[16]{};
        swprintf_s(bufX,L"%d",s->hudDraft.offsetX);
        swprintf_s(bufY,L"%d",s->hudDraft.offsetY);
        const bool prevInit=s->initializing;
        s->initializing=true;
        SetDlgItemTextW(h,ID_HUD_OFFSET_X_EDIT,bufX);
        SetDlgItemTextW(h,ID_HUD_OFFSET_Y_EDIT,bufY);
        s->initializing=prevInit;
        if(s->nativeEditBoxes&&s->onSetNativeEditText){
            s->onSetNativeEditText(ID_HUD_OFFSET_X_EDIT,bufX);
            s->onSetNativeEditText(ID_HUD_OFFSET_Y_EDIT,bufY);
        }
    }

    if(HWND grid=GetDlgItem(h,ID_HUD_ANCHOR_GRID)){
        EnableWindow(grid,subEn);
        InvalidateRect(grid,nullptr,FALSE);
    }
    for(int id:{ID_HUD_ANCHOR_LABEL,ID_HUD_OFFSET_HINT}){
        if(HWND ctrl=GetDlgItem(h,id)){
            EnableWindow(ctrl,subEn);
            InvalidateRect(ctrl,nullptr,FALSE);
        }
    }
    for(int id:{ID_HUD_OFFSET_X_LABEL,ID_HUD_OFFSET_X_EDIT,ID_HUD_OFFSET_X_UNIT}){
        if(HWND ctrl=GetDlgItem(h,id)){
            EnableWindow(ctrl,subEn&&useX);
            InvalidateRect(ctrl,nullptr,FALSE);
        }
    }
    for(int id:{ID_HUD_OFFSET_Y_LABEL,ID_HUD_OFFSET_Y_EDIT,ID_HUD_OFFSET_Y_UNIT}){
        if(HWND ctrl=GetDlgItem(h,id)){
            EnableWindow(ctrl,subEn&&useY);
            InvalidateRect(ctrl,nullptr,FALSE);
        }
    }
    if(s->nativeEditBoxes){
        if(HWND ex=GetDlgItem(h,ID_HUD_OFFSET_X_EDIT))ShowWindow(ex,SW_HIDE);
        if(HWND ey=GetDlgItem(h,ID_HUD_OFFSET_Y_EDIT))ShowWindow(ey,SW_HIDE);
        if(!s->initializing&&s->onSyncNativeEdits)s->onSyncNativeEdits();
    }
    std::wstring status;
    if(!avail){
        if(const wchar_t* reason=DegradedModuleStatusReason("brushsizehud")){
            status=std::wstring(UiPick(L"画笔浮窗暂不可用：",L"Brush Quick HUD unavailable: "))+reason+UiPick(L"。",L".");
        }else{
            status=UiPick(L"当前宿主版本暂未适配画笔浮窗模块。",L"Brush Quick HUD is not supported on this host build.");
        }
    }else if((s->hudDraft.itemMask&BrushSizeHudMath::kAllItemsMask)==0){
        status=UiPick(L"提示：尚未勾选任何调节项，呼出时不会弹出空白浮窗。",L"Note: No sliders checked; an empty HUD will not open.");
    }else if(!s->hudDraft.enabled||(s->hudDraft.triggerMods&BrushSizeHudMath::kAllTriggerModsMask)==0u){
        status=UiPick(L"当前不响应修饰键，仅通过「清漆层 → 画笔浮窗」菜单或快捷键呼出。",L"Modifier hold disabled; open via plugin menu or shortcut only.");
    }
    SetDlgItemTextW(h,ID_HUD_STATUS,status.c_str());
}
static void SwitchSettingsPage(HWND h,DialogState* s,SettingsPage nextPage,bool notifyNativeList=false){
    const int target=static_cast<int>(nextPage);
    if(target<0||target>static_cast<int>(SettingsPage::BrushSizeHud))return;
    s->activePage=nextPage;
    if(HWND tTip=GetDlgItem(h,STATIC_TOOLS_TIP_ID)){
        const std::wstring text=FormatToolsOptionTip(s->toolsHoverId,s);
        SetWindowTextW(tTip,text.c_str());
    }
    if(HWND tip=GetDlgItem(h,ID_BRUSH_TIP))SetWindowTextW(tip,BrushOptionDescription(s->brushHoverId));
    if(HWND hTip=GetDlgItem(h,ID_HUD_TIP))SetWindowTextW(hTip,HudOptionDescription(s->hudHoverId));
    for(const auto& c:s->controls){
        if(!IsWindow(c.window))continue;
        if(c.page==-1)continue;
        const bool hideForNativeOverlay=
            (IsBrushComboBoxId(c.id)&&s->nativeBrushCombo)||
            ((c.id==ID_FLIP_HOLD_INTERVAL||c.id==FORMAT_ID||
              c.id==ID_HUD_OFFSET_X_EDIT||c.id==ID_HUD_OFFSET_Y_EDIT)&&s->nativeEditBoxes);
        const int filterSlotIdx=FilterSlotIndexForControlId(c.id);
        const bool hideInactiveFilterSlot=(filterSlotIdx>=0&&!s->filterSlots.empty()&&static_cast<size_t>(filterSlotIdx)>=s->filterSlots.size());
        ShowWindow(c.window,(!hideForNativeOverlay&&!hideInactiveFilterSlot&&c.page==target)?SW_SHOW:SW_HIDE);
    }
    if(s->sidebar)InvalidateRect(s->sidebar,nullptr,FALSE);
    if(notifyNativeList&&s->nativeHosted&&s->onPageSelectedByCode)s->onPageSelectedByCode(nextPage);
    InvalidateRect(h,nullptr,FALSE);
    if(nextPage==SettingsPage::LayerLabel)RefreshLayerLabelControls(h,s);
    else if(nextPage==SettingsPage::WorkTime)RefreshWorkTimePreview(h,s);
    else if(nextPage==SettingsPage::History)RefreshHistoryControls(h,s);
    else if(nextPage==SettingsPage::BrushOptimize)RefreshBrushOptimizeControls(h,s);
    else if(nextPage==SettingsPage::BrushSizeHud)RefreshBrushSizeHudControls(h,s);
    const bool alreadySynced=(nextPage==SettingsPage::BrushOptimize&&s->nativeBrushCombo)||
                             ((nextPage==SettingsPage::WorkTime||nextPage==SettingsPage::BrushSizeHud)&&s->nativeEditBoxes);
    if(!alreadySynced){
        if(s->nativeBrushCombo&&s->onSyncNativeBrushCombo)s->onSyncNativeBrushCombo();
        else if(s->nativeEditBoxes&&s->onSyncNativeEdits)s->onSyncNativeEdits();
    }
}

static void PaintSidebar(HWND hwnd,HDC dc,DialogState* s){
    RECT rc{};GetClientRect(hwnd,&rc);
    if(rc.right<=0||rc.bottom<=0)return;
    HDC mem=CreateCompatibleDC(dc);
    HBITMAP bmp=mem?CreateCompatibleBitmap(dc,rc.right,rc.bottom):nullptr;
    HDC target=(mem&&bmp)?mem:dc;
    HGDIOBJ oldBmp=(mem&&bmp)?SelectObject(mem,bmp):nullptr;

    FillRect(target,&rc,s->body);
    auto oldFont=SelectObject(target,s->font);
    SetBkMode(target,TRANSPARENT);

    const int rowH=s->Scale(28);
    const int topPad=s->Scale(4);
    const int padX=s->Scale(12);
    for(int i=0;i<kVisibleSidebarTabCount;++i){
        RECT row{1,topPad+i*rowH,rc.right-1,topPad+(i+1)*rowH};
        const bool selected=(kVisibleSidebarTabs[i].page==s->activePage);
        const bool hot=(!selected&&i==s->sidebarHot);
        if(selected){
            HBRUSH br=CreateSolidBrush(s->accent);
            FillRect(target,&row,br);
            DeleteObject(br);
            SetTextColor(target,AccentTextColor(s->accent));
        }else{
            if(hot){
                HBRUSH br=CreateSolidBrush(BlendRgb(s->content,s->control,1,3));
                FillRect(target,&row,br);
                DeleteObject(br);
            }
            SetTextColor(target,s->text);
        }
        RECT textRc=row;
        textRc.left+=padX;
        textRc.right-=s->Scale(6);
        DrawTextW(target,SidebarTabLabel(i),-1,&textRc,DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS);
        if(selected&&GetFocus()==hwnd&&!(SendMessageW(hwnd,WM_QUERYUISTATE,0,0)&UISF_HIDEFOCUS)){
            RECT focusRc=row;
            InflateRect(&focusRc,-2,-2);
            DrawFocusRect(target,&focusRc);
        }
    }
    SelectObject(target,oldFont);
    HBRUSH edge=CreateSolidBrush(s->border);
    FrameRect(target,&rc,edge);
    DeleteObject(edge);

    if(mem&&bmp){BitBlt(dc,0,0,rc.right,rc.bottom,mem,0,0,SRCCOPY);SelectObject(mem,oldBmp);}
    if(bmp)DeleteObject(bmp);
    if(mem)DeleteDC(mem);
}
static LRESULT CALLBACK SidebarProc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp){
    auto* s=reinterpret_cast<DialogState*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if(msg==WM_NCCREATE){
        auto* cs=reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    if(!s)return DefWindowProcW(hwnd,msg,wp,lp);
    auto hitIndex=[&](int y)->int{
        const int topPad=s->Scale(4);
        const int rowH=s->Scale(28);
        if(y<topPad||rowH<=0)return -1;
        const int idx=(y-topPad)/rowH;
        return (idx>=0&&idx<GetUnifiedDialogMetrics().pageCount)?idx:-1;
    };
    switch(msg){
    case WM_ERASEBKGND:return 1;
    case WM_PAINT:{PAINTSTRUCT ps{};HDC dc=BeginPaint(hwnd,&ps);PaintSidebar(hwnd,dc,s);EndPaint(hwnd,&ps);return 0;}
    case WM_PRINTCLIENT:PaintSidebar(hwnd,reinterpret_cast<HDC>(wp),s);return 0;
    case WM_MOUSEMOVE:{
        const int idx=hitIndex(GET_Y_LPARAM(lp));
        if(idx!=s->sidebarHot){
            s->sidebarHot=idx;
            TRACKMOUSEEVENT tme{sizeof(tme),TME_LEAVE,hwnd,0};
            TrackMouseEvent(&tme);
            InvalidateRect(hwnd,nullptr,FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if(s->sidebarHot!=-1){s->sidebarHot=-1;InvalidateRect(hwnd,nullptr,FALSE);}
        return 0;
    case WM_LBUTTONDOWN:{
        SetFocus(hwnd);
        const int idx=hitIndex(GET_Y_LPARAM(lp));
        if(idx>=0){
            const SettingsPage targetPage=PageForSidebarIndex(idx);
            if(targetPage!=s->activePage){
                SwitchSettingsPage(GetParent(hwnd),s,targetPage);
            }
        }
        return 0;
    }
    case WM_KEYDOWN:{
        int cur=SidebarIndexForPage(s->activePage);
        if(cur<0)cur=0;
        const int n=kVisibleSidebarTabCount;
        int next=cur;
        if(wp==VK_UP)next=(cur>0)?cur-1:cur;
        else if(wp==VK_DOWN)next=(cur+1<n)?cur+1:cur;
        else if(wp==VK_HOME)next=0;
        else if(wp==VK_END)next=n-1;
        else break;
        const SettingsPage targetPage=PageForSidebarIndex(next);
        if(targetPage!=s->activePage)SwitchSettingsPage(GetParent(hwnd),s,targetPage);
        return 0;
    }
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
    case WM_UPDATEUISTATE:
        InvalidateRect(hwnd,nullptr,FALSE);
        return 0;
    case WM_GETDLGCODE:
        return DLGC_WANTARROWS;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}
static void EnsureSidebarClassRegistered(){
    static bool registered=false;
    if(registered)return;
    WNDCLASSW wc{};
    wc.style=CS_HREDRAW|CS_VREDRAW;
    wc.lpfnWndProc=SidebarProc;
    wc.hInstance=instance;
    wc.hCursor=LoadCursorW(nullptr,MAKEINTRESOURCEW(32512));
    wc.lpszClassName=kSidebarClass;
    if(RegisterClassW(&wc)||GetLastError()==ERROR_CLASS_ALREADY_EXISTS)registered=true;
}

static bool ForwardNativeDialogKey(DialogState* s,WPARAM wp,LPARAM lp,bool allowEnter);

// CSP "更改画布尺寸" 3x3 nine-grid anchor reference selector for BrushSizeHud placement.
static constexpr wchar_t kHudAnchorGridClass[]=L"CspToolPlusHudAnchorGrid";
static void PaintHudAnchorGrid(HWND hwnd,HDC dc,DialogState* s){
    RECT rc{};GetClientRect(hwnd,&rc);
    const int w=rc.right-rc.left,h=rc.bottom-rc.top;
    if(w<=4||h<=4)return;
    HDC mem=CreateCompatibleDC(dc);
    HBITMAP bmp=mem?CreateCompatibleBitmap(dc,w,h):nullptr;
    HDC target=(mem&&bmp)?mem:dc;
    HGDIOBJ oldBmp=(mem&&bmp)?SelectObject(mem,bmp):nullptr;

    const bool enabled=IsWindowEnabled(hwnd)!=FALSE;
    const int selected=static_cast<int>(s->hudDraft.anchor);
    const int hover=enabled?s->hudGridHoverCell:-1;

    HBRUSH bgBr=CreateSolidBrush(enabled?s->content:s->pageBg);
    FillRect(target,&rc,bgBr);
    DeleteObject(bgBr);

    const int innerL=1,innerT=1,innerW=w-2,innerH=h-2;
    auto cellRect=[&](int col,int row)->RECT{
        const int x0=innerL+(innerW*col)/3;
        const int x1=innerL+(innerW*(col+1))/3;
        const int y0=innerT+(innerH*row)/3;
        const int y1=innerT+(innerH*(row+1))/3;
        return RECT{x0,y0,x1,y1};
    };

    for(int row=0;row<3;++row){
        for(int col=0;col<3;++col){
            const int idx=row*3+col;
            RECT cr=cellRect(col,row);
            const bool isSel=(idx==selected);
            const bool isHot=(!isSel&&idx==hover);
            COLORREF fillCol=enabled?s->content:s->pageBg;
            if(isSel){
                fillCol=enabled?s->accent:BlendRgb(s->pageBg,s->border,1,2);
            }else if(isHot){
                fillCol=BlendRgb(s->content,s->accent,1,3);
            }
            HBRUSH cBr=CreateSolidBrush(fillCol);
            FillRect(target,&cr,cBr);
            DeleteObject(cBr);

            const int cx=(cr.left+cr.right)/2;
            const int cy=(cr.top+cr.bottom)/2;
            if(isSel){
                // Crisp solid reference square inside the selected anchor cell.
                const int half=(std::max)(2,s->Scale(3));
                RECT dot{cx-half,cy-half,cx+half+1,cy+half+1};
                HBRUSH dBr=CreateSolidBrush(enabled?AccentTextColor(s->accent):s->muted);
                FillRect(target,&dot,dBr);
                DeleteObject(dBr);
            }else if(idx==4){
                // Subtle center crosshair representing cursor position when another cell is selected.
                const int arm=(std::max)(2,s->Scale(3));
                HPEN pen=CreatePen(PS_SOLID,1,enabled?s->muted:BlendRgb(s->pageBg,s->border,1,2));
                HGDIOBJ op=SelectObject(target,pen);
                MoveToEx(target,cx-arm,cy,nullptr);LineTo(target,cx+arm+1,cy);
                MoveToEx(target,cx,cy-arm,nullptr);LineTo(target,cx,cy+arm+1);
                SelectObject(target,op);
                DeleteObject(pen);
            }else{
                // Subtle reference dot in unselected directional cells.
                const int half=(std::max)(1,s->Scale(1));
                RECT pip{cx-half,cy-half,cx+half,cy+half};
                HBRUSH pBr=CreateSolidBrush(enabled?BlendRgb(s->content,s->muted,2,3):BlendRgb(s->pageBg,s->border,1,2));
                FillRect(target,&pip,pBr);
                DeleteObject(pBr);
            }
        }
    }

    // Crisp 1px internal 3x3 grid dividers matching CSP Change Canvas Size reference box.
    HPEN gridPen=CreatePen(PS_SOLID,1,enabled?s->border:BlendRgb(s->pageBg,s->border,1,2));
    HGDIOBJ oldPen=SelectObject(target,gridPen);
    for(int k=1;k<=2;++k){
        const int gx=innerL+(innerW*k)/3;
        const int gy=innerT+(innerH*k)/3;
        MoveToEx(target,gx,1,nullptr);LineTo(target,gx,h-1);
        MoveToEx(target,1,gy,nullptr);LineTo(target,w-1,gy);
    }
    SelectObject(target,oldPen);
    DeleteObject(gridPen);

    // Outer 1px frame (accented when keyboard-focused).
    const bool focused=(GetFocus()==hwnd);
    HBRUSH edge=CreateSolidBrush(enabled&&focused?s->accent:s->border);
    FrameRect(target,&rc,edge);
    DeleteObject(edge);

    if(mem&&bmp){BitBlt(dc,0,0,w,h,mem,0,0,SRCCOPY);SelectObject(mem,oldBmp);}
    if(bmp)DeleteObject(bmp);
    if(mem)DeleteDC(mem);
}
static LRESULT CALLBACK HudAnchorGridProc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp){
    auto* s=reinterpret_cast<DialogState*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if(msg==WM_NCCREATE){
        auto* cs=reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    if(!s)return DefWindowProcW(hwnd,msg,wp,lp);
    auto hitCell=[&](int x,int y)->int{
        RECT rc{};GetClientRect(hwnd,&rc);
        const int w=rc.right-rc.left,h=rc.bottom-rc.top;
        if(w<=2||h<=2||x<0||y<0||x>=w||y>=h)return -1;
        const int col=std::clamp((x-1)*3/(std::max)(1,w-2),0,2);
        const int row=std::clamp((y-1)*3/(std::max)(1,h-2),0,2);
        return row*3+col;
    };
    auto selectCell=[&](int cell){
        if(cell<0||cell>=9)return;
        const auto next=static_cast<BrushSizeHudMath::AnchorPos>(cell);
        if(s->hudDraft.anchor!=next){
            s->hudDraft.anchor=next;
            RefreshBrushSizeHudControls(GetParent(hwnd),s);
        }
        InvalidateRect(hwnd,nullptr,FALSE);
    };
    switch(msg){
    case WM_ERASEBKGND:return 1;
    case WM_PAINT:{PAINTSTRUCT ps{};HDC dc=BeginPaint(hwnd,&ps);PaintHudAnchorGrid(hwnd,dc,s);EndPaint(hwnd,&ps);return 0;}
    case WM_SETCURSOR:
        if(LOWORD(lp)==HTCLIENT){
            SetCursor(LoadCursorW(nullptr,MAKEINTRESOURCEW(IsWindowEnabled(hwnd)?32649:32512)));
            return TRUE;
        }
        break;
    case WM_MOUSEMOVE:{
        SetHudHoverId(GetParent(hwnd),s,ID_HUD_ANCHOR_GRID);
        if(IsWindowEnabled(hwnd)){
            TRACKMOUSEEVENT tme{sizeof(tme),TME_LEAVE,hwnd,0};
            TrackMouseEvent(&tme);
            const int cell=hitCell(GET_X_LPARAM(lp),GET_Y_LPARAM(lp));
            if(cell!=s->hudGridHoverCell){s->hudGridHoverCell=cell;InvalidateRect(hwnd,nullptr,FALSE);}
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if(s->hudGridHoverCell!=-1){s->hudGridHoverCell=-1;InvalidateRect(hwnd,nullptr,FALSE);}
        return 0;
    case WM_LBUTTONDOWN:{
        if(!IsWindowEnabled(hwnd))return 0;
        SetFocus(hwnd);
        const int cell=hitCell(GET_X_LPARAM(lp),GET_Y_LPARAM(lp));
        selectCell(cell);
        return 0;
    }
    case WM_KEYDOWN:{
        if(ForwardNativeDialogKey(s,wp,lp,true))return 0;
        if(!IsWindowEnabled(hwnd))return 0;
        int col=BrushSizeHudMath::AnchorCol(s->hudDraft.anchor);
        int row=BrushSizeHudMath::AnchorRow(s->hudDraft.anchor);
        if(wp==VK_LEFT)col=(std::max)(0,col-1);
        else if(wp==VK_RIGHT)col=(std::min)(2,col+1);
        else if(wp==VK_UP)row=(std::max)(0,row-1);
        else if(wp==VK_DOWN)row=(std::min)(2,row+1);
        else break;
        selectCell(row*3+col);
        return 0;
    }
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
    case WM_ENABLE:
        InvalidateRect(hwnd,nullptr,FALSE);
        return 0;
    case WM_GETDLGCODE:
        return DLGC_WANTARROWS;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}
static void EnsureHudAnchorGridClassRegistered(){
    static bool registered=false;
    if(registered)return;
    WNDCLASSW wc{};
    wc.style=CS_HREDRAW|CS_VREDRAW;
    wc.lpfnWndProc=HudAnchorGridProc;
    wc.hInstance=instance;
    wc.hCursor=LoadCursorW(nullptr,MAKEINTRESOURCEW(32512));
    wc.lpszClassName=kHudAnchorGridClass;
    if(RegisterClassW(&wc)||GetLastError()==ERROR_CLASS_ALREADY_EXISTS)registered=true;
}

static bool ForwardNativeDialogKey(DialogState* s,WPARAM wp,LPARAM lp,bool allowEnter){
    if(!s||!s->nativeHosted||!s->nativeFrameHwnd||!IsWindow(s->nativeFrameHwnd))return false;
    if(wp==VK_ESCAPE){
        SetFocus(s->nativeFrameHwnd);
        PostMessageW(s->nativeFrameHwnd,WM_KEYDOWN,VK_ESCAPE,lp);
        return true;
    }
    if(allowEnter&&wp==VK_RETURN&&s->okAllowed){
        SetFocus(s->nativeFrameHwnd);
        PostMessageW(s->nativeFrameHwnd,WM_KEYDOWN,VK_RETURN,lp);
        return true;
    }
    return false;
}
static LRESULT CALLBACK NativeKeyForwardProc(HWND h,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data){
    auto* s=reinterpret_cast<DialogState*>(data);
    if(msg==WM_NCDESTROY){RemoveWindowSubclass(h,NativeKeyForwardProc,id);return DefSubclassProc(h,msg,wp,lp);}
    if(s&&GetDlgCtrlID(h)==ID_FLIP_HOLD_INTERVAL){
        if(msg==WM_MOUSEMOVE){
            if(!s->editHoverTracked){
                s->editHoverTracked=true;
                TRACKMOUSEEVENT tme{sizeof(tme),TME_LEAVE,h,0};
                TrackMouseEvent(&tme);
            }
            if(s->activePage==SettingsPage::Tools)SetToolsHoverId(GetParent(h),s,ID_FLIP_HOLD_INTERVAL);
        }else if(msg==WM_MOUSELEAVE){
            s->editHoverTracked=false;
            if(s->activePage==SettingsPage::Tools)RefreshToolsHoverFromCursor(GetParent(h),s);
        }
    }
    if(msg==WM_KEYDOWN){
        wchar_t cls[32]{};GetClassNameW(h,cls,32);
        const bool isEdit=_wcsicmp(cls,L"Edit")==0;
        if(ForwardNativeDialogKey(s,wp,lp,isEdit))return 0;
    }
    return DefSubclassProc(h,msg,wp,lp);
}

static void DrawButton(DRAWITEMSTRUCT* d,DialogState* s){
    HDC dc=d->hDC;RECT r=d->rcItem;bool enabled=(d->itemState&ODS_DISABLED)==0;
    const bool isSepBtn=(d->CtlID>=ID_LL_SEP_FIRST&&d->CtlID<ID_LL_SEP_FIRST+static_cast<UINT>(LayerLabel::kSeparatorCount));
    const bool isSepActive=isSepBtn&&(static_cast<int>(d->CtlID-ID_LL_SEP_FIRST)==static_cast<int>(s->layerDraft.separator));
    const bool isInnerBtn=isSepBtn||d->CtlID==DEFAULT_ID||d->CtlID==ID_LL_RESET||d->CtlID==ID_LL_MOVE_LEFT||d->CtlID==ID_LL_MOVE_RIGHT||d->CtlID==ID_LL_MOVE_UP||d->CtlID==ID_LL_MOVE_DOWN;
    COLORREF normal=isInnerBtn?s->control:ThemeColor(CONTROL_COLOR,s->control);
    COLORREF fill=d->CtlID==IDCLOSE?s->caption:((d->itemState&ODS_SELECTED)?(isInnerBtn?InsetThemeColor(31,normal):ThemeColor(d->CtlID==IDOK?0x228:0x174,normal)):((d->CtlID==IDOK||isSepActive)&&enabled?s->accent:normal));
    HBRUSH bg=CreateSolidBrush(fill);FillRect(dc,&r,bg);DeleteObject(bg);
    if(d->CtlID!=IDCLOSE){HBRUSH edge=CreateSolidBrush(isSepActive&&enabled?s->accent:s->border);FrameRect(dc,&r,edge);DeleteObject(edge);}
    SetBkMode(dc,TRANSPARENT);
    SetTextColor(dc,enabled?((d->CtlID==IDOK||isSepActive)?AccentTextColor(s->accent):s->text):s->muted);
    auto prev=SelectObject(dc,s->font);
    wchar_t title[80];GetWindowTextW(d->hwndItem,title,80);if(d->CtlID!=IDCLOSE)DrawTextW(dc,title,-1,&r,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
    if(d->itemState&ODS_FOCUS){InflateRect(&r,-4,-4);DrawFocusRect(dc,&r);}SelectObject(dc,prev);
}
static RECT ScaledAbsRect(DialogState* s,int absX,int absY,int w,int h){return {s->Scale(absX),s->Scale(absY),s->Scale(absX+w),s->Scale(absY+h)};}
static RECT ScaledPageRect(DialogState* s,int localX,int localY,int w,int h){
    return ScaledAbsRect(s,s->pageMetrics.originX+localX,s->pageMetrics.originY+localY,w,h);
}
static void DrawPageGroup(HDC dc,DialogState* s,int localX,int localY,int w,int h,const wchar_t* title){
    RECT r=ScaledPageRect(s,localX,localY+7,w,h-7);HBRUSH edge=CreateSolidBrush(s->border);FrameRect(dc,&r,edge);DeleteObject(edge);
    SIZE size{};GetTextExtentPoint32W(dc,title,lstrlenW(title),&size);
    RECT caption=ScaledPageRect(s,localX+8,localY,0,18);caption.right=caption.left+size.cx+s->Scale(8);
    FillRect(dc,&caption,s->body);caption.left+=s->Scale(4);SetBkMode(dc,TRANSPARENT);SetTextColor(dc,s->text);
    DrawTextW(dc,title,-1,&caption,DT_LEFT|DT_SINGLELINE|DT_VCENTER);
}
static void DrawPreview(DRAWITEMSTRUCT* d,DialogState* s){
    RECT r=d->rcItem;FillRect(d->hDC,&r,s->nativeHosted?s->inset:s->bg);HBRUSH edge=CreateSolidBrush(s->border);FrameRect(d->hDC,&r,edge);DeleteObject(edge);
    InflateRect(&r,-s->Scale(8),-s->Scale(2));SetBkMode(d->hDC,TRANSPARENT);SetTextColor(d->hDC,s->text);
    auto previous=SelectObject(d->hDC,s->previewFont);wchar_t text[256];GetWindowTextW(d->hwndItem,text,256);
    DrawTextW(d->hDC,text,-1,&r,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS|DT_NOPREFIX);SelectObject(d->hDC,previous);
}
// Retain Win32 keyboard/accessibility behavior. All box/tick pixels are produced
// by CSP's PWCheckBox painter, including disabled, pressed and hover states.
static void DrawCheck(HWND h,HDC dc,DialogState* s){
    RECT r;GetClientRect(h,&r);FillRect(dc,&r,s->body);
    bool enabled=IsWindowEnabled(h)!=FALSE,checked=SendMessageW(h,BM_GETCHECK,0,0)==BST_CHECKED;
    int side=s->Scale(16),top=(r.bottom-side)/2;
    bool pressed=(SendMessageW(h,BM_GETSTATE,0,0)&BST_PUSHED)!=0;
    bool hot=s->hotCheck==h;
    auto& pixels=s->checks[(enabled?1:0)|(checked?2:0)|(hot?4:0)|(pressed?8:0)];
    if(nativeSkinReady&&pixels.empty())NativeSkin::CheckboxPixels(side,enabled,checked,hot,pressed,s->pageBg,pixels);
    if(!pixels.empty()){
        NativeSkin::Blit(dc,0,top,side,side,pixels);
    }else{
        RECT box{0,top,side,top+side};
        const COLORREF boxFill=enabled?(pressed?s->content:(hot?BlendRgb(s->control,s->text,1,12):s->control)):BlendRgb(s->pageBg,s->control,1,2);
        HBRUSH fillBr=CreateSolidBrush(boxFill);
        FillRect(dc,&box,fillBr);
        DeleteObject(fillBr);
        HBRUSH edgeBr=CreateSolidBrush(enabled&&hot?s->accent:s->border);
        FrameRect(dc,&box,edgeBr);
        DeleteObject(edgeBr);
        if(checked){
            HPEN pen=CreatePen(PS_SOLID,(std::max)(1,s->Scale(2)),enabled?s->text:s->muted);
            HGDIOBJ oldPen=SelectObject(dc,pen);
            MoveToEx(dc,box.left+side/4,box.top+side/2,nullptr);
            LineTo(dc,box.left+side*5/12,box.bottom-side/4);
            LineTo(dc,box.right-side/5,box.top+side/4);
            SelectObject(dc,oldPen);
            DeleteObject(pen);
        }
    }
    r.left=side+s->Scale(4);SetBkMode(dc,TRANSPARENT);SetTextColor(dc,enabled?s->text:s->muted);auto font=SelectObject(dc,s->font);
    wchar_t text[160]{};GetWindowTextW(h,text,160);
    DrawTextW(dc,text,-1,&r,DT_SINGLELINE|DT_VCENTER);
    if(GetFocus()==h&&!(SendMessageW(h,WM_QUERYUISTATE,0,0)&UISF_HIDEFOCUS)){SIZE size{};GetTextExtentPoint32W(dc,text,lstrlenW(text),&size);r.right=(std::min)(r.right,r.left+size.cx+2);DrawFocusRect(dc,&r);}SelectObject(dc,font);
}
static LRESULT CALLBACK CheckProc(HWND h,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data){
    auto s=reinterpret_cast<DialogState*>(data);
    if(msg==WM_PAINT){PAINTSTRUCT ps;auto dc=BeginPaint(h,&ps);DrawCheck(h,dc,s);EndPaint(h,&ps);return 0;}
    if(msg==WM_PRINTCLIENT){DrawCheck(h,reinterpret_cast<HDC>(wp),s);return 0;}
    if(msg==WM_ERASEBKGND)return 1;
    if(msg==WM_KEYDOWN&&ForwardNativeDialogKey(s,wp,lp,true))return 0;
    if(msg==WM_MOUSEMOVE){
        if(s->hotCheck!=h){auto old=s->hotCheck;s->hotCheck=h;if(old)InvalidateRect(old,nullptr,FALSE);TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,h,0};TrackMouseEvent(&track);InvalidateRect(h,nullptr,FALSE);}
        if(s->activePage==SettingsPage::Tools)SetToolsHoverId(GetParent(h),s,GetDlgCtrlID(h));
        else if(s->activePage==SettingsPage::BrushOptimize)SetBrushHoverId(GetParent(h),s,GetDlgCtrlID(h));
        else if(s->activePage==SettingsPage::BrushSizeHud)SetHudHoverId(GetParent(h),s,GetDlgCtrlID(h));
    }
    if(msg==WM_MOUSELEAVE){
        if(s->hotCheck==h)s->hotCheck=nullptr;
        InvalidateRect(h,nullptr,FALSE);
        if(s->activePage==SettingsPage::Tools)RefreshToolsHoverFromCursor(GetParent(h),s);
        else if(s->activePage==SettingsPage::BrushOptimize)RefreshBrushHoverFromCursor(GetParent(h),s);
        else if(s->activePage==SettingsPage::BrushSizeHud)RefreshHudHoverFromCursor(GetParent(h),s);
    }
    if(msg==WM_NCDESTROY){RemoveWindowSubclass(h,CheckProc,id);return DefSubclassProc(h,msg,wp,lp);}
    auto result=DefSubclassProc(h,msg,wp,lp);
    if(msg==BM_SETCHECK||msg==BM_SETSTATE||msg==WM_SETFOCUS||msg==WM_KILLFOCUS||msg==WM_ENABLE||msg==WM_UPDATEUISTATE)InvalidateRect(h,nullptr,FALSE);
    return result;
}
static void DrawComboBox(HWND h,HDC dc,DialogState* s){
    RECT rc{};GetClientRect(h,&rc);
    if(rc.right<=0||rc.bottom<=0)return;
    HDC mem=CreateCompatibleDC(dc);
    HBITMAP bmp=mem?CreateCompatibleBitmap(dc,rc.right,rc.bottom):nullptr;
    HDC target=(mem&&bmp)?mem:dc;
    HGDIOBJ oldBmp=(mem&&bmp)?SelectObject(mem,bmp):nullptr;

    const bool enabled=IsWindowEnabled(h)!=FALSE;
    const bool dropped=SendMessageW(h,CB_GETDROPPEDSTATE,0,0)!=0;
    const bool focused=(GetFocus()==h);
    const bool hot=(!dropped&&enabled&&s->hotCombo==h);
    const COLORREF fill=!enabled?BlendRgb(s->pageBg,s->control,1,2)
        :(dropped?InsetThemeColor(31,s->control):(hot?BlendRgb(s->control,s->text,1,14):s->control));
    const COLORREF edgeColor=(enabled&&(focused||dropped))?s->accent:s->border;
    const COLORREF fgColor=enabled?s->text:s->muted;

    HBRUSH bg=CreateSolidBrush(fill);
    FillRect(target,&rc,bg);
    DeleteObject(bg);

    const int arrowW=(std::min)(static_cast<int>(rc.right/3),s->Scale(20));
    const int sepX=rc.right-arrowW;
    if(sepX>rc.left+2){
        RECT sep{sepX,rc.top+s->Scale(4),sepX+1,rc.bottom-s->Scale(4)};
        HBRUSH sepBr=CreateSolidBrush(BlendRgb(fill,s->border,1,2));
        FillRect(target,&sep,sepBr);
        DeleteObject(sepBr);
    }

    // Crisp CSP-style downward chevron triangle inside the right button cell.
    const int cx=sepX+arrowW/2;
    const int cy=(rc.top+rc.bottom)/2;
    const int halfW=(std::max)(3,s->Scale(3));
    const int triH=(std::max)(3,s->Scale(4));
    POINT tri[3]={{cx-halfW,cy-triH/2},{cx+halfW,cy-triH/2},{cx,cy+(triH+1)/2}};
    HBRUSH triBr=CreateSolidBrush(fgColor);
    HPEN triPen=CreatePen(PS_SOLID,1,fgColor);
    HGDIOBJ oldBr=SelectObject(target,triBr);
    HGDIOBJ oldPen=SelectObject(target,triPen);
    Polygon(target,tri,3);
    SelectObject(target,oldPen);
    SelectObject(target,oldBr);
    DeleteObject(triPen);
    DeleteObject(triBr);

    wchar_t text[128]{};
    const LRESULT sel=SendMessageW(h,CB_GETCURSEL,0,0);
    if(sel!=CB_ERR){
        const LRESULT len=SendMessageW(h,CB_GETLBTEXTLEN,static_cast<WPARAM>(sel),0);
        if(len>=0&&len<static_cast<LRESULT>(_countof(text)))SendMessageW(h,CB_GETLBTEXT,static_cast<WPARAM>(sel),reinterpret_cast<LPARAM>(text));
    }
    RECT textRc{rc.left+s->Scale(8),rc.top,sepX-s->Scale(4),rc.bottom};
    SetBkMode(target,TRANSPARENT);
    SetTextColor(target,fgColor);
    HGDIOBJ oldFont=SelectObject(target,s->font);
    DrawTextW(target,text,-1,&textRc,DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS|DT_NOPREFIX);
    SelectObject(target,oldFont);

    HBRUSH edge=CreateSolidBrush(edgeColor);
    FrameRect(target,&rc,edge);
    DeleteObject(edge);

    if(focused&&!dropped&&enabled&&!(SendMessageW(h,WM_QUERYUISTATE,0,0)&UISF_HIDEFOCUS)){
        RECT focusRc=rc;
        InflateRect(&focusRc,-2,-2);
        focusRc.right=(std::max)(focusRc.left+2L,static_cast<LONG>(sepX-1));
        DrawFocusRect(target,&focusRc);
    }

    if(mem&&bmp){BitBlt(dc,0,0,rc.right,rc.bottom,mem,0,0,SRCCOPY);SelectObject(mem,oldBmp);}
    if(bmp)DeleteObject(bmp);
    if(mem)DeleteDC(mem);
}
static void DrawComboItem(DRAWITEMSTRUCT* d,DialogState* s){
    if(!d||!s||d->itemID==static_cast<UINT>(-1))return;
    const bool selected=(d->itemState&ODS_SELECTED)!=0;
    const bool disabled=(d->itemState&ODS_DISABLED)!=0;
    const COLORREF fill=(selected&&!disabled)?s->accent:s->control;
    const COLORREF fg=disabled?s->muted:(selected?AccentTextColor(s->accent):s->text);
    HBRUSH br=CreateSolidBrush(fill);
    FillRect(d->hDC,&d->rcItem,br);
    DeleteObject(br);
    wchar_t text[128]{};
    const LRESULT len=SendMessageW(d->hwndItem,CB_GETLBTEXTLEN,d->itemID,0);
    if(len>=0&&len<static_cast<LRESULT>(_countof(text)))SendMessageW(d->hwndItem,CB_GETLBTEXT,d->itemID,reinterpret_cast<LPARAM>(text));
    RECT textRc=d->rcItem;
    textRc.left+=s->Scale(8);
    textRc.right-=s->Scale(6);
    SetBkMode(d->hDC,TRANSPARENT);
    SetTextColor(d->hDC,fg);
    HGDIOBJ oldFont=SelectObject(d->hDC,s->font);
    DrawTextW(d->hDC,text,-1,&textRc,DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS|DT_NOPREFIX);
    SelectObject(d->hDC,oldFont);
}
static LRESULT CALLBACK ComboProc(HWND h,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data){
    auto* s=reinterpret_cast<DialogState*>(data);
    if(msg==WM_NCDESTROY){
        if(s&&s->hotCombo==h)s->hotCombo=nullptr;
        RemoveWindowSubclass(h,ComboProc,id);
        return DefSubclassProc(h,msg,wp,lp);
    }
    if(!s)return DefSubclassProc(h,msg,wp,lp);
    if(msg==WM_ERASEBKGND)return 1;
    if(msg==WM_PAINT){PAINTSTRUCT ps{};HDC dc=BeginPaint(h,&ps);DrawComboBox(h,dc,s);EndPaint(h,&ps);return 0;}
    if(msg==WM_PRINTCLIENT){DrawComboBox(h,reinterpret_cast<HDC>(wp),s);return 0;}
    if(msg==WM_KEYDOWN){
        const bool dropped=SendMessageW(h,CB_GETDROPPEDSTATE,0,0)!=0;
        if(!dropped&&ForwardNativeDialogKey(s,wp,lp,true))return 0;
    }
    if(msg==WM_MOUSEMOVE){
        if(s->hotCombo!=h){
            auto old=s->hotCombo;s->hotCombo=h;
            if(old)InvalidateRect(old,nullptr,FALSE);
            TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,h,0};
            TrackMouseEvent(&track);
            InvalidateRect(h,nullptr,FALSE);
        }
        if(s->activePage==SettingsPage::Tools)SetToolsHoverId(GetParent(h),s,GetDlgCtrlID(h));
        else if(s->activePage==SettingsPage::BrushOptimize)SetBrushHoverId(GetParent(h),s,GetDlgCtrlID(h));
    }
    if(msg==WM_MOUSELEAVE){
        if(s->hotCombo==h)s->hotCombo=nullptr;
        InvalidateRect(h,nullptr,FALSE);
        if(s->activePage==SettingsPage::Tools)RefreshToolsHoverFromCursor(GetParent(h),s);
        else if(s->activePage==SettingsPage::BrushOptimize)RefreshBrushHoverFromCursor(GetParent(h),s);
    }
    const LRESULT res=DefSubclassProc(h,msg,wp,lp);
    if(msg==WM_SETFOCUS||msg==WM_KILLFOCUS||msg==WM_ENABLE||msg==WM_UPDATEUISTATE||msg==CB_SETCURSEL||msg==WM_LBUTTONDOWN||msg==WM_LBUTTONUP){
        InvalidateRect(h,nullptr,FALSE);
    }
    return res;
}
static void DrawResourceGlyph(HDC dc,DialogState* s,RECT dest,RECT source,COLORREF color,COLORREF background){
    if(!s||s->atlas.empty()||!s->atlasWidth||!s->atlasHeight)return;
    const int w=dest.right-dest.left,h=dest.bottom-dest.top;
    if(w<=0||h<=0||w>2048||h>2048)return;
    if(source.left<0||source.top<0||source.right<=source.left||source.bottom<=source.top)return;
    if(static_cast<unsigned>(source.right)>s->atlasWidth||static_cast<unsigned>(source.bottom)>s->atlasHeight)return;
    if(s->atlas.size()<static_cast<size_t>(s->atlasWidth)*s->atlasHeight)return;
    std::vector<unsigned> pixels(static_cast<size_t>(w)*h);
    for(int y=0;y<h;++y)for(int x=0;x<w;++x){
        int sx=source.left+x*(source.right-source.left)/w,sy=source.top+y*(source.bottom-source.top)/h;
        unsigned a=s->atlas[static_cast<size_t>(sy)*s->atlasWidth+sx]>>24;
        auto mix=[a](unsigned fg,unsigned bg){return (fg*a+bg*(255-a)+127)/255;};
        pixels[static_cast<size_t>(y)*w+x]=0xff000000u|(mix(GetRValue(color),GetRValue(background))<<16)|(mix(GetGValue(color),GetGValue(background))<<8)|mix(GetBValue(color),GetBValue(background));
    }NativeSkin::Blit(dc,dest.left,dest.top,w,h,pixels);
}
static void DrawPageTipIcon(HDC dc,DialogState* s,int localX,int localY){
    DrawResourceGlyph(dc,s,ScaledPageRect(s,localX,localY,32,32),{60,40,92,72},s->muted,s->pageBg);
}
static bool IsAsciiWordChar(wchar_t c){
    return (c>=L'0'&&c<=L'9')||(c>=L'A'&&c<=L'Z')||(c>=L'a'&&c<=L'z')||
           c==L'.'||c==L'_'||c==L'-'||c==L'+'||c==L'/'||c==L'–'||c==L'~';
}
static bool IsNoLineStartPunct(wchar_t c){
    return c==L'，'||c==L'。'||c==L'；'||c==L'：'||c==L'、'||c==L'）'||c==L'】'||c==L'」'||c==L'”'||c==L')'||c==L','||c==L';'||c==L':';
}
static void WrapTipTextLines(HDC dc,const wchar_t* text,int maxWidthPx,std::vector<std::wstring>& outLines){
    outLines.clear();
    if(!text||!*text||maxWidthPx<=8)return;
    auto measure=[&](const std::wstring& s)->int{
        if(s.empty())return 0;
        SIZE sz{};
        if(GetTextExtentPoint32W(dc,s.c_str(),static_cast<int>(s.size()),&sz))return static_cast<int>(sz.cx);
        RECT r{0,0,0,0};
        DrawTextW(dc,s.c_str(),static_cast<int>(s.size()),&r,DT_CALCRECT|DT_SINGLELINE|DT_NOPREFIX);
        return static_cast<int>(r.right-r.left);
    };
    const wchar_t* p=text;
    while(*p){
        const wchar_t* nl=p;
        while(*nl&&*nl!=L'\r'&&*nl!=L'\n')++nl;
        std::wstring para(p,static_cast<size_t>(nl-p));
        if(para.empty()){
            outLines.emplace_back();
        }else{
            std::wstring cur;
            size_t i=0;
            while(i<para.size()){
                size_t next=i+1;
                if(IsAsciiWordChar(para[i])){
                    while(next<para.size()&&IsAsciiWordChar(para[next]))++next;
                }
                while(next<para.size()&&IsNoLineStartPunct(para[next]))++next;
                std::wstring tok=para.substr(i,next-i);
                std::wstring cand=cur+tok;
                if(cur.empty()||measure(cand)<=maxWidthPx){
                    if(cur.empty()&&measure(tok)>maxWidthPx&&tok.size()>1){
                        // Fallback char-by-char if a single token alone exceeds width
                        for(wchar_t ch:tok){
                            std::wstring c2=cur;c2.push_back(ch);
                            if(!cur.empty()&&measure(c2)>maxWidthPx){
                                outLines.push_back(cur);
                                cur.clear();
                                if(ch!=L' ')cur.push_back(ch);
                            }else{
                                cur=std::move(c2);
                            }
                        }
                    }else{
                        cur=std::move(cand);
                    }
                }else{
                    outLines.push_back(cur);
                    cur.clear();
                    size_t lead=0;
                    while(lead<tok.size()&&tok[lead]==L' ')++lead;
                    tok.erase(0,lead);
                    if(measure(tok)>maxWidthPx&&tok.size()>1){
                        for(wchar_t ch:tok){
                            std::wstring c2=cur;c2.push_back(ch);
                            if(!cur.empty()&&measure(c2)>maxWidthPx){
                                outLines.push_back(cur);
                                cur.clear();
                                if(ch!=L' ')cur.push_back(ch);
                            }else{
                                cur=std::move(c2);
                            }
                        }
                    }else{
                        cur=std::move(tok);
                    }
                }
                i=next;
            }
            if(!cur.empty())outLines.push_back(cur);
        }
        p=nl;
        if(*p==L'\r')++p;
        if(*p==L'\n')++p;
    }
}
static int MeasureWrappedTipHeightPx(HDC dc,const wchar_t* text,int maxWidthPx,int preferredLeadPx,int* lineCountOut=nullptr){
    std::vector<std::wstring> lines;
    WrapTipTextLines(dc,text,maxWidthPx,lines);
    if(lineCountOut)*lineCountOut=static_cast<int>(lines.size());
    if(lines.empty())return 0;
    TEXTMETRICW tm{};
    GetTextMetricsW(dc,&tm);
    const int baseH=(std::max)(1,static_cast<int>(tm.tmHeight));
    const int n=static_cast<int>(lines.size());
    return n*baseH+(n-1)*(std::max)(0,preferredLeadPx);
}
static void PaintTipStatic(HWND h,HDC dc,DialogState* s){
    RECT rc{};GetClientRect(h,&rc);
    const int w=rc.right-rc.left,hPx=rc.bottom-rc.top;
    if(w<=0||hPx<=0)return;
    HDC mem=CreateCompatibleDC(dc);
    HBITMAP bmp=mem?CreateCompatibleBitmap(dc,w,hPx):nullptr;
    HDC target=(mem&&bmp)?mem:dc;
    HGDIOBJ oldBmp=(mem&&bmp)?SelectObject(mem,bmp):nullptr;

    FillRect(target,&rc,s->body);
    wchar_t buf[512]{};
    GetWindowTextW(h,buf,_countof(buf));
    if(buf[0]){
        HGDIOBJ oldFont=SelectObject(target,s->font);
        SetBkMode(target,TRANSPARENT);
        SetTextColor(target,s->text);
        std::vector<std::wstring> lines;
        WrapTipTextLines(target,buf,(std::max)(8,w-s->Scale(2)),lines);
        TEXTMETRICW tm{};
        GetTextMetricsW(target,&tm);
        const int baseH=(std::max)(1,static_cast<int>(tm.tmHeight));
        const int n=static_cast<int>(lines.size());
        int extraLead=(std::max)(1,s->Scale(2));
        if(n>1&&n*baseH+(n-1)*extraLead>hPx){
            extraLead=(std::max)(0,(hPx-n*baseH)/(n-1));
        }
        int y=0;
        for(int i=0;i<n;++i){
            RECT lineRc{0,y,w,(std::min)(hPx,y+baseH)};
            if(lineRc.top<hPx){
                DrawTextW(target,lines[static_cast<size_t>(i)].c_str(),-1,&lineRc,DT_LEFT|DT_TOP|DT_SINGLELINE|DT_NOPREFIX);
            }
            y+=baseH+extraLead;
        }
        SelectObject(target,oldFont);
    }

    if(mem&&bmp){BitBlt(dc,0,0,w,hPx,mem,0,0,SRCCOPY);SelectObject(mem,oldBmp);}
    if(bmp)DeleteObject(bmp);
    if(mem)DeleteDC(mem);
}
static LRESULT CALLBACK TipStaticProc(HWND h,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data){
    auto* s=reinterpret_cast<DialogState*>(data);
    if(msg==WM_NCDESTROY){RemoveWindowSubclass(h,TipStaticProc,id);return DefSubclassProc(h,msg,wp,lp);}
    if(!s)return DefSubclassProc(h,msg,wp,lp);
    if(msg==WM_ERASEBKGND)return 1;
    if(msg==WM_PAINT){PAINTSTRUCT ps{};HDC dc=BeginPaint(h,&ps);PaintTipStatic(h,dc,s);EndPaint(h,&ps);return 0;}
    if(msg==WM_PRINTCLIENT){PaintTipStatic(h,reinterpret_cast<HDC>(wp),s);return 0;}
    const LRESULT res=DefSubclassProc(h,msg,wp,lp);
    if(msg==WM_SETTEXT||msg==WM_SETFONT||msg==WM_SIZE){
        InvalidateRect(h,nullptr,FALSE);
    }
    return res;
}
static void PaintActivePageBody(HDC dc,DialogState* s){
    const auto& pm=s->pageMetrics;
    if(s->activePage==SettingsPage::Tools){
        for(size_t i=0;i<s->functionLayout.groupCount;++i){
            const auto& group=s->functionLayout.groups[i];
            DrawPageGroup(dc,s,pm.groupX,group.y+pm.yShift,pm.groupW,group.height,FunctionGroupTitle(group));
        }
        DrawPageGroup(dc,s,pm.groupX,s->functionLayout.tipGroupY+pm.yShift,pm.groupW,s->functionLayout.tipGroupH,UiPick(L"功能说明",L"Description"));
        DrawPageTipIcon(dc,s,pm.innerX-2,s->functionLayout.tipY+4+pm.yShift);
    }else if(s->activePage==SettingsPage::LayerLabel){
        const int llY=s->nativeHosted?-4:0;
        const int llG1H=s->nativeHosted?176:180;
        const int llG2Y=42+llY+llG1H+6;
        DrawPageGroup(dc,s,pm.groupX,42+llY,pm.groupW,llG1H,UiPick(L"排列与顺序（拖拽或点按钮微调）",L"Layout & Order (drag or use buttons)"));
        DrawPageGroup(dc,s,pm.groupX,llG2Y,pm.groupW,s->nativeHosted?80:82,UiPick(L"分隔与省略",L"Separator & Omit"));
        DrawPageGroup(dc,s,pm.groupX,pm.llPreviewGroupY,pm.groupW,pm.llPreviewGroupH,UiPick(L"图层面板预览",L"Layer Panel Preview"));
    }else if(s->activePage==SettingsPage::WorkTime){
        const int wtY=s->nativeHosted?-4:0;
        DrawPageGroup(dc,s,pm.groupX,54+wtY,pm.groupW,114,UiPick(L"显示格式",L"Display Format"));
        DrawPageGroup(dc,s,pm.groupX,176+wtY,pm.groupW,76,UiPick(L"预览",L"Preview"));
        DrawPageTipIcon(dc,s,pm.innerX-2,116+wtY);
    }else if(s->activePage==SettingsPage::History){
        const int hY=s->nativeHosted?-4:0;
        DrawPageGroup(dc,s,pm.groupX,16+hY,pm.groupW,144,UiPick(L"操作过滤",L"Action Filter"));
        DrawPageTipIcon(dc,s,pm.innerX-2,78+hY);
    }else if(s->activePage==SettingsPage::BrushOptimize){
        const int bY=s->nativeHosted?-4:0;
        DrawPageGroup(dc,s,pm.groupX,31+bY,pm.groupW,134,UiPick(L"绘制与显存加速",L"Rendering & VRAM Acceleration"));
        DrawPageGroup(dc,s,pm.groupX,169+bY,pm.groupW,62,UiPick(L"悬停与预览优化",L"Hover & Preview Optimization"));
        DrawPageGroup(dc,s,pm.groupX,235+bY,pm.groupW,68,UiPick(L"路径补画与低延迟引导",L"Path Catch-up & Low-Latency Guide"));
        DrawPageGroup(dc,s,pm.groupX,307+bY,pm.groupW,105,UiPick(L"功能说明",L"Description"));
        DrawPageTipIcon(dc,s,pm.innerX-2,330+bY);
    }else{
        const int hudY=s->nativeHosted?-4:0;
        DrawPageGroup(dc,s,pm.groupX,77+hudY,pm.groupW,138,UiPick(L"高频调节项（按当前工具自动过滤）",L"Quick Sliders (auto-filtered by active tool)"));
        DrawPageGroup(dc,s,pm.groupX,219+hudY,pm.groupW,86,UiPick(L"浮窗定位（九宫格参照与偏移）",L"HUD Placement (9-Point Anchor & Offset)"));
        DrawPageGroup(dc,s,pm.groupX,309+hudY,pm.groupW,95,UiPick(L"功能说明",L"Description"));
        DrawPageTipIcon(dc,s,pm.innerX-2,332+hudY);
    }
}
static void PaintSettingsClient(HDC dc,DialogState* s,const RECT& client){
    const int saved=SaveDC(dc);
    if(s->nativeHosted){
        FillRect(dc,&client,s->body);
        auto previous=SelectObject(dc,s->font);
        PaintActivePageBody(dc,s);
        SelectObject(dc,previous);
    }else{
        const auto m=GetUnifiedDialogMetrics();
        FillRect(dc,&client,s->bg);
        if(nativeSkinReady&&s->frame.empty())NativeSkin::FramePixels(client.right,client.bottom,s->frameActive,s->frame);
        if(s->frame.size()==static_cast<size_t>(client.right)*client.bottom)
            NativeSkin::Blit(dc,0,0,client.right,client.bottom,s->frame);

        // Right page body container (matches CSP Preferences right pane).
        RECT body=ScaledAbsRect(s,m.pageBodyX,m.pageBodyY+24,m.pageBodyW,m.pageBodyH);
        FillRect(dc,&body,s->body);
        HBRUSH bodyEdge=CreateSolidBrush(s->border);
        FrameRect(dc,&body,bodyEdge);
        DeleteObject(bodyEdge);

        auto previous=SelectObject(dc,s->font);
        RECT title{1,1,(std::max)(1L,client.right-1),s->Scale(24)};
        HBRUSH caption=CreateSolidBrush(s->caption);FillRect(dc,&title,caption);DeleteObject(caption);
        SetBkMode(dc,TRANSPARENT);SetTextColor(dc,s->muted);
        DrawTextW(dc,UiPick(L"工具设置",L"Tool Settings"),-1,&title,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
        PaintActivePageBody(dc,s);
        SelectObject(dc,previous);
    }
    if(saved)RestoreDC(dc,saved);
}
static void PaintSettings(HWND h,HDC dc,DialogState* s){
    RECT client{};GetClientRect(h,&client);
    if(client.right<=0||client.bottom<=0)return;
    const bool report=s->paintReports++<2;
    if(report){
        RECT clip{};int kind=GetClipBox(dc,&clip);char line[280];
        sprintf_s(line,"Settings paint (%s): dpi=%d client=%ldx%ld clip=%d [%ld,%ld,%ld,%ld] map=%d atlas=%ux%u font=%d gdi=%lu",s->nativeHosted?"native-pref":"fallback",s->dpi,client.right,client.bottom,kind,clip.left,clip.top,clip.right,clip.bottom,GetMapMode(dc),s->atlasWidth,s->atlasHeight,s->font!=nullptr,GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS));CspIdleLog(line);
    }
    HDC buffer=CreateCompatibleDC(dc);
    HBITMAP bitmap=buffer?CreateCompatibleBitmap(dc,client.right,client.bottom):nullptr;
    if(buffer&&bitmap){
        auto previous=SelectObject(buffer,bitmap);
        PaintSettingsClient(buffer,s,client);
        const bool copied=BitBlt(dc,0,0,client.right,client.bottom,buffer,0,0,SRCCOPY)!=FALSE;
        SelectObject(buffer,previous);DeleteObject(bitmap);DeleteDC(buffer);
        if(copied){if(report)CspIdleLog("Settings paint: buffered client complete.");return;}
    }else{
        if(bitmap)DeleteObject(bitmap);
        if(buffer)DeleteDC(buffer);
    }
    PaintSettingsClient(dc,s,client);
}

static const wchar_t* const* LocalizedCatchupComboItems() noexcept {
    static constexpr const wchar_t* kZh[2]={L"显示预览路径",L"不显示路径"};
    static constexpr const wchar_t* kEn[2]={L"Show Guide Path",L"Hide Guide Path"};
    return UiEn()?kEn:kZh;
}
static const wchar_t* const* LocalizedMipmapComboItems() noexcept {
    static constexpr const wchar_t* kZh[2]={L"清晰采样（类 PS）",L"标准 Mipmap"};
    static constexpr const wchar_t* kEn[2]={L"Crisp Sampling",L"Standard Mipmap"};
    return UiEn()?kEn:kZh;
}
static const wchar_t* const* LocalizedNaturalComboItems() noexcept {
    static constexpr const wchar_t* kZh[3]={L"OKLab + 水彩效果",L"OKLab 光学混色",L"水彩湿边+纸谷沉淀"};
    static constexpr const wchar_t* kEn[3]={L"OKLab + Wet Edge",L"OKLab Optical",L"Watercolor Edge"};
    return UiEn()?kEn:kZh;
}
static const wchar_t* const* LocalizedUiLangComboItems() noexcept {
    static constexpr const wchar_t* kZh[3]={L"跟随系统 (Auto)",L"简体中文",L"English"};
    static constexpr const wchar_t* kEn[3]={L"System (Auto)",L"简体中文",L"English"};
    return UiEn()?kEn:kZh;
}
static void RepopulateComboItems(HWND combo,const wchar_t* const* items,int count,int sel){
    if(!combo||!IsWindow(combo)||!items||count<=0)return;
    SendMessageW(combo,CB_RESETCONTENT,0,0);
    for(int i=0;i<count;++i){
        SendMessageW(combo,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(items[i]));
    }
    SendMessageW(combo,CB_SETCURSEL,std::clamp(sel,0,count-1),0);
    InvalidateRect(combo,nullptr,FALSE);
}
static void ApplyDialogLanguageLive(HWND h,DialogState* s){
    if(!h||!s)return;
    const bool prevInit=s->initializing;
    s->initializing=true;
    RefreshFilterCategorySlots(s);
    s->layerStatus=UiPick(L"拖拽标签可调整顺序或换行（支持 1~3 行），双击重命名仍编辑原图层名。",
                          L"Drag chips to reorder or move across 1–3 lines; double-click still renames the layer.");

    for(const auto& c:s->controls){
        if(!IsWindow(c.window))continue;
        if(const wchar_t* tight=TightControlLabelText(s,c.id)){
            SetWindowTextW(c.window,tight);
        }
    }
    SetDlgItemTextW(h,ERROR_ID,s->coreFeaturesLoaded?L""
        :UiPick(L"提示：核心调色/变形开关暂未适配当前版本；已就绪功能与其他分页仍可正常调整。",
                L"Note: Core tonal/transform toggles are unavailable on this host; other ready features remain editable."));
    SetDlgItemTextW(h,ID_LL_RESET,UiPick(L"恢复默认",L"Reset"));
    SetDlgItemTextW(h,ID_LL_MOVE_LEFT,UiPick(L"← 左移",L"← Left"));
    SetDlgItemTextW(h,ID_LL_MOVE_RIGHT,UiPick(L"→ 右移",L"→ Right"));
    SetDlgItemTextW(h,ID_LL_MOVE_UP,UiPick(L"↑ 上移",L"↑ Up"));
    SetDlgItemTextW(h,ID_LL_MOVE_DOWN,UiPick(L"↓ 下移",L"↓ Down"));
    SetDlgItemTextW(h,STATIC_SEP_LABEL_ID,UiPick(L"同排分隔符",L"Separator"));
    SetDlgItemTextW(h,ID_LL_SEP_FIRST,UiPick(L"空格",L"Space"));
    SetDlgItemTextW(h,STATIC_WT_FORMAT_LABEL_ID,UiPick(L"格式",L"Format"));
    SetDlgItemTextW(h,DEFAULT_ID,UiPick(L"默认",L"Default"));
    SetDlgItemTextW(h,STATIC_WT_HELP_ID,UiPick(
        L"H 累计小时，m 分钟，s 秒；重复两次补零。\r\nh 一天内的小时，d 天。中文可以直接输入。",
        L"H total hours, m minutes, s seconds; double to zero-pad.\r\nh 24h hours, d days. Wrap literal letters in single quotes."));
    SetDlgItemTextW(h,ID_HIST_TIP,UiPick(
        L"开启后，“编辑 → 旋转/翻转画布”操作不会显示在历史记录中，也不会占用还原次数上限；还原或重做跨越翻转时会自动保持画布与像素一致。点击“确定”后立即生效。",
        L"When enabled, Edit → Rotate/Flip Canvas actions are omitted from History while preserving canvas & pixel consistency across undo/redo. Applies on OK."));
    SetDlgItemTextW(h,ID_HUD_RESET,UiPick(L"恢复默认",L"Reset"));
    SetDlgItemTextW(h,ID_HUD_OFFSET_HINT,UiPick(
        L"范围 -240–240 px，负值向光标内侧偏移，自动避让边缘",
        L"Range -240–240 px; negative moves inward, auto-clamps"));

    RepopulateComboItems(GetDlgItem(h,ID_UI_LANG_COMBO),LocalizedUiLangComboItems(),3,static_cast<int>(s->uiLangDraft));
    const uint8_t showMip=(s->brushDraft.vramMipmap!=0u)?s->brushDraft.vramMipmap:s->brushMipmapLastActiveMode;
    RepopulateComboItems(GetDlgItem(h,ID_BRUSH_VRAM_MIPMAP_MODE),LocalizedMipmapComboItems(),2,(s->brushCrispSupported&&showMip>=2u)?0:1);
    const uint8_t showNat=(s->brushDraft.naturalMediaMode!=0u)?s->brushDraft.naturalMediaMode:s->brushNaturalMediaLastActiveMode;
    RepopulateComboItems(GetDlgItem(h,ID_BRUSH_NATURAL_MEDIA_MODE),LocalizedNaturalComboItems(),3,NaturalMediaModeToComboIndex(showNat));
    RepopulateComboItems(GetDlgItem(h,ID_BRUSH_CATCHUP_GUIDE),LocalizedCatchupComboItems(),2,s->brushDraft.catchupShowPath?0:1);

    if(!s->nativeHosted){
        SetDlgItemTextW(h,IDCLOSE,UiPick(L"关闭",L"Close"));
        SetDlgItemTextW(h,IDOK,UiPick(L"确定",L"OK"));
        SetDlgItemTextW(h,IDCANCEL,UiPick(L"取消",L"Cancel"));
        SetWindowTextW(h,UiPick(L"工具设置 — 清漆层",L"Tool Settings — CSP Tool PLUS"));
    }else if(s->onLanguageChanged){
        s->onLanguageChanged();
    }

    ReflowDialogControls(s);
    s->initializing=prevInit;

    if(HWND tTip=GetDlgItem(h,STATIC_TOOLS_TIP_ID)){
        const std::wstring text=FormatToolsOptionTip(s->toolsHoverId,s);
        SetWindowTextW(tTip,text.c_str());
    }
    if(HWND bTip=GetDlgItem(h,ID_BRUSH_TIP))SetWindowTextW(bTip,BrushOptionDescription(s->brushHoverId));
    if(HWND hTip=GetDlgItem(h,ID_HUD_TIP))SetWindowTextW(hTip,HudOptionDescription(s->hudHoverId));
    RefreshWorkTimePreview(h,s);
    RefreshLayerLabelControls(h,s);
    RefreshHistoryControls(h,s);
    RefreshBrushOptimizeControls(h,s);
    RefreshBrushSizeHudControls(h,s);
    if(s->sidebar)InvalidateRect(s->sidebar,nullptr,FALSE);
    RedrawWindow(h,nullptr,nullptr,RDW_INVALIDATE|RDW_ERASE|RDW_ALLCHILDREN);
}

static void PopulateAllSettingsPages(HWND h,DialogState* s){
    auto add=[&](int page,const wchar_t* cls,const wchar_t* text,DWORD style,int id,void* param=nullptr)->HWND{
        RECT r{};
        if(!ComputePageControlRect(s,id,r))r={s->pageMetrics.originX,s->pageMetrics.originY,s->pageMetrics.originX+100,s->pageMetrics.originY+24};
        HWND ctrl=ControlAt(h,s,page,cls,text,style,id,r.left,r.top,r.right-r.left,r.bottom-r.top,param);
        if(ctrl&&s->nativeHosted&&(style&WS_TABSTOP)&&_wcsicmp(cls,L"BUTTON")==0&&(style&BS_TYPEMASK)==BS_OWNERDRAW){
            SetWindowSubclass(ctrl,NativeKeyForwardProc,2,reinterpret_cast<DWORD_PTR>(s));
        }
        return ctrl;
    };

    // === Page 0: 全局开关 (exact untouched 4 groups!) ===
    const auto& layout=s->functionLayout;
    for(size_t i=0;i<layout.count;++i){
        const auto& feature=layout.controls[i];
        auto item=add(0,L"BUTTON",FunctionControlLabel(feature),BS_AUTOCHECKBOX|WS_TABSTOP,feature.id);
        SetWindowTheme(item,L"",L"");SetWindowSubclass(item,CheckProc,1,reinterpret_cast<DWORD_PTR>(s));
        ApplyFunctionControlState(h,item,feature,s->features);
    }
    const bool flipHoldAvail=CanvasFlipModule::Available();
    const std::wstring holdText=FormatFlipHoldIntervalSeconds(s->flipHoldDraftMs);
    HWND flipHoldLbl=add(0,L"STATIC",TightControlLabelText(s,STATIC_FLIP_HOLD_LABEL_ID),SS_LEFTNOWORDWRAP,STATIC_FLIP_HOLD_LABEL_ID);
    HWND flipHoldEdit=add(0,L"EDIT",holdText.c_str(),ES_AUTOHSCROLL|WS_BORDER|WS_TABSTOP,ID_FLIP_HOLD_INTERVAL);
    HWND flipHoldUnit=add(0,L"STATIC",TightControlLabelText(s,STATIC_FLIP_HOLD_UNIT_ID),SS_LEFTNOWORDWRAP,STATIC_FLIP_HOLD_UNIT_ID);
    if(flipHoldEdit){
        SendMessageW(flipHoldEdit,EM_SETLIMITTEXT,8,0);
        SetWindowSubclass(flipHoldEdit,NativeKeyForwardProc,2,reinterpret_cast<DWORD_PTR>(s));
        EnableWindow(flipHoldEdit,flipHoldAvail);
        if(s->nativeEditBoxes)ShowWindow(flipHoldEdit,SW_HIDE);
    }
    if(flipHoldLbl)EnableWindow(flipHoldLbl,flipHoldAvail);
    if(flipHoldUnit)EnableWindow(flipHoldUnit,flipHoldAvail);
    if(s->filterSlots.empty())RefreshFilterCategorySlots(s);
    for(int i=0;i<kMaxFilterCategorySlots;++i){
        const int fid=kFilterSlotIds[i];
        const wchar_t* lbl=TightControlLabelText(s,fid);
        HWND item=add(0,L"STATIC",lbl?lbl:L"",SS_LEFTNOWORDWRAP,fid);
        if(item&&static_cast<size_t>(i)>=s->filterSlots.size())ShowWindow(item,SW_HIDE);
    }
    HWND toolsTip=add(0,L"STATIC",ToolsOptionDescription(0),SS_NOPREFIX,STATIC_TOOLS_TIP_ID);
    if(toolsTip)SetWindowSubclass(toolsTip,TipStaticProc,3,reinterpret_cast<DWORD_PTR>(s));
    add(0,L"STATIC",s->coreFeaturesLoaded?L"":UiPick(
        L"提示：核心调色/变形开关暂未适配当前版本；已就绪功能与其他分页仍可正常调整。",
        L"Note: Core tonal/transform toggles are unavailable on this host; other ready features remain editable."),SS_NOPREFIX,ERROR_ID);
    add(0,L"STATIC",TightControlLabelText(s,ID_UI_LANG_LABEL),SS_LEFTNOWORDWRAP,ID_UI_LANG_LABEL);
    {
        RECT r{};
        ComputePageControlRect(s,ID_UI_LANG_COMBO,r);
        HWND langCombo=ControlAt(h,s,0,L"COMBOBOX",L"",CBS_DROPDOWNLIST|CBS_OWNERDRAWFIXED|CBS_HASSTRINGS|WS_VSCROLL|WS_TABSTOP,
            ID_UI_LANG_COMBO,r.left,r.top,r.right-r.left,110);
        if(langCombo){
            if(!s->controls.empty()&&s->controls.back().id==ID_UI_LANG_COMBO)s->controls.back().height=r.bottom-r.top;
            SetWindowTheme(langCombo,L"",L"");
            RepopulateComboItems(langCombo,LocalizedUiLangComboItems(),3,static_cast<int>(s->uiLangDraft));
            SyncComboBoxMetrics(langCombo,s);
            COMBOBOXINFO cbi{sizeof(cbi)};
            if(GetComboBoxInfo(langCombo,&cbi)&&cbi.hwndList)SetWindowTheme(cbi.hwndList,L"",L"");
            SetWindowSubclass(langCombo,ComboProc,1,reinterpret_cast<DWORD_PTR>(s));
        }
    }

    // === Page 1: 文字样式 (3-row capsule slot editor + live 3-row preview) ===
    SyncLayerLabelBridge(h,s);
    HWND llEnable=add(1,L"BUTTON",TightControlLabelText(s,ID_LL_ENABLE),BS_AUTOCHECKBOX|WS_TABSTOP,ID_LL_ENABLE);
    SetWindowTheme(llEnable,L"",L"");SetWindowSubclass(llEnable,CheckProc,1,reinterpret_cast<DWORD_PTR>(s));
    add(1,L"BUTTON",UiPick(L"恢复默认",L"Reset"),BS_OWNERDRAW|WS_TABSTOP,ID_LL_RESET);

    const wchar_t* slotCls=EnsureLayerLabelSlotEditorClass(instance);
    s->slotEditor=add(1,slotCls,L"",WS_TABSTOP,ID_LL_SLOT_EDITOR,&s->llBridge);

    add(1,L"STATIC",UiPick(L"已选：图层名",L"Sel: Layer Name"),0,ID_LL_SELECTED_TEXT);
    add(1,L"BUTTON",UiPick(L"← 左移",L"← Left"),BS_OWNERDRAW|WS_TABSTOP,ID_LL_MOVE_LEFT);
    add(1,L"BUTTON",UiPick(L"→ 右移",L"→ Right"),BS_OWNERDRAW|WS_TABSTOP,ID_LL_MOVE_RIGHT);
    add(1,L"BUTTON",UiPick(L"↑ 上移",L"↑ Up"),BS_OWNERDRAW|WS_TABSTOP,ID_LL_MOVE_UP);
    add(1,L"BUTTON",UiPick(L"↓ 下移",L"↓ Down"),BS_OWNERDRAW|WS_TABSTOP,ID_LL_MOVE_DOWN);

    add(1,L"STATIC",UiPick(L"同排分隔符",L"Separator"),0,STATIC_SEP_LABEL_ID);
    const wchar_t* sepCaps[5]={UiPick(L"空格",L"Space"),L"·",L"/",L"|",L":"};
    for(int i=0;i<5;++i){
        add(1,L"BUTTON",sepCaps[i],BS_OWNERDRAW|WS_TABSTOP,ID_LL_SEP_FIRST+i);
    }
    HWND hideOp=add(1,L"BUTTON",TightControlLabelText(s,ID_LL_HIDE_OPACITY100),BS_AUTOCHECKBOX|WS_TABSTOP,ID_LL_HIDE_OPACITY100);
    SetWindowTheme(hideOp,L"",L"");SetWindowSubclass(hideOp,CheckProc,1,reinterpret_cast<DWORD_PTR>(s));
    HWND hideBl=add(1,L"BUTTON",TightControlLabelText(s,ID_LL_HIDE_NORMAL_BLEND),BS_AUTOCHECKBOX|WS_TABSTOP,ID_LL_HIDE_NORMAL_BLEND);
    SetWindowTheme(hideBl,L"",L"");SetWindowSubclass(hideBl,CheckProc,1,reinterpret_cast<DWORD_PTR>(s));

    add(1,L"STATIC",L"",SS_OWNERDRAW,ID_LL_PREVIEW);
    add(1,L"STATIC",s->layerStatus.c_str(),0,ID_LL_STATUS);

    // === Page 2: 工作时间 ===
    HWND wtEnable=add(2,L"BUTTON",TightControlLabelText(s,ENABLE_ID),BS_AUTOCHECKBOX|WS_TABSTOP,ENABLE_ID);
    SetWindowTheme(wtEnable,L"",L"");SetWindowSubclass(wtEnable,CheckProc,1,reinterpret_cast<DWORD_PTR>(s));
    add(2,L"STATIC",UiPick(L"格式",L"Format"),0,STATIC_WT_FORMAT_LABEL_ID);
    auto edit=add(2,L"EDIT",s->workTimeDraft.pattern.c_str(),ES_AUTOHSCROLL|WS_BORDER|WS_TABSTOP,FORMAT_ID);
    SendMessageW(edit,EM_SETLIMITTEXT,96,0);
    if(edit&&s->nativeHosted)SetWindowSubclass(edit,NativeKeyForwardProc,2,reinterpret_cast<DWORD_PTR>(s));
    if(edit&&s->nativeEditBoxes)ShowWindow(edit,SW_HIDE);
    add(2,L"BUTTON",UiPick(L"默认",L"Default"),BS_OWNERDRAW|WS_TABSTOP,DEFAULT_ID);
    HWND wtHelp=add(2,L"STATIC",UiPick(
        L"H 累计小时，m 分钟，s 秒；重复两次补零。\r\nh 一天内的小时，d 天。中文可以直接输入。",
        L"H total hours, m minutes, s seconds; double to zero-pad.\r\nh 24h hours, d days. Wrap literal letters in single quotes."),SS_NOPREFIX,STATIC_WT_HELP_ID);
    if(wtHelp)SetWindowSubclass(wtHelp,TipStaticProc,3,reinterpret_cast<DWORD_PTR>(s));
    auto preview=add(2,L"STATIC",L"",SS_OWNERDRAW,PREVIEW_ID);
    SendMessageW(preview,WM_SETFONT,reinterpret_cast<WPARAM>(s->previewFont),TRUE);
    add(2,L"STATIC",L"",SS_NOPREFIX,WORKTIME_ERROR_ID);
    CheckDlgButton(h,ENABLE_ID,s->workTimeDraft.enabled?BST_CHECKED:BST_UNCHECKED);

    // === Page 3: 历史记录 ===
    HWND histSkip=add(3,L"BUTTON",TightControlLabelText(s,ID_HIST_SKIP_ROTATE_FLIP),BS_AUTOCHECKBOX|WS_TABSTOP,ID_HIST_SKIP_ROTATE_FLIP);
    SetWindowTheme(histSkip,L"",L"");SetWindowSubclass(histSkip,CheckProc,1,reinterpret_cast<DWORD_PTR>(s));
    HWND histTip=add(3,L"STATIC",UiPick(
        L"开启后，“编辑 → 旋转/翻转画布”操作不会显示在历史记录中，也不会占用还原次数上限；还原或重做跨越翻转时会自动保持画布与像素一致。点击“确定”后立即生效。",
        L"When enabled, Edit → Rotate/Flip Canvas actions are omitted from History while preserving canvas & pixel consistency across undo/redo. Applies on OK."),SS_NOPREFIX,ID_HIST_TIP);
    if(histTip)SetWindowSubclass(histTip,TipStaticProc,3,reinterpret_cast<DWORD_PTR>(s));
    add(3,L"STATIC",L"",SS_NOPREFIX,ID_HIST_STATUS);

    // === Page 4: 笔刷优化（实验性） ===
    auto addBrushCheck=[&](int id){
        const wchar_t* lbl=TightControlLabelText(s,id);
        HWND chk=add(4,L"BUTTON",lbl?lbl:L"",BS_AUTOCHECKBOX|WS_TABSTOP,id);
        if(chk){SetWindowTheme(chk,L"",L"");SetWindowSubclass(chk,CheckProc,1,reinterpret_cast<DWORD_PTR>(s));}
        return chk;
    };
    addBrushCheck(ID_BRUSH_MASTER);
    addBrushCheck(ID_BRUSH_TIP_CURSOR);
    addBrushCheck(ID_BRUSH_GPU_VRAM);
    addBrushCheck(ID_BRUSH_OWNED_CPU);
    addBrushCheck(ID_BRUSH_VRAM_MIPMAP);
    {
        RECT r{};
        ComputePageControlRect(s,ID_BRUSH_VRAM_MIPMAP_MODE,r);
        HWND mipCombo=ControlAt(h,s,4,L"COMBOBOX",L"",CBS_DROPDOWNLIST|CBS_OWNERDRAWFIXED|CBS_HASSTRINGS|WS_VSCROLL|WS_TABSTOP,
            ID_BRUSH_VRAM_MIPMAP_MODE,r.left,r.top,r.right-r.left,110);
        if(mipCombo){
            if(!s->controls.empty()&&s->controls.back().id==ID_BRUSH_VRAM_MIPMAP_MODE)s->controls.back().height=r.bottom-r.top;
            SetWindowTheme(mipCombo,L"",L"");
            RepopulateComboItems(mipCombo,LocalizedMipmapComboItems(),2,0);
            SyncComboBoxMetrics(mipCombo,s);
            COMBOBOXINFO cbi{sizeof(cbi)};
            if(GetComboBoxInfo(mipCombo,&cbi)&&cbi.hwndList)SetWindowTheme(cbi.hwndList,L"",L"");
            SetWindowSubclass(mipCombo,ComboProc,1,reinterpret_cast<DWORD_PTR>(s));
            if(s->nativeBrushCombo)ShowWindow(mipCombo,SW_HIDE);
        }
    }
    addBrushCheck(ID_BRUSH_NATURAL_MEDIA);
    {
        RECT r{};
        ComputePageControlRect(s,ID_BRUSH_NATURAL_MEDIA_MODE,r);
        HWND natCombo=ControlAt(h,s,4,L"COMBOBOX",L"",CBS_DROPDOWNLIST|CBS_OWNERDRAWFIXED|CBS_HASSTRINGS|WS_VSCROLL|WS_TABSTOP,
            ID_BRUSH_NATURAL_MEDIA_MODE,r.left,r.top,r.right-r.left,110);
        if(natCombo){
            if(!s->controls.empty()&&s->controls.back().id==ID_BRUSH_NATURAL_MEDIA_MODE)s->controls.back().height=r.bottom-r.top;
            SetWindowTheme(natCombo,L"",L"");
            RepopulateComboItems(natCombo,LocalizedNaturalComboItems(),3,0);
            SyncComboBoxMetrics(natCombo,s);
            COMBOBOXINFO cbi{sizeof(cbi)};
            if(GetComboBoxInfo(natCombo,&cbi)&&cbi.hwndList)SetWindowTheme(cbi.hwndList,L"",L"");
            SetWindowSubclass(natCombo,ComboProc,1,reinterpret_cast<DWORD_PTR>(s));
            if(s->nativeBrushCombo)ShowWindow(natCombo,SW_HIDE);
        }
    }
    addBrushCheck(ID_BRUSH_DRAWING_OPT);
    addBrushCheck(ID_BRUSH_REGION_TAIL);
    addBrushCheck(ID_BRUSH_HOVER_DEDUP);
    addBrushCheck(ID_BRUSH_PACING);
    addBrushCheck(ID_BRUSH_DRAG_OPT);
    addBrushCheck(ID_BRUSH_PREVIEW_QUEUE);
    addBrushCheck(ID_BRUSH_CATCHUP);
    {
        RECT r{};
        ComputePageControlRect(s,ID_BRUSH_CATCHUP_GUIDE,r);
        HWND combo=ControlAt(h,s,4,L"COMBOBOX",L"",CBS_DROPDOWNLIST|CBS_OWNERDRAWFIXED|CBS_HASSTRINGS|WS_VSCROLL|WS_TABSTOP,
            ID_BRUSH_CATCHUP_GUIDE,r.left,r.top,r.right-r.left,110);
        if(combo){
            if(!s->controls.empty()&&s->controls.back().id==ID_BRUSH_CATCHUP_GUIDE)s->controls.back().height=r.bottom-r.top;
            SetWindowTheme(combo,L"",L"");
            RepopulateComboItems(combo,LocalizedCatchupComboItems(),2,0);
            SyncComboBoxMetrics(combo,s);
            COMBOBOXINFO cbi{sizeof(cbi)};
            if(GetComboBoxInfo(combo,&cbi)&&cbi.hwndList)SetWindowTheme(cbi.hwndList,L"",L"");
            SetWindowSubclass(combo,ComboProc,1,reinterpret_cast<DWORD_PTR>(s));
            if(s->nativeBrushCombo)ShowWindow(combo,SW_HIDE);
        }
    }
    addBrushCheck(ID_BRUSH_PREDICTIVE);
    HWND brushTip=add(4,L"STATIC",BrushOptionDescription(0),SS_NOPREFIX,ID_BRUSH_TIP);
    if(brushTip)SetWindowSubclass(brushTip,TipStaticProc,3,reinterpret_cast<DWORD_PTR>(s));
    add(4,L"STATIC",L"",SS_NOPREFIX,ID_BRUSH_STATUS);

    // === Page 5: 画笔浮窗 ===
    auto addHudCheck=[&](int id){
        const wchar_t* lbl=TightControlLabelText(s,id);
        HWND chk=add(5,L"BUTTON",lbl?lbl:L"",BS_AUTOCHECKBOX|WS_TABSTOP,id);
        if(chk){SetWindowTheme(chk,L"",L"");SetWindowSubclass(chk,CheckProc,1,reinterpret_cast<DWORD_PTR>(s));}
        return chk;
    };
    addHudCheck(ID_HUD_ENABLE);
    add(5,L"BUTTON",UiPick(L"恢复默认",L"Reset"),BS_OWNERDRAW|WS_TABSTOP,ID_HUD_RESET);
    add(5,L"STATIC",TightControlLabelText(s,ID_HUD_MOD_LABEL),SS_LEFT|SS_CENTERIMAGE,ID_HUD_MOD_LABEL);
    addHudCheck(ID_HUD_MOD_CTRL);
    addHudCheck(ID_HUD_MOD_ALT);
    addHudCheck(ID_HUD_MOD_SHIFT);
    add(5,L"STATIC",TightControlLabelText(s,ID_HUD_MOD_HINT),SS_LEFT|SS_CENTERIMAGE,ID_HUD_MOD_HINT);
    addHudCheck(ID_BRUSH_TIP_COLOR);
    for(size_t i=0;i<BrushSizeHudMath::kItemCount;++i){
        addHudCheck(ID_HUD_ITEM_FIRST+static_cast<int>(i));
    }
    EnsureHudAnchorGridClassRegistered();
    add(5,kHudAnchorGridClass,L"",WS_TABSTOP,ID_HUD_ANCHOR_GRID,s);
    add(5,L"STATIC",UiPick(L"参照位置：右上（光标右上方）",L"Anchor: TR (Top-Right of Cursor)"),SS_LEFT|SS_CENTERIMAGE,ID_HUD_ANCHOR_LABEL);
    wchar_t hudOxInit[16]{},hudOyInit[16]{};
    swprintf_s(hudOxInit,L"%d",s->hudDraft.offsetX);
    swprintf_s(hudOyInit,L"%d",s->hudDraft.offsetY);
    add(5,L"STATIC",BrushSizeHudMath::AnchorOffsetXLabel(s->hudDraft.anchor),SS_LEFT|SS_CENTERIMAGE,ID_HUD_OFFSET_X_LABEL);
    HWND hudOxEdit=add(5,L"EDIT",hudOxInit,ES_AUTOHSCROLL|WS_BORDER|WS_TABSTOP,ID_HUD_OFFSET_X_EDIT);
    add(5,L"STATIC",L"px",SS_LEFT|SS_CENTERIMAGE,ID_HUD_OFFSET_X_UNIT);
    add(5,L"STATIC",BrushSizeHudMath::AnchorOffsetYLabel(s->hudDraft.anchor),SS_LEFT|SS_CENTERIMAGE,ID_HUD_OFFSET_Y_LABEL);
    HWND hudOyEdit=add(5,L"EDIT",hudOyInit,ES_AUTOHSCROLL|WS_BORDER|WS_TABSTOP,ID_HUD_OFFSET_Y_EDIT);
    add(5,L"STATIC",L"px",SS_LEFT|SS_CENTERIMAGE,ID_HUD_OFFSET_Y_UNIT);
    for(HWND ed:{hudOxEdit,hudOyEdit}){
        if(ed){
            SendMessageW(ed,EM_SETLIMITTEXT,5,0);
            SetWindowSubclass(ed,NativeKeyForwardProc,2,reinterpret_cast<DWORD_PTR>(s));
            if(s->nativeEditBoxes)ShowWindow(ed,SW_HIDE);
        }
    }
    add(5,L"STATIC",UiPick(L"范围 -240–240 px，负值向光标内侧偏移，自动避让边缘",L"Range -240–240 px; negative moves inward, auto-clamps"),SS_LEFT|SS_CENTERIMAGE,ID_HUD_OFFSET_HINT);
    HWND hudTip=add(5,L"STATIC",HudOptionDescription(0),SS_NOPREFIX,ID_HUD_TIP);
    if(hudTip)SetWindowSubclass(hudTip,TipStaticProc,3,reinterpret_cast<DWORD_PTR>(s));
    add(5,L"STATIC",L"",SS_NOPREFIX,ID_HUD_STATUS);
}

static bool HandlePageCommand(HWND h,DialogState* s,WPARAM wp){
    const int id=LOWORD(wp);
    if(id==ID_UI_LANG_COMBO){
        const WORD code=HIWORD(wp);
        if(code==CBN_SELCHANGE){
            const LRESULT sel=SendMessageW(GetDlgItem(h,ID_UI_LANG_COMBO),CB_GETCURSEL,0,0);
            const auto nextMode=CspPlus::UiLanguage::SanitizeMode(static_cast<int>(sel));
            if(nextMode!=s->uiLangDraft){
                s->uiLangDraft=nextMode;
                CspPlus::UiLanguage::SetMode(nextMode);
                ApplyDialogLanguageLive(h,s);
            }else{
                InvalidateRect(GetDlgItem(h,ID_UI_LANG_COMBO),nullptr,FALSE);
            }
            return true;
        }
        if(code==CBN_DROPDOWN||code==CBN_CLOSEUP){
            InvalidateRect(GetDlgItem(h,ID_UI_LANG_COMBO),nullptr,FALSE);
            if(code==CBN_DROPDOWN)SetToolsHoverId(h,s,ID_UI_LANG_COMBO);
            else RefreshToolsHoverFromCursor(h,s);
            return true;
        }
    }
    if(id==DEFAULT_ID){
        if(s->nativeEditBoxes&&s->onSetNativeEditText)s->onSetNativeEditText(FORMAT_ID,DEFAULT_FORMAT);
        SetDlgItemTextW(h,FORMAT_ID,DEFAULT_FORMAT);
        return true;
    }
    if(id==ENABLE_ID||(id==FORMAT_ID&&HIWORD(wp)==EN_CHANGE)){RefreshWorkTimePreview(h,s);return true;}
    if(id==ID_FLIP_HOLD_INTERVAL&&HIWORD(wp)==EN_CHANGE){
        wchar_t buf[32]{};
        GetDlgItemTextW(h,ID_FLIP_HOLD_INTERVAL,buf,_countof(buf));
        uint32_t parsed=0;
        if(ParseFlipHoldIntervalSecondsToMs(buf,parsed)){
            s->flipHoldDraftMs=parsed;
            if(s->coreFeaturesLoaded)SetDlgItemTextW(h,ERROR_ID,L"");
        }
        return true;
    }
    if(id==ID_LL_ENABLE){s->layerDraft.enabled=IsDlgButtonChecked(h,ID_LL_ENABLE)==BST_CHECKED;RefreshLayerLabelControls(h,s);return true;}
    if(id==ID_LL_HIDE_OPACITY100){s->layerDraft.hideOpacity100=IsDlgButtonChecked(h,ID_LL_HIDE_OPACITY100)==BST_CHECKED;RefreshLayerLabelControls(h,s);return true;}
    if(id==ID_LL_HIDE_NORMAL_BLEND){s->layerDraft.hideNormalBlend=IsDlgButtonChecked(h,ID_LL_HIDE_NORMAL_BLEND)==BST_CHECKED;RefreshLayerLabelControls(h,s);return true;}
    if(id==ID_LL_MOVE_LEFT){if(s->layerDraft.MoveLeft(s->selectedField))RefreshLayerLabelControls(h,s);return true;}
    if(id==ID_LL_MOVE_RIGHT){if(s->layerDraft.MoveRight(s->selectedField))RefreshLayerLabelControls(h,s);return true;}
    if(id==ID_LL_MOVE_UP){if(s->layerDraft.MoveUp(s->selectedField))RefreshLayerLabelControls(h,s);return true;}
    if(id==ID_LL_MOVE_DOWN){if(s->layerDraft.MoveDown(s->selectedField))RefreshLayerLabelControls(h,s);return true;}
    if(id>=ID_LL_SEP_FIRST&&id<ID_LL_SEP_FIRST+static_cast<int>(LayerLabel::kSeparatorCount)){
        s->layerDraft.separator=static_cast<LayerLabel::Separator>(id-ID_LL_SEP_FIRST);
        RefreshLayerLabelControls(h,s);return true;
    }
    if(id==ID_LL_RESET){
        const bool keepEnabled=s->layerDraft.enabled;
        s->layerDraft=LayerLabel::DefaultStyle(keepEnabled);
        s->selectedField=LayerLabel::Field::Name;
        s->layerStatus=UiPick(L"已恢复默认排列（点击“确定”生效）。",L"Default layout restored (click OK to apply).");
        RefreshLayerLabelControls(h,s);return true;
    }
    if(id==ID_HIST_SKIP_ROTATE_FLIP){
        s->historyDraft.skipCanvasRotateFlip=IsDlgButtonChecked(h,ID_HIST_SKIP_ROTATE_FLIP)==BST_CHECKED;
        RefreshHistoryControls(h,s);
        return true;
    }
    if(id==ID_BRUSH_MASTER){s->brushDraft.master=IsDlgButtonChecked(h,id)==BST_CHECKED;RefreshBrushOptimizeControls(h,s);return true;}
    if(id==ID_BRUSH_CATCHUP){s->brushDraft.catchup=IsDlgButtonChecked(h,id)==BST_CHECKED;RefreshBrushOptimizeControls(h,s);return true;}
    if(id==ID_BRUSH_TIP_CURSOR){s->brushDraft.tipCursor=IsDlgButtonChecked(h,id)==BST_CHECKED;RefreshBrushOptimizeControls(h,s);return true;}
    if(id==ID_BRUSH_GPU_VRAM){s->brushDraft.gpuVram=IsDlgButtonChecked(h,id)==BST_CHECKED;RefreshBrushOptimizeControls(h,s);return true;}
    if(id==ID_BRUSH_OWNED_CPU){s->brushDraft.ownedCpu=IsDlgButtonChecked(h,id)==BST_CHECKED;RefreshBrushOptimizeControls(h,s);return true;}
    if(id==ID_BRUSH_VRAM_MIPMAP){
        const bool checked=IsDlgButtonChecked(h,id)==BST_CHECKED;
        if(checked){
            s->brushDraft.vramMipmap=(s->brushCrispSupported&&s->brushMipmapLastActiveMode>=2u)?2u:1u;
        }else{
            if(s->brushDraft.vramMipmap!=0u)s->brushMipmapLastActiveMode=s->brushDraft.vramMipmap;
            s->brushDraft.vramMipmap=0u;
        }
        RefreshBrushOptimizeControls(h,s);
        return true;
    }
    if(id==ID_BRUSH_VRAM_MIPMAP_MODE){
        const WORD code=HIWORD(wp);
        if(code==CBN_SELCHANGE){
            const LRESULT sel=SendMessageW(GetDlgItem(h,ID_BRUSH_VRAM_MIPMAP_MODE),CB_GETCURSEL,0,0);
            const uint8_t mode=(sel==0&&s->brushCrispSupported)?2u:1u;
            s->brushMipmapLastActiveMode=mode;
            if(s->brushDraft.vramMipmap!=0u)s->brushDraft.vramMipmap=mode;
            InvalidateRect(GetDlgItem(h,ID_BRUSH_VRAM_MIPMAP_MODE),nullptr,FALSE);
            return true;
        }
        if(code==CBN_DROPDOWN||code==CBN_CLOSEUP){
            InvalidateRect(GetDlgItem(h,ID_BRUSH_VRAM_MIPMAP_MODE),nullptr,FALSE);
            if(code==CBN_DROPDOWN)SetBrushHoverId(h,s,ID_BRUSH_VRAM_MIPMAP_MODE);
            else RefreshBrushHoverFromCursor(h,s);
            return true;
        }
    }
    if(id==ID_BRUSH_DRAWING_OPT){s->brushDraft.drawingOpt=IsDlgButtonChecked(h,id)==BST_CHECKED;RefreshBrushOptimizeControls(h,s);return true;}
    if(id==ID_BRUSH_REGION_TAIL){s->brushDraft.regionTail=IsDlgButtonChecked(h,id)==BST_CHECKED;RefreshBrushOptimizeControls(h,s);return true;}
    if(id==ID_BRUSH_HOVER_DEDUP){s->brushDraft.hoverDedup=IsDlgButtonChecked(h,id)==BST_CHECKED;RefreshBrushOptimizeControls(h,s);return true;}
    if(id==ID_BRUSH_PACING){s->brushDraft.pacing=IsDlgButtonChecked(h,id)==BST_CHECKED;RefreshBrushOptimizeControls(h,s);return true;}
    if(id==ID_BRUSH_DRAG_OPT){s->brushDraft.dragOpt=IsDlgButtonChecked(h,id)==BST_CHECKED;RefreshBrushOptimizeControls(h,s);return true;}
    if(id==ID_BRUSH_PREVIEW_QUEUE){s->brushDraft.previewQueue=IsDlgButtonChecked(h,id)==BST_CHECKED;RefreshBrushOptimizeControls(h,s);return true;}
    if(id==ID_BRUSH_TIP_COLOR){s->hudDraft.tipColorPreview=IsDlgButtonChecked(h,id)==BST_CHECKED;RefreshBrushSizeHudControls(h,s);return true;}
    if(id==ID_BRUSH_PREDICTIVE){s->brushDraft.predictiveStroke=IsDlgButtonChecked(h,id)==BST_CHECKED;RefreshBrushOptimizeControls(h,s);return true;}
    if(id==ID_BRUSH_NATURAL_MEDIA){
        const bool checked=IsDlgButtonChecked(h,id)==BST_CHECKED;
        if(checked){
            s->brushDraft.naturalMediaMode=(s->brushNaturalMediaLastActiveMode>=1u&&s->brushNaturalMediaLastActiveMode<=3u)
                ?s->brushNaturalMediaLastActiveMode:3u;
        }else{
            if(s->brushDraft.naturalMediaMode!=0u)s->brushNaturalMediaLastActiveMode=s->brushDraft.naturalMediaMode;
            s->brushDraft.naturalMediaMode=0u;
        }
        RefreshBrushOptimizeControls(h,s);
        return true;
    }
    if(id==ID_BRUSH_NATURAL_MEDIA_MODE){
        const WORD code=HIWORD(wp);
        if(code==CBN_SELCHANGE){
            const LRESULT sel=SendMessageW(GetDlgItem(h,ID_BRUSH_NATURAL_MEDIA_MODE),CB_GETCURSEL,0,0);
            const uint8_t mode=ComboIndexToNaturalMediaMode(sel);
            s->brushNaturalMediaLastActiveMode=mode;
            if(s->brushDraft.naturalMediaMode!=0u)s->brushDraft.naturalMediaMode=mode;
            InvalidateRect(GetDlgItem(h,ID_BRUSH_NATURAL_MEDIA_MODE),nullptr,FALSE);
            return true;
        }
        if(code==CBN_DROPDOWN||code==CBN_CLOSEUP){
            InvalidateRect(GetDlgItem(h,ID_BRUSH_NATURAL_MEDIA_MODE),nullptr,FALSE);
            if(code==CBN_DROPDOWN)SetBrushHoverId(h,s,ID_BRUSH_NATURAL_MEDIA_MODE);
            else RefreshBrushHoverFromCursor(h,s);
            return true;
        }
    }
    if(id==ID_BRUSH_CATCHUP_GUIDE){
        const WORD code=HIWORD(wp);
        if(code==CBN_SELCHANGE){
            const LRESULT sel=SendMessageW(GetDlgItem(h,ID_BRUSH_CATCHUP_GUIDE),CB_GETCURSEL,0,0);
            s->brushDraft.catchupShowPath=(sel!=1);
            InvalidateRect(GetDlgItem(h,ID_BRUSH_CATCHUP_GUIDE),nullptr,FALSE);
            return true;
        }
        if(code==CBN_DROPDOWN||code==CBN_CLOSEUP){
            InvalidateRect(GetDlgItem(h,ID_BRUSH_CATCHUP_GUIDE),nullptr,FALSE);
            if(code==CBN_DROPDOWN)SetBrushHoverId(h,s,ID_BRUSH_CATCHUP_GUIDE);
            else RefreshBrushHoverFromCursor(h,s);
            return true;
        }
    }
    if(id==ID_HUD_ENABLE){
        s->hudDraft.enabled=IsDlgButtonChecked(h,ID_HUD_ENABLE)==BST_CHECKED;
        RefreshBrushSizeHudControls(h,s);
        return true;
    }
    if(id==ID_HUD_MOD_CTRL||id==ID_HUD_MOD_ALT||id==ID_HUD_MOD_SHIFT){
        const uint32_t bit=(id==ID_HUD_MOD_CTRL)?BrushSizeHudMath::kModCtrl
                          :(id==ID_HUD_MOD_ALT?BrushSizeHudMath::kModAlt:BrushSizeHudMath::kModShift);
        if(IsDlgButtonChecked(h,id)==BST_CHECKED)s->hudDraft.triggerMods|=bit;
        else s->hudDraft.triggerMods&=~bit;
        RefreshBrushSizeHudControls(h,s);
        return true;
    }
    if(id==ID_HUD_RESET){
        const bool keepEnabled=s->hudDraft.enabled;
        const bool keepTipColor=s->hudDraft.tipColorPreview;
        s->hudDraft=BrushSizeHudMath::DefaultConfig();
        s->hudDraft.enabled=keepEnabled;
        s->hudDraft.tipColorPreview=keepTipColor;
        RefreshBrushSizeHudControls(h,s,true);
        return true;
    }
    if(id>=ID_HUD_ITEM_FIRST&&id<ID_HUD_ITEM_FIRST+static_cast<int>(BrushSizeHudMath::kItemCount)){
        const auto bit=BrushSizeHudMath::ItemBit(static_cast<BrushSizeHudMath::ItemId>(id-ID_HUD_ITEM_FIRST));
        if(IsDlgButtonChecked(h,id)==BST_CHECKED)s->hudDraft.itemMask|=bit;
        else s->hudDraft.itemMask&=~bit;
        RefreshBrushSizeHudControls(h,s);
        return true;
    }
    if((id==ID_HUD_OFFSET_X_EDIT||id==ID_HUD_OFFSET_Y_EDIT)&&HIWORD(wp)==EN_CHANGE){
        wchar_t buf[32]{};
        GetDlgItemTextW(h,id,buf,_countof(buf));
        int parsed=0;
        if(BrushSizeHudMath::ParseOffsetPxText(buf,parsed)){
            if(id==ID_HUD_OFFSET_X_EDIT)s->hudDraft.offsetX=parsed;
            else s->hudDraft.offsetY=parsed;
            if(s->hudAvailable)RefreshBrushSizeHudControls(h,s);
        }else if(s->hudAvailable){
            SetDlgItemTextW(h,ID_HUD_STATUS,UiPick(L"偏移距离请输入 -240–240 之间的整数（单位 px）。",L"Offset must be an integer from -240 to 240 px."));
        }
        return true;
    }
    return false;
}
static INT_PTR HandlePageCtlColor(HWND h,DialogState* s,UINT msg,WPARAM wp,LPARAM lp){
    if(msg==WM_CTLCOLORDLG)return reinterpret_cast<INT_PTR>(s->nativeHosted?s->body:s->bg);
    if(msg==WM_CTLCOLOREDIT||msg==WM_CTLCOLORLISTBOX){SetTextColor(reinterpret_cast<HDC>(wp),s->text);SetBkColor(reinterpret_cast<HDC>(wp),s->control);return reinterpret_cast<INT_PTR>(s->input);}
    HWND ctrl=reinterpret_cast<HWND>(lp);
    if(ctrl==GetDlgItem(h,FORMAT_ID)||ctrl==GetDlgItem(h,ID_FLIP_HOLD_INTERVAL)||
       ctrl==GetDlgItem(h,ID_HUD_OFFSET_X_EDIT)||ctrl==GetDlgItem(h,ID_HUD_OFFSET_Y_EDIT)){
        SetTextColor(reinterpret_cast<HDC>(wp),IsWindowEnabled(ctrl)?s->text:ThemeColor(34*12,s->muted));
        SetBkColor(reinterpret_cast<HDC>(wp),s->control);return reinterpret_cast<INT_PTR>(s->input);
    }
    const bool isMuted=(ctrl==GetDlgItem(h,ID_LL_STATUS)||ctrl==GetDlgItem(h,ID_HIST_STATUS)||ctrl==GetDlgItem(h,ID_BRUSH_STATUS)||
        ctrl==GetDlgItem(h,ID_HUD_STATUS)||ctrl==GetDlgItem(h,ID_HUD_OFFSET_HINT)||ctrl==GetDlgItem(h,ID_HUD_MOD_HINT)||
        ctrl==GetDlgItem(h,STATIC_FLIP_HOLD_UNIT_ID)||
        ((ctrl==GetDlgItem(h,STATIC_FLIP_HOLD_LABEL_ID)||
          ctrl==GetDlgItem(h,ID_HUD_MOD_LABEL)||
          ctrl==GetDlgItem(h,ID_HUD_ANCHOR_LABEL)||
          ctrl==GetDlgItem(h,ID_HUD_OFFSET_X_LABEL)||ctrl==GetDlgItem(h,ID_HUD_OFFSET_X_UNIT)||
          ctrl==GetDlgItem(h,ID_HUD_OFFSET_Y_LABEL)||ctrl==GetDlgItem(h,ID_HUD_OFFSET_Y_UNIT))&&!IsWindowEnabled(ctrl)));
    SetTextColor(reinterpret_cast<HDC>(wp),isMuted?s->muted:s->text);
    SetBkColor(reinterpret_cast<HDC>(wp),s->pageBg);
    return reinterpret_cast<INT_PTR>(s->body);
}

static bool CommitAllSettingsPages(HWND h,DialogState* s){
    s->lastCommitError.clear();
    // 1. Validate Flip hold interval (when available) & Work-Time format before saving anything.
    uint32_t parsedHoldMs=s->initialFlipHoldMs;
    if(CanvasFlipModule::Available()){
        wchar_t holdBuf[32]{};
        GetDlgItemTextW(h,ID_FLIP_HOLD_INTERVAL,holdBuf,_countof(holdBuf));
        if(!ParseFlipHoldIntervalSecondsToMs(holdBuf,parsedHoldMs)){
            s->lastCommitError=UiPick(L"长按间隔请输入 0~1 之间的数字（单位 s，允许小数）。",L"Hold interval must be a number from 0 to 1 s (decimals allowed).");
            SwitchSettingsPage(h,s,SettingsPage::Tools,true);
            SetDlgItemTextW(h,ERROR_ID,s->lastCommitError.c_str());
            return false;
        }
        s->flipHoldDraftMs=parsedHoldMs;
    }

    RefreshWorkTimePreview(h,s);
    std::wstring wtOut,wtErr;
    if(s->workTimeDraft.enabled&&!FormatDuration(s->workTimeDraft.pattern,0,wtOut,wtErr)){
        s->lastCommitError=wtErr.empty()?UiPick(L"作画时间格式无效。",L"Invalid work-time format."):wtErr;
        SwitchSettingsPage(h,s,SettingsPage::WorkTime,true);
        return false;
    }
    if(!s->workTimeDraft.enabled&&!FormatDuration(s->workTimeDraft.pattern,0,wtOut,wtErr)){
        s->workTimeDraft.pattern=GetWorkTimeStyle().pattern;
    }

    // 1b. Save global UI language preference if modified.
    if(s->uiLangDraft!=s->initialUiLang){
        if(!SaveUiLanguageMode(s->uiLangDraft)){
            s->lastCommitError=UiPick(L"无法保存界面语言配置，请检查安装目录的写入权限。",L"Failed to save UI language preference. Check config write permissions.");
            SwitchSettingsPage(h,s,SettingsPage::Tools,true);
            SetDlgItemTextW(h,ERROR_ID,s->lastCommitError.c_str());
            return false;
        }
        s->initialUiLang=s->uiLangDraft;
    }

    // 2. Save Global Switches page if any core or companion feature is available and modified.
    //    Strictly preserve every unavailable bit (and SmoothBrush) untouched.
    if(s->coreFeaturesLoaded||(s->features.available&kCompanionFunctionMask)!=0){
        const uint32_t availMask=s->features.available&~CspFeatures::SmoothBrush;
        const uint32_t requested=(ReadFunctionSelection(h,s->functionLayout)&availMask)|
            (s->initialFeatures.enabled&~availMask);
        if(requested!=s->initialFeatures.enabled){
            if(!SaveFunctionSettings(requested,s->coreFeaturesLoaded)){
                s->lastCommitError=*VhsvModule::LastError()?VhsvModule::LastError()
                    :UiPick(L"设置未完成，请查看核心日志；关闭后重新打开可查看实际状态。",L"Settings did not finish saving. Check the core log and reopen to verify.");
                SwitchSettingsPage(h,s,SettingsPage::Tools,true);
                SetDlgItemTextW(h,ERROR_ID,s->lastCommitError.c_str());
                return false;
            }
            s->initialFeatures.enabled=requested;
        }
    }
    if(CanvasFlipModule::Available()&&parsedHoldMs!=s->initialFlipHoldMs){
        if(!SaveCanvasFlipHoldIntervalMs(parsedHoldMs)){
            s->lastCommitError=UiPick(L"无法保存智能翻转长按间隔，请检查安装目录的写入权限。",L"Failed to save Smart Flip hold interval. Check config write permissions.");
            SwitchSettingsPage(h,s,SettingsPage::Tools,true);
            SetDlgItemTextW(h,ERROR_ID,s->lastCommitError.c_str());
            return false;
        }
        s->initialFlipHoldMs=parsedHoldMs;
    }

    // 3. Save Layer Label page if supported and modified.
    if(IsLayerLabelCapSupported()&&!s->layerDraft.SameConfig(s->initialLayerStyle)){
        if(!SaveLayerLabelStyle(s->layerDraft)){
            s->lastCommitError=UiPick(L"无法保存图层文字样式配置，请检查安装目录的写入权限。",L"Failed to save Layer Label settings. Check config write permissions.");
            SwitchSettingsPage(h,s,SettingsPage::LayerLabel,true);
            s->layerStatus=s->lastCommitError;
            SetDlgItemTextW(h,ID_LL_STATUS,s->layerStatus.c_str());
            return false;
        }
        s->initialLayerStyle=s->layerDraft;
    }

    // 4. Save Work-Time page if modified.
    if(s->workTimeDraft.enabled!=s->initialWorkTime.enabled||s->workTimeDraft.pattern!=s->initialWorkTime.pattern){
        if(!SaveStyle(s->workTimeDraft.enabled,s->workTimeDraft.pattern)){
            s->lastCommitError=UiPick(L"无法保存工作时间配置，请检查安装目录的写入权限。",L"Failed to save Work Time settings. Check config write permissions.");
            SwitchSettingsPage(h,s,SettingsPage::WorkTime,true);
            SetDlgItemTextW(h,WORKTIME_ERROR_ID,s->lastCommitError.c_str());
            return false;
        }
        s->initialWorkTime=s->workTimeDraft;
    }

    // 5. Save History page only if available and modified (preserve INI when unavailable).
    if(HistoryModule::Available()&&s->historyDraft.skipCanvasRotateFlip!=s->initialHistory.skipCanvasRotateFlip){
        if(!SaveHistorySettings(s->historyDraft)){
            s->lastCommitError=UiPick(L"无法保存历史记录配置，请检查安装目录的写入权限。",L"Failed to save History settings. Check config write permissions.");
            SwitchSettingsPage(h,s,SettingsPage::History,true);
            SetDlgItemTextW(h,ID_HIST_STATUS,s->lastCommitError.c_str());
            return false;
        }
        s->initialHistory=s->historyDraft;
    }

    // 6. Save Brush Optimization page if available and modified (or pending startup apply).
    if(s->brushAvailable&&!s->brushBusy&&(s->brushDraft!=s->initialBrush||!BrushOptimizeBridge::startupApplied)){
        std::wstring brushErr;
        if(!SaveBrushOptimizeSettings(s->brushDraft,&brushErr)){
            s->lastCommitError=brushErr.empty()?UiPick(L"无法保存笔刷优化配置，请检查安装目录的写入权限。",L"Failed to save Brush Optimization settings. Check config write permissions."):brushErr;
            SwitchSettingsPage(h,s,SettingsPage::BrushOptimize,true);
            SetDlgItemTextW(h,ID_BRUSH_STATUS,s->lastCommitError.c_str());
            return false;
        }
        s->initialBrush=s->brushDraft;
    }

    // 7. Validate & save Brush-Size Floating HUD page if available.
    if(s->hudAvailable){
        if(BrushSizeHudMath::AnchorUsesOffsetX(s->hudDraft.anchor)){
            wchar_t bufX[32]{};
            GetDlgItemTextW(h,ID_HUD_OFFSET_X_EDIT,bufX,_countof(bufX));
            int pxX=0;
            if(!BrushSizeHudMath::ParseOffsetPxText(bufX,pxX)){
                s->lastCommitError=UiPick(L"水平偏移距离请输入 -240–240 之间的整数（单位 px）。",L"Horizontal offset must be an integer from -240 to 240 px.");
                SwitchSettingsPage(h,s,SettingsPage::BrushSizeHud,true);
                SetDlgItemTextW(h,ID_HUD_STATUS,s->lastCommitError.c_str());
                return false;
            }
            s->hudDraft.offsetX=pxX;
        }
        if(BrushSizeHudMath::AnchorUsesOffsetY(s->hudDraft.anchor)){
            wchar_t bufY[32]{};
            GetDlgItemTextW(h,ID_HUD_OFFSET_Y_EDIT,bufY,_countof(bufY));
            int pxY=0;
            if(!BrushSizeHudMath::ParseOffsetPxText(bufY,pxY)){
                s->lastCommitError=UiPick(L"垂直偏移距离请输入 -240–240 之间的整数（单位 px）。",L"Vertical offset must be an integer from -240 to 240 px.");
                SwitchSettingsPage(h,s,SettingsPage::BrushSizeHud,true);
                SetDlgItemTextW(h,ID_HUD_STATUS,s->lastCommitError.c_str());
                return false;
            }
            s->hudDraft.offsetY=pxY;
        }
        if(s->hudDraft!=s->initialHud){
            if(!SaveBrushSizeHudSettings(s->hudDraft)){
                s->lastCommitError=UiPick(L"无法保存画笔浮窗配置，请检查安装目录的写入权限。",L"Failed to save Brush Quick HUD settings. Check config write permissions.");
                SwitchSettingsPage(h,s,SettingsPage::BrushSizeHud,true);
                SetDlgItemTextW(h,ID_HUD_STATUS,s->lastCommitError.c_str());
                return false;
            }
            s->initialHud=s->hudDraft;
        }
    }
    return true;
}

// ============================================================================
// CSP 5.1.5 Real Native Preferences Window Host (0xbe0001 + 0xbe0002/04/06/08)
// ============================================================================
namespace NativePrefHost {
struct Guard { uintptr_t rva; size_t size; unsigned char bytes[26]; };
// Strict byte guards against live CSP 5.1.5 (6a80a8ff...). Every function entry,
// PWWindow::osWin (+0x20), PWOSWindow::hwnd (+0xd0), and OK modal prop ID call site
// is verified before any native pointer is touched.
static constexpr Guard kGuards[]={
    {0x1834b0,16,{0x40,0x53,0x48,0x83,0xec,0x20,0x48,0x8b,0x19,0x48,0x85,0xdb,0x74,0x37,0x48,0x89}}, // ReleaseControl
    {0x20eaf40,16,{0x40,0x53,0x48,0x83,0xec,0x20,0x48,0x8d,0x05,0xf3,0xe9,0x4e,0x02,0x48,0x8b,0xd9}}, // StringCtor
    {0x20eaf70,16,{0x40,0x53,0x48,0x83,0xec,0x20,0x48,0x8d,0x05,0xc3,0xe9,0x4e,0x02,0x48,0x89,0x01}}, // StringDtor
    {0x20ebe10,16,{0x48,0x89,0x5c,0x24,0x18,0x55,0x56,0x57,0x41,0x56,0x41,0x57,0x48,0x83,0xec,0x60}}, // StringResize
    {0xf62730,16,{0x40,0x53,0x48,0x81,0xec,0x90,0x00,0x00,0x00,0x48,0x8b,0x05,0xe8,0x8b,0x26,0x04}}, // GetPrefResourceBundle
    {0x19da4b0,16,{0x40,0x53,0x56,0x57,0x48,0x81,0xec,0x20,0x01,0x00,0x00,0x48,0x8b,0x05,0x66,0x0e}}, // ViewFactory
    {0x1a0cdd0,16,{0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x4c,0x24,0x08,0x57,0x48,0x83,0xec,0x30,0x48}}, // WindowCreate
    {0x19f7890,16,{0x48,0x89,0x5c,0x24,0x18,0x48,0x89,0x74,0x24,0x20,0x55,0x57,0x41,0x55,0x41,0x56}}, // WindowSetContentView
    {0x19c9ac0,16,{0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x6c,0x24,0x10,0x56,0x57,0x41,0x56,0x48,0x83}}, // ViewFindChild
    {0x19c7500,16,{0x40,0x53,0x48,0x83,0xec,0x50,0x48,0x8b,0x05,0x1b,0x3e,0x80,0x03,0x48,0x33,0xc4}}, // ViewGetRect
    {0x19d0eb0,16,{0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x55,0x57,0x41,0x56,0x48,0x8b}}, // ViewConvertRectToWindow
    {0x19d60a0,16,{0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x48,0x89,0x7c,0x24,0x20,0x55}}, // ViewSetVisible
    {0x19d4dc0,16,{0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x55,0x57,0x41,0x56,0x48,0x8d}}, // ViewSetEnabled
    {0x1a146f0,16,{0x48,0x89,0x5c,0x24,0x18,0x55,0x56,0x57,0x48,0x8d,0xac,0x24,0x00,0xfd,0xff,0xff}}, // WindowSetTitle
    {0x19f5520,16,{0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x7c,0x24,0x18,0x55,0x48,0x8d,0x6c,0x24,0xa9}}, // WindowCenter
    {0x1a14b50,16,{0x48,0x89,0x5c,0x24,0x18,0x48,0x89,0x74,0x24,0x20,0x57,0x48,0x81,0xec,0x10,0x01}}, // WindowShow
    {0x1a14bd5,11,{0x8b,0xd3,0x48,0x8b,0x4f,0x20,0xe8,0x40,0xba,0x13,0x00}}, // WindowShowOsWinOffset (+0x20)
    {0x19f6030,16,{0x48,0x89,0x5c,0x24,0x08,0x57,0x48,0x83,0xec,0x20,0x48,0x8b,0xd9,0xe8,0x3e,0xe5}}, // WindowRunModal
    {0x19f7880,9,{0x48,0x8b,0x49,0x20,0xe9,0xe7,0xba,0x14,0x00}}, // WindowClose
    {0x1b43100,26,{0x48,0x89,0x4c,0x24,0x08,0x53,0x48,0x83,0xec,0x20,0x48,0x8b,0xd9,0x48,0x85,0xc9,0x74,0x7b,0x48,0x83,0xb9,0xd0,0x00,0x00,0x00,0x00}}, // OsWindowRunModalHwnd (+0xd0)
    {0x19e58f0,16,{0x40,0x53,0x48,0x83,0xec,0x30,0x48,0x8b,0xd9,0x48,0x89,0x4c,0x24,0x28,0x48,0x8d}}, // GetPropId
    {0xdc760d,16,{0x8b,0xd8,0x48,0x8d,0x0d,0xda,0x16,0x7a,0x04,0xe8,0xd5,0xe2,0xc1,0x00,0x3b,0xd8}}, // PrefOkPropCallSite (0x5568cf0)
    {0x1b04db0,16,{0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x4c,0x24,0x08,0x57,0x48,0x83,0xec,0x50,0x48}}, // ListBoxSetItems
    {0x1b04c70,16,{0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x4c,0x24,0x08,0x57,0x48,0x83,0xec,0x40,0x8b}}, // ListBoxSetSelected
    {0x1b04730,16,{0x48,0x89,0x4c,0x24,0x08,0x53,0x55,0x56,0x57,0x48,0x83,0xec,0x68,0x8b,0xea,0x48}}, // ListBoxConfigure
    {0x1b02330,16,{0x48,0x89,0x4c,0x24,0x08,0x53,0x56,0x57,0x41,0x56,0x48,0x83,0xec,0x68,0x4c,0x8b}}, // ListBoxGetSelected
};
// Strict byte guards for CSP 5.1.5 native Preferences PWPopupButton (0xbe0003) & view reparenting.
// Verified independently so any mismatch degrades gracefully to the Win32 COMBOBOX without losing
// the 0xbe0001 native Preferences shell.
static constexpr uintptr_t kPopupButtonVtableRva=0x4599400;
static constexpr Guard kComboGuards[]={
    {0x19d2a00,16,{0x40,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x56,0x41,0x57,0x48,0x8d,0x6c,0x24,0xd9}}, // ViewRemoveFromSuperView
    {0x19c72e0,16,{0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x74,0x24,0x20,0x48,0x89,0x54,0x24,0x10,0x55}}, // ViewAddSubView
    {0x1a6eb60,16,{0x48,0x89,0x5c,0x24,0x08,0x57,0x48,0x83,0xec,0x40,0x48,0x8b,0xd9,0xe8,0x9e,0x64}}, // PopupButtonSetRect
    {0x1a6ec90,16,{0x4c,0x8b,0xdc,0x49,0x89,0x5b,0x10,0x49,0x89,0x4b,0x08,0x55,0x56,0x57,0x48,0x83}}, // PopupButtonSetItems
    {0x1a6e910,16,{0x4c,0x8b,0xdc,0x49,0x89,0x5b,0x10,0x49,0x89,0x4b,0x08,0x57,0x48,0x83,0xec,0x40}}, // PopupButtonSetSelected
    {0x1a6ae30,16,{0x48,0x89,0x4c,0x24,0x08,0x53,0x56,0x57,0x48,0x83,0xec,0x30,0x48,0x8b,0xd9,0x48}}, // PopupButtonGetSelected
};
// Strict byte guards for CSP 5.1.5 native single-line text input (PWEditBox).
// Verified independently so any mismatch degrades gracefully to Win32 EDIT controls.
static constexpr uintptr_t kEditBoxVtableRva=0x4598248;
static constexpr Guard kEditGuards[]={
    {0x19c72e0,16,{0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x74,0x24,0x20,0x48,0x89,0x54,0x24,0x10,0x55}}, // ViewAddSubView
    {0x19d5010,16,{0x40,0x55,0x56,0x48,0x81,0xec,0xb8,0x00,0x00,0x00,0x48,0x8b,0x05,0x07,0x63,0x7f}}, // ViewSetRect
    {0x19d1d90,16,{0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x7c,0x24,0x18,0x55,0x48,0x8d,0x6c,0x24,0xa9}}, // ViewInvalidate
    {0x1a4de00,16,{0x48,0x89,0x5c,0x24,0x20,0x48,0x89,0x4c,0x24,0x08,0x55,0x56,0x57,0x48,0x83,0xec}}, // EditBoxCreate
    {0x1a4f250,16,{0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x4c,0x24,0x08,0x57,0x48,0x83,0xec,0x30,0x48}}, // EditBoxSetText
    {0x1a4c940,14,{0x48,0x81,0xc1,0x40,0x02,0x00,0x00,0x48,0x8b,0x01,0x48,0xff,0x60,0x10}}, // EditBoxGetLiveText (PWTextInput::GetText)
    {0x1a4f2f0,14,{0x48,0x81,0xc1,0x40,0x02,0x00,0x00,0x48,0x8b,0x01,0x48,0xff,0x60,0x08}}, // EditBoxSetLiveText (PWTextInput::SetText)
    {0x1a4ed80,16,{0x48,0x89,0x5c,0x24,0x20,0x89,0x54,0x24,0x10,0x48,0x89,0x4c,0x24,0x08,0x57,0x48}}, // EditBoxSetMaxLen
};

struct Shared { void* object=nullptr; void* control=nullptr; };
struct WindowCreateParam { int32_t a,b,c,d; };
struct PwRect { int32_t left,top,right,bottom; };
struct FakeStringVec { Shared* begin; Shared* end; Shared* cap; };

struct Api {
    void(*releaseControl)(void**)=nullptr;
    void*(*stringCtor)(void*)=nullptr;
    void(*stringDtor)(void*)=nullptr;
    wchar_t*(*stringResize)(void*,int)=nullptr;
    Shared*(*getPrefResource)(Shared*)=nullptr;
    Shared*(*viewFactory)(Shared*,unsigned,Shared*)=nullptr;
    Shared*(*windowCreate)(Shared*,const WindowCreateParam*)=nullptr;
    void(*windowSetContentView)(void*,Shared*)=nullptr;
    Shared*(*viewFindChild)(void*,Shared*,unsigned)=nullptr;
    void(*viewGetRect)(void*,PwRect*)=nullptr;
    void(*viewConvertRectToWindow)(void*,PwRect*,const PwRect*)=nullptr;
    void(*viewSetVisible)(void*,int)=nullptr;
    void(*viewSetEnabled)(void*,int)=nullptr;
    void(*windowSetTitle)(void*,void*)=nullptr;
    void(*windowCenter)(void*)=nullptr;
    void(*windowShow)(void*,int)=nullptr;
    int(*windowRunModal)(void*)=nullptr;
    void(*windowClose)(void*)=nullptr;
    int(*getPropId)(void*)=nullptr;
    void* okPropGlobal=nullptr;
    void(*listBoxSetItems)(Shared*,const FakeStringVec*)=nullptr;
    void(*listBoxSetSelected)(Shared*,int)=nullptr;
    void(*listBoxConfigure)(Shared*,int)=nullptr;
    int(*listBoxGetSelected)(Shared*)=nullptr;
    void(*viewRemoveFromSuperView)(void*)=nullptr;
    void(*viewAddSubView)(void*,Shared*)=nullptr;
    void(*viewSetRect)(void*,const PwRect*)=nullptr;
    void(*viewInvalidate)(void*)=nullptr;
    void(*popupButtonSetRect)(void*,const PwRect*)=nullptr;
    void(*popupButtonSetItems)(Shared*,const FakeStringVec*)=nullptr;
    void(*popupButtonSetSelected)(Shared*,int)=nullptr;
    int(*popupButtonGetSelected)(Shared*)=nullptr;
    Shared*(*editBoxCreate)(Shared*)=nullptr;
    void(*editBoxSetText)(Shared*,const void*)=nullptr;
    void(*editBoxGetLiveText)(void*,void*)=nullptr;
    void(*editBoxSetLiveText)(void*,const void*)=nullptr;
    void(*editBoxSetMaxLen)(Shared*,int)=nullptr;
};

static Api gApi{};
static CspProfileV2::NativePrefBinding gBinding{};
static uint32_t gDialogResId=0x00be0001u;
static uint32_t gPopupResId=0x00be0003u;
static uintptr_t gPopupButtonVtableRva=kPopupButtonVtableRva;
static uintptr_t gEditBoxVtableRva=kEditBoxVtableRva;
static uint16_t gOffPwWindowOsWin=0x20;
static uint16_t gOffPwOsWindowHwnd=0xd0;
static uint16_t gOffPwStringHeapPtr=0x08;
static uint16_t gOffPwStringLen=0x18;
static uint16_t gOffPwStringInlineBuf=0x20;
static bool gChecked=false;
static bool gReady=false;
static bool gComboReady=false;
static bool gEditReady=false;

static void SetBinding(const CspProfileV2::NativePrefBinding* binding) noexcept {
    if(binding&&binding->present){
        gBinding=*binding;
    } else {
        gBinding={};
    }
    gChecked=false;
    gReady=false;
    gComboReady=false;
    gEditReady=false;
}

static bool ReadSafe(uintptr_t addr,void* dst,size_t n){
    SIZE_T got=0;
    return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(addr),dst,n,&got)!=FALSE&&got==n;
}
static bool VerifyGuardList(const unsigned char* base,const Guard* list,size_t count,const char* tag){
    if(!base)return false;
    for(size_t i=0;i<count;++i){
        const auto& g=list[i];
        std::array<unsigned char,26> buf{};
        if(!ReadSafe(reinterpret_cast<uintptr_t>(base+g.rva),buf.data(),g.size)||
           std::memcmp(buf.data(),g.bytes,g.size)!=0){
            char msg[160];
            sprintf_s(msg,"%s: guard mismatch at RVA 0x%llx; falling back.",tag,static_cast<unsigned long long>(g.rva));
            CspIdleLog(msg);
            return false;
        }
    }
    return true;
}
static bool VerifyGuards(const unsigned char* base){
    return VerifyGuardList(base,kGuards,_countof(kGuards),"NativePrefHost");
}
static bool VerifyComboGuards(const unsigned char* base){
    return VerifyGuardList(base,kComboGuards,_countof(kComboGuards),"NativePrefHost(PWPopupButton)");
}
static bool VerifyEditGuards(const unsigned char* base){
    return VerifyGuardList(base,kEditGuards,_countof(kEditGuards),"NativePrefHost(PWEditBox)");
}
template<class T> static void BindFn(T& dst,uintptr_t rva){dst=reinterpret_cast<T>(host+rva);}
static bool Prepare(){
    if(gChecked)return gReady;
    gChecked=true;
    gReady=false;
    gComboReady=false;
    gEditReady=false;
    if(!host)return false;

    if(gBinding.present){
        const auto baseAddr=reinterpret_cast<uintptr_t>(host);
        if(CspProfileV2::VerifyGuards(baseAddr,gBinding.shellGuards,CspProfileV2::DefaultProcessMemReader)!=CspProfileV2::ModuleStatus::Ready){
            CspIdleLog("NativePrefHost: Profile v2 shell guard mismatch; falling back.");
            return false;
        }
        if(gBinding.hasGuardOkPropGlobal&&
           CspProfileV2::VerifyGuardAndRead(baseAddr,gBinding.guardOkPropGlobal,CspProfileV2::DefaultProcessMemReader,nullptr)!=CspProfileV2::ModuleStatus::Ready){
            CspIdleLog("NativePrefHost: Profile v2 prefOkPropGlobal DataRef guard mismatch; falling back.");
            return false;
        }
        BindFn(gApi.releaseControl,gBinding.rvaReleaseControl);
        BindFn(gApi.stringCtor,gBinding.rvaStringCtor);
        BindFn(gApi.stringDtor,gBinding.rvaStringDtor);
        BindFn(gApi.stringResize,gBinding.rvaStringResize);
        BindFn(gApi.getPrefResource,gBinding.rvaGetPrefResource);
        BindFn(gApi.viewFactory,gBinding.rvaViewFactory);
        BindFn(gApi.windowCreate,gBinding.rvaWindowCreate);
        BindFn(gApi.windowSetContentView,gBinding.rvaWindowSetContentView);
        BindFn(gApi.viewFindChild,gBinding.rvaViewFindChild);
        BindFn(gApi.viewGetRect,gBinding.rvaViewGetRect);
        BindFn(gApi.viewConvertRectToWindow,gBinding.rvaViewConvertRectToWindow);
        BindFn(gApi.viewSetVisible,gBinding.rvaViewSetVisible);
        BindFn(gApi.viewSetEnabled,gBinding.rvaViewSetEnabled);
        BindFn(gApi.windowSetTitle,gBinding.rvaWindowSetTitle);
        BindFn(gApi.windowCenter,gBinding.rvaWindowCenter);
        BindFn(gApi.windowShow,gBinding.rvaWindowShow);
        BindFn(gApi.windowRunModal,gBinding.rvaWindowRunModal);
        BindFn(gApi.windowClose,gBinding.rvaWindowClose);
        BindFn(gApi.getPropId,gBinding.rvaGetPropId);
        gApi.okPropGlobal=host+gBinding.rvaOkPropGlobal;
        BindFn(gApi.listBoxSetItems,gBinding.rvaListBoxSetItems);
        BindFn(gApi.listBoxSetSelected,gBinding.rvaListBoxSetSelected);
        BindFn(gApi.listBoxConfigure,gBinding.rvaListBoxConfigure);
        BindFn(gApi.listBoxGetSelected,gBinding.rvaListBoxGetSelected);
        gDialogResId=gBinding.prefDialogResId;
        gPopupResId=gBinding.prefPopupBtnResId;
        gOffPwWindowOsWin=gBinding.offPwWindowOsWin;
        gOffPwOsWindowHwnd=gBinding.offPwOsWindowHwnd;
        gOffPwStringHeapPtr=gBinding.offPwStringHeapPtr;
        gOffPwStringLen=gBinding.offPwStringLen;
        gOffPwStringInlineBuf=gBinding.offPwStringInlineBuf;

        if(gBinding.hasPopup&&
           CspProfileV2::VerifyGuards(baseAddr,gBinding.popupGuards,CspProfileV2::DefaultProcessMemReader)==CspProfileV2::ModuleStatus::Ready){
            BindFn(gApi.viewRemoveFromSuperView,gBinding.rvaViewRemoveFromSuperView);
            BindFn(gApi.viewAddSubView,gBinding.rvaViewAddSubView);
            BindFn(gApi.popupButtonSetRect,gBinding.rvaPopupButtonSetRect);
            BindFn(gApi.popupButtonSetItems,gBinding.rvaPopupButtonSetItems);
            BindFn(gApi.popupButtonSetSelected,gBinding.rvaPopupButtonSetSelected);
            BindFn(gApi.popupButtonGetSelected,gBinding.rvaPopupButtonGetSelected);
            gPopupButtonVtableRva=gBinding.rvaVtPopupButton;
            gComboReady=true;
        }
        if(gBinding.hasEditBox&&
           CspProfileV2::VerifyGuards(baseAddr,gBinding.editGuards,CspProfileV2::DefaultProcessMemReader)==CspProfileV2::ModuleStatus::Ready){
            BindFn(gApi.viewAddSubView,gBinding.rvaEditViewAddSubView);
            BindFn(gApi.viewSetRect,gBinding.rvaViewSetRect);
            BindFn(gApi.viewInvalidate,gBinding.rvaViewInvalidate);
            BindFn(gApi.editBoxCreate,gBinding.rvaEditBoxCreate);
            BindFn(gApi.editBoxSetText,gBinding.rvaEditBoxSetText);
            BindFn(gApi.editBoxGetLiveText,gBinding.rvaEditBoxGetLiveText);
            BindFn(gApi.editBoxSetLiveText,gBinding.rvaEditBoxSetLiveText);
            BindFn(gApi.editBoxSetMaxLen,gBinding.rvaEditBoxSetMaxLen);
            gEditBoxVtableRva=gBinding.rvaVtEditBox;
            gEditReady=true;
        }
        {
            char msg[240];
            sprintf_s(msg,"NativePrefHost: Profile v2 shell verified (resId=0x%x, shellGuards=%zu, PWPopupButton=%d [%zu], PWEditBox=%d [%zu]).",
                gDialogResId,gBinding.shellGuards.size(),
                gComboReady?1:0,gBinding.popupGuards.size(),
                gEditReady?1:0,gBinding.editGuards.size());
            CspIdleLog(msg);
        }
        gReady=true;
        return true;
    }

    if(!CspHost::IsCsp515())return false;
    if(!VerifyGuards(host))return false;
    gDialogResId=0x00be0001u;
    gPopupResId=0x00be0003u;
    gPopupButtonVtableRva=kPopupButtonVtableRva;
    gEditBoxVtableRva=kEditBoxVtableRva;
    gOffPwWindowOsWin=0x20;
    gOffPwOsWindowHwnd=0xd0;
    gOffPwStringHeapPtr=0x08;
    gOffPwStringLen=0x18;
    gOffPwStringInlineBuf=0x20;
    BindFn(gApi.releaseControl,0x1834b0);
    BindFn(gApi.stringCtor,0x20eaf40);
    BindFn(gApi.stringDtor,0x20eaf70);
    BindFn(gApi.stringResize,0x20ebe10);
    BindFn(gApi.getPrefResource,0xf62730);
    BindFn(gApi.viewFactory,0x19da4b0);
    BindFn(gApi.windowCreate,0x1a0cdd0);
    BindFn(gApi.windowSetContentView,0x19f7890);
    BindFn(gApi.viewFindChild,0x19c9ac0);
    BindFn(gApi.viewGetRect,0x19c7500);
    BindFn(gApi.viewConvertRectToWindow,0x19d0eb0);
    BindFn(gApi.viewSetVisible,0x19d60a0);
    BindFn(gApi.viewSetEnabled,0x19d4dc0);
    BindFn(gApi.windowSetTitle,0x1a146f0);
    BindFn(gApi.windowCenter,0x19f5520);
    BindFn(gApi.windowShow,0x1a14b50);
    BindFn(gApi.windowRunModal,0x19f6030);
    BindFn(gApi.windowClose,0x19f7880);
    BindFn(gApi.getPropId,0x19e58f0);
    gApi.okPropGlobal=host+0x5568cf0;
    BindFn(gApi.listBoxSetItems,0x1b04db0);
    BindFn(gApi.listBoxSetSelected,0x1b04c70);
    BindFn(gApi.listBoxConfigure,0x1b04730);
    BindFn(gApi.listBoxGetSelected,0x1b02330);
    if(VerifyComboGuards(host)){
        BindFn(gApi.viewRemoveFromSuperView,0x19d2a00);
        BindFn(gApi.viewAddSubView,0x19c72e0);
        BindFn(gApi.popupButtonSetRect,0x1a6eb60);
        BindFn(gApi.popupButtonSetItems,0x1a6ec90);
        BindFn(gApi.popupButtonSetSelected,0x1a6e910);
        BindFn(gApi.popupButtonGetSelected,0x1a6ae30);
        gComboReady=true;
    }
    if(VerifyEditGuards(host)){
        BindFn(gApi.viewAddSubView,0x19c72e0);
        BindFn(gApi.viewSetRect,0x19d5010);
        BindFn(gApi.viewInvalidate,0x19d1d90);
        BindFn(gApi.editBoxCreate,0x1a4de00);
        BindFn(gApi.editBoxSetText,0x1a4f250);
        BindFn(gApi.editBoxGetLiveText,0x1a4c940);
        BindFn(gApi.editBoxSetLiveText,0x1a4f2f0);
        BindFn(gApi.editBoxSetMaxLen,0x1a4ed80);
        gEditReady=true;
    }
    {
        char msg[200];
        sprintf_s(msg,"NativePrefHost: 26 shell guards verified (PWPopupButton=%d [6 guards], PWEditBox=%d [8 guards]).",
            gComboReady?1:0,gEditReady?1:0);
        CspIdleLog(msg);
    }
    gReady=true;
    return true;
}

struct Owned {
    Shared p{};
    Owned()=default;
    Owned(const Owned&)=delete;
    Owned& operator=(const Owned&)=delete;
    ~Owned(){if(p.control)gApi.releaseControl(&p.control);}
    Shared Copy()const{
        Shared q=p;
        if(q.control)InterlockedIncrement(reinterpret_cast<LONG*>(static_cast<unsigned char*>(q.control)+8));
        return q;
    }
};
struct PwString {
    alignas(16) unsigned char bytes[0x30]{};
    PwString(){gApi.stringCtor(bytes);}
    PwString(const PwString&)=delete;
    ~PwString(){gApi.stringDtor(bytes);}
    bool Set(const std::wstring& value){
        if(value.size()>32767)return false;
        auto* dst=gApi.stringResize(bytes,static_cast<int>(value.size()));
        if(!dst)return false;
        if(!value.empty())std::memcpy(dst,value.data(),value.size()*sizeof(wchar_t));
        return true;
    }
    std::wstring Get()const{
        if(gOffPwStringLen+sizeof(int32_t)>sizeof(bytes)||
           gOffPwStringHeapPtr+sizeof(const wchar_t*)>sizeof(bytes)||
           gOffPwStringInlineBuf>=sizeof(bytes))return L"";
        int32_t len=0;
        std::memcpy(&len,bytes+gOffPwStringLen,sizeof(len));
        if(len<=0||len>32767)return L"";
        const wchar_t* ptr=nullptr;
        std::memcpy(&ptr,bytes+gOffPwStringHeapPtr,sizeof(ptr));
        if(!ptr)ptr=reinterpret_cast<const wchar_t*>(bytes+gOffPwStringInlineBuf);
        return std::wstring(ptr,static_cast<size_t>(len));
    }
};
struct WindowLifetime {
    void* window=nullptr;
    bool closed=false;
    ~WindowLifetime(){if(window&&!closed){try{gApi.windowClose(window);}catch(...){CspIdleLog("NativePrefHost: window cleanup failed.");}}}
    void Close(){if(window&&!closed){closed=true;gApi.windowClose(window);}}
};

static bool QueryPaneClientRect(void* rightPaneView,HWND nativeHwnd,RECT& outPx){
    if(!rightPaneView||!nativeHwnd)return false;
    PwRect local{};
    gApi.viewGetRect(rightPaneView,&local);
    PwRect inWin{};
    gApi.viewConvertRectToWindow(rightPaneView,&inWin,&local);
    RECT client{};
    if(!GetClientRect(nativeHwnd,&client))return false;
    const int w=inWin.right-inWin.left;
    const int h=inWin.bottom-inWin.top;
    if(w<200||h<200)return false;
    if(inWin.left<0||inWin.top<0||inWin.right>client.right+2||inWin.bottom>client.bottom+2)return false;
    outPx={inWin.left,inWin.top,(std::min)(static_cast<LONG>(inWin.right),client.right),(std::min)(static_cast<LONG>(inWin.bottom),client.bottom)};
    return (outPx.right-outPx.left)>=200&&(outPx.bottom-outPx.top)>=200;
}

static LRESULT CALLBACK PageHostProc(HWND h,UINT msg,WPARAM wp,LPARAM lp){
    auto* s=reinterpret_cast<DialogState*>(GetWindowLongPtrW(h,GWLP_USERDATA));
    if(msg==WM_NCCREATE){
        auto* cs=reinterpret_cast<CREATESTRUCTW*>(lp);
        s=reinterpret_cast<DialogState*>(cs->lpCreateParams);
        SetWindowLongPtrW(h,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(s));
        return TRUE;
    }
    if(!s)return DefWindowProcW(h,msg,wp,lp);
    switch(msg){
    case WM_CREATE:{
        openDialog=h;
        s->dpi=GetDpiForWindow(h);if(s->dpi<=0)s->dpi=96;
        RECT rc{};GetClientRect(h,&rc);
        const int logW=MulDiv(rc.right-rc.left,96,s->dpi);
        const int logH=MulDiv(rc.bottom-rc.top,96,s->dpi);
        s->pageMetrics=ComputePageBodyMetrics(logW,logH,0,0,true);
        InitDialogThemeColors(s);
        RebuildDialogFonts(h,s);
        PopulateAllSettingsPages(h,s);
        s->initializing=false;
        RefreshWorkTimePreview(h,s);
        RefreshLayerLabelControls(h,s);
        RefreshHistoryControls(h,s);
        RefreshBrushOptimizeControls(h,s);
        RefreshBrushSizeHudControls(h,s);
        SwitchSettingsPage(h,s,s->activePage,false);
        SetTimer(h,kNativeListSyncTimerId,50,nullptr);
        LogDialogDpi(h,s,"opened",s->dpi);
        return 0;
    }
    case WM_APP_SELECT_PAGE:
        SwitchSettingsPage(h,s,static_cast<SettingsPage>(wp),true);
        return 0;
    case WM_TIMER:
        if(wp==kNativeListSyncTimerId&&s->onPollNativeListBox)s->onPollNativeListBox();
        return 0;
    case WM_SIZE:{
        if(s->initializing)return 0;
        const int nextDpi=GetDpiForWindow(h);
        const bool dpiChanged=(nextDpi>0&&nextDpi!=s->dpi);
        const int prevDpi=s->dpi;
        if(dpiChanged){
            s->dpi=nextDpi;
            for(auto& pixels:s->checks)pixels.clear();
            s->hotCheck=nullptr;s->hotCombo=nullptr;
            RebuildDialogFonts(h,s);
        }
        RECT rc{};GetClientRect(h,&rc);
        if(rc.right>0&&rc.bottom>0){
            const int logW=MulDiv(rc.right-rc.left,96,s->dpi);
            const int logH=MulDiv(rc.bottom-rc.top,96,s->dpi);
            s->pageMetrics=ComputePageBodyMetrics(logW,logH,0,0,true);
            ReflowDialogControls(s);
            RedrawWindow(h,nullptr,nullptr,RDW_INVALIDATE|RDW_ERASE|RDW_ALLCHILDREN);
            if(dpiChanged)LogDialogDpi(h,s,"changed",prevDpi);
        }
        return 0;
    }
    case WM_COMMAND:
        if(s->initializing)return 0;
        if(HandlePageCommand(h,s,wp))return 0;
        break;
    case WM_MOUSEMOVE:
        if(s->activePage==SettingsPage::Tools||s->activePage==SettingsPage::BrushOptimize||s->activePage==SettingsPage::BrushSizeHud){
            if(!s->pageHoverTracked){
                s->pageHoverTracked=true;
                TRACKMOUSEEVENT tme{sizeof(tme),TME_LEAVE,h,0};
                TrackMouseEvent(&tme);
            }
            const POINT pt{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
            if(s->activePage==SettingsPage::Tools)SetToolsHoverId(h,s,HitTestToolsOption(s,pt));
            else if(s->activePage==SettingsPage::BrushOptimize)SetBrushHoverId(h,s,HitTestBrushOption(s,pt));
            else SetHudHoverId(h,s,HitTestHudOption(s,pt));
        }
        return 0;
    case WM_MOUSELEAVE:
        s->pageHoverTracked=false;
        if(s->activePage==SettingsPage::Tools)RefreshToolsHoverFromCursor(h,s);
        else if(s->activePage==SettingsPage::BrushOptimize)RefreshBrushHoverFromCursor(h,s);
        else if(s->activePage==SettingsPage::BrushSizeHud)RefreshHudHoverFromCursor(h,s);
        return 0;
    case WM_ERASEBKGND:return 1;
    case WM_PRINTCLIENT:PaintSettings(h,reinterpret_cast<HDC>(wp),s);return 0;
    case WM_PAINT:{PAINTSTRUCT ps{};HDC dc=BeginPaint(h,&ps);PaintSettings(h,dc,s);EndPaint(h,&ps);return 0;}
    case WM_MEASUREITEM:{
        if(IsOwnerDrawComboBoxId(static_cast<int>(wp))){
            auto* m=reinterpret_cast<MEASUREITEMSTRUCT*>(lp);
            m->itemHeight=static_cast<UINT>((std::max)(16,s->Scale(22)));
            return TRUE;
        }
        break;
    }
    case WM_DRAWITEM:{
        auto* d=reinterpret_cast<DRAWITEMSTRUCT*>(lp);
        if(wp==PREVIEW_ID)DrawPreview(d,s);
        else if(wp==ID_LL_PREVIEW)DrawLayerLabelPreview(d,&s->llBridge);
        else if(IsOwnerDrawComboBoxId(static_cast<int>(wp)))DrawComboItem(d,s);
        else DrawButton(d,s);
        return TRUE;
    }
    case WM_CTLCOLORDLG:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
    case WM_CTLCOLORBTN:
    case WM_CTLCOLORSTATIC:
        return HandlePageCtlColor(h,s,msg,wp,lp);
    case WM_DESTROY:
        KillTimer(h,kNativeListSyncTimerId);
        openDialog=nullptr;
        DestroyDialogResources(s);
        return 0;
    }
    return DefWindowProcW(h,msg,wp,lp);
}
static bool EnsurePageHostClassRegistered(){
    static bool registered=false;
    if(registered)return true;
    WNDCLASSW wc{};
    wc.style=CS_HREDRAW|CS_VREDRAW;
    wc.lpfnWndProc=PageHostProc;
    wc.hInstance=instance;
    wc.hCursor=LoadCursorW(nullptr,MAKEINTRESOURCEW(32512));
    wc.lpszClassName=kNativePageHostClass;
    if(RegisterClassW(&wc)||GetLastError()==ERROR_CLASS_ALREADY_EXISTS)registered=true;
    return registered;
}

static bool ComputeNativeComboCutoutRect(const RECT& hostClient,const RECT& paneInWin,const RECT& comboInWin,RECT& outCutout){
    RECT rel{
        comboInWin.left-paneInWin.left,
        comboInWin.top-paneInWin.top,
        comboInWin.right-paneInWin.left,
        comboInWin.bottom-paneInWin.top
    };
    RECT clipped{};
    if(!IntersectRect(&clipped,&rel,&hostClient))return false;
    if(clipped.right<=clipped.left||clipped.bottom<=clipped.top)return false;
    outCutout=clipped;
    return true;
}

struct SubclassContext {
    static constexpr int kMaxNativeOverlays=4;
    HWND childHost=nullptr;
    DialogState* state=nullptr;
    const Owned* listBox=nullptr;
    const Owned* comboBox=nullptr;
    const Owned* mipmapCombo=nullptr;
    const Owned* naturalCombo=nullptr;
    const Owned* flipEdit=nullptr;
    const Owned* formatEdit=nullptr;
    const Owned* hudOffsetXEdit=nullptr;
    const Owned* hudOffsetYEdit=nullptr;
    void* rightPane=nullptr;
    HWND nativeHwnd=nullptr;
    int lastCutoutCount=0;
    RECT lastCutoutRcs[kMaxNativeOverlays]{};
    int activeOverlayCount=0;
    RECT activeOverlayWinRcs[kMaxNativeOverlays]{};
    int activeOverlayHoverIds[kMaxNativeOverlays]{};
    bool hasComboPx=false,hasMipmapPx=false,hasNaturalPx=false,hasFlipPx=false,hasFormatPx=false,hasHudXPx=false,hasHudYPx=false;
    PwRect lastComboPx{},lastMipmapPx{},lastNaturalPx{},lastFlipPx{},lastFormatPx{},lastHudXPx{},lastHudYPx{};
    int lastComboVis=-1,lastComboEn=-1;
    int lastMipmapVis=-1,lastMipmapEn=-1;
    int lastNaturalVis=-1,lastNaturalEn=-1;
    int lastFlipVis=-1,lastFlipEn=-1;
    int lastFormatVis=-1,lastFormatEn=-1;
    int lastHudXVis=-1,lastHudXEn=-1;
    int lastHudYVis=-1,lastHudYEn=-1;
    int lastCatchupSel=-1,lastMipSel=-1,lastNatSel=-1;
    std::wstring lastFlipText;
    std::wstring lastFormatText;
    std::wstring lastHudXText;
    std::wstring lastHudYText;
    bool syncingFromNativeEdit=false;

    void SyncBrushComboSelection(){
        if(!childHost||!state||!state->nativeBrushCombo)return;
        if(state->activePage!=SettingsPage::BrushOptimize)return;
        if(comboBox&&comboBox->p.object){
            auto copy=comboBox->Copy();
            const int sel=gApi.popupButtonGetSelected(&copy);
            if((sel==0||sel==1)&&sel!=lastCatchupSel){
                lastCatchupSel=sel;
                const bool wantShowPath=(sel==0);
                if(state->brushDraft.catchupShowPath!=wantShowPath){
                    state->brushDraft.catchupShowPath=wantShowPath;
                    if(HWND win32Combo=GetDlgItem(childHost,ID_BRUSH_CATCHUP_GUIDE)){
                        SendMessageW(win32Combo,CB_SETCURSEL,static_cast<WPARAM>(sel),0);
                    }
                }
            }
        }
        if(mipmapCombo&&mipmapCombo->p.object){
            auto copy=mipmapCombo->Copy();
            const int sel=gApi.popupButtonGetSelected(&copy);
            if((sel==0||sel==1)&&sel!=lastMipSel){
                lastMipSel=sel;
                const uint8_t mode=(sel==0&&state->brushCrispSupported)?2u:1u;
                state->brushMipmapLastActiveMode=mode;
                if(state->brushDraft.vramMipmap!=0u)state->brushDraft.vramMipmap=mode;
                if(HWND win32Combo=GetDlgItem(childHost,ID_BRUSH_VRAM_MIPMAP_MODE)){
                    SendMessageW(win32Combo,CB_SETCURSEL,static_cast<WPARAM>(sel),0);
                }
            }
        }
        if(naturalCombo&&naturalCombo->p.object){
            auto copy=naturalCombo->Copy();
            const int sel=gApi.popupButtonGetSelected(&copy);
            if(sel>=0&&sel<=2&&sel!=lastNatSel){
                lastNatSel=sel;
                const uint8_t mode=ComboIndexToNaturalMediaMode(sel);
                state->brushNaturalMediaLastActiveMode=mode;
                if(state->brushDraft.naturalMediaMode!=0u)state->brushDraft.naturalMediaMode=mode;
                if(HWND win32Combo=GetDlgItem(childHost,ID_BRUSH_NATURAL_MEDIA_MODE)){
                    SendMessageW(win32Combo,CB_SETCURSEL,static_cast<WPARAM>(sel),0);
                }
            }
        }
    }
    void SyncEditFromControl(const Owned* edit,int ctrlId,std::wstring& lastText){
        if(!childHost||!state||!state->nativeEditBoxes||!edit||!edit->p.object||syncingFromNativeEdit)return;
        PwString str;
        gApi.editBoxGetLiveText(edit->p.object,str.bytes);
        const std::wstring cur=str.Get();
        if(cur==lastText)return;
        lastText=cur;
        syncingFromNativeEdit=true;
        SetDlgItemTextW(childHost,ctrlId,cur.c_str());
        syncingFromNativeEdit=false;
    }
    void SyncNativeEditsFromControl(){
        if(!state||!state->nativeEditBoxes)return;
        if(state->activePage==SettingsPage::Tools)SyncEditFromControl(flipEdit,ID_FLIP_HOLD_INTERVAL,lastFlipText);
        else if(state->activePage==SettingsPage::WorkTime)SyncEditFromControl(formatEdit,FORMAT_ID,lastFormatText);
        else if(state->activePage==SettingsPage::BrushSizeHud){
            SyncEditFromControl(hudOffsetXEdit,ID_HUD_OFFSET_X_EDIT,lastHudXText);
            SyncEditFromControl(hudOffsetYEdit,ID_HUD_OFFSET_Y_EDIT,lastHudYText);
        }
    }
    void SetNativeEditText(int ctrlId,const std::wstring& value){
        if(!state||!state->nativeEditBoxes)return;
        const Owned* target=nullptr;
        std::wstring* lastText=nullptr;
        if(ctrlId==ID_FLIP_HOLD_INTERVAL){target=flipEdit;lastText=&lastFlipText;}
        else if(ctrlId==FORMAT_ID){target=formatEdit;lastText=&lastFormatText;}
        else if(ctrlId==ID_HUD_OFFSET_X_EDIT){target=hudOffsetXEdit;lastText=&lastHudXText;}
        else if(ctrlId==ID_HUD_OFFSET_Y_EDIT){target=hudOffsetYEdit;lastText=&lastHudYText;}
        if(!target||!target->p.object||!lastText)return;
        PwString str;
        if(!str.Set(value))return;
        *lastText=value;
        auto copy=target->Copy();
        gApi.editBoxSetText(&copy,str.bytes);
        gApi.editBoxSetLiveText(target->p.object,str.bytes);
        if(gApi.viewInvalidate)gApi.viewInvalidate(target->p.object);
        if(nativeHwnd&&IsWindow(nativeHwnd)){
            for(int i=0;i<activeOverlayCount;++i){
                if(!IsRectEmpty(&activeOverlayWinRcs[i]))InvalidateRect(nativeHwnd,&activeOverlayWinRcs[i],FALSE);
            }
        }
    }
    void ClearCutout(){
        if(lastCutoutCount>0&&childHost&&IsWindow(childHost)){
            SetWindowRgn(childHost,nullptr,TRUE);
            InvalidateRect(childHost,nullptr,FALSE);
        }
        lastCutoutCount=0;
        activeOverlayCount=0;
        for(int i=0;i<kMaxNativeOverlays;++i){
            SetRectEmpty(&lastCutoutRcs[i]);
            SetRectEmpty(&activeOverlayWinRcs[i]);
            activeOverlayHoverIds[i]=0;
        }
    }
    void HideNativeView(const Owned* view,int& lastVis,int& lastEn){
        if(!view||!view->p.object)return;
        if(lastVis!=0){gApi.viewSetVisible(view->p.object,0);lastVis=0;}
        if(lastEn!=0){gApi.viewSetEnabled(view->p.object,0);lastEn=0;}
    }
    void HideAllBrushCombos(){
        HideNativeView(comboBox,lastComboVis,lastComboEn);
        HideNativeView(mipmapCombo,lastMipmapVis,lastMipmapEn);
        HideNativeView(naturalCombo,lastNaturalVis,lastNaturalEn);
    }
    bool PositionNativeOverlay(const Owned* view,int ctrlId,bool enabled,bool isPopup,
                               PwRect& lastPx,bool& hasPx,int& lastVis,int& lastEn,
                               const RECT& hostClient,const RECT& paneWin,
                               RECT& outWinRc,RECT& outCutout,bool& outVisualChanged){
        if(!view||!view->p.object)return false;
        RECT logRc{};
        if(!ComputePageControlRect(state,ctrlId,logRc)){
            HideNativeView(view,lastVis,lastEn);
            return false;
        }
        const PwRect targetPx{
            state->Scale(logRc.left),
            state->Scale(logRc.top),
            state->Scale(logRc.right),
            state->Scale(logRc.bottom)
        };
        if(!hasPx||lastPx.left!=targetPx.left||lastPx.top!=targetPx.top||
           lastPx.right!=targetPx.right||lastPx.bottom!=targetPx.bottom){
            if(isPopup)gApi.popupButtonSetRect(view->p.object,&targetPx);
            else gApi.viewSetRect(view->p.object,&targetPx);
            lastPx=targetPx;
            hasPx=true;
            outVisualChanged=true;
        }
        if(lastVis!=1){gApi.viewSetVisible(view->p.object,1);lastVis=1;outVisualChanged=true;}
        const int enVal=enabled?1:0;
        if(lastEn!=enVal){gApi.viewSetEnabled(view->p.object,enVal);lastEn=enVal;outVisualChanged=true;}

        PwRect local{},inWin{};
        gApi.viewGetRect(view->p.object,&local);
        gApi.viewConvertRectToWindow(view->p.object,&inWin,&local);
        outWinRc=RECT{inWin.left,inWin.top,inWin.right,inWin.bottom};
        return ComputeNativeComboCutoutRect(hostClient,paneWin,outWinRc,outCutout);
    }
    void ApplyCutoutSet(const RECT& hostClient,const RECT* cutouts,const RECT* winRcs,const int* hoverIds,int count,bool visualChanged){
        if(count<=0){
            ClearCutout();
            return;
        }
        bool same=(count==lastCutoutCount);
        for(int i=0;i<count&&same;++i){
            if(!EqualRect(&lastCutoutRcs[i],&cutouts[i]))same=false;
        }
        activeOverlayCount=count;
        for(int i=0;i<count;++i){
            activeOverlayWinRcs[i]=winRcs[i];
            activeOverlayHoverIds[i]=hoverIds[i];
        }
        if(!same){
            HRGN full=CreateRectRgn(0,0,hostClient.right,hostClient.bottom);
            bool ok=(full!=nullptr);
            for(int i=0;i<count&&ok;++i){
                HRGN hole=CreateRectRgn(cutouts[i].left,cutouts[i].top,cutouts[i].right,cutouts[i].bottom);
                if(!hole||CombineRgn(full,full,hole,RGN_DIFF)==ERROR)ok=false;
                if(hole)DeleteObject(hole);
            }
            if(ok&&SetWindowRgn(childHost,full,TRUE)!=0){
                full=nullptr;
                lastCutoutCount=count;
                for(int i=0;i<count;++i)lastCutoutRcs[i]=cutouts[i];
                visualChanged=true;
            }
            if(full)DeleteObject(full);
        }
        if(visualChanged){
            for(int i=0;i<count;++i)InvalidateRect(nativeHwnd,&winRcs[i],FALSE);
        }
    }
    bool ShowNativeOverlay(const Owned* view,int ctrlId,bool enabled,bool isPopup,
                           PwRect& lastPx,bool& hasPx,int& lastVis,int& lastEn,int hoverId){
        RECT paneWin{},hostClient{};
        if(!QueryPaneClientRect(rightPane,nativeHwnd,paneWin)||!GetClientRect(childHost,&hostClient))return false;
        RECT winRc{},cutout{};
        bool visualChanged=false;
        if(!PositionNativeOverlay(view,ctrlId,enabled,isPopup,lastPx,hasPx,lastVis,lastEn,
                                  hostClient,paneWin,winRc,cutout,visualChanged)){
            ClearCutout();
            return false;
        }
        ApplyCutoutSet(hostClient,&cutout,&winRc,&hoverId,1,visualChanged);
        return true;
    }
    void SyncNativeControls(){
        if(!childHost||!state||!rightPane||!nativeHwnd||!IsWindow(childHost)||!IsWindow(nativeHwnd))return;
        if(syncingFromNativeEdit)return;
        if(!state->nativeBrushCombo&&!state->nativeEditBoxes)return;

        // Preserve any latest native user edits/selections before updating visibility or geometry.
        SyncBrushComboSelection();
        SyncNativeEditsFromControl();

        if(state->activePage==SettingsPage::Tools){
            HideAllBrushCombos();
            HideNativeView(formatEdit,lastFormatVis,lastFormatEn);
            HideNativeView(hudOffsetXEdit,lastHudXVis,lastHudXEn);
            HideNativeView(hudOffsetYEdit,lastHudYVis,lastHudYEn);
            if(state->nativeEditBoxes&&flipEdit&&flipEdit->p.object){
                ShowNativeOverlay(flipEdit,ID_FLIP_HOLD_INTERVAL,CanvasFlipModule::Available(),false,
                    lastFlipPx,hasFlipPx,lastFlipVis,lastFlipEn,ID_FLIP_HOLD_INTERVAL);
            }else{
                ClearCutout();
            }
        }else if(state->activePage==SettingsPage::WorkTime){
            HideAllBrushCombos();
            HideNativeView(flipEdit,lastFlipVis,lastFlipEn);
            HideNativeView(hudOffsetXEdit,lastHudXVis,lastHudXEn);
            HideNativeView(hudOffsetYEdit,lastHudYVis,lastHudYEn);
            if(state->nativeEditBoxes&&formatEdit&&formatEdit->p.object){
                ShowNativeOverlay(formatEdit,FORMAT_ID,state->workTimeDraft.enabled,false,
                    lastFormatPx,hasFormatPx,lastFormatVis,lastFormatEn,0);
            }else{
                ClearCutout();
            }
        }else if(state->activePage==SettingsPage::BrushOptimize){
            HideNativeView(flipEdit,lastFlipVis,lastFlipEn);
            HideNativeView(formatEdit,lastFormatVis,lastFormatEn);
            HideNativeView(hudOffsetXEdit,lastHudXVis,lastHudXEn);
            HideNativeView(hudOffsetYEdit,lastHudYVis,lastHudYEn);
            if(state->nativeBrushCombo&&comboBox&&comboBox->p.object&&
               mipmapCombo&&mipmapCombo->p.object&&naturalCombo&&naturalCombo->p.object){
                RECT paneWin{},hostClient{};
                if(QueryPaneClientRect(rightPane,nativeHwnd,paneWin)&&GetClientRect(childHost,&hostClient)){
                    const bool subEn=state->brushAvailable&&!state->brushBusy&&state->brushDraft.master;
                    const bool enMip=subEn&&state->brushDraft.gpuVram&&(state->brushDraft.vramMipmap!=0u)&&state->brushMipmapSupported&&state->brushCrispSupported;
                    const bool enNat=subEn&&state->brushDraft.gpuVram&&(state->brushDraft.naturalMediaMode!=0u)&&state->brushNaturalMediaSupported;
                    const bool enCatchup=subEn&&state->brushDraft.catchup;
                    RECT cutouts[kMaxNativeOverlays]{},winRcs[kMaxNativeOverlays]{};
                    int hoverIds[kMaxNativeOverlays]{};
                    int count=0;
                    bool visualChanged=false;
                    if(PositionNativeOverlay(mipmapCombo,ID_BRUSH_VRAM_MIPMAP_MODE,enMip,true,
                                             lastMipmapPx,hasMipmapPx,lastMipmapVis,lastMipmapEn,
                                             hostClient,paneWin,winRcs[count],cutouts[count],visualChanged)){
                        hoverIds[count++]=ID_BRUSH_VRAM_MIPMAP_MODE;
                    }
                    if(PositionNativeOverlay(naturalCombo,ID_BRUSH_NATURAL_MEDIA_MODE,enNat,true,
                                             lastNaturalPx,hasNaturalPx,lastNaturalVis,lastNaturalEn,
                                             hostClient,paneWin,winRcs[count],cutouts[count],visualChanged)){
                        hoverIds[count++]=ID_BRUSH_NATURAL_MEDIA_MODE;
                    }
                    if(PositionNativeOverlay(comboBox,ID_BRUSH_CATCHUP_GUIDE,enCatchup,true,
                                             lastComboPx,hasComboPx,lastComboVis,lastComboEn,
                                             hostClient,paneWin,winRcs[count],cutouts[count],visualChanged)){
                        hoverIds[count++]=ID_BRUSH_CATCHUP_GUIDE;
                    }
                    ApplyCutoutSet(hostClient,cutouts,winRcs,hoverIds,count,visualChanged);
                }
            }else{
                HideAllBrushCombos();
                ClearCutout();
            }
        }else if(state->activePage==SettingsPage::BrushSizeHud){
            HideAllBrushCombos();
            HideNativeView(flipEdit,lastFlipVis,lastFlipEn);
            HideNativeView(formatEdit,lastFormatVis,lastFormatEn);
            if(state->nativeEditBoxes&&hudOffsetXEdit&&hudOffsetXEdit->p.object&&
               hudOffsetYEdit&&hudOffsetYEdit->p.object){
                RECT paneWin{},hostClient{};
                if(QueryPaneClientRect(rightPane,nativeHwnd,paneWin)&&GetClientRect(childHost,&hostClient)){
                    const bool subEn=state->hudAvailable;
                    const bool enX=subEn&&BrushSizeHudMath::AnchorUsesOffsetX(state->hudDraft.anchor);
                    const bool enY=subEn&&BrushSizeHudMath::AnchorUsesOffsetY(state->hudDraft.anchor);
                    RECT cutouts[2]{},winRcs[2]{};
                    int hoverIds[2]{};
                    int count=0;
                    bool visualChanged=false;
                    if(PositionNativeOverlay(hudOffsetXEdit,ID_HUD_OFFSET_X_EDIT,enX,false,
                                             lastHudXPx,hasHudXPx,lastHudXVis,lastHudXEn,
                                             hostClient,paneWin,winRcs[count],cutouts[count],visualChanged)){
                        hoverIds[count++]=ID_HUD_OFFSET_X_EDIT;
                    }
                    if(PositionNativeOverlay(hudOffsetYEdit,ID_HUD_OFFSET_Y_EDIT,enY,false,
                                             lastHudYPx,hasHudYPx,lastHudYVis,lastHudYEn,
                                             hostClient,paneWin,winRcs[count],cutouts[count],visualChanged)){
                        hoverIds[count++]=ID_HUD_OFFSET_Y_EDIT;
                    }
                    ApplyCutoutSet(hostClient,cutouts,winRcs,hoverIds,count,visualChanged);
                }
            }else{
                ClearCutout();
            }
        }else{
            HideAllBrushCombos();
            HideNativeView(flipEdit,lastFlipVis,lastFlipEn);
            HideNativeView(formatEdit,lastFormatVis,lastFormatEn);
            HideNativeView(hudOffsetXEdit,lastHudXVis,lastHudXEn);
            HideNativeView(hudOffsetYEdit,lastHudYVis,lastHudYEn);
            ClearCutout();
        }
    }
    void SyncSelection(){
        if(!childHost||!state||!listBox||!listBox->p.object)return;
        SyncNativeEditsFromControl();
        SyncBrushComboSelection();
        auto copy=listBox->Copy();
        const int idx=gApi.listBoxGetSelected(&copy);
        if(idx>=0&&idx<kVisibleSidebarTabCount){
            const SettingsPage nextPage=PageForSidebarIndex(idx);
            if(nextPage!=state->activePage){
                SwitchSettingsPage(childHost,state,nextPage,false);
            }
        }
    }
    void SyncGeometry(HWND hwnd){
        if(!childHost||!rightPane||!IsWindow(childHost))return;
        RECT panePx{};
        if(QueryPaneClientRect(rightPane,hwnd,panePx)){
            SetWindowPos(childHost,HWND_TOP,panePx.left,panePx.top,panePx.right-panePx.left,panePx.bottom-panePx.top,SWP_NOACTIVATE);
        }
        SyncNativeControls();
    }
};

static LRESULT CALLBACK NativeFrameSubclassProc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data){
    auto* ctx=reinterpret_cast<SubclassContext*>(data);
    if(msg==WM_NCDESTROY){
        RemoveWindowSubclass(hwnd,NativeFrameSubclassProc,id);
        return DefSubclassProc(hwnd,msg,wp,lp);
    }
    if(ctx&&msg==WM_LBUTTONDOWN&&GetFocus()!=hwnd){
        SetFocus(hwnd);
    }
    const LRESULT res=DefSubclassProc(hwnd,msg,wp,lp);
    if(!ctx)return res;
    if(msg==WM_MOUSEMOVE){
        if(ctx->state&&ctx->activeOverlayCount>0){
            const POINT pt{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
            for(int i=0;i<ctx->activeOverlayCount;++i){
                const int hoverId=ctx->activeOverlayHoverIds[i];
                if(hoverId!=0&&PtInRect(&ctx->activeOverlayWinRcs[i],pt)){
                    if(ctx->state->activePage==SettingsPage::Tools&&hoverId==ID_FLIP_HOLD_INTERVAL){
                        SetToolsHoverId(ctx->childHost,ctx->state,ID_FLIP_HOLD_INTERVAL);
                    }else if(ctx->state->activePage==SettingsPage::BrushOptimize&&IsBrushComboBoxId(hoverId)){
                        SetBrushHoverId(ctx->childHost,ctx->state,hoverId);
                    }else if(ctx->state->activePage==SettingsPage::BrushSizeHud&&(hoverId==ID_HUD_OFFSET_X_EDIT||hoverId==ID_HUD_OFFSET_Y_EDIT)){
                        SetHudHoverId(ctx->childHost,ctx->state,hoverId);
                    }
                    break;
                }
            }
        }
        if(wp&MK_LBUTTON)ctx->SyncSelection();
    }else if(msg==WM_LBUTTONDOWN||msg==WM_LBUTTONUP||msg==WM_KEYDOWN||msg==WM_KEYUP||msg==WM_CHAR||
             msg==WM_IME_COMPOSITION||msg==WM_IME_ENDCOMPOSITION||
             msg==WM_MOUSEWHEEL||msg==WM_CAPTURECHANGED||msg==WM_ACTIVATE){
        ctx->SyncSelection();
    }else if(msg==WM_SIZE||msg==WM_DPICHANGED){
        ctx->SyncGeometry(hwnd);
    }
    return res;
}

static bool Show(DialogState& state){
    HWND owner=Owner();
    DWORD ownerPid=0,ownerTid=0;
    if(owner)ownerTid=GetWindowThreadProcessId(owner,&ownerPid);
    if(!owner||ownerPid!=GetCurrentProcessId()||ownerTid!=GetCurrentThreadId())return false;
    if(!Prepare()||!EnsurePageHostClassRegistered())return false;

    try{
        // 1. Instantiate CSP's real Preferences content view (e.g. 0xbe0001 on 5.1.5, 0xc00001 on 5.2.0).
        Shared prefRes{};
        gApi.getPrefResource(&prefRes);
        if(!prefRes.object){
            if(prefRes.control)gApi.releaseControl(&prefRes.control);
            return false;
        }
        Owned contentView;
        // ViewFactory consumes prefRes.
        gApi.viewFactory(&contentView.p,gDialogResId,&prefRes);
        if(!contentView.p.object)return false;

        // 2. Locate native children inside the Preferences content view before attaching to PWWindow.
        Owned listBox,comboBox,rightPane,okBtn,cancelBtn;
        gApi.viewFindChild(contentView.p.object,&listBox.p,gDialogResId+1u);
        gApi.viewFindChild(contentView.p.object,&comboBox.p,gPopupResId);
        gApi.viewFindChild(contentView.p.object,&rightPane.p,gDialogResId+3u);
        gApi.viewFindChild(contentView.p.object,&okBtn.p,gDialogResId+5u);
        gApi.viewFindChild(contentView.p.object,&cancelBtn.p,gDialogResId+7u);
        if(!listBox.p.object||!rightPane.p.object||!okBtn.p.object||!cancelBtn.p.object){
            char msg[128];
            sprintf_s(msg,"NativePrefHost: missing required 0x%x child view; falling back.",gDialogResId);
            CspIdleLog(msg);
            return false;
        }

        // Reuse CSP's real native Preferences PWPopupButton inside rightPane for all 3 Page 4 dropdowns
        // (path-preview guide, large-material sampling mode, and natural media mode) when verified
        // against PWPopupButton's exact vtable.
        Owned mipmapCombo,naturalCombo;
        bool useNativeCombo=false;
        if(gComboReady&&comboBox.p.object){
            const uintptr_t expectedVtable=reinterpret_cast<uintptr_t>(host+gPopupButtonVtableRva);
            auto verifyPopupVtable=[&](void* obj)->bool{
                uintptr_t vt=0;
                return obj&&ReadSafe(reinterpret_cast<uintptr_t>(obj),&vt,sizeof(vt))&&vt==expectedVtable;
            };
            auto cloneNativePopup=[&](Owned& outPopup)->bool{
                Shared res{};
                gApi.getPrefResource(&res);
                if(!res.object){
                    if(res.control)gApi.releaseControl(&res.control);
                    return false;
                }
                Owned donor;
                gApi.viewFactory(&donor.p,gDialogResId,&res);
                if(!donor.p.object)return false;
                Owned cand;
                gApi.viewFindChild(donor.p.object,&cand.p,gPopupResId);
                if(!verifyPopupVtable(cand.p.object))return false;
                gApi.viewRemoveFromSuperView(cand.p.object);
                {
                    Shared cp=cand.Copy();
                    gApi.viewAddSubView(rightPane.p.object,&cp);
                }
                outPopup.p=cand.p;
                cand.p={};
                return true;
            };
            if(verifyPopupVtable(comboBox.p.object)){
                gApi.viewRemoveFromSuperView(comboBox.p.object);
                {
                    Shared cbCopy=comboBox.Copy();
                    gApi.viewAddSubView(rightPane.p.object,&cbCopy);
                }
                if(cloneNativePopup(mipmapCombo)&&cloneNativePopup(naturalCombo)){
                    useNativeCombo=true;
                }else{
                    CspIdleLog("NativePrefHost: extra PWPopupButton clone failed; using Win32 ComboBox fallback.");
                }
            }else{
                char msg[128];
                sprintf_s(msg,"NativePrefHost: 0x%x vtable mismatch; using Win32 ComboBox fallback.",gPopupResId);
                CspIdleLog(msg);
            }
        }

        // Instantiate real native CSP PWEditBox views for Page 0 (ID_FLIP_HOLD_INTERVAL),
        // Page 2 (FORMAT_ID), and Page 5 (ID_HUD_OFFSET_X_EDIT / ID_HUD_OFFSET_Y_EDIT).
        Owned flipEdit,formatEdit,hudOffsetXEdit,hudOffsetYEdit;
        bool useNativeEdits=false;
        if(gEditReady){
            gApi.editBoxCreate(&flipEdit.p);
            gApi.editBoxCreate(&formatEdit.p);
            gApi.editBoxCreate(&hudOffsetXEdit.p);
            gApi.editBoxCreate(&hudOffsetYEdit.p);
            uintptr_t flipVt=0,fmtVt=0,hudXVt=0,hudYVt=0;
            const uintptr_t expectedEditVt=reinterpret_cast<uintptr_t>(host+gEditBoxVtableRva);
            if(flipEdit.p.object&&formatEdit.p.object&&hudOffsetXEdit.p.object&&hudOffsetYEdit.p.object&&
               ReadSafe(reinterpret_cast<uintptr_t>(flipEdit.p.object),&flipVt,sizeof(flipVt))&&flipVt==expectedEditVt&&
               ReadSafe(reinterpret_cast<uintptr_t>(formatEdit.p.object),&fmtVt,sizeof(fmtVt))&&fmtVt==expectedEditVt&&
               ReadSafe(reinterpret_cast<uintptr_t>(hudOffsetXEdit.p.object),&hudXVt,sizeof(hudXVt))&&hudXVt==expectedEditVt&&
               ReadSafe(reinterpret_cast<uintptr_t>(hudOffsetYEdit.p.object),&hudYVt,sizeof(hudYVt))&&hudYVt==expectedEditVt){
                {Shared copy=flipEdit.Copy();gApi.viewAddSubView(rightPane.p.object,&copy);}
                {Shared copy=formatEdit.Copy();gApi.viewAddSubView(rightPane.p.object,&copy);}
                {Shared copy=hudOffsetXEdit.Copy();gApi.viewAddSubView(rightPane.p.object,&copy);}
                {Shared copy=hudOffsetYEdit.Copy();gApi.viewAddSubView(rightPane.p.object,&copy);}
                useNativeEdits=true;
            }else{
                CspIdleLog("NativePrefHost: PWEditBox creation/vtable check failed; using Win32 EDIT fallback.");
            }
        }

        // 3. Create the real native Preferences PWWindow (same style flags as ShowPreferenceDialog).
        Owned window;
        const WindowCreateParam style{5,0x16,3,6};
        gApi.windowCreate(&window.p,&style);
        if(!window.p.object)return false;
        WindowLifetime lifetime{window.p.object};

        PwString title;
        if(!title.Set(UiPick(L"工具设置",L"Tool Settings")))return false;
        gApi.windowSetTitle(window.p.object,title.bytes);

        {
            Shared contentCopy=contentView.Copy();
            gApi.windowSetContentView(window.p.object,&contentCopy);
        }

        // Hide native overlay controls initially; SyncNativeControls reveals only the active page's control.
        for(const Owned* pop:{&comboBox,&mipmapCombo,&naturalCombo}){
            if(pop->p.object){
                gApi.viewSetVisible(pop->p.object,0);
                gApi.viewSetEnabled(pop->p.object,0);
            }
        }
        if(useNativeEdits){
            gApi.viewSetVisible(flipEdit.p.object,0);
            gApi.viewSetEnabled(flipEdit.p.object,0);
            gApi.viewSetVisible(formatEdit.p.object,0);
            gApi.viewSetEnabled(formatEdit.p.object,0);
            gApi.viewSetVisible(hudOffsetXEdit.p.object,0);
            gApi.viewSetEnabled(hudOffsetXEdit.p.object,0);
            gApi.viewSetVisible(hudOffsetYEdit.p.object,0);
            gApi.viewSetEnabled(hudOffsetYEdit.p.object,0);
        }
        gApi.viewSetVisible(listBox.p.object,1);

        // 4. Populate native left PWListBox (0xbe0002) with all configured categories.
        constexpr int kNativePageCount=GetUnifiedDialogMetrics().pageCount;
        static_assert(kNativePageCount==static_cast<int>(_countof(kSidebarLabels)),"Sidebar label count mismatch");
        auto syncNativeListLabels=[&](int selIdx)->bool{
            PwString labels[kNativePageCount];
            Shared labelPtrs[kNativePageCount]{};
            for(int i=0;i<kNativePageCount;++i){
                if(!labels[i].Set(SidebarTabLabel(i)))return false;
                labelPtrs[i]={labels[i].bytes,nullptr};
            }
            FakeStringVec vec{labelPtrs,labelPtrs+kNativePageCount,labelPtrs+kNativePageCount};
            {
                Shared lbCopy=listBox.Copy();
                gApi.listBoxSetItems(&lbCopy,&vec);
            }
            {
                Shared lbCopy=listBox.Copy();
                gApi.listBoxSetSelected(&lbCopy,selIdx>=0?selIdx:0);
            }
            return true;
        };
        if(!syncNativeListLabels(SidebarIndexForPage(state.activePage)))return false;
        {
            Shared lbCopy=listBox.Copy();
            gApi.listBoxConfigure(&lbCopy,1);
        }

        // 4b. Populate native PWPopupButton controls for all 3 Page 4 dropdowns.
        const int initCatchupSel=state.brushDraft.catchupShowPath?0:1;
        const uint8_t showMipInit=(state.brushDraft.vramMipmap!=0u)?state.brushDraft.vramMipmap:state.brushMipmapLastActiveMode;
        const int initMipSel=(state.brushCrispSupported&&showMipInit>=2u)?0:1;
        const uint8_t showNatInit=(state.brushDraft.naturalMediaMode!=0u)?state.brushDraft.naturalMediaMode:state.brushNaturalMediaLastActiveMode;
        const int initNatSel=NaturalMediaModeToComboIndex(showNatInit);
        auto populatePopup=[&](const Owned& pop,const wchar_t* const* items,int count,int sel)->bool{
            if(!pop.p.object||count<=0||count>4)return false;
            PwString strs[4];
            Shared ptrs[4]{};
            for(int i=0;i<count;++i){
                if(!strs[i].Set(items[i]))return false;
                ptrs[i]={strs[i].bytes,nullptr};
            }
            FakeStringVec cvec{ptrs,ptrs+count,ptrs+count};
            {Shared cbCopy=pop.Copy();gApi.popupButtonSetItems(&cbCopy,&cvec);}
            {Shared cbCopy=pop.Copy();gApi.popupButtonSetSelected(&cbCopy,sel);}
            return true;
        };
        if(useNativeCombo){
            if(!populatePopup(comboBox,LocalizedCatchupComboItems(),2,initCatchupSel)||
               !populatePopup(mipmapCombo,LocalizedMipmapComboItems(),2,initMipSel)||
               !populatePopup(naturalCombo,LocalizedNaturalComboItems(),3,initNatSel)){
                useNativeCombo=false;
            }
        }

        // 4c. Populate native PWEditBox controls for Page 0 (flip hold), Page 2 (work-time format) & Page 5 (HUD offsets).
        const std::wstring initialFlipText=FormatFlipHoldIntervalSeconds(state.flipHoldDraftMs);
        const std::wstring initialFormatText=state.workTimeDraft.pattern;
        const std::wstring initialHudXText=std::to_wstring(state.hudDraft.offsetX);
        const std::wstring initialHudYText=std::to_wstring(state.hudDraft.offsetY);
        if(useNativeEdits){
            PwString flipStr,fmtStr,hudXStr,hudYStr;
            if(flipStr.Set(initialFlipText)&&fmtStr.Set(initialFormatText)&&
               hudXStr.Set(initialHudXText)&&hudYStr.Set(initialHudYText)){
                {Shared c=flipEdit.Copy();gApi.editBoxSetMaxLen(&c,8);}
                {Shared c=flipEdit.Copy();gApi.editBoxSetText(&c,flipStr.bytes);}
                {Shared c=formatEdit.Copy();gApi.editBoxSetMaxLen(&c,96);}
                {Shared c=formatEdit.Copy();gApi.editBoxSetText(&c,fmtStr.bytes);}
                {Shared c=hudOffsetXEdit.Copy();gApi.editBoxSetMaxLen(&c,5);}
                {Shared c=hudOffsetXEdit.Copy();gApi.editBoxSetText(&c,hudXStr.bytes);}
                {Shared c=hudOffsetYEdit.Copy();gApi.editBoxSetMaxLen(&c,5);}
                {Shared c=hudOffsetYEdit.Copy();gApi.editBoxSetText(&c,hudYStr.bytes);}
            }else{
                useNativeEdits=false;
            }
        }

        // 5. Center & materialize native Win32 HWND, then verify geometry of 0xbe0004.
        gApi.windowCenter(window.p.object);
        gApi.windowShow(window.p.object,1);

        void* osWin=nullptr;
        HWND nativeHwnd=nullptr;
        if(!ReadSafe(reinterpret_cast<uintptr_t>(window.p.object)+gOffPwWindowOsWin,&osWin,sizeof(osWin))||!osWin||
           !ReadSafe(reinterpret_cast<uintptr_t>(osWin)+gOffPwOsWindowHwnd,&nativeHwnd,sizeof(nativeHwnd))||!nativeHwnd||
           !IsWindow(nativeHwnd)){
            CspIdleLog("NativePrefHost: could not locate native PWOSWindow HWND; falling back.");
            return false;
        }
        DWORD winPid=0;
        const DWORD winTid=GetWindowThreadProcessId(nativeHwnd,&winPid);
        if(winPid!=GetCurrentProcessId()||winTid!=GetCurrentThreadId()){
            CspIdleLog("NativePrefHost: unexpected native HWND thread/process; falling back.");
            return false;
        }

        RECT panePx{};
        if(!QueryPaneClientRect(rightPane.p.object,nativeHwnd,panePx)){
            CspIdleLog("NativePrefHost: 0xbe0004 pane rect invalid; falling back.");
            return false;
        }
        const int dpi=GetDpiForWindow(nativeHwnd)>0?static_cast<int>(GetDpiForWindow(nativeHwnd)):96;
        const int logW=MulDiv(panePx.right-panePx.left,96,dpi);
        const int logH=MulDiv(panePx.bottom-panePx.top,96,dpi);
        if(logW<420||logH<430){
            char msg[160];
            sprintf_s(msg,"NativePrefHost: 0xbe0004 logical size %dx%d too small (<420x430); falling back.",logW,logH);
            CspIdleLog(msg);
            return false;
        }

        // Clip childHost out of nativeHwnd's paint region so CSP never overdraws our right pane.
        const LONG_PTR origStyle=GetWindowLongPtrW(nativeHwnd,GWL_STYLE);
        const bool addedClip=(origStyle&WS_CLIPCHILDREN)==0;
        if(addedClip)SetWindowLongPtrW(nativeHwnd,GWL_STYLE,origStyle|WS_CLIPCHILDREN);

        state.nativeHosted=true;
        state.nativeBrushCombo=useNativeCombo;
        state.nativeEditBoxes=useNativeEdits;
        state.nativeFrameHwnd=nativeHwnd;
        state.onOkEnabledChanged=[&](bool enabled){
            if(okBtn.p.object)gApi.viewSetEnabled(okBtn.p.object,enabled?1:0);
        };
        state.onPageSelectedByCode=[&](SettingsPage pg){
            const int tabIdx=SidebarIndexForPage(pg);
            if(listBox.p.object&&tabIdx>=0){
                Shared lbCopy=listBox.Copy();
                gApi.listBoxSetSelected(&lbCopy,tabIdx);
            }
        };

        HWND childHost=CreateWindowExW(
            0,kNativePageHostClass,L"",
            WS_CHILD|WS_VISIBLE|WS_CLIPCHILDREN|WS_CLIPSIBLINGS,
            panePx.left,panePx.top,panePx.right-panePx.left,panePx.bottom-panePx.top,
            nativeHwnd,nullptr,instance,&state);
        if(!childHost){
            if(addedClip)SetWindowLongPtrW(nativeHwnd,GWL_STYLE,origStyle);
            CspIdleLog("NativePrefHost: CreateWindowExW for right page host failed; falling back.");
            return false;
        }

        SubclassContext subCtx{
            childHost,&state,&listBox,
            useNativeCombo?&comboBox:nullptr,
            useNativeCombo?&mipmapCombo:nullptr,
            useNativeCombo?&naturalCombo:nullptr,
            useNativeEdits?&flipEdit:nullptr,
            useNativeEdits?&formatEdit:nullptr,
            useNativeEdits?&hudOffsetXEdit:nullptr,
            useNativeEdits?&hudOffsetYEdit:nullptr,
            rightPane.p.object,nativeHwnd
        };
        subCtx.lastCatchupSel=initCatchupSel;
        subCtx.lastMipSel=initMipSel;
        subCtx.lastNatSel=initNatSel;
        subCtx.lastFlipText=initialFlipText;
        subCtx.lastFormatText=initialFormatText;
        subCtx.lastHudXText=initialHudXText;
        subCtx.lastHudYText=initialHudYText;
        state.onPollNativeListBox=[&](){subCtx.SyncSelection();};
        state.onSyncNativeBrushCombo=[&](){subCtx.SyncNativeControls();};
        state.onSyncNativeEdits=[&](){subCtx.SyncNativeControls();};
        state.onSetNativeEditText=[&](int ctrlId,const std::wstring& val){subCtx.SetNativeEditText(ctrlId,val);};
        state.onLanguageChanged=[&](){
            PwString nextTitle;
            if(nextTitle.Set(UiPick(L"工具设置",L"Tool Settings"))){
                gApi.windowSetTitle(window.p.object,nextTitle.bytes);
            }
            (void)syncNativeListLabels(SidebarIndexForPage(state.activePage));
            if(useNativeCombo){
                const int curCatchupSel=state.brushDraft.catchupShowPath?0:1;
                const uint8_t curMip=(state.brushDraft.vramMipmap!=0u)?state.brushDraft.vramMipmap:state.brushMipmapLastActiveMode;
                const int curMipSel=(state.brushCrispSupported&&curMip>=2u)?0:1;
                const uint8_t curNat=(state.brushDraft.naturalMediaMode!=0u)?state.brushDraft.naturalMediaMode:state.brushNaturalMediaLastActiveMode;
                const int curNatSel=NaturalMediaModeToComboIndex(curNat);
                (void)populatePopup(comboBox,LocalizedCatchupComboItems(),2,curCatchupSel);
                (void)populatePopup(mipmapCombo,LocalizedMipmapComboItems(),2,curMipSel);
                (void)populatePopup(naturalCombo,LocalizedNaturalComboItems(),3,curNatSel);
            }
        };
        const bool subclassed=SetWindowSubclass(nativeHwnd,NativeFrameSubclassProc,0x5150,reinterpret_cast<DWORD_PTR>(&subCtx))!=FALSE;
        SetWindowPos(childHost,HWND_TOP,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
        subCtx.SyncNativeControls();
        RedrawWindow(childHost,nullptr,nullptr,RDW_INVALIDATE|RDW_UPDATENOW|RDW_ALLCHILDREN);

        {
            RECT winClient{};GetClientRect(nativeHwnd,&winClient);
            char msg[280];
            sprintf_s(msg,"Open native CSP Preferences (0x%x): dpi=%d winClient=%ldx%ld pane=[%ld,%ld,%ld,%ld] (%dx%d logical) page=%d nativeCombo=%d nativeEdits=%d",
                gDialogResId,dpi,winClient.right,winClient.bottom,panePx.left,panePx.top,panePx.right,panePx.bottom,logW,logH,static_cast<int>(state.activePage),useNativeCombo?1:0,useNativeEdits?1:0);
            CspIdleLog(msg);
        }

        // 6. Run CSP's real native modal loop!
        const int modalResult=gApi.windowRunModal(window.p.object);
        const int okPropId=gApi.getPropId(gApi.okPropGlobal);
        const bool accepted=(modalResult==okPropId);

        std::wstring commitErr;
        if(accepted&&IsWindow(childHost)){
            subCtx.SyncSelection();
            if(!CommitAllSettingsPages(childHost,&state)){
                commitErr=state.lastCommitError;
            }
        }else{
            CspPlus::UiLanguage::SetMode(state.initialUiLang);
        }

        // 7. Strict reverse-order teardown before closing PWWindow.
        state.onPollNativeListBox=nullptr;
        state.onSyncNativeBrushCombo=nullptr;
        state.onSyncNativeEdits=nullptr;
        state.onSetNativeEditText=nullptr;
        state.onLanguageChanged=nullptr;
        state.onOkEnabledChanged=nullptr;
        state.onPageSelectedByCode=nullptr;
        if(subclassed&&IsWindow(nativeHwnd))RemoveWindowSubclass(nativeHwnd,NativeFrameSubclassProc,0x5150);
        if(addedClip&&IsWindow(nativeHwnd))SetWindowLongPtrW(nativeHwnd,GWL_STYLE,origStyle);
        if(IsWindow(childHost)){
            SetWindowRgn(childHost,nullptr,FALSE);
            DestroyWindow(childHost);
        }
        lifetime.Close();

        if(!commitErr.empty()){
            ToolPlusMessages::Show(owner,commitErr.c_str(),UiPick(L"清漆层",L"CSP Tool PLUS"),MB_OK|MB_ICONWARNING);
        }
        return true;
    }catch(...){
        CspIdleLog("NativePrefHost: unexpected exception while hosting 0xbe0001; falling back.");
        return false;
    }
}
} // namespace NativePrefHost

// ============================================================================
// Native About Window Host (0xc0001) — Channel B owned content (B08/D03)
// ============================================================================
#include "CspPlusVersion.h"
#include "HostProfileSession.h"
namespace AboutContent {
inline constexpr wchar_t Name[]=L"清漆层/CSP Tool PLUS";
inline constexpr wchar_t NameEn[]=L"CSP Tool PLUS";
inline constexpr wchar_t Title[]=L"关于清漆层";
inline constexpr wchar_t TitleEn[]=L"About CSP Tool PLUS";
inline constexpr wchar_t Version[]=L"Version " CSPPLUS_PRODUCT_VERSION_W L" (Clean Core)";
inline constexpr wchar_t Credit[]=L"清漆层（CSP Tool PLUS）— 独立洁净核心架构";
inline constexpr wchar_t CreditEn[]=L"CSP Tool PLUS — Independent Clean-Room Core";
inline constexpr wchar_t ProjectUrl[]=CSPPLUS_PROJECT_URL_W;
inline constexpr wchar_t Text[]=
    L"免责声明\r\n"
    L"清漆层是面向 CLIP STUDIO PAINT 与优动漫 PAINT 的免费性能与体验增强插件。\r\n"
    L"清漆层会增加宿主程序的不稳定性，尤其是在未测试的环境中使用清漆层涉及的功能时，可能发生程序崩溃。\r\n"
    L"清漆层不提供任何保证。使用者必须在用于实际项目之前，自行验证相关功能的稳定性并备份工程。\r\n"
    L"任何因使用清漆层造成的后果，包括程序崩溃导致的进度丢失或其他潜在风险，均由使用者承担。\r\n"
    L"\r\n功能介绍\r\n"
    L"1. 流畅调色：优化色相／饱和度／明度、色彩平衡、色调曲线、色阶修正等调色和调整图层实时预览响应（保留对既有 OKLab 调整图层的读取兼容）。\r\n"
    L"2. 流畅滤镜与流畅变形：31 项 GPU 加速流畅滤镜（默认整合到原生「滤镜」菜单）与缩放/旋转、自由变换实时拖动预览（GPU 透视预览仅限 CLIP STUDIO PAINT；大半径或高分辨率预览时可按帧预算自适应采样，确认或取消后恢复完整画质或原生渲染）。\r\n"
    L"3. 应用后期组：将未锁定的非空后期组效果应用于同一父组内、后期组下方的可处理图层（含未锁定子文件夹），完成后隐藏并锁定原组，合并为单条历史记录。逐层处理与整体合成的结果可能存在差异。\r\n"
    L"4. 智能翻转与视图缓存：翻转视图或整张画布时保持画面原位不跳回居中，可在「清漆层」菜单切换“以画布中心翻转”、“以笔尖位置翻转”或“以窗口中心翻转”；内置视图翻转缓存与可调长按间隔（默认 0.3 s，上限 1 s，0 为不限频）。\r\n"
    L"5. V-HSV 色彩空间（模块 0.1.25）：在原生方形色环与 HSV 滑块上提供感官更均匀的 V-HSV 选色模式，可通过色环上的 V/H 按钮随时切回原生 HSV，支持三位小数输入并保留 PaintPalette 兼容通信。\r\n"
    L"6. 界面与效率增强：支持自定义图层描述排列、自定义工作时间格式（手机助手连接时以电脑输入判断空闲）、隐藏指定面板滚动条、混色面板快捷操作、缩时摄影自定义导出，以及导航器增强（实时显示默认 15 FPS 与互斥黑白/颜色配置预览）。\r\n"
    L"7. 笔刷优化：在工具设置中独立分页管理，支持笔尖跟随、CPU 并行加速 / GPU 显存加速、可选路径补画、高品质绘制加速、行尾批次优化与悬停/预览优化；安装器新建配置时默认开启跟随与加速（路径补画关闭），已有配置会保留。\r\n"
    L"8. 设置与快捷键：在「清漆层 → 工具设置」中按需配置各分页并查看悬浮说明，可在宿主快捷键设置中为清漆层命令分配快捷键。\r\n"
    L"\r\n各功能是否可用，以当前宿主环境和已加载组件为准。\r\n";
inline constexpr wchar_t TextEn[]=
    L"Disclaimer\r\n"
    L"CSP Tool PLUS is a free performance and workflow enhancement plugin for CLIP STUDIO PAINT and UDM PAINT.\r\n"
    L"Using a native plugin may introduce instability, especially on unverified host builds.\r\n"
    L"This software is provided without warranty. Always test stability and back up projects before production use.\r\n"
    L"You assume all responsibility for any outcomes arising from using this plugin.\r\n"
    L"\r\nKey Features\r\n"
    L"1. Smooth Tonal Adjust: Responsive previews for Hue/Saturation/Luminosity, Color Balance, Tone Curve, Levels, and adjustment layers (retains read compatibility for existing OKLab layers).\r\n"
    L"2. Smooth Filters & Smooth Transform: 31 GPU-accelerated smooth filters (integrated into the native Filter menu by default) and live GPU previews for Scale/Rotate and Free Transform (GPU perspective preview is CLIP STUDIO PAINT only), restoring full quality on confirm or cancel.\r\n"
    L"3. Apply Effects Group: Applies an unlocked, nonempty effects folder to eligible layers below it in the same parent group (including unlocked subfolders), hides and locks the source folder, and records a single undo step.\r\n"
    L"4. Smart Flip & View Cache: Flips the view or canvas in place around Canvas Center, Brush Tip, or Window Center, with configurable hold interval (default 0.3 s, max 1 s, 0 = unlimited).\r\n"
    L"5. V-HSV Color Space (0.1.25): Perceptually uniform V-HSV picking on the native square wheel and HSV sliders with V/H toggle and 3-decimal input.\r\n"
    L"6. UI & Workflow: Custom layer labels, custom work-time format with PC idle gating, hideable palette scrollbars, Color Mixing palette shortcuts, custom timelapse export, and Navigator Plus (15 FPS live refresh + Grayscale/ICC preview).\r\n"
    L"7. Brush Optimization: Independent settings tab for brush tip cursor follow, CPU parallel / GPU VRAM pipelines, optional stroke catch-up, high-quality draw opt, and hover/preview pacing; fresh Setup installs pre-enable tracking and acceleration (catch-up off) while preserving existing settings.\r\n"
    L"8. Settings & Shortcuts: Configure all modules under CSP Tool PLUS → Tool Settings and assign host shortcuts for plugin commands.\r\n"
    L"\r\nModule availability depends on the current host environment and loaded components.\r\n";
inline const wchar_t* LocalizedName() noexcept { return UiPick(Name,NameEn); }
inline const wchar_t* LocalizedTitle() noexcept { return UiPick(Title,TitleEn); }
inline const wchar_t* LocalizedCredit() noexcept { return UiPick(Credit,CreditEn); }
inline const wchar_t* LocalizedVersionNotesLabel() noexcept { return UiPick(L"版本说明：",L"Version Notes:"); }
inline const wchar_t* LocalizedText() noexcept { return UiPick(Text,TextEn); }
} // namespace AboutContent

namespace NativeAboutHost {
struct Guard { uintptr_t rva; size_t size; unsigned char bytes[16]; };
static constexpr Guard kGuards[]={
    {0x1834b0,16,{0x40,0x53,0x48,0x83,0xec,0x20,0x48,0x8b,0x19,0x48,0x85,0xdb,0x74,0x37,0x48,0x89}}, // ReleaseControl
    {0x20eaf40,16,{0x40,0x53,0x48,0x83,0xec,0x20,0x48,0x8d,0x05,0xf3,0xe9,0x4e,0x02,0x48,0x8b,0xd9}}, // StringCtor
    {0x20eaf70,16,{0x40,0x53,0x48,0x83,0xec,0x20,0x48,0x8d,0x05,0xc3,0xe9,0x4e,0x02,0x48,0x89,0x01}}, // StringDtor
    {0x20ebe10,16,{0x48,0x89,0x5c,0x24,0x18,0x55,0x56,0x57,0x41,0x56,0x41,0x57,0x48,0x83,0xec,0x60}}, // StringResize
    {0x1bc5f50,16,{0x40,0x53,0x48,0x81,0xec,0x90,0x00,0x00,0x00,0x48,0x8b,0x05,0xc8,0x53,0x60,0x03}}, // ResourceCtor
    {0x19da5d0,16,{0x40,0x53,0x56,0x57,0x48,0x81,0xec,0x20,0x01,0x00,0x00,0x48,0x8b,0x05,0x46,0x0d}}, // WindowFactory
    {0x1a05c30,16,{0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x57,0x48,0x83,0xec,0x40,0x41}}, // WindowFindChild
    {0x1a1c440,16,{0x48,0x89,0x4c,0x24,0x08,0x53,0x56,0x57,0x48,0x83,0xec,0x40,0x48,0x8b,0xda,0x48}}, // StaticText
    {0x1a64370,16,{0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x4c,0x24,0x08,0x57,0x48,0x83,0xec,0x40,0x8b}}, // FontSize
    {0x1a64400,16,{0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x4c,0x24,0x08,0x57,0x48,0x83,0xec,0x40,0x8b}}, // Editable
    {0x1a64490,16,{0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x4c,0x24,0x08,0x57,0x48,0x83,0xec,0x40,0x48}}, // ScrollText
    {0x19d60a0,16,{0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x48,0x89,0x7c,0x24,0x20,0x55}}, // ViewSetVisible
    {0x19d4dc0,16,{0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x55,0x57,0x41,0x56,0x48,0x8d}}, // ViewSetEnabled
    {0x1a146f0,16,{0x48,0x89,0x5c,0x24,0x18,0x55,0x56,0x57,0x48,0x8d,0xac,0x24,0x00,0xfd,0xff,0xff}}, // WindowSetTitle
    {0x19f5520,16,{0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x7c,0x24,0x18,0x55,0x48,0x8d,0x6c,0x24,0xa9}}, // WindowCenter
    {0x1a14b50,16,{0x48,0x89,0x5c,0x24,0x18,0x48,0x89,0x74,0x24,0x20,0x57,0x48,0x81,0xec,0x10,0x01}}, // WindowShow
    {0x19f6030,16,{0x48,0x89,0x5c,0x24,0x08,0x57,0x48,0x83,0xec,0x20,0x48,0x8b,0xd9,0xe8,0x3e,0xe5}}, // WindowRunModal
    {0x19f7880,9,{0x48,0x8b,0x49,0x20,0xe9,0xe7,0xba,0x14,0x00}}, // WindowClose
};

struct Shared { void* object=nullptr; void* control=nullptr; };
using TextFn=void(*)(void*,void*);
using IntFn=void(*)(void*,int);
struct Api {
    void(*releaseControl)(void**)=nullptr;
    void*(*stringCtor)(void*)=nullptr;
    void(*stringDtor)(void*)=nullptr;
    wchar_t*(*stringResize)(void*,int)=nullptr;
    Shared*(*resourceCtor)(Shared*)=nullptr;
    Shared*(*windowFactory)(Shared*,unsigned,Shared*)=nullptr;
    Shared*(*find)(void*,Shared*,unsigned)=nullptr;
    TextFn staticText=nullptr,scrollText=nullptr,title=nullptr;
    IntFn editable=nullptr,fontSize=nullptr,visible=nullptr,enabled=nullptr,show=nullptr;
    void(*center)(void*)=nullptr;
    int(*modal)(void*)=nullptr;
    void(*close)(void*)=nullptr;
};
static Api gApi{};
static CspProfileV2::NativeAboutBinding gBinding{};
static uint32_t gDialogResId=0x000c0001u;
static std::wstring gHostDisplayName=L"CLIP STUDIO PAINT 5.1.5";
static bool gChecked=false;
static bool gReady=false;
static thread_local bool gShowing=false;

static std::wstring Utf8ToWide(const std::string& utf8){
    if(utf8.empty())return {};
    const int n=MultiByteToWideChar(CP_UTF8,0,utf8.data(),static_cast<int>(utf8.size()),nullptr,0);
    if(n<=0)return {};
    std::wstring out(static_cast<size_t>(n),L'\0');
    MultiByteToWideChar(CP_UTF8,0,utf8.data(),static_cast<int>(utf8.size()),out.data(),n);
    return out;
}

static void SetBinding(const CspProfileV2::NativeAboutBinding* binding) noexcept {
    if(binding&&binding->present){
        gBinding=*binding;
    } else {
        gBinding={};
    }
    gChecked=false;
    gReady=false;
}

static bool ReadSafe(uintptr_t addr,void* dst,size_t n){
    SIZE_T got=0;
    return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(addr),dst,n,&got)!=FALSE&&got==n;
}
static bool VerifyGuards(const unsigned char* base){
    if(!base)return false;
    for(const auto& g:kGuards){
        std::array<unsigned char,16> buf{};
        if(!ReadSafe(reinterpret_cast<uintptr_t>(base+g.rva),buf.data(),g.size)||
           std::memcmp(buf.data(),g.bytes,g.size)!=0){
            char msg[128];
            sprintf_s(msg,"NativeAboutHost: guard mismatch at RVA 0x%llx; falling back.",static_cast<unsigned long long>(g.rva));
            CspIdleLog(msg);
            return false;
        }
    }
    return true;
}
template<class T> static void BindFn(T& dst,uintptr_t rva){dst=reinterpret_cast<T>(host+rva);}
static bool Prepare(){
    if(gChecked)return gReady;
    gChecked=true;
    gReady=false;
    if(!host)return false;

    if(gBinding.present){
        const auto baseAddr=reinterpret_cast<uintptr_t>(host);
        if(CspProfileV2::VerifyGuards(baseAddr,gBinding.guards,CspProfileV2::DefaultProcessMemReader)!=CspProfileV2::ModuleStatus::Ready){
            CspIdleLog("NativeAboutHost: Profile v2 guard mismatch; falling back.");
            return false;
        }
        BindFn(gApi.releaseControl,gBinding.rvaReleaseControl);
        BindFn(gApi.stringCtor,gBinding.rvaStringCtor);
        BindFn(gApi.stringDtor,gBinding.rvaStringDtor);
        BindFn(gApi.stringResize,gBinding.rvaStringResize);
        BindFn(gApi.resourceCtor,gBinding.rvaResourceCtor);
        BindFn(gApi.windowFactory,gBinding.rvaWindowFactory);
        BindFn(gApi.find,gBinding.rvaWindowFindChild);
        BindFn(gApi.staticText,gBinding.rvaStaticText);
        BindFn(gApi.fontSize,gBinding.rvaFontSize);
        BindFn(gApi.editable,gBinding.rvaEditable);
        BindFn(gApi.scrollText,gBinding.rvaScrollText);
        BindFn(gApi.visible,gBinding.rvaViewSetVisible);
        BindFn(gApi.enabled,gBinding.rvaViewSetEnabled);
        BindFn(gApi.title,gBinding.rvaWindowSetTitle);
        BindFn(gApi.center,gBinding.rvaWindowCenter);
        BindFn(gApi.show,gBinding.rvaWindowShow);
        BindFn(gApi.modal,gBinding.rvaWindowRunModal);
        BindFn(gApi.close,gBinding.rvaWindowClose);
        gDialogResId=gBinding.aboutDialogResId;
        std::wstring wideHost=Utf8ToWide(gBinding.hostDisplayName);
        gHostDisplayName=wideHost.empty()?L"CLIP STUDIO PAINT":std::move(wideHost);
        gReady=true;
        {
            char msg[160];
            sprintf_s(msg,"NativeAboutHost: Profile v2 About dialog verified (resId=0x%x, guards=%zu).",
                gDialogResId,gBinding.guards.size());
            CspIdleLog(msg);
        }
        return true;
    }

    if(!CspHost::IsCsp515())return false;
    if(!VerifyGuards(host))return false;
    gDialogResId=0x000c0001u;
    gHostDisplayName=L"CLIP STUDIO PAINT 5.1.5";
    BindFn(gApi.releaseControl,0x1834b0);
    BindFn(gApi.stringCtor,0x20eaf40);
    BindFn(gApi.stringDtor,0x20eaf70);
    BindFn(gApi.stringResize,0x20ebe10);
    BindFn(gApi.resourceCtor,0x1bc5f50);
    BindFn(gApi.windowFactory,0x19da5d0);
    BindFn(gApi.find,0x1a05c30);
    BindFn(gApi.staticText,0x1a1c440);
    BindFn(gApi.fontSize,0x1a64370);
    BindFn(gApi.editable,0x1a64400);
    BindFn(gApi.scrollText,0x1a64490);
    BindFn(gApi.visible,0x19d60a0);
    BindFn(gApi.enabled,0x19d4dc0);
    BindFn(gApi.title,0x1a146f0);
    BindFn(gApi.center,0x19f5520);
    BindFn(gApi.show,0x1a14b50);
    BindFn(gApi.modal,0x19f6030);
    BindFn(gApi.close,0x19f7880);
    gReady=true;
    CspIdleLog("NativeAboutHost: all 18 CSP 5.1.5 0xc0001 About guards verified.");
    return true;
}
struct Owned {
    Shared p{};
    Owned()=default;
    Owned(const Owned&)=delete;
    ~Owned(){if(p.control)gApi.releaseControl(&p.control);}
    Shared Copy()const{
        Shared q=p;
        if(q.control)InterlockedIncrement(reinterpret_cast<LONG*>(static_cast<unsigned char*>(q.control)+8));
        return q;
    }
};
struct PwString {
    alignas(16) unsigned char bytes[0x30]{};
    PwString(){gApi.stringCtor(bytes);}
    PwString(const PwString&)=delete;
    ~PwString(){gApi.stringDtor(bytes);}
    bool Set(const std::wstring& value){
        if(value.size()>32767)return false;
        auto* dst=gApi.stringResize(bytes,static_cast<int>(value.size()));
        if(!dst)return false;
        if(!value.empty())std::memcpy(dst,value.data(),value.size()*sizeof(wchar_t));
        return true;
    }
};
struct WindowLifetime {
    void* window=nullptr;
    bool closed=false;
    ~WindowLifetime(){if(window&&!closed){try{gApi.close(window);}catch(...){CspIdleLog("NativeAboutHost: window cleanup failed.");}}}
    void Close(){if(window&&!closed){closed=true;gApi.close(window);}}
};
static bool SetText(const Owned& view,const std::wstring& value,TextFn fn){
    PwString text;
    if(!text.Set(value))return false;
    auto copy=view.Copy();
    fn(&copy,text.bytes);
    return true;
}
static void SetInt(const Owned& view,int value,IntFn fn){
    auto copy=view.Copy();
    fn(&copy,value);
}
static bool Show(){
    if(gShowing)return true;
    HWND owner=Owner();
    DWORD pid=0,tid=0;
    if(owner)tid=GetWindowThreadProcessId(owner,&pid);
    if(!owner||pid!=GetCurrentProcessId()||tid!=GetCurrentThreadId())return false;
    if(!Prepare())return false;
    struct Scope{Scope(){gShowing=true;}~Scope(){gShowing=false;}} scope;
    try{
        Shared resource{};
        gApi.resourceCtor(&resource);
        if(!resource.object){
            if(resource.control)gApi.releaseControl(&resource.control);
            return false;
        }
        Owned window;
        gApi.windowFactory(&window.p,gDialogResId,&resource);
        if(!window.p.object)return false;
        WindowLifetime lifetime{window.p.object};

        Owned header,credit,body,diagnostics,extraDiagnostics;
        gApi.find(window.p.object,&header.p,gDialogResId+2u);
        gApi.find(window.p.object,&credit.p,gDialogResId+3u);
        gApi.find(window.p.object,&body.p,gDialogResId+5u);
        gApi.find(window.p.object,&diagnostics.p,gDialogResId+7u);
        gApi.find(window.p.object,&extraDiagnostics.p,gDialogResId+9u);
        if(!header.p.object||!credit.p.object||!body.p.object||!diagnostics.p.object){
            return false;
        }
        gApi.visible(diagnostics.p.object,0);
        gApi.enabled(diagnostics.p.object,0);
        if(extraDiagnostics.p.object){
            gApi.visible(extraDiagnostics.p.object,0);
            gApi.enabled(extraDiagnostics.p.object,0);
        }

        std::wstring headline=AboutContent::LocalizedName();
        headline+=L"\r\n";headline+=AboutContent::Version;
        if(CspProfileV2::HostProfileSession::Instance().DevOverrideActive()){
            headline+=L" [DEV PROFILE OVERRIDE]";
        }
        headline+=L"\r\n";headline+=gHostDisplayName;
        if(!SetText(header,headline,gApi.staticText))return false;
        if(!SetText(credit,AboutContent::LocalizedVersionNotesLabel(),gApi.staticText))return false;
        gApi.visible(credit.p.object,1);

        SetInt(body,0,gApi.editable);
        std::wstring text=AboutContent::LocalizedCredit();
        text+=L"\r\n";text+=AboutContent::ProjectUrl;
        text+=L"\r\n\r\n";text+=AboutContent::LocalizedText();
        if(!SetText(body,text,gApi.scrollText))return false;
        SetInt(body,10,gApi.fontSize);

        PwString title;
        if(!title.Set(AboutContent::LocalizedTitle()))return false;
        gApi.title(window.p.object,title.bytes);

        gApi.center(window.p.object);
        gApi.show(window.p.object,1);
        gApi.modal(window.p.object);
        lifetime.Close();
        {
            char msg[128];
            sprintf_s(msg,"Open native CSP About dialog (0x%x) via Channel B.",gDialogResId);
            CspIdleLog(msg);
        }
        return true;
    }catch(...){
        CspIdleLog("NativeAboutHost: unexpected exception while showing About dialog; falling back.");
        return false;
    }
}
} // namespace NativeAboutHost

void SetNativePrefBinding(const CspProfileV2::NativePrefBinding* binding) noexcept {
    NativePrefHost::SetBinding(binding);
}
void SetNativeAboutBinding(const CspProfileV2::NativeAboutBinding* binding) noexcept {
    NativeAboutHost::SetBinding(binding);
}

static INT_PTR CALLBACK DialogProc(HWND h,UINT msg,WPARAM wp,LPARAM lp){
    auto s=reinterpret_cast<DialogState*>(GetWindowLongPtrW(h,DWLP_USER));
    if(msg==WM_INITDIALOG){
        const auto m=GetUnifiedDialogMetrics();
        s=reinterpret_cast<DialogState*>(lp);SetWindowLongPtrW(h,DWLP_USER,lp);openDialog=h;
        s->nativeHosted=false;
        DisableAutomaticDialogDpi(h);
        s->dpi=GetDpiForWindow(h);if(!s->dpi)s->dpi=96;
        s->pageMetrics=ComputePageBodyMetrics(m.pageBodyW,m.pageBodyH,m.pageBodyX,24,false);
        InitDialogThemeColors(s);
        RebuildDialogFonts(h,s);
        SetWindowLongPtrW(h,GWL_STYLE,GetWindowLongPtrW(h,GWL_STYLE)&~(WS_CAPTION|WS_BORDER|WS_DLGFRAME));
        SetWindowLongPtrW(h,GWL_EXSTYLE,GetWindowLongPtrW(h,GWL_EXSTYLE)&~(WS_EX_DLGMODALFRAME|WS_EX_CLIENTEDGE|WS_EX_WINDOWEDGE|WS_EX_STATICEDGE));
        DWMNCRENDERINGPOLICY frame=DWMNCRP_DISABLED;DwmSetWindowAttribute(h,DWMWA_NCRENDERING_POLICY,&frame,sizeof(frame));
        RECT r{0,0,s->Scale(m.windowW),s->Scale(m.windowH)};
        RECT owner{};GetWindowRect(GetWindow(h,GW_OWNER),&owner);if(IsRectEmpty(&owner))SystemParametersInfoW(SPI_GETWORKAREA,0,&owner,0);
        POINT position{owner.left+((owner.right-owner.left)-(r.right-r.left))/2,owner.top+((owner.bottom-owner.top)-(r.bottom-r.top))/2};
        MONITORINFO monitor{sizeof(monitor)};
        if(!GetMonitorInfoW(MonitorFromWindow(GetWindow(h,GW_OWNER),MONITOR_DEFAULTTONEAREST),&monitor))SystemParametersInfoW(SPI_GETWORKAREA,0,&monitor.rcWork,0);
        position=PlaceCspFunctionDialog(position,r.right-r.left,r.bottom-r.top,monitor.rcWork);
        SetWindowPos(h,nullptr,position.x,position.y,r.right-r.left,r.bottom-r.top,SWP_NOZORDER|SWP_FRAMECHANGED);
        BOOL useDark=GetRValue(s->panel)<128;DwmSetWindowAttribute(h,20,&useDark,sizeof(useDark));

        // Shared frame controls (page = -1): close button, left category sidebar, OK/Cancel.
        ControlAt(h,s,-1,L"BUTTON",UiPick(L"关闭",L"Close"),BS_OWNERDRAW,IDCLOSE,m.closeX,0,28,24);
        EnsureSidebarClassRegistered();
        s->sidebar=ControlAt(h,s,-1,kSidebarClass,L"",WS_TABSTOP,SIDEBAR_ID,m.sidebarX,m.sidebarY+24,m.sidebarW,m.pageBodyH,s);
        ControlAt(h,s,-1,L"BUTTON",UiPick(L"确定",L"OK"),BS_OWNERDRAW|WS_TABSTOP,IDOK,m.actionX,12+24,m.actionW,25);
        ControlAt(h,s,-1,L"BUTTON",UiPick(L"取消",L"Cancel"),BS_OWNERDRAW|WS_TABSTOP,IDCANCEL,m.actionX,43+24,m.actionW,25);

        PopulateAllSettingsPages(h,s);

        s->initializing=false;
        RefreshWorkTimePreview(h,s);
        RefreshLayerLabelControls(h,s);
        RefreshHistoryControls(h,s);
        RefreshBrushOptimizeControls(h,s);
        RefreshBrushSizeHudControls(h,s);
        SwitchSettingsPage(h,s,s->activePage);
        SetFocus(s->sidebar?s->sidebar:GetDlgItem(h,IDOK));
        LogDialogDpi(h,s,"opened",s->dpi);
        CspIdleLog("Open unified 工具设置 Win32 fallback dialog (全局开关 / 图层描述排列 / 工作时间格式 / 笔刷优化（实验性） / 画笔浮窗).");
        return FALSE;
    }
    if(!s)return FALSE;
    switch(msg){
    case WM_APP_SELECT_PAGE:
        SwitchSettingsPage(h,s,static_cast<SettingsPage>(wp));
        return TRUE;
    case WM_DPICHANGED:{
        const auto m=GetUnifiedDialogMetrics();
        const int next=HIWORD(wp)?HIWORD(wp):LOWORD(wp);if(next<=0)return TRUE;
        const int previous=s->dpi;const bool initializing=s->initializing;s->initializing=true;
        s->dpi=next;s->frame.clear();for(auto& pixels:s->checks)pixels.clear();s->hotCheck=nullptr;s->hotCombo=nullptr;
        RebuildDialogFonts(h,s);
        RECT rectangle{};if(lp)rectangle=*reinterpret_cast<const RECT*>(lp);else GetWindowRect(h,&rectangle);
        SetWindowPos(h,nullptr,rectangle.left,rectangle.top,s->Scale(m.windowW),s->Scale(m.windowH),SWP_NOZORDER|SWP_NOACTIVATE);
        ReflowDialogControls(s);s->initializing=initializing;
        RedrawWindow(h,nullptr,nullptr,RDW_INVALIDATE|RDW_ERASE|RDW_FRAME|RDW_ALLCHILDREN);
        LogDialogDpi(h,s,"changed",previous);return TRUE;
    }
    case WM_COMMAND:{
        if(s->initializing)return TRUE;
        const int id=LOWORD(wp);
        if(id==IDCANCEL||id==IDCLOSE){CspPlus::UiLanguage::SetMode(s->initialUiLang);EndDialog(h,IDCANCEL);return TRUE;}
        if(id==IDOK){
            if(CommitAllSettingsPages(h,s))EndDialog(h,IDOK);
            return TRUE;
        }
        if(HandlePageCommand(h,s,wp))return TRUE;
        break;
    }
    case WM_CLOSE:CspPlus::UiLanguage::SetMode(s->initialUiLang);EndDialog(h,IDCANCEL);return TRUE;
    case WM_MOUSEMOVE:
        if(s->activePage==SettingsPage::Tools||s->activePage==SettingsPage::BrushOptimize||s->activePage==SettingsPage::BrushSizeHud){
            if(!s->pageHoverTracked){
                s->pageHoverTracked=true;
                TRACKMOUSEEVENT tme{sizeof(tme),TME_LEAVE,h,0};
                TrackMouseEvent(&tme);
            }
            const POINT pt{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
            if(s->activePage==SettingsPage::Tools)SetToolsHoverId(h,s,HitTestToolsOption(s,pt));
            else if(s->activePage==SettingsPage::BrushOptimize)SetBrushHoverId(h,s,HitTestBrushOption(s,pt));
            else SetHudHoverId(h,s,HitTestHudOption(s,pt));
        }
        return TRUE;
    case WM_MOUSELEAVE:
        s->pageHoverTracked=false;
        if(s->activePage==SettingsPage::Tools)RefreshToolsHoverFromCursor(h,s);
        else if(s->activePage==SettingsPage::BrushOptimize)RefreshBrushHoverFromCursor(h,s);
        else if(s->activePage==SettingsPage::BrushSizeHud)RefreshHudHoverFromCursor(h,s);
        return TRUE;
    case WM_NCHITTEST:{
        const auto m=GetUnifiedDialogMetrics();
        POINT p{static_cast<short>(LOWORD(lp)),static_cast<short>(HIWORD(lp))};ScreenToClient(h,&p);
        if(p.y>=0&&p.y<s->Scale(24)&&p.x>=0&&p.x<s->Scale(m.closeX)){SetWindowLongPtrW(h,DWLP_MSGRESULT,HTCAPTION);return TRUE;}
        break;
    }
    case WM_NCCALCSIZE:SetWindowLongPtrW(h,DWLP_MSGRESULT,0);return TRUE;
    case WM_ACTIVATE:s->frameActive=LOWORD(wp)!=WA_INACTIVE;s->frame.clear();InvalidateRect(h,nullptr,FALSE);break;
    case WM_SIZE:s->frame.clear();if(!s->initializing)InvalidateRect(h,nullptr,FALSE);break;
    case WM_ERASEBKGND:SetWindowLongPtrW(h,DWLP_MSGRESULT,1);return TRUE;
    case WM_PRINTCLIENT:PaintSettings(h,reinterpret_cast<HDC>(wp),s);return TRUE;
    case WM_PAINT:{PAINTSTRUCT ps;HDC dc=BeginPaint(h,&ps);PaintSettings(h,dc,s);EndPaint(h,&ps);return TRUE;}
    case WM_MEASUREITEM:{
        if(IsOwnerDrawComboBoxId(static_cast<int>(wp))){
            auto* m=reinterpret_cast<MEASUREITEMSTRUCT*>(lp);
            m->itemHeight=static_cast<UINT>((std::max)(16,s->Scale(22)));
            return TRUE;
        }
        break;
    }
    case WM_DRAWITEM:{
        auto d=reinterpret_cast<DRAWITEMSTRUCT*>(lp);
        if(wp==PREVIEW_ID)DrawPreview(d,s);
        else if(wp==ID_LL_PREVIEW)DrawLayerLabelPreview(d,&s->llBridge);
        else if(IsOwnerDrawComboBoxId(static_cast<int>(wp)))DrawComboItem(d,s);
        else {
            DrawButton(d,s);
            if(wp==IDCLOSE){int size=s->Scale(15);RECT r=d->rcItem;int x=(r.right-size)/2,y=(r.bottom-size)/2;DrawResourceGlyph(d->hDC,s,{x,y,x+size,y+size},{0,180,15,195},s->muted,s->caption);}
        }
        return TRUE;
    }
    case WM_CTLCOLORDLG:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
    case WM_CTLCOLORBTN:
    case WM_CTLCOLORSTATIC:
        return HandlePageCtlColor(h,s,msg,wp,lp);
    case WM_DESTROY:
        openDialog=nullptr;
        DestroyDialogResources(s);
        return TRUE;
    }
    return FALSE;
}

void ShowSettingsPage(SettingsPage page){
    if(SidebarIndexForPage(page)<0)page=SettingsPage::Tools;
    if(openDialog){
        PostMessageW(openDialog,WM_APP_SELECT_PAGE,static_cast<WPARAM>(page),0);
        HWND top=GetAncestor(openDialog,GA_ROOT);
        SetForegroundWindow(top?top:openDialog);
        return;
    }
    if(!nativeSkinReady){
        CspIdleLog("Native skin unavailable; opening Win32 fallback settings dialog.");
    }

    DialogState state{};
    state.activePage=page;
    state.uiLangDraft=CspPlus::UiLanguage::GetMode();
    state.initialUiLang=state.uiLangDraft;
    state.featuresLoaded=ReadFunctionSettings(state.features,&state.coreFeaturesLoaded);
    state.initialFeatures=state.features;
    RefreshFilterCategorySlots(&state);
    state.flipHoldDraftMs=CanvasFlipModule::GetHoldIntervalMs();
    state.initialFlipHoldMs=state.flipHoldDraftMs;
    state.layerDraft=GetLayerLabelStyle();
    state.initialLayerStyle=state.layerDraft;
    state.workTimeDraft=GetWorkTimeStyle();
    state.initialWorkTime=state.workTimeDraft;
    state.historyDraft=HistoryModule::GetSettings();
    state.initialHistory=state.historyDraft;
    state.brushDraft=BrushOptimizeBridge::ReadForDialog(
        state.brushAvailable,state.brushBusy,
        &state.brushMipmapSupported,&state.brushCrispSupported,
        &state.brushNaturalMediaSupported,&state.brushPredictiveSupported);
    state.brushMipmapLastActiveMode=(state.brushDraft.vramMipmap!=0u)?state.brushDraft.vramMipmap:(state.brushCrispSupported?2u:1u);
    state.brushNaturalMediaLastActiveMode=(state.brushDraft.naturalMediaMode!=0u)?state.brushDraft.naturalMediaMode:3u;
    state.initialBrush=state.brushDraft;
    state.hudAvailable=BrushSizeHudModule::Available();
    state.hudDraft=BrushSizeHudModule::GetConfig();
    state.initialHud=state.hudDraft;

    // Prefer CSP 5.1.5's real native Preferences shell (0xbe0001) when verified & native skin ready.
    if(nativeSkinReady&&NativePrefHost::Show(state))return;

    // Fallback to the native-skinned Win32 unified left-sidebar dialog on older hosts.
    state.nativeHosted=false;
    state.nativeBrushCombo=false;
    state.nativeEditBoxes=false;
    state.nativeFrameHwnd=nullptr;
    state.onOkEnabledChanged=nullptr;
    state.onPageSelectedByCode=nullptr;
    state.onPollNativeListBox=nullptr;
    state.onSyncNativeBrushCombo=nullptr;
    state.onSyncNativeEdits=nullptr;
    state.onSetNativeEditText=nullptr;
    state.onLanguageChanged=nullptr;
    state.controls.clear();
    state.frame.clear();
    for(auto& pixels:state.checks)pixels.clear();
    state.initializing=true;

    alignas(DWORD) unsigned char bytes[256]{};auto d=reinterpret_cast<DLGTEMPLATE*>(bytes);
    d->style=WS_POPUP|WS_SYSMENU|WS_CLIPCHILDREN;d->dwExtendedStyle=0;d->cx=420;d->cy=280;
    auto words=reinterpret_cast<WORD*>(bytes+sizeof(DLGTEMPLATE));*words++=0;*words++=0;
    wcscpy_s(reinterpret_cast<wchar_t*>(words),70,UiPick(L"工具设置 — 清漆层",L"Tool Settings — CSP Tool PLUS"));
    if(DialogBoxIndirectParamW(instance,d,Owner(),DialogProc,reinterpret_cast<LPARAM>(&state))==-1)
        CspIdleLog("Could not create unified 工具设置 dialog.");
}
void ShowWorkTimeStyle(){ShowSettingsPage(SettingsPage::WorkTime);}
void ShowFunctionSettings(){ShowSettingsPage(SettingsPage::Tools);}
bool ShowAboutDialog(){return NativeAboutHost::Show();}
bool IsNativeSkinReady(){return nativeSkinReady;}
void InitializeCspPlusSettings(HMODULE self,void* base,const wchar_t* ini,bool prepareT2Defaults){
    instance=self;host=static_cast<unsigned char*>(base);configPath=ini?ini:L"";
    if(ini&&*ini){
        CspPlus::UiLanguage::LoadFromIni(ini);
    }
    if(prepareT2Defaults){
        const bool t2Supported=CspHost::IsCsp515();
        VhsvModule::Prepare(ini,t2Supported);
        CanvasFlipModule::Prepare(ini,t2Supported);
        HistoryModule::Prepare(ini,t2Supported);
        ScrollbarHideModule::Prepare(ini,t2Supported);
        MixPaletteModule::Prepare(ini,t2Supported);
        BlendModePreviewModule::Prepare(ini,t2Supported);
        BrushSizeHudModule::Prepare(ini,t2Supported);
        BrushOptimizeBridge::Prepare(ini,t2Supported);
    }
    // The batch settings UI is retired. Ignore its legacy INI key, including
    // stale DetailedHistory=1 values, without rewriting unrelated preferences.
    PublishEffectsHistory(false);
    bool enabled=GetPrivateProfileIntW(L"Display",L"CustomFormatEnabled",0,ini)!=0;
    wchar_t raw[128]{};GetPrivateProfileStringW(L"Display",L"DurationFormat",L"",raw,128,ini);
    std::wstring pattern=DEFAULT_FORMAT,decoded,preview,error;
    if(raw[0]&&DecodeDurationPatternFromIni(raw,decoded)&&FormatDuration(decoded,0,preview,error))pattern=decoded;
    if(!enabled&&pattern==L"HH 小时 mm 分 ss 秒")pattern=DEFAULT_FORMAT;
    AcquireSRWLockExclusive(&settingsLock);settings.enabled=enabled;settings.pattern=pattern;++settings.generation;ReleaseSRWLockExclusive(&settingsLock);
}
bool InitializeCspPlus(HMODULE self,void* base,const wchar_t* ini){
    InitializeCspPlusSettings(self,base,ini);
    return base?InitializeCspPlusMenu(base):true;
}
