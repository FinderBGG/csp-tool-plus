#include "StylusBridge.h"
#include "BrushHostProfileV2.h"
#include "GpuBrushOutlineBus.h"
#include "LiveCanvasGuide.h"
#include "WindowScope.h"
#include <MinHook.h>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

namespace BrushLabStylusBridge {
namespace {

constexpr UINT kMsgWtPacket    = 0x7ff0u;
constexpr UINT kMsgWtCtxClose  = 0x7ff2u;
constexpr UINT kMsgWtCsrChange = 0x7ff4u;
constexpr UINT kMsgWtProximity = 0x7ff5u;

constexpr USHORT kHidUsagePageDigitizer = 0x0Du;
constexpr USHORT kHidUsageTipPressure   = 0x30u;

constexpr size_t kWintabRingCapacity = 65536u;
constexpr UINT32 kMaxHistoryStack    = 128u;
constexpr UINT32 kMaxHistoryCap      = 1024u;

constexpr wchar_t kCanvasClassName[] = L"742DEA58-ED6B-4402-BC11-20DFC6D08040-7BB2F0E3-9D9B-44A7-A305-4E6692276155";

using TabletPCOnPointerFn = intptr_t(*)(void* self, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
using TabletPCConvertFn   = CspTabletPacket*(*)(CspTabletPacket* out, UINT msg, const POINTER_PEN_INFO* penInfo, uint32_t mods);
using GetTabletManagerFn  = void*(*)();
using DispatchPenEventFn  = void(*)(void* mgr, const CspTabletPacket* pkt);
using WintabOnMessageFn   = intptr_t(*)(void* self, UINT msg, WPARAM wp, LPARAM lp);
using WTPacketFn          = BOOL(WINAPI*)(void* hCtx, UINT wSerial, void* lpPkt);
using WTPacketsGetFn      = int(WINAPI*)(void* hCtx, int cMaxPkts, void* lpPkts);

struct ErrorGuard {
    DWORD saved = GetLastError();
    ~ErrorGuard() { SetLastError(saved); }
};

inline uint64_t QpcNow() noexcept {
    LARGE_INTEGER q{};
    QueryPerformanceCounter(&q);
    return static_cast<uint64_t>(q.QuadPart);
}

inline uint64_t QpcFreq() noexcept {
    LARGE_INTEGER f{};
    return (QueryPerformanceFrequency(&f) && f.QuadPart > 0) ? static_cast<uint64_t>(f.QuadPart) : 10000000ULL;
}

inline bool IsPlausiblePtr(uintptr_t addr, uintptr_t alignMask) noexcept {
    return addr >= 0x10000u && (addr >> 47) == 0u && (addr & alignMask) == 0u;
}

inline bool ReadHostBytes(uintptr_t addr, void* out, size_t n) noexcept {
    if (!IsPlausiblePtr(addr, 0u) || !out || !n) return false;
    __try {
        std::memcpy(out, reinterpret_cast<const void*>(addr), n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline bool ReadHostU64(uintptr_t addr, uint64_t& out) noexcept {
    if (!IsPlausiblePtr(addr, 7u)) return false;
    __try {
        out = *reinterpret_cast<const uint64_t*>(addr);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline bool ReadHostU32(uintptr_t addr, uint32_t& out) noexcept {
    if (!IsPlausiblePtr(addr, 3u)) return false;
    __try {
        out = *reinterpret_cast<const uint32_t*>(addr);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline bool WriteHostU64(uintptr_t addr, uint64_t val) noexcept {
    if (!IsPlausiblePtr(addr, 7u)) return false;
    __try {
        *reinterpret_cast<uint64_t*>(addr) = val;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Host function pointers & install state
uintptr_t gHostBase = 0;
bool gInstalled = false;
bool gInstallFault = false;
bool gTabletPcHooked = false;
bool gWintabHooked = false;

TabletPCOnPointerFn gOrigTabletPCOnPointer = nullptr;
TabletPCConvertFn   gConvertPenInfo        = nullptr;
GetTabletManagerFn  gGetTabletManager      = nullptr;
DispatchPenEventFn  gDispatchPenEvent      = nullptr;
WintabOnMessageFn   gOrigWintabOnMessage   = nullptr;

// Win32 API bindings (overridable in BRUSHLAB_STYLUS_TESTS)
decltype(&GetPointerType)             gGetPointerType             = &GetPointerType;
decltype(&GetPointerPenInfo)          gGetPointerPenInfo          = &GetPointerPenInfo;
decltype(&GetPointerPenInfoHistory)   gGetPointerPenInfoHistory   = &GetPointerPenInfoHistory;
decltype(&GetPointerDeviceProperties) gGetPointerDeviceProperties = &GetPointerDeviceProperties;
decltype(&GetRawPointerDeviceData)    gGetRawPointerDeviceData    = &GetRawPointerDeviceData;
HWND (*gResolveCanvasOverride)(POINT) noexcept = nullptr;

// Control & callbacks
std::atomic<bool> gEnabled{false};
std::atomic<DWORD> gOwnerThread{0};
HWND gRootWindow = nullptr;
HWND gPanelWindow = nullptr;
uint64_t gDrainIntervalTicks = 60000ULL; // ~6ms default, updated on enable
std::atomic<uint64_t> gWintabSuppressTicks{2500000ULL};  // 250ms, updated on enable
std::atomic<uint64_t> gTabletPcSuppressTicks{1500000ULL}; // 150ms, updated on enable
std::atomic<bool> gWintabInContact{false};
std::atomic<bool> gTabletPcInContact{false};
std::atomic<uint64_t> gLastWintabActivityQpc{0};
std::atomic<uint64_t> gLastTabletPcActivityQpc{0};

std::atomic<ActiveToolBrushQueryFn> gActiveToolBrushCb{nullptr};
std::atomic<StrokeFlushFn>          gStrokeFlushCb{nullptr};
std::atomic<CatchupBurstPaceFn>     gBurstPaceCb{nullptr};
std::atomic<GuidePushFn>            gGuidePushCb{nullptr};
std::atomic<GuideProgressFn>        gGuideProgressCb{nullptr};
std::atomic<GuideAbortFn>           gGuideAbortCb{nullptr};

// Telemetry counters (owner thread writes, relaxed atomic reads)
struct Counters {
    std::atomic<uint64_t> tabletPcHistoryBursts{0};
    std::atomic<uint64_t> tabletPcReplayedPoints{0};
    std::atomic<uint64_t> tabletPcHighResPressures{0};
    std::atomic<uint64_t> tabletPcCoalescedPoints{0};
    std::atomic<uint64_t> tabletPcNonBrushSkips{0};
    std::atomic<uint64_t> wintabDrainedPackets{0};
    std::atomic<uint64_t> wintabMidStrokeDrains{0};
    std::atomic<uint64_t> wintabReplayedPackets{0};
    std::atomic<uint64_t> wintabCoalescedPoints{0};
    std::atomic<uint64_t> wintabNonBrushSkips{0};
    std::atomic<uint64_t> wintabRingOverflows{0};
    std::atomic<uint64_t> strokeEndFlushes{0};
} gStats;

// Phase 9C: Owner-thread 1-Euro XY stabilizer + pressure smoothing + lift-off catch-up.
BrushLabInputDsp::StrokeDspFilter gTabletPcDsp{};
BrushLabInputDsp::StrokeDspFilter gWintabDsp{};
bool gInputDspExplicit = false;
bool gHasCustomDspCfg = false;
std::atomic<bool> gSpikeGuardEnabled{false};
std::atomic<bool> gSpikeGuardExplicit{false};

// Phase 20B: Opt-in speed & diameter adaptive auto-spacing coalescer (default OFF).
BrushLabInputDsp::AutoSpacingFilter gTabletPcAutoSpacing{};
BrushLabInputDsp::AutoSpacingFilter gWintabAutoSpacing{};
std::atomic<bool> gAutoSpacingEnabled{false};
std::atomic<bool> gAutoSpacingExplicit{false};
std::atomic<uint64_t> gAutoSpacingCoalesced{0};

inline double CurrentAutoSpacingDiameterPx() noexcept {
    const auto snap = BrushLabOutlineBus::ReadOutline();
    if (snap.visible && (snap.radiusX > 0.0f || snap.radiusY > 0.0f)) {
        const double d = 2.0 * double((snap.radiusX > snap.radiusY) ? snap.radiusX : snap.radiusY);
        return (d >= 16.0) ? d : 64.0;
    }
    return 64.0;
}

void ApplySpikeGuardFallbackIfAllowed(bool on) noexcept {
    gSpikeGuardEnabled.store(on, std::memory_order_release);
    if (gHasCustomDspCfg || gInputDspExplicit) return;
    if (on) {
        BrushLabInputDsp::Config spikeOnly{};
        spikeOnly.enabled = true;
        spikeOnly.minCutoffHz = 30.0; // Effectively zero XY lag
        spikeOnly.beta = 0.0;
        spikeOnly.pressureSmoothMs = 0.0;
        spikeOnly.spikeGuardSamples = 3u;
        spikeOnly.maxInitialJump = 0.35;
        spikeOnly.catchupEnabled = false;
        gTabletPcDsp.SetConfig(spikeOnly);
        gWintabDsp.SetConfig(spikeOnly);
    } else {
        BrushLabInputDsp::Config off{};
        gTabletPcDsp.SetConfig(off);
        gWintabDsp.SetConfig(off);
    }
}

void TryLoadInputDspConfigFile() noexcept {
    wchar_t dir[MAX_PATH]{};
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", dir, MAX_PATH);
    if (!n || n >= MAX_PATH - 48) return;

    // Phase 20B: Check ENABLE_AUTO_SPACING sentinel unless explicitly configured via UI/API.
    if (!gAutoSpacingExplicit.load(std::memory_order_acquire)) {
        wchar_t asPath[MAX_PATH + 64]{};
        if (swprintf_s(asPath, L"%s\\CSPPlus\\ENABLE_AUTO_SPACING", dir) > 0 &&
            GetFileAttributesW(asPath) != INVALID_FILE_ATTRIBUTES) {
            BrushLabInputDsp::AutoSpacingConfig asc{};
            asc.enabled = true;
            gTabletPcAutoSpacing.SetConfig(asc);
            gWintabAutoSpacing.SetConfig(asc);
            gAutoSpacingEnabled.store(true, std::memory_order_release);
        }
    }

    if (gInputDspExplicit) return;
    wchar_t path[MAX_PATH + 64]{};
    if (swprintf_s(path, L"%s\\CSPPlus\\brushlab_dsp.cfg", dir) <= 0) return;
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"rb") != 0 || !f) {
        gHasCustomDspCfg = false;
        // Phase 16A: If brushlab_dsp.cfg is absent and ENABLE_PREDICTIVE_STROKE sentinel exists
        // (or UI toggled predictive cap ON), activate lightweight 3-packet initial pressure spike guard.
        if (!gSpikeGuardExplicit.load(std::memory_order_acquire)) {
            wchar_t predPath[MAX_PATH + 64]{};
            const bool sentinelOn = (swprintf_s(predPath, L"%s\\CSPPlus\\ENABLE_PREDICTIVE_STROKE", dir) > 0 &&
                                     GetFileAttributesW(predPath) != INVALID_FILE_ATTRIBUTES);
            ApplySpikeGuardFallbackIfAllowed(sentinelOn);
        } else {
            ApplySpikeGuardFallbackIfAllowed(gSpikeGuardEnabled.load(std::memory_order_acquire));
        }
        return;
    }
    char line[256]{};
    BrushLabInputDsp::Config cfg{};
    bool hasPreset = false;
    while (std::fgets(line, sizeof(line), f)) {
        int iv = 0;
        double dv = 0.0;
        if (sscanf_s(line, "strength=%d", &iv) == 1) {
            cfg = BrushLabInputDsp::Config::Preset(static_cast<uint8_t>((std::max)(0, (std::min)(100, iv))));
            hasPreset = true;
        } else if (sscanf_s(line, "min_cutoff_hz=%lf", &dv) == 1 && dv > 0.1 && dv <= 30.0) {
            cfg.minCutoffHz = dv; cfg.enabled = true;
        } else if (sscanf_s(line, "beta=%lf", &dv) == 1 && dv >= 0.0 && dv <= 1.0) {
            cfg.beta = dv;
        } else if (sscanf_s(line, "pressure_smooth_ms=%lf", &dv) == 1 && dv >= 0.0 && dv <= 50.0) {
            cfg.pressureSmoothMs = dv;
        } else if (sscanf_s(line, "catchup=%d", &iv) == 1) {
            cfg.catchupEnabled = (iv != 0);
        }
    }
    std::fclose(f);
    if (hasPreset || cfg.enabled) {
        gHasCustomDspCfg = true;
        gTabletPcDsp.SetConfig(cfg);
        gWintabDsp.SetConfig(cfg);
    }
}

inline bool IsOwnerThread() noexcept {
    const DWORD tid = gOwnerThread.load(std::memory_order_relaxed);
    return tid != 0u && tid == GetCurrentThreadId();
}

inline bool IsActiveToolBrush() noexcept {
    const auto fn = gActiveToolBrushCb.load(std::memory_order_acquire);
    return !fn || fn();
}

inline void FlushVramNow() noexcept {
    if (const auto fn = gStrokeFlushCb.load(std::memory_order_acquire)) {
        fn();
        gStats.strokeEndFlushes.fetch_add(1, std::memory_order_relaxed);
    }
}

struct BurstPaceScope {
    CatchupBurstPaceFn fn = nullptr;
    HWND canvas = nullptr;
    bool active = false;
    BurstPaceScope(HWND target, bool shouldPace) noexcept {
        if (!shouldPace || !target) return;
        fn = gBurstPaceCb.load(std::memory_order_acquire);
        if (!fn) return;
        canvas = target;
        fn(canvas, 0u);
        active = true;
    }
    void Tick() noexcept {
        if (active && fn) fn(canvas, 1u);
    }
    ~BurstPaceScope() {
        if (active && fn) fn(canvas, 2u);
    }
};

HWND ResolveCanvasWindow(HWND hintHwnd, POINT screenPt) noexcept {
    if (gResolveCanvasOverride) return gResolveCanvasOverride(screenPt);
    auto isCanvas = [](HWND w, bool allowUdmRoot) noexcept -> bool {
        if (!w || w == gPanelWindow || (gPanelWindow && IsChild(gPanelWindow, w))) return false;
        DWORD pid = 0;
        const DWORD ownerTid = gOwnerThread.load(std::memory_order_relaxed);
        if (GetWindowThreadProcessId(w, &pid) != ownerTid || pid != GetCurrentProcessId()) return false;
        if (gRootWindow && BrushLabInput::RootOwner(w) != gRootWindow) return false;
        wchar_t cls[128]{};
        if (!GetClassNameW(w, cls, 128)) return false;
        if (std::wcscmp(cls, kCanvasClassName) == 0) return true;
        if (allowUdmRoot && BrushLabInput::IsCanvasWindowMatch(w, gRootWindow, cls)) {
            return BrushLabInput::IsUdmRootCanvasActiveCursor();
        }
        return false;
    };
    if (isCanvas(hintHwnd, false)) return hintHwnd;
    HWND hit = WindowFromPoint(screenPt);
    if (hit == gRootWindow && gRootWindow) {
        hit = BrushLabInput::CanvasDescendant(gRootWindow, screenPt, gOwnerThread.load(std::memory_order_relaxed));
    }
    return isCanvas(hit, true) ? hit : nullptr;
}

// Conservative collinear + iso-pressure micro-point coalescer for heavy (>=16) pen catchup bursts.
// Never drops curves, sharp corners, pressure inflections, button changes, or endpoints.
inline bool ShouldCoalesceMicroPenMove(double prevX, double prevY, double prevPressure,
                                       uint32_t prevTool, uint32_t prevButtons,
                                       double curX, double curY, double curPressure,
                                       uint32_t curTool, uint32_t curButtons,
                                       double nextX, double nextY) noexcept {
    if (curTool != prevTool || curButtons != prevButtons) return false;
    if (std::fabs(curPressure - prevPressure) > 0.008) return false;
    const double dx = curX - prevX;
    const double dy = curY - prevY;
    const double distSq = dx * dx + dy * dy;
    if (distSq <= 1e-6) return true; // exact subpixel duplicate with identical pressure
    if (distSq > 1.0) return false;  // > 1.0px: always keep
    const double cx = nextX - prevX;
    const double cy = nextY - prevY;
    const double chordSq = cx * cx + cy * cy;
    if (chordSq <= 1e-6) return false;
    const double dot = dx * cx + dy * cy;
    if (dot < 0.0 || dot > chordSq) return false; // reversal / apex: always keep
    const double cross = std::fabs(dx * cy - dy * cx);
    // Perpendicular deviation <= 0.35px => cross^2 <= 0.1225 * chordSq
    return (cross * cross) <= (0.1225 * chordSq);
}

// ============================================================================
// Part 1: TabletPC Real-Path + High-Res Pressure Catchup (WM_POINTER*)
// ============================================================================

struct DevicePressureCacheEntry {
    HANDLE device = nullptr;
    bool probed = false;
    bool hasHighRes = false;
    POINTER_DEVICE_PROPERTY prop{};
};

constexpr size_t kDeviceCacheSlots = 8u;
DevicePressureCacheEntry gDeviceCache[kDeviceCacheSlots]{};
size_t gDeviceCacheCursor = 0;

bool LookupHighResPressureProperty(HANDLE device, POINTER_DEVICE_PROPERTY& outProp) noexcept {
    if (!device || !gGetPointerDeviceProperties) return false;
    for (size_t i = 0; i < kDeviceCacheSlots; ++i) {
        if (gDeviceCache[i].probed && gDeviceCache[i].device == device) {
            if (gDeviceCache[i].hasHighRes) outProp = gDeviceCache[i].prop;
            return gDeviceCache[i].hasHighRes;
        }
    }
    DevicePressureCacheEntry entry{};
    entry.device = device;
    entry.probed = true;
    UINT32 propCount = 0;
    if (gGetPointerDeviceProperties(device, &propCount, nullptr) && propCount > 0 && propCount <= 256u) {
        std::vector<POINTER_DEVICE_PROPERTY> props(propCount);
        if (gGetPointerDeviceProperties(device, &propCount, props.data())) {
            for (UINT32 i = 0; i < propCount; ++i) {
                if (props[i].usagePageId == kHidUsagePageDigitizer &&
                    props[i].usageId == kHidUsageTipPressure) {
                    // Match CSP 5.1.5 0x1ea68d0..0x1ea68e5: logicalMin == 0 && logicalMax > 1024
                    if (props[i].logicalMax > 1024 && props[i].logicalMax > props[i].logicalMin) {
                        entry.hasHighRes = true;
                        entry.prop = props[i];
                        outProp = props[i];
                    }
                    break;
                }
            }
        }
    }
    gDeviceCache[gDeviceCacheCursor] = entry;
    gDeviceCacheCursor = (gDeviceCacheCursor + 1u) % kDeviceCacheSlots;
    return entry.hasHighRes;
}

struct TabletPCState {
    uint32_t activePointerId = 0;
    uint32_t lastFrameId = 0;
    bool hasLastFrame = false;
    bool hasLastPoint = false;
    double lastSubX = 0.0;
    double lastSubY = 0.0;
    double lastPressure = 0.0;
    uint32_t lastToolType = 0;
    uint32_t lastButtons = 0;
} gTabletPc;

thread_local unsigned gTabletPcReentry = 0;

inline bool TabletManagerIsInContact(void* mgr) noexcept {
    if (!mgr) return false;
    uint32_t downFlag = 0;
    return ReadHostU32(reinterpret_cast<uintptr_t>(mgr) + 4u, downFlag) && downFlag != 0u;
}

inline uint32_t QueryCspTabletPcModifiers() noexcept {
    // Matches CSP 5.1.5 0x1ea5f6b..0x1ea5fa3: Ctrl -> 0x4, Alt -> 0x8
    uint32_t mods = 0;
    if ((GetKeyState(VK_CONTROL) & 0x8000) != 0) mods |= 4u;
    if ((GetKeyState(VK_MENU) & 0x8000) != 0) mods |= 8u;
    return mods;
}

void ReplayTabletPcHistory(HWND hwnd, uint32_t pointerId,
                           const POINTER_PEN_INFO* hist, UINT32 count) noexcept {
    if (!hist || count <= 1u || !gConvertPenInfo || !gGetTabletManager || !gDispatchPenEvent) return;
    void* mgr = gGetTabletManager();
    if (!TabletManagerIsInContact(mgr)) return;

    const bool hasPriorFrame = (gTabletPc.activePointerId == pointerId && gTabletPc.hasLastFrame);
    const uint32_t priorLastFrameId = gTabletPc.lastFrameId;

    // Count genuinely new in-contact historical samples in [count-1 .. 1]
    UINT32 replayable = 0;
    for (UINT32 idx = count - 1u; idx >= 1u; --idx) {
        const auto& e = hist[idx];
        if (e.pointerInfo.pointerType != PT_PEN || e.pointerInfo.pointerId != pointerId) continue;
        if ((e.pointerInfo.pointerFlags & POINTER_FLAG_INCONTACT) == 0u) continue;
        if (hasPriorFrame && e.pointerInfo.frameId <= priorLastFrameId) continue;
        ++replayable;
    }
    if (replayable == 0u) return;

    // Fetch matching high-res raw pressures (>1024 levels) for the entire history batch in one syscall
    POINTER_DEVICE_PROPERTY pressureProp{};
    bool hasHighRes = LookupHighResPressureProperty(hist[0].pointerInfo.sourceDevice, pressureProp);
    std::vector<LONG> rawPressures;
    if (hasHighRes && gGetRawPointerDeviceData) {
        rawPressures.resize(count, 0);
        if (!gGetRawPointerDeviceData(pointerId, count, 1u, &pressureProp, rawPressures.data())) {
            hasHighRes = false;
        }
    } else {
        hasHighRes = false;
    }

    const HWND paceCanvas = ResolveCanvasWindow(hwnd, hist[count - 1u].pointerInfo.ptPixelLocation);
    BurstPaceScope burstPace(paceCanvas, replayable >= 2u);

    const uint32_t mods = QueryCspTabletPcModifiers();
    const double rawSpan = hasHighRes ? double(pressureProp.logicalMax - pressureProp.logicalMin) : 0.0;
    const bool allowCoalesce = (replayable >= 16u);
    gStats.tabletPcHistoryBursts.fetch_add(1, std::memory_order_relaxed);

    for (UINT32 idx = count - 1u; idx >= 1u; --idx) {
        const auto& e = hist[idx];
        if (e.pointerInfo.pointerType != PT_PEN || e.pointerInfo.pointerId != pointerId) continue;
        if ((e.pointerInfo.pointerFlags & POINTER_FLAG_INCONTACT) == 0u) continue;
        if (hasPriorFrame && e.pointerInfo.frameId <= priorLastFrameId) continue;

        CspTabletPacket pkt{};
        gConvertPenInfo(&pkt, WM_POINTERUPDATE, &e, mods);

        if (hasHighRes && rawSpan > 0.0) {
            double norm = double(rawPressures[idx] - pressureProp.logicalMin) / rawSpan;
            if (norm < 0.0) norm = 0.0;
            if (norm > 1.0) norm = 1.0;
            pkt.pressure = norm;
            pkt.buttons = (norm > 0.0 ? 1u : 0u) | ((e.penFlags & PEN_FLAG_BARREL) ? 2u : 0u);
            gStats.tabletPcHighResPressures.fetch_add(1, std::memory_order_relaxed);
        }

        // Only consider coalescing interior points when a heavy >=16-point burst is pending
        if (allowCoalesce && idx > 1u && gTabletPc.hasLastPoint) {
            const auto& nxt = hist[idx - 1u];
            if (nxt.pointerInfo.pointerType == PT_PEN &&
                (nxt.pointerInfo.pointerFlags & POINTER_FLAG_INCONTACT) != 0u) {
                const double nextX = double(nxt.pointerInfo.ptPixelLocation.x);
                const double nextY = double(nxt.pointerInfo.ptPixelLocation.y);
                if (ShouldCoalesceMicroPenMove(gTabletPc.lastSubX, gTabletPc.lastSubY, gTabletPc.lastPressure,
                                               gTabletPc.lastToolType, gTabletPc.lastButtons,
                                               pkt.subpixelX, pkt.subpixelY, pkt.pressure,
                                               pkt.toolType, pkt.buttons, nextX, nextY)) {
                    gTabletPc.activePointerId = pointerId;
                    gTabletPc.lastFrameId = e.pointerInfo.frameId;
                    gTabletPc.hasLastFrame = true;
                    gStats.tabletPcCoalescedPoints.fetch_add(1, std::memory_order_relaxed);
                    continue;
                }
            }
        }

        // Phase 20B: Opt-in diameter & speed adaptive auto-spacing (default OFF; never drops down/up or corners).
        if (gTabletPcAutoSpacing.Enabled() && idx > 1u && gTabletPc.hasLastPoint &&
            pkt.toolType == gTabletPc.lastToolType && pkt.buttons == gTabletPc.lastButtons &&
            std::fabs(pkt.pressure - gTabletPc.lastPressure) <= 0.05) {
            if (!gTabletPcAutoSpacing.ShouldEmitMove(pkt.subpixelX, pkt.subpixelY,
                                                     double(pkt.timestampMs) * 0.001,
                                                     CurrentAutoSpacingDiameterPx())) {
                gTabletPc.activePointerId = pointerId;
                gTabletPc.lastFrameId = e.pointerInfo.frameId;
                gTabletPc.hasLastFrame = true;
                gAutoSpacingCoalesced.fetch_add(1, std::memory_order_relaxed);
                continue;
            }
        }

        // Bail immediately if manager left contact mid-burst (e.g., modal dialog or cancel)
        if (!TabletManagerIsInContact(mgr)) break;

        if (gTabletPcDsp.GetConfig().enabled) {
            const double tSec = double(pkt.timestampMs) * 0.001;
            const auto flt = gTabletPcDsp.IsStrokeActive()
                ? gTabletPcDsp.OnStrokeMove(pkt.subpixelX, pkt.subpixelY, pkt.pressure, tSec)
                : gTabletPcDsp.OnStrokeDown(pkt.subpixelX, pkt.subpixelY, pkt.pressure, tSec);
            pkt.subpixelX = flt.x;
            pkt.subpixelY = flt.y;
            pkt.screenX = static_cast<int32_t>(std::llround(flt.x));
            pkt.screenY = static_cast<int32_t>(std::llround(flt.y));
            pkt.pressure = flt.pressure;
        }

        gDispatchPenEvent(mgr, &pkt);
        burstPace.Tick();

        gTabletPc.activePointerId = pointerId;
        gTabletPc.lastFrameId = e.pointerInfo.frameId;
        gTabletPc.hasLastFrame = true;
        gTabletPc.hasLastPoint = true;
        gTabletPc.lastSubX = pkt.subpixelX;
        gTabletPc.lastSubY = pkt.subpixelY;
        gTabletPc.lastPressure = pkt.pressure;
        gTabletPc.lastToolType = pkt.toolType;
        gTabletPc.lastButtons = pkt.buttons;
        gStats.tabletPcReplayedPoints.fetch_add(1, std::memory_order_relaxed);
    }
}

intptr_t HandleTabletPCOnPointer(void* self, HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (!gOrigTabletPCOnPointer) return 0;
    if (!gEnabled.load(std::memory_order_relaxed) || !IsOwnerThread() || gTabletPcReentry > 0u) {
        return gOrigTabletPCOnPointer(self, hwnd, msg, wParam, lParam);
    }
    if (msg == WM_POINTERCAPTURECHANGED) {
        gTabletPc = {};
        gTabletPcDsp.ResetStroke();
        gTabletPcAutoSpacing.OnStrokeUp();
        gTabletPcInContact.store(false, std::memory_order_release);
        return gOrigTabletPCOnPointer(self, hwnd, msg, wParam, lParam);
    }
    if (msg != WM_POINTERDOWN && msg != WM_POINTERUPDATE && msg != WM_POINTERUP) {
        return gOrigTabletPCOnPointer(self, hwnd, msg, wParam, lParam);
    }

    const uint32_t pointerId = GET_POINTERID_WPARAM(wParam);
    POINTER_INPUT_TYPE ptrType = PT_POINTER;
    if (!gGetPointerType || !gGetPointerType(pointerId, &ptrType) || ptrType != PT_PEN) {
        return gOrigTabletPCOnPointer(self, hwnd, msg, wParam, lParam);
    }

    gLastTabletPcActivityQpc.store(QpcNow(), std::memory_order_release);

    struct ReentryScope {
        ReentryScope() noexcept { ++gTabletPcReentry; }
        ~ReentryScope() { --gTabletPcReentry; }
    } reentry;

    if (msg == WM_POINTERDOWN) {
        gTabletPcInContact.store(true, std::memory_order_release);
        POINTER_PEN_INFO downInfo{};
        const bool gotDown = gGetPointerPenInfo && gGetPointerPenInfo(pointerId, &downInfo) != FALSE;
        const intptr_t res = gOrigTabletPCOnPointer(self, hwnd, msg, wParam, lParam);
        gTabletPc = {};
        if (gotDown && downInfo.pointerInfo.pointerType == PT_PEN) {
            gTabletPc.activePointerId = pointerId;
            gTabletPc.lastFrameId = downInfo.pointerInfo.frameId;
            gTabletPc.hasLastFrame = true;
            gTabletPc.hasLastPoint = true;
            gTabletPc.lastSubX = double(downInfo.pointerInfo.ptPixelLocation.x);
            gTabletPc.lastSubY = double(downInfo.pointerInfo.ptPixelLocation.y);
            gTabletPc.lastPressure = double(downInfo.pressure) / 1024.0;
            gTabletPc.lastToolType = ((downInfo.penFlags & (PEN_FLAG_ERASER | PEN_FLAG_INVERTED)) != 0u) ? 3u : 2u;
            gTabletPc.lastButtons = (downInfo.pressure > 0u ? 1u : 0u) | ((downInfo.penFlags & PEN_FLAG_BARREL) ? 2u : 0u);
            gTabletPcAutoSpacing.OnStrokeDown(gTabletPc.lastSubX, gTabletPc.lastSubY,
                                              double(downInfo.pointerInfo.dwTime) * 0.001);
        }
        return res;
    }

    // WM_POINTERUPDATE or WM_POINTERUP
    const bool toolIsBrush = IsActiveToolBrush();
    if (!toolIsBrush) {
        gStats.tabletPcNonBrushSkips.fetch_add(1, std::memory_order_relaxed);
        const intptr_t res = gOrigTabletPCOnPointer(self, hwnd, msg, wParam, lParam);
        if (msg == WM_POINTERUP) {
            gTabletPc = {};
            gTabletPcInContact.store(false, std::memory_order_release);
        }
        return res;
    }

    POINTER_PEN_INFO stackBuf[kMaxHistoryStack]{};
    std::vector<POINTER_PEN_INFO> heapBuf;
    const POINTER_PEN_INFO* histPtr = nullptr;
    UINT32 count = kMaxHistoryStack;

    if (gGetPointerPenInfoHistory) {
        if (gGetPointerPenInfoHistory(pointerId, &count, stackBuf) && count > 0u) {
            if (count > kMaxHistoryStack) count = kMaxHistoryStack;
            histPtr = stackBuf;
        } else if (GetLastError() == ERROR_INSUFFICIENT_BUFFER && count > kMaxHistoryStack) {
            const UINT32 want = count > kMaxHistoryCap ? kMaxHistoryCap : count;
            try {
                heapBuf.resize(want);
                UINT32 got = want;
                if (gGetPointerPenInfoHistory(pointerId, &got, heapBuf.data()) && got > 0u) {
                    count = got > want ? want : got;
                    histPtr = heapBuf.data();
                }
            } catch (...) {
                histPtr = nullptr;
                count = 0;
            }
        }
    }

    if (histPtr && count > 1u) {
        ReplayTabletPcHistory(hwnd, pointerId, histPtr, count);
    }

    if (msg == WM_POINTERUP && gTabletPcDsp.GetConfig().enabled && gTabletPcDsp.IsStrokeActive() &&
        histPtr && count >= 1u && gConvertPenInfo && gGetTabletManager && gDispatchPenEvent) {
        if (void* mgr = gGetTabletManager(); mgr && TabletManagerIsInContact(mgr)) {
            CspTabletPacket upBase{};
            gConvertPenInfo(&upBase, WM_POINTERUPDATE, &histPtr[0], 0u);
            const auto catchup = gTabletPcDsp.OnStrokeUp(upBase.subpixelX, upBase.subpixelY, 0.0,
                                                         double(upBase.timestampMs) * 0.001);
            for (uint32_t ci = 0; ci < catchup.count; ++ci) {
                CspTabletPacket cp = upBase;
                cp.subpixelX = catchup.points[ci].x;
                cp.subpixelY = catchup.points[ci].y;
                cp.screenX = static_cast<int32_t>(std::llround(cp.subpixelX));
                cp.screenY = static_cast<int32_t>(std::llround(cp.subpixelY));
                cp.pressure = catchup.points[ci].pressure;
                cp.buttons = (cp.pressure > 0.0) ? 1u : 0u;
                gDispatchPenEvent(mgr, &cp);
            }
        } else {
            gTabletPcDsp.ResetStroke();
        }
    }

    const intptr_t res = gOrigTabletPCOnPointer(self, hwnd, msg, wParam, lParam);

    if (msg == WM_POINTERUP) {
        gTabletPc = {};
        gTabletPcDsp.ResetStroke();
        gTabletPcAutoSpacing.OnStrokeUp();
        gTabletPcInContact.store(false, std::memory_order_release);
        FlushVramNow();
    } else if (histPtr && count >= 1u) {
        gTabletPc.activePointerId = pointerId;
        gTabletPc.lastFrameId = histPtr[0].pointerInfo.frameId;
        gTabletPc.hasLastFrame = true;
        gTabletPcInContact.store((histPtr[0].pointerInfo.pointerFlags & POINTER_FLAG_INCONTACT) != 0u,
                                 std::memory_order_release);
    }
    return res;
}

// ============================================================================
// Part 2: Wintab Anti-Overflow Drainer, Replay Catchup & Live Guide (WT_PACKET)
// ============================================================================

struct WintabDeviceDesc {
    bool valid = false;
    uint32_t pressureMax = 0;
    uint32_t pressureMin = 0;
    int32_t inMinX = 0, inMinY = 0, inMaxX = 0, inMaxY = 0;
    int32_t outMinX = 0, outMinY = 0, outMaxX = 0, outMaxY = 0;
};

struct WintabBufferedItem {
    void* hCtx = nullptr;
    WintabPacket36 pkt{};
    uint64_t qpc = 0;
    LONG screenX = 0;
    LONG screenY = 0;
    double pressure01 = 0.0;
    uint16_t guidePressure = 0;
    uint8_t guideFlags = 0;
    bool hasGuidePoint = false;
    bool guideIsUp = false;
    HWND guideCanvas = nullptr;
    uint64_t guideDownQpc = 0;
};

struct WintabState {
    void* activeObj = nullptr;
    void* activeHctx = nullptr;
    std::unique_ptr<WintabBufferedItem[]> ring;
    size_t head = 0;
    size_t tail = 0;
    size_t count = 0;
    uint64_t lastQpc = 0;
    uint64_t lastDrainQpc = 0;
    uint32_t syntheticSerial = 1;
    // Live guide tracking (during drain)
    bool guideStrokeActive = false;
    HWND guideCanvas = nullptr;
    uint64_t guideDownQpc = 0;
    // Replay state tracking (during dispatch to CSP)
    bool replayInContact = false;
    bool hasLastReplay = false;
    double lastReplayX = 0.0;
    double lastReplayY = 0.0;
    double lastReplayPressure = 0.0;
    uint32_t lastReplayCursor = 0;
    uint32_t lastReplayButtons = 0;

    bool EnsureRing() noexcept {
        if (ring) return true;
        try {
            ring = std::make_unique<WintabBufferedItem[]>(kWintabRingCapacity);
            return true;
        } catch (...) {
            return false;
        }
    }
    void ClearRing() noexcept {
        head = tail = count = 0;
    }
    void Push(const WintabBufferedItem& item) noexcept {
        if (!EnsureRing()) return;
        if (count == kWintabRingCapacity) {
            head = (head + 1u) % kWintabRingCapacity;
            --count;
            gStats.wintabRingOverflows.fetch_add(1, std::memory_order_relaxed);
        }
        ring[tail] = item;
        tail = (tail + 1u) % kWintabRingCapacity;
        ++count;
    }
    bool Pop(WintabBufferedItem& out) noexcept {
        if (count == 0u || !ring) return false;
        out = ring[head];
        head = (head + 1u) % kWintabRingCapacity;
        --count;
        return true;
    }
    bool Peek(size_t offset, WintabBufferedItem& out) const noexcept {
        if (offset >= count || !ring) return false;
        out = ring[(head + offset) % kWintabRingCapacity];
        return true;
    }
} gWintab;

thread_local bool gInWintabCall = false;
thread_local const WintabPacket36* gReplayInjectPacket = nullptr;
thread_local void* gReplayInjectHctx = nullptr;

BOOL WINAPI ReplayWTPacketShim(void* hCtx, UINT /*wSerial*/, void* lpPkt) {
    if (!lpPkt || !gReplayInjectPacket || hCtx != gReplayInjectHctx) return FALSE;
    std::memcpy(lpPkt, gReplayInjectPacket, sizeof(WintabPacket36));
    return TRUE;
}

WintabDeviceDesc ReadWintabDeviceDesc(void* wintabObj, void* hCtx) noexcept {
    WintabDeviceDesc out{};
    if (!wintabObj || !hCtx) return out;
    const uintptr_t base = reinterpret_cast<uintptr_t>(wintabObj);
    uint64_t vecBegin = 0, vecEnd = 0;
    if (!ReadHostU64(base + 0x10u, vecBegin) || !ReadHostU64(base + 0x18u, vecEnd)) return out;
    if (vecEnd <= vecBegin || (vecEnd - vecBegin) > (0x120u * 64u)) return out;
    const size_t n = static_cast<size_t>((vecEnd - vecBegin) / 0x120u);
    for (size_t i = 0; i < n; ++i) {
        const uintptr_t entry = static_cast<uintptr_t>(vecBegin) + i * 0x120u;
        uint64_t entryHctx = 0;
        if (!ReadHostU64(entry, entryHctx)) break;
        if (entryHctx == reinterpret_cast<uint64_t>(hCtx)) {
            uint32_t pVals[2]{};
            int32_t rects[8]{};
            if (ReadHostBytes(entry + 0xe0u, pVals, sizeof(pVals)) &&
                ReadHostBytes(entry + 0x100u, rects, sizeof(rects))) {
                out.pressureMax = pVals[0];
                out.pressureMin = pVals[1];
                out.inMinX = rects[0];  out.inMinY = rects[1];
                out.inMaxX = rects[2];  out.inMaxY = rects[3];
                out.outMinX = rects[4]; out.outMinY = rects[5];
                out.outMaxX = rects[6]; out.outMaxY = rects[7];
                out.valid = true;
            }
            break;
        }
    }
    return out;
}

void MapWintabPacket(const WintabPacket36& pkt, const WintabDeviceDesc& desc,
                     LONG& outX, LONG& outY, double& outPressure01) noexcept {
    if (desc.valid && desc.inMaxX != desc.inMinX && desc.inMaxY != desc.inMinY) {
        const double sx = double(desc.outMinX) +
            double(pkt.pkX - desc.inMinX) * double(desc.outMaxX - desc.outMinX) / double(desc.inMaxX - desc.inMinX);
        const double sy = double(desc.outMinY) +
            double(pkt.pkY - desc.inMinY) * double(desc.outMaxY - desc.outMinY) / double(desc.inMaxY - desc.inMinY);
        outX = static_cast<LONG>(std::llround(sx));
        outY = static_cast<LONG>(std::llround(sy));
    } else {
        POINT cur{};
        if (GetCursorPos(&cur)) {
            outX = cur.x;
            outY = cur.y;
        } else {
            outX = pkt.pkX;
            outY = pkt.pkY;
        }
    }
    if (desc.valid && desc.pressureMax > desc.pressureMin) {
        double p = double(pkt.pkNormalPressure) / double(desc.pressureMax - desc.pressureMin);
        if (p < 0.0) p = 0.0;
        if (p > 1.0) p = 1.0;
        outPressure01 = p;
    } else {
        outPressure01 = (pkt.pkNormalPressure > 0u) ? 1.0 : 0.0;
    }
}

int SafeCallWTPacketsGet(WTPacketsGetFn fn, void* hCtx, int maxPkts, WintabPacket36* out) noexcept {
    if (!fn || !hCtx || maxPkts <= 0 || !out) return 0;
    __try {
        return fn(hCtx, maxPkts, out);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

size_t DrainWintabHardwareQueue(void* wintabObj, void* hCtx) noexcept {
    if (!wintabObj || !hCtx || gInWintabCall) return 0;
    uint64_t pfnRaw = 0;
    if (!ReadHostU64(reinterpret_cast<uintptr_t>(wintabObj) + 0x48u, pfnRaw) || !pfnRaw) return 0;
    const auto pfnWTPacketsGet = reinterpret_cast<WTPacketsGetFn>(static_cast<uintptr_t>(pfnRaw));

    const WintabDeviceDesc desc = ReadWintabDeviceDesc(wintabObj, hCtx);
    const auto guidePush = gGuidePushCb.load(std::memory_order_acquire);
    const auto guideAbort = gGuideAbortCb.load(std::memory_order_acquire);
    const bool toolIsBrush = IsActiveToolBrush();

    if (!toolIsBrush && gWintab.guideStrokeActive) {
        gWintab.guideStrokeActive = false;
        gWintab.guideCanvas = nullptr;
        gWintab.guideDownQpc = 0;
        if (guideAbort) guideAbort(0);
    }

    size_t totalDrained = 0;
    WintabPacket36 tmp[64]{};

    struct WintabCallScope {
        WintabCallScope() noexcept { gInWintabCall = true; }
        ~WintabCallScope() { gInWintabCall = false; }
    } callGuard;

    for (unsigned batch = 0; batch < 16u; ++batch) {
        int got = SafeCallWTPacketsGet(pfnWTPacketsGet, hCtx, 64, tmp);
        if (got <= 0) break;
        if (got > 64) got = 64;

        for (int i = 0; i < got; ++i) {
            WintabBufferedItem item{};
            item.hCtx = hCtx;
            item.pkt = tmp[i];
            uint64_t qpc = QpcNow();
            if (qpc <= gWintab.lastQpc) qpc = gWintab.lastQpc + 1u;
            gWintab.lastQpc = qpc;
            item.qpc = qpc;

            MapWintabPacket(tmp[i], desc, item.screenX, item.screenY, item.pressure01);
            uint32_t p1024 = static_cast<uint32_t>(std::llround(item.pressure01 * 1024.0));
            if (p1024 > 1024u) p1024 = 1024u;
            if (p1024 == 0u && tmp[i].pkNormalPressure > 0u) p1024 = 1u;
            item.guidePressure = static_cast<uint16_t>(p1024);
            const bool isEraser = (tmp[i].pkCursor % 3u) == 2u;
            item.guideFlags = static_cast<uint8_t>(BrushLabGuide::kGuideFlagPen |
                                                   (isEraser ? BrushLabGuide::kGuideFlagEraser : 0u));

            if (guidePush && toolIsBrush) {
                if (tmp[i].pkNormalPressure > 0u) {
                    if (!gWintab.guideStrokeActive) {
                        HWND canvas = ResolveCanvasWindow(nullptr, {item.screenX, item.screenY});
                        if (canvas) {
                            gWintab.guideStrokeActive = true;
                            gWintab.guideCanvas = canvas;
                            gWintab.guideDownQpc = qpc;
                            item.hasGuidePoint = true;
                            item.guideIsUp = false;
                            item.guideCanvas = canvas;
                            item.guideDownQpc = qpc;
                            guidePush(canvas, item.screenX, item.screenY, WM_LBUTTONDOWN,
                                      item.guidePressure, item.guideFlags, qpc);
                        }
                    } else if (gWintab.guideCanvas) {
                        item.hasGuidePoint = true;
                        item.guideIsUp = false;
                        item.guideCanvas = gWintab.guideCanvas;
                        item.guideDownQpc = gWintab.guideDownQpc;
                        guidePush(gWintab.guideCanvas, item.screenX, item.screenY, WM_MOUSEMOVE,
                                  item.guidePressure, item.guideFlags, qpc);
                    }
                } else if (gWintab.guideStrokeActive && gWintab.guideCanvas) {
                    item.hasGuidePoint = true;
                    item.guideIsUp = true;
                    item.guideCanvas = gWintab.guideCanvas;
                    item.guideDownQpc = gWintab.guideDownQpc;
                    guidePush(gWintab.guideCanvas, item.screenX, item.screenY, WM_LBUTTONUP,
                              0u, item.guideFlags, qpc);
                    gWintab.guideStrokeActive = false;
                }
            }

            gWintab.Push(item);
            ++totalDrained;
        }
        if (got < 64) break;
    }

    gWintabInContact.store(gWintab.guideStrokeActive || gWintab.replayInContact, std::memory_order_release);
    if (totalDrained > 0u) {
        gLastWintabActivityQpc.store(QpcNow(), std::memory_order_release);
        gStats.wintabDrainedPackets.fetch_add(totalDrained, std::memory_order_relaxed);
    }
    return totalDrained;
}

void ReplayOneWintabPacket(void* wintabObj, const WintabBufferedItem& item) noexcept {
    if (!wintabObj || !gOrigWintabOnMessage) return;
    const uintptr_t slotAddr = reinterpret_cast<uintptr_t>(wintabObj) + 0x40u;
    uint64_t origPfn = 0;
    if (!ReadHostU64(slotAddr, origPfn) || !origPfn) return;
    const uint64_t shimPfn = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&ReplayWTPacketShim));
    if (!WriteHostU64(slotAddr, shimPfn)) return;

    gReplayInjectPacket = &item.pkt;
    gReplayInjectHctx = item.hCtx;
    const UINT serial = ++gWintab.syntheticSerial;

    __try {
        gOrigWintabOnMessage(wintabObj, kMsgWtPacket, static_cast<WPARAM>(serial),
                             reinterpret_cast<LPARAM>(item.hCtx));
    } __finally {
        gReplayInjectPacket = nullptr;
        gReplayInjectHctx = nullptr;
        WriteHostU64(slotAddr, origPfn);
    }
}

intptr_t HandleWintabOnMessage(void* self, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (!gOrigWintabOnMessage) return 0;
    if (!gEnabled.load(std::memory_order_relaxed) || !IsOwnerThread() || gInWintabCall) {
        return gOrigWintabOnMessage(self, msg, wParam, lParam);
    }

    if (msg == kMsgWtCtxClose || msg == kMsgWtProximity || msg == kMsgWtCsrChange) {
        const bool leaving = (msg == kMsgWtCtxClose) || (msg == kMsgWtProximity && LOWORD(lParam) == 0u);
        if (leaving) {
            gWintab.ClearRing();
            gWintabDsp.ResetStroke();
            gWintabAutoSpacing.OnStrokeUp();
            if (gWintab.guideStrokeActive) {
                gWintab.guideStrokeActive = false;
                gWintab.guideCanvas = nullptr;
                gWintab.guideDownQpc = 0;
                if (const auto abortFn = gGuideAbortCb.load(std::memory_order_acquire)) abortFn(0);
            }
            if (gWintab.replayInContact) {
                gWintab.replayInContact = false;
                FlushVramNow();
            }
            gWintabInContact.store(false, std::memory_order_release);
            gLastWintabActivityQpc.store(0, std::memory_order_release);
            gWintab.hasLastReplay = false;
            if (msg == kMsgWtCtxClose && reinterpret_cast<void*>(wParam) == gWintab.activeHctx) {
                gWintab.activeHctx = nullptr;
            }
        } else {
            gLastWintabActivityQpc.store(QpcNow(), std::memory_order_release);
        }
        return gOrigWintabOnMessage(self, msg, wParam, lParam);
    }

    if (msg != kMsgWtPacket) {
        return gOrigWintabOnMessage(self, msg, wParam, lParam);
    }

    // Record Wintab activity BEFORE draining so even drivers falling back to native WTPacket
    // suppress synthesized WH_MOUSE_LL mouse packets from double-feeding LiveCanvasGuide.
    gLastWintabActivityQpc.store(QpcNow(), std::memory_order_release);

    void* const hCtx = reinterpret_cast<void*>(lParam);
    gWintab.activeObj = self;
    gWintab.activeHctx = hCtx;

    DrainWintabHardwareQueue(self, hCtx);

    if (gWintab.count == 0u) {
        // Either already drained during an earlier WT_PACKET/poll or driver doesn't fill WTPacketsGet:
        // safely fall back to CSP's native WTPacket(hCtx, serial, &pkt).
        return gOrigWintabOnMessage(self, msg, wParam, lParam);
    }

    const bool toolIsBrush = IsActiveToolBrush();
    if (!toolIsBrush) {
        // Non-brush tool (Liquify / Selection / Move / Hand / Space / Alt):
        // collapse queued packets down to the newest single packet for 100% native speed.
        WintabBufferedItem latest{};
        while (gWintab.Pop(latest)) {}
        gStats.wintabNonBrushSkips.fetch_add(1, std::memory_order_relaxed);
        if (gWintab.guideStrokeActive) {
            gWintab.guideStrokeActive = false;
            gWintab.guideCanvas = nullptr;
            gWintab.guideDownQpc = 0;
            if (const auto abortFn = gGuideAbortCb.load(std::memory_order_acquire)) abortFn(0);
        }
        struct CallScope {
            CallScope() noexcept { gInWintabCall = true; }
            ~CallScope() { gInWintabCall = false; }
        } scope;
        ReplayOneWintabPacket(self, latest);
        gWintab.replayInContact = (latest.pkt.pkNormalPressure > 0u);
        gWintabInContact.store(gWintab.replayInContact, std::memory_order_release);
        gWintab.hasLastReplay = false;
        return 0;
    }

    const size_t batchCount = gWintab.count;
    const bool allowCoalesce = (batchCount >= 16u);
    const HWND paceCanvas = gWintab.guideCanvas;
    BurstPaceScope burstPace(paceCanvas, batchCount >= 2u);
    const auto guideProgress = gGuideProgressCb.load(std::memory_order_acquire);

    struct CallScope {
        CallScope() noexcept { gInWintabCall = true; }
        ~CallScope() { gInWintabCall = false; }
    } scope;

    WintabBufferedItem item{};
    while (gWintab.Pop(item)) {
        const bool curContact = (item.pkt.pkNormalPressure > 0u);
        const bool wasContact = gWintab.replayInContact;

        // Phase 9C: Optional speed-adaptive 1-Euro XY + pressure smoothing + lift-off catch-up (default OFF).
        if (gWintabDsp.GetConfig().enabled) {
            const double tSec = double(item.pkt.pkTime) * 0.001;
            const WintabDeviceDesc desc = ReadWintabDeviceDesc(self, item.hCtx);
            const uint32_t pSpan = (desc.valid && desc.pressureMax > desc.pressureMin)
                ? (desc.pressureMax - desc.pressureMin) : 0u;
            if (curContact) {
                const auto flt = (!wasContact || !gWintabDsp.IsStrokeActive())
                    ? gWintabDsp.OnStrokeDown(double(item.pkt.pkX), double(item.pkt.pkY), item.pressure01, tSec)
                    : gWintabDsp.OnStrokeMove(double(item.pkt.pkX), double(item.pkt.pkY), item.pressure01, tSec);
                item.pkt.pkX = static_cast<int32_t>(std::llround(flt.x));
                item.pkt.pkY = static_cast<int32_t>(std::llround(flt.y));
                item.pressure01 = flt.pressure;
                if (pSpan > 0u) {
                    const uint32_t rawP = desc.pressureMin + static_cast<uint32_t>(std::llround(flt.pressure * double(pSpan)));
                    item.pkt.pkNormalPressure = (rawP > 0u) ? rawP : 1u;
                }
            } else if (wasContact && gWintabDsp.IsStrokeActive()) {
                const auto catchup = gWintabDsp.OnStrokeUp(double(item.pkt.pkX), double(item.pkt.pkY), 0.0, tSec);
                for (uint32_t ci = 0; ci < catchup.count; ++ci) {
                    WintabBufferedItem cItem = item;
                    cItem.pkt.pkX = static_cast<int32_t>(std::llround(catchup.points[ci].x));
                    cItem.pkt.pkY = static_cast<int32_t>(std::llround(catchup.points[ci].y));
                    if (pSpan > 0u) {
                        const uint32_t rawP = desc.pressureMin +
                            static_cast<uint32_t>(std::llround(catchup.points[ci].pressure * double(pSpan)));
                        cItem.pkt.pkNormalPressure = (ci + 1u < catchup.count && rawP == 0u) ? 1u : rawP;
                    } else {
                        cItem.pkt.pkNormalPressure = (ci + 1u < catchup.count) ? 1u : 0u;
                    }
                    ReplayOneWintabPacket(self, cItem);
                }
            } else {
                gWintabDsp.ResetStroke();
            }
        }

        // Phase 20B: Opt-in diameter & speed adaptive auto-spacing (default OFF; preserves down/up/corners/pressure)
        if (gWintabAutoSpacing.Enabled()) {
            const double wtSec = double(item.pkt.pkTime) * 0.001;
            if (curContact && !wasContact) {
                gWintabAutoSpacing.OnStrokeDown(double(item.screenX), double(item.screenY), wtSec);
            } else if (!curContact && wasContact) {
                gWintabAutoSpacing.OnStrokeUp();
            } else if (wasContact && curContact && gWintab.count > 0u && gWintab.hasLastReplay &&
                       item.pkt.pkCursor == gWintab.lastReplayCursor &&
                       item.pkt.pkButtons == gWintab.lastReplayButtons &&
                       std::fabs(item.pressure01 - gWintab.lastReplayPressure) <= 0.05) {
                WintabBufferedItem nextItem{};
                if (gWintab.Peek(0, nextItem) && nextItem.pkt.pkNormalPressure > 0u) {
                    if (!gWintabAutoSpacing.ShouldEmitMove(double(item.screenX), double(item.screenY),
                                                           wtSec, CurrentAutoSpacingDiameterPx())) {
                        gAutoSpacingCoalesced.fetch_add(1, std::memory_order_relaxed);
                        if (item.hasGuidePoint && guideProgress && item.guideCanvas && item.guideDownQpc != 0u) {
                            guideProgress(item.guideCanvas, item.guideDownQpc, item.qpc, item.guideIsUp);
                        }
                        continue;
                    }
                }
            }
        }

        // Conservative micro-point coalescing ONLY for interior in-contact points during heavy bursts
        if (allowCoalesce && wasContact && curContact && gWintab.count > 0u && gWintab.hasLastReplay) {
            WintabBufferedItem nextItem{};
            if (gWintab.Peek(0, nextItem) && nextItem.pkt.pkNormalPressure > 0u) {
                if (ShouldCoalesceMicroPenMove(gWintab.lastReplayX, gWintab.lastReplayY, gWintab.lastReplayPressure,
                                               gWintab.lastReplayCursor, gWintab.lastReplayButtons,
                                               double(item.screenX), double(item.screenY), item.pressure01,
                                               item.pkt.pkCursor, item.pkt.pkButtons,
                                               double(nextItem.screenX), double(nextItem.screenY))) {
                    gStats.wintabCoalescedPoints.fetch_add(1, std::memory_order_relaxed);
                    if (item.hasGuidePoint && guideProgress && item.guideCanvas && item.guideDownQpc != 0u) {
                        guideProgress(item.guideCanvas, item.guideDownQpc, item.qpc, item.guideIsUp);
                    }
                    continue;
                }
            }
        }

        ReplayOneWintabPacket(self, item);
        burstPace.Tick();
        gStats.wintabReplayedPackets.fetch_add(1, std::memory_order_relaxed);

        gWintab.replayInContact = curContact;
        gWintabInContact.store(gWintab.guideStrokeActive || gWintab.replayInContact, std::memory_order_release);
        gWintab.hasLastReplay = curContact;
        gWintab.lastReplayX = double(item.screenX);
        gWintab.lastReplayY = double(item.screenY);
        gWintab.lastReplayPressure = item.pressure01;
        gWintab.lastReplayCursor = item.pkt.pkCursor;
        gWintab.lastReplayButtons = item.pkt.pkButtons;

        const bool strokeEnded = (wasContact && !curContact);
        if (strokeEnded) {
            FlushVramNow();
        }
        if (item.hasGuidePoint && guideProgress && item.guideCanvas && item.guideDownQpc != 0u) {
            const bool releaseAck = item.guideIsUp || strokeEnded;
            guideProgress(item.guideCanvas, item.guideDownQpc, item.qpc, releaseAck);
            if (releaseAck && !gWintab.guideStrokeActive && gWintab.guideDownQpc == item.guideDownQpc) {
                gWintab.guideCanvas = nullptr;
                gWintab.guideDownQpc = 0;
            }
        }
    }

    return 0;
}

__declspec(noinline) intptr_t HookTabletPCEntry(void* self, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    return HandleTabletPCOnPointer(self, hwnd, msg, wp, lp);
}

__declspec(noinline) intptr_t HookWintabEntry(void* self, UINT msg, WPARAM wp, LPARAM lp) {
    return HandleWintabOnMessage(self, msg, wp, lp);
}

} // namespace

bool Install(uintptr_t hostBase) noexcept {
    ErrorGuard saved;
    if (gInstalled) return hostBase == gHostBase;
    if (gInstallFault || !hostBase) return false;
    if (!BrushLabProfileV2::VerifyStylusGuards(hostBase)) return false;
    const auto& st = BrushLabProfileV2::Active().stylus;

    void* const tabletPcTarget = reinterpret_cast<void*>(hostBase + st.TabletPCOnPointer);
    void* const wintabTarget   = reinterpret_cast<void*>(hostBase + st.WintabOnMessage);
    void* tabletPcTramp = nullptr;
    void* wintabTramp   = nullptr;

    if (MH_CreateHook(tabletPcTarget, reinterpret_cast<void*>(&HookTabletPCEntry), &tabletPcTramp) != MH_OK) {
        return false;
    }
    if (MH_CreateHook(wintabTarget, reinterpret_cast<void*>(&HookWintabEntry), &wintabTramp) != MH_OK) {
        MH_RemoveHook(tabletPcTarget);
        return false;
    }
    if (MH_QueueEnableHook(tabletPcTarget) != MH_OK || MH_QueueEnableHook(wintabTarget) != MH_OK) {
        MH_RemoveHook(tabletPcTarget);
        MH_RemoveHook(wintabTarget);
        return false;
    }

    gHostBase = hostBase;
    gOrigTabletPCOnPointer = reinterpret_cast<TabletPCOnPointerFn>(tabletPcTramp);
    gOrigWintabOnMessage   = reinterpret_cast<WintabOnMessageFn>(wintabTramp);
    gConvertPenInfo        = reinterpret_cast<TabletPCConvertFn>(hostBase + st.TabletPCConvertPenInfo);
    gGetTabletManager      = reinterpret_cast<GetTabletManagerFn>(hostBase + st.GetTabletManager);
    gDispatchPenEvent      = reinterpret_cast<DispatchPenEventFn>(hostBase + st.DispatchPenEvent);

    if (MH_ApplyQueued() != MH_OK) {
        gInstallFault = true;
        MH_DisableHook(tabletPcTarget);
        MH_DisableHook(wintabTarget);
        return false;
    }

    gTabletPcHooked = true;
    gWintabHooked = true;
    gInstalled = true;
    return true;
}

void SetEnabled(bool on, DWORD ownerThread, HWND rootWindow, HWND panelWindow) noexcept {
    if (on) {
        gOwnerThread.store(ownerThread, std::memory_order_release);
        gRootWindow = rootWindow;
        gPanelWindow = panelWindow;
        TryLoadInputDspConfigFile();
        const uint64_t freq = QpcFreq();
        gDrainIntervalTicks = (freq >= 1000ULL) ? (freq * 6ULL / 1000ULL) : 1ULL;
        gWintabSuppressTicks.store((freq >= 1000ULL) ? (freq * 250ULL / 1000ULL) : 250ULL, std::memory_order_release);
        gTabletPcSuppressTicks.store((freq >= 1000ULL) ? (freq * 150ULL / 1000ULL) : 150ULL, std::memory_order_release);
        gWintabInContact.store(false, std::memory_order_release);
        gTabletPcInContact.store(false, std::memory_order_release);
        gLastWintabActivityQpc.store(0, std::memory_order_release);
        gLastTabletPcActivityQpc.store(0, std::memory_order_release);
        gTabletPc = {};
        gWintab.ClearRing();
        gWintab.guideStrokeActive = false;
        gWintab.guideCanvas = nullptr;
        gWintab.guideDownQpc = 0;
        gWintab.replayInContact = false;
        gWintab.hasLastReplay = false;
        gEnabled.store(true, std::memory_order_release);
    } else {
        gEnabled.store(false, std::memory_order_release);
        gWintabInContact.store(false, std::memory_order_release);
        gTabletPcInContact.store(false, std::memory_order_release);
        gLastWintabActivityQpc.store(0, std::memory_order_release);
        gLastTabletPcActivityQpc.store(0, std::memory_order_release);
        gTabletPc = {};
        gWintab.ClearRing();
        gWintab.guideStrokeActive = false;
        gWintab.guideCanvas = nullptr;
        gWintab.guideDownQpc = 0;
        gWintab.replayInContact = false;
        gWintab.hasLastReplay = false;
    }
}

bool Enabled() noexcept {
    return gEnabled.load(std::memory_order_relaxed);
}

bool IsStylusInContact() noexcept {
    if (!gEnabled.load(std::memory_order_acquire)) return false;
    return gWintabInContact.load(std::memory_order_acquire) ||
           gTabletPcInContact.load(std::memory_order_acquire);
}

bool IsStylusMouseSuppressed(uint64_t nowQpc) noexcept {
    if (!gEnabled.load(std::memory_order_acquire)) return false;
    if (gWintabInContact.load(std::memory_order_acquire) ||
        gTabletPcInContact.load(std::memory_order_acquire)) {
        return true;
    }
    const uint64_t now = nowQpc ? nowQpc : QpcNow();
    const uint64_t lastWt = gLastWintabActivityQpc.load(std::memory_order_acquire);
    if (lastWt != 0u && now >= lastWt && (now - lastWt) <= gWintabSuppressTicks.load(std::memory_order_acquire)) {
        return true;
    }
    const uint64_t lastTp = gLastTabletPcActivityQpc.load(std::memory_order_acquire);
    if (lastTp != 0u && now >= lastTp && (now - lastTp) <= gTabletPcSuppressTicks.load(std::memory_order_acquire)) {
        return true;
    }
    return false;
}

void SetActiveToolBrushQueryCallback(ActiveToolBrushQueryFn fn) noexcept {
    gActiveToolBrushCb.store(fn, std::memory_order_release);
}

void SetStrokeFlushCallback(StrokeFlushFn fn) noexcept {
    gStrokeFlushCb.store(fn, std::memory_order_release);
}

void SetCatchupBurstPaceCallback(CatchupBurstPaceFn fn) noexcept {
    gBurstPaceCb.store(fn, std::memory_order_release);
}

void SetGuideCallbacks(GuidePushFn pushFn, GuideProgressFn progressFn, GuideAbortFn abortFn) noexcept {
    gGuidePushCb.store(pushFn, std::memory_order_release);
    gGuideProgressCb.store(progressFn, std::memory_order_release);
    gGuideAbortCb.store(abortFn, std::memory_order_release);
}

void SetInputDspConfig(const BrushLabInputDsp::Config& cfg) noexcept {
    gInputDspExplicit = true;
    gTabletPcDsp.SetConfig(cfg);
    gWintabDsp.SetConfig(cfg);
}

BrushLabInputDsp::Config GetInputDspConfig() noexcept {
    return gWintabDsp.GetConfig();
}

void SetPredictiveSpikeGuardEnabled(bool on) noexcept {
    gSpikeGuardExplicit.store(true, std::memory_order_release);
    ApplySpikeGuardFallbackIfAllowed(on);
}

bool PredictiveSpikeGuardEnabled() noexcept {
    return gSpikeGuardEnabled.load(std::memory_order_acquire);
}

void SetAutoSpacingEnabled(bool on) noexcept {
    gAutoSpacingExplicit.store(true, std::memory_order_release);
    gAutoSpacingEnabled.store(on, std::memory_order_release);
    gTabletPcAutoSpacing.SetEnabled(on);
    gWintabAutoSpacing.SetEnabled(on);
}

bool AutoSpacingEnabled() noexcept {
    return gAutoSpacingEnabled.load(std::memory_order_acquire);
}

void PollWintabDrainOnOwnerThread() noexcept {
    if (!gEnabled.load(std::memory_order_relaxed) || !gWintab.activeObj || !gWintab.activeHctx ||
        gInWintabCall || !IsOwnerThread()) {
        return;
    }
    const uint64_t now = QpcNow();
    if (gWintab.lastDrainQpc != 0u && (now - gWintab.lastDrainQpc) < gDrainIntervalTicks) {
        return;
    }
    gWintab.lastDrainQpc = now;
    const ErrorGuard saved;
    const size_t drained = DrainWintabHardwareQueue(gWintab.activeObj, gWintab.activeHctx);
    if (drained > 0u) {
        gStats.wintabMidStrokeDrains.fetch_add(1, std::memory_order_relaxed);
    }
}

Status GetStatus() noexcept {
    Status s{};
    s.installed = gInstalled;
    s.enabled = gEnabled.load(std::memory_order_relaxed);
    s.tabletPcHooked = gTabletPcHooked;
    s.wintabHooked = gWintabHooked;
    s.tabletPcHistoryBursts = gStats.tabletPcHistoryBursts.load(std::memory_order_relaxed);
    s.tabletPcReplayedPoints = gStats.tabletPcReplayedPoints.load(std::memory_order_relaxed);
    s.tabletPcHighResPressures = gStats.tabletPcHighResPressures.load(std::memory_order_relaxed);
    s.tabletPcCoalescedPoints = gStats.tabletPcCoalescedPoints.load(std::memory_order_relaxed);
    s.tabletPcNonBrushSkips = gStats.tabletPcNonBrushSkips.load(std::memory_order_relaxed);
    s.wintabDrainedPackets = gStats.wintabDrainedPackets.load(std::memory_order_relaxed);
    s.wintabMidStrokeDrains = gStats.wintabMidStrokeDrains.load(std::memory_order_relaxed);
    s.wintabReplayedPackets = gStats.wintabReplayedPackets.load(std::memory_order_relaxed);
    s.wintabCoalescedPoints = gStats.wintabCoalescedPoints.load(std::memory_order_relaxed);
    s.wintabNonBrushSkips = gStats.wintabNonBrushSkips.load(std::memory_order_relaxed);
    s.wintabRingOverflows = gStats.wintabRingOverflows.load(std::memory_order_relaxed);
    s.strokeEndFlushes = gStats.strokeEndFlushes.load(std::memory_order_relaxed);
    const auto ts = gTabletPcDsp.Stats();
    const auto ws = gWintabDsp.Stats();
    s.inputDspEnabled = gWintabDsp.GetConfig().enabled || gTabletPcDsp.GetConfig().enabled;
    s.dspSamplesFiltered = ts.samplesFiltered + ws.samplesFiltered;
    s.dspSpikesSuppressed = ts.pressureSpikesSuppressed + ws.pressureSpikesSuppressed;
    s.dspCatchupPoints = ts.catchupPointsEmitted + ws.catchupPointsEmitted;
    s.autoSpacingEnabled = gAutoSpacingEnabled.load(std::memory_order_acquire);
    s.autoSpacingCoalesced = gAutoSpacingCoalesced.load(std::memory_order_relaxed);
    return s;
}

#ifdef BRUSHLAB_STYLUS_TESTS
void ResetForTest() noexcept {
    gEnabled.store(false, std::memory_order_release);
    gOwnerThread.store(0, std::memory_order_release);
    gRootWindow = nullptr;
    gPanelWindow = nullptr;
    gInstalled = false;
    gInstallFault = false;
    gTabletPcHooked = false;
    gWintabHooked = false;
    gOrigTabletPCOnPointer = nullptr;
    gConvertPenInfo = nullptr;
    gGetTabletManager = nullptr;
    gDispatchPenEvent = nullptr;
    gOrigWintabOnMessage = nullptr;
    gGetPointerType = &GetPointerType;
    gGetPointerPenInfo = &GetPointerPenInfo;
    gGetPointerPenInfoHistory = &GetPointerPenInfoHistory;
    gGetPointerDeviceProperties = &GetPointerDeviceProperties;
    gGetRawPointerDeviceData = &GetRawPointerDeviceData;
    gResolveCanvasOverride = nullptr;
    gActiveToolBrushCb.store(nullptr, std::memory_order_release);
    gStrokeFlushCb.store(nullptr, std::memory_order_release);
    gBurstPaceCb.store(nullptr, std::memory_order_release);
    gGuidePushCb.store(nullptr, std::memory_order_release);
    gGuideProgressCb.store(nullptr, std::memory_order_release);
    gGuideAbortCb.store(nullptr, std::memory_order_release);
    for (auto& e : gDeviceCache) e = {};
    gDeviceCacheCursor = 0;
    gWintabInContact.store(false, std::memory_order_release);
    gTabletPcInContact.store(false, std::memory_order_release);
    gLastWintabActivityQpc.store(0, std::memory_order_release);
    gLastTabletPcActivityQpc.store(0, std::memory_order_release);
    gTabletPc = {};
    gWintab.activeObj = nullptr;
    gWintab.activeHctx = nullptr;
    gWintab.ClearRing();
    gWintab.lastQpc = 0;
    gWintab.lastDrainQpc = 0;
    gWintab.syntheticSerial = 1;
    gWintab.guideStrokeActive = false;
    gWintab.guideCanvas = nullptr;
    gWintab.guideDownQpc = 0;
    gWintab.replayInContact = false;
    gWintab.hasLastReplay = false;
    gStats.tabletPcHistoryBursts.store(0);
    gStats.tabletPcReplayedPoints.store(0);
    gStats.tabletPcHighResPressures.store(0);
    gStats.tabletPcCoalescedPoints.store(0);
    gStats.tabletPcNonBrushSkips.store(0);
    gStats.wintabDrainedPackets.store(0);
    gStats.wintabMidStrokeDrains.store(0);
    gStats.wintabReplayedPackets.store(0);
    gStats.wintabCoalescedPoints.store(0);
    gStats.wintabNonBrushSkips.store(0);
    gStats.wintabRingOverflows.store(0);
    gStats.strokeEndFlushes.store(0);
    gTabletPcAutoSpacing.ResetStroke();
    gTabletPcAutoSpacing.ResetStats();
    gTabletPcAutoSpacing.SetEnabled(false);
    gWintabAutoSpacing.ResetStroke();
    gWintabAutoSpacing.ResetStats();
    gWintabAutoSpacing.SetEnabled(false);
    gAutoSpacingEnabled.store(false, std::memory_order_release);
    gAutoSpacingExplicit.store(true, std::memory_order_release);
    gAutoSpacingCoalesced.store(0, std::memory_order_relaxed);
    gSpikeGuardEnabled.store(false, std::memory_order_release);
    gSpikeGuardExplicit.store(true, std::memory_order_release);
    gInputDspExplicit = true;
    gHasCustomDspCfg = false;
    gTabletPcDsp.SetConfig(BrushLabInputDsp::Config{});
    gWintabDsp.SetConfig(BrushLabInputDsp::Config{});
}

void ConfigureForTest(const TestApi& api) noexcept {
    gGetPointerType             = api.getPointerType ? api.getPointerType : &GetPointerType;
    gGetPointerPenInfo          = api.getPointerPenInfo ? api.getPointerPenInfo : &GetPointerPenInfo;
    gGetPointerPenInfoHistory   = api.getPointerPenInfoHistory ? api.getPointerPenInfoHistory : &GetPointerPenInfoHistory;
    gGetPointerDeviceProperties = api.getPointerDeviceProperties ? api.getPointerDeviceProperties : &GetPointerDeviceProperties;
    gGetRawPointerDeviceData    = api.getRawPointerDeviceData ? api.getRawPointerDeviceData : &GetRawPointerDeviceData;
    gResolveCanvasOverride      = api.resolveCanvasAt;
    gOrigTabletPCOnPointer      = api.origTabletPCOnPointer;
    gConvertPenInfo             = api.convertPenInfo;
    gGetTabletManager           = api.getTabletManager;
    gDispatchPenEvent           = api.dispatchPenEvent;
    gOrigWintabOnMessage        = api.origWintabOnMessage;
    gInstalled = true;
    gTabletPcHooked = (gOrigTabletPCOnPointer != nullptr);
    gWintabHooked = (gOrigWintabOnMessage != nullptr);
}

intptr_t InvokeTabletPCForTest(void* self, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    return HandleTabletPCOnPointer(self, hwnd, msg, wp, lp);
}

intptr_t InvokeWintabForTest(void* self, UINT msg, WPARAM wp, LPARAM lp) {
    return HandleWintabOnMessage(self, msg, wp, lp);
}
#endif

} // namespace BrushLabStylusBridge
