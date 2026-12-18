#include "CustomAdjustmentLayer.h"

#include "CspPlusCoreApi.h"
#include "CustomAdjustmentPreview.h"
#include "NativeCanvasCoordinates.h"
#include "OklabAdjustments.h"

#include <CommCtrl.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <deque>
#include <intrin.h>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#pragma comment(lib, "Comctl32.lib")

namespace CustomAdjustmentLayer
{
namespace
{
using CspPlus::CspPlusAddresses;
using CspPlus::CspPlusHooks;
using CspPlus::CspPlusHost;
using CspPlus::CspPlusModules;
using CspPlus::CspPlusStrings;

constexpr char kModuleName[] = "channelA.oklab";
constexpr UINT_PTR kPreviewCheckboxSubclassId = UserStart + 1u;

void* ResolveAddr(const char* key) noexcept
{
    if (void* p = CspPlusAddresses::GetModuleAddress(kModuleName, key))
        return p;
    return CspPlusAddresses::GetCoreAddress(key);
}

struct SharedInfo
{
    uint8_t* object;
    void* control;
};

void Retain(const SharedInfo& reference) noexcept
{
    if (reference.control)
        ::InterlockedIncrement(reinterpret_cast<LONG*>(static_cast<uint8_t*>(reference.control) + 8));
}

void Release(const SharedInfo& reference) noexcept
{
    if (!reference.control)
        return;
    auto* control = static_cast<uint8_t*>(reference.control);
    if (::InterlockedDecrement(reinterpret_cast<LONG*>(control + 8)) != 0)
        return;
    using ReleaseFunction = void (*)(void*);
    const auto* vtable = *reinterpret_cast<ReleaseFunction**>(control);
    vtable[1](control);
    if (::InterlockedDecrement(reinterpret_cast<LONG*>(control + 12)) == 0)
        vtable[2](control);
}

struct OwnedInfo
{
    SharedInfo value{};
    OwnedInfo() = default;
    OwnedInfo(const OwnedInfo&) = delete;
    OwnedInfo& operator=(const OwnedInfo&) = delete;
    ~OwnedInfo() { Release(value); }
};

using ManageCallable = void (*)(void*, void*, int);
template <typename Invoke>
struct alignas(8) CallableTable
{
    ManageCallable manage = nullptr;
    Invoke invoke;
};

// The host copies 32 bytes inline for callbacks whose table pointer has bit 0 set.
struct Callable
{
    uintptr_t table;
    uint32_t data[8]{};
};
static_assert(sizeof(Callable) == 40);

struct RowLayout
{
    int destinationStride;
    int unused;
    int sourceStride;
    int alphaStride;
    int width;
};

struct Creation
{
    const AdjustmentLayer& adjustment;
    bool created = false;
};

using Factory = SharedInfo* (*)(SharedInfo* output, uint32_t type, SharedInfo* source);
using Lookup = uint32_t (*)(const void* token);
using Dispatch = int (*)(uint32_t command);
using SetStreams = void (*)(void*, const Callable*, const Callable*);
using SetRender = void (*)(void*, const Callable*);
using RenderRows = int (*)(void*, const void*, void*, Callable*);
using GetFormat = int (*)(const void*);
using Read32 = uint32_t (*)(void*);
using Write32 = void (*)(void*, uint32_t);
using GetLayer = SharedInfo* (*)(void*, SharedInfo*);
using GetLayerProperty = void (*)(void*, int, SharedInfo*);
using CreateUndo = SharedInfo* (*)(SharedInfo*, SharedInfo*);
using SubmitUndo = int (*)(void*, SharedInfo*);
using NotifyChange = void (*)(SharedInfo*, SharedInfo*);
using QueryType = uint32_t (*)(SharedInfo*);
using GetToolManager = SharedInfo* (*)(SharedInfo*);
using BeginCanvasNavigation = void (*)(void*, int);
using EndCanvasNavigation = void (*)(void*, SharedInfo*);
using BeginModalMode = void* (*)(void*, int, int);
using EndModalMode = void (*)(void*);

constexpr uint32_t nativeInvert = 6;
constexpr UINT_PTR subclassId = UserStart;
constexpr UINT_PTR previewTimer = UserStart;
constexpr int filterLayerProperty = 700;
constexpr unsigned previewIntervalMs = 33;

Factory originalFactory = nullptr;
void* expectedVtable = nullptr;
void* createReturn = nullptr;
const void* commandToken = nullptr;
Lookup lookupCommand = nullptr;
Dispatch dispatchCommand = nullptr;
Dispatch dispatchUndo = nullptr;
const void* undoToken = nullptr;
SetStreams setStreams = nullptr;
SetRender setRender = nullptr;
RenderRows renderRows = nullptr;
GetFormat getFormat = nullptr;
Read32 read32 = nullptr;
Write32 write32 = nullptr;
GetLayer getLayer = nullptr;
GetLayerProperty getLayerProperty = nullptr;
CreateUndo createUndo = nullptr;
SubmitUndo submitUndo = nullptr;
NotifyChange notifyChange = nullptr;
const void* controllerRoot = nullptr;
QueryType originalQueryType = nullptr;
const void* paletteTypeReturn = nullptr;
const void* dialogTypeReturn = nullptr;
GetToolManager getToolManager = nullptr;
BeginCanvasNavigation beginCanvasNavigation = nullptr;
EndCanvasNavigation endCanvasNavigation = nullptr;
BeginModalMode beginModalMode = nullptr;
EndModalMode endModalMode = nullptr;
UINT createAdjustmentMessage = 0;
UINT editAdjustmentMessage = 0;
thread_local Creation* pendingCreation = nullptr;
thread_local bool dialogOpen = false;

using GetSubmenu = SharedInfo* (*)(const void*, SharedInfo*);
using MenuCount = size_t (*)(const void*);
using MenuGetItem = SharedInfo* (*)(const void*, SharedInfo*, int);
using MenuGetCommand = uint32_t (*)(const void*);
using MenuMakeItem = SharedInfo* (*)(SharedInfo*, uint32_t, const void*, uint32_t);
using MenuAppend = void (*)(void*, SharedInfo*);
using MenuResizeLabel = wchar_t* (*)(void*, int);
using MenuSendCommand = int (*)(void*, uint32_t, int);

GetSubmenu originalGetSubmenu = nullptr;
MenuSendCommand originalMenuSendCommand = nullptr;
MenuCount menuCount = nullptr;
MenuGetItem menuGetItem = nullptr;
MenuGetCommand menuGetCommand = nullptr;
MenuGetCommand originalGetMenuEventCommand = nullptr;
MenuMakeItem menuMakeItem = nullptr;
MenuAppend menuAppend = nullptr;
MenuResizeLabel menuResizeLabel = nullptr;
uint32_t layerNameOffset = 0;
const void* layerNameVtable = nullptr;
const void* menuVtable = nullptr;
const void* menuItemVtable = nullptr;
std::array<const void*, NativeCorrectionCommandCount> correctionMenuTokens{};
std::array<uint32_t, NativeCorrectionCommandCount> correctionMenuCommands{};
std::array<const void*, 3> menuStatusReturns{};

// The prefixed command name is independent of the serialized layer type.
struct MenuToken
{
    uint32_t kind = 1;
    const char* nameSpace;
    const char* name;
    uintptr_t once = 0;
    uint32_t id = 0;
};
static_assert(offsetof(MenuToken, once) == 0x18 && offsetof(MenuToken, id) == 0x20);

struct RegisteredAdjustment
{
    RegisteredAdjustment(const AdjustmentLayer& adjustment, bool supportsCreation, CreationGate gate)
        : adjustment(adjustment), supportsCreation(supportsCreation), gate(gate),
          token{1, "23EC37C1-9E46-4356-8ACB-4BB9DB41D96C", adjustment.commandName}
    {
    }

    bool CanCreate() const { return supportsCreation && (!gate || gate()); }

