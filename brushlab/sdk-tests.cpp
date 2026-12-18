#include "SdkAdapter.h"
#include "LayerDigestSdk.h"
#include "HostIdentity.h"
#include "Panel.h"
#include <cassert>
#include <string>
#include <cstdio>

namespace {
unsigned created=0,released=0,modules=0,shown=0,processCalls=0,nativeCalls=0;
bool allowed=true,failName=false,failAbort=false,failShow=false,inFilter=false,failNative=false;
TriglavPlugInInt processOutput=kTriglavPlugInFilterRunProcessResultExit;
HWND privateOwner=nullptr;
TriglavPlugInInt sdkVersion=1;
std::wstring wide(const char* v,TriglavPlugInInt n){std::wstring s;for(long i=0;i<n;++i)s+=static_cast<unsigned char>(v[i]);return s;}
TriglavPlugInInt Ascii(TriglavPlugInStringObject* out,const char* value,TriglavPlugInInt n){*out=reinterpret_cast<TriglavPlugInStringObject>(new std::wstring(wide(value,n)));++created;return 0;}
TriglavPlugInInt Unicode(TriglavPlugInStringObject* out,const TriglavPlugInUniChar* value,TriglavPlugInInt n){*out=reinterpret_cast<TriglavPlugInStringObject>(new std::wstring(reinterpret_cast<const wchar_t*>(value),n));++created;return 0;}
TriglavPlugInInt Release(TriglavPlugInStringObject value){delete reinterpret_cast<std::wstring*>(value);++released;return 0;}
TriglavPlugInInt Version(TriglavPlugInInt* value,TriglavPlugInHostObject){*value=sdkVersion;return 0;}
TriglavPlugInInt Id(TriglavPlugInHostObject,TriglavPlugInStringObject value){assert(*reinterpret_cast<std::wstring*>(value)==L"95cdfbff-055a-4b7b-9854-8426fa34323c");++modules;return 0;}
TriglavPlugInInt Kind(TriglavPlugInHostObject,TriglavPlugInInt value){assert(value==0);return 0;}
TriglavPlugInInt Category(TriglavPlugInHostObject,TriglavPlugInStringObject value,char){assert(*reinterpret_cast<std::wstring*>(value)==L"清漆层实验");return 0;}
TriglavPlugInInt Name(TriglavPlugInHostObject,TriglavPlugInStringObject value,char){assert(*reinterpret_cast<std::wstring*>(value)==L"笔刷性能测试");return failName?-1:0;}
TriglavPlugInInt Preview(TriglavPlugInHostObject,TriglavPlugInBool value){assert(!value);return 0;}
TriglavPlugInInt Blank(TriglavPlugInHostObject,TriglavPlugInBool value){assert(value);return 0;}
TriglavPlugInInt Targets(TriglavPlugInHostObject,const TriglavPlugInInt* values,TriglavPlugInInt n){assert(n==1&&*values==kTriglavPlugInFilterTargetKindRasterLayerRGBAlpha);return 0;}
TriglavPlugInInt Process(TriglavPlugInInt* out,TriglavPlugInHostObject,TriglavPlugInInt state){
    assert(inFilter&&!failNative&&nativeCalls>processCalls&&state==kTriglavPlugInFilterRunProcessStateAbort);++processCalls;*out=processOutput;return failAbort?-1:0;
}
}
namespace BrushLabHost {bool Allowed() noexcept{return allowed;}}
namespace BrushLabPanel {bool Show(HWND owner,bool) noexcept {
    assert(inFilter&&!failAbort&&processOutput==kTriglavPlugInFilterRunProcessResultExit&&processCalls>shown&&owner==privateOwner&&IsWindow(owner));
    DWORD pid=0;assert(GetWindowThreadProcessId(owner,&pid)==GetCurrentThreadId()&&pid==GetCurrentProcessId());
    ++shown;return !failShow;
} void Close() noexcept {}}
namespace BrushLabSdkTest {
HWND Owner() noexcept{return privateOwner;}
bool CancelNative(TriglavPlugInServer&) noexcept {assert(inFilter&&privateOwner);if(failNative)return false;++nativeCalls;return true;}
}
int main(){
    TriglavPlugInServer server{};void* data=nullptr;TriglavPlugInInt result=999;
    TriglavPluginCall(nullptr,&data,0x101,&server,nullptr);
    TriglavPluginCall(&result,nullptr,0x101,&server,nullptr);assert(result==-1);
    TriglavPluginCall(&result,&data,0x202,&server,nullptr);assert(result==-1&&!data&&!shown);
    assert(!BrushLabSdk::RegisterModule(server)&&!BrushLabSdk::RegisterFilter(server)&&!BrushLabSdk::AbortPixelTransaction(server));
    TriglavPlugInStringService strings{};strings.createWithAsciiStringProc=Ascii;strings.createWithUnicodeStringProc=Unicode;strings.releaseProc=Release;
    TriglavPlugInModuleInitializeRecord module{Version,Id,Kind};
    TriglavPlugInFilterInitializeRecord filter{Category,Name,Preview,Blank,Targets,nullptr,nullptr};
    TriglavPlugInFilterRunRecord run{};run.processProc=Process;
    int host=0;server.hostObject=reinterpret_cast<TriglavPlugInHostObject>(&host);server.serviceSuite.stringService=&strings;
    server.recordSuite.moduleInitializeRecord=&module;server.recordSuite.filterInitializeRecord=&filter;server.recordSuite.filterRunRecord=&run;
    allowed=false;
    TriglavPlugInServer zeroServer{};
    TriglavPluginCall(&result,&data,0x101,&zeroServer,nullptr);assert(result==-1&&!data&&!modules);
    TriglavPluginCall(&result,&data,0x101,&server,nullptr);assert(result==0&&!data&&!modules);
    TriglavPluginCall(&result,&data,0x201,&server,nullptr);assert(result==-1&&!data&&!modules);
    TriglavPluginCall(&result,&data,0x102,&server,nullptr);assert(result==0&&!data&&!modules);
    allowed=true;sdkVersion=0;TriglavPluginCall(&result,&data,0x101,&server,nullptr);assert(result==-1&&!data&&!modules);sdkVersion=1;
    TriglavPluginCall(&result,&data,0x101,&server,nullptr);assert(result==0&&data&&modules==1);
    TriglavPluginCall(&result,&data,0x101,&server,nullptr);assert(result==-1&&modules==1);
    failName=true;TriglavPluginCall(&result,&data,0x201,&server,nullptr);assert(result==-1&&created==released);failName=false;
    TriglavPluginCall(&result,&data,0x201,&server,nullptr);assert(result==0&&created==released);
    auto runFilter=[&](){inFilter=true;TriglavPluginCall(&result,&data,0x202,&server,nullptr);inFilter=false;assert(result==kTriglavPlugInCallResultFailed);};
    runFilter();assert(!shown&&!processCalls&&!nativeCalls); // Invalid owner never touches operation.
    privateOwner=CreateWindowExW(0,L"STATIC",L"Private hidden SDK owner",WS_OVERLAPPED,0,0,16,16,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);assert(privateOwner&&!IsWindowVisible(privateOwner));
    {
        using namespace BrushLabLayerDigest;
        assert(!Arm(nullptr,100) && Arm(privateOwner,100) && !Take(privateOwner,60100));
        assert(Arm(privateOwner,100) && !Take(nullptr,110) && !Take(privateOwner,120));
        assert(Arm(privateOwner,100) && Take(privateOwner,101) && !Take(privateOwner,102));
        Result a{}, b{};
        a.width=b.width=a.height=b.height=2;
        a.alpha=b.alpha=1;
        BYTE input[24]={9,0,8,7, 1,64,3,4, 77,77,77,77, 5,128,7,8, 0,255,2,3, 77,77,77,77};
        const BYTE expected[16]={0,0,0,0, 1,64,3,4, 5,128,7,8, 0,255,2,3};
        assert(HashRows(input,12,a) && HashRows(expected,8,b) && !memcmp(a.sha,b.sha,32) && a.visible==3 && b.visible==3);
        input[4]++;
        assert(HashRows(input,12,a) && memcmp(a.sha,b.sha,32) && !HashRows(input,7,a));
        a.alpha=4;assert(!HashRows(input,12,a));a.alpha=0;a.width=16385;assert(!HashRows(input,12,a));
        assert(Arm(privateOwner,GetTickCount64())); // Missing source service must not prevent later Abort.
    }
    failNative=true;runFilter();assert(!shown&&!processCalls&&!nativeCalls);failNative=false;
    failAbort=true;runFilter();assert(!shown&&processCalls==1);failAbort=false;
    processOutput=kTriglavPlugInFilterRunProcessResultContinue;runFilter();assert(!shown&&processCalls==2);
    processOutput=12345;runFilter();assert(!shown&&processCalls==3);
    processOutput=kTriglavPlugInFilterRunProcessResultExit;
    failShow=true;runFilter();assert(shown==1&&processCalls==4);failShow=false;
    runFilter();assert(shown==2&&processCalls==5&&nativeCalls==5);
    TriglavPluginCall(&result,&data,0x203,&server,nullptr);assert(result==0&&shown==2&&processCalls==5);
    TriglavPluginCall(&result,&data,0x102,&server,nullptr);assert(result==0&&!data&&shown==2&&processCalls==5);
    TriglavPluginCall(&result,&data,0x102,&server,nullptr);assert(result==0&&!data&&created==released);
    strings.releaseProc=nullptr;assert(!BrushLabSdk::RegisterModule(server)&&!BrushLabSdk::RegisterFilter(server));
    assert(DestroyWindow(privateOwner));privateOwner=nullptr;
    puts("PASS independent UUID/menu and SDK ownership; invalid owner/native validation/API failure/non-Exit refuse panel; native cancellation before exact Abort acknowledgement; no Start/End/canvas services; teardown releases only SDK instance; real host history acceptance remains separate");
}
