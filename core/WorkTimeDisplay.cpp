#include "CacheSlot.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <atomic>
#include "NativeBridge.h"
#include "CspPlus.h"
#include "DurationFormat.h"
#include "HostProfileV2Loader.h"
extern "C" BOOL WINAPI CspVirtualProtect(LPVOID,SIZE_T,DWORD,PDWORD);
extern void CspIdleLog(const char*);
extern bool CspVerboseDiagnostics();
static void(*originalFormat)(NativeShared*,unsigned,int64_t);
static void* hostBase;
static CspProfileV2::WorkTimeDisplayBinding wtBinding{};
static volatile LONG64 lastDisplayLog;
static SRWLOCK displayCacheLock=SRWLOCK_INIT;
static std::atomic<bool> gettingStartedDone{false};
struct DisplayCache {void* object;void* control;int64_t second;unsigned generation;uint64_t lastSeen;};
static DisplayCache displayCache[16]{};

template<class T> static T DirectFn(uint32_t rva){
    return reinterpret_cast<T>(static_cast<unsigned char*>(hostBase)+rva);
}
static void WriteWideStringDirect(void* buffer,const wchar_t* value){
    DirectFn<void*(*)(void*)>(wtBinding.rvaPwStringInit)(buffer);
    if(!value)return;
    const int n=static_cast<int>(wcslen(value));
    if(n<=0)return;
    auto out=DirectFn<wchar_t*(*)(void*,int)>(wtBinding.rvaPwStringResize)(buffer,n);
    if(out)memcpy(out,value,static_cast<size_t>(n)*sizeof(wchar_t));
}

// Native UI helpers consume a shared_ptr passed by value via its address.
// GetChild gives this hook its own reference before originalFormat consumes its argument.
static void HookFormat(NativeShared* parent,unsigned id,int64_t milliseconds) {
    if(!nativeCallbacksActive.load()||!wtBinding.present){originalFormat(parent,id,milliseconds);return;}
    if(!gettingStartedDone.load(std::memory_order_relaxed)){
        RestoreGettingStarted();
        gettingStartedDone.store(true,std::memory_order_release);
    }
    NativeShared child{};
    const unsigned durationId=wtBinding.durationItemId;
    if(id==durationId && milliseconds>=0 && parent && parent->object)
        DirectFn<NativeShared*(*)(void*,NativeShared*,unsigned)>(wtBinding.rvaFindChild)(parent->object,&child,id);
    WorkTimeStyle style{};bool formatChanged=false;bool changed=true;
    if(child.object){
        style=GetWorkTimeStyle();
        PublishWorkTime(milliseconds);
        AcquireSRWLockExclusive(&displayCacheLock);
        auto matches=[&](const auto& entry){return entry.object==child.object&&entry.control==child.control;};
        DisplayCache* selected=CacheSlot(displayCache,matches,[](const auto& entry){return !entry.object;},[](const auto& entry){return entry.lastSeen;});
        if(matches(*selected)){formatChanged=selected->generation!=style.generation;changed=formatChanged||selected->second!=milliseconds/1000;}
        *selected={child.object,child.control,milliseconds/1000,style.generation,GetTickCount64()};
        ReleaseSRWLockExclusive(&displayCacheLock);
    }
    // Clear the native minute cache once when changing styles. The original
    // formatter consumes its shared_ptr argument, so the extra call owns a copy.
    if(formatChanged){auto copy=RetainNative(*parent);originalFormat(&copy,id,-1);}
    originalFormat(parent,id,milliseconds);
    if(child.object) {
        std::wstring text,error;
        if(style.enabled&&changed&&FormatDuration(style.pattern,milliseconds,text,error)) {
            alignas(16) unsigned char nativeString[0x30]{};
            WriteWideStringDirect(nativeString,text.c_str());
            DirectFn<void(*)(NativeShared*,void*)>(wtBinding.rvaStaticSetText)(&child,nativeString);
            DirectFn<void(*)(void*)>(wtBinding.rvaPwStringDestroy)(nativeString);
        } else DirectFn<void(*)(NativeShared*)>(wtBinding.rvaSharedRelease)(&child);
        LONG64 now=GetTickCount64(),previous=InterlockedCompareExchange64(&lastDisplayLog,0,0);
        if(CspVerboseDiagnostics() && now-previous>=10000 && InterlockedCompareExchange64(&lastDisplayLog,now,previous)==previous) {
            char line[160];sprintf_s(line,"display work_time_ms=%lld custom=%u style_generation=%u",milliseconds,style.enabled,style.generation);CspIdleLog(line);
        }
    } else if(child.control) {
        // Native shared_ptr destructor also handles an empty aliased pointer.
        DirectFn<void(*)(NativeShared*)>(wtBinding.rvaSharedRelease)(&child);
    }
}

void ShutdownWorkTimeDisplay() noexcept {
    wtBinding={};
    originalFormat=nullptr;
    gettingStartedDone.store(false,std::memory_order_release);
}

bool InitializeWorkTimeDisplay(void* base, const CspProfileV2::WorkTimeDisplayBinding* binding) {
    if(!base||!binding||!binding->present){
        CspIdleLog("WorkTimeDisplay: no verified profile binding; original display retained.");
        return false;
    }
    hostBase=base;
    wtBinding=*binding;
    const auto baseAddr=reinterpret_cast<uintptr_t>(base);
    uint8_t actualPrologue[32]{};
    if(CspProfileV2::VerifyGuardAndRead(baseAddr,wtBinding.guardFormat,CspProfileV2::DefaultProcessMemReader,actualPrologue)!=CspProfileV2::ModuleStatus::Ready){
        wtBinding={};
        CspIdleLog("Display prologue mismatch; original display retained.");
        return false;
    }
    if(CspProfileV2::VerifyGuards(baseAddr,wtBinding.extraGuards,CspProfileV2::DefaultProcessMemReader)!=CspProfileV2::ModuleStatus::Ready){
        wtBinding={};
        CspIdleLog("Display extra guard mismatch; original display retained.");
        return false;
    }
    auto target=static_cast<unsigned char*>(base)+wtBinding.rvaFormatWorkTime;
    if(!InstallNativeHook(target,reinterpret_cast<void*>(HookFormat),actualPrologue,wtBinding.guardFormat.len,&originalFormat)){
        wtBinding={};
        CspIdleLog("Display hook installation failed.");
        return false;
    }
    CspIdleLog("Installed configurable information-panel duration display; source is native document work_time_ms.");
    return true;
}

bool InitializeWorkTimeDisplay(void* base) {
    if(!base||!CspHost::IsSelected())return false;
    const char* hash=nullptr;
    switch(CspHost::selected.load()){
    case CspHost::Kind::Csp515: hash=Csp515::Hash; break;
    case CspHost::Kind::Csp510: hash=CspHost::Csp510Hash; break;
    case CspHost::Kind::Csp510Original: hash=CspHost::Csp510OriginalHash; break;
    case CspHost::Kind::Csp501: hash=Csp501::Hash; break;
    case CspHost::Kind::Udm405: hash=CspHost::Udm405Hash; break;
    default: return false;
    }
    CspProfileV2::HostProfileV2 prof{};
    CspProfileV2::WorkTimeDisplayBinding b{};
    if(!CspProfileV2::TryBuildBuiltinProfileV2(hash,prof)||!CspProfileV2::ExtractWorkTimeDisplayBinding(prof,b))return false;
    return InitializeWorkTimeDisplay(base,&b);
}
