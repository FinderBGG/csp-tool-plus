#include "StylusBridge.h"
#include "LiveCanvasGuide.h"
#include <windows.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {

int gChecks = 0;
int gFails = 0;

void Check(bool ok, const char* msg) {
    ++gChecks;
    if (!ok) {
        ++gFails;
        std::fprintf(stderr, "[FAIL] %s\n", msg);
    }
}

using namespace BrushLabStylusBridge;

// -----------------------------------------------------------------------------
// Shared Mock State
// -----------------------------------------------------------------------------
struct MockTabletManager {
    uint32_t proximity = 1;
    uint32_t inContact = 0;
    uint32_t pad[3]{};
};

MockTabletManager gMockMgr{};
std::vector<CspTabletPacket> gDispatchedPackets;
std::vector<UINT> gOrigTabletPcMsgs;

uint32_t gBurstEnters = 0, gBurstTicks = 0, gBurstLeaves = 0;
int gBurstDepth = 0, gBurstBad = 0;
uint32_t gFlushCount = 0;
bool gToolIsBrush = true;

struct RecordedGuideEvent {
    HWND canvas = nullptr;
    LONG x = 0, y = 0;
    UINT msg = 0;
    uint16_t pressure = 0;
    uint8_t flags = 0;
    uint64_t qpc = 0;
};
struct RecordedProgress {
    HWND canvas = nullptr;
    uint64_t downQpc = 0;
    uint64_t committedQpc = 0;
    bool released = false;
};
std::vector<RecordedGuideEvent> gGuideEvents;
std::vector<RecordedProgress> gGuideProgress;
uint32_t gGuideAborts = 0;

HWND gFakeCanvas = reinterpret_cast<HWND>(static_cast<uintptr_t>(0x123450));

// TabletPC mock API data
POINTER_INPUT_TYPE gMockPtrType = PT_PEN;
std::vector<POINTER_PEN_INFO> gMockHist;
std::vector<INT32> gMockRawPressures;
bool gMockHasHighRes = true;
HANDLE gMockDeviceA = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(0xA001));
HANDLE gMockDeviceLow = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(0xA002));

BOOL WINAPI MockGetPointerType(UINT32, POINTER_INPUT_TYPE* out) {
    if (!out) return FALSE;
    *out = gMockPtrType;
    return TRUE;
}

BOOL WINAPI MockGetPointerPenInfo(UINT32, POINTER_PEN_INFO* out) {
    if (!out || gMockHist.empty()) return FALSE;
    *out = gMockHist[0];
    return TRUE;
}

