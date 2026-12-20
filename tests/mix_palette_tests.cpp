// Isolated unit tests for Color Mixing Palette Unified Operations ("混色操作统一").
#include "MixPaletteMath.h"
#include "TestAssert.h"
#include <cstdio>
#include <vector>

static void TestClassifyCommand() {
    MixPalette::CommandAtomIds ids{};
    ids.undo          = 1001;
    ids.redo          = 1002;
    ids.clear         = 1003;
    ids.fill          = 1004;
    ids.zoomIn        = 1005;
    ids.zoomInAlt     = 1006;
    ids.zoomOut       = 1007;
    ids.zoomOutAlt    = 1008;
    ids.viewReset     = 1009;
    ids.viewWholeSize = 1010;
    ids.viewPixelSize = 1011;
    ids.viewFitting   = 1012;

    CSPPLUS_REQUIRE(MixPalette::ClassifyCommand(0, ids) == MixPalette::Action::None);
    CSPPLUS_REQUIRE(MixPalette::ClassifyCommand(9999, ids) == MixPalette::Action::None);
    CSPPLUS_REQUIRE(MixPalette::ClassifyCommand(1001, ids) == MixPalette::Action::Undo);
    CSPPLUS_REQUIRE(MixPalette::ClassifyCommand(1002, ids) == MixPalette::Action::Redo);
    CSPPLUS_REQUIRE(MixPalette::ClassifyCommand(1003, ids) == MixPalette::Action::Clear);
    CSPPLUS_REQUIRE(MixPalette::ClassifyCommand(1004, ids) == MixPalette::Action::Fill);
    CSPPLUS_REQUIRE(MixPalette::ClassifyCommand(1005, ids) == MixPalette::Action::ZoomIn);
    CSPPLUS_REQUIRE(MixPalette::ClassifyCommand(1006, ids) == MixPalette::Action::ZoomIn);
    CSPPLUS_REQUIRE(MixPalette::ClassifyCommand(1007, ids) == MixPalette::Action::ZoomOut);
    CSPPLUS_REQUIRE(MixPalette::ClassifyCommand(1008, ids) == MixPalette::Action::ZoomOut);
    CSPPLUS_REQUIRE(MixPalette::ClassifyCommand(1009, ids) == MixPalette::Action::ResetView);
    CSPPLUS_REQUIRE(MixPalette::ClassifyCommand(1010, ids) == MixPalette::Action::ResetView);
    CSPPLUS_REQUIRE(MixPalette::ClassifyCommand(1011, ids) == MixPalette::Action::ResetView);
    CSPPLUS_REQUIRE(MixPalette::ClassifyCommand(1012, ids) == MixPalette::Action::ResetView);

    // Zero fields in CommandAtomIds must never match anything (including 0).
    MixPalette::CommandAtomIds empty{};
    CSPPLUS_REQUIRE(MixPalette::ClassifyCommand(0, empty) == MixPalette::Action::None);
    CSPPLUS_REQUIRE(MixPalette::ClassifyCommand(1001, empty) == MixPalette::Action::None);
}

static void TestPointInRect() {
    CSPPLUS_REQUIRE(MixPalette::PointInRect(100, 200, 100, 200, 300, 400));  // top-left inclusive
    CSPPLUS_REQUIRE(MixPalette::PointInRect(299, 399, 100, 200, 300, 400));  // bottom-right - 1 inclusive
    CSPPLUS_REQUIRE(!MixPalette::PointInRect(300, 200, 100, 200, 300, 400)); // right exclusive
    CSPPLUS_REQUIRE(!MixPalette::PointInRect(100, 400, 100, 200, 300, 400)); // bottom exclusive
    CSPPLUS_REQUIRE(!MixPalette::PointInRect(99, 200, 100, 200, 300, 400));
    CSPPLUS_REQUIRE(!MixPalette::PointInRect(100, 199, 100, 200, 300, 400));

    // Negative multi-monitor coordinates (left/top secondary display).
    CSPPLUS_REQUIRE(MixPalette::PointInRect(-1200, -300, -1920, -1080, -100, 0));
    CSPPLUS_REQUIRE(!MixPalette::PointInRect(-99, -300, -1920, -1080, -100, 0));

    // Empty / inverted rects must always return false.
    CSPPLUS_REQUIRE(!MixPalette::PointInRect(100, 200, 100, 200, 100, 400));
    CSPPLUS_REQUIRE(!MixPalette::PointInRect(100, 200, 100, 200, 300, 200));
    CSPPLUS_REQUIRE(!MixPalette::PointInRect(150, 250, 300, 200, 100, 400));
}

