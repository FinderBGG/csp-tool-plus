#pragma once
#include <cstdint>
#include <optional>
#include "TransformVisualPreview.h"

namespace TransformVisualNative {
void Init();
bool Available();
void SetEnabled(bool enabled) noexcept;
bool IsRestoring() noexcept;

class MoveScope {
public:
    MoveScope(uintptr_t nativeTool,uintptr_t nativeContext,bool enabled) noexcept;
    ~MoveScope();
    MoveScope(const MoveScope&)=delete;
    MoveScope& operator=(const MoveScope&)=delete;
private:
    friend class CanvasScope;
    MoveScope* previous_=nullptr;
    uintptr_t keeper_[2]{},view_=0;
    bool eligible_=false;
    int uncaught_=0;
};
class CanvasScope {
public:
    // Bracket the complete request including active presentation. Construct a
    // denied scope too: unrelated nested canvas work must not inherit a lease.
    CanvasScope(uintptr_t borrowedView,bool allowed) noexcept;
    ~CanvasScope();
    CanvasScope(const CanvasScope&)=delete;
    CanvasScope& operator=(const CanvasScope&)=delete;
private:
    friend struct NativeCanvasAccess;
    CanvasScope* previous_=nullptr;
    uintptr_t renderer_[2]{},root_[2]{},viewKeeper_[2]{},view_=0;
    std::optional<TransformVisualPreview::FrameScope> frame_;
    bool leaseCounted_=false;
    int uncaught_=0;
};
class ReleaseScope {
public:
    explicit ReleaseScope(uintptr_t nativeContext) noexcept;
    ~ReleaseScope();
    // Call only after the native release returned normally. An exception keeps
    // cache restoration pending and disables new softening until restart.
    void Finish() noexcept;
    ReleaseScope(const ReleaseScope&)=delete;
    ReleaseScope& operator=(const ReleaseScope&)=delete;
private:
    TransformVisualPreview::BlockScope block_;
    uintptr_t keeper_[2]{},view_=0;
    bool finished_=false;
};
struct Counters {
    uint64_t parents=0,workers=0,softenedSamplers=0,reconciliations=0;
    uint64_t cacheInvalidations=0,restoreRequests=0,restoreCompleted=0;
    uint64_t restorePending=0,deniedScopes=0,slotOverflow=0,errors=0;
    uint64_t downArmed=0,gestureStarted=0,gestureEnded=0,asyncCanvas=0,paintFallback=0;
};
Counters Snapshot() noexcept;
}
