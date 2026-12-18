#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>
#include <bcrypt.h>
#include <conio.h>
#include <array>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <vector>
#include "bridge/csp_snapshot.h"
namespace {
struct Handle {
    HANDLE value;
    explicit Handle(HANDLE handle):value(handle){}
    Handle(const Handle&)=delete;
    Handle& operator=(const Handle&)=delete;
    ~Handle(){if(value&&value!=INVALID_HANDLE_VALUE)CloseHandle(value);}
    explicit operator bool()const{return value&&value!=INVALID_HANDLE_VALUE;}
};
std::string hash_file(const std::filesystem::path& path){
    std::ifstream f(path,std::ios::binary);if(!f)throw std::runtime_error("Cannot read host file");
    BCRYPT_ALG_HANDLE alg{};BCRYPT_HASH_HANDLE hash{};
    if(BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0)throw std::runtime_error("SHA256 unavailable");
    auto close=[&]{if(hash)BCryptDestroyHash(hash);BCryptCloseAlgorithmProvider(alg,0);};
    if(BCryptCreateHash(alg,&hash,nullptr,0,nullptr,0,0)<0){close();throw std::runtime_error("SHA256 init failed");}
    std::array<unsigned char,65536> buf{};
    while(f){f.read(reinterpret_cast<char*>(buf.data()),buf.size());auto n=f.gcount();
        if(n&&BCryptHashData(hash,buf.data(),static_cast<ULONG>(n),0)<0){close();throw std::runtime_error("SHA256 update failed");}}
    std::array<unsigned char,32> digest{};
    if(f.bad()||BCryptFinishHash(hash,digest.data(),static_cast<ULONG>(digest.size()),0)<0){close();throw std::runtime_error("SHA256 finish failed");}
    close();std::ostringstream s;s<<std::hex<<std::setfill('0');for(auto c:digest)s<<std::setw(2)<<unsigned(c);return s.str();
}
template<class T>T read(HANDLE process,std::uintptr_t address){
    T out{};SIZE_T done=0;
    if(!ReadProcessMemory(process,reinterpret_cast<const void*>(address),&out,sizeof out,&done)||done!=sizeof out)
        throw std::runtime_error("ReadProcessMemory failed; no write was attempted");
    return out;
}
DWORD find_csp(){
    Handle snapshot{CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0)};if(!snapshot)throw std::runtime_error("Process enumeration failed");
    PROCESSENTRY32W e{};e.dwSize=sizeof e;std::vector<DWORD> ids;
    if(Process32FirstW(snapshot.value,&e))do{if(_wcsicmp(e.szExeFile,L"CLIPStudioPaint.exe")==0)ids.push_back(e.th32ProcessID);}while(Process32NextW(snapshot.value,&e));
    if(ids.size()!=1)throw std::runtime_error(ids.empty()?"No running CLIPStudioPaint.exe; open CSP normally then retry":"Multiple CSP processes; close extra instances normally");
    return ids[0];
}
template<class T>void print_array(std::ostream& out,const std::array<T,3>& values){out<<'['<<+values[0]<<','<<+values[1]<<','<<+values[2]<<']';}
using namespace vhsv::csp_515_6a80;
std::optional<SelectionSnapshot> snapshot(HANDLE process,std::uintptr_t base){
    const auto singleton=read<std::uintptr_t>(process,base+singleton_rva);
    if(!singleton)throw std::runtime_error("CSP selection singleton is not initialized");
    const auto first=read<SelectionSnapshot>(process,singleton);
    const auto second=read<SelectionSnapshot>(process,singleton);
    if(singleton!=read<std::uintptr_t>(process,base+singleton_rva)||std::memcmp(&first,&second,sizeof first)!=0)return {};
    if(!decode_snapshot(first,base))throw std::runtime_error("Unexpected target or record type; refusing interpretation");
    return first;
}
void print_snapshot(std::ostream& out,DWORD pid,const SelectionSnapshot& raw,std::uintptr_t base){
    const auto decoded=decode_snapshot(raw,base);
    if(!decoded)throw std::runtime_error("Invalid snapshot");
    out<<"{\"host_sha256\":\""<<host_hash<<"\",\"pid\":"<<pid<<",\"read_only\":true,\"native_bridge_enabled\":false,\"active\":"<<raw.active<<",\"previous\":"<<raw.previous<<",\"colors\":[";
    for(unsigned i=0;i<2;++i){const auto& c=decoded->colors[i];if(i)out<<',';
        out<<"{\"target\":"<<i<<",\"source_model\":"<<c.source_model<<",\"valid_caches\":"<<c.valid_caches<<",\"rgb_cache\":";
        if(c.rgb)print_array(out,*c.rgb);else out<<"null";
        out<<",\"rgb8_cache\":";if(c.rgb8)print_array(out,*c.rgb8);else out<<"null";
        out<<",\"hsv_cache\":";if(c.hsv)print_array(out,*c.hsv);else out<<"null";
        const auto resolved=resolve_rgb(c);
        out<<",\"resolved_rgb\":";if(resolved)print_array(out,resolved->rgb);else out<<"null";
        out<<",\"rgb_resolution\":";
        if(!resolved)out<<"null";
        else out<<(resolved->method==RgbResolution::ValidRgbCache?"\"valid_rgb_cache\"":"\"local_csp_hsv_computation\"");
        out<<",\"opacity\":"<<c.opacity_raw<<'}';
    }
    out<<"],\"snapshot_is_atomic\":false,\"note\":\"Two matching read-only copies; polling cannot establish event provenance\"}";
}
int watch(HANDLE process,DWORD pid,std::uintptr_t base){
    SYSTEMTIME utc{};GetSystemTime(&utc);
    std::ostringstream filename;
    filename<<"csp-color-session-"<<std::setfill('0')<<std::setw(4)<<utc.wYear<<std::setw(2)<<utc.wMonth<<std::setw(2)<<utc.wDay
            <<'T'<<std::setw(2)<<utc.wHour<<std::setw(2)<<utc.wMinute<<std::setw(2)<<utc.wSecond<<std::setw(3)<<utc.wMilliseconds
            <<'-'<<GetCurrentProcessId()<<".jsonl";
    const auto path=std::filesystem::absolute(filename.str());
    if(std::filesystem::exists(path))throw std::runtime_error("Session file already exists; refusing overwrite");
    std::ofstream log(path,std::ios::binary);
    if(!log)throw std::runtime_error("Cannot create session log");
    log.exceptions(std::ios::badbit|std::ios::failbit);
    log<<"{\"kind\":\"session_start\",\"format_version\":1,\"host_sha256\":\""<<host_hash
       <<"\",\"read_only\":true,\"max_seconds\":120,\"poll_ms\":100,\"captures_host_events\":false}\n"<<std::flush;
    std::cout<<"Read-only capture started (maximum 120 seconds).\n"
             <<"In CSP: select SUB, select TRANSPARENT, select MAIN;\n"
             <<"then set MAIN in the native HSV sliders to H=120, S=100, V=50.\n"
             <<"Pause about 2 seconds after each step. No canvas is needed.\n"
             <<"Return here and press ENTER to finish.\n";
    std::wcout<<L"Output: "<<path.wstring()<<L'\n'<<std::flush;
    const auto start=std::chrono::steady_clock::now();
    std::optional<SelectionSnapshot> previous;
    unsigned sequence=0,unstable=0;std::string reason="timeout";int result=0;
    try{
        while(true){
            const auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-start).count();
            if(elapsed>=120000)break;
            if(_kbhit()){
                const int key=_getwch();
                if(key==13){reason="enter";break;}
                if(key==0||key==224)(void)_getwch();
            }
            auto current=snapshot(process,base);
            if(!current)++unstable;
            else if(!previous||std::memcmp(&*current,&*previous,sizeof(SelectionSnapshot))!=0){
                log<<"{\"kind\":\"color_state\",\"elapsed_ms\":"<<elapsed<<",\"sequence\":"<<++sequence<<",\"snapshot\":";
                print_snapshot(log,pid,*current,base);log<<"}\n"<<std::flush;
                previous=current;
                std::cout<<"Captured state "<<sequence<<", active="<<current->active<<'\n'<<std::flush;
            }
            Sleep(100);
        }
    }catch(const std::exception& e){
        reason="read_error";result=1;std::cerr<<"Capture stopped: "<<e.what()<<'\n';
    }
    const auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-start).count();
    log<<"{\"kind\":\"session_end\",\"reason\":\""<<reason<<"\",\"elapsed_ms\":"<<elapsed
       <<",\"states\":"<<sequence<<",\"unstable_reads_skipped\":"<<unstable<<"}\n"<<std::flush;
    std::cout<<"Capture finished. States: "<<sequence<<"; reason: "<<reason<<'\n';
    return result;
}
}
int wmain(int argc,wchar_t** argv)try{
    using namespace vhsv::csp_515_6a80;
    if(argc==3&&std::wstring(argv[1])==L"--file"){
        const auto digest=hash_file(argv[2]);const bool ok=digest==host_hash;
        std::cout<<"{\"host_sha256\":\""<<digest<<"\",\"recognized\":"<<(ok?"true":"false")<<",\"native_bridge_enabled\":false}\n";return ok?0:2;
    }
    const bool watching=argc==2&&std::wstring(argv[1])==L"--watch";
    if(argc!=1&&!watching)throw std::runtime_error("Usage: CSP_VHSV_Probe.exe [--file path-to-CLIPStudioPaint.exe | --watch]");
    DWORD pid=find_csp();
    // Deliberately excludes VM_WRITE, VM_OPERATION, CREATE_THREAD and debug rights.
    Handle process{OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|PROCESS_VM_READ,FALSE,pid)};
    if(!process)throw std::runtime_error("Read-only process access unavailable");
    std::array<wchar_t,32768> path{};DWORD size=static_cast<DWORD>(path.size());
    if(!QueryFullProcessImageNameW(process.value,0,path.data(),&size))throw std::runtime_error("Host identity unavailable");
    if(hash_file(std::filesystem::path(path.data()))!=host_hash)throw std::runtime_error("Unrecognized CSP binary; no private addresses read");
    Handle modules{CreateToolhelp32Snapshot(TH32CS_SNAPMODULE|TH32CS_SNAPMODULE32,pid)};
    if(!modules)throw std::runtime_error("Read-only module enumeration failed: Win32="+std::to_string(GetLastError()));
    MODULEENTRY32W m{};m.dwSize=sizeof m;std::uintptr_t base=0;
    if(!Module32FirstW(modules.value,&m))throw std::runtime_error("Read-only first module query failed: Win32="+std::to_string(GetLastError()));
    do{
        if(_wcsicmp(m.szModule,L"CLIPStudioPaint.exe")==0){base=reinterpret_cast<std::uintptr_t>(m.modBaseAddr);break;}
    }while(Module32NextW(modules.value,&m));
    if(!base)throw std::runtime_error("Host module base unavailable");
    if(watching)return watch(process.value,pid,base);
    const auto first=snapshot(process.value,base);
    if(!first)throw std::runtime_error("Color state changed while reading; retry at rest");
    print_snapshot(std::cout,pid,*first,base);std::cout<<'\n';return 0;
}catch(const std::exception& e){std::cerr<<"CSP_VHSV_Probe: "<<e.what()<<'\n';return 1;}
