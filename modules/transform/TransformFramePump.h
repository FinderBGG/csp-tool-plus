#pragma once
#include <cstdint>

namespace TransformFramePump {
void Init();
bool Available();
// Called only after the native request has returned, while its caller still
// owns the borrowed view, from an enabled CSP transform update.
void AfterRequest(uintptr_t view);
// Reset cadence/session policy, never cumulative counters or an active guard.
void Reset();
bool IsDispatching();
// Diagnostic distinction: true only inside AfterRequest's active pump, not
// during presentation at the end of an ordinary native timer callback.
bool IsPumping();
// Existing native progressive hook may update cadence for a matching identity.
void ObserveProgressiveStart(uintptr_t view);
// Only after the original progressive function returns normally. It records
// work for the innermost native timer scope; it never presents by itself.
void ObserveProgressiveComplete(uintptr_t view);
class NaturalTimerScope {
public:
    // Caller passes current transform-group + enabled status. The scope also
    // requires a view already tracked by this gesture's successful request.
    NaturalTimerScope(uintptr_t view,bool enabled);
    ~NaturalTimerScope();
    NaturalTimerScope(const NaturalTimerScope&)=delete;
    NaturalTimerScope& operator=(const NaturalTimerScope&)=delete;
    // Explicitly call only after the full original timer handler returns.
    // Native exceptions bypass Finish; destructor only restores the TLS scope.
    void Finish() noexcept;
private:
    friend void ObserveProgressiveComplete(uintptr_t view);
    NaturalTimerScope* previous=nullptr;
    uintptr_t view=0;uint64_t generation=0;
    bool eligible=false,progressiveCompleted=false,finished=false;
};
struct Counters {
    uint64_t requests=0,pumps=0,rateSkipped=0,reentrantSkipped=0,invalidView=0,emptyQueue=0;
    uint64_t blockedSkipped=0,errors=0,rearmAttempts=0,rearmFailures=0;
    uint64_t viewOverflow=0,cleanupFailures=0;
    uint64_t naturalPresentCalls=0,naturalPresentErrors=0;
    double nativeFrameMs=0,maxNativeFrameMs=0,nativePresentMs=0,maxNativePresentMs=0;
    double pumpSpanMs=0,maxPumpSpanMs=0;
    double naturalPresentMs=0,maxNaturalPresentMs=0;
};
Counters Snapshot();
}