static void TestShouldRouteToMixPalette() {
    MixPalette::HitTestInput nominal{};
    nominal.viewVisible = true;
    nominal.canvasViewVisible = true;
    nominal.hwndValid = true;
    nominal.hwndVisible = true;
    nominal.hwndEnabled = true;
    nominal.hwndIconic = false;
    nominal.occludedByOtherWindow = false;
    nominal.textInputFocused = false;
    nominal.cursorX = 150;
    nominal.cursorY = 250;
    nominal.rectLeft = 100;
    nominal.rectTop = 200;
    nominal.rectRight = 360;
    nominal.rectBottom = 520;

    CSPPLUS_REQUIRE(MixPalette::ShouldRouteToMixPalette(true, false, 0, 0, nominal));

    // Master switch / modal / re-entrancy / recursive dispatch gates.
    CSPPLUS_REQUIRE(!MixPalette::ShouldRouteToMixPalette(false, false, 0, 0, nominal));
    CSPPLUS_REQUIRE(!MixPalette::ShouldRouteToMixPalette(true, true, 0, 0, nominal));
    CSPPLUS_REQUIRE(!MixPalette::ShouldRouteToMixPalette(true, false, 1, 0, nominal));
    CSPPLUS_REQUIRE(!MixPalette::ShouldRouteToMixPalette(true, false, 0, 1, nominal));

    // Each individual view/window/focus gate must reject routing.
    { auto h = nominal; h.viewVisible = false; CSPPLUS_REQUIRE(!MixPalette::ShouldRouteToMixPalette(true, false, 0, 0, h)); }
    { auto h = nominal; h.canvasViewVisible = false; CSPPLUS_REQUIRE(!MixPalette::ShouldRouteToMixPalette(true, false, 0, 0, h)); }
    { auto h = nominal; h.hwndValid = false; CSPPLUS_REQUIRE(!MixPalette::ShouldRouteToMixPalette(true, false, 0, 0, h)); }
    { auto h = nominal; h.hwndVisible = false; CSPPLUS_REQUIRE(!MixPalette::ShouldRouteToMixPalette(true, false, 0, 0, h)); }
    { auto h = nominal; h.hwndEnabled = false; CSPPLUS_REQUIRE(!MixPalette::ShouldRouteToMixPalette(true, false, 0, 0, h)); }
    { auto h = nominal; h.hwndIconic = true; CSPPLUS_REQUIRE(!MixPalette::ShouldRouteToMixPalette(true, false, 0, 0, h)); }
    { auto h = nominal; h.occludedByOtherWindow = true; CSPPLUS_REQUIRE(!MixPalette::ShouldRouteToMixPalette(true, false, 0, 0, h)); }
    { auto h = nominal; h.textInputFocused = true; CSPPLUS_REQUIRE(!MixPalette::ShouldRouteToMixPalette(true, false, 0, 0, h)); }
    { auto h = nominal; h.cursorX = 99; CSPPLUS_REQUIRE(!MixPalette::ShouldRouteToMixPalette(true, false, 0, 0, h)); }
    { auto h = nominal; h.cursorY = 520; CSPPLUS_REQUIRE(!MixPalette::ShouldRouteToMixPalette(true, false, 0, 0, h)); }
    { auto h = nominal; h.rectRight = h.rectLeft; CSPPLUS_REQUIRE(!MixPalette::ShouldRouteToMixPalette(true, false, 0, 0, h)); }
}

