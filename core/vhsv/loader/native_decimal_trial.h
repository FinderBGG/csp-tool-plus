#pragma once
#include "bridge/csp_host_table.h"
#include "loader/native_decimal_signatures.h"
#include "loader/native_ui_redirect.h"
#include "loader/native_ui_slot.h"
#include <atomic>
#include <mutex>
#include <cstdio>
#include "ui/native_decimal_policy.h"
#include "ui/native_dialog_precision.h"
#include "ui/dialog_display_policy.h"
#include "ui/native_dialog_selection.h"
#include <windows.h>
#include <array>
#include <algorithm>
#include <cstring>
#include <cstdint>
#include <ostream>
#include <stdexcept>
#include <vector>
#include <xmmintrin.h>

namespace vhsv::loader {
// 5.1.5-only native precision and modal V-HSV adapter. Scoped UI redirects;
// no external process writes, floating controls or canvas access.
class NativeDecimalTrial {
    struct Shared {std::uintptr_t object=0,control=0;bool operator==(const Shared&)const=default;};
    struct Counts {std::uintptr_t vtable=0;long strong=0,weak=0;};
    struct Range {int first=0,length=0;bool operator==(const Range&)const=default;};
    struct alignas(8) String {std::array<std::byte,48> data{};};
    struct Row {
        Shared set,slider,popup;Range range;int bits=0,component=0;double scale=0;
        String format;bool format_initialized=false,modified=false;
        int last_display_int=-1;bool has_display_int=false;
    };
    struct Math {unsigned saved=_mm_getcsr();Math(){_mm_setcsr(0x1f80);}~Math(){_mm_setcsr(saved);}};
    std::uintptr_t base_=0;DWORD thread_=0;Shared root_{},view_{};
    vhsv::PeSectionBounds bounds_{};
    std::array<Row,3> rows_{};bool active_=false;
    mutable std::uint32_t panel_vtable_hits_=0,panel_last_flags_=0,skipped_large_regions_=0;
    mutable const char* panel_reject_stage_="none";
    static const vhsv::HostTable& ht()noexcept{return vhsv::host_table();}
    template<class T>static bool read(std::uintptr_t p,T& value)noexcept{
        SIZE_T n=0;return p&&ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(p),&value,sizeof value,&n)&&n==sizeof value;
    }
    static bool bytes(std::uintptr_t p,void* out,std::size_t n)noexcept{
        SIZE_T got=0;return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(p),out,n,&got)&&got==n;
    }
    bool type(std::uintptr_t p,std::uint32_t vt)const noexcept{
        std::uintptr_t value=0;return read(p,value)&&value==base_+vt;
    }
    bool counts(Shared p)const noexcept{
        Counts c{};std::array<std::uintptr_t,3> methods{};
        if(!p.object||!p.control||p.control%8||!read(p.control,c)||c.strong<1||c.strong>1000000||c.weak<1||c.weak>1000000
           ||!bounds_.in_rdata(c.vtable)||!read(c.vtable,methods))return false;
        return std::all_of(methods.begin()+1,methods.end(),[&](auto f){return bounds_.in_text(f);});
    }
    static void add(Shared p){InterlockedIncrement(reinterpret_cast<volatile long*>(p.control+8));}
    static void release(Shared& p)noexcept{
        const auto held=p;p={};if(!held.control)return;
        auto count=reinterpret_cast<volatile long*>(held.control+8);
        if(InterlockedDecrement(count)==0){
            const auto table=*reinterpret_cast<std::uintptr_t*>(held.control);
            using Destroy=void(*)(std::uintptr_t);
            reinterpret_cast<Destroy>(*reinterpret_cast<std::uintptr_t*>(table+8))(held.control);
            if(InterlockedDecrement(reinterpret_cast<volatile long*>(held.control+12))==0)
                reinterpret_cast<Destroy>(*reinterpret_cast<std::uintptr_t*>(table+16))(held.control);
        }
    }
    template<class Result,class... Args>Result call(std::uint32_t rva,Shared p,Args... args)const{
        // CSP's wrappers consume a by-value shared pointer passed indirectly.
        // Only this copied reference is transferred; the retained root owns all children.
        add(p);return reinterpret_cast<Result(*)(Shared*,Args...)>(base_+rva)(&p,args...);
    }
    template<class Result,class... Args>Result direct(std::uint32_t rva,Args... args)const{
        return reinterpret_cast<Result(*)(Args...)>(base_+rva)(args...);
    }
    Range get_range(Shared p)const{
        // Original ABI returns two packed signed 32-bit fields in RAX. Do not
        // let the C++ nontrivial-aggregate return rules add a hidden sret pointer.
        const auto packed=call<std::uint64_t>(ht().fn_dec_slider_get_range,p);
        Range result{};static_assert(sizeof result==sizeof packed);
        std::memcpy(&result,&packed,sizeof result);return result;
    }
    bool code_matches()const noexcept{
        if(ht().is_profile_v2)return true;
        for(const auto& s:native_decimal_signatures){
            std::array<unsigned char,32> actual{},expected{};
            auto nibble=[](char c){return c<='9'?c-'0':c-'a'+10;};
            for(unsigned i=0;i<32;++i)expected[i]=static_cast<unsigned char>(nibble(s.hex[2*i])*16+nibble(s.hex[2*i+1]));
            if(!read(base_+s.rva,actual))return false;
            if(actual==expected)continue;
            // NativeDecimalTrial only invokes 0x19d3cd0 through a call-site redirect
            // (0x1a60245) and never patches its prologue. Allow CSP_BrushLab.dll's
            // MinHook 5-byte E9 inline detour at 0x19d3cd0 when all remaining 27 bytes
            // [5..31] match CSP 5.1.5 identically.
            if(s.rva==0x19d3cd0&&actual[0]==0xe9&&std::memcmp(actual.data()+5,expected.data()+5,27)==0)continue;
            return false;
        }
        return true;
    }
    bool graph(std::uintptr_t p,Shared& self,Shared& view,std::array<Row,3>& rows)const{
        if(!type(p,ht().vt_pw_color_selection_view)||!read(p+0x18,self)||self.object!=p||!counts(self)){panel_reject_stage_="self";return false;}
        if(!read(p+ht().off_selection_view_sliders,view)||!type(view.object,ht().vt_pw_color_sliders_view)||!counts(view)){panel_reject_stage_="view";return false;}
        std::uintptr_t model=0;std::uint32_t flags=0;std::array<std::uintptr_t,3> vec{};
        if(!read(p+ht().off_selection_view_model,model)||!type(model,ht().vt_pw_color_selection_model)){panel_reject_stage_="model";return false;}
        if(!read(view.object+ht().off_sliders_view_flags,flags)){panel_reject_stage_="flags_read";return false;}
        panel_last_flags_=flags;
        if(flags!=0x11){panel_reject_stage_="flags";return false;}
        if(!read(view.object+ht().off_sliders_view_vec,vec)||!vec[0]||vec[1]!=vec[0]+64||vec[2]<vec[1]||vec[2]-vec[0]>256){panel_reject_stage_="vec";return false;}
        for(unsigned i=0;i<3;++i){auto& r=rows[i];
            if(!read(vec[0]+16*i,r.set)||!type(r.set.object,ht().vt_pw_color_slider_set)||!counts(r.set)
               ||!read(r.set.object+0x240,r.slider)||!type(r.slider.object,ht().vt_pw_color_slider)||!counts(r.slider)
               ||!read(r.set.object+0x280,r.popup)||!type(r.popup.object,ht().vt_pw_spin_button)||!counts(r.popup)){panel_reject_stage_="row";return false;}
        }
        return true;
    }
    bool discover(){
        // UI-thread-only bounded discovery. Skip huge (>256 MB) canvas allocations
        // and scan small/medium private heaps first; require one complete panel graph.
        struct Region{std::uintptr_t begin,end;};
        constexpr std::size_t kSmallRegionLimit=16ull*1024*1024;
        constexpr std::size_t kMediumRegionLimit=64ull*1024*1024;
        constexpr std::size_t kMaxRegionSize=256ull*1024*1024;
        constexpr std::uint64_t kMaxScanBytes=1ull*1024*1024*1024;
        constexpr ULONGLONG kMaxScanMs=3000;
        panel_vtable_hits_=0;panel_last_flags_=0;panel_reject_stage_="none";skipped_large_regions_=0;
        std::vector<Region> small_regions,medium_regions,large_regions;
        MEMORY_BASIC_INFORMATION info{};
        for(std::uintptr_t address=0;VirtualQuery(reinterpret_cast<void*>(address),&info,sizeof info);){
            const auto begin=reinterpret_cast<std::uintptr_t>(info.BaseAddress),end=begin+info.RegionSize;
            if(!info.RegionSize||end<=address)break;
            if(info.State==MEM_COMMIT&&info.Type==MEM_PRIVATE
                &&(info.Protect==PAGE_READWRITE||info.Protect==PAGE_WRITECOPY)){
                if(info.RegionSize<=kSmallRegionLimit)small_regions.push_back({begin,end});
                else if(info.RegionSize<=kMediumRegionLimit)medium_regions.push_back({begin,end});
                else if(info.RegionSize<=kMaxRegionSize)large_regions.push_back({begin,end});
                else ++skipped_large_regions_;
            }
            address=end;
        }
        std::vector<std::byte> chunk(1024*1024);
        const auto start=GetTickCount64();std::uint64_t scanned=0;unsigned found=0;
        const std::uintptr_t needle=base_+ht().vt_pw_color_selection_view;
        auto scan_tier=[&](const std::vector<Region>& regions)->bool{
            for(const auto& region:regions){
                for(auto p=region.begin;p<region.end;p+=chunk.size()){
                    const auto n=(std::min)(chunk.size(),static_cast<std::size_t>(region.end-p));scanned+=n;
                    if(scanned>kMaxScanBytes||GetTickCount64()-start>kMaxScanMs){status="scan_limit";return false;}
                    if(!bytes(p,chunk.data(),n))continue;
                    for(std::size_t off=0;off+8<=n;off+=8){std::uintptr_t word=0;std::memcpy(&word,chunk.data()+off,8);
                        if(word!=needle)continue;
                        ++panel_vtable_hits_;
                        Shared self{},view{};std::array<Row,3> rows{};
                        if(graph(p+off,self,view,rows)){if(++found!=1){status="ambiguous_native_panels";return false;}
                            root_=self;view_=view;rows_=rows;}
                    }
                }
            }
            return true;
        };
        if(!scan_tier(small_regions)){scan_bytes=scanned;return false;}
        if(found==0&&!scan_tier(medium_regions)){scan_bytes=scanned;return false;}
        if(found==0&&!scan_tier(large_regions)){scan_bytes=scanned;return false;}
        scan_bytes=scanned;
        if(found!=1){root_={};status="native_HSV_panel_not_found";return false;}
        add(root_);return true;
    }
    void popup_value(Row& r,int bits,int extent){
        const auto position=call<int>(ht().fn_slider_get_value,r.slider);
        const auto scaled=ui::decimal_display_value(position,bits,extent);
        if(!scaled)throw std::runtime_error("invalid native slider position");
        call<void>(ht().fn_dec_slider_on_change,r.popup,*scaled);
        call<void>(ht().fn_dec_slider_sync,r.popup);
        direct<void>(ht().fn_slider_set_layout,r.set.object);
    }
    void restore_row(Row& r){
        call<void>(ht().fn_dec_row_set_label,r.slider,r.bits);
        call<void>(ht().fn_dec_row_set_control,r.slider);
        call<void>(ht().fn_dec_slider_set_val,r.popup,&r.format);
        call<void>(ht().fn_dec_slider_set_scale,r.popup,r.scale);
        call<void>(ht().fn_dec_slider_set_step,r.popup,r.range.first,r.range.first+r.range.length);
        popup_value(r,r.bits,r.range.length);
        if(call<int>(ht().fn_dec_row_sync,r.slider)!=r.bits||get_range(r.popup)!=r.range||call<double>(ht().fn_dec_slider_set_range,r.popup)!=r.scale)
            throw std::runtime_error("native restore readback differs");
        r.modified=false;r.has_display_int=false;
    }
