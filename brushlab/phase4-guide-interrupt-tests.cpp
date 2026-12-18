// Phase 4 Offline Regression Suite:
// 1. ComputeRetract progressive prefix retraction + VRAM dirty gating + 0-lag invisibility
// 2. Wait-free GuideFeed SPSC ring buffer & ConsumeProgress seqlock concurrency
// 3. Real DirectComposition CanvasSurface dual-color rendering, bounds, progressive trim, cancel
// 4. Real LiveCanvasGuide persistent multi-stroke + all 7 interruption boundaries + schema v2 JSON (screen_reads == 0)
// 5. Real VramHostEngine B1 non-dirty fast-skip + FlushAllAndEvict + B2/B3/B4 EXACT(0) & balanced pins
// 6. WindowScope Ghost window classification & KeepAliveWindowQueue non-reentrant PeekMessageW

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "CanvasSurface.h"
#include "GpuBrushOutlineBus.h"
#include "InputDspFilter.h"
#include "LiveCanvasGuide.h"
#include "VramHostEngine.h"
#include "WindowScope.h"
#pragma warning(push)
#pragma warning(disable:4458)
#include "region_tail_legacy/BrushRowKernel.h"
#pragma warning(pop)

namespace {

int gChecks = 0;
int gFails = 0;

void Check(bool cond, const char* msg) {
    ++gChecks;
    if (!cond) {
        ++gFails;
        std::fprintf(stderr, "[FAIL] %s\n", msg);
    }
}

uint64_t QpcNow() noexcept {
    LARGE_INTEGER q{};
    QueryPerformanceCounter(&q);
    return uint64_t(q.QuadPart);
}

uint64_t QpcFreq() noexcept {
    LARGE_INTEGER f{};
    return (QueryPerformanceFrequency(&f) && f.QuadPart > 0) ? uint64_t(f.QuadPart) : 10000000ULL;
}

// -----------------------------------------------------------------------------
// Test 1: ComputeRetract progressive retraction + VRAM gating + 0-lag hide
// -----------------------------------------------------------------------------
void TestComputeRetractAndPendingStroke() {
    using namespace BrushLabGuide;
    using BrushLabPendingPreview::PendingStroke;

    const StrokeKey key{1, 10, 10, 1};
    PendingStroke ps(key, Point{1, 10, 10});
    std::vector<uint64_t> qpcs{1000};
    for (int i = 1; i <= 9; ++i) {
        Check(ps.Move(key, Point{uint64_t(i + 1), 10 + i * 10, 10 + i * 5}), "PendingStroke Move");
        qpcs.push_back(1000 + uint64_t(i) * 10);
    }

    auto countDraw = [&](int& dots, int& segs) {
        dots = 0;
        segs = 0;
        ps.DrawPending([&](Point) { ++dots; }, [&](Point, Point) { ++segs; });
    };

    int dots = 0, segs = 0;
    countDraw(dots, segs);
    Check(dots == 1 && segs == 9, "Initial stroke has 1 start dot + 9 segments");

    // Wrong stroke downQpc -> no retraction
    ConsumeProgress::Snapshot ack{};
    ack.downQpc = 999;
    ack.committedQpc = 1090;
    auto d = ComputeRetract(qpcs, 0, 1000, 0, false, ack, false, 0);
    Check(d.targetSequence == 0 && !d.completeStroke, "Mismatched downQpc does not retract");

    // Partial commit to QPC 1030 (points 1..4) with VRAM clean -> retract through seq 4
    ack.downQpc = 1000;
    ack.committedQpc = 1030;
    d = ComputeRetract(qpcs, 0, 1000, 0, false, ack, false, 0);
    Check(d.targetSequence == 4 && !d.completeStroke, "Progressive retract reaches seq 4");
    Check(ps.PresentedThrough(key, d.targetSequence), "PresentedThrough(4) succeeds");
    countDraw(dots, segs);
    Check(dots == 0 && segs == 6, "After retracting through 4: 0 dots, 6 remaining segments (4->5..10)");

    // Commit advances to 1080, BUT VRAM is dirty and last flush was at 1050 -> clamps to seq 6 (1050)!
    ack.committedQpc = 1080;
    d = ComputeRetract(qpcs, 4, 1000, 0, false, ack, true, 1050);
    Check(d.targetSequence == 6 && !d.completeStroke, "VRAM dirty clamps retraction to lastFlushQpc=1050 (seq 6)");
    Check(ps.PresentedThrough(key, d.targetSequence), "PresentedThrough(6) succeeds");
    countDraw(dots, segs);
    Check(dots == 0 && segs == 4, "After VRAM-clamped retract through 6: 4 remaining segments");

    // Release at seq 11 (QPC 1100) while VRAM is STILL dirty at 1100 -> must NOT finish yet!
    Check(ps.Release(key, Point{11, 110, 60}), "PendingStroke Release at seq 11");
    qpcs.push_back(1100);
    ack.committedQpc = 1100;
    ack.releasedQpc = 1100;
    d = ComputeRetract(qpcs, 6, 1000, 1100, true, ack, true, 1100);
    Check(d.targetSequence == 10 && !d.completeStroke, "Released stroke with dirty VRAM holds final segment (target=10, complete=false)");
    Check(ps.PresentedThrough(key, d.targetSequence), "PresentedThrough(10) succeeds");
    Check(!ps.Finished(), "Stroke stays unfinished while VRAM dirty");
    countDraw(dots, segs);
    Check(dots == 0 && segs == 1, "Exactly 1 final segment held until VRAM flush");

    // VRAM flushes (vramDirty=false) -> immediately retires final segment and finishes!
    d = ComputeRetract(qpcs, 10, 1000, 1100, true, ack, false, 1105);
    Check(d.targetSequence == 11 && d.completeStroke, "VRAM clean finishes released stroke at seq 11");
    Check(ps.PresentedThrough(key, d.targetSequence), "PresentedThrough(11) succeeds");
    Check(ps.Finished(), "PendingStroke is Finished after final ACK");
    countDraw(dots, segs);
    Check(dots == 0 && segs == 0, "Zero residual dots or segments after finish");

    // 0-lag fast brush check: all received points already acknowledged -> 0 dots & 0 segments drawn!
    PendingStroke fastPs(StrokeKey{1, 10, 10, 2}, Point{1, 5, 5});
    Check(fastPs.Move(StrokeKey{1, 10, 10, 2}, Point{2, 8, 8}), "fastPs Move 2");
    Check(fastPs.Move(StrokeKey{1, 10, 10, 2}, Point{3, 12, 12}), "fastPs Move 3");
    std::vector<uint64_t> fastQ{2000, 2005, 2010};
    ConsumeProgress::Snapshot fastAck{2000, 2010, 0, 0, nullptr};
    auto fastD = ComputeRetract(fastQ, 0, 2000, 0, false, fastAck, false, 0);
    Check(fastD.targetSequence == 3 && !fastD.completeStroke, "0-lag brush retracts through latest point 3");
    Check(fastPs.PresentedThrough(StrokeKey{1, 10, 10, 2}, 3), "fastPs PresentedThrough(3)");
    dots = 0; segs = 0;
    fastPs.DrawPending([&](Point) { ++dots; }, [&](Point, Point) { ++segs; });
    Check(dots == 0 && segs == 0 && !fastPs.Finished(), "0-lag brush renders 0 pixels while staying active");
}

// -----------------------------------------------------------------------------
// Test 2: Wait-free GuideFeed SPSC & ConsumeProgress seqlock concurrency
// -----------------------------------------------------------------------------
void TestFeedAndProgressConcurrency() {
    using namespace BrushLabGuide;
    GuideFeed feed;
    ConsumeProgress prog;
    constexpr int kCount = 20000;
    std::atomic<bool> start{false};
    std::atomic<bool> producerDone{false};
    std::atomic<int> popped{0};
    bool monotonic = true;
    bool coherent = true;

    std::thread consumer([&]() {
        while (!start.load(std::memory_order_acquire)) {}
        uint64_t lastQpc = 0;
        GuideEvent ev{};
        while (true) {
            if (feed.Pop(ev)) {
                if (ev.qpc <= lastQpc) monotonic = false;
                lastQpc = ev.qpc;
                popped.fetch_add(1, std::memory_order_release);
            } else if (producerDone.load(std::memory_order_acquire)) {
                break;
            } else {
                SwitchToThread();
            }
            const auto s = prog.Read();
            if (s.downQpc && s.committedQpc < s.downQpc) coherent = false;
            if (s.releasedQpc && s.releasedQpc != s.committedQpc) coherent = false;
        }
    });

    std::thread producer([&]() {
        start.store(true, std::memory_order_release);
        for (int i = 1; i <= kCount; ++i) {
            const uint64_t q = uint64_t(i) * 10;
            // Pace producer gently under heavy ASAN instrumentation so ring stays below capacity.
            while ((i - popped.load(std::memory_order_acquire)) >= static_cast<int>(GuideFeed::Capacity / 2)) {
                SwitchToThread();
            }
            feed.Push({q, reinterpret_cast<HWND>(uintptr_t(0x1000)), i, i, WM_MOUSEMOVE});
            prog.PublishProgress(reinterpret_cast<HWND>(uintptr_t(0x1000)), 10, q, i == kCount);
            if ((i & 511) == 0) SwitchToThread();
        }
        producerDone.store(true, std::memory_order_release);
    });

    producer.join();
    consumer.join();
    Check(feed.OverflowCount() == 0 && popped.load(std::memory_order_acquire) == kCount && monotonic, "GuideFeed SPSC 20K events monotonic without loss");
    Check(coherent, "ConsumeProgress seqlock never exposed torn snapshot");

    // Overflow triggers abortGen
    GuideFeed smallOverflow;
    const uint64_t beforeAbort = smallOverflow.AbortGeneration();
    for (size_t i = 0; i < GuideFeed::Capacity + 5; ++i) {
        smallOverflow.Push({i + 1, nullptr, 0, 0, WM_MOUSEMOVE});
    }
    Check(smallOverflow.OverflowCount() == 5, "GuideFeed records exact overflow count");
    Check(smallOverflow.AbortGeneration() > beforeAbort, "GuideFeed overflow increments abortGen");
    smallOverflow.SkipToLatest();
    GuideEvent dummy{};
    Check(!smallOverflow.Pop(dummy), "SkipToLatest drains ring cleanly");
}

// -----------------------------------------------------------------------------
// Helper Win32 window fixture (Root + CanvasClass children) for Tests 3 & 4
// -----------------------------------------------------------------------------
constexpr wchar_t kCanvasClass[] = L"742DEA58-ED6B-4402-BC11-20DFC6D08040-7BB2F0E3-9D9B-44A7-A305-4E6692276155";
constexpr wchar_t kRootClass[] = L"BrushLabPhase4TestRoot";

LRESULT CALLBACK TestWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void RegisterTestClasses() {
    static bool registered = false;
    if (registered) return;
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSW rc{};
    rc.lpfnWndProc = TestWndProc;
    rc.hInstance = inst;
    rc.lpszClassName = kRootClass;
    RegisterClassW(&rc);

    WNDCLASSW cc{};
    cc.lpfnWndProc = TestWndProc;
    cc.hInstance = inst;
    cc.lpszClassName = kCanvasClass;
    RegisterClassW(&cc);
    registered = true;
}

// -----------------------------------------------------------------------------
// Test 3: Real DirectComposition CanvasSurface dual-color rendering & lifecycle
// -----------------------------------------------------------------------------
void TestRealCanvasSurfaceDualColor() {
    using namespace BrushLabGuide;
    RegisterTestClasses();
    HINSTANCE inst = GetModuleHandleW(nullptr);
    HWND root = CreateWindowExW(0, kRootClass, L"Phase4Root", WS_OVERLAPPEDWINDOW,
                                100, 100, 400, 400, nullptr, nullptr, inst, nullptr);
    HWND canvas = CreateWindowExW(0, kCanvasClass, L"", WS_CHILD | WS_VISIBLE,
                                  10, 10, 300, 300, root, nullptr, inst, nullptr);
    Check(root != nullptr && canvas != nullptr, "Created test root + canvas windows");

    RECT client{};
    GetClientRect(canvas, &client);
    StrokeKey view{reinterpret_cast<uintptr_t>(root), 1, 1, 0};
    CanvasSurface surface(canvas, client, view);
    Check(surface.TargetPlacement() != Placement::None, "CanvasSurface bound DirectComposition target");

    // Reject invalid outerColor / outerWidth
    Appearance badWidth = DualColorGuideInk;
    badWidth.outerWidth = -1.0f;
    Check(!surface.Begin({view.root, 1, 1, 1}, {1, 20, 20}, badWidth), "Reject negative outerWidth");
    Appearance badColor = DualColorGuideInk;
    badColor.outerColor.a = 2.0f;
    Check(!surface.Begin({view.root, 1, 1, 1}, {1, 20, 20}, badColor), "Reject invalid outerColor");

    // Dual-color progressive stroke
    StrokeKey s1{view.root, 1, 1, 1};
    Check(surface.Begin(s1, {1, 20, 20}, DualColorGuideInk), "Begin dual-color stroke 1");
    Check(surface.Move(s1, {2, 80, 60}), "Move 2");
    Check(surface.Move(s1, {3, 180, 120}), "Move 3");
    Check(surface.Move(s1, {4, 340, 150}), "Move 4 (outside viewport edge clamped cleanly)");
    Check(surface.Present() == S_OK, "Present dual-color stroke S_OK");
    Check(surface.HasActiveStrokes(), "Stroke 1 active");

    // Progressive trim
    Check(surface.NativePresentedThrough(s1, 2), "Progressive trim through 2");
    Check(surface.Present() == S_OK, "Present after progressive trim S_OK");
    Check(surface.HasActiveStrokes(), "Stroke 1 still active before release");

    // Release + final ACK
    Check(surface.Release(s1, {5, 220, 200}), "Release stroke 1");
    Check(surface.NativePresentedThrough(s1, 5), "Final ACK finishes stroke 1");
    Check(!surface.HasActiveStrokes(), "Zero active strokes after final ACK");
    Check(surface.Present() == S_OK, "Present cleared surface S_OK");

    // Second stroke + CancelAll (interruption)
    StrokeKey s2{view.root, 1, 1, 2};
    Check(surface.Begin(s2, {1, 50, 50}, DualColorGuideInk), "Begin stroke 2 on reused CanvasSurface");
    Check(surface.Move(s2, {2, 150, 150}), "Move stroke 2");
    Check(surface.Present() == S_OK, "Present stroke 2 S_OK");
    surface.CancelAll();
    Check(!surface.HasActiveStrokes(), "CancelAll removes all strokes");
    Check(surface.Present() == S_OK, "Present after CancelAll S_OK");

    surface.Detach();
    DestroyWindow(canvas);
    DestroyWindow(root);
}

// -----------------------------------------------------------------------------
// Test 4: Real LiveCanvasGuide persistent multi-stroke & 7 Interruption Cases
// -----------------------------------------------------------------------------
void TestLiveCanvasGuide7Interruptions() {
    using namespace BrushLabGuide;
    RegisterTestClasses();
    HINSTANCE inst = GetModuleHandleW(nullptr);
    HWND root = CreateWindowExW(0, kRootClass, L"Phase4GuideRoot",
                                WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                80, 80, 500, 500, nullptr, nullptr, inst, nullptr);
    HWND canvasA = CreateWindowExW(0, kCanvasClass, L"", WS_CHILD | WS_VISIBLE,
                                   10, 10, 220, 220, root, nullptr, inst, nullptr);
    HWND canvasB = CreateWindowExW(0, kCanvasClass, L"", WS_CHILD | WS_VISIBLE,
                                   240, 10, 220, 220, root, nullptr, inst, nullptr);
    ShowWindow(root, SW_SHOW);
    SetForegroundWindow(root);
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }

