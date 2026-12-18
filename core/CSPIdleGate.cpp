#include "CacheSlot.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string>
#include <vector>
#include "CspPlusInternal.h"
#include "IdleGateRule.h"
#include "CspPlus.h"
#include "NativeBridge.h"
#include "HostProfileSession.h"
#include "HostProfileV2Loader.h"
#include "ChannelBBindings.h"
#include "VhsvModule.h"
#include "CanvasFlipModule.h"
#include "HistoryModule.h"
#include "ScrollbarHideModule.h"
#include "MixPaletteModule.h"
#include "BlendModePreviewModule.h"
#include "BrushSizeHudModule.h"
#include "NavigatorPreviewModule.h"
#include "SearchBoxPopupModule.h"
#include "Sai2BlendModule.h"
#include "ColorPreviewDebounce.h"
#include "NativeFilterPassModule.h"
#include "TonalSmoothModule.h"
#pragma comment(lib,"user32.lib")
extern "C" BOOL WINAPI CspVirtualProtect(LPVOID,SIZE_T,DWORD,PDWORD);
static wchar_t idleLog[32768];
static SRWLOCK logLock=SRWLOCK_INIT;
static void(*originalReset)(void*);
static SRWLOCK gateLock=SRWLOCK_INIT;
static IdleGateState entries[32];
static uint64_t lastSeen[32]{};
static bool verboseDiagnostics=false;
static unsigned char* companionHostBase=nullptr;
static HMODULE companionSelfModule=nullptr;
static std::wstring companionIniPath;
static bool vhsvGuardFailed=false;
static LONG allowedCount,blockedCount;
static volatile LONG64 lastLog;
static void LogIdle(const char* text) {
    DWORD saved=GetLastError();
    if(!text||!idleLog[0]){SetLastError(saved);return;}
    AcquireSRWLockExclusive(&logLock);
    WIN32_FILE_ATTRIBUTE_DATA attr{};
    if(GetFileAttributesExW(idleLog,GetFileExInfoStandard,&attr) && (attr.nFileSizeHigh||attr.nFileSizeLow>2*1024*1024)) {
        bool rotatedOk=false;
        try {
            std::wstring rotated(idleLog);
            rotated+=L".1";
            rotatedOk=MoveFileExW(idleLog,rotated.c_str(),MOVEFILE_REPLACE_EXISTING)!=FALSE;
        } catch(...) { rotatedOk=false; }
        if(!rotatedOk) {
            ReleaseSRWLockExclusive(&logLock);
            SetLastError(saved);
            return;
        }
    }
    SYSTEMTIME t;GetSystemTime(&t);char line[2048];
    int len=_snprintf_s(line,sizeof(line),_TRUNCATE,"%04u-%02u-%02uT%02u:%02u:%02uZ pid=%lu %.1800s\r\n",t.wYear,t.wMonth,t.wDay,t.wHour,t.wMinute,t.wSecond,GetCurrentProcessId(),text);
    if(len<0)len=lstrlenA(line);
    HANDLE f=CreateFileW(idleLog,FILE_APPEND_DATA,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(f!=INVALID_HANDLE_VALUE){DWORD n;WriteFile(f,line,len,&n,nullptr);CloseHandle(f);}ReleaseSRWLockExclusive(&logLock);SetLastError(saved);
}
bool CspVerboseDiagnostics(){return verboseDiagnostics;}

void CspIdleLog(const char* text){LogIdle(text);}

static void HookReset(void* recorder) {
    if(!nativeCallbacksActive.load()){originalReset(recorder);return;}
    DWORD saved=GetLastError();LASTINPUTINFO input{sizeof(input),0};
    bool allow=true;DWORD now=GetTickCount();
    if(GetLastInputInfo(&input)) {
        AcquireSRWLockExclusive(&gateLock);
        IdleGateState* selected=CacheSlot(entries,[&](const auto& entry){return entry.used&&entry.object==reinterpret_cast<uintptr_t>(recorder);},[](const auto& entry){return !entry.used;},[](const auto& entry){return lastSeen[&entry-entries];});
        lastSeen[selected-entries]=GetTickCount64();
        allow=IdleGateAllow(*selected,reinterpret_cast<uintptr_t>(recorder),input.dwTime,now);
        ReleaseSRWLockExclusive(&gateLock);
    }
    if(allow)InterlockedIncrement(&allowedCount);else InterlockedIncrement(&blockedCount);
    LONG64 tick=static_cast<LONG64>(GetTickCount64()),previous=InterlockedCompareExchange64(&lastLog,0,0);
    if(verboseDiagnostics&&tick-previous>=10000&&InterlockedCompareExchange64(&lastLog,tick,previous)==previous){char line[256];sprintf_s(line,"gate pc_idle_ms=%lu allowed=%ld blocked=%ld",static_cast<DWORD>(now-input.dwTime),allowedCount,blockedCount);LogIdle(line);}
    SetLastError(saved);if(allow)originalReset(recorder);
}

static std::wstring ResolveFallbackIniPath() {
    std::vector<wchar_t> localApp(32768,L'\0');
    DWORD n=GetEnvironmentVariableW(L"LOCALAPPDATA",localApp.data(),static_cast<DWORD>(localApp.size()));
    if(!n||n>=localApp.size()-64)return {};
    std::wstring path(localApp.data(),n);
    path+=L"\\CSPPlus\\CSPMOD-Idle.ini";
    if(GetFileAttributesW(path.c_str())!=INVALID_FILE_ATTRIBUTES)return path;
    return {};
}

static void OnMenuRegisteredHealthy() {
    CspProfileV2::HostProfileSession::Instance().MarkStartupHealthy();
}

bool InitializeIdleGate(HMODULE self) {
    using namespace CspProfileV2;
    std::vector<wchar_t> iniBuf(32768,L'\0');
    DWORD n=GetModuleFileNameW(self,iniBuf.data(),static_cast<DWORD>(iniBuf.size()));
    if(!n||n>=iniBuf.size()-32)return false;
    iniBuf[n]=L'\0';
    wchar_t* slash=wcsrchr(iniBuf.data(),L'\\');if(!slash)return false;slash[1]=0;
    if(wcscpy_s(idleLog,iniBuf.data())!=0||wcscat_s(idleLog,L"CSPMOD-idle.log")!=0)return false;
    std::wstring iniPath(iniBuf.data());
    iniPath+=L"CSPMOD-Idle.ini";
    std::wstring fallbackIni=ResolveFallbackIniPath();
    if(!fallbackIni.empty())iniPath=std::move(fallbackIni);
    const wchar_t* ini=iniPath.c_str();
    verboseDiagnostics=GetPrivateProfileIntW(L"Diagnostics",L"Verbose",0,ini)!=0;
    const bool idleEnabled=GetPrivateProfileIntW(L"WorkTime",L"Enabled",0,ini)!=0;

    auto base=reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
    companionHostBase=base;
    companionSelfModule=self;
    companionIniPath=iniPath;

    // Stage A + Stage B: single process-wide SHA-256 fingerprint & Profile v2 selection.
    auto& sess=HostProfileSession::Instance();
    sess.EnsureStageA(self);
    if(!sess.ExeSha256().empty()){
        LogIdle(sess.ExeSha256().c_str());
        // Keep legacy CspHost in sync for compiled built-in hosts so not-yet-migrated
        // T2 modules continue running identically on CSP 5.1.5 / 5.1.0 / 5.0.1 / UDM 4.0.5.
        (void)CspHost::Select(sess.ExeSha256().c_str());
    }
    sess.EnsureStageB(base);
    LogIdle(sess.FormatHostSummaryLine().c_str());
    if(sess.RecordedCrashOnThisLaunch()){
        char warn[256];
        sprintf_s(warn,"CrashGuard: previous launch aborted at stage='%s' (globalSafeMode=%d).",
                  sess.LastCrashedStage().c_str(),sess.GlobalSafeMode()?1:0);
        LogIdle(warn);
    }

    // Always prepare settings/INI state so degraded UI can open safely with real paths.
    // When a verified Profile v2 is present, defer T2/T3 Prepare() to the Profile v2 block
    // below so we never emit a spurious legacy IsCsp515()==false log on CSP 5.2.0.0+.
    const HostProfileV2* profile=sess.Profile();
    const bool hasValidProfile=(profile!=nullptr&&sess.IsStageBValid());
    const bool isUdmHost=CspHost::IsUdm405()||(profile&&(profile->host.family==HostFamily::UdmPro||profile->host.family==HostFamily::UdmEx));
    if(isUdmHost){
        InitializeUdmSmoothFilterZhRedirect(base);
    }
    vhsvGuardFailed=false;
    InitializeCspPlusSettings(self,base,ini,!hasValidProfile);
    SetModuleStatusQueryCallback([](const char* modName) noexcept {
        return CspProfileV2::HostProfileSession::Instance().GetModuleStatus(modName);
    });

    if(!hasValidProfile){
        sess.SetModuleStatus("menu",ModuleStatus::ProfileMissing);
        sess.SetModuleStatus("worktime",ModuleStatus::ProfileMissing);
        sess.SetModuleStatus("idle",idleEnabled?ModuleStatus::ProfileMissing:ModuleStatus::DisabledByUser);
        LogIdle(sess.FormatModulesSummaryLine().c_str());
        sess.MarkStartupHealthy();
        LogIdle("Unsupported executable; original work-time behavior retained.");
        return false;
    }

    // Preserve built-in compiled preflight checks for legacy compiled profiles.
    if(profile->source==ProfileSource::Builtin){
        const auto read=[](uintptr_t p,void* b,size_t len){SIZE_T count=0;return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(p),b,len,&count)&&count==len;};
        if(CspHost::IsCsp515()){
            uintptr_t failed=0;
            if(!Csp515::Check(reinterpret_cast<uintptr_t>(base),Csp515::Group::Companion,read,true,&failed)){
                char line[160];sprintf_s(line,"CSP 5.1.5 companion native preflight failed at RVA %llx",static_cast<unsigned long long>(failed));LogIdle(line);
                sess.MarkStartupHealthy();
                return false;
            }
        } else if(CspHost::IsCsp501()){
            uintptr_t failed=0;
            if(!Csp501::Check(reinterpret_cast<uintptr_t>(base),Csp501::Group::Companion,read,true,&failed)){
                char line[160];sprintf_s(line,"CSP 5.0.1 companion native preflight failed at RVA %llx",static_cast<unsigned long long>(failed));LogIdle(line);
                sess.MarkStartupHealthy();
                return false;
            }
        }
    }

    // Configure optional NativeSkin & main-window handle binding from Profile v2.
    {
        NativeSkinBinding skinBinding{};
        const bool hasSkin=ExtractNativeSkinBinding(*profile,skinBinding);
        uint32_t hwndRva=0;
        if(const auto* dr=profile->DataRef("nativeWindowHandleGlobal")){
            if(VerifyDataRef(reinterpret_cast<uintptr_t>(base),*dr,DefaultProcessMemReader)==ModuleStatus::Ready){
                hwndRva=dr->dataRva;
            }
        }
        bool skinGuardsOk=hasSkin;
        if(hasSkin&&!skinBinding.guards.empty()){
            skinGuardsOk=(VerifyGuards(reinterpret_cast<uintptr_t>(base),skinBinding.guards,DefaultProcessMemReader)==ModuleStatus::Ready);
        }
        SetNativeSkinBinding(skinGuardsOk?&skinBinding:nullptr,hwndRva);
        sess.SetModuleStatus("nativeskin",!hasSkin?ModuleStatus::ProfileMissing:(skinGuardsOk?ModuleStatus::Ready:ModuleStatus::GuardMismatch));
    }

    // Configure optional NativePrefHost (+ Popup/EditBox) & NativeAboutHost from Profile v2.
    {
        NativePrefBinding prefB{};
        const bool hasPref=ExtractNativePrefBinding(*profile,prefB);
        SetNativePrefBinding(hasPref?&prefB:nullptr);
        if(hasPref){
            sess.SetModuleStatus("nativepref",ModuleStatus::Ready);
            sess.SetModuleStatus("prefpopup",prefB.hasPopup?ModuleStatus::Ready:ModuleStatus::ProfileMissing);
            sess.SetModuleStatus("prefedit",prefB.hasEditBox?ModuleStatus::Ready:ModuleStatus::ProfileMissing);
        } else if(profile->source==ProfileSource::Builtin&&CspHost::IsCsp515()){
            sess.SetModuleStatus("nativepref",ModuleStatus::Ready);
            sess.SetModuleStatus("prefpopup",ModuleStatus::Ready);
            sess.SetModuleStatus("prefedit",ModuleStatus::Ready);
        } else {
            sess.SetModuleStatus("nativepref",ModuleStatus::ProfileMissing);
            sess.SetModuleStatus("prefpopup",ModuleStatus::ProfileMissing);
            sess.SetModuleStatus("prefedit",ModuleStatus::ProfileMissing);
        }

        NativeAboutBinding aboutB{};
        const bool hasAbout=ExtractNativeAboutBinding(*profile,aboutB);
        SetNativeAboutBinding(hasAbout?&aboutB:nullptr);
        if(hasAbout){
            sess.SetModuleStatus("nativeabout",ModuleStatus::Ready);
        } else if(profile->source==ProfileSource::Builtin&&CspHost::IsCsp515()){
            sess.SetModuleStatus("nativeabout",ModuleStatus::Ready);
        } else {
            sess.SetModuleStatus("nativeabout",ModuleStatus::ProfileMissing);
        }
    }

    SetCspPlusMenuReadyCallback(OnMenuRegisteredHealthy);
    bool anyModuleActive=false;
    NativeHookBatchScope preCommitBatch;

    // 1. T1 Module: channelB.menu (independent fault isolation)
    {
        MenuBinding menuB{};
        if(sess.IsStageBlocked("channelB.menu",ModuleTier::T1)){
            sess.SetModuleStatus("menu",ModuleStatus::SafeModeBlocked);
            LogIdle("CSP+ menu skipped by CrashGuard safe mode.");
        } else if(!ExtractMenuBinding(*profile,menuB)){
            sess.SetModuleStatus("menu",ModuleStatus::ProfileMissing);
        } else {
            sess.EnterStage("channelB.menu");
            ConfigureFilterMenuMode(ini);
            if(InitializeCspPlusMenu(base,&menuB)){
                FilterPluginMenuBinding fpB{};
                if(ExtractFilterPluginMenuBinding(*profile,fpB)){
                    InitializeCspPlusFilterMenu(base,&fpB);
                }
                sess.SetModuleStatus("menu",ModuleStatus::Ready);
                anyModuleActive=true;
            } else {
                RollbackNativeHooks();
                sess.SetModuleStatus("menu",ModuleStatus::GuardMismatch);
            }
        }
    }

    // 2. T1 Module: channelB.workTimeDisplay (independent fault isolation)
    {
        WorkTimeDisplayBinding wtB{};
        if(sess.IsStageBlocked("channelB.workTimeDisplay",ModuleTier::T1)){
            sess.SetModuleStatus("worktime",ModuleStatus::SafeModeBlocked);
            LogIdle("WorkTimeDisplay skipped by CrashGuard safe mode.");
        } else if(!ExtractWorkTimeDisplayBinding(*profile,wtB)){
            sess.SetModuleStatus("worktime",ModuleStatus::ProfileMissing);
        } else {
            sess.EnterStage("channelB.workTimeDisplay");
            if(InitializeWorkTimeDisplay(base,&wtB)){
                sess.SetModuleStatus("worktime",ModuleStatus::Ready);
                anyModuleActive=true;
            } else {
                sess.SetModuleStatus("worktime",ModuleStatus::GuardMismatch);
            }
        }
    }

    // 3. T1 Module: channelB.idleGate (independent fault isolation)
    if(!idleEnabled){
        sess.SetModuleStatus("idle",ModuleStatus::DisabledByUser);
        LogIdle("Idle gate disabled; seconds display configured independently.");
    } else if(sess.IsStageBlocked("channelB.idleGate",ModuleTier::T1)){
        sess.SetModuleStatus("idle",ModuleStatus::SafeModeBlocked);
        LogIdle("Idle gate skipped by CrashGuard safe mode.");
    } else {
        IdleGateBinding igB{};
        if(!ExtractIdleGateBinding(*profile,igB)){
            sess.SetModuleStatus("idle",ModuleStatus::ProfileMissing);
        } else {
            sess.EnterStage("channelB.idleGate");
            const auto baseAddr=reinterpret_cast<uintptr_t>(base);
            uint8_t actualReset[32]{};
            const bool guardsOk=
                VerifyGuardAndRead(baseAddr,igB.guardReset,DefaultProcessMemReader,actualReset)==ModuleStatus::Ready&&
                VerifyGuardAndRead(baseAddr,igB.guardCompare,DefaultProcessMemReader,nullptr)==ModuleStatus::Ready&&
                VerifyGuards(baseAddr,igB.extraGuards,DefaultProcessMemReader)==ModuleStatus::Ready;
            if(!guardsOk){
                sess.SetModuleStatus("idle",ModuleStatus::GuardMismatch);
                LogIdle("Idle reset or threshold signature mismatch; idle gate skipped.");
            } else {
                auto target=base+igB.rvaResetTimer;
                if(InstallNativeHook(target,reinterpret_cast<void*>(HookReset),actualReset,igB.guardReset.len,&originalReset)!=nullptr){
                    sess.SetModuleStatus("idle",ModuleStatus::Ready);
                    anyModuleActive=true;
                    LogIdle("Installed PC-input gate; original 120-second idle threshold retained.");
                } else {
                    sess.SetModuleStatus("idle",ModuleStatus::InitFailed);
                    LogIdle("Cannot install PC-input gate.");
                }
            }
        }
    }

    // Sync Profile v2 T2/T3 preferences ONCE before hook installation (supports non-5.1.5 hosts like 5.2.0.0)
    const bool builtin515=(profile->source==ProfileSource::Builtin&&CspHost::IsCsp515());
    {
        const auto* hm=profile->Module("channelB.history");
        HistoryModule::Prepare(ini,(hm&&hm->verified)||builtin515);
    }
    {
        const auto* fm=profile->Module("channelB.canvasFlip");
        CanvasFlipModule::Prepare(ini,(fm&&fm->verified)||builtin515);
    }
    {
        const auto* sm=profile->Module("channelB.scrollbarHide");
        ScrollbarHideModule::Prepare(ini,(sm&&sm->verified)||builtin515);
    }
    {
        const auto* mm=profile->Module("channelB.mixPalette");
        MixPaletteModule::Prepare(ini,(mm&&mm->verified)||builtin515);
    }
    {
        const auto* bm=profile->Module("channelB.blendModeHoverPreview");
        BlendModePreviewModule::Prepare(ini,bm&&bm->verified);
    }
    {
        const auto* hudm=profile->Module("channelB.brushSizeHud");
        BrushSizeHudModule::Prepare(ini,hudm&&hudm->verified);
    }
    {
        const auto* navm=profile->Module("channelB.navigatorPreview");
        NavigatorPreviewModule::Prepare(ini,navm&&navm->verified);
    }
    {
        const auto* sbm=profile->Module("channelB.searchBoxPopup");
        SearchBoxPopupModule::Prepare(ini,sbm&&sbm->verified);
    }
    {
        const auto* s2m=profile->Module("channelB.sai2Blend");
        Sai2BlendModule::Prepare(ini,s2m&&s2m->verified);
    }
    if(sess.IsStageBlocked("channelA.brushLab",ModuleTier::T3)){
        SetBrushOptimizeSupported(ini,false);
        sess.SetModuleStatus("brushlab",ModuleStatus::SafeModeBlocked);
    } else if(const auto* bm=profile->Module("channelA.brushLab"); bm&&bm->verified){
        SetBrushOptimizeSupported(ini,true);
        sess.SetModuleStatus("brushlab",ModuleStatus::Ready);
    } else if(builtin515){
        SetBrushOptimizeSupported(ini,true);
        sess.SetModuleStatus("brushlab",ModuleStatus::Ready);
    } else {
        SetBrushOptimizeSupported(ini,false);
        sess.SetModuleStatus("brushlab",ModuleStatus::ProfileMissing);
    }
    {
        VhsvBinding vhsvB{};
        if(sess.IsStageBlocked("channelB.vhsv",ModuleTier::T2)){
            VhsvModule::SetBinding(nullptr,0);
            VhsvModule::Prepare(ini,false);
        } else if(ExtractVhsvBinding(*profile,vhsvB)){
            const auto baseAddr=reinterpret_cast<uintptr_t>(base);
            const bool vGuardsOk=
                VerifyGuards(baseAddr,vhsvB.guards,DefaultProcessMemReader)==ModuleStatus::Ready&&
                VerifyGuards(baseAddr,vhsvB.dataRefGuards,DefaultProcessMemReader)==ModuleStatus::Ready;
            if(vGuardsOk){
                uint32_t hwndRva=0;
                if(const auto* dr=profile->DataRef("nativeWindowHandleGlobal"))hwndRva=dr->dataRva;
                VhsvModule::SetBinding(&vhsvB,hwndRva);
                VhsvModule::Prepare(ini,true);
            } else {
                vhsvGuardFailed=true;
                VhsvModule::SetBinding(nullptr,0);
                VhsvModule::Prepare(ini,false);
                LogIdle("V-HSV Profile v2 guard mismatch; V-HSV disabled for this host.");
            }
        } else if(builtin515){
            VhsvModule::SetBinding(nullptr,0);
            VhsvModule::Prepare(ini,true);
        } else {
            VhsvModule::SetBinding(nullptr,0);
            VhsvModule::Prepare(ini,false);
        }
    }

    // 4. Pre-commit T2 Modules (Profile v2 driven where decoupled; CrashGuard isolated)
    {
        LayerLabelBinding llB{};
        if(sess.IsStageBlocked("channelB.layerLabel",ModuleTier::T2)){
            sess.SetModuleStatus("layerlabel",ModuleStatus::SafeModeBlocked);
        } else if(!ExtractLayerLabelBinding(*profile,llB)){
            sess.SetModuleStatus("layerlabel",ModuleStatus::ProfileMissing);
        } else {
            sess.EnterStage("channelB.layerLabel");
            InitializeLayerLabelSettings(self,base,ini);
            const bool llOk=InitializeLayerLabelDisplay(base,&llB);
            sess.SetModuleStatus("layerlabel",llOk?ModuleStatus::Ready:ModuleStatus::GuardMismatch);
            if(llOk)anyModuleActive=true;
        }
    }
    {
        CanvasFlipBinding cfB{};
        if(sess.IsStageBlocked("channelB.canvasFlip",ModuleTier::T2)){
            sess.SetModuleStatus("flip",ModuleStatus::SafeModeBlocked);
        } else if(ExtractCanvasFlipBinding(*profile,cfB)){
            sess.EnterStage("channelB.canvasFlip");
            const bool cfOk=CanvasFlipModule::InitializeHooks(base,&cfB);
            sess.SetModuleStatus("flip",cfOk?ModuleStatus::Ready:ModuleStatus::GuardMismatch);
            if(cfOk)anyModuleActive=true;
        } else if(profile->source==ProfileSource::Builtin&&CspHost::IsCsp515()){
            sess.EnterStage("channelB.canvasFlip");
            const bool cfOk=CanvasFlipModule::InitializeHooks(base);
            sess.SetModuleStatus("flip",cfOk?ModuleStatus::Ready:ModuleStatus::InitFailed);
            if(cfOk)anyModuleActive=true;
        } else {
            sess.SetModuleStatus("flip",ModuleStatus::ProfileMissing);
        }
    }

    if(!anyModuleActive){
        LogIdle(sess.FormatModulesSummaryLine().c_str());
        sess.MarkStartupHealthy();
        LogIdle("No companion modules activated for this host.");
        return false;
    }
    if(!preCommitBatch.Commit()){
        LogIdle("ERROR: companion pre-commit hook batch commit failed.");
        return false;
    }
    {
        char line[160];
        sprintf_s(line,"Companion native menu, work-time and profile prepared (hooks=%zu, freezes=%llu); waiting for core commit.",
                  nativeHookCount,static_cast<unsigned long long>(nativeThreadFreezeCount.load(std::memory_order_relaxed)));
        LogIdle(line);
    }
    return true;
}

