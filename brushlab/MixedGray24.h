#pragma once
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <emmintrin.h>
#include <tmmintrin.h>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace BrushLabMixed24 {
struct BadWord {};
struct Word { unsigned char bytes[3]; };
static_assert(sizeof(Word)==3);
inline uint32_t Bytes(size_t pixels) noexcept { return uint32_t(3*pixels+(pixels&3u)); }
inline uint32_t Read(const unsigned char* s) noexcept {
    return uint32_t(s[0]) | (uint32_t(s[1])<<8) | (uint32_t(s[2])<<16);
}
inline __m128i Four(const unsigned char* s) noexcept {
    uint32_t a,b,c;
    std::memcpy(&a,s,4);std::memcpy(&b,s+4,4);std::memcpy(&c,s+8,4);
    return _mm_setr_epi32(a&0xffffffu,((a>>24)|(b<<8))&0xffffffu,
                         ((b>>16)|(c<<16))&0xffffffu,c>>8);
}

inline bool CanShuffleEight() noexcept {
    static const bool available=IsProcessorFeaturePresent(PF_SSSE3_INSTRUCTIONS_AVAILABLE)!=FALSE;
    return available;
}

// Two overlapping loads cover exactly the 24 bytes of eight samples, including at a row end.
// Returning false lets the caller copy the eight untouched input pixels together.
inline bool ReadEight(const unsigned char* src,__m128i& first,__m128i& second) noexcept {
    const auto lo=_mm_loadu_si128(reinterpret_cast<const __m128i*>(src));
    const auto hi=_mm_loadu_si128(reinterpret_cast<const __m128i*>(src+8));
    const auto empty=_mm_cmpeq_epi8(_mm_or_si128(lo,hi),_mm_setzero_si128());
    if(_mm_movemask_epi8(empty)==0xffff)return false;
    first=_mm_shuffle_epi8(lo,_mm_setr_epi8(0,1,2,-1,3,4,5,-1,6,7,8,-1,9,10,11,-1));
    second=_mm_shuffle_epi8(hi,_mm_setr_epi8(4,5,6,-1,7,8,9,-1,10,11,12,-1,13,14,15,-1));
    return true;
}

inline Microsoft::WRL::ComPtr<ID3D11ComputeShader> Compile(ID3D11Device* device,std::string source) {
    auto replace=[&](std::string_view from,std::string_view to) {
        const auto pos=source.find(from);
        if(pos==source.npos || source.find(from,pos+from.size())!=source.npos)return false;
        source.replace(pos,from.size(),to);return true;
    };
    if(!replace("[numthreads(64,1,1)]\nvoid main(uint3 pos:SV_DispatchThreadID) {","GpuRow mixedRow(uint rowIndex) {") ||
       !replace("GpuRow row=loadMappedRow(pos.y);","GpuRow row=loadMappedRow(rowIndex);") ||
       !replace("    if(pos.x>=row.geometry.y)return;","    return row;\n}\nuint mixedPixel(GpuRow row,uint x) {\n    uint3 pos=uint3(x,0,0);") ||
       !replace("if(!coverage){output[index]=0u;return;}","if(!coverage)return 0u;") ||
       !replace("output[index]=coverage ? (coverage|(mean<<16u)) : 0u;",
                "if(!coverage)return 0u;\n    return (coverage>32768u || mean>255u) ? 65535u : (coverage|(mean<<16u));"))return {};
    // A row owns the aligned output DWORDs whose first byte lies in that row.
    // The last word can need the first sample from the next row. The last row uses zero padding.
    source+=R"HLSL(
groupshared uint rowSamples[129];
[numthreads(128,1,1)]
void main(uint3 group:SV_GroupID,uint lane:SV_GroupIndex) {
    GpuRow row=mixedRow(group.y);
    uint width=row.geometry.y;
    uint rowEnd=row.geometry.x+width;
    if(lane<width)rowSamples[lane]=mixedPixel(row,lane);
    if(lane==0u) {
        uint edge=0u;
        if(rowEnd<mappedMixedPixelCount() && ((3u*rowEnd)&3u)!=0u)
            edge=mixedPixel(mixedRow(group.y+1u),0u);
        rowSamples[width]=edge;
    }
    GroupMemoryBarrierWithGroupSync();
    uint firstByte=3u*row.geometry.x;
    uint word=(firstByte+3u)/4u+lane;
    if(4u*word>=3u*rowEnd)return;
    uint relativeByte=4u*word-firstByte;
    uint pixel=relativeByte/3u;
    uint shift=8u*(relativeByte-3u*pixel);
    output[word]=(rowSamples[pixel]>>shift)|(rowSamples[pixel+1u]<<(24u-shift));
}
)HLSL";
    Microsoft::WRL::ComPtr<ID3DBlob> code;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> program;
    if(FAILED(D3DCompile(source.data(),source.size(),"PackedMixedBrushRows",nullptr,nullptr,
                         "main","cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,nullptr)))return {};
    if(FAILED(device->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&program)))return {};
    return program;
}
}