BOOL WINAPI MockGetPointerPenInfoHistory(UINT32, UINT32* count, POINTER_PEN_INFO* out) {
    if (!count) return FALSE;
    const UINT32 total = static_cast<UINT32>(gMockHist.size());
    if (!out || *count < total) {
        *count = total;
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    for (UINT32 i = 0; i < total; ++i) out[i] = gMockHist[i];
    *count = total;
    return TRUE;
}

BOOL WINAPI MockGetPointerDeviceProperties(HANDLE device, UINT32* propCount, POINTER_DEVICE_PROPERTY* props) {
    if (!propCount) return FALSE;
    if (device == gMockDeviceLow || !gMockHasHighRes) {
        if (!props) { *propCount = 1; return TRUE; }
        props[0] = {};
        props[0].usagePageId = 0x0Du;
        props[0].usageId = 0x30u;
        props[0].logicalMin = 0;
        props[0].logicalMax = 1024;
        *propCount = 1;
        return TRUE;
    }
    if (!props) { *propCount = 2; return TRUE; }
    if (*propCount < 2) return FALSE;
    props[0] = {};
    props[0].usagePageId = 0x01u;
    props[0].usageId = 0x30u;
    props[1] = {};
    props[1].usagePageId = 0x0Du;
    props[1].usageId = 0x30u;
    props[1].logicalMin = 0;
    props[1].logicalMax = 8192;
    *propCount = 2;
    return TRUE;
}

BOOL WINAPI MockGetRawPointerDeviceData(UINT32, UINT32 historyCount, UINT32 propCount,
                                        POINTER_DEVICE_PROPERTY*, LONG* values) {
    if (propCount != 1u || !values || historyCount > gMockRawPressures.size()) return FALSE;
    for (UINT32 i = 0; i < historyCount; ++i) {
        values[i] = gMockRawPressures[i];
    }
    return TRUE;
}

void* MockGetTabletManager() {
    return &gMockMgr;
}

CspTabletPacket* MockConvertPenInfo(CspTabletPacket* out, UINT, const POINTER_PEN_INFO* info, uint32_t mods) {
    *out = {};
    out->kind = 1;
    out->screenX = info->pointerInfo.ptPixelLocation.x;
    out->screenY = info->pointerInfo.ptPixelLocation.y;
    out->subpixelX = double(info->pointerInfo.ptPixelLocation.x);
    out->subpixelY = double(info->pointerInfo.ptPixelLocation.y);
    // Simulate CSP's bug: 0x1ea6490 reads ONLY latest raw pressure if high-res, or info->pressure/1024
    if (gMockHasHighRes && info->pointerInfo.sourceDevice == gMockDeviceA && !gMockRawPressures.empty()) {
        out->pressure = double(gMockRawPressures[0]) / 8192.0;
    } else {
        out->pressure = double(info->pressure) / 1024.0;
    }
    out->azimuth = info->tiltX;
    out->altitude = 90 - info->tiltY;
    out->rotation = static_cast<int32_t>(info->rotation);
    out->toolType = ((info->penFlags & (PEN_FLAG_ERASER | PEN_FLAG_INVERTED)) != 0u) ? 3u : 2u;
    out->buttons = (out->pressure > 0.0 ? 1u : 0u) | ((info->penFlags & PEN_FLAG_BARREL) ? 2u : 0u);
    out->timestampMs = info->pointerInfo.dwTime;
    out->extraMod = mods;
    return out;
}

void MockDispatchPenEvent(void* mgr, const CspTabletPacket* pkt) {
    (void)mgr;
    gDispatchedPackets.push_back(*pkt);
}

intptr_t MockOrigTabletPCOnPointer(void*, HWND, UINT msg, WPARAM, LPARAM) {
    gOrigTabletPcMsgs.push_back(msg);
    if (!gMockHist.empty()) {
        CspTabletPacket pkt{};
        MockConvertPenInfo(&pkt, msg, &gMockHist[0], 0);
        if (msg == WM_POINTERDOWN) {
            gMockMgr.inContact = 1;
        } else if (msg == WM_POINTERUP) {
            pkt.pressure = 0.0;
            pkt.buttons = 0;
            gMockMgr.inContact = 0;
        }
        gDispatchedPackets.push_back(pkt);
    }
    return 1;
}

// Wintab mock structures matching exact CSP 5.1.5 WintabContext memory layout
struct alignas(16) MockWintabDeviceDesc {
    uint8_t raw[0x120]{};
};

struct alignas(16) MockWintabContext {
    uint8_t pad00[0x10]{};
    const uint8_t* descBegin = nullptr; // +0x10
    const uint8_t* descEnd = nullptr;   // +0x18
    uint8_t pad20[0x20]{};
    BOOL(WINAPI* pfnWTPacket)(void* hCtx, UINT wSerial, void* lpPkt) = nullptr;     // +0x40
    int(WINAPI* pfnWTPacketsGet)(void* hCtx, int cMaxPkts, void* lpPkts) = nullptr; // +0x48
};
static_assert(offsetof(MockWintabContext, descBegin) == 0x10, "descBegin offset");
static_assert(offsetof(MockWintabContext, pfnWTPacket) == 0x40, "pfnWTPacket offset");
static_assert(offsetof(MockWintabContext, pfnWTPacketsGet) == 0x48, "pfnWTPacketsGet offset");

std::vector<WintabPacket36> gMockWintabDriverQueue;
std::vector<WintabPacket36> gWintabDeliveredToCsp;
uint32_t gNativeWTPacketFallbackCalls = 0;
void* gFakeHctx = reinterpret_cast<void*>(static_cast<uintptr_t>(0x777700));

BOOL WINAPI MockNativeWTPacket(void* hCtx, UINT, void* lpPkt) {
    ++gNativeWTPacketFallbackCalls;
    if (hCtx != gFakeHctx || !lpPkt || gMockWintabDriverQueue.empty()) return FALSE;
    std::memcpy(lpPkt, &gMockWintabDriverQueue.front(), sizeof(WintabPacket36));
    gMockWintabDriverQueue.erase(gMockWintabDriverQueue.begin());
    return TRUE;
}

int WINAPI MockNativeWTPacketsGet(void* hCtx, int cMaxPkts, void* lpPkts) {
    if (hCtx != gFakeHctx || !lpPkts || cMaxPkts <= 0 || gMockWintabDriverQueue.empty()) return 0;
    const size_t take = (static_cast<size_t>(cMaxPkts) < gMockWintabDriverQueue.size())
                            ? static_cast<size_t>(cMaxPkts)
                            : gMockWintabDriverQueue.size();
    std::memcpy(lpPkts, gMockWintabDriverQueue.data(), take * sizeof(WintabPacket36));
    gMockWintabDriverQueue.erase(gMockWintabDriverQueue.begin(),
                                 gMockWintabDriverQueue.begin() + static_cast<std::ptrdiff_t>(take));
    return static_cast<int>(take);
}

intptr_t MockOrigWintabOnMessage(void* self, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg != 0x7ff0u) return 0;
    auto* ctx = static_cast<MockWintabContext*>(self);
    WintabPacket36 pkt{};
    if (!ctx->pfnWTPacket || !ctx->pfnWTPacket(reinterpret_cast<void*>(lp), static_cast<UINT>(wp), &pkt)) {
        return 0;
    }
    gWintabDeliveredToCsp.push_back(pkt);
    return 1;
}

