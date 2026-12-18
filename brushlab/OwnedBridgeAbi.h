#pragma once
#include <cstdint>
#include <vector>
#ifndef BRUSHLAB_BRUSH_GPU_COMPUTE_TYPES_DEFINED
#define BRUSHLAB_BRUSH_GPU_COMPUTE_TYPES_DEFINED
namespace BrushGpuCompute {
struct Pixel {uint32_t alpha,rgb;};
struct Row {
    uint32_t geometry[4]; // packed output offset, count, tip width, tip height
    uint32_t flags[4];    // independent x/y clamp flags
    int32_t origin[4],step[4];
    uint32_t ink[4],colors[4];
    int32_t paper[4];uint32_t affine[4];
    int32_t location[4]; // native destination x/y, not packed-buffer position
};
static_assert(sizeof(Row)==144);
struct Job {
    std::vector<uint32_t> tip,paper;
    std::vector<Row> rows;
    std::vector<Pixel> before,after;
};
}
#endif
static_assert(sizeof(BrushGpuCompute::Job)==120);
static_assert(sizeof(std::vector<BrushGpuCompute::Pixel>)==24);
static_assert(_ITERATOR_DEBUG_LEVEL==0);
