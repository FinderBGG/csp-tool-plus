#pragma once
#include "FixedPaperCoordinates.h"
#include <array>
#include <string>
#include <string_view>

namespace BrushLabZeroInput {
inline constexpr std::string_view base{BrushLabFixedPaper::source.data(),BrushLabFixedPaper::source.size()-1};
inline constexpr std::string_view noCoverage="    if(!coverage)return;";
inline constexpr std::string_view destination="    uint index=row.geometry.x+pos.x;";
inline constexpr auto early=base.find(noCoverage);
inline constexpr auto ending=base.find(destination);
inline constexpr auto closing=base.find("\n}",ending);
static_assert(early!=base.npos && ending!=base.npos && closing!=base.npos && early<ending);
static_assert(base.find(noCoverage,early+1)==base.npos && base.find(destination,ending+1)==base.npos);
inline constexpr std::string_view zeroCoverage=R"HLSL(    uint index=row.geometry.x+pos.x;
    if(!coverage){output[index]=uint2(0,0);return;})HLSL";
inline constexpr std::string_view zeroBlend=R"HLSL(    uint alpha=min(ink.y*coverage,0x40000000u)>>15;
    output[index]=alpha ? uint2(alpha,color&0xffffffu) : uint2(0,0);)HLSL";
// Every admitted row maps to a disjoint contiguous output range. Every active
// invocation writes a value, including zero coverage and zero final opacity.
inline constexpr auto zeroSource=[] {
    constexpr auto mid=base.substr(early+noCoverage.size(),ending-early-noCoverage.size());
    constexpr auto tail=base.substr(closing);
    std::array<char,early+zeroCoverage.size()+mid.size()+zeroBlend.size()+tail.size()+1> out{};
    size_t at=0;
    for(char c:base.substr(0,early)) out[at++]=c;
    for(char c:zeroCoverage) out[at++]=c;
    for(char c:mid) out[at++]=c;
    for(char c:zeroBlend) out[at++]=c;
    for(char c:tail) out[at++]=c;
    return out;
}();

inline std::string BuildZeroSource(std::string_view src) {
    const auto e=src.find(noCoverage);
    const auto d=src.find(destination);
    const auto c=d!=src.npos ? src.find("\n}",d) : src.npos;
    if(e==src.npos || d==src.npos || c==src.npos || e>=d ||
       src.find(noCoverage,e+1)!=src.npos || src.find(destination,d+1)!=src.npos) return {};
    std::string out;
    out.reserve(src.size()+128);
    out.append(src.substr(0,e));
    out.append(zeroCoverage);
    out.append(src.substr(e+noCoverage.size(),d-e-noCoverage.size()));
    out.append(zeroBlend);
    out.append(src.substr(c));
    return out;
}
}
