#pragma once
#include "bridge/csp_host_table.h"
#include "loader/native_ui_redirect.h"
#include "loader/native_ui_slot.h"
#include "loader/palette_pipe.h"
#include "loader/native_event_trial.h"
#include "loader/native_wheel_signatures.h"
#include "loader/native_slider_signatures.h"
#include "ui/native_wheel_surface.h"
#include "ui/native_slider_surface.h"
#include "ui/native_dialog_selection.h"
#include <xmmintrin.h>
#include <atomic>
#include <cwchar>
#include <memory>
#include <mutex>
#include <ostream>
#include <vector>

namespace vhsv::loader {
class NativeWheelTrial : public native_ui::DialogColorLink {
    using Raw=csp_515_6a80::RawChannels;
    using Coordinates=native_ui::Coordinates;
    struct Shared {std::uintptr_t object=0,control=0;bool operator==(const Shared&)const=default;};
    struct Math {unsigned saved=_mm_getcsr();Math(){_mm_setcsr(0x1f80);}~Math(){_mm_setcsr(saved);}};
    std::uintptr_t base_=0;DWORD thread_=0;
    vhsv::PeSectionBounds bounds_{};
    Shared circle_{},picker_{},model_{};std::uintptr_t impl_=0;
    static const vhsv::HostTable& ht()noexcept{return vhsv::host_table();}
    bool installed_=false,vhsv_=false,writing_=false,remembered_=false,pressed_=false,pen_pressed_=false,hovered_=false,last_hsv_mode_=true;
    bool tooltip_registered_=false,tooltip_target_vhsv_=false;
    std::array<int,4> tooltip_rect_{};
    static constexpr std::uint32_t kTooltipPartId=0x5648u;
    unsigned atom_mouse_down_=0,atom_mouse_dblclick_=0,atom_mouse_up_=0;
    unsigned atom_mouse_enter_=0,atom_mouse_leave_=0,atom_mouse_move_=0;
    unsigned atom_pen_down_=0,atom_pen_up_=0,atom_pen_move_=0;
    struct ButtonSpritePixel { unsigned char r,g,b,painted; };
    struct ButtonSpriteCache {
        int size=0;double scale=0.0;bool icon_vhsv=false,dark=true;
        native_ui::ButtonState state=native_ui::ButtonState::Normal;
        native_ui::IconRgb accent{},bg{};
        std::vector<ButtonSpritePixel> pixels;
    } button_cache_{};
    Coordinates requested_{};Raw selected_rgb_{};
    std::unique_ptr<NativeEventTrial> observer_;
    std::ostream* log_=nullptr;
    PalettePipe palette_pipe_;
    std::uint32_t palette_epoch_=0,palette_revision_=0;
    palette::Response palette_previous_{};
    std::uint64_t palette_reads_=0,palette_writes_=0,palette_rejections_=0,palette_noops_=0;
    bool palette_online_=false;
    static std::recursive_mutex& mutex()noexcept{return native_ui_callback_mutex();}
    inline static std::atomic<NativeWheelTrial*> owner_{nullptr};
    inline static std::atomic<DWORD> owner_thread_{0};
    inline static std::uintptr_t callback_base_=0;
    inline static std::array<NativeUiRedirect,7> redirects_{};
    inline static std::array<NativeUiSlot,5> slots_{};
    inline static bool prepared_=false;
    template<class T>static bool read(std::uintptr_t p,T& out)noexcept{
        SIZE_T n=0;return p&&ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(p),&out,sizeof out,&n)&&n==sizeof out;
    }
    template<class Result,class... Args>static Result invoke(std::uint32_t rva,Args... args){
        return reinterpret_cast<Result(*)(Args...)>(callback_base_+rva)(args...);
    }
    bool type(std::uintptr_t p,std::uint32_t vt)const noexcept{std::uintptr_t v=0;return read(p,v)&&v==base_+vt;}
    bool shared(Shared p)const noexcept{
        struct Counts {std::uintptr_t vt;long strong,weak;} c{};
        return p.object&&p.control&&p.control%8==0&&read(p.control,c)&&c.strong>0&&c.strong<1000000&&c.weak>0
            &&c.weak<1000000&&bounds_.in_rdata(c.vt);
    }
    static void add(Shared p){InterlockedIncrement(reinterpret_cast<volatile long*>(p.control+8));}
    static void release(Shared& p)noexcept{
        const auto held=p;p={};if(!held.control)return;
        if(InterlockedDecrement(reinterpret_cast<volatile long*>(held.control+8))==0){
            const auto table=*reinterpret_cast<std::uintptr_t*>(held.control);
            using Destroy=void(*)(std::uintptr_t);
            reinterpret_cast<Destroy>(*reinterpret_cast<std::uintptr_t*>(table+8))(held.control);
            if(InterlockedDecrement(reinterpret_cast<volatile long*>(held.control+12))==0)
                reinterpret_cast<Destroy>(*reinterpret_cast<std::uintptr_t*>(table+16))(held.control);
        }
    }
    static NativeWheelTrial* current()noexcept{
        auto* p=owner_.load(std::memory_order_acquire);
        return p&&GetCurrentThreadId()==p->thread_?p:nullptr;
    }
    bool valid_impl()const noexcept{
        std::uintptr_t p=0,back=0;
        return shared(circle_)&&shared(model_)&&read(picker_.object+0x240,p)&&p==impl_
            &&type(p,ht().vt_pw_color_picker_impl)&&read(p+8,back)&&back==picker_.object;
    }
    bool hsv_mode()const noexcept{int mode=-1;return valid_impl()&&read(impl_+0x10,mode)&&mode==1;}
    bool wheel_mode_supported()const noexcept{int mode=-1;return valid_impl()&&read(impl_+0x10,mode)&&(mode==0||mode==1);}
    bool discover(){
        struct Region{std::uintptr_t begin,end;};
        constexpr std::size_t kSmallRegionLimit=16ull*1024*1024;
        constexpr std::size_t kMediumRegionLimit=64ull*1024*1024;
        constexpr std::size_t kMaxRegionSize=256ull*1024*1024;
        constexpr std::uint64_t kMaxScanBytes=1ull*1024*1024*1024;
        constexpr ULONGLONG kMaxScanMs=3000;
        std::vector<Region> small_regions,medium_regions,large_regions;
        MEMORY_BASIC_INFORMATION info{};
        for(std::uintptr_t address=0;VirtualQuery(reinterpret_cast<void*>(address),&info,sizeof info);){
            const auto begin=reinterpret_cast<std::uintptr_t>(info.BaseAddress),end=begin+info.RegionSize;
            if(!info.RegionSize||end<=address)break;
            if(info.State==MEM_COMMIT&&info.Type==MEM_PRIVATE
                &&(info.Protect==PAGE_READWRITE||info.Protect==PAGE_WRITECOPY)
                &&info.RegionSize<=kMaxRegionSize){
                if(info.RegionSize<=kSmallRegionLimit)small_regions.push_back({begin,end});
                else if(info.RegionSize<=kMediumRegionLimit)medium_regions.push_back({begin,end});
                else large_regions.push_back({begin,end});
            }
            address=end;
        }
        std::vector<std::byte> chunk(1024*1024);
        const auto start=GetTickCount64();std::uint64_t scanned=0;unsigned found=0;
        Shared found_circle{},found_picker{},found_model{};std::uintptr_t found_impl=0;
        auto scan_tier=[&](const std::vector<Region>& regions)->bool{
            for(const auto& region:regions){
                for(auto p=region.begin;p<region.end;p+=chunk.size()){
                    const auto n=(std::min)(chunk.size(),static_cast<std::size_t>(region.end-p));scanned+=n;SIZE_T got=0;
                    if(scanned>kMaxScanBytes||GetTickCount64()-start>kMaxScanMs){status="wheel_scan_limit";return false;}
                    if(!ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(p),chunk.data(),n,&got)||got!=n)continue;
                    for(std::size_t off=0;off+8<=n;off+=8){
                        const auto& h=ht();
                        std::uintptr_t vt=0;std::memcpy(&vt,chunk.data()+off,8);if(vt!=base_+h.vt_pw_color_circle_view)continue;
                        Shared self{},picker{},model{};std::uintptr_t impl=0,back=0;
                        if(!read(p+off+0x18,self)||self.object!=p+off||!shared(self)
                            ||!read(p+off+0x250,picker)||!shared(picker)||!type(picker.object,h.vt_pw_color_picker_ctrl)
                            ||!read(p+off+0x240,model)||!shared(model)||!type(model.object,h.vt_pw_color_selection_model)
                            ||!read(picker.object+0x240,impl)||!type(impl,h.vt_pw_color_picker_impl)
                            ||!read(impl+8,back)||back!=picker.object)continue;
                        if(++found>1){status="ambiguous_native_wheels";return false;}
                        found_circle=self;found_picker=picker;found_model=model;found_impl=impl;
                    }
                }
            }
            return true;
        };
        if(!scan_tier(small_regions))return false;
        if(found==0&&!scan_tier(medium_regions))return false;
        if(found==0&&!scan_tier(large_regions))return false;
        if(found!=1){status="native_wheel_not_found";return false;}
        circle_=found_circle;picker_=found_picker;model_=found_model;impl_=found_impl;
        add(circle_);add(model_);return true;
    }
    std::optional<Raw> record_rgb(std::uintptr_t model,int requested=-1)const noexcept{
        int target=-1;std::uintptr_t records=0,end=0;csp_515_6a80::ColorRecord record{};
        const std::size_t rec_stride=ht().color_record_size;
        if(!model||!read(model+0x70,target))return {};
        if(requested>=0)target=requested;
        if(target<0||target>1||!read(model+0x58,records)
            ||!read(model+0x60,end)||end<records+2*rec_stride
            ||!vhsv::read_host_color_record(records+rec_stride*target,record)||record.vtable!=base_+ht().vt_pw_color_saver)return {};
        if(record.valid_caches&1)return record.rgb;
        if(record.source_model==3&&(record.valid_caches&4))return csp_515_6a80::csp_hsv_to_rgb(record.hsv);
        return {};
    }
    std::optional<Raw> model_rgb()const noexcept{return record_rgb(model_.object);}
    Coordinates coordinates()const noexcept{Coordinates c{};read(impl_+0x80,c);return c;}
    void redraw(){invoke<void>(ht().fn_wheel_on_draw,impl_,1);invoke<void>(ht().fn_view_invalidate,picker_.object);}
    struct ScopedPWString {
        alignas(16) unsigned char buf[0x30]{};
        explicit ScopedPWString(const wchar_t* text){
            invoke<void*>(ht().fn_pw_string_init,buf);
            if(text){
                const int n=static_cast<int>(std::wcslen(text));
                if(n>0){
                    if(auto* out=invoke<wchar_t*>(ht().fn_pw_string_resize,buf,n))
                        std::memcpy(out,text,static_cast<std::size_t>(n)*sizeof(wchar_t));
                }
            }
        }
        ~ScopedPWString(){invoke<void>(ht().fn_pw_string_destroy,buf);}
        ScopedPWString(const ScopedPWString&)=delete;
        ScopedPWString& operator=(const ScopedPWString&)=delete;
    };
    void clear_tooltip()noexcept{
        if(tooltip_registered_&&prepared_&&callback_base_==base_&&GetCurrentThreadId()==thread_&&valid_impl()){
            try{invoke<void>(ht().fn_view_clear_tooltip,picker_.object,kTooltipPartId);}catch(...){}
        }
        tooltip_registered_=false;tooltip_rect_={};
    }
    void sync_tooltip(const std::array<int,4>& logical_rect,bool target_vhsv){
        if(!valid_impl()||GetCurrentThreadId()!=thread_)return;
        if(logical_rect[2]<=logical_rect[0]||logical_rect[3]<=logical_rect[1]){clear_tooltip();return;}
        if(tooltip_registered_&&tooltip_rect_==logical_rect&&tooltip_target_vhsv_==target_vhsv)return;
        if(tooltip_registered_&&tooltip_target_vhsv_!=target_vhsv)
            invoke<void>(ht().fn_view_clear_tooltip,picker_.object,kTooltipPartId);
        const wchar_t* tip=target_vhsv?L"\u5c06\u8272\u8f6e\u5207\u6362\u4e3aV-HSV\u8272\u5f69\u7a7a\u95f4"
                                      :L"\u5c06\u8272\u8f6e\u5207\u6362\u4e3aHSV\u8272\u5f69\u7a7a\u95f4";
        ScopedPWString text(tip);
        invoke<int>(ht().fn_view_set_tooltip,picker_.object,kTooltipPartId,logical_rect.data(),text.buf);
        tooltip_registered_=true;tooltip_rect_=logical_rect;tooltip_target_vhsv_=target_vhsv;
    }
    native_ui::IconRgb read_theme_rgb(int index,native_ui::IconRgb fallback)const noexcept{
        const auto* entry=invoke<const Raw*>(ht().fn_theme_get_palette,index);
        Raw raw{};
        if(!entry||!read(reinterpret_cast<std::uintptr_t>(entry),raw))return fallback;
        return {static_cast<unsigned char>(raw[0]>>24),static_cast<unsigned char>(raw[1]>>24),static_cast<unsigned char>(raw[2]>>24)};
    }
    bool button_hit_test(std::uintptr_t picker,const std::array<int,2>& point)const noexcept{
        std::array<int,4> rect{};std::array<int,2> size{};
        if(!read(impl_+0x58,rect)||!read(impl_+0x68,size))return false;
        const auto scale=invoke<double>(ht().fn_view_get_scale,picker);
        const auto button=native_ui::wheel_button(scale,size[0],size[1]);
        return button.size&&button.contains(float((point[0]-rect[0]+.5)*scale),float((point[1]-rect[1]+.5)*scale));
    }
    void set_coordinates(Coordinates c){
        const auto raw=native_ui::encode_coordinates(c);if(!raw)return;
        invoke<void>(ht().fn_wheel_update_from_point,impl_,&*raw);
    }
