#pragma once
#include <windows.h>
#include <cstdint>
#include "InputDspFilter.h"

namespace BrushLabStylusBridge {

// Exact CSP 5.1.5 0x60-byte unified tablet packet layout
// (shared by TabletPC 0x1ea6490, Wintab 0x1e82dd0, and RealTimeStylus 0x1e81f77 -> TabletManager::DispatchPenEvent 0x1e84770).
struct alignas(8) CspTabletPacket {
    uint32_t kind = 0;         // +0x00: 1=Packet, 2=ProximityEnter, 3=ProximityLeave
    int32_t  screenX = 0;      // +0x04
    int32_t  screenY = 0;      // +0x08
    uint32_t pad0c = 0;        // +0x0c
    double   subpixelX = 0.0;  // +0x10
    double   subpixelY = 0.0;  // +0x18
    double   pressure = 0.0;   // +0x20: normalized [0.0, 1.0] (full >1024 precision)
    int32_t  azimuth = 0;      // +0x28
    int32_t  altitude = 90;    // +0x2c
    int32_t  rotation = 0;     // +0x30
    uint32_t pad34 = 0;        // +0x34
    uint32_t modifiers = 0;    // +0x38
    uint32_t pad3c = 0;        // +0x3c
    uint32_t toolType = 0;     // +0x40: 1=Puck/Cursor, 2=StylusTip, 3=Eraser/Inverted
    uint32_t buttons = 0;      // +0x44: bit0=tip contact, bit1=barrel
    uint64_t timestampMs = 0;  // +0x48: 32-bit dwTime zero-extended
    uint32_t extraMod = 0;     // +0x50: bit0=Shift, bit1=Ctrl, bit2=Alt
    uint32_t pad54[3]{};       // +0x54..+0x5f
};
static_assert(sizeof(CspTabletPacket) == 0x60, "CspTabletPacket must be 0x60 bytes");

// Exact CSP 5.1.5 36-byte Wintab PACKET layout (lcPktData = 0x15e4:
// PK_TIME | PK_CURSOR | PK_BUTTONS | PK_X | PK_Y | PK_NORMAL_PRESSURE | PK_ORIENTATION).
struct WintabPacket36 {
    uint32_t pkTime = 0;           // +0x00
    uint32_t pkCursor = 0;         // +0x04 (% 3 == 2 => Eraser)
    uint32_t pkButtons = 0;        // +0x08
    int32_t  pkX = 0;              // +0x0c
    int32_t  pkY = 0;              // +0x10
    uint32_t pkNormalPressure = 0; // +0x14
    int32_t  orAzimuth = 0;        // +0x18
    int32_t  orAltitude = 0;       // +0x1c
    int32_t  orTwist = 0;          // +0x20
};
static_assert(sizeof(WintabPacket36) == 36, "WintabPacket36 must be 36 bytes");

struct Status {
    bool installed = false;
    bool enabled = false;
    bool tabletPcHooked = false;
    bool wintabHooked = false;
    uint64_t tabletPcHistoryBursts = 0;
    uint64_t tabletPcReplayedPoints = 0;
    uint64_t tabletPcHighResPressures = 0;
    uint64_t tabletPcCoalescedPoints = 0;
    uint64_t tabletPcNonBrushSkips = 0;
    uint64_t wintabDrainedPackets = 0;
    uint64_t wintabMidStrokeDrains = 0;
    uint64_t wintabReplayedPackets = 0;
    uint64_t wintabCoalescedPoints = 0;
    uint64_t wintabNonBrushSkips = 0;
    uint64_t wintabRingOverflows = 0;
    uint64_t strokeEndFlushes = 0;
    bool inputDspEnabled = false;
    uint64_t dspSamplesFiltered = 0;
    uint64_t dspSpikesSuppressed = 0;
    uint64_t dspCatchupPoints = 0;
    bool autoSpacingEnabled = false;
    uint64_t autoSpacingCoalesced = 0;
};

using ActiveToolBrushQueryFn = bool(*)() noexcept;
using StrokeFlushFn = void(*)() noexcept;
using CatchupBurstPaceFn = void(*)(HWND canvas, unsigned action) noexcept;
using GuidePushFn = void(*)(HWND canvas, LONG x, LONG y, UINT mappedMsg,
                            uint16_t pressure, uint8_t flags, uint64_t qpc) noexcept;
using GuideProgressFn = void(*)(HWND canvas, uint64_t downQpc, uint64_t committedQpc, bool released) noexcept;
using GuideAbortFn = void(*)(uint64_t upToQpc) noexcept;

bool Install(uintptr_t hostBase) noexcept;
void SetEnabled(bool on, DWORD ownerThread, HWND rootWindow, HWND panelWindow) noexcept;
bool Enabled() noexcept;

void SetActiveToolBrushQueryCallback(ActiveToolBrushQueryFn fn) noexcept;
void SetStrokeFlushCallback(StrokeFlushFn fn) noexcept;
void SetCatchupBurstPaceCallback(CatchupBurstPaceFn fn) noexcept;
void SetGuideCallbacks(GuidePushFn pushFn, GuideProgressFn progressFn, GuideAbortFn abortFn) noexcept;

// Phase 9C: Optional speed-adaptive 1-Euro XY stabilizer + pressure smoothing + catch-up tail.
// Default OFF (0-LSB native pass-through). Also loads %LOCALAPPDATA%\CSPPlus\brushlab_dsp.cfg if present.
void SetInputDspConfig(const BrushLabInputDsp::Config& cfg) noexcept;
BrushLabInputDsp::Config GetInputDspConfig() noexcept;

// Phase 16A: Opt-in lightweight 3-packet initial pressure spike guard (zero XY lag).
void SetPredictiveSpikeGuardEnabled(bool on) noexcept;
bool PredictiveSpikeGuardEnabled() noexcept;

// Phase 20B: Opt-in diameter & speed-adaptive micro-step coalescer (default OFF; also
// controlled by %LOCALAPPDATA%\CSPPlus\ENABLE_AUTO_SPACING).
void SetAutoSpacingEnabled(bool on) noexcept;
bool AutoSpacingEnabled() noexcept;

// Safe, owner-thread-only, non-reentrant, ~6ms-throttled Wintab driver queue drainer.
// Call between dabs or on message pump ticks while CSP is busy rendering heavy brushes
// so tiny Wintab driver ring buffers (32-128 slots) never overflow and the 240Hz DComp
// guide stays live throughout the stall.
void PollWintabDrainOnOwnerThread() noexcept;

// Wait-free cross-thread stylus activity queries (called from WH_MOUSE_LL and MouseBridge).
// - IsStylusInContact(): true while Wintab or TabletPC pen is actively touching the canvas.
// - IsStylusMouseSuppressed(nowQpc): true while in contact OR within the recent Wintab/TabletPC
//   activity window (cleared immediately on WT_PROXIMITY leave / WT_CTXCLOSE), preventing
//   Wintab-synthesized WH_MOUSE_LL mouse events (dwExtraInfo==0) from double-feeding or
//   hijacking LiveCanvasGuide and MouseBridge.
bool IsStylusInContact() noexcept;
bool IsStylusMouseSuppressed(uint64_t nowQpc = 0) noexcept;

Status GetStatus() noexcept;

#ifdef BRUSHLAB_STYLUS_TESTS
struct TestApi {
    using TabletPCOnPointerFn = intptr_t(*)(void* self, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    using TabletPCConvertFn = CspTabletPacket*(*)(CspTabletPacket* out, UINT msg, const POINTER_PEN_INFO* penInfo, uint32_t mods);
    using GetTabletManagerFn = void*(*)();
    using DispatchPenEventFn = void(*)(void* mgr, const CspTabletPacket* pkt);
    using WintabOnMessageFn = intptr_t(*)(void* self, UINT msg, WPARAM wp, LPARAM lp);

    decltype(&GetPointerType) getPointerType = &GetPointerType;
    decltype(&GetPointerPenInfo) getPointerPenInfo = &GetPointerPenInfo;
    decltype(&GetPointerPenInfoHistory) getPointerPenInfoHistory = &GetPointerPenInfoHistory;
    decltype(&GetPointerDeviceProperties) getPointerDeviceProperties = &GetPointerDeviceProperties;
    decltype(&GetRawPointerDeviceData) getRawPointerDeviceData = &GetRawPointerDeviceData;
    HWND (*resolveCanvasAt)(POINT pt) noexcept = nullptr;

    TabletPCOnPointerFn origTabletPCOnPointer = nullptr;
    TabletPCConvertFn convertPenInfo = nullptr;
    GetTabletManagerFn getTabletManager = nullptr;
    DispatchPenEventFn dispatchPenEvent = nullptr;
    WintabOnMessageFn origWintabOnMessage = nullptr;
};

void ResetForTest() noexcept;
void ConfigureForTest(const TestApi& api) noexcept;
intptr_t InvokeTabletPCForTest(void* self, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
intptr_t InvokeWintabForTest(void* self, UINT msg, WPARAM wp, LPARAM lp);
#endif

} // namespace BrushLabStylusBridge