static void TestEvaluateCommandDispatch() {
    const MixPalette::Action allActions[] = {
        MixPalette::Action::Undo,
        MixPalette::Action::Redo,
        MixPalette::Action::Clear,
        MixPalette::Action::Fill,
        MixPalette::Action::ZoomIn,
        MixPalette::Action::ZoomOut,
        MixPalette::Action::ResetView,
    };

    // Action::None never intercepts.
    {
        auto d = MixPalette::EvaluateCommandDispatch(MixPalette::Action::None, true, false, true);
        CSPPLUS_REQUIRE(!d.intercept && !d.executeAction && !d.queryEnabled && d.action == MixPalette::Action::None);
    }

    for (auto act : allActions) {
        // Outside Color Mixing palette: always pass through to main canvas.
        {
            auto dq = MixPalette::EvaluateCommandDispatch(act, false, true, true);
            auto de = MixPalette::EvaluateCommandDispatch(act, false, false, true);
            CSPPLUS_REQUIRE(!dq.intercept && !dq.executeAction);
            CSPPLUS_REQUIRE(!de.intercept && !de.executeAction);
        }
        // Inside Color Mixing palette, query phase:
        {
            auto dCan = MixPalette::EvaluateCommandDispatch(act, true, true, true);
            CSPPLUS_REQUIRE(dCan.intercept && !dCan.executeAction && dCan.queryEnabled && dCan.action == act);

            // Crucially: even when canRun == false (e.g. mix undo stack empty),
            // query STILL intercepts and reports disabled so main canvas is not queried.
            auto dCannot = MixPalette::EvaluateCommandDispatch(act, true, true, false);
            CSPPLUS_REQUIRE(dCannot.intercept && !dCannot.executeAction && !dCannot.queryEnabled && dCannot.action == act);
        }
        // Inside Color Mixing palette, execute phase:
        {
            auto dCan = MixPalette::EvaluateCommandDispatch(act, true, false, true);
            CSPPLUS_REQUIRE(dCan.intercept && dCan.executeAction && dCan.queryEnabled && dCan.action == act);

            // Crucially: when canRun == false (exhausted undo/redo/zoom limit),
            // execute STILL intercepts and consumes as a safe no-op, NEVER leaking to main canvas!
            auto dCannot = MixPalette::EvaluateCommandDispatch(act, true, false, false);
            CSPPLUS_REQUIRE(dCannot.intercept && !dCannot.executeAction && !dCannot.queryEnabled && dCannot.action == act);
        }
    }
}

static void TestIsTextInputWindowClass() {
    CSPPLUS_REQUIRE(MixPalette::IsTextInputWindowClass(L"Edit"));
    CSPPLUS_REQUIRE(MixPalette::IsTextInputWindowClass(L"EDIT"));
    CSPPLUS_REQUIRE(MixPalette::IsTextInputWindowClass(L"edit"));
    CSPPLUS_REQUIRE(MixPalette::IsTextInputWindowClass(L"ComboBox"));
    CSPPLUS_REQUIRE(MixPalette::IsTextInputWindowClass(L"COMBOBOX"));
    CSPPLUS_REQUIRE(MixPalette::IsTextInputWindowClass(L"Scintilla"));
    CSPPLUS_REQUIRE(MixPalette::IsTextInputWindowClass(L"RichEdit20W"));
    CSPPLUS_REQUIRE(MixPalette::IsTextInputWindowClass(L"RICHEDIT50W"));
    CSPPLUS_REQUIRE(MixPalette::IsTextInputWindowClass(L"RichEditD2DPT"));

    CSPPLUS_REQUIRE(!MixPalette::IsTextInputWindowClass(nullptr));
    CSPPLUS_REQUIRE(!MixPalette::IsTextInputWindowClass(L""));
    CSPPLUS_REQUIRE(!MixPalette::IsTextInputWindowClass(L"Static"));
    CSPPLUS_REQUIRE(!MixPalette::IsTextInputWindowClass(L"Button"));
    CSPPLUS_REQUIRE(!MixPalette::IsTextInputWindowClass(L"PWCanvasWindow"));
    CSPPLUS_REQUIRE(!MixPalette::IsTextInputWindowClass(L"742DEA58-ED6B-4402-BC11-20DFC6D08040"));
    CSPPLUS_REQUIRE(!MixPalette::IsTextInputWindowClass(L"EditCanvas"));
    CSPPLUS_REQUIRE(!MixPalette::IsTextInputWindowClass(L"MyRichEdit"));
}

