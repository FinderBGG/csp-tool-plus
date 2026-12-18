#include "Panel.h"
#include "AutoDrawControl.h"
#include "CanvasMouseArchive.h"
#include "LayerDigest.h"
#include "Runtime.h"
#include "TabWindowExperiment.h"
#include "DocumentWindow.h"
#include "PanelLifetime.h"
#include "WindowScope.h"
#include <cwchar>
#include <commctrl.h>
#pragma comment(lib,"comctl32.lib")

namespace BrushLabPanel {
namespace {
constexpr wchar_t ClassName[]=L"CSP.BrushLab.95cdfbff.Control";
constexpr int EnableId=101,StartId=102,StopId=103,StatusId=104,NoteId=105,OptimizeId=106,CompareId=107,PacingId=108,DragId=109,DragCompareId=110,PreviewId=111,PreviewCompareId=112,CostId=113,DrawingId=114,OwnedCpuId=115,OwnedSaveId=116,DrawingCostId=117,InputStartId=118,InputStopId=119,InputStatusId=120,TipId=121,TipStatusId=122,MouseBridgeId=123;
constexpr int AutoDrawId=136,AutoDrawStatusId=137;
constexpr int RegionTailId=138;
constexpr int GpuPreparationId=139,GpuPreparationStatusId=140;
constexpr int VramMipmapId=141;
constexpr int NaturalMediaId=142,PredictiveStrokeId=143,OverflowHudId=144,AutoSpacingId=145,GpuVramId=146;
constexpr int AdvancedId=200,SummaryId=201,DrawingHeadingId=202,HoverHeadingId=203,CommonNoteId=204;
constexpr int CompactHeight=506,ExpandedHeight=760;
bool advancedExpanded=false;
bool settingsManaged=false;
HWND panel=nullptr;bool closePending=false;
ULONGLONG lastTimerTick=0;
void RepaintAll(HWND w) noexcept {
    if(w&&IsWindow(w)&&IsWindowVisible(w))
        RedrawWindow(w,nullptr,nullptr,RDW_INVALIDATE|RDW_ERASE|RDW_ALLCHILDREN|RDW_FRAME);
}
constexpr UINT FirstMouseStartMessage=WM_APP+0x3a7;
constexpr UINT DeferredCatchupMessage=WM_APP+0x3a8;
constexpr UINT_PTR DeferredCatchupTimerId=0x4100;
constexpr unsigned MaxDeferredCatchupRetries=75;
UINT_PTR firstMouseSerial=0,firstMousePending=0;
HWND firstMouseRoot=nullptr;
bool firstMouseProcessing=false;
const wchar_t* firstMouseNotice=nullptr;
BrushLabRuntime::SavedMouseStart savedMouseStart{};
UINT_PTR deferredCatchupSerial=0;
bool deferredCatchupPending=false;
unsigned deferredCatchupRetries=0;
void CancelFirstMouseStart() noexcept {firstMousePending=0;firstMouseRoot=nullptr;savedMouseStart={};}
void CancelDeferredCatchupInternal(HWND w) noexcept {
    ++deferredCatchupSerial;
    deferredCatchupPending=false;
    deferredCatchupRetries=0;
    if(w&&IsWindow(w))KillTimer(w,DeferredCatchupTimerId);
}
struct Viewport { int x=0,y=0,wheel=0; bool laying=false; } viewport;
#ifdef BRUSHLAB_PANEL_VIEWPORT_TEST
UINT testDpi=96;
RECT testWorkArea{0,0,2560,1402};
#endif
UINT WindowDpi(HWND w){
#ifdef BRUSHLAB_PANEL_VIEWPORT_TEST
    (void)w;return testDpi;
#else
    const UINT dpi=GetDpiForWindow(w);return dpi?dpi:96;
#endif
}
bool WorkArea(HWND w,const RECT& position,RECT& area){
#ifdef BRUSHLAB_PANEL_VIEWPORT_TEST
    (void)w;(void)position;area=testWorkArea;return true;
#else
    (void)w;MONITORINFO info{sizeof info};
    if(!GetMonitorInfoW(MonitorFromRect(&position,MONITOR_DEFAULTTONEAREST),&info))return false;
    area=info.rcWork;return true;
#endif
}
int Clamp(int value,int low,int high){return value<low?low:(value>high?high:value);}
void FitWindow(HWND w,const RECT& wanted){
    RECT area{};if(!WorkArea(w,wanted,area)||area.right<=area.left||area.bottom<=area.top)return;
    const int width=Clamp(wanted.right-wanted.left,1,area.right-area.left);
    const int height=Clamp(wanted.bottom-wanted.top,1,area.bottom-area.top);
    SetWindowPos(w,nullptr,Clamp(wanted.left,area.left,area.right-width),
                 Clamp(wanted.top,area.top,area.bottom-height),width,height,SWP_NOZORDER|SWP_NOACTIVATE);
}
void Layout(HWND w);
void EnsureVisible(HWND w,HWND child){
    if(!child||GetParent(child)!=w)return;
    RECT box{},client{};if(!GetWindowRect(child,&box)||!GetClientRect(w,&client))return;
    MapWindowPoints(nullptr,w,reinterpret_cast<POINT*>(&box),2);
    int x=viewport.x,y=viewport.y;
    if(box.left<0)x+=box.left;else if(box.right>client.right)x+=box.right-client.right;
    if(box.top<0)y+=box.top;else if(box.bottom>client.bottom)y+=box.bottom-client.bottom;
    if(x!=viewport.x||y!=viewport.y){viewport.x=x;viewport.y=y;Layout(w);}
}
LRESULT CALLBACK ChildProc(HWND child,UINT message,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR editing){
    const HWND w=GetParent(child);
    if(message==WM_SETFOCUS)EnsureVisible(w,child);
    if(message==WM_KEYDOWN&&wp==VK_TAB){
        const HWND next=GetNextDlgTabItem(w,child,GetKeyState(VK_SHIFT)<0);
        if(next){EnsureVisible(w,next);SetFocus(next);return 0;}
    }
    // Multiline editors retain their native arrows, wheel and page navigation.
    if(message==WM_KEYDOWN&&!editing&&(wp==VK_PRIOR||wp==VK_NEXT||wp==VK_HOME||wp==VK_END))
        return SendMessageW(w,message,wp,lp);
    if(message==WM_NCDESTROY)RemoveWindowSubclass(child,ChildProc,id);
    return DefSubclassProc(child,message,wp,lp);
}
// One attempt per manual ON. A new session cannot authorize another automatic start.
unsigned long long nextGestureFrom=0;
UINT_PTR noticeTimer=0;
unsigned noticeTimerRetries=0;
constexpr unsigned MaxNoticeTimerRetries=10;
void Disarm(HWND w) noexcept {
    CancelFirstMouseStart();
    if(noticeTimer){KillTimer(w,noticeTimer);noticeTimer=0;}
    noticeTimerRetries=0;
    nextGestureFrom=0;
}
constexpr int DigestId=124,DigestStatusId=125;
constexpr int SitesId=126, SitesHintId=127, SitesEditId=128;
constexpr int InkSampleId=129, InkStatusId=130;
#ifdef BRUSHLAB_DOCUMENT_REGISTRY_EXPERIMENT
constexpr int DocumentInspectId=133;
#endif
#ifdef BRUSHLAB_DOCUMENT_ROUTE_EXPERIMENT
constexpr int DocumentRouteId=134,DocumentRouteStatusId=135;
#endif
#ifdef BRUSHLAB_TAB_DELIVERY_EXPERIMENT
constexpr int TabDelayId=131,TabDelayStatusId=132;
#endif
#ifdef BRUSHLAB_LAYER_PATH_SITES
constexpr wchar_t SitesHint[]=L"每行 x,y，最多 64 点。首行写“轨迹”可沿线取样。";
constexpr wchar_t SitesInputError[]=L"请输入 1 至 64 行整数坐标。轨迹模式首行写“轨迹”，后接 2 至 64 行坐标。";
#else
constexpr wchar_t SitesHint[]=L"输入画布像素坐标，每行 x,y，最多 64 点。";
constexpr wchar_t SitesInputError[]=L"请输入 1 至 64 行整数坐标，例如 718,450。";
#endif
void ShowSiteEditor(HWND w, bool editing) {
    const bool show=advancedExpanded;
    ShowWindow(GetDlgItem(w,SitesHintId),show&&editing?SW_SHOW:SW_HIDE);
    ShowWindow(GetDlgItem(w,SitesEditId),show&&editing?SW_SHOW:SW_HIDE);
    ShowWindow(GetDlgItem(w,StatusId),show&&!editing?SW_SHOW:SW_HIDE);
    const bool hasResult=BrushLabLayerDigest::request.status[0]!=0;
    ShowWindow(GetDlgItem(w,DigestStatusId),show&&!editing&&hasResult?SW_SHOW:SW_HIDE);
    ShowWindow(GetDlgItem(w,NoteId),show&&!editing&&!hasResult?SW_SHOW:SW_HIDE);
    if(editing){
        SetDlgItemTextW(w,SitesHintId,SitesHint);
        if(show&&IsWindowVisible(w))SetFocus(GetDlgItem(w,SitesEditId));
    }
}
int Scale(HWND w,int value){return MulDiv(value,static_cast<int>(WindowDpi(w)),96);}
void ContinuousStatus(const BrushLabRuntime::Snapshot& state,wchar_t (&text)[256]){
    // These are observed capture/bridge states, not a claim about final pixels.
    if(state.canvasArchiveActive&&state.currentStopKnown)
        _snwprintf_s(text,_countof(text),_TRUNCATE,L"补画已停止。宿主已返回 %llu 个输入，已确认松键 %llu 次。同一画布继续记录，最长 15 秒。",state.stopReturnedInputs,state.stopConfirmedUps);
    else if(state.canvasArchiveActive)wcsncpy_s(text,_countof(text),L"补画已停止。同一画布继续记录鼠标路径，最长 15 秒。",_TRUNCATE);
    else if(state.mouseBridgeStopReason[0])_snwprintf_s(text,_countof(text),_TRUNCATE,L"持续鼠标已停止：%s；需重新开启。",state.mouseBridgeStopReason);
    else if(state.mouseBridgeFailed)_snwprintf_s(text,_countof(text),_TRUNCATE,L"持续鼠标接入已停止（状态 %u）；未继续补交，需重新开启。",state.mouseBridgeReason);
    else if(state.inputPhase==5||state.inputError)_snwprintf_s(text,_countof(text),_TRUNCATE,L"持续鼠标记录异常（错误 %u）；需重新开启。",state.inputError);
    else if(state.mouseBridgePendingStop)wcsncpy_s(text,_countof(text),L"等待当前鼠标笔划完成后停用；请正常松键。",_TRUNCATE);
    else if(state.mouseBridgeSaveFailed)wcsncpy_s(text,_countof(text),L"持续鼠标已停用；诊断保存失败，正在重试。",_TRUNCATE);
    else if(state.inputPhase==2)wcsncpy_s(text,_countof(text),state.mouseBridgeEnabled?(state.mouseBridgeBound?L"持续鼠标正在处理当前笔划；松键后按序继续。":L"持续鼠标正在记录；可绘制多笔。"):L"持续鼠标正在停止记录。",_TRUNCATE);
    else if(state.inputPhase==1)wcsncpy_s(text,_countof(text),L"持续鼠标正在准备。",_TRUNCATE);
    else if(state.inputPhase==3||state.mouseBridgeSavePending)wcsncpy_s(text,_countof(text),L"持续鼠标已停用，正在等待安全保存。",_TRUNCATE);
    else if(state.inputPhase==4)wcsncpy_s(text,_countof(text),L"持续鼠标记录已保存；可重新开启。",_TRUNCATE);
    else wcsncpy_s(text,_countof(text),state.mouseBridgeEnabled?L"持续鼠标已开启，等待采集准备。":L"持续鼠标已停用。",_TRUNCATE);
}
void Refresh(HWND w,bool timer=false){
    if(timer)BrushLabAutoDrawControl::Poll(w);
    SendDlgItemMessageW(w,AutoDrawId,BM_SETCHECK,BrushLabAutoDrawControl::Checked()?BST_CHECKED:BST_UNCHECKED,0);
    EnableWindow(GetDlgItem(w,AutoDrawId),!closePending);
    wchar_t autoText[192]{},autoPrevious[192]{};
    BrushLabAutoDrawControl::StatusText(autoText,_countof(autoText));
    GetDlgItemTextW(w,AutoDrawStatusId,autoPrevious,_countof(autoPrevious));
    if(std::wcscmp(autoText,autoPrevious))SetDlgItemTextW(w,AutoDrawStatusId,autoText);
#ifdef BRUSHLAB_DOCUMENT_ROUTE_EXPERIMENT
    if(timer)BrushLabDocumentWindow::Poll();
    const auto document=BrushLabDocumentWindow::Status();
    SendDlgItemMessageW(w,DocumentRouteId,BM_SETCHECK,document.requested?BST_CHECKED:BST_UNCHECKED,0);
    EnableWindow(GetDlgItem(w,DocumentRouteId),!closePending&&(document.requested||BrushLabRuntime::CanPrepareDocumentRoute(w)));
    wchar_t documentText[768]{},documentPrevious[768]{};
    BrushLabDocumentWindow::StatusText(documentText,_countof(documentText));
    GetDlgItemTextW(w,DocumentRouteStatusId,documentPrevious,_countof(documentPrevious));
    if(std::wcscmp(documentText,documentPrevious))SetDlgItemTextW(w,DocumentRouteStatusId,documentText);
#endif
#ifdef BRUSHLAB_TAB_DELIVERY_EXPERIMENT
    if(timer)BrushLabTabWindow::Poll();
    const auto tab=BrushLabTabWindow::Status();
    EnableWindow(GetDlgItem(w,TabDelayId),tab.registered&&!tab.finished&&!tab.reason);
    SendDlgItemMessageW(w,TabDelayId,BM_SETCHECK,tab.requested?BST_CHECKED:BST_UNCHECKED,0);
    wchar_t tabText[1024]{},tabPrevious[1024]{};
    BrushLabTabWindow::StatusText(tabText,_countof(tabText));
    GetDlgItemTextW(w,TabDelayStatusId,tabPrevious,_countof(tabPrevious));
    if(std::wcscmp(tabText,tabPrevious))SetDlgItemTextW(w,TabDelayStatusId,tabText);
#endif
    auto state=BrushLabRuntime::Status();
#ifdef BRUSHLAB_DOCUMENT_REGISTRY_EXPERIMENT
    EnableWindow(GetDlgItem(w,DocumentInspectId),!closePending&&BrushLabRuntime::CanInspectDocuments(w));
#endif
    if(nextGestureFrom&&(state.inputSession!=nextGestureFrom||state.inputError||state.inputPhase==5||
       state.mouseBridgeSaveFailed||(state.mouseBridgeFailed&&state.mouseBridgeReason!=4))){
        BrushLabRuntime::ReportNextMouseSession(nextGestureFrom,L"disarmed-state",state.inputPhase);Disarm(w);
    }
    if(timer&&nextGestureFrom&&!closePending&&!state.mouseBridgeEnabled&&!state.canvasArchiveActive&&
       !state.mouseBridgeSavePending&&state.inputPhase==4){
        if(!BrushLabRuntime::SavedWorkerReturned(nextGestureFrom,w)){
            if(!noticeTimer&&noticeTimerRetries<MaxNoticeTimerRetries){
                ++noticeTimerRetries;
                noticeTimer=SetTimer(w,0x4000+static_cast<UINT_PTR>(nextGestureFrom),USER_TIMER_MINIMUM,nullptr);
            }
        }else{
            const auto previous=nextGestureFrom;
            Disarm(w); // consume before starting: synchronous UI calls may re-enter
            BrushLabRuntime::ReportNextMouseSession(previous,L"saved-phase",state.canvasArchiveStopReason);
            if(state.currentStopKnown&&state.mouseBridgeReason==4&&state.canvasArchiveSaved&&!state.canvasArchiveOpenStroke&&
               state.canvasArchiveStopReason==static_cast<unsigned>(BrushLabInput::ArchiveStop::HeldGestureUp)&&
               BrushLabRuntime::StartNextMouseSession(previous,w))state=BrushLabRuntime::Status();
        }
    }
    const bool inputBusy=(state.inputPhase>=1&&state.inputPhase<=3)||state.canvasArchiveActive;
    const bool mouseRequested=firstMousePending||deferredCatchupPending||state.mouseBridgeEnabled||state.canvasArchiveActive||
        (nextGestureFrom&&state.currentStopKnown&&state.mouseBridgeReason==4);
    const bool canPrepareGpu=!closePending&&!firstMousePending&&!firstMouseProcessing&&!nextGestureFrom&&
        !inputBusy&&!mouseRequested&&!state.capturing&&!state.drawingCostActive&&
        state.gpuPreparationPhase==0&&!state.gpuPreparationQualified&&BrushLabAutoDrawControl::CanPrepareGpu(w);
    EnableWindow(GetDlgItem(w,GpuPreparationId),canPrepareGpu);
    const wchar_t* gpuPreparationText=state.gpuPreparationStatus[0]?state.gpuPreparationStatus:
        state.gpuPreparationPhase==1?L"GPU 容量：正在后台准备。":
        state.gpuPreparationPhase==2&&state.gpuPreparationQualified?L"GPU 容量：准备完成，自动测试仍需重新就绪。":
        state.gpuPreparationPhase==0?L"GPU 容量：尚未准备。":L"GPU 容量：未取得准备资格。";
    wchar_t gpuPreparationPrevious[160]{};
    GetDlgItemTextW(w,GpuPreparationStatusId,gpuPreparationPrevious,_countof(gpuPreparationPrevious));
    if(std::wcscmp(gpuPreparationText,gpuPreparationPrevious))SetDlgItemTextW(w,GpuPreparationStatusId,gpuPreparationText);
    const bool digestReady=!state.capturing&&!state.drawingCostActive&&!inputBusy&&!state.mouseBridgeEnabled;
    EnableWindow(GetDlgItem(w,DigestId),digestReady);
    EnableWindow(GetDlgItem(w,SitesId),digestReady);
    SendDlgItemMessageW(w,MouseBridgeId,BM_SETCHECK,mouseRequested?BST_CHECKED:BST_UNCHECKED,0);
    EnableWindow(GetDlgItem(w,MouseBridgeId),mouseRequested||(!state.capturing&&!state.drawingCostActive&&!inputBusy));
    SendDlgItemMessageW(w,TipId,BM_SETCHECK,state.tipEnabled?BST_CHECKED:BST_UNCHECKED,0);
    EnableWindow(GetDlgItem(w,TipId),state.tipEnabled||(!state.capturing&&!state.drawingCostActive));
    wchar_t tipText[240]{},tipPrevious[240]{};
    _snwprintf_s(tipText,_countof(tipText),_TRUNCATE,L"笔尖：%s；轮廓 %u × %u；展示 %llu 次，生成 %llu 次。",state.tipEnabled?(state.tipReady?L"已接管":L"等待或原生回退"):L"关闭",state.tipWidth,state.tipHeight,state.tipReplaced,state.tipBuilds);
    GetDlgItemTextW(w,TipStatusId,tipPrevious,_countof(tipPrevious));if(std::wcscmp(tipText,tipPrevious))SetDlgItemTextW(w,TipStatusId,tipText);
    EnableWindow(GetDlgItem(w,InputStartId),!state.mouseBridgeEnabled&&!inputBusy&&!state.drawingCostActive&&!state.capturing);
    EnableWindow(GetDlgItem(w,InputStopId),inputBusy&&!state.inputContinuous);
    const wchar_t* phases[]={L"未开始",L"准备中",L"记录中",L"正在排空保存",L"记录已保存",L"记录异常"};
    wchar_t inputText[240]{},inputPrevious[240]{};
    if(state.canvasArchiveActive)
        _snwprintf_s(inputText,_countof(inputText),_TRUNCATE,L"补画已停止，同一画布继续记录鼠标路径（最长 15 秒）\r\n轨迹 %llu 个输入点，已完整记录 %llu 笔。",state.canvasArchivePoints,state.canvasArchiveStrokes);
    else if(state.canvasArchiveSaved&&!state.mouseBridgeEnabled)
        _snwprintf_s(inputText,_countof(inputText),_TRUNCATE,L"画布轨迹记录已保存，%llu 个输入点，完整笔划 %llu%s\r\n宿主已确认松键 %llu 次。%s",state.canvasArchivePoints,state.canvasArchiveStrokes,
                   state.canvasArchiveOpenStroke?L"，末笔未结束":L"",state.currentStopKnown?state.stopConfirmedUps:state.mouseBridgeUps,
                   state.canvasArchiveStopReason==static_cast<unsigned>(BrushLabInput::ArchiveStop::Capacity)?L"轨迹达到容量上限。":L"");
    else if(state.canvasArchiveRequested&&state.canvasArchiveStopReason==static_cast<unsigned>(BrushLabInput::ArchiveStop::WriteFailed))
        wcsncpy_s(inputText,_countof(inputText),L"画布轨迹写入失败。",_TRUNCATE);
    else if(state.inputContinuous&&state.canvasArchiveRequested&&!state.canvasArchiveArmed&&state.mouseBridgeEnabled)
        _snwprintf_s(inputText,_countof(inputText),_TRUNCATE,L"持续鼠标：%s，缓冲记录 %llu\r\n当前画布的独立轨迹记录不可用。",phases[state.inputPhase<6?state.inputPhase:5],state.inputBuffered);
    else if(state.inputContinuous)_snwprintf_s(inputText,_countof(inputText),_TRUNCATE,L"持续鼠标：%s；缓冲记录 %llu（含控制边界）\r\n已回收 %llu；源首段%s；界面诊断%s。",phases[state.inputPhase<6?state.inputPhase:5],state.inputBuffered,state.inputReleased,state.inputEvidenceTruncated?L"已截断":L"未截断",state.inputDiagnosticTruncated?L"已截断":L"未截断");
    else _snwprintf_s(inputText,_countof(inputText),_TRUNCATE,L"输入与笔尖：%s；剩余约 %u 秒；错误 %u\r\n早期事件 %llu；宿主消息 %llu；笔样本 %llu；光标资源 %llu。",phases[state.inputPhase<6?state.inputPhase:5],state.inputSeconds,state.inputError,state.inputEarly,state.inputRemoved,state.inputPen,state.inputResources);
    GetDlgItemTextW(w,InputStatusId,inputPrevious,_countof(inputPrevious));if(std::wcscmp(inputText,inputPrevious))SetDlgItemTextW(w,InputStatusId,inputText);
    EnableWindow(GetDlgItem(w,DrawingCostId),!inputBusy&&!state.drawingCostActive&&!state.capturing);
    SendDlgItemMessageW(w,OwnedCpuId,BM_SETCHECK,state.ownedCpuEnabled?BST_CHECKED:BST_UNCHECKED,0);
    SendDlgItemMessageW(w,GpuVramId,BM_SETCHECK,state.vramHostEnabled?BST_CHECKED:BST_UNCHECKED,0);
    SendDlgItemMessageW(w,RegionTailId,BM_SETCHECK,state.regionTailEnabled?BST_CHECKED:BST_UNCHECKED,0);
    {
        const wchar_t* mipText=(state.vramMipmapMode==2u)?L"笔尖采样：类 PS 清晰":
                               (state.vramMipmapMode==1u)?L"笔尖采样：Mipmap 加速":
                                                          L"笔尖采样：0-LSB 精确";
        wchar_t mipPrev[64]{};
        GetDlgItemTextW(w,VramMipmapId,mipPrev,_countof(mipPrev));
        if(std::wcscmp(mipPrev,mipText))SetDlgItemTextW(w,VramMipmapId,mipText);
    }
    {
        const wchar_t* nmText=(state.naturalMediaMode==3u)?L"自然介质：全部开启":
                              (state.naturalMediaMode==2u)?L"自然介质：湿边+纸纹":
                              (state.naturalMediaMode==1u)?L"自然介质：OKLab 混色":
                                                           L"自然介质：关 (0-LSB)";
        wchar_t nmPrev[64]{};
        GetDlgItemTextW(w,NaturalMediaId,nmPrev,_countof(nmPrev));
        if(std::wcscmp(nmPrev,nmText))SetDlgItemTextW(w,NaturalMediaId,nmText);
    }
    SendDlgItemMessageW(w,PredictiveStrokeId,BM_SETCHECK,state.predictiveStrokeEnabled?BST_CHECKED:BST_UNCHECKED,0);
    SendDlgItemMessageW(w,OverflowHudId,BM_SETCHECK,state.overflowHudEnabled?BST_CHECKED:BST_UNCHECKED,0);
    SendDlgItemMessageW(w,AutoSpacingId,BM_SETCHECK,state.autoSpacingEnabled?BST_CHECKED:BST_UNCHECKED,0);
    EnableWindow(GetDlgItem(w,InkSampleId),state.ownedCpuEnabled&&state.inkSampleCanArm);
    const wchar_t* inkText=state.inkSampleStatus[0]?state.inkSampleStatus:L"有墨小批：未取样";
    wchar_t previousInk[240]{};
    GetDlgItemTextW(w,InkStatusId,previousInk,_countof(previousInk));
    if(std::wcscmp(previousInk,inkText))SetDlgItemTextW(w,InkStatusId,inkText);
    SendDlgItemMessageW(w,DrawingId,BM_SETCHECK,state.drawingOptimizationEnabled?BST_CHECKED:BST_UNCHECKED,0);
    SendDlgItemMessageW(w,CostId,BM_SETCHECK,state.costObservationEnabled?BST_CHECKED:BST_UNCHECKED,0);EnableWindow(GetDlgItem(w,CostId),!state.capturing);
    SendDlgItemMessageW(w,OptimizeId,BM_SETCHECK,state.optimizationEnabled?BST_CHECKED:BST_UNCHECKED,0);
    SendDlgItemMessageW(w,PacingId,BM_SETCHECK,state.pacingEnabled?BST_CHECKED:BST_UNCHECKED,0);
    SendDlgItemMessageW(w,DragId,BM_SETCHECK,state.dragOptimizationEnabled?BST_CHECKED:BST_UNCHECKED,0);
    SendDlgItemMessageW(w,PreviewId,BM_SETCHECK,state.previewQueueOptimizationEnabled?BST_CHECKED:BST_UNCHECKED,0);
    SendDlgItemMessageW(w,EnableId,BM_SETCHECK,state.enabled?BST_CHECKED:BST_UNCHECKED,0);
    const bool canStart=(state.enabled||state.optimizationEnabled||state.pacingEnabled||state.dragOptimizationEnabled||state.previewQueueOptimizationEnabled||state.drawingOptimizationEnabled)&&!inputBusy&&!state.capturing&&!state.drawingCostActive;
    EnableWindow(GetDlgItem(w,StartId),canStart);
    EnableWindow(GetDlgItem(w,CompareId),canStart);
    EnableWindow(GetDlgItem(w,DragCompareId),canStart);
    EnableWindow(GetDlgItem(w,PreviewCompareId),canStart);
    EnableWindow(GetDlgItem(w,StopId),state.capturing);
    // Preparation may call an original entry while it is still unhooked. Do not
    // install experimental hooks during that call; native host input stays live.
    const bool preparingGpu=state.gpuPreparationPhase==1;
    const int alwaysEnabledActions[]={EnableId,OptimizeId,PacingId,DragId,PreviewId,
        DrawingId,OwnedCpuId,GpuVramId,RegionTailId,VramMipmapId,NaturalMediaId,PredictiveStrokeId,
        OverflowHudId,AutoSpacingId,OwnedSaveId};
    for(int id:alwaysEnabledActions)EnableWindow(GetDlgItem(w,id),!preparingGpu);
    if(preparingGpu){
        // These controls already regain their original enable predicates above.
        const int guardedActions[]={AutoDrawId,StartId,CompareId,DragCompareId,PreviewCompareId,
            CostId,DrawingCostId,InputStartId,TipId,MouseBridgeId,DigestId,SitesId,InkSampleId,
            GpuPreparationId
#ifdef BRUSHLAB_DOCUMENT_REGISTRY_EXPERIMENT
            ,DocumentInspectId
#endif
#ifdef BRUSHLAB_DOCUMENT_ROUTE_EXPERIMENT
            ,DocumentRouteId
#endif
#ifdef BRUSHLAB_TAB_DELIVERY_EXPERIMENT
            ,TabDelayId
#endif
        };
        for(int id:guardedActions)EnableWindow(GetDlgItem(w,id),FALSE);
    }
    wchar_t heading[1600]{},text[2800]{};
    _snwprintf_s(heading,_countof(heading),_TRUNCATE,L"悬停去重：%s；展示节拍：%s；组合拖动去重：%s。\r\n观测：%s；累计省略 / 请求入口：%llu / %llu（转交 %llu）\r\n组合拖动候选 %llu；相同 %llu；省略 %llu；转交 %llu。\r\n节拍累计延后 %llu；提交调用 %llu；待提交 %llu。\r\n已记录最长等待：%llu 微秒。",state.optimizationEnabled?L"开":L"关",state.pacingEnabled?L"开":L"关",state.dragOptimizationEnabled?L"开":L"关",state.enabled?L"开":L"关",state.suppressedInvalidations,state.attemptedInvalidations,state.forwardedInvalidations,state.dragEligibleInvalidations,state.dragEqualInvalidations,state.dragSuppressedInvalidations,state.dragForwardedInvalidations,state.deferredInvalidations,state.flushedInvalidationCalls,state.pendingInvalidations,state.maxPendingAgeMicroseconds);
    wchar_t queueText[400]{};_snwprintf_s(queueText,_countof(queueText),_TRUNCATE,L"\r\n预览队列：%s；入队 %llu；启动 %llu；取消 %llu。\r\n延后启动 %llu；边界提交 %llu（不跨消息等待）。",state.previewQueueOptimizationEnabled?L"开":L"关",state.previewEnqueues,state.previewNativeStarts,state.previewCancels,state.previewDeferredStarts,state.previewQueueFlushes);wcsncat_s(heading,_countof(heading),queueText,_TRUNCATE);
    wchar_t drawText[400]{};_snwprintf_s(drawText,_countof(drawText),_TRUNCATE,L"\r\n绘制加速：%s；接受行 %llu / %llu；查表行 %llu。",state.drawingOptimizationEnabled?L"开":L"关",state.drawingAccepted,state.drawingCalls,state.drawingLookupRows);wcsncat_s(heading,_countof(heading),drawText,_TRUNCATE);
    if(state.paperStepPixels||state.deferredZeroPixels){
        wchar_t paperText[160]{};
        _snwprintf_s(paperText,_countof(paperText),_TRUNCATE,L"\r\n纸纹步进已处理 %llu 行、%llu 像素，零覆盖省查色 %llu 次。",state.paperStepRows,state.paperStepPixels,state.deferredZeroPixels);
        wcsncat_s(heading,_countof(heading),paperText,_TRUNCATE);
    }
    wchar_t ownedText[280]{};_snwprintf_s(ownedText,_countof(ownedText),_TRUNCATE,L"\r\nCPU并行：%s；GPU显存：%s；完成批次 %llu / %llu；像素 %llu；快照 %llu。笔尖重试命中 %llu / %llu，处理 %llu 像素。",state.ownedCpuEnabled?L"开":L"关",state.vramHostEnabled?L"开":L"关",state.ownedCpuAccepted,state.ownedCpuCalls,state.ownedCpuPixels,state.ownedCpuSnapshots,state.retryHits,state.retryAttempts,state.retryRecoveredPixels);wcsncat_s(heading,_countof(heading),ownedText,_TRUNCATE);
    wchar_t tailText[180]{};_snwprintf_s(tailText,_countof(tailText),_TRUNCATE,L"\r\n行尾批次：%s；候选 %llu；接受 %llu；回退 %llu。",state.regionTailEnabled?L"开":L"关",state.regionTailAttempts,state.regionTailAccepted,state.regionTailRefused);wcsncat_s(heading,_countof(heading),tailText,_TRUNCATE);
    wchar_t bridgeText[240]{};_snwprintf_s(bridgeText,_countof(bridgeText),_TRUNCATE,L"\r\n鼠标接入：%s；原点 %llu，补交 %llu，完成 %llu，松键 %llu；状态 %u。",state.mouseBridgeFailed?L"已拒绝":(state.mouseBridgeEnabled?(state.mouseBridgePendingStop?L"完成后停用":L"开"):L"关"),state.mouseBridgeMatched,state.mouseBridgeAdded,state.mouseBridgeCompleted,state.mouseBridgeUps,state.mouseBridgeReason);wcsncat_s(heading,_countof(heading),bridgeText,_TRUNCATE);
    if(state.mouseBridgeSaveFailed)wcsncat_s(heading,_countof(heading),L"\r\n鼠标诊断保存失败，将重试；不会清除未保存记录。",_TRUNCATE);
    else if(state.mouseBridgeSavePending)wcsncat_s(heading,_countof(heading),L"\r\n鼠标诊断正在等待安全保存。",_TRUNCATE);
    const auto& release=state.confirmedMouseRelease;
    if(state.mouseBridgeEnabled && !state.mouseBridgeFailed && release.session &&
       release.session==state.inputSession && release.canvas && release.downSequence &&
       release.upSequence>release.downSequence) {
        wchar_t releaseText[160]{};
        _snwprintf_s(releaseText,_countof(releaseText),_TRUNCATE,L"\r\n已确认松笔　会话 %llu　画布 %llu　按下序号 %llu　松开序号 %llu",
                   release.session,static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(release.canvas)),
                   release.downSequence,release.upSequence);
        wcsncat_s(heading,_countof(heading),releaseText,_TRUNCATE);
        if(state.releaseWindowReturnQpc){
            _snwprintf_s(releaseText,_countof(releaseText),_TRUNCATE,L"\r\n松笔窗口已返回　会话 %llu　松开序号 %llu　返回时钟 %llu",
                       release.session,release.upSequence,state.releaseWindowReturnQpc);
            wcsncat_s(heading,_countof(heading),releaseText,_TRUNCATE);
        }
    }
    if(state.drawingCostActive){wchar_t costText[100]{};_snwprintf_s(costText,_countof(costText),_TRUNCATE,L"\r\n绘制成本记录剩余约 %u 秒，结束后自动保存。",state.drawingCostSeconds);wcsncat_s(heading,_countof(heading),costText,_TRUNCATE);}
    if(state.capturing)_snwprintf_s(text,_countof(text),_TRUNCATE,L"%s\r\n测试剩余约 %u 秒。请等待自动停止，勿提前关闭。\r\n当前阶段 / 状态：%s\r\n输出：%s",heading,state.secondsRemaining,state.message,state.outputDirectory);
    else {
        wchar_t continuousText[256]{};const wchar_t* current=state.message;
        if(state.inputContinuous||state.mouseBridgeEnabled||state.mouseBridgeFailed||state.mouseBridgeStopReason[0]){ContinuousStatus(state,continuousText);current=continuousText;}
        if(firstMouseNotice&&!state.mouseBridgeEnabled&&!state.canvasArchiveActive&&
           !(state.inputPhase>=1&&state.inputPhase<=3))current=firstMouseNotice;
        _snwprintf_s(text,_countof(text),_TRUNCATE,L"%s\r\n当前阶段 / 状态：%s\r\n已保存记录：%llu",heading,current,state.completedCaptures);
    }
    wchar_t previous[2800]{};GetDlgItemTextW(w,StatusId,previous,_countof(previous));
    if(std::wcscmp(previous,text))SetDlgItemTextW(w,StatusId,text);
    wchar_t brief[768]{},current[256]{},oldBrief[768]{};
    if(closePending)wcsncpy_s(current,_countof(current),L"等待当前笔划完成后关闭；请正常松键。",_TRUNCATE);
    else if(state.inputContinuous||state.mouseBridgeEnabled||state.mouseBridgeFailed||state.mouseBridgeStopReason[0])ContinuousStatus(state,current);
    else if(firstMouseNotice)wcsncpy_s(current,_countof(current),firstMouseNotice,_TRUNCATE);
    else if(inputBusy||state.inputError||state.inputPhase==5)_snwprintf_s(current,_countof(current),_TRUNCATE,L"输入记录：%s；错误 %u。",phases[state.inputPhase<6?state.inputPhase:5],state.inputError);
    else wcsncpy_s(current,_countof(current),L"按需开启实验功能；观测与记录不影响开关使用。",_TRUNCATE);
    if(state.capturing)_snwprintf_s(brief,_countof(brief),_TRUNCATE,L"%s\r\n对比 / 记录剩余约 %u 秒。%s",current,state.secondsRemaining,state.message);
    else if(state.drawingCostActive)_snwprintf_s(brief,_countof(brief),_TRUNCATE,L"%s\r\n绘制成本记录剩余约 %u 秒。",current,state.drawingCostSeconds);
    else _snwprintf_s(brief,_countof(brief),_TRUNCATE,L"%s\r\n笔尖：%s。%s",current,state.tipEnabled?(state.tipReady?L"已接管":L"等待或原生回退"):L"原生",state.message);
    GetDlgItemTextW(w,SummaryId,oldBrief,_countof(oldBrief));
    if(std::wcscmp(brief,oldBrief))SetDlgItemTextW(w,SummaryId,brief);
}
void Layout(HWND w){
    if(viewport.laying)return;
    viewport.laying=true;
    RECT client{};GetClientRect(w,&client);
    int contentHeight=CompactHeight,gpuPreparationTop=0;
    if(advancedExpanded){
        contentHeight=1334;
#ifdef BRUSHLAB_TAB_DELIVERY_EXPERIMENT
        contentHeight=1464;
#endif
#ifdef BRUSHLAB_DOCUMENT_ROUTE_EXPERIMENT
        contentHeight=1580;
#endif
        gpuPreparationTop=contentHeight;contentHeight+=82;
    }
    auto range=[&](int bar,int extent,int page,int& position){
        position=Clamp(position,0,extent>page?extent-page:0);
        SCROLLINFO info{sizeof info,SIF_RANGE|SIF_PAGE|SIF_POS|SIF_DISABLENOSCROLL,0,extent-1,
                        static_cast<UINT>(page>0?page:0),position,0};
        SetScrollInfo(w,bar,&info,TRUE);
    };
    range(SB_HORZ,Scale(w,490),client.right,viewport.x);
    range(SB_VERT,Scale(w,contentHeight),client.bottom,viewport.y);
    auto move=[&](int id,int x,int y,int width,int height){
        if(y>=414)y+=180;
        MoveWindow(GetDlgItem(w,id),Scale(w,x)-viewport.x,Scale(w,y)-viewport.y,Scale(w,width),Scale(w,height),TRUE);
    };
    move(DrawingHeadingId,18,12,452,22);
    move(MouseBridgeId,18,38,220,28);move(TipId,250,38,220,28);
#ifdef BRUSHLAB_DOCUMENT_ROUTE_EXPERIMENT
    move(DocumentRouteId,18,70,220,28);
#endif
    move(OwnedCpuId,250,70,220,28);move(DrawingId,18,102,220,28);move(RegionTailId,250,102,220,28);
    move(HoverHeadingId,18,142,452,22);
    move(OptimizeId,18,168,220,28);move(PacingId,250,168,220,28);
    move(DragId,18,200,220,28);move(PreviewId,250,200,220,28);
    move(SummaryId,18,244,452,66);move(CommonNoteId,18,318,452,36);
    MoveWindow(GetDlgItem(w,GpuVramId),Scale(w,18)-viewport.x,Scale(w,362)-viewport.y,Scale(w,220),Scale(w,28),TRUE);
    MoveWindow(GetDlgItem(w,VramMipmapId),Scale(w,250)-viewport.x,Scale(w,362)-viewport.y,Scale(w,220),Scale(w,28),TRUE);
    MoveWindow(GetDlgItem(w,NaturalMediaId),Scale(w,18)-viewport.x,Scale(w,396)-viewport.y,Scale(w,220),Scale(w,28),TRUE);
    MoveWindow(GetDlgItem(w,PredictiveStrokeId),Scale(w,250)-viewport.x,Scale(w,396)-viewport.y,Scale(w,220),Scale(w,28),TRUE);
    MoveWindow(GetDlgItem(w,OverflowHudId),Scale(w,18)-viewport.x,Scale(w,430)-viewport.y,Scale(w,220),Scale(w,28),TRUE);
    MoveWindow(GetDlgItem(w,AutoSpacingId),Scale(w,250)-viewport.x,Scale(w,430)-viewport.y,Scale(w,220),Scale(w,28),TRUE);
    MoveWindow(GetDlgItem(w,AdvancedId),Scale(w,18)-viewport.x,Scale(w,464)-viewport.y,Scale(w,220),Scale(w,28),TRUE);
    const int diagnosticIds[]={AutoDrawId,AutoDrawStatusId,GpuPreparationId,GpuPreparationStatusId,EnableId,StartId,StopId,StatusId,NoteId,CompareId,DragCompareId,
        PreviewCompareId,CostId,OwnedSaveId,DrawingCostId,InputStartId,InputStopId,InputStatusId,
        TipStatusId,DigestId,DigestStatusId,SitesId,SitesHintId,SitesEditId,InkSampleId,InkStatusId
#ifdef BRUSHLAB_DOCUMENT_REGISTRY_EXPERIMENT
        ,DocumentInspectId
#endif
#ifdef BRUSHLAB_TAB_DELIVERY_EXPERIMENT
        ,TabDelayId,TabDelayStatusId
#endif
#ifdef BRUSHLAB_DOCUMENT_ROUTE_EXPERIMENT
        ,DocumentRouteStatusId
#endif
    };
    for(int id:diagnosticIds)ShowWindow(GetDlgItem(w,id),advancedExpanded?SW_SHOW:SW_HIDE);
    MoveWindow(GetDlgItem(w,AutoDrawId),Scale(w,18)-viewport.x,Scale(w,518)-viewport.y,Scale(w,452),Scale(w,28),TRUE);
    MoveWindow(GetDlgItem(w,AutoDrawStatusId),Scale(w,18)-viewport.x,Scale(w,550)-viewport.y,Scale(w,452),Scale(w,36),TRUE);
    move(InputStartId,18,414,168,30);move(InputStopId,196,414,110,30);
#ifdef BRUSHLAB_DOCUMENT_REGISTRY_EXPERIMENT
    move(DocumentInspectId,316,414,154,30);
#endif
    move(InputStatusId,18,450,452,44);move(TipStatusId,18,496,452,24);
    move(EnableId,18,530,452,28);move(CostId,18,560,452,28);
    move(CompareId,18,598,220,30);move(DragCompareId,250,598,220,30);
    move(PreviewCompareId,18,636,220,30);move(InkSampleId,250,636,220,30);
    move(StartId,18,674,220,30);move(StopId,250,674,220,30);
    move(OwnedSaveId,18,712,220,30);move(DrawingCostId,250,712,220,30);
    move(InkStatusId,18,750,452,24);
    move(StatusId,18,784,452,156);
    move(DigestId,18,952,342,30);move(SitesId,374,952,96,30);
    move(NoteId,18,994,452,144);move(DigestStatusId,18,994,452,144);
    move(SitesHintId,18,784,452,24);move(SitesEditId,18,816,452,124);
#ifdef BRUSHLAB_TAB_DELIVERY_EXPERIMENT
    move(TabDelayId,18,1154,452,28);move(TabDelayStatusId,18,1188,452,86);
#endif
#ifdef BRUSHLAB_DOCUMENT_ROUTE_EXPERIMENT
    move(DocumentRouteStatusId,18,1284,452,104);
#endif
    // Append preparation to diagnostics without moving existing controls.
    MoveWindow(GetDlgItem(w,GpuPreparationId),Scale(w,18)-viewport.x,Scale(w,gpuPreparationTop)-viewport.y,Scale(w,220),Scale(w,30),TRUE);
    MoveWindow(GetDlgItem(w,GpuPreparationStatusId),Scale(w,18)-viewport.x,Scale(w,gpuPreparationTop+36)-viewport.y,Scale(w,452),Scale(w,36),TRUE);
    // Do not steal focus while resizing or updating DPI.
    const bool editing=SendDlgItemMessageW(w,SitesId,BM_GETCHECK,0,0)==BST_CHECKED;
    ShowWindow(GetDlgItem(w,SitesHintId),advancedExpanded&&editing?SW_SHOW:SW_HIDE);
    ShowWindow(GetDlgItem(w,SitesEditId),advancedExpanded&&editing?SW_SHOW:SW_HIDE);
    ShowWindow(GetDlgItem(w,StatusId),advancedExpanded&&!editing?SW_SHOW:SW_HIDE);
    const bool hasResult=BrushLabLayerDigest::request.status[0]!=0;
    ShowWindow(GetDlgItem(w,DigestStatusId),advancedExpanded&&!editing&&hasResult?SW_SHOW:SW_HIDE);
    ShowWindow(GetDlgItem(w,NoteId),advancedExpanded&&!editing&&!hasResult?SW_SHOW:SW_HIDE);
    viewport.laying=false;
}
void ToggleAdvanced(HWND w){
    advancedExpanded=!advancedExpanded;viewport.x=viewport.y=viewport.wheel=0;
    SetDlgItemTextW(w,AdvancedId,advancedExpanded?L"收起诊断与对比 ▲":L"诊断与对比 ▼");
    const auto state=BrushLabRuntime::Status();
    // A capture binds the actual panel rectangle. Keep that identity intact;
    // the existing viewport provides access to expanded contents without resizing.
    const bool keepFrame=firstMousePending||firstMouseProcessing||closePending||
        (state.inputPhase>=1&&state.inputPhase<=3)||state.canvasArchiveActive||
        state.mouseBridgeEnabled||state.mouseBridgeSavePending||state.mouseBridgeSaveFailed||
        state.capturing||state.drawingCostActive;
    if(!keepFrame){
        RECT actual{};GetWindowRect(w,&actual);
        RECT size{0,0,Scale(w,490),Scale(w,advancedExpanded?ExpandedHeight:CompactHeight)};
        AdjustWindowRectExForDpi(&size,static_cast<DWORD>(GetWindowLongPtrW(w,GWL_STYLE)),FALSE,
                                static_cast<DWORD>(GetWindowLongPtrW(w,GWL_EXSTYLE)),WindowDpi(w));
        actual.right=actual.left+size.right-size.left;
        actual.bottom=actual.top+size.bottom-size.top;
        FitWindow(w,actual);
    }
    Layout(w);
}
bool StartMouseFromPanel(HWND w) noexcept {
    const bool started=BrushLabRuntime::SetMouseBridge(true,w);
    if(started&&w==panel&&!closePending){
        nextGestureFrom=BrushLabRuntime::Status().inputSession;
        BrushLabRuntime::ReportNextMouseSession(nextGestureFrom,L"armed");
    }
    return started;
}
void CancelFreshSavedRoute(HWND w,const BrushLabRuntime::SavedMouseStart& fresh) noexcept {
#ifdef BRUSHLAB_DOCUMENT_ROUTE_EXPERIMENT
    BrushLabDocumentWindow::CaptureBinding actual{};
    if(fresh.routeRequested&&!fresh.routeCaptureSession&&fresh.routeSerial&&
       BrushLabDocumentWindow::ReadCaptureBinding(w,actual)&&actual.requested&&!actual.captureSession&&
       actual.serial==fresh.routeSerial&&actual.generation==fresh.routeGeneration&&
       actual.panel==fresh.panel&&actual.root==fresh.root&&actual.owner==fresh.owner)
        BrushLabRuntime::SetDocumentRoute(false,w);
#else
    (void)w;(void)fresh;
#endif
}
void FinishSavedMouseStart(HWND w,UINT_PTR ticket) noexcept {
    firstMouseProcessing=true;
    const auto before=savedMouseStart;auto ready=before;
    const auto root=firstMouseRoot;
    const auto ticketLive=[&]() noexcept {
        return ticket==firstMousePending&&w==panel&&!closePending&&IsWindow(w)&&
            firstMouseRoot==root&&BrushLabInput::RootOwner(w)==root&&
            SendDlgItemMessageW(w,MouseBridgeId,BM_GETCHECK,0,0)==BST_CHECKED;
    };
    const auto valid=[&]() noexcept {
        return ticketLive()&&BrushLabRuntime::SavedMouseStartCurrent(ready,w);
    };
    bool refreshed=false;
    bool okay=valid()&&(GetForegroundWindow()==w||GetForegroundWindow()==root);
    if(okay&&GetForegroundWindow()!=root)okay=SetForegroundWindow(root)!=FALSE;
    if(okay)okay=valid()&&GetForegroundWindow()==root;
    if(okay&&before.routeRequested&&before.routeCaptureSession){
        const bool prepared=BrushLabRuntime::SetDocumentRoute(true,w);
#ifdef BRUSHLAB_DOCUMENT_ROUTE_EXPERIMENT
        // Prepare publishes current as its last action. SetDocumentRoute then
        // only copies status text. Read the raw binding immediately, before
        // any admission/Refresh query; serial arithmetic is not ownership.
        BrushLabDocumentWindow::CaptureBinding fresh{};
        const bool ownFresh=prepared&&BrushLabDocumentWindow::ReadCaptureBinding(w,fresh)&&
            fresh.serial&&fresh.serial!=before.routeSerial&&fresh.generation&&
            fresh.generation!=before.routeGeneration&&!fresh.captureSession&&fresh.requested&&
            fresh.panel==before.panel&&fresh.root==before.root&&fresh.owner==before.owner;
        if(ownFresh){
            ready=before;ready.routeSerial=fresh.serial;ready.routeGeneration=fresh.generation;
            ready.routeCaptureSession=fresh.captureSession;ready.routeRequested=fresh.requested;
            ready.routePanel=fresh.panel;refreshed=true;
        }
#else
        const bool ownFresh=false;(void)prepared;
#endif
        okay=ownFresh&&valid()&&GetForegroundWindow()==root;
    }
    if(okay)okay=valid()&&GetForegroundWindow()==root;
    if(ticket==firstMousePending){
        CancelFirstMouseStart(); // one manual request, consumed before Start can reenter
        firstMouseNotice=okay?nullptr:L"重新启用未完成：原会话、登记或窗口状态已变化；请等待保存并重新勾选。";
        if(okay){
            const bool started=StartMouseFromPanel(w);
            BrushLabRuntime::ReportSavedMouseStart(before,ready,refreshed,started);
            if(!started&&refreshed)CancelFreshSavedRoute(w,ready);
        }else BrushLabRuntime::ReportNextMouseSession(before.session,L"saved-panel-activation-refused");
    }
    if(!okay&&refreshed)CancelFreshSavedRoute(w,ready);
    firstMouseProcessing=false;
    if(w==panel&&IsWindow(w))Refresh(w);
}
void FinishFirstMouseStart(HWND w,UINT_PTR ticket) noexcept {
    if(!ticket||ticket!=firstMousePending||firstMouseProcessing)return;
    if(savedMouseStart.session){FinishSavedMouseStart(w,ticket);return;}
    firstMouseProcessing=true;
    const auto root=firstMouseRoot;
    const auto valid=[&]() noexcept {
        return ticket==firstMousePending&&w==panel&&!closePending&&IsWindow(w)&&
            firstMouseRoot==root&&BrushLabInput::RootOwner(w)==root&&
            SendDlgItemMessageW(w,MouseBridgeId,BM_GETCHECK,0,0)==BST_CHECKED&&
            BrushLabRuntime::CanActivateFirstMouseSession(w);
    };
    // This is a posted owner message after the button callback, with no Runtime
    // lock held. Activation may synchronously reenter OFF/close or other commands.
    bool okay=valid()&&GetForegroundWindow()==w;
    if(okay)okay=SetForegroundWindow(root)!=FALSE;
    if(okay)okay=valid()&&GetForegroundWindow()==root;
    if(ticket==firstMousePending){
        CancelFirstMouseStart(); // consume before any startup callback can reenter
        firstMouseNotice=okay?nullptr:L"首次启动未完成：窗口、按键或采集状态已变化；松键后可重新勾选。";
        if(okay)StartMouseFromPanel(w);
        else BrushLabRuntime::ReportNextMouseSession(0,L"first-panel-activation-refused");
    }
    firstMouseProcessing=false;
    if(w==panel&&IsWindow(w))Refresh(w);
}
void TryFinishDeferredCatchup(HWND w,UINT_PTR serial) noexcept {
    if(!deferredCatchupPending||!serial||serial!=deferredCatchupSerial||w!=panel||closePending||!IsWindow(w))return;
    const auto st=BrushLabRuntime::Status();
    if(st.mouseBridgeEnabled){
        CancelDeferredCatchupInternal(w);
        Refresh(w);
        return;
    }
    if(st.capturing||st.drawingCostActive||st.canvasArchiveActive||
       (!st.inputContinuous&&st.inputPhase>=1u&&st.inputPhase<=3u)){
        CancelDeferredCatchupInternal(w);
        BrushLabRuntime::ReportDeferredMouseBridge(L"aborted_busy",st.inputPhase);
        Refresh(w);
        return;
    }
    const bool savedWorkerBusy=(st.inputPhase==4u&&st.inputSession!=0&&!BrushLabRuntime::SavedWorkerReturned(st.inputSession,w));
    const bool waiting=BrushLabRuntime::IsMouseBridgeInsideCallback()||st.mouseBridgeSavePending||st.inputPhase==3u||savedWorkerBusy;
    if(waiting){
        if(deferredCatchupRetries<MaxDeferredCatchupRetries){
            ++deferredCatchupRetries;
            SetTimer(w,DeferredCatchupTimerId,20,nullptr);
            return;
        }
        CancelDeferredCatchupInternal(w);
        BrushLabRuntime::ReportDeferredMouseBridge(L"timeout",st.inputPhase);
        Refresh(w);
        return;
    }
    const unsigned attempts=deferredCatchupRetries;
    deferredCatchupPending=false;
    const bool started=BrushLabRuntime::SetMouseBridge(true,w);
    if(!started&&st.inputPhase==5u&&deferredCatchupRetries<10){
        deferredCatchupPending=true;
        ++deferredCatchupRetries;
        SetTimer(w,DeferredCatchupTimerId,20,nullptr);
        return;
    }
    if(!started)deferredCatchupRetries=0;
    BrushLabRuntime::ReportDeferredMouseBridge(started?L"enabled":L"failed",attempts);
    Refresh(w);
}
LRESULT CALLBACK WindowProc(HWND w,UINT message,WPARAM wp,LPARAM lp){
    if(message==FirstMouseStartMessage){if(!lp)FinishFirstMouseStart(w,static_cast<UINT_PTR>(wp));return 0;}
    if(message==DeferredCatchupMessage){
        if(w==panel&&static_cast<UINT_PTR>(wp)==deferredCatchupSerial){
            if(lp)TryFinishDeferredCatchup(w,static_cast<UINT_PTR>(wp));
            else Refresh(w);
        }
        return 0;
    }
    if(message&&message==SavedReleaseMessage()){
        if(w==panel&&wp&&wp==nextGestureFrom&&!lp&&!closePending){
            BrushLabRuntime::ReportNextMouseSession(nextGestureFrom,L"archive-saved-notice");
            if(BrushLabRuntime::SavedWorkerReturned(nextGestureFrom,w))Refresh(w,true);
            else if(!noticeTimer)noticeTimer=SetTimer(w,0x4000+wp,USER_TIMER_MINIMUM,nullptr);
        }
        return 0;
    }
    switch(message){
    case WM_COPYDATA:{
        LRESULT autoResult=0;
        if(BrushLabAutoDrawControl::HandleCopyData(w,wp,lp,autoResult)){Refresh(w);return autoResult;}
#ifdef BRUSHLAB_TAB_DELIVERY_EXPERIMENT
        const bool accepted=BrushLabTabWindow::Register(w,wp,reinterpret_cast<const COPYDATASTRUCT*>(lp));
        Refresh(w);return accepted?TRUE:FALSE;
#else
        return FALSE;
#endif
    }
    case WM_CREATE:{
        if(!BrushLabPanelLifetime::Bind(w)||!BrushLabAutoDrawControl::Bind(w))return -1;
        closePending=false;Disarm(w);firstMouseNotice=nullptr;viewport={};
        auto instance=reinterpret_cast<LPCREATESTRUCTW>(lp)->hInstance;
        auto child=[&](const wchar_t* type,const wchar_t* text,DWORD style,int id){
            auto c=CreateWindowExW(0,type,text,WS_CHILD|WS_VISIBLE|style,0,0,1,1,w,reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),instance,nullptr);
            if(c){
                SendMessageW(c,WM_SETFONT,reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)),TRUE);
                if(!SetWindowSubclass(c,ChildProc,1,!std::wcscmp(type,L"EDIT"))){DestroyWindow(c);return static_cast<HWND>(nullptr);}
            }
            return c;
        };
        advancedExpanded=false;
        if(!child(L"STATIC",L"绘制与笔尖 · 实验功能",SS_LEFT,DrawingHeadingId)||
           !child(L"STATIC",L"悬停与预览",SS_LEFT,HoverHeadingId)||
           !child(L"EDIT",L"",ES_MULTILINE|ES_READONLY|ES_AUTOVSCROLL|WS_VSCROLL|WS_TABSTOP,SummaryId)||
           !child(L"STATIC",L"持续路径目前仅支持普通鼠标。关闭面板会等待当前笔划完成，随后停用实验功能。",SS_LEFT,CommonNoteId)||
           !child(L"BUTTON",L"诊断与对比 ▼",BS_PUSHBUTTON|WS_TABSTOP,AdvancedId)||
           !child(L"BUTTON",L"GPU 显存加速",BS_AUTOCHECKBOX|WS_TABSTOP,GpuVramId)||
           !child(L"BUTTON",L"笔尖采样：0-LSB 精确",BS_PUSHBUTTON|WS_TABSTOP,VramMipmapId)||
           !child(L"BUTTON",L"自然介质：关 (0-LSB)",BS_PUSHBUTTON|WS_TABSTOP,NaturalMediaId)||
           !child(L"BUTTON",L"1帧预测帽 + 起笔防爆点",BS_AUTOCHECKBOX|WS_TABSTOP,PredictiveStrokeId)||
           !child(L"BUTTON",L"超大缩放轮廓 HUD (Øpx)",BS_AUTOCHECKBOX|WS_TABSTOP,OverflowHudId)||
           !child(L"BUTTON",L"高速大笔刷自适应间距",BS_AUTOCHECKBOX|WS_TABSTOP,AutoSpacingId))return -1;
        if(!child(L"BUTTON",L"自动绘制一次（测试）",BS_AUTOCHECKBOX|WS_TABSTOP,AutoDrawId)||
           !child(L"STATIC",L"自动绘制：测试助手未就绪。",SS_LEFT,AutoDrawStatusId)||
           !child(L"BUTTON",L"准备 GPU 容量",BS_PUSHBUTTON|WS_TABSTOP,GpuPreparationId)||
           !child(L"STATIC",L"GPU 容量：尚未准备。",SS_LEFT,GpuPreparationStatusId)||
           !child(L"BUTTON",L"笔尖跟随（保留原生轮廓）",BS_AUTOCHECKBOX|WS_TABSTOP,TipId)||
           !child(L"STATIC",L"",SS_LEFT,TipStatusId)||
           !child(L"BUTTON",L"记录15秒输入与笔尖",BS_PUSHBUTTON|WS_TABSTOP,InputStartId)||
           !child(L"BUTTON",L"停止输入记录",BS_PUSHBUTTON|WS_TABSTOP,InputStopId)||
           !child(L"STATIC",L"",SS_LEFT,InputStatusId)||
           !child(L"BUTTON",L"鼠标路径 · 松笔后补画",BS_AUTOCHECKBOX|WS_TABSTOP,MouseBridgeId)||
           !child(L"BUTTON",L"CPU 并行加速",BS_AUTOCHECKBOX|WS_TABSTOP,OwnedCpuId)||
           !child(L"BUTTON",L"取样一次有墨小批",BS_PUSHBUTTON|WS_TABSTOP,InkSampleId)||
           !child(L"STATIC",L"有墨小批：未取样",SS_LEFT,InkStatusId)||
           !child(L"BUTTON",L"保存短测状态与任务快照",BS_PUSHBUTTON|WS_TABSTOP,OwnedSaveId)||
           !child(L"BUTTON",L"记录15秒绘制成本",BS_PUSHBUTTON|WS_TABSTOP,DrawingCostId)||
           !child(L"BUTTON",L"高品质绘制加速",BS_AUTOCHECKBOX|WS_TABSTOP,DrawingId)||
           !child(L"BUTTON",L"行尾批次优化",BS_AUTOCHECKBOX|WS_TABSTOP,RegionTailId)||
           !child(L"BUTTON",L"合并悬停重绘",BS_AUTOCHECKBOX|WS_TABSTOP,OptimizeId)||
           !child(L"BUTTON",L"8 ms 展示节拍",BS_AUTOCHECKBOX|WS_TABSTOP,PacingId)||
           !child(L"BUTTON",L"调整笔刷大小去重",BS_AUTOCHECKBOX|WS_TABSTOP,DragId)||
           !child(L"BUTTON",L"合并预览刷新",BS_AUTOCHECKBOX|WS_TABSTOP,PreviewId)||
           !child(L"BUTTON",L"预览成本观测（诊断，无提速功能）",BS_AUTOCHECKBOX|WS_TABSTOP,CostId)||
           !child(L"BUTTON",L"启用悬停/重绘分层观测",BS_AUTOCHECKBOX|WS_TABSTOP,EnableId)||
           !child(L"BUTTON",L"45秒节拍对比",BS_PUSHBUTTON|WS_TABSTOP,CompareId)||
           !child(L"BUTTON",L"45秒组合拖动对比",BS_PUSHBUTTON|WS_TABSTOP,DragCompareId)||
           !child(L"BUTTON",L"45秒预览队列对比",BS_PUSHBUTTON|WS_TABSTOP,PreviewCompareId)||
           !child(L"BUTTON",L"下次从滤镜打开时校验图层",BS_PUSHBUTTON|WS_TABSTOP,DigestId)||
           !child(L"EDIT",BrushLabLayerDigest::request.status,ES_MULTILINE|ES_READONLY|ES_AUTOHSCROLL|WS_HSCROLL|WS_VSCROLL|WS_TABSTOP,DigestStatusId)||
           !child(L"BUTTON",L"取样点",BS_AUTOCHECKBOX|WS_TABSTOP,SitesId)||
           !child(L"STATIC",SitesHint,SS_LEFT,SitesHintId)||
           !child(L"EDIT",L"",ES_MULTILINE|ES_WANTRETURN|ES_AUTOVSCROLL|ES_AUTOHSCROLL|WS_HSCROLL|WS_VSCROLL|WS_BORDER|WS_TABSTOP,SitesEditId)||
           !child(L"BUTTON",L"开始45秒记录",BS_PUSHBUTTON|WS_TABSTOP,StartId)||
           !child(L"BUTTON",L"停止测试",BS_PUSHBUTTON|WS_TABSTOP,StopId)||
           !child(L"EDIT",L"",ES_MULTILINE|ES_READONLY|ES_AUTOVSCROLL|WS_VSCROLL|WS_TABSTOP,StatusId)||
           !child(L"STATIC",L"持续接入目前仅支持普通鼠标。\r\n优化独立开关，无需勾选观测。\r\n预览队列只在同一次消息内合并启动，消费前提交。\r\n所有对比均为：前20秒关，后20秒开，最后5秒恢复。\r\n只切换对应功能；请在两段保持同样活动。\r\n节拍目标8 ms，系统定时器至少约10 ms。\r\nCPU自动记录；完整45秒后自动停止，勿提前关闭。\r\n关闭窗口会先完成当前鼠标笔划，再停用全部功能。",SS_LEFT,NoteId))return -1;
        ShowSiteEditor(w, false);
#ifdef BRUSHLAB_DOCUMENT_REGISTRY_EXPERIMENT
        if(!child(L"BUTTON",L"读取文档映射",BS_PUSHBUTTON|WS_TABSTOP,DocumentInspectId))return -1;
#endif
#ifdef BRUSHLAB_TAB_DELIVERY_EXPERIMENT
        if(!child(L"BUTTON",L"旧版双画布切换实验（诊断）",BS_AUTOCHECKBOX|WS_TABSTOP,TabDelayId)||
           !child(L"EDIT",L"",ES_MULTILINE|ES_READONLY|ES_AUTOHSCROLL|WS_HSCROLL|WS_TABSTOP,TabDelayStatusId))return -1;
#endif
#ifdef BRUSHLAB_DOCUMENT_ROUTE_EXPERIMENT
        if(!child(L"BUTTON",L"保护松笔后的文档切换",BS_AUTOCHECKBOX|WS_TABSTOP,DocumentRouteId)||
           !child(L"EDIT",L"",ES_MULTILINE|ES_READONLY|ES_AUTOHSCROLL|WS_HSCROLL|WS_TABSTOP,DocumentRouteStatusId))return -1;
#endif
        // Native dialog navigation follows child Z order. Match the visible rows,
        // with collapsed diagnostic controls skipped by GetNextDlgTabItem.
        const int navigation[]={MouseBridgeId,TipId,
#ifdef BRUSHLAB_DOCUMENT_ROUTE_EXPERIMENT
            DocumentRouteId,
#endif
            OwnedCpuId,DrawingId,RegionTailId,OptimizeId,PacingId,DragId,PreviewId,SummaryId,
            GpuVramId,VramMipmapId,NaturalMediaId,PredictiveStrokeId,OverflowHudId,AutoSpacingId,AdvancedId,
            AutoDrawId,InputStartId,InputStopId,
#ifdef BRUSHLAB_DOCUMENT_REGISTRY_EXPERIMENT
            DocumentInspectId,
#endif
            EnableId,CostId,CompareId,DragCompareId,PreviewCompareId,InkSampleId,
            StartId,StopId,OwnedSaveId,DrawingCostId,StatusId,SitesHintId,SitesEditId,
            DigestId,SitesId,DigestStatusId,
#ifdef BRUSHLAB_TAB_DELIVERY_EXPERIMENT
            TabDelayId,TabDelayStatusId,
#endif
#ifdef BRUSHLAB_DOCUMENT_ROUTE_EXPERIMENT
            DocumentRouteStatusId,
#endif
            GpuPreparationId,
        };
        for(int id:navigation)SetWindowPos(GetDlgItem(w,id),HWND_BOTTOM,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
        Layout(w);Refresh(w);lastTimerTick=GetTickCount64();SetTimer(w,1,250,nullptr);return 0;
    }
    case WM_COMMAND:
        if(HIWORD(wp)==BN_CLICKED){
            const int id=LOWORD(wp);
            const HWND control=GetDlgItem(w,id);
            if(!control||lp!=reinterpret_cast<LPARAM>(control))return 0;
            if(!IsWindowEnabled(control)){Refresh(w);return 0;}
            // Presentation only: expanding diagnostics must not cancel pending input admission.
            if(id==AdvancedId){ToggleAdvanced(w);return 0;}
            // Recheck at dispatch; stale enabled state or direct WM_COMMAND
            // cannot install hooks during the asynchronous preparation call.
            if(LOWORD(wp)!=StopId&&LOWORD(wp)!=InputStopId&&
               BrushLabRuntime::Status().gpuPreparationPhase==1){Refresh(w);return 0;}
            if(LOWORD(wp)==GpuPreparationId){
                if(!closePending&&!firstMousePending&&!firstMouseProcessing&&!nextGestureFrom&&
                   IsWindowEnabled(GetDlgItem(w,GpuPreparationId)))BrushLabRuntime::StartGpuPreparation(w);
                Refresh(w);return 0;
            }
            if(LOWORD(wp)==AutoDrawId){
                if(!closePending)BrushLabAutoDrawControl::ButtonToggle(w,SendDlgItemMessageW(w,AutoDrawId,BM_GETCHECK,0,0)==BST_CHECKED);
                Refresh(w);return 0;
            }
            if(LOWORD(wp)==StopId||LOWORD(wp)==InputStopId)BrushLabAutoDrawControl::ButtonToggle(w,false);
            CancelFirstMouseStart();firstMouseNotice=nullptr;
#ifdef BRUSHLAB_DOCUMENT_ROUTE_EXPERIMENT
            if(LOWORD(wp)==DocumentRouteId){
                if(!closePending&&IsWindowEnabled(GetDlgItem(w,DocumentRouteId)))
                    BrushLabRuntime::SetDocumentRoute(SendDlgItemMessageW(w,DocumentRouteId,BM_GETCHECK,0,0)==BST_CHECKED,w);
                Refresh(w);return 0;
            }
#endif
#ifdef BRUSHLAB_DOCUMENT_REGISTRY_EXPERIMENT
            if(LOWORD(wp)==DocumentInspectId){
                if(!closePending&&IsWindowEnabled(GetDlgItem(w,DocumentInspectId)))BrushLabRuntime::InspectDocuments(w);
                Refresh(w);return 0;
            }
#endif
#ifdef BRUSHLAB_TAB_DELIVERY_EXPERIMENT
            if(LOWORD(wp)==TabDelayId){
                BrushLabTabWindow::SetEnabled(SendDlgItemMessageW(w,TabDelayId,BM_GETCHECK,0,0)==BST_CHECKED);
                Refresh(w);return 0;
            }
#endif
            if(LOWORD(wp)==InkSampleId){
                if(IsWindowEnabled(GetDlgItem(w,InkSampleId)))BrushLabRuntime::RequestInkSample();
                Refresh(w);
                return 0;
            }
            if(nextGestureFrom)BrushLabRuntime::ReportNextMouseSession(nextGestureFrom,L"disarmed-command",LOWORD(wp));
            Disarm(w);
            if(LOWORD(wp)==SitesId){
                ShowSiteEditor(w, SendDlgItemMessageW(w,SitesId,BM_GETCHECK,0,0)==BST_CHECKED);
                return 0;
            }else if(LOWORD(wp)==DigestId){
                if (!IsWindowEnabled(GetDlgItem(w,DigestId))) return 0;
                BrushLabLayerDigest::Sites sites{};
                if (SendDlgItemMessageW(w,SitesId,BM_GETCHECK,0,0)==BST_CHECKED) {
                    wchar_t coords[BrushLabLayerDigest::MaxSiteText + 1]{};
                    const int length=GetWindowTextLengthW(GetDlgItem(w,SitesEditId));
                    if (length < 0 || length > BrushLabLayerDigest::MaxSiteText ||
                        GetDlgItemTextW(w,SitesEditId,coords,_countof(coords)) != static_cast<UINT>(length) ||
                        !BrushLabLayerDigest::ParseSites(coords,sites)) {
                        SetDlgItemTextW(w,SitesHintId,SitesInputError);
                        if (IsWindowVisible(w)) SetFocus(GetDlgItem(w,SitesEditId));
                        return 0;
                    }
                }
                if (BrushLabLayerDigest::Arm(GetWindow(w,GW_OWNER),GetTickCount64(),sites)) SendMessageW(w,WM_CLOSE,0,0);
                return 0;
            }else if(LOWORD(wp)==TipId){
                BrushLabRuntime::SetTipCursor(SendDlgItemMessageW(w,TipId,BM_GETCHECK,0,0)==BST_CHECKED,w);
            }else if(LOWORD(wp)==MouseBridgeId){
                CancelDeferredCatchupInternal(w);
                const bool on=SendDlgItemMessageW(w,MouseBridgeId,BM_GETCHECK,0,0)==BST_CHECKED;
                const auto state=BrushLabRuntime::Status();
                const auto root=BrushLabInput::RootOwner(w);
                if(on&&state.inputSession&&state.inputPhase==4){
                    BrushLabRuntime::SavedMouseStart saved{};
                    if(!closePending&&!firstMouseProcessing&&
                       (GetForegroundWindow()==w||GetForegroundWindow()==root)&&firstMouseSerial!=UINT_PTR(-1)&&
                       BrushLabRuntime::ReadSavedMouseStart(state.inputSession,w,saved)){
                        firstMousePending=++firstMouseSerial;firstMouseRoot=root;savedMouseStart=saved;
                        firstMouseNotice=L"重新启用：正在核对已保存会话和画布登记，采集尚未开始。";
                        if(!PostMessageW(w,FirstMouseStartMessage,firstMousePending,0)){
                            CancelFirstMouseStart();firstMouseNotice=L"重新启用消息未能排队；可重新勾选。";
                        }
                    }else firstMouseNotice=L"重新启用未完成：请在原面板等待会话退出并松开按键后重试。";
                }else if(on&&!state.inputSession&&GetForegroundWindow()!=root){
                    if(!closePending&&!firstMouseProcessing&&GetForegroundWindow()==w&&
                       BrushLabRuntime::CanActivateFirstMouseSession(w)&&firstMouseSerial!=UINT_PTR(-1)){
                        firstMousePending=++firstMouseSerial;firstMouseRoot=root;
                        firstMouseNotice=L"首次启动：正在切回画布窗口，采集尚未开始。";
                        if(!PostMessageW(w,FirstMouseStartMessage,firstMousePending,0)){
                            CancelFirstMouseStart();firstMouseNotice=L"首次启动消息未能排队；可重新勾选。";
                        }
                    }else firstMouseNotice=L"首次启动未完成：请松开按键，并等待现有操作结束后重新勾选。";
                }else if(on)StartMouseFromPanel(w);
                else {
                    BrushLabRuntime::SetMouseBridge(false,w);
                }
            }else if(LOWORD(wp)==InputStartId){
                BrushLabRuntime::StartInputTrace(w);
            }else if(LOWORD(wp)==InputStopId){
                BrushLabRuntime::StopInputTrace();
            }else if(LOWORD(wp)==OwnedCpuId){
                BrushLabRuntime::SetOwnedCpu(SendDlgItemMessageW(w,OwnedCpuId,BM_GETCHECK,0,0)==BST_CHECKED);
            }else if(LOWORD(wp)==GpuVramId){
                BrushLabRuntime::SetVramHost(SendDlgItemMessageW(w,GpuVramId,BM_GETCHECK,0,0)==BST_CHECKED);
            }else if(LOWORD(wp)==OwnedSaveId){
                BrushLabRuntime::SaveOwnedCpu();
            }else if(LOWORD(wp)==DrawingCostId){
                BrushLabRuntime::StartDrawingCost();
            }else if(LOWORD(wp)==RegionTailId){
                BrushLabRuntime::SetRegionTail(SendDlgItemMessageW(w,RegionTailId,BM_GETCHECK,0,0)==BST_CHECKED);
            }else if(LOWORD(wp)==VramMipmapId){
                const uint8_t nextMode=static_cast<uint8_t>((BrushLabRuntime::Status().vramMipmapMode+1u)%3u);
                BrushLabRuntime::SetVramMipmapMode(nextMode);
            }else if(LOWORD(wp)==NaturalMediaId){
                const uint32_t nextNm=(BrushLabRuntime::Status().naturalMediaMode+1u)&3u;
                BrushLabRuntime::SetNaturalMediaMode(nextNm);
            }else if(LOWORD(wp)==PredictiveStrokeId){
                BrushLabRuntime::SetPredictiveStrokeEnabled(SendDlgItemMessageW(w,PredictiveStrokeId,BM_GETCHECK,0,0)==BST_CHECKED);
            }else if(LOWORD(wp)==OverflowHudId){
                BrushLabRuntime::SetOverflowHudEnabled(SendDlgItemMessageW(w,OverflowHudId,BM_GETCHECK,0,0)==BST_CHECKED);
            }else if(LOWORD(wp)==AutoSpacingId){
                BrushLabRuntime::SetAutoSpacingEnabled(SendDlgItemMessageW(w,AutoSpacingId,BM_GETCHECK,0,0)==BST_CHECKED);
            }else if(LOWORD(wp)==DrawingId){
                BrushLabRuntime::SetDrawingOptimization(SendDlgItemMessageW(w,DrawingId,BM_GETCHECK,0,0)==BST_CHECKED);
            }else if(LOWORD(wp)==OptimizeId){
                BrushLabRuntime::SetOptimization(SendDlgItemMessageW(w,OptimizeId,BM_GETCHECK,0,0)==BST_CHECKED);
            }else if(LOWORD(wp)==PacingId){
                BrushLabRuntime::SetPacing(SendDlgItemMessageW(w,PacingId,BM_GETCHECK,0,0)==BST_CHECKED);
            }else if(LOWORD(wp)==DragId){
                BrushLabRuntime::SetDragOptimization(SendDlgItemMessageW(w,DragId,BM_GETCHECK,0,0)==BST_CHECKED);
            }else if(LOWORD(wp)==PreviewId){
                BrushLabRuntime::SetPreviewQueueOptimization(SendDlgItemMessageW(w,PreviewId,BM_GETCHECK,0,0)==BST_CHECKED);
            }else if(LOWORD(wp)==CostId){
                BrushLabRuntime::SetCostObservation(SendDlgItemMessageW(w,CostId,BM_GETCHECK,0,0)==BST_CHECKED);
            }else if(LOWORD(wp)==EnableId){
                if(SendDlgItemMessageW(w,EnableId,BM_GETCHECK,0,0)==BST_CHECKED)BrushLabRuntime::Enable();else BrushLabRuntime::Disable();
            }else if(LOWORD(wp)==StartId)BrushLabRuntime::StartCapture();
            else if(LOWORD(wp)==CompareId)BrushLabRuntime::StartCapture(true);
            else if(LOWORD(wp)==DragCompareId)BrushLabRuntime::StartCapture(true,true);
            else if(LOWORD(wp)==PreviewCompareId)BrushLabRuntime::StartCapture(true,false,true);
            else if(LOWORD(wp)==StopId)BrushLabRuntime::StopCapture();
            Refresh(w);
        }return 0;
    case WM_TIMER:
        if(wp!=1){
            if(wp==DeferredCatchupTimerId){
                KillTimer(w,DeferredCatchupTimerId);
                TryFinishDeferredCatchup(w,deferredCatchupSerial);
                return 0;
            }
            if(noticeTimer&&wp==noticeTimer){
                KillTimer(w,noticeTimer);noticeTimer=0;
                if(nextGestureFrom&&wp==0x4000+static_cast<UINT_PTR>(nextGestureFrom)&&!closePending){
                    if(BrushLabRuntime::SavedWorkerReturned(nextGestureFrom,w))Refresh(w,true);
                    else if(noticeTimerRetries<MaxNoticeTimerRetries){
                        ++noticeTimerRetries;
                        noticeTimer=SetTimer(w,0x4000+static_cast<UINT_PTR>(nextGestureFrom),USER_TIMER_MINIMUM,nullptr);
                    }
                }
            }
            return 0;
        }
        {
            const ULONGLONG now=GetTickCount64();
            const bool recoveredFromBusy=lastTimerTick&&now>=lastTimerTick&&(now-lastTimerTick)>=1000;
            lastTimerTick=now;
            Refresh(w,true);
            if(recoveredFromBusy)RepaintAll(w);
        }
        if(closePending&&!BrushLabRuntime::Status().mouseBridgeEnabled)BrushLabPanelLifetime::Destroy(w);return 0;
    case WM_ACTIVATE:
        if(LOWORD(wp)!=WA_INACTIVE)RepaintAll(w);
        break;
    case WM_ACTIVATEAPP:
    case WM_SHOWWINDOW:
        if(wp)RepaintAll(w);
        break;
    case WM_EXITSIZEMOVE:
        RepaintAll(w);
        break;
    case WM_SIZE:Layout(w);return 0;
    case WM_VSCROLL:case WM_HSCROLL:{
        if(lp)break; // A child editor's scroll notification is not panel scrolling.
        const bool vertical=message==WM_VSCROLL;const int bar=vertical?SB_VERT:SB_HORZ;
        SCROLLINFO info{sizeof info,SIF_ALL};GetScrollInfo(w,bar,&info);
        int& position=vertical?viewport.y:viewport.x;
        switch(LOWORD(wp)){
        case SB_LINEUP:position-=Scale(w,24);break;
        case SB_LINEDOWN:position+=Scale(w,24);break;
        case SB_PAGEUP:position-=static_cast<int>(info.nPage);break;
        case SB_PAGEDOWN:position+=static_cast<int>(info.nPage);break;
        case SB_THUMBPOSITION:case SB_THUMBTRACK:position=info.nTrackPos;break;
        case SB_TOP:position=0;break;
        case SB_BOTTOM:position=info.nMax;break;
        default:return 0;
        }Layout(w);return 0;
    }
    case WM_MOUSEWHEEL:{
        UINT lines=3;SystemParametersInfoW(SPI_GETWHEELSCROLLLINES,0,&lines,0);
        viewport.wheel+=GET_WHEEL_DELTA_WPARAM(wp);
        const int steps=viewport.wheel/WHEEL_DELTA;viewport.wheel%=WHEEL_DELTA;
        RECT client{};GetClientRect(w,&client);
        const int amount=lines==WHEEL_PAGESCROLL?client.bottom:Scale(w,24)*static_cast<int>(lines);
        viewport.y-=steps*amount;Layout(w);return 0;
    }
    case WM_KEYDOWN:
        if(wp==VK_PRIOR||wp==VK_NEXT||wp==VK_HOME||wp==VK_END){
            const WPARAM code=wp==VK_PRIOR?SB_PAGEUP:wp==VK_NEXT?SB_PAGEDOWN:wp==VK_HOME?SB_TOP:SB_BOTTOM;
            return SendMessageW(w,WM_VSCROLL,code,0);
        }break;
    case WM_DPICHANGED:{
        auto rect=reinterpret_cast<const RECT*>(lp);if(rect)FitWindow(w,*rect);Layout(w);return 0;
    }
    case WM_DISPLAYCHANGE:case WM_SETTINGCHANGE:{
        if(message==WM_SETTINGCHANGE&&wp!=SPI_SETWORKAREA)break;
        RECT rect{};if(GetWindowRect(w,&rect))FitWindow(w,rect);Layout(w);break;
    }
    case WM_CLOSE:
        BrushLabAutoDrawControl::Close(w);
        BrushLabDocumentWindow::Cancel();
        BrushLabTabWindow::Cancel();
        Disarm(w);
        if(settingsManaged&&!closePending){
            ShowWindow(w,SW_HIDE);
            return 0;
        }
        CancelDeferredCatchupInternal(w);
        BrushLabRuntime::SetMouseBridge(false,w);
        if(BrushLabRuntime::Status().mouseBridgeEnabled){closePending=true;Refresh(w);return 0;}
        BrushLabPanelLifetime::Destroy(w);return 0;
    case WM_QUERYENDSESSION:CancelDeferredCatchupInternal(w);BrushLabAutoDrawControl::Close(w);Disarm(w);BrushLabRuntime::DisableAll();return TRUE;
    case WM_DESTROY:CancelDeferredCatchupInternal(w);BrushLabAutoDrawControl::Close(w);Disarm(w);KillTimer(w,1);BrushLabRuntime::DisableAll();return 0;
    case WM_NCDESTROY:CancelDeferredCatchupInternal(w);BrushLabAutoDrawControl::Close(w);if(panel==w)panel=nullptr;closePending=false;settingsManaged=false;lastTimerTick=0;break;
    }
    return DefWindowProcW(w,message,wp,lp);
}
}
bool Show(HWND owner,bool visible) noexcept {
    if(panel&&IsWindow(panel)){
        closePending=false;Refresh(panel);
        if(visible){ShowWindow(panel,SW_SHOWNORMAL);SetForegroundWindow(panel);RepaintAll(panel);}
        return true;
    }
    HMODULE self=nullptr;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,reinterpret_cast<LPCWSTR>(&Show),&self))return false;
    WNDCLASSEXW type{sizeof type};type.lpfnWndProc=WindowProc;type.hInstance=self;type.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    type.hbrBackground=reinterpret_cast<HBRUSH>(COLOR_BTNFACE+1);type.lpszClassName=ClassName;
    if(!RegisterClassExW(&type)&&GetLastError()!=ERROR_CLASS_ALREADY_EXISTS)return false;
    const UINT dpi=WindowDpi(owner);
    constexpr int panelHeight=CompactHeight;
    RECT rect{0,0,MulDiv(490,dpi,96),MulDiv(panelHeight,dpi,96)};
    const DWORD style=WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX|WS_VSCROLL|WS_HSCROLL|WS_CLIPCHILDREN;
    AdjustWindowRectExForDpi(&rect,style,FALSE,WS_EX_TOOLWINDOW,dpi);
    if(!BrushLabPanelLifetime::BeforeCreate(BrushLabInput::RootOwner(owner)))return false;
    panel=CreateWindowExW(WS_EX_TOOLWINDOW,ClassName,L"清漆层实验 · 笔刷性能测试",style,CW_USEDEFAULT,CW_USEDEFAULT,rect.right-rect.left,rect.bottom-rect.top,owner,nullptr,self,nullptr);
    if(!panel)return false;
    RECT actual{};if(GetWindowRect(panel,&actual))FitWindow(panel,actual);
    if(visible){ShowWindow(panel,SW_SHOWNORMAL);UpdateWindow(panel);}return true;
}
HWND EnsureAnchor(HWND owner) noexcept {
    if(!Show(owner,false))return nullptr;
    return (panel&&IsWindow(panel))?panel:nullptr;
}
void SetSettingsManaged(bool managed) noexcept {
    settingsManaged=managed;
}
bool ScheduleDeferredCatchup(HWND anchor,bool enable) noexcept {
    if(!anchor||anchor!=panel||!IsWindow(anchor)||closePending)return false;
    ++deferredCatchupSerial;
    if(deferredCatchupSerial==0)++deferredCatchupSerial;
    KillTimer(anchor,DeferredCatchupTimerId);
    deferredCatchupPending=enable;
    deferredCatchupRetries=0;
    if(!PostMessageW(anchor,DeferredCatchupMessage,deferredCatchupSerial,enable?1:0)){
        deferredCatchupPending=false;
        return false;
    }
    return true;
}
bool HasPendingDeferredCatchup() noexcept {
    return deferredCatchupPending&&panel&&IsWindow(panel)&&!closePending;
}
void CancelDeferredCatchup() noexcept {
    CancelDeferredCatchupInternal(panel);
}
void RefreshIfOpen() noexcept {
    if(panel&&IsWindow(panel)&&IsWindowVisible(panel))Refresh(panel);
}
void Close() noexcept {settingsManaged=false;if(panel&&IsWindow(panel))SendMessageW(panel,WM_CLOSE,0,0);}
#ifdef BRUSHLAB_PANEL_VIEWPORT_TEST
void TestViewport(UINT dpi,const RECT& workArea) noexcept {testDpi=dpi;testWorkArea=workArea;}
#endif
}
