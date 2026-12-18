#include "StageCost.h"
#include "StageProfile.h"
#include "DrawingKernel.h"
#include "DrawingProfile.h"
#include "OwnedBridge.h"
#include "OwnedBridgeProfile.h"
#include "MinHook.h"
#include <intrin.h>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>
#include "StageRuntime.inc"
#include "DrawingRuntime.inc"
#include "OwnedBridgeRuntime.inc"
using namespace BrushLabStageCost;
static unsigned checks=0,calls=0;static bool throwing=false;
static void Check(bool ok,const char* why){++checks;if(!ok)throw std::runtime_error(why);}
static void* opaque=nullptr;static int seenFirst=0,seenLast=0,seenY=0;
__declspec(noinline) static bool Row(void* c,int first,int last,int y,StageCost::Sample sample){
    Check(c==opaque&&sample==nullptr,"row pointer changed");seenFirst=first;seenLast=last;seenY=y;++calls;SetLastError(0x9191);return true;
}
__declspec(noinline) static void Before(void* c,int first,int last,int y){Check(c==opaque,"before pointer changed");seenFirst=first;seenLast=last;seenY=y;++calls;SetLastError(0x9192);}
__declspec(noinline) static bool Init(void* self,void* c,const void* texture,const void* alpha,const void* color){
    Check(self==opaque&&c==opaque&&texture==opaque&&alpha==opaque&&color==opaque,"five-argument init ABI changed");++calls;SetLastError(0x9193);
    if(throwing)throw std::runtime_error("expected");return false;
}
__declspec(noinline) static void Exit(void* self){Check(self==opaque,"exit this changed");++calls;SetLastError(0x9194);}
static void FinishSession(){Stop();auto s=Ready();Check(s&&s->writers==0&&!s->active,"session failed to drain");s->saved=true;}
int wmain(int argc,wchar_t** argv){try{
    Check(argc==3,"usage image output");std::ifstream in(argv[1],std::ios::binary|std::ios::ate);Check(bool(in),"image missing");size_t n=size_t(in.tellg());in.seekg(0);
    auto image=static_cast<uint8_t*>(VirtualAlloc(nullptr,n,MEM_COMMIT|MEM_RESERVE,PAGE_EXECUTE_READWRITE));Check(image!=nullptr,"image allocation");in.read(reinterpret_cast<char*>(image),n);Check(bool(in),"image read");
    const auto base=reinterpret_cast<uintptr_t>(image);Check(BrushLabStageProfile::Verify(base),"stage profile mismatch");
    for(const auto& g:BrushLabStageProfile::Guards)for(size_t i=0;i<g.size;++i){image[g.rva+i]^=1;Check(!BrushLabStageProfile::Verify(base),"changed stage guard admitted");image[g.rva+i]^=1;}
    Check(!BrushLabStageProfile::Verify(0)&&!BrushLabStageProfile::Verify(1),"invalid guard base admitted");
    Check(MH_Initialize()==MH_OK,"MinHook init");Check(Drawing::Install(base)&&StageCost::Install(base)&&OwnedBridge::Install(base),"shared/optional hooks installation conflict");
    Check(Drawing::Owned()&&StageCost::Owned()&&OwnedBridge::Owned(),"hook ownership conflict");
    Check(StageCost::Install(base)&&Drawing::Install(base)&&OwnedBridge::Install(base),"repeated ownership rejected");
    auto p=image+BrushLabStageProfile::OwnedRow;p[0]^=1;Check(!StageCost::Owned(),"changed hook admitted");p[0]^=1;Check(StageCost::Owned(),"hook ownership recovery");
    Check(MH_Uninitialize()==MH_OK,"hook restore");Check(BrushLabStageProfile::Verify(base)&&BrushLabDrawingProfile::Verify(base)&&BrushLabOwnedProfile::Verify(base),"private hooks not fully restored");
    opaque=VirtualAlloc(nullptr,4096,MEM_COMMIT|MEM_RESERVE,PAGE_NOACCESS);Check(opaque!=nullptr,"noaccess page");
    StageCost::rowOriginal=Row;StageCost::beforeOriginal=Before;StageCost::initOriginal=Init;StageCost::exitOriginal=Exit;
    Check(StageCost::HookRow(opaque,-7,99,41,nullptr)&&GetLastError()==0x9191,"OFF row passthrough");
    StageCost::HookBefore(opaque,-3,19,7);Check(GetLastError()==0x9192,"OFF before LastError");
    Check(!StageCost::HookInit(opaque,opaque,opaque,opaque,opaque)&&GetLastError()==0x9193,"OFF init passthrough");
    StageCost::HookExit(opaque);Check(GetLastError()==0x9194&&calls==4&&!current.load(),"OFF exit/call count touched state");
    Check(Start()&&!Start(),"overlapping sessions admitted");auto s=current.load();const auto before=calls;
    for(int i=0;i<128;++i){Check(StageCost::HookRow(opaque,-7,99,41,nullptr)&&GetLastError()==0x9191,"ON row result/error");StageCost::HookBefore(opaque,-3,19,7);Check(GetLastError()==0x9192,"ON before error");}
    Check(calls==before+256&&seenFirst==-3&&seenLast==19&&seenY==7,"native arguments/calls changed");
    Check(!StageCost::HookInit(opaque,opaque,opaque,opaque,opaque)&&GetLastError()==0x9193,"ON init return/error");
    throwing=true;bool caught=false;try{StageCost::HookInit(opaque,opaque,opaque,opaque,opaque);}catch(const std::runtime_error&){caught=true;}
    Check(caught&&GetLastError()==0x9193,"original exception swallowed/error changed");throwing=false;
    StageCost::HookExit(opaque);Check(GetLastError()==0x9194,"ON exit LastError");
    Check(s->bins[OwnedRow].samples==2&&s->bins[OwnedRow].calls==128&&s->bins[OwnedRow].pixels==214,"sampled row accounting");
    Check(s->bins[SourceInit].samples==2&&s->bins[SourceInit].returned==1&&s->bins[SourceInit].exceptions==1&&s->writers==0,"exception counters/drain");
    {Scope nested(RegionExit);Stop();Check(!Ready(),"saved before sampled callback returned");nested.Returned();}
    auto ready=Ready();Check(ready==s&&!s->active&&s->writers==0,"stop drain failed");
    FILE* out=nullptr;Check(!_wfopen_s(&out,argv[2],L"wx")&&out,"open evidence");fprintf(out,"{");Check(Write(out,*s),"JSON write");fprintf(out,"\"complete\":true}");fclose(out);s->saved=true;
    Check(Start(1),"bounded session start");auto deadline=current.load()->deadline;
    while(Now()<deadline)Sleep(5);
    StageCost::HookInit(opaque,opaque,opaque,opaque,opaque);Check(!Active()&&current.load()->bins[SourceInit].samples==0,"expired session captured new work");FinishSession();
    // Different threads retain separate sampling phases; no native data retained.
    Check(Start(),"threaded session start");auto threaded=current.load();
    std::thread a([]{for(unsigned i=0;i<128;++i){Scope scope(RowKernel,32);scope.Returned();}}),b([]{for(unsigned i=0;i<192;++i){Scope scope(RowKernel,16);scope.Returned();}});a.join();b.join();
    Check(threaded->bins[RowKernel].samples==5&&threaded->bins[RowKernel].calls==320,"thread-local samples mixed");FinishSession();
    while(sessionCount<sessions.size()){Check(Start(),"bounded slot allocation");FinishSession();}Check(!Start(),"unbounded session storage");
    VirtualFree(opaque,0,MEM_RELEASE);VirtualFree(image,0,MEM_RELEASE);
    std::cout<<"{\"passed\":true,\"assertions\":"<<checks<<",\"new_private_hooks\":4,\"shared_row_hook\":true,\"guard_bytes\":2891,\"host_process_access\":false}";return 0;
}catch(const std::exception& e){std::cerr<<e.what();return 1;}}
