#pragma once
#include "loader/native_ui_redirect.h"
#include "loader/native_remote_color_signatures.h"
#include <windows.h>
#include <array>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <ostream>

namespace vhsv::loader {
using RemoteJsonParser=int(*)(void*,const char*,int);
// Only the SetCurrentColor JSON body is observed. No handshake, authentication,
// drawing data, outgoing request or color setter is intercepted here.
struct RemoteColorLog {
    static constexpr unsigned max_records=16384;
    static constexpr std::size_t max_payload_bytes=4*1024*1024;
    std::ostream* stream=nullptr;unsigned seen=0,saved=0,read_errors=0;
    std::size_t payload_bytes=0;bool limit_reported=false;
    void record(const char* data,int length)noexcept{
        ++seen;if(!stream)return;
        try{
            const auto possible_bytes=length>0&&length<=4096?static_cast<std::size_t>(length):0;
            if(saved>=max_records||possible_bytes>max_payload_bytes-payload_bytes){
                if(!limit_reported){
                    *stream<<"{\"kind\":\"remote_capture_limit\",\"version\":\"0.1.25\",\"seen\":"<<seen
                        <<",\"saved\":"<<saved<<",\"payload_bytes\":"<<payload_bytes<<"}\n"<<std::flush;
                    limit_reported=true;
                }
                return;
            }
            if(limit_reported)return;
            FILETIME time{};GetSystemTimeAsFileTime(&time);ULARGE_INTEGER ticks{};
            ticks.LowPart=time.dwLowDateTime;ticks.HighPart=time.dwHighDateTime;
            const auto unix_ms=ticks.QuadPart/10000ULL-11644473600000ULL;
            *stream<<"{\"kind\":\"remote_SetCurrentColor\",\"version\":\"0.1.25\",\"thread\":"<<GetCurrentThreadId()
                <<",\"sequence\":"<<seen<<",\"unix_ms\":"<<unix_ms<<",\"bytes\":"<<length<<",\"read_only\":true";
            std::array<unsigned char,4096> bytes{};SIZE_T got=0;
            if(length>0&&length<=static_cast<int>(bytes.size())&&data
                &&ReadProcessMemory(GetCurrentProcess(),data,bytes.data(),length,&got)&&got==static_cast<SIZE_T>(length)){
                constexpr char hex[]="0123456789abcdef";*stream<<",\"utf8_hex\":\"";
                for(int i=0;i<length;++i)*stream<<hex[bytes[i]>>4]<<hex[bytes[i]&15];
                *stream<<'"';payload_bytes+=static_cast<std::size_t>(length);
            }else{++read_errors;*stream<<",\"payload_unavailable\":true";}
            *stream<<"}\n"<<std::flush;++saved;
        }catch(...){} // Observation must never change the native parser outcome.
    }
};
inline int observe_remote_parse(RemoteColorLog* log,RemoteJsonParser original,void* out,const char* data,int length){
    if(log)log->record(data,length);
    return original(out,data,length);
}
class NativeRemoteColorCapture {
    NativeUiRedirect redirect_;
    std::ofstream file_;RemoteColorLog log_;
    bool active_=false;
    inline static std::recursive_mutex mutex_;
    inline static NativeRemoteColorCapture* owner_=nullptr;
    inline static RemoteJsonParser original_=nullptr;
    static int callback(void* out,const char* data,int length){
        // Record while ownership is protected; native parsing can continue
        // after detachment without accessing the old capture object.
        {std::lock_guard lock(mutex_);if(owner_)owner_->log_.record(data,length);}
        return original_(out,data,length);
    }
public:
    const char* status="unprepared";
    ~NativeRemoteColorCapture(){stop();}
    bool begin(std::uintptr_t base,const std::filesystem::path& path){
        std::lock_guard lock(mutex_);if(owner_||active_){status="already_active";return false;}
        std::array<unsigned char,32> actual{};SIZE_T got=0;
        if(!ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(base+0x1d733c0),actual.data(),actual.size(),&got)
            ||got!=actual.size()||actual!=remote_parser_fingerprint){status="parser_fingerprint_differs";return false;}
        HMODULE module=nullptr;
        if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
            reinterpret_cast<LPCWSTR>(&callback),&module)){status="pin_failed";return false;}
        original_=reinterpret_cast<RemoteJsonParser>(base+0x1d733c0);
        if(!redirect_.prepare(base+0xee7ec9,remote_parser_call.data(),5,1,reinterpret_cast<void*>(&callback))){status="callsite_differs";return false;}
        file_.open(path,std::ios::binary);if(!file_){status="log_unavailable";return false;}
        log_.stream=&file_;owner_=this;
        if(!redirect_.install()){owner_=nullptr;redirect_.restore();status="install_failed";return false;}
        active_=true;status="read_only_capture_ready";return true;
    }
    bool stop()noexcept{
        std::lock_guard lock(mutex_);if(owner_==this)owner_=nullptr;
        const bool restored=redirect_.restore();active_=false;log_.stream=nullptr;
        if(file_.is_open()){
            try{file_<<"{\"kind\":\"remote_capture_stopped\",\"version\":\"0.1.25\",\"seen\":"<<log_.seen
                <<",\"saved\":"<<log_.saved<<",\"read_errors\":"<<log_.read_errors
                <<",\"payload_bytes\":"<<log_.payload_bytes<<",\"limit_reached\":"<<(log_.limit_reported?"true":"false")
                <<",\"restored\":"<<(restored?"true":"false")<<"}\n";file_.close();}catch(...){}
        }
        status=restored?"restored":"restore_failed";return restored;
    }
};
}
