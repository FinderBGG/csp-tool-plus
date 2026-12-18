#pragma once
#include "NativeDocumentAccess.h"
#include <array>

namespace BrushLabDocumentProbe {
inline constexpr size_t MaxDocuments=32;
inline constexpr size_t ReadTailCapacity=16;
struct ReadObservation {uintptr_t address{};size_t bytes{};bool succeeded{};};
// Pure values only. Pair fields are numeric observations, never owned Ref
// handles or permission to access native objects after Execute returns.
struct Report {
    BrushLabNativeDocuments::DocumentListObservations documentLists{};
    bool captureAttempted{},validateAttempted{},valuesCopied{},clearAttempted{};
    bool cleanupComplete{},retainDomain{};
    BrushLabNativeDocuments::ReadResult capture{BrushLabNativeDocuments::ReadResult::Inactive};
    BrushLabNativeDocuments::ReadResult validate{BrushLabNativeDocuments::ReadResult::Inactive};
    BrushLabNativeDocuments::Result invalidate{BrushLabNativeDocuments::Result::Closed};
    BrushLabNativeDocuments::Result drain{BrushLabNativeDocuments::Result::Closed};
    BrushLabNativeDocuments::Result close{BrushLabNativeDocuments::Result::Closed};
    uintptr_t root{},backend{}; DWORD process{},owner{}; uint64_t creation{};
    BrushLabNativeDocuments::Pair window{},sash{};
    BrushLabNativeDocuments::Box screen{},client{};
    int32_t clientScreenX{},clientScreenY{};
    uint64_t observedQpc{},beganQpc{},captureReturnedQpc{},validateReturnedQpc{},clearReturnedQpc{},endedQpc{};
    uint64_t selectedCanvas{},selectedProject{};
    size_t count{},active{SIZE_MAX},bytesRead{},viewsRead{};
    std::array<BrushLabNativeDocuments::Document,MaxDocuments> documents{};
    BrushLabNativeDocuments::ViewMetricsReport viewMetrics{};
    BrushLabNativeDocuments::RefStats before{},afterCapture{},beforeClear{},afterClear{},afterCleanup{};
    // Run's local access wrapper only: no read bytes, document text or extra
    // native reads. Execute with a caller-provided Reader leaves these zero.
    uint64_t readCalls{},observeCalls{};bool lastObserveSucceeded{};
    size_t readTailCount{};std::array<ReadObservation,ReadTailCapacity> readTail{};
};
namespace detail {
// refs must be initialized on this owner and dedicated to this probe. The
// actual Reader is used; no result injection. Always clears its local Snapshot
// before Invalidate/Drain/Close. False may mean capture, validate or cleanup
// failure; inspect the separate fields. retainDomain prohibits destruction or
// reuse of the refs storage. The caller must reject reentry and busy host work.
bool Execute(BrushLabNativeDocuments::OwnerRefs&,
             BrushLabNativeDocuments::Reader&,uintptr_t root,Report&) noexcept;
}
// Runtime must provide actual same-lifetime EXE/DLL hashes and reject all known
// input/capture/drawing work before calling. This API installs no hooks, does
// not stop input, and does not select documents or assert pixel submission.
bool Run(const BrushLabNativeDocuments::HostImage&,HWND root,
         const wchar_t* outputDirectory,const char* actualDllSha) noexcept;
void StatusText(wchar_t*,size_t) noexcept;
}
