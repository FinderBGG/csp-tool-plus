#pragma once
#include <cmath>
#include <cstdint>
#include <optional>
#include <string_view>
namespace vhsv::ui {
enum class DialogText { incomplete, number, invalid };
inline DialogText dialog_text_state(std::u16string_view text)noexcept{
    bool digit=false,point=false;
    for(char16_t c:text){
        if(c>=u'0'&&c<=u'9')digit=true;
        else if(c==u'.'&&!point)point=true;
        else return DialogText::invalid;
    }
    if(!digit||text.back()==u'.')return DialogText::incomplete;
    return DialogText::number;
}
struct DialogFraction {std::int64_t numerator,denominator;};
inline std::optional<DialogFraction> dialog_fraction(double input,int extent)noexcept{
    if((extent!=100&&extent!=360)||!std::isfinite(input)||input<0||input>extent)return {};
    return DialogFraction{static_cast<std::int64_t>(std::floor(input*1000+.5)),std::int64_t(extent)*1000};
}
inline bool dialog_text_changes_value(double input,double retained,bool explicit_fraction)noexcept{
    return explicit_fraction||input!=std::floor(retained+.5);
}
inline bool precise_dialog_text_changes_value(double input,double retained)noexcept{
    return std::floor(input*1000+.5)!=std::floor(retained*1000+.5);
}
}
