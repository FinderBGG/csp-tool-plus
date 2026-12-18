#include "Lifecycle.h"
#include <windows.h>
#include <cstdio>
#include <cwchar>
#include <string>

namespace BrushLabLifecycle {
void Record(const char* event, bool success, long sdkResult) noexcept {
    const auto savedError=GetLastError();
    try{
        constexpr DWORD MaxPathChars=32768;
        std::wstring root(MaxPathChars,L'\0');
#ifdef BRUSHLAB_SDK_MOCK
        const auto size=GetEnvironmentVariableW(L"BRUSHLAB_TEST_OUTPUT",root.data(),MaxPathChars);
        constexpr char evidence[]="sdk_mock";
        constexpr char hostGate[]="mock";
#else
        const auto size=GetEnvironmentVariableW(L"LOCALAPPDATA",root.data(),MaxPathChars);
        constexpr char evidence[]="real_sdk";
        constexpr char hostGate[]="exact_exe_sha256";
#endif
        if(size&&size<MaxPathChars-100){
            root.resize(size);
#ifndef BRUSHLAB_SDK_MOCK
            root+=L"\\CSPBrushLab";CreateDirectoryW(root.c_str(),nullptr);
#endif
            wchar_t suffix[64]{};swprintf_s(suffix,L"\\lifecycle-%lu.jsonl",GetCurrentProcessId());
            const std::wstring path=root+suffix;
            SYSTEMTIME now{};GetSystemTime(&now);char line[1024]{};
            const auto length=sprintf_s(line,
                "{\"event\":\"%s\",\"success\":%s,\"sdk_result\":%ld,\"pid\":%lu,"
                "\"uuid\":\"95cdfbff-055a-4b7b-9854-8426fa34323c\",\"version\":\"0.149.0\","
                "\"candidate\":\"R219\",\"evidence_kind\":\"%s\",\"host_gate\":\"%s\","
                "\"hooks_verified\":false,\"utc\":\"%04u-%02u-%02uT%02u:%02u:%02u.%03uZ\"}\n",
                event,success?"true":"false",sdkResult,GetCurrentProcessId(),evidence,hostGate,
                now.wYear,now.wMonth,now.wDay,now.wHour,now.wMinute,now.wSecond,now.wMilliseconds);
            if(length>0){
                const auto file=CreateFileW(path.c_str(),FILE_APPEND_DATA,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
                if(file!=INVALID_HANDLE_VALUE){DWORD written=0;WriteFile(file,line,static_cast<DWORD>(length),&written,nullptr);CloseHandle(file);}
            }
        }
    }catch(...){}
    SetLastError(savedError);
}
}
