#pragma once
#include "bridge/csp_snapshot.h"
namespace vhsv::csp_515_6a80 {
// Gate the first private getter trial to the exact cases validated offline.
// The caller also verifies executable identity, current instruction bytes and
// the record layout before reaching this check. No target object is retained.
inline bool profile_reference_counts_supported(std::uint32_t strong,std::uint32_t weak){
    // A temporary owning copy adds one signed 32-bit reference; the live
    // source must continue owning at least one reference when it is released.
    return strong>0&&strong<0x7fffffffu&&weak>0&&weak<=0x7fffffffu;
}
inline bool native_read_case_supported(const SelectionSnapshot& snapshot,bool on_host_ui_thread,
    bool profile_ownership_verified=false){
    if(!on_host_ui_thread||snapshot.active<0||snapshot.active>1)return false;
    const auto& color=snapshot.colors[static_cast<unsigned>(snapshot.active)];
    if(color.profile_object||color.profile_control){
        if(!color.profile_object||!color.profile_control||!profile_ownership_verified)return false;
    }
    return (color.source_model==1&&(color.valid_caches&1u))
        ||(color.source_model==3&&(color.valid_caches&4u));
}
}