void ResetSharedMocks() {
    ResetForTest();
    gMockMgr = {};
    gDispatchedPackets.clear();
    gOrigTabletPcMsgs.clear();
    gBurstEnters = gBurstTicks = gBurstLeaves = 0;
    gBurstDepth = gBurstBad = 0;
    gFlushCount = 0;
    gToolIsBrush = true;
    gGuideEvents.clear();
    gGuideProgress.clear();
    gGuideAborts = 0;
    gMockPtrType = PT_PEN;
    gMockHist.clear();
    gMockRawPressures.clear();
    gMockHasHighRes = true;
    gMockWintabDriverQueue.clear();
    gWintabDeliveredToCsp.clear();
    gNativeWTPacketFallbackCalls = 0;

    TestApi api{};
    api.getPointerType = &MockGetPointerType;
    api.getPointerPenInfo = &MockGetPointerPenInfo;
    api.getPointerPenInfoHistory = &MockGetPointerPenInfoHistory;
    api.getPointerDeviceProperties = &MockGetPointerDeviceProperties;
    api.getRawPointerDeviceData = &MockGetRawPointerDeviceData;
    api.resolveCanvasAt = [](POINT) noexcept -> HWND { return gFakeCanvas; };
    api.origTabletPCOnPointer = &MockOrigTabletPCOnPointer;
    api.convertPenInfo = &MockConvertPenInfo;
    api.getTabletManager = &MockGetTabletManager;
    api.dispatchPenEvent = &MockDispatchPenEvent;
    api.origWintabOnMessage = &MockOrigWintabOnMessage;
    ConfigureForTest(api);

    SetActiveToolBrushQueryCallback([]() noexcept -> bool { return gToolIsBrush; });
    SetStrokeFlushCallback([]() noexcept { ++gFlushCount; });
    SetCatchupBurstPaceCallback([](HWND w, unsigned action) noexcept {
        if (action == 0u) { ++gBurstEnters; ++gBurstDepth; if (gBurstDepth != 1 || w != gFakeCanvas) ++gBurstBad; }
        else if (action == 1u) { ++gBurstTicks; if (gBurstDepth != 1 || w != gFakeCanvas) ++gBurstBad; }
        else if (action == 2u) { ++gBurstLeaves; --gBurstDepth; if (gBurstDepth != 0 || w != gFakeCanvas) ++gBurstBad; }
    });
    SetGuideCallbacks(
        [](HWND c, LONG x, LONG y, UINT m, uint16_t p, uint8_t f, uint64_t qpc) noexcept {
            gGuideEvents.push_back({c, x, y, m, p, f, qpc});
        },
        [](HWND c, uint64_t downQpc, uint64_t commQpc, bool rel) noexcept {
            gGuideProgress.push_back({c, downQpc, commQpc, rel});
        },
        [](uint64_t) noexcept { ++gGuideAborts; });

    SetEnabled(true, GetCurrentThreadId(), nullptr, nullptr);
}

POINTER_PEN_INFO MakePenSample(UINT32 pid, UINT32 frameId, LONG x, LONG y,
                               UINT32 pFlags, UINT32 penFlags, UINT32 p1024,
                               INT32 tiltX, INT32 tiltY, UINT32 rot, DWORD dwTime,
                               HANDLE dev = nullptr) {
    POINTER_PEN_INFO info{};
    info.pointerInfo.pointerType = PT_PEN;
    info.pointerInfo.pointerId = pid;
    info.pointerInfo.frameId = frameId;
    info.pointerInfo.sourceDevice = dev ? dev : gMockDeviceA;
    info.pointerInfo.ptPixelLocation = {x, y};
    info.pointerInfo.pointerFlags = pFlags;
    info.pointerInfo.dwTime = dwTime;
    info.penFlags = penFlags;
    info.penMask = PEN_MASK_PRESSURE | PEN_MASK_ROTATION | PEN_MASK_TILT_X | PEN_MASK_TILT_Y;
    info.pressure = p1024;
    info.tiltX = tiltX;
    info.tiltY = tiltY;
    info.rotation = rot;
    return info;
}

