#include "InputTraceDispatch.h"
#include "CursorResource.h"
#include "WindowScope.h"
#include "InputJournal.h"
#include "CanvasInteraction.h"
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace BrushLabInputTrace;
static std::atomic<unsigned> checks{0};static unsigned originalCalls=0;static constexpr DWORD Marker=0x13579;
#define CHECK(x) do{++checks;if(!(x)){fprintf(stderr,"FAIL line %d: %s error=%lu\n",__LINE__,#x,GetLastError());std::exit(2);}}while(0)
static LRESULT WINAPI Original(const MSG* m,uint32_t caller){++originalCalls;CHECK(m->message==WM_MOUSEMOVE&&caller==123);CHECK(GetLastError()==Marker);SetLastError(Marker+1);return -12345;}
static LRESULT WINAPI Throws(const MSG*,uint32_t){++originalCalls;RaiseException(0xe1234567,0,0,nullptr);return 0;}
static bool CatchDispatch(const MSG* m){__try{Dispatch(m,123,Throws);}__except(GetExceptionCode()==0xe1234567?EXCEPTION_EXECUTE_HANDLER:EXCEPTION_CONTINUE_SEARCH){return true;}return false;}
static HCURSOR WINAPI FakeCursor(HCURSOR c){++originalCalls;CHECK(c==nullptr&&GetLastError()==Marker);SetLastError(Marker+1);return reinterpret_cast<HCURSOR>(uintptr_t(123));}
static DWORD WINAPI WrongThread(void* p){Removed(static_cast<MSG*>(p));auto t=Begin(static_cast<MSG*>(p));CHECK(!t.session);End(t,false,0);TipDisplayReplaced();return 0;}
static DWORD WINAPI WrongReadThread(void* p){auto& read=*static_cast<MouseRead*>(p);BrushLabInput::Packet packet{};CHECK(!ReadMouse(read,0,packet));CHECK(!AckMouse(read,read.begin));EndMouseRead(read);CHECK(read.opaque);MouseRead extra{};CHECK(!BeginMouseRead(read.dispatch.hwnd,extra));return 0;}
static bool allowExpectedCapture=false;static unsigned policyCalls=0;
static bool FencePolicy(const BoundaryInfo& b)noexcept{++policyCalls;return !(allowExpectedCapture&&b.message==WM_CAPTURECHANGED&&b.lParam==0);}
static LRESULT WINAPI BoundaryOriginal(const MSG*,uint32_t){++originalCalls;CHECK(!Active()&&Status().fenced);CHECK(GetLastError()==Marker);SetLastError(Marker+2);return 0x123498;}
static DWORD WINAPI WrongBoundaryThread(void* p){const auto w=static_cast<HWND>(p);CHECK(!ObserveBoundary(w,WM_COMMAND,7,9,BoundaryOrigin::SendMessage));return 0;}
static void CanvasInteractionCases(Configuration config,const MSG& mouse){
    using namespace BrushLabInput;
    config.continuous=true;
    for(unsigned variant=0;variant<9;++variant){
        CHECK(TestAccess::BeginSession(config,8,2));
        Packet down{};down.session=1;down.context=1;down.source=Source::MouseLowLevel;
        down.message=WM_LBUTTONDOWN;down.observedQpc=100;down.targetWindow=UINT_PTR(config.root);
        down.fields=MouseHitScope|KeyboardModifiers;down.mouseHitScope=unsigned(MouseScope::Canvas);
        CHECK(TestAccess::AppendMouse(down));
        auto token=Begin(&mouse);MouseRead lease{};CHECK(BeginMouseRead(config.root,lease)&&lease.published==1);
        Packet copied{};CHECK(ReadMouse(lease,0,copied)&&AckMouse(lease,1));
        auto up=down;up.message=WM_LBUTTONUP;up.observedQpc=200;
        if(variant!=1)CHECK(TestAccess::AppendMouse(up));
        if(variant==7){auto edge=up;edge.source=Source::Boundary;edge.message=unsigned(Boundary::ScopeLeft);CHECK(TestAccess::AppendMouse(edge));}
        auto click=down;click.targetWindow=UINT_PTR(config.panel);click.mouseHitScope=unsigned(MouseScope::NonCanvas);
        click.observedQpc=300;
        if(variant==2)click.fields=KeyboardModifiers;
        if(variant==3)click.mouseHitScope=unsigned(MouseScope::Canvas);
        if(variant==4)click.keyStates=MouseControl;
        if(variant==5)click.extraInfo=0xff515780;
        if(variant==6)click.targetWindow=0;
        if(variant==8)click.context=2;
        CHECK(TestAccess::AppendMouse(click));
        SetLastError(Marker);
        CHECK(RecentOutsideDown(lease,1,1,100,copied)==(variant==0)&&GetLastError()==Marker);
        if(variant==0){
            CHECK(copied.sequence==3&&copied.targetWindow==click.targetWindow&&copied.observedQpc==300);
            const auto stroke=ReadOutsideStroke(lease,copied);
            CHECK(stroke.session==1&&stroke.downHit==down.targetWindow&&stroke.downSequence==1&&
                  stroke.upSequence==2&&stroke.clickSequence==3&&stroke.upQpc==200);
            auto wrong=copied;wrong.targetWindow=down.targetWindow;
            CHECK(!ReadOutsideStroke(lease,wrong).downSequence);
            CHECK(!RecentOutsideDown(lease,3,1,100,copied)&&!RecentOutsideDown(lease,1,1,301,copied));
        }
        CHECK(!ReadMouse(lease,1,copied)&&!AckMouse(lease,2)&&TestAccess::MouseBegin()==0);
        EndMouseRead(lease);CHECK(TestAccess::MouseBegin()==1&&!RecentOutsideDown(lease,1,1,100,copied));
        End(token,true,0);Stop();TestAccess::Finish();
    }
    // The online identity survives reclaim even when the diagnostic prefix
    // never held the down. Neither lookup authorizes a prefix acknowledgement.
    for(size_t evidenceCapacity:{size_t(1),size_t(2)}){
        CHECK(TestAccess::BeginSession(config,3,evidenceCapacity));
        Packet input{};input.source=Source::MouseLowLevel;input.session=1;input.context=1;
        input.fields=KeyboardModifiers;input.observedQpc=10;input.message=WM_MOUSEMOVE;
        CHECK(TestAccess::AppendMouse(input));
        input.message=WM_LBUTTONDOWN;input.observedQpc=20;input.fields|=MouseHitScope;
        input.mouseHitScope=unsigned(MouseScope::Canvas);input.targetWindow=UINT_PTR(config.root);
        CHECK(TestAccess::AppendMouse(input));
        auto token=Begin(&mouse);MouseRead first{};Packet copied{};
        CHECK(BeginMouseRead(config.root,first)&&ReadMouse(first,0,copied)&&ReadMouse(first,1,copied)&&AckMouse(first,2));
        EndMouseRead(first);CHECK(TestAccess::MouseBegin()==2);
        input.message=WM_LBUTTONUP;input.observedQpc=30;CHECK(TestAccess::AppendMouse(input));
        input.message=WM_MOUSEMOVE;input.observedQpc=40;CHECK(TestAccess::AppendMouse(input));
        input.message=WM_LBUTTONDOWN;input.observedQpc=50;input.mouseHitScope=unsigned(MouseScope::NonCanvas);
        input.targetWindow=UINT_PTR(config.panel);CHECK(TestAccess::AppendMouse(input));
        MouseRead current{};CHECK(BeginMouseRead(config.root,current)&&RecentOutsideDown(current,2,1,20,copied));
        const auto stroke=ReadOutsideStroke(current,copied);
        CHECK(stroke.downSequence==2&&stroke.upSequence==3&&stroke.clickSequence==5&&
              stroke.downHit==UINT_PTR(config.root));
        CHECK(!AckMouse(current,3)&&TestAccess::MouseBegin()==2);
        EndMouseRead(current);End(token,true,0);Stop();TestAccess::Finish();
    }
}
static BrushLabInput::Packet SourcePoint(const Configuration& c,unsigned sequence,UINT message,
                                        BrushLabInput::MouseScope scope=BrushLabInput::MouseScope::Unknown){
    using namespace BrushLabInput;
    Packet p{};
    p.session=1;p.context=1;p.source=Source::MouseLowLevel;p.message=message;
    p.observedQpc=uint64_t(sequence)*10;p.sourceTime=sequence;
    p.x=int(sequence)*2;p.y=-int(sequence);p.fields=KeyboardModifiers;
    if(scope!=MouseScope::Unknown){
        p.fields|=MouseHitScope;p.mouseHitScope=unsigned(scope);
        p.targetWindow=UINT_PTR(scope==MouseScope::Canvas?c.root:c.panel);
    }
    return p;
}

