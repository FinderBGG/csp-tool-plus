// Included in NativeDecimalTrial. HSV rationals remain native HSV internally;
// V-HSV is a separate modal draft. Only actual edits update the local RGB record.
native_ui::DialogColorLink* color_link_=nullptr;
native_ui::DialogSelection dialog_selection_;
bool dialog_vhsv_active_=false,dialog_is_main_=false;
std::optional<native_ui::Selection> dialog_original_;
std::uint64_t vhsv_dialog_opens_=0,vhsv_dialog_edits_=0,vhsv_dialog_accepts_=0,vhsv_dialog_cancels_=0;
bool main_dialog_on_stack()const noexcept{
    const auto& pcs=ht().main_dialog_return_pcs;
    std::array<void*,32> frames{};const auto count=CaptureStackBackTrace(0,32,frames.data(),nullptr);
    for(unsigned i=0;i<count;++i){const auto pc=reinterpret_cast<std::uintptr_t>(frames[i])-base_;
        for(auto want:pcs)if(pc==want)return true;
    }
    return false;
}
std::optional<native_ui::Selection> dialog_selection(){
    if(!dialog_vhsv_active_)return {};
    Math fp;
    const auto& h=ht();
    const auto owner=base_+h.rva_color_dialog_singleton;Rational hue{};
    if(!read(owner+h.off_dialog_hsv,hue)||hue.denominator<=0)return {};
    csp_515_6a80::RawChannels rgb{};
    direct<void>(h.fn_read_color_c,owner+8,&rgb);
    auto result=dialog_selection_.read(rgb,static_cast<float>(double(hue.numerator)/hue.denominator));
    if(result&&dialog_is_main_&&color_link_)color_link_->preview_color_dialog(*result);
    return result;
}
bool write_dialog_vhsv(unsigned component,double value){
    auto current=dialog_selection();if(!current)return false;
    const auto next=dialog_selection_.edit(*current,component,value);
    if(!next)throw std::runtime_error("VHSV dialog input rejected");
    // Publish the draft before native preview notifications can reach the wheel.
    if(dialog_is_main_&&color_link_)color_link_->preview_color_dialog(*next);
    const auto& h=ht();
    const auto owner=base_+h.rva_color_dialog_singleton;
    direct<void>(h.fn_read_color_d,owner+8,&next->rgb);
    // Recompute all native RGB/HSV/HLS/CMYK caches and native preview, excluding
    // the currently edited HSV text row (source 3). Do not rewrite its draft text.
    // RDX is a ColorRecord source, not an optional event pointer. Its native
    // assignment supports self-copy and preserves the owned color profile.
    direct<void>(h.fn_dec_dialog_sync,owner,owner+8,3);
    ++vhsv_dialog_edits_;return true;
}
static NativeDecimalTrial* begin_dialog_scope(){
    if(callback_thread_.load(std::memory_order_acquire)!=GetCurrentThreadId())return nullptr;
    std::lock_guard lock(callback_mutex());auto* self=callback_owner();
    if(!self||self->dialog_vhsv_active_||!self->color_link_||!self->color_link_->vhsv_enabled())return nullptr;
    try{
        self->dialog_is_main_=self->main_dialog_on_stack();
        self->dialog_original_=self->dialog_is_main_?self->color_link_->begin_color_dialog():std::nullopt;
        if(self->dialog_is_main_&&!self->dialog_original_)self->dialog_is_main_=false;
        self->dialog_selection_.reset(self->dialog_original_);
        self->dialog_vhsv_active_=true;++self->vhsv_dialog_opens_;return self;
    }catch(...){++self->callback_errors_;return nullptr;}
}
static void finish_dialog_scope(NativeDecimalTrial* self,bool accepted){
    if(!self||callback_thread_.load(std::memory_order_acquire)!=GetCurrentThreadId())return;
    std::lock_guard lock(callback_mutex());
    if(callback_owner()!=self)return;
    try{
        auto result=accepted?self->dialog_selection():self->dialog_original_;
        if(self->dialog_is_main_&&self->color_link_)self->color_link_->end_color_dialog(result);
    }catch(...){++self->callback_errors_;}
    if(accepted)++self->vhsv_dialog_accepts_;else ++self->vhsv_dialog_cancels_;
    self->dialog_selection_.reset();self->dialog_original_.reset();
    self->dialog_vhsv_active_=false;self->dialog_is_main_=false;
}
// The plain modal's inner CALL crosses an atomic block boundary. Its two
// verified main-color callers are aligned, and forward the native optional
// ColorRecord output pointer, borrowed input record and flags unchanged.
static std::uintptr_t color_plain_callback(std::uintptr_t out,std::uintptr_t color,int flags){
    auto* self=begin_dialog_scope();std::uintptr_t result=0;
    try{result=reinterpret_cast<std::uintptr_t(*)(std::uintptr_t,std::uintptr_t,int)>
        (callback_base_+ht().fn_dec_dialog_color_set)(out,color,flags);}
    catch(...){finish_dialog_scope(self,false);throw;}
    unsigned char accepted=0;read(out,accepted);finish_dialog_scope(self,accepted!=0);return result;
}
static int color_modal_callback(std::uintptr_t owner,std::uintptr_t color,std::uintptr_t options,
                                std::uintptr_t title,int style,int flags){
    NativeDecimalTrial* self=nullptr;
    if(callback_thread_.load(std::memory_order_acquire)==GetCurrentThreadId()){
        std::lock_guard lock(callback_mutex());auto* current=callback_owner();
        if(current&&owner==current->base_+ht().rva_color_dialog_singleton)self=begin_dialog_scope();
    }
    int result=0;
    try{result=reinterpret_cast<int(*)(std::uintptr_t,std::uintptr_t,std::uintptr_t,std::uintptr_t,int,int)>
        (callback_base_+ht().fn_dec_dialog_init)(owner,color,options,title,style,flags);}
    catch(...){finish_dialog_scope(self,false);throw;}
    finish_dialog_scope(self,result!=0);return result;
}
