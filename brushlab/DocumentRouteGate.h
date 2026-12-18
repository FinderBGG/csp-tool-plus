#pragma once
#include "InputJournal.h"
#include <windows.h>
#include <atomic>
#include <cstdint>

// One explicitly armed experiment. No host calls, input generation, journal
// acknowledgement, waiting, allocation or file IO. The collector observes original
// packets and ALWAYS passes them to the next hook. Only owner dispatch receipts
// can represent a decision not to invoke the original native dispatch for a pair.
namespace BrushLabDocumentRouteGate {
using Packet = BrushLabInput::Packet;
using OutsideStroke = BrushLabInput::OutsideStroke;
struct Rect { int32_t left{}, top{}, right{}, bottom{}; };
struct Host { uint64_t pid{}, creation{}, root{}; };
struct StrokeKey {
    uint64_t session{}, context{}, canvas{}, downSequence{}, downQpc{};
};
struct ArmSpec {
    uint64_t serial{};
    uint64_t rootEpoch{},inventoryGeneration{};
    uint32_t inventoryCount{};
    DWORD ownerThread{}, collectorThread{};
    Host host{};
    uint64_t sourceCanvas{}, targetCanvas{}, sourceDocument{}, targetDocument{};
    Rect body{}, screenScope{};
    uint64_t armedQpc{}, deadlineQpc{}, maxObservationAgeTicks{};
    // Explicit candidate opt-in; the complete-pair API is unchanged.
    bool allowIncompleteRawPair{};
};
// Document values are separately registered creation tokens, NOT SDK layer IDs.
// All live fields must come from the same bounded, current Windows observation.
struct LiveInput {
    Host host{};
    uint64_t rootEpoch{},inventoryGeneration{};
    uint64_t sourceCanvas{}, targetCanvas{}, sourceDocument{}, targetDocument{};
    uint64_t activeCanvas{}, foreground{}, hit{};
    Rect body{};
    uint64_t observedQpc{};
    // Complete registered inventory, NOT the source/target pair's count and
    // never a claim that every document has a visible native tab.
    uint32_t canvasCount{}, registeredDocumentCount{}, otherButtons{UINT32_MAX}, modifiers{UINT32_MAX};
};
using LiveQuery = bool (*)(void*,const Packet&,LiveInput&) noexcept;
enum class Reason : uint32_t {
    None, Explicit, Timeout, Storage, Modified, Scope, NewStroke, RepeatedClick,
    Unbound, SourceMismatch, LiveMismatch, AlreadyReturned, Sequence, HostDelivered,
    OwnerMismatch, PairMismatch
};
enum class Delivery : uint32_t { Pass };
struct Decision {
    Delivery delivery{Delivery::Pass};
    bool down{}, up{};
    Reason reason{Reason::None};
    bool deferOutsideHint{}; // only this exact enrolled DOWN; never a delivery decision
};
struct DownReceipt {
    uint64_t armSerial{};
    StrokeKey source{};
    uint64_t sourceUpSequence{}, sourceUpQpc{};
    Packet packet{};
    LiveInput live{};
};
struct UpReceipt {
    Packet packet{}; bool journalStored{}, pairedWithCandidateDown{};
    Delivery delivery{Delivery::Pass};
};
struct NativeRelease { uint64_t upSequence{}, returnedQpc{}, acknowledgedThrough{}; };
struct Ticket {
    uint64_t armSerial{}, clickSequence{}, clickUpSequence{}, targetCanvas{};
    StrokeKey source{};
    uint64_t sourceUpSequence{}, nativeReturnedQpc{}, outerReturnedQpc{};
    int32_t x{}, y{};
    uint64_t rootEpoch{},inventoryGeneration{};
    uint32_t inventoryCount{};
};
enum class ClaimResult : uint32_t { None, Claimed, AlreadyActive };
enum class OwnerDebt : uint32_t { None, AwaitingRealUp, PairHeld, Abandoned };
enum class OwnerEnd : uint32_t {
    None, ExactPairHeld, ExactPairHeldAfterCancel, NativePairPassSelected,
    CollectorEndedWithoutRawUp, WindowLifetimeEnded
};
// These are CALLER observations, not facts queried by Gate. The adapter must
// obtain collectorStopped after the real collector exit/unhook/join and observe
// borrowersDrained after its lease drain, not after RequestStop or a timeout.
// admissionDisabled is the actual bound bridge state. Its alternate retirement
// path additionally needs zero in-flight native calls; disabling admission alone
// does not make a nested UP harmless while an old call remains on the stack.
struct RetirementEvidence {
    uint64_t armSerial{};
    Host host{};
    StrokeKey source{};
    DWORD collectorThread{};
    uint64_t collectorStoppedQpc{}, observedQpc{};
    bool collectorStopped{}, borrowersDrained{}, admissionDisabled{};
    uint32_t inFlightNativeCalls{UINT32_MAX};
    uint64_t rootEpoch{},inventoryGeneration{};
    uint32_t inventoryCount{};
};
struct OwnerDebtStatus {
    OwnerDebt debt{OwnerDebt::None};
    OwnerEnd ended{OwnerEnd::None};
    Reason cancelled{Reason::None};
    bool downChosen{}, upChosen{}, rawUpObserved{}, rawUpExact{};
    uint64_t endedQpc{}, destroyedWindow{};
    RetirementEvidence retirement{};
};
static_assert(std::atomic<uint64_t>::is_always_lock_free && std::atomic<unsigned>::is_always_lock_free &&
              std::atomic<bool>::is_always_lock_free && std::atomic<Reason>::is_always_lock_free,
              "The mouse callback must not use lock-backed atomic state");

namespace detail {
inline bool Same(const Host& a,const Host& b) noexcept {
    return a.pid && a.creation && a.root && a.pid==b.pid && a.creation==b.creation && a.root==b.root;
}
inline bool Same(const StrokeKey& a,const StrokeKey& b) noexcept {
    return a.session && a.context && a.canvas && a.downSequence && a.downQpc &&
        a.session==b.session && a.context==b.context && a.canvas==b.canvas &&
        a.downSequence==b.downSequence && a.downQpc==b.downQpc;
}
inline bool Contains(const Rect& r,int32_t x,int32_t y) noexcept {
    return r.left<=x && x<r.right && r.top<=y && y<r.bottom;
}
inline bool Valid(const Rect& r) noexcept {return r.left<r.right && r.top<r.bottom;}
inline bool StableBody(const Rect& a,const Rect& b) noexcept {
    const int64_t delta=int64_t(a.right)-int64_t(b.right);
    return Valid(a)&&Valid(b)&&a.left==b.left&&a.top==b.top&&a.bottom==b.bottom&&delta>=-1&&delta<=1;
}
inline bool Mouse(const Packet& p) noexcept {
    return p.source==BrushLabInput::Source::MouseLowLevel &&
           (p.extraInfo&0xffffff00u)!=0xff515700u;
}
inline bool Ordinary(const Packet& p) noexcept {
    constexpr uint32_t required=BrushLabInput::ScreenPosition|BrushLabInput::SourceMilliseconds|
                                BrushLabInput::KeyboardModifiers;
    return Mouse(p) && (p.fields&required)==required && !p.keyStates && p.session && p.context &&
           p.sequence && p.observedQpc;
}
inline bool Exact(const Packet& a,const Packet& b) noexcept {
    return a.sequence==b.sequence&&a.session==b.session&&a.context==b.context&&a.observedQpc==b.observedQpc&&
        a.extraInfo==b.extraInfo&&a.device==b.device&&a.nativePerformanceCount==b.nativePerformanceCount&&a.targetWindow==b.targetWindow&&
        a.documentVersion==b.documentVersion&&a.toolVersion==b.toolVersion&&a.transformVersion==b.transformVersion&&a.x==b.x&&
        a.y==b.y&&a.tiltX==b.tiltX&&a.tiltY==b.tiltY&&a.rawX==b.rawX&&
        a.rawY==b.rawY&&a.himetricX==b.himetricX&&a.himetricY==b.himetricY&&a.rawHimetricX==b.rawHimetricX&&
        a.rawHimetricY==b.rawHimetricY&&a.inputData==b.inputData&&a.sourceTime==b.sourceTime&&a.message==b.message&&
        a.nativeFlags==b.nativeFlags&&a.mouseData==b.mouseData&&a.fields==b.fields&&a.pressure==b.pressure&&
        a.rotation==b.rotation&&a.pointerId==b.pointerId&&a.frameId==b.frameId&&a.penFlags==b.penFlags&&
        a.penMask==b.penMask&&a.keyStates==b.keyStates&&a.buttonChange==b.buttonChange&&a.historyCount==b.historyCount&&
        a.source==b.source&&a.mouseHitScope==b.mouseHitScope;
}
}

class Gate {
public:
    Gate()=default;
    Gate(const Gate&)=delete;
    Gate& operator=(const Gate&)=delete;
    // Controller/owner only, once per object lifetime. Config is immutable after
    // publication. Create a new Gate only after hook stopped AND readers drained.
    bool Arm(const ArmSpec& s) noexcept {
        if(!s.serial||!s.rootEpoch||!s.inventoryGeneration||s.inventoryCount<2||s.inventoryCount>32||
           s.ownerThread!=GetCurrentThreadId()||!s.collectorThread||
           !detail::Same(s.host,s.host)||!s.sourceCanvas||!s.targetCanvas||s.sourceCanvas==s.targetCanvas||
           !s.sourceDocument||!s.targetDocument||s.sourceDocument==s.targetDocument||
           !detail::Valid(s.body)||!detail::Valid(s.screenScope)||
           !detail::Contains(s.screenScope,s.body.left,s.body.top)||
           !detail::Contains(s.screenScope,s.body.right-1,s.body.bottom-1)||
           !s.armedQpc||s.deadlineQpc<=s.armedQpc||!s.maxObservationAgeTicks)return false;
        unsigned empty=0;
        if(!armed_.compare_exchange_strong(empty,1))return false;
        spec_=s;armed_.store(2,std::memory_order_release);return true;
    }
    bool BindSource(const StrokeKey& key) noexcept {
        if(!Owner()||Cancelled()!=Reason::None||!detail::Same(key,key)||key.canvas!=spec_.sourceCanvas||
           key.downQpc<spec_.armedQpc||key.downQpc>spec_.deadlineQpc)return false;
        unsigned empty=0;if(!bound_.compare_exchange_strong(empty,1))return false;
        source_=key;bound_.store(2,std::memory_order_release);return true;
    }
    void Cancel(Reason why=Reason::Explicit) noexcept {
        if(why==Reason::None)return;
        auto empty=Reason::None;cancel_.compare_exchange_strong(empty,why,std::memory_order_acq_rel);
    }
    Reason Cancelled() const noexcept {return cancel_.load(std::memory_order_acquire);}
    bool NeedsSourceUp() const noexcept {
        return downPublished_.load(std::memory_order_acquire)&&!upPublished_.load(std::memory_order_acquire);
    }
    // Collector only, after BOTH original stores. Every result is Pass; the one
    // deferred hint is not evidence that native dispatch has been intercepted.
    // Original stop/unhook behavior is permitted: owner cannot hold DOWN until
    // both original click packets have already been stored completely.
    Decision OnPacket(const Packet& p,const LiveInput* live,const OutsideStroke& stroke,bool stored) noexcept {
        if(armed_.load(std::memory_order_acquire)!=2||GetCurrentThreadId()!=spec_.collectorThread)return {};
        const bool pending=NeedsSourceUp();
        // Preserve the next ordinary raw UP even after cancellation; no synthetic
        // release and no claim that it was swallowed at the low-level hook.
        if(pending && p.message==WM_LBUTTONUP && detail::Mouse(p)) {
            const bool pair=stored&&!rawPairAmbiguous_&&detail::Ordinary(p)&&
                p.session==down_.packet.session&&p.context==down_.packet.context&&
                p.sequence>down_.packet.sequence&&p.observedQpc>=down_.packet.observedQpc;
            if(!stored)Cancel(Reason::Storage);
            if(!pair)Cancel(Reason::PairMismatch);
            if(!live||!Live(*live,false)||!detail::Contains(spec_.body,p.x,p.y)||
               !detail::Contains(live->body,p.x,p.y)||!Near(live->observedQpc,p.observedQpc))Cancel(Reason::LiveMismatch);
            if(p.observedQpc>spec_.deadlineQpc)Cancel(Reason::Timeout);
            up_.packet=p;up_.journalStored=stored;up_.pairedWithCandidateDown=pair;
            up_.delivery=Delivery::Pass;
            upPublished_.store(true,std::memory_order_release);
            return {Delivery::Pass,false,true,Cancelled(),false};
        }
        if(pending&&p.message==WM_LBUTTONDOWN&&detail::Mouse(p))rawPairAmbiguous_=true;
        if(!stored){Cancel(Reason::Storage);return {Delivery::Pass,false,false,Cancelled(),false};}
        if(!detail::Mouse(p)){Cancel(Reason::Modified);return {};}
        if(p.observedQpc>spec_.deadlineQpc)Cancel(Reason::Timeout);
        if((p.fields&BrushLabInput::KeyboardModifiers)==0||p.keyStates)Cancel(Reason::Modified);
        if(!detail::Contains(spec_.screenScope,p.x,p.y))Cancel(Reason::Scope);
        if(p.message!=WM_LBUTTONDOWN){
            if(pending&&p.message==WM_MOUSEMOVE&&!detail::Contains(spec_.body,p.x,p.y))Cancel(Reason::Scope);
            return {Delivery::Pass,false,false,Cancelled(),false};
        }
        if(downPublished_.load(std::memory_order_acquire)){
            Cancel(Reason::RepeatedClick);return {Delivery::Pass,false,false,Cancelled(),false};
        }
        if(Cancelled()!=Reason::None)return {Delivery::Pass,false,false,Cancelled(),false};
        if((p.fields&BrushLabInput::MouseHitScope)&&p.mouseHitScope==unsigned(BrushLabInput::MouseScope::Canvas)){
            if(bound_.load(std::memory_order_acquire)==2 && p.sequence!=source_.downSequence)Cancel(Reason::NewStroke);
            return {Delivery::Pass,false,false,Cancelled(),false};
        }
        if(bound_.load(std::memory_order_acquire)!=2){Cancel(Reason::Unbound);return {};}
        if(!detail::Ordinary(p)||!(p.fields&BrushLabInput::MouseHitScope)||
           p.mouseHitScope!=unsigned(BrushLabInput::MouseScope::NonCanvas)||p.targetWindow!=spec_.host.root||
           p.session!=source_.session||p.context!=source_.context||
           stroke.session!=source_.session||stroke.context!=source_.context||stroke.downHit!=source_.canvas||
           stroke.downSequence!=source_.downSequence||stroke.downQpc!=source_.downQpc||
           stroke.upSequence<=source_.downSequence||stroke.upSequence>=p.sequence||
           stroke.upQpc<source_.downQpc||stroke.upQpc>=p.observedQpc||
           stroke.clickSequence!=p.sequence||stroke.clickQpc!=p.observedQpc){Cancel(Reason::SourceMismatch);return {};}
        if(outerReturned_.load(std::memory_order_acquire)){Cancel(Reason::AlreadyReturned);return {};}
        if(!live||!Live(*live,false)||live->hit!=spec_.host.root||
           !detail::Contains(spec_.body,p.x,p.y)||!detail::Contains(live->body,p.x,p.y)||
           !Near(live->observedQpc,p.observedQpc)){Cancel(Reason::LiveMismatch);return {};}
        down_={spec_.serial,source_,stroke.upSequence,stroke.upQpc,p,*live};
        downPublished_.store(true,std::memory_order_release);
        return {Delivery::Pass,true,false,Reason::None,true};
    }
    // This is a raw-record identity query, not proof of native dispatch absence.
    bool ExactCandidateDown(const Packet& p,const StrokeKey& key,DownReceipt* out=nullptr) const noexcept {
        if(!Owner()||!downPublished_.load(std::memory_order_acquire)||
           !detail::Same(key,down_.source)||!detail::Exact(p,down_.packet))return false;
        if(out)*out=down_;return true;
    }
    // Owner only. Call at the actual Dispatch branch after independently matching
    // MSG to every available original field. qpc is the exact raw observedQpc,
    // NOT a newly sampled owner clock. A failed attempt permanently selects pass.
    bool OwnerHoldDown(uint64_t sequence,uint64_t qpc) noexcept {
        if(!Owner())return false;
        if(ownerPair_.load(std::memory_order_acquire)!=PairState::None){OwnerPassPair(Reason::RepeatedClick);return false;}
        if(Cancelled()!=Reason::None){OwnerPassPair();return false;}
        if(outerReturned_.load(std::memory_order_acquire)){OwnerPassPair(Reason::AlreadyReturned);return false;}
        if(!downPublished_.load(std::memory_order_acquire)||!upPublished_.load(std::memory_order_acquire)||
           !up_.journalStored||!up_.pairedWithCandidateDown){OwnerPassPair(Reason::PairMismatch);return false;}
        if(sequence!=down_.packet.sequence||qpc!=down_.packet.observedQpc){OwnerPassPair(Reason::OwnerMismatch);return false;}
        // Acquire of the UP slot also publishes any cancellation from its live
        // validation. Re-read after that acquire, not only before the raw slot.
        if(Cancelled()!=Reason::None){OwnerPassPair();return false;}
        ownerDownChosen_=true;
        ownerPair_.store(PairState::HeldDown,std::memory_order_release);return true;
    }
    // Candidate-only actual owner dispatch decision. The owner independently
    // matches this MSG to the immutable raw DOWN before calling. No native call
    // or LL delivery is performed here. The new opt-in never changes the old API.
    bool OwnerHoldLongDown(uint64_t sequence,uint64_t qpc,const LiveInput& live) noexcept {
        if(!Owner()||!spec_.allowIncompleteRawPair)return false;
        if(ownerPair_.load(std::memory_order_acquire)!=PairState::None){OwnerPassPair(Reason::RepeatedClick);return false;}
        if(Cancelled()!=Reason::None){OwnerPassPair();return false;}
        if(outerReturned_.load(std::memory_order_acquire)){OwnerPassPair(Reason::AlreadyReturned);return false;}
        if(!downPublished_.load(std::memory_order_acquire)||
           sequence!=down_.packet.sequence||qpc!=down_.packet.observedQpc){OwnerPassPair(Reason::OwnerMismatch);return false;}
        if(!Live(live,false)||live.hit!=spec_.host.root||live.observedQpc<qpc||
           !detail::Contains(live.body,down_.packet.x,down_.packet.y)){
            OwnerPassPair(live.observedQpc>spec_.deadlineQpc?Reason::Timeout:Reason::LiveMismatch);return false;
        }
        // If a raw UP has already arrived, do not bypass its validity/cancel
        // publication. If it arrives after this read, its release publication is
        // acquired by OwnerHoldUp; cancellation can never make a Claim succeed.
        if(upPublished_.load(std::memory_order_acquire)&&(!up_.journalStored||!up_.pairedWithCandidateDown)){
            OwnerPassPair(Reason::PairMismatch);return false;
        }
        if(Cancelled()!=Reason::None){OwnerPassPair();return false;}
        ownerDownChosen_=true;
        ownerPair_.store(PairState::HeldDown,std::memory_order_release);return true;
    }
    // Even cancelled selection must finish an already held exact pair. An unknown
    // or repeated native DOWN must first call OwnerPassPair, so this UP then passes.
    bool OwnerHoldUp(uint64_t sequence,uint64_t qpc) noexcept {
        if(!Owner())return false;
        if(ownerPair_.load(std::memory_order_acquire)!=PairState::HeldDown)return false;
        if(!upPublished_.load(std::memory_order_acquire)||!up_.journalStored||!up_.pairedWithCandidateDown||
           sequence!=up_.packet.sequence||qpc!=up_.packet.observedQpc){OwnerPassPair(Reason::OwnerMismatch);return false;}
        ownerUpChosen_=true;
        ownerEnded_=Cancelled()==Reason::None?OwnerEnd::ExactPairHeld:OwnerEnd::ExactPairHeldAfterCancel;
        ownerEndedQpc_=qpc; // original raw UP observation, not owner dispatch time
        ownerPair_.store(PairState::HeldPair,std::memory_order_release);return true;
    }
    // Does not undo a past hold and does not claim either native input was sent.
    // Caller must stop old-brush consumption BEFORE passing an unknown UI DOWN.
    bool OwnerPassPair(Reason reason=Reason::HostDelivered) noexcept {
        if(!Owner())return false;
        Cancel(reason==Reason::None?Reason::HostDelivered:reason);
        if(ownerDownChosen_&&!ownerUpChosen_&&ownerEnded_==OwnerEnd::None)
            ownerEnded_=OwnerEnd::NativePairPassSelected;
        ownerPair_.store(PairState::PassPair,std::memory_order_release);return true;
    }
    // Owner-only coherent snapshot: non-atomic history fields are written/read
    // only by the owner. The collector uses only its existing immutable receipts
    // and atomic cancellation; it never reads this history.
    bool ReadOwnerDebt(OwnerDebtStatus& out) const noexcept {
        if(!Owner())return false;
        const auto pair=ownerPair_.load(std::memory_order_acquire);
        const bool rawUp=upPublished_.load(std::memory_order_acquire);
        const auto debt=ownerUpChosen_?OwnerDebt::PairHeld:
            pair==PairState::HeldDown?OwnerDebt::AwaitingRealUp:
            ownerDownChosen_?OwnerDebt::Abandoned:OwnerDebt::None;
        out={debt,ownerEnded_,Cancelled(),ownerDownChosen_,ownerUpChosen_,rawUp,
             rawUp&&up_.journalStored&&up_.pairedWithCandidateDown,ownerEndedQpc_,destroyedWindow_,retirement_};
        return true;
    }
    // Missing raw UP is not paired, delivered, ACKed or harmless. This method
    // retires the cancelled owner responsibility only after the stopped collector
    // cannot publish later, and the old brush is no longer executing/eligible.
    // The adapter must guard each later unknown UP before its original dispatch.
    bool RetireCancelledMissingRawUp(const RetirementEvidence& e) noexcept {
        if(!Owner()||Cancelled()==Reason::None||!OwnerAwaitingUp()||
           !downPublished_.load(std::memory_order_acquire)||upPublished_.load(std::memory_order_acquire)||
           e.armSerial!=spec_.serial||!detail::Same(e.host,spec_.host)||
           e.rootEpoch!=spec_.rootEpoch||e.inventoryGeneration!=spec_.inventoryGeneration||e.inventoryCount!=spec_.inventoryCount||
           !detail::Same(e.source,source_)||e.collectorThread!=spec_.collectorThread||
           !e.collectorStopped||!e.borrowersDrained||
           e.collectorStoppedQpc<down_.packet.observedQpc||e.observedQpc<e.collectorStoppedQpc)return false;
        const auto outer=outerReturned_.load(std::memory_order_acquire);
        const bool completed=outer&&nativePublished_.load(std::memory_order_acquire)==2&&
            native_.upSequence==down_.sourceUpSequence&&native_.acknowledgedThrough==down_.sourceUpSequence&&
            native_.returnedQpc>=down_.sourceUpQpc&&outer<=e.observedQpc;
        if(!completed&&!(e.admissionDisabled&&e.inFlightNativeCalls==0))return false;
        retirement_=e;ownerEnded_=OwnerEnd::CollectorEndedWithoutRawUp;ownerEndedQpc_=e.observedQpc;
        ownerPair_.store(PairState::PassPair,std::memory_order_release);return true;
    }
    // Call only for the actual owner WM_NCDESTROY observation of this enrolled
    // lifetime. A reused HWND or IsWindow(false) snapshot is not this evidence.
    // No synthetic UP is sent to an old window and no completion is fabricated.
    bool OwnerWindowDestroyed(const Host& host,uint64_t window,uint32_t message,uint64_t observedQpc) noexcept {
        if(!Owner()||!detail::Same(host,spec_.host)||message!=WM_NCDESTROY||
           (window!=spec_.host.root&&window!=spec_.sourceCanvas&&window!=spec_.targetCanvas)||
           observedQpc<spec_.armedQpc||
           (downPublished_.load(std::memory_order_acquire)&&observedQpc<down_.packet.observedQpc))return false;
        Cancel(Reason::LiveMismatch);
        // Keep an earlier abandonment reason; destruction is separately visible.
        destroyedWindow_=window;
        if(ownerEnded_==OwnerEnd::None||ownerEnded_==OwnerEnd::ExactPairHeld||ownerEnded_==OwnerEnd::ExactPairHeldAfterCancel){
            ownerEnded_=OwnerEnd::WindowLifetimeEnded;ownerEndedQpc_=observedQpc;
        }
        ownerPair_.store(PairState::PassPair,std::memory_order_release);return true;
    }
    bool OwnerAwaitingUp() const noexcept {return ownerPair_.load(std::memory_order_acquire)==PairState::HeldDown;}
    bool OwnerPairHeld() const noexcept {return ownerPair_.load(std::memory_order_acquire)==PairState::HeldPair;}
    bool ReadDown(DownReceipt& out) const noexcept {
        if(!downPublished_.load(std::memory_order_acquire))return false;out=down_;return true;
    }
    bool ReadUp(UpReceipt& out) const noexcept {
        if(!upPublished_.load(std::memory_order_acquire))return false;out=up_;return true;
    }
    // These are real owner observations, not caller-inferred producer progress.
    bool OwnerRelease(const StrokeKey& key,uint64_t up,uint64_t returned,uint64_t ack) noexcept {
        if(!Owner()||bound_.load(std::memory_order_acquire)!=2||!detail::Same(key,source_)||
           up<=key.downSequence||!returned||returned<key.downQpc||ack!=up)return false;
        unsigned empty=0;if(!nativePublished_.compare_exchange_strong(empty,1))return false;
        native_={up,returned,ack};nativePublished_.store(2,std::memory_order_release);return true;
    }
    bool ObserveOuterReturn(const StrokeKey& key,uint64_t up,uint64_t qpc) noexcept {
        if(!Owner()||bound_.load(std::memory_order_acquire)!=2||!detail::Same(key,source_)||
           nativePublished_.load(std::memory_order_acquire)!=2||up!=native_.upSequence||qpc<native_.returnedQpc)return false;
        uint64_t zero=0;return outerReturned_.compare_exchange_strong(zero,qpc,std::memory_order_release);
    }
    ClaimResult Claim(const LiveInput& live,Ticket& ticket) noexcept {
        if(!Owner()||Cancelled()!=Reason::None)return ClaimResult::None;
        if(!Live(live,true)){
            Cancel(live.observedQpc>spec_.deadlineQpc?Reason::Timeout:Reason::LiveMismatch);
            return ClaimResult::None;
        }
        if(!downPublished_.load(std::memory_order_acquire)||
           !upPublished_.load(std::memory_order_acquire)||!up_.pairedWithCandidateDown||!up_.journalStored||
           !OwnerPairHeld()||nativePublished_.load(std::memory_order_acquire)!=2)return ClaimResult::None;
        const auto outer=outerReturned_.load(std::memory_order_acquire);
        if(!outer||native_.upSequence!=down_.sourceUpSequence||native_.acknowledgedThrough!=down_.sourceUpSequence||
           native_.returnedQpc<down_.sourceUpQpc||outer>live.observedQpc||!Live(live,true)||
           live.observedQpc<up_.packet.observedQpc||!detail::Contains(live.body,down_.packet.x,down_.packet.y))return ClaimResult::None;
        bool empty=false;if(!claimed_.compare_exchange_strong(empty,true,std::memory_order_acq_rel))return ClaimResult::None;
        if(Cancelled()!=Reason::None)return ClaimResult::None;
        ticket={spec_.serial,down_.packet.sequence,up_.packet.sequence,spec_.targetCanvas,source_,
                down_.sourceUpSequence,native_.returnedQpc,outer,down_.packet.x,down_.packet.y,
                spec_.rootEpoch,spec_.inventoryGeneration,spec_.inventoryCount};
        return live.activeCanvas==spec_.targetCanvas?ClaimResult::AlreadyActive:ClaimResult::Claimed;
    }
    bool ClaimStillLive(const Ticket& t) const noexcept {
        return Owner()&&Cancelled()==Reason::None&&OwnerPairHeld()&&claimed_.load(std::memory_order_acquire)&&
               t.armSerial==spec_.serial&&downPublished_.load(std::memory_order_acquire)&&
               upPublished_.load(std::memory_order_acquire)&&nativePublished_.load(std::memory_order_acquire)==2&&
               t.clickSequence==down_.packet.sequence&&t.clickUpSequence==up_.packet.sequence&&
               t.targetCanvas==spec_.targetCanvas&&t.sourceUpSequence==down_.sourceUpSequence&&
               t.nativeReturnedQpc==native_.returnedQpc&&t.outerReturnedQpc==outerReturned_.load(std::memory_order_acquire)&&
               t.x==down_.packet.x&&t.y==down_.packet.y&&detail::Same(t.source,source_)&&
               t.rootEpoch==spec_.rootEpoch&&t.inventoryGeneration==spec_.inventoryGeneration&&t.inventoryCount==spec_.inventoryCount;
    }
    // Fresh validation before the single scheduled owner task. An invalid current
    // observation permanently cancels the claimed ticket; there is no re-claim.
    bool ClaimStillLive(const Ticket& t,const LiveInput& live) noexcept {
        if(!Owner()||!ClaimStillLive(t))return false;
        if(!Live(live,true)||live.observedQpc<t.outerReturnedQpc||
           live.observedQpc<up_.packet.observedQpc||
           !detail::Contains(live.body,down_.packet.x,down_.packet.y)){
            Cancel(live.observedQpc>spec_.deadlineQpc?Reason::Timeout:Reason::LiveMismatch);return false;
        }
        return Cancelled()==Reason::None;
    }
private:
    enum class PairState:unsigned { None, HeldDown, HeldPair, PassPair };
    static_assert(std::atomic<PairState>::is_always_lock_free,"Owner state query must not lock");
    bool Owner() const noexcept {return armed_.load(std::memory_order_acquire)==2&&GetCurrentThreadId()==spec_.ownerThread;}
    bool Near(uint64_t a,uint64_t b) const noexcept {return (a>b?a-b:b-a)<=spec_.maxObservationAgeTicks;}
    bool Live(const LiveInput& l,bool allowTarget) const noexcept {
        return detail::Same(l.host,spec_.host)&&l.sourceCanvas==spec_.sourceCanvas&&l.targetCanvas==spec_.targetCanvas&&
            l.rootEpoch==spec_.rootEpoch&&l.inventoryGeneration==spec_.inventoryGeneration&&
            l.sourceDocument==spec_.sourceDocument&&l.targetDocument==spec_.targetDocument&&l.foreground==spec_.host.root&&
            (l.activeCanvas==spec_.sourceCanvas||(allowTarget&&l.activeCanvas==spec_.targetCanvas))&&
            l.canvasCount==spec_.inventoryCount&&l.registeredDocumentCount==spec_.inventoryCount&&
            !l.otherButtons&&!l.modifiers&&detail::StableBody(spec_.body,l.body)&&
            l.observedQpc>=spec_.armedQpc&&l.observedQpc<=spec_.deadlineQpc;
    }
    std::atomic<unsigned> armed_{0},bound_{0},nativePublished_{0};
    std::atomic<bool> downPublished_{false},upPublished_{false},claimed_{false};
    std::atomic<Reason> cancel_{Reason::None};
    std::atomic<PairState> ownerPair_{PairState::None};
    std::atomic<uint64_t> outerReturned_{0};
    ArmSpec spec_{};StrokeKey source_{};NativeRelease native_{};
    DownReceipt down_{};UpReceipt up_{};
    bool rawPairAmbiguous_{}; // collector-only; published only through immutable UpReceipt
    bool ownerDownChosen_{},ownerUpChosen_{}; // owner-only actual branch history
    OwnerEnd ownerEnded_{OwnerEnd::None};
    uint64_t ownerEndedQpc_{},destroyedWindow_{};
    RetirementEvidence retirement_{};
};
}
