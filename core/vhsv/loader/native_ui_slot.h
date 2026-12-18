#pragma once
#include "loader/native_ui_patch_lock.h"
#include <windows.h>
#include <cstdint>
namespace vhsv::loader {
// Atomic pointer replacement of an exact-host virtual slot. The callback must
// dispatch to the original function for every object except the retained wheel.
// Serializes all VirtualProtect transitions with NativeUiRedirect via native_ui_patch_mutex().
class NativeUiSlot {
    void* volatile* slot_=nullptr;void* original_=nullptr;void* replacement_=nullptr;
    DWORD protection_=0;bool installed_=false;
    // Caller must hold native_ui_patch_mutex().
    bool exchange_locked(void* from,void* to)noexcept{
        DWORD old=0,ignored=0;
        if(!protect_memory(const_cast<void**>(slot_),sizeof(void*),PAGE_READWRITE,&old))return false;
        const bool ok=InterlockedCompareExchangePointer(slot_,to,from)==from;
        const bool restored=protect_memory(const_cast<void**>(slot_),sizeof(void*),protection_,&ignored)!=FALSE;
        installed_=*slot_==replacement_;return ok&&restored;
    }
public:
    bool prepare(std::uintptr_t slot,std::uintptr_t expected,void* replacement)noexcept{
        std::lock_guard lock(native_ui_patch_mutex());
        if(slot_||!slot||slot%alignof(void*)!=0)return false;
        MEMORY_BASIC_INFORMATION region{};
        if(!VirtualQuery(reinterpret_cast<void*>(slot),&region,sizeof region))return false;
        const auto base=reinterpret_cast<std::uintptr_t>(region.BaseAddress);
        const auto protect=region.Protect&0xffu;
        const bool readable=(protect==PAGE_READONLY||protect==PAGE_READWRITE||protect==PAGE_WRITECOPY
            ||protect==PAGE_EXECUTE_READ||protect==PAGE_EXECUTE_READWRITE||protect==PAGE_EXECUTE_WRITECOPY)
            &&!(region.Protect&(PAGE_GUARD|PAGE_NOACCESS));
        if(region.State!=MEM_COMMIT||!readable||region.Protect!=PAGE_READONLY
           ||slot<base||slot-base>region.RegionSize||sizeof(void*)>region.RegionSize-(slot-base))return false;
        if(*reinterpret_cast<std::uintptr_t*>(slot)!=expected)return false;
        slot_=reinterpret_cast<void* volatile*>(slot);original_=reinterpret_cast<void*>(expected);
        replacement_=replacement;protection_=region.Protect;return true;
    }
    void reset_uninstalled()noexcept{
        std::lock_guard lock(native_ui_patch_mutex());
        if(installed_)return;
        slot_=nullptr;original_=nullptr;replacement_=nullptr;protection_=0;
    }
    bool install()noexcept{
        std::lock_guard lock(native_ui_patch_mutex());
        return slot_&&!installed_&&exchange_locked(original_,replacement_);
    }
    bool restore()noexcept{
        std::lock_guard lock(native_ui_patch_mutex());
        return !installed_||exchange_locked(replacement_,original_);
    }
};
}
