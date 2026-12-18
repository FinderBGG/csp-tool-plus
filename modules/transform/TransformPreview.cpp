#include "TransformPreview.h"
#include "ChannelAProfileRuntime.h"
#include "TransformHostProfile.h"
#include "TransformFramePump.h"
#include "TransformVisualNative.h"
#include "FreeTransform.h"
#include <array>
#include <cstring>
#include <exception>

namespace TransformPreview {
namespace {
using Move = void(*)(uintptr_t, uintptr_t);
using Release = void(*)(uintptr_t, uintptr_t, uintptr_t);
Move originalMove = nullptr;
Release originalRelease = nullptr;
bool available = false, enabled = false;
thread_local uint32_t updateDepth = 0;
thread_local uint32_t observationDepth = 0;
thread_local uint32_t releaseDepth = 0;
thread_local uint64_t nextGeneration = 0;

struct Latency {
    uint64_t samples = 0, ticks = 0, maxTicks = 0;
    void Add(uint64_t elapsed) { ++samples; ticks += elapsed; if (elapsed > maxTicks) maxTicks = elapsed; }
};
struct GapStats {
    Latency elapsed;
    std::array<uint64_t, 6> buckets{};
    void Add(uint64_t ticks, double millisecondsPerTick) {
        elapsed.Add(ticks);
        const double ms = ticks * millisecondsPerTick;
        const size_t bucket = ms < 4 ? 0 : ms < 8 ? 1 : ms < 16 ? 2 : ms < 33 ? 3 : ms < 100 ? 4 : 5;
        ++buckets[bucket];
    }
};
struct ProgressiveOrigin {
    uint64_t calls = 0, outerCalls = 0, ticks = 0, maxTicks = 0, interrupted = 0;
};
struct ViewIdentity {
    uintptr_t identity = 0;
    uint64_t firstRequest = 0, lastRequest = 0;
    uint32_t timerDepth = 0;
    bool waitingForProgressive = false;
};
struct Metrics {
    uint64_t generation = 0, firstMove = 0, lastMove = 0;
    uint64_t lastMoveReturn = 0;
    bool hasMoveReturn = false;
    double millisecondsPerTick = 0;
    GapStats moveStartGap, moveReturnGap;
    ProgressiveOrigin pumpProgressive, naturalProgressive;
    uint64_t moves = 0, enabledMoves = 0, requests = 0, shortened = 0, unknownDuration = 0, interrupted = 0;
    uint64_t outerMoves = 0, enabledOuterMoves = 0, settingChanges = 0;
    uint64_t ticks = 0, maxTicks = 0;
    std::array<ViewIdentity, 8> views{};
    size_t viewCount = 0;
    uint64_t viewOverflow = 0, untrackedRequests = 0, supersededRequests = 0;
    uint64_t timerCallbacks = 0, outerTimerCalls = 0, timerTicks = 0, maxTimerTicks = 0, timerInterrupted = 0;
    uint64_t progressiveCalls = 0, outerProgressiveCalls = 0, progressiveInTimer = 0, forceCalls = 0;
    uint64_t progressiveTicks = 0, maxProgressiveTicks = 0, progressiveInterrupted = 0;
    uint32_t timerDepth = 0, progressiveDepth = 0;
    Latency firstEntry, lastEntry, firstComplete, lastComplete;
    TransformFramePump::Counters pumpBefore;
    bool pumpBusyAtStart = false;
};
thread_local Metrics metrics;

uint64_t Elapsed(uint64_t now, uint64_t before) { return now >= before ? now - before : 0; }
bool ObservingGroup() { return available && enabled && TransformHost::Supported() && metrics.generation && metrics.moves; }
size_t FindView(uintptr_t identity) {
    if (identity) for (size_t i = 0; i < metrics.viewCount; ++i) if (metrics.views[i].identity == identity) return i;
    return metrics.views.size();
}

void StartGroup(uint64_t now) {
    TransformFramePump::Reset();
    metrics = {}; if (!++nextGeneration) ++nextGeneration;
    metrics.generation = nextGeneration; metrics.firstMove = metrics.lastMove = now;
    const auto frequency = ChannelAClean::PerfFrequency();
    metrics.millisecondsPerTick = frequency ? 1000.0 / static_cast<double>(frequency) : 0.0;
    metrics.pumpBefore = TransformFramePump::Snapshot();
    metrics.pumpBusyAtStart = TransformFramePump::IsDispatching();
}

void FinishGroup(bool releaseCompleted) noexcept {
    if (!metrics.moves) return;
    if (!enabled) { metrics = {}; return; }
    try {
        const auto frequency = ChannelAClean::PerfFrequency();
        const double scale = frequency ? 1000.0 / static_cast<double>(frequency) : 0.0;
        const auto elapsed = Elapsed(ChannelAClean::PerfCounter(), metrics.firstMove);
        const auto pumpAfter = TransformFramePump::Snapshot(); const auto& before = metrics.pumpBefore;
        const bool pumpReset = pumpAfter.requests < before.requests || pumpAfter.pumps < before.pumps ||
            pumpAfter.rateSkipped < before.rateSkipped || pumpAfter.reentrantSkipped < before.reentrantSkipped ||
            pumpAfter.invalidView < before.invalidView || pumpAfter.emptyQueue < before.emptyQueue ||
            pumpAfter.blockedSkipped < before.blockedSkipped || pumpAfter.errors < before.errors ||
            pumpAfter.rearmAttempts < before.rearmAttempts || pumpAfter.rearmFailures < before.rearmFailures ||
            pumpAfter.viewOverflow < before.viewOverflow || pumpAfter.cleanupFailures < before.cleanupFailures ||
            pumpAfter.nativeFrameMs < before.nativeFrameMs || pumpAfter.nativePresentMs < before.nativePresentMs ||
            pumpAfter.pumpSpanMs < before.pumpSpanMs;
        const double frameMs = pumpAfter.nativeFrameMs >= before.nativeFrameMs ? pumpAfter.nativeFrameMs - before.nativeFrameMs : 0;
        const double presentMs = pumpAfter.nativePresentMs >= before.nativePresentMs ? pumpAfter.nativePresentMs - before.nativePresentMs : 0;
        const double spanMs = pumpAfter.pumpSpanMs >= before.pumpSpanMs ? pumpAfter.pumpSpanMs - before.pumpSpanMs : 0;
        uint64_t pendingViews = 0;
        for (size_t i = 0; i < metrics.viewCount; ++i) if (metrics.views[i].waitingForProgressive) ++pendingViews;
        const double meanMove = metrics.outerMoves ? metrics.ticks * scale / metrics.outerMoves : 0.0;
        const auto hostName = ChannelAClean::HostDisplayName();
        CspPlus::CspPlusHost::Logf("TransformPreview",
            "CSP+ %s transform preview: moves=%llu enabled_moves=%llu requests=%llu shortened=%llu unknown_duration=%llu move_ms=%.3f max_move_ms=%.3f interrupted=%llu generation=%llu outer_moves=%llu enabled_outer_moves=%llu mean_outer_move_ms=%.3f elapsed_ms=%.3f input_span_ms=%.3f setting_changes=%llu release_completed=%d",
            hostName.c_str(), metrics.moves, metrics.enabledMoves, metrics.requests, metrics.shortened, metrics.unknownDuration,
            metrics.ticks * scale, metrics.maxTicks * scale, metrics.interrupted, metrics.generation, metrics.outerMoves, metrics.enabledOuterMoves,
            meanMove, elapsed * scale, Elapsed(metrics.lastMove, metrics.firstMove) * scale, metrics.settingChanges, releaseCompleted ? 1 : 0);
        CspPlus::CspPlusHost::Logf("TransformPreview",
            "CSP+ %s transform canvas observations: generation=%llu views=%llu pending_views=%llu timer_callbacks=%llu progressive_calls=%llu pump_calls=%llu pump_errors=%llu pump_frame_ms=%.3f pump_present_ms=%.3f pump_span_ms=%.3f pump_reset=%d",
            hostName.c_str(), metrics.generation, static_cast<uint64_t>(metrics.viewCount), pendingViews,
            metrics.timerCallbacks, metrics.progressiveCalls, Elapsed(pumpAfter.pumps, before.pumps),
            Elapsed(pumpAfter.errors, before.errors), frameMs, presentMs, spanMs, pumpReset ? 1 : 0);
    } catch (...) {}
    metrics = {};
}

struct DepthScope {
    uint32_t previous = updateDepth;
    uint32_t previousObservation = observationDepth;
    DepthScope(bool observing, bool updating) {
        observationDepth = observing ? previousObservation + 1 : 0;
        updateDepth = updating ? previous + 1 : 0;
    }
    ~DepthScope() { updateDepth = previous; observationDepth = previousObservation; }
};

void HookMove(uintptr_t self, uintptr_t context) {
    const bool observing = available && enabled && TransformHost::Supported();
    const bool active = observing && enabled;
    DepthScope scope(observing, active);
    if (!observing) { originalMove(self, context); return; }
    const auto now = observationDepth == 1 ? ChannelAClean::PerfCounter() : 0;
    if (!metrics.moves) StartGroup(now);
    ++metrics.moves; if (active) ++metrics.enabledMoves;
    if (observationDepth == 1) {
        if (metrics.outerMoves) metrics.moveStartGap.Add(Elapsed(now, metrics.lastMove), metrics.millisecondsPerTick);
        if (metrics.hasMoveReturn) metrics.moveReturnGap.Add(Elapsed(now, metrics.lastMoveReturn), metrics.millisecondsPerTick);
        ++metrics.outerMoves; if (active) ++metrics.enabledOuterMoves; metrics.lastMove = now;
    }
    struct Timing {
        bool outer = observationDepth == 1, completed = false;
        uint64_t start = outer ? ChannelAClean::PerfCounter() : 0;
        uint64_t generation = metrics.generation;
        ~Timing() {
            if (generation != metrics.generation) return;
            if (!completed) ++metrics.interrupted;
            if (outer) {
                const auto cur = ChannelAClean::PerfCounter();
                const auto ticks = Elapsed(cur, start);
                metrics.ticks += ticks; if (ticks > metrics.maxTicks) metrics.maxTicks = ticks;
                metrics.lastMoveReturn = cur; metrics.hasMoveReturn = true;
            }
        }
    } timing;
    TransformVisualNative::MoveScope visual(self, context, active);
    originalMove(self, context);
    timing.completed = true;
}

void HookRelease(uintptr_t self, uintptr_t context, uintptr_t handled) {
    const bool outer = observationDepth == 0 && releaseDepth == 0;
    DepthScope outsideMove(false, false);
    struct ReleaseScope {
        bool outer, completed = false; uint64_t generation = metrics.generation;
        explicit ReleaseScope(bool value) : outer(value) { ++releaseDepth; }
        ~ReleaseScope() {
            --releaseDepth;
            if (outer && generation == metrics.generation) {
                FinishGroup(completed);
                if (available && TransformHost::Supported()) TransformFramePump::Reset();
            }
        }
    } releaseScope(outer);
    TransformVisualNative::ReleaseScope visual(context);
    originalRelease(self, context, handled);
    visual.Finish();
    releaseScope.completed = true;
}

bool Preflight(uintptr_t base) {
    return base != 0 && TransformHost::Supported() &&
           TransformHost::Rva(0x2d56fd0) != 0 && TransformHost::Rva(0x2d57800) != 0;
}
} // namespace

bool Available() { return available; }
bool IsEnabled() { return available && enabled && TransformHost::Supported(); }
bool IsUpdating() { return IsEnabled() && updateDepth != 0; }
bool IsObservingUpdate() { return available && enabled && TransformHost::Supported() && observationDepth != 0; }
bool IsObservingGroup() { return ObservingGroup(); }

void RecordCanvasRequest(bool shortened, bool knownDuration) { RecordCanvasRequest(0, shortened, knownDuration); }
void RecordCanvasRequest(uintptr_t view, bool shortened, bool knownDuration) {
    if (!IsObservingUpdate()) return;
    ++metrics.requests; if (shortened) ++metrics.shortened; if (!knownDuration) ++metrics.unknownDuration;
    if (!view) { ++metrics.untrackedRequests; return; }
    auto index = FindView(view);
    if (index == metrics.views.size()) {
        if (metrics.viewCount == metrics.views.size()) { ++metrics.viewOverflow; return; }
        index = metrics.viewCount++; metrics.views[index].identity = view;
    }
    auto& identity = metrics.views[index];
    const auto now = ChannelAClean::PerfCounter();
    if (identity.waitingForProgressive) ++metrics.supersededRequests;
    else { identity.waitingForProgressive = true; identity.firstRequest = now; }
    identity.lastRequest = now;
}

ObserveCanvasTimer::ObserveCanvasTimer(uintptr_t view) {
    if (!ObservingGroup()) return;
    slot = FindView(view); if (slot == metrics.views.size()) return;
    generation = metrics.generation; exceptions = std::uncaught_exceptions();
    ++metrics.timerCallbacks; ++metrics.views[slot].timerDepth;
    outer = metrics.timerDepth++ == 0;
    if (outer) { ++metrics.outerTimerCalls; start = ChannelAClean::PerfCounter(); }
}

ObserveCanvasTimer::~ObserveCanvasTimer() noexcept {
    if (!generation || generation != metrics.generation) return;
    if (std::uncaught_exceptions() > exceptions) ++metrics.timerInterrupted;
    if (outer) {
        const auto elapsed = Elapsed(ChannelAClean::PerfCounter(), start);
        metrics.timerTicks += elapsed; if (elapsed > metrics.maxTimerTicks) metrics.maxTimerTicks = elapsed;
    }
    --metrics.views[slot].timerDepth; --metrics.timerDepth;
}

ObserveCanvasProgressive::ObserveCanvasProgressive(uintptr_t view, int32_t force) {
    if (!ObservingGroup()) return;
    const auto index = FindView(view); if (index == metrics.views.size()) return;
    generation = metrics.generation; exceptions = std::uncaught_exceptions();
    start = ChannelAClean::PerfCounter();
    activePump = TransformFramePump::IsPumping();
    auto& origin = activePump ? metrics.pumpProgressive : metrics.naturalProgressive;
    ++origin.calls;
    ++metrics.progressiveCalls; if (force) ++metrics.forceCalls;
    auto& identity = metrics.views[index]; if (identity.timerDepth) ++metrics.progressiveInTimer;
    outer = metrics.progressiveDepth++ == 0; if (outer) { ++metrics.outerProgressiveCalls; ++origin.outerCalls; }
    if (identity.waitingForProgressive) {
        hasRequest = true; firstRequest = identity.firstRequest; lastRequest = identity.lastRequest;
        metrics.firstEntry.Add(Elapsed(start, firstRequest));
        metrics.lastEntry.Add(Elapsed(start, lastRequest));
        identity.waitingForProgressive = false;
    }
}

ObserveCanvasProgressive::~ObserveCanvasProgressive() noexcept {
    if (!generation || generation != metrics.generation) return;
    const auto now = ChannelAClean::PerfCounter();
    auto& origin = activePump ? metrics.pumpProgressive : metrics.naturalProgressive;
    const bool interrupted = std::uncaught_exceptions() > exceptions;
    if (interrupted) { ++metrics.progressiveInterrupted; ++origin.interrupted; }
    if (outer) {
        const auto elapsed = Elapsed(now, start);
        metrics.progressiveTicks += elapsed;
        if (elapsed > metrics.maxProgressiveTicks) metrics.maxProgressiveTicks = elapsed;
        origin.ticks += elapsed; if (elapsed > origin.maxTicks) origin.maxTicks = elapsed;
    }
    if (hasRequest && !interrupted) {
        metrics.firstComplete.Add(Elapsed(now, firstRequest));
        metrics.lastComplete.Add(Elapsed(now, lastRequest));
    }
    --metrics.progressiveDepth;
}

void Enable() {
    if (available && TransformHost::Supported()) {
        if (!enabled && metrics.moves) ++metrics.settingChanges;
        enabled = true;
        TransformVisualNative::SetEnabled(true);
        FreeTransform::SetEnabled(true);
    }
}

void Disable() {
    if (enabled && ObservingGroup()) ++metrics.settingChanges;
    enabled = false;
    TransformVisualNative::SetEnabled(false);
    FreeTransform::SetEnabled(false);
    if (available && TransformHost::Supported()) TransformFramePump::Reset();
}

void Init() {
    available = false; enabled = false;
    if (!TransformHost::Supported()) return;
    const auto base = CspPlus::CspPlusHooks::GetBaseAddr();
    if (!Preflight(base)) {
        CspPlus::CspPlusHost::Logf("TransformPreview",
            "CSP+ %s transform preview preflight failed; no hooks queued",
            ChannelAClean::HostDisplayName().c_str());
        return;
    }
    if (!CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(base + TransformHost::Rva(0x2d56fd0)),
            reinterpret_cast<void*>(HookMove), reinterpret_cast<void**>(&originalMove)) ||
        !CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(base + TransformHost::Rva(0x2d57800)),
            reinterpret_cast<void*>(HookRelease), reinterpret_cast<void**>(&originalRelease))) {
        return;
    }
    available = true;
    CspPlus::CspPlusHost::Logf("TransformPreview",
        "CSP+ %s transform preview hooks ready; native transform and 100 ms refinement retained",
        ChannelAClean::HostDisplayName().c_str());
}
} // namespace TransformPreview

