#include "TimeLapseExport.h"
#include "TimelapseInput.h"
#include "BoundedFileLog.h"
#include "ChannelAProfileRuntime.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace CspPlusTimeLapse {
namespace {

std::atomic<bool> gAvailable{false};
std::atomic<bool> gEnabled{false};

bool IsEnglishUi() noexcept {
    return PRIMARYLANGID(CspPlus::CspPlusHost::GetHostLanguage()) != LANG_CHINESE;
}

template <class T>
T ResolveNative(uint32_t canonical510Rva) noexcept {
    const uint32_t rva = ChannelAClean::ResolveCanonicalRva(canonical510Rva);
    const uintptr_t base = CspPlus::CspPlusHooks::GetBaseAddr();
    return (rva && base) ? reinterpret_cast<T>(base + rva) : nullptr;
}

unsigned TranslateDialogId(unsigned baseId) noexcept {
    const int32_t delta = ChannelAClean::ProfileCache::Instance().TimelapseDialogIdDelta();
    return static_cast<unsigned>(static_cast<int64_t>(baseId) + static_cast<int64_t>(delta));
}

int NativeDurationPresetCount() noexcept {
    return (ChannelAClean::IsUdm() || ChannelAClean::IsCsp50x()) ? 3 : 6;
}

template <class T>
T& FieldAt(void* base, size_t offset) noexcept {
    return *reinterpret_cast<T*>(static_cast<unsigned char*>(base) + offset);
}

struct SharedHandle {
    void* object = nullptr;
    void* control = nullptr;
};

SharedHandle RetainHandle(SharedHandle handle) noexcept {
    if (handle.control) {
        InterlockedIncrement(&FieldAt<LONG>(handle.control, 8));
    }
    return handle;
}

void ReleaseHandle(SharedHandle& handle) noexcept {
    void* ctrl = handle.control;
    handle = {};
    if (ctrl && InterlockedDecrement(&FieldAt<LONG>(ctrl, 8)) == 0) {
        reinterpret_cast<void(*)(void*)>(FieldAt<void**>(ctrl, 0)[1])(ctrl);
        if (InterlockedDecrement(&FieldAt<LONG>(ctrl, 12)) == 0) {
            reinterpret_cast<void(*)(void*)>(FieldAt<void**>(ctrl, 0)[2])(ctrl);
        }
    }
}

struct ScopedHandle {
    SharedHandle handle{};
    ScopedHandle() = default;
    ScopedHandle(const ScopedHandle&) = delete;
    ScopedHandle& operator=(const ScopedHandle&) = delete;
    ~ScopedHandle() { ReleaseHandle(handle); }
};

struct NativeWideString {
    alignas(16) unsigned char storage[128]{};
    NativeWideString() { ResolveNative<void*(*)(void*)>(0x20e6180)(storage); }
    ~NativeWideString() { ResolveNative<void(*)(void*, unsigned)>(0x20e6260)(storage, 0); }
    NativeWideString(const NativeWideString&) = delete;
    NativeWideString& operator=(const NativeWideString&) = delete;

    void Set(const std::wstring& value) {
        auto* buf = ResolveNative<wchar_t*(*)(void*, int)>(0x20e7050)(storage, static_cast<int>(value.size()));
        if (!buf) throw std::runtime_error("native string resize failed");
        if (!value.empty()) std::memcpy(buf, value.data(), value.size() * sizeof(wchar_t));
    }

    static std::wstring Read(const void* value) {
        const auto* bytes = static_cast<const unsigned char*>(value);
        const int len = *reinterpret_cast<const int*>(bytes + 0x18);
        if (len < 0 || len > 64) return L"!invalid!";
        const auto* ptr = *reinterpret_cast<wchar_t* const*>(bytes + 8);
        return std::wstring(ptr ? ptr : reinterpret_cast<const wchar_t*>(bytes + 0x20), static_cast<size_t>(len));
    }

