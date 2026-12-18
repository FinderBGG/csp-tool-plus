#include "InputTrace.cpp"
#include <thread>
#include <cstdlib>

namespace {
unsigned checks=0;
void Check(bool ok,const char* description){++checks;if(!ok){fprintf(stderr,"FAIL: %s\n",description);std::exit(2);}}
using namespace BrushLabInput;
MSLLHOOKSTRUCT Point(LONG x,LONG y,DWORD t){
    MSLLHOOKSTRUCT v{};v.pt={x,y};v.time=t;return v;
}
void Setup(CanvasMouseArchive& a,size_t capacity=64){
    a.owner=GetCurrentThreadId();a.process=GetCurrentProcessId();a.frequency=1000;
    a.root=reinterpret_cast<HWND>(uintptr_t(200));a.canvas=reinterpret_cast<HWND>(uintptr_t(201));
    a.capacity=capacity;a.points=std::make_unique<ArchivePoint[]>(capacity);a.phase=1;
}
void Stroke(CanvasMouseArchive& a,uint64_t t){
    a.ScopedPacket(WM_LBUTTONDOWN,Point(4,8,98),t,true,true);
    a.ScopedPacket(WM_MOUSEMOVE,Point(10,9,99),t+1,true,true);
    a.ScopedPacket(WM_LBUTTONUP,Point(12,12,100),t+2,true,true);
}
void BeginTail(CanvasMouseArchive& a){
    Stroke(a,700);Check(a.StartTail(63,702,12,12,a.root,900),"genuine scoped UP arms independent tail");
}
void ScopeAndBoundaryCases(){
    CanvasMouseArchive a;Setup(a);
    a.ScopedPacket(WM_MOUSEMOVE,Point(-200,43,90),300,false,true);
    Check(a.Open()&&a.count==0,"hover never stores any coordinates");
    BeginTail(a);
    a.CaptureChanged(a.root,nullptr,nullptr,false,515,905);
    a.CaptureChanged(a.root,nullptr,nullptr,false,515,906);
    Check(a.Tail(),"same proven release and duplicate notification stay passive");
    a.EndNativeUp(62);Check(a.nativeUpScope==63,"unrelated original cannot alter release scope");
    a.EndNativeUp(63);Check(a.Tail()&&!a.nativeUpScope,"real outer UP returned, passive capture alone remains");
    Stroke(a,2700);Check(a.count==6&&a.strokes==2,"independent second real-packet fixture in source order");
    a.CaptureChanged(a.root,nullptr,nullptr,false,516,2710);
    Check(!a.Open()&&a.reason==ArchiveStop::CaptureTransfer,"second unproven release is fenced");
    const auto seen=a.count.load();Stroke(a,3000);Check(a.count==seen,"no readmission after terminal boundary");
    CanvasMouseArchive unavailable;Check(!unavailable.Open(),"missing canvas does not arm");
    for(unsigned bad=0;bad<6;++bad){
        CanvasMouseArchive v;Setup(v);Stroke(v,10);
        const auto result=v.StartTail(bad==0?0:63,bad==1?11:12,bad==2?6:12,12,bad==3?nullptr:(bad==4?reinterpret_cast<HWND>(1):v.root),bad==5?10:13);
        Check(!result&&!v.Tail(),"missing or different UP/window/time declined");
    }
    CanvasMouseArchive extra;Setup(extra);BeginTail(extra);
    extra.CaptureChanged(extra.root,reinterpret_cast<HWND>(1),nullptr,false,300,901);
    Check(extra.reason==ArchiveStop::CaptureTransfer,"capture transferred to another window");
    CanvasMouseArchive stale;Setup(stale);BeginTail(stale);stale.EndNativeUp(63);
    stale.CaptureChanged(stale.root,nullptr,nullptr,false,515,901);
    Check(stale.reason==ArchiveStop::CaptureTransfer,"first same-window release after outer UP cannot be excused");
    CanvasMouseArchive dup;Setup(dup);BeginTail(dup);
    dup.CaptureChanged(dup.root,nullptr,nullptr,true,515,901);
    dup.CaptureChanged(dup.root,nullptr,nullptr,false,516,902);
    Check(dup.reason==ArchiveStop::CaptureTransfer,"known outer release counted before further capture changes");
    for(unsigned i=0;i<6;++i){
        CanvasMouseArchive v;Setup(v);BeginTail(v);const auto n=v.count.load();
        if(i==0)v.ScopedPacket(WM_LBUTTONDOWN,Point(-1,-2,60),1000,false,true);
        if(i==1)v.ScopedPacket(WM_LBUTTONDOWN,Point(4,7,60),1000,true,false);
        if(i==2)v.Close(ArchiveStop::Focus,1000);
        if(i==3)v.Close(ArchiveStop::Geometry,1000);
        if(i==4)v.Close(ArchiveStop::Command,1000);
        if(i==5)v.Close(ArchiveStop::Explicit,1000);
        Stroke(v,2010);Check(!v.Open()&&v.count==n,"outside/modifier/focus/geometry/command/OFF store no later coordinates");
    }
    CanvasMouseArchive v;Setup(v);BeginTail(v);v.CheckDeadline(15899);Check(v.Tail(),"tail available before deadline");
    v.ScopedPacket(WM_LBUTTONDOWN,Point(4,7,60),15900,true,true);
    Check(v.count==3&&v.reason==ArchiveStop::Deadline&&v.stopQpc==15900,"wait bounded on the producer");
    CanvasMouseArchive full;Setup(full,2);Stroke(full,20);
    Check(full.count==2&&full.strokes==0&&full.down&&full.reason==ArchiveStop::Capacity,"capacity keeps partial stroke without invented UP");
}
void ObserverDuringHold(const wchar_t* out,bool fileConflict){
    BrushLabInputTrace::Session s;
    s.config.canvasArchive=true;s.serial=1;s.frequency=1000;
    swprintf_s(s.path,L"%s\\observer-%s",out,fileConflict?L"conflict":L"normal");
    Check(CreateDirectoryW(s.path,nullptr)!=FALSE,"new fixture directory");
    Setup(s.archive);
    s.archive.ScopedPacket(WM_LBUTTONDOWN,Point(4,8,98),700,true,true);
    Check(s.archive.FinishHeldAfterMiss(65,700,98,4,8,s.archive.root,800),"held source opened");
    if(fileConflict){
        auto existing=BrushLabInputTrace::File(s,L"cursor-resources.json");
        Check(existing&&BrushLabInputTrace::EndFile(existing),"exclusive observer file conflict prepared");
    }
    auto& cursor=s.resources[0];cursor.owned=CopyIcon(LoadCursorW(nullptr,IDC_ARROW));
    Check(cursor.owned!=nullptr,"private cursor copy");
    s.resourcePublished=1;
    BrushLabInputTrace::WriteObserverFiles(s);
    Check(s.observerWriteOk!=fileConflict&&s.observerWriteStarted>0&&
          s.observerWriteFinished>=s.observerWriteStarted,"observer serialization reports true result");
    Check(s.archive.Tail()&&s.archive.count==1&&!s.archive.saved,"observer output leaves source open");
    Check(DestroyIcon(cursor.owned)!=FALSE,"release private cursor");cursor.owned=nullptr;
    s.archive.ScopedPacket(WM_LBUTTONUP,Point(4,8,99),902,true,true);
    Check(s.archive.reason==ArchiveStop::HeldGestureUp&&s.archive.count==2,"actual fixture up survives observer write");
    Check(BrushLabInputTrace::SaveCanvasArchive(s)&&s.savedHeldUp.qpc==902,"final archive contains the later release");
}
void ConcurrentProgress(){
    CanvasMouseArchive a;Setup(a,12000);std::atomic<bool> go{false},done{false},consistent{true};
    std::thread producer([&]{while(!go.load())std::this_thread::yield();for(unsigned i=0;i<4000;++i)Stroke(a,100+i*3);done=true;});
    std::thread observer([&]{go=true;while(!done.load()){
        const auto p=a.progress.load(std::memory_order_acquire);
        const auto n=p&0xffffffffu,completed=(p>>32)&0x7fffffffu;
        if(completed!=n/3||bool(p>>63)!=(n%3!=0))consistent=false;
    }});
    producer.join();observer.join();Check(consistent&&a.count==12000,"single publication of matching count, strokes and open state");
    std::thread one([&]{a.Close(ArchiveStop::Focus,12099);});
    std::thread two([&]{a.Close(ArchiveStop::Explicit,12100);});
    one.join();two.join();
    Check((a.reason==ArchiveStop::Focus&&a.stopQpc==12099)||(a.reason==ArchiveStop::Explicit&&a.stopQpc==12100),"first terminal cause and clock stay paired");
}
void HeldFinishCases(){
    auto press=[](CanvasMouseArchive& a){a.ScopedPacket(WM_LBUTTONDOWN,Point(4,8,98),700,true,true);};
    auto arm=[](CanvasMouseArchive& a){return a.FinishHeldAfterMiss(65,700,98,4,8,a.root,800);};
    for(unsigned v=0;v<7;++v){
        CanvasMouseArchive a;Setup(a);press(a);
        if(v==0)a.heldGate.fetch_add(1); // producer is in its publication, do not wait or steal
        if(v==1)a.ScopedPacket(WM_LBUTTONUP,Point(4,8,99),701,true,true);
        if(v==2)a.Close(ArchiveStop::Focus,750);
        const bool ok=a.FinishHeldAfterMiss(v==3?0:65,v==4?701:700,v==5?97:98,4,8,v==6?nullptr:a.root,800);
        Check(!ok&&!a.HeldMode(),"busy producer, stale DOWN, wrong window/time, closed or inactive stays unarmed");
    }
    CanvasMouseArchive stale;Setup(stale);Stroke(stale,700);
    stale.ScopedPacket(WM_LBUTTONDOWN,Point(4,8,98),780,true,true);
    Check(!arm(stale),"prior completed DOWN cannot claim later live gesture sharing time and coordinates");
    for(unsigned v=0;v<10;++v){
        CanvasMouseArchive a;Setup(a);press(a);Check(arm(a)&&a.Tail(),"strictly matched current press arms held-only tail");
        const auto n=a.count.load();
        if(v==0)a.CaptureChanged(a.root,a.canvas,a.canvas,false,500,801);
        if(v==1)a.CaptureChanged(a.root,nullptr,nullptr,true,500,801);
        if(v==2)a.ScopedPacket(WM_MOUSEMOVE,Point(4,8,99),801,false,true);
        if(v==3)a.ScopedPacket(WM_MOUSEMOVE,Point(4,8,99),801,true,false);
        if(v==4)a.Close(ArchiveStop::Focus,801);
        if(v==5)a.Close(ArchiveStop::Command,801);
        if(v==6)a.Close(ArchiveStop::Explicit,801);
        if(v==7)a.Close(ArchiveStop::Geometry,801);
        if(v==8)a.ScopedPacket(WM_LBUTTONDOWN,Point(4,8,99),801,true,true);
        if(v==9){a.CheckDeadline(5799);Check(a.Tail(),"bounded finish still available just before deadline");a.CheckDeadline(5800);}
        Stroke(a,7000);
        Check(!a.Open()&&a.count==n&&!a.heldEndCount.load(),"terminal boundary cannot append another point or fake release");
    }
    CanvasMouseArchive normal;Setup(normal);press(normal);Check(arm(normal),"held archive positive");
    normal.ScopedPacket(WM_MOUSEMOVE,Point(10,9,99),901,true,true);
    normal.ScopedPacket(WM_LBUTTONUP,Point(12,12,100),901,true,true);
    Stroke(normal,902);
    Check(normal.count==3&&normal.heldEndCount==3&&normal.strokes==1&&!normal.Open()&&
          normal.reason==ArchiveStop::HeldGestureUp&&normal.stopQpc==901&&!normal.releaseSequence,
          "exact first UP closes even with same-tick MOVE; further real DOWN remains excluded");
}

void InitialPressCases(){
    CanvasMouseArchive a;Setup(a);
    a.ScopedPacket(WM_LBUTTONDOWN,Point(4,8,98),700,true,true);
    const POINT press{4,8},nearby{4,9};
    Check(!a.FinishHeldAfterMiss(2,700,98,4,8,a.root,701,&nearby),"different window coordinate cannot start initial-press retention");
    Check(a.FinishHeldAfterMiss(2,700,98,4,8,a.root,701,&press)&&a.count==1,"initial window message retains only the real DOWN");
    a.ScopedPacket(WM_MOUSEMOVE,Point(4,8,98),702,true,true);
    a.ScopedPacket(WM_MOUSEMOVE,Point(6,9,98),703,true,true);
    a.ScopedPacket(WM_LBUTTONUP,Point(6,9,98),704,true,true);
    Check(a.reason==ArchiveStop::InitialPressUp&&a.count==4&&a.heldEndCount==4&&a.strokes==1&&
          a.points[1].qpc==702&&a.points[2].qpc==703,"all real moves, including one at DOWN, keep their order");
    Stroke(a,705);Check(a.count==4,"initial-press retention excludes the following stroke");
    CanvasMouseArchive prior;Setup(prior);
    prior.ScopedPacket(WM_LBUTTONDOWN,Point(4,8,98),700,true,true);
    prior.ScopedPacket(WM_MOUSEMOVE,Point(4,8,98),701,true,true);
    Check(!prior.FinishHeldAfterMiss(2,700,98,4,8,prior.root,702,&press)&&!prior.Tail(),"already recorded same-coordinate move is a genuine source point");
}

// Trip only the archive transition on an offline raw input fixture. This never
// sends Windows input or opens any CSP window.
int ReplayHeldFile(const wchar_t* output,const wchar_t* input,uint64_t afterCount,uint64_t when,uint64_t sourceDown,bool initial){
    BrushLabInputTrace::Session s;s.config.canvasArchive=true;s.config.creation=88;s.serial=1;s.frequency=10000000;
    wcscpy_s(s.path,output);Setup(s.archive,1024);s.archive.frequency=10000000;
    FILE* f=nullptr;if(_wfopen_s(&f,input,L"r")||!f)return 4;
    char line[512]{};if(!fgets(line,sizeof(line),f)){fclose(f);return 5;}
    uint64_t n=0;ArchivePoint lastDown{};
    while(fgets(line,sizeof(line),f)){
        uint64_t seq=0,qpc=0,extra=0;unsigned t=0,m=0,flags=0;long x=0,y=0;
        if(sscanf_s(line,"%llu,%llu,%u,%u,%ld,%ld,%u,%llu",&seq,&qpc,&t,&m,&x,&y,&flags,&extra)!=8||seq!=++n){fclose(f);return 6;}
        auto p=Point(x,y,t);p.flags=flags;p.dwExtraInfo=extra;s.archive.ScopedPacket(m,p,qpc,true,true);
        if(m==WM_LBUTTONDOWN)lastDown={qpc,extra,t,flags,m,x,y};
        const POINT press{lastDown.x,lastDown.y};
        if(n==afterCount&&!s.archive.FinishHeldAfterMiss(sourceDown,lastDown.qpc,lastDown.sourceTime,lastDown.x,lastDown.y,s.archive.root,when,initial?&press:nullptr)){
            fclose(f);return 7;
        }
    }
    fclose(f);
    // A missing source UP must remain missing even when a controller asked for one.
    if(s.archive.Open())s.archive.CheckDeadline(when+s.archive.frequency*CanvasMouseArchive::HeldLimitSeconds);
    const auto used=s.archive.count.load();
    const bool realUp=s.archive.reason.load()==ArchiveStop::HeldGestureUp&&used&&
        used==s.archive.heldEndCount.load()&&s.archive.points[used-1].message==WM_LBUTTONUP&&
        s.archive.points[used-1].qpc==s.archive.stopQpc.load();
    const ArchivePoint expected=realUp?s.archive.points[used-1]:ArchivePoint{};
    if(!BrushLabInputTrace::SaveCanvasArchive(s))return 8;
    const auto& saved=s.savedHeldUp;
    if(s.archive.points||saved.message!=expected.message||saved.qpc!=expected.qpc||saved.sourceTime!=expected.sourceTime||
       saved.x!=expected.x||saved.y!=expected.y||saved.extra!=expected.extra||saved.flags!=expected.flags)return 9;
    return 0;
}

POINTER_INPUT_TYPE gPenTestType=PT_PEN;
POINTER_PEN_INFO gPenTestHist[4]{};
UINT32 gPenTestHistCount=0;
BOOL WINAPI FakePenType(UINT32,POINTER_INPUT_TYPE* out){if(!out)return FALSE;*out=gPenTestType;return TRUE;}
BOOL WINAPI FakePenHistory(UINT32,UINT32* count,POINTER_PEN_INFO* out){
    if(!count||!out)return FALSE;
    const UINT32 n=*count<gPenTestHistCount?*count:gPenTestHistCount;
    for(UINT32 i=0;i<n;++i)out[i]=gPenTestHist[i];
    *count=gPenTestHistCount;
    return TRUE;
}
BOOL WINAPI FakePenSingle(UINT32,POINTER_PEN_INFO* out){
    if(!out||gPenTestHistCount==0)return FALSE;
    *out=gPenTestHist[0];
    return TRUE;
}

void PersistentPenGuideCases(){
    WNDCLASSW wc{};
    wc.lpfnWndProc=DefWindowProcW;
    wc.hInstance=GetModuleHandleW(nullptr);
    wc.lpszClassName=BrushLabInputTrace::kPenCanvasClassName;
    RegisterClassW(&wc);
    HWND root=CreateWindowExW(0,L"STATIC",L"PenRoot",WS_POPUP,0,0,400,400,nullptr,nullptr,wc.hInstance,nullptr);
    HWND canvas=CreateWindowExW(0,wc.lpszClassName,L"PenCanvas",WS_CHILD|WS_VISIBLE,10,10,300,300,root,nullptr,wc.hInstance,nullptr);
    Check(root&&canvas,"created persistent pen fixture windows");

    BrushLabInputTrace::Session s;
    s.config.root=root;
    s.config.owner=GetCurrentThreadId();
    s.config.persistentSession=true;
    s.penGuideFeed=std::make_unique<BrushLabGuide::GuideFeed>();

    auto makeSample=[&](UINT32 pid,LONG x,LONG y,UINT32 pFlags,UINT32 penFlags,UINT32 pressure){
        POINTER_PEN_INFO info{};
        info.pointerInfo.pointerType=PT_PEN;
        info.pointerInfo.pointerId=pid;
        info.pointerInfo.hwndTarget=canvas;
        info.pointerInfo.ptPixelLocation={x,y};
        info.pointerInfo.pointerFlags=pFlags;
        info.penFlags=penFlags;
        info.penMask=PEN_MASK_PRESSURE;
        info.pressure=pressure;
        return info;
    };

    // 1. Non-pen (PT_TOUCH) is cleanly ignored.
    gPenTestType=PT_TOUCH;
    gPenTestHistCount=1;
    gPenTestHist[0]=makeSample(7,50,50,POINTER_FLAG_DOWN|POINTER_FLAG_INCONTACT,0,500);
    MSG m{};m.hwnd=canvas;m.message=WM_POINTERDOWN;m.wParam=MAKEWPARAM(7,0);
    BrushLabInputTrace::ObservePersistentPenRemoved(s,m,FakePenType,FakePenHistory,FakePenSingle);
    BrushLabGuide::GuideEvent ev{};
    Check(!s.penGuideFeed->Pop(ev)&&s.activePenPointerId==0,"non-pen pointer ignored");

    // 2. PT_PEN DOWN -> 3-point coalesced reverse-chronological UPDATE -> UP.
    gPenTestType=PT_PEN;
    gPenTestHistCount=1;
    gPenTestHist[0]=makeSample(12,40,50,POINTER_FLAG_DOWN|POINTER_FLAG_INCONTACT,PEN_FLAG_ERASER,128);
    m.message=WM_POINTERDOWN;m.wParam=MAKEWPARAM(12,0);
    BrushLabInputTrace::ObservePersistentPenRemoved(s,m,FakePenType,FakePenHistory,FakePenSingle);
    Check(s.activePenPointerId==12&&s.activePenCanvas==canvas&&s.activePenDownQpc>0,"pen DOWN bound");

    // Hover-only UPDATE (no INCONTACT) must be skipped.
    gPenTestHist[0]=makeSample(12,45,55,POINTER_FLAG_UPDATE|POINTER_FLAG_INRANGE,PEN_FLAG_ERASER,0);
    m.message=WM_POINTERUPDATE;
    BrushLabInputTrace::ObservePersistentPenRemoved(s,m,FakePenType,FakePenHistory,FakePenSingle);

    // 3-point coalesced UPDATE (newest at index 0, oldest at index 2).
    gPenTestHistCount=3;
    gPenTestHist[2]=makeSample(12,60,70,POINTER_FLAG_UPDATE|POINTER_FLAG_INCONTACT,PEN_FLAG_ERASER,256);
    gPenTestHist[1]=makeSample(12,80,90,POINTER_FLAG_UPDATE|POINTER_FLAG_INCONTACT,PEN_FLAG_ERASER,512);
    gPenTestHist[0]=makeSample(12,100,110,POINTER_FLAG_UPDATE|POINTER_FLAG_INCONTACT,PEN_FLAG_ERASER,1000);
    BrushLabInputTrace::ObservePersistentPenRemoved(s,m,FakePenType,FakePenHistory,FakePenSingle);

    // UP with 1 final sample.
    gPenTestHistCount=1;
    gPenTestHist[0]=makeSample(12,120,130,POINTER_FLAG_UP|POINTER_FLAG_INRANGE,PEN_FLAG_ERASER,64);
    m.message=WM_POINTERUP;
    BrushLabInputTrace::ObservePersistentPenRemoved(s,m,FakePenType,FakePenHistory,FakePenSingle);

    const UINT expectedMsgs[5]={WM_LBUTTONDOWN,WM_MOUSEMOVE,WM_MOUSEMOVE,WM_MOUSEMOVE,WM_LBUTTONUP};
    const LONG expectedX[5]={40,60,80,100,120};
    const uint16_t expectedP[5]={128,256,512,1000,64};
    uint64_t prevQpc=0;
    for(int i=0;i<5;++i){
        Check(s.penGuideFeed->Pop(ev),"popped pen history event");
        Check(ev.message==expectedMsgs[i]&&ev.x==expectedX[i]&&ev.pressure==expectedP[i],
              "chronological pen history message, coordinates, and pressure preserved");
        Check(ev.flags==(BrushLabGuide::kGuideFlagPen|BrushLabGuide::kGuideFlagEraser),
              "pen + eraser flags preserved");
        Check(ev.qpc>prevQpc,"strictly monotonic QPC across coalesced history");
        prevQpc=ev.qpc;
    }
    Check(!s.penGuideFeed->Pop(ev),"no extra hover or spurious pen events");

    // 3. WM_POINTERCAPTURECHANGED aborts active pen cleanly.
    const uint64_t abortBefore=s.penGuideFeed->AbortGeneration();
    m.message=WM_POINTERCAPTURECHANGED;
    BrushLabInputTrace::ObservePersistentPenRemoved(s,m,FakePenType,FakePenHistory,FakePenSingle);
    Check(s.activePenPointerId==0&&s.penGuideFeed->AbortGeneration()>abortBefore,"pointer capture change aborts pen");

    // 4. Non-brush active tool suppresses persistent pen guide completely (0 events pushed).
    static bool gPenToolAllowed=false;
    gPenToolAllowed=false;
    BrushLabInputTrace::SetGuideToolAllowedCallback([]()noexcept->bool{return gPenToolAllowed;});
    gPenTestType=PT_PEN;
    gPenTestHistCount=1;
    gPenTestHist[0]=makeSample(21,70,80,POINTER_FLAG_DOWN|POINTER_FLAG_INCONTACT,0,600);
    m.message=WM_POINTERDOWN;m.wParam=MAKEWPARAM(21,0);
    BrushLabInputTrace::ObservePersistentPenRemoved(s,m,FakePenType,FakePenHistory,FakePenSingle);
    gPenTestHist[0]=makeSample(21,95,105,POINTER_FLAG_UPDATE|POINTER_FLAG_INCONTACT,0,700);
    m.message=WM_POINTERUPDATE;
    BrushLabInputTrace::ObservePersistentPenRemoved(s,m,FakePenType,FakePenHistory,FakePenSingle);
    gPenTestHist[0]=makeSample(21,115,125,POINTER_FLAG_UP|POINTER_FLAG_INRANGE,0,0);
    m.message=WM_POINTERUP;
    BrushLabInputTrace::ObservePersistentPenRemoved(s,m,FakePenType,FakePenHistory,FakePenSingle);
    Check(s.activePenPointerId==0&&!s.penGuideFeed->Pop(ev),"non-brush tool suppresses persistent pen guide completely");
    // Switching back to brush immediately re-enables pen guide!
    gPenToolAllowed=true;
    gPenTestHist[0]=makeSample(22,70,80,POINTER_FLAG_DOWN|POINTER_FLAG_INCONTACT,0,500);
    m.message=WM_POINTERDOWN;m.wParam=MAKEWPARAM(22,0);
    BrushLabInputTrace::ObservePersistentPenRemoved(s,m,FakePenType,FakePenHistory,FakePenSingle);
    Check(s.activePenPointerId==22&&s.penGuideFeed->Pop(ev)&&ev.message==WM_LBUTTONDOWN,"switching back to brush re-enables pen guide");
    BrushLabInputTrace::SetGuideToolAllowedCallback(nullptr);

    DestroyWindow(canvas);
    DestroyWindow(root);
}
}

