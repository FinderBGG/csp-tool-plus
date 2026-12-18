#pragma once
#include <windows.h>
#include <string>
#include <cstdio>
// A per-process startup receipt lets the installer distinguish this launch
// from old log lines. No paths or data leave this computer.
namespace CspRuntime {
inline std::string JsonText(const wchar_t* text){
    int n=WideCharToMultiByte(CP_UTF8,0,text,-1,nullptr,0,nullptr,nullptr);if(n<1)return "";
    std::string utf8(n,'\0');WideCharToMultiByte(CP_UTF8,0,text,-1,&utf8[0],n,nullptr,nullptr);utf8.resize(n-1);
    std::string out;for(unsigned char c:utf8){if(c=='\\'||c=='"'){out+='\\';out+=c;}else if(c<32){char escaped[7];sprintf_s(escaped,"\\u%04x",c);out+=escaped;}else out+=c;}return out;
}
inline void Write(const char* phase,const char* reason){
    DWORD saved=GetLastError();
    try{
        wchar_t local[32768]{},exe[32768]{};DWORD n=GetEnvironmentVariableW(L"LOCALAPPDATA",local,32768);
        DWORD e=GetModuleFileNameW(nullptr,exe,32768);if(!n||n>=32768||!e||e>=32768){SetLastError(saved);return;}
        std::wstring dir=std::wstring(local)+L"\\CSPPlus";CreateDirectoryW(dir.c_str(),nullptr);dir+=L"\\runtime";CreateDirectoryW(dir.c_str(),nullptr);
        auto file=dir+L"\\runtime-"+std::to_wstring(GetCurrentProcessId())+L".json",temp=file+L".tmp";
        SYSTEMTIME t;GetSystemTime(&t);char utc[40];sprintf_s(utc,"%04u-%02u-%02uT%02u:%02u:%02u.%03uZ",t.wYear,t.wMonth,t.wDay,t.wHour,t.wMinute,t.wSecond,t.wMilliseconds);
        std::string json="{\"build\":\"CSPPlus-ui-trial-20261008\",\"pid\":"+std::to_string(GetCurrentProcessId())+",\"exe\":\""+JsonText(exe)+"\",\"utc\":\""+utc+"\",\"phase\":\""+phase+"\",\"reason\":\""+reason+"\"}";
        HANDLE f=CreateFileW(temp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(f!=INVALID_HANDLE_VALUE){DWORD written=0;bool ok=WriteFile(f,json.data(),static_cast<DWORD>(json.size()),&written,nullptr)&&written==json.size();CloseHandle(f);
            if(ok)MoveFileExW(temp.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH);else DeleteFileW(temp.c_str());}
    }catch(...){}
    SetLastError(saved);
}
}