#include "loader/native_decimal_callbacks.inl"
public:
    const char* status="unprepared";std::uint64_t scan_bytes=0;
    NativeDecimalTrial()=default;NativeDecimalTrial(const NativeDecimalTrial&)=delete;
    ~NativeDecimalTrial(){shutdown();}
    bool active()const noexcept{return active_;}
    void set_color_link(native_ui::DialogColorLink* link)noexcept{
        std::lock_guard lock(callback_mutex());
        color_link_=link;
    }
    std::uintptr_t slider_root()const noexcept{return active_?root_.object:0;}
    bool begin(std::uintptr_t base,bool on_ui){
        if(!on_ui||root_.control){status="invalid_begin";return false;}
        Math fp;base_=base;bounds_=vhsv::query_pe_section_bounds(base);thread_=GetCurrentThreadId();
        if(!code_matches()){status="native_ui_code_differs";return false;}
        if(!discover()){root_={};return false;}
        for(unsigned i=0;i<3;++i){auto& r=rows_[i];
            r.component=call<int>(ht().fn_dec_row_update,r.slider);r.bits=call<int>(ht().fn_dec_row_sync,r.slider);
            r.range=get_range(r.popup);r.scale=call<double>(ht().fn_dec_slider_set_range,r.popup);
            if(r.component!=int(i+4)||r.bits!=16||r.range!=Range{0,i?100:360}||r.scale!=1){status="unexpected_native_properties";return false;}
            direct<void>(ht().fn_pw_string_init,&r.format);r.format_initialized=true;
            call<void>(ht().fn_dec_slider_set_format,r.popup,&r.format);
        }
        if(!install_redirects()){status="native_UI_redirect_install_failed";return false;}
        // Up to six significant digits covers 0..360 in 0.001 increments,
        // without a trailing decimal point/zeros or exponent in this domain.
        String decimal_format{};direct<void>(ht().fn_pw_string_from_ascii,&decimal_format,"%.6g");
        struct Cleanup{const NativeDecimalTrial& self;String& string;~Cleanup(){self.direct<void>(ht().fn_pw_string_destroy,&string);}} cleanup{*this,decimal_format};
        try{
            for(auto& r:rows_){
                r.modified=true;r.has_display_int=false;
                call<void>(ht().fn_dec_row_set_label,r.slider,ui::native_decimal_bits);
                call<void>(ht().fn_dec_row_set_control,r.slider);
                call<void>(ht().fn_dec_slider_set_val,r.popup,&decimal_format);
                call<void>(ht().fn_dec_slider_set_scale,r.popup,ui::native_decimal_scale);
                call<void>(ht().fn_dec_slider_set_step,r.popup,0,r.range.length*1000);
                popup_value(r,ui::native_decimal_bits,r.range.length*1000);
                if(call<int>(ht().fn_dec_row_sync,r.slider)!=ui::native_decimal_bits||get_range(r.popup)!=Range{0,r.range.length*1000}
                    ||call<double>(ht().fn_dec_slider_set_range,r.popup)!=ui::native_decimal_scale)throw std::runtime_error("native property readback differs");
            }
        }catch(...){restore();throw;}
        active_=true;status="native_HSV_decimals_enabled";return true;
    }
    bool restore()noexcept{
        if(!root_.control)return true;
        if(GetCurrentThreadId()!=thread_){status="restore_wrong_thread";return false;}
        Math fp;bool ok=detach_redirects();
        for(auto& r:rows_)if(r.modified){try{restore_row(r);}catch(...){ok=false;}}
        active_=false;status=ok?"native_HSV_decimals_restored":"native_restore_failed";return ok;
    }
    void shutdown()noexcept{
        // Detach producers before releasing any trial state. Pinned relay
        // callbacks already queued by native code then use the original routine.
        // Do not redraw the native controls during SDK teardown.
        detach_redirects();
        {
            std::lock_guard lock(callback_mutex());
            release_numeric();
            color_link_=nullptr;
        }
        for(auto& r:rows_)if(r.format_initialized){direct<void>(ht().fn_pw_string_destroy,&r.format);r.format_initialized=false;}
        release(root_);active_=false;
    }
    void log(std::ostream& out)const{
        out<<"\"native_decimal_status\":\""<<status<<"\",\"enabled\":"<<(active_?"true":"false")
           <<",\"owner_thread\":"<<thread_<<",\"scan_bytes\":"<<scan_bytes
           <<",\"panel_vtable_hits\":"<<panel_vtable_hits_<<",\"panel_last_flags\":"<<panel_last_flags_
           <<",\"panel_reject_stage\":\""<<panel_reject_stage_<<"\",\"skipped_large_regions\":"<<skipped_large_regions_<<",\"sliders\":[";
        for(unsigned i=0;i<3;++i){if(i)out<<',';const auto& r=rows_[i];
            out<<"{\"component\":"<<r.component<<",\"original_bits\":"<<r.bits<<",\"original_extent\":"<<r.range.length
               <<",\"modified\":"<<(r.modified?"true":"false")<<'}';}
        out<<"],\"integer_label_updates\":"<<label_updates_<<",\"dialog_decimal_controls\":"<<dialog_controls_
           <<",\"dialog_decimal_commits\":"<<dialog_commits_<<",\"callback_errors\":"<<callback_errors_
           <<",\"layout_format_reads\":"<<layout_format_reads_<<",\"layout_range_reads\":"<<layout_range_reads_
           <<",\"dialog_text_events\":"<<dialog_text_events_
           <<",\"display_formats\":"<<display_formats_
           <<",\"display_value_changes\":"<<display_value_changes_
           <<",\"display_edit_begins\":"<<display_edit_begins_<<",\"display_edit_ends\":"<<display_edit_ends_
           <<",\"vhsv_dialog_opens\":"<<vhsv_dialog_opens_<<",\"vhsv_dialog_edits\":"<<vhsv_dialog_edits_
           <<",\"vhsv_dialog_accepts\":"<<vhsv_dialog_accepts_<<",\"vhsv_dialog_cancels\":"<<vhsv_dialog_cancels_
           <<",\"numeric_editors\":"<<numeric_editors_<<",\"numeric_repaints\":"<<numeric_repaints_
           <<",\"saturation_caption_paints\":"<<saturation_caption_paints_
           <<",\"saturation_dialog_caption_paints\":"<<saturation_dialog_caption_paints_
           <<",\"saturation_caption_geometry_checks\":"<<saturation_caption_geometry_checks_
           <<",\"saturation_caption_geometry_mismatches\":"<<saturation_caption_geometry_mismatches_
           <<",\"redirect_failure_phase\":\""<<redirect_failure_phase_<<"\",\"prepare_failed_rva\":"<<prepare_failed_rva_
           <<",\"prepare_failed_index\":"<<prepare_failed_index_<<",\"install_failed_index\":"<<install_failed_index_
           <<",\"dialog_display_decimals\":false,\"dialog_decimals_while_editing\":true,\"display_hook_active\":false"
           <<",\"redirects_restored\":"<<(redirects_restored_?"true":"false")
           <<",\"last_dialog_input\":["<<last_dialog_input_[0]<<','<<last_dialog_input_[1]<<','<<last_dialog_input_[2]
           <<"],\"canvas_accessed\":false,\"precision_explicit_main_color_writes\":0";
    }
};
}
