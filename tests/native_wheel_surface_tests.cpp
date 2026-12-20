#include "TestAssert.h"
#include "ui/native_wheel_surface.h"
#include <cstdio>
#include <cstdlib>
static void check(bool v){CSPPLUS_REQUIRE(v);}
int main(){
    using namespace vhsv::native_ui;
    unsigned samples=0;
    for(double scale:{1.,1.25,1.5,2.,3.})for(int size:{48,56,96,160,220,350}){
        const auto b=wheel_button(scale,size,size+20);
        check(b.size>0&&b.x>=0&&b.y>=0&&b.x+b.size<size&&b.y+b.size<size);
        check(b.contains(float(b.x),float(b.y))&&!b.contains(float(b.x+b.size),float(b.y)));
        unsigned glyph[2]{};
        for(int y=0;y<b.size;++y)for(int x=0;x<b.size;++x)for(int mode=0;mode<2;++mode)
            if(wheel_icon((x+.5f)/b.size,(y+.5f)/b.size,mode!=0)==2)++glyph[mode];
        check(glyph[0]>0&&glyph[1]>0);
        for(bool dark:{true,false}){
            const unsigned char bg=dark?53:216;
            unsigned diffs=0;
            double vhsv_top=0,vhsv_bot=0,hsv_tl=0,hsv_tr=0,hsv_bl=0,hsv_br=0;
            const int mid=b.size/2;
            for(int y=0;y<b.size;++y)for(int x=0;x<b.size;++x){
                IconRgb h{},v{};
                const bool oh=wheel_icon_pixel(x,y,b.size,false,dark,bg,bg,bg,h);
                const bool ov=wheel_icon_pixel(x,y,b.size,true,dark,bg,bg,bg,v);
                check(oh==ov);
                if(!oh)continue;
                if(h.r!=v.r||h.g!=v.g||h.b!=v.b)++diffs;
                if(x>=2&&x<b.size-2&&y>=2&&y<b.size-2){
                    if(y<mid)vhsv_top+=v.r;else vhsv_bot+=v.r;
                    if(x<mid&&y<mid)hsv_tl+=h.r;
                    else if(x>=mid&&y<mid)hsv_tr+=h.r;
                    else if(x<mid&&y>=mid)hsv_bl+=h.r;
                    else hsv_br+=h.r;
                }
            }
            if(b.size>=12){
                check(diffs>0);
                // V-HSV: top brighter than bottom (vertical gradient)
                check(vhsv_top>vhsv_bot);
                // HSV: top-left brightest, bottom-right darkest (diagonal gradient)
                check(hsv_tl>hsv_tr&&hsv_tl>hsv_bl&&hsv_tr>hsv_br&&hsv_bl>hsv_br);
            }
            // Verify icon-color highlight leaves all background pixels outside the icon
            // transparent in Normal, Hovered, and Pressed states while distinctly tinting
            // the icon's own pixels across Normal -> Hovered -> Pressed.
            const ButtonTheme bt{{60,160,255}, dark};
            unsigned normal_painted=0,hover_painted=0,press_painted=0,hover_diffs=0,press_diffs=0;
            for(int y=0;y<b.size;++y)for(int x=0;x<b.size;++x){
                IconRgb rn{},rh{},rp{};
                const bool on=wheel_button_pixel(x,y,b.size,scale,true,ButtonState::Normal,bt,bg,bg,bg,rn);
                const bool oh=wheel_button_pixel(x,y,b.size,scale,true,ButtonState::Hovered,bt,bg,bg,bg,rh);
                const bool op=wheel_button_pixel(x,y,b.size,scale,true,ButtonState::Pressed,bt,bg,bg,bg,rp);
                if(on)++normal_painted;
                if(oh)++hover_painted;
                if(op)++press_painted;
                check(on==oh&&oh==op);
                if(oh&&(rh.r!=rn.r||rh.g!=rn.g||rh.b!=rn.b))++hover_diffs;
                if(op&&oh&&(rp.r!=rh.r||rp.g!=rh.g||rp.b!=rh.b))++press_diffs;
            }
            if(b.size>=12){
                check(normal_painted>0&&normal_painted==hover_painted&&hover_painted==press_painted);
                check(hover_diffs>0);
                check(press_diffs>0);
            }
        }
        const auto lr=wheel_button_logical_rect({10,20,10+size,20+size},b,scale);
        check(lr[0]>=10&&lr[1]>=20&&lr[2]>lr[0]&&lr[3]>lr[1]);
    }
    check(wheel_button(0,160,160).size==0&&wheel_button(1,10,10).size==0);
    // 10% smaller than r03's 26*scale box (23.4*scale box), with black outer border
    // and transparent outer corners/padding in every state + blue-tinted interior highlight.
    {
        const auto b100=wheel_button(1.0,200,200);
        check(b100.x==3&&b100.y==3&&b100.size==23);
        check(b100.size-2*wheel_button_icon_padding(b100.size,1.0)==21);
        const auto b100_narrow=wheel_button(1.0,160,160);
        check(b100_narrow.x==3&&b100_narrow.y==3&&b100_narrow.size==23);
        const auto b125=wheel_button(1.25,250,250);
        check(b125.size==29&&b125.size-2*wheel_button_icon_padding(b125.size,1.25)==27);
        const auto b150=wheel_button(1.5,300,300);
        check(b150.x==5&&b150.y==5&&b150.size==35);
        const auto b200=wheel_button(2.0,400,400);
        check(b200.x==6&&b200.y==6&&b200.size==47);
        check(b200.size-2*wheel_button_icon_padding(b200.size,2.0)==43);
        // Padding pixel (0,11) and rounded outer corner (0,0) stay transparent in ALL states
        const ButtonTheme bt{{60,160,255}, true};
        IconRgb rn{},rh{},rp{};
        for(auto [px,py] : std::array<std::pair<int,int>,2>{{{0,11},{0,0}}}){
            check(!wheel_button_pixel(px,py,23,1.0,true,ButtonState::Normal,bt,53,53,53,rn));
            check(!wheel_button_pixel(px,py,23,1.0,true,ButtonState::Hovered,bt,53,53,53,rh));
            check(!wheel_button_pixel(px,py,23,1.0,true,ButtonState::Pressed,bt,53,53,53,rp));
        }
        // Outer border pixel at top-center of 200% icon (23,4) stays black in all states
        IconRgb bn{},bh{},bp{};
        check(wheel_button_pixel(23,4,47,2.0,true,ButtonState::Normal,bt,53,53,53,bn));
        check(wheel_button_pixel(23,4,47,2.0,true,ButtonState::Hovered,bt,53,53,53,bh));
        check(wheel_button_pixel(23,4,47,2.0,true,ButtonState::Pressed,bt,53,53,53,bp));
        check(bn.r==0&&bn.g==0&&bn.b==0);
        check(bh.r==0&&bh.g==0&&bh.b==0);
        check(bp.r==0&&bp.g==0&&bp.b==0);
        // Icon interior pixel (11,6) shifts from neutral monochrome -> accent blue on hover -> deeper blue on press
        check(wheel_button_pixel(11,6,23,1.0,true,ButtonState::Normal,bt,53,53,53,rn));
        check(wheel_button_pixel(11,6,23,1.0,true,ButtonState::Hovered,bt,53,53,53,rh));
        check(wheel_button_pixel(11,6,23,1.0,true,ButtonState::Pressed,bt,53,53,53,rp));
        check(rn.r==rn.g&&rn.g==rn.b);
        check(rh.b>rh.r&&rp.b>rp.r);
        check(rh.r!=rp.r||rh.g!=rp.g||rh.b!=rp.b);
    }
    check(native_sample_phase(160,42.214271545410156f,1.5f)==.5f);
    check(native_sample_phase(220,58.26559829711914f,2.f)==0.f);
    for(float hue:{0.f,1/6.f,1/3.f,.5f,2/3.f,5/6.f,1.f}){
        const Square q{80,80,42.21427f,1.5f,.5f,.5f};
        for(int y=0;y<160;++y)for(int x=0;x<160;++x){
            const auto c=square_color(q,x,y,hue);if(!c)continue;
            check(valid(*c));const auto rgb=to_rgb(*c);check(bool(rgb));
            const auto back=from_rgb(*rgb,hue);check(bool(back));
            const auto round=to_rgb(*back);check(bool(round));
            // RGB round-trip error is bounded by float conversion (not u8).
            for(unsigned i=0;i<3;++i)check(std::abs(double((*rgb)[i])-double((*round)[i]))<2048);
            ++samples;
        }
    }
    const auto clipped=to_rgb({1/3.f,.8f,.5f});check(bool(clipped));
    const auto canonical=from_rgb(*clipped);check(canonical&&canonical->s<.8f);
    std::printf("PASS %u wheel raster colors, clipped inverse, sample phases and DPI icon bounds\n",samples);
}
