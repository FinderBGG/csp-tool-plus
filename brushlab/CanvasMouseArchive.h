#pragma once
#include <windows.h>
#include <atomic>
#include <cstdint>
#include <memory>

namespace BrushLabInput {
enum class ArchiveStop : unsigned {
    None, CanvasUnavailable, Explicit, PrimaryEnded, Deadline, Focus, CaptureTransfer,
    Geometry, OutsideCanvas, Command, Capacity, InvalidSource, CaptureError, WriteFailed, HeldGestureUp,
    InitialPressUp
};
struct ArchivePoint {
    uint64_t qpc=0,extra=0;
    DWORD sourceTime=0,flags=0,message=0;
    LONG x=0,y=0;
};
// One mouse producer. Window callbacks only latch a terminal timestamp, never
// consume, acknowledge or forward records. Publication is append-only.
struct CanvasMouseArchive {
    HWND root=nullptr,canvas=nullptr,panel=nullptr;
    DWORD owner=0,process=0;
    RECT canvasRect{},rootRect{};
    uint64_t frequency=0,configuredQpc=0;
    static constexpr size_t MaxPoints=65536;
    size_t capacity=MaxPoints;
    std::unique_ptr<ArchivePoint[]> points;
    std::atomic<size_t> count{0};
    std::atomic<unsigned> strokes{0};
    std::atomic<uint64_t> progress{0}; // coherent count, completed strokes and open gesture
    std::atomic<uint64_t> stopQpc{0},activatedQpc{0},releaseSequence{0};
    std::atomic<unsigned> phase{0}; // unavailable, armed, passive tail, closed
    std::atomic<uint64_t> nativeUpScope{0};
    // Low two bits: idle / producer updating / finish this already-open stroke.
    // A generation changes on every ordinary publication. The owner never waits
    // for a producer and cannot attach to a different gesture during handoff.
    std::atomic<uint64_t> heldGate{0},currentDownIndex{0},heldStart{0},heldDownSequence{0},heldEndCount{0};
    std::atomic<HWND> heldCapture{nullptr};
    std::atomic<bool> heldAtInitialPress{false};
    static constexpr unsigned HeldLimitSeconds=5;
    std::atomic<HWND> releaseWindow{nullptr};
    uint64_t acceptedReleaseMessage=0,acceptedReleasePoints=0; // owner only
    std::atomic<ArchiveStop> reason{ArchiveStop::None};
    std::atomic<bool> saved{false};
    std::atomic<bool> down{false};

