#pragma once
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdint>

namespace TonalSmoothModule {

inline constexpr uint32_t Feature = 65536u; // 1u << 16

struct ResolvedTargets {
    // Direct Level Correction (编辑 -> 色调校正 -> 色阶修正)
    uint32_t rvaDirectLevelsCallback = 0;
    uint32_t rvaDirectLevelsDelayData = 0; // writable .data uint32_t (200 -> 0)
    uint32_t rvaGetEventType = 0;
    uint32_t rvaGetAtomId = 0;
    uint32_t rvaIsTimerEvent = 0;
    uint32_t rvaLevelsChangeAtomGlobal = 0;

    // Direct Gradient Map (编辑 -> 色调校正 -> 渐变映射) 50ms immediate bytes
    uint32_t rvaGradientParamImm50 = 0;
    uint32_t rvaGradientFrameImm50 = 0;

    // Direct Color Transfer / Color Match (编辑 -> 色调校正 -> 颜色参考/色彩参考) 50ms immediate bytes
    uint32_t rvaColorTransferParamImm50 = 0;
    uint32_t rvaColorTransferFrameImm50 = 0;

    // Unified Adjustment Layer Modal Dispatcher (新建/双击编辑全部 8 类色调校正图层)
    uint32_t rvaAdjLayerDispatcher = 0;

    // CanvasView 10ms -> 1ms progressive refresh path during Adjustment Layer modal
    // UDM 4.x 3-arg helper (rvaUdmCanvasDispatch), CSP 5.0/5.1 4-arg helper (rvaCspCanvasDispatch4),
    // OR CSP 5.2+ PWCanvasView vtable slot (rvaCanvasViewVtable + canvasRequestSlotOffset)
    uint32_t rvaUdmCanvasDispatch = 0;
    uint32_t rvaCspCanvasDispatch4 = 0;
    uint32_t rvaCanvasViewVtable = 0;
    uint32_t canvasRequestSlotOffset = 0;

    bool HasAnyTarget() const noexcept {
        return rvaDirectLevelsDelayData != 0 ||
               rvaGradientParamImm50 != 0 ||
               rvaColorTransferParamImm50 != 0 ||
               (rvaAdjLayerDispatcher != 0 &&
                (rvaUdmCanvasDispatch != 0 || rvaCspCanvasDispatch4 != 0 ||
                 (rvaCanvasViewVtable != 0 && canvasRequestSlotOffset != 0)));
    }
};

// Pure offline/runtime zero-RVA decoder (also used by offline dual-host verification tests).
bool ResolveHostTargets(const uint8_t* imgBase, ResolvedTargets& out) noexcept;

// Lifecycle
bool Initialize(unsigned char* hostBase, const wchar_t* iniPath) noexcept;
void Shutdown() noexcept;

// Live settings control (unified with WorkTimeSettings "色调调整流畅化")
bool Available() noexcept;
bool Requested() noexcept;
bool Active() noexcept;
bool Enabled() noexcept;
bool SetEnabled(bool enabled) noexcept;
void CommitPreference(bool enabled) noexcept;
void ReloadFromIni() noexcept;

} // namespace TonalSmoothModule
