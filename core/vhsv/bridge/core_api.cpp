#include "bridge/core_api.h"
#include "color/vhsv.h"
#include <cstring>
uint32_t CSP_VHSV_ABIVersion(void){return 1;}
int CSP_VHSV_Forward(uint32_t model,const float* in,float* out){
    if(!in||!out||model>1)return 0;
    vhsv::VHsv x;std::memcpy(&x,in,sizeof x);
    auto y=vhsv::forward(x,model==0?vhsv::Model::SaiVhsv:vhsv::Model::Hsv);
    if(!y)return 0;std::memcpy(out,&*y,sizeof *y);return 1;
}
int CSP_VHSV_Inverse(uint32_t model,const float* in,float* out){
    if(!in||!out||model>1)return 0;
    vhsv::Bgra x;std::memcpy(&x,in,sizeof x);
    auto y=vhsv::inverse(x,model==0?vhsv::Model::SaiVhsv:vhsv::Model::Hsv);
    if(!y)return 0;std::memcpy(out,&*y,sizeof *y);return 1;
}
int CSP_VHSV_FromUI(double h,double s,double v,double a,float* out){
    if(!out)return 0;auto y=vhsv::from_ui(h,s,v,a);
    if(!y)return 0;std::memcpy(out,&*y,sizeof *y);return 1;
}
