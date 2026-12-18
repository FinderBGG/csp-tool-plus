#include "ExtraColorPreview.h"
#include "ChannelAProfileRuntime.h"
#include "LayerCanvasPreview.h"
#include <array>
#include <cstring>

namespace {
enum class Feature : size_t { Brightness, Posterize, Levels, Count };
using Param = int64_t(*)(uintptr_t, uintptr_t);
using Modal3 = int64_t(*)(uintptr_t, uintptr_t, uintptr_t);
using Modal4 = int64_t(*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t);
using Resolve = uint32_t(*)(uintptr_t);

Modal4 brightnessModal = nullptr, levelsModal = nullptr;
Modal3 posterizeModal = nullptr;
Param originals[3]{};
Resolve resolve = nullptr;
uintptr_t changeRegistries[3]{}, timerRegistry = 0;
bool available = false, enabled = false, faulted = false;

constexpr size_t FrameInterval = 16;
constexpr size_t valueOffsets[3]{8, 8, 0}, valueSizes[3]{8, 4, 0x140}, delegateOffsets[3]{0x10, 0x10, 0x140};
constexpr const char* names[3]{"brightness_contrast", "posterization", "levels"};

bool SupportedHost() noexcept {
    return ChannelAClean::ProfileCache::Instance().HasVerifiedCore() &&
           (ChannelAClean::IsCsp() || ChannelAClean::IsUdm());
}

uintptr_t ResolveRva(uint32_t canonical) noexcept {
    return static_cast<uintptr_t>(ChannelAClean::ResolveCanonicalRva(canonical));
}

struct Patch {
    uint32_t source;
    size_t size;
    std::array<unsigned char, 6> after;
    void* address = nullptr;
};

Patch patches[]{
    {0x43eee4, 6, {0xba, 1, 0, 0, 0, 0x90}},
    {0x43ef86, 6, {0xba, 1, 0, 0, 0, 0x90}},
    {0xb3d048, 6, {0xba, 1, 0, 0, 0, 0x90}},
    // Replace only the layer's last-input 200ms branch. The hook below owns
    // last-render throttling, while the native timer still owns its callback.
    {0xdb5db9, 2, {0x90, 0x90}},
    // CSP's address table does not own this timer; UDM's table already does.
    // Own/restore it on CSP only, and merely validate the static UDM patch.
    {0xdb5cf1, 6, {0xba, 1, 0, 0, 0, 0x90}}
};

bool LookupBefore(const Patch& p, std::array<unsigned char, 6>& out) noexcept {
    return ChannelAClean::ProfileCache::Instance().LookupPatchOriginal(p.source, out);
}

bool Owns(const Patch& p) noexcept { return p.source != 0xdb5cf1 || !ChannelAClean::IsUdm(); }

bool Matches(const Patch& p, const std::array<unsigned char, 6>& expected) {
    std::array<unsigned char, 6> bytes{};
    return ChannelAClean::SafeRead(reinterpret_cast<uintptr_t>(p.address), bytes.data(), p.size) &&
           !std::memcmp(bytes.data(), expected.data(), p.size);
}

bool SetPatches(bool next) {
    if (faulted) return false;
    for (const auto& patch : patches) {
        std::array<unsigned char, 6> expected = patch.after;
        if (!(enabled || !Owns(patch))) {
            if (!LookupBefore(patch, expected)) {
                faulted = true;
                return false;
            }
        }
        if (!Matches(patch, expected)) {
            faulted = true;
            CspPlus::CspPlusHost::Logf("ExtraColorPreview",
                "%s extra color preview changed code; restart required",
                ChannelAClean::HostDisplayName().c_str());
            return false;
        }
    }
    if (next == enabled) return true;
    size_t attempted = 0;
    for (auto& patch : patches) {
        ++attempted;
        if (!Owns(patch)) continue;
        std::array<unsigned char, 6> wanted = patch.after;
        if (!next && !LookupBefore(patch, wanted)) {
            faulted = true;
            return false;
        }
        if (CspPlus::CspPlusHooks::CodePatch(patch.address, wanted.data(), patch.size) && Matches(patch, wanted)) {
            continue;
        }
        bool restored = true;
        while (attempted) {
            auto& undo = patches[--attempted];
            if (!Owns(undo)) continue;
            std::array<unsigned char, 6> prior = undo.after;
            std::array<unsigned char, 6> replacement = undo.after;
            if (!enabled && !LookupBefore(undo, prior)) { restored = false; continue; }
            if (!next && !LookupBefore(undo, replacement)) { restored = false; continue; }
            if (Matches(undo, prior)) continue;
            if (!Matches(undo, replacement)) { restored = false; continue; }
            const bool wrote = CspPlus::CspPlusHooks::CodePatch(undo.address, prior.data(), undo.size);
            restored = wrote && Matches(undo, prior) && restored;
        }
        faulted = !restored;
        CspPlus::CspPlusHost::Logf("ExtraColorPreview",
            "%s extra color preview switch failed; restored=%d%s",
            ChannelAClean::HostDisplayName().c_str(), restored ? 1 : 0, faulted ? "; restart required" : "");
        return false;
    }
    enabled = next;
    return true;
}

struct Session {
    uint32_t changeType = 0, timerType = 0;
    uint64_t events = 0, changes = 0, frames = 0, forced = 0, coalesced = 0, unreadable = 0,
             lastStart = 0, drawMs = 0, maxMs = 0;
    bool hasFrame = false, rendering = false;
};
thread_local Session* sessions[3]{};

struct Scope {
    size_t index;
    Session data;
    Session* previous;
    explicit Scope(Feature feature) : index(static_cast<size_t>(feature)), previous(sessions[index]) {
        data.changeType = resolve(changeRegistries[index]);
        data.timerType = resolve(timerRegistry);
        sessions[index] = &data;
    }
    ~Scope() {
        sessions[index] = previous;
        CspPlus::CspPlusHost::Logf("ExtraColorPreview",
            "CSP+ %s %s layer session: events=%llu changes=%llu draw_calls=%llu forced=%llu coalesced=%llu unreadable=%llu draw_ms=%llu max_draw_ms=%llu",
            ChannelAClean::HostDisplayName().c_str(), names[index], data.events, data.changes,
            data.frames, data.forced, data.coalesced, data.unreadable, data.drawMs, data.maxMs);
    }
};

struct Frame {
    Session& session;
    uint64_t start = ChannelAClean::TicksMs();
    explicit Frame(Session& s) : session(s) {
        session.hasFrame = true;
        session.lastStart = start;
        session.rendering = true;
    }
    ~Frame() {
        const auto elapsed = ChannelAClean::TicksMs() - start;
        ++session.frames;
        session.drawMs += elapsed;
        if (elapsed > session.maxMs) session.maxMs = elapsed;
        session.rendering = false;
    }
};

struct TimerEvent { uintptr_t unused = 0; uint32_t type = 0; };
static_assert(offsetof(TimerEvent, type) == 8);

bool Due(const Session& session) {
    return !session.rendering && (!session.hasFrame || ChannelAClean::TicksMs() - session.lastStart >= FrameInterval);
}

bool ReadValues(uintptr_t work, size_t index, void* output) {
    return work && valueOffsets[index] <= UINTPTR_MAX - work &&
           ChannelAClean::SafeRead(work + valueOffsets[index], output, valueSizes[index]);
}

int64_t Dispatch(Feature feature, uintptr_t work, uintptr_t event) {
    const auto index = static_cast<size_t>(feature);
    auto original = originals[index];
    auto* active = sessions[index];
    if (!enabled || !SupportedHost() || !active) return original(work, event);
    auto& session = *active;
    ++session.events;
    uint32_t type = 0;
    if (!ChannelAClean::SafeReadField(event, 8, type)) {
        ++session.unreadable;
        return original(work, event);
    }
    if (type == session.timerType) {
        if (!Due(session)) { ++session.coalesced; return 1; }
        Frame frame(session);
        LayerCanvasPreview::ParameterScope canvas(feature == Feature::Levels);
        return original(work, event);
    }
    if (type != session.changeType) return original(work, event);
    ++session.changes;
    std::array<unsigned char, 0x140> before{}, after{};
    const bool hadBefore = ReadValues(work, index, before.data());
    const auto result = original(work, event);
    uintptr_t delegate = 0;
    if (!hadBefore || !ReadValues(work, index, after.data()) ||
        !ChannelAClean::SafeReadField(work, delegateOffsets[index], delegate)) {
        ++session.unreadable;
        return result;
    }
    if (!delegate || !std::memcmp(before.data(), after.data(), valueSizes[index])) return result;
    if (!Due(session)) { ++session.coalesced; return result; }
    TimerEvent tick{0, session.timerType};
    ++session.forced;
    Frame frame(session);
    LayerCanvasPreview::ParameterScope canvas(feature == Feature::Levels);
    original(work, reinterpret_cast<uintptr_t>(&tick));
    return result;
}

int64_t BrightnessParam(uintptr_t w, uintptr_t e) { return Dispatch(Feature::Brightness, w, e); }
int64_t PosterizeParam(uintptr_t w, uintptr_t e) { return Dispatch(Feature::Posterize, w, e); }
int64_t LevelsParam(uintptr_t w, uintptr_t e) { return Dispatch(Feature::Levels, w, e); }

int64_t BrightnessModal(uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d) {
    LayerCanvasPreview::ModalScope canvas(LayerCanvasPreview::Feature::None);
    if (!enabled || !SupportedHost()) return brightnessModal(a, b, c, d);
    Scope scope(Feature::Brightness);
    return brightnessModal(a, b, c, d);
}

int64_t PosterizeModal(uintptr_t a, uintptr_t b, uintptr_t c) {
    LayerCanvasPreview::ModalScope canvas(LayerCanvasPreview::Feature::None);
    if (!enabled || !SupportedHost()) return posterizeModal(a, b, c);
    Scope scope(Feature::Posterize);
    return posterizeModal(a, b, c);
}

int64_t LevelsModal(uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d) {
    LayerCanvasPreview::ModalScope canvas(enabled && SupportedHost() ? LayerCanvasPreview::Feature::Levels : LayerCanvasPreview::Feature::None);
    if (!enabled || !SupportedHost()) return levelsModal(a, b, c, d);
    Scope scope(Feature::Levels);
    const auto result = levelsModal(a, b, c, d);
    canvas.Result(result);
    return result;
}
} // namespace