static void TestControllerRegistry() {
    MixPalette::ControllerRegistry reg;
    CSPPLUS_REQUIRE(reg.Size() == 0);
    { const bool _csp_ok = static_cast<bool>(reg.SnapshotWithFallback(0).empty()); CSPPLUS_REQUIRE_MSG(_csp_ok, "reg.SnapshotWithFallback(0).empty()"); }

    // Fallback singleton works even before any Register() call.
    {
        auto s = reg.SnapshotWithFallback(0x1000);
        CSPPLUS_REQUIRE(s.size() == 1 && s[0] == 0x1000);
    }

    // Null ignored; duplicates ignored; insertion order preserved.
    reg.Register(0);
    CSPPLUS_REQUIRE(reg.Size() == 0);
    reg.Register(0x1000);
    reg.Register(0x2000);
    reg.Register(0x1000);
    reg.Register(0x3000);
    CSPPLUS_REQUIRE(reg.Size() == 3);

    // Fallback already present -> no duplicate.
    {
        auto s = reg.SnapshotWithFallback(0x2000);
        CSPPLUS_REQUIRE(s.size() == 3 && s[0] == 0x1000 && s[1] == 0x2000 && s[2] == 0x3000);
    }
    // Fallback distinct -> appended at end.
    {
        auto s = reg.SnapshotWithFallback(0x4000);
        CSPPLUS_REQUIRE(s.size() == 4 && s[0] == 0x1000 && s[1] == 0x2000 && s[2] == 0x3000 && s[3] == 0x4000);
    }

    // Unregister missing / null is safe; unregistering existing preserves order.
    reg.Unregister(0);
    reg.Unregister(0x9999);
    CSPPLUS_REQUIRE(reg.Size() == 3);
    reg.Unregister(0x2000);
    {
        auto s = reg.SnapshotWithFallback(0);
        CSPPLUS_REQUIRE(s.size() == 2 && s[0] == 0x1000 && s[1] == 0x3000);
    }

    reg.Clear();
    CSPPLUS_REQUIRE(reg.Size() == 0);

    // Stress register/unregister sequence.
    for (uintptr_t i = 1; i <= 200; ++i) reg.Register(i * 0x100);
    CSPPLUS_REQUIRE(reg.Size() == 200);
    for (uintptr_t i = 2; i <= 200; i += 2) reg.Unregister(i * 0x100);
    CSPPLUS_REQUIRE(reg.Size() == 100);
    auto oddSnap = reg.SnapshotWithFallback(0);
    CSPPLUS_REQUIRE(oddSnap.size() == 100);
    for (size_t i = 0; i < 100; ++i) {
        CSPPLUS_REQUIRE(oddSnap[i] == (2 * i + 1) * 0x100);
    }
}

int main() {
    TestClassifyCommand();
    TestPointInRect();
    TestShouldRouteToMixPalette();
    TestEvaluateCommandDispatch();
    TestIsTextInputWindowClass();
    TestControllerRegistry();
    puts("PASS mix_palette_tests: 12 command atoms, hit-testing/occlusion/focus gates, anti-leak dispatch policy, text-edit class filter, controller registry & stress");
    return 0;
}