    const AdjustmentLayer& adjustment;
    const bool supportsCreation;
    const CreationGate gate;
    MenuToken token;
    std::atomic<uint32_t> command{0};
};

std::deque<RegisteredAdjustment> adjustments;

const RegisteredAdjustment* FindRegistration(uint32_t type)
{
    const auto entry = std::find_if(std::begin(adjustments), std::end(adjustments),
        [type](const auto& candidate) { return candidate.adjustment.type == type; });
    return entry == std::end(adjustments) ? nullptr : &*entry;
}

const AdjustmentLayer* FindLayer(uint32_t type)
{
    const auto* entry = FindRegistration(type);
    return entry ? &entry->adjustment : nullptr;
}

bool ValidateRegistry()
{
    for (auto entry = adjustments.cbegin(); entry != adjustments.cend(); ++entry)
    {
        const auto& adjustment = entry->adjustment;
        if (adjustment.type <= UserStart || !adjustment.commandName || !*adjustment.commandName ||
            std::any_of(adjustments.cbegin(), entry, [&](const auto& other) {
                return other.adjustment.type == adjustment.type ||
                    std::strcmp(other.adjustment.commandName, adjustment.commandName) == 0;
            }))
        {
            CspPlusHost::Log("custom_adj", "WARN: invalid or duplicate custom adjustment type or command.");
            return false;
        }
    }
    return true;
}

struct CatalogRow
{
    int flags;
    int depth;
    int mode;
    uint32_t command;
    SharedInfo label;
};
static_assert(sizeof(CatalogRow) == 0x20);

struct CatalogRows
{
    CatalogRow* begin;
    CatalogRow* end;
    CatalogRow* capacity;
};

using CatalogRead = void (*)(CatalogRows*);
using CatalogWrapAppend = void (*)(CatalogRows*, int, int, int, uint32_t, uint32_t, SharedInfo*);
using CatalogAppend = void (*)(CatalogRows*, int, int, int, uint32_t, const void*);
using ConstructLabel = void* (*)(void*);
using DestroyLabel = void (*)(void*);

CatalogRead originalCatalogRead = nullptr;
CatalogWrapAppend originalCatalogWrapAppend = nullptr;
CatalogAppend catalogAppend = nullptr;
ConstructLabel constructCatalogLabel = nullptr;
DestroyLabel destroyCatalogLabel = nullptr;
CatalogRows* const* catalogRoot = nullptr;
const void* catalogGradientReturn = nullptr;

using QueryToolbarStatus = int (*)(void*, uint32_t);
using RestoreToolbarButton = void (*)(SharedInfo*, int, uint32_t, int, int, int, const void*, int, int);

struct ToolbarMetadata
{
    int depth;
    uint32_t icon;
    uint32_t option;
    SharedInfo label;
    uint32_t reserved;
    int flags;
    uint32_t command;
    uint32_t alternateCommand;

    ~ToolbarMetadata() { Release(label); }
};
static_assert(sizeof(ToolbarMetadata) == 0x30 && offsetof(ToolbarMetadata, label) == 0x10);

using LookupToolbarMetadata = int (*)(uint32_t, ToolbarMetadata*);
using WrapToolbarItem = void (*)(void*, uint32_t, int, uint32_t, uint32_t, int);
using AddToolbarItem = void (*)(void*, uint32_t, uint32_t, int, int, uint32_t, const void*, int);

std::atomic<bool> installed{false};
std::atomic<bool> bindingDispatchBridged{false};
QueryToolbarStatus originalToolbarStatus = nullptr;
RestoreToolbarButton originalRestoreToolbarButton = nullptr;
const void* toolbarStatusReturn = nullptr;
WrapToolbarItem originalWrapToolbarItem = nullptr;
LookupToolbarMetadata lookupToolbarMetadata = nullptr;
AddToolbarItem addToolbarItem = nullptr;
void* const* toolbarRoot = nullptr;
const void* nativeIconReturn = nullptr;

struct SourceSample
{
    SourceSample(const void* renderIdentity, uint32_t width, uint32_t height)
        : renderIdentity(renderIdentity), width(width), height(height) {}

    void Request(int x, int y)
    {
        const std::lock_guard<std::mutex> lock(mutex);
        column = x;
        ready = false;
        value.reset();
        scanline.store(y, std::memory_order_release);
    }

    void Capture(int x, int y, const PixelRow& row)
    {
        if (y < 0 || y != scanline.load(std::memory_order_acquire))
            return;
        const std::lock_guard<std::mutex> lock(mutex);
        const int64_t offset = int64_t(column) - x;
        if (y != scanline.load(std::memory_order_relaxed) || offset < 0 || offset >= row.width)
            return;
        if (row.source && row.alpha && (row.sourceStride >= 3 || row.sourceStride <= -3) &&
            row.alpha[offset * row.alphaStride])
        {
            const auto* pixel = row.source + offset * row.sourceStride;
            value = SourceColor{pixel[0], pixel[1], pixel[2]};
        }
        ready = true;
        scanline.store(-1, std::memory_order_relaxed);
    }

    bool Read(std::optional<SourceColor>& color)
    {
        const std::lock_guard<std::mutex> lock(mutex);
        if (!ready)
            return false;
        ready = false;
        color = value;
        return true;
    }

    void Cancel()
    {
        const std::lock_guard<std::mutex> lock(mutex);
        scanline.store(-1, std::memory_order_relaxed);
        ready = false;
    }

    const void* const renderIdentity;
    const uint32_t width;
    const uint32_t height;

private:
    std::mutex mutex;
    std::atomic<int> scanline{-1};
    int column = 0;
    bool ready = false;
    std::optional<SourceColor> value;
};

std::atomic<std::shared_ptr<SourceSample>> activeSample;

struct RowContext
{
    const RowRenderer* renderer;
    void* source;
    SourceRowObserver* observer;
    SourceSample* sample;
    bool bypass;
    ParallelPreview::Frame* preview;
    ParallelPreview::Region previewRegion;
    int x = 0;
    int y = 0;
    int row = 0;
    bool first = true;
};

// The host passes the destination auxiliary plane before the source color plane.
void RenderRow(const void* closure, const RowLayout* layout, uint8_t* destination,
    const void* /* destinationAuxiliary */, const uint8_t* source, const uint8_t* alpha)
{
    auto& context = **static_cast<RowContext* const*>(closure);
    const PixelRow row{destination, source, alpha, layout->destinationStride,
        layout->sourceStride, layout->alphaStride, layout->width};
    if (context.observer || context.sample || context.preview)
    {
        // SelectTile records the current source origin. The native loop advances the planes between rows.
        int origin[2]{};
        std::memcpy(origin, static_cast<const uint8_t*>(context.source) + 0x40, sizeof(origin));
        if (context.first || context.x != origin[0] || context.y != origin[1])
        {
            context.x = origin[0];
            context.y = origin[1];
            context.row = 0;
            context.first = false;
        }
        const int line = context.row++;
        const int y = context.y + line;
        if (context.observer)
            context.observer->CaptureRow(context.x, y, row);
        if (context.sample)
            context.sample->Capture(context.x, y, row);
        if (context.preview && context.previewRegion.Render(*context.preview, context.x, context.y, line, row))
            return;
    }
    if (context.bypass)
        row.CopyBgr();
    else
        context.renderer->RenderRow(row);
}

struct RenderSnapshot
{
    Parameters parameters;
    std::unique_ptr<const RowRenderer> renderer;
};

struct RenderPreview
{
    RenderPreview(std::shared_ptr<const RenderSnapshot> snapshot, const ParallelPreview::Inputs& inputs)
        : snapshot(std::move(snapshot)), frame(inputs) {}

    const std::shared_ptr<const RenderSnapshot> snapshot;
    ParallelPreview::Frame frame;
};

struct RenderState
{
    RenderState(const AdjustmentLayer& adjustment, std::shared_ptr<const RenderSnapshot> initial)
        : adjustment(adjustment), snapshot(std::move(initial)) {}

