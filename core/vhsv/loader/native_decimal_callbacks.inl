// Included inside NativeDecimalTrial. All callbacks are scoped by UI thread,
// active trial and the exact known native object/creation boundary.
struct Rational {std::int64_t numerator=0,denominator=1;};
inline static std::atomic<NativeDecimalTrial*> callback_owner_{nullptr};
inline static std::atomic<DWORD> callback_thread_{0};
static std::recursive_mutex& callback_mutex()noexcept{return native_ui_callback_mutex();}
inline static std::uintptr_t callback_base_=0;
inline static std::array<NativeUiRedirect,16> redirects_{};
inline static std::array<NativeUiSlot,4> display_slots_{};
inline static bool redirects_prepared_=false;
bool redirects_restored_=true,redirects_owned_=false;
inline static std::uint32_t prepare_failed_rva_=0;
inline static unsigned prepare_failed_index_=0xffffffffu;
const char* redirect_failure_phase_="none";
unsigned install_failed_index_=0xffffffffu;
bool prepare_one_target(unsigned index,std::uint32_t rva,unsigned size,unsigned displacement,std::uint32_t expected_target_rva,void* target){
    if(redirects_[index].prepare_target(base_+rva,size,displacement,base_+expected_target_rva,target))return true;
    prepare_failed_rva_=rva;prepare_failed_index_=index;return false;
}
std::uint64_t label_updates_=0,dialog_controls_=0,dialog_commits_=0,callback_errors_=0;
std::uint64_t layout_format_reads_=0,layout_range_reads_=0,dialog_text_events_=0;
std::array<double,3> last_dialog_input_{};
static NativeDecimalTrial* callback_owner()noexcept{
    auto* p=callback_owner_.load(std::memory_order_acquire);
    return p&&GetCurrentThreadId()==p->thread_?p:nullptr;
}
#include "loader/native_dialog_vhsv.inl"
#include "loader/native_saturation_caption.inl"
#include "loader/native_numeric_repaint.inl"
#include "loader/native_dialog_display.inl"
bool prepare_redirects(){
    if(redirects_prepared_)return callback_base_==base_;
    HMODULE pinned=nullptr;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
                          reinterpret_cast<LPCWSTR>(&label_callback),&pinned))return false;
    auto rollback=[&](){
        for(auto& r:redirects_)r.reset_uninstalled();
        for(auto& s:display_slots_)s.reset_uninstalled();
    };
    const auto& h=ht();
    const bool ok=
        prepare_one_target(0,h.dec_redirects[0],7,3,h.fn_dec_slider_paint,reinterpret_cast<void*>(&label_callback))&&
        prepare_one_target(1,h.dec_redirects[1],7,3,h.fn_dec_slider_paint,reinterpret_cast<void*>(&label_callback))&&
        prepare_one_target(2,h.dec_redirects[2],7,3,h.fn_dec_dialog_on_edit,reinterpret_cast<void*>(&dialog_callback))&&
        prepare_one_target(3,h.dec_redirects[3],5,1,h.fn_dec_dialog_update,reinterpret_cast<void*>(&dialog_config_callback))&&
        prepare_one_target(4,h.dec_redirects[4],5,1,h.fn_dec_slider_set_format,reinterpret_cast<void*>(&layout_format_callback))&&
        prepare_one_target(5,h.dec_redirects[5],5,1,h.fn_dec_slider_get_range,reinterpret_cast<void*>(&layout_range_callback))&&
        prepare_one_target(6,h.dec_redirects[6],5,1,h.fn_dec_spin_format,reinterpret_cast<void*>(&dialog_display_callback))&&
        prepare_modal_redirects()&&
        prepare_display_slots();
    if(!ok){rollback();return false;}
    callback_base_=base_;
    redirects_prepared_=true;
    return true;
}
bool install_redirects(){
    std::lock_guard lock(callback_mutex());
    if(!prepare_redirects()){redirect_failure_phase_="prepare";return false;}
    NativeDecimalTrial* expected=nullptr;
    if(!callback_owner_.compare_exchange_strong(expected,this,std::memory_order_acq_rel)){redirect_failure_phase_="owner";return false;}
    callback_thread_.store(thread_,std::memory_order_release);
    redirects_restored_=false;redirects_owned_=true;
    for(unsigned i=0;i<redirects_.size();++i)if(!redirects_[i].install()){
        redirect_failure_phase_="install";install_failed_index_=i;detach_redirects();return false;
    }
    for(unsigned i=0;i<display_slots_.size();++i)if(!display_slots_[i].install()){
        redirect_failure_phase_="display_slot_install";install_failed_index_=i;detach_redirects();return false;
    }
    return true;
}
bool detach_redirects()noexcept{
    std::lock_guard lock(callback_mutex());
    if(!redirects_owned_)return true;
    auto* expected=this;
    if(callback_owner_.compare_exchange_strong(expected,nullptr,std::memory_order_acq_rel))
        callback_thread_.store(0,std::memory_order_release);
    bool ok=true;for(auto& p:redirects_)if(!p.restore())ok=false;
    for(auto& p:display_slots_)if(!p.restore())ok=false;
    redirects_restored_=ok;if(ok)redirects_owned_=false;return ok;
}
static void layout_format_callback(Shared* popup,String* out){
    if(callback_thread_.load(std::memory_order_acquire)==GetCurrentThreadId()){
        std::lock_guard lock(callback_mutex());
        if(auto* self=callback_owner())for(auto& row:self->rows_)if(row.popup==*popup&&row.format_initialized){
            // The native layout measures the maximum raw popup value, without its
            // display scale. Use both original properties only at this measurement.
            try{self->direct<void>(ht().fn_pw_string_copy,out,&row.format);}
            catch(...){release(*popup);throw;}
            release(*popup);++self->layout_format_reads_;return;
        }
    }
    reinterpret_cast<void(*)(Shared*,String*)>(callback_base_+ht().fn_dec_slider_set_format)(popup,out);
}
static std::uint64_t layout_range_callback(Shared* popup){
    if(callback_thread_.load(std::memory_order_acquire)==GetCurrentThreadId()){
        std::lock_guard lock(callback_mutex());
        if(auto* self=callback_owner())for(auto& row:self->rows_)if(row.popup==*popup&&row.format_initialized){
            std::uint64_t packed=0;std::memcpy(&packed,&row.range,sizeof packed);
            release(*popup);++self->layout_range_reads_;return packed;
        }
    }
    return reinterpret_cast<std::uint64_t(*)(Shared*)>(callback_base_+ht().fn_dec_slider_get_range)(popup);
}
void integer_label(std::uintptr_t popup,Row& row){
    const auto value=call<int>(ht().fn_dec_slider_get_val,row.popup);
    const double scaled=value*call<double>(ht().fn_dec_slider_set_range,row.popup);
    if(!std::isfinite(scaled)||scaled<0||scaled>360)throw std::runtime_error("invalid label value");
    const int rounded=int(std::floor(scaled+.5));
    // Decimal precision scales raw slider range by 1000x; skip redundant SetText +
    // Invalidate + PWSliderSet layout re-measurement when the visible integer is unchanged.
    if(row.has_display_int&&row.last_display_int==rounded)return;
    Shared label{};
    if(!read(popup+0x268,label)||!counts(label))throw std::runtime_error("native label unavailable");
    char digits[24]{};
    std::snprintf(digits,sizeof digits,"%d",rounded);
    String text{};direct<void>(ht().fn_pw_string_from_ascii,&text,digits);
    try{call<void>(ht().fn_static_set_text,label,&text);direct<void>(ht().fn_view_invalidate,label.object);}
    catch(...){direct<void>(ht().fn_pw_string_destroy,&text);throw;}
    direct<void>(ht().fn_pw_string_destroy,&text);
    row.last_display_int=rounded;row.has_display_int=true;
    ++label_updates_;
}
static void label_callback(std::uintptr_t popup){
    if(callback_thread_.load(std::memory_order_acquire)==GetCurrentThreadId()){
        std::lock_guard lock(callback_mutex());
        auto* self=callback_owner();
        if(self)for(auto& row:self->rows_)if(row.popup.object==popup&&row.modified){
            try{Math fp;self->integer_label(popup,row);return;}catch(...){++self->callback_errors_;break;}
        }
    }
    reinterpret_cast<void(*)(std::uintptr_t)>(callback_base_+ht().fn_dec_slider_paint)(popup);
}
static void dialog_config_callback(std::uintptr_t config,Shared* parent,void* binding){
    NativeDecimalTrial* self=nullptr;
    Shared held{};
    if(callback_thread_.load(std::memory_order_acquire)==GetCurrentThreadId()){
        std::lock_guard lock(callback_mutex());
        self=callback_owner();
        // Native configuration consumes parent. Keep a separate lease only while
        // configuring this exact three-control row; never retain a modal window.
        if(self&&parent){held=*parent;add(held);}
    }
    try{reinterpret_cast<void(*)(std::uintptr_t,Shared*,void*)>(callback_base_+ht().fn_dec_dialog_update)(config,parent,binding);}
    catch(...){release(held);throw;}
    if(!self)return;
    std::lock_guard lock(callback_mutex());
    if(callback_owner()!=self){release(held);return;}
    Shared edit{};
    try{
        const auto offset=config-self->base_;
        const auto& tbls=ht().row_config_tables;
        if(offset==tbls[0]||offset==tbls[1]||offset==tbls[2]){
            const auto id=*reinterpret_cast<const unsigned*>(config+8);
            self->direct<void>(ht().fn_view_find_child,held.object,&edit,id);
            if(!self->counts(edit))throw std::runtime_error("dialog edit unavailable");
            self->call<void>(ht().fn_dec_spin_set_range,edit,4); // native unsigned decimal input
            self->call<void>(ht().fn_edit_box_set_max_len,edit,16); // independent character limit; original dialog limit is 3
            if(self->call<int>(ht().fn_dec_spin_get_text,edit)!=4)throw std::runtime_error("dialog decimal type differs");
            self->display_editing_.fill(false);
            ++self->dialog_controls_;
        }
    }catch(...){++self->callback_errors_;}
    release(edit);release(held);
}
bool dialog_input(std::uintptr_t owner,std::uintptr_t source){
    // This singleton was observed through four independently held original
    // picker callbacks, and its HSV rational fields matched the native picker.
    const auto& h=ht();
    if(owner!=base_+h.rva_color_dialog_singleton)return false;
    unsigned mode=0,guard=0;Shared weak{};
    if(!read(owner+h.off_dialog_mode,mode)||!read(owner+h.off_dialog_guard,guard)||!read(owner+h.off_dialog_root,weak))return false;
    if(guard)return true;
    std::uintptr_t values=0;unsigned update=0;
    if(mode==0x48535620){values=owner+h.off_dialog_hsv;update=h.fn_dec_dialog_paint_h;}
    else if(mode==0x484c5320){values=owner+h.off_dialog_hls;update=h.fn_dec_dialog_paint_s;}
    else if(mode==0x4c436820){values=owner+h.off_dialog_lch;update=h.fn_dec_dialog_paint_v;}
    else return false;
    if(!type(weak.object,h.vt_pw_view)||!counts(weak))return false;
    add(weak); // UI event owns the dialog; no modal pointer escapes this call.
    Shared edit{},sender{};bool handled=false;
    try{
        Math fp;
        direct<void>(h.fn_sender_to_shared,&sender,source);
        if(!counts(sender)){release(weak);return false;}
        const auto& ids=h.dialog_hsv_edit_ids;
        for(unsigned i=0;i<3;++i){
            direct<void>(h.fn_view_find_child,weak.object,&edit,ids[i]);
            if(!counts(edit))throw std::runtime_error("dialog row unavailable");
            if(edit.object!=sender.object){release(edit);continue;}
            // A native delayed commit can re-send our rounded presentation.
            // Only a real editing session is allowed to change the value.
            if(mode==0x48535620&&!display_editing_[i]){handled=true;break;}
            ++dialog_text_events_;
            String text{};direct<void>(h.fn_pw_string_init,&text);Rational parsed{};
            bool explicit_fraction=false,complete=false;
            try{
                call<void>(h.fn_dec_spin_set_text,edit,&text);
                int length=0;std::memcpy(&length,text.data.data()+0x18,sizeof length);
                if(length<0||length>64)throw std::runtime_error("invalid numeric text length");
                std::array<char16_t,64> characters{};
                for(int n=0;n<length;++n){
                    const auto c=direct<unsigned short>(h.fn_pw_string_char_at,&text,n);
                    characters[n]=static_cast<char16_t>(c);
                    if(c==L'.'||c==L',')explicit_fraction=true;
                }
                complete=ui::dialog_text_state({characters.data(),static_cast<std::size_t>(length)})==ui::DialogText::number;
                if(complete)complete=direct<int>(h.fn_pw_rational_parse,&parsed,&text)!=0;
            }catch(...){direct<void>(h.fn_pw_string_destroy,&text);throw;}
            direct<void>(h.fn_pw_string_destroy,&text);
            if(!complete){handled=true;break;} // Keep empty/trailing-dot drafts intact.
            const auto table=base_+h.row_config_tables[i];
            std::int64_t minimum=0,maximum=0;
            read(table+0x20,minimum);read(table+0x28,maximum);
            if(minimum!=0||maximum!=(i?100:360)){release(edit);release(sender);release(weak);return false;}
            if(parsed.denominator<=0)throw std::runtime_error("invalid input denominator");
            const double input=double(parsed.numerator)/double(parsed.denominator);
            if(!std::isfinite(input)||input<minimum||input>maximum)throw std::runtime_error("invalid dialog input");
            Rational old{};if(!read(values+16*i,old)||old.denominator<=0)throw std::runtime_error("invalid retained fraction");
            double previous=double(old.numerator)/double(old.denominator)*double(maximum);
            if(mode==0x48535620)if(const auto selection=dialog_selection()){
                const auto c=selection->coordinates;
                previous=double(i==0?c.h:i==1?c.s:c.v)*maximum;
            }
            // Editing displays the retained fraction. Deleting its suffix is
            // an intentional integer edit, unlike a rounded display refresh.
            const bool changed=mode==0x48535620?ui::precise_dialog_text_changes_value(input,previous):
                ui::dialog_text_changes_value(input,previous,explicit_fraction);
            if(changed){
                Rational next{};
                const auto fraction=ui::dialog_fraction(input,static_cast<int>(maximum));
                if(!fraction)throw std::runtime_error("dialog fraction rejected");
                direct<void>(h.fn_pw_rational_ctor,&next,fraction->numerator,fraction->denominator);
                auto* busy=reinterpret_cast<unsigned*>(owner+h.off_dialog_guard);
                *busy=1;
                try{
                    if(mode!=0x48535620||!write_dialog_vhsv(i,input)){
                        direct<void>(h.fn_pw_rational_assign,reinterpret_cast<void*>(values+16*i),&next);
                        direct<void>(update,owner,3);
                    }
                    // This notification is sent on every keystroke. Replacing
                    // its text here destroys the decimal point and caret.
                }catch(...){*busy=0;throw;}
                *busy=0;
                last_dialog_input_[i]=input;++dialog_commits_;
            }
            handled=true;break;
        }
    }catch(...){++callback_errors_;handled=true;}
    release(edit);release(sender);release(weak);return handled;
}
static void dialog_callback(std::uintptr_t owner,unsigned event,std::uintptr_t source){
    bool handled=false;
    if(callback_thread_.load(std::memory_order_acquire)==GetCurrentThreadId()){
        std::lock_guard lock(callback_mutex());
        auto* self=callback_owner();
        if(self)handled=self->dialog_input(owner,source);
    }
    if(!handled)reinterpret_cast<void(*)(std::uintptr_t,unsigned,std::uintptr_t)>(callback_base_+ht().fn_dec_dialog_on_edit)(owner,event,source);
}
