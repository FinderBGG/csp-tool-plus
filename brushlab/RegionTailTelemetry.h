#pragma once
#include <cstdint>
#include <cstddef>
#include <atomic>
#include <exception>
#include "CostConnection.h"
namespace BrushNativeBatch {class Region;enum class FlushReason;}
namespace BrushLabRegionTailDetail {
// Shared experiment state; synchronous small CPU work is not GPU service work.
bool Enabled() noexcept;
// kind: 0 eligible attempt, 1 success, 2 declined, 3 caught CPU exception.
void SmallCpuResult(unsigned kind,size_t pixels) noexcept;
using FinishFunction=void(*)(BrushNativeBatch::Region*,BrushNativeBatch::FlushReason) noexcept;
inline std::atomic<FinishFunction> finish{nullptr};
inline void PublishFinish(FinishFunction value)noexcept{finish.store(value,std::memory_order_release);}
// Keep the original forwarder for an unbound adapter and for a sampled Finish.
inline bool ObserveEmptyRefusal() noexcept {
    return !finish.load(std::memory_order_acquire) || BrushCostNext::FinishNeeded();
}
inline void ForwardFinish(BrushNativeBatch::Region* region,BrushNativeBatch::FlushReason reason)noexcept{
    const auto next=finish.load(std::memory_order_acquire);
    // Production publishes this only after exact image/body verification. An
    // unbound private adapter is not permitted to publish a Region locally.
    if(!next)std::terminate();
    if(!BrushCostNext::FinishNeeded()){next(region,reason);return;}
    BrushCostNext::CountFinish(next,region,reason);
}

// Owner-thread stack state; reentrant calls get independent traces. No clock,
// allocation, host read or Region member is introduced by these notifications.
struct Trace {bool attempted=false,admitted=false;uint32_t pixels=0,tailPixels=0,nativeTailSamples=0;};
inline thread_local Trace* current=nullptr;
struct Scope {Trace* previous;explicit Scope(Trace& value)noexcept:previous(current){current=&value;}
    ~Scope(){current=previous;}Scope(const Scope&)=delete;Scope& operator=(const Scope&)=delete;};
inline void Attempt()noexcept{if(current)current->attempted=true;}
inline void Admitted(uint32_t pixels,uint32_t tail)noexcept{if(current){current->admitted=true;current->pixels=pixels;current->tailPixels=tail;}}
inline void NativeTail()noexcept{if(current)++current->nativeTailSamples;}
}
