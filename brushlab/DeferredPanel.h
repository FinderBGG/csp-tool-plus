#pragma once
#include <windows.h>

namespace BrushLabDeferredPanel {
#ifdef BRUSHLAB_SDK_MOCK
// The SDK fixture verifies that FilterRun requests only UI work and never calls
// SDK processing services. Real private Win32 tests exercise the implementation.
bool Request(HWND owner) noexcept;
HWND TestOwner() noexcept;
#else
}
#include "Panel.h"
#include <atomic>
#include <cstdint>

namespace BrushLabDeferredPanel {
namespace Detail {
constexpr wchar_t ClassName[]=L"CSPBrushLab.R75.DeferredPanel.541CD750";
constexpr wchar_t OwnerProperty[]=L"CSPBrushLab.R75.DeferredOwner.BA29713D";
constexpr UINT ShowMessage=WM_APP+0x375;
struct ErrorGuard {DWORD saved=GetLastError();~ErrorGuard(){SetLastError(saved);}};
struct State {
    HWND dispatcher=nullptr,owner=nullptr;
    HMODULE module=nullptr;
    uintptr_t token=0,generation=0;
    bool queued=false,showing=false;
};
inline State state;
inline std::atomic<DWORD> uiThread{0};
inline uintptr_t nextToken=0,nextGeneration=0;

#ifdef BRUSHLAB_DEFERRED_TEST
struct Operations {
    decltype(&::GetModuleHandleExW) module=&::GetModuleHandleExW;
    decltype(&::PostMessageW) post=&::PostMessageW;
    decltype(&::SetPropW) property=&::SetPropW;
    decltype(&::CreateWindowExW) create=&::CreateWindowExW;
};
inline Operations operations;
#endif
inline bool ValidOwner(HWND owner) noexcept {
    if(!owner||!IsWindow(owner))return false;
    DWORD pid=0;const auto thread=GetWindowThreadProcessId(owner,&pid);
    return pid==GetCurrentProcessId()&&thread==GetCurrentThreadId()&&thread==uiThread.load();
}
inline bool SameOwnerToken(HWND owner,uintptr_t token) noexcept {
    return token&&ValidOwner(owner)&&reinterpret_cast<uintptr_t>(GetPropW(owner,OwnerProperty))==token;
}
inline void ClearPending() noexcept {
    if(state.owner&&state.token&&SameOwnerToken(state.owner,state.token))RemovePropW(state.owner,OwnerProperty);
    state.owner=nullptr;state.token=0;state.generation=0;state.queued=false;
}
inline LRESULT CALLBACK WindowProc(HWND window,UINT message,WPARAM wparam,LPARAM lparam) {
    if(message==ShowMessage){
        ErrorGuard error;
        if(window!=state.dispatcher||GetCurrentThreadId()!=uiThread.load()||
           wparam!=reinterpret_cast<WPARAM>(&state)||!state.queued||
           static_cast<uintptr_t>(lparam)!=state.generation)return 0;
        const auto owner=state.owner;const bool valid=SameOwnerToken(owner,state.token);
        ClearPending();
        if(valid&&!state.showing){state.showing=true;BrushLabPanel::Show(owner);state.showing=false;}
        return 0;
    }
    if(message==WM_NCDESTROY&&window==state.dispatcher){
        ErrorGuard error;ClearPending();state.dispatcher=nullptr;
    }
    return DefWindowProcW(window,message,wparam,lparam);
}
inline bool EnsureDispatcher() noexcept {
    if(state.dispatcher)return IsWindow(state.dispatcher)!=FALSE;
    if(!state.module){
        HMODULE module=nullptr;
        const DWORD flags=GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN;
#ifdef BRUSHLAB_DEFERRED_TEST
        const bool pinned=operations.module(flags,reinterpret_cast<LPCWSTR>(&WindowProc),&module)!=FALSE;
#else
        const bool pinned=GetModuleHandleExW(flags,reinterpret_cast<LPCWSTR>(&WindowProc),&module)!=FALSE;
#endif
        if(!pinned||!module)return false;state.module=module;
    }
    WNDCLASSEXW type{sizeof type};type.hInstance=state.module;type.lpfnWndProc=WindowProc;type.lpszClassName=ClassName;
    if(!RegisterClassExW(&type)){
        WNDCLASSEXW existing{sizeof existing};
        if(GetLastError()!=ERROR_CLASS_ALREADY_EXISTS||!GetClassInfoExW(state.module,ClassName,&existing)||
           existing.hInstance!=state.module||existing.lpfnWndProc!=WindowProc)return false;
    }
#ifdef BRUSHLAB_DEFERRED_TEST
    state.dispatcher=operations.create(0,ClassName,L"",0,0,0,0,0,HWND_MESSAGE,nullptr,state.module,nullptr);
#else
    state.dispatcher=CreateWindowExW(0,ClassName,L"",0,0,0,0,0,HWND_MESSAGE,nullptr,state.module,nullptr);
#endif
    return state.dispatcher!=nullptr;
}
}

// This queues only a control-panel request. It has no SDK object/instance or
// document pointers and calls no filter process/canvas service. Processing a
// later message is not proof that the host's outer transaction is complete.
inline bool Request(HWND owner) noexcept {
    Detail::ErrorGuard error;
    DWORD pid=0;const auto thread=owner?GetWindowThreadProcessId(owner,&pid):0;
    if(!owner||!IsWindow(owner)||pid!=GetCurrentProcessId()||thread!=GetCurrentThreadId())return false;
    DWORD expected=0;
    if(!Detail::uiThread.compare_exchange_strong(expected,thread)&&expected!=thread)return false;
    auto& state=Detail::state;
    if(state.showing)return false;
    if(state.queued)return state.owner==owner&&Detail::SameOwnerToken(owner,state.token);
    if(!Detail::EnsureDispatcher()||!Detail::ValidOwner(owner)||GetPropW(owner,Detail::OwnerProperty))return false;
    if(Detail::nextToken==UINTPTR_MAX||Detail::nextGeneration==UINTPTR_MAX)return false;
    const auto token=++Detail::nextToken;const auto generation=++Detail::nextGeneration;
#ifdef BRUSHLAB_DEFERRED_TEST
    const bool tagged=Detail::operations.property(owner,Detail::OwnerProperty,reinterpret_cast<HANDLE>(token))!=FALSE;
#else
    const bool tagged=SetPropW(owner,Detail::OwnerProperty,reinterpret_cast<HANDLE>(token))!=FALSE;
#endif
    if(!tagged)return false;
    state.owner=owner;state.token=token;state.generation=generation;state.queued=true;
#ifdef BRUSHLAB_DEFERRED_TEST
    const bool posted=Detail::operations.post(state.dispatcher,Detail::ShowMessage,reinterpret_cast<WPARAM>(&state),static_cast<LPARAM>(generation))!=FALSE;
#else
    const bool posted=PostMessageW(state.dispatcher,Detail::ShowMessage,reinterpret_cast<WPARAM>(&state),static_cast<LPARAM>(generation))!=FALSE;
#endif
    if(!posted){Detail::ClearPending();return false;}
    return true;
}
#endif
}
