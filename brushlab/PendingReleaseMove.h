#pragma once
#include <windows.h>
#include <cstdint>

namespace BrushLabPendingRelease {
// A native, same-position MOVE can carry the time of the real UP waiting next
// in the source journal. Neither the MOVE nor this decision consumes that UP.
struct Message {
    POINT screen;
    DWORD time;
    uint64_t dispatchQpc;
};

template<class LastMove,class SourcePacket>
bool SameQueuedEndpoint(const LastMove& last,const SourcePacket& up,const Message& current,
             uint64_t floor,uint64_t published,uint64_t session,uint64_t context) noexcept {
    if (!floor || floor==UINT64_MAX || published!=floor+1 || !session ||
        last.sequence!=floor || up.sequence!=published || last.session!=session ||
        up.session!=session || up.context!=context) return false;
    if (!last.completed || last.added || last.message!=WM_MOUSEMOVE || up.message!=WM_LBUTTONUP ||
        up.sourceTime==last.sourceTime ||
        DWORD(up.sourceTime-last.sourceTime)>45000) return false;
    if (!last.qpc || !up.observedQpc || current.dispatchQpc<last.qpc || current.dispatchQpc<up.observedQpc) return false;
    return last.x==up.x && last.y==up.y && up.x==current.screen.x && up.y==current.screen.y;
}
// An older or future-dated message cannot start a deferred release. The
// presentation burst bound only selects a candidate. Windows origin, endpoint,
// physical button state and a subsequent exact original UP are checked separately.
enum class Timing { Unrelated, SameTick, LaterTick };
inline Timing ClassifyTime(DWORD messageTick,DWORD sourceUpTick,DWORD ownerTick,DWORD burstLimit) noexcept {
    if(messageTick==sourceUpTick)return Timing::SameTick;
    const DWORD queued=messageTick-sourceUpTick;
    const DWORD elapsed=ownerTick-sourceUpTick;
    return queued<=burstLimit && queued<=elapsed && elapsed<=45000 ? Timing::LaterTick : Timing::Unrelated;
}

template<class LastMove,class SourcePacket>
bool Matches(const LastMove& last,const SourcePacket& up,const Message& current,
             uint64_t floor,uint64_t published,uint64_t session,uint64_t context) noexcept {
    return current.time==up.sourceTime && SameQueuedEndpoint(last,up,current,floor,published,session,context);
}

inline bool NativeOrder(DWORD lastMove,DWORD realUp,DWORD strokeStart) noexcept {
    return static_cast<int32_t>(realUp-lastMove)>=0 && DWORD(realUp-strokeStart)<=45000;
}

struct ExpectedUp {
    uint64_t session{},context{},sequence{},observedQpc{},moveDispatchQpc{};
    DWORD sourceTime{};
    POINT point{};

    template<class SourcePacket>
    void Remember(const SourcePacket& up,uint64_t dispatchQpc) noexcept {
        session=up.session;context=up.context;sequence=up.sequence;observedQpc=up.observedQpc;
        moveDispatchQpc=dispatchQpc;sourceTime=up.sourceTime;point={up.x,up.y};
    }
    template<class SourcePacket>
    bool IsNext(const SourcePacket& current,const MSG& dispatch,uint64_t dispatchQpc,
                uint64_t floor,uint64_t found,uint64_t liveSession,uint64_t liveContext) const noexcept {
        return sequence && floor==sequence-1 && found==floor && liveSession==session && liveContext==context &&
            current.sequence==sequence && current.session==session && current.context==context &&
            current.observedQpc==observedQpc && dispatchQpc>=moveDispatchQpc && moveDispatchQpc>=observedQpc &&
            current.message==WM_LBUTTONUP && dispatch.message==WM_LBUTTONUP && dispatch.wParam==0 &&
            current.sourceTime==sourceTime && dispatch.time==sourceTime && !current.extraInfo &&
            current.x==point.x && current.y==point.y && dispatch.pt.x==point.x && dispatch.pt.y==point.y;
    }
};

}
