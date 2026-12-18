#include "DelayColorPreview.h"
#include "ChannelAProfileRuntime.h"
#include <algorithm>
#include <array>
#include <cstring>

namespace {
using BinaryModalFn = int64_t(*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t);
using GradientModalFn = int64_t(*)(uint32_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uint32_t);
using BinaryParamFn = void(*)(uintptr_t, uintptr_t);
using EventFn = int64_t(*)(uintptr_t, uintptr_t);
using RegisterFn = void(*)(uintptr_t, uint32_t, uintptr_t, uintptr_t);
using CancelFn = void(*)(uintptr_t, uint32_t);
using DurationCtor = uintptr_t(*)(uintptr_t);
using DurationSet = void(*)(uintptr_t, int64_t);
using DurationDtor = void(*)(uintptr_t);
using IsTimerFn = int(*)(uint32_t);

BinaryModalFn binaryModal = nullptr;
GradientModalFn gradientModal = nullptr;
BinaryParamFn binaryParam = nullptr;
EventFn gradientParam = nullptr, binaryFrame = nullptr, gradientFrame = nullptr;
RegisterFn registerTimer = nullptr;
CancelFn cancelTimer = nullptr;
DurationCtor durationCtor = nullptr;
DurationSet durationSet = nullptr;
DurationDtor durationDtor = nullptr;
IsTimerFn isTimer = nullptr;
uintptr_t binaryThunk = 0, gradientThunk = 0;
uintptr_t cspDelegateTables[2]{};
bool available = false, enabled = false;

bool IsCspHost() noexcept { return ChannelAClean::IsCsp(); }
bool Supported() noexcept {
    return ChannelAClean::ProfileCache::Instance().HasVerifiedCore() &&
           (ChannelAClean::IsUdm() || ChannelAClean::IsCsp());
}
uintptr_t ResolveRva(uint32_t canonical) noexcept {
    return static_cast<uintptr_t>(ChannelAClean::ResolveCanonicalRva(canonical));
}

bool CspPreflight(uintptr_t base) {
    if (!base || !ChannelAClean::ProfileCache::Instance().HasVerifiedCore()) return false;
    const uint32_t tables[]{0x4439440, 0x445df70};
    const uint32_t managers[]{0x411d60, 0x9cf7a0};
    const uintptr_t invokerRva = ResolveRva(0x1943c0);
    if (!invokerRva) return false;
    for (size_t i = 0; i < 2; ++i) {
        const uintptr_t tRva = ResolveRva(tables[i]);
        const uintptr_t mRva = ResolveRva(managers[i]);
        if (!tRva || !mRva) return false;
        uintptr_t entries[2]{};
        if (!ChannelAClean::SafeRead(base + tRva, entries, sizeof(entries)) ||
            entries[0] != base + mRva || entries[1] != base + invokerRva) {
            CspPlus::CspPlusHost::Logf("DelayColorPreview",
                "CSP+ %s delay-color delegate table mismatch", ChannelAClean::HostDisplayName().c_str());
            return false;
        }
    }
    return true;
}

constexpr uint64_t frameInterval = 16;
enum class Kind { Binary, Gradient };
struct Session {
    Kind kind;
    Session* previous = nullptr;
    uintptr_t work = 0, owner = 0;
    uint32_t id = 0;
    bool hasId = false, pending = false, hasFrame = false;
    uint64_t lastStart = 0, generation = 0, events = 0, scheduled = 0, coalesced = 0,
             frames = 0, canceled = 0, drawMs = 0, maxMs = 0;
};
thread_local Session* binarySession = nullptr;
thread_local Session* gradientSession = nullptr;
thread_local Session* parameterSession = nullptr;
struct NativeFrame;
thread_local NativeFrame* currentFrame = nullptr;

struct NativeFrame {
    Session& session;
    NativeFrame* previous = currentFrame;
    bool started = false;
    uint64_t start = 0;
    explicit NativeFrame(Session& s) : session(s) { currentFrame = this; }
    ~NativeFrame() {
        currentFrame = previous;
        if (started) {
            const auto ms = ChannelAClean::TicksMs() - start;
            ++session.frames;
            session.drawMs += ms;
            session.maxMs = (std::max)(session.maxMs, ms);
        }
    }
};

Session*& Head(Kind kind) { return kind == Kind::Binary ? binarySession : gradientSession; }

struct Scope {
    Session session;
    Scope(Kind kind, uintptr_t work = 0) : session{kind} {
        session.previous = Head(kind);
        session.work = work;
        if (work) session.owner = work + (kind == Kind::Binary ? 0x70 : 0x58);
        Head(kind) = &session;
    }
    ~Scope() {
        Head(session.kind) = session.previous;
        CspPlus::CspPlusHost::Logf("DelayColorPreview",
            "CSP+ %s %s layer scheduling: events=%llu scheduled=%llu coalesced=%llu frames=%llu canceled=%llu draw_ms=%llu max_draw_ms=%llu",
            ChannelAClean::HostDisplayName().c_str(),
            session.kind == Kind::Binary ? "binarization" : "gradient",
            session.events, session.scheduled, session.coalesced,
            session.frames, session.canceled, session.drawMs, session.maxMs);
    }
};

struct ParamScope {
    Session* previous = parameterSession;
    explicit ParamScope(Session* session) { parameterSession = session; }
    ~ParamScope() { parameterSession = previous; }
};

Session* FindWork(Kind kind, uintptr_t work) {
    for (auto* s = Head(kind); s; s = s->previous) if (s->work == work) return s;
    return nullptr;
}

Session* FindTimer(uintptr_t owner, uint32_t id) {
    for (auto kind : {Kind::Binary, Kind::Gradient})
        for (auto* s = Head(kind); s; s = s->previous) if (s->owner == owner && s->hasId && s->id == id) return s;
    return nullptr;
}

struct NativeDuration {
    alignas(16) uintptr_t data[2]{};
    explicit NativeDuration(uint64_t milliseconds) {
        durationCtor(reinterpret_cast<uintptr_t>(data));
        durationSet(reinterpret_cast<uintptr_t>(data), static_cast<int64_t>(milliseconds));
    }
    ~NativeDuration() { durationDtor(reinterpret_cast<uintptr_t>(data)); }
};

bool ConsumeInline(uintptr_t callback, uintptr_t expected) {
    if (callback % alignof(uintptr_t) || !ChannelAClean::SafeRange(callback, sizeof(uintptr_t), true)) return false;
    const auto previous = InterlockedCompareExchangePointer(
        reinterpret_cast<PVOID volatile*>(callback), nullptr, reinterpret_cast<PVOID>(expected));
    return !previous || reinterpret_cast<uintptr_t>(previous) == expected;
}

void Register(uintptr_t owner, uint32_t id, uintptr_t duration, uintptr_t callback) {
    auto* s = parameterSession;
    if (!enabled || !Supported() || !s || !s->work || s->owner != owner ||
        (s->hasId && s->id != id) || (s->kind == Kind::Binary && id != 0x5eb7)) {
        registerTimer(owner, id, duration, callback);
        return;
    }
    uintptr_t tag = 0, fn = 0, context = 0;
    const auto expected = s->kind == Kind::Binary ? binaryThunk : gradientThunk;
    const bool csp = IsCspHost();
    const bool inlineOwned = ChannelAClean::SafeRead(callback, tag) &&
        (csp ? tag == cspDelegateTables[s->kind == Kind::Binary ? 0 : 1] : (tag & 1) != 0) &&
        ChannelAClean::SafeReadField(callback, 8, fn) && fn == expected &&
        ChannelAClean::SafeReadField(callback, csp ? 24 : 16, context) && context == s->work;
    if (!inlineOwned) {
        s->pending = false;
        registerTimer(owner, id, duration, callback);
        return;
    }
    ++s->generation;
    if (s->pending) {
        if (ConsumeInline(callback, tag)) { ++s->coalesced; return; }
        s->pending = false;
        registerTimer(owner, id, duration, callback);
        return;
    }
    const auto now = ChannelAClean::TicksMs();
    const auto elapsed = s->hasFrame ? now - s->lastStart : frameInterval;
    const auto delay = elapsed >= frameInterval ? 1 : frameInterval - elapsed;
    NativeDuration value(delay);
    s->id = id;
    s->hasId = true;
    registerTimer(owner, id, reinterpret_cast<uintptr_t>(value.data), callback);
    s->pending = true;
    ++s->scheduled;
}

void Cancel(uintptr_t owner, uint32_t id) {
    if (auto* s = FindTimer(owner, id)) {
        s->pending = false;
        ++s->canceled;
        if (currentFrame && (&currentFrame->session == s) && !currentFrame->started) {
            currentFrame->started = true;
            currentFrame->start = ChannelAClean::TicksMs();
            s->hasFrame = true;
            s->lastStart = currentFrame->start;
        }
    }
    cancelTimer(owner, id);
}

int64_t Frame(Kind kind, EventFn original, uintptr_t work, uintptr_t event) {
    auto* s = FindWork(kind, work);
    uint32_t eventType = 0;
    if (!s || !ChannelAClean::SafeReadField(event, 8, eventType) || !isTimer(eventType)) return original(work, event);
    if (!enabled || !Supported()) return original(work, event);
    const auto generation = s->generation;
    NativeFrame frame(*s);
    const auto result = original(work, event);
    if (kind == Kind::Gradient && frame.started && s->pending && s->generation != generation &&
        ChannelAClean::SafeRange(work + 0x50, sizeof(LONG), true)) {
        InterlockedExchange(reinterpret_cast<LONG volatile*>(work + 0x50), 1);
    }
    return result;
}

int64_t BinaryFrame(uintptr_t work, uintptr_t event) { return Frame(Kind::Binary, binaryFrame, work, event); }
int64_t GradientFrame(uintptr_t work, uintptr_t event) { return Frame(Kind::Gradient, gradientFrame, work, event); }

void BinarizationParam(uintptr_t work, uintptr_t event) {
    auto* s = FindWork(Kind::Binary, work);
    if (!s) s = binarySession;
    uint32_t layerMode = 0;
    if (!enabled || !Supported() || !s || !ChannelAClean::SafeReadField(work, 0x98, layerMode) || layerMode != 1 ||
        (s->work && s->work != work)) {
        binaryParam(work, event);
        return;
    }
    s->work = work;
    s->owner = work + 0x70;
    ++s->events;
    ParamScope scope(s);
    binaryParam(work, event);
    uint32_t preview = 0;
    if (ChannelAClean::SafeReadField(work, 0x64, preview) && preview == 0 && s->pending) {
        Cancel(s->owner, s->id);
    }
}

int64_t GradientParam(uintptr_t controller, uintptr_t event) {
    uintptr_t work = 0;
    if (!enabled || !Supported() || !ChannelAClean::SafeReadField(controller, 0xd8, work)) {
        return gradientParam(controller, event);
    }
    auto* s = FindWork(Kind::Gradient, work);
    if (!s) return gradientParam(controller, event);
    ++s->events;
    ParamScope scope(s);
    return gradientParam(controller, event);
}

int64_t BinaryModal(uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d) {
    if (!enabled || !Supported()) return binaryModal(a, b, c, d);
    Scope scope(Kind::Binary);
    return binaryModal(a, b, c, d);
}

int64_t GradientModal(uint32_t mode, uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t sharedPreview, uint32_t previewOption) {
    uintptr_t work = 0, renderer = 0, delegate = 0;
    const bool layer = mode == 1 && previewOption == 0 && ChannelAClean::SafeRead(sharedPreview, work) && work &&
        ChannelAClean::SafeReadField(work, 8, renderer) && !renderer &&
        ChannelAClean::SafeReadField(work, 0x18, delegate) && delegate;
    if (!enabled || !Supported() || !layer) return gradientModal(mode, a, b, c, sharedPreview, previewOption);
    Scope scope(Kind::Gradient, work);
    return gradientModal(mode, a, b, c, sharedPreview, previewOption);
}
} // namespace

