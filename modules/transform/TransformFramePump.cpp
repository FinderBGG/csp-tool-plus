#include "TransformFramePump.h"
#include "ChannelAProfileRuntime.h"
#include "TransformHostProfile.h"
#include <array>
#include <cstring>

namespace TransformFramePump {
namespace {
using Unary = void(*)(uintptr_t);
using Binary = void(*)(uintptr_t, uintptr_t);
using TimerHandler = uintptr_t(*)(uintptr_t, uintptr_t);
using SetId = void(*)(uintptr_t, uint32_t);
using GetId = uint32_t(*)(uintptr_t);
using DurationCtor = void(*)(uintptr_t, int64_t);
using RegisterTimer = int32_t(*)(uintptr_t, uint32_t, uintptr_t);

Unary timerCtor = nullptr, timerDtor = nullptr, eventCtor = nullptr, eventDtor = nullptr,
      present = nullptr, durationDtor = nullptr;
Binary encode = nullptr, decode = nullptr;
TimerHandler timerHandler = nullptr;
SetId setId = nullptr, setKind = nullptr;
GetId getId = nullptr;
DurationCtor durationCtor = nullptr;
RegisterTimer registerTimer = nullptr;
bool available = false;
uintptr_t nativeBase = 0;
uint64_t intervalTicks = 0;
double millisecondsPerTick = 0;

struct ViewClock { uintptr_t identity = 0; uint64_t lastStarted = 0; bool hasStarted = false; };
struct Session {
    ViewClock views[8]{}; size_t viewCount = 0;
    uint64_t generation = 0;
    bool busy = false, pumping = false, blocked = false, cleanupFault = false;
};
thread_local Session session{};
thread_local Counters counters{};
thread_local NaturalTimerScope* naturalTimer = nullptr;

constexpr uintptr_t progressiveRegistry = 0x55c9b38;
constexpr uintptr_t timerKindRegistry = 0x555e698;

bool Preflight(uintptr_t base) {
    if (!base || !TransformHost::Supported()) return false;
    const uintptr_t required[] = {
        0x1a24920, 0x1a24980, 0x19e6e00, 0x19e6e30, 0x6d2ee0, 0x1a24cb0,
        0x19e66a0, 0x1a24ab0, 0x1a24b80, 0x2aaeb40, 0x19ca9b0, 0x20ec370,
        0x20ec2b0, 0x19c86d0, 0x46046e0, 0x4596e20, 0x1b5b230,
        progressiveRegistry, timerKindRegistry
    };
    for (const uintptr_t canonical : required) {
        if (TransformHost::Rva(canonical) == 0) return false;
    }
    uintptr_t target = 0;
    return ChannelAClean::SafeRead(base + TransformHost::Rva(0x46046e0) + 0x218, target) &&
           target == base + TransformHost::Rva(0x2aaeb40) &&
           ChannelAClean::SafeRead(base + TransformHost::Rva(0x4596e20) + 0x2b0, target) &&
           target == base + TransformHost::Rva(0x1b5b230);
}

bool TrackedView(uintptr_t view) {
    if (!view) return false;
    for (size_t i = 0; i < session.viewCount; ++i)
        if (session.views[i].identity == view && session.views[i].hasStarted) return true;
    return false;
}

bool ActiveNativeView(uintptr_t view) {
    uintptr_t table = 0; uint32_t active = 0;
    return ChannelAClean::SafeRead(view, table) &&
           table == nativeBase + TransformHost::Rva(0x46046e0) &&
           ChannelAClean::SafeReadField(view, 0x1a8, active) && active == 1;
}

enum class ViewState { Invalid, Empty, Ready };
ViewState CheckView(uintptr_t view) {
    uintptr_t table = 0, bounds[3]{}; uint32_t active = 0;
    if (!ChannelAClean::SafeRead(view, table) || table != nativeBase + TransformHost::Rva(0x46046e0) ||
        !ChannelAClean::SafeReadField(view, 0x1a8, active) || active != 1 ||
        !ChannelAClean::SafeReadField(view, 0x240, bounds) || bounds[1] < bounds[0] || bounds[2] < bounds[1] ||
        (bounds[1] - bounds[0]) % 16 || (bounds[1] - bounds[0]) / 16 > 1000000) {
        return ViewState::Invalid;
    }
    if (bounds[1] == bounds[0]) return ViewState::Empty;
    return bounds[0] ? ViewState::Ready : ViewState::Invalid;
}

struct BusyScope {
    bool previousBusy = session.busy, previousPumping = session.pumping;
    explicit BusyScope(bool pumping = false) { session.busy = true; session.pumping = pumping; }
    ~BusyScope() { session.busy = previousBusy; session.pumping = previousPumping; }
};

void SafeDestroy(Unary destroy, uintptr_t object) noexcept {
    try { destroy(object); }
    catch (...) {
        ++counters.errors; ++counters.cleanupFailures;
        session.cleanupFault = true;
    }
}

struct NativeEvent {
    alignas(8) std::array<unsigned char, 0x48> timer{};
    alignas(8) std::array<unsigned char, 0x30> event{};
    bool hasTimer = false, hasEvent = false;
    NativeEvent() = default;
    bool Build(uint32_t id, uint32_t kind) {
        timerCtor(reinterpret_cast<uintptr_t>(timer.data())); hasTimer = true;
        setId(reinterpret_cast<uintptr_t>(timer.data()), id);
        setKind(reinterpret_cast<uintptr_t>(timer.data()), kind);
        eventCtor(reinterpret_cast<uintptr_t>(event.data())); hasEvent = true;
        encode(reinterpret_cast<uintptr_t>(timer.data()), reinterpret_cast<uintptr_t>(event.data()));
        alignas(8) std::array<unsigned char, 0x48> decoded{};
        const auto value = reinterpret_cast<uintptr_t>(decoded.data());
        timerCtor(value);
        struct Cleanup { uintptr_t value; ~Cleanup() { SafeDestroy(timerDtor, value); } } cleanup{value};
        setId(value, id ^ UINT32_MAX);
        decode(value, reinterpret_cast<uintptr_t>(event.data()));
        uint32_t actualId = 0, actualKind = 0;
        std::memcpy(&actualId, decoded.data() + 8, 4);
        std::memcpy(&actualKind, decoded.data() + 0x40, 4);
        return actualId == id && actualKind == kind;
    }
    ~NativeEvent() {
        if (hasEvent) SafeDestroy(eventDtor, reinterpret_cast<uintptr_t>(event.data()));
        if (hasTimer) SafeDestroy(timerDtor, reinterpret_cast<uintptr_t>(timer.data()));
    }
};

struct Timing {
    double& total; double& maximum; uint64_t start = ChannelAClean::PerfCounter();
    ~Timing() {
        const auto now = ChannelAClean::PerfCounter();
        const double elapsed = (now >= start ? now - start : 0) * millisecondsPerTick;
        total += elapsed;
        if (elapsed > maximum) maximum = elapsed;
    }
};

void Rearm(uintptr_t view, uint32_t id) noexcept {
    if (CheckView(view) != ViewState::Ready) return;
    ++counters.rearmAttempts;
    try {
        alignas(8) uint64_t duration[2]{};
        const auto value = reinterpret_cast<uintptr_t>(duration);
        durationCtor(value, 10);
        struct Cleanup { uintptr_t value; ~Cleanup() { SafeDestroy(durationDtor, value); } } cleanup{value};
        if (!registerTimer(view, id, value)) ++counters.rearmFailures;
    } catch (...) { ++counters.rearmFailures; }
}
} // namespace

bool Available() { return available; }
bool IsDispatching() { return session.busy; }
bool IsPumping() { return session.pumping; }
Counters Snapshot() { return counters; }

void ObserveProgressiveStart(uintptr_t view) {
    if (!available || !TransformHost::Supported()) return;
    for (size_t i = 0; i < session.viewCount; ++i)
        if (session.views[i].hasStarted && session.views[i].identity == view)
            session.views[i].lastStarted = ChannelAClean::PerfCounter();
}

NaturalTimerScope::NaturalTimerScope(uintptr_t value, bool enabled)
    : previous(naturalTimer), view(value), generation(session.generation) {
    naturalTimer = this;
    eligible = available && TransformHost::Supported() && enabled && !session.busy &&
        !session.blocked && !session.cleanupFault && TrackedView(view);
}

NaturalTimerScope::~NaturalTimerScope() { naturalTimer = previous; }

void ObserveProgressiveComplete(uintptr_t view) {
    auto* scope = naturalTimer;
    if (scope && scope->eligible && !scope->finished && scope->view == view &&
        scope->generation == session.generation && !session.busy) {
        scope->progressiveCompleted = true;
    }
}

void NaturalTimerScope::Finish() noexcept {
    if (finished) return;
    finished = true;
    if (naturalTimer != this || !eligible || !progressiveCompleted || generation != session.generation ||
        !available || !TransformHost::Supported() || session.busy || session.blocked || session.cleanupFault ||
        !TrackedView(view) || !ActiveNativeView(view)) {
        return;
    }
    BusyScope busy;
    Timing timing{counters.naturalPresentMs, counters.maxNaturalPresentMs};
    ++counters.naturalPresentCalls;
    try { present(view); }
    catch (...) {
        ++counters.naturalPresentErrors; ++counters.errors;
        if (generation == session.generation) session.blocked = true;
    }
}

void Reset() {
    ++session.generation; session.viewCount = 0; session.blocked = false;
}

void AfterRequest(uintptr_t view) {
    if (!available || !TransformHost::Supported()) return;
    ++counters.requests;
    if (session.busy) { ++counters.reentrantSkipped; return; }
    if (session.blocked || session.cleanupFault) { ++counters.blockedSkipped; return; }
    const auto now = ChannelAClean::PerfCounter();
    ViewClock* clock = nullptr;
    for (size_t i = 0; i < session.viewCount; ++i)
        if (session.views[i].identity == view) { clock = &session.views[i]; break; }
    if (clock && clock->hasStarted && now >= clock->lastStarted && now - clock->lastStarted < intervalTicks) {
        ++counters.rateSkipped; return;
    }
    if (!clock && session.viewCount == 8) { ++counters.viewOverflow; return; }
    const auto state = CheckView(view);
    if (state == ViewState::Invalid) { ++counters.invalidView; return; }
    if (state == ViewState::Empty) { ++counters.emptyQueue; return; }
    if (!clock) { clock = &session.views[session.viewCount++]; *clock = ViewClock{view, 0, false}; }
    BusyScope busy(true);
    Timing span{counters.pumpSpanMs, counters.maxPumpSpanMs};
    const auto generation = session.generation;
    clock->lastStarted = now; clock->hasStarted = true;
    bool handlerEntered = false, handlerCompleted = false;
    uint32_t id = 0;
    try {
        id = getId(nativeBase + TransformHost::Rva(progressiveRegistry));
        const auto kind = getId(nativeBase + TransformHost::Rva(timerKindRegistry));
        NativeEvent event;
        if (!event.Build(id, kind) || session.cleanupFault) {
            ++counters.errors; if (session.generation == generation) session.blocked = true; return;
        }
        if (session.generation != generation) return;
        ++counters.pumps; handlerEntered = true;
        {
            Timing timing{counters.nativeFrameMs, counters.maxNativeFrameMs};
            timerHandler(view, reinterpret_cast<uintptr_t>(event.event.data()));
        }
        handlerCompleted = true;
        if (session.generation == generation) {
            Timing timing{counters.nativePresentMs, counters.maxNativePresentMs};
            present(view);
        }
    } catch (...) {
        ++counters.errors;
        if (session.generation == generation) session.blocked = true;
        if (session.generation == generation && handlerEntered && !handlerCompleted) Rearm(view, id);
    }
}

void Init() {
    available = false;
    if (!TransformHost::Supported()) return;
    nativeBase = CspPlus::CspPlusHooks::GetBaseAddr();
    const auto frequency = ChannelAClean::PerfFrequency();
    if (!frequency || !Preflight(nativeBase)) {
        CspPlus::CspPlusHost::Logf("TransformFramePump", "CSP+ %s native frame pump preflight failed; unavailable",
            ChannelAClean::HostDisplayName().c_str());
        return;
    }
    intervalTicks = frequency / 125 + (frequency % 125 != 0); // At least 8 ms.
    millisecondsPerTick = 1000.0 / static_cast<double>(frequency);
    timerCtor = reinterpret_cast<Unary>(nativeBase + TransformHost::Rva(0x1a24920));
    timerDtor = reinterpret_cast<Unary>(nativeBase + TransformHost::Rva(0x1a24980));
    eventCtor = reinterpret_cast<Unary>(nativeBase + TransformHost::Rva(0x19e6e00));
    eventDtor = reinterpret_cast<Unary>(nativeBase + TransformHost::Rva(0x19e6e30));
    setId = reinterpret_cast<SetId>(nativeBase + TransformHost::Rva(0x6d2ee0));
    setKind = reinterpret_cast<SetId>(nativeBase + TransformHost::Rva(0x1a24cb0));
    getId = reinterpret_cast<GetId>(nativeBase + TransformHost::Rva(0x19e66a0));
    encode = reinterpret_cast<Binary>(nativeBase + TransformHost::Rva(0x1a24ab0));
    decode = reinterpret_cast<Binary>(nativeBase + TransformHost::Rva(0x1a24b80));
    timerHandler = reinterpret_cast<TimerHandler>(nativeBase + TransformHost::Rva(0x2aaeb40));
    present = reinterpret_cast<Unary>(nativeBase + TransformHost::Rva(0x19ca9b0));
    durationCtor = reinterpret_cast<DurationCtor>(nativeBase + TransformHost::Rva(0x20ec370));
    durationDtor = reinterpret_cast<Unary>(nativeBase + TransformHost::Rva(0x20ec2b0));
    registerTimer = reinterpret_cast<RegisterTimer>(nativeBase + TransformHost::Rva(0x19c86d0));
    Reset();
    available = true;
    CspPlus::CspPlusHost::Logf("TransformFramePump",
        "CSP+ %s native transform frame pump ready; minimum interval=8ms, native quality/budget/tail retained",
        ChannelAClean::HostDisplayName().c_str());
}
} // namespace TransformFramePump
