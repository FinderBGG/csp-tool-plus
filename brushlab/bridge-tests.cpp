#include "OwnedBridge.h"
#include "OwnedBridgeProfile.h"
#include "MinHook.h"
#include <intrin.h>
#include <cstdio>
#include <random>
#include <fstream>
#include <filesystem>
#include <iostream>
#include "OwnedBridgeRuntime.inc"
using namespace BrushLabBridge;
static unsigned checks=0;
static void Check(bool yes,const char* why){++checks;if(!yes)throw std::runtime_error(why);}
static bool Equal(const std::vector<Pixel>& a,const std::vector<Pixel>& b){return a.size()==b.size()&&!memcmp(a.data(),b.data(),a.size()*sizeof(Pixel));}
static unsigned originalCalls=0;static bool originalResult=false;static const Job* seenJob=nullptr;static void* seenWorker=nullptr;static unsigned seenBudget=0;
__declspec(noinline) static bool Original(void* worker,const Job& job,std::vector<Pixel>& out,unsigned budget){
    ++originalCalls;seenWorker=worker;seenJob=&job;seenBudget=budget;
    if(originalResult)out={{7,8},{9,10}};SetLastError(0x8922);return originalResult;
}
static WorkerFunction abiOriginal=nullptr;
__declspec(noinline) static bool AbiHook(void* w,const Job& j,std::vector<Pixel>& o,unsigned b){return abiOriginal(w,j,o,b);}
static Job Fixture(size_t rows=32,size_t width=256){
    Job j;std::mt19937 rng(892026);j.tip.resize(128*128);j.paper.resize(64*64);
    for(auto& p:j.tip)p=rng()&65535;for(auto& p:j.paper)p=rng()&255;
    for(size_t i=0;i<rows;++i){BrushGpuCompute::Row r{};r.geometry[0]=unsigned(i*width);r.geometry[1]=unsigned(width);r.geometry[2]=r.geometry[3]=128;
        r.flags[0]=r.flags[1]=1;r.origin[0]=r.origin[1]=16384;r.origin[2]=r.origin[3]=32768;
        r.step[0]=r.step[2]=8192;r.step[1]=r.step[3]=2048;
        r.ink[0]=30000;r.ink[1]=32768;r.ink[2]=unsigned(i%2);r.ink[3]=1;
        r.colors[0]=0xff2e2e;r.colors[1]=0xffffff;r.colors[2]=256;r.colors[3]=unsigned(i%2);
        r.paper[0]=r.paper[1]=64;r.paper[2]=-13;r.paper[3]=7;r.affine[0]=0x80000000u;r.affine[2]=0x40000000u;
        r.location[0]=-100;r.location[1]=int(i)-80;j.rows.push_back(r);
    }
    j.before.resize(rows*width);for(auto& p:j.before)p={rng()%32769,rng()};return j;
}
static ScalarFunction nativeScalar=nullptr;
static State* cancelling=nullptr;
static Pixel CancelScalar(const Job& j,const BrushGpuCompute::Row& r,size_t x,Pixel p){cancelling->Enable(false);return nativeScalar(j,r,x,p);}
static Pixel BadScalar(const Job&,const BrushGpuCompute::Row&,size_t,Pixel){return {0xf1234,0};}
static bool referenceThrow=false;static unsigned referenceCount=0;
static void ControlledReference(void*,const Job&,std::vector<Pixel>& out){++referenceCount;SetLastError(0x9042);if(referenceThrow)throw std::runtime_error("controlled reference throw");out={{8,9}};}
static std::vector<Pixel> Reference(const Job& j){std::vector<Pixel> o(j.before.size());for(const auto& r:j.rows)for(size_t x=0;x<r.geometry[1];++x)o[r.geometry[0]+x]=nativeScalar(j,r,x,j.before[r.geometry[0]+x]);return o;}
static void PlaneOwnership(){
    using R=BrushLabOwned::Resources;auto a=Fixture();R::CopyStats copied;
    auto first=R::Refresh(8,1,a.tip,a.paper,{},&copied);auto retainedTip=first->Input().tip.data(),retainedPaper=first->Input().paper.data();
    Check(copied.tipBytes==a.tip.size()*4&&copied.paperBytes==a.paper.size()*4,"initial plane copy counts");
    auto equal=R::Refresh(8,2,a.tip,a.paper,first,&copied);Check(equal==first&&!copied.tipBytes&&!copied.paperBytes&&copied.tipReused&&copied.paperReused,"full equality reuse");
    auto b=a;b.tip[0]^=1;auto tipChanged=R::Refresh(8,2,b.tip,b.paper,first,&copied);
    Check(tipChanged!=first&&tipChanged->Input().tip.data()!=retainedTip&&tipChanged->Input().paper.data()==retainedPaper,"one-plane mutation aliases/recopies paper");
    Check(first->Input().tip[0]==a.tip[0]&&tipChanged->Input().tip[0]==b.tip[0]&&copied.tipBytes==a.tip.size()*4&&!copied.paperBytes,"old in-flight plane was changed");
    auto c=b;c.paper.back()^=1;auto paperChanged=R::Refresh(8,3,c.tip,c.paper,tipChanged,&copied);
    Check(paperChanged->Input().tip.data()==tipChanged->Input().tip.data()&&paperChanged->Input().paper.data()!=retainedPaper,"paper-only refresh ownership");
    Check(first->Input().paper.back()==a.paper.back()&&!copied.tipBytes&&copied.paperBytes==a.paper.size()*4,"paper old version/copy count");
    auto changedIdentity=R::Refresh(9,1,c.tip,c.paper,paperChanged,&copied);Check(changedIdentity!=paperChanged&&changedIdentity->Identity()==9&&changedIdentity->Revision()==1,"identity lost on equal content");
    auto command=BrushLabOwned::Command::Copy(first,a.rows,a.before,{1,1,1,1},0);auto reference=Reference(a);
    // Both cache replacements and original vector mutations occur while this
    // task retains its old immutable resource, exercising resource lifetime.
    BrushLabOwned::CpuPool pool({2,2,4096,2048});auto task=pool.Submit(command);
    a.tip.assign(a.tip.size(),0);a.paper.assign(a.paper.size(),0);a.before.assign(a.before.size(),{});a.rows[0].ink[0]=0;
    first.reset();equal.reset();tipChanged.reset();paperChanged.reset();
    Check(task.admission==BrushLabOwned::Admission::Accepted&&task.ticket->Wait(std::chrono::seconds(1)),"retained resource task failed");
    std::vector<Pixel> out;BrushLabOwned::PublicationCursor cursor(command->Stamp(),0);Check(cursor.Take(*task.ticket,out)&&Equal(out,reference),"in-flight snapshot used changed storage");
    auto bad=c;bad.tip.back()=65536;bool rejected=false;try{R::Refresh(9,2,bad.tip,bad.paper,changedIdentity);}catch(const std::invalid_argument&){rejected=true;}Check(rejected,"changed tip validation omitted");
    bad=c;bad.paper.back()=256;rejected=false;try{R::Refresh(9,2,bad.tip,bad.paper,changedIdentity);}catch(const std::invalid_argument&){rejected=true;}Check(rejected,"changed paper validation omitted");
}
static void Contracts(const wchar_t* directory){
    PlaneOwnership();
    auto j=Fixture();std::vector<Pixel> out{{55,66}},sentinel=out;
    State s;auto page=VirtualAlloc(nullptr,4096,MEM_COMMIT|MEM_RESERVE,PAGE_NOACCESS);Check(page!=nullptr,"private noaccess allocation");
    const Job& invalid=*static_cast<Job*>(page);originalResult=false;originalCalls=0;
    Check(!s.Dispatch(Original,nullptr,true,page,invalid,out,750)&&originalCalls==1&&GetLastError()==0x8922,"disabled passthrough");
    s.Enable(true);Check(!s.Dispatch(Original,nullptr,false,page,invalid,out,312)&&originalCalls==2&&seenJob==&invalid&&seenWorker==page&&seenBudget==312,"foreign passthrough");
    Check(s.counts.calls==0&&Equal(out,sentinel),"passthrough touched counters/output");
    {State observation;OwnedBridge::state=&observation;OwnedBridge::referenceOriginal=ControlledReference;
        OwnedBridge::ReferenceHook(page,invalid,out);Check(referenceCount==1&&GetLastError()==0x9042&&observation.counts.ReferenceCost().calls==0,"reference OFF touched data/clocks");
        observation.Enable(true);OwnedBridge::ReferenceHook(page,j,out);
        Check(referenceCount==2&&GetLastError()==0x9042&&observation.counts.ReferenceCost().calls==1&&observation.counts.nativeReferencePixels==j.before.size()&&observation.counts.nativeSizeCalls[4]==1,"reference counters/LastError");
        referenceThrow=true;bool caught=false;try{OwnedBridge::ReferenceHook(page,invalid,out);}catch(const std::runtime_error&){caught=true;}
        Check(caught&&referenceCount==3&&GetLastError()==0x9042&&observation.counts.nativeReferenceErrors==1&&observation.counts.ReferenceCost().calls==2,"reference exception read invalid Job or swallowed");
        referenceThrow=false;OwnedBridge::state=nullptr;out=sentinel;
    }
    originalResult=true;Check(s.Dispatch(Original,nativeScalar,true,page,j,out,750)&&s.counts.gpuSucceeded==1&&out.size()==2&&out[0].alpha==7&&GetLastError()==0x8922,"GPU success changed");
    originalResult=false;out=sentinel;
    auto tiny=Fixture(1,16);State cool;cool.Enable(true);originalCalls=0;
    for(int i=0;i<4;++i){SetLastError(0x7181);Check(!cool.Dispatch(Original,nativeScalar,true,page,tiny,out,750),"tiny CPU admitted");Check(GetLastError()==(i<3?0x8922:0x7181),"LastError not preserved");}
    Check(originalCalls==3&&cool.counts.gpuRefused==3&&cool.counts.gpuCooldownSkipped==1,"GPU cooldown counters");
    Check(Equal(out,sentinel),"decline changed output");
    // Exercise real two-worker configuration. A missed deadline is a legitimate
    // refusal, never permission for later publication. Repeated independent
    // inputs here test both branches, not a performance acceptance gate.
    unsigned accepted=0;const auto reference=Reference(j);
    for(int i=0;i<12;++i){
        out=i%2?sentinel:std::vector<Pixel>{};const auto beforeOutput=out;out.reserve(65536);
        const auto previousStorage=out.data();const auto previousPixels=s.counts.cpuPixels.load();
        bool ok=s.CpuAfterRefusal(j,out,nativeScalar);
        if(ok){++accepted;Check(Equal(out,reference),"CPU differs from exact R67 machine code");
            Check(out.data()!=previousStorage,"owner copied instead of transferring storage");
            Check(s.counts.cpuPixels==previousPixels+reference.size(),"published pixel count read swapped-away output");
        }else {Sleep(10);Check(Equal(out,beforeOutput),"late CPU publication");
            Check(s.counts.cpuPixels==previousPixels,"refused output counted as published");}
    }
    Check(accepted>0&&s.counts.resourceHits>0,"no CPU/cache coverage");
    auto changed=j;changed.tip[0]^=1;s.CpuAfterRefusal(changed,out,nativeScalar);Check(s.counts.resourceCopies==2,"same-size resource mutation reused");
    auto malformed=j;malformed.rows[1].geometry[0]--;out=sentinel;Check(!s.CpuAfterRefusal(malformed,out,nativeScalar)&&Equal(out,sentinel),"overlap admitted");
    auto huge=Fixture(257,256);Check(!s.CpuAfterRefusal(huge,out,nativeScalar)&&Equal(out,sentinel),"oversize admitted");
    State cancelled;cancelled.Enable(true);cancelling=&cancelled;out=sentinel;
    for(int i=0;i<8&&cancelled.active.load();++i)cancelled.CpuAfterRefusal(j,out,CancelScalar);
    Check(!cancelled.active.load()&&cancelled.counts.cpuSucceeded==0&&Equal(out,sentinel),"disable during completion published");
    State bad;bad.Enable(true);out=sentinel;for(int i=0;i<8&&bad.active.load();++i)bad.CpuAfterRefusal(j,out,BadScalar);
    Check(!bad.active.load()&&bad.counts.mismatches==1&&Equal(out,sentinel),"scalar mismatch not locked off");
    s.RequestSnapshots();auto shortJob=Fixture(2,16);s.CaptureReference(shortJob,Reference(shortJob));Check(s.Captured()==1,"small snapshot missing");
    s.CaptureReference(shortJob,Reference(shortJob));Check(s.Captured()==1,"small snapshot consumed large slot");
    s.CaptureReference(j,reference);Check(s.Captured()==2,"large snapshot missing");
    Check(s.Save(directory),"snapshot save");s.CaptureReference(j,reference);Check(s.Captured()==2,"snapshot limit exceeded");
    s.Enable(false);s.RequestSnapshots();s.CaptureReference(j,reference);Check(s.Captured()==0,"disabled snapshot read");
    Check(s.counts.cpuAttempts==15&&s.counts.outputSwaps==s.counts.cpuSucceeded,"CPU all-attempt/swap accounting");
    Check(s.counts.allCpuTicks>=s.counts.resourceTicks+s.counts.commandTicks+s.counts.submitTicks+s.counts.waitTicks+s.counts.checkTicks+s.counts.publishTicks,"CPU stages overlap/exceed total");
    Check(s.counts.maxCpuTicks>0&&s.counts.paperPlaneReuses>0,"all-attempt/copy telemetry missing");
    VirtualFree(page,0,MEM_RELEASE);
    std::cout<<"{\"passed\":true,\"assertions\":"<<checks<<",\"cpu_accepted\":"<<accepted<<",\"cpu_timeouts\":"<<s.counts.timeouts<<",\"native_scalar_machine_code\":true}";
}
int wmain(int argc,wchar_t** argv){try{
    Check(argc==3,"usage image destination");std::ifstream in(argv[1],std::ios::binary|std::ios::ate);Check(bool(in),"mapped image open");size_t size=size_t(in.tellg());in.seekg(0);
    auto image=static_cast<uint8_t*>(VirtualAlloc(nullptr,size,MEM_COMMIT|MEM_RESERVE,PAGE_EXECUTE_READWRITE));Check(image!=nullptr,"image allocation");in.read(reinterpret_cast<char*>(image),size);Check(bool(in),"image read");
    uintptr_t base=reinterpret_cast<uintptr_t>(image);Check(BrushLabOwnedProfile::Verify(base),"exact profile rejected");
    for(const auto& g:BrushLabOwnedProfile::Guards)for(size_t i=0;i<g.size;++i){image[g.rva+i]^=1;Check(!BrushLabOwnedProfile::Verify(base),"guard mutation accepted");image[g.rva+i]^=1;}
    Check(!BrushLabOwnedProfile::Verify(0)&&!BrushLabOwnedProfile::Verify(1),"invalid profile accepted");
    nativeScalar=reinterpret_cast<ScalarFunction>(base+BrushLabOwnedProfile::Scalar);
    Check(MH_Initialize()==MH_OK,"MinHook initialize");Check(OwnedBridge::Install(base)&&OwnedBridge::Owned(),"two exact hooks not owned");
    auto relay=image+BrushLabOwnedProfile::WorkerTry;relay[0]^=1;Check(!OwnedBridge::Owned(),"hook alteration accepted");relay[0]^=1;Check(OwnedBridge::Owned(),"hook restoration not owned");
    Check(MH_CreateHook(reinterpret_cast<void*>(Original),reinterpret_cast<void*>(AbiHook),reinterpret_cast<void**>(&abiOriginal))==MH_OK,"ABI create");
    Check(MH_EnableHook(reinterpret_cast<void*>(Original))==MH_OK,"ABI enable");auto j=Fixture(1,16);std::vector<Pixel> result;originalResult=true;auto call=static_cast<WorkerFunction>(Original);
    Check(call(image,j,result,911)&&seenWorker==image&&seenJob==&j&&seenBudget==911&&result[1].rgb==10&&GetLastError()==0x8922,"ABI hook argument/result");
    Check(MH_DisableHook(MH_ALL_HOOKS)==MH_OK,"disable hooks");Check(BrushLabOwnedProfile::Verify(base),"MinHook failed restore exact bytes");Check(MH_Uninitialize()==MH_OK,"MinHook uninitialize");
    delete OwnedBridge::state.exchange(nullptr);Contracts(argv[2]);VirtualFree(image,0,MEM_RELEASE);return 0;
}catch(const std::exception& e){fprintf(stderr,"FAIL %s after %u checks\n",e.what(),checks);return 1;}}
