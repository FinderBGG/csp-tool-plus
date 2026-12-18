#pragma once
#include "OwnedBridgeAbi.h"
#include <cstddef>
#include <cstring>

namespace BrushLabRowUpload::Compact {
using Row = BrushGpuCompute::Row;
constexpr uint32_t HeaderBytes = 160;
constexpr uint32_t PerRowBytes = 48;
constexpr uint32_t Bytes(size_t count) noexcept { return HeaderBytes + uint32_t(count) * PerRowBytes; }

enum class Layout : unsigned char { Unchecked, Full, Shared };

inline bool EligibleCount(size_t count) noexcept { return count >= 2 && count <= 256; }

inline bool SameParameters(const Row& a, const Row& b) noexcept {
    return a.geometry[2] == b.geometry[2] && a.geometry[3] == b.geometry[3] &&
           std::memcmp(a.flags,b.flags,sizeof(a.flags)) == 0 &&
           std::memcmp(reinterpret_cast<const unsigned char*>(&a) + offsetof(Row,ink),
                       reinterpret_cast<const unsigned char*>(&b) + offsetof(Row,ink),
                       offsetof(Row,location) - offsetof(Row,ink)) == 0 &&
           a.location[2] == b.location[2] && a.location[3] == b.location[3];
}

// A prepared layout describes only the immutable row vector checked by its Command.
inline bool CanPack(const std::vector<Row>& rows, Layout layout=Layout::Unchecked) noexcept {
    if (!EligibleCount(rows.size())) return false;
    if (layout != Layout::Unchecked) return layout == Layout::Shared;
    for (size_t i = 1; i < rows.size(); ++i) {
        if (!SameParameters(rows.front(),rows[i])) return false;
    }
    return true;
}

inline uint32_t WriteFull(void* mapped, const std::vector<Row>& rows, uint32_t mixedPixels) noexcept {
    const auto bytes = static_cast<uint32_t>(rows.size()*sizeof(Row));
    std::memcpy(mapped,rows.data(),bytes);
    if (mixedPixels) std::memcpy(static_cast<unsigned char*>(mapped)+offsetof(Row,location)+12,&mixedPixels,sizeof(mixedPixels));
    return bytes;
}

// The map is write-only. Construct metadata in ordinary memory and never read from the map.
inline void WriteHeader(void* mapped, uint32_t count, uint32_t mixedPixels, const Row& first) noexcept {
    auto* out = static_cast<unsigned char*>(mapped);
    const uint32_t header[] = {count, mixedPixels, 0, 0};
    static_assert(sizeof(header) + sizeof(Row) == HeaderBytes);
    static_assert(sizeof(header) + sizeof(Row::origin) + sizeof(Row::step) == PerRowBytes);
    std::memcpy(out, header, sizeof(header));
    std::memcpy(out + sizeof(header), &first, sizeof(Row));
}

inline void Write(void* mapped, const std::vector<Row>& rows, uint32_t mixedPixels) noexcept {
    WriteHeader(mapped,static_cast<uint32_t>(rows.size()),mixedPixels,rows.front());
    auto* out = static_cast<unsigned char*>(mapped) + HeaderBytes;
    for (const Row& row : rows) {
        const uint32_t variable[] = {row.geometry[0], row.geometry[1], uint32_t(row.location[0]), uint32_t(row.location[1])};
        std::memcpy(out, variable, sizeof(variable));
        std::memcpy(out + sizeof(variable), reinterpret_cast<const unsigned char*>(&row) + offsetof(Row, origin),
                    sizeof(Row::origin) + sizeof(Row::step));
        out += PerRowBytes;
    }
}

// Full row tables start at pixel offset zero. The compact table starts with a nonzero row count.
inline constexpr char ShaderRows[] = R"HLSL(
Buffer<uint4> rowWords : register(t2);
GpuRow loadMappedRow(uint index) {
    uint4 header=rowWords[0];
    GpuRow row;
    [branch] if(header.x!=0u) {
        uint base=10u+3u*index;
        uint4 variable=rowWords[base];
        row.geometry=uint4(variable.xy,rowWords[1].zw); row.flags=rowWords[2];
        row.origin=asint(rowWords[base+1]); row.step=asint(rowWords[base+2]);
        row.ink=rowWords[5]; row.colors=rowWords[6];
        row.paperInfo=asint(rowWords[7]); row.paperAffine=rowWords[8];
        row.location=asint(uint4(variable.zw,rowWords[9].zw));
        if(index==0u && header.y!=0u)row.location.w=asint(header.y);
    } else {
        uint base=9u*index;
        row.geometry=rowWords[base]; row.flags=rowWords[base+1];
        row.origin=asint(rowWords[base+2]); row.step=asint(rowWords[base+3]);
        row.ink=rowWords[base+4]; row.colors=rowWords[base+5];
        row.paperInfo=asint(rowWords[base+6]); row.paperAffine=rowWords[base+7];
        row.location=asint(rowWords[base+8]);
    }
    return row;
}
uint mappedMixedPixelCount() {
    uint4 header=rowWords[0];
    return header.x!=0u ? header.y : rowWords[8].w;
}
)HLSL";
}