// -----------------------------------------------------------------------------
// T1: TabletPC Coalesced History Catchup + 8192-Level High-Res Pressure + Tail UP
// -----------------------------------------------------------------------------
void TestTabletPcHistoryAndHighResPressure() {
    ResetSharedMocks();

    // 1. WM_POINTERDOWN (frameId=100)
    gMockHist = {MakePenSample(5, 100, 100, 100, POINTER_FLAG_DOWN | POINTER_FLAG_INCONTACT, 0, 128, 10, 5, 45, 1000)};
    gMockRawPressures = {1024};
    InvokeTabletPCForTest(nullptr, gFakeCanvas, WM_POINTERDOWN, MAKEWPARAM(5, 0), 0);
    Check(gMockMgr.inContact == 1 && gDispatchedPackets.size() == 1, "T1: TabletPC DOWN sets inContact and dispatches 1 point");

    // 2. WM_POINTERUPDATE with 8 coalesced samples (newest [0]=108 .. oldest [7]=101), distinct 8192-level pressures!
    gMockHist.clear();
    gMockRawPressures.clear();
    for (int rev = 7; rev >= 0; --rev) {
        // Fill reverse-chronological: index 0 is newest (step 8), index 7 is oldest (step 1)
        const int step = rev + 1; // 8, 7, ..., 1
        const LONG x = 100 + step * 18;
        const LONG y = 100 + step * step * 2; // curved arc!
        const INT32 rawP = step * 1000;       // 8000, 7000, ..., 1000
        gMockHist.push_back(MakePenSample(5, 100u + static_cast<UINT32>(step), x, y,
                                          POINTER_FLAG_UPDATE | POINTER_FLAG_INCONTACT,
                                          0, static_cast<UINT32>(rawP / 8), step, step * 2, static_cast<UINT32>(step * 10),
                                          1000u + static_cast<DWORD>(step * 4)));
        gMockRawPressures.push_back(rawP);
    }
    InvokeTabletPCForTest(nullptr, gFakeCanvas, WM_POINTERUPDATE, MAKEWPARAM(5, 0), 0);

    // Expect 1 (DOWN) + 7 (replayed history 101..107) + 1 (orig newest 108) = 9 total points in STRICT chronological order!
    Check(gDispatchedPackets.size() == 9, "T1: all 7 coalesced intermediate points + newest point delivered (total 9)");
    bool orderAndPressureOk = true;
    for (int step = 1; step <= 8; ++step) {
        const auto& pkt = gDispatchedPackets[static_cast<size_t>(step)];
        const LONG expX = 100 + step * 18;
        const LONG expY = 100 + step * step * 2;
        const double expP = double(step * 1000) / 8192.0;
        if (pkt.screenX != expX || pkt.screenY != expY || std::fabs(pkt.pressure - expP) > 1e-6 ||
            pkt.azimuth != step || pkt.rotation != step * 10) {
            orderAndPressureOk = false;
        }
    }
    Check(orderAndPressureOk, "T1: chronological coordinates, tilt, rotation, and 8192-level per-point raw pressure preserved");
    Check(gBurstEnters == 1 && gBurstTicks == 7 && gBurstLeaves == 1 && gBurstDepth == 0 && gBurstBad == 0,
          "T1: balanced CatchupBurstPace Enter(1)/Tick(7)/Leave(1) around history burst");

    // 3. WM_POINTERUP with 2 coalesced in-contact tail points (109, 110) + lift-off (111)
    gMockHist.clear();
    gMockRawPressures.clear();
    gMockHist.push_back(MakePenSample(5, 111, 290, 290, POINTER_FLAG_UP | POINTER_FLAG_INRANGE, 0, 0, 0, 0, 0, 1044));
    gMockRawPressures.push_back(0);
    gMockHist.push_back(MakePenSample(5, 110, 275, 270, POINTER_FLAG_UPDATE | POINTER_FLAG_INCONTACT, 0, 300, 3, 3, 30, 1040));
    gMockRawPressures.push_back(2400);
    gMockHist.push_back(MakePenSample(5, 109, 260, 250, POINTER_FLAG_UPDATE | POINTER_FLAG_INCONTACT, 0, 500, 4, 4, 40, 1036));
    gMockRawPressures.push_back(4000);
    InvokeTabletPCForTest(nullptr, gFakeCanvas, WM_POINTERUP, MAKEWPARAM(5, 0), 0);

    Check(gDispatchedPackets.size() == 12 && gMockMgr.inContact == 0 && gFlushCount == 1,
          "T1: WM_POINTERUP replays 2 in-contact tail points before UP and triggers instant VRAM flush");
    Check(gDispatchedPackets[9].screenX == 260 && std::fabs(gDispatchedPackets[9].pressure - 4000.0 / 8192.0) < 1e-6 &&
          gDispatchedPackets[10].screenX == 275 && std::fabs(gDispatchedPackets[10].pressure - 2400.0 / 8192.0) < 1e-6 &&
          gDispatchedPackets[11].pressure == 0.0,
          "T1: tail points precede final zero-pressure UP in exact order");

    const auto st = GetStatus();
    Check(st.tabletPcHistoryBursts == 2 && st.tabletPcReplayedPoints == 9 &&
          st.tabletPcHighResPressures == 9 && st.strokeEndFlushes == 1,
          "T1: TabletPC status counters match exact replay/high-res/flush totals");
}

// -----------------------------------------------------------------------------
// T2: FrameId Deduplication, Same-FrameId Multi-Report, and Hover Guard
// -----------------------------------------------------------------------------
void TestTabletPcDedupAndHoverGuard() {
    ResetSharedMocks();

    // Hovering (inContact == 0) with coalesced history -> MUST NOT replay!
    gMockMgr.inContact = 0;
    gMockHist = {
        MakePenSample(6, 52, 120, 120, POINTER_FLAG_UPDATE | POINTER_FLAG_INRANGE, 0, 0, 0, 0, 0, 2008),
        MakePenSample(6, 51, 110, 110, POINTER_FLAG_UPDATE | POINTER_FLAG_INRANGE, 0, 0, 0, 0, 0, 2004),
    };
    gMockRawPressures = {0, 0};
    InvokeTabletPCForTest(nullptr, gFakeCanvas, WM_POINTERUPDATE, MAKEWPARAM(6, 0), 0);
    Check(GetStatus().tabletPcReplayedPoints == 0 && gDispatchedPackets.size() == 1,
          "T2: hover-only coalesced UPDATE never replays stray stroke points");

    // Start stroke at frameId=200
    gMockHist = {MakePenSample(6, 200, 100, 100, POINTER_FLAG_DOWN | POINTER_FLAG_INCONTACT, 0, 400, 0, 0, 0, 2100)};
    gMockRawPressures = {3200};
    InvokeTabletPCForTest(nullptr, gFakeCanvas, WM_POINTERDOWN, MAKEWPARAM(6, 0), 0);
    gDispatchedPackets.clear();

    // Next UPDATE has: stale frameId=200 (skip!), TWO distinct sub-samples sharing new frameId=201 (keep BOTH!), newest=202
    gMockHist = {
        MakePenSample(6, 202, 140, 140, POINTER_FLAG_UPDATE | POINTER_FLAG_INCONTACT, 0, 600, 0, 0, 0, 2112),
        MakePenSample(6, 201, 130, 130, POINTER_FLAG_UPDATE | POINTER_FLAG_INCONTACT, 0, 550, 0, 0, 0, 2109),
        MakePenSample(6, 201, 120, 120, POINTER_FLAG_UPDATE | POINTER_FLAG_INCONTACT, 0, 500, 0, 0, 0, 2106),
        MakePenSample(6, 200, 100, 100, POINTER_FLAG_UPDATE | POINTER_FLAG_INCONTACT, 0, 400, 0, 0, 0, 2100),
    };
    gMockRawPressures = {4800, 4400, 4000, 3200};
    InvokeTabletPCForTest(nullptr, gFakeCanvas, WM_POINTERUPDATE, MAKEWPARAM(6, 0), 0);
    Check(gDispatchedPackets.size() == 3 &&
          gDispatchedPackets[0].screenX == 120 &&
          gDispatchedPackets[1].screenX == 130 &&
          gDispatchedPackets[2].screenX == 140,
          "T2: stale frameId=200 skipped while dual same-frameId=201 sub-samples are both preserved");
}

