#include "IdleGateRule.h"
#include "TestAssert.h"
#include <stdio.h>
int main(){
    IdleGateState s;
    { const bool _csp_ok = static_cast<bool>(!IdleGateAllow(s,1,100,200100)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!IdleGateAllow(s,1,100,200100)"); }
    { const bool _csp_ok = static_cast<bool>(!IdleGateAllow(s,1,100,300100)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!IdleGateAllow(s,1,100,300100)"); }
    { const bool _csp_ok = static_cast<bool>(IdleGateAllow(s,1,300200,300201)); CSPPLUS_REQUIRE_MSG(_csp_ok, "IdleGateAllow(s,1,300200,300201)"); }
    { const bool _csp_ok = static_cast<bool>(!IdleGateAllow(s,1,300200,300500)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!IdleGateAllow(s,1,300200,300500)"); }
    { const bool _csp_ok = static_cast<bool>(!IdleGateAllow(s,1,300200,421000)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!IdleGateAllow(s,1,300200,421000)"); }
    { const bool _csp_ok = static_cast<bool>(IdleGateAllow(s,1,421100,421101)); CSPPLUS_REQUIRE_MSG(_csp_ok, "IdleGateAllow(s,1,421100,421101)"); }
    { const bool _csp_ok = static_cast<bool>(IdleGateAllow(s,1,0xfffffff0,0xfffffff1)); CSPPLUS_REQUIRE_MSG(_csp_ok, "IdleGateAllow(s,1,0xfffffff0,0xfffffff1)"); }
    { const bool _csp_ok = static_cast<bool>(!IdleGateAllow(s,1,0xfffffff0,30)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!IdleGateAllow(s,1,0xfffffff0,30)"); }
    { const bool _csp_ok = static_cast<bool>(IdleGateAllow(s,1,31,32)); CSPPLUS_REQUIRE_MSG(_csp_ok, "IdleGateAllow(s,1,31,32)"); }
    { const bool _csp_ok = static_cast<bool>(IdleGateAllow(s,2,100,101)); CSPPLUS_REQUIRE_MSG(_csp_ok, "IdleGateAllow(s,2,100,101)"); }
    puts("PASS 10 PC-input gate cases: heartbeat, idle, resume, tick wrap, new recorder");
}
