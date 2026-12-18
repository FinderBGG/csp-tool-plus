#pragma once
#include "bridge/csp_native_read_gate.h"
namespace vhsv::csp_515_6a80 {
inline bool write_trial_supported(const SelectionSnapshot& snapshot,bool read_verified,std::int32_t marker){
    return read_verified&&snapshot.active==0&&snapshot.opacity[0]==0xffffffffu&&marker==0;
}
inline bool same_color_source(const ColorRecord& a,const ColorRecord& b){
    if(a.vtable!=b.vtable||a.source_model!=b.source_model
       ||a.profile_object!=b.profile_object||a.profile_control!=b.profile_control)return false;
    if(a.source_model==1)return (a.valid_caches&1u)&&(b.valid_caches&1u)&&a.rgb==b.rgb;
    if(a.source_model==3)return (a.valid_caches&4u)&&(b.valid_caches&4u)&&a.hsv==b.hsv;
    return a.valid_caches==b.valid_caches&&a.rgb==b.rgb&&a.hsv==b.hsv
        &&a.cmyk==b.cmyk&&a.hls==b.hls&&a.lab==b.lab;
}
inline bool same_selection_source(const SelectionSnapshot& a,const SelectionSnapshot& b){
    return a.active==b.active&&a.previous==b.previous&&a.opacity==b.opacity
        &&same_color_source(a.colors[0],b.colors[0])&&same_color_source(a.colors[1],b.colors[1]);
}
}
