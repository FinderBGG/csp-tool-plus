#pragma once
#include <cstdint>
namespace BrushGpuShadow {
extern thread_local bool observing;
// Experimental shadow comparison only. Never writes canvas/context data.
void Init();
void Arm();
void Stop();
void Report();
struct Region {
    void* previous=nullptr;void* current=nullptr;
    explicit Region(void* context) noexcept;
    ~Region();
};
struct Row {
    void* owner=nullptr;uint32_t index=0,count=0;
    const void* alpha=nullptr;const void* rgb=nullptr;
    Row(void* context,int32_t first,int32_t last,int32_t y) noexcept;
    ~Row();
};
}
