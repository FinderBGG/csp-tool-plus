#pragma once
#include <cstdint>
#include <mutex>

namespace vhsv::loader {
// The native callable contains a generation, never an owning/dereferenceable
// pointer. detach waits for an in-flight reader before its owner may be freed.
// Readers never wait on a host event thread and never call back into the host.
template<class T> class CallbackGate {
    std::mutex mutex_;
    T* owner_=nullptr;
    std::uint64_t generation_=0;
public:
    enum class Result {Invoked,Stale,Busy};
    std::uint64_t attach(T& owner){
        std::lock_guard lock(mutex_);
        if(owner_)return 0;
        if(++generation_==0)++generation_;
        owner_=&owner;
        return generation_;
    }
    void detach(T& owner,std::uint64_t generation){
        std::lock_guard lock(mutex_);
        if(owner_==&owner&&generation_==generation)owner_=nullptr;
    }
    template<class F> Result visit(std::uint64_t generation,F&& f){
        std::unique_lock lock(mutex_,std::try_to_lock);
        if(!lock.owns_lock())return Result::Busy;
        if(!owner_||generation_!=generation)return Result::Stale;
        f(*owner_);
        return Result::Invoked;
    }
};
}
