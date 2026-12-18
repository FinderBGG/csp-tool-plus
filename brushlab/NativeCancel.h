#pragma once
#include "NativeCancelProfile.h"
#include <windows.h>
#include <cstdint>
#include <cstring>
#include <climits>

namespace BrushLabNativeCancel {
// This is an operation cancellation adapter, not a document/history editor.
// Its only write is the native handler's Running -> Cancelled transition.
inline bool Region(uintptr_t address,size_t size,bool writable=false) noexcept {
    if(!address||!size||address>UINTPTR_MAX-size)return false;
    const auto end=address+size;
    for(auto next=address;next<end;){
        MEMORY_BASIC_INFORMATION m{};
        if(!VirtualQuery(reinterpret_cast<const void*>(next),&m,sizeof m)||m.State!=MEM_COMMIT||
           (m.Protect&(PAGE_GUARD|PAGE_NOACCESS)))return false;
        const auto p=m.Protect&0xff;
        const bool write=p==PAGE_READWRITE||p==PAGE_WRITECOPY||p==PAGE_EXECUTE_READWRITE||p==PAGE_EXECUTE_WRITECOPY;
        const bool read=write||p==PAGE_READONLY||p==PAGE_EXECUTE_READ;
        if(!read||(writable&&!write))return false;
        const auto start=reinterpret_cast<uintptr_t>(m.BaseAddress);
        if(m.RegionSize>UINTPTR_MAX-start||start+m.RegionSize<=next)return false;
        next=start+m.RegionSize;
    }
    return true;
}
template<class T> inline bool Read(uintptr_t address,T& value) noexcept {
    if(!Region(address,sizeof value))return false;
    __try{std::memcpy(&value,reinterpret_cast<const void*>(address),sizeof value);return true;}
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
inline bool Cancel(uintptr_t base,void* hostObject,uintptr_t processProc) noexcept {
    namespace P=BrushLabNativeCancelProfile;
    const auto host=reinterpret_cast<uintptr_t>(hostObject);
    if(!BrushLabProfileV2::EnsureInitialized(base))return false;
    const auto& prof=BrushLabProfileV2::Active();
    if(!base||!prof.imageSize||base>UINTPTR_MAX-prof.imageSize||!host||processProc!=base+prof.cancel.Process)return false;
    ULONG_PTR stackLow=0,stackHigh=0;GetCurrentThreadStackLimits(&stackLow,&stackHigh);
    if((host&(alignof(uintptr_t)-1))||host<stackLow||host>UINTPTR_MAX-P::HostObjectBytes||
       host+P::HostObjectBytes>stackHigh||!Region(host,P::HostObjectBytes,true))return false;
    if(prof.source==CspProfileV2::ProfileSource::Builtin){
        for(const auto& g:P::Guards)if(!Region(base+g.rva,g.size))return false;
        for(const auto& g:P::PointerGuards)if(!Region(base+g.rva,sizeof(uintptr_t)))return false;
    }
    if(!P::Verify(base))return false;
    uintptr_t hostType=0,operation=0,control=0,operationType=0,controlType=0,heldObject=0,dialog=0,dialogControl=0,property=0;
    LONG strong=0,weak=0,state=0;
    if(!Read(host,hostType)||hostType!=base+prof.cancel.HostVtable||
       !Read(host+P::HostProperty,property)||property||
       !Read(host+P::HostOperation,operation)||!Read(host+P::HostControl,control)||!operation||!control||
       ((operation|control)&(alignof(uintptr_t)-1))||
       !Region(operation,P::OperationBytes)||!Region(control,P::ControlBytes,true)||
       !Read(operation,operationType)||operationType!=base+prof.cancel.OperationVtable||
       !Read(control,controlType)||controlType!=base+prof.cancel.ControlVtable||
       !Read(control+P::ControlObject,heldObject)||heldObject!=operation||
       !Read(control+P::ControlStrong,strong)||strong<=0||strong==LONG_MAX||
       !Read(control+P::ControlWeak,weak)||weak<=0||weak==LONG_MAX||
       !Read(operation+P::OperationDialog,dialog)||dialog||
       !Read(operation+P::OperationDialogControl,dialogControl)||dialogControl||
       !Read(operation+P::OperationState,state)||state!=P::Running||
       ((operation+P::OperationState)&(alignof(LONG)-1))||
       !Region(operation+P::OperationState,sizeof(LONG),true))return false;
    // The SDK owns both shared references for the whole synchronous FilterRun.
    // No callback, allocation, UI work or native call intervenes after validation.
    __try {
        return InterlockedCompareExchange(reinterpret_cast<volatile LONG*>(operation+P::OperationState),
            P::Cancelled,P::Running)==P::Running;
    }__except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
}
