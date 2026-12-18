#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <xmmintrin.h>
#include "loader/sdk_subset.h"
#include "bridge/csp_snapshot.h"
#include "loader/native_read_trial.h"
#include "loader/native_decimal_trial.h"
#include "loader/native_wheel_trial.h"
#include "loader/native_remote_color_capture.h"
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <memory>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {
using namespace vhsv;
using namespace csp_515_6a80;
int module_anchor;
std::filesystem::path module_path(HMODULE module){
    std::array<wchar_t,32768> path{};
    const auto n=GetModuleFileNameW(module,path.data(),static_cast<DWORD>(path.size()));
    if(!n||n>=path.size())throw std::runtime_error("module path unavailable");
    return std::filesystem::path(std::wstring(path.data(),n));
}
std::string sha256(const std::filesystem::path& path){
    std::ifstream file(path,std::ios::binary);if(!file)throw std::runtime_error("file identity unavailable");
    BCRYPT_ALG_HANDLE alg{};BCRYPT_HASH_HANDLE hash{};
    if(BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0)throw std::runtime_error("hash unavailable");
    struct Cleanup{BCRYPT_ALG_HANDLE& a;BCRYPT_HASH_HANDLE& h;~Cleanup(){if(h)BCryptDestroyHash(h);BCryptCloseAlgorithmProvider(a,0);}} cleanup{alg,hash};
    if(BCryptCreateHash(alg,&hash,nullptr,0,nullptr,0,0)<0)throw std::runtime_error("hash initialization failed");
    std::array<unsigned char,65536> buffer{};
    while(file){file.read(reinterpret_cast<char*>(buffer.data()),buffer.size());const auto n=file.gcount();
        if(n&&BCryptHashData(hash,buffer.data(),static_cast<ULONG>(n),0)<0)throw std::runtime_error("hash update failed");}
    std::array<unsigned char,32> digest{};
    if(file.bad()||BCryptFinishHash(hash,digest.data(),static_cast<ULONG>(digest.size()),0)<0)throw std::runtime_error("hash failed");
    std::ostringstream out;out<<std::hex<<std::setfill('0');for(auto b:digest)out<<std::setw(2)<<unsigned(b);return out.str();
}
template<class T>bool read(std::uintptr_t address,T& value){
    SIZE_T count=0;return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(address),&value,sizeof value,&count)&&count==sizeof value;
}
std::filesystem::path output_directory(){
    HMODULE self{};
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         reinterpret_cast<LPCWSTR>(&module_anchor),&self))throw std::runtime_error("self unavailable");
    auto config=module_path(self);config.replace_extension(L"output-path.txt");
    std::ifstream input(config,std::ios::binary);std::string text((std::istreambuf_iterator<char>(input)),{});
    if(text.starts_with("\xef\xbb\xbf"))text.erase(0,3);
    while(!text.empty()&&(text.back()=='\r'||text.back()=='\n'))text.pop_back();
    if(text.empty()||text.size()>30000)throw std::runtime_error("diagnostic output path missing");
    const auto n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text.data(),static_cast<int>(text.size()),nullptr,0);
    if(n<=0)throw std::runtime_error("diagnostic output path invalid");
    std::wstring wide(n,L'\0');MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text.data(),static_cast<int>(text.size()),wide.data(),n);
    std::filesystem::path path(wide);if(!path.is_absolute())throw std::runtime_error("output path must be absolute");
    std::filesystem::create_directories(path);return path;
}
struct Context {
    std::uintptr_t base=reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    std::ofstream log;
    std::unique_ptr<loader::NativeDecimalTrial> decimals;
    std::unique_ptr<loader::NativeWheelTrial> wheel;
    std::unique_ptr<loader::NativeRemoteColorCapture> remote;
    unsigned sequence=0;
    Context(){
        FILETIME stamp{};GetSystemTimeAsFileTime(&stamp);
        const auto ticks=(std::uint64_t(stamp.dwHighDateTime)<<32)|stamp.dwLowDateTime;
        const auto path=output_directory()/(L"native-runtime-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(ticks)+L".jsonl");
        log.open(path,std::ios::binary);if(!log)throw std::runtime_error("diagnostic log unavailable");
        log.exceptions(std::ios::badbit|std::ios::failbit);
    }
};
bool snapshot(Context& c,SelectionSnapshot& out){
    std::uintptr_t p=0,again=0;SelectionSnapshot a{},b{};
    if(!read(c.base+singleton_rva,p)||!p||!read(p,a)||!read(p,b)||std::memcmp(&a,&b,sizeof a)
       ||!read(c.base+singleton_rva,again)||again!=p||!decode_snapshot(a,c.base))return false;
    out=a;return true;
}
void color_evidence(std::ostream& out,const SelectionSnapshot& value,std::uintptr_t base){
    const auto decoded=decode_snapshot(value,base);if(!decoded)return;
    const auto& main=decoded->colors[0];
    const auto channels=[&](const auto& raw){if(!raw){out<<"null";return;}out<<'['<<(*raw)[0]<<','<<(*raw)[1]<<','<<(*raw)[2]<<']';};
    out<<",\"main_source_model\":"<<main.source_model<<",\"main_valid_caches\":"<<main.valid_caches<<",\"main_rgb_cache\":";
    channels(main.rgb);out<<",\"main_hsv_cache\":";channels(main.hsv);
}
void lifecycle(Context& c,sdk::Int selector){
    c.log<<"{\"kind\":\"sdk_callback\",\"diagnostic_version\":\"0.1.25\",\"selector\":"<<selector
         <<",\"pid\":"<<GetCurrentProcessId()<<",\"thread\":"<<GetCurrentThreadId()<<",\"sequence\":"<<++c.sequence<<"}\n"<<std::flush;
    if((selector==sdk::filter_end||selector==sdk::module_end)&&c.remote){c.remote->stop();c.remote.reset();}
    if((selector==sdk::filter_end||selector==sdk::module_end)&&c.decimals){
        if(c.wheel){c.wheel->shutdown();c.wheel.reset();if(c.decimals)c.decimals->set_color_link(nullptr);}
        c.log<<"{\"kind\":\"native_decimal_shutdown\",\"diagnostic_version\":\"0.1.25\",";
        c.decimals->shutdown();c.decimals->log(c.log);c.decimals.reset();
        c.log<<",\"leases_released\":true,\"redraw_at_shutdown\":false}\n"<<std::flush;
    }
}
const wchar_t* toggle(Context& c){
    const auto thread=GetCurrentThreadId();DWORD pid=0;
    const auto foreground=GetWindowThreadProcessId(GetForegroundWindow(),&pid);
    SelectionSnapshot before{},after{};
    if(pid!=GetCurrentProcessId()||foreground!=thread||!snapshot(c,before)||before.active!=0||before.opacity[0]!=0xffffffffu)
        return L"未切换：请在 CSP 前台选不透明主色，并显示原生色环及 HSV 颜色滑块。";
    const auto verified=loader::trial_current_rgb(c.base,before,true);
    if(!verified.succeeded||!verified.selection_unchanged)return L"未切换：原生颜色读取检查未通过。";
    const bool enabling=!c.decimals;
    bool ok=false;bool exception=false;
    try{
        if(enabling){
            c.decimals=std::make_unique<loader::NativeDecimalTrial>();ok=c.decimals->begin(c.base,true);
            if(ok){c.wheel=std::make_unique<loader::NativeWheelTrial>(&c.log);ok=c.wheel->begin(c.base,c.decimals->slider_root());if(ok)c.decimals->set_color_link(c.wheel.get());}
        }else{ok=!c.wheel||c.wheel->restore();c.wheel.reset();if(c.decimals)c.decimals->set_color_link(nullptr);ok=c.decimals->restore()&&ok;}
    }catch(const std::exception&){exception=true;if(c.wheel)c.wheel->restore();c.wheel.reset();if(c.decimals)c.decimals->set_color_link(nullptr);if(c.decimals)c.decimals->restore();}
    const bool color_same=snapshot(c,after)&&!std::memcmp(&before,&after,sizeof before);
    if(!color_same&&c.decimals){if(c.wheel)c.wheel->restore();c.wheel.reset();if(c.decimals)c.decimals->set_color_link(nullptr);c.decimals->restore();ok=false;}
    c.log<<"{\"kind\":\"native_decimal_toggle\",\"diagnostic_version\":\"0.1.25\",\"host_sha256\":\""<<host_hash
         <<"\",\"enabling\":"<<(enabling?"true":"false")<<",\"success\":"<<(ok?"true":"false")
         <<",\"thread\":"<<thread<<",\"native_exception\":"<<(exception?"true":"false")
         <<",\"selection_record_unchanged\":"<<(color_same?"true":"false")<<',';
    if(c.decimals)c.decimals->log(c.log);
    else c.log<<"\"native_decimal_status\":\"unavailable\"";
    color_evidence(c.log,before,c.base);c.log<<"}\n"<<std::flush;
    if(!ok){if(c.wheel)c.wheel->restore();c.wheel.reset();if(c.decimals)c.decimals->set_color_link(nullptr);if(c.decimals)c.decimals->restore();c.decimals.reset();return L"原生色环或小数控件检查未通过，已尝试恢复。请停止测试并告知开发者查看日志。";}
    if(!enabling){c.decimals.reset();return L"已恢复原生 HSV 整数显示。当前颜色保持不变。";}
    return L"已启用。原生色环左上角新增 H/V 按钮：H 为普通 HSV，蓝色 V 为 V-HSV；点击切换，当前颜色保持不变。\n原生滑块支持小数输入、常态显示整数；颜色设置编辑时显示小数，回车或离焦后只取整显示，原值保留。再次运行本菜单可停用。\nV 模式下色环与 HSV 滑块共同使用 V-HSV，数值、输入和渐变同步；切回 H 恢复普通 HSV。颜色设置中的 HSV 数值和输入也跟随 H/V 模式，保留原生预览、确定和取消。";
}
}
// SDK filter entry is only the menu carrier. Always abort its pixel transaction.
// Native UI callbacks are scoped to the retained wheel and precision controls.
// No custom window or canvas API is installed.
extern "C" __declspec(dllexport) void TriglavPluginCall(vhsv::sdk::Int* result,void** data,
    vhsv::sdk::Int selector,vhsv::sdk::Server* server,void*)noexcept{
    using namespace vhsv;
    if(!result)return;*result=sdk::failed;if(!data)return;
    try{
        if(selector==sdk::module_init){
            if(!server||*data||sha256(module_path(nullptr))!=csp_515_6a80::host_hash)return;
            auto c=std::make_unique<Context>();lifecycle(*c,selector);
            if(!sdk::register_module(*server))return;
            *data=c.release();*result=sdk::success;
        }else if(selector==sdk::module_end){
            std::unique_ptr<Context> c(static_cast<Context*>(*data));*data=nullptr;
            if(c)lifecycle(*c,selector);*result=sdk::success;
        }else if(auto c=static_cast<Context*>(*data)){
            if(selector==sdk::filter_run){
                const wchar_t* message=L"原生控件测试发生错误，请停止测试并告知开发者。";
                try{lifecycle(*c,selector);message=toggle(*c);}
                catch(...){if(c->wheel)c->wheel->restore();c->wheel.reset();if(c->decimals)c->decimals->set_color_link(nullptr);if(c->decimals)c->decimals->restore();c->decimals.reset();}
                if(server){auto run=static_cast<sdk::FilterRun*>(server->records[6]);
                    if(run&&run->process){sdk::Int ignored=0;run->process(&ignored,server->host,sdk::process_abort);}}
                MessageBoxW(GetForegroundWindow(),message,L"CSP V-HSV 原生控件测试 [0.1.25]",MB_OK|MB_ICONINFORMATION);
            }else{
                lifecycle(*c,selector);
                if(selector==sdk::filter_init&&server&&sdk::register_filter(*server)){
                    c->remote=std::make_unique<loader::NativeRemoteColorCapture>();
                    const auto path=output_directory()/(L"remote-color-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64())+L".jsonl");
                    const bool ready=c->remote->begin(c->base,path);
                    c->log<<"{\"kind\":\"remote_capture_startup\",\"version\":\"0.1.25\",\"ready\":"<<(ready?"true":"false")
                        <<",\"status\":\""<<c->remote->status<<"\",\"read_only\":true}\n"<<std::flush;
                    *result=sdk::success;
                }
                else if(selector==sdk::filter_end)*result=sdk::success;
            }
        }
    }catch(...){*result=sdk::failed;}
}
