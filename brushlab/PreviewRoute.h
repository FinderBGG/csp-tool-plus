#pragma once
#include "BrushHostProfileV2.h"
#include "QueueProfile.h"

namespace BrushLabPreviewRoute {
using Pair=BrushLabQueue::SharedPair;
enum Kind:unsigned {Unknown,Property,Subtool};
struct Layout {uint32_t configure,enqueue;unsigned manager,source,configureSource,enqueuePair,extent;};
inline Layout Get(Kind kind)noexcept{
    const auto& pv=BrushLabProfileV2::Active().preview;
    return kind==Property
        ? Layout{pv.PropConfigureReturn,pv.PropEnqueueReturn,0xc0,0x68,0x168,0x178,0x188}
        : Layout{pv.SubtoolConfigureReturn,pv.SubtoolEnqueueReturn,0x178,0x78,0x1f8,0x168,0x208};
}
inline bool Same(const Pair& a,const Pair& b)noexcept{return a.object==b.object&&a.control==b.control;}
struct Proof {
    Pair manager{},request{},source{};uintptr_t slot=0;unsigned channel=0;
    bool known=false;
};
// This frame exists only around the genuine native controller invocation.
// All pairs are borrowed from that invocation; none is a content/version key.
struct Frame {
    Frame* previous=nullptr;void* controller=nullptr;Kind kind=Unknown;
    unsigned expectedChannel=0;Proof configured{};bool returned=false,consumed=false;
    uint64_t configuration=0;
};
inline thread_local Frame* current=nullptr;
inline void Enter(Frame& frame,Kind kind,void* controller,unsigned channel)noexcept {
    frame.previous=current;frame.kind=kind;frame.controller=controller;frame.expectedChannel=channel;current=&frame;
}
inline void Leave(Frame& frame)noexcept {current=frame.previous;}
inline Proof Read(const Frame& frame,uintptr_t slot,uint32_t caller,uintptr_t base,
                  uintptr_t low,uintptr_t high,void* request,void* argument,bool enqueue)noexcept {
    const auto error=GetLastError();Proof out{};
    if((frame.kind!=Property&&frame.kind!=Subtool)||!frame.controller||
       !BrushLabQueueProfile::Image(base)||!slot||(slot&7)||low>=high||slot<low)return out;
        const auto layout=Get(frame.kind);
        if(caller!=(enqueue?layout.enqueue:layout.configure)||slot>UINTPTR_MAX-layout.extent||slot+layout.extent>high)return out;
    // Check the native argument's exact stack identity before reading any
    // locals. A matching return address alone does not establish this frame.
    if(argument!=reinterpret_cast<void*>(slot+(enqueue?layout.enqueuePair:layout.configureSource)))return out;
    __try {
        if(*reinterpret_cast<const uintptr_t*>(slot)!=base+caller) __leave;
        Proof p{};p.slot=slot;p.channel=frame.expectedChannel;
        if(p.channel<1||p.channel>(frame.kind==Property?3u:1u)) __leave;
        const auto owned=reinterpret_cast<uintptr_t>(frame.controller)+(frame.kind==Property?0x148+16*(p.channel-1):0xb8);
        p.request=*reinterpret_cast<const Pair*>(owned);
        p.manager=*reinterpret_cast<const Pair*>(slot+layout.manager);
        p.source=*reinterpret_cast<const Pair*>(slot+layout.source);
        if(!BrushLabQueueProfile::Strong(p.request)||!BrushLabQueueProfile::Strong(p.manager)||!BrushLabQueueProfile::Strong(p.source)) __leave;
        if(*static_cast<const uintptr_t*>(p.manager.object)!=base+BrushLabProfileV2::Active().queue.ManagerVtable) __leave;
        // The property controller also owns a distinct strong local selection.
        if(frame.kind==Property) {
            if(!Same(p.request,*reinterpret_cast<const Pair*>(slot+0x58))) __leave;
            unsigned matches=0;
            for(unsigned n=0;n<3;++n)if(Same(p.request,*reinterpret_cast<const Pair*>(reinterpret_cast<uintptr_t>(frame.controller)+0x148+16*n)))++matches;
            if(matches!=1) __leave;
        }
        // Subtool [rbp-8] is reused by native request allocation: it is NOT a
        // stable controller slot. The genuine controller wrapper supplies this.
        if(enqueue) {
            if(argument!=reinterpret_cast<void*>(slot+layout.enqueuePair)||request!=p.manager.object||
               !Same(p.request,*static_cast<const Pair*>(argument))) __leave;
        }else {
            if(argument!=reinterpret_cast<void*>(slot+layout.configureSource)||request!=p.request.object||
               !Same(p.source,*static_cast<const Pair*>(argument))) __leave;
        }
        p.known=true;out=p;
    }__except(EXCEPTION_EXECUTE_HANDLER){}
    SetLastError(error);return out;
}
inline Proof ReadCurrent(const Frame& frame,uintptr_t slot,uint32_t caller,uintptr_t base,void* request,void* argument,bool enqueue)noexcept {
    const auto error=GetLastError();ULONG_PTR low=0,high=0;GetCurrentThreadStackLimits(&low,&high);
    const auto result=Read(frame,slot,caller,base,low,high,request,argument,enqueue);SetLastError(error);return result;
}
inline bool Matches(const Frame& frame,const Proof& p)noexcept {
    return frame.returned&&!frame.consumed&&p.known&&frame.configured.known&&p.slot==frame.configured.slot&&
        p.channel==frame.configured.channel&&Same(p.manager,frame.configured.manager)&&
        Same(p.request,frame.configured.request)&&Same(p.source,frame.configured.source);
}
}