    const AdjustmentLayer& adjustment;
    std::atomic<unsigned> references{1};
    std::atomic<bool> bypass{false};
    std::mutex parameterUpdate;
    std::atomic<std::shared_ptr<const RenderSnapshot>> snapshot;
    std::atomic<std::shared_ptr<RenderPreview>> preview;
};

void ManageRenderState(void* from, void* to, int operation)
{
    auto*& source = *static_cast<RenderState**>(from);
    switch (operation)
    {
    case 0: // Copy.
        *static_cast<RenderState**>(to) = source;
        if (source)
            ++source->references;
        break;
    case 1: // Move.
        *static_cast<RenderState**>(to) = source;
        source = nullptr;
        break;
    case 2: // Destroy.
        if (source && --source->references == 0)
            delete source;
        source = nullptr;
        break;
    default:
        break;
    }
}

RenderState& GetRenderState(uint8_t* info)
{
    return **reinterpret_cast<RenderState**>(info + 0x88);
}

std::shared_ptr<const RenderSnapshot> GetRenderSnapshot(uint8_t* info)
{
    return GetRenderState(info).snapshot.load(std::memory_order_acquire);
}

std::shared_ptr<const RenderSnapshot> SetParameters(uint8_t* info, const Parameters& parameters)
{
    auto& state = GetRenderState(info);
    const std::lock_guard<std::mutex> lock(state.parameterUpdate);
    const auto previous = state.snapshot.load(std::memory_order_acquire);
    if (previous->parameters == parameters)
        return {};
    auto next = std::make_shared<const RenderSnapshot>(RenderSnapshot{
        parameters, state.adjustment.PrepareRender(parameters, previous->renderer.get())});
    state.snapshot.store(next, std::memory_order_release);
    return next;
}

uint32_t GetInfoType(const uint8_t* info)
{
    uint32_t type = 0;
    std::memcpy(&type, info + sizeof(void*), sizeof(type));
    return type;
}

int Render(const void*, uint8_t* info, void* destination, const void* region, void* source)
{
    const int format = getFormat(destination);
    const auto type = GetInfoType(info);
    const auto* adjustment = FindLayer(type);
    if (!adjustment || (format != 1 && format != 2))
        return 0;

    static const CallableTable<decltype(&RenderRow)> table{nullptr, RenderRow};
    auto& state = GetRenderState(info);
    const bool bypass = state.bypass.load(std::memory_order_acquire);
    const auto snapshot = state.snapshot.load(std::memory_order_acquire);
    if (!snapshot || !snapshot->renderer)
        return 0;
    const auto preview = !bypass && adjustment->SupportsParallelPreview()
        ? state.preview.load(std::memory_order_acquire)
        : std::shared_ptr<RenderPreview>{};
    const auto observer = adjustment->ObserveSource(info);
    const auto sample = adjustment->WantsCanvasSample()
        ? activeSample.load(std::memory_order_acquire)
        : std::shared_ptr<SourceSample>{};
    RowContext context{snapshot->renderer.get(), source, observer.get(),
        sample && sample->renderIdentity == &state ? sample.get() : nullptr, bypass,
        preview && preview->snapshot == snapshot ? &preview->frame : nullptr, {}};
    auto* contextPointer = &context;
    Callable row{reinterpret_cast<uintptr_t>(&table) | 1u};
    std::memcpy(row.data, &contextPointer, sizeof(contextPointer));
    return renderRows(destination, region, source, &row);
}

void WriteParameters(const void*, uint8_t* info, void* stream)
{
    const auto snapshot = GetRenderSnapshot(info);
    for (const auto word : snapshot->parameters)
        write32(stream, word);
}

void ReadParameters(const void*, uint8_t* info, void* stream)
{
    const auto* streamBytes = static_cast<const uint8_t*>(stream);
    int32_t position = 0;
    int32_t end = 0;
    std::memcpy(&position, streamBytes + 0x58, sizeof(position));
    std::memcpy(&end, streamBytes + 0x5c, sizeof(end));
    const auto* adjustment = FindLayer(GetInfoType(info));
    if (!adjustment || position < 0 || end <= position || (end - position) % static_cast<int32_t>(sizeof(uint32_t)) != 0)
        return;
    const size_t words = static_cast<size_t>(end - position) / sizeof(uint32_t);
    if (words > adjustment->ParameterWordLimit())
        return;
    Parameters parameters(words);
    for (auto& word : parameters)
        word = read32(stream);
    SetParameters(info, adjustment->NormalizeParameters(parameters));
}

const CallableTable<decltype(&Render)> renderTable{ManageRenderState, Render};

const AdjustmentLayer* GetAdjustment(const uint8_t* info)
{
    if (!info)
        return nullptr;
    void* vtable = nullptr;
    uintptr_t renderer = 0;
    if (!CspPlusHooks::TryGetValue(info, &vtable) || vtable != expectedVtable)
        return nullptr;
    if (!CspPlusHooks::TryGetValue(info + 0x80, &renderer))
        return nullptr;
    return renderer == reinterpret_cast<uintptr_t>(&renderTable)
        ? FindLayer(GetInfoType(info))
        : nullptr;
}

bool GetController(SharedInfo& controller)
{
    uintptr_t app = 0;
    if (!controllerRoot || !CspPlusHooks::TryGetValue(controllerRoot, &app) || !app ||
        !CspPlusHooks::TryGetValue(app + 0x1d0, &controller) || !controller.object || !controller.control)
        return false;

    return CspPlusHooks::IsPtrValid(controller.object, 0x108) && CspPlusHooks::IsPtrValid(controller.control, 16);
}

const AdjustmentLayer* GetSelectedAdjustment(const SharedInfo& controller, OwnedInfo& layer, OwnedInfo& info)
{
    getLayer(controller.object, &layer.value);
    if (!layer.value.object || !layer.value.control)
        return nullptr;
    getLayerProperty(layer.value.object, filterLayerProperty, &info.value);
    return GetAdjustment(info.value.object);
}

bool PrepareHostWindow(HWND host);

uint32_t QueryLayerType(SharedInfo* layer)
{
    const auto caller = _ReturnAddress();
    const auto identity = layer ? reinterpret_cast<LPARAM>(layer->object) : 0;
    const auto type = originalQueryType(layer);
    if (FindLayer(type) && identity && !dialogOpen &&
        (caller == paletteTypeReturn || caller == dialogTypeReturn))
    {
        const HWND host = CspPlusHost::GetNativeWindowHandle();
        if (PrepareHostWindow(host))
            ::PostMessageW(host, editAdjustmentMessage, type, identity);
    }
    return type;
}

SharedInfo* BuildInfo(SharedInfo* output, uint32_t type, SharedInfo* source)
{
    const bool create = type == nativeInvert && pendingCreation && !pendingCreation->created &&
        _ReturnAddress() == createReturn;
    const auto* adjustment = create ? &pendingCreation->adjustment : FindLayer(type);
    if (!adjustment)
        return originalFactory(output, type, source);

    auto* result = originalFactory(output, nativeInvert, source);
    if (result && result->object)
    {
        void* vtable = nullptr;
        uint32_t actualType = 0;
        std::memcpy(&vtable, result->object, sizeof(vtable));
        std::memcpy(&actualType, result->object + sizeof(vtable), sizeof(actualType));
        if (vtable == expectedVtable && actualType == nativeInvert)
        {
            static const CallableTable<decltype(&WriteParameters)> writer{nullptr, WriteParameters};
            static const CallableTable<decltype(&ReadParameters)> reader{nullptr, ReadParameters};
            std::shared_ptr<const RenderSnapshot> snapshot;
            if (!create && source && GetAdjustment(source->object) == adjustment)
                snapshot = GetRenderSnapshot(source->object);
            else
            {
                auto parameters = adjustment->DefaultParameters();
                auto renderer = adjustment->PrepareRender(parameters, nullptr);
                snapshot = std::make_shared<const RenderSnapshot>(RenderSnapshot{std::move(parameters), std::move(renderer)});
            }
            const Callable write{reinterpret_cast<uintptr_t>(&writer) | 1u};
            const Callable read{reinterpret_cast<uintptr_t>(&reader) | 1u};
            Callable render{reinterpret_cast<uintptr_t>(&renderTable)};
            auto* state = new RenderState(*adjustment, std::move(snapshot));
            std::memcpy(render.data, &state, sizeof(state));
            setStreams(result->object, &write, &read);
            setRender(result->object, &render);
            if (render.table)
                ManageRenderState(render.data, render.data, 2);
            std::memcpy(result->object + sizeof(vtable), &adjustment->type, sizeof(adjustment->type));
            if (create)
                pendingCreation->created = true;
        }
    }
    return result;
}

struct EditSession
{
    HWND window;
    SharedInfo controller;
    SharedInfo layer;
    uint8_t* info;
    Parameters pending;
    bool armed = false;
    std::unique_ptr<ParallelPreview::Work> previewWork;

    void Notify()
    {
        auto ownerArg = controller;
        auto layerArg = layer;
        Retain(ownerArg);
        Retain(layerArg);
        notifyChange(&ownerArg, &layerArg);
    }

    void Apply(const Parameters& parameters)
    {
        auto& state = GetRenderState(info);
        const bool parallelPreview = state.adjustment.SupportsParallelPreview();
        const auto previous = parallelPreview ? GetRenderSnapshot(info) : nullptr;
        const auto snapshot = SetParameters(info, parameters);
        if (!snapshot)
            return;

        if (parallelPreview)
        {
            const auto lastPreview = state.preview.load(std::memory_order_acquire);
            const auto inputs = lastPreview && lastPreview->snapshot == previous
                ? lastPreview->frame.ObservedInputs()
                : ParallelPreview::Inputs{};
            previewWork.reset();
            auto preview = std::make_shared<RenderPreview>(snapshot, inputs);
            if (!inputs.empty())
            {
                previewWork = std::make_unique<ParallelPreview::Work>(
                    std::shared_ptr<ParallelPreview::Frame>(preview, &preview->frame),
                    std::shared_ptr<const RowRenderer>(snapshot, snapshot->renderer.get()));
            }
            state.preview.store(std::move(preview), std::memory_order_release);
        }
        Notify();
    }

    void Queue(const Parameters& parameters)
    {
        pending = parameters;
        if (GetRenderState(info).bypass.load(std::memory_order_acquire))
            return;
        if (!armed)
            armed = ::SetTimer(window, previewTimer, previewIntervalMs, nullptr) != 0;
        if (!armed)
            Apply(pending);
    }

    void SetPreview(bool enabled)
    {
        CancelTimer();
        if (!enabled)
            StopParallelPreview();
        const bool changed = enabled && SetParameters(info, pending);
        const bool wasBypassed = GetRenderState(info).bypass.exchange(!enabled, std::memory_order_acq_rel);
        if (changed || wasBypassed == enabled)
            Notify();
    }

