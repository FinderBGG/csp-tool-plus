#include "DurationFormat.h"
#include "TestAssert.h"
#include <stdio.h>
int main(){std::wstring out,err;
CSPPLUS_REQUIRE(FormatDuration(L"HH:mm:ss",0,out,err)&&out==L"00:00:00");
CSPPLUS_REQUIRE(FormatDuration(L"HH:mm:ss",59999,out,err)&&out==L"00:00:59");
CSPPLUS_REQUIRE(FormatDuration(L"HH:mm:ss",60000,out,err)&&out==L"00:01:00");
CSPPLUS_REQUIRE(FormatDuration(L"HH:mm:ss",90061000,out,err)&&out==L"25:01:01");
CSPPLUS_REQUIRE(FormatDuration(L"d天hh:mm:ss",90061000,out,err)&&out==L"1天01:01:01");
CSPPLUS_REQUIRE(FormatDuration(L"H小时m分s秒",3661000,out,err)&&out==L"1小时1分1秒");
CSPPLUS_REQUIRE(FormatDuration(L"'Time: 'HH:mm:ss",3661000,out,err)&&out==L"Time: 01:01:01");
CSPPLUS_REQUIRE(FormatDuration(L"\\HH:mm:ss",3661000,out,err)&&out==L"H1:01:01");
CSPPLUS_REQUIRE(!FormatDuration(L"yyyy-MM-dd",1000,out,err));
CSPPLUS_REQUIRE(!FormatDuration(L"HHH:mm:ss",1000,out,err));
CSPPLUS_REQUIRE(!FormatDuration(L"'open",1000,out,err));
CSPPLUS_REQUIRE(!FormatDuration(L"HH\\",1000,out,err));
CSPPLUS_REQUIRE(!FormatDuration(L"文字",1000,out,err));
CSPPLUS_REQUIRE(!FormatDuration(L"",1000,out,err));
CspPlus::UiLanguage::SetMode(CspPlus::UiLanguage::Mode::ZhCN);
CSPPLUS_REQUIRE(!FormatDuration(L"",1000,out,err)&&err.find(L"格式长度")!=std::wstring::npos);
CspPlus::UiLanguage::SetMode(CspPlus::UiLanguage::Mode::EnUS);
CSPPLUS_REQUIRE(!FormatDuration(L"",1000,out,err)&&err.find(L"Pattern length")!=std::wstring::npos);
CspPlus::UiLanguage::ResetForTests();
puts("PASS 16 duration format cases: zero, rollovers, >24h, days, literals, invalid input, bilingual errors");}
