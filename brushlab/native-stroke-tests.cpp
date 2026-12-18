#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>
#include <string>
#include "NativeStrokeObserve.h"
namespace PrivateClock {
unsigned calls=0;
BOOL WINAPI Counter(LARGE_INTEGER* x){++calls;x->QuadPart=calls*11;SetLastError(909);return TRUE;}
}
#define QueryPerformanceCounter PrivateClock::Counter
#include "NativeStrokeObserve.cpp"
#undef QueryPerformanceCounter
using namespace BrushLabNativeStroke;
namespace {
unsigned checks=0,consumeCalls=0,releaseCalls=0,behavior=0;
void Check(bool value){++checks;if(!value){printf("failed %u\n",checks);fflush(stdout);abort();}}
alignas(16) uint8_t stroke[0x160]{};
P::Sample sample{};P::Rect rect{1,2,3,4};
constexpr DWORD Raised=0xe0429696;
template<class T>void Put(size_t offset,T v){memcpy(stroke+offset,&v,sizeof v);}
void Prepare(){Put(0,base+P::StrokeVtable);Put<uintptr_t>(0x18,0x12345678);Put<uintptr_t>(0x20,0x24681357);}
void NativeConsume(void* self,const void* point,double scalar,void* output){
    ++consumeCalls;Check(self==stroke&&point==&sample&&scalar==0.625&&output==&rect);Check(GetLastError()==777);
    if(behavior==1){SetLastError(884);RaiseException(Raised,0,0,nullptr);}
    if(behavior==2){behavior=0;Check(BeginInput(202,0x201));SetLastError(777);HookConsume(self,point,scalar,output);EndInput(true);}
    if(behavior==3){SetEnabled(false,GetCurrentThreadId());Check(!WriteEvidence(L"."));}
    rect={10,20,30,40};SetLastError(888);
}
void* NativeRelease(void* self,void* output){
    ++releaseCalls;Check(self==stroke&&output==&rect&&GetLastError()==777);
    if(behavior==4){SetLastError(885);RaiseException(Raised,0,0,nullptr);}
    Put<uintptr_t>(0x18,0);Put<uintptr_t>(0x20,0);rect={50,60,70,80};SetLastError(889);return reinterpret_cast<void*>(0x13579);
}
bool ExceptionConsume(){__try {SetLastError(777);HookConsume(stroke,&sample,0.625,&rect);}__except(GetExceptionCode()==Raised?EXCEPTION_EXECUTE_HANDLER:EXCEPTION_CONTINUE_SEARCH){return true;}return false;}
bool ExceptionRelease(){__try {SetLastError(777);HookRelease(stroke,&rect);}__except(GetExceptionCode()==Raised?EXCEPTION_EXECUTE_HANDLER:EXCEPTION_CONTINUE_SEARCH){return true;}return false;}
void Invoke(){SetLastError(777);HookConsume(stroke,&sample,0.625,&rect);}
void Save(const wchar_t* folder){Check(SetEnabled(false,GetCurrentThreadId()));Check(WriteEvidence(folder));Check(Status().saved);}
}
int wmain(int argc,wchar_t** argv){
    Check(argc==2);
    // Exact guard and real MinHook ownership/restore checks in private memory.
    // Native code bytes are never executed; these are not CSP host callbacks.
    auto* mapping=static_cast<uint8_t*>(VirtualAlloc(nullptr,0x5cc5000,MEM_RESERVE|MEM_COMMIT,PAGE_EXECUTE_READWRITE));Check(mapping!=nullptr);
    const auto mapped=reinterpret_cast<uintptr_t>(mapping);
    for(const auto& g:P::Guards)memcpy(mapping+g.rva,g.bytes,g.size);
    *reinterpret_cast<uintptr_t*>(mapping+P::StrokeVtable)=mapped+P::Destructor;
    Check(P::Verify(mapped));unsigned guardNegatives=0;
    for(const auto& g:P::Guards)for(size_t i=0;i<g.size;++i){mapping[g.rva+i]^=1;Check(!P::Verify(mapped));mapping[g.rva+i]^=1;++guardNegatives;}
    *reinterpret_cast<uintptr_t*>(mapping+P::StrokeVtable)=mapped+P::Destructor+1;Check(!P::Verify(mapped));*reinterpret_cast<uintptr_t*>(mapping+P::StrokeVtable)=mapped+P::Destructor;
    Check(MH_Initialize()==MH_OK);Check(Install(mapped)&&Owned());Check(Install(mapped));Check(!Install(mapped+1));
    mapping[P::Consume+40]^=1;Check(!Owned());mapping[P::Consume+40]^=1;
    Check(MH_DisableHook(MH_ALL_HOOKS)==MH_OK);Check(P::Verify(mapped));Check(MH_Uninitialize()==MH_OK);Check(VirtualFree(mapping,0,MEM_RELEASE)!=FALSE);
    installed=false;attempted=false;base=0;Check(guardNegatives==2416);
    base=0x140000000;installed=true;consumeOriginal=NativeConsume;releaseOriginal=NativeRelease;Prepare();
    for(unsigned i=0;i<10;++i)sample.values[i]=double(i)/7;sample.flags=0x13579;sample.extra=0x98765432;
    // Disabled hook preserves the actual four-register ABI and LastError and
    // has no QPC, record reservation or sample copy.
    SetLastError(777);HookConsume(stroke,&sample,0.625,&rect);Check(GetLastError()==888&&PrivateClock::calls==0&&Status().records==0);
    SetLastError(777);Check(HookRelease(stroke,&rect)==reinterpret_cast<void*>(0x13579));Check(GetLastError()==889&&PrivateClock::calls==0);Prepare();
    Check(!BeginInput(1,0x201));Check(!SetEnabled(true,0));Check(SetEnabled(true,GetCurrentThreadId()));
    Invoke();Check(Status().noInputScope==1&&Status().records==0);
    SetLastError(777);Check(BeginInput(101,0x201));Check(GetLastError()==777);Invoke();Check(GetLastError()==888);
    Check(records[1].sequence==101&&records[1].kind==Consume&&records[1].flags==(SampleRead|PreStateRead|PostStateRead|OriginalCompleted|ExpectedType|PreRectRead|PostRectRead));
    Check(!memcmp(&records[1].sample,&sample,sizeof sample));Check(records[1].scale==0.625&&records[1].afterRect.left==10);
    EndInput(true);Check(GetLastError()==888&&Status().consumeReturned==1&&Status().inputsReturned==1);
    // Nested input scopes restore the outer source sequence.
    Check(BeginInput(201,0x200));behavior=2;Invoke();Check(GetLastError()==888);Invoke();EndInput(true);
    Check(records[4].sequence==201&&records[6].sequence==202&&records[8].sequence==201&&frameCount==0);
    // A true SEH from native code passes through and both scopes can drain.
    Check(BeginInput(301,0x200));behavior=1;Check(ExceptionConsume());Check(GetLastError()==884);behavior=0;EndInput(false);
    Check(Status().consumeAbnormal==1&&Status().inputsAbnormal==1&&!Status().observersInFlight&&!Status().inputsInFlight);
    // Release retains its actual pointer return and proves nonzero -> zero.
    Prepare();Check(BeginInput(401,0x202));SetLastError(777);Check(HookRelease(stroke,&rect)==reinterpret_cast<void*>(0x13579));Check(GetLastError()==889);EndInput(true);
    Check(Status().resourcesCleared==1);const auto cleared=Status().resourcesCleared;
    Check(BeginInput(402,0x202));SetLastError(777);HookRelease(stroke,&rect);EndInput(true);Check(Status().resourcesCleared==cleared);
    Prepare();Check(BeginInput(403,0x202));behavior=4;Check(ExceptionRelease());Check(GetLastError()==885);behavior=0;EndInput(false);Check(Status().releaseAbnormal==1);
    // Wrong owner, unknown type, absent scope never change native delegation.
    std::thread other([]{Check(!BeginInput(500,0x200));Invoke();});other.join();Check(Status().wrongThread==2);
    Put<uintptr_t>(0,0x123);Check(BeginInput(501,0x200));Invoke();EndInput(true);Check(Status().unexpectedType==1);Prepare();
    Check(BeginInput(502,0x200));behavior=3;Invoke();behavior=0;Check(!Status().enabled&&!Status().drained&&Status().disabledWithWork==1);EndInput(true);Check(Status().drained);
    Check(!SetEnabled(true,GetCurrentThreadId()));Save(argv[1]);
    // Bounded scope nesting: overflow remains paired but suppresses observation.
    Check(SetEnabled(true,GetCurrentThreadId()));for(unsigned i=0;i<ScopeCapacity;++i)Check(BeginInput(1000+i,0x200));Check(BeginInput(9999,0x200));const auto beforeOverflowCall=Status().consumeEntered;Invoke();Check(Status().consumeEntered==beforeOverflowCall);EndInput(true);
    for(unsigned i=0;i<ScopeCapacity;++i)EndInput(true);Check(Status().scopeOverflow==1&&!Status().inputsInFlight);Save(argv[1]);
    // Capacity does not wrap or replace the prefix. Native calls still run.
    Check(SetEnabled(true,GetCurrentThreadId()));Check(BeginInput(600,0x200));
    for(unsigned i=0;i<Capacity+3;++i)Invoke();EndInput(true);
    Check(Status().records==Capacity&&Status().overflow==5&&records[0].sequence==600&&records[0].kind==InputBegin);
    Check(Status().consumeEntered==Capacity+3&&Status().consumeReturned==Capacity+3);Save(argv[1]);
    const auto qpc=PrivateClock::calls;Invoke();Check(PrivateClock::calls==qpc);Check(Status().drained);
    printf("{\"passed\":true,\"checks\":%u,\"consume_calls\":%u,\"release_calls\":%u,\"fake_native_only\":true,\"host_control\":false}\n",checks,consumeCalls,releaseCalls);
}


