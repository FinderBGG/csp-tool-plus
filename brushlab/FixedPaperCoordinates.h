#pragma once
#include "region_tail_legacy/BrushGpuShader.h"
#include "FixedPaperLayout.h"
#include <array>
#include <cstdint>
#include <string_view>

namespace BrushLabFixedPaper {

// Share the complete existing compute shader. Only the coordinate function has a
// second implementation. C++ resolves the splice at build time, never per brush job.
inline constexpr std::string_view generic{BrushGpuCompute::shaderText};
inline constexpr std::string_view signature="int2 paperCoordinate(uint2 pos,int4 paperInfo,uint4 paperAffine) {";
inline constexpr auto function=generic.find(signature);
static_assert(function!=generic.npos && generic.find(signature,function+1)==generic.npos);
inline constexpr auto body=function+signature.size();
inline constexpr auto close=generic.find("\n}\n",body);
static_assert(close!=generic.npos && generic.find("[numthreads",body)>close);
inline constexpr std::string_view fixedBody=R"HLSL(
    int2 xy = asint(pos + asuint(paperInfo.zw));
    // High 32 bits of signed x * 0x280000000 modulo 2^64, including negative odd x.
    uint2 high = (asuint(xy) << 1) + asuint(xy >> 1);
    int2 scaled = asint(high);
    return int2(wrap(scaled.x,200),wrap(scaled.y,200));)HLSL";
inline constexpr auto source=[] {
    std::array<char,body+fixedBody.size()+generic.size()-close+1> text{};
    size_t at=0;
    for (char c:generic.substr(0,body)) text[at++]=c;
    for (char c:fixedBody) text[at++]=c;
    for (char c:generic.substr(close)) text[at++]=c;
    return text;
}();
}
