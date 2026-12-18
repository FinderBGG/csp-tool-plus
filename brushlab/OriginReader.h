#pragma once
#include <windows.h>
#include <cstdint>
#include "BrushHostProfileV2.h"

// Read-only metadata for the exact, already guarded 111-byte CSP wrapper.
// Its sole stack allocation is 0x48; the IAT CALL adds another 8 bytes.
// The caller must obtain _AddressOfReturnAddress() in HookInvalidate itself.
// This never walks an arbitrary stack and never changes input/native state.
namespace BrushLabOrigin {
constexpr uintptr_t ParentReturnOffset=0x50;
inline uint32_t WrapperReturn() noexcept { return BrushLabProfileV2::Active().paint.InvalidateWrapperReturn; }
inline uint32_t DirtyReturn() noexcept { return BrushLabProfileV2::Active().paint.InvalidateDirtyReturn; }
inline uint32_t FullReturn() noexcept { return BrushLabProfileV2::Active().paint.InvalidateFullReturn; }
struct Result {bool known=false;uint32_t rva=0;};
inline Result Read(uintptr_t returnSlot,uint32_t caller,uintptr_t base,uintptr_t low,uintptr_t high) noexcept {
    const DWORD error=GetLastError();Result result{};
    const auto& prof=BrushLabProfileV2::Active();
    if(caller==prof.paint.InvalidateWrapperReturn&&base&&!(returnSlot&7)&&low<high&&returnSlot>=low&&
       returnSlot<=UINTPTR_MAX-ParentReturnOffset-sizeof(uintptr_t)) {
        const auto parentSlot=returnSlot+ParentReturnOffset;
        if(parentSlot>=low&&parentSlot<high&&high-parentSlot>=sizeof(uintptr_t)) {
            __try {
                const auto address=*reinterpret_cast<const uintptr_t*>(parentSlot);
                if(address>=base&&address-base>=prof.textBegin&&address-base<prof.textVirtualEnd)result={true,static_cast<uint32_t>(address-base)};
            } __except(EXCEPTION_EXECUTE_HANDLER) {}
        }
    }
    SetLastError(error);return result;
}
inline Result ReadCurrent(uintptr_t returnSlot,uint32_t caller,uintptr_t base) noexcept {
    const DWORD error=GetLastError();ULONG_PTR low=0,high=0;
    GetCurrentThreadStackLimits(&low,&high);
    const auto result=Read(returnSlot,caller,base,low,high);SetLastError(error);return result;
}
inline unsigned Bucket(const Result& result) noexcept {
    if(!result.known)return 3;
    const auto& p=BrushLabProfileV2::Active().paint;
    if(result.rva==p.InvalidateDirtyReturn)return 0;
    if(result.rva==p.InvalidateFullReturn)return 1;
    return 2;
}
}