    const bool gotForeground = (BrushLabInput::RootOwner(GetForegroundWindow()) == root);
    if (!gotForeground) {
        std::printf("[INFO] Test root did not acquire foreground (headless/background focus lock); testing core state transitions anyway.\n");
    }

    GuideFeed feed;
    ConsumeProgress prog;
    LiveCanvasGuide guide;
    const uint64_t freq = QpcFreq();
    guide.ArmPersistent(feed, root, nullptr, GetCurrentThreadId(), 77, freq);

    POINT origA{}, origB{};
    ClientToScreen(canvasA, &origA);
    ClientToScreen(canvasB, &origB);

    // Normal multi-stroke with progressive retraction
    const uint64_t t0 = QpcNow();
    feed.Push({t0, canvasA, origA.x + 20, origA.y + 20, WM_LBUTTONDOWN});
    feed.Push({t0 + 100, canvasA, origA.x + 60, origA.y + 50, WM_MOUSEMOVE});
    feed.Push({t0 + 200, canvasA, origA.x + 120, origA.y + 90, WM_MOUSEMOVE});
    guide.Tick(prog, true, false, false, 0, true);

    prog.PublishProgress(canvasA, t0, t0 + 100, false);
    guide.Tick(prog, true, false, true, t0 + 100, true); // VRAM dirty at t0+100 -> partial retract

    feed.Push({t0 + 300, canvasA, origA.x + 160, origA.y + 120, WM_LBUTTONUP});
    prog.PublishProgress(canvasA, t0, t0 + 300, true);
    guide.Tick(prog, true, false, false, t0 + 350, true); // VRAM clean -> complete stroke #1!

    // Case 1: Ctrl+Z Undo mid-stroke -> PublishAbort clears guide
    const uint64_t t1 = t0 + 1000;
    feed.Push({t1, canvasA, origA.x + 30, origA.y + 30, WM_LBUTTONDOWN});
    feed.Push({t1 + 100, canvasA, origA.x + 90, origA.y + 90, WM_MOUSEMOVE});
    guide.Tick(prog, true, false, false, 0, true);
    prog.PublishAbort();
    guide.Tick(prog, true, false, false, 0, true);

    // Case 3: Tab Switch (canvasA -> canvasB) + first stroke on canvasB
    const uint64_t t2 = t1 + 1000;
    feed.Push({t2, canvasA, origA.x + 40, origA.y + 40, WM_LBUTTONDOWN});
    feed.Push({t2 + 50, canvasA, origA.x + 70, origA.y + 70, WM_MOUSEMOVE});
    guide.Tick(prog, true, false, false, 0, true);
    feed.Abort(t2 + 60); // Outside click on tab bar
    feed.Push({t2 + 200, canvasB, origB.x + 30, origB.y + 30, WM_LBUTTONDOWN});
    feed.Push({t2 + 250, canvasB, origB.x + 90, origB.y + 80, WM_MOUSEMOVE});
    feed.Push({t2 + 300, canvasB, origB.x + 140, origB.y + 110, WM_LBUTTONUP});
    prog.PublishProgress(canvasB, t2 + 200, t2 + 300, true);
    guide.Tick(prog, true, false, false, t2 + 310, true);

    // Case 4: Immediate 2nd stroke before 1st finishes (no UP on 1st)
    const uint64_t t3 = t2 + 1000;
    feed.Push({t3, canvasB, origB.x + 15, origB.y + 15, WM_LBUTTONDOWN});
    feed.Push({t3 + 50, canvasB, origB.x + 55, origB.y + 55, WM_MOUSEMOVE});
    guide.Tick(prog, true, false, false, 0, true);
    feed.Push({t3 + 100, canvasB, origB.x + 80, origB.y + 20, WM_LBUTTONDOWN});
    feed.Push({t3 + 150, canvasB, origB.x + 120, origB.y + 90, WM_LBUTTONUP});
    prog.PublishProgress(canvasB, t3 + 100, t3 + 150, true);
    guide.Tick(prog, true, false, false, t3 + 160, true);

    // Case 5 & 6: Ctrl+S Save / Esc cancel -> PublishAbort
    const uint64_t t4 = t3 + 1000;
    feed.Push({t4, canvasB, origB.x + 25, origB.y + 25, WM_LBUTTONDOWN});
    feed.Push({t4 + 50, canvasB, origB.x + 85, origB.y + 85, WM_MOUSEMOVE});
    guide.Tick(prog, true, false, false, 0, true);
    prog.PublishAbort();
    guide.Tick(prog, true, false, false, 0, true);

    // Case 7a: Window resize mid-stroke -> ViewCurrent detects resize & detaches cleanly
    const uint64_t t5 = t4 + 1000;
    feed.Push({t5, canvasB, origB.x + 25, origB.y + 25, WM_LBUTTONDOWN});
    feed.Push({t5 + 50, canvasB, origB.x + 75, origB.y + 75, WM_MOUSEMOVE});
    guide.Tick(prog, true, false, false, 0, true);
    MoveWindow(canvasB, 240, 10, 200, 180, FALSE);
    guide.Tick(prog, true, false, false, 0, true);

    // Case 7b: Unbound fast-stroke auto-clear (150ms backstop)
    const uint64_t t6 = t5 + 1000;
    feed.Push({t6, canvasB, origB.x + 10, origB.y + 10, WM_LBUTTONDOWN});
    feed.Push({t6 + 20, canvasB, origB.x + 50, origB.y + 50, WM_LBUTTONUP});
    guide.Tick(prog, true, false, false, 0, true);
    Sleep(180);
    guide.Tick(prog, true, false, false, 0, true);

    // Case 7c: Real focus loss (when foreground != root, assumeForeground=false clears immediately)
    if (!gotForeground) {
        const uint64_t t6b = QpcNow();
        feed.Push({t6b, canvasB, origB.x + 12, origB.y + 12, WM_LBUTTONDOWN});
        feed.Push({t6b + 20, canvasB, origB.x + 42, origB.y + 42, WM_MOUSEMOVE});
        guide.Tick(prog, true, false, false, 0, true);
        guide.Tick(prog, true, false, false, 0, false); // real focus check -> clears!
    }

    // Case 2: Ctrl+W Close canvasA while active
    const uint64_t t7 = QpcNow();
    feed.Push({t7, canvasA, origA.x + 10, origA.y + 10, WM_LBUTTONDOWN});
    feed.Push({t7 + 20, canvasA, origA.x + 40, origA.y + 40, WM_MOUSEMOVE});
    guide.Tick(prog, true, false, false, 0, true);
    DestroyWindow(canvasA);
    canvasA = nullptr;
    guide.Tick(prog, true, false, false, 0, true);

    // Finish & verify JSON schema v2 has screen_reads == 0 and probe_attempts == 0
    const auto tempDir = std::filesystem::temp_directory_path() / "brushlab_phase4_guide_test";
    std::filesystem::create_directories(tempDir);
    std::filesystem::remove(tempDir / "canvas-guide.json");
    guide.Finish(tempDir.c_str());