// -----------------------------------------------------------------------------
// T3: TabletPC Proactive Non-Brush Skip (Liquify / Selection / Move / Hand)
// -----------------------------------------------------------------------------
void TestTabletPcNonBrushSkip() {
    ResetSharedMocks();
    gToolIsBrush = false;

    gMockHist = {MakePenSample(7, 300, 100, 100, POINTER_FLAG_DOWN | POINTER_FLAG_INCONTACT, 0, 512, 0, 0, 0, 3000)};
    gMockRawPressures = {4096};
    InvokeTabletPCForTest(nullptr, gFakeCanvas, WM_POINTERDOWN, MAKEWPARAM(7, 0), 0);
    gDispatchedPackets.clear();

    gMockHist.clear();
    gMockRawPressures.clear();
    for (int i = 10; i >= 1; --i) {
        gMockHist.push_back(MakePenSample(7, 300u + static_cast<UINT32>(i), 100 + i * 10, 100 + i * 5,
                                          POINTER_FLAG_UPDATE | POINTER_FLAG_INCONTACT, 0, 512, 0, 0, 0,
                                          3000u + static_cast<DWORD>(i * 4)));
        gMockRawPressures.push_back(4096);
    }
    InvokeTabletPCForTest(nullptr, gFakeCanvas, WM_POINTERUPDATE, MAKEWPARAM(7, 0), 0);

    const auto st = GetStatus();
    Check(st.tabletPcReplayedPoints == 0 && st.tabletPcNonBrushSkips == 1 &&
          gDispatchedPackets.size() == 1 && gBurstEnters == 0,
          "T3: non-brush tool skips TabletPC history replay completely (native coalesced speed)");
}

// -----------------------------------------------------------------------------
// T4: TabletPC Heavy-Burst Coalescing vs Pressure Ramp & Corner Preservation
// -----------------------------------------------------------------------------
void TestTabletPcCoalescingVsPreservation() {
    ResetSharedMocks();

    // Case A: 20-point straight 0.5px/step constant-pressure burst -> coalesces interior micro-steps!
    gMockHist = {MakePenSample(8, 400, 200, 200, POINTER_FLAG_DOWN | POINTER_FLAG_INCONTACT, 0, 512, 0, 0, 0, 4000, gMockDeviceLow)};
    gMockRawPressures = {512};
    gMockHasHighRes = false;
    InvokeTabletPCForTest(nullptr, gFakeCanvas, WM_POINTERDOWN, MAKEWPARAM(8, 0), 0);
    gDispatchedPackets.clear();

    gMockHist.clear();
    for (int i = 20; i >= 1; --i) {
        // Alternate 0px and 1px steps along straight horizontal line, identical pressure=512
        gMockHist.push_back(MakePenSample(8, 400u + static_cast<UINT32>(i), 200 + (i / 2), 200,
                                          POINTER_FLAG_UPDATE | POINTER_FLAG_INCONTACT, 0, 512, 0, 0, 0,
                                          4000u + static_cast<DWORD>(i), gMockDeviceLow));
    }
    InvokeTabletPCForTest(nullptr, gFakeCanvas, WM_POINTERUPDATE, MAKEWPARAM(8, 0), 0);
    const auto stA = GetStatus();
    Check(stA.tabletPcCoalescedPoints >= 8 && stA.tabletPcReplayedPoints + stA.tabletPcCoalescedPoints == 19,
          "T4A: heavy 20-point iso-pressure collinear micro-burst coalesces redundant micro-steps");

    // Case B: 20-point burst with changing pressure (+40/1024 per step > 0.008) -> ZERO points dropped!
    ResetSharedMocks();
    gMockHasHighRes = false;
    gMockHist = {MakePenSample(9, 500, 200, 200, POINTER_FLAG_DOWN | POINTER_FLAG_INCONTACT, 0, 100, 0, 0, 0, 5000, gMockDeviceLow)};
    InvokeTabletPCForTest(nullptr, gFakeCanvas, WM_POINTERDOWN, MAKEWPARAM(9, 0), 0);
    gDispatchedPackets.clear();

    gMockHist.clear();
    for (int i = 20; i >= 1; --i) {
        gMockHist.push_back(MakePenSample(9, 500u + static_cast<UINT32>(i), 200 + (i / 2), 200,
                                          POINTER_FLAG_UPDATE | POINTER_FLAG_INCONTACT, 0,
                                          static_cast<UINT32>(100 + i * 40), 0, 0, 0,
                                          5000u + static_cast<DWORD>(i), gMockDeviceLow));
    }
    InvokeTabletPCForTest(nullptr, gFakeCanvas, WM_POINTERUPDATE, MAKEWPARAM(9, 0), 0);
    Check(GetStatus().tabletPcCoalescedPoints == 0 && GetStatus().tabletPcReplayedPoints == 19,
          "T4B: changing pressure ramp preserves 100% of points (0 coalesced)");
}