namespace ExtraColorPreview {
void Init() {
    available = false;
    enabled = false;
    faulted = false;
    if (!SupportedHost()) return;
    const auto base = CspPlus::CspPlusHooks::GetBaseAddr();
    if (!base) return;

    for (auto& patch : patches) {
        const uintptr_t rva = ResolveRva(patch.source);
        if (!rva) return;
        patch.address = reinterpret_cast<void*>(base + rva);
        std::array<unsigned char, 6> expected = patch.after;
        if (Owns(patch) && !LookupBefore(patch, expected)) return;
        if (!Matches(patch, expected)) return;
    }

    const uint32_t required[] = {
        0x19e66a0, 0x55d5bd0, 0x540ba48, 0x555e698,
        0x43e080, 0xdb52c0, 0xb3b490, 0x43ee70, 0xdb5c70, 0xb3ce80
    };
    for (const uint32_t canonical : required) {
        if (ResolveRva(canonical) == 0) return;
    }

    resolve = reinterpret_cast<Resolve>(base + ResolveRva(0x19e66a0));
    changeRegistries[0] = changeRegistries[1] = base + ResolveRva(0x55d5bd0);
    changeRegistries[2] = base + ResolveRva(0x540ba48);
    timerRegistry = base + ResolveRva(0x555e698);

    // 0xdb52c0 resolves to PosterizeModal (5.2.0=0xdcab20, 5.2.1=0xdcaaf0 via Profile v2 canonicalRvas).
    if (!CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(base + ResolveRva(0x43e080)), reinterpret_cast<void*>(BrightnessModal), reinterpret_cast<void**>(&brightnessModal)) ||
        !CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(base + ResolveRva(0xdb52c0)), reinterpret_cast<void*>(PosterizeModal), reinterpret_cast<void**>(&posterizeModal)) ||
        !CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(base + ResolveRva(0xb3b490)), reinterpret_cast<void*>(LevelsModal), reinterpret_cast<void**>(&levelsModal)) ||
        !CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(base + ResolveRva(0x43ee70)), reinterpret_cast<void*>(BrightnessParam), reinterpret_cast<void**>(&originals[0])) ||
        !CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(base + ResolveRva(0xdb5c70)), reinterpret_cast<void*>(PosterizeParam), reinterpret_cast<void**>(&originals[1])) ||
        !CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(base + ResolveRva(0xb3ce80)), reinterpret_cast<void*>(LevelsParam), reinterpret_cast<void**>(&originals[2]))) {
        return;
    }
    available = true;
}

bool Available() { return available; }
void Enable() { if (SupportedHost() && available) SetPatches(true); }
void Disable() { if (SupportedHost() && available) SetPatches(false); }
bool IsEnabled() { return enabled; }
} // namespace ExtraColorPreview
