#include "DocumentWindow.h"
#include <cstdlib>
#include "Panel.h"
#include "Runtime.h"
#include <cassert>
#include <cstdio>
#include <cwchar>
#include <initializer_list>
namespace {
BrushLabRuntime::Snapshot snapshot;unsigned enables=0,disables=0,starts=0,stops=0,optimizationSets=0,pacingSets=0,dragSets=0,allDisables=0,compareStarts=0,dragCompareStarts=0,previewSets=0,previewCompareStarts=0;bool failEnable=false,failOptimization=false,failPacing=false,failDrag=false,failPreview=false;
unsigned ownedSaves=0;
unsigned inkRequests=0;
bool rejectInkRequest=false;
unsigned freshAttempts=0;
bool validReleaseScope=true;
bool noticeWorkerReturned=true;
unsigned drawingCostStarts=0;
#ifdef BRUSHLAB_DOCUMENT_REGISTRY_EXPERIMENT
unsigned documentInspections=0;
bool documentReady=true;
#endif
HWND FindOwnPanel(){
    HWND result=nullptr;
    EnumThreadWindows(GetCurrentThreadId(),[](HWND window,LPARAM parameter)->BOOL{
        wchar_t type[128]{};GetClassNameW(window,type,_countof(type));
        if(!std::wcscmp(type,L"CSP.BrushLab.95cdfbff.Control")){
            DWORD owner=0;assert(GetWindowThreadProcessId(window,&owner)==GetCurrentThreadId()&&owner==GetCurrentProcessId());
            *reinterpret_cast<HWND*>(parameter)=window;return FALSE;
        }return TRUE;
    },reinterpret_cast<LPARAM>(&result));
    return result;
}
}
namespace BrushLabRuntime {
bool CanInspectDocuments(void*) noexcept {
#ifdef BRUSHLAB_DOCUMENT_REGISTRY_EXPERIMENT
    return documentReady;
#else
    return false;
#endif
}
bool InspectDocuments(void*) noexcept {
#ifdef BRUSHLAB_DOCUMENT_REGISTRY_EXPERIMENT
    ++documentInspections;assert(documentReady);
    wcscpy_s(snapshot.message,L"文档映射诊断已保存；所有持有引用已释放。");return true;
#else
    return false;
#endif
}
bool SetTipCursor(bool on,void*) noexcept {if(on&&failEnable)return false;snapshot.tipEnabled=on;return true;}
bool SetMouseBridge(bool on,void*) noexcept {
    if(on&&snapshot.mouseBridgeEnabled)return true;
    if(on&&(failEnable||snapshot.capturing||snapshot.drawingCostActive||snapshot.canvasArchiveActive||(snapshot.inputPhase>=1&&snapshot.inputPhase<=3)))return false;
    if(!on)snapshot.canvasArchiveActive=false;
    if(!on&&snapshot.mouseBridgeBound){snapshot.mouseBridgePendingStop=true;return true;}
    snapshot.mouseBridgeEnabled=on;snapshot.mouseBridgePendingStop=false;
    if(on){++snapshot.inputSession;snapshot.inputContinuous=true;snapshot.inputPhase=2;snapshot.mouseBridgeFailed=false;snapshot.mouseBridgeReason=0;snapshot.mouseBridgeStopReason[0]=0;snapshot.inputError=0;snapshot.inputEvidenceTruncated=false;snapshot.inputDiagnosticTruncated=false;}
    else if(snapshot.inputContinuous)snapshot.inputPhase=3;
    return true;
}
bool StartDrawingCost() noexcept {++drawingCostStarts;snapshot.drawingCostActive=true;snapshot.drawingCostSeconds=15;return true;}
bool SavedWorkerReturned(unsigned long long session,void* panel) noexcept {
    return noticeWorkerReturned&&session==snapshot.inputSession&&panel==FindOwnPanel();
}
bool StartNextMouseSession(unsigned long long old,void* panel) noexcept {
    ++freshAttempts;
    assert(old&&old==snapshot.inputSession&&snapshot.inputPhase==4&&snapshot.currentStopKnown);
    return validReleaseScope&&SetMouseBridge(true,panel);
}
void ReportNextMouseSession(unsigned long long,const wchar_t*,unsigned) noexcept {}
bool SetOwnedCpu(bool on) noexcept {if(on&&failEnable)return false;snapshot.ownedCpuEnabled=on;return true;}
bool SetVramHost(bool on) noexcept {if(on&&failEnable)return false;snapshot.vramHostEnabled=on;return true;}
bool SaveOwnedCpu() noexcept {++ownedSaves;return true;}
bool RequestInkSample() noexcept {
    ++inkRequests;
    if (!snapshot.ownedCpuEnabled || !snapshot.inkSampleCanArm || rejectInkRequest) return false;
    snapshot.inkSampleCanArm=false;
    wcscpy_s(snapshot.inkSampleStatus,L"等待有墨小批");
    return true;
}
bool SetDrawingOptimization(bool on) noexcept {if(on&&failEnable)return false;snapshot.drawingOptimizationEnabled=on;return true;}
bool SetCostObservation(bool on) noexcept {snapshot.costObservationEnabled=on;return true;}
bool Enable() noexcept {++enables;if(failEnable)return false;snapshot.enabled=true;return true;}
void Disable() noexcept {++disables;snapshot.enabled=false;snapshot.capturing=false;}
bool SetOptimization(bool enable) noexcept {++optimizationSets;if(enable&&failOptimization)return false;snapshot.optimizationEnabled=enable;return true;}
bool SetPacing(bool enable) noexcept {++pacingSets;if(enable&&failPacing)return false;snapshot.pacingEnabled=enable;return true;}
bool SetDragOptimization(bool enable) noexcept {++dragSets;if(enable&&failDrag)return false;snapshot.dragOptimizationEnabled=enable;return true;}
bool SetPreviewQueueOptimization(bool enable) noexcept {++previewSets;if(enable&&failPreview)return false;snapshot.previewQueueOptimizationEnabled=enable;return true;}
bool StartInputTrace(void*) noexcept {if(snapshot.mouseBridgeEnabled)return false;snapshot.inputContinuous=false;snapshot.inputPhase=2;snapshot.inputSeconds=15;return true;}
void StopInputTrace() noexcept {if(!snapshot.mouseBridgeEnabled)snapshot.inputPhase=3;}
void DisableAll() noexcept {BrushLabDocumentWindow::Cancel();snapshot.mouseBridgeEnabled=false;snapshot.mouseBridgeBound=false;snapshot.mouseBridgePendingStop=false;snapshot.inputContinuous=false;snapshot.tipEnabled=false;snapshot.inputPhase=0;++allDisables;snapshot.drawingCostActive=false;snapshot.ownedCpuEnabled=false;snapshot.vramHostEnabled=false;snapshot.drawingOptimizationEnabled=false;snapshot.enabled=false;snapshot.optimizationEnabled=false;snapshot.pacingEnabled=false;snapshot.dragOptimizationEnabled=false;snapshot.previewQueueOptimizationEnabled=false;snapshot.capturing=false;}
bool StartCapture(bool compare,bool dragCompare,bool previewCompare) noexcept {++starts;if(compare){++compareStarts;if(dragCompare)++dragCompareStarts;if(previewCompare)++previewCompareStarts;}if(!snapshot.enabled&&!snapshot.optimizationEnabled&&!snapshot.pacingEnabled&&!snapshot.dragOptimizationEnabled&&!snapshot.previewQueueOptimizationEnabled&&!snapshot.drawingOptimizationEnabled)return false;snapshot.capturing=true;return true;}
void StopCapture() noexcept {++stops;snapshot.capturing=false;}
Snapshot Status() noexcept {return snapshot;}
}
static void ExercisePanel(){
    snapshot={};
    enables=disables=starts=stops=optimizationSets=pacingSets=dragSets=allDisables=0;
    compareStarts=dragCompareStarts=previewSets=previewCompareStarts=ownedSaves=drawingCostStarts=freshAttempts=0;
    failEnable=failOptimization=failPacing=failDrag=failPreview=false;
    noticeWorkerReturned=validReleaseScope=true;
    assert(BrushLabPanel::Show(nullptr,false));BrushLabPanel::Close();allDisables=0;
    for(int pass=0;pass<4;++pass){
        assert(BrushLabPanel::Show(nullptr,false));
        HWND w=FindOwnPanel();assert(w&&!IsWindowVisible(w));
        wchar_t label[1700]{};GetDlgItemTextW(w,101,label,_countof(label));assert(!std::wcscmp(label,L"启用悬停/重绘分层观测"));
        GetDlgItemTextW(w,105,label,_countof(label));assert(std::wcsstr(label,L"45秒")&&std::wcsstr(label,L"自动停止")&&std::wcsstr(label,L"勿提前关闭"));
        assert(!IsWindowEnabled(GetDlgItem(w,102))&&!IsWindowEnabled(GetDlgItem(w,107))&&!IsWindowEnabled(GetDlgItem(w,110))&&!IsWindowEnabled(GetDlgItem(w,103)));
        assert(SendDlgItemMessageW(w,101,BM_GETCHECK,0,0)==BST_UNCHECKED);
        assert(SendDlgItemMessageW(w,106,BM_GETCHECK,0,0)==BST_UNCHECKED&&!snapshot.optimizationEnabled);
        assert(SendDlgItemMessageW(w,108,BM_GETCHECK,0,0)==BST_UNCHECKED&&!snapshot.pacingEnabled);
        assert(SendDlgItemMessageW(w,109,BM_GETCHECK,0,0)==BST_UNCHECKED&&!snapshot.dragOptimizationEnabled);
        failEnable=true;SendDlgItemMessageW(w,101,BM_SETCHECK,BST_CHECKED,0);SendMessageW(w,WM_COMMAND,MAKEWPARAM(101,BN_CLICKED),0);
        assert(!snapshot.enabled&&SendDlgItemMessageW(w,101,BM_GETCHECK,0,0)==BST_UNCHECKED);
        failEnable=false;SendDlgItemMessageW(w,101,BM_SETCHECK,BST_CHECKED,0);SendMessageW(w,WM_COMMAND,MAKEWPARAM(101,BN_CLICKED),0);
        assert(snapshot.enabled&&IsWindowEnabled(GetDlgItem(w,102)));
        SendMessageW(w,WM_COMMAND,MAKEWPARAM(102,BN_CLICKED),0);assert(snapshot.capturing&&!IsWindowEnabled(GetDlgItem(w,102))&&!IsWindowEnabled(GetDlgItem(w,107))&&IsWindowEnabled(GetDlgItem(w,103)));
        GetDlgItemTextW(w,104,label,_countof(label));assert(std::wcsstr(label,L"请等待自动停止，勿提前关闭"));
        SendMessageW(w,WM_COMMAND,MAKEWPARAM(103,BN_CLICKED),0);assert(!snapshot.capturing);
        SendMessageW(w,WM_COMMAND,MAKEWPARAM(102,BN_CLICKED),0);assert(snapshot.capturing);
        BrushLabPanel::Close();assert(!IsWindow(w)&&!snapshot.enabled&&!snapshot.capturing);
    }
    assert(enables==8&&starts==8&&stops==4&&allDisables==4&&disables==0);
    // Host owner destruction bypasses WM_CLOSE. Runtime still must be stopped.
    HWND owner=CreateWindowExW(0,L"STATIC",L"Private hidden test owner",WS_OVERLAPPED,0,0,10,10,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    assert(owner&&!IsWindowVisible(owner)&&BrushLabPanel::Show(owner,false));
    HWND owned=FindOwnPanel();assert(owned&&GetWindow(owned,GW_OWNER)==owner);
    SendDlgItemMessageW(owned,101,BM_SETCHECK,BST_CHECKED,0);SendMessageW(owned,WM_COMMAND,MAKEWPARAM(101,BN_CLICKED),0);
    SendMessageW(owned,WM_COMMAND,MAKEWPARAM(102,BN_CLICKED),0);assert(snapshot.enabled&&snapshot.capturing);
    SendDlgItemMessageW(owned,106,BM_SETCHECK,BST_CHECKED,0);SendMessageW(owned,WM_COMMAND,MAKEWPARAM(106,BN_CLICKED),0);assert(snapshot.optimizationEnabled);
    SendDlgItemMessageW(owned,108,BM_SETCHECK,BST_CHECKED,0);SendMessageW(owned,WM_COMMAND,MAKEWPARAM(108,BN_CLICKED),0);assert(snapshot.pacingEnabled);
    assert(DestroyWindow(owner));assert(!IsWindow(owned)&&!snapshot.enabled&&!snapshot.optimizationEnabled&&!snapshot.pacingEnabled&&!snapshot.capturing&&allDisables==5);
    assert(BrushLabPanel::Show(nullptr,false));BrushLabPanel::Close();assert(allDisables==6);
    // A worker's natural completion refreshes the controls without a stop click.
    assert(BrushLabPanel::Show(nullptr,false));HWND completedPanel=FindOwnPanel();
    SendDlgItemMessageW(completedPanel,101,BM_SETCHECK,BST_CHECKED,0);SendMessageW(completedPanel,WM_COMMAND,MAKEWPARAM(101,BN_CLICKED),0);
    SendMessageW(completedPanel,WM_COMMAND,MAKEWPARAM(102,BN_CLICKED),0);assert(snapshot.capturing);
    const auto previousStops=stops;snapshot.capturing=false;snapshot.completedCaptures=1;SendMessageW(completedPanel,WM_TIMER,1,0);
    assert(IsWindowEnabled(GetDlgItem(completedPanel,102))&&!IsWindowEnabled(GetDlgItem(completedPanel,103))&&stops==previousStops);
    wchar_t completeText[1700]{};GetDlgItemTextW(completedPanel,104,completeText,_countof(completeText));assert(std::wcsstr(completeText,L"已保存记录：1"));
    BrushLabPanel::Close();assert(allDisables==7);
    {
        assert(BrushLabPanel::Show(nullptr,false));HWND w=FindOwnPanel();
        wchar_t text[2000]{};GetDlgItemTextW(w,106,text,_countof(text));assert(!std::wcscmp(text,L"合并悬停重绘请求（实验）"));
        GetDlgItemTextW(w,107,text,_countof(text));assert(!std::wcscmp(text,L"45秒节拍对比"));
        GetDlgItemTextW(w,105,text,_countof(text));assert(std::wcsstr(text,L"持续接入目前仅支持普通鼠标")&&std::wcsstr(text,L"无需勾选观测")&&std::wcsstr(text,L"前20秒关，后20秒开，最后5秒恢复"));
        const auto oldEnables=enables,oldDisables=disables;
        failOptimization=true;SendDlgItemMessageW(w,106,BM_SETCHECK,BST_CHECKED,0);SendMessageW(w,WM_COMMAND,MAKEWPARAM(106,BN_CLICKED),0);
        assert(!snapshot.optimizationEnabled&&SendDlgItemMessageW(w,106,BM_GETCHECK,0,0)==BST_UNCHECKED&&!IsWindowEnabled(GetDlgItem(w,102)));
        failOptimization=false;SendDlgItemMessageW(w,106,BM_SETCHECK,BST_CHECKED,0);SendMessageW(w,WM_COMMAND,MAKEWPARAM(106,BN_CLICKED),0);
        assert(snapshot.optimizationEnabled&&!snapshot.enabled&&enables==oldEnables&&disables==oldDisables&&IsWindowEnabled(GetDlgItem(w,102)));
        SendMessageW(w,WM_COMMAND,MAKEWPARAM(107,BN_CLICKED),0);assert(snapshot.capturing&&!snapshot.enabled&&snapshot.optimizationEnabled&&compareStarts==1);
        assert(!IsWindowEnabled(GetDlgItem(w,102))&&!IsWindowEnabled(GetDlgItem(w,107))&&IsWindowEnabled(GetDlgItem(w,101))&&IsWindowEnabled(GetDlgItem(w,106))&&IsWindowEnabled(GetDlgItem(w,108)));
        SendMessageW(w,WM_COMMAND,MAKEWPARAM(103,BN_CLICKED),0);assert(!snapshot.capturing&&snapshot.optimizationEnabled);
        SendDlgItemMessageW(w,101,BM_SETCHECK,BST_CHECKED,0);SendMessageW(w,WM_COMMAND,MAKEWPARAM(101,BN_CLICKED),0);assert(snapshot.enabled&&snapshot.optimizationEnabled);
        SendDlgItemMessageW(w,101,BM_SETCHECK,BST_UNCHECKED,0);SendMessageW(w,WM_COMMAND,MAKEWPARAM(101,BN_CLICKED),0);
        assert(!snapshot.enabled&&snapshot.optimizationEnabled&&IsWindowEnabled(GetDlgItem(w,102))&&disables==oldDisables+1);
        snapshot.attemptedInvalidations=100;snapshot.forwardedInvalidations=37;snapshot.suppressedInvalidations=63;SendMessageW(w,WM_TIMER,1,0);
        GetDlgItemTextW(w,104,text,_countof(text));assert(std::wcsstr(text,L"63 / 100（转交 37）")&&std::wcsstr(text,L"悬停去重：开；展示节拍：关")&&std::wcsstr(text,L"观测：关"));
        SendDlgItemMessageW(w,106,BM_SETCHECK,BST_UNCHECKED,0);SendMessageW(w,WM_COMMAND,MAKEWPARAM(106,BN_CLICKED),0);assert(!snapshot.optimizationEnabled&&!snapshot.enabled&&!IsWindowEnabled(GetDlgItem(w,102)));
        SendDlgItemMessageW(w,101,BM_SETCHECK,BST_CHECKED,0);SendMessageW(w,WM_COMMAND,MAKEWPARAM(101,BN_CLICKED),0);assert(snapshot.enabled&&!snapshot.optimizationEnabled);
        SendDlgItemMessageW(w,106,BM_SETCHECK,BST_CHECKED,0);SendMessageW(w,WM_COMMAND,MAKEWPARAM(106,BN_CLICKED),0);assert(snapshot.enabled&&snapshot.optimizationEnabled);
        BrushLabPanel::Close();assert(!snapshot.enabled&&!snapshot.optimizationEnabled&&!snapshot.capturing&&allDisables==8);
    }
    {
        assert(BrushLabPanel::Show(nullptr,false));HWND w=FindOwnPanel();
        auto click=[&](int id,bool checked){SendDlgItemMessageW(w,id,BM_SETCHECK,checked?BST_CHECKED:BST_UNCHECKED,0);SendMessageW(w,WM_COMMAND,MAKEWPARAM(id,BN_CLICKED),0);};
        wchar_t text[2400]{};GetDlgItemTextW(w,108,text,_countof(text));assert(!std::wcscmp(text,L"8 ms 展示节拍（实验）"));
        GetDlgItemTextW(w,105,text,_countof(text));assert(std::wcsstr(text,L"目标8 ms")&&std::wcsstr(text,L"至少约10 ms")&&std::wcsstr(text,L"两段保持同样活动")&&std::wcsstr(text,L"只切换对应功能")&&std::wcsstr(text,L"CPU自动记录"));
        assert(!snapshot.enabled&&!snapshot.optimizationEnabled&&!snapshot.pacingEnabled);
        const auto oldEnables=enables,oldOptimizations=optimizationSets,oldStarts=starts,oldCompareStarts=compareStarts;
        failPacing=true;click(108,true);assert(!snapshot.pacingEnabled&&SendDlgItemMessageW(w,108,BM_GETCHECK,0,0)==BST_UNCHECKED&&!IsWindowEnabled(GetDlgItem(w,102)));
        failPacing=false;click(108,true);assert(snapshot.pacingEnabled&&!snapshot.enabled&&!snapshot.optimizationEnabled&&enables==oldEnables&&optimizationSets==oldOptimizations);
        SendMessageW(w,WM_COMMAND,MAKEWPARAM(102,BN_CLICKED),0);assert(snapshot.capturing&&starts==oldStarts+1&&compareStarts==oldCompareStarts);
        SendMessageW(w,WM_COMMAND,MAKEWPARAM(103,BN_CLICKED),0);assert(!snapshot.capturing&&snapshot.pacingEnabled);
        click(101,true);click(101,false);assert(!snapshot.enabled&&snapshot.pacingEnabled&&IsWindowEnabled(GetDlgItem(w,102)));
        click(106,true);SendMessageW(w,WM_COMMAND,MAKEWPARAM(107,BN_CLICKED),0);
        assert(snapshot.capturing&&snapshot.optimizationEnabled&&compareStarts==oldCompareStarts+1);
        assert(!IsWindowEnabled(GetDlgItem(w,102))&&!IsWindowEnabled(GetDlgItem(w,107))&&IsWindowEnabled(GetDlgItem(w,108)));
        for(const auto* phase:{L"展示节拍对比：关闭阶段",L"展示节拍对比：开启阶段",L"展示节拍对比：恢复阶段"}){
            wcscpy_s(snapshot.message,phase);SendMessageW(w,WM_TIMER,1,0);GetDlgItemTextW(w,104,text,_countof(text));
            assert(std::wcsstr(text,L"当前阶段 / 状态：")&&std::wcsstr(text,phase));
        }
        snapshot.deferredInvalidations=29;snapshot.flushedInvalidationCalls=7;snapshot.pendingInvalidations=3;snapshot.maxPendingAgeMicroseconds=10493;
        SendMessageW(w,WM_TIMER,1,0);GetDlgItemTextW(w,104,text,_countof(text));
        assert(std::wcsstr(text,L"累计延后 29；提交调用 7；待提交 3")&&std::wcsstr(text,L"最长等待：10493 微秒"));
        click(108,false);assert(!snapshot.pacingEnabled&&snapshot.optimizationEnabled);
        click(108,true);BrushLabPanel::Close();assert(!snapshot.enabled&&!snapshot.optimizationEnabled&&!snapshot.pacingEnabled&&!snapshot.capturing&&allDisables==9);
    }
    {
        assert(BrushLabPanel::Show(nullptr,false));HWND w=FindOwnPanel();
        auto click=[&](int id,bool checked){SendDlgItemMessageW(w,id,BM_SETCHECK,checked?BST_CHECKED:BST_UNCHECKED,0);SendMessageW(w,WM_COMMAND,MAKEWPARAM(id,BN_CLICKED),0);};
        wchar_t text[2800]{};GetDlgItemTextW(w,109,text,_countof(text));assert(std::wcsstr(text,L"组合拖动精确去重")&&std::wcsstr(text,L"Ctrl+Alt+左键"));
        GetDlgItemTextW(w,110,text,_countof(text));assert(!std::wcscmp(text,L"45秒组合拖动对比"));
        const auto oldEnables=enables,oldPacing=pacingSets,oldHover=optimizationSets,oldDrag=dragSets,oldCompares=dragCompareStarts;
        failDrag=true;click(109,true);assert(!snapshot.dragOptimizationEnabled&&SendDlgItemMessageW(w,109,BM_GETCHECK,0,0)==BST_UNCHECKED&&!IsWindowEnabled(GetDlgItem(w,110)));
        failDrag=false;click(109,true);assert(snapshot.dragOptimizationEnabled&&!snapshot.enabled&&!snapshot.optimizationEnabled&&!snapshot.pacingEnabled&&dragSets==oldDrag+2&&enables==oldEnables&&pacingSets==oldPacing&&optimizationSets==oldHover);
        SendMessageW(w,WM_COMMAND,MAKEWPARAM(110,BN_CLICKED),0);assert(snapshot.capturing&&dragCompareStarts==oldCompares+1);
        assert(!IsWindowEnabled(GetDlgItem(w,102))&&!IsWindowEnabled(GetDlgItem(w,107))&&!IsWindowEnabled(GetDlgItem(w,110))&&IsWindowEnabled(GetDlgItem(w,109)));
        snapshot.dragEligibleInvalidations=100;snapshot.dragEqualInvalidations=62;snapshot.dragSuppressedInvalidations=60;snapshot.dragForwardedInvalidations=40;
        for(const auto* phase:{L"组合拖动去重：关闭阶段",L"组合拖动去重：开启阶段",L"组合拖动去重：恢复阶段"}){wcscpy_s(snapshot.message,phase);SendMessageW(w,WM_TIMER,1,0);GetDlgItemTextW(w,104,text,_countof(text));assert(std::wcsstr(text,phase)&&std::wcsstr(text,L"组合拖动候选 100；相同 62；省略 60；转交 40"));}
        SendMessageW(w,WM_COMMAND,MAKEWPARAM(103,BN_CLICKED),0);assert(!snapshot.capturing&&snapshot.dragOptimizationEnabled);
        click(109,false);assert(!snapshot.dragOptimizationEnabled&&!IsWindowEnabled(GetDlgItem(w,102)));
        click(109,true);SendMessageW(w,WM_COMMAND,MAKEWPARAM(102,BN_CLICKED),0);assert(snapshot.capturing&&dragCompareStarts==oldCompares+1);
        BrushLabPanel::Close();assert(!snapshot.dragOptimizationEnabled&&!snapshot.enabled&&!snapshot.optimizationEnabled&&!snapshot.pacingEnabled&&!snapshot.capturing);
    }
    {
        assert(BrushLabPanel::Show(nullptr,false));HWND w=FindOwnPanel();
        auto click=[&](int id,bool checked){SendDlgItemMessageW(w,id,BM_SETCHECK,checked?BST_CHECKED:BST_UNCHECKED,0);SendMessageW(w,WM_COMMAND,MAKEWPARAM(id,BN_CLICKED),0);};
        wchar_t text[2800]{};GetDlgItemTextW(w,111,text,_countof(text));assert(std::wcsstr(text,L"同一消息内合并预览队列启动"));
        assert(!snapshot.previewQueueOptimizationEnabled&&SendDlgItemMessageW(w,111,BM_GETCHECK,0,0)==BST_UNCHECKED&&!IsWindowEnabled(GetDlgItem(w,112)));
        const auto previousEnables=enables,previousPacing=pacingSets,previousDrag=dragSets,previousStarts=previewCompareStarts;
        failPreview=true;click(111,true);assert(!snapshot.previewQueueOptimizationEnabled&&SendDlgItemMessageW(w,111,BM_GETCHECK,0,0)==BST_UNCHECKED);
        failPreview=false;click(111,true);assert(snapshot.previewQueueOptimizationEnabled&&!snapshot.enabled&&enables==previousEnables&&pacingSets==previousPacing&&dragSets==previousDrag);
        SendMessageW(w,WM_COMMAND,MAKEWPARAM(112,BN_CLICKED),0);assert(snapshot.capturing&&previewCompareStarts==previousStarts+1);
        for(int id:{102,107,110,112})assert(!IsWindowEnabled(GetDlgItem(w,id)));
        snapshot.previewEnqueues=31;snapshot.previewNativeStarts=9;snapshot.previewCancels=17;snapshot.previewDeferredStarts=22;snapshot.previewQueueFlushes=5;
        for(const auto* phase:{L"预览队列：关闭阶段",L"预览队列：开启阶段",L"预览队列：恢复阶段"}){wcscpy_s(snapshot.message,phase);SendMessageW(w,WM_TIMER,1,0);GetDlgItemTextW(w,104,text,_countof(text));assert(std::wcsstr(text,phase)&&std::wcsstr(text,L"入队 31；启动 9；取消 17")&&std::wcsstr(text,L"延后启动 22；边界提交 5"));}
        SendMessageW(w,WM_COMMAND,MAKEWPARAM(103,BN_CLICKED),0);assert(!snapshot.capturing&&snapshot.previewQueueOptimizationEnabled);
        click(111,false);assert(!IsWindowEnabled(GetDlgItem(w,102)));click(111,true);BrushLabPanel::Close();assert(!snapshot.previewQueueOptimizationEnabled&&!snapshot.capturing);
    }
    {
        assert(BrushLabPanel::Show(nullptr,false));HWND w=FindOwnPanel();
        auto click=[&](bool checked){SendDlgItemMessageW(w,114,BM_SETCHECK,checked?BST_CHECKED:BST_UNCHECKED,0);SendMessageW(w,WM_COMMAND,MAKEWPARAM(114,BN_CLICKED),0);};
        assert(!snapshot.drawingOptimizationEnabled&&SendDlgItemMessageW(w,114,BM_GETCHECK,0,0)==BST_UNCHECKED);
        wchar_t caption[160]{};GetDlgItemTextW(w,114,caption,_countof(caption));assert(!std::wcscmp(caption,L"绘制查表加速（实验，高品质不变）"));
        failEnable=true;click(true);assert(!snapshot.drawingOptimizationEnabled&&SendDlgItemMessageW(w,114,BM_GETCHECK,0,0)==BST_UNCHECKED);
        failEnable=false;click(true);assert(snapshot.drawingOptimizationEnabled&&!snapshot.enabled&&IsWindowEnabled(GetDlgItem(w,102)));
        snapshot.paperStepRows=3;snapshot.paperStepPixels=72;snapshot.deferredZeroPixels=11;
        SendMessageW(w,WM_TIMER,1,0);
        wchar_t counts[2800]{};GetDlgItemTextW(w,104,counts,_countof(counts));
        assert(std::wcsstr(counts,L"纸纹步进已处理 3 行、72 像素，零覆盖省查色 11 次"));
        snapshot.paperStepRows=0;snapshot.paperStepPixels=0;snapshot.deferredZeroPixels=0;
        SendMessageW(w,WM_COMMAND,MAKEWPARAM(102,BN_CLICKED),0);assert(snapshot.capturing);
        BrushLabPanel::Close();assert(!snapshot.drawingOptimizationEnabled&&!snapshot.capturing);
    }
    {
        assert(BrushLabPanel::Show(nullptr,false));HWND w=FindOwnPanel();
        auto click=[&](bool checked){SendDlgItemMessageW(w,115,BM_SETCHECK,checked?BST_CHECKED:BST_UNCHECKED,0);SendMessageW(w,WM_COMMAND,MAKEWPARAM(115,BN_CLICKED),0);};
        auto clickGpu=[&](bool checked){SendDlgItemMessageW(w,146,BM_SETCHECK,checked?BST_CHECKED:BST_UNCHECKED,0);SendMessageW(w,WM_COMMAND,MAKEWPARAM(146,BN_CLICKED),0);};
        assert(!snapshot.ownedCpuEnabled&&SendDlgItemMessageW(w,115,BM_GETCHECK,0,0)==BST_UNCHECKED);
        failEnable=true;click(true);assert(!snapshot.ownedCpuEnabled&&SendDlgItemMessageW(w,115,BM_GETCHECK,0,0)==BST_UNCHECKED);
        failEnable=false;click(true);assert(snapshot.ownedCpuEnabled&&!snapshot.vramHostEnabled&&!snapshot.enabled&&!snapshot.drawingOptimizationEnabled);
        clickGpu(true);assert(snapshot.ownedCpuEnabled&&snapshot.vramHostEnabled);
        click(false);assert(!snapshot.ownedCpuEnabled&&snapshot.vramHostEnabled);
        click(true);assert(snapshot.ownedCpuEnabled&&snapshot.vramHostEnabled);
        assert(!IsWindowEnabled(GetDlgItem(w,102))); // CPU short check has its own save button.
        SendMessageW(w,WM_COMMAND,MAKEWPARAM(116,BN_CLICKED),0);assert(ownedSaves==1);
        BrushLabPanel::Close();assert(!snapshot.ownedCpuEnabled&&!snapshot.vramHostEnabled&&!snapshot.capturing);
        assert(BrushLabPanel::Show(nullptr,false));w=FindOwnPanel();click(true);clickGpu(true);assert(snapshot.ownedCpuEnabled&&snapshot.vramHostEnabled);
        DestroyWindow(w);assert(!snapshot.ownedCpuEnabled&&!snapshot.vramHostEnabled);
    }
    {
        assert(BrushLabPanel::Show(nullptr,false));HWND w=FindOwnPanel();wchar_t text[2800]{};
        GetDlgItemTextW(w,117,text,_countof(text));assert(!std::wcscmp(text,L"记录15秒绘制成本")&&IsWindowEnabled(GetDlgItem(w,117)));
        RECT save{},cost{};GetWindowRect(GetDlgItem(w,116),&save);GetWindowRect(GetDlgItem(w,117),&cost);assert(save.right<=cost.left&&save.top==cost.top);
        SendMessageW(w,WM_COMMAND,MAKEWPARAM(117,BN_CLICKED),0);assert(drawingCostStarts==1&&snapshot.drawingCostActive&&!snapshot.ownedCpuEnabled&&!snapshot.drawingOptimizationEnabled);
        assert(!IsWindowEnabled(GetDlgItem(w,117))&&!IsWindowEnabled(GetDlgItem(w,102)));GetDlgItemTextW(w,104,text,_countof(text));assert(std::wcsstr(text,L"剩余约 15 秒"));
        snapshot.drawingCostActive=false;SendMessageW(w,WM_TIMER,1,0);assert(IsWindowEnabled(GetDlgItem(w,117)));
        SendMessageW(w,WM_COMMAND,MAKEWPARAM(117,BN_CLICKED),0);BrushLabPanel::Close();assert(!snapshot.drawingCostActive);
    }
    {
        assert(BrushLabPanel::Show(nullptr,false));HWND w=FindOwnPanel();wchar_t text[400]{};
        GetDlgItemTextW(w,118,text,_countof(text));assert(!std::wcscmp(text,L"记录15秒输入与笔尖")&&IsWindowEnabled(GetDlgItem(w,118))&&!IsWindowEnabled(GetDlgItem(w,119)));
        SendMessageW(w,WM_COMMAND,MAKEWPARAM(118,BN_CLICKED),0);assert(snapshot.inputPhase==2&&!IsWindowEnabled(GetDlgItem(w,118))&&IsWindowEnabled(GetDlgItem(w,119))&&!IsWindowEnabled(GetDlgItem(w,117)));
        assert(IsWindowEnabled(GetDlgItem(w,121)));
        SendDlgItemMessageW(w,121,BM_SETCHECK,BST_CHECKED,0);SendMessageW(w,WM_COMMAND,MAKEWPARAM(121,BN_CLICKED),0);
        assert(snapshot.tipEnabled&&snapshot.inputPhase==2&&IsWindowEnabled(GetDlgItem(w,121)));
        SendDlgItemMessageW(w,121,BM_SETCHECK,BST_UNCHECKED,0);SendMessageW(w,WM_COMMAND,MAKEWPARAM(121,BN_CLICKED),0);
        assert(!snapshot.tipEnabled&&snapshot.inputPhase==2);
        GetDlgItemTextW(w,120,text,_countof(text));assert(std::wcsstr(text,L"记录中")&&std::wcsstr(text,L"15 秒"));
        SendMessageW(w,WM_COMMAND,MAKEWPARAM(119,BN_CLICKED),0);assert(snapshot.inputPhase==3);
        snapshot.inputPhase=4;SendMessageW(w,WM_TIMER,1,0);assert(IsWindowEnabled(GetDlgItem(w,118))&&!IsWindowEnabled(GetDlgItem(w,119)));
        SendMessageW(w,WM_COMMAND,MAKEWPARAM(118,BN_CLICKED),0);BrushLabPanel::Close();assert(snapshot.inputPhase==0);
    }
    {
        assert(BrushLabPanel::Show(nullptr,false));HWND w=FindOwnPanel();
        auto click=[&](bool checked){SendDlgItemMessageW(w,121,BM_SETCHECK,checked?BST_CHECKED:BST_UNCHECKED,0);SendMessageW(w,WM_COMMAND,MAKEWPARAM(121,BN_CLICKED),0);};
        assert(!snapshot.tipEnabled&&SendDlgItemMessageW(w,121,BM_GETCHECK,0,0)==BST_UNCHECKED);
        failEnable=true;click(true);assert(!snapshot.tipEnabled&&SendDlgItemMessageW(w,121,BM_GETCHECK,0,0)==BST_UNCHECKED);
        failEnable=false;click(true);assert(snapshot.tipEnabled&&IsWindowEnabled(GetDlgItem(w,118)));
        SendMessageW(w,WM_COMMAND,MAKEWPARAM(118,BN_CLICKED),0);
        assert(snapshot.tipEnabled&&snapshot.inputPhase==2&&IsWindowEnabled(GetDlgItem(w,121))&&IsWindowEnabled(GetDlgItem(w,119)));
        RECT tip{},input{},client{};GetWindowRect(GetDlgItem(w,122),&tip);GetWindowRect(GetDlgItem(w,118),&input);assert(tip.bottom<=input.top);
        GetClientRect(w,&client);POINT last{0,0};ClientToScreen(w,&last);RECT note{};GetWindowRect(GetDlgItem(w,105),&note);assert(note.bottom<=last.y+client.bottom);
        BrushLabPanel::Close();assert(!snapshot.tipEnabled&&snapshot.inputPhase==0);
    }
    {
        assert(BrushLabPanel::Show(nullptr,false));HWND w=FindOwnPanel();wchar_t text[2800]{};
        auto click=[&](bool checked){SendDlgItemMessageW(w,123,BM_SETCHECK,checked?BST_CHECKED:BST_UNCHECKED,0);SendMessageW(w,WM_COMMAND,MAKEWPARAM(123,BN_CLICKED),0);};
        GetDlgItemTextW(w,123,text,_countof(text));assert(!std::wcscmp(text,L"持续鼠标路径（松键后补画，中止并记录松键后尝试接下一笔）"));
        assert(!snapshot.mouseBridgeEnabled&&SendDlgItemMessageW(w,123,BM_GETCHECK,0,0)==BST_UNCHECKED&&IsWindowEnabled(GetDlgItem(w,123)));
        failEnable=true;click(true);assert(!snapshot.mouseBridgeEnabled&&SendDlgItemMessageW(w,123,BM_GETCHECK,0,0)==BST_UNCHECKED);failEnable=false;
        click(true);assert(snapshot.mouseBridgeEnabled&&snapshot.inputContinuous&&!IsWindowEnabled(GetDlgItem(w,118))&&!IsWindowEnabled(GetDlgItem(w,119)));
        SendMessageW(w,WM_COMMAND,MAKEWPARAM(118,BN_CLICKED),0);assert(snapshot.mouseBridgeEnabled&&snapshot.inputPhase==2&&IsWindowEnabled(GetDlgItem(w,123)));
        SendMessageW(w,WM_COMMAND,MAKEWPARAM(119,BN_CLICKED),0);assert(snapshot.mouseBridgeEnabled&&snapshot.inputPhase==2);
        snapshot.inputReleased=9000;snapshot.inputBuffered=17;SendMessageW(w,WM_TIMER,1,0);GetDlgItemTextW(w,120,text,_countof(text));assert(std::wcsstr(text,L"持续鼠标")&&std::wcsstr(text,L"已回收 9000")&&!std::wcsstr(text,L"剩余"));
        assert(std::wcsstr(text,L"缓冲记录 17（含控制边界）")&&!std::wcsstr(text,L"等待处理"));
        // Source-prefix retention and cursor/host diagnostic caps are separate.
        snapshot.inputBuffered=2;
        for(unsigned mask=0;mask<4;++mask){
            snapshot.inputEvidenceTruncated=(mask&1)!=0;snapshot.inputDiagnosticTruncated=(mask&2)!=0;
            SendMessageW(w,WM_TIMER,1,0);GetDlgItemTextW(w,120,text,_countof(text));
            assert(std::wcsstr(text,L"缓冲记录 2（含控制边界）")&&!std::wcsstr(text,L"等待处理")&&!std::wcsstr(text,L"诊断已保留"));
            assert(std::wcsstr(text,snapshot.inputEvidenceTruncated?L"源首段已截断":L"源首段未截断"));
            assert(std::wcsstr(text,snapshot.inputDiagnosticTruncated?L"界面诊断已截断":L"界面诊断未截断"));
        }
        snapshot.inputEvidenceTruncated=false;snapshot.inputDiagnosticTruncated=false;
        wcscpy_s(snapshot.message,L"旧通用消息：持续鼠标路径正在准备");
        auto status=[&](){SendMessageW(w,WM_TIMER,1,0);GetDlgItemTextW(w,104,text,_countof(text));assert(!std::wcsstr(text,L"旧通用消息"));};
        status();assert(std::wcsstr(text,L"持续鼠标正在记录")&&!std::wcsstr(text,L"正在准备"));
        assert(!std::wcsstr(text,L"已确认松笔"));
        const auto sessionNumber=snapshot.inputSession;
        assert(sessionNumber);
        snapshot.confirmedMouseRelease={sessionNumber,reinterpret_cast<HWND>(456),41,102};
        status();
        wchar_t releaseLine[160]{};
        swprintf_s(releaseLine,L"已确认松笔　会话 %llu　画布 456　按下序号 41　松开序号 102",sessionNumber);
        assert(std::wcsstr(text,releaseLine));
        assert(!std::wcsstr(text,L"松笔窗口已返回"));
        snapshot.releaseWindowReturnQpc=123456;
        status();
        wchar_t windowLine[160]{};
        swprintf_s(windowLine,L"松笔窗口已返回　会话 %llu　松开序号 102　返回时钟 123456",sessionNumber);
        assert(std::wcsstr(text,windowLine));
        ++snapshot.confirmedMouseRelease.session;
        status();assert(!std::wcsstr(text,L"已确认松笔")&&!std::wcsstr(text,L"松笔窗口已返回"));
        snapshot.releaseWindowReturnQpc=0;
        snapshot.confirmedMouseRelease={};
        snapshot.mouseBridgeBound=true;status();assert(std::wcsstr(text,L"正在处理当前笔划"));
        snapshot.mouseBridgePendingStop=true;status();assert(std::wcsstr(text,L"完成后停用；请正常松键"));
        snapshot.mouseBridgeBound=false;snapshot.mouseBridgePendingStop=false;snapshot.mouseBridgeEnabled=false;
        snapshot.inputPhase=3;status();assert(std::wcsstr(text,L"正在等待安全保存")&&!std::wcsstr(text,L"正在准备"));
        snapshot.inputPhase=4;status();assert(std::wcsstr(text,L"记录已保存；可重新开启"));
        snapshot.mouseBridgeSavePending=true;status();assert(std::wcsstr(text,L"正在等待安全保存")&&!std::wcsstr(text,L"记录已保存；可重新开启"));
        snapshot.mouseBridgeSavePending=false;snapshot.mouseBridgeSaveFailed=true;status();assert(std::wcsstr(text,L"诊断保存失败，正在重试"));snapshot.mouseBridgeSaveFailed=false;
        snapshot.inputPhase=5;snapshot.inputError=55;status();assert(std::wcsstr(text,L"记录异常（错误 55）；需重新开启"));
        snapshot.inputError=0;snapshot.mouseBridgeFailed=true;snapshot.mouseBridgeReason=23;
        snapshot.canvasArchiveActive=true;snapshot.canvasArchivePoints=124;snapshot.canvasArchiveStrokes=2;
        status();assert(std::wcsstr(text,L"补画已停止"));
        assert(SendDlgItemMessageW(w,123,BM_GETCHECK,0,0)==BST_CHECKED&&IsWindowEnabled(GetDlgItem(w,123)));
        assert(!IsWindowEnabled(GetDlgItem(w,118))&&!IsWindowEnabled(GetDlgItem(w,117))&&!IsWindowEnabled(GetDlgItem(w,124)));
        GetDlgItemTextW(w,120,text,_countof(text));assert(std::wcsstr(text,L"124 个输入点")&&std::wcsstr(text,L"完整记录 2 笔"));
        click(false);assert(!snapshot.canvasArchiveActive&&SendDlgItemMessageW(w,123,BM_GETCHECK,0,0)==BST_UNCHECKED);
        snapshot.canvasArchiveSaved=true;status();GetDlgItemTextW(w,120,text,_countof(text));
        assert(std::wcsstr(text,L"轨迹记录已保存")&&std::wcsstr(text,L"宿主已确认松键 0 次"));
        snapshot.canvasArchiveOpenStroke=true;snapshot.canvasArchiveStopReason=10;status();
        GetDlgItemTextW(w,120,text,_countof(text));assert(std::wcsstr(text,L"末笔未结束")&&std::wcsstr(text,L"容量上限"));
        snapshot.canvasArchiveOpenStroke=false;snapshot.canvasArchiveStopReason=0;
        snapshot.canvasArchiveSaved=false;snapshot.mouseBridgeReason=32;
        wcscpy_s(snapshot.mouseBridgeStopReason,L"检测到键盘操作边界");status();assert(std::wcsstr(text,L"已停止：检测到键盘操作边界；需重新开启")&&!std::wcsstr(text,L"记录已保存；可重新开启"));
        snapshot.mouseBridgeStopReason[0]=0;status();assert(std::wcsstr(text,L"接入已停止（状态 32）；未继续补交，需重新开启"));
        snapshot.mouseBridgeFailed=false;snapshot.mouseBridgeReason=0;snapshot.inputPhase=1;status();assert(std::wcsstr(text,L"持续鼠标正在准备"));
        snapshot.inputPhase=2;snapshot.mouseBridgeEnabled=true;
        snapshot.mouseBridgeMatched=12;snapshot.mouseBridgeAdded=7;snapshot.mouseBridgeCompleted=19;snapshot.mouseBridgeUps=1;snapshot.mouseBridgeReason=3;
        SendMessageW(w,WM_TIMER,1,0);GetDlgItemTextW(w,104,text,_countof(text));assert(std::wcsstr(text,L"原点 12，补交 7，完成 19，松键 1；状态 3"));
        click(false);assert(!snapshot.mouseBridgeEnabled&&snapshot.inputPhase==3&&!IsWindowEnabled(GetDlgItem(w,123)));
        click(true);assert(!snapshot.mouseBridgeEnabled&&SendDlgItemMessageW(w,123,BM_GETCHECK,0,0)==BST_UNCHECKED);
        snapshot.inputPhase=4;SendMessageW(w,WM_TIMER,1,0);assert(IsWindowEnabled(GetDlgItem(w,123)));
        for(unsigned busy=0;busy<5;++busy){snapshot.capturing=busy==0;snapshot.drawingCostActive=busy==1;snapshot.inputPhase=busy>=2?busy-1:0;
            SendMessageW(w,WM_TIMER,1,0);assert(!IsWindowEnabled(GetDlgItem(w,123)));click(true);assert(!snapshot.mouseBridgeEnabled);
        }
        snapshot.capturing=false;snapshot.drawingCostActive=false;snapshot.inputPhase=0;SendMessageW(w,WM_TIMER,1,0);click(true);
        SendDlgItemMessageW(w,121,BM_SETCHECK,BST_CHECKED,0);SendMessageW(w,WM_COMMAND,MAKEWPARAM(121,BN_CLICKED),0);
        SendMessageW(w,WM_COMMAND,MAKEWPARAM(118,BN_CLICKED),0);assert(snapshot.mouseBridgeEnabled&&snapshot.tipEnabled&&snapshot.inputPhase==2);
        RECT bridge{},owned{};GetWindowRect(GetDlgItem(w,123),&bridge);GetWindowRect(GetDlgItem(w,115),&owned);assert(bridge.bottom<=owned.top);
        snapshot.mouseBridgeBound=true;click(false);assert(snapshot.mouseBridgeEnabled&&snapshot.mouseBridgePendingStop);
        BrushLabPanel::Close();assert(IsWindow(w)&&snapshot.mouseBridgeEnabled&&snapshot.tipEnabled);
        // The real bridge reports completion only after native UP and lease release.
        snapshot.mouseBridgeBound=false;snapshot.mouseBridgePendingStop=false;snapshot.mouseBridgeEnabled=false;
        SendMessageW(w,WM_TIMER,1,0);assert(!IsWindow(w)&&snapshot.inputPhase==0&&!snapshot.tipEnabled);
        assert(BrushLabPanel::Show(nullptr,false));w=FindOwnPanel();click(true);
        BrushLabPanel::Close();assert(!snapshot.mouseBridgeEnabled&&!snapshot.tipEnabled&&snapshot.inputPhase==0);
        assert(BrushLabPanel::Show(nullptr,false));w=FindOwnPanel();click(true);assert(snapshot.mouseBridgeEnabled);DestroyWindow(w);assert(!snapshot.mouseBridgeEnabled);
    }
    for(unsigned scenario=0;scenario<10;++scenario){
        snapshot={};assert(BrushLabPanel::Show(nullptr,false));auto w=FindOwnPanel();
        const auto startAttempts=freshAttempts;
        auto click=[&](bool on){
            SendDlgItemMessageW(w,123,BM_SETCHECK,on?BST_CHECKED:BST_UNCHECKED,0);
            SendMessageW(w,WM_COMMAND,MAKEWPARAM(123,BN_CLICKED),0);
        };
        auto saved=[](){
            snapshot.inputPhase=4;snapshot.mouseBridgeEnabled=false;snapshot.mouseBridgeFailed=true;
            snapshot.mouseBridgeReason=4;snapshot.currentStopKnown=true;snapshot.canvasArchiveSaved=true;
            snapshot.canvasArchiveStopReason=14;
        };
        click(true);const auto generation=snapshot.inputSession;saved();
        if(scenario==1)snapshot.mouseBridgeReason=23;
        if(scenario==2)snapshot.canvasArchiveOpenStroke=true;
        if(scenario==3)snapshot.canvasArchiveStopReason=2;
        if(scenario==4)++snapshot.inputSession;
        if(scenario==5)click(false);
        if(scenario==6){BrushLabPanel::Close();assert(!IsWindow(w));}
        if(scenario==7)snapshot.mouseBridgeSaveFailed=true;
        validReleaseScope=scenario!=8;
        if(scenario==9){
            snapshot.mouseBridgeSavePending=true;SendMessageW(w,WM_TIMER,1,0);
            assert(freshAttempts==startAttempts);snapshot.mouseBridgeSavePending=false;
        }
        if(IsWindow(w)){
            SendMessageW(w,WM_TIMER,1,0);
            bool success=scenario==0||scenario==9;
            assert(snapshot.mouseBridgeEnabled==success);
            if(success){assert(snapshot.inputSession==generation+1);saved();}
            SendMessageW(w,WM_TIMER,1,0);assert(!snapshot.mouseBridgeEnabled);
            BrushLabPanel::Close();
        }
        assert(freshAttempts-startAttempts==((scenario==0||scenario==8||scenario==9)?1u:0u));
    }
    for(unsigned scenario=0;scenario<5;++scenario){
        snapshot={};validReleaseScope=true;assert(BrushLabPanel::Show(nullptr,false));
        auto w=FindOwnPanel();const auto initialAttempts=freshAttempts;
        auto click=[&](bool on){SendDlgItemMessageW(w,123,BM_SETCHECK,on?BST_CHECKED:BST_UNCHECKED,0);
            SendMessageW(w,WM_COMMAND,MAKEWPARAM(123,BN_CLICKED),0);};
        click(true);const auto serial=snapshot.inputSession;
        snapshot.inputPhase=4;snapshot.mouseBridgeEnabled=false;snapshot.mouseBridgeFailed=true;
        snapshot.mouseBridgeReason=4;snapshot.currentStopKnown=true;snapshot.canvasArchiveSaved=true;
        snapshot.canvasArchiveStopReason=14;
        const auto notice=BrushLabPanel::SavedReleaseMessage();assert(notice);
        SendMessageW(w,notice,serial+1,0);SendMessageW(w,notice,serial,1);assert(freshAttempts==initialAttempts);
        noticeWorkerReturned=scenario==0||scenario==4;snapshot.mouseBridgeSavePending=scenario==4;
        assert(PostMessageW(w,notice,serial,0));MSG message{};
        assert(PeekMessageW(&message,w,notice,notice,PM_REMOVE));DispatchMessageW(&message);
        if(scenario==0){assert(freshAttempts==initialAttempts+1);}
        else {
            assert(freshAttempts==initialAttempts);
            if(scenario==2)click(false);
            if(scenario==3){BrushLabPanel::Close();assert(!IsWindow(w));}
            noticeWorkerReturned=true;
            if(scenario==4){snapshot.mouseBridgeSavePending=false;SendMessageW(w,WM_TIMER,1,0);}
            else if(IsWindow(w))SendMessageW(w,WM_TIMER,0x4000+serial,0);
        }
        const bool expected=scenario==0||scenario==1||scenario==4;
        if(IsWindow(w)){SendMessageW(w,notice,serial,0);BrushLabPanel::Close();}
        assert(freshAttempts==initialAttempts+(expected?1u:0u));
    }
    assert(!FindOwnPanel());
}
#include "panel-sites-tests.cpp"
static void ExercisePathSiteMode() {
    using namespace BrushLabLayerDigest;
    snapshot={};request={};
    const auto owner=CreateWindowExW(0,L"STATIC",L"",WS_OVERLAPPED,0,0,16,16,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    assert(owner && !IsWindowVisible(owner));
    assert(BrushLabPanel::Show(owner,false));
    auto w=FindOwnPanel();
    SendDlgItemMessageW(w,126,BM_CLICK,0,0);
#ifdef BRUSHLAB_LAYER_PATH_SITES
    const wchar_t* hint=L"每行 x,y，最多 64 点。首行写“轨迹”可沿线取样。";
    const wchar_t* error=L"请输入 1 至 64 行整数坐标。轨迹模式首行写“轨迹”，后接 2 至 64 行坐标。";
#else
    const wchar_t* hint=L"输入画布像素坐标，每行 x,y，最多 64 点。";
    const wchar_t* error=L"请输入 1 至 64 行整数坐标，例如 718,450。";
#endif
    auto textMatches=[&](const wchar_t* expected) {
        wchar_t text[260]{};
        assert(GetDlgItemTextW(w,127,text,_countof(text))==int(std::wcslen(expected)));
        assert(std::wcscmp(text,expected)==0);
    };
    auto arm=[&](){SendDlgItemMessageW(w,124,BM_CLICK,0,0);};
    textMatches(hint);
    for(const auto bad:{L"1,2x",L"轨迹",L"轨迹\r\n1,2",L"轨迹\r\n1,2\r\n3,4x"}) {
        SetDlgItemTextW(w,128,bad);arm();
        assert(IsWindow(w) && !request.owner);textMatches(error);
    }
    SetDlgItemTextW(w,128,L"轨迹\r\n1,2\r\n3,4");
    arm();
#ifdef BRUSHLAB_LAYER_PATH_SITES
    assert(!FindOwnPanel() && request.owner==owner && request.sites.connected && request.sites.count==2);
    assert(Take(owner,GetTickCount64()));
    assert(BrushLabPanel::Show(owner,false));w=FindOwnPanel();
    SendDlgItemMessageW(w,126,BM_CLICK,0,0);
    std::wstring path=L"轨迹";
    for(int i=0;i<64;++i)path+=L"\r\n"+std::to_wstring(i)+L","+std::to_wstring(i+10);
    SetDlgItemTextW(w,128,(path+L"\r\n65,75").c_str());arm();
    assert(IsWindow(w) && !request.owner);textMatches(error);
    SetDlgItemTextW(w,128,path.c_str());arm();
    assert(!FindOwnPanel() && request.sites.connected && request.sites.count==64);
    for(int i=0;i<64;++i)assert(request.sites.points[i].x==i && request.sites.points[i].y==i+10);
    assert(Take(owner,GetTickCount64()));
    assert(BrushLabPanel::Show(owner,false));w=FindOwnPanel();
    SendDlgItemMessageW(w,126,BM_CLICK,0,0);
#else
    assert(IsWindow(w) && !request.owner);textMatches(error);
#endif
    SetDlgItemTextW(w,128,L"1,2\r\n3,4");arm();
    assert(!FindOwnPanel() && request.owner==owner && request.sites.count==2 && Take(owner,GetTickCount64()));
#ifdef BRUSHLAB_LAYER_PATH_SITES
    assert(!request.sites.connected);
    puts("PASS gated path panel: connected hints, invalid one/65-point paths, ordered 64-point request and plain-point recovery.");
#else
    puts("PASS default point panel: original hints, path marker refused, original point request accepted.");
#endif
    request={};
    assert(DestroyWindow(owner));
}
static void ExerciseInkSamplePanel() {
    snapshot={};
    inkRequests=0;
    const auto priorSaves=ownedSaves;
    assert(BrushLabPanel::Show(nullptr,false));
    const auto w=FindOwnPanel();
    assert(w && !IsWindowVisible(w));
    const auto button=GetDlgItem(w,129), state=GetDlgItem(w,130), save=GetDlgItem(w,116);
    assert(button && state && save && button!=save);
    auto refresh=[&](){SendMessageW(w,WM_TIMER,1,0);};
    auto request=[&](){SendMessageW(w,WM_COMMAND,MAKEWPARAM(129,BN_CLICKED),reinterpret_cast<LPARAM>(button));};
    auto status=[&](const wchar_t* expected) {
        wchar_t text[260]{};
        assert(GetWindowTextW(state,text,_countof(text))>0 && std::wcscmp(text,expected)==0);
    };
    auto action=[&](bool enabled) {assert(bool(IsWindowEnabled(button))==enabled);};
    auto setCpu=[&](bool on){
        SendDlgItemMessageW(w,115,BM_SETCHECK,on?BST_CHECKED:BST_UNCHECKED,0);
        SendMessageW(w,WM_COMMAND,MAKEWPARAM(115,BN_CLICKED),0);
        assert(snapshot.ownedCpuEnabled==on);
    };
    status(L"有墨小批：未取样");
    action(false);
    snapshot.inkSampleCanArm=true; refresh();
    request();
    action(false);
    assert(!inkRequests);
    setCpu(true);
    action(true);
    rejectInkRequest=true;
    request();
    assert(inkRequests==1 && snapshot.inkSampleCanArm);
    rejectInkRequest=false;
    SendMessageW(button,BM_CLICK,0,0);
    assert(inkRequests==2 && !snapshot.inkSampleCanArm);
    action(false);
    status(L"等待有墨小批");
    request();assert(inkRequests==2);
    snapshot.ownedCpuSnapshots=2;
    wcscpy_s(snapshot.inkSampleStatus,L"有墨小批已采，等待保存");
    refresh();
    action(false);status(snapshot.inkSampleStatus);
    assert(IsWindowEnabled(save));
    wchar_t counts[3000]{};GetDlgItemTextW(w,104,counts,_countof(counts));
    assert(std::wcsstr(counts,L"快照 2"));
    SendMessageW(save,BM_CLICK,0,0);
    assert(ownedSaves==priorSaves+1 && snapshot.ownedCpuSnapshots==2);
    wcscpy_s(snapshot.inkSampleStatus,L"有墨小批写入失败，可再次保存");refresh();
    action(false);status(snapshot.inkSampleStatus);
    request();assert(inkRequests==2 && IsWindowEnabled(save));
    SendMessageW(save,BM_CLICK,0,0);
    assert(ownedSaves==priorSaves+2);
    wcscpy_s(snapshot.inkSampleStatus,L"有墨小批已写入");
    snapshot.inkSampleCanArm=true;refresh();
    action(true);status(snapshot.inkSampleStatus);
    SendMessageW(button,BM_CLICK,0,0);
    assert(inkRequests==3 && snapshot.ownedCpuSnapshots==2);
    setCpu(false);action(false);request();assert(inkRequests==3);
    assert(!snapshot.mouseBridgeEnabled && !snapshot.capturing && !snapshot.inputPhase);
    BrushLabPanel::Close();
    assert(!FindOwnPanel());
    snapshot={}; snapshot.inkSampleCanArm=true;
    validReleaseScope=noticeWorkerReturned=true;
    assert(BrushLabPanel::Show(nullptr,false));
    const auto awaiting=FindOwnPanel();
    SendDlgItemMessageW(awaiting,115,BM_CLICK,0,0);
    SendDlgItemMessageW(awaiting,123,BM_CLICK,0,0);
    const auto serial=snapshot.inputSession;
    const auto attemptsBefore=freshAttempts;
    assert(serial && snapshot.mouseBridgeEnabled);
    SendDlgItemMessageW(awaiting,129,BM_CLICK,0,0);
    assert(inkRequests==4 && snapshot.mouseBridgeEnabled && snapshot.inputSession==serial && freshAttempts==attemptsBefore);
    snapshot.inputPhase=4; snapshot.mouseBridgeEnabled=false; snapshot.mouseBridgeFailed=true;
    snapshot.mouseBridgeReason=4; snapshot.currentStopKnown=true; snapshot.canvasArchiveSaved=true;
    snapshot.canvasArchiveStopReason=14;
    SendMessageW(awaiting,BrushLabPanel::SavedReleaseMessage(),serial,0);
    assert(freshAttempts==attemptsBefore+1 && snapshot.mouseBridgeEnabled && snapshot.inputSession==serial+1);
    BrushLabPanel::Close();
    puts("PASS hidden ink sample controls: independent OFF, arm, duplicate, backend refusal, captured, failed write, save retry, saved/rearm, two existing snapshots and input state.");
}
#ifdef BRUSHLAB_DOCUMENT_REGISTRY_EXPERIMENT
static void ExerciseDocumentProbeButton(){
    snapshot={};documentReady=true;documentInspections=0;
    assert(BrushLabPanel::Show(nullptr,false));const auto w=FindOwnPanel();
    assert(w&&!IsWindowVisible(w)&&GetDlgItem(w,133)&&IsWindowEnabled(GetDlgItem(w,133)));
    wchar_t label[128]{};GetDlgItemTextW(w,133,label,_countof(label));
    assert(!std::wcscmp(label,L"读取文档映射"));
    SendMessageW(w,WM_TIMER,1,0);assert(documentInspections==0);
    SendMessageW(w,WM_COMMAND,MAKEWPARAM(133,BN_CLICKED),0);assert(documentInspections==1);
    assert(!snapshot.enabled&&!snapshot.mouseBridgeEnabled&&!snapshot.inputSession&&!snapshot.capturing);
    documentReady=false;SendMessageW(w,WM_TIMER,1,0);
    assert(!IsWindowEnabled(GetDlgItem(w,133)));
    SendMessageW(w,WM_COMMAND,MAKEWPARAM(133,BN_CLICKED),0);assert(documentInspections==1);
    RECT start{},stop{},probe{};
    assert(GetWindowRect(GetDlgItem(w,118),&start)&&GetWindowRect(GetDlgItem(w,119),&stop)&&
           GetWindowRect(GetDlgItem(w,133),&probe));
    assert(start.right<stop.left&&stop.right<probe.left&&start.top==stop.top&&stop.top==probe.top);
    BrushLabPanel::Close();assert(!FindOwnPanel());documentReady=true;
    puts("PASS hidden document probe button: one explicit action, no timer probe, busy refusal, unchanged input and nonoverlapping row.");
}
#endif
#ifdef BRUSHLAB_DOCUMENT_ROUTE_EXPERIMENT
void RouteControlCases();
#endif
int main(){
    // Compare the same hidden-window workload on both sides of the resource measurement.
    ExercisePanel();
    const auto gdi=GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS),user=GetGuiResources(GetCurrentProcess(),GR_USEROBJECTS);
    ExercisePanel();
    assert(GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS)==gdi&&GetGuiResources(GetCurrentProcess(),GR_USEROBJECTS)<=user+1);
    ExerciseSiteEditor();
    ExercisePathSiteMode();
    ExerciseInkSamplePanel();
#ifdef BRUSHLAB_DOCUMENT_REGISTRY_EXPERIMENT
    ExerciseDocumentProbeButton();
#endif
#ifdef BRUSHLAB_DOCUMENT_ROUTE_EXPERIMENT
    RouteControlCases();
#endif
    puts("PASS hidden real Win32 panel: independent default-off hover/pacing/drag/observation; failures revert checkbox; three compare/start controls and counters; close/owner destruction disable all; no visible windows or CSP access");
}

#ifdef BRUSHLAB_DOCUMENT_ROUTE_EXPERIMENT
#include "tests/document-route/panel-controls.inc"
#endif
