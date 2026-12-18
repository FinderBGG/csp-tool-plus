#include "color/vhsv.h"
#include <algorithm>
#include <cmath>

namespace vhsv {
namespace {
// SAI's <= 0 branch canonicalizes negative zero; std::clamp does not.
double clamp_to(double x,double high) { return x<=0.0?0.0:(x>=high?high:x); }
double clamp(double x) { return clamp_to(x,1.0); }
constexpr int table[]={0,0,0,0,-1,1,-1,0,-1,0,0,-1,0,0,0,0,-1,1,-1,0,-1,0,0,-1};
}
bool finite(VHsv x) {return std::isfinite(x.v)&&std::isfinite(x.s)&&std::isfinite(x.h6)&&std::isfinite(x.a);}
bool finite(Bgra x) {return std::isfinite(x.b)&&std::isfinite(x.g)&&std::isfinite(x.r)&&std::isfinite(x.a);}
bool same(Bgra x,Bgra y) {return x.b==y.b&&x.g==y.g&&x.r==y.r&&x.a==y.a;}
std::optional<Bgra> forward(VHsv in, Model model) {
    if (!finite(in)) return std::nullopt;
    const double v=clamp(in.v),s=clamp(in.s),h=clamp_to(in.h6,6.0),a=clamp(in.a);
    const double c=model==Model::SaiVhsv ? (((v-1.0)*0.5)*s)*s+s : s*v;
    const int sector=int(h),i=(6-sector)*2;
    const double t=(h-sector)*c;
    auto channel=[&](int j) {
        double x=(table[i+j]*c+v)+table[i+j+1]*t;
        if (model==Model::SaiVhsv && x<0.0) x=0.0;
        return float(x);
    };
    return Bgra{channel(8),channel(4),channel(0),float(a)};
}
std::optional<VHsv> inverse(Bgra in,Model model) {
    if (!finite(in)) return std::nullopt;
    const double b=clamp(in.b),g=clamp(in.g),r=clamp(in.r),a=clamp(in.a);
    const double rgb[]={r,g,b,r,g};
    int i=g>r?1:0;
    if(b>rgb[i]) i=2;
    const double v=rgb[i],c=v-std::min({r,g,b});
    double h=0.0,s=0.0;
    if(c>1e-6) {
        h=(rgb[i+1]-rgb[i+2])/c+2.0*i;
        if(h<0.0) h+=6.0;
        if(model==Model::SaiVhsv) {
            const double k=(v-1.0)*0.5;
            s=k==0.0?c:(std::sqrt(0.25+k*c)-0.5)/k;
        } else s=c/v;
    }
    return VHsv{float(v),float(s),float(h),float(a)};
}
std::optional<VHsv> from_ui(double h,double s,double v,double a) {
    if(!std::isfinite(h)||!std::isfinite(s)||!std::isfinite(v)||!std::isfinite(a)) return std::nullopt;
    // Clamp in double BEFORE conversion, so finite text values cannot overflow float.
    return VHsv{float(clamp_to(v,100.0)/100.0),float(clamp_to(s,100.0)/100.0),
                float(clamp_to(h,360.0)/60.0),float(clamp(a))};
}
VHsv preserve_neutral_hue(VHsv x,Bgra rgb,float old) {
    const double r=clamp(rgb.r),g=clamp(rgb.g),b=clamp(rgb.b);
    const double c=std::max({r,g,b})-std::min({r,g,b});
    if(c<=1e-6&&std::isfinite(old)) x.h6=std::clamp(old,0.0f,6.0f);
    // CSP alpha/transparent-tool semantics are independent. Do not force alpha=1.
    return x;
}
double unclipped_s_limit(double v) {
    v=clamp(v);
    return 2.0*v/(1.0+std::sqrt(1.0-2.0*v*(1.0-v)));
}
}