static void LongOutsideStrokeCases(Configuration config,const MSG& mouse){
    using namespace BrushLabInput;
    config.continuous=true;
    for(unsigned variant=0;variant<3;++variant){
        CHECK(TestAccess::BeginSession(config,8192,1));
        unsigned sequence=0;
        auto append=[&](UINT msg,MouseScope scope=MouseScope::Unknown){
            const auto p=SourcePoint(config,++sequence,msg,scope);
            CHECK(TestAccess::AppendMouse(p));
            return sequence;
        };
        // The prior stroke is complete. The second stroke is separated from it
        // by more than 1024 hover events, and itself has 4097 real moves.
        append(WM_LBUTTONDOWN,MouseScope::Canvas);append(WM_MOUSEMOVE);append(WM_LBUTTONUP);
        for(unsigned i=0;i<1025;++i)append(WM_MOUSEMOVE);
        const auto down=append(WM_LBUTTONDOWN,MouseScope::Canvas);
        for(unsigned i=0;i<4097;++i){
            auto move=SourcePoint(config,++sequence,WM_MOUSEMOVE);
            if(i==2048&&variant==1)move.keyStates=MouseControl;
            if(i==2048&&variant==2)move.source=Source::HostDispatch;
            CHECK(TestAccess::AppendMouse(move));
        }
        const auto up=append(WM_LBUTTONUP);
        for(unsigned i=0;i<1025;++i)append(WM_MOUSEMOVE);
        const auto click=append(WM_LBUTTONDOWN,MouseScope::NonCanvas);
        auto token=Begin(&mouse);MouseRead lease{};Packet packet{};
        CHECK(BeginMouseRead(config.root,lease));
        CHECK(RecentOutsideDown(lease,down,1,10ull*down,packet)&&packet.sequence==click);
        const auto stroke=ReadOutsideStroke(lease,packet);
        if(variant==0){
            CHECK(stroke.session==1&&stroke.context==1&&stroke.downHit==UINT_PTR(config.root));
            CHECK(stroke.downSequence==down&&stroke.upSequence==up&&stroke.clickSequence==click);
            CHECK(stroke.downQpc==10ull*down&&stroke.upQpc==10ull*up&&stroke.clickQpc==10ull*click);
        }else CHECK(!stroke.downSequence&&!stroke.upSequence&&!stroke.clickSequence);
        CHECK(!AckMouse(lease,click)&&TestAccess::MouseBegin()==0);
        EndMouseRead(lease);End(token,true,0);Stop();TestAccess::Finish();
    }
}

static std::vector<std::string> CsvCells(const std::string& line){
    std::istringstream source(line);std::vector<std::string> cells;std::string cell;
    while(std::getline(source,cell,','))cells.push_back(cell);
    return cells;
}

