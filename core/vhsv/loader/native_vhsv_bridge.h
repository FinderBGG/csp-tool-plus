#pragma once
#include "loader/native_event_trial.h"
#include "loader/native_read_trial.h"
#include "bridge/csp_precision.h"
#include "bridge/csp_write_gate.h"
#include "session/color_session.h"
#include <xmmintrin.h>

namespace vhsv::loader {
// V-HSV main/opaque bridge. Writes are explicit UI commits on the owner thread.
// No writes from notifications and no native UI claim. The selected RGB stays
// selected when capture ends, exactly like selecting a color normally.
class NativeVhsvBridge {
    struct MathScope {
        unsigned saved=_mm_getcsr();
        MathScope(){_mm_setcsr(0x1f80);}
        ~MathScope(){_mm_setcsr(saved);}
    };
    ColorSession session_;
    std::uintptr_t base_=0,singleton_=0,module_=0;
    std::size_t module_size_=0;
    std::uint64_t revision_=0;
    csp_515_6a80::SelectionSnapshot original_{};
    csp_515_6a80::SelectionSnapshot observed_{};
    DWORD owner_thread_=0;
    std::optional<Write> writing_;
    template<class T>static bool read(std::uintptr_t p,T& value)noexcept{
        SIZE_T n=0;return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(p),&value,sizeof value,&n)&&n==sizeof value;
    }
    bool same_binding(const csp_515_6a80::SelectionSnapshot& value)const noexcept{
        return value.active==0&&value.opacity[0]==0xffffffffu
            &&value.colors[0].profile_object==original_.colors[0].profile_object
            &&value.colors[0].profile_control==original_.colors[0].profile_control;
    }
    void observe(EventObservation& event,std::uint32_t key,std::span<const std::uintptr_t> frames)noexcept{
        using namespace csp_515_6a80;MathScope fp;
        ++revision_;
        event.bridge_action="ignored_non_color_channel";
        if(!session_.active())event.bridge_action="session_inactive";
        else if(!event.snapshot_valid||!same_binding(event.snapshot)||key==0x55763d0||key==0x5576380){
            session_.close();event.bridge_action="target_or_profile_closed";
        }else if(writing_&&own_rgb_write_stack(key,frames,base_,module_,module_size_)){
            ++own_notifications;event.bridge_action="own_write_notification";
            for(std::size_t i=0;i+2<frames.size();++i)if(frames[i]==base_+0x1cebedf){
                event.bridge_writer_return_rva=static_cast<std::uint32_t>(frames[i+2]-module_);break;
            }
            // Acknowledge only after the setter returns and native readback is
            // verified. A callback inside the write is not yet its completion.
        }else{
            const auto source=classify_event(key,std::span(event.host_stack_rvas).first(event.stack_frames));
            if(key==0x5576358||source==EventSource::CanvasEyedropperFinish){
                const auto decoded=decode_snapshot(event.snapshot,base_);
                const auto rgb=decoded?resolve_rgb(decoded->colors[0]):std::optional<ResolvedRgb>{};
                if(!rgb){session_.close();event.bridge_action="unsupported_native_color";}
                else{
                    const auto notice=session_.external(session_.subscription(),decode_rgb(rgb->rgb),revision_);
                    event.bridge_action=notice==Notice::Accepted?
                        (source==EventSource::CanvasEyedropperFinish?"eyedropper_recomputed":"external_color_recomputed"):
                        "external_notice_rejected";
                }
            }
        }
        event.bridge_active=session_.active();event.bridge_pending=session_.pending().has_value();
        event.bridge_revision=revision_;event.bridge_requested=session_.requested();
        if(event.snapshot_valid&&session_.active())observed_=event.snapshot;
    }
public:
    const char* status="not_prepared";
    std::uint32_t native_writes=0,own_notifications=0;
    bool acknowledged=false,readback_matches=false,getter_profile_balanced=false;
    VHsv requested{},after_ack{};
    csp_515_6a80::RawChannels encoded{},readback{};
    std::uint32_t profile_before=0,profile_after=0;
    std::uint64_t ack_revision=0;
    static void sink(void* owner,EventObservation& event,std::uint32_t key,std::span<const std::uintptr_t> frames)noexcept{
        static_cast<NativeVhsvBridge*>(owner)->observe(event,key,frames);
    }
    void close()noexcept{session_.close();writing_.reset();}
    bool active()const noexcept{return session_.active();}
    VHsv value()const noexcept{return session_.requested();}
    std::uint64_t revision()const noexcept{return revision_;}
    bool prepare(std::uintptr_t base,std::uintptr_t module,std::size_t module_size,
        const csp_515_6a80::SelectionSnapshot& value,const NativeReadTrial& verified,bool on_ui){
        using namespace csp_515_6a80;MathScope fp;
        std::int32_t marker=-1;
        if(!module||!module_size||!read(base+singleton_rva,singleton_)||!singleton_||!read(singleton_+vhsv::host_table().off_color_singleton_marker,marker)
            ||!write_trial_supported(value,on_ui&&verified.succeeded&&verified.selection_unchanged,marker)){
            status="requires_verified_opaque_main_and_zero_marker";return false;
        }
        if(verified.profile_present&&(!verified.profile_after_read||verified.profile_strong_before!=verified.profile_strong_after
            ||verified.profile_strong_before>0x7ffffff0u)){
            status="profile_reference_check_failed";return false;
        }
        struct Signature{std::uint32_t rva;const char* hex;};
        constexpr Signature signatures[]{
            // Filled from the exact 5.1.5 PE and audited before packaging.
            {0x1cefc70,"48895c2408574883ec30488bf9e84ecdffff488bd883b8e0010000000f858600"},
            {0x1cebe80,"48895c2408574883ec508bd9e83f0b0000488bf88998e0010000488d0db7a488"},
            {0x1bfdc70,"48895c2408574883ec30488bd9488bfa488d4c2420e846e54900488d4c2424e8"},
        };
        for(const auto& sig:signatures){
            std::array<unsigned char,32> actual{},expected{};
            const auto n=[](char c){return c<='9'?c-'0':c-'a'+10;};
            for(unsigned i=0;i<32;++i)expected[i]=static_cast<unsigned char>((n(sig.hex[2*i])<<4)|n(sig.hex[2*i+1]));
            if(!read(base+sig.rva,actual)||actual!=expected){status="write_code_differs";return false;}
        }
        SelectionSnapshot current{};
        if(!read(singleton_,current)||std::memcmp(&current,&value,sizeof current)){
            status="selection_changed_during_prepare";return false;
        }
        base_=base;module_=module;module_size_=module_size;original_=observed_=value;owner_thread_=GetCurrentThreadId();
        profile_before=verified.profile_strong_before;
        if(!session_.open({singleton_+0x10,GetTickCount64()},decode_rgb(verified.rgb))){status="session_open_failed";return false;}
        status="prepared";return true;
    }
    bool select(VHsv value,std::uint64_t expected_revision){
        using namespace csp_515_6a80;
        std::uintptr_t singleton=0;SelectionSnapshot current{};std::int32_t marker=-1;
        acknowledged=readback_matches=getter_profile_balanced=false;
        if(GetCurrentThreadId()!=owner_thread_){status="wrong_ui_thread";return false;}
        // A stale drag/text edit is discarded without ending a newer session.
        if(expected_revision!=revision_){status="stale_ui_revision";return false;}
        if(!session_.active()||writing_||!finite(value)||value.a!=1||!read(base_+singleton_rva,singleton)||singleton!=singleton_
            ||!read(singleton,current)||std::memcmp(&current,&observed_,sizeof current)||!same_binding(current)
            ||!read(singleton+vhsv::host_table().off_color_singleton_marker,marker)||marker){status="selection_changed_before_write";close();return false;}
        {
            MathScope fp;requested=value;writing_=session_.edit(requested);
            const auto raw=writing_?encode_rgb(writing_->rgb):std::optional<RawChannels>{};
            if(!raw){status="encode_failed";close();return false;}encoded=*raw;
        }
        const auto ticket=writing_->ticket;
        if(!session_.can_apply(ticket)){status="stale_write";close();return false;}
        using Setter=void(*)(const RawChannels*);
        ++native_writes;
        try{reinterpret_cast<Setter>(base_+0x1cefc70)(&encoded);}
        catch(...){close();status="native_write_exception";throw;}
        writing_.reset();
        if(!read(base_+singleton_rva,singleton)||singleton!=singleton_||!read(singleton,current)||!same_binding(current)){
            status="target_changed_during_write";close();return false;
        }
        const auto got=trial_current_rgb(base_,current,true);
        profile_before=got.profile_strong_before;
        readback=got.rgb;profile_after=got.profile_strong_after;
        getter_profile_balanced=!got.profile_present||(got.profile_after_read&&got.profile_strong_before==got.profile_strong_after);
        readback_matches=got.succeeded&&got.selection_unchanged&&getter_profile_balanced&&got.rgb==encoded;
        if(!readback_matches){status="native_readback_mismatch";close();return false;}
        {
            MathScope fp;ack_revision=++revision_;
            acknowledged=session_.acknowledge(ticket,decode_rgb(got.rgb),ack_revision)==Notice::Accepted;
            after_ack=session_.requested();
        }
        if(!acknowledged){status="write_interrupted_by_external_event";close();return false;}
        // The getter may populate a cache; save the verified post-getter state.
        if(!read(singleton,current)||!same_binding(current)){status="selection_changed_after_readback";close();return false;}
        observed_=current;
        status="vhsv_write_acknowledged";return true;
    }
};
}
