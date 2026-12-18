// Included inside NativeWheelTrial so wheel and sliders share one selection.
// The modal dialog retains its own V-HSV draft.
Shared slider_root_{},slider_view_{},slider_model_{};
std::array<Shared,3> slider_controls_{};
bool synchronizing_sliders_=false;
std::uint64_t slider_writes_=0,slider_refreshes_=0,slider_renders_=0;
bool bind_sliders(std::uintptr_t root){
    if(!root)return true;
    const auto& h=ht();
    Shared self{},view{},model{};std::array<Shared,3> controls{};
    std::array<std::uintptr_t,3> vec{};unsigned flags=0;
    if(!type(root,h.vt_pw_color_selection_view)||!read(root+0x18,self)||self.object!=root||!shared(self)
        ||!read(root+h.off_selection_view_sliders,view)||!type(view.object,h.vt_pw_color_sliders_view)||!shared(view)
        ||!read(root+h.off_selection_view_model,model)||!type(model.object,h.vt_pw_color_selection_model)||!shared(model)
        ||!read(view.object+h.off_sliders_view_flags,flags)||flags!=0x11||!read(view.object+h.off_sliders_view_vec,vec)
        ||!vec[0]||vec[1]!=vec[0]+64||vec[2]<vec[1]||vec[2]-vec[0]>256)return false;
    for(unsigned i=0;i<controls.size();++i){
        Shared set{};
        if(!read(vec[0]+i*16,set)||!shared(set)||!type(set.object,h.vt_pw_color_slider_set)
            ||!read(set.object+0x240,controls[i])||!shared(controls[i])||!type(controls[i].object,h.vt_pw_color_slider))return false;
    }
    slider_root_=self;slider_view_=view;slider_model_=model;slider_controls_=controls;
    add(slider_root_);add(slider_view_);add(slider_model_);for(auto p:slider_controls_)add(p);
    return true;
}
void release_sliders()noexcept{
    for(auto& p:slider_controls_)release(p);
    release(slider_view_);release(slider_model_);release(slider_root_);
}
bool slider_hsv_mode()const noexcept{
    unsigned flags=0;
    return shared(slider_view_)&&read(slider_view_.object+ht().off_sliders_view_flags,flags)&&(flags&0x21)==1;
}
std::optional<Coordinates> selected_coordinates(Raw rgb)const noexcept{
    return native_ui::selection_coordinates(rgb,remembered_,requested_,selected_rgb_,coordinates().h);
}
void sync_sliders(Coordinates coords,bool force_redraw=false){
    if(synchronizing_sliders_||!slider_hsv_mode())return;
    const auto raw=native_ui::encode_coordinates(coords);if(!raw)return;
    synchronizing_sliders_=true;
    struct Reset {bool& b;~Reset(){b=false;}} reset{synchronizing_sliders_};
    const auto& h=ht();
    auto view=slider_view_;add(view);
    // This wrapper consumes exactly the copied Shared reference.
    invoke<void>(h.fn_slider_on_draw,&view,&*raw);
    // Mode changes need repaint even when the stored coordinate is identical.
    // Ordinary refreshes already repaint inside the setter when it changes.
    if(force_redraw){
        invoke<void>(h.fn_slider_paint_bar,slider_view_.object);
        // Repaint the existing label/background when its mode badge changes.
        // Invalidating the view does not request layout or change any extent.
        invoke<void>(h.fn_view_invalidate,slider_view_.object);
    }
    Raw check{};
    if(!read(slider_view_.object+h.off_sliders_view_color,check)||check!=*raw){++errors;status="slider_sync_readback_mismatch";}
    ++slider_refreshes_;
}
static void slider_selected_callback(std::uintptr_t model,const Raw* coords){
    bool handled=false;
    if(owner_thread_.load(std::memory_order_acquire)==GetCurrentThreadId()){
        std::lock_guard lock(mutex());auto* self=current();unsigned target=0xffffffffu;
        if(self&&coords&&read(model+0x70,target))handled=self->write_color(model,target,*coords,0,true);
    }
    if(!handled)invoke<void>(ht().fn_color_model_apply_a,model,coords);
}
static void slider_targeted_callback(std::uintptr_t model,unsigned target,const Raw* coords){
    bool handled=false;
    if(owner_thread_.load(std::memory_order_acquire)==GetCurrentThreadId()){
        std::lock_guard lock(mutex());auto* self=current();
        if(self&&coords)handled=self->write_color(model,target,*coords,1,true);
    }
    if(!handled)invoke<void>(ht().fn_color_model_apply_b,model,target,coords);
}
static void slider_refresh_callback(Shared* view,const Raw* hsv){
    std::optional<Raw> raw;
    if(owner_thread_.load(std::memory_order_acquire)==GetCurrentThreadId()){
        std::lock_guard lock(mutex());auto* self=current();
        if(self&&view&&hsv&&view->object==self->slider_view_.object&&self->vhsv_&&self->hsv_mode()&&self->slider_hsv_mode()){
            Math fp;const auto rgb=self->record_rgb(self->slider_model_.object);
            const auto c=rgb?self->selected_coordinates(*rgb):std::nullopt;
            raw=c?native_ui::encode_coordinates(*c):std::nullopt;
            if(raw)++self->slider_refreshes_;
        }
    }
    invoke<void>(ht().fn_slider_on_draw,view,raw?&*raw:hsv);
}
bool paint_slider(std::uintptr_t slider,std::uintptr_t painter,const std::array<int,4>* rect){
    if(!vhsv_||!hsv_mode()||!slider_hsv_mode()||!rect)return false;
    unsigned component=3;
    for(unsigned i=0;i<slider_controls_.size();++i)if(slider_controls_[i].object==slider)component=i;
    if(component>2)return false;
    const auto width=std::int64_t((*rect)[2])-(*rect)[0],height=std::int64_t((*rect)[3])-(*rect)[1];
    if(width<=0||height<=0)return true;
    if(width>8192||height>8192)return false;
    const auto& h=ht();
    std::uintptr_t table=0,fill=0;int icc=0;Raw stored{};
    if(!read(painter,table)||!read(table+h.off_painter_fill_slot,fill)||!bounds_.in_text(fill)
        ||!read(slider_view_.object+h.off_sliders_view_color,stored))return false;
    if(h.fn_color_commit&&h.fn_slider_color_sync&&!read(slider+0x2b0,icc))return false;
    Math fp;auto object=slider_controls_[component];add(object);
    const bool vertical=invoke<int>(h.fn_slider_helper1,&object)==1;
    const int count=static_cast<int>(vertical?height:width);
    const auto current_coords=native_ui::decode_coordinates(stored);
    using Fill=void(*)(std::uintptr_t,int,int,int,int,const Raw*,const std::uint32_t*);
    const std::uint32_t alpha=0xffffffffu;
    // Probe once per paint whether a live ICC display profile is actually attached;
    // when inactive (default) or absent (UDM 4.0.5), skip per-pixel sliderColorSync calls entirely.
    unsigned char probe_r=128,probe_g=64,probe_b=192;
    const bool icc_active=h.fn_color_commit!=0&&h.fn_slider_color_sync!=0&&icc!=0&&invoke<int>(h.fn_color_commit,&probe_r,&probe_g,&probe_b)!=0;
    // Merge adjacent pixels with identical 8-bit RGB into wider FillRect spans
    // to eliminate redundant 1px FillRect and ICC calls with zero visual change.
    bool has_span=false;
    int span_start=0;
    std::uint32_t span_key=0;
    Raw span_rgb{};
    auto flush_span=[&](int span_end){
        if(!has_span||span_end<=span_start)return;
        Raw out_rgb=span_rgb;
        if(icc_active)invoke<void>(h.fn_slider_color_sync,&out_rgb);
        if(vertical){
            const int top=(*rect)[1]+span_start;
            const int bot=(*rect)[1]+span_end;
            reinterpret_cast<Fill>(fill)(painter,(*rect)[0],top,(*rect)[2],bot,&out_rgb,&alpha);
        }else{
            const int left=(*rect)[0]+span_start;
            const int right=(*rect)[0]+span_end;
            reinterpret_cast<Fill>(fill)(painter,left,(*rect)[1],right,(*rect)[3],&out_rgb,&alpha);
        }
    };
    for(int i=0;i<count;++i){
        const auto c=native_ui::slider_sample(current_coords,component,i,count);
        const auto rgb=c?native_ui::to_rgb(*c):std::nullopt;if(!rgb)return false;
        const std::uint32_t key=(((*rgb)[0]>>24)<<16)|(((*rgb)[1]>>24)<<8)|((*rgb)[2]>>24);
        if(!has_span){
            has_span=true;span_start=i;span_key=key;span_rgb=*rgb;
        }else if(key!=span_key){
            flush_span(i);
            span_start=i;span_key=key;span_rgb=*rgb;
        }
    }
    flush_span(count);
    ++slider_renders_;return true;
}
static void slider_render_callback(std::uintptr_t slider,std::uintptr_t painter,const std::array<int,4>* rect){
    bool handled=false;
    if(owner_thread_.load(std::memory_order_acquire)==GetCurrentThreadId()){
        std::lock_guard lock(mutex());auto* self=current();
        try{if(self)handled=self->paint_slider(slider,painter,rect);}
        catch(...){if(self)++self->errors;}
    }
    if(!handled)invoke<void>(ht().fn_slider_view_draw,slider,painter,rect);
}
