#include "IdleGateRule.h"
#include <cassert>
#include <stdio.h>
int main(){
    IdleGateState s;
    assert(!IdleGateAllow(s,1,100,200100));
    assert(!IdleGateAllow(s,1,100,300100));
    assert(IdleGateAllow(s,1,300200,300201));
    assert(!IdleGateAllow(s,1,300200,300500));
    assert(!IdleGateAllow(s,1,300200,421000));
    assert(IdleGateAllow(s,1,421100,421101));
    assert(IdleGateAllow(s,1,0xfffffff0,0xfffffff1));
    assert(!IdleGateAllow(s,1,0xfffffff0,30));
    assert(IdleGateAllow(s,1,31,32));
    assert(IdleGateAllow(s,2,100,101));
    puts("PASS 10 PC-input gate cases: heartbeat, idle, resume, tick wrap, new recorder");
}