void CommitIdleGateInitialization(){
    using namespace CspProfileV2;
    auto& sess=HostProfileSession::Instance();
    // Verify no pre-commit companion hook was overwritten by core Detours during CommitHooks(),
    // and install post-commit companion hooks only after core Detours have written their bytes
    // so every byte guard detects any core/companion target collision immediately.
    uintptr_t conflictRva=0;
    if(companionHostBase&&!VerifyNativeHooksIntact(reinterpret_cast<uintptr_t>(companionHostBase),&conflictRva)){
        char line[192];
        sprintf_s(line,"WARNING: companion hook at RVA 0x%llx was modified during core hook commit!",static_cast<unsigned long long>(conflictRva));
        LogIdle(line);
    }
    const HostProfileV2* profile=sess.Profile();
    NativeHookBatchScope postCommitBatch;
    // Profile v2 decoupled post-commit modules: history & colorPreviewDebounce
    if(companionHostBase&&profile&&sess.IsStageBValid()){
        {
            HistoryBinding histB{};
            if(sess.IsStageBlocked("channelB.history",ModuleTier::T2)){
                sess.SetModuleStatus("history",ModuleStatus::SafeModeBlocked);
            } else if(!ExtractHistoryBinding(*profile,histB)){
                sess.SetModuleStatus("history",ModuleStatus::ProfileMissing);
            } else {
                sess.EnterStage("channelB.history");
                const bool ok=HistoryModule::InitializeHooks(companionHostBase,&histB);
                sess.SetModuleStatus("history",ok?ModuleStatus::Ready:ModuleStatus::GuardMismatch);
            }
        }
        {
            ColorPreviewDebounceBinding cpB{};
            if(sess.IsStageBlocked("channelB.colorPreviewDebounce",ModuleTier::T1)){
                sess.SetModuleStatus("colorDebounce",ModuleStatus::SafeModeBlocked);
            } else if(!ExtractColorPreviewDebounceBinding(*profile,cpB)){
                sess.SetModuleStatus("colorDebounce",ModuleStatus::ProfileMissing);
            } else {
                sess.EnterStage("channelB.colorPreviewDebounce");
                const bool ok=ColorPreviewDebounceModule::InitializeHooks(companionHostBase,&cpB);
                sess.SetModuleStatus("colorDebounce",ok?ModuleStatus::Ready:ModuleStatus::GuardMismatch);
            }
        }
        {
            ScrollbarHideBinding sbB{};
            if(sess.IsStageBlocked("channelB.scrollbarHide",ModuleTier::T2)){
                sess.SetModuleStatus("scrollhide",ModuleStatus::SafeModeBlocked);
            } else if(ExtractScrollbarHideBinding(*profile,sbB)){
                sess.EnterStage("channelB.scrollbarHide");
                const bool ok=ScrollbarHideModule::InitializeHooks(companionHostBase,&sbB);
                sess.SetModuleStatus("scrollhide",ok?ModuleStatus::Ready:ModuleStatus::GuardMismatch);
            } else if(profile->source==ProfileSource::Builtin&&CspHost::IsCsp515()){
                sess.EnterStage("channelB.scrollbarHide");
                const bool ok=ScrollbarHideModule::InitializeHooks(companionHostBase);
                sess.SetModuleStatus("scrollhide",ok?ModuleStatus::Ready:ModuleStatus::InitFailed);
            } else {
                sess.SetModuleStatus("scrollhide",ModuleStatus::ProfileMissing);
            }
        }
        {
            MixPaletteBinding mpB{};
            if(sess.IsStageBlocked("channelB.mixPalette",ModuleTier::T2)){
                sess.SetModuleStatus("mix",ModuleStatus::SafeModeBlocked);
            } else if(ExtractMixPaletteBinding(*profile,mpB)){
                sess.EnterStage("channelB.mixPalette");
                const bool ok=MixPaletteModule::InitializeHooks(companionHostBase,&mpB);
                sess.SetModuleStatus("mix",ok?ModuleStatus::Ready:ModuleStatus::GuardMismatch);
            } else if(profile->source==ProfileSource::Builtin&&CspHost::IsCsp515()){
                sess.EnterStage("channelB.mixPalette");
                const bool ok=MixPaletteModule::InitializeHooks(companionHostBase);
                sess.SetModuleStatus("mix",ok?ModuleStatus::Ready:ModuleStatus::InitFailed);
            } else {
                sess.SetModuleStatus("mix",ModuleStatus::ProfileMissing);
            }
        }
        if(profile->Module("channelB.blendModeHoverPreview")!=nullptr){
            BlendModePreviewBinding bmB{};
            if(sess.IsStageBlocked("channelB.blendModeHoverPreview",ModuleTier::T2)){
                sess.SetModuleStatus("blendpreview",ModuleStatus::SafeModeBlocked);
            } else if(ExtractBlendModePreviewBinding(*profile,bmB)){
                sess.EnterStage("channelB.blendModeHoverPreview");
                const bool ok=BlendModePreviewModule::InitializeHooks(companionHostBase,&bmB);
                sess.SetModuleStatus("blendpreview",ok?ModuleStatus::Ready:ModuleStatus::GuardMismatch);
            } else {
                sess.SetModuleStatus("blendpreview",ModuleStatus::ProfileMissing);
            }
        }
        {
            BrushSizeHudBinding hudB{};
            if(sess.IsStageBlocked("channelB.brushSizeHud",ModuleTier::T2)){
                sess.SetModuleStatus("brushsizehud",ModuleStatus::SafeModeBlocked);
            } else if(ExtractBrushSizeHudBinding(*profile,hudB)){
                sess.EnterStage("channelB.brushSizeHud");
                const bool ok=BrushSizeHudModule::InitializeHooks(companionHostBase,&hudB);
                sess.SetModuleStatus("brushsizehud",ok?ModuleStatus::Ready:ModuleStatus::GuardMismatch);
            } else {
                sess.SetModuleStatus("brushsizehud",ModuleStatus::ProfileMissing);
            }
        }
        {
            NavigatorPreviewBinding navB{};
            if(sess.IsStageBlocked("channelB.navigatorPreview",ModuleTier::T2)){
                sess.SetModuleStatus("navpreview",ModuleStatus::SafeModeBlocked);
            } else if(ExtractNavigatorPreviewBinding(*profile,navB)){
                sess.EnterStage("channelB.navigatorPreview");
                const bool ok=NavigatorPreviewModule::InitializeHooks(companionHostBase,&navB);
                sess.SetModuleStatus("navpreview",ok?ModuleStatus::Ready:ModuleStatus::GuardMismatch);
            } else {
                sess.SetModuleStatus("navpreview",ModuleStatus::ProfileMissing);
            }
        }
        {
            SearchBoxPopupBinding sbB{};
            if(sess.IsStageBlocked("channelB.searchBoxPopup",ModuleTier::T2)){
                sess.SetModuleStatus("searchpopup",ModuleStatus::SafeModeBlocked);
            } else if(ExtractSearchBoxPopupBinding(*profile,sbB)){
                sess.EnterStage("channelB.searchBoxPopup");
                const bool ok=SearchBoxPopupModule::InitializeHooks(companionHostBase,&sbB);
                sess.SetModuleStatus("searchpopup",ok?ModuleStatus::Ready:ModuleStatus::GuardMismatch);
            } else {
                sess.SetModuleStatus("searchpopup",ModuleStatus::ProfileMissing);
            }
        }
        {
            Sai2BlendBinding s2B{};
            if(sess.IsStageBlocked("channelB.sai2Blend",ModuleTier::T2)){
                sess.SetModuleStatus("sai2blend",ModuleStatus::SafeModeBlocked);
            } else if(ExtractSai2BlendBinding(*profile,s2B)){
                sess.EnterStage("channelB.sai2Blend");
                const bool ok=Sai2BlendModule::InitializeHooks(companionHostBase,&s2B);
                sess.SetModuleStatus("sai2blend",ok?ModuleStatus::Ready:ModuleStatus::GuardMismatch);
            } else {
                sess.SetModuleStatus("sai2blend",ModuleStatus::ProfileMissing);
            }
        }
    } else {
        sess.SetModuleStatus("history",ModuleStatus::ProfileMissing);
        sess.SetModuleStatus("colorDebounce",ModuleStatus::ProfileMissing);
        sess.SetModuleStatus("scrollhide",ModuleStatus::ProfileMissing);
        sess.SetModuleStatus("mix",ModuleStatus::ProfileMissing);
        sess.SetModuleStatus("brushsizehud",ModuleStatus::ProfileMissing);
        sess.SetModuleStatus("navpreview",ModuleStatus::ProfileMissing);
        sess.SetModuleStatus("searchpopup",ModuleStatus::ProfileMissing);
        sess.SetModuleStatus("sai2blend",ModuleStatus::ProfileMissing);
    }
    if(companionSelfModule&&companionHostBase){
        if(sess.IsStageBlocked("channelB.nativeFilterPass",ModuleTier::T2)){
            sess.SetModuleStatus("nativefilterpass",ModuleStatus::SafeModeBlocked);
        } else {
            sess.EnterStage("channelB.nativeFilterPass");
            const bool nfpOk=NativeFilterPassModule::Initialize(
                companionSelfModule,companionHostBase,
                companionIniPath.empty()?nullptr:companionIniPath.c_str());
            sess.SetModuleStatus("nativefilterpass",nfpOk?ModuleStatus::Ready:ModuleStatus::InitFailed);
        }
        if(sess.IsStageBlocked("channelB.tonalSmooth",ModuleTier::T2)){
            sess.SetModuleStatus("tonalsmooth",ModuleStatus::SafeModeBlocked);
        } else {
            sess.EnterStage("channelB.tonalSmooth");
            const bool tsOk=TonalSmoothModule::Initialize(
                companionHostBase,
                companionIniPath.empty()?nullptr:companionIniPath.c_str());
            sess.SetModuleStatus("tonalsmooth",tsOk?ModuleStatus::Ready:ModuleStatus::InitFailed);
        }
    }
    const bool postCommitOk=postCommitBatch.Commit();
    if(postCommitOk){
        nativeCallbacksActive.store(true);
        char line[160];
        sprintf_s(line,"Companion native callbacks committed (hooks=%zu, freezes=%llu).",
                  nativeHookCount,static_cast<unsigned long long>(nativeThreadFreezeCount.load(std::memory_order_relaxed)));
        LogIdle(line);
    } else {
        LogIdle("ERROR: companion post-commit hook batch commit failed; native callbacks remain inactive.");
    }
    // Schedule on the host UI thread after core commit.
    if(sess.IsStageBlocked("channelB.vhsv",ModuleTier::T2)){
        sess.SetModuleStatus("vhsv",ModuleStatus::SafeModeBlocked);
    } else if(VhsvModule::Available()){
        sess.EnterStage("channelB.vhsv");
        VhsvModule::OnNativeMenu();
        sess.SetModuleStatus("vhsv",ModuleStatus::Ready);
    } else if(vhsvGuardFailed){
        sess.SetModuleStatus("vhsv",ModuleStatus::GuardMismatch);
    } else {
        sess.SetModuleStatus("vhsv",ModuleStatus::ProfileMissing);
    }
    // Arm early Phase-A/Phase-B BrushLab startup sync immediately after core commit
    // (before HookLoad/TestNativeSkin) so engine hooks install as soon as CSP_BrushLab.dll registers.
    ScheduleBrushOptimizeStartupSync();
    LogIdle(sess.FormatModulesSummaryLine().c_str());
    // If menu hook isn't active to clear init.lock on first menu load, clear now.
    if(sess.GetModuleStatus("menu")!=ModuleStatus::Ready){
        sess.MarkStartupHealthy();
    }
}

