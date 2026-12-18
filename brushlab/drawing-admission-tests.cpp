#define NOMINMAX
#include <windows.h>
#include <cassert>
#include <cstdio>
#include <initializer_list>
#include "DrawingKernel.h"
static unsigned forwards=0,natives=0;
static BrushRow::Refusal Original(void* c,int32_t x,int32_t end,int32_t y,BrushRow::Sample sample,BrushRow::Stats& stats){
    (void)c;(void)x;(void)end;(void)y;(void)sample;(void)stats;++forwards;return BrushRow::Refusal::Arguments;
}
static void Native(void*,uint32_t*,uint32_t*){++natives;assert(false&&"Fully resident candidate must not delegate");}
int main(){
    using BrushRow::Store;
    void* denied=VirtualAlloc(nullptr,4096,MEM_RESERVE|MEM_COMMIT,PAGE_NOACCESS);assert(denied);
    BrushRow::Stats stats{13,17,19};bool candidate=true;
    assert(BrushLabDrawing::Dispatch(Original,false,true,denied,0,63,0,Native,stats,candidate)==BrushRow::Refusal::Arguments&&!candidate);
    assert(BrushLabDrawing::Dispatch(Original,true,false,denied,0,63,0,Native,stats,candidate)==BrushRow::Refusal::Arguments&&!candidate);
    assert(BrushLabDrawing::Dispatch(Original,true,true,denied,0,6,0,Native,stats,candidate)==BrushRow::Refusal::Arguments&&!candidate);
    assert(stats.resident==13&&stats.nativeSample==17&&stats.batched==19&&forwards==3);
    unsigned char ctx[0x300]{},reader[0x140]{},ar[0x80]{},cr[0x80]{};uint16_t alpha[256]{};uint8_t rgb[256*4]{};
    auto* pixels=static_cast<uint8_t*>(VirtualAlloc(nullptr,2*65536,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));assert(pixels);
    memset(pixels,255,65536);DWORD old=0;assert(VirtualProtect(pixels+65536,65536,PAGE_NOACCESS,&old));
    for(auto off:{0x1d0,0x1dc})Store<int32_t>(ctx,off,1);
    Store<uint32_t>(ctx,0x22c,0x10);Store<uint32_t>(ctx,0x1e4,32768);Store<uint32_t>(ctx,0x1e0,32768);
    Store<int32_t>(ctx,0x1fc,256);Store<int32_t>(ctx,0x200,256);
    Store<int32_t>(ctx,0x20c,80<<15);Store<int32_t>(ctx,0x21c,80<<15);Store<int32_t>(ctx,0x210,100<<15);Store<int32_t>(ctx,0x220,101<<15);
    Store<int32_t>(ctx,0x214,4096);Store<int32_t>(ctx,0x224,4096);
    Store<void*>(ctx,0xb8,reader);Store<void*>(ctx,0x148,ar);Store<void*>(ctx,0x150,cr);
    Store<void*>(ar,0x58,alpha);Store<void*>(cr,0x60,rgb);Store<void*>(reader,0x50,pixels);
    Store<int32_t>(reader,0x38+0x40,256);Store<int32_t>(reader,0x38+0x44,256);Store<int32_t>(reader,0x38+0x58,65536);
    Store<int32_t>(reader,0x38+0x5c,1);Store<int32_t>(reader,0x38+0x60,256);Store<int32_t>(reader,0x38+0x64,1);Store<int32_t>(reader,0x38+0x68,256);
    stats={};assert(BrushLabDrawing::Dispatch(Original,true,true,ctx,0,255,31,Native,stats,candidate)==BrushRow::Refusal::None&&candidate);
    assert(stats.resident==256&&stats.nativeSample==0&&stats.batched==256&&natives==0);
    for(unsigned i=0;i<256;++i)assert(alpha[i]==32768&&rgb[i*4]==0&&rgb[i*4+1]==0&&rgb[i*4+2]==0);
    // Published grayscale cursor is retained despite no grayscale dereference.
    auto* last=BrushRow::Load<uint8_t*>(reader,0x38+0x28);assert(last>=pixels+65536&&last<pixels+2*65536);
    // Unequal endpoints must read the actual gray plane, never skip it.
    assert(VirtualProtect(pixels+65536,65536,PAGE_READWRITE,&old));memset(pixels+65536,127,65536);
    Store<uint32_t>(ctx,0x24c,255);Store<uint32_t>(ctx,0x250,46);Store<uint32_t>(ctx,0x254,46);
    for(auto off:{0x25c,0x260,0x264})Store<uint32_t>(ctx,off,255);
    for(unsigned run=0;run<5;++run){
        Store<int32_t>(ctx,0x20c,80<<15);Store<int32_t>(ctx,0x21c,80<<15);memset(alpha,0,sizeof alpha);memset(rgb,0,sizeof rgb);stats={};
        assert(BrushLabDrawing::Dispatch(Original,true,true,ctx,0,255,31,Native,stats,candidate)==BrushRow::Refusal::None&&candidate);
        const auto expected=BrushRow::ColorPair(0xff2e2e,0xffffff).Apply((127*257u+1u)>>1);
        for(unsigned i=0;i<256;++i)assert(alpha[i]==32768&&rgb[i*4]==uint8_t(expected)&&rgb[i*4+1]==uint8_t(expected>>8)&&rgb[i*4+2]==uint8_t(expected>>16));
    }
    assert(BrushLabLookup::telemetry.lookupRows>=3);
    assert(VirtualFree(pixels,0,MEM_RELEASE)&&VirtualFree(denied,0,MEM_RELEASE));
    puts("PASS ASan: dormant/foreign contexts inaccessible; 256 constant-ink pixels read no PAGE_NOACCESS grayscale plane; exact coverage and published gray cursor retained");
}