    std::wstring Get() const { return Read(storage); }
};

struct NativeRect {
    int left = 0, top = 0, right = 0, bottom = 0;
};

struct DialogState {
    void* dialog = nullptr;
    ScopedHandle preset[3];
    ScopedHandle edit[2];
    ScopedHandle units[2];
    ScopedHandle dimensions;
    ScopedHandle accept;
    ScopedHandle share;
    InputField fields[2]{{true}, {false}};
    std::wstring observed[2];
    std::wstring dimensionsText;
    int fullIndex = 0;
    int customIndex[2]{};
    int originalIndex[2]{};
    std::vector<unsigned> sizes{1280, 1080, 720, 480, 640, 1440, 1920, 2560, 3840, 4096};
    uint64_t fullMilliseconds = 0;
    unsigned width = 0, height = 0, originalPixels = 0;
    bool syncingSelection = false;
    bool busy = false;
    bool ready = false;
    bool acceptEnabled = false;
    bool shareEnabled = false;
    bool valid = true;
    unsigned resetMask = 0;
};

thread_local std::vector<std::shared_ptr<DialogState>> gDialogStates;

struct ScopedFlag {
    bool& flag;
    bool prev;
    explicit ScopedFlag(bool& target) noexcept : flag(target), prev(target) { flag = true; }
    ~ScopedFlag() { flag = prev; }
};

SharedHandle* (*gOrigCreate)(void*, SharedHandle*) = nullptr;
void (*gOrigRead)(void*) = nullptr;
void (*gOrigDestroy)(void*) = nullptr;
int (*gOrigDuration)(void*, void*) = nullptr;
int (*gOrigSize)(void*, void*) = nullptr;
int (*gOrigEditEvent)(void*, void*) = nullptr;
int (*gOrigCanExport)(void*) = nullptr;
int (*gOrigUdmValidateExport)(void*) = nullptr;

void EmitLog(const char* eventName, const DialogState* st = nullptr) noexcept {
    char line[512]{};
    int written = 0;
    if (st) {
        const double maxSecs = static_cast<double>((std::min)(
            kMaxDurationMilliseconds,
            FullMilliseconds(FieldAt<uint64_t>(st->dialog, 0x1f0)))) / 1000.0;
        const double curSecs = st->fields[0].all
            ? static_cast<double>(st->fullMilliseconds) / 1000.0
            : static_cast<double>(st->fields[0].value) + static_cast<double>(st->fields[0].fraction) / 1000.0;
        written = _snprintf_s(
            line, sizeof(line), _TRUNCATE,
            "{\"event\":\"%s\",\"dialog\":\"%p\",\"all\":%s,\"seconds\":%.3f,\"pixels\":%llu,"
            "\"width\":%u,\"height\":%u,\"original_pixels\":%u,\"max_seconds\":%.3f,"
            "\"max_pixels\":%u,\"valid\":%s}\r\n",
            eventName, st->dialog, st->fields[0].all ? "true" : "false",
            curSecs, static_cast<unsigned long long>(st->fields[1].value),
            st->width, st->height, st->originalPixels, maxSecs, kMaxPixels,
            (st->fields[0].valid && st->fields[1].valid) ? "true" : "false");
    } else {
        written = _snprintf_s(line, sizeof(line), _TRUNCATE, "{\"event\":\"%s\"}\r\n", eventName);
    }
    const bool urgent = std::strstr(eventName, "failed") || std::strstr(eventName, "exception") ||
                        std::strstr(eventName, "mismatch") || std::strstr(eventName, "unrecognized") ||
                        std::strstr(eventName, "unavailable") || std::strstr(eventName, "too-small");
    if (written > 0) BoundedLog::Enqueue(line, urgent);
}

std::shared_ptr<DialogState> FindState(void* dialog) {
    for (auto& s : gDialogStates) {
        if (s->dialog == dialog) return s;
    }
    return nullptr;
}

void LookupChild(void* root, unsigned id, ScopedHandle& out) {
    ResolveNative<SharedHandle*(*)(void*, SharedHandle*, unsigned)>(0x19ca870)(root, &out.handle, id);
}

int QueryDropdownIndex(const SharedHandle& view) {
    auto copy = RetainHandle(view);
    return ResolveNative<int(*)(SharedHandle*)>(0x1a6bbe0)(&copy);
}

void ApplyDropdownIndex(DialogState& s, int field, int index) {
    if (QueryDropdownIndex(s.preset[field].handle) == index) return;
    ScopedFlag guard(s.syncingSelection);
    auto copy = RetainHandle(s.preset[field].handle);
    ResolveNative<void(*)(SharedHandle*, int)>(0x1a6f6c0)(&copy, index);
}

std::vector<std::wstring> ReadDropdownLabels(const SharedHandle& view) {
    ScopedHandle model;
    auto copy = RetainHandle(view);
    ResolveNative<SharedHandle*(*)(SharedHandle*, SharedHandle*)>(0x1a6bda0)(&model.handle, &copy);
    if (!model.handle.object) throw std::runtime_error("missing native popup model");
    const uintptr_t begin = FieldAt<uintptr_t>(model.handle.object, 0);
    const uintptr_t end = FieldAt<uintptr_t>(model.handle.object, 8);
    if (end < begin || (end - begin) % 0x100 != 0 || (end - begin) / 0x100 > 32) {
        throw std::runtime_error("invalid native popup model");
    }
    std::vector<std::wstring> labels;
    for (uintptr_t cur = begin; cur < end; cur += 0x100) {
        void* textPtr = FieldAt<void*>(reinterpret_cast<void*>(cur), 8);
        if (!textPtr) throw std::runtime_error("missing native popup text");
        auto text = NativeWideString::Read(textPtr);
        if (text.empty() || text == L"!invalid!") throw std::runtime_error("invalid native popup text");
        labels.push_back(std::move(text));
    }
    return labels;
}

void WriteDropdownLabels(const SharedHandle& view, const std::vector<std::wstring>& labels) {
    std::vector<std::unique_ptr<NativeWideString>> backing;
    std::vector<SharedHandle> items;
    backing.reserve(labels.size());
    items.reserve(labels.size());
    for (const auto& label : labels) {
        auto str = std::make_unique<NativeWideString>();
        str->Set(label);
        items.push_back({str->storage, nullptr});
        backing.push_back(std::move(str));
    }
    struct NativeVec { SharedHandle* begin; SharedHandle* end; SharedHandle* cap; };
    NativeVec vec{items.data(), items.data() + items.size(), items.data() + items.size()};
    auto copy = RetainHandle(view);
    ResolveNative<void(*)(SharedHandle*, NativeVec*)>(0x1a6fa40)(&copy, &vec);
}

uint64_t ComputeFieldLimit(const DialogState& s, int index) noexcept {
    if (index == 0) {
        return (std::min)(kMaxDurationMilliseconds,
                          FullMilliseconds(FieldAt<uint64_t>(s.dialog, 0x1f0)));
    }
    return kMaxPixels;
}

void WriteEditText(DialogState& s, int index) {
    ScopedFlag guard(s.busy);
    if (index == 0 && s.fields[0].all) {
        s.fullMilliseconds = FullMilliseconds(FieldAt<uint64_t>(s.dialog, 0x1f0));
        s.observed[0] = FormatMillisecondsText(s.fullMilliseconds);
    } else {
        s.observed[index] = s.fields[index].Text(IsEnglishUi());
    }
    NativeWideString str;
    str.Set(s.observed[index]);
    auto copy = RetainHandle(s.edit[index].handle);
    ResolveNative<void(*)(SharedHandle*, void*)>(0x1a500b0)(&copy, str.storage);
}

bool PollEditText(DialogState& s, int index) {
    ScopedFlag guard(s.busy);
    NativeWideString str;
    auto copy = RetainHandle(s.edit[index].handle);
    if (!ResolveNative<int(*)(SharedHandle*, void*)>(0x1a4d590)(&copy, str.storage)) return false;
    const auto text = str.Get();
    if (text == s.observed[index]) return false;
    s.observed[index] = text;
    s.fields[index].EditClamped(text, ComputeFieldLimit(s, index));
    ApplyDropdownIndex(s, index,
                       (index == 0 && s.fields[0].all && s.fields[0].valid) ? s.fullIndex : s.customIndex[index]);
    if (s.fields[index].clamped || s.fields[index].precisionLimited) {
        WriteEditText(s, index);
        EmitLog(s.fields[index].clamped ? (index == 0 ? "duration-clamped" : "size-clamped")
                                        : "duration-precision-limited", &s);
    }
    return true;
}

void SetControlEnabled(void* view, bool on) {
    if (view) {
        reinterpret_cast<void(*)(void*, int)>(FieldAt<void**>(view, 0)[0x68 / 8])(view, on ? 1 : 0);
    }
}

void RefreshValidity(DialogState& s) {
    const bool valid = s.fields[0].valid && s.fields[1].valid;
    if (valid == s.valid) return;
    s.valid = valid;
    SetControlEnabled(s.accept.handle.object, valid && s.acceptEnabled);
    SetControlEnabled(s.share.handle.object, valid && s.shareEnabled);
    EmitLog(valid ? "input-valid" : "input-invalid-export-disabled", &s);
}

void SyncFieldFromPreset(DialogState& s, int index) {
    const int selected = QueryDropdownIndex(s.preset[index].handle);
    if (selected == s.customIndex[index]) {
        s.fields[index].EditClamped(s.observed[index], ComputeFieldLimit(s, index));
        if (s.fields[index].clamped || s.fields[index].precisionLimited) WriteEditText(s, index);
        return;
    }
    if (selected == s.originalIndex[index]) {
        if (index == 0) {
            s.fields[0].Preset(0, true);
        } else {
            s.fields[1].Preset((std::min)(s.originalPixels, kMaxPixels));
            if (s.originalPixels > kMaxPixels) EmitLog("original-size-limited", &s);
        }
        WriteEditText(s, index);
        return;
    }
    if (index == 0) {
        if (selected < 0 || selected > s.fullIndex) { s.fields[0].valid = false; return; }
        const bool isFull = (selected == s.fullIndex);
        s.fields[0].Preset(isFull ? 0ULL : static_cast<uint64_t>(ResolveNative<const double*>(0x4490100)[selected]), isFull);
    } else {
        if (selected < 0 || selected >= static_cast<int>(s.sizes.size())) { s.fields[1].valid = false; return; }
        s.fields[1].Preset(s.sizes[static_cast<size_t>(selected)]);
    }
    WriteEditText(s, index);
}

void RefreshDerivedDimensions(DialogState& s) {
    ScopedFlag guard(s.busy);
    if (s.fields[0].all && s.fields[0].valid &&
        (s.observed[0] == L"全部" || s.observed[0] == L"All" || s.fullMilliseconds != FullMilliseconds(FieldAt<uint64_t>(s.dialog, 0x1f0)))) {
        WriteEditText(s, 0);
    }
    std::wstring label = L"\x2014";
    s.width = 0;
    s.height = 0;
    if (s.valid) {
        struct RatioPair { int64_t width; int64_t height; } ratio{};
        auto doc = RetainHandle(FieldAt<SharedHandle>(s.dialog, 0x18));
        ResolveNative<RatioPair*(*)(RatioPair*, SharedHandle*, void*)>(0x10cbee0)(
            &ratio, &doc, static_cast<unsigned char*>(s.dialog) + 0xa8);
        if (ratio.width > 0 && ratio.height > 0) {
            const unsigned px = static_cast<unsigned>(s.fields[1].value);
            const uint64_t packed = ResolveNative<uint64_t(*)(unsigned, unsigned, const RatioPair*, int, int)>(0x368c240)(
                px, px, &ratio, 1, 1);
            s.width = EncodedDimension(static_cast<unsigned>(packed));
            s.height = EncodedDimension(static_cast<unsigned>(packed >> 32));
            label = std::to_wstring(s.width) + L" \x00D7 " + std::to_wstring(s.height) + L" px";
        }
    }
    if (label != s.dimensionsText) {
        s.dimensionsText = label;
        NativeWideString str;
        str.Set(label);
        ResolveNative<void(*)(void*, void*)>(0x1a1a940)(s.dimensions.handle.object, str.storage);
    }
}

void CommitParametersToDialog(DialogState& s) {
    if (s.fields[0].all) {
        if (FieldAt<unsigned char>(s.dialog, 0x88)) {
            ResolveNative<void(*)(void*)>(0x20ec2b0)(static_cast<unsigned char*>(s.dialog) + 0x90);
            FieldAt<unsigned char>(s.dialog, 0x88) = 0;
        }
    } else {
        if (!FieldAt<unsigned char>(s.dialog, 0x88)) {
            ResolveNative<void*(*)(void*, double)>(0x20ec3b0)(
                static_cast<unsigned char*>(s.dialog) + 0x90,
                static_cast<double>(s.fields[0].Nanoseconds()) / 1e9);
            FieldAt<unsigned char>(s.dialog, 0x88) = 1;
        } else {
            FieldAt<uint64_t>(s.dialog, 0x98) = s.fields[0].Nanoseconds();
        }
    }
    FieldAt<unsigned>(s.dialog, 0xa0) = static_cast<unsigned>(s.fields[1].value);
    const int aspect = QueryDropdownIndex(s.preset[2].handle);
    if (aspect == 6) {
        FieldAt<unsigned char>(s.dialog, 0xa8) = 0;
    } else if (aspect >= 0 && aspect < 6) {
        int64_t w = 16, h = 10;
        if (aspect > 0) {
            const int* ratios = ResolveNative<const int*>(0x4490140);
            w = ratios[(aspect - 1) * 2];
            h = ratios[(aspect - 1) * 2 + 1];
        }
        ResolveNative<void*(*)(void*, int64_t, int64_t)>(0x20e4eb0)(
            static_cast<unsigned char*>(s.dialog) + 0xb0, w, h);
        FieldAt<unsigned char>(s.dialog, 0xa8) = 1;
    }
}

void HookRead(void* self) {
    gOrigRead(self);
    auto s = FindState(self);
    if (!s || !s->ready) return;
    const bool shouldPoll = !s->busy;
    ScopedFlag guard(s->busy);
    for (int i = 0; i < 2; ++i) {
        if (s->resetMask & (1u << i)) SyncFieldFromPreset(*s, i);
        else if (shouldPoll) PollEditText(*s, i);
    }
    s->resetMask = 0;
    RefreshValidity(*s);
    CommitParametersToDialog(*s);
    RefreshDerivedDimensions(*s);
}

int HandleDropdown(void* self, void* event, int index) {
    auto s = FindState(self);
    if (s && s->syncingSelection) return 1;
    if (s && s->ready) {
        ScopedHandle sender;
        if (event) ResolveNative<SharedHandle*(*)(SharedHandle*, void*)>(0x19cde20)(&sender.handle, event);
        if (sender.handle.object != s->preset[index].handle.object) {
            const int res = (index == 0) ? gOrigDuration(self, event) : gOrigSize(self, event);
            EmitLog("native-options-refresh-preserved", s.get());
            return res;
        }
        ScopedFlag guard(s->busy);
        PollEditText(*s, 1 - index);
        s->resetMask |= (1u << index);
        const int res = (index == 0) ? gOrigDuration(self, event) : gOrigSize(self, event);
        EmitLog(index == 0 ? "duration-preset" : "size-preset", s.get());
        return res;
    }
    return (index == 0) ? gOrigDuration(self, event) : gOrigSize(self, event);
}

int HookDuration(void* self, void* event) { return HandleDropdown(self, event, 0); }
int HookSize(void* self, void* event) { return HandleDropdown(self, event, 1); }

int HookCanExport(void* self) {
    auto s = FindState(self);
    if (s && s->ready) {
        HookRead(self);
        if (!s->valid) { EmitLog("export-blocked-invalid-input", s.get()); return 0; }
        EmitLog("export-parameters-validated", s.get());
    }
    return gOrigCanExport(self);
}

int HookUdmValidateExport(void* self) {
    auto s = FindState(self);
    if (s && s->ready) {
        HookRead(self);
        if (!s->valid) { EmitLog("export-blocked-invalid-input", s.get()); return 2; }
        EmitLog("export-parameters-validated", s.get());
    }
    return gOrigUdmValidateExport(self);
}

int HookEditEvent(void* view, void* event) {
    const int res = gOrigEditEvent(view, event);
    std::shared_ptr<DialogState> target;
    int fieldIndex = -1;
    for (auto& item : gDialogStates) {
        if (!item->ready || item->busy) continue;
        for (int i = 0; i < 2; ++i) {
            if (item->edit[i].handle.object == view) {
                target = item;
                fieldIndex = i;
                break;
            }
        }
        if (target) break;
    }
    if (target) {
        auto& s = *target;
        ScopedFlag guard(s.busy);
        if (PollEditText(s, fieldIndex)) {
            RefreshValidity(s);
            if (s.fields[fieldIndex].valid) {
                if (fieldIndex == 0) gOrigDuration(s.dialog, event);
                else gOrigSize(s.dialog, event);
            } else {
                RefreshDerivedDimensions(s);
            }
            EmitLog(fieldIndex == 0 ? "duration-edit" : "size-edit", &s);
        }
    }
    return res;
}

void EraseState(void* self) noexcept {
    auto it = std::find_if(gDialogStates.begin(), gDialogStates.end(),
                           [&](const auto& s) { return s->dialog == self; });
    if (it != gDialogStates.end()) {
        (*it)->ready = false;
        gDialogStates.erase(it);
    }
}

SharedHandle* HookCreate(void* self, SharedHandle* out) {
    auto* result = gOrigCreate(self, out);
    if (!IsEnabled() || !out || !out->object) return result;

    ScopedHandle group, drop[3], label[3];
    NativeRect rectangles[3]{}, labelRects[3]{};
    int alignments[3]{}, selections[3]{};
    std::vector<std::wstring> oldItems[3];
    std::shared_ptr<DialogState> active;
    bool layoutChanged = false;
    unsigned menusChanged = 0;
    unsigned attachedMask = 0;
    bool committed = false;

    struct RollbackGuard {
        void* self;
        std::shared_ptr<DialogState>& active;
        bool& committed;
        ~RollbackGuard() {
            if (active && !committed) {
                active->ready = false;
                EraseState(self);
            }
        }
    } guard{self, active, committed};

    try {
        auto s = std::make_shared<DialogState>();
        s->dialog = self;
        void* root = FieldAt<void*>(self, 0x38);
        LookupChild(root, TranslateDialogId(0x1090007u), group);
        for (int i = 0; i < 3; ++i) {
            LookupChild(root, TranslateDialogId(0x109000bu + static_cast<unsigned>(i) * 3u), drop[i]);
            LookupChild(root, TranslateDialogId(0x1090009u + static_cast<unsigned>(i) * 3u), label[i]);
        }
        LookupChild(root, TranslateDialogId(0x109001au), s->accept);
        LookupChild(root, TranslateDialogId(0x109001du), s->share);
        if (!group.handle.object || !s->accept.handle.object) {
            EmitLog("native-layout-unrecognized");
            return result;
        }
        for (int i = 0; i < 3; ++i) {
            if (!drop[i].handle.object || !label[i].handle.object ||
                FieldAt<void*>(drop[i].handle.object, 0x28) != group.handle.object ||
                FieldAt<void*>(label[i].handle.object, 0x28) != group.handle.object) {
                EmitLog("native-parent-unrecognized");
                return result;
            }
            ResolveNative<void*(*)(void*, NativeRect*)>(0x19cbd40)(drop[i].handle.object, &rectangles[i]);
            ResolveNative<void*(*)(void*, NativeRect*)>(0x19cbd40)(label[i].handle.object, &labelRects[i]);
            alignments[i] = FieldAt<int>(label[i].handle.object, 0x2a0);
            if (rectangles[i].right - rectangles[i].left < 100 || rectangles[i].bottom <= rectangles[i].top) {
                EmitLog("native-layout-too-small");
                return result;
            }
        }
        const int width = rectangles[0].right - rectangles[0].left;
        const int gap = (std::max)(4, width / 25);
        const int left = labelRects[0].left;
        const int dropdownLeft = left + width * 2 / 5 + gap;
        const int editLeft = dropdownLeft + width + gap;
        const int rightEnd = editLeft + width * 3 / 5;
        const int editRight = editLeft + width * 2 / 5;
        const int unitLeft = editRight + gap;
        NativeRect groupRect{};
        ResolveNative<void*(*)(void*, NativeRect*)>(0x19cbd40)(group.handle.object, &groupRect);
        if (rightEnd > groupRect.right - groupRect.left - left) {
            EmitLog("native-layout-too-small");
            return result;
        }
        for (int i = 0; i < 3; ++i) {
            s->preset[i].handle = RetainHandle(drop[i].handle);
            oldItems[i] = ReadDropdownLabels(drop[i].handle);
            selections[i] = QueryDropdownIndex(drop[i].handle);
        }
        for (int i = 0; i < 2; ++i) {
            // PWEditBox::Create (canonical 0x1a4ebb0 -> 5.2.0=0x1a68bf0, 5.2.1=0x1a68c00).
            ResolveNative<SharedHandle*(*)(SharedHandle*)>(0x1a4ebb0)(&s->edit[i].handle);
            if (!s->edit[i].handle.object) {
                EmitLog("native-edit-allocation-failed");
                return result;
            }
        }
        s->fullIndex = FieldAt<int>(self, 0x78);
        if (s->fullIndex < 0 || s->fullIndex > NativeDurationPresetCount() ||
            oldItems[0].size() != static_cast<size_t>(s->fullIndex + 1) ||
            oldItems[1].size() != 3 || oldItems[2].size() != 6 ||
            selections[0] < 0 || selections[0] > s->fullIndex ||
            selections[1] < 0 || selections[1] >= 3 ||
            selections[2] < 0 || selections[2] >= 6) {
            EmitLog("native-presets-unrecognized");
            return result;
        }
        ResolveNative<SharedHandle*(*)(SharedHandle*)>(0x1a1cc00)(&s->dimensions.handle);
        if (!s->dimensions.handle.object) {
            EmitLog("native-label-allocation-failed");
            return result;
        }
        for (int i = 0; i < 2; ++i) {
            ResolveNative<SharedHandle*(*)(SharedHandle*)>(0x1a1cc00)(&s->units[i].handle);
            if (!s->units[i].handle.object) {
                EmitLog("native-unit-allocation-failed");
                return result;
            }
            NativeWideString str;
            str.Set(i == 0 ? L"s" : L"px");
            ResolveNative<void(*)(void*, void*)>(0x1a1a940)(s->units[i].handle.object, str.storage);
        }
        void* canvas = FieldAt<SharedHandle>(self, 0x18).object;
        const int canvasWidth = ResolveNative<int(*)(void*)>(0x29d7660)(canvas);
        const int canvasHeight = ResolveNative<int(*)(void*)>(0x29d7320)(canvas);
        if (canvasWidth <= 0 || canvasHeight <= 0) {
            EmitLog("native-canvas-size-unavailable");
            return result;
        }
        s->originalPixels = static_cast<unsigned>((std::max)(canvasWidth, canvasHeight));
        auto durationItems = oldItems[0];
        auto sizeItems = oldItems[1];
        auto aspectItems = oldItems[2];
        for (size_t i = 3; i < s->sizes.size(); ++i) {
            sizeItems.push_back(std::to_wstring(s->sizes[i]) + L" px");
        }
        const bool isEn = IsEnglishUi();
        s->originalIndex[0] = static_cast<int>(durationItems.size());
        s->originalIndex[1] = static_cast<int>(sizeItems.size());
        durationItems.push_back(isEn ? L"Original" : L"原始");
        sizeItems.push_back(s->originalPixels > kMaxPixels
            ? (isEn ? L"Original (max 8192 px)" : L"原始（最大 8192 px）")
            : (isEn ? L"Original" : L"原始"));
        s->customIndex[0] = static_cast<int>(durationItems.size());
        s->customIndex[1] = static_cast<int>(sizeItems.size());
        durationItems.push_back(isEn ? L"Custom" : L"自定义");
        sizeItems.push_back(isEn ? L"Custom" : L"自定义");
        const auto wideTitle = FormatAspectLabel(aspectItems[0], 16, 10);
        if (wideTitle.empty()) throw std::runtime_error("native aspect label unrecognized");
        aspectItems[5] = isEn ? L"Original" : L"原始";
        aspectItems.insert(aspectItems.begin(), wideTitle);
        s->acceptEnabled = FieldAt<int>(s->accept.handle.object, 0xd0) != 0;
        s->shareEnabled = s->share.handle.object && FieldAt<int>(s->share.handle.object, 0xd0) != 0;

        gDialogStates.push_back(s);
        active = s;
        ScopedFlag busyGuard(active->busy);
        gOrigRead(self);
        SyncFieldFromPreset(*active, 0);
        SyncFieldFromPreset(*active, 1);
        {
            ScopedFlag selectionGuard(active->syncingSelection);
            menusChanged |= 1u; WriteDropdownLabels(drop[0].handle, durationItems);
            menusChanged |= 2u; WriteDropdownLabels(drop[1].handle, sizeItems);
            menusChanged |= 4u; WriteDropdownLabels(drop[2].handle, aspectItems);
            for (int i = 0; i < 3; ++i) ApplyDropdownIndex(*active, i, selections[i] + (i == 2 ? 1 : 0));
        }
        layoutChanged = true;
        for (int i = 0; i < 3; ++i) {
            auto textRect = labelRects[i];
            textRect.left = left;
            textRect.right = dropdownLeft - gap;
            auto dropdown = rectangles[i];
            dropdown.left = dropdownLeft;
            dropdown.right = dropdownLeft + (rectangles[i].right - rectangles[i].left);
            auto right = rectangles[i];
            right.left = editLeft;
            right.right = (i < 2) ? editRight : rightEnd;
            auto view = (i < 2) ? active->edit[i].handle : active->dimensions.handle;
            FieldAt<unsigned>(view.object, 0x48) = 0x43535001u + static_cast<unsigned>(i);
            auto child = RetainHandle(view);
            // CRITICAL: Mark attachedMask BEFORE View_AddChild (0x19c8090) so that if
            // OnChildAdded throws after linking the child into group, rollback removes it.
            attachedMask |= (1u << i);
            ResolveNative<void(*)(void*, SharedHandle*)>(0x19c8090)(group.handle.object, &child);
            ResolveNative<void(*)(void*, int)>(0x1a1ca70)(label[i].handle.object, 1);
            ResolveNative<void(*)(void*, NativeRect*)>(0x19d5dc0)(label[i].handle.object, &textRect);
            ResolveNative<void(*)(void*, NativeRect*)>(0x19d5dc0)(drop[i].handle.object, &dropdown);
            ResolveNative<void(*)(void*, NativeRect*)>(0x19d5dc0)(view.object, &right);
            if (i < 2) {
                auto unit = active->units[i].handle;
                FieldAt<unsigned>(unit.object, 0x48) = 0x43535004u + static_cast<unsigned>(i);
                auto unitChild = RetainHandle(unit);
                // CRITICAL: Mark attachedMask BEFORE View_AddChild (0x19c8090).
                attachedMask |= (1u << (3 + i));
                ResolveNative<void(*)(void*, SharedHandle*)>(0x19c8090)(group.handle.object, &unitChild);
                auto unitRect = rectangles[i];
                unitRect.left = unitLeft;
                unitRect.right = rightEnd;
                ResolveNative<void(*)(void*, int)>(0x1a1ca70)(unit.object, 1);
                ResolveNative<void(*)(void*, NativeRect*)>(0x19d5dc0)(unit.object, &unitRect);
            }
        }
        CommitParametersToDialog(*active);
        RefreshDerivedDimensions(*active);
        active->ready = true;
        committed = true;
        ResolveNative<void(*)(void*)>(0x19d2b40)(group.handle.object);
        EmitLog("native-inputs-created", active.get());
    } catch (...) {
        EmitLog("native-input-setup-exception");
        if (active) {
            active->ready = false;
            active->syncingSelection = true;
            auto detach = ResolveNative<void(*)(void*)>(0x19d37b0);
            for (int i = 0; i < 2; ++i) {
                if ((attachedMask & (1u << i)) && active->edit[i].handle.object) {
                    try { detach(active->edit[i].handle.object); } catch (...) {}
                }
                if ((attachedMask & (1u << (3 + i))) && active->units[i].handle.object) {
                    try { detach(active->units[i].handle.object); } catch (...) {}
                }
            }
            if ((attachedMask & (1u << 2)) && active->dimensions.handle.object) {
                try { detach(active->dimensions.handle.object); } catch (...) {}
            }
            for (int i = 0; i < 3; ++i) {
                if (menusChanged & (1u << i)) {
                    try { WriteDropdownLabels(drop[i].handle, oldItems[i]); ApplyDropdownIndex(*active, i, selections[i]); } catch (...) {}
                }
            }
            if (layoutChanged) {
                for (int i = 0; i < 3; ++i) {
                    try { ResolveNative<void(*)(void*, NativeRect*)>(0x19d5dc0)(label[i].handle.object, &labelRects[i]); } catch (...) {}
                    try { ResolveNative<void(*)(void*, int)>(0x1a1ca70)(label[i].handle.object, alignments[i]); } catch (...) {}
                    try { ResolveNative<void(*)(void*, NativeRect*)>(0x19d5dc0)(drop[i].handle.object, &rectangles[i]); } catch (...) {}
                }
            }
        }
    }
    return result;
}

void HookDestroy(void* self) {
    auto s = FindState(self);
    if (s) EmitLog("native-dialog-destroyed", s.get());
    EraseState(self);
    gOrigDestroy(self);
}

struct HookEntry {
    uint32_t canonicalRva;
    void* detour;
    void** original;
};

bool InitTimeLapseModule() noexcept {
    Init();
    return Available();
}

void ShutdownTimeLapseModule() noexcept {
    Disable();
}

bool SetTimeLapseEnabled(bool on) noexcept {
    if (on) Enable();
    else Disable();
    return true;
}

} // namespace

