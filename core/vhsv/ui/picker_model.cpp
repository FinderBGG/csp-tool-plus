#include "ui/picker_model.h"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <charconv>
#include <xmmintrin.h>
namespace vhsv::ui {
namespace {
struct MathScope {unsigned saved=_mm_getcsr();MathScope(){_mm_setcsr(0x1f80);}~MathScope(){_mm_setcsr(saved);}};
double clamp(double n){return std::clamp(n,0.0,1.0);}
bool inside(Point p,Rect r){return p.x>=r.left&&p.x<=r.right&&p.y>=r.top&&p.y<=r.bottom;}
}
Part hit(Point p){
    const double r=std::hypot(p.x-center.x,p.y-center.y);
    if(r>=inner_radius&&r<=outer_radius)return Part::Ring;
    if(inside(p,sv_rect))return Part::SV;
    for(int i=0;i<3;++i)if(inside(p,{slider_left,row_y(i)-10,slider_right,row_y(i)+10}))
        return static_cast<Part>(static_cast<int>(Part::H)+i);
    return Part::None;
}
VHsv moved(VHsv value,Part part,Point p){
    MathScope math;
    if(part==Part::Ring){
        double h=std::atan2(center.y-p.y,p.x-center.x)*3/std::numbers::pi;
        if(h<0)h+=6;value.h6=static_cast<float>(h);
    }else if(part==Part::SV){
        value.s=static_cast<float>(clamp((p.x-sv_rect.left)/(sv_rect.right-sv_rect.left)));
        value.v=static_cast<float>(clamp((sv_rect.bottom-p.y)/(sv_rect.bottom-sv_rect.top)));
    }else if(part>=Part::H&&part<=Part::V){
        const auto x=clamp((p.x-slider_left)/(slider_right-slider_left));
        if(part==Part::H)value.h6=static_cast<float>(x*6);
        if(part==Part::S)value.s=static_cast<float>(x);
        if(part==Part::V)value.v=static_cast<float>(x);
    }
    return value;
}
double component(VHsv value,int index){MathScope math;return index==0?value.h6*60.0:index==1?value.s*100.0:value.v*100.0;}
std::optional<VHsv> with_component(VHsv value,int index,double number){
    MathScope math;
    if(index<0||index>2||!finite(value)||!std::isfinite(number)||number<0||number>(index?100:360))return {};
    if(index==0)value.h6=static_cast<float>(number/60);
    if(index==1)value.s=static_cast<float>(number/100);
    if(index==2)value.v=static_cast<float>(number/100);
    return value;
}
std::optional<double> decimal(std::wstring_view text,double maximum){
    MathScope math;
    while(!text.empty()&&(text.front()==L' '||text.front()==L'\t'))text.remove_prefix(1);
    while(!text.empty()&&(text.back()==L' '||text.back()==L'\t'))text.remove_suffix(1);
    if(text.empty()||text.size()>32)return {};
    if(text.front()==L'+')text.remove_prefix(1);
    bool digit=false,point=false;char ascii[33]{};std::size_t size=0;
    for(auto c:text){
        if(c==L'.'||c==L','){if(point)return {};point=true;ascii[size++]='.';continue;}
        if(c<L'0'||c>L'9')return {};
        digit=true;ascii[size++]=static_cast<char>(c);
    }
    if(!digit)return {};
    double result=0;const auto parsed=std::from_chars(ascii,ascii+size,result,std::chars_format::fixed);
    if(parsed.ec!=std::errc{}||parsed.ptr!=ascii+size||!std::isfinite(result)||result>maximum)return {};
    return result;
}
std::uint32_t pixel(Bgra value){
    MathScope math;
    const auto byte=[](float c){return static_cast<std::uint32_t>(std::floor(clamp(c)*255+.5));};
    return (byte(value.r)<<16)|(byte(value.g)<<8)|byte(value.b);
}
std::uint32_t model_pixel(VHsv value){MathScope math;const auto rgb=forward(value);return rgb?pixel(*rgb):0;}
}
