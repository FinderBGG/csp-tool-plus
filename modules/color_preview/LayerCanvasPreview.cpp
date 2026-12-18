#include "LayerCanvasPreview.h"
#include "DelayColorPreview.h"
#include "ExtraColorPreview.h"
#include "ChannelAProfileRuntime.h"
#include "TransformHostProfile.h"
#include "TransformPreview.h"
#include "TransformFramePump.h"
#include "TransformVisualNative.h"
#include <cstring>

namespace LayerCanvasPreview {
namespace {
using Request = void(*)(uintptr_t, uintptr_t);
using RequestV4 = void(*)(uintptr_t, uintptr_t, uintptr_t, int32_t);
using Timer = uintptr_t(*)(uintptr_t, uintptr_t);
using Progressive = void(*)(uintptr_t, int32_t);
using DurationCtor = uintptr_t(*)(uintptr_t, int64_t);
using DurationDtor = void(*)(uintptr_t);

Request originalRequest = nullptr;
RequestV4 originalRequestV4 = nullptr;
Timer originalTimer = nullptr;
Progressive originalProgressive = nullptr;
DurationCtor durationCtor = nullptr;
DurationDtor durationDtor = nullptr;
bool available = false;
thread_local detail::Session* current = nullptr;

bool SupportedHost() noexcept {
    return ChannelAClean::ProfileCache::Instance().HasVerifiedCore() &&
           (ChannelAClean::IsCsp() || ChannelAClean::IsUdm());
}

uintptr_t ResolveRva(uint32_t canonical) noexcept {
    return static_cast<uintptr_t>(ChannelAClean::ResolveCanonicalRva(canonical));
}

const char* FeatureName(Feature feature) {
    switch (feature) {
    case Feature::Hsv: return "HSV";
    case Feature::ColorBalance: return "color_balance";
    case Feature::Levels: return "levels";
    case Feature::ToneCurve: return "tone_curve";
    default: return "unknown";
    }
}

bool KnownView(const detail::Session& session, uintptr_t view) {
    for (size_t i = 0; i < session.viewCount; ++i) if (session.views[i] == view) return true;
    return false;
}

bool AddView(detail::Session& session, uintptr_t view) {
    if (KnownView(session, view)) return true;
    if (!view || session.viewCount == 8) { ++session.viewOverflow; return false; }
    session.views[session.viewCount++] = view;
    return true;
}

bool QueueCount(uintptr_t view, uint64_t& count) {
    uintptr_t bounds[2]{};
    if (!ChannelAClean::SafeRead(view + 0x240, bounds, sizeof(bounds)) || bounds[1] < bounds[0] ||
        (bounds[1] - bounds[0]) % 16 || (bounds[1] - bounds[0]) / 16 > 1000000) {
        return false;
    }
    count = (bounds[1] - bounds[0]) / 16;
    return true;
}

struct NativeDuration {
    alignas(8) uint64_t data[2]{};
    NativeDuration() { durationCtor(reinterpret_cast<uintptr_t>(data), 1); }
    ~NativeDuration() { durationDtor(reinterpret_cast<uintptr_t>(data)); }
};

template<class CallFn>
void HookRequestImpl(uintptr_t view, uintptr_t duration, CallFn&& callOriginal) {
    TransformVisualNative::CanvasScope visual(view, available && TransformHost::Supported() && TransformPreview::IsEnabled());
    if (available && TransformHost::Supported() && !TransformFramePump::IsDispatching() && TransformPreview::IsObservingUpdate()) {
        int64_t nanoseconds = 0;
        const bool known = ChannelAClean::SafeReadField(duration, 8, nanoseconds) && nanoseconds == 10000000;
        const bool shorten = known && TransformPreview::IsUpdating();
        TransformPreview::RecordCanvasRequest(view, shorten, known);
        if (shorten) {
            NativeDuration oneMillisecond;
            callOriginal(reinterpret_cast<uintptr_t>(oneMillisecond.data));
            if (TransformPreview::IsUpdating()) TransformFramePump::AfterRequest(view);
        } else {
            callOriginal(duration);
        }
        return;
    }
    auto* session = current;
    if (!available || !session || !SupportedHost()) { callOriginal(duration); return; }
    ++session->requests;
    if (!session->parameterDepth) { callOriginal(duration); return; }
    ++session->parameterRequests;
    int64_t nanoseconds = 0;
    if (!ChannelAClean::SafeReadField(duration, 8, nanoseconds) || nanoseconds != 10000000) {
        ++session->unknownDuration;
        callOriginal(duration);
        return;
    }
    if (!AddView(*session, view)) { callOriginal(duration); return; }
    NativeDuration oneMillisecond;
    ++session->shortened;
    callOriginal(reinterpret_cast<uintptr_t>(oneMillisecond.data));
}

void HookRequest(uintptr_t view, uintptr_t duration) {
    HookRequestImpl(view, duration, [&](uintptr_t dur) { originalRequest(view, dur); });
}

void HookRequestV4(uintptr_t view, uintptr_t arg2, uintptr_t duration, int32_t resetMode) {
    HookRequestImpl(view, duration, [&](uintptr_t dur) { originalRequestV4(view, arg2, dur, resetMode); });
}

uintptr_t HookTimer(uintptr_t view, uintptr_t event) {
    TransformVisualNative::CanvasScope visual(view, available && TransformHost::Supported() && TransformPreview::IsEnabled());
    TransformFramePump::NaturalTimerScope naturalFrame(view, available && TransformHost::Supported() &&
        TransformPreview::IsEnabled() && TransformPreview::IsObservingGroup());
    const auto result = [&]() {
        TransformPreview::ObserveCanvasTimer transformTimer(view);
        auto* session = current;
        if (!available || !session || !SupportedHost() || !KnownView(*session, view)) {
            return originalTimer(view, event);
        }
        ++session->timerCallbacks;
        struct Scope { detail::Session& s; Scope(detail::Session& v) : s(v) { ++s.timerDepth; } ~Scope() { --s.timerDepth; } } scope(*session);
        return originalTimer(view, event);
    }();
    naturalFrame.Finish();
    return result;
}

void HookProgressive(uintptr_t view, int32_t force) {
    TransformVisualNative::CanvasScope visual(view, !force && available && TransformHost::Supported() && TransformPreview::IsEnabled());
    TransformFramePump::ObserveProgressiveStart(view);
    TransformPreview::ObserveCanvasProgressive transformProgressive(view, force);
    auto* session = current;
    if (!available || !session || !SupportedHost() || !KnownView(*session, view)) {
        originalProgressive(view, force);
        TransformFramePump::ObserveProgressiveComplete(view);
        return;
    }
    ++session->progressiveCalls;
    if (force) ++session->forceCalls;
    else if (session->timerDepth) ++session->progressiveTicks;
    uint64_t count = 0;
    if (QueueCount(view, count)) session->queueBefore += count; else ++session->queueUnreadable;
    struct Timing {
        detail::Session& s;
        uint64_t start = ChannelAClean::PerfCounter();
        bool completed = false;
        ~Timing() { if (!completed) ++s.interrupted; }
        void Finish() {
            const double ms = (ChannelAClean::PerfCounter() - start) * s.millisecondsPerTick;
            s.progressiveMs += ms;
            if (ms > s.maxProgressiveMs) s.maxProgressiveMs = ms;
            completed = true;
        }
    } timing{*session};
    originalProgressive(view, force);
    timing.Finish();
    if (QueueCount(view, count)) session->queueAfter += count; else ++session->queueUnreadable;
    TransformFramePump::ObserveProgressiveComplete(view);
}
} // namespace

bool Available() { return available; }

void Init() {
    available = false;
    if (!SupportedHost()) return;
    const auto base = CspPlus::CspPlusHooks::GetBaseAddr();
    if (!base) return;
    const uintptr_t requestRva = ResolveRva(0x2aab130);
    const uintptr_t timerRva = ResolveRva(0x2aaeb40);
    const uintptr_t progressiveRva = ResolveRva(0x2aa10b0);
    const uintptr_t durCtorRva = ResolveRva(0x20ec370);
    const uintptr_t durDtorRva = ResolveRva(0x20ec2b0);
    if (!requestRva || !timerRva || !progressiveRva || !durCtorRva || !durDtorRva) {
        CspPlus::CspPlusHost::Logf("LayerCanvasPreview",
            "CSP+ %s layer canvas hook preflight failed (missing canonical RVA)",
            ChannelAClean::HostDisplayName().c_str());
        return;
    }
    const auto request = base + requestRva;
    const auto timer = base + timerRva;
    const auto progressive = base + progressiveRva;
    durationCtor = reinterpret_cast<DurationCtor>(base + durCtorRva);
    durationDtor = reinterpret_cast<DurationDtor>(base + durDtorRva);

    const bool useRequestV4 = ChannelAClean::ProfileCache::Instance().LayerCanvasRequestAbi() == 4u;
    const bool requestHookOk = useRequestV4
        ? CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(request), reinterpret_cast<void*>(HookRequestV4), reinterpret_cast<void**>(&originalRequestV4))
        : CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(request), reinterpret_cast<void*>(HookRequest), reinterpret_cast<void**>(&originalRequest));
    if (!requestHookOk ||
        !CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(timer), reinterpret_cast<void*>(HookTimer), reinterpret_cast<void**>(&originalTimer)) ||
        !CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(progressive), reinterpret_cast<void*>(HookProgressive), reinterpret_cast<void**>(&originalProgressive))) {
        CspPlus::CspPlusHost::Logf("LayerCanvasPreview",
            "CSP+ %s layer canvas hook queue failed",
            ChannelAClean::HostDisplayName().c_str());
        return;
    }
    available = true;
}