    void Finish(const Parameters& parameters)
    {
        CancelTimer();
        const bool usedParallelPreview = StopParallelPreview();
        const auto changed = SetParameters(info, parameters);
        const bool wasBypassed = GetRenderState(info).bypass.exchange(false, std::memory_order_acq_rel);
        if (changed || wasBypassed || usedParallelPreview)
            Notify();
    }

    bool StopParallelPreview()
    {
        auto& state = GetRenderState(info);
        if (!state.adjustment.SupportsParallelPreview())
            return false;
        const auto preview = state.preview.exchange(std::shared_ptr<RenderPreview>{}, std::memory_order_acq_rel);
        previewWork.reset();
        return preview != nullptr;
    }

    void CancelTimer()
    {
        if (armed)
            ::KillTimer(window, previewTimer);
        armed = false;
    }
};

thread_local EditSession* activeEdit = nullptr;

struct CanvasView
{
    OwnedInfo reference;
    const MSG* motion = nullptr;
    HWND window = nullptr;
    HWND hitWindow = nullptr;
    double offset[2]{};
};

thread_local CanvasView* activeCanvas = nullptr;

void ObserveCanvasPosition(const void* view, const double* position)
{
    if (!activeCanvas || !activeCanvas->motion || !activeEdit || !view || !position)
        return;
    auto& canvas = *activeCanvas;
    const auto& reference = *static_cast<const SharedInfo*>(view);
    if (!reference.object || !reference.control || !std::isfinite(position[0]) || !std::isfinite(position[1]))
        return;

    const auto screen = canvas.motion->pt;
    const HWND hit = ::WindowFromPoint(screen);
    if (!hit || ::GetAncestor(hit, GA_ROOT) != activeEdit->window)
        return;
    POINT hitPoint = screen;
    ::ScreenToClient(hit, &hitPoint);
    const HWND child = ::ChildWindowFromPointEx(hit, hitPoint, CWP_SKIPINVISIBLE | CWP_SKIPDISABLED);
    for (const HWND window : {child, hit, canvas.motion->hwnd})
    {
        POINT client = screen;
        if (!window || !::ScreenToClient(window, &client))
            continue;
        const double dx = position[0] - client.x;
        const double dy = position[1] - client.y;
        if (std::abs(dx) > 1.0 || std::abs(dy) > 1.0)
            continue;
        Retain(reference);
        Release(canvas.reference.value);
        canvas.reference.value = reference;
        canvas.window = window;
        canvas.hitWindow = hit;
        canvas.offset[0] = dx;
        canvas.offset[1] = dy;
        canvas.motion = nullptr;
        break;
    }
}

class DialogCanvasNavigation
{
public:
    DialogCanvasNavigation()
    {
        if (!getToolManager || !beginCanvasNavigation || !endCanvasNavigation || !beginModalMode || !endModalMode)
            return;
        getToolManager(&tools.value);
        if (!tools.value.object || !tools.value.control)
            return;

        beginModalMode(modal, 0, 4);
        beginCanvasNavigation(tools.value.object, 1);
        active = true;
    }

    ~DialogCanvasNavigation()
    {
        if (!active)
            return;
        SharedInfo noNativeDialog{};
        endCanvasNavigation(tools.value.object, &noNativeDialog);
        endModalMode(modal);
    }

    bool IsActive() const noexcept { return active; }

private:
    OwnedInfo tools;
    alignas(16) std::byte modal[0x60]{};
    bool active = false;
};

bool WriteTitle(void* label, const wchar_t* text)
{
    const auto length = static_cast<int>(std::wcslen(text));
    auto* buffer = menuResizeLabel(label, length);
    if (!buffer)
        return false;
    std::memcpy(buffer, text, static_cast<size_t>(length) * sizeof(wchar_t));
    return true;
}

bool SetCreatedLayerName(uint8_t* layer, const AdjustmentLayer& adjustment)
{
    if (!layerNameOffset || !layerNameVtable || !menuResizeLabel)
        return false;
    auto* field = layer + layerNameOffset;
    if (!CspPlusHooks::IsPtrValid(field, 0x30))
        return false;
    const void* vtable = nullptr;
    std::memcpy(&vtable, field, sizeof(vtable));
    const auto* name = adjustment.DefaultLayerName(CspPlusHost::GetHostLanguage());
    return vtable == layerNameVtable && name && *name && WriteTitle(field, name);
}

bool EditAdjustment(HWND window, const SharedInfo& controller, const SharedInfo& layer, uint8_t* info,
    const AdjustmentLayer& adjustment, bool newlyCreated)
{
    OwnedInfo undo;
    if (!newlyCreated)
    {
        auto layerArg = layer;
        Retain(layerArg);
        createUndo(&undo.value, &layerArg);
        if (!undo.value.object)
            return false;
    }

    const auto original = GetRenderSnapshot(info)->parameters;
    auto parameters = original;
    EditSession session{window, controller, layer, info, original};
    if (newlyCreated)
    {
        if (SetCreatedLayerName(layer.object, adjustment))
            session.Notify();
        else
            CspPlusHost::Log("custom_adj", "WARN: unable to set the created layer name.");
    }
    activeEdit = &session;
    bool accepted = false;
    {
        const DialogCanvasNavigation navigation;
        const bool observing = adjustment.BeginSourceObservation(info);
        if (observing)
            session.Notify();
        CanvasView canvas;
        if (adjustment.WantsCanvasSample())
        {
            uint32_t width = 0, height = 0;
            if (navigation.IsActive() && CspPlusHost::GetCurrentProjCanvasSize(&width, &height) && width && height &&
                width <= static_cast<uint32_t>(INT_MAX) && height <= static_cast<uint32_t>(INT_MAX) &&
                CustomAdjCanvasCoords::SetObserver(ObserveCanvasPosition))
            {
                activeSample.store(std::make_shared<SourceSample>(&GetRenderState(info), width, height),
                    std::memory_order_release);
                activeCanvas = &canvas;
            }
        }
        accepted = adjustment.Edit(window, parameters, {
            [&](const Parameters& next) { session.Queue(adjustment.NormalizeParameters(next)); },
            [&](bool enabled) { session.SetPreview(enabled); }
        }, navigation.IsActive());
        if (observing)
            adjustment.EndSourceObservation();
        if (adjustment.WantsCanvasSample())
        {
            activeCanvas = nullptr;
            CustomAdjCanvasCoords::SetObserver(nullptr);
            activeSample.store(std::shared_ptr<SourceSample>{}, std::memory_order_release);
        }
    }
    activeEdit = nullptr;
    parameters = accepted ? adjustment.NormalizeParameters(parameters) : original;
    session.Finish(parameters);

    if (accepted && parameters != original && undo.value.object)
    {
        auto command = undo.value;
        undo.value = {};
        submitUndo(controller.object, &command);
    }
    return accepted;
}

bool RetainController(OwnedInfo& controller)
{
    SharedInfo current{};
    if (!GetController(current))
        return false;
    Retain(current);
    controller.value = current;
    return true;
}

void EditOnHostThread(HWND window, uint32_t type, const uint8_t* expectedLayer)
{
    OwnedInfo controller;
    OwnedInfo layer;
    OwnedInfo info;
    if (!RetainController(controller))
        return;
    const auto* adjustment = GetSelectedAdjustment(controller.value, layer, info);
    if (adjustment && adjustment->type == type && (!expectedLayer || layer.value.object == expectedLayer))
        EditAdjustment(window, controller.value, layer.value, info.value.object, *adjustment, false);
}

void CreateOnHostThread(HWND window, const RegisteredAdjustment& entry)
{
    if (pendingCreation || !entry.CanCreate())
        return;

    const auto& adjustment = entry.adjustment;
    const uint32_t command = lookupCommand(commandToken);
    const uint32_t cancelCreation = lookupCommand(undoToken);
    OwnedInfo controller;
    if (!command || !cancelCreation || !RetainController(controller))
        return;

    OwnedInfo previousLayer;
    getLayer(controller.value.object, &previousLayer.value);
    struct Request
    {
        Creation creation;
        explicit Request(const AdjustmentLayer& adj) : creation{adj} { pendingCreation = &creation; }
        ~Request() { pendingCreation = nullptr; }
    };
    bool created = false;
    {
        Request request(adjustment);
        dispatchCommand(command);
        created = request.creation.created;
    }

    OwnedInfo layer;
    OwnedInfo info;
    if (!created || GetSelectedAdjustment(controller.value, layer, info) != &adjustment ||
        layer.value.object == previousLayer.value.object)
        return;

    if (!EditAdjustment(window, controller.value, layer.value, info.value.object, adjustment, true))
    {
        SharedInfo current{};
        OwnedInfo currentLayer;
        OwnedInfo currentInfo;
        if (GetController(current) && current.object == controller.value.object &&
            GetSelectedAdjustment(current, currentLayer, currentInfo) == &adjustment &&
            currentLayer.value.object == layer.value.object && currentInfo.value.object == info.value.object)
            dispatchUndo(cancelCreation);
    }
}

LRESULT CALLBACK HostWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam,
    UINT_PTR id, DWORD_PTR)
{
    if (message == createAdjustmentMessage || message == editAdjustmentMessage)
    {
        if (!dialogOpen)
        {
            dialogOpen = true;
            const auto type = static_cast<uint32_t>(wParam);
            if (message == editAdjustmentMessage)
                EditOnHostThread(window, type, reinterpret_cast<const uint8_t*>(lParam));
            else if (const auto* entry = FindRegistration(type))
                CreateOnHostThread(window, *entry);
            dialogOpen = false;
        }
        return 0;
    }
    if (message == WM_TIMER && wParam == previewTimer && activeEdit && activeEdit->window == window)
    {
        if (activeEdit->armed)
        {
            activeEdit->CancelTimer();
            activeEdit->Apply(activeEdit->pending);
        }
        return 0;
    }
    if (message == WM_NCDESTROY)
        ::RemoveWindowSubclass(window, HostWindowProc, id);
    return ::DefSubclassProc(window, message, wParam, lParam);
}

bool PrepareHostWindow(HWND host)
{
    return createAdjustmentMessage && editAdjustmentMessage && host &&
        ::GetWindowThreadProcessId(host, nullptr) == ::GetCurrentThreadId() &&
        ::SetWindowSubclass(host, HostWindowProc, subclassId, 0);
}

bool HasLayerForCreation()
{
    OwnedInfo controller;
    if (!RetainController(controller))
        return false;
    OwnedInfo layer;
    getLayer(controller.value.object, &layer.value);
    return layer.value.object && layer.value.control;
}

bool HasVtable(const uint8_t* object, const void* expected)
{
    const void* actual = nullptr;
    if (object)
        std::memcpy(&actual, object, sizeof(actual));
    return actual == expected;
}

uint32_t ResolveCommand(RegisteredAdjustment& entry)
{
    auto command = entry.command.load(std::memory_order_relaxed);
    if (!command)
    {
        command = lookupCommand(&entry.token);
        entry.command.store(command, std::memory_order_relaxed);
    }
    return command;
}

RegisteredAdjustment* FindCommand(uint32_t command, bool resolve = false)
{
    if (!command)
        return nullptr;
    const auto entry = std::find_if(std::begin(adjustments), std::end(adjustments), [=](auto& candidate) {
        const auto id = resolve ? ResolveCommand(candidate) : candidate.command.load(std::memory_order_relaxed);
        return id == command;
    });
    return entry == std::end(adjustments) ? nullptr : &*entry;
}

uint32_t GetMenuEventCommand(const void* eventId)
{
    const auto caller = _ReturnAddress();
    const auto command = originalGetMenuEventCommand(eventId);
    if (std::find(menuStatusReturns.begin(), menuStatusReturns.end(), caller) != menuStatusReturns.end())
        if (const auto* entry = FindCommand(command, true); entry && entry->CanCreate())
            return lookupCommand(commandToken);
    return command;
}

bool InvokeAdjustment(const RegisteredAdjustment& entry)
{
    if (!entry.CanCreate() || dialogOpen)
        return false;
    const HWND host = CspPlusHost::GetNativeWindowHandle();
    return host && ::IsWindowEnabled(host) && PrepareHostWindow(host) && HasLayerForCreation() &&
        ::PostMessageW(host, createAdjustmentMessage, entry.adjustment.type, 0);
}

int SendMenuCommand(void* sender, uint32_t command, int mode)
{
    if (const auto* entry = FindCommand(command, bindingDispatchBridged.load(std::memory_order_acquire)))
        return InvokeAdjustment(*entry) ? 1 : 0;
    return originalMenuSendCommand(sender, command, mode);
}

int GetToolbarCommandStatus(void* view, uint32_t command)
{
    if (_ReturnAddress() != toolbarStatusReturn)
        return originalToolbarStatus(view, command);
    const auto* entry = FindCommand(command, true);
    if (!entry)
        return originalToolbarStatus(view, command);

    const HWND host = CspPlusHost::GetNativeWindowHandle();
    const bool available = entry->CanCreate() && host && HasLayerForCreation();
    const int nativeStatus = originalToolbarStatus(view, lookupCommand(commandToken));
    constexpr int enabled = 1;
    return available ? (nativeStatus | enabled) : (nativeStatus & ~enabled);
}

CatalogRow* FindCorrectionGroupEnd(const CatalogRows& rows)
{
    if (!rows.begin || rows.end - rows.begin < static_cast<ptrdiff_t>(NativeCorrectionCommandCount))
        return nullptr;

    std::array<uint32_t, NativeCorrectionCommandCount> commands{};
    for (size_t i = 0; i < commands.size(); ++i)
    {
        commands[i] = lookupCommand(correctionMenuTokens[i]);
        if (!commands[i])
            return nullptr;
    }
    CatalogRow* match = nullptr;
    for (auto* row = rows.begin + commands.size() - 1; row != rows.end; ++row)
    {
        if (row->command != commands.back())
            continue;
        const auto* first = row - (commands.size() - 1);
        if (!std::equal(commands.begin(), commands.end(), first,
                [&](uint32_t command, const CatalogRow& item) {
                    return item.command == command && item.depth == row->depth;
                }))
            continue;
        if (match)
            return nullptr;
        match = row;
    }
    return match;
}

struct CatalogLabel
{
    alignas(void*) std::byte storage[0x30];
    CatalogLabel() { constructCatalogLabel(storage); }
    ~CatalogLabel() { destroyCatalogLabel(storage); }