namespace BrushLabInput {
struct ArchiveFixture {
    static void Run(){
        const auto root=CreateWindowExW(0,L"STATIC",L"unshown fixture",WS_POPUP,0,0,32,32,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        Check(root!=nullptr,"private hidden owner window");
        CanvasMouseArchive a;Setup(a);a.root=root;BeginTail(a);
        MouseConfig c{};c.root=root;c.process=GetCurrentProcessId();c.session=c.context=1;c.screenScope={0,0,32,32};
        c.continuous=true;c.capacity=8;c.evidenceCapacity=8;c.archive=&a;
        EarlyMouseCapture cap(c);
        cap.stopEvent_=CreateEventW(nullptr,TRUE,FALSE,nullptr);cap.primaryStopEvent_=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        const DWORD tid=GetCurrentThreadId();cap.thread_=tid;
        Check(cap.journal_.BindWriter(tid)&&cap.evidence_->BindWriter(tid),"primary source bound");
        cap.RequestPrimaryStop();Check(WaitForSingleObject(cap.primaryStopEvent_,0)==WAIT_OBJECT_0&&
             WaitForSingleObject(cap.stopEvent_,0)==WAIT_TIMEOUT,"native shutdown signals only primary while tail is authorized");
        cap.SealPrimary(Boundary::Stopped);const auto before=cap.Records().Status();
        Stroke(a,2000);const auto after=cap.Records().Status();
        Check(before.sealed&&before.published==after.published&&!after.afterSeal&&a.strokes==2,"second stroke cannot append to sealed native journal");
        cap.RequestStop();Check(WaitForSingleObject(cap.stopEvent_,0)==WAIT_OBJECT_0,"unconditional full shutdown still works");
        Check(DestroyWindow(root)!=FALSE,"fixture disposed");
    }
};
}
int wmain(int argc,wchar_t** argv){
    const bool initial=argc==7&&wcscmp(argv[6],L"initial-press")==0;
    if(argc==6||initial)return ReplayHeldFile(argv[1],argv[2],_wcstoui64(argv[3],nullptr,10),_wcstoui64(argv[4],nullptr,10),_wcstoui64(argv[5],nullptr,10),initial);
    if(argc!=2)return 3;
    ScopeAndBoundaryCases();ConcurrentProgress();HeldFinishCases();InitialPressCases();PersistentPenGuideCases();BrushLabInput::ArchiveFixture::Run();
    ObserverDuringHold(argv[1],false);ObserverDuringHold(argv[1],true);
    BrushLabInputTrace::Session s;s.config.canvasArchive=true;s.config.creation=88;s.serial=1;s.frequency=1000;
    wcscpy_s(s.path,argv[1]);Setup(s.archive);BeginTail(s.archive);Stroke(s.archive,1800);
    s.archive.Close(ArchiveStop::Focus,1802);
    Check(BrushLabInputTrace::SaveCanvasArchive(s)&&s.archive.saved,"cutoff is serialized after source is drained");
    Check(s.archive.progress==CanvasMouseArchive::Progress(5,1,true)&&!s.archive.points,"cutoff packet omitted; successful archive freed");
    Check(!s.savedHeldUp.qpc&&!s.savedHeldUp.message,"no terminal proof on a focus boundary");
    printf("{\"passed\":true,\"checks\":%u,\"ordinary_release_keeps_second_source\":true,\"new_hook_installed_in_fixture\":false,\"native_calls_issued\":0}\n",checks);
    return 0;
}