ModalScope::ModalScope(Feature feature) {
    if (!available || !SupportedHost()) return;
    const auto frequency = ChannelAClean::PerfFrequency();
    state.millisecondsPerTick = frequency ? 1000.0 / static_cast<double>(frequency) : 0;
    state.feature = feature;
    state.previous = current;
    current = feature == Feature::None ? nullptr : &state;
    active = true;
}

ModalScope::~ModalScope() {
    if (!active) return;
    current = state.previous;
    if (state.feature == Feature::None) return;
    CspPlus::CspPlusHost::Logf("LayerCanvasPreview",
        "CSP+ %s layer canvas session: feature=%s result=%lld requests=%llu parameter_requests=%llu shortened_10_to_1ms=%llu unknown_duration=%llu views=%llu view_overflow=%llu timer_callbacks=%llu progressive_ticks=%llu progressive_calls=%llu force_calls=%llu progressive_ms=%.3f max_progressive_ms=%.3f queue_before=%llu queue_after=%llu queue_unreadable=%llu interrupted=%llu",
        ChannelAClean::IsUdm() ? "UDM" : "CSP", FeatureName(state.feature), state.result, state.requests,
        state.parameterRequests, state.shortened, state.unknownDuration,
        static_cast<uint64_t>(state.viewCount), state.viewOverflow, state.timerCallbacks,
        state.progressiveTicks, state.progressiveCalls, state.forceCalls, state.progressiveMs,
        state.maxProgressiveMs, state.queueBefore, state.queueAfter, state.queueUnreadable, state.interrupted);
}

