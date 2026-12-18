#pragma once
#include "InputTrace.h"
namespace BrushLabNativeBoundary {
namespace Detail {
struct RestoreNativeError {
    DWORD value;
    ~RestoreNativeError()noexcept{SetLastError(value);}
};
// Kept apart from the C++ scope lifetime so its SEH finally also observes the
// native outgoing error on abnormal return, without translating exceptions.
template<class Function,class... Args>
inline auto InvokeCaptureError(DWORD& error,Function original,Args... args)
    -> decltype(original(args...)) {
    decltype(original(args...)) result{};
    __try{result=original(args...);}
    __finally{error=GetLastError();}
    return result;
}
}
// Observe only at the existing API wrapper. In particular DefWindowProc may
// already be after application handling; this is not a document generation.
// The real function runs once with its original entry error. Its return,
// outgoing error and structured exception remain entirely native.
template<class Function,class... Args>
inline auto WithBoundary(HWND window,UINT message,WPARAM wp,LPARAM lp,
    BrushLabInputTrace::BoundaryOrigin origin,Function original,Args... args)
    -> decltype(original(args...)) {
    const auto error=GetLastError();
    BrushLabInputTrace::ObserveBoundary(window,message,wp,lp,origin);
    SetLastError(error);
    return original(args...);
}
template<class Scope,class Function,class... Args>
inline auto WithBoundaryScope(HWND window,UINT message,WPARAM wp,LPARAM lp,
    BrushLabInputTrace::BoundaryOrigin origin,Function original,Args... args)
    -> decltype(original(args...)) {
    const auto entry=GetLastError();
    BrushLabInputTrace::ObserveBoundary(window,message,wp,lp,origin);
    SetLastError(entry);
    // Declared first so its destructor restores the native error after the
    // existing scope's destructor. The notification precedes any scope flush.
    Detail::RestoreNativeError restore{entry};
    Scope scope;
    SetLastError(entry);
    return Detail::InvokeCaptureError(restore.value,original,args...);
}
}