    std::string json;
    {
        std::ifstream ifs(tempDir / "canvas-guide.json");
        json.assign((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    }
    Check(!json.empty(), "canvas-guide.json written");
    Check(json.find("\"schema\":2") != std::string::npos, "canvas-guide.json schema == 2");
    Check(json.find("\"mode\":\"internal_ack_dual_color\"") != std::string::npos, "canvas-guide.json internal_ack_dual_color");
    Check(json.find("\"screen_reads\":0") != std::string::npos, "canvas-guide.json screen_reads == 0 (zero BitBlt)");
    Check(json.find("\"probe_attempts\":0") != std::string::npos, "canvas-guide.json probe_attempts == 0");
    Check(json.find("\"strokes_completed\":3") != std::string::npos, "3 persistent strokes completed across canvasA & canvasB");
    Check(json.find("\"progressive_trims\":") != std::string::npos &&
          json.find("\"progressive_trims\":0") == std::string::npos, "Progressive trims executed (>0)");
    Check(json.find("\"aborts_cleared\":") != std::string::npos &&
          json.find("\"aborts_cleared\":0") == std::string::npos, "Interruption aborts cleared (>0)");

    std::filesystem::remove_all(tempDir);
    if (canvasA) DestroyWindow(canvasA);
    if (canvasB) DestroyWindow(canvasB);
    DestroyWindow(root);
}

// -----------------------------------------------------------------------------
// Test 5: Real VramHostEngine B1 non-dirty fast-skip + 7-case barriers EXACT(0)
// -----------------------------------------------------------------------------
struct MockPagedBlock {
    std::vector<uint8_t> raw;
    std::atomic<int> pins{0};
    std::atomic<int> pinCalls{0};
    std::atomic<int> unpinCalls{0};
};
struct MockCtrl {
    uint64_t vtable = 0;
    int32_t uses = 1;
    int32_t weaks = 1;
};
struct MockTileRecord {
    uint8_t pad[0x38]{};
    MockPagedBlock* block = nullptr;
    MockCtrl* ctrl = nullptr;
};
struct MockImage {
    uint8_t pad[0x100]{};
    MockTileRecord* trBegin = nullptr;
    MockTileRecord* trEnd = nullptr;
};
struct MockTipImage {
    uint8_t pad[0x100]{};
    MockTileRecord* trBegin = nullptr;
    MockTileRecord* trEnd = nullptr;
    int32_t w = 0, h = 0;
    std::vector<uint8_t> planes; // alpha[w*h] followed by gray[w*h]
};

struct VramMockState {
    std::unordered_map<uintptr_t, MockPagedBlock*> blocks;
    std::unordered_map<uintptr_t, MockTipImage*> tips;
};
VramMockState* gMock = nullptr;

void* MockPinForRead(void* bh, int32_t) {
    if (!bh) return nullptr;
    auto* blk = *reinterpret_cast<MockPagedBlock**>(bh);
    if (!blk) return nullptr;
    blk->pins.fetch_add(1);
    blk->pinCalls.fetch_add(1);
    return blk->raw.data();
}
void MockUnpin(void* bh) {
    if (!bh) return;
    auto* blk = *reinterpret_cast<MockPagedBlock**>(bh);
    if (!blk) return;
    blk->pins.fetch_sub(1);
    blk->unpinCalls.fetch_add(1);
}
void* MockReaderConstruct(void* r, void* img) {
    std::memset(r, 0, 0x140);
    auto* p = static_cast<uint8_t*>(r);
    std::memcpy(p + 8, &img, sizeof(img));
    return r;
}
int MockReaderBegin(void* r, int mode) {
    auto* p = static_cast<uint8_t*>(r);
    int32_t one = 1;
    std::memcpy(p + 0x10, &mode, 4);
    std::memcpy(p + 0x14, &one, 4);
    return 1;
}
int MockReaderSeek(void* r, int x, int y) {
    auto* p = static_cast<uint8_t*>(r);
    void* img = nullptr;
    std::memcpy(&img, p + 8, sizeof(img));
    auto it = gMock->tips.find(reinterpret_cast<uintptr_t>(img));
    if (it == gMock->tips.end()) return 0;
    MockTipImage* tip = it->second;
    if (x < 0 || y < 0 || x >= tip->w || y >= tip->h) return 0;
    uint8_t* cache = p + 0x38;
    const void* data = tip->planes.data();
    const int32_t zero = 0, one = 1, plane = tip->w * tip->h;
    std::memcpy(cache + 0x18, &data, sizeof(data));
    std::memcpy(cache + 0x38, &zero, 4);
    std::memcpy(cache + 0x3c, &zero, 4);
    std::memcpy(cache + 0x40, &tip->w, 4);
    std::memcpy(cache + 0x44, &tip->h, 4);
    std::memcpy(cache + 0x58, &plane, 4);
    std::memcpy(cache + 0x5c, &one, 4);
    std::memcpy(cache + 0x60, &tip->w, 4);
    std::memcpy(cache + 0x64, &one, 4);
    std::memcpy(cache + 0x68, &tip->w, 4);
    std::memcpy(cache + 0x84, &zero, 4);
    return 1;
}
void MockReaderDestroy(void*) {}
void MockRowSample(void*, uint32_t*, uint32_t*) {}

void SetupOutputReader(uint8_t r[0x140], MockImage& img, MockPagedBlock& blk, int32_t w, int32_t h, bool color, int32_t y) {
    std::memset(r, 0, 0x140);
    void* imgPtr = &img;
    const int32_t one = 1, zero = 0;
    std::memcpy(r + 8, &imgPtr, sizeof(imgPtr));
    std::memcpy(r + 0x10, &one, 4);
    std::memcpy(r + 0x14, &one, 4);
    const int32_t step = color ? 4 : 2;
    const int32_t pitch = w * step;
    void* data = blk.raw.data();
    uint8_t* cache = r + 0x38;
    std::memcpy(cache + 0x10, &zero, 4);
    std::memcpy(cache + 0x18, &data, sizeof(data));
    std::memcpy(cache + 0x38, &zero, 4);
    std::memcpy(cache + 0x3c, &zero, 4);
    std::memcpy(cache + 0x40, &w, 4);
    std::memcpy(cache + 0x44, &h, 4);
    std::memcpy(cache + 0x84, &zero, 4);
    if (color) {
        std::memcpy(cache + 0x58, &zero, 4);
        std::memcpy(cache + 0x5c, &step, 4);
        std::memcpy(cache + 0x60, &pitch, 4);
        void* rowColor = blk.raw.data() + size_t(y) * size_t(pitch);
        std::memcpy(r + 0x60, &rowColor, sizeof(rowColor));
    } else {
        std::memcpy(cache + 0x64, &step, 4);
        std::memcpy(cache + 0x68, &pitch, 4);
        void* rowAlpha = blk.raw.data() + size_t(y) * size_t(pitch);
        std::memcpy(r + 0x58, &rowAlpha, sizeof(rowAlpha));
    }
}

void TestVramB1FastSkipAndBarriers() {
    VramMockState state;
    gMock = &state;

    BrushLabVramHost::TestApi::MockHostOps ops{};
    ops.pinForRead = &MockPinForRead;
    ops.unpin = &MockUnpin;
    ops.readerConstruct = &MockReaderConstruct;
    ops.readerBegin = &MockReaderBegin;
    ops.readerSeek = &MockReaderSeek;
    ops.readerDestroy = &MockReaderDestroy;
    ops.maxSlots = 16;
    ops.displayPaceMs = 5000; // disable auto display-pace flush so we control barriers deterministically!

    Check(BrushLabVramHost::TestApi::InstallMockForTests(ops), "InstallMockForTests");
    BrushLabVramHost::TestApi::WaitForReadyForTests(5000);
    BrushLabVramHost::TestApi::ResetForTests();
    Check(BrushLabVramHost::SetEnabled(true), "Enable VramHostEngine");

    constexpr int32_t kW = 64, kH = 64;
    MockPagedBlock blkA, blkC;
    blkA.raw.assign(size_t(kW) * size_t(kH) * 2, 0);
    blkC.raw.assign(size_t(kW) * size_t(kH) * 4, 0);
    MockCtrl ctrlA{}, ctrlC{};
    MockTileRecord trA{}, trC{};
    trA.block = &blkA; trA.ctrl = &ctrlA;
    trC.block = &blkC; trC.ctrl = &ctrlC;
    MockImage imgA{}, imgC{};
    imgA.trBegin = &trA; imgA.trEnd = &trA + 1;
    imgC.trBegin = &trC; imgC.trEnd = &trC + 1;

    MockTipImage tip;
    tip.w = 32; tip.h = 32;
    tip.planes.resize(size_t(tip.w) * size_t(tip.h) * 2);
    for (size_t i = 0; i < size_t(tip.w) * size_t(tip.h); ++i) {
        tip.planes[i] = static_cast<uint8_t>(120 + (i % 100));
        tip.planes[size_t(tip.w) * size_t(tip.h) + i] = 200;
    }
    state.tips[reinterpret_cast<uintptr_t>(&tip)] = &tip;

    uint8_t srcReader[0x140]{};
    MockReaderConstruct(srcReader, &tip);
    MockReaderBegin(srcReader, 0);

    uint8_t outA[0x140]{}, outC[0x140]{};
    std::vector<uint8_t> ctx(0x300, 0);
    auto setI32 = [&](size_t off, int32_t v) { std::memcpy(ctx.data() + off, &v, 4); };
    auto setU32 = [&](size_t off, uint32_t v) { std::memcpy(ctx.data() + off, &v, 4); };
    auto setPtr = [&](size_t off, void* v) { std::memcpy(ctx.data() + off, &v, sizeof(v)); };

    setPtr(0xb8, srcReader);
    setPtr(0x148, &outA);
    setPtr(0x150, &outC);
    setI32(0x1d0, 1);
    setU32(0x1e0, 28000);
    setU32(0x1e4, 24000);
    setI32(0x1fc, tip.w);
    setI32(0x200, tip.h);
    setU32(0x22c, 0x10u);
    setU32(0x24c, 0x33); setU32(0x250, 0x66); setU32(0x254, 0x99);
    setU32(0x25c, 0xaa); setU32(0x260, 0xbb); setU32(0x264, 0xcc);

    auto submitOneDab = [&](int32_t colorR) {
        setU32(0x24c, uint32_t(colorR));
        BrushLabVramHost::OnBeforeRow(ctx.data(), 0, 31, 0);
        for (int32_t y = 0; y < 16; ++y) {
            SetupOutputReader(outA, imgA, blkA, kW, kH, false, y);
            SetupOutputReader(outC, imgC, blkC, kW, kH, true, y);
            setI32(0x20c, 0); setI32(0x210, y * 32768);
            setI32(0x214, 16384); setI32(0x218, 0);
            setI32(0x21c, 0); setI32(0x220, y * 32768);
            setI32(0x224, 16384); setI32(0x228, 0);
            Check(BrushLabVramHost::TryRow(ctx.data(), 0, 31, y, &MockRowSample), "VramHost TryRow accepted");
        }
        BrushLabVramHost::OnRegionExit();
    };

    // Dab 1 triggers first-dab bit-exact verification (auto-flushes once)
    submitOneDab(0x33);
    Check(BrushLabVramHost::GetStatus().firstDabVerified, "First dab bit-exact verified");
    Check(!BrushLabVramHost::HasDirtyTiles(), "Clean after first dab verify");
    Check(BrushLabVramHost::LastFlushQpc() > 0, "LastFlushQpc updated after first dab verify");

    // Dab 2 stays dirty in VRAM!
    submitOneDab(0x55);
    Check(BrushLabVramHost::HasDirtyTiles(), "Dab 2 stays dirty in VRAM");
    const auto stBefore = BrushLabVramHost::GetStatus();
    Check(blkA.pins.load() == 1 && blkC.pins.load() == 1, "Both dirty blocks pinned once");

    // Call B1 PinForRead on 100 unrelated blocks (tip/paper/clean tiles) -> ZERO GPU syncs!
    MockPagedBlock unrelated[4]{};
    for (int i = 0; i < 100; ++i) {
        MockPagedBlock* ptr = &unrelated[i & 3];
        void* fakeBh[2] = {ptr, nullptr};
        BrushLabVramHost::TestApi::BarrierPinForRead(fakeBh);
    }
    const auto stAfterUnrelated = BrushLabVramHost::GetStatus();
    Check(stAfterUnrelated.b1ReadFlushes == stBefore.b1ReadFlushes, "100 unrelated B1 PinForRead caused 0 B1 flushes");
    Check(stAfterUnrelated.gpuSyncFlushes == stBefore.gpuSyncFlushes, "100 unrelated B1 PinForRead caused 0 GPU syncs");
    Check(BrushLabVramHost::HasDirtyTiles(), "Dirty tiles preserved across unrelated B1 reads");

    // Call B1 PinForRead on dirty blkA -> flushes cleanly and updates LastFlushQpc!
    const uint64_t flushBeforeB1 = BrushLabVramHost::LastFlushQpc();
    void* bhA[2] = {&blkA, &ctrlA};
    BrushLabVramHost::TestApi::BarrierPinForRead(bhA);
    const auto stAfterDirtyB1 = BrushLabVramHost::GetStatus();
    Check(stAfterDirtyB1.b1ReadFlushes == stBefore.b1ReadFlushes + 1, "Dirty B1 PinForRead flushed exactly once");
    Check(!BrushLabVramHost::HasDirtyTiles(), "Dirty slots == 0 after B1 flush");
    Check(BrushLabVramHost::LastFlushQpc() >= flushBeforeB1, "LastFlushQpc advanced on B1 flush");
    Check(blkA.pins.load() == 0 && blkC.pins.load() == 0, "Pins cleanly released after B1 flush");

    // Dab 3 + StrokeEnd / SoftAbort FlushAllAndEvict -> zero dirty slots, zero active slots, zero pins!
    submitOneDab(0x77);
    Check(BrushLabVramHost::HasDirtyTiles(), "Dab 3 dirty before FlushAllAndEvict");
    BrushLabVramHost::FlushAllAndEvict();
    const auto stAfterEnd = BrushLabVramHost::GetStatus();
    Check(!BrushLabVramHost::HasDirtyTiles() && stAfterEnd.activeSlots == 0 && stAfterEnd.pinnedBlocks == 0,
          "FlushAllAndEvict leaves 0 dirty, 0 active, 0 pinned");
    Check(blkA.pins.load() == 0 && blkC.pins.load() == 0, "Balanced pins after FlushAllAndEvict");

    // Case 5 (Ctrl+S): Dab 4 + B4 Serialize on unrelated block (0 syncs) then dirty block (1 sync)
    submitOneDab(0x88);
    const auto stSerBefore = BrushLabVramHost::GetStatus();
    MockPagedBlock* unrelPtr = &unrelated[0];
    void* unrelBh[2] = {unrelPtr, nullptr};
    BrushLabVramHost::TestApi::BarrierBlockSerialize(unrelBh);
    Check(BrushLabVramHost::GetStatus().b4SerializeFlushes == stSerBefore.b4SerializeFlushes,
          "Unrelated B4 Serialize skips GPU sync");
    BrushLabVramHost::TestApi::BarrierBlockSerialize(bhA);
    Check(BrushLabVramHost::GetStatus().b4SerializeFlushes == stSerBefore.b4SerializeFlushes + 1 &&
          !BrushLabVramHost::HasDirtyTiles(),
          "Dirty B4 Serialize flushes cleanly");

    // Case 1 (Ctrl+Z Undo): Dab 5 + B2 TileRecordCopyFrom -> flushes & evicts & unpins!
    submitOneDab(0x99);
    Check(BrushLabVramHost::HasDirtyTiles(), "Dab 5 dirty before B2 Undo");
    MockTileRecord undoCopy{};
    BrushLabVramHost::TestApi::BarrierTileRecordCopyFrom(&undoCopy, &trA);
    Check(blkA.pins.load() == 0 && !BrushLabVramHost::HasDirtyTiles(), "B2 Undo flushes & unpins dirty tile");

    // Case 2 (Ctrl+W Close): Dab 6 + B3 TileRecordDtor -> discards & unpins cleanly!
    submitOneDab(0xaa);
    Check(BrushLabVramHost::HasDirtyTiles(), "Dab 6 dirty before B3 Close dtor");
    BrushLabVramHost::TestApi::BarrierTileRecordLifecycle(&trA, false);
    BrushLabVramHost::TestApi::BarrierTileRecordLifecycle(&trC, false);
    Check(blkA.pins.load() == 0 && blkC.pins.load() == 0 && !BrushLabVramHost::HasDirtyTiles(),
          "B3 Close lifecycle evicts & unpins cleanly");

    BrushLabVramHost::SetEnabled(false);
    gMock = nullptr;
}

// -----------------------------------------------------------------------------
// Test 6: WindowScope Ghost classification & KeepAlive PeekMessageW non-reentrancy
// -----------------------------------------------------------------------------
void TestGhostWindowHelpersAndKeepAlive() {
    Check(BrushLabInput::IsGhostWindowClass(L"Ghost"), "IsGhostWindowClass accepts L\"Ghost\"");
    Check(!BrushLabInput::IsGhostWindowClass(L"Ghost2"), "IsGhostWindowClass rejects L\"Ghost2\"");
    Check(!BrushLabInput::IsGhostWindowClass(L"Notepad"), "IsGhostWindowClass rejects L\"Notepad\"");
    Check(!BrushLabInput::IsGhostWindowClass(nullptr), "IsGhostWindowClass rejects nullptr");

    // Verify PeekMessageW(..., 0, 0, PM_NOREMOVE | PM_NOYIELD | PM_QS_INPUT):
    // 1. Preserves GetLastError()
    // 2. Does NOT dequeue posted messages or mouse messages
    // 3. Does NOT dispatch inter-thread SendMessage (zero WndProc reentrancy)
    // 4. Resets win32k pti->timeLastRead so IsHungAppWindow() stays FALSE past 5s!
    static std::atomic<int> sendReentered{0};
    sendReentered.store(0);
    auto keepAliveWndProc = [](HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) -> LRESULT {
        if (msg == WM_APP + 99) {
            sendReentered.fetch_add(1, std::memory_order_relaxed);
            return 77;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    };
    WNDCLASSW kwc{};
    kwc.lpfnWndProc = keepAliveWndProc;
    kwc.hInstance = GetModuleHandleW(nullptr);
    kwc.lpszClassName = L"BrushLabPhase4KeepAliveWnd";
    RegisterClassW(&kwc);
    HWND kw = CreateWindowExW(0, kwc.lpszClassName, L"KeepAliveCheck", WS_OVERLAPPEDWINDOW,
                              -32000, -32000, 120, 120, nullptr, nullptr, kwc.hInstance, nullptr);
    Check(kw != nullptr, "Created KeepAlive test window");
    ShowWindow(kw, SW_SHOWNOACTIVATE);
    MSG drain{};
    while (PeekMessageW(&drain, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&drain);

    PostThreadMessageW(GetCurrentThreadId(), WM_APP + 42, 0x1234, 0x5678);
    PostMessageW(kw, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(12, 34));
    std::atomic<bool> hungAfter5500{true};
    std::atomic<bool> sendTimedOut{false};
    std::thread hungProbe([&]() {
        Sleep(300);
        DWORD_PTR res = 0;
        if (!SendMessageTimeoutW(kw, WM_APP + 99, 0, 0, SMTO_NORMAL, 200, &res)) {
            sendTimedOut.store(true, std::memory_order_release);
        }
        Sleep(5200); // > 5.0s HungAppTimeout
        hungAfter5500.store(IsHungAppWindow(kw) != FALSE, std::memory_order_release);
    });

    SetLastError(12345);
    const ULONGLONG loopEnd = GetTickCount64() + 5900;
    bool lastErrorPreserved = true;
    while (GetTickCount64() < loopEnd) {
        SetLastError(12345);
        const DWORD saved = GetLastError();
        MSG dummy{};
        PeekMessageW(&dummy, nullptr, 0, 0, PM_NOREMOVE | PM_NOYIELD | PM_QS_INPUT);
        SetLastError(saved);
        if (GetLastError() != 12345) lastErrorPreserved = false;
        Sleep(50);
    }
    hungProbe.join();

    Check(lastErrorPreserved, "KeepAlive PeekMessageW(0,0,PM_QS_INPUT) preserves GetLastError");
    Check(sendReentered.load() == 0 && sendTimedOut.load(),
          "KeepAlive PeekMessageW(0,0,PM_QS_INPUT) has zero inter-thread SendMessage reentrancy");
    Check(!hungAfter5500.load(),
          "KeepAlive PeekMessageW(0,0,PM_QS_INPUT) keeps IsHungAppWindow() == FALSE past 5.5s");
    MSG queued{};
    const BOOL foundApp = PeekMessageW(&queued, nullptr, WM_APP + 42, WM_APP + 42, PM_REMOVE);
    Check(foundApp != FALSE && queued.wParam == 0x1234 && queued.lParam == 0x5678,
          "KeepAlive PeekMessageW(0,0,PM_QS_INPUT) does not dequeue posted thread messages");
    MSG queuedMouse{};
    const BOOL foundMouse = PeekMessageW(&queuedMouse, kw, WM_MOUSEMOVE, WM_MOUSEMOVE, PM_REMOVE);
    Check(foundMouse != FALSE && queuedMouse.wParam == MK_LBUTTON,
          "KeepAlive PeekMessageW(0,0,PM_QS_INPUT) does not dequeue window mouse messages");
    while (PeekMessageW(&drain, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&drain);
    DestroyWindow(kw);
}

// -----------------------------------------------------------------------------
// Test 7: Real-Pen Pressure-Aware & Eraser Dual-Feed LiveCanvasGuide (T2.6 + T3.8)
// -----------------------------------------------------------------------------
void TestPenPressureAndEraserGuide() {
    using namespace BrushLabGuide;
    RegisterTestClasses();
    HINSTANCE inst = GetModuleHandleW(nullptr);
    HWND root = CreateWindowExW(0, kRootClass, L"Phase4PenGuideRoot",
                                WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                120, 120, 420, 420, nullptr, nullptr, inst, nullptr);
    HWND canvas = CreateWindowExW(0, kCanvasClass, L"", WS_CHILD | WS_VISIBLE,
                                  10, 10, 320, 320, root, nullptr, inst, nullptr);
    Check(root != nullptr && canvas != nullptr, "Created pen guide test root + canvas");

    // 7A. Direct CanvasSurface pressure-aware stroke & eraser ink + backend check
    {
        RECT client{};
        GetClientRect(canvas, &client);
        StrokeKey view{reinterpret_cast<uintptr_t>(root), 2, 2, 0};
        CanvasSurface surface(canvas, client, view);
        Check(surface.Backend() != RenderBackend::None, "CanvasSurface reports active DComp backend (HW or WARP)");
        Check(std::strcmp(surface.BackendName(), "dcomp_hw") == 0 ||
              std::strcmp(surface.BackendName(), "dcomp_warp") == 0,
              "CanvasSurface BackendName is dcomp_hw or dcomp_warp");

        // Single pressure dot then variable-pressure pen stroke (light -> peak -> taper)
        StrokeKey penKey{view.root, 2, 2, 1};
        Check(surface.Begin(penKey, Point{1, 30, 30, 64, kGuideFlagPen}, DualColorPenInk), "Begin pressure pen stroke");
        Check(surface.Present() == S_OK, "Present initial pressure dot S_OK");
        Check(surface.Move(penKey, Point{2, 90, 60, 400, kGuideFlagPen}), "Move pen pressure=400");
        Check(surface.Move(penKey, Point{3, 180, 120, 1024, kGuideFlagPen}), "Move pen pressure=1024");
        Check(surface.Release(penKey, Point{4, 240, 170, 180, kGuideFlagPen}), "Release pen pressure=180");
        Check(surface.Present() == S_OK, "Present variable-pressure pen stroke S_OK");
        Check(surface.NativePresentedThrough(penKey, 2), "Progressive retract pressure stroke through 2");
        Check(surface.Present() == S_OK, "Present trimmed pressure stroke S_OK");
        Check(surface.NativePresentedThrough(penKey, 4), "Final retract completes pressure stroke");
        Check(!surface.HasActiveStrokes(), "Zero active strokes after pen handoff");

        // Eraser stroke with rose-crimson ink
        StrokeKey eraserKey{view.root, 2, 2, 2};
        Check(surface.Begin(eraserKey, Point{1, 50, 200, 700, uint8_t(kGuideFlagPen | kGuideFlagEraser)}, DualColorEraserInk),
              "Begin eraser stroke");
        Check(surface.Move(eraserKey, Point{2, 160, 220, 900, uint8_t(kGuideFlagPen | kGuideFlagEraser)}),
              "Move eraser stroke");
        Check(surface.Present() == S_OK, "Present eraser stroke S_OK");
        surface.CancelAll();
        Check(surface.Present() == S_OK, "Present cleared eraser surface S_OK");
        surface.Detach();
    }

    // 7B. Dual-feed (mouseFeed + penFeed) LiveCanvasGuide QPC merge, progressive ACK & JSON
    {
        GuideFeed mouseFeed;
        GuideFeed penFeed;
        ConsumeProgress prog;
        LiveCanvasGuide guide;
        guide.ArmPersistent(mouseFeed, root, nullptr, GetCurrentThreadId(), 88, QpcFreq(), &penFeed);

        POINT orig{};
        ClientToScreen(canvas, &orig);
        const uint64_t t0 = QpcNow();

        // Stroke 1: Mouse stroke on mouseFeed
        mouseFeed.Push({t0, canvas, orig.x + 20, orig.y + 20, WM_LBUTTONDOWN, 0, 0});
        mouseFeed.Push({t0 + 10, canvas, orig.x + 80, orig.y + 40, WM_MOUSEMOVE, 0, 0});
        mouseFeed.Push({t0 + 20, canvas, orig.x + 120, orig.y + 60, WM_LBUTTONUP, 0, 0});
        prog.PublishProgress(canvas, t0, t0 + 20, true);
        guide.Tick(prog, true, false, false, t0 + 25, true);
        Check(!guide.IsStrokeActive(), "Mouse stroke completed cleanly");

        // Stroke 2: Stylus pen stroke with coalesced history on penFeed
        const uint64_t t1 = t0 + 1000;
        penFeed.Push({t1, canvas, orig.x + 30, orig.y + 100, WM_LBUTTONDOWN, 120, kGuideFlagPen});
        penFeed.Push({t1 + 1, canvas, orig.x + 70, orig.y + 115, WM_MOUSEMOVE, 480, kGuideFlagPen});
        penFeed.Push({t1 + 2, canvas, orig.x + 130, orig.y + 140, WM_MOUSEMOVE, 960, kGuideFlagPen});
        guide.Tick(prog, true, false, false, 0, true);
        Check(guide.IsStrokeActive(), "Pen stroke active during draw");

        // Progressive ACK through t1+1 while drawing
        prog.PublishProgress(canvas, t1, t1 + 1, false);
        guide.Tick(prog, true, false, false, t1 + 1, true);
        Check(guide.IsStrokeActive(), "Pen stroke stays active after partial progressive retract");

        // Pen UP + VRAM flush ACK
        penFeed.Push({t1 + 3, canvas, orig.x + 190, orig.y + 170, WM_LBUTTONUP, 200, kGuideFlagPen});
        prog.PublishProgress(canvas, t1, t1 + 3, true);
        guide.Tick(prog, true, false, false, t1 + 5, true);
        Check(!guide.IsStrokeActive(), "Pen stroke completed on post-dispatch UP ACK");

        // Stroke 3: Stylus eraser stroke on penFeed
        const uint64_t t2 = t1 + 1000;
        const uint8_t eraserFlags = uint8_t(kGuideFlagPen | kGuideFlagEraser);
        penFeed.Push({t2, canvas, orig.x + 40, orig.y + 200, WM_LBUTTONDOWN, 600, eraserFlags});
        penFeed.Push({t2 + 1, canvas, orig.x + 140, orig.y + 210, WM_MOUSEMOVE, 850, eraserFlags});
        penFeed.Push({t2 + 2, canvas, orig.x + 210, orig.y + 220, WM_LBUTTONUP, 100, eraserFlags});
        prog.PublishProgress(canvas, t2, t2 + 2, true);
        guide.Tick(prog, true, false, false, t2 + 5, true);
        Check(!guide.IsStrokeActive(), "Eraser stroke completed cleanly");

        // 7C: Race-free stroke-scoped abort (non-brush demotion BEFORE worker pops WM_LBUTTONDOWN)
        const uint64_t t3 = t2 + 1000;
        mouseFeed.Push({t3, canvas, orig.x + 50, orig.y + 50, WM_LBUTTONDOWN, 0, 0});
        mouseFeed.Push({t3 + 10, canvas, orig.x + 120, orig.y + 80, WM_MOUSEMOVE, 0, 0});
        prog.PublishAbort(t3); // demoted non-brush stroke at t3 before Tick()!
        guide.Tick(prog, true, false, false, 0, true);
        Check(!guide.IsStrokeActive(), "Demoted non-brush WM_LBUTTONDOWN <= abortUpToQpc never activates guide");
        mouseFeed.Push({t3 + 20, canvas, orig.x + 180, orig.y + 110, WM_MOUSEMOVE, 0, 0});
        mouseFeed.Push({t3 + 30, canvas, orig.x + 200, orig.y + 120, WM_LBUTTONUP, 0, 0});
        guide.Tick(prog, true, false, false, 0, true);
        Check(!guide.IsStrokeActive(), "Remaining moves/UP of demoted non-brush stroke stay suppressed");
        // Subsequent brush stroke (> t3) renders normally!
        const uint64_t t4 = t3 + 100;
        mouseFeed.Push({t4, canvas, orig.x + 60, orig.y + 60, WM_LBUTTONDOWN, 0, 0});
        mouseFeed.Push({t4 + 10, canvas, orig.x + 110, orig.y + 90, WM_MOUSEMOVE, 0, 0});
        guide.Tick(prog, true, false, false, 0, true);
        Check(guide.IsStrokeActive(), "Subsequent brush stroke (> abortUpToQpc) activates guide normally");
        mouseFeed.Push({t4 + 20, canvas, orig.x + 150, orig.y + 110, WM_LBUTTONUP, 0, 0});
        prog.PublishProgress(canvas, t4, t4 + 20, true);
        guide.Tick(prog, true, false, false, t4 + 25, true);
        Check(!guide.IsStrokeActive(), "Subsequent brush stroke completes cleanly");

        const auto tempDir = std::filesystem::temp_directory_path() / "brushlab_phase4_pen_guide_test";
        std::filesystem::create_directories(tempDir);
        std::filesystem::remove(tempDir / "canvas-guide.json");
        guide.Finish(tempDir.c_str());

        std::string json;
        {
            std::ifstream ifs(tempDir / "canvas-guide.json");
            json.assign((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        }
        Check(json.find("\"strokes_completed\":4") != std::string::npos, "Dual-feed guide completed 4 strokes (2 mouse + 2 pen, 1 demoted suppressed)");
        Check(json.find("\"pen_strokes_completed\":2") != std::string::npos, "Dual-feed guide recorded 2 pen strokes");
        Check(json.find("\"eraser_strokes_completed\":1") != std::string::npos, "Dual-feed guide recorded 1 eraser stroke");
        Check(json.find("\"backend\":\"dcomp_") != std::string::npos, "Dual-feed guide recorded DirectComposition backend");
        std::filesystem::remove_all(tempDir);
    }

    DestroyWindow(canvas);
    DestroyWindow(root);
}

// -----------------------------------------------------------------------------
// Test 8: Catchup-Pressure / Lag Visibility Gate (suppress low-lag strokes)
// -----------------------------------------------------------------------------
void TestCatchupVisibilityGate() {
    using namespace BrushLabGuide;
    const CatchupVisibilityPolicy pol{};

    // 8A. Pure EvaluateCatchupVisibility truth table
    Check(!EvaluateCatchupVisibility({false, 0, 200.0, 300.0f}, pol), "0 pending points -> hidden");
    Check(!EvaluateCatchupVisibility({true, 0, 200.0, 300.0f}, pol), "0 pending points hides visible guide");
    Check(!EvaluateCatchupVisibility({false, 8, 25.0, 120.0f}, pol), "Smooth low-lag stroke (25ms) suppressed");
    Check(!EvaluateCatchupVisibility({false, 10, 60.0, 220.0f}, pol), "Fast short-lag flick (60ms < 75ms) suppressed");
    Check(!EvaluateCatchupVisibility({false, 6, 250.0, 28.0f}, pol), "Slow tiny detail (28dip < 48dip) suppressed");
    Check(!EvaluateCatchupVisibility({false, 3, 150.0, 100.0f}, pol), "Too few pending points (3 < 4) suppressed");
    Check(EvaluateCatchupVisibility({false, 4, 115.0, 52.0f}, pol), "Standard lag threshold reveals guide");
    Check(EvaluateCatchupVisibility({false, 5, 80.0, 175.0f}, pol), "Heavy-backlog burst threshold reveals guide");
    Check(EvaluateCatchupVisibility({true, 2, 45.0, 22.0f}, pol), "Hysteresis holds visible during mid catchup");
    Check(EvaluateCatchupVisibility({true, 3, 15.0, 40.0f}, pol), "Hysteresis holds visible when tail arc still large");
    Check(EvaluateCatchupVisibility({true, 2, 60.0, 8.0f}, pol), "Hysteresis holds visible when lag still high");
    Check(!EvaluateCatchupVisibility({true, 2, 18.0, 10.0f}, pol), "Hysteresis hides cleanly once age<=25ms and arc<=14dip");

    // 8B. Real LiveCanvasGuide persistent session with DirectComposition CanvasSurface
    RegisterTestClasses();
    HINSTANCE inst = GetModuleHandleW(nullptr);
    HWND root = CreateWindowExW(0, kRootClass, L"Phase4LagGateRoot",
                                WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                100, 100, 520, 520, nullptr, nullptr, inst, nullptr);
    HWND canvas = CreateWindowExW(0, kCanvasClass, L"", WS_CHILD | WS_VISIBLE,
                                  10, 10, 440, 440, root, nullptr, inst, nullptr);
    Check(root != nullptr && canvas != nullptr, "Created lag-gate test root + canvas");

    POINT orig{};
    ClientToScreen(canvas, &orig);
    const UINT dpi = GetDpiForWindow(canvas);
    const auto dipToPx = [&](int dip) -> LONG {
        return static_cast<LONG>((dip * static_cast<int>(dpi ? dpi : 96u) + 95) / 96);
    };
    const uint64_t freq = QpcFreq();
    const auto msToTicks = [&](uint64_t ms) -> uint64_t {
        return (freq * ms) / 1000ULL;
    };

    GuideFeed feed;
    GuideFeed penFeed;
    ConsumeProgress prog;
    LiveCanvasGuide guide;
    guide.ArmPersistent(feed, root, nullptr, GetCurrentThreadId(), 99, freq, &penFeed);

    // Case 1: Smooth low-lag stroke -> 0 frames presented, suppressed cleanly
    {
        const uint64_t t0 = QpcNow();
        feed.Push({t0, canvas, orig.x + dipToPx(10), orig.y + dipToPx(10), WM_LBUTTONDOWN});
        feed.Push({t0 + msToTicks(4), canvas, orig.x + dipToPx(40), orig.y + dipToPx(15), WM_MOUSEMOVE});
        feed.Push({t0 + msToTicks(8), canvas, orig.x + dipToPx(80), orig.y + dipToPx(20), WM_MOUSEMOVE});
        feed.Push({t0 + msToTicks(12), canvas, orig.x + dipToPx(120), orig.y + dipToPx(25), WM_MOUSEMOVE});
        guide.Tick(prog, true, false, false, 0, true);
        Check(guide.IsStrokeActive() && !guide.IsStrokeVisible(), "Smooth stroke stays hidden while drawing");
        Check(guide.FramesPresented() == 0, "Smooth stroke presents 0 DComp frames");

        feed.Push({t0 + msToTicks(16), canvas, orig.x + dipToPx(160), orig.y + dipToPx(30), WM_LBUTTONUP});
        prog.PublishProgress(canvas, t0, t0 + msToTicks(16), true);
        guide.Tick(prog, true, false, false, t0 + msToTicks(18), true);
        Check(!guide.IsStrokeActive() && !guide.IsStrokeVisible(), "Smooth stroke completes invisibly");
        Check(guide.FramesPresented() == 0 && guide.StrokesShown() == 0 && guide.StrokesSuppressedLowLag() == 1,
              "Smooth stroke counted as suppressed low-lag with 0 frames");
    }

    // Case 2: Slow tiny detail stroke (high age 200ms, tiny arc 16dip) -> stays hidden
    {
        const uint64_t now = QpcNow();
        const uint64_t t0 = now - msToTicks(200);
        feed.Push({t0, canvas, orig.x + dipToPx(30), orig.y + dipToPx(50), WM_LBUTTONDOWN});
        feed.Push({t0 + msToTicks(10), canvas, orig.x + dipToPx(34), orig.y + dipToPx(50), WM_MOUSEMOVE});
        feed.Push({t0 + msToTicks(20), canvas, orig.x + dipToPx(38), orig.y + dipToPx(50), WM_MOUSEMOVE});
        feed.Push({t0 + msToTicks(30), canvas, orig.x + dipToPx(42), orig.y + dipToPx(50), WM_MOUSEMOVE});
        feed.Push({t0 + msToTicks(40), canvas, orig.x + dipToPx(46), orig.y + dipToPx(50), WM_MOUSEMOVE});
        guide.Tick(prog, true, false, false, 0, true);
        Check(guide.IsStrokeActive() && !guide.IsStrokeVisible() && guide.FramesPresented() == 0,
              "Tiny detail stroke stays suppressed even with 200ms lag");

        feed.Push({t0 + msToTicks(50), canvas, orig.x + dipToPx(46), orig.y + dipToPx(50), WM_LBUTTONUP});
        prog.PublishProgress(canvas, t0, t0 + msToTicks(50), true);
        guide.Tick(prog, true, false, false, now, true);
        Check(!guide.IsStrokeActive() && guide.StrokesSuppressedLowLag() == 2 && guide.FramesPresented() == 0,
              "Tiny detail stroke completed with 0 frames");
    }

    // Case 3: Genuine lagging stroke (standard >=110ms & >=48dip) -> shows, retracts, clears
    {
        const uint64_t now = QpcNow();
        const uint64_t t0 = now - msToTicks(150);
        feed.Push({t0, canvas, orig.x + dipToPx(20), orig.y + dipToPx(90), WM_LBUTTONDOWN});
        feed.Push({t0 + msToTicks(10), canvas, orig.x + dipToPx(50), orig.y + dipToPx(90), WM_MOUSEMOVE});
        feed.Push({t0 + msToTicks(20), canvas, orig.x + dipToPx(80), orig.y + dipToPx(90), WM_MOUSEMOVE});
        feed.Push({t0 + msToTicks(30), canvas, orig.x + dipToPx(110), orig.y + dipToPx(90), WM_MOUSEMOVE});
        feed.Push({t0 + msToTicks(40), canvas, orig.x + dipToPx(140), orig.y + dipToPx(90), WM_MOUSEMOVE});
        guide.Tick(prog, true, false, false, 0, true);
        Check(guide.IsStrokeActive() && guide.IsStrokeVisible(), "Lagging stroke materializes guide overlay");
        Check(guide.FramesPresented() > 0 && guide.StrokesShown() == 1, "Lagging stroke presents and increments strokesShown");

        // Partial ACK through point 3: remaining points 4..5 still ~110ms old & 60dip -> hysteresis keeps visible
        prog.PublishProgress(canvas, t0, t0 + msToTicks(20), false);
        guide.Tick(prog, true, false, false, t0 + msToTicks(20), true);
        Check(guide.IsStrokeActive() && guide.IsStrokeVisible(), "Hysteresis keeps lagging stroke visible during partial retract");

        feed.Push({t0 + msToTicks(50), canvas, orig.x + dipToPx(170), orig.y + dipToPx(90), WM_LBUTTONUP});
        prog.PublishProgress(canvas, t0, t0 + msToTicks(50), true);
        guide.Tick(prog, true, false, false, now, true);
        Check(!guide.IsStrokeActive() && !guide.IsStrokeVisible(), "Lagging stroke clears cleanly upon completion");
    }

    // Case 4: Mid-stroke catchup -> hide -> re-lag in SAME stroke -> re-materialize cleanly
    {
        const uint64_t now = QpcNow();
        const uint64_t t0 = now - msToTicks(160);
        feed.Push({t0, canvas, orig.x + dipToPx(20), orig.y + dipToPx(140), WM_LBUTTONDOWN});
        feed.Push({t0 + msToTicks(10), canvas, orig.x + dipToPx(50), orig.y + dipToPx(140), WM_MOUSEMOVE});
        feed.Push({t0 + msToTicks(20), canvas, orig.x + dipToPx(80), orig.y + dipToPx(140), WM_MOUSEMOVE});
        feed.Push({t0 + msToTicks(30), canvas, orig.x + dipToPx(110), orig.y + dipToPx(140), WM_MOUSEMOVE});
        feed.Push({t0 + msToTicks(40), canvas, orig.x + dipToPx(140), orig.y + dipToPx(140), WM_MOUSEMOVE});
        guide.Tick(prog, true, false, false, 0, true);
        Check(guide.IsStrokeVisible() && guide.StrokesShown() == 2, "Mid-stroke lag phase 1 shows guide");

        // CSP catches up completely through point 5 -> hides mid-stroke while remaining active!
        prog.PublishProgress(canvas, t0, t0 + msToTicks(40), false);
        guide.Tick(prog, true, false, false, t0 + msToTicks(40), true);
        Check(guide.IsStrokeActive() && !guide.IsStrokeVisible(), "Mid-stroke catchup hides guide cleanly while stroke active");

        // Same stroke hits heavy area again -> re-materializes with fresh strokeId_ anchored at presentedSeq_
        const uint64_t now2 = QpcNow();
        const uint64_t tLag2 = now2 - msToTicks(150);
        const uint64_t tBase = (tLag2 > t0 + msToTicks(45)) ? tLag2 : (t0 + msToTicks(50));
        feed.Push({tBase, canvas, orig.x + dipToPx(170), orig.y + dipToPx(140), WM_MOUSEMOVE});
        feed.Push({tBase + msToTicks(5), canvas, orig.x + dipToPx(200), orig.y + dipToPx(140), WM_MOUSEMOVE});
        feed.Push({tBase + msToTicks(10), canvas, orig.x + dipToPx(230), orig.y + dipToPx(140), WM_MOUSEMOVE});
        feed.Push({tBase + msToTicks(15), canvas, orig.x + dipToPx(260), orig.y + dipToPx(140), WM_MOUSEMOVE});
        guide.Tick(prog, true, false, false, 0, true);
        Check(guide.IsStrokeActive() && guide.IsStrokeVisible(), "Mid-stroke re-lag re-materializes cleanly on fresh strokeId");
        Check(guide.StrokesShown() == 2, "Re-materialized same stroke does not double-count strokesShown");

        feed.Push({tBase + msToTicks(20), canvas, orig.x + dipToPx(280), orig.y + dipToPx(140), WM_LBUTTONUP});
        prog.PublishProgress(canvas, t0, tBase + msToTicks(20), true);
        guide.Tick(prog, true, false, false, QpcNow(), true);
        Check(!guide.IsStrokeActive() && !guide.IsStrokeVisible(), "Re-materialized stroke completes and clears cleanly");
    }

    // Case 5: Heavy-backlog fast sweep (burst >=75ms & >=160dip, below 110ms standard) -> shows promptly
    {
        const uint64_t now = QpcNow();
        const uint64_t t0 = now - msToTicks(90);
        feed.Push({t0, canvas, orig.x + dipToPx(20), orig.y + dipToPx(190), WM_LBUTTONDOWN});
        feed.Push({t0 + msToTicks(2), canvas, orig.x + dipToPx(65), orig.y + dipToPx(190), WM_MOUSEMOVE});
        feed.Push({t0 + msToTicks(4), canvas, orig.x + dipToPx(110), orig.y + dipToPx(190), WM_MOUSEMOVE});
        feed.Push({t0 + msToTicks(6), canvas, orig.x + dipToPx(155), orig.y + dipToPx(190), WM_MOUSEMOVE});
        feed.Push({t0 + msToTicks(8), canvas, orig.x + dipToPx(200), orig.y + dipToPx(190), WM_MOUSEMOVE});
        feed.Push({t0 + msToTicks(10), canvas, orig.x + dipToPx(245), orig.y + dipToPx(190), WM_MOUSEMOVE});
        guide.Tick(prog, true, false, false, 0, true);
        Check(guide.IsStrokeVisible() && guide.StrokesShown() == 3, "Heavy-backlog burst (90ms, 225dip) reveals guide promptly");

        feed.Push({t0 + msToTicks(12), canvas, orig.x + dipToPx(260), orig.y + dipToPx(190), WM_LBUTTONUP});
        prog.PublishProgress(canvas, t0, t0 + msToTicks(12), true);
        guide.Tick(prog, true, false, false, QpcNow(), true);
        Check(!guide.IsStrokeActive() && !guide.IsStrokeVisible(), "Burst stroke clears cleanly on completion");
    }

    // Case 6: Post-release catchup (pen lifted while CSP still lagging) -> shows until final ACK
    {
        const uint64_t now = QpcNow();
        const uint64_t t0 = now - msToTicks(140);
        feed.Push({t0, canvas, orig.x + dipToPx(20), orig.y + dipToPx(240), WM_LBUTTONDOWN});
        feed.Push({t0 + msToTicks(5), canvas, orig.x + dipToPx(55), orig.y + dipToPx(240), WM_MOUSEMOVE});
        feed.Push({t0 + msToTicks(10), canvas, orig.x + dipToPx(90), orig.y + dipToPx(240), WM_MOUSEMOVE});
        feed.Push({t0 + msToTicks(15), canvas, orig.x + dipToPx(125), orig.y + dipToPx(240), WM_MOUSEMOVE});
        feed.Push({t0 + msToTicks(20), canvas, orig.x + dipToPx(160), orig.y + dipToPx(240), WM_LBUTTONUP});
        prog.PublishProgress(canvas, t0, t0, false); // bound on DOWN, still chewing dabs
        guide.Tick(prog, true, false, false, 0, true);
        Check(guide.IsStrokeActive() && guide.IsStrokeVisible() && guide.StrokesShown() == 4,
              "Post-release lagging stroke materializes with Release state intact");

        prog.PublishProgress(canvas, t0, t0 + msToTicks(20), true);
        guide.Tick(prog, true, false, false, QpcNow(), true);
        Check(!guide.IsStrokeActive() && !guide.IsStrokeVisible(), "Post-release stroke clears cleanly on final ACK");
    }

    // Case 7 (Stylus Regression): Smooth fast pen stroke on penFeed with vramDirty=true
    // (100ms VRAM pace backstop unflushed, vramLastFlushQpc < t0) and real-time PublishProgress
    // MUST stay suppressed (0 frames presented) even past 75ms/160dip AND must ignore stray
    // Wintab-synthesized mouse events + mouseFeed.Abort()!
    {
        const uint64_t framesBefore = guide.FramesPresented();
        const uint64_t shownBefore = guide.StrokesShown();
        const uint64_t suppBefore = guide.StrokesSuppressedLowLag();
        const uint64_t now = QpcNow();
        const uint64_t t0 = now - msToTicks(95); // > 75ms burst threshold!
        const uint64_t staleVramFlush = t0 - msToTicks(20);
        penFeed.Push({t0, canvas, orig.x + dipToPx(20), orig.y + dipToPx(290), WM_LBUTTONDOWN, 400, kGuideFlagPen});
        penFeed.Push({t0 + msToTicks(15), canvas, orig.x + dipToPx(80), orig.y + dipToPx(290), WM_MOUSEMOVE, 500, kGuideFlagPen});
        penFeed.Push({t0 + msToTicks(30), canvas, orig.x + dipToPx(140), orig.y + dipToPx(290), WM_MOUSEMOVE, 600, kGuideFlagPen});
        penFeed.Push({t0 + msToTicks(45), canvas, orig.x + dipToPx(200), orig.y + dipToPx(290), WM_MOUSEMOVE, 700, kGuideFlagPen});
        penFeed.Push({t0 + msToTicks(60), canvas, orig.x + dipToPx(260), orig.y + dipToPx(290), WM_MOUSEMOVE, 800, kGuideFlagPen});
        // Real-time CSP consumption ACK through the latest pen point while vramDirty=true!
        prog.PublishProgress(canvas, t0, t0 + msToTicks(60), false);
        guide.Tick(prog, true, false, true /*vramDirty*/, staleVramFlush, true);
        Check(guide.IsStrokeActive() && !guide.IsStrokeVisible(),
              "Smooth zero-lag pen stroke stays hidden even when vramDirty=true past 75ms/240dip");
        Check(guide.FramesPresented() == framesBefore && guide.StrokesShown() == shownBefore,
              "Smooth zero-lag pen stroke presents 0 DComp frames");

        // Stray Wintab-synthesized mouse DOWN/MOVE/UP + mouseFeed.Abort() must NOT hijack or abort active pen stroke!
        feed.Push({t0 + msToTicks(62), canvas, orig.x + dipToPx(260), orig.y + dipToPx(290), WM_LBUTTONDOWN, 0, 0});
        feed.Push({t0 + msToTicks(64), canvas, orig.x + dipToPx(270), orig.y + dipToPx(290), WM_MOUSEMOVE, 0, 0});
        feed.Push({t0 + msToTicks(66), canvas, orig.x + dipToPx(275), orig.y + dipToPx(290), WM_LBUTTONUP, 0, 0});
        feed.Abort(t0 + msToTicks(67));
        guide.Tick(prog, true, false, true /*vramDirty*/, staleVramFlush, true);
        Check(guide.IsStrokeActive() && !guide.IsStrokeVisible() && guide.FramesPresented() == framesBefore,
              "Stray Wintab mouse events & mouseFeed.Abort() neither hijack nor abort active pen stroke");

        // Pen UP + instant VRAM flush completes stroke invisibly!
        penFeed.Push({t0 + msToTicks(80), canvas, orig.x + dipToPx(300), orig.y + dipToPx(290), WM_LBUTTONUP, 0, kGuideFlagPen});
        prog.PublishProgress(canvas, t0, t0 + msToTicks(80), true);
        guide.Tick(prog, true, false, false /*vramFlushed*/, QpcNow(), true);
        Check(!guide.IsStrokeActive() && !guide.IsStrokeVisible(),
              "Smooth zero-lag pen stroke completes invisibly on pen UP + VRAM flush");
        Check(guide.FramesPresented() == framesBefore && guide.StrokesShown() == shownBefore &&
              guide.StrokesSuppressedLowLag() == suppBefore + 1,
              "Smooth zero-lag pen stroke counted as suppressed low-lag with 0 frames");
    }

    // Case 8 (Stylus Regression): Genuinely lagging heavy-brush pen stroke on penFeed -> shows, retracts behind VRAM, clears
    {
        const uint64_t shownBefore = guide.StrokesShown();
        const uint64_t now = QpcNow();
        const uint64_t t0 = now - msToTicks(150);
        const uint64_t staleVramFlush = t0 - msToTicks(20);
        penFeed.Push({t0, canvas, orig.x + dipToPx(20), orig.y + dipToPx(330), WM_LBUTTONDOWN, 450, kGuideFlagPen});
        penFeed.Push({t0 + msToTicks(10), canvas, orig.x + dipToPx(70), orig.y + dipToPx(330), WM_MOUSEMOVE, 550, kGuideFlagPen});
        penFeed.Push({t0 + msToTicks(20), canvas, orig.x + dipToPx(120), orig.y + dipToPx(330), WM_MOUSEMOVE, 650, kGuideFlagPen});
        penFeed.Push({t0 + msToTicks(30), canvas, orig.x + dipToPx(170), orig.y + dipToPx(330), WM_MOUSEMOVE, 750, kGuideFlagPen});
        penFeed.Push({t0 + msToTicks(40), canvas, orig.x + dipToPx(220), orig.y + dipToPx(330), WM_MOUSEMOVE, 850, kGuideFlagPen});
        // CSP stuck on point 0 only!
        prog.PublishProgress(canvas, t0, t0, false);
        guide.Tick(prog, true, false, true /*vramDirty*/, staleVramFlush, true);
        Check(guide.IsStrokeActive() && guide.IsStrokeVisible() && guide.StrokesShown() == shownBefore + 1,
              "Genuinely lagging heavy-brush pen stroke reveals guide promptly");

        // Once visible, VRAM-unflushed tiles MUST keep guide visible until VRAM flushes.
        penFeed.Push({t0 + msToTicks(50), canvas, orig.x + dipToPx(260), orig.y + dipToPx(330), WM_LBUTTONUP, 0, kGuideFlagPen});
        prog.PublishProgress(canvas, t0, t0 + msToTicks(50), true);
        guide.Tick(prog, true, false, true /*vramDirty*/, staleVramFlush, true);
        Check(guide.IsStrokeActive() && guide.IsStrokeVisible(),
              "Visible lagging pen guide waits for VRAM flush before retiring");

        guide.Tick(prog, true, false, false /*vramFlushed*/, QpcNow(), true);
        Check(!guide.IsStrokeActive() && !guide.IsStrokeVisible(),
              "Visible lagging pen guide clears cleanly once VRAM flushes");
    }

    const auto tempDir = std::filesystem::temp_directory_path() / "brushlab_phase4_laggate_test";
    std::filesystem::create_directories(tempDir);
    std::filesystem::remove(tempDir / "canvas-guide.json");
    guide.Finish(tempDir.c_str());

    std::string json;
    {
        std::ifstream ifs(tempDir / "canvas-guide.json");
        json.assign((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    }
    Check(json.find("\"strokes_completed\":8") != std::string::npos, "Lag-gate JSON records 8 completed strokes (6 mouse + 2 pen)");
    Check(json.find("\"pen_strokes_completed\":2") != std::string::npos, "Lag-gate JSON records 2 completed pen strokes");
    Check(json.find("\"strokes_shown\":5") != std::string::npos, "Lag-gate JSON records 5 shown lagging strokes");
    Check(json.find("\"strokes_suppressed_low_lag\":3") != std::string::npos, "Lag-gate JSON records 3 suppressed low-lag strokes (2 mouse + 1 pen)");
    Check(json.find("\"aborts_cleared\":0") != std::string::npos, "Lag-gate JSON records 0 spurious aborts");

    std::filesystem::remove_all(tempDir);
    DestroyWindow(canvas);
    DestroyWindow(root);
}

// =============================================================================
// Test 9 (Phase 7B): Pressure-Sensitive Brush-Width GPU Proxy Preview
// =============================================================================
void TestPhase7BBrushWidthProxy() {
    using namespace BrushLabGuide;

    // 9A. Pure ink & visibility policy helpers
    {
        const auto smallPen = SelectGuideInkWithProxy(kGuideFlagPen, 16u);
        Check(smallPen.proxyRibbonMaxWidth == 0.0f, "Small brush (<28px) keeps proxy ribbon disabled");

        const auto medBrush = SelectGuideInkWithProxy(0u, 80u);
        Check(medBrush.proxyRibbonMaxWidth > 67.0f && medBrush.proxyRibbonMaxWidth < 69.0f &&
                  medBrush.proxyRibbonColor.a > 0.10f && medBrush.proxyRibbonColor.a < 0.25f,
              "Medium brush (80px) scales proxy ribbon smoothly (0.85x) with low opacity");

        const auto megaPen = SelectGuideInkWithProxy(kGuideFlagPen, 720u);
        Check(megaPen.proxyRibbonMaxWidth == 220.0f, "Mega brush (720px) clamps proxy ribbon max width cleanly to 220px");

        const auto megaEraser = SelectGuideInkWithProxy(kGuideFlagPen | kGuideFlagEraser, 640u);
        Check(megaEraser.proxyRibbonMaxWidth == 220.0f && megaEraser.proxyRibbonColor.r > megaEraser.proxyRibbonColor.b,
              "Large eraser proxy ribbon uses warm rose tint");

        CatchupVisibilityPolicy base{};
        const auto smallPol = EffectiveVisibilityPolicy(base, 40u);
        Check(smallPol.standardMinAgeMs == base.standardMinAgeMs && smallPol.burstMinAgeMs == base.burstMinAgeMs,
              "Small brush keeps conservative 110ms/75ms visibility policy");
        const auto megaPol = EffectiveVisibilityPolicy(base, 640u);
        Check(megaPol.standardMinAgeMs <= 60.0 && megaPol.burstMinAgeMs <= 45.0,
              "Large brush (>=120px) activates snappier 60ms/45ms proxy visibility policy");
    }

    // 9B. Real DirectComposition CanvasSurface + LiveCanvasGuide with 640px pen pressure proxy ribbon & clean retract
    {
        RegisterTestClasses();
        HINSTANCE inst = GetModuleHandleW(nullptr);
        HWND root = CreateWindowExW(0, kRootClass, L"Phase7BProxyRoot",
                                    WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                    100, 100, 520, 520, nullptr, nullptr, inst, nullptr);
        HWND canvas = CreateWindowExW(0, kCanvasClass, L"", WS_CHILD | WS_VISIBLE,
                                      10, 10, 440, 440, root, nullptr, inst, nullptr);
        Check(root != nullptr && canvas != nullptr, "Created Phase 7B proxy test root + canvas");
        POINT orig{};
        ClientToScreen(canvas, &orig);
        const UINT dpi = GetDpiForWindow(canvas);
        const auto dipToPx = [&](int dip) -> LONG {
            return static_cast<LONG>((dip * static_cast<int>(dpi ? dpi : 96u) + 95) / 96);
        };
        const uint64_t freq = QpcFreq();
        const auto msToTicks = [&](uint64_t ms) -> uint64_t { return freq * ms / 1000ULL; };

        GuideFeed mouseFeed, penFeed;
        ConsumeProgress prog;
        LiveCanvasGuide guide;
        guide.ArmPersistent(mouseFeed, root, nullptr, GetCurrentThreadId(), 901, freq, &penFeed);

        const uint64_t now = QpcNow();
        const uint64_t t0 = now - msToTicks(75); // 75ms lag: below 110ms small-brush gate, ABOVE 60ms mega-brush gate!
        penFeed.Push({t0, canvas, orig.x + dipToPx(40), orig.y + dipToPx(120), WM_LBUTTONDOWN, 250, kGuideFlagPen});
        penFeed.Push({t0 + msToTicks(10), canvas, orig.x + dipToPx(90), orig.y + dipToPx(125), WM_MOUSEMOVE, 480, kGuideFlagPen});
        penFeed.Push({t0 + msToTicks(20), canvas, orig.x + dipToPx(140), orig.y + dipToPx(132), WM_MOUSEMOVE, 720, kGuideFlagPen});
        penFeed.Push({t0 + msToTicks(30), canvas, orig.x + dipToPx(190), orig.y + dipToPx(140), WM_MOUSEMOVE, 950, kGuideFlagPen});
        penFeed.Push({t0 + msToTicks(40), canvas, orig.x + dipToPx(240), orig.y + dipToPx(148), WM_MOUSEMOVE, 700, kGuideFlagPen});
        prog.PublishProgress(canvas, t0, t0, false);

        // Pass screenBrushDiameterPx = 640 -> renders pressure-width opacity-layer proxy ribbon & reveals at 65ms pending age!
        guide.Tick(prog, true, false, true /*vramDirty*/, t0 - msToTicks(10), true, 640u);
        Check(guide.IsStrokeActive() && guide.IsStrokeVisible() && guide.FramesPresented() >= 1,
              "Mega-brush (640px) lagging 75ms reveals pressure-width proxy ribbon promptly on DComp surface");

        // Progressive retraction + clean UP clear (zero ghosting / zero residual!)
        penFeed.Push({t0 + msToTicks(50), canvas, orig.x + dipToPx(280), orig.y + dipToPx(150), WM_LBUTTONUP, 0, kGuideFlagPen});
        prog.PublishProgress(canvas, t0, t0 + msToTicks(20), false);
        guide.Tick(prog, true, false, true, t0 + msToTicks(20), true, 640u);
        Check(guide.IsStrokeActive() && guide.IsStrokeVisible(),
              "Proxy ribbon retracts progressively while trailing tiles remain dirty");

        prog.PublishProgress(canvas, t0, t0 + msToTicks(50), true);
        guide.Tick(prog, true, false, false, QpcNow(), true, 640u);
        Check(!guide.IsStrokeActive() && !guide.IsStrokeVisible(),
              "Proxy ribbon clears completely once VRAM flushes & stroke completes");

        guide.Finish(nullptr);
        DestroyWindow(canvas);
        DestroyWindow(root);
    }
}

void TestPhase9BGpuBrushOutline() {
    using namespace BrushLabGuide;
    BrushLabOutlineBus::ResetForTests();

    RegisterTestClasses();
    HINSTANCE inst = GetModuleHandleW(nullptr);
    HWND root = CreateWindowExW(0, kRootClass, L"Phase9BOutlineRoot",
                                WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                120, 120, 520, 520, nullptr, nullptr, inst, nullptr);
    HWND canvas = CreateWindowExW(0, kCanvasClass, L"", WS_CHILD | WS_VISIBLE,
                                  10, 10, 440, 440, root, nullptr, inst, nullptr);
    Check(root != nullptr && canvas != nullptr, "Created Phase 9B GPU outline test windows");

    // 1. Verify IsConsumerReady safety gating (never suppresses GDI before DComp surface is live on canvas)
    Check(!BrushLabOutlineBus::IsConsumerReady(canvas), "OutlineBus consumer not ready before ArmPersistent");
    BrushLabOutlineBus::SetConsumerEnabled(true);
    Check(!BrushLabOutlineBus::IsConsumerReady(canvas), "OutlineBus consumer not ready with null canvas");
    BrushLabOutlineBus::SetConsumerCanvas(canvas);
    Check(BrushLabOutlineBus::IsConsumerReady(canvas), "OutlineBus consumer ready when enabled + matching canvas");
    Check(!BrushLabOutlineBus::IsConsumerReady(root), "OutlineBus consumer rejects mismatched HWND");

    // 2. Verify lock-free seqlock publish / read / clear for giant 2400px & 5000px brushes
    BrushLabOutlineBus::PublishOutline(canvas, 220.0f, 210.0f, 1200.0f, 1200.0f, true, 0.25f);
    auto snap = BrushLabOutlineBus::ReadOutline();
    Check(snap.visible && snap.canvas == canvas && snap.radiusX == 1200.0f && snap.radiusY == 1200.0f && snap.generation >= 1,
          "OutlineBus publishes 2400px diameter outline accurately");
    BrushLabOutlineBus::ClearOutline();
    snap = BrushLabOutlineBus::ReadOutline();
    Check(!snap.visible && snap.canvas == nullptr, "OutlineBus clears outline cleanly");

    // 3. DirectComposition CanvasSurface unlimited-size (>1024px) GPU brush outline presentation
    {
        RECT vp{0, 0, 440, 440};
        StrokeKey vk{reinterpret_cast<uintptr_t>(root), 1, 902, 1};
        CanvasSurface surf(canvas, vp, vk);
        Check(!surf.HasBrushOutline(), "CanvasSurface initially has no brush outline");
        BrushOutlineOverlay ov{};
        ov.visible = true;
        ov.centerX = 220.0f;
        ov.centerY = 220.0f;
        ov.radiusX = 1200.0f; // 2400px diameter (> 1024px Win32 HCURSOR ceiling!)
        ov.radiusY = 1200.0f;
        surf.SetBrushOutline(ov);
        Check(SUCCEEDED(surf.Present()), "CanvasSurface Present 2400px outline succeeded");
        Check(surf.HasBrushOutline(), "CanvasSurface tracks active 2400px GPU outline");

        // Move to 5000px diameter off-center (clamped dirty rect must stay valid inside 440x440 viewport)
        ov.centerX = 300.0f;
        ov.centerY = 180.0f;
        ov.radiusX = 2500.0f;
        ov.radiusY = 2200.0f;
        surf.SetBrushOutline(ov);
        Check(SUCCEEDED(surf.Present()), "CanvasSurface Present 5000px outline succeeded");
        Check(surf.HasBrushOutline(), "CanvasSurface renders 5000px GPU outline without failure");

        surf.ClearBrushOutline();
        Check(SUCCEEDED(surf.Present()), "CanvasSurface Present clear outline succeeded");
        Check(!surf.HasBrushOutline(), "CanvasSurface clears GPU outline cleanly");
    }

    // 4. LiveCanvasGuide integrates with OutlineBus on oversized brush
    {
        GuideFeed mouseFeed;
        ConsumeProgress prog;
        LiveCanvasGuide guide;
        const uint64_t freq = QpcFreq();
        guide.ArmPersistent(mouseFeed, root, nullptr, GetCurrentThreadId(), 902, freq, nullptr);
        Check(BrushLabOutlineBus::IsConsumerEnabled(), "LiveCanvasGuide enables OutlineBus consumer");
        BrushLabOutlineBus::PublishOutline(canvas, 200.0f, 200.0f, 900.0f, 900.0f, true);
        guide.Tick(prog, true, false, false, 0, true, 1800u);
        Check(BrushLabOutlineBus::IsConsumerReady(canvas), "LiveCanvasGuide binds DComp surface lazily for oversized outline");
        BrushLabOutlineBus::ClearOutline();
        guide.Tick(prog, true, false, false, 0, true, 1800u);
        guide.Finish(nullptr);
        Check(!BrushLabOutlineBus::IsConsumerEnabled(), "LiveCanvasGuide disables OutlineBus consumer on Finish");
    }

    BrushLabOutlineBus::ResetForTests();
    DestroyWindow(canvas);
    DestroyWindow(root);
}

void TestPhase9CInputDspFilter() {
    using namespace BrushLabInputDsp;

    // 1. Default OFF = strict bit-exact pass-through (zero coordinate/pressure mutation, 0 catch-up)
    {
        StrokeDspFilter f;
        Check(!f.GetConfig().enabled, "InputDspFilter disabled by default");
        const auto s0 = f.OnStrokeDown(123.456, 789.012, 0.375, 1.000);
        const auto s1 = f.OnStrokeMove(124.25, 790.5, 0.625, 1.004);
        const auto cu = f.OnStrokeUp(124.25, 790.5, 0.0, 1.008);
        Check(s0.x == 123.456 && s0.y == 789.012 && s0.pressure == 0.375, "OFF OnStrokeDown bit-exact");
        Check(s1.x == 124.25 && s1.y == 790.5 && s1.pressure == 0.625, "OFF OnStrokeMove bit-exact");
        Check(cu.count == 0u, "OFF OnStrokeUp emits 0 catch-up points");
    }

    // 2. Enabled: slow line jitter variance reduction (>70%) + fast sweep low lag + spike guard + lift-off catch-up!
    {
        StrokeDspFilter f;
        f.SetConfig(Config::Preset(65u)); // Strong line-art preset
        const auto down = f.OnStrokeDown(100.0, 200.0, 0.98, 0.0); // Simulated anomalous full-scale nib bounce!
        Check(down.x == 100.0 && down.y == 200.0, "OnStrokeDown locks exact starting XY (0 initial offset)");
        Check(down.pressure < 0.70, "Frame-0 anomalous nib-bounce pressure spike suppressed");
        Check(f.Stats().pressureSpikesSuppressed >= 1u, "Spike counter incremented");

        // Slow line along Y=200 with +/-4px alternating jitter at 200Hz (dt=5ms)
        double rawErrSq = 0.0, filtErrSq = 0.0;
        double t = 0.0;
        for (int i = 1; i <= 120; ++i) {
            t += 0.005;
            const double trueX = 100.0 + double(i) * 0.25;
            const double jitterY = (i & 1) ? 4.0 : -4.0;
            const auto out = f.OnStrokeMove(trueX, 200.0 + jitterY, 0.35 + 0.02 * ((i & 1) ? 1.0 : -1.0), t);
            if (i >= 20) {
                rawErrSq += jitterY * jitterY;
                const double e = out.y - 200.0;
                filtErrSq += e * e;
            }
        }
        const double reduction = 1.0 - (filtErrSq / rawErrSq);
        Check(reduction > 0.70, "1-Euro slow-speed jitter variance reduced by >70%");

        // Fast whip sweep (+25px per 5ms = 5000 px/s): adaptive cutoff must open up cleanly!
        double rawX = 130.0, rawY = 200.0;
        Sample lastFast{};
        for (int i = 1; i <= 15; ++i) {
            t += 0.005;
            rawX += 25.0;
            rawY += 15.0;
            lastFast = f.OnStrokeMove(rawX, rawY, 0.60, t);
        }
        const double fastLag = std::hypot(rawX - lastFast.x, rawY - lastFast.y);
        Check(fastLag < 35.0, "1-Euro high-speed sweep opens cutoff for responsive tracking");

        // PS-Style Stroke Catch-up on pen lift-off: converges smoothly to exact physical (rawX, rawY)!
        const auto cu = f.OnStrokeUp(rawX + 12.0, rawY + 8.0, 0.0, t + 0.005);
        Check(cu.count >= 1u && cu.count <= 4u, "OnStrokeUp emits 1..4 catch-up points when lag exceeds threshold");
        if (cu.count > 0u) {
            const auto& last = cu.points[cu.count - 1u];
            Check(std::abs(last.x - (rawX + 12.0)) < 1e-9 && std::abs(last.y - (rawY + 8.0)) < 1e-9,
                  "Catch-up final point terminates at exact physical lift-off coordinate");
        }
        Check(!f.IsStrokeActive(), "Stroke cleanly inactive after OnStrokeUp");
    }
}

// -----------------------------------------------------------------------------
// Test 12: Phase 15C DComp Dynamic GPU Cursor (>256px + Rotating/Pressure Churn + GPU Sprite)
// -----------------------------------------------------------------------------
void TestPhase15CDynamicGpuCursor() {
    using namespace BrushLabGuide;
    BrushLabOutlineBus::ResetForTests();

    // 1. Deterministic routing policy: <=2500px stays on 1:1 exact HCURSOR / native blit (no lossy vectorization or dynamicChurn circle flash);
    //    >2500px (CSP 0x9c4 cutoff zone) up to 262,144px routes to DComp GPU vector outline!
    Check(!BrushLabOutlineBus::ShouldUseGpuOutline(128u, 128u, true, 0u), "Static 128px stays on exact HCURSOR");
    Check(!BrushLabOutlineBus::ShouldUseGpuOutline(256u, 256u, true, 3u), "Static 256px stays on exact HCURSOR");
    Check(!BrushLabOutlineBus::ShouldUseGpuOutline(257u, 128u, true, 0u), "257px stays on exact HCURSOR (<=1024px)");
    Check(!BrushLabOutlineBus::ShouldUseGpuOutline(512u, 512u, true, 0u), "512px stays on exact HCURSOR (<=1024px)");
    Check(!BrushLabOutlineBus::ShouldUseGpuOutline(2048u, 2048u, true, 0u), "2048px stays on exact native blit (<=2500px)");
    Check(!BrushLabOutlineBus::ShouldUseGpuOutline(96u, 96u, true, 4u), "Dynamic 96px does NOT hijack to DComp circle fallback");
    Check(BrushLabOutlineBus::ShouldUseGpuOutline(2501u, 128u, true, 0u), "2501px (>2500px CSP cutoff) routes to DComp GPU outline");
    Check(!BrushLabOutlineBus::ShouldUseGpuOutline(3000u, 3000u, false, 0u), "Disabled consumer falls back safely");
    Check(BrushLabOutlineBus::ShouldUseGpuOutline(9000u, 9000u, true, 0u), "Phase 18 unlimited zoom accepts 9000px outline");
    Check(!BrushLabOutlineBus::ShouldUseGpuOutline(300000u, 300000u, true, 0u), "Out-of-range >262144px rejected cleanly");

    // 2. High-res GPU outline sprite builder (512x512 preserved at 512x512 + dual-contrast core & halo)
    std::vector<uint8_t> alpha512(512u * 512u, 0u);
    for (unsigned i = 40u; i < 472u; ++i) {
        alpha512[40u * 512u + i] = 255u;
        alpha512[471u * 512u + i] = 255u;
        alpha512[i * 512u + 40u] = 255u;
        alpha512[i * 512u + 471u] = 255u;
    }
    BrushLabOutlineBus::OutlineSpriteData sp{};
    Check(BrushLabOutlineBus::BuildOutlineSpriteFromAlpha(512u, 512u, alpha512.data(), alpha512.size(), 0x15C01ULL, sp),
          "BuildOutlineSpriteFromAlpha succeeds for 512x512 square outline");
    Check(sp.width == 512u && sp.height == 512u && sp.bgraPremul.size() == 512u * 512u,
          "512x512 outline preserved at crisp 512x512 GPU sprite");
    uint32_t corePx = 0u, haloPx = 0u;
    for (uint32_t px : sp.bgraPremul) {
        if ((px >> 24) == 245u) ++corePx;
        else if ((px >> 24) == 210u) ++haloPx;
    }
    Check(corePx > 400u && haloPx > 400u, "GPU outline sprite contains both crisp core and dark halo pixels");

    // 3. Publish sprite + render rotated & scaled GPU outline on real DirectComposition CanvasSurface!
    BrushLabOutlineBus::SetConsumerEnabled(true);
    BrushLabOutlineBus::PublishOutlineSprite(sp);
    Check(BrushLabOutlineBus::SpriteUploads() == 1u, "Outline sprite uploaded once");
    BrushLabOutlineBus::PublishOutlineSprite(sp);
    Check(BrushLabOutlineBus::SpriteUploads() == 1u, "Duplicate spriteId skipped with 0 redundant uploads");

    RegisterTestClasses();
    HINSTANCE inst = GetModuleHandleW(nullptr);
    HWND root = CreateWindowExW(0, kRootClass, L"Phase15CCursorRoot",
                                WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                100, 100, 520, 520, nullptr, nullptr, inst, nullptr);
    HWND canvas = CreateWindowExW(0, kCanvasClass, L"", WS_CHILD | WS_VISIBLE,
                                  10, 10, 480, 480, root, nullptr, inst, nullptr);
    Check(root != nullptr && canvas != nullptr, "Created Phase 15C cursor test window");
    {
        RECT client{};
        GetClientRect(canvas, &client);
        StrokeKey view{reinterpret_cast<uintptr_t>(root), 15, 15, 0};
        CanvasSurface surface(canvas, client, view);
        BrushLabOutlineBus::SetConsumerCanvas(canvas);
        Check(BrushLabOutlineBus::IsConsumerReady(canvas), "DComp consumer ready for canvas");

        // Render cached GPU sprite at 420px rotated 37 deg, then dynamic pressure scale to 290px rotated 75 deg!
        BrushOutlineOverlay ov{};
        ov.visible = true;
        ov.centerX = 240.0f;
        ov.centerY = 240.0f;
        ov.radiusX = 210.0f;
        ov.radiusY = 210.0f;
        ov.angleRad = 0.65f;
        ov.spriteId = sp.id;
        Check(surface.SetBrushOutline(ov), "SetBrushOutline accepts GPU sprite outline");
        Check(surface.Present() == S_OK, "Present 420px rotated GPU sprite outline S_OK");
        ov.radiusX = 145.0f;
        ov.radiusY = 145.0f;
        ov.angleRad = 1.31f;
        Check(surface.SetBrushOutline(ov), "SetBrushOutline updates dynamic scale+rotation with cached sprite");
        Check(surface.Present() == S_OK, "Present dynamically scaled/rotated GPU sprite S_OK");
        surface.ClearBrushOutline();
        Check(surface.Present() == S_OK, "ClearBrushOutline presents clean surface S_OK");
        surface.Detach();
    }
    DestroyWindow(canvas);
    DestroyWindow(root);
    BrushLabOutlineBus::ResetForTests();
}

// -----------------------------------------------------------------------------
// Test 13: Phase 16A Opt-In 1-Frame Kinematic Prediction Cap + 3-Packet Pressure Spike Guard
// -----------------------------------------------------------------------------
void TestPhase16APredictiveCapAndSpikeGuard() {
    using namespace BrushLabInputDsp;
    using namespace BrushLabGuide;

    // 1. Default OFF: ComputeKinematicPrediction returns invalid
    {
        PredictiveCapConfig defCfg{};
        Check(!defCfg.enabled, "Phase 16A PredictiveCap disabled by default");
        const auto r = ComputeKinematicPrediction(0, 0, 0.000, 15, 0, 0.005, 30, 0, 0.010, defCfg);
        Check(!r.valid, "Disabled predictive cap emits zero prediction");
    }

    // 2. Enabled: fast linear & accelerating sweeps bounded by maxLeadPx; slow & sharp corners suppressed!
    {
        PredictiveCapConfig cfg{};
        cfg.enabled = true;
        cfg.leadTimeMs = 10.0;
        cfg.maxLeadPx = 36.0;
        cfg.minSpeedPxPerSec = 80.0;
        cfg.accelWeight = 0.35;
        cfg.maxTurnCos = 0.55;

        // Fast steady 2000 px/s rightwards (10px per 5ms) -> ~20px lead in +X
        const auto fast = ComputeKinematicPrediction(100, 100, 0.000, 110, 100, 0.005, 120, 100, 0.010, cfg);
        Check(fast.valid && fast.predX > 135.0 && fast.predX <= 156.0 && std::fabs(fast.predY - 100.0) < 0.01,
              "Fast steady sweep predicts ~20px ahead in +X within spatial leash");

        // Ultra-fast 20000 px/s whip -> MUST clamp strictly to <= maxLeadPx (36px)!
        const auto whip = ComputeKinematicPrediction(0, 0, 0.000, 100, 0, 0.005, 220, 0, 0.010, cfg);
        Check(whip.valid && whip.leadPx <= 36.01 && whip.predX <= 256.01,
              "Ultra-fast whip clamped strictly to maxLeadPx");

        // Slow detail motion (40 px/s < 80 px/s) -> suppressed!
        const auto slow = ComputeKinematicPrediction(50, 50, 0.000, 50.2, 50, 0.005, 50.4, 50, 0.010, cfg);
        Check(!slow.valid, "Slow detail motion suppresses predictive cap");

        // Sharp 135-deg corner reversal -> suppressed (zero corner overshoot)!
        const auto corner = ComputeKinematicPrediction(100, 100, 0.000, 130, 100, 0.005, 110, 120, 0.010, cfg);
        Check(!corner.valid, "Sharp corner reversal suppresses predictive cap");
    }

    // 3. Initial 3-packet median/slew pressure spike guard (isolated spike on packet 2!)
    {
        StrokeDspFilter f;
        Config cfg = Config::Preset(40u);
        cfg.pressureSmoothMs = 0.0; // Isolate median/slew guard directly!
        cfg.maxInitialJump = 0.30;
        f.SetConfig(cfg);
        const auto p0 = f.OnStrokeDown(10, 10, 0.12, 0.000);
        const auto p1 = f.OnStrokeMove(14, 10, 0.15, 0.005);
        const auto p2 = f.OnStrokeMove(18, 10, 0.96, 0.010); // Anomalous packet-2 nib spike!
        Check(p0.pressure <= 0.15 && p1.pressure <= 0.20 && p2.pressure < 0.45,
              "3-packet median/slew guard clamps anomalous packet-2 nib spike (zero tadpole head)");
        Check(f.Stats().pressureSpikesSuppressed >= 1u, "Packet-2 spike counted in pressureSpikesSuppressed");
    }

    // 4. LiveCanvasGuide + DComp CanvasSurface: predictive cap renders during active fast drag and auto-retracts on UP!
    {
        RegisterTestClasses();
        HINSTANCE inst = GetModuleHandleW(nullptr);
        HWND root = CreateWindowExW(0, kRootClass, L"Phase16APredRoot",
                                    WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                    110, 110, 500, 500, nullptr, nullptr, inst, nullptr);
        HWND canvas = CreateWindowExW(0, kCanvasClass, L"", WS_CHILD | WS_VISIBLE,
                                      10, 10, 440, 440, root, nullptr, inst, nullptr);
        Check(root != nullptr && canvas != nullptr, "Created Phase 16A predictive cap test window");
        GuideFeed mouseFeed, penFeed;
        ConsumeProgress prog;
        LiveCanvasGuide guide;
        PredictiveCapConfig pCfg{};
        pCfg.enabled = true;
        pCfg.leadTimeMs = 10.0;
        pCfg.maxLeadPx = 40.0;
        guide.SetPredictiveCapConfig(pCfg);
        const uint64_t freq = QpcFreq();
        guide.ArmPersistent(mouseFeed, root, nullptr, GetCurrentThreadId(), 1601, freq, &penFeed);
        POINT orig{};
        ClientToScreen(canvas, &orig);
        const uint64_t dt5ms = freq * 5u / 1000u;
        const uint64_t tDown = QpcNow();
        penFeed.Push({tDown, canvas, orig.x + 35, orig.y + 120, WM_LBUTTONDOWN, 300, kGuideFlagPen});
        guide.Tick(prog, true, false, false, 0, true, 48u); // Bind CanvasSurface before measuring 32ms freshness window
        const uint64_t t0 = QpcNow() - dt5ms * 2u;
        penFeed.Push({t0, canvas, orig.x + 60, orig.y + 120, WM_MOUSEMOVE, 350, kGuideFlagPen});
        penFeed.Push({t0 + dt5ms, canvas, orig.x + 85, orig.y + 120, WM_MOUSEMOVE, 450, kGuideFlagPen});
        penFeed.Push({t0 + dt5ms * 2u, canvas, orig.x + 110, orig.y + 120, WM_MOUSEMOVE, 500, kGuideFlagPen});
        guide.Tick(prog, true, false, false, 0, true, 48u);
        Check(guide.PredictiveCapsRendered() >= 1u, "LiveCanvasGuide renders 1-frame predictive cap during fast drag");

        // Release & complete stroke -> predictive cap clears cleanly!
        penFeed.Push({t0 + dt5ms * 3u, canvas, orig.x + 130, orig.y + 120, WM_LBUTTONUP, 100, kGuideFlagPen});
        prog.PublishProgress(canvas, tDown, t0 + dt5ms * 3u, true);
        guide.Tick(prog, true, false, false, t0 + dt5ms * 4u, true, 48u);
        Check(!guide.IsStrokeActive(), "Stroke & predictive cap retire cleanly on UP + ACK");
        guide.Finish(nullptr);
        DestroyWindow(canvas);
        DestroyWindow(root);
    }
}

// -----------------------------------------------------------------------------
// Test 14: Phase 18 Unlimited-Zoom Vector GPU Brush Outline (>2500px Cutoff Bypass + HUD)
// -----------------------------------------------------------------------------
void TestPhase18UnlimitedZoomVectorOutlineAndHud() {
    using namespace BrushLabGuide;
    BrushLabOutlineBus::ResetForTests();

    // 1. Routing up to 262,144 px (e.g., 4096px brush @ 6400% zoom)
    Check(BrushLabOutlineBus::ShouldUseGpuOutline(3200u, 3200u, true, 0u), "3200px outline (>2500px CSP cutoff) accepted");
    Check(BrushLabOutlineBus::ShouldUseGpuOutline(65536u, 65536u, true, 0u), "65536px outline accepted");
    Check(BrushLabOutlineBus::ShouldUseGpuOutline(262144u, 262144u, true, 0u), "262144px max outline accepted");
    Check(!BrushLabOutlineBus::ShouldUseGpuOutline(262145u, 262145u, true, 0u), "262145px rejected cleanly");

    // 2. Marching Squares contour extraction on continuous alpha tip & multi-lobe irregular tip
    std::vector<uint8_t> circleTip(256u * 256u, 0u);
    for (unsigned y = 0; y < 256u; ++y) {
        for (unsigned x = 0; x < 256u; ++x) {
            const double dx = double(x) - 127.5;
            const double dy = double(y) - 127.5;
            const double r = std::hypot(dx, dy);
            if (r < 96.0) {
                circleTip[size_t(y) * 256u + x] = static_cast<uint8_t>(std::clamp(std::lround((96.0 - r) * 8.0), 1L, 255L));
            }
        }
    }
    BrushLabOutlineBus::OutlineVectorData circleVec{};
    Check(BrushLabOutlineBus::BuildOutlineVectorFromAlpha(256u, 256u, circleTip.data(), circleTip.size(), 0x18001ULL, circleVec),
          "BuildOutlineVectorFromAlpha extracts closed contour for 256x256 circular tip");
    Check(circleVec.loops.size() == 1u && circleVec.points.size() >= 12u && circleVec.points.size() <= 400u,
          "Circular tip produces compact simplified single closed loop");
    bool circleBoundsOk = true;
    for (const auto& p : circleVec.points) {
        if (std::fabs(p.x) > 0.55f || std::fabs(p.y) > 0.55f) circleBoundsOk = false;
    }
    Check(circleBoundsOk, "Normalized vector vertices stay inside [-0.55, +0.55]^2");

    std::vector<uint8_t> dualLobe(192u * 192u, 0u);
    for (unsigned y = 0; y < 192u; ++y) {
        for (unsigned x = 0; x < 192u; ++x) {
            const double d1 = std::hypot(double(x) - 56.0, double(y) - 96.0);
            const double d2 = std::hypot(double(x) - 136.0, double(y) - 96.0);
            if (d1 < 28.0 || d2 < 24.0) dualLobe[size_t(y) * 192u + x] = 255u;
        }
    }
    BrushLabOutlineBus::OutlineVectorData multiVec{};
    Check(BrushLabOutlineBus::BuildOutlineVectorFromAlpha(192u, 192u, dualLobe.data(), dualLobe.size(), 0x18002ULL, multiVec),
          "BuildOutlineVectorFromAlpha extracts multi-lobe brush tip");
    Check(multiVec.loops.size() == 2u, "Two disconnected tip lobes produce 2 closed contour loops");

    // 2B. High-detail 12-point star / serrated bristle tip at 384x384: true RDP MUST preserve all 12 peaks & valleys!
    std::vector<uint8_t> starTip(384u * 384u, 0u);
    for (unsigned y = 0; y < 384u; ++y) {
        for (unsigned x = 0; x < 384u; ++x) {
            const double dx = double(x) - 191.5;
            const double dy = double(y) - 191.5;
            const double r = std::hypot(dx, dy);
            const double ang = std::atan2(dy, dx);
            const double rLim = 118.0 + 44.0 * std::cos(12.0 * ang); // 12 sharp lobes: r in [74, 162]
            if (r <= rLim) starTip[size_t(y) * 384u + x] = 255u;
        }
    }
    BrushLabOutlineBus::OutlineVectorData starVec{};
    Check(BrushLabOutlineBus::BuildOutlineVectorFromAlpha(384u, 384u, starTip.data(), starTip.size(), 0x18004ULL, starVec),
          "BuildOutlineVectorFromAlpha extracts 384x384 12-lobe star tip");
    // Measure true point-to-boundary Euclidean error (at steep 12-lobe flanks |dr/dtheta| = 528 px/rad,
    // a 0.5px Cartesian pixel quantization gives ~2.3px radial delta while true perpendicular distance is <1.0px!)
    double starMaxPerpErr = 0.0;
    double starMinR = 1e9, starMaxR = 0.0;
    for (const auto& pt : starVec.points) {
        const double px = double(pt.x) * 384.0;
        const double py = double(pt.y) * 384.0;
        const double r = std::hypot(px, py);
        const double ang = std::atan2(py, px);
        const double expR = 118.0 + 44.0 * std::cos(12.0 * ang);
        const double drDth = -44.0 * 12.0 * std::sin(12.0 * ang);
        // First-order normal-distance conversion: dist_perp ≈ |r - r(theta)| / sqrt(1 + (dr/dtheta / r)^2)
        const double slope = drDth / (std::max)(expR, 1.0);
        const double perpErr = std::fabs(r - expR) / std::hypot(1.0, slope);
        starMaxPerpErr = (std::max)(starMaxPerpErr, perpErr);
        starMinR = (std::min)(starMinR, r);
        starMaxR = (std::max)(starMaxR, r);
    }
    Check(starVec.loops.size() == 1u && starVec.points.size() >= 60u &&
          starMaxPerpErr < 1.2 && starMinR < 76.0 && starMaxR > 160.0,
          "True closed-loop RDP preserves 12-lobe star peaks/valleys with <1.2px perpendicular error at 384px");

    // 3. CSP screen-space polygon extraction at 3200px, 12000px, and 65536px
    auto makeEllipsePoly = [](double rx, double ry, double angle, size_t n) {
        std::vector<double> xy(n * 2u);
        const double ca = std::cos(angle), sa = std::sin(angle);
        for (size_t i = 0; i < n; ++i) {
            const double th = (2.0 * 3.14159265358979323846 * double(i)) / double(n);
            const double lx = rx * std::cos(th);
            const double ly = ry * std::sin(th);
            xy[i * 2u + 0u] = 400.0 + lx * ca - ly * sa;
            xy[i * 2u + 1u] = 300.0 + lx * sa + ly * ca;
        }
        return xy;
    };
    const auto poly3200 = makeEllipsePoly(1600.0, 900.0, 0.45, 72u);
    BrushLabOutlineBus::OutlineVectorData polyVec{};
    float spanW = 0.0f, spanH = 0.0f;
    Check(BrushLabOutlineBus::BuildOutlineVectorFromScreenPoly(poly3200.data(), 72u, 0x18003ULL, polyVec, spanW, spanH),
          "BuildOutlineVectorFromScreenPoly succeeds at >2500px (3200px tilted ellipse)");
    Check(spanW > 2800.0f && spanW < 3300.0f && spanH > 1900.0f && spanH < 2500.0f && polyVec.loops.size() == 1u,
          "Screen-space polygon preserves true tilted bounding span >2500px");

    // 4. 16-slot LRU vector cache eviction + lock-free Affine/Vector bus snapshots
    BrushLabOutlineBus::PublishOutlineVector(circleVec);
    BrushLabOutlineBus::PublishOutlineVector(multiVec);
    BrushLabOutlineBus::PublishOutlineVector(polyVec);
    Check(BrushLabOutlineBus::HasOutlineVector(circleVec.id) && BrushLabOutlineBus::HasOutlineVector(polyVec.id),
          "Published vectors present in 16-slot LRU cache");
    for (uint64_t id = 100u; id < 117u; ++id) {
        auto v = circleVec;
        v.id = id;
        BrushLabOutlineBus::PublishOutlineVector(v);
    }
    Check(!BrushLabOutlineBus::HasOutlineVector(multiVec.id) && BrushLabOutlineBus::HasOutlineVector(116u),
          "LRU cache evicts oldest vector cleanly past 16 slots");
    BrushLabOutlineBus::PublishOutlineVector(circleVec);
    BrushLabOutlineBus::PublishOutlineVector(multiVec);

    // 5. Real DirectComposition CanvasSurface rendering: FIXED 1.2px vector @ 3200px, 12000px affine, 65536px + HUD!
    RegisterTestClasses();
    HINSTANCE inst = GetModuleHandleW(nullptr);
    HWND root = CreateWindowExW(0, kRootClass, L"Phase18VectorCursorRoot",
                                WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                100, 100, 520, 520, nullptr, nullptr, inst, nullptr);
    HWND canvas = CreateWindowExW(0, kCanvasClass, L"", WS_CHILD | WS_VISIBLE,
                                  10, 10, 480, 480, root, nullptr, inst, nullptr);
    Check(root != nullptr && canvas != nullptr, "Created Phase 18 vector outline test window");
    {
        RECT client{};
        GetClientRect(canvas, &client);
        StrokeKey view{reinterpret_cast<uintptr_t>(root), 18, 18, 0};
        CanvasSurface surface(canvas, client, view);
        BrushLabOutlineBus::SetConsumerEnabled(true);
        BrushLabOutlineBus::SetConsumerCanvas(canvas);

        // 5A. 3200px vector outline (partially intersecting viewport edge)
        BrushOutlineOverlay ov{};
        ov.visible = true;
        ov.centerX = 240.0f;
        ov.centerY = 240.0f;
        ov.radiusX = 1600.0f;
        ov.radiusY = 900.0f;
        ov.angleRad = 0.4f;
        ov.vectorGeoId = circleVec.id;
        ov.showOverflowHud = true;
        Check(surface.SetBrushOutline(ov), "SetBrushOutline accepts 3200px vector outline");
        Check(surface.Present() == S_OK, "Present 3200px FIXED-stroke vector outline S_OK");

        // 5B. 12000px rotated/sheared affine multi-lobe custom tip (all 4 corners enclosed -> HUD + ticks!)
        BrushLabOutlineBus::PublishAffineOutline(canvas, 240.0f, 240.0f, 6000.0f, 4500.0f,
                                                 10392.0f, 6000.0f, -4500.0f, 7794.0f, multiVec.id, true);
        const auto snap = BrushLabOutlineBus::ReadOutline();
        Check(snap.visible && snap.useAffine && snap.isCspCutoffBypass && snap.vectorGeoId == multiVec.id,
              "PublishAffineOutline publishes lock-free affine cutoff bypass snapshot");
        ov.useAffine = true;
        ov.m11 = snap.m11; ov.m12 = snap.m12; ov.m21 = snap.m21; ov.m22 = snap.m22;
        ov.radiusX = snap.radiusX; ov.radiusY = snap.radiusY;
        ov.vectorGeoId = snap.vectorGeoId;
        Check(surface.SetBrushOutline(ov), "SetBrushOutline accepts 12000px affine custom tip");
        Check(surface.Present() == S_OK, "Present 12000px affine vector + overflow HUD S_OK");

        // 5C. 65536px extreme zoom (radius=32768px) with HUD toggled OFF then clear!
        ov.useAffine = false;
        ov.radiusX = 32768.0f;
        ov.radiusY = 32768.0f;
        ov.vectorGeoId = circleVec.id;
        ov.showOverflowHud = false;
        Check(surface.SetBrushOutline(ov), "SetBrushOutline accepts 65536px extreme zoom outline");
        Check(surface.Present() == S_OK, "Present 65536px extreme zoom outline S_OK");
        // 5D. Verify default allowEllipseFallback == false (never flashes a fake circle on empty geometry!)
        BrushOutlineOverlay emptyOv{};
        emptyOv.visible = true;
        emptyOv.centerX = 240.0f;
        emptyOv.centerY = 240.0f;
        emptyOv.radiusX = 1600.0f;
        emptyOv.radiusY = 1600.0f;
        Check(!emptyOv.allowEllipseFallback, "BrushOutlineOverlay disables synthetic ellipse fallback by default");
        Check(surface.SetBrushOutline(emptyOv), "SetBrushOutline accepts empty overlay state");
        Check(surface.Present() == S_OK, "Present with empty geo and allowEllipseFallback=false succeeds without fake circle");
        surface.ClearBrushOutline();
        Check(surface.Present() == S_OK, "ClearBrushOutline clears extreme zoom surface S_OK");
        surface.Detach();
    }
    DestroyWindow(canvas);
    DestroyWindow(root);
    BrushLabOutlineBus::ResetForTests();
}

// Test 15: Standalone DComp Outline Consumer (default-ON without MouseBridge) + LiveCanvasGuide handoff!
void TestPhase18StandaloneOutlineAndGuideHandoff() {
    BrushLabOutlineBus::ResetForTests();
    Check(!BrushLabGuide::IsStandaloneOutlineConsumerRunning(), "Standalone consumer starts OFF");
    Check(BrushLabGuide::StartStandaloneOutlineConsumer(), "StartStandaloneOutlineConsumer succeeds");
    Check(BrushLabGuide::IsStandaloneOutlineConsumerRunning(), "Standalone consumer reports running");
    Check(BrushLabOutlineBus::IsConsumerEnabled(), "Standalone consumer enables OutlineBus without MouseBridge");

    // Verify cooperative handoff: LiveCanvasGuide::ArmPersistent pauses standalone, Finish resumes it!
    RegisterTestClasses();
    HINSTANCE inst = GetModuleHandleW(nullptr);
    HWND root = CreateWindowExW(0, kRootClass, L"StandaloneOutlineRoot",
                                WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                120, 120, 420, 420, nullptr, nullptr, inst, nullptr);
    HWND canvas = CreateWindowExW(0, kCanvasClass, L"", WS_CHILD | WS_VISIBLE,
                                  10, 10, 380, 380, root, nullptr, inst, nullptr);
    Check(root != nullptr && canvas != nullptr, "Created standalone outline handoff window");
    // Verify strict canvas boundary & occluder rejection (prevents outline bleeding outside canvas or onto palettes!)
    {
        POINT cOrig{};
        ClientToScreen(canvas, &cOrig);
        const POINT outsidePt{cOrig.x - 20, cOrig.y + 40};
        Check(!BrushLabGuide::IsPointOnUnoccludedCanvasForTests(canvas, outsidePt),
              "Point outside canvas window is rejected");
        HWND occluder = CreateWindowExW(0, L"STATIC", L"PaletteOccluder", WS_CHILD | WS_VISIBLE,
                                        150, 150, 140, 140, root, nullptr, inst, nullptr);
        Check(occluder != nullptr, "Created occluding panel window");
        SetWindowPos(occluder, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        const POINT occludedPt{cOrig.x + 200, cOrig.y + 200};
        Check(!BrushLabGuide::IsPointOnUnoccludedCanvasForTests(canvas, occludedPt),
              "Point inside canvas bounds but covered by floating/child palette is rejected");
        DestroyWindow(occluder);
    }
    {
        using namespace BrushLabGuide;
        GuideFeed feed;
        ConsumeProgress prog;
        LiveCanvasGuide guide;
        guide.ArmPersistent(feed, root, nullptr, GetCurrentThreadId(), 99, 10000000ULL, nullptr);
        Check(BrushLabOutlineBus::IsConsumerEnabled(), "OutlineBus stays enabled during LiveCanvasGuide handoff");
        guide.Tick(prog, true, false, false, 0, true, 400u);
        guide.Finish(nullptr);
        Check(BrushLabOutlineBus::IsConsumerEnabled(), "OutlineBus stays enabled after LiveCanvasGuide::Finish while standalone active");
    }
    BrushLabGuide::StopStandaloneOutlineConsumer();
    Check(!BrushLabGuide::IsStandaloneOutlineConsumerRunning(), "StopStandaloneOutlineConsumer stops cleanly");
    Check(!BrushLabOutlineBus::IsConsumerEnabled(), "StopStandaloneOutlineConsumer disables OutlineBus cleanly");
    DestroyWindow(canvas);
    DestroyWindow(root);
    BrushLabOutlineBus::ResetForTests();
}

} // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    try {
        std::printf("[T1] ComputeRetract & PendingStroke...\n");
        TestComputeRetractAndPendingStroke();
        std::printf("[T2] GuideFeed & ConsumeProgress concurrency...\n");
        TestFeedAndProgressConcurrency();
        std::printf("[T3] Real CanvasSurface dual-color...\n");
        TestRealCanvasSurfaceDualColor();
        std::printf("[T4] LiveCanvasGuide 7 interruptions...\n");
        TestLiveCanvasGuide7Interruptions();
        std::printf("[T5] VramHostEngine B1 fast-skip & barriers...\n");
        TestVramB1FastSkipAndBarriers();
        std::printf("[T6] Ghost window helpers & KeepAlive...\n");
        TestGhostWindowHelpersAndKeepAlive();
        std::printf("[T7] Pen pressure-aware & eraser dual-feed guide...\n");
        TestPenPressureAndEraserGuide();
        std::printf("[T8] Catchup-pressure / lag visibility gate...\n");
        TestCatchupVisibilityGate();
        std::printf("[T9] Phase 7B brush-width proxy ribbon...\n");
        TestPhase7BBrushWidthProxy();
        std::printf("[T10] Phase 9B DComp unlimited GPU brush outline...\n");
        TestPhase9BGpuBrushOutline();
        std::printf("[T11] Phase 9C 1-Euro Input DSP + spike guard + catch-up...\n");
        TestPhase9CInputDspFilter();
        std::printf("[T12] Phase 15C DComp Dynamic GPU Cursor (>256px + Churn + Sprite)...\n");
        TestPhase15CDynamicGpuCursor();
        std::printf("[T13] Phase 16A Opt-In 1-Frame Predictive Cap + 3-Packet Pressure Spike Guard...\n");
        TestPhase16APredictiveCapAndSpikeGuard();
        std::printf("[T14] Phase 18 Unlimited-Zoom Vector GPU Outline (>2500px Cutoff Bypass + HUD)...\n");
        TestPhase18UnlimitedZoomVectorOutlineAndHud();
        std::printf("[T15] Phase 18 Standalone DComp Outline Consumer + LiveCanvasGuide Handoff...\n");
        TestPhase18StandaloneOutlineAndGuideHandoff();
    } catch (const BrushLabGuide::DisplayFailure& f) {
        std::fprintf(stderr, "[EXCEPTION] DisplayFailure hr=0x%08lx (%s)\n", static_cast<unsigned long>(f.code), f.what());
        return 2;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[EXCEPTION] %s\n", e.what());
        return 3;
    } catch (...) {
        std::fprintf(stderr, "[EXCEPTION] unknown\n");
        return 4;
    }

    std::printf("[phase4-guide-interrupt-tests] checks=%d failures=%d\n", gChecks, gFails);
    return gFails == 0 ? 0 : 1;
}
