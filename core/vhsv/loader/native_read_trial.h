#pragma once
#include "bridge/csp_host_table.h"
#include "bridge/csp_native_read_gate.h"
#include <windows.h>
#include <cstring>

namespace vhsv::loader {
struct NativeReadTrial {
    bool called=false;
    bool succeeded=false;
    csp_515_6a80::RawChannels rgb{};
    bool profile_present=false;
    std::uint32_t profile_strong_before=0,profile_strong_after=0;
    bool profile_after_read=false,selection_unchanged=false;
    const char* status="not_filter_run";
};
inline NativeReadTrial trial_current_rgb(std::uintptr_t base,
    const csp_515_6a80::SelectionSnapshot& snapshot,bool on_host_ui_thread){
    using namespace csp_515_6a80;
    NativeReadTrial result;
    if(!on_host_ui_thread){result.status="not_foreground_host_ui_thread";return result;}
    if(snapshot.active<0||snapshot.active>1){result.status="unsupported_target";return result;}
    const auto& color=snapshot.colors[static_cast<unsigned>(snapshot.active)];
    struct ProfileControl{std::uint64_t vtable;std::uint32_t strong,weak;};
    static_assert(sizeof(ProfileControl)==16);
    const auto read_memory=[](std::uintptr_t address,auto& value){
        SIZE_T size=0;
        return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(address),&value,sizeof value,&size)
            &&size==sizeof value;
    };
    bool ownership_verified=false;
    result.profile_present=color.profile_object||color.profile_control;
    if(result.profile_present){
        if(!color.profile_object||!color.profile_control||color.profile_control%8){
            result.status="unsupported_profile_pointer_pair";return result;
        }
        ProfileControl first{},second{};
        if(!read_memory(color.profile_control,first)||!read_memory(color.profile_control,second)
           ||std::memcmp(&first,&second,sizeof first)||!profile_reference_counts_supported(first.strong,first.weak)){
            result.status="profile_references_unreadable_unstable_or_invalid";return result;
        }
        result.profile_strong_before=first.strong;
        ownership_verified=true;
    }
    if(!native_read_case_supported(snapshot,on_host_ui_thread,ownership_verified)){
        result.status="unsupported_color_model_or_cache";return result;
    }
    const auto& ht=vhsv::host_table();
    if(!ht.is_profile_v2){
        struct Signature{std::uint32_t rva;const char* hex;};
        constexpr Signature signatures[]{
            {0x1bfcc50,"48895c240848896c2410488974241848897c24204154415641574883ec20488d"},
            {0x1cecd90,"40534881ece0000000488bd9e82ffcffff837808ff7534488d4c2420e86f00f1"},
            {0x1cec890,"48895c2408574881ec800000004863fa488bd983ff01771ee8230100004c8d04"},
            {0x1cec9d0,"4881ec08010000488b054ae94d034833c448898424f0000000488b0558998803"},
            {0x1bfcf10,"40534883ec20488d0513869a02488901488b59584885db743748897c2430bfff"},
            {0x1bfd2f0,"48895c2418564883ec40f6410c01488bf2488bd90f85ee00000083790802755a"}
        };
        for(const auto& signature:signatures){
            std::array<unsigned char,32> actual{},expected{};
            const auto nibble=[](char x){return x<='9'?x-'0':x-'a'+10;};
            for(unsigned i=0;i<expected.size();++i)
                expected[i]=static_cast<unsigned char>((nibble(signature.hex[2*i])<<4)|nibble(signature.hex[2*i+1]));
            SIZE_T size=0;
            if(!ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(base+signature.rva),actual.data(),actual.size(),&size)
                ||size!=actual.size()||actual!=expected){
                result.status="native_code_differs_or_unreadable";return result;
            }
        }
    }
    alignas(16) RawChannels out{0xcdcdcdcd,0xcdcdcdcd,0xcdcdcdcd};
    using Getter=RawChannels* (*)(RawChannels*);
    const auto getter=reinterpret_cast<Getter>(base+ht.fn_read_color_g);
    result.called=true;
    if(getter(&out)!=&out){result.status="native_return_pointer_mismatch";return result;}
    if(result.profile_present){
        ProfileControl after{};
        result.profile_after_read=read_memory(color.profile_control,after);
        if(result.profile_after_read)result.profile_strong_after=after.strong;
    }
    std::uintptr_t singleton=0;SelectionSnapshot after{};
    result.selection_unchanged=read_memory(base+ht.rva_color_singleton,singleton)&&singleton
        &&vhsv::read_host_selection_snapshot(singleton,after)&&!std::memcmp(&snapshot,&after,sizeof after);
    result.rgb=out;result.succeeded=true;result.status="returned";
    return result;
}
}
