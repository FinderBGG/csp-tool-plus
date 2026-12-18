#pragma once
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstddef>
#include <tuple>

namespace BrushLabSharedGpu {
enum class FieldFormat { Coverage16, MixedGray32, Unavailable32, Recovered32, MixedGray24, None };
struct FieldFormatTotals {
    struct Counts { uint64_t batches=0,rows=0,pixels=0,bytes=0,odd=0,padding=0; };
    std::array<Counts,static_cast<size_t>(FieldFormat::None)> formats{};
    void Record(FieldFormat kind,uint32_t rows,size_t pixels,uint32_t bytes) noexcept {
        if(kind==FieldFormat::None)return;
        auto& c=formats[static_cast<size_t>(kind)];
        ++c.batches;c.rows+=rows;c.pixels+=pixels;c.bytes+=bytes;c.odd+=pixels&1u;
        if(kind==FieldFormat::MixedGray24)c.padding+=pixels&3u;
    }
    void Write(FILE* f) const noexcept {
        constexpr const char* labels[]={"coverage16","mixed_gray32","unavailable32","recovered32","mixed_gray24"};
        static_assert(sizeof(labels)/sizeof(labels[0])==std::tuple_size_v<decltype(formats)>);
        std::fputc('{',f);
        for(size_t i=0;i<formats.size();++i) {
            const auto& c=formats[i];
            std::fprintf(f,"%s\"%s\":{\"batches\":%llu,\"rows\":%llu,\"pixels\":%llu,\"readback_bytes\":%llu,\"odd_batches\":%llu",
                         i?",":"",labels[i],c.batches,c.rows,c.pixels,c.bytes,c.odd);
            if(i==size_t(FieldFormat::MixedGray24))std::fprintf(f,",\"alignment_bytes\":%llu",c.padding);
            std::fputc('}',f);
        }
        std::fputc('}',f);
    }
};
}