// -----------------------------------------------------------------------------
// T5: Wintab Anti-Overflow Mid-Stroke Drain + Live Eraser Guide + Replay + Flush
// -----------------------------------------------------------------------------
void InitMockWintabContext(MockWintabContext& ctx, MockWintabDeviceDesc& desc) {
    desc = {};
    // +0x00: HCTX
    std::memcpy(desc.raw + 0x00, &gFakeHctx, sizeof(gFakeHctx));
    // +0xe0: pressureMax=8192, +0xe4: pressureMin=0
    const uint32_t pVals[2] = {8192u, 0u};
    std::memcpy(desc.raw + 0xe0, pVals, sizeof(pVals));
    // +0x100: inMinX=0, inMinY=0, inMaxX=10000, inMaxY=10000, outMinX=0, outMinY=0, outMaxX=1000, outMaxY=1000
    const int32_t rects[8] = {0, 0, 10000, 10000, 0, 0, 1000, 1000};
    std::memcpy(desc.raw + 0x100, rects, sizeof(rects));

    ctx = {};
    ctx.descBegin = desc.raw;
    ctx.descEnd = desc.raw + sizeof(desc.raw);
    ctx.pfnWTPacket = &MockNativeWTPacket;
    ctx.pfnWTPacketsGet = &MockNativeWTPacketsGet;
}

void TestWintabAntiOverflowGuideAndReplay() {
    ResetSharedMocks();
    MockWintabDeviceDesc desc{};
    MockWintabContext ctx{};
    InitMockWintabContext(ctx, desc);

    // 1. Initial WT_PACKET (pen-down with eraser cursor pkCursor=2 -> 2%3==2 => Eraser!)
    WintabPacket36 downPkt{};
    downPkt.pkTime = 1000;
    downPkt.pkCursor = 2; // Eraser!
    downPkt.pkButtons = 1;
    downPkt.pkX = 1000; // maps to screenX = 100
    downPkt.pkY = 2000; // maps to screenY = 200
    downPkt.pkNormalPressure = 2048; // 0.25 -> guidePressure = 256
    gMockWintabDriverQueue.push_back(downPkt);

    InvokeWintabForTest(&ctx, 0x7ff0u, 1, reinterpret_cast<LPARAM>(gFakeHctx));
    Check(ctx.pfnWTPacket == &MockNativeWTPacket, "T5: pfnWTPacket restored cleanly after replay");
    Check(gWintabDeliveredToCsp.size() == 1 && gWintabDeliveredToCsp[0].pkX == 1000,
          "T5: initial Wintab pen-down replayed cleanly");
    Check(gGuideEvents.size() == 1 && gGuideEvents[0].msg == WM_LBUTTONDOWN &&
          gGuideEvents[0].x == 100 && gGuideEvents[0].y == 200 &&
          gGuideEvents[0].pressure == 256 &&
          gGuideEvents[0].flags == (BrushLabGuide::kGuideFlagPen | BrushLabGuide::kGuideFlagEraser),
          "T5: Wintab pen-down emits mapped screen coords, pressure, and eraser flag to LiveCanvasGuide");

    // 2. Simulate heavy brush dab stall: 40 packets accumulate in hardware driver while UI is busy!
    // PollWintabDrainOnOwnerThread() runs mid-dab and rescues ALL 40 packets before driver overflows!
    for (int i = 1; i <= 40; ++i) {
        WintabPacket36 p{};
        p.pkTime = 1000u + static_cast<uint32_t>(i * 4);
        p.pkCursor = 2;
        p.pkButtons = 1;
        p.pkX = 1000 + i * 150;            // screenX: 115..700
        p.pkY = 2000 + (i * i) * 3;        // curved arc!
        p.pkNormalPressure = static_cast<uint32_t>(2048 + i * 120);
        gMockWintabDriverQueue.push_back(p);
    }
    PollWintabDrainOnOwnerThread();
    Check(gMockWintabDriverQueue.empty(), "T5: mid-stroke poll drained all 40 packets out of hardware driver queue");
    Check(GetStatus().wintabMidStrokeDrains == 1 && GetStatus().wintabDrainedPackets == 41,
          "T5: mid-stroke drain counter & total drained count accurate");
    Check(gGuideEvents.size() == 41 && gGuideEvents.back().msg == WM_MOUSEMOVE && gGuideEvents.back().x == 700,
          "T5: LiveCanvasGuide received all 40 live Wintab pressure points DURING stall before WT_PACKET arrived");
    Check(gWintabDeliveredToCsp.size() == 1, "T5: mid-stroke drain does NOT re-enter CSP draw path");

    // 3. Pen-up arrives right before next WT_PACKET message
    WintabPacket36 upPkt{};
    upPkt.pkTime = 1200;
    upPkt.pkCursor = 2;
    upPkt.pkButtons = 0;
    upPkt.pkX = 7100;
    upPkt.pkY = 6900;
    upPkt.pkNormalPressure = 0;
    gMockWintabDriverQueue.push_back(upPkt);

    InvokeWintabForTest(&ctx, 0x7ff0u, 42, reinterpret_cast<LPARAM>(gFakeHctx));
    Check(ctx.pfnWTPacket == &MockNativeWTPacket, "T5: pfnWTPacket restored after 41-packet burst replay");
    Check(gWintabDeliveredToCsp.size() == 42 && gWintabDeliveredToCsp.back().pkNormalPressure == 0,
          "T5: all 40 rescued mid-stroke packets + final UP replayed in strict order");
    Check(gBurstEnters == 1 && gBurstTicks == 41 && gBurstLeaves == 1 && gBurstDepth == 0 && gBurstBad == 0,
          "T5: balanced CatchupBurstPace across Wintab 41-packet burst");
    Check(gFlushCount == 1, "T5: Wintab pen-up (pressure -> 0) triggers instant VRAM flush");
    Check(gGuideEvents.size() == 42 && gGuideEvents.back().msg == WM_LBUTTONUP,
          "T5: Wintab pen-up emits WM_LBUTTONUP to LiveCanvasGuide");
    Check(!gGuideProgress.empty() && gGuideProgress.back().released,
          "T5: Wintab pen-up publishes final released ACK to LiveCanvasGuide");

    // 4. Stale duplicate WT_PACKET when both software ring and hardware queue are empty -> safe fallback
    InvokeWintabForTest(&ctx, 0x7ff0u, 43, reinterpret_cast<LPARAM>(gFakeHctx));
    Check(gNativeWTPacketFallbackCalls == 1 && gWintabDeliveredToCsp.size() == 42,
          "T5: stale empty WT_PACKET safely falls back to native WTPacket (returns FALSE, 0 side effects)");
}