static void SavedOutsideStrokeCase(Configuration config,const MSG& mouse){
    using namespace BrushLabInput;
    config.continuous=true;
    const auto base=std::filesystem::path(config.output);
    auto save=[&](bool matched){
        const auto out=base/((matched?L"outside-save-":L"outside-unmatched-")+std::to_wstring(GetCurrentProcessId()));
        CHECK(CreateDirectoryW(out.c_str(),nullptr));wcscpy_s(config.output,out.c_str());
        CHECK(TestAccess::BeginSession(config,96,1));
        for(unsigned i=1;i<=72;++i){
            UINT message=WM_MOUSEMOVE;auto scope=MouseScope::Unknown;
            if(i==2||i==67){message=WM_LBUTTONDOWN;scope=MouseScope::Canvas;}
            if(i==65||i==71){message=WM_LBUTTONDOWN;scope=MouseScope::NonCanvas;}
            if(i==63||i==66||i==69||i==72)message=WM_LBUTTONUP;
            CHECK(TestAccess::AppendMouse(SourcePoint(config,i,message,scope)));
            if(i==11){
                auto token=Begin(&mouse);MouseRead lease{};Packet p{};
                CHECK(BeginMouseRead(config.root,lease)&&lease.published==11);
                for(unsigned index=0;index<11;++index)CHECK(ReadMouse(lease,index,p)&&p.sequence==index+1);
                CHECK(AckMouse(lease,11));EndMouseRead(lease);End(token,true,0);
                CHECK(TestAccess::MouseBegin()==11);
            }
            if(i==65){
                auto token=Begin(&mouse);MouseRead lease{};Packet click{};
                CHECK(BeginMouseRead(config.root,lease)&&RecentOutsideDown(lease,2,1,20,click)&&click.sequence==65);
                const auto stroke=ReadOutsideStroke(lease,click);
                CHECK(stroke.downSequence==2&&stroke.upSequence==63&&stroke.clickSequence==65);
                const BoundStrokeStart start{1,1,UINT_PTR(config.root),matched?2ull:3ull,20};
                CHECK(bool(PinStoppedOutsideStroke(lease,click,start).downSequence)==matched);
                EndMouseRead(lease);End(token,true,0);
                CHECK(TestAccess::MouseBegin()==11);
            }
        }
        Stop();CHECK(TestAccess::Drained()&&TestAccess::SaveSession());
        CHECK(TestAccess::MouseBegin()==11);
        TestAccess::Finish();
        std::ifstream summary(out/L"session.json");std::ostringstream text;text<<summary.rdbuf();
        const auto json=text.str();CHECK(summary.is_open());
        auto object=[&](const char* key){
            const auto section=json.find(key);CHECK(section!=std::string::npos);
            const auto end=json.find('}',section);CHECK(end!=std::string::npos);
            return json.substr(section,end-section+1);
        };
        auto field=[](const std::string& obj,const char* value){
            auto pos=obj.find(value);CHECK(pos!=std::string::npos);
            const auto next=obj[pos+std::char_traits<char>::length(value)];CHECK(next==','||next=='}');
        };
        const auto latest=object("\"last_outside_click_source\"");
        for(const auto key:{"\"matched\":true","\"down_sequence\":67","\"up_sequence\":69","\"click_sequence\":71"})
            field(latest,key);
        const auto pinned=object("\"unacknowledged_outside_stroke\"");
        if(matched){
            for(const auto key:{"\"first_sequence\":12","\"last_sequence\":63","\"points\":52","\"saved\":true","\"click_sequence\":65"})
                field(pinned,key);
        }else{
            field(pinned,"\"saved\":false");field(pinned,"\"points\":0");
            CHECK(!std::filesystem::exists(out/L"unacknowledged-stroke.csv"));
        }
        return out;
    };
    save(false);
    const auto out=save(true);
    std::ifstream csv(out/L"unacknowledged-stroke.csv");std::string line;
    CHECK(csv.is_open()&&std::getline(csv,line));
    const auto header=CsvCells(line);
    auto index=[&](const char* name){
        for(size_t i=0;i<header.size();++i)if(header[i]==name)return i;
        CHECK(false);return size_t(0);
    };
    const auto seq=index("sequence"),msg=index("message"),x=index("x"),y=index("y"),clock=index("qpc");
    for(unsigned i=12;i<=63;++i){
        CHECK(std::getline(csv,line));auto cells=CsvCells(line);CHECK(cells.size()==header.size());
        const auto p=SourcePoint(config,i,i==63?WM_LBUTTONUP:WM_MOUSEMOVE);
        CHECK(std::stoull(cells[seq])==i&&std::stoul(cells[msg])==p.message&&
              std::stoi(cells[x])==p.x&&std::stoi(cells[y])==p.y&&std::stoull(cells[clock])==p.observedQpc);
    }
    CHECK(!std::getline(csv,line)&&csv.eof());
}
static void OutsideStrokeCases(){
    using namespace BrushLabInput;
    Packet p{};p.session=3;p.context=1;p.fields=KeyboardModifiers;p.source=Source::MouseLowLevel;
    auto add=[&](std::vector<Packet>& path,UINT message,MouseScope scope=MouseScope::Unknown){
        auto packet=p;packet.sequence=path.size()+1;packet.observedQpc=packet.sequence*5;
        packet.message=message;
        if(scope!=MouseScope::Unknown){
            packet.fields|=MouseHitScope;packet.mouseHitScope=unsigned(scope);
            packet.targetWindow=scope==MouseScope::Canvas?100:777;
        }
        path.push_back(packet);
    };
    std::vector<Packet> two;
    for(int i=0;i<2;++i){
        add(two,WM_LBUTTONDOWN,MouseScope::Canvas);add(two,WM_MOUSEMOVE);add(two,WM_LBUTTONUP);
    }
    add(two,WM_MOUSEMOVE);add(two,WM_LBUTTONDOWN,MouseScope::NonCanvas);
    auto match=[](const std::vector<Packet>& path,int missing=-1){
        return StrokeBeforeOutsideDown(path.back(),[&](uint64_t index,Packet& packet){
            if(index>=path.size() || int64_t(index)==missing)return false;
            packet=path[size_t(index)];return true;
        });
    };
    const auto second=match(two);
    CHECK(second.downSequence==4&&second.upSequence==6&&second.clickSequence==8&&second.downHit==100);
    for(int variant=0;variant<12;++variant){
        auto bad=two;
        switch(variant){
        case 0:bad[4].sequence++;break;
        case 1:bad[4].context++;break;
        case 2:bad[4].session++;break;
        case 3:bad[4].source=Source::Boundary;break;
        case 4:bad[4].observedQpc=bad[5].observedQpc+1;break;
        case 5:bad[4].extraInfo=0xff515780;break;
        case 6:bad[6].keyStates=MouseControl;break;
        case 7:bad[5].message=WM_MOUSEMOVE;break;
        case 8:bad[2].message=WM_LBUTTONDOWN;break;
        case 9:bad[3].fields&=~uint32_t(MouseHitScope);break;
        case 10:bad.back().targetWindow=0;break;
        case 11:bad.back().mouseHitScope=uint32_t(MouseScope::Unknown);break;
        }
        CHECK(!match(bad).downSequence);
    }
    CHECK(!match(two,3).downSequence);
    std::vector<Packet> tail;add(tail,WM_LBUTTONDOWN,MouseScope::Canvas);
    for(unsigned i=0;i<1022;++i)add(tail,WM_MOUSEMOVE);
    add(tail,WM_LBUTTONUP);add(tail,WM_LBUTTONDOWN,MouseScope::NonCanvas);
    CHECK(match(tail).downSequence==1);
    tail.pop_back();add(tail,WM_MOUSEMOVE);add(tail,WM_LBUTTONDOWN,MouseScope::NonCanvas);
    CHECK(!match(tail).downSequence);
}
static void FenceCases(Configuration config,const MSG& mouse){
    config.continuous=true;config.durationMs=0;SetBoundaryPolicy(FencePolicy);
    BrushLabInput::Packet point{};point.session=1;point.context=1;point.source=BrushLabInput::Source::MouseLowLevel;point.message=WM_LBUTTONDOWN;point.x=31;point.y=41;point.extraInfo=99;
    MSG key=mouse;key.message=WM_KEYDOWN;key.wParam='Z';
    CHECK(TestAccess::BeginSession(config,4,2)&&TestAccess::AppendMouse(point));
    AfterGet(&key,-1);AfterGet(&key,0);AfterPeek(&key,TRUE,PM_NOREMOVE);CHECK(Active()&&!Status().fenced);
    SetLastError(Marker);AfterGet(&key,TRUE);auto s=Status();
    CHECK(!Active()&&s.fenced&&s.boundary.origin==BoundaryOrigin::Removed&&s.boundary.cause==BoundaryCause::Keyboard);
    CHECK(s.boundary.message==WM_KEYDOWN&&s.boundary.window==config.root&&s.boundary.wParam=='Z'&&s.boundary.qpc&&s.boundary.epoch==2&&s.boundary.published==1&&s.boundary.released==0&&GetLastError()==Marker);
    CHECK(!Begin(&mouse).session&&TestAccess::MouseBegin()==0);TestAccess::Finish();
    // Dispatch-only boundaries stop admission before the true callback and keep
    // its actual result/LastError. No expected "done" result is fabricated.
    CHECK(TestAccess::BeginSession(config));SetLastError(Marker);CHECK(Dispatch(&key,0,BoundaryOriginal)==0x123498&&GetLastError()==Marker+2);CHECK(Status().boundary.origin==BoundaryOrigin::Dispatch);TestAccess::Finish();
    for(const auto origin:{BoundaryOrigin::SendMessage,BoundaryOrigin::SendMessageTimeout,BoundaryOrigin::SendNotifyMessage,BoundaryOrigin::CallWindowProc,BoundaryOrigin::DefWindowProc,BoundaryOrigin::LifecycleApi}){
        CHECK(TestAccess::BeginSession(config,2));SetLastError(Marker);CHECK(ObserveBoundary(config.root,WM_COMMAND,73,91,origin)&&GetLastError()==Marker);
        s=Status();CHECK(s.fenced&&s.boundary.origin==origin&&s.boundary.cause==BoundaryCause::Command&&s.boundary.wParam==73&&s.boundary.lParam==91);TestAccess::Finish();
    }
    CHECK(TestAccess::BeginSession(config,4));
    auto thread=CreateThread(nullptr,0,WrongBoundaryThread,config.root,0,nullptr);CHECK(thread&&WaitForSingleObject(thread,1000)==WAIT_OBJECT_0);CloseHandle(thread);
    CHECK(!ObserveBoundary(GetDesktopWindow(),WM_COMMAND,0,0,BoundaryOrigin::SendMessage));
    CHECK(!ObserveBoundary(config.panel,WM_COMMAND,0,0,BoundaryOrigin::SendMessage)&&!ObserveBoundary(config.panel,WM_CLOSE,0,0,BoundaryOrigin::Dispatch));
    const auto panelChild=CreateWindowExW(0,L"STATIC",L"Private OFF child",WS_CHILD,0,0,10,10,config.panel,nullptr,GetModuleHandleW(nullptr),nullptr);CHECK(panelChild);
    const auto priorPolicy=policyCalls;
    CHECK(!ObserveBoundary(config.root,WM_KILLFOCUS,reinterpret_cast<WPARAM>(config.panel),0,BoundaryOrigin::CallWindowProc));
    CHECK(!ObserveBoundary(config.root,WM_KILLFOCUS,reinterpret_cast<WPARAM>(panelChild),0,BoundaryOrigin::CallWindowProc));
    CHECK(!ObserveBoundary(config.root,WM_ACTIVATE,WA_INACTIVE,reinterpret_cast<LPARAM>(config.panel),BoundaryOrigin::CallWindowProc));
    CHECK(Active()&&policyCalls==priorPolicy);CHECK(DestroyWindow(panelChild));
    CHECK(!ObserveBoundary(config.root,WM_NOTIFY,0,0,BoundaryOrigin::SendMessage)&&!ObserveBoundary(config.root,WM_PAINT,0,0,BoundaryOrigin::Dispatch));
    allowExpectedCapture=true;CHECK(!ObserveBoundary(config.root,WM_CAPTURECHANGED,0,0,BoundaryOrigin::CallWindowProc)&&Active());
    allowExpectedCapture=false;CHECK(ObserveBoundary(config.root,WM_CAPTURECHANGED,0,1,BoundaryOrigin::CallWindowProc)&&!Active());TestAccess::Finish();
    for(unsigned pass=0;pass<5;++pass){
        CHECK(TestAccess::BeginSession(config,2));
        if(pass==0)CHECK(ObserveBoundary(config.root,WM_KILLFOCUS,reinterpret_cast<WPARAM>(config.root),0,BoundaryOrigin::SendMessage));
        if(pass==1)CHECK(ObserveBoundary(config.root,WM_ACTIVATE,WA_ACTIVE,reinterpret_cast<LPARAM>(config.panel),BoundaryOrigin::SendMessage));
        if(pass==2)CHECK(ObserveBoundary(config.root,WM_ACTIVATE,MAKEWPARAM(WA_INACTIVE,1),reinterpret_cast<LPARAM>(config.panel),BoundaryOrigin::SendMessage));
        if(pass==3)CHECK(ObserveBoundary(config.root,WM_DESTROY,reinterpret_cast<WPARAM>(config.panel),reinterpret_cast<LPARAM>(config.panel),BoundaryOrigin::SendMessage));
        if(pass==4)CHECK(ObserveBoundary(config.root,WM_COMMAND,reinterpret_cast<WPARAM>(config.panel),reinterpret_cast<LPARAM>(config.panel),BoundaryOrigin::SendMessage));
        CHECK(Status().fenced&&!Active());TestAccess::Finish();
    }
    // A frozen boundary invalidates old native-read admission but preserves
    // already-acknowledged prefix reclaim and the unacknowledged source tail.
    CHECK(TestAccess::BeginSession(config,4,2));CHECK(TestAccess::AppendMouse(point));point.message=WM_MOUSEMOVE;point.x=32;CHECK(TestAccess::AppendMouse(point));point.x=33;CHECK(TestAccess::AppendMouse(point));point.message=WM_LBUTTONUP;point.x=34;CHECK(TestAccess::AppendMouse(point));
    auto dispatch=Begin(&mouse);MouseRead read{};CHECK(BeginMouseRead(config.root,read));BrushLabInput::Packet copied{};
    CHECK(ReadMouse(read,0,copied)&&AckMouse(read,1)&&ReadMouse(read,1,copied));
    CHECK(Status().evidenceTruncated&&!Status().diagnosticTruncated);
    CHECK(ObserveBoundary(config.root,WM_COMMAND,0,0,BoundaryOrigin::SendMessage));
    CHECK(!ReadMouse(read,2,copied)&&!AckMouse(read,3)&&!TestAccess::WriteMouseSuffix());
    EndMouseRead(read);CHECK(TestAccess::MouseBegin()==1);End(dispatch,true,77);CHECK(TestAccess::Drained()&&TestAccess::WriteMouseSuffix()&&TestAccess::MouseBegin()==1);TestAccess::Finish();
    for(const auto reason:{BrushLabInput::Boundary::ForegroundLost,BrushLabInput::Boundary::ScopeLeft,BrushLabInput::Boundary::CaptureFailure,BrushLabInput::Boundary::Deadline}){
        CHECK(TestAccess::BeginSession(config,4));point.source=BrushLabInput::Source::Boundary;point.message=uint32_t(reason);point.observedQpc=9988;
        TestAccess::SourceBoundary(point);s=Status();CHECK(s.fenced&&!Active()&&s.boundary.origin==BoundaryOrigin::Source&&s.boundary.message==uint32_t(reason)&&s.boundary.qpc==9988&&s.boundary.published==1&&TestAccess::MouseBegin()==0);TestAccess::Finish();
    }
    CHECK(TestAccess::BeginSession(config,4));point.source=BrushLabInput::Source::Boundary;point.message=uint32_t(BrushLabInput::Boundary::Stopped);TestAccess::SourceBoundary(point);CHECK(Active()&&!Status().fenced);Stop();TestAccess::Finish();
    CHECK(policyCalls>0);SetBoundaryPolicy(nullptr);
}
static void JournalSlotCases(){
    using namespace BrushLabInput;
    constexpr uint64_t capacity=513;
    Journal journal(capacity,true);
    CHECK(journal.BindWriter(1)&&journal.BindConsumer(2));
    for(uint64_t pass=0;pass<2;++pass){
        for(uint64_t i=0;i<capacity;++i){
            const auto index=pass*capacity+i;
            Packet p{},result{};
            if(pass==0){p.source=Source::PenHistory;p.pressure=uint32_t(i+1);p.tiltX=-42;p.tiltY=20;p.fields=Pressure|TiltX|TiltY;}
            p.observedQpc=index+900;p.x=int32_t(i);p.y=-int32_t(i);
            CHECK(!journal.Read(index,result)&&journal.Append(p,1));
            CHECK(journal.ReadForConsumer(index,result,2)&&result.sequence==index+1&&result.observedQpc==p.observedQpc&&
                  result.x==p.x&&result.y==p.y&&result.pressure==p.pressure&&result.tiltX==p.tiltX&&
                  result.tiltY==p.tiltY&&result.fields==p.fields&&result.source==p.source);
        }
        CHECK(journal.ReleaseThrough((pass+1)*capacity,2));
        Packet result{};CHECK(!journal.Read(pass*capacity,result));
    }
    CHECK(journal.Seal(1)&&journal.Status().accountedWithoutLoss);
}
static void ReleaseDispatchCases(Configuration config, MSG message){
    config.continuous=true;
    message.message=WM_LBUTTONUP;
    message.wParam=0;
    for(unsigned variant=0;variant<8;++variant){
        CHECK(TestAccess::BeginSession(config,8));
        BrushLabInput::Packet up{};
        up.message=WM_LBUTTONUP;up.session=1;up.context=1;up.sourceTime=message.time;
        up.x=message.pt.x;up.y=message.pt.y;up.extraInfo=static_cast<uint64_t>(GetMessageExtraInfo());up.observedQpc=1;
        if(variant==3)++up.x;
        if(variant==4)++up.sourceTime;
        CHECK(TestAccess::AppendMouse(up));
        auto outer=Begin(&message);
        CHECK(outer.session && outer.depth==1);
        MouseRead lease{};
        CHECK(BeginMouseRead(config.root,lease));
        BrushLabInput::Packet record{};
        CHECK(ReadMouse(lease,0,record) && record.sequence==1);
        if(variant!=2)CHECK(AckMouse(lease,1));
        if(variant==5)++lease.dispatchScope;
        SetLastError(Marker);
        TrackReleaseReturn(lease,1);
        CHECK(!ReleaseReturnQpc(1,1) && GetLastError()==Marker);
        EndMouseRead(lease);
        // Both halves of a nested click can return before the original window UP.
        MSG click=message;click.message=WM_LBUTTONDOWN;
        auto nested=Begin(&click);CHECK(nested.session && nested.depth==2);
        End(nested,true,0);
        nested=Begin(&message);CHECK(nested.session && nested.depth==2);
        End(nested,true,0);
        CHECK(!ReleaseReturnQpc(1,1));
        if(variant==6)Stop();
        if(variant==7)ObserveBoundary(config.root,WM_COMMAND,1,0,BoundaryOrigin::Removed);
        End(outer,variant!=1,0);
        CHECK((ReleaseReturnQpc(1,1)!=0)==(variant==0));
        CHECK(!ReleaseReturnQpc(2,1) && !ReleaseReturnQpc(1,2));
        Stop();CHECK(!ReleaseReturnQpc(1,1));TestAccess::Finish();
    }
}
int wmain(int argc,wchar_t** argv){
    CHECK(argc==2);
    JournalSlotCases();
    HWND root=CreateWindowExW(0,L"STATIC",L"Private input trace root",WS_OVERLAPPED,0,0,160,160,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    HWND panel=CreateWindowExW(WS_EX_TOOLWINDOW,L"STATIC",L"Private input trace panel",WS_OVERLAPPED,160,0,160,160,root,nullptr,GetModuleHandleW(nullptr),nullptr);
    CHECK(root&&panel&&!IsWindowVisible(root)&&!IsWindowVisible(panel));
    CHECK(GetWindow(panel,GW_OWNER)==root&&BrushLabInput::RootOwner(panel)==root);
    Configuration config{};config.root=root;config.panel=panel;config.owner=GetCurrentThreadId();config.creation=1;config.durationMs=100;
    const auto dpi=SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    GetWindowRect(root,&config.rootScreen);GetWindowRect(panel,&config.panelScreen);wcscpy_s(config.output,argv[1]);strcpy_s(config.dllSha,"private-test-no-host");
    if(dpi)SetThreadDpiAwarenessContext(dpi);
    MSG message{};message.hwnd=root;message.message=WM_MOUSEMOVE;message.time=0xfffffff0;message.pt={17,-33};message.wParam=MK_LBUTTON;message.lParam=MAKELPARAM(7,9);
    SetLastError(Marker);CHECK(Dispatch(&message,123,Original)==-12345&&GetLastError()==Marker+1&&originalCalls==1);
    SetLastError(Marker);TipState(false);TipDisplayReplaced();CHECK(GetLastError()==Marker&&Status().tipDisplayReplaced==0);
    CHECK(TestAccess::BeginSession(config));
    CHECK(!Status().tipModeInitial&&!Status().tipModeLastObserved&&Status().tipDisplayReplaced==0);
    SetLastError(Marker);TipState(true);TipState(true);
    CHECK(GetLastError()==Marker&&Status().tipModeChanges==1&&Status().tipModeLastObserved&&Status().tipDisplayReplaced==0);
    TipDisplayReplaced();TipDisplayReplaced();TipDisplayReplaced();
    CHECK(GetLastError()==Marker&&Status().tipDisplayReplaced==3);
    SetLastError(Marker);AfterGet(&message,-1);AfterGet(&message,0);AfterPeek(&message,1,PM_NOREMOVE);AfterPeek(&message,0,PM_REMOVE);
    CHECK(TestAccess::InspectHost(1)==0&&GetLastError()==Marker);
    AfterGet(&message,1);AfterPeek(&message,1,PM_REMOVE);CHECK(TestAccess::InspectHost(1)==2&&GetLastError()==Marker);
    const auto originalMessage=message;CHECK(Dispatch(&message,123,Original)==-12345&&GetLastError()==Marker+1&&originalCalls==2);
    CHECK(!memcmp(&message,&originalMessage,sizeof(message))&&TestAccess::InspectHost(2)==1&&TestAccess::InspectHost(3)==1);
    CHECK(CatchDispatch(&message)&&TestAccess::Drained()&&TestAccess::InspectHost(3)==2);
    HANDLE thread=CreateThread(nullptr,0,WrongThread,&message,0,nullptr);CHECK(thread&&WaitForSingleObject(thread,1000)==WAIT_OBJECT_0);CloseHandle(thread);
    CHECK(TestAccess::InspectHost(1)==2&&Status().tipDisplayReplaced==3);MSG excluded=message;excluded.hwnd=panel;Removed(&excluded);auto excludedToken=Begin(&excluded);CHECK(!excludedToken.session&&TestAccess::InspectHost(1)==2);End(excludedToken,true,0);
    SetLastError(Marker);CHECK(SetNativeCursor(nullptr,123,FakeCursor)==reinterpret_cast<HCURSOR>(uintptr_t(123))&&GetLastError()==Marker+1);
    TipState(false);CHECK(Status().tipModeChanges==2&&!Status().tipModeLastObserved);
    auto held=Begin(&message);CHECK(held.session&&!TestAccess::Drained());Stop();CHECK(!Active()&&!Begin(&message).session&&!TestAccess::Drained());
    TipState(true);TipDisplayReplaced();CHECK(Status().tipDisplayReplaced==3&&Status().tipModeChanges==2&&!Status().tipModeLastObserved);
    SetLastError(Marker);End(held,true,-9);CHECK(!held.session&&TestAccess::Drained()&&TestAccess::InspectHost(3)==3&&GetLastError()==Marker);
    TestAccess::Finish();
    CHECK(TestAccess::BeginSession(config));CHECK(Status().tipModeInitial&&Status().tipModeLastObserved&&Status().tipDisplayReplaced==0&&Status().tipModeChanges==0);
    for(unsigned i=0;i<65540;++i)Removed(&message);CHECK(TestAccess::InspectHost(1)==65536&&Status().overflow==4);TestAccess::Detach();TestAccess::Finish();TipState(false);
    // A bridge borrows only an immutable prefix bound to the nearest actual
    // dispatch. This fixture writes owned packets; it does not inject input.
    CHECK(TestAccess::BeginSession(config));
    BrushLabInput::Packet first{};first.session=1;first.context=1;first.x=17;first.y=-33;first.message=WM_LBUTTONDOWN;first.sourceTime=0xfffffff0;first.extraInfo=0x123;first.nativeFlags=7;
    CHECK(TestAccess::AppendMouse(first));auto second=first;second.x=19;second.message=WM_MOUSEMOVE;second.extraInfo=0x456;CHECK(TestAccess::AppendMouse(second));
    MouseRead read{};CHECK(!BeginMouseRead(root,read));auto outer=Begin(&message);CHECK(outer.session);
    MSG currentMessage{};uint64_t currentExtra=0;unsigned currentDepth=0;
    SetLastError(Marker);CHECK(CurrentDispatch(currentMessage,currentExtra,currentDepth)&&currentDepth==1&&!memcmp(&currentMessage,&message,sizeof(message))&&GetLastError()==Marker);
    CHECK(!BeginMouseRead(panel,read));SetLastError(Marker);CHECK(BeginMouseRead(root,read)&&GetLastError()==Marker);
    CHECK(read.published==2&&read.overflow==0&&!read.sealed&&read.depth==1&&!memcmp(&read.dispatch,&message,sizeof(message)));
    BrushLabInput::Packet packetCopy{};CHECK(ReadMouse(read,0,packetCopy)&&packetCopy.sequence==1&&packetCopy.x==first.x&&packetCopy.y==first.y&&packetCopy.extraInfo==first.extraInfo&&packetCopy.nativeFlags==first.nativeFlags&&GetLastError()==Marker);
    CHECK(TestAccess::AppendMouse(second)&&!ReadMouse(read,2,packetCopy));
    MSG timer=message;timer.message=WM_TIMER;auto nested=Begin(&timer);MouseRead inner{};
    CHECK(!nested.session&&nested.scope&&!BeginMouseRead(root,inner)&&!CurrentDispatch(currentMessage,currentExtra,currentDepth));End(nested,true,0);CHECK(BeginMouseRead(root,inner)&&inner.depth==1&&inner.published==3);EndMouseRead(inner);
    MSG nestedMouse=message;nestedMouse.time=77;nestedMouse.lParam=MAKELPARAM(91,13);nestedMouse.wParam=0;auto nestedToken=Begin(&nestedMouse);
    CHECK(BeginMouseRead(root,inner)&&inner.depth==2&&inner.dispatch.time==77&&inner.dispatch.lParam==nestedMouse.lParam&&inner.dispatch.wParam==0);EndMouseRead(inner);End(nestedToken,true,0);
    MSG pointer=message;pointer.message=WM_POINTERUPDATE;nestedToken=Begin(&pointer);CHECK(!BeginMouseRead(root,inner));End(nestedToken,true,0);
    const auto oldExtra=SetMessageExtraInfo(static_cast<LPARAM>(0xff515780));nestedToken=Begin(&message);SetMessageExtraInfo(oldExtra);
    CHECK(IsPromotedMouse(0xff515780)&&IsPromotedMouse(0x12345678ff515700ull)&&!IsPromotedMouse(0x12345678)&&!BeginMouseRead(root,inner));End(nestedToken,true,0);
    CHECK(CatchDispatch(&message)&&BeginMouseRead(root,inner)&&inner.depth==1);EndMouseRead(inner);
    DispatchToken deep[33]{};for(auto& token:deep)token=Begin(&message);CHECK(!BeginMouseRead(root,inner));
    for(unsigned i=33;i>0;--i)End(deep[i-1],true,0);CHECK(BeginMouseRead(root,inner)&&inner.depth==1);EndMouseRead(inner);
    thread=CreateThread(nullptr,0,WrongReadThread,&read,0,nullptr);CHECK(thread&&WaitForSingleObject(thread,1000)==WAIT_OBJECT_0);CloseHandle(thread);
    Stop();CHECK(!BeginMouseRead(root,inner)&&!CurrentDispatch(currentMessage,currentExtra,currentDepth));End(outer,true,0);CHECK(!TestAccess::Drained());
    SetLastError(Marker);CHECK(ReadMouse(read,1,packetCopy)&&packetCopy.sequence==2&&packetCopy.extraInfo==second.extraInfo&&GetLastError()==Marker);
    EndMouseRead(read);CHECK(TestAccess::Drained()&&!ReadMouse(read,0,packetCopy)&&GetLastError()==Marker);EndMouseRead(read);TestAccess::Finish();
    CHECK(TestAccess::BeginSession(config)&&TestAccess::AppendMouse(first));outer=Begin(&message);CHECK(BeginMouseRead(root,read)&&read.contextEpoch==1);
    uint64_t epoch=1;
    for(UINT type:{WM_PAINT,WM_TIMER,WM_SETCURSOR}){MSG ordinary=message;ordinary.message=type;auto token=Begin(&ordinary);End(token,true,0);CHECK(BeginMouseRead(root,inner)&&inner.contextEpoch==epoch);EndMouseRead(inner);}
    for(UINT type:{WM_KEYDOWN,WM_KEYUP,WM_SYSKEYDOWN,WM_SYSKEYUP,WM_COMMAND,WM_NOTIFY,WM_CANCELMODE,WM_CAPTURECHANGED,WM_ACTIVATE,WM_ACTIVATEAPP,WM_SIZE,WM_MOVE,WM_DPICHANGED}){
        MSG boundary=message;boundary.message=type;auto token=Begin(&boundary);End(token,true,0);
        CHECK(BeginMouseRead(root,inner)&&inner.contextEpoch==++epoch);EndMouseRead(inner);
    }
    CHECK(!ReadMouse(read,0,packetCopy));EndMouseRead(read);End(outer,true,0);Stop();CHECK(TestAccess::Drained());TestAccess::Finish();
    // Continuous source ignores the old timer, keeps absolute indices across
    // strokes, and reuses only an explicitly acknowledged, fully unleased prefix.
    auto continuous=config;continuous.continuous=true;
    CHECK(TestAccess::BeginSession(continuous,3));CHECK(Status().continuous&&TestAccess::ContinuesAt(15001)&&TestAccess::ContinuesAt(60000));
    auto up=second;up.message=WM_LBUTTONUP;
    CHECK(TestAccess::AppendMouse(first)&&TestAccess::AppendMouse(second)&&TestAccess::AppendMouse(up));outer=Begin(&message);
    CHECK(BeginMouseRead(root,read)&&BeginMouseRead(root,inner)&&read.begin==0&&read.published==3);
    for(unsigned i=0;i<65540;++i)Removed(&message);CHECK(Status().overflow>0&&Active()); // Diagnostic cap does not close the input source.
    CHECK(!AckMouse(read,4)&&!AckMouse(read,1));
    for(uint64_t i=0;i<3;++i)CHECK(ReadMouse(read,i,packetCopy)&&packetCopy.sequence==i+1);
    SetLastError(Marker);CHECK(AckMouse(read,3)&&AckMouse(read,2)&&GetLastError()==Marker&&TestAccess::MouseBegin()==0);
    EndMouseRead(read);CHECK(TestAccess::MouseBegin()==0&&ReadMouse(inner,0,packetCopy));
    EndMouseRead(inner);CHECK(TestAccess::MouseBegin()==3&&Status().released==3&&Status().buffered==0&&!TestAccess::Drained());
    CHECK(TestAccess::AppendMouse(first)&&TestAccess::AppendMouse(up));CHECK(BeginMouseRead(root,read)&&read.begin==3&&read.published==5);
    CHECK(!ReadMouse(read,2,packetCopy)&&!AckMouse(read,2)&&!AckMouse(read,6));
    CHECK(ReadMouse(read,3,packetCopy)&&packetCopy.sequence==4&&packetCopy.message==WM_LBUTTONDOWN);
    CHECK(ReadMouse(read,4,packetCopy)&&packetCopy.sequence==5&&packetCopy.message==WM_LBUTTONUP);
    Stop();CHECK(!TestAccess::ContinuesAt(0)&&!BeginMouseRead(root,inner));End(outer,true,0);
    CHECK(!TestAccess::Drained()&&ReadMouse(read,4,packetCopy)&&AckMouse(read,5));EndMouseRead(read);
    CHECK(TestAccess::MouseBegin()==5&&Status().released==5&&Status().buffered==0&&TestAccess::Drained());TestAccess::Finish();
    CHECK(TestAccess::BeginSession(config));CHECK(!Status().continuous&&!TestAccess::ContinuesAt(15001));Stop();TestAccess::Finish();
    // Preserve classification evidence verbatim, including Unknown with a
    // nonzero observed HWND. These are owned fixture records, not live inputs.
    CHECK(TestAccess::BeginSession(config));
    for(uint32_t scope=0;scope<=2;++scope){auto point=first;point.fields=scope?BrushLabInput::MouseHitScope:0u;point.mouseHitScope=scope;point.targetWindow=0x12340000ull+scope;CHECK(TestAccess::AppendMouse(point));}
    CHECK(TestAccess::WriteMouseEvidence());Stop();TestAccess::Finish();
    CanvasInteractionCases(config,message);
    ReleaseDispatchCases(config,message);
    LongOutsideStrokeCases(config,message);
    SavedOutsideStrokeCase(config,message);
    OutsideStrokeCases();
    FenceCases(config,message);
    // GDI renders the native AND/XOR semantics on BOTH backgrounds. A black-only
    // test would wrongly label a black cursor transparent.
    // Warm the same native GDI operations before measuring repeat-call leaks.
    // The initial run observed four persistent first-use GDI objects, constant
    // through eight cases; it was retained as a failed un-warmed fixture.
    {std::vector<BYTE> a(128,0xff),b(128,0);HCURSOR c=CreateCursor(GetModuleHandleW(nullptr),0,0,32,32,a.data(),b.data());CHECK(c);
        HICON copy=CopyIcon(c);CHECK(copy&&DestroyCursor(c));const auto sample=BrushLabCursorResource::Inspect(copy);CHECK(sample.valid&&DestroyIcon(copy));GdiFlush();}
    const auto gdi=GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS);
    for(unsigned iteration=0;iteration<8;++iteration){const unsigned kind=iteration%4;
        std::vector<BYTE> andBits(128,0xff),xorBits(128,0);
        if(kind==1)andBits[0]=0x7f;
        if(kind==2){andBits[0]=0x7f;xorBits[0]=0x80;}
        if(kind==3)xorBits[0]=0x80;
        HCURSOR original=CreateCursor(GetModuleHandleW(nullptr),2,3,32,32,andBits.data(),xorBits.data());CHECK(original);
        HICON owned=CopyIcon(original);CHECK(owned&&DestroyCursor(original));
        auto image=BrushLabCursorResource::Inspect(owned);CHECK(DestroyIcon(owned));GdiFlush();
        CHECK(GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS)==gdi);
        CHECK(image.valid&&image.monochrome&&!image.icon&&image.width==32&&image.height==32&&image.hotspotX==2&&image.hotspotY==3);
        CHECK(image.transparentOnBoth==(kind==0));
        CHECK(image.changedOnBlack==((kind==2||kind==3)?1u:0u)&&image.changedOnWhite==((kind==1||kind==3)?1u:0u));
    }
    const auto gdiAfter=GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS);
    if(gdiAfter!=gdi)fprintf(stderr,"GDI before cursor cases %lu after %lu\n",gdi,gdiAfter);
    CHECK(gdiAfter==gdi);
    // Real private hook setup/teardown, no visible window or injected input.
    for(unsigned pass=0;pass<6;++pass){
        TipState(pass==3);
        auto live=config;if(pass>=4){live.continuous=true;live.durationMs=pass==4?0:100;}
        const bool started=Start(live);if(!started)fprintf(stderr,"start pass %u phase %u error %lu root %p panel owner %p thread %lu root thread %lu panel thread %lu\n",pass,static_cast<unsigned>(Status().phase),Status().error,root,GetAncestor(panel,GA_ROOTOWNER),config.owner,GetWindowThreadProcessId(root,nullptr),GetWindowThreadProcessId(panel,nullptr));
        CHECK(started);if(pass<4&&pass%2==0)Stop();
        const auto deadline=GetTickCount64()+4000;
        if(pass>=4){
            while(Status().phase==Phase::Preparing&&GetTickCount64()<deadline)Sleep(1);
            CHECK(Active()&&Status().continuous&&Status().remaining==0&&TestAccess::ContinuesAt(15001));Sleep(130);
            CHECK(Active()&&Status().phase==Phase::Recording);Stop();
        }
        if(pass==1){
            while(Status().phase==Phase::Preparing&&GetTickCount64()<deadline)Sleep(1);
            CHECK(Active());TipState(true);TipDisplayReplaced();TipDisplayReplaced();TipState(false);
            CHECK(Status().tipDisplayReplaced==2&&Status().tipModeChanges==2);Stop();
        }
        while(Status().phase!=Phase::Saved&&Status().phase!=Phase::Failed&&GetTickCount64()<deadline)Sleep(5);
        const auto state=Status();if(state.phase!=Phase::Saved||state.error)fprintf(stderr,"session pass %u phase %u error %lu\n",pass,static_cast<unsigned>(state.phase),state.error);
        CHECK(state.phase==Phase::Saved&&state.error==0&&!Active()&&state.early==0&&state.penSamples==0);
        CHECK(state.tipDisplayReplaced==(pass==1?2u:0u));
        Sleep(10);
    }
    TipState(false);
    CHECK(DestroyWindow(panel)&&DestroyWindow(root));
    printf("{\"passed\":true,\"checks\":%u,\"host_access\":false,\"input_injected\":false,\"private_sessions\":6,\"virtual_continuous_over_15_seconds\":true,\"cursor_cases\":4,\"dispatch_original_calls\":%u}\n",checks.load(),originalCalls);
}
