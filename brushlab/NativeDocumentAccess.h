#pragma once
#include "NativeDocumentReader.h"

namespace BrushLabNativeDocuments {
enum class AccessResult { Ok, WrongOwner, AlreadyBound, Profile, Process, Root, Property,
    Geometry, Enumeration, Capacity, Changed, Memory, Inactive, Busy };
// Stable per-owner adapter storage. Never pumps messages or invokes a native
// getter; ReaderAccess callbacks become inactive after Invalidate().
class NativeDocumentAccess {
    HostImage host_{}; HWND root_{}; uintptr_t backend_{}; DWORD process_{},owner_{};
    uint64_t creation_{}; bool active_{}, observing_{};
#ifdef BRUSHLAB_NATIVE_ACCESS_TESTING
    bool fixture_{};
#endif
    AccessResult last_{AccessResult::Inactive};
    bool CurrentRoot() const noexcept;
    bool Read(uintptr_t,void*,size_t) noexcept;
    bool Observe(uintptr_t,RootObservation&) noexcept;
    AccessResult Bind(const HostImage&,HWND,bool requireProfile) noexcept;
    static bool ReadCallback(void*,uintptr_t,void*,size_t) noexcept;
    static bool ObserveCallback(void*,uintptr_t,RootObservation&) noexcept;
public:
    NativeDocumentAccess() noexcept=default;
    NativeDocumentAccess(const NativeDocumentAccess&)=delete;
    NativeDocumentAccess& operator=(const NativeDocumentAccess&)=delete;
    AccessResult Initialize(const HostImage&,HWND verifiedRoot) noexcept;
    ReaderAccess Access() noexcept;
    AccessResult Invalidate() noexcept;
    AccessResult LastResult() const noexcept;
#ifdef BRUSHLAB_NATIVE_ACCESS_TESTING
    // Only uses isolated fixture class/property names; never accepts CSP classes.
    AccessResult InitializeFixture(HWND isolatedRoot) noexcept;
    static const wchar_t* FixtureRootClass() noexcept;
    static const wchar_t* FixtureCanvasClass() noexcept;
    static const wchar_t* FixtureProperty() noexcept;
#endif
};
}
