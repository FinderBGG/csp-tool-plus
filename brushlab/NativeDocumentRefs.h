#pragma once
#include "NativeDocumentProfile.h"
#include <Windows.h>
#include <atomic>

namespace BrushLabNativeDocuments {
struct Pair { uintptr_t object{}, control{}; };
static_assert(sizeof(Pair)==16 && offsetof(Pair,control)==8);
static_assert(sizeof(uintptr_t)==8,"Exact CSP 5.1.5 x64 ABI only");
using CopySharedFn=Pair* (*)(Pair* out,const Pair* liveSharedSlot);
using LockWeakFn=Pair* (*)(const Pair* liveWeakSlot,Pair* out);
using ReleaseControlFn=void (*)(uintptr_t* ownedControlSlot);
struct NativeFunctions { CopySharedFn copy{}; LockWeakFn lock{}; ReleaseControlFn release{}; };
enum class Result { Ok, Empty, WrongThread, Closed, Invalidated, Busy, BadAnchor, BadParent,
    BadSlot, OutputNotEmpty, Capacity, NativeFault, NativeContract, Deferred, Quarantined, Outstanding, ProfileMismatch };
class OwnerRefs;
class OwnerAnchor {
    friend class OwnerRefs;
    OwnerRefs* domain_{}; uint64_t epoch_{}; uintptr_t object_{};
};
// Move-only handle. Native functions run only on the initialized owner thread.
// A destructor on another thread queues release in the stable OwnerRefs pool;
// the owner must Collect/Drain before destroying that pool or unloading the host.
class Ref {
    friend class OwnerRefs;
    OwnerRefs* domain_{}; uint64_t serial_{}; size_t index_{};
public:
    Ref() noexcept=default;
    ~Ref() noexcept;
    Ref(const Ref&)=delete; Ref& operator=(const Ref&)=delete;
    Ref(Ref&&) noexcept; Ref& operator=(Ref&&) noexcept;
    Pair Get() const noexcept; // Empty on the wrong thread or after invalidation/drain.
    Result Reset() noexcept;
    explicit operator bool() const noexcept { return Get().control!=0; }
};
struct RefStats { size_t live{}, queued{}, quarantined{}; uint64_t acquisitions{}, releases{}; DWORD lastFault{}; };
class OwnerRefs {
    friend class Ref;
    enum class State : uint32_t { Free, Acquiring, Live, Queued, Releasing, Quarantined };
    // One atomic tag covers both serial and state, preventing a late worker
    // destructor from queuing a different reference after slot reuse.
    struct Slot { std::atomic<uint64_t> tag{0}; Pair pair{}; };
    static constexpr size_t Count=704;
    Slot slots_[Count]{};
    NativeFunctions functions_{}; DWORD ownerThread_{}; uint64_t epoch_{}, nextSerial_{};
    bool initialized_{}, active_{}, busy_{}, poisoned_{};
    uint64_t acquisitions_{}, releases_{}; DWORD lastFault_{};
    Result Acquire(const Ref*,const OwnerAnchor*,const Pair*,bool,Ref&) noexcept;
    Result Release(size_t,uint64_t) noexcept;
    Result ReleaseSlot(size_t) noexcept;
    Pair Read(size_t,uint64_t) const noexcept;
    bool Owner() const noexcept;
    Result Init(NativeFunctions,DWORD,uint64_t) noexcept;
public:
    OwnerRefs() noexcept=default;
    OwnerRefs(const OwnerRefs&)=delete; OwnerRefs& operator=(const OwnerRefs&)=delete;
    // This object is stable storage, not an automatic RAII native destructor.
    // Invalidate -> owner Drain -> Close is required before its storage disappears.
    Result InitializeHost(const HostImage&,DWORD ownerThread,uint64_t hostLifetime) noexcept;
#ifdef BRUSHLAB_NATIVE_REFS_TESTING
    Result InitializeFixture(NativeFunctions f,DWORD t,uint64_t e) noexcept { return Init(f,t,e); }
#endif
    // Explicit caller contract: currently in verified main HWND owner callback,
    // window/backend/HWND reciprocal checks done; no message pump before CopyRoot.
    OwnerAnchor Anchor(uintptr_t verifiedNativeWindow) noexcept;
    Result CopyRoot(const OwnerAnchor&,const Pair* liveWindowSashSlot,Ref&) noexcept;
    // The Reader must prove liveSlot belongs to an allocation still owned by
    // parent (including container nodes), on this thread, without intervening
    // pump/callback/mutation. Passing a copied pair or a numeric count is invalid.
    Result CopyHeld(const Ref& parent,const Pair* liveSharedSlot,Ref&) noexcept;
    Result LockHeld(const Ref& parent,const Pair* liveWeakSlot,Ref&) noexcept;
    Result Invalidate() noexcept; // Stops new acquisitions; existing leases can release.
    Result Collect() noexcept; // Releases queued handles, owner thread only.
    Result Drain() noexcept; // Requires invalidation; releases all unquarantined leases.
    Result Close() noexcept; // Refuses outstanding/quarantined ownership; no forced release.
    RefStats Stats() const noexcept;
};
}
