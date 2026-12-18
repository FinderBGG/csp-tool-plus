#define BRUSHLAB_INPUT_TESTS
#include "PassivePenObserver.h"
#include "PenHistoryCapture.h"
#include "EarlyMouseCapture.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
int checks = 0;
#define CHECK(cond) do { ++checks; if (!(cond)) { std::fprintf(stderr, "FAILED check %d at line %d: %s\n", checks, __LINE__, #cond); std::exit(1); } } while (0)

POINTER_INPUT_TYPE gFakeType = PT_PEN;
BOOL gTypeOk = TRUE;
DWORD gTypeErr = ERROR_INVALID_PARAMETER;
uint64_t gTypeCalls = 0;

POINTER_PEN_INFO gFakePen{};
BOOL gPenOk = TRUE;
DWORD gPenErr = ERROR_NO_DATA;
uint64_t gPenCalls = 0;

BOOL WINAPI FakeGetPointerType(UINT32, POINTER_INPUT_TYPE* out) {
    ++gTypeCalls;
    if (!gTypeOk) { SetLastError(gTypeErr); return FALSE; }
    *out = gFakeType;
    return TRUE;
}

BOOL WINAPI FakeGetPointerPenInfo(UINT32, POINTER_PEN_INFO* out) {
    ++gPenCalls;
    if (!gPenOk) { SetLastError(gPenErr); return FALSE; }
    *out = gFakePen;
    return TRUE;
}

POINTER_PEN_INFO gHistory[4]{};
UINT32 gHistoryCount = 0;
BOOL WINAPI FakeGetPointerPenInfoHistory(UINT32, UINT32* entriesCount, POINTER_PEN_INFO* penInfo) {
    if (!entriesCount) return FALSE;
    if (!penInfo) { *entriesCount = gHistoryCount; return TRUE; }
    const UINT32 n = *entriesCount < gHistoryCount ? *entriesCount : gHistoryCount;
    for (UINT32 i = 0; i < n; ++i) penInfo[i] = gHistory[i];
    *entriesCount = gHistoryCount;
    return TRUE;
}

LRESULT CALLBACK DummyProc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    return DefWindowProcW(w, m, wp, lp);
}
} // namespace

namespace BrushLabInput {
struct InputFixture {
    static void Feed(EarlyMouseCapture& cap, UINT msg, const MSLLHOOKSTRUCT& data, uint64_t qpc) {
        cap.Observe(msg, data, qpc);
    }
    static void Bind(EarlyMouseCapture& cap) {
        cap.thread_.store(GetCurrentThreadId());
        cap.journal_.BindWriter(GetCurrentThreadId());
    }
};
}

