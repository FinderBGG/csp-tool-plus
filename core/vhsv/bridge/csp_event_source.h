#pragma once
#include "bridge/csp_host_table.h"
#include <cstdint>
#include <span>
#include <array>

namespace vhsv::csp_515_6a80 {
inline constexpr std::array<std::uint32_t,6> color_event_keys{
    0x5576358,0x5576380,0x55763a8,0x55763d0,0x5576470,0x5576420};
enum class EventSource {Unclassified,CanvasEyedropperFinish};
// Exact-host evidence: PWSpuitTool vtable[3] calls emitEyedropper
// unconditionally after its optional color commit. That routine emits color_event_keys[5].
// The channel is shared with other callers, so the key alone is insufficient.
// These are return PCs, not function starts. No RGB equality heuristic is used.
inline EventSource classify_event(std::uint32_t key,std::span<const std::uint32_t> stack)noexcept{
    const auto& ht=vhsv::host_table();
    if(key!=ht.color_event_keys[5])return EventSource::Unclassified;
    for(std::size_t i=0;i+1<stack.size();++i)
        if(stack[i]==ht.eyedropper_return_pcs[0]&&stack[i+1]==ht.eyedropper_return_pcs[1])return EventSource::CanvasEyedropperFinish;
    return EventSource::Unclassified;
}
constexpr const char* event_source_name(EventSource source)noexcept{
    return source==EventSource::CanvasEyedropperFinish?"canvas_eyedropper_finish":"unclassified_native_notification";
}
// Only while this adapter's synchronous write ticket is active. The closest
// primary emitter must be called directly by set-current-RGB, whose caller is
// inside this DLL. An outer matching frame does not prove a nested event is ours.
inline bool own_rgb_write_stack(std::uint32_t key,std::span<const std::uintptr_t> stack,
    std::uintptr_t host,std::uintptr_t module,std::size_t module_size)noexcept{
    const auto& ht=vhsv::host_table();
    if(key!=ht.color_event_keys[0]||!module||!module_size)return false;
    for(std::size_t i=0;i+2<stack.size();++i){
        if(stack[i]!=host+ht.own_write_return_pcs[0])continue;
        return stack[i+1]==host+ht.own_write_return_pcs[1]&&stack[i+2]>=module&&stack[i+2]-module<module_size;
    }
    return false;
}
}
