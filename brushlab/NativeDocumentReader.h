#pragma once
#include "NativeDocumentRefs.h"
#include "DocumentListBounds.h"
#include <array>
#include <vector>

namespace BrushLabNativeDocuments {
struct Box { int32_t left{},top{},right{},bottom{}; };
struct WindowInfo { uintptr_t hwnd{}; Box screen{}; bool visible{}; };
struct RootObservation {
    uintptr_t root{},backend{}; DWORD process{},owner{}; uint64_t creation{};
    Box screen{},client{}; int32_t clientScreenX{},clientScreenY{};
    uint64_t observedQpc{};
    std::vector<WindowInfo> canvases;
};
// These callbacks perform bounded local reads and fresh Win32 observations.
// They must never pump messages or execute a native getter/selection command.
struct ReaderAccess {
    void* context{}; uintptr_t base{}; size_t imageSize{};
    bool (*read)(void*,uintptr_t,void*,size_t) noexcept{};
    bool (*observe)(void*,uintptr_t,RootObservation&) noexcept{};
};
enum class ReadResult { Ok, Busy, WrongOwner, Root, Range, Memory, Type, Structure,
    Capacity, Ownership, Changed, Unsupported, Ambiguous, Inactive };
enum class GeometryState : uint32_t { Unknown, Available, Empty, Clipped, Malformed };
enum class ViewMetricsState : uint32_t { Unavailable, Available, Changed };
enum class ViewMetricsIssue : uint32_t { NotAttempted, None, KeyUninitialized, MissingKey,
    InvalidValue, ReadFailure, MappingChanged, ClockUnavailable };
// Diagnostic values only; numeric identities confer no post-Clear access.
// Percent semantics are statically established for the exact host profile.
// Rotation is deliberately raw: its unit/sign have not been live-validated.
struct ViewMetrics {
    ViewMetricsState state{ViewMetricsState::Unavailable};
    ViewMetricsIssue issue{ViewMetricsIssue::NotAttempted};
    ReadResult detail{ReadResult::Inactive};
    uintptr_t hwnd{};Pair canvasView{},canvas{},project{};uint32_t tabKey{};
    double zoomPercent{},rotationRaw{};
    uint64_t beganQpc{},copiedQpc{},verifiedQpc{};
};
struct ViewMetricsReport {
    bool attempted{};ReadResult mapping{ReadResult::Inactive};
    size_t count{};uint64_t beganQpc{},endedQpc{},qpcFrequency{};
    std::array<ViewMetrics,32> documents{};
};
struct Document {
    uint32_t tabKey{},instanceId{},factoryId{};
    uintptr_t hwnd{},container{},tabbar{},registryNode{},weakCanvasSlot{};
    Pair item{},workView{},canvasView{},canvas{},project{},rootLayer{},selectedLayer{},uxAdaptor{},uxRoot{},surface{};
    Box tabScreen{},closeScreen{};
    // Local boxes are exact observed values, including inverted coordinates.
    // Screen boxes are usable only when the corresponding state is Available.
    // Missing click geometry does not make a successfully held model disappear.
    Box tabLocal{},closeLocal{};
    GeometryState tabGeometry{GeometryState::Unknown},closeGeometry{GeometryState::Unknown};
    bool tabHitEligible{};
};
class Reader;class ReaderState;
class Snapshot {
    friend class Reader;
    friend class ReaderState;
    struct Watch {uintptr_t address{};uint32_t size{};std::array<uint8_t,64> bytes{};};
    std::vector<Ref> held_;
    std::vector<Watch> watches_;
public:
    RootObservation root;
    Pair window{},sash{};
    std::vector<Document> documents;
    size_t active{};
    uint64_t selectedCanvas{},selectedProject{};
    size_t bytesRead{},viewsRead{};
    bool valid{};
    Snapshot()=default;
    Snapshot(const Snapshot&)=delete;Snapshot& operator=(const Snapshot&)=delete;
    Snapshot(Snapshot&&) noexcept;Snapshot& operator=(Snapshot&&) noexcept;
    ~Snapshot() noexcept { Clear(); }
    // Call on the owner before invalidating OwnerRefs. Wrong-thread Ref cleanup
    // is only queued by OwnerRefs and still requires owner Collect/Drain.
    void Clear() noexcept;
};
// Snapshot construction is owner-only. Full native-tree work is never done in
// the low-level mouse hook. Snapshots are provisional until Validate succeeds.
class Reader {
    OwnerRefs& refs_;ReaderAccess access_;
public:
    Reader(OwnerRefs& refs,ReaderAccess access) noexcept:refs_(refs),access_(access){}
    ReadResult Capture(uintptr_t root,Snapshot& output,DocumentListObservations* lists=nullptr) noexcept;
    // An owner-side failure invalidates geometry. Wrong-owner calls never
    // mutate the snapshot, and Hit rejects that thread. Clear before recapture.
    ReadResult Validate(Snapshot&) noexcept;
    // Explicit, idle-owner diagnostic only. Uses already-held references and
    // separate local watches. Does not add any watch to the route Snapshot,
    // acquire references, pump messages, or invoke native getters. Missing or
    // changed metrics are separate from the existing identity validation.
    void ReadViewMetrics(Snapshot&,ViewMetricsReport&) noexcept;
    // Geometry is an additional scope, not identity. Returns no target for a
    // close child, ambiguous/overlapping tabs or invalid snapshot. Any unknown
    // or malformed geometry rejects the entire hit query (including another
    // tab), because its close region cannot be excluded reliably. This is only
    // a geometric query; the owner must Validate before any delivery. Snapshot
    // itself is owner-only, not a concurrently mutable low-level hook payload.
    static bool Hit(const Snapshot&,int32_t x,int32_t y,size_t& index) noexcept;
};
}