#include "loader/native_slider_trial.inl"
    void emit(const char* kind)noexcept{
        if(!log_)return;
        try{
            const auto c=coordinates();const auto rgb=model_rgb();
            *log_<<"{\"kind\":\""<<kind<<"\",\"diagnostic_version\":\"0.1.25\",\"vhsv\":"<<(vhsv_?"true":"false")
                <<",\"status\":\""<<status<<"\",\"coordinates\":["<<c.h*360<<','<<c.s*100<<','<<c.v*100<<']'
                <<",\"writes\":"<<writes<<",\"renders\":"<<renders<<",\"errors\":"<<errors<<",\"rgb\":";
            if(rgb)*log_<<'['<<(*rgb)[0]<<','<<(*rgb)[1]<<','<<(*rgb)[2]<<']';else *log_<<"null";
            Raw slider{};const bool got=read(slider_view_.object?slider_view_.object+ht().off_sliders_view_color:0,slider);
            const auto sc=native_ui::decode_coordinates(slider);
            *log_<<",\"slider_coordinates\":";
            if(got)*log_<<'['<<sc.h*360<<','<<sc.s*100<<','<<sc.v*100<<']';else *log_<<"null";
            *log_<<",\"slider_bound\":"<<(slider_root_.object?"true":"false")
                <<",\"slider_writes\":"<<slider_writes_<<",\"slider_refreshes\":"<<slider_refreshes_
                <<",\"palette_online\":"<<(palette_online_?"true":"false")
                <<",\"palette_reads\":"<<palette_reads_<<",\"palette_writes\":"<<palette_writes_<<",\"palette_rejections\":"<<palette_rejections_
                <<",\"palette_noops\":"<<palette_noops_
                <<",\"slider_renders\":"<<slider_renders_<<",\"redirects_restored\":"<<(restored?"true":"false")
                <<",\"canvas_accessed\":false}\n"<<std::flush;
        }catch(...){}
    }
    bool switch_mode(std::optional<bool> explicit_target=std::nullopt){
        if(!valid_impl()){status="wheel_invalid";emit("wheel_mode_rejected");return false;}
        const auto rgb=model_rgb();if(!rgb){status="unsupported_color_record";emit("wheel_mode_rejected");return false;}
        Math fp;
        const bool was_hls=!hsv_mode();
        const bool prev_vhsv=vhsv_;
        const bool next=explicit_target.value_or(was_hls?vhsv_:!vhsv_);
        if(was_hls){
            vhsv_=next;
            // Native color-model HLS -> HSV square switcher (PWColorCircle -> colorModelNotify).
            invoke<void>(ht().fn_color_model_notify,model_.object);
            if(!hsv_mode()){
                vhsv_=prev_vhsv;
                status="requires_native_HSV_square";
                emit("wheel_mode_rejected");
                return false;
            }
        }
        Coordinates c{};
        if(next){
            const auto converted=native_ui::from_rgb(*rgb,coordinates().h);
            if(!converted){vhsv_=prev_vhsv;return false;}
            c=*converted;
        }else{
            Raw hsv{};invoke<void>(ht().fn_color_model_get_rgb,model_.object,&hsv);
            c=native_ui::decode_coordinates(hsv);
        }
        vhsv_=next;last_hsv_mode_=true;remembered_=false;set_coordinates(c);sync_sliders(c,true);redraw();
        if(model_rgb()!=rgb){++errors;status="mode_switch_color_mismatch";}else status=vhsv_?"native_VHSV":"native_HSV";
        ++switches;emit("native_wheel_mode");return true;
    }
    bool write_color(std::uintptr_t model,unsigned target,const Raw& coords,int final,bool from_slider=false){
        if(model!=(from_slider?slider_model_.object:model_.object))return false;
        if(synchronizing_sliders_)return true;
        if(!vhsv_||!hsv_mode()||(from_slider&&!slider_hsv_mode()))return false;
        if(target>1){++errors;status="unsupported_wheel_target";return true;}
        Math fp;const auto c=native_ui::decode_coordinates(coords);const auto rgb=native_ui::to_rgb(c);
        if(!rgb){++errors;return true;}
        requested_=c;selected_rgb_=*rgb;remembered_=true;writing_=true;
        try{invoke<void>(ht().fn_color_model_set_hsv,model,target,&*rgb,final,0);}catch(...){writing_=false;remembered_=false;throw;}
        writing_=false;++writes;
        if(record_rgb(model)!=rgb){remembered_=false;++errors;status="wheel_write_readback_mismatch";}
        else{
            status="VHSV_color_selected";set_coordinates(c);
            // colorModelSetHsv already dispatches native color notifications that update sliders
            // via slider_refresh_callback. Only call sync_sliders when the slider value did
            // not already match (e.g. clipped S edit leaving RGB unchanged), avoiding 2x work.
            bool slider_synced=false;
            if(slider_hsv_mode()){
                Raw cur_slider{};
                if(read(slider_view_.object+ht().off_sliders_view_color,cur_slider)&&cur_slider==coords)slider_synced=true;
            }
            if(!slider_synced)sync_sliders(c);
            // A clipped S edit can leave RGB unchanged, so native color-change
            // notifications alone cannot move the wheel's selection marker.
            if(from_slider)redraw();
        }
        if(from_slider)++slider_writes_;
        // Log the first write and then a bounded sample of a continuous drag.
        if(writes==1||writes%32==0||(from_slider&&(slider_writes_==1||slider_writes_%32==0||final)))emit("native_wheel_selection");return true;
    }
    static void selected_callback(std::uintptr_t model,const Raw* coords){
        bool handled=false;
        if(owner_thread_.load(std::memory_order_acquire)==GetCurrentThreadId()){
            std::lock_guard lock(mutex());auto* self=current();unsigned target=0xffffffffu;
            if(self&&coords&&read(model+0x70,target))handled=self->write_color(model,target,*coords,0);
        }
        if(!handled)invoke<void>(ht().fn_color_model_apply_a,model,coords);
    }
    static void targeted_callback(std::uintptr_t model,unsigned target,const Raw* coords){
        bool handled=false;
        if(owner_thread_.load(std::memory_order_acquire)==GetCurrentThreadId()){
            std::lock_guard lock(mutex());auto* self=current();
            if(self&&coords)handled=self->write_color(model,target,*coords,1);
        }
        if(!handled)invoke<void>(ht().fn_color_model_apply_b,model,target,coords);
    }
    static void refresh_callback(Shared* picker,const Raw* hsv){
        std::optional<Raw> converted;
        if(owner_thread_.load(std::memory_order_acquire)==GetCurrentThreadId()){
            std::lock_guard lock(mutex());auto* self=current();
            if(self&&picker&&hsv&&picker->object==self->picker_.object&&self->vhsv_&&self->hsv_mode()){
                Math fp;const auto rgb=self->model_rgb();
                const auto canonical=native_ui::from_rgb(rgb.value_or(csp_515_6a80::csp_hsv_to_rgb(*hsv)),self->coordinates().h);
                if(canonical){
                    const auto c=rgb?self->selected_coordinates(*rgb).value_or(*canonical):*canonical;
                    converted=native_ui::encode_coordinates(c);
                }
            }
        }
        // This wrapper borrows its Shared pointer; it consumes internal copies.
        invoke<void>(ht().fn_wheel_hit_test,picker,converted?&*converted:hsv);
    }
    static bool notice_fast_filter(void* context,std::uint32_t key,bool& need_stack)noexcept{
        auto& self=*static_cast<NativeWheelTrial*>(context);
        if(self.writing_)return false;
        const auto& keys=ht().color_event_keys;
        if(key==keys[5]){need_stack=true;return true;}
        if(key!=keys[0]&&key!=keys[1]&&key!=keys[3])return false;
        if(self.color_dialog_open_)return false;
        need_stack=self.dialog_commit_pending_;
        return true;
    }
    static void notice(void* context,EventObservation& ev,std::uint32_t key,std::span<const std::uintptr_t>)noexcept{
        auto& self=*static_cast<NativeWheelTrial*>(context);
        if(self.writing_)return;
        const auto& h=ht();
        const bool eyedropper=csp_515_6a80::classify_event(key,std::span(ev.host_stack_rvas).first(ev.stack_frames))
            ==csp_515_6a80::EventSource::CanvasEyedropperFinish;
        if(key!=h.color_event_keys[0]&&key!=h.color_event_keys[1]&&key!=h.color_event_keys[3]&&!eyedropper)return;
        if(self.color_dialog_open_&&!eyedropper)return;
        // The native main-color dialog commits its result after its modal
        // function returns. Preserve the accepted draft only for those exact
        // native callers; a later ordinary source or eyedropper invalidates it.
        if(self.dialog_commit_pending_&&!eyedropper){
            bool dialog_commit=false;
            for(unsigned n=0;n<ev.stack_frames;++n){
                for(auto pc:h.dialog_commit_return_pcs)if(pc&&ev.host_stack_rvas[n]==pc)dialog_commit=true;
                for(auto pc:h.main_dialog_return_pcs)if(pc&&ev.host_stack_rvas[n]==pc)dialog_commit=true;
            }
            if(dialog_commit)return;
        }
        self.dialog_commit_pending_=false;
        self.remembered_=false;
        try{
            // Normal color notifications already refresh the native view. The
            // same-color eyedropper needs an explicit marker refresh as well.
            if(eyedropper&&self.vhsv_&&self.hsv_mode()){
                if(const auto rgb=self.model_rgb())if(const auto c=native_ui::from_rgb(*rgb,self.coordinates().h)){
                    self.set_coordinates(*c);self.sync_sliders(*c);self.redraw();
                }
                self.emit("native_wheel_eyedropper");
            }
        }catch(...){++self.errors;}
    }
    bool pointer_event(std::uintptr_t picker,std::uintptr_t event,bool pen){
        if(picker!=picker_.object||!valid_impl())return false;
        const auto& h=ht();
        std::array<std::byte,256> snapshot{};std::array<int,2> point{};
        unsigned id=0;
        if(pen){invoke<void>(h.fn_pen_event_unpack,snapshot.data(),event);id=invoke<unsigned>(h.fn_event_get_type,event);
            invoke<void>(h.fn_pen_event_pos,snapshot.data(),point.data());invoke<void>(h.fn_pen_event_dtor,snapshot.data());}
        else{invoke<void>(h.fn_mouse_event_unpack,snapshot.data(),event);id=invoke<unsigned>(h.fn_view_get_flags,snapshot.data());
            invoke<void>(h.fn_mouse_event_pos,snapshot.data(),point.data());invoke<void>(h.fn_mouse_event_dtor,snapshot.data());}
        const auto down=pen?atom_pen_down_:atom_mouse_down_;
        const auto dblclick=pen?0u:atom_mouse_dblclick_;
        const auto up=pen?atom_pen_up_:atom_mouse_up_;
        const bool is_press=(id==down)||(!pen&&id==dblclick);
        bool& pressed=pen?pen_pressed_:pressed_;
        if(is_press){
            if(!button_hit_test(picker,point)){
                if(pressed){pressed=false;redraw();}
                return false;
            }
            hovered_=true;pressed=true;switch_mode();return true;
        }
        if(pressed){
            if(id==up){
                pressed=false;
                hovered_=button_hit_test(picker,point);
                redraw();
            }
            return true;
        }
        if(pen){
            if(id==atom_pen_move_){
                const bool hit=button_hit_test(picker,point);
                if(hovered_!=hit){hovered_=hit;redraw();}
                return false;
            }
        }
        return false;
    }
    void hover_event(std::uintptr_t picker,std::uintptr_t event){
        if(picker!=picker_.object)return;
        // Fast path while actively dragging inside the color wheel (not pressing our button):
        // skip snapshot unpack, atom checks, and ReadProcessMemory hit-testing completely.
        if(!hovered_&&!pressed_&&(GetAsyncKeyState(VK_LBUTTON)&0x8000)!=0)return;
        if(!valid_impl())return;
        const auto& h=ht();
        std::array<std::byte,256> snapshot{};std::array<int,2> point{};
        invoke<void>(h.fn_mouse_event_unpack,snapshot.data(),event);
        const unsigned id=invoke<unsigned>(h.fn_view_get_flags,snapshot.data());
        invoke<void>(h.fn_mouse_event_pos,snapshot.data(),point.data());
        invoke<void>(h.fn_mouse_event_dtor,snapshot.data());
        bool next_hover=hovered_;
        bool next_pressed=pressed_;
        if(id==atom_mouse_leave_){
            next_hover=false;
            if(next_pressed&&(GetAsyncKeyState(VK_LBUTTON)&0x8000)==0)next_pressed=false;
        }else if(id==atom_mouse_enter_||id==atom_mouse_move_){
            next_hover=button_hit_test(picker,point);
            if(next_pressed&&(GetAsyncKeyState(VK_LBUTTON)&0x8000)==0)next_pressed=false;
        }else return;
        if(next_hover!=hovered_||next_pressed!=pressed_){
            hovered_=next_hover;pressed_=next_pressed;redraw();
        }
    }
    static void mouse_move_callback(std::uintptr_t picker,std::uintptr_t event){
        if(owner_thread_.load(std::memory_order_acquire)==GetCurrentThreadId()){
            std::lock_guard lock(mutex());auto* self=current();
            try{if(self)self->hover_event(picker,event);}catch(...){if(self)++self->errors;}
        }
        invoke<void>(ht().fn_wheel_paint_triangle,picker,event);
    }
    static void mouse_callback(std::uintptr_t picker,std::uintptr_t event){
        bool handled=false;
        if(owner_thread_.load(std::memory_order_acquire)==GetCurrentThreadId()){
            std::lock_guard lock(mutex());auto* self=current();
            try{if(self)handled=self->pointer_event(picker,event,false);}catch(...){if(self)++self->errors;}
        }
        if(!handled)invoke<void>(ht().fn_wheel_paint_ring,picker,event);
    }
    static void pen_callback(std::uintptr_t picker,std::uintptr_t event){
        bool handled=false;
        if(owner_thread_.load(std::memory_order_acquire)==GetCurrentThreadId()){
            std::lock_guard lock(mutex());auto* self=current();
            try{if(self)handled=self->pointer_event(picker,event,true);}catch(...){if(self)++self->errors;}
        }
        if(!handled)invoke<void>(ht().fn_wheel_paint_square,picker,event);
    }
    void paint(){
        Math fp;const auto& h=ht();std::array<int,2> size{};std::uintptr_t surface=0;int icc=0;float ratio=0;
        if(!valid_impl()||!read(impl_+0x68,size)||size[0]<1||size[1]<1||size[0]>8192||size[1]>8192
            ||!read(impl_+0x70,surface)||!surface||!read(impl_+0x94,ratio))return;
        if(h.fn_color_commit&&!read(impl_+0xa0,icc))return;
        const auto scale=invoke<double>(h.fn_view_get_scale,picker_.object);
        const auto button=native_ui::wheel_button(scale,size[0],size[1]);
        const bool cur_hsv_mode=hsv_mode();
        if(cur_hsv_mode!=last_hsv_mode_){
            last_hsv_mode_=cur_hsv_mode;
            if(cur_hsv_mode&&vhsv_){
                // Returned from HLS triangle into square while V-HSV is active:
                // place the selection marker and sliders at exact V-HSV coords for current RGB.
                if(const auto rgb=model_rgb())if(const auto c=native_ui::from_rgb(*rgb,coordinates().h)){
                    remembered_=false;set_coordinates(*c);sync_sliders(*c,true);
                }
            }else if(!cur_hsv_mode&&vhsv_){
                // Entered HLS triangle: sync HSV sliders back to native HSV until returning.
                remembered_=false;
                if(slider_hsv_mode()&&slider_model_.object){
                    Raw hsv{};
                    invoke<void>(h.fn_color_model_get_rgb,slider_model_.object,&hsv);
                    sync_sliders(native_ui::decode_coordinates(hsv),true);
                }
            }
        }
        const bool active_vhsv=vhsv_&&cur_hsv_mode;
        // Preserve the button's V-HSV/HSV icon style even while CSP is showing the HLS triangle,
        // so clicking CSP's native HLS switch button does not morph our icon to HSV style.
        const bool icon_vhsv=vhsv_;
        const bool target_vhsv=cur_hsv_mode?!vhsv_:vhsv_;
        {
            std::array<std::byte,320> access{};invoke<void>(h.fn_image_surface_ctor,access.data(),surface);
            struct Cleanup{std::array<std::byte,320>& a;~Cleanup(){invoke<void>(ht().fn_image_surface_dtor,a.data());}} cleanup{access};
            invoke<void>(h.fn_image_surface_draw,access.data(),1);
            const auto pixel=[&](int x,int y){invoke<void>(h.fn_image_surface_alloc,access.data(),x,y);return invoke<unsigned char*>(h.fn_image_surface_pixels,access.data());};
            if(active_vhsv){
                const float border=invoke<float>(h.fn_wheel_calc_metrics,impl_);
                const float inner=invoke<float>(h.fn_wheel_calc_radius,impl_);
                const float handle=invoke<float>(h.fn_wheel_calc_inner_radius,impl_);
                const float half=std::sqrt(.5f)*((inner-handle)-border)*ratio;
                const native_ui::Square q{size[0]*.5f,size[1]*.5f,half,border,
                    native_ui::native_sample_phase(size[0],half,border),native_ui::native_sample_phase(size[1],half,border)};
                const float hue=coordinates().h;
                if(std::isfinite(half)&&half>1&&half<(std::min)(size[0],size[1])){
                    unsigned char probe_r=128,probe_g=64,probe_b=192;
                    const bool icc_active=h.fn_color_commit!=0&&icc!=0&&invoke<int>(h.fn_color_commit,&probe_r,&probe_g,&probe_b)!=0;
                    const int x0=(std::max)(0,int(std::floor(q.cx-half))),x1=(std::min)(size[0],int(std::ceil(q.cx+half)));
                    const int y0=(std::max)(0,int(std::floor(q.cy-half))),y1=(std::min)(size[1],int(std::ceil(q.cy+half)));
                    for(int y=y0;y<y1;++y)for(int x=x0;x<x1;++x){
                        const auto coords=native_ui::square_color(q,x,y,hue);if(!coords)continue;
                        const auto request=native_ui::to_request(*coords);const auto rgb=request?forward(*request,Model::SaiVhsv):std::nullopt;
                        if(!rgb)continue;auto* p=pixel(x,y);if(!p)continue;
                        p[0]=static_cast<unsigned char>(std::lround(rgb->b*255));p[1]=static_cast<unsigned char>(std::lround(rgb->g*255));
                        p[2]=static_cast<unsigned char>(std::lround(rgb->r*255));
                        if(icc_active)invoke<int>(h.fn_color_commit,p+2,p+1,p);
                    }
                }
            }
            if(button.size){
                const auto bg=read_theme_rgb(6,{53,53,53});
                const bool dark=(int(bg.r)+int(bg.g)+int(bg.b))<384;
                native_ui::ButtonTheme button_theme{};
                button_theme.dark=dark;
                // CSP native UI accent blue from PWThemePalette index 56 (0x38, #3CA0FF);
                // highlights the icon's own color on hover/press with no background box.
                button_theme.accent=read_theme_rgb(56,{60,160,255});
                const auto state=(pressed_||pen_pressed_)?native_ui::ButtonState::Pressed
                                :(hovered_?native_ui::ButtonState::Hovered:native_ui::ButtonState::Normal);
                const auto same_rgb=[](native_ui::IconRgb a,native_ui::IconRgb b){return a.r==b.r&&a.g==b.g&&a.b==b.b;};
                if(button_cache_.size!=button.size||button_cache_.scale!=scale||button_cache_.icon_vhsv!=icon_vhsv
                    ||button_cache_.state!=state||button_cache_.dark!=dark
                    ||!same_rgb(button_cache_.accent,button_theme.accent)||!same_rgb(button_cache_.bg,bg)
                    ||button_cache_.pixels.size()!=static_cast<std::size_t>(button.size)*static_cast<std::size_t>(button.size)){
                    button_cache_.pixels.resize(static_cast<std::size_t>(button.size)*static_cast<std::size_t>(button.size));
                    for(int y=0;y<button.size;++y)for(int x=0;x<button.size;++x){
                        native_ui::IconRgb rgb{};
                        const bool painted=native_ui::wheel_button_pixel(x,y,button.size,scale,icon_vhsv,state,button_theme,bg.r,bg.g,bg.b,rgb);
                        button_cache_.pixels[static_cast<std::size_t>(y)*static_cast<std::size_t>(button.size)+static_cast<std::size_t>(x)]=
                            {rgb.r,rgb.g,rgb.b,painted?static_cast<unsigned char>(1):static_cast<unsigned char>(0)};
                    }
                    button_cache_.size=button.size;button_cache_.scale=scale;button_cache_.icon_vhsv=icon_vhsv;
                    button_cache_.state=state;button_cache_.dark=dark;button_cache_.accent=button_theme.accent;button_cache_.bg=bg;
                }
                for(int y=0;y<button.size;++y)for(int x=0;x<button.size;++x){
                    const auto& cached=button_cache_.pixels[static_cast<std::size_t>(y)*static_cast<std::size_t>(button.size)+static_cast<std::size_t>(x)];
                    if(!cached.painted)continue;
                    auto* p=pixel(button.x+x,button.y+y);if(!p)continue;
                    if(p[2]==bg.r&&p[1]==bg.g&&p[0]==bg.b){
                        p[0]=cached.b;p[1]=cached.g;p[2]=cached.r;
                    }else{
                        native_ui::IconRgb rgb{};
                        if(native_ui::wheel_button_pixel(x,y,button.size,scale,icon_vhsv,state,button_theme,p[2],p[1],p[0],rgb)){
                            p[0]=rgb.b;p[1]=rgb.g;p[2]=rgb.r;
                        }
                    }
                }
            }
        }
        if(button.size){
            std::array<int,4> rect{};
            if(read(impl_+0x58,rect))sync_tooltip(native_ui::wheel_button_logical_rect(rect,button,scale),target_vhsv);
        }else{
            clear_tooltip();
        }
        ++renders;
    }
    static void render_callback(std::uintptr_t impl){
        invoke<void>(ht().fn_wheel_mode_dispatch,impl);
        if(owner_thread_.load(std::memory_order_acquire)!=GetCurrentThreadId())return;
        std::lock_guard lock(mutex());
        auto* self=current();if(!self||impl!=self->impl_)return;
        try{self->paint();}catch(...){++self->errors;}
    }
    bool prepare(){
        if(prepared_)return callback_base_==base_;
        HMODULE pin{};
        if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,reinterpret_cast<LPCWSTR>(&render_callback),&pin))return false;
        auto rollback=[&](){
            for(auto& r:redirects_)r.reset_uninstalled();
            for(auto& s:slots_)s.reset_uninstalled();
        };
        const auto& h=ht();
        const std::array<std::uint32_t,7> site_rvas{
            h.wheel_redirects[0],h.wheel_redirects[1],h.wheel_redirects[2],h.wheel_redirects[3],
            h.slider_redirects[0],h.slider_redirects[1],h.slider_redirects[2]};
        const std::array<std::uint32_t,7> expected_targets{
            h.fn_color_model_apply_a,h.fn_color_model_apply_b,h.fn_wheel_hit_test,h.fn_wheel_hit_test,
            h.fn_color_model_apply_a,h.fn_color_model_apply_b,h.fn_slider_on_draw};
        const std::array<void*,7> targets{reinterpret_cast<void*>(&selected_callback),reinterpret_cast<void*>(&targeted_callback),
            reinterpret_cast<void*>(&refresh_callback),reinterpret_cast<void*>(&refresh_callback),
            reinterpret_cast<void*>(&slider_selected_callback),reinterpret_cast<void*>(&slider_targeted_callback),reinterpret_cast<void*>(&slider_refresh_callback)};
        for(unsigned i=0;i<redirects_.size();++i){
            if(!redirects_[i].prepare_target(base_+site_rvas[i],5,1,base_+expected_targets[i],targets[i])){rollback();return false;}
        }
        if(!slots_[0].prepare(base_+h.vt_pw_color_picker_impl+h.slot_picker_render,base_+h.fn_wheel_mode_dispatch,reinterpret_cast<void*>(&render_callback))
            ||!slots_[1].prepare(base_+h.vt_pw_color_picker_ctrl+h.slot_picker_mouse,base_+h.fn_wheel_paint_ring,reinterpret_cast<void*>(&mouse_callback))
            ||!slots_[2].prepare(base_+h.vt_pw_color_picker_ctrl+h.slot_picker_pen,base_+h.fn_wheel_paint_square,reinterpret_cast<void*>(&pen_callback))
            ||!slots_[3].prepare(base_+h.vt_pw_color_slider+h.slot_slider_draw,base_+h.fn_slider_view_draw,reinterpret_cast<void*>(&slider_render_callback))
            ||!slots_[4].prepare(base_+h.vt_pw_color_picker_ctrl+h.slot_picker_mousemove,base_+h.fn_wheel_paint_triangle,reinterpret_cast<void*>(&mouse_move_callback))){
            rollback();return false;
        }
        callback_base_=base_;
        prepared_=true;return true;
    }
