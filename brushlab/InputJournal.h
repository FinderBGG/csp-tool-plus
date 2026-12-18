#pragma once
#include <atomic>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <stdexcept>
#include <type_traits>

// The default diagnostic journal is append-only. Optional reclaimable storage
// has one producer and one consumer owner. Only an explicitly acknowledged,
// already-read prefix may be reused; the caller must hold off ReleaseThrough
// until all read leases are released. Publication and indices never restart.
// A record sequence is our observation order, NOT a hardware packet sequence.
namespace BrushLabInput {
enum class Source : uint32_t { MouseLowLevel=1, PenHistory=2, HostDispatch=3, Boundary=4 };
enum class Boundary : uint32_t { None=0, ForegroundLost=1, ScopeLeft=2, Deadline=3, Stopped=4, CaptureFailure=5 };
enum Field : uint32_t {
    ScreenPosition=1u<<0, SourceMilliseconds=1u<<1, Pressure=1u<<2,
    TiltX=1u<<3, TiltY=1u<<4, Rotation=1u<<5, Device=1u<<6,
    PointerIdentity=1u<<7, HostState=1u<<8, NativePerformanceCount=1u<<9,
    NativePointerCoordinates=1u<<10, KeyboardModifiers=1u<<11,
    MouseHitScope=1u<<12
};
// Only MouseHitScope in fields makes this classification known. For mouse DOWN,
// targetWindow is the original WindowFromPoint hit at capture time, not a later
// native dispatch target or document/brush identity. A nonzero hit alone proves
// neither a non-canvas click nor that this packet reached the drawing engine.
enum class MouseScope:uint32_t {Unknown=0,Canvas=1,NonCanvas=2};
// Source identity only. Coordinates and other input fields stay in the journal.
struct OutsideStroke {
    uint64_t session=0, context=0, downHit=0;
    uint64_t downSequence=0, upSequence=0, clickSequence=0;
    uint64_t downQpc=0, upQpc=0, clickQpc=0;
};
// Mouse callback observations in Packet.keyStates when KeyboardModifiers is set.
// Ctrl/Shift retain Win32 MK_* values; Alt uses a separate high bit. These are
// GetAsyncKeyState observations at capture time, not historical host/tool state.
enum MouseModifier:uint32_t {MouseShift=0x4u,MouseControl=0x8u,MouseAlt=0x80000000u};
struct Packet {
    uint64_t sequence=0, session=0, context=0, observedQpc=0;
    uint64_t extraInfo=0, device=0, nativePerformanceCount=0,targetWindow=0;
    // Zero context state and absent HostState mean NOT ready for native replay.
    uint64_t documentVersion=0, toolVersion=0, transformVersion=0;
    int32_t x=0,y=0,tiltX=0,tiltY=0;
    int32_t rawX=0,rawY=0,himetricX=0,himetricY=0,rawHimetricX=0,rawHimetricY=0,inputData=0;
    uint32_t sourceTime=0,message=0,nativeFlags=0,mouseData=0;
    uint32_t fields=0,pressure=0,rotation=0,pointerId=0,frameId=0;
    uint32_t penFlags=0,penMask=0,keyStates=0,buttonChange=0,historyCount=0;
    Source source=Source::MouseLowLevel;
    uint32_t mouseHitScope=uint32_t(MouseScope::Unknown);
};
static_assert(std::is_trivially_copyable_v<Packet>);

struct JournalStatus {
    uint64_t published=0,attempted=0,overflow=0,wrongWriter=0,afterSeal=0;
    bool sealed=false,storedWithoutLoss=false;
    uint64_t begin=0,released=0,readThrough=0,rejectedRelease=0,wrongConsumer=0;
    bool reclaimable=false,accountedWithoutLoss=false;
};
class Journal {
public:
    static constexpr size_t MaxBytes=128u*1024u*1024u;
    explicit Journal(size_t capacity,bool reclaimable=false):capacity_(Checked(capacity)),reclaimable_(reclaimable),records_(new Slot[capacity_]){
        // Touch the first page group before the input thread starts. Unpublished
        // slots have no Packet value and are never read, including after wrap.
        const auto warm=capacity_<256?capacity_:size_t{256};
        std::memset(records_.get(),0,warm*sizeof(Slot));
    }
    Journal(const Journal&)=delete;Journal& operator=(const Journal&)=delete;
    bool BindWriter(uint64_t thread) noexcept {
        if(!thread)return false;
        uint64_t expected=0;
        return writer_.compare_exchange_strong(expected,thread)||expected==thread;
    }
    bool Append(Packet packet,uint64_t thread,uint64_t* storedSequence=nullptr) noexcept {
        if(!thread||writer_.load(std::memory_order_relaxed)!=thread){++wrongWriter_;return false;}
        if(sealed_.load(std::memory_order_relaxed)){++afterSeal_;return false;}
        packet.sequence=attempted_.fetch_add(1,std::memory_order_relaxed)+1;
        const auto at=published_.load(std::memory_order_relaxed);
        const auto begin=reclaimable_?released_.load(std::memory_order_acquire):0;
        if(at-begin>=capacity_){++overflow_;return false;}
        auto& slot=records_[static_cast<size_t>(reclaimable_?at%capacity_:at)];
        std::memcpy(slot.bytes,&packet,sizeof(packet));
        published_.store(at+1,std::memory_order_release);
        if(storedSequence)*storedSequence=packet.sequence;
        return true;
    }
    bool Seal(uint64_t thread) noexcept {
        if(!thread||writer_.load(std::memory_order_relaxed)!=thread){++wrongWriter_;return false;}
        sealed_.store(true,std::memory_order_release);return true;
    }
    bool Read(uint64_t index,Packet& out)const noexcept {
        // For reclaimable storage this is valid only inside an owner read lease.
        // ReadForConsumer additionally tracks the readable acknowledgement limit.
        if(index<released_.load(std::memory_order_acquire))return false;
        if(index>=published_.load(std::memory_order_acquire))return false;
        const auto& slot=records_[static_cast<size_t>(reclaimable_?index%capacity_:index)];
        std::memcpy(&out,slot.bytes,sizeof(out));return true;
    }
    bool BindConsumer(uint64_t thread)noexcept {
        if(!reclaimable_||!thread)return false;
        uint64_t expected=0;
        return consumer_.compare_exchange_strong(expected,thread)||expected==thread;
    }
    bool ReadForConsumer(uint64_t index,Packet& out,uint64_t thread)noexcept {
        if(!reclaimable_||!thread||consumer_.load(std::memory_order_relaxed)!=thread){++wrongConsumer_;return false;}
        if(!Read(index,out))return false;
        const auto through=readThrough_.load(std::memory_order_relaxed);
        if(index==through)readThrough_.store(through+1,std::memory_order_release);
        return true;
    }
    bool ReleaseThrough(uint64_t before,uint64_t thread)noexcept {
        if(!reclaimable_||!thread||consumer_.load(std::memory_order_relaxed)!=thread){++wrongConsumer_;return false;}
        const auto released=released_.load(std::memory_order_relaxed);
        if(before<released||before>readThrough_.load(std::memory_order_relaxed)||before>published_.load(std::memory_order_acquire)){
            ++rejectedRelease_;return false;
        }
        // The owner calls this only with no outstanding read lease. This release
        // synchronizes completed reads with the producer's acquire before reuse.
        released_.store(before,std::memory_order_release);return true;
    }
    JournalStatus Status()const noexcept {
        JournalStatus s{};
        s.sealed=sealed_.load(std::memory_order_acquire);
        s.begin=s.released=released_.load(std::memory_order_acquire);
        s.published=published_.load(std::memory_order_acquire);
        s.attempted=attempted_.load();s.overflow=overflow_.load();
        s.wrongWriter=wrongWriter_.load();s.afterSeal=afterSeal_.load();
        s.readThrough=readThrough_.load();
        s.rejectedRelease=rejectedRelease_.load();s.wrongConsumer=wrongConsumer_.load();s.reclaimable=reclaimable_;
        s.accountedWithoutLoss=s.sealed&&!s.overflow&&!s.wrongWriter&&!s.afterSeal&&s.published==s.attempted;
        // Once a prefix was reclaimed, the whole stream is no longer stored here.
        s.storedWithoutLoss=s.accountedWithoutLoss&&!s.released;
        return s;
    }
    size_t Capacity()const noexcept{return capacity_;}
private:
    static size_t Checked(size_t capacity){
        if(!capacity||capacity>MaxBytes/sizeof(Packet))throw std::invalid_argument("input capacity outside bounded budget");
        return capacity;
    }
    struct Slot {alignas(Packet) unsigned char bytes[sizeof(Packet)];};
    static_assert(sizeof(Slot)==sizeof(Packet));
    const size_t capacity_;const bool reclaimable_;std::unique_ptr<Slot[]> records_;
    std::atomic<uint64_t> writer_{0},published_{0},attempted_{0},overflow_{0},wrongWriter_{0},afterSeal_{0};
    std::atomic<bool> sealed_{false};
    std::atomic<uint64_t> consumer_{0},released_{0},readThrough_{0},rejectedRelease_{0},wrongConsumer_{0};
};
}
