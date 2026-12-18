// Native focus / input slots, restricted to the three current HSV fields.
// Expand before native caret placement; round after the native commit.
static void display_focus_callback(std::uintptr_t edit,std::uintptr_t event){
    NativeDecimalTrial* self=nullptr;
    bool gained=false,lost=false;
    const auto& h=ht();
    if(callback_thread_.load(std::memory_order_acquire)==GetCurrentThreadId()){
        std::lock_guard lock(callback_mutex());self=callback_owner();
        if(self)try{
            const auto kind=self->direct<unsigned>(h.fn_event_get_type,event);
            gained=kind==self->direct<unsigned>(h.fn_get_atom_id,self->base_+h.rva_atom_focus_gain);
            lost=kind==self->direct<unsigned>(h.fn_get_atom_id,self->base_+h.rva_atom_focus_loss);
            if(gained)self->display_edit_state(edit,true);
        }catch(...){++self->callback_errors_;}
    }
    reinterpret_cast<void(*)(std::uintptr_t,std::uintptr_t)>(callback_base_+h.fn_dec_edit_focus_a)(edit,event);
    if(self&&lost&&callback_thread_.load(std::memory_order_acquire)==GetCurrentThreadId()){
        std::lock_guard lock(callback_mutex());
        if(callback_owner()==self)try{self->display_edit_state(edit,false);}catch(...){++self->callback_errors_;}
    }
}
static void display_mouse_callback(std::uintptr_t edit,std::uintptr_t event){
    if(callback_thread_.load(std::memory_order_acquire)==GetCurrentThreadId()){
        std::lock_guard lock(callback_mutex());auto* self=callback_owner();
        if(self)try{self->display_edit_state(edit,true);}catch(...){++self->callback_errors_;}
    }
    reinterpret_cast<void(*)(std::uintptr_t,std::uintptr_t)>(callback_base_+ht().fn_dec_edit_focus_b)(edit,event);
}
static void display_key_callback(std::uintptr_t edit,std::uintptr_t event){
    NativeDecimalTrial* self=nullptr;bool commit=false;
    const auto& h=ht();
    if(callback_thread_.load(std::memory_order_acquire)==GetCurrentThreadId()){
        std::lock_guard lock(callback_mutex());self=callback_owner();
        if(self)try{
            self->with_display_edit(edit,[&](Shared,unsigned){
                const auto type=self->direct<unsigned>(h.fn_event_get_type,event);
                if(self->direct<int>(h.fn_key_event_is_key,type)){
                    alignas(8) std::array<std::byte,32> key{};
                    self->direct<void>(h.fn_key_event_unpack,key.data(),event);
                    commit=self->direct<int>(h.fn_key_event_is_commit,key.data())==1;
                    self->direct<void>(h.fn_key_event_dtor,key.data());
                }
                if(!commit)self->display_edit_state(edit,true);
            });
        }catch(...){++self->callback_errors_;}
    }
    reinterpret_cast<void(*)(std::uintptr_t,std::uintptr_t)>(callback_base_+h.fn_dec_edit_focus_c)(edit,event);
    if(self&&commit&&callback_thread_.load(std::memory_order_acquire)==GetCurrentThreadId()){
        std::lock_guard lock(callback_mutex());
        if(callback_owner()==self)try{self->display_edit_state(edit,false);}catch(...){++self->callback_errors_;}
    }
}
bool prepare_display_slots(){
    const auto& h=ht();
    return display_slots_[0].prepare(base_+h.vt_pw_edit_box+h.slot_edit_focus,base_+h.fn_dec_edit_focus_a,reinterpret_cast<void*>(&display_focus_callback))
        &&display_slots_[1].prepare(base_+h.vt_pw_edit_box+h.slot_edit_mouse,base_+h.fn_dec_edit_focus_b,reinterpret_cast<void*>(&display_mouse_callback))
        &&display_slots_[2].prepare(base_+h.vt_pw_edit_box+h.slot_edit_key,base_+h.fn_dec_edit_focus_c,reinterpret_cast<void*>(&display_key_callback))
        &&display_slots_[3].prepare(base_+h.vt_pw_static_text+h.slot_static_paint,base_+h.fn_dec_static_paint,reinterpret_cast<void*>(&saturation_caption_callback));
}
