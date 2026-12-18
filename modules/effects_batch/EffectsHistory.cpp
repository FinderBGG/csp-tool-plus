#include "EffectsHistory.h"
#include "ChannelAProfileRuntime.h"

#include <algorithm>
#include <array>
#include <climits>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace CspPlusEffects {
namespace {

struct Shared {
    uintptr_t ptr = 0;
    uintptr_t ref = 0;
};
static_assert(sizeof(Shared) == sizeof(LayerRef));

#ifdef CSP_EFFECTS_HISTORY_TEST
uintptr_t TestNativeAddress(uintptr_t);
uintptr_t Address(uint32_t rva) noexcept { return TestNativeAddress(rva); }
#else
uintptr_t Address(uint32_t rva) noexcept {
    const uint32_t resolved = ChannelAClean::ResolveCanonicalRva(rva);
    const uintptr_t base = CspPlus::CspPlusHooks::GetBaseAddr();
    return (resolved && base) ? (base + resolved) : 0;
}
#endif

template <class F>
F Native(uint32_t rva) noexcept {
    return reinterpret_cast<F>(Address(rva));
}

// UDM 4.0.5 has an 8-slot PWDoCommand vtable; CSP 5.x has 16 slots.
size_t MethodCount() noexcept { return ChannelAClean::IsUdm() ? 8 : 16; }
size_t RedoSlot() noexcept { return ChannelAClean::IsUdm() ? 3 : 2; }
size_t UndoSlot() noexcept { return ChannelAClean::IsUdm() ? 4 : 3; }
size_t MergeSlot() noexcept { return ChannelAClean::IsUdm() ? 6 : 5; }
size_t SnapshotPixelsOffset() noexcept { return ChannelAClean::IsUdm() ? 0x58 : 0x60; }
size_t SnapshotPointOffset() noexcept { return ChannelAClean::IsUdm() ? 0x78 : 0x80; }

void Release(Shared value) {
    if (value.ref) Native<void(*)(Shared*)>(0x183050)(&value);
}

Shared Copy(Shared value) {
    if (value.ref) {
        if (!ChannelAClean::SafeRange(value.ref + 8, 4, true)) {
            throw std::runtime_error("invalid native reference");
        }
        auto* p = reinterpret_cast<volatile LONG*>(value.ref + 8);
        LONG n = InterlockedCompareExchange(p, 0, 0);
        for (;;) {
            if (n <= 0 || n == LONG_MAX) throw std::runtime_error("expired native reference");
            const LONG prior = InterlockedCompareExchange(p, n + 1, n);
            if (prior == n) break;
            n = prior;
        }
    }
    return value;
}

struct Owner {
    Shared value{};
    Owner() = default;
    explicit Owner(Shared p) : value(p) {}
    Owner(const Owner&) = delete;
    Owner& operator=(const Owner&) = delete;
    Owner(Owner&& other) noexcept : value(other.Take()) {}
    Owner& operator=(Owner&& other) noexcept {
        if (this != &other) {
            Release(value);
            value = other.Take();
        }
        return *this;
    }
    ~Owner() { Release(value); }
    Shared Take() noexcept { auto p = value; value = {}; return p; }
};

struct Flags {
    Owner layer;
    std::array<uint8_t, 4> bits{};
    uint16_t opacity = 0;
    Shared parent{};
    int index = -1;
};

constexpr size_t kFlagOffsets[4] = {0x170, 0x174, 0x178, 0x1bc};
constexpr uint8_t kFlagMasks[4] = {3, 1, 1, 0x10};
using Snapshot = std::vector<Flags>;

Snapshot CaptureFlags(LayerRef root) {
    struct Item { LayerRef layer; Shared parent; int index; };
    Snapshot result;
    std::vector<Item> pending{{root, {}, -1}};
    std::unordered_set<uintptr_t> seen;
    while (!pending.empty()) {
        const auto entry = pending.back();
        pending.pop_back();
        const auto item = entry.layer;
        if (!LayerOps::IsValidHandle(item) || !seen.insert(item.ptr).second || seen.size() > 20000) {
            throw std::runtime_error("invalid history layer tree");
        }
        Flags flag;
        flag.layer = Owner(Copy({item.ptr, item.refCtrl}));
        flag.parent = entry.parent;
        flag.index = entry.index;
        for (size_t i = 0; i < 4; ++i) {
            if (!ChannelAClean::SafeRead(item.ptr + kFlagOffsets[i], flag.bits[i])) {
                throw std::runtime_error("cannot capture layer flags");
            }
        }
        if (!ChannelAClean::SafeRead(item.ptr + 0x1a0, flag.opacity)) {
            throw std::runtime_error("cannot capture layer opacity");
        }
        flag.opacity &= 0x01ffu;
        result.push_back(std::move(flag));
        if (LayerOps::IsFolder(item)) {
            const int n = LayerOps::ChildCount(item);
            for (int i = 0; i < n; ++i) {
                pending.push_back({LayerOps::ChildBottomUp(item, i), {item.ptr, item.refCtrl}, n - 1 - i});
            }
        }
    }
    return result;
}

bool RestoreFlags(const Snapshot& snapshot) noexcept {
    bool ok = true;
    for (const auto& item : snapshot) {
        for (size_t i = 0; i < 4; ++i) {
            uint8_t value = 0;
            if (!ChannelAClean::SafeRead(item.layer.value.ptr + kFlagOffsets[i], value)) { ok = false; continue; }
            value = static_cast<uint8_t>((value & ~kFlagMasks[i]) | (item.bits[i] & kFlagMasks[i]));
            if (!ChannelAClean::SafeWrite(item.layer.value.ptr + kFlagOffsets[i], &value, 1)) ok = false;
        }
        uint16_t opacity = 0;
        if (!ChannelAClean::SafeRead(item.layer.value.ptr + 0x1a0, opacity)) { ok = false; continue; }
        opacity = static_cast<uint16_t>((opacity & 0xfe00u) | item.opacity);
        if (!ChannelAClean::SafeWrite(item.layer.value.ptr + 0x1a0, &opacity, sizeof(opacity))) ok = false;
    }
    return ok;
}

Snapshot CopyFlags(const Snapshot& source) {
    Snapshot result;
    result.reserve(source.size());
    for (const auto& item : source) {
        Flags copy;
        copy.layer = Owner(Copy(item.layer.value));
        copy.bits = item.bits;
        copy.opacity = item.opacity;
        result.push_back(std::move(copy));
    }
    return result;
}

struct Compound {
    uintptr_t rtti = 0;
    uintptr_t methods[16]{};
    Snapshot before, after;
    std::string description;
};

Compound* Data(void* command) noexcept {
    auto* vt = *reinterpret_cast<uintptr_t**>(command);
    return reinterpret_cast<Compound*>(vt - 1);
}

void* Destroy(void* command, unsigned flags) {
    auto* sidecar = Data(command);
    void* result = Native<void*(*)(void*, unsigned)>(0x1bc70e0)(command, flags);
    delete sidecar;
    return result;
}

void Redo(void* command, Shared* context) {
    auto* sidecar = Data(command);
    Native<void(*)(void*, Shared*)>(0x1bc87a0)(command, context);
    if (!RestoreFlags(sidecar->after)) {
        CspPlus::CspPlusHost::Log("EffectsHistory", "Apply Effects history: redo flag restore failed");
    }
    CspPlus::CspPlusHost::Logf("EffectsHistory", "Apply Effects history: redo completed: %s", sidecar->description.c_str());
}

void Undo(void* command, Shared* context) {
    auto* sidecar = Data(command);
    Native<void(*)(void*, Shared*)>(0x1bc92f0)(command, context);
    if (!RestoreFlags(sidecar->before)) {
        CspPlus::CspPlusHost::Log("EffectsHistory", "Apply Effects history: undo flag restore failed");
    }
    CspPlus::CspPlusHost::Logf("EffectsHistory", "Apply Effects history: undo completed: %s", sidecar->description.c_str());
}

int NeverMerge(void*, Shared* context, Shared* incoming) {
    Release(*context);
    Release(*incoming);
    return 0;
}

enum class UndoState { Pending, Done, Unknown };
struct Record {
    Owner command, context;
    uintptr_t model = 0;
    UndoState undo = UndoState::Pending;
};
enum class Phase { Idle, Capturing, Recoverable, Indeterminate, Publishing, Committed, RolledBack };
struct Member { Shared layer, parent; int index = -1; };

struct Capture {
    LayerRef root;
    std::vector<Record> records;
    Snapshot before;
    Record emergency;
    std::unordered_map<uintptr_t, Member> members;
    size_t stepCount = 0, lastStepEnd = 0;
    uintptr_t history = 0;
    Phase phase = Phase::Idle;
    uintptr_t publishingCommand = 0;
    bool publishAttempted = false, publishConfirmed = false;
    bool rollbackStarted = false;
};

thread_local Capture* gCurrent = nullptr;
thread_local bool gRecoveryBlocked = false;
using AddHistoryFn = int(*)(uintptr_t, Shared*, Shared*);
AddHistoryFn gOriginalAdd = nullptr;

int AddHook(uintptr_t model, Shared* history, Shared* command) {
    auto* capture = gCurrent;
    if (capture && capture->phase == Phase::Publishing && command->ptr == capture->publishingCommand) {
        capture->publishAttempted = true;
        const int result = gOriginalAdd(model, history, command);
        capture->publishConfirmed = (result != 0);
        return result;
    }
    if (capture && capture->phase == Phase::Recoverable) {
        capture->phase = Phase::Indeterminate;
        gRecoveryBlocked = true;
    }
    if (!capture || capture->phase != Phase::Capturing || !command->ptr || !history->ptr) {
        return gOriginalAdd(model, history, command);
    }
    if (LayerOps::DocumentRoot().ptr != capture->root.ptr ||
        (capture->history && capture->history != history->ptr)) {
        return gOriginalAdd(model, history, command);
    }
    Owner historyOwner(*history);
    auto& incoming = capture->emergency;
    incoming.command = Owner(*command);
    incoming.model = model;
    incoming.undo = UndoState::Pending;
    try {
        Native<Shared*(*)(uintptr_t, Shared*)>(0x1a3ac10)(model, &incoming.context.value);
        if (!incoming.context.value.ptr) {
            throw std::runtime_error("native command context unavailable; command retained for rollback");
        }
        if (capture->records.size() >= 262144) {
            throw std::runtime_error("native history budget exceeded");
        }
        if (capture->records.size() == capture->records.capacity()) {
            capture->records.reserve((std::min)(size_t(262144), (std::max)(size_t(1024), capture->records.capacity() * 2)));
        }
        capture->history = history->ptr;
        capture->records.push_back(std::move(incoming));
        incoming = Record{};
    } catch (...) {
        capture->phase = Phase::Recoverable;
        throw;
    }
    return 1;
}

struct PixelRect { int left = 0, top = 0, right = 0, bottom = 0; };
struct PixelPoint { int x = 0, y = 0; };

bool ValidRect(const PixelRect& r) noexcept {
    return r.left < r.right && r.top < r.bottom &&
           static_cast<int64_t>(r.right) - r.left <= 1000000 &&
           static_cast<int64_t>(r.bottom) - r.top <= 1000000;
}

bool SameRect(const PixelRect& a, const PixelRect& b) noexcept {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

bool SameLayer(LayerRef a, LayerRef b) noexcept { return a.SameAs(b); }
bool SameLayer(Shared a, LayerRef b) noexcept { return a.ptr == b.ptr && a.ref == b.refCtrl; }

LayerRef CheckedParent(Capture& c, const std::vector<int>& path) {
    if (path.size() > 64 || !SameLayer(LayerOps::DocumentRoot(), c.root)) return {};
    LayerRef parent = c.root;
    for (int index : path) {
        if (index < 0 || !LayerOps::IsFolder(parent)) return {};
        const LayerRef child = LayerOps::ChildTopDown(parent, index);
        auto found = c.members.find(child.ptr);
        if (found == c.members.end() || !SameLayer(found->second.layer, child) ||
            !SameLayer(found->second.parent, parent) || found->second.index != index) {
            return {};
        }
        parent = child;
    }
    return (LayerOps::IsValidHandle(parent) && LayerOps::IsFolder(parent)) ? parent : LayerRef{};
}

bool CheckedPair(Capture& c, LayerRef destination, LayerRef source,
                 const std::vector<int>& path, int index, LayerRef& parent) {
    if (index < 0 || index == INT_MAX || destination.ptr == source.ptr) return false;
    parent = CheckedParent(c, path);
    if (!parent.ptr) return false;
    auto found = c.members.find(destination.ptr);
    if (found == c.members.end() || !SameLayer(found->second.layer, destination) ||
        !SameLayer(found->second.parent, parent)) {
        return false;
    }
    return LayerOps::IsValidHandle(source) && source.refCtrl != 0 &&
           SameLayer(LayerOps::ChildTopDown(parent, index), source) &&
           SameLayer(LayerOps::ChildTopDown(parent, index + 1), destination);
}

Owner RasterSnapshot(Shared context, LayerRef layer, PixelRect rect) {
    Owner result, ctx(Copy(context)), object(Copy({layer.ptr, layer.refCtrl}));
    auto c = ctx.Take();
    auto l = object.Take();
    Native<Shared*(*)(Shared*, Shared*, Shared*, PixelRect*, int)>(0x2ec8a60)(&result.value, &c, &l, &rect, 0);
    uintptr_t vt = 0;
    Shared pixels{};
    if (!result.value.ptr || !ChannelAClean::SafeRead(result.value.ptr, vt) || vt != Address(0x4611d70) ||
        !ChannelAClean::SafeRead(result.value.ptr + SnapshotPixelsOffset(), pixels) || !pixels.ptr || !pixels.ref) {
        throw std::runtime_error("native raster snapshot unavailable");
    }
    return result;
}

void RecordBeforeMutation(Capture& c, Owner command, Shared context, uintptr_t model) {
    if (c.records.size() >= 262144) throw std::runtime_error("native history budget exceeded");
    Owner ctx(Copy(context));
    c.records.push_back({std::move(command), std::move(ctx), model});
}

struct RasterUpdate {
    alignas(16) unsigned char state[0x30]{};
    Owner udmContext, udmLayer;
    bool udmNotify = false;

    int NotifyUdm(int phase) {
        struct Method { uintptr_t entry; int adjust; int padding; } method{Address(0x29d1cd0), 0, 0};
        auto context = Copy(udmContext.value);
        return Native<int(*)(Shared*, Method*, int*, Shared*)>(0x31d5ac0)(
            &context, &method, &phase, &udmLayer.value);
    }

    RasterUpdate(Shared context, LayerRef layer) {
        if (ChannelAClean::IsUdm()) {
            udmContext = Owner(Copy(context));
            udmLayer = Owner(Copy({layer.ptr, layer.refCtrl}));
            Owner predicate(Copy(udmLayer.value));
            if (udmContext.value.ptr && udmLayer.value.ptr) {
                auto predicateLayer = predicate.Take();
                if (!Native<int(*)(Shared*)>(0x22cc5a0)(&predicateLayer)) return;
                if (!NotifyUdm(0)) throw std::runtime_error("native raster update context unavailable");
                udmNotify = true;
            }
            return;
        }
        Owner ctx(Copy(context)), object(Copy({layer.ptr, layer.refCtrl}));
        auto c = ctx.Take();
        auto l = object.Take();
        Native<void*(*)(void*, Shared*, Shared*)>(0x31d5c30)(state, &c, &l);
    }

    ~RasterUpdate() {
        if (ChannelAClean::IsUdm()) {
            try {
                if (udmNotify && !NotifyUdm(1)) {
                    CspPlus::CspPlusHost::Log("EffectsHistory", "Apply Effects raster update completion failed");
                }
            } catch (...) {
                CspPlus::CspPlusHost::Log("EffectsHistory", "Apply Effects raster update completion threw an exception");
            }
        } else {
            Native<void(*)(void*)>(0x31d5db0)(state);
        }
    }
};

struct WeakOwner {
    Shared value{};
    WeakOwner() = default;
    explicit WeakOwner(Shared p) : value(p) {}
    WeakOwner(const WeakOwner&) = delete;
    WeakOwner& operator=(const WeakOwner&) = delete;
    ~WeakOwner() {
        if (value.ref && InterlockedDecrement(reinterpret_cast<volatile LONG*>(value.ref + 0xc)) == 0) {
            uintptr_t vt = 0, delFn = 0;
            if (ChannelAClean::SafeRead(value.ref, vt) && ChannelAClean::SafeRead(vt + 16, delFn) && delFn) {
                reinterpret_cast<void(*)(uintptr_t)>(delFn)(value.ref);
            }
        }
    }
    Shared Take() noexcept { auto p = value; value = {}; return p; }
};

Owner MakeEntry(const Capture& c, size_t begin, size_t end,
                const Snapshot& before, const Snapshot& after, const std::wstring& label) {
    auto sidecar = std::make_unique<Compound>();
    sidecar->after = CopyFlags(after);
    sidecar->before = CopyFlags(before);
    char utf8[2048]{};
    WideCharToMultiByte(CP_UTF8, 0, label.c_str(), -1, utf8, sizeof(utf8), nullptr, nullptr);
    sidecar->description = utf8;
    const auto table = Address(0x459afc0);
    if (!table || !ChannelAClean::SafeRead(table - 8, &sidecar->rtti, (MethodCount() + 1) * sizeof(uintptr_t))) {
        return {};
    }
    sidecar->methods[0] = reinterpret_cast<uintptr_t>(&Destroy);
    sidecar->methods[RedoSlot()] = reinterpret_cast<uintptr_t>(&Redo);
    sidecar->methods[UndoSlot()] = reinterpret_cast<uintptr_t>(&Undo);
    sidecar->methods[MergeSlot()] = reinterpret_cast<uintptr_t>(&NeverMerge);
    Owner multi;
    Native<Shared*(*)(Shared*, int)>(0x1bc7200)(&multi.value, 1);
    if (!multi.value.ptr) return {};
    const auto id = Native<unsigned(*)(const char*, const char*, unsigned, int)>(0x1b40220)(
        "742DEA58-ED6B-4402-BC11-20DFC6D08040", "cspplusapplyeffects", 1, 1);
    if (!id) return {};
    *reinterpret_cast<unsigned*>(multi.value.ptr + 8) = id;
    auto* text = Native<wchar_t*(*)(uintptr_t, int)>(0x20e7050)(multi.value.ptr + 0x10, static_cast<int>(label.size()));
    if (!text) return {};
    std::copy_n(label.c_str(), label.size() + 1, text);
    for (size_t index = begin; index < end; ++index) {
        const auto& record = c.records[index];
        Owner cmdOwner(Copy(record.command.value));
        const auto weak = record.context.value;
        if (!weak.ref || weak.ref > UINTPTR_MAX - 0x10 || (weak.ref + 0xc) % alignof(LONG) != 0 ||
            !ChannelAClean::SafeRange(weak.ref + 0xc, sizeof(LONG), true)) {
            return {};
        }
        auto* weakCount = reinterpret_cast<volatile LONG*>(weak.ref + 0xc);
        LONG prior = InterlockedCompareExchange(weakCount, 0, 0);
        for (;;) {
            if (prior <= 0 || prior == LONG_MAX) return {};
            const LONG actual = InterlockedCompareExchange(weakCount, prior + 1, prior);
            if (actual == prior) break;
            prior = actual;
        }
        WeakOwner weakOwner(weak);
        Owner wrapped;
        auto weakArg = weakOwner.Take();
        auto cmdArg = cmdOwner.Take();
        Native<Shared*(*)(Shared*, Shared*, Shared*)>(0x1e02b30)(&wrapped.value, &weakArg, &cmdArg);
        if (!wrapped.value.ptr) return {};
        auto item = wrapped.Take();
        Native<void(*)(uintptr_t, Shared*)>(0x1bc7160)(multi.value.ptr, &item);
    }
    *reinterpret_cast<uintptr_t**>(multi.value.ptr) = sidecar->methods;
    sidecar.release();
    return multi;
}

} // namespace

struct EffectsHistory::State {
    Capture capture;
    State* next = nullptr;
    static thread_local State* retained;
};

thread_local EffectsHistory::State* EffectsHistory::State::retained = nullptr;

EffectsHistory::EffectsHistory() : state(std::make_unique<State>()) {}

EffectsHistory::~EffectsHistory() {
    if (Active() || (state->capture.phase == Phase::Recoverable && !state->capture.rollbackStarted)) {
        Rollback();
    }
    const auto phase = state->capture.phase;
    if (phase == Phase::Recoverable || phase == Phase::Indeterminate || phase == Phase::Publishing) {
        if (gCurrent == &state->capture) gCurrent = nullptr;
        gRecoveryBlocked = true;
        CspPlus::CspPlusHost::Logf("EffectsHistory",
            "Apply Effects recovery journal retained: state=%p phase=%d records=%zu emergency=%d; further batches blocked until restart",
            static_cast<void*>(state.get()), static_cast<int>(phase),
            state->capture.records.size(), state->capture.emergency.command.value.ptr != 0 ? 1 : 0);
        state->next = State::retained;
        State::retained = state.release();
    }
}

bool EffectsHistory::Init() noexcept {
    const uint32_t required[] = {
        0x183050, 0x1bc70e0, 0x1bc87a0, 0x1bc92f0, 0x1a3ac10, 0x459afc0, 0x1bc7a90,
        0x1bd0680, 0x2ec8a60, 0x4611d70, 0x229ba70, 0x2ec8c80, 0x2a3ed80, 0x4603938,
        0x2a02eb0, 0x1bca560, 0x1bc7200, 0x1b40220, 0x20e7050, 0x1e02b30, 0x1bc7160, 0x1bd1000
    };
    for (const uint32_t c : required) {
        if (Address(c) == 0) return false;
    }
    if (ChannelAClean::IsUdm()) {
        if (!Address(0x29d1cd0) || !Address(0x31d5ac0) || !Address(0x22cc5a0)) return false;
    } else {
        if (!Address(0x31d5c30) || !Address(0x31d5db0)) return false;
    }

    uintptr_t vt[16]{};
    if (!ChannelAClean::SafeRead(Address(0x459afc0), vt, MethodCount() * sizeof(uintptr_t)) ||
        vt[0] != Address(0x1bc70e0) || vt[RedoSlot()] != Address(0x1bc87a0) ||
        vt[UndoSlot()] != Address(0x1bc92f0) || vt[MergeSlot()] != Address(0x1bc7a90)) {
        return false;
    }
    return CspPlus::CspPlusHooks::Hook(reinterpret_cast<void*>(Address(0x1bd0680)),
                                       reinterpret_cast<void*>(&AddHook),
                                       reinterpret_cast<void**>(&gOriginalAdd));
}

bool EffectsHistory::Active() const noexcept {
    return state->capture.phase == Phase::Capturing;
}

bool EffectsHistory::ReplacePixels(LayerRef destination, LayerRef source,
                                   const std::vector<int>& path, int index) {
    auto& c = state->capture;
    LayerRef parent;
    if (c.phase != Phase::Capturing || gCurrent != &c || c.records.empty() ||
        !CheckedPair(c, destination, source, path, index, parent)) {
        return false;
    }
    uint32_t targetKind = 0, sourceKind = 0;
    if (!LayerOps::ReadKindFlags(destination, targetKind) ||
        !LayerOps::ReadKindFlags(source, sourceKind) ||
        (targetKind & ~2u) != 1u || (sourceKind & ~2u) != 1u) {
        CspPlus::CspPlusHost::Logf("EffectsHistory",
            "Apply Effects pixel replacement rejected: destination=%p kind=0x%08x source=%p kind=0x%08x",
            reinterpret_cast<void*>(destination.ptr), targetKind,
            reinterpret_cast<void*>(source.ptr), sourceKind);
        throw std::runtime_error("pixel replacement requires ordinary raster layers; transaction rolled back");
    }
    Shared a{}, b{};
    if (!ChannelAClean::SafeRead(destination.ptr + 0x88, a) ||
        !ChannelAClean::SafeRead(source.ptr + 0x88, b) || !a.ptr || !b.ptr) {
        return false;
    }
    PixelRect targetRect, sourceRect;
    Native<PixelRect*(*)(uintptr_t, PixelRect*)>(0x229ba70)(destination.ptr, &targetRect);
    Native<PixelRect*(*)(uintptr_t, PixelRect*)>(0x229ba70)(source.ptr, &sourceRect);
    if (!ValidRect(targetRect) || !SameRect(targetRect, sourceRect)) {
        CspPlus::CspPlusHost::Logf("EffectsHistory",
            "Apply Effects pixel replacement: incompatible bounds target=[%d,%d,%d,%d] source=[%d,%d,%d,%d]",
            targetRect.left, targetRect.top, targetRect.right, targetRect.bottom,
            sourceRect.left, sourceRect.top, sourceRect.right, sourceRect.bottom);
        throw std::runtime_error("pixel replacement requires matching raster bounds; transaction rolled back");
    }
    const auto model = c.records.back().model;
    Owner context(Copy(c.records.back().context.value));
    auto before = RasterSnapshot(context.value, destination, targetRect);
    auto rendered = RasterSnapshot(context.value, source, sourceRect);
    Shared bitmap{};
    PixelPoint offset{};
    if (!ChannelAClean::SafeRead(rendered.value.ptr + SnapshotPixelsOffset(), bitmap) ||
        !ChannelAClean::SafeRead(rendered.value.ptr + SnapshotPointOffset(), offset)) {
        return false;
    }
    if (static_cast<int64_t>(offset.x) + sourceRect.left != 0 ||
        static_cast<int64_t>(offset.y) + sourceRect.top != 0) {
        throw std::runtime_error("unexpected native raster offset; transaction rolled back");
    }
    RecordBeforeMutation(c, std::move(before), context.value, model);
    RasterUpdate update(context.value, destination);
    Owner dst(Copy({destination.ptr, destination.refCtrl})), src(Copy(bitmap));
    auto d = dst.Take();
    auto s = src.Take();
    Native<void(*)(Shared*, Shared*, PixelRect*, PixelPoint*, int)>(0x2ec8c80)(&d, &s, &targetRect, &offset, 0);
    CspPlus::CspPlusHost::Logf("EffectsHistory",
        "Apply Effects pixels replaced: destination=%p source=%p rect=[%d,%d,%d,%d]",
        reinterpret_cast<void*>(destination.ptr), reinterpret_cast<void*>(source.ptr),
        targetRect.left, targetRect.top, targetRect.right, targetRect.bottom);
    return true;
}

bool EffectsHistory::DeleteTemporary(LayerRef layer, LayerRef carrier,
                                     const std::vector<int>& path, int index) {
    auto& c = state->capture;
    LayerRef parent;
    if (c.phase != Phase::Capturing || gCurrent != &c || c.records.empty() ||
        LayerOps::IsFolder(layer) || !CheckedPair(c, carrier, layer, path, index, parent)) {
        return false;
    }
    if (c.members.count(layer.ptr)) return false;
    const int count = LayerOps::ChildCount(parent);
    const auto model = c.records.back().model;
    Owner context(Copy(c.records.back().context.value)), command;
    Owner ctx(Copy(context.value)), object(Copy({layer.ptr, layer.refCtrl}));
    auto cc = ctx.Take();
    auto ll = object.Take();
    Native<Shared*(*)(Shared*, Shared*, Shared*)>(0x2a3ed80)(&command.value, &cc, &ll);
    uintptr_t vt = 0;
    if (!command.value.ptr || !ChannelAClean::SafeRead(command.value.ptr, vt) || vt != Address(0x4603938)) {
        return false;
    }
    Owner argument(Copy({layer.ptr, layer.refCtrl}));
    RecordBeforeMutation(c, std::move(command), context.value, model);
    auto item = argument.Take();
    try {
        Native<void(*)(uintptr_t, Shared*, int)>(0x2a02eb0)(model, &item, 1);
    } catch (...) {
        c.phase = Phase::Indeterminate;
        gRecoveryBlocked = true;
        throw;
    }
    if (LayerOps::ChildCount(parent) == count && SameLayer(LayerOps::ChildTopDown(parent, index), layer)) {
        c.records.pop_back();
        throw std::runtime_error("temporary raster was not deleted");
    }
    if (LayerOps::ChildCount(parent) != count - 1 || !SameLayer(LayerOps::ChildTopDown(parent, index), carrier)) {
        c.phase = Phase::Indeterminate;
        gRecoveryBlocked = true;
        throw std::runtime_error("temporary deletion changed unexpected tree location; recovery journal retained");
    }
    CspPlus::CspPlusHost::Logf("EffectsHistory",
        "Apply Effects temporary result deleted: %p", reinterpret_cast<void*>(layer.ptr));
    return true;
}

bool EffectsHistory::Begin(LayerRef root) {
    auto& c = state->capture;
    if (gCurrent || gRecoveryBlocked || !gOriginalAdd || !LayerOps::IsValidHandle(root) ||
        c.phase == Phase::Recoverable || c.phase == Phase::Indeterminate || c.phase == Phase::Publishing) {
        return false;
    }
    try {
        c = Capture{};
        c.root = root;
        c.before = CaptureFlags(root);
        c.members.reserve(c.before.size());
        for (const auto& flag : c.before) {
            c.members.emplace(flag.layer.value.ptr, Member{flag.layer.value, flag.parent, flag.index});
        }
        c.records.reserve(1024);
        c.phase = Phase::Capturing;
        gCurrent = &c;
        CspPlus::CspPlusHost::Logf("EffectsHistory",
            "Apply Effects history: begin root=%p", reinterpret_cast<void*>(root.ptr));
        return true;
    } catch (const std::exception& e) {
        CspPlus::CspPlusHost::Logf("EffectsHistory", "Apply Effects history: begin failed: %s", e.what());
        return false;
    }
}

bool EffectsHistory::Rollback() {
    auto& c = state->capture;
    if (c.phase == Phase::Idle || c.phase == Phase::Committed || c.phase == Phase::RolledBack) return true;
    if (gCurrent == &c) gCurrent = nullptr;
    if (c.phase == Phase::Indeterminate || c.phase == Phase::Publishing) return false;
    c.phase = Phase::Recoverable;
    c.rollbackStarted = true;
    bool invoking = false;
    try {
        if (!SameLayer(LayerOps::DocumentRoot(), c.root)) {
            throw std::runtime_error("rollback document is not active");
        }
        auto undo = [&](Record& record) {
            if (!record.command.value.ptr || record.undo == UndoState::Done) return;
            if (record.undo == UndoState::Unknown) throw std::runtime_error("native undo outcome is unknown");
            if (!record.context.value.ptr) {
                Native<Shared*(*)(uintptr_t, Shared*)>(0x1a3ac10)(record.model, &record.context.value);
                if (!record.context.value.ptr) throw std::runtime_error("rollback context unavailable; journal retained");
            }
            auto ctx = Copy(record.context.value);
            invoking = true;
            record.undo = UndoState::Unknown;
            Native<void(*)(uintptr_t, Shared*)>(0x1bca560)(record.command.value.ptr, &ctx);
            record.undo = UndoState::Done;
            invoking = false;
        };
        undo(c.emergency);
        for (auto it = c.records.rbegin(); it != c.records.rend(); ++it) {
            undo(*it);
        }
        if (!RestoreFlags(c.before)) {
            throw std::runtime_error("rollback flag restore incomplete; snapshot retained");
        }
    } catch (...) {
        if (invoking) c.phase = Phase::Indeterminate;
        gRecoveryBlocked = true;
        CspPlus::CspPlusHost::Logf("EffectsHistory",
            "Apply Effects history: rollback incomplete, phase=%d records=%zu emergency=%d; recovery journal retained",
            static_cast<int>(c.phase), c.records.size(), c.emergency.command.value.ptr != 0 ? 1 : 0);
        return false;
    }
    CspPlus::CspPlusHost::Logf("EffectsHistory",
        "Apply Effects history: rollback %zu commands, success=1", c.records.size());
    c = Capture{};
    c.phase = Phase::RolledBack;
    if (!State::retained) gRecoveryBlocked = false;
    return true;
}

bool EffectsHistory::Checkpoint(const std::wstring& description) {
    auto& c = state->capture;
    if (c.phase != Phase::Capturing || gCurrent != &c || !SameLayer(LayerOps::DocumentRoot(), c.root)) {
        return false;
    }
    if (++c.stepCount > 4096) {
        if (c.stepCount == 4097) {
            CspPlus::CspPlusHost::Log("EffectsHistory", "Apply Effects detailed log truncated at 4096 steps");
        }
        return true;
    }
    char utf8[2048]{};
    WideCharToMultiByte(CP_UTF8, 0, description.c_str(), -1, utf8, sizeof(utf8), nullptr, nullptr);
    CspPlus::CspPlusHost::Logf("EffectsHistory",
        "Apply Effects debug step %zu: %s; native commands [%zu,%zu)",
        c.stepCount, utf8, c.lastStepEnd, c.records.size());
    c.lastStepEnd = c.records.size();
    return true;
}

bool EffectsHistory::Commit() {
    auto& c = state->capture;
    if (c.phase != Phase::Capturing || gCurrent != &c || !SameLayer(LayerOps::DocumentRoot(), c.root)) {
        return false;
    }
    if (c.records.empty() || c.emergency.command.value.ptr) return false;
    auto after = CaptureFlags(c.root);
    auto owner = MakeEntry(c, 0, c.records.size(), c.before, after, L"\x5e94\x7528\x540e\x671f\x7ec4");
    if (!owner.value.ptr) return false;
    auto entry = Copy(owner.value);
    c.publishingCommand = entry.ptr;
    c.publishAttempted = false;
    c.publishConfirmed = false;
    c.phase = Phase::Publishing;
    try {
        Native<void(*)(uintptr_t, Shared*)>(0x1bd1000)(c.records.front().model, &entry);
    } catch (...) {
        gCurrent = nullptr;
        c.phase = c.publishAttempted ? Phase::Indeterminate : Phase::Recoverable;
        if (c.publishAttempted) gRecoveryBlocked = true;
        throw;
    }
    gCurrent = nullptr;
    if (!c.publishConfirmed) {
        c.phase = Phase::Indeterminate;
        gRecoveryBlocked = true;
        return false;
    }
    CspPlus::CspPlusHost::Logf("EffectsHistory",
        "Apply Effects history: committed %zu native commands as 1 entry; detailed_steps=%zu",
        c.records.size(), c.stepCount);
    c = Capture{};
    c.phase = Phase::Committed;
    return true;
}

} // namespace CspPlusEffects
