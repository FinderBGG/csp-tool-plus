#include "PanelEntry.h"
#include "Panel.h"
#include "Lifecycle.h"
#include "Runtime.h"
#include <atomic>
#include <cwchar>
#include <mutex>

namespace BrushLabPanelEntry {
namespace {
std::atomic<unsigned> instances{};
std::atomic<bool> residentReady{false};
std::atomic_flag opening=ATOMIC_FLAG_INIT;
std::mutex lifecycle;
constexpr wchar_t kMainWindowClass[]=L"742DEA58-ED6B-4402-BC11-20DFC6D08040";

bool BridgeAvailable() noexcept {
    return instances.load(std::memory_order_acquire)!=0 || residentReady.load(std::memory_order_acquire);
}

bool ValidateMainOwner(HWND owner,bool requireForeground) noexcept {
    if(!owner||!IsWindow(owner)||!IsWindowVisible(owner))return false;
    if(requireForeground&&!IsWindowEnabled(owner))return false;
    DWORD pid=0;const auto thread=GetWindowThreadProcessId(owner,&pid);
    wchar_t cls[96]{};
    if(pid!=GetCurrentProcessId()||thread!=GetCurrentThreadId()||
       GetAncestor(owner,GA_ROOT)!=owner||GetAncestor(owner,GA_ROOTOWNER)!=owner||
       !GetClassNameW(owner,cls,_countof(cls))||wcscmp(cls,kMainWindowClass)!=0)return false;
    if(requireForeground){
        const auto foreground=GetForegroundWindow();
        if(!foreground||GetAncestor(foreground,GA_ROOTOWNER)!=owner)return false;
    }
    return true;
}

void FillStateFromSnapshot(const BrushLabRuntime::Snapshot& s,BrushOptimizeSettingsV1& out) noexcept {
    out={};
    out.structSize=sizeof(BrushOptimizeSettingsV1);
    out.version=1;
    out.flags=0xffffu;
    out.catchup=(s.mouseBridgeEnabled||BrushLabPanel::HasPendingDeferredCatchup())?1u:0u;
    out.catchupShowPath=s.guideVisible?1u:0u;
    out.tipCursor=s.tipEnabled?1u:0u;
    out.ownedCpu=s.ownedCpuEnabled?1u:0u;
    out.drawingOpt=s.drawingOptimizationEnabled?1u:0u;
    out.regionTail=s.regionTailEnabled?1u:0u;
    out.hoverDedup=s.optimizationEnabled?1u:0u;
    out.pacing=s.pacingEnabled?1u:0u;
    out.dragOpt=s.dragOptimizationEnabled?1u:0u;
    out.previewQueue=s.previewQueueOptimizationEnabled?1u:0u;
    out.vramMipmap=s.vramMipmapMode;
    out.naturalMediaMode=static_cast<uint8_t>(s.naturalMediaMode&3u);
    out.runtimeStatus=1u;
    if(s.capturing||s.drawingCostActive)out.runtimeStatus|=2u;
    if(s.mouseBridgePendingStop)out.runtimeStatus|=4u;
    out.predictiveStroke=s.predictiveStrokeEnabled?1u:0u;
    out.gpuVram=s.vramHostEnabled?1u:0u;
}
}
void ModuleInitialized() noexcept {
    std::lock_guard<std::mutex> lock(lifecycle);
    // CSP scans PlugIn\PAINT\*.dll at startup by calling ModuleInitialize(0x101)
    // followed ~2ms later by ModuleTerminate(0x102) + FreeLibrary(). With
    // kHiddenModuleKind=0 (hidden from the Filter menu), CSP does not reload the
    // DLL for FilterInitialize(0x201). Pin this DLL on the first valid host
    // ModuleInitialize and keep Settings Bridge V1 armed for the host lifetime
    // (runtime hooks tear down cleanly on main-window WM_DESTROY).
#if !defined(BRUSHLAB_SDK_MOCK)
    if(!residentReady.load(std::memory_order_relaxed)){
        HMODULE pinnedSelf=nullptr;
        if(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
                              reinterpret_cast<LPCWSTR>(&ModuleInitialized),&pinnedSelf)){
            residentReady.store(true,std::memory_order_release);
        }
    }
#endif
    if(instances.fetch_add(1,std::memory_order_release)==0 || residentReady.load(std::memory_order_acquire))
        BrushLabRuntime::SetSharedGpuModuleAvailable(true);
}
void ModuleTerminated() noexcept {
    std::lock_guard<std::mutex> lock(lifecycle);
    if(instances.load(std::memory_order_relaxed) && instances.fetch_sub(1,std::memory_order_acq_rel)==1){
        if(!residentReady.load(std::memory_order_acquire))
            BrushLabRuntime::SetSharedGpuModuleAvailable(false);
    }
}
bool Open(HWND owner) noexcept {
    if(!BridgeAvailable()||!ValidateMainOwner(owner,true))return false;
    if(opening.test_and_set(std::memory_order_acquire))return false;
    bool result=false;
    try {if(BridgeAvailable())result=BrushLabPanel::Show(owner);}
    catch(...){result=false;}
    // There was no SDK FilterRun: retain the non-success SDK result sentinel.
    BrushLabLifecycle::Record("menu_open_panel",result,-1);
    opening.clear(std::memory_order_release);return result;
}
bool QueryOptimizationState(BrushOptimizeSettingsV1* outState) noexcept {
    if(!outState||outState->structSize!=sizeof(BrushOptimizeSettingsV1)||outState->version!=1)return false;
    if(!BridgeAvailable())return false;
    try{
        const auto s=BrushLabRuntime::Status();
        FillStateFromSnapshot(s,*outState);
        return true;
    }catch(...){return false;}
}
bool ApplyOptimizationSettings(HWND owner,const BrushOptimizeSettingsV1* desired) noexcept {
    if(!desired||desired->structSize!=sizeof(BrushOptimizeSettingsV1)||desired->version!=1)return false;
    const bool headlessPhaseA=(owner==nullptr)&&((desired->flags&0x4000u)!=0u)&&
        (desired->catchup==0u)&&(desired->tipCursor==0u);
    if(!BridgeAvailable()||(!headlessPhaseA&&!ValidateMainOwner(owner,false)))return false;
    if(opening.test_and_set(std::memory_order_acquire))return false;
    bool ok=false;
    try{
        if(BridgeAvailable()){
            const auto before=BrushLabRuntime::Status();
            if(before.capturing||before.drawingCostActive){
                opening.clear(std::memory_order_release);
                return false;
            }
            if(headlessPhaseA&&(before.mouseBridgeEnabled||before.tipEnabled||BrushLabPanel::HasPendingDeferredCatchup())){
                opening.clear(std::memory_order_release);
                return false;
            }
            const bool wantCatchup=desired->catchup!=0;
            const bool wantShowPath=desired->catchupShowPath!=0;
            const bool wantTip=desired->tipCursor!=0;
            const bool wantOwnedCpu=desired->ownedCpu!=0;
            const bool hasGpuVram=(desired->flags&0x8000u)!=0u;
            const bool wantGpuVram=hasGpuVram?(desired->gpuVram!=0):wantOwnedCpu;
            const bool wantDrawing=desired->drawingOpt!=0;
            const bool wantRegionTail=desired->regionTail!=0;
            const bool wantHoverDedup=desired->hoverDedup!=0;
            const bool wantPacing=desired->pacing!=0;
            const bool wantDragOpt=desired->dragOpt!=0;
            const bool wantPreview=desired->previewQueue!=0;
            const bool hasVramMipmap=(desired->flags&0x400u)!=0u;
            const uint8_t wantVramMipmapMode=(hasVramMipmap&&wantGpuVram)
                ? ((desired->vramMipmap>=2u)?2u:((desired->vramMipmap==1u)?1u:0u))
                : 0u;
            const bool hasNaturalMedia=(desired->flags&0x1000u)!=0u;
            const uint32_t wantNaturalMediaMode=(hasNaturalMedia&&wantGpuVram)
                ? static_cast<uint32_t>(desired->naturalMediaMode&3u)
                : 0u;
            const bool hasPredictive=(desired->flags&0x2000u)!=0u;
            const bool wantPredictive=(hasPredictive&&wantCatchup)?(desired->predictiveStroke!=0u):false;
            const bool anyEnabled=wantCatchup||wantTip||wantOwnedCpu||wantGpuVram||wantDrawing||wantRegionTail||
                                  wantHoverDedup||wantPacing||wantDragOpt||wantPreview;

            const bool hadPendingDeferred=BrushLabPanel::HasPendingDeferredCatchup();
            HWND anchor=nullptr;
            if(wantCatchup||wantTip||before.mouseBridgeEnabled||before.tipEnabled||hadPendingDeferred){
                anchor=BrushLabPanel::EnsureAnchor(owner);
                if(!anchor&&(wantCatchup||wantTip)){
                    opening.clear(std::memory_order_release);
                    return false;
                }
            }

            // Set guide visibility and predictive stroke mode before enabling catchup so
            // "不显示路径" never flashes a guide and StylusBridge picks up spike guard immediately.
            const bool prevGuide=before.guideVisible;
            if(wantShowPath!=prevGuide)BrushLabRuntime::SetGuideVisible(wantShowPath);

            bool chOwnedCpu=false,chGpuVram=false,chVramMipmap=false,chNaturalMedia=false,chPredictive=false,chRegionTail=false,chDrawing=false,chHover=false,chPacing=false,chDrag=false,chPreview=false,chTip=false,chCatchup=false,chDeferredCatchup=false;
            ok=true;
            if(ok&&wantOwnedCpu!=before.ownedCpuEnabled){ok=BrushLabRuntime::SetOwnedCpu(wantOwnedCpu);chOwnedCpu=ok;}
            if(ok&&wantGpuVram!=before.vramHostEnabled){ok=BrushLabRuntime::SetVramHost(wantGpuVram);chGpuVram=ok;}
            if(ok&&hasVramMipmap){
                const uint8_t curMipmap=BrushLabRuntime::Status().vramMipmapMode;
                if(wantVramMipmapMode!=curMipmap){ok=BrushLabRuntime::SetVramMipmapMode(wantVramMipmapMode);chVramMipmap=ok;}
            }
            if(ok&&hasNaturalMedia){
                const uint32_t curNaturalMedia=BrushLabRuntime::Status().naturalMediaMode;
                if(wantNaturalMediaMode!=curNaturalMedia){ok=BrushLabRuntime::SetNaturalMediaMode(wantNaturalMediaMode);chNaturalMedia=ok;}
            }
            if(ok&&hasPredictive){
                const bool curPredictive=BrushLabRuntime::Status().predictiveStrokeEnabled;
                if(wantPredictive!=curPredictive){ok=BrushLabRuntime::SetPredictiveStrokeEnabled(wantPredictive);chPredictive=ok;}
            }
            if(ok&&wantRegionTail!=before.regionTailEnabled){ok=BrushLabRuntime::SetRegionTail(wantRegionTail);chRegionTail=ok;}
            if(ok&&wantDrawing!=before.drawingOptimizationEnabled){ok=BrushLabRuntime::SetDrawingOptimization(wantDrawing);chDrawing=ok;}
            if(ok&&wantHoverDedup!=before.optimizationEnabled){ok=BrushLabRuntime::SetOptimization(wantHoverDedup);chHover=ok;}
            if(ok&&wantPacing!=before.pacingEnabled){ok=BrushLabRuntime::SetPacing(wantPacing);chPacing=ok;}
            if(ok&&wantDragOpt!=before.dragOptimizationEnabled){ok=BrushLabRuntime::SetDragOptimization(wantDragOpt);chDrag=ok;}
            if(ok&&wantPreview!=before.previewQueueOptimizationEnabled){ok=BrushLabRuntime::SetPreviewQueueOptimization(wantPreview);chPreview=ok;}
            if(ok&&wantTip!=before.tipEnabled){ok=BrushLabRuntime::SetTipCursor(wantTip,anchor);chTip=ok;}
            if(ok){
                if(wantCatchup&&!before.mouseBridgeEnabled){
                    if(!hadPendingDeferred){
                        if(BrushLabRuntime::IsMouseBridgeInsideCallback()){
                            // Tool Settings (0xbe0001) runs inside CSP's HookEvent (BridgeHook),
                            // where coreCallbackDepth > 0 blocks synchronous MouseBridge::SetEnabled(true).
                            // Pre-validate everything synchronously and finish activation on the next
                            // top-level message pump (~1ms later, after BridgeHook unwinds).
                            ok=BrushLabRuntime::PrepareMouseBridgeForDeferredEnable(anchor)&&
                               BrushLabPanel::ScheduleDeferredCatchup(anchor,true);
                            chDeferredCatchup=ok;
                            if(ok)BrushLabRuntime::ReportDeferredMouseBridge(L"scheduled_in_callback",1u);
                        }else{
                            // Wait briefly (<=500ms) if a prior session is finishing its save/worker exit.
                            for(int retry=0;retry<50;++retry){
                                const auto cur=BrushLabRuntime::Status();
                                const bool workerBusy=(cur.inputPhase==4u&&cur.inputSession!=0&&
                                                       !BrushLabRuntime::SavedWorkerReturned(cur.inputSession,anchor));
                                if(!cur.mouseBridgeSavePending&&cur.inputPhase!=3u&&!workerBusy)break;
                                Sleep(10);
                            }
                            ok=BrushLabRuntime::SetMouseBridge(true,anchor);
                            chCatchup=ok;
                        }
                    }
                }else if(!wantCatchup&&(before.mouseBridgeEnabled||hadPendingDeferred)){
                    BrushLabPanel::CancelDeferredCatchup();
                    if(before.mouseBridgeEnabled){
                        ok=BrushLabRuntime::SetMouseBridge(false,anchor);
                        chCatchup=ok;
                        if(ok&&anchor&&BrushLabRuntime::IsMouseBridgeInsideCallback()){
                            BrushLabPanel::ScheduleDeferredCatchup(anchor,false);
                        }
                    }
                }
            }
            if(!ok){
                BrushLabRuntime::ReportDeferredMouseBridge(L"apply_rollback",wantCatchup?1u:0u);
                if(chDeferredCatchup)BrushLabPanel::CancelDeferredCatchup();
                if(chCatchup)BrushLabRuntime::SetMouseBridge(before.mouseBridgeEnabled,anchor);
                if(!wantCatchup&&hadPendingDeferred&&!before.mouseBridgeEnabled&&anchor){
                    BrushLabPanel::ScheduleDeferredCatchup(anchor,true);
                }
                if(chTip)BrushLabRuntime::SetTipCursor(before.tipEnabled,anchor);
                if(chPreview)BrushLabRuntime::SetPreviewQueueOptimization(before.previewQueueOptimizationEnabled);
                if(chDrag)BrushLabRuntime::SetDragOptimization(before.dragOptimizationEnabled);
                if(chPacing)BrushLabRuntime::SetPacing(before.pacingEnabled);
                if(chHover)BrushLabRuntime::SetOptimization(before.optimizationEnabled);
                if(chDrawing)BrushLabRuntime::SetDrawingOptimization(before.drawingOptimizationEnabled);
                if(chRegionTail)BrushLabRuntime::SetRegionTail(before.regionTailEnabled);
                if(chPredictive)BrushLabRuntime::SetPredictiveStrokeEnabled(before.predictiveStrokeEnabled);
                if(chNaturalMedia)BrushLabRuntime::SetNaturalMediaMode(before.naturalMediaMode);
                if(chVramMipmap)BrushLabRuntime::SetVramMipmapMode(before.vramMipmapMode);
                if(chGpuVram)BrushLabRuntime::SetVramHost(before.vramHostEnabled);
                if(chOwnedCpu)BrushLabRuntime::SetOwnedCpu(before.ownedCpuEnabled);
                if(wantShowPath!=prevGuide)BrushLabRuntime::SetGuideVisible(prevGuide);
            }else{
                BrushLabPanel::SetSettingsManaged(anyEnabled);
                BrushLabPanel::RefreshIfOpen();
            }
        }
    }catch(...){ok=false;}
    opening.clear(std::memory_order_release);
    return ok;
}
}
extern "C" __declspec(dllexport) BOOL WINAPI CSPBrushLab_OpenPanelV1(HWND owner) noexcept {
    const auto saved=GetLastError();const bool opened=BrushLabPanelEntry::Open(owner);
    SetLastError(saved);return opened?TRUE:FALSE;
}
extern "C" __declspec(dllexport) BOOL WINAPI CSPBrushLab_QueryOptimizationStateV1(BrushOptimizeSettingsV1* outState) noexcept {
    const auto saved=GetLastError();const bool ok=BrushLabPanelEntry::QueryOptimizationState(outState);
    SetLastError(saved);return ok?TRUE:FALSE;
}
extern "C" __declspec(dllexport) BOOL WINAPI CSPBrushLab_ApplyOptimizationSettingsV1(HWND owner, const BrushOptimizeSettingsV1* desired) noexcept {
    const auto saved=GetLastError();const bool ok=BrushLabPanelEntry::ApplyOptimizationSettings(owner,desired);
    SetLastError(saved);return ok?TRUE:FALSE;
}
