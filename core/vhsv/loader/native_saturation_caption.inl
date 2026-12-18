// Included inside NativeDecimalTrial. Add a paint-only subscript to the
// original native S. Never change its string, measurement or layout properties.
std::uint64_t saturation_caption_paints_=0,saturation_dialog_caption_paints_=0;
std::uint64_t saturation_caption_geometry_checks_=0,saturation_caption_geometry_mismatches_=0;
int sat_mask_w_=0,sat_mask_h_=0;double sat_mask_stroke_=0.0;
std::vector<std::uint32_t> sat_mask_alpha_;
bool is_saturation_caption(std::uintptr_t label,bool& dialog){
    dialog=false;
    const auto& h=ht();
    if(!active_||!color_link_||!color_link_->vhsv_enabled()||!type(label,h.vt_pw_static_text))return false;
    int length=0;
    if(!read(label+0x288,length))return false;
    Shared caption{};
    if(length==1&&read(rows_[1].set.object+0x250,caption)&&caption.object==label&&counts(caption))
        return direct<unsigned>(h.fn_pw_string_char_at,label+0x270,0)=='S';
    // The observed Color Settings caption is "&S:" (native accelerator + colon),
    // resource 0x6001c. Preserve both the original string and its accelerator.
    if(!dialog_vhsv_active_||length!=3||direct<unsigned>(h.fn_pw_string_char_at,label+0x270,0)!='&'
        ||direct<unsigned>(h.fn_pw_string_char_at,label+0x270,1)!='S'||direct<unsigned>(h.fn_pw_string_char_at,label+0x270,2)!=':')return false;
    const auto owner=base_+h.rva_color_dialog_singleton;unsigned mode=0,id=0;Shared root{},found{};
    if(!read(owner+h.off_dialog_mode,mode)||mode!=0x48535620||!read(owner+h.off_dialog_root,root)
        ||!counts(root)||!type(root.object,h.vt_pw_view)||!read(label+0x48,id)||id!=h.dialog_sat_label_id)return false;
    // Resolve this painted label under the current modal root. No cached modal
    // address, text-wide replacement, or guessed resource ID is used.
    direct<void>(h.fn_view_find_child,root.object,&found,id);
    const bool matches=found.object==label&&counts(found);release(found);
    dialog=matches;return matches;
}
bool caption_text_size(std::uintptr_t label,const char* text,std::array<int,2>& size){
    const auto& h=ht();
    std::array<Rational,2> scales{};direct<void>(h.fn_view_get_dpi_metric,label,&scales);
    Shared font{};direct<void>(h.fn_dec_static_get_font,label,&font,&scales);
    struct FontCleanup{Shared& p;~FontCleanup(){release(p);}} font_cleanup{font};
    if(!counts(font))return false;
    String string{};direct<void>(h.fn_pw_string_from_ascii,&string,text);
    struct StringCleanup{NativeDecimalTrial& self;String& p;~StringCleanup(){self.direct<void>(ht().fn_pw_string_destroy,&p);}} string_cleanup{*this,string};
    direct<void>(h.fn_measure_text,font.object,&size,&string,0u);
    return size[0]>0&&size[0]<=1024&&size[1]>0&&size[1]<=1024;
}
bool paint_saturation_subscript(std::uintptr_t label,std::uintptr_t event,bool dialog){
    const auto& tbl=ht();
    std::array<int,4> rect{};direct<void>(tbl.fn_view_get_rect,label,&rect);
    const auto width=std::int64_t(rect[2])-rect[0],height=std::int64_t(rect[3])-rect[1];
    const double scale=direct<double>(tbl.fn_view_get_scale,label);
    if(width<3||height<6||width>1024||height>1024||!std::isfinite(scale)||scale<=0||scale>8)return false;
    // This is the native paint-event accessor used by PWStaticText itself.
    // It retains the event's painter/theme; its destructor releases both.
    alignas(8) std::array<std::byte,0x50> context{};
    direct<void>(tbl.fn_dec_painter_init,context.data(),event);
    struct Cleanup{NativeDecimalTrial& self;void* p;~Cleanup(){self.direct<void>(ht().fn_dec_painter_dtor,p);}} cleanup{*this,context.data()};
    std::uintptr_t painter=0,table=0,fill=0;
    std::memcpy(&painter,context.data()+8,8);
    if(!painter||!read(painter,table)||!read(table+tbl.off_painter_fill_slot,fill)||!bounds_.in_text(fill))return false;
    using Raw=csp_515_6a80::RawChannels;
    const auto foreground=direct<const Raw*>(tbl.fn_dec_painter_get_color,context.data(),7);
    const auto background=direct<const Raw*>(tbl.fn_dec_painter_get_color,context.data(),6);
    Raw fg{};if(!foreground||!background||!read(reinterpret_cast<std::uintptr_t>(foreground),fg))return false;
    unsigned custom=0;if(read(label+0x2d0,custom)&&custom&&!read(label+0x2d4,fg))return false;
    if(!direct<int>(tbl.fn_dec_view_check_flag,label))direct<void>(tbl.fn_dec_color_init,&fg,&fg,background);
    const int w=std::min(int(width),std::max(3,int(std::lround(3.2*scale))));
    const int h=std::min(int(height)/2,std::max(3,int(std::lround(3.2*scale))));
    int x0=rect[2]-w,y0=rect[3]-h;
    if(dialog){
        // This wider caption is centered and includes a colon. Anchor the V to
        // the measured S, not to the right edge of the entire caption rectangle.
        std::array<int,2> s{},full{};std::array<unsigned,2> align{};
        if(!caption_text_size(label,"S",s)||!caption_text_size(label,"S:",full)||!read(label+0x2a0,align))return false;
        const auto offset=[](int available,int used,unsigned alignment){return alignment==2?(available-used)/2:alignment==3?available-used:0;};
        const int tx=rect[0]+offset(int(width),full[0],align[0]);
        const int ty=rect[1]+offset(int(height),full[1],align[1]);
        x0=std::clamp(tx+s[0]-1,rect[0],rect[2]-w);
        y0=std::clamp(ty+full[1]-h,rect[1],rect[3]-h);
    }
    const double stroke=std::clamp(.7*scale,.65,2.0);
    if(sat_mask_w_!=w||sat_mask_h_!=h||sat_mask_stroke_!=stroke||sat_mask_alpha_.size()!=static_cast<std::size_t>(w)*static_cast<std::size_t>(h)){
        const auto distance=[](double x,double y,double ax,double ay,double bx,double by){
            const double dx=bx-ax,dy=by-ay,t=std::clamp(((x-ax)*dx+(y-ay)*dy)/(dx*dx+dy*dy),0.0,1.0);
            return std::hypot(x-(ax+t*dx),y-(ay+t*dy));
        };
        sat_mask_alpha_.assign(static_cast<std::size_t>(w)*static_cast<std::size_t>(h),0u);
        for(int y=0;y<h;++y)for(int x=0;x<w;++x){
            unsigned coverage=0;
            for(unsigned sy=0;sy<4;++sy)for(unsigned sx=0;sx<4;++sx){
                const double px=x+(sx+.5)/4,py=y+(sy+.5)/4;
                if(std::min(distance(px,py,.5,.5,w*.5,h-.5),distance(px,py,w-.5,.5,w*.5,h-.5))<=stroke*.5)++coverage;
            }
            sat_mask_alpha_[static_cast<std::size_t>(y)*static_cast<std::size_t>(w)+static_cast<std::size_t>(x)]=
                coverage?static_cast<std::uint32_t>((std::uint64_t(0xffffffffu)*coverage)/16):0u;
        }
        sat_mask_w_=w;sat_mask_h_=h;sat_mask_stroke_=stroke;
    }
    using Fill=void(*)(std::uintptr_t,int,int,int,int,const Raw*,const std::uint32_t*);
    for(int y=0;y<h;++y)for(int x=0;x<w;++x){
        const auto alpha=sat_mask_alpha_[static_cast<std::size_t>(y)*static_cast<std::size_t>(w)+static_cast<std::size_t>(x)];
        if(!alpha)continue;
        reinterpret_cast<Fill>(fill)(painter,x0+x,y0+y,x0+x+1,y0+y+1,&fg,&alpha);
    }
    return true;
}
static void saturation_caption_callback(std::uintptr_t label,std::uintptr_t event){
    reinterpret_cast<void(*)(std::uintptr_t,std::uintptr_t)>(callback_base_+ht().fn_dec_static_paint)(label,event);
    if(callback_thread_.load(std::memory_order_acquire)!=GetCurrentThreadId())return;
    std::lock_guard lock(callback_mutex());
    auto* self=callback_owner();if(!self)return;
    try{bool dialog=false;
        if(self->is_saturation_caption(label,dialog)){
            // Compare the caption and the S slider/input rectangles across our
            // paint call. These are observations, not claims inferred from a flag.
            std::array<std::array<std::int64_t,8>,3> before{},after{};
            const std::array<std::uintptr_t,3> objects{label,self->rows_[1].slider.object,self->rows_[1].popup.object};
            bool readable=true;
            for(unsigned i=0;i<objects.size();++i)readable=self->read(objects[i]+0x50,before[i])&&readable;
            if(!self->paint_saturation_subscript(label,event,dialog))return;
            ++self->saturation_caption_paints_;
            if(dialog)++self->saturation_dialog_caption_paints_;
            for(unsigned i=0;i<objects.size();++i)readable=self->read(objects[i]+0x50,after[i])&&readable;
            if(readable){++self->saturation_caption_geometry_checks_;if(before!=after)++self->saturation_caption_geometry_mismatches_;}
        }
    }catch(...){++self->callback_errors_;}
}