public:
    bool color_dialog_open_=false,dialog_commit_pending_=false;
    unsigned dialog_target_=0xffffffffu;
    palette::Response palette_request(const palette::Request& request){
        std::lock_guard lock(mutex());Math fp;palette::Response result{};
        result.sequence=request.sequence;result.epoch=palette_epoch_;result.pid=GetCurrentProcessId();
        if(request.operation==3||request.operation==4){
            // Read either slot without switching or rewriting it. Selection uses
            // CSP's own notification-producing method, only on its UI thread.
            unsigned active=0xffffffffu;
            if(current()!=this||!valid_impl()||!read(model_.object+0x70,active))return result;
            result.target=request.target;
            if(color_dialog_open_){result.status=palette::busy;return result;}
            if(request.operation==4){
                if(request.epoch!=palette_epoch_){result.status=palette::stale;return result;}
                const auto& h=ht();
                if(!h.is_profile_v2){
                    constexpr std::array<unsigned char,32> expected={0x48,0x89,0x5c,0x24,0x8,0x48,0x89,0x6c,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x57,0x48,0x83,0xec,0x50,0x41,0x8b,0xe8,0x8b,0xf2,0x48,0x8b,0xf9,0x39,0x51,0x70,0x74};
                    std::array<unsigned char,32> actual{};
                    if(!read(base_+0x1bff670,actual)||actual!=expected){result.status=palette::disabled;return result;}
                }
                const auto main_before=record_rgb(model_.object,0),sub_before=record_rgb(model_.object,1);
                if(!main_before||!sub_before){result.status=palette::failed;return result;}
                invoke<void>(h.fn_color_model_select_target,model_.object,request.target,1);
                if(!read(model_.object+0x70,active)||active!=request.target
                    ||record_rgb(model_.object,0)!=main_before||record_rgb(model_.object,1)!=sub_before){result.status=palette::failed;return result;}
            }
            const auto rgb=record_rgb(model_.object,static_cast<int>(request.target));
            if(!rgb){result.status=palette::failed;return result;}
            const bool selected=active==request.target&&vhsv_enabled();
            const auto c=selected?selected_coordinates(*rgb):native_ui::from_rgb(*rgb,0);
            if(!c){result.status=palette::failed;return result;}
            result.status=palette::ok;result.mode=selected?1:0;result.rgb=*rgb;
            result.h=c->h;result.s=c->s;result.v=c->v;
            // Only the new operations use the reserved word: 0=transparent,
            // 1=main, 2=sub. V1 read/write responses retain reserved=0.
            result.reserved=active<2?active+1:0;
            result.revision=palette_revision_;return result;
        }
        const auto rgb=model_rgb();unsigned target=0xffffffffu;read(model_.object+0x70,target);
        result.target=target;result.mode=vhsv_enabled()?1:0;
        if(current()!=this||!rgb||target>1||!vhsv_enabled()){result.status=palette::disabled;return result;}
        if(color_dialog_open_){result.status=palette::busy;return result;}
        if(request.operation==2){
            if(request.epoch!=palette_epoch_||request.target!=target){result.status=palette::stale;++palette_rejections_;return result;}
            const auto encoded=native_ui::encode_coordinates({request.h,request.s,request.v});
            const auto previous=selected_coordinates(*rgb);
            const auto previous_encoded=previous?native_ui::encode_coordinates(*previous):std::nullopt;
            const auto before_errors=errors;
            // Equal RGB is insufficient in the clipped part of V-HSV. Only an
            // identical full coordinate is an echo that needs no native write.
            if(encoded&&previous_encoded&&*encoded==*previous_encoded)++palette_noops_;
            else{
                if(!encoded||!write_color(model_.object,target,*encoded,1)||errors!=before_errors){result.status=palette::failed;++palette_rejections_;return result;}
                redraw();++palette_writes_;
                if(palette_writes_==1||palette_writes_%32==0)emit("native_palette_selection");
            }
        }else ++palette_reads_;
        const auto actual=model_rgb();
        const auto c=actual?selected_coordinates(*actual):std::nullopt;
        if(!actual||!c){result.status=palette::failed;return result;}
        result.status=palette::ok;result.h=c->h;result.s=c->s;result.v=c->v;result.rgb=*actual;
        if(result.target!=palette_previous_.target||result.mode!=palette_previous_.mode||result.rgb!=palette_previous_.rgb
            ||result.h!=palette_previous_.h||result.s!=palette_previous_.s||result.v!=palette_previous_.v)++palette_revision_;
        result.revision=palette_revision_;palette_previous_=result;return result;
    }
    static palette::Response palette_callback(void* context,const palette::Request& request){
        return static_cast<NativeWheelTrial*>(context)->palette_request(request);
    }
    bool vhsv_enabled()const noexcept override{return vhsv_&&hsv_mode();}
    std::optional<native_ui::Selection> begin_color_dialog()override{
        std::lock_guard lock(mutex());Math fp;
        if(!vhsv_enabled()||color_dialog_open_)return {};
        const auto rgb=model_rgb();if(!rgb)return {};
        const auto c=selected_coordinates(*rgb);if(!c)return {};
        if(!read(model_.object+0x70,dialog_target_)||dialog_target_>1)return {};
        color_dialog_open_=true;dialog_commit_pending_=false;
        return native_ui::Selection{*c,*rgb};
    }
    void preview_color_dialog(native_ui::Selection selection)override{
        std::lock_guard lock(mutex());
        if(!color_dialog_open_||!native_ui::valid(selection.coordinates))return;
        requested_=selection.coordinates;selected_rgb_=selection.rgb;remembered_=true;
    }
    void end_color_dialog(std::optional<native_ui::Selection> selection)override{
        std::lock_guard lock(mutex());Math fp;color_dialog_open_=false;
        unsigned target=0xffffffffu;read(model_.object+0x70,target);
        if(!selection||target!=dialog_target_||!vhsv_enabled()){
            dialog_commit_pending_=false;remembered_=false;return;
        }
        requested_=selection->coordinates;selected_rgb_=selection->rgb;remembered_=true;dialog_commit_pending_=true;
        if(model_rgb()==std::optional(selected_rgb_)){
            set_coordinates(requested_);sync_sliders(requested_,true);redraw();
        }
        emit("native_wheel_dialog_finish");
    }
    const char* status="not_prepared";
    std::uint64_t writes=0,renders=0,switches=0,errors=0;
    explicit NativeWheelTrial(std::ostream* log):log_(log){}
    ~NativeWheelTrial(){shutdown();}
    // Integration entry point. Use the same checked transition as the native
    // H/V button, retaining RGB and avoiding a synthetic mouse operation.
    bool set_vhsv_mode(bool enabled){
        std::lock_guard lock(mutex());
        if(current()!=this||!installed_)return false;
        if(!hsv_mode()){
            vhsv_=enabled;
            redraw();
            status=vhsv_?"native_VHSV_pending_HLS":"native_HSV_pending_HLS";
            emit("native_wheel_mode");
            return true;
        }
        return vhsv_==enabled||switch_mode(enabled);
    }
    bool begin(std::uintptr_t base,std::uintptr_t slider_root){
        std::lock_guard lock(mutex());base_=base;bounds_=vhsv::query_pe_section_bounds(base);thread_=GetCurrentThreadId();
        if(owner_.load(std::memory_order_acquire))return false;
        const auto& h=ht();
        if(!h.is_profile_v2){
            for(const auto& s:native_wheel_signatures){std::array<unsigned char,32> actual{};
                if(!read(base_+s.rva,actual)||actual!=s.bytes){status="wheel_code_differs";return false;}}
            for(const auto& s:native_slider_signatures){std::array<unsigned char,32> actual{};
                if(!read(base_+s.rva,actual)||actual!=s.bytes){status="slider_code_differs";return false;}}
        }
        if(!discover())return false;
        if(!bind_sliders(slider_root)){status="native_slider_binding_differs";return false;}
        if(!wheel_mode_supported()){status="native_HSV_square_required";return false;}
        last_hsv_mode_=hsv_mode();
        if(!prepare()){status="wheel_redirect_preparation_failed";return false;}
        atom_mouse_down_=invoke<unsigned>(h.fn_get_atom_id,base_+h.rva_atom_mouse_down);
        atom_mouse_dblclick_=invoke<unsigned>(h.fn_get_atom_id,base_+h.rva_atom_mouse_dblclick);
        atom_mouse_up_=invoke<unsigned>(h.fn_get_atom_id,base_+h.rva_atom_mouse_up);
        atom_mouse_enter_=invoke<unsigned>(h.fn_get_atom_id,base_+h.rva_atom_mouse_enter);
        atom_mouse_leave_=invoke<unsigned>(h.fn_get_atom_id,base_+h.rva_atom_mouse_leave);
        atom_mouse_move_=invoke<unsigned>(h.fn_get_atom_id,base_+h.rva_atom_mouse_move);
        atom_pen_down_=invoke<unsigned>(h.fn_get_atom_id,base_+h.rva_atom_pen_down);
        atom_pen_up_=invoke<unsigned>(h.fn_get_atom_id,base_+h.rva_atom_pen_up);
        atom_pen_move_=invoke<unsigned>(h.fn_get_atom_id,base_+h.rva_atom_pen_move);
        installed_=true;restored=false;
        owner_thread_.store(thread_,std::memory_order_release);
        owner_.store(this,std::memory_order_release);
        for(auto& r:redirects_)if(!r.install()){status="wheel_call_redirect_failed";shutdown();return false;}
        for(auto& s:slots_)if(!s.install()){status="wheel_virtual_redirect_failed";shutdown();return false;}
        observer_=std::make_unique<NativeEventTrial>(&notice,this,false,&notice_fast_filter);
        if(!observer_->arm(base_,true)){status="wheel_notifications_failed";shutdown();return false;}
        palette_epoch_=static_cast<std::uint32_t>(GetTickCount64())^GetCurrentProcessId();if(!palette_epoch_)palette_epoch_=1;
        palette_online_=palette_pipe_.start(&palette_callback,this);
        status="native_wheel_H_button_ready";redraw();emit("native_wheel_enabled");return true;
    }
    bool restore()noexcept{
        std::lock_guard lock(mutex());bool ok=true;
        try{
            if(vhsv_&&hsv_mode())ok=switch_mode();
            else if(vhsv_){
                vhsv_=false;remembered_=false;
                if(slider_hsv_mode()&&slider_model_.object){
                    Raw hsv{};
                    invoke<void>(ht().fn_color_model_get_rgb,slider_model_.object,&hsv);sync_sliders(native_ui::decode_coordinates(hsv),true);
                }
            }
        }catch(...){ok=false;++errors;}
        detach();
        try{if(prepared_&&callback_base_==base_&&valid_impl())redraw();}catch(...){ok=false;}
        release_sliders();release(model_);release(circle_);picker_={};impl_=0;
        return ok&&restored;
    }
    bool restored=true;
    void detach()noexcept{
        std::lock_guard lock(mutex());
        clear_tooltip();
        hovered_=false;pressed_=false;pen_pressed_=false;
        palette_pipe_.stop();palette_online_=false;
        if(observer_){observer_->stop();observer_.reset();}
        auto* expected=this;
        if(owner_.compare_exchange_strong(expected,nullptr,std::memory_order_acq_rel))
            owner_thread_.store(0,std::memory_order_release);
        if(installed_){restored=true;for(auto& p:redirects_)if(!p.restore())restored=false;
            for(auto& p:slots_)if(!p.restore())restored=false;installed_=false;emit("native_wheel_detached");}
    }
    void shutdown()noexcept{
        std::lock_guard lock(mutex());detach();
        // No paint or deferred redraw during SDK teardown.
        release_sliders();release(model_);release(circle_);picker_={};impl_=0;
    }
};
}
