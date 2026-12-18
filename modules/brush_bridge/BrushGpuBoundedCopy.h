#pragma once
#include <windows.h>
#include <cstdint>
#include <cstring>
namespace BrushBoundedCopy {
inline bool Readable(const void* pointer,size_t bytes)noexcept{
    const auto first=reinterpret_cast<uintptr_t>(pointer);
    if(!first||!bytes||bytes>UINTPTR_MAX-first)return false;
    const auto last=first+bytes;auto at=first;
    while(at<last){MEMORY_BASIC_INFORMATION info{};
        if(!VirtualQuery(reinterpret_cast<const void*>(at),&info,sizeof info)||info.State!=MEM_COMMIT||
           (info.Protect&(PAGE_GUARD|PAGE_NOACCESS)))return false;
        const auto protection=info.Protect&0xff;
        if(protection!=PAGE_READONLY&&protection!=PAGE_READWRITE&&protection!=PAGE_WRITECOPY&&
           protection!=PAGE_EXECUTE_READ&&protection!=PAGE_EXECUTE_READWRITE&&protection!=PAGE_EXECUTE_WRITECOPY)return false;
        auto base=reinterpret_cast<uintptr_t>(info.BaseAddress);
        if(!info.RegionSize||info.RegionSize>UINTPTR_MAX-base||base+info.RegionSize<=at)return false;
        at=base+info.RegionSize;
    }
    return true;
}
// Destination must be a private, sufficiently-sized owned allocation. The
// native reader pins the complete source span after Readable validates it.
// Failure may partially fill the private allocation, never native pixels.
__declspec(noinline) inline bool Copy(void* to,const void* from,size_t bytes)noexcept{
    __try {if(!to||!from||!bytes)return false;std::memcpy(to,from,bytes);return true;}
    __except(GetExceptionCode()==EXCEPTION_ACCESS_VIOLATION||GetExceptionCode()==EXCEPTION_IN_PAGE_ERROR?
             EXCEPTION_EXECUTE_HANDLER:EXCEPTION_CONTINUE_SEARCH){return false;}
}
}
