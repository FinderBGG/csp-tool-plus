#pragma once
#include <cstdint>
namespace BrushGpuBatch {
extern thread_local bool participating;
bool Available() noexcept;
void Init();
void Start();
void Stop() noexcept;
void RetireLegacyWorkerForBridge() noexcept;
void Report();
struct Region {
    void* previous=nullptr;void* current=nullptr;
    Region(void* context,const void* points,int mode,uintptr_t caller,bool permitted) noexcept;
    ~Region();
    Region(const Region&)=delete;
};
void BeforeRow(void*,int32_t,int32_t,int32_t) noexcept;
bool TryRow(void*,int32_t,int32_t,int32_t,void(*)(void*,uint32_t*,uint32_t*)) noexcept;
}
