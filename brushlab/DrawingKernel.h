#pragma once
#include "GrayLookupRow.h"

namespace BrushLabDrawing {
using Function=BrushRow::Refusal(*)(void*,int32_t,int32_t,int32_t,BrushRow::Sample,BrushRow::Stats&);
// Keep the main kernel's validation order before reading the color endpoints.
// Short rows retain the exact existing R67 implementation. Unequal endpoints
// use the new gray-dependent path, never the same-color skip-gray shortcut.
inline bool Eligible(void* c,int32_t start,int32_t end,BrushRow::Sample sample) noexcept {
    const int64_t length=int64_t(end)-start+1;
    if(!c||!sample||length<16||length>4096)return false;
    using BrushRow::Load;
    using BrushRow::CtxLoad;
    const auto flags=CtxLoad<uint32_t>(c,0x22c);
    if(!CtxLoad<int32_t>(c,0x1d0)||!(flags&0x10)||(flags&0x20)||Load<int32_t>(c,0x90)||
       CtxLoad<uint32_t>(c,0x1e4)>32768||CtxLoad<uint32_t>(c,0x1e0)>32768)return false;
    if(CtxLoad<int32_t>(c,0x2a0)||Load<void*>(c,0x158))return false;
    if(CtxLoad<int32_t>(c,0x268))return false;
    const auto r=CtxLoad<uint32_t>(c,0x24c),g=CtxLoad<uint32_t>(c,0x250),b=CtxLoad<uint32_t>(c,0x254);
    const auto r1=CtxLoad<uint32_t>(c,0x25c),g1=CtxLoad<uint32_t>(c,0x260),b1=CtxLoad<uint32_t>(c,0x264);
    return (r|g|b|r1|g1|b1)<=255;
}
inline BrushRow::Refusal Dispatch(Function original,bool active,bool exactCaller,void* c,int32_t start,
    int32_t end,int32_t y,BrushRow::Sample sample,BrushRow::Stats& stats,bool& candidate) {
    candidate=false;
    // Disabled / foreign callers do not read context, stats or clock.
    if(!active||!exactCaller||!Eligible(c,start,end,sample))return original(c,start,end,y,sample,stats);
    candidate=true;return BrushLabLookup::Try(c,start,end,y,sample,stats);
}
static_assert(sizeof(BrushRow::Stats)==12,"R67 Stats ABI");
static_assert(sizeof(BrushRow::Refusal)==4,"R67 Refusal ABI");
}
