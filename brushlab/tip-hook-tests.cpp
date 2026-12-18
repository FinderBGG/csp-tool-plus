#include <windows.h>
#include <cassert>
#include <cstdio>
#include <vector>
#include <fstream>
#include <thread>
#include "TipCursor.h"
#include "BrushHostProfileV2.h"
namespace BrushLabInputTrace {
unsigned testTipEnables=0,testTipDisables=0;uint64_t testTipReplacements=0;
void TipState(bool on)noexcept{if(on)++testTipEnables;else ++testTipDisables;}
void TipDisplayReplaced()noexcept{++testTipReplacements;}
}
namespace PrivateDesktop {
HWND hit=nullptr,foreground=nullptr;HCURSOR cursor=nullptr;
POINT pos{1000,600};bool shiftDown=false;void(*onHitCallback)()=nullptr;
uint64_t selections=0;
HWND WINAPI Foreground(){return foreground;}
HWND WINAPI Hit(POINT){if(onHitCallback){auto cb=onHitCallback;onHitCallback=nullptr;cb();}return hit;}
SHORT WINAPI Key(int vk){return (shiftDown&&vk==VK_SHIFT)?static_cast<SHORT>(-32768):0;}
BOOL WINAPI Position(LPPOINT p){*p=pos;return TRUE;}
HCURSOR WINAPI Get(){return cursor;}
HCURSOR WINAPI Set(HCURSOR c){++selections;auto old=cursor;cursor=c;return old;}
HCURSOR WINAPI SetWithError(HCURSOR c){auto old=Set(c);SetLastError(902);return old;}
}
// Only the private desktop boundary is substituted. Production hook admission,
// native-field validation, reader copy, cursor resources, and cleanup are used.
#define GetForegroundWindow PrivateDesktop::Foreground
#define WindowFromPoint PrivateDesktop::Hit
#define GetAsyncKeyState PrivateDesktop::Key
#define GetCursor PrivateDesktop::Get
#define GetCursorPos PrivateDesktop::Position
#define SetCursor PrivateDesktop::Set
#include "TipCursor.cpp"
#undef GetForegroundWindow
#undef WindowFromPoint
#undef GetAsyncKeyState
#undef GetCursor
#undef GetCursorPos
#undef SetCursor
using namespace BrushLabTip;
namespace {
unsigned checks=0,blitCalls=0,drawCalls=0,generateCalls=0,invalidateViewCalls=0,constructs=0,destroys=0;
void Check(bool value){++checks;if(!value){printf("failed check %u\n",checks);fflush(stdout);abort();}}
alignas(16) unsigned char selfData[0x200]{},imageData[0x200]{},dcData[64]{},contextData[32]{},viewData[32]{},otherViewData[32]{},rectData[16]{};
uint32_t tintData[3]={0x55555555,0x55555555,0x55555555};
std::vector<uint8_t> alpha;
template<class T>void Put(void* p,size_t off,T v){memcpy(static_cast<uint8_t*>(p)+off,&v,sizeof v);}
void* Construct(void* p,void*){++constructs;return p;}
int Begin(void*,int mode){Check(mode==0);return 1;}
int Seek(void* p,int x,int y){Check(x==0&&y==0);auto cache=static_cast<uint8_t*>(p)+0x38;Put(cache,0x18,alpha.data());Put(cache,0x40,164);Put(cache,0x44,220);Put(cache,0x64,1);Put(cache,0x68,164);return 1;}
void Destroy(void*){++destroys;}
void OriginalBlit(void* dc,int x,int y,int w,int h,void* im,int sx,int sy,int sw,int sh,void* ti,int mode){
    ++blitCalls;Check(dc==dcData&&x==918&&y==490&&w==164&&h==220&&im==imageData&&sx==0&&sy==0&&sw==164&&sh==220&&ti==tintData&&mode==3);
    Check(GetLastError()==777);SetLastError(888);
}
void EmitBlit(){BlitCore(base+0x2d0a9e6,dcData,918,490,164,220,imageData,0,0,164,220,tintData,3);}
unsigned drawMode=0;
void OriginalDraw(void* s,void* c,void* transform,int flag,void* bounds){
    ++drawCalls;Check(s==selfData&&c==contextData&&transform==reinterpret_cast<void*>(0x123)&&flag==71&&bounds==reinterpret_cast<void*>(0x456));Check(GetLastError()==777);
    if(drawMode==1)RaiseException(0xe0429494,0,0,nullptr);
    if(drawMode==2)return;
    if(drawMode==3){drawMode=0;DrawCore(base+0x2d07717,s,c,transform,flag,bounds);return;}
    EmitBlit();
}
void OriginalGenerate(void* s,void* v){++generateCalls;Check(s==selfData&&v==contextData&&GetLastError()==777);Put(selfData,0x1c8,0);SetLastError(889);}
void OriginalInvalidateView(void* v,const void* r){++invalidateViewCalls;Check((v==viewData||v==otherViewData)&&r==rectData);SetLastError(890);}
void CallDraw(uintptr_t caller){SetLastError(777);DrawCore(caller,selfData,contextData,reinterpret_cast<void*>(0x123),71,reinterpret_cast<void*>(0x456));}
bool RaiseDraw(){__try{CallDraw(base+0x2d07717);}__except(GetExceptionCode()==0xe0429494?EXCEPTION_EXECUTE_HANDLER:EXCEPTION_CONTINUE_SEARCH){return true;}return false;}
}
int main(int argc,char** argv){
    Check(argc==2);std::ifstream file(argv[1],std::ios::binary);std::vector<uint8_t> tile((std::istreambuf_iterator<char>(file)),{});Check(tile.size()==327680);
    alpha.resize(164*220);for(unsigned y=0;y<220;++y)memcpy(alpha.data()+y*164,tile.data()+y*256,164);
    WNDCLASSW wc{};wc.lpfnWndProc=DefWindowProcW;wc.hInstance=GetModuleHandleW(nullptr);wc.lpszClassName=L"742DEA58-ED6B-4402-BC11-20DFC6D08040-7BB2F0E3-9D9B-44A7-A305-4E6692276155";
    Check(RegisterClassW(&wc)!=0);auto mainWindow=CreateWindowW(L"STATIC",L"private main",WS_POPUP,0,0,1600,1200,nullptr,nullptr,wc.hInstance,nullptr);Check(mainWindow&&!IsWindowVisible(mainWindow));
    auto canvas=CreateWindowW(wc.lpszClassName,L"private",WS_CHILD|WS_VISIBLE,200,120,1200,900,mainWindow,nullptr,wc.hInstance,nullptr);Check(canvas&&!IsWindowVisible(canvas));
    auto panelWindow=CreateWindowW(L"STATIC",L"private",WS_OVERLAPPED,0,0,20,20,mainWindow,nullptr,wc.hInstance,nullptr);Check(panelWindow&&!IsWindowVisible(panelWindow));
    PrivateDesktop::foreground=mainWindow;PrivateDesktop::hit=canvas;
    std::vector<uint8_t> andBits(128,0xff),xorBits(128,0);auto transparent=CreateCursor(wc.hInstance,0,0,32,32,andBits.data(),xorBits.data());Check(transparent!=nullptr);PrivateDesktop::cursor=transparent;
    base=0x140000000;installed=true;api={Construct,Begin,Seek,Destroy};originalBlit=OriginalBlit;originalDraw=OriginalDraw;originalGenerate=OriginalGenerate;originalInvalidateView=OriginalInvalidateView;
    Put(selfData,0,base+0x46149d0);Put(selfData,0x40,static_cast<void*>(viewData));Put(selfData,0x50,static_cast<void*>(imageData));Put(selfData,0x18,POINT{1000,600});
    Put(imageData,0,base+0x463ced0);Put(imageData,0x60,164);Put(imageData,0x64,220);Put(imageData,0x98,uint32_t(33));Put(dcData,0,base+0x459bdf0);Put(contextData,8,static_cast<void*>(dcData));
    // An initially hidden system cursor must not be mistaken for either of the
    // not-yet-created owned handles. This query performs no resource mutation.
    const bool initialNullRejected=!AcceptBlank(nullptr);
    // Real wrapper ABI: five arguments and every one of twelve blit arguments.
    SetLastError(777);HookDraw(selfData,contextData,reinterpret_cast<void*>(0x123),71,reinterpret_cast<void*>(0x456));Check(blitCalls==1&&GetLastError()==888);
    SetLastError(777);HookBlit(dcData,918,490,164,220,imageData,0,0,164,220,tintData,3);Check(blitCalls==2&&GetLastError()==888);
    Check(SetEnabled(true,panelWindow,nullptr));Check(BrushLabInputTrace::testTipEnables==1);CallDraw(base+0x2d07717);
    printf("first ready=%u builds=%llu replaced=%llu failures=%llu fallbacks=%llu leases=%u/%u error=%lu\n",ready,counters.builds,counters.replaced,counters.failures,counters.fallbacks,constructs,destroys,GetLastError());fflush(stdout);
    Check(ready&&owned&&PrivateDesktop::cursor==owned&&counters.builds==1&&counters.replaced==1&&GetLastError()==777&&constructs==1&&destroys==1);
    const auto firstBuildSelections=PrivateDesktop::selections;
    for(unsigned i=0;i<1000;++i)CallDraw(base+0x2d07717);
    Check(counters.builds==1&&constructs==1&&counters.replaced==1001&&drawing==nullptr&&nested==0);
    Check(BrushLabInputTrace::testTipReplacements==counters.replaced);
    printf("selection regression first_build=%llu steady_1001=%llu expected=1 initial_null_rejected=%u\n",firstBuildSelections,PrivateDesktop::selections,initialNullRejected);fflush(stdout);
    Check(firstBuildSelections==1&&PrivateDesktop::selections==1);
    Check(initialNullRejected);
    // A real selection change still requires the owned resource to be selected
    // again, without regenerating it. A subsequent unchanged frame does not.
    PrivateDesktop::Set(transparent);const auto beforeRestoreSelection=PrivateDesktop::selections;
    CallDraw(base+0x2d07717);
    Check(ready&&PrivateDesktop::cursor==owned&&PrivateDesktop::selections==beforeRestoreSelection+1&&counters.builds==1&&GetLastError()==777);
    CallDraw(base+0x2d07717);Check(PrivateDesktop::selections==beforeRestoreSelection+1&&GetLastError()==777);
    // Reproduce the host callback returning the root, with real hidden-window
    // child geometry. The former exact-hit-only guard rejects this valid case.
    PrivateDesktop::hit=mainWindow;CallDraw(base+0x2d07717);Check(ready&&canvasEvidence.hit==canvas&&counters.builds==1);
    auto occluder=CreateWindowW(L"STATIC",L"private occluder",WS_CHILD|WS_VISIBLE,900,500,200,200,mainWindow,nullptr,wc.hInstance,nullptr);Check(occluder!=nullptr);
    Check(SetWindowPos(occluder,HWND_TOP,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE)!=0);
    CallDraw(base+0x2d07717);Check(!ready&&canvasEvidence.hit==occluder);
    DestroyWindow(occluder);CallDraw(base+0x2d07717);Check(ready&&canvasEvidence.hit==canvas);
    ShowWindow(canvas,SW_HIDE);CallDraw(base+0x2d07717);Check(!ready);ShowWindow(canvas,SW_SHOWNA);CallDraw(base+0x2d07717);Check(ready);
    EnableWindow(canvas,FALSE);CallDraw(base+0x2d07717);Check(!ready);EnableWindow(canvas,TRUE);CallDraw(base+0x2d07717);Check(ready);
    PrivateDesktop::hit=panelWindow;CallDraw(base+0x2d07717);Check(!ready);PrivateDesktop::hit=mainWindow;CallDraw(base+0x2d07717);Check(ready);
    const auto buildsBeforeRegenerate=counters.builds;
    // Native logical SetCursor return semantics and LastError are preserved.
    const auto beforeHostRepeated=PrivateDesktop::selections;
    for(unsigned i=0;i<65;++i){SetLastError(781+i);Check(SetForHost(transparent,PrivateDesktop::Set)==transparent&&PrivateDesktop::cursor==owned&&GetLastError()==781+i);}
    printf("host redirect regression same_handle_calls=%llu expected=0\n",PrivateDesktop::selections-beforeHostRepeated);fflush(stdout);
    Check(PrivateDesktop::selections==beforeHostRepeated);
    auto arrow=LoadCursorW(nullptr,IDC_ARROW);const auto beforeArrow=PrivateDesktop::selections;
    SetLastError(781);Check(SetForHost(arrow,PrivateDesktop::SetWithError)==transparent&&PrivateDesktop::cursor==arrow&&GetLastError()==902);
    Check(PrivateDesktop::selections==beforeArrow+1);
    // A changed physical selection must still call the real setter. Preserve
    // the setter's error value on that path, rather than the entry error.
    SetLastError(781);Check(SetForHost(transparent,PrivateDesktop::SetWithError)==arrow&&PrivateDesktop::cursor==owned&&GetLastError()==902);
    Check(PrivateDesktop::selections==beforeArrow+2);
    // NULL is native hide intent, not a redirectable blank cursor request.
    const auto beforeHidden=PrivateDesktop::selections;
    SetLastError(781);Check(SetForHost(nullptr,PrivateDesktop::SetWithError)==transparent&&!PrivateDesktop::cursor&&GetLastError()==902);
    SetLastError(781);Check(SetForHost(transparent,PrivateDesktop::SetWithError)==nullptr&&PrivateDesktop::cursor==owned&&GetLastError()==902);
    Check(PrivateDesktop::selections==beforeHidden+2);
    // Even an identical request must not use the fast path when canvas
    // admission fails: the host's blank cursor really replaces our tip.
    const auto beforeOutside=PrivateDesktop::selections;PrivateDesktop::hit=panelWindow;
    SetLastError(781);Check(SetForHost(transparent,PrivateDesktop::SetWithError)==transparent&&PrivateDesktop::cursor==transparent&&GetLastError()==902);
    Check(PrivateDesktop::selections==beforeOutside+1);PrivateDesktop::hit=mainWindow;
    SetLastError(781);Check(SetForHost(transparent,PrivateDesktop::SetWithError)==transparent&&PrivateDesktop::cursor==owned&&GetLastError()==902);
    Check(PrivateDesktop::selections==beforeOutside+2);
    // The logical previous cursor may differ from the physically selected
    // owned cursor. Fast return must expose the former, not the latter.
    Check(SetForHost(arrow,PrivateDesktop::Set)==transparent);PrivateDesktop::Set(owned);
    const auto beforeLogicalReturn=PrivateDesktop::selections;SetLastError(781);
    Check(SetForHost(transparent,PrivateDesktop::Set)==arrow&&GetLastError()==781&&PrivateDesktop::selections==beforeLogicalReturn);
    const auto beforeForeignThread=PrivateDesktop::selections;
    auto foreignSetter=std::thread([&]{SetLastError(781);Check(SetForHost(arrow,PrivateDesktop::SetWithError)==owned&&GetLastError()==902);});foreignSetter.join();
    Check(PrivateDesktop::selections==beforeForeignThread+1&&PrivateDesktop::cursor==arrow);
    Check(SetForHost(transparent,PrivateDesktop::Set)==arrow&&PrivateDesktop::cursor==owned);
    auto thread=std::thread([&]{Check(!SetEnabled(false,nullptr,nullptr));Check(!GetStatus().enabled);});thread.join();Check(Enabled());
    // Actual native invalidation rebuilds exactly once after generation returns,
    // WITHOUT flashing blankCopy before HookDraw swaps in the new cursor — even if
    // SetForHost(transparent) arrives in the gap between HookGenerate and HookDraw!
    const auto handleBeforeRegen=owned;
    const auto cacheHitsBeforeRegen=counters.cacheHits;
    Put(selfData,0x1c8,1);SetLastError(777);HookGenerate(selfData,contextData);
    Check(!ready&&regenerating&&PrivateDesktop::cursor==owned&&GetLastError()==889&&generateCalls==1);
    SetLastError(781);Check(SetForHost(transparent,PrivateDesktop::Set)==transparent&&PrivateDesktop::cursor==owned&&GetLastError()==781);
    const auto beforeRebuildSelection=PrivateDesktop::selections;CallDraw(base+0x2d07717);
    Check(ready&&!regenerating&&counters.builds==buildsBeforeRegenerate+1&&counters.cacheHits==cacheHitsBeforeRegen+1&&owned==handleBeforeRegen&&constructs==destroys&&PrivateDesktop::selections==beforeRebuildSelection+1);
    // Tier 3.7: Intentional Shift/off-canvas deferrals do not inflate unexpected fallbacks.
    const auto fbBeforeShiftDraw=counters.fallbacks;
    const auto defBeforeShiftDraw=counters.boundaryDeferrals;
    PrivateDesktop::shiftDown=true;CallDraw(base+0x2d07717);
    Check(!ready&&counters.fallbacks==fbBeforeShiftDraw&&counters.boundaryDeferrals==defBeforeShiftDraw+1);
    PrivateDesktop::shiftDown=false;CallDraw(base+0x2d07717);
    Check(ready&&!nativeOutlineOnCanvas&&PrivateDesktop::cursor==owned);
    // Phase 3.1: Edge-of-canvas hotspot acceptance (no width/2 deadzone flicker).
    PrivateDesktop::pos={205,600};CallDraw(base+0x2d07717);Check(ready);
    PrivateDesktop::pos={199,600};CallDraw(base+0x2d07717);Check(!ready&&canvasEvidence.reason==9);
    PrivateDesktop::hit=canvas;CallDraw(base+0x2d07717);Check(!ready&&canvasEvidence.reason==8);
    PrivateDesktop::hit=mainWindow;PrivateDesktop::pos={1000,600};CallDraw(base+0x2d07717);Check(ready&&!nativeOutlineOnCanvas);
    // Phase 3.1: Hover invalidation suppression on 0x19d1f70 (R66).
    const auto invBefore=invalidateViewCalls;
    const auto skipsBefore=counters.hoverInvalidationsSkipped;
    SetLastError(777);InvalidateViewCore(base+0x2d0c880,viewData,rectData);
    Check(invalidateViewCalls==invBefore&&counters.hoverInvalidationsSkipped==skipsBefore+1&&GetLastError()==777);
    SetLastError(777);InvalidateViewCore(base+0x2d0c974,viewData,rectData);
    Check(invalidateViewCalls==invBefore&&counters.hoverInvalidationsSkipped==skipsBefore+2&&GetLastError()==777);
    // Non-cursor callers, different view, or dirty cursor MUST forward.
    SetLastError(777);InvalidateViewCore(base+0x123456,viewData,rectData);Check(invalidateViewCalls==invBefore+1&&GetLastError()==890);
    SetLastError(777);InvalidateViewCore(base+0x2d0c880,otherViewData,rectData);Check(invalidateViewCalls==invBefore+2&&GetLastError()==890);
    Put(selfData,0x1c8,1);SetLastError(777);InvalidateViewCore(base+0x2d0c880,viewData,rectData);Check(invalidateViewCalls==invBefore+3&&GetLastError()==890);
    Put(selfData,0x1c8,0);
    // Shift during hover triggers immediate Fallback() and forwards invalidation;
    // releasing Shift reuses cached owned cursor without rebuilding.
    const auto buildsBeforeShift=counters.builds;
    PrivateDesktop::shiftDown=true;
    SetLastError(777);InvalidateViewCore(base+0x2d0c880,viewData,rectData);
    Check(!ready&&PrivateDesktop::cursor==blankCopy&&invalidateViewCalls==invBefore+4&&GetLastError()==890);
    PrivateDesktop::shiftDown=false;
    CallDraw(base+0x2d07717);
    Check(ready&&!nativeOutlineOnCanvas&&PrivateDesktop::cursor==owned&&counters.builds==buildsBeforeShift);
    // Reentrancy guard: HookGenerate fired during WindowFromPoint inside TryReplace.
    const auto blitsBeforeReenter=blitCalls;
    PrivateDesktop::onHitCallback=[](){Put(selfData,0x1c8,1);SetLastError(777);HookGenerate(selfData,contextData);};
    CallDraw(base+0x2d07717);
    Check(blitCalls==blitsBeforeReenter+1&&nativeOutlineOnCanvas&&!ready);
    // Because nativeOutlineOnCanvas is true, next hover invalidation must forward once to erase.
    const auto invAfterReenter=invalidateViewCalls;
    SetLastError(777);InvalidateViewCore(base+0x2d0c880,viewData,rectData);
    Check(invalidateViewCalls==invAfterReenter+1);
    CallDraw(base+0x2d07717);Check(ready&&!nativeOutlineOnCanvas);
    // Unsupported DC mode, hotspot, context, caller, and nested callbacks all
    // preserve the original drawing work, without stale independent display.
    // Regression 1B: Stale non-zero self+0xac (left behind by CSP ResetForOther after an a0=1 brush)
    // MUST NOT reject normal a0==0 brushes in Frame() or BoundCursorSteady().
    Put(selfData,0xac,1);CallDraw(base+0x2d07717);
    Check(ready&&!nativeOutlineOnCanvas&&PrivateDesktop::cursor==owned&&BoundCursorSteady(viewData));
    const auto skipsWithStaleAc=counters.hoverInvalidationsSkipped;
    SetLastError(777);InvalidateViewCore(base+0x2d0c880,viewData,rectData);
    Check(counters.hoverInvalidationsSkipped==skipsWithStaleAc+1&&GetLastError()==777);
    Put(selfData,0xac,0);
    // Regression 1C: Switching to backend!=0, a0!=0, or img==null during InvalidateViewCore
    // (when DrawCallerFunc skips Tip.Draw) MUST immediately invalidate and restore blankCopy!
    Put(selfData,0x1d0,1);SetLastError(777);InvalidateViewCore(base+0x2d0c880,viewData,rectData);
    Check(!ready&&!regenerating&&PrivateDesktop::cursor==blankCopy&&GetLastError()==890);
    Put(selfData,0x1d0,0);CallDraw(base+0x2d07717);Check(ready&&PrivateDesktop::cursor==owned);
    Put(selfData,0xa0,1);SetLastError(777);InvalidateViewCore(base+0x2d0c880,viewData,rectData);
    Check(!ready&&!regenerating&&PrivateDesktop::cursor==blankCopy&&GetLastError()==890);
    Put(selfData,0xa0,0);CallDraw(base+0x2d07717);Check(ready&&PrivateDesktop::cursor==owned);
    // Regression 1C (HookGenerate): a0!=0 in HookGenerate immediately invalidates instead of
    // pinning regenerating=true on stale owned cursor.
    Put(selfData,0xa0,1);Put(selfData,0x1c8,1);SetLastError(777);HookGenerate(selfData,contextData);
    Check(!ready&&!regenerating&&PrivateDesktop::cursor==blankCopy&&GetLastError()==889);
    Put(selfData,0xa0,0);Put(selfData,0x1c8,0);CallDraw(base+0x2d07717);Check(ready&&PrivateDesktop::cursor==owned);
    Put(selfData,0x50,static_cast<void*>(nullptr));SetLastError(777);InvalidateViewCore(base+0x2d0c880,viewData,rectData);
    Check(!ready&&!regenerating&&PrivateDesktop::cursor==blankCopy&&GetLastError()==890);
    Put(selfData,0x50,static_cast<void*>(imageData));CallDraw(base+0x2d07717);Check(ready&&PrivateDesktop::cursor==owned);
    Put(selfData,0x1d0,1);CallDraw(base+0x2d07717);Check(!ready&&PrivateDesktop::cursor==blankCopy&&GetLastError()==888);Put(selfData,0x1d0,0);
    CallDraw(base+0x2d07717);Check(ready);Put(selfData,0x18,POINT{1001,600});CallDraw(base+0x2d07717);Check(!ready);Put(selfData,0x18,POINT{1000,600});
    CallDraw(base+0x2d07717);CallDraw(base+0x123);Check(!ready&&drawing==nullptr&&nested==0);
    CallDraw(base+0x2d07717);drawMode=2;CallDraw(base+0x2d07717);Check(!ready&&nested==0);drawMode=0;
    CallDraw(base+0x2d07717);drawMode=3;CallDraw(base+0x2d07717);Check(!ready&&nested==0&&drawing==nullptr);
    CallDraw(base+0x2d07717);drawMode=1;Check(RaiseDraw());Check(!ready&&drawing==nullptr&&drawingDc==nullptr&&nested==0);drawMode=0;
    CallDraw(base+0x2d07717);Check(SetEnabled(false,nullptr,nullptr)&&!ready&&!Enabled()&&PrivateDesktop::cursor==blankCopy);CallDraw(base+0x2d07717);Check(GetLastError()==888);
    // An experiment that is OFF continues forwarding native requests, even
    // when those requests select the same host cursor twice.
    const auto beforeDisabledSet=PrivateDesktop::selections;
    SetLastError(781);Check(SetForHost(transparent,PrivateDesktop::SetWithError)==transparent&&GetLastError()==902);
    SetLastError(781);Check(SetForHost(transparent,PrivateDesktop::SetWithError)==transparent&&GetLastError()==902);
    Check(PrivateDesktop::selections==beforeDisabledSet+2&&PrivateDesktop::cursor==transparent);
    Check(constructs==destroys);PrivateDesktop::cursor=nullptr;DestroyCursor(owned);owned=nullptr;DestroyCursor(blankCopy);blankCopy=nullptr;DestroyCursor(transparent);DestroyWindow(panelWindow);DestroyWindow(canvas);DestroyWindow(mainWindow);
    printf("{\"passed\":true,\"checks\":%u,\"draw_calls\":%u,\"original_blits\":%u,\"replaced\":%llu,\"builds\":%llu,\"lease_constructs\":%u,\"lease_destroys\":%u,\"host_access\":false,\"desktop_input\":false}\n",checks,drawCalls,blitCalls,counters.replaced,counters.builds,constructs,destroys);
}
