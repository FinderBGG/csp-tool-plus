#pragma once
#include "InputJournal.h"
#include "CursorFeed.h"
#include "CanvasMouseArchive.h"
#include <windows.h>

namespace BrushLabInputTrace {struct TestAccess;}
namespace BrushLabTabDelivery {class Gate;struct LiveInput;}
namespace BrushLabGuide {class GuideFeed;}
namespace BrushLabInput {
struct MouseConfig {
    DWORD process=0;HWND root=nullptr;RECT screenScope{};
    RECT excludedScreen{};bool hasExclusion=false;
    uint64_t session=0,context=0;
    size_t capacity=262144;DWORD durationMs=15000;
    // Continuous is explicit opt-in: durationMs is ignored until RequestStop.
    // Its diagnostic mirror is a bounded first prefix, independent of recycling.
    bool continuous=false;size_t evidenceCapacity=65536;
    HWND panel=nullptr;
    bool persistentSession=false;
    CanvasMouseArchive* archive=nullptr;
    BrushLabGuide::GuideFeed* guideFeed=nullptr;
    // Optional wait-free tool check (called on WH_MOUSE_LL thread). When returning false
    // (non-brush tool selected, e.g. Liquify/Selection/Move/Hand), guide emission is
    // suppressed completely so zero white guide lines flash on non-brush strokes.
    bool (*guideToolAllowed)() noexcept=nullptr;
    // Optional wait-free stylus activity check (called on WH_MOUSE_LL thread). When
    // returning true (Wintab/TabletPC pen active), suppresses mouse guide emission so
    // Wintab-synthesized mouse events (dwExtraInfo==0) never hijack LiveCanvasGuide.
    bool (*guideSuppressMouse)(uint64_t nowQpc) noexcept=nullptr;
    // Read-only low-level observation. The callback always forwards; only the
    // owner dispatcher can hold a complete, independently recorded UI pair.
    BrushLabTabDelivery::Gate* tabDelivery=nullptr;
    bool (*tabDeliveryLive)(void*,const Packet&,BrushLabTabDelivery::LiveInput&) noexcept=nullptr;
    void* tabDeliveryContext=nullptr;
    // Neutral collector observation, mutually exclusive with tabDelivery.
    // Runs after both raw stores; must not wait, allocate, do I/O, or retain
    // references to these stack values. Context outlives collector shutdown.
    // Returning true can defer only a fully stored outside-DOWN hint, never
    // consume a low-level callback or acknowledge any drawing input.
    bool (*documentRoutePacket)(void*,const Packet&,const OutsideStroke&,bool) noexcept=nullptr;
    void* documentRouteContext=nullptr;
};
struct MouseStatus {
    DWORD thread=0,error=0;
    bool ready=false,stopped=false,hookInstalled=false,unhookSucceeded=false;
    uint64_t callbacks=0,forwarded=0,admitted=0,scopeRejected=0,badPointer=0;
    uint64_t maximumOwnTicks=0,heartbeatQpc=0;
    JournalStatus journal{};
    JournalStatus evidence{};bool evidenceTruncated=false;
    // First interrupting producer boundary. Published once; Stopped is normal
    // control completion and never overwrites an earlier interruption.
    Boundary boundaryReason=Boundary::None;
    uint64_t boundaryQpc=0,boundaryPublished=0,boundaryReleased=0;
    uint64_t deferredOutsideHints=0;
};
// Narrow query seam for private hidden-window fixtures. Production uses the
// actual APIs below, only during DOWN, with no messages, allocation or file I/O.
struct MouseHitQuery {
    decltype(&WindowFromPoint) hit=&WindowFromPoint;
    decltype(&ChildWindowFromPointEx) child=&ChildWindowFromPointEx;
    decltype(&IsWindowVisible) visible=&IsWindowVisible;
    decltype(&GetWindowRect) rect=&GetWindowRect;
    decltype(&GetWindowThreadProcessId) threadProcess=&GetWindowThreadProcessId;
    decltype(&GetClassNameW) className=&GetClassNameW;
    decltype(&GetWindow) window=&GetWindow;
};
void ClassifyMouseDown(const MouseConfig&,POINT,Packet&,const MouseHitQuery& = MouseHitQuery{})noexcept;
class EarlyMouseCapture {
public:
    // Start, waits and destruction belong to one serialized controller. Readers
    // must finish before destruction. RequestStop may be called from the UI.
    explicit EarlyMouseCapture(const MouseConfig& config);
    ~EarlyMouseCapture();
    EarlyMouseCapture(const EarlyMouseCapture&)=delete;
    EarlyMouseCapture& operator=(const EarlyMouseCapture&)=delete;
    bool Start()noexcept;
    void RequestStop()noexcept;
    void RequestPrimaryStop()noexcept;
    bool WaitReady(DWORD milliseconds)noexcept;
    bool WaitStopped(DWORD milliseconds)noexcept;
    MouseStatus Status()const noexcept;
    bool HasInterruptingBoundary()const noexcept{return boundaryReason_.load(std::memory_order_acquire)!=Boundary::None;}
    // A producer hint only. The consumer confirms the original stored packet inside a read lease.
    uint64_t LatestOutsideDownEnd()const noexcept{return outsideDownEnd_.load(std::memory_order_acquire);}
    OutsideStroke StrokeAtOutsideDown(const Packet& click)const noexcept;
    const Journal& Records()const noexcept{return journal_;}
    const Journal& EvidenceRecords()const noexcept{return evidence_?*evidence_:journal_;}
    // The controller may bind the validated owner ID before its thread reads.
    bool BindConsumer(uint64_t owner)noexcept{return journal_.BindConsumer(owner);}
    bool ReadForConsumer(uint64_t index,Packet& out,uint64_t owner)noexcept {
        return owner==GetCurrentThreadId()&&journal_.ReadForConsumer(index,out,owner);
    }
    // InputTrace must defer this until all MouseRead leases have ended. It is an
    // explicit accounted-input acknowledgement, not a claim of completed pixels.
    bool Reclaim(uint64_t before,uint64_t owner)noexcept {
        return owner==GetCurrentThreadId()&&journal_.ReleaseThrough(before,owner);
    }
    const CursorFeed& Position()const noexcept{return cursor_;}
    // Kept public for a controlled ABI fixture; production uses the installed
    // callback below. This function never owns or changes the message.
    static LRESULT Forward(int code,WPARAM message,LPARAM data,
        EarlyMouseCapture* capture,decltype(&CallNextHookEx) next)noexcept;
private:
#ifdef BRUSHLAB_INPUT_TESTS
    friend struct InputFixture;
#endif
#ifdef BRUSHLAB_CANVAS_TESTS
    friend struct ArchiveFixture;
#endif
    static DWORD WINAPI Run(void* self)noexcept;
    static LRESULT CALLBACK Hook(int code,WPARAM message,LPARAM data)noexcept;
    void Loop()noexcept;
    void Observe(UINT message,const MSLLHOOKSTRUCT& data,uint64_t qpc)noexcept;
    void ObserveArchive(UINT message,const MSLLHOOKSTRUCT& data,uint64_t qpc)noexcept;
    void CheckArchiveWindow(uint64_t qpc)noexcept;
    void SealPrimary(Boundary reason)noexcept;
    void RecordAdmitted(UINT message,const MSLLHOOKSTRUCT& data,uint64_t qpc,decltype(&GetAsyncKeyState) keys=&GetAsyncKeyState,const MouseHitQuery* hitQuery=nullptr)noexcept;
    void ScopeBoundary(Boundary reason,uint64_t qpc,bool interrupting=true)noexcept;
    friend struct BrushLabInputTrace::TestAccess;
    bool Append(Packet packet,uint64_t thread)noexcept;
    bool ObserveDelivery(const Packet&,bool completeStorage)noexcept;
    enum class Gesture {Idle,CanvasDown,CanvasReleased};
    Gesture gesture_=Gesture::Idle;
    void TrackStroke(const Packet& packet) noexcept;
    OutsideStroke sourceStroke_{};
    // Only an outside DOWN publishes these words. All are sequentially
    // consistent so the reader's sequence checks bracket one coherent update.
    struct PublishedStroke {
        std::atomic<uint64_t> clickSequence{0}, downHit{0}, downSequence{0}, upSequence{0},
                              downQpc{0}, upQpc{0}, clickQpc{0};
    } lastOutsideStroke_;
    uint64_t previousQpc_=0, previousSequence_=0;
    bool releasedBeforeDown_=true;
    std::atomic<uint64_t> outsideDownEnd_{0};
    MouseConfig config_;Journal journal_;CursorFeed cursor_;std::unique_ptr<Journal> evidence_;
    HANDLE threadHandle_=nullptr,stopEvent_=nullptr,readyEvent_=nullptr;
    HANDLE primaryStopEvent_=nullptr;bool primarySealed_=false;
    std::atomic<DWORD> thread_{0},error_{0};
    std::atomic<bool> ready_{false},stopped_{false},hookInstalled_{false};
    std::atomic<bool> unhookSucceeded_{false};
    std::atomic<uint64_t> callbacks_{0},forwarded_{0},admitted_{0},scopeRejected_{0},badPointer_{0},maximumOwnTicks_{0},heartbeat_{0};
    std::atomic<uint64_t> deferredOutsideHints_{0};
    std::atomic<Boundary> boundaryReason_{Boundary::None};
    uint64_t boundaryQpc_=0,boundaryPublished_=0,boundaryReleased_=0;
    HHOOK hook_=nullptr;bool inScope_=false,leftDown_=false,deadlineReached_=false;
    HWND guideCanvas_=nullptr;bool guideActive_=false;
    HWND cachedFg_=nullptr;bool cachedFgAllowed_=false;
    RECT cachedRootRect_{},cachedPanelRect_{};
    ULONGLONG cachedRectTick_=0;
    ULONGLONG deadlineTick_=0;
    uint64_t cursorSequence_=0;
};
}
