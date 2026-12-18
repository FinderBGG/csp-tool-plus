#pragma once
#include <stdint.h>
namespace CspFeatures {
// Bit 32 is retired. Keep all remaining feature identities stable.
enum : uint32_t {HSV=1,ColorBalance=2,ToneCurve=4,TimeLapse=8,ApplyEffects=16,SmoothTransform=64,SmoothBrush=256,
    All=HSV|ColorBalance|ToneCurve|TimeLapse|ApplyEffects|SmoothTransform|SmoothBrush};
// Versioned plain ABI shared by core and its CSP-themed settings companion.
struct State {uint32_t size=sizeof(State),available=0,enabled=0,filters=0;};
inline uint32_t Merge(uint32_t previous,uint32_t requested,uint32_t available){
    return (previous&~(available&All))|(requested&available&All);
}
}
