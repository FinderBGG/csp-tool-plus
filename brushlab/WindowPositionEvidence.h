#pragma once
#include <windows.h>
#include <cstdint>
#include <cstdio>

namespace BrushLabWindowPositionEvidence {
// One immutable value attached to the existing first-fence receipt. This is
// observation only: no permission to suppress a fence or authorize input.
struct Value {
    bool applicable{},pointerPresent{},copied{},windowMatches{},rootRectRead{};
    uint64_t window{},insertAfter{},foreground{},active{},focus{},capture{};
    int32_t x{},y{},cx{},cy{};uint32_t flags{},copyException{},rootRectError{};
    RECT configuredRoot{},observedRoot{};
};
inline bool Copy(LPARAM source,WINDOWPOS& out,DWORD& exception) noexcept {
    if(!source)return false;
    __try{out=*reinterpret_cast<const WINDOWPOS*>(source);return true;}
    __except(EXCEPTION_EXECUTE_HANDLER){exception=GetExceptionCode();return false;}
}
inline Value Capture(HWND root,UINT message,LPARAM source,const RECT& configured) noexcept {
    const DWORD entry=GetLastError();Value value{};
    if(message==WM_WINDOWPOSCHANGING||message==WM_WINDOWPOSCHANGED){
        value.applicable=true;value.pointerPresent=source!=0;value.configuredRoot=configured;
        WINDOWPOS position{};DWORD exception=0;
        value.copied=Copy(source,position,exception);value.copyException=exception;
        if(value.copied){
            value.window=reinterpret_cast<uintptr_t>(position.hwnd);
            value.insertAfter=reinterpret_cast<uintptr_t>(position.hwndInsertAfter);
            value.windowMatches=position.hwnd==root;
            value.x=position.x;value.y=position.y;value.cx=position.cx;value.cy=position.cy;value.flags=position.flags;
        }
        SetLastError(ERROR_SUCCESS);value.rootRectRead=GetWindowRect(root,&value.observedRoot)!=FALSE;
        if(!value.rootRectRead)value.rootRectError=GetLastError();
        value.foreground=reinterpret_cast<uintptr_t>(GetForegroundWindow());
        value.active=reinterpret_cast<uintptr_t>(GetActiveWindow());
        value.focus=reinterpret_cast<uintptr_t>(GetFocus());
        value.capture=reinterpret_cast<uintptr_t>(GetCapture());
    }
    SetLastError(entry);return value;
}
// Called by the existing save worker after owner/collector leases drain; never
// from the observed window callback. Names and message-target text are absent.
inline void Write(FILE* f,const Value& v) noexcept {
    std::fprintf(f,"{\"applicable\":%s,\"pointer_present\":%s,\"copied\":%s,\"window_matches_root\":%s,"
        "\"window\":%llu,\"insert_after\":%llu,\"x\":%d,\"y\":%d,\"cx\":%d,\"cy\":%d,\"flags\":%u,\"copy_exception\":%u,"
        "\"root_rect_read\":%s,\"root_rect_error\":%u,\"configured_root\":[%ld,%ld,%ld,%ld],\"observed_root\":[%ld,%ld,%ld,%ld],"
        "\"foreground\":%llu,\"active\":%llu,\"focus\":%llu,\"capture\":%llu,"
        "\"sample_at_existing_boundary_callback\":true,\"document_identity_proven\":false,\"geometry_exception_granted\":false}",
        v.applicable?"true":"false",v.pointerPresent?"true":"false",v.copied?"true":"false",v.windowMatches?"true":"false",
        v.window,v.insertAfter,v.x,v.y,v.cx,v.cy,v.flags,v.copyException,v.rootRectRead?"true":"false",v.rootRectError,
        v.configuredRoot.left,v.configuredRoot.top,v.configuredRoot.right,v.configuredRoot.bottom,
        v.observedRoot.left,v.observedRoot.top,v.observedRoot.right,v.observedRoot.bottom,
        v.foreground,v.active,v.focus,v.capture);
}
}
