// Track only a transient numeric editor whose original owner is one of the
// three retained HSV rows. Never change its text, selection, value or layout.
Shared numeric_modal_{},numeric_edit_{};
bool numeric_modal_running_=false;
std::uint64_t numeric_editors_=0,numeric_repaints_=0;
void release_numeric()noexcept{
    numeric_modal_running_=false;release(numeric_edit_);release(numeric_modal_);
    for(auto& r:rows_)r.has_display_int=false;
}
static void numeric_create_callback(Shared* out,std::uintptr_t config,std::uintptr_t binding){
    reinterpret_cast<void(*)(Shared*,std::uintptr_t,std::uintptr_t)>(callback_base_+ht().fn_dec_numeric_paint_a)(out,config,binding);
    if(callback_thread_.load(std::memory_order_acquire)!=GetCurrentThreadId())return;
    std::lock_guard lock(callback_mutex());auto* self=callback_owner();if(!self)return;
    Shared parent{};if(!read(config+0x60,parent))return;
    bool scoped=false;for(const auto& row:self->rows_)if(row.set==parent&&row.modified)scoped=true;
    if(!scoped||self->numeric_modal_running_)return;
    try{
        self->release_numeric();
        if(!out||!self->counts(*out))throw std::runtime_error("numeric modal unavailable");
        self->numeric_modal_=*out;add(self->numeric_modal_);
        Shared copy=self->numeric_modal_;add(copy);
        self->direct<void>(ht().fn_dec_numeric_paint_b,&self->numeric_edit_,&copy); // consumes copy; returns owned edit
        if(!self->counts(self->numeric_edit_)||!self->type(self->numeric_edit_.object,ht().vt_pw_edit_box))
            throw std::runtime_error("numeric editor type differs");
        ++self->numeric_editors_;
    }catch(...){self->release_numeric();++self->callback_errors_;}
}
static int numeric_modal_callback(Shared* modal,String* text,int mode,unsigned flags){
    NativeDecimalTrial* self=nullptr;bool scoped=false;
    if(callback_thread_.load(std::memory_order_acquire)==GetCurrentThreadId()){
        std::lock_guard lock(callback_mutex());self=callback_owner();
        scoped=self&&modal&&*modal==self->numeric_modal_;
        if(scoped)self->numeric_modal_running_=true;
    }
    int result=0;
    try{result=reinterpret_cast<int(*)(Shared*,String*,int,unsigned)>(callback_base_+ht().fn_dec_numeric_paint_c)(modal,text,mode,flags);}
    catch(...){if(scoped&&callback_thread_.load(std::memory_order_acquire)==GetCurrentThreadId()){std::lock_guard lock(callback_mutex());if(callback_owner()==self)self->release_numeric();}throw;}
    if(scoped&&callback_thread_.load(std::memory_order_acquire)==GetCurrentThreadId()){std::lock_guard lock(callback_mutex());if(callback_owner()==self)self->release_numeric();}
    return result;
}
static void numeric_text_callback(std::uintptr_t edit,std::uintptr_t event){
    reinterpret_cast<void(*)(std::uintptr_t,std::uintptr_t)>(callback_base_+ht().fn_dec_view_dispatch)(edit,event);
    if(callback_thread_.load(std::memory_order_acquire)!=GetCurrentThreadId())return;
    std::lock_guard lock(callback_mutex());auto* self=callback_owner();
    if(!self||!self->numeric_modal_running_||self->numeric_edit_.object!=edit)return;
    try{
        // Invalidate the entire editor and popup background after insertion/deletion so
        // replacing a long fractional value with a short integer erases its tail.
        self->direct<void>(ht().fn_view_invalidate,edit);
        self->direct<void>(ht().fn_view_invalidate,self->numeric_modal_.object);
        ++self->numeric_repaints_;
    }catch(...){++self->callback_errors_;}
}

bool prepare_modal_redirects(){
    const auto& h=ht();
    return prepare_one_target(7,h.dec_redirects[7],5,1,h.fn_dec_dialog_init,reinterpret_cast<void*>(&color_modal_callback))
        &&prepare_one_target(8,h.dec_redirects[8],5,1,h.fn_dec_dialog_init,reinterpret_cast<void*>(&color_modal_callback))
        &&prepare_one_target(9,h.dec_redirects[9],5,1,h.fn_dec_dialog_init,reinterpret_cast<void*>(&color_modal_callback))
        &&prepare_one_target(10,h.dec_redirects[10],5,1,h.fn_dec_dialog_init,reinterpret_cast<void*>(&color_modal_callback))
        &&prepare_one_target(11,h.dec_redirects[11],5,1,h.fn_dec_dialog_color_set,reinterpret_cast<void*>(&color_plain_callback))
        &&prepare_one_target(12,h.dec_redirects[12],5,1,h.fn_dec_dialog_color_set,reinterpret_cast<void*>(&color_plain_callback))
        &&prepare_one_target(13,h.dec_redirects[13],5,1,h.fn_dec_numeric_paint_a,reinterpret_cast<void*>(&numeric_create_callback))
        &&prepare_one_target(14,h.dec_redirects[14],5,1,h.fn_dec_numeric_paint_c,reinterpret_cast<void*>(&numeric_modal_callback))
        &&prepare_one_target(15,h.dec_redirects[15],5,1,h.fn_dec_view_dispatch,reinterpret_cast<void*>(&numeric_text_callback));
}