    bool Open()const noexcept{const auto p=phase.load(std::memory_order_acquire);return p==1||p==2;}
    bool HeldMode()const noexcept{return (heldGate.load(std::memory_order_acquire)&3)==2;}
    bool Tail()const noexcept{const auto p=phase.load(std::memory_order_acquire);return p==2||(p==1&&HeldMode());}
    static uint64_t Progress(uint64_t n,uint64_t complete,bool open)noexcept{
        return n|(complete<<32)|(uint64_t(open)<<63);
    }
    void Close(ArchiveStop why,uint64_t when)noexcept{
        if(phase.exchange(3,std::memory_order_acq_rel)!=3){
            reason.store(why,std::memory_order_relaxed);
            stopQpc.store(when,std::memory_order_release);
        }
    }
    void CheckDeadline(uint64_t now)noexcept{
        const auto start=activatedQpc.load(std::memory_order_acquire);
        if(start&&now>=start&&now-start>=frequency*15)Close(ArchiveStop::Deadline,start+frequency*15);
        if(HeldMode()){
            const auto at=heldStart.load();const auto limit=frequency*HeldLimitSeconds;
            if(now>=at&&now-at>=limit)Close(ArchiveStop::Deadline,at+limit);
        }
    }
    void Record(UINT message,const MSLLHOOKSTRUCT& item,uint64_t qpc)noexcept{
        if(!Open())return;
        CheckDeadline(qpc);if(!Open())return;
        auto ticket=heldGate.load(std::memory_order_acquire);
        bool ordinary=false;
        if(!(ticket&3))ordinary=heldGate.compare_exchange_strong(ticket,ticket+1,std::memory_order_acq_rel);
        struct Writer {
            std::atomic<uint64_t>& gate;uint64_t ticket;bool ordinary;
            ~Writer(){if(ordinary)gate.store(ticket+4,std::memory_order_release);}
        } writer{heldGate,ticket,ordinary};
        const bool held=!ordinary&&(ticket&3)==2;
        if((!ordinary&&!held)||!Open())return;
        if(held&&(message==WM_LBUTTONDOWN||!down)){
            Close(ArchiveStop::InvalidSource,qpc);return;
        }
        if(message==WM_LBUTTONDOWN&&down){Close(ArchiveStop::InvalidSource,qpc);return;}
        if(message!=WM_LBUTTONDOWN&&!down)return;
        if(message!=WM_LBUTTONDOWN&&message!=WM_MOUSEMOVE&&message!=WM_LBUTTONUP){
            Close(ArchiveStop::InvalidSource,qpc);return;
        }
        const auto at=count.load(std::memory_order_relaxed);
        if(at==capacity){Close(ArchiveStop::Capacity,qpc);return;}
        if(at&&points[at-1].qpc>qpc){Close(ArchiveStop::InvalidSource,qpc);return;}
        points[at]={qpc,item.dwExtraInfo,item.time,item.flags,message,item.pt.x,item.pt.y};
        count.store(at+1,std::memory_order_release);
        if(message==WM_LBUTTONDOWN){currentDownIndex.store(at,std::memory_order_release);down=true;}
        if(message==WM_LBUTTONUP){down=false;++strokes;}
        progress.store(Progress(at+1,strokes.load(),down.load()),std::memory_order_release);
        if(held&&message==WM_LBUTTONUP){
            heldEndCount.store(at+1,std::memory_order_release);
            Close(heldAtInitialPress.load()?ArchiveStop::InitialPressUp:ArchiveStop::HeldGestureUp,qpc);
        }
    }
    void ScopedPacket(UINT message,const MSLLHOOKSTRUCT& item,uint64_t qpc,bool exactCanvas,bool ordinaryMouse)noexcept{
        if(!Open())return;
        if(message==WM_MOUSEMOVE&&!down)return;
        if(message!=WM_MOUSEMOVE&&message!=WM_LBUTTONDOWN&&message!=WM_LBUTTONUP){
            Close(ArchiveStop::Command,qpc);return;
        }
        if(message==WM_LBUTTONUP&&!down)return;
        if(!exactCanvas){Close(ArchiveStop::OutsideCanvas,qpc);return;}
        if(!ordinaryMouse){Close(ArchiveStop::InvalidSource,qpc);return;}
        Record(message,item,qpc);
    }
    bool ContainsUp(uint64_t time,LONG x,LONG y)const noexcept{
        size_t low=0,high=count.load(std::memory_order_acquire);
        const auto length=high;
        while(low<high){const auto mid=low+(high-low)/2;if(points[mid].qpc<time)low=mid+1;else high=mid;}
        // Ambiguous time collisions cannot grant a release exception.
        return low<length&&points[low].qpc==time&&(low+1==length||points[low+1].qpc!=time)
            &&points[low].message==WM_LBUTTONUP&&points[low].x==x&&points[low].y==y;
    }
    bool StartTail(uint64_t sequence,uint64_t upQpc,LONG x,LONG y,HWND capture,uint64_t now)noexcept{
        if(!Open()||HeldMode()||!sequence||!frequency||!capture||(capture!=root&&capture!=canvas)||
           now<upQpc||!ContainsUp(upQpc,x,y)||activatedQpc.load())return false;
        releaseSequence.store(sequence);releaseWindow.store(capture);nativeUpScope.store(sequence);
        activatedQpc.store(now,std::memory_order_release);
        unsigned armed=1;if(phase.compare_exchange_strong(armed,2,std::memory_order_acq_rel))return true;
        activatedQpc.store(0);releaseSequence.store(0);nativeUpScope.store(0);return false;
    }
    bool FinishHeldAfterMiss(uint64_t sequence,uint64_t downQpc,DWORD sourceTime,LONG x,LONG y,HWND capture,uint64_t now,
                             const POINT* initialHeld=nullptr)noexcept{
        auto generation=heldGate.load(std::memory_order_acquire);
        if((generation&3)||phase.load()!=1||!sequence||!downQpc||now<downQpc||!frequency||
           !capture||(capture!=canvas&&capture!=root))return false;
        const auto state=progress.load(std::memory_order_acquire),at=currentDownIndex.load(std::memory_order_acquire);
        if(!(state>>63)||at>=(state&0xffffffffu))return false;
        const auto& start=points[at]; // immutable after release publication
        if(start.message!=WM_LBUTTONDOWN||start.qpc!=downQpc||start.sourceTime!=sourceTime||start.x!=x||start.y!=y)return false;
        // An unmatched message at the press may only extend recording while DOWN
        // is still the last published source point. Never append the window message.
        if(initialHeld&&(at+1!=(state&0xffffffffu)||initialHeld->x!=x||initialHeld->y!=y))return false;
        heldAtInitialPress.store(initialHeld!=nullptr);
        heldStart.store(now);heldDownSequence.store(sequence);heldCapture.store(capture);
        return heldGate.compare_exchange_strong(generation,generation+2,std::memory_order_acq_rel)&&Open();
    }
    void EndNativeUp(uint64_t sequence)noexcept{
        if(sequence)nativeUpScope.compare_exchange_strong(sequence,0,std::memory_order_acq_rel);
    }
    void CaptureChanged(HWND old,HWND next,HWND current,bool knownNativeRelease,DWORD messageTime,uint64_t now)noexcept{
        if(!Open())return;
        if(HeldMode()){Close(ArchiveStop::CaptureTransfer,now);return;}
        if(!next&&!current&&(old==root||old==canvas)){
            const bool inSourceUp=Tail()&&nativeUpScope.load(std::memory_order_acquire)!=0&&old==releaseWindow.load(std::memory_order_acquire);
            if(knownNativeRelease&&!inSourceUp)return;
            if(inSourceUp){
                const uint64_t stamp=uint64_t(messageTime)+1,seen=count.load(std::memory_order_acquire);
                if(!acceptedReleaseMessage){acceptedReleaseMessage=stamp;acceptedReleasePoints=seen;return;}
                if(acceptedReleaseMessage==stamp&&acceptedReleasePoints==seen)return;
            }
        }
        Close(ArchiveStop::CaptureTransfer,now);
    }
};
}
