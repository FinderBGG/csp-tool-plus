#include "InputJournal.h"
#include "EarlyMouseCapture.h"
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <iostream>
#include <thread>
#include <tuple>

namespace BrushLabInput {
struct InputFixture {
    static SHORT WINAPI Keys(int){return 0;}
    static void Bind(EarlyMouseCapture& c){
        const auto id=GetCurrentThreadId();c.thread_=id;c.journal_.BindWriter(id);
        if(c.evidence_)c.evidence_->BindWriter(id);c.cursor_.BindWriter(id);
    }
    static void Record(EarlyMouseCapture& c,UINT message,const MSLLHOOKSTRUCT& p,uint64_t qpc){c.RecordAdmitted(message,p,qpc,Keys);}
    static void RecordScoped(EarlyMouseCapture& c,UINT message,const MSLLHOOKSTRUCT& p,uint64_t qpc,const MouseHitQuery& query){c.RecordAdmitted(message,p,qpc,Keys,&query);}
    static void Seal(EarlyMouseCapture& c){const auto id=GetCurrentThreadId();c.ScopeBoundary(Boundary::Stopped,999);c.journal_.Seal(id);if(c.evidence_)c.evidence_->Seal(id);}
    static void FakeCallback(EarlyMouseCapture& c){Bind(c);c.hookInstalled_=true;c.deadlineTick_=1;c.stopEvent_=CreateEventW(nullptr,TRUE,FALSE,nullptr);}
    static bool DeadlineReached(const EarlyMouseCapture& c){return c.deadlineReached_;}
    static bool StopSignalled(const EarlyMouseCapture& c){return WaitForSingleObject(c.stopEvent_,0)==WAIT_OBJECT_0;}
    static void BoundaryEvent(EarlyMouseCapture& c,Boundary reason,uint64_t qpc,bool interrupting=true){c.ScopeBoundary(reason,qpc,interrupting);}
};
}
using namespace BrushLabInput;
namespace {
uint64_t checks=0;
void Check(bool okay,const char* expression,int line){++checks;if(!okay){std::cerr<<"line "<<line<<": "<<expression<<'\n';std::exit(2);}}
#define CHECK(x) Check(bool(x),#x,__LINE__)
template<class F>void Invalid(F f){bool threw=false;try{f();}catch(const std::invalid_argument&){threw=true;}CHECK(threw);}
auto Fields(const Packet& p){return std::tie(p.sequence,p.session,p.context,p.observedQpc,p.extraInfo,p.device,p.nativePerformanceCount,p.targetWindow,
    p.documentVersion,p.toolVersion,p.transformVersion,p.x,p.y,p.tiltX,p.tiltY,p.rawX,p.rawY,p.himetricX,p.himetricY,p.rawHimetricX,p.rawHimetricY,p.inputData,
    p.sourceTime,p.message,p.nativeFlags,p.mouseData,p.fields,p.pressure,p.rotation,p.pointerId,p.frameId,p.penFlags,p.penMask,p.keyStates,p.buttonChange,p.historyCount,p.source,p.mouseHitScope);}
Packet Sample(uint64_t i){
    Packet p{};p.session=71;p.context=91;p.observedQpc=i*3+5;p.extraInfo=0xffff123400000000ull+i;
    p.device=i+100;p.nativePerformanceCount=i+200;p.targetWindow=i+300;p.documentVersion=i+400;p.toolVersion=i+500;p.transformVersion=i+600;
    p.x=int32_t(i%601)-300;p.y=-p.x;p.tiltX=int32_t(i%91)-45;p.tiltY=-p.tiltX;
    p.rawX=p.x*2;p.rawY=p.y*2;p.himetricX=p.x*3;p.himetricY=p.y*3;p.rawHimetricX=p.x*4;p.rawHimetricY=p.y*4;p.inputData=int32_t(i%1000)-500;
    p.sourceTime=uint32_t(0xffffff00ull+i);p.message=uint32_t(i%3)+512;p.nativeFlags=uint32_t(i%4);p.mouseData=uint32_t(i%8);
    p.fields=0xfff;p.pressure=uint32_t(i%1025);p.rotation=uint32_t(i%360);p.pointerId=uint32_t(i%6);p.frameId=uint32_t(i+7);
    p.penFlags=uint32_t(i%2);p.penMask=uint32_t(i%7);p.keyStates=uint32_t(i%5);p.buttonChange=uint32_t(i%3);p.historyCount=uint32_t(i%10);p.source=Source::PenHistory;p.mouseHitScope=uint32_t(i%3);return p;
}
void DefaultCases(){
    Journal j(3);CHECK(j.BindWriter(1));CHECK(!j.BindConsumer(2));CHECK(!j.Status().reclaimable);
    for(unsigned i=0;i<3;++i)CHECK(j.Append(Sample(i),1));
    CHECK(!j.Append(Sample(3),1));CHECK(!j.ReleaseThrough(3,2));CHECK(j.Status().begin==0&&j.Status().released==0);
    Packet p{};for(unsigned i=0;i<3;++i){CHECK(j.Read(i,p));auto wanted=Sample(i);wanted.sequence=i+1;CHECK(Fields(p)==Fields(wanted));}
    CHECK(j.Seal(1));CHECK(!j.Status().storedWithoutLoss);
    Journal good(1);CHECK(good.BindWriter(1)&&good.Append(Sample(0),1)&&good.Seal(1));CHECK(good.Status().storedWithoutLoss&&good.Status().accountedWithoutLoss);
}
void ReclaimCases(){
    Journal j(4,true);CHECK(j.BindWriter(1));CHECK(j.BindConsumer(2));CHECK(j.BindConsumer(2));CHECK(!j.BindConsumer(3));
    for(unsigned i=0;i<4;++i)CHECK(j.Append(Sample(i),1));
    Packet p{},unchanged{};unchanged.x=12345;p=unchanged;CHECK(!j.ReadForConsumer(0,p,3));CHECK(p.x==12345);
    CHECK(j.ReadForConsumer(2,p,2));CHECK(j.Status().readThrough==0);CHECK(!j.ReleaseThrough(3,2));
    CHECK(j.ReadForConsumer(0,p,2)&&j.ReadForConsumer(1,p,2));CHECK(j.Status().readThrough==2);
    CHECK(!j.ReleaseThrough(3,2));CHECK(j.ReadForConsumer(2,p,2));CHECK(j.Status().readThrough==3);
    // Emulate a retained read lease: no reclaim call is made while it is held.
    CHECK(!j.Append(Sample(4),1));CHECK(j.Status().overflow==1&&j.Status().released==0);
    for(unsigned i=0;i<4;++i){CHECK(j.Read(i,p));auto wanted=Sample(i);wanted.sequence=i+1;CHECK(Fields(p)==Fields(wanted));}
    // Only the owner explicitly releases the already-read prefix after its lease.
    CHECK(!j.ReleaseThrough(3,3));CHECK(j.ReleaseThrough(3,2));CHECK(j.ReleaseThrough(3,2));
    CHECK(!j.ReleaseThrough(2,2));CHECK(!j.ReleaseThrough(5,2));
    CHECK(j.Status().begin==3&&j.Status().released==3&&j.Status().published==4);
    CHECK(!j.Read(0,p)&&!j.Read(2,p));CHECK(j.Append(Sample(4),1));CHECK(j.ReadForConsumer(3,p,2));
    auto wanted=Sample(3);wanted.sequence=4;CHECK(Fields(p)==Fields(wanted));
    CHECK(j.ReadForConsumer(4,p,2));wanted=Sample(4);wanted.sequence=6;CHECK(Fields(p)==Fields(wanted));
    CHECK(j.ReleaseThrough(5,2));CHECK(j.Status().published==5&&j.Status().attempted==6&&j.Status().begin==5);
    CHECK(j.Seal(1));CHECK(!j.Status().accountedWithoutLoss&&!j.Status().storedWithoutLoss);
    CHECK(!j.Append(Sample(7),1));CHECK(j.Status().afterSeal==1);
}
void ManyWraps(){
    Journal j(7,true);CHECK(j.BindWriter(10)&&j.BindConsumer(20));Packet p{};
    for(uint64_t i=0;i<20000;++i){
        CHECK(j.Append(Sample(i),10));CHECK(j.ReadForConsumer(i,p,20));auto expected=Sample(i);expected.sequence=i+1;CHECK(Fields(p)==Fields(expected));
        CHECK(j.ReleaseThrough(i+1,20));CHECK(!j.Read(i,p));
    }
    CHECK(j.Seal(10));auto s=j.Status();CHECK(s.published==20000&&s.begin==20000&&s.attempted==20000&&!s.overflow);
    CHECK(s.accountedWithoutLoss&&!s.storedWithoutLoss&&s.readThrough==20000);
}
void ConcurrentWraps(){
    constexpr uint64_t total=150000;Journal j(17,true);CHECK(j.BindConsumer(2));std::atomic<uint64_t> bad{0};std::atomic<bool> done{false};
    const auto deadline=GetTickCount64()+15000;
    std::thread writer([&]{
        if(!j.BindWriter(1)){++bad;done=true;return;}
        for(uint64_t i=0;i<total;++i){
            for(;;){const auto s=j.Status();if(s.begin>s.published){++bad;done=true;return;}if(s.published-s.begin<j.Capacity())break;
                if(GetTickCount64()>deadline){++bad;done=true;return;}std::this_thread::yield();}
            if(!j.Append(Sample(i),1)){++bad;done=true;return;}
        }
        if(!j.Seal(1))++bad;done=true;
    });
    uint64_t next=0;
    while(next<total&&GetTickCount64()<=deadline){
        const auto s=j.Status();if(s.begin>s.published){++bad;break;}
        const auto limit=(std::min)(s.published,next+8);if(next==limit){if(done.load()&&next<s.published)++bad;std::this_thread::yield();continue;}
        // A whole snapshot batch stays unreclaimed until all reads are complete.
        for(;next<limit;++next){Packet p{};if(!j.ReadForConsumer(next,p,2)){++bad;break;}auto expected=Sample(next);expected.sequence=next+1;if(Fields(p)!=Fields(expected))++bad;}
        if(!j.ReleaseThrough(next,2)){++bad;break;}
    }
    writer.join();CHECK(!bad.load()&&done.load()&&next==total);auto s=j.Status();
    CHECK(s.begin==total&&s.published==total&&s.attempted==total&&!s.overflow&&s.accountedWithoutLoss);
}
MouseConfig Config(HWND window){MouseConfig c{};c.process=GetCurrentProcessId();c.root=window;c.screenScope={0,0,32,32};c.session=7;c.context=9;c.capacity=4;c.durationMs=100;return c;}
void MirrorCases(HWND window){
    auto config=Config(window);config.continuous=true;config.durationMs=0;config.evidenceCapacity=3;
    EarlyMouseCapture c(config);InputFixture::Bind(c);const auto owner=GetCurrentThreadId();CHECK(c.BindConsumer(owner));
    for(uint64_t i=0;i<12;++i){MSLLHOOKSTRUCT raw{};raw.pt={LONG(i)-5,LONG(i)+9};raw.time=uint32_t(0xfffffff8ull+i);raw.flags=1;raw.dwExtraInfo=ULONG_PTR(i+10);
        InputFixture::Record(c,i==0?WM_LBUTTONDOWN:(i==11?WM_LBUTTONUP:WM_MOUSEMOVE),raw,100+i);
        Packet p{};CHECK(c.ReadForConsumer(i,p,owner));CHECK(p.sequence==i+1&&p.x==raw.pt.x&&p.y==raw.pt.y&&p.sourceTime==raw.time&&p.extraInfo==raw.dwExtraInfo);
        CHECK(c.Reclaim(i+1,owner));CHECK(!c.Records().Read(i,p));
    }
    auto s=c.Status();CHECK(s.journal.published==12&&s.journal.begin==12&&!s.journal.overflow);CHECK(s.evidence.published==3&&s.evidence.attempted==12&&s.evidence.overflow==9&&s.evidenceTruncated);
    for(unsigned i=0;i<3;++i){Packet p{};CHECK(c.EvidenceRecords().Read(i,p));CHECK(p.sequence==i+1&&p.observedQpc==100+i&&p.x==LONG(i)-5);}
    CursorPosition cursor{};CHECK(c.Position().Read(cursor)&&cursor.visible&&cursor.sequence==12&&cursor.observedQpc==111);
    std::atomic<bool> foreignRead{true},foreignReclaim{true};std::thread foreign([&]{Packet p{};foreignRead=c.ReadForConsumer(12,p,owner);foreignReclaim=c.Reclaim(12,owner);});foreign.join();CHECK(!foreignRead&&!foreignReclaim);
    InputFixture::Seal(c);s=c.Status();CHECK(s.journal.sealed&&s.evidence.sealed&&s.journal.accountedWithoutLoss&&!s.journal.storedWithoutLoss);
    Packet stop{};CHECK(c.ReadForConsumer(12,stop,owner)&&stop.source==Source::Boundary&&stop.message==uint32_t(Boundary::Stopped));CHECK(c.Reclaim(13,owner));
    CHECK(c.Position().Read(cursor)&&!cursor.visible);CHECK(c.EvidenceRecords().Status().published==3);
    auto plain=Config(window);EarlyMouseCapture diagnostic(plain);CHECK(&diagnostic.Records()==&diagnostic.EvidenceRecords());CHECK(!diagnostic.Records().Status().reclaimable);
    auto invalid=plain;invalid.durationMs=0;Invalid([&]{EarlyMouseCapture x(invalid);});invalid.durationMs=45001;Invalid([&]{EarlyMouseCapture x(invalid);});
    invalid=config;invalid.evidenceCapacity=0;Invalid([&]{EarlyMouseCapture x(invalid);});invalid.evidenceCapacity=Journal::MaxBytes/sizeof(Packet);Invalid([&]{EarlyMouseCapture x(invalid);});
}
LRESULT WINAPI Next(HHOOK hook,int code,WPARAM message,LPARAM data){CHECK(!hook&&code==HC_ACTION&&message==WM_MOUSEMOVE&&data==0);CHECK(GetLastError()==77);SetLastError(1234);return 0x12345678;}
void DeadlineCases(HWND window){
    auto config=Config(window);config.continuous=true;config.durationMs=100;config.evidenceCapacity=2;
    {EarlyMouseCapture c(config);InputFixture::FakeCallback(c);SetLastError(77);CHECK(EarlyMouseCapture::Forward(HC_ACTION,WM_MOUSEMOVE,0,&c,Next)==0x12345678);CHECK(GetLastError()==1234);CHECK(!InputFixture::DeadlineReached(c)&&!InputFixture::StopSignalled(c));CHECK(c.Status().badPointer==1);}
    config.continuous=false;
    {EarlyMouseCapture c(config);InputFixture::FakeCallback(c);SetLastError(77);CHECK(EarlyMouseCapture::Forward(HC_ACTION,WM_MOUSEMOVE,0,&c,Next)==0x12345678);CHECK(GetLastError()==1234);CHECK(InputFixture::DeadlineReached(c)&&InputFixture::StopSignalled(c));CHECK(c.Status().badPointer==0);}
}
void Lifecycle(HWND window){
    // Real passive hook lifetime, scoped to this private hidden window. No input,
    // foreground change, CSP access, or drawing is generated.
    auto config=Config(window);config.continuous=true;config.durationMs=100;config.evidenceCapacity=2;
    EarlyMouseCapture c(config);CHECK(c.BindConsumer(GetCurrentThreadId()));CHECK(c.Start()&&c.WaitReady(2000));CHECK(!c.WaitStopped(200));
    c.RequestStop();CHECK(c.WaitStopped(2000));auto s=c.Status();CHECK(s.stopped&&s.unhookSucceeded&&!s.hookInstalled&&s.callbacks==s.forwarded);
    CHECK(s.journal.sealed&&s.journal.published==1&&s.journal.storedWithoutLoss&&!s.evidenceTruncated&&s.evidence.published==1);
    Packet p{};CHECK(c.ReadForConsumer(0,p,GetCurrentThreadId())&&p.source==Source::Boundary&&p.message==uint32_t(Boundary::Stopped));CHECK(c.Reclaim(1,GetCurrentThreadId()));
}
void BoundaryCases(HWND window){
    auto config=Config(window);config.continuous=true;config.evidenceCapacity=2;
    for(const auto reason:{Boundary::ForegroundLost,Boundary::ScopeLeft,Boundary::CaptureFailure,Boundary::Deadline}){
        EarlyMouseCapture c(config);InputFixture::FakeCallback(c);
        InputFixture::BoundaryEvent(c,reason,1234);const auto s=c.Status();
        CHECK(c.HasInterruptingBoundary()&&InputFixture::StopSignalled(c));
        CHECK(s.boundaryReason==reason&&s.boundaryQpc==1234&&s.boundaryPublished==1&&s.boundaryReleased==0);
        Packet p{};CHECK(c.Records().Read(0,p)&&p.source==Source::Boundary&&p.message==uint32_t(reason)&&p.observedQpc==1234);
        InputFixture::BoundaryEvent(c,Boundary::Stopped,1235);CHECK(c.Status().boundaryReason==reason&&c.Status().boundaryQpc==1234);
    }
    {EarlyMouseCapture c(config);InputFixture::FakeCallback(c);InputFixture::BoundaryEvent(c,Boundary::ScopeLeft,1234,false);
        CHECK(!c.HasInterruptingBoundary()&&!InputFixture::StopSignalled(c));Packet p{};
        CHECK(c.Records().Read(0,p)&&p.source==Source::Boundary&&p.message==uint32_t(Boundary::ScopeLeft));
        InputFixture::BoundaryEvent(c,Boundary::Stopped,1235);CHECK(!c.HasInterruptingBoundary());}
    config.continuous=false;{EarlyMouseCapture c(config);InputFixture::FakeCallback(c);InputFixture::BoundaryEvent(c,Boundary::ForegroundLost,1234);
        CHECK(!c.HasInterruptingBoundary()&&!InputFixture::StopSignalled(c)&&c.Status().journal.published==1);}
}
HWND queriedHit=nullptr,changedHit=nullptr,badClass=nullptr,badThread=nullptr,badRect=nullptr,repeatSibling=nullptr;
HWND rootForRect=nullptr,changingLeaf=nullptr,badEnumeration=nullptr;bool changeRootRect=false,rootOnlyChild=false;unsigned hitQueries=0,rootRectQueries=0,windowQueries=0,leafRectQueries=0;
HWND WINAPI Hit(POINT){++hitQueries;SetLastError(201);return changedHit&&hitQueries>1?changedHit:queriedHit;}
BOOL WINAPI Visible(HWND w){return IsWindow(w);}
int WINAPI ClassName(HWND w,LPWSTR text,int count){if(w==badClass){SetLastError(ERROR_INVALID_WINDOW_HANDLE);return 0;}return GetClassNameW(w,text,count);}
DWORD WINAPI ThreadProcess(HWND w,LPDWORD process){const auto thread=GetWindowThreadProcessId(w,process);return w==badThread?thread+1:thread;}
BOOL WINAPI Rect(HWND w,LPRECT rect){if(w==badRect){SetLastError(ERROR_INVALID_WINDOW_HANDLE);return FALSE;}const auto result=GetWindowRect(w,rect);if(w==rootForRect&&++rootRectQueries>=3&&changeRootRect)++rect->right;if(w==changingLeaf&&++leafRectQueries>=3)++rect->right;return result;}
HWND WINAPI Child(HWND w,POINT p,UINT flags){return rootOnlyChild?w:ChildWindowFromPointEx(w,p,flags);}
HWND WINAPI Window(HWND w,UINT relation){++windowQueries;if(w==badEnumeration){SetLastError(ERROR_INVALID_WINDOW_HANDLE);return nullptr;}if(w==repeatSibling&&relation==GW_HWNDNEXT)return w;return GetWindow(w,relation);}
MouseHitQuery Queries(){MouseHitQuery q{};q.hit=Hit;q.visible=Visible;q.rect=Rect;q.threadProcess=ThreadProcess;q.className=ClassName;q.child=Child;q.window=Window;return q;}
void ResetQueries(HWND hit){queriedHit=hit;changedHit=badClass=badThread=badRect=repeatSibling=changingLeaf=badEnumeration=nullptr;changeRootRect=false;rootOnlyChild=false;hitQueries=rootRectQueries=windowQueries=leafRectQueries=0;}
LRESULT CALLBACK TransparentProc(HWND w,UINT message,WPARAM wp,LPARAM lp){return message==WM_NCHITTEST?HTTRANSPARENT:DefWindowProcW(w,message,wp,lp);}
void HitScopeCases(){
    constexpr wchar_t mainName[]=L"742DEA58-ED6B-4402-BC11-20DFC6D08040";
    constexpr wchar_t canvasName[]=L"742DEA58-ED6B-4402-BC11-20DFC6D08040-7BB2F0E3-9D9B-44A7-A305-4E6692276155";
    constexpr wchar_t transparentName[]=L"BrushLabPrivateTransparentSibling";
    WNDCLASSW wc{};wc.lpfnWndProc=DefWindowProcW;wc.hInstance=GetModuleHandleW(nullptr);wc.lpszClassName=mainName;CHECK(RegisterClassW(&wc));wc.lpszClassName=canvasName;CHECK(RegisterClassW(&wc));
    wc.lpfnWndProc=TransparentProc;wc.lpszClassName=transparentName;CHECK(RegisterClassW(&wc));
    const auto root=CreateWindowExW(WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW,mainName,L"Private custom caption fixture",WS_POPUP,100,100,1000,700,nullptr,nullptr,wc.hInstance,nullptr);CHECK(root);rootForRect=root;
    const auto pane=CreateWindowExW(0,L"STATIC",L"",WS_CHILD|WS_VISIBLE,0,100,1000,600,root,nullptr,wc.hInstance,nullptr);CHECK(pane);
    const auto canvas=CreateWindowExW(0,canvasName,L"",WS_CHILD|WS_VISIBLE,10,10,900,500,pane,nullptr,wc.hInstance,nullptr);CHECK(canvas);
    const auto overlay=CreateWindowExW(0,L"STATIC",L"",WS_CHILD|WS_VISIBLE,20,20,40,40,canvas,nullptr,wc.hInstance,nullptr);CHECK(overlay);
    const auto ui=CreateWindowExW(0,L"STATIC",L"",WS_CHILD|WS_VISIBLE,930,0,50,60,root,nullptr,wc.hInstance,nullptr);CHECK(ui);
    const auto q=Queries();auto config=Config(root);config.capacity=8;const POINT title{400,115},inside{200,300},overlayPoint{140,240},uiPoint{1040,120};
    auto classify=[&](HWND hit,POINT point,MouseScope expected){ResetQueries(hit);Packet p{};p.fields=KeyboardModifiers;p.extraInfo=0x12345;p.pressure=17;SetLastError(77);ClassifyMouseDown(config,point,p,q);CHECK(GetLastError()==77);CHECK(p.targetWindow==reinterpret_cast<uintptr_t>(hit)&&p.extraInfo==0x12345&&p.pressure==17);CHECK(p.mouseHitScope==uint32_t(expected));CHECK(bool(p.fields&MouseHitScope)==(expected!=MouseScope::Unknown));return p;};
    // Hidden private HWNDs supply real hierarchy/rect/class APIs, while only hit
    // and visibility are controlled. No visible surface or real input is moved.
    classify(root,title,MouseScope::NonCanvas);CHECK(hitQueries==2);
    classify(canvas,inside,MouseScope::Canvas);
    classify(overlay,overlayPoint,MouseScope::Canvas);
    classify(ui,uiPoint,MouseScope::NonCanvas);
    // Cross-thread WindowFromPoint can report a transparent sibling over a
    // canvas. This finite fixture supplies that observed hit, never sends a
    // cross-thread WM_NCHITTEST, and requires Unknown rather than skipping it.
    const auto sibling=CreateWindowExW(WS_EX_TRANSPARENT,transparentName,L"",WS_CHILD|WS_VISIBLE,50,150,300,300,root,nullptr,wc.hInstance,nullptr);CHECK(sibling);
    classify(sibling,inside,MouseScope::Unknown);
    // Root can be returned over canvas. Conservative tree coverage forbids skip.
    ResetQueries(root);rootOnlyChild=true;Packet p{};ClassifyMouseDown(config,inside,p,q);CHECK(p.mouseHitScope==uint32_t(MouseScope::Canvas)&&(p.fields&MouseHitScope));
    ResetQueries(root);badRect=canvas;ClassifyMouseDown(config,title,p,q);CHECK(!(p.fields&MouseHitScope)&&p.mouseHitScope==0&&p.targetWindow==reinterpret_cast<uintptr_t>(root));
    ResetQueries(root);badClass=canvas;ClassifyMouseDown(config,title,p,q);CHECK(!(p.fields&MouseHitScope));
    ResetQueries(canvas);badThread=canvas;ClassifyMouseDown(config,inside,p,q);CHECK(!(p.fields&MouseHitScope));
    ResetQueries(root);changedHit=ui;ClassifyMouseDown(config,title,p,q);CHECK(!(p.fields&MouseHitScope)&&p.targetWindow==reinterpret_cast<uintptr_t>(root));
    ResetQueries(root);changeRootRect=true;ClassifyMouseDown(config,title,p,q);CHECK(!(p.fields&MouseHitScope));
    ResetQueries(root);repeatSibling=pane;ClassifyMouseDown(config,title,p,q);CHECK(!(p.fields&MouseHitScope)&&windowQueries<2500);
    ResetQueries(root);badEnumeration=pane;ClassifyMouseDown(config,title,p,q);CHECK(!(p.fields&MouseHitScope));
    ResetQueries(root);changingLeaf=ui;ClassifyMouseDown(config,uiPoint,p,q);CHECK(!(p.fields&MouseHitScope));
    classify(GetDesktopWindow(),title,MouseScope::Unknown);
    // New metadata survives both live storage and the first-prefix mirror.
    config.continuous=true;config.durationMs=0;config.evidenceCapacity=4;EarlyMouseCapture capture(config);InputFixture::Bind(capture);
    MSLLHOOKSTRUCT raw{};raw.pt=title;raw.time=123;raw.flags=LLMHF_INJECTED;raw.mouseData=55;raw.dwExtraInfo=66;
    ResetQueries(root);InputFixture::RecordScoped(capture,WM_LBUTTONDOWN,raw,777,q);const auto downQueries=hitQueries;CHECK(downQueries==2);
    InputFixture::RecordScoped(capture,WM_MOUSEMOVE,raw,778,q);InputFixture::RecordScoped(capture,WM_LBUTTONUP,raw,779,q);CHECK(hitQueries==downQueries);
    Packet first{},mirror{},move{},up{};CHECK(capture.Records().Read(0,first)&&capture.EvidenceRecords().Read(0,mirror)&&Fields(first)==Fields(mirror));
    CHECK(first.mouseHitScope==uint32_t(MouseScope::NonCanvas)&&(first.fields&MouseHitScope)&&first.targetWindow==reinterpret_cast<uintptr_t>(root));
    CHECK(first.x==title.x&&first.y==title.y&&first.sourceTime==123&&first.observedQpc==777&&first.nativeFlags==LLMHF_INJECTED&&first.mouseData==55&&first.extraInfo==66);
    CHECK(capture.Records().Read(1,move)&&capture.Records().Read(2,up));CHECK(!(move.fields&MouseHitScope)&&!move.mouseHitScope&&!move.targetWindow);CHECK(!(up.fields&MouseHitScope)&&!up.mouseHitScope&&!up.targetWindow);
    // No known Canvas at all cannot prove a root-client click is non-canvas.
    CHECK(DestroyWindow(pane));ResetQueries(root);ClassifyMouseDown(config,title,p,q);CHECK(!(p.fields&MouseHitScope));
    CHECK(DestroyWindow(root));CHECK(UnregisterClassW(canvasName,wc.hInstance));CHECK(UnregisterClassW(mainName,wc.hInstance));CHECK(UnregisterClassW(transparentName,wc.hInstance));
}
}
int main(){
    const auto window=CreateWindowExW(WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW,L"STATIC",L"BrushLab reclaimable input fixture",WS_POPUP,0,0,32,32,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);CHECK(window);
    DefaultCases();ReclaimCases();ManyWraps();ConcurrentWraps();MirrorCases(window);DeadlineCases(window);Lifecycle(window);BoundaryCases(window);HitScopeCases();CHECK(DestroyWindow(window));
    std::cout<<"{\"passed\":true,\"checks\":"<<checks<<",\"concurrent_packets\":150000,\"sequential_wrap_packets\":20000,\"down_hit_classification_private_fixture\":true,\"host_control\":false,\"real_input_injected\":false,\"passive_private_window_hook_lifetime\":true}\n";
}
