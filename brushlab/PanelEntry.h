#pragma once
#include <windows.h>
#include <cstdint>

#pragma pack(push, 4)
struct BrushOptimizeSettingsV1 {
    uint32_t structSize;        // sizeof(BrushOptimizeSettingsV1) == 48
    uint32_t version;           // 1
    uint32_t flags;             // capability / field-valid bits:
                                //   0x3ff=V1 base, 0x400=vramMipmap, 0x800=3-mode enum 0/1/2,
                                //   0x1000=naturalMediaMode (0..3 hot-apply), 0x2000=predictiveStroke (0/1 hot-apply),
                                //   0x4000=headless Phase-A early startup apply (owner==nullptr when catchup==0 && tipCursor==0),
                                //   0x8000=separate gpuVram field (when unset, gpuVram mirrors ownedCpu for legacy callers)
    uint8_t  catchup;           // 路径补画（鼠标/数位笔）
    uint8_t  catchupShowPath;   // 补画预览路径（1=显示预览路径, 0=不显示路径）
    uint8_t  tipCursor;         // 笔尖跟随（保留原生轮廓）
    uint8_t  ownedCpu;          // CPU 并行加速
    uint8_t  drawingOpt;        // 高品质绘制加速
    uint8_t  regionTail;        // 行尾批次优化
    uint8_t  hoverDedup;        // 合并悬停重绘
    uint8_t  pacing;            // 8 ms 展示节拍
    uint8_t  dragOpt;           // 调整笔刷大小去重
    uint8_t  previewQueue;      // 合并预览刷新
    uint8_t  vramMipmap;        // bit10/11: 0=关(0-LSB), 1=标准 Mipmap(Lanczos-3), 2=清晰采样(类 PS: Lanczos-3 + Catmull-Rom) (需 gpuVram)
    uint8_t  naturalMediaMode;  // bit12: 0=关(0-LSB), 1=OKLab光学混色, 2=水彩湿边+纸纹, 3=全部开启 (需 gpuVram)
    uint32_t runtimeStatus;     // bit0=moduleReady, bit1=busyDiagnostic, bit2=catchupPendingStop
    uint8_t  predictiveStroke;  // bit13: 0=关, 1=1帧预测笔帽+起笔防尖刺 (需 catchup)
    uint8_t  gpuVram;           // bit15: 0=关, 1=GPU 显存加速（显存常驻累加引擎）
    uint8_t  reserved[2];
    uint32_t reserved2[4];
};
#pragma pack(pop)
static_assert(sizeof(BrushOptimizeSettingsV1) == 48, "BrushOptimizeSettingsV1 ABI size");

namespace BrushLabPanelEntry {
// Call only after the existing exact-host/SDK registration succeeds, and only
// once per actual initialized Instance. Termination revokes direct opening.
void ModuleInitialized() noexcept;
void ModuleTerminated() noexcept;
}
extern "C" __declspec(dllexport) BOOL WINAPI CSPBrushLab_OpenPanelV1(HWND owner) noexcept;
extern "C" __declspec(dllexport) BOOL WINAPI CSPBrushLab_QueryOptimizationStateV1(BrushOptimizeSettingsV1* outState) noexcept;
extern "C" __declspec(dllexport) BOOL WINAPI CSPBrushLab_ApplyOptimizationSettingsV1(HWND owner, const BrushOptimizeSettingsV1* desired) noexcept;