// -----------------------------------------------------------------------------
// T6 & T7: Wintab Non-Brush Proactive Skip & Proximity-Leave Cleanup
// -----------------------------------------------------------------------------
void TestWintabNonBrushAndProximityLeave() {
    ResetSharedMocks();
    MockWintabDeviceDesc desc{};
    MockWintabContext ctx{};
    InitMockWintabContext(ctx, desc);
    gToolIsBrush = false;

    for (int i = 1; i <= 15; ++i) {
        WintabPacket36 p{};
        p.pkTime = 2000u + static_cast<uint32_t>(i * 4);
        p.pkCursor = 1;
        p.pkButtons = 1;
        p.pkX = i * 500;
        p.pkY = i * 500;
        p.pkNormalPressure = 4096;
        gMockWintabDriverQueue.push_back(p);
    }
    InvokeWintabForTest(&ctx, 0x7ff0u, 15, reinterpret_cast<LPARAM>(gFakeHctx));
    Check(gWintabDeliveredToCsp.size() == 1 && gWintabDeliveredToCsp[0].pkX == 7500 &&
          gGuideEvents.empty() && GetStatus().wintabNonBrushSkips == 1,
          "T6: non-brush tool collapses 15 Wintab packets to latest single packet with 0 guide events");

    // T7: Proximity leave while brush stroke is active aborts guide and flushes VRAM
    gToolIsBrush = true;
    WintabPacket36 p{};
    p.pkTime = 2200; p.pkCursor = 1; p.pkButtons = 1; p.pkX = 2000; p.pkY = 2000; p.pkNormalPressure = 4096;
    gMockWintabDriverQueue.push_back(p);
    InvokeWintabForTest(&ctx, 0x7ff0u, 16, reinterpret_cast<LPARAM>(gFakeHctx));
    Check(gGuideEvents.size() == 1 && gFlushCount == 0, "T7: brush stroke started");

    InvokeWintabForTest(&ctx, 0x7ff5u, reinterpret_cast<WPARAM>(gFakeHctx), MAKELPARAM(0, 0));
    Check(gGuideAborts == 1 && gFlushCount == 1, "T7: WT_PROXIMITY leave aborts guide and flushes VRAM");
    Check(!IsStylusInContact() && !IsStylusMouseSuppressed(),
          "T7: WT_PROXIMITY leave clears IsStylusInContact and IsStylusMouseSuppressed immediately");
}