    bool SetTitle(const AdjustmentLayer& adjustment)
    {
        return WriteTitle(storage, adjustment.Title(CspPlusHost::GetHostLanguage()));
    }
};

void RegisterToolbarCommand(uint32_t command, int depth, uint32_t icon, int flags, const CatalogLabel& label)
{
    ToolbarMetadata existing{};
    if (!toolbarRoot || !*toolbarRoot || !icon || lookupToolbarMetadata(command, &existing))
        return;
    addToolbarItem(*toolbarRoot, command, command, 0, depth, icon, label.storage, flags);
}

void EnsureToolbarCommand(uint32_t command, const CatalogLabel& label)
{
    ToolbarMetadata native{};
    if (lookupToolbarMetadata && lookupToolbarMetadata(lookupCommand(commandToken), &native))
        RegisterToolbarCommand(command, native.depth, native.icon, native.flags, label);
}

void RestoreCorrectionToolbarButton(SharedInfo* bar, int index, uint32_t command, int style,
    int color, int option, const void* title, int flag, int update)
{
    if (const auto* entry = FindCommand(command, true))
    {
        ToolbarMetadata existing{};
        if (!lookupToolbarMetadata(command, &existing))
        {
            CatalogLabel label;
            if (label.SetTitle(entry->adjustment))
                EnsureToolbarCommand(command, label);
        }
    }
    originalRestoreToolbarButton(bar, index, command, style, color, option, title, flag, update);
}

void WrapToolbarRegistration(void* root, uint32_t command, int depth, uint32_t icon, uint32_t resource, int flags)
{
    const auto caller = _ReturnAddress();
    originalWrapToolbarItem(root, command, depth, icon, resource, flags);
    if (caller != nativeIconReturn || root != *toolbarRoot)
        return;

    for (auto& entry : adjustments)
    {
        const auto custom = ResolveCommand(entry);
        if (!custom || custom == command)
            continue;
        CatalogLabel label;
        if (label.SetTitle(entry.adjustment))
            RegisterToolbarCommand(custom, depth, icon, flags, label);
    }
}

void RegisterCatalogCommands(CatalogRows* rows, CatalogRow gradient)
{
    for (auto& entry : adjustments)
    {
        if (!entry.supportsCreation)
            continue;
        const uint32_t command = ResolveCommand(entry);
        if (!command || std::any_of(rows->begin, rows->end,
                [&](const auto& row) { return row.command == command; }))
            continue;

        CatalogLabel label;
        if (!label.SetTitle(entry.adjustment))
            continue;
        EnsureToolbarCommand(command, label);
        catalogAppend(rows, gradient.flags, gradient.depth, gradient.mode, command, label.storage);
        CspPlusHost::Logf("custom_adj", "Registered %s in menu command catalog.", entry.adjustment.commandName);
    }
}

void WrapCatalogAppend(CatalogRows* rows, int flags, int depth, int mode, uint32_t command,
    uint32_t resource, SharedInfo* source)
{
    const auto caller = _ReturnAddress();
    originalCatalogWrapAppend(rows, flags, depth, mode, command, resource, source);
    if (caller == catalogGradientReturn && rows == *catalogRoot)
    {
        const auto* gradient = FindCorrectionGroupEnd(*rows);
        if (gradient && gradient == rows->end - 1)
            RegisterCatalogCommands(rows, *gradient);
    }
}

void ReadCommandCatalog(CatalogRows* output)
{
    auto* rows = *catalogRoot;
    const HWND host = CspPlusHost::GetNativeWindowHandle();
    const bool onHostThread = !host || ::GetWindowThreadProcessId(host, nullptr) == ::GetCurrentThreadId();
    if (rows && rows != output && onHostThread)
    {
        if (const auto* gradient = FindCorrectionGroupEnd(*rows))
            RegisterCatalogCommands(rows, *gradient);
    }

    originalCatalogRead(output);
    if (!output)
        return;

    auto* gradient = FindCorrectionGroupEnd(*output);
    if (!gradient)
        return;
    if (onHostThread && (output == rows || !rows))
    {
        RegisterCatalogCommands(output, *gradient);
        gradient = FindCorrectionGroupEnd(*output);
        if (!gradient)
            return;
    }
    if (output == rows)
        return;

    auto* insert = gradient + 1;
    for (auto& entry : adjustments)
    {
        const auto command = ResolveCommand(entry);
        if (!command)
            continue;
        const auto found = std::find_if(insert, output->end, [&](const auto& row) { return row.command == command; });
        if (found != output->end)
        {
            std::rotate(insert, found, found + 1);
            ++insert;
        }
    }
}

SharedInfo* ReadSubmenu(const void* parent, SharedInfo* output)
{
    auto* result = originalGetSubmenu(parent, output);
    if (!HasVtable(static_cast<const uint8_t*>(parent), menuItemVtable) ||
        !HasVtable(output->object, menuVtable))
        return result;
    const auto count = menuCount(output->object);
    if (count < correctionMenuTokens.size() || count > correctionMenuTokens.size() + std::size(adjustments))
        return result;
    const HWND host = CspPlusHost::GetNativeWindowHandle();
    if (!host || ::GetWindowThreadProcessId(host, nullptr) != ::GetCurrentThreadId())
        return result;

    if (!correctionMenuCommands.back())
    {
        std::array<uint32_t, NativeCorrectionCommandCount> commands{};
        for (size_t i = 0; i < correctionMenuTokens.size(); ++i)
        {
            commands[i] = lookupCommand(correctionMenuTokens[i]);
            if (!commands[i])
                return result;
        }
        correctionMenuCommands = commands;
    }

    OwnedInfo nativeItem;
    for (size_t i = 0; i < correctionMenuCommands.size(); ++i)
    {
        OwnedInfo item;
        menuGetItem(output->object, &item.value, static_cast<int>(i));
        if (!HasVtable(item.value.object, menuItemVtable) ||
            menuGetCommand(item.value.object) != correctionMenuCommands[i])
            return result;
        if (i + 1 == correctionMenuCommands.size())
            std::swap(item.value, nativeItem.value);
    }
    std::vector<const RegisteredAdjustment*> present;
    present.reserve(adjustments.size());
    for (size_t i = correctionMenuCommands.size(); i < count; ++i)
    {
        OwnedInfo item;
        menuGetItem(output->object, &item.value, static_cast<int>(i));
        if (!HasVtable(item.value.object, menuItemVtable))
            return result;
        const auto* entry = FindCommand(menuGetCommand(item.value.object));
        if (!entry || std::find(present.begin(), present.end(), entry) != present.end())
            return result;
        present.push_back(entry);
    }

    constexpr size_t labelField = 0x10;
    for (auto& entry : adjustments)
    {
        if (!entry.CanCreate() || std::find(present.begin(), present.end(), &entry) != present.end())
            continue;
        const auto command = ResolveCommand(entry);
        if (!command || std::find(correctionMenuCommands.begin(), correctionMenuCommands.end(),
                command) != correctionMenuCommands.end())
            break;

        const auto& adjustment = entry.adjustment;
        const wchar_t* localized = adjustment.menuLabelId
            ? CspPlusStrings::Get(adjustment.menuLabelId, nullptr)
            : nullptr;
        const wchar_t* text = (localized && *localized)
            ? localized
            : adjustment.Title(CspPlusHost::GetHostLanguage());
        OwnedInfo customItem;
        menuMakeItem(&customItem.value, 0, nativeItem.value.object + labelField, command);
        if (!HasVtable(customItem.value.object, menuItemVtable) ||
            !WriteTitle(customItem.value.object + labelField, text))
            break;

        auto transferred = customItem.value;
        customItem.value = {};
        menuAppend(output->object, &transferred);
        CspPlusHost::Logf("custom_adj", "Appended %s to native correction menu.", adjustment.commandName);
    }
    return result;
}

bool InstallNativeMenu()
{
    void* readSubmenu = ResolveAddr("CustomAdjustment_MenuGetSubmenu");
    void* sendCommand = ResolveAddr("CustomAdjustment_MenuSendCommand");
    void* getEventCommand = ResolveAddr("CustomAdjustment_MenuGetEventCommand");
    menuCount = reinterpret_cast<MenuCount>(ResolveAddr("CustomAdjustment_MenuItemCount"));
    menuGetItem = reinterpret_cast<MenuGetItem>(ResolveAddr("CustomAdjustment_MenuGetItem"));
    menuGetCommand = reinterpret_cast<MenuGetCommand>(ResolveAddr("CustomAdjustment_MenuGetCommand"));
    menuMakeItem = reinterpret_cast<MenuMakeItem>(ResolveAddr("CustomAdjustment_MenuMakeItem"));
    menuAppend = reinterpret_cast<MenuAppend>(ResolveAddr("CustomAdjustment_MenuAppendItem"));
    menuResizeLabel = reinterpret_cast<MenuResizeLabel>(ResolveAddr("CustomAdjustment_MenuResizeLabel"));
    layerNameVtable = ResolveAddr("CustomAdjustment_LayerNameVtable");

    const int64_t profLayerNameOff = CspPlusAddresses::GetModuleIntConst(kModuleName, "layerNameOffset", 0);
    if (profLayerNameOff > 0 && (profLayerNameOff % static_cast<int64_t>(sizeof(void*))) == 0)
    {
        layerNameOffset = static_cast<uint32_t>(profLayerNameOff);
    }
    else if (const auto* nameSite = static_cast<const uint8_t*>(ResolveAddr("CustomAdjustment_LayerNameSite")))
    {
        int32_t displacement = 0;
        if (CspPlusHooks::TryGetValue(nameSite + 3, &displacement) &&
            displacement > 0 && displacement % static_cast<int32_t>(sizeof(void*)) == 0)
        {
            layerNameOffset = static_cast<uint32_t>(displacement);
        }
    }

    menuVtable = ResolveAddr("CustomAdjustment_MenuVtable");
    menuItemVtable = ResolveAddr("CustomAdjustment_MenuItemVtable");
    if (!readSubmenu || !sendCommand || !getEventCommand || !menuCount || !menuGetItem || !menuGetCommand ||
        !menuMakeItem || !menuAppend || !menuResizeLabel || !menuVtable || !menuItemVtable)
        return false;

    for (size_t i = 0; i < correctionMenuTokens.size(); ++i)
    {
        const auto key = "CustomAdjustment_MenuToken_" + std::to_string(i);
        correctionMenuTokens[i] = ResolveAddr(key.c_str());
        if (!correctionMenuTokens[i])
            return false;
    }

    for (size_t i = 0; i < menuStatusReturns.size(); ++i)
    {
        const auto key = "CustomAdjustment_MenuStatusReturn_" + std::to_string(i);
        menuStatusReturns[i] = ResolveAddr(key.c_str());
        if (!menuStatusReturns[i])
            return false;
    }

    if (!CspPlusHooks::Hook(getEventCommand, reinterpret_cast<void*>(GetMenuEventCommand),
            reinterpret_cast<void**>(&originalGetMenuEventCommand), CspPlus::HookReg::R11) ||
        !CspPlusHooks::Hook(sendCommand, reinterpret_cast<void*>(SendMenuCommand),
            reinterpret_cast<void**>(&originalMenuSendCommand), CspPlus::HookReg::R11) ||
        !CspPlusHooks::Hook(readSubmenu, reinterpret_cast<void*>(ReadSubmenu),
            reinterpret_cast<void**>(&originalGetSubmenu), CspPlus::HookReg::R11))
    {
        CspPlusHost::Log("custom_adj", "WARN: unable to install native menu hooks.");
        return false;
    }
    return true;
}

void InstallCommandBindings()
{
    auto* commandNamespace = static_cast<const char*>(ResolveAddr("CustomAdjustment_BindingNamespace"));
    void* dispatch = ResolveAddr("CustomAdjustment_BindingDispatch");
    void* iconWrapper = ResolveAddr("CustomAdjustment_BindingIconWrapper");
    auto* iconRoot = static_cast<void* const*>(ResolveAddr("CustomAdjustment_BindingIconRoot"));
    const auto metadataLookup = reinterpret_cast<LookupToolbarMetadata>(
        ResolveAddr("CustomAdjustment_BindingToolbarMetadata"));
    const auto iconAdd = reinterpret_cast<AddToolbarItem>(ResolveAddr("CustomAdjustment_BindingIconAdd"));
    const auto* iconReturn = ResolveAddr("CustomAdjustment_BindingNativeIconReturn");
    if (!commandNamespace || !dispatch || !iconWrapper || !iconRoot || !metadataLookup || !iconAdd || !iconReturn)
        return;

    // BindingDispatch is owned exclusively by CspPlusMenu::HookExecute, which forwards
    // custom adjustment commands via CspPlusModules::TryDispatchCustomAdjustmentCommand.
    bindingDispatchBridged.store(true, std::memory_order_release);
    toolbarRoot = iconRoot;
    lookupToolbarMetadata = metadataLookup;
    addToolbarItem = iconAdd;
    nativeIconReturn = iconReturn;
    if (!CspPlusHooks::Hook(iconWrapper, reinterpret_cast<void*>(WrapToolbarRegistration),
            reinterpret_cast<void**>(&originalWrapToolbarItem), CspPlus::HookReg::R11))
        CspPlusHost::Log("custom_adj", "WARN: command bar registration deferred until catalog read.");

    void* status = ResolveAddr("CustomAdjustment_BindingToolbarStatus");
    toolbarStatusReturn = ResolveAddr("CustomAdjustment_BindingToolbarStatusReturn");
    if (status && toolbarStatusReturn &&
        !CspPlusHooks::Hook(status, reinterpret_cast<void*>(GetToolbarCommandStatus),
            reinterpret_cast<void**>(&originalToolbarStatus), CspPlus::HookReg::R11))
        CspPlusHost::Log("custom_adj", "WARN: unable to enable command bar button status.");

    void* restore = ResolveAddr("CustomAdjustment_BindingToolbarRestore");
    if (restore && !CspPlusHooks::Hook(restore, reinterpret_cast<void*>(RestoreCorrectionToolbarButton),
            reinterpret_cast<void**>(&originalRestoreToolbarButton), CspPlus::HookReg::R11))
        CspPlusHost::Log("custom_adj", "WARN: unable to prepare saved command bar buttons.");
}

void InstallCommandCatalog()
{
    void* read = ResolveAddr("CustomAdjustment_CatalogRead");
    void* appendWrapper = ResolveAddr("CustomAdjustment_CatalogWrapAppend");
    catalogRoot = static_cast<CatalogRows* const*>(ResolveAddr("CustomAdjustment_CatalogRoot"));
    catalogGradientReturn = ResolveAddr("CustomAdjustment_CatalogGradientReturn");
    catalogAppend = reinterpret_cast<CatalogAppend>(ResolveAddr("CustomAdjustment_CatalogAppend"));
    constructCatalogLabel = reinterpret_cast<ConstructLabel>(ResolveAddr("CustomAdjustment_CatalogLabelConstruct"));
    destroyCatalogLabel = reinterpret_cast<DestroyLabel>(ResolveAddr("CustomAdjustment_CatalogLabelDestroy"));
    if (!read || !appendWrapper || !catalogRoot || !catalogGradientReturn || !catalogAppend ||
        !constructCatalogLabel || !destroyCatalogLabel)
        return;
    InstallCommandBindings();

    if (!CspPlusHooks::Hook(read, reinterpret_cast<void*>(ReadCommandCatalog),
            reinterpret_cast<void**>(&originalCatalogRead), CspPlus::HookReg::R11))
    {
        CspPlusHost::Log("custom_adj", "WARN: unable to extend menu command lists.");
        return;
    }
    if (!CspPlusHooks::Hook(appendWrapper, reinterpret_cast<void*>(WrapCatalogAppend),
            reinterpret_cast<void**>(&originalCatalogWrapAppend), CspPlus::HookReg::R11))
        CspPlusHost::Log("custom_adj", "WARN: command registration deferred until first list read.");
}

struct PreviewCheckboxState
{
    SetPreviewEnabled setEnabled;
    bool lastChecked = true;
    bool initializing = false;
};

LRESULT CALLBACK PreviewCheckboxSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
    UINT_PTR id, DWORD_PTR refData)
{
    auto* state = reinterpret_cast<PreviewCheckboxState*>(refData);
    if (msg == WM_NCDESTROY)
    {
        ::RemoveWindowSubclass(hwnd, PreviewCheckboxSubclassProc, id);
        delete state;
        return ::DefSubclassProc(hwnd, msg, wp, lp);
    }

    const LRESULT res = ::DefSubclassProc(hwnd, msg, wp, lp);
    if (state && !state->initializing && (msg == BM_SETCHECK || msg == BM_CLICK || msg == WM_LBUTTONUP || msg == WM_KEYUP))
    {
        const bool checked = (::SendMessageW(hwnd, BM_GETCHECK, 0, 0) == BST_CHECKED);
        if (checked != state->lastChecked)
        {
            state->lastChecked = checked;
            if (state->setEnabled)
                state->setEnabled(checked);
        }
    }
    return res;
}

