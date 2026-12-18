#include "SdkAdapter.h"
#include "LayerDigestSdk.h"
#include "SdkMetadata.h"
#include "GuideScope.h"
#include "HostIdentity.h"
#include "Panel.h"
#include "PanelEntry.h"
#include "Lifecycle.h"
#include <new>
#if defined(BRUSHLAB_SDK_MOCK)
namespace BrushLabSdkTest { HWND Owner() noexcept; }
#endif

namespace { struct Instance {bool registered=true;}; }
// SDK enumeration is intentionally dormant. Runtime activation belongs to the
// explicit independent control panel, whose DLL is pinned while its callbacks exist.
extern "C" __declspec(dllexport) void TRIGLAV_PLUGIN_API TriglavPluginCall(TriglavPlugInInt* result,TriglavPlugInPtr* data,
    TriglavPlugInInt selector,TriglavPlugInServer* server,TriglavPlugInPtr){
    if(!result)return;*result=kTriglavPlugInCallResultFailed;if(!data)return;
    try{
        if(selector==kTriglavPlugInSelectorModuleInitialize){
            if(!server||*data)return;
            if(!BrushLabHost::Allowed()){
                // CSP/UDM treats any Failed (-1) return from ModuleInitialize as
                // "only the latest PAINT version can use this plug-in" and shows
                // a startup warning dialog. When scanned by a real Triglav host
                // without a verified channelA.brushLab profile (e.g. UDM 4.0.5),
                // return Success (0) with no module ID, no instance, and no DLL
                // pin so the host silently skips and unloads CSP_BrushLab.dll.
                if(BrushLabSdk::HasValidModuleInitializeServer(*server))
                    *result=kTriglavPlugInCallResultSuccess;
                return;
            }
            if(!BrushLabSdk::RegisterModule(*server)){BrushLabLifecycle::Record("module_initialize",false,*result);return;}
            auto instance=new(std::nothrow) Instance;
            if(!instance){BrushLabLifecycle::Record("module_initialize",false,*result);return;}
            *data=instance;*result=kTriglavPlugInCallResultSuccess;
            BrushLabPanelEntry::ModuleInitialized();
            BrushLabLifecycle::Record("module_initialize",true,*result);
        }else if(selector==kTriglavPlugInSelectorModuleTerminate){
            if(*data)BrushLabLifecycle::Record("module_terminate",true,kTriglavPlugInCallResultSuccess);
            if(*data)BrushLabPanelEntry::ModuleTerminated();
            delete static_cast<Instance*>(*data);*data=nullptr;*result=kTriglavPlugInCallResultSuccess;
        }else if(*data&&server){
            if(selector==kTriglavPlugInSelectorFilterInitialize){
                if(BrushLabSdk::RegisterFilter(*server))*result=kTriglavPlugInCallResultSuccess;
                BrushLabLifecycle::Record("filter_initialize",*result==kTriglavPlugInCallResultSuccess,*result);
            }else if(selector==kTriglavPlugInSelectorFilterTerminate){
                *result=kTriglavPlugInCallResultSuccess;
                BrushLabLifecycle::Record("filter_terminate",true,*result);
            }else if(selector==kTriglavPlugInSelectorFilterRun){
#if defined(BRUSHLAB_SDK_MOCK)
                HWND owner=BrushLabSdkTest::Owner();
#else
                HWND owner=GetForegroundWindow();
#endif
                DWORD pid=0;
                if(owner)owner=GetAncestor(owner,GA_ROOTOWNER);
                const DWORD thread=owner?GetWindowThreadProcessId(owner,&pid):0;
                const bool valid=owner&&pid==GetCurrentProcessId()&&thread==GetCurrentThreadId();
                const auto callbackTick=GetTickCount64();
                const bool checkLayer=valid&&BrushLabLayerDigest::Take(owner,callbackTick);
                BrushLabSdkMetadata::Snapshot metadata{};
                if(checkLayer){
                    metadata=BrushLabSdkMetadata::Begin(owner,callbackTick);
                    BrushLabLayerDigest::Result digest{};bool digestOk=false;
                    BrushLabLayerDigest::Capture(*server,&digest,&digestOk);
                    BrushLabSdkMetadata::Read(metadata,*server,digest,digestOk);
                }
                // Only this plugin's synchronous same-UI-thread invocation can
                // cancel its own empty filter operation. A successful SDK API
                // call alone is insufficient: its disposition must be Exit.
                const bool aborted=valid&&BrushLabSdk::AbortPixelTransaction(*server);
                // A display job may use this value only after the real filter read an empty raster layer.
                if(valid) BrushLabGuide::ObserveBlank(owner,metadata.requestOrdinal,callbackTick,
                    checkLayer && aborted && metadata.digestOk && metadata.visible==0 &&
                    metadata.canvasWidth.outcome.valid && metadata.canvasHeight.outcome.valid);
                if(checkLayer){metadata.abortConfirmed=aborted;BrushLabSdkMetadata::Publish(metadata);}
                if(checkLayer&&!aborted)wcscpy_s(BrushLabLayerDigest::request.status,L"校验无效，滤镜操作未确认退出。");
                BrushLabLifecycle::Record("filter_transaction_abort",aborted,*result);
                if(!aborted)return;
                const bool shown=BrushLabPanel::Show(owner);
                BrushLabLifecycle::Record("filter_run_panel",shown,*result);
                // Preserve R75's owner guard, modeless lifetime and Failed result.
                return;
            }
        }
    }catch(...){*result=kTriglavPlugInCallResultFailed;}
}
BOOL WINAPI DllMain(HINSTANCE,DWORD,LPVOID){return TRUE;}
