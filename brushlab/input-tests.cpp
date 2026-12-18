#include "InputJournal.h"
#include "CursorFeed.h"
#include "EarlyMouseCapture.h"
#include "PenHistoryCapture.h"
#include <windows.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <iostream>
#include <thread>
#include <vector>
#include <cstdlib>
#include <tuple>

namespace BrushLabInput {
struct InputFixture {
    inline static uint32_t modifiers=0;
    static SHORT WINAPI Keys(int key){const auto bit=key==VK_SHIFT?MouseShift:key==VK_CONTROL?MouseControl:MouseAlt;return static_cast<SHORT>((modifiers&bit)?0x8001:0x0001);}
    static void Bind(EarlyMouseCapture& capture){capture.thread_=GetCurrentThreadId();capture.journal_.BindWriter(GetCurrentThreadId());capture.cursor_.BindWriter(GetCurrentThreadId());}
    static void Record(EarlyMouseCapture& capture,UINT message,const MSLLHOOKSTRUCT& data,uint64_t time){capture.RecordAdmitted(message,data,time,Keys);}
    static void BoundaryEvent(EarlyMouseCapture& capture,Boundary reason,uint64_t time){capture.ScopeBoundary(reason,time);}
};
}

using namespace BrushLabInput;
namespace {
uint64_t checks=0;
void Check(bool value,const char* expression,int line){++checks;if(!value){std::cerr<<"line "<<line<<": "<<expression<<'\n';std::exit(2);}}
#define CHECK(x) Check(bool(x),#x,__LINE__)
auto Fields(const Packet& p){return std::tie(p.sequence,p.session,p.context,p.observedQpc,p.extraInfo,p.device,p.nativePerformanceCount,p.targetWindow,
    p.documentVersion,p.toolVersion,p.transformVersion,p.x,p.y,p.tiltX,p.tiltY,p.rawX,p.rawY,p.himetricX,p.himetricY,p.rawHimetricX,p.rawHimetricY,p.inputData,
    p.sourceTime,p.message,p.nativeFlags,p.mouseData,p.fields,p.pressure,p.rotation,p.pointerId,p.frameId,p.penFlags,p.penMask,p.keyStates,p.buttonChange,p.historyCount,p.source);}
uint64_t Qpc(){LARGE_INTEGER v{};QueryPerformanceCounter(&v);return static_cast<uint64_t>(v.QuadPart);}
uint64_t Hz(){LARGE_INTEGER v{};QueryPerformanceFrequency(&v);return static_cast<uint64_t>(v.QuadPart);}
template<class F>void Invalid(F f){bool threw=false;try{f();}catch(const std::invalid_argument&){threw=true;}CHECK(threw);}
HWND HiddenWindow(){
    return CreateWindowExW(WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW,L"STATIC",L"BrushLab private input fixture",WS_POPUP,
        0,0,32,32,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
}
Packet Sample(uint64_t i){
    Packet p{};p.session=7;p.context=9;p.observedQpc=i+1;p.sourceTime=static_cast<uint32_t>(0xfffffff0u+i);
    p.source=Source::PenHistory;p.fields=ScreenPosition|Pressure|TiltX|TiltY|SourceMilliseconds;
    // Equal coordinates with changing pressure/time must remain distinct.
    p.x=static_cast<int32_t>((i/5)%400)-200;p.y=static_cast<int32_t>(i%700)-350;
    p.pressure=static_cast<uint32_t>(i%1025);p.tiltX=static_cast<int32_t>(i%91)-45;p.tiltY=-p.tiltX;
    p.message=i==0?WM_LBUTTONDOWN:(i==120001?WM_LBUTTONUP:WM_MOUSEMOVE);return p;
}
void JournalCases(){
    Invalid([]{Journal j(0);});Invalid([]{Journal j(Journal::MaxBytes);});
    Journal j(5);CHECK(!j.BindWriter(0));CHECK(j.BindWriter(1));CHECK(j.BindWriter(1));CHECK(!j.BindWriter(2));
    auto p=Sample(0);CHECK(!j.Append(p,2));
    for(unsigned n=0;n<5;++n){p=Sample(n);CHECK(j.Append(p,1));}
    CHECK(!j.Append(Sample(5),1));CHECK(!j.Append(Sample(6),1));CHECK(j.Seal(1));
    auto s=j.Status();CHECK(s.published==5&&s.attempted==7&&s.overflow==2&&s.wrongWriter==1&&!s.storedWithoutLoss);
    for(unsigned n=0;n<5;++n){Packet read{};CHECK(j.Read(n,read));auto expected=Sample(n);expected.sequence=n+1;CHECK(Fields(read)==Fields(expected));}
    Packet read{};CHECK(!j.Read(5,read));CHECK(!j.Append(p,1));CHECK(j.Status().afterSeal==1);
    Journal good(10);CHECK(good.BindWriter(1));CHECK(good.Append(Sample(0),1));CHECK(good.Seal(1));CHECK(good.Status().storedWithoutLoss);
}
void CursorCases(){
    CursorFeed feed;CursorPosition p{};CHECK(!feed.Read(p));CHECK(feed.BindWriter(1));CHECK(!feed.BindWriter(2));
    CHECK(!feed.Publish({7,9,1,100,-200,900,true},2));CHECK(feed.Publish({7,9,1,100,-200,900,true},1));
    CHECK(feed.Read(p)&&p.x==-200&&p.y==900);
    std::array<uint32_t,4> pixels{0x80800000u,0xffffffffu,0,0xff102030u};
    auto frame=CursorFrame::Copy(7,9,3,2,2,1,1,pixels.data(),pixels.size());pixels[0]=0;
    CHECK(frame->pixels[0]==0x80800000u);Presentation show{};
    CHECK(PreparePresentation(feed,frame,7,9,3,110,20,show));CHECK(show.left==-201&&show.top==899);
    CHECK(!PreparePresentation(feed,frame,8,9,3,110,20,show));CHECK(!PreparePresentation(feed,frame,7,10,3,110,20,show));
    CHECK(!PreparePresentation(feed,frame,7,9,4,110,20,show));CHECK(!PreparePresentation(feed,frame,7,9,3,99,20,show));
    CHECK(!PreparePresentation(feed,frame,7,9,3,121,20,show));
    CHECK(feed.Publish({7,9,2,120,INT32_MIN,0,true},1));CHECK(!PreparePresentation(feed,frame,7,9,3,120,20,show));
    CHECK(feed.Publish({7,9,3,125,123,456,false},1));CHECK(feed.Read(p)&&!p.visible&&p.x==0&&p.y==0);
    CHECK(!PreparePresentation(feed,frame,7,9,3,125,20,show));
    Invalid([&]{CursorFrame::Copy(7,9,3,0,2,0,0,pixels.data(),4);});
    Invalid([&]{CursorFrame::Copy(7,9,3,2,2,2,0,pixels.data(),4);});
    Invalid([&]{CursorFrame::Copy(7,9,3,2,2,1,1,pixels.data(),3);});
    pixels[0]=0x08090000u;Invalid([&]{CursorFrame::Copy(7,9,3,2,2,1,1,pixels.data(),4);});
    // Full journal does not stop the independent latest-position channel.
    Journal full(1);CHECK(full.BindWriter(1));CHECK(full.Append(Sample(0),1));CHECK(!full.Append(Sample(1),1));
    CHECK(feed.Publish({7,9,4,130,-99,5,true},1));CHECK(feed.Read(p)&&p.sequence==4&&p.x==-99);CHECK(full.Status().overflow==1);
}
struct ConcurrencyResult {uint64_t count=0,reads=0,latestWhileRenderBlocked=0;double appendMs=0;};
ConcurrencyResult ConcurrentLane(){
    constexpr uint64_t count=120002;Journal journal(count);CursorFeed cursor;
    std::atomic<bool> rendererReleased{false},producerDone{false};
    std::atomic<uint64_t> observed{0},bad{0},readCount{0};
    std::thread display([&]{uint64_t prior=0;const auto deadline=Qpc()+Hz()*10;while(!producerDone.load()||observed.load()<count){
        if(Qpc()>deadline){++bad;break;}
        CursorPosition p{};if(cursor.Read(p)){
            if(p.session!=7||p.context!=9||p.sequence<prior||p.x!=-static_cast<int32_t>(p.sequence)||p.y!=static_cast<int32_t>(p.sequence)||p.observedQpc!=p.sequence*3)++bad;
            prior=p.sequence;observed=p.sequence;++readCount;
        }else std::this_thread::yield();
    }});
    uint64_t rendered=0;
    std::thread renderer([&]{while(!rendererReleased.load())std::this_thread::yield();
        for(uint64_t i=0;i<count;++i){Packet got{};if(!journal.Read(i,got)){++bad;continue;}
            auto expected=Sample(i);expected.sequence=i+1;
            if(Fields(expected)!=Fields(got))++bad;++rendered;
        }
    });
    const auto start=Qpc();
    std::thread producer([&]{const auto thread=GetCurrentThreadId();
        if(!journal.BindWriter(thread)||!cursor.BindWriter(thread)){++bad;producerDone=true;return;}
        for(uint64_t i=0;i<count;++i){if(!journal.Append(Sample(i),thread))++bad;
            if(!cursor.Publish({7,9,i+1,(i+1)*3,-static_cast<int32_t>(i+1),static_cast<int32_t>(i+1),true},thread))++bad;}
        journal.Seal(thread);producerDone=true;
    });
    producer.join();display.join();const auto stop=Qpc();
    const auto before=journal.Status();const auto latest=observed.load();
    CHECK(!rendererReleased.load());CHECK(before.storedWithoutLoss&&before.published==count);CHECK(latest==count);CHECK(!bad.load());
    rendererReleased=true;renderer.join();CHECK(rendered==count);CHECK(!bad.load());
    return {count,readCount.load(),latest,double(stop-start)*1000/Hz()};
}
std::vector<POINTER_PEN_INFO> penFixture;unsigned penCalls=0;bool penGrow=false,penFail=false,penShrink=false;
BOOL WINAPI ReadPen(UINT32,UINT32* count,POINTER_PEN_INFO* output){
    ++penCalls;if(penFail){SetLastError(ERROR_NO_DATA);return FALSE;}
    if(!output){*count=static_cast<UINT32>(penFixture.size());return TRUE;}
    const auto limit=*count;for(unsigned i=0;i<(std::min)(limit,static_cast<UINT32>(penFixture.size()));++i)output[i]=penFixture[i];
    *count=penGrow?limit+1:static_cast<UINT32>(penFixture.size()-(penShrink?1:0));SetLastError(999);return TRUE;
}
void PenCases(HWND target){
    const auto owner=GetCurrentThreadId();penFixture.resize(5);
    for(unsigned n=0;n<5;++n){auto& p=penFixture[4-n];p={};auto& i=p.pointerInfo;i.pointerType=PT_PEN;i.pointerId=17;i.frameId=n+1;
        i.hwndTarget=target;i.sourceDevice=reinterpret_cast<HANDLE>(uintptr_t(123));i.PerformanceCount=1000+n;
        i.ptPixelLocation={100,200};i.ptPixelLocationRaw={101,202};i.ptHimetricLocation={300,400};i.ptHimetricLocationRaw={301,402};
        i.dwTime=0xfffffffeu+n;i.pointerFlags=n==0?POINTER_FLAG_DOWN:(n==4?POINTER_FLAG_UP:POINTER_FLAG_UPDATE);
        i.dwKeyStates=MK_CONTROL;i.InputData=-7;i.ButtonChangeType=POINTER_CHANGE_FIRSTBUTTON_DOWN;i.historyCount=5;
        p.penMask=PEN_MASK_PRESSURE|PEN_MASK_TILT_X|PEN_MASK_TILT_Y|PEN_MASK_ROTATION;p.penFlags=PEN_FLAG_INVERTED;
        p.pressure=n*256;p.tiltX=-30+int(n);p.tiltY=30-int(n);p.rotation=40+n;
    }
    // One packet lacks pressure; its garbage pressure storage must not become 0/1 pressure evidence.
    penFixture[2].penMask&=~PEN_MASK_PRESSURE;penFixture[2].pressure=0xdeadbeef;
    PenHistoryCapture capture(target,owner,7,9,8);Journal journal(10);CHECK(journal.BindWriter(owner));
    SetLastError(55);auto r=capture.Capture(17,1,WM_POINTERUPDATE,12345,journal,ReadPen);
    CHECK(GetLastError()==55&&r.outcome==HistoryOutcome::Recorded&&r.available==5&&r.stored==5);
    CHECK(!capture.Incomplete());
    for(unsigned n=0;n<5;++n){Packet p{};CHECK(journal.Read(n,p));CHECK(p.sequence==n+1&&p.frameId==n+1&&p.x==100&&p.y==200);
        CHECK(p.rawX==101&&p.rawY==202&&p.himetricX==300&&p.rawHimetricY==402&&p.inputData==-7);
        CHECK(p.tiltX==-30+int(n)&&p.rotation==40+n&&p.nativePerformanceCount==1000+n);
        CHECK(p.sourceTime==0xfffffffeu+n&&p.keyStates==MK_CONTROL&&p.targetWindow==reinterpret_cast<uintptr_t>(target));
        CHECK(n==2?(!(p.fields&Pressure)&&p.pressure==0):((p.fields&Pressure)&&p.pressure==n*256));
        CHECK(!(p.fields&HostState)&&p.documentVersion==0);
    }
    const auto calls=penCalls;CHECK(capture.Capture(17,1,WM_POINTERUPDATE,12345,journal,ReadPen).outcome==HistoryOutcome::DuplicateMessage);CHECK(penCalls==calls);
    HistoryResult foreign{};std::thread t([&]{foreign=capture.Capture(17,2,WM_POINTERUPDATE,12345,journal,ReadPen);});t.join();
    CHECK(foreign.outcome==HistoryOutcome::WrongOwner&&penCalls==calls);
    PenHistoryCapture shortHistory(target,owner,7,9,2);CHECK(shortHistory.Capture(17,1,WM_POINTERUPDATE,1,journal,ReadPen).outcome==HistoryOutcome::Capacity);CHECK(shortHistory.Incomplete());
    penGrow=true;CHECK(capture.Capture(17,2,WM_POINTERUPDATE,1,journal,ReadPen).outcome==HistoryOutcome::Capacity);penGrow=false;CHECK(journal.Status().published==5);
    penFail=true;r=capture.Capture(17,3,WM_POINTERUPDATE,1,journal,ReadPen);CHECK(r.outcome==HistoryOutcome::Unavailable&&r.error==ERROR_NO_DATA);penFail=false;
    penFixture[1].pointerInfo.hwndTarget=nullptr;r=capture.Capture(17,4,WM_POINTERUPDATE,1,journal,ReadPen);CHECK(r.outcome==HistoryOutcome::InvalidPacket);CHECK(journal.Status().published==5);
    penFixture[1].pointerInfo.hwndTarget=target;Journal shortJournal(2);CHECK(shortJournal.BindWriter(owner));
    r=capture.Capture(17,5,WM_POINTERUPDATE,1,shortJournal,ReadPen);CHECK(r.outcome==HistoryOutcome::JournalRefused&&r.stored==2&&shortJournal.Status().overflow==1);
    penShrink=true;r=capture.Capture(17,6,WM_POINTERUPDATE,1,journal,ReadPen);CHECK(r.outcome==HistoryOutcome::Unavailable&&r.stored==0);penShrink=false;
    CHECK(journal.Status().published==5);
}
unsigned forwarded=0;int expectedCode=0;WPARAM expectedMessage=0;LPARAM expectedData=0;
LRESULT WINAPI Next(HHOOK hook,int code,WPARAM message,LPARAM data){
    CHECK(!hook&&code==expectedCode&&message==expectedMessage&&data==expectedData);CHECK(GetLastError()==77);
    ++forwarded;SetLastError(88);return static_cast<LRESULT>(0x76543210);
}
void ForwardCases(){
    MSLLHOOKSTRUCT data{};data.pt={-50,60};data.flags=LLMHF_INJECTED;data.dwExtraInfo=0xff515701;
    const auto before=data;
    for(int code:{-1,HC_NOREMOVE,HC_ACTION}){expectedCode=code;expectedMessage=WM_MOUSEMOVE;expectedData=reinterpret_cast<LPARAM>(&data);
        SetLastError(77);const auto result=EarlyMouseCapture::Forward(code,expectedMessage,expectedData,nullptr,Next);
        CHECK(result==0x76543210&&GetLastError()==88);CHECK(!std::memcmp(&data,&before,sizeof data));}
    CHECK(forwarded==3);
}
void MouseRecordCases(HWND target){
    MouseConfig config{};config.process=GetCurrentProcessId();config.root=target;config.screenScope={0,0,32,32};config.session=7;config.context=9;config.capacity=4;
    EarlyMouseCapture capture(config);InputFixture::Bind(capture);
    MSLLHOOKSTRUCT native{};native.pt={-500,111};native.time=0xfffffffeu;native.flags=LLMHF_INJECTED|LLMHF_LOWER_IL_INJECTED;
    native.mouseData=0x12340000;native.dwExtraInfo=0xff515701;
    InputFixture::modifiers=MouseControl;InputFixture::Record(capture,WM_LBUTTONDOWN,native,100);native.time=0xffffffffu;
    InputFixture::modifiers=MouseShift|MouseAlt;InputFixture::Record(capture,WM_MOUSEMOVE,native,101);native.time=0;
    InputFixture::modifiers=0;InputFixture::Record(capture,WM_LBUTTONUP,native,102);
    for(unsigned n=0;n<3;++n){Packet p{};CHECK(capture.Records().Read(n,p));CHECK(p.sequence==n+1&&p.x==-500&&p.y==111&&p.extraInfo==0xff515701);
        CHECK(p.nativeFlags==3&&p.mouseData==0x12340000&&p.sourceTime==uint32_t(0xfffffffeu+n));
        CHECK(p.fields==(ScreenPosition|SourceMilliseconds|KeyboardModifiers)&&p.pressure==0&&p.device==0&&!(p.fields&HostState));
        CHECK(p.keyStates==(n==0?MouseControl:n==1?MouseShift|MouseAlt:0u));}
    {auto modifierConfig=config;modifierConfig.capacity=8;EarlyMouseCapture all(modifierConfig);InputFixture::Bind(all);
        for(unsigned n=0;n<8;++n){InputFixture::modifiers=((n&1)?MouseShift:0u)|((n&2)?MouseControl:0u)|((n&4)?MouseAlt:0u);
            InputFixture::Record(all,WM_MOUSEMOVE,native,200+n);Packet packet{};CHECK(all.Records().Read(n,packet));CHECK(packet.keyStates==InputFixture::modifiers&&(packet.fields&KeyboardModifiers)&&!(packet.fields&HostState));}
        InputFixture::modifiers=0;
    }
    CursorPosition cursor{};CHECK(capture.Position().Read(cursor)&&cursor.visible&&cursor.x==-500&&cursor.observedQpc==102);
    CHECK(capture.Records().Status().published==3&&!capture.Records().Status().sealed); // UP retains the records.
    InputFixture::BoundaryEvent(capture,Boundary::ForegroundLost,103);
    CHECK(capture.Position().Read(cursor)&&!cursor.visible);
    InputFixture::Record(capture,WM_MOUSEMOVE,native,104);
    CHECK(capture.Records().Status().overflow==1);CHECK(capture.Position().Read(cursor)&&cursor.visible&&cursor.observedQpc==104);
    // A non-null callback also preserves forwarding/LastError; no real hook is installed.
    expectedCode=HC_ACTION;expectedMessage=WM_MOUSEMOVE;expectedData=reinterpret_cast<LPARAM>(&native);
    SetLastError(77);CHECK(EarlyMouseCapture::Forward(expectedCode,expectedMessage,expectedData,&capture,Next)==0x76543210);
    CHECK(GetLastError()==88&&capture.Status().callbacks==1&&capture.Status().forwarded==1);
}
struct LifetimeResult {DWORD ownThread=0,captureThread=0;uint64_t captured=0;double stopMs=0;bool realHook=false;};
LifetimeResult Lifecycle(HWND target){
    MouseConfig config{};config.process=GetCurrentProcessId();config.root=target;config.screenScope={0,0,32,32};config.session=7;config.context=9;config.durationMs=500;config.capacity=1024;
    EarlyMouseCapture capture(config);CHECK(capture.Start());CHECK(capture.WaitReady(2000));auto active=capture.Status();CHECK(active.thread&&active.thread!=GetCurrentThreadId()&&active.hookInstalled);
    // This window stays hidden/non-foreground. No mouse input is injected, no
    // CSP window is touched and no coordinates from other applications stored.
    const auto start=Qpc();capture.RequestStop();CHECK(capture.WaitStopped(2000));const auto end=Qpc();
    auto final=capture.Status();CHECK(final.stopped&&!final.hookInstalled&&final.error==0);CHECK(final.admitted==0);
    CHECK(final.callbacks==final.forwarded&&final.journal.sealed&&final.journal.storedWithoutLoss);
    Packet stop{};CHECK(final.journal.published==1&&capture.Records().Read(0,stop)&&stop.source==Source::Boundary&&stop.message==static_cast<uint32_t>(Boundary::Stopped));
    CHECK(!capture.Start());
    // Separate actual deadline check, 100 ms, not a user-operated test.
    config.durationMs=100;EarlyMouseCapture timed(config);CHECK(timed.Start()&&timed.WaitReady(2000)&&timed.WaitStopped(2000));
    CHECK(timed.Records().Read(0,stop)&&stop.message==static_cast<uint32_t>(Boundary::Deadline));
    CHECK(timed.Status().journal.storedWithoutLoss&&!timed.Status().hookInstalled);
    EarlyMouseCapture immediate(config);CHECK(immediate.Start());immediate.RequestStop();CHECK(immediate.WaitStopped(2000));
    CHECK(immediate.Status().stopped&&!immediate.Status().hookInstalled&&immediate.Status().error==0);
    return {GetCurrentThreadId(),final.thread,final.admitted,double(end-start)*1000/Hz(),true};
}
}
int main(){
    HWND target=HiddenWindow();CHECK(target!=nullptr);
    JournalCases();CursorCases();auto concurrent=ConcurrentLane();PenCases(target);ForwardCases();MouseRecordCases(target);auto life=Lifecycle(target);
    CHECK(DestroyWindow(target));
    std::cout<<"{\"passed\":true,\"checks\":"<<checks<<",\"packet_bytes\":"<<sizeof(Packet)
        <<",\"records_preserved\":"<<concurrent.count<<",\"display_reads\":"<<concurrent.reads
        <<",\"latest_while_simulated_renderer_blocked\":"<<concurrent.latestWhileRenderBlocked
        <<",\"concurrent_private_ms\":"<<concurrent.appendMs<<",\"real_hook_install_stop\":"<<(life.realHook?"true":"false")
        <<",\"stop_ms\":"<<life.stopMs<<",\"control_thread\":"<<life.ownThread<<",\"collector_thread\":"<<life.captureThread
        <<",\"real_input_injected\":false,\"real_host_coverage\":false,\"native_cursor_resource_bound\":false,\"native_drawing_submission\":false}\n";
}