namespace DelayColorPreview {
void Init() {
    available = false;
    if (!Supported()) return;
    const auto base = CspPlus::CspPlusHooks::GetBaseAddr();
    if (!base) return;
    if (IsCspHost()) {
        if (!CspPreflight(base)) return;
        cspDelegateTables[0] = base + ResolveRva(0x4439440);
        cspDelegateTables[1] = base + ResolveRva(0x445df70);
    }
    const uint32_t required[] = {
        0x410984, 0x9ca1c0, 0x20ec290, 0x20ec3d0, 0x20ec2b0, 0x1a24b40,
        0x4111c0, 0x9c5e20, 0x410ff0, 0x9c9fc0, 0x411c50, 0x1a23820, 0x1a23960
    };
    for (const uint32_t canonical : required) {
        if (ResolveRva(canonical) == 0) return;
    }
    binaryThunk = base + ResolveRva(0x410984);
    gradientThunk = base + ResolveRva(0x9ca1c0);
    durationCtor = reinterpret_cast<DurationCtor>(base + ResolveRva(0x20ec290));
    durationSet = reinterpret_cast<DurationSet>(base + ResolveRva(0x20ec3d0));
    durationDtor = reinterpret_cast<DurationDtor>(base + ResolveRva(0x20ec2b0));
    isTimer = reinterpret_cast<IsTimerFn>(base + ResolveRva(0x1a24b40));
    if (!CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(base + ResolveRva(0x4111c0)), reinterpret_cast<void*>(BinaryModal), reinterpret_cast<void**>(&binaryModal)) ||
        !CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(base + ResolveRva(0x9c5e20)), reinterpret_cast<void*>(GradientModal), reinterpret_cast<void**>(&gradientModal)) ||
        !CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(base + ResolveRva(0x410ff0)), reinterpret_cast<void*>(BinarizationParam), reinterpret_cast<void**>(&binaryParam)) ||
        !CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(base + ResolveRva(0x9c9fc0)), reinterpret_cast<void*>(GradientParam), reinterpret_cast<void**>(&gradientParam)) ||
        !CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(base + ResolveRva(0x411c50)), reinterpret_cast<void*>(BinaryFrame), reinterpret_cast<void**>(&binaryFrame)) ||
        !CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(base + ResolveRva(0x9ca1c0)), reinterpret_cast<void*>(GradientFrame), reinterpret_cast<void**>(&gradientFrame)) ||
        !CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(base + ResolveRva(0x1a23820)), reinterpret_cast<void*>(Register), reinterpret_cast<void**>(&registerTimer)) ||
        !CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(base + ResolveRva(0x1a23960)), reinterpret_cast<void*>(Cancel), reinterpret_cast<void**>(&cancelTimer))) {
        return;
    }
    available = true;
}

bool Available() { return available; }
void Enable() { if (available && Supported()) enabled = true; }
void Disable() { enabled = false; }
bool IsEnabled() { return enabled; }
} // namespace DelayColorPreview
