#pragma once
#include "BrushPaperSource.h"
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <vector>

namespace BrushPaperRaster {

using CheckedCopy = bool (*)(void*,const void*,size_t);
constexpr size_t BlockBytes = 64 * 1024;

struct CaptureWork {
    size_t pixels = 0;
    size_t rows = 0;
    size_t reads = 0;
    size_t rejectedBlocks = 0;
    bool packed = false;
};

// Read only the width active bytes of each row. The adapter checks the source
// lifetime, full readable span and destination aliases before this call.
inline bool Capture(const uint8_t* source,int width,int height,int pitch,size_t maxPixels,
                    CheckedCopy copy,std::vector<uint32_t>& output,CaptureWork& work,
                    BrushPaperSource::Source::Handle* immutable=nullptr) {
    if (!source || !copy || width<=0 || height<=0 || pitch<width || size_t(pitch)>BlockBytes ||
        size_t(height)>maxPixels/size_t(width) || size_t(height)>SIZE_MAX/size_t(pitch)) return false;
    const size_t rowBytes=size_t(width);
    const size_t totalRows=size_t(height);
    const size_t blockRows=(std::min)(totalRows,BlockBytes/rowBytes);
    CaptureWork count{rowBytes*totalRows,totalRows,0,0,pitch==width};
    // Only bytes returned by successful checked reads ever reach the output.
    // Reuse a thread-local 8-bit + widened cache when the paper bytes match across dabs:
    // preserves full checked-read safety while avoiding 428 MB/stroke widening and enabling
    // O(1) Owner Handle equality in SharedGpuRequest.
    struct ThreadPaperCache {
        std::vector<uint8_t> scratch;
        BrushPaperSource::Source::Handle source;
        std::vector<uint32_t> words;
    };
    static thread_local ThreadPaperCache cache;

    const bool useCache = immutable != nullptr;
    uint8_t* rawBuf = nullptr;
    std::unique_ptr<uint8_t[]> scratch;
    if (useCache) {
        if (cache.scratch.size() < count.pixels) cache.scratch.resize(count.pixels);
        rawBuf = cache.scratch.data();
    } else {
        scratch.reset(new uint8_t[rowBytes*blockRows]);
    }
    std::vector<uint32_t> result;
    if (!useCache) result.reserve(count.pixels);
    for (size_t y=0;y<totalRows;y+=blockRows) {
        const size_t rows=(std::min)(blockRows,totalRows-y);
        const size_t bytes=rows*rowBytes;
        const auto* first=source+y*size_t(pitch);
        auto* block=useCache ? rawBuf+y*rowBytes : scratch.get();
        bool filled=false;
        if (count.packed && rows>1) {
            ++count.reads;
            filled=copy(block,first,bytes);
            if (!filled) ++count.rejectedBlocks;
        }
        if (!filled) {
            // A provider may admit only one row at a time. Re-read the entire
            // block through the original row checks, including any partial prefix.
            for (size_t row=0;row<rows;++row) {
                if (!copy(block+row*rowBytes,first+row*size_t(pitch),rowBytes)) return false;
            }
            count.reads+=rows;
        }
        if (!useCache) result.insert(result.end(),block,block+bytes);
    }
    if (useCache) {
        if (cache.source && cache.source->size()==count.pixels &&
            std::memcmp(cache.source->data(), rawBuf, count.pixels)==0 &&
            cache.words.size()==count.pixels) {
            *immutable = cache.source;
            output = cache.words; // flat memcpy, zero widening loop
        } else {
            std::unique_ptr<uint8_t[]> retained(new(std::nothrow) uint8_t[count.pixels]);
            if (retained) std::memcpy(retained.get(), rawBuf, count.pixels);
            cache.words.resize(count.pixels);
            for (size_t i=0;i<count.pixels;++i) cache.words[i]=rawBuf[i];
            cache.source = BrushPaperSource::Source::Retain(std::move(retained),count.pixels);
            *immutable = cache.source;
            output = cache.words;
        }
    } else {
        output.swap(result);
    }
    work=count;
    return true;
}

struct Samples {
    std::atomic<uint64_t> captures{0},compact{0},rows{0},reads{0},pixels{0},rejectedBlocks{0};

    void Record(const CaptureWork& work) noexcept {
        static thread_local unsigned serial=0;
        if ((serial++ & 63u)!=0) return;
        captures.fetch_add(1,std::memory_order_relaxed);
        compact.fetch_add(work.packed,std::memory_order_relaxed);
        rows.fetch_add(work.rows,std::memory_order_relaxed);
        reads.fetch_add(work.reads,std::memory_order_relaxed);
        pixels.fetch_add(work.pixels,std::memory_order_relaxed);
        rejectedBlocks.fetch_add(work.rejectedBlocks,std::memory_order_relaxed);
    }

    void Write(std::FILE* file) const noexcept {
        std::fprintf(file,"\"paper_raster_capture\":{\"stride\":64,\"captures\":%llu,"
            "\"contiguous\":%llu,\"logical_rows\":%llu,\"checked_reads\":%llu,"
            "\"pixels\":%llu,\"rejected_blocks\":%llu},",
            captures.load(std::memory_order_relaxed),compact.load(std::memory_order_relaxed),
            rows.load(std::memory_order_relaxed),reads.load(std::memory_order_relaxed),
            pixels.load(std::memory_order_relaxed),rejectedBlocks.load(std::memory_order_relaxed));
    }
};

inline Samples sampled;
}

inline bool BrushPaperSource::Projection::Read(const uint8_t* input,int width,int height,int pitch,
        size_t limit,bool (*copy)(void*,const void*,size_t),BrushPaperRaster::CaptureWork& work) {
    return BrushPaperRaster::Capture(input,width,height,pitch,limit,copy,words_,work,&source_);
}
