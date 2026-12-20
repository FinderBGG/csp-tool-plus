#include <RuntimeStatus.h>
#include "TestAssert.h"
#include <cstdio>
int wmain(int argc,wchar_t** argv){
    CSPPLUS_REQUIRE(argc==2);wchar_t previous[32768]{};GetEnvironmentVariableW(L"LOCALAPPDATA",previous,32768);
    CreateDirectoryW(argv[1],nullptr);{ const bool _csp_ok = static_cast<bool>(SetEnvironmentVariableW(L"LOCALAPPDATA",argv[1])); CSPPLUS_REQUIRE_MSG(_csp_ok, "SetEnvironmentVariableW(L\"LOCALAPPDATA\",argv[1])"); }
    auto file=std::wstring(argv[1])+L"\\CSPPlus\\runtime\\runtime-"+std::to_wstring(GetCurrentProcessId())+L".json";
    for(const char* phase:{"starting","failed","ready"}){
        SetLastError(12345);CspRuntime::Write(phase,"test_status");CSPPLUS_REQUIRE(GetLastError()==12345);
        HANDLE f=CreateFileW(file.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);CSPPLUS_REQUIRE(f!=INVALID_HANDLE_VALUE);
        char bytes[8192]{};DWORD read=0;{ const bool _csp_ok = static_cast<bool>(ReadFile(f,bytes,sizeof(bytes)-1,&read,nullptr)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ReadFile(f,bytes,sizeof(bytes)-1,&read,nullptr)"); }CloseHandle(f);
        std::string text(bytes,read);CSPPLUS_REQUIRE(text.find(std::string("\"phase\":\"")+phase+"\"")!=std::string::npos);
        CSPPLUS_REQUIRE(text.find("CSPPlus-ui-trial-20261008")!=std::string::npos&&text.find("\"pid\":")!=std::string::npos);
    }
    CSPPLUS_REQUIRE(CspRuntime::JsonText(L"\\\"\n中")=="\\\\\\\"\\u000a\xe4\xb8\xad");
    { const bool _csp_ok = static_cast<bool>(SetEnvironmentVariableW(L"LOCALAPPDATA",previous)); CSPPLUS_REQUIRE_MSG(_csp_ok, "SetEnvironmentVariableW(L\"LOCALAPPDATA\",previous)"); }
    puts("PASS runtime status: atomic phase replacement, build/PID fields, path escaping and LastError preservation");
}