// -----------------------------------------------------------------------------
// T8: Wintab Mouse Suppression, Multi-Stroke Per-Item guideDownQpc & Coalesced Progress
// -----------------------------------------------------------------------------
void TestWintabSuppressionMultiStrokeAndCoalescedProgress() {
    ResetSharedMocks();
    MockWintabDeviceDesc desc{};
    MockWintabContext ctx{};
    InitMockWintabContext(ctx, desc);

    Check(!IsStylusInContact() && !IsStylusMouseSuppressed(), "T8: idle stylus does not suppress mouse");

    // 1. WT_PROXIMITY enter activates suppression immediately before pen contact
    InvokeWintabForTest(&ctx, 0x7ff5u, reinterpret_cast<WPARAM>(gFakeHctx), MAKELPARAM(1, 0));
    Check(!IsStylusInContact() && IsStylusMouseSuppressed(),
          "T8: WT_PROXIMITY enter suppresses synthesized mouse guide feed immediately");

    // 2. Two back-to-back Wintab strokes drained in ONE batch:
    //    Stroke 1 (down, move, up) + Stroke 2 (down, move, up).
    //    Per-item guideDownQpc MUST preserve stroke 1's downQpc for stroke 1's progress ACKs!
    auto pushWt = [&](uint32_t t, int32_t x, int32_t y, uint32_t press) {
        WintabPacket36 p{};
        p.pkTime = t; p.pkCursor = 1; p.pkButtons = press ? 1u : 0u;
        p.pkX = x; p.pkY = y; p.pkNormalPressure = press;
        gMockWintabDriverQueue.push_back(p);
    };
    pushWt(3000, 1000, 1000, 4096); // S1 DOWN
    pushWt(3004, 1500, 1000, 4096); // S1 MOVE
    pushWt(3008, 2000, 1000, 0);    // S1 UP
    pushWt(3012, 3000, 2000, 4096); // S2 DOWN
    pushWt(3016, 3500, 2000, 4096); // S2 MOVE
    pushWt(3020, 4000, 2000, 0);    // S2 UP

    InvokeWintabForTest(&ctx, 0x7ff0u, 100, reinterpret_cast<LPARAM>(gFakeHctx));
    Check(gGuideEvents.size() == 6 && gGuideProgress.size() == 6,
          "T8: back-to-back 2-stroke drain emitted 6 guide events and 6 progress ACKs");
    if (gGuideEvents.size() == 6 && gGuideProgress.size() == 6) {
        const uint64_t s1Down = gGuideEvents[0].qpc;
        const uint64_t s2Down = gGuideEvents[3].qpc;
        Check(s1Down != 0 && s2Down > s1Down, "T8: distinct monotonic downQpcs for stroke 1 and stroke 2");
        Check(gGuideProgress[0].downQpc == s1Down && gGuideProgress[1].downQpc == s1Down &&
              gGuideProgress[2].downQpc == s1Down && gGuideProgress[2].released,
              "T8: stroke 1 progress ACKs preserve stroke 1 downQpc despite stroke 2 in same drain batch");
        Check(gGuideProgress[3].downQpc == s2Down && gGuideProgress[4].downQpc == s2Down &&
              gGuideProgress[5].downQpc == s2Down && gGuideProgress[5].released,
              "T8: stroke 2 progress ACKs use stroke 2 downQpc and release cleanly");
    }
    Check(!IsStylusInContact() && IsStylusMouseSuppressed(),
          "T8: after pen-up contact is false while 250ms tail still suppresses lingering mouse events");

    // 3. Heavy coalesced Wintab burst (>=16 identical/micro points): coalesced interior points
    //    MUST still publish guideProgress so LiveCanvasGuide tracks 100% consumption!
    gGuideEvents.clear();
    gGuideProgress.clear();
    for (int i = 0; i < 20; ++i) {
        pushWt(4000u + static_cast<uint32_t>(i * 2), 5000, 5000, 4096);
    }
    pushWt(4050, 5000, 5000, 0);
    InvokeWintabForTest(&ctx, 0x7ff0u, 200, reinterpret_cast<LPARAM>(gFakeHctx));
    Check(GetStatus().wintabCoalescedPoints > 0, "T8: heavy micro-move burst triggered Wintab coalescing");
    Check(gGuideProgress.size() == gGuideEvents.size() && gGuideProgress.size() == 21 &&
          gGuideProgress.back().released,
          "T8: coalesced Wintab interior points still publish matching guideProgress ACKs");

    // 4. WT_PROXIMITY leave clears mouse suppression immediately
    InvokeWintabForTest(&ctx, 0x7ff5u, reinterpret_cast<WPARAM>(gFakeHctx), MAKELPARAM(0, 0));
    Check(!IsStylusMouseSuppressed(), "T8: WT_PROXIMITY leave restores physical mouse immediately");
}

} // namespace

int main() {
    TestTabletPcHistoryAndHighResPressure();
    TestTabletPcDedupAndHoverGuard();
    TestTabletPcNonBrushSkip();
    TestTabletPcCoalescingVsPreservation();
    TestWintabAntiOverflowGuideAndReplay();
    TestWintabNonBrushAndProximityLeave();
    TestWintabSuppressionMultiStrokeAndCoalescedProgress();

    std::printf("{\"passed\":%s,\"checks\":%d,\"failures\":%d}\n",
                gFails == 0 ? "true" : "false", gChecks, gFails);
    return gFails == 0 ? 0 : 1;
}