bool ProviderAvailable() noexcept { return Available(); }
bool ProviderTryDispatch(uint32_t cmdId) noexcept { return TryDispatchCommand(cmdId); }
bool ProviderCanCreate(uint32_t typeId) noexcept { return CanCreateByType(typeId); }
bool ProviderCreate(uint32_t typeId) noexcept { return CreateByType(typeId); }
bool ProviderTrackMouse(const MSG* msg) noexcept { return msg && TrackCanvasMouse(*msg); }

bool ModuleInit() noexcept
{
    OklabAdjustments::RegisterAll();
    Install();
    return Available();
}

void ModuleShutdown() noexcept
{
    Shutdown();
}

bool ModuleIsAvailable() noexcept { return Available(); }
bool ModuleIsActive() noexcept { return Available(); }
} // namespace

void BindPreviewCheckbox(HWND checkboxHwnd, const SetPreviewEnabled& setEnabled)
{
    if (!checkboxHwnd || !::IsWindow(checkboxHwnd))
        return;
    UnbindPreviewCheckbox(checkboxHwnd);

    auto* state = new PreviewCheckboxState{setEnabled, true, true};
    if (!::SetWindowSubclass(checkboxHwnd, PreviewCheckboxSubclassProc, kPreviewCheckboxSubclassId,
            reinterpret_cast<DWORD_PTR>(state)))
    {
        delete state;
        return;
    }
    ::SendMessageW(checkboxHwnd, BM_SETCHECK, BST_CHECKED, 0);
    state->lastChecked = true;
    state->initializing = false;
}

