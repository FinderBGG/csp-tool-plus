#pragma once
#include "ui/native_dialog_precision.h"
#include <cstdio>
#include <string>
namespace vhsv::ui {
inline std::optional<std::string> dialog_display_text(double value,int extent,bool editing=true){
    const auto fraction=dialog_fraction(value,extent);if(!fraction)return {};
    char text[24]{};
    const auto thousandths=fraction->numerator;
    if(!editing){
        std::snprintf(text,sizeof text,"%lld",static_cast<long long>((thousandths+500)/1000));
        return std::string(text);
    }
    std::snprintf(text,sizeof text,"%lld.%03lld",static_cast<long long>(thousandths/1000),static_cast<long long>(thousandths%1000));
    std::string result(text);
    while(result.back()=='0')result.pop_back();
    if(result.back()=='.')result.pop_back();
    return result;
}
}