void Init() {
    gAvailable.store(false, std::memory_order_release);
    if (!ChannelAClean::ProfileCache::Instance().HasVerifiedCore()) {
        EmitLog("native-signature-mismatch");
        return;
    }

    void* exportFunc = ChannelAClean::ProfileCache::Instance().LookupCoreAddress("TimeLapseExport_Func");
    void* canonicalExport = ResolveNative<void*>(0x10ca1c0);
    if (!exportFunc || !canonicalExport || exportFunc != canonicalExport) {
        EmitLog("native-export-func-mismatch");
        return;
    }

    const uint32_t required[] = {
        0x20e6180, 0x20e6260, 0x20e7050, 0x19ca870, 0x1a6bbe0, 0x1a6f6c0, 0x1a6bda0,
        0x1a6fa40, 0x1a500b0, 0x1a4d590, 0x4490100, 0x10cbee0, 0x368c240, 0x1a1a940,
        0x20ec2b0, 0x20ec3b0, 0x4490140, 0x20e4eb0, 0x19cde20, 0x19cbd40, 0x1a4ebb0,
        0x1a1cc00, 0x29d7660, 0x29d7320, 0x19c8090, 0x1a1ca70, 0x19d5dc0, 0x19d2b40,
        0x19d37b0, 0x10c3010, 0x10c1180, 0x10c7af0, 0x10c7ac0, 0x10c06c0, 0x1a4edc0,
        ChannelAClean::IsUdm() ? 0x10c8db0u : 0x10c0c10u
    };
    for (const uint32_t c : required) {
        if (ChannelAClean::ResolveCanonicalRva(c) == 0) {
            EmitLog("native-rva-unavailable");
            return;
        }
    }

    const double expectedDurations[] = {15.0, 30.0, 60.0, 120.0, 180.0, 300.0};
    const int expectedRatios[] = {16, 9, 4, 3, 1, 1, 4, 5, 9, 16};
    const auto* durations = ResolveNative<const double*>(0x4490100);
    const auto* ratios = ResolveNative<const int*>(0x4490140);
    const size_t durationBytes = static_cast<size_t>(NativeDurationPresetCount()) * sizeof(double);
    if (!ChannelAClean::SafeRange(reinterpret_cast<uintptr_t>(durations), durationBytes) ||
        !ChannelAClean::SafeRange(reinterpret_cast<uintptr_t>(ratios), sizeof(expectedRatios)) ||
        std::memcmp(durations, expectedDurations, durationBytes) != 0 ||
        std::memcmp(ratios, expectedRatios, sizeof(expectedRatios)) != 0) {
        EmitLog("native-presets-signature-mismatch");
        return;
    }

    std::vector<HookEntry> hooks = {
        {0x10c3010u, reinterpret_cast<void*>(HookCreate), reinterpret_cast<void**>(&gOrigCreate)},
        {0x10c1180u, reinterpret_cast<void*>(HookRead), reinterpret_cast<void**>(&gOrigRead)},
        {0x10c7af0u, reinterpret_cast<void*>(HookDuration), reinterpret_cast<void**>(&gOrigDuration)},
        {0x10c7ac0u, reinterpret_cast<void*>(HookSize), reinterpret_cast<void**>(&gOrigSize)},
        {0x10c06c0u, reinterpret_cast<void*>(HookDestroy), reinterpret_cast<void**>(&gOrigDestroy)},
        {0x1a4edc0u, reinterpret_cast<void*>(HookEditEvent), reinterpret_cast<void**>(&gOrigEditEvent)},
    };
    if (ChannelAClean::IsUdm()) {
        hooks.push_back({0x10c8db0u, reinterpret_cast<void*>(HookUdmValidateExport), reinterpret_cast<void**>(&gOrigUdmValidateExport)});
    } else {
        hooks.push_back({0x10c0c10u, reinterpret_cast<void*>(HookCanExport), reinterpret_cast<void**>(&gOrigCanExport)});
    }

    for (const auto& h : hooks) {
        void* target = ResolveNative<void*>(h.canonicalRva);
        if (!target || !CspPlus::CspPlusHooks::Hook(target, h.detour, h.original)) {
            EmitLog("native-hook-failed");
            return;
        }
    }
    gAvailable.store(true, std::memory_order_release);
    EmitLog("native-hooks-prepared");
}