namespace CspPlusTransform {
namespace {
bool InitTransformModule() noexcept {
    TransformFramePump::Init();
    TransformVisualNative::Init();
    TransformPreview::Init();
    FreeTransform::Install();
    return TransformPreview::Available() || FreeTransform::Available();
}

void ShutdownTransformModule() noexcept {
    TransformPreview::Disable();
    FreeTransform::Shutdown();
}

bool IsTransformAvailable() noexcept {
    return TransformPreview::Available() || FreeTransform::Available();
}

bool IsTransformActive() noexcept {
    return TransformPreview::IsEnabled();
}

bool SetTransformEnabled(bool on) noexcept {
    if (on) TransformPreview::Enable();
    else TransformPreview::Disable();
    return true;
}
} // namespace

void RegisterWithCore() noexcept {
    CspPlus::ModuleDescriptor desc{};
    desc.name = "channelA.freeTransform";
    desc.tier = 2u;
    desc.featureBit = CspPlus::FeatureBits::SmoothTransform;
    desc.initFn = &InitTransformModule;
    desc.shutdownFn = &ShutdownTransformModule;
    desc.isAvailableFn = &IsTransformAvailable;
    desc.isActiveFn = &IsTransformActive;
    desc.setEnabledFn = &SetTransformEnabled;
    CspPlus::CspPlusModules::RegisterModule(desc);
}
} // namespace CspPlusTransform
