#pragma once
#include "bridge/palette_protocol.h"
#include <windows.h>
#include <sddl.h>
#include <array>
#include <atomic>
#include <cstring>
#include <string>
#include <vector>
namespace vhsv::loader {
// Local, current-user-only transport. An overlapped I/O completion only posts
// a message: parsing and every native handler still run on the owning UI thread.
class PalettePipe {
public:
    using Handler=palette::Response(*)(void*,const palette::Request&);
    static constexpr wchar_t pipe_name[]=L"\\\\.\\pipe\\CSP_VHSV_PaintPalette_v1";
private:
    HANDLE pipe_=INVALID_HANDLE_VALUE;HWND window_=nullptr;
    Handler handler_=nullptr;void* context_=nullptr;DWORD thread_=0;
    std::array<std::byte,sizeof(palette::Request)> input_{};
    palette::Response output_{};DWORD have_=0,sent_=0;
    enum class Stage {connect,read,write};Stage stage_=Stage::connect;
    OVERLAPPED io_{};PTP_WAIT wait_=nullptr;
    bool pending_=false,pumping_=false;
    std::atomic<bool> stopping_{false};
    static constexpr UINT completion_message=WM_APP+0x31a;
    static constexpr UINT destroy_message=WM_APP+0x31b;
    static constexpr ULONGLONG idle_timeout_ms=1500;
    static constexpr ULONGLONG request_timeout_ms=1000;
    ULONGLONG touched_=0,request_started_=0,write_started_=0;
    static void CALLBACK completed(PTP_CALLBACK_INSTANCE,void* context,PTP_WAIT,TP_WAIT_RESULT)noexcept{
        // stop() drains this callback before destroying the window/context.
        const auto* self=static_cast<PalettePipe*>(context);
        if(!self->stopping_.load(std::memory_order_acquire)&&self->window_)
            PostMessageW(self->window_,completion_message,0,0);
    }
    static LRESULT CALLBACK window_proc(HWND w,UINT m,WPARAM a,LPARAM b){
        if(m==destroy_message){
            KillTimer(w,1);SetWindowLongPtrW(w,GWLP_USERDATA,0);DestroyWindow(w);return 0;
        }
        auto* self=reinterpret_cast<PalettePipe*>(GetWindowLongPtrW(w,GWLP_USERDATA));
        if(m==WM_NCCREATE){self=static_cast<PalettePipe*>(reinterpret_cast<CREATESTRUCTW*>(b)->lpCreateParams);SetWindowLongPtrW(w,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));}
        if(self&&(m==completion_message||m==WM_TIMER)){
            if(!self->stopping_.load(std::memory_order_acquire))self->pump();
            return 0;
        }
        return DefWindowProcW(w,m,a,b);
    }
    void disconnect()noexcept{
        if(wait_)SetThreadpoolWait(wait_,nullptr,nullptr);
        if(pending_&&pipe_!=INVALID_HANDLE_VALUE){
            CancelIoEx(pipe_,&io_);DWORD ignored=0;GetOverlappedResult(pipe_,&io_,&ignored,TRUE);
        }
        if(pipe_!=INVALID_HANDLE_VALUE)DisconnectNamedPipe(pipe_);
        pending_=false;stage_=Stage::connect;have_=sent_=0;touched_=0;request_started_=0;write_started_=0;
    }
    static bool security(PSECURITY_DESCRIPTOR& out){
        HANDLE token=nullptr;if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token))return false;
        DWORD size=0;GetTokenInformation(token,TokenUser,nullptr,0,&size);
        std::vector<std::byte> bytes(size);const bool got=GetTokenInformation(token,TokenUser,bytes.data(),size,&size)!=FALSE;CloseHandle(token);
        if(!got)return false;
        LPWSTR sid=nullptr;if(!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(bytes.data())->User.Sid,&sid))return false;
        const std::wstring descriptor=std::wstring(L"D:P(A;;GA;;;")+sid+L")";LocalFree(sid);
        return ConvertStringSecurityDescriptorToSecurityDescriptorW(descriptor.c_str(),SDDL_REVISION_1,&out,nullptr)!=FALSE;
    }
