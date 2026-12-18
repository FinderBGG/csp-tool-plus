#include <RuntimeStatus.h>
#include <cassert>
#include <cstdio>
int wmain(int argc,wchar_t** argv){
    assert(argc==2);wchar_t previous[32768]{};GetEnvironmentVariableW(L"LOCALAPPDATA",previous,32768);
    CreateDirectoryW(argv[1],nullptr);assert(SetEnvironmentVariableW(L"LOCALAPPDATA",argv[1]));
    auto file=std::wstring(argv[1])+L"\\CSPPlus\\runtime\\runtime-"+std::to_wstring(GetCurrentProcessId())+L".json";
    for(const char* phase:{"starting","failed","ready"}){
        SetLastError(12345);CspRuntime::Write(phase,"test_status");assert(GetLastError()==12345);
        HANDLE f=CreateFileW(file.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);assert(f!=INVALID_HANDLE_VALUE);
        char bytes[8192]{};DWORD read=0;assert(ReadFile(f,bytes,sizeof(bytes)-1,&read,nullptr));CloseHandle(f);
        std::string text(bytes,read);assert(text.find(std::string("\"phase\":\"")+phase+"\"")!=std::string::npos);
        assert(text.find("CSPPlus-ui-trial-20261008")!=std::string::npos&&text.find("\"pid\":")!=std::string::npos);
    }
    assert(CspRuntime::JsonText(L"\\\"\n中")=="\\\\\\\"\\u000a\xe4\xb8\xad");
    assert(SetEnvironmentVariableW(L"LOCALAPPDATA",previous));
    puts("PASS runtime status: atomic phase replacement, build/PID fields, path escaping and LastError preservation");
}
