#pragma once
#include "loader/native_ui_patch_lock.h"
#include <windows.h>
#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <intrin.h>

namespace vhsv::loader {
// Only redirects an entire, fingerprinted RIP-relative LEA or direct CALL.
// No displaced instructions, stack frames or original function prologues move.
// All VirtualProtect and code-edit transitions serialize under native_ui_patch_mutex().
class NativeUiRedirect {
    std::uintptr_t site_=0;unsigned size_=0,displacement_=0;
    std::uintptr_t block_=0;
    unsigned char* relay_=nullptr;
    DWORD original_protection_=0;
    std::array<unsigned char,16> original_{},replacement_{};
    std::int32_t original_rel32_=0,replacement_rel32_=0;
    bool aligned16_=true;
    bool installed_=false,ever_installed_=false;
    std::array<unsigned char,3> opcode_{};
    bool matches_live(const unsigned char* block16,std::int32_t rel32)const noexcept{
        if(aligned16_)return std::memcmp(reinterpret_cast<void*>(block_),block16,16)==0;
        std::int32_t live=0;
        std::memcpy(&live,reinterpret_cast<void*>(site_+displacement_),4);
        return std::memcmp(reinterpret_cast<void*>(site_),opcode_.data(),displacement_)==0&&live==rel32;
    }
    // Caller must hold native_ui_patch_mutex().
    bool write_locked(const unsigned char* expected,const unsigned char* desired,
                      std::int32_t expected_rel32,std::int32_t desired_rel32)noexcept{
        if(std::memcmp(reinterpret_cast<void*>(site_),opcode_.data(),displacement_))return false;
        if(aligned16_){
            if(std::memcmp(reinterpret_cast<void*>(block_),expected,16))return false;
            DWORD protection=0,ignored=0;
            if(!protect_memory(reinterpret_cast<void*>(block_),16,PAGE_EXECUTE_READWRITE,&protection))return false;
            alignas(16) long long compare[2]{},next[2]{};
            std::memcpy(compare,expected,16);std::memcpy(next,desired,16);
            const bool exchanged=_InterlockedCompareExchange128(reinterpret_cast<volatile long long*>(block_),next[1],next[0],compare)!=0;
            FlushInstructionCache(GetCurrentProcess(),reinterpret_cast<void*>(block_),16);
            const bool restored=protect_memory(reinterpret_cast<void*>(block_),16,original_protection_,&ignored)!=FALSE;
            return exchanged&&restored&&std::memcmp(reinterpret_cast<void*>(block_),desired,16)==0;
        }
        std::int32_t live=0;
        std::memcpy(&live,reinterpret_cast<void*>(site_+displacement_),4);
        if(live!=expected_rel32)return false;
        DWORD protection=0,ignored=0;
        if(!protect_memory(reinterpret_cast<void*>(site_+displacement_),4,PAGE_EXECUTE_READWRITE,&protection))return false;
        const long prev=_InterlockedCompareExchange(
            reinterpret_cast<volatile long*>(site_+displacement_),
            static_cast<long>(desired_rel32),
            static_cast<long>(expected_rel32));
        FlushInstructionCache(GetCurrentProcess(),reinterpret_cast<void*>(site_),size_);
        const bool restored=protect_memory(reinterpret_cast<void*>(site_+displacement_),4,original_protection_,&ignored)!=FALSE;
        std::memcpy(&live,reinterpret_cast<void*>(site_+displacement_),4);
        return prev==static_cast<long>(expected_rel32)&&restored&&live==desired_rel32;
    }
public:
    bool prepare(std::uintptr_t site,const unsigned char* expected,unsigned size,unsigned displacement,void* target){
        std::lock_guard lock(native_ui_patch_mutex());
        if(site_||!site||!expected||size>7||size!=displacement+4)return false;
        if(displacement>opcode_.size())return false;
        const bool use_aligned16=(((site+displacement)&15)+4<=16)&&IsProcessorFeaturePresent(PF_COMPARE_EXCHANGE128);
        const auto block=(site+displacement)&~std::uintptr_t(15);
        MEMORY_BASIC_INFORMATION region{};
        if(!VirtualQuery(reinterpret_cast<void*>(site),&region,sizeof region))return false;
        const auto region_base=reinterpret_cast<std::uintptr_t>(region.BaseAddress);
        const auto region_end=region_base+region.RegionSize;
        if(region.State!=MEM_COMMIT||region.Protect!=PAGE_EXECUTE_READ
           ||(region.Protect&(PAGE_GUARD|PAGE_NOACCESS))
           ||region_end<region_base||site<region_base||site+size>region_end)return false;
        if(use_aligned16&&(block<region_base||block+16>region_end))return false;
        if(std::memcmp(reinterpret_cast<void*>(site),expected,size))return false;
        // A relay becomes permanent once installed: the native deferred queue may
        // retain a callback after restore. If preparation fails before installation,
        // release the relay immediately so a retry can succeed cleanly.
        constexpr std::uintptr_t step=65536;
        const auto aligned=site&~(step-1);
        auto try_alloc=[&](std::uintptr_t candidate)->unsigned char*{
            if(candidate<step)return nullptr;
            auto* p=static_cast<unsigned char*>(VirtualAlloc(reinterpret_cast<void*>(candidate),4096,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
            if(!p)return nullptr;
            const auto diff=reinterpret_cast<std::intptr_t>(p)-static_cast<std::intptr_t>(site+size);
            if(diff<(std::numeric_limits<std::int32_t>::min)()||diff>(std::numeric_limits<std::int32_t>::max)()){
                VirtualFree(p,0,MEM_RELEASE);
                return nullptr;
            }
            return p;
        };
        unsigned char* relay=nullptr;
        for(std::uintptr_t delta=step;delta<0x70000000&&!relay;delta+=step){
            if(aligned<=(std::numeric_limits<std::uintptr_t>::max)()-delta)
                relay=try_alloc(aligned+delta);
            if(!relay&&aligned>delta)
                relay=try_alloc(aligned-delta);
        }
        if(!relay)return false;
        const unsigned char jump[]={0xff,0x25,0,0,0,0};
        std::memcpy(relay,jump,sizeof jump);std::memcpy(relay+6,&target,sizeof target);
        DWORD ignored=0;
        if(!protect_memory(relay,4096,PAGE_EXECUTE_READ,&ignored)){VirtualFree(relay,0,MEM_RELEASE);return false;}
        FlushInstructionCache(GetCurrentProcess(),relay,14);
        const auto diff=reinterpret_cast<std::intptr_t>(relay)-static_cast<std::intptr_t>(site+size);
        if(diff<(std::numeric_limits<std::int32_t>::min)()||diff>(std::numeric_limits<std::int32_t>::max)()){
            VirtualFree(relay,0,MEM_RELEASE);
            return false;
        }
        original_protection_=region.Protect;
        site_=site;block_=block;relay_=relay;size_=size;displacement_=displacement;
        aligned16_=use_aligned16;
        std::memcpy(opcode_.data(),expected,displacement);
        std::memcpy(&original_rel32_,expected+displacement,4);
        const auto relative=static_cast<std::int32_t>(diff);
        replacement_rel32_=relative;
        if(aligned16_){
            std::memcpy(original_.data(),reinterpret_cast<void*>(block_),16);replacement_=original_;
            std::memcpy(replacement_.data()+(site+displacement-block_),&relative,4);
        }
        return true;
    }
    // Profile v2 helper: verifies the live CALL (e8) or RIP-relative LEA (48 8d 05/15)
    // decodes to expected_target, then prepares the exact redirect.
    bool prepare_target(std::uintptr_t site,unsigned size,unsigned displacement,std::uintptr_t expected_target,void* target){
        if(!site||!expected_target||size>7||size!=displacement+4)return false;
        unsigned char live[7]{};
        SIZE_T got=0;
        if(!ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(site),live,size,&got)||got!=size)return false;
        if(size==5&&displacement==1){
            if(live[0]!=0xe8)return false;
        }else if(size==7&&displacement==3){
            if(live[0]!=0x48||live[1]!=0x8d||(live[2]!=0x05&&live[2]!=0x15))return false;
        }else{
            return false;
        }
        std::int32_t rel=0;
        std::memcpy(&rel,live+displacement,4);
        const auto decoded=static_cast<std::uintptr_t>(static_cast<std::intptr_t>(site+size)+rel);
        if(decoded!=expected_target)return false;
        return prepare(site,live,size,displacement,target);
    }
    void reset_uninstalled()noexcept{
        std::lock_guard lock(native_ui_patch_mutex());
        if(installed_||ever_installed_)return;
        if(relay_){VirtualFree(relay_,0,MEM_RELEASE);relay_=nullptr;}
        site_=0;block_=0;size_=0;displacement_=0;original_protection_=0;
        original_={};replacement_={};opcode_={};
        original_rel32_=0;replacement_rel32_=0;aligned16_=true;
    }
    bool install()noexcept{
        std::lock_guard lock(native_ui_patch_mutex());
        if(!site_||installed_)return false;
        // Even on a protection-restoration failure, remember that bytes could
        // already be installed so the caller can restore them.
        const bool ok=write_locked(original_.data(),replacement_.data(),original_rel32_,replacement_rel32_);
        installed_=matches_live(replacement_.data(),replacement_rel32_);
        if(installed_)ever_installed_=true;
        return ok;
    }
    bool restore()noexcept{
        std::lock_guard lock(native_ui_patch_mutex());
        if(!installed_)return true;
        const bool ok=write_locked(replacement_.data(),original_.data(),replacement_rel32_,original_rel32_);
        if(matches_live(original_.data(),original_rel32_))installed_=false;
        return ok;
    }
};
}
