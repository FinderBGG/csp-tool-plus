#pragma once
#include "InputTrace.h"

namespace BrushLabInputTrace {
using DispatchFunction=LRESULT (WINAPI*)(const MSG*,uint32_t);
// This exact body is shared by the host wrapper and private ABI/SEH tests.
inline LRESULT Dispatch(const MSG* input,uint32_t caller,DispatchFunction original) {
    if(!Active()){ObserveDetachedDispatch(input);return original(input,caller);}
    auto token=Begin(input);LRESULT result=0;bool completed=false;
    __try{result=original(input,caller);completed=true;}
    __finally{End(token,completed,result);}
    return result;
}
inline HCURSOR SetNativeCursor(HCURSOR cursor,uint32_t caller,decltype(&SetCursor) original){
    const auto result=original(cursor);Cursor(cursor,caller);return result;
}
inline void AfterGet(const MSG* message,BOOL result)noexcept{if(result>0)Removed(message);}
inline void AfterPeek(const MSG* message,BOOL result,UINT remove)noexcept{if(result&&(remove&PM_REMOVE))Removed(message);}
}
