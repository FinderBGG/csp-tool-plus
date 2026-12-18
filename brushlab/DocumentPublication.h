#pragma once
#include "NativeDocumentAccess.h"
#include "DocumentRoute.h"
#include <array>
#include <atomic>

namespace BrushLabDocumentPublication {
namespace Native=BrushLabNativeDocuments;
namespace Route=BrushLabDocumentRoute;
using Generation=uint64_t;
inline constexpr size_t MaxGenerations=64;
enum class Checkpoint : uint32_t { None, OwnerIdle, BeforeOwnerDispatch, AfterOuterReturn };
struct OwnerBoundary {
    // Supplied from actual adapter scopes, not inferred from enabled/RequestStop.
    Checkpoint checkpoint{Checkpoint::None};
    uint32_t mouseBridgeDepth{},coreCallbackDepth{},nativeUpDepth{};
    uint64_t nativeObserversInFlight{},nativeInputsInFlight{};
};
enum class Code : uint32_t { Ok, WrongOwner, NotInitialized, Busy, UnsafeBoundary,
    Identity, Pin, Capacity, Access, References, Capture, Validate, Revoked,
    UnknownGeneration, Deferred, Quarantined, Retired, NoHit, NoMatch };
enum class Cause : uint32_t { None, Explicit, Superseded, NativeChanged, RootEnded, Quarantine };
struct TargetObservation {
    Generation previous{},current{};uint64_t rootEpoch{},capturedQpc{};
    uint32_t previousIndex{Route::NoTarget},currentIndex{Route::NoTarget};
    bool identityMatched{},active{};
};
struct Status {
    Code code{Code::NotInitialized};Native::ReadResult read{Native::ReadResult::Inactive};
    Native::Result references{Native::Result::Closed};Native::AccessResult access{Native::AccessResult::Inactive};
    Native::RefStats stats{};Generation generation{};size_t slotsUsed{};
    uint64_t readers{};Cause revoked{Cause::None};bool retired{},retirementRequested{},disabled{};
};
struct Domain;
class Manager;
class Lease {
    friend class Manager;Domain* domain_{};
    explicit Lease(Domain*) noexcept;
public:
    Lease() noexcept=default;~Lease() noexcept;
    Lease(const Lease&)=delete;Lease& operator=(const Lease&)=delete;
    Lease(Lease&&) noexcept;Lease& operator=(Lease&&) noexcept;
    // Only immutable numbers. Null after revocation. Never a native pointer lease
    // for use by LL. Native refs remain owner-managed until this reader leaves.
    const Route::Publication* Get() const noexcept;
    bool Current() const noexcept {return Get()!=nullptr;}
    void Reset() noexcept;
};
class Manager {
    std::array<Domain*,MaxGenerations> domains_{};size_t used_{};Generation nextGeneration_{};
    std::atomic<Domain*> current_{nullptr};std::atomic<bool> disabled_{false};
    std::atomic_flag operation_=ATOMIC_FLAG_INIT;
    Native::HostImage image_{};BrushLabDocumentRouteGate::Host host_{};
    DWORD owner_{};uint64_t rootEpoch_{},invalidationSerial_{};bool initialized_{};
#ifdef BRUSHLAB_DOCUMENT_PUBLICATION_TESTING
    bool fixture_{};Native::ReaderAccess fixtureAccess_{};Native::NativeFunctions fixtureFunctions_{};
#endif
    bool Owner() const noexcept;Domain* Find(Generation) const noexcept;
    Code Check(const OwnerBoundary&,bool nativeOperation) const noexcept;
    Code Validate(Domain&,const OwnerBoundary&) noexcept;
    Code Cleanup(Domain&,const OwnerBoundary&) noexcept;
    void Revoke(Domain&,Cause) noexcept;void Poison() noexcept;
public:
    Manager() noexcept=default;Manager(const Manager&)=delete;Manager& operator=(const Manager&)=delete;
    // Stable process-lifetime manager. Domains are bounded, never reused/deleted.
    // Destruction does NOT invoke native releases. Caller must retain this object
    // and module while callbacks/leases exist; shutdown is explicit owner work.
    ~Manager() noexcept=default;
    Code Initialize(const Native::HostImage&,HWND root,uint64_t rootEpoch) noexcept;
    Code CaptureAndPublish(const OwnerBoundary&,Generation& output) noexcept;
    Lease BorrowPublished() const noexcept; // no native calls, locks, allocation or waits
    const Route::Publication* ReadOwnerPublication(Generation) const noexcept;
    Code ValidateOwner(Generation,const OwnerBoundary&) noexcept;
    Code HitOwner(Generation,int32_t x,int32_t y,uint32_t& index,const OwnerBoundary&) noexcept;
    Code ValidateAndHitOwner(Generation,int32_t x,int32_t y,uint32_t& index,const OwnerBoundary&) noexcept;
    Code ValidateAndHitPairOwner(Generation,int32_t x1,int32_t y1,int32_t x2,int32_t y2,
                                 uint32_t& index1,uint32_t& index2,const OwnerBoundary&) noexcept;
    Code CompareTargetOwner(Generation oldGeneration,uint32_t oldTarget,Generation newer,
                            TargetObservation&,const OwnerBoundary&) noexcept;
    Code RevokeOwner(Generation,Cause=Cause::Explicit) noexcept; // revoke only, no cleanup
    Code StopOwner(Cause=Cause::Explicit) noexcept; // permanent admission stop, no cleanup
    // Caller asserts this generation's Router/owner-held pair/task obligations
    // have actually ended. Cancel alone is NOT that assertion. It is not a proof
    // of harmless late UP. Existing LL/owner borrowers delay actual cleanup.
    Code RetireOwner(Generation,const OwnerBoundary&) noexcept;
    Code PollRetirementOwner(const OwnerBoundary&) noexcept;
    Status StatusOwner(Generation=0) const noexcept;
#ifdef BRUSHLAB_DOCUMENT_PUBLICATION_TESTING
    // Real Reader + OwnerRefs, only the local allocation-backed access/native
    // primitives are supplied by the existing fixture. No fabricated ReadResult.
    Code InitializeFixture(BrushLabDocumentRouteGate::Host,uint64_t rootEpoch,
                           Native::ReaderAccess,Native::NativeFunctions) noexcept;
#endif
};
}