void UnbindPreviewCheckbox(HWND checkboxHwnd)
{
    if (!checkboxHwnd || !::IsWindow(checkboxHwnd))
        return;
    DWORD_PTR raw = 0;
    if (::GetWindowSubclass(checkboxHwnd, PreviewCheckboxSubclassProc, kPreviewCheckboxSubclassId, &raw))
    {
        ::RemoveWindowSubclass(checkboxHwnd, PreviewCheckboxSubclassProc, kPreviewCheckboxSubclassId);
        delete reinterpret_cast<PreviewCheckboxState*>(raw);
    }
}

bool TrackCanvasMouse(const MSG& message)
{
    if (!activeCanvas || message.message != WM_MOUSEMOVE)
        return false;
    activeCanvas->motion = &message;
    ::DispatchMessageW(&message);
    activeCanvas->motion = nullptr;
    return true;
}

bool CanSampleCanvas() { return activeCanvas != nullptr; }

bool RequestCanvasSample(const MSG& message)
{
    const auto sample = activeSample.load(std::memory_order_acquire);
    if (!sample || !activeEdit || !activeCanvas)
        return false;

    POINT screen = message.pt;
    const auto& canvas = *activeCanvas;
    const auto viewUnderPointer = [&] {
        return canvas.reference.value.object && ::IsWindow(canvas.window) && canvas.hitWindow &&
            ::WindowFromPoint(screen) == canvas.hitWindow;
    };
    if (!viewUnderPointer())
    {
        MSG motion = message;
        motion.message = WM_MOUSEMOVE;
        motion.wParam &= ~WPARAM(MK_LBUTTON);
        TrackCanvasMouse(motion);
        if (!viewUnderPointer())
            return false;
    }
    if (!::ScreenToClient(canvas.window, &screen))
        return false;
    RECT client{};
    if (!::GetClientRect(canvas.window, &client) || !::PtInRect(&client, screen))
        return false;
    double point[2]{screen.x + canvas.offset[0], screen.y + canvas.offset[1]};
    double mapped[2]{};
    auto argument = canvas.reference.value;
    Retain(argument);
    CustomAdjCanvasCoords::Convert(mapped, &argument, point);
    if (!std::isfinite(mapped[0]) || !std::isfinite(mapped[1]) ||
        mapped[0] < 0.0 || mapped[1] < 0.0 || mapped[0] >= sample->width || mapped[1] >= sample->height)
        return false;
    sample->Request(static_cast<int>(mapped[0]), static_cast<int>(mapped[1]));
    activeEdit->Notify();
    return true;
}