public:
    ~PalettePipe(){stop();}
    bool start(Handler handler,void* context,const wchar_t* name=pipe_name){
        if(window_||pipe_!=INVALID_HANDLE_VALUE)return false;
        stopping_.store(false,std::memory_order_release);
        PSECURITY_DESCRIPTOR descriptor=nullptr;if(!security(descriptor))return false;
        SECURITY_ATTRIBUTES attributes{sizeof attributes,descriptor,FALSE};
        pipe_=CreateNamedPipeW(name,PIPE_ACCESS_DUPLEX|FILE_FLAG_FIRST_PIPE_INSTANCE|FILE_FLAG_OVERLAPPED,
            PIPE_TYPE_BYTE|PIPE_READMODE_BYTE|PIPE_WAIT|PIPE_REJECT_REMOTE_CLIENTS,2,256,256,0,&attributes);
        LocalFree(descriptor);if(pipe_==INVALID_HANDLE_VALUE)return false;
        io_.hEvent=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        wait_=CreateThreadpoolWait(&completed,this,nullptr);
        if(!io_.hEvent||!wait_){stop();return false;}
        thread_=GetCurrentThreadId();handler_=handler;context_=context;
        HMODULE module=nullptr;
        if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,reinterpret_cast<LPCWSTR>(&window_proc),&module)){stop();return false;}
        WNDCLASSW wc{};wc.lpfnWndProc=&window_proc;wc.hInstance=module;wc.lpszClassName=L"CSP_VHSV_PalettePipe_v1";
        if(!RegisterClassW(&wc)&&GetLastError()!=ERROR_CLASS_ALREADY_EXISTS){stop();return false;}
        window_=CreateWindowExW(0,wc.lpszClassName,L"",0,0,0,0,0,HWND_MESSAGE,nullptr,module,this);
        // The timer enforces idle and per-request deadlines and backs up a failed
        // PostMessage; it does not determine the latency of normal RPCs.
        if(!window_||!SetTimer(window_,1,250,nullptr)){stop();return false;}
        pump();
        return true;
    }
    void pump()noexcept{
        if(pipe_==INVALID_HANDLE_VALUE||GetCurrentThreadId()!=thread_||pumping_||stopping_.load(std::memory_order_acquire))return;
        pumping_=true;struct Reset{bool& flag;~Reset(){flag=false;}} reset{pumping_};
        // Finish a signaled read before considering a timeout: the UI may
        // have been occupied while a valid request was already ready.
        for(unsigned budget=0;budget<8;++budget){
            DWORD count=0;
            if(pending_){
                if(!GetOverlappedResult(pipe_,&io_,&count,FALSE)){
                    const auto error=GetLastError();
                    if(error==ERROR_IO_INCOMPLETE){
                        const auto now=GetTickCount64();
                        const bool timed_out=
                            (stage_==Stage::read&&request_started_&&now-request_started_>request_timeout_ms)||
                            (stage_==Stage::write&&write_started_&&now-write_started_>request_timeout_ms)||
                            (stage_!=Stage::connect&&touched_&&now-touched_>idle_timeout_ms);
                        if(timed_out){disconnect();continue;}
                        return;
                    }
                    disconnect();continue;
                }
                pending_=false;SetThreadpoolWait(wait_,nullptr,nullptr);
            }else{
                const auto event=io_.hEvent;io_={};io_.hEvent=event;ResetEvent(event);
                BOOL ok=FALSE;
                if(stage_==Stage::connect)ok=ConnectNamedPipe(pipe_,&io_);
                else if(stage_==Stage::read)ok=ReadFile(pipe_,input_.data()+have_,static_cast<DWORD>(input_.size())-have_,&count,&io_);
                else ok=WriteFile(pipe_,reinterpret_cast<const std::byte*>(&output_)+sent_,sizeof output_-sent_,&count,&io_);
                const auto error=ok?ERROR_SUCCESS:GetLastError();
                if(!ok&&error==ERROR_IO_PENDING){
                    pending_=true;SetThreadpoolWait(wait_,io_.hEvent,nullptr);return;
                }
                if(!ok&&!(stage_==Stage::connect&&error==ERROR_PIPE_CONNECTED)){disconnect();continue;}
            }
            const auto now=GetTickCount64();
            touched_=now;
            if(stage_==Stage::connect){stage_=Stage::read;have_=0;request_started_=0;write_started_=0;continue;}
            if(!count){disconnect();continue;}
            if(stage_==Stage::read){
                if(have_==0)request_started_=now;
                have_+=count;
                if(have_!=input_.size()){
                    // Per-request deadline started at byte 1: trickling 1 byte at a time
                    // cannot indefinitely extend the frame deadline.
                    if(now-request_started_>request_timeout_ms){disconnect();}
                    continue;
                }
                request_started_=0;
                palette::Request request{};std::memcpy(&request,input_.data(),sizeof request);
                output_={};output_.sequence=request.sequence;output_.status=palette::invalid;
                if(palette::valid(request)&&handler_)try{output_=handler_(context_,request);}catch(...){output_.status=palette::failed;}
                if(pipe_==INVALID_HANDLE_VALUE||stopping_.load(std::memory_order_acquire))return;
                stage_=Stage::write;sent_=0;write_started_=now;
            }else{
                sent_+=count;
                if(sent_==sizeof output_){stage_=Stage::read;have_=sent_=0;request_started_=0;write_started_=0;}
                else if(write_started_&&now-write_started_>request_timeout_ms){disconnect();}
            }
        }
        if(window_&&!stopping_.load(std::memory_order_acquire))PostMessageW(window_,completion_message,0,0);
    }
    void stop()noexcept{
        stopping_.store(true,std::memory_order_release);
        if(wait_){SetThreadpoolWait(wait_,nullptr,nullptr);WaitForThreadpoolWaitCallbacks(wait_,TRUE);}
        disconnect();
        if(wait_){CloseThreadpoolWait(wait_);wait_=nullptr;}
        if(window_){
            HWND w=window_;
            window_=nullptr;
            if(GetCurrentThreadId()==thread_){
                KillTimer(w,1);
                SetWindowLongPtrW(w,GWLP_USERDATA,0);
                DestroyWindow(w);
            }else{
                DWORD_PTR ignored=0;
                if(!SendMessageTimeoutW(w,destroy_message,0,0,SMTO_ABORTIFHUNG|SMTO_NORMAL,500,&ignored)){
                    SetWindowLongPtrW(w,GWLP_USERDATA,0);
                    PostMessageW(w,destroy_message,0,0);
                }
            }
        }
        handler_=nullptr;context_=nullptr;thread_=0;
        if(pipe_!=INVALID_HANDLE_VALUE){CloseHandle(pipe_);pipe_=INVALID_HANDLE_VALUE;}
        if(io_.hEvent){CloseHandle(io_.hEvent);io_={};}
    }
};
}
