// Run the candidate's normal source and save paths on one recorded journal.
// The two private, invisible windows supply an owner for the test read lease.
#include "InputJournal.h"
#include "InputTrace.h"
#include "CanvasInteraction.h"
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

using namespace BrushLabInput;
using namespace BrushLabInputTrace;

static bool Parse(std::string line,Packet& p) {
    std::replace(line.begin(),line.end(),',',' ');
    std::istringstream s(line);
    unsigned source=0;
    if(!(s>>p.sequence>>p.session>>p.context>>source>>p.observedQpc>>p.sourceTime>>p.message
          >>p.x>>p.y>>p.fields>>p.pressure>>p.tiltX>>p.tiltY>>p.rotation>>p.nativeFlags
          >>p.mouseData>>p.extraInfo>>p.device>>p.targetWindow>>p.pointerId>>p.frameId>>p.nativePerformanceCount
          >>p.rawX>>p.rawY>>p.himetricX>>p.himetricY>>p.rawHimetricX>>p.rawHimetricY>>p.inputData
          >>p.penFlags>>p.penMask>>p.keyStates>>p.buttonChange>>p.historyCount>>p.mouseHitScope))return false;
    p.source=static_cast<Source>(source);
    s>>std::ws;
    return s.eof();
}

static int Run(int argc,wchar_t** argv) {
    if(argc!=4)return 1;
    const auto confirmed=std::stoull(argv[3]);
    std::ifstream file{std::filesystem::path(argv[1])};
    std::string line;
    if(!std::getline(file,line) || confirmed>4096)return 2;
    Configuration c{};
    c.root=CreateWindowW(L"STATIC",L"",WS_OVERLAPPED,0,0,80,80,nullptr,nullptr,nullptr,nullptr);
    c.panel=CreateWindowW(L"STATIC",L"",WS_POPUP,0,0,10,10,c.root,nullptr,nullptr,nullptr);
    if(!c.root || !c.panel || IsWindowVisible(c.root) || IsWindowVisible(c.panel) ||
       !GetWindowRect(c.root,&c.rootScreen) || !GetWindowRect(c.panel,&c.panelScreen))return 3;
    c.owner=GetCurrentThreadId();
    c.continuous=true;
    wcscpy_s(c.output,argv[2]);
    strcpy_s(c.dllSha,"offline-recorded-input");
    if(!TestAccess::BeginSession(c,4096,1))return 4;
    uint64_t count=0;
    BoundStrokeStart start{};
    while(std::getline(file,line)){
        Packet p{};
        if(!Parse(line,p) || p.sequence!=++count || !TestAccess::AppendMouse(p))return 5;
        if(p.message==WM_LBUTTONDOWN && p.mouseHitScope==unsigned(MouseScope::Canvas))
            start={p.session,p.context,p.targetWindow,p.sequence,p.observedQpc};
        const bool stoppingClick=p.message==WM_LBUTTONDOWN && p.mouseHitScope==unsigned(MouseScope::NonCanvas);
        if(count!=confirmed && !stoppingClick)continue;
        MSG message{};
        message.hwnd=c.root;
        message.message=WM_MOUSEMOVE;
        auto token=Begin(&message);
        MouseRead lease{};
        if(!BeginMouseRead(c.root,lease))return 6;
        if(stoppingClick){
            if(!PinStoppedOutsideStroke(lease,p,start).downSequence)return 12;
        }else{
            for(uint64_t i=0;i<confirmed;++i)if(!ReadMouse(lease,i,p))return 7;
            if(!AckMouse(lease,confirmed))return 8;
        }
        EndMouseRead(lease);
        End(token,true,0);
    }
    if(!file.eof() || count<confirmed || TestAccess::MouseBegin()!=confirmed)return 9;
    TestAccess::Detach();
    if(!TestAccess::SaveSession())return 10;
    TestAccess::Finish();
    DestroyWindow(c.panel);
    DestroyWindow(c.root);
    return 0;
}

int wmain(int argc,wchar_t** argv) {
    try {return Run(argc,argv);}
    catch (const std::exception& error) {std::fprintf(stderr,"%s\n",error.what());return 11;}
}
