#include "DurationFormat.h"
#include <cassert>
#include <stdio.h>
int main(){std::wstring out,err;
assert(FormatDuration(L"HH:mm:ss",0,out,err)&&out==L"00:00:00");
assert(FormatDuration(L"HH:mm:ss",59999,out,err)&&out==L"00:00:59");
assert(FormatDuration(L"HH:mm:ss",60000,out,err)&&out==L"00:01:00");
assert(FormatDuration(L"HH:mm:ss",90061000,out,err)&&out==L"25:01:01");
assert(FormatDuration(L"d天hh:mm:ss",90061000,out,err)&&out==L"1天01:01:01");
assert(FormatDuration(L"H小时m分s秒",3661000,out,err)&&out==L"1小时1分1秒");
assert(FormatDuration(L"'Time: 'HH:mm:ss",3661000,out,err)&&out==L"Time: 01:01:01");
assert(FormatDuration(L"\\HH:mm:ss",3661000,out,err)&&out==L"H1:01:01");
assert(!FormatDuration(L"yyyy-MM-dd",1000,out,err));
assert(!FormatDuration(L"HHH:mm:ss",1000,out,err));
assert(!FormatDuration(L"'open",1000,out,err));
assert(!FormatDuration(L"HH\\",1000,out,err));
assert(!FormatDuration(L"文字",1000,out,err));
assert(!FormatDuration(L"",1000,out,err));
puts("PASS 14 duration format cases: zero, rollovers, >24h, days, literals, invalid input");}