bool Available() noexcept { return gAvailable.load(std::memory_order_acquire); }
void Enable() noexcept { if (Available()) gEnabled.store(true, std::memory_order_release); }
void Disable() noexcept { gEnabled.store(false, std::memory_order_release); }
bool IsEnabled() noexcept { return gEnabled.load(std::memory_order_acquire); }

bool RunAttachWithRollbackTest(unsigned itemCount, const AttachRollbackOps& ops,
                               void* user, unsigned& outDetachedMask) noexcept {
    outDetachedMask = 0u;
    if (itemCount > 31u || !ops.addChild || !ops.removeChild) return false;
    unsigned attachedMask = 0u;
    try {
        for (unsigned i = 0; i < itemCount; ++i) {
            // Exact invariant: set attachedMask bit BEFORE addChild so throwing after link detaches.
            attachedMask |= (1u << i);
            ops.addChild(user, i);
        }
        return true;
    } catch (...) {
        for (unsigned i = 0; i < itemCount; ++i) {
            if (attachedMask & (1u << i)) {
                ops.removeChild(user, i);
                outDetachedMask |= (1u << i);
            }
        }
        return false;
    }
}

void RegisterWithCore() noexcept {
    CspPlus::ModuleDescriptor desc{};
    desc.name = "channelA.timelapse";
    desc.tier = 2u;
    desc.featureBit = CspPlus::FeatureBits::TimeLapse;
    desc.initFn = &InitTimeLapseModule;
    desc.shutdownFn = &ShutdownTimeLapseModule;
    desc.isAvailableFn = &Available;
    desc.isActiveFn = &IsEnabled;
    desc.setEnabledFn = &SetTimeLapseEnabled;
    CspPlus::CspPlusModules::RegisterModule(desc);
}

} // namespace CspPlusTimeLapse
