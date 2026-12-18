#pragma once
#include "InputJournal.h"
#include "WindowScope.h"
#include <windows.h>
#include <memory>

namespace BrushLabInput {
enum class HistoryOutcome { Recorded,WrongOwner,DuplicateMessage,Unavailable,Capacity,InvalidPacket,JournalRefused };
struct HistoryResult {HistoryOutcome outcome=HistoryOutcome::Unavailable;uint32_t available=0,stored=0,error=0;};

// Must be called by the pointer message's real owner BEFORE fetching its next
// message. This is not a background pen collector and does not install hooks.
// The token identifies one REMOVED message in the future host adapter; it is
// not a hardware sequence. No coordinate-based deduplication or guessed pressure.
class PenHistoryCapture {
public:
    using Reader=decltype(&GetPointerPenInfoHistory);
    PenHistoryCapture(HWND target,DWORD owner,uint64_t session,uint64_t context,size_t capacity):
        target_(target),owner_(owner),session_(session),context_(context),capacity_(capacity){
        DWORD process=0;
        if(!target||!owner||GetWindowThreadProcessId(target,&process)!=owner||process!=GetCurrentProcessId()||
            !session||!context||!capacity||capacity>4096)throw std::invalid_argument("invalid pointer history owner");
        buffer_=std::make_unique<POINTER_PEN_INFO[]>(capacity);
    }
    HistoryResult Capture(UINT32 pointerId,uint64_t removedMessageToken,UINT message,uint64_t observedQpc,
        Journal& journal,Reader reader=&GetPointerPenInfoHistory)noexcept{
        return Capture(pointerId,removedMessageToken,message,observedQpc,journal,target_,reader);
    }
    HistoryResult Capture(UINT32 pointerId,uint64_t removedMessageToken,UINT message,uint64_t observedQpc,
        Journal& journal,HWND messageTarget,Reader reader=&GetPointerPenInfoHistory)noexcept{
        const DWORD priorError=GetLastError();
        struct Restore {DWORD error;~Restore(){SetLastError(error);}} restore{priorError};
        HistoryResult result{};
        DWORD process=0,targetProcess=0;
        if(GetCurrentThreadId()!=owner_||!messageTarget||
            GetWindowThreadProcessId(target_,&process)!=owner_||process!=GetCurrentProcessId()||
            GetWindowThreadProcessId(messageTarget,&targetProcess)!=owner_||targetProcess!=GetCurrentProcessId()||
            (messageTarget!=target_&&RootOwner(messageTarget)!=target_))
            return {HistoryOutcome::WrongOwner};
        if(!removedMessageToken||removedMessageToken<=lastMessage_){result.outcome=HistoryOutcome::DuplicateMessage;return result;}
        lastMessage_=removedMessageToken;
        UINT32 available=0;
        if(!reader(pointerId,&available,nullptr)){result.error=GetLastError();incomplete_=true;return result;}
        result.available=available;
        if(!available){incomplete_=true;return result;}
        if(available>capacity_){result.outcome=HistoryOutcome::Capacity;incomplete_=true;return result;}
        UINT32 count=static_cast<UINT32>(capacity_);
        if(!reader(pointerId,&count,buffer_.get())){result.error=GetLastError();incomplete_=true;return result;}
        result.available=count;
        // Success with count > capacity means Windows only filled a truncated
        // newest suffix. Never silently publish that suffix as a complete batch.
        if(count>capacity_){result.outcome=HistoryOutcome::Capacity;incomplete_=true;return result;}
        if(!count||count!=available){incomplete_=true;return result;}
        for(UINT32 i=0;i<count;++i){const auto& p=buffer_[i].pointerInfo;
            if(p.pointerType!=PT_PEN||p.pointerId!=pointerId||p.hwndTarget!=messageTarget){
                result.outcome=HistoryOutcome::InvalidPacket;incomplete_=true;return result;}}
        for(UINT32 i=count;i>0;--i){const auto& pen=buffer_[i-1];const auto& info=pen.pointerInfo;
            Packet p{};p.source=Source::PenHistory;p.session=session_;p.context=context_;p.observedQpc=observedQpc;
            p.fields=ScreenPosition|SourceMilliseconds|PointerIdentity|NativePointerCoordinates;
            p.x=info.ptPixelLocation.x;p.y=info.ptPixelLocation.y;p.rawX=info.ptPixelLocationRaw.x;p.rawY=info.ptPixelLocationRaw.y;
            p.himetricX=info.ptHimetricLocation.x;p.himetricY=info.ptHimetricLocation.y;
            p.rawHimetricX=info.ptHimetricLocationRaw.x;p.rawHimetricY=info.ptHimetricLocationRaw.y;
            p.sourceTime=info.dwTime;p.message=message;p.nativeFlags=info.pointerFlags;
            p.device=reinterpret_cast<uintptr_t>(info.sourceDevice);if(info.sourceDevice)p.fields|=Device;
            p.targetWindow=reinterpret_cast<uintptr_t>(info.hwndTarget);p.pointerId=info.pointerId;p.frameId=info.frameId;
            p.keyStates=info.dwKeyStates;p.buttonChange=static_cast<uint32_t>(info.ButtonChangeType);
            p.inputData=info.InputData;p.historyCount=info.historyCount;
            p.nativePerformanceCount=info.PerformanceCount;if(info.PerformanceCount)p.fields|=NativePerformanceCount;
            p.penFlags=pen.penFlags;p.penMask=pen.penMask;
            if(pen.penMask&PEN_MASK_PRESSURE){p.fields|=Pressure;p.pressure=pen.pressure;}
            if(pen.penMask&PEN_MASK_ROTATION){p.fields|=Rotation;p.rotation=pen.rotation;}
            if(pen.penMask&PEN_MASK_TILT_X){p.fields|=TiltX;p.tiltX=pen.tiltX;}
            if(pen.penMask&PEN_MASK_TILT_Y){p.fields|=TiltY;p.tiltY=pen.tiltY;}
            if(!journal.Append(p,owner_)){result.outcome=HistoryOutcome::JournalRefused;incomplete_=true;return result;}
            ++result.stored;
        }
        result.outcome=HistoryOutcome::Recorded;return result;
    }
    bool Incomplete()const noexcept{return incomplete_;}
private:
    HWND target_;DWORD owner_;uint64_t session_,context_,lastMessage_=0;
    size_t capacity_;std::unique_ptr<POINTER_PEN_INFO[]> buffer_;bool incomplete_=false;
};
}