ParameterScope::ParameterScope(bool valueChange) {
    if (valueChange && available && SupportedHost() && current) {
        state = current;
        ++state->parameterDepth;
    }
}

ParameterScope::~ParameterScope() { if (state) --state->parameterDepth; }
} // namespace LayerCanvasPreview

namespace CspPlusColorPreview {
namespace {
bool InitColorPreviewModule() noexcept {
    LayerCanvasPreview::Init();
    DelayColorPreview::Init();
    ExtraColorPreview::Init();
    return LayerCanvasPreview::Available() || DelayColorPreview::Available() || ExtraColorPreview::Available();
}

void ShutdownColorPreviewModule() noexcept {
    DelayColorPreview::Disable();
    ExtraColorPreview::Disable();
}

bool IsColorPreviewAvailable() noexcept {
    return LayerCanvasPreview::Available() || DelayColorPreview::Available() || ExtraColorPreview::Available();
}

bool IsColorPreviewActive() noexcept {
    return DelayColorPreview::IsEnabled() || ExtraColorPreview::IsEnabled();
}

bool SetColorPreviewEnabled(bool on) noexcept {
    if (on) {
        DelayColorPreview::Enable();
        ExtraColorPreview::Enable();
    } else {
        DelayColorPreview::Disable();
        ExtraColorPreview::Disable();
    }
    return true;
}
} // namespace

void RegisterWithCore() noexcept {
    CspPlus::ModuleDescriptor desc{};
    desc.name = "channelA.colorPreview";
    desc.tier = 1u;
    desc.featureBit = 0u;
    desc.initFn = &InitColorPreviewModule;
    desc.shutdownFn = &ShutdownColorPreviewModule;
    desc.isAvailableFn = &IsColorPreviewAvailable;
    desc.isActiveFn = &IsColorPreviewActive;
    desc.setEnabledFn = &SetColorPreviewEnabled;
    CspPlus::CspPlusModules::RegisterModule(desc);
}
} // namespace CspPlusColorPreview
