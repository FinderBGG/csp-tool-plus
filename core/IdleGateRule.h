#pragma once
#include <stdint.h>
struct IdleGateState { uintptr_t object=0; uint32_t lastInput=0; bool used=false; };
// Equal OS input timestamps mean no new PC input, even if CSP receives events.
inline bool IdleGateAllow(IdleGateState& s,uintptr_t object,uint32_t input,uint32_t now) {
    if(!s.used || s.object!=object) {
        s.used=true;s.object=object;s.lastInput=input;
        return static_cast<uint32_t>(now-input)<1000;
    }
    if(s.lastInput==input)return false;
    s.lastInput=input;return true;
}
