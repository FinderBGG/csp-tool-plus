#pragma once
#include <string>
#include <stdint.h>
#include <cwchar>
// Duration fields, not wall-clock dates. Quoted text and backslash escapes are literal.
inline bool FormatDuration(const std::wstring& pattern,int64_t milliseconds,std::wstring& output,std::wstring& error) {
    output.clear();error.clear();bool field=false;
    if(pattern.empty()||pattern.size()>96){error=L"格式长度须为 1–96 个字符。";return false;}
    for(auto c:pattern)if(c<32){error=L"格式不能包含换行或控制字符。";return false;}
    uint64_t seconds=milliseconds>0?static_cast<uint64_t>(milliseconds)/1000:0;
    for(size_t i=0;i<pattern.size();) {
        wchar_t c=pattern[i++];
        if(c==L'\\'){if(i==pattern.size()){error=L"反斜杠后需要一个字符。";return false;}output+=pattern[i++];continue;}
        if(c==L'\'') {bool closed=false;while(i<pattern.size()){c=pattern[i++];if(c==L'\''){closed=true;break;}output+=c;}if(!closed){error=L"请补全用于包围文字的单引号。";return false;}continue;}
        if(c==L'H'||c==L'h'||c==L'm'||c==L's'||c==L'd') {
            size_t width=1;while(i<pattern.size()&&pattern[i]==c){++width;++i;}
            if(width>2){error=L"时长字段最多重复两次，例如 HH、mm、ss。";return false;}
            uint64_t n=c==L'H'?seconds/3600:c==L'h'?(seconds/3600)%24:c==L'm'?(seconds/60)%60:c==L's'?seconds%60:seconds/86400;
            wchar_t b[32];swprintf_s(b,L"%0*llu",static_cast<int>(width),static_cast<unsigned long long>(n));output+=b;field=true;
        } else if((c>=L'A'&&c<=L'Z')||(c>=L'a'&&c<=L'z')){error=L"支持 H、h、m、s、d；英文字面量请放在单引号内。";return false;}
        else if(c<32){error=L"格式不能包含换行或控制字符。";return false;}
        else output+=c;
        if(output.size()>160){error=L"格式结果过长，请缩短格式。";return false;}
    }
    if(!field){error=L"格式至少包含一个时长字段，例如 HH:mm:ss。";return false;}
    return true;
}