bool AbortIdleGateInitialization(){
    TonalSmoothModule::Shutdown();
    NativeFilterPassModule::Shutdown();
    VhsvModule::Shutdown();
    CanvasFlipModule::Shutdown();
    HistoryModule::Shutdown();
    ScrollbarHideModule::Shutdown();
    MixPaletteModule::Shutdown();
    BlendModePreviewModule::Shutdown();
    BrushSizeHudModule::Shutdown();
    NavigatorPreviewModule::Shutdown();
    SearchBoxPopupModule::Shutdown();
    Sai2BlendModule::Shutdown();
    ColorPreviewDebounceModule::Shutdown();
    ShutdownLayerLabelDisplay();
    ShutdownWorkTimeDisplay();
    ShutdownCspPlusMenu();
    ShutdownUdmSmoothFilterZhRedirect();
    originalReset=nullptr;
    vhsvGuardFailed=false;
    const bool ok=RollbackNativeHooks();
    CspProfileV2::HostProfileSession::Instance().MarkStartupHealthy();
    LogIdle(ok?"Companion initialization aborted; native hooks restored and pre-commit state reset.":"ERROR: companion native-hook restore failed; restart required.");
    return ok;
}

namespace CspPlusInternal {
bool InitializeCompanionCore(HMODULE selfModule) { return InitializeIdleGate(selfModule); }
bool AbortCompanionCore() { return AbortIdleGateInitialization(); }
void CommitCompanionCore() { CommitIdleGateInitialization(); }
}
