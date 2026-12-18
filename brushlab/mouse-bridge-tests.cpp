#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <array>
#include <vector>
#include <fstream>
#include <thread>
#include "InputTrace.h"
#include "CanvasInteraction.h"
#include "InputJournal.h"
#include "NativeStrokeObserve.h"
#include "MouseRaw515Profile.h"
#include "NativeBoundaryForward.h"
#include "ActiveToolProbe.h"
namespace Fixture {
 INPUT_MESSAGE_SOURCE observedOrigin{};bool originAvailable=false,lastInputAvailable=false;DWORD latestInputTime=0;
 BOOL WINAPI Origin(INPUT_MESSAGE_SOURCE* out){*out=observedOrigin;return originAvailable;}
 BOOL WINAPI LastInput(LASTINPUTINFO* out){out->dwTime=latestInputTime;return lastInputAvailable;}
 bool cursorReadable=true,shiftCursor=false,stationaryLeft=true;
 bool canvasVisible=true;
 unsigned archiveRequests=0,archiveStops=0,archiveScopeEnds=0;
 unsigned finishHeldRequests=0;uint64_t finishDown=0,finishSession=0;HWND finishCanvas=nullptr,finishCapture=nullptr;
 bool finishAtPress=false;POINT finishPosition{};
 uint64_t archiveScopeEndSequence=0;
 uint64_t archiveUp=0;HWND archiveWindow=nullptr;bool archiveArmed=false;
 BrushLabInput::Packet outsideClick{};
 void (*beforeAck)(uint64_t)=nullptr;
 BOOL WINAPI Visible(HWND w){return IsWindow(w)&&canvasVisible;}
 SHORT escapeState=0;unsigned escapeQueries=0;uint64_t clockAdvance=0;bool wrongKey=false;
 SHORT WINAPI EscapeKey(int key){++escapeQueries;if(key!=VK_ESCAPE)wrongKey=true;SetLastError(727);return escapeState;}
 BOOL WINAPI Clock(LARGE_INTEGER* value){const auto result=QueryPerformanceCounter(value);value->QuadPart+=clockAdvance;return result;}
 bool sourceFenced=false;BrushLabInputTrace::BoundaryInfo boundary{};BrushLabInputTrace::BoundaryPolicy boundaryPolicy=nullptr;unsigned boundaryObservations=0;
 UINT injectedBoundary=WM_COMMAND;HWND boundaryWindow=nullptr;LPARAM boundaryLparam=0;BrushLabInputTrace::BoundaryOrigin boundaryOrigin=BrushLabInputTrace::BoundaryOrigin::SendMessage;
 HWND foreground=nullptr,hit=nullptr,capture=nullptr;bool poison=true,current=true,begin=true,sealed=false,scope=true,observerEnable=true;unsigned observerEnables=0,observerWrites=0,fileOpens=0;bool observerActive=false,observerDrained=true,observerWriteOkay=true,fileWriteOkay=true,writeInsideCallback=false,pollInsideResult=true;bool(*insideCallback)()=nullptr;bool sourceContinuous=false,overridePhase=false;BrushLabInputTrace::Phase sourcePhase=BrushLabInputTrace::Phase::Recording;DWORD sourceError=0;
 MSG message{};std::vector<BrushLabInput::Packet> journal;
 uint64_t published=0,overflow=0,session=71,epoch=11,dispatchExtra=0,journalBegin=0,ack=0,readThrough=0;bool ackOkay=true;unsigned stops=0,stopAtCalls=0,reads=0;bool stoppedWithLease=false;int64_t dispatchQpc=100000;
 unsigned dispatchDepth=1,leases=0,releases=0,scopeBegin=0,scopeEnd=0,scopeAbnormal=0;
 int readFailure=-1,throwAt=-1,mutateAt=-1;unsigned mutation=0;HWND geometryWindow=nullptr;bool active=true,recursive=false;unsigned nativeCalls=0;
 struct Call {Csp515MouseRaw::Packet raw{};DWORD entryError=0;uint64_t sequence=0;};
 std::vector<Call> calls;uint64_t inputSequence=0;void* nativeSelf=nullptr;
 errno_t Open(FILE** f,const wchar_t* path,const wchar_t* mode){++fileOpens;if(insideCallback&&insideCallback())writeInsideCallback=true;if(!fileWriteOkay){*f=nullptr;return EACCES;}return _wfopen_s(f,path,mode);}
 HWND WINAPI Capture(){if(poison)SetLastError(720);return capture;}
 HWND WINAPI Foreground(){if(poison)SetLastError(711);return foreground;}
 HWND WINAPI Hit(POINT){if(poison)SetLastError(712);return hit;}
}
namespace BrushLabInputTrace {
 void KeepCanvasArchiveAfterRefusal(uint64_t seq,HWND capture)noexcept{
     ++Fixture::archiveRequests;Fixture::archiveUp=seq;Fixture::archiveWindow=capture;Fixture::archiveArmed=true;SetLastError(700);
 }
 void EndCanvasArchiveReleaseScope(uint64_t seq)noexcept{++Fixture::archiveScopeEnds;Fixture::archiveScopeEndSequence=seq;SetLastError(725);}
 void FinishCanvasArchiveHeldGesture(uint64_t session,uint64_t down,HWND canvas,HWND capture,const POINT* initialHeld)noexcept{
     ++Fixture::finishHeldRequests;Fixture::finishDown=down;Fixture::finishSession=session;
     Fixture::finishAtPress=initialHeld!=nullptr;
     if(initialHeld)Fixture::finishPosition=*initialHeld;
     Fixture::finishCanvas=canvas;Fixture::finishCapture=capture;SetLastError(729);
 }
 void StopCanvasArchive()noexcept{++Fixture::archiveStops;Fixture::archiveArmed=false;SetLastError(701);}
 void Stop()noexcept{Fixture::active=false;++Fixture::stops;Fixture::stopAtCalls=Fixture::nativeCalls;Fixture::stoppedWithLease=Fixture::leases!=Fixture::releases;}
 bool Active()noexcept{return Fixture::active;}
 Snapshot Status()noexcept{Snapshot s{};s.session=Fixture::session;s.phase=Fixture::overridePhase?Fixture::sourcePhase:(Fixture::active?Phase::Recording:Phase::Saved);s.continuous=Fixture::sourceContinuous;s.error=Fixture::sourceError;s.fenced=Fixture::sourceFenced;s.boundary=Fixture::boundary;s.released=Fixture::ack;s.buffered=Fixture::published>=Fixture::ack?Fixture::published-Fixture::ack:0;s.overflow=7;s.sourceJournalOverflow=Fixture::overflow;if(Fixture::poison)SetLastError(719);return s;}
 void SetBoundaryPolicy(BrushLabInputTrace::BoundaryPolicy p)noexcept{Fixture::boundaryPolicy=p;}
 bool ObserveBoundary(HWND w,UINT m,WPARAM wp,LPARAM lp,BoundaryOrigin origin)noexcept{
  ++Fixture::boundaryObservations;BoundaryInfo b{};b.window=w;b.message=m;b.wParam=wp;b.lParam=lp;b.origin=origin;b.cause=m==WM_CAPTURECHANGED?BoundaryCause::Capture:(m==WM_CANCELMODE?BoundaryCause::Cancel:BoundaryCause::Command);b.epoch=Fixture::epoch+1;b.published=Fixture::published;b.released=Fixture::journalBegin;b.qpc=Fixture::dispatchQpc;
  if(Fixture::boundaryPolicy&&!Fixture::boundaryPolicy(b)){if(Fixture::poison)SetLastError(722);return false;}
  if(!Fixture::sourceFenced){Fixture::sourceFenced=true;Fixture::boundary=b;++Fixture::epoch;Fixture::active=false;}if(Fixture::poison)SetLastError(722);return true;
 }
 bool CurrentDispatch(MSG& m,uint64_t& extra,unsigned& depth)noexcept {m=Fixture::message;extra=Fixture::dispatchExtra;depth=Fixture::dispatchDepth;if(Fixture::poison)SetLastError(713);return Fixture::current;}
 bool BeginMouseRead(HWND,MouseRead& r)noexcept{if(Fixture::poison)SetLastError(714);if(!Fixture::begin||Fixture::sourceFenced)return false;r.opaque=reinterpret_cast<void*>(1);r.session=Fixture::session;r.begin=Fixture::journalBegin;r.published=Fixture::published;r.overflow=Fixture::overflow;r.dispatchExtra=Fixture::dispatchExtra;r.contextEpoch=Fixture::epoch;r.sealed=Fixture::sealed;r.dispatch=Fixture::message;r.depth=Fixture::dispatchDepth;r.owner=GetCurrentThreadId();r.dispatchQpc=Fixture::dispatchQpc;++Fixture::leases;return true;}
 bool ReadMouse(const MouseRead& r,uint64_t at,BrushLabInput::Packet& p)noexcept{++Fixture::reads;if(Fixture::poison)SetLastError(715);if(Fixture::sourceFenced||at<r.begin||at>=r.published||at>=Fixture::journal.size()||int(at)==Fixture::readFailure||r.contextEpoch!=Fixture::epoch||r.session!=Fixture::session)return false;p=Fixture::journal[size_t(at)];if(at==Fixture::readThrough)++Fixture::readThrough;return true;}
 bool RecentOutsideDown(const MouseRead& read,uint64_t sequence,uint64_t context,uint64_t qpc,BrushLabInput::Packet& out)noexcept{
     const auto& p=Fixture::outsideClick;
     if(!read.opaque||p.sequence<=sequence||p.session!=read.session||p.context!=context||p.observedQpc<qpc)return false;
     out=p;return true;
 }
 OutsideStroke ReadOutsideStroke(const MouseRead&,const BrushLabInput::Packet& p)noexcept{
     return StrokeBeforeOutsideDown(p,[](uint64_t index,BrushLabInput::Packet& entry){
         if(index>=Fixture::journal.size())return false;
         entry=Fixture::journal[size_t(index)];return true;
     });
 }
 uint64_t trackedRelease=0;
 void TrackReleaseReturn(const MouseRead& r,uint64_t up)noexcept{
     if(r.opaque && Fixture::ack==up && Fixture::message.message==WM_LBUTTONUP)trackedRelease=up;
 }
 bool AckMouse(const MouseRead& r,uint64_t before)noexcept{
  if(Fixture::beforeAck)Fixture::beforeAck(before);
  if(Fixture::sourceFenced||!Fixture::ackOkay||!r.opaque||before<r.begin||before>r.published||before>Fixture::readThrough||r.contextEpoch!=Fixture::epoch||r.session!=Fixture::session)return false;if(before>Fixture::ack)Fixture::ack=before;if(Fixture::poison)SetLastError(721);return true;
 }
 void EndMouseRead(MouseRead& r)noexcept{if(r.opaque){++Fixture::releases;r.opaque=nullptr;if(Fixture::leases==Fixture::releases)Fixture::journalBegin=Fixture::ack;}if(Fixture::poison)SetLastError(716);}
 OutsideStroke PinStoppedOutsideStroke(const MouseRead& r,const BrushLabInput::Packet& click,const BoundStrokeStart& start)noexcept{
     auto stroke=ReadOutsideStroke(r,click);
     if(stroke.session!=start.session || stroke.context!=start.context || stroke.downHit!=start.canvas ||
        stroke.downSequence!=start.sequence || stroke.downQpc!=start.qpc)return {};
     return stroke;
 }
 bool IsPromotedMouse(uint64_t v)noexcept{return (v&0xffffff00u)==0xff515700u;}
 bool activePenStroke=false,stylusMouseSuppressed=false;
 bool HasActivePenStroke()noexcept{return activePenStroke;}
 bool IsStylusMouseSuppressed(uint64_t)noexcept{return stylusMouseSuppressed||activePenStroke;}
 unsigned guideProgressCalls=0,guideReleaseCalls=0,guideAbortCalls=0;
 uint64_t lastGuideDownQpc=0,lastGuideCommittedQpc=0,lastGuideAbortUpToQpc=0;
 void ObserveGuideRelease(uint64_t,HWND,uint64_t d,uint64_t u)noexcept{++guideReleaseCalls;++guideProgressCalls;lastGuideDownQpc=d;lastGuideCommittedQpc=u;}
 void ObserveGuideProgress(uint64_t,HWND,uint64_t d,uint64_t c,bool rel)noexcept{++guideProgressCalls;if(rel)++guideReleaseCalls;lastGuideDownQpc=d;lastGuideCommittedQpc=c;}
 void ObserveGuideAbort(uint64_t,uint64_t upToQpc)noexcept{++guideAbortCalls;lastGuideAbortUpToQpc=upToQpc;}
}
namespace BrushLabNativeStroke {
 bool SetEnabled(bool on,DWORD)noexcept{if(on)++Fixture::observerEnables;if(on&&!Fixture::observerEnable)return false;Fixture::observerActive=on;return true;}
 bool BeginInput(uint64_t sequence,uint32_t)noexcept{++Fixture::scopeBegin;Fixture::inputSequence=sequence;if(Fixture::poison)SetLastError(717);return Fixture::scope;}
 void EndInput(bool completed)noexcept{++Fixture::scopeEnd;if(!completed)++Fixture::scopeAbnormal;Fixture::inputSequence=0;if(Fixture::poison)SetLastError(718);}
 Snapshot Status()noexcept{Snapshot s{};s.enabled=Fixture::observerActive;s.drained=!s.enabled&&Fixture::observerDrained;return s;}
 bool WriteEvidence(const wchar_t*)noexcept{++Fixture::observerWrites;if(Fixture::insideCallback&&Fixture::insideCallback())Fixture::writeInsideCallback=true;return Fixture::observerWriteOkay;}
}
#define _wfopen_s Fixture::Open
#define IsWindowVisible Fixture::Visible
#define GetCapture Fixture::Capture
#define GetForegroundWindow Fixture::Foreground
#define WindowFromPoint Fixture::Hit
namespace Fixture {
 BOOL WINAPI CursorAt(POINT* out){*out=message.pt;if(shiftCursor)++out->x;return cursorReadable;}
 SHORT WINAPI ObservedKey(int key){return key==VK_LBUTTON?(stationaryLeft?SHORT(0x8000):0):EscapeKey(key);}
}
#define GetCursorPos Fixture::CursorAt
#define GetAsyncKeyState Fixture::ObservedKey
#define GetCurrentInputMessageSource Fixture::Origin
#define GetLastInputInfo Fixture::LastInput
#define QueryPerformanceCounter Fixture::Clock
#include "MouseBridge.cpp"
#undef GetAsyncKeyState
#undef GetCursorPos
#undef GetCurrentInputMessageSource
#undef GetLastInputInfo
#undef QueryPerformanceCounter
#undef _wfopen_s
#undef GetCapture
#undef IsWindowVisible
#undef GetForegroundWindow
#undef WindowFromPoint
using namespace BrushLabMouseBridge;
namespace {
 bool InsideCallback(){return coreCallbackDepth!=0;}
 unsigned checks=0;HWND mainWindow=nullptr,canvasWindow=nullptr,panelWindow=nullptr;
 std::array<unsigned char,0x200> selfBytes{},windowBytes{};
 Csp515MouseRaw::Packet fixtureDown{},fixtureMove{},fixtureUp{};
 void Check(bool x,const char* text){++checks;if(!x){printf("FAILED %u: %s (reason=%u bound=%d calls=%u error=%lu)\n",checks,text,status.reason,status.bound,Fixture::nativeCalls,GetLastError());fflush(stdout);abort();}}
 template<class T>void Put(void* p,size_t off,T x){memcpy(static_cast<unsigned char*>(p)+off,&x,sizeof x);}
 uintptr_t Original(void* self,const void* data){
  const auto entry=GetLastError();++Fixture::nativeCalls;
  Fixture::Call call{};if(data)memcpy(call.raw.data(),data,call.raw.size());call.entryError=entry;call.sequence=Fixture::inputSequence;Fixture::calls.push_back(call);
  if(Fixture::throwAt==int(Fixture::nativeCalls)){SetLastError(999);RaiseException(0xe0429696,0,0,nullptr);}
    if(Fixture::mutateAt==int(Fixture::nativeCalls)){
   if(Fixture::mutation==1)++Fixture::epoch;
   if(Fixture::mutation==2)SetWindowPos(Fixture::geometryWindow,nullptr,110,100,1000,800,SWP_NOZORDER|SWP_NOACTIVATE);
   if(Fixture::mutation==6)Fixture::capture=Fixture::geometryWindow;
   if(Fixture::mutation==7)RequestDisable();
   if(Fixture::mutation==8)Fixture::pollInsideResult=PollControl();
   if(Fixture::mutation==13){
       auto click=Fixture::journal.back();click.message=WM_LBUTTONDOWN;click.sequence=Fixture::journal.size()+1;
       click.observedQpc+=10;click.fields|=BrushLabInput::MouseHitScope;click.targetWindow=UINT_PTR(Fixture::boundaryWindow);
       click.mouseHitScope=unsigned(BrushLabInput::MouseScope::NonCanvas);
       Fixture::journal.push_back(click);Fixture::published=click.sequence;Fixture::outsideClick=click;
   }
   if(Fixture::mutation==14)Fixture::canvasVisible=false;
   if(Fixture::mutation==15)EnableWindow(Fixture::geometryWindow,FALSE);
   if(Fixture::mutation==11)Fixture::escapeState=SHORT(0x8001);
   if(Fixture::mutation==12){Fixture::escapeState=SHORT(0x8000);Fixture::escapeState=1;}
   if(Fixture::mutation==9||Fixture::mutation==10){if(Fixture::mutation==10)Fixture::capture=nullptr;BrushLabInputTrace::ObserveBoundary(Fixture::boundaryWindow,Fixture::injectedBoundary,0,Fixture::boundaryLparam,Fixture::boundaryOrigin);}
   if(Fixture::mutation>=16&&Fixture::mutation<=23){
       const auto saved=Fixture::message;
       Fixture::message.message=WM_MOUSEMOVE;Fixture::message.time=3003;Fixture::dispatchDepth=2;
       Fixture::capture=Fixture::mutation==19?canvasWindow:nullptr;
       Fixture::message.wParam=Fixture::mutation==18?MK_LBUTTON:0;
       if(Fixture::mutation==20)RequestDisable();
       if(Fixture::mutation==21)Fixture::message.hwnd=canvasWindow;
       Fixture::current=Fixture::mutation!=17;
       SetLastError(691);Core(Fixture::mutation==23?windowBytes.data():self,data);
       // This later message has a known dispatch even when the first had none.
       Fixture::current=true;Fixture::message.message=WM_LBUTTONDOWN;Fixture::message.time=3004;
       SetLastError(692);Core(self,data);
       Fixture::dispatchDepth=1;Fixture::message=saved;
   }
   if(Fixture::mutation==3)Fixture::active=false;
   if(Fixture::mutation==4)SetEnabled(false,nullptr,nullptr);
   if(Fixture::mutation==5){auto nested=call.raw;Csp515MouseRaw::Write(nested,0,uint32_t(6));Csp515MouseRaw::Write(nested,0xc,uint32_t(0));const auto saved=Fixture::message;Fixture::message.message=WM_LBUTTONUP;Fixture::dispatchDepth=2;Core(self,nested.data());Fixture::dispatchDepth=1;Fixture::message=saved;}
  }
  if(Fixture::mutation==22&&Fixture::nativeCalls==3)RequestDisable();
  if(Fixture::recursive){Fixture::recursive=false;Core(self,data);}
  SetLastError(800+Fixture::nativeCalls);return uintptr_t(0x96000000)+Fixture::nativeCalls;
 }
 void Reset(bool persistent=false){
  BrushLabInputTrace::trackedRelease=0;
  Fixture::beforeAck=nullptr;
  Fixture::originAvailable=Fixture::lastInputAvailable=false;Fixture::latestInputTime=0;Fixture::observedOrigin={};
  Fixture::cursorReadable=true;Fixture::shiftCursor=false;Fixture::stationaryLeft=true;
  Fixture::finishHeldRequests=0;Fixture::finishAtPress=false;Fixture::finishPosition={};
  Fixture::archiveRequests=Fixture::archiveStops=Fixture::archiveScopeEnds=0;Fixture::archiveScopeEndSequence=Fixture::archiveUp=0;Fixture::archiveWindow=nullptr;Fixture::archiveArmed=false;
  Fixture::outsideClick={};Fixture::canvasVisible=true;EnableWindow(canvasWindow,TRUE);
  Fixture::escapeState=0;Fixture::escapeQueries=0;Fixture::clockAdvance=0;Fixture::wrongKey=false;
  enabled=false;owner=0;depth=0;coreCallbackDepth=0;nativeUpDepth=0;binding={};status={};count=0;lastSession=0;readFloor=0;diagnostic={};output[0]=0;evidenceSaved=true;persistentMode=false;
  Fixture::sourceFenced=false;Fixture::boundary={};Fixture::boundaryPolicy=nullptr;Fixture::boundaryObservations=0;Fixture::injectedBoundary=WM_COMMAND;Fixture::boundaryWindow=mainWindow;Fixture::boundaryLparam=0;Fixture::boundaryOrigin=BrushLabInputTrace::BoundaryOrigin::SendMessage;
  Fixture::insideCallback=InsideCallback;Fixture::observerEnable=true;Fixture::observerActive=false;Fixture::observerEnables=Fixture::observerWrites=Fixture::fileOpens=0;Fixture::observerDrained=Fixture::observerWriteOkay=Fixture::fileWriteOkay=true;Fixture::writeInsideCallback=false;Fixture::pollInsideResult=true;Fixture::sourceContinuous=Fixture::overridePhase=false;Fixture::sourcePhase=BrushLabInputTrace::Phase::Recording;Fixture::sourceError=0;Fixture::current=Fixture::begin=Fixture::scope=true;Fixture::sealed=false;Fixture::poison=true;Fixture::journal.clear();Fixture::published=Fixture::overflow=Fixture::journalBegin=Fixture::ack=Fixture::readThrough=0;Fixture::ackOkay=true;Fixture::stops=Fixture::stopAtCalls=Fixture::reads=0;Fixture::stoppedWithLease=false;Fixture::session=71;Fixture::epoch=11;Fixture::dispatchQpc=100000;Fixture::dispatchExtra=0;Fixture::dispatchDepth=1;Fixture::leases=Fixture::releases=Fixture::scopeBegin=Fixture::scopeEnd=Fixture::scopeAbnormal=0;Fixture::readFailure=Fixture::throwAt=Fixture::mutateAt=-1;Fixture::mutation=0;Fixture::active=true;Fixture::geometryWindow=canvasWindow;Fixture::nativeCalls=0;Fixture::calls.clear();Fixture::inputSequence=0;Fixture::recursive=false;
  Fixture::foreground=mainWindow;Fixture::hit=canvasWindow;Fixture::capture=nullptr;original=Original;hostBase=0x140000000ull;installed=true;installFault=false;
  selfBytes={};windowBytes={};Put(selfBytes.data(),0,hostBase+0x4596bc8);Put(selfBytes.data(),0x20,static_cast<void*>(windowBytes.data()));Put(windowBytes.data(),0xd0,mainWindow);Fixture::nativeSelf=selfBytes.data();
  Check(SetEnabled(true,panelWindow,L"",persistent),"enabled fixture");
 }
 BrushLabInput::Packet Point(UINT message,int x,int y,unsigned tick){
  BrushLabInput::Packet p{};p.sequence=Fixture::journal.size()+1;p.session=Fixture::session;p.source=BrushLabInput::Source::MouseLowLevel;p.message=message;p.x=x;p.y=y;p.sourceTime=tick;p.observedQpc=p.sequence*10;p.fields=BrushLabInput::ScreenPosition|BrushLabInput::SourceMilliseconds|BrushLabInput::KeyboardModifiers;return p;
 }
 void Append(UINT m,int x,int y,unsigned tick){Fixture::journal.push_back(Point(m,x,y,tick));Fixture::published=Fixture::journal.size();}
 Csp515MouseRaw::Packet RawFor(const BrushLabInput::Packet& p){
  auto r=p.message==WM_LBUTTONDOWN?fixtureDown:(p.message==WM_LBUTTONUP?fixtureUp:fixtureMove);POINT q{p.x,p.y};Check(ScreenToClient(mainWindow,&q)!=0,"actual hidden HWND screen to client");
  Csp515MouseRaw::Write(r,4,int32_t(q.x));Csp515MouseRaw::Write(r,8,int32_t(q.y));Csp515MouseRaw::Write(r,0x68,double(q.x));Csp515MouseRaw::Write(r,0x70,double(q.y));Csp515MouseRaw::Write(r,0x48,uint64_t(1000));
  return r;
 }
 uintptr_t Dispatch(size_t i,Csp515MouseRaw::Packet* overrideRaw=nullptr){
  const auto p=Fixture::journal[i];POINT q{p.x,p.y};Check(ScreenToClient(mainWindow,&q)!=0,"dispatch transform");Fixture::message={};Fixture::message.hwnd=mainWindow;Fixture::message.message=p.message;Fixture::message.time=p.sourceTime;Fixture::message.wParam=p.message==WM_LBUTTONUP?0:MK_LBUTTON;Fixture::message.lParam=MAKELPARAM(q.x,q.y);Fixture::message.pt={p.x,p.y};auto r=RawFor(p);SetLastError(777);return Core(selfBytes.data(),overrideRaw?overrideRaw->data():r.data());
 }
 void Begin(){Append(WM_LBUTTONDOWN,400,400,2000);const auto ret=Dispatch(0);Check(ret==0x96000001&&GetLastError()==801,"DOWN original return/error");Check(status.bound&&status.strokes==1,"DOWN bind");}
 void Prefix(){Append(WM_MOUSEMOVE,420,420,2001);Append(WM_MOUSEMOVE,440,440,2002);Append(WM_MOUSEMOVE,460,460,2003);Append(WM_MOUSEMOVE,480,480,2004);Append(WM_LBUTTONUP,480,480,2005);}
 bool DispatchCatch(size_t i){__try{Dispatch(i);}__except(GetExceptionCode()==0xe0429696?EXCEPTION_EXECUTE_HANDLER:EXCEPTION_CONTINUE_SEARCH){return true;}return false;}
 void SaveDirectory(){wchar_t temporary[1200]{};Check(GetTempPathW(1200,temporary)>0,"private temp directory");static unsigned serial=0;swprintf_s(output,L"%sbridge-save-%lu-%u",temporary,GetCurrentProcessId(),++serial);Check(CreateDirectoryW(output,nullptr)!=0,"unique private evidence directory");}
 unsigned BridgeFiles(){wchar_t mask[1500]{};swprintf_s(mask,L"%s\\mouse-bridge-*.json",output);WIN32_FIND_DATAW entry{};auto h=FindFirstFileW(mask,&entry);if(h==INVALID_HANDLE_VALUE)return 0;unsigned n=0;do{++n;}while(FindNextFileW(h,&entry));FindClose(h);return n;}
 void CheckEntryErrors(){for(const auto& c:Fixture::calls)Check(c.entryError==777,"every native call receives original entry LastError");}
 bool EmptyRelease(const ConfirmedRelease& r){
     return !r.session&&!r.canvas&&!r.downSequence&&!r.upSequence;
 }
 bool ReleaseMatches(const ConfirmedRelease& r,uint64_t down,uint64_t up){
     return r.session==Fixture::session&&r.canvas==canvasWindow&&r.downSequence==down&&r.upSequence==up;
 }
 void CheckReleaseAtAck(uint64_t end){
     Check(end==2&&Fixture::ack==1&&status.completed==2&&Fixture::scopeEnd==2&&
           !Fixture::inputSequence&&!status.upCompleted&&EmptyRelease(GetStatus().confirmedRelease),
           "genuine UP returned to owner but has no release marker before its source ACK");
     Fixture::beforeAck=nullptr;
 }
 void CheckConfirmedRelease(){
     Reset();Begin();Append(WM_LBUTTONUP,400,400,2001);
     Fixture::beforeAck=CheckReleaseAtAck;
     const auto result=Dispatch(1);
     const auto first=GetStatus().confirmedRelease;
     Check(result==0x96000002&&GetLastError()==802&&!Fixture::beforeAck&&Fixture::ack==2&&
           ReleaseMatches(first,1,2),"return and source ACK publish the first exact session, canvas and sequence pair");
     Append(WM_LBUTTONDOWN,410,410,2010);
     Check(BrushLabInputTrace::trackedRelease==2,"window return tracking starts after this UP acknowledgement");
     Check(ReleaseMatches(GetStatus().confirmedRelease,1,2)&&!ReleaseMatches(first,3,5),
           "queued physical press cannot turn old evidence into proof for its new DOWN");
     Dispatch(2);
     Check(status.bound&&binding.downSequence==3&&EmptyRelease(GetStatus().confirmedRelease),
           "next owner DOWN invalidates the preceding release");
     Append(WM_MOUSEMOVE,420,420,2011);Dispatch(3);Append(WM_LBUTTONUP,420,420,2012);Dispatch(4);
     Check(Fixture::ack==5&&status.upCompleted==2&&ReleaseMatches(GetStatus().confirmedRelease,3,5),
           "adjacent completed stroke reports its new DOWN and UP");
     ConfirmedRelease otherThread;
     std::thread reader([&]{otherThread=GetStatus().confirmedRelease;});reader.join();
     Check(EmptyRelease(otherThread),"non-owner cannot read a release from another thread");

     Reset();Begin();Append(WM_LBUTTONUP,400,400,2001);
     Fixture::beforeAck=CheckReleaseAtAck;Fixture::ackOkay=false;
     const auto refused=Dispatch(1);
     Check(!BrushLabInputTrace::trackedRelease,"denied source ACK cannot arm a window return");
     Check(refused==0x96000002&&GetLastError()==802&&!Fixture::beforeAck&&status.reason==26&&
           Fixture::ack==1&&!status.upCompleted&&EmptyRelease(GetStatus().confirmedRelease),
           "an actual UP return followed by denied ACK publishes nothing");

     Reset();Begin();Prefix();Fixture::mutateAt=2;Fixture::mutation=13;
     Dispatch(4);
     Check(status.reason==38&&Fixture::ack==2&&Fixture::journal[5].message==WM_LBUTTONUP&&
           !status.upCompleted&&EmptyRelease(GetStatus().confirmedRelease),
           "actual outside click leaves the unacknowledged UP with no release marker");

     for(unsigned mode=0;mode<6;++mode){
         Reset();Begin();Append(WM_LBUTTONUP,400,400,2001);Dispatch(1);
         Check(ReleaseMatches(GetStatus().confirmedRelease,1,2),"lifetime test starts with a proven release");
         switch(mode){
         case 0:RequestDisable();break;
         case 1:SetEnabled(false,nullptr,nullptr);break;
         case 2:++Fixture::session;break;
         case 3:Fixture::active=false;break;
         case 4:BrushLabInputTrace::ObserveBoundary(mainWindow,WM_COMMAND,0,0,BrushLabInputTrace::BoundaryOrigin::Removed);break;
         case 5:Fixture::sourceError=ERROR_CANCELLED;break;
         }
         Check(EmptyRelease(GetStatus().confirmedRelease)&&status.upCompleted==1&&Fixture::ack==2,
               "stopped, replaced, ended, fenced or failed source cannot expose its previous successful release");
     }
     Reset();Begin();RequestDisable();Append(WM_LBUTTONUP,400,400,2001);Dispatch(1);
     Check(!enabled.load()&&status.drainCompleted&&status.upCompleted==1&&Fixture::ack==2&&
           EmptyRelease(GetStatus().confirmedRelease),"closing drain honors the real UP without leaving a live marker");
 }
 void CheckInitialPressArchive(){
     for(unsigned variant=0;variant<3;++variant){
         Reset();Fixture::capture=mainWindow;Begin();
         Append(WM_MOUSEMOVE,400,400,2016);
         Fixture::published=1; // Only DOWN has reached the source.
         if(variant==1)Fixture::capture=canvasWindow;
         if(variant==2)Fixture::dispatchExtra=1;
         const auto result=Dispatch(1);
         Check(Fixture::finishHeldRequests==unsigned(variant==0),"archive request requires stable capture and an unmodified message");
         if(!variant)Check(Fixture::finishAtPress&&Fixture::finishDown==1&&Fixture::finishSession==Fixture::session&&
                           Fixture::finishCanvas==canvasWindow&&Fixture::finishCapture==mainWindow&&
                           Fixture::finishPosition.x==400&&Fixture::finishPosition.y==400,"request identifies original DOWN and screen location");
         Check(status.reason==4&&Fixture::ack==1&&status.completed==1&&status.upCompleted==0&&
               Fixture::calls.size()==2&&Fixture::calls.back().sequence==0&&result==0x96000002,
               "original held move returns once, and no future source event is claimed");
     }
 }
 void CheckFirstNested(){
     for(unsigned variant=0;variant<4;++variant){
         Reset();Fixture::capture=mainWindow;Begin();Append(WM_MOUSEMOVE,420,420,2001);Dispatch(1);
         if(variant==1)Fixture::capture=canvasWindow;
         if(variant==2)Append(WM_MOUSEMOVE,432,432,2002);
         if(variant==3)Fixture::dispatchExtra=1;
         auto ret=Dispatch(1);const auto error=GetLastError();
         Check(status.reason==4&&readFloor==2&&status.completed==2&&!status.upCompleted&&
               ret==0x96000003&&error==803,"unmatched held MOVE preserves refusal, native return and confirmed prefix");
         Check(Fixture::finishHeldRequests==(variant==0?1u:0u),"only trusted bound held MOVE with source exhausted requests tail");
         if(!variant)Check(!Fixture::finishAtPress&&Fixture::finishDown==1&&Fixture::finishSession==Fixture::session&&
             Fixture::finishCanvas==canvasWindow&&Fixture::finishCapture==mainWindow,"read-only request carries original DOWN session and exact canvas");
     }
     for(unsigned mode:{16u,17u,18u,19u,20u,21u,22u,23u}){
         Reset();SaveDirectory();Fixture::capture=mainWindow;Fixture::sourceContinuous=true;Begin();Append(WM_LBUTTONUP,400,400,2001);
         Fixture::mutateAt=2;Fixture::mutation=mode;const auto result=Dispatch(1);const auto error=GetLastError();
         Check(status.reason==23&&status.upCompleted==0&&readFloor==1,"reentry still rejects without acknowledging real UP");
         Check(firstNested.observed&&firstNested.qpc&&firstNested.outer.phase==ForwardPhase::Source&&
               firstNested.outer.sequence==2&&firstNested.outer.message==WM_LBUTTONUP,"first nested observation identifies real outer UP");
         Check(firstNested.windowDispatchAvailable==(mode!=17),"unavailable original dispatch stays unavailable");
         if(mode!=17)Check(firstNested.windowMessage==WM_MOUSEMOVE&&firstNested.windowTime==3003&&firstNested.windowDispatchDepth==2,"second nested call cannot overwrite first known message");
         else Check(!firstNested.windowMessage&&!firstNested.windowTime&&!firstNested.windowDispatchDepth,"unknown first message never inherits later message or stale fields");
         Check(Fixture::nativeCalls==4&&Fixture::calls[2].entryError==691&&Fixture::calls[3].entryError==692&&
               result==0x96000004&&error==804,"both nested native calls retain order, return and error");
         Check(forwarding.phase==ForwardPhase::None&&!Fixture::fileOpens&&!Fixture::observerWrites,"outer phase restored and no callback wrote evidence");
         Check(firstNested.outerEntry.capture==mainWindow&&firstNested.entry.capture==(mode==19?canvasWindow:nullptr)&&
               firstNested.entry.thread==GetCurrentThreadId()&&firstNested.boundWindow==mainWindow&&
               firstNested.boundCanvas==canvasWindow&&firstNested.boundCapture==mainWindow&&
               firstNested.nestedReturned&&firstNested.outerReturned&&firstNested.outerEntry.qpc<=firstNested.qpc&&
               firstNested.qpc<=firstNested.nestedExit.qpc&&firstNested.nestedExit.qpc<=firstNested.outerExit.qpc,
               "capture transition recorded before rejection and after actual inner and outer returns");
         Check(firstNested.archiveRequest==(mode==16||mode==22)&&Fixture::archiveRequests==unsigned(firstNested.archiveRequest)&&
               Fixture::archiveArmed==(mode==16),"only eligible released UP/hover asks for source-only retention; explicit OFF wins");
         Check(firstNested.sameBoundSelf==(mode!=23),"nested callback on a different existing binding cannot request source retention");
         Check(Fixture::archiveScopeEnds==Fixture::archiveRequests&&Fixture::archiveScopeEndSequence==(firstNested.archiveRequest?2u:0u),
               "the actual UP return ends only its matching capture release scope");
         Check(!firstNested.archiveRequest||(Fixture::archiveUp==2&&Fixture::archiveWindow==mainWindow),"archive is tied to real UP and previous capture owner");
         Check(Fixture::calls[1].raw==Fixture::calls[2].raw&&Fixture::calls[1].raw==Fixture::calls[3].raw,
               "nested native original receives its input verbatim");
         Check(PollControl()&&BridgeFiles()==1,"diagnosis saved once from idle owner");
         const auto stop=GetStatus().lastStop;
         Check(stop.reason==23&&stop.sourceKnown&&stop.sourceSession==71&&stop.confirmedThrough==1&&
               stop.confirmedUps==0&&stop.returnedInputs==2&&stop.sourceReleased==1&&stop.retainedRecords==1&&
               stop.sourcePhase==unsigned(BrushLabInputTrace::Phase::Saved)&&stop.sourceOverflow==0,
               "saved source, native return, unconfirmed UP, diagnostic overflow and retained tail remain distinct");
         Fixture::session=72;Fixture::sourcePhase=BrushLabInputTrace::Phase::Failed;Fixture::overridePhase=true;
         Check(PollControl()&&GetStatus().lastStop.sourceSession==71&&GetStatus().lastStop.sourcePhase==unsigned(BrushLabInputTrace::Phase::Saved),
               "new unrelated source cannot overwrite last matching retention state");
         if(mode==16){Check(RequestDisable()&&!Fixture::archiveArmed,"explicit OFF after automatic bridge stop cancels late archive");}
         Check(SetEnabled(true,panelWindow,L"")&&!firstNested.observed&&!firstNested.qpc&&!firstNested.windowDispatchAvailable,
               "new enabled session clears prior saved first-reentry evidence");
         Check(GetStatus().lastStop.reason==23&&GetStatus().lastStop.retainedRecords==1&&GetStatus().reason==0,
               "last stop remains available after a new run starts");
     }
     Reset();SaveDirectory();Fixture::capture=mainWindow;Fixture::sourceContinuous=true;Begin();Append(WM_LBUTTONUP,400,400,2001);
     Fixture::mutateAt=2;Fixture::mutation=16;Fixture::throwAt=3;
     Check(DispatchCatch(1)&&GetLastError()==999&&!firstNested.nestedReturned&&!firstNested.outerReturned,
           "nested native exception unwinds the real source scope without changing the exception");
     Check(Fixture::archiveRequests==1&&Fixture::archiveScopeEnds==1&&Fixture::archiveScopeEndSequence==2&&
           readFloor==1&&!status.upCompleted&&status.reason==23,
           "exceptional UP return closes its capture release scope without confirming the source");
 }
 unsigned boundaryNativeCalls=0;DWORD boundaryNativeEntry=0;bool boundaryNativeThrow=false;HWND boundaryNativeWindow=nullptr;UINT boundaryNativeMessage=0;WPARAM boundaryNativeWp=0;LPARAM boundaryNativeLp=0;
 LRESULT WINAPI BoundaryNative(HWND w,UINT m,WPARAM wp,LPARAM lp){++boundaryNativeCalls;boundaryNativeEntry=GetLastError();boundaryNativeWindow=w;boundaryNativeMessage=m;boundaryNativeWp=wp;boundaryNativeLp=lp;SetLastError(899);if(boundaryNativeThrow)RaiseException(0xe0429898,0,0,nullptr);return LRESULT(0x98001234);}
 bool BoundaryCatch(){__try{BrushLabNativeBoundary::WithBoundary(mainWindow,WM_COMMAND,WPARAM(55),LPARAM(66),BrushLabInputTrace::BoundaryOrigin::SendMessage,BoundaryNative,mainWindow,UINT(WM_COMMAND),WPARAM(55),LPARAM(66));}__except(GetExceptionCode()==0xe0429898?EXCEPTION_EXECUTE_HANDLER:EXCEPTION_CONTINUE_SEARCH){return true;}return false;}
 unsigned apiScopeEntered=0,apiScopeExited=0;bool apiScopeFencedBefore=false,apiScopeReenter=false;DWORD apiScopeEntryError=0;Csp515MouseRaw::Packet apiScopeRaw{};
 struct ApiScope {ApiScope(){++apiScopeEntered;apiScopeFencedBefore=Fixture::sourceFenced;apiScopeEntryError=GetLastError();if(apiScopeReenter)Core(selfBytes.data(),apiScopeRaw.data());SetLastError(990);}~ApiScope(){++apiScopeExited;SetLastError(991);}};
 bool ScopedBoundaryCatch(){__try{BrushLabNativeBoundary::WithBoundaryScope<ApiScope>(mainWindow,WM_COMMAND,WPARAM(55),LPARAM(66),BrushLabInputTrace::BoundaryOrigin::SendMessage,BoundaryNative,mainWindow,UINT(WM_COMMAND),WPARAM(55),LPARAM(66));}__except(GetExceptionCode()==0xe0429898?EXCEPTION_EXECUTE_HANDLER:EXCEPTION_CONTINUE_SEARCH){return true;}return false;}
 uintptr_t NativeOnlyDispatch(const Csp515MouseRaw::Packet& raw,uint32_t tick){POINT p{Csp515MouseRaw::Read<int32_t>(raw,4),Csp515MouseRaw::Read<int32_t>(raw,8)};Fixture::message={};Fixture::message.hwnd=mainWindow;Fixture::message.message=WM_MOUSEMOVE;Fixture::message.time=tick;Fixture::message.wParam=MK_LBUTTON;Fixture::message.lParam=MAKELPARAM(p.x,p.y);ClientToScreen(mainWindow,&p);Fixture::message.pt=p;SetLastError(777);return Core(selfBytes.data(),raw.data());}
 bool NativeOnlyCatch(const Csp515MouseRaw::Packet& raw,uint32_t tick){__try{NativeOnlyDispatch(raw,tick);}__except(GetExceptionCode()==0xe0429696?EXCEPTION_EXECUTE_HANDLER:EXCEPTION_CONTINUE_SEARCH){return true;}return false;}
 void CheckPersistentArtistSession(){
     // 1. Mid-stroke captured outside-canvas drag (even past canvasRect + release outside canvas) succeeds.
     Reset(true);
     Fixture::capture=mainWindow;
     Append(WM_LBUTTONDOWN,400,400,2000);Dispatch(0);
     Check(!status.failed&&status.bound&&binding.capture==mainWindow,"captured DOWN binds");
     // canvasWindow is at (200,180)-(1200,980); drag past left (199) and right (1205) edges while captured.
     Append(WM_MOUSEMOVE,199,400,2001);Append(WM_MOUSEMOVE,1205,400,2002);Append(WM_MOUSEMOVE,500,400,2003);
     Dispatch(3);
     Check(!status.failed&&status.bound&&status.added==2&&status.completed==4,"captured outside-canvas prefix points accepted without Fail(8)");
     Fixture::hit=mainWindow; // release outside canvasWindow while still captured
     Append(WM_LBUTTONUP,1210,400,2004);Dispatch(4);
     Check(!status.failed&&!status.bound&&status.upCompleted==1&&enabled.load(),"captured outside-canvas UP completes cleanly");
     Fixture::hit=canvasWindow;Fixture::capture=nullptr;
     // 2. Idle keyboard (Ctrl+Z), UI capture, command, geometry do NOT uncheck or fence.
     for(UINT msg:{UINT(WM_KEYDOWN),UINT(WM_COMMAND),UINT(WM_CAPTURECHANGED),UINT(WM_WINDOWPOSCHANGING)}){
         Check(!BrushLabInputTrace::ObserveBoundary(mainWindow,msg,0,0,BrushLabInputTrace::BoundaryOrigin::Removed),"idle boundary ignored in persistent mode");
     }
     Check(enabled.load()&&!status.failed&&!Fixture::sourceFenced,"persistent session survives idle boundaries");
     // 3. Idle wheel, right-click, Source::Boundary, Alt+Click, and unclassified UI click do NOT uncheck.
     auto wheel=Point(WM_MOUSEWHEEL,400,400,2010);Fixture::journal.push_back(wheel);
     auto rdown=Point(WM_RBUTTONDOWN,400,400,2011);Fixture::journal.push_back(rdown);
     auto bnd=Point(unsigned(BrushLabInput::Boundary::ScopeLeft),0,0,2012);bnd.source=BrushLabInput::Source::Boundary;Fixture::journal.push_back(bnd);
     auto altDown=Point(WM_LBUTTONDOWN,410,410,2013);altDown.keyStates=BrushLabInput::MouseAlt;Fixture::journal.push_back(altDown);
     auto altUp=Point(WM_LBUTTONUP,410,410,2014);Fixture::journal.push_back(altUp);
     auto uiDown=Point(WM_LBUTTONDOWN,150,150,2015);Fixture::journal.push_back(uiDown);
     auto uiUp=Point(WM_LBUTTONUP,150,150,2016);Fixture::journal.push_back(uiUp);
     Fixture::published=Fixture::journal.size();
     // Native Alt+Click on canvas passes through without failing.
     auto altRaw=RawFor(altDown);Csp515MouseRaw::Write(altRaw,0x38,uint32_t(4));
     Dispatch(Fixture::journal.size()-4,&altRaw);
     Check(enabled.load()&&!status.failed&&!status.bound,"unbound Alt+Click passes through without disabling");
     // Next normal canvas stroke skips idle junk and binds cleanly!
     const auto nextIdx=Fixture::journal.size();
     Fixture::capture=mainWindow;
     Append(WM_LBUTTONDOWN,420,420,2020);Dispatch(nextIdx);
     Check(enabled.load()&&!status.failed&&status.bound&&status.strokes==2,"stroke binds cleanly after idle wheel/right-click/boundary/Alt+Click/UI click");
     Append(WM_MOUSEMOVE,440,440,2021);Append(WM_MOUSEMOVE,460,460,2022);Append(WM_LBUTTONUP,460,460,2023);
     Dispatch(nextIdx+2);Dispatch(nextIdx+3);
     Check(enabled.load()&&!status.failed&&!status.bound&&status.upCompleted==2&&status.added==3,"second stroke completes after idle events");
     // 4. Mid-stroke interruption soft-aborts ONLY that stroke and keeps persistent session checked for next stroke.
     const auto abortIdx=Fixture::journal.size();
     Append(WM_LBUTTONDOWN,430,430,2030);Dispatch(abortIdx);
     Append(WM_MOUSEMOVE,450,450,2031);Append(WM_MOUSEMOVE,470,470,2032);Append(WM_LBUTTONUP,470,470,2033);
     Check(!BrushLabInputTrace::ObserveBoundary(mainWindow,WM_KEYDOWN,VK_ESCAPE,0,BrushLabInputTrace::BoundaryOrigin::Removed),"mid-stroke key soft-aborts without fencing trace");
     Check(enabled.load()&&!status.failed&&!status.bound&&status.softAborts==1&&status.lastSoftAbortReason==32,"mid-stroke key soft-aborted stroke only");
     Dispatch(abortIdx+2);Dispatch(abortIdx+3);
     Check(enabled.load()&&!status.failed&&!status.bound&&status.added==3,"soft-aborted stroke adds zero further points");
     const auto afterAbort=Fixture::journal.size();
     Append(WM_LBUTTONDOWN,480,480,2040);Append(WM_MOUSEMOVE,500,500,2041);Append(WM_MOUSEMOVE,520,520,2042);Append(WM_LBUTTONUP,520,520,2043);
     Dispatch(afterAbort);Dispatch(afterAbort+2);Dispatch(afterAbort+3);
     Check(enabled.load()&&!status.failed&&!status.bound&&status.upCompleted==3&&status.added==4,"next stroke after soft abort binds and compensates cleanly");
     // 5. Fatal Lifetime (WM_CLOSE) still fences even in persistent mode.
     BrushLabInputTrace::BoundaryInfo closeInfo{};closeInfo.window=mainWindow;closeInfo.message=WM_CLOSE;closeInfo.cause=BrushLabInputTrace::BoundaryCause::Lifetime;
     Check(BoundaryPolicy(closeInfo),"fatal Lifetime boundary still fences in persistent mode");
     Fixture::capture=nullptr;
 }
}
int main(int argc,char** argv){
 Check(argc==3,"fixture paths");std::ifstream f(argv[1],std::ios::binary);std::array<Csp515MouseRaw::Packet,9> capture{};for(auto& p:capture)Check(bool(f.read(reinterpret_cast<char*>(p.data()),p.size())),"read immutable real capture");fixtureDown=capture[1];fixtureMove=capture[2];fixtureUp=capture[8];
 struct ActualUnmatched {std::array<uint32_t,8> values{};Csp515MouseRaw::Packet raw{};};std::array<ActualUnmatched,2> actual{};std::ifstream extras(argv[2],std::ios::binary);for(auto& a:actual){Check(bool(extras.read(reinterpret_cast<char*>(a.values.data()),32)),"read actual failing DOWN/pending timing");Check(bool(extras.read(reinterpret_cast<char*>(a.raw.data()),a.raw.size())),"read exact actual unmatched raw bytes");}
 WNDCLASSW wc{};wc.lpfnWndProc=DefWindowProcW;wc.hInstance=GetModuleHandleW(nullptr);wc.lpszClassName=L"742DEA58-ED6B-4402-BC11-20DFC6D08040-7BB2F0E3-9D9B-44A7-A305-4E6692276155";Check(RegisterClassW(&wc)!=0,"register real canvas class");
 mainWindow=CreateWindowW(L"STATIC",L"private main",WS_POPUP,100,80,1400,1000,nullptr,nullptr,wc.hInstance,nullptr);canvasWindow=CreateWindowW(wc.lpszClassName,L"private canvas",WS_CHILD|WS_VISIBLE,100,100,1000,800,mainWindow,nullptr,wc.hInstance,nullptr);panelWindow=CreateWindowW(L"STATIC",L"private panel",WS_OVERLAPPED,30,30,40,40,mainWindow,nullptr,wc.hInstance,nullptr);
 Check(mainWindow&&canvasWindow&&panelWindow&&!IsWindowVisible(mainWindow)&&!IsWindowVisible(canvasWindow)&&!IsWindowVisible(panelWindow),"real hidden parent child owned windows");
 CheckInitialPressArchive();CheckFirstNested();CheckConfirmedRelease();CheckPersistentArtistSession();
 for(unsigned scenario=0;scenario<8;++scenario){
    Reset();Fixture::capture=mainWindow;Begin();Append(WM_MOUSEMOVE,420,420,2001);Dispatch(1);
    Fixture::originAvailable=Fixture::lastInputAvailable=true;Fixture::latestInputTime=2001;
    Fixture::observedOrigin={IMDT_UNAVAILABLE,IMO_SYSTEM};
    auto update=binding.move;Csp515MouseRaw::Write(update,0x48,uint64_t(1200));
    NativeOnlyDispatch(update,2250);
    Check(!status.failed&&stationary.completed&&stationary.ordinal==1&&Fixture::ack==2,"first display update completes without consuming a point");
    if(scenario==1)Fixture::observedOrigin.originId=IMO_HARDWARE;
    if(scenario==4)Fixture::shiftCursor=true;
    if(scenario==6)Append(WM_MOUSEMOVE,425,425,2290);
    Csp515MouseRaw::Write(update,0x48,uint64_t(scenario==3?1200:1250));
    NativeOnlyDispatch(update,scenario==2?2250:2300);
    Check(Fixture::ack==2&&count==2&&Fixture::calls.back().raw==update&&!Fixture::calls.back().sequence,
          "second actual display callback is delivered unchanged and owns no input sequence");
    if(scenario==0||scenario==5||scenario==7){
        Check(!status.failed&&stationary.completed&&stationary.ordinal==2&&stationaryPasses==2&&
              previousStationary.completed&&previousStationary.end<=stationary.begin&&readFloor==2,
              "separate increasing updates at a verified endpoint both returned");
        if(scenario==5){
            Csp515MouseRaw::Write(update,0x48,uint64_t(1280));NativeOnlyDispatch(update,2330);
            Check(!status.failed&&stationaryPasses==3&&displayReturnCount==3&&Fixture::ack==2&&!Fixture::calls.back().sequence,
                  "third independently confirmed original within the bounded burst consumes no real point");
            Csp515MouseRaw::Write(update,0x48,uint64_t(1400));NativeOnlyDispatch(update,2501);
            Check(status.failed&&stationaryPasses==3&&displayReturnCount==3&&Fixture::ack==2,
                  "measured interval is bounded from the first update even if the last interval is short");
        }else if(scenario==7){
            Append(WM_LBUTTONUP,420,420,2230);Dispatch(2);
            Check(status.failed&&!status.upCompleted&&Fixture::ack==2,"the second original establishes the later clock floor");
        }else{
            Append(WM_LBUTTONUP,420,420,2500);Dispatch(2);Append(WM_LBUTTONDOWN,430,440,2501);Dispatch(3);
            Append(WM_MOUSEMOVE,440,460,2502);Dispatch(4);Append(WM_LBUTTONUP,440,460,2575);Dispatch(5);
            Check(!status.failed&&status.upCompleted==2&&Fixture::ack==6&&count==6,"both genuine releases and next stroke complete");
        }
    }else Check(status.failed&&stationaryPasses==1,"second update is independently checked for origin, timing, position and pending input");
 }
 for(unsigned scenario=0;scenario<8;++scenario){
    Reset();Fixture::capture=mainWindow;Begin();Append(WM_MOUSEMOVE,420,420,2001);Dispatch(1);
    Fixture::originAvailable=Fixture::lastInputAvailable=true;Fixture::latestInputTime=2001;
    Fixture::observedOrigin={IMDT_UNAVAILABLE,IMO_SYSTEM};
    auto update=binding.move;
    const unsigned accepted=scenario==0?unsigned(displayReturns.size()):2;
    for(unsigned i=0;i<accepted;++i){
        Csp515MouseRaw::Write(update,0x48,uint64_t(1200+i*2));NativeOnlyDispatch(update,2200+i*2);
        Check(!status.failed&&stationary.ordinal==i+1&&displayReturns[i].completed&&displayReturns[i].floorAfter==2&&
              !Fixture::calls.back().sequence&&Fixture::calls.back().raw==update,"each original has an independent return and no source ACK");
    }
    if(scenario==1)Fixture::observedOrigin.originId=IMO_INJECTED;
    if(scenario==2)Fixture::stationaryLeft=false;
    if(scenario==3)++Fixture::latestInputTime;
    if(scenario==4)Fixture::shiftCursor=true;
    if(scenario==5)Fixture::capture=canvasWindow;
    if(scenario==6)Append(WM_MOUSEMOVE,435,425,2299);
    Csp515MouseRaw::Write(update,0x48,uint64_t(scenario==7?1201:1299));NativeOnlyDispatch(update,2300);
    Check(status.failed&&stationaryPasses==accepted&&displayReturnCount==accepted&&Fixture::ack==2&&
          !Fixture::calls.back().sequence,"bounded history, origin, held point, scope, pending input and previous native clock rechecked");
 }
 for(unsigned variant=0;variant<19;++variant){
    Reset();Fixture::capture=mainWindow;Begin();Append(WM_MOUSEMOVE,420,420,2001);Dispatch(1);
    Fixture::originAvailable=Fixture::lastInputAvailable=true;Fixture::latestInputTime=2001;
    Fixture::observedOrigin={IMDT_MOUSE,IMO_SYSTEM};
    auto actual=binding.move;Csp515MouseRaw::Write(actual,0x48,uint64_t(1200));
    if(variant==1)Fixture::observedOrigin.originId=IMO_UNAVAILABLE;
    if(variant==2)Fixture::observedOrigin.originId=IMO_HARDWARE;
    if(variant==3)Fixture::observedOrigin.originId=IMO_INJECTED;
    if(variant==4)Fixture::observedOrigin.deviceType=IMDT_PEN;
    if(variant==5)Fixture::originAvailable=false;
    if(variant==6)Fixture::lastInputAvailable=false;
    if(variant==7)++Fixture::latestInputTime;
    if(variant==8)Csp515MouseRaw::Write(actual,0x48,uint64_t(999));
    if(variant==9)Append(WM_MOUSEMOVE,425,425,2100);
    if(variant==10)Fixture::capture=canvasWindow;
    if(variant==11){Fixture::mutateAt=3;Fixture::mutation=3;}
    if(variant==12)Fixture::throwAt=3;
    if(variant>=14)Fixture::observedOrigin.deviceType=IMDT_UNAVAILABLE;
    if(variant==15)Fixture::cursorReadable=false;
    if(variant==16)Fixture::shiftCursor=true;
    if(variant==17)Fixture::stationaryLeft=false;
    if(variant==18)Fixture::observedOrigin.originId=IMO_UNAVAILABLE;
    if(variant==12){
        Check(NativeOnlyCatch(actual,2250)&&GetLastError()==999&&status.failed&&!stationary.completed&&
              Fixture::ack==2,"native exception leaves the real source prefix unchanged");continue;
    }
    const auto result=NativeOnlyDispatch(actual,2250);
    Check(result==0x96000003&&GetLastError()==803&&Fixture::calls.back().raw==actual&&
          !Fixture::calls.back().sequence&&Fixture::ack==2&&count==2,"unmatched original returns without a fabricated point");
    if(variant==0||variant==13||variant==14){
        Check(stationary.forwarded&&stationary.completed&&stationary.floorBefore==stationary.floorAfter&&
              !status.failed&&status.bound,"one identified system update preserves the current gesture");
        if(variant==13){
            Append(WM_LBUTTONUP,420,420,2050);Dispatch(2);
            Check(status.failed&&Fixture::ack==2&&!status.upCompleted,"later source cannot move the host clock backward");continue;
        }
        Append(WM_LBUTTONUP,420,420,2500);Dispatch(2);
        Append(WM_LBUTTONDOWN,430,440,2501);Dispatch(3);
        Append(WM_MOUSEMOVE,440,460,2502);Dispatch(4);
        auto next=binding.move;Fixture::latestInputTime=2502;Csp515MouseRaw::Write(next,0x48,uint64_t(1040));
        NativeOnlyDispatch(next,2530);
        Append(WM_LBUTTONUP,440,460,2575);Dispatch(5);
        Check(stationaryPasses==2&&stationaryCandidates==2&&status.strokes==2&&status.upCompleted==2&&Fixture::ack==6&&count==6&&!status.failed,
              "two distinct source strokes and two true releases complete after stationary system MOVE");
    }else Check(status.failed&&(!stationary.forwarded||variant==11),"ambiguous input or changed ownership keeps prior refusal");
 }
 Reset();Begin();Prefix();auto ret=Dispatch(4);Check(ret==0x96000005&&GetLastError()==805,"missing prefix returns real current result/error");Check(status.added==3&&status.matched==2&&status.completed==5,"all missing points consumed once");Check(status.afterPhysicalUp==4,"late prefix completed after physical UP was recorded");ret=Dispatch(5);Check(ret==0x96000006&&GetLastError()==806,"UP original result/error");Check(status.upCompleted==1&&!status.bound&&status.completed==6&&!status.failed,"UP occurs after complete prefix");
 for(size_t i=0;i<6;++i){Check(Fixture::calls[i].sequence==i+1,"native input sequence exact");Check(Csp515MouseRaw::Read<uint64_t>(Fixture::calls[i].raw,0x48)==1000+i,"true source intervals preserved");Check(Csp515MouseRaw::Read<uint32_t>(Fixture::calls[i].raw,0)==(i==0?4:(i==5?6:1)),"DOWN MOVEs UP exact order");}CheckEntryErrors();Check(Fixture::leases==3&&Fixture::releases==3&&Fixture::scopeBegin==6&&Fixture::scopeEnd==6,"borrow and input scope balanced");
 // Actual leading SetCursor event and unknown native return addresses are untouched.
 Reset();Append(WM_LBUTTONDOWN,400,400,2000);auto raw=RawFor(Fixture::journal[0]);Csp515MouseRaw::Write(raw,0,uint32_t(15));Dispatch(0,&raw);Check(Fixture::nativeCalls==1&&count==0&&!status.bound,"unknown raw kind forwarded");
 SetLastError(777);Hook(selfBytes.data(),raw.data());Check(Fixture::nativeCalls==2&&GetLastError()==802&&count==0,"unknown return address forwarded");
 // Unbound hover defaults are not stroke admission; only the later real DOWN is validated.
 for(unsigned variant=0;variant<2;++variant){Reset();Append(WM_MOUSEMOVE,400,400,1999);raw=RawFor(Fixture::journal[0]);Csp515MouseRaw::Write(raw,0xc,uint32_t(0));if(variant==0)Csp515MouseRaw::Write(raw,0x40,0.0);else Csp515MouseRaw::Write(raw,0x84,uint32_t(0x96000001));Check(Csp515MouseRaw::ValidateOrdinaryUnmodified(raw)!=Csp515MouseRaw::Reject::None,"hover intentionally outside strict stroke profile");ret=Dispatch(0,&raw);Check(ret==0x96000001&&GetLastError()==801&&Fixture::nativeCalls==1&&!status.failed&&!status.bound&&count==0&&Fixture::scopeBegin==0,"unbound unsupported hover transparently forwards without poisoning session");Check(Fixture::calls[0].raw==raw&&Fixture::calls[0].sequence==0&&Fixture::calls[0].entryError==777,"hover original data ABI and error preserved");Append(WM_LBUTTONDOWN,400,400,2000);ret=Dispatch(1);Check(ret==0x96000002&&GetLastError()==802&&status.bound&&!status.failed&&status.strokes==1&&status.matched==1&&count==1&&Fixture::calls.back().sequence==2,"real DOWN binds after out-of-profile hover");}
 // Current packet validation and full-prefix rejection must precede added work.
 for(unsigned test=0;test<13;++test){Reset();Begin();Prefix();switch(test){
 case 0:Fixture::journal[2].keyStates=BrushLabInput::MouseControl;break;
 case 1:Fixture::journal[2].source=BrushLabInput::Source::Boundary;break;
 case 2:Fixture::overflow=1;break;case 3:Fixture::sealed=true;break;case 4:++Fixture::epoch;break;
 case 5:Fixture::journal[4].session=999;break;case 6:Fixture::journal[2].session=999;break;
 case 7:Fixture::journal[2].x=0;break;case 8:Fixture::journal[2].extraInfo=0xff515700;break;
 case 9:Fixture::journal[2].sourceTime=1999;break;case 10:Fixture::journal[4].observedQpc=100001;break;
 case 11:Fixture::readFailure=2;break;case 12:Fixture::dispatchDepth=2;break;}
 ret=Dispatch(4);Check(status.failed&&!status.bound&&status.added==0&&Fixture::nativeCalls==2,"unsupported entire prefix falls back before any added point");Check(ret==0x96000002&&GetLastError()==802,"rejection forwards original current result/error");CheckEntryErrors();}
 Reset();Begin();Prefix();SetWindowPos(canvasWindow,nullptr,110,100,1000,800,SWP_NOZORDER|SWP_NOACTIVATE);Dispatch(4);Check(status.failed&&status.reason==7&&status.added==0,"actual HWND geometry mutation rejects");SetWindowPos(canvasWindow,nullptr,100,100,1000,800,SWP_NOZORDER|SWP_NOACTIVATE);
 Reset();Begin();Prefix();Put(selfBytes.data(),0,hostBase+0x4596bc9);Dispatch(4);Check(status.failed&&status.reason==3&&status.added==0,"wrong native self RTTI rejects");
 Reset();Begin();Prefix();Fixture::hit=panelWindow;Dispatch(4);Check(status.failed&&status.reason==3&&status.added==0,"owned panel occlusion rejects");
 Reset();Begin();Prefix();count=Capacity-1;Dispatch(4);Check(!status.failed&&status.recordsTruncated&&status.recordDrops==3&&count==Capacity&&Fixture::nativeCalls==5&&status.added==3,"diagnostic capacity never blocks actual prefix consumption");
 // Native abnormal return cannot publish success; all scope/lease/depth cleanup runs.
 Reset();Begin();Prefix();Fixture::throwAt=3;Check(DispatchCatch(4),"original native SEH propagates");Check(GetLastError()==999&&depth==0&&Fixture::leases==Fixture::releases&&Fixture::scopeAbnormal==1,"SEH leaves ABI error and borrowers correct");Check(status.failed&&status.reason==19&&!status.bound&&status.added==1&&status.completed==2,"abnormal added call not acknowledged as completed");Check(!enabled.load()&&Fixture::stops==1&&!Fixture::stoppedWithLease&&!status.drainCompleted,"SEH failure closes source after lease while exception still propagates");
 Reset();Begin();Prefix();enabled=false;ret=Dispatch(4);Check(Fixture::nativeCalls==2&&status.added==0&&GetLastError()==802,"OFF forwards untouched");
 Reset();Append(WM_LBUTTONDOWN,400,400,2000);Fixture::current=false;Dispatch(0);Check(Fixture::nativeCalls==1&&count==0&&GetLastError()==801,"no native dispatch scope forwards");CheckEntryErrors();
 Reset();Append(WM_LBUTTONDOWN,400,400,2000);Fixture::begin=false;Dispatch(0);Check(Fixture::nativeCalls==1&&count==0&&GetLastError()==801,"no prefix lease forwards");CheckEntryErrors();
 Reset();Append(WM_LBUTTONDOWN,400,400,2000);Fixture::recursive=true;Dispatch(0);Check(Fixture::nativeCalls==2&&status.completed==1&&depth==0,"reentry forwards without double journal consumption");
 Reset();Begin();Prefix();Fixture::scope=false;Dispatch(4);Check(Fixture::scopeBegin==5&&Fixture::scopeEnd==1,"observer declined scope never receives unmatched end");
 // Native callbacks can invalidate the admission between immutable prefix reads.
 for(unsigned mutation=1;mutation<=2;++mutation){Reset();Begin();Prefix();Fixture::mutateAt=2;Fixture::mutation=mutation;Dispatch(4);Check(status.failed&&!status.bound&&status.added==1&&Fixture::nativeCalls==3,"native callback mutation stops further missing prefix");Check(Fixture::calls[2].sequence==0,"after mutation current native event is unclaimed fallback");Check(Fixture::leases==Fixture::releases,"mutation releases immutable prefix lease");if(mutation==2)SetWindowPos(canvasWindow,nullptr,100,100,1000,800,SWP_NOZORDER|SWP_NOACTIVATE);}
 Reset();Begin();Append(WM_MOUSEMOVE,420,420,2001);Append(WM_MOUSEMOVE,420,420,2001);Append(WM_MOUSEMOVE,420,420,2001);Append(WM_LBUTTONUP,420,420,2002);Dispatch(3);Dispatch(4);Check(status.added==2&&status.upCompleted==1&&Fixture::calls.size()==5,"same position and source millisecond duplicates retain every journal sequence");for(size_t i=0;i<5;++i)Check(Fixture::calls[i].sequence==i+1,"duplicate association chooses final native match and consumes earlier sequence");
 for(unsigned test=0;test<3;++test){Reset();Append(WM_LBUTTONDOWN,400,400,2000);raw=RawFor(Fixture::journal[0]);if(test==0)Csp515MouseRaw::Write(raw,0x38,uint32_t(4));if(test==1)Csp515MouseRaw::Write(raw,0x40,0.5);if(test==2)Csp515MouseRaw::Write(raw,0x5c,uint32_t(2));Dispatch(0,&raw);Check(status.failed&&status.reason==2&&count==0,"actual native modifier pressure or source profile declined before bind");}
 Reset();Append(WM_LBUTTONDOWN,400,400,2000);raw=RawFor(Fixture::journal[0]);uintptr_t threadResult=0;DWORD threadError=0;std::thread other([&]{SetLastError(777);threadResult=Core(selfBytes.data(),raw.data());threadError=GetLastError();});other.join();Check(threadResult==0x96000001&&threadError==801&&count==0&&Fixture::leases==0,"foreign owner thread forwards without journal/native scope");CheckEntryErrors();
 // A borrow remaining readable after Stop/disable is not native admission.
 for(unsigned mutation=3;mutation<=5;++mutation){Reset();Begin();Prefix();Fixture::mutateAt=2;Fixture::mutation=mutation;ret=Dispatch(4);const unsigned expected=mutation==5?4:3;Check(status.failed&&!status.bound&&status.added<=1&&Fixture::nativeCalls==expected,"Stop disable or nested actual UP halts additional generated points");Check(Fixture::calls.back().sequence==0,"real current event falls back once without accepted bridge claim");Check(ret==0x96000000+expected&&GetLastError()==800+expected,"failed bridge preserves real current original result");Check(Fixture::leases==Fixture::releases&&depth==0,"stop/reentry drains lease and hook depth");if(mutation==5){Check(Csp515MouseRaw::Read<uint32_t>(Fixture::calls[2].raw,0)==6,"nested real UP forwarded once");Check(status.reason==23,"nested mouse callback records explicit rejection");}}
 Reset();Begin();Prefix();Dispatch(4);Fixture::mutateAt=6;Fixture::mutation=4;Dispatch(5);Check(status.failed&&!status.bound&&binding.window==nullptr&&binding.next==0&&status.upCompleted==0,"disable during real UP does not resurrect binding or success counters");
 Reset();Begin();Prefix();Fixture::mutateAt=2;Fixture::mutation=6;Dispatch(4);Check(status.failed&&status.added==1&&Fixture::nativeCalls==3,"native capture mutation halts remaining generated points");
 // Native clock wrap near UINT32_MAX wraps cleanly via modular 32-bit arithmetic (BI-L1).
 Reset();Append(WM_LBUTTONDOWN,400,400,0xfffffffcu);raw=RawFor(Fixture::journal[0]);Csp515MouseRaw::Write(raw,0x48,uint64_t(0xfffffff0));Dispatch(0,&raw);Check(!status.failed&&status.bound,"native DWORD wrap accepted at DOWN");
 Append(WM_MOUSEMOVE,420,420,2);Dispatch(1);Check(!status.failed&&Csp515MouseRaw::Read<uint64_t>(Fixture::calls.back().raw,0x48)==0xfffffff6ull,"native DWORD pre-wrap MOVE translated");
 Append(WM_LBUTTONUP,420,420,16);Dispatch(2);Check(!status.failed&&!status.bound&&status.upCompleted==1&&Csp515MouseRaw::Read<uint64_t>(Fixture::calls.back().raw,0x48)==4ull,"native DWORD post-wrap UP translated cleanly");
 Reset();Append(WM_LBUTTONDOWN,400,400,0xfffffffcu);Dispatch(0);Append(WM_MOUSEMOVE,420,420,2);Dispatch(1);Check(!status.failed&&Csp515MouseRaw::Read<uint64_t>(Fixture::calls.back().raw,0x48)==1006,"source DWORD wrap translated correctly");
 // One continuous source can already contain later strokes when the first UP returns.
 Reset();Append(WM_LBUTTONDOWN,400,400,2000);Append(WM_MOUSEMOVE,420,420,2001);Append(WM_MOUSEMOVE,440,440,2002);Append(WM_LBUTTONUP,440,440,2003);Append(WM_MOUSEMOVE,460,460,2004);Append(WM_LBUTTONDOWN,460,460,90000);Append(WM_MOUSEMOVE,480,480,90001);Append(WM_MOUSEMOVE,500,500,90002);Append(WM_LBUTTONUP,500,500,90003);
 Dispatch(0);Dispatch(2);Dispatch(3);Check(status.upCompleted==1&&readFloor==4&&Fixture::journalBegin==4&&Fixture::journal.size()==9,"first UP retires only its own prefix and preserves next stroke");Dispatch(4);Check(readFloor==5&&count==4&&!status.failed,"interstroke hover acknowledged without brush record");++Fixture::epoch;Dispatch(5);Dispatch(7);Dispatch(8);Check(!status.failed&&!status.bound&&status.strokes==2&&status.upCompleted==2&&status.added==2&&status.completed==8&&readFloor==9,"next stroke binds fresh epoch and clock after arbitrarily long idle");const uint64_t expectedSequences[]={1,2,3,4,0,6,7,8,9};for(size_t i=0;i<9;++i)Check(Fixture::calls[i].sequence==expectedSequences[i],"two strokes and hover native order exact");
 // Even identical source milliseconds/positions cannot associate with a future stroke.
 Reset();Append(WM_LBUTTONDOWN,400,400,2000);Append(WM_LBUTTONUP,400,400,2000);Append(WM_LBUTTONDOWN,400,400,2000);Append(WM_LBUTTONUP,400,400,2000);for(size_t i=0;i<4;++i)Dispatch(i);Check(!status.failed&&status.strokes==2&&status.upCompleted==2&&count==4,"same-ms same-position DOWN/UP bind first unconsumed boundaries");for(size_t i=0;i<4;++i)Check(Fixture::calls[i].sequence==i+1,"same-ms stroke boundaries consumed exactly once");const auto completedBefore=status.completed;Dispatch(0);Check(status.failed&&status.completed==completedBefore&&status.strokes==2&&Fixture::calls.back().sequence==0,"duplicate old native DOWN never rebinds retired source");
 Reset();Append(WM_MOUSEMOVE,400,400,2000);Append(WM_LBUTTONDOWN,400,400,2001);Append(WM_MOUSEMOVE,400,400,2000);Dispatch(0);Check(!status.failed&&readFloor==1&&Fixture::journalBegin==1,"hover acknowledgement cannot cross a future DOWN");Dispatch(1);Check(status.bound&&Fixture::calls.back().sequence==2,"future DOWN survives matching hover prefix");
 // Proven UI clicks between strokes are transparent, not a drawing guard failure.
 Reset();Begin();Append(WM_LBUTTONUP,400,400,2001);Dispatch(1);HWND toolbar=CreateWindowW(L"STATIC",L"private toolbar",WS_CHILD,1,1,80,60,mainWindow,nullptr,wc.hInstance,nullptr);Check(toolbar!=nullptr,"hidden toolbar");Fixture::hit=toolbar;Append(WM_LBUTTONDOWN,120,120,2002);Dispatch(2);Check(!status.failed&&!status.bound&&status.strokes==1&&readFloor==3&&Fixture::calls.back().sequence==0,"confirmed noncanvas UI DOWN passes and retires only its actual point");Append(WM_LBUTTONUP,120,120,2003);Dispatch(3);++Fixture::epoch;Fixture::hit=canvasWindow;Append(WM_LBUTTONDOWN,400,400,2004);Dispatch(4);Append(WM_LBUTTONUP,400,400,2005);Dispatch(5);Check(!status.failed&&status.strokes==2&&status.upCompleted==2&&readFloor==6,"tool UI boundary between strokes allows new canvas binding");DestroyWindow(toolbar);
 // A normal OFF request drains only the already-bound stroke before detaching input.
 Reset();Begin();Prefix();Append(WM_LBUTTONDOWN,400,400,2010);Check(RequestDisable()&&enabled.load()&&status.pendingStop&&Fixture::stops==0,"OFF request preserves active input until current native UP");Dispatch(4);Check(status.pendingStop&&status.bound&&Fixture::stops==0,"pending OFF continues all missing held points");ret=Dispatch(5);Check(ret==0x96000006&&GetLastError()==806&&!enabled.load()&&!status.pendingStop&&status.drainCompleted&&!status.failed&&status.upCompleted==1,"native UP completes before normal OFF and preserves ABI");Check(Fixture::stops==1&&Fixture::stopAtCalls==6&&!Fixture::stoppedWithLease&&Fixture::journalBegin==6&&readFloor==6,"stop runs after prefix lease release and preserves following DOWN");Dispatch(6);Check(Fixture::calls.back().sequence==0&&status.strokes==1,"future real DOWN after OFF is original-only");
 Reset();Begin();Prefix();Fixture::mutateAt=2;Fixture::mutation=7;Dispatch(4);Check(status.bound&&status.pendingStop&&!status.failed&&Fixture::stops==0&&status.added==3,"OFF inside added native callback requests drain without interrupting it");Dispatch(5);Check(status.drainCompleted&&!enabled.load()&&Fixture::stops==1&&!Fixture::stoppedWithLease,"callback OFF finalizes after actual UP and lease");
 // Losing the source/dispatch while bound is explicit failure, never stale state.
 Reset();Append(WM_LBUTTONDOWN,400,400,2000);Fixture::mutateAt=1;Fixture::mutation=3;ret=Dispatch(0);Check(ret==0x96000001&&GetLastError()==801&&status.failed&&!status.bound&&status.reason==28,"Stop during actual DOWN cannot leave stale native admission");
 for(unsigned unavailable=0;unavailable<2;++unavailable){Reset();Begin();Prefix();if(unavailable==0)Fixture::current=false;else Fixture::begin=false;ret=Dispatch(4);Check(status.failed&&!status.bound&&status.reason==(unavailable?30:29)&&ret==0x96000002&&GetLastError()==802,"missing dispatch or source lease fails bound bridge and forwards true current once");Check(!enabled.load()&&!status.pendingStop&&!status.drainCompleted&&Fixture::stops==1&&Fixture::stopAtCalls==2&&!Fixture::stoppedWithLease,"early failed admission closes source only after true callback and releases");}
 Reset();Append(WM_LBUTTONDOWN,400,400,2000);Fixture::ackOkay=false;ret=Dispatch(0);Check(status.failed&&status.reason==26&&!status.bound&&Fixture::nativeCalls==1&&Fixture::ack==0&&ret==0x96000001&&GetLastError()==801,"ack failure does not reexecute original or claim retained prefix");
 Reset();Begin();Append(WM_MOUSEMOVE,420,420,47001);Dispatch(1);Check(status.failed&&status.reason==9&&status.added==0,"single stroke clock still bounded independently of continuous session");Check(!enabled.load()&&Fixture::stops==1&&!status.drainCompleted&&!Fixture::stoppedWithLease,"ordinary prefix rejection ends failed source without claiming normal drain");
 Reset();for(unsigned stroke=0;stroke<200;++stroke){const auto i=Fixture::journal.size();Append(WM_LBUTTONDOWN,400,400,100000+stroke*2);Append(WM_LBUTTONUP,400,400,100001+stroke*2);Dispatch(i);Dispatch(i+1);}Check(!status.failed&&status.strokes==200&&status.upCompleted==200&&Fixture::journalBegin==400&&Fixture::reads<2400,"many strokes retain monotonic floor without rescanning old journal");
 // Complete source-only noncanvas clicks (including title bars) can precede
 // a canvas DOWN without ever passing through the native mouse wrapper.
 Reset();Append(WM_MOUSEMOVE,400,400,1990);Append(WM_LBUTTONDOWN,120,100,1991);Append(WM_LBUTTONUP,120,100,1992);Append(WM_MOUSEMOVE,400,400,1993);Append(WM_LBUTTONDOWN,120,100,1994);Append(WM_MOUSEMOVE,125,100,1995);Append(WM_LBUTTONUP,125,100,1996);Append(WM_LBUTTONDOWN,400,400,2000);Append(WM_MOUSEMOVE,420,420,2001);Append(WM_MOUSEMOVE,440,440,2002);Append(WM_LBUTTONUP,440,440,2003);for(size_t at:{size_t(1),size_t(4)}){Fixture::journal[at].fields|=BrushLabInput::MouseHitScope;Fixture::journal[at].mouseHitScope=uint32_t(BrushLabInput::MouseScope::NonCanvas);}Dispatch(7);Check(!status.failed&&status.bound&&Fixture::nativeCalls==1&&Fixture::calls[0].sequence==8&&readFloor==8&&count==1,"two complete classified noncanvas clicks skip only UI prefix before real canvas DOWN");Dispatch(9);Dispatch(10);Check(!status.failed&&status.upCompleted==1&&status.added==1&&Fixture::nativeCalls==4&&readFloor==11,"all true canvas points retain exact native order after skipped UI intervals");for(size_t i=0;i<4;++i)Check(Fixture::calls[i].sequence==i+8,"source-only UI intervals never produce fabricated native brush calls");
 for(unsigned bad=0;bad<10;++bad){Reset();Append(WM_LBUTTONDOWN,120,100,1990);Append(WM_MOUSEMOVE,125,100,1991);Append(WM_LBUTTONUP,125,100,1992);Append(WM_LBUTTONDOWN,400,400,2000);Fixture::journal[0].fields|=BrushLabInput::MouseHitScope;Fixture::journal[0].mouseHitScope=uint32_t(BrushLabInput::MouseScope::NonCanvas);switch(bad){case 0:Fixture::journal[0].mouseHitScope=uint32_t(BrushLabInput::MouseScope::Unknown);break;case 1:Fixture::journal[0].mouseHitScope=uint32_t(BrushLabInput::MouseScope::Canvas);break;case 2:Fixture::journal[0].fields&=~BrushLabInput::MouseHitScope;break;case 3:Fixture::journal[2].message=WM_MOUSEMOVE;break;case 4:Fixture::journal[1].message=WM_LBUTTONDOWN;break;case 5:Fixture::journal[1].source=BrushLabInput::Source::Boundary;break;case 6:Fixture::journal[1].sourceTime=1989;break;case 7:Fixture::journal[1].sequence+=1;break;case 8:Fixture::journal[2].observedQpc=Fixture::dispatchQpc+1;break;case 9:Fixture::journal[1].session+=1;break;}ret=Dispatch(3);Check(status.failed&&status.reason==4&&!status.bound&&Fixture::nativeCalls==1&&count==0&&readFloor==0&&Fixture::ack==0&&ret==0x96000001&&GetLastError()==801,"unknown/canvas/incomplete/nested/boundary/malformed source interval cannot be crossed");}
 Reset();Append(WM_LBUTTONDOWN,400,400,2000);Append(WM_LBUTTONUP,400,400,2000);Append(WM_LBUTTONDOWN,400,400,2000);Append(WM_LBUTTONUP,400,400,2000);Fixture::journal[0].fields|=BrushLabInput::MouseHitScope;Fixture::journal[0].mouseHitScope=uint32_t(BrushLabInput::MouseScope::NonCanvas);Dispatch(2);Dispatch(3);Check(!status.failed&&status.strokes==1&&status.upCompleted==1&&Fixture::calls.size()==2&&Fixture::calls[0].sequence==3&&Fixture::calls[1].sequence==4,"same-time same-position old noncanvas DOWN cannot masquerade as target canvas DOWN");
 Reset();Append(WM_LBUTTONDOWN,120,100,1990);Append(WM_MOUSEMOVE,125,100,1991);Append(WM_LBUTTONUP,125,100,1992);Append(WM_MOUSEMOVE,400,400,2000);Fixture::journal[0].fields|=BrushLabInput::MouseHitScope;Fixture::journal[0].mouseHitScope=uint32_t(BrushLabInput::MouseScope::NonCanvas);Dispatch(3);Check(!status.failed&&!status.bound&&readFloor==4&&Fixture::calls.size()==1&&Fixture::calls[0].sequence==0,"actual hover can retire complete proven noncanvas interval without painting");
 Reset();Begin();Append(WM_LBUTTONDOWN,120,100,2001);Append(WM_LBUTTONUP,120,100,2002);Append(WM_MOUSEMOVE,420,420,2003);Fixture::journal[1].fields|=BrushLabInput::MouseHitScope;Fixture::journal[1].mouseHitScope=uint32_t(BrushLabInput::MouseScope::NonCanvas);Dispatch(3);Check(status.failed&&status.reason==4&&status.added==0&&readFloor==1,"bound stroke never skips even classified noncanvas nested input");
 Reset();Append(WM_MOUSEMOVE,400,400,2000);Append(WM_LBUTTONDOWN,120,100,2000);Append(WM_LBUTTONUP,120,100,2000);Append(WM_MOUSEMOVE,400,400,2000);Fixture::journal[1].fields|=BrushLabInput::MouseHitScope;Fixture::journal[1].mouseHitScope=uint32_t(BrushLabInput::MouseScope::NonCanvas);Dispatch(0);Check(!status.failed&&readFloor==1,"matched hover cannot jump across future proven UI click with repeated time and position");Dispatch(3);Check(!status.failed&&readFloor==4,"later actual hover can retire its preceding complete UI click");
 // No evidence IO may run in the native hook stack, including its cleanup tail.
 Reset();SaveDirectory();Begin();Prefix();RequestDisable();Dispatch(4);Fixture::mutateAt=6;Fixture::mutation=8;ret=Dispatch(5);Check(ret==0x96000006&&GetLastError()==806&&coreCallbackDepth==0&&status.savePending&&!evidenceSaved&&!Fixture::pollInsideResult,"real UP returns with pending save and rejects nested control polling");Check(Fixture::fileOpens==0&&Fixture::observerWrites==0&&BridgeFiles()==0&&!Fixture::writeInsideCallback,"UP callback and lease-finally perform zero file IO");SetLastError(777);Check(PollControl()&&GetLastError()==777&&evidenceSaved&&!status.savePending&&!status.saveFailed&&Fixture::fileOpens==1&&Fixture::observerWrites==1&&BridgeFiles()==1,"owner control poll after Core returns writes real evidence once");Check(PollControl()&&Fixture::fileOpens==1&&Fixture::observerWrites==1,"completed save polls are idempotent");Check(SetEnabled(false,nullptr,nullptr)&&status.drainCompleted&&Fixture::stops==1&&Fixture::fileOpens==1,"later destroy force-OFF is idempotent and preserves successful drain evidence");
 Reset();SaveDirectory();Begin();Prefix();RequestDisable();Dispatch(4);Fixture::observerDrained=false;Dispatch(5);Check(!PollControl()&&status.savePending&&!status.saveFailed&&Fixture::fileOpens==0&&Fixture::observerWrites==0,"undrained observer defers before creating any bridge file");Check(!PollControl()&&BridgeFiles()==0,"repeated undrained polls do not duplicate bridge evidence");Fixture::observerDrained=true;Fixture::observerWriteOkay=false;Check(!PollControl()&&status.savePending&&status.saveFailed&&Fixture::fileOpens==0,"observer write failure remains pending without bridge JSON");Fixture::observerWriteOkay=true;Check(PollControl()&&!status.savePending&&!status.saveFailed&&BridgeFiles()==1,"failed observer evidence can retry before one bridge write");
 Reset();SaveDirectory();Begin();Prefix();Fixture::throwAt=3;Check(DispatchCatch(4)&&coreCallbackDepth==0&&status.savePending&&Fixture::fileOpens==0&&Fixture::observerWrites==0,"native SEH unwinds hook guard without synchronous save");Check(PollControl()&&status.failed&&!status.drainCompleted&&BridgeFiles()==1&&!Fixture::writeInsideCallback,"failed SEH evidence writes later on control path");
 Reset();SaveDirectory();Begin();Prefix();Fixture::mutateAt=2;Fixture::mutation=5;Dispatch(4);Check(coreCallbackDepth==0&&status.savePending&&Fixture::fileOpens==0&&Fixture::observerWrites==0&&status.reason==23,"nested native UP failure never writes from nested or outer callback");Check(PollControl()&&BridgeFiles()==1,"nested callback failure saves after both callback guards exit");
 Reset();SaveDirectory();Begin();Prefix();Fixture::current=false;Dispatch(4);Check(coreCallbackDepth==0&&status.savePending&&Fixture::fileOpens==0&&Fixture::observerWrites==0,"PassAndFinish retains independent native callback save guard");Check(PollControl()&&BridgeFiles()==1,"unavailable dispatch failure saves on later control poll");
 Reset();SaveDirectory();Fixture::mutateAt=1;Fixture::mutation=8;SetLastError(777);ret=Hook(selfBytes.data(),fixtureMove.data());Check(ret==0x96000001&&GetLastError()==801&&!Fixture::pollInsideResult&&coreCallbackDepth==0&&Fixture::fileOpens==0&&Fixture::observerWrites==0,"unsupported native caller also guards nested control IO until original returns");
 // Asynchronous continuous-source failure cannot leave panel close waiting for a missing UP.
 Reset();SaveDirectory();Begin();RequestDisable();Fixture::sourceContinuous=Fixture::overridePhase=true;Fixture::sourcePhase=BrushLabInputTrace::Phase::Failed;Fixture::sourceError=123;Check(PollControl()&&status.failed&&status.reason==31&&!status.bound&&!enabled.load()&&!status.pendingStop&&!status.drainCompleted&&Fixture::nativeCalls==1,"async source failure resolves pending close as explicit failed stop without fake UP");Check(BridgeFiles()==1&&Fixture::stops==1&&!Fixture::writeInsideCallback,"async failure saves only on owner control path");
 Reset();Fixture::sourceContinuous=Fixture::overridePhase=true;Fixture::sourcePhase=BrushLabInputTrace::Phase::Preparing;Check(PollControl()&&enabled.load()&&!status.failed&&Fixture::stops==0,"asynchronous source preparing is a valid wait");
 for(auto phase:{BrushLabInputTrace::Phase::Idle,BrushLabInputTrace::Phase::Draining,BrushLabInputTrace::Phase::Saved}){Reset();Fixture::sourceContinuous=Fixture::overridePhase=true;Fixture::sourcePhase=phase;PollControl();Check(status.failed&&status.reason==31&&!enabled.load()&&!status.bound&&status.savePending&&!status.drainCompleted,"unexpected continuous source end closes unbound experiment explicitly");}
 // A stopped owner boundary invalidates old DOWN even when it was never bound.
 for(auto origin:{BrushLabInputTrace::BoundaryOrigin::Removed,BrushLabInputTrace::BoundaryOrigin::Dispatch,BrushLabInputTrace::BoundaryOrigin::SendMessage,BrushLabInputTrace::BoundaryOrigin::Source}){
  Reset();Append(WM_LBUTTONDOWN,400,400,2000);SetLastError(777);Check(BrushLabInputTrace::ObserveBoundary(mainWindow,origin==BrushLabInputTrace::BoundaryOrigin::Removed?WM_KEYDOWN:WM_COMMAND,0,0,origin),"observed owner boundary fences old unbound prefix");ret=Dispatch(0);Check(ret==0x96000001&&GetLastError()==801&&status.failed&&status.reason==32&&status.boundaryStopped&&status.boundaryOrigin==unsigned(origin)&&!status.bound&&status.strokes==0&&count==0,"old DOWN never binds under a newer owner epoch");Check(Fixture::ack==0&&readFloor==0&&Fixture::calls[0].sequence==0&&Fixture::leases==0&&Fixture::stops==1&&!status.drainCompleted,"fenced old event is original once with all source suffix retained");
 }
 // Reentrant synchronous boundaries stop new supplements but retain the actual current callback.
 for(UINT event:{UINT(WM_COMMAND),UINT(WM_CANCELMODE),UINT(WM_CAPTURECHANGED)}){
  Reset();Begin();Prefix();Fixture::injectedBoundary=event;Fixture::mutateAt=2;Fixture::mutation=9;ret=Dispatch(4);Check(status.reason==32&&status.boundaryMessage==event&&status.added==1&&status.failed&&!status.bound&&Fixture::nativeCalls==3,"native reentrant owner boundary stops additional missing points immediately");Check(ret==0x96000003&&GetLastError()==803&&Fixture::calls.back().sequence==0&&Fixture::ack==1&&readFloor==1&&Fixture::leases==Fixture::releases&&!Fixture::stoppedWithLease,"boundary preserves current native result without ACK past last proven prefix");Check(Fixture::fileOpens==0&&Fixture::observerWrites==0&&coreCallbackDepth==0&&nativeUpDepth==0,"boundary callback never writes evidence or leaks UP phase");
 }
 // Expected release is narrowly scoped to the real native UP and its held capture owner.
 Reset();Fixture::capture=mainWindow;Begin();Prefix();Dispatch(4);RequestDisable();Fixture::injectedBoundary=WM_CAPTURECHANGED;Fixture::mutateAt=6;Fixture::mutation=10;ret=Dispatch(5);Check(ret==0x96000006&&GetLastError()==806&&!Fixture::sourceFenced&&!status.failed&&status.expectedCaptureReleases==1&&status.upCompleted==1&&status.drainCompleted&&!enabled.load(),"normal real UP capture release completes pending drain without false boundary");Check(nativeUpDepth==0&&Fixture::ack==6&&Fixture::stops==1,"UP release exception expires and acknowledgement remains ordered");
 for(unsigned invalid=0;invalid<5;++invalid){Reset();Fixture::capture=mainWindow;if(invalid==1)Fixture::capture=nullptr;Begin();Prefix();if(invalid!=4)Dispatch(4);Fixture::injectedBoundary=WM_CAPTURECHANGED;Fixture::mutateAt=invalid==4?2:6;Fixture::mutation=invalid==3?9:10;if(invalid==0)Fixture::boundaryWindow=canvasWindow;if(invalid==2)Fixture::boundaryLparam=reinterpret_cast<LPARAM>(panelWindow);Dispatch(invalid==4?4:5);Check(status.failed&&status.reason==32&&status.expectedCaptureReleases==0&&!status.drainCompleted&&status.upCompleted==0&&nativeUpDepth==0,"wrong target old capture new capture still-held capture or MOVE phase cannot claim expected UP release");}
 Reset();Fixture::capture=mainWindow;Begin();Prefix();Dispatch(4);Fixture::throwAt=6;Check(DispatchCatch(5)&&nativeUpDepth==0&&status.reason==19,"native UP exception unwinds expected-release phase");BrushLabInputTrace::BoundaryInfo afterUp{};afterUp.window=mainWindow;afterUp.message=WM_CAPTURECHANGED;Fixture::capture=nullptr;Check(BoundaryPolicy(afterUp),"later capture message cannot reuse expired real UP exception");
 // No later mouse callback is required to close a fenced bound session.
 Reset();SaveDirectory();Begin();RequestDisable();BrushLabInputTrace::ObserveBoundary(mainWindow,WM_CANCELMODE,0,0,BrushLabInputTrace::BoundaryOrigin::SendMessage);Check(PollControl()&&status.reason==32&&!enabled.load()&&!status.pendingStop&&!status.drainCompleted&&Fixture::nativeCalls==1&&BridgeFiles()==1,"owner timer closes canceled pending drain without a fake UP");
 Reset();SaveDirectory();Append(WM_LBUTTONDOWN,400,400,2000);Fixture::sourceFenced=true;Fixture::active=false;Dispatch(0);Check(status.reason==32&&status.boundaryStopped&&status.boundaryOrigin==0&&!enabled.load(),"in-progress source fence stops admission without waiting for cause publication");Check(!PollControl()&&status.savePending&&Fixture::fileOpens==0&&Fixture::observerWrites==0,"in-progress cause publication defers evidence without a blocking native wait");Fixture::boundary.origin=BrushLabInputTrace::BoundaryOrigin::Source;Fixture::boundary.cause=BrushLabInputTrace::BoundaryCause::SourceForegroundLost;Fixture::boundary.message=123;Check(PollControl()&&status.boundaryOrigin==unsigned(BrushLabInputTrace::BoundaryOrigin::Source)&&status.boundaryCause==unsigned(BrushLabInputTrace::BoundaryCause::SourceForegroundLost)&&status.boundaryMessage==123&&!status.pendingStop&&status.reason==32,"later owner poll refreshes published fence metadata while preserving stopped failure");
 // A source boundary, wheel, or other unsupported mouse event is never skipped while unbound.
 for(unsigned source=0;source<3;++source){Reset();Append(WM_MOUSEMOVE,400,400,1999);if(source==0)Fixture::journal[0].source=BrushLabInput::Source::Boundary;else Fixture::journal[0].message=source==1?WM_MOUSEWHEEL:WM_RBUTTONDOWN;Append(WM_LBUTTONDOWN,400,400,2000);ret=Dispatch(1);Check(status.reason==33&&status.failed&&status.strokes==0&&Fixture::ack==0&&Fixture::calls.size()==1&&Fixture::calls[0].sequence==0&&ret==0x96000001&&GetLastError()==801,"unbound unsupported source edge prevents stale DOWN association");}
 // The exact helper used by Runtime forwards once with intact arguments/error/SEH.
 for(auto origin:{BrushLabInputTrace::BoundaryOrigin::SendMessage,BrushLabInputTrace::BoundaryOrigin::SendMessageTimeout,BrushLabInputTrace::BoundaryOrigin::SendNotifyMessage,BrushLabInputTrace::BoundaryOrigin::CallWindowProc,BrushLabInputTrace::BoundaryOrigin::DefWindowProc,BrushLabInputTrace::BoundaryOrigin::LifecycleApi}){
  Reset();boundaryNativeCalls=0;boundaryNativeThrow=false;SetLastError(777);const auto result=BrushLabNativeBoundary::WithBoundary(mainWindow,WM_COMMAND,WPARAM(55),LPARAM(66),origin,BoundaryNative,mainWindow,UINT(WM_COMMAND),WPARAM(55),LPARAM(66));Check(result==LRESULT(0x98001234)&&GetLastError()==899&&boundaryNativeCalls==1&&boundaryNativeEntry==777,"API boundary helper retains original result and entry/outgoing errors");Check(Fixture::boundaryObservations==1&&Fixture::boundary.origin==origin&&boundaryNativeWindow==mainWindow&&boundaryNativeMessage==WM_COMMAND&&boundaryNativeWp==55&&boundaryNativeLp==66,"API helper records truthful origin and forwards exact native arguments");
 }
 Reset();boundaryNativeCalls=0;boundaryNativeThrow=true;SetLastError(777);Check(BoundaryCatch()&&GetLastError()==899&&boundaryNativeCalls==1&&boundaryNativeEntry==777,"API boundary helper propagates native SEH without retry or fake return");boundaryNativeThrow=false;
 for(unsigned nested=0;nested<2;++nested){Reset();Append(WM_LBUTTONDOWN,400,400,2000);apiScopeRaw=RawFor(Fixture::journal[0]);apiScopeEntered=apiScopeExited=0;apiScopeFencedBefore=false;apiScopeReenter=nested!=0;boundaryNativeCalls=0;SetLastError(777);const auto result=BrushLabNativeBoundary::WithBoundaryScope<ApiScope>(mainWindow,WM_COMMAND,WPARAM(55),LPARAM(66),BrushLabInputTrace::BoundaryOrigin::SendMessage,BoundaryNative,mainWindow,UINT(WM_COMMAND),WPARAM(55),LPARAM(66));Check(result==LRESULT(0x98001234)&&GetLastError()==899&&boundaryNativeCalls==1&&boundaryNativeEntry==777&&apiScopeEntryError==777,"scoped API helper restores entry before old scope and native outgoing error after scope destructor");Check(apiScopeEntered==1&&apiScopeExited==1&&apiScopeFencedBefore,"owner boundary fences before the original queue or pace scope can reenter");if(nested)Check(status.failed&&status.reason==32&&Fixture::nativeCalls==1&&Fixture::calls[0].sequence==0&&Fixture::ack==0,"old scope reentry cannot bind a stale DOWN before original boundary API");}
 Reset();apiScopeReenter=false;apiScopeEntered=apiScopeExited=0;boundaryNativeCalls=0;boundaryNativeThrow=true;SetLastError(777);Check(ScopedBoundaryCatch()&&GetLastError()==899&&boundaryNativeCalls==1&&boundaryNativeEntry==777&&apiScopeEntered==1&&apiScopeFencedBefore,"scoped API helper preserves native structured exception and error");boundaryNativeThrow=false;
 // Both actual R98 failures: real raw MOVE bytes with recorded source/native
 // timing. The DOWN profile uses the earlier real packet and observed fields.
 SetWindowPos(mainWindow,nullptr,0,0,2560,1400,SWP_NOZORDER|SWP_NOACTIVATE);SetWindowPos(canvasWindow,nullptr,268,93,1982,1288,SWP_NOZORDER|SWP_NOACTIVATE);
 auto setupActual=[&](const ActualUnmatched& a){Reset();const auto& v=a.values;Append(WM_LBUTTONDOWN,int(v[2]),int(v[3]),v[0]);auto d=RawFor(Fixture::journal[0]);Csp515MouseRaw::Write(d,0x48,uint64_t(v[1]));Dispatch(0,&d);Append(WM_MOUSEMOVE,int(v[5]),int(v[6]),v[4]);};
 for(const auto& a:actual){setupActual(a);const auto before=a.raw;const auto floor=readFloor,next=binding.next;ret=NativeOnlyDispatch(a.raw,a.values[7]);Check(ret==0x96000002&&GetLastError()==802&&!status.failed&&status.bound&&status.nativeOnlyAttempted==1&&status.nativeOnlyCompleted==1,"actual unmatched initial native MOVE returns original once without aborting source");Check(readFloor==floor&&binding.next==next&&Fixture::ack==floor&&count==1&&status.completed==1&&status.matched==1&&Fixture::calls.back().sequence==0&&Fixture::scopeBegin==1,"native-only call cannot ACK advance or impersonate a real input sequence");Check(nativeOnlyRecords[0].originalRaw==before&&nativeOnlyRecords[0].forwardedRaw==Fixture::calls.back().raw&&a.raw==before&&Csp515MouseRaw::Read<uint64_t>(Fixture::calls.back().raw,0x48)==a.values[1],"caller raw stays untouched and extra forwards last accepted native timestamp");auto expected=a.raw;Csp515MouseRaw::Write(expected,0x48,uint64_t(a.values[1]));Check(Fixture::calls.back().raw==expected,"every extra byte other than native timestamp preserved including padding");const auto& evidence=nativeOnlyRecords[0];Check(evidence.floorBefore==floor&&evidence.floorAfter==floor&&evidence.next==next&&evidence.nextAfter==next&&evidence.originalTime==Csp515MouseRaw::Read<uint32_t>(a.raw,0x48)&&evidence.usedTime==a.values[1],"independent extra evidence records unchanged actual queue cursors and original/used clock");Append(WM_MOUSEMOVE,int(a.values[5])+5,int(a.values[6])+5,a.values[4]+1);Append(WM_LBUTTONUP,int(a.values[5])+5,int(a.values[6])+5,a.values[4]+2);Dispatch(2);Dispatch(3);Check(!status.failed&&status.upCompleted==1&&status.added==1&&status.completed==4&&count==4&&Fixture::calls.size()==5&&readFloor==4,"real pending points remain once/in order before native UP");const uint64_t sequence[]={1,0,2,3,4};for(size_t i=0;i<5;++i)Check(Fixture::calls[i].sequence==sequence[i],"extra has no source ID while every real sample keeps its exact order");for(size_t i=1;i<5;++i)Check(Csp515MouseRaw::Read<uint64_t>(Fixture::calls[i].raw,0x48)>=Csp515MouseRaw::Read<uint64_t>(Fixture::calls[i-1].raw,0x48),"native clock never goes backward across extra and later real inputs");Check(Csp515MouseRaw::Read<uint64_t>(Fixture::calls[2].raw,0x48)==uint64_t(a.values[1])+uint32_t(a.values[4]-a.values[0]),"real pending source timing anchor is unchanged, including equal-ms actual counterexample");CheckEntryErrors();}
 const auto& a=actual[1];
 for(unsigned bad=0;bad<13;++bad){setupActual(a);auto candidate=a.raw;switch(bad){case 0:++Fixture::journal[1].sourceTime;Append(WM_MOUSEMOVE,int(a.values[5])+5,int(a.values[6])+5,a.values[7]);break;case 1:++Fixture::journal[1].sequence;break;case 2:++Fixture::journal[1].context;break;case 3:Fixture::journal[1].observedQpc=Fixture::dispatchQpc+1;break;case 4:Fixture::journal[1].source=BrushLabInput::Source::Boundary;break;case 5:Fixture::journal[1].message=WM_LBUTTONUP;break;case 6:Fixture::journal[1].keyStates=BrushLabInput::MouseControl;break;case 7:Fixture::journal[1].x=0;break;case 8:Fixture::journal[1].extraInfo=123;break;case 9:Csp515MouseRaw::Write(candidate,0x48,uint64_t(a.values[1])-1);break;case 10:Csp515MouseRaw::Write(candidate,0x48,uint64_t(a.values[1])+45001);break;case 11:Csp515MouseRaw::Write(candidate,0x40,0.5);break;case 12:Csp515MouseRaw::Write(candidate,0x50,uint32_t(1));break;}ret=NativeOnlyDispatch(candidate,a.values[7]);Check(status.failed&&status.nativeOnlyAttempted==0&&Fixture::nativeCalls==2&&Fixture::ack==1&&count==1&&ret==0x96000002&&GetLastError()==802,"unsupported first pending/profile/clock cannot use native-only exception or skip to a later point");}
 setupActual(a);NativeOnlyDispatch(a.raw,a.values[7]);NativeOnlyDispatch(a.raw,a.values[7]);Check(status.failed&&status.nativeOnlyAttempted==1&&Fixture::ack==1,"only one native-only event is admitted before the first real MOVE");
 setupActual(a);Dispatch(1);Append(WM_MOUSEMOVE,int(a.values[5])+5,int(a.values[6])+5,a.values[4]+1);NativeOnlyDispatch(a.raw,a.values[7]);Check(status.failed&&status.nativeOnlyAttempted==0&&Fixture::ack==2,"native-only exception cannot reopen after a genuine source MOVE");
 setupActual(a);Fixture::journal[1].x=int(a.values[2]);Fixture::journal[1].y=int(a.values[3]);Dispatch(1);Check(!status.failed&&status.nativeOnlyAttempted==0&&Fixture::ack==2&&status.matched==2,"genuine same-position same-time source MOVE follows exact matching and ACK");
 for(unsigned mutation:{1u,3u,5u,9u}){setupActual(a);Fixture::mutateAt=2;Fixture::mutation=mutation;NativeOnlyDispatch(a.raw,a.values[7]);Check(status.failed&&!status.bound&&Fixture::ack==1&&count==1&&status.upCompleted==0&&Fixture::leases==Fixture::releases,"epoch Stop reentry or fence during extra cannot claim or advance source");Check(Fixture::fileOpens==0&&Fixture::observerWrites==0,"extra failure performs no evidence IO inside native callback");}
 setupActual(a);Fixture::throwAt=2;Check(NativeOnlyCatch(a.raw,a.values[7])&&GetLastError()==999&&status.reason==19&&status.nativeOnlyCompleted==0&&Fixture::ack==1&&Fixture::leases==Fixture::releases,"extra native SEH propagates with no source acknowledgement or successful completion");
 setupActual(a);nativeOnlyCount=NativeOnlyCapacity;NativeOnlyDispatch(a.raw,a.values[7]);Check(!status.failed&&status.nativeOnlyDrops==1&&status.nativeOnlyCompleted==1&&Fixture::ack==1,"full extra diagnostic storage does not interrupt valid native execution");
 setupActual(a);Fixture::escapeState=SHORT(0x8000);ret=NativeOnlyDispatch(a.raw,a.values[7]);
 Check(status.earlyEscapeObserved&&status.nativeOnlyAttempted==0&&status.passedAfterEscape==1&&Fixture::ack==1,"held Escape cuts off R99 native-only retiming before admission");
 Check(Fixture::calls.back().raw==a.raw&&Fixture::calls.back().sequence==0&&ret==0x96000002&&GetLastError()==802,"native-only candidate passes as original unassociated raw packet with actual clock and ABI");
 SetWindowPos(mainWindow,nullptr,100,80,1400,1000,SWP_NOZORDER|SWP_NOACTIVATE);SetWindowPos(canvasWindow,nullptr,100,100,1000,800,SWP_NOZORDER|SWP_NOACTIVATE);
 // A key pressed while native is busy can first be observed only after its
 // caller returns. The just-completed source packet is acknowledged once.
 Reset();Begin();Prefix();Fixture::mutateAt=2;Fixture::mutation=11;
 ret=Dispatch(4);
 Check(status.earlyEscapeWaiting&&status.earlyEscapeObserved&&status.earlyEscapeQpc&&status.earlyEscapeFloor==2&&status.earlyEscapeNext==2,"held during a supplemental callback is observed after that source ACK");
 Check(count==2&&status.added==1&&status.completed==2&&Fixture::ack==2&&Fixture::journalBegin==2&&Fixture::calls.size()==3,"native in-flight move completes once; subsequent additions cease");
 Check(Fixture::calls.back().sequence==0&&ret==0x96000003&&GetLastError()==803&&status.passedAfterEscape==1&&status.returnedAfterEscape==1,"current actual host callback returns exactly once without a source sequence");
 Check(Fixture::active&&Fixture::stops==0&&!status.failed&&!status.boundaryStopped&&status.ownerBoundaryQpc==0,"physical key observation keeps capture active pending an independent owner boundary");
 Fixture::escapeState=0;Dispatch(5);Append(WM_LBUTTONDOWN,400,400,2400);Dispatch(6);
 Check(count==2&&Fixture::ack==2&&status.passedAfterEscape==3&&status.returnedAfterEscape==3&&status.strokes==1&&status.upCompleted==0&&!status.drainCompleted,"later actual UP and DOWN pass once while the suffix remains unacknowledged even after release");
 Fixture::dispatchQpc=static_cast<int64_t>(Now());BrushLabInputTrace::ObserveBoundary(mainWindow,WM_KEYDOWN,VK_ESCAPE,0,BrushLabInputTrace::BoundaryOrigin::Removed);PollControl();
 Check(status.reason==32&&status.earlyEscapeExitReason==32&&!status.earlyEscapeWaiting&&status.ownerBoundaryQpc>=status.earlyEscapeQpc&&!enabled.load()&&Fixture::stops==1,"a later actual owner key fence ends capture with its own QPC and cause");
 Check(!status.earlyEscapeTimedOut&&!status.drainCompleted&&Fixture::journalBegin==2&&Fixture::leases==Fixture::releases&&!Fixture::stoppedWithLease&&!Fixture::wrongKey,"no synthetic completion or ACK on fence teardown");
 CheckEntryErrors();
 // Observe the final gap after the last supplemental call and its ACK, before
 // assigning a source sequence or translating the timestamp of the real UP.
 Reset();Begin();Append(WM_MOUSEMOVE,420,420,2001);Append(WM_LBUTTONUP,420,420,2002);
 Fixture::mutateAt=2;Fixture::mutation=11;ret=Dispatch(2);
 Check(status.earlyEscapeWaiting&&status.added==1&&Fixture::ack==2&&Fixture::calls.back().sequence==0&&status.upCompleted==0&&ret==0x96000003,"last supplement acknowledges before genuine UP passes without source association");
 // Escape held before the genuine DOWN is stale. A later high bit must follow
 // a release actually observed on this same active canvas.
 Reset();Fixture::escapeState=SHORT(0x8001);Begin();Prefix();Dispatch(4);
 Check(!status.earlyEscapeObserved&&!binding.escapeArmed&&status.added==3,"Escape already down at stroke start cannot latch while continuously held");
 Append(WM_MOUSEMOVE,500,500,2005);Fixture::journal[5].message=WM_MOUSEMOVE;Fixture::escapeState=1;Dispatch(6);
 Check(binding.escapeArmed&&!status.earlyEscapeObserved,"observing released high bit arms the current stroke; low bit alone is ignored");
 Append(WM_MOUSEMOVE,510,510,2006);Append(WM_MOUSEMOVE,520,520,2007);Fixture::escapeState=SHORT(0x8000);Dispatch(8);
 Check(status.earlyEscapeWaiting&&Fixture::ack==7&&status.passedAfterEscape==1,"new held state after observed release cuts off the next supplemental MOVE");
 Reset();Begin();Prefix();Fixture::mutateAt=2;Fixture::mutation=12;Dispatch(4);Dispatch(5);
 Check(!status.earlyEscapeObserved&&!status.failed&&status.upCompleted==1&&Fixture::ack==6,"tap released between samples takes existing R99 path despite low bit set");
 Reset();Begin();Prefix();Fixture::foreground=panelWindow;Fixture::escapeState=SHORT(0x8000);const auto queried=Fixture::escapeQueries;Dispatch(4);
 Check(Fixture::escapeQueries==queried&&!status.earlyEscapeObserved,"owned foreground panel never polls Escape on behalf of a canvas");
 // A wait remains bounded even when the host never removes a keyboard event.
 for(unsigned exit=0;exit<5;++exit){
  Reset();SaveDirectory();Begin();Prefix();Fixture::escapeState=SHORT(0x8000);Dispatch(4);const auto before=Fixture::nativeCalls;
  Check(status.earlyEscapeWaiting&&Fixture::ack==1&&status.added==0,"latch precedes any unstarted generated addition");
  if(exit<=1){Fixture::clockAdvance=ticksPerSecond+1;if(exit==0)PollControl();else Dispatch(5);}
  else if(exit==2)RequestDisable();else if(exit==3){Fixture::foreground=panelWindow;PollControl();}else SetEnabled(false,nullptr,nullptr);
  const unsigned expected=exit<=1?35:(exit==3?37:36);
  Check(status.reason==expected&&status.earlyEscapeExitReason==expected&&!status.earlyEscapeWaiting&&status.earlyEscapeTimedOut==(exit<=1),"timeout by timer/callback, OFF and foreground loss remain distinguishable");
  Check(!enabled.load()&&!status.bound&&!status.drainCompleted&&status.ownerBoundaryQpc==0&&!status.boundaryStopped&&status.upCompleted==0&&Fixture::ack==1&&Fixture::stops==1,"waiting session stops without manufacturing keyboard evidence, source ACK, or UP");
  Check(Fixture::nativeCalls==before+(exit==1?1:0)&&Fixture::leases==Fixture::releases&&!Fixture::stoppedWithLease&&!Fixture::writeInsideCallback,"bounded exit preserves native-call count and borrower lifetime");
 }
 Reset();Begin();Prefix();Fixture::escapeState=SHORT(0x8000);Fixture::mutateAt=2;Fixture::mutation=5;ret=Dispatch(4);
 Check(status.passedAfterEscape==2&&status.returnedAfterEscape==2&&Fixture::calls.size()==3&&Fixture::ack==1&&ret==0x96000003&&GetLastError()==803,"reentrant real mouse while waiting passes once per callback without source associations");
 Reset();Begin();Prefix();Fixture::escapeState=SHORT(0x8000);Fixture::throwAt=2;
 Check(DispatchCatch(4)&&GetLastError()==999&&status.passedAfterEscape==1&&status.returnedAfterEscape==0&&status.earlyEscapeExitReason==19&&status.reason==19&&Fixture::ack==1&&!status.upCompleted&&!enabled.load(),"passthrough native SEH remains native with no false success or leaked wait");
 // Repeated enabling and failed save/admission must preserve collected evidence.
 for(unsigned variant=0;variant<3;++variant){
     using namespace BrushLabInput;
     Reset();Append(WM_LBUTTONDOWN,400,400,2000);Prefix();Append(WM_LBUTTONDOWN,50,50,2006);
     for(auto& p:Fixture::journal)p.context=1;
     auto& down=Fixture::journal.front();down.fields|=MouseHitScope;down.mouseHitScope=unsigned(MouseScope::Canvas);
     down.targetWindow=UINT_PTR(variant==1?mainWindow:canvasWindow);
     auto& click=Fixture::journal.back();click.fields|=MouseHitScope;click.mouseHitScope=unsigned(MouseScope::NonCanvas);
     click.targetWindow=UINT_PTR(mainWindow);
     if(variant==2)Fixture::journal[3].keyStates=MouseAlt;
     Fixture::outsideClick=click;Dispatch(0);
     Check(status.reason==38 && Fixture::ack==0 && status.upCompleted==0 && Fixture::calls.size()==1,
           "outside click correlation leaves the input and native paths untouched");
     Check(variant==0 ? status.uiStrokeSession==Fixture::session && status.uiStrokeCanvas==UINT_PTR(canvasWindow) &&
                         status.uiStrokeDown==1 && status.uiStrokeUp==6 : !status.uiStrokeUp,
           "only the unbroken source stroke on the actually bound canvas is attached to its outside click");
 }
 Reset();Append(WM_LBUTTONDOWN,400,400,2000);Prefix();Append(WM_LBUTTONDOWN,50,50,2006);
 Fixture::outsideClick=Fixture::journal.back();Fixture::outsideClick.targetWindow=UINT_PTR(mainWindow);
 ret=Dispatch(0);Check(status.reason==38&&status.strokes==0&&status.contextStopFloor==0&&Fixture::ack==0&&Fixture::calls.size()==1&&Fixture::calls[0].sequence==0&&ret==0x96000001&&GetLastError()==801,"late native DOWN after an observed UI action forwards original and preserves entire older input");
 for(unsigned change:{13u,14u,15u}){
     Reset();Begin();Prefix();Fixture::mutateAt=2;Fixture::mutation=change;
     ret=Dispatch(4);
     Check(status.failed&&status.reason==(change==13?38u:39u)&&!status.bound&&!status.drainCompleted,"confirmed UI click or unavailable canvas stops further association");
     Check(status.added==1&&status.completed==2&&Fixture::ack==2&&readFloor==2&&status.contextStopFloor==2,"in-flight supplemental return acknowledged once before interaction cut");
     Check(Fixture::journalBegin==2&&Fixture::published==(change==13?7u:6u)&&Fixture::journal[5].message==WM_LBUTTONUP&&status.upCompleted==0,"source tail including actual UP remains intact");
     Check(Fixture::calls.size()==3&&Fixture::calls.back().sequence==0&&ret==0x96000003&&GetLastError()==803,"original current event is passed once with unchanged ABI");
     Check(Fixture::leases==Fixture::releases&&!Fixture::stoppedWithLease,"interaction closes after held lease ends");
     if(change==13)Check(status.uiClickSequence==7&&status.uiClickWindow==UINT_PTR(mainWindow)&&status.uiClickQpc==70,"capture-time UI evidence beyond original read snapshot");
 }
 Reset();Begin();const auto keptCount=count;const auto keptNext=binding.next;const auto keptSession=lastSession;SetLastError(777);Check(SetEnabled(true,panelWindow,L"ignored replacement"),"repeated ON succeeds without reinitialization");Check(GetLastError()==777&&count==keptCount&&binding.next==keptNext&&lastSession==keptSession&&status.bound&&status.strokes==1&&Fixture::observerEnables==1&&output[0]==0,"repeated ON preserves counters binding folder and observer admission");
 Check(!SetEnabled(false,nullptr,nullptr),"OFF reports evidence save failure");Check(!enabled.load()&&!evidenceSaved&&count==keptCount&&status.failed&&status.reason==20,"save failure preserves unsaved records while experiment is disabled");SetLastError(777);Check(!SetEnabled(true,panelWindow,L"replacement"),"new ON refuses unsaved previous evidence");Check(GetLastError()==777&&!enabled.load()&&count==keptCount&&status.failed&&Fixture::observerEnables==1&&output[0]==0,"failed new ON cannot clear old records or bypass evidence save");
 evidenceSaved=true;Fixture::observerEnable=false;Check(!SetEnabled(true,panelWindow,L"replacement"),"observer refusal rejects enabling");Check(!enabled.load()&&evidenceSaved&&count==keptCount&&status.failed&&status.reason==20&&Fixture::observerEnables==2&&output[0]==0,"observer refusal preserves prior evidence state and counters");

 // Phase 4 persistent-mode regression checks:
 // 1) Long 200-point catchup burst with KeepAliveWindowQueue, progressive guide ACK, and VRAM flush on UP.
 // 2) Case 4: Immediate 2nd stroke DOWN while 1st stroke is still bound soft-aborts 1st & binds 2nd cleanly.
 // 3) Interruptions (Ctrl+Z / WM_COMMAND / Esc) invoke flush callback + ObserveGuideAbort without disabling persistent mode.
 {
  static unsigned p4FlushCalls=0;
  p4FlushCalls=0;
  Fixture::observerEnable=true;
  Reset(true);
  SetStrokeFlushCallback([]()noexcept{++p4FlushCalls;});
  BrushLabInputTrace::guideProgressCalls=0;
  BrushLabInputTrace::guideReleaseCalls=0;
  BrushLabInputTrace::guideAbortCalls=0;
  BrushLabInputTrace::lastGuideDownQpc=0;
  BrushLabInputTrace::lastGuideCommittedQpc=0;

  // 200-point burst (DOWN + 198 MOVEs + UP)
  Append(WM_LBUTTONDOWN,400,400,5000);
  for(int i=1;i<=198;++i) Append(WM_MOUSEMOVE,400+(i%80),400+(i/3),5000+DWORD(i)*2);
  Append(WM_LBUTTONUP,450,470,5400);
  Dispatch(0);
  Check(status.bound&&status.strokes==1&&BrushLabInputTrace::guideProgressCalls==1,"P4 burst DOWN bound & published guide progress");
  Dispatch(199);
  Check(!status.bound&&!status.failed&&status.softAborts==0&&
        status.coalescedMicroMoves>0&&status.added+status.coalescedMicroMoves==198&&
        status.completed+status.coalescedMicroMoves==200&&status.upCompleted==1,
        "P4 200-point busy catchup burst accounts for all 200 points (dispatched + coalesced micro-moves) with 0 soft aborts");
  const uint64_t p4AddedAfterBurst=status.added;
  Check(BrushLabInputTrace::guideProgressCalls==200&&BrushLabInputTrace::guideReleaseCalls==1&&
        BrushLabInputTrace::lastGuideCommittedQpc==Fixture::journal[199].observedQpc,
        "P4 progressive guide ACK published for every point through UP");
  Check(p4FlushCalls==1,"P4 VRAM flush callback invoked on UP completion");

  // Case 4: Immediate 2nd stroke DOWN while 1st stroke is still bound (stale bound recovery)
  p4FlushCalls=0;
  BrushLabInputTrace::guideAbortCalls=0;
  const size_t s1Down=Fixture::journal.size();
  Append(WM_LBUTTONDOWN,410,410,6000);
  Append(WM_MOUSEMOVE,420,420,6010);
  Append(WM_LBUTTONUP,430,430,6020);
  const size_t s2Down=Fixture::journal.size();
  Append(WM_LBUTTONDOWN,440,440,6050);
  Append(WM_MOUSEMOVE,450,450,6060);
  Append(WM_LBUTTONUP,460,460,6070);
  Dispatch(s1Down);
  Check(status.bound,"P4 Case 4 stroke 1 bound");
  Dispatch(s2Down); // 2nd stroke DOWN arrives while stroke 1 is still bound!
  Check(status.bound&&!status.failed&&status.softAborts==1&&status.lastSoftAbortReason==5&&p4FlushCalls==1&&BrushLabInputTrace::guideAbortCalls==1,
        "P4 Case 4 stale bound stroke soft-aborted (reason 5, flushed, guide aborted) and 2nd stroke bound");
  Dispatch(s2Down+2);
  Check(!status.bound&&!status.failed&&status.upCompleted==2&&status.added==p4AddedAfterBurst+1&&p4FlushCalls==2,
        "P4 Case 4 2nd stroke completes cleanly through UP with catchup");

  // Case 1/5/7 boundaries in persistent mode: WM_COMMAND (Ctrl+Z/Ctrl+S) triggers flush + guide abort while keeping persistent mode enabled!
  p4FlushCalls=0;
  BrushLabInputTrace::guideAbortCalls=0;
  const size_t s3Down=Fixture::journal.size();
  Append(WM_LBUTTONDOWN,415,415,7000);
  Append(WM_MOUSEMOVE,425,425,7010);
  Append(WM_MOUSEMOVE,435,435,7020);
  Dispatch(s3Down);
  Check(status.bound,"P4 Case 1 stroke 3 bound");
  BrushLabInputTrace::ObserveBoundary(mainWindow,WM_COMMAND,0,0,BrushLabInputTrace::BoundaryOrigin::Dispatch);
  Check(!status.bound&&enabled.load()&&!status.failed&&status.lastSoftAbortReason==32&&p4FlushCalls==1&&BrushLabInputTrace::guideAbortCalls==1,
        "P4 WM_COMMAND boundary soft-aborts, flushes VRAM, aborts guide, keeps persistent mode active");

  // Stylus boundary tolerance: when unbound and a TabletPC/Wintab pen stroke is active,
  // benign WM_CAPTURECHANGED must NOT call ObserveGuideAbort, while real WM_CANCELMODE still aborts.
  BrushLabInputTrace::guideAbortCalls=0;
  BrushLabInputTrace::activePenStroke=true;
  BrushLabInputTrace::ObserveBoundary(canvasWindow,WM_CAPTURECHANGED,0,0,BrushLabInputTrace::BoundaryOrigin::SendMessage);
  Check(BrushLabInputTrace::guideAbortCalls==0&&enabled.load()&&!status.failed,
        "P4 active pen stroke tolerates benign WM_CAPTURECHANGED without aborting pen guide");
  BrushLabInputTrace::ObserveBoundary(canvasWindow,WM_CANCELMODE,0,0,BrushLabInputTrace::BoundaryOrigin::Dispatch);
  Check(BrushLabInputTrace::guideAbortCalls==1&&enabled.load()&&!status.failed,
        "P4 active pen stroke still aborts on real WM_CANCELMODE");
  // Synthesized Wintab mouse WM_LBUTTONDOWN while stylusMouseSuppressed bypasses MouseBridge cleanly.
  BrushLabInputTrace::guideAbortCalls=0;
  const size_t wtDown=Fixture::journal.size();
  Append(WM_LBUTTONDOWN,418,418,7500);
  Dispatch(wtDown);
  Check(!status.bound&&BrushLabInputTrace::guideAbortCalls==0&&!status.failed,
        "P4 synthesized Wintab mouse DOWN bypasses MouseBridge without binding or aborting pen guide");
  BrushLabInputTrace::activePenStroke=false;
  BrushLabInputTrace::stylusMouseSuppressed=false;

  // Case 6: Esc held during catchup in persistent mode
  p4FlushCalls=0;
  BrushLabInputTrace::guideAbortCalls=0;
  const size_t s4Down=Fixture::journal.size();
  Append(WM_LBUTTONDOWN,415,415,8000);
  Append(WM_MOUSEMOVE,425,425,8010);
  Append(WM_MOUSEMOVE,435,435,8020);
  Dispatch(s4Down);
  Check(status.bound,"P4 Case 6 stroke 4 bound");
  Fixture::escapeState=SHORT(0x8000);
  Dispatch(s4Down+2);
  Fixture::escapeState=0;
  Check(!status.bound&&enabled.load()&&!status.failed&&status.lastSoftAbortReason==35&&p4FlushCalls==1&&BrushLabInputTrace::guideAbortCalls==1,
        "P4 Esc cancel in persistent mode soft-aborts (reason 35), flushes VRAM, aborts guide, keeps persistent mode active");

  // Regression A (Session 3 seq 25053->25054->25812): Orphan DOWN + Source::Boundary (no UP)
  // must NOT freeze readFloor; subsequent canvas stroke must bind, catch up, and advance readFloor!
  {
   const uint64_t upsBefore=status.upCompleted, addedBefore=status.added;
   Append(WM_LBUTTONDOWN,100,100,9000); // orphan outside click without UP
   {
    BrushLabInput::Packet bnd{};
    bnd.sequence=Fixture::journal.size()+1;bnd.session=Fixture::session;
    bnd.source=BrushLabInput::Source::Boundary;bnd.message=uint32_t(BrushLabInput::Boundary::ForegroundLost);
    bnd.observedQpc=bnd.sequence*10;
    Fixture::journal.push_back(bnd);Fixture::published=Fixture::journal.size();
   }
   const size_t nextDown=Fixture::journal.size();
   Append(WM_LBUTTONDOWN,410,410,9100);
   for(int i=1;i<=10;++i) Append(WM_MOUSEMOVE,410+i*3,410+i*2,9100+DWORD(i)*2);
   Append(WM_LBUTTONUP,440,430,9125);
   Dispatch(nextDown);
   Check(status.bound&&!status.failed,"RegA: canvas DOWN after orphan DOWN+Boundary binds cleanly");
   Dispatch(nextDown+11);
   Check(!status.bound&&!status.failed&&status.upCompleted==upsBefore+1&&status.added==addedBefore+10&&readFloor==Fixture::published,
         "RegA: stroke after orphan DOWN+Boundary drains all 10 moves and advances readFloor");
  }

  // Regression B: Orphan knownNonCanvas DOWN followed directly by canvas DOWN (no UP, no Boundary)
  {
   const uint64_t upsBefore=status.upCompleted, addedBefore=status.added;
   Append(WM_LBUTTONDOWN,50,50,9500);
   Fixture::journal.back().fields|=BrushLabInput::MouseHitScope;
   Fixture::journal.back().mouseHitScope=uint32_t(BrushLabInput::MouseScope::NonCanvas);
   Append(WM_MOUSEMOVE,55,55,9505);
   const size_t nextDown=Fixture::journal.size();
   Append(WM_LBUTTONDOWN,420,420,9600);
   for(int i=1;i<=5;++i) Append(WM_MOUSEMOVE,420+i*4,420+i*2,9600+DWORD(i)*2);
   Append(WM_LBUTTONUP,440,430,9615);
   Dispatch(nextDown);
   Check(status.bound&&!status.failed,"RegB: canvas DOWN after orphan knownNonCanvas DOWN binds cleanly");
   Dispatch(nextDown+6);
   Check(!status.bound&&!status.failed&&status.upCompleted==upsBefore+1&&status.added==addedBefore+5&&readFloor==Fixture::published,
         "RegB: stroke after orphan knownNonCanvas DOWN completes and advances readFloor");
  }

  // Regression C (Session 3 S11): Initial stationary duplicate WM_MOUSEMOVE right after DOWN
  // before any physical move enters the journal must NOT trigger SoftAbortStroke(4)!
  {
   const uint64_t saBefore=status.softAborts, upsBefore=status.upCompleted, addedBefore=status.added;
   const size_t sDown=Fixture::journal.size();
   Append(WM_LBUTTONDOWN,430,430,10000);
   Dispatch(sDown);
   Check(status.bound,"RegC: DOWN bound");
   // Inject stationary duplicate WM_MOUSEMOVE at (430, 430, 10000) while binding.next == read.published
   {
    BrushLabInput::Packet dup=Point(WM_MOUSEMOVE,430,430,10000);
    POINT q{dup.x,dup.y};Check(ScreenToClient(mainWindow,&q)!=0,"RegC client");
    Fixture::message={};Fixture::message.hwnd=mainWindow;Fixture::message.message=WM_MOUSEMOVE;
    Fixture::message.time=10000;Fixture::message.wParam=MK_LBUTTON;Fixture::message.lParam=MAKELPARAM(q.x,q.y);
    Fixture::message.pt={dup.x,dup.y};
    auto r=RawFor(dup);
    Core(selfBytes.data(),r.data());
   }
   Check(status.bound&&!status.failed&&status.softAborts==saBefore,
         "RegC: stationary duplicate WM_MOUSEMOVE right after DOWN does not soft-abort stroke");
   for(int i=1;i<=5;++i) Append(WM_MOUSEMOVE,430+i*5,430+i*3,10000+DWORD(i)*4);
   Append(WM_LBUTTONUP,455,445,10025);
   Dispatch(sDown+6);
   Check(!status.bound&&!status.failed&&status.softAborts==saBefore&&status.upCompleted==upsBefore+1&&status.added==addedBefore+5,
         "RegC: subsequent moves + UP drain all 5 moves cleanly with 0 soft aborts");
  }

  // Regression D: Tick-boundary MSG.time drift (+16ms) on bound WM_LBUTTONUP still drains all moves via FindBoundFallback
  {
   const uint64_t saBefore=status.softAborts, upsBefore=status.upCompleted, addedBefore=status.added;
   const size_t sDown=Fixture::journal.size();
   Append(WM_LBUTTONDOWN,435,435,11000);
   for(int i=1;i<=8;++i) Append(WM_MOUSEMOVE,435+i*3,435+i*2,11000+DWORD(i)*2);
   Append(WM_LBUTTONUP,459,451,11020);
   Dispatch(sDown);
   Check(status.bound,"RegD: DOWN bound");
   // Dispatch UP with MSG.time shifted by +16ms across a Windows tick boundary!
   {
    const auto p=Fixture::journal[sDown+9];
    POINT q{p.x,p.y};Check(ScreenToClient(mainWindow,&q)!=0,"RegD client");
    Fixture::message={};Fixture::message.hwnd=mainWindow;Fixture::message.message=WM_LBUTTONUP;
    Fixture::message.time=p.sourceTime+16;Fixture::message.wParam=0;Fixture::message.lParam=MAKELPARAM(q.x,q.y);
    Fixture::message.pt={p.x,p.y};
    auto r=RawFor(p);
    Core(selfBytes.data(),r.data());
   }
   Check(!status.bound&&!status.failed&&status.softAborts==saBefore&&status.upCompleted==upsBefore+1&&status.added==addedBefore+8,
         "RegD: +16ms tick-shifted UP matches via FindBoundFallback and drains all 8 moves");
  }

  // Regression E: Hardened BoundaryPolicy tolerates activation recovery, internal child focus, and WM_KEYUP,
  // while still soft-aborting genuine external WM_ACTIVATEAPP(FALSE)!
  {
   const uint64_t saBefore=status.softAborts;
   const size_t sDown=Fixture::journal.size();
   Append(WM_LBUTTONDOWN,440,440,12000);
   Append(WM_MOUSEMOVE,450,450,12010);
   Append(WM_LBUTTONUP,460,460,12020);
   Dispatch(sDown);
   Check(status.bound,"RegE: DOWN bound");
   BrushLabInputTrace::ObserveBoundary(mainWindow,WM_ACTIVATE,WA_ACTIVE,0,BrushLabInputTrace::BoundaryOrigin::DefWindowProc);
   BrushLabInputTrace::ObserveBoundary(mainWindow,WM_ACTIVATEAPP,TRUE,0,BrushLabInputTrace::BoundaryOrigin::DefWindowProc);
   BrushLabInputTrace::ObserveBoundary(mainWindow,WM_KILLFOCUS,reinterpret_cast<WPARAM>(canvasWindow),0,BrushLabInputTrace::BoundaryOrigin::DefWindowProc);
   BrushLabInputTrace::ObserveBoundary(mainWindow,WM_KEYUP,VK_CONTROL,0,BrushLabInputTrace::BoundaryOrigin::Dispatch);
   Check(status.bound&&status.softAborts==saBefore,
         "RegE: WA_ACTIVE, WM_ACTIVATEAPP(TRUE), internal WM_KILLFOCUS, and WM_KEYUP do not abort bound stroke");
   // Genuine external focus loss (WM_ACTIVATEAPP FALSE with non-Ghost foreground) must still abort!
   BrushLabInputTrace::ObserveBoundary(mainWindow,WM_ACTIVATEAPP,FALSE,0,BrushLabInputTrace::BoundaryOrigin::DefWindowProc);
   Check(!status.bound&&status.softAborts==saBefore+1&&status.lastSoftAbortReason==32&&status.lastSoftAbortMessage==WM_ACTIVATEAPP,
         "RegE: genuine WM_ACTIVATEAPP(FALSE) still soft-aborts with reason 32 and records boundary message");
  }

  // Regression F (PID 15508 seq=2915 + PID 40624 seq=4930..4938):
  // Full end-to-end side button click/hold/release/dblclk mid-stroke in persistent mode:
  // 1) Actual native WM_XBUTTONDOWN (type=0xa), WM_XBUTTONUP (type=0xc), WM_XBUTTONDBLCLK (type=0xb)
  //    dispatched through Core() must NOT trigger AbortOrFail(30)!
  // 2) Subsequent WM_MOUSEMOVE with MK_XBUTTON1 (wp=0x21, raw+0xc=0x09) and WM_LBUTTONUP with
  //    XBUTTON2 held (wp=0x40, raw+0xc=0x10) must pass ValidateStrokeRaw and drain ALL remaining moves!
  {
   const uint64_t saBefore=status.softAborts, upsBefore=status.upCompleted, addedBefore=status.added;
   const size_t sDown=Fixture::journal.size();
   Append(WM_LBUTTONDOWN,445,445,13000);
   Append(WM_MOUSEMOVE,450,450,13005);
   Append(WM_MOUSEMOVE,455,455,13010);
   Append(WM_XBUTTONDOWN,455,455,13015); // side button pressed mid-stroke
   Append(WM_MOUSEMOVE,460,460,13020);
   Append(WM_MOUSEMOVE,465,465,13025);   // native MOVE delivered while XBUTTON1 is held (raw+0xc=0x09)
   Append(WM_XBUTTONUP,465,465,13025);   // side button released mid-stroke
   Append(WM_MOUSEMOVE,470,470,13030);
   Append(WM_MOUSEMOVE,475,475,13035);
   Append(WM_LBUTTONUP,480,480,13040);   // native UP delivered while XBUTTON2 is held (raw+0xc=0x10)
   Dispatch(sDown);
   Check(status.bound&&!status.failed,"RegF: DOWN bound");
   // Dispatch move before WM_XBUTTONDOWN while WM_XBUTTONDOWN is already in journal before dispatchQpc!
   Dispatch(sDown+2);
   Check(status.bound&&!status.failed&&status.softAborts==saBefore&&status.added==addedBefore+1,
         "RegF: move before WM_XBUTTONDOWN completes without Fail(33) lookahead poison");
   // Dispatch actual native WM_XBUTTONDOWN (0x20b, type=0xa) and WM_XBUTTONDBLCLK (0x20d, type=0xb) through Core()!
   for(UINT xmsg:{UINT(WM_XBUTTONDOWN),UINT(WM_XBUTTONDBLCLK)}){
    POINT q{455,455};Check(ScreenToClient(mainWindow,&q)!=0,"RegF xdown client");
    Fixture::message={};Fixture::message.hwnd=mainWindow;Fixture::message.message=xmsg;
    Fixture::message.time=13015;Fixture::message.wParam=MAKEWPARAM(MK_LBUTTON|MK_XBUTTON1,XBUTTON1);
    Fixture::message.lParam=MAKELPARAM(q.x,q.y);Fixture::message.pt={455,455};
    auto r=RawFor(Fixture::journal[sDown+2]);
    Csp515MouseRaw::Write(r,0,uint32_t(xmsg==WM_XBUTTONDOWN?0xa:0xb));
    Csp515MouseRaw::Write(r,0xc,uint32_t(0x09));
    Core(selfBytes.data(),r.data());
   }
   Check(status.bound&&!status.failed&&status.softAborts==saBefore,
         "RegF: native WM_XBUTTONDOWN/WM_XBUTTONDBLCLK passthrough preserves bound stroke without Abort(30)");
   // Dispatch WM_MOUSEMOVE while XBUTTON1 is held (wp=0x21, raw+0xc=0x09)!
   {
    const auto p=Fixture::journal[sDown+5];
    POINT q{p.x,p.y};Check(ScreenToClient(mainWindow,&q)!=0,"RegF xmove client");
    Fixture::message={};Fixture::message.hwnd=mainWindow;Fixture::message.message=WM_MOUSEMOVE;
    Fixture::message.time=p.sourceTime;Fixture::message.wParam=MK_LBUTTON|MK_XBUTTON1;
    Fixture::message.lParam=MAKELPARAM(q.x,q.y);Fixture::message.pt={p.x,p.y};
    auto r=RawFor(p);
    Csp515MouseRaw::Write(r,0xc,uint32_t(0x09)); // LBUTTON | XBUTTON1
    Core(selfBytes.data(),r.data());
   }
   Check(status.bound&&!status.failed&&status.softAborts==saBefore&&status.added==addedBefore+2,
         "RegF: WM_MOUSEMOVE with raw+0xc=0x09 (XBUTTON1 held) skips WM_XBUTTONDOWN and drains intermediate move");
   // Dispatch actual native WM_XBUTTONUP (0x20c, type=0xc) through Core()!
   {
    POINT q{465,465};Check(ScreenToClient(mainWindow,&q)!=0,"RegF xup client");
    Fixture::message={};Fixture::message.hwnd=mainWindow;Fixture::message.message=WM_XBUTTONUP;
    Fixture::message.time=13025;Fixture::message.wParam=MAKEWPARAM(MK_LBUTTON,XBUTTON1);
    Fixture::message.lParam=MAKELPARAM(q.x,q.y);Fixture::message.pt={465,465};
    auto r=RawFor(Fixture::journal[sDown+5]);
    Csp515MouseRaw::Write(r,0,uint32_t(0xc));
    Csp515MouseRaw::Write(r,0xc,uint32_t(0x01));
    Core(selfBytes.data(),r.data());
   }
   Check(status.bound&&!status.failed&&status.softAborts==saBefore,
         "RegF: native WM_XBUTTONUP passthrough preserves bound stroke without Abort(30)");
   // Dispatch UP across WM_XBUTTONUP + remaining moves while XBUTTON2 bit (0x10) is set in raw+0xc!
   {
    const auto p=Fixture::journal[sDown+9];
    POINT q{p.x,p.y};Check(ScreenToClient(mainWindow,&q)!=0,"RegF xbtn2-up client");
    Fixture::message={};Fixture::message.hwnd=mainWindow;Fixture::message.message=WM_LBUTTONUP;
    Fixture::message.time=p.sourceTime;Fixture::message.wParam=MK_XBUTTON2;
    Fixture::message.lParam=MAKELPARAM(q.x,q.y);Fixture::message.pt={p.x,p.y};
    auto r=RawFor(p);
    Csp515MouseRaw::Write(r,0xc,uint32_t(0x10)); // XBUTTON2 held on LBUTTONUP
    Core(selfBytes.data(),r.data());
   }
   Check(!status.bound&&!status.failed&&enabled.load()&&status.softAborts==saBefore&&
         status.upCompleted==upsBefore+1&&status.added==addedBefore+4&&readFloor==Fixture::published,
         "RegF: full stroke across XBUTTONDOWN/held-MOVE/XBUTTONUP/XBUTTON2-UP drains every single move with 0 aborts");
  }

  // Regression H (PID 40624 seq=121->122->364): 1-tick pre-DOWN coalesced WM_MOUSEMOVE 1px from DOWN
  // delivered immediately after WM_LBUTTONDOWN must pass through without SoftAbortStroke(4)!
  {
   const uint64_t saBefore=status.softAborts, upsBefore=status.upCompleted, addedBefore=status.added;
   const size_t sDown=Fixture::journal.size();
   Append(WM_LBUTTONDOWN,460,460,13500);
   Append(WM_MOUSEMOVE,460,457,13500);
   Append(WM_MOUSEMOVE,460,455,13516);
   Append(WM_LBUTTONUP,460,452,13532);
   Dispatch(sDown);
   Check(status.bound,"RegH: DOWN bound");
   // Inject pre-DOWN adjacent WM_MOUSEMOVE at (460, 459, t=13500) (1px from DOWN, not in post-DOWN journal)
   {
    BrushLabInput::Packet pre=Point(WM_MOUSEMOVE,460,459,13500);
    POINT q{pre.x,pre.y};Check(ScreenToClient(mainWindow,&q)!=0,"RegH client");
    Fixture::message={};Fixture::message.hwnd=mainWindow;Fixture::message.message=WM_MOUSEMOVE;
    Fixture::message.time=13500;Fixture::message.wParam=MK_LBUTTON;Fixture::message.lParam=MAKELPARAM(q.x,q.y);
    Fixture::message.pt={pre.x,pre.y};
    auto r=RawFor(pre);
    Core(selfBytes.data(),r.data());
   }
   Check(status.bound&&!status.failed&&status.softAborts==saBefore,
         "RegH: 1-tick pre-DOWN adjacent WM_MOUSEMOVE does not soft-abort stroke");
   Dispatch(sDown+3);
   Check(!status.bound&&!status.failed&&status.softAborts==saBefore&&status.upCompleted==upsBefore+1&&status.added==addedBefore+2,
         "RegH: subsequent moves + UP drain cleanly with 0 soft aborts");
  }

  // Regression G: Non-side-button mouse event (WM_RBUTTONDOWN) before target in a bound persistent stroke
  // must soft-abort (reason 33) instead of hard-failing, keeping persistent mode alive for next stroke!
  {
   const uint64_t saBefore=status.softAborts, upsBefore=status.upCompleted, addedBefore=status.added;
   const size_t sDown=Fixture::journal.size();
   Append(WM_LBUTTONDOWN,450,450,14000);
   Append(WM_RBUTTONDOWN,455,455,14005);
   Append(WM_MOUSEMOVE,460,460,14010);
   Append(WM_LBUTTONUP,465,465,14015);
   Dispatch(sDown);
   Check(status.bound,"RegG: DOWN bound");
   Dispatch(sDown+2);
   Check(!status.bound&&!status.failed&&enabled.load()&&status.softAborts==saBefore+1&&status.lastSoftAbortReason==33,
         "RegG: WM_RBUTTONDOWN mid-stroke soft-aborts (reason 33) without disabling persistent mode");
   const size_t nextDown=Fixture::journal.size();
   Append(WM_LBUTTONDOWN,452,452,14100);
   Append(WM_MOUSEMOVE,458,458,14105);
   Append(WM_MOUSEMOVE,464,464,14110);
   Append(WM_LBUTTONUP,470,470,14115);
   Dispatch(nextDown);
   Check(status.bound&&!status.failed,"RegG: next stroke after WM_RBUTTONDOWN soft-abort binds cleanly");
   Dispatch(nextDown+3);
   Check(!status.bound&&!status.failed&&enabled.load()&&status.upCompleted==upsBefore+1&&status.added==addedBefore+2,
         "RegG: next stroke completes with full catchup");
  }

  // Regression I (Tier 2.4): Multi-point catchup burst viewport composite pacing callback
  // fires Enter(0), per-point Tick(1), and guaranteed Leave(2) on BOTH normal completion and mid-burst abort!
  {
   static uint64_t gBurstEnters=0, gBurstTicks=0, gBurstLeaves=0;
   static int gBurstDepth=0, gBurstDepthBad=0;
   static HWND gBurstHwnd=nullptr;
   gBurstEnters=gBurstTicks=gBurstLeaves=0; gBurstDepth=0; gBurstDepthBad=0; gBurstHwnd=nullptr;
   SetCatchupBurstPaceCallback([](HWND w,unsigned action)noexcept{
    if(action==0u){++gBurstEnters;++gBurstDepth;gBurstHwnd=w;if(gBurstDepth!=1)++gBurstDepthBad;}
    else if(action==1u){++gBurstTicks;if(gBurstDepth!=1||w!=gBurstHwnd)++gBurstDepthBad;}
    else if(action==2u){++gBurstLeaves;--gBurstDepth;if(gBurstDepth!=0||w!=gBurstHwnd)++gBurstDepthBad;}
   });
   const size_t sDown=Fixture::journal.size();
   Append(WM_LBUTTONDOWN,440,440,15000);
   Append(WM_MOUSEMOVE,444,442,15004);
   Append(WM_MOUSEMOVE,448,444,15008);
   Append(WM_MOUSEMOVE,452,446,15012);
   Append(WM_MOUSEMOVE,456,448,15016);
   Append(WM_LBUTTONUP,460,450,15020);
   Dispatch(sDown);
   Check(gBurstEnters==0&&gBurstLeaves==0,"RegI: DOWN does not activate catchup burst pacing");
   Dispatch(sDown+5); // 4 buffered intermediate moves -> 1 burst Enter, 4 Ticks, 1 Leave!
   Check(gBurstEnters==1&&gBurstTicks==4&&gBurstLeaves==1&&gBurstDepth==0&&gBurstDepthBad==0&&gBurstHwnd==canvasWindow,
         "RegI: multi-point catchup burst invokes balanced Enter(1)/Tick(4)/Leave(1) on exact canvas HWND");
   // Single buffered point (found == first + 1) does not activate burst pacing
   const size_t s2=Fixture::journal.size();
   Append(WM_LBUTTONDOWN,440,440,15100);
   Append(WM_MOUSEMOVE,445,445,15105);
   Append(WM_LBUTTONUP,450,450,15110);
   Dispatch(s2);
   Dispatch(s2+2);
   Check(gBurstEnters==1&&gBurstLeaves==1&&gBurstDepth==0,
         "RegI: single-point catchup skips unnecessary burst overhead");
   SetCatchupBurstPaceCallback(nullptr);
  }

  // Regression J (Tool-Aware Auto-Passthrough):
  // Non-brush tools (e.g. Liquify / Selection / Move / Transform / Hand) never call
  // PWBrushToolStroke::Consume and automatically demote to native coalesced speed
  // with instant race-free guide suppression, while real brushes stay 100% full catchup.
  {
   static uint64_t gFakeConsumeCount=100;
   static bool gSlowInvoke=false;
   static bool gConsumeOnDown=false;
   static bool gConsumeOnFirstMove=false;
   static uint64_t gMovesSeenInMock=0;
   auto prevOriginal=original;
   auto wrappedOriginal=[](void* self,const void* raw)->uintptr_t{
    (void)self;
    const auto kind=Csp515MouseRaw::Read<uint32_t>(*static_cast<const Raw*>(raw),0);
    if(kind==4&&gConsumeOnDown)++gFakeConsumeCount;
    if(kind==1){
     ++gMovesSeenInMock;
     if(gConsumeOnFirstMove&&gMovesSeenInMock==1)++gFakeConsumeCount;
     if(gSlowInvoke)Fixture::clockAdvance+=ticksPerSecond/100; // +10ms (> 6ms heavy non-brush threshold)
    }
    ++Fixture::nativeCalls;
    Fixture::Call c{};memcpy(c.raw.data(),raw,c.raw.size());c.entryError=GetLastError();c.sequence=Fixture::inputSequence;
    Fixture::calls.push_back(c);
    return 0x1234;
   };
   original=wrappedOriginal;
   SetBrushActivityQueryCallback([]()noexcept->uint64_t{return gFakeConsumeCount;});

   // J1: Heavy non-brush tool (Liquify): 20 queued moves, 10ms per move, 0 Consume calls ->
   // demotes immediately after 1 probe move, skips remaining 19 queued moves, aborts guide with downQpc!
   gSlowInvoke=true;gConsumeOnDown=false;gConsumeOnFirstMove=false;gMovesSeenInMock=0;
   const uint64_t nbBefore=status.nonBrushPassthroughs, saBefore=status.softAborts, addedBefore=status.added;
   BrushLabInputTrace::guideAbortCalls=0;BrushLabInputTrace::lastGuideAbortUpToQpc=0;
   const size_t j1Down=Fixture::journal.size();
   Append(WM_LBUTTONDOWN,410,410,16000);
   const uint64_t j1DownQpc=Fixture::journal[j1Down].observedQpc;
   for(int i=1;i<=20;++i) Append(WM_MOUSEMOVE,410+i*4,410+i*2,16000+DWORD(i)*2);
   Append(WM_MOUSEMOVE,500,455,16060);
   Append(WM_LBUTTONUP,510,460,16080);
   Dispatch(j1Down);
   Check(status.bound,"RegJ1: Liquify DOWN initially binds for probe");
   const size_t callsBeforeBurst=Fixture::calls.size();
   Dispatch(j1Down+20); // 19 intermediate moves + target move #20
   const size_t burstCalls=Fixture::calls.size()-callsBeforeBurst;
   Check(!status.bound&&!status.failed&&enabled.load()&&
         status.nonBrushPassthroughs==nbBefore+1&&status.softAborts==saBefore&&
         burstCalls==2&&status.added==addedBefore+1&&
         BrushLabInputTrace::guideAbortCalls==1&&BrushLabInputTrace::lastGuideAbortUpToQpc==j1DownQpc&&
         readFloor==j1Down+21,
         "RegJ1: heavy Liquify stroke demotes after 1 probe move (skipping 18 queued moves) and aborts guide");
   // Remaining Liquify MOVE + UP pass straight through natively without re-binding!
   gSlowInvoke=false;
   Dispatch(j1Down+21);
   Dispatch(j1Down+22);
   Check(!status.bound&&!status.failed&&readFloor==Fixture::published,
         "RegJ1: post-demotion Liquify MOVE+UP pass straight through and advance readFloor");

   // J2: Light non-brush tool (Hand / Selection / Move): 0.1ms moves, 0 Consume calls ->
   // demotes cleanly on 3rd MOVE once displacement >= 12px!
   gSlowInvoke=false;gConsumeOnDown=false;gConsumeOnFirstMove=false;gMovesSeenInMock=0;
   const uint64_t nbBefore2=status.nonBrushPassthroughs;
   BrushLabInputTrace::guideAbortCalls=0;
   const size_t j2Down=Fixture::journal.size();
   Append(WM_LBUTTONDOWN,420,420,16500);
   Append(WM_MOUSEMOVE,425,420,16510);
   Append(WM_MOUSEMOVE,430,420,16520);
   Append(WM_MOUSEMOVE,436,420,16530); // dx=16 >= 12, 3rd unconfirmed move!
   Append(WM_LBUTTONUP,440,420,16540);
   Dispatch(j2Down);
   Dispatch(j2Down+1);Check(status.bound,"RegJ2: still probing after 1 light move");
   Dispatch(j2Down+2);Check(status.bound,"RegJ2: still probing after 2 light moves");
   Dispatch(j2Down+3);
   Check(!status.bound&&status.nonBrushPassthroughs==nbBefore2+1&&BrushLabInputTrace::guideAbortCalls==1,
         "RegJ2: light non-brush tool demotes cleanly on 3rd move (>=12px)");
   Dispatch(j2Down+4);
   Check(!status.bound&&!status.failed&&readFloor==Fixture::published,"RegJ2: UP completes natively");

   // J3: Real brush (Consume fires on DOWN) -> 100% full catchup with 0 demotions!
   gConsumeOnDown=true;gConsumeOnFirstMove=false;gMovesSeenInMock=0;
   const uint64_t nbBefore3=status.nonBrushPassthroughs, upsBefore3=status.upCompleted, addedBefore3=status.added;
   const size_t j3Down=Fixture::journal.size();
   Append(WM_LBUTTONDOWN,420,420,17000);
   for(int i=1;i<=6;++i) Append(WM_MOUSEMOVE,420+i*4,420+i*2,17000+DWORD(i)*3);
   Append(WM_LBUTTONUP,448,434,17025);
   Dispatch(j3Down);
   Dispatch(j3Down+7);
   Check(!status.bound&&!status.failed&&status.nonBrushPassthroughs==nbBefore3&&
         status.upCompleted==upsBefore3+1&&status.added==addedBefore3+6,
         "RegJ3: real brush confirmed on DOWN drains all 6 moves with 0 demotions");

   // J4: Stabilized brush (Consume fires on 1st MOVE, not DOWN) -> stays confirmed and drains all moves!
   gConsumeOnDown=false;gConsumeOnFirstMove=true;gMovesSeenInMock=0;
   const uint64_t nbBefore4=status.nonBrushPassthroughs, upsBefore4=status.upCompleted, addedBefore4=status.added;
   const size_t j4Down=Fixture::journal.size();
   Append(WM_LBUTTONDOWN,420,420,17500);
   for(int i=1;i<=6;++i) Append(WM_MOUSEMOVE,420+i*4,420+i*2,17500+DWORD(i)*3);
   Append(WM_LBUTTONUP,448,434,17525);
   Dispatch(j4Down);
   Dispatch(j4Down+7);
   Check(!status.bound&&!status.failed&&status.nonBrushPassthroughs==nbBefore4&&
         status.upCompleted==upsBefore4+1&&status.added==addedBefore4+6,
         "RegJ4: stabilized brush confirmed on 1st MOVE drains all 6 moves cleanly");

   SetBrushActivityQueryCallback(nullptr);
   original=prevOriginal;
  }

  // Regression K (High-Frequency Micro-Point & Heavy-Burst Collinear Coalescing):
  // 1) 1000Hz 1px collinear micro-steps + exact duplicate are coalesced without losing endpoints.
  // 2) Sharp 90-degree corners & apex reversals are NEVER dropped.
  // 3) Heavy 24-point collinear burst decimates redundant straight segments while preserving readFloor.
  {
   // K1: 1000Hz 1px/1ms collinear micro-steps + duplicate
   const uint64_t coalBefore1=status.coalescedMicroMoves, addedBefore1=status.added, upsBefore1=status.upCompleted;
   const size_t k1Down=Fixture::journal.size();
   Append(WM_LBUTTONDOWN,400,400,18000);
   for(int i=1;i<=10;++i) Append(WM_MOUSEMOVE,400+i,400,18000+DWORD(i));
   Append(WM_MOUSEMOVE,410,400,18011); // exact duplicate
   Append(WM_LBUTTONUP,411,400,18012);
   Dispatch(k1Down);
   Dispatch(k1Down+12);
   const uint64_t k1Coalesced=status.coalescedMicroMoves-coalBefore1;
   const uint64_t k1Added=status.added-addedBefore1;
   Check(!status.bound&&!status.failed&&status.upCompleted==upsBefore1+1&&
         k1Coalesced>=5&&k1Added+k1Coalesced==11&&readFloor==Fixture::published,
         "RegK1: 1000Hz 1px collinear micro-steps & duplicate coalesced cleanly with exact readFloor");

   // K2: Sharp 90-degree corner at 2px step must NOT be coalesced
   const uint64_t coalBefore2=status.coalescedMicroMoves, addedBefore2=status.added;
   const size_t k2Down=Fixture::journal.size();
   Append(WM_LBUTTONDOWN,400,400,18500);
   Append(WM_MOUSEMOVE,402,400,18501); // 90-deg corner vertex!
   Append(WM_MOUSEMOVE,402,402,18502); // 90-deg corner vertex!
   Append(WM_MOUSEMOVE,400,402,18503);
   Append(WM_LBUTTONUP,400,404,18504);
   Dispatch(k2Down);
   Dispatch(k2Down+4);
   Check(status.coalescedMicroMoves==coalBefore2&&status.added==addedBefore2+3&&readFloor==Fixture::published,
         "RegK2: sharp 90-degree corners are preserved with 0 coalescing");

   // K3: Heavy 24-point collinear burst (4px/ms) triggers Rule B decimation
   const uint64_t coalBefore3=status.coalescedMicroMoves, addedBefore3=status.added, upsBefore3=status.upCompleted;
   const size_t k3Down=Fixture::journal.size();
   Append(WM_LBUTTONDOWN,360,400,19000);
   for(int i=1;i<=24;++i) Append(WM_MOUSEMOVE,360+i*4,400,19000+DWORD(i));
   Append(WM_LBUTTONUP,460,400,19025);
   Dispatch(k3Down);
   Dispatch(k3Down+25);
   const uint64_t k3Coalesced=status.coalescedMicroMoves-coalBefore3;
   const uint64_t k3Added=status.added-addedBefore3;
   Check(!status.bound&&!status.failed&&status.upCompleted==upsBefore3+1&&
         k3Coalesced>=10&&k3Added+k3Coalesced==24&&readFloor==Fixture::published,
         "RegK3: heavy 24-point collinear burst decimates redundant points while preserving exact endpoint & readFloor");
  }

  // Regression L (Proactive Non-Brush Tool Bypass + ActiveToolProbe 3-Level Priority):
  // When CSP's active tool is NOT a PWBrushTool subclass (e.g. Liquify, Lasso, Move, Hand,
  // or temporary Space/Alt modifier override), WM_LBUTTONDOWN NEVER binds catchup at all
  // (0 probe moves, 0 guide flash, 100% native Windows coalesced passthrough from DOWN to UP),
  // and switching back to a brush tool immediately re-activates catchup on the next click.
  {
   static bool gActiveToolIsBrush=false;
   SetActiveToolBrushQueryCallback([]()noexcept->bool{return gActiveToolIsBrush;});

   // L1: Non-brush tool active (e.g. Liquify): DOWN never binds, 20 coalesced moves pass
   // natively as a single call, UP completes natively with exact readFloor advancement.
   gActiveToolIsBrush=false;
   const uint64_t nbBefore=status.nonBrushPassthroughs, proBefore=status.proactiveNonBrushBypasses;
   const uint64_t addedBefore=status.added, strokesBefore=status.strokes, upsBefore=status.upCompleted;
   BrushLabInputTrace::guideAbortCalls=0;BrushLabInputTrace::lastGuideAbortUpToQpc=0;
   const size_t l1Down=Fixture::journal.size();
   Append(WM_LBUTTONDOWN,410,410,19500);
   const uint64_t l1DownQpc=Fixture::journal[l1Down].observedQpc;
   for(int i=1;i<=20;++i) Append(WM_MOUSEMOVE,410+i*4,410+i*2,19500+DWORD(i)*2);
   Append(WM_LBUTTONUP,494,452,19550);
   const size_t callsBeforeL1=Fixture::calls.size();
   Dispatch(l1Down);
   Check(!status.bound&&!status.failed&&enabled.load()&&
         status.strokes==strokesBefore&&status.added==addedBefore&&
         status.nonBrushPassthroughs==nbBefore+1&&status.proactiveNonBrushBypasses==proBefore+1&&
         BrushLabInputTrace::guideAbortCalls==1&&BrushLabInputTrace::lastGuideAbortUpToQpc==l1DownQpc&&
         readFloor==l1Down+1&&Fixture::calls.size()==callsBeforeL1+1,
         "RegL1: proactive non-brush DOWN never binds, aborts guide, advances readFloor, forwards once");
   // Windows coalesces moves 1..20 into single move #20 -> only 1 native call (0 intermediate replay)!
   Dispatch(l1Down+20);
   Check(!status.bound&&!status.failed&&status.added==addedBefore&&
         readFloor==l1Down+21&&Fixture::calls.size()==callsBeforeL1+2,
         "RegL1: coalesced non-brush MOVE bypasses catchup completely (0 replayed moves) and advances readFloor");
   Dispatch(l1Down+21);
   Check(!status.bound&&!status.failed&&status.added==addedBefore&&status.upCompleted==upsBefore&&
         readFloor==Fixture::published&&Fixture::calls.size()==callsBeforeL1+3,
         "RegL1: non-brush UP completes 100% natively (total 3 native calls across 22-event stroke)");

   // L2: Switch active tool back to Brush -> very next DOWN immediately binds and catches up!
   gActiveToolIsBrush=true;
   const size_t l2Down=Fixture::journal.size();
   Append(WM_LBUTTONDOWN,420,420,20000);
   for(int i=1;i<=6;++i) Append(WM_MOUSEMOVE,420+i*5,420+i*3,20000+DWORD(i)*4);
   Append(WM_LBUTTONUP,455,441,20030);
   Dispatch(l2Down);
   Check(status.bound&&!status.failed,"RegL2: switching back to brush immediately binds next DOWN");
   Dispatch(l2Down+7);
   Check(!status.bound&&!status.failed&&status.upCompleted==upsBefore+1&&
         status.added==addedBefore+6&&status.proactiveNonBrushBypasses==proBefore+1&&
         readFloor==Fixture::published,
         "RegL2: brush stroke after non-brush bypass drains all 6 moves cleanly");

   SetActiveToolBrushQueryCallback(nullptr);

   // L3: End-to-end BrushLabActiveTool::ProbeOnOwnerThread / RefreshOnOwnerThread verification
   // against synthetic in-memory AppHost -> URApplication -> PWToolManager layout (3 priority levels).
   const size_t reserveSize=size_t(BrushHostProfile::Tool::AppHostGlobal)+0x10000u;
   void* fakeHostMem=VirtualAlloc(nullptr,reserveSize,MEM_RESERVE,PAGE_NOACCESS);
   Check(fakeHostMem!=nullptr,"RegL3: reserved synthetic host VA span");
   const uintptr_t fakeBase=reinterpret_cast<uintptr_t>(fakeHostMem);
   const uintptr_t globalAddr=fakeBase+BrushHostProfile::Tool::AppHostGlobal;
   const uintptr_t globalPage=globalAddr&~uintptr_t(0xfffu);
   void* committed=VirtualAlloc(reinterpret_cast<void*>(globalPage),0x2000u,MEM_COMMIT,PAGE_READWRITE);
   Check(committed!=nullptr,"RegL3: committed 8KB synthetic AppHostGlobal page");

   alignas(16) uint8_t appHostObj[16]{};
   alignas(16) uint8_t appObj[0x900]{};
   alignas(16) uint8_t tmObj[0x400]{};
   alignas(16) uint64_t primaryToolObj[2]{};
   alignas(16) uint64_t secondaryToolObj[2]{};
   alignas(16) uint64_t overrideToolObj[2]{};

   auto writeU64=[](void* basePtr,size_t off,uint64_t val){
    memcpy(static_cast<uint8_t*>(basePtr)+off,&val,sizeof(val));
   };
   auto writeU32=[](void* basePtr,size_t off,uint32_t val){
    memcpy(static_cast<uint8_t*>(basePtr)+off,&val,sizeof(val));
   };

   const uint64_t liquifyFakeVt=fakeBase+BrushHostProfile::RdataBegin+0x200u;
   const uint64_t handFakeVt=fakeBase+BrushHostProfile::RdataBegin+0x300u;

   // Wire AppHostGlobal -> appHostObj -> appObj -> tmObj
   writeU64(reinterpret_cast<void*>(globalAddr),0,reinterpret_cast<uint64_t>(appHostObj));
   writeU64(appHostObj,0,reinterpret_cast<uint64_t>(appObj));
   writeU64(appObj,0,fakeBase+BrushHostProfile::Tool::URApplicationVtable);
   writeU64(appObj,0x840u,reinterpret_cast<uint64_t>(tmObj));
   writeU64(tmObj,0,fakeBase+BrushHostProfile::Tool::ToolManagerVtable);
   writeU64(tmObj,0x70u,reinterpret_cast<uint64_t>(primaryToolObj));
   writeU64(tmObj,0x80u,reinterpret_cast<uint64_t>(secondaryToolObj));
   writeU64(tmObj,0x340u,reinterpret_cast<uint64_t>(overrideToolObj));

   // Fail-open when hostBase == 0
   auto s0=BrushLabActiveTool::ProbeOnOwnerThread(0);
   Check(!s0.valid&&s0.isBrush,"RegL3: hostBase==0 fails open to brush=true");

   // Primary tool = PWBrushTool / PWBrushTrackingTool / PWCopyStampTool -> all isBrush=true
   for(uint32_t brushVt:{BrushHostProfile::Tool::BrushToolVtable,
                         BrushHostProfile::Tool::BrushTrackingToolVtable,
                         BrushHostProfile::Tool::CopyStampToolVtable}){
    primaryToolObj[0]=fakeBase+brushVt;
    bool toNonBrush=true;
    const bool isB=BrushLabActiveTool::RefreshOnOwnerThread(fakeBase,&toNonBrush);
    Check(isB&&!toNonBrush&&BrushLabActiveTool::CachedIsBrush()&&
          BrushLabActiveTool::CachedToolVtableRva()==brushVt,
          "RegL3: PWBrushTool hierarchy class detected as brush=true");
   }

   // Primary tool = Liquify (non-brush vtable in .rdata) -> isBrush=false, transition detected!
   primaryToolObj[0]=liquifyFakeVt;
   bool toNonBrush=false;
   Check(!BrushLabActiveTool::RefreshOnOwnerThread(fakeBase,&toNonBrush)&&
         toNonBrush&&!BrushLabActiveTool::CachedIsBrush(),
         "RegL3: non-brush primary tool detected as brush=false with transition flag");

   // Secondary flag (+0x1c0=1) pointing to BrushTool overrides non-brush primary!
   secondaryToolObj[0]=fakeBase+BrushHostProfile::Tool::BrushToolVtable;
   writeU32(tmObj,0x1c0u,1u);
   Check(BrushLabActiveTool::RefreshOnOwnerThread(fakeBase,&toNonBrush)&&
         !toNonBrush&&BrushLabActiveTool::CachedIsBrush(),
         "RegL3: secondary active tool (+0x1c0/+0x80) overrides primary");

   // Temporary modifier override (+0x350=1, e.g. Space=Hand) overrides brush primary & secondary!
   primaryToolObj[0]=fakeBase+BrushHostProfile::Tool::BrushToolVtable;
   overrideToolObj[0]=handFakeVt;
   writeU32(tmObj,0x350u,1u);
   Check(!BrushLabActiveTool::RefreshOnOwnerThread(fakeBase,&toNonBrush)&&
         toNonBrush&&!BrushLabActiveTool::CachedIsBrush(),
         "RegL3: temp modifier override (+0x350/+0x340, e.g. Space=Hand) disables catchup");

   // Releasing temporary modifier (+0x350=0, +0x1c0=0) restores primary brush immediately!
   writeU32(tmObj,0x350u,0u);
   writeU32(tmObj,0x1c0u,0u);
   Check(BrushLabActiveTool::RefreshOnOwnerThread(fakeBase,&toNonBrush)&&
         !toNonBrush&&BrushLabActiveTool::CachedIsBrush(),
         "RegL3: releasing modifier override immediately restores brush=true");

   // Corrupted ToolManager vtable fails open safely (brush=true)
   writeU64(tmObj,0,fakeBase+BrushHostProfile::RdataBegin);
   auto sBad=BrushLabActiveTool::ProbeOnOwnerThread(fakeBase);
   Check(!sBad.valid&&sBad.isBrush,"RegL3: mismatched ToolManagerVtable fails open to brush=true");

   BrushLabActiveTool::ResetToDefault();
   VirtualFree(fakeHostMem,0,MEM_RELEASE);
  }

  // RegL4: Tool Settings nested BridgeHook callback detection, persistent pendingStop
  // unbound WM_ACTIVATE tolerance, and repeated persistent OFF -> Save -> ON cycles.
  {
   Reset(true);SaveDirectory();
   Check(!InNativeCallback(),"RegL4: InNativeCallback false outside hook");
   // Simulate menu click -> Tool Settings disable while depth==1 (unbound) -> 0xbe0001 WM_ACTIVATE
   status.pendingStop=true;status.bound=false;
   BrushLabInputTrace::BoundaryInfo act{};
   act.origin=BrushLabInputTrace::BoundaryOrigin::DefWindowProc;
   act.cause=BrushLabInputTrace::BoundaryCause::Focus;
   act.message=WM_ACTIVATE;act.window=mainWindow;act.wParam=WA_INACTIVE;act.lParam=reinterpret_cast<LPARAM>(panelWindow);
   Check(!BoundaryPolicy(act),"RegL4: persistent unbound pendingStop tolerates WM_ACTIVATE without fencing");
   BrushLabInputTrace::BoundaryInfo life=act;
   life.cause=BrushLabInputTrace::BoundaryCause::Lifetime;life.message=WM_CLOSE;
   Check(BoundaryPolicy(life),"RegL4: persistent unbound pendingStop still fences on Lifetime");
   // While bound & pendingStop, an external focus loss still fences.
   status.bound=true;
   BrushLabInputTrace::BoundaryInfo extAct=act;extAct.lParam=0;
   Check(BoundaryPolicy(extAct),"RegL4: persistent bound pendingStop still fences on external WM_ACTIVATE");
   status.bound=false;status.pendingStop=false;

   // Verify InNativeCallback() inside BridgeHook even when disabled, and repeated OFF -> ON cycles.
   bool seenInCb=false;
   for(int cycle=0;cycle<3;++cycle){
    if(cycle>0){
     Check(!InNativeCallback(),"RegL4: top-level before re-enable");
     Check(SetEnabled(true,panelWindow,output,true),"RegL4: persistent re-enable after OFF+PollControl succeeds");
     Fixture::active=true;
    }
    Fixture::journal.clear();Fixture::published=0;Fixture::journalBegin=0;Fixture::ack=0;Fixture::readThrough=0;
    ++Fixture::session;
    Append(WM_LBUTTONDOWN,400,400,2000+cycle*100);
    Append(WM_MOUSEMOVE,420,420,2005+cycle*100);
    Append(WM_LBUTTONUP,440,440,2010+cycle*100);
    Dispatch(0);Dispatch(2);
    Check(!status.failed&&status.strokes==1&&status.upCompleted==1&&status.added==1,"RegL4: re-enabled persistent cycle catches up cleanly");
    Check(RequestDisable(),"RegL4: RequestDisable succeeds");
    Check(PollControl()&&evidenceSaved&&!status.savePending&&!status.boundaryStopped,"RegL4: PollControl saves cleanly without false boundaryStopped");
    // Simulate BridgeHook entered while disabled (e.g. clicking 清漆层 -> 工具设置):
    // SetEnabled(true) MUST refuse synchronously while InNativeCallback() is true.
    coreCallbackDepth=1;
    seenInCb=InNativeCallback();
    Check(seenInCb,"RegL4: InNativeCallback detects BridgeHook even while disabled");
    Check(!SetEnabled(true,panelWindow,output,true),"RegL4: synchronous SetEnabled(true) still guarded inside callback");
    coreCallbackDepth=0;
   }
  }

  SetStrokeFlushCallback(nullptr);
 }

 enabled=false;DestroyWindow(panelWindow);DestroyWindow(canvasWindow);DestroyWindow(mainWindow);printf("{\"passed\":true,\"checks\":%u,\"real_hidden_windows\":true,\"production_core\":true,\"host_access\":false}\n",checks);
}




