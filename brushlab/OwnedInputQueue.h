#pragma once
#include <windows.h>
#include <atomic>
#include <cstdint>
#include <memory>
#include <type_traits>
#include <utility>

// Private foundation only. Owning Lease keeps that C++ object alive; it proves
// neither native reader validity nor document/brush lifetime. An integration
// must validate those on the owner thread at EVERY consumer invocation.
// Stop/join the producer before destruction. Lease destruction must not call
// native APIs; a shared_ptr does not transfer native-thread affinity.
namespace BrushLabOwnedInput {
enum class Kind:unsigned {Down,Move,Up};
enum class Failure:unsigned {None,Overflow,Sequence,StrokeOrder,MissingLease,Context,Consumer,Exception,Cancelled};
enum class Consume:unsigned {Committed,Retry,Failed};
enum class DrainState:unsigned {Drained,Budget,Retry,Failed,WrongThread,Reentered};
struct Stamp {
    uint64_t session=0,context=0,generation=0,stroke=0,inputSequence=0;
};
inline bool SameStroke(const Stamp& a,const Stamp& b)noexcept{
    return a.session==b.session&&a.context==b.context&&a.generation==b.generation&&a.stroke==b.stroke;
}
struct DrainResult {DrainState state=DrainState::Drained;uint64_t committed=0;};
struct QueueSnapshot {
    uint64_t published=0,committed=0,lastCommittedInput=0;
    Failure failure=Failure::None;bool consumerOutcomeUncertain=false;
};
template<class Payload,class Lease> class Queue {
    static_assert(std::is_trivially_copyable_v<Payload>,"Payload must own POD bits; no borrowed native pointer contract is supplied");
    struct Entry {Stamp stamp{};Kind kind=Kind::Move;Payload payload{};std::shared_ptr<const Lease> lease;};
    const DWORD producer_,owner_;const size_t capacity_;
    std::unique_ptr<Entry[]> entries_;
    std::atomic<uint64_t> published_{0},committed_{0},lastCommitted_{0};
    std::atomic<Failure> failure_{Failure::None};std::atomic<bool> uncertain_{false};
    uint64_t lastInput_=0;Stamp stroke_{};bool open_=false,draining_=false;
    void Fail(Failure failure)noexcept{auto empty=Failure::None;failure_.compare_exchange_strong(empty,failure);}
public:
    Queue(size_t capacity,DWORD producer,DWORD owner):producer_(producer),owner_(owner),capacity_(capacity),entries_(capacity?std::make_unique<Entry[]>(capacity):nullptr){
        if(!capacity||!producer||!owner)Fail(Failure::Context);
    }
    Queue(const Queue&)=delete;Queue& operator=(const Queue&)=delete;
    // Single designated producer; rejection is explicit and never overwrites
    // an unread entry. No interpolation, pressure substitution or sequence IDs.
    bool Append(Kind kind,const Stamp& stamp,const Payload& payload,std::shared_ptr<const Lease> lease)noexcept{
        if(GetCurrentThreadId()!=producer_||failure_.load()!=Failure::None)return false;
        if(!lease){Fail(Failure::MissingLease);return false;}
        if(!stamp.inputSequence||stamp.inputSequence<=lastInput_){Fail(Failure::Sequence);return false;}
        if(kind!=Kind::Down&&kind!=Kind::Move&&kind!=Kind::Up){Fail(Failure::StrokeOrder);return false;}
        const bool down=kind==Kind::Down;
        if(!stamp.session||!stamp.context||!stamp.generation||!stamp.stroke||
            (down?(open_||SameStroke(stamp,stroke_)):(!open_||!SameStroke(stamp,stroke_)))){
            Fail(Failure::StrokeOrder);return false;
        }
        const auto at=published_.load(std::memory_order_relaxed);
        if(at-committed_.load(std::memory_order_acquire)>=capacity_){Fail(Failure::Overflow);return false;}
        auto& e=entries_[static_cast<size_t>(at%capacity_)];
        e.stamp=stamp;e.kind=kind;e.payload=payload;e.lease=std::move(lease);
        lastInput_=stamp.inputSequence;if(down){stroke_=stamp;open_=true;}if(kind==Kind::Up)open_=false;
        published_.store(at+1,std::memory_order_release);return true;
    }
    // Context cancellation is owner-only, serialized with Drain. The caller
    // must cancel BEFORE invalidating its native context. A worker requesting
    // cancellation cannot use this class to destroy owner/native state early.
    bool CancelOnOwner()noexcept{
        if(GetCurrentThreadId()!=owner_||draining_)return false;
        Fail(Failure::Cancelled);return true;
    }
    template<class Validate,class Consumer>
    DrainResult Drain(unsigned callbackBudget,Validate&& validate,Consumer&& consume)noexcept{
        if(GetCurrentThreadId()!=owner_)return {DrainState::WrongThread,0};
        if(draining_)return {DrainState::Reentered,0};
        struct Guard {bool& value;explicit Guard(bool& v):value(v){value=true;}~Guard(){value=false;}} guard(draining_);
        DrainResult out{};
        for(unsigned attempts=0;;++attempts){
            if(failure_.load()!=Failure::None){out.state=DrainState::Failed;return out;}
            const auto at=committed_.load(std::memory_order_relaxed);
            if(at==published_.load(std::memory_order_acquire))return out;
            if(attempts==callbackBudget){out.state=DrainState::Budget;return out;}
            auto& e=entries_[static_cast<size_t>(at%capacity_)];
            bool inConsumer=false;
            try{
                if(!validate(*e.lease,e.stamp)){Fail(Failure::Context);out.state=DrainState::Failed;return out;}
                if(failure_.load()!=Failure::None){out.state=DrainState::Failed;return out;}
                inConsumer=true;const auto result=consume(e.kind,e.stamp,e.payload,*e.lease);inConsumer=false;
                if(result==Consume::Retry){out.state=failure_.load()==Failure::None?DrainState::Retry:DrainState::Failed;return out;}
                if(result!=Consume::Committed){uncertain_=true;Fail(Failure::Consumer);out.state=DrainState::Failed;return out;}
                // Committed is an explicit consumer assertion, not inferred
                // from dispatch completion. Keep its actual prefix on failure.
                lastCommitted_.store(e.stamp.inputSequence,std::memory_order_relaxed);e.lease.reset();
                committed_.store(at+1,std::memory_order_release);++out.committed;
            }catch(...){if(inConsumer)uncertain_=true;Fail(Failure::Exception);out.state=DrainState::Failed;return out;}
        }
    }
    QueueSnapshot Status()const noexcept{
        // Cross-thread snapshots are observational, not one atomic transaction.
        return {published_.load(),committed_.load(),lastCommitted_.load(),failure_.load(),uncertain_.load()};
    }
};
}
