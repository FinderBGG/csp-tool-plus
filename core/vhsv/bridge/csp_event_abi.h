#pragma once
#include "bridge/csp_host_table.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace vhsv::csp_515_6a80 {
// Exact-file ABI, established by original-code execution in verify_csp_events.py.
// This is not std::function/std::vector from this compiler's standard library.
using EventPayload=std::array<std::uint64_t,4>;
using EventInvoke=int(*)(const EventPayload*,const void*) noexcept;
struct alignas(8) EventFunctionTable {std::uintptr_t manager;EventInvoke invoke;};
struct EventSlot {
    std::array<std::uintptr_t,3> tracked_owners{};
    std::uintptr_t padding=0;
    std::uintptr_t function_tag=0;
    EventPayload payload{};
};
struct EventConnection {std::uintptr_t body=0,control=0;};
struct EventConnectionView {
    std::uintptr_t vtable=0;
    EventConnection *begin=nullptr,*end=nullptr,*capacity=nullptr;
    std::array<std::uintptr_t,3> deferred{};
    std::uint64_t depth=0;
};
static_assert(sizeof(EventSlot)==0x48&&offsetof(EventSlot,function_tag)==0x20&&offsetof(EventSlot,payload)==0x28);
static_assert(sizeof(EventConnection)==0x10&&sizeof(EventConnectionView)==0x40);
static_assert(offsetof(EventConnectionView,begin)==8&&offsetof(EventConnectionView,deferred)==0x20);
static_assert(std::is_trivially_copyable_v<EventPayload>);
// Caller transfers sole ownership of native weak tokens into this view.
// Native clear disconnects and releases tokens; it never frees the view's storage.
// Do NOT call a native vector/collection destructor on the borrowed storage.
inline void clear_connections(std::uintptr_t base,EventConnection* connections,std::size_t count){
    if(!count)return;
    EventConnectionView view{};
    view.begin=connections;view.end=view.capacity=connections+count;
    reinterpret_cast<void(*)(EventConnectionView*)>(base+vhsv::host_table().fn_clear_connections)(&view);
    for(std::size_t i=0;i<count;++i)connections[i]={};
}
}