bool ReadCanvasSample(std::optional<SourceColor>& color)
{
    const auto sample = activeSample.load(std::memory_order_acquire);
    return sample && sample->Read(color);
}

void CancelCanvasSample()
{
    if (const auto sample = activeSample.load(std::memory_order_acquire))
        sample->Cancel();
}

void Register(const AdjustmentLayer& adjustment, bool supportsCreation, CreationGate gate)
{
    adjustments.emplace_back(adjustment, supportsCreation, gate);
}

bool Available()
{
    return installed.load(std::memory_order_acquire);
}

bool TryDispatchCommand(uint32_t command)
{
    if (!installed.load(std::memory_order_acquire) || !bindingDispatchBridged.load(std::memory_order_acquire))
        return false;
    if (const auto* entry = FindCommand(command, true))
        return InvokeAdjustment(*entry);
    return false;
}

bool CanCreateByType(uint32_t type)
{
    if (!installed.load(std::memory_order_acquire))
        return false;
    const auto* entry = FindRegistration(type);
    const HWND host = CspPlusHost::GetNativeWindowHandle();
    return entry && entry->CanCreate() && host && HasLayerForCreation();
}

bool CreateByType(uint32_t type)
{
    if (!installed.load(std::memory_order_acquire))
        return false;
    const auto* entry = FindRegistration(type);
    return entry && InvokeAdjustment(*entry);
}

void Install()
{
    installed.store(false, std::memory_order_release);
    bindingDispatchBridged.store(false, std::memory_order_release);
    if (adjustments.empty() || !ValidateRegistry())
        return;

    if (CspPlusAddresses::IsStageBlocked("channelA.oklab", 3u))
    {
        CspPlusHost::Log("custom_adj", "Skipped: blocked by SafeMode.");
        return;
    }
    if (!CspPlusAddresses::HasVerifiedModule(kModuleName))
    {
        CspPlusHost::Logf("custom_adj", "Skipped: Profile v2 module '%s' not verified on current host.", kModuleName);
        return;
    }

    CspPlusAddresses::EnterStage("channelA.oklab");

    if (const auto* commandNamespace = static_cast<const char*>(ResolveAddr("CustomAdjustment_BindingNamespace")))
    {
        for (auto& entry : adjustments)
            entry.token.nameSpace = commandNamespace;
    }

    void* factory = ResolveAddr("CustomAdjustment_Factory");
    expectedVtable = ResolveAddr("CustomAdjustment_InfoVtable");
    createReturn = ResolveAddr("CustomAdjustment_CreateReturn");
    commandToken = ResolveAddr("CustomAdjustment_CommandToken");
    lookupCommand = reinterpret_cast<Lookup>(ResolveAddr("CustomAdjustment_CommandLookup"));
    dispatchCommand = reinterpret_cast<Dispatch>(ResolveAddr("CustomAdjustment_CommandDispatch"));
    dispatchUndo = reinterpret_cast<Dispatch>(ResolveAddr("CustomAdjustment_UndoDispatch"));
    undoToken = ResolveAddr("CustomAdjustment_UndoToken");
    void* queryType = ResolveAddr("CustomAdjustment_QueryType");
    paletteTypeReturn = ResolveAddr("CustomAdjustment_PaletteTypeReturn");
    dialogTypeReturn = ResolveAddr("CustomAdjustment_DialogTypeReturn");
    getToolManager = reinterpret_cast<GetToolManager>(ResolveAddr("CustomAdjustment_DialogGetToolManager"));
    beginCanvasNavigation = reinterpret_cast<BeginCanvasNavigation>(ResolveAddr("CustomAdjustment_DialogBeginCanvas"));
    endCanvasNavigation = reinterpret_cast<EndCanvasNavigation>(ResolveAddr("CustomAdjustment_DialogEndCanvas"));
    beginModalMode = reinterpret_cast<BeginModalMode>(ResolveAddr("CustomAdjustment_DialogBeginModal"));
    endModalMode = reinterpret_cast<EndModalMode>(ResolveAddr("CustomAdjustment_DialogEndModal"));
    setStreams = reinterpret_cast<SetStreams>(ResolveAddr("CustomAdjustment_SetStreams"));
    setRender = reinterpret_cast<SetRender>(ResolveAddr("CustomAdjustment_SetRender"));
    renderRows = reinterpret_cast<RenderRows>(ResolveAddr("CustomAdjustment_RenderRows"));
    getFormat = reinterpret_cast<GetFormat>(ResolveAddr("CustomAdjustment_GetFormat"));
    read32 = reinterpret_cast<Read32>(ResolveAddr("CustomAdjustment_Read32"));
    write32 = reinterpret_cast<Write32>(ResolveAddr("CustomAdjustment_Write32"));
    getLayer = reinterpret_cast<GetLayer>(ResolveAddr("CustomAdjustment_GetLayer"));
    getLayerProperty = reinterpret_cast<GetLayerProperty>(ResolveAddr("CustomAdjustment_GetLayerProperty"));
    createUndo = reinterpret_cast<CreateUndo>(ResolveAddr("CustomAdjustment_CreateUndo"));
    submitUndo = reinterpret_cast<SubmitUndo>(ResolveAddr("CustomAdjustment_SubmitUndo"));
    notifyChange = reinterpret_cast<NotifyChange>(ResolveAddr("CustomAdjustment_NotifyChange"));
    controllerRoot = ResolveAddr("CustomAdjustment_ControllerRoot");
    if (!factory || !expectedVtable || !createReturn || !commandToken || !lookupCommand || !dispatchCommand ||
        !dispatchUndo || !undoToken || !queryType || !paletteTypeReturn || !dialogTypeReturn ||
        !setStreams || !setRender || !renderRows || !getFormat || !read32 || !write32 || !getLayer ||
        !getLayerProperty || !createUndo || !submitUndo || !notifyChange || !controllerRoot)
    {
        CspPlusHost::Log("custom_adj", "WARN: missing required Profile v2 custom adjustment addresses.");
        return;
    }

    const UINT createMessage = ::RegisterWindowMessageW(L"CSPPlus.CustomAdjustment.Create");
    const UINT editMessage = ::RegisterWindowMessageW(L"CSPPlus.CustomAdjustment.Edit");
    if (!createMessage || !editMessage || !CspPlusHooks::Hook(factory, reinterpret_cast<void*>(BuildInfo),
            reinterpret_cast<void**>(&originalFactory), CspPlus::HookReg::R11))
    {
        CspPlusHost::Log("custom_adj", "WARN: unable to install custom adjustment layer factory hook.");
        return;
    }
    createAdjustmentMessage = createMessage;
    editAdjustmentMessage = editMessage;
    if (!CspPlusHooks::Hook(queryType, reinterpret_cast<void*>(QueryLayerType),
            reinterpret_cast<void**>(&originalQueryType), CspPlus::HookReg::R11))
        CspPlusHost::Log("custom_adj", "WARN: unable to install thumbnail editing hook.");
    if (InstallNativeMenu())
        InstallCommandCatalog();
    CustomAdjCanvasCoords::Init();
    installed.store(true, std::memory_order_release);
    CspPlusAddresses::SetModuleStatus(kModuleName, 1u);
    CspPlusHost::Logf("custom_adj",
        "Framework ready (registered=%zu, menu=%d, catalog=%d, bindings=%d).",
        adjustments.size(), originalGetSubmenu ? 1 : 0, originalCatalogRead ? 1 : 0,
        bindingDispatchBridged.load(std::memory_order_acquire) ? 1 : 0);
}

void Shutdown()
{
    installed.store(false, std::memory_order_release);
    bindingDispatchBridged.store(false, std::memory_order_release);
    activeCanvas = nullptr;
    CustomAdjCanvasCoords::SetObserver(nullptr);
    activeSample.store(std::shared_ptr<SourceSample>{}, std::memory_order_release);
}

bool RegisterModule() noexcept
{
    CspPlus::CustomAdjustmentProvider provider{};
    provider.available = ProviderAvailable;
    provider.tryDispatchCommand = ProviderTryDispatch;
    provider.canCreateByType = ProviderCanCreate;
    provider.createByType = ProviderCreate;
    provider.trackCanvasMouse = ProviderTrackMouse;
    CspPlusModules::RegisterCustomAdjustmentProvider(provider);

    CspPlus::ModuleDescriptor desc{};
    desc.name = "channelC.customAdj";
    desc.tier = 3u;
    desc.featureBit = 0u;
    desc.initFn = ModuleInit;
    desc.shutdownFn = ModuleShutdown;
    desc.isAvailableFn = ModuleIsAvailable;
    desc.isActiveFn = ModuleIsActive;
    desc.setEnabledFn = nullptr;
    return CspPlusModules::RegisterModule(desc);
}

} // namespace CustomAdjustmentLayer