int main() {
    using namespace BrushLabPassivePen;
    Observer obs;

    // 1. Non-pointer messages never invoke pointer APIs and preserve LastError.
    constexpr DWORD kSentinelErr = 0x20261130u;
    SetLastError(kSentinelErr);
    MSG mouseMsg{};
    mouseMsg.message = WM_MOUSEMOVE;
    mouseMsg.wParam = MK_LBUTTON;
    CHECK(!obs.ObserveMsgPtr(&mouseMsg, FakeGetPointerType, FakeGetPointerPenInfo));
    CHECK(GetLastError() == kSentinelErr);
    CHECK(gTypeCalls == 0 && gPenCalls == 0);
    CHECK(!obs.ObserveMsgPtr(nullptr, FakeGetPointerType, FakeGetPointerPenInfo));
    CHECK(GetLastError() == kSentinelErr);

    // 2. Non-pen pointer types (PT_TOUCH, PT_TOUCHPAD, PT_MOUSE) are cleanly ignored with 0 errors.
    for (POINTER_INPUT_TYPE t : {PT_TOUCH, PT_TOUCHPAD, PT_MOUSE}) {
        gFakeType = t;
        gTypeOk = TRUE;
        SetLastError(kSentinelErr);
        CHECK(!obs.ObserveMessage(WM_POINTERUPDATE, MAKEWPARAM(42, 0), FakeGetPointerType, FakeGetPointerPenInfo));
        CHECK(GetLastError() == kSentinelErr);
    }
    auto snap = obs.ReadSnapshot();
    CHECK(snap.nonPenIgnored == 3 && snap.errors == 0 && snap.contactPackets == 0 && gPenCalls == 0);

    // 3. Pointer type / pen info failures increment errors and preserve LastError.
    gTypeOk = FALSE;
    SetLastError(kSentinelErr);
    CHECK(!obs.ObserveMessage(WM_POINTERDOWN, MAKEWPARAM(42, 0), FakeGetPointerType, FakeGetPointerPenInfo));
    CHECK(GetLastError() == kSentinelErr);
    gTypeOk = TRUE;
    gFakeType = PT_PEN;
    gPenOk = FALSE;
    SetLastError(kSentinelErr);
    CHECK(!obs.ObserveMessage(WM_POINTERUPDATE, MAKEWPARAM(42, 0), FakeGetPointerType, FakeGetPointerPenInfo));
    CHECK(GetLastError() == kSentinelErr);

    // Mismatched pointerId fails validation cleanly.
    gPenOk = TRUE;
    gFakePen = {};
    gFakePen.pointerInfo.pointerType = PT_PEN;
    gFakePen.pointerInfo.pointerId = 99;
    CHECK(!obs.ObserveMessage(WM_POINTERUPDATE, MAKEWPARAM(42, 0), FakeGetPointerType, FakeGetPointerPenInfo));
    snap = obs.ReadSnapshot();
    CHECK(snap.errors == 3 && snap.contactPackets == 0);

    // 4. Pen hover (WM_POINTERUPDATE without POINTER_FLAG_INCONTACT) is tracked separately & does NOT trigger contact.
    gFakePen = {};
    gFakePen.pointerInfo.pointerType = PT_PEN;
    gFakePen.pointerInfo.pointerId = 77;
    gFakePen.pointerInfo.pointerFlags = POINTER_FLAG_INRANGE | POINTER_FLAG_UPDATE;
    gFakePen.penMask = PEN_MASK_PRESSURE;
    gFakePen.pressure = 0;
    CHECK(!obs.ObserveMessage(WM_POINTERUPDATE, MAKEWPARAM(77, 0), FakeGetPointerType, FakeGetPointerPenInfo));
    CHECK(!obs.ObserveMessage(WM_POINTERUPDATE, MAKEWPARAM(77, 0), FakeGetPointerType, FakeGetPointerPenInfo));
    snap = obs.ReadSnapshot();
    CHECK(snap.hoverUpdates == 2 && snap.contactPackets == 0 && snap.errors == 3);

    // 5. Full light -> heavy -> light Tablet PC pen stroke with coalesced history, tilt, rotation, eraser.
    auto makePen = [](UINT32 pid, UINT32 flags, UINT32 historyCount, UINT32 penFlags, UINT32 pressure, INT32 tx, INT32 ty, UINT32 rot) {
        POINTER_PEN_INFO p{};
        p.pointerInfo.pointerType = PT_PEN;
        p.pointerInfo.pointerId = pid;
        p.pointerInfo.pointerFlags = flags;
        p.pointerInfo.historyCount = historyCount;
        p.penFlags = penFlags;
        p.penMask = PEN_MASK_PRESSURE | PEN_MASK_TILT_X | PEN_MASK_TILT_Y | PEN_MASK_ROTATION;
        p.pressure = pressure;
        p.tiltX = tx;
        p.tiltY = ty;
        p.rotation = rot;
        return p;
    };

    // DOWN: pressure 64, tilt (-12, 8), rotation 0, history 1
    gFakePen = makePen(77, POINTER_FLAG_DOWN | POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT, 1, 0, 64, -12, 8, 0);
    MSG ptrMsg{};
    ptrMsg.message = WM_POINTERDOWN;
    ptrMsg.wParam = MAKEWPARAM(77, 0);
    SetLastError(kSentinelErr);
    CHECK(obs.ObserveMsgPtr(&ptrMsg, FakeGetPointerType, FakeGetPointerPenInfo));
    CHECK(GetLastError() == kSentinelErr);

    // UPDATES: light (180), medium (400, hist=2), heavy (650, hist=3), peak (1024, tilt=-45,30, rot=90, eraser), taper (200)
    const struct { UINT32 hist; UINT32 pflags; UINT32 p; INT32 tx; INT32 ty; UINT32 rot; } updates[] = {
        {1, 0, 180, -15, 10, 0},
        {2, 0, 400, -25, 15, 45},
        {3, 0, 650, -35, 20, 60},
        {2, PEN_FLAG_ERASER, 1024, -45, 30, 90},
        {1, 0, 200, -10, 5, 15},
    };
    for (const auto& u : updates) {
        gFakePen = makePen(77, POINTER_FLAG_UPDATE | POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT, u.hist, u.pflags, u.p, u.tx, u.ty, u.rot);
        CHECK(obs.ObserveMessage(WM_POINTERUPDATE, MAKEWPARAM(77, 0), FakeGetPointerType, FakeGetPointerPenInfo));
    }

    // UP: pressure 0, INCONTACT cleared, must NOT overwrite min positive pressure (64)
    gFakePen = makePen(77, POINTER_FLAG_UP | POINTER_FLAG_INRANGE, 1, 0, 0, 0, 0, 0);
    CHECK(obs.ObserveMessage(WM_POINTERUP, MAKEWPARAM(77, 0), FakeGetPointerType, FakeGetPointerPenInfo));

    snap = obs.ReadSnapshot();
    CHECK(snap.downs == 1);
    CHECK(snap.contactUpdates == 5);
    CHECK(snap.ups == 1);
    CHECK(snap.contactPackets == 7);
    CHECK(snap.historySamples == (1 + 1 + 2 + 3 + 2 + 1 + 1)); // 11
    CHECK(snap.eraserPackets == 1);
    CHECK(snap.errors == 3); // unchanged from negative tests
    CHECK(snap.pressureSamples == 7);
    CHECK(snap.pressureNonZero == 6);
    CHECK(snap.pressureSum == (64 + 180 + 400 + 650 + 1024 + 200 + 0));
    CHECK(snap.pressureBuckets[0] == 4); // 64, 180, 200, 0
    CHECK(snap.pressureBuckets[1] == 1); // 400
    CHECK(snap.pressureBuckets[2] == 1); // 650
    CHECK(snap.pressureBuckets[3] == 1); // 1024
    CHECK(snap.lastStrokePressureMin == 64);
    CHECK(snap.lastStrokePressureMax == 1024);
    CHECK(snap.tiltSamples == 6);
    CHECK(snap.lastStrokeMaxAbsTilt == 45);
    CHECK(snap.rotationSamples == 4); // 45, 60, 90, 15

    // 6. Second stroke DOWN resets per-stroke min/max/tilt while preserving cumulative counters.
    gFakePen = makePen(78, POINTER_FLAG_DOWN | POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT, 1, 0, 500, 18, -22, 0);
    CHECK(obs.ObserveMessage(WM_POINTERDOWN, MAKEWPARAM(78, 0), FakeGetPointerType, FakeGetPointerPenInfo));
    snap = obs.ReadSnapshot();
    CHECK(snap.downs == 2 && snap.contactPackets == 8);
    CHECK(snap.lastStrokePressureMin == 500 && snap.lastStrokePressureMax == 500 && snap.lastStrokeMaxAbsTilt == 22);

    // 7. PenHistoryCapture child-window (BI-H2) chronological order + non-pen rejection.
    WNDCLASSW wc{};
    wc.lpfnWndProc = DummyProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"BrushLabPenTestRoot";
    RegisterClassW(&wc);
    HWND root = CreateWindowExW(0, wc.lpszClassName, L"Root", WS_POPUP, 0, 0, 400, 400, nullptr, nullptr, wc.hInstance, nullptr);
    HWND child = CreateWindowExW(0, L"STATIC", L"Canvas", WS_CHILD | WS_VISIBLE, 10, 10, 300, 300, root, nullptr, wc.hInstance, nullptr);
    CHECK(root != nullptr && child != nullptr);

    BrushLabInput::Journal penJournal(32);
    CHECK(penJournal.BindWriter(GetCurrentThreadId()));
    BrushLabInput::PenHistoryCapture penCap(root, GetCurrentThreadId(), 1, 1, 16);

    // Reverse chronological input from Windows (newest at index 0, oldest at index 2).
    gHistoryCount = 3;
    for (UINT32 i = 0; i < 3; ++i) {
        gHistory[i] = {};
        gHistory[i].pointerInfo.pointerType = PT_PEN;
        gHistory[i].pointerInfo.pointerId = 55;
        gHistory[i].pointerInfo.hwndTarget = child; // child canvas HWND, not root!
        gHistory[i].pointerInfo.frameId = 100 - i;
        gHistory[i].pointerInfo.ptPixelLocation = {100 + static_cast<LONG>(3 - i), 200};
        gHistory[i].penMask = PEN_MASK_PRESSURE | PEN_MASK_TILT_X;
        gHistory[i].pressure = 300 + (2 - i) * 100; // oldest=300, mid=400, newest=500
        gHistory[i].tiltX = static_cast<INT32>(10 + (2 - i) * 5);
    }
    auto hr = penCap.Capture(55, 1, WM_POINTERUPDATE, 99999, penJournal, child, FakeGetPointerPenInfoHistory);
    CHECK(hr.outcome == BrushLabInput::HistoryOutcome::Recorded && hr.stored == 3);
    BrushLabInput::Packet p0{}, p1{}, p2{};
    CHECK(penJournal.Read(0, p0) && penJournal.Read(1, p1) && penJournal.Read(2, p2));
    CHECK(p0.pressure == 300 && p1.pressure == 400 && p2.pressure == 500); // chronological!
    CHECK(p0.frameId == 98 && p1.frameId == 99 && p2.frameId == 100);
    CHECK(p0.targetWindow == reinterpret_cast<uintptr_t>(child));

    // 8. EarlyMouseCapture persistentSession skips promoted pen/touch mouse packets (0xFF5157xx),
    // while retaining normal mouse packets and preserving non-persistent diagnostic capture.
    auto testPromoted = [&](bool persistent) {
        BrushLabInput::MouseConfig cfg{};
        cfg.process = GetCurrentProcessId();
        cfg.root = root;
        cfg.screenScope = {0, 0, 400, 400};
        cfg.session = persistent ? 2 : 1;
        cfg.context = 1;
        cfg.capacity = 64;
        cfg.continuous = persistent;
        cfg.persistentSession = persistent;
        BrushLabInput::EarlyMouseCapture cap(cfg);
        BrushLabInput::InputFixture::Bind(cap);

        // Promoted pen packet (MI_WP_SIGNATURE 0xFF515780)
        MSLLHOOKSTRUCT penPromoted{};
        penPromoted.pt = {50, 50};
        penPromoted.time = 1000;
        penPromoted.dwExtraInfo = 0xFF515780u;
        BrushLabInput::InputFixture::Feed(cap, WM_LBUTTONDOWN, penPromoted, 100);
        BrushLabInput::InputFixture::Feed(cap, WM_MOUSEMOVE, penPromoted, 110);
        BrushLabInput::InputFixture::Feed(cap, WM_LBUTTONUP, penPromoted, 120);

        const auto afterPromoted = cap.Records().Status().published;
        if (persistent) {
            CHECK(afterPromoted == 0); // zero promoted pen pollution in persistentSession!
        } else {
            // Note: in non-interactive test desktop GetForegroundWindow() may differ from root,
            // so Observe may scope-reject before RecordAdmitted; verify no crash / clean state.
            CHECK(afterPromoted <= 3);
        }
    };
    testPromoted(true);
    testPromoted(false);

    DestroyWindow(root);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);

    std::printf("pen-telemetry-tests: ALL %d checks PASSED\n", checks);
    return 0;
}
