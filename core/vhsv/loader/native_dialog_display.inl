// Included inside NativeDecimalTrial. The HSV-family display setter resolves
// this dialog's current row for each callback. A V-HSV modal draft, when active,
// supplies its display coordinates. Only presentation tracks editing state.
std::uint64_t display_formats_=0,display_value_changes_=0;
std::uint64_t display_edit_begins_=0,display_edit_ends_=0;
std::array<bool,3> display_editing_{};
std::uintptr_t display_root_=0;
void display_fraction(Shared edit,unsigned i){
    Math fp;const auto& h=ht();const auto owner=base_+h.rva_color_dialog_singleton;
    std::array<Rational,3> before{},after{};
    if(!read(owner+h.off_dialog_hsv,before)||before[i].denominator<=0)
        throw std::runtime_error("invalid retained display record");
    const int extent=i?100:360;
    double value=double(before[i].numerator)/double(before[i].denominator)*extent;
    if(const auto selection=dialog_selection()){
        const auto c=selection->coordinates;value=double(i==0?c.h:i==1?c.s:c.v)*extent;
    }
    const auto text=ui::dialog_display_text(value,extent,display_editing_[i]);
    if(!text)throw std::runtime_error("invalid retained display value");
    String native{};direct<void>(h.fn_pw_string_from_ascii,&native,text->c_str());
    auto* guard=reinterpret_cast<unsigned*>(owner+h.off_dialog_guard);const auto saved=*guard;*guard=1;
    try{call<void>(h.fn_edit_box_set_text,edit,&native);direct<void>(h.fn_view_invalidate,edit.object);}
    catch(...){*guard=saved;direct<void>(h.fn_pw_string_destroy,&native);throw;}
    *guard=saved;direct<void>(h.fn_pw_string_destroy,&native);
    if(!read(owner+h.off_dialog_hsv,after)||std::memcmp(before.data(),after.data(),sizeof before)!=0){
        ++display_value_changes_;throw std::runtime_error("display changed retained HSV");
    }
    ++display_formats_;
}
template<class Action>bool with_display_edit(std::uintptr_t target,Action action){
    const auto& h=ht();
    const auto owner=base_+h.rva_color_dialog_singleton;unsigned mode=0;Shared root{},edit{};
    if(!read(owner+h.off_dialog_mode,mode)||mode!=0x48535620||!read(owner+h.off_dialog_root,root)
       ||!counts(root)||!type(root.object,h.vt_pw_view))return false;
    add(root);bool handled=false;
    if(display_root_!=root.object){display_root_=root.object;display_editing_.fill(false);}
    try{
        const auto& ids=h.dialog_hsv_edit_ids;
        for(unsigned i=0;i<3;++i){
            direct<void>(h.fn_view_find_child,root.object,&edit,ids[i]);
            if(!counts(edit))throw std::runtime_error("display edit unavailable");
            if(edit.object==target){
                if(!type(edit.object,h.vt_pw_edit_box))throw std::runtime_error("display edit type differs");
                action(edit,i);handled=true;break;
            }
            release(edit);
        }
    }catch(...){release(edit);release(root);throw;}
    release(edit);release(root);return handled;
}
bool display_current_dialog(Shared target){
    return with_display_edit(target.object,[&](Shared edit,unsigned i){display_fraction(edit,i);});
}
void display_edit_state(std::uintptr_t target,bool editing){
    with_display_edit(target,[&](Shared edit,unsigned i){
        if(display_editing_[i]==editing)return;
        display_editing_[i]=editing;display_fraction(edit,i);
        if(editing)++display_edit_begins_;else ++display_edit_ends_;
    });
}
static void dialog_display_callback(Shared* edit,std::int64_t rounded){
    if(callback_thread_.load(std::memory_order_acquire)==GetCurrentThreadId()){
        std::lock_guard lock(callback_mutex());auto* self=callback_owner();
        if(self){try{if(self->display_current_dialog(*edit)){release(*edit);return;}}
            catch(...){++self->callback_errors_;}}
    }
    reinterpret_cast<void(*)(Shared*,std::int64_t)>(callback_base_+ht().fn_dec_spin_format)(edit,rounded);
}
#include "loader/native_dialog_focus.inl"
