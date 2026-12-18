// Additional exact R67 internal entries. RowKernel shares Drawing's existing
// Try hook instead of stacking hooks or altering its RunRow ownership guard.
namespace StageCost {
using namespace BrushLabStageCost;
using Sample=void(*)(void*,uint32_t*,uint32_t*);
using RowFn=bool(*)(void*,int,int,int,Sample);
using BeforeFn=void(*)(void*,int,int,int);
using InitFn=bool(*)(void*,void*,const void*,const void*,const void*);
using ExitFn=void(*)(void*);
RowFn rowOriginal=nullptr;BeforeFn beforeOriginal=nullptr;InitFn initOriginal=nullptr;ExitFn exitOriginal=nullptr;
uintptr_t base=0;bool attempted=false;std::atomic<bool> installed{false};
bool bridgeMode=false;bool (*bridgeIsOwned)(uint32_t,const void*) noexcept = nullptr;
__declspec(noinline) bool BridgeHookRow(CspModDefaultStageRowFn next,void* c,int32_t first,int32_t last,int32_t y,CspModRowSampleFn sample){
    if(!Active()){
        if(BrushLabVramHost::Enabled()&&BrushLabVramHost::TryRow(c,first,last,y,sample))return true;
        return next(c,first,last,y,sample);
    }
    Frame frame{};Begin(frame,OwnedRow,int64_t(last)-first+1);bool result=false,returned=false;
    __try{
        if(BrushLabVramHost::Enabled()&&BrushLabVramHost::TryRow(c,first,last,y,sample))result=true;
        else result=next(c,first,last,y,sample);
        returned=true;
    }
    __finally{End(frame,returned,result);}
    return result;
}
__declspec(noinline) void BridgeHookBefore(CspModDefaultStageBeforeFn next,void* c,int32_t first,int32_t last,int32_t y){
    if(BrushLabVramHost::Enabled())BrushLabVramHost::OnBeforeRow(c,first,last,y);
    if(!Active()){next(c,first,last,y);return;}
    Frame frame{};Begin(frame,BeforeRow,int64_t(last)-first+1);bool returned=false;
    __try{next(c,first,last,y);returned=true;}
    __finally{End(frame,returned,true);}
}
__declspec(noinline) bool BridgeHookInit(CspModDefaultStageInitFn next,void* self,void* c,const void* texture,const void* alpha,const void* color){
    if(!Active())return next(self,c,texture,alpha,color);
    Frame frame{};Begin(frame,SourceInit);bool result=false,returned=false;
    __try{result=next(self,c,texture,alpha,color);returned=true;}
    __finally{End(frame,returned,result);}
    return result;
}
__declspec(noinline) void BridgeHookExit(CspModDefaultStageExitFn next,void* self){
    if(BrushLabVramHost::Enabled())BrushLabVramHost::OnRegionExit();
    if(!Active()){next(self);return;}
    Frame frame{};Begin(frame,RegionExit);bool returned=false;
    __try{next(self);returned=true;}
    __finally{End(frame,returned,true);}
}
__declspec(noinline) bool HookRow(void* c,int first,int last,int y,Sample sample){
    if(!Active())return rowOriginal(c,first,last,y,sample);
    Frame frame{};Begin(frame,OwnedRow,int64_t(last)-first+1);bool result=false,returned=false;
    __try{result=rowOriginal(c,first,last,y,sample);returned=true;}
    __finally{End(frame,returned,result);}
    return result;
}
__declspec(noinline) void HookBefore(void* c,int first,int last,int y){
    if(!Active()){beforeOriginal(c,first,last,y);return;}
    Frame frame{};Begin(frame,BeforeRow,int64_t(last)-first+1);bool returned=false;
    __try{beforeOriginal(c,first,last,y);returned=true;}
    __finally{End(frame,returned,true);}
}
__declspec(noinline) bool HookInit(void* self,void* c,const void* texture,const void* alpha,const void* color){
    if(!Active())return initOriginal(self,c,texture,alpha,color);
    Frame frame{};Begin(frame,SourceInit);bool result=false,returned=false;
    __try{result=initOriginal(self,c,texture,alpha,color);returned=true;}
    __finally{End(frame,returned,result);}
    return result;
}
__declspec(noinline) void HookExit(void* self){
    if(!Active()){exitOriginal(self);return;}
    Frame frame{};Begin(frame,RegionExit);bool returned=false;
    __try{exitOriginal(self);returned=true;}
    __finally{End(frame,returned,true);}
}
inline void* Detour(size_t index)noexcept {
    switch(index){case 0:return reinterpret_cast<void*>(HookRow);case 1:return reinterpret_cast<void*>(HookBefore);case 2:return reinterpret_cast<void*>(HookInit);default:return reinterpret_cast<void*>(HookExit);}
}
bool Owned()noexcept {
    if(bridgeMode){
        return installed.load()&&base&&bridgeIsOwned&&
            bridgeIsOwned(CSPMOD_BRUSH_SLOT_STAGE_ROW,reinterpret_cast<const void*>(&BridgeHookRow))&&
            bridgeIsOwned(CSPMOD_BRUSH_SLOT_STAGE_BEFORE,reinterpret_cast<const void*>(&BridgeHookBefore))&&
            bridgeIsOwned(CSPMOD_BRUSH_SLOT_STAGE_INIT,reinterpret_cast<const void*>(&BridgeHookInit))&&
            bridgeIsOwned(CSPMOD_BRUSH_SLOT_STAGE_EXIT,reinterpret_cast<const void*>(&BridgeHookExit));
    }
    if(!installed.load()||!base)return false;
    __try{for(size_t i=0;i<4;++i){const auto& g=BrushLabStageProfile::Guards[i];auto p=reinterpret_cast<const uint8_t*>(base+g.rva);
        if(memcmp(p+5,g.bytes+5,g.size-5)||p[0]!=0xe9)return false;
        int32_t delta;memcpy(&delta,p+1,4);auto relay=p+5+delta;
        constexpr uint8_t indirect[]={0xff,0x25,0,0,0,0};uintptr_t target=0;memcpy(&target,relay+6,8);
        if(memcmp(relay,indirect,6)||target!=reinterpret_cast<uintptr_t>(Detour(i)))return false;
    }return true;}__except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool InstallWithBridge(uintptr_t verifiedMain,const CspModBrushBridgeV1& bridge)noexcept {
    if(installed.load())return bridgeMode&&verifiedMain==base&&Owned();if(attempted)return false;attempted=true;
    if(!verifiedMain||!bridge.registerStageHooks||!bridge.isHookOwned)return false;
    CspModBrushStageHooksV1 hooks{};
    hooks.structSize=sizeof(hooks);hooks.reserved=0;
    hooks.onOwnedRow=&BridgeHookRow;hooks.onBeforeRow=&BridgeHookBefore;
    hooks.onSourceInit=&BridgeHookInit;hooks.onRegionExit=&BridgeHookExit;
    if(!bridge.registerStageHooks(&hooks))return false;
    base=verifiedMain;bridgeIsOwned=bridge.isHookOwned;bridgeMode=true;installed=true;return Owned();
}
bool Install(uintptr_t verifiedMain)noexcept {
    if(installed.load())return verifiedMain==base&&Owned();if(attempted)return false;attempted=true;
    if(!BrushLabStageProfile::Verify(verifiedMain))return false;base=verifiedMain;
    void** originals[]={reinterpret_cast<void**>(&rowOriginal),reinterpret_cast<void**>(&beforeOriginal),reinterpret_cast<void**>(&initOriginal),reinterpret_cast<void**>(&exitOriginal)};
    size_t created=0;bool queued=true;
    for(;created<4;++created)if(MH_CreateHook(reinterpret_cast<void*>(base+BrushLabStageProfile::Guards[created].rva),Detour(created),originals[created])!=MH_OK)break;
    if(created==4)for(size_t i=0;i<4;++i)if(MH_QueueEnableHook(reinterpret_cast<void*>(base+BrushLabStageProfile::Guards[i].rva))!=MH_OK){queued=false;break;}
    if(created!=4||!queued){for(size_t i=0;i<created;++i)MH_RemoveHook(reinterpret_cast<void*>(base+BrushLabStageProfile::Guards[i].rva));return false;}
    if(MH_ApplyQueued()!=MH_OK){
        // Apply may have enabled a prefix; disable only and NEVER free a live trampoline.
        for(size_t i=0;i<4;++i)MH_DisableHook(reinterpret_cast<void*>(base+BrushLabStageProfile::Guards[i].rva));
        return false;
    }
    installed=true;return Owned();
}
}
